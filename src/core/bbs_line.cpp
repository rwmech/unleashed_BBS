/*
 * ===========================================================================
 *  µnleashed BBS
 *  Electronic freedom on a microcontroller.
 * ===========================================================================
 *
 * File:         src/core/bbs_line.cpp
 * Module:       Core / stream caller lines (1.3.0)
 *
 * Purpose:      The core's half of line.h: a caller whose bytes a producer
 *               on the loop hands over (the serial caller line, a ham radio
 *               callsign) rather than a socket. Opening one on a free node,
 *               the reserved nodes telnet and SSH leave alone, input pushed
 *               or pulled into the path a socket's bytes take, and the two
 *               ways a call ends. Output is sessSend's (bbs.cpp).
 *
 * Libraries:    none
 * Targets:      ESP32 / ESP32-S3 (ESP-IDF 5.3.1) and the Linux host build
 * See also:     src/core/line.h, src/core/bbs.h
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

#include "bbs.h"
#include "line.h"
#include "../platform/platform.h"

#include <cstdio>
#include <cstring>

static_assert(BBS_MAX_NODES < 16, "a stream line's node mask is a bit per node in 16");

// ---------------------------------------------------------------------------
// lineReserve: a node kept for a stream line. Only caller nodes: the sysop
// node and the busy line are never a stream line's to keep.
// ---------------------------------------------------------------------------
void Bbs::lineReserve(uint8_t node, bool on, cline::Kind who) {
    if (node < 1 || node > BBS_MAX_NODES) return;
    const uint16_t bit = static_cast<uint16_t>(1u << node);
    uint16_t& mine = who == cline::Kind::Rf ? keptRf_ : keptSerial_;
    mine = static_cast<uint16_t>(on ? (mine | bit) : (mine & ~bit));
    // One mask for both let either let go of a node the other still kept.
    reserved_ = static_cast<uint16_t>(keptRf_ | keptSerial_);
}

uint16_t Bbs::lineKept(cline::Kind who) const {
    return who == cline::Kind::Rf ? keptSerial_ : keptRf_;
}

// ---------------------------------------------------------------------------
// freeNode: telnet and SSH (stream false) take the first free node no
// stream line keeps; a stream line takes any free one (DROP from a sysop
// on the serial line).
// ---------------------------------------------------------------------------
Session* Bbs::freeNode(const cline::Line* stream) {
    if (stream) {
        for (auto& s : nodes_) if (s.st == SState::Free && (stream->nodes & (1u << s.id))) return &s;
    }
    for (auto& s : nodes_) {
        if (s.st != SState::Free) continue;
        if (reserved_ & (1u << s.id)) continue;
        return &s;
    }
    return nullptr;
}

// ---------------------------------------------------------------------------
// lineSession: the session a Line is on, checked both ways, since a Line
// only names a node and the node could have moved on.
// ---------------------------------------------------------------------------
Session* Bbs::lineSession(const cline::Line& l) {
    if (!l.open()) return nullptr;
    Session* s = nullptr;
    if (l.node == 0)                          s = &sysop_;
    else if (l.node <= BBS_MAX_NODES)         s = &nodes_[l.node - 1];
    if (!s || s->line != &l || s->st == SState::Free) return nullptr;
    return s;
}

// ---------------------------------------------------------------------------
// lineOpen: a call begins. The checks acceptAll makes for a socket, in the
// same order, except a ban (a stream line has no address to ban) and the
// busy line (a stream line's far end hears "busy" in its own terms, from
// the producer, rather than a node's countdown it cannot leave).
// ---------------------------------------------------------------------------
Session* Bbs::lineOpen(cline::Line& l, uint16_t nodes, uint32_t now, const char** why) {
    const char* no = nullptr;
    Session* slot = nullptr;
    if (!l.ops || !l.ops->write || !l.ops->ended) no = "no line";
    else if (l.open())                            no = "already on";
    else if (shutDone_)                           no = "shut down";
    else if (backup_.restoring())                 no = "restoring";
    else {
        for (auto& s : nodes_) {
            if (s.st == SState::Free && (nodes & (1u << s.id))) { slot = &s; break; }
        }
        if (!slot) no = "busy";
    }
    if (why) *why = no;
    if (!slot) {
        if (no && l.ops) plat::log("bbs: %s line %s refused (%s)", cline::kindName(l.kind), l.name, no);
        return nullptr;
    }

    char name[16];
    snprintf(name, sizeof(name), "%s", l.name[0] ? l.name : cline::kindName(l.kind));
    openSession(*slot, -1, name, 0, Role::Caller, now);
    slot->line = &l;
    l.drop  = nullptr;
    l.nodes = nodes;
    l.node  = slot->id;
    l.call = slot->call;
    // F_ASCII: the login starts on the next pass, with no probe sent.
    if (l.flags & cline::F_ASCII) slot->det.preset(TermType::Ascii, Charset::Ascii, l.cols, l.rows);
    return slot;
}

// ---------------------------------------------------------------------------
// takeInput: what a socket read does once recv has the bytes, for a stream:
// the lights, the counters, and the session's input buffer. The next pass
// handles it (the tick's held-input branch), so a producer pushing from its
// own tick never has the shell run inside it.
// ---------------------------------------------------------------------------
namespace {
void takeInput(Session& s, const uint8_t* d, size_t n, uint32_t now) {
    memcpy(s.rxBuf, d, n);
    s.rxLen  = static_cast<uint8_t>(n);
    s.rxPos  = 0;
    s.lastRx = now;
    plat::activityPulse(now);
}
}   // namespace

size_t Bbs::linePush(cline::Line& l, const uint8_t* d, size_t n, uint32_t now) {
    Session* s = lineSession(l);
    if (!s || !n) return 0;
    // The rule select() is given a socket by: nothing held from before, and
    // room for what the input may draw (BBS_RX_ROOM).
    if (s->rxLen || s->tl.freeBytes() < BBS_RX_ROOM) return 0;
    if (n > BBS_RX_CHUNK) n = BBS_RX_CHUNK;
    takeInput(*s, d, n, now);
    rxSeen_  = static_cast<uint16_t>(rxSeen_ | (1u << s->id));   // for the lights
#if BBS_PANEL_BIG
    panelMoved_ = static_cast<uint16_t>(panelMoved_ | (1u << s->id));
#endif
    rxBytes_ += static_cast<uint32_t>(n);
    return n;
}

void Bbs::lineRead(Session& s, uint32_t now) {
    cline::Line* l = s.line;
    if (!l || !l->ops->read || s.rxLen) return;
    uint8_t data[BBS_RX_CHUNK];
    size_t m = l->ops->read(*l, data, sizeof(data));
    if (!m) return;
    if (m > sizeof(data)) m = sizeof(data);
    takeInput(s, data, m, now);
    rxSeen_  = static_cast<uint16_t>(rxSeen_ | (1u << s.id));
#if BBS_PANEL_BIG
    panelMoved_ = static_cast<uint16_t>(panelMoved_ | (1u << s.id));
#endif
    rxBytes_ += static_cast<uint32_t>(m);
    processInput(s, now);
}

// ---------------------------------------------------------------------------
// lineClose: the far end went. Detached first, so closeSession does not
// tell the producer what the producer has just told it.
// ---------------------------------------------------------------------------
void Bbs::lineClose(cline::Line& l, const char* why, uint32_t now) {
    Session* s = lineSession(l);
    l.node = 0xFF;
    l.call = 0;
    l.drop = nullptr;
    if (!s) return;
    s->line = nullptr;
    closeSession(*s, why && *why ? why : "remote", now);
}

// lineDrop: the producer's l.drop, at the core's pass. lineClose, then
// ended(), because the producer asked from somewhere it could not end the
// call itself (a stop()), and may be stopped by now: it still has to learn
// the call is over to let its pins and its modem go.
void Bbs::lineDrop(cline::Line& l, uint32_t now) {
    const char* why = l.drop;
    lineClose(l, why, now);
    if (l.ops && l.ops->ended) l.ops->ended(l, why);
}

void Bbs::lineHangup(cline::Line& l, const char* msg, uint32_t now) {
    Session* s = lineSession(l);
    if (!s || s->st == SState::Closing) return;
    hangup(*s, msg && *msg ? msg : "HANGUP", now);
}

// ---------------------------------------------------------------------------
// localCaller / lineKind
// ---------------------------------------------------------------------------
bool Bbs::localCaller(const Session& s) {
    if (s.line) return (s.line->flags & cline::F_LOCAL) != 0;
    return localAddr(s.ip);
}

cline::Kind Bbs::lineKind(const Session& s) {
    if (s.line) return s.line->kind;
#if BBS_HAS_SSH
    if (s.link) return cline::Kind::Ssh;
#endif
    return cline::Kind::Socket;
}
