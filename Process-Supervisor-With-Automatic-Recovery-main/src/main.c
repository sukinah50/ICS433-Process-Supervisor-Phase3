/*
 * main.c - Program entry point, main loop, status display and shutdown.
 * Owner: Lena (integration)
 *
 * ROLE IN THE SYSTEM
 *   main() is the "conductor". It initialises everything, then runs ONE loop
 *   that repeatedly asks the other files to do their job.
 *
 * Contents:
 *   Part 1: status display  (SIGUSR1 -> print_status)
 *   Part 2: graceful shutdown (SIGINT / SIGTERM -> shutdown_all)
 *   Part 3: globals + main() with the main loop
 * 
 */
#include <stdio.h>
#include <unistd.h>      /* getpid, sleep */
#include <signal.h>
#include <sys/wait.h>    /* waitpid */
#include <time.h>
#include <semaphore.h>   /* sem_init, sem_destroy */

#include "supervisor.h"

/* ======================================================================
 * Part 1: status display (SIGUSR1)
 *
 * "kill -USR1 <supervisor pid>" asks the running supervisor to print its table.
 * Same pattern as everywhere else: handler sets a flag, main loop prints.
 * ====================================================================== */

/* SIGUSR1 handler: ONLY sets the flag; the main loop prints the table. */
static void on_sigusr1(int sig)  
{
    (void)sig;
    status_requested = 1;
}

void setup_status_signal(void)
{
    signal(SIGUSR1, on_sigusr1);   //if SIGUSR1 up , run on_sigur1 function 
}

/* Prints one row per process: name, pid, state, restarts, last exit, uptime.
 * Written to the screen only (the log file already has every event). */
void print_status(void)
{
    time_t now = time(NULL);      /* reference time for the uptime calculation */
    int i;

    /* header row; %-10s = left-aligned text padded to 10 characters */
    printf("\n%-10s %-7s %-9s %-9s %-11s %s\n",
           "NAME", "PID", "STATE", "RESTARTS", "LAST EXIT", "UPTIME");
    printf("---------------------------------------------------------\n");

    for (i = 0; i < proc_count; i++) {
        Process *p = &procs[i];
        char pid_s[16], restarts[16], last_exit[16], uptime[16];

        /* PID column: real pid if a child is running, "-" otherwise */
        if (p->pid > 0)
            snprintf(pid_s, sizeof pid_s, "%d", (int)p->pid);
        else
            snprintf(pid_s, sizeof pid_s, "-");

        /* RESTARTS column: used / allowed, e.g. "1/3" */
        snprintf(restarts, sizeof restarts, "%d/%d", p->restart_count, p->max_restarts);

        /* LAST EXIT column: "signal N" for a crash, "code N" for an exit, "-" if none yet */
        if (p->exit_signal > 0)
            snprintf(last_exit, sizeof last_exit, "signal %d", p->exit_signal);
        else if (p->exit_code >= 0)
            snprintf(last_exit, sizeof last_exit, "code %d", p->exit_code);
        else
            snprintf(last_exit, sizeof last_exit, "-");

        /* UPTIME column: seconds since the current child started (RUNNING only) */
        if (p->state == STATE_RUNNING)
            snprintf(uptime, sizeof uptime, "%lds", (long)(now - p->start_time));
        else
            snprintf(uptime, sizeof uptime, "-");

        printf("%-10s %-7s %-9s %-9s %-11s %s\n",
               p->name, pid_s, state_name(p->state), restarts, last_exit, uptime);
    }
    printf("\n");
    fflush(stdout);
}

/* ======================================================================
 * Part 2: graceful shutdown (SIGINT / SIGTERM)
 *
 * Ctrl+C sends SIGINT. The handler only sets a flag; main() leaves its loop and
 * calls shutdown_all(), which stops every child politely, then forcefully if
 * needed, and reaps them all so no zombies are left.

 ask everyone to stop, wait up to 3 seconds,
  force-stop anyone left, and collect every one of them, 
  so no programs or zombies stay behind.
 * ====================================================================== */

/* Signal number that caused the shutdown (for the log line). */
static volatile sig_atomic_t shutdown_signal = 0;

/* SIGINT / SIGTERM handler: ONLY sets flags; the main loop then exits. */
static void on_shutdown(int sig)
{
    shutdown_signal    = sig;     /* remember 2 (Ctrl+C) or 15 (kill) */
    shutdown_requested = 1;       /* main loop condition becomes false */
}

/* Registers the same handler for both Ctrl+C and "kill <pid>". */
void setup_shutdown_signals(void)
{
    signal(SIGINT, on_shutdown);
    signal(SIGTERM, on_shutdown);
}

/* Number of children that are still alive (pid > 0). */
static int alive_count(void)
{
    int i, n = 0;
    for (i = 0; i < proc_count; i++)
        if (procs[i].pid > 0)     /* pid 0 means "no child running" */
            n++;
    return n;
}

/* Reaps every child that has already ended, without blocking.
 * Marks each one STOPPED. Does NOT call handle_exit, so nothing restarts. */
static void reap_stopped(void)
{
    int status;
    pid_t pid;

    while ((pid = waitpid(-1, &status, WNOHANG)) > 0) { // has any program stopped?
        Process *p = find_by_pid(pid);
        if (p != NULL) { // null mean not belong to us 
            wait_reader(p);             /* Phase 3: its reader thread ends too, wait for the helper thread to finish */
            p->state = STATE_STOPPED;   /* only Lena sets STOPPED (field ownership) */
            p->pid   = 0; // not running
        }
    }
}

//How it differs from reap_children(): 
// reap_children() calls handle_exit(), which can restart the program. reap_stopped() doesn't,
//  because during shutdown we never restart. We just mark everything STOPPED.

/* SIGTERM to all children, wait up to SHUTDOWN_WAIT seconds,
 * SIGKILL any left, reap everything -> no children and no zombies left. */
void shutdown_all(void)
{
    int i;
    time_t deadline;

    log_msg("SHUTDOWN requested (signal %d)", (int)shutdown_signal);

    /* 1. Waiting processes will never be restarted now.
     *    (They have no running child, so there is nothing to signal.) */
    for (i = 0; i < proc_count; i++)
        if (procs[i].state == STATE_WAITING)
            procs[i].state = STATE_STOPPED;

    /* 2. Every child gets a polite SIGTERM. (A child that already died from
     *    Ctrl+C is still a zombie until we reap it; kill() on it is harmless.) */
    for (i = 0; i < proc_count; i++) {
        Process *p = &procs[i];
        if (p->pid > 0) { // running only
            log_msg("STOP %s pid=%d", p->name, (int)p->pid);
            kill(p->pid, SIGTERM);    /* ask it to terminate (it may clean up first) */
        }
    }

    /* 3. Give them up to SHUTDOWN_WAIT seconds to end; leave early once all are gone.
     *    Phase 3 fix: we compare with a deadline (a clock time) instead of
     *    counting sleep(1) calls. Every child that dies sends SIGCHLD, which
     *    cuts sleep() short, so 3 sleeps could last much less than 3 seconds. */
    deadline = time(NULL) + SHUTDOWN_WAIT;
    while (1) {
        reap_stopped(); // clloect dead programes and recored them as stopped 
        if (alive_count() == 0 || time(NULL) >= deadline) // all left or 3 sec passed
            break;
        sleep(1);
    }

    /* 4. Force-kill anything still alive and wait for it (blocking).
     *    SIGKILL cannot be caught or ignored, so the child is guaranteed to die. */
    for (i = 0; i < proc_count; i++) {
        Process *p = &procs[i];
        if (p->pid > 0) {
            int status;
            log_msg("KILL %s pid=%d", p->name, (int)p->pid);
            kill(p->pid, SIGKILL);
            waitpid(p->pid, &status, 0);   /* blocking wait: collect it, no zombie */
            wait_reader(p);                /* Phase 3: its reader thread ends too */
            p->state = STATE_STOPPED;
            p->pid   = 0;
        }
    }
}

/* ======================================================================
 * Part 3: globals and the main loop
 * ====================================================================== */

/* ---- Global definitions (declared extern in supervisor.h) ---- */
/* These are the ONLY places the globals are created. Every other .c file
 * just uses them through the 'extern' declarations in supervisor.h. */
Process procs[MAX_PROCESSES];   /* the process table: one slot per supervised program */
int     proc_count = 0;         /* how many slots are actually in use                  */

/* Flags written by signal handlers, read by the main loop.
 * 'volatile sig_atomic_t' = the compiler must not cache them in a register,
 * and a read/write is guaranteed to be one uninterruptible operation. */
volatile sig_atomic_t child_exited       = 0;   /* set by SIGCHLD handler        */
volatile sig_atomic_t shutdown_requested = 0;   /* set by SIGINT/SIGTERM handler */
volatile sig_atomic_t status_requested   = 0;   /* set by SIGUSR1 handler        */

/* Phase 3: protects procs[i].last_seen (see health.c). */
sem_t health_sem;

int main(int argc, char *argv[])
{
    /* Use the config file given on the command line, else the default path. */
    const char *config = (argc > 1) ? argv[1] : DEFAULT_CONFIG;

    /* STEP 1: open the log first, so that even config errors get logged. */
    if (log_open(LOG_FILE) != 0)
        return 1;                       /* cannot log -> cannot continue */

    /* STEP 2: read the config file into procs[] / proc_count. */
    if (load_config(config) != 0) {
        log_close();
        return 1;                       /* bad config -> exit with error status */
    }

    /* Phase 3: create the health semaphore. 0 = shared between the threads of
     * this process, 1 = initial value ("free"). */
    sem_init(&health_sem, 0, 1);

    /* STEP 3: install the signal handlers (each handler only sets a flag). */
    setup_child_signal();       /* Rayhanah: SIGCHLD  -> child_exited       */
    setup_shutdown_signals();   /* Lena:     SIGINT/SIGTERM -> shutdown_requested */
    setup_status_signal();      /* Lena:     SIGUSR1  -> status_requested   */

    /* STEP 4: start every configured program and show the first status table. */
    log_msg("Supervisor started (pid %d), %d processes", (int)getpid(), proc_count);
    start_all();
    print_status();

    /* STEP 5: THE MAIN LOOP. Runs until Ctrl+C / SIGTERM sets the flag.
     * Handlers never do real work; this loop does all of it, so the process
     * table is only changed from one place. The one exception is last_seen,
     * written by the reader threads - that is why it has a semaphore. */
    while (!shutdown_requested) {
        if (child_exited)
            reap_children();                      /* detect + classify dead children */
        check_health();                           /* Phase 3: kill children that froze */
        check_restarts();                         /* restart WAITING ones whose delay passed */
        if (status_requested) {
            status_requested = 0;                 /* clear flag, then print */
            print_status();
        }
        /* Sleep up to 1 s. Any signal (e.g. SIGCHLD) interrupts sleep() and
         * wakes the loop immediately, so crashes are noticed right away. While
         * sleeping the process uses ~0% CPU (no busy waiting). */
        sleep(1);   /* sleeps in the kernel; any signal wakes it early */
    }

    /* STEP 6: orderly cleanup after the loop ends. */
    shutdown_all();                 /* SIGTERM -> wait 3 s -> SIGKILL -> reap all */
    print_status();                 /* final table: everything STOPPED/EXITED/FAILED */
    log_msg("Supervisor exited");
    log_close();
    sem_destroy(&health_sem);
    return 0;                       /* only main() ends the program (rule 3) */
}
