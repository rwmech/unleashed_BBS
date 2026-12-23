/*
 * ===========================================================================
 *  µnleashed BBS
 *  Electronic freedom on a microcontroller.
 * ===========================================================================
 *
 * File:         src/core/bbs_sysop.cpp
 * Module:       Core / staff access
 *
 * Purpose:      Staff access.
 *                  Sysop: BYE <sysop_password> from any node or the busy line
 *                  moves the session to the hidden sysop node and frees its
 *                  caller node. Every permission, always.
 *                  Co-sysop 1/2: BYE <cosysopN_password> keeps the session on
 *                  its caller node and grants that level's column of the
 *                  [access] matrix in system.cfg.
 *                  Commands: NODES KICK BROADCAST SNOOP TIME n +/-m SHOW HIDE
 *                  LURK BANS UNBAN DROP (see COMMANDS.md). A command the
 *                  session does not hold answers as an unknown command.
 *
 * Libraries:    none (libc)
 * Targets:      ESP32-WROOM-32E (ESP-IDF 5.3.1) and the Linux host build
 * See also:     COMMANDS.md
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

#include "bbs.h"
#include "disk.h"              // fopen and opendir that tell the drive light (1.1.1)
#include "claims.h"
#include "bbs_util.h"
#include "clock.h"
#include "plugin.h"
#include "sysconfig.h"
#include "tzones.h"
#include "silent.h"
#include "linkfam.h"
#include "photos.h"
#include "portmap.h"           // CONFIG network's "Mapped" row (1.2.2)
#include "theme.h"             // CONFIG theme and CONFIG colours (1.3.0)
#include "cfgwidth.h"          // every label and note against its column, at build time
#include "../plugins/link.h"   // CONFIG sats (1.2.0): the link's pairings
#include "satwords.h"
#include "../platform/platform.h"
// CONFIG draws the lights' pixel pages from the plugin's own word lists,
// the way it already knows the file areas' and the forums' packed formats.
#include "../plugins/lights.h"
#include "../plugins/chat.h"

#include <climits>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <cctype>
#ifdef ESP_PLATFORM
#include "soc/uart_pins.h"  // U0TXD_GPIO_NUM, U0RXD_GPIO_NUM: the console's pins, per chip
#endif

using namespace bbsu;

namespace {

void say(Term& t, Timeline& tl, Color c, const char* s) {
    t.color(tl, c);
    t.text(tl, s);
}

} // namespace

// ---------------------------------------------------------------------------
// cmdShow / cmdLurk: presence for staff (dispatch and permission checks
// come from the command table in bbs_shell.cpp)
// ---------------------------------------------------------------------------
//
// 1.3.0: going invisible reads as hanging up, and coming back as calling in
// (Rob: "This gives true 'Lurk' not just vanish"). Every other caller gets
// exactly the line a real logoff or login posts, at once as a real one is,
// and only when what they could see actually changed: HIDE while hidden and
// SHOW while shown say nothing to anybody. The room does the same through
// onPresence. A lurker still receives everything; only what others are
// told changes.
void Bbs::cmdShow(Session& s, bool show) {
    const bool was = s.visible && !s.lurk;
    if (show) {
        s.visible = true;
        s.lurk    = false;
        s.dnd     = false;
        say(s.term, s.tl, Color::Cyan, "You are listed in WHO.");
    } else {
        s.visible = false;
        say(s.term, s.tl, Color::Cyan, "You are hidden from WHO.");
    }
    seenChanged(s, was);
}

void Bbs::cmdLurk(Session& s) {
    const bool was = s.visible && !s.lurk;
    s.lurk = !s.lurk;
    if (s.lurk) { s.visible = false; s.dnd = true; }
    else        { s.dnd = false; }
    say(s.term, s.tl, Color::Cyan, s.lurk ? "Lurking: hidden, pages off." : "Lurk off: still hidden, pages on.");
    seenChanged(s, was);
}

// seenChanged: the notice and the hook, only when what others can see moved.
void Bbs::seenChanged(Session& s, bool was) {
    const bool now = s.visible && !s.lurk;
    if (now == was) return;
    if (s.loggedIn && (s.role == Role::Caller || s.role == Role::Sysop)) {
        char msg[BBS_USER_MAX + 32];
        // The call log follows what everybody is told (logCall): the call
        // ends here as a hang-up's does, and SHOW starts another.
        const uint32_t ms = plat::millis();
        if (now) showPart(s, ms);
        else     logCall(s, ms, false);
        if (now) {
            arrivalText(s, msg, sizeof(msg));
            noticeAll(s, msg, BusKind::Arrival);
        } else {
            leaveText(s, msg, sizeof(msg));
            noticeAll(s, msg);
        }
    }
    presenceChanged(s);          // the public count just moved
}

// arrivalText / leaveText: the ONE spelling of each line (1.3.0), shared by
// a real login, a real logoff and SHOW, HIDE and LURK, so the two can never
// be told apart by their words.
void Bbs::arrivalText(const Session& s, char* out, size_t n) {
    snprintf(out, n, "*** %s is on node %s", s.user, nodeName(s).t);
}

// Off the sysop node it names no node: callers saw them arrive on a caller's
// line, and "left node S" is a line nobody was ever told had anybody on it.
void Bbs::leaveText(const Session& s, char* out, size_t n) {
    if (s.role == Role::Sysop) { snprintf(out, n, "*** %s logged off", s.user); return; }
    snprintf(out, n, "*** %s left node %s", s.user, nodeName(s).t);
}

// ---------------------------------------------------------------------------
// markAccount: remember the rank on the account that just used a staff
// password. Guests and the busy line have no account to mark.
// ---------------------------------------------------------------------------
namespace {
// markRecord: the rank onto the account in users.txt, and its id back. Never
// inlined, so the record is off the stack before markAccount goes on to
// save the fallback, whose chat::sysopChanged reads users.txt again.
__attribute__((noinline)) uint32_t markRecord(const char* handle, Access level) {
    UserRec u;                                     // on the stack since 1.1.0
    if (!users::find(handle, u)) return 0;
    if (u.level < static_cast<uint8_t>(level)) {
        u.level = static_cast<uint8_t>(level);
        if (users::update(u.handle, u) == users::Result::Ok)
            plat::log("bbs: account '%s' marked %s", u.handle, syscfg::levelName(level));
    }
    return u.id;
}
} // namespace

void Bbs::markAccount(Session& s, Access level) {
    s.rank = static_cast<uint8_t>(level) > s.rank ? static_cast<uint8_t>(level) : s.rank;
    if (s.guest || !s.user[0]) return;
    uint32_t id = markRecord(s.user, level);
    // The last account to elevate to sysop, whichever way it did (1.1.0):
    // where missed rings go while CONFIG names no sysop account.
    if (level == Access::Sysop && id && id != sysopLast_) sysopLastSave(id);
}

// ===========================================================================
// The sysop's account (1.1.0, Rob: "Missed sysop pages go to one account")
//
// Not every account the sysop password ever marked: marks are never taken
// off, so a board where several people have typed it once would mail every
// ring to all of them, each copy one of the board's 64 mail slots. One
// account, named in CONFIG board by handle and held by id; the last account
// to elevate to sysop when that is unset or gone.
// ===========================================================================

namespace {

// accountId: the id of the live account with this handle, 0 when there is
// none or it is retired, with the handle as the file spells it copied to
// out (which may be handle itself). Never inlined, so the record is off the
// stack again before configSave or linkSysop goes on to
// write the file.
__attribute__((noinline)) uint32_t accountId(const char* handle, char* out, size_t n) {
    UserRec u;
    if (!users::find(handle, u) || u.retired || !u.id) return 0;
    snprintf(out, n, "%s", u.handle);
    return u.id;
}

void sysopLastPath(char* out, size_t n) {
    snprintf(out, n, "%s/%s", plat::userBase(), BBS_SYSOP_LAST_FILE);
}

} // namespace

// sysopLastLoad / sysopLastSave: the fallback's id in its own small file on
// userdata. Not in system.cfg: it is the board's record of what happened,
// not a setting, so it is not in CONFIG or a backup either (the way
// wifi.last is kept). Written through a temp file and a rename, which on
// LittleFS replaces the old one in a single step.
void Bbs::sysopLastLoad() {
    char path[96];
    sysopLastPath(path, sizeof(path));
    sysopLast_ = 0;
    FILE* f = disk::open(path, "r");
    if (!f) return;
    char line[16] = "";
    if (fgets(line, sizeof(line), f)) sysopLast_ = static_cast<uint32_t>(strtoul(line, nullptr, 10));
    fclose(f);
}

void Bbs::sysopLastSave(uint32_t id) {
    char path[96], tmp[104];
    sysopLastPath(path, sizeof(path));
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE* f = disk::open(tmp, "w");
    if (!f) return;
    bool ok = fprintf(f, "%lu\n", static_cast<unsigned long>(id)) > 0;
    if (fclose(f) != 0) ok = false;
    if (!ok || rename(tmp, path) != 0) {
        remove(tmp);
        plat::log("bbs: could not record the last sysop account");
        return;
    }
    sysopLast_ = id;
    // Where the sysop's mail is may just have moved. Only when CONFIG names
    // nobody, or names an account that is gone; asking costs a pass then.
    chat::sysopChanged();
}

// sysopAccount: see bbs.h
bool Bbs::sysopAccount(UserRec& out) {
    // By id, from the accounts' index (1.1.2): a seek for each id, where
    // this was a walk of every account, at every elevation and every
    // sysop's login.
    const uint32_t cfgId = syscfg::get().sysopId;
    if (cfgId && users::byId(cfgId, out) && !out.retired) return true;
    if (sysopLast_ && users::byId(sysopLast_, out) && !out.retired &&
        out.level >= static_cast<uint8_t>(Access::Sysop))
        return true;
    return false;
}

// isSysopAccount: see bbs.h. Only the fallback while an id is configured
// needs the file: the configured account may be retired or gone.
bool Bbs::isSysopAccount(uint32_t id) {
    if (!id) return false;
    uint32_t cfgId = syscfg::get().sysopId;
    if (id != cfgId && id != sysopLast_) return false;
    // Either may name an account that is retired, gone, or (the fallback)
    // not marked sysop; sysopAccount is the one answer to all of that. Only
    // the sysop's own account ever pays for the pass.
    UserRec u;
    return sysopAccount(u) && u.id == id;
}

// isSysopAccount(record): see bbs.h. sysopAccount's answer, from the
// record: the configured account is this one while it is live; the
// fallback is this one while nothing is configured and it is marked sysop.
// The fallback while an id IS configured depends on whether that account is
// live, which only the file knows, and goes to the id form.
bool Bbs::isSysopAccount(const UserRec& u) {
    if (!u.id) return false;
    const uint32_t cfgId = syscfg::get().sysopId;
    if (u.id == cfgId) return !u.retired;
    if (u.id != sysopLast_) return false;
    if (cfgId) return isSysopAccount(u.id);
    return !u.retired && u.level >= static_cast<uint8_t>(Access::Sysop);
}

// linkSysop: see bbs.h. Written the way CONFIG board writes it, handle and
// id together, and read back at once so the rest of the setup sees it.
void Bbs::linkSysop(const Session& s) {
    if (s.guest || !s.user[0]) return;
    char handle[BBS_USER_MAX + 1];
    uint32_t n = accountId(s.user, handle, sizeof(handle));
    if (!n) return;
    char id[12];
    snprintf(id, sizeof(id), "%lu", static_cast<unsigned long>(n));
    const syscfg::KeyVal kv[] = { { "sysop_handle", handle }, { "sysop_id", id } };
    char err[80] = "";
    if (!syscfg::write(kv, 2, nullptr, err, sizeof(err)) || !syscfg::reload(err, sizeof(err))) {
        plat::log("bbs: could not name '%s' the sysop's account: %s", handle, err);
        return;
    }
    plat::log("bbs: '%s' (id %s) is the sysop's account", handle, id);
    chat::sysopChanged();
}

// ---------------------------------------------------------------------------
// rememberStaff / restoreStaff: type the staff password once a week, not
// once a call.
//
// See UserRec for why this is bound to an address and why the sysop is
// excluded. The short version: account passwords cross this board in the
// clear on every login, so remembering staff access against the account
// alone would make a sniffed account password worth a week of staff rights.
// ---------------------------------------------------------------------------
namespace { constexpr uint32_t kStaffWindow = 7u * 24u * 60u * 60u; }   // one week

void Bbs::rememberStaff(const Session& s, Access level) {
    if (s.guest || !s.user[0]) return;
    if (s.line) return;          // a stream line has no address to bind it to (1.3.0)
    if (level == Access::Sysop || level == Access::None) return;   // never the sysop
    if (!clk::valid()) return;                    // no clock, nothing to date it by
    UserRec u;
    if (!users::find(s.user, u)) return;
    // Saving it is a rewrite of the whole of users.txt, on the loop, at every
    // co-sysop elevation (1.1.2, audit item 14: 90-138 ms with a few dozen
    // accounts). Not when the account already says this level from this
    // address within the last day: the week then runs from the day's first
    // elevation, at most a day short of it.
    const uint32_t now = clk::epoch();
    if (u.staffLevel == static_cast<uint8_t>(level) && !strcmp(u.staffIp, s.ip) &&
        u.staffAt && now >= u.staffAt && now - u.staffAt < 24u * 60u * 60u)
        return;
    u.staffAt    = now;
    u.staffLevel = static_cast<uint8_t>(level);
    snprintf(u.staffIp, sizeof(u.staffIp), "%s", s.ip);
    users::update(u.handle, u);
}

void Bbs::restoreStaff(Session& s) {
    if (s.guest || !s.user[0] || s.role != Role::Caller) return;
    // A stream line's "address" is its name, the same for every caller on
    // it (and on every line of its kind), so nothing remembered by address
    // is given over one (1.3.0).
    if (s.line) return;
    if (s.level != Access::None) return;           // already elevated this call

    // No clock means no way to tell whether the week has elapsed, so it
    // fails closed and asks for the password. Guessing "probably still
    // valid" on a board whose clock has not synced is how a window becomes
    // permanent.
    if (!clk::valid()) return;

    // The account the password was just checked against, when the session
    // still holds it (1.1.2): at the login, which is the only caller, it
    // always does. Read again otherwise.
    UserRec u;
    if (s.edit.id && s.edit.id == s.acctId && bbsu::ieq(s.edit.handle, s.user)) u = s.edit;
    else if (!users::find(s.user, u)) return;
    if (!u.staffLevel || !u.staffAt || !u.staffIp[0]) return;

    uint32_t nowEpoch = clk::epoch();
    if (nowEpoch < u.staffAt || nowEpoch - u.staffAt > kStaffWindow) return;  // expired
    if (strcmp(u.staffIp, s.ip) != 0) return;      // somewhere else: type it again

    Access lv = static_cast<Access>(u.staffLevel);
    if (lv == Access::Sysop || lv == Access::None) return;
    s.level = lv;
    s.perms = syscfg::permsFor(lv);
    char buf[72];
    snprintf(buf, sizeof(buf), "%s access, remembered from %s.", syscfg::levelName(lv), s.ip);
    say(s.term, s.tl, Color::Cyan, buf);
    s.term.nl(s.tl);
    plat::log("bbs: node %s %s access restored for %s from %s",
              nodeName(s).t, syscfg::levelName(lv), s.user, s.ip);
}

// ---------------------------------------------------------------------------
// localAddr: is this caller on the same network as the board?
//
// The session carries the dotted quad (IPv4 only: the listener is AF_INET),
// read back into an address and put to the board's one rule, localNet
// (guard.h), which the backup port asks too (1.1.1). The published
// default's local-only rule, the second sysop in place and the setup offer
// all come through here, so 100.64/10 is local to all of them, or to none,
// as CONFIG network says.
// ---------------------------------------------------------------------------
bool Bbs::localAddr(const char* ip) {
    uint32_t a = 0;
    if (!ip || !ipFromText(ip, a)) return false;
    return localNet(a, syscfg::get().cgnatLocal);
}

// ---------------------------------------------------------------------------
// elevate: move a caller (or busy-line guest) onto the sysop node
//
// The sysop node holds one caller, and it has to: it is a single hidden
// Session. A second sysop used to be hung up on, which is safe and is also
// useless to the person running the board, who wants a dashboard open in one
// window and somewhere to work in another.
//
// So when the node is taken and the caller is on the local network, they get
// sysop rights in place, on their own caller line, exactly the way a
// co-sysop does. The line stays visible in WHO, which is right: the hidden
// node is a property of that one node, not of being the sysop, and a second
// sysop session that is invisible to everybody would be worse.
//
// Local only, on purpose. Somebody arriving from the internet with the
// password still gets the old behaviour, so the board never has two sysop
// sessions open to the outside world at once.
// ---------------------------------------------------------------------------
void Bbs::elevate(Session& s, uint32_t now, bool setup, bool atLogin) {
    if (sysop_.st != SState::Free) {
        if (s.role == Role::Caller && localCaller(s)) {
            plat::log("bbs: sysop node in use, node %s takes sysop in place (%s)",
                      nodeName(s).t, s.ip);
            coElevate(s, Access::Sysop, now, setup, atLogin);
            return;
        }
        plat::log("bbs: sysop node in use, node %s logs off instead", nodeName(s).t);
        goodbye(s, now);
        return;
    }
    NodeStr from = nodeName(s);
    bool fromNode = s.role == Role::Caller;
    const bool unseen = s.loggedIn && !(s.visible && !s.lurk);   // a hidden co-sysop

    moveSession(s, sysop_, 0, Role::Sysop);

    Session& d = sysop_;
    d.level      = Access::Sysop;
    d.perms      = syscfg::permsFor(Access::Sysop);
    // Visible, not lurking. The common case is the sysop being around, so
    // being seen should be the default and disappearing should be the thing
    // you ask for. Starting hidden meant a board could have its operator on
    // it and look empty to every caller, which is the opposite of what a
    // sysop node is for.
    d.visible    = true;
    d.lurk       = false;
    d.dnd        = false;
    d.busyLoginUntil = 0;
    d.timeWarned = 0;
    markAccount(d, Access::Sysop);
    if (!d.loggedIn) {                        // busy-line guest was never logged in
        d.loggedIn   = true;
        d.loginAt    = now;
        d.partAt     = now;
        d.loginEpoch = clk::epoch();
    }

    Term& t = d.term;
    Timeline& tl = d.tl;
    char buf[48];
    t.color(tl, Color::LightGreen);
    t.text(tl, "You've been switched to the SysOp node.");
    t.nl(tl);
    t.color(tl, Color::Grey);
    if (fromNode) {
        snprintf(buf, sizeof(buf), "Node %s is free for callers.", from.t);
        t.text(tl, buf);
        t.nl(tl);
    }
    t.text(tl, "Shown in WHO. LURK makes you invisible.");
    t.nl(tl);
    // Why the board last started, here as well as on a co-sysop's line
    // (1.1.0). After a BOOT reset of the password this is the very login it
    // is for, and it only ever reached coElevate before. On the setup path
    // the setup screen clears the screen first, so it waits for the first
    // prompt after the setup instead (staffArrival, noticeOwed_).
    if (setup) noticeOwed_ = d.id;
    else       staffArrival(d);
    t.color(tl, Color::Grey);
    t.text(tl, "HELP for commands.");
    t.nl(tl);

    plat::log("bbs: node %s -> sysop node (%s, %s)", from.t, d.user, d.ip);
    // The sysop arrives visible now, so the public caller count just moved
    // and the directory should hear about it. Without this a board would
    // advertise one fewer caller than it has until the next login.
    // Somebody who had hidden (and so "left") is back, and is said to be.
    if (unseen) seenChanged(d, false);
    else        presenceChanged(d);
    if (setup) { beginSetup(d, now); return; }
    staffLanding(d, now, atLogin);
}

// ---------------------------------------------------------------------------
// coElevate: grant a co-sysop level in place. No special line: the session
// keeps its caller node and stays visible until it uses HIDE or LURK.
// ---------------------------------------------------------------------------
void Bbs::coElevate(Session& s, Access level, uint32_t now, bool setup, bool atLogin) {
    s.level      = level;
    s.perms      = syscfg::permsFor(level);
    s.timeWarned = 0;
    markAccount(s, level);
    rememberStaff(s, level);        // so it need not be typed again this week

    Term& t = s.term;
    Timeline& tl = s.tl;
    char buf[48];
    snprintf(buf, sizeof(buf), "%s access on node %u.", syscfg::levelName(level), s.id);
    say(t, tl, Color::LightGreen, buf);
    t.nl(tl);
    // Said to staff only, and said plainly. A board that restarted on its
    // own has lost every caller who was on it. The two sentences used to run
    // together on one line, since say() ends none, and nothing tested it
    // because the host build never crashed its way into a boot. A second
    // sysop session, in place on a caller line, is the sysop too, and gets
    // the ring notes. Owed rather than said on the setup path, as above.
    if (setup) noticeOwed_ = s.id;
    else       staffArrival(s);
    say(t, tl, Color::Grey, can(s, PERM_NOLIMITS) ? "No time limits. HELP for commands."
                                               : "HELP for commands.");
    plat::log("bbs: node %u -> %s (%s, %s) perms 0x%03x", s.id, syscfg::levelName(level),
              s.user, s.ip, s.perms);
    if (setup) { beginSetup(s, now); return; }
    staffLanding(s, now, atLogin);
}

// ---------------------------------------------------------------------------
// nodeByArg: a line, by number or by letter. "1".."10" are the callers,
// "0" or "S" the sysop, "11" or "B" the busy line; the numbers are the ids
// Bbs::begin assigns, so they are contiguous and there is no gap to fall
// into. *rest gets the text after the token. nullptr if it is not a line.
//
// (It said "1".."6" until 1.2.2, from when there were six nodes.)
// ---------------------------------------------------------------------------
Session* Bbs::nodeByArg(const char* arg, const char** rest) {
    while (*arg == ' ') ++arg;
    Session* o = nullptr;
    const char* p = arg;
    if (*p == 's' || *p == 'S') {
        o = &sysop_;
        ++p;
    } else if (*p == 'b' || *p == 'B') {
        o = &busy_;
        ++p;
    } else if (isdigit(static_cast<unsigned char>(*p))) {
        char* end = nullptr;
        long n = strtol(p, &end, 10);
        p = end;
        // Every line by the number it carries. Bbs::begin gives the sysop
        // id 0 and the busy line BBS_MAX_NODES + 1, with the callers
        // between, so the numbers that name a line are exactly
        // 0..BBS_MAX_NODES + 1 with no gap, and this accepts all of them.
        // S and B still work and are still what nodeName prints; these are
        // the same two lines reached by the number instead of the letter.
        //
        // Why it matters: DDial numbered its console 0 ("The sysop's handle
        // appears in the /S list as caller #0") and so did GTalk
        // (cport->console = (!port_num)), so a caller who learned on either
        // types a number. Our own rule in bbs_util.h says the number in a
        // list has to be the number you type; this is the other half of it.
        if (n == 0)                            o = &sysop_;
        else if (n == BBS_MAX_NODES + 1)       o = &busy_;
        else if (n >= 1 && n <= BBS_MAX_NODES) o = &nodes_[n - 1];
    }
    if (*p && *p != ' ') o = nullptr;         // "5x", "Steve"
    while (*p == ' ') ++p;
    if (rest) *rest = p;
    return o;
}

// ===========================================================================
// Lists
// ===========================================================================

// ---------------------------------------------------------------------------
// rowNodes: every session, sysop and busy line included, in node order.
//
// Exactly the dashboard's node block (1.1.0): the same builder, the same
// rows, with its own title and the marker key. At 80 columns that is the
// handle, what each line is doing, idle, minutes left, the address and the
// whole terminal name, which the old 9-wide column cut to "PETSCII-4". At 40
// it is the where-from row: handle, address, a five-letter terminal, since
// the address is what this list is for.
//
// Every line always has its row, the free ones as "-", so a refreshing
// NODES n is the same height on every frame without special cases.
// ---------------------------------------------------------------------------
bool Bbs::rowNodes(Session& s) {
    NodePlan plan = rowWidth(s) >= 72 ? NodePlan::Wide : NodePlan::From;
    uint8_t i = s.listIdx++;
    if (i == 0) {
        char count[16];
        snprintf(count, sizeof(count), "%u of %u", activeNodes(), BBS_MAX_NODES);
        rowTitle(s, "Nodes", count);
        return true;
    }
    if (i == 1) {
        rowClose(s, nodeHead(s, plan));
        return true;
    }
    uint8_t k = static_cast<uint8_t>(i - 2);
    if (k < kNodeRows) {
        rowClose(s, nodeCells(s, *nodeAt(k), plan));
        return true;
    }
    if (k == kNodeRows) { rowRule(s); return true; }
    if (k == kNodeRows + 1) {
        rowText(s, Color::DarkGrey, kMarkKey);
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// rowBans: active bans with minutes remaining
// ---------------------------------------------------------------------------
bool Bbs::rowBans(Session& s) {
    Term& t = s.term;
    Timeline& tl = s.tl;
    uint32_t now = plat::millis();
    char buf[48];
    char ip[16];
    BanList::Entry e;

    // rows: 0 title | 1 header | 2.. one per active ban (slot k at k + 2) |
    // BBS_BAN_SLOTS + 2 closing rule
    uint8_t i = s.listIdx++;
    if (i == 0) {
        // The title carries "table full" rather than a row of its own, so no
        // row index moves (1.2.2): with every slot a running ban the next
        // address to earn one does not get it, and a sysop looking at eight
        // bans and wondering why a ninth keeps getting in deserves that on
        // their own screen. 17 columns, inside rowTitle's width.
        // And the spill counter's hold (1.3.0), in the same title: 29
        // columns at the longest.
        const bool held = bans_.staffHeld(now);
        rowTitle(s, bans_.full(now) ? (held ? "Bans - table full, staff held" : "Bans - table full")
                                    : (held ? "Bans - remote staff held" : "Bans"));
        return true;
    }
    if (i == 1) {
        say(t, tl, Color::LightBlue, "Banned IP        Min left");
        t.nl(tl);
        return true;
    }
    if (i == 2) {
        bool any = false;
        for (uint8_t k = 0; k < BBS_BAN_SLOTS && !any; ++k) any = bans_.at(k, now, e);
        if (!any) {
            say(t, tl, Color::Grey, "No active bans.");
            t.nl(tl);
            s.listIdx = static_cast<uint8_t>(BBS_BAN_SLOTS + 2);
            return true;
        }
    }
    if (i >= BBS_BAN_SLOTS + 2) {
        if (i > BBS_BAN_SLOTS + 2) return false;
        rowRule(s);
        return true;
    }
    for (uint8_t k = static_cast<uint8_t>(i - 2); k < BBS_BAN_SLOTS; ++k) {
        if (!bans_.at(k, now, e)) continue;
        s.listIdx = static_cast<uint8_t>(k + 3);
        ipToText(e.ip, ip, sizeof(ip));
        snprintf(buf, sizeof(buf), "%-16s %u", ip, static_cast<unsigned>(BanList::minutesLeft(e, now)));
        say(t, tl, Color::Grey, buf);
        t.nl(tl);
        return true;
    }
    s.listIdx = static_cast<uint8_t>(BBS_BAN_SLOTS + 3);
    rowRule(s);
    return true;
}

// ===========================================================================
// Commands
// ===========================================================================

// ---------------------------------------------------------------------------
// cmdKick: KICK n [message]
// ---------------------------------------------------------------------------
void Bbs::cmdKick(Session& s, const char* arg, uint32_t now) {
    Term& t = s.term;
    Timeline& tl = s.tl;
    const char* msg = nullptr;
    Session* o = nodeByArg(arg, &msg);
    if (!o || o == &s || o->st == SState::Free || o->st == SState::Closing ||
        (!outranks(s, *o) && o->level != Access::None) ||
        (o->role == Role::Sysop && s.level != Access::Sysop)) {
        say(t, tl, Color::LightRed, "No caller on that node.");
        return;
    }
    char text[BBS_LINE_MAX + 32];
    if (msg && *msg) snprintf(text, sizeof(text), "Disconnected by sysop: %s", msg);
    else             snprintf(text, sizeof(text), "Disconnected by sysop.");
    NodeStr c = nodeName(*o);
    // Who did it as well as to whom: a caller cut off with nobody owning up
    // to it could not be explained from the log.
    plat::log("bbs: %s (node %s) kicked node %s (%s, %s)", s.user, nodeName(s).t, c.t, o->user, o->ip);
    hangup(*o, text, now);

    // The handle where it fits: a node number is whoever is on it by now.
    char buf[32 + BBS_USER_MAX];
    int n = snprintf(buf, sizeof(buf), "Node %s disconnected.", c.t);
    if (o->user[0] && n + 3 + strlen(o->user) <= rowWidth(s))
        snprintf(buf + n, sizeof(buf) - static_cast<size_t>(n), " (%s)", o->user);
    say(t, tl, Color::LightGreen, buf);
}

// ---------------------------------------------------------------------------
// cmdBroadcast: BROADCAST message, to every logged-in session
// ---------------------------------------------------------------------------
void Bbs::cmdBroadcast(Session& s, const char* arg) {
    Term& t = s.term;
    Timeline& tl = s.tl;
    if (!*arg) {
        say(t, tl, Color::LightRed, "Usage: BROADCAST message");
        return;
    }
    unsigned sent = 0;
    for (Session* o : all_) {
        if (o == &s || !o->loggedIn || o->role == Role::Busy) continue;
        post(*o, BusKind::Broadcast, &s, arg);
        ++sent;
    }
    char buf[32];
    snprintf(buf, sizeof(buf), "Sent to %u node%s.", sent, sent == 1 ? "" : "s");
    say(t, tl, Color::LightGreen, buf);
}

// ---------------------------------------------------------------------------
// cmdSnoop: SNOOP n. Raw output mirror, so terminal types must match.
// ---------------------------------------------------------------------------
void Bbs::cmdSnoop(Session& s, const char* arg) {
    Term& t = s.term;
    Timeline& tl = s.tl;
    Session* o = nodeByArg(arg, nullptr);
    if (!o || o == &s || o->st == SState::Free || o->st == SState::Closing ||
        (!outranks(s, *o) && o->level != Access::None)) {
        say(t, tl, Color::LightRed, "No caller on that node.");
        prompt(s);
        return;
    }
    if (o->snooper && o->snooper != &s) {
        say(t, tl, Color::LightRed, "That node is already being watched.");
        prompt(s);
        return;
    }
    if (o->term.type() != t.type() || o->term.charset() != t.charset() ||
        o->term.iacEscape() != t.iacEscape()) {
        char buf[64];
        snprintf(buf, sizeof(buf), "Node %s is %s, you are %s.", nodeName(*o).t, o->term.name(), t.name());
        say(t, tl, Color::LightRed, buf);
        prompt(s);
        return;
    }
    o->snooper = &s;
    s.ed = LineEditor();
    s.st = SState::Snoop;

    char buf[40];
    snprintf(buf, sizeof(buf), "Snooping node %s. Q stops.", nodeName(*o).t);
    say(t, tl, Color::Yellow, buf);
    t.reset(tl);
    t.nl(tl);
    plat::log("bbs: sysop snooping node %s", nodeName(*o).t);
}

// ---------------------------------------------------------------------------
// stopSnoop: detach from every target and return to the prompt
// ---------------------------------------------------------------------------
void Bbs::stopSnoop(Session& s, const char* why) {
    for (Session* o : all_) if (o->snooper == &s) o->snooper = nullptr;
    Term& t = s.term;
    t.reset(s.tl);
    t.nl(s.tl);
    if (why) {
        say(t, s.tl, Color::LightRed, why);
        t.nl(s.tl);
    }
    say(t, s.tl, Color::Yellow, "Snoop ended.");
    prompt(s);
}

// ---------------------------------------------------------------------------
// cmdTimeAdjust: TIME n +m / -m / m
// ---------------------------------------------------------------------------
// offClock: the words that mean "stop counting". "-1" is the one Rob asked
// for, and it costs the ability to take a single minute off a caller, which
// nobody has ever wanted to do.
static bool offClock(const char* v) {
    while (*v == ' ') ++v;
    return !strcmp(v, "-1") || ieq(v, "off") || ieq(v, "none") ||
           ieq(v, "unlimited") || ieq(v, "nolimit");
}

void Bbs::cmdTimeAdjust(Session& s, const char* arg) {
    Term& t = s.term;
    Timeline& tl = s.tl;
    char buf2[64];

    // The permission is checked HERE, not only by the caller. The shell's
    // TIME checked PERM_TIME before calling this; the room's /t called it
    // directly, and bbs.h said this function "does its own permission
    // check" when it did not. So from 0.21.4 any caller in the room could
    // type /t -1 and be off the clock, or /t 3 +600 and give a node ten
    // hours. A check that lives with the thing it guards cannot be skipped
    // by the next door somebody adds to it.
    if (!can(s, PERM_TIME)) {
        say(t, tl, Color::LightRed, "Only staff can change a caller's time.");
        return;
    }

    // TIME -1 with no node is about this line, which is how a sysop settling
    // in for a long evening will type it.
    if (offClock(arg)) {
        s.noLimits  = true;
        s.timeWarned = 0;
        snprintf(buf2, sizeof(buf2), "Node %s is off the clock: no limit, no idle hangup.",
                 nodeName(s).t);
        say(t, tl, Color::LightGreen, buf2);
        return;
    }

    const char* rest = nullptr;
    Session* o = nodeByArg(arg, &rest);
    if (!o || !rest || !*rest) {
        say(t, tl, Color::LightRed, "Usage: TIME n +minutes, or TIME n -1 for no limit");
        return;
    }
    if (o->role != Role::Caller || !o->loggedIn) {
        say(t, tl, Color::LightRed, "No logged-in caller on that node.");
        return;
    }
    // TIME n -1: that node stops being on the clock at all, until it hangs
    // up. It is per call on purpose, so nobody is quietly unlimited for ever
    // because of something typed one evening months ago.
    if (offClock(rest)) {
        o->noLimits   = true;
        o->timeWarned = 0;
        snprintf(buf2, sizeof(buf2), "Node %s is off the clock: no limit, no idle hangup.",
                 nodeName(*o).t);
        say(t, tl, Color::LightGreen, buf2);
        return;
    }

    char* end = nullptr;
    long v = strtol(rest, &end, 10);
    if (end == rest) {
        say(t, tl, Color::LightRed, "Usage: TIME n +minutes, or TIME n -1 for no limit");
        return;
    }
    o->noLimits = false;                      // back on the clock if it was off
    long adj = static_cast<long>(o->timeAdjMin) + v;
    if (adj > 1440)  adj = 1440;
    if (adj < -1440) adj = -1440;
    o->timeAdjMin = static_cast<int16_t>(adj);
    o->timeWarned = 0;

    char buf[48];
    int32_t sec = secondsLeft(*o, plat::millis());
    if (sec == INT32_MAX) snprintf(buf, sizeof(buf), "Node %s has no limit.", nodeName(*o).t);
    else                  snprintf(buf, sizeof(buf), "Node %s: %ld min left.", nodeName(*o).t,
                                   static_cast<long>(sec > 0 ? (sec + 59) / 60 : 0));
    say(t, tl, Color::LightGreen, buf);
}

void Bbs::cmdUnban(Session& s, const char* arg) {
    Term& t = s.term;
    Timeline& tl = s.tl;
    uint32_t ip = 0;
    if (!ipFromText(arg, ip)) {
        say(t, tl, Color::LightRed, "Usage: UNBAN a.b.c.d");
        return;
    }
    if (bans_.clear(ip)) plat::log("bbs: sysop unbanned %s", arg);
    say(t, tl, Color::LightGreen, "Ban cleared.");
}

// ---------------------------------------------------------------------------
// cmdDrop: co-sysop gives up staff access in place; the sysop leaves the
// sysop node for a free caller node. Time limits apply again from now.
// ---------------------------------------------------------------------------
void Bbs::cmdDrop(Session& s, uint32_t now) {
    for (Session* o : all_) if (o->snooper == &s) o->snooper = nullptr;

    if (s.role != Role::Sysop) {
        plat::log("bbs: node %u drops %s (%s)", s.id, syscfg::levelName(s.level), s.user);
        const bool was = s.visible && !s.lurk;
        s.visible    = true;
        s.lurk       = false;
        // Hidden, and so "left": back now. Before anything is reset: it logs
        // the hidden part and banks its minutes, under the level they were
        // spent at and from the clock they were spent on.
        seenChanged(s, was);
        // In sight all along: the clock starts again below, so what it says
        // now is banked first, or DROP was a way past the daily limit.
        if (was) saveCallStats(s, now, false);
        s.level      = Access::None;
        s.perms      = 0;
        s.dnd        = false;
        s.loginAt    = now;
        s.partAt     = now;
        s.loginEpoch = clk::epoch();
        s.dayUsedMin = dayMinutesUsed(s.user, now);
        s.timeAdjMin = 0;
        s.timeWarned = 0;
        s.lastInput  = now;
        say(s.term, s.tl, Color::LightGreen, "Staff access dropped.");
        prompt(s);
        return;
    }

    // A sysop on a stream line may go back to any free node, the line's own
    // among them; one on a socket only to a node no stream line keeps.
    Session* free = freeNode(s.line);
    if (!free) {
        say(s.term, s.tl, Color::LightRed, "No free caller node.");
        prompt(s);
        return;
    }
    uint8_t id = free->id;
    const bool was = s.visible && !s.lurk;
    if (!was) showPart(s, now);                  // it was spent on the sysop node: log it from there
    moveSession(s, *free, id, Role::Caller);

    Session& d = *free;
    d.level      = Access::None;
    d.perms      = 0;
    d.visible    = true;
    d.lurk       = false;
    d.dnd        = false;
    d.loginAt    = now;
    d.partAt     = now;
    d.loginEpoch = clk::epoch();
    d.dayUsedMin = dayMinutesUsed(d.user, now);
    d.timeAdjMin = 0;
    d.timeWarned = 0;
    d.lastInput  = now;

    char buf[32];
    snprintf(buf, sizeof(buf), "Back on node %u.", id);
    say(d.term, d.tl, Color::LightGreen, buf);
    plat::log("bbs: sysop node -> node %u (%s)", id, d.user);
    seenChanged(d, was);
    prompt(d);
}

// ===========================================================================
// CONFIG: the settings, in the same forms the user manager uses
// ===========================================================================

namespace {

// Field kinds. The form widget only knows about text, masks and cycles;
// the kind is what CONFIG checks before anything reaches the file.
// CK_SUB is the odd one: not a value at all, a button that opens a page.
// CK_PIN is a GPIO. On a plugin page it is a PS_PIN, a CK_NUM that also
// meets syscfg::pinProblem; on a core page (the LED, the backup button) the
// parser checks the number and the rule. Either way CONFIG refuses a pin
// something else on the board already holds (pinTaken, 1.1.0).
// CK_OPTNUM is a plugin's PS_OPTNUM: a CK_NUM that may be saved empty.
// CK_CYCLE is a plugin's PS_CYCLE, its choices looked up from the plugin's
// table when the page is drawn (cfgChoices). CK_PAGE is a plugin's PS_PAGE:
// a button like CK_SUB, to a page of rows rather than a page of parts.
// CK_ZONE is the board page's Timezone (1.1.0): a cycle over tzones.h's
// names that is never written itself. It writes the TZ string row under it,
// which is what goes in the file (cfgChanged).
enum : uint8_t { CK_TEXT, CK_NUM, CK_YESNO, CK_LEVEL, CK_PASS, CK_SUB, CK_INFO, CK_PIN,
                 CK_OPTNUM, CK_CYCLE, CK_PAGE, CK_ZONE,
                 // CONFIG sats (1.2.0): a satellite's button, and a button
                 // that goes somewhere (another page, a LINK command).
                 CK_SAT, CK_ACT,
                 // CONFIG theme (1.3.0): the theme's cycle, by the names a
                 // person reads, written as the file's word; a role's
                 // colour, one of the sixteen names; and CONFIG colours'
                 // Start, a cycle that refills the roles and is never
                 // written itself.
                 CK_THEME, CK_COLOUR, CK_START };

struct CfgField {
    const char* key;      // key in system.cfg
    const char* label;    // 9 characters, the form column at 40
    uint8_t     kind;
    // CK_NUM on a plugin page: the range the plugin declared. A core page
    // leaves these 0 and asks the parser (syscfg::trial), because a second
    // copy of its ranges here is exactly what drifted: backup_window_minutes
    // and who_refresh_max offered twice what the parser took, and the idle,
    // call and GPIO fields refused the 0 and -1 the parser documents.
    // Signed since 1.1.0: a plugin pin whose range starts at -1 takes -1.
    int16_t     lo;
    uint16_t    hi;
    uint8_t     cap;      // characters, excluding the terminator
    // The status line while this row has the focus (Form::statusForFocus),
    // 38 characters at most. Defaulted so the tables that have none say
    // nothing about it.
    const char* note = nullptr;
    // At 80 columns (1.1.0): the label, 20 characters, and the note, 78.
    // Null means the short one reads fine there, padded. Appended, and C++17
    // has no designated initialisers, so a row that sets one spells the
    // members before it. Copied into g_cfgPlugin for plugin pages, which is
    // the whole static RAM cost: 8 bytes a row, 128 in all.
    const char* wide     = nullptr;
    const char* wideNote = nullptr;
};

constexpr const char kYesNo[]  = "yes|no";
constexpr const char kLevels[] = "all|users|staff|co2|co1|sysop";
constexpr const char kMasked[] = "********";       // shown for a password already set

// The number fields' ranges are the parser's (see CfgField). The caps are
// only how many characters the box takes, and leave room for a "-1".
//
// Each row carries its 40 column label and, where 20 columns say more, its
// 80 column one (internal/tty-ux-forms-80-2026-09-24.md, section 3). The
// notes are the same at both widths unless the spec gave a longer one.
constexpr CfgField kBoard[] = {
    { "board_name",        "Board",    CK_TEXT, 0, 0, 40, nullptr, "Board name" },
    // A typed "name.local" is normalised before the parser's check, since
    // that is the name a sysop sees their board by and so what they type.
    { "hostname",          "Hostname", CK_TEXT, 0, 0, 31, nullptr, nullptr,
      "Callers on your network reach <hostname>.local. Used from the next restart." },
    // The zone by name, and the POSIX string behind it, which is what the
    // board keeps (1.1.0). Picking a zone writes the string; typing a string
    // makes the zone Custom. A string in the file that is one of the table's
    // opens as that zone's name, anything else as Custom. The key is never
    // written: CK_ZONE is skipped on save, and only tz reaches the file.
    { "tz_zone",           "Timezone",  CK_ZONE, 0, 0, tzones::kNameMax,
      "Pick a zone, or Custom and type below." },                          // TZ-note-zone
    { "tz",                "TZ string", CK_TEXT, 0, 0, tzones::kPosixMax,
      "Find yours: unleashedbbs.com/setup",                                // TZ-note-string
      "POSIX TZ string",
      "Find yours: unleashedbbs.com/setup. Hours WEST of UTC: US zones are positive." },
    { "ntp_server",        "NTP",      CK_TEXT, 0, 0, 40, nullptr, "NTP server" },
    { "idle_minutes",      "Idle min", CK_NUM,  0, 0, 4,  nullptr, "Idle minutes" },
    // The board's own LED, which blinks with network traffic (Rob: "The LED
    // gpio there should be the ONBOARD Led GPIO"). It was "LED gpio", which
    // read as any LED at all, and the lights' pixels are rows of their own.
    { "activity_led_gpio", "Board LED", CK_PIN, 0, 0, 2,
      "Board's own LED: 2 on most dev boards",
      "Onboard LED GPIO",
      "The board's own LED, not a pixel: GPIO 2 on most dev boards, -1 for none." },
    // Where a caller goes when their own account has not said. An account
    // set to anything other than Default overrides this, so changing it
    // moves exactly the people who never expressed a preference.
    { "landing",           "Land on",  CK_TEXT, 0, 0, 8,  nullptr, "Land on after login" },
    // The sysop's own account (1.1.0, Rob): missed rings are mailed to it,
    // and it is asked for the sysop password when it logs in. An account
    // that exists, checked on save, and written with its id (sysop_id)
    // beside it, so a rename or a new account taking the name cannot catch
    // the mail. Empty: the last account to elevate to sysop.
    { "sysop_handle",      "Sysop",    CK_TEXT, 0, 0, BBS_USER_MAX,
      "Missed pages are mailed to this one.",
      "Sysop's account",
      "Missed pages are mailed here; it is asked for the sysop password at login." },
    // Silent mode (1.1.0, Rob: "Silent as in no lights anywhere"): every
    // light the firmware drives, off, overriding their own settings without
    // touching them. The power LED is on 3V3 on every board this knows, so
    // the note says what firmware cannot do. The hours are a time of day or
    // blank, both or neither, by the Timezone above; the parser checks them
    // (syscfg::trial), and they wait for the clock.
    { "silent",            "Silent",    CK_YESNO, 0, 0, 4,
      "Every light off. Not the power LED.",
      "Silent: lights off",
      "Every LED and pixel dark, the panel too. The power LED is on 3V3: tape it." },
    { "silent_from",       "Silent at", CK_TEXT,  0, 0, 5,
      "HH:MM, local. Blank: no silent hours.",
      "Silent hours from",
      "Silent every day from this time, HH:MM local. Blank for none. Needs the clock." },
    { "silent_until",      "Silent to", CK_TEXT,  0, 0, 5,
      "HH:MM local. Lights back at this time.",
      "Silent hours until",
      "Lights back at this time, HH:MM local. After midnight is fine: 22:00 to 07:00." },
    // Closed to callers (1.1.0, Rob): "Temporarily stop taking calls". A
    // fresh board starts closed and its sysop opens it here once the
    // passwords and settings are done. Last on the page, so no row a guide
    // or a test counts down to moves. The 80 column label is the whole
    // question; the note says who still gets in.
    { "closed",            "Closed",    CK_YESNO, 0, 0, 4,
      "Yes: only your own account gets in.",
      "Stop taking calls",
      "Temporarily stop taking calls: callers get a closed sign, you still get in." },
};

// kClosedRow: where that row is, for an elevation that lands on it.
constexpr uint8_t kClosedRow = static_cast<uint8_t>(sizeof(kBoard) / sizeof(kBoard[0]) - 1);

constexpr CfgField kLimits[] = {
    { "call_minutes",    "Per call", CK_NUM, 0, 0, 4, nullptr, "Minutes per call" },
    { "day_minutes",     "Per day",  CK_NUM, 0, 0, 4, nullptr, "Minutes per day" },
    { "who_refresh_min", "WHO min",  CK_NUM, 0, 0, 3, nullptr, "WHO refresh, min s" },
    { "who_refresh_max", "WHO max",  CK_NUM, 0, 0, 3, nullptr, "WHO refresh, max s" },
    { "max_users",       "Accounts", CK_NUM, 0, 0, 3, nullptr, "Account limit" },
};

constexpr CfgField kAccounts[] = {
    { "self_register", "Sign-ups",  CK_YESNO, 0, 0, 4, nullptr, "Callers may sign up" },
    { "guest",         "Guests",    CK_YESNO, 0, 0, 4, nullptr, "Guest calls" },
    { "guest_minutes", "Guest min", CK_NUM,   0, 0, 4, nullptr, "Guest call minutes" },
};

constexpr CfgField kBackup[] = {
    { "backup_port",           "Port",     CK_NUM, 0, 0, 5, nullptr, "Backup web port" },
    { "backup_window_minutes", "Open for", CK_NUM, 0, 0, 4, nullptr, "Window open, minutes" },
#if BBS_BOOT_GPIO < 0
    // GPIO 0 is not a button on this board (board.h): said while the row
    // has the focus, since it is the one place a sysop looks for it.
    { "backup_button_gpio",    "Button",   CK_PIN, 0, 0, 2, "No BOOT button: -1 or a free pin.",
      "Button GPIO", "GPIO 0 is this board's camera clock: no BOOT button and no BOOT-hold reset." },
#else
    { "backup_button_gpio",    "Button",   CK_PIN, 0, 0, 2, nullptr, "Button GPIO (BOOT)" },
#endif
};

// The label column is nine characters at 40 (Form::drawField), and
// "Co-sysop 1" is ten: both rows used to read "Co-sysop " and nobody could
// tell which password they were changing. "Co-sysop1" is nine and keeps the
// digit; at 80 there is room for the space.
constexpr CfgField kStaff[] = {
    { "sysop_password",    "Sysop",     CK_PASS, 0, 0, 32, nullptr, "Sysop password" },
    { "cosysop1_password", "Co-sysop1", CK_PASS, 0, 0, 32, nullptr, "Co-sysop 1 password" },
    { "cosysop2_password", "Co-sysop2", CK_PASS, 0, 0, 32, nullptr, "Co-sysop 2 password" },
};

// The network. Used from the next restart, never live: changing it under a
// telnet session drops the sysop who changed it, and a typo would take the
// board off the network with nobody left on it to put it back. The cable
// and Improv are the way to fix a board that cannot reach its network.
//
// The port (1.1.0) lives here for the same reason: it is where callers find
// the board, and changing it under them would cut every line at once. Its
// range and the clash with the backup port are the parser's (crossCheck).
constexpr CfgField kNetwork[] = {
    { "wifi_ssid",     "Network",  CK_TEXT, 0, 0, 32, nullptr, "Wi-Fi network" },
    { "wifi_password", "Password", CK_PASS, 0, 0, 64, nullptr, "Wi-Fi password" },
    { "port",          "Port",     CK_NUM,  0, 0, 5, "Callers use it from the next restart.",
      "Telnet port",
      "What callers dial. Changing it takes effect at the next restart, never live." },
    // 100.64.0.0/10 as the board's own network (1.1.1, Rob): off as shipped.
    // Last, so no row a test or guide counts down to moves. Live, unlike the
    // rest of the page (configSave's verdict says so). The note is the
    // warning: the range is the carrier's too.
    { "cgnat_local",   "CGNAT",    CK_YESNO, 0, 0, 4,
      "Yes trusts all behind your carrier NAT",
      "CGNAT/Tailscale LAN",
      "Yes: 100.64/10 is local. Trusts everyone behind the same carrier NAT too." },
#if BBS_HAS_SSH
    // SSH's own port (1.1.2, the S3), after CGNAT so no row before it moves.
    // Next restart, like port; 0 is off. SSH still works on the telnet port
    // for clients that speak first; this one is for clients that wait to hear
    // the board. It does not help SyncTERM 1.9 and older: no common cipher.
    { "ssh_port",      "SSH port", CK_NUM,  0, 0, 5, "0 is off. Used from the next restart.",
      "SSH's own port",
      "SSH that speaks first, for clients that wait to hear it. 0 off. Next restart." },
    // How many SSH callers at once (1.2.2, Rob: ten lines, "or make it
    // configurable for memory purposes"). After ssh_port, so the two SSH
    // rows read together and no row before them moves: cgnat_local is still
    // the fourth row, which test_cgnat_local walks down to, and the Ethernet
    // rows below are reached by what they say, not by counting.
    //
    // Live, unlike the ports above it: sshd::boardCap() reads it on the loop
    // at each connection, so lowering it stops the next SSH caller and
    // leaves the ones already on. There is nothing honest to do with a
    // session above the new number: cutting a caller off to make a figure
    // true would be a worse answer than letting it come true as they leave.
    // configSave's verdict says "Saved and live" for this row (see the
    // exception list there, beside cgnat_local).
    //
    // 0 is this board's own BBS_SSH_MAX, never "off": ssh_port above already
    // uses 0 for off, and one page cannot have two meanings for it. The
    // range's top is BBS_SSH_MAX too (sysconfig.cpp kNumKeys), so the form
    // cannot be used to ask for more than the board was built to hold.
    { "ssh_lines",     "SSH lines", CK_NUM, 0, 0, BBS_SSH_MAX > 99 ? 3 : 2,
      "Most SSH at once. 0 is this board's.",
      "SSH lines at once",
      "The most SSH callers at once, up to this board's own figure. 0: that. Live." },
#endif
#ifdef BBS_HAS_ETH
    // The wired port (1.1.2, a board with Ethernet), last so no row moves.
    // Yes: Ethernet first, Wi-Fi only while it has no link or address. No:
    // Wi-Fi alone. Next restart, like the rest of the page.
    { "ethernet",      "Ethernet", CK_YESNO, 0, 0, 4, "No uses Wi-Fi alone. Next restart.",
      "Ethernet first",
      "Yes: wired, with Wi-Fi when it has no link. No: Wi-Fi only. Next restart." },
    // Wi-Fi beside the wire (1.2.1), after Ethernet so no row moves. Yes:
    // the station joins too, for the link's sats; callers stay on the wire.
    // No: Wi-Fi stands by until the wire has no address, as in 1.1.2.
    { "wifi_with_ethernet", "Wi-Fi too", CK_YESNO, 0, 0, 4, "Yes joins Wi-Fi too, for sats.",
      "Wi-Fi beside wire",
      "Yes: Wi-Fi joins too, so sats pair; callers stay on the wire. Next restart." },
#endif
    // The board asks the router to forward its ports (1.2.2, portmap.*).
    // Every board: this is the one reachability rung that has nothing to do
    // with SSH, so a base ESP32 gets it too. Last, after the board-only rows
    // above, so no row a test or a guide counts down to moves on any
    // profile. Live, like the CGNAT row, because nothing in it touches the
    // radio or the listener (configSave's verdict says so).
    //
    // Off as shipped, and the note says what yes does rather than naming
    // the protocols: a sysop looking for the matching router setting finds
    // it under "UPnP" far more often than under NAT-PMP, which is what the
    // failure line says when a router refuses.
    // "Have router forward" is 19 characters, because Form::labelWidth is
    // 20 at 80 columns and drawField pads AND CUTS to it. "Ask router to
    // forward" was 21 and came out as "Ask router to forwar", which the
    // host test found and three code-review passes did not. Same shape as
    // the co-sysop rows losing their digit to the 9-character column.
    { "port_map",       "Port map", CK_YESNO, 0, 0, 4, "Yes: ask your router to forward them.",
      "Have router forward",
      "Yes: the board asks your router to forward its ports; you open no menu." },
    // What came of it, read only, with an "as of". Not "reachable": the
    // router granting a mapping proves it did as it was asked, not that a
    // packet from outside arrives, and nothing on the board can test that.
    // Every string on these two rows is measured against the column that
    // draws it, because NOTHING in the build is: Form::labelWidth is 20 at
    // 80 columns and 9 at 40 and drawField CUTS to it, and Form::statusW is
    // 78 and 38 and the status line cuts too. Four of the six strings here
    // were over when first written and only one of them had a test, which
    // is how "Ask router to forward" shipped as "Ask router to forwar".
    //
    // 55 is the form's box at 80 columns (Form::boxW), and a longer value
    // scrolls to its TAIL, which on a row nothing can focus would show the
    // end of a sentence and not the start. portmap::line is built to fit.
    { "port_map_state", "Mapped",   CK_INFO,  0, 0, 55, "PORTMAP says more; NOW asks again.",
      "What the router did",
      "What the router granted, and when it answered. PORTMAP says more." },
};

// CONFIG photos (1.2.0; CONFIG cameras until Rob's naming of 2026-09-28,
// "one word per thing": the camera is the hardware, photos are the system,
// a sat is a device). Which camera a bare SNAPSHOT takes: a name CAMERA
// shows; blank, or a name that is not on the air, is the built-in camera,
// else the first that is up. The new-photo show's rows (1.2.1) joined it,
// on a board with a display.
// The limits and the retention joined it (1.2.0): they were constants and
// the built-in camera's own settings, and a camera sat's photos are the
// same system's. Labels 9 at 40 and 20 at 80, notes 38 and 78.
constexpr CfgField kPhotos[] = {
    { "camera", "Default", CK_TEXT, 0, 0, 16, "A name from CAMERA. Blank: built-in.",
      "Default camera",
      // 73 columns: the status line holds 78 (tty-ux-sats; it was 90).
      "The camera SNAPSHOT uses, by a name CAMERA lists. Blank: the built-in one." },
    { "photos_per_hour", "Per hour", CK_NUM, 0, 0, 2, "Each caller's snaps an hour. 1 to 20.",
      "Snaps an hour",
      "Each caller's snaps an hour, every camera together. 1 to 20. Sysop: no limit." },
    { "photos_per_day", "Per day", CK_NUM, 0, 0, 2, "Each caller's snaps a day. 1 to 20.",
      "Snaps a day",
      "Each caller's snaps a day, all cameras together. 1 to 20. The sysop: no limit." },
    { "photos_keep", "Keep days", CK_NUM, 0, 0, 4, "Days a caller's photo is kept. 0: all.",
      "Keep photos, days",
      "Days a caller's photo is kept before it goes. 0 keeps them all." },
    { "photos_max", "Keep most", CK_NUM, 0, 0, 5, "The most callers' photos kept. 0: all.",
      "Keep at most",
      "The most callers' photos kept, oldest out first. 0 keeps them all." },
    { "photos_floor", "Floor MB", CK_NUM, 0, 0, 5, "MB kept free. Blank: a tenth, to 512.",
      "Card kept free, MB",
      "MB the card keeps free: the oldest photos go first. Blank: a tenth, up to 512." },
    { "photos_tl_keep", "TL days", CK_NUM, 0, 0, 4, "Timelapse photos: days kept. 0: all.",
      "Keep timelapse, days",
      "Days a timelapse photo is kept before it goes. 0 keeps them all." },
    { "photos_tl_max", "TL most", CK_NUM, 0, 0, 5, "Most timelapse photos kept. 0: all.",
      "Timelapse at most",
      "The most timelapse photos kept, oldest out first. 0 keeps them all." },
#ifdef BBS_HAS_LCD
    // A new photo on the panel (1.2.1, Rob: "Snap happens, show pic on
    // screen for 1 minute"; plugins/panel_photo.h), display boards only, so
    // a WROOM's page is as it was. Last, so no row above moves. Read at each
    // new photo, so a save is live with no restart. Three yes/no rows rather
    // than one choice: CONFIG has no multi-choice kind, and a cycle through
    // seven combinations is seven presses to "motion only" (the gallery spec).
    { "photos_show", "On panel", CK_YESNO, 0, 0, 4, "Yes: a new photo shows for a minute.",
      "New photos on panel",
      "A new photo shows on the display for a minute; a newer one replaces it." },
    { "photos_show_snaps", "Snaps", CK_YESNO, 0, 0, 4, "A SNAPSHOT: any camera, any caller.",
      "Show new snaps",
      "A SNAPSHOT from any camera, built in or a sat, a caller's or your own." },
    { "photos_show_motion", "Motion", CK_YESNO, 0, 0, 4, "A shot a motion sensor set off.",
      "Show motion shots",
      "A picture a motion sensor set off, on any camera or sat." },
    { "photos_show_tl", "Timelapse", CK_YESNO, 0, 0, 4, "Each frame as it comes: often.",
      "Show timelapse",
      "Every timelapse frame as it arrives: often, so no as shipped." },
#endif
};

// CONFIG theme (1.3.0, internal/tty-ux-themes-2026-10-01.md section 4):
// the board's theme, a button to Custom's colours, a preview, and on a base
// board the display's row, shown greyed (section 9): "(ESP32-S3 with a
// screen)", in parentheses because colour alone cannot say "not here" on a
// C64's blue screen or on plain ASCII. Sysop screens only, and never a
// pitch: it names the part. Live at once on Save, like every theme change.
constexpr CfgField kTheme[] = {
    { "theme",          "Theme",    CK_THEME, 0, 0, 16,
      "Space picks a theme. F1 saves.",
      "Theme",
      "Space steps through the themes. F1 saves, and every caller has it at once." },
    { "theme_colours",  "Colours",  CK_ACT,   0, 0, 0,
      "Custom's own 14 colours, a page.",
      "Custom colours",
      "Custom's fourteen colours, on a page of their own. Save this one first." },
    { "theme_preview",  "Preview",  CK_ACT,   0, 0, 0,
      "See it on your screen, unsaved.",
      "Preview",
      "Every colour on one screen, the theme picked above, before you save." },
#ifdef BBS_HAS_LCD
    { "theme_display",  "Display",  CK_INFO,  0, 0, 27,
      "The panel takes the theme too.",
      "Display colours",
      "The panel on this board takes the same theme, redrawn when it changes." },
#else
    { "theme_display",  "Display",  CK_INFO,  0, 0, 27,
      "Needs an ESP32-S3 with a screen.",
      "Display colours",
      "Display colours need an ESP32-S3 board with a screen." },
#endif
};

// CONFIG colours (1.3.0): Custom's fourteen picks, one of the sixteen C64
// names each, and Start, which fills them from a prebuilt theme. Saving it
// makes the board Custom. Not in the page list: reached from CONFIG
// theme's Colours button, or typed. The role order is theme.h's, and the
// keys are theme_<role>, theme::roleKey's words.
constexpr CfgField kColours[] = {
    { "theme_start",  "Start",    CK_START,  0, 0, 16,
      "Fills the colours from a theme.",
      "Start from theme",
      "Fills the fourteen colours below from a theme. Nothing is kept until F1." },
    { "theme_title",  "Title",    CK_COLOUR, 0, 0, 8, "Bars over lists, forms and screens.",
      "Title bars", "The bar over every list, form and screen, and the panel's header." },
    { "theme_head",   "Heading",  CK_COLOUR, 0, 0, 8, "Headings and column names.",
      "Headings, columns", "Headings, column names, the room banner and the board's --> marker." },
    { "theme_rule",   "Rule",     CK_COLOUR, 0, 0, 8, "Rules and frames, under headings.",
      "Rules and frames", "Rules and frames: quieter than the headings they sit under." },
    { "theme_body",   "Body",     CK_COLOUR, 0, 0, 8, "Most of the text on every screen.",
      "Body text", "Most of the text on every screen: descriptions, help, the room's words." },
    { "theme_dim",    "Dim",      CK_COLOUR, 0, 0, 8, "Notes, dates, footers: quieter.",
      "Notes and dates", "Notes, dates, the help footer, guests: quieter than body text." },
    { "theme_value",  "Value",    CK_COLOUR, 0, 0, 8, "Figures, and what a caller types.",
      "Figures, typing", "The figure being read (SYS, MEM), what a caller types, said text." },
    { "theme_key",    "Key",      CK_COLOUR, 0, 0, 8, "A key to press: [W], [Q], Main.",
      "Keys to press", "A key to press: the [W] in HELP, [Q] on a screen, Main in the prompt." },
    { "theme_action", "Action",   CK_COLOUR, 0, 0, 8, "Commands, node numbers, free lines.",
      "Commands, nodes", "Command words, node numbers, things to type, free lines on the strip." },
    { "theme_handle", "Handle",   CK_COLOUR, 0, 0, 8, "A caller's handle, everywhere.",
      "Handles", "A caller's handle, in every list, in chat and on the screens." },
    { "theme_ident",  "Name",     CK_COLOUR, 0, 0, 8, "The wordmark and the board's name.",
      "Board name", "The wordmark, the board's own name, and the name on the big glass." },
    { "theme_up",     "Up",       CK_COLOUR, 0, 0, 8, "Up, free, done, saved, OK.",
      "Up, saved, done", "Up, free, done, saved, OK: and nothing else." },
    { "theme_warn",   "Warn",     CK_COLOUR, 0, 0, 8, "Waiting, held, closed, slow.",
      "Waiting, closed", "Waiting, held, closed, slow, low heap: caution that is not a failure." },
    { "theme_risk",   "Risk",     CK_COLOUR, 0, 0, 8, "Errors, refusals, shutting down.",
      "Errors, refusals", "Errors, refusals, wrong passwords, a board shutting down." },
    { "theme_busy",   "Busy",     CK_COLOUR, 0, 0, 8, "Pages, rings, joins and leaves.",
      "Pages, joins, rings", "Somebody wanting you: pages, rings, joins and leaves in the room." },
    { "theme_show",   "Preview",  CK_ACT,    0, 0, 0,
      "See these colours, unsaved.",
      "Preview",
      "These fourteen colours on one screen, before you save them." },
};
static_assert(sizeof(kColours) / sizeof(kColours[0]) == theme::kRoles + 2,
              "CONFIG colours is Start, a row for every role, and Preview");

// The names the Theme cycle shows, in theme.h's order, and the sixteen
// colours a role takes (colorByName's words). kStartNames is the five
// prebuilt themes alone: Custom cannot start from itself.
constexpr char kThemeNames[] = "\xC2\xB5nleashed|Amber terminal|Green phosphor|C64 blue|Hot Dog Stand|Custom";
constexpr char kStartNames[] = "\xC2\xB5nleashed|Amber terminal|Green phosphor|C64 blue|Hot Dog Stand";
constexpr char kColourNames[] =
    "black|white|red|cyan|purple|green|blue|yellow|orange|brown|ltred|darkgrey|grey|ltgreen|ltblue|ltgrey";

// themeIndex: a theme by the name the cycle shows or the file's word, or
// theme::kThemes for neither. Plain ASCII types into the cycle's buffer, so
// both are taken, in any case.
uint8_t themeIndex(const char* v) {
    for (uint8_t i = 0; i < theme::kThemes; ++i)
        if (!strcasecmp(v, theme::name(i)) || !strcasecmp(v, theme::key(i))) return i;
    if (!strcasecmp(v, "unleashed") || !strcasecmp(v, "\xC2\xB5nleashed")) return 0;
    return theme::kThemes;
}

// Every label and note on the core pages against its column, at build time
// (core/cfgwidth.h). A too-wide one does not compile: the build that would
// have shipped "Ask router to forwar" stops here instead.
static_assert(cfgw::fields(kBoard),    "CONFIG board: a label or note wider than its column");
static_assert(cfgw::fields(kLimits),   "CONFIG limits: a label or note wider than its column");
static_assert(cfgw::fields(kAccounts), "CONFIG accounts: a label or note wider than its column");
static_assert(cfgw::fields(kBackup),   "CONFIG backup: a label or note wider than its column");
static_assert(cfgw::fields(kStaff),    "CONFIG staff: a label or note wider than its column");
static_assert(cfgw::fields(kNetwork),  "CONFIG network: a label or note wider than its column");
static_assert(cfgw::fields(kPhotos),   "CONFIG photos: a label or note wider than its column");
static_assert(cfgw::fields(kTheme),    "CONFIG theme: a label or note wider than its column");
static_assert(cfgw::fields(kColours),  "CONFIG colours: a label or note wider than its column");

// isWifiKey: one of the two keys that are one setting (see configSave)
bool isWifiKey(const char* key) {
    return !strcmp(key, "wifi_ssid") || !strcmp(key, "wifi_password");
}

struct CfgPage {
    const char*     name;      // what a caller types after CONFIG
    const char*     title;     // the form's title bar
    const char*     what;      // one line in the page list
    const CfgField* fields;
    uint8_t         count;
};

// CFG_PAGE: the field count comes from the array, never from a number
// typed next to it.
//
// This was five hand-written counts, and kBoard's said 5 while the table
// held 7. The last two rows simply did not exist as far as CONFIG was
// concerned: activity_led_gpio had been unreachable from the board since
// the day it was added, and the only symptom was a field nobody could
// find. Nothing warns, because a short count is a perfectly valid way to
// describe a shorter page.
#define CFG_PAGE(name, title, what, arr) \
    { name, title, what, arr, static_cast<uint8_t>(sizeof(arr) / sizeof((arr)[0])) }

const CfgPage kPages[] = {
    CFG_PAGE("board",    "BOARD",           "name, clock, LED, landing, silent", kBoard),
    // 1.3.0, second as the spec has it: the board's look, terminal and glass.
    CFG_PAGE("theme",    "THEME",           "colours, screens and display",    kTheme),
    CFG_PAGE("limits",   "TIME LIMITS",     "minutes per call and per day",    kLimits),
    CFG_PAGE("accounts", "ACCOUNTS",        "sign-ups and guest calls",        kAccounts),
    CFG_PAGE("backup",   "BACKUP WINDOW",   "port, how long it stays open",    kBackup),
    CFG_PAGE("staff",    "STAFF PASSWORDS", "sysop and co-sysop passwords",    kStaff),
    // "network" since 1.1.0, when the port joined Wi-Fi here; "wifi" is
    // still taken (see pageByName), because it is in every guide written
    // before that and in a sysop's fingers.
    CFG_PAGE("network",  "NETWORK",         "Wi-Fi and port, next restart",    kNetwork),
    // 1.2.0: one SNAPSHOT for every camera the board has (photos.h). Its
    // own page, last, so no row on the pages above moves. "cameras" still
    // opens it (pageByName), unlisted.
    CFG_PAGE("photos",   "PHOTOS",          "SNAPSHOT's default camera",       kPhotos),
};
constexpr uint8_t kPageCount = sizeof(kPages) / sizeof(kPages[0]);
// CONFIG colours: a core page, unlisted, reached from CONFIG theme.
const CfgPage kColoursPage = CFG_PAGE("colours", "CUSTOM COLOURS", "Custom's colours", kColours);

// ---------------------------------------------------------------------------
// Composite settings: one key whose value is several values packed with
// bars, the way a file area is "path | name | read | write".
//
// The packed form stays in the file on purpose: it is what a sysop editing
// system.cfg on a laptop reads and what the plugin's own parser expects. It
// is a terrible thing to put in a text box, though, because the format is
// invisible unless you already know it, and there is no way to set one part
// without retyping the rest. So CONFIG draws the row as a button showing a
// summary and opens the parts as a page of their own.
//
// Two conventions a composite follows, both worth stating because they are
// what keeps this table one line per plugin rather than a special case:
//   - part 0 is what the record points at and part 1 is its human name, so
//     the button's summary is the name, or the path when it has none.
//   - each CK_LEVEL part names what it falls back to when the record does
//     not set it, so a part the file does not carry shows the level the
//     record is actually running under rather than a blank or a guess.
//
// That second one used to be "the level parts, in order, are read, write
// and admin", which held for two parts and not for four. A forum's third
// level part is Reply, which was seeded with the plugin's ADMIN level, and
// its fourth got "nobody"; Save pinned both. Rob, after saving a forum:
// "oddly it says I cant post in there but I can post I just cant reply".
// Each plugin decides its own fallbacks, so the table has to say them.
// ---------------------------------------------------------------------------
enum : uint8_t {
    IN_READ  = 0,         // the plugin's read level
    IN_WRITE = 1,         // the plugin's write level
    IN_ADMIN = 2,         // the plugin's admin level
    IN_PART  = 0x10,      // IN_PART | k: whatever part k ends up as
};

struct CfgPart {
    const char* label;    // 9 characters, the form column at 40
    uint8_t     kind;     // CK_TEXT, CK_LEVEL or CK_CYCLE
    uint8_t     cap;
    uint8_t     inherit;  // CK_LEVEL: what an unset part runs under
    // CK_CYCLE: what it steps through. Appended and defaulted (1.1.0), so the
    // tables before it read nullptr here. An unset cycle part opens on
    // whatever the plugin's setting() said the record is running with.
    const char* choices = nullptr;
    // The label at 80 columns, 20 characters, or null for the short one
    // padded (1.1.0). Appended after choices, so a row that sets it spells
    // choices first.
    const char* wide    = nullptr;
};

// The order here is the order on the wire, and Upload sits above Download
// because it is where the old single "Write" level lived. Reordering them
// to read nicely would silently reinterpret every area already configured,
// turning its upload level into its download level.
constexpr CfgPart kAreaParts[] = {
    { "Path",     CK_TEXT,  48, 0, nullptr, "Folder on the card" },   // files.cpp kPathMax
    { "Name",     CK_TEXT,  24, 0, nullptr, "Area name" },            // files.cpp kNameMax
    // The fallbacks are files.cpp's mayRead, mayUp, mayDown and mayDel.
    { "Read",     CK_LEVEL,  6, IN_READ,     nullptr, "Read: see and list" },  // see the area and list it
    { "Upload",   CK_LEVEL,  6, IN_WRITE,    nullptr, "Upload files" },  // put files in, and describe them
    { "Download", CK_LEVEL,  6, IN_PART | 2, nullptr, "Download files" },  // take files out; the area's Read
    { "Delete",   CK_LEVEL,  6, IN_ADMIN,    nullptr, "Delete and approve" },  // remove files, approve or reject
};

struct CfgComposite {
    const char*    section;   // the config section these keys live in
    const char*    prefix;    // keys starting with this are records
    const char*    title;     // the sub-page's title bar
    const char*    what;      // one word for the status line
    const CfgPart* parts;
    uint8_t        count;
    // Which part the button shows. A file area and a forum put their name
    // second, after the path or key; an information page has no key and
    // its title comes first, so a fixed "part 1" would have labelled every
    // page's button with its read level.
    uint8_t        namePart;
};

// The count MUST come from the table, not be written out again beside it.
// It was 4 against a six-entry kAreaParts, and the consequence was not a
// cosmetic one: the sub-page showed Path, Name, Read and Upload, and
// configSubSave packs exactly comp->count parts over whatever was in the
// file, so saving any area silently dropped its Download and Delete levels.
// files::mayDown then falls back to the area's READ level, which is
// documented and sensible on its own terms and means a staff-only download
// area quietly became downloadable by everybody. The board said "Saved and
// live" both times.
//
// Same shape as the CONFIG Board page rendering 5 of 7 fields: a count
// written next to a table instead of derived from it. Deriving it is the fix
// in both places, because then adding a part cannot be half done.
#define CFG_PARTS(t) (t), (sizeof(t) / sizeof((t)[0]))

// A forum's seven parts. The order here IS the wire format, and it is the
// order src/plugins/forums.cpp readKey() parses, checked against that
// function rather than against anybody's memory of it. The file areas
// shipped with the documentation naming a different order than the parser
// used, which would have had a sysop set the download level where the upload
// level goes, so this is written down once and verified in one place.
//
//   topic1 = key | name | about | read | start | reply | mod
//
// `start` and `reply` are separate on purpose, and the split is what makes a
// read-only announcements forum work BETTER than read-only:
// read=all, start=co1, reply=users is "staff post the news, anybody may
// answer it", which boards wanted and could not say.
constexpr CfgPart kTopicParts[] = {
    { "Key",      CK_TEXT,  12, 0, nullptr, "Folder key" },        // folder on the card, forums.cpp kKeyMax
    { "Name",     CK_TEXT,  24, 0, nullptr, "Forum name" },        // forums.cpp kNameMax
    { "About",    CK_TEXT,  40, 0, nullptr, "About, one line" },   // one line, shown at 64 columns and up
    // The fallbacks are forums.cpp's mayRead, mayStart, mayReply and mayMod.
    { "Read",     CK_LEVEL,  6, IN_READ,     nullptr, "Read the forum" },      // see the forum in the list
    { "Start",    CK_LEVEL,  6, IN_PART | 5, nullptr, "Start a subject" },     // open a NEW subject; this forum's Reply
    { "Reply",    CK_LEVEL,  6, IN_WRITE,    nullptr, "Reply in a subject" },  // add to an existing one
    { "Moderate", CK_LEVEL,  6, IN_ADMIN,    nullptr, "Moderate: remove" },    // delete, pin, move
};

// An information page: "page3 = House rules | all". The text is written
// with INFO 3 EDIT; only what it is called and who may read it live here.
constexpr CfgPart kInfoParts[] = {
    // The fallback is info.cpp's mayRead.
    { "Title", CK_TEXT,  24, 0,       nullptr, "Page title" },       // info.cpp kTitleMax
    { "Read",  CK_LEVEL,  6, IN_READ, nullptr, "Who may read it" },  // who sees it in the list
};

// A pixel in the lights' manual mode: "led3 = sparkle | random". The words
// are lights.h's, the one list the plugin parses against, so the form cannot
// offer a word the plugin does not know.
constexpr CfgPart kLedParts[] = {
    { "Effect", CK_CYCLE, 7, 0, lights::kLedFx },
    { "Colour", CK_CYCLE, 6, 0, lights::kColours },
};

static_assert(cfgw::parts(kAreaParts) && cfgw::parts(kTopicParts) && cfgw::parts(kInfoParts) &&
              cfgw::parts(kLedParts), "a composite's part label wider than its column");

// namePart kAllParts: the button shows every part, "sparkle, random",
// because a pixel has no name and either part alone says half of it.
constexpr uint8_t kAllParts = 0xFF;

const CfgComposite kComposites[] = {
    { "plugin:files",  "area",  "FILE AREA", "area",  CFG_PARTS(kAreaParts),  1 },
    { "plugin:forums", "topic", "FORUM",     "forum", CFG_PARTS(kTopicParts), 1 },
    { "plugin:info",   "page",  "INFO PAGE", "page",  CFG_PARTS(kInfoParts),  0 },
    { "plugin:lights", "led",   "PIXEL",     "pixel", CFG_PARTS(kLedParts),   kAllParts },
};
constexpr uint8_t kCompositeCount = sizeof(kComposites) / sizeof(kComposites[0]);

// Room for the widest composite, not for the one that happened to be first.
// Forums want seven parts, so this is sized for them rather than raised
// again when they land. 8 x 64 is 512 bytes of static RAM, up from 256.
constexpr uint8_t kMaxParts       = 8;

// And it is checked, because a bound written beside a table is the single
// shape that has shipped here most often: the CONFIG Board page showing 5 of
// 7 fields, max_users at 100, and kAreaParts registered with a count of 4,
// which silently dropped Download and Delete off every file area a sysop
// saved. Three of those were live.
//
// The loops in configSub* all read `i < comp->count && i < kMaxParts`, so an
// eighth part would not overflow anything, it would be quietly discarded on
// save: exactly the file-area bug again, and just as invisible. These fail
// the build instead, at the moment the part is added rather than the moment
// somebody notices a permission went missing.
static_assert(sizeof(kAreaParts)  / sizeof(kAreaParts[0])  <= kMaxParts,
              "kAreaParts has more parts than kMaxParts holds: raise kMaxParts");
static_assert(sizeof(kTopicParts) / sizeof(kTopicParts[0]) <= kMaxParts,
              "kTopicParts has more parts than kMaxParts holds: raise kMaxParts");
static_assert(sizeof(kInfoParts) / sizeof(kInfoParts[0]) <= kMaxParts,
              "kInfoParts has more parts than kMaxParts holds: raise kMaxParts");
static_assert(sizeof(kLedParts) / sizeof(kLedParts[0]) <= kMaxParts,
              "kLedParts has more parts than kMaxParts holds: raise kMaxParts");

// IN_PART | k is an index written beside a table, the shape that has cost
// this file three bugs already. Pin each one to the part it means, so a
// reordered table fails here rather than at a sysop's Save.
constexpr bool sameLabel(const char* a, const char* b) {
    return *a == *b && (*a == '\0' || sameLabel(a + 1, b + 1));
}
static_assert(sameLabel(kAreaParts[2].label, "Read"),
              "an area's Download inherits IN_PART | 2, which must be Read");
static_assert(sameLabel(kTopicParts[5].label, "Reply"),
              "a forum's Start inherits IN_PART | 5, which must be Reply");

// And a composite packed whole, every part at its cap with " | " between,
// has to fit the row that holds it (kSettingMax) and the copy a sub-page
// unpacks it from (g_subOrig). A topic packs to 118 against a copy that was
// 96 until 1.1.0, which cut the levels off every long one.
constexpr size_t packedMax(const CfgPart* p, size_t n) {
    return n == 0 ? 0 : p[0].cap + (n > 1 ? 3u : 0u) + packedMax(p + 1, n - 1);
}
static_assert(packedMax(CFG_PARTS(kAreaParts))  <= kSettingMax, "a file area packs longer than CONFIG holds");
static_assert(packedMax(CFG_PARTS(kTopicParts)) <= kSettingMax, "a forum topic packs longer than CONFIG holds");
static_assert(packedMax(CFG_PARTS(kInfoParts))  <= kSettingMax, "an info page packs longer than CONFIG holds");
static_assert(packedMax(CFG_PARTS(kLedParts))   <= kSettingMax, "a pixel packs longer than CONFIG holds");

// One settings editor at a time. The sysop is a single caller, and two
// people writing the file at once is a good way to lose it.
//
// The truth is claims::Res::Config, keyed by node. This pointer survives
// only so the refusal can name who is in there, and it is never branched on:
// a Session* from a static pool is exactly the thing that goes stale when a
// caller drops, which is why the ownership itself is a node id now and is
// cleared from openSession as well as closeSession.
const Session*  g_cfgOwner = nullptr;
const CfgPage*  g_cfgPage  = nullptr;
char            g_cfgSection[24] = "";                  // plugin section, empty for the board
// 121 a row since 1.1.0 (kSettingMax), from 96: announce's description is
// 120 in the plugin, the file and the directory's protocol, and CONFIG cut it
// to 95 whenever that row was saved. 400 bytes of static RAM.
char            g_cfgBuf[Form::kMaxFields][kSettingMax + 1] = {};
// What each field held when the page opened, as a hash. The text itself was
// never read back: its only use is a strcmp deciding whether to write the
// field, which is an equality question.
//
// This also permanently removes a bug that was live once. The old table held
// a TRUNCATED copy (it was filled with "%.47s" into 96 bytes), so any value
// longer than 47 characters always compared unequal to itself and was
// rewritten on every save whether or not it had been touched. A hash is
// taken over the whole string, so there is no length left to get wrong.
uint32_t        g_cfgWas[Form::kMaxFields] = {};
char            g_cfgSum[Form::kMaxFields][28] = {};     // CK_SUB: the button's summary
char            g_cfgKeys[Form::kMaxFields][24] = {};   // plugin pages build their keys here
CfgField        g_cfgPlugin[Form::kMaxFields] = {};     // and their field table
CfgPage         g_cfgPluginPage = {};

// The one open sub-page. Null means "not nested", and configRelease clears
// it with the rest, so a caller who drops the line inside a sub-page leaves
// nothing behind: the guard, the page and the nesting all go together.
const CfgComposite* g_subComp  = nullptr;
uint8_t             g_subField = 0;                      // row on the parent page
char                g_subKey[24]  = "";                  // "area3"
// The packed value as it opened, as long as the row that holds it (1.1.0).
// It was 96 while a forum topic packs to 118 characters: the parts were
// unpacked from a copy cut at 95, the levels past the cut came back as the
// plugin's fallbacks, and Save wrote those over the real ones.
char                g_subOrig[kSettingMax + 1] = "";
char                g_subBuf[kMaxParts][64] = {};        // the parts, edited in place

// The one open PS_PAGE list, if any: its button's key ("led"), that button's
// row on the plugin's page to come back to, and the list's title bar. An
// empty key means the page on screen is a plugin's own, or a core one.
char                g_listKey[12]   = "";
uint8_t             g_listRow       = 0;
char                g_listTitle[12] = "";

// cfgFileValue: what the file says this key is, empty when it says nothing
bool cfgFileValue(const char* section, const char* key, char* out, size_t n) {
    char path[160], line[192], want[40];
    out[0] = '\0';
    snprintf(path, sizeof(path), "%s/system.cfg", plat::userBase());
    FILE* f = disk::open(path, "r");
    if (!f) return false;
    bool inSection = section == nullptr || !*section;
    bool found = false;
    while (fgets(line, sizeof(line), f)) {
        const char* p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (*p == '[') {
            char name[40];
            size_t w = 0;
            ++p;
            while (*p && *p != ']' && w + 1 < sizeof(name)) name[w++] = *p++;
            name[w] = '\0';
            inSection = section && *section && !strcasecmp(name, section);
            continue;
        }
        if (!inSection || *p == '#' || *p == ';' || *p == '\n' || !*p) continue;
        size_t klen = 0;
        while (p[klen] && p[klen] != '=' && p[klen] != ' ' && p[klen] != '\t') ++klen;
        if (klen + 1 >= sizeof(want)) continue;
        memcpy(want, p, klen);
        want[klen] = '\0';
        if (strcasecmp(want, key)) continue;
        const char* v = p + klen;
        while (*v == ' ' || *v == '\t') ++v;
        if (*v != '=') continue;
        ++v;
        while (*v == ' ' || *v == '\t') ++v;
        size_t w = 0;
        while (*v && *v != '\n' && *v != '\r' && w + 1 < n) out[w++] = *v++;
        out[w] = '\0';
        // Drop a trailing comment the way the parser that reads this line
        // does, or CONFIG shows "cyan ; the #2 in ..." as the value and a
        // save writes the comment back in as data. A plugin section's
        // parser ends a value at ';'; the core's ends it at '#', except on
        // the password and Wi-Fi lines, which it takes whole.
        bool verbatim = strstr(key, "_password") || !strcasecmp(key, "wifi_ssid");
        char* cut = nullptr;
        if (section && *section)  cut = strchr(out, ';');
        else if (!verbatim)       cut = strchr(out, '#');
        if (cut) { *cut = '\0'; w = strlen(out); }
        while (w && (out[w - 1] == ' ' || out[w - 1] == '\t')) --w;
        out[w] = '\0';
        found = true;                                   // a later line wins, as the parser does
    }
    fclose(f);
    return found;
}

// cfgFileValues: what the file says for several keys of one section, in one
// pass (1.1.2). A page is up to sixteen fields, and cfgFileValue opened and
// read the whole of system.cfg for each: CONFIG open held the loop 130 to
// 173 ms on the bench. The same rules as cfgFileValue, a later line winning,
// for every key at once.
struct CfgWant { const char* key; char* out; size_t n; bool found; };

void cfgFileValues(const char* section, CfgWant* want, uint8_t count) {
    for (uint8_t k = 0; k < count; ++k) { want[k].found = false; if (want[k].out) want[k].out[0] = '\0'; }
    char path[160], line[192];
    snprintf(path, sizeof(path), "%s/system.cfg", plat::userBase());
    FILE* f = disk::open(path, "r");
    if (!f) return;
    bool inSection = section == nullptr || !*section;
    while (fgets(line, sizeof(line), f)) {
        const char* p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (*p == '[') {
            char name[40];
            size_t w = 0;
            ++p;
            while (*p && *p != ']' && w + 1 < sizeof(name)) name[w++] = *p++;
            name[w] = '\0';
            inSection = section && *section && !strcasecmp(name, section);
            continue;
        }
        if (!inSection || *p == '#' || *p == ';' || *p == '\n' || !*p) continue;
        size_t klen = 0;
        while (p[klen] && p[klen] != '=' && p[klen] != ' ' && p[klen] != '\t') ++klen;
        char key[40];
        if (klen + 1 >= sizeof(key)) continue;
        memcpy(key, p, klen);
        key[klen] = '\0';
        const char* v = p + klen;
        while (*v == ' ' || *v == '\t') ++v;
        if (*v != '=') continue;
        ++v;
        while (*v == ' ' || *v == '\t') ++v;
        for (uint8_t k = 0; k < count; ++k) {
            CfgWant& wnt = want[k];
            if (!wnt.out || strcasecmp(key, wnt.key)) continue;
            size_t w = 0;
            const char* q = v;
            while (*q && *q != '\n' && *q != '\r' && w + 1 < wnt.n) wnt.out[w++] = *q++;
            wnt.out[w] = '\0';
            bool verbatim = strstr(wnt.key, "_password") || !strcasecmp(wnt.key, "wifi_ssid");
            char* cut = nullptr;
            if (section && *section)  cut = strchr(wnt.out, ';');
            else if (!verbatim)       cut = strchr(wnt.out, '#');
            if (cut) { *cut = '\0'; w = strlen(wnt.out); }
            while (w && (wnt.out[w - 1] == ' ' || wnt.out[w - 1] == '\t')) --w;
            wnt.out[w] = '\0';
            wnt.found = true;
        }
    }
    fclose(f);
}

// cfgLiveValue: what the board is actually running with, for a key the
// file does not mention. Keeps the form honest about defaults.
void cfgLiveValue(const char* key, char* out, size_t n) {
    const SysConfig& c = syscfg::get();
    if      (!strcmp(key, "board_name"))            snprintf(out, n, "%s", c.boardName);
    else if (!strcmp(key, "hostname"))              snprintf(out, n, "%.*s", static_cast<int>(n) - 1, c.hostname);
    else if (!strcmp(key, "tz"))                    snprintf(out, n, "%.*s", static_cast<int>(n) - 1, c.tz);
    else if (!strcmp(key, "ntp_server"))            snprintf(out, n, "%.*s", static_cast<int>(n) - 1, c.ntpServer);
    else if (!strcmp(key, "idle_minutes"))          snprintf(out, n, "%u", c.idleMinutes);
    else if (!strcmp(key, "landing"))               snprintf(out, n, "%s", users::landKey(c.landing));
    else if (!strcmp(key, "sysop_handle"))          snprintf(out, n, "%s", c.sysopHandle);
    else if (!strcmp(key, "camera"))                snprintf(out, n, "%s", c.camera);
    // What the board runs with: the photos_ line, else the old camera line
    // it stands in for (sysconfig.cpp, oldPhotoKey), else the default.
    else if (!strcmp(key, "photos_per_hour"))       snprintf(out, n, "%u", c.photosPerHour);
    else if (!strcmp(key, "photos_per_day"))        snprintf(out, n, "%u", c.photosPerDay);
    else if (!strcmp(key, "photos_keep"))           snprintf(out, n, "%u", c.photosKeep);
    else if (!strcmp(key, "photos_max"))            snprintf(out, n, "%lu", static_cast<unsigned long>(c.photosMax));
    else if (!strcmp(key, "photos_floor"))          { if (c.photosFloor >= 0) snprintf(out, n, "%ld", static_cast<long>(c.photosFloor)); }
    else if (!strcmp(key, "photos_tl_keep"))        snprintf(out, n, "%u", c.photosTlKeep);
    else if (!strcmp(key, "photos_tl_max"))         snprintf(out, n, "%lu", static_cast<unsigned long>(c.photosTlMax));
#ifdef BBS_HAS_LCD
    else if (!strcmp(key, "photos_show"))           snprintf(out, n, "%s", c.photosShow ? "yes" : "no");
    else if (!strcmp(key, "photos_show_snaps"))     snprintf(out, n, "%s", c.photosShowSnaps ? "yes" : "no");
    else if (!strcmp(key, "photos_show_motion"))    snprintf(out, n, "%s", c.photosShowMotion ? "yes" : "no");
    else if (!strcmp(key, "photos_show_tl"))        snprintf(out, n, "%s", c.photosShowTl ? "yes" : "no");
#endif
    else if (!strcmp(key, "activity_led_gpio"))     snprintf(out, n, "%d", c.ledGpio);
    else if (!strcmp(key, "silent"))                snprintf(out, n, "%s", c.silent ? "yes" : "no");
    else if (!strcmp(key, "closed"))                snprintf(out, n, "%s", c.closed ? "yes" : "no");
    else if (!strcmp(key, "cgnat_local"))           snprintf(out, n, "%s", c.cgnatLocal ? "yes" : "no");
    else if (!strcmp(key, "port_map"))              snprintf(out, n, "%s", c.portMap ? "yes" : "no");
    // CONFIG theme and CONFIG colours (1.3.0)
    else if (!strcmp(key, "theme"))                 snprintf(out, n, "%s", theme::name(c.theme));
    else if (!strcmp(key, "theme_start"))
        snprintf(out, n, "%s", theme::name(c.theme < theme::kCustom ? c.theme : 0));
    else if (!strcmp(key, "theme_colours"))         snprintf(out, n, "%s", "14 colours, for Custom");
    else if (!strcmp(key, "theme_preview") || !strcmp(key, "theme_show"))
        snprintf(out, n, "%s", "see it before saving");
    else if (!strncmp(key, "theme_", 6)) {
        for (uint8_t r = 0; r < theme::kRoles; ++r)
            if (!strcmp(key + 6, theme::roleKey(r)))
                snprintf(out, n, "%s", colorName(static_cast<Color>(theme::customPick(c.themeCustom, r))));
    }
    else if (!strcmp(key, "silent_from"))           board::fmtTime(c.silentFrom, out, n);
    else if (!strcmp(key, "silent_until"))          board::fmtTime(c.silentUntil, out, n);
    else if (!strcmp(key, "call_minutes"))          snprintf(out, n, "%u", c.callMinutes);
    else if (!strcmp(key, "day_minutes"))           snprintf(out, n, "%u", c.dayMinutes);
    else if (!strcmp(key, "who_refresh_min"))       snprintf(out, n, "%u", c.whoMin);
    else if (!strcmp(key, "who_refresh_max"))       snprintf(out, n, "%u", c.whoMax);
    else if (!strcmp(key, "max_users"))             snprintf(out, n, "%u", c.maxUsers);
    else if (!strcmp(key, "self_register"))         snprintf(out, n, "%s", c.selfRegister ? "yes" : "no");
    else if (!strcmp(key, "guest"))                 snprintf(out, n, "%s", c.guestEnabled ? "yes" : "no");
    else if (!strcmp(key, "guest_minutes"))         snprintf(out, n, "%u", c.guestMinutes);
    else if (!strcmp(key, "port"))                  snprintf(out, n, "%u", c.port);
    else if (!strcmp(key, "backup_port"))           snprintf(out, n, "%u", c.backupPort);
#if BBS_HAS_SSH
    else if (!strcmp(key, "ssh_port"))              snprintf(out, n, "%u", c.sshPort);
    // The figure in force, for a file with no ssh_lines line: this is only
    // asked when the file is silent (configOpen), so a sysop who typed 0 or
    // a number the board lowered still sees what they wrote next time, from
    // cfgFileValue, with the console line saying what the board does.
    else if (!strcmp(key, "ssh_lines"))             snprintf(out, n, "%u", c.sshLines);
#endif
#ifdef BBS_HAS_ETH
    else if (!strcmp(key, "ethernet"))              snprintf(out, n, "%s", c.ethernet ? "yes" : "no");
    else if (!strcmp(key, "wifi_with_ethernet"))    snprintf(out, n, "%s", c.wifiWithEth ? "yes" : "no");
#endif
    else if (!strcmp(key, "backup_window_minutes")) snprintf(out, n, "%u", c.backupMinutes);
    else if (!strcmp(key, "backup_button_gpio"))    snprintf(out, n, "%d", c.backupGpio);
    else if (!strcmp(key, "sysop_password"))        snprintf(out, n, "%s", c.sysopPass[0] ? kMasked : "");
    else if (!strcmp(key, "cosysop1_password"))     snprintf(out, n, "%s", c.coPass[0][0] ? kMasked : "");
    else if (!strcmp(key, "cosysop2_password"))     snprintf(out, n, "%s", c.coPass[1][0] ? kMasked : "");
    // A board that joined through the compiled-in fallback (include/secrets.h)
    // has no network in system.cfg, and the page showed two empty boxes on a
    // board sitting happily on its network. Show the network it is on, and
    // the mask for its password while it is connected: saving the page
    // untouched still writes nothing, since both compare equal to this.
    else if (!strcmp(key, "wifi_ssid")) {
        if (c.wifiSsid[0]) snprintf(out, n, "%s", c.wifiSsid);
        else               snprintf(out, n, "%s", plat::netInfo().ssid);
    }
    else if (!strcmp(key, "wifi_password")) {
        bool set = c.wifiSsid[0] ? c.wifiPass[0] != '\0' : plat::netInfo().ssid[0] != '\0';
        snprintf(out, n, "%s", set ? kMasked : "");
    }
    else out[0] = '\0';
}

// ---------------------------------------------------------------------------
// cfgInfoValue: a core page's read-only row, which no system.cfg key stands
// for. Built for the caller's width, which is why it is not in
// cfgLiveValue: that one has no terminal to ask.
// ---------------------------------------------------------------------------
void cfgInfoValue(const char* key, char* out, size_t n, bool wide) {
    out[0] = '\0';
    if (!strcmp(key, "port_map_state")) portmap::line(out, n, wide);
    // CONFIG theme's display row (1.3.0). On a board with a screen it is
    // information, so no parentheses; on a base board the parentheses are
    // what says "not on this board", on every terminal (spec section 9).
#ifdef BBS_HAS_LCD
    if (!strcmp(key, "theme_display")) snprintf(out, n, "%s", "Follow the theme");
#else
    if (!strcmp(key, "theme_display"))
        snprintf(out, n, "%s", wide ? "(ESP32-S3 boards with a screen)" : "(ESP32-S3 with a screen)");
#endif
}

// cfgPluginValue: what a plugin is running with, for the keys the file
// does not mention. Its own settings have no name here, so they come back
// empty and the sysop sees a blank rather than a wrong value.
void cfgPluginValue(const char* name, const char* key, char* out, size_t n) {
    out[0] = '\0';
    uint8_t i = plugins::indexOf(name);
    if (i == 0xFF) return;
    if      (!strcmp(key, "enabled")) snprintf(out, n, "%s", plugins::enabled(i) ? "yes" : "no");
    else if (!strcmp(key, "read"))    snprintf(out, n, "%s", plugins::levelName(plugins::levelFor(i, 0)));
    else if (!strcmp(key, "write"))   snprintf(out, n, "%s", plugins::levelName(plugins::levelFor(i, 1)));
    else if (!strcmp(key, "admin"))   snprintf(out, n, "%s", plugins::levelName(plugins::levelFor(i, 2)));
    else {
        // Its own settings. Without this a declared setting the file has
        // never carried shows blank, and the sysop cannot tell "empty" from
        // "running on a default I have no way to see".
        const Plugin* pl = plugins::at(i);
        if (pl && pl->setting) pl->setting(key, out, n);
    }
}

// ---------------------------------------------------------------------------
// cfgDeclared: does this plugin already offer the key as a proper field?
// Used to keep a hand-added key in the file from appearing twice.
// ---------------------------------------------------------------------------
bool cfgDeclared(const Plugin* pl, const char* key) {
    if (!strcmp(key, "enabled") || !strcmp(key, "read") ||
        !strcmp(key, "write")   || !strcmp(key, "admin")) return true;
    for (uint8_t i = 0; pl && i < pl->settingCount; ++i)
        if (!strcmp(pl->settings[i].key, key)) return true;
    return false;
}

// ---------------------------------------------------------------------------
// Composite helpers.
// ---------------------------------------------------------------------------

// compositeFor: is this section's key one of the packed ones?
const CfgComposite* compositeFor(const char* section, const char* key) {
    if (!section || !*section || !key) return nullptr;
    for (uint8_t i = 0; i < kCompositeCount; ++i) {
        const CfgComposite& c = kComposites[i];
        size_t plen = strlen(c.prefix);
        if (strcasecmp(section, c.section)) continue;
        if (strncasecmp(key, c.prefix, plen)) continue;
        if (!key[plen]) continue;                      // the prefix alone is not a record
        return &c;
    }
    return nullptr;
}

// cfgPart: one bar-separated part of a packed value, trimmed. Empty when
// the value does not go that far, which is how an optional part reads.
void cfgPart(const char* packed, uint8_t want, char* out, size_t n) {
    out[0] = '\0';
    const char* p = packed;
    for (uint8_t i = 0; p; ++i) {
        const char* bar = strchr(p, '|');
        size_t len = bar ? static_cast<size_t>(bar - p) : strlen(p);
        if (i == want) {
            while (len && (*p == ' ' || *p == '\t')) { ++p; --len; }
            while (len && (p[len - 1] == ' ' || p[len - 1] == '\t')) --len;
            if (len > n - 1) len = n - 1;
            memcpy(out, p, len);
            out[len] = '\0';
            return;
        }
        p = bar ? bar + 1 : nullptr;
    }
}

// cfgSectionPlugin: the plugin index behind "plugin:files", 0xFF for none
uint8_t cfgSectionPlugin(const char* section) {
    if (!section || strncasecmp(section, "plugin:", 7)) return 0xFF;
    return plugins::indexOf(section + 7);
}

// cfgSummary: what the button says. The name, or what it points at when it
// has no name, or plainly nothing so an unused row reads as unused rather
// than as a blank somebody forgot to fill in.
void cfgSummary(const char* packed, uint8_t namePart, char* out, size_t n) {
    char part[64];
    if (namePart == kAllParts) {                 // every part, "sparkle, random"
        out[0] = '\0';
        size_t at = 0;
        for (uint8_t i = 0; i < kMaxParts; ++i) {
            cfgPart(packed, i, part, sizeof(part));
            if (!part[0]) continue;
            int w = snprintf(out + at, n - at, "%s%s", at ? ", " : "", part);
            if (w < 0 || at + static_cast<size_t>(w) >= n) break;
            at += static_cast<size_t>(w);
        }
        if (!out[0]) snprintf(out, n, "not set");
        return;
    }
    cfgPart(packed, namePart, part, sizeof(part));
    if (!part[0]) cfgPart(packed, 0, part, sizeof(part));
    snprintf(out, n, "%.*s", static_cast<int>(n) - 1, part[0] ? part : "not set");
}

// pageByName: "board", or a plugin's name. "wifi" is the network page's
// name from before 1.1.0 and opens it still; it is not listed, so CONFIG
// shows one name for one page.
const CfgPage* pageByName(const char* name) {
    if (!strcasecmp(name, "wifi")) name = "network";
    if (!strcasecmp(name, "cameras")) name = "photos";      // its name before 1.2.0's naming
    if (!strcasecmp(name, "colours") || !strcasecmp(name, "colors")) return &kColoursPage;
    for (uint8_t i = 0; i < kPageCount; ++i)
        if (!strcasecmp(kPages[i].name, name)) return &kPages[i];
    return nullptr;
}

// digitsOnly: what CK_NUM accepts before anything is written
bool digitsOnly(const char* v) {
    if (!*v) return false;
    for (const char* p = v; *p; ++p) if (*p < '0' || *p > '9') return false;
    return true;
}

// The rows every plugin page opens with, before the plugin's own settings.
// How many there are is kCoreRows (plugin.h), which is also what a plugin
// with a long settings table asserts against, so the page and the assert
// count the same thing.
const CfgField kCoreFields[] = {
    { "enabled", "Enabled", CK_YESNO, 0, 0, 4, nullptr, "Plugin enabled" },
    { "read",    "Read",    CK_LEVEL, 0, 0, 6, nullptr, "Read level" },
    { "write",   "Write",   CK_LEVEL, 0, 0, 6, nullptr, "Write level" },
    { "admin",   "Admin",   CK_LEVEL, 0, 0, 6, nullptr, "Admin level" },
};
static_assert(sizeof(kCoreFields) / sizeof(kCoreFields[0]) == kCoreRows,
              "kCoreRows must count the rows CONFIG puts on every plugin page");

// declaredIndex: where a key sits in the plugin's own table, or -1
int declaredIndex(const Plugin* pl, const char* key) {
    for (uint8_t i = 0; pl && i < pl->settingCount; ++i)
        if (!strcmp(pl->settings[i].key, key)) return i;
    return -1;
}

// collectKey: plugin pages are built from what the plugin declares and then
// from the keys the file carries that it does not declare, so a key somebody
// added by hand is never dropped on a save.
//
// Only the undeclared keys take a slot (1.1.0). The declared ones were
// collected too and then skipped, and they used up the room: chat's page
// held the first twelve keys of the file, so with system.cfg.example's
// fourteen, color_room and color_private never reached it. For a declared
// key the grab notes instead whether the file gives it a value, which is
// what a PS_GROW group needs to decide whether its rows fit (groupInline).
struct KeyGrab {
    const Plugin* pl;
    uint8_t  n;
    uint32_t inFile;      // bit i: declared setting i has a line in the file
    uint32_t hasValue;    // bit i: and the last such line is not empty
};

void collectKey(void* ctx, const char* key, const char* value) {
    KeyGrab* g = static_cast<KeyGrab*>(ctx);
    int d = declaredIndex(g->pl, key);
    if (d >= 0) {
        if (d < 32) {                                      // a later line wins, as the parser's does
            g->inFile |= 1u << d;
            if (*value) g->hasValue |= 1u << d;
            else        g->hasValue &= ~(1u << d);
        }
        return;
    }
    if (cfgDeclared(g->pl, key)) return;                   // enabled, read, write, admin
    // The camera's old photo keys belong to CONFIG photos now (1.2.0): not
    // listed on the camera's page, where a save would write them back.
    if (!strcmp(g->pl->info.name, "camera") && syscfg::photoOldKey(key)) return;
    if (g->n >= Form::kMaxFields - kCoreRows) return;      // the core rows come first
    for (uint8_t i = 0; i < g->n; ++i) if (!strcmp(g_cfgKeys[i], key)) return;
    snprintf(g_cfgKeys[g->n], sizeof(g_cfgKeys[0]), "%.23s", key);
    ++g->n;
}

// settingHasValue: does declared setting i have a value, from the file or,
// where the file says nothing, from what the plugin is running with?
bool settingHasValue(const Plugin* pl, uint8_t i, const KeyGrab& g) {
    if (i < 32 && ((g.inFile >> i) & 1u)) return (g.hasValue >> i) & 1u;
    char v[4] = "";
    if (pl->setting) pl->setting(pl->settings[i].key, v, sizeof(v));
    return v[0] != '\0';
}

// intOnly: what a plugin's number accepts, a minus sign first only where its
// range starts below zero (a pin's -1).
bool intOnly(const char* v, bool negative) {
    if (negative && *v == '-') ++v;
    return digitsOnly(v);
}

// inChoices: is v one of a bar-separated list, ignoring case?
bool inChoices(const char* list, const char* v) {
    size_t vlen = strlen(v);
    for (const char* p = list; p; ) {
        const char* bar = strchr(p, '|');
        size_t len = bar ? static_cast<size_t>(bar - p) : strlen(p);
        if (len == vlen && !strncasecmp(p, v, len)) return true;
        p = bar ? bar + 1 : nullptr;
    }
    return false;
}

// cfgChoices: a CK_CYCLE row's list, from the plugin that declared it. Read
// from the plugin's own table each time the page is drawn rather than kept in
// every CfgField, which would be sixteen pointers of static RAM for the one
// page that has any.
const char* cfgChoices(const char* key) {
    const Plugin* pl = plugins::at(cfgSectionPlugin(g_cfgSection));
    for (uint8_t i = 0; pl && i < pl->settingCount; ++i)
        if (!strcmp(pl->settings[i].key, key)) return pl->settings[i].choices;
    return nullptr;
}

// cfgSetting: the declared row behind a key of the open plugin page, or null.
// Looked up when it is wanted, like cfgChoices, rather than copied into every
// CfgField: a warn level is asked about on a save, not drawn.
const PluginSetting* cfgSetting(const char* key) {
    const Plugin* pl = plugins::at(cfgSectionPlugin(g_cfgSection));
    int d = declaredIndex(pl, key);
    return d >= 0 ? &pl->settings[d] : nullptr;
}

// isPage: a button to a page of rows, PS_PAGE or the PS_GROW that grows
bool isPage(uint8_t kind) { return kind == PS_PAGE || kind == PS_GROW; }

// pageOwner: the PS_PAGE or PS_GROW row whose page a key is listed on, or
// null. led7 is on led's page: the button's key and then a number.
// color_room is on chat's "color" page: the button's key and then an
// underscore (1.1.0).
const PluginSetting* pageOwner(const Plugin* pl, const char* key) {
    for (uint8_t i = 0; pl && i < pl->settingCount; ++i) {
        const PluginSetting& p = pl->settings[i];
        if (!isPage(p.kind)) continue;
        size_t len = strlen(p.key);
        if (strncmp(key, p.key, len)) continue;
        if ((key[len] >= '0' && key[len] <= '9') || (key[len] == '_' && key[len + 1])) return &p;
    }
    return nullptr;
}

// groupInline: does PS_GROW row p show its rows in place on the plugin's
// main page, rather than as a button? Yes while they fit: the rows with a
// value, plus the first without one so there is always somewhere to add the
// next, against the room left once every other row is placed (1.1.0). The
// forums' topics grow this way up to twelve and then become a button to all
// sixteen. A plain PS_PAGE is always its button.
//
// Another group on the same page counts as one row, its button, whatever it
// ends up as. That is right for one growing group a plugin, which is all
// there is; a second PS_GROW would need its own rows counted here, or the
// two together could pass the page and CONFIG would drop the last rows.
bool groupInline(const Plugin* pl, const PluginSetting& p, const KeyGrab& g) {
    uint8_t others = 0, shown = 0;
    bool empty = false;
    for (uint8_t i = 0; i < pl->settingCount; ++i) {
        const PluginSetting& ps = pl->settings[i];
        if (&ps == &p) continue;
        const PluginSetting* owner = pageOwner(pl, ps.key);
        if (owner == &p) {
            if (settingHasValue(pl, i, g))  ++shown;
            else if (!empty)              { ++shown; empty = true; }
        } else if (!owner) {
            ++others;                     // another row, or another group's button
        }
    }
    return shown <= Form::kMaxFields - kCoreRows - others;
}

// cfgPluginPage: build plugin pi's page into g_cfgPlugin and g_cfgPluginPage.
// With no list, its main page: the core rows, what it declares, and anything
// the file carries that it does not. With a list, the rows of that PS_PAGE
// button and nothing else. g_cfgSection must already name the plugin.
void cfgPluginPage(uint8_t pi, const char* list) {
    const Plugin* pl   = plugins::at(pi);
    const bool    main = !list || !*list;
    KeyGrab grab{ pl, 0, 0, 0 };
    memset(g_cfgKeys, 0, sizeof(g_cfgKeys));
    if (main) plugins::forEachKey(pi, collectKey, &grab);

    // Which PS_GROW rows stand aside for their rows on this page, and which
    // of those groups has already shown its one empty row. Bits by index in
    // the plugin's table; a table longer than 32 keeps its buttons past that.
    uint32_t inlined = 0, emptied = 0;
    for (uint8_t i = 0; main && pl && i < pl->settingCount && i < 32; ++i)
        if (pl->settings[i].kind == PS_GROW && groupInline(pl, pl->settings[i], grab))
            inlined |= 1u << i;

    uint8_t n = 0;
    if (main) for (const CfgField& f : kCoreFields) g_cfgPlugin[n++] = f;

    // What the plugin says it has, in its own order, whether or not the
    // file has ever carried it. This is the whole point: a setting a
    // sysop has never written is still a setting they can find.
    const uint8_t kValueMax = static_cast<uint8_t>(sizeof(g_cfgBuf[0]) - 1);
    for (uint8_t i = 0; pl && i < pl->settingCount && n < Form::kMaxFields; ++i) {
        const PluginSetting& ps = pl->settings[i];
        const PluginSetting* owner = pageOwner(pl, ps.key);
        if (main) {
            if (i < 32 && ((inlined >> i) & 1u)) continue;           // its rows stand in for it
            if (owner) {
                const unsigned o = static_cast<unsigned>(owner - pl->settings);
                if (o >= 32 || !((inlined >> o) & 1u)) continue;     // behind its button
                if (!settingHasValue(pl, i, grab)) {                 // one empty row, the first
                    if ((emptied >> o) & 1u) continue;
                    emptied |= 1u << o;
                }
            }
        } else if (!owner || strcmp(owner->key, list)) {
            continue;
        }
        uint8_t kind = ps.kind == PS_NUM    ? CK_NUM
                     : ps.kind == PS_PIN    ? CK_PIN
                     : ps.kind == PS_OPTNUM ? CK_OPTNUM
                     : ps.kind == PS_YESNO  ? CK_YESNO
                     : ps.kind == PS_INFO   ? CK_INFO
                     : ps.kind == PS_CYCLE  ? CK_CYCLE
                     : isPage(ps.kind)      ? CK_PAGE
                                            : CK_TEXT;
        uint8_t cap = ps.cap < kValueMax ? ps.cap : kValueMax;
        // A packed setting is a button, not a box: the parts are a page
        // of their own and nothing is ever typed into the row itself.
        if (compositeFor(g_cfgSection, ps.key)) kind = CK_SUB;
        g_cfgPlugin[n++] = { ps.key, ps.label, kind, ps.lo, ps.hi, cap, ps.note, ps.wide, ps.wideNote };
    }

    // Anything else the file carries stays editable, so a key somebody
    // added by hand is never silently dropped on the next save.
    for (uint8_t i = 0; main && i < grab.n && n < Form::kMaxFields; ++i) {
        if (cfgDeclared(pl, g_cfgKeys[i])) continue;
        g_cfgPlugin[n++] = { g_cfgKeys[i], g_cfgKeys[i], CK_TEXT, 0, 0, 40, nullptr, nullptr, nullptr };
    }
    g_cfgPluginPage = { pl->info.name, main ? pl->info.name : g_listTitle, "", g_cfgPlugin, n };
}

// cfgLoadPlugin: a plugin page's values, the file's first and then what the
// plugin is running with. The plugin half of what cmdConfig does for every
// page, for the pages a PS_PAGE button swaps in and out.
void cfgLoadPlugin(const char* name) {
    CfgWant want[Form::kMaxFields];
    const uint8_t cnt = static_cast<uint8_t>(g_cfgPage->count < Form::kMaxFields ? g_cfgPage->count : Form::kMaxFields);
    for (uint8_t i = 0; i < cnt; ++i)
        want[i] = { g_cfgPage->fields[i].key, g_cfgBuf[i], sizeof(g_cfgBuf[0]), false };
    cfgFileValues(g_cfgSection, want, cnt);              // one pass for the page (1.1.2)
    for (uint8_t i = 0; i < cnt; ++i) {
        const CfgField& f = g_cfgPage->fields[i];
        char* buf = g_cfgBuf[i];
        if (!want[i].found)
            cfgPluginValue(name, f.key, buf, sizeof(g_cfgBuf[0]));
        if (f.kind == CK_PASS && *buf) snprintf(buf, sizeof(g_cfgBuf[0]), "%s", kMasked);
        g_cfgWas[i] = bbsu::hash(buf);
    }
}

// pageEdited: has anything on the open page been changed and not saved?
// Buttons do not count: their own pages write them.
bool pageEdited() {
    for (uint8_t i = 0; g_cfgPage && i < g_cfgPage->count && i < Form::kMaxFields; ++i) {
        uint8_t k = g_cfgPage->fields[i].kind;
        if (k == CK_SUB || k == CK_PAGE || k == CK_INFO) continue;
        if (bbsu::hash(g_cfgBuf[i]) != g_cfgWas[i]) return true;
    }
    return false;
}

// hasGroup: does this plugin have a PS_GROW group, whose rows may be shown in
// place and so move when one of them is set?
bool hasGroup(const Plugin* pl) {
    for (uint8_t i = 0; pl && i < pl->settingCount; ++i)
        if (pl->settings[i].kind == PS_GROW) return true;
    return false;
}

// rowOf: the row on the open page for a key; or the button whose page now
// holds it; or, when the row has gone from a group shown in place (a topic
// cleared, and with it the empty row after it), the group's last row, which
// is the empty one to add the next; or 0.
uint8_t rowOf(const Plugin* pl, const char* key) {
    const PluginSetting* owner = pageOwner(pl, key);
    int button = -1, last = -1;
    for (uint8_t i = 0; g_cfgPage && i < g_cfgPage->count && i < Form::kMaxFields; ++i) {
        const char* k = g_cfgPage->fields[i].key;
        if (!strcmp(k, key)) return i;
        if (!owner) continue;
        if (!strcmp(k, owner->key)) button = i;
        else if (pageOwner(pl, k) == owner) last = i;
    }
    return static_cast<uint8_t>(button >= 0 ? button : last >= 0 ? last : 0);
}

// ---------------------------------------------------------------------------
// cfgWarnQuestion: the question for the rows of the open page being saved
// past their warn level (PluginSetting::warnAbove), or false when there are
// none. One question for the page, naming every such row, with the first
// one's warning after it (1.1.0). 38 columns at 40; at 80 the long labels
// and the warning when they fit in 78, the short ones when only they do, and
// the names alone past that. *row is the first such row, for the focus.
// ---------------------------------------------------------------------------
constexpr size_t kWarnQ = 192;      // the longest try below, 178, and its end

bool cfgWarnQuestion(const Term& t, char* q, size_t qn, uint8_t* row) {
    char shortNames[64] = "", longNames[96] = "";
    const PluginSetting* first = nullptr;
    const uint8_t count = g_cfgPage->count < Form::kMaxFields ? g_cfgPage->count : Form::kMaxFields;
    for (uint8_t i = 0; i < count; ++i) {
        const CfgField& f = g_cfgPage->fields[i];
        if (f.kind != CK_NUM || bbsu::hash(g_cfgBuf[i]) == g_cfgWas[i]) continue;
        const PluginSetting* ps = cfgSetting(f.key);
        if (!ps || !ps->warn || !intOnly(g_cfgBuf[i], f.lo < 0)) continue;
        if (strtol(g_cfgBuf[i], nullptr, 10) <= ps->warnAbove) continue;
        const bool more = first != nullptr;
        size_t at = strlen(shortNames);
        snprintf(shortNames + at, sizeof(shortNames) - at, "%s%s", more ? ", " : "", f.label);
        at = strlen(longNames);
        snprintf(longNames + at, sizeof(longNames) - at, "%s%s", more ? ", " : "",
                 f.wide ? f.wide : f.label);
        if (!first) { first = ps; *row = i; }
    }
    if (!first) return false;
    // Each try is written whole into q (sized for the longest, kWarnQ) and
    // kept if it fits the line; the precisions only bound what a try can be.
    const int over = first->warnAbove;
    const char* brief = first->warnShort ? first->warnShort : "";
    if (Form::wide(t)) {
        const size_t w = 78;
        snprintf(q, qn, "%.80s over %d %.60s Keep it? (y/N)", longNames, over, first->warn);
        if (strlen(q) <= w) return true;
        snprintf(q, qn, "%.63s over %d %.60s Keep it? (y/N)", shortNames, over, first->warn);
        if (strlen(q) <= w) return true;
        snprintf(q, qn, "Over %d %.60s Keep it? (y/N)", over, first->warn);
        if (strlen(q) <= w) return true;
    } else {
        const size_t w = 38;
        snprintf(q, qn, "%.63s>%d: %.30s (y/N)", shortNames, over, brief);
        if (strlen(q) <= w) return true;
        snprintf(q, qn, "Over %d: %.30s (y/N)", over, brief);
        if (strlen(q) <= w) return true;
    }
    snprintf(q, qn, "Over %d. Keep it? (y/N)", over);
    return true;
}

// ---------------------------------------------------------------------------
// Pins another feature holds (1.1.0, PLAN-1.1.0 Phase 5).
//
// CONFIG refused two pins on one page ("That is the drive pin") and nothing
// across pages: the LED, the SD card, the serial bridge and the lights could
// all be given GPIO 18, every page said "Saved and live", and whichever
// started last had the pin. The walk is generic on purpose: the core's CK_PIN
// rows, then every PS_PIN row of every plugin compiled in, so a plugin that
// only some boards build (a display panel) is covered by declaring its pins
// and by nothing else. A plugin switched off holds nothing, and -1 holds
// nothing.
// ---------------------------------------------------------------------------

// The console's pins, where the console is UART0 (board.h,
// BBS_CONSOLE_UART0): flashing, the serial monitor and Improv use them
// there, so a pixel or an LED on one breaks those, and the serial bridge
// refuses them for itself too. Not every chip's console is UART0: an S3 on
// its own USB (the Waveshares) has UART0 free, and the 4.3B ships its RS485
// bridge on 43 and 44, which this refused as "the console port" until 1.2.1
// (code review). Where the console is not UART0 both are -2, which no
// pin setting can hold (-1 is "none").
#if !BBS_CONSOLE_UART0
constexpr long kConsoleTx = -2;
constexpr long kConsoleRx = -2;
#elif defined(ESP_PLATFORM)
constexpr long kConsoleTx = U0TXD_GPIO_NUM;
constexpr long kConsoleRx = U0RXD_GPIO_NUM;
static_assert(U0TXD_GPIO_NUM == BBS_CONSOLE_TX && U0RXD_GPIO_NUM == BBS_CONSOLE_RX,
              "board.h's console pins are not this chip's UART0");
#else
constexpr long kConsoleTx = BBS_CONSOLE_TX;
constexpr long kConsoleRx = BBS_CONSOLE_RX;
#endif
// BOOT is GPIO 0 on the ESP32 and the S3 alike. The BOOT-hold reset reads it
// at start-up whatever backup_button_gpio says (recovery.h), and the backup
// window's button is BOOT itself unless a sysop wires another, which is why
// that one row may have it.
constexpr long kBootPin = 0;

// PinVals: one plugin's PS_PIN values as the file has them.
struct PinVals {
    const Plugin* pl;
    uint32_t      seen;          // bit i: setting i has a line in the file
    int16_t       val[32];
};

void pinValKey(void* ctx, const char* key, const char* value) {
    PinVals* v = static_cast<PinVals*>(ctx);
    int d = declaredIndex(v->pl, key);
    if (d < 0 || d >= 32 || v->pl->settings[d].kind != PS_PIN) return;
    v->seen |= 1u << d;
    v->val[d] = intOnly(value, true) ? static_cast<int16_t>(strtol(value, nullptr, 10)) : -1;
}

// yesWord: a plugin's enabled value, read the way plugin.cpp reads it
bool yesWord(const char* v) {
    return !strcasecmp(v, "yes") || !strcasecmp(v, "on") || !strcmp(v, "1");
}

// pinTaken: whether something other than row `self` of the page being saved
// holds pin, and if so the sentence that refuses it. It names the holder: 38
// columns at 40, where the sysop has just typed the number, and with the
// number and the CONFIG page to go to at 80.
#ifdef BBS_HAS_CAMERA
// cfgPageValue: a key's value as the page being saved has it, for a plugin's
// pinShares (plugin.h), or null when the page has no such row.
const char* cfgPageValue(const char* key) {
    for (uint8_t i = 0; g_cfgPage && i < g_cfgPage->count && i < Form::kMaxFields; ++i)
        if (!strcmp(g_cfgPage->fields[i].key, key)) return g_cfgBuf[i];
    return nullptr;
}
#endif

bool pinTaken(const Term& t, const CfgField& self, long pin, char* msg, size_t n) {
    const bool wide = Form::wide(t);

    if (pin == kBootPin && strcmp(self.key, "backup_button_gpio")) {
        snprintf(msg, n, "%s", wide ? "GPIO 0 is the BOOT button, read at start-up. Pick another."
                                    : "GPIO 0 is the BOOT button.");
        return true;
    }
    if (pin == kConsoleTx || pin == kConsoleRx) {
        if (wide) snprintf(msg, n, "GPIO %ld is the console port: flashing and Improv need it. Pick another.", pin);
        else      snprintf(msg, n, "GPIO %ld is the console port.", pin);
        return true;
    }
    auto held = [&](const char* page, const char* label, const char* wideLabel) {
        if (wide) snprintf(msg, n, "GPIO %ld is taken: CONFIG %s, %s. Pick another.",
                           pin, page, wideLabel ? wideLabel : label);
        else      snprintf(msg, n, "Taken: %s, %s", page, label);
        return true;
    };

    // The core's own: what the page being saved is about to write, where it
    // is that page, and what the board is running with everywhere else.
    for (uint8_t p = 0; p < kPageCount; ++p) {
        const bool onPage = g_cfgPage == &kPages[p];
        for (uint8_t i = 0; i < kPages[p].count && i < Form::kMaxFields; ++i) {
            const CfgField& f = kPages[p].fields[i];
            if (f.kind != CK_PIN || &f == &self) continue;
            char v[12];
            if (onPage) snprintf(v, sizeof(v), "%.11s", g_cfgBuf[i]);
            else        cfgLiveValue(f.key, v, sizeof(v));
            if (intOnly(v, true) && strtol(v, nullptr, 10) == pin)
                return held(kPages[p].name, f.label, f.wide);
        }
    }

    // Every plugin compiled in, switched on, with a PS_PIN row: the file's
    // value where it has a line, the plugin's running one where it does not.
    // Rows on the page being saved were compared with each other already.
    const uint8_t here = cfgSectionPlugin(g_cfgSection);
    for (uint8_t j = 0; j < plugins::count(); ++j) {
        const Plugin* pl = plugins::at(j);
        bool pins = false;
        for (uint8_t k = 0; pl && k < pl->settingCount; ++k) pins |= pl->settings[k].kind == PS_PIN;
        if (!pins) continue;
        bool on = plugins::enabled(j);
        if (j == here)                            // what its page is about to say
            for (uint8_t i = 0; i < g_cfgPage->count && i < Form::kMaxFields; ++i)
                if (!strcmp(g_cfgPage->fields[i].key, "enabled")) on = yesWord(g_cfgBuf[i]);
        if (!on) continue;
        PinVals vals{ pl, 0, {} };
        plugins::forEachKey(j, pinValKey, &vals);
        for (uint8_t k = 0; k < pl->settingCount && k < 32; ++k) {
            const PluginSetting& ps = pl->settings[k];
            if (ps.kind != PS_PIN) continue;
            bool onPage = false;
            for (uint8_t i = 0; j == here && i < g_cfgPage->count && i < Form::kMaxFields; ++i)
                onPage |= !strcmp(g_cfgPage->fields[i].key, ps.key);
            if (onPage) continue;
            long v = -1;
            if ((vals.seen >> k) & 1u) {
                v = vals.val[k];
            } else {
                char b[12] = "";
                if (pl->setting) pl->setting(ps.key, b, sizeof(b));
                if (intOnly(b, true)) v = strtol(b, nullptr, 10);
            }
#ifdef BBS_HAS_CAMERA
            // The one pair allowed to share, asked of both sides (pinShares):
            // the row being saved, if it is a plugin's, and the holder.
            if (v >= 0 && v == pin) {
                const Plugin* mp = here != 0xFF ? plugins::at(here) : nullptr;
                if (mp && mp->pinShares && mp->pinShares(self.key, pl->info.name, ps.key, cfgPageValue)) continue;
                if (pl->pinShares && pl->pinShares(ps.key, mp ? mp->info.name : "", self.key,
                                                   j == here ? cfgPageValue : nullptr)) continue;
            }
#endif
            if (v >= 0 && v == pin) return held(pl->info.name, ps.label, ps.wide);
        }
    }
#ifdef BBS_PINS_PANEL_CARD
    // Pins the card shares with the panel's setup (board.h, the G4848): the
    // sd plugin's settings, so pinProblem cannot refuse them, but nobody
    // else's even while sd is off, because the panel's start drives them.
    // CONFIG sd's own page may move them. Last, so that with sd on its own
    // hold above names the page to go to, as on every SPI-slot board; this
    // speaks only when nothing holds the pin (dev.14 review).
    {
        static constexpr long kPanelCard[] = { BBS_PINS_PANEL_CARD };
        const uint8_t pg = cfgSectionPlugin(g_cfgSection);
        const Plugin* pp = pg != 0xFF ? plugins::at(pg) : nullptr;
        const bool sdPage = pp && !strcmp(pp->info.name, "sd");
        for (long c : kPanelCard) {
            if (c != pin || sdPage) continue;
            if (wide) snprintf(msg, n, "GPIO %d is the SD card's and the panel's setup line. Pick another.", static_cast<int>(pin));
            else      snprintf(msg, n, "GPIO %d is the card's and panel's.", static_cast<int>(pin));
            return true;
        }
    }
#endif
    return false;
}

// ---------------------------------------------------------------------------
// cfgChanged: the board page's Timezone and TZ string are one setting on two
// rows (1.1.0, the tty-ux spec). Form::onChange, so it runs on every form on
// the board, and does nothing unless the form is the CONFIG sysop's own on
// the board page.
//
//   Timezone changed to a zone   TZ string becomes that zone's string
//   Timezone changed to Custom   TZ string is left for the sysop to type
//   TZ string typed into         Timezone becomes Custom
//
// Picking a zone and then typing the string it wrote is Custom from then on,
// which is honest: it is no longer the table's string once it has been
// edited, and if it happens to be again, the page opens on the zone's name
// next time.
// ---------------------------------------------------------------------------
void cfgChanged(Form& f, uint8_t field, Term& t, Timeline& tl) {
    if (!g_cfgOwner || &g_cfgOwner->form != &f) return;
    // CONFIG colours (1.3.0): Start refills the fourteen rows from a
    // prebuilt theme, and a pick that vanishes on a C64's blue says so.
    if (g_cfgPage == &kColoursPage && !g_subComp && field < g_cfgPage->count) {
        const CfgField& cf = g_cfgPage->fields[field];
        if (cf.kind == CK_START) {
            uint8_t from = themeIndex(g_cfgBuf[field]);
            if (from >= theme::kCustom) return;
            uint8_t picks[theme::kPicks];
            theme::defaultPicks(from, picks);
            for (uint8_t i = 0; i < g_cfgPage->count && i < Form::kMaxFields; ++i) {
                if (g_cfgPage->fields[i].kind != CK_COLOUR) continue;
                const uint8_t r = static_cast<uint8_t>(i - 1);           // Start is row 0
                snprintf(g_cfgBuf[i], sizeof(g_cfgBuf[0]), "%s",
                         colorName(static_cast<Color>(theme::customPick(picks, r))));
                f.redraw(i, t, tl);
            }
        } else if (cf.kind == CK_COLOUR) {
            const bool hard = theme::hardOnBlue(static_cast<uint8_t>(colorByName(g_cfgBuf[field], Color::Grey)));
            const char* note = hard ? Form::pick(t, "Hard to read on a C64's blue screen.",
                                                 "Hard to read on a C64's blue screen: fine on black and on ANSI.")
                                    : Form::pick(t, cf.note, cf.wideNote);
            // The note the row shows when the focus comes back to it. The
            // owner is kept const so nothing else here writes through it;
            // this form is the owner's own (checked above).
            const_cast<Session*>(g_cfgOwner)->fields[field].note = note;
            f.status(note, hard ? Color::Warn : Color::Dim, t, tl);
        }
        return;
    }
    if (!g_cfgPage || g_cfgPage->fields != kBoard || g_subComp) return;
    int zone = -1, str = -1;
    for (uint8_t i = 0; i < g_cfgPage->count && i < Form::kMaxFields; ++i) {
        if (g_cfgPage->fields[i].kind == CK_ZONE)    zone = i;
        if (!strcmp(g_cfgPage->fields[i].key, "tz")) str  = i;
    }
    if (zone < 0 || str < 0) return;
    if (field == zone) {
        const char* posix = tzones::posixFor(g_cfgBuf[zone]);
        if (!posix) return;                                  // Custom
        snprintf(g_cfgBuf[str], sizeof(g_cfgBuf[0]), "%s", posix);
        f.redraw(static_cast<uint8_t>(str), t, tl);
    } else if (field == str) {
        if (!strcmp(g_cfgBuf[zone], tzones::kCustom)) return;
        snprintf(g_cfgBuf[zone], sizeof(g_cfgBuf[0]), "%s", tzones::kCustom);
        f.redraw(static_cast<uint8_t>(zone), t, tl);
    }
}

// ===========================================================================
// CONFIG sats (1.2.0, internal/tty-ux-sats-2026-09-27.md section 1): the
// satellites, a button each, and what each sends here. The values are the
// link's (its pairings file), not system.cfg's, so the page is built from
// linkp:: at open and a satellite's page saves through linkp::setSat.
//
// No static RAM of its own beyond a few bytes: the page is built into the
// plugin page's tables (g_cfgPlugin, g_cfgKeys, with the labels in g_cfgSum),
// which no plugin page is using while it is open, and a satellite's page
// edits in g_cfgBuf, since the page under it is built again on the way back
// (it has nothing a sysop types into).
//
// Buttons that leave end CONFIG: Pair a satellite runs LINK PAIR, which asks
// on the sysop's own screen; Share and Unpair ask "(y/N)" there first
// (linkp::ask), because an Enter walking the page to Save lands on them
// (code review). Default camera opens CONFIG photos, and a camera sat's
// Camera settings CONFIG camsat, in its place.
// ===========================================================================
enum : uint8_t { SA_NONE = 0, SA_PAIR, SA_CAMERAS, SA_CAMSAT, SA_LINK, SA_SHARE, SA_UNPAIR };
bool    g_satsPage = false;                 // the page on screen is CONFIG sats
int8_t  g_satPeer  = -1;                    // the satellite whose page is open, -1 none
uint8_t g_satAct[Form::kMaxFields] = {};    // SA_* for each button on the page on screen
uint8_t g_satRow[Form::kMaxFields] = {};    // CONFIG sats: the pairing behind each row

constexpr char kCamNos[] = "auto|2|3|4|5|6|7|8|9";

// satState: a satellite's word, from the camera list when it is one.
const char* satStateWord(uint8_t peer, bool up, bool wide) {
    for (uint8_t i = 0; i < photos::cameras(); ++i) {
        const photos::Camera* c = photos::camera(i);
        if (!c || c->pairing != static_cast<int8_t>(peer)) continue;
        photos::CamFacts f;
        if (c->facts && c->facts(c->ctx, f)) {
            if (f.state == photos::CST_ASLEEP) return "asleep";
            if (f.state == photos::CST_BUSY) return "busy";
        }
        break;
    }
    return up ? "awake" : (wide ? "not answering" : "no answer");
}

// satNumber: the camera number a pairing has on this board, 0 none.
uint8_t satNumber(uint8_t peer) {
    for (uint8_t i = 0; i < photos::cameras(); ++i) {
        const photos::Camera* c = photos::camera(i);
        if (c && c->pairing == static_cast<int8_t>(peer)) return photos::numberOf(c);
    }
    return 0;
}

// buildSats: the page, into the plugin page's tables.
uint8_t buildSats(const Term& term) {
    const bool wide = term.cols() >= 60;
    uint8_t n = 0;
    auto row = [&](const char* key, const char* label, uint8_t kind, uint8_t act) {
        if (n >= Form::kMaxFields) return;
        snprintf(g_cfgKeys[n], sizeof(g_cfgKeys[0]), "%s", key);
        snprintf(g_cfgSum[n], sizeof(g_cfgSum[0]), "%s", label);
        g_cfgPlugin[n] = CfgField{ g_cfgKeys[n], g_cfgSum[n], kind, 0, 0, 0 };
        g_satAct[n] = act;
        g_cfgBuf[n][0] = '\0';
        ++n;
    };
    // On the wire with Wi-Fi not joined (1.2.0; from 1.2.1 Wi-Fi joins
    // beside the wire, so only when it could not): the link cannot reach a
    // sat, so the page says so first.
    if (linkp::onWire()) {
        row("wire", wide ? "Satellite link" : "Link", CK_INFO, SA_NONE);
        snprintf(g_cfgBuf[n - 1], sizeof(g_cfgBuf[0]), "%s", wide ? satwords::kOnWireShort : satwords::kOnWireRow);
    }
    if (!linkp::engine()) {
        row("link", wide ? "Satellite link" : "Link", CK_ACT, SA_LINK);
        snprintf(g_cfgBuf[n - 1], sizeof(g_cfgBuf[0]), "%s", wide ? "off: CONFIG link turns it on" : "off: CONFIG link");
    } else {
        for (uint8_t p = 0; p < ulink::Engine::kPeers; ++p) {
            linkp::SatInfo li;
            if (!linkp::satInfo(p, li)) continue;
            char key[8], label[24];
            snprintf(key, sizeof(key), "sat%u", p + 1u);
            const uint8_t no = satNumber(p);
            if (no) snprintf(label, sizeof(label), "Camera %u", no);
            else    snprintf(label, sizeof(label), "%s %u", li.kind == ulink::KIND_DOORBOX ? "Door" : "Sat", p + 1u);
            row(key, label, CK_SAT, SA_NONE);
            g_satRow[n - 1] = p;
            char share[24] = "not shared";
            if (li.boards > 1) snprintf(share, sizeof(share), li.owned == 1 ? "shared by %u, owner" : "shared by %u", li.boards);
            if (wide)
                snprintf(g_cfgBuf[n - 1], sizeof(g_cfgBuf[0]), "%-16.16s  %-13s  %s", li.name,
                         satStateWord(p, li.up, true), share);
            else
                snprintf(g_cfgBuf[n - 1], sizeof(g_cfgBuf[0]), "%-12.12s %s", li.name, satStateWord(p, li.up, false));
        }
        row("pair", wide ? "Pair a satellite" : "Pair new", CK_ACT, SA_PAIR);
        snprintf(g_cfgBuf[n - 1], sizeof(g_cfgBuf[0]), "%s", wide ? "Open pairing for 2 minutes (LINK PAIR)" : "LINK PAIR, 2 minutes");
    }
    // The camera sats' plugin, while it is off: it is switched on on its
    // own page, which the list does not show (code review of 1.2.0's naming:
    // hiding it hid the switch).
    const uint8_t cs = plugins::indexOf("camsat");
    if (cs != 0xFF && !plugins::running(cs)) {
        row("camsat", wide ? "Camera sats" : "Camera sats", CK_ACT, SA_CAMSAT);
        snprintf(g_cfgBuf[n - 1], sizeof(g_cfgBuf[0]), "%s", wide ? "off: Enter turns camera sats on (CONFIG camsat)" : "off: turn them on");
    }
    row("photos", wide ? "Default camera" : "Default", CK_ACT, SA_CAMERAS);
    snprintf(g_cfgBuf[n - 1], sizeof(g_cfgBuf[0]), "%s%s", syscfg::get().camera[0] ? syscfg::get().camera : "built-in",
             wide ? " (CONFIG photos)" : "");
    if (linkp::engine()) {
        row("chan", wide ? "Wi-Fi channel" : "Channel", CK_INFO, SA_NONE);
        snprintf(g_cfgBuf[n - 1], sizeof(g_cfgBuf[0]), wide ? "%u, the router's. A shared satellite needs one channel."
                                                             : "%u, the router's", linkp::channel());
    }
    for (uint8_t i = 0; i < n; ++i) g_cfgWas[i] = bbsu::hash(g_cfgBuf[i]);
    g_cfgPluginPage = { "sats", "SATELLITES", "", g_cfgPlugin, n };
    return n;
}

}  // namespace

bool Bbs::configSatsName(const char* arg) {
    return !strcasecmp(arg, "sats") || !strcasecmp(arg, "satellites") || !strcasecmp(arg, "sat") ||
           !strncasecmp(arg, "sat ", 4);
}

// configSatsOpen: CONFIG sats, with the focus on row focus.
void Bbs::configSatsOpen(Session& s, uint8_t focus, uint32_t now) {
    g_cfgSection[0] = '\0';
    g_satsPage = true;
    g_satPeer  = -1;
    const uint8_t n = buildSats(s.term);
    g_cfgPage = &g_cfgPluginPage;
    configOpenPage(s, focus < n ? focus : 0, now);
    bool anySat = false;
    for (uint8_t i = 0; i < n; ++i) anySat = anySat || g_cfgPlugin[i].kind == CK_SAT;
    if (linkp::onWire())
        s.form.status(Form::pick(s.term, satwords::kOnWireShort, satwords::kOnWire), Color::Yellow, s.term, s.tl);
    else if (linkp::engine() && !anySat)
        s.form.status(Form::pick(s.term, "None yet. Enter opens pairing.", "No satellite yet. Enter on Pair opens pairing."),
                      Color::Grey, s.term, s.tl);
}

// configSatLeave: out of CONFIG and on to a LINK command, which asks what it
// needs on the sysop's own screen.
void Bbs::configSatLeave(Session& s, const char* cmd, uint32_t now) {
    configRelease(s);
    s.form.after(s.term, s.tl);
    s.formKind = FormKind::None;
    s.st = SState::Shell;
    runCommand(s, cmd, now);
}

// configSatsButton: a button on CONFIG sats, or on a satellite's page.
void Bbs::configSatsButton(Session& s, uint8_t field, uint32_t now) {
    if (field >= Form::kMaxFields) return;
    switch (g_satAct[field]) {
        case SA_PAIR:    configSatLeave(s, "LINK PAIR", now); return;
        case SA_CAMERAS: cmdConfig(s, "photos", now); return;
        case SA_CAMSAT:  cmdConfig(s, "camsat", now); return;
        case SA_LINK:    cmdConfig(s, "link", now); return;
        case SA_SHARE:
        case SA_UNPAIR: {
            const uint8_t peer = static_cast<uint8_t>(g_satPeer);
            const uint8_t what = g_satAct[field] == SA_SHARE ? linkp::ASK_SHARE : linkp::ASK_UNPAIR;
            configRelease(s);
            s.form.after(s.term, s.tl);
            s.formKind = FormKind::None;
            s.st = SState::Shell;
            s.term.nl(s.tl);
            if (!linkp::ask(*this, s, peer, what)) prompt(s);
            return;
        }
        default: break;
    }
    if (g_satPeer < 0 && g_cfgPage && field < g_cfgPage->count && g_cfgPage->fields[field].kind == CK_SAT)
        configSatOpen(s, field, now);
}

// configSatOpen: one satellite's page. Name, camera number and what it sends
// here are this board's to set; the rest is read only.
void Bbs::configSatOpen(Session& s, uint8_t field, uint32_t now) {
    const uint8_t peer = g_satRow[field];
    linkp::SatInfo li;
    if (!linkp::satInfo(peer, li)) { s.form.fail(field, "That satellite has gone", s.term, s.tl); return; }
    g_satPeer  = static_cast<int8_t>(peer);
    g_subField = field;
    const bool wide = s.term.cols() >= 60;
    for (uint8_t i = 0; i < Form::kMaxFields; ++i) { g_cfgBuf[i][0] = '\0'; g_satAct[i] = SA_NONE; }
    snprintf(g_cfgBuf[0], sizeof(g_cfgBuf[0]), "%s", li.name);
    if (li.camno) snprintf(g_cfgBuf[1], sizeof(g_cfgBuf[0]), "%u", li.camno);
    else          snprintf(g_cfgBuf[1], sizeof(g_cfgBuf[0]), "auto");
    snprintf(g_cfgBuf[2], sizeof(g_cfgBuf[0]), "%s", (li.recv & linkfam::RECV_TIMELAPSE) ? "yes" : "no");
    snprintf(g_cfgBuf[3], sizeof(g_cfgBuf[0]), "%s", (li.recv & linkfam::RECV_MOTION) ? "yes" : "no");
    for (uint8_t i = 0; i < 4; ++i) g_cfgWas[i] = bbsu::hash(g_cfgBuf[i]);
    uint8_t n = 0;
    addField(s, n, Form::pick(s.term, "Name", "Satellite name"), g_cfgBuf[0], 16, FF_REQUIRED, nullptr);
    s.fields[n - 1].note = Form::pick(s.term, "One word. SNAPSHOT garden takes one.",
                                      "One word: what SNAPSHOT, SATS and CAMERA call it.");
    addField(s, n, Form::pick(s.term, "Camera no", "Camera number"), g_cfgBuf[1], 4, FF_CYCLE, kCamNos);
    s.fields[n - 1].note = Form::pick(s.term, "auto: the lowest free. 1 is built in.",
                                      "auto takes the lowest free number. 1 is the board's own camera.");
    addField(s, n, Form::pick(s.term, "Timelapse", "Receive timelapse"), g_cfgBuf[2], 3, FF_CYCLE, kYesNo);
    s.fields[n - 1].note = Form::pick(s.term, "Snapshots always come here.",
                                      "Yes: its timelapse pictures come here too. Snapshots always come here.");
    addField(s, n, Form::pick(s.term, "Motion", "Receive motion"), g_cfgBuf[3], 3, FF_CYCLE, kYesNo);
    s.fields[n - 1].note = Form::pick(s.term, "Yes: motion pictures come here too.",
                                      "Yes: its motion pictures come here too. Snapshots always come here.");
    // Read only, from here on: what the board knows of it.
    uint8_t b = 4;
    auto info = [&](const char* label, const char* wideLabel) {
        if (b >= Form::kMaxFields || n >= Form::kMaxFields) return;
        addField(s, n, Form::pick(s.term, label, wideLabel), g_cfgBuf[b], 0, FF_READONLY, nullptr);
        ++b;
    };
    snprintf(g_cfgBuf[b], sizeof(g_cfgBuf[0]), "%s", ulink::kindName(li.kind));
    info("Type", "Type");
    snprintf(g_cfgBuf[b], sizeof(g_cfgBuf[0]), "%s", satStateWord(peer, li.up, wide));
    info("Status", "Status");
    const char* rate = li.slow ? "1 Mbps" : "24 Mbps";
    if (!li.up)    snprintf(g_cfgBuf[b], sizeof(g_cfgBuf[0]), "not heard");
    else if (wide) snprintf(g_cfgBuf[b], sizeof(g_cfgBuf[0]), "%d dBm here, %d there, %s", li.rssi, li.farRssi, rate);
    else           snprintf(g_cfgBuf[b], sizeof(g_cfgBuf[0]), "%d dBm, %s", li.rssi, rate);
    info("Signal", "Signal");
    snprintf(g_cfgBuf[b], sizeof(g_cfgBuf[0]), "%s", li.owned == 0 ? li.owner : "this board");
    info("Owner", "Owner");
    for (uint8_t k = 0; k < li.nothers && b < Form::kMaxFields - 3; ++k) {
        char l40[12], l80[24];
        snprintf(l40, sizeof(l40), "Also on %u", k + 1u);
        snprintf(l80, sizeof(l80), "Also paired with %u", k + 1u);
        const ulink::SharedBoard& o = li.others[k];
        snprintf(g_cfgBuf[b], sizeof(g_cfgBuf[0]), "%-13.13s %s%s", o.name, (o.flags & ulink::SB_OWNER) ? "owner, " : "",
                 (o.flags & ulink::SB_HEARD) ? "heard" : "not heard");
        // The label is copied: the form keeps a pointer, and these are on the stack.
        snprintf(g_cfgSum[k], sizeof(g_cfgSum[0]), "%s", wide ? l80 : l40);
        addField(s, n, g_cfgSum[k], g_cfgBuf[b], 0, FF_READONLY, nullptr);
        ++b;
    }
    auto button = [&](const char* label, const char* wideLabel, const char* text, const char* wideText, uint8_t act) {
        if (b >= Form::kMaxFields || n >= Form::kMaxFields) return;
        snprintf(g_cfgBuf[b], sizeof(g_cfgBuf[0]), "%s", wide ? wideText : text);
        g_satAct[n] = act;
        addField(s, n, Form::pick(s.term, label, wideLabel), g_cfgBuf[b], 0, FF_ACTION, nullptr);
        ++b;
    };
    // A camera sat's camera settings (CONFIG camsat, reached here since
    // 1.2.0's naming: "CONFIG sat <name>" is one device). They are the
    // camsat plugin's, so every camera sat this board owns runs them; a sat
    // another board owns runs its owner's.
    const uint8_t cs = plugins::indexOf("camsat");
    if (li.kind == ulink::KIND_CAMSAT && cs != 0xFF) {
        const bool on = plugins::running(cs);
        button("Camera", "Camera settings", on ? "size, sleep, timelapse" : "off: turn them on",
               !on ? "off: Enter turns camera sats on (CONFIG camsat)"
                   : li.owned == 0 ? "Its owner's are the ones it runs (CONFIG camsat)"
                                   : "Size, sleep, timelapse, motion: all camera sats here", SA_CAMSAT);
    }
    if (li.owned != 0 && li.boards < ulink::Engine::kHosts)
        button("Share", "Share with a board", "LINK SHARE, 2 minutes", "Open its pairing to one more board (LINK SHARE)", SA_SHARE);
    button("Unpair", "Unpair from here", "forget it here", "Forget this satellite on this board (LINK FORGET)", SA_UNPAIR);
    char title[40];
    const uint8_t no = satNumber(peer);
    if (no) snprintf(title, sizeof(title), "CAMERA %u: %s", no, li.name);
    else    snprintf(title, sizeof(title), "SATELLITE %u: %s", peer + 1u, li.name);
    for (char* p = title; *p; ++p) *p = static_cast<char>(toupper(static_cast<unsigned char>(*p)));
    s.ed        = LineEditor();
    s.formKind  = FormKind::ConfigArea;
    s.st        = SState::Form;
    s.lastInput = now;
    s.form.begin(title, s.fields, n, s.term, s.tl);
}

// configSatSave: the satellite's page, through the link.
bool Bbs::configSatSave(Session& s, char* err, size_t errLen) {
    if (g_satPeer < 0) { snprintf(err, errLen, "nothing to save"); return false; }
    bool changed = false;
    for (uint8_t i = 0; i < 4; ++i) changed = changed || bbsu::hash(g_cfgBuf[i]) != g_cfgWas[i];
    if (!changed) { snprintf(err, errLen, "Nothing changed"); return true; }
    if (!inChoices(kCamNos, g_cfgBuf[1])) { s.form.fail(1, "Not one of the choices", s.term, s.tl); return false; }
    if (!inChoices(kYesNo, g_cfgBuf[2])) { s.form.fail(2, "Not one of the choices", s.term, s.tl); return false; }
    if (!inChoices(kYesNo, g_cfgBuf[3])) { s.form.fail(3, "Not one of the choices", s.term, s.tl); return false; }
    const uint8_t camno = !strcmp(g_cfgBuf[1], "auto") ? 0 : static_cast<uint8_t>(atoi(g_cfgBuf[1]));
    const uint8_t recv = static_cast<uint8_t>((yesWord(g_cfgBuf[2]) ? linkfam::RECV_TIMELAPSE : 0) |
                                              (yesWord(g_cfgBuf[3]) ? linkfam::RECV_MOTION : 0));
    char why[48];
    if (!linkp::setSat(static_cast<uint8_t>(g_satPeer), g_cfgBuf[0], camno, recv, why, sizeof(why))) {
        const uint8_t row = strstr(why, "amera") || strstr(why, "auto") ? 1 : 0;
        s.form.fail(row, why, s.term, s.tl);
        return false;
    }
    plat::log("bbs: %s set satellite %d: %s, camera %s, receives %s%s", s.user, g_satPeer + 1, g_cfgBuf[0], g_cfgBuf[1],
              (recv & linkfam::RECV_TIMELAPSE) ? "timelapse " : "", (recv & linkfam::RECV_MOTION) ? "motion" : "");
    linkp::SatInfo li;
    const bool up = linkp::satInfo(static_cast<uint8_t>(g_satPeer), li) && li.up;
    snprintf(err, errLen, "%s", up ? "Saved and live" : Form::pick(s.term, "Saved. It gets it when awake.",
                                                                     "Saved. It gets what it sends here when it is awake."));
    return true;
}

// configSatBack: back to CONFIG sats, on the row the satellite was.
void Bbs::configSatBack(Session& s, Color c, const char* msg, uint32_t now) {
    const uint8_t field = g_subField;
    g_satPeer = -1;
    if (!claims::holds(claims::Res::Config, s.id)) {
        configRelease(s);
        formDone(s, c, msg);
        return;
    }
    configSatsOpen(s, field, now);
    s.form.status(msg, c, s.term, s.tl);
}

bool Bbs::configSatSub() const { return g_satPeer >= 0; }
bool Bbs::configSatsOn() const { return g_satsPage; }

namespace {

} // namespace

// ---------------------------------------------------------------------------
// configRelease: give the settings editor back. Called when the form ends
// and whenever a session closes, so a dropped line cannot lock CONFIG out.
// ---------------------------------------------------------------------------
void Bbs::configRelease(const Session& s) {
    if (claims::holds(claims::Res::Config, s.id)) {
        claims::release(claims::Res::Config, s.id);
        g_cfgOwner = nullptr;
        g_cfgPage  = nullptr;
        // The nesting goes with it. A line dropped two levels in is still
        // one dropped line, and leaving g_subComp set would have the next
        // sysop's first Save write somebody else's half-edited area.
        g_subComp  = nullptr;
        g_subKey[0]  = '\0';
        g_subOrig[0] = '\0';
        g_listKey[0] = '\0';
        g_satsPage   = false;
        g_satPeer    = -1;
    }
}

// ---------------------------------------------------------------------------
// rowConfig: what CONFIG on its own shows, a row at a time (ListKind::Config).
//
// A paged list since 1.3.0. It was printed in one go, and at 40 columns the
// core pages, sixteen plugins, the key and the footer are more rows than a
// C64 or a 24 row terminal has, so the title and the first pages had gone
// off the top before anybody could read them.
// ---------------------------------------------------------------------------
bool Bbs::rowConfig(Session& s) {
    char buf[64], fit[64];
    // What is left of a cell after the name column, cut at a word so a
    // narrow cell gets a shorter line rather than a wrapped one. The
    // descriptions were written at 80 and "board" and "forums" wrapped on a
    // C64 (found capturing the setup guide's screens, website 0.16.0).
    auto clip = [&](const char* text, int room) {
        size_t r   = room > 0 ? static_cast<size_t>(room) : 0;
        size_t len = strlen(text);
        if (r >= sizeof(fit)) r = sizeof(fit) - 1;
        if (len > r) {
            len = r;
            while (len && text[len] != ' ') --len;       // back to a word break
            while (len && (text[len - 1] == ',' || text[len - 1] == ' ')) --len;
        }
        memcpy(fit, text, len);
        fit[len] = '\0';
        return fit;
    };
    // The core pages and CONFIG sats (1.2.0, built from the link rather than
    // kPages: there while the link is compiled in, which it always is). One
    // column in, so the names sit under the bar's title the way every other
    // list's rows do.
    const uint8_t nCore = static_cast<uint8_t>(kPageCount + 1);
    auto core = [&](uint8_t i, uint8_t& col, int w) {
        const uint8_t at = col;
        const bool sats = i >= kPageCount;
        snprintf(buf, sizeof(buf), " %-10.10s", sats ? "sats" : kPages[i].name);
        rowSeg(s, Color::Yellow, buf, col);
        rowSeg(s, Color::Grey,
               clip(sats ? "the sats; CONFIG sat <name> opens one" : kPages[i].what, w - (col - at)), col);
    };
    // The plugins. The camera sats' settings are reached from each one's
    // page (CONFIG sat <name>, 1.2.0's naming); CONFIG camsat still opens
    // them, unlisted, like CONFIG cameras and CONFIG wifi. Listed while it
    // is off, because its page is where it is switched on.
    uint8_t plug[32];
    uint8_t nPlug = 0;
    for (uint8_t i = 0; i < plugins::count() && nPlug < sizeof(plug); ++i) {
        if (!strcmp(plugins::at(i)->info.name, "camsat") && plugins::running(i)) continue;
        plug[nPlug++] = i;
    }
    auto plugin = [&](uint8_t i, uint8_t& col, int w) {
        const uint8_t at = col;
        // Three states, not two, and the third is the one a sysop most
        // needs: enabled in the file but NOT running means this board
        // cannot run it (a PF_SD plugin with no card is the usual case).
        // Shown as "off" it would teach the wrong thing entirely - that
        // switching it on is all that is wanted.
        //
        // The mark goes in the space the name column already had in front
        // of it, so no row gets wider and the 40 column clip is untouched.
        // A character rather than colour alone, because plain ASCII has
        // neither colour nor reverse video: the same reason numbers work
        // beside cursor keys everywhere here.
        const bool on  = plugins::enabled(i);
        const bool run = plugins::running(i);
        const char mark = run ? ' ' : (on ? '!' : '-');
        snprintf(buf, sizeof(buf), "%c%-10.10s", mark, plugins::at(i)->info.name);
        rowSeg(s, run ? Color::Yellow : Color::DarkGrey, buf, col);
        char what[40];
        snprintf(what, sizeof(what), "plugin: %.24s", plugins::at(i)->info.title);
        rowSeg(s, Color::Grey, clip(what, w - (col - at)), col);
    };
    // Two columns from 80 (1.3.0, the themes spec's section 7): the core
    // pages down the left and the plugins down the right, each cell 40 wide,
    // so the whole list is one screen on a WROOM with every plugin compiled
    // in. It was 26 rows, past a 24 row terminal, once the theme page joined.
    // At 40 it stays one column, as it always was.
    const uint8_t w    = rowWidth(s);
    const bool    two  = w >= 79;
    const uint8_t rows = !two ? static_cast<uint8_t>(nCore + nPlug) : nCore > nPlug ? nCore : nPlug;
    uint8_t row = s.listIdx++;
    if (!row) { rowTitle(s, "Settings", "CONFIG page"); return true; }
    --row;
    if (row < rows) {
        uint8_t col = 0;
        if (!two) {
            if (row < nCore) core(row, col, w);
            else             plugin(plug[row - nCore], col, w);
            rowEnd(s, col);
            return true;
        }
        if (row < nCore) core(row, col, 39);
        if (row < nPlug) {
            char pad[41];
            const uint8_t n = col < 40 ? static_cast<uint8_t>(40 - col) : 0;
            memset(pad, ' ', n);
            pad[n] = '\0';
            if (n) rowSeg(s, Color::Grey, pad, col);
            plugin(plug[row], col, w - 40);
        }
        rowEnd(s, col);
        return true;
    }
    row = static_cast<uint8_t>(row - rows);
    // At 40 the list is one column and every row counts on a 25 row C64:
    // the key and the footer say where it ends (spec section 7).
    if (!two)      ++row;
    else if (!row) { rowRule(s); return true; }
    // Only when there is something to explain: a board with everything
    // running should not carry a key to marks nobody can see.
    bool anyOff = false, anyStuck = false;
    for (uint8_t i = 0; i < plugins::count(); ++i) {
        if (plugins::running(i)) continue;
        if (plugins::enabled(i)) anyStuck = true; else anyOff = true;
    }
    if (!anyOff && !anyStuck) ++row;                 // no key: straight to the footer
    if (row == 1) {
        // Each form has a short one for a narrow terminal. The long pair
        // together is 51 characters, which wraps on a C64 and leaves the
        // tail of the key sitting under the list on its own line: the one
        // row on this page whose whole job is to explain the others is the
        // worst row to let wrap. The rows above it already clip at a word
        // because `board` and `forums` wrapped at 40 (website 0.16.0).
        // Each is gated on its OWN length rather than on one threshold for
        // the page, so a 40 column sysop keeps the longer wording wherever
        // it fits: the pair is 51 and needs the short form, but "! on, but
        // this board cannot run it" is 34 and does not.
        const char* key = anyOff && anyStuck
                              ? (w >= 51 ? "- switched off   ! on, but this board cannot run it"
                                         : "- off   ! cannot run here")
                        : anyOff ? "- switched off"
                                 : (w >= 34 ? "! on, but this board cannot run it"
                                            : "! on, cannot run here");
        rowText(s, Color::DarkGrey, key);
        return true;
    }
    if (row == 2) {
        rowText(s, Color::DarkGrey, "F1 saves a page, left arrow leaves it");
        // The last row: a page that ends exactly here goes to the prompt,
        // not to a [More] with nothing after it.
        s.nonstop = true;
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// cmdPortmap: what the board asked the router for and what it got (1.2.2).
//
// CONFIG network's "Mapped" row is the one-line answer; this is the page
// that says WHICH failure, because the three common ones want three
// different things of a sysop: a router with the feature switched off wants
// a menu, a router that answers nothing may have no such menu at all, and a
// router whose own outside address belongs to the carrier cannot be helped
// by any amount of forwarding. The third is the one a sysop would otherwise
// spend an evening on.
//
// It says "mapped", never "reachable". The router granting a mapping proves
// it did as it was asked; whether a packet from outside arrives needs
// somebody outside to try, and nothing on the board can be that somebody.
// ---------------------------------------------------------------------------
void Bbs::cmdPortmap(Session& s, const char* arg) {
    while (*arg == ' ') ++arg;
    if (ieq(arg, "now")) {
        portmap::askNow();
        say(s.term, s.tl, Color::LightGreen, "Asking your router now.");
        prompt(s);
        return;
    }
    const portmap::Status st = portmap::status();
    const uint8_t w    = rowWidth(s);
    const bool    wide = w >= 60;
    char buf[48], num[16], addr[16];
    // statRow never truncates, so a note longer than the row's spare room
    // wraps it and leaves the reverse attribute hanging. The label column is
    // 13 and the value column 9, so a 39 column row has 16 characters left:
    // every note below is either inside that or given a short form, and the
    // ones with nothing short enough to say are dropped (a nullptr).
    auto note = [&](const char* longer, const char* shorter) {
        return wide ? longer : shorter;
    };
    // A row whose value can be longer than the nine column value field has
    // to choose its note against the room actually left, because statRow
    // pads to nine and never cuts: the comment above did the arithmetic with
    // 9, and an outside address is up to 15. A three-octet carrier address
    // such as 100.108.201.133 put a 40 column row at 43 columns and a 61
    // column row at 64, wrapping the one row this page exists for.
    auto fitNote = [&](const char* value, const char* longer,
                       const char* shorter) -> const char* {
        const size_t vw   = strlen(value);
        const size_t used = 13u + (vw > 9u ? vw : 9u) + 1u;
        if (used + strlen(longer) <= w) return longer;
        if (shorter && used + strlen(shorter) <= w) return shorter;
        return nullptr;
    };

    rowTitle(s, "Port map");
    statRow(s, "Setting", st.on ? "on" : "off", st.on ? Color::LightGreen : Color::Grey,
            st.on ? nullptr : note("CONFIG network turns it on", "CONFIG network"));
    if (st.on) {
        // "none" rather than "neither" since UPnP joined the probe
        // (1.2.2-portmap.3): there are three to say no to now, and the
        // note names them.
        const char* who = st.asking                        ? "asking"
                        : st.proto == portmap::Proto::Pcp  ? "PCP"
                        : st.proto == portmap::Proto::Pmp  ? "NAT-PMP"
                        : st.proto == portmap::Proto::Upnp ? "UPnP"
                        : st.proto == portmap::Proto::None ? "none"
                                                           : "not asked";
        statRow(s, "Router", who,
                st.proto == portmap::Proto::None ? Color::Yellow : Color::LightGreen,
                st.proto == portmap::Proto::None
                    ? note("no UPnP, PCP or NAT-PMP", nullptr) : nullptr);
        // The outside address, and the one judgement that matters about it.
        // A private address here means a carrier NAT or a second router,
        // and the mapping is correct and worthless.
        portmap::addrText(st.external, addr, sizeof(addr));
        statRow(s, "Outside", addr, st.external ? (st.carrier ? Color::LightRed : Color::LightGreen)
                                                : Color::Grey,
                !st.external ? nullptr
                : st.carrier ? fitNote(addr, "NOT on the internet: your carrier's", "carrier's")
                             : fitNote(addr, "on the internet", "public"));
        // A lapsed grant (1.3.0) is shown too, in yellow: announce goes on
        // publishing it (portmap::publishPort), and a sysop reading "ran
        // out" above deserves to know which number the directory still has.
        if (st.port) {
            snprintf(num, sizeof(num), "%u", static_cast<unsigned>(st.port));
            statRow(s, "Telnet", num, Color::LightGreen, note("forwarded to this board", "forwarded"));
        } else if (st.lastPort) {
            snprintf(num, sizeof(num), "%u", static_cast<unsigned>(st.lastPort));
            statRow(s, "Telnet", num, Color::Yellow, note("last granted; announce keeps it", "last granted"));
        }
        if (st.sshPort) {
            snprintf(num, sizeof(num), "%u", static_cast<unsigned>(st.sshPort));
            statRow(s, "SSH", num, Color::LightGreen, note("forwarded to this board", "forwarded"));
        } else if (st.lastSshPort) {
            snprintf(num, sizeof(num), "%u", static_cast<unsigned>(st.lastSshPort));
            statRow(s, "SSH", num, Color::Yellow, note("last granted; announce keeps it", "last granted"));
        }
        if (st.held) {
            // A UPnP router that would only make a mapping with no expiry
            // (IGD error 725) gave no lease, so there is no figure to
            // print: "0h00m" over a working mapping is the
            // confidently-wrong class PORTMAP exists to avoid. It is still
            // re-asserted hourly, which is also the only way this board
            // notices such a router rebooting.
            if (st.permanent) {
                // "until off" and not "re-asked hourly": the hourly
                // re-assert is how a router's reboot is noticed, but what
                // a sysop needs to know about a mapping with no expiry is
                // that it stays in the router until this setting is
                // switched off while the board is running (portmap.h's
                // Leases note, and COMMANDS.md).
                statRow(s, "Lease", "none", Color::LightGreen,
                        note("never expires; off gives it back", "until off"));
            } else {
                snprintf(num, sizeof(num), "%luh%02lum",
                         static_cast<unsigned long>(st.leftSecs / 3600u),
                         static_cast<unsigned long>((st.leftSecs % 3600u) / 60u));
                statRow(s, "Lease", num, Color::LightGreen,
                        note("renewed at half of it", "renewed at half"));
            }
        }
        if (st.asOf) {
            clk::fmtEpoch(buf, sizeof(buf), "%H:%M", st.asOf);
            // "Answered", not "asked": the stamp moves when the router
            // replies, so a router that has gone deaf leaves it where it
            // was, which is what an "as of" should do.
            statRow(s, "Answered", buf, Color::Grey, note("nothing has tested it since", nullptr));
        }
        snprintf(num, sizeof(num), "%u", static_cast<unsigned>(st.asked));
        snprintf(buf, sizeof(buf), wide ? "%u got nowhere" : "%u failed",
                 static_cast<unsigned>(st.failed));
        statRow(s, "Asked", num, Color::Grey, buf);
    }
    rowRule(s);
    // The reason, then what to do about it, each wrapped to this caller's
    // width rather than cut: the whole value of this page over the one-line
    // surfaces is the words, so nothing here is shortened to fit 40 columns.
    auto sentence = [&](Color c, const char* text) {
        if (!text || !*text) return;
        char row[136] = "";              // wrap leaves it alone for empty text
        s.term.color(s.tl, c);
        for (const char* q = wrap(text, row, sizeof(row), w); ; q = wrap(q, row, sizeof(row), w)) {
            s.term.text(s.tl, row);
            s.term.nl(s.tl);
            if (!q || !*q) break;
        }
    };
    sentence(st.why == portmap::Why::Ok   ? Color::LightGreen
           : st.why == portmap::Why::Off  ? Color::Grey
                                          : Color::Yellow, portmap::whyText(st));
    if (st.on) sentence(Color::Grey, portmap::whatToDo(st));
    rowText(s, Color::DarkGrey, "PORTMAP NOW asks your router again");
    prompt(s);
}

// ---------------------------------------------------------------------------
// cmdConfig: CONFIG lists the pages, CONFIG <page> opens one as a form.
// Editing is one page at a time and one sysop at a time; saving writes only
// that page's keys and reloads the running configuration.
// ---------------------------------------------------------------------------
void Bbs::cmdConfig(Session& s, const char* arg, uint32_t now, uint8_t focus) {
    char buf[80];
    while (*arg == ' ') ++arg;
    if (!*arg) { startList(s, ListKind::Config); return; }

    if (claims::held(claims::Res::Config) && !claims::holds(claims::Res::Config, s.id)) {
        snprintf(buf, sizeof(buf), "%.20s is editing the settings.",
                 g_cfgOwner ? g_cfgOwner->user : "Somebody");
        say(s.term, s.tl, Color::LightRed, buf);
        prompt(s);
        return;
    }

    if (configSatsName(arg)) {
        // CONFIG sat <name> (1.2.0): that device's page, the way the sats
        // page's button opens it; Back returns to the list. The name is the
        // one LINK and SATS show, in any case.
        const char* want = !strncasecmp(arg, "sat ", 4) ? arg + 4 : "";
        while (*want == ' ') ++want;
        int row = -1;
        if (*want) {
            if (!linkp::engine()) {
                say(s.term, s.tl, Color::LightRed, "The link is off: CONFIG link.");
                prompt(s);
                return;
            }
            // By name, or by the camera number SNAPSHOT, CAMERA and SATS use.
            const long num = strtol(want, nullptr, 10);
            bool digits = true;
            for (const char* q = want; *q; ++q) digits = digits && *q >= '0' && *q <= '9';
            g_satsPage = true;
            g_satPeer  = -1;
            const uint8_t n = buildSats(s.term);
            for (uint8_t i = 0; i < n && row < 0; ++i) {
                linkp::SatInfo li;
                if (g_cfgPlugin[i].kind != CK_SAT || !linkp::satInfo(g_satRow[i], li)) continue;
                if (digits ? satNumber(g_satRow[i]) == num : !strcasecmp(li.name, want)) row = i;
            }
            g_satsPage = false;
            if (row < 0) {
                snprintf(buf, sizeof(buf), s.term.cols() >= 60 ? "No sat called %.20s. CONFIG sats lists them."
                                                                : "No sat called %.20s.", want);
                say(s.term, s.tl, Color::LightRed, buf);
                prompt(s);
                return;
            }
        }
        claims::take(claims::Res::Config, s.id);
        g_cfgOwner = &s;
        g_subComp  = nullptr;
        g_listKey[0] = '\0';
        if (row < 0) { configSatsOpen(s, focus, now); return; }
        g_cfgSection[0] = '\0';
        g_satsPage = true;
        g_satPeer  = -1;
        buildSats(s.term);
        g_cfgPage = &g_cfgPluginPage;
        configSatOpen(s, static_cast<uint8_t>(row), now);
        // Gone between the look and the open: the list, not a CONFIG held
        // with nothing on the screen.
        if (g_satPeer < 0) configSatsOpen(s, 0, now);
        return;
    }
    g_satsPage = false;
    g_satPeer  = -1;
    const CfgPage* page = pageByName(arg);
    g_cfgSection[0] = '\0';
    if (!page) {                                          // a plugin's own section
        uint8_t pi = plugins::indexOf(arg);
        if (pi == 0xFF) {
            say(s.term, s.tl, Color::LightRed, "No such page. CONFIG lists them.");
            prompt(s);
            return;
        }
        snprintf(g_cfgSection, sizeof(g_cfgSection), "plugin:%.15s", plugins::at(pi)->info.name);
        cfgPluginPage(pi, nullptr);
        page = &g_cfgPluginPage;
    }

    claims::take(claims::Res::Config, s.id);
    g_cfgOwner = &s;
    g_cfgPage  = page;
    g_subComp  = nullptr;                                  // a fresh page is never nested
    g_listKey[0] = '\0';                                   // nor a list
    // The network is one setting in two keys, and the board reads the file's
    // password only alongside the file's network name (main.cpp). With no
    // name in the file, both boxes show what the board is actually on. The
    // port on the same page is its own key and reads the file as usual.
    // The page's values, the Wi-Fi name and the TZ string, in one pass over
    // the file (1.1.2): it was a whole read of system.cfg for every field.
    const uint8_t cnt = static_cast<uint8_t>(page->count < Form::kMaxFields ? page->count : Form::kMaxFields);
    CfgWant want[Form::kMaxFields + 2];
    char ssidv[40] = "", tzv[48] = "";
    for (uint8_t i = 0; i < cnt; ++i) want[i] = { page->fields[i].key, g_cfgBuf[i], sizeof(g_cfgBuf[0]), false };
    uint8_t extra = cnt;
    const bool coreSec = !g_cfgSection[0];
    if (coreSec) {
        want[extra++] = { "wifi_ssid", ssidv, sizeof(ssidv), false };
        want[extra++] = { "tz", tzv, sizeof(tzv), false };
    }
    cfgFileValues(g_cfgSection, want, extra);
    bool wifiInFile = true;
    if (page->fields == kNetwork) wifiInFile = coreSec && want[cnt].found && ssidv[0];
    for (uint8_t i = 0; i < cnt; ++i) {
        const CfgField& f = page->fields[i];
        char* buf2 = g_cfgBuf[i];
        if (f.kind == CK_ZONE) {
            // The zone the TZ string is, by name, or Custom when it is none
            // of the table's: the file's string first, then the running one.
            if (!coreSec || !want[cnt + 1].found) cfgLiveValue("tz", tzv, sizeof(tzv));
            const char* name = tzones::nameFor(tzv);
            snprintf(buf2, sizeof(g_cfgBuf[0]), "%s", name ? name : tzones::kCustom);
            g_cfgWas[i] = bbsu::hash(buf2);
            continue;
        }
        // A core page's read-only row: nothing in system.cfg stands for it,
        // and it is built for this caller's width here rather than in
        // cfgLiveValue, which has no terminal to ask. A plugin's PS_INFO
        // still comes from the plugin's own setting().
        if (f.kind == CK_INFO && coreSec) {
            // Form::wide, not a width of our own: the box this value is
            // drawn into is 56 columns at 80 and 27 below it (Form::boxW),
            // and a value longer than the box scrolls to its TAIL, which on
            // a row nothing can focus shows the end of a sentence and never
            // the start. Asking for the wide form at 60 gave a 60 to 79
            // column terminal 55 characters in a 27 column box, reading
            // "ped, 1h59m left, as of 14:". Every other string on the page
            // flips at 80 because Form::pick uses wide() too, so deriving
            // the threshold from the thing that draws the box is also what
            // keeps the row's value, its label and its note agreeing.
            cfgInfoValue(f.key, buf2, sizeof(g_cfgBuf[0]), Form::wide(s.term));
            g_cfgWas[i] = bbsu::hash(buf2);
            continue;
        }
        // CONFIG theme's and CONFIG colours' rows (1.3.0): the running
        // theme, which the file's line already is once read (an unknown word
        // in the file was kept out of it, and the cycle cannot show one).
        if (coreSec && (f.kind == CK_THEME || f.kind == CK_START || f.kind == CK_COLOUR || f.kind == CK_ACT)) {
            cfgLiveValue(f.key, buf2, sizeof(g_cfgBuf[0]));
            if (f.kind == CK_ACT && Form::wide(s.term)) {
                if (!strcmp(f.key, "theme_colours")) snprintf(buf2, sizeof(g_cfgBuf[0]), "%s",
                                                              "Title, Heading, Body and 11 more, for Custom");
                if (!strcmp(f.key, "theme_preview") || !strcmp(f.key, "theme_show"))
                    snprintf(buf2, sizeof(g_cfgBuf[0]), "%s", "Every colour on one screen, before you save");
            }
            g_cfgWas[i] = bbsu::hash(buf2);
            continue;
        }
        bool inFile = want[i].found;
        if (page->fields == kNetwork && !wifiInFile && isWifiKey(f.key)) inFile = false;
        if (!inFile) {
            if (g_cfgSection[0]) cfgPluginValue(arg, f.key, buf2, sizeof(g_cfgBuf[0]));
            else                 cfgLiveValue(f.key, buf2, sizeof(g_cfgBuf[0]));
        }
        if (f.kind == CK_PASS && *buf2) snprintf(buf2, sizeof(g_cfgBuf[0]), "%s", kMasked);
        // What it was when the page opened, at full width. Truncating this
        // meant any value longer than the truncation always compared
        // different and so was rewritten on every save, touched or not.
        g_cfgWas[i] = bbsu::hash(buf2);
    }
    configOpenPage(s, focus < page->count ? focus : 0, now);
}

// ---------------------------------------------------------------------------
// staffLanding: where an elevation to sysop ends (1.1.0). The prompt, or,
// for the sysop's account answering the login question on a closed board,
// the setup's other half: staffArrival has just said the board is closed
// and how to open it, so after a key to read that, CONFIG board opens on
// the row that does it (Rob: that account "lands back in the setup/CONFIG
// flow"). ESC leaves the page as ever. BYE typed at a prompt is somebody
// who asked for a prompt, and gets one.
// ---------------------------------------------------------------------------
void Bbs::staffLanding(Session& s, uint32_t now, bool atLogin) {
    (void)now;
    if (atLogin && s.level == Access::Sysop && syscfg::get().closed) {
        pauseFor(s, AfterKey::ConfigClosed);
        return;
    }
    prompt(s);
}

// configClosedRow: CONFIG board, the focus on "Stop taking calls".
void Bbs::configClosedRow(Session& s, uint32_t now) {
    cmdConfig(s, "board", now, kClosedRow);
}

// ---------------------------------------------------------------------------
// configOpenPage: draw the page that is already loaded into g_cfgBuf, with
// the focus where the caller left it.
//
// Split out of cmdConfig because a sub-page has to come back to the page it
// was opened from, and that page's edits are still in the buffers. Reading
// the file again would be simpler and would throw away anything typed on
// the parent row above before the button was pressed.
// ---------------------------------------------------------------------------

// cfgNeedsValue: may this row not be left empty? What plain ASCII's "-
// clears" is offered by (FF_REQUIRED). A core row asks the parser, which is
// what a save asks: a hostname or a port of nothing is refused, a board name
// or photos_floor of nothing is not. A plugin's number and pin always need
// one, PS_OPTNUM never, and a text row asks the plugin's own check.
static bool cfgNeedsValue(const CfgField& f) {
    if (!strcmp(f.key, "sysop_password")) return true;       // configSave's own rule
    if (f.kind == CK_PASS || f.kind == CK_OPTNUM) return false;
    if (f.kind != CK_TEXT && f.kind != CK_NUM && f.kind != CK_PIN) return false;
    char why[80];
    if (g_cfgSection[0]) {
        if (f.kind != CK_TEXT) return true;
        const PluginSetting* ps = cfgSetting(f.key);
        return ps && ps->check && !ps->check("", why, sizeof(why), false);
    }
    // Silent hours are one setting in two keys: both are emptied or neither.
    if (!strncmp(f.key, "silent_", 7)) return false;
    const syscfg::KeyVal kv = { f.key, "" };
    const char* bad = syscfg::trial(&kv, 1, why, sizeof(why));
    return bad && !strcmp(bad, f.key);
}

void Bbs::configOpenPage(Session& s, uint8_t focus, uint32_t now) {
    if (!g_cfgPage) return;
    uint8_t n = 0;
    for (uint8_t i = 0; i < g_cfgPage->count && i < Form::kMaxFields; ++i) {
        const CfgField& f = g_cfgPage->fields[i];
        uint8_t flags = FF_NONE;
        const char* choices = nullptr;
        char* buf2 = g_cfgBuf[i];
        if (f.kind == CK_YESNO) { flags |= FF_CYCLE; choices = kYesNo; }
        if (f.kind == CK_LEVEL) { flags |= FF_CYCLE; choices = kLevels; }
        if (f.kind == CK_CYCLE) {
            choices = cfgChoices(f.key);
            if (choices) flags |= FF_CYCLE;
        }
        if (f.kind == CK_ZONE)  { flags |= FF_CYCLE; choices = tzones::kZoneChoices; }
        if (f.kind == CK_THEME) { flags |= FF_CYCLE; choices = kThemeNames; }
        if (f.kind == CK_START) { flags |= FF_CYCLE; choices = kStartNames; }
        if (f.kind == CK_COLOUR){ flags |= FF_CYCLE; choices = kColourNames; }
        // A PS_PAGE button: its text is the plugin's setting() for the key.
        if (f.kind == CK_PAGE)  flags |= FF_ACTION;
        if (f.kind == CK_SAT || f.kind == CK_ACT) flags |= FF_ACTION;
        if (f.kind == CK_PASS)  flags |= FF_MASK;
        // A set password shows as its mask, and the mask is in the buffer:
        // the first key must start a new value rather than add to the stars.
        if (f.kind == CK_PASS && !strcmp(buf2, kMasked)) flags |= FF_REPLACE;
        // Shown so a sysop can see what this plugin is working with, and
        // read-only because something else owns it.
        if (f.kind == CK_INFO)  flags |= FF_READONLY;
        // Only plain ASCII reads it, so only plain ASCII pays for asking.
        if (!s.term.isAnsi() && !s.term.isPet() && cfgNeedsValue(f)) flags |= FF_REQUIRED;
        if (f.kind == CK_SUB) {
            flags |= FF_ACTION;
            const CfgComposite* comp = compositeFor(g_cfgSection, f.key);
            cfgSummary(buf2, comp ? comp->namePart : 1, g_cfgSum[i], sizeof(g_cfgSum[0]));
            buf2 = g_cfgSum[i];                 // the button shows the summary
        }
        uint8_t at = n;
        // The words for this caller's width: the 20 column label and the 78
        // column note at 80, the short ones on a C64 (Form::pick).
        addField(s, n, Form::pick(s.term, f.label, f.wide), buf2,
                 (f.kind == CK_SUB || f.kind == CK_PAGE || f.kind == CK_SAT || f.kind == CK_ACT) ? 0 : f.cap,
                 flags, choices);
        // On the session's own array, as addUserFields does: the Form's
        // pointer is not aimed at it until begin() below.
        const char* note = Form::pick(s.term, f.note, f.wideNote);
        // The sysop row's stars on a board still on the published default
        // are a real password, the one on the install page (1.1.0). Kept as
        // stars, and said: it is not a password somebody chose.
        if (!strcmp(f.key, "sysop_password") && syscfg::get().sysopDefault)
            note = Form::pick(s.term, "The published default: change it now.",
                              "These stars are the published default from the install page. Change it now.");
        // A Custom pick that vanishes on a C64's stock blue screen says so
        // in place of its meaning (spec section 4): not refused, since the
        // sysop may know their callers.
        if (f.kind == CK_COLOUR && theme::hardOnBlue(static_cast<uint8_t>(colorByName(buf2, Color::Grey))))
            note = Form::pick(s.term, "Hard to read on a C64's blue screen.",
                              "Hard to read on a C64's blue screen: fine on black and on ANSI.");
        if (note && at < n) s.fields[at].note = note;
    }
    // Titles in capitals on every page. A plugin's page was titled with its
    // name as the plugin spells it, "announce", under core pages called
    // "BOARD" and list pages called "PIXELS" (spec section 10).
    char title[32];
    size_t w = 0;
    for (const char* p = g_cfgPage->title; *p && w + 1 < sizeof(title); ++p)
        title[w++] = static_cast<char>(toupper(static_cast<unsigned char>(*p)));
    title[w] = '\0';
    s.ed        = LineEditor();
    s.formKind  = FormKind::Config;
    s.st        = SState::Form;
    s.lastInput = now;
    Form::onChange = cfgChanged;          // the Timezone and its string, kept together
    s.form.begin(title, s.fields, n, s.term, s.tl, focus);
}

// ---------------------------------------------------------------------------
// configSave: check every field, then write the page in one pass and reload.
// A password left showing its mask is left alone; an empty one clears it.
// ---------------------------------------------------------------------------
bool Bbs::configSave(Session& s, char* err, size_t errLen) {
    // Is this the Y to "Save anyway?" (see the warn levels below)? Taken
    // first, so the answer is spent whatever this save then finds.
    const bool confirmed = s.form.takeConfirmed();
    if (!g_cfgPage) { snprintf(err, errLen, "nothing to save"); return false; }
    // One more than a page has fields: the board page's Sysop writes two
    // keys, the handle and the account id behind it.
    syscfg::KeyVal pairs[Form::kMaxFields + 1];
    uint8_t from[Form::kMaxFields + 1];             // which field each pair came from
    uint8_t n = 0;
    char sysopId[12] = "";                          // sysop_id's value, while pairs points at it
    const bool core = !g_cfgSection[0];
    const uint8_t count = g_cfgPage->count < Form::kMaxFields ? g_cfgPage->count : Form::kMaxFields;

    // The network is one setting in two keys (see kNetwork), and the board
    // only reads the file's password alongside the file's network name.
    int ssidAt = -1, passAt = -1;
    for (uint8_t i = 0; i < count; ++i) {
        if (!strcmp(g_cfgPage->fields[i].key, "wifi_ssid"))     ssidAt = i;
        if (!strcmp(g_cfgPage->fields[i].key, "wifi_password")) passAt = i;
    }
    // A password emptied under the same network name. Empty is the honest
    // way to say "open network", so it is allowed, but a stray key replaces
    // the mask and one backspace empties it, and the board would then offer
    // no key to its WPA2 network at the next restart. The verdict says so
    // in words, while there is still time to open the page and put it back.
    bool nowOpen = false;
    // Silent hours are one setting in two keys (1.1.0). A change to either
    // sends both to the parser: a file holding only one end is read as no
    // hours, and the form, which shows the file, would otherwise refuse the
    // end being added with "set both" while the other end sits on screen.
    bool hoursTouched = false;
    for (uint8_t i = 0; core && i < count; ++i)
        if (!strncmp(g_cfgPage->fields[i].key, "silent_", 7) && bbsu::hash(g_cfgBuf[i]) != g_cfgWas[i])
            hoursTouched = true;
    if (ssidAt >= 0 && passAt >= 0) {
        const char* ssid = g_cfgBuf[ssidAt];
        const char* pass = g_cfgBuf[passAt];
        bool ssidChanged = bbsu::hash(ssid) != g_cfgWas[ssidAt];
        nowOpen = !ssidChanged && ssid[0] && !pass[0] && g_cfgWas[passAt] != bbsu::hash("");
        // A new network under the old mask used to save with no password at
        // all, because an untouched mask is skipped: the next boot tried it
        // as an open network and the board fell off the network with nobody
        // on it to put it back. Retyped, or cleared on purpose for an open
        // network, are the two answers that mean something.
        if (ssidChanged && ssid[0] && !strcmp(pass, kMasked)) {
            s.form.fail(static_cast<uint8_t>(passAt), "New network: retype its password", s.term, s.tl);
            return false;
        }
        // A password with no network name beside it is never read.
        if (strcmp(pass, kMasked) && bbsu::hash(pass) != g_cfgWas[passAt] && pass[0] && !ssid[0]) {
            s.form.fail(static_cast<uint8_t>(ssidAt), "Name the network too", s.term, s.tl);
            return false;
        }
    }
    // A retyped password is written with its network name, even an unchanged
    // one: on a board that joined through secrets.h the name on the page is
    // not in the file yet, and the password alone would be ignored at boot.
    const bool passWritten = passAt >= 0 && strcmp(g_cfgBuf[passAt], kMasked) &&
                             bbsu::hash(g_cfgBuf[passAt]) != g_cfgWas[passAt];

    for (uint8_t i = 0; i < count; ++i) {
        const CfgField& f = g_cfgPage->fields[i];
        char* v = g_cfgBuf[i];
        if (f.kind == CK_SUB) continue;                              // its own page writes it
        if (f.kind == CK_PAGE) continue;                             // and its list's rows
        if (f.kind == CK_ZONE) continue;                             // its TZ string is what is kept
        if (f.kind == CK_START) continue;                            // fills the rows; never kept itself
        if (f.kind == CK_INFO) continue;                             // somebody else owns it
        if (f.kind == CK_SAT || f.kind == CK_ACT) continue;          // buttons (CONFIG sats)
        if (f.kind == CK_PASS && !strcmp(v, kMasked)) continue;      // untouched
        // What a sysop types as their board's name is what they see it by,
        // "name.local", and the parser wants the bare name. Normalised
        // before anything compares it, so a tidy-up alone writes nothing.
        if (core && !strcmp(f.key, "hostname")) syscfg::normaliseHostname(v);
        bool pairWith = static_cast<int>(i) == ssidAt && passWritten;
        if (hoursTouched && !strncmp(f.key, "silent_", 7)) pairWith = true;
        if (bbsu::hash(v) == g_cfgWas[i] && !pairWith) continue;     // nothing to write
        if (!*v && (f.kind == CK_YESNO || f.kind == CK_LEVEL || f.kind == CK_CYCLE)) continue;
        // A cycle holds one of its words, but plain ASCII line mode types
        // into the same buffer, so the word is checked before it is written:
        // anything else would be declined by the plugin's parser after the
        // form had said "Saved and live".
        if (f.kind == CK_CYCLE) {
            const char* list = cfgChoices(f.key);
            if (list && !inChoices(list, v)) {
                s.form.fail(i, "Not one of the choices", s.term, s.tl);
                return false;
            }
        }
        // The theme (1.3.0): the cycle shows a person's name and the file
        // keeps the word, so the word is what is written. Plain ASCII types
        // into the same buffer, so either is taken and anything else refused.
        if (f.kind == CK_THEME) {
            uint8_t t = themeIndex(v);
            if (t >= theme::kThemes) {
                s.form.fail(i, "Not one of the themes", s.term, s.tl);
                return false;
            }
            pairs[n].key   = f.key;
            pairs[n].value = theme::key(t);
            from[n]        = i;
            ++n;
            continue;
        }
        if (f.kind == CK_COLOUR && static_cast<uint8_t>(colorByName(v, static_cast<Color>(0xFF))) >= 16) {
            s.form.fail(i, "A colour: black, white ... ltgrey", s.term, s.tl);
            return false;
        }
        // WPA2's own rule. Caught here, where it can be retyped, rather than
        // by the parser after it is on disk and the reload has refused it.
        if (!strcmp(f.key, "wifi_password") && *v && strlen(v) < 8) {
            s.form.fail(i, "8 to 64 characters", s.term, s.tl);
            return false;
        }
        // The published default must never become somebody's chosen staff
        // password. Written to the file it would stop being "the default" and
        // start working from anywhere, while still being on the install page.
        if (f.kind == CK_PASS && strstr(f.key, "_password") && strcmp(f.key, "wifi_password") &&
            !strcmp(v, BBS_DEFAULT_SYSOP)) {
            s.form.fail(i, "That one is published. Pick your own", s.term, s.tl);
            return false;
        }
        // Empty means "no staff at all" to the parser, which is a documented
        // setting and a trap here: one backspace clears the mask, and a save
        // after it switched the sysop off with no way back short of a
        // reflash. The co-sysop levels may still be emptied, which only
        // switches that level off.
        if (!strcmp(f.key, "sysop_password") && !*v) {
            s.form.fail(i, "The sysop password cannot be empty", s.term, s.tl);
            return false;
        }
        // A plugin's number: the range it declared. The core's are the
        // parser's, checked below with everything else about the page.
        // An optional one may be emptied: written as an empty value, which
        // the plugin reads as its own default (PS_OPTNUM). A pin whose range
        // starts at -1 takes -1, which is "off" (1.1.0).
        if (!core && (f.kind == CK_NUM || f.kind == CK_PIN || f.kind == CK_OPTNUM) &&
            !(f.kind == CK_OPTNUM && !*v)) {
            if (!intOnly(v, f.lo < 0)) {
                s.form.fail(i, "Numbers only", s.term, s.tl);
                return false;
            }
            long val = strtol(v, nullptr, 10);
            if (val < f.lo || val > f.hi) {
                char msg[48];
                snprintf(msg, sizeof(msg), "Between %d and %u", static_cast<int>(f.lo),
                         static_cast<unsigned>(f.hi));
                s.form.fail(i, msg, s.term, s.tl);
                return false;
            }
            // The same pin rule the core's parser applies to its own pins,
            // said as a sentence; the parser's wording stays in its log.
            if (f.kind == CK_PIN) {
                if (const char* why = syscfg::pinSentence(val)) {
                    s.form.fail(i, why, s.term, s.tl);
                    return false;
                }
            }
        }
        // A plugin reads its values up to the first ';' (plugin.cpp), so
        // "C64 fans; PETSCII welcome" was saved whole and read back as "C64
        // fans". Refused on the form, the way '#' is for the core keys.
        if (!core && f.kind != CK_PASS && strchr(v, ';')) {
            s.form.fail(i, "No ; here: it ends the value", s.term, s.tl);
            return false;
        }
        // The plugin's own rule for the row (PluginSetting::check, 1.3.0).
        if (!core) {
            const PluginSetting* ps = cfgSetting(f.key);
            char why[80];
            if (ps && ps->check && !ps->check(v, why, sizeof(why), s.term.cols() >= 80)) {
                s.form.fail(i, why, s.term, s.tl);
                return false;
            }
        }
        // The sysop's account (1.1.0): an account that exists and is not
        // retired, written in the file's own spelling with its id beside it.
        // Emptied, the id goes to 0 and the last account to elevate stands in.
        if (core && !strcmp(f.key, "sysop_handle")) {
            if (*v) {
                uint32_t id = accountId(v, v, f.cap + 1u);
                if (!id) {
                    s.form.fail(i, "No account by that name", s.term, s.tl);
                    return false;
                }
                snprintf(sysopId, sizeof(sysopId), "%lu", static_cast<unsigned long>(id));
                pairs[n].key   = "sysop_id";
                pairs[n].value = sysopId;
            } else {
                pairs[n].key   = "sysop_id";                         // 0 is "not set"
                pairs[n].value = "0";
            }
            from[n] = i;
            ++n;
        }
        pairs[n].key   = f.key;
        pairs[n].value = v;
        from[n]        = i;
        ++n;
    }

    // Two pins on one page are never one pin. Checked across the whole page
    // and not only the rows that changed: moving the drive light onto the
    // strip's untouched pin is the same clash as the other way round. The
    // refusal goes on the later row and names the earlier one.
    for (uint8_t i = 0; !core && i < count; ++i) {
        if (g_cfgPage->fields[i].kind != CK_PIN || !intOnly(g_cfgBuf[i], true)) continue;
        long pin = strtol(g_cfgBuf[i], nullptr, 10);
        if (pin < 0) continue;                                       // off clashes with nothing
        for (uint8_t k = 0; k < i; ++k) {
            if (g_cfgPage->fields[k].kind != CK_PIN || !intOnly(g_cfgBuf[k], true)) continue;
            if (strtol(g_cfgBuf[k], nullptr, 10) != pin) continue;
            // "the drive pin" for "Drive pin", and "the CS pin" left alone;
            // at 80 the row's long label, "the drive light GPIO".
            const CfgField& other = g_cfgPage->fields[k];
            char name[24], msg[64];
            snprintf(name, sizeof(name), "%s", Form::pick(s.term, other.label, other.wide));
            if (name[0] && name[1] >= 'a' && name[1] <= 'z')
                name[0] = static_cast<char>(tolower(static_cast<unsigned char>(name[0])));
            snprintf(msg, sizeof(msg), "That is the %s. Pick another.", name);
            s.form.fail(i, msg, s.term, s.tl);
            return false;
        }
    }

    // Nor a pin something else on the board holds (1.1.0): BOOT, the console,
    // a core pin on another page, or any switched-on plugin's (pinTaken). Only
    // for a pin being given out: a row whose number changed, or every pin on a
    // plugin page that switches the plugin on, which is when it takes them.
    // A page whose plugin is off, or is being switched off, gives out nothing.
    bool live = core, switchedOn = false;
    if (!core) {
        const uint8_t here = cfgSectionPlugin(g_cfgSection);
        live = here != 0xFF && plugins::enabled(here);
        for (uint8_t i = 0; i < count; ++i) {
            if (strcmp(g_cfgPage->fields[i].key, "enabled")) continue;
            live       = yesWord(g_cfgBuf[i]);
            switchedOn = live && bbsu::hash(g_cfgBuf[i]) != g_cfgWas[i];
        }
#ifdef BBS_HAS_CAMERA
        // A plugin whose pins depend on another row (pinShares) has every pin
        // checked on every save: moving the camera's flash from "pixel" to
        // "pin" gives a pin out without its number changing.
        const Plugin* hp = here != 0xFF ? plugins::at(here) : nullptr;
        if (hp && hp->pinShares) switchedOn = true;
#endif
    }
    for (uint8_t i = 0; live && i < count; ++i) {
        const CfgField& f = g_cfgPage->fields[i];
        if (f.kind != CK_PIN || !intOnly(g_cfgBuf[i], true)) continue;
        if (bbsu::hash(g_cfgBuf[i]) == g_cfgWas[i] && !switchedOn) continue;
        long pin = strtol(g_cfgBuf[i], nullptr, 10);
        if (pin < 0) continue;                                       // off holds nothing
        char msg[80];
        if (pinTaken(s.term, f, pin, msg, sizeof(msg))) {
            s.form.fail(i, msg, s.term, s.tl);
            return false;
        }
    }
    // A value the row takes but wants said twice (PluginSetting::warnAbove,
    // 1.1.0): the lights' brightness past 30, where ten pixels draw more than
    // USB supplies. Asked once for the page, after every other check, so a
    // Y is never followed by a refusal it could have been told about first.
    if (!core && !confirmed) {
        char q[kWarnQ];
        uint8_t row = 0;
        if (cfgWarnQuestion(s.term, q, sizeof(q), &row)) {
            s.form.ask(row, q, s.term, s.tl);
            return false;
        }
    }
    // CONFIG colours (1.3.0): saving Custom's colours makes the board Custom,
    // changed or not, since a sysop who saves this page is choosing it.
    if (g_cfgPage == &kColoursPage && syscfg::get().theme != theme::kCustom &&
        n < sizeof(pairs) / sizeof(pairs[0])) {
        pairs[n].key   = "theme";
        pairs[n].value = "custom";
        from[n]        = 0;
        ++n;
    } else if (g_cfgPage == &kColoursPage && n && n < sizeof(pairs) / sizeof(pairs[0])) {
        bool have = false;
        for (uint8_t k = 0; k < n; ++k) if (!strcmp(pairs[k].key, "theme")) have = true;
        if (!have) { pairs[n].key = "theme"; pairs[n].value = "custom"; from[n] = 0; ++n; }
    }
    if (!n) { snprintf(err, errLen, "Nothing changed"); return true; }

    // CONFIG photos (1.2.0): a save writes the photos_ key for each old
    // camera line the board is running on (SysConfig::photosOld), changed or
    // not, so the old lines it then drops take nothing with them. A board
    // never keeps both (the coordinator's rule, 2026-09-28). Only those:
    // writing all seven would pin the shipped defaults in every file, and
    // a board with no old lines has nothing to drop, so no second write.
    const bool photosPage = g_cfgPage->fields == kPhotos;
    const uint8_t photosOld = photosPage ? syscfg::get().photosOld : 0;
    bool photosAll = true;                          // every key an old line stands for is in pairs
    for (uint8_t i = 0; photosOld && i < count; ++i) {
        const char* k = g_cfgPage->fields[i].key;
        const uint8_t bit = !strcmp(k, "photos_keep") ? 4u : !strcmp(k, "photos_max") ? 8u :
                            !strcmp(k, "photos_floor") ? 16u : !strcmp(k, "photos_tl_keep") ? 32u :
                            !strcmp(k, "photos_tl_max") ? 64u : 0u;
        if (!(photosOld & bit)) continue;
        bool have = false;
        for (uint8_t q = 0; q < n; ++q) if (!strcmp(pairs[q].key, k)) have = true;
        if (have) continue;
        if (n >= sizeof(pairs) / sizeof(pairs[0])) { photosAll = false; continue; }
        pairs[n].key   = k;
        pairs[n].value = g_cfgBuf[i];
        from[n]        = i;
        ++n;
    }

    // A board on the published default is closed with no closed line (see
    // SysConfig::closed), and that default goes the moment the sysop
    // password stops being the published one. Pinned here, by the first
    // core save that writes anything, so choosing a password never opens a
    // fresh board by itself: only its sysop does that (1.1.0).
    bool closedWritten = false;
    for (uint8_t k = 0; k < n; ++k) if (!strcmp(pairs[k].key, "closed")) closedWritten = true;
    if (core && !closedWritten && syscfg::get().closed && !syscfg::get().closedSet &&
        n < sizeof(pairs) / sizeof(pairs[0])) {
        pairs[n].key   = "closed";
        pairs[n].value = "yes";
        from[n]        = from[0];
        ++n;
    }

    // The core keys go through the parser itself before a byte is written:
    // every rule it applies to a line, each key's own check, and the rules
    // about two keys at once, against the live settings with this page on
    // top. CONFIG used to keep its own copy of those rules, and whatever it
    // let through that the parser did not was written anyway, the reload
    // refused the whole file, and nothing on the page went live (Rob, a
    // hostname typed as "therustyantenna.local").
    //
    // The message goes into err, which the caller ignores on a refusal (the
    // form says why), rather than into another buffer on a stack already
    // carrying this save's pairs. 39 bytes: the form's status line holds 38.
    if (core) {
        const char* bad = syscfg::trial(pairs, n, err, errLen < 39 ? errLen : 39);
        if (bad) {
            uint8_t at = from[0];
            for (uint8_t k = 0; k < count; ++k)
                if (!strcmp(g_cfgPage->fields[k].key, bad)) { at = k; break; }
            s.form.fail(at, err[0] ? err : "The board would not read that", s.term, s.tl);
            return false;
        }
    }
    if (!syscfg::write(pairs, n, g_cfgSection[0] ? g_cfgSection : nullptr, err, errLen)) return false;
    // Then the old camera lines, now that their values are photos_ lines.
    // A second write: should it fail, both are in the file for a while and
    // the photos_ line wins (sysconfig.cpp), until the next photos save.
    if (photosOld && photosAll) {
        const syscfg::KeyVal drop[] = { { "keep", nullptr }, { "max", nullptr }, { "floor", nullptr },
                                        { "tl_keep", nullptr }, { "tl_max", nullptr } };
        char derr[48] = "";
        if (!syscfg::write(drop, 5, "plugin:camera", derr, sizeof(derr)))
            plat::log("config: the camera's old photo lines stay (%s); the photos_ lines win", derr);
    }
    bool ok = configReloadAll(err, errLen);
    // Neither the radio nor the listener is touched until a restart (see
    // kNetwork), so "live" would be a promise the board is not keeping.
    // The CGNAT row (1.1.1) is the first exception: the local-address rule
    // reads it on every question, so a save of that row alone is live. SSH
    // lines (1.2.2) is the second: sshd::boardCap() reads it at each
    // connection. Port mapping is the third (1.2.2): portmap's own tick
    // reads the setting every pass, and nothing in it touches the radio or
    // the listener. A save of that row also asks the router again at once,
    // so a sysop who has just turned the feature on in the router menu sees
    // the answer change rather than waiting out the hour's retry.
    bool restartOnly = false;
    for (uint8_t k = 0; k < n; ++k) {
        if (!strcmp(pairs[k].key, "port_map")) { portmap::askNow(); continue; }
        if (strcmp(pairs[k].key, "cgnat_local") && strcmp(pairs[k].key, "closed")
#if BBS_HAS_SSH
            && strcmp(pairs[k].key, "ssh_lines")
#endif
           ) restartOnly = true;
    }
    if (ok && g_cfgPage->fields == kNetwork && restartOnly && !strcmp(err, "Saved and live"))
        snprintf(err, errLen, nowOpen ? "Saved: OPEN network, from restart"
                                      : "Saved, used from the next restart");
    // The hostname (1.1.2, from the bench): DHCP and mDNS are given it as the
    // radio comes up, so a new one is heard from the next restart, and
    // "Saved and live" said otherwise. 37 columns, inside the status line.
    if (ok && !strcmp(err, "Saved and live"))
        for (uint8_t k = 0; k < n; ++k)
            if (!strcmp(pairs[k].key, "hostname")) {
                snprintf(err, errLen, "Saved; hostname from the next restart");
                break;
            }
    return ok;
}

// ---------------------------------------------------------------------------
// configReloadAll: read the file again and restart the plugins, having
// first got every caller out of one. Shared by a page save and a sub-page
// save, so "Saved and live" means exactly the same thing either way.
// ---------------------------------------------------------------------------
bool Bbs::configReloadAll(char* err, size_t errLen) {
    char rerr[80] = "";
    if (!syscfg::reload(rerr, sizeof(rerr))) {
        snprintf(err, errLen, "saved, but %.48s", rerr);
        return true;
    }
    // Only the plugin whose page this was starts again (1.1.2), unless the
    // page was the core's or the card's (every PF_SD plugin depends on the
    // mount). It was every plugin, every save. A core page starts again the
    // plugins that may have read a core setting as they started (announce the
    // board's name) and leaves the rest running (PF_OWNCFG, 1.3.0): files,
    // forums, info and chat opened two dozen files between them, and a
    // caller in the room was put out of it by a change to the time limits.
    // And any other plugin whose section is not what it started on: a file
    // edited by hand before the save, which a restart of every plugin used to
    // pick up as a side effect (the badge test's mail_slots, caught it).
    // And one that is switched on and waiting, for a card mounted since.
    // The file is held across the look and the starts: one read, not two.
    plugins::holdConfig();
    uint32_t mask = plugins::kAll;
    if (!g_cfgSection[0]) {
        const uint32_t moved = plugins::changed();
        mask = plugins::forCore() | moved | plugins::waiting();
        const uint8_t sdAt = plugins::indexOf("sd");
        if (sdAt < 32 && (moved & (1u << sdAt))) mask = plugins::kAll;     // the card may move
    } else {
        const uint8_t sec = cfgSectionPlugin(g_cfgSection);
        const Plugin* sp = plugins::at(sec);
        if (sec != 0xFF && sec < 32 && sp && !(sp->info.flags & PF_EARLY))
            mask = (1u << sec) | plugins::changed() | plugins::waiting();
        for (uint8_t i = 0; i < plugins::count() && i < 32 && mask != plugins::kAll; ++i) {
            const Plugin* q = plugins::at(i);
            if ((mask & (1u << i)) && q && (q->info.flags & PF_EARLY)) mask = plugins::kAll;   // the card's
        }
    }
    restartPlugins(mask);
    plugins::releaseConfig();
    snprintf(err, errLen, "Saved and live");

    // "Live" is a claim about the plugin whose page this was, so check it.
    // A PF_SD plugin switched on with no card mounted does not start, and
    // its command does not exist; the page said "Saved and live" anyway and
    // the sysop went looking for FORUMS. Say what is actually true, in one
    // 40 column line.
    uint8_t pi = cfgSectionPlugin(g_cfgSection);
    if (pi != 0xFF && plugins::enabled(pi) && !plugins::running(pi)) {
        const Plugin* p = plugins::at(pi);
        if (p && (p->info.flags & PF_SD) && !plat::sdBase()[0])
            snprintf(err, errLen, "Saved. %.12s needs an SD card.", p->info.name);
        else
            snprintf(err, errLen, "Saved, not running: %.18s", plugins::whyNot(pi));
    }
    return true;
}

// ---------------------------------------------------------------------------
// restartPlugins: every plugin stopped and started again on the settings as
// they now are, having first got every caller out of one. A CONFIG save and
// a backup restore that put system.cfg or an information page live (1.1.0)
// both come here, so "live" means the same thing after either.
// ---------------------------------------------------------------------------
void Bbs::restartPlugins(uint32_t mask) {
    // Everything, but not a plugin that asked to be left alone (PF_KEEP):
    // renaming the board used to hang up every station on the radio.
    if (mask == plugins::kAll) mask &= ~plugins::kept();
    // A plugin about to be stopped may have callers inside it. Hand them
    // back to the command prompt first: a session left owning a plugin
    // that has given its memory back is a session that never comes home.
    // Only a plugin that is being restarted (1.1.2): a caller in the chat
    // room stays there through a save of CONFIG files.
    eachSession([](void* ctx, Session& o) {
        const uint32_t m = *static_cast<const uint32_t*>(ctx);
        if (o.st == SState::Plugin && o.owner != 0xFF && o.owner < 32 && (m & (1u << o.owner))) {
            o.term.color(o.tl, Color::Yellow);
            o.term.nl(o.tl);
            o.term.text(o.tl, "The sysop changed the settings.");
            o.term.nl(o.tl);
            Bbs::instance().release(o);
            return;
        }
        // A caller part way through a generated list is holding a flat index
        // across the command tables, and dropPluginCommands is about to
        // renumber everything past the core. Resuming would carry on at the
        // wrong command or stop early. Cheaper to end the list than to make
        // the index survive a reload.
        if (o.st == SState::List || o.st == SState::More || o.list != ListKind::None)
            Bbs::instance().abortOutput(o);
    }, &mask);
    plugins::stopAll(mask);
    dropPluginCommands(mask);    // or every reload registers them again
    plugins::begin(*this, mask);
}

// ===========================================================================
// CONFIG sub-pages: one row of a page, opened as a page of its own
// ===========================================================================

// ---------------------------------------------------------------------------
// configThemeButton: CONFIG theme's Colours and Preview, CONFIG colours'
// Preview (1.3.0).
//
// Colours leaves this page for CONFIG colours, as CONFIG sats' Default
// camera leaves for CONFIG photos: the note on the row says to save first.
// Preview draws the card in the theme on the form, saved or not, for this
// caller alone, and a key puts the page back exactly as it was left: the
// buffers are untouched and the editing claim is still this sysop's.
// ---------------------------------------------------------------------------
uint8_t g_previewFocus = 0;              // the row a preview returns to

void Bbs::configThemeButton(Session& s, uint8_t field, uint32_t now) {
    if (!g_cfgPage || field >= g_cfgPage->count) return;
    const CfgField& f = g_cfgPage->fields[field];
    if (!strcmp(f.key, "theme_colours")) {
        s.form.after(s.term, s.tl);
        configRelease(s);
        cmdConfig(s, "colours", now);
        return;
    }
    uint8_t idx = theme::kCustom;
    uint8_t picks[theme::kPicks];
    memcpy(picks, syscfg::get().themeCustom, sizeof(picks));
    if (g_cfgPage == &kColoursPage) {
        for (uint8_t i = 0; i < g_cfgPage->count && i < Form::kMaxFields; ++i)
            if (g_cfgPage->fields[i].kind == CK_COLOUR)
                theme::setPick(picks, static_cast<uint8_t>(i - 1),
                               static_cast<uint8_t>(colorByName(g_cfgBuf[i], Color::Grey)));
    } else {
        for (uint8_t i = 0; i < g_cfgPage->count && i < Form::kMaxFields; ++i)
            if (g_cfgPage->fields[i].kind == CK_THEME) idx = themeIndex(g_cfgBuf[i]);
        if (idx >= theme::kThemes) idx = 0;
    }
    g_previewFocus = field;
    s.form.after(s.term, s.tl);
    themePreview(s, idx, picks);
}

void Bbs::configPreviewBack(Session& s, uint32_t now) {
    if (!claims::holds(claims::Res::Config, s.id) || !g_cfgPage) { prompt(s); return; }
    configOpenPage(s, g_previewFocus, now);
}

// ---------------------------------------------------------------------------
// themePreview: one card in a theme, every role on it (spec section 4,
// "Preview"). Drawn with the theme swapped in for this one synchronous call
// (theme::Scoped), so nobody else's bytes are ever made in it and nothing
// is kept: no static RAM. At 80 each row names its roles in a dim column.
// ---------------------------------------------------------------------------
void Bbs::themePreview(Session& s, uint8_t idx, const uint8_t* picks) {
    Term& t = s.term;
    if (!t.isAnsi() && !t.isPet()) {
        t.text(s.tl, "Plain ASCII has no colours to preview.");
        t.nl(s.tl);
        pauseFor(s, AfterKey::ConfigBack);
        return;
    }
    {
        theme::Scoped sc(idx, picks);
        t.reset(s.tl);
        t.cls(s.tl);                    // painted in the preview's background
        const bool wide = rowWidth(s) >= 79;
        char title[40];
        size_t w = 0;
        for (const char* p = theme::name(idx); *p && w + 1 < sizeof(title); ++p)
            title[w++] = static_cast<char>(toupper(static_cast<unsigned char>(*p)));
        title[w] = '\0';
        rowBar(s, Color::Title, title, "preview");
        t.nl(s.tl);
        // tag: the dim role column at 56, at 80 only
        auto tag = [&](uint8_t& col, const char* roles) {
            if (!wide) return;
            char pad[64];
            uint8_t k = 0;
            while (col + k < 56 && k + 1u < sizeof(pad)) pad[k++] = ' ';
            pad[k] = '\0';
            rowSeg(s, Color::Dim, pad, col);
            rowSeg(s, Color::Dim, roles, col);
        };
        uint8_t col = 0;
        rowSeg(s, Color::Head, "Headings and column names", col);
        tag(col, "head"); rowEnd(s, col); col = 0;
        rowSeg(s, Color::Body, "Body text is most of what you read.", col);
        tag(col, "body"); rowEnd(s, col); col = 0;
        rowSeg(s, Color::Dim, "Notes and dates are quieter: 14:02", col);
        tag(col, "dim"); rowEnd(s, col); col = 0;
        rowSeg(s, Color::Body, "A figure, ", col);
        rowSeg(s, Color::Value, "1,024", col);
        rowSeg(s, Color::Body, ". What you type: ", col);
        rowSeg(s, Color::Value, "hi", col);
        tag(col, "value"); rowEnd(s, col); col = 0;
        rowSeg(s, Color::Key, "[W]", col);
        rowSeg(s, Color::Action, "HO          ", col);
        rowSeg(s, Color::Body, "who is on now", col);
        tag(col, "key, action"); rowEnd(s, col); col = 0;
        rowSeg(s, Color::Handle, "Daytona        ", col);
        rowSeg(s, Color::Ident, "The Rusty Antenna", col);
        tag(col, "handle, name"); rowEnd(s, col); col = 0;
        rowSeg(s, Color::Up, "up", col);
        rowSeg(s, Color::Warn, "  waiting", col);
        rowSeg(s, Color::Risk, "  refused", col);
        rowSeg(s, Color::Busy, "  ringing", col);
        tag(col, "up warn risk busy"); rowEnd(s, col); col = 0;
        rowSeg(s, Color::Action, "#2", col);
        rowSeg(s, Color::Dim, ":", col);
        rowSeg(s, Color::Handle, "Daytona", col);
        rowSeg(s, Color::Dim, ")", col);
        rowSeg(s, Color::Value, " anyone on tonight?", col);
        tag(col, "chat: action dim handle"); rowEnd(s, col); col = 0;
        rowSeg(s, Color::Busy, "*** Rusty joined", col);
        tag(col, "chat: busy"); rowEnd(s, col); col = 0;
        rowRule(s);
        rowSeg(s, Color::Dim, wide ? "Not saved. Any key goes back to the page." : "Not saved. Any key goes back.", col);
        rowEnd(s, col); col = 0;
#ifndef BBS_HAS_LCD
        // The one place a sysop who has just chosen a theme reads it, once a
        // preview (spec section 9): words, not a pitch.
        rowSeg(s, Color::Dim, wide ? "An ESP32-S3 board with a screen shows these too."
                                   : "An ESP32-S3 with a screen shows these.", col);
        rowEnd(s, col);
#endif
        t.color(s.tl, Color::Body);
    }
    pauseFor(s, AfterKey::ConfigBack);
}

// ---------------------------------------------------------------------------
// configSubOpen: a button was pressed. Unpack the row into its parts and
// open them as a form. The parent page's buffers are left exactly as they
// are, so anything typed on it before the button was pressed survives.
// ---------------------------------------------------------------------------
void Bbs::configSubOpen(Session& s, uint8_t field, uint32_t now) {
    if (!claims::holds(claims::Res::Config, s.id) || !g_cfgPage) return;
    if (g_satsPage) { configSatsButton(s, field, now); return; }
    if (field >= g_cfgPage->count || field >= Form::kMaxFields) return;
    const CfgField& f = g_cfgPage->fields[field];
    if (f.kind == CK_PAGE) { configListOpen(s, field, now); return; }
    if (f.kind == CK_ACT && !g_cfgSection[0]) { configThemeButton(s, field, now); return; }
    const CfgComposite* comp = compositeFor(g_cfgSection, f.key);
    if (f.kind != CK_SUB || !comp) return;

    g_subComp  = comp;
    g_subField = field;
    snprintf(g_subKey,  sizeof(g_subKey),  "%s", f.key);
    snprintf(g_subOrig, sizeof(g_subOrig), "%s", g_cfgBuf[field]);

    uint8_t pi = cfgSectionPlugin(g_cfgSection);
    uint8_t cnt = comp->count < kMaxParts ? comp->count : kMaxParts;

    // A level the record does not carry, or one the ladder does not know,
    // shows the level the record is actually running under. A blank cycle
    // field would step to "all" on the first space, which is the one wrong
    // answer that opens an area to everybody.
    //
    // Two passes, because a part can inherit from a part after it (a
    // forum's Start falls back to its Reply). The plugin's own levels first,
    // then the parts that follow another part, from what that part became.
    bool unset[kMaxParts] = {};
    for (uint8_t i = 0; i < cnt; ++i) {
        const CfgPart& p = comp->parts[i];
        cfgPart(g_subOrig, i, g_subBuf[i], sizeof(g_subBuf[0]));
        if (p.kind != CK_LEVEL) continue;
        PlugLevel lv = PlugLevel::Nobody;
        unset[i] = !plugins::levelFromText(g_subBuf[i], lv) || lv == PlugLevel::Nobody;
        if (unset[i] && !(p.inherit & IN_PART))
            snprintf(g_subBuf[i], sizeof(g_subBuf[0]), "%s",
                     plugins::levelName(plugins::levelFor(pi, p.inherit)));
    }
    for (uint8_t i = 0; i < cnt; ++i) {
        const CfgPart& p = comp->parts[i];
        if (p.kind != CK_LEVEL || !unset[i] || !(p.inherit & IN_PART)) continue;
        uint8_t from = static_cast<uint8_t>(p.inherit & 0x0F);
        if (from < cnt) snprintf(g_subBuf[i], sizeof(g_subBuf[0]), "%s", g_subBuf[from]);
    }

    uint8_t n = 0;
    for (uint8_t i = 0; i < cnt && n < Form::kMaxFields; ++i) {
        const CfgPart& p = comp->parts[i];
        uint8_t flags = FF_NONE;
        const char* choices = nullptr;
        if (p.kind == CK_LEVEL) {
            flags |= FF_CYCLE;
            choices = kLevels;
        }
        if (p.kind == CK_CYCLE && p.choices) {
            flags |= FF_CYCLE;
            choices = p.choices;
        }
        uint8_t cap = p.cap < sizeof(g_subBuf[0]) - 1 ? p.cap
                                                      : static_cast<uint8_t>(sizeof(g_subBuf[0]) - 1);
        addField(s, n, Form::pick(s.term, p.label, p.wide), g_subBuf[i], cap, flags, choices);
    }
    // An information page's form holds its title and its readers, and the
    // text is written with the composer at the prompt (1.3.0, Rob in INFO
    // PAGE 0 on HQ: "where does the contents go?"). So the title row says
    // where, with this page's own number. Literals, so no RAM: pages are
    // 0 to 9 (info.cpp), and 27 characters is inside the 38 at 40.
    if (!strcmp(comp->section, "plugin:info") && n) {
        static const char* const kInfoNotes[10] = {
            "INFO 0 EDIT writes the text", "INFO 1 EDIT writes the text",
            "INFO 2 EDIT writes the text", "INFO 3 EDIT writes the text",
            "INFO 4 EDIT writes the text", "INFO 5 EDIT writes the text",
            "INFO 6 EDIT writes the text", "INFO 7 EDIT writes the text",
            "INFO 8 EDIT writes the text", "INFO 9 EDIT writes the text",
        };
        const char* num = g_subKey + strlen(comp->prefix);
        if (num[0] >= '0' && num[0] <= '9' && !num[1]) s.fields[0].note = kInfoNotes[num[0] - '0'];
    }

    char title[40];
    snprintf(title, sizeof(title), "%s %s", comp->title, g_subKey + strlen(comp->prefix));
    s.ed        = LineEditor();
    s.formKind  = FormKind::ConfigArea;
    s.st        = SState::Form;
    s.lastInput = now;
    s.form.begin(title, s.fields, n, s.term, s.tl);
}

// ---------------------------------------------------------------------------
// configSubSave: pack the parts back up and write the one key.
//
// The packed form is what goes in the file, because that is what the plugin
// parses and what a sysop reads with the card in a laptop. An empty first
// part writes an empty value, which is how a row is cleared: the plugin
// already ignores a record with nothing to point at.
// ---------------------------------------------------------------------------
bool Bbs::configSubSave(Session& s, char* err, size_t errLen) {
    if (g_satPeer >= 0) return configSatSave(s, err, errLen);
    if (!g_subComp || !g_cfgPage) { snprintf(err, errLen, "nothing to save"); return false; }
    const CfgComposite* comp = g_subComp;

    for (uint8_t i = 0; i < comp->count && i < kMaxParts; ++i) {
        // A bar in a part would pack into a value that unpacks as two, so
        // it is refused where the sysop can see it rather than silently
        // moving the name into the level column on the next reload.
        if (strchr(g_subBuf[i], '|')) {
            s.form.fail(i, "No | in a value", s.term, s.tl);
            return false;
        }
        // And a ';' ends the whole value when the plugin reads it: an area
        // named "Games; Demos" lost the four levels packed after its name,
        // which fell back to the plugin's own and opened a staff-only area
        // to everybody, while the form said "Saved and live".
        if (strchr(g_subBuf[i], ';')) {
            s.form.fail(i, "No ; here: it ends the value", s.term, s.tl);
            return false;
        }
        if (comp->parts[i].kind == CK_TEXT && strstr(g_subBuf[i], "..")) {
            s.form.fail(i, "No .. in a path", s.term, s.tl);
            return false;
        }
        // One of its words, for the same reason as a page's cycle row.
        const CfgPart& p = comp->parts[i];
        if (p.kind == CK_CYCLE && p.choices && !inChoices(p.choices, g_subBuf[i])) {
            s.form.fail(i, "Not one of the choices", s.term, s.tl);
            return false;
        }
    }

    char packed[160] = "";
    if (g_subBuf[0][0]) {
        size_t at = 0;
        for (uint8_t i = 0; i < comp->count && i < kMaxParts; ++i) {
            int w = snprintf(packed + at, sizeof(packed) - at, "%s%s",
                             i ? " | " : "", g_subBuf[i]);
            if (w <= 0 || at + static_cast<size_t>(w) >= sizeof(packed)) break;
            at += static_cast<size_t>(w);
        }
    }

    if (!strcmp(packed, g_subOrig)) {
        snprintf(err, errLen, "Nothing changed");
        return true;
    }

    syscfg::KeyVal pair = { g_subKey, packed };
    if (!syscfg::write(&pair, 1, g_cfgSection[0] ? g_cfgSection : nullptr, err, errLen))
        return false;
    plat::log("bbs: %s set %s %s = %s", s.user, g_cfgSection, g_subKey, packed);
    return configReloadAll(err, errLen);
}

// ---------------------------------------------------------------------------
// configSubBack: back to the page the button was on, with the row's summary
// caught up to whatever is in the file now.
//
// The editing guard is not touched. The sysop never left CONFIG, and
// handing it back here would let a second staff session open a page under
// the one still on screen. A dropped line is the other case and closeSession
// still releases everything, nesting included.
// ---------------------------------------------------------------------------
void Bbs::configSubBack(Session& s, Color c, const char* msg, uint32_t now) {
    if (g_satPeer >= 0) { configSatBack(s, c, msg, now); return; }
    uint8_t field = g_subField;
    g_subComp = nullptr;
    if (!g_cfgPage || !claims::holds(claims::Res::Config, s.id)) {  // page went away
        configRelease(s);
        formDone(s, c, msg);                      // which ends the form properly
        return;
    }
    if (field < g_cfgPage->count && field < Form::kMaxFields) {
        const CfgField& f = g_cfgPage->fields[field];
        char* buf = g_cfgBuf[field];
        if (!cfgFileValue(g_cfgSection, f.key, buf, sizeof(g_cfgBuf[0])) &&
            cfgSectionPlugin(g_cfgSection) != 0xFF)
            cfgPluginValue(g_cfgSection + 7, f.key, buf, sizeof(g_cfgBuf[0]));
        g_cfgWas[field] = bbsu::hash(buf);
    }
    // A plugin page whose rows follow what is set (a PS_GROW group shown in
    // place, the forums' topics) is laid out again (1.1.0), so a topic just
    // filled in brings the next empty row with it and the one that fills the
    // page turns the rows into a button. Only while nothing else on the page
    // is unsaved: this reads the page from the file again, and would throw
    // away an edit made on it before the button was pressed.
    const uint8_t pi = cfgSectionPlugin(g_cfgSection);
    const Plugin* pl = plugins::at(pi);
    if (pi != 0xFF && !g_listKey[0] && hasGroup(pl) && !pageEdited()) {
        cfgPluginPage(pi, nullptr);
        g_cfgPage = &g_cfgPluginPage;
        cfgLoadPlugin(pl->info.name);
        field = rowOf(pl, g_subKey);
    }
    // Plain ASCII has no cursor to put back on the button, so the page is
    // asked again from the row after it: re-asking the row just dealt with
    // would walk the sysop straight back into the page they came out of.
    bool positional = s.term.isAnsi() || s.term.isPet();
    configOpenPage(s, positional ? field : static_cast<uint8_t>(field + 1), now);
    s.form.status(msg, c, s.term, s.tl);
}

// ===========================================================================
// CONFIG list pages: a plugin's PS_PAGE button, opened as a page of rows
// ===========================================================================

// ---------------------------------------------------------------------------
// configListOpen: the button was pressed. Its rows replace the plugin's page
// in the buffers, and each of them is a button to a sub-page in turn, which
// comes back here rather than to the plugin's page: configSubBack returns to
// whatever g_cfgPage is, and while the list is open, that is the list.
//
// Nesting a third level would need a stack of buffers; this has one set, so
// the plugin's page is rebuilt from the file on the way back. Anything typed
// on it and not saved would go with it, which is why it has to be saved (or
// left alone) before the button will open.
// ---------------------------------------------------------------------------
void Bbs::configListOpen(Session& s, uint8_t field, uint32_t now) {
    if (!g_cfgPage || field >= g_cfgPage->count || field >= Form::kMaxFields) return;
    uint8_t pi = cfgSectionPlugin(g_cfgSection);
    if (pi == 0xFF) return;
    for (uint8_t i = 0; i < g_cfgPage->count && i < Form::kMaxFields; ++i) {
        uint8_t k = g_cfgPage->fields[i].kind;
        if (k == CK_SUB || k == CK_PAGE || k == CK_INFO) continue;
        if (bbsu::hash(g_cfgBuf[i]) != g_cfgWas[i]) {
            s.form.fail(field, "Save this page first", s.term, s.tl);
            return;
        }
    }
    const CfgField& f = g_cfgPage->fields[field];
    snprintf(g_listKey, sizeof(g_listKey), "%s", f.key);
    g_listRow = field;
    size_t w = 0;
    for (const char* p = f.label; *p && w + 1 < sizeof(g_listTitle); ++p)
        g_listTitle[w++] = static_cast<char>(toupper(static_cast<unsigned char>(*p)));
    g_listTitle[w] = '\0';
    cfgPluginPage(pi, g_listKey);
    g_cfgPage = &g_cfgPluginPage;
    cfgLoadPlugin(plugins::at(pi)->info.name);
    configOpenPage(s, 0, now);
}

bool Bbs::configInList() const {
    return g_listKey[0] != '\0';
}

// ---------------------------------------------------------------------------
// configListBack: Escape on the list, or a save of it. Back to the plugin's
// page, on the button, still holding CONFIG: the sysop never left it.
// ---------------------------------------------------------------------------
void Bbs::configListBack(Session& s, Color c, const char* msg, uint32_t now) {
    uint8_t row = g_listRow;
    g_listKey[0] = '\0';
    uint8_t pi = cfgSectionPlugin(g_cfgSection);
    if (pi == 0xFF || !claims::holds(claims::Res::Config, s.id)) {
        configRelease(s);
        formDone(s, c, msg);
        return;
    }
    cfgPluginPage(pi, nullptr);
    g_cfgPage = &g_cfgPluginPage;
    cfgLoadPlugin(plugins::at(pi)->info.name);
    // As configSubBack: plain ASCII is asked again from the row after it.
    bool positional = s.term.isAnsi() || s.term.isPet();
    configOpenPage(s, positional ? row : static_cast<uint8_t>(row + 1), now);
    s.form.status(msg, c, s.term, s.tl);
}
