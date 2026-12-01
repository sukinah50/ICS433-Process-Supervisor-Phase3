/* config_log.c - Read the config file + write log lines.   Owner: Sakinah
 *
 * load_config(): reads the config file and fills the process table procs[].
 * log_msg():     prints "[YYYY-MM-DD HH:MM:SS] message" on the screen
 *                AND appends the same line to logs/supervisor.log.
 */
#include <stdio.h>
#include <string.h>
#include <stdarg.h>   /* va_list: lets log_msg take "..." arguments like printf */
#include <time.h>

#include "supervisor.h"

/*
 * Reads the config file. Each line describes one program:
 *
 *     name  max_restarts  delay_sec  command [args...]
 *     crasher   3            2       ./bin/crash 3
 *
 * Blank lines and lines starting with '#' are skipped.
 * Stops at the FIRST bad line and says which line it was.
 * Returns 0 if everything is fine, -1 on any error.
 */
int load_config(const char *filename)
{
    char line[512];        /* one line of the file                   */
    char error[64] = "";   /* stays empty while every line is fine   */
    int  line_no = 0;      /* current line number (for the message)  */
    FILE *fp = fopen(filename, "r");

    if (fp == NULL) {
        log_msg("ERROR: cannot open config file %s", filename);
        return -1;
    }

    proc_count = 0;
    while (error[0] == '\0' && fgets(line, sizeof line, fp) != NULL) {
        char name[MAX_NAME], *start = line, *cmd;
        int  max, delay, pos = 0, ok;
        size_t len = strlen(line);
        Process *p;

        line_no++;

        /* Remove the newline (and \r or spaces) at the end of the line */
        while (len > 0 && strchr("\n\r \t", line[len - 1]) != NULL)
            line[--len] = '\0';

        /* Skip spaces at the start; skip blank lines and # comments */
        while (*start == ' ' || *start == '\t')
            start++;
        if (*start == '\0' || *start == '#')
            continue;

        /* Read the 3 fields "name max delay".
         * %31s: at most 31 chars, so the name always fits in name[32].
         * %n:   stores HOW MANY characters were read -> the command starts there. */
        ok  = (sscanf(start, "%31s %d %d %n", name, &max, &delay, &pos) == 3 && pos > 0);
        cmd = start + pos;   /* the rest of the line is the command */

        /* Check the line. On the first problem, remember the message;
         * the while condition then stops the loop. */
        if (!ok)
            snprintf(error, sizeof error, "expected 'name max_restarts delay command'");
        else if (max < 0 || delay < 0)
            snprintf(error, sizeof error, "negative numbers are not allowed");
        else if (*cmd == '\0')
            snprintf(error, sizeof error, "missing command");
        else if (strlen(cmd) >= MAX_COMMAND)
            snprintf(error, sizeof error, "command too long");
        else if (proc_count >= MAX_PROCESSES)
            snprintf(error, sizeof error, "more than %d processes", MAX_PROCESSES);
        else {
            /* The line is good: fill the next row of the table */
            p = &procs[proc_count++];
            memset(p, 0, sizeof *p);      /* start from all zeros */
            strcpy(p->name, name);
            strcpy(p->command, cmd);      /* length was checked above */
            p->max_restarts  = max;
            p->restart_delay = delay;
            p->state         = STATE_STOPPED;  /* not started yet          */
            p->exit_code     = -1;             /* -1 = no exit seen yet    */
            p->out_fd        = -1;             /* -1 = no pipe/thread yet  */
        }
    }
    fclose(fp);

    if (error[0] != '\0') {
        log_msg("ERROR: %s line %d: %s", filename, line_no, error);
        return -1;
    }
    if (proc_count == 0) {   /* empty file: nothing to supervise */
        log_msg("ERROR: %s contains no processes", filename);
        return -1;
    }
    return 0;
}

/*
 * Works like printf (no "\n" needed). Example:
 *     log_msg("START %s pid=%d", p->name, pid);
 *     -> [2026-12-01 10:00:00] START worker pid=1234     (screen and log file)
 *
 * Several THREADS call log_msg at the same time (main loop + one reader
 * thread per child). A line is written in pieces, so two threads could mix
 * their pieces. The semaphore log_sem lets only ONE thread write at a time.
 */
void log_msg(const char *format, ...)
{
    char stamp[32];
    time_t now;
    va_list args;                     /* the "..." arguments */

    sem_wait(&log_sem);               /* wait for my turn */

    /* Make the time stamp. (localtime is also not thread-safe, so it is
     * inside the semaphore too.) */
    now = time(NULL);
    strftime(stamp, sizeof stamp, "%Y-%m-%d %H:%M:%S", localtime(&now));

    /* 1) the screen */
    printf("[%s] ", stamp);
    va_start(args, format);
    vprintf(format, args);            /* vprintf = printf that takes a va_list */
    va_end(args);
    printf("\n");
    fflush(stdout);                   /* show it right now */

    /* 2) the log file (a va_list can be used only once, so start it again) */
    if (log_file != NULL) {
        fprintf(log_file, "[%s] ", stamp);
        va_start(args, format);
        vfprintf(log_file, format, args);
        va_end(args);
        fprintf(log_file, "\n");
        fflush(log_file);             /* save it right now */
    }

    sem_post(&log_sem);               /* my turn is over */
}
