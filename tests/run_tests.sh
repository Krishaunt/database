#!/bin/bash
# EUID: kp1225
# Builds the program, then checks basic commands, ranges, lists and persistence.
set -e
cd "$(dirname "$0")/.."
g++ -std=c++17 -o kvstore main.cpp
rm -f data.db

# Test 1: basic commands (missing key gives an empty response)
out=$(printf 'SET a hello\nGET a\nINCR n\nINCR n\nDEL a\nGET a\nEXIT\n' | ./kvstore)
expected=$'OK\nhello\n1\n2\n1'
[ "$out" == "$expected" ] || { echo "FAIL: basic commands"; exit 1; }

# Test 2: RANGE ends with END
out=$(printf 'SET b 1\nSET c 2\nSET d 3\nRANGE b d\nEXIT\n' | ./kvstore | tail -4 | tr '\n' ' ')
[ "$out" == "b c d END " ] || { echo "FAIL: range"; exit 1; }

# Test 3: LPOP
out=$(printf 'RPUSH l x\nRPUSH l y\nLPOP l\nEXIT\n' | ./kvstore | tail -1)
[ "$out" == "x" ] || { echo "FAIL: lpop"; exit 1; }

# Test 4: data survives a restart
printf 'SET k persisted\nEXIT\n' | ./kvstore > /dev/null
out=$(printf 'GET k\nEXIT\n' | ./kvstore)
[ "$out" == "persisted" ] || { echo "FAIL: persistence"; exit 1; }

rm -f data.db
echo "All tests passed"