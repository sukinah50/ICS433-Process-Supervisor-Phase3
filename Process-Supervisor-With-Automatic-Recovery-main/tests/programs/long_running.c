/* long_running.c - Test child: runs forever, prints a line every 2 seconds.
 * Stops when it receives SIGTERM (default action).   Owner: Naba
 * Phase 3: used for the health check test - freeze it with "kill -STOP <pid>"
 * and it stops printing, so the supervisor detects it as frozen (HANG). */
#include <stdio.h>
#include <unistd.h>

int main(void)
{
    while (1) {
        printf("long_running (pid %d): alive\n", (int)getpid());
        fflush(stdout);     /* send it into the pipe right away */
        sleep(2);
    }
    return 0;   /* not reached */
}
