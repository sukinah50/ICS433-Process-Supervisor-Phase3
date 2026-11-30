/* health.c - Health check: detect FROZEN children (Phase 3). Owner: Sakinah
 *
 * THE PROBLEM
 *   A crashed child is easy to detect: Linux sends SIGCHLD. But a FROZEN child
 *   (stuck in a loop, waiting forever, or stopped with "kill -STOP") is still
 *   alive, so no signal ever comes. The supervisor would think it is fine.
 *
 * THE SOLUTION (pipe + thread + semaphore)
 *   1. PIPE:      each child's output (printf) goes into its own pipe
 *                 (set up in start_process() in process.c).
 *                 Every message = "I am still alive".
 *   2. THREAD:    one reader thread per child waits on that pipe. For every
 *                 message it saves the time (last_seen) and logs the message.
 *                 A thread is needed because reading a pipe WAITS until data
 *                 arrives - the main loop must never wait like that.
 *   3. SEMAPHORE: the thread WRITES last_seen, the main loop READS it, at any
 *                 moment. health_sem makes them take turns.
 *   4. CHECK:     every loop pass, check_health() looks at last_seen. If a
 *                 child was silent for more than HEALTH_TIMEOUT seconds, it is
 *                 frozen: we kill it with SIGKILL. It then dies, SIGCHLD comes,
 *                 and the EXISTING restart logic restarts it (no new restart code).
 *
 *   Rule for supervised programs: print something at least every
 *   HEALTH_TIMEOUT seconds (and fflush(stdout) after printing).
 *
 *   Who uses what:
 *     child  --writes-->  PIPE  --reads-->  reader thread  --writes-->  last_seen
 *                                                       main loop  --reads-->  last_seen
 */
#include <stdio.h>
#include <unistd.h>     /* read, close */
#include <signal.h>     /* kill, SIGKILL */
#include <time.h>
#include <pthread.h>    /* pthread_join */
#include <semaphore.h>  /* sem_wait, sem_post */

#include "supervisor.h"

/* ONE reader thread per running child. Started by start_process().
 * It lives exactly as long as its child:
 *   - child prints something -> read() returns it -> save the time, log it
 *   - child dies             -> its end of the pipe closes -> read() returns 0
 *                               (end of file) -> the loop ends -> the thread ends.
 * Reading the pipe with read(), the same way as in Lab 5. */
void *reader_thread(void *arg)
{
    Process *p = (Process *)arg;          /* the child this thread belongs to */
    char buf[256];
    int n, i;
    char *line;

    /* read() WAITS until the child writes something into the pipe */
    while ((n = read(p->out_fd, buf, sizeof buf - 1)) > 0) {
        buf[n] = '\0';                    /* make it a C string */

        sem_wait(&health_sem);            /* take the key                    */
        p->last_seen = time(NULL);        /* "this child is alive right now" */
        sem_post(&health_sem);            /* give the key back               */

        /* One read() may contain more than one line (e.g. two quick printf's).
         * Cut the text at every '\n' and log each line with the child's name. */
        line = buf;
        for (i = 0; i < n; i++) {
            if (buf[i] == '\n') {
                buf[i] = '\0';            /* end this line here */
                log_msg("[%s] %s", p->name, line);
                line = &buf[i + 1];       /* next line starts after the '\n' */
            }
        }
        if (*line != '\0')                /* text left without a '\n' at the end */
            log_msg("[%s] %s", p->name, line);
    }

    close(p->out_fd);                     /* child died: close our end of the pipe */
    return NULL;                          /* the thread ends here */
}

/* Called by the main loop on every pass (about once a second).
 * Kills every RUNNING child that has been silent for too long. */
void check_health(void)
{
    time_t now = time(NULL);
    int i;

    for (i = 0; i < proc_count; i++) {
        Process *p = &procs[i];
        time_t last;

        /* only running children that have a reader thread are checked */
        if (p->state != STATE_RUNNING || p->pid <= 0 || p->out_fd < 0)
            continue;

        sem_wait(&health_sem);            /* take the key            */
        last = p->last_seen;              /* read the shared value   */
        sem_post(&health_sem);            /* give the key back       */

        if (now - last > HEALTH_TIMEOUT) {
            log_msg("HANG %s pid=%d: no message for %lds, killing it",
                    p->name, (int)p->pid, (long)(now - last));
            kill(p->pid, SIGKILL);        /* SIGKILL also works on a stopped process */
            /* No restart here: the child now dies, SIGCHLD arrives, and
             * reap_children() + handle_exit() treat it like any crash
             * (CRASH signal=9 -> WAIT -> RESTART). */
        }
    }
}

/* Called after a child has died (by reap_children and shutdown_all).
 * Waits until its reader thread has finished. The child is dead, so its pipe
 * is closed and the thread ends almost immediately. */
void wait_reader(Process *p)
{
    if (p->out_fd < 0)                    /* -1 = this child has no reader thread */
        return;
    pthread_join(p->reader, NULL);        /* wait for the thread to end */
    p->out_fd = -1;                       /* the thread already closed the pipe */
}
