Just enough of the ESP-IDF headers for the PC tests that run whole firmware
files (`test_rest_run.cpp`). The clock is `idf::nowUs`; a delay or a light
sleep moves it on. `driver/gpio.h` models one input pin with its interrupt.
