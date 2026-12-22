/*
 * ===========================================================================
 *  µnleashed BBS
 *  Electronic freedom on a microcontroller.
 * ===========================================================================
 *
 * File:         src/core/theme.cpp
 * Module:       Core / themes (1.3.0)
 *
 * Purpose:      The theme tables and the active theme. See theme.h; the
 *               colours are the spec's, internal/tty-ux-themes-2026-10-01.md
 *               section 3, row for row, with their contrast measured there.
 *
 * Libraries:    none
 * Targets:      ESP32-WROOM-32E (ESP-IDF 5.3.1) and the Linux host build
 * See also:     src/core/term.cpp (Term::color, the door)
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

#include "theme.h"
#include <cstring>

namespace theme {
namespace {

// RGB565 from 0xRRGGBB, at compile time
constexpr uint16_t rgb(uint32_t c) {
    return static_cast<uint16_t>(((c >> 8) & 0xF800) | ((c >> 5) & 0x07E0) | ((c >> 3) & 0x001F));
}

// One role in a prebuilt theme, packed: four bytes in flash.
//   a: bits 0-2 ANSI foreground, bit 3 bold, bit 4 a bar, bits 5-7 its bg
//   p: bits 0-3 PETSCII palette colour, bit 4 a reverse bar
struct Packed { uint8_t a; uint8_t p; uint16_t rgb; };

constexpr uint8_t A(uint8_t fg, bool bold)             { return static_cast<uint8_t>(fg | (bold ? 8 : 0)); }
constexpr uint8_t BAR(uint8_t bg, uint8_t fg, bool b)  { return static_cast<uint8_t>(fg | (b ? 8 : 0) | 0x10 | (bg << 5)); }
constexpr uint8_t P(Color c)                           { return static_cast<uint8_t>(c); }
constexpr uint8_t PREV(Color c)                        { return static_cast<uint8_t>(static_cast<uint8_t>(c) | 0x10); }

// ANSI colour numbers, for reading the tables against the spec
enum : uint8_t { K = 0, R = 1, G = 2, Y = 3, B = 4, M = 5, C = 6, W = 7 };

struct Theme {
    const char* key;
    const char* name;
    Packed      roles[kRoles];
    uint8_t     bg;          // ANSI background, 0..7
    uint16_t    panelBg;
    uint16_t    panelOff;
    uint16_t    barInk;
};

using CC = Color;

// Role order: title head rule body dim value key action handle ident up
// warn risk busy (Color::Title .. Color::Busy).
const Theme kTable[kThemes - 1] = {
    { "unleashed", "\xC2\xB5nleashed", {
        { BAR(C, K, false), PREV(CC::Cyan),      rgb(0x182C78) },
        { A(C, true),       P(CC::Cyan),         rgb(0x4CE0E0) },
        { A(C, false),      P(CC::LightBlue),    rgb(0x2C2C38) },
        { A(W, false),      P(CC::LightGrey),    rgb(0xC8C8C8) },
        { A(K, true),       P(CC::Grey),         rgb(0x8A8A8A) },
        { A(W, true),       P(CC::White),        rgb(0xFFFFFF) },
        { A(Y, true),       P(CC::Yellow),       rgb(0xFFD35C) },
        { A(B, true),       P(CC::LightBlue),    rgb(0x7FD4FF) },
        { A(Y, false),      P(CC::Yellow),       rgb(0xE0A94E) },
        { A(M, true),       P(CC::LightBlue),    rgb(0xB48EF0) },
        { A(G, true),       P(CC::LightGreen),   rgb(0x5DDC7A) },
        { A(Y, false),      P(CC::Yellow),       rgb(0xE0A94E) },
        { A(R, true),       P(CC::LightRed),     rgb(0xE06C6C) },
        { A(Y, false),      P(CC::Yellow),       rgb(0xEF8B5A) },
      }, K, rgb(0x000000), rgb(0x14141B), rgb(0xC8C8C8) },
    { "amber", "Amber terminal", {
        { BAR(Y, K, false), PREV(CC::Yellow),    rgb(0x5A3C00) },
        { A(Y, true),       P(CC::White),        rgb(0xFFC833) },
        { A(Y, false),      P(CC::Yellow),       rgb(0x3A2800) },
        { A(Y, false),      P(CC::Yellow),       rgb(0xFFB000) },
        { A(K, true),       P(CC::Grey),         rgb(0x9A6A00) },
        { A(Y, true),       P(CC::White),        rgb(0xFFD480) },
        { A(Y, true),       P(CC::White),        rgb(0xFFE6A8) },
        { A(Y, false),      P(CC::Yellow),       rgb(0xFFB000) },
        { A(Y, true),       P(CC::White),        rgb(0xFFC040) },
        { A(Y, true),       P(CC::White),        rgb(0xFFD060) },
        { A(Y, true),       P(CC::White),        rgb(0xFFD060) },
        { A(Y, false),      P(CC::Yellow),       rgb(0xFF9A00) },
        { A(R, true),       P(CC::LightRed),     rgb(0xFF5A1A) },
        { A(Y, true),       P(CC::White),        rgb(0xFF8C00) },
      }, K, rgb(0x0A0700), rgb(0x1C1400), rgb(0xFFB000) },
    { "green", "Green phosphor", {
        { BAR(G, K, false), PREV(CC::LightGreen), rgb(0x0F4A1A) },
        { A(G, true),       P(CC::LightGreen),   rgb(0x66FF88) },
        { A(G, false),      P(CC::Green),        rgb(0x0E3A16) },
        { A(G, false),      P(CC::Green),        rgb(0x33DD55) },
        { A(K, true),       P(CC::Grey),         rgb(0x1E8A38) },
        { A(G, true),       P(CC::LightGreen),   rgb(0xAAFFBB) },
        { A(G, true),       P(CC::White),        rgb(0xDDFFDD) },
        { A(G, false),      P(CC::Green),        rgb(0x33DD55) },
        { A(G, true),       P(CC::LightGreen),   rgb(0x88FF99) },
        { A(G, true),       P(CC::LightGreen),   rgb(0xAAFFBB) },
        { A(G, true),       P(CC::LightGreen),   rgb(0x66FF88) },
        { A(G, true),       P(CC::LightGreen),   rgb(0xCCFF66) },
        { A(R, true),       P(CC::LightRed),     rgb(0xFF5040) },
        { A(G, true),       P(CC::LightGreen),   rgb(0xCCFF99) },
      }, K, rgb(0x000000), rgb(0x0A140C), rgb(0x33DD55) },
    { "c64", "C64 blue", {
        { BAR(C, B, false), PREV(CC::LightBlue), rgb(0x6C5EB5) },
        { A(C, true),       P(CC::Cyan),         rgb(0x88D8E8) },
        { A(B, true),       P(CC::LightBlue),    rgb(0x6C5EB5) },
        { A(B, true),       P(CC::LightBlue),    rgb(0xA69CE6) },
        { A(B, true),       P(CC::Grey),         rgb(0x8A8A8A) },
        { A(W, true),       P(CC::White),        rgb(0xFFFFFF) },
        { A(Y, true),       P(CC::Yellow),       rgb(0xEDF171) },
        { A(C, true),       P(CC::Cyan),         rgb(0x88D8E8) },
        { A(W, false),      P(CC::LightGrey),    rgb(0xC8C8C8) },
        { A(W, true),       P(CC::White),        rgb(0xFFFFFF) },
        { A(G, true),       P(CC::LightGreen),   rgb(0xA9FF9F) },
        { A(Y, true),       P(CC::Yellow),       rgb(0xEDF171) },
        { A(R, true),       P(CC::LightRed),     rgb(0xE08C8C) },
        { A(M, true),       P(CC::Yellow),       rgb(0xF0A0F0) },
      }, B, rgb(0x352879), rgb(0x2A2060), rgb(0xFFFFFF) },
    { "hotdog", "Hot Dog Stand", {
        { BAR(K, W, true),  PREV(CC::LightRed),  rgb(0xFF0000) },
        { A(W, true),       P(CC::White),        rgb(0xFF0000) },
        { A(K, false),      P(CC::Yellow),       rgb(0x000000) },
        { A(Y, true),       P(CC::Yellow),       rgb(0x000000) },
        { A(W, false),      P(CC::Grey),         rgb(0x808000) },
        { A(W, true),       P(CC::White),        rgb(0x800000) },
        { A(W, true),       P(CC::White),        rgb(0x0000FF) },
        { A(W, true),       P(CC::White),        rgb(0x0000FF) },
        { A(W, true),       P(CC::White),        rgb(0x800000) },
        { A(W, true),       P(CC::White),        rgb(0xFF0000) },
        { A(G, true),       P(CC::LightGreen),   rgb(0x008000) },
        { A(C, true),       P(CC::LightRed),     rgb(0x800000) },
        // Red cannot carry risk on a red screen: a black box, yellow text.
        { BAR(K, Y, true),  P(CC::LightRed),     rgb(0xFF0000) },
        { A(C, true),       P(CC::Yellow),       rgb(0x0000FF) },
      }, R, rgb(0xFFFF00), rgb(0x808000), rgb(0xFFFFFF) },
};

// A Custom pick through the same map a chat colour uses (term.cpp's
// kAnsiColor), repeated here because that table is term.cpp's own.
struct AnsiOf { uint8_t fg; bool bold; uint8_t barBg; };
const AnsiOf kAnsiOf[16] = {
    { K, false, K }, { W, true, W },  { R, false, R }, { C, true, C },
    { M, false, M }, { G, false, G }, { B, false, B }, { Y, true, Y },
    { Y, false, Y }, { Y, false, Y }, { R, true, R },  { K, true, K },
    { W, false, W }, { G, true, G },  { B, true, B },  { W, false, W },
};

// The glass for each Custom pick: looks like itself, and lands on the
// µnleashed token where the meaning matches (spec section 3, Custom).
const uint16_t kCustomRgb[16] = {
    rgb(0x000000), rgb(0xFFFFFF), rgb(0xC83C3C), rgb(0x4CE0E0),
    rgb(0xB48EF0), rgb(0x3CB050), rgb(0x2850C8), rgb(0xFFD35C),
    rgb(0xEF8B5A), rgb(0xA0702C), rgb(0xE06C6C), rgb(0x5A5A62),
    rgb(0x8A8A8A), rgb(0x5DDC7A), rgb(0x7FD4FF), rgb(0xC8C8C8),
};

// The board's own UI colour -> role (0xFF: passes through as itself)
const uint8_t kUiRole[16] = {
    0xFF, 5, 0xFF, 1, 9, 0xFF, 0xFF, 6,     // black white red cyan purple green blue yellow
    0xFF, 0xFF, 12, 4, 3, 10, 7, 3,         // orange brown ltred dgrey grey ltgreen ltblue ltgrey
};

const char* const kRoleKey[kRoles] = {
    "title", "head", "rule", "body", "dim", "value", "key",
    "action", "handle", "ident", "up", "warn", "risk", "busy",
};

// Labels: 9 columns at 40, 20 at 80 (Form::labelWidth). Notes: 38 and 78
// (Form::statusW). The audit in bbs_sysop.cpp checks every one.
struct RoleWords { const char* label; const char* wide; const char* note; const char* wideNote; };
const RoleWords kRoleWords[kRoles] = {
    { "Title",   "Title bars",          "Bars over lists, forms and screens.",
      "The bar over every list, form and screen, and the panel's header." },
    { "Heading", "Headings, columns",   "Headings and column names.",
      "Headings, column names, the room banner and the board's --> marker." },
    { "Rule",    "Rules and frames",    "Rules and frames, under headings.",
      "Rules and frames: quieter than the headings they sit under." },
    { "Body",    "Body text",           "Most of the text on every screen.",
      "Most of the text on every screen: descriptions, help, the room's words." },
    { "Dim",     "Notes and dates",     "Notes, dates, footers: quieter.",
      "Notes, dates, the help footer, guests: quieter than body text." },
    { "Value",   "Figures, typing",     "Figures, and what a caller types.",
      "The figure being read (SYS, MEM), what a caller types, said text." },
    { "Key",     "Keys to press",       "A key to press: [W], [Q], Main.",
      "A key to press: the [W] in HELP, [Q] on a screen, Main in the prompt." },
    { "Action",  "Commands, nodes",     "Commands, node numbers, free lines.",
      "Command words, node numbers, things to type, free lines on the strip." },
    { "Handle",  "Handles",             "A caller's handle, everywhere.",
      "A caller's handle, in every list, in chat and on the screens." },
    { "Name",    "Board name",          "The wordmark and the board's name.",
      "The wordmark, the board's own name, and the name on the big glass." },
    { "Up",      "Up, saved, done",     "Up, free, done, saved, OK.",
      "Up, free, done, saved, OK: and nothing else." },
    { "Warn",    "Waiting, closed",     "Waiting, held, closed, slow.",
      "Waiting, held, closed, slow, low heap: caution that is not a failure." },
    { "Risk",    "Errors, refusals",    "Errors, refusals, shutting down.",
      "Errors, refusals, wrong passwords, a board shutting down." },
    { "Busy",    "Pages, joins, rings", "Pages, rings, joins and leaves.",
      "Somebody wanting you: pages, rings, joins and leaves in the room." },
};

// The live state: 9 bytes, the board's only RAM for themes besides the
// copies in SysConfig.
uint8_t  g_active = 0;
uint8_t  g_picks[kPicks] = {};
uint32_t g_gen = 1;

Ink unpack(const Packed& p) {
    Ink k;
    k.ansiFg    = p.a & 7;
    k.ansiBold  = (p.a & 8) != 0;
    k.bar       = (p.a & 0x10) != 0;
    k.ansiBarBg = static_cast<uint8_t>(p.a >> 5);
    k.petColor  = p.p & 0x0F;
    // PETSCII's reverse is the table's own bit, not ANSI's bar: Hot Dog
    // Stand's risk is a black box on ANSI and plain light red on a C64.
    k.petBar    = (p.p & 0x10) != 0;
    k.rgb       = p.rgb;
    return k;
}

bool lightBar(uint8_t bg) { return !(bg == K || bg == R || bg == B || bg == M); }

} // namespace

uint8_t customPick(const uint8_t* picks, uint8_t r) {
    if (r >= kRoles) return 0;
    uint8_t b = picks[r >> 1];
    return (r & 1) ? static_cast<uint8_t>(b >> 4) : static_cast<uint8_t>(b & 0x0F);
}

void setPick(uint8_t* picks, uint8_t r, uint8_t color) {
    if (r >= kRoles) return;
    uint8_t& b = picks[r >> 1];
    color &= 0x0F;
    b = (r & 1) ? static_cast<uint8_t>((b & 0x0F) | (color << 4))
                : static_cast<uint8_t>((b & 0xF0) | color);
}

Ink role(uint8_t r) {
    if (r >= kRoles) r = 3;                           // body
    if (g_active < kCustom) return unpack(kTable[g_active].roles[r]);
    uint8_t pick = customPick(g_picks, r);
    const AnsiOf& a = kAnsiOf[pick];
    Ink k;
    k.petColor = pick;
    k.rgb      = kCustomRgb[pick];
    if (r == 0) {
        // The title pick is the bar: the nearest background, black ink on
        // a light bar and bright white on a dark one (spec section 3).
        k.bar       = true;
        k.petBar    = true;
        k.ansiBarBg = a.barBg;
        k.ansiFg    = lightBar(a.barBg) ? K : W;
        k.ansiBold  = !lightBar(a.barBg);
    } else {
        k.bar       = false;
        k.petBar    = false;
        k.ansiBarBg = 0;
        k.ansiFg    = a.fg;
        k.ansiBold  = a.bold;
    }
    return k;
}

uint8_t roleOf(Color c) {
    uint8_t i = static_cast<uint8_t>(c);
    if (i >= 16) return static_cast<uint8_t>(i - 16 < kRoles ? i - 16 : 3);
    return kUiRole[i];
}

uint8_t  ansiBg()   { return g_active < kCustom ? kTable[g_active].bg : static_cast<uint8_t>(K); }
uint16_t panelBg()  { return g_active < kCustom ? kTable[g_active].panelBg : rgb(0x000000); }
uint16_t panelOff() { return g_active < kCustom ? kTable[g_active].panelOff : rgb(0x14141B); }
uint16_t barInk() {
    if (g_active < kCustom) return kTable[g_active].barInk;
    // Custom: white on a dark bar, black on a light one
    return lightBar(kAnsiOf[customPick(g_picks, 0)].barBg) ? rgb(0x000000) : rgb(0xFFFFFF);
}

uint8_t  active()     { return g_active; }
uint32_t generation() { return g_gen; }

void set(uint8_t idx, const uint8_t* picks) {
    if (idx >= kThemes) idx = 0;
    bool moved = idx != g_active;
    if (picks && memcmp(picks, g_picks, kPicks)) {
        memcpy(g_picks, picks, kPicks);
        if (idx == kCustom) moved = true;
    }
    g_active = idx;
    if (moved) ++g_gen;
}

void defaultPicks(uint8_t from, uint8_t* picks) {
    if (from >= kCustom) from = 0;
    memset(picks, 0, kPicks);
    for (uint8_t r = 0; r < kRoles; ++r) {
        Ink k = unpack(kTable[from].roles[r]);
        // The title pick is its bar's background; every other role its ink.
        uint8_t fg = r == 0 ? k.ansiBarBg : k.ansiFg;
        bool bold  = r == 0 ? (fg == W || fg == C || fg == Y) : k.ansiBold;
        // Exact where kAnsiOf has the pair, else the nearest by hue. Searched
        // from the top so 37 is ltgrey rather than grey; VGA's 33 is the one
        // amber, and its name for a person is yellow (the spec's mock-up),
        // where orange and brown both vanish on a C64's blue.
        uint8_t best = 0xFF;
        if (fg == Y && !bold) best = static_cast<uint8_t>(Color::Yellow);
        for (int c = 15; c >= 0 && best == 0xFF; --c)
            if (kAnsiOf[c].fg == fg && kAnsiOf[c].bold == bold) best = static_cast<uint8_t>(c);
        if (best == 0xFF) {
            static const uint8_t kNear[8] = {
                static_cast<uint8_t>(Color::Black),  static_cast<uint8_t>(Color::Red),
                static_cast<uint8_t>(Color::Green),  static_cast<uint8_t>(Color::Yellow),
                static_cast<uint8_t>(Color::Blue),   static_cast<uint8_t>(Color::Purple),
                static_cast<uint8_t>(Color::Cyan),   static_cast<uint8_t>(Color::LightGrey),
            };
            best = kNear[fg & 7];
        }
        setPick(picks, r, best);
    }
}

const char* key(uint8_t idx)  { return idx < kCustom ? kTable[idx].key  : "custom"; }
const char* name(uint8_t idx) { return idx < kCustom ? kTable[idx].name : "Custom"; }

uint8_t byKey(const char* word) {
    if (!word) return kThemes;
    for (uint8_t i = 0; i < kThemes; ++i) {
        const char* a = key(i);
        const char* b = word;
        while (*a && *b && *a == (*b >= 'A' && *b <= 'Z' ? *b + 32 : *b)) { ++a; ++b; }
        if (!*a && !*b) return i;
    }
    return kThemes;
}

const char* roleKey(uint8_t r)              { return r < kRoles ? kRoleKey[r] : ""; }
const char* roleLabel(uint8_t r, bool wide) { return r < kRoles ? (wide ? kRoleWords[r].wide : kRoleWords[r].label) : ""; }
const char* roleNote(uint8_t r, bool wide)  { return r < kRoles ? (wide ? kRoleWords[r].wideNote : kRoleWords[r].note) : ""; }

bool hardOnBlue(uint8_t c) {
    switch (static_cast<Color>(c & 0x0F)) {
        case Color::Black: case Color::Red: case Color::Purple: case Color::Blue:
        case Color::Brown: case Color::Orange: case Color::DarkGrey:
            return true;
        default:
            return false;
    }
}

Scoped::Scoped(uint8_t idx, const uint8_t* picks) : was_(g_active) {
    memcpy(picks_, g_picks, kPicks);
    g_active = idx < kThemes ? idx : 0;
    if (picks) memcpy(g_picks, picks, kPicks);
}

Scoped::~Scoped() {
    g_active = was_;
    memcpy(g_picks, picks_, kPicks);
}

} // namespace theme
