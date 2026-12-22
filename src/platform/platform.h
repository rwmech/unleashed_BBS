/*
 * ===========================================================================
 *  µnleashed BBS
 *  Electronic freedom on a microcontroller.
 * ===========================================================================
 *
 * File:         src/platform/platform.h
 * Module:       Platform layer
 *
 * Purpose:      Thin platform layer. The core only touches the hardware
 *                  through these calls, so the same core compiles for the
 *                  ESP32 (platform_esp32.cpp) and for a Linux host test build
 *                  (host/platform_host.cpp). Sockets use the BSD API, which
 *                  lwIP provides on the ESP32.
 *
 * Interfaces:   millis, random32, fsBase, logsBase, heap, hardware, chipInfo, wifiRssi, log,
 *               backupButton*, activityLed*, diskPulse, diskSeen, pixels*,
 *               inflateRaw
 *
 * Libraries:    none
 * Targets:      ESP32-WROOM-32E (ESP-IDF 5.3.1) and the Linux host build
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

#pragma once
#include <cstdint>
#include <cstddef>
#include "../board.h"          // the pins a board profile ships with

namespace plat {

struct HeapStats {
    uint32_t freeBytes;     // current free 8-bit heap
    uint32_t minFree;       // lowest free heap since boot
    uint32_t largestBlock;  // largest contiguous free block
    uint32_t totalBytes;    // the whole 8-bit heap, free or not
    bool     valid;         // false on hosts that cannot report
};

// ---------------------------------------------------------------------------
// millis: monotonic milliseconds since boot (wraps ~49 days, callers use
// unsigned subtraction so wrap is harmless)
// ---------------------------------------------------------------------------
uint32_t millis();

// since: milliseconds from the stamp at to now (1.2.1). Unsigned, so a real
// gap keeps the clock's whole 49.7 days, but a stamp up to about 65 s AHEAD
// of now reads as 0 rather than as 49 days: one taken from millis() later in
// the pass than the pass's own now, on another task, or by a plugin's
// start() during a CONFIG save. A signed difference fixes that and breaks
// the other way, any real gap past 24.8 days turning negative (the review of
// dev.7). Every elapsed-time test that can see such a stamp goes through this.
inline uint32_t since(uint32_t now, uint32_t at) {
    const uint32_t d = now - at;
    return d > 0xFFFF0000u ? 0u : d;
}

// ---------------------------------------------------------------------------
// random32: hardware RNG on ESP32, libc rand on host
// ---------------------------------------------------------------------------
uint32_t random32();

// ---------------------------------------------------------------------------
// micros: monotonic microseconds since boot, for loop timing. Wraps every
// 71 minutes; callers use unsigned subtraction, so a wrap is harmless.
// ---------------------------------------------------------------------------
uint32_t micros();

// ---------------------------------------------------------------------------
// fsBase: mount point of the data filesystem (screens, system.cfg), no
// trailing slash. logsBase: mount point of the separate logs filesystem.
// ---------------------------------------------------------------------------
const char* fsBase();
const char* logsBase();

// ---------------------------------------------------------------------------
// userBase: mount point of the partition holding what the callers own:
// accounts, the live configuration, and each plugin's files. Separate from
// fsBase on purpose, because a filesystem upload replaces everything under
// fsBase and must never take the accounts with it.
// ---------------------------------------------------------------------------
const char* userBase();

// ---------------------------------------------------------------------------
// measure: the size and the used bytes of one partition or of the card, read
// now (1.1.2). BLOCKING: on LittleFS esp_littlefs_info walks every block of
// every file (about 85 ms a partition on the board), and on the card FAT's
// own figure can mean a scan of the whole FAT. So only the background runner
// asks (core/space.h keeps the figures for everybody else), never the loop.
// False when the platform cannot tell, or for the card when none is mounted.
// ---------------------------------------------------------------------------
enum Part : uint8_t { PART_SCREENS = 0, PART_USER, PART_LOGS, PART_CARD, PART_COUNT };
bool measure(Part p, uint64_t& total, uint64_t& used);

// ---------------------------------------------------------------------------
// heap: heap statistics for MEM command and per-session measurement
// ---------------------------------------------------------------------------
HeapStats heap();

// Free bytes alone, and nothing else. heap() also asks for the largest free
// block, which on the IDF walks the whole pool under a critical section with
// interrupts off and a spinlock core 0's allocator contends for. That is the
// right price for MEM, which a person types; it is the wrong price for
// anything on the loop's own path. This is a counter read.
uint32_t heapFree();

// stackFree: the least free space the BBS task's stack has EVER had, in
// bytes, or 0 where it cannot be measured.
//
// Not "free right now": the high water mark, which is the only version of
// this number worth having. A reading taken at the prompt says nothing
// about the deepest call the board has made since boot, and the deepest
// call is the one that overflows.
//
// It exists to settle an argument rather than to decorate a screen. Twenty
// two UserRec scratch buffers were static, each with a comment saying that
// kept them "off the task stack", and making them ordinary locals returned
// about 10 KB of static DRAM in 1.1.0, once the stack had grown to take
// them. Whether that stays safe is a measurement, and this is it.
//
// On the host it is the same measurement of a different stack: the BBS runs
// on a thread whose stack is painted the way FreeRTOS paints a task's, so the
// figure is real, but it is x86-64 frames under glibc rather than Xtensa
// frames under newlib. Compare host figures with each other, never with the
// board's.
uint32_t stackFree();

// markLoop / onLoop (1.1.2): which task is the BBS loop. begin() marks the
// task it runs on; disk::open asks, so the loop's tally of what a pass
// opened counts the loop's own opens and never the runner's. A read of the
// current task's handle, and a compare.
void markLoop();
bool onLoop();

// stackSize: the BBS task's whole stack in bytes, what stackFree is out of.
// 0 where it is not known.
uint32_t stackSize();

// stackDeeper: has the stack been used below the mark stackFree last gave?
// knownFree is that figure. Returns the new, lower stackFree when it has,
// and 0 when it has not, which is nearly always.
//
// stackFree reads every free byte from the bottom up and is too dear to call
// several times a pass. This reads only a band just under the old mark,
// which is where a deeper call almost always writes first. Almost: a frame
// that reserves a large buffer and leaves the far end of it untouched can
// step over the band, so the loop also calls stackFree once a second and
// catches what this missed, only without knowing which phase did it.
uint32_t stackDeeper(uint32_t knownFree);

// powerSave: what mode the radio is really in, as a word.
//
// "none", "min" or "max", or "" on a build with no radio. Not what the
// application asked for: what esp_wifi_get_ps() reports back. The lag this
// exists for was diagnosed twice from the outside and got the wrong answer
// once, and the whole reason it was hard is that nothing on the board would
// say.
const char* powerSave();

// ---------------------------------------------------------------------------
// hardware: what this board is, in a few words, for the directory's system
// badge: "ESP32 · 4 MB" or "ESP32-S3 · 16 MB · PSRAM" (UTF-8 middle dots).
// Read off the running firmware, never typed by the sysop. The chip model
// is the chip's own; the flash is the flash this image can use (the size in
// its header), which on a larger module running a smaller image is less
// than the chip has. PSRAM is named only when the firmware can use it: a
// WROVER running the WROOM build says nothing about the PSRAM it is not
// using. "host" on the host build. Call it once, at start.
// ---------------------------------------------------------------------------
void hardware(char* out, size_t n);

// ---------------------------------------------------------------------------
// chipInfo: the spec sheet HARDWARE and SYS show (1.1.1). Every field is a
// register or a counter read, so it may be asked on the loop at every row:
// esp_chip_info and the package fuse, the CPU clock as it is running now
// (not the configured figure), the flash size from the image header (as
// hardware() says), the PSRAM chip's size and what the heap was given of it,
// and the heaps' free and lowest-free counters. Never the largest free
// block, which walks the heap in a critical section.
//
// On the host: model "host", no revision, the PC's core count, and zeros
// for what it does not have, which the screens show as a dash.
// ---------------------------------------------------------------------------
struct ChipInfo {
    char     model[20] = {};   // "ESP32-D0WDQ6", "ESP32-S3", "host"
    uint16_t rev       = 0;    // MXX (major * 100 + minor); kNoRev unknown
    uint8_t  cores     = 0;
    uint16_t cpuMHz    = 0;    // running now; 0 unknown
    uint32_t flash     = 0;    // bytes this image can use; 0 unknown
    uint32_t psram     = 0;    // the PSRAM chip, bytes; 0 none
    uint32_t psramHeap = 0;    // of it, mapped and given to the heap
    uint32_t psramFree = 0;
    uint32_t psramLow  = 0;    // its lowest since boot (1.3.0: lwIP and Wi-Fi live there on an S3)
    uint32_t heapFree  = 0;    // internal RAM, as heap() counts it; 0 unknown
    uint32_t heapLow   = 0;    // its lowest since boot
    static constexpr uint16_t kNoRev = 0xFFFF;
};
void chipInfo(ChipInfo& out);

// ---------------------------------------------------------------------------
// wifiRssi: signal strength of the joined access point in dBm, 0 when not
// connected or not available (host)
// ---------------------------------------------------------------------------
int8_t wifiRssi();

// ---------------------------------------------------------------------------
// netInfo: what the radio is attached to, for the sysop's system screen.
// valid is false on the host build and before the join completes.
// ---------------------------------------------------------------------------
struct NetInfo {
    char    ssid[33] = {};
    char    ip[16]   = {};
    uint8_t channel  = 0;
    int8_t  rssi     = 0;
    bool    valid    = false;
#ifdef BBS_HAS_ETH
    // A board with a wired port (1.1.2). onEth: Ethernet has an address and
    // is the interface in use, and ip is its address. Wi-Fi then joins
    // beside it (1.2.1, wifi_with_ethernet) or stands by unjoined: valid,
    // ssid and the signal are the station's either way, and staIp its own
    // address while valid. ethLink: the cable has a link, whether or not
    // DHCP has answered yet.
    char     staIp[16] = {};
    bool     onEth   = false;
    bool     ethLink = false;
    bool     ethFull = false;
    uint16_t ethMbps = 0;
#endif
};
NetInfo netInfo();

// ---------------------------------------------------------------------------
// netSample / netStats: what the network stack itself is holding (1.3.0),
// for SYS's "Sockets", "TCP" and "Rx held" rows and the console's "net:"
// lines.
//
// Why it exists: on an S3 with PSRAM, CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP
// puts every lwIP allocation (connections, sockets, received packets) and the
// Wi-Fi driver's receive buffers in PSRAM, and lwIP here has no fixed pools
// (MEMP_MEM_MALLOC). So SYS's "Heap free", which is internal RAM, cannot see
// the network stack grow at all: HQ's flat heap over six hours of a degrading
// board ruled out nothing (2026-10-09). This is the view that can.
//
// netSample is the loop's, every pass: at most every 2 s it posts one walk to
// lwIP's own thread with tcpip_try_callback, which never waits, and collects
// the last one's answer. The walk reads only lwIP's lists from inside lwIP's
// thread (no lock to take, nothing freed under it) and costs microseconds.
// netStats is the last answer. lwip is false on the host, which counts its
// sockets from /proc and has no lwIP to walk.
//
// held is received data lwIP is keeping for somebody: segments out of order,
// data a connection refused, and segments waiting in a socket that nobody has
// read yet. On Wi-Fi each one is a driver receive buffer
// (CONFIG_ESP_WIFI_DYNAMIC_RX_BUFFER_NUM of them, 16 here), so held climbing
// towards that figure is the board about to drop packets, ping included.
// ---------------------------------------------------------------------------
struct NetStats {
    bool     lwip     = false;  // the TCP and held figures are real
    bool     valid    = false;  // a walk has answered (always on the host)
    uint8_t  socks    = 0;      // sockets open
    uint8_t  sockMax  = 0;      // the table's size
    uint8_t  listen   = 0;      // TCP listeners
    uint8_t  opening  = 0;      // SYN_SENT, SYN_RCVD
    uint8_t  up       = 0;      // ESTABLISHED
    uint8_t  closing  = 0;      // FIN_WAIT_1/2, CLOSING, CLOSE_WAIT, LAST_ACK
    uint8_t  timeWait = 0;
    uint8_t  backlog  = 0;      // connections lwIP accepted that nobody has accept()ed
    uint8_t  rxBufs   = 0;      // the Wi-Fi driver's receive buffers, for scale; 0 unknown
    uint8_t  resending = 0;     // connections retransmitting now: the far end, or the air, is losing packets
    uint16_t held     = 0;      // received pbufs lwIP is keeping (see above)
    uint16_t txQueued = 0;      // pbufs queued to send, all connections
    uint8_t  tcpPeak  = 0;      // the most connections (not listeners) since boot
    uint8_t  sockPeak = 0;
    uint16_t heldPeak = 0;
    uint8_t  known    = 0;      // what the board said it held when this walk was posted
    uint16_t answerMs = 0;      // how long lwIP's thread took to answer this walk
    uint16_t postFails = 0;     // walks lwIP's mailbox refused since boot (board)
    uint32_t waitMs   = 0;      // a walk out and not answered this long; 0 none out
    uint32_t at       = 0;      // millis the walk was collected, never 0 once one has been
};
// known is asked at the moment a walk is posted, so the board's own count and
// lwIP's are taken as close together as the stack allows; netSample calls it
// only then (every 2 s), never every pass. Only after Bbs::begin: posting
// asserts on a tcpip thread that has not started.
void     netSample(uint32_t now, uint8_t (*known)(void*), void* ctx);
NetStats netStats();

// ---------------------------------------------------------------------------
// gatewayIp: the default router's IPv4 address in network byte order, 0
// when there is none (no lease yet, or the host build with no stand-in
// router set). The address port mapping asks (src/core/portmap.*): both
// NAT-PMP and PCP speak only to the router on the board's own subnet, and
// this is a register read from the netif rather than anything that blocks.
//
// The interface it comes from is the one callers reach the board on, so on
// a board with a wired port it is the wire's gateway while the wire has an
// address, matching netInfo().ip.
// ---------------------------------------------------------------------------
uint32_t gatewayIp();

#ifdef BBS_HOST
// hostGatewayPort (host build only): the port of the stand-in router in
// BBS_HOST_GATEWAY ("a.b.c.d:port"), 0 when it named no port. On a board
// the protocols' port is fixed at 5351; on the host the test lanes run side
// by side and nothing should have to bind one shared number.
uint16_t hostGatewayPort();

// hostSsdpPort (host build only): the port of the stand-in router's SSDP
// responder, from BBS_HOST_SSDP, 0 when it is not set. On a board SSDP's
// port is 1900 (UPnP Device Architecture 1.1 section 1.3.1); a host test
// cannot bind one shared number across lanes, for the same reason
// hostGatewayPort exists. A board build has neither.
uint16_t hostSsdpPort();
#endif

#ifdef BBS_HAS_ETH
// ---------------------------------------------------------------------------
// Ethernet (BBS_HAS_ETH boards only: a W5500 on SPI, board.h's BBS_ETH_*).
//
// ethBegin: the chip, its driver and its own netif, DHCP with the hostname,
// started. Once, at boot, after esp_netif_init and the default event loop
// and before Wi-Fi starts. Non-blocking: the link and the address arrive as
// events, and ethInfo reads what they left. The driver's receive task is
// pinned to core 0 beside Wi-Fi and lwIP, so frames are never handled on
// the BBS loop's core. False when the chip does not answer; the board then
// runs on Wi-Fi alone, as with ethernet = no.
// ethInfo: link, address and speed as the last events left them: plain
// reads, cheap enough for every pass. up is an address on a live link.
// ---------------------------------------------------------------------------
struct EthInfo {
    bool     started = false;   // ethBegin succeeded
    bool     link    = false;
    bool     up      = false;
    bool     full    = false;
    uint16_t mbps    = 0;
    uint32_t ip      = 0;       // network order, 0 none
};
bool    ethBegin(const char* hostname);
EthInfo ethInfo();
#endif

// ---------------------------------------------------------------------------
// The SD card (the sd plugin). Optional: a board with no card is a complete
// board, and everything that must survive stays on internal flash whatever
// is plugged in.
//
// Mounting blocks. An SPI card negotiation is a few hundred milliseconds of
// synchronous work, and there is no way to do it from the BBS loop without
// every caller feeling it. So it happens at plugin start, before there are
// any callers, or when a sysop asks for it and knows what they asked for.
// Nothing polls for a card in the background, which is also why there is no
// insertion event: there is no card-detect line on the wiring this supports,
// and probing the bus to find out would be the same stall on a timer.
//
// Sizes are in kilobytes rather than bytes so a 32 GB card still fits a
// uint32_t. That avoids dragging 64-bit printf support into the image for
// the sake of one status line.
// ---------------------------------------------------------------------------
struct SdPins {
    // The board profile's (board.h). On the WROOM, the board Rob wired: CS
    // D5, MOSI D23, CLK D18, MISO D19. GPIO5 is a strapping pin, but it only
    // sets the SDIO slave timing, which this board never uses, so a card on
    // it cannot stop a boot (ESP32 datasheet, strapping pins). This said
    // otherwise until 0.22.0. On the Waveshare S3 the TF slot, 21/15/14/16.
    int8_t   cs   = BBS_SD_CS;
    int8_t   mosi = BBS_SD_MOSI;
    int8_t   clk  = BBS_SD_CLK;
    int8_t   miso = BBS_SD_MISO;
    // Bus speed in kHz. A setting rather than a constant because it is the
    // first thing to change when a card enumerates and then fails its first
    // real read, which is what dupont jumpers to a breakout produce: the card
    // is found at 400 kHz, the driver steps up, and the bus no longer carries
    // a clean edge. Telling a sysop to reflash to try a slower bus is not an
    // answer, so this is in system.cfg.
    uint16_t speedKHz = 20000;
};

struct SdInfo {
    char     type[12] = {};   // "SDSC", "SDHC/SDXC", "MMC", empty when unmounted
    uint32_t totalKB  = 0;
    uint32_t freeKB   = 0;
    uint32_t speedKHz = 0;
    bool     mounted  = false;
};

// sdMount: mount FAT32 at sdBase(). Blocking, see above. On failure writes a
// reason into err (a sysop has to be told which of "no card", "not FAT32" and
// "miswired" it was, because they are three different evenings) and returns
// false. Mounting when already mounted succeeds and changes nothing.
bool sdMount(const SdPins& pins, char* err, size_t errLen);

// sdUnmount: flush and release. Safe to call when not mounted.
void sdUnmount();

// sdBase: mount point, no trailing slash. Empty string when no card, which
// is the test callers should use: a board without a card is not an error.
const char* sdBase();

// sdInfo: whether a card is mounted, its type, bus speed and size (from the
// card's own registers: no I/O). freeKB is left 0 from 1.1.2: free space is
// a measurement (measure(PART_CARD)), the runner's, and core/space.h keeps it.
SdInfo sdInfo();

// sdSpace: the card's size and free space in bytes, read now (FAT's own
// figure, which can mean a scan): the runner's, never the loop's. False with
// no card. (The camera's until 1.1.2; every board's now.)
bool sdSpace(uint64_t& total, uint64_t& freeBytes);

// sdList: every entry of a folder on the card (path under sdBase(),
// "photos/timelapse"), with whether it is a folder and its size, in the
// order the card holds them, until fn returns false. One read of the folder:
// FatFs's own directory entry carries the size, so no entry is looked up
// again (a stat on FAT searches the folder from the top, which made a walk of
// a thousand photos a million entry reads). Dot entries are left out. False
// when the folder cannot be opened, or a read failed part way (1.2.0-link.15),
// so a partial folder is never taken for a whole one. The runner's: a big folder is a long
// read. (The camera's until 1.1.2.)
using SdListFn = bool (*)(void* ctx, const char* name, bool dir, uint32_t size);
bool sdList(const char* rel, SdListFn fn, void* ctx);

// ---------------------------------------------------------------------------
// The background runner's platform side (1.1.2, core/runner.h, which is the
// only user). One task at a time, on the BBS task's core three priorities
// below it, so it only ever gets the loop's idle time: that is the throttle.
//
// taskStart:     run fn once on a task of its own, its stack from the heap;
//                the task ends when fn returns. False when it would not
//                start. fn goes to the task as its parameter, not through a
//                global the task reads later (the old trampoline's bug).
// taskSleep:     give the processor away for ms (0: to anything waiting).
// taskStackFree: the least free stack the calling task has had, in bytes;
//                0 where it is not measured (the host).
// runLock/runUnlock: the runner's queue lock. Held for a few instructions,
//                never across I/O or taskStart.
// runWait:       the runner waits for work up to ms; true when woken.
// runWake:       wake it.
// ---------------------------------------------------------------------------
bool     taskStart(void (*fn)(), uint32_t stackBytes, const char* name);
void     taskSleep(uint32_t ms);
uint32_t taskStackFree();
void     runLock();
void     runUnlock();
bool     runWait(uint32_t ms);
void     runWake();

#ifdef BBS_HOST
// hostDiskOpen (host build only): disk::open and disk::dir report every open
// here, so a test can count what a path opened, and so a test can give the
// card and the flash a cost per open (1.1.2): the host's Linux filesystem
// costs nothing, which is exactly why every stall the audit found passed
// every host test. Both come from <data>/hostio.txt, "card_us flash_us" and
// then any of the words "log" and "nodns", read again every half second: a
// test switches them on for the one thing it measures.
void hostDiskOpen(const char* path, const char* mode);
// hostNoDns (host build only): hostio.txt says "nodns", so a name lookup
// fails the way a DNS server that has gone away makes one fail (1.1.2).
bool hostNoDns();
// hostRounds (host build only): the password's SHA-256 rounds, charged at
// what hostio.txt's "hash=N" says a thousand of them cost on a board (1.1.2).
// The host's processor does them in a fraction of a millisecond, so without
// this a test could never see them in a pass.
void hostRounds(uint32_t rounds);
#endif

// ---------------------------------------------------------------------------
// Device serial ports (1.3.0: more than one). port is the UART's number, 0
// to kSerialPorts - 1. The serial plugin (the bridge or the caller line)
// takes BBS_SERIAL_PORT, 2 as shipped; the ham radio's TNC another. Never
// the console's UART: flashing and the monitor keep working while a caller
// is on the line. On the host each port is a loopback, or a real device or
// pty when BBS_SERIAL_DEV<port> names one (BBS_SERIAL_DEV, as before 1.3.0,
// for port 2), so the bridge, the caller line and a TNC can be tested off
// the board.
//
// serialUsable: the chip has the port and the console is not on it.
// serialOpen: false when the port is unusable, already open (its owner
//   closes it first) or the pins are refused. rts and cts, both or neither,
//   turn on hardware flow control.
// serialRead never blocks and returns the bytes it had.
// serialWrite never blocks either (1.3.0): it hands the UART what its FIFO
//   has room for, and returns how much that was. A caller line at 9600 baud
//   takes about a byte a millisecond, and the old wait for a whole write to
//   be queued could hold the loop for most of a second.
// ---------------------------------------------------------------------------
constexpr uint8_t kSerialPorts = 3;
bool   serialUsable(uint8_t port);
bool   serialOpen(uint8_t port, int rxPin, int txPin, uint32_t baud, uint8_t bits, char parity,
                  uint8_t stop, int rtsPin = -1, int ctsPin = -1);
void   serialClose(uint8_t port);
bool   serialIsOpen(uint8_t port);
bool   serialSetLine(uint8_t port, uint32_t baud, uint8_t bits, char parity, uint8_t stop);
size_t serialRead(uint8_t port, uint8_t* buf, size_t cap);
size_t serialWrite(uint8_t port, const uint8_t* data, size_t n);
uint32_t serialFramingErrors(uint8_t port);   // wrong speed shows up here (autoprobe)

// A modem control line on a plain GPIO (1.3.0), for the serial caller line:
// the carrier detect a modem raises, or a terminal's DTR through a null
// modem, read as an input with a pull-up; or the board's own DTR, driven so
// a modem hangs up when the board does. serialCtlEnd lets the pin go. On the
// host an input reads the file BBS_HOST_GPIO_DIR/<pin> ('1' high, anything
// else low; no file reads high, the pull-up), so a test can drop a carrier.
void   serialCtlIn(int pin);
bool   serialCtlRead(int pin);
void   serialCtlOut(int pin, bool high);
void   serialCtlEnd(int pin);

// ---------------------------------------------------------------------------
// log: printf-style line to the console (UART on ESP32, stdout on host)
// ---------------------------------------------------------------------------
void log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

// ---------------------------------------------------------------------------
// The console as a byte pipe, for Improv Wi-Fi Serial (main.cpp): the port
// the board was flashed through, which is the one the browser holds open.
// On the ESP32 that is UART0, through the board's USB-serial bridge. On the
// S3 boards it is the chip's own USB (USB-Serial-JTAG): the Waveshare stick
// has no bridge at all, and UART0 goes only to two header pins that no
// browser will ever hear.
//
// consoleBegin: give the console a driver so it can be read without
//               blocking. Once, first thing at boot. False when the driver
//               would not install, and then Improv is off.
// consoleRead:  what has arrived, never waiting.
// consoleWrite: bytes exactly as given: no newline translation, which
//               stdout would do to a length or checksum byte of 0x0A. The
//               caller holds stdout's lock so a log line cannot land inside.
//               A port nobody is reading (a board on a charger) drops the
//               bytes rather than holding the loop.
// ---------------------------------------------------------------------------
bool   consoleBegin();
size_t consoleRead(uint8_t* buf, size_t cap);
void   consoleWrite(const uint8_t* b, size_t n);

// ---------------------------------------------------------------------------
// backupButtonBegin / backupButtonPressed: the physical button that opens
// the backup window. Pressed() returns true once per debounced press.
// A test build (BBS_BACKUP_TEST_OPEN) reports a press on every call.
// ---------------------------------------------------------------------------
void backupButtonBegin(int gpio);
bool backupButtonPressed(uint32_t now);

// ---------------------------------------------------------------------------
// activityLedBegin / activityPulse / activityTick: blink an LED on network
// traffic. Pulse turns it on, tick turns it off BBS_LED_PULSE_MS later.
// gpio -1 disables it. Begin may be called more than once: app_main brings
// the LED up before the network for the BOOT-hold watch, and Bbs::begin's
// call for the same pin then changes nothing.
// ---------------------------------------------------------------------------
void activityLedBegin(int gpio);
void activityPulse(uint32_t now);
void activityTick(uint32_t now);

// ledSignal: hold the activity LED on for ms, for something worth noticing
// rather than ordinary traffic. Used once at boot so a sysop can see the
// board is listening instead of guessing and dialling in too early.
void ledSignal(uint32_t now, uint32_t ms);

// ---------------------------------------------------------------------------
// diskPulse / diskSeen: storage was touched, for the lights plugin's drive
// light.
//
// Called from the storage paths themselves, so it has to cost nothing worth
// measuring: it records the time and bumps a count, and lights nothing. The
// plugin reads diskSeen() at its own frame rate and decides what that looks
// like, so a board with no lights pays two stores per call and no more.
// Counts rather than a flag, because two readers (or a reader that missed a
// frame) must each see "something happened since I last looked" without
// clearing it for the other. They wrap; only a change means anything.
//
// DISK_CARD is the SD card, DISK_FLASH the board's own LittleFS partitions,
// DISK_ERROR a read or write that failed on either.
// ---------------------------------------------------------------------------
enum DiskKind : uint8_t { DISK_CARD, DISK_FLASH, DISK_ERROR, DISK_KINDS };
void diskPulse(DiskKind kind);

struct DiskSeen {
    uint32_t at[DISK_KINDS]    = {};   // millis of the last pulse of each kind
    uint16_t count[DISK_KINDS] = {};   // pulses of each kind, wrapping
};
DiskSeen diskSeen();

// ---------------------------------------------------------------------------
// Addressable pixels: WS2812B, for the lights plugin's two outputs.
//
// On the board each output is an RMT transmit channel, the peripheral that
// exists so nobody has to bit-bang a 150 ns tolerance in a critical section
// on a chip that is also running Wi-Fi. A frame is handed over and goes out
// in hardware; pixelsShow never waits for it. On the host each output is a
// record of the last frame shown, which is what the tests read back.
//
// Colours go in as RGB, three bytes a pixel, and come back out of
// pixelsFrame as RGB. The order they go out on the wire is each output's,
// given at pixelsBegin: GRB on a WS2812B, but not on every strip sold as one,
// and the Waveshare S3's onboard pixel appears to want RGB. This layer does
// the reordering; the plugin only names the order (1.1.0).
//
// pixelsBegin: claim a pin for an output of count pixels, in one of the
//              PixOrder orders. False when the pin cannot drive one, or no
//              RMT channel is free. Beginning an output that is already
//              running ends it first.
// pixelsEnd:   dark, then let the pin go. Waits up to a few milliseconds for
//              a frame in flight, which is why only a plugin's stop calls it.
// pixelsShow:  send a frame. False while the last one is still going out, in
//              which case the caller simply draws a fresh one next time. A
//              frame identical to the last one sent is not sent again.
// pixelsFrame: the last frame this output was given, as RGB, into room for
//              cap pixels (cap * 3 bytes), and how many it wrote. 0 for an
//              output that is not running. What LIGHTS shows, and what the
//              tests read.
// ---------------------------------------------------------------------------
constexpr uint8_t kPixelOuts = 2;     // the drive light and the effect strip

// kPixelMax: the most pixels an output may have, on every chip (1.1.0; ten
// before the strip's length became a setting). Every buffer that holds a
// frame is this long, statically.
//
// Sixteen, because that is what every link in the chain can carry, the
// tightest first:
//   - CONFIG's Pixels page, one row a pixel for manual mode, holds sixteen
//     rows (Form::kMaxFields). A seventeenth pixel could never be given an
//     effect. lights.cpp asserts it.
//   - The ESP32 sends a whole frame out of the RMT channel's own memory with
//     no refill, because a refill a Wi-Fi interrupt delays by one bit time
//     stretches a low into a latch. 16 x 24 + 2 = 386 symbols is 7 of its
//     eight 64-symbol blocks, and the drive light has the eighth. 18 would
//     fit; 19 would not.
//   - The S3's blocks are 48 symbols, so that way it holds 13 beside the
//     drive light. Its strip goes on the one RMT channel with DMA instead
//     (TX channel 3), where the whole frame sits in a DMA buffer: the same
//     no-refill property, with room for far more than sixteen.
constexpr uint8_t kPixelMax  = 16;

// The orders a pixel's bytes can go out in. kPixWire[order][k] is the RGB
// channel (0 red, 1 green, 2 blue) sent as the k-th byte. The words for
// them, in the same order, are lights.h's kOrders.
enum PixOrder : uint8_t { PIX_GRB, PIX_RGB, PIX_BRG, PIX_RBG, PIX_GBR, PIX_BGR, PIX_ORDERS };
constexpr uint8_t kPixWire[PIX_ORDERS][3] = {
    { 1, 0, 2 }, { 0, 1, 2 }, { 2, 0, 1 }, { 0, 2, 1 }, { 1, 2, 0 }, { 2, 1, 0 },
};

bool    pixelsBegin(uint8_t out, int pin, uint8_t count, uint8_t order = PIX_GRB);
void    pixelsEnd(uint8_t out);
bool    pixelsShow(uint8_t out, const uint8_t* rgb, uint8_t count);
uint8_t pixelsFrame(uint8_t out, uint8_t* rgb, uint8_t cap);

#ifdef BBS_HAS_LCD
// ---------------------------------------------------------------------------
// The panel (BBS_HAS_LCD boards only: the panel plugin). An ST7789 on SPI,
// through the IDF's esp_lcd, colour data sent with DMA and never waited for.
// On the host, a record of the glass the tests can read back.
//
// lcdBegin:      bring the panel up on these settings: the bus, the reset,
//                the controller's init, the backlight. Blocking, about a
//                third of a second, so a plugin's start only. False with a
//                reason in err. Beginning again ends what was up first.
// lcdSame:       up, on exactly these settings. A CONFIG save restarts every
//                plugin, and a panel whose settings did not change has no
//                reason to go dark and through its reset for it.
// lcdEnd:        backlight off, the panel asleep, the bus given back.
// lcdReady:      nothing is on the wire: lcdDraw may be called. Colour data
//                goes out by DMA while the BBS loop gets on with everything
//                else, and this is how the panel plugin knows it is done.
// lcdBandPixels: the most pixels one lcdDraw can take (a staging buffer in
//                internal DMA memory, allocated at lcdBegin: DMA cannot
//                reach PSRAM without the SPI driver allocating a bounce
//                buffer per transfer, which would be heap in the loop).
// lcdDraw:       copy a w x h rectangle of fb (native RGB565, stride pixels
//                a row) to the staging buffer and send it to x, y. False,
//                sending nothing, when not ready or too big for one band.
// lcdBacklight:  percent, 0 dark.
// psramAlloc:    a block of the board's PSRAM, for a framebuffer (110 KB at
//                320 x 172), or nullptr. At a plugin's start, never in the
//                loop. psramFree gives it back.
// ---------------------------------------------------------------------------
struct LcdCfg {
    int8_t   mosi = -1, sclk = -1, cs = -1, dc = -1, rst = -1, bl = -1;
    uint16_t width = 0, height = 0;   // as drawn, after rotation
    uint16_t xoff = 0, yoff = 0;      // where that window sits in the controller's RAM
    uint16_t rotation = 0;            // 0, 90, 180 or 270
    bool     invert = false;          // INVON: an IPS panel is normally black
    bool     bgr = false;             // the panel's colour order
    bool     mirror = false;          // glass wired mirrored against the controller's RAM
    uint8_t  mhz = 10;                // the SPI clock
    uint8_t  backlight = 100;         // percent
};

bool     lcdBegin(const LcdCfg& c, char* err, size_t errLen);
bool     lcdSame(const LcdCfg& c);
void     lcdEnd();
bool     lcdReady();
uint32_t lcdBandPixels();
bool     lcdDraw(const uint16_t* fb, uint16_t stride, uint16_t x, uint16_t y, uint16_t w, uint16_t h);
void     lcdBacklight(uint8_t pct);
void*    psramAlloc(size_t n);
void     psramFree(void* p);

// An RGB panel (BBS_LCD_RGB, platform_esp32_rgb.cpp) answers the same calls:
// the width and height are the picture the plugin draws, shown at
// BBS_LCD_SCALE; lcdReady is true while the panel is up (a draw is a copy
// into the picture on the glass, never a wait); the backlight is on or off.

#ifdef BBS_HAS_TOUCH
#ifdef BBS_TOUCH_POLL
// touchPoll (the 4.3B's GT911, BBS_TOUCH_POLL, platform_esp32_rgb.cpp): the
// touch controller's latest report, if it has a new one: true with down
// saying whether a finger is on the glass, false when there is nothing new
// (nothing changed since the last report) or no controller answered. One
// short I2C exchange (about 150 us), so the panel plugin polls it at most
// every 50 ms from its tick.
bool touchPoll(bool& down);
#else
// ---------------------------------------------------------------------------
// The glass's touch controller (BBS_HAS_TOUCH, board.h), read as taps: an
// interrupt on its INT line counts them, and the panel takes the count from
// its tick. Nothing on the BBS loop touches the I2C bus.
//
// touchBegin:  the INT line's interrupt, and once, at a plugin's start
//              (blocking, a few ms), the controller asked over I2C who it
//              is and told to pulse INT on a touch. False with a reason in
//              err when it did not answer; the taps still count if INT
//              pulses anyway. Beginning again is harmless.
// touchChip:   the chip ID it answered with, 0 for none.
// touchTaps:   taps since the last call: INT falling edges at least
//              kTapGapMs apart, since a held finger pulses INT about every
//              10 ms. Taken under the ISR's lock, safe from the loop.
//              The interrupt stays for the life of the boot.
// ---------------------------------------------------------------------------
constexpr uint32_t kTapGapMs = 250;
bool     touchBegin(char* err, size_t errLen);
uint8_t  touchChip();
uint16_t touchTaps();
#endif  // BBS_TOUCH_POLL
#endif  // BBS_HAS_TOUCH
// ---------------------------------------------------------------------------
// jpegDecode (BBS_HAS_LCD boards, for panel skins): a baseline JPEG read
// through rd (fill buf with up to n bytes and say how many; buf null means
// skip n) and handed to put a block at a time: RGB888, w x h pixels at x, y,
// row after row. put returns false to stop. BLOCKS for as long as the
// picture takes (about 150 ms for 480 x 320 on an S3, plus the reads), so a
// background runner's job (core/runner.h), never the loop's. The ESP32-S3's is the TJpgDec
// in its ROM (R0.01, no flash); the host's is R0.03 (host/tjpgd). Neither
// checks what the other refuses: skin::checkJpeg does, first.
// 0 when the picture was decoded whole; otherwise the decoder's own result
// code (TJpgDec's JRESULT: 1 put stopped it, 2 the input ran out, 3 or 4 out
// of memory, 6 to 8 a format it cannot do).
// scale (1.2.1, the panel's new-photo show): the picture handed over at
// 1 / (1 << scale), 0 to 3, TJpgDec's own descaling (JD_USE_SCALE is 1 in the
// S3 ROM's build, esp32s3/rom/tjpgd.h, and in the host's). The output is then
// exactly (width >> scale) x (height >> scale); width and height are still
// the file's own. At 1/8 the decoder skips the IDCT; at 1/2 and 1/4 it does
// the whole decode and keeps every other or fourth pixel, so the time saved
// is the output's, not the Huffman decode's.
// ---------------------------------------------------------------------------
using JpegRead = size_t (*)(void* ctx, uint8_t* buf, size_t n);
using JpegPut  = bool (*)(void* ctx, uint16_t x, uint16_t y, uint16_t w, uint16_t h, const uint8_t* rgb);
int      jpegDecode(JpegRead rd, JpegPut put, void* ctx, uint16_t& width, uint16_t& height,
                    uint8_t scale = 0);
#endif  // BBS_HAS_LCD

#if defined(BBS_SD_CS_EXPANDER) || defined(BBS_LCD_RGB)
// boardExpander: the board's I2C bus and its CH422G expander up, the port
// driven as the board wants it at rest (the card selected, the resets let
// go, the backlight off). Once; true at once after that. The sd plugin's
// mount and the panel's start both call it, whichever comes first.
bool boardExpander();
#endif

#ifdef BBS_HAS_CHIP_TEMP
// chipTemp: the chip's own temperature sensor (the die, not the room), in
// tenths of a degree C. False before it has started or when a read fails.
// A register read and a conversion, microseconds: safe from the loop, a few
// times a minute.
bool chipTemp(int& tenthsC);
#endif

#ifdef BBS_HAS_CAMERA
// ---------------------------------------------------------------------------
// The camera (BBS_HAS_CAMERA boards only: the camera plugin). Everything here
// but pinOut and camDmaLargest BLOCKS, for up to seconds, and is called only
// from the camera's worker task (taskStart), never from the BBS loop: the
// loop is cooperative, and a sensor's bring-up stalling it would stall every
// caller (Rob's rule no. 1: the online experience without lag is paramount).
//
// camOpen:       bring the sensor up with these settings (pins from board.h).
//                err says why not; the sensor found is named in the log.
// camGrab:       one frame; the pointer is good until camRelease. False
//                after a second with no frame. JPEG from a sensor that
//                encodes, RGB565 (w x h x 2, high byte first) from one that
//                does not: camRaw says which.
// camRaw:        the sensor up now gives RGB565, for jpegRaw to encode.
// camSensor:     the name of the sensor the last bring-up found, "" before
//                one has.
// camMaxSize:    the largest frame that sensor gives, false before a
//                bring-up has found one.
// camMeter:      what the sensor's auto exposure is doing, read from the
//                sensor while the camera is up (a few register reads, the
//                worker's). CAM_METER_LUMA: a = its frame average, b = the
//                average it aims for (the GC0308: 0xD4, 0xD3).
//                CAM_METER_EXPOSURE: a = exposure lines, b = gain (the
//                OV2640: sensor bank 0x45/0x10/0x04 and 0x00).
//                CAM_METER_NONE for any other.
// camQuality:    the sensor's JPEG quality, changed while it runs.
// camClose:      the sensor down and its memory back: the 32 KB DMA block and
//                the frame buffer. The camera is never left running.
// camDmaLargest: the largest internal DMA-capable block free now, which a
//                bring-up needs kCamDmaBlock of. No I/O, but it walks the
//                heap: once a snap, never a tick.
// camInternalFree: internal RAM free now, the DMA reserve pool included.
//                A bring-up needs kCamInternal of it: the DMA block, the
//                driver's own 4 KB task and its small change. The caller's
//                own task stack is on top (the plugin adds its worker's).
// camAlloc:      a block for a copy of a frame or the re-encoder's buffers,
//                PSRAM first. camFree gives it back.
// The camera's worker is a job on the background runner since 1.1.2
// (core/runner.h); taskStart, sdSpace and sdList moved out of this block.
// pinOut:       a GPIO as an output, driven high or low (the flash pin).
// jpegMark:      re-encode a JPEG a strip of rows at a time, calling draw on
//                each strip (RGB888) before it is encoded, and out with the
//                result as it is made. quality 1 to 100, higher is better.
//                False when this build cannot (the host) or the picture did
//                not decode; out may then have had a part, to discard.
// jpegRaw:       encode an RGB565 frame (camRaw) the same way, drawing on
//                each strip first. False when this build cannot (the host).
// jpegHist:      decode a JPEG at an eighth of its size and hand the
//                pixels (RGB888) to fn a block at a time, for a histogram:
//                the entropy decoding without the full picture. False when
//                this build cannot or the picture did not decode.
// ---------------------------------------------------------------------------
struct CamCfg {
    const char* size    = "svga";     // one of BBS_CAM_SIZES
    uint8_t     quality = 12;         // the sensor's, 0-63, lower is better
    bool        flip    = false;
    bool        mirror  = false;
    int8_t      bright = 0, contrast = 0, saturation = 0, exposure = 0;   // -2..2
    uint8_t     wb      = 0;          // auto|sunny|cloudy|office|home
    uint8_t     effect  = 0;          // none|negative|grey|red|green|blue|sepia
    // Register writes for one sensor, by its PID, made after the driver's
    // own settings at every bring-up (a page select included, in order):
    // what the plugin knows a sensor's driver leaves out. None when 0.
    uint16_t    regsPid = 0;
    uint8_t     nRegs   = 0;
    uint8_t     regs[8][2] = {};
};

using MarkRowsFn = void (*)(void* ctx, uint8_t* rgb, uint16_t width, uint16_t y0, uint16_t rows);
using MarkOutFn  = bool (*)(void* ctx, const uint8_t* p, size_t n);

// What a bring-up of the ESP32's JPEG path takes from internal RAM
// (esp32-camera 2.1.7, read from its source): one 32,768-byte DMA buffer,
// eight half buffers of 4 KB that the ESP32's JPEG path fixes whatever
// CAMERA_DMA_BUFFER_SIZE_MAX says (target/esp32/ll_cam.c ll_cam_dma_sizes),
// in ONE piece (cam_hal.c cam_dma_config), with its sixteen descriptors and
// the driver's object beside it; then cam_task's 4 KB stack, its queues,
// the SCCB bus and the sensor's state. The block is rounded up to cover
// the descriptors and the heap's own headers.
//
// The S3 (ETH 1.0.1, WS2 1.0.1, 1.1.2) takes 16 x 1 KB for JPEG
// (target/esp32s3/ll_cam.c, ll_cam_dma_sizes) and at most
// CAMERA_DMA_BUFFER_SIZE_MAX for raw frames, which an S3 camera board's
// sdkconfig layer sets to 16 KB. The ESP32's figure there refused every snap
// on the ESP32-S3-ETH, whose largest internal DMA block sits near 28-31 KB
// with SSH running.
#if defined(BBS_CHIP_S3) && defined(ESP_PLATFORM)
static_assert(CONFIG_CAMERA_DMA_BUFFER_SIZE_MAX <= 16384,
              "an S3 camera board sets CAMERA_DMA_BUFFER_SIZE_MAX to 16384 in its sdkconfig layer");
constexpr uint32_t kCamDmaBlock = 16384u + 1024u;
#else
constexpr uint32_t kCamDmaBlock = 32768u + 1024u;
#endif
constexpr uint32_t kCamInternal = kCamDmaBlock + 4096u + 2048u;

bool     camOpen(const CamCfg& c, char* err, size_t errLen);
bool     camGrab(const uint8_t*& buf, size_t& len, uint16_t& w, uint16_t& h);
void     camRelease();
void     camClose();
// camPowerWaitMs: on a board whose PWDN line switches the camera's supply
// (board.h BBS_CAM_PWDN_IS_POWER, 1.2.1-eth.9), how long the supply must
// stay off before a bring-up may switch it on again; 0 when it may now, and
// always 0 on every other board. A counter read, for the loop: the camera
// holds a job in its own phase until this says 0, so the wait never sits on
// the shared runner. camNoSensor: the last camOpen on such a board found no
// sensor, worth one more try after a full off; false on every other board.
uint32_t camPowerWaitMs();
bool     camNoSensor();
// camRestart: the sensor down and up again at new settings (the first snap
// of a boot, brought up again at the size the sensor really gives), with a
// power-switched supply left on between, so it waits no off time.
bool     camRestart(const CamCfg& c, char* err, size_t errLen);
uint32_t camDmaLargest();
uint32_t camInternalFree();
bool     camRaw();
const char* camSensor();
bool     camMaxSize(uint16_t& w, uint16_t& h);
enum CamMeter : uint8_t { CAM_METER_NONE = 0, CAM_METER_LUMA, CAM_METER_EXPOSURE };
CamMeter camMeter(uint16_t& a, uint16_t& b);
bool     camQuality(int quality);
void*    camAlloc(size_t n);
void     camFree(void* p);
void     pinOut(int pin, bool high);
bool     jpegMark(const uint8_t* jpg, size_t len, uint8_t quality, MarkRowsFn draw, void* dctx,
                  MarkOutFn out, void* octx, uint16_t& width, uint16_t& height);
bool     jpegRaw(const uint8_t* rgb565, uint16_t w, uint16_t h, uint8_t quality, MarkRowsFn draw, void* dctx,
                 MarkOutFn out, void* octx);
using HistPixFn = void (*)(void* ctx, const uint8_t* rgb, size_t pixels);
bool     jpegHist(const uint8_t* jpg, size_t len, HistPixFn fn, void* ctx);
#endif  // BBS_HAS_CAMERA

#if defined(BBS_HAS_SSH) && BBS_HAS_SSH
// ---------------------------------------------------------------------------
// The SSH server's footing (1.1.2, S3 only: src/core/sshd.cpp).
//
// sideTask:      run fn(arg) for ever on a task of its own, on core 0 just
//                above idle (BBS_SSH_PRIO), so key exchange and crypto never
//                run in the BBS loop and Wi-Fi and lwIP preempt it whenever
//                they want the CPU. Internal stack. The host: a thread.
// sideStackFree: the least free stack the calling task has had, bytes.
// wakeOpen:      an eventfd, which the loop's select() waits on beside the
//                sockets. It is a VFS descriptor, not an lwIP socket, so it
//                costs none of the sixteen. -1 when none could be made.
//                The board registers the eventfd driver on the first call,
//                for wakeMax descriptors.
// wakePost:      make it readable.
// wakeTake:      make it unreadable again; true when it had been posted.
// extAlloc:      a block of PSRAM first, internal RAM only when PSRAM has
//                none; extRealloc and extFree to match. For wolfSSH's and
//                wolfCrypt's every allocation and the session rings.
// extFreeBytes:  PSRAM free now. The host plays a board: BBS_HOST_PSRAM
//                bytes (8 MB when unset), less what extAlloc holds.
// ---------------------------------------------------------------------------
bool     sideTask(void (*fn)(void*), void* arg, uint32_t stackBytes, const char* name);
uint32_t sideStackFree();
int      wakeOpen(uint8_t wakeMax);
void     wakePost(int fd);
bool     wakeTake(int fd);
void*    extAlloc(size_t n);
void*    extRealloc(void* p, size_t n);
void     extFree(void* p);
uint32_t extFreeBytes();
#endif  // BBS_HAS_SSH

// ---------------------------------------------------------------------------
// resetReason / resetWasCrash: why this boot happened, in words a sysop can
// read. A crash that reboots cleanly is invisible, so the board has to say
// so itself rather than leaving somebody to infer it from an uptime that
// keeps starting over.
// ---------------------------------------------------------------------------
const char* resetReason();
bool        resetWasCrash();

// ---------------------------------------------------------------------------
// Recovery without a reflash (1.1.0, core/recovery). Additive: nothing above
// changed to make room for these.
// ---------------------------------------------------------------------------

// bootButtonDown: is the BOOT button (BBS_BOOT_GPIO) pressed right now? now
// is the caller's clock, which the host build plays a simulated hold against
// (BBS_BOOT_HOLD_MS, pressed from 500 ms for that long). The board sets the
// pin up on the first call, so it can be asked before anything else runs.
bool bootButtonDown(uint32_t now);

// ledOverride: take the activity LED away from traffic. 1 holds it on, 0
// holds it off, -1 hands it back. While it is held, activityPulse,
// activityTick and ledSignal leave it alone. Remembered if the LED is not
// set up yet, and applied when activityLedBegin runs.
void ledOverride(int8_t state);

// ledSilent: silent mode (1.1.0, core/silent). While it is on, traffic and
// ledSignal leave the activity LED dark, and it is put out at once. Off hands
// it back to traffic, dark until the next pulse. ledOverride outranks it: the
// BOOT-hold watch shows its stages to the person holding the button, who is
// standing at the board and asked. Remembered if the LED is not set up yet.
void ledSilent(bool on);

// factoryErase: erase the userdata and logs partitions, whole. Never the
// screens partition, the firmware or the SD card. The board is to restart
// straight after, and the mount at boot formats what it finds erased. False
// with the partition's name in err when one could not be erased.
bool factoryErase(char* err, size_t errLen);

// restart: restart the board, leaving note for the next boot to read through
// restartNote. Does not return on the board. The host build starts itself
// again in place, which is what lets a test see the boot that follows.
void restart(uint8_t note);

// restartNote: the note the previous boot left with restart, or 0. Only a
// software restart carries one: a power cut or a crash says nothing, however
// the memory it lived in happens to read.
uint8_t restartNote();

// ---------------------------------------------------------------------------
// inflateRaw: decode a raw DEFLATE stream (ZIP method 8). in() fills a
// buffer and returns the byte count (0 = end of input); out() takes
// decoded bytes and returns false to abort (size cap). True on a clean end.
// Uses temporary heap (about 43 KB on ESP32), released before returning.
// ---------------------------------------------------------------------------
using InflateIn  = size_t (*)(void* ctx, uint8_t* buf, size_t cap);
using InflateOut = bool   (*)(void* ctx, const uint8_t* data, size_t n);
bool inflateRaw(InflateIn in, InflateOut out, void* ctx);

} // namespace plat
