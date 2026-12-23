/*
 * ===========================================================================
 *  µnleashed BBS
 *  Electronic freedom on a microcontroller.
 * ===========================================================================
 *
 * File:         src/plugins/ham.cpp
 * Module:       Plugins / packet radio
 *
 * Purpose:      Packet radio callers through an RS-232 TNC in KISS mode
 *               (1.3.0). The board runs AX.25 itself (src/core/ax25.*): the
 *               TNC is only the modem, and no computer sits between the radio
 *               and the BBS. Each connected callsign is a stream caller line
 *               (src/core/line.h) on one of the caller nodes this plugin
 *               keeps for radio, and the core logs it in by callsign and five
 *               letters of a radio passphrase (src/core/bbs_rf.cpp).
 *
 *               Off by default, and off with no lines kept (Lines 0) even
 *               when enabled. The TNC is on UART1; the serial plugin keeps
 *               UART2. On the host, BBS_HOST_TNC=127.0.0.1:<port> talks KISS
 *               over TCP instead (Direwolf's port 8001 convention), which is
 *               what tools/fake_tnc.py listens on.
 *
 *               Everything the plugin needs while running is one heap block
 *               taken at start, so the board pays a few bytes of static RAM
 *               for it whether it is on or not.
 *
 * Interfaces:   kHamPlugin; HAM (staff): the radio's state.
 *
 * Copyright 2026 - Robert Mech
 * License:      GNU General Public License v3 or later
 * SPDX-License-Identifier: GPL-3.0-or-later
 * ===========================================================================
 */

#include "../config.h"
#if BBS_HAS_HAM                 // left out on a board with no pins for a TNC
#include "../core/plugin.h"
#include "../core/bbs.h"
#include "../core/ax25.h"
#include "../core/kiss.h"
#include "../core/line.h"
#include "../core/sysconfig.h"
#include "../platform/platform.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

#ifdef BBS_HOST
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace {

constexpr const char* kName = "hamradio";
constexpr uint8_t  kPort     = 1;        // UART1: the serial plugin keeps UART2
constexpr uint8_t  kMaxLines = 4;        // ham lines 0 to 4, from the ten
constexpr uint16_t kRxHold   = 256;      // a line's input waiting for its session
constexpr uint8_t  kRows     = 16;       // short pages: the channel is shared
constexpr uint32_t kGatherMs = 150;      // a short frame waits this long for more
constexpr uint16_t kAirUs    = 6700;     // a byte at 1200 baud, the usual VHF rate: at 9600
                                         // it only makes a lost frame's retry a little later

// ---------------------------------------------------------------------------
// Settings, read at start into the heap block. CONFIG shows the running
// values, and the shipped defaults (kDefaults, in flash) while the radio is
// off, so the plugin costs a few bytes of static RAM, not forty.
// ---------------------------------------------------------------------------
struct Cfg {
    char         call[10]  = "";
    kiss::Model  model     = kiss::Model::Kiss;
    int8_t       rx = -1, tx = -1;
    uint32_t     baud      = 9600;
    uint8_t      lines     = 0;
    uint8_t      cols      = 80;
    uint16_t     paclen    = 128;
    uint8_t      window    = 4;
    kiss::Params par;
    uint16_t     beaconMin = 0;
    bool         third     = true;
};
const Cfg kDefaults;
uint8_t     g_index     = 0xFF;

struct Slot {
    cline::Line line;
    uint8_t     rx[kRxHold];
    uint16_t    rxLen   = 0;
    bool        rxCr    = false;     // the last byte in was CR: a following LF is the same line end
    bool        txCr    = false;     // the last byte out was CR: so is a following LF
};

struct State {
    Cfg           cfg;
    ax25::Engine  eng;
    ax25::Conn    conns[kMaxLines];
    kiss::Decoder dec;
    Slot          slot[kMaxLines];
    uint8_t*      tx = nullptr;      // KISS bytes waiting for the UART (txCap)
    uint16_t      txCap = 0;
    uint16_t      txHead = 0, txLen = 0;
    uint32_t      txDropped = 0;
    uint8_t       enc[kiss::encodedMax(ax25::frameMax(256))];
    char          init[121] = "";
    char          beacon[81] = "";
    char          stepBuf[160] = "";
    kiss::Step    custom[8];
    const kiss::Step* steps = nullptr;
    uint8_t       nSteps = 0, step = 0;
    uint32_t      stepAt = 0;
    bool          stepSent = false;
    bool          ready = false;     // in KISS, parameters sent
    kiss::Ear     ear;               // what the TNC says on the way into KISS
    bool          prompted = false;  // it showed cmd: since the step was sent
    bool          atCmd = false;     // it showed cmd: since the plugin started: its questions are over
    uint8_t       asked = 0;         // times it asked for its baud rate or callsign
    uint8_t       fails = 0;         // times it was still at cmd: after the RESET
    uint16_t      hold = 0;          // ms from stepAt before the way in is tried again
    uint32_t      heardAt = 0;       // when it last said anything
    bool          mute = false;      // the preset never saw a prompt, and nothing has come since
    uint32_t      beaconAt = 0;
    bool          beaconSent = false;
    uint16_t      nodes = 0;         // the reserved nodes, as lineOpen's mask
    uint32_t      inFrames = 0, outFrames = 0;
    uint8_t*      rings = nullptr;
    char          statusBuf[48] = "";   // PLUGINS' line, here rather than a static
};
State* g = nullptr;
const Cfg& cfg() { return g ? g->cfg : kDefaults; }

// ---------------------------------------------------------------------------
// The TNC's byte stream: UART1 on the board, a TCP socket on the host when
// BBS_HOST_TNC names one (tools/fake_tnc.py), else the host's UART1.
// ---------------------------------------------------------------------------
#ifdef BBS_HOST
int g_sock = -1;
const char* hostTnc() {
    const char* e = getenv("BBS_HOST_TNC");
    return e && *e ? e : nullptr;
}
#endif

bool tncOpen() {
#ifdef BBS_HOST
    if (const char* e = hostTnc()) {
        char host[48];
        snprintf(host, sizeof(host), "%s", e);
        char* colon = strrchr(host, ':');
        if (!colon) return false;
        *colon = '\0';
        sockaddr_in a = {};
        a.sin_family = AF_INET;
        a.sin_port = htons(static_cast<uint16_t>(atoi(colon + 1)));
        if (inet_pton(AF_INET, host, &a.sin_addr) != 1) return false;
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) return false;
        if (connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0) { close(fd); return false; }
        fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
        g_sock = fd;
        return true;
    }
#endif
    return plat::serialOpen(kPort, cfg().rx, cfg().tx, cfg().baud, 8, 'N', 1);
}

void tncClose() {
#ifdef BBS_HOST
    if (g_sock >= 0) { close(g_sock); g_sock = -1; return; }
#endif
    plat::serialClose(kPort);
}

size_t tncRead(uint8_t* b, size_t cap) {
#ifdef BBS_HOST
    if (g_sock >= 0) {
        ssize_t r = recv(g_sock, b, cap, MSG_DONTWAIT);
        return r > 0 ? static_cast<size_t>(r) : 0;
    }
    if (hostTnc()) return 0;                       // the TCP TNC went away
#endif
    return plat::serialRead(kPort, b, cap);
}

size_t tncWrite(const uint8_t* b, size_t n) {
#ifdef BBS_HOST
    if (g_sock >= 0) {
        ssize_t w = send(g_sock, b, n, MSG_DONTWAIT | MSG_NOSIGNAL);
        return w > 0 ? static_cast<size_t>(w) : 0;
    }
    if (hostTnc()) return n;                       // gone: drop, as a dead UART would
#endif
    return plat::serialWrite(kPort, b, n);
}

// txQueue: bytes for the TNC, whole or not at all. A full ring drops the
// frame, which AX.25 recovers like a frame lost on the air; a partial KISS
// frame would be a corrupt one.
bool txQueue(const uint8_t* b, size_t n) {
    if (!g || n > static_cast<size_t>(g->txCap - g->txLen)) {
        if (g) ++g->txDropped;
        return false;
    }
    for (size_t i = 0; i < n; ++i) g->tx[(g->txHead + g->txLen + i) % g->txCap] = b[i];
    g->txLen = static_cast<uint16_t>(g->txLen + n);
    return true;
}

void txPump() {
    while (g->txLen) {
        const uint16_t run = static_cast<uint16_t>(g->txHead + g->txLen <= g->txCap ? g->txLen
                                                                                     : g->txCap - g->txHead);
        const size_t w = tncWrite(g->tx + g->txHead, run);
        if (!w) return;
        g->txHead = static_cast<uint16_t>((g->txHead + w) % g->txCap);
        g->txLen  = static_cast<uint16_t>(g->txLen - w);
        if (w < run) return;
    }
}

// ---------------------------------------------------------------------------
// The engine's hooks.
// ---------------------------------------------------------------------------
void hSend(void*, const uint8_t* f, size_t n) {
    const size_t m = kiss::encode(0, kiss::CMD_DATA, f, n, g->enc, sizeof(g->enc));
    if (m && txQueue(g->enc, m)) ++g->outFrames;
}

size_t hRoom(void*, uint8_t i) {
    return kRxHold - g->slot[i].rxLen;
}

// hData: the caller's bytes, line ends made CR (a terminal that sends CR LF
// or a bare LF ends one line, not two), other control bytes dropped.
void hData(void*, uint8_t i, const uint8_t* b, size_t n) {
    Slot& sl = g->slot[i];
    for (size_t k = 0; k < n && sl.rxLen < kRxHold; ++k) {
        const uint8_t c = b[k];
        if (c == '\n') {
            if (!sl.rxCr) sl.rx[sl.rxLen++] = '\r';
            sl.rxCr = false;
            continue;
        }
        sl.rxCr = c == '\r';
        // Ctrl-C (a list's stop, a door's way home) and ESC pass; DEL is a
        // backspace, as most terminals mean it.
        if (c == 0x7F) { sl.rx[sl.rxLen++] = 0x08; continue; }
        if (c == '\r' || c == 0x08 || c == 0x03 || c == 0x1B || (c >= 0x20 && c < 0x7F)) sl.rx[sl.rxLen++] = c;
    }
}

size_t opWrite(cline::Line& l, const uint8_t* d, size_t n);
void opEnded(cline::Line& l, const char* why);
const cline::Ops kOps = { nullptr, opWrite, opEnded };

uint8_t slotOf(const cline::Line& l) {
    return static_cast<uint8_t>(static_cast<const Slot*>(l.ctx) - g->slot);
}

void say(uint8_t i, const char* text) {
    g->eng.write(i, reinterpret_cast<const uint8_t*>(text), strlen(text));
}

void hEvent(void*, uint8_t i, ax25::Event e, ax25::Reason r) {
    Slot& sl = g->slot[i];
    const uint32_t now = plat::millis();
    char call[10];
    ax25::formatCall(g->eng.remote(i), call, sizeof(call));
    if (e == ax25::Event::Connected) {
        plat::log("ham: %s connected on link %u", call, i);
        sl.rxLen = 0;
        sl.rxCr = sl.txCr = false;
        sl.line = cline::Line();
        sl.line.ops   = &kOps;
        sl.line.ctx   = &sl;
        sl.line.kind  = cline::Kind::Rf;
        sl.line.flags = cline::F_ASCII | cline::F_NOSTAFF;
        sl.line.cols  = cfg().cols;
        sl.line.rows  = kRows;
        snprintf(sl.line.name, sizeof(sl.line.name), "%s", call);
        const char* why = nullptr;
        if (!Bbs::instance().lineOpen(sl.line, g->nodes, now, &why)) {
            say(i, why && !strcmp(why, "shut down") ? "The board is shut down. 73.\r"
                 : why && !strcmp(why, "busy")      ? "All radio lines are busy. Try later. 73.\r"
                                                    : "The board is busy. Try later. 73.\r");
            g->eng.disconnect(i, now);
        }
        return;
    }
    if (e == ax25::Event::Disconnected) {
        plat::log("ham: %s gone (%s)", call, ax25::reasonText(r));
        if (sl.line.open()) Bbs::instance().lineClose(sl.line, ax25::reasonText(r), now);
        sl.rxLen = 0;
        return;
    }
    plat::log("ham: %s reset the link", call);       // Event::Reset: the call stays on
}

// ---------------------------------------------------------------------------
// The line's ops, called by the core.
// ---------------------------------------------------------------------------
// opWrite: the session's output onto the link. CR LF and a bare LF become
// CR, the packet line end; anything else below a space but CR is dropped,
// since nothing that moves a cursor belongs on the air. Fewer bytes taken
// than offered is the window full: the core offers the rest next pass.
size_t opWrite(cline::Line& l, const uint8_t* d, size_t n) {
    if (!g) return n;
    const uint8_t i = slotOf(l);
    Slot& sl = g->slot[i];
    const ax25::State st = g->eng.state(i);
    if (st == ax25::State::Disconnected || st == ax25::State::AwaitingRelease) return n;   // going: lineClose follows
    // AwaitingConnection is a link being set up again after an error: what is
    // written waits in the ring and goes once it is back, never dropped.
    const size_t room = g->eng.txRoom(i);
    uint8_t out[128];
    size_t used = 0, m = 0;
    while (used < n && m < sizeof(out) && m < room) {
        const uint8_t c = d[used++];
        if (c == '\n') {
            if (!sl.txCr) out[m++] = '\r';
            sl.txCr = false;
            continue;
        }
        sl.txCr = c == '\r';
        if (c == '\r' || (c >= 0x20 && c < 0x7F)) out[m++] = c;
    }
    if (m) g->eng.write(i, out, m);
    return used;
}

// opEnded: the board ended the call. What it said is in the ring; DISC
// follows once the far end has it all.
void opEnded(cline::Line& l, const char* why) {
    if (!g) return;
    const uint8_t i = slotOf(l);
    plat::log("ham: board ended %s (%s)", l.name, why ? why : "");
    g->eng.disconnect(i, plat::millis());
}

// ---------------------------------------------------------------------------
// Config.
// ---------------------------------------------------------------------------
uint32_t clampNum(const char* key, const char* v, uint32_t lo, uint32_t hi, uint32_t def) {
    char* end = nullptr;
    unsigned long n = strtoul(v, &end, 10);
    if (end == v) return def;
    if (n < lo || n > hi) {
        const uint32_t c = n < lo ? lo : hi;
        plat::log("ham: %s = %lu is outside %u to %u: using %u", key, n,
                  static_cast<unsigned>(lo), static_cast<unsigned>(hi), static_cast<unsigned>(c));
        return c;
    }
    return static_cast<uint32_t>(n);
}

void readKey(void*, const char* key, const char* v) {
    if      (!strcmp(key, "call"))         snprintf(g->cfg.call, sizeof(g->cfg.call), "%s", v);
    else if (!strcmp(key, "tnc"))          { if (!kiss::modelFromText(v, g->cfg.model)) plat::log("ham: tnc = %s is not a model", v); }
    else if (!strcmp(key, "init"))         { if (g) snprintf(g->init, sizeof(g->init), "%s", v); }
    else if (!strcmp(key, "rx"))           g->cfg.rx = static_cast<int8_t>(atoi(v));
    else if (!strcmp(key, "tx"))           g->cfg.tx = static_cast<int8_t>(atoi(v));
    else if (!strcmp(key, "baud"))         g->cfg.baud = clampNum(key, v, 300, 115200, 9600);
    else if (!strcmp(key, "lines"))        g->cfg.lines = static_cast<uint8_t>(clampNum(key, v, 0, kMaxLines, 0));
    else if (!strcmp(key, "cols"))         g->cfg.cols = static_cast<uint8_t>(clampNum(key, v, 32, 132, 80));
    else if (!strcmp(key, "air_paclen"))   g->cfg.paclen = static_cast<uint16_t>(clampNum(key, v, 32, 256, 128));
    else if (!strcmp(key, "air_window"))   g->cfg.window = static_cast<uint8_t>(clampNum(key, v, 1, 7, 4));
    else if (!strcmp(key, "air_txdelay"))  g->cfg.par.txDelay = static_cast<uint8_t>(clampNum(key, v, 0, 255, 30));
    else if (!strcmp(key, "air_persist"))  g->cfg.par.persist = static_cast<uint8_t>(clampNum(key, v, 0, 255, 63));
    else if (!strcmp(key, "air_slot"))     g->cfg.par.slotTime = static_cast<uint8_t>(clampNum(key, v, 0, 255, 10));
    else if (!strcmp(key, "air_duplex"))   g->cfg.par.duplex = (v[0] == 'y' || v[0] == 'Y' || v[0] == '1') ? 1 : 0;
    else if (!strcmp(key, "beacon_text"))  { if (g) snprintf(g->beacon, sizeof(g->beacon), "%s", v); }
    else if (!strcmp(key, "beacon_min"))   {
        g->cfg.beaconMin = static_cast<uint16_t>(clampNum(key, v, 0, 1440, 0));
        if (g->cfg.beaconMin && g->cfg.beaconMin < 10) {
            plat::log("ham: beacon_min = %u is too often for a shared channel: using 10", g->cfg.beaconMin);
            g->cfg.beaconMin = 10;
        }
    }
    else if (!strcmp(key, "third_party"))  g->cfg.third = !(v[0] == 'n' || v[0] == 'N' || v[0] == '0');
}

bool badPin(int pin, bool output) {
    if (pin < 0 || pin > BBS_GPIO_MAX) return true;
    if (syscfg::pinProblem(pin)) return true;
    if (output && pin > BBS_GPIO_OUT_MAX) return true;
#if BBS_CONSOLE_UART0
    if (pin == BBS_CONSOLE_TX || pin == BBS_CONSOLE_RX) return true;
#endif
    return false;
}

void freeState() {
    if (!g) return;
    free(g->rings);
    free(g->tx);
    g->~State();
    free(g);
    g = nullptr;
}

// ---------------------------------------------------------------------------
// start / stop
// ---------------------------------------------------------------------------
bool start(Bbs& bbs) {
    g_index = plugins::indexOf(kName);
    void* mem = malloc(sizeof(State));
    if (!mem) { plat::log("ham: no room for %u bytes", static_cast<unsigned>(sizeof(State))); return false; }
    g = new (mem) State();
    if (!bbs.rfPrepare()) { plat::log("ham: no room for the login's job"); freeState(); return false; }
    plugins::forEachKey(g_index, readKey, nullptr);

    ax25::Addr me;
    if (!cfg().call[0] || !ax25::parseCall(cfg().call, me)) {
        plat::log("ham: no station callsign (call = %s)", cfg().call);
        freeState();
        return false;
    }
#ifdef BBS_HOST
    const bool pinsNeeded = !hostTnc();
#else
    const bool pinsNeeded = true;
#endif
    if (pinsNeeded && (badPin(cfg().rx, false) || badPin(cfg().tx, true))) {
        plat::log("ham: pins rx %d tx %d are not usable", cfg().rx, cfg().tx);
        freeState();
        return false;
    }
    // One link even with no lines, so the engine has something to hold:
    // with accept off it answers every SABM with DM and never writes it.
    const uint8_t links = cfg().lines ? cfg().lines : 1;
    const uint16_t ringCap = static_cast<uint16_t>(cfg().window * cfg().paclen + 256);
    g->rings = static_cast<uint8_t*>(malloc(static_cast<size_t>(ringCap) * links));
    // Every link's whole window, escaped at worst, and room for the S
    // frames and a beacon beside it: a frame the ring cannot take is lost
    // as if on the air, and a window whose tail is always lost ends every
    // burst in T1 recovery.
    const size_t txCap = static_cast<size_t>(links) * cfg().window * kiss::encodedMax(ax25::frameMax(cfg().paclen)) + 512;
    g->txCap = static_cast<uint16_t>(txCap > 0xFFFF ? 0xFFFF : txCap);
    g->tx = static_cast<uint8_t*>(malloc(g->txCap));
    if (!g->rings || !g->tx) { plat::log("ham: no room for the link rings"); freeState(); return false; }
    if (!tncOpen()) {
        plat::log("ham: could not open the TNC (rx %d tx %d, %u baud)", cfg().rx, cfg().tx, static_cast<unsigned>(cfg().baud));
        freeState();
        return false;
    }

    ax25::Config c;
    c.me       = me;
    c.k        = cfg().window;
    c.paclen   = cfg().paclen;
    c.gatherMs = kGatherMs;
    c.accept   = cfg().lines > 0;
    c.airUs    = kAirUs;
    ax25::Engine::Hooks h;
    h.send  = hSend;
    h.event = hEvent;
    h.room  = hRoom;
    h.data  = hData;
    g->eng.begin(c, h, g->conns, links, g->rings, ringCap);

    // The top cfg().lines caller nodes are radio's: off telnet and SSH.
    // Round the serial caller line's node, if it has one.
    g->nodes = 0;
    const uint16_t taken = bbs.lineKept(cline::Kind::Rf);
    uint8_t want = cfg().lines;
    for (uint8_t node = BBS_MAX_NODES; node >= 1 && want; --node) {
        if (taken & (1u << node)) continue;
        bbs.lineReserve(node, true, cline::Kind::Rf);
        g->nodes = static_cast<uint16_t>(g->nodes | (1u << node));
        --want;
    }
    bbs.setRadioThirdParty(cfg().third);

    if (cfg().model == kiss::Model::Custom) {
        g->nSteps = kiss::parseCustom(g->init, g->stepBuf, sizeof(g->stepBuf), g->custom, 8, 500);
        g->steps  = g->custom;
    } else {
        g->steps = kiss::initSteps(cfg().model, g->nSteps);
    }
    g->step = 0;
    g->stepSent = false;
    g->ready = false;
    g->beaconAt = plat::millis();
    plat::log("ham: %s, %s TNC, %u lines, paclen %u, window %u", cfg().call, kiss::modelName(cfg().model),
              cfg().lines, cfg().paclen, cfg().window);
    return true;
}

void stop() {
    if (!g) return;
    Bbs& bbs = Bbs::instance();
    const uint32_t now = plat::millis();
    for (uint8_t i = 0; i < cfg().lines; ++i) {
        Slot& sl = g->slot[i];
        if (sl.line.open()) bbs.lineClose(sl.line, "radio stopped", now);
        if (g->eng.busy(i)) g->eng.disconnect(i, now, true);
    }
    txPump();                                      // the DISCs, as far as the UART takes them
    for (uint8_t node = 1; node <= BBS_MAX_NODES; ++node)
        if (g->nodes & (1u << node)) bbs.lineReserve(node, false, cline::Kind::Rf);
    bbs.setRadioThirdParty(true);
    tncClose();
    freeState();
}

// hearTnc: what the TNC said before KISS. A Kantronics fresh from the factory
// (or a hard reset) asks for a "*" at the speed it can be read at, then for a
// callsign; the board answers both, with its own call less the SSID. The
// first few answers start the step's wait again, and no more than that: a
// TNC that cannot hear the board asks for ever, and has to be called silent.
// Once it has shown cmd: it has nothing to ask, and the same words are then
// somebody's packet on its monitor: an answer would spoil the next command.
// Nothing is answered for another model, and in KISS nothing here runs.
void hearTnc(kiss::Said said, uint32_t now) {
    if (said == kiss::Said::Nothing) return;
    if (said == kiss::Said::Prompt) { g->prompted = g->atCmd = true; return; }
    if (cfg().model != kiss::Model::Kantronics || g->atCmd) return;
    if (!g->asked) plat::log("ham: a TNC with no settings: giving it the baud rate and a callsign");
    if (said == kiss::Said::Baud) {
        txQueue(reinterpret_cast<const uint8_t*>("*"), 1);
    } else {
        const char* c = cfg().call;
        txQueue(reinterpret_cast<const uint8_t*>(c), strcspn(c, "-"));
        txQueue(reinterpret_cast<const uint8_t*>("\r"), 1);
    }
    if (g->asked < 3) { ++g->asked; g->stepAt = now; }
}

// stepDone: whether the step just sent has had its answer or its time. A
// prompt counts once the TNC has gone quiet (or 5 s on, on a busy monitor),
// so a slow answer to one line is never read as the answer to the next.
bool stepDone(const kiss::Step& st, uint32_t now) {
    const uint32_t gone = plat::since(now, g->stepAt);
    if (gone >= st.waitMs) return true;
    return st.prompt && g->prompted && gone >= 300u && (plat::since(now, g->heardAt) >= 300u || gone >= 5000u);
}

// ---------------------------------------------------------------------------
// tick: every 20 ms (PF_FAST). The TNC's bytes into frames, frames into the
// engine, its timers, the lines' input into their sessions, and the UART.
// ---------------------------------------------------------------------------
void tick(uint32_t now) {
    if (!g) return;
    uint8_t buf[128];

    if (!g->ready) {
        // The way into KISS, one step at a time, never waiting on the loop.
        while (const size_t n = tncRead(buf, sizeof(buf))) {   // the TNC's own chatter, not frames
            g->heardAt = now;
            for (size_t k = 0; k < n; ++k) hearTnc(g->ear.push(buf[k]), now);
        }
        if (g->hold && plat::since(now, g->stepAt) < g->hold) return;
        g->hold = 0;
        if (g->step < g->nSteps) {
            const kiss::Step& st = g->steps[g->step];
            if (!g->stepSent) {
                txQueue(reinterpret_cast<const uint8_t*>(st.text), st.len);
                g->stepSent = true;
                g->prompted = false;
                g->stepAt = now;
            } else if (stepDone(st, now)) {
                // A TNC with nothing to say gets the lines anyway: only its
                // transmit wire may be at fault, and HAM says it is silent.
                if (st.prompt) g->mute = !g->prompted;
                ++g->step;
                g->stepSent = false;
            }
        } else if (cfg().model == kiss::Model::Kantronics && g->prompted) {
            // A Kantronics prints no prompt in KISS, so one after the RESET
            // means it is still at its commands: again, three times at once
            // and then once a minute. Going on would leave a deaf radio
            // that says it is in KISS.
            if (g->fails < 3) {
                ++g->fails;
                plat::log("ham: the TNC still shows cmd: after RESET, so it is not in KISS: trying again%s",
                          g->fails < 3 ? "" : " every minute");
            }
            g->step = 0;
            g->stepSent = false;
            g->stepAt = now;
            g->hold = g->fails < 3 ? 1000 : 60000;
        } else {
            uint8_t p[64];
            const size_t n = kiss::paramFrames(cfg().par, 0, p, sizeof(p));
            txQueue(p, n);
            g->dec.reset();
            g->ready = true;
            if (g->mute) plat::log("ham: no answer from the TNC: check its wiring and the Baud row");
            else         plat::log("ham: TNC in KISS mode");
        }
        txPump();
        return;
    }

    for (;;) {
        const size_t n = tncRead(buf, sizeof(buf));
        if (!n) break;
        for (size_t k = 0; k < n; ++k) {
            if (!g->dec.push(buf[k])) continue;
            if (g->dec.cmd() != kiss::CMD_DATA || g->dec.port() != 0) continue;
            ++g->inFrames;
            g->mute = false;
            g->eng.receive(g->dec.data(), g->dec.len(), now);
        }
        if (n < sizeof(buf)) break;
    }
    g->eng.poll(now);

    Bbs& bbs = Bbs::instance();
    // line.h asks a producer to retire Line::staffFails from its own tick.
    // Nothing to retire here: F_NOSTAFF returns before anything is counted.
    for (uint8_t i = 0; i < cfg().lines; ++i) {
        Slot& sl = g->slot[i];
        if (!sl.rxLen || !sl.line.open()) continue;
        const size_t took = bbs.linePush(sl.line, sl.rx, sl.rxLen, now);
        if (!took) continue;
        memmove(sl.rx, sl.rx + took, sl.rxLen - took);
        sl.rxLen = static_cast<uint16_t>(sl.rxLen - took);
    }

    // The first beacon goes as the radio comes up, which identifies the
    // station on the air at once, then one an interval.
    if (cfg().beaconMin && g->beacon[0] &&
        (!g->beaconSent || plat::since(now, g->beaconAt) >= static_cast<uint32_t>(cfg().beaconMin) * 60000u)) {
        g->beaconSent = true;
        g->beaconAt = now;
        ax25::Addr dest;
        ax25::parseCall("BEACON", dest);
        g->eng.sendUi(dest, nullptr, 0, reinterpret_cast<const uint8_t*>(g->beacon), strlen(g->beacon));
    }
    txPump();
}

// ---------------------------------------------------------------------------
// status, HAM, CONFIG
// ---------------------------------------------------------------------------
const char* status() {
    if (!g) return "";
    char* buf = g->statusBuf;
    uint8_t on = 0;
    for (uint8_t i = 0; i < cfg().lines; ++i) if (g->slot[i].line.open()) ++on;
    snprintf(buf, sizeof(g->statusBuf), "%s, %u of %u lines%s", cfg().call, on, cfg().lines, g->ready ? "" : ", TNC starting");
    return buf;
}

void cmdHam(Bbs& b, Session& s, const char*, uint32_t) {
    Term& t = s.term;
    Timeline& tl = s.tl;
    char line[96];
    if (!g) {
        t.text(tl, "The radio is off.");
        b.prompt(s);
        return;
    }
    snprintf(line, sizeof(line), "%s  %s TNC  %s", cfg().call, kiss::modelName(cfg().model),
             !g->ready ? (g->fails ? "not in KISS" : "starting") : g->mute ? "no answer" : "in KISS");
    t.text(tl, line);
    t.nl(tl);
    snprintf(line, sizeof(line), "Frames in %lu, out %lu",
             static_cast<unsigned long>(g->inFrames), static_cast<unsigned long>(g->outFrames));
    t.text(tl, line);
    t.nl(tl);
    snprintf(line, sizeof(line), "Bad %lu, KISS errors %lu, lost %lu",
             static_cast<unsigned long>(g->eng.badFrames()), static_cast<unsigned long>(g->dec.errors()),
             static_cast<unsigned long>(g->txDropped));
    t.text(tl, line);
    for (uint8_t i = 0; i < cfg().lines; ++i) {
        t.nl(tl);
        const ax25::Conn& c = g->eng.conn(i);
        char call[10] = "-";
        if (g->eng.busy(i)) ax25::formatCall(g->eng.remote(i), call, sizeof(call));
        static const char* const kSt[] = { "free", "calling", "closing", "on", "retrying" };
        const uint8_t st = static_cast<uint8_t>(g->eng.state(i));
        char node[4] = "-";
        if (g->slot[i].line.open()) snprintf(node, sizeof(node), "%u", g->slot[i].line.node);
        snprintf(line, sizeof(line), "%u %-9s %-8s node %-2s re %lu", i + 1, call,
                 st < 5 ? kSt[st] : "?", node, static_cast<unsigned long>(c.resent));
        t.text(tl, line);
    }
    b.prompt(s);
}

constexpr char kModels[] = "kiss|kantronics|tnc2|custom";
constexpr char kBauds[]  = "1200|2400|4800|9600|19200|38400|57600";

const PluginSetting kSettings[] = {
    { "call",  "Callsign", PS_TEXT, 0, 0, 9, "The board's call. N0CALL or N0CALL-1.", nullptr,
      "Station callsign", "The board's own call, the source of every frame it sends: N0CALL or N0CALL-1." },
    { "tnc",   "TNC",      PS_CYCLE, 0, 0, 10, "How it is put into KISS mode.", kModels,
      "TNC model", "kiss: already in KISS. kantronics: KPC-3, KPC-3+. tnc2: KISS ON. custom: Init." },
    { "init",  "Init",     PS_TEXT, 0, 0, 120, "Custom only: lines split by |, ^C.", nullptr,
      "Custom init lines", "Custom only: the lines that put the TNC in KISS, split by |. ^C is Ctrl-C." },
    { "rx",    "RX pin",   PS_PIN, -1, BBS_GPIO_MAX, 2, "The TNC's TX, through the MAX3232.", nullptr,
      "RX GPIO", "The TNC's TX goes here, through the MAX3232. -1 is unset." },
    { "tx",    "TX pin",   PS_PIN, -1, BBS_GPIO_OUT_MAX, 2, "The TNC's RX, through the MAX3232.", nullptr,
      "TX GPIO", "The TNC's RX goes here, through the MAX3232. Not an input-only pin." },
    { "baud",  "Baud",     PS_CYCLE, 0, 0, 6, "To the TNC, not on the air.", kBauds,
      "Speed to the TNC", "The serial speed to the TNC, which is not the air speed (1200 on VHF)." },
    { "lines", "Lines",    PS_NUM, 0, kMaxLines, 1, "Caller lines kept for radio. 0: none.", nullptr,
      "Radio lines", "Caller lines kept for radio callers, from the ten. 0 takes no calls." },
    { "cols",  "Columns",  PS_NUM, 32, 132, 3, "A radio caller's line width.", nullptr,
      "Radio caller columns", "How wide a radio caller's screen is taken to be. Most are 80." },
    { "air",   "Link",     PS_PAGE, 0, 0, 0, "Window, paclen and the TNC's timing.", nullptr,
      "AX.25 and KISS" },
    { "air_window",  "Window",   PS_NUM, 1, 7, 1, "Frames out before an ack, 1 to 7.", nullptr,
      "Window (k)" },
    { "air_paclen",  "Paclen",   PS_NUM, 32, 256, 3, "Bytes a frame, 32 to 256.", nullptr,
      "Paclen" },
    { "air_txdelay", "TXDELAY",  PS_NUM, 0, 255, 3, "Keyup delay, 10 ms units.", nullptr,
      "TXDELAY, 10 ms" },
    { "air_persist", "Persist",  PS_NUM, 0, 255, 3, "0 to 255: 63 is a 1 in 4 chance.", nullptr,
      "Persistence" },
    { "air_slot",    "Slot",     PS_NUM, 0, 255, 3, "Slot time, 10 ms units.", nullptr,
      "Slot time, 10 ms" },
    { "air_duplex",  "Duplex",   PS_YESNO, 0, 0, 1, "Full duplex. No for a normal radio.", nullptr,
      "Full duplex" },
    { "beacon", "Beacon",  PS_PAGE, 0, 0, 0, "An ID beacon, off unless set.", nullptr,
      "Beacon" },
    { "beacon_text", "Text",     PS_TEXT, 0, 0, 80, "Sent to BEACON. Blank: none.", nullptr,
      "Beacon text" },
    { "beacon_min",  "Minutes",  PS_NUM, 0, 1440, 4, "0 off, else 10 or more.", nullptr,
      "Minutes between" },
    { "third_party", "3rd party", PS_YESNO, 0, 0, 1, "Radio callers may use chat and mail.", nullptr,
      "Third-party traffic", "Radio callers may use the chat room, mail and the forums, which others write." },
};

void setting(const char* key, char* out, size_t n) {
    if      (!strcmp(key, "call"))        snprintf(out, n, "%s", cfg().call);
    else if (!strcmp(key, "tnc"))         snprintf(out, n, "%s", kiss::modelName(cfg().model));
    else if (!strcmp(key, "init"))        snprintf(out, n, "%s", g ? g->init : "");
    else if (!strcmp(key, "rx"))          snprintf(out, n, "%d", cfg().rx);
    else if (!strcmp(key, "tx"))          snprintf(out, n, "%d", cfg().tx);
    else if (!strcmp(key, "baud"))        snprintf(out, n, "%u", static_cast<unsigned>(cfg().baud));
    else if (!strcmp(key, "lines"))       snprintf(out, n, "%u", cfg().lines);
    else if (!strcmp(key, "cols"))        snprintf(out, n, "%u", cfg().cols);
    else if (!strcmp(key, "air"))         snprintf(out, n, "k %u, paclen %u", cfg().window, cfg().paclen);
    else if (!strcmp(key, "air_window"))  snprintf(out, n, "%u", cfg().window);
    else if (!strcmp(key, "air_paclen"))  snprintf(out, n, "%u", cfg().paclen);
    else if (!strcmp(key, "air_txdelay")) snprintf(out, n, "%u", cfg().par.txDelay);
    else if (!strcmp(key, "air_persist")) snprintf(out, n, "%u", cfg().par.persist);
    else if (!strcmp(key, "air_slot"))    snprintf(out, n, "%u", cfg().par.slotTime);
    else if (!strcmp(key, "air_duplex"))  snprintf(out, n, "%s", cfg().par.duplex ? "yes" : "no");
    else if (!strcmp(key, "beacon"))      {
        if (cfg().beaconMin) snprintf(out, n, "every %u min", cfg().beaconMin);
        else snprintf(out, n, "off");
    }
    else if (!strcmp(key, "beacon_text")) snprintf(out, n, "%s", g ? g->beacon : "");
    else if (!strcmp(key, "beacon_min"))  snprintf(out, n, "%u", cfg().beaconMin);
    else if (!strcmp(key, "third_party")) snprintf(out, n, "%s", cfg().third ? "yes" : "no");
    else out[0] = '\0';
}

const Command kCommands[] = {
    { "HAM", "", 0, CF_ADMIN, "HAM", "the packet radio: TNC, links",
      cmdHam, Menu::Staff, 60 },
};

}  // namespace

#ifdef BBS_HOST
// The host's TNC is a socket, and the board counts its own (Bbs::socketsKnown).
namespace ham { uint8_t hostSockets(); }
uint8_t ham::hostSockets() { return g_sock >= 0 ? 1 : 0; }
#endif

extern const Plugin kHamPlugin = {
    { kName, "Packet radio", "1.0", 12288, 0, static_cast<uint8_t>(PF_CORE | PF_FAST | PF_KEEP),
      PlugLevel::All, PlugLevel::All, PlugLevel::Staff },
    start,
    stop,
    tick,
    nullptr,                 // onConnect
    nullptr,                 // onLogin
    nullptr,                 // onLogoff
    nullptr,                 // onKey
    status,
    kCommands,
    sizeof(kCommands) / sizeof(kCommands[0]),
    kSettings,
    sizeof(kSettings) / sizeof(kSettings[0]),
    setting,
    nullptr,                 // rows
    nullptr,                 // onPresence
    nullptr,                 // onBytes
    nullptr,                 // onRename
    nullptr,                 // listDone
};

#endif  // BBS_HAS_HAM
