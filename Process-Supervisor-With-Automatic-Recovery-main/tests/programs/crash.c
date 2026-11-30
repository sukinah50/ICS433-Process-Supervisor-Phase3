/* crash.c - Test child: sleeps N seconds, then crashes (segmentation fault).
 * Usage: ./bin/crash [seconds]            Owner: Naba */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <signal.h>

int main(int argc, char *argv[])
{
    int seconds = (argc > 1) ? atoi(argv[1]) : 3;

    printf("crash (pid %d): running for %d s, then crashing\n", (int)getpid(), seconds);
    fflush(stdout);

    /* Phase 3: print once per second instead of one long sleep, so the
     * supervisor's health check sees "I am alive" messages (HEALTH_TIMEOUT = 5 s). */
    for (int i = 1; i <= seconds; i++) {
        sleep(1);
        printf("crash (pid %d): still working, %d/%d s\n", (int)getpid(), i, seconds);
        fflush(stdout);             /* send it into the pipe right away */
    }
    printf("crash (pid %d): raising SIGSEGV\n", (int)getpid());
    fflush(stdout);
    raise(SIGSEGV);     /* the supervisor should log "CRASH ... signal=11" */
    return 0;           /* not reached */
}
