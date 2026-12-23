/*
 * ===========================================================================
 *  µnleashed BBS
 *  Electronic freedom on a microcontroller.
 * ===========================================================================
 *
 * File:         host/test_ax25.cpp
 * Module:       Host test / KISS framing and the AX.25 data link
 *
 * Purpose:      The packet radio pieces with no TNC and no radio (1.3.0).
 *
 *               KISS: frames round-trip through every escape, a frame too
 *               long or with a bad escape is dropped whole and the next one
 *               is clean, bytes outside frames are ignored, and the custom
 *               init text parses as a sysop would type it.
 *
 *               AX.25: addresses against bytes worked by hand from the
 *               spec (not from the encoder, which would agree with itself),
 *               then two engines talking through a channel that loses,
 *               duplicates and reorders frames. Every byte sent one way must
 *               arrive exactly once and in order the other way, whatever
 *               the channel does; a receiver with no room must hold the
 *               sender off with RNR and lose nothing; a silent station must
 *               be given up after N2 tries; and the timers must work with
 *               the clock wrapping through zero.
 *
 *               tools/fake_tnc.py is the other half of this: an AX.25 peer
 *               written from the specification, sharing no code with this
 *               engine. Two copies of one engine agreeing proves the engine
 *               is consistent, not that it is AX.25.
 *
 * Libraries:    none
 * Targets:      the Linux host build only
 * See also:     src/core/ax25.h, src/core/kiss.h, tools/fake_tnc.py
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

#include "../src/core/ax25.h"
#include "../src/core/kiss.h"

#include <cstdio>
#include <cstdint>
#include <cstring>
#include <vector>
#include <string>
#include <deque>
#include <cstdlib>

namespace {

int g_pass = 0;
int g_fail = 0;

void check(const char* what, bool ok) {
    printf("  %s  %s\n", ok ? "PASS" : "FAIL", what);
    if (ok) ++g_pass; else ++g_fail;
}

// A small deterministic generator, so a failure repeats exactly.
// xorshift64*, taking the high bits: a plain xorshift32 read modulo 100
// fell into runs on a quiet link, where every send draws the same three
// numbers in the same order, and lost 40% of a stretch set to lose 17%.
struct Rng {
    uint64_t s;
    explicit Rng(uint32_t seed) : s(0x9E3779B97F4A7C15ull ^ seed) { if (!s) s = 1; next(); }
    uint32_t next() {
        s ^= s >> 12; s ^= s << 25; s ^= s >> 27;
        return static_cast<uint32_t>((s * 0x2545F4914F6CDD1Dull) >> 32);
    }
    bool chance(unsigned pct) { return (static_cast<uint64_t>(next()) * 100u >> 32) < pct; }
};

// ===========================================================================
// KISS
// ===========================================================================
void testKiss() {
    printf("KISS framing\n");
    // Data with both specials in it, and the specials' escapes.
    const uint8_t data[] = { 0x01, 0xC0, 0x02, 0xDB, 0xDC, 0xDD, 0x03 };
    uint8_t out[64];
    const size_t n = kiss::encode(0, kiss::CMD_DATA, data, sizeof(data), out, sizeof(out));
    // Worked by hand from the KISS paper: C0 00 01 DB DC 02 DB DD DC DD 03 C0
    const uint8_t want[] = { 0xC0, 0x00, 0x01, 0xDB, 0xDC, 0x02, 0xDB, 0xDD, 0xDC, 0xDD, 0x03, 0xC0 };
    check("encode escapes FEND and FESC as the paper says",
          n == sizeof(want) && memcmp(out, want, n) == 0);

    kiss::Decoder d;
    d.reset();
    bool got = false;
    for (size_t i = 0; i < n; ++i) got = d.push(out[i]);
    check("decode gives back the same bytes",
          got && d.len() == sizeof(data) && memcmp(d.data(), data, sizeof(data)) == 0 &&
          d.cmd() == kiss::CMD_DATA && d.port() == 0);

    // A port nibble.
    const size_t n2 = kiss::encode(3, kiss::CMD_TXDELAY, data, 1, out, sizeof(out));
    check("port 3 TXDELAY is command byte 0x31", n2 == 4 && out[1] == 0x31);

    // Garbage before the first FEND (a TNC's banner) is ignored; FEND FEND
    // is one boundary; an empty frame is not a frame.
    d.reset();
    const char* banner = "cmd:KISS ON\r";
    int frames = 0;
    for (const char* p = banner; *p; ++p) frames += d.push(static_cast<uint8_t>(*p));
    frames += d.push(0xC0);
    frames += d.push(0xC0);
    frames += d.push(0xC0);
    check("banner text and repeated FENDs make no frame", frames == 0);
    for (size_t i = 1; i < n2; ++i) frames += d.push(out[i]);  // the port 3 frame after them
    check("the frame after them is read whole", frames == 1 && d.len() == 1 && d.port() == 3 &&
          d.cmd() == kiss::CMD_TXDELAY);

    // A bad escape drops that frame only.
    d.reset();
    const uint8_t bad[] = { 0xC0, 0x00, 0x41, 0xDB, 0x41, 0x42, 0xC0,
                            0x00, 0x43, 0x44, 0xC0 };
    frames = 0;
    size_t lastLen = 0;
    for (uint8_t c : bad) if (d.push(c)) { ++frames; lastLen = d.len(); }
    check("a bad escape loses that frame, not the next", frames == 1 && lastLen == 2 &&
          d.data()[0] == 0x43 && d.errors() == 1);

    // A frame past kMaxFrame is dropped whole, never cut.
    d.reset();
    frames = 0;
    const uint32_t errs = d.errors();
    d.push(0xC0); d.push(0x00);
    for (size_t i = 0; i < kiss::kMaxFrame + 10; ++i) frames += d.push(0x41);
    frames += d.push(0xC0);
    check("an oversize frame is dropped, not truncated", frames == 0 && d.errors() == errs + 1);
    frames = 0;
    d.push(0x00); d.push(0x55);
    frames += d.push(0xC0);
    check("and the one after it is fine", frames == 1 && d.len() == 1 && d.data()[0] == 0x55);

    // The exit frame.
    check("exit is C0 FF C0", kiss::kExit[0] == 0xC0 && kiss::kExit[1] == 0xFF && kiss::kExit[2] == 0xC0);

    // The presets exist and end in a CR.
    uint8_t cnt = 0;
    const kiss::Step* st = kiss::initSteps(kiss::Model::Kantronics, cnt);
    bool crs = st && cnt >= 2;
    for (uint8_t i = 1; st && i < cnt; ++i) crs = crs && st[i].text[st[i].len - 1] == '\r';
    check("Kantronics preset: lines end in CR, INTFACE KISS then RESET",
          crs && memcmp(st[cnt - 2].text, "INTFACE KISS\r", 13) == 0 && memcmp(st[cnt - 1].text, "RESET\r", 6) == 0);
    bool xoff = false;
    for (uint8_t i = 0; st && i + 2 < cnt; ++i) xoff = xoff || !memcmp(st[i].text, "XFLOW OFF\r", 10);
    check("and XFLOW OFF before them", xoff);
    // What a KPC-3 Plus says on the way there.
    kiss::Ear ear;
    kiss::Said heard = kiss::Said::Nothing;
    auto hear = [&](const char* s) {
        heard = kiss::Said::Nothing;
        for (; *s; ++s) {
            const kiss::Said r = ear.push(static_cast<uint8_t>(*s));
            if (r != kiss::Said::Nothing) heard = r;
        }
        return heard;
    };
    check("the baud question is heard", hear("\r\nPRESS (*) TO SET BAUD RATE") == kiss::Said::Baud);
    check("the callsign question", hear("\r\nENTER YOUR CALLSIGN=>") == kiss::Said::Call);
    check("the prompt, split over two reads", hear("\r\ncm") == kiss::Said::Nothing && hear("d:") == kiss::Said::Prompt);
    check("and noise is nothing", hear("\x8f\x1c PRESS any CALL cmd ") == kiss::Said::Nothing);
    st = kiss::initSteps(kiss::Model::Tnc2, cnt);
    check("TNC-2 preset: KISS ON then RESTART",
          st && memcmp(st[cnt - 2].text, "KISS ON\r", 8) == 0 && memcmp(st[cnt - 1].text, "RESTART\r", 8) == 0);
    st = kiss::initSteps(kiss::Model::Kiss, cnt);
    check("already KISS sends nothing", cnt == 0);

    // Custom lines.
    char buf[80];
    kiss::Step steps[4];
    const uint8_t m = kiss::parseCustom("^C | KISS ON  |RESTART|  ", buf, sizeof(buf), steps, 4, 900);
    check("custom: three lines, Ctrl-C decoded, spaces trimmed",
          m == 3 && steps[0].len == 2 && steps[0].text[0] == 0x03 && steps[0].text[1] == '\r' &&
          steps[1].len == 8 && memcmp(steps[1].text, "KISS ON\r", 8) == 0 &&
          steps[2].len == 8 && steps[2].waitMs == 900);
    const uint8_t m2 = kiss::parseCustom("^^5", buf, sizeof(buf), steps, 4, 1);
    check("custom: ^^ is a caret", m2 == 1 && steps[0].len == 3 && steps[0].text[0] == '^');
    const uint8_t m3 = kiss::parseCustom("AAAAAAAAAAAAAAAAAAAA", buf, 8, steps, 4, 1);
    check("custom: a line past the buffer is not half made", m3 == 0);

    kiss::Model model;
    check("model names round-trip", kiss::modelFromText("TNC2", model) && model == kiss::Model::Tnc2 &&
          !strcmp(kiss::modelName(kiss::Model::Kantronics), "kantronics") && !kiss::modelFromText("kpc", model));

    uint8_t pf[64];
    kiss::Params p;
    const size_t pn = kiss::paramFrames(p, 0, pf, sizeof(pf));
    check("five parameter frames", pn == 20 && pf[1] == 0x01 && pf[2] == 30 && pf[5] == 0x02 && pf[6] == 63);
}

// ===========================================================================
// AX.25 addresses and frames
// ===========================================================================
void testFrames() {
    printf("AX.25 frames\n");
    ax25::Addr a;
    check("parse N0CALL", ax25::parseCall("n0call", a) && !strcmp(a.call, "N0CALL") && a.ssid == 0);
    check("parse N0CALL-15", ax25::parseCall("N0CALL-15", a) && a.ssid == 15);
    check("refuse -16, a 7 letter call, an empty SSID, a dot",
          !ax25::parseCall("N0CALL-16", a) && !ax25::parseCall("N0CALLX", a) &&
          !ax25::parseCall("N0CALL-", a) && !ax25::parseCall("N0.CAL", a) && !ax25::parseCall("", a));
    check("validCall wants a digit and a letter and 3 characters",
          ax25::validCall("N0CALL") && ax25::validCall("w1aw-2") && !ax25::validCall("BBS") &&
          !ax25::validCall("CQ") && !ax25::validCall("12345") && !ax25::validCall("N0"));
    char t[12];
    ax25::parseCall("N0CALL-7", a);
    ax25::formatCall(a, t, sizeof(t));
    check("format N0CALL-7", !strcmp(t, "N0CALL-7"));
    a.ssid = 12;
    ax25::formatCall(a, t, sizeof(t));
    check("format N0CALL-12", !strcmp(t, "N0CALL-12"));

    // An SABM from N0CALL-1 to N0CALL, P set, no path, bytes worked by hand:
    //   'N' 0x4E<<1 = 0x9C, '0' 0x30<<1 = 0x60, 'C' 0x86, 'A' 0x82, 'L' 0x98
    //   dest SSID byte: C=1 (command), reserved 11, SSID 0, not last: 0xE0
    //   src SSID byte:  C=0, reserved 11, SSID 1 (<<1 = 2), last: 0x63
    //   control: SABM 0x2F with P 0x10 = 0x3F
    const uint8_t sabm[] = { 0x9C, 0x60, 0x86, 0x82, 0x98, 0x98, 0xE0,
                             0x9C, 0x60, 0x86, 0x82, 0x98, 0x98, 0x63, 0x3F };
    ax25::Frame f;
    check("decode a hand-made SABM", ax25::decode(sabm, sizeof(sabm), f) && f.command &&
          !strcmp(f.dest.call, "N0CALL") && f.dest.ssid == 0 && f.src.ssid == 1 &&
          f.kind() == ax25::Kind::U && f.type() == ax25::C_SABM && f.pf() && f.ndigi == 0);
    uint8_t out[400];
    const size_t n = ax25::encode(f, out, sizeof(out));
    check("and encode it back byte for byte", n == sizeof(sabm) && memcmp(out, sabm, n) == 0);

    // A response: dest C=0, src C=1. UA F=1 from N0CALL to N0CALL-1.
    const uint8_t ua[] = { 0x9C, 0x60, 0x86, 0x82, 0x98, 0x98, 0x62,
                           0x9C, 0x60, 0x86, 0x82, 0x98, 0x98, 0xE1, 0x73 };
    check("decode a response UA", ax25::decode(ua, sizeof(ua), f) && !f.command && f.type() == ax25::C_UA && f.pf());

    // An I frame through one digipeater, RELAY, already repeated (H set).
    //   'R' 0xA4 'E' 0x8A 'L' 0x98 'A' 0x82 'Y' 0xB2 ' ' 0x40; SSID byte H=1, last: 0xE1
    const uint8_t ifr[] = { 0x9C, 0x60, 0x86, 0x82, 0x98, 0x98, 0xE0,
                            0x9C, 0x60, 0x86, 0x82, 0x98, 0x98, 0x62,
                            0xA4, 0x8A, 0x98, 0x82, 0xB2, 0x40, 0xE1,
                            0x22, 0xF0, 'h', 'i' };   // N(R)=1 N(S)=1 P=0
    check("decode an I frame via a repeated digipeater",
          ax25::decode(ifr, sizeof(ifr), f) && f.ndigi == 1 && f.repeated[0] && f.arrived() &&
          !strcmp(f.digi[0].call, "RELAY") && f.kind() == ax25::Kind::I && f.nr() == 1 && f.ns() == 1 &&
          f.pid == 0xF0 && f.infoLen == 2 && f.info[0] == 'h');

    // Malformed: no end bit anywhere, a space inside a call, no PID on I.
    uint8_t noend[14];
    memcpy(noend, sabm, 14);
    noend[13] &= 0xFE;
    check("an address field that never ends is refused", !ax25::decode(noend, sizeof(noend), f));
    uint8_t sp[sizeof(sabm)];
    memcpy(sp, sabm, sizeof(sabm));
    sp[2] = 0x40;
    check("a space inside a call is refused", !ax25::decode(sp, sizeof(sp), f));
    check("an I frame with no PID is refused", !ax25::decode(ifr, 22, f));
    check("a frame with no control field is refused", !ax25::decode(sabm, 14, f));
}

// ===========================================================================
// Two engines over a channel
// ===========================================================================
struct Side;

struct Air {
    struct Pkt { uint32_t at; int to; std::vector<uint8_t> b; };
    std::deque<Pkt> q;
    Rng rng{1234};
    unsigned loss = 0, dup = 0, reorder = 0;
    uint32_t delay = 40;
    uint32_t sent = 0;
    bool deaf[2] = { false, false };   // a side that hears nothing
    unsigned iFrames[2] = { 0, 0 };    // I-frames each side put on the air
    unsigned polls[2] = { 0, 0 };      // and S commands with P: a T1 or T3 that ran out
    // One transmitter at a time, us microseconds a byte, 0 for no air time
    // at all: a frame waits for the one before it, as in a TNC's buffer.
    uint32_t us = 0, busyTo = 0;
};

struct Side {
    int id = 0;
    Air* air = nullptr;
    ax25::Engine e;
    ax25::Conn conns[4];
    uint8_t rings[4 * 1024];
    std::string got[4];
    size_t roomLimit = 100000;     // how much the owner will take at once
    std::vector<int> events;       // (conn<<8)|event
    std::vector<int> reasons;
    uint32_t now = 0;
};

bool g_trace = false;
uint32_t g_gather = 0;              // setup()'s Config::gatherMs

void trace(const char* tag, int from, uint32_t now, const uint8_t* b, size_t n) {
    if (!g_trace) return;
    ax25::Frame f;
    if (!ax25::decode(b, n, f)) { printf("    %u %s %d bad\n", now, tag, from); return; }
    printf("    %u %s %d %s ctl=%02X ns=%u nr=%u pf=%d len=%u\n", now, tag, from, f.command ? "cmd" : "rsp",
           f.ctl, f.ns(), f.nr(), f.pf(), f.infoLen);
}

void sSend(void* ctx, const uint8_t* f, size_t n) {
    Side* s = static_cast<Side*>(ctx);
    Air& a = *s->air;
    ++a.sent;
    {
        ax25::Frame fr;
        if (ax25::decode(f, n, fr) && fr.kind() == ax25::Kind::I) ++a.iFrames[s->id];
        if (fr.kind() == ax25::Kind::S && fr.command && fr.pf()) ++a.polls[s->id];
    }
    uint32_t out = s->now;
    if (a.us) {
        if (static_cast<int32_t>(a.busyTo - out) > 0) out = a.busyTo;
        out += static_cast<uint32_t>((n + 6) * a.us / 1000);     // FCS, flags, stuffing
        a.busyTo = out;
    }
    const bool lost = a.rng.chance(a.loss);
    trace(lost ? "LOST" : "send", s->id, s->now, f, n);
    if (g_trace) {
        const ax25::Conn& c = s->e.conn(0);
        printf("        [va=%u vs=%u vr=%u cut=%u sent=%u held=%u st=%d]\n", c.va, c.vs, c.vr, c.cut, c.sent,
               c.held, static_cast<int>(c.state));
    }
    if (lost) return;
    Air::Pkt p{ out + a.delay, 1 - s->id, std::vector<uint8_t>(f, f + n) };
    // Reordering is a frame overtaken by the next one or two. One radio
    // channel never reorders at all; a frame arriving after eight newer ones
    // would alias in modulo 8, and no AX.25 implementation survives that, so
    // the channel does not pretend it can happen.
    if (a.rng.chance(a.reorder)) p.at += 25;
    a.q.push_back(p);
    // A duplicate lands right behind the original, before anything sent
    // after it, as a frame repeated by a TNC does. One that lands after
    // later frames carries an N(R) older than theirs, which in modulo 8
    // aliases (with k = 7 nearly every stale N(R) is inside V(A)..V(S)) and
    // acknowledges frames never received; no AX.25 2.0 link survives that,
    // and the channel does not pretend it can happen.
    if (a.rng.chance(a.dup)) a.q.push_back(p);
}
void sEvent(void* ctx, uint8_t c, ax25::Event e, ax25::Reason r) {
    Side* s = static_cast<Side*>(ctx);
    s->events.push_back((c << 8) | static_cast<int>(e));
    s->reasons.push_back(static_cast<int>(r));
}
size_t sRoom(void* ctx, uint8_t c) {
    Side* s = static_cast<Side*>(ctx);
    return s->roomLimit;
}
void sData(void* ctx, uint8_t c, const uint8_t* b, size_t n) {
    Side* s = static_cast<Side*>(ctx);
    if (g_trace) printf("    %u DELIVER to %d conn %u len %zu at %zu\n", s->now, s->id, c, n, s->got[c].size());
    s->got[c].append(reinterpret_cast<const char*>(b), n);
    if (s->roomLimit != 100000) s->roomLimit = s->roomLimit > n ? s->roomLimit - n : 0;
}

void setup(Side& s, int id, Air& air, const char* call, uint8_t k, uint16_t paclen) {
    s.id = id;
    s.air = &air;
    ax25::Config c;
    ax25::parseCall(call, c.me);
    c.k = k;
    c.paclen = paclen;
    c.t1Ms = 1000;
    c.t3Ms = 20000;
    c.n2 = 10;
    c.gatherMs = g_gather;
    ax25::Engine::Hooks h;
    h.ctx = &s;
    h.send = sSend;
    h.event = sEvent;
    h.room = sRoom;
    h.data = sData;
    s.e.begin(c, h, s.conns, 4, s.rings, 1024);
}

// run: step the clock by `step` ms, delivering what is due, `ms` in all.
void run(Air& air, Side* sides[2], uint32_t& now, uint32_t ms, uint32_t step = 10) {
    const uint32_t end = now + ms;
    while (static_cast<int32_t>(end - now) > 0) {
        now += step;
        for (int i = 0; i < 2; ++i) sides[i]->now = now;
        // Deliver everything due, in queue order (reordering is in the times).
        for (size_t i = 0; i < air.q.size();) {
            if (static_cast<int32_t>(now - air.q[i].at) >= 0) {
                Air::Pkt p = air.q[i];
                air.q.erase(air.q.begin() + static_cast<long>(i));
                if (!air.deaf[p.to]) sides[p.to]->e.receive(p.b.data(), p.b.size(), now);
            } else {
                ++i;
            }
        }
        for (int i = 0; i < 2; ++i) sides[i]->e.poll(now);
    }
}

std::string pattern(size_t n, uint32_t seed) {
    std::string s;
    Rng r(seed);
    for (size_t i = 0; i < n; ++i) s.push_back(static_cast<char>(r.next() & 0xFF));
    return s;
}

// feed: write as much of `data` from `at` as the engine takes.
void feed(Side& s, uint8_t c, const std::string& data, size_t& at) {
    if (at < data.size())
        at += s.e.write(c, reinterpret_cast<const uint8_t*>(data.data() + at), data.size() - at);
}

// transfer: B connects to A, both send `bytes`, all over `air`. True when
// both arrived exactly.
bool g_quiet = false;

bool transfer(Air& air, size_t bytes, uint32_t startClock, const char* what,
              uint8_t k = 4, uint16_t paclen = 128) {
    Side A, B;
    setup(A, 0, air, "N0CALL", k, paclen);
    setup(B, 1, air, "N0CALL-1", k, paclen);
    Side* sides[2] = { &A, &B };
    const char* tr = getenv("AXONLY");
    const bool was = g_trace;
    if (tr && strstr(what, tr)) g_trace = true;
    struct Restore { bool v; ~Restore() { g_trace = v; } } restore{was};
    uint32_t now = startClock;
    A.now = B.now = now;
    ax25::Addr bbs;
    ax25::parseCall("N0CALL", bbs);
    const uint8_t bc = B.e.connect(bbs, nullptr, 0, now);
    // Up to five minutes: at 20% loss an SABM and its UA can both go
    // missing several times running, and T1 doubles each time.
    bool up = false;
    for (int w = 0; w < 300 && !up; ++w) {
        run(air, sides, now, 1000);
        up = A.e.state(0) == ax25::State::Connected && B.e.state(bc) == ax25::State::Connected;
    }
    const std::string toB = pattern(bytes, 7), toA = pattern(bytes / 2 + 1, 9);
    size_t atA = 0, atB = 0;
    for (int round = 0; round < 4000 && (B.got[bc].size() < toB.size() || A.got[0].size() < toA.size()); ++round) {
        feed(A, 0, toB, atA);
        feed(B, bc, toA, atB);
        run(air, sides, now, 100);
    }
    const bool ok = up && B.got[bc] == toB && A.got[0] == toA;
    char line[160];
    snprintf(line, sizeof(line), "%s: %zu and %zu bytes exact (%u frames on air)", what,
             toB.size(), toA.size(), air.sent);
    if (!g_quiet) check(line, ok);
    if (!ok) {
        printf("    up=%d B got %zu/%zu, A got %zu/%zu, A state %d, B state %d\n", up,
               B.got[bc].size(), toB.size(), A.got[0].size(), toA.size(),
               static_cast<int>(A.e.state(0)), static_cast<int>(B.e.state(bc)));
        size_t m = 0;
        while (m < toB.size() && m < B.got[bc].size() && toB[m] == B.got[bc][m]) ++m;
        printf("    first difference A to B at byte %zu\n", m);
        m = 0;
        while (m < toA.size() && m < A.got[0].size() && toA[m] == A.got[0][m]) ++m;
        printf("    first difference B to A at byte %zu\n", m);
    }
    // And a clean close: B disconnects, both end Disconnected, A told why.
    B.e.disconnect(bc, now);
    run(air, sides, now, 120000);
    bool closed = A.e.state(0) == ax25::State::Disconnected && B.e.state(bc) == ax25::State::Disconnected;
    bool told = false;
    for (size_t i = 0; i < A.events.size(); ++i)
        if ((A.events[i] & 0xFF) == static_cast<int>(ax25::Event::Disconnected)) told = true;
    snprintf(line, sizeof(line), "%s: closes on both sides", what);
    if (!g_quiet) check(line, closed && told);
    return ok && closed && told;
}

void testLink() {
    printf("AX.25 data link\n");
    { Air air; transfer(air, 5000, 1000, "clean channel"); }
    { Air air; air.loss = 10; transfer(air, 5000, 1000, "10% loss"); }
    { Air air; air.loss = 25; air.rng = Rng(99); transfer(air, 3000, 1000, "25% loss"); }
    { Air air; air.dup = 15; transfer(air, 5000, 1000, "15% duplicated"); }
    { Air air; air.reorder = 15; transfer(air, 5000, 1000, "15% reordered"); }
    // Loss with duplicates, and loss with reordering. A duplicate lands
    // after the window has moved on, carrying an N(R) behind V(A), and is
    // dropped where the SDL's reset would repeat bytes (ax25.h).
    { Air air; air.loss = 8; air.dup = 8; air.rng = Rng(4242);
      g_trace = getenv("AXTRACE") != nullptr;
      transfer(air, 6000, 1000, "loss and duplicates together");
      g_trace = false; }
    { Air air; air.loss = 8; air.reorder = 8; air.rng = Rng(4243);
      transfer(air, 6000, 1000, "loss and reorder together"); }
    { Air air; air.loss = 10; air.reorder = 10;
      transfer(air, 4000, 0xFFFF0000u, "the clock wrapping through zero"); }
    { Air air; air.loss = 5; transfer(air, 4000, 1000, "window 7, paclen 256", 7, 256); }
    { Air air; air.loss = 5; transfer(air, 2000, 1000, "window 1, paclen 32", 1, 32); }
    // Fifty channels, each its own mix, so the run is not one lucky seed.
    int bad = 0;
    g_quiet = true;
    const char* only = getenv("AXSEED");
    const uint32_t seeds = getenv("AXSWEEP") ? static_cast<uint32_t>(atoi(getenv("AXSWEEP"))) : 50u;
    for (uint32_t seed = 1; seed <= seeds; ++seed) {
        if (only && static_cast<uint32_t>(atoi(only)) != seed) continue;
        g_trace = only != nullptr;
        Air air;
        air.rng = Rng(seed * 2654435761u);
        air.loss = 5 + seed % 16;
        air.dup = (seed % 3) ? 0 : 10;
        air.reorder = (seed % 3) ? 10 : 0;
        // A frame overtaken by later ones carries an N(R) older than theirs,
        // and once V(A) has moved 8 - k past it that stale N(R) is inside
        // V(A)..V(S) and acknowledges frames never received: every AX.25 2.0
        // link assumes a channel that does not reorder, which one radio
        // channel never does. So reordering, here to exercise REJ, runs with
        // windows of 1 and 2; loss and duplicates with any window.
        const uint8_t k = static_cast<uint8_t>(air.reorder ? 1 + seed % 2 : 1 + seed % 7);
        if (!transfer(air, 3000, seed * 977u, "sweep", k,
                      static_cast<uint16_t>(32 + (seed * 37) % 225))) {
            ++bad;
            printf("    sweep seed %u failed\n", seed);
        }
    }
    g_quiet = false;
    check("fifty mixed channels, windows 1-7, paclen 32-256: every byte exactly once", bad == 0);
}

// The receiver has no room: RNR holds the sender off and nothing is lost.
void testBusy() {
    printf("AX.25 flow control\n");
    Air air;
    Side A, B;
    setup(A, 0, air, "N0CALL", 4, 128);
    setup(B, 1, air, "N0CALL-1", 4, 128);
    Side* sides[2] = { &A, &B };
    uint32_t now = 5000;
    A.now = B.now = now;
    ax25::Addr bbs;
    ax25::parseCall("N0CALL", bbs);
    const uint8_t bc = B.e.connect(bbs, nullptr, 0, now);
    run(air, sides, now, 5000);
    B.roomLimit = 200;            // B takes 200 bytes, then nothing
    const std::string data = pattern(900, 3);
    size_t at = 0;
    for (int i = 0; i < 60; ++i) { feed(A, 0, data, at); run(air, sides, now, 100); }
    check("a full receiver stops the flow at what it took", B.got[bc].size() <= 200 && B.got[bc].size() > 0);
    check("and the link stays up while it is busy",
          A.e.state(0) != ax25::State::Disconnected && B.e.state(bc) == ax25::State::Connected);
    B.roomLimit = 100000;         // room again
    for (int i = 0; i < 400 && B.got[bc].size() < data.size(); ++i) { feed(A, 0, data, at); run(air, sides, now, 100); }
    check("room again: the rest arrives, exact", B.got[bc] == data);
}

// A station that stops answering is given up after N2 tries.
void testSilence() {
    printf("AX.25 a silent station\n");
    Air air;
    Side A, B;
    setup(A, 0, air, "N0CALL", 4, 128);
    setup(B, 1, air, "N0CALL-1", 4, 128);
    Side* sides[2] = { &A, &B };
    uint32_t now = 7000;
    A.now = B.now = now;
    ax25::Addr bbs;
    ax25::parseCall("N0CALL", bbs);
    B.e.connect(bbs, nullptr, 0, now);
    run(air, sides, now, 5000);
    air.deaf[1] = true;           // B's radio goes off
    const uint8_t msg[] = "anybody there";
    A.e.write(0, msg, sizeof(msg) - 1);
    run(air, sides, now, 10 * 60000, 50);
    bool gaveUp = false;
    for (size_t i = 0; i < A.events.size(); ++i)
        if ((A.events[i] & 0xFF) == static_cast<int>(ax25::Event::Disconnected) &&
            A.reasons[i] == static_cast<int>(ax25::Reason::Retries)) gaveUp = true;
    check("A gives up with 'no answer' after N2 tries", gaveUp && A.e.state(0) == ax25::State::Disconnected);
}

// An idle link is checked by T3 and stays up when the other end answers.
void testKeepalive() {
    printf("AX.25 T3\n");
    Air air;
    Side A, B;
    setup(A, 0, air, "N0CALL", 4, 128);
    setup(B, 1, air, "N0CALL-1", 4, 128);
    Side* sides[2] = { &A, &B };
    uint32_t now = 100;
    ax25::Addr bbs;
    ax25::parseCall("N0CALL", bbs);
    B.e.connect(bbs, nullptr, 0, now);
    run(air, sides, now, 3000);
    const uint32_t before = air.sent;
    run(air, sides, now, 65000, 50);     // three T3 periods with nothing to say
    check("T3 polls an idle link and it stays up",
          air.sent > before && A.e.state(0) == ax25::State::Connected && B.e.state(0) == ax25::State::Connected);
}

// More callers than connections: the next SABM is answered DM.
void testFull() {
    printf("AX.25 lines full\n");
    Air air;
    Side A;
    setup(A, 0, air, "N0CALL", 4, 128);
    // A has 4 Conns; send 5 SABMs from 5 stations straight in.
    int dms = 0;
    for (int i = 1; i <= 5; ++i) {
        ax25::Frame f;
        ax25::parseCall("N0CALL", f.dest);
        char call[12];
        snprintf(call, sizeof(call), "N0CALL-%d", i);
        ax25::parseCall(call, f.src);
        f.command = true;
        f.ctl = ax25::C_SABM | ax25::C_PF;
        uint8_t b[64];
        const size_t n = ax25::encode(f, b, sizeof(b));
        air.q.clear();
        A.now = 1000;
        A.e.receive(b, n, 1000);
        if (!air.q.empty()) {
            ax25::Frame r;
            if (ax25::decode(air.q.back().b.data(), air.q.back().b.size(), r) && r.type() == ax25::C_DM && r.pf())
                ++dms;
        }
    }
    check("four answered UA, the fifth DM", dms == 1);
}

// Frames for another station, or still on their way through a digipeater,
// are not ours.
void testNotOurs() {
    printf("AX.25 frames that are not ours\n");
    Air air;
    Side A;
    setup(A, 0, air, "N0CALL", 4, 128);
    ax25::Frame f;
    ax25::parseCall("W1AW", f.dest);
    ax25::parseCall("N0CALL-1", f.src);
    f.command = true;
    f.ctl = ax25::C_SABM | ax25::C_PF;
    uint8_t b[96];
    size_t n = ax25::encode(f, b, sizeof(b));
    A.e.receive(b, n, 10);
    check("an SABM to another station is not answered", air.q.empty() && A.e.find(f.src) == 0xFF);
    ax25::parseCall("N0CALL", f.dest);
    f.ndigi = 1;
    ax25::parseCall("RELAY", f.digi[0]);
    f.repeated[0] = false;
    n = ax25::encode(f, b, sizeof(b));
    A.e.receive(b, n, 10);
    check("nor one still waiting for its digipeater", air.q.empty());
    f.repeated[0] = true;
    n = ax25::encode(f, b, sizeof(b));
    A.e.receive(b, n, 10);
    ax25::Frame r;
    bool ua = !air.q.empty() && ax25::decode(air.q.back().b.data(), air.q.back().b.size(), r) &&
              r.type() == ax25::C_UA && r.ndigi == 1 && !r.repeated[0] && !strcmp(r.digi[0].call, "RELAY");
    check("once repeated it is answered UA back through the digipeater", ua);
}

// An N(R) outside V(A)..V(S): the frame is dropped and the link kept (see
// ax25.h for why not the SDL's reset); a station that answers every poll
// that way is given up after N2 tries rather than hanging the line.
void testNrError() {
    printf("AX.25 N(R) error\n");
    Air air;
    Side A;
    setup(A, 0, air, "N0CALL", 4, 128);
    ax25::Frame f;
    ax25::parseCall("N0CALL", f.dest);
    ax25::parseCall("N0CALL-3", f.src);
    f.command = true;
    f.ctl = ax25::C_SABM | ax25::C_PF;
    uint8_t b[96];
    size_t n = ax25::encode(f, b, sizeof(b));
    A.e.receive(b, n, 100);
    // V(S) = V(A) = 0: an RR acknowledging frame 3 has never been sent.
    f.ctl = static_cast<uint8_t>((3 << 5) | ax25::C_RR);
    f.command = false;
    air.q.clear();
    n = ax25::encode(f, b, sizeof(b));
    for (int i = 0; i < 6; ++i) A.e.receive(b, n, 200 + i);
    check("bad N(R)s are dropped and the link kept", air.q.empty() &&
          A.e.state(0) == ax25::State::Connected && A.e.conn(0).nrErrors == 6);
    // An I frame with a bad N(R) is not delivered either.
    ax25::Frame i;
    i = f;
    i.command = true;
    i.ctl = static_cast<uint8_t>((5 << 5) | (0 << 1));
    i.pid = ax25::PID_NONE;
    const uint8_t text[] = "boo";
    i.info = text;
    i.infoLen = 3;
    n = ax25::encode(i, b, sizeof(b));
    A.e.receive(b, n, 300);
    check("an I frame with a bad N(R) is not delivered", A.got[0].empty());
    // Now it answers every poll that way: T3 polls, the answer is dropped,
    // T1 tries N2 times, and the line is given up.
    uint32_t now = 300;
    bool gone = false;
    for (int step = 0; step < 4000 && !gone; ++step) {
        now += 100;
        A.now = now;
        air.q.clear();
        A.e.poll(now);
        if (!air.q.empty()) {
            ax25::Frame r;
            if (ax25::decode(air.q.back().b.data(), air.q.back().b.size(), r) && r.command && r.pf()) {
                f.ctl = static_cast<uint8_t>((3 << 5) | ax25::C_RR | ax25::C_PF);
                f.command = false;
                n = ax25::encode(f, b, sizeof(b));
                A.e.receive(b, n, now);
            }
        }
        gone = A.e.state(0) == ax25::State::Disconnected;
    }
    check("a station that answers every poll with a bad N(R) is given up", gone &&
          A.reasons.back() == static_cast<int>(ax25::Reason::Retries));
}

} // namespace

// gatherMs: a screen written in pieces goes as one frame, a full one at once.
void testGather() {
    printf("AX.25 gathering short writes\n");
    Air air;
    Side A, B;
    g_gather = 200;
    setup(A, 0, air, "N0CALL", 4, 128);
    g_gather = 0;
    setup(B, 1, air, "N0CALL-1", 4, 128);
    Side* sides[2] = { &A, &B };
    uint32_t now = 0xFFFFFF00u;          // across the wrap, for the stamp
    A.now = B.now = now;
    ax25::Addr bbs;
    ax25::parseCall("N0CALL", bbs);
    B.e.connect(bbs, nullptr, 0, now);
    run(air, sides, now, 3000);
    const uint8_t a[] = "Welcome ", b[] = "to the ", c[] = "board.";
    A.e.write(0, a, sizeof(a) - 1);
    run(air, sides, now, 60);
    A.e.write(0, b, sizeof(b) - 1);
    run(air, sides, now, 60);
    A.e.write(0, c, sizeof(c) - 1);
    run(air, sides, now, 20);
    check("short writes wait while more is coming", air.iFrames[0] == 0);
    run(air, sides, now, 400);
    check("then go as one I-frame", air.iFrames[0] == 1 && B.got[0] == "Welcome to the board.");
    const std::string big = pattern(128, 9);
    A.e.write(0, reinterpret_cast<const uint8_t*>(big.data()), big.size());
    run(air, sides, now, 20);
    check("a full paclen goes at once", air.iFrames[0] == 2);
    run(air, sides, now, 500);
    check("and arrives whole", B.got[0].size() == 21 + 128);
    // A trickle a byte every 100 ms, under gatherMs apart, for two seconds:
    // the wait runs from the oldest byte, so it cannot hold them for ever.
    const unsigned before = air.iFrames[0];
    for (int k = 0; k < 20; ++k) {
        const uint8_t one = static_cast<uint8_t>('a' + k);
        A.e.write(0, &one, 1);
        run(air, sides, now, 100);
    }
    check("a trickle still goes, a frame each gather", air.iFrames[0] - before >= 5);
}

// ===========================================================================
// One engine and a station played by hand, for what two of our own engines
// never do to each other.
// ===========================================================================
struct Hand {
    Air  air;
    Side a;
    ax25::Addr me;                       // the station's call
    Hand() {
        setup(a, 0, air, "N0CALL", 4, 128);
        ax25::parseCall("N0CALL-7", me);
    }
    // One frame to the board. legacy: both C bits clear, a 1.x station.
    void tell(uint8_t ctl, bool command, bool legacy = false, const char* via = nullptr) {
        ax25::Frame f;
        ax25::parseCall("N0CALL", f.dest);
        f.src = me;
        f.command = command;
        f.ctl = ctl;
        if (via) { f.ndigi = 1; ax25::parseCall(via, f.digi[0]); f.repeated[0] = true; }
        uint8_t b[96];
        const size_t n = ax25::encode(f, b, sizeof(b));
        if (legacy) { b[6] &= 0x7F; b[13] &= 0x7F; }
        air.q.clear();
        a.e.receive(b, n, a.now);
    }
    // The clock on by ms, a poll every 100.
    void wait(uint32_t ms) {
        for (uint32_t t = 0; t < ms; t += 100) { a.now += 100; a.e.poll(a.now); }
    }
    // What the board sent since the last tell(): the last frame, false for none.
    bool said(ax25::Frame& f) {
        return !air.q.empty() && ax25::decode(air.q.back().b.data(), air.q.back().b.size(), f);
    }
    bool saidU(uint8_t type) {
        ax25::Frame f;
        return said(f) && f.kind() == ax25::Kind::U && f.type() == type;
    }
    ax25::State st() const { return a.e.state(0); }
};

constexpr uint8_t kP = ax25::C_PF;

// A TNC-2 with AX25L2V2 off: both C bits alike on everything it sends.
void testLegacy() {
    printf("AX.25 a 1.x station\n");
    Hand h;
    h.a.now = 1000;
    h.tell(ax25::C_SABM | kP, true, true);
    check("its SABM is answered UA", h.saidU(ax25::C_UA) && h.st() == ax25::State::Connected);
    h.wait(21000);                                      // T3 runs out: the board asks
    check("an idle link is polled", h.st() == ax25::State::TimerRecovery);
    h.tell(ax25::C_RR | kP, true, true);
    check("its RR is the answer to the poll", h.st() == ax25::State::Connected);
    check("and is not answered in turn", h.air.q.empty());
    h.a.e.disconnect(0, h.a.now);
    h.tell(ax25::C_UA | kP, true, true);
    check("its UA ends the link at once", h.st() == ax25::State::Disconnected);
}

void testCallAgain() {
    printf("AX.25 calling again over an old link\n");
    ax25::Frame f;
    {
        Hand h;
        h.a.now = 1000;
        h.tell(ax25::C_SABM | kP, true);
        const uint8_t hi[] = "Main:";
        h.a.e.write(0, hi, 5);
        h.wait(100);
        // Their end lost it. A 2.2 station asks with SABME first.
        h.tell(ax25::C_SABME | kP, true);
        check("SABME on a link still held is answered DM", h.saidU(ax25::C_DM));
        check("and does not end it: the SABM that follows does the reset", h.st() == ax25::State::Connected);
        h.tell(ax25::C_SABM | kP, true, false, "RELAY");
        bool ua = false;
        for (const Air::Pkt& p : h.air.q)
            if (ax25::decode(p.b.data(), p.b.size(), f) && f.type() == ax25::C_UA && f.ndigi == 1 &&
                !strcmp(f.digi[0].call, "RELAY")) ua = true;
        check("a SABM by another path is answered on that path", ua);
        check("and what they had not acknowledged goes that way too",
              h.said(f) && f.kind() == ax25::Kind::I && f.ns() == 0 && f.ndigi == 1 && f.infoLen == 5);
    }
    {
        // The board hung up, its DISC was never heard, and they call again.
        Hand h;
        h.a.now = 1000;
        h.tell(ax25::C_SABM | kP, true);
        h.a.e.disconnect(0, h.a.now);
        h.tell(ax25::C_SABM | kP, true);
        check("a SABM while the board is hanging up: DM, and the line is free",
              h.saidU(ax25::C_DM) && h.st() == ax25::State::Disconnected);
        h.tell(ax25::C_SABM | kP, true);
        check("so the next one gets in", h.saidU(ax25::C_UA) && h.st() == ax25::State::Connected);
    }
    {
        // A link being set up again after FRMR, and they leave instead.
        Hand h;
        h.a.now = 1000;
        h.tell(ax25::C_SABM | kP, true);
        h.tell(ax25::C_FRMR, false);
        check("FRMR: the board sets the link up again", h.saidU(ax25::C_SABM));
        h.tell(ax25::C_DISC | kP, true);
        check("their DISC ends it rather than being called back",
              h.saidU(ax25::C_UA) && h.st() == ax25::State::Disconnected);
    }
}

// accept = false, the radio with no caller lines: every SABM gets DM.
void testNoLines() {
    printf("AX.25 taking no calls\n");
    Hand h;
    ax25::Config c = h.a.e.config();
    c.accept = false;
    ax25::Engine::Hooks k;
    k.ctx = &h.a; k.send = sSend; k.event = sEvent; k.room = sRoom; k.data = sData;
    h.a.e.begin(c, k, h.a.conns, 1, h.a.rings, 1024);
    h.a.now = 1000;
    h.tell(ax25::C_SABM | kP, true);
    check("a SABM is answered DM and no link opens",
          h.saidU(ax25::C_DM) && h.st() == ax25::State::Disconnected && h.a.events.empty());
}

// A station whose terminal is stopped answers RNR to every poll. The board
// hanging up on it must still get its line back.
void testBusyHangup() {
    printf("AX.25 hanging up on a busy station\n");
    Hand h;
    h.a.now = 1000;
    h.tell(ax25::C_SABM | kP, true);
    h.tell(ax25::C_RNR, false);
    const uint8_t bye[] = "IDLE TIMEOUT";
    h.a.e.write(0, bye, 12);
    h.a.e.disconnect(0, h.a.now);
    bool disc = false;
    uint32_t took = 0;
    for (; took < 600000 && !disc; took += 100) {
        h.air.q.clear();
        h.wait(100);
        ax25::Frame f;
        if (!h.said(f)) continue;
        if (f.kind() == ax25::Kind::S && f.command && f.pf()) h.tell(ax25::C_RNR | kP, false);
        else if (f.kind() == ax25::Kind::U && f.type() == ax25::C_DISC) disc = true;
    }
    check("DISC goes over what is still queued, in about two minutes", disc && took >= 100000 && took < 140000);
    h.tell(ax25::C_UA | kP, false);
    check("and the line is free", h.st() == ax25::State::Disconnected);

    // The same hang-up on a station that has gone altogether: ten tries of
    // DISC after the two minutes would hold the line for ten in all.
    Hand v;
    v.a.now = 1000;
    v.tell(ax25::C_SABM | kP, true);
    v.a.e.write(0, bye, 12);
    v.a.e.disconnect(0, v.a.now);
    unsigned discs = 0;
    for (took = 0; took < 900000 && v.st() != ax25::State::Disconnected; took += 100) {
        v.air.q.clear();
        v.wait(100);
        ax25::Frame f;
        if (v.said(f) && f.kind() == ax25::Kind::U && f.type() == ax25::C_DISC) ++discs;
    }
    check("a station that has gone frees the line in about three minutes", took >= 170000 && took < 200000);
    check("after two DISCs", discs == 2);
}

// A full window at 1200 baud is as long on the air as T1. On a channel that
// loses nothing, T1 must not run out while the board's own frames are still
// going out.
void testAirTime() {
    printf("AX.25 T1 and the time on the air\n");
    unsigned polls[2] = { 0, 0 };
    bool exact = true;
    for (int with = 0; with < 2; ++with) {
        Air air;
        air.us = 6700;
        Side A, B;
        setup(A, 0, air, "N0CALL", 4, 128);
        setup(B, 1, air, "N0CALL-1", 4, 128);
        ax25::Config c = A.e.config();
        c.t1Ms = 4000;
        c.airUs = with ? 6700 : 0;
        ax25::Engine::Hooks k;
        k.ctx = &A; k.send = sSend; k.event = sEvent; k.room = sRoom; k.data = sData;
        A.e.begin(c, k, A.conns, 4, A.rings, 1024);
        Side* sides[2] = { &A, &B };
        uint32_t now = 1000;
        A.now = B.now = now;
        ax25::Addr bbs;
        ax25::parseCall("N0CALL", bbs);
        const uint8_t bc = B.e.connect(bbs, nullptr, 0, now);
        run(air, sides, now, 3000);
        const std::string data = pattern(4000, 5);
        size_t at = 0;
        for (int r = 0; r < 1200 && B.got[bc].size() < data.size(); ++r) { feed(A, 0, data, at); run(air, sides, now, 100); }
        exact = exact && B.got[bc] == data;
        polls[with] = air.polls[0];
    }
    check("both ways the bytes arrive", exact);
    check("without the air time T1 runs out on a clean channel", polls[0] > 0);
    check("with it, never", polls[1] == 0);
}

// Resends are counted: HAM shows the figure, and it is how a sysop sees a
// poor path.
void testResentCount() {
    printf("AX.25 resends counted\n");
    Hand h;
    h.a.now = 1000;
    h.tell(ax25::C_SABM | kP, true);
    const std::string data = pattern(300, 2);
    h.a.e.write(0, reinterpret_cast<const uint8_t*>(data.data()), data.size());
    h.wait(100);
    check("three frames out, none a resend", h.a.e.conn(0).resent == 0 && h.air.iFrames[0] == 3);
    h.tell(static_cast<uint8_t>((1 << 5) | ax25::C_REJ), false);
    check("REJ 1: two sent again, and counted", h.a.e.conn(0).resent == 2 && h.air.iFrames[0] == 5);
}

// Anything at all off the air, for a long time, from several stations, with
// the owner writing, stalling and hanging up as it likes. No state may be
// left that the ring does not agree with, and when the air goes quiet every
// link must end. Run it under ASan and UBSan to get its worth.
void testFuzz() {
    printf("AX.25 fuzz\n");
    int badState = 0, stuck = 0, seeds = 0;
    uint32_t frames = 0;
    for (uint32_t seed = 1; seed <= 40; ++seed, ++seeds) {
        Air air;
        Side A;
        setup(A, 0, air, "N0CALL", static_cast<uint8_t>(1 + seed % 7), static_cast<uint16_t>(16 + seed * 6));
        Rng r(seed * 7919u);
        A.now = seed * 0x07000000u;            // some of them across the wrap
        for (int step = 0; step < 6000; ++step) {
            A.now += r.next() % 400;
            const unsigned what = r.next() % 100;
            if (what < 70) {
                static const uint8_t kU[] = { ax25::C_SABM, ax25::C_SABM, ax25::C_SABME, ax25::C_DISC, ax25::C_DM,
                                              ax25::C_UA, ax25::C_FRMR, ax25::C_UI, ax25::C_XID, ax25::C_TEST };
                ax25::Frame f;
                ax25::parseCall("N0CALL", f.dest);
                ax25::parseCall("N0CALL", f.src);
                f.src.ssid = static_cast<uint8_t>(1 + r.next() % 6);
                f.ndigi = static_cast<uint8_t>(r.next() % 8 ? 0 : r.next() % 9);
                for (uint8_t d = 0; d < f.ndigi; ++d) { ax25::parseCall("RELAY", f.digi[d]); f.repeated[d] = r.next() % 8 != 0; }
                f.command = r.next() % 4 != 0;
                const unsigned k = r.next() % 10;
                f.ctl = static_cast<uint8_t>(k < 5 ? (r.next() & 0xFE)
                                           : k < 9 ? ((r.next() & 0xFC) | 1)
                                                   : (kU[r.next() % sizeof(kU)] | (r.next() & kP)));
                uint8_t info[300];
                for (uint8_t& b : info) b = static_cast<uint8_t>(r.next());
                f.info = info;
                f.infoLen = static_cast<uint16_t>(r.next() % 257);
                uint8_t raw[400];
                size_t n = ax25::encode(f, raw, sizeof(raw));
                if (r.next() % 10 == 0 && n) raw[r.next() % n] ^= static_cast<uint8_t>(1u << (r.next() % 8));
                if (r.next() % 20 == 0 && n) n = r.next() % n;
                // Its own allocation, so one byte read past it is caught.
                std::vector<uint8_t> tight(raw, raw + n);
                A.e.receive(tight.data(), tight.size(), A.now);
                ++frames;
            } else if (what < 85) {
                uint8_t b[200];
                for (uint8_t& c : b) c = static_cast<uint8_t>(r.next());
                A.e.write(static_cast<uint8_t>(r.next() % 5), b, r.next() % sizeof(b));
            } else if (what < 87) {
                A.e.disconnect(static_cast<uint8_t>(r.next() % 5), A.now, r.next() % 2);
            } else if (what < 90) {
                A.roomLimit = r.next() % 300;
            } else {
                A.e.poll(A.now);
            }
            air.q.clear();
            for (uint8_t i = 0; i < 4; ++i) {
                const ax25::Conn& c = A.e.conn(i);
                unsigned cut = 0, sent = 0;
                for (uint8_t j = 0; j < c.cut; ++j) cut += c.frameLen[(c.va + j) & 7];
                for (uint8_t j = c.va; j != c.vs; j = (j + 1) & 7) sent += c.frameLen[j];
                const bool live = c.state == ax25::State::Connected || c.state == ax25::State::TimerRecovery;
                if (c.held > c.cap || c.head >= c.cap || c.cutBytes > c.held || c.sent > c.cutBytes ||
                    (live && (cut != c.cutBytes || sent != c.sent)) ||
                    (c.state == ax25::State::TimerRecovery && !c.t1On) ||
                    (c.state == ax25::State::Connected && !c.t1On && !c.t3On)) ++badState;
            }
        }
        A.roomLimit = 100000;
        for (int t = 0; t < 40000; ++t) { A.now += 100; A.e.poll(A.now); air.q.clear(); }
        for (uint8_t i = 0; i < 4; ++i) if (A.e.busy(i)) ++stuck;
    }
    char line[96];
    snprintf(line, sizeof(line), "%d seeds, %u frames: the window, the ring and the timers always agree", seeds, frames);
    check(line, badState == 0);
    check("and once the air is quiet every link ends", stuck == 0);
    if (badState || stuck) printf("    %d bad states, %d stuck links\n", badState, stuck);
}

int main() {
    testKiss();
    testFrames();
    testLink();
    testBusy();
    testSilence();
    testKeepalive();
    testFull();
    testNotOurs();
    testNrError();
    testGather();
    testLegacy();
    testCallAgain();
    testNoLines();
    testBusyHangup();
    testAirTime();
    testResentCount();
    testFuzz();
    printf("test_ax25: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
