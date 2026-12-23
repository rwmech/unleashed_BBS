/*
 * ===========================================================================
 *  µnleashed BBS
 *  Electronic freedom on a microcontroller.
 * ===========================================================================
 *
 * File:         src/core/nonet.h
 * Module:       Core / starting the board where there is no network
 *
 * Purpose:      When the BBS may start before Wi-Fi or Ethernet has come up.
 *
 *                  A caller on the serial caller line or on a TNC needs no
 *                  network, and a radio board may live where there is no
 *                  router at all. The start waited for one for ever, so such
 *                  a board answered nobody. With a stream line switched on in
 *                  system.cfg it now waits kGraceMs and starts without; the
 *                  network services follow when the network does.
 *
 *                  With no stream line set the wait is unchanged: nobody
 *                  could call the board without a network anyway.
 *
 *                  Only the decision and what counts as "switched on" are
 *                  here, with no platform in them, so host/test_nonet.cpp can
 *                  drive every case. src/main.cpp and host/main_host.cpp both
 *                  ask it.
 *
 * Interfaces:   nonet::decide(), nonet::configured()
 *
 * Libraries:    none
 * Targets:      ESP32 / ESP32-S3 (ESP-IDF 5.3.1) and the Linux host build
 * See also:     src/main.cpp (bbsTask), src/core/line.h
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
#include <cstdlib>
#include <cstring>
#include <strings.h>

namespace nonet {

// kGraceMs: how long the network gets first. A home router answers Wi-Fi in
// 2 to 5 s, and a board with a wired port gives the wire 10 s before Wi-Fi
// dials, so 15 s means a board that has a network starts exactly as it
// always did, and one that has none is on the air before anybody wonders.
constexpr uint32_t kGraceMs = 15000;

enum class Step : uint8_t {
    Wait,       // keep waiting for the network
    Online,     // it is up: start as always
    Without,    // it is not, and a stream line is set: start anyway
};

// decide: one look, every pass of the wait. busy holds an early start back
// while something at the board needs the wait's quick polling: a BOOT hold
// being timed, or Improv trying a network or scanning. Starting the BBS and
// its plugins keeps the task away for a second or more.
inline Step decide(bool up, bool stream, bool busy, uint32_t waitedMs) {
    if (up) return Step::Online;
    return stream && !busy && waitedMs >= kGraceMs ? Step::Without : Step::Wait;
}

// Stream: what the two sections say, as far as this question goes. Whether
// the pins are good stays the plugins' business: one that refuses to start
// leaves a board that waits for its network with its lights on, no worse.
struct Stream {
    bool serialOn  = false;     // [plugin:serial] enabled
    bool caller    = false;     //   and mode = caller, not the bridge
    bool hamOn     = false;     // [plugin:hamradio] enabled
    bool call      = false;     //   with a station callsign
    bool lines     = false;     //   and at least one line for callers
};

// yes: the plugin loader's own reading of enabled (plugin.cpp, scan).
inline bool yes(const char* v) {
    return !strcasecmp(v, "yes") || !strcasecmp(v, "on") || !strcmp(v, "1");
}

inline void serialKey(void* ctx, const char* key, const char* v) {
    Stream& s = *static_cast<Stream*>(ctx);
    if      (!strcasecmp(key, "enabled")) s.serialOn = yes(v);
    else if (!strcmp(key, "mode"))        s.caller   = !strcasecmp(v, "caller");
}

inline void hamKey(void* ctx, const char* key, const char* v) {
    Stream& s = *static_cast<Stream*>(ctx);
    if      (!strcasecmp(key, "enabled")) s.hamOn = yes(v);
    else if (!strcmp(key, "call"))        s.call  = v[0] != '\0';
    else if (!strcmp(key, "lines"))       s.lines = strtoul(v, nullptr, 10) > 0;
}

inline bool line(const Stream& s) {
    return (s.serialOn && s.caller) || (s.hamOn && s.call && s.lines);
}

// configured: is a stream line switched on. keys(name, fn, ctx) gives fn
// every key of that plugin's section (plugins::forEachKey by name), so this
// header needs no plugin code. It reads system.cfg: ask once, not per pass.
template <typename Keys>
bool configured(Keys keys) {
    Stream s;
    keys("serial", serialKey, &s);
    keys("hamradio", hamKey, &s);
    return line(s);
}

} // namespace nonet
