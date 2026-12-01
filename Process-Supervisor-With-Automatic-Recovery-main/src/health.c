/* health.c - Find FROZEN children and kill them.   Owner: Sakinah
 *
 * THE PROBLEM
 *   When a child crashes, Linux tells us (SIGCHLD). But a FROZEN child
 *   (endless loop, stuck, or paused with "kill -STOP") is still alive,
 *   so no signal ever comes. We need another way to notice it.
 *
 * THE IDEA: "a child that talks is alive"
 *   1. PIPE:      every child's output (printf) goes into its own pipe
 *                 (set up in start_process).
 *   2. THREAD:    one reader thread per child reads that pipe. For every
 *                 message it saves the time in last_seen and logs the message.
 *                 (Reading a pipe WAITS for data, so it needs its own thread;
 *                 the main loop must never wait like that.)
 *   3. SEMAPHORE: the thread WRITES last_seen and the main loop READS it,
 *                 maybe at the same moment. health_sem makes them take turns.
 *   4. CHECK:     check_health() runs every second. Silent for more than
 *                 HEALTH_TIMEOUT seconds -> frozen -> kill it with SIGKILL.
 *                 It then dies like a crash, and the normal restart code
 *                 restarts it. No extra restart code needed.
 *
 *   child --printf--> PIPE --read--> reader thread --writes--> last_seen
 *                                       main loop   --reads--> last_seen
 *
 *   Rule for supervised programs: print something at least every
 *   HEALTH_TIMEOUT seconds, and call fflush(stdout) after printing.
 */
#include <stdio.h>
#include <unistd.h>     /* read, close   */
#include <signal.h>     /* kill, SIGKILL */
#include <time.h>

#include "supervisor.h"

/*
 * The reader thread: one per running child, started by start_process().
 *   child prints something -> read() gets it -> save the time, log it
 *   child dies             -> the pipe closes -> read() returns 0 -> thread ends
 */
void *reader_thread(void *arg)
{
    Process *p = (Process *)arg;   /* the child this thread watches */
    char buf[256], *line;
    int  n, i;

    /* read() waits here until the child writes something */
    while ((n = read(p->out_fd, buf, sizeof buf - 1)) > 0) {
        buf[n] = '\0';             /* make it a C string */

        sem_wait(&health_sem);     /* take my turn                 */
        p->last_seen = time(NULL); /* "this child is alive now"     */
        sem_post(&health_sem);     /* done                          */

        /* One read() can hold several lines. Log each line separately,
         * with the child's name in front: "[worker] hello". */
        line = buf;
        for (i = 0; i < n; i++) {
            if (buf[i] == '\n') {
                buf[i] = '\0';             /* end the line here       */
                log_msg("[%s] %s", p->name, line);
                line = &buf[i + 1];        /* next line starts after it */
            }
        }
        if (*line != '\0')                 /* a last piece without '\n' */
            log_msg("[%s] %s", p->name, line);
    }

    close(p->out_fd);              /* child is gone: close our end */
    return NULL;                   /* the thread ends */
}

/*
 * Called by the main loop every second.
 * Kills every RUNNING child that has been silent for too long.
 */
void check_health(void)
{
    time_t now = time(NULL), last;
    int i;

    for (i = 0; i < proc_count; i++) {
        Process *p = &procs[i];

        /* only running children that have a reader thread */
        if (p->state != STATE_RUNNING || p->pid <= 0 || p->out_fd < 0)
            continue;

        sem_wait(&health_sem);     /* read last_seen safely */
        last = p->last_seen;
        sem_post(&health_sem);

        if (now - last > HEALTH_TIMEOUT) {
            log_msg("HANG %s pid=%d: no message for %lds, killing it",
                    p->name, (int)p->pid, (long)(now - last));
            /* SIGKILL works even on a paused process. The child dies,
             * SIGCHLD comes, and it is handled like any crash:
             * CRASH signal=9 -> WAIT -> RESTART. */
            kill(p->pid, SIGKILL);
        }
    }
}
