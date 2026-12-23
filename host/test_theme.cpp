// Checks for the themes (1.3.0), with no board, card or session in it.
//
// Colour is invisible to every test that strips escapes, so this one reads
// the escape stream itself, byte for byte. What it pins, each a thing that
// has shipped wrong here before or that the spec settled:
//   - every ANSI colour leads with SGR 0 and paints the theme's background,
//     the default theme included (black, so PowerShell's blue cannot show);
//   - no theme ever sends SGR 27, which ANSI.SYS and SyncTERM do not honour;
//   - the nine UI colours are remapped, the other six pass through, and a
//     literal colour is the colour named in every theme;
//   - a title bar is one SGR on ANSI, reverse on and off on PETSCII;
//   - plain ASCII gets no colour bytes at all.
//
// Copyright 2026 - Robert Mech
// SPDX-License-Identifier: GPL-3.0-or-later
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>
#include "../src/core/term.h"
#include "../src/core/theme.h"

static int fails = 0, passes = 0;

static void check(const char* what, bool ok) {
    printf("  %s  %s\n", ok ? "PASS" : "FAIL", what);
    if (ok) ++passes; else ++fails;
}

struct Sink : ByteSink {
    std::string out;
    bool put(const uint8_t* d, size_t n) override {
        out.append(reinterpret_cast<const char*>(d), n);
        return true;
    }
};

static std::string ansi(Color c, bool literal = false) {
    Term t;
    t.setType(TermType::Ansi, Charset::Cp437, 80, 24);
    Sink s;
    if (literal) t.colorLiteral(s, c);
    else         t.color(s, c);
    return s.out;
}

static std::string pet(Color c) {
    Term t;
    t.setType(TermType::Pet40, Charset::Petscii, 40, 25);
    Sink s;
    t.color(s, c);
    return s.out;
}

// What an ANSI terminal shows after a stream of SGRs: fg, bold, bg, reverse.
struct Attr { int fg = 7, bg = 0; bool bold = false, rev = false; };
static void interpret(const std::string& s, Attr& a) {
    for (size_t i = 0; i + 1 < s.size(); ++i) {
        if (s[i] != '\x1b' || s[i + 1] != '[') continue;
        size_t j = i + 2;
        std::string body;
        while (j < s.size() && s[j] != 'm' && ((s[j] >= '0' && s[j] <= '9') || s[j] == ';')) body += s[j++];
        if (j >= s.size() || s[j] != 'm') continue;
        if (body.empty()) body = "0";
        size_t k = 0;
        while (k <= body.size()) {
            size_t e = body.find(';', k);
            if (e == std::string::npos) e = body.size();
            int v = atoi(body.substr(k, e - k).c_str());
            if (v == 0) a = Attr();
            else if (v == 1) a.bold = true;
            else if (v == 7) a.rev = true;
            else if (v >= 30 && v <= 37) a.fg = v - 30;
            else if (v >= 40 && v <= 47) a.bg = v - 40;
            k = e + 1;
        }
        i = j;
    }
}

struct Refuser : ByteSink {
    bool refuse = false;
    std::string out;
    bool put(const uint8_t* d, size_t n) override {
        if (refuse) return false;
        out.append(reinterpret_cast<const char*>(d), n);
        return true;
    }
};

static bool hasSgr27(const std::string& s) {
    return s.find("\x1b[27m") != std::string::npos || s.find(";27m") != std::string::npos;
}

int main() {
    printf("test_theme\n");
    const uint8_t none[theme::kPicks] = {};

    // --- µnleashed, the default ------------------------------------------
    theme::set(0, none);
    check("body is 37 on a painted black background", ansi(Color::Body) == "\x1b[0;37;40m");
    check("Grey (the UI's body) is body", ansi(Color::Grey) == "\x1b[0;37;40m");
    check("DarkGrey (a note) is dim, 1;30", ansi(Color::DarkGrey) == "\x1b[0;30;1;40m");
    check("a handle is amber 33, not green", ansi(Color::Handle) == "\x1b[0;33;40m");
    check("a rule is dark cyan 36", ansi(Color::Rule) == "\x1b[0;36;40m");
    check("the wordmark is bright magenta, which the enum could not say before",
          ansi(Color::Ident) == "\x1b[0;35;1;40m");
    check("a title bar is one SGR, black on cyan", ansi(Color::Title) == "\x1b[0;30;46m");
    check("Red passes through as itself", ansi(Color::Red) == "\x1b[0;31;40m");
    check("a literal LightGreen is LightGreen", ansi(Color::LightGreen, true) == "\x1b[0;32;1;40m");
    check("PETSCII body is light grey", pet(Color::Body) == "\x9b");
    check("PETSCII dim is grey, readable on a C64's blue (was dark grey 0x97)",
          pet(Color::DarkGrey) == "\x98");
    check("PETSCII title bar: reverse on, then cyan", pet(Color::Title) == std::string("\x12\x9f"));

    // A bar on PETSCII ends at the next colour.
    {
        Term t;
        t.setType(TermType::Pet40, Charset::Petscii, 40, 25);
        Sink s;
        t.color(s, Color::Title);
        t.color(s, Color::Body);
        check("PETSCII: the colour after a bar sends reverse off first",
              s.out == std::string("\x12\x9f\x92\x9b"));
    }
    // A reverse somebody asked for survives a colour change, on ANSI as ;7.
    {
        Term t;
        t.setType(TermType::Ansi, Charset::Cp437, 80, 24);
        Sink s;
        t.reverse(s, true);
        t.color(s, Color::White);
        t.reverse(s, false);
        check("reverse is ;7 inside the colour, and off re-asserts the colour",
              s.out == "\x1b[7m\x1b[0;37;1;40;7m\x1b[0;37;1;40m");
        check("no SGR 27 in a reverse round trip", !hasSgr27(s.out));
    }
    // cls and reset paint the theme's background, never a bare ESC[0m.
    {
        Term t;
        t.setType(TermType::Ansi, Charset::Cp437, 80, 24);
        Sink s;
        t.init(s);
        check("init paints body on black before clearing", s.out == "\x1b[0;37;40m\x1b[2J\x1b[H");
        s.out.clear();
        t.reset(s);
        check("reset is body, not ESC[0m", s.out == "\x1b[0;37;40m");
        s.out.clear();
        t.color(s, Color::Key);
        t.cls(s);
        check("cls re-asserts the colour so the clear is painted",
              s.out == "\x1b[0;33;1;40m\x1b[0;33;1;40m\x1b[2J\x1b[H");
    }
    // Plain ASCII: nothing.
    {
        Term t;
        t.setType(TermType::Ascii, Charset::Ascii, 80, 24);
        Sink s;
        for (uint8_t c = 0; c < 30; ++c) t.color(s, static_cast<Color>(c));
        t.reset(s);
        t.reverse(s, true);
        t.reverse(s, false);
        check("plain ASCII gets no colour bytes in any role", s.out.empty());
    }

    // --- every theme: SGR 0 first, its own background, no SGR 27 ---------
    const char* bgs[] = { "40", "40", "40", "44", "41" };
    for (uint8_t th = 0; th < theme::kCustom; ++th) {
        theme::set(th, none);
        bool lead = true, paint = true, no27 = true;
        for (uint8_t c = 0; c < 30; ++c) {
            std::string e = ansi(static_cast<Color>(c));
            if (e.compare(0, 4, "\x1b[0;") != 0) lead = false;
            if (hasSgr27(e)) no27 = false;
            // A bar paints its own background; everything else the theme's.
            bool isBar = theme::roleOf(static_cast<Color>(c)) != 0xFF &&
                         theme::role(theme::roleOf(static_cast<Color>(c))).bar;
            if (!isBar && e.find(std::string(";") + bgs[th] + "m") == std::string::npos) paint = false;
        }
        char what[96];
        snprintf(what, sizeof(what), "%s: every colour leads with SGR 0", theme::key(th));
        check(what, lead);
        snprintf(what, sizeof(what), "%s: every colour paints background %s", theme::key(th), bgs[th]);
        check(what, paint);
        snprintf(what, sizeof(what), "%s: never SGR 27", theme::key(th));
        check(what, no27);
    }
    theme::set(3, none);
    check("C64 blue: body is bright blue on blue", ansi(Color::Body) == "\x1b[0;34;1;44m");
    check("C64 blue: a title bar is blue ink on cyan", ansi(Color::Title) == "\x1b[0;34;46m");
    theme::set(4, none);
    check("Hot Dog Stand: body is bright yellow on red", ansi(Color::Body) == "\x1b[0;33;1;41m");
    check("Hot Dog Stand: risk is a black box with yellow text", ansi(Color::Risk) == "\x1b[0;33;1;40m");
    // It was 31 on 41, the same colour twice: a caller's @RED@ words were
    // there and nobody could read them (1.3.0).
    check("Hot Dog Stand: a literal red is a red that shows on the red screen",
          ansi(Color::Red, true) == "\x1b[0;31;1;41m");
    // Found by the code review: Hot Dog's risk is a bar on ANSI only, and an
    // erase under a bar must not paint the bar's black across the red screen.
    check("Hot Dog Stand on PETSCII: risk is plain light red, no reverse",
          pet(Color::Risk) == "\x96");
    {
        Term t;
        t.setType(TermType::Ansi, Charset::Cp437, 80, 24);
        Sink s;
        t.color(s, Color::Risk);
        s.out.clear();
        t.cls(s);
        check("Hot Dog Stand: a cls after risk clears on the red ground",
              s.out == "\x1b[0;33;1;41m\x1b[2J\x1b[H");
        t.color(s, Color::Risk);
        s.out.clear();
        t.eraseEol(s, 5);
        check("Hot Dog Stand: an erase under risk is on the red ground, and risk comes back",
              s.out == "\x1b[0;33;1;41m\x1b[K\x1b[0;33;1;40m");
        s.out.clear();
        t.eraseBack(s, 3);
        check("Hot Dog Stand: a rub-out under risk likewise",
              s.out == "\x1b[3D\x1b[0;33;1;41m\x1b[K\x1b[0;33;1;40m");
        s.out.clear();
        t.eraseBack(s, 1);
        check("Hot Dog Stand: and so is a rub-out of one character",
              s.out == "\x1b[0;33;1;41m\b \b\x1b[0;33;1;40m");
        t.color(s, Color::Body);
        s.out.clear();
        t.eraseBack(s, 1);
        check("with no bar it is the three bytes it always was", s.out == "\b \b");
    }
    theme::set(0, none);
    {
        Term t;
        t.setType(TermType::Pet40, Charset::Petscii, 40, 25);
        Sink s;
        t.color(s, Color::Title);
        t.nl(s);
        t.color(s, Color::Title);
        check("PETSCII: a bar on the next line sends reverse on again (a RETURN ended it)",
              s.out == std::string("\x12\x9f\x0d\x12\x9f"));
    }
    theme::set(1, none);
    check("Amber: a key is bright amber", ansi(Color::Key) == "\x1b[0;33;1;40m");
    check("Amber on PETSCII: a key is white (a C64 has no amber)", pet(Color::Key) == "\x05");

    // --- compact draws (1.3.0) --------------------------------------------
    // A form's full draw sends only what changed between colours, and only
    // while nothing has to be turned off. Checked as what the terminal ends
    // up showing, after every step of a long pseudo-random walk, against the
    // same walk sent whole, in every prebuilt theme.
    for (uint8_t th = 0; th < theme::kCustom; ++th) {
        theme::set(th, none);
        Term full, cmp;
        full.setType(TermType::Ansi, Charset::Cp437, 80, 24);
        cmp.setType(TermType::Ansi, Charset::Cp437, 80, 24);
        Sink fs, cs;
        Attr fa, ca;
        cmp.compact(true);
        bool same = true, smaller = false;
        uint32_t x = 12345u + th;
        for (int step = 0; step < 4000 && same; ++step) {
            x = x * 1103515245u + 12345u;
            const int op = static_cast<int>((x >> 16) % 34);
            fs.out.clear(); cs.out.clear();
            if (op < 30) {
                const Color c = static_cast<Color>(op);
                full.color(fs, c); cmp.color(cs, c);
            } else if (op < 32) {
                full.reverse(fs, op == 30); cmp.reverse(cs, op == 30);
            } else {
                const Color c = static_cast<Color>(op - 32 + 2);
                full.colorLiteral(fs, c); cmp.colorLiteral(cs, c);
            }
            interpret(fs.out, fa); interpret(cs.out, ca);
            same = fa.fg == ca.fg && fa.bg == ca.bg && fa.bold == ca.bold && fa.rev == ca.rev;
            if (cs.out.size() < fs.out.size()) smaller = true;
            if (!same) printf("    step %d op %d: full '%s' compact '%s'\n", step, op, fs.out.c_str() + 1, cs.out.c_str() + 1);
        }
        char what[96];
        snprintf(what, sizeof(what), "%s: a compact draw leaves the terminal exactly as a whole one", theme::key(th));
        check(what, same);
        snprintf(what, sizeof(what), "%s: and is shorter somewhere", theme::key(th));
        check(what, smaller);
    }
    theme::set(0, none);
    {
        Term t;
        t.setType(TermType::Ansi, Charset::Cp437, 80, 24);
        Sink s;
        t.compact(true);
        t.color(s, Color::Grey);
        t.color(s, Color::DarkGrey);
        t.color(s, Color::LightBlue);
        t.color(s, Color::Grey);
        check("compact: body whole, dim adds bold and a colour, action only a colour, body whole again",
              s.out == "\x1b[0;37;40m\x1b[30;1m\x1b[34m\x1b[0;37;40m");
        s.out.clear();
        t.compact(false);
        t.color(s, Color::Grey);
        check("after the draw, a colour is whole again even when it did not change",
              s.out == "\x1b[0;37;40m");
    }
    {
        Term t;
        t.setType(TermType::Ansi, Charset::Cp437, 80, 24);
        Refuser r;
        t.compact(true);
        t.color(r, Color::Grey);
        r.refuse = true;
        t.color(r, Color::DarkGrey);            // lost: the terminal never saw it
        r.refuse = false;
        r.out.clear();
        t.color(r, Color::LightBlue);
        check("compact: after a refused write the next colour is sent whole",
              r.out == "\x1b[0;34;1;40m");
    }

    // --- Custom ----------------------------------------------------------
    uint8_t picks[theme::kPicks];
    theme::defaultPicks(0, picks);
    const char* want[theme::kRoles] = { "cyan", "cyan", "cyan", "ltgrey", "darkgrey", "white",
        "yellow", "ltblue", "yellow", "purple", "ltgreen", "yellow", "ltred", "yellow" };
    bool fill = true;
    for (uint8_t r = 0; r < theme::kRoles; ++r)
        if (strcmp(colorName(static_cast<Color>(theme::customPick(picks, r))), want[r])) {
            printf("    role %s filled %s, wanted %s\n", theme::roleKey(r),
                   colorName(static_cast<Color>(theme::customPick(picks, r))), want[r]);
            fill = false;
        }
    check("Custom from µnleashed fills the spec's picks", fill);
    {
        // SysConfig's default picks must be the same fill, written by hand
        // in sysconfig.h; this is what keeps the two from drifting.
        const uint8_t shipped[theme::kPicks] = { 0x33, 0xF3, 0x1B, 0xE7, 0x47, 0x7D, 0x7A };
        check("SysConfig's default picks are µnleashed's fill", !memcmp(picks, shipped, sizeof(picks)));
    }
    theme::setPick(picks, 0, static_cast<uint8_t>(Color::Blue));
    theme::setPick(picks, 3, static_cast<uint8_t>(Color::Green));
    uint32_t g0 = theme::generation();
    theme::set(theme::kCustom, picks);
    check("setting a theme moves the generation", theme::generation() != g0);
    check("Custom: a dark bar gets bright white ink", ansi(Color::Title) == "\x1b[0;37;1;44m");
    check("Custom: body is the pick", ansi(Color::Body) == "\x1b[0;32;40m");
    check("Custom: PETSCII body is the pick", pet(Color::Body) == "\x1e");
    g0 = theme::generation();
    theme::set(theme::kCustom, picks);
    check("setting the same theme again does not move the generation", theme::generation() == g0);

    // Every role one colour, black: the page that would put it right has to
    // be readable, so ink on its own background is never sent.
    {
        uint8_t black[theme::kPicks];
        for (uint8_t r = 0; r < theme::kRoles; ++r) theme::setPick(black, r, 0);
        theme::set(theme::kCustom, black);
        bool seen = true;
        for (uint8_t r = 0; r < theme::kRoles; ++r) {
            const std::string e = ansi(static_cast<Color>(16 + r));
            if (e.find("30;40") != std::string::npos) seen = false;
        }
        check("Custom, all black: no role is black on black", seen);
        theme::set(theme::kCustom, picks);
    }

    // --- Scoped (the preview) --------------------------------------------
    theme::set(0, none);
    g0 = theme::generation();
    {
        theme::Scoped sc(4, nullptr);
        check("a preview draws in its own theme", ansi(Color::Body) == "\x1b[0;33;1;41m");
    }
    check("and the board's theme is back after it", ansi(Color::Body) == "\x1b[0;37;40m");
    check("a preview does not move the generation", theme::generation() == g0);

    // --- names ------------------------------------------------------------
    check("byKey finds every key", theme::byKey("unleashed") == 0 && theme::byKey("HOTDOG") == 4 &&
                                   theme::byKey("custom") == theme::kCustom);
    check("byKey refuses a stranger", theme::byKey("plaid") == theme::kThemes);
    check("the seven colours that vanish on blue", theme::hardOnBlue(static_cast<uint8_t>(Color::DarkGrey)) &&
          theme::hardOnBlue(static_cast<uint8_t>(Color::Purple)) && !theme::hardOnBlue(static_cast<uint8_t>(Color::Grey)));

    printf("test_theme: %d passed, %d failed\n", passes, fails);
    return fails ? 1 : 0;
}
