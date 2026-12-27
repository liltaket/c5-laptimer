// The end of a virtual cable, for board.cpp: apart, as the system's network
// names and lwIP's are the same.
#include <fcntl.h>
#include <linux/if_tun.h>
#include <net/if.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <unistd.h>

ssize_t osRead(int fd, void* to, size_t n) { return read(fd, to, n); }
ssize_t osWrite(int fd, const void* from, size_t n) { return write(fd, from, n); }

int openTap(const char* name) {
    const int fd = open("/dev/net/tun", O_RDWR);
    ifreq r = {};
    snprintf(r.ifr_name, sizeof r.ifr_name, "%s", name);
    r.ifr_flags = IFF_TAP | IFF_NO_PI;
    if (fd < 0 || ioctl(fd, TUNSETIFF, &r) < 0) return perror("the tap device"), -1;
    return fd;
}
