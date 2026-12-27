#!/usr/bin/env bash
# The base station's network without the parts of lwIP that are left out of its
# image (station/src/unused_lwip.cpp): the web server's kind of socket and
# timer.local over a virtual cable to Linux's own network, with IPv6 packets
# in between, whole and broken. The same is asked of lwIP with those parts
# in, so that what differs is seen.
#   run.sh [folder of ESP-IDF's lwIP]
# It comes with the timer firmware's build (firmware/), of the same ESP-IDF as
# the base station's libraries. Linux only; no root needed where a user may
# have a network of their own (else: sudo).
set -euo pipefail
cd "$(dirname "$0")/../.."
lwip=${1:-${PLATFORMIO_CORE_DIR:-$HOME/.platformio}/packages/framework-espidf/components/lwip/lwip}
[[ -f $lwip/src/core/ipv6/nd6.c ]] || { echo "no lwIP in $lwip: build the timer firmware first" >&2; exit 1; }
out=$PWD/.pio/test/lwip
mkdir -p "$out"
port=$lwip/contrib/ports/unix/port
flags=(-O1 -g -w -fsanitize=address,undefined -fno-sanitize=alignment -fno-sanitize-recover=all -I "$PWD/test/lwip" -I "$lwip/src/include" -I "$port/include" -I "$PWD/station/src" -I "$PWD/../firmware/src")

build() {   # <name> <files of lwIP to leave out> [more flags and files]
    local dir=$out/$1 without=$2 f
    shift 2
    mkdir -p "$dir"
    rm -f "$dir"/*.o
    for f in "$lwip"/src/core/{,ipv4/,ipv6/}*.c "$lwip"/src/api/*.c "$lwip"/src/netif/ethernet.c "$port"/sys_arch.c; do
        [[ $f =~ $without ]] || printf '%s\0' "$f"
    done | (cd "$dir" && xargs -0 -P 3 -n 12 "${CC:-gcc}" -c "${flags[@]}")
    "${CXX:-g++}" -std=c++17 "${flags[@]}" -include test/lwip/socket_names.h -c ../firmware/src/mdns_socket.cpp -o "$dir/mdns_socket.o"
    "${CXX:-g++}" -std=c++17 "${flags[@]}" "$@" test/lwip/board.cpp test/lwip/tap.cpp ../firmware/src/mdns.cpp "$dir"/*.o -lpthread -o "$dir/board"
}

build whole '^$' &
build without '/ipv6/(dhcp6|ethip6|icmp6|ip6|ip6_addr|ip6_frag|mld6|nd6)\.c$|/dhcp\.c$' -DSTAND_INS station/src/unused_lwip.cpp station/src/unused_called.cpp &
wait -n
wait -n
own=(unshare -n)
[[ $(id -u) == 0 ]] || own=(unshare -rn)
# No broken packets for lwIP's own IPv6: ip6_input() looks for the version in
# them before it knows that they are long enough, and the sanitizer stops there.
echo "lwIP with all its parts:"
"${own[@]}" python3 -B test/lwip/computer.py whole "$out/whole/board"
echo "without them, as in the image:"
"${own[@]}" python3 -B test/lwip/computer.py broken "$out/without/board"
