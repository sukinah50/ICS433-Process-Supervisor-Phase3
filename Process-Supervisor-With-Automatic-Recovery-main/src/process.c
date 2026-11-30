/* process.c - Starting child processes and detecting their end. Owner: Rayhanah
 *
 * Part 1: start_process() - pipe + fork + execvp (+ the reader thread, Phase 3).
 *         Plus two small helpers used by other files: find_by_pid(), state_name().
 * Part 2: the SIGCHLD handler and reap_children() (waitpid loop).
 *         Reaping every dead child with waitpid() is what prevents zombies.
 * (Phase 3: process_manager.c and monitor.c were merged into this one file.) */
#include <stdio.h>
#include <string.h>
#include <errno.h>      /* errno: error code set by failing system calls */
#include <unistd.h>     /* fork, execvp, _exit, pipe, dup2, close */
#include <signal.h>
#include <sys/wait.h>   /* waitpid, WNOHANG */
#include <time.h>
#include <pthread.h>    /* pthread_create */

#include "supervisor.h"

/* ======================================================================
 * Part 1: starting children
 * ====================================================================== */

/* pipe + fork + execvp one process. Parent records pid, state RUNNING, start_time,
 * and starts the reader thread for the health check (Phase 3).
 * Returns 0 on success, -1 if pipe/fork fails (state becomes FAILED).
 *
 * Used both for the first start (start_all) and for every restart
 * (check_restarts in recovery.c). */
int start_process(Process *p)
{
    char buf[MAX_COMMAND];       /* private copy of the command line  */
    char *args[MAX_ARGS];        /* argv-style array for execvp       */
    int n = 0;                   /* number of words found             */
    char *tok;
    int fd[2];                   /* the pipe: fd[0] = read end, fd[1] = write end */
    pid_t pid;

    /* split a copy of the command line into words (strtok changes the string,
     * so we copy first and leave p->command untouched for later restarts) */
    strncpy(buf, p->command, sizeof buf - 1);
    buf[sizeof buf - 1] = '\0';
    tok = strtok(buf, " \t");                        /* first word = program   */
    while (tok != NULL && n < MAX_ARGS - 1) {        /* leave room for NULL    */
        args[n++] = tok;
        tok = strtok(NULL, " \t");                   /* next word = argument   */
    }
    args[n] = NULL;                 /* execvp needs a NULL-terminated list */

    if (n == 0) {                   /* empty command: nothing to run */
        log_msg("ERROR: empty command for %s", p->name);
        p->state = STATE_FAILED;
        return -1;
    }

    /* Phase 3: a pipe (a one-way "tube") from the child to the supervisor.
     * The child will write its messages into fd[1]; our reader thread
     * reads them from fd[0]. Each message proves the child is still alive. */
    if (pipe(fd) < 0) {
        log_msg("ERROR: pipe failed for %s: %s", p->name, strerror(errno));
        p->state = STATE_FAILED;
        return -1;
    }

    pid = fork();                   /* duplicate this process */
    if (pid < 0) {                  /* fork failed (e.g. process limit reached) */
        log_msg("ERROR: fork failed for %s: %s", p->name, strerror(errno));
        close(fd[0]);               /* no child: the pipe is not needed */
        close(fd[1]);
        p->state = STATE_FAILED;
        return -1;
    }

    if (pid == 0) {
        /* ---- child (fork returned 0) ---- */
        /* The child inherited the supervisor's signal handlers. Put the default
         * actions back so the new program reacts normally to Ctrl+C / SIGTERM. */
        signal(SIGINT, SIG_DFL);
        signal(SIGTERM, SIG_DFL);
        signal(SIGUSR1, SIG_DFL);
        signal(SIGCHLD, SIG_DFL);

        /* Phase 3: send the child's normal output (stdout = 1) into the pipe.
         * After dup2, every printf of the program goes into the pipe
         * instead of the screen. */
        close(fd[0]);               /* the child only writes, never reads */
        dup2(fd[1], 1);             /* stdout (1) now = write end of the pipe */
        close(fd[1]);               /* not needed any more: 1 points to it now */

        execvp(args[0], args);      /* replace this process image with the program */
        /* only reached if execvp failed (e.g. program not found) */
        fprintf(stderr, "execvp %s: %s\n", args[0], strerror(errno));
        _exit(127);                 /* never exit() in the child */
        /* _exit skips the parent's buffered output/atexit handlers, avoiding
         * duplicate output; 127 is the shell convention for "command not found". */
    }

    /* ---- parent (fork returned the child's pid) ---- */
    close(fd[1]);                   /* the parent only reads, never writes */
    p->pid        = pid;
    p->state      = STATE_RUNNING;
    p->start_time = time(NULL);     /* used later for the uptime column */
    log_msg("START %s pid=%d", p->name, (int)pid);

    /* Phase 3: start this child's reader thread (see health.c).
     * last_seen = now, so the child gets HEALTH_TIMEOUT seconds for its
     * first message. No semaphore needed yet: the thread does not exist. */
    p->out_fd    = fd[0];
    p->last_seen = time(NULL);
    if (pthread_create(&p->reader, NULL, reader_thread, p) != 0) {
        log_msg("ERROR: pthread_create failed for %s (no health check)", p->name);
        close(fd[0]);
        p->out_fd = -1;             /* -1 = no reader thread to wait for later */
    }
    return 0;
}

/* Starts every process from the config file. */
void start_all(void)
{
    int i;
    for (i = 0; i < proc_count; i++)
        start_process(&procs[i]);   /* pass a pointer to the real table entry */
}

/* Returns the table entry whose current child has this pid, or NULL.
 * Used to map "waitpid returned pid X" back to the right Process. */
Process *find_by_pid(pid_t pid)
{
    int i;
    if (pid <= 0)                   /* 0 means "no child", so never match it */
        return NULL;
    for (i = 0; i < proc_count; i++)
        if (procs[i].pid == pid)
            return &procs[i];
    return NULL;                    /* not one of ours */
}

/* Converts a state to text for the status table. */
const char *state_name(ProcessState s)
{
    /* Small shared helper - complete. */
    switch (s) {
    case STATE_RUNNING: return "RUNNING";
    case STATE_WAITING: return "WAITING";
    case STATE_EXITED:  return "EXITED";
    case STATE_FAILED:  return "FAILED";
    case STATE_STOPPED: return "STOPPED";
    }
    return "UNKNOWN";
}

/* ======================================================================
 * Part 2: detecting terminated children (SIGCHLD + waitpid)
 *
 * Two-step design:
 *   1. the SIGCHLD handler only raises a flag (fast, signal-safe);
 *   2. reap_children(), called from the main loop, does the real work.
 * ====================================================================== */

/* SIGCHLD handler: ONLY sets the flag. The main loop does the real work.
 * (Rule 1: no printf, no logging, no waitpid inside a handler - they are not
 * async-signal-safe and could corrupt data if interrupted mid-operation.) */
static void on_sigchld(int sig)
{
    (void)sig;            /* unused parameter, silences the compiler warning */
    child_exited = 1;
}

/* Registers the handler. Linux sends SIGCHLD to the parent whenever a child
 * ends, which also wakes the main loop out of sleep(). */
void setup_child_signal(void)
{
    signal(SIGCHLD, on_sigchld);
}

/* Reaps every dead child. The while loop matters: two children may die but
 * only one SIGCHLD arrives (signals of the same kind are merged). This loop is
 * what prevents zombies. */
void reap_children(void)
{
    int status;      /* encoded exit information filled in by waitpid */
    pid_t pid;

    child_exited = 0;   /* clear the flag FIRST, then reap */
    /* Clearing first means: if another child dies while we work, the flag is
     * raised again and we will run once more - no death is ever missed. */

    /* waitpid(-1, ..., WNOHANG): "any child, don't block". Returns the pid of a
     * dead child, 0 if none left, -1 on error -> loop stops when pid <= 0. */
    while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
        Process *p = find_by_pid(pid);     /* which table entry was that? */
        if (p != NULL) {
            wait_reader(p);           /* Phase 3: let its reader thread finish first,
                                         so the child's last messages are logged
                                         before the EXIT/CRASH line */
            handle_exit(p, status);   /* p->pid still valid here for the log */
            p->pid = 0;               /* now there is no running child */
        }
    }
}
