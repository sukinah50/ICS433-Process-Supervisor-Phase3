# Recovery Manager (Features 3 and 4)

Owner: Naba. Files: `src/recovery.c` (Phase 3: also holds the restart rules
from the old `policy.c`), declared in `include/supervisor.h`; `tests/programs/`.

The Recovery Manager decides **how** a child ended and what happens next.
It follows the shared contract (now `include/supervisor.h`, sections B5, B6, C2, C3).
The earlier provisional interface (`recovery_process_t`, restart callback and
`tests/test_recovery.c` unit tests) was replaced by the agreed contract in
Phase 2; it is still available in the Git history.

## `handle_exit(Process *p, int status)`

Called by `reap_children()` (monitor) for each reaped child, while `p->pid`
still holds the dead child's pid (so it can be logged).

| Condition | Fields set | Log |
|-----------|-----------|-----|
| `WIFEXITED && WEXITSTATUS == 0` | `exit_code = 0`, `exit_signal = 0`, state `EXITED` | `EXIT name pid=N code=0 (normal)` |
| `WIFSIGNALED` | `exit_code = -1`, `exit_signal = WTERMSIG` | `CRASH name pid=N signal=S` |
| non-zero exit | `exit_code = WEXITSTATUS`, `exit_signal = 0` | `CRASH name pid=N code=C` |

After an abnormal end (`schedule_restart_or_fail`): if `restart_count < max_restarts` -> state `WAITING`,
`restart_at = time(NULL) + delay` (Phase 3 backoff: delay, 2x, 4x ... max 30 s),
log `WAIT name restart k/max in Ds`;
otherwise state `FAILED`, log `FAILED name: restart limit reached`.

## `check_restarts(void)`

Called every loop pass. Returns immediately if `shutdown_requested` is set.
For each `WAITING` process with `time(NULL) >= restart_at`: `restart_count++`,
log `RESTART name (attempt k/max)`, `start_process(p)`. If the fork fails, the
same rule as a crash is applied (wait again or `FAILED`).

## Test programs

| Program | Behaviour | Used in |
|---------|-----------|---------|
| `normal_exit N` | prints every 1 s for N s, exit 0 | T1, T4 |
| `fail_exit N` | prints every 1 s for N s, exit 1 | T3, T4 |
| `crash N` | prints every 1 s for N s, `raise(SIGSEGV)` | T2, T4, T5 |
| `long_running` | prints "alive" every 2 s forever | T4, T5, T6 |
