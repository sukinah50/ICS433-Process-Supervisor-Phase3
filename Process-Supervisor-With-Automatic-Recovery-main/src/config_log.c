/* config_log.c - Reading the config file + timestamped logging. Owner: Sakinah
 *
 * Part 1: load_config()  - reads the config file into procs[].
 * Part 2: log_open(), log_msg(), log_close() - every event is printed as
 *         "[YYYY-MM-DD HH:MM:SS] message" on the screen AND in logs/supervisor.log.
 * (Phase 3: config.c and logger.c were merged into this one file.) */
#include <stdio.h>
#include <string.h>
#include <stdarg.h>   /* va_list, va_start, va_end: variable-argument functions */
#include <time.h>
#include <semaphore.h>

#include "supervisor.h"

/* ======================================================================
 * Part 1: configuration
 * ====================================================================== */

/*
 * Config line format (one process per line):
 *     name  max_restarts  delay_sec  command [args...]
 * Lines starting with '#' and blank lines are skipped.
 * Fills procs[] and proc_count. Returns 0 on success, -1 on any error.
 *
 * Example line:   crasher 3 2 ./bin/crash 3
 *   name="crasher"  max_restarts=3  delay=2s  command="./bin/crash 3"
 *
 * Design: the function stops at the FIRST bad line and reports its line
 * number, so the user can fix the file quickly. All buffers are fixed-size
 * (no malloc), and every copy is length-checked first.
 */
int load_config(const char *filename)
{
    FILE *fp;
    char line[512];      /* one line of the file (longer lines are cut by fgets) */
    int line_no = 0;     /* current line number, used in error messages          */

    fp = fopen(filename, "r");
    if (fp == NULL) {
        log_msg("ERROR: cannot open config file %s", filename);
        return -1;
    }

    proc_count = 0;      /* start with an empty table */
    while (fgets(line, sizeof line, fp) != NULL) {
        char name[MAX_NAME];            // box hold the name of the process
        int max, delay, pos = 0;   /* pos = how many characters sscanf consumed */
        char *cmd, *start = line;  //
        size_t len;
        Process *p;

        line_no++;

        /* remove trailing newline, carriage return (Windows) and spaces */
        len = strlen(line);  /// the length of the line read from the config file
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r' ||
                           line[len - 1] == ' '  || line[len - 1] == '\t'))
            line[--len] = '\0';

        /* skip leading spaces, blank lines and comments */
        while (*start == ' ' || *start == '\t')
            start++;
        if (*start == '\0' || *start == '#')
            continue;

        /* Parse "name max delay " and remember (via %n) where the command starts.
         * %31s limits the name to 31 chars so it always fits in name[MAX_NAME].
         * We need exactly 3 conversions, otherwise the line is malformed. */
        if (sscanf(start, "%31s %d %d %n", name, &max, &delay, &pos) != 3 || pos == 0) {
            log_msg("ERROR: %s line %d: expected 'name max_restarts delay command'",
                    filename, line_no);
            fclose(fp);
            return -1;
        }
        cmd = start + pos;      /* everything after the 3 fields = the command line */

        /* ---- validation: reject bad values with a clear message ---- */
        if (max < 0 || delay < 0) { //negative numbers are not allowed for max_restarts and delay   
            log_msg("ERROR: %s line %d: negative numbers are not allowed", filename, line_no);
            fclose(fp);
            return -1;
        }
        if (*cmd == '\0') {     // no command given
            log_msg("ERROR: %s line %d: missing command", filename, line_no);
            fclose(fp);
            return -1;
        }
        if (strlen(cmd) >= MAX_COMMAND) {         // command too long for the buffer
            log_msg("ERROR: %s line %d: command too long", filename, line_no);
            fclose(fp);
            return -1;
        }
        if (proc_count >= MAX_PROCESSES) {         // too many processes defined in the config file
            log_msg("ERROR: %s line %d: more than %d processes", filename, line_no,
                    MAX_PROCESSES);
            fclose(fp);
            return -1;
        }

        /* fill the next table entry (via a pointer, rule 4) */
        p = &procs[proc_count];
        memset(p, 0, sizeof *p);            /* start from a clean, all-zero entry */
        strcpy(p->name, name);              /* name fits: %31s */
        strcpy(p->command, cmd);            /* length checked above */
        p->max_restarts  = max;
        p->restart_delay = delay;
        p->pid           = 0;               /* 0 = no child yet */
        p->state         = STATE_STOPPED;   /* not started yet */
        p->restart_count = 0;
        p->exit_code     = -1;              /* -1 = no exit recorded yet */
        p->exit_signal   = 0;
        p->out_fd        = -1;              /* -1 = no pipe / no reader thread yet */
        proc_count++;
    }

    fclose(fp);

    /* An empty (or comments-only) file is an error: nothing to supervise. */
    if (proc_count == 0) {
        log_msg("ERROR: %s contains no processes", filename);
        return -1;
    }
    return 0;
}


/* ======================================================================
 * Part 2: logging
 * ====================================================================== */

/* The open log file. 'static' = private to this file;
 * other modules can only use log_msg(). */
static FILE *log_file = NULL;

/* Phase 3: semaphore for the log.
 * Now several THREADS call log_msg() (the main loop and one reader thread per
 * child). One log line is written in several pieces (time, message, newline),
 * so two threads writing at the same moment could mix their pieces into one
 * broken line. The semaphore lets only ONE thread write at a time.
 * Value 1 = free, 0 = someone is writing. */
static sem_t log_sem;

/* Opens the log file in append mode so old runs are kept. */
int log_open(const char *filename)
{
    log_file = fopen(filename, "a");     /* "a" = append, never overwrite */
    if (log_file == NULL) {
        perror("log_open");              /* prints the system's reason (e.g. no logs/ folder) */
        return -1;
    }
    sem_init(&log_sem, 0, 1);            /* 0 = shared between threads, 1 = start free */
    return 0;
}

/* Prints "[YYYY-MM-DD HH:MM:SS] message" to the screen and to the log file.
 * Used exactly like printf (no "\n" needed at the end).
 *
 * Fixed wording elsewhere in the project (START, CRASH, WAIT, RESTART, FAILED,
 * STOP ...) makes the log easy to test with grep. */
void log_msg(const char *format, ...)
{
    char stamp[32];
    time_t now;
    struct tm *tm_now;
    va_list args;                            /* holds the "..." arguments */

    sem_wait(&log_sem);                      /* wait for my turn (take the "key") */
    /* Taken BEFORE localtime(): localtime() uses one shared buffer, so it is
     * also unsafe if two threads call it at the same moment. */

    now = time(NULL);                        /* seconds since 1970 */
    tm_now = localtime(&now);                /* broken-down local time */
    strftime(stamp, sizeof stamp, "%Y-%m-%d %H:%M:%S", tm_now);

    /* 1) screen */
    printf("[%s] ", stamp);
    va_start(args, format);
    vprintf(format, args);                   /* printf variant that takes a va_list */
    va_end(args);
    printf("\n");
    fflush(stdout);                          /* show the line immediately */

    /* 2) file (a va_list can only be used once, so start it again) */
    if (log_file != NULL) {
        fprintf(log_file, "[%s] ", stamp);
        va_start(args, format);
        vfprintf(log_file, format, args);
        va_end(args);
        fprintf(log_file, "\n");
        fflush(log_file);   /* flush every line so nothing is lost */
    }

    sem_post(&log_sem);                      /* done: next thread may write */
}

/* Closes the log file (safe to call twice). */
void log_close(void)
{
    if (log_file != NULL) {
        fclose(log_file);
        sem_destroy(&log_sem);
    }
    log_file = NULL;
}
