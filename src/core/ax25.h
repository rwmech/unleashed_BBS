/*
 * ===========================================================================
 *  µnleashed BBS
 *  Electronic freedom on a microcontroller.
 * ===========================================================================
 *
 * File:         src/core/ax25.h
 * Module:       Core / AX.25 2.0 frames and the connected-mode data link
 *
 * Purpose:      The board runs AX.25 itself over a TNC in KISS mode, so one
 *               radio can carry several callers at once, each a connection
 *               keyed by its callsign (HAM.md). This is the frame codec and
 *               the data-link engine: SABM, UA, DISC, DM, I, RR, RNR, REJ
 *               and FRMR, modulo 8, with V(S), V(R) and V(A), a window of k
 *               frames of at most paclen bytes, T1 (with backoff) to recover
 *               a lost frame, T3 to notice a station that went away, N2
 *               tries before giving up, and REJ to ask for a resend.
 *
 * Design:       Pure code, written from the AX.25 2.2 specification's SDL
 *               (TAPR, 2017 revision) with the modulo 128 half left out. It
 *               takes frames and a monotonic millisecond clock and gives
 *               back frames to transmit and events (connected, data,
 *               disconnected with a reason). No platform, no socket, no
 *               session: the ham plugin wires it to a TNC on one side and
 *               to caller sessions on the other, and host/test_ax25.cpp
 *               runs two of these against each other over a channel that
 *               loses and reorders frames.
 *
 *               No heap in the hot path. The caller supplies an array of
 *               Conn and each connection's send ring, allocated once when
 *               the plugin starts for the configured number of ham lines.
 *
 *               Outgoing data is one byte ring a connection. Frames are cut
 *               from it as the window opens and the bytes stay until the far
 *               end acknowledges them, so a resend reads the same ring: no
 *               copy of an unacknowledged frame is kept anywhere. After a REJ
 *               or a timeout the frames are cut again from the oldest
 *               unacknowledged byte, which is correct because go-back-N means
 *               the far end kept none of them.
 *
 *               Incoming data is handed over at once, in order, through the
 *               room/data callbacks. When the owner has no room the frame is
 *               not taken (V(R) does not move) and the far end is told RNR,
 *               so its own T1 brings the frame again once there is room:
 *               flow control end to end, with nothing buffered here.
 *
 *               Elapsed time is plat::since() against a stamp, and every
 *               timer has an "on" flag that is cleared when it fires or
 *               stops, so a stale stamp is never compared (the 24.86 day
 *               shape this project has shipped twice).
 *
 * Interfaces:   ax25::Addr, parseCall, formatCall, Frame, decode, encode,
 *               Engine, Conn, Config, Event, Reason
 * Depends on:   platform (since, inline only)
 * Libraries:    none (libc)
 * Targets:      ESP32-WROOM-32E (ESP-IDF 5.3.1) and the Linux host build
 * See also:     HAM.md, src/core/kiss.h, host/test_ax25.cpp, tools/fake_tnc.py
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

namespace ax25 {

// ---------------------------------------------------------------------------
// Addresses
// ---------------------------------------------------------------------------
constexpr uint8_t kMaxDigis = 8;
constexpr uint8_t kAddrLen  = 7;

struct Addr {
    char    call[7] = {};   // upper case, up to 6, NUL terminated
    uint8_t ssid    = 0;    // 0..15
};

// parseCall: "N0CALL" or "n0call-7" into an Addr. A base call is 1 to 6
// letters and digits (a station's own setting may be a tactical call, so
// no "must hold a digit" rule here: that is the account field's, see
// validCall); the SSID 0..15. False for anything else, never half-filled.
bool parseCall(const char* text, Addr& out);

// validCall: a callsign as an account may carry one: 3 to 6 letters and
// digits with at least one digit and one letter, optional -SSID 0..15.
// Stricter than parseCall on purpose: an account's call is matched against
// whoever connects, and "BBS" or "CQ" must never name a person.
bool validCall(const char* text);

// formatCall: "N0CALL" for SSID 0, "N0CALL-7" otherwise. n >= 10 holds any.
void formatCall(const Addr& a, char* out, size_t n);

// sameStation: call and SSID. sameBase: call only, case already folded.
bool sameStation(const Addr& a, const Addr& b);
bool sameBase(const Addr& a, const Addr& b);

// ---------------------------------------------------------------------------
// Frames
// ---------------------------------------------------------------------------
// Control field values, modulo 8, with the P/F bit clear.
enum : uint8_t {
    C_RR = 0x01, C_RNR = 0x05, C_REJ = 0x09, C_SREJ = 0x0D,
    C_SABM = 0x2F, C_SABME = 0x6F, C_DISC = 0x43, C_DM = 0x0F,
    C_UA = 0x63, C_FRMR = 0x87, C_UI = 0x03, C_XID = 0xAF, C_TEST = 0xE3,
    C_PF = 0x10,
};
constexpr uint8_t PID_NONE = 0xF0;   // no layer 3: plain text

// An N(R) outside V(A)..V(S). The SDL calls it an N(R) error and resets
// the link (SABM). This engine drops the frame instead and lets T1 and N2
// decide. A duplicate frame (heard direct and through a digipeater, or
// repeated by a TNC) carries an N(R) that was right when it was sent and is
// behind V(A) by the time it lands, and modulo 8 cannot tell "behind" from
// "never sent"; a burst of four duplicated I frames is four of them in a
// row. Resetting repeats the caller's screen for nothing (a reset resends
// whatever was not acknowledged), while a station that really has lost
// count answers every poll with a bad N(R) and is given up after N2 tries,
// so the link still ends rather than hangs.

enum class Kind : uint8_t { I, S, U };

struct Frame {
    Addr     dest, src;
    Addr     digi[kMaxDigis];
    bool     repeated[kMaxDigis] = {};   // the H bit
    uint8_t  ndigi   = 0;
    bool     command = true;    // AX.25 2.0 C bits: dest 1, src 0
    bool     legacy  = false;   // both C bits alike: a 1.x station, which
                                // does not say command or response
    uint8_t  ctl     = 0;
    uint8_t  pid     = PID_NONE;
    const uint8_t* info = nullptr;
    uint16_t infoLen = 0;

    Kind    kind() const { return (ctl & 1) == 0 ? Kind::I : ((ctl & 3) == 1 ? Kind::S : Kind::U); }
    bool    pf()   const { return (ctl & C_PF) != 0; }
    uint8_t nr()   const { return (ctl >> 5) & 7; }
    uint8_t ns()   const { return (ctl >> 1) & 7; }
    // The S or U frame's type with P/F taken off.
    uint8_t type() const { return kind() == Kind::S ? (ctl & 0x0F) : (ctl & ~C_PF); }
    bool    hasPid() const { return kind() == Kind::I || (kind() == Kind::U && type() == C_UI); }
    // Every digipeater in the path has repeated it, so it is the
    // destination's to hear now (or there was no path).
    bool    arrived() const { return ndigi == 0 || repeated[ndigi - 1]; }
};

// decode: bytes off a KISS data frame (no FCS) into f, whose info points
// into b. False for anything malformed: an address field that does not
// end, more than eight digipeaters, a character that is not a letter,
// digit or space, a frame shorter than its control field, or an I or UI
// frame with no PID. A frame is never "mostly" parsed.
bool decode(const uint8_t* b, size_t n, Frame& f);

// encode: f into out. Returns the length, 0 when cap is too small.
size_t encode(const Frame& f, uint8_t* out, size_t cap);

// The largest frame encode() makes: full path, control, PID, info.
constexpr size_t frameMax(size_t info) { return kAddrLen * (2 + kMaxDigis) + 2 + info; }

// ---------------------------------------------------------------------------
// The data link
// ---------------------------------------------------------------------------
enum class State : uint8_t {
    Disconnected, AwaitingConnection, AwaitingRelease, Connected, TimerRecovery,
};

enum class Event : uint8_t {
    Connected,      // a link came up (incoming SABM answered, or our SABM was)
    Disconnected,   // it is gone; the reason says why
    Reset,          // the far end (or we) reset the link: still connected,
                    // sequence numbers restarted, bytes may repeat or be lost
};

enum class Reason : uint8_t {
    None,
    RemoteDisc,     // they sent DISC
    RemoteDm,       // they sent DM (refused, or gone)
    Retries,        // N2 tries with no answer (T1 or T3)
    Local,          // we asked (disconnect())
    Refused,        // our SABM was answered DM
    Frmr,           // FRMR, and the re-establish failed
};
const char* reasonText(Reason r);

struct Config {
    Addr     me;                // the station's callsign: every frame's source
    uint8_t  k        = 4;      // window, 1..7
    uint16_t paclen   = 128;    // I-frame information, 1..256
    uint32_t t1Ms     = 4000;   // first T1 for a direct path; scaled by the path
    uint32_t t1MaxMs  = 60000;  // backoff ceiling
    uint32_t t2Ms     = 300;    // hold an acknowledgement this long for a reply to carry it
    uint32_t t3Ms     = 180000; // idle link check
    uint8_t  n2       = 10;     // tries
    bool     accept   = true;   // answer an incoming SABM (false: DM, "busy")
    // gatherMs: how long a short frame waits for more bytes before it is
    // cut. A BBS writes a screen in pieces a pass apart; on air each piece
    // as its own I-frame is a header, a flag and a TXDELAY apiece. A full
    // paclen goes at once. 0 cuts at once (the tests' engines).
    uint32_t gatherMs = 0;
    // airUs: microseconds a byte takes on the air, 0 for "do not count it".
    // A KISS TNC never says when a frame has gone out, so T1 starts as the
    // frame is queued, and a full window at 1200 baud is about as long as T1
    // itself. T1 is stretched by what is waiting ahead of the answer, every
    // link's, since they share the one transmitter.
    uint16_t airUs    = 0;
    // closeMs: how long disconnect() waits with nothing acknowledged before
    // it sends DISC over what is still queued. A station that answers every
    // poll with RNR never gives up its line otherwise.
    uint32_t closeMs  = 120000;
};

// One connection. Plain data: the plugin allocates an array of these at
// start. Fields are the engine's; read them through Engine.
struct Conn {
    State    state = State::Disconnected;
    Addr     remote;
    Addr     path[kMaxDigis];   // the way back to them, already reversed
    uint8_t  npath = 0;
    uint8_t  vs = 0, va = 0, vr = 0;
    uint8_t  rc = 0;            // tries so far (T1 recovery, SABM, DISC)
    bool     peerBusy   = false;
    bool     ownBusy    = false;
    bool     rejSent    = false;
    bool     ackPending = false;
    bool     relink     = false;  // AwaitingConnection is a re-establish: Reset, not Connected
    uint16_t refused    = 0;      // the I frame turned away for room; busy clears at this much
    uint16_t nrErrors   = 0;      // frames dropped for an N(R) outside V(A)..V(S)
    bool     closing    = false;  // disconnect() asked: DISC once the ring drains
    uint16_t closeHeld  = 0;      // held when last looked at while closing,
    uint32_t closeAt    = 0;      // and when that last moved (Config::closeMs)
    bool     incoming   = false;
    Reason   why        = Reason::None;
    // Timers: a stamp, a length, and whether it is running at all.
    bool     t1On = false, t2On = false, t3On = false;
    uint32_t t1At = 0, t2At = 0, t3At = 0;
    uint32_t t1Len = 0;
    // The send ring: bytes the far end has not acknowledged, then bytes not
    // yet sent. frameLen[n] is how many bytes I frame N(S)=n carried.
    uint8_t* ring   = nullptr;
    uint16_t cap    = 0;
    uint16_t head   = 0;          // oldest unacknowledged byte
    uint16_t held   = 0;          // bytes in the ring
    uint16_t sent   = 0;          // of those, carried by frames V(A)..V(S)-1
    // Frames once cut keep their length until acknowledged: a resend sends
    // the same bytes under the same N(S). Cutting again after a REJ would
    // move the boundaries, and a stale copy of an old frame 3 arriving after
    // a re-cut frame 2 would then be accepted and its bytes repeated.
    uint8_t  cut      = 0;        // frames cut from V(A) on
    uint16_t cutBytes = 0;        // the bytes they hold
    bool     fresh    = false;    // uncut bytes began since the last poll: wroteAt is due
    uint32_t wroteAt  = 0;        // when the oldest uncut byte arrived (Config::gatherMs)
    uint16_t frameLen[8] = {};
    uint32_t framesIn = 0, framesOut = 0, resent = 0;
};

class Engine {
public:
    // Wiring. send: one AX.25 frame to put on the air (the plugin wraps it
    // in KISS). event: a connection came up, reset or went. room: how many
    // bytes connection i can take right now. data: deliver them (never more
    // than room said). All four are required.
    struct Hooks {
        void*  ctx = nullptr;
        void   (*send)(void* ctx, const uint8_t* frame, size_t n) = nullptr;
        void   (*event)(void* ctx, uint8_t conn, Event e, Reason r) = nullptr;
        size_t (*room)(void* ctx, uint8_t conn) = nullptr;
        void   (*data)(void* ctx, uint8_t conn, const uint8_t* b, size_t n) = nullptr;
        // admit: optional. Whether to answer an incoming SABM from remote
        // (a free caller line, not banned). Null: whenever a Conn is free.
        bool   (*admit)(void* ctx, const Addr& remote) = nullptr;
    };

    // begin: conns and their rings are the caller's, ringCap bytes each at
    // rings + i * ringCap. ringCap should be at least k * paclen so a full
    // window can be outstanding; more lets output queue behind it.
    void begin(const Config& cfg, const Hooks& h, Conn* conns, uint8_t count,
               uint8_t* rings, uint16_t ringCap);

    const Config& config() const { return cfg_; }
    uint8_t count() const { return count_; }

    // receive: one decoded-or-not AX.25 frame from the TNC.
    void receive(const uint8_t* b, size_t n, uint32_t now);

    // poll: timers and sending. Call every loop pass; cheap when idle.
    void poll(uint32_t now);

    // write: queue bytes for connection i. Returns how many were taken,
    // which is less than n when the ring is full: the caller holds the rest
    // and tries again (that is the backpressure).
    size_t write(uint8_t i, const uint8_t* b, size_t n);
    size_t txRoom(uint8_t i) const;
    // unsent + unacknowledged bytes still in the ring
    size_t txHeld(uint8_t i) const;

    // connect: open a link to remote (a test, or a later "call out"). The
    // path is how to get there, in the order the frame travels. Returns the
    // connection's index, or 0xFF with none free.
    uint8_t connect(const Addr& remote, const Addr* path, uint8_t npath, uint32_t now);

    // disconnect: send what is queued, then DISC. now = true: DISC at once,
    // dropping anything not yet acknowledged.
    void disconnect(uint8_t i, uint32_t now, bool immediate = false);

    // sendUi: an unconnected frame (a beacon) to dest, PID none.
    void sendUi(const Addr& dest, const Addr* path, uint8_t npath,
                const uint8_t* b, size_t n);

    State       state(uint8_t i) const { return conns_[i].state; }
    const Addr& remote(uint8_t i) const { return conns_[i].remote; }
    const Conn& conn(uint8_t i) const { return conns_[i]; }
    bool        busy(uint8_t i) const { return conns_[i].state != State::Disconnected; }

    // find: the connection to this station (call and SSID), 0xFF for none.
    uint8_t find(const Addr& remote) const;

    uint32_t badFrames() const { return bad_; }

private:
    void dispatch(Conn& c, uint8_t i, const Frame& f, uint32_t now);
    void onDisconnected(const Frame& f, uint32_t now);
    void onIFrame(Conn& c, uint8_t i, const Frame& f, uint32_t now);
    void onSFrame(Conn& c, uint8_t i, const Frame& f, uint32_t now);
    void onUFrame(Conn& c, uint8_t i, const Frame& f, uint32_t now);
    bool ackUpTo(Conn& c, uint8_t nr);
    bool nrValid(const Conn& c, uint8_t nr) const;
    void checkAcked(Conn& c, uint8_t nr, uint32_t now);
    void sendS(Conn& c, uint8_t type, bool command, bool pf);
    void sendU(Conn& c, uint8_t type, bool command, bool pf);
    void sendUTo(const Frame& in, uint8_t type, bool pf);
    void sendI(Conn& c, uint8_t ns, uint16_t off, uint16_t len);
    void pump(Conn& c, uint32_t now);
    void enquiry(Conn& c, uint32_t now);
    void establish(Conn& c, uint32_t now);
    void clearConn(Conn& c);
    void drop(Conn& c, uint8_t i, Reason r);
    void startT1(Conn& c, uint32_t now);
    void restart(Conn& c, const Frame& f, uint32_t now);
    void startT3(Conn& c, uint32_t now) { c.t3On = true; c.t3At = now; }
    uint32_t t1For(const Conn& c) const;
    void fill(Frame& f, const Conn& c, bool command) const;

    Config   cfg_;
    Hooks    h_;
    Conn*    conns_ = nullptr;
    uint8_t  count_ = 0;
    uint32_t bad_   = 0;
    uint8_t  scratch_[frameMax(256)];
};

} // namespace ax25
