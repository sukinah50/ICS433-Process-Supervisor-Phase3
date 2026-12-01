/* main.c - The start of the program, the main loop, the status table
 *          and the clean shutdown.   Owner: Lena
 *
 * main() is the "conductor": it sets everything up, then runs ONE loop
 * that, about once a second, asks the other files to do their job:
 *     collect dead children -> kill frozen ones -> restart waiting ones
 *     -> print the table if asked
 * Ctrl+C ends the loop, and shutdown_all() stops every child cleanly.
 */
#include <stdio.h>
#include <unistd.h>      /* getpid, sleep */
#include <signal.h>
#include <sys/wait.h>    /* waitpid       */
#include <time.h>
#include <pthread.h>     /* pthread_join  */

#include "supervisor.h"

/* ---- The shared globals (declared 'extern' in supervisor.h) ----
 * They are CREATED here, once. The other files only use them. */
Process procs[MAX_PROCESSES];   /* the process table        */
int     proc_count = 0;         /* how many rows are used   */

volatile sig_atomic_t child_exited       = 0;   /* SIGCHLD          */
volatile sig_atomic_t shutdown_requested = 0;   /* SIGINT / SIGTERM */
volatile sig_atomic_t status_requested   = 0;   /* SIGUSR1          */
static volatile sig_atomic_t shutdown_signal = 0;  /* 2 = Ctrl+C, 15 = kill */

FILE  *log_file = NULL;   /* logs/supervisor.log                    */
sem_t  log_sem;           /* one thread at a time writes a log line */
sem_t  health_sem;        /* protects last_seen (see health.c)      */

/* Names of the states, in the same order as the enum in supervisor.h,
 * so state_names[STATE_RUNNING] is "RUNNING". */
static const char *state_names[] = { "RUNNING", "WAITING", "EXITED", "FAILED", "STOPPED" };

/*
 * The ONE signal handler for all 4 signals we use.
 * A handler can interrupt the program at ANY moment, so it must do almost
 * nothing: it only sets a flag. The main loop sees the flag and does the work.
 * (No printf, log_msg or waitpid in here - they are not safe in a handler.)
 */
static void on_signal(int sig)
{
    if (sig == SIGCHLD)                 /* a child ended          */
        child_exited = 1;
    else if (sig == SIGUSR1)            /* "kill -USR1 <pid>"     */
        status_requested = 1;
    else {                              /* SIGINT (Ctrl+C) or SIGTERM */
        shutdown_signal    = sig;
        shutdown_requested = 1;
    }
}

/*
 * Prints the status table (screen only; the log file has every event anyway):
 *
 *   NAME       PID     STATE     RESTARTS  LAST EXIT   UPTIME
 *   worker     1234    RUNNING   0/3       -           12s
 *
 * %-10s = text, left-aligned, padded with spaces to 10 characters.
 */
void print_status(void)
{
    time_t now = time(NULL);
    int i;

    printf("\n%-10s %-7s %-9s %-9s %-11s %s\n",
           "NAME", "PID", "STATE", "RESTARTS", "LAST EXIT", "UPTIME");
    printf("---------------------------------------------------------\n");

    for (i = 0; i < proc_count; i++) {
        Process *p = &procs[i];
        char pid_s[16] = "-", restarts[16], last_exit[16] = "-", uptime[16] = "-";

        if (p->pid > 0)                     /* a child is running */
            snprintf(pid_s, sizeof pid_s, "%d", (int)p->pid);

        snprintf(restarts, sizeof restarts, "%d/%d", p->restart_count, p->max_restarts);

        if (p->exit_signal > 0)             /* last end was a signal */
            snprintf(last_exit, sizeof last_exit, "signal %d", p->exit_signal);
        else if (p->exit_code >= 0)         /* last end was an exit code */
            snprintf(last_exit, sizeof last_exit, "code %d", p->exit_code);

        if (p->state == STATE_RUNNING)      /* seconds since it started */
            snprintf(uptime, sizeof uptime, "%lds", (long)(now - p->start_time));

        printf("%-10s %-7s %-9s %-9s %-11s %s\n",
               p->name, pid_s, state_names[p->state], restarts, last_exit, uptime);
    }
    printf("\n");
    fflush(stdout);
}

/*
 * Stops every child cleanly, in 4 steps, so no program and no zombie is left:
 *   1. WAITING programs will never restart now -> STOPPED
 *   2. ask every child politely to stop (SIGTERM; it can clean up first)
 *   3. give them up to SHUTDOWN_WAIT seconds, collecting the ones that end
 *   4. force-kill anyone still alive (SIGKILL cannot be ignored) and collect it
 */
void shutdown_all(void)
{
    time_t deadline;
    int i, alive;

    log_msg("SHUTDOWN requested (signal %d)", (int)shutdown_signal);

    /* 1. Waiting programs have no child to stop; just mark them STOPPED */
    for (i = 0; i < proc_count; i++)
        if (procs[i].state == STATE_WAITING)
            procs[i].state = STATE_STOPPED;

    /* 2. Polite request: SIGTERM to every running child */
    for (i = 0; i < proc_count; i++) {
        if (procs[i].pid > 0) {
            log_msg("STOP %s pid=%d", procs[i].name, (int)procs[i].pid);
            kill(procs[i].pid, SIGTERM);
        }
    }

    /* 3. Wait until all are gone, or SHUTDOWN_WAIT seconds have passed.
     *    We compare with a clock time (deadline) instead of counting sleeps,
     *    because every dying child sends SIGCHLD, which cuts sleep() short. */
    deadline = time(NULL) + SHUTDOWN_WAIT;
    while (1) {
        reap_children(1);                 /* collect the ones that ended -> STOPPED */
        for (alive = 0, i = 0; i < proc_count; i++)
            if (procs[i].pid > 0)
                alive++;
        if (alive == 0 || time(NULL) >= deadline)
            break;
        sleep(1);
    }

    /* 4. Force: SIGKILL anyone left, and wait for it (blocking) -> no zombie */
    for (i = 0; i < proc_count; i++) {
        Process *p = &procs[i];
        if (p->pid > 0) {
            int status;
            log_msg("KILL %s pid=%d", p->name, (int)p->pid);
            kill(p->pid, SIGKILL);
            waitpid(p->pid, &status, 0);
            if (p->out_fd >= 0) {         /* its reader thread ends too */
                pthread_join(p->reader, NULL);
                p->out_fd = -1;
            }
            p->state = STATE_STOPPED;
            p->pid   = 0;
        }
    }
}

int main(int argc, char *argv[])
{
    /* Config file from the command line, or the default one */
    const char *config = (argc > 1) ? argv[1] : DEFAULT_CONFIG;

    /* 1. Open the log first, so even config errors are logged.
     *    "a" = append: old runs stay in the file. */
    log_file = fopen(LOG_FILE, "a");
    if (log_file == NULL) {
        perror("log_open");               /* prints the reason, e.g. no logs/ folder */
        return 1;
    }
    /* Semaphores: 0 = shared between threads, 1 = start value ("free") */
    sem_init(&log_sem, 0, 1);
    sem_init(&health_sem, 0, 1);

    /* 2. Read the config file into procs[] */
    if (load_config(config) != 0) {
        fclose(log_file);
        return 1;
    }

    /* 3. Every signal goes to on_signal(), which only sets a flag */
    signal(SIGCHLD, on_signal);           /* a child ended       */
    signal(SIGINT,  on_signal);           /* Ctrl+C              */
    signal(SIGTERM, on_signal);           /* "kill <pid>"        */
    signal(SIGUSR1, on_signal);           /* "kill -USR1 <pid>"  */

    /* 4. Start every program and show the first table */
    log_msg("Supervisor started (pid %d), %d processes", (int)getpid(), proc_count);
    for (int i = 0; i < proc_count; i++)
        start_process(&procs[i]);
    print_status();

    /* 5. THE MAIN LOOP - runs until Ctrl+C / SIGTERM */
    while (!shutdown_requested) {
        if (child_exited)
            reap_children(0);             /* collect dead children, decide what next */
        check_health();                   /* kill children that froze                */
        check_restarts();                 /* restart WAITING ones whose time came    */
        if (status_requested) {
            status_requested = 0;
            print_status();
        }
        /* Sleep 1 second (0% CPU). Any signal wakes us up early,
         * so a crash is handled right away. */
        sleep(1);
    }

    /* 6. Clean exit */
    shutdown_all();                       /* stop every child           */
    print_status();                       /* final table                */
    log_msg("Supervisor exited");
    fclose(log_file);
    log_file = NULL;
    sem_destroy(&log_sem);
    sem_destroy(&health_sem);
    return 0;
}
