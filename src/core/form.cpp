/*
 * ===========================================================================
 *  µnleashed BBS
 *  Electronic freedom on a microcontroller.
 * ===========================================================================
 *
 * File:         src/core/form.cpp
 * Module:       Core / fill-in forms
 *
 * Purpose:      Fill-in forms (see form.h).
 *
 * Libraries:    none (libc)
 * Targets:      ESP32-WROOM-32E (ESP-IDF 5.3.1) and the Linux host build
 * See also:     USERS.md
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

#include "form.h"
#include "cfgwidth.h"
#ifdef BBS_HOST
#include "../platform/platform.h"   // plat::log, for the width audit
#endif
#include "bbs_util.h"
#include "fx.h"
#include <cstring>
#include <cstdio>
#include <cstdlib>

namespace {

constexpr uint8_t kSaveW   = 8;    // "[ Save ]"
constexpr uint8_t kCancelW = 10;   // "[ Cancel ]"

bool editable(const FormField& f) { return !(f.flags & FF_READONLY); }

// choiceAt: the nth (1-based) of a '|' separated list, and its length, or
// nullptr when the list is shorter
const char* choiceAt(const char* list, unsigned n, size_t& len) {
    unsigned i = 1;
    for (const char* p = list; p; ++i) {
        const char* bar = strchr(p, '|');
        len = bar ? static_cast<size_t>(bar - p) : strlen(p);
        if (i == n) return len ? p : nullptr;
        p = bar ? bar + 1 : nullptr;
    }
    return nullptr;
}

// cells: the columns Term::textCols draws s in. The micro sign's two bytes
// are one column and every other byte is one, so this and what is on the
// screen agree. pastCells: s with its first n columns stepped over, never
// landing between the micro sign's two bytes.
const char* step(const char* s) {
    return s + ((static_cast<uint8_t>(s[0]) == 0xC2 && static_cast<uint8_t>(s[1]) == 0xB5) ? 2 : 1);
}
size_t cells(const char* s) {
    size_t n = 0;
    for (; *s; s = step(s)) ++n;
    return n;
}
const char* pastCells(const char* s, size_t n) {
    for (; n && *s; --n) s = step(s);
    return s;
}

char low(int c) { return static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c); }

// startsWith: does the choice at p (len characters) start with the first n
// characters of head and then k? In any case.
bool startsWith(const char* p, size_t len, const char* head, uint8_t n, int k) {
    if (len <= n) return false;
    for (uint8_t i = 0; i < n; ++i) if (low(p[i]) != low(head[i])) return false;
    return low(p[n]) == low(k);
}

// picks: does any choice start with this key?
bool picks(const char* list, int k) {
    for (const char* p = list; p; ) {
        const char* bar = strchr(p, '|');
        if (startsWith(p, bar ? static_cast<size_t>(bar - p) : strlen(p), "", 0, k)) return true;
        p = bar ? bar + 1 : nullptr;
    }
    return false;
}

bool allDigits(const char* s, uint8_t n) {
    if (!n) return false;
    for (uint8_t i = 0; i < n; ++i) if (s[i] < '0' || s[i] > '9') return false;
    return true;
}

} // namespace

Form::ChangeFn Form::onChange = nullptr;

// ===========================================================================
// Setup
// ===========================================================================

// ---------------------------------------------------------------------------
// begin: layout rows, draw title, fields and buttons, focus the first field
// ---------------------------------------------------------------------------
void Form::begin(const char* title, FormField* fields, uint8_t count, Term& t, Timeline& tl,
                 uint8_t focus) {
    f_          = fields;
    n_          = count > kMaxFields ? kMaxFields : count;
    ask_        = AskNone;
    inLen_      = 0;
    in_[0]      = '\0';
    wide_       = wide(t);

    uint8_t row = 4;
    for (uint8_t i = 0; i < n_; ++i) {
        row_[i] = row;
        row = static_cast<uint8_t>(row + ((f_[i].flags & FF_TEXTAREA) ? 1 + areaRows() : 1));
    }
    buttonRow_ = static_cast<uint8_t>(row + 1);
    statusRow_ = static_cast<uint8_t>(row + 3);

    // focus == n_ is the Save button, and in line mode it is "every field
    // asked": that is where an owner returning from the last field's own
    // page lands, so it is allowed rather than wrapped back to the top.
    focus_  = focus <= n_ ? focus : 0;
    opened_ = 0;
    while (focus_ < n_ && !editable(f_[focus_])) ++focus_;

#ifdef BBS_HOST
    // Every label against its column and every note against the status
    // line, as the form opens (1.3.0). Both are cut silently on screen, so a
    // too-long one looks like a finished word on a terminal and only reads
    // wrong to somebody who knows what it should say; three have shipped.
    // The CONFIG tables are also checked at compile time (core/cfgwidth.h);
    // this catches what is built at run time (CONFIG sats, a PS_GROW row),
    // and test_config_widths walks every page at 40 and 80 looking for it.
    for (uint8_t i = 0; i < n_; ++i) {
        if (cfgw::cols(f_[i].label) > labelWidth(t))
            plat::log("form: CUT label '%s' is %u columns, the column is %u",
                      f_[i].label, cfgw::cols(f_[i].label), labelWidth(t));
        if (f_[i].note && cfgw::cols(f_[i].note) > statusW())
            plat::log("form: CUT note '%s' is %u columns, the status line is %u",
                      f_[i].note, cfgw::cols(f_[i].note), statusW());
    }
#endif
    t.reset(tl);
    t.cls(tl);
    t.compact(true);                             // all Term from here to the end (after reset, which clears it)
    // The form's title is a heading, not a key (1.3.0, the theme spec's
    // defect list): yellow is for keys to press.
    t.color(tl, Color::Head);
    fx::scramble(t, tl, title, 8, 45);
    t.nl(tl);
    t.color(tl, Color::Rule);
    // 79 at 80 and at 132 alike: the form clears the screen and is 80 wide,
    // so a 131 column rule would underline nothing.
    fx::rule(t, tl, lineWidth(t));
    t.nl(tl);

    if (!positional(t)) {                        // plain ASCII: one prompt per line
        t.compact(false);
        linePrompt(t, tl);
        return;
    }

    t.cursor(tl, false);
    for (uint8_t i = 0; i < n_; ++i) {
        drawField(i, t, tl);
        tl.delay(35);                            // fields cascade in
    }
    drawButtons(t, tl);
    statusForFocus(t, tl);
    t.cursor(tl, true);
    placeCursor(t, tl);
    t.compact(false);
}

// ===========================================================================
// Positional drawing
// ===========================================================================

void Form::drawField(uint8_t i, Term& t, Timeline& tl) {
    const FormField& f = f_[i];
    bool focused = focus_ == i;
    bool area    = f.flags & FF_TEXTAREA;
    bool mask    = f.flags & FF_MASK;

    // The label, padded to its column, and then one step right into the box.
    // One cursor move a field rather than two: the label ends exactly one
    // column short of the box, and on PETSCII a gotoXY is HOME plus a byte
    // for every row and column, 41 bytes to reach column 23 on row 19 where
    // the step is one (spec section 7).
    const uint8_t lw  = wide_ ? kLabelWide : kLabelNarrow;
    const uint8_t bw  = boxW();
    char label[24];
    snprintf(label, sizeof(label), "%-*.*s", lw, lw, f.label);
    t.reverse(tl, false);
    t.gotoXY(tl, kLabelCol, row_[i]);
    t.color(tl, focused ? Color::Yellow : (editable(f) ? Color::LightBlue : Color::DarkGrey));
    t.text(tl, label);

    // A button: "[ summary ]" filling the same box a value would, so the
    // column still lines up and a sysop can see at a glance which rows lead
    // somewhere. Green like [ Save ], reversed when it has the focus.
    if (f.flags & FF_ACTION) {
        t.right(tl, 1);
        if (focused) { t.reverse(tl, true); t.color(tl, Color::White); }
        else         t.color(tl, Color::LightGreen);
        t.text(tl, "[ ");
        // Columns, not bytes (1.3.0): a value may carry the micro sign, and
        // its two bytes through ch() print as "??", the old ??nleashed bug.
        size_t k = t.textCols(tl, f.buf, static_cast<uint8_t>(bw > 4 ? bw - 4 : 0));   // 23 at 40, 52 at 80
        for (; k + 4 < bw; ++k) t.ch(tl, ' ');
        t.text(tl, " ]");
        if (focused) t.reverse(tl, false);
        return;
    }

    if (!area) {
        // Longer than the box: the end of it, where the typing happens. A
        // read-only row is never typed in, so it shows its start.
        const char* shown = f.buf;
        size_t showLen = cells(f.buf);
        if (showLen > bw - 1u) {
            if (editable(f)) shown = pastCells(f.buf, showLen - (bw - 1u));
            showLen = bw - 1u;
        }
        t.right(tl, 1);
        if (focused) { t.reverse(tl, true); t.color(tl, Color::White); }
        else         t.color(tl, editable(f) ? Color::Grey : Color::DarkGrey);
        size_t used = showLen;
        if (mask) for (size_t k = 0; k < showLen; ++k) t.ch(tl, '*');
        else      used = t.textCols(tl, shown, static_cast<uint8_t>(showLen));   // a µ is one column
        char fill = focused ? ' ' : (editable(f) ? '.' : ' ');
        if (!focused) t.color(tl, Color::DarkGrey);
        for (size_t k = used; k < bw; ++k) t.ch(tl, fill);
        if (focused) t.reverse(tl, false);
        return;
    }

    const size_t  len = strlen(f.buf);
    const uint8_t aw  = areaW();
    for (uint8_t r = 0; r < areaRows(); ++r) {
        t.gotoXY(tl, kLabelCol, static_cast<uint8_t>(row_[i] + 1 + r));
        if (focused) { t.reverse(tl, true); t.color(tl, Color::White); }
        else         t.color(tl, Color::Grey);
        size_t from = static_cast<size_t>(r) * aw;
        size_t k = 0;
        for (; k < aw && from + k < len; ++k) t.ch(tl, f.buf[from + k]);
        if (!focused) t.color(tl, Color::DarkGrey);
        for (; k < aw; ++k) t.ch(tl, focused ? ' ' : '.');
        if (focused) t.reverse(tl, false);
    }
}

void Form::drawButtons(Term& t, Timeline& tl) {
    t.gotoXY(tl, boxCol(), buttonRow_);
    bool save = focus_ == n_;
    bool cancel = focus_ == n_ + 1;
    if (save) t.reverse(tl, true);
    t.color(tl, save ? Color::White : Color::LightGreen);
    t.text(tl, "[ Save ]");
    if (save) t.reverse(tl, false);
    t.text(tl, "  ");
    if (cancel) t.reverse(tl, true);
    t.color(tl, cancel ? Color::White : Color::LightRed);
    t.text(tl, "[ Cancel ]");
    if (cancel) t.reverse(tl, false);
}

// statusForFocus: the note on the field you are standing in, or the
// movement hint when it has none.
//
// The hint is on screen the whole time a caller is in a form and is learned
// in about four seconds; a line saying who can read your phone number is
// worth more at the moment you are typing one, which is the only moment it
// can change what somebody does.
void Form::statusForFocus(Term& t, Timeline& tl) {
    const char* note = (focus_ < n_) ? f_[focus_].note : nullptr;
    if (note) { status(note, Color::Yellow, t, tl); return; }
    // The ANSI hint at 40 is 36 characters. It was 39 on a 38 column line,
    // so an ANSI terminal at 40 read "ESC quit" (spec section 10). At 80
    // there is room to say what Enter and Space do as well.
    const char* hint;
    if (wide_)   hint = t.isPet() ? "CRSR or TAB moves, RETURN is next, SPACE steps a choice, F1 saves, <- quits"
                                  : "Tab or arrows move, Enter is next, Space steps a choice, F1 saves, ESC quits";
    else         hint = t.isPet() ? "CRSR or TAB moves, F1 saves, <- quits"
                                  : "Tab/arrows move, F1 saves, ESC quits";
    status(hint, Color::DarkGrey, t, tl);
}

void Form::status(const char* msg, Color c, Term& t, Timeline& tl) {
    if (!positional(t)) {
        t.nl(tl);
        t.color(tl, c);
        t.text(tl, msg);
        return;
    }
    const uint8_t w = statusW();
    t.gotoXY(tl, kLabelCol, statusRow_);
    t.color(tl, c);
    for (uint8_t n = t.textCols(tl, msg, w); n < w; ++n) t.ch(tl, ' ');
    placeCursor(t, tl);
}

// placeCursor: end of the focused value, or on the focused button
void Form::placeCursor(Term& t, Timeline& tl) {
    const uint8_t bc = boxCol();
    if (focus_ >= n_) {
        uint8_t col = static_cast<uint8_t>(focus_ == n_ ? bc : bc + kSaveW + 2);
        t.gotoXY(tl, col, buttonRow_);
        return;
    }
    const FormField& f = f_[focus_];
    if (f.flags & FF_ACTION) {              // on the button, not inside it
        t.gotoXY(tl, bc, row_[focus_]);
        return;
    }
    if (f.flags & FF_TEXTAREA) {
        const size_t len = strlen(f.buf);
        const size_t aw = areaW(), all = aw * areaRows();
        size_t pos = len < all ? len : all - 1;
        t.gotoXY(tl, static_cast<uint8_t>(kLabelCol + pos % aw),
                 static_cast<uint8_t>(row_[focus_] + 1 + pos / aw));
        return;
    }
    const size_t bw  = boxW();
    const size_t len = cells(f.buf);                     // columns: a micro sign is one
    size_t shown = len < bw - 1u ? len : bw - 1u;
    t.gotoXY(tl, static_cast<uint8_t>(bc + shown), row_[focus_]);
}

uint8_t Form::nextFocus(int dir) const {
    int i = focus_;
    for (int guard = 0; guard < n_ + 2; ++guard) {
        i += dir;
        if (i < 0) return focus_;
        if (i > n_ + 1) return focus_;
        if (i >= n_ || editable(f_[i])) return static_cast<uint8_t>(i);
    }
    return focus_;
}

void Form::setFocus(uint8_t next, Term& t, Timeline& tl) {
    if (next == focus_) return;
    uint8_t prev = focus_;
    focus_ = next;
    t.cursor(tl, false);
    if (prev < n_) drawField(prev, t, tl);
    if (next < n_) drawField(next, t, tl);
    if (prev >= n_ || next >= n_) drawButtons(t, tl);
    // The note belongs to the field you are standing in, so it has to
    // follow the focus rather than being drawn once when the form opens.
    statusForFocus(t, tl);
    t.cursor(tl, true);
    placeCursor(t, tl);
}

// ===========================================================================
// Keys
// ===========================================================================

Form::Res Form::key(int k, Term& t, Timeline& tl) {
    // The owner's question (ask) takes the next key, whatever it is: Y is a
    // yes, and anything else, Enter, ESC and a stray arrow included, is the
    // no that leaves the page open with nothing saved.
    if (ask_ == AskOwner) {
        if (k == 'y' || k == 'Y') {
            ask_ = AskYes;
            if (!positional(t)) t.ch(tl, 'Y');
            return Res::Save;
        }
        ask_ = AskNone;
        if (!positional(t)) {
            t.ch(tl, 'N');
            t.nl(tl);
            t.color(tl, Color::LightRed);
            t.text(tl, "Not saved.");
            wipe();
            linePrompt(t, tl);                 // the row it was about, again
        } else {
            status("Not saved.", Color::LightRed, t, tl);
        }
        return Res::Editing;
    }
    if (k == KEY_ESC || k == KEY_BREAK) return Res::Cancel;
    if (k == KEY_F1) return Res::Save;
    if (k == '\t') {                       // tab: on to the next field
        if (positional(t)) {
            setFocus(nextFocus(+1), t, tl);
            return Res::Editing;
        }
        return Res::Editing;               // line mode has no fields to move to
    }
    return positional(t) ? keyPositional(k, t, tl) : keyLine(k, t, tl);
}

Form::Res Form::keyPositional(int k, Term& t, Timeline& tl) {
    switch (k) {
        case KEY_UP:
            setFocus(nextFocus(-1), t, tl);
            return Res::Editing;
        case KEY_DOWN:
            setFocus(nextFocus(+1), t, tl);
            return Res::Editing;
        case KEY_LEFT:
            if (focus_ == n_ + 1) setFocus(static_cast<uint8_t>(n_), t, tl);
            return Res::Editing;
        case KEY_RIGHT:
            if (focus_ == n_) setFocus(static_cast<uint8_t>(n_ + 1), t, tl);
            return Res::Editing;
        case KEY_ENTER:
            if (focus_ == n_)     return Res::Save;
            if (focus_ == n_ + 1) return Res::Cancel;
            if (f_[focus_].flags & FF_ACTION) { opened_ = focus_; return Res::Open; }
            setFocus(nextFocus(+1), t, tl);
            return Res::Editing;
        default:
            break;
    }
    if (focus_ >= n_ || !editable(f_[focus_])) return Res::Editing;

    FormField& f = f_[focus_];

    // A button is not typed into. Space opens it as Enter does (space is
    // what FF_CYCLE and FF_YESNO already mean by "do the thing"), and every
    // other key is ignored rather than dropped into a buffer the caller
    // cannot see.
    if (f.flags & FF_ACTION) {
        if (k == ' ') { opened_ = focus_; return Res::Open; }
        return Res::Editing;
    }

    size_t len = strlen(f.buf);

    if (f.flags & FF_CYCLE) {
        if (!cycle(f, k)) return Res::Editing;
        drawField(focus_, t, tl);
        placeCursor(t, tl);
        changed(focus_, t, tl);
        return Res::Editing;
    }

    if (f.flags & FF_YESNO) {
        if (k == 'y' || k == 'Y')      strcpy(f.buf, "Y");
        else if (k == 'n' || k == 'N') strcpy(f.buf, "N");
        else if (k == ' ')             strcpy(f.buf, f.buf[0] == 'Y' ? "N" : "Y");
        else return Res::Editing;
        drawField(focus_, t, tl);
        placeCursor(t, tl);
        changed(focus_, t, tl);
        return Res::Editing;
    }

    bool area = f.flags & FF_TEXTAREA;
    const uint8_t aw = areaW();
    uint16_t visible = area ? static_cast<uint16_t>(aw * areaRows()) : static_cast<uint16_t>(boxW() - 1u);

    // A mask standing in for a set password: the first key typed or rubbed
    // out starts the value again, once. See FF_REPLACE.
    if ((f.flags & FF_REPLACE) && (k == KEY_BACKSPACE || (k >= 0x20 && k <= 0x7E))) {
        f.flags = static_cast<uint8_t>(f.flags & ~FF_REPLACE);
        f.buf[0] = '\0';
        len = 0;
        drawField(focus_, t, tl);
        placeCursor(t, tl);
        if (k == KEY_BACKSPACE) { changed(focus_, t, tl); return Res::Editing; }
    }

    // In both of these the owner hears of the change only once the field is
    // drawn: it may draw another field (redraw), which moves the cursor away
    // and back, and the fast paths below write where the cursor is.
    if (k == KEY_BACKSPACE) {
        if (!len) return Res::Editing;
        // A whole character: the micro sign of a board's name is two bytes,
        // and taking one left half of it in the buffer, drawn as "?" and
        // saved to the file (1.3.0).
        const bool multi = static_cast<uint8_t>(f.buf[len - 1]) >= 0x80;
        size_t to = len - 1;
        while (to && (static_cast<uint8_t>(f.buf[to]) & 0xC0) == 0x80) --to;
        f.buf[to] = '\0';
        // the cursor sits at position len; only step back in place when that
        // does not cross a row start or the scrolled/clamped end of the box
        bool fast = !multi && (area ? (len < visible && len % aw != 0) : (len <= visible));
        if (fast) {                                      // fast path: wipe one cell in place
            t.left(tl, 1);
            t.reverse(tl, true);
            t.color(tl, Color::White);
            t.ch(tl, ' ');
            t.reverse(tl, false);
            t.left(tl, 1);
        } else {
            drawField(focus_, t, tl);
            placeCursor(t, tl);
        }
        changed(focus_, t, tl);
        return Res::Editing;
    }

    if (k < 0x20 || k > 0x7E || len >= f.cap) return Res::Editing;
    f.buf[len]     = static_cast<char>(k);
    f.buf[len + 1] = '\0';
    bool endsRow = area && ((len + 1) % aw == 0);
    if (len + 1 < visible && !endsRow) {                 // fast path: echo in place
        t.reverse(tl, true);
        t.color(tl, Color::White);
        t.ch(tl, (f.flags & FF_MASK) ? '*' : static_cast<char>(k));
        t.reverse(tl, false);
    } else {
        drawField(focus_, t, tl);
        placeCursor(t, tl);
    }
    changed(focus_, t, tl);
    return Res::Editing;
}

// ---------------------------------------------------------------------------
// redraw: one field again, from its buffer, the cursor put back after
// ---------------------------------------------------------------------------
void Form::redraw(uint8_t i, Term& t, Timeline& tl) {
    if (!positional(t) || !f_ || i >= n_) return;
    t.compact(true);
    t.cursor(tl, false);
    drawField(i, t, tl);
    t.cursor(tl, true);
    placeCursor(t, tl);
    t.compact(false);
}

// ---------------------------------------------------------------------------
// cycle: space steps through the choices, and a key picks the first choice
// that starts with it ("u", "s"). False if the key is not ours.
//
// Only a positional form hands it a digit, where "2" still picks co2 by its
// first character. Plain ASCII line mode never does: a digit there is a
// number, which picks that many down the list printed above the prompt
// (keyLine), and it never reaches this function.
//
// The same letter again picks the next choice that starts with it, round to
// the first (1.1.0). Before, a letter only ever reached the first match, so
// on a level field co1 and sysop could not be picked by letter at all, and
// the lights' strip has both blinken and boing.
// ---------------------------------------------------------------------------
bool Form::cycle(FormField& f, int k) {
    if (!f.choices) return false;
    char want = static_cast<char>(k >= 'A' && k <= 'Z' ? k + 32 : k);

    // Where the value sits in the list now, if it is in it at all.
    const char* current = nullptr;
    for (const char* p = f.choices; p; ) {
        const char* bar = strchr(p, '|');
        size_t len = bar ? static_cast<size_t>(bar - p) : strlen(p);
        if (strlen(f.buf) == len && !strncmp(f.buf, p, len)) current = p;
        p = bar ? bar + 1 : nullptr;
    }

    const char* pick = nullptr;
    if (want == ' ') {                                      // the next one along
        pick = f.choices;
        if (current) {
            const char* bar = strchr(current, '|');
            pick = bar ? bar + 1 : f.choices;
        }
    } else {                                                // a direct pick
        const char* first = nullptr;
        const char* after = nullptr;
        bool        past  = false;
        for (const char* p = f.choices; p; ) {
            const char* bar = strchr(p, '|');
            size_t len = bar ? static_cast<size_t>(bar - p) : strlen(p);
            bool hit = len && (p[0] | 0x20) == want;
            if (hit && !first) first = p;
            if (hit && past && !after) after = p;
            if (p == current) past = true;
            p = bar ? bar + 1 : nullptr;
        }
        if (!first) return false;
        pick = (current && (current[0] | 0x20) == want && after) ? after : first;
    }
    const char* bar = strchr(pick, '|');
    size_t len = bar ? static_cast<size_t>(bar - pick) : strlen(pick);
    if (len > f.cap) len = f.cap;
    strncpy(f.buf, pick, len);
    f.buf[len] = 0;
    return true;
}

// ---------------------------------------------------------------------------
// wordOn: line mode, a choice being typed out as a word (1.3.0). The first
// have letters of the value on screen were typed, and k is the next key:
// true if a choice carries on that way, and it is the value now.
//
// Without it every letter was a pick of its own, so a sysop on plain ASCII
// who typed "staff" at an area's level ended on "all" (its a), and "users"
// ended on another word again: the row opened to somebody nobody had named.
// ---------------------------------------------------------------------------
bool Form::wordOn(FormField& f, uint8_t have, int k) {
    if (!have || !f.choices || k < 0x20 || k > 0x7E) return false;
    if (startsWith(f.buf, strlen(f.buf), f.buf, have, k)) return true;      // the one shown
    for (const char* p = f.choices; p; ) {
        const char* bar = strchr(p, '|');
        size_t len = bar ? static_cast<size_t>(bar - p) : strlen(p);
        if (len <= f.cap && startsWith(p, len, f.buf, have, k)) {
            memcpy(f.buf, p, len);
            f.buf[len] = '\0';
            return true;
        }
        p = bar ? bar + 1 : nullptr;
    }
    return false;
}

// ---------------------------------------------------------------------------
// fail: point at the problem
// ---------------------------------------------------------------------------
void Form::fail(uint8_t field, const char* msg, Term& t, Timeline& tl) {
    t.bell(tl);
    ask_ = AskNone;                          // a refusal answers any question
    if (!positional(t)) {
        t.nl(tl);
        t.color(tl, Color::LightRed);
        t.text(tl, msg);
        wipe();
        focus_      = (field < n_ && editable(f_[field])) ? field : 0;
        linePrompt(t, tl);
        return;
    }
    t.cursor(tl, false);
    t.gotoXY(tl, kLabelCol, statusRow_);
    t.color(tl, Color::LightRed);
    for (uint8_t k = 0; k < statusW(); ++k) t.ch(tl, ' ');
    t.gotoXY(tl, kLabelCol, statusRow_);
    // Cut to the line, as status() is: past it the message ran on to the
    // next row, which nothing on the form ever clears.
    char line[kStatusWide + 1];
    size_t ml = strlen(msg);
    if (ml > statusW()) ml = statusW();
    memcpy(line, msg, ml);
    line[ml] = '\0';
    fx::blink(t, tl, line, 3, 110);
    uint8_t prev = focus_;
    focus_ = (field < n_ && editable(f_[field])) ? field : prev;
    if (prev != focus_) {
        if (prev < n_) drawField(prev, t, tl);
        else           drawButtons(t, tl);
    }
    // Still on a button when the row at fault cannot take the focus (a
    // profile whose write failed names its read-only handle): there is no
    // field there to draw, and f_[n_] is past what the owner filled in.
    if (focus_ < n_) drawField(focus_, t, tl);
    drawButtons(t, tl);
    t.cursor(tl, true);
    placeCursor(t, tl);
}

// ---------------------------------------------------------------------------
// ask: a yes-or-no question before a save (see form.h). On a positional form
// the question takes the status line, with the focus on the field it is
// about; in plain ASCII it is a line of its own, as "Save (Y/n)?" is.
// ---------------------------------------------------------------------------
void Form::ask(uint8_t field, const char* question, Term& t, Timeline& tl) {
    t.bell(tl);
    const bool here = field < n_ && editable(f_[field]);
    ask_ = AskOwner;
    if (!positional(t)) {
        if (here) focus_ = field;            // a "no" asks this row again
        t.nl(tl);
        t.color(tl, Color::Yellow);
        t.text(tl, question);
        t.ch(tl, ' ');
        t.color(tl, Color::White);
        return;
    }
    if (here) setFocus(field, t, tl);
    status(question, Color::Yellow, t, tl);
}

void Form::after(Term& t, Timeline& tl) {
    t.reset(tl);
    t.cursor(tl, true);
    wipe();
    if (positional(t)) t.gotoXY(tl, 1, static_cast<uint8_t>(statusRow_ + 1));
}

// wipe: clear the line-mode input buffer (it can hold a typed password)
void Form::wipe() {
    memset(in_, 0, sizeof(in_));
    inLen_ = 0;
}

// ===========================================================================
// Line mode (plain ASCII)
// ===========================================================================

void Form::linePrompt(Term& t, Timeline& tl) {
    while (focus_ < n_ && !editable(f_[focus_])) {       // show read-only values
        t.nl(tl);
        t.color(tl, Color::DarkGrey);
        t.text(tl, f_[focus_].label);
        t.text(tl, ": ");
        t.text(tl, f_[focus_].buf);
        ++focus_;
    }
    t.nl(tl);
    if (focus_ >= n_) {
        ask_ = AskSave;
        t.color(tl, Color::Yellow);
        t.text(tl, "Save (Y/n)? ");
        return;
    }
    const FormField& f = f_[focus_];

    // A button has no value to type. Plain ASCII cannot draw one, so it is
    // a question instead: Y goes to its page, anything else moves on.
    if (f.flags & FF_ACTION) {
        t.color(tl, Color::LightGreen);
        t.text(tl, f.label);
        t.color(tl, Color::DarkGrey);
        t.text(tl, " [");
        t.text(tl, f.buf[0] ? f.buf : "empty");
        t.text(tl, "]");
        t.color(tl, Color::Grey);
        t.text(tl, " open (y/N)? ");
        t.color(tl, Color::White);
        inLen_ = 0;
        in_[0] = '\0';
        return;
    }

    // A cycle's choices, numbered, and a number picks one (1.1.0). A letter
    // still picks as it always did, but a letter cannot reach every choice
    // of a long list, the thirty-odd timezones least of all, and a caller on
    // plain ASCII has no other way to see what the choices are.
    if ((f.flags & FF_CYCLE) && f.choices) listChoices(f, t, tl);

    t.color(tl, Color::LightBlue);
    t.text(tl, f.label);
    if (f.buf[0]) {
        t.color(tl, Color::DarkGrey);
        t.text(tl, " [");
        // A set password says how to empty it: Enter keeps it and anything
        // typed replaces it, so without a word for "none" a plain ASCII
        // sysop could never choose an open network (1.1.0). A lone "-" is
        // never a password anywhere on the board: WPA2 wants 8, an account
        // 4, and nobody chooses a staff password of one hyphen.
        //
        // A text row says the same (1.3.0): Enter kept it and anything typed
        // replaced it, so a description, a phone number or a sysop's handle
        // once set could never be emptied from plain ASCII. A lone "-" is
        // no value of any of them either. Not on a row that has to be filled
        // in (FF_REQUIRED: a number, a pin, a hostname), where the save
        // would only refuse it.
        const bool clears = !(f.flags & (FF_MASK | FF_YESNO | FF_CYCLE | FF_REQUIRED));
        if (f.flags & FF_MASK) t.text(tl, (f.flags & FF_REQUIRED) ? "set" : "set, - clears");
        else {
            const uint8_t cut = shownCut(t, strlen(f.label), clears);   // at most 20 at 40, 60 at 80
            if (cells(f.buf) > cut) { t.textCols(tl, f.buf, static_cast<uint8_t>(cut - 3)); t.text(tl, "..."); }
            else t.text(tl, f.buf);
            if (clears) t.text(tl, ", - clears");
        }
        t.text(tl, "]");
    }
    t.color(tl, Color::Grey);
    t.text(tl, ": ");
    t.color(tl, Color::White);
    inLen_ = 0;
    in_[0] = '\0';
}

// ---------------------------------------------------------------------------
// listChoices: "1 all  2 users  3 staff ..." packed into the form's line,
// 39 columns or 79, or one to a line when they are long. Line mode only.
// ---------------------------------------------------------------------------
void Form::listChoices(const FormField& f, Term& t, Timeline& tl) {
    const uint8_t kWidth = lineWidth(t);
    uint8_t col = 0;
    unsigned n = 0;
    for (const char* p = f.choices; p; ) {
        const char* bar = strchr(p, '|');
        size_t len = bar ? static_cast<size_t>(bar - p) : strlen(p);
        char num[8];
        snprintf(num, sizeof(num), "%u ", ++n);
        size_t need = strlen(num) + len;
        if (col && col + 2 + need > kWidth) { t.nl(tl); col = 0; }
        if (col) { t.text(tl, "  "); col = static_cast<uint8_t>(col + 2); }
        t.color(tl, Color::Yellow);
        t.text(tl, num);
        t.color(tl, Color::Grey);
        t.textN(tl, p, static_cast<uint8_t>(len < 255 ? len : 255));
        col = static_cast<uint8_t>(col + need);
        p = bar ? bar + 1 : nullptr;
    }
    t.nl(tl);
}

Form::Res Form::keyLine(int k, Term& t, Timeline& tl) {
    if (ask_ == AskSave) {
        if (k == 'y' || k == 'Y' || k == KEY_ENTER) { t.ch(tl, 'Y'); return Res::Save; }
        if (k == 'n' || k == 'N')                   { t.ch(tl, 'N'); return Res::Cancel; }
        return Res::Editing;
    }
    FormField& f = f_[focus_];
    if (f.flags & FF_ACTION) {                           // "open (y/N)?"
        if (k == 'y' || k == 'Y') { t.ch(tl, 'Y'); opened_ = focus_; return Res::Open; }
        if (k == KEY_ENTER || k == 'n' || k == 'N') {
            if (k != KEY_ENTER) t.ch(tl, 'N');
            ++focus_;
            linePrompt(t, tl);
        }
        return Res::Editing;
    }
    // A cycle pick is made in f.buf itself, and one control character left in
    // the input only stands for it: 1 plus how many letters of the word have
    // been typed (wordOn). The value from before the first pick is kept
    // after it, in the input's own buffer, so Backspace can put it back:
    // in_[1] onward is never typed into while a pick stands.
    const bool picked = (f.flags & FF_CYCLE) && inLen_ == 1 && in_[0] > 0 && in_[0] < 0x20;
    // A number typed at a cycle: digits, and Enter picks that many down the
    // list shown above the prompt.
    const bool number = (f.flags & FF_CYCLE) && !picked && allDigits(in_, inLen_);
    const bool digit  = k >= '0' && k <= '9';
    if (k == KEY_ENTER) {
        if (number) {
            in_[inLen_] = '\0';
            size_t len = 0;
            const char* c = choiceAt(f.choices, static_cast<unsigned>(atoi(in_)), len);
            if (!c) {                                    // no such number: ask again
                t.nl(tl);
                t.color(tl, Color::LightRed);
                t.text(tl, "Not one of the choices");
                wipe();
                linePrompt(t, tl);
                return Res::Editing;
            }
            if (len > f.cap) len = f.cap;
            memcpy(f.buf, c, len);
            f.buf[len] = '\0';
            wipe();
            changed(focus_, t, tl);                      // before the next field is asked
            ++focus_;
            linePrompt(t, tl);
            return Res::Editing;
        }
        // Enter on an empty line keeps the value, and so does Enter after a
        // pick. Copying the input over the value used to turn every pick made
        // in plain ASCII into that one space, which the form then saved.
        bool typed = inLen_ && !picked;
        // A word that is no choice's: no letter of it picked anything. It was
        // copied over the value, and only some rows' owners looked: a level
        // or a yes/no of "maybe" was written and said to be live (1.3.0).
        if (typed && (f.flags & FF_CYCLE) && f.choices) {
            // Unless it was rubbed back into one of them.
            in_[inLen_] = '\0';
            for (const char* p = f.choices; p; ) {
                const char* bar = strchr(p, '|');
                size_t len = bar ? static_cast<size_t>(bar - p) : strlen(p);
                if (len == inLen_ && len <= f.cap && startsWith(p, len, in_, inLen_ - 1, in_[inLen_ - 1])) {
                    memcpy(f.buf, p, len);
                    f.buf[len] = '\0';
                    wipe();
                    changed(focus_, t, tl);
                    ++focus_;
                    linePrompt(t, tl);
                    return Res::Editing;
                }
                p = bar ? bar + 1 : nullptr;
            }
            t.nl(tl);
            t.color(tl, Color::LightRed);
            t.text(tl, "Not one of the choices");
            wipe();
            linePrompt(t, tl);
            return Res::Editing;
        }
        // "-" on a row that must have a value: the value stays, and it is
        // asked again. It used to empty the box and leave the save to refuse.
        if (typed && inLen_ == 1 && in_[0] == '-' && (f.flags & FF_REQUIRED)) {
            t.nl(tl);
            t.color(tl, Color::LightRed);
            t.text(tl, "This one needs a value");
            wipe();
            linePrompt(t, tl);
            return Res::Editing;
        }
        if (typed) {
            in_[inLen_] = '\0';
            if (f.flags & FF_YESNO) strcpy(f.buf, (in_[0] == 'y' || in_[0] == 'Y') ? "Y" : "N");
            // "-" empties it, as Backspace does on a positional form. See
            // linePrompt.
            else if (inLen_ == 1 && in_[0] == '-') {
                f.buf[0] = '\0';
                f.flags  = static_cast<uint8_t>(f.flags & ~FF_REPLACE);
            }
            else {
                strncpy(f.buf, in_, f.cap); f.buf[f.cap] = '\0';
                f.flags = static_cast<uint8_t>(f.flags & ~FF_REPLACE);   // typed, whatever it says
            }
        }
        wipe();
        if (typed) changed(focus_, t, tl);               // before the next field is asked
        ++focus_;
        linePrompt(t, tl);
        return Res::Editing;
    }
    if (k == KEY_BACKSPACE) {
        if (picked) {                                    // undo the pick, word and value
            size_t shown = strlen(f.buf);
            t.eraseBack(tl, static_cast<uint8_t>(shown < 255 ? shown : 255));
            strncpy(f.buf, in_ + 1, f.cap);
            f.buf[f.cap] = '\0';
            wipe();
            changed(focus_, t, tl);
        } else if (inLen_) {
            --inLen_;
            t.eraseBack(tl, 1);
        }
        return Res::Editing;
    }
    if (f.flags & FF_CYCLE) {
        // The next letter of the word on screen, or of another choice that
        // starts the same way ("co" and then 1).
        if (picked) {
            const uint8_t  have  = static_cast<uint8_t>(in_[0] - 1);
            const size_t   shown = strlen(f.buf);
            const uint32_t was   = bbsu::hash(f.buf);
            if (have >= 30) return Res::Editing;         // longer than any choice
            if (wordOn(f, have, k)) {
                in_[0] = static_cast<char>(have + 2);
                if (bbsu::hash(f.buf) != was) {
                    t.eraseBack(tl, static_cast<uint8_t>(shown < 255 ? shown : 255));
                    t.text(tl, f.buf);
                    changed(focus_, t, tl);
                }
                return Res::Editing;
            }
            // A word that started right and matches nothing now is a wrong
            // word, not a new pick: "sysadmin" at a level went from sysop to
            // all on its a, and Enter kept it, open to everybody. So does a
            // second letter that picks nothing. What was typed goes back in
            // the input as it is, the value from before the pick goes back
            // in the row, and Enter refuses it. One letter and then another
            // that does pick is still a pick again.
            if (k == ' ' && have > 1 && have == shown) return Res::Editing;    // a space after the word
            const bool print = k >= 0x20 && k <= 0x7E;
            if (print && (have > 1 || (have == 1 && k != ' ' && !digit && !picks(f.choices, k)))) {
                char old[BBS_PROFILE_MAX + 1];
                snprintf(old, sizeof(old), "%s", in_ + 1);
                t.eraseBack(tl, static_cast<uint8_t>(shown < 255 ? shown : 255));
                memcpy(in_, f.buf, have);
                in_[have]     = static_cast<char>(k);
                in_[have + 1] = '\0';
                inLen_        = static_cast<uint8_t>(have + 1);
                t.text(tl, in_);
                strncpy(f.buf, old, f.cap);
                f.buf[f.cap] = '\0';
                changed(focus_, t, tl);
                return Res::Editing;
            }
        }
        if (picked && digit) return Res::Editing;        // a pick, then a number: one or the other
        if (inLen_ && number && !digit) return Res::Editing;   // a number, then a letter
        if (number && inLen_ >= 3) return Res::Editing;
    }
    // Line mode: a letter picks, and another letter picks again in place of
    // the word shown, so the same letter twice steps through its matches as
    // it does on a positional form. A digit is a number, not a pick.
    if ((f.flags & FF_CYCLE) && (inLen_ == 0 || picked) && !digit) {
        size_t shown = picked ? strlen(f.buf) : 0;
        if (!picked) snprintf(in_ + 1, sizeof(in_) - 1, "%s", f.buf);   // what Backspace restores
        if (cycle(f, k)) {
            if (shown) t.eraseBack(tl, static_cast<uint8_t>(shown < 255 ? shown : 255));
            t.text(tl, f.buf);
            in_[0] = k == ' ' ? 1 : 2;                   // no letter of the word typed, or its first
            inLen_ = 1;
            changed(focus_, t, tl);
            return Res::Editing;
        }
        if (picked) return Res::Editing;                 // after a pick: a pick, Backspace or Enter
    }
    if (k < 0x20 || k > 0x7E || inLen_ >= f.cap || inLen_ >= BBS_PROFILE_MAX) return Res::Editing;
    in_[inLen_++] = static_cast<char>(k);
    t.ch(tl, (f.flags & FF_MASK) ? '*' : static_cast<char>(k));
    return Res::Editing;
}
