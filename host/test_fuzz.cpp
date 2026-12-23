/*
 * ===========================================================================
 *  µnleashed BBS
 *  Electronic freedom on a microcontroller.
 * ===========================================================================
 *
 * File:         test_fuzz.cpp
 * Module:       Host tests / the parsers that take bytes from strangers
 *
 * Purpose:      Throw junk at every parser a remote caller, a serial cable, a
 *               radio or an uploaded zip can reach, with fixed seeds, under
 *               AddressSanitizer and UBSan (host/Makefile builds it with
 *               both, always). The sanitisers are the main check; the few
 *               asserted ones are the bounds each parser promises.
 *
 * Libraries:    none
 * Targets:      the Linux host build only
 * See also:     src/core/telnet.cpp, detect.cpp, term.cpp, codes.cpp,
 *               improv.cpp, ziparc.cpp, link.cpp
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

#include "../src/core/codes.h"
#include "../src/core/crc32.h"
#include "../src/core/detect.h"
#include "../src/core/editor.h"
#include "../src/core/improv.h"
#include "../src/core/link.h"
#include "../src/core/space.h"
#include "../src/core/sysconfig.h"
#include "../src/core/telnet.h"
#include "../src/core/users.h"
#include "../src/core/ziparc.h"
#include "../src/platform/platform.h"

#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>
#include <sys/stat.h>
#include <unistd.h>

// What the zip reader asks of the rest of the board, answered with nothing:
// the reader is what is under test, not the accounts.
namespace users {
void reindex() {}
void restored() {}
uint16_t statsMigrate() { return 0; }
int  validateFile(const char*, Issues&) { return 0; }
bool validHandle(const char*) { return true; }
uint8_t landFromKey(const char*) { return 0; }
}
namespace space {
Fig  get(plat::Part) { return Fig(); }
void stale(plat::Part) {}
}
namespace board { void silentTick(uint32_t, bool) {  } }
namespace plat { uint8_t hostRadioSockets() { return {}; } }
void sdSeededMark(const char* (*)(void*, uint8_t), void*) {}

namespace {
int g_pass = 0, g_fail = 0;
void check(const char* what, bool ok) {
    printf("  %s  %s\n", ok ? "PASS" : "FAIL", what);
    ok ? ++g_pass : ++g_fail;
}

struct Rand {
    uint64_t s;
    explicit Rand(uint64_t seed) : s(seed) {}
    uint32_t next() { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return static_cast<uint32_t>(s >> 11); }
    uint32_t below(uint32_t n) { return next() % n; }
};

struct Sink : ByteSink {
    std::string got;
    bool put(const uint8_t* d, size_t n) override { got.append(reinterpret_cast<const char*>(d), n); return true; }
};

// ---- telnet ---------------------------------------------------------------
void telnet() {
    Rand r(0x7E1);
    // Bytes telnet gives a meaning to, far more often than chance would.
    static const uint8_t kHot[] = { 255, 255, 255, 250, 240, 251, 252, 253, 254, 31, 0, 1, 3, 13, 10, 244, 243 };
    bool bounded = true, sized = true, replies = true;
    for (int round = 0; round < 4000; ++round) {
        Telnet tn;
        tn.reset();
        if (r.below(8) == 0) tn.setEnabled(false);
        for (int chunk = 0; chunk < 24; ++chunk) {
            Sink sink;
            if (r.below(10) == 0) tn.setBinary(sink, r.below(2) != 0);
            sink.got.clear();
            const size_t n = 1 + r.below(BBS_RX_CHUNK);
            std::unique_ptr<uint8_t[]> in(new uint8_t[n]), out(new uint8_t[n]);   // out is exactly n
            for (size_t i = 0; i < n; ++i)
                in[i] = r.below(2) ? kHot[r.below(sizeof(kHot))] : static_cast<uint8_t>(r.next());
            const size_t m = tn.filter(in.get(), n, out.get(), sink);
            if (m > n) bounded = false;
            if (sink.got.size() > n * 3) replies = false;
            if (tn.cols() && tn.cols() < 20) sized = false;
            if (tn.rows() && tn.rows() < 5)  sized = false;
        }
    }
    check("telnet: never more out than in", bounded);
    check("telnet: replies bounded by what was asked", replies);
    check("telnet: a window size is 0 or something the board can draw", sized);

    // Every size, whole and split at every byte.
    bool sizes = true;
    static const uint16_t kW[] = { 0, 1, 2, 19, 20, 40, 80, 132, 255, 256, 65535 };
    for (uint16_t w : kW) for (uint16_t h : kW) for (size_t cut = 0; cut < 14; ++cut) {
        std::string s("\xff\xfa\x1f", 3);
        const uint8_t four[4] = { static_cast<uint8_t>(w >> 8), static_cast<uint8_t>(w),
                                  static_cast<uint8_t>(h >> 8), static_cast<uint8_t>(h) };
        for (uint8_t b : four) {
            s += static_cast<char>(b);
            if (b == 255) s += static_cast<char>(b);
        }
        s += "\xff\xf0";
        Telnet tn;
        tn.reset();
        Sink sink;
        uint8_t out[32];
        const size_t a = cut < s.size() ? cut : s.size();
        tn.filter(reinterpret_cast<const uint8_t*>(s.data()), a, out, sink);
        tn.filter(reinterpret_cast<const uint8_t*>(s.data()) + a, s.size() - a, out, sink);
        const unsigned wantW = !w ? 0 : w < 20 ? 20 : w > 255 ? 255 : w;
        const unsigned wantH = !h ? 0 : h < 5 ? 5 : h > 255 ? 255 : h;
        if (tn.cols() != wantW || tn.rows() != wantH) sizes = false;
    }
    check("telnet: every window size, split anywhere, held to 20..255 x 5..255", sizes);

    // A caller who hangs up in the middle of a transfer.
    Telnet tn;
    tn.reset();
    Sink sink;
    uint8_t out[8];
    const uint8_t will[] = { 255, 251, 0 };
    tn.setBinary(sink, true);
    tn.filter(will, 3, out, sink);
    const bool was = tn.binary();
    tn.reset();
    const uint8_t crlf[] = { 'x', 13, 10, 'y' };
    check("telnet: the next caller on a node is not left in binary",
          was && !tn.binary() && tn.filter(crlf, 4, out, sink) == 3);
    tn.filter(will, 3, out, sink);
    check("telnet: nor put back in it by offering", !tn.binary());
}

// ---- detection ------------------------------------------------------------
void detect() {
    Rand r(0xDE7);
    static const uint8_t kHot[] = { 0x1B, '[', ';', '0', '9', 'R', '4', '8', 0x14, 0x08, 0x7F, 13, 10, 0 };
    bool sane = true, ends = true;
    for (int round = 0; round < 20000; ++round) {
        Detector d;
        Sink sink;
        uint32_t now = r.next();
        const uint32_t t0 = now;
        d.start(now);
        Detector::Result res = Detector::Result::Pending;
        // The longest anyone can hold a node here is the prompts' own time:
        // three tries and the columns.
        while (res == Detector::Result::Pending && now - t0 < 6u * BBS_KEY_PROMPT_MS) {
            now += r.below(8) ? r.below(300) : r.below(BBS_KEY_PROMPT_MS - 1);
            res = d.tick(now, sink);
            if (res == Detector::Result::Pending) res = d.feed(kHot[r.below(sizeof(kHot))], now, sink);
        }
        if (res == Detector::Result::Pending) ends = false;
        if (res == Detector::Result::Done && ((d.cols() != 40 && d.cols() != 80) || d.rows() < 24)) sane = false;
    }
    check("detect: always a real terminal", sane);
    check("detect: always over inside six minutes, whatever is typed", ends);

    // A key that is neither 4 nor 8, once a minute.
    Detector d;
    Sink sink;
    uint32_t now = 1000;
    d.start(now);
    d.probeNow(now, sink);
    now += BBS_DETECT_TIMEOUT_MS + 1;
    d.tick(now, sink);
    d.feed(0x14, now, sink);
    Detector::Result res = Detector::Result::Pending;
    for (int i = 0; i < 20 && res == Detector::Result::Pending; ++i) {
        now += BBS_KEY_PROMPT_MS - 1000;
        res = d.tick(now, sink);
        if (res == Detector::Result::Pending) d.feed('x', now, sink);
    }
    check("detect: junk at 40 OR 80 does not buy another minute each time", res == Detector::Result::Timeout);
}

// ---- keys, the line editor ------------------------------------------------
struct KeyTo { LineEditor* ed; Term* t; Sink* o; bool ok; };
void onKey(void* ctx, int k) {
    KeyTo& c = *static_cast<KeyTo*>(ctx);
    if (k < 0 || k > 0x1FF) c.ok = false;
    if (c.ed->active()) c.ed->key(k, *c.t, *c.o);
    if (strlen(c.ed->text()) > BBS_LINE_MAX) c.ok = false;
}
void keys() {
    Rand r(0x4E7);
    bool ok = true;
    static const uint8_t kHot[] = { 0x1B, 0x1B, '[', '[', 'O', '9', '9', ';', '~', 'A', 'B', 'Z', 8, 13, 3, 0x9B, 0xFF };
    static const TermType kT[] = { TermType::Ansi, TermType::Ascii, TermType::Pet40, TermType::Pet80 };
    for (int round = 0; round < 3000; ++round) {
        Term t;
        const TermType ty = kT[r.below(4)];
        t.setType(ty, ty == TermType::Ansi ? (r.below(2) ? Charset::Utf8 : Charset::Cp437)
                    : ty == TermType::Ascii ? Charset::Ascii : Charset::Petscii, 80, 24);
        LineEditor ed;
        Sink sink;
        KeyTo c{ &ed, &t, &sink, true };
        for (int i = 0; i < 400; ++i) {
            if (!ed.active()) ed.begin(static_cast<uint8_t>(r.next()), static_cast<uint8_t>(r.next()));
            t.feed(r.below(2) ? kHot[r.below(sizeof(kHot))] : static_cast<uint8_t>(r.next()), onKey, &c);
            if (r.below(20) == 0) t.idle(onKey, &c);
        }
        ok = ok && c.ok;
    }
    check("keys: any bytes into a line editor stay inside its line", ok);
}

// ---- inline codes ---------------------------------------------------------
void inlineCodes() {
    Rand r(0xC0DE);
    static const char* const kBits[] = { "@", "@@", ":", " ", "\n", "@RED@", "@N@", "@BLINK:", "@SCRAMBLE:abc def@",
        "@TYPE:x@", "@OOPS:oh@", "@RULE@", "@BELL@", "@SPIN@", "@BOARD@", "@TIME@", "\xC2\xB5", "\xFF", "word",
        "a-long-word-that-goes-on" };
    bool fits = true, ends = true;
    for (int round = 0; round < 6000; ++round) {
        std::string s;
        const int parts = 1 + static_cast<int>(r.below(60));
        for (int i = 0; i < parts; ++i) s += kBits[r.below(sizeof(kBits) / sizeof(kBits[0]))];
        std::unique_ptr<char[]> src(new char[s.size() + 1]);          // so a read past the end is seen
        memcpy(src.get(), s.c_str(), s.size() + 1);
        const uint8_t cols = static_cast<uint8_t>(1 + r.below(255));
        const size_t cap = 64 + r.below(200);
        std::unique_ptr<char[]> out(new char[cap]);
        Term t;
        t.setType(TermType::Ansi, Charset::Utf8, cols, 24);
        auto tl = std::make_unique<Timeline>();
        codes::Painter p;
        p.begin(Color::Grey, true);
        const char* q = src.get();
        size_t rows = 0;
        while ((q = codes::wrap(q, out.get(), cap, cols, p)) != nullptr && rows <= s.size() + 1) {
            ++rows;
            if (strlen(out.get()) >= cap) fits = false;
            codes::row(t, *tl, out.get(), cols, p);
            tl->clear();
        }
        if (rows > s.size() + 1) ends = false;
        codes::plain(src.get(), out.get(), cap);
        if (strlen(out.get()) >= cap) fits = false;
    }
    check("codes: every row inside its buffer", fits);
    check("codes: the wrap always gets to the end", ends);
}

// ---- Improv ---------------------------------------------------------------
void improvBytes() {
    Rand r(0x1337);
    bool ok = true;
    int packets = 0;
    improv::Parser ps;
    for (int round = 0; round < 60000; ++round) {
        uint8_t data[255];
        const uint8_t len = static_cast<uint8_t>(r.below(4) ? r.below(40) : r.below(256));
        for (uint8_t i = 0; i < len; ++i)
            data[i] = r.below(2) ? static_cast<uint8_t>(r.below(40)) : static_cast<uint8_t>(r.next());
        uint8_t f[300];
        size_t n = improv::frame(f, sizeof(f), improv::T_RPC, data, len);
        if (r.below(4) == 0 && n) f[r.below(static_cast<uint32_t>(n))] = static_cast<uint8_t>(r.next());
        for (size_t i = 0; i < n; ++i) if (ps.feed(f[i]) == improv::Parser::Res::Packet) ++packets;
        // The payload on a heap of exactly its size, so an overread shows.
        std::unique_ptr<uint8_t[]> d(new uint8_t[len ? len : 1]);
        memcpy(d.get(), data, len);
        uint8_t cmd = 0, plen = 0;
        const uint8_t* pay = nullptr;
        if (improv::parseRpc(d.get(), len, cmd, pay, plen)) {
            char ssid[33], pass[65];
            if (improv::parseWifi(pay, plen, ssid, sizeof(ssid), pass, sizeof(pass)) &&
                (strlen(ssid) > 32 || strlen(pass) > 64)) ok = false;
        }
    }
    check("improv: names and passwords stay inside their buffers", ok);
    check("improv: and whole packets still got through", packets > 1000);
}

// ---- the link -------------------------------------------------------------
struct Quiet : ulink::Io {
    Rand r{ 99 };
    uint32_t now = 1000;
    std::vector<uint8_t> next;
    ulink::Mac from;
    bool send(const ulink::Mac*, const uint8_t*, size_t) override { return true; }
    bool idle() override { return true; }
    size_t recv(uint8_t* out, size_t cap, ulink::Mac& f, int8_t& rssi) override {
        if (next.empty()) return 0;
        const size_t n = next.size() < cap ? next.size() : cap;
        memcpy(out, next.data(), n);
        next.clear();
        f = from;
        rssi = -40;
        return n;
    }
    uint32_t millis() override { return now; }
    uint32_t micros() override { return now * 1000; }
    void random(uint8_t* o, size_t n) override { for (size_t i = 0; i < n; ++i) o[i] = static_cast<uint8_t>(r.next()); }
    uint8_t channel() override { return 6; }
    void setChannel(uint8_t) override {}
    uint32_t unixTime() override { return 1790000000u; }
};
bool g_nobody = true;
void linkFrames() {
    Rand r(0x11A);
    for (ulink::Role role : { ulink::Role::Host, ulink::Role::Peer }) {
        Quiet io;
        std::vector<uint8_t> win(16 * ulink::kPayloadMax);
        ulink::Events ev;
        ev.message = [](void*, uint8_t, uint16_t, uint8_t, uint8_t, const uint8_t*, size_t) { g_nobody = false; return true; };
        ev.paired = [](void*, uint8_t, const ulink::PairInfo&) { g_nobody = false; };
        ulink::Engine e(role, io, ev, 16, win.data());
        const uint8_t mac[6] = { 2, 0, 0, 0, 0, 7 };
        memcpy(io.from.b, mac, 6);
        uint8_t key[linkcrypto::kKey];
        for (uint8_t& b : key) b = 0x5A;
        e.addPeer(io.from, key, 0);
        static const uint8_t kTypes[] = { 1, 2, 3, 4, 5, 6, 7, 8, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25 };
        for (int i = 0; i < 30000; ++i) {
            if (i % 500 == 0) {
                if (role == ulink::Role::Host) e.openPairing(60000);
                else e.startPairing(1, "fuzz", "1");
            }
            ulink::Header h;
            h.family  = static_cast<uint8_t>(r.below(3) ? 0 : r.below(5));
            h.type    = kTypes[r.below(sizeof(kTypes))];
            h.flags   = static_cast<uint8_t>(r.below(5) ? 0 : r.next());
            h.session = static_cast<uint16_t>(r.next());
            h.seq     = static_cast<uint16_t>(r.below(3));
            h.frag    = static_cast<uint16_t>(r.below(4) ? 0 : r.next());
            h.nfrag   = static_cast<uint16_t>(r.below(4) ? 1 : r.next());
            h.chan    = static_cast<uint8_t>(r.next());
            h.len     = static_cast<uint8_t>(r.below(ulink::kPayloadMax + 1));
            std::vector<uint8_t> f(ulink::kHdr + h.len);
            for (size_t k = ulink::kHdr; k < f.size(); ++k) f[k] = static_cast<uint8_t>(r.next());
            ulink::packHeader(h, f.data());
            h.crc = ulink::frameCrc(f.data(), f.data() + ulink::kHdr, h.len);
            ulink::packHeader(h, f.data());
            if (r.below(8) == 0) f.resize(r.below(static_cast<uint32_t>(f.size() + 1)));
            if (h.flags & ulink::F_SEC) f.resize(f.size() + ulink::kTag, 0xA5);
            io.next = f;
            io.now += r.below(40);
            io.from.b[5] = static_cast<uint8_t>(r.below(3) ? 7 : r.next());
            e.poll();
            if (i % 4096 == 0 && e.pairComputeWanted()) e.pairCompute();
        }
    }
    check("link: no forged frame is ever a message or a pairing", g_nobody);
}

// ---- zip ------------------------------------------------------------------
void p16(std::string& s, uint32_t v) { s += static_cast<char>(v); s += static_cast<char>(v >> 8); }
void p32(std::string& s, uint32_t v) { p16(s, v & 0xFFFF); p16(s, v >> 16); }
struct Ent { std::string name, data; };
std::string makeZip(const std::vector<Ent>& es) {
    std::string z, cd;
    for (const Ent& e : es) {
        const uint32_t off = static_cast<uint32_t>(z.size());
        const uint32_t crc = crc32::update(0, reinterpret_cast<const uint8_t*>(e.data.data()), e.data.size());
        std::string mid;
        p16(mid, 20); p16(mid, 0); p16(mid, 0); p16(mid, 0); p16(mid, 0);
        p32(mid, crc); p32(mid, static_cast<uint32_t>(e.data.size())); p32(mid, static_cast<uint32_t>(e.data.size()));
        p16(mid, static_cast<uint32_t>(e.name.size())); p16(mid, 0);
        p32(z, 0x04034b50); z += mid; z += e.name; z += e.data;
        p32(cd, 0x02014b50); p16(cd, 20); cd += mid;
        p16(cd, 0); p16(cd, 0); p16(cd, 0); p32(cd, 0); p32(cd, off); cd += e.name;
    }
    const uint32_t at = static_cast<uint32_t>(z.size());
    z += cd;
    p32(z, 0x06054b50); p16(z, 0); p16(z, 0);
    p16(z, static_cast<uint32_t>(es.size())); p16(z, static_cast<uint32_t>(es.size()));
    p32(z, static_cast<uint32_t>(cd.size())); p32(z, at); p16(z, 0);
    return z;
}
std::string g_dir;
int unpack(const std::string& z) {              // entries accepted, -1 the zip refused
    const std::string path = g_dir + "/up.zip", stage = g_dir + "/stage";
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return -2;
    fwrite(z.data(), 1, z.size(), f);
    fclose(f);
    static ziparc::ZipImport imp;
    char err[96];
    int n = -1;
    if (imp.open(path.c_str(), err, sizeof(err), ziparc::ZipImport::Mode::Full, stage.c_str())) {
        int guard = 0;
        while (imp.step() && ++guard < 1000) {}
        n = imp.report().accepted;
    }
    imp.discard();
    return n;
}
void zips() {
    char tmpl[] = "/tmp/bbsfuzzXXXXXX";
    g_dir = mkdtemp(tmpl);
    const std::string body(700, 'x');
    const std::vector<Ent> good = { { "screens/welcome.asc", body }, { "screens/busy.ans", body }, { "info/3.txt", "hello\n" } };
    check("zip: a good one is taken whole", unpack(makeZip(good)) == 3);

    // **A catch.** The header says how long a name is, up to 65,535, and all
    // of it was read into 256 bytes of static RAM.
    for (size_t len : { size_t(255), size_t(256), size_t(300), size_t(5000), size_t(65535) }) {
        std::vector<Ent> es = good;
        es.insert(es.begin() + 1, { std::string(len, 'A'), "junk" });
        char what[80];
        snprintf(what, sizeof(what), "zip: a %u byte name is refused, the rest taken", static_cast<unsigned>(len));
        check(what, unpack(makeZip(es)) == 3);
    }

    // Paths that would leave the staging folder. Among good files, because a
    // folder every entry shares is taken off the front: "../users.txt" alone
    // is users.txt, which is inside.
    static const char* const kEvil[] = { "../users.txt", "screens/../../x.asc", "/etc/x.asc", "screens/..\\x.asc",
        "c:/x.asc", "screens//x.asc", "screens/a/b.asc", "info/../3.txt", "info/33.txt", "screens/.asc",
        "Screens\\..\\..\\up.asc" };
    bool none = true;
    for (const char* name : kEvil) {
        std::vector<Ent> es = good;
        es.push_back({ name, body });
        if (unpack(makeZip(es)) != 3) none = false;
    }
    check("zip: no path out of the staging folder", none);
    check("zip: a duplicate is taken once", unpack(makeZip({ good[0], good[0] })) == 1);

    Rand r(0x21B);
    const std::string base = makeZip(good);
    int taken = 0;
    for (int i = 0; i < 1500; ++i) {
        std::string z = base;
        const int hits = 1 + static_cast<int>(r.below(4));
        for (int k = 0; k < hits; ++k) {
            // Mostly the headers at the back, where the lies are told.
            const size_t at = r.below(4) ? z.size() - 1 - r.below(230) : r.below(static_cast<uint32_t>(z.size()));
            z[at] = static_cast<char>(r.below(3) ? r.next() : (r.below(2) ? 0xFF : 0));
        }
        if (r.below(12) == 0) z.resize(r.below(static_cast<uint32_t>(z.size())));
        if (unpack(z) > 0) ++taken;
    }
    check("zip: 1,500 damaged ones, and the undamaged parts still read", taken > 0);
    rmdir((g_dir + "/stage/screens").c_str());
    rmdir((g_dir + "/stage/info").c_str());
    rmdir((g_dir + "/stage").c_str());
    unlink((g_dir + "/up.zip").c_str());
    rmdir(g_dir.c_str());
}
} // namespace

int main() {
    telnet();
    detect();
    keys();
    inlineCodes();
    improvBytes();
    linkFrames();
    zips();
    printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
