/*
 * ===========================================================================
 *  µnleashed BBS
 *  Electronic freedom on a microcontroller.
 * ===========================================================================
 *
 * File:         host/platform_host.cpp
 * Module:       Platform layer (Linux host)
 *
 * Purpose:      Linux host implementation of the platform layer, so the
 *                  BBS core can be run and tested on a PC before flashing.
 *                  The backup button is "pressed" when BBS_BACKUP_TEST_OPEN=1
 *                  is set in the environment.
 *
 * Libraries:    libc, zlib
 * Targets:      Linux host test build
 * See also:     README.md
 *
 * Copyright 2026 - Robert Mech
 * License:      GNU General Public License v3 or later
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the
 * Free Software Foundation; either version 3 of the License, or (at your
 * option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program. If not, see <https://www.gnu.org/licenses/>. The full
 * text is in the LICENSE file at the top of this repository.
 * ===========================================================================
 */

#include "platform/platform.h"
#include "config.h"              // BBS_STACK_BAND
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cerrno>
#include <ctime>
#include <string>
#include <vector>
#include <sys/stat.h>
#include <dirent.h>
#include <fcntl.h>
#include <termios.h>
#include <unistd.h>
#include <zlib.h>
#include <pthread.h>
#include <atomic>
#if defined(BBS_HAS_SSH) && BBS_HAS_SSH
#include <sys/eventfd.h>
#endif
// inet_addr for the stand-in router (gatewayIp), and htonl for the host
// Ethernet's address on a board profile that has one.
#include <arpa/inet.h>
#include <sys/socket.h>            // netSample: the deliberate leak (1.3.0)
#include <netinet/in.h>

namespace {
std::string g_fsBase   = "../data";
std::string g_userBase = "../data/user";
std::string g_logsBase = "../data/logs";
const uint8_t* g_stackLo  = nullptr;   // the BBS thread's painted stack
size_t         g_stackLen = 0;
char* const*   g_argv     = nullptr;   // how this program was started, for restart()
int16_t        g_hostRssi = -1000;     // plat::wifiRssi's answer; -1000 not read yet
}

// host-only: the signal plat::wifiRssi reports, set by the lights plugin's
// host-only LIGHTS RSSI (1.1.0). 0 is "not joined".
void hostSetRssi(int8_t dbm) {
    g_hostRssi = dbm;
}

// host-only: set by main_host.cpp before the BBS thread starts
void hostSetStack(const uint8_t* lo, size_t len) {
    g_stackLo  = lo;
    g_stackLen = len;
}

// host-only: set by main_host.cpp, so plat::restart can start it again
void hostSetArgv(char* const* argv) {
    g_argv = argv;
}

// host-only: set by main_host.cpp; logs live in <data>/logs
void hostSetFsBase(const char* path) {
    g_fsBase   = path;
    g_userBase = std::string(path) + "/user";
    g_logsBase = std::string(path) + "/logs";
    mkdir(g_userBase.c_str(), 0755);
    mkdir(g_logsBase.c_str(), 0755);
}

// host-only (1.1.2, test speed): BBS_FAST_TIMERS runs the board's clock
// faster than the wall, so the suite does not sit through waits that exist
// for people: the busy line's ten second countdown, the five second goodbye
// linger, the detection pauses, the idle and time warnings, the heartbeat
// gaps. Unset or 0 is real time, which is what a hand-run board and every
// serial harness run get. 1 is the default factor, 4; any figure from 2 up
// is that factor, up to 20.
//
// It scales plat::millis and the host's own sleeps (taskSleep, runWait, the
// simulated camera), and nothing else. plat::micros stays real on purpose:
// it is what the loop's pass times and the slow-pass count are measured
// with, and the lag tests assert on those, so a scaled micros would make a
// 12 ms pass read as 48. The wall clock (time()) stays real too: a date is a
// date. A test that measures a real duration against the board's clock opts
// out through tools/testclient.py's REALTIME table, and harness.sh --jobs
// runs it on a board without this set.
//
// Nothing here reaches a board: this file is the host platform, and the
// ESP32 build's plat::millis is esp_timer's.
namespace {
uint32_t fastFactor() {
    static const uint32_t k = [] {
        const char* e = getenv("BBS_FAST_TIMERS");
        const unsigned long v = e && *e ? strtoul(e, nullptr, 10) : 0;
        if (v == 0) return 1u;
        if (v == 1) return 4u;
        return static_cast<uint32_t>(v > 20 ? 20 : v);
    }();
    return k;
}

uint64_t monoMs() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000ULL + ts.tv_nsec / 1000000ULL;
}

// A host sleep of ms board milliseconds, in wall milliseconds: never less
// than 1 unless it was asked for 0.
uint32_t wallMs(uint32_t ms) {
    const uint32_t k = fastFactor();
    if (k <= 1 || ms == 0) return ms;
    return ms / k ? ms / k : 1;
}
}   // namespace

// host-only: the factor BBS_FAST_TIMERS gave (1 is real time), for the
// banner main_host.cpp prints so a run says which clock it had.
uint32_t hostClockFactor() {
    return fastFactor();
}

namespace plat {

uint32_t millis() {
    const uint64_t now = monoMs();
    const uint32_t k = fastFactor();
    if (k <= 1) return static_cast<uint32_t>(now);
    // From the first call on, k board milliseconds to each wall one. It
    // starts where the real clock was, so the first figure is an ordinary
    // one and the clock is monotonic across threads (a static's
    // initialisation is thread-safe).
    static const uint64_t t0 = now;
    return static_cast<uint32_t>(t0 + (now - t0) * k);
}

uint32_t micros() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint32_t>(ts.tv_sec * 1000000ULL + ts.tv_nsec / 1000ULL);
}

uint32_t random32() {
    return static_cast<uint32_t>(rand());
}

const char* fsBase() {
    return g_fsBase.c_str();
}

const char* logsBase() {
    return g_logsBase.c_str();
}

const char* userBase() {
    return g_userBase.c_str();
}

HeapStats heap() {
    return HeapStats{ 0, 0, 0, 0, false };
}

// The host has no heap worth reporting, and 0 is what heapWatch reads as
// "say nothing", which is the same answer heap() already gives it.
// The host has no radio, and an empty string is what the system screen
// shows as a dash rather than as a fault.
const char* powerSave() {
    return "";
}

uint32_t heapFree() {
    return 0;
}

// The BBS runs on a thread whose stack main_host.cpp painted with 0xA5 before
// starting it, the byte FreeRTOS paints a task's stack with, so the high
// water mark is read here exactly the way the kernel reads it on the board:
// count the untouched fill from the bottom up. Before hostSetStack (a tool
// that never starts the thread) there is nothing to measure and it says 0,
// which SYS shows as "n/a" rather than a confident zero.
//
// The figure is real and it is not the board's: x86-64 frames under glibc,
// not Xtensa frames under newlib. It is for comparing host runs with each
// other, before and after a change.
//
// Not instrumented under SAN=1: this reads stack below the live frames on
// purpose, which is exactly what AddressSanitizer exists to object to.
// markLoop / onLoop: see platform.h (1.1.2). The loop's thread.
static pthread_t        g_loopThread;
static std::atomic<bool> g_loopMarked{ false };
void markLoop() { g_loopThread = pthread_self(); g_loopMarked.store(true); }
bool onLoop()   { return g_loopMarked.load() && pthread_equal(pthread_self(), g_loopThread); }

__attribute__((no_sanitize_address))
uint32_t stackFree() {
    if (!g_stackLo) return 0;
    size_t n = 0;
    while (n < g_stackLen && g_stackLo[n] == 0xA5) ++n;
    return static_cast<uint32_t>(n);
}

uint32_t stackSize() {
    return static_cast<uint32_t>(g_stackLen);
}

// stackDeeper: the band of fill just under the old mark, as on the board
__attribute__((no_sanitize_address))
uint32_t stackDeeper(uint32_t knownFree) {
    constexpr uint32_t kBand = BBS_STACK_BAND;
    if (!g_stackLo || knownFree < 4 || knownFree > g_stackLen) return 0;
    uint32_t top  = knownFree & ~3u;
    uint32_t base = top > kBand ? top - kBand : 0;
    for (uint32_t at = base; at < top; ++at) {
        if (g_stackLo[at] != 0xA5) return stackFree();
    }
    return 0;
}

// hardware: no chip to describe. The directory shows it as the badge text,
// which is the honest answer for a board running on a PC.
void hardware(char* out, size_t n) {
    snprintf(out, n, "host");
}

// chipInfo: the PC's core count and nothing it cannot honestly say. Zeros
// are what HARDWARE and SYS show as a dash, and no PSRAM is "none", on every
// host profile: the host has no PSRAM of its own, whatever board it plays.
void chipInfo(ChipInfo& o) {
    o = ChipInfo();
    snprintf(o.model, sizeof(o.model), "host");
    o.rev = ChipInfo::kNoRev;
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    o.cores = static_cast<uint8_t>(n < 1 ? 1 : (n > 255 ? 255 : n));
}

// The host has no radio: 0, "not joined", unless a test says otherwise, by
// BBS_HOST_RSSI in the environment at start or LIGHTS RSSI (hostSetRssi)
// while it runs, for the lights plugin's wifi meter (1.1.0).
int8_t wifiRssi() {
    if (g_hostRssi == -1000) {
        const char* v = getenv("BBS_HOST_RSSI");
        g_hostRssi = static_cast<int16_t>(v && *v ? atoi(v) : 0);
    }
    return static_cast<int8_t>(g_hostRssi);
}

// netInfo: the host has no radio, so the system screen shows the dashes.
// BBS_HOST_SSID plays a board joined to that network, which is what a board
// on the compiled-in secrets.h fallback looks like to CONFIG wifi: on a
// network, with none named in system.cfg.
NetInfo netInfo() {
    NetInfo n;
    const char* ssid = getenv("BBS_HOST_SSID");
    if (ssid && *ssid) {
        snprintf(n.ssid, sizeof(n.ssid), "%.32s", ssid);
        snprintf(n.ip, sizeof(n.ip), "127.0.0.1");
        n.channel = 1;
        n.valid   = true;
    }
#ifdef BBS_HAS_ETH
    if (n.valid) snprintf(n.staIp, sizeof(n.staIp), "%s", n.ip);   // BBS_HOST_SSID: joined beside the wire
    const EthInfo e = ethInfo();
    n.ethLink = e.link;
    n.ethFull = e.full;
    n.ethMbps = e.mbps;
    if (e.up) {
        n.onEth = true;
        snprintf(n.ip, sizeof(n.ip), "127.0.0.1");
    }
#endif
    return n;
}

// netSample / netStats (1.3.0): the host has no lwIP to walk, so only the
// socket count is real: this process's descriptors that are sockets, read
// from /proc on netSample's 2 s clock, as the board's walk is. lwip stays
// false and the TCP rows say so; the count of what the board holds goes
// through the same netWatch arithmetic as the board's, so the host proves
// it. The host's own radio (linkradio_host.cpp) is a UDP socket the board's
// ESP-NOW is not, so it counts as known here. The table size is the board's,
// so the row reads the way the board's does.
//
// BBS_HOST_LEAK_SOCKET=1 opens one socket at the first sample and never
// closes it: a leak on purpose, for the test that proves SYS and the console
// say so (test_sockets_failure_paths).
uint8_t hostRadioSockets();               // linkradio_host.cpp

namespace {
NetStats g_net;
uint32_t g_netAt = 0;
bool     g_netEver = false;
int      g_netLeak = -2;                  // -2 not decided yet
}

void netSample(uint32_t now, uint8_t (*known)(void*), void* ctx) {
    if (g_netLeak == -2) {
        const char* v = getenv("BBS_HOST_LEAK_SOCKET");
        g_netLeak = (v && *v == '1') ? socket(AF_INET, SOCK_DGRAM, 0) : -1;
    }
    if (g_netEver && since(now, g_netAt) < 2000) return;
    g_netEver = true;
    g_netAt   = now;
    NetStats n;
    n.valid   = true;
    n.sockMax = 16;
    n.known   = static_cast<uint8_t>((known ? known(ctx) : 0) + hostRadioSockets());
    DIR* d = opendir("/proc/self/fd");
    if (!d) return;
    char path[64], link[64];
    unsigned socks = 0;
    while (dirent* e = readdir(d)) {
        if (e->d_name[0] == '.') continue;
        snprintf(path, sizeof(path), "/proc/self/fd/%.32s", e->d_name);
        ssize_t k = readlink(path, link, sizeof(link) - 1);
        if (k > 0 && !strncmp(link, "socket:", 7)) ++socks;
    }
    closedir(d);
    n.socks    = static_cast<uint8_t>(socks > 255 ? 255 : socks);
    n.sockPeak = g_net.sockPeak > n.socks ? g_net.sockPeak : n.socks;
    n.at       = now ? now : 1;
    g_net = n;
}

NetStats netStats() { return g_net; }

// ---------------------------------------------------------------------------
// The stand-in router, for the port-mapping tests (src/core/portmap.*).
//
// BBS_HOST_GATEWAY is "a.b.c.d" or "a.b.c.d:port", and unset means the board
// has no default route, so portmap says "no network address yet" and sends
// nothing. A test runs a small NAT-PMP/PCP responder on 127.0.0.1 and points
// this at it; the port is part of the setting because 5351 is one number and
// the lanes run side by side.
// ---------------------------------------------------------------------------
namespace {
// Parsed once: a getenv and a parse on every tick of the loop would be the
// host build charging for something the board gets from a register.
struct HostGw {
    uint32_t addr = 0;
    uint16_t port = 0;
    HostGw() {
        const char* e = getenv("BBS_HOST_GATEWAY");
        if (!e || !*e) return;
        char buf[32];
        snprintf(buf, sizeof(buf), "%.31s", e);
        char* colon = strchr(buf, ':');
        if (colon) { *colon = '\0'; port = static_cast<uint16_t>(strtoul(colon + 1, nullptr, 10)); }
        const in_addr_t a = inet_addr(buf);
        if (a != INADDR_NONE) addr = a;
    }
};
const HostGw& hostGw() { static const HostGw g; return g; }
}  // namespace

uint32_t gatewayIp() { return hostGw().addr; }
uint16_t hostGatewayPort() { return hostGw().port; }

// BBS_HOST_SSDP is the stand-in router's SSDP port. Unset means 1900, which
// a lane will not be able to bind; every port-mapping test that wants UPnP
// sets it, and one that does not gets a board whose UPnP search goes
// nowhere, which is a case worth being able to run too.
uint16_t hostSsdpPort() {
    static const uint16_t p = []() -> uint16_t {
        const char* e = getenv("BBS_HOST_SSDP");
        return (e && *e) ? static_cast<uint16_t>(strtoul(e, nullptr, 10)) : 0;
    }();
    return p;
}

#ifdef BBS_HAS_ETH
// Ethernet on the host (1.1.2, the ESP32-S3-ETH profile): a wire at 100 Mb/s
// full duplex with an address, which is how the board runs on a LAN. The
// environment plays the other cases for the tests: BBS_HOST_ETH=nolink (no
// cable), noip (a link and no DHCP answer), off (as ethernet = no leaves it).
bool ethBegin(const char*) { return true; }

EthInfo ethInfo() {
    EthInfo i;
    const char* v = getenv("BBS_HOST_ETH");
    if (v && !strcmp(v, "off")) return i;
    i.started = true;
    if (v && !strcmp(v, "nolink")) return i;
    i.link = true;
    i.full = true;
    i.mbps = 100;
    if (v && !strcmp(v, "noip")) return i;
    i.up = true;
    i.ip = htonl(0x7F000001u);
    return i;
}
#endif

// ---------------------------------------------------------------------------
// fsInfo: the host has a whole disk, so pretend it is the board's storage
// partition and add up what the data directory holds. That keeps the free
// space rules testable off the board.
// ---------------------------------------------------------------------------
namespace {
uint32_t dirBytes(const std::string& dir) {
    DIR* d = opendir(dir.c_str());
    if (!d) return 0;
    uint32_t total = 0;
    struct dirent* e;
    while ((e = readdir(d)) != nullptr) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        std::string path = dir + "/" + e->d_name;
        struct stat st;
        if (stat(path.c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) total += dirBytes(path);
        else                     total += static_cast<uint32_t>(st.st_size);
    }
    closedir(d);
    return total;
}
}   // namespace

// ---------------------------------------------------------------------------
// The SD card on the host: a directory, mounted on demand.
//
// BBS_SD_DIR names it. Without that variable the host build has no card,
// which is the case worth having as the default, because "runs without a
// card" is the claim the whole design rests on and it should be what the
// tests exercise unless they say otherwise.
//
// Mounting here is creating a directory and is not slow. On the board it is
// a few hundred milliseconds of SPI, so anything written against this must
// still treat a mount as something that happens at start or on a sysop's
// say-so, never from the loop. A host stub that is faster than the real
// thing is how blocking calls end up somewhere they cannot be.
// ---------------------------------------------------------------------------
namespace {
std::string g_sdBase;
bool        g_sdMount = false;
}   // namespace

const char* sdBase() {
    return g_sdMount ? g_sdBase.c_str() : "";
}

bool sdMount(const SdPins& pins, char* err, size_t errLen) {
    (void)pins;                       // the host has no bus to wire wrongly
    if (err && errLen) err[0] = '\0';
    if (g_sdMount) return true;
    const char* dir = getenv("BBS_SD_DIR");
    if (!dir || !*dir) {
        if (err && errLen) snprintf(err, errLen, "no card found: set BBS_SD_DIR to fake one");
        return false;
    }
    if (mkdir(dir, 0755) != 0 && errno != EEXIST) {
        if (err && errLen) snprintf(err, errLen, "cannot use %s: %s", dir, strerror(errno));
        return false;
    }
    g_sdBase  = dir;
    g_sdMount = true;
    plat::log("sd: mounted %s (host)", dir);
    return true;
}

void sdUnmount() {
    if (!g_sdMount) return;
    g_sdMount = false;
    plat::log("sd: unmounted");
}

SdInfo sdInfo() {
    SdInfo i;
    if (!g_sdMount) return i;
    i.mounted  = true;
    i.speedKHz = 20000;
    snprintf(i.type, sizeof(i.type), "%s", "host dir");
    // A notional 2 GB, so the free-space arithmetic a plugin does is
    // exercised rather than skipped. Free space is measure(PART_CARD)'s, as
    // on the board (1.1.2): sdInfo reads no files.
    i.totalKB = 2u * 1024u * 1024u;
    return i;
}

// ---------------------------------------------------------------------------
// Device serial ports on the host (1.3.0: one a UART). BBS_SERIAL_DEV<port>
// points a port at a real device or a pty for live testing, BBS_SERIAL_DEV
// at port 2 as before; without one the port is a loopback, so what the
// operator types comes back as if a device echoed it. That is enough to
// drive the bridge, its watchers and the tests. Port 0 is the console's,
// as on a classic ESP32.
// ---------------------------------------------------------------------------
namespace {
struct HostSer {
    bool    open = false;
    int     fd   = -1;
    uint8_t loop[512];
    size_t  loopLen = 0;
    uint8_t mask    = 0xFF;      // seven data bits drop the eighth, as the wire does
    uint32_t baud   = 0;
    uint32_t paceAt = 0;         // BBS_HOST_SERIAL_PACE: when the FIFO last let bytes go
    uint32_t fifo   = 0;         // and what it still holds, in bytes x 10,000
};
HostSer g_ser[kSerialPorts];

const char* serDev(uint8_t port) {
    char key[24];
    snprintf(key, sizeof(key), "BBS_SERIAL_DEV%u", static_cast<unsigned>(port));
    const char* d = getenv(key);
    if ((!d || !*d) && port == 2) d = getenv("BBS_SERIAL_DEV");
    return d && *d ? d : nullptr;
}
}   // namespace

bool serialUsable(uint8_t port) { return port >= 1 && port < kSerialPorts; }

bool serialOpen(uint8_t port, int rxPin, int txPin, uint32_t baud, uint8_t bits, char parity,
                uint8_t stop, int rtsPin, int ctsPin) {
    (void)rxPin; (void)txPin; (void)parity; (void)stop;
    (void)rtsPin; (void)ctsPin;
    if (!serialUsable(port) || g_ser[port].open) return false;
    HostSer& h = g_ser[port];
    if (const char* dev = serDev(port)) {
        h.fd = open(dev, O_RDWR | O_NOCTTY | O_NONBLOCK);
        if (h.fd < 0) return false;
        // A pty's line discipline would cook the stream (echo, CR to LF),
        // which a UART never does: raw, as the wire is.
        termios t;
        if (isatty(h.fd) && tcgetattr(h.fd, &t) == 0) {
            cfmakeraw(&t);
            tcsetattr(h.fd, TCSANOW, &t);
        }
    }
    h.loopLen = 0;
    h.open    = true;
    h.mask    = bits < 8 ? static_cast<uint8_t>((1u << bits) - 1u) : 0xFF;
    h.baud    = baud;
    h.paceAt  = millis();
    h.fifo    = 0;
    return true;
}

void serialClose(uint8_t port) {
    if (port >= kSerialPorts) return;
    HostSer& h = g_ser[port];
    if (h.fd >= 0) { close(h.fd); h.fd = -1; }
    h.open    = false;
    h.loopLen = 0;
}

bool serialIsOpen(uint8_t port) { return port < kSerialPorts && g_ser[port].open; }

bool serialSetLine(uint8_t port, uint32_t baud, uint8_t bits, char parity, uint8_t stop) {
    (void)parity; (void)stop;
    if (!serialIsOpen(port)) return false;
    g_ser[port].mask = bits < 8 ? static_cast<uint8_t>((1u << bits) - 1u) : 0xFF;
    g_ser[port].baud = baud;
    return true;
}

size_t serialRead(uint8_t port, uint8_t* buf, size_t cap) {
    if (!serialIsOpen(port)) return 0;
    HostSer& h = g_ser[port];
    if (h.fd >= 0) {
        ssize_t n = read(h.fd, buf, cap);
        for (ssize_t i = 0; i < n; ++i) buf[i] &= h.mask;
        return n > 0 ? static_cast<size_t>(n) : 0;
    }
    size_t n = h.loopLen < cap ? h.loopLen : cap;
    memcpy(buf, h.loop, n);
    memmove(h.loop, h.loop + n, h.loopLen - n);
    h.loopLen -= n;
    return n;
}

size_t serialWrite(uint8_t port, const uint8_t* data, size_t n) {
    if (!serialIsOpen(port)) return 0;
    HostSer& h = g_ser[port];
    // At most a UART FIFO's worth a call, as on the board, so the host meets
    // the same short writes the caller line has to survive there.
    if (n > 128) n = 128;
    // BBS_HOST_SERIAL_PACE: the FIFO empties at the line's speed, so a slow
    // line is slow here too. Ten bits a byte.
    static const bool pace = getenv("BBS_HOST_SERIAL_PACE") != nullptr;
    if (pace && h.baud) {
        const uint32_t t = millis();
        const uint64_t out = static_cast<uint64_t>(t - h.paceAt) * h.baud;     // bytes x 10,000
        h.paceAt = t;
        h.fifo   = out >= h.fifo ? 0 : h.fifo - static_cast<uint32_t>(out);
        const size_t held = (h.fifo + 9999u) / 10000u;
        if (held >= 128) return 0;
        if (n > 128 - held) n = 128 - held;
        h.fifo += static_cast<uint32_t>(n) * 10000u;
    }
    if (h.fd >= 0) {
        uint8_t wire[128];
        for (size_t i = 0; i < n; ++i) wire[i] = data[i] & h.mask;
        ssize_t w = write(h.fd, wire, n);
        return w > 0 ? static_cast<size_t>(w) : 0;
    }
    size_t room = sizeof(h.loop) - h.loopLen;                // loopback: it comes back
    if (n > room) n = room;
    memcpy(h.loop + h.loopLen, data, n);
    h.loopLen += n;
    return n;
}

uint32_t serialFramingErrors(uint8_t port) { (void)port; return 0; }

// The control lines: a file a pin, BBS_HOST_GPIO_DIR/<pin>, read each time.
void serialCtlIn(int pin) { (void)pin; }
bool serialCtlRead(int pin) {
    const char* dir = getenv("BBS_HOST_GPIO_DIR");
    if (pin < 0 || !dir || !*dir) return true;
    char path[256];
    snprintf(path, sizeof(path), "%s/%d", dir, pin);
    FILE* f = fopen(path, "rb");
    if (!f) return true;                                      // the pull-up
    int c = fgetc(f);
    fclose(f);
    return c == '1';
}
void serialCtlOut(int pin, bool high) {
    if (pin < 0) return;
    plat::log("serial-pin %d %s", pin, high ? "high" : "low");
}
void serialCtlEnd(int pin) { (void)pin; }

// measure: the partitions' sizes are the board's (partitions.csv), so a
// restore's room check does the same arithmetic here as there, with what the
// folders actually hold. The host keeps the user and logs "partitions"
// inside the data folder; on the board they are partitions of their own and
// not in the screens figure. The card is the notional 2 GB sdInfo says.
// Summing a folder costs nothing here, which is exactly why the board's cost
// never showed up in a host test (hostDiskOpen below is how a test gives it
// one).
bool measure(Part p, uint64_t& total, uint64_t& used) {
    total = used = 0;
    switch (p) {
        case PART_SCREENS: {
            total = 256u * 1024u;
            uint32_t all = dirBytes(g_fsBase), other = dirBytes(g_userBase) + dirBytes(g_logsBase);
            used = all > other ? all - other : 0;
            return true;
        }
        case PART_USER: total = 608u * 1024u; used = dirBytes(g_userBase); return true;
        case PART_LOGS: total = 32u * 1024u;  used = dirBytes(g_logsBase); return true;
        case PART_CARD:
            if (!g_sdMount) return false;
            total = 2ull * 1024u * 1024u * 1024u;
            used  = dirBytes(g_sdBase);
            return true;
        default: return false;
    }
}

// ---------------------------------------------------------------------------
// hostDiskOpen: every disk::open and disk::dir comes through here on the host
// (1.1.2). <data>/hostio.txt, read again every half second, says what an open
// costs: "card_us flash_us log". A test writes it to give the card and the
// flash the cost of a real open (a FAT directory search, a LittleFS path
// walk), so a path that opens a file a row or a record shows up as the slow
// pass it is on the board; "log" writes one console line an open, so a test
// can count what a path opened. No file, no cost and no lines.
// ---------------------------------------------------------------------------
namespace {
std::atomic<uint32_t> g_ioCard{ 0 }, g_ioFlash{ 0 }, g_ioWrite{ 0 }, g_ioHash{ 0 };
std::atomic<bool>     g_ioLog{ false }, g_ioNoDns{ false };
std::atomic<uint32_t> g_ioReadAt{ 0 };

// hostIoRead: hostio.txt, at most every half second. "card_us flash_us",
// then words: "log" (a line an open), "nodns" (lookups fail), "hash=N"
// (1.1.2): what a thousand of the password's SHA-256 rounds cost on the
// board, in microseconds (hostRounds), and "write=N"
// (1.1.2): N more microseconds for a flash file opened to be written. On
// LittleFS a written file is committed whole at its close, which copies a
// block, and a block is a 4 KB erase with both cores stopped. Charged at the
// open because the host has no close to hang it on; the pass pays it either
// way.
void hostIoRead() {
    const uint32_t now = millis();
    const uint32_t was = g_ioReadAt.load();
    if (was && now - was < 500) return;
    g_ioReadAt.store(now ? now : 1);
    unsigned c = 0, f = 0, w = 0, hs = 0;
    bool logOn = false, noDns = false;
    std::string cfg = g_fsBase + "/hostio.txt";
    if (FILE* h = fopen(cfg.c_str(), "r")) {
        char line[128] = "";
        if (fgets(line, sizeof(line), h)) {
            if (sscanf(line, "%u %u", &c, &f) < 2) c = f = 0;
            logOn = strstr(line, "log") != nullptr;
            noDns = strstr(line, "nodns") != nullptr;
            if (const char* wr = strstr(line, "write=")) w = static_cast<unsigned>(strtoul(wr + 6, nullptr, 10));
            if (const char* hr = strstr(line, "hash="))  hs = static_cast<unsigned>(strtoul(hr + 5, nullptr, 10));
        }
        fclose(h);
    }
    g_ioCard.store(c);
    g_ioFlash.store(f);
    g_ioWrite.store(w);
    g_ioHash.store(hs);
    g_ioLog.store(logOn);
    g_ioNoDns.store(noDns);
}
}   // namespace

bool hostNoDns() {
    hostIoRead();
    return g_ioNoDns.load();
}

void hostRounds(uint32_t rounds) {
    hostIoRead();
    const uint64_t us = static_cast<uint64_t>(g_ioHash.load()) * rounds / 1000u;
    if (us) usleep(static_cast<useconds_t>(us));
}

void hostDiskOpen(const char* path, const char* mode) {
    hostIoRead();
    const bool card = g_sdMount && !strncmp(path, g_sdBase.c_str(), g_sdBase.size());
    if (g_ioLog.load()) log("hostio: %s %s", mode, path);
    uint32_t us = card ? g_ioCard.load() : g_ioFlash.load();
    const bool writes = mode[0] == 'w' || mode[0] == 'a' || strchr(mode, '+') != nullptr;
    if (!card && writes) us += g_ioWrite.load();
    if (us) usleep(us);
}

// ---------------------------------------------------------------------------
// The background runner on the host (1.1.2): a thread, so the tests exercise
// the real concurrency of the board's runner rather than a stand-in that runs
// jobs in line. The lock is a mutex and the wake a condition variable.
// ---------------------------------------------------------------------------
namespace {
pthread_mutex_t g_runMu   = PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t g_wakeMu  = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t  g_wakeCv  = PTHREAD_COND_INITIALIZER;
bool            g_woken   = false;
}   // namespace

bool taskStart(void (*fn)(), uint32_t stackBytes, const char* name) {
    (void)stackBytes;
    (void)name;
    pthread_t t;
    if (pthread_create(&t, nullptr, [](void* p) -> void* {
            reinterpret_cast<void (*)()>(p)();
            return nullptr;
        }, reinterpret_cast<void*>(fn)) != 0)
        return false;
    pthread_detach(t);
    return true;
}

void taskSleep(uint32_t ms) { usleep((ms ? wallMs(ms) : 1) * 1000u); }
uint32_t taskStackFree() { return 0; }

void runLock()   { pthread_mutex_lock(&g_runMu); }
void runUnlock() { pthread_mutex_unlock(&g_runMu); }

bool runWait(uint32_t ms) {
    ms = wallMs(ms);                        // board milliseconds, BBS_FAST_TIMERS
    pthread_mutex_lock(&g_wakeMu);
    if (!g_woken) {
        timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec  += ms / 1000u;
        ts.tv_nsec += static_cast<long>(ms % 1000u) * 1000000L;
        if (ts.tv_nsec >= 1000000000L) { ts.tv_sec += 1; ts.tv_nsec -= 1000000000L; }
        while (!g_woken && pthread_cond_timedwait(&g_wakeCv, &g_wakeMu, &ts) == 0) {}
    }
    const bool woke = g_woken;
    g_woken = false;
    pthread_mutex_unlock(&g_wakeMu);
    return woke;
}

void runWake() {
    pthread_mutex_lock(&g_wakeMu);
    g_woken = true;
    pthread_cond_signal(&g_wakeCv);
    pthread_mutex_unlock(&g_wakeMu);
}

// sdSpace: the notional card sdInfo describes, unless a test says how full
// it is: BBS_CAM_CARD_MB and BBS_CAM_FREE_MB (the camera floor's tests).
bool sdSpace(uint64_t& total, uint64_t& freeBytes) {
    total = freeBytes = 0;
    if (!g_sdMount) return false;
    const char* c = getenv("BBS_CAM_CARD_MB");
    const char* f = getenv("BBS_CAM_FREE_MB");
    total     = static_cast<uint64_t>(c && *c ? strtoul(c, nullptr, 10) : 2048u) * 1024u * 1024u;
    freeBytes = static_cast<uint64_t>(f && *f ? strtoul(f, nullptr, 10) : 1900u) * 1024u * 1024u;
    return true;
}

bool sdList(const char* rel, SdListFn fn, void* ctx) {
    if (!g_sdMount || !fn) return false;
    std::string dir = g_sdBase + "/" + (rel ? rel : "");
    hostDiskOpen(dir.c_str(), "dir");                  // one read of the folder, as on the board
    DIR* d = opendir(dir.c_str());
    if (!d) return false;
    for (struct dirent* e = readdir(d); e; e = readdir(d)) {
        if (e->d_name[0] == '.') continue;
        struct stat st;
        if (stat((dir + "/" + e->d_name).c_str(), &st) != 0) continue;
        if (!fn(ctx, e->d_name, S_ISDIR(st.st_mode), static_cast<uint32_t>(st.st_size))) break;
    }
    closedir(d);
    return true;
}

void log(const char* fmt, ...) {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    flockfile(stdout);               // one line at a time: the camera's worker is a thread
    fprintf(stdout, "[%6lu.%03lu] ", static_cast<unsigned long>(ts.tv_sec),
            static_cast<unsigned long>(ts.tv_nsec / 1000000));
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stdout, fmt, ap);
    va_end(ap);
    fputc('\n', stdout);
    fflush(stdout);
    funlockfile(stdout);
}

void backupButtonBegin(int gpio) {
    log("backup: host button %s (gpio %d ignored)",
        getenv("BBS_BACKUP_TEST_OPEN") ? "held by BBS_BACKUP_TEST_OPEN" : "not available", gpio);
}

bool backupButtonPressed(uint32_t) {
    const char* v = getenv("BBS_BACKUP_TEST_OPEN");
    return v && *v == '1';
}

void activityLedBegin(int) {}
void activityPulse(uint32_t) {}
void activityTick(uint32_t) {}
void ledSignal(uint32_t, uint32_t) {}   // no LED on a PC
// No LED either. main_host traces the watch's pattern (recovery::bootLed)
// instead, which is the part worth checking: what the LED was told.
void ledOverride(int8_t) {}
// Silent mode reaches the LED through here on the board. Nothing to put out
// on a PC; SYS says whether the board is silent, which is what is tested.
void ledSilent(bool) {}

// ---------------------------------------------------------------------------
// diskPulse: a time and a count, exactly as on the board.
// ---------------------------------------------------------------------------
namespace {
uint32_t g_diskAt[DISK_KINDS]    = {};
uint16_t g_diskCount[DISK_KINDS] = {};
}   // namespace

void diskPulse(DiskKind kind) {
    if (kind >= DISK_KINDS) return;
    g_diskAt[kind] = millis();
    ++g_diskCount[kind];
}

DiskSeen diskSeen() {
    DiskSeen d;
    for (uint8_t i = 0; i < DISK_KINDS; ++i) {
        d.at[i]    = g_diskAt[i];
        d.count[i] = g_diskCount[i];
    }
    return d;
}

// ---------------------------------------------------------------------------
// Pixels on the host: no strip, a record. Each output keeps its pin and the
// last frame it was given, and pixelsFrame hands that back, so LIGHTS, and
// the tests through it, read the colours a board would have sent.
//
// The pins are the chip's output pins, so a pin the board's RMT driver
// would refuse is refused here too. For the reference WROOM: 0 to 33, less
// 20, 24 and 28 to 31, which the chip does not have. For an S3 board
// profile: 0 to 48, less 22 to 25. A frame is never still going out on the
// host, so pixelsShow always takes it; the board's refusal while the wire
// is busy has no host equivalent, and the plugin treats one as nothing more
// than "draw again next frame".
//
// The frame is kept as RGB, which is what pixelsFrame returns on the board
// too, whatever order the bytes went out in. The order goes in the log line,
// which is what a person reading the host's console checks it against.
// ---------------------------------------------------------------------------
namespace {
struct HostPix {
    int     pin   = -1;
    uint8_t count = 0;
    uint8_t order = PIX_GRB;
    uint8_t rgb[kPixelMax * 3] = {};
};
HostPix g_hostPix[kPixelOuts];

bool outputPin(int p) {
#ifdef BBS_CHIP_S3
    return p >= 0 && p <= 48 && !(p >= 22 && p <= 25);
#else
    return p >= 0 && p <= 33 && p != 20 && p != 24 && !(p >= 28 && p <= 31);
#endif
}
}   // namespace

bool pixelsBegin(uint8_t out, int pin, uint8_t count, uint8_t order) {
    if (out >= kPixelOuts || !count || count > kPixelMax || order >= PIX_ORDERS) return false;
    g_hostPix[out] = HostPix();
    if (!outputPin(pin)) return false;
    g_hostPix[out].pin   = pin;
    g_hostPix[out].count = count;
    g_hostPix[out].order = order;
    static const char* const kOrderName[PIX_ORDERS] = { "GRB", "RGB", "BRG", "RBG", "GBR", "BGR" };
    log("pixels: output %u on gpio %d, %u pixel%s, %s (host record)", static_cast<unsigned>(out), pin,
        static_cast<unsigned>(count), count == 1 ? "" : "s", kOrderName[order]);
    return true;
}

void pixelsEnd(uint8_t out) {
    if (out < kPixelOuts) g_hostPix[out] = HostPix();
}

bool pixelsShow(uint8_t out, const uint8_t* rgb, uint8_t count) {
    if (out >= kPixelOuts || !rgb || g_hostPix[out].pin < 0) return false;
    HostPix& p = g_hostPix[out];
    if (count > p.count) count = p.count;
#ifdef BBS_HAS_CAMERA
    // A one-pixel output going full white is the camera's flash (or a LIGHTS
    // TEST). Logged once as it turns white, "pixels: output 0 white", so a
    // test can see a flash that lasted between two looks at LIGHTS.
    const bool white = count == 1 && rgb[0] == 255 && rgb[1] == 255 && rgb[2] == 255;
    const bool was   = p.count == 1 && p.rgb[0] == 255 && p.rgb[1] == 255 && p.rgb[2] == 255;
    if (white && !was) log("pixels: output %u white", static_cast<unsigned>(out));
#endif
    memcpy(p.rgb, rgb, static_cast<size_t>(count) * 3u);
    return true;
}

uint8_t pixelsFrame(uint8_t out, uint8_t* rgb, uint8_t cap) {
    if (out >= kPixelOuts || !rgb || g_hostPix[out].pin < 0) return 0;
    const HostPix& p = g_hostPix[out];
    uint8_t n = p.count < cap ? p.count : cap;
    memcpy(rgb, p.rgb, static_cast<size_t>(n) * 3u);
    return n;
}

#ifdef BBS_HAS_LCD
// ---------------------------------------------------------------------------
// The panel on the host (a build for a board profile with BBS_HAS_LCD):
// glass in memory. lcdDraw copies each band onto it exactly as the board
// would send it, and PANEL SHOT (hostPanelShot, below the namespace)
// writes it out as a picture. The pins must be ones the panel needs, the
// rest is taken on trust: there is nothing here to refuse it.
// ---------------------------------------------------------------------------
namespace {
LcdCfg              g_lcdCfg;
bool                g_lcdUp = false;
uint8_t             g_lcdBl = 0;        // the backlight as last set, percent (hostLcdBacklight)
std::vector<uint16_t> g_glass;
}

bool lcdBegin(const LcdCfg& c, char* err, size_t errLen) {
    lcdEnd();
#ifdef BBS_LCD_RGB
    // An RGB panel's bus is the board's wiring: only the picture's size.
    if (!c.width || !c.height) {
        snprintf(err, errLen, "the panel needs a size");
        return false;
    }
#else
#ifdef BBS_LCD_I80
    const bool clockless = false;                   // RD may be -1 on a parallel bus
#else
    const bool clockless = c.sclk < 0;
#endif
    if (c.mosi < 0 || clockless || c.dc < 0 || !c.width || !c.height) {
        snprintf(err, errLen, "the panel needs MOSI, SCLK and D/C");
        return false;
    }
#endif
    g_lcdCfg = c;
    g_lcdUp  = true;
    g_lcdBl  = c.backlight;
    g_glass.assign(static_cast<size_t>(c.width) * c.height, 0);
    log("panel: %s %ux%u, rotation %u, %u MHz (host glass)", BBS_LCD_DRIVER, static_cast<unsigned>(c.width),
        static_cast<unsigned>(c.height), static_cast<unsigned>(c.rotation), static_cast<unsigned>(c.mhz));
    return true;
}

bool lcdSame(const LcdCfg& c) {
    const LcdCfg& o = g_lcdCfg;
    return g_lcdUp && o.mosi == c.mosi && o.sclk == c.sclk && o.cs == c.cs && o.dc == c.dc &&
           o.rst == c.rst && o.bl == c.bl && o.width == c.width && o.height == c.height &&
           o.xoff == c.xoff && o.yoff == c.yoff && o.rotation == c.rotation &&
           o.invert == c.invert && o.bgr == c.bgr && o.mirror == c.mirror && o.mhz == c.mhz;
}

void lcdEnd() {
    g_lcdUp = false;
    g_lcdBl = 0;
    g_lcdCfg = LcdCfg();
    g_glass.clear();
}

bool lcdReady() { return g_lcdUp; }

// The board's band (platform_esp32.cpp): 12 rows of 480 on the parallel
// ILI9488, 16 rows of 320 on the Waveshare's SPI ST7789.
#ifdef BBS_LCD_I80
uint32_t lcdBandPixels() { return 480u * 12u; }
#else
uint32_t lcdBandPixels() { return 320u * 16u; }
#endif

bool lcdDraw(const uint16_t* fb, uint16_t stride, uint16_t x, uint16_t y, uint16_t w, uint16_t h) {
    if (!g_lcdUp || !fb || static_cast<uint32_t>(w) * h > lcdBandPixels()) return false;
    if (x + w > g_lcdCfg.width || y + h > g_lcdCfg.height) return false;
    for (uint16_t r = 0; r < h; ++r)
        memcpy(&g_glass[static_cast<size_t>(y + r) * g_lcdCfg.width + x],
               fb + static_cast<size_t>(y + r) * stride + x, static_cast<size_t>(w) * 2u);
    return true;
}

void lcdBacklight(uint8_t pct) { g_lcdBl = g_lcdUp ? pct : 0; }

void* psramAlloc(size_t n) { return malloc(n); }
void  psramFree(void* p)  { free(p); }

#if defined(BBS_HAS_TOUCH) && !defined(BBS_TOUCH_POLL)
// Touch on the host: no controller. A tap is PANEL TAP's (hostTouchTap,
// below the namespace), so a test can press the glass.
namespace {
uint16_t g_hostTaps = 0;
bool     g_touchUp  = false;
}
bool touchBegin(char* err, size_t errLen) {
    if (err && errLen) err[0] = '\0';
    g_touchUp = true;
    log("touch: " BBS_TOUCH_CHIP " on the host: taps from PANEL TAP");
    return true;
}
uint8_t  touchChip() { return g_touchUp ? 0xB6 : 0; }
uint16_t touchTaps() { const uint16_t n = g_hostTaps; g_hostTaps = 0; return n; }
#endif
// jpegDecode: host/jpeg_host.cpp, with the TJpgDec it carries.
#endif  // BBS_HAS_LCD

#if defined(BBS_SD_CS_EXPANDER) || defined(BBS_LCD_RGB)
// The host has no expander to bring up.
bool boardExpander() { return true; }
#endif

#if defined(BBS_HAS_TOUCH) && defined(BBS_TOUCH_POLL)
// touchPoll on the host (the 4.3B's GT911): a tap is a file called "tap" in
// the data directory. Seen, it is removed and reported as a finger down, and
// the next poll reports the finger lifted, as the GT911 reports a tap.
bool touchPoll(bool& down) {
    static bool lift = false;
    down = false;
    if (lift) {
        lift = false;
        return true;
    }
    const std::string p = g_fsBase + "/tap";
    if (remove(p.c_str()) != 0) return false;
    down = true;
    lift = true;
    return true;
}
#endif

#ifdef BBS_HAS_CHIP_TEMP
// The chip's temperature on the host: a steady 41.5 C, so the panel's page
// has a figure to show and a test a figure to read (42C where a board shows
// whole degrees).
bool chipTemp(int& tenthsC) { tenthsC = 415; return true; }
#endif

#ifdef BBS_HAS_CAMERA
// ---------------------------------------------------------------------------
// The camera on the host (BBS_HAS_CAMERA profiles). No sensor: a "frame" is a
// small fixed JPEG-shaped block, FF D8 to FF D9, which is all the plugin
// checks before it writes one. The worker is a real thread, so the plugin's
// hand-offs between the loop and the worker run as they do on the board.
//
//   BBS_CAM_MS=<ms>    how long a bring-up takes (default 200), so a test
//                      can watch "Developing..." and hang up in the middle
//   BBS_CAM_FAIL=1     no camera found
//   BBS_CAM_FAIL=once  the first bring-up fails part way, the rest work.
//   BBS_CAM_FAIL=<n>   (2 and up) the nth bring-up fails part way instead.
//                      The first is the plugin's look for the sensor at
//                      start, so 2 is the first snap's.
//                      A bring-up holds the DMA block from the moment it
//                      starts until camClose, failed or not, the way a
//                      partial esp_camera_init does: a failure path that
//                      forgets camClose leaves camDmaLargest short, and the
//                      next snap is refused for memory.
//   BBS_CAM_DMA=<n>    the largest DMA block free (default 65536)
//   BBS_CAM_INTERNAL=<n> internal RAM free (default 98304)
//   BBS_CAM_POWER=<ms> play a board whose PWDN line is a power switch (the
//                      ESP32-S3-ETH, BBS_CAM_PWDN_IS_POWER): the supply must
//                      stay off this long, board ms, before a bring-up. Each
//                      bring-up logs "cam-power: on after N ms off", or
//                      "cam-power: TOO SOON" when it was not waited out.
//   BBS_CAM_NOSENSOR=<list> with BBS_CAM_POWER, the bring-ups that find no
//                      sensor, as "2" or "2,4-5", counted from 1 (the look
//                      for the sensor at start is the first)
//
// The flash pin is logged, "cam-pin 13 high", which is how the tests see it
// go high and low around the exposure.
// ---------------------------------------------------------------------------
namespace {
bool g_camUp   = false;
bool g_camHeld = false;                    // the DMA block, from start to camClose
int  g_camOpens = 0;
const uint8_t kFakeJpeg[] = {
    0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x10, 'J', 'F', 'I', 'F', 0x00, 0x01, 0x01, 0x00, 0x00, 0x01,
    0x00, 0x01, 0x00, 0x00, 'h', 'o', 's', 't', ' ', 'f', 'r', 'a', 'm', 'e', 0xFF, 0xD9,
};
uint32_t envMs(const char* name, uint32_t dflt) {
    const char* v = getenv(name);
    return v && *v ? static_cast<uint32_t>(strtoul(v, nullptr, 10)) : dflt;
}
// The power switch (BBS_CAM_POWER), written by the worker, read by the loop.
std::atomic<bool>     g_camPowered{ false };
std::atomic<bool>     g_camWasOn{ false };
std::atomic<uint32_t> g_camOffAt{ 0 };
std::atomic<bool>     g_camNoSensor{ false };
int                   g_camUps = 0;        // bring-ups so far, for BBS_CAM_NOSENSOR

// inList: n is in "2,4-5".
bool inList(const char* v, int n) {
    while (v && *v) {
        char* end = nullptr;
        const long a = strtol(v, &end, 10);
        long b = a;
        if (end == v) return false;
        if (*end == '-') b = strtol(end + 1, &end, 10);
        if (n >= a && n <= b) return true;
        v = *end == ',' ? end + 1 : nullptr;
    }
    return false;
}

void camPowerOff() {
    if (g_camPowered.load()) {
        g_camOffAt.store(plat::millis());
        g_camWasOn.store(true);
    }
    g_camPowered.store(false);
}
}   // namespace

bool camOpen(const CamCfg& c, char* err, size_t errLen) {
    (void)c;
    if (err && errLen) err[0] = '\0';
    g_camNoSensor.store(false);
    if (envMs("BBS_CAM_POWER", 0) && !g_camPowered.load()) {
        const uint32_t left = camPowerWaitMs();
        if (left) plat::log("cam-power: TOO SOON by %u ms", static_cast<unsigned>(left));
        else if (g_camWasOn.load())
            plat::log("cam-power: on after %u ms off", static_cast<unsigned>(plat::since(plat::millis(), g_camOffAt.load())));
        g_camPowered.store(true);
    }
    usleep(wallMs(envMs("BBS_CAM_MS", 200)) * 1000u);     // board ms, BBS_FAST_TIMERS
    if (inList(getenv("BBS_CAM_NOSENSOR"), ++g_camUps)) {
        g_camNoSensor.store(envMs("BBS_CAM_POWER", 0) != 0);
        camPowerOff();
        if (err && errLen) snprintf(err, errLen, "%s", "no camera found: check the ribbon");
        return false;
    }
    const char* f = getenv("BBS_CAM_FAIL");
    if (f && !strcmp(f, "1")) {
        if (err && errLen) snprintf(err, errLen, "%s", "no camera found: check the ribbon");
        return false;
    }
    g_camHeld = true;
    // once is the first bring-up; a number from 2 up is that one.
    const int failAt = !f ? 0 : !strcmp(f, "once") ? 1 : atoi(f);
    if (failAt > 0 && ++g_camOpens == failAt) {
        if (err && errLen) snprintf(err, errLen, "%s", "the camera would not start");
        return false;                      // part way: still held until camClose
    }
    static bool said = false;
    if (!said) { plat::log("camera: sensor %s (host)", BBS_CAM_SENSOR); said = true; }
    g_camUp = true;
    return true;
}

bool camGrab(const uint8_t*& buf, size_t& len, uint16_t& w, uint16_t& h) {
    if (!g_camUp) return false;
    usleep(20000);
    buf = kFakeJpeg;
    len = sizeof(kFakeJpeg);
    w = 800;
    h = 600;
    // BBS_CAM_HOST_JPEG=<file> (1.2.1): a real JPEG as the frame, so a snap
    // files a picture the panel's new-photo show can decode (the made-up
    // frame above has no picture in it). Read once, kept for the run.
    static std::string s_real;
    static bool s_tried = false;
    if (!s_tried) {
        s_tried = true;
        if (const char* p = getenv("BBS_CAM_HOST_JPEG")) {
            if (FILE* f = fopen(p, "rb")) {
                char chunk[4096];
                size_t n;
                while ((n = fread(chunk, 1, sizeof(chunk), f)) > 0) s_real.append(chunk, n);
                fclose(f);
            }
        }
    }
    if (!s_real.empty()) {
        buf = reinterpret_cast<const uint8_t*>(s_real.data());
        len = s_real.size();
    }
    return true;
}

void camRelease() {}
void camClose() { g_camUp = false; g_camHeld = false; camPowerOff(); }
uint32_t camPowerWaitMs() {                // 0 without BBS_CAM_POWER: no power switch
    const uint32_t need = envMs("BBS_CAM_POWER", 0);
    if (!need || g_camPowered.load() || !g_camWasOn.load()) return 0;
    const uint32_t off = plat::since(plat::millis(), g_camOffAt.load());
    return off < need ? need - off : 0;
}
bool camRestart(const CamCfg& c, char* err, size_t errLen) {
    g_camUp = g_camHeld = false;           // the supply stays on, as on the board
    return camOpen(c, err, errLen);
}
bool camNoSensor() { return g_camNoSensor.load(); }
uint32_t camDmaLargest() { return g_camHeld ? 0 : envMs("BBS_CAM_DMA", 65536); }
uint32_t camInternalFree() { return envMs("BBS_CAM_INTERNAL", 98304) - (g_camHeld ? 40000u : 0u); }
bool camRaw() { return false; }            // the host's frames are JPEG-shaped
const char* camSensor() { return BBS_CAM_SENSOR; }
// The host's stand-in sensor gives the profile's shipped sizes, the last
// of them as its largest: BBS_CAM_HOST_MAX ("w x h") overrides, so a test
// can play a sensor with a larger or smaller frame.
bool camMaxSize(uint16_t& w, uint16_t& h) {
    w = h = 0;
    const char* e = getenv("BBS_CAM_HOST_MAX");
    unsigned a = 0, b = 0;
    if (e && sscanf(e, "%ux%u", &a, &b) == 2 && a && b) {
        w = static_cast<uint16_t>(a);
        h = static_cast<uint16_t>(b);
        return true;
    }
    return false;
}
CamMeter camMeter(uint16_t&, uint16_t&) { return CAM_METER_NONE; }
bool camQuality(int) { return false; }
void* camAlloc(size_t n) { return malloc(n); }
void camFree(void* p) { free(p); }

void pinOut(int pin, bool high) {
    if (pin < 0) return;
    plat::log("cam-pin %d %s", pin, high ? "high" : "low");
}

bool jpegMark(const uint8_t*, size_t, uint8_t, MarkRowsFn, void*, MarkOutFn, void*, uint16_t&, uint16_t&) {
    return false;                          // no codec on the host: the photo goes out unmarked
}

bool jpegHist(const uint8_t*, size_t, HistPixFn, void*) {
    return false;                          // no codec on the host
}
bool jpegRaw(const uint8_t*, uint16_t, uint16_t, uint8_t, MarkRowsFn, void*, MarkOutFn, void*) {
    return false;                          // no codec on the host, and camRaw never says raw
}
#endif  // BBS_HAS_CAMERA

// The host build is started by a person, so it never crashed its way here.
// BBS_HOST_RESET plays one of the board's reset words instead ("task
// watchdog", "crash (panic)", "brownout (power dipped)"), so the staff
// notice for a restart the board did not choose can be tested (1.1.0). Read
// once and forgotten, like the restart note: a restart of the host build is
// a restart somebody asked for, not the same crash again.
namespace {
const char* hostReset() {
    static const char* word = nullptr;
    static char held[32];
    if (!word) {
        const char* v = getenv("BBS_HOST_RESET");
        snprintf(held, sizeof(held), "%s", v && *v ? v : "host start");
        word = held;
        unsetenv("BBS_HOST_RESET");
    }
    return word;
}
}   // namespace

const char* resetReason()  { return hostReset(); }
bool        resetWasCrash() {
    const char* w = hostReset();
    return strstr(w, "crash") || strstr(w, "watchdog") || strstr(w, "brownout");
}

// ---------------------------------------------------------------------------
// Recovery on the host (1.1.0). A test plays a BOOT hold of BBS_BOOT_HOLD_MS
// against main_host's simulated clock, and the restart that follows an
// action is this program starting itself again on the same files, with the
// note in the environment where the board keeps it in RTC memory. That is
// what lets a test see the boot after a reset, not just the reset.
// ---------------------------------------------------------------------------
namespace {
constexpr uint32_t kHostPressAt = 500;      // the simulated press, after reset
}

bool bootButtonDown(uint32_t now) {
    static long hold = -1;
    if (hold < 0) {
        const char* v = getenv("BBS_BOOT_HOLD_MS");
        hold = v && *v ? atol(v) : 0;
    }
    return hold > 0 && now >= kHostPressAt && now - kHostPressAt < static_cast<uint32_t>(hold);
}

namespace {
// emptyDir: everything under dir, leaving dir itself, as an erased and
// freshly formatted partition would be.
bool emptyDir(const std::string& dir) {
    DIR* d = opendir(dir.c_str());
    if (!d) return errno == ENOENT;
    bool ok = true;
    struct dirent* e;
    while ((e = readdir(d)) != nullptr) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        std::string path = dir + "/" + e->d_name;
        struct stat st;
        if (lstat(path.c_str(), &st) != 0) { ok = false; continue; }
        if (S_ISDIR(st.st_mode)) ok = emptyDir(path) && rmdir(path.c_str()) == 0 && ok;
        else                     ok = unlink(path.c_str()) == 0 && ok;
    }
    closedir(d);
    return ok;
}
}   // namespace

bool factoryErase(char* err, size_t errLen) {
    if (!emptyDir(g_userBase)) { snprintf(err, errLen, "userdata"); return false; }
    if (!emptyDir(g_logsBase)) { snprintf(err, errLen, "logs"); return false; }
    return true;
}

void restart(uint8_t note) {
    char n[8];
    snprintf(n, sizeof(n), "%u", static_cast<unsigned>(note));
    setenv("BBS_HOST_RESTART_NOTE", n, 1);
    // One hold, one reset: the board's button is not still down after it
    // restarts, and a simulated one must not be either.
    unsetenv("BBS_BOOT_HOLD_MS");
    unsetenv("BBS_HOST_WIFI");
    log("host: restarting (note %u)", static_cast<unsigned>(note));
    fflush(stdout);
    if (g_argv) execv("/proc/self/exe", g_argv);
    perror("execv");
    _exit(3);
}

uint8_t restartNote() {
    static int note = -1;
    if (note < 0) {
        const char* v = getenv("BBS_HOST_RESTART_NOTE");
        note = v && *v ? atoi(v) & 0xFF : 0;
        unsetenv("BBS_HOST_RESTART_NOTE");
    }
    return static_cast<uint8_t>(note);
}

// ---------------------------------------------------------------------------
// inflateRaw: zlib in raw mode (windowBits -15)
// ---------------------------------------------------------------------------
bool inflateRaw(InflateIn in, InflateOut out, void* ctx) {
    z_stream z;
    memset(&z, 0, sizeof(z));
    if (inflateInit2(&z, -15) != Z_OK) return false;
    uint8_t ibuf[1024];
    uint8_t obuf[4096];
    bool ok = false;
    bool eof = false;
    for (;;) {
        if (z.avail_in == 0 && !eof) {
            size_t n = in(ctx, ibuf, sizeof(ibuf));
            if (n == 0) eof = true;
            z.next_in  = ibuf;
            z.avail_in = static_cast<uInt>(n);
        }
        z.next_out  = obuf;
        z.avail_out = sizeof(obuf);
        int r = inflate(&z, eof ? Z_FINISH : Z_NO_FLUSH);
        size_t produced = sizeof(obuf) - z.avail_out;
        if (produced && !out(ctx, obuf, produced)) break;
        if (r == Z_STREAM_END) { ok = true; break; }
        if (r != Z_OK && r != Z_BUF_ERROR) break;
        if (eof && produced == 0 && z.avail_in == 0) break;   // truncated stream
    }
    inflateEnd(&z);
    return ok;
}

#if defined(BBS_HAS_SSH) && BBS_HAS_SSH
// ---------------------------------------------------------------------------
// The SSH server's footing on the host (1.1.2): a thread for the task, a
// Linux eventfd (the same call the IDF offers), and malloc standing in for
// PSRAM, counted against BBS_HOST_PSRAM so a test can play a board whose
// PSRAM is short (the refusal when it cannot hold another session).
// ---------------------------------------------------------------------------
namespace {
std::atomic<int64_t> g_extHeld{0};
struct ExtHead { size_t n; size_t pad; };   // 16 bytes: malloc's alignment kept
}

bool sideTask(void (*fn)(void*), void* arg, uint32_t stackBytes, const char* name) {
    (void)stackBytes;
    (void)name;
    struct Tramp { void (*fn)(void*); void* arg; };
    Tramp* tr = new Tramp{ fn, arg };
    pthread_t t;
    if (pthread_create(&t, nullptr, [](void* p) -> void* {
            Tramp* x = static_cast<Tramp*>(p);
            x->fn(x->arg);
            delete x;
            return nullptr;
        }, tr) != 0) {
        delete tr;
        return false;
    }
    pthread_detach(t);
    return true;
}

uint32_t sideStackFree() { return 0; }

int wakeOpen(uint8_t) {
    return eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
}

void wakePost(int fd) {
    uint64_t one = 1;
    if (fd >= 0) (void)!write(fd, &one, sizeof(one));
}

bool wakeTake(int fd) {
    uint64_t v = 0;
    return fd >= 0 && read(fd, &v, sizeof(v)) == static_cast<ssize_t>(sizeof(v)) && v;
}

void* extAlloc(size_t n) {
    ExtHead* h = static_cast<ExtHead*>(malloc(sizeof(ExtHead) + n));
    if (!h) return nullptr;
    h->n = n;
    g_extHeld += static_cast<int64_t>(n);
    return h + 1;
}

void* extRealloc(void* p, size_t n) {
    if (!p) return extAlloc(n);
    ExtHead* h = static_cast<ExtHead*>(p) - 1;
    const size_t was = h->n;
    ExtHead* g = static_cast<ExtHead*>(realloc(h, sizeof(ExtHead) + n));
    if (!g) return nullptr;
    g->n = n;
    g_extHeld += static_cast<int64_t>(n) - static_cast<int64_t>(was);
    return g + 1;
}

void extFree(void* p) {
    if (!p) return;
    ExtHead* h = static_cast<ExtHead*>(p) - 1;
    g_extHeld -= static_cast<int64_t>(h->n);
    free(h);
}

uint32_t extFreeBytes() {
    const char* e = getenv("BBS_HOST_PSRAM");
    int64_t total = e && *e ? atoll(e) : 8LL * 1024 * 1024;
    int64_t left = total - g_extHeld.load();
    return left > 0 ? static_cast<uint32_t>(left) : 0;
}
#endif  // BBS_HAS_SSH

} // namespace plat

#ifdef BBS_HAS_LCD
// hostLcdBacklight: the backlight as the panel last set it, percent, 0 dark.
// PANEL reports it on the host, so a test sees what the glass was told
// rather than what the plugin meant to tell it (silent mode, 1.1.0).
int hostLcdBacklight() {
    return plat::g_lcdUp ? plat::g_lcdBl : 0;
}

// hostPanelShot: the host's glass as a binary PPM, 8 bits a channel, for a
// person to look at (PANEL SHOT). Relative paths land in the data folder.
bool hostPanelShot(const char* path) {
    if (!plat::g_lcdUp || plat::g_glass.empty()) return false;
    std::string full = path[0] == '/' ? std::string(path) : g_fsBase + "/" + path;
    FILE* f = fopen(full.c_str(), "wb");
    if (!f) return false;
    const unsigned w = plat::g_lcdCfg.width, h = plat::g_lcdCfg.height;
    fprintf(f, "P6\n%u %u\n255\n", w, h);
    for (uint16_t v : plat::g_glass) {
        uint8_t px[3] = { static_cast<uint8_t>((v >> 8) & 0xF8), static_cast<uint8_t>((v >> 3) & 0xFC),
                          static_cast<uint8_t>((v << 3) & 0xF8) };
        fwrite(px, 1, 3, f);
    }
    fclose(f);
    return true;
}

#if defined(BBS_HAS_TOUCH) && !defined(BBS_TOUCH_POLL)
// hostTouchTap: a tap on the host's glass (PANEL TAP), taken by the panel's
// next tick as a real one would be.
void hostTouchTap() {
    ++plat::g_hostTaps;
}
#endif
#endif
