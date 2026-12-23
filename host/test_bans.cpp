/*
 * ===========================================================================
 *  µnleashed BBS
 *  Electronic freedom on a microcontroller.
 * ===========================================================================
 *
 * File:         host/test_bans.cpp
 * Module:       Host test / BanList, the address ban table
 *
 * Purpose:      The ban table with every slot in use (1.2.2). Up to 1.2.1
 *               BanList::slotFor fell back to &slots_[0] when no slot was
 *               free, so a ninth address earning a ban silently LIFTED the
 *               ban in slot 0: three wrong passwords each from nine
 *               addresses inside one fifteen-minute window, 27 in all, and
 *               the first address was free to try again.
 *
 *               The table refuses now: the ninth ban is simply not recorded,
 *               and the eight that exist keep standing.
 *
 *               **Measured against the parent (9f60b4e), not assumed: 10 of
 *               27 checks fail there and 17 pass.** The 17 are the blocks
 *               marked as the unchanged common path, the setup lines either
 *               build passes, and a handful that pass on the parent for a
 *               reason that has nothing to do with what they ask: with the
 *               fail-open, slot 0 has been wiped by the time they look, so
 *               "its slot is free for somebody else" is free for the wrong
 *               reason. Those are kept because they are what proves the fix
 *               did not cost the ordinary case, not because they catch
 *               anything. An earlier version of this comment claimed every
 *               check failed on the parent, which was an over-claim, and the
 *               aheadTake block below is the one it hid: see its own note.
 *
 * Libraries:    none
 * Targets:      the Linux host build only
 * See also:     src/core/guard.h, src/core/guard.cpp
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

#include "../src/core/guard.h"

#include <cstdio>
#include <cstdint>

// platform_host.cpp's socket count asks the radio's host file, which this
// test does not link.
namespace plat { uint8_t hostRadioSockets() { return 0; } }

namespace {

int g_pass = 0;
int g_fail = 0;

void check(const char* what, bool ok) {
    printf("  %s  %s\n", ok ? "PASS" : "FAIL", what);
    if (ok) ++g_pass; else ++g_fail;
}

// ban: the three wrong passwords one address needs, at `now`.
bool ban(BanList& b, uint32_t ip, uint32_t now) {
    bool started = false;
    for (int i = 0; i < BBS_BAN_TRIES; ++i) started = b.fail(ip, now);
    return started;
}

// 10.0.0.n as a raw s_addr, the order ipToText reads, so the console line
// a refusal logs names the address this test meant.
uint32_t addr(int n) { return 0x0000000Au | (static_cast<uint32_t>(n) << 24); }

} // namespace

int main() {
    printf("BanList: the table full of running bans\n");

    // Every slot a running ban, all inside one window.
    {
        BanList b;
        const uint32_t t = 1000;
        bool all = true;
        for (int i = 0; i < BBS_BAN_SLOTS; ++i) all = ban(b, addr(i), t) && all;
        check("eight addresses each earn a ban", all);
        check("and the table says it is full", b.full(t));

        // The find: a ninth address must not cost the first its ban.
        bool ninth = ban(b, addr(BBS_BAN_SLOTS), t);
        check("a ninth address does not start a ban", !ninth);
        check("the first address is STILL banned", b.banned(addr(0), t));
        bool every = true;
        for (int i = 0; i < BBS_BAN_SLOTS; ++i) every = b.banned(addr(i), t) && every;
        check("and so is every one of the eight", every);
        check("the ninth is not banned, which is the cost of refusing",
              !b.banned(addr(BBS_BAN_SLOTS), t));

        // A held answer to the login's sysop question cannot be counted
        // either, so it is not given: that direction fails shut.
        check("aheadTake is refused while the table is full",
              !b.aheadTake(addr(BBS_BAN_SLOTS), t));

        // UNBAN frees a slot, and the next address can then be banned.
        check("UNBAN frees one", b.clear(addr(3)));
        check("the table is no longer full", !b.full(t));
        check("and the ninth address can now earn a ban", ban(b, addr(BBS_BAN_SLOTS), t));
        check("which is live", b.banned(addr(BBS_BAN_SLOTS), t));
        check("while the one that was unbanned is not", !b.banned(addr(3), t));
    }

    // The common path, unchanged: a ban that has run out is reclaimed, and
    // a slot holding only failures is reused freely.
    {
        BanList b;
        const uint32_t t = 1000;
        for (int i = 0; i < BBS_BAN_SLOTS; ++i) ban(b, addr(i), t);
        const uint32_t later = t + BBS_BAN_MS + 1;        // every ban has run out
        check("after the window the bans have run out", !b.banned(addr(0), later));
        check("the table is not full then", !b.full(later));
        check("and a new address is banned normally",
              ban(b, addr(100), later) && b.banned(addr(100), later));
    }

    // One expired ban among seven live ones is the slot that gets reused,
    // and no live ban is touched.
    {
        BanList b;
        const uint32_t t = 1000;
        ban(b, addr(0), t);                               // this one will expire
        const uint32_t t2 = t + BBS_BAN_MS - 1000;        // still inside its ban
        for (int i = 1; i < BBS_BAN_SLOTS; ++i) ban(b, addr(i), t2);
        const uint32_t t3 = t + BBS_BAN_MS + 1;           // slot 0 has run out
        check("the first ban has run out, the rest have not",
              !b.banned(addr(0), t3) && b.banned(addr(1), t3));
        check("a new address takes the expired slot", ban(b, addr(100), t3));
        check("and the seven live bans are all still there",
              b.banned(addr(1), t3) && b.banned(addr(BBS_BAN_SLOTS - 1), t3));
    }

    // The expired-ban reclaim in slotFor, on its own. The blocks above call
    // banned() on the stale slot first, and banned() clears it, so the slot
    // they reuse was found EMPTY and the reclaim was never the reason they
    // passed (the second review's find). Nothing asks banned() here.
    //
    // Honest about what this proves: it is COVERAGE, not a caught bug. Run
    // against the commit that added the reclaim it passes, because the
    // reclaim was right; what it stops is the reclaim being taken out again
    // by somebody who reads the blocks above and believes they cover it.
    {
        BanList b;
        const uint32_t t = 1000;
        for (int i = 0; i < BBS_BAN_SLOTS; ++i) ban(b, addr(i), t);
        const uint32_t later = t + BBS_BAN_MS + 1;        // every ban has run out
        check("a table of dead bans is not a full table, with nothing asked first",
              ban(b, addr(100), later));
        check("and it does not read as full", !b.full(later));
    }

    // A ban nobody comes back for must not come back by itself. `until` is a
    // deadline read as a signed difference, so an expired one left standing
    // reads as a ban again after 24.86 days (and for 24.86 more). banned()
    // sweeps every slot now, not only the address it was asked about, so any
    // other caller connecting retires it. **This block is the one that fails
    // against the parent**, where the ban is back and reads as 35,791
    // minutes left in BANS. The sweep narrows the hole rather than closing
    // it: a board that accepts no connection at all for 24.86 days still
    // sees it, and closing that properly means keeping when the ban started
    // instead of when it ends (queued for 1.2.2).
    {
        BanList b;
        const uint32_t t = 1000;
        ban(b, addr(0), t);
        const uint32_t gone  = t + BBS_BAN_MS + 1;
        const uint32_t ages  = gone + 0x80000000u;        // 24.86 days later
        check("a different address connecting retires the expired ban",
              !b.banned(addr(1), gone));
        check("so it has not come back 24.86 days on", !b.banned(addr(0), ages));
        check("and its slot is free for somebody else", ban(b, addr(2), ages));
    }

    // aheadTake with no slot to count the allowance in, asked FIRST and with
    // nothing else done to the table. The block above asks it only after the
    // ninth address has been through ban(), which on the parent had already
    // handed that address slot 0's wiped entry and a ban of its own, so the
    // refusal there was "you are banned" and the check passed against the
    // very bug it sat beside. Asked cold it is the fail-open again: the
    // parent gives the allowance out AND lifts slot 0's ban to do it.
    {
        BanList b;
        const uint32_t t = 1000;
        for (int i = 0; i < BBS_BAN_SLOTS; ++i) ban(b, addr(i), t);
        check("a held answer from a ninth address is refused, asked cold",
              !b.aheadTake(addr(60), t));
        check("and asking did not cost slot 0 its ban", b.banned(addr(0), t));
    }

    // A failure counted on an address with no slot must not be remembered as
    // a partial count somewhere else: the ninth address asking again while
    // the table is full is still refused, and nothing it did leaked into
    // another address's entry.
    {
        BanList b;
        const uint32_t t = 1000;
        for (int i = 0; i < BBS_BAN_SLOTS; ++i) ban(b, addr(i), t);
        for (int i = 0; i < 20; ++i) b.fail(addr(50), t);
        bool every = true;
        for (int i = 0; i < BBS_BAN_SLOTS; ++i) every = b.banned(addr(i), t) && every;
        check("twenty failures from a ninth address change nothing", every);
        check("and it is still not banned", !b.banned(addr(50), t));
    }

    // ---- 1.3.0: bans keep when they STARTED --------------------------------
    //
    // **The catch.** Nothing else connects and nothing sweeps: the board
    // simply sits there. Up to 1.2.2 `until` was a deadline read as a signed
    // difference, so 24.86 days later the expired ban read as live again (and
    // BANS said 35,791 minutes left). This block fails on the parent at the
    // first check; it compiles there, since it asks only fail() and banned().
    {
        BanList b;
        const uint32_t t = 1000;
        ban(b, addr(0), t);
        const uint32_t ages = t + BBS_BAN_MS + 1 + 0x80000000u;   // 24.86 days on
        check("a ban nobody asked about stays gone 24.86 days on", !b.banned(addr(0), ages));
        check("so its slot can be banned afresh", ban(b, addr(0), ages) && b.banned(addr(0), ages));
    }
    // A stamp ahead of now (a stamp from plat::millis() mid-pass) is a ban
    // that has just started, not one 49 days old. Coverage.
    {
        BanList b;
        ban(b, addr(0), 5000);
        check("a ban stamped just ahead of now is live", b.banned(addr(0), 4990));
        BanList::Entry e;
        check("and BANS sees it", b.at(0, 4990, e));
        check("with its full 15 minutes", BanList::minutesLeft(e, 4990) == BBS_BAN_MS / 60000u);
    }
    // BANS's minutes left, from plat::since. Coverage.
    {
        BanList b;
        ban(b, addr(0), 1000);
        BanList::Entry e;
        b.at(0, 1000 + 60000u, e);
        check("one minute in, 14 left", BanList::minutesLeft(e, 1000 + 60000u) == 14);
        b.at(0, 1000 + BBS_BAN_MS - 1, e);
        check("a millisecond from the end, 1 left", BanList::minutesLeft(e, 1000 + BBS_BAN_MS - 1) == 1);
    }
    // The 49.7-day wrap is the one thing a start stamp cannot survive on its
    // own; tick() retires the entry long before. Coverage: without the tick
    // this block would read the ban as live again.
    {
        BanList b;
        const uint32_t t = 1000;
        ban(b, addr(0), t);
        b.tick(t + BBS_BAN_MS + 1000);
        check("tick retires a ban that has run out",
              !b.banned(addr(0), t + 5u));        // the clock all the way round
    }

    // ---- 1.3.0: the spill counter (the staff password cannot be exhausted) -
    {
        BanList b;
        const uint32_t t = 1000;
        for (int i = 0; i < BBS_BAN_SLOTS; ++i) ban(b, addr(i), t);
        check("with the table full nothing is held yet", !b.staffHeld(t));
        BanList::Fail f1 = b.staffFail(addr(40), t, false);
        BanList::Fail f2 = b.staffFail(addr(41), t, false);
        check("a ninth and tenth address are counted, board-wide",
              f1 == BanList::Fail::Counted && f2 == BanList::Fail::Counted);
        check("local is never spilled", b.staffFail(addr(42), t, true) == BanList::Fail::Refused);
        check("and has not counted toward the hold", !b.staffHeld(t));
        check("the third from outside trips the hold",
              b.staffFail(addr(43), t, false) == BanList::Fail::Held);
        check("which is running", b.staffHeld(t) && b.heldMinutes(t) == BBS_BAN_MS / 60000u);
        bool every = true;
        for (int i = 0; i < BBS_BAN_SLOTS; ++i) every = b.banned(addr(i), t) && every;
        check("and no live ban was touched to make room for it", every);
        check("a further one while held is Held, not a fresh count",
              b.staffFail(addr(44), t + 1000, false) == BanList::Fail::Held);
        check("a right password elsewhere (clear) does not lift the hold",
              !b.clear(addr(90)) && b.staffHeld(t + 2000));
        check("UNBAN of a real ban does not lift it either", b.clear(addr(0)) && b.staffHeld(t + 2000));
        check("the hold runs out after its window", !b.staffHeld(t + BBS_BAN_MS));
        b.tick(t + BBS_BAN_MS);
        check("and after it the count starts again from nothing",
              b.staffFail(addr(45), t + BBS_BAN_MS + 1, false) != BanList::Fail::Held);
    }
    // A wrong staff password with room in the table is per address, exactly
    // as before: the spill counter is the fallback, never the first resort.
    {
        BanList b;
        const uint32_t t = 1000;
        bool counted = true;
        for (int i = 0; i < BBS_BAN_TRIES - 1; ++i)
            counted = (b.staffFail(addr(1), t, false) == BanList::Fail::Counted) && counted;
        check("with room, a staff failure counts per address", counted);
        check("and the third bans that address", b.staffFail(addr(1), t, false) == BanList::Fail::Banned);
        check("without holding anybody else", !b.staffHeld(t));
    }
    // The spill window: three wrong ones spread past BBS_BAN_WINDOW_MS do
    // not trip it, as three from one address over that long would not ban.
    {
        BanList b;
        const uint32_t t = 1000;
        for (int i = 0; i < BBS_BAN_SLOTS; ++i) ban(b, addr(i), t);
        b.staffFail(addr(40), t, false);
        b.staffFail(addr(41), t, false);
        const uint32_t later = t + BBS_BAN_WINDOW_MS + 1;
        for (int i = 0; i < BBS_BAN_SLOTS; ++i) ban(b, addr(i), later);   // the table full again
        check("the spill count forgets a window that ran out",
              b.staffFail(addr(42), later, false) == BanList::Fail::Counted && !b.staffHeld(later));
    }

    // ---- 1.3.0: a slot still counting is never taken over (code review) ---
    //
    // **The catch, compiled against the parent's BanList too.** Nine
    // addresses taking turns, one wrong password each a round: up to 1.2.2
    // a new address took over the stalest entry still COUNTING, so its count
    // was thrown away, nobody ever reached three, and nothing was ever
    // banned. Unlimited guesses with nine addresses. Now a live window is
    // occupied, the ninth address is not recorded, and the eight are banned
    // on their third round.
    {
        BanList b;
        const uint32_t t = 1000;
        for (int round = 0; round < BBS_BAN_TRIES; ++round)
            for (int i = 0; i <= BBS_BAN_SLOTS; ++i) b.fail(addr(i), t + round * 10u + i);
        bool every = true;
        for (int i = 0; i < BBS_BAN_SLOTS; ++i) every = b.banned(addr(i), t + 100) && every;
        check("nine addresses taking turns: the eight with slots are all banned", every);
    }
    // And the same rota against staff passwords spills the ninth's guesses
    // into the board-wide count, so the hold trips. Coverage of the new API.
    {
        BanList b;
        const uint32_t t = 1000;
        for (int round = 0; round < BBS_BAN_TRIES; ++round)
            for (int i = 0; i <= BBS_BAN_SLOTS; ++i) b.staffFail(addr(i), t + round * 10u + i, false);
        check("and on staff passwords the ninth's guesses trip the hold", b.staffHeld(t + 100));
    }
    // A slot whose window HAS run out is still reused: the common path.
    {
        BanList b;
        const uint32_t t = 1000;
        for (int i = 0; i < BBS_BAN_SLOTS; ++i) b.fail(addr(i), t);
        const uint32_t later = t + BBS_BAN_WINDOW_MS + 1;
        check("a slot whose window ran out is taken by a new address",
              ban(b, addr(77), later) && b.banned(addr(77), later));
    }

    // ---- 1.3.0: the account lockout has the same start stamp ---------------
    //
    // **A catch**, compiled against the parent's LoginGuard too: a handle
    // locked and never tried again read as locked again 24.86 days later.
    {
        LoginGuard g;
        const uint32_t t = 1000;
        bool locked = false;
        for (int i = 0; i < BBS_LOCK_FAILS; ++i) locked = g.fail("Quinn", t);
        check("five wrong passwords lock a handle", locked && g.locked("Quinn", t));
        check("and the lock is gone 24.86 days on",
              !g.locked("Quinn", t + BBS_LOCK_MS + 1 + 0x80000000u));
    }

    // ---- 1.3.0: a full lockout table still counts -------------------------
    //
    // **A catch.** One wrong password against each of eight handles filled
    // the table, and from then on a ninth account could be guessed at one
    // password a call for ever: fail() said "end the call" and counted
    // nothing, and locked() never came true.
    {
        LoginGuard g;
        const uint32_t t = 1000;
        for (int i = 0; i < BBS_LOCK_SLOTS; ++i) {
            char h[8];
            snprintf(h, sizeof(h), "fill%d", i);
            g.fail(h, t);
        }
        bool ended = true;
        for (int i = 0; i < BBS_LOCK_FAILS; ++i) {
            check("a full lockout table: not locked before its five", !g.locked("Victim", t));
            ended = g.fail("Victim", t) && ended;
        }
        check("a full lockout table: every wrong password still ends the call", ended);
        check("a full lockout table: the fifth locks the handle", g.locked("Victim", t + 1));
        check("a full lockout table: whatever case it is typed in", g.locked("VICTIM", t + 1));
        g.clear("Victim");
        check("a full lockout table: a right password elsewhere lifts nothing", g.locked("Victim", t + 1));
        int others = 0;
        for (int i = 0; i < 64; ++i) {
            char h[8];
            snprintf(h, sizeof(h), "u%d", i);
            if (g.locked(h, t + 1)) ++others;
        }
        check("a full lockout table: most other handles are left alone", others < 24);
        LoginGuard ticked = g;
        ticked.tick(t + BBS_LOCK_MS + 1);
        check("a full lockout table: the lock runs out", !g.locked("Victim", t + BBS_LOCK_MS + 1) &&
                                                             !ticked.locked("Victim", t + 2));
    }

    printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
