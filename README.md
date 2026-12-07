# Key-Value Store

EUID: kp1225

Simple persistent key-value store in C++ with an append-only log (`data.db`) and a custom hash-table index.

Build: `g++ -std=c++17 -Wall -Wextra -o kvstore main.cpp`
Run: `./kvstore`
Tests: `bash tests/run_tests.sh`
