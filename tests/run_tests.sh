#!/bin/bash
# EUID: kp1225
# Builds the program, then checks basic commands and persistence.
set -e
cd "$(dirname "$0")/.."
g++ -std=c++17 -o kvstore main.cpp
rm -f data.db

# Test 1: basic commands
out=$(printf 'SET a hello\nGET a\nINCR n\nINCR n\nDEL a\nGET a\nEXIT\n' | ./kvstore)
expected=$'OK\nhello\n1\n2\n1\n(nil)'
[ "$out" == "$expected" ] || { echo "FAIL: basic commands"; exit 1; }

# Test 2: data survives a restart
printf 'SET k persisted\nEXIT\n' | ./kvstore > /dev/null
out=$(printf 'GET k\nEXIT\n' | ./kvstore)
[ "$out" == "persisted" ] || { echo "FAIL: persistence"; exit 1; }

rm -f data.db
echo "All tests passed"
