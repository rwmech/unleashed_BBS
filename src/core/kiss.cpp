/*
 * ===========================================================================
 *  µnleashed BBS
 *  Electronic freedom on a microcontroller.
 * ===========================================================================
 *
 * File:         src/core/kiss.cpp
 * Module:       Core / KISS framing for a packet radio TNC
 *
 * Purpose:      See kiss.h.
 *
 * Interfaces:   kiss::encode, kiss::Decoder, kiss::Ear, kiss::initSteps,
 *               parseCustom
 * Depends on:   nothing
 * Libraries:    none (libc)
 * Targets:      ESP32-WROOM-32E (ESP-IDF 5.3.1) and the Linux host build
 * See also:     kiss.h, HAM.md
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
#include "kiss.h"

#include <cstring>
#include <strings.h>

namespace kiss {

const uint8_t kExit[3] = { FEND, CMD_RETURN, FEND };

namespace {

// put: one byte, escaped. False when it does not fit.
bool put(uint8_t c, uint8_t* out, size_t cap, size_t& at) {
    if (c == FEND || c == FESC) {
        if (at + 2 > cap) return false;
        out[at++] = FESC;
        out[at++] = (c == FEND) ? TFEND : TFESC;
        return true;
    }
    if (at + 1 > cap) return false;
    out[at++] = c;
    return true;
}

} // namespace

size_t encode(uint8_t port, uint8_t cmd, const uint8_t* data, size_t n,
              uint8_t* out, size_t cap) {
    size_t at = 0;
    if (cap < 3) return 0;
    out[at++] = FEND;
    const uint8_t cb = (cmd == CMD_RETURN) ? static_cast<uint8_t>(CMD_RETURN)
                                           : static_cast<uint8_t>(((port & 0x0F) << 4) | (cmd & 0x0F));
    if (!put(cb, out, cap, at)) return 0;
    for (size_t i = 0; i < n; ++i)
        if (!put(data[i], out, cap, at)) return 0;
    if (at + 1 > cap) return 0;
    out[at++] = FEND;
    return at;
}

bool Decoder::push(uint8_t c) {
    if (c == FEND) {
        const bool had = in_ && haveCmd_ && !bad_;
        const uint16_t got = len_;
        // Whatever happens, the next byte starts a new frame.
        in_ = true;
        haveCmd_ = false;
        esc_ = false;
        len_ = 0;
        if (bad_) { bad_ = false; ++errors_; return false; }
        if (!had) return false;          // FEND FEND, or the very first FEND
        outLen_ = got;
        ++frames_;
        return true;
    }
    if (!in_ || bad_) return false;      // outside a frame, or dropping one
    if (esc_) {
        esc_ = false;
        if (c == TFEND)      c = FEND;
        else if (c == TFESC) c = FESC;
        else { bad_ = true; return false; }   // a FESC before anything else
    } else if (c == FESC) {
        esc_ = true;
        return false;
    }
    if (!haveCmd_) {
        cmdByte_ = c;
        haveCmd_ = true;
        return false;
    }
    if (len_ >= kMaxFrame) { bad_ = true; return false; }
    buf_[len_++] = c;
    return false;
}

namespace {

} // namespace

Said Ear::push(uint8_t c) {
    memmove(tail_, tail_ + 1, sizeof(tail_) - 1);
    tail_[7] = static_cast<char>(c & 0x7F);
    if (!memcmp(tail_ + 4, "cmd:", 4))     return Said::Prompt;
    if (!memcmp(tail_ + 1, "PRESS (", 7))  return Said::Baud;
    if (!memcmp(tail_, "CALLSIGN", 8))     return Said::Call;
    return Said::Nothing;
}

namespace {

// The presets. Every one starts with C0 FF C0 and a pause, so a TNC already
// in KISS from an earlier start goes back to its command prompt and reads
// the lines as commands; a TNC already at its prompt answers "?EH" to the
// three bytes, which is harmless. Then Ctrl-C and a CR: Ctrl-C takes a TNC
// out of converse mode into command mode, and the CR gets a fresh prompt.
#define K_STR(s) s, static_cast<uint8_t>(sizeof(s) - 1)

// A Kantronics, from the KPC-3 Plus manual (Rev H; pages in HAM.md):
//   - The third step waits for "cmd:" and up to 40 s for it, because a unit
//     fresh from the factory first goes round its speeds asking for a "*",
//     then asks for a callsign. The ham plugin answers both (Ear above).
//   - INTFACE TERMINAL, because it ships as NEWUSER, a set of 22 commands
//     that XFLOW is not known to be in. It holds without a RESET.
//   - XFLOW OFF, because it ships ON: with it a 0x13 in a frame would stop
//     the TNC's output, and users report it starting the unit's late packets.
//   - INTFACE KISS only takes hold at the RESET, and is kept over a power
//     cycle. In KISS nothing is printed, so the last wait is a plain one,
//     and a prompt heard during it means the unit is not in KISS.
const Step kKantronics[] = {
    { "\xC0\xFF\xC0",               3, false,   700 },
    { K_STR("\x03\r"),                false,   500 },
    { K_STR("\r"),                    true,  40000 },
    { K_STR("INTFACE TERMINAL\r"),    true,   1500 },
    { K_STR("XFLOW OFF\r"),           true,   1500 },
    { K_STR("INTFACE KISS\r"),        true,   1500 },
    { K_STR("RESET\r"),               false,  3000 },
};

const Step kTnc2[] = {
    { "\xC0\xFF\xC0",     3, false, 700 },
    { K_STR("\x03\r"),      false, 500 },
    { K_STR("\r"),          false, 500 },
    { K_STR("KISS ON\r"),   false, 700 },
    { K_STR("RESTART\r"),   false, 3000 },
};

#undef K_STR

} // namespace

const Step* initSteps(Model m, uint8_t& count) {
    switch (m) {
    case Model::Kantronics: count = sizeof(kKantronics) / sizeof(kKantronics[0]); return kKantronics;
    case Model::Tnc2:       count = sizeof(kTnc2) / sizeof(kTnc2[0]);             return kTnc2;
    default:                count = 0;                                           return nullptr;
    }
}

const char* modelName(Model m) {
    switch (m) {
    case Model::Kantronics: return "kantronics";
    case Model::Tnc2:       return "tnc2";
    case Model::Custom:     return "custom";
    default:                return "kiss";
    }
}

bool modelFromText(const char* t, Model& out) {
    if (!t) return false;
    if (!strcasecmp(t, "kiss"))       { out = Model::Kiss;       return true; }
    if (!strcasecmp(t, "kantronics")) { out = Model::Kantronics; return true; }
    if (!strcasecmp(t, "tnc2"))       { out = Model::Tnc2;       return true; }
    if (!strcasecmp(t, "custom"))     { out = Model::Custom;     return true; }
    return false;
}

uint8_t parseCustom(const char* text, char* buf, size_t bufCap,
                    Step* steps, uint8_t maxSteps, uint16_t waitMs) {
    if (!text || !buf || bufCap == 0 || !steps || maxSteps == 0) return 0;
    uint8_t made = 0;
    size_t at = 0;
    const char* p = text;
    while (*p && made < maxSteps) {
        // One line: up to the next '|' or the end. Leading spaces go, so
        // "KISS ON | RESTART" reads as two clean commands.
        while (*p == ' ') ++p;
        const size_t start = at;
        bool any = false;
        while (*p && *p != '|') {
            char c = *p++;
            if (c == '^' && *p) {
                const char n = *p++;
                if (n == '^')      c = '^';
                else if (n == '[') c = 0x1B;
                else if ((n >= '@' && n <= '_') || (n >= 'a' && n <= 'z'))
                    c = static_cast<char>((n & 0x1F));
                else { c = '^'; --p; }          // not a control: keep the caret
            }
            if (at + 2 > bufCap) return made;   // leave room for the CR
            buf[at++] = c;
            any = true;
        }
        if (*p == '|') ++p;
        // Trailing spaces off the line before its CR.
        while (at > start && buf[at - 1] == ' ') --at;
        if (!any || at == start) { at = start; continue; }
        buf[at++] = '\r';
        steps[made].text   = buf + start;
        steps[made].len    = static_cast<uint8_t>(at - start);   // CONFIG's Init is 120 at most
        steps[made].prompt = false;
        steps[made].waitMs = waitMs;
        ++made;
    }
    return made;
}

size_t paramFrames(const Params& p, uint8_t port, uint8_t* out, size_t cap) {
    const uint8_t vals[5] = { p.txDelay, p.persist, p.slotTime, p.txTail, p.duplex };
    const uint8_t cmds[5] = { CMD_TXDELAY, CMD_PERSIST, CMD_SLOTTIME, CMD_TXTAIL, CMD_DUPLEX };
    size_t at = 0;
    for (int i = 0; i < 5; ++i) {
        const size_t w = encode(port, cmds[i], &vals[i], 1, out + at, cap - at);
        if (!w) return 0;
        at += w;
    }
    return at;
}

} // namespace kiss
