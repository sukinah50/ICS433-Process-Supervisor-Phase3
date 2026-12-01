/* process.c - Start children and collect them when they end.   Owner: Rayhanah
 *
 * start_process(): runs one program as a child (pipe + fork + execvp)
 *                  and starts its reader thread (see health.c).
 * reap_children(): collects every child that has ended (waitpid).
 *                  A child that ended but was not collected is a ZOMBIE,
 *                  so collecting them is what keeps the system clean.
 */
#include <stdio.h>
#include <string.h>
#include <errno.h>      /* errno: the reason a system call failed        */
#include <unistd.h>     /* fork, execvp, _exit, pipe, dup2, close        */
#include <signal.h>
#include <sys/wait.h>   /* waitpid, WNOHANG                              */
#include <time.h>
#include <pthread.h>    /* pthread_create, pthread_join                  */

#include "supervisor.h"

/*
 * Starts the program of p as a new child process. Steps:
 *   1. split the command "./bin/crash 3" into words: {"./bin/crash", "3", NULL}
 *   2. pipe():   a one-way tube; the child writes its output in, we read it out
 *   3. fork():   copy this process -> now there is a parent and a child
 *   4. child:    send its output into the pipe, then execvp() the program
 *   5. parent:   save the pid, set RUNNING, start the reader thread
 * Used for the first start AND for every restart.
 * Returns 0 if it started, -1 if not (then the state is FAILED).
 */
int start_process(Process *p)
{
    char  buf[MAX_COMMAND];   /* copy of the command (strtok changes it)  */
    char *args[MAX_ARGS];     /* the words, for execvp                    */
    char *word;
    int   n = 0, fd[2];       /* fd[0] = read end, fd[1] = write end      */
    pid_t pid;

    /* 1. Split a COPY of the command into words, so p->command stays
     *    unchanged for later restarts. */
    strncpy(buf, p->command, sizeof buf - 1);
    buf[sizeof buf - 1] = '\0';
    word = strtok(buf, " \t");                   /* first word = the program  */
    while (word != NULL && n < MAX_ARGS - 1) {   /* keep 1 slot for the NULL  */
        args[n++] = word;
        word = strtok(NULL, " \t");              /* next word = an argument   */
    }
    args[n] = NULL;           /* execvp needs NULL at the end of the list */

    if (n == 0) {
        log_msg("ERROR: empty command for %s", p->name);
        p->state = STATE_FAILED;
        return -1;
    }

    /* 2. The pipe */
    if (pipe(fd) < 0) {
        log_msg("ERROR: pipe failed for %s: %s", p->name, strerror(errno));
        p->state = STATE_FAILED;
        return -1;
    }

    /* 3. fork() returns twice: 0 in the child, the child's pid in the parent */
    pid = fork();
    if (pid < 0) {
        log_msg("ERROR: fork failed for %s: %s", p->name, strerror(errno));
        close(fd[0]);
        close(fd[1]);
        p->state = STATE_FAILED;
        return -1;
    }

    if (pid == 0) {
        /* 4. ---- CHILD ----
         * The child got a copy of our signal handlers. Put back the normal
         * behaviour, so Ctrl+C and SIGTERM stop the program as usual. */
        signal(SIGINT, SIG_DFL);
        signal(SIGTERM, SIG_DFL);
        signal(SIGUSR1, SIG_DFL);
        signal(SIGCHLD, SIG_DFL);

        /* Make stdout (fd 1) point into the pipe: from now on every printf
         * of the program goes to the supervisor instead of the screen. */
        close(fd[0]);             /* the child only writes */
        dup2(fd[1], 1);
        close(fd[1]);

        execvp(args[0], args);    /* become the program; does not return if it works */

        /* Only reached if execvp failed (e.g. program not found).
         * _exit (not exit) so we do not flush the parent's copied buffers.
         * 127 = the usual code for "command not found". */
        fprintf(stderr, "execvp %s: %s\n", args[0], strerror(errno));
        _exit(127);
    }

    /* 5. ---- PARENT ---- */
    close(fd[1]);                 /* the parent only reads */
    p->pid        = pid;
    p->state      = STATE_RUNNING;
    p->start_time = time(NULL);   /* for the UPTIME column */
    log_msg("START %s pid=%d", p->name, (int)pid);

    /* Start the reader thread. last_seen = now gives the child
     * HEALTH_TIMEOUT seconds for its first message. */
    p->out_fd    = fd[0];
    p->last_seen = time(NULL);
    if (pthread_create(&p->reader, NULL, reader_thread, p) != 0) {
        log_msg("ERROR: pthread_create failed for %s (no health check)", p->name);
        close(fd[0]);
        p->out_fd = -1;           /* -1 = no thread to wait for later */
    }
    return 0;
}

/*
 * Collects EVERY child that has ended, without waiting.
 *   shutting_down = 0: normal run -> handle_exit() decides what happens next
 *                      (EXITED, or WAITING for a restart, or FAILED)
 *   shutting_down = 1: we are stopping -> just mark it STOPPED, never restart
 *
 * Why a while loop? If two children die at the same moment, Linux may
 * deliver only ONE SIGCHLD. So we keep collecting until none is left.
 */
void reap_children(int shutting_down)
{
    int   status, i;   /* status = how the child ended (decoded in recovery.c) */
    pid_t pid;

    /* Clear the flag FIRST: if another child dies while we work, the flag
     * is set again and the main loop calls us again. No death is missed. */
    child_exited = 0;

    /* waitpid(-1, ..., WNOHANG) = "any child that has ended? don't wait."
     * Returns its pid, or 0 / -1 when there is none left. */
    while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
        for (i = 0; i < proc_count; i++) {
            Process *p = &procs[i];
            if (p->pid != pid)
                continue;              /* not this row */

            /* Wait for its reader thread to finish first, so the child's
             * last messages are logged BEFORE the EXIT/CRASH line. */
            if (p->out_fd >= 0) {
                pthread_join(p->reader, NULL);
                p->out_fd = -1;
            }

            if (shutting_down)
                p->state = STATE_STOPPED;
            else
                handle_exit(p, status);    /* needs p->pid for its log line */
            p->pid = 0;                    /* no child running any more */
            break;
        }
    }
}
