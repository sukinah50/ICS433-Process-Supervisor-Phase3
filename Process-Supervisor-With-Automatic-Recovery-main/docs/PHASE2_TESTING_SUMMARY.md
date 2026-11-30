# Phase 2 Testing Summary

Environments (both on 2026-11-09, `bash tests/run_tests.sh`):

| Machine | Compiler | Build | Result |
|---------|----------|-------|--------|
| Lab VM `Ubuntu22_ICS433` (VirtualBox, Ubuntu 22.04) | gcc 11.4.0 | gcc commands from the Makefile (`make` not installed in the VM) - 0 warnings | **6/6 passed** (twice) |
| Ubuntu 24.04 (WSL2) | gcc 13.3.0 | `make` - 0 warnings | **6/6 passed** |

T5b is an extra `kill -TERM` variant of T5. The table below shows the WSL2 run;
the VM run gave the same results (VM T2: crash 16:07:05, restart 16:07:07).

| # | Scenario | Expected | Actual | Result |
|---|----------|----------|--------|--------|
| T1 | Normal exit (`normal_exit 3`) | `EXIT finisher ... code=0 (normal)`, state EXITED, 0 restarts | `EXIT finisher pid=… code=0 (normal)`; table `finisher - EXITED 0/2 code 0`; no CRASH/RESTART; no zombies | PASS |
| T2 | Crash + restart (`crash 3`, delay 2) | `CRASH signal=11`, `RESTART`, `START` with a new pid ~2 s later | `CRASH crasher pid=455 signal=11` at 15:38:04, `RESTART (attempt 1/3)` + `START crasher pid=459` at 15:38:06 (exactly 2 s) | PASS |
| T3 | Restart limit (`fail_exit 2`, max 2) | exactly 2 `RESTART`, then `FAILED` | 3 × `CRASH … code=1`, `grep -c RESTART` = 2, `FAILED failer: restart limit reached`; table `FAILED 2/2 code 1` | PASS |
| T4 | Four processes | worker keeps the same pid while others crash / finish | worker started once, still `RUNNING 0/3` after 15 s with same pid; crasher restarted 3/3; finisher EXITED; failer FAILED 2/2; `kill -USR1` printed the table; no zombies at 7 s and 15 s | PASS |
| T5 | Ctrl+C shutdown | `STOP` for each child, `Supervisor exited`, nothing left | `SHUTDOWN requested (signal 2)`, 3 × `STOP`, all rows STOPPED, no RESTART, exit status 0, all 3 child pids gone | PASS |
| T5b | `kill -TERM <supervisor>` | same as T5 | `SHUTDOWN requested (signal 15)`, 3 × `STOP`, no child left | PASS |

## Extra checks (run manually, not part of T1-T5)

| Check | Result |
|-------|--------|
| Missing config file / negative number / missing command / 11 processes | Clear `ERROR:` line with line number, exit status 1 |
| Config with Windows `\r\n` line endings and `#` comments | Parsed correctly |
| Command that does not exist | Child `_exit(127)` -> `CRASH … code=127` -> restarted -> `FAILED` |
| `max_restarts = 0` | `FAILED` right after the first failure, never restarted |
| Child that ignores SIGTERM | `STOP`, then after 3 s `KILL stubborn pid=…`, child gone |
| `ps -o pid,stat,cmd --ppid <sup>` during T4 | Only `S` (sleeping) children, no `Z` |
| `ps -o %cpu -p <sup>` while idle | 0.0 % |

## Remaining issues / limitations

* `make` is not installed in the lab VM; run `sudo apt install make` there
  before taking the `make` screenshot. The code itself was built and tested in the VM.
* During the first VM run the VM clock jumped ~17 hours forward (VirtualBox
  time sync after the VM was idle). Because delays use `time(NULL)` (wall
  clock), a forward jump makes a waiting restart happen early, and a backward
  jump would delay it. Tests still passed. Phase 3 fix: use
  `clock_gettime(CLOCK_MONOTONIC)` for `start_time` / `restart_at`.
* Timing is whole seconds (`sleep(1)` + `time(NULL)`): delays are accurate to
  about ±1 s. This is the deliberate simplification from contract section D.
* Delay is fixed and the restart count never resets (backoff left for Phase 3).
* Commands are split on spaces only (no quoting or shell features).
* The supervisor keeps running after all children have finished, until
  Ctrl+C or `kill` (as agreed in the contract).
