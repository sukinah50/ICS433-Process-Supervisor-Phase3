/* recovery.c - Classifying exits, restart rules and restarting. Owner: Naba
 *
 * The "decision maker". After process.c reaps a dead child it calls
 * handle_exit() here, which decides: normal exit, or crash? restart or give up?
 * The main loop later calls check_restarts() to perform the restarts that are due.
 *
 * Part 2 holds the restart RULES: "may we restart?" and "how long do we wait?".
 * (Phase 3: policy.c was merged into this file; backoff was added.) */
#include <sys/wait.h>   /* WIFEXITED, WEXITSTATUS, WIFSIGNALED, WTERMSIG */
#include <time.h>

#include "supervisor.h"

/* ======================================================================
 * Part 1: handling an exit and restarting
 * ====================================================================== */

/* Abnormal end (crash, non-zero exit, or failed fork): schedule a restart
 * if the policy allows it, otherwise give up (FAILED).
 * 'static' = helper used only inside this file. */
static void schedule_restart_or_fail(Process *p)
{
    if (can_restart(p)) {                       /* rule: limit not reached yet */
        int delay = get_restart_delay(p);
        p->state      = STATE_WAITING;          /* not running, waiting for its delay */
        p->restart_at = time(NULL) + delay;     /* absolute time when to restart */
        /* "+ 1" because restart_count is only incremented at the moment of restart */
        log_msg("WAIT %s restart %d/%d in %ds",
                p->name, p->restart_count + 1, p->max_restarts, delay);
    } else {
        p->state = STATE_FAILED;                /* limit reached: never restart again */
        log_msg("FAILED %s: restart limit reached", p->name);
    }
}

/* Called by reap_children() for each reaped child (p->pid is still set).
 * Normal   = exited with code 0           -> EXITED (no restart)
 * Abnormal = non-zero exit code or signal -> WAITING or FAILED
 *
 * 'status' is the raw value from waitpid(); the W* macros decode it. */
void handle_exit(Process *p, int status)
{
    /* Case 1: normal exit = the program ended by itself with code 0. */
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
        p->exit_code   = 0;
        p->exit_signal = 0;
        p->state       = STATE_EXITED;
        log_msg("EXIT %s pid=%d code=0 (normal)", p->name, (int)p->pid);
        return;                                 /* done: no restart */
    }

    /* Case 2: abnormal exit. First find out HOW it ended, and record it. */
    if (WIFSIGNALED(status)) {
        /* killed by a signal, e.g. 11 = SIGSEGV (segmentation fault) */
        p->exit_code   = -1;                    /* -1 = there is no exit code */
        p->exit_signal = WTERMSIG(status);
        log_msg("CRASH %s pid=%d signal=%d", p->name, (int)p->pid, p->exit_signal);
    } else {
        /* exited by itself, but with a non-zero code (error), or 127 if exec failed */
        p->exit_code   = WEXITSTATUS(status);
        p->exit_signal = 0;
        log_msg("CRASH %s pid=%d code=%d", p->name, (int)p->pid, p->exit_code);
    }

    /* Then apply the restart rule (WAITING or FAILED). */
    schedule_restart_or_fail(p);
}

/* Called about once a second by the main loop. Restarts every WAITING
 * process whose restart time has come. Never restarts during shutdown. */
void check_restarts(void)
{
    time_t now;
    int i;

    if (shutdown_requested)       /* Ctrl+C pressed: do not start anything new */
        return;

    now = time(NULL);
    for (i = 0; i < proc_count; i++) {
        Process *p = &procs[i];

        /* skip anything that is not waiting, or whose delay has not passed yet */
        if (p->state != STATE_WAITING || now < p->restart_at)
            continue;

        p->restart_count++;           /* count right before restarting */
        log_msg("RESTART %s (attempt %d/%d)", p->name, p->restart_count, p->max_restarts);

        if (start_process(p) != 0)    /* fork failed: same rule as a crash */
            schedule_restart_or_fail(p);
    }
}

/* ======================================================================
 * Part 2: restart rules (policy)
 * ====================================================================== */

/* 1 if another restart is allowed, else 0.
 * '<' not '<=' : max_restarts = 3 means at most 3 restarts; 0 = never restart.
 * Example (max 3): restart_count 0,1,2 -> yes;  restart_count 3 -> no (FAILED). */
int can_restart(Process *p)
{
    return (p->restart_count < p->max_restarts) ? 1 : 0;
}

/* Seconds to wait before restarting p.
 * Phase 3: BACKOFF - the delay doubles after every restart, so a program that
 * keeps crashing is restarted less and less often:
 *     config delay = 2  ->  waits 2 s, then 4 s, then 8 s, ... (never more than MAX_DELAY)
 * restart_count = restarts done so far (0 before the first restart). */
int get_restart_delay(Process *p)
{
    int delay = p->restart_delay;        /* first delay comes from the config file */
    int i;

    for (i = 0; i < p->restart_count; i++) {
        delay = delay * 2;               /* double once per restart already done */
        if (delay >= MAX_DELAY)
            return MAX_DELAY;            /* upper limit */
    }
    return delay;
}
