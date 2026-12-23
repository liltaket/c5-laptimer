#pragma once
enum { SYS_CPU_80MHZ = 80, SYS_CPU_160MHZ = 160 };
extern "C" bool system_update_cpu_freq(unsigned char mhz);
