# Phase 3 Changes

## 1. Simpler structure: 5 source files + 1 header (was 9 + 9)

| New file | Made from | Owner |
|----------|-----------|-------|
| `include/supervisor.h` | `common.h` + all 8 small headers | Rayhanah |
| `src/process.c` | `process_manager.c` + `monitor.c` | Rayhanah |
| `src/recovery.c` | `recovery.c` + `policy.c` | Naba |
| `src/config_log.c` | `config.c` + `logger.c` | Sakinah |
| `src/main.c` | `main.c` + `status.c` + `shutdown.c` | Lena |
| `src/health.c` | **new** (health check) | Sakinah |

Function names, the main loop, log wording and test configs are unchanged.

## 2. New feature: health check (course topics: pipes, threads, semaphores)

**Problem:** a frozen child (alive but stuck) sends no SIGCHLD, so Phase 2
could not detect it.

**Solution:**
- **Pipe** (`process.c`, `start_process`): `pipe()` before `fork()`; the child
  does `dup2(fd[1], 1)` so its `printf` output goes into the pipe.
- **Thread** (`health.c`, `reader_thread`): one per child, created with
  `pthread_create` after `fork`. It reads the pipe with `read()` (as in Lab 5),
  saves `last_seen = time(NULL)` and logs each line as `[name] message`. When
  the child dies the pipe closes, `read()` returns 0 and the thread ends. The main loop waits
  for it with `pthread_join` (in `reap_children`).
- **Semaphores:**
  - `health_sem` (`main.c`): protects `last_seen`. The thread writes it and
    the main loop reads it.
  - `log_sem` (`config_log.c`): several threads now call `log_msg()`, so it
    lets one thread write a whole line at a time.
- **Check** (`health.c`, `check_health`, called every loop pass): if
  `now - last_seen > HEALTH_TIMEOUT` (5 s), it logs `HANG` and sends `SIGKILL`.
  The existing crash logic restarts the child, so no new restart code was needed.

Functions used: `pipe`, `dup2`, `close`, `read`, `pthread_create`,
`pthread_join`, `sem_init`, `sem_wait`, `sem_post`, `sem_destroy`, `kill`.

## 3. Restart backoff (main objective "delays/backoff")

`schedule_restart_or_fail()` in `recovery.c` doubles the delay after every restart:
`delay_sec`, 2x, 4x ..., at most `MAX_DELAY` (30 s).
Example `failer 2 1`: waits 1 s, then 2 s.

## 4. Bug fix: shutdown wait time

`shutdown_all()` used to count three `sleep(1)` calls. Each dying child sends
SIGCHLD, which cuts `sleep()` short, so the 3-second grace period could end
after about 1 second. It now waits until a deadline (`time(NULL) + 3`).

## 5. Test programs

`crash`, `fail_exit` and `normal_exit` now print once per second instead of
one long `sleep`, so the health check does not mistake them for frozen.

## 6. Tests (run 2026-11-29, Ubuntu 24.04, gcc 13.3)

- `make`: 0 warnings.
- `bash tests/run_tests.sh`: T1, T2, T3, T4, T5, T5b, T6 all PASS (7/7).
- Extra checks:
  - 0 broken log lines.
  - Thread count stays at 1 + running children (no thread leak).
  - Invalid config and a missing program are handled as before.
  - Ctrl+C with a frozen child: KILL after exactly 3 s.
  - Built with `-fsanitize=thread`: 0 data-race warnings.

Re-run in the lab VirtualBox for the report screenshots.

## 7. Limitations

- Every supervised program must print at least every 5 s, or it is treated as frozen.
- Only `stdout` goes through the pipe; `stderr` still goes to the screen.
- SIGCHLD may be delivered to a reader thread instead of the main thread. The
  main loop then notices the crash at its next pass (at most about 1 s later).
