/*
 * supervisor.h - The ONE shared header of the Process Supervisor.   Owner: Rayhanah
 *
 * Every .c file includes only this header. It has 4 parts:
 *   1. constants (limits and file names)
 *   2. the Process struct: everything we know about one supervised program
 *   3. the shared global variables (created once, in main.c)
 *   4. the list of all functions, grouped by file
 */
#ifndef SUPERVISOR_H
#define SUPERVISOR_H

#include <stdio.h>       /* FILE         */
#include <sys/types.h>   /* pid_t        */
#include <signal.h>      /* sig_atomic_t */
#include <time.h>        /* time_t       */
#include <pthread.h>     /* pthread_t    */
#include <semaphore.h>   /* sem_t        */

/* ===================== 1. Constants ===================== */
#define MAX_PROCESSES   10     /* at most 10 programs in the config file     */
#define MAX_NAME        32     /* longest name (31 chars + '\0')             */
#define MAX_COMMAND     256    /* longest command line                       */
#define MAX_ARGS        16     /* most words in one command                  */
#define DEFAULT_CONFIG  "config/supervisor.conf"
#define LOG_FILE        "logs/supervisor.log"
#define SHUTDOWN_WAIT   3      /* seconds to wait after SIGTERM before SIGKILL */
#define MAX_DELAY       30     /* restart delay never grows above 30 seconds   */
#define HEALTH_TIMEOUT  5      /* seconds without any output = child is frozen */

/* ===================== 2. The Process struct ===================== */

/* The 5 states a supervised program can be in */
typedef enum {
    STATE_RUNNING,   /* child is alive                              */
    STATE_WAITING,   /* it failed and waits for its restart time    */
    STATE_EXITED,    /* it finished normally (exit code 0)          */
    STATE_FAILED,    /* it failed too often: we gave up             */
    STATE_STOPPED    /* stopped by us (not started yet, or shutdown) */
} ProcessState;

/* Everything we know about ONE supervised program (one row of the table) */
typedef struct {
    /* --- from the config file (never change) --- */
    char name[MAX_NAME];
    char command[MAX_COMMAND];   /* e.g. "./bin/crash 2"                    */
    int  max_restarts;           /* how many restarts are allowed           */
    int  restart_delay;          /* first wait in seconds (doubles later)   */

    /* --- change while the supervisor runs --- */
    pid_t        pid;            /* pid of the running child, 0 = none      */
    ProcessState state;
    int          restart_count;  /* restarts done so far                    */
    int          exit_code;      /* last exit code, -1 = none               */
    int          exit_signal;    /* last killing signal, 0 = none           */
    time_t       start_time;     /* when the current child started          */
    time_t       restart_at;     /* when to restart it (state WAITING)      */

    /* --- health check (see health.c) --- */
    int          out_fd;         /* our end of the child's pipe, -1 = none  */
    pthread_t    reader;         /* the thread that reads that pipe         */
    time_t       last_seen;      /* time of the child's last message        */
                                 /* (protected by health_sem)               */
} Process;

/* ===================== 3. Shared globals (created in main.c) ===================== */
extern Process procs[MAX_PROCESSES];   /* the process table              */
extern int     proc_count;             /* how many rows are used         */

/* Flags. A signal handler only SETS one of these; the main loop does the work.
 * 'volatile sig_atomic_t' = safe to change inside a signal handler. */
extern volatile sig_atomic_t child_exited;        /* SIGCHLD: a child ended   */
extern volatile sig_atomic_t shutdown_requested;  /* SIGINT/SIGTERM: stop     */
extern volatile sig_atomic_t status_requested;    /* SIGUSR1: print the table */

/* The log file and its semaphore (only one thread may write a line at a time) */
extern FILE  *log_file;
extern sem_t  log_sem;

/* Semaphore for last_seen: reader threads WRITE it, the main loop READS it */
extern sem_t health_sem;

/* ===================== 4. Functions ===================== */

/* config_log.c (Sakinah) */
int  load_config(const char *filename);    /* config file -> procs[]; 0 ok, -1 error */
void log_msg(const char *format, ...);     /* like printf, adds the time; screen + file */

/* process.c (Rayhanah) */
int  start_process(Process *p);            /* pipe + fork + exec + reader thread     */
void reap_children(int shutting_down);     /* collect dead children (no zombies)     */

/* recovery.c (Naba) */
void handle_exit(Process *p, int status);  /* normal exit or crash? what next?       */
void check_restarts(void);                /* restart WAITING ones whose time came   */

/* health.c (Sakinah) */
void *reader_thread(void *arg);            /* one per child: reads its output        */
void  check_health(void);                  /* kill children that stopped talking     */

/* main.c (Lena) */
void print_status(void);                   /* the status table                       */
void shutdown_all(void);                   /* SIGTERM, wait, SIGKILL, collect all    */

#endif /* SUPERVISOR_H */
