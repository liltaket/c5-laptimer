"""The computer's end of the cable, with Linux's own network: computer.py whole|broken <board>, as root of a network of
its own (run.sh); broken: some of the IPv6 packets are cut short or wrong. Prints what was seen, and exits with 1 if anything of it was wrong."""
import http.client, os, random, socket, struct, subprocess, sys, threading, time
from concurrent.futures import ThreadPoolExecutor

TAP, BOARD, HERE, GROUP = "c5test", "192.168.7.1", "192.168.7.2", "224.0.0.251"
BROKEN = {"whole": False, "broken": True}[sys.argv[1]]
MAC = bytes((2, 0x12, 0x34, 0x56, 0x78, 0xAB))
wrong, seen, checks = [], {"ipv6": 0, "dhcp": 0, "all": 0, "noise": 0, "router": 0}, 0


def ip(*a):
    subprocess.run(["ip", *a], check=True)


def right(ok, what):
    global checks
    checks += 1
    if not ok:
        wrong.append(what)


def page():
    try:
        c = http.client.HTTPConnection(BOARD, 80, timeout=10)
        c.request("GET", "/")
        r = c.getresponse()
        right(r.status == 200 and r.read() == b"x" * 60000, "the page's contents")
        right(r.headers["X-From"] == HERE, f"who asked: {r.headers['X-From']}")
        c.close()
    except OSError as e:
        right(False, f"the page: {e}")


def pages(n, at_once):
    with ThreadPoolExecutor(at_once) as p:
        for _ in range(n):
            p.submit(page)


def names(s, kind):
    """The types of the answers to a question for timer.local's address of this kind."""
    q = struct.pack(">6H", 0, 0, 1, 0, 0, 0) + b"\5timer\5local\0" + struct.pack(">2H", kind, 1)
    s.sendto(q, (GROUP, 5353))
    end = time.time() + 3
    while time.time() < end:
        try:
            m, who = s.recvfrom(1500)
        except socket.timeout:
            break
        if who[0] != BOARD or not m[2] & 0x80:
            continue
        an, ar = struct.unpack(">H", m[6:8])[0], struct.unpack(">H", m[10:12])[0]
        at, types = 12, []
        for _ in range(an + ar):
            while m[at] and m[at] < 0xC0:
                at += m[at] + 1
            at += 2 if m[at] >= 0xC0 else 1
            t, _, _, size = struct.unpack(">2HIH", m[at:at + 10])
            types.append((t, m[at + 10:at + 10 + size] if t == 1 else b""))
            at += 10 + size
        return types
    return []


def chksum6(src, dst, proto, data):
    d = src + dst + struct.pack(">2I", len(data), proto) + data + b"\0" * (len(data) & 1)
    s = sum(struct.unpack(f">{len(d) // 2}H", d))
    while s >> 16:
        s = (s & 0xFFFF) + (s >> 16)
    return ~s & 0xFFFF


def noise(n):
    """IPv6 packets as computers send them, and broken ones, straight onto the cable."""
    raw, dice = socket.socket(socket.AF_PACKET, socket.SOCK_RAW), random.Random(1)
    raw.bind((TAP, 0))
    mine = raw.getsockname()[4]
    ll, every = socket.inet_pton(socket.AF_INET6, "fe80::1234"), socket.inet_pton(socket.AF_INET6, "ff02::1")
    board6 = socket.inet_pton(socket.AF_INET6, "fe80::12:34ff:fe56:78ab")
    prefix = struct.pack(">BBBBIII", 3, 4, 64, 0xC0, 3600, 3600, 0) + socket.inet_pton(socket.AF_INET6, "fd00:1::")
    kinds = [(58, bytes((134, 0, 0, 0, 64, 0)) + struct.pack(">HII", 1800, 0, 0) + prefix),   # a router with a prefix
             (58, bytes((135, 0, 0, 0)) + bytes(4) + board6), (58, bytes((128, 0, 0, 0)) + b"\0\1\0\1ping"),
             (58, bytes((130, 0, 0, 0)) + bytes(20)), (6, struct.pack(">HHIIBBHHH", 40000, 80, 1, 0, 0x50, 2, 1000, 0, 0)),
             (17, struct.pack(">4H", 5353, 5353, 20, 0) + bytes(12)), (44, bytes((17, 0, 0, 1)) + bytes(60)), (0, bytes((58, 0, 5, 2, 0, 0, 1, 0)) + bytes(20))]
    for i in range(n):
        proto, data = kinds[i % len(kinds)]
        dst = every if i % 3 else board6
        if proto in (6, 17, 58):
            at = {6: 16, 17: 6, 58: 2}[proto]
            data = data[:at] + struct.pack(">H", chksum6(ll, dst, proto, data)) + data[at + 2:]
        f = (MAC if i % 2 else b"\x33\x33\0\0\0\1") + mine + b"\x86\xdd" + struct.pack(">IHBB", 6 << 28, len(data), proto, 255) + ll + dst + data
        if BROKEN and i % 5 == 0:   # cut short, or a bit wrong
            f = bytearray(f[:dice.randrange(14, len(f))])
            f[dice.randrange(12, len(f))] ^= 1 << dice.randrange(8)
        raw.send(bytes(f).ljust(60, b"\0") if i % 7 else bytes(f))
        seen["noise"] += 1
        if i % 64 == 63:
            time.sleep(.002)
    raw.close()


def watch():
    """Every packet the board sends."""
    raw = socket.socket(socket.AF_PACKET, socket.SOCK_RAW, socket.htons(3))
    raw.bind((TAP, 0))
    while True:
        f, about = raw.recvfrom(2000)
        if about[2] != socket.PACKET_OUTGOING and f[6:12] == MAC:
            seen["all"] += 1
            seen["ipv6"] += f[12:14] == b"\x86\xdd"
            seen["router"] += f[12:14] == b"\x86\xdd" and f[20] == 58 and f[22:38] == bytes(16) and f[54] == 133
            seen["dhcp"] += f[12:14] == b"\x08\0" and f[23] == 17 and f[34:38] == b"\0\x44\0\x43"


ip("tuntap", "add", "dev", TAP, "mode", "tap")
ip("addr", "add", HERE + "/24", "dev", TAP)
ip("link", "set", TAP, "up")
threading.Thread(target=watch, daemon=True).start()
board = subprocess.Popen(sys.argv[2:] + [TAP], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
right(board.stdout.readline() == "up\n", "the board did not start")


def tell(what):
    board.stdin.write(what + "\n")
    board.stdin.flush()
    if what != "end":
        right(board.stdout.readline() == "done\n", f"no answer to {what}")


s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind(("", 5353))
s.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP, socket.inet_aton(GROUP) + socket.inet_aton(HERE))
s.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, socket.inet_aton(HERE))
s.settimeout(1)
own, NSEC = (1, socket.inet_aton(BOARD)), (47, b"")
for turn in range(3):
    pages(60, 4)
    for kind in (1, 28, 255):
        got = names(s, kind)
        right(own in got and NSEC in got and not any(t == 28 for t, _ in got), f"timer.local, type {kind}: {got}")
    t = threading.Thread(target=noise, args=(8000,))
    t.start()
    pages(60, 4)
    t.join()
    six = socket.socket(socket.AF_INET6, socket.SOCK_STREAM)   # the page's port, over IPv6
    six.settimeout(1)
    try:
        six.connect(("fe80::12:34ff:fe56:78ab", 80, 0, socket.if_nametoindex(TAP)))
        right(False, "an answer over IPv6")
    except OSError:
        right(True, "")
    six.close()
    tell("down")
    tell("up")
pages(20, 1)
tell("end")
rest = board.stdout.read().split("\n")
right(board.wait(30) == 0, f"the board ended with {board.returncode}")
right(rest == ["end", ""], f"at the end: {rest}")
# All of lwIP asks the first router it hears of for more, from no address, each time the network comes up.
right(seen["ipv6"] == (0 if BROKEN else seen["router"]), f"{seen['ipv6']} IPv6 packets from the board")
right(not seen["dhcp"], f"{seen['dhcp']} questions for an address from the board")
right(seen["noise"] == 24000, f"only {seen['noise']} IPv6 packets to the board")
right(seen["all"] > 1000, f"only {seen['all']} packets from the board were seen")
print(f"{checks} checks, {len(wrong)} failed; {seen['all']} packets from the board, {seen['ipv6']} of them IPv6; {seen['noise']} IPv6 packets to it")
for w in sorted(set(wrong))[:20]:
    print("  wrong:", w)
sys.exit(bool(wrong))
