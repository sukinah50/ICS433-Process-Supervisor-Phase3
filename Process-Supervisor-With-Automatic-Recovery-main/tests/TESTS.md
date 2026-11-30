# Test Scenarios                                   Owner: Sakinah

Build first: `make`. Run each test from the project root.
In a second terminal during every test:

- Zombies: `ps -o pid,stat,cmd --ppid <supervisor pid>` -> no `Z` in STAT
- CPU: `top -p <supervisor pid>` -> about 0% while idle

| #  | Command | Expected | Check |
|----|---------|----------|-------|
| T1 Normal exit | `./bin/supervisor tests/configs/t1_normal.conf` | `EXIT finisher ... code=0 (normal)`, state EXITED, 0 restarts | log + status table |
| T2 Crash + restart | `./bin/supervisor tests/configs/t2_crash.conf` | `CRASH crasher ... signal=11`, `RESTART`, `START` with a new pid ~2 s later | timestamps in log |
| T3 Restart limit | `./bin/supervisor tests/configs/t3_limit.conf` | exactly 2 `RESTART` lines, then `FAILED` | `grep -c RESTART logs/supervisor.log` |
| T4 Several processes | `./bin/supervisor tests/configs/t4_multi.conf` | `worker` keeps the same pid | `kill -USR1 <pid>` for the table |
| T5 Shutdown | `./bin/supervisor tests/configs/t5_shutdown.conf`, then Ctrl+C | `STOP` for each child, `Supervisor exited` | `ps -ef \| grep bin/` shows nothing left |
| T6 Health check | `./bin/supervisor tests/configs/t6_health.conf`, then in a 2nd terminal `kill -STOP <worker pid>` | after ~6 s: `HANG worker`, `CRASH ... signal=9`, `RESTART`, `START` with a new pid | log; `ps --ppid <supervisor pid>` shows the new pid |

Tip: delete the old log before each test: `rm -f logs/supervisor.log`

Automatic runner (all scenarios, about 90 s): `bash tests/run_tests.sh`

## Results (lab VM Ubuntu 22.04 / gcc 11.4 and Ubuntu 24.04 / gcc 13.3, 2026-11-09)

| Test | Pass/Fail | Screenshot | Notes |
|------|-----------|------------|-------|
| T1 | PASS | | EXIT code=0, EXITED 0/2, no restarts |
| T2 | PASS | | CRASH signal=11, RESTART + new pid exactly 2 s later |
| T3 | PASS | | 2 RESTART lines, then FAILED 2/2 |
| T4 | PASS | | worker same pid for 15 s; no zombies |
| T5 | PASS | | Ctrl+C: 3 STOP lines, all STOPPED, no children left |

Details: `docs/PHASE2_TESTING_SUMMARY.md`.

## Phase 3 results (Ubuntu 24.04 / gcc 13.3, 2026-11-29 - re-run in the lab VM for screenshots)

| Test | Pass/Fail | Screenshot | Notes |
|------|-----------|------------|-------|
| T1 | PASS | | unchanged |
| T2 | PASS | | first wait still 2 s |
| T3 | PASS | | backoff: waits 1 s, then 2 s; then FAILED 2/2 |
| T4 | PASS | | 4 threads with 3 running children; no false HANG |
| T5 | PASS | | Ctrl+C and kill -TERM: all STOPPED, nothing left |
| T6 | PASS | | kill -STOP worker -> HANG after 6 s -> restarted with new pid |
