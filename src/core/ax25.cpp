/*
 * ===========================================================================
 *  µnleashed BBS
 *  Electronic freedom on a microcontroller.
 * ===========================================================================
 *
 * File:         src/core/ax25.cpp
 * Module:       Core / AX.25 2.0 frames and the connected-mode data link
 *
 * Purpose:      See ax25.h. The state handling follows the AX.25 2.2
 *               specification's SDL for states 1 to 5 (Disconnected,
 *               Awaiting Connection, Awaiting Release, Connected, Timer
 *               Recovery), modulo 8 only; where this differs from the SDL
 *               the comment says so and why.
 *
 * Interfaces:   ax25::decode, encode, parseCall, formatCall, Engine
 * Depends on:   platform.h (plat::since, inline)
 * Libraries:    none (libc)
 * Targets:      ESP32-WROOM-32E (ESP-IDF 5.3.1) and the Linux host build
 * See also:     ax25.h, host/test_ax25.cpp, tools/fake_tnc.py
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
#include "ax25.h"
#include "../platform/platform.h"

#include <cstring>

namespace ax25 {

// ===========================================================================
// Addresses
// ===========================================================================
namespace {

bool callChar(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

char upper(char c) { return (c >= 'a' && c <= 'z') ? static_cast<char>(c - 32) : c; }

} // namespace

bool parseCall(const char* text, Addr& out) {
    if (!text) return false;
    Addr a;
    size_t n = 0;
    const char* p = text;
    while (*p && *p != '-') {
        const char c = upper(*p++);
        if (!callChar(c) || n >= 6) return false;
        a.call[n++] = c;
    }
    if (n == 0) return false;
    a.call[n] = 0;
    a.ssid = 0;
    if (*p == '-') {
        ++p;
        if (!*p) return false;
        unsigned v = 0;
        int digits = 0;
        while (*p) {
            if (*p < '0' || *p > '9' || ++digits > 2) return false;
            v = v * 10 + static_cast<unsigned>(*p++ - '0');
        }
        if (v > 15) return false;
        a.ssid = static_cast<uint8_t>(v);
    }
    out = a;
    return true;
}

bool validCall(const char* text) {
    Addr a;
    if (!parseCall(text, a)) return false;
    const size_t n = strlen(a.call);
    if (n < 3) return false;
    bool digit = false, letter = false;
    for (size_t i = 0; i < n; ++i) {
        if (a.call[i] >= '0' && a.call[i] <= '9') digit = true;
        else letter = true;
    }
    return digit && letter;
}

void formatCall(const Addr& a, char* out, size_t n) {
    if (!out || n == 0) return;
    size_t at = 0;
    for (size_t i = 0; a.call[i] && i < 6 && at + 1 < n; ++i) out[at++] = a.call[i];
    if (a.ssid && at + 4 <= n) {
        out[at++] = '-';
        if (a.ssid >= 10) out[at++] = '1';
        out[at++] = static_cast<char>('0' + a.ssid % 10);
    }
    out[at] = 0;
}

bool sameBase(const Addr& a, const Addr& b) {
    return strncmp(a.call, b.call, sizeof(a.call)) == 0;
}

bool sameStation(const Addr& a, const Addr& b) {
    return a.ssid == b.ssid && sameBase(a, b);
}

const char* reasonText(Reason r) {
    switch (r) {
    case Reason::RemoteDisc: return "they disconnected";
    case Reason::RemoteDm:   return "they dropped the link";
    case Reason::Retries:    return "no answer";
    case Reason::Local:      return "closed";
    case Reason::Refused:    return "refused";
    case Reason::Frmr:       return "link error";
    default:                 return "";
    }
}

// ===========================================================================
// Frames
// ===========================================================================
namespace {

// One address field: six characters shifted left, then the SSID byte
// (bit 7 the C or H bit, bits 6-5 reserved and sent as 1, bits 4-1 the
// SSID, bit 0 "this is the last address").
void putAddr(uint8_t* o, const Addr& a, bool bit7, bool last) {
    size_t i = 0;
    for (; i < 6 && a.call[i]; ++i) o[i] = static_cast<uint8_t>(a.call[i] << 1);
    for (; i < 6; ++i) o[i] = static_cast<uint8_t>(' ' << 1);
    o[6] = static_cast<uint8_t>(0x60 | ((a.ssid & 0x0F) << 1) | (bit7 ? 0x80 : 0) | (last ? 1 : 0));
}

// getAddr: false for a character that is not A-Z, 0-9 or a trailing space,
// a low bit set inside the call (an early end), or an empty call.
bool getAddr(const uint8_t* b, Addr& a) {
    bool ended = false;
    size_t n = 0;
    for (size_t i = 0; i < 6; ++i) {
        if (b[i] & 1) return false;
        const char c = static_cast<char>(b[i] >> 1);
        if (c == ' ') { ended = true; continue; }
        if (ended || !callChar(c)) return false;   // a space inside the call
        a.call[n++] = c;
    }
    if (n == 0) return false;
    a.call[n] = 0;
    a.ssid = static_cast<uint8_t>((b[6] >> 1) & 0x0F);
    return true;
}

} // namespace

bool decode(const uint8_t* b, size_t n, Frame& f) {
    f = Frame();
    if (!b) return false;
    size_t at = 0;
    uint8_t count = 0;
    bool last = false;
    bool destC = false, srcC = false;
    while (!last) {
        if (at + kAddrLen > n) return false;
        if (count >= 2 + kMaxDigis) return false;
        const uint8_t* a = b + at;
        last = (a[6] & 1) != 0;
        if (count == 0) {
            if (!getAddr(a, f.dest)) return false;
            destC = (a[6] & 0x80) != 0;
        } else if (count == 1) {
            if (!getAddr(a, f.src)) return false;
            srcC = (a[6] & 0x80) != 0;
        } else {
            if (!getAddr(a, f.digi[count - 2])) return false;
            f.repeated[count - 2] = (a[6] & 0x80) != 0;
        }
        at += kAddrLen;
        ++count;
    }
    if (count < 2) return false;
    f.ndigi = static_cast<uint8_t>(count - 2);
    // AX.25 2.0: a command has the destination's C bit set and the source's
    // clear, a response the other way round. A frame with both alike comes
    // from a 1.x station; it is read as a command, as the Linux stack does.
    f.command = !( !destC && srcC );
    f.legacy  = destC == srcC;
    if (at >= n) return false;                 // no control field
    f.ctl = b[at++];
    if (f.hasPid()) {
        if (at >= n) return false;
        f.pid = b[at++];
    }
    f.info = b + at;
    f.infoLen = static_cast<uint16_t>(n - at);
    if (f.infoLen > 256) return false;         // past N1: not ours to read
    return true;
}

size_t encode(const Frame& f, uint8_t* out, size_t cap) {
    if (f.ndigi > kMaxDigis) return 0;
    const size_t need = kAddrLen * (2u + f.ndigi) + 1 + (f.hasPid() ? 1 : 0) + f.infoLen;
    if (need > cap) return 0;
    size_t at = 0;
    putAddr(out + at, f.dest, f.command, false);              at += kAddrLen;
    putAddr(out + at, f.src, !f.command, f.ndigi == 0);       at += kAddrLen;
    for (uint8_t i = 0; i < f.ndigi; ++i) {
        putAddr(out + at, f.digi[i], f.repeated[i], i + 1 == f.ndigi);
        at += kAddrLen;
    }
    out[at++] = f.ctl;
    if (f.hasPid()) out[at++] = f.pid;
    if (f.infoLen) memcpy(out + at, f.info, f.infoLen);
    at += f.infoLen;
    return at;
}

// ===========================================================================
// The engine
// ===========================================================================
void Engine::begin(const Config& cfg, const Hooks& h, Conn* conns, uint8_t count,
                   uint8_t* rings, uint16_t ringCap) {
    cfg_ = cfg;
    if (cfg_.k < 1) cfg_.k = 1;
    if (cfg_.k > 7) cfg_.k = 7;
    if (cfg_.paclen < 1) cfg_.paclen = 1;
    if (cfg_.paclen > 256) cfg_.paclen = 256;
    if (cfg_.n2 < 1) cfg_.n2 = 1;
    h_ = h;
    conns_ = conns;
    count_ = count;
    bad_ = 0;
    for (uint8_t i = 0; i < count_; ++i) {
        conns_[i] = Conn();
        conns_[i].ring = rings + static_cast<size_t>(i) * ringCap;
        conns_[i].cap = ringCap;
    }
}

uint8_t Engine::find(const Addr& remote) const {
    for (uint8_t i = 0; i < count_; ++i)
        if (conns_[i].state != State::Disconnected && sameStation(conns_[i].remote, remote))
            return i;
    return 0xFF;
}

void Engine::clearConn(Conn& c) {
    uint8_t* ring = c.ring;
    const uint16_t cap = c.cap;
    c = Conn();
    c.ring = ring;
    c.cap = cap;
}

void Engine::drop(Conn& c, uint8_t i, Reason r) {
    c.t1On = c.t2On = c.t3On = false;
    c.state = State::Disconnected;
    c.why = r;
    // The owner hears it while remote() still names the station.
    if (h_.event) h_.event(h_.ctx, i, Event::Disconnected, r);
    clearConn(c);
}

uint32_t Engine::t1For(const Conn& c) const {
    // Every digipeater both ways adds a hop, as the spec's 2 x digis + 1;
    // each retry doubles it, to the ceiling.
    uint64_t t = static_cast<uint64_t>(cfg_.t1Ms) * (2u * c.npath + 1u);
    const uint8_t shift = c.rc > 6 ? 6 : c.rc;
    t <<= shift;
    if (t > cfg_.t1MaxMs) t = cfg_.t1MaxMs;
    if (cfg_.airUs) {
        // What has to leave the transmitter before an answer can come: the
        // unacknowledged bytes of every link, and about 20 more a frame for
        // the header, FCS and flags. Each digipeater sends it all again.
        uint32_t bytes = 0;
        for (uint8_t i = 0; i < count_; ++i)
            bytes += conns_[i].sent + 20u * ((conns_[i].vs - conns_[i].va) & 7u);
        t += static_cast<uint64_t>(bytes) * cfg_.airUs / 1000u * (c.npath + 1u);
    }
    return static_cast<uint32_t>(t);
}

void Engine::startT1(Conn& c, uint32_t now) {
    c.t1On = true;
    c.t1At = now;
    c.t1Len = t1For(c);
}

void Engine::fill(Frame& f, const Conn& c, bool command) const {
    f = Frame();
    f.dest = c.remote;
    f.src = cfg_.me;
    f.ndigi = c.npath;
    for (uint8_t j = 0; j < c.npath; ++j) f.digi[j] = c.path[j];
    f.command = command;
}

void Engine::sendS(Conn& c, uint8_t type, bool command, bool pf) {
    Frame f;
    fill(f, c, command);
    f.ctl = static_cast<uint8_t>((c.vr << 5) | (pf ? C_PF : 0) | type);
    const size_t n = encode(f, scratch_, sizeof(scratch_));
    if (n && h_.send) { h_.send(h_.ctx, scratch_, n); ++c.framesOut; }
    if (type == C_RR || type == C_RNR || type == C_REJ) { c.ackPending = false; c.t2On = false; }
}

void Engine::sendU(Conn& c, uint8_t type, bool command, bool pf) {
    Frame f;
    fill(f, c, command);
    f.ctl = static_cast<uint8_t>(type | (pf ? C_PF : 0));
    const size_t n = encode(f, scratch_, sizeof(scratch_));
    if (n && h_.send) { h_.send(h_.ctx, scratch_, n); ++c.framesOut; }
}

// sendUTo: a response to a station we hold no connection with (DM to a
// stray SABM), back along the path its frame came by.
void Engine::sendUTo(const Frame& in, uint8_t type, bool pf) {
    Frame f;
    f.dest = in.src;
    f.src = cfg_.me;
    f.ndigi = in.ndigi;
    for (uint8_t j = 0; j < in.ndigi; ++j) f.digi[j] = in.digi[in.ndigi - 1 - j];
    f.command = false;
    f.ctl = static_cast<uint8_t>(type | (pf ? C_PF : 0));
    const size_t n = encode(f, scratch_, sizeof(scratch_));
    if (n && h_.send) h_.send(h_.ctx, scratch_, n);
}

void Engine::sendI(Conn& c, uint8_t ns, uint16_t off, uint16_t len) {
    Frame f;
    fill(f, c, true);
    f.ctl = static_cast<uint8_t>((c.vr << 5) | (ns << 1));
    f.pid = PID_NONE;
    // The ring may wrap inside this frame: copy it straight in after the
    // header, in at most two pieces, with no second buffer.
    f.info = nullptr;
    f.infoLen = 0;
    size_t hdr = encode(f, scratch_, sizeof(scratch_));
    if (!hdr || hdr + len > sizeof(scratch_)) return;
    const uint16_t first = static_cast<uint16_t>(c.cap - off < len ? c.cap - off : len);
    memcpy(scratch_ + hdr, c.ring + off, first);
    if (first < len) memcpy(scratch_ + hdr + first, c.ring, len - first);
    if (h_.send) { h_.send(h_.ctx, scratch_, hdr + len); ++c.framesOut; }
    c.ackPending = false;
    c.t2On = false;
}

void Engine::enquiry(Conn& c, uint32_t now) {
    sendS(c, c.ownBusy ? C_RNR : C_RR, true, true);
    startT1(c, now);
}

void Engine::establish(Conn& c, uint32_t now) {
    c.peerBusy = c.ownBusy = c.rejSent = c.ackPending = false;
    c.t2On = c.t3On = false;
    c.rc = 0;
    c.relink = (c.state == State::Connected || c.state == State::TimerRecovery);
    // Whatever was unacknowledged is sent again from the start once the
    // link is back: the far end kept none of it. Sequence numbers restart,
    // so the old cuts mean nothing and the bytes are cut afresh.
    c.sent = 0;
    c.cut = 0;
    c.cutBytes = 0;
    c.vs = c.va = c.vr = 0;
    c.state = State::AwaitingConnection;
    sendU(c, C_SABM, true, true);
    startT1(c, now);
}

bool Engine::nrValid(const Conn& c, uint8_t nr) const {
    return static_cast<uint8_t>((nr - c.va) & 7) <= static_cast<uint8_t>((c.vs - c.va) & 7);
}

bool Engine::ackUpTo(Conn& c, uint8_t nr) {
    if (!nrValid(c, nr)) return false;
    while (c.va != nr) {
        const uint16_t len = c.frameLen[c.va];
        c.head = static_cast<uint16_t>((c.head + len) % c.cap);
        c.held = static_cast<uint16_t>(c.held - len);
        c.sent = static_cast<uint16_t>(c.sent - len);
        c.cutBytes = static_cast<uint16_t>(c.cutBytes - len);
        if (c.cut) --c.cut;
        c.frameLen[c.va] = 0;
        c.va = static_cast<uint8_t>((c.va + 1) & 7);
        c.rc = 0;      // something got through: the backoff starts again
    }
    return true;
}

// checkAcked: the SDL's "check I frames acknowledged", in Connected.
void Engine::checkAcked(Conn& c, uint8_t nr, uint32_t now) {
    if (c.peerBusy) {
        ackUpTo(c, nr);
        if (!c.t1On) startT1(c, now);         // poll the busy station
        return;
    }
    if (nr == c.vs) {
        ackUpTo(c, nr);
        c.t1On = false;
        startT3(c, now);
    } else if (nr != c.va) {
        ackUpTo(c, nr);
        startT1(c, now);
    }
}

void Engine::receive(const uint8_t* b, size_t n, uint32_t now) {
    Frame f;
    if (!decode(b, n, f)) { ++bad_; return; }
    if (!sameStation(f.dest, cfg_.me)) return;        // somebody else's
    if (!f.arrived()) return;                         // still on its way
    const uint8_t i = find(f.src);
    if (i == 0xFF) { onDisconnected(f, now); return; }
    ++conns_[i].framesIn;
    dispatch(conns_[i], i, f, now);
    pump(conns_[i], now);
}

// takePath: the way back to a station is the way its SABM came. Taken again
// from every SABM: a caller who could not get through direct and tries by a
// digipeater must not be answered on the path that did not work.
namespace {
void takePath(Conn& c, const Frame& f) {
    c.npath = f.ndigi;
    for (uint8_t j = 0; j < f.ndigi; ++j) c.path[j] = f.digi[f.ndigi - 1 - j];
}

// Whether a UA, DM or FRMR may be read as the response it is. A 1.x station
// (a TNC-2 with AX25L2V2 off) sends both C bits alike, and the frame can be
// nothing else.
bool response(const Frame& f) { return !f.command || f.legacy; }
} // namespace

// restart: the sequence numbers from nought and no timer but T3, after a
// SABM either way. What the far end had not acknowledged stays in the ring
// and is cut afresh.
void Engine::restart(Conn& c, const Frame& f, uint32_t now) {
    takePath(c, f);
    c.peerBusy = c.ownBusy = c.rejSent = c.ackPending = false;
    c.vs = c.va = c.vr = 0;
    c.sent = 0;
    c.cut = 0;
    c.cutBytes = 0;
    for (auto& l : c.frameLen) l = 0;
    c.rc = 0;
    c.t1On = c.t2On = false;
    c.state = State::Connected;
    startT3(c, now);
}

void Engine::onDisconnected(const Frame& f, uint32_t now) {
    if (f.kind() == Kind::U) {
        const uint8_t t = f.type();
        if (t == C_SABM && f.command) {
            bool ok = cfg_.accept;
            uint8_t slot = 0xFF;
            for (uint8_t j = 0; j < count_; ++j)
                if (conns_[j].state == State::Disconnected) { slot = j; break; }
            if (slot == 0xFF) ok = false;
            if (ok && h_.admit && !h_.admit(h_.ctx, f.src)) ok = false;
            if (!ok) { sendUTo(f, C_DM, f.pf()); return; }
            Conn& c = conns_[slot];
            clearConn(c);
            c.remote = f.src;
            takePath(c, f);
            c.incoming = true;
            c.state = State::Connected;
            ++c.framesIn;
            sendU(c, C_UA, false, f.pf());
            startT3(c, now);
            if (h_.event) h_.event(h_.ctx, slot, Event::Connected, Reason::None);
            return;
        }
        // SABME (AX.25 2.2, modulo 128): DM, which a 2.2 station such as
        // Direwolf takes as "this one is 2.0" and tries again with SABM.
        if ((t == C_SABME || t == C_DISC) && f.command) { sendUTo(f, C_DM, f.pf()); return; }
        if (t == C_UI) return;                      // nothing listens to unproto yet
        if (f.command && f.pf()) sendUTo(f, C_DM, true);
        return;
    }
    // An I or S frame with no link: a command that polls gets DM, so the
    // other end stops trying; anything else is forgotten.
    if (f.command && f.pf()) sendUTo(f, C_DM, true);
}

void Engine::dispatch(Conn& c, uint8_t i, const Frame& f, uint32_t now) {
    // SABME on a link we still hold: a 2.2 station that has lost it and is
    // calling again. DM sends it back to SABM, as in onDisconnected, and the
    // SABM is what resets the link. Unanswered, it tries SABME for a minute.
    if (f.kind() == Kind::U && f.type() == C_SABME && f.command) {
        sendUTo(f, C_DM, f.pf());
        return;
    }
    switch (c.state) {
    case State::AwaitingConnection:
        if (f.kind() == Kind::U) {
            const uint8_t t = f.type();
            if (t == C_UA && response(f) && f.pf()) {
                c.t1On = false;
                c.vs = c.va = c.vr = 0;
                c.rc = 0;
                c.state = State::Connected;
                startT3(c, now);
                const bool was = c.relink;
                c.relink = false;
                if (h_.event) h_.event(h_.ctx, i, was ? Event::Reset : Event::Connected, Reason::None);
            } else if (t == C_DM && response(f) && f.pf()) {
                drop(c, i, c.relink ? Reason::Frmr : Reason::Refused);
            } else if (t == C_SABM && f.command) {
                // Both ends asked at once. Answer theirs and take the link.
                restart(c, f, now);
                sendU(c, C_UA, false, f.pf());
                const bool was = c.relink;
                c.relink = false;
                if (h_.event) h_.event(h_.ctx, i, was ? Event::Reset : Event::Connected, Reason::None);
            } else if (t == C_DISC && f.command) {
                // Re-establishing a link they are leaving: let them go. Only
                // answered DM, our next SABM connected them again.
                if (c.relink) { sendU(c, C_UA, false, f.pf()); drop(c, i, Reason::RemoteDisc); return; }
                sendU(c, C_DM, false, f.pf());
            }
        }
        return;   // I and S frames before the UA are discarded

    case State::AwaitingRelease:
        if (f.kind() == Kind::U) {
            const uint8_t t = f.type();
            if ((t == C_UA || t == C_DM) && response(f) && f.pf()) { drop(c, i, Reason::Local); return; }
            // They have no link either, so there is nothing left to release:
            // DM, and the line is free. Held until N2, a caller whose radio
            // had dropped out was refused for minutes.
            if (t == C_SABM && f.command) { sendUTo(f, C_DM, f.pf()); drop(c, i, Reason::Local); return; }
            if (t == C_DISC && f.command) { sendU(c, C_UA, false, f.pf()); return; }
            return;
        }
        if (f.command && f.pf()) sendU(c, C_DM, false, true);
        return;

    case State::Connected:
    case State::TimerRecovery:
        if (f.kind() == Kind::U) onUFrame(c, i, f, now);
        else if (f.kind() == Kind::S) onSFrame(c, i, f, now);
        else onIFrame(c, i, f, now);
        return;

    default:
        return;
    }
}

void Engine::onUFrame(Conn& c, uint8_t i, const Frame& f, uint32_t now) {
    const uint8_t t = f.type();
    if (t == C_SABM && f.command) {
        // The far end reset the link. The SDL discards the I queue; this
        // keeps the bytes and sends them again from the oldest
        // unacknowledged one, because the caller's screen is in there and a
        // reset on a noisy channel is far more common than a deliberate one.
        restart(c, f, now);
        sendU(c, C_UA, false, f.pf());
        if (h_.event) h_.event(h_.ctx, i, Event::Reset, Reason::None);
        return;
    }
    if (t == C_DISC && f.command) {
        sendU(c, C_UA, false, f.pf());
        drop(c, i, Reason::RemoteDisc);
        return;
    }
    if (t == C_DM && response(f)) { drop(c, i, Reason::RemoteDm); return; }
    if (t == C_FRMR && response(f)) { establish(c, now); return; }
    // UA unexpected here, UI, XID, TEST: nothing to do. The SDL would
    // re-establish on a stray UA; a duplicate UA from a slow digipeater is
    // the usual cause, and tearing the link down for it loses the caller.
}

void Engine::onSFrame(Conn& c, uint8_t i, const Frame& f, uint32_t now) {
    if (f.infoLen) return;                    // an S frame carries nothing
    const uint8_t t = f.type();
    if (t != C_RR && t != C_RNR && t != C_REJ && t != C_SREJ) return;
    c.peerBusy = (t == C_RNR);
    const uint8_t nr = f.nr();
    // An enquiry: answer it whatever state, with our own readiness. Not a
    // 1.x station's, which has no enquiry: its RR with the bit set is the
    // answer to ours, and answering that would go round for ever.
    if (f.command && f.pf() && !f.legacy) sendS(c, c.ownBusy ? C_RNR : C_RR, false, true);
    if (!nrValid(c, nr)) { ++c.nrErrors; return; }     // ax25.h: dropped, not reset

    if (c.state == State::Connected) {
        if (t == C_REJ || t == C_SREJ) {
            // SREJ is 2.2's selective reject; a 2.0 link has none, so it is
            // read as REJ: go back to N(R) and send from there.
            ackUpTo(c, nr);
            c.t1On = false;
            startT3(c, now);
            c.vs = c.va;
            c.sent = 0;
        } else {
            checkAcked(c, nr, now);
        }
        return;
    }

    // Timer recovery: only an answer to our poll (a response with F set)
    // takes the link back to Connected.
    if (response(f) && f.pf()) {
        c.t1On = false;
        ackUpTo(c, nr);
        c.rc = 0;
        c.state = State::Connected;
        if (c.vs == c.va) {
            startT3(c, now);
        } else {
            c.vs = c.va;          // send again what they did not have
            c.sent = 0;
        }
        return;
    }
    ackUpTo(c, nr);
}

void Engine::onIFrame(Conn& c, uint8_t i, const Frame& f, uint32_t now) {
    if (!f.command) return;                   // an I frame is always a command
    const uint8_t nr = f.nr();
    if (!nrValid(c, nr)) { ++c.nrErrors; return; }     // ax25.h: dropped, not reset
    if (c.state == State::Connected) checkAcked(c, nr, now);
    else ackUpTo(c, nr);

    if (c.ownBusy) {
        // Not taken; they will send it again once we say RR.
        if (f.pf()) sendS(c, C_RNR, false, true);
        return;
    }
    if (f.ns() == c.vr) {
        const size_t room = h_.room ? h_.room(h_.ctx, i) : 0;
        if (room < f.infoLen) {
            c.ownBusy = true;
            c.refused = f.infoLen;
            sendS(c, C_RNR, false, f.pf());
            return;
        }
        if (f.infoLen && h_.data) h_.data(h_.ctx, i, f.info, f.infoLen);
        c.vr = static_cast<uint8_t>((c.vr + 1) & 7);
        c.rejSent = false;
        if (f.pf()) {
            sendS(c, C_RR, false, true);
        } else if (!c.ackPending) {
            // Hold the acknowledgement a moment: the caller's screen is
            // usually about to answer, and an I frame carries N(R) for free.
            c.ackPending = true;
            c.t2On = true;
            c.t2At = now;
        }
        return;
    }
    // Out of sequence: one REJ per gap, then quiet until the gap closes.
    if (c.rejSent) {
        if (f.pf()) sendS(c, C_RR, false, true);
        return;
    }
    c.rejSent = true;
    sendS(c, C_REJ, false, f.pf());
}

void Engine::pump(Conn& c, uint32_t now) {
    if (c.state != State::Connected) return;
    if (!c.peerBusy) {
        bool cut = false;
        for (;;) {
            const uint8_t ahead = static_cast<uint8_t>((c.vs - c.va) & 7);
            if (ahead >= cfg_.k) break;
            uint16_t len;
            if (ahead < c.cut) {
                len = c.frameLen[c.vs];               // a resend: the same bytes
                ++c.resent;
            } else if (c.cutBytes < c.held && c.cut < 7) {
                len = static_cast<uint16_t>(c.held - c.cutBytes);
                // A short frame waits gatherMs for the rest of what is being
                // written; the bytes are never held back from a full frame.
                if (len < cfg_.paclen && cfg_.gatherMs &&
                    (c.fresh || plat::since(now, c.wroteAt) < cfg_.gatherMs) && !c.closing)
                    break;
                if (len > cfg_.paclen) len = cfg_.paclen;
                c.frameLen[c.vs] = len;
                ++c.cut;
                c.cutBytes = static_cast<uint16_t>(c.cutBytes + len);
            } else {
                break;
            }
            const uint16_t off = static_cast<uint16_t>((c.head + c.sent) % c.cap);
            sendI(c, c.vs, off, len);
            c.vs = static_cast<uint8_t>((c.vs + 1) & 7);
            c.sent = static_cast<uint16_t>(c.sent + len);
            if (!c.t1On) { c.t3On = false; startT1(c, now); }
            cut = true;
        }
        if (cut && c.t1On) c.t1Len = t1For(c);    // the whole burst, not its first frame
    } else if ((c.vs != c.va || c.sent < c.held) && !c.t1On) {
        startT1(c, now);                      // keep asking the busy station
    }
    if (c.closing && c.held == 0 && c.vs == c.va) {
        c.closing = false;
        c.t3On = c.t2On = false;
        c.rc = 0;
        c.state = State::AwaitingRelease;
        sendU(c, C_DISC, true, true);
        startT1(c, now);
    }
}

void Engine::poll(uint32_t now) {
    for (uint8_t i = 0; i < count_; ++i) {
        Conn& c = conns_[i];
        if (c.state == State::Disconnected) continue;
        if (c.fresh) { c.fresh = false; c.wroteAt = now; }
        if (c.closing) {
            if (c.held != c.closeHeld) { c.closeHeld = c.held; c.closeAt = now; }
            else if (plat::since(now, c.closeAt) >= cfg_.closeMs) {
                // It has had its two minutes. One more DISC after a first T1,
                // one T1 at the ceiling, and the line is free: ten tries
                // would hold it another eight minutes for a station that
                // has gone.
                disconnect(i, now, true);
                c.rc = static_cast<uint8_t>(cfg_.n2 - 1);
                continue;
            }
        }

        // Room again after RNR: say so.
        if (c.ownBusy && h_.room && h_.room(h_.ctx, i) >= (c.refused ? c.refused : 1)) {
            c.ownBusy = false;
            c.refused = 0;
            sendS(c, C_RR, false, false);
        }

        if (c.t1On && plat::since(now, c.t1At) >= c.t1Len) {
            c.t1On = false;
            switch (c.state) {
            case State::Connected:
                c.rc = 1;
                c.state = State::TimerRecovery;
                enquiry(c, now);
                break;
            case State::TimerRecovery:
                if (c.rc >= cfg_.n2) {
                    sendU(c, C_DM, false, false);
                    drop(c, i, Reason::Retries);
                    continue;
                }
                ++c.rc;
                enquiry(c, now);
                break;
            case State::AwaitingConnection:
                if (c.rc >= cfg_.n2) { drop(c, i, c.relink ? Reason::Frmr : Reason::Retries); continue; }
                ++c.rc;
                sendU(c, C_SABM, true, true);
                startT1(c, now);
                break;
            case State::AwaitingRelease:
                if (c.rc >= cfg_.n2) { drop(c, i, Reason::Local); continue; }
                ++c.rc;
                sendU(c, C_DISC, true, true);
                startT1(c, now);
                break;
            default:
                break;
            }
        }
        if (c.state == State::Connected && c.t3On && plat::since(now, c.t3At) >= cfg_.t3Ms) {
            c.t3On = false;
            c.rc = 0;
            c.state = State::TimerRecovery;
            enquiry(c, now);
        }
        pump(c, now);
        if (c.ackPending && c.t2On && plat::since(now, c.t2At) >= cfg_.t2Ms)
            sendS(c, c.ownBusy ? C_RNR : C_RR, false, false);
    }
}

size_t Engine::write(uint8_t i, const uint8_t* b, size_t n) {
    if (i >= count_) return 0;
    Conn& c = conns_[i];
    if (c.state == State::Disconnected || c.state == State::AwaitingRelease || c.closing) return 0;
    const size_t room = static_cast<size_t>(c.cap - c.held);
    if (n > room) n = room;
    const bool started = c.cutBytes == c.held;   // nothing uncut: these start the wait
    for (size_t j = 0; j < n; ++j) {
        c.ring[(c.head + c.held) % c.cap] = b[j];
        ++c.held;
    }
    if (n && started) c.fresh = true;
    return n;
}

size_t Engine::txRoom(uint8_t i) const {
    if (i >= count_) return 0;
    const Conn& c = conns_[i];
    if (c.state == State::Disconnected || c.state == State::AwaitingRelease || c.closing) return 0;
    return static_cast<size_t>(c.cap - c.held);
}

size_t Engine::txHeld(uint8_t i) const {
    return i < count_ ? conns_[i].held : 0;
}

uint8_t Engine::connect(const Addr& remote, const Addr* path, uint8_t npath, uint32_t now) {
    if (find(remote) != 0xFF) return 0xFF;
    if (npath > kMaxDigis) return 0xFF;
    for (uint8_t i = 0; i < count_; ++i) {
        Conn& c = conns_[i];
        if (c.state != State::Disconnected) continue;
        clearConn(c);
        c.remote = remote;
        c.npath = npath;
        for (uint8_t j = 0; j < npath; ++j) c.path[j] = path[j];
        c.incoming = false;
        establish(c, now);
        c.relink = false;
        return i;
    }
    return 0xFF;
}

void Engine::disconnect(uint8_t i, uint32_t now, bool immediate) {
    if (i >= count_) return;
    Conn& c = conns_[i];
    switch (c.state) {
    case State::Disconnected:
    case State::AwaitingRelease:
        return;
    case State::AwaitingConnection:
        drop(c, i, Reason::Local);
        return;
    default:
        break;
    }
    if (immediate || c.held == 0) {
        c.held = c.sent = c.cutBytes = 0;
        c.cut = 0;
        c.vs = c.va;
        c.closing = false;
        c.t2On = c.t3On = false;
        c.rc = 0;
        c.state = State::AwaitingRelease;
        sendU(c, C_DISC, true, true);
        startT1(c, now);
        return;
    }
    if (!c.closing) { c.closeHeld = c.held; c.closeAt = now; }
    c.closing = true;
    pump(c, now);
}

void Engine::sendUi(const Addr& dest, const Addr* path, uint8_t npath,
                    const uint8_t* b, size_t n) {
    if (npath > kMaxDigis || n > 256) return;
    Frame f;
    f.dest = dest;
    f.src = cfg_.me;
    f.ndigi = npath;
    for (uint8_t j = 0; j < npath; ++j) f.digi[j] = path[j];
    f.command = true;
    f.ctl = C_UI;
    f.pid = PID_NONE;
    f.info = b;
    f.infoLen = static_cast<uint16_t>(n);
    const size_t len = encode(f, scratch_, sizeof(scratch_));
    if (len && h_.send) h_.send(h_.ctx, scratch_, len);
}

} // namespace ax25
