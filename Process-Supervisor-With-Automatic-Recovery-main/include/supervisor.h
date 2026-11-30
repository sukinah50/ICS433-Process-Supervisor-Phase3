/*
 * supervisor.h - The ONE shared header of the Process Supervisor.
 * Owner: Rayhanah
 *
 * Every .c file includes only this header. It contains:
 *   1. constants
 *   2. the process states and the Process struct
 *   3. the shared globals (defined once in main.c)
 *   4. the list of all functions, grouped by file and owner
 *
 * RULE: Do NOT change this file on your own branch.
 *       Ask in the group chat; Rayhanah changes it on main and tells everyone.
 */
#ifndef SUPERVISOR_H
#define SUPERVISOR_H

#include <sys/types.h>   /* pid_t        */
#include <signal.h>      /* sig_atomic_t */
#include <time.h>        /* time_t       */
#include <pthread.h>     /* pthread_t    (Phase 3: health check thread) */
#include <semaphore.h>   /* sem_t        (Phase 3: health check)        */

/* ===================== 1. Constants ===================== */
#define MAX_PROCESSES   10
#define MAX_NAME        32
#define MAX_COMMAND     256
#define MAX_ARGS        16
#define DEFAULT_CONFIG  "config/supervisor.conf"
#define LOG_FILE        "logs/supervisor.log"
#define SHUTDOWN_WAIT   3      /* seconds to wait before SIGKILL          */
#define MAX_DELAY       30     /* backoff never waits longer than this    */
#define HEALTH_TIMEOUT  5      /* seconds without a message = frozen      */

/* ===================== 2. States and the Process struct ===================== */

/* Lifecycle state of one supervised process */
typedef enum {
    STATE_RUNNING,   /* child is alive                        */
    STATE_WAITING,   /* failed, waiting for its restart delay */
    STATE_EXITED,    /* finished normally (exit code 0)       */
    STATE_FAILED,    /* failed and restart limit reached      */
    STATE_STOPPED    /* stopped by the supervisor at shutdown */
} ProcessState;

/* One supervised process */
typedef struct {
    /* filled by config (never changed after loading) */
    char name[MAX_NAME];
    char command[MAX_COMMAND];   /* e.g. "./bin/crash 2" */
    int  max_restarts;
    int  restart_delay;          /* seconds (first delay; backoff doubles it) */

    /* filled while running */
    pid_t        pid;            /* 0 = no child running        */
    ProcessState state;
    int          restart_count;  /* restarts done so far        */
    int          exit_code;      /* last exit code, -1 if none  */
    int          exit_signal;    /* last signal, 0 if none      */
    time_t       start_time;     /* when current child started  */
    time_t       restart_at;     /* when to restart (WAITING)   */

    /* Phase 3: health check (see health.c) */
    int          out_fd;         /* read end of the child's pipe, -1 = none   */
    pthread_t    reader;         /* thread that reads this pipe               */
    time_t       last_seen;      /* time of the child's last message          */
                                 /* (protected by health_sem)                 */
} Process;

/* ===================== 3. Shared globals (defined once in main.c) ===================== */
extern Process procs[MAX_PROCESSES];
extern int     proc_count;

/* Flags set by signal handlers, read by the main loop.
 * Handlers ONLY set these flags - no printf / log_msg / waitpid inside a handler. */
extern volatile sig_atomic_t child_exited;        /* SIGCHLD         */
extern volatile sig_atomic_t shutdown_requested;  /* SIGINT, SIGTERM */
extern volatile sig_atomic_t status_requested;    /* SIGUSR1         */

/* Phase 3: semaphore that protects last_seen.
 * The reader thread WRITES last_seen, the main loop READS it. */
extern sem_t health_sem;

/* ===================== 4. Functions ===================== */

/* ---- config_log.c (Sakinah): config file + logging ---- */
int  load_config(const char *filename);   /* fills procs[]; 0 ok, -1 error      */
int  log_open(const char *filename);      /* 0 ok, -1 error                     */
void log_msg(const char *format, ...);    /* like printf; adds time; screen+file */
void log_close(void);

/* ---- process.c (Rayhanah): start children, detect their end ---- */
int         start_process(Process *p);    /* pipe + fork + execvp + reader thread */
void        start_all(void);
Process    *find_by_pid(pid_t pid);       /* NULL if not ours                     */
const char *state_name(ProcessState s);   /* "RUNNING", "WAITING", ...            */
void        setup_child_signal(void);     /* SIGCHLD handler                      */
void        reap_children(void);          /* waitpid loop -> handle_exit          */

/* ---- recovery.c (Naba): decide and restart ---- */
void handle_exit(Process *p, int status); /* normal or crash? WAITING/EXITED/FAILED */
void check_restarts(void);                /* restart WAITING ones whose time came   */
int  can_restart(Process *p);             /* 1 if restart_count < max_restarts      */
int  get_restart_delay(Process *p);       /* backoff: delay, 2x delay, 4x delay ... */

/* ---- health.c (Phase 3): health check ---- */
void *reader_thread(void *arg);           /* one per child: reads its pipe          */
void  check_health(void);                 /* main loop: kill frozen children        */
void  wait_reader(Process *p);            /* join the thread after the child died   */

/* ---- main.c (Lena): status + shutdown (main loop is also here) ---- */
void setup_status_signal(void);           /* SIGUSR1 handler                        */
void print_status(void);                  /* table of all processes                 */
void setup_shutdown_signals(void);        /* SIGINT + SIGTERM handlers              */
void shutdown_all(void);                  /* SIGTERM, wait, SIGKILL, reap           */

#endif /* SUPERVISOR_H */
