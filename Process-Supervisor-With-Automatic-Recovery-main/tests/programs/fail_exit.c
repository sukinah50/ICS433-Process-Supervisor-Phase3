/* fail_exit.c - Test child: sleeps N seconds, then exits with code 1 (failure).
 * Usage: ./bin/fail_exit [seconds]        Owner: Naba */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

int main(int argc, char *argv[])
{
    int seconds = (argc > 1) ? atoi(argv[1]) : 3;

    printf("fail_exit (pid %d): working for %d s\n", (int)getpid(), seconds);
    fflush(stdout);

    /* Phase 3: print once per second instead of one long sleep, so the
     * supervisor's health check sees "I am alive" messages (HEALTH_TIMEOUT = 5 s). */
    for (int i = 1; i <= seconds; i++) {
        sleep(1);
        printf("fail_exit (pid %d): still working, %d/%d s\n", (int)getpid(), i, seconds);
        fflush(stdout);             /* send it into the pipe right away */
    }
    printf("fail_exit (pid %d): failing with exit code 1\n", (int)getpid());
    fflush(stdout);
    return 1;
}
