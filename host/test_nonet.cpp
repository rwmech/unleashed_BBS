/*
 * ===========================================================================
 *  µnleashed BBS
 *  Electronic freedom on a microcontroller.
 * ===========================================================================
 *
 * File:         host/test_nonet.cpp
 * Module:       Host tests / starting without a network (1.3.0)
 *
 * Purpose:      core/nonet.h with no board in it: when a board with a serial
 *               or radio line may start before its network, and which lines of
 *               system.cfg make it such a board. src/main.cpp asks the same
 *               functions and cannot be compiled here.
 *
 * Libraries:    none
 * Targets:      Linux host build
 * See also:     src/core/nonet.h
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

#include <cstdio>
#include <cstdint>
#include <cstring>
#include "core/nonet.h"

namespace {

int g_pass = 0, g_fail = 0;

void check(const char* name, bool ok) {
    std::printf("  %s  %s\n", ok ? "PASS" : "FAIL", name);
    ok ? ++g_pass : ++g_fail;
}

struct Kv { const char* sec; const char* key; const char* val; };

// set: configured() over a made-up system.cfg.
template <size_t N>
bool set(const Kv (&kv)[N]) {
    return nonet::configured([&](const char* name, void (*fn)(void*, const char*, const char*), void* ctx) {
        for (const Kv& k : kv) if (!strcmp(k.sec, name)) fn(ctx, k.key, k.val);
    });
}

}  // namespace

int main() {
    using nonet::decide;
    using nonet::Step;
    using nonet::kGraceMs;
    std::printf("nonet: when to start\n");
    check("the network up starts at once", decide(true, false, false, 0) == Step::Online);
    check("and a stream line changes nothing about that", decide(true, true, true, kGraceMs * 4) == Step::Online);
    check("no stream line waits for ever", decide(false, false, false, 0xFFFFFFFFu) == Step::Wait);
    check("a stream line gives the network the whole grace", decide(false, true, false, kGraceMs - 1) == Step::Wait);
    check("and then starts without it", decide(false, true, false, kGraceMs) == Step::Without);
    check("but not over a BOOT hold or an Improv trial", decide(false, true, true, kGraceMs * 2) == Step::Wait);

    std::printf("nonet: what is a stream line\n");
    const Kv none[]    = { { "chat", "enabled", "yes" } };
    const Kv bridge[]  = { { "serial", "enabled", "yes" }, { "serial", "mode", "bridge" } };
    const Kv noMode[]  = { { "serial", "enabled", "yes" }, { "serial", "rx", "16" } };
    const Kv off[]     = { { "serial", "enabled", "no" }, { "serial", "mode", "caller" } };
    const Kv caller[]  = { { "serial", "mode", "Caller" }, { "serial", "enabled", "on" } };
    check("neither plugin named: no", !set(none));
    check("the serial bridge is not one", !set(bridge));
    check("nor serial with no mode, which is the bridge", !set(noMode));
    check("nor a caller line switched off", !set(off));
    check("the caller line is", set(caller));
    const Kv ham[]     = { { "hamradio", "enabled", "1" }, { "hamradio", "call", "N0CALL-10" }, { "hamradio", "lines", "2" } };
    const Kv noCall[]  = { { "hamradio", "enabled", "yes" }, { "hamradio", "call", "" }, { "hamradio", "lines", "2" } };
    const Kv noLines[] = { { "hamradio", "enabled", "yes" }, { "hamradio", "call", "N0CALL-10" } };
    const Kv lines0[]  = { { "hamradio", "enabled", "yes" }, { "hamradio", "call", "N0CALL-10" }, { "hamradio", "lines", "0" } };
    const Kv hamOff[]  = { { "hamradio", "call", "N0CALL-10" }, { "hamradio", "lines", "2" } };
    check("a TNC with a callsign and lines is", set(ham));
    check("not without a callsign", !set(noCall));
    check("nor with no lines set, or 0", !set(noLines) && !set(lines0));
    check("nor switched off, which is how it ships", !set(hamOff));

    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
