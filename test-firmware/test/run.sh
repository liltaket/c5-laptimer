#!/bin/sh
# Build and run the PC tests. No hardware or ESP-IDF needed.
set -e
cd "$(dirname "$0")/.."
mkdir -p build-host
${CXX:-g++} -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined \
    test/test_host.cpp src/sx1281.cpp -o build-host/test_host
./build-host/test_host
