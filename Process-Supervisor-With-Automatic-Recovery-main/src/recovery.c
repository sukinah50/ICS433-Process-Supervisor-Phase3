/* recovery.c - Decide what happens after a child ends.   Owner: Naba
 *
 * handle_exit():    did it end normally or crash? -> EXITED / WAITING / FAILED
 * check_restarts(): restarts every WAITING program whose wait time is over
 *
 * Restart rules:
 *   - at most max_restarts restarts (from the config file)
 *   - BACKOFF: the wait doubles after every restart: 2s, 4s, 8s ... (max 30s),
 *     so a program that keeps crashing is restarted less and less often
 */
#include <sys/wait.h>   /* WIFEXITED, WEXITSTATUS, WIFSIGNALED, WTERMSIG */
#include <time.h>

#include "supervisor.h"

/*
 * Called after an abnormal end (crash, error code, or fork failed).
 * Restarts left -> WAITING (restart later).   No restarts left -> FAILED.
 * 'static' = only used inside this file.
 */
static void schedule_restart_or_fail(Process *p)
{
    int delay = p->restart_delay;   /* the first wait comes from the config */
    int i;

    /* max_restarts = 3 means restarts number 1, 2, 3 are allowed (0 = never) */
    if (p->restart_count >= p->max_restarts) {
        p->state = STATE_FAILED;
        log_msg("FAILED %s: restart limit reached", p->name);
        return;
    }

    /* Backoff: double the wait once for every restart already done */
    for (i = 0; i < p->restart_count; i++) {
        delay = delay * 2;
        if (delay >= MAX_DELAY) {   /* never wait more than MAX_DELAY */
            delay = MAX_DELAY;
            break;
        }
    }

    p->state      = STATE_WAITING;
    p->restart_at = time(NULL) + delay;   /* the clock time to restart at */
    /* "+ 1": restart_count only goes up at the moment of the restart */
    log_msg("WAIT %s restart %d/%d in %ds",
            p->name, p->restart_count + 1, p->max_restarts, delay);
}

/*
 * Called by reap_children() for each child that ended.
 * 'status' comes from waitpid(); the W... macros read it:
 *   WIFEXITED   = it ended by itself       -> WEXITSTATUS = its exit code
 *   WIFSIGNALED = a signal killed it       -> WTERMSIG    = which signal
 */
void handle_exit(Process *p, int status)
{
    /* Normal end: exited by itself with code 0 -> done, no restart */
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
        p->exit_code   = 0;
        p->exit_signal = 0;
        p->state       = STATE_EXITED;
        log_msg("EXIT %s pid=%d code=0 (normal)", p->name, (int)p->pid);
        return;
    }

    /* Abnormal end: first record HOW it ended */
    if (WIFSIGNALED(status)) {          /* e.g. signal 11 = segmentation fault */
        p->exit_code   = -1;
        p->exit_signal = WTERMSIG(status);
        log_msg("CRASH %s pid=%d signal=%d", p->name, (int)p->pid, p->exit_signal);
    } else {                            /* error code, e.g. 1 (or 127 = exec failed) */
        p->exit_code   = WEXITSTATUS(status);
        p->exit_signal = 0;
        log_msg("CRASH %s pid=%d code=%d", p->name, (int)p->pid, p->exit_code);
    }

    /* ...then decide: restart later, or give up */
    schedule_restart_or_fail(p);
}

/*
 * Called by the main loop about once a second.
 * Restarts every WAITING program whose restart time has come.
 */
void check_restarts(void)
{
    time_t now = time(NULL);
    int i;

    if (shutdown_requested)   /* we are stopping: never start anything new */
        return;

    for (i = 0; i < proc_count; i++) {
        Process *p = &procs[i];

        if (p->state != STATE_WAITING || now < p->restart_at)
            continue;         /* not waiting, or its time has not come yet */

        p->restart_count++;
        log_msg("RESTART %s (attempt %d/%d)", p->name, p->restart_count, p->max_restarts);

        if (start_process(p) != 0)       /* could not start: treat it like a crash */
            schedule_restart_or_fail(p);
    }
}
