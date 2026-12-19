# C5 lap timer firmware: an ESP-IDF project (PlatformIO framework = espidf).
cmake_minimum_required(VERSION 3.16)

# Shown on the status page and in the update reply.
set(PROJECT_VER "1.2.3-laprf.eth.2+c5laptimer")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(c5laptimer)
