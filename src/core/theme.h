/*
 * ===========================================================================
 *  µnleashed BBS
 *  Electronic freedom on a microcontroller.
 * ===========================================================================
 *
 * File:         src/core/theme.h
 * Module:       Core / themes (1.3.0)
 *
 * Purpose:      One set of colour roles for the terminal and the display
 *               (internal/tty-ux-themes-2026-10-01.md). A theme maps each
 *               of fourteen roles (title, head, rule, body, dim, value, key,
 *               action, handle, ident, up, warn, risk, busy) to an ANSI
 *               colour, a PETSCII colour and an RGB565 panel colour. Five
 *               are prebuilt (µnleashed, Amber terminal, Green phosphor,
 *               C64 blue, Hot Dog Stand) and a sixth, Custom, is one of the
 *               sixteen C64 names per role.
 *
 * Design:       Board-wide, never per caller (spec section 5): the board's
 *               look is its sysop's, and the panel cannot follow ten callers
 *               at once. The tables are const, in flash; what lives in RAM
 *               is the active theme's number, the fourteen Custom picks as
 *               nibbles (7 bytes) and a generation counter the panel compares
 *               to notice a change, since a core CONFIG
 *               page's save restarts no plugin.
 *
 *               Term::color is the door (term.cpp): the nine palette
 *               colours the board's own UI uses as meanings (Grey is body,
 *               DarkGrey is a note, Yellow a key and so on) are remapped
 *               through the theme, and the role values appended to Color
 *               name a role outright. Term::colorLiteral is the way round
 *               it, for what a caller or a sysop chose by name.
 *
 *               Every ANSI theme paints its background (Rob, 2026-12-22:
 *               the default paints black, because a board that never paints
 *               one shows PowerShell's blue through every line). The SGR is
 *               self-contained each time, SGR 0 first: SGR 27 is not
 *               honoured by ANSI.SYS or SyncTERM, and that bug has shipped.
 *
 * Libraries:    none
 * Targets:      ESP32-WROOM-32E (ESP-IDF 5.3.1) and the Linux host build
 * See also:     COMMANDS.md (CONFIG theme), SCREENS.md (role tokens)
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
#include "term.h"

namespace theme {

constexpr uint8_t kRoles   = 14;     // Color::Title .. Color::Busy
constexpr uint8_t kThemes  = 6;      // five prebuilt, then Custom
constexpr uint8_t kCustom  = 5;      // the index of Custom
constexpr uint8_t kPicks   = 7;      // fourteen nibbles

// One role's colours, resolved. ansiFg 0..7 with ansiBold; a bar paints
// its own background (ansiBarBg, 0..7) instead of the theme's. petColor is
// a palette index; petBar sends reverse on before it.
struct Ink {
    uint8_t  ansiFg;
    bool     ansiBold;
    bool     bar;
    uint8_t  ansiBarBg;
    uint8_t  petColor;
    bool     petBar;       // PETSCII reverse on for it (not always ANSI's bar)
    uint16_t rgb;          // RGB565, for the panel and the lights
};

// role: the active theme's colours for role r (0 = Title .. 13 = Busy)
Ink role(uint8_t r);

// roleOf: the role a palette colour stands for in the board's own UI, or
// 0xFF for the six that pass through as themselves (black, red, green,
// blue, orange, brown). Spec section 1, "How the board's own UI reaches
// the roles".
uint8_t roleOf(Color c);

// ansiBg: the background every ANSI SGR paints, 0..7 (40..47)
uint8_t ansiBg();

// Panel colours the roles do not carry (S3 display boards read them).
uint16_t panelBg();
uint16_t panelOff();
uint16_t barInk();

// The active theme, and the generation counter that moves when it does.
uint8_t  active();
uint32_t generation();

// set: make idx live (an out-of-range idx is µnleashed). picks is the
// seven Custom bytes, two roles a byte (role 2k in the low nibble); null
// keeps the current ones. Bumps the generation when anything changed.
void set(uint8_t idx, const uint8_t* picks);

// customPick / setPick: one role's Custom pick, in a seven-byte array
uint8_t customPick(const uint8_t* picks, uint8_t r);
void    setPick(uint8_t* picks, uint8_t r, uint8_t color);

// defaultPicks: the Custom picks that reproduce theme from's ANSI column,
// the nearest C64 name where none is exact (spec section 4, "Start").
void defaultPicks(uint8_t from, uint8_t* picks);

// Names. key is what the file holds ("unleashed"), name what a person
// reads ("µnleashed", UTF-8). byKey returns kThemes for an unknown word.
const char* key(uint8_t idx);
const char* name(uint8_t idx);
uint8_t     byKey(const char* word);

// roleKey / roleLabel: "title" (the file's theme_<role>) and the CONFIG
// label at 40 and 80, and the role's meaning for a status line (38 / 78).
const char* roleKey(uint8_t r);
const char* roleLabel(uint8_t r, bool wide);
const char* roleNote(uint8_t r, bool wide);

// hardOnBlue: one of the seven palette colours that vanish on a C64's
// stock blue screen (spec, defect 1): black, red, purple, blue, brown,
// orange, dark grey.
bool hardOnBlue(uint8_t color);

// Scoped: draw with another theme for the length of one synchronous call
// (CONFIG theme's preview), then put the board's back. The generation is
// not touched, so neither the panel nor the lights notice; and since the
// BBS loop is cooperative, no other caller's bytes are made while it holds.
class Scoped {
public:
    Scoped(uint8_t idx, const uint8_t* picks);
    ~Scoped();
private:
    uint8_t was_;
    uint8_t picks_[kPicks];
};

} // namespace theme
