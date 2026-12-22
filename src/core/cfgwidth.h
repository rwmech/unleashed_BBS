/*
 * ===========================================================================
 *  µnleashed BBS
 *  Electronic freedom on a microcontroller.
 * ===========================================================================
 *
 * File:         src/core/cfgwidth.h
 * Module:       Core / forms (1.3.0)
 *
 * Purpose:      Does a CONFIG label fit its column, and a note the status
 *               line, at 40 AND at 80 columns? Checked at compile time over
 *               every table that can be constexpr: the core pages and their
 *               parts (bbs_sysop.cpp) and every plugin's PluginSetting
 *               table (UNLEASHED_SETTINGS_FIT, plugin.h).
 *
 * Design:       Form::drawField pads AND CUTS a label to Form::labelWidth
 *               (9 at 40 columns, 20 at 80), and the status line cuts a note
 *               to Form::statusW (38 and 78), both without a word. A label
 *               one character over looks like a finished word on screen and
 *               reads wrong only to somebody who knows what it should say,
 *               so it shipped three times: "Ask router to forward" as "Ask
 *               router to forwar", and the co-sysop rows without their
 *               digit. A build that cannot be made with a label too wide is
 *               the end of that class for the tables; Form::begin measures
 *               the rest on the host as each form opens.
 *
 *               A row with no wide label shows its narrow one at 80 too,
 *               and 9 fits 20, so the narrow label is measured against 9
 *               and the wide one against 20; the notes the same, 38 and 78.
 *               Columns, not bytes: a UTF-8 continuation byte is no column.
 *
 * Libraries:    none
 * Targets:      ESP32-WROOM-32E (ESP-IDF 5.3.1) and the Linux host build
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
#include <cstddef>
#include <cstdint>
#include "form.h"

namespace cfgw {

// cols: the columns a UTF-8 string takes
constexpr unsigned cols(const char* s) {
    unsigned n = 0;
    for (; s && *s; ++s)
        if ((static_cast<unsigned char>(*s) & 0xC0) != 0x80) ++n;
    return n;
}

constexpr bool fitsIn(const char* s, unsigned w) { return !s || cols(s) <= w; }

// row: one row's four strings against their four columns
constexpr bool row(const char* label, const char* wide, const char* note, const char* wideNote) {
    return fitsIn(label, Form::kLabelNarrow) && fitsIn(wide, Form::kLabelWide) &&
           fitsIn(note, Form::kStatusNarrow) && fitsIn(wideNote, Form::kStatusWide);
}

// fields: every row of a table with label, wide, note and wideNote (a
// CfgField, a PluginSetting). Returns the index of the first row that does
// not fit, or N when they all do, so a failing static_assert can be read
// against the table: the compiler prints the value.
template <typename T, size_t N>
constexpr size_t badField(const T (&t)[N]) {
    for (size_t i = 0; i < N; ++i)
        if (!row(t[i].label, t[i].wide, t[i].note, t[i].wideNote)) return i;
    return N;
}
template <typename T, size_t N>
constexpr bool fields(const T (&t)[N]) { return badField(t) == N; }

// parts: a table with only label and wide (a composite's CfgPart)
template <typename T, size_t N>
constexpr bool parts(const T (&t)[N]) {
    for (size_t i = 0; i < N; ++i)
        if (!row(t[i].label, t[i].wide, nullptr, nullptr)) return false;
    return true;
}

} // namespace cfgw
