# Running and Testing in the Linux VirtualBox VM

## 1. One-time setup (Ubuntu VM)

```bash
sudo apt update
sudo apt install build-essential unzip
```

(The lab VM `Ubuntu22_ICS433` already has gcc but **not `make`** - this installs it.)

Copy `process-supervisor-phase2.zip` into the VM (shared folder, USB, or
`git clone` after it is pushed), then:

```bash
unzip process-supervisor-phase2.zip
cd process-supervisor
```

## 2. Build

```bash
make clean && make
```

Expected: no `warning` lines; `bin/` contains `supervisor`, `normal_exit`,
`fail_exit`, `crash`, `long_running`.

## 3. Run all tests automatically (about 60 s)

```bash
bash tests/run_tests.sh
```

Expected last line: `Summary: 6 passed, 0 failed`.
Each test's screen output is saved in `logs/T1.out` … `logs/T5b.out`.

## 4. Run each test by hand (for screenshots)

Use **two terminals**, both in the project folder. Terminal 1 runs the
supervisor; terminal 2 is for checks. Start each test with a fresh log:

```bash
rm -f logs/supervisor.log
```

**T1 - Normal exit** (wait ~5 s, then Ctrl+C)

```bash
./bin/supervisor tests/configs/t1_normal.conf
```

Look for `EXIT finisher pid=… code=0 (normal)` and `EXITED 0/2 code 0` in the final table.

**T2 - Crash + automatic restart** (wait ~8 s, then Ctrl+C)

```bash
./bin/supervisor tests/configs/t2_crash.conf
```

Look for `CRASH crasher … signal=11`, then 2 s later `RESTART crasher (attempt 1/3)` and `START crasher pid=<new pid>`.

**T3 - Restart limit** (wait ~10 s, then Ctrl+C)

```bash
./bin/supervisor tests/configs/t3_limit.conf
```

Then in terminal 2:

```bash
grep -c RESTART logs/supervisor.log
```

Expected: `2`, and the log shows `FAILED failer: restart limit reached`.

**T4 - Several processes** (let it run ~15 s)

```bash
./bin/supervisor tests/configs/t4_multi.conf
```

In terminal 2:

```bash
kill -USR1 $(pgrep -f bin/supervisor)
```

The table appears in terminal 1; `worker` keeps the same PID and `0/3`
restarts while the others crash / finish / fail. Then Ctrl+C in terminal 1.

**T5 - Graceful shutdown**

```bash
./bin/supervisor tests/configs/t5_shutdown.conf
```

After ~3 s press **Ctrl+C**. Expect `SHUTDOWN requested (signal 2)`, a
`STOP` line for each of the 3 children, all rows `STOPPED`, `Supervisor exited`.
Then in terminal 2:

```bash
ps -ef | grep "bin/" | grep -v grep
```

Expected: nothing from `./bin/...` is left.

## 5. Checking for zombie processes and CPU use

While any test is running, in terminal 2:

```bash
ps -o pid,stat,cmd --ppid $(pgrep -f bin/supervisor)
```

The `STAT` column must never show `Z` (zombie). `S` = sleeping, which is normal.

```bash
top -p $(pgrep -f bin/supervisor)
```

`%CPU` should stay at about 0.0 while the supervisor is idle (press `q` to quit).

System-wide zombie check:

```bash
ps -eo pid,ppid,stat,cmd | awk '$3 ~ /Z/'
```

Expected: no output.

## 6. Screenshots for the Phase 2 report

1. `make clean && make` - build with no warnings.
2. `bash tests/run_tests.sh` - full output with `Summary: 6 passed, 0 failed`.
3. T1 - `EXIT … code=0 (normal)` line and the final status table.
4. T2 - `CRASH … signal=11`, `WAIT`, `RESTART`, `START` with new pid (timestamps visible, 2 s apart).
5. T3 - terminal with the 3 CRASH / 2 RESTART / FAILED lines, plus `grep -c RESTART logs/supervisor.log` = 2.
6. T4 - status table from `kill -USR1` (worker same pid; other rows with restarts / EXITED / FAILED).
7. T4 - terminal 2 with `ps -o pid,stat,cmd --ppid …` showing no `Z`.
8. T4 - `top -p …` showing ~0 % CPU.
9. T5 - Ctrl+C output: SHUTDOWN, STOP lines, all STOPPED, `Supervisor exited`.
10. T5 - `ps -ef | grep "bin/" | grep -v grep` with no leftover children.
11. `cat logs/supervisor.log` - log file with timestamps.
