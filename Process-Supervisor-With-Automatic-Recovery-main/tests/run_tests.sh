#!/bin/bash
# run_tests.sh - Runs test scenarios T1-T6 automatically and checks the log.
# Usage (from the project root, after "make"):   bash tests/run_tests.sh
# Each test's full output is saved in logs/T1.out ... logs/T6.out
# and its log lines in logs/T1.log ... logs/T6.log.

LOG=logs/supervisor.log
PASS=0
FAIL=0

check() {   # check "<description>" <command...>
    local desc="$1"; shift
    if "$@"; then
        echo "   ok   - $desc"
    else
        echo "   FAIL - $desc"
        TEST_OK=0
    fi
}

zombies() {  # prints the number of zombie children of supervisor $1
    ps -o stat= --ppid "$1" 2>/dev/null | grep -c '^Z'
}

start_test() {  # start_test <name> <config>
    echo
    echo "=== $1  ($2)"
    TEST_OK=1
    rm -f "$LOG"
    # setsid: own process group, so "kill -INT -PGID" acts like Ctrl+C in a terminal
    setsid ./bin/supervisor "$2" > "logs/$1.out" 2>&1 &
    SUP=$!
    sleep 0.5
}

end_test() {   # end_test <name>
    cp "$LOG" "logs/$1.log" 2>/dev/null
    if [ "$TEST_OK" = 1 ]; then echo "   => $1 PASS"; PASS=$((PASS+1));
    else echo "   => $1 FAIL"; FAIL=$((FAIL+1)); fi
}

stop_sup() {   # graceful stop with SIGTERM, wait for exit
    kill -TERM "$SUP" 2>/dev/null
    wait "$SUP" 2>/dev/null
}

[ -x bin/supervisor ] || { echo "Run 'make' first."; exit 1; }
mkdir -p logs

# ---------------- T1: normal exit ----------------
start_test T1 tests/configs/t1_normal.conf
sleep 2;  check "no zombies while running" [ "$(zombies $SUP)" -eq 0 ]
sleep 3
kill -USR1 "$SUP"; sleep 1
check "EXIT finisher ... code=0 (normal)" grep -q "EXIT finisher pid=[0-9]* code=0 (normal)" "$LOG"
check "no CRASH / RESTART lines"          bash -c "! grep -qE 'CRASH|RESTART' $LOG"
check "status table shows EXITED 0/2"     grep -qE "^finisher +- +EXITED +0/2 +code 0" "logs/T1.out"
check "no zombies after exit"             [ "$(zombies $SUP)" -eq 0 ]
stop_sup
end_test T1

# ---------------- T2: crash + automatic restart ----------------
start_test T2 tests/configs/t2_crash.conf
sleep 6.5
check "no zombies while running"          [ "$(zombies $SUP)" -eq 0 ]
stop_sup
check "CRASH crasher ... signal=11"        grep -q "CRASH crasher pid=[0-9]* signal=11" "$LOG"
check "WAIT crasher restart 1/3 in 2s"     grep -q "WAIT crasher restart 1/3 in 2s" "$LOG"
check "RESTART crasher (attempt 1/3)"      grep -q "RESTART crasher (attempt 1/3)" "$LOG"
PIDS=$(grep -o "START crasher pid=[0-9]*" "$LOG" | cut -d= -f2 | sort -u | wc -l)
check "second START has a new pid"         [ "$PIDS" -ge 2 ]
T_CRASH=$(grep -m1 "CRASH crasher" "$LOG" | cut -c13-20)
T_RESTART=$(grep -m1 "RESTART crasher" "$LOG" | cut -c13-20)
echo "   info - crash at $T_CRASH, restart at $T_RESTART (delay 2s, +-1s)"
end_test T2

# ---------------- T3: restart limit ----------------
start_test T3 tests/configs/t3_limit.conf
sleep 5
check "no zombies while running"          [ "$(zombies $SUP)" -eq 0 ]
sleep 7
kill -USR1 "$SUP"; sleep 1
check "exactly 2 RESTART lines"            [ "$(grep -c RESTART $LOG)" -eq 2 ]
check "exactly 3 CRASH lines (code=1)"     [ "$(grep -c 'CRASH failer pid=[0-9]* code=1' $LOG)" -eq 3 ]
check "backoff: 1st wait 1s, 2nd wait 2s"  bash -c "grep -q 'WAIT failer restart 1/2 in 1s' $LOG && grep -q 'WAIT failer restart 2/2 in 2s' $LOG"
check "FAILED failer: restart limit reached" grep -q "FAILED failer: restart limit reached" "$LOG"
check "status table shows FAILED 2/2"      grep -qE "^failer +- +FAILED +2/2 +code 1" "logs/T3.out"
stop_sup
end_test T3

# ---------------- T4: several processes ----------------
start_test T4 tests/configs/t4_multi.conf
sleep 7
check "no zombies while running (7s)"     [ "$(zombies $SUP)" -eq 0 ]
echo "   info - supervisor threads (1 main + 1 per running child): $(ps -o nlwp= -p $SUP | tr -d ' ')"
kill -USR1 "$SUP"
sleep 11
check "no zombies while running (18s)"    [ "$(zombies $SUP)" -eq 0 ]
kill -USR1 "$SUP"; sleep 1
check "worker started once (same pid)"     [ "$(grep -c 'START worker' $LOG)" -eq 1 ]
check "worker still RUNNING 0/3"           grep -qE "^worker +[0-9]+ +RUNNING +0/3" "logs/T4.out"
check "crasher crashed and restarted"      grep -q "RESTART crasher" "$LOG"
check "finisher EXIT code=0 (normal)"      grep -q "EXIT finisher pid=[0-9]* code=0 (normal)" "$LOG"
check "failer reached FAILED"              grep -q "FAILED failer: restart limit reached" "$LOG"
check "child messages logged with [name]"  grep -q "\[worker\] long_running" "$LOG"
check "no false HANG (all programs print)" bash -c "! grep -q HANG $LOG"
stop_sup
end_test T4

# ---------------- T5: graceful shutdown (Ctrl+C) ----------------
start_test T5 tests/configs/t5_shutdown.conf
sleep 3
CHILDREN=$(ps -o pid= --ppid "$SUP" | tr '\n' ' ')
echo "   info - children before Ctrl+C: $CHILDREN"
kill -INT -- "-$SUP"        # SIGINT to the whole process group = Ctrl+C
wait "$SUP"
RC=$?
check "SHUTDOWN requested (signal 2)"      grep -q "SHUTDOWN requested (signal 2)" "$LOG"
check "STOP line for each of 3 children"   [ "$(grep -c '\] STOP ' $LOG)" -eq 3 ]
check "Supervisor exited logged"           grep -q "Supervisor exited" "$LOG"
check "supervisor exit status 0"          [ "$RC" -eq 0 ]
check "no RESTART during shutdown"         bash -c "! grep -q RESTART $LOG"
check "all 3 rows STOPPED in final table"  [ "$(tail -6 logs/T5.out | grep -c STOPPED)" -eq 3 ]
LEFT=0; for c in $CHILDREN; do kill -0 "$c" 2>/dev/null && LEFT=$((LEFT+1)); done
check "no child process left alive"        [ "$LEFT" -eq 0 ]
end_test T5

# ---------------- T5b: shutdown with kill -TERM (children get STOP) ----------------
start_test T5b tests/configs/t5_shutdown.conf
sleep 3
CHILDREN=$(ps -o pid= --ppid "$SUP" | tr '\n' ' ')
kill -TERM "$SUP"; wait "$SUP"
check "SHUTDOWN requested (signal 15)"     grep -q "SHUTDOWN requested (signal 15)" "$LOG"
check "STOP line for each of 3 children"   [ "$(grep -c '\] STOP ' $LOG)" -eq 3 ]
check "Supervisor exited logged"           grep -q "Supervisor exited" "$LOG"
LEFT=0; for c in $CHILDREN; do kill -0 "$c" 2>/dev/null && LEFT=$((LEFT+1)); done
check "no child process left alive"        [ "$LEFT" -eq 0 ]
end_test T5b

# ---------------- T6: health check (frozen child) ----------------
start_test T6 tests/configs/t6_health.conf
sleep 3
W1=$(ps -o pid= --ppid "$SUP" | tr -d ' ')
echo "   info - freezing worker pid $W1 with kill -STOP"
kill -STOP "$W1"            # frozen: still alive, but prints nothing any more
sleep 9                     # HEALTH_TIMEOUT is 5 s, plus margin
W2=$(ps -o pid= --ppid "$SUP" | tr -d ' ')
check "HANG worker logged"                 grep -q "HANG worker pid=$W1" "$LOG"
check "frozen worker killed (signal=9)"    grep -q "CRASH worker pid=$W1 signal=9" "$LOG"
check "RESTART worker (attempt 1/3)"       grep -q "RESTART worker (attempt 1/3)" "$LOG"
check "new worker with a different pid"    [ -n "$W2" ] && [ "$W2" != "$W1" ]
check "frozen process is gone"             bash -c "! kill -0 $W1 2>/dev/null"
check "new worker sends messages again"    grep -q "\[worker\] long_running (pid $W2)" "$LOG"
check "no zombies"                         [ "$(zombies $SUP)" -eq 0 ]
stop_sup
end_test T6

echo
echo "Summary: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
