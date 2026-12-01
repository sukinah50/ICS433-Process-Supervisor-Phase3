# Process Supervisor with Automatic Recovery

ICS 433 Operating Systems Lab - Group #2
Lena Ashqar · Sakinah Bo Mouza · Rayhanah Alobaid · Naba Alali

A Linux program in C that starts several child processes, detects when they
exit, crash or **freeze**, restarts failed ones (with a restart limit and a
growing delay), logs every event, shows a status table, and shuts everything
down cleanly without leaving zombie processes.

> Status: **Phase 3.** Code simplified to 5 source files + 1 header; added a
> health check (pipe + thread + semaphore) and restart backoff. Test scenarios
> T1-T6 pass - see `tests/TESTS.md` and `docs/PHASE3_CHANGES.md`.

## Build and run (Linux only)

```bash
sudo apt install build-essential             # gcc + make (once)
make                                         # builds bin/supervisor + 4 test programs, creates logs/
./bin/supervisor config/supervisor.conf      # or: make run
make clean                                   # removes bin/, build/, logs/
```

While it runs (in another terminal):

```bash
pgrep -f bin/supervisor            # find the supervisor pid
kill -USR1 <supervisor pid>        # print the status table
kill -TERM <supervisor pid>        # graceful shutdown (or press Ctrl+C)
```

Run all test scenarios automatically (about 60 seconds):

```bash
make && bash tests/run_tests.sh
```

Do not compile on Windows - `fork`, `unistd.h` and signals only exist on Linux.

## How it works

One C program, one global process table (`procs[]`), one main loop:

```text
start all    ->  while (!shutdown_requested) {
                     if (child_exited)     reap_children(0);  // waitpid loop -> handle_exit()
                     check_health();                          // kill children that froze (Phase 3)
                     check_restarts();                        // restart WAITING ones whose delay passed
                     if (status_requested) print_status();
                     sleep(1);                                // 0% CPU; any signal wakes it early
                 }
                 shutdown_all();                              // SIGTERM, wait 3 s, SIGKILL, reap
```

Signal handlers (SIGCHLD, SIGINT, SIGTERM, SIGUSR1) only set a flag; the loop
does the real work. Process states: `RUNNING`, `WAITING` (restart scheduled),
`EXITED` (exit code 0), `FAILED` (restart limit reached), `STOPPED` (by shutdown).

* **Normal** exit = exit code 0 -> no restart.
* **Abnormal** exit = non-zero exit code or killed by a signal -> restart if
  `restart_count < max_restarts`; otherwise `FAILED`.
* **Backoff:** the wait doubles after every restart: `delay_sec`, 2x, 4x ...
  (at most 30 s).

## Phase 3: health check (pipe + thread + semaphore)

A crashed child sends SIGCHLD, but a **frozen** child (stuck, or stopped with
`kill -STOP`) is still alive, so no signal ever comes. To detect it:

```text
child --writes--> PIPE --reads--> reader thread --writes--> last_seen <--reads-- main loop
                                                            (semaphore protects this)
```

1. **Pipe:** each child's output (`printf`) goes into its own pipe (`pipe` + `dup2`).
2. **Thread:** one reader thread per child waits on the pipe. For every line it
   saves the time (`last_seen`) and logs the line as `[name] message`.
3. **Semaphore:** `health_sem` protects `last_seen` (thread writes, main loop
   reads); `log_sem` makes threads take turns writing log lines.
4. **Check:** if a child sent nothing for more than 5 s (`HEALTH_TIMEOUT`), the
   main loop logs `HANG` and kills it; the normal crash logic then restarts it.

Rule: a supervised program must print something at least every 5 seconds.

## Config file format

```text
# name      max_restarts  delay_sec  command [args...]
worker      3             1          ./bin/long_running
crasher     3             2          ./bin/crash 3
finisher    2             1          ./bin/normal_exit 5
failer      2             1          ./bin/fail_exit 4
```

`#` lines and blank lines are skipped; Windows `\r\n` line endings are accepted.
Negative numbers, missing commands and more than 10 processes are rejected.

## Log output

Every event, and every line a child prints, goes to the screen and to
`logs/supervisor.log`:

```text
[2026-11-29 16:09:06] [worker] long_running (pid 552): alive
[2026-11-29 16:09:12] HANG worker pid=552: no message for 6s, killing it
[2026-11-29 16:09:12] CRASH worker pid=552 signal=9
[2026-11-29 16:09:12] WAIT worker restart 1/3 in 1s
[2026-11-29 16:09:13] RESTART worker (attempt 1/3)
[2026-11-29 16:09:13] START worker pid=562
```

## Folder structure and ownership

| Path | Purpose | Owner |
|------|---------|-------|
| `include/supervisor.h` | The only header: struct, states, globals, all functions | Rayhanah |
| `src/process.c` | pipe + fork + execvp, SIGCHLD handler, waitpid loop (no zombies) | Rayhanah |
| `Makefile` | Build | Rayhanah |
| `src/recovery.c` | Normal vs abnormal exit, restart limit, backoff delay, restarting | Naba |
| `tests/programs/` | Child programs: normal_exit, fail_exit, crash, long_running | Naba |
| `src/config_log.c` | Read the config file; timestamped log (with log semaphore) | Sakinah |
| `src/health.c` | Phase 3: reader thread + health check (frozen children) | Sakinah |
| `config/`, `tests/configs/`, `tests/TESTS.md` | Configs and test scenarios | Sakinah |
| `src/main.c` | Main loop, status table (SIGUSR1), graceful shutdown | Lena |
| `README.md`, report | Documentation | Lena |
| `tests/run_tests.sh` | Automatic runner for T1-T6 | shared |
| `docs/` | Test summaries, VirtualBox guide, recovery notes | shared |

## Team rules (short version)

1. Signal handlers only set a flag. All real work happens in the main loop.
2. `int` functions return `0` = success, `-1` = error.
3. Only `main()` calls `exit()`. A child whose `execvp` fails calls `_exit(127)`.
4. Only edit your own files. Changes to `supervisor.h` go through Rayhanah.
5. Fix all compiler warnings before pushing.

## Known limitations (deliberate, see contract section D)

* Restart delays and uptimes are accurate to about +-1 second (`sleep(1)` loop
  with `time(NULL)`); crash detection itself is immediate.
* The restart count is never reset, even after a long healthy run.
* Health check: a program that prints nothing for 5 s is treated as frozen,
  so every supervised program must print regularly and `fflush(stdout)`.
* Only `stdout` goes through the pipe; `stderr` still goes to the screen.
* Commands are split on spaces only - no quotes, pipes or shell syntax.
* The status table is printed to the screen only; the log file has every event.

## Tests

See `tests/TESTS.md` (scenarios T1-T6), `tests/run_tests.sh` (automatic runner)
and `docs/VIRTUALBOX_GUIDE.md` (manual steps + screenshots for the report).
