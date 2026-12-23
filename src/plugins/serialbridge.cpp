/*
 * ===========================================================================
 *  µnleashed BBS
 *  Electronic freedom on a microcontroller.
 * ===========================================================================
 *
 * File:         src/plugins/serialbridge.cpp
 * Module:       Plugins / serial bridge and serial caller line
 *
 * Purpose:      Two modes on one UART (1.3.0), chosen in CONFIG serial.
 *
 *               Bridge: shares a serial device with the callers. One
 *               operator types at the device, any number of watchers see the
 *               same stream, so one window can drive a modem or a board
 *               while others watch from anywhere on the BBS.
 *
 *               Caller line: a terminal, a home computer's RS-232 port or a
 *               modem on the UART is a caller, on a node of the ten kept for
 *               it (src/core/line.h). Detection, login, chat and files as
 *               over telnet; the line is physical, so it counts as the
 *               board's own network for the published default password and
 *               staff. A call starts at the first key (hang-up "idle" or
 *               "dtr") or when the carrier pin goes active ("dcd"), and ends
 *               at logoff, at the carrier dropping, or after the idle limit.
 *
 * Design:       The device is on the second UART, never the console, so
 *               flashing and the serial monitor keep working. The plugin
 *               owns each joined session: the operator's keys go straight
 *               out the port, a watcher's keys only leave or ask for the
 *               seat. Device output goes to everyone through the terminal
 *               layer, so a C64 sees readable PETSCII. A watcher who
 *               cannot keep up is told how much it skipped rather than
 *               holding up the device or the other viewers. A small
 *               scrollback replays what just happened to whoever joins.
 *
 *                 [plugin:serial]
 *                 enabled = yes
 *                 read    = all        who may watch
 *                 write   = staff      who may hold the operator seat
 *                 admin   = sysop      who may change pins
 *                 rx = 16              UART2 defaults; any free pin works
 *                 tx = 17
 *                 baud = 115200
 *                 format = 8N1
 *
 * Libraries:    none (libc)
 * Targets:      ESP32-WROOM-32E (ESP-IDF 5.3.1) and the Linux host build
 * See also:     PLUGINS.md, COMMANDS.md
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
#include "../core/bbs.h"
#include "../core/bbs_util.h"
#include "../core/plugin.h"
#include "../core/line.h"
#include "../platform/platform.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace bbsu;

namespace {

constexpr const char kName[]      = "serial";
constexpr uint16_t   kScrollback  = 1024;     // bytes replayed to a joiner
constexpr uint16_t   kReadChunk   = 128;      // bytes taken from the port per tick
constexpr uint16_t   kRoomNeeded  = 512;      // output room a watcher must have
constexpr uint8_t    kPort        = BBS_SERIAL_PORT;   // the UART this plugin takes (1.3.0)

// The board profile's (board.h): UART2's usual 16 and 17 on a WROOM-32E,
// header IO2 and IO1 on the Waveshare S3, whose 16 and 17 are its TF slot
// and whose RXD and TXD carry the ROM's boot banner.
int      g_rx = BBS_SERIAL_RX, g_tx = BBS_SERIAL_TX;
uint32_t g_baud   = 115200;
uint8_t  g_bits   = 8, g_stop = 1;
char     g_parity = 'N';
uint8_t  g_index  = 0xFF;
Session* g_operator = nullptr;

// The caller line (1.3.0). Read from the file at every start, defaults first.
enum : uint8_t { MODE_BRIDGE, MODE_CALLER };
enum : uint8_t { FLOW_NONE, FLOW_XON, FLOW_RTS };
enum : uint8_t { HANG_IDLE, HANG_DCD, HANG_DTR };
enum : uint8_t { L_IDLE, L_ON, L_HOLD };
uint8_t  g_mode = MODE_BRIDGE, g_flow = FLOW_NONE, g_hang = HANG_IDLE;
int      g_rts = -1, g_cts = -1, g_sig = -1;
bool     g_activeHigh = false;           // low behind a MAX3232, which inverts
uint8_t  g_idleMin = 10;
uint8_t  g_node    = BBS_MAX_NODES;
uint8_t  g_lst     = L_IDLE;
uint32_t g_holdAt = 0, g_holdMs = 0, g_lastPoll = 0;
bool     g_xoff    = false;              // the terminal sent XOFF: hold output
uint32_t g_xoffAt  = 0;                  // since when (a pause has the idle limit too)
bool     g_rxOff   = false;              // the board sent XOFF: the terminal holds its keys
bool     g_rxWant  = false;              // what it should have been told (keysOff)
bool     g_spent   = false;              // this carrier has had its call: a key or a new one answers
uint8_t  g_dcdN    = 0;                  // carrier polls in a row against the state the line is in
uint8_t  g_ncAt    = 0;                  // how much of kNoCarrier the modem has just said
uint32_t g_ncFrom  = 0;                  // and when its line feed came
// The control pin stop() left as it was for a call still on: released when
// that call ends (lineEnded) or by a start() that does not carry it on.
int      g_relPin  = -1;
bool     g_relDtr  = false;
bool     g_relHigh = false;
bool     g_running = false;              // between a start that opened the port and stop
// line_local: whether the line counts as the board's own network. Unset (-1)
// follows the hang-up: a line a key starts is a terminal somebody is sitting
// at; one started by carrier or ended with DTR is a modem, and a modem is
// anybody with a phone.
int8_t   g_localSet = -1;
bool isLocal() { return g_localSet >= 0 ? g_localSet == 1 : g_hang == HANG_IDLE; }
cline::Line g_line;

// The line's input, drained from the UART every tick whether or not the
// session can take it yet, so an XON is seen even while the caller's output
// is held back by the XOFF before it (the core only asks for input while
// there is output room, and an XON left in the UART would never be read).
// Heap, at the caller line's start, like the bridge's scrollback.
// Room for a tick's worth at 115200 above the mark where a terminal on
// XON/XOFF is told to hold its keys, and well above it at any speed a
// terminal of the kind that has XON/XOFF runs at.
constexpr uint16_t kInRing  = 1024;
constexpr uint16_t kInHigh  = 512;       // XOFF to the terminal from here
constexpr uint16_t kInLow   = 64;        // and XON again
constexpr uint32_t kPauseMs = 2000;      // an XOFF this long is a person's pause, not a buffer
constexpr uint8_t  kDcdUp   = 2;         // carrier polls (50 ms) before it is believed: up
constexpr uint8_t  kDcdDown = 4;         // and down, so a bounce does not end a call
constexpr uint8_t  kWakeMax = 64;        // what an idle line looks at before it answers
uint8_t* g_in     = nullptr;
uint16_t g_inHead = 0, g_inLen = 0;
uint32_t g_inLost = 0;                   // keys dropped with the ring full

// Allocated in start() and freed in stop(), the way chat's room history is.
// The plugin is off on most boards, and a static buffer made every one of
// them pay 1,024 bytes of DRAM for a serial device they do not have.
char*    g_back    = nullptr;
uint16_t g_backLen = 0;
uint32_t g_rxBytes = 0, g_txBytes = 0;

// ---------------------------------------------------------------------------
// config
// ---------------------------------------------------------------------------
void parseFormat(const char* v) {                 // "8N1"
    if (strlen(v) < 3) return;
    if (v[0] >= '5' && v[0] <= '8') g_bits = static_cast<uint8_t>(v[0] - '0');
    char p = static_cast<char>(toupper(static_cast<unsigned char>(v[1])));
    if (p == 'N' || p == 'E' || p == 'O') g_parity = p;
    if (v[2] == '1' || v[2] == '2') g_stop = static_cast<uint8_t>(v[2] - '0');
}

uint8_t pick(const char* v, const char* const* names, uint8_t n, uint8_t dflt) {
    for (uint8_t i = 0; i < n; ++i) if (ieq(v, names[i])) return i;
    return dflt;
}

const char* const kModes[]  = { "bridge", "caller" };
const char* const kFlows[]  = { "none", "xonxoff", "rtscts" };
const char* const kHangs[]  = { "idle", "dcd", "dtr" };
const char* const kActive[] = { "low", "high" };

void readKey(void* ctx, const char* key, const char* value) {
    (void)ctx;
    long n = strtol(value, nullptr, 10);
    if      (!strcmp(key, "mode"))        g_mode = pick(value, kModes, 2, MODE_BRIDGE);
    else if (!strcmp(key, "line_flow"))   g_flow = pick(value, kFlows, 3, FLOW_NONE);
    else if (!strcmp(key, "line_rts"))    g_rts  = static_cast<int>(n);
    else if (!strcmp(key, "line_cts"))    g_cts  = static_cast<int>(n);
    else if (!strcmp(key, "line_hangup")) g_hang = pick(value, kHangs, 3, HANG_IDLE);
    else if (!strcmp(key, "line_pin"))    g_sig  = static_cast<int>(n);
    else if (!strcmp(key, "line_active")) g_activeHigh = pick(value, kActive, 2, 0) == 1;
    else if (!strcmp(key, "line_local"))  g_localSet = static_cast<int8_t>(ieq(value, "yes") ? 1 : ieq(value, "no") ? 0 : -1);
    else if (!strcmp(key, "line_idle"))   g_idleMin = n >= 1 && n <= 60 ? static_cast<uint8_t>(n) : 10;
    else if (!strcmp(key, "line_node"))   g_node = n >= 1 && n <= BBS_MAX_NODES ? static_cast<uint8_t>(n)
                                                                                : BBS_MAX_NODES;
    else if (!strcmp(key, "rx"))     g_rx = static_cast<int>(strtol(value, nullptr, 10));
    else if (!strcmp(key, "tx"))     g_tx = static_cast<int>(strtol(value, nullptr, 10));
    else if (!strcmp(key, "baud"))   g_baud = static_cast<uint32_t>(strtoul(value, nullptr, 10));
    else if (!strcmp(key, "format")) parseFormat(value);
}

// badPin: pins that are not ours to use. The ranges are the chip's
// (board.h), and the console's pins where the console is UART0
// (BBS_CONSOLE_UART0, the rule CONFIG's pin check uses too): the ESP32's 1
// and 3, the Makerfabs' 43 and 44. An S3 on its own USB has UART0 free.
bool badPin(int pin, bool output) {
    if (pin < 0 || pin > BBS_GPIO_MAX) return true;
    if (syscfg::pinProblem(pin)) return true;                // internal flash
    if (output && pin > BBS_GPIO_OUT_MAX) return true;       // input only
#if BBS_CONSOLE_UART0
    if (pin == BBS_CONSOLE_TX || pin == BBS_CONSOLE_RX) return true;   // the console UART
#endif
    return false;
}

// ---------------------------------------------------------------------------
// scrollback
// ---------------------------------------------------------------------------
void keep(const uint8_t* data, size_t n) {
    if (!g_back) return;                          // not started: nothing to keep it in
    if (n >= kScrollback) { data += n - kScrollback; n = kScrollback; }
    if (g_backLen + n > kScrollback) {
        uint16_t drop = static_cast<uint16_t>(g_backLen + n - kScrollback);
        memmove(g_back, g_back + drop, g_backLen - drop);
        g_backLen = static_cast<uint16_t>(g_backLen - drop);
    }
    memcpy(g_back + g_backLen, data, n);
    g_backLen = static_cast<uint16_t>(g_backLen + n);
}

struct Fan { const uint8_t* data; size_t n; };

// toWatchers: device output to everyone in the session, printable only
void toWatchers(const uint8_t* data, size_t n) {
    Fan f{ data, n };
    Bbs::instance().eachSession([](void* ctx, Session& s) {
        Fan* f = static_cast<Fan*>(ctx);
        if (!Bbs::instance().owns(s, g_index)) return;
        if (s.tl.freeBytes() < kRoomNeeded) {                // slow terminal: say what it missed
            char note[40];
            snprintf(note, sizeof(note), "[skipped %u bytes]", static_cast<unsigned>(f->n));
            if (s.tl.freeBytes() > 64) {
                s.term.color(s.tl, Color::DarkGrey);
                s.term.text(s.tl, note);
                s.term.nl(s.tl);
            }
            return;
        }
        s.term.color(s.tl, Color::LightGreen);
        for (size_t i = 0; i < f->n; ++i) {
            char c = static_cast<char>(f->data[i]);
            if (c == '\n')                   s.term.nl(s.tl);
            else if (c == '\r')              continue;
            else if (c >= 0x20 && c <= 0x7E) s.term.ch(s.tl, c);
            else if (c == '\t')              s.term.text(s.tl, "  ");
            else                             s.term.ch(s.tl, '.');
        }
    }, &f);
}

void status(Session& s, const char* extra) {
    char buf[80];
    char what[24];
    if (g_mode == MODE_CALLER && g_line.open())
        snprintf(what, sizeof(what), "Line on %u", static_cast<unsigned>(g_line.node));
    else if (g_mode == MODE_CALLER)
        snprintf(what, sizeof(what), "Line %s", plat::serialIsOpen(kPort) ? "free" : "closed");
    else
        snprintf(what, sizeof(what), "Port %s", plat::serialIsOpen(kPort) ? "open" : "closed");
    snprintf(buf, sizeof(buf), "%s %u %u%c%u  rx %u tx %u%s%s",
             what,
             static_cast<unsigned>(g_baud), g_bits, g_parity, g_stop,
             static_cast<unsigned>(g_rxBytes), static_cast<unsigned>(g_txBytes),
             extra && *extra ? "  " : "", extra ? extra : "");
    s.term.color(s.tl, Color::Cyan);
    s.term.text(s.tl, buf);
    s.term.nl(s.tl);
}

bool mayDrive(const Session& s) {
    return plugins::mayUse(s, plugins::levelFor(g_index, 1));
}

void hint(Session& s) {
    s.term.color(s.tl, Color::Grey);
    s.term.text(s.tl, g_operator == &s ? "You have the keyboard. ESC leaves, F1 takes settings."
                                       : "Watching. T takes the keyboard, ESC leaves.");
    s.term.nl(s.tl);
}

void leave(Session& s, const char* why) {
    Bbs& bbs = Bbs::instance();
    if (g_operator == &s) g_operator = nullptr;
    bbs.release(s);
    if (why && *why) {
        s.term.color(s.tl, Color::Grey);
        s.term.text(s.tl, why);
    }
}

void join(Bbs& bbs, Session& s) {
    if (g_mode == MODE_CALLER) {
        s.term.color(s.tl, Color::LightRed);
        s.term.text(s.tl, s.term.cols() < 50 ? "The port is a caller line."
                                              : "The serial port is a caller line, not a device to watch.");
        bbs.prompt(s);
        return;
    }
    if (!plat::serialIsOpen(kPort)) {
        s.term.color(s.tl, Color::LightRed);
        s.term.text(s.tl, "The serial port is not open.");
        bbs.prompt(s);
        return;
    }
    if (!bbs.own(s, g_index)) { bbs.prompt(s); return; }
    bbs.setDoing(s, "SERIAL");
    Term& t = s.term;
    t.reset(s.tl);
    t.nl(s.tl);
    status(s, "");
    if (g_back && g_backLen) {                         // what the device said just now
        t.color(s.tl, Color::DarkGrey);
        t.text(s.tl, "--- recent ---");
        t.nl(s.tl);
        toWatchers(reinterpret_cast<const uint8_t*>(g_back), g_backLen);
        t.nl(s.tl);
    }
    if (!g_operator && mayDrive(s)) g_operator = &s;    // free seat, and allowed to drive
    hint(s);
}

// ---------------------------------------------------------------------------
// onKey: the operator types at the device; a watcher can only leave or
// ask for the seat.
// ---------------------------------------------------------------------------
void onKey(Session& s, int k, uint32_t now) {
    (void)now;
    if (k == KEY_ESC || k == KEY_BREAK) { leave(s, "Left the serial session."); return; }

    if (g_operator != &s) {
        if (k == 't' || k == 'T') {
            if (!mayDrive(s)) {
                s.term.color(s.tl, Color::LightRed);
                s.term.text(s.tl, "You may watch, not drive.");
                s.term.nl(s.tl);
                return;
            }
            if (g_operator) {
                s.term.color(s.tl, Color::LightRed);
                s.term.text(s.tl, "Someone else has the keyboard.");
                s.term.nl(s.tl);
                return;
            }
            g_operator = &s;
            hint(s);
        }
        return;
    }

    uint8_t out[3];
    uint8_t n = 0;
    if (k == KEY_ENTER)          { out[n++] = '\r'; }
    else if (k == KEY_BACKSPACE) { out[n++] = 0x08; }
    else if (k >= 0x20 && k <= 0x7E) { out[n++] = static_cast<uint8_t>(k); }
    else return;
    g_txBytes += plat::serialWrite(kPort, out, n);
}

// ===========================================================================
// The caller line (1.3.0)
// ===========================================================================

// sigActive / setDtr: the control pin, in the signal's sense rather than the
// pin's level (behind a MAX3232 an asserted RS-232 line reads low).
bool sigActive() {
    const bool level = plat::serialCtlRead(g_sig);
    return g_activeHigh ? level : !level;
}

void setDtr(bool asserted) {
    if (g_hang == HANG_DTR && g_sig >= 0) plat::serialCtlOut(g_sig, asserted == g_activeHigh);
}

// say: a line straight to the terminal, for when there is no session to
// say it (a refusal, the idle hang-up). Short: one FIFO's worth at most.
void say(const char* text) {
    plat::serialWrite(kPort, reinterpret_cast<const uint8_t*>(text), strlen(text));
}

// release: let go of the control pin stop() kept for a call still on. A
// DTR pin is left driven low in the signal's sense, so a modem hangs up and
// stays hung up (a reset pin floats on its pull-up, which with an active
// high DTR is "off-hook"); a DCD pin goes back to the pin pool.
void release() {
    if (g_relPin < 0) return;
    if (g_relDtr) plat::serialCtlOut(g_relPin, !g_relHigh);
    else          plat::serialCtlEnd(g_relPin);
    g_relPin = -1;
}

// lineFlags: what the core is told about the line, at a start and a call.
uint8_t lineFlags() {
    return static_cast<uint8_t>((isLocal() ? cline::F_LOCAL : 0) | (g_bits < 8 ? cline::F_7BIT : 0));
}

// keysOff: XOFF or XON to the terminal, so a paste waits in it rather than
// being lost here. False while the UART has no room for it, and then it goes
// ahead of the caller's next output (lineWrite), which would otherwise take
// every byte of room there is for as long as there is a screen to send.
bool keysSay() {
    if (g_rxOff == g_rxWant) return true;
    const uint8_t c = g_rxWant ? 0x13 : 0x11;
    if (plat::serialWrite(kPort, &c, 1) != 1) return false;
    g_rxOff = g_rxWant;
    return true;
}

void keysOff(bool off) {
    g_rxWant = off;
    keysSay();
}

// modemTalk: what an idle line heard is a modem's report rather than
// somebody at a key. Answering a RING sends the terminal probe at a modem
// that is still ringing, and many drop the call for it; answering NO
// CARRIER starts a call with nobody there. CONNECT is the call. Verbose
// codes, as modems send them: a line of their own, in capitals.
bool modemTalk(const char* t) {
    if (strstr(t, "CONNECT")) return false;
    while (*t == '\r' || *t == '\n' || *t == ' ') ++t;
    static const char* const kSays[] = { "RING", "NO CARRIER", "OK\r", "ERROR", "BUSY", "NO DIAL", "NO ANSWER" };
    for (const char* w : kSays) if (!strncmp(t, w, strlen(w))) return true;
    return false;
}

// The far end went, in a modem's words, for a line with no carrier pin. Only
// at line speed from its line feed: a modem says it in one burst, and a room
// full of old hands will type it, on terminals whose Enter sends CR LF too.
//
// Not looked for with line_local = yes, the sysop's word that a terminal is
// wired here, where a pasted one is somebody's text. Auto is not that word:
// it calls every idle hang-up local, and a modem with no pins wired is an
// idle hang-up too, the one line with nothing else to tell it the caller
// has gone. So a paste of that exact line on an auto line still ends a call.
constexpr char     kNoCarrier[] = "\nNO CARRIER\r";
constexpr uint32_t kNcSlackMs   = 150;   // for the tick and the UART's own wait
uint32_t ncBurstMs() { return (sizeof(kNoCarrier) - 1) * 10000u / (g_baud ? g_baud : 300u) + kNcSlackMs; }

// hold: the line rests before it answers again, so the keys of a caller who
// is still typing at a goodbye do not start the next call, and a modem told
// to hang up by DTR has time to.
void hold(uint32_t now, uint32_t ms) {
    g_lst    = L_HOLD;
    g_holdAt = now;
    g_holdMs = ms;
    g_xoff   = false;
    g_dcdN   = 0;
    keysOff(false);
    setDtr(false);
}

// drain: the UART into the input ring. XON and XOFF are the line's, not
// the caller's, and are taken out, except while a file transfer has the
// session's input raw (a block may hold either byte; such a line wants
// flow none or RTS/CTS for transfers, and COMMANDS.md says so). Except on
// PETSCII too, where they are HOME and cursor down.
void drain(Session* s, uint32_t now) {
    uint8_t buf[64];
    const bool raw   = s && s->rawInput;
    const bool strip = g_flow == FLOW_XON && !raw && !(s && s->term.isPet());
    if (!strip) g_xoff = false;                          // a transfer's bytes are its own
    for (int pass = 0; pass < 4; ++pass) {               // at most 256 bytes a tick
        const size_t room = g_in ? kInRing - g_inLen : 0;
        // With XON/XOFF the line is always read to its end, the ring full
        // or not: an XOFF left behind keys in the UART pauses the output
        // seconds after it was pressed, and an XON never comes at all. A
        // terminal that keeps to XON/XOFF has been told to hold its keys
        // long before the ring is full (keysOff, below); one that does not,
        // or keys typed into a paused screen, lose the ones past it.
        // Otherwise only what fits, so nothing a transfer sends is ever
        // thrown away: the rest waits in the UART's own buffer (and RTS
        // holds the far end, with rtscts).
        if (!room && !strip) break;
        const size_t want = strip || room >= sizeof(buf) ? sizeof(buf) : room;
        size_t n = plat::serialRead(kPort, buf, want);
        if (!n) break;
        g_rxBytes += static_cast<uint32_t>(n);
        for (size_t i = 0; i < n; ++i) {
            const uint8_t b = buf[i];
            if (strip && b == 0x13) {
                if (!g_xoff) { g_xoff = true; g_xoffAt = now; }
                continue;
            }
            if (strip && b == 0x11) {
                // Letting the screen go on is a key press as far as the
                // idle limits care: what was paused is still to be read.
                if (g_xoff && s && plat::since(now, g_xoffAt) >= kPauseMs) {
                    s->lastInput  = now;
                    s->idleWarned = false;
                }
                g_xoff = false;
                continue;
            }
            if (!raw && g_hang != HANG_DCD && g_localSet != 1) {
                g_ncAt = static_cast<uint8_t>(b == static_cast<uint8_t>(kNoCarrier[g_ncAt]) ? g_ncAt + 1
                                              : b == '\n' ? 1 : 0);
                if (g_ncAt == 1) g_ncFrom = now;
                if (!kNoCarrier[g_ncAt]) {
                    g_ncAt = 0;
                    if (!g_line.drop && plat::since(now, g_ncFrom) <= ncBurstMs()) g_line.drop = "carrier lost";
                }
            }
            if (!g_in || g_inLen >= kInRing) { ++g_inLost; continue; }
            g_in[(g_inHead + g_inLen) % kInRing] = b;
            ++g_inLen;
        }
    }
    // Never while the terminal has the board paused: one that stops sending
    // altogether at an XOFF could then never send the XON that ends it.
    if (!strip || g_xoff || g_inLen <= kInLow) keysOff(false);
    else if (g_inLen >= kInHigh)               keysOff(true);
}

// The Line's three callbacks (line.h). Never back into the session from
// here, and never a wait: both serialRead and serialWrite return at once.
size_t lineRead(cline::Line&, uint8_t* buf, size_t cap) {
    if (!g_running || !g_in) return 0;
    size_t n = 0;
    while (n < cap && g_inLen) {
        buf[n++] = g_in[g_inHead];
        g_inHead = static_cast<uint16_t>((g_inHead + 1) % kInRing);
        --g_inLen;
    }
    return n;
}

size_t lineWrite(cline::Line&, const uint8_t* d, size_t n) {
    if (!g_running || g_xoff || !keysSay()) return 0;
    // Seven data bits: a byte over 0x7F leaves as another character, and
    // the probe's PETSCII clear (0x93) leaves as XOFF, which stops the
    // terminal answering it. NUL, which every terminal ignores.
    uint8_t low[128];
    if (g_bits < 8) {
        if (n > sizeof(low)) n = sizeof(low);
        for (size_t i = 0; i < n; ++i) low[i] = d[i] < 0x80 ? d[i] : 0;
        d = low;
    }
    size_t w = plat::serialWrite(kPort, d, n);
    g_txBytes += static_cast<uint32_t>(w);
    return w;
}

void lineEnded(cline::Line&, const char* why) {
    plat::log("serial: caller line hung up (%s), %u keys dropped while paused",
              why ? why : "", static_cast<unsigned>(g_inLost));
    g_inHead = g_inLen = 0;
    g_inLost = 0;
    if (g_running && g_mode == MODE_CALLER) {
        // The board ended it with the carrier still up: the caller is still
        // there, or a terminal is simply left on, and answering the same
        // carrier again would ring the line round for ever with nobody at it.
        g_spent = g_hang == HANG_DCD && sigActive();
        hold(plat::millis(), 1500);
        return;
    }
    release();                                           // switched off with the call on
    if (!g_running) {
        free(g_in);
        g_in = nullptr;
    }
}

const cline::Ops kLineOps = { lineRead, lineWrite, lineEnded };

// answer: the line rang. A node if there is one; otherwise the far end is
// told in plain words, since it has no session to be shown a screen in.
void answer(uint32_t now) {
    const char* why = nullptr;
    g_line.flags = lineFlags();
    g_spent  = false;
    g_ncAt   = 0;
    g_dcdN   = 0;
    g_inHead = g_inLen = 0;
    if (Bbs::instance().lineOpen(g_line, static_cast<uint16_t>(1u << g_node), now, &why)) {
        g_lst    = L_ON;
        g_xoff   = false;
        plat::log("serial: caller line answered on node %u", static_cast<unsigned>(g_node));
        return;
    }
    if (why && !strcmp(why, "shut down"))
        say("\r\nThis board has been shut down by the sysop.\r\n");
    else
        say("\r\nThe line is busy. Try again in a minute.\r\n");
    g_spent = g_hang == HANG_DCD;                        // told once a carrier, not every 5 s
    hold(now, 5000);
}

void lineTick(uint32_t now) {
    if (!g_running) return;
    // The line's staff count (line.h) is retired here, on a clock that
    // always runs: left for 49.7 days, plat::since would wrap and lock it.
    if (g_line.staffFails && plat::since(now, g_line.staffAt) >= BBS_BAN_WINDOW_MS)
        g_line.staffFails = 0;
    const bool poll = g_hang == HANG_DCD && plat::since(now, g_lastPoll) >= 50;
    if (poll) g_lastPoll = now;

    if (g_lst == L_ON) {
        if (!g_line.open()) { hold(now, 1500); return; }    // ended without word: rest anyway
        Session* s = Bbs::instance().lineSession(g_line);
        drain(s, now);
        if (poll) {
            g_dcdN = sigActive() ? 0 : static_cast<uint8_t>(g_dcdN + 1);
            if (g_dcdN >= kDcdDown) {
                g_dcdN = 0;
                if (!g_line.drop) g_line.drop = "carrier lost";
            }
        }
        // The idle limit on the session's own clock, which the core pauses
        // where it pauses a telnet caller's (inside a plugin, TIME n -1),
        // so the line never cuts off somebody a socket would have kept.
        //
        // Pausing the screen (XOFF) is a key press to both: the limits run
        // from the pause, not from the last key before it. And a pause has
        // the line's limit too, inside a plugin included, or a terminal
        // left paused in the chat room would keep the node for ever.
        const uint32_t limit  = static_cast<uint32_t>(g_idleMin) * 60000u;
        const uint32_t paused = g_xoff ? plat::since(now, g_xoffAt) : 0;
        if (s && paused >= kPauseMs && plat::since(now, s->lastInput) > paused) {
            s->lastInput  = g_xoffAt;
            s->idleWarned = false;
        }
        if (s && !g_line.drop && !Bbs::instance().unlimited(*s) && s->st != SState::Closing &&
            (paused >= limit || (s->owner == 0xFF && plat::since(now, s->lastInput) >= limit)))
            Bbs::instance().lineHangup(g_line, "No key for a while: hanging up.", now);
        return;
    }

    uint8_t buf[64];
    size_t n = plat::serialRead(kPort, buf, sizeof(buf));   // a wake-up key is not a keystroke
    if (n) g_rxBytes += static_cast<uint32_t>(n);
    // A break, or a cable going in, reads as NUL or 0xFF: not a key.
    size_t keys = 0;
    for (size_t i = 0; i < n; ++i) if (buf[i] && buf[i] != 0xFF) buf[keys++] = buf[i];
    if (g_lst == L_HOLD) {
        if (plat::since(now, g_holdAt) < g_holdMs) return;
        g_lst = L_IDLE;
        setDtr(true);
        return;
    }
    if (g_hang == HANG_DCD) {
        if (g_spent && keys && sigActive()) { answer(now); return; }   // still there, and wants another
        if (!poll) return;
        if (!sigActive()) { g_dcdN = 0; g_spent = false; return; }
        if (!g_spent && ++g_dcdN >= kDcdUp) answer(now);
        return;
    }
    // The first key answers, a moment after it: long enough for the rest of
    // a modem's report to arrive, since both start with the same byte. The
    // ring is free to hold it, with no call on.
    if (keys) {
        for (size_t i = 0; i < keys && g_in && g_inLen < kWakeMax; ++i) g_in[g_inLen++] = buf[i];
        g_holdAt = now;
        return;
    }
    if (!g_inLen || plat::since(now, g_holdAt) < 60u + 30000u / (g_baud ? g_baud : 300u)) return;
    char said[kWakeMax + 1];
    memcpy(said, g_in, g_inLen);
    said[g_inLen] = '\0';
    g_inHead = g_inLen = 0;
    if (!modemTalk(said)) answer(now);
}

// ---------------------------------------------------------------------------
// tick: drain the port to everyone watching, or run the caller line
// ---------------------------------------------------------------------------
void tick(uint32_t now) {
    if (g_mode == MODE_CALLER) { lineTick(now); return; }
    if (!plat::serialIsOpen(kPort)) return;
    uint8_t buf[kReadChunk];
    size_t n = plat::serialRead(kPort, buf, sizeof(buf));
    if (!n) return;
    g_rxBytes += static_cast<uint32_t>(n);
    keep(buf, n);
    toWatchers(buf, n);
}

void onLogoff(Session& s) {
    if (g_operator == &s) g_operator = nullptr;
}

// startLine: the caller line's half of start. A call already on the line,
// kept through a restart (a CONFIG save of this page from the line itself),
// carries on: stop() asked for it to be dropped and this takes that back.
bool startLine(Bbs& bbs) {
    const bool flow = g_flow == FLOW_RTS;
    if (flow && (badPin(g_rts, true) || badPin(g_cts, false))) {
        plat::log("serial: RTS/CTS needs both pins (rts %d cts %d)", g_rts, g_cts);
        return false;
    }
    if (g_line.open() && g_relPin >= 0 && g_relPin != (g_hang != HANG_IDLE ? g_sig : -1))
        release();                                 // the old pin's job ended with the change
    if (g_hang != HANG_IDLE && badPin(g_sig, g_hang == HANG_DTR)) {
        plat::log("serial: hang-up %s needs a pin (line_pin %d)", kHangs[g_hang], g_sig);
        return false;
    }
    // One job a pin: a DCD pin on RX would take RX off the UART.
    const int used[] = { g_rx, g_tx, flow ? g_rts : -1, flow ? g_cts : -1,
                         g_hang != HANG_IDLE ? g_sig : -1 };
    for (size_t i = 0; i < 5; ++i)
        for (size_t j = i + 1; j < 5; ++j)
            if (used[i] >= 0 && used[i] == used[j]) {
                plat::log("serial: pin %d is set for two of the line's jobs", used[i]);
                return false;
            }
    if (!plat::serialOpen(kPort, g_rx, g_tx, g_baud, g_bits, g_parity, g_stop,
                          flow ? g_rts : -1, flow ? g_cts : -1)) {
        plat::log("serial: could not open the port on rx %d tx %d", g_rx, g_tx);
        return false;
    }
    if (!g_in) g_in = static_cast<uint8_t*>(malloc(kInRing));   // kept through a restart
    if (!g_in) {
        plat::log("serial: no room for the line's %u byte input", static_cast<unsigned>(kInRing));
        plat::serialClose(kPort);
        return false;
    }
    // A node the radio keeps is not this line's to take: the next one down.
    // It happens when the radio was already up as this line was switched on;
    // at boot this line starts first and the radio steps round it.
    const uint16_t radio = bbs.lineKept(cline::Kind::Serial);
    const uint8_t asked = g_node;
    while (g_node > 1 && (radio & (1u << g_node))) --g_node;
    if (g_node != asked)
        plat::log("serial: node %u is the radio's, so the line is on node %u",
                  static_cast<unsigned>(asked), static_cast<unsigned>(g_node));
    const bool on = g_line.open() && (g_line.node == g_node || g_line.node == 0);
    if (!on) { g_inHead = g_inLen = 0; g_spent = false; }
    g_ncAt = g_dcdN = 0;
    if (g_hang == HANG_DCD) plat::serialCtlIn(g_sig);
    g_line.ops   = &kLineOps;
    g_line.kind  = cline::Kind::Serial;
    g_line.flags = lineFlags();
    snprintf(g_line.name, sizeof(g_line.name), "%s", "Serial");
    bbs.lineReserve(g_node, true, cline::Kind::Serial);
    g_running = true;
    g_xoff    = false;
    g_lastPoll = 0;
    const uint32_t now = plat::millis();
    if (on) {
        g_line.drop = nullptr;                     // the call carries on
        g_relPin = -1;
        g_lst    = L_ON;
        setDtr(true);                              // stop() left it up; set the pin up again
    } else {
        release();
        hold(now, 200);                            // DTR down a moment, then up
    }
    plat::log("serial: caller line on node %u, rx %d tx %d at %u %u%c%u, hang-up %s",
              static_cast<unsigned>(g_node), g_rx, g_tx, static_cast<unsigned>(g_baud),
              g_bits, g_parity, g_stop, kHangs[g_hang]);
    return true;
}

bool start(Bbs& bbs) {
    g_index = plugins::indexOf(kName);
    g_operator = nullptr;
    g_rxBytes = g_txBytes = 0;
    g_backLen = 0;
    // The port's own too, or a SERIAL SET, which lasts until the next start,
    // outlived it on a board whose file never named the speed.
    g_rx = BBS_SERIAL_RX;  g_tx = BBS_SERIAL_TX;
    g_baud = 115200;  g_bits = 8;  g_parity = 'N';  g_stop = 1;
    g_mode = MODE_BRIDGE;  g_flow = FLOW_NONE;  g_hang = HANG_IDLE;
    g_rts = g_cts = g_sig = -1;
    g_activeHigh = false;
    g_idleMin = 10;
    g_node    = BBS_MAX_NODES;
    g_localSet = -1;
    plugins::forEachKey(g_index, readKey, nullptr);
    if (badPin(g_rx, false) || badPin(g_tx, true)) {
        plat::log("serial: pins rx %d tx %d are not usable", g_rx, g_tx);
        return false;
    }
    if (g_mode == MODE_CALLER) return startLine(bbs);
    release();                                     // a caller line's pin, if it had one
    // One allocation, at start, before the port is touched, so a board that
    // cannot spare it refuses the plugin without having opened anything.
    // A refused start is never followed by stop(), so nothing leaks here.
    if (!g_back) g_back = static_cast<char*>(malloc(kScrollback));
    if (!g_back) {
        plat::log("serial: no room for the %u byte scrollback", static_cast<unsigned>(kScrollback));
        return false;
    }
    if (!plat::serialOpen(kPort, g_rx, g_tx, g_baud, g_bits, g_parity, g_stop)) {
        plat::log("serial: could not open the port on rx %d tx %d", g_rx, g_tx);
        free(g_back);
        g_back = nullptr;
        return false;
    }
    plat::log("serial: rx %d tx %d at %u %u%c%u", g_rx, g_tx, static_cast<unsigned>(g_baud),
              g_bits, g_parity, g_stop);
    return true;
}

void stop() {
    g_operator = nullptr;
    if (g_mode == MODE_CALLER) {
        // The terminal's keys let go. With the UART's buffer full it is only
        // owed: a call kept through a restart sends it before its next output
        // (lineWrite), so what the terminal was told has to be remembered.
        if (g_running) keysOff(false);
        if (!g_line.open()) g_rxOff = g_rxWant = false;
        // A call on the line ends at the core's next pass, unless start()
        // takes that back first (a restart with the line still on).
        if (g_line.open() && !g_line.drop) g_line.drop = "the serial line was switched off";
        // With a call on, DTR and the ring stay: a restart takes the drop
        // back, and a modem that saw DTR fall would hang up on a caller who
        // is staying. Otherwise the call's end (lineEnded) or the next
        // start() lets them go.
        if (g_running) {
            g_relPin  = g_hang != HANG_IDLE ? g_sig : -1;
            g_relDtr  = g_hang == HANG_DTR;
            g_relHigh = g_activeHigh;
            if (!g_line.open()) release();
        }
        if (!g_line.open()) {
            free(g_in);
            g_in = nullptr;
            g_inHead = g_inLen = 0;
        }
        Bbs::instance().lineReserve(g_node, false, cline::Kind::Serial);
        g_running = false;
    }
    plat::serialClose(kPort);
    free(g_back);
    g_back    = nullptr;
    g_backLen = 0;
}

// setLine: "SERIAL SET 9600 8N1"
void setLine(Bbs& b, Session& s, const char* arg) {
    char rate[12] = {};
    char fmt[8]   = {};
    unsigned baud = 0;
    if (sscanf(arg, "%11s %7s", rate, fmt) < 1 || !(baud = static_cast<unsigned>(strtoul(rate, nullptr, 10)))) {
        s.term.color(s.tl, Color::LightRed);
        s.term.text(s.tl, "SERIAL SET 9600 [8N1]");
        b.prompt(s);
        return;
    }
    if (baud < 300 || baud > 921600) {
        s.term.color(s.tl, Color::LightRed);
        s.term.text(s.tl, "Speed must be 300 to 921600.");
        b.prompt(s);
        return;
    }
    g_baud = baud;
    if (fmt[0]) parseFormat(fmt);
    plat::serialSetLine(kPort, g_baud, g_bits, g_parity, g_stop);
    plat::log("serial: line set to %u %u%c%u by %s", static_cast<unsigned>(g_baud), g_bits,
              g_parity, g_stop, s.user);
    status(s, "changed");
    if (Bbs::instance().owns(s, g_index)) return;            // still in the session
    b.prompt(s);
}

// ---------------------------------------------------------------------------
// CONFIG (1.1.0). The bridge declared nothing, so its page showed the file's
// raw keys and had no pin rows at all on a board whose file never named them
// (Rob: "config serial needs pin assignments"). PS_PIN, so CONFIG refuses the
// flash pins, a pin the chip does not have and a pin something else holds:
// the console's 1 and 3 among them, which badPin refuses here too. RX may be
// 34 to 39, which can only listen; TX may not. Baud is a cycle because a
// PS_NUM tops out at 65535 and the common speed is 115200. SERIAL SET still
// changes the line only until the plugin next starts.
// ---------------------------------------------------------------------------
constexpr char kBauds[]   = "300|1200|2400|4800|9600|19200|38400|57600|115200";
constexpr char kFormats[] = "8N1|7E1|8E1|7O1|8N2";

constexpr char kModeList[]   = "bridge|caller";
constexpr char kFlowList[]   = "none|xonxoff|rtscts";
constexpr char kHangList[]   = "idle|dcd|dtr";
constexpr char kActiveList[] = "low|high";
constexpr char kLocalList[]  = "auto|yes|no";

const PluginSetting kSettings[] = {
    { "rx",     "RX pin", PS_PIN,   0, BBS_GPIO_MAX, 2, "The device's TX goes here.", nullptr, "RX GPIO",
      "The device's TX goes here. An input-only pin is fine: RX only listens." },
    { "tx",     "TX pin", PS_PIN,   0, BBS_GPIO_OUT_MAX, 2, "The device's RX goes here.", nullptr, "TX GPIO",
      "The device's RX goes here. Not an input-only pin (34 to 39 on the ESP32)." },
    { "baud",   "Baud",   PS_CYCLE, 0, 0,  6, nullptr, kBauds,   "Baud rate" },
    { "format", "Format", PS_CYCLE, 0, 0,  3, "Data bits, parity, stop bits.", kFormats,
      "Bits, parity, stop" },
    // After the port's rows (1.3.0), so every row a sysop or a test knows
    // by its place keeps it.
    { "mode",   "Mode",   PS_CYCLE, 0, 0,  6, "Bridge: a device. Caller: a terminal.", kModeList, "Mode",
      "Bridge: staff watch and drive a device. Caller: a terminal or modem calls in." },
    // The caller line's own rows, on a page of their own (PS_PAGE: every
    // "line_" key), so the main page stays the port's.
    { "line",   "Caller", PS_PAGE,  0, 0,  0, "Flow, hang-up, idle limit and node.", nullptr,
      "Caller line", "Flow control, how the line hangs up, its idle limit and its node." },
    { "line_flow", "Flow", PS_CYCLE, 0, 0, 7, "RTS/CTS needs both pins below.", kFlowList,
      "Flow control", "None, XON/XOFF (Ctrl-S, Ctrl-Q), or RTS/CTS on the two pins below." },
    { "line_rts", "RTS pin", PS_PIN, -1, BBS_GPIO_OUT_MAX, 2, "The board's RTS out; -1 none.", nullptr,
      "RTS GPIO", "The board's RTS, out to the terminal's CTS. -1 for none." },
    { "line_cts", "CTS pin", PS_PIN, -1, BBS_GPIO_MAX, 2, "The board's CTS in; -1 none.", nullptr,
      "CTS GPIO", "The board's CTS, in from the terminal's RTS. -1 for none." },
    { "line_hangup", "Hang-up", PS_CYCLE, 0, 0, 4, "Idle: a key calls. DCD: carrier pin.", kHangList,
      "Hang-up by", "Idle: a key calls, idle ends it. DCD: carrier on the pin. DTR: the board's." },
    { "line_pin", "Line pin", PS_PIN, -1, BBS_GPIO_MAX, 2, "DCD in, or the board's DTR out.", nullptr,
      "DCD or DTR GPIO", "DCD in (34 to 39 need an outside pull-up), or the board's DTR out." },
    { "line_local", "Local", PS_CYCLE, 0, 0, 4, "Auto: only if hang-up is idle.", kLocalList,
      "Counts as local", "Yes: physical access. No: a modem. Auto: yes only when the hang-up is idle." },
    { "line_active", "Active", PS_CYCLE, 0, 0, 4, "Low through a MAX3232.", kActiveList,
      "Signal active", "Low behind a MAX3232-class shifter, which inverts RS-232's levels." },
    { "line_idle", "Idle min", PS_NUM, 1, 60, 2, "No key this long: hang up.", nullptr,
      "Idle minutes", "Minutes with no key from the terminal before the line hangs up." },
    { "line_node", "Node", PS_NUM, 1, BBS_MAX_NODES, 2, "Kept off telnet while on.", nullptr,
      "Caller node", "The node the line takes. Telnet and SSH never get it while the line is on." },
};

// setting: the running values, so a fresh board's page shows 16, 17, 115200
// and 8N1 rather than four blanks.
void setting(const char* key, char* out, size_t n) {
    if      (!strcmp(key, "mode"))        snprintf(out, n, "%s", kModes[g_mode]);
    else if (!strcmp(key, "line")) {
        // The caller line page's button. Said plainly when the line cannot
        // run here as set, rather than leaving the sysop to find out.
        if (g_rx < 0 || g_tx < 0) snprintf(out, n, "%s", "needs RX and TX pins");
        else snprintf(out, n, "node %u, hang-up %s", static_cast<unsigned>(g_node), kHangs[g_hang]);
    }
    else if (!strcmp(key, "line_flow"))   snprintf(out, n, "%s", kFlows[g_flow]);
    else if (!strcmp(key, "line_rts"))    snprintf(out, n, "%d", g_rts);
    else if (!strcmp(key, "line_cts"))    snprintf(out, n, "%d", g_cts);
    else if (!strcmp(key, "line_hangup")) snprintf(out, n, "%s", kHangs[g_hang]);
    else if (!strcmp(key, "line_pin"))    snprintf(out, n, "%d", g_sig);
    else if (!strcmp(key, "line_active")) snprintf(out, n, "%s", kActive[g_activeHigh ? 1 : 0]);
    else if (!strcmp(key, "line_local"))  snprintf(out, n, "%s", g_localSet < 0 ? "auto" : g_localSet ? "yes" : "no");
    else if (!strcmp(key, "line_idle"))   snprintf(out, n, "%u", static_cast<unsigned>(g_idleMin));
    else if (!strcmp(key, "line_node"))   snprintf(out, n, "%u", static_cast<unsigned>(g_node));
    else if (!strcmp(key, "rx"))     snprintf(out, n, "%d", g_rx);
    else if (!strcmp(key, "tx"))     snprintf(out, n, "%d", g_tx);
    else if (!strcmp(key, "baud"))   snprintf(out, n, "%u", static_cast<unsigned>(g_baud));
    else if (!strcmp(key, "format")) snprintf(out, n, "%u%c%u", g_bits, g_parity, g_stop);
    else out[0] = '\0';
}

const Command kCommands[] = {
    { "SERIAL", "", 0, CF_READ, "SERIAL", "watch the serial device",
      [](Bbs& b, Session& s, const char* a, uint32_t) {
          if (!*a)                    { join(b, s); return; }
          if (ieq(a, "STATUS"))       { status(s, plat::serialIsOpen(kPort) ? "" : "closed"); b.prompt(s); return; }
          if (!strncmp(a, "SET", 3) || !strncmp(a, "set", 3)) {
              if (!mayDrive(s)) {
                  s.term.color(s.tl, Color::LightRed);
                  s.term.text(s.tl, "You may watch, not drive.");
                  b.prompt(s);
                  return;
              }
              setLine(b, s, a + 3);
              return;
          }
          s.term.color(s.tl, Color::LightRed);
          s.term.text(s.tl, "SERIAL | SERIAL STATUS | SERIAL SET 9600 8N1");
          b.prompt(s);
      } },
};

} // namespace

extern const Plugin kSerialPlugin = {
    // PF_FAST (1.3.0): a caller line drains its UART every 20 ms, which keeps
    // up with 115200 baud; at 250 ms a pasted screen would wait seconds.
    { kName, "Serial bridge", "1.1", 0, 0, PF_CORE | PF_FAST, PlugLevel::All, PlugLevel::Staff, PlugLevel::Sysop },
    start,
    stop,
    tick,
    nullptr,                 // onConnect
    nullptr,                 // onLogin
    onLogoff,
    onKey,
    nullptr,                 // status
    kCommands,
    sizeof(kCommands) / sizeof(kCommands[0]),
    kSettings,               // settings: pins, speed and format (1.1.0)
    sizeof(kSettings) / sizeof(kSettings[0]),
    setting,
    nullptr,                 // rows: no paged list of its own
    nullptr,                 // onPresence
    nullptr,                 // onBytes
    nullptr,                 // onRename
    nullptr,                 // listDone
};
