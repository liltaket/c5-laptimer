// The names that ESP-IDF gives lwIP's sockets, for mdns_socket.cpp. On a PC
// they are not lwIP's own macros: those take the name send() too.
#pragma once
#include "lwip/sockets.h"

#define socket lwip_socket
#define setsockopt lwip_setsockopt
#define bind lwip_bind
#define sendto lwip_sendto
#define recvfrom lwip_recvfrom
#define close lwip_close
