/*
 * ===========================================================================
 *  µnleashed BBS
 *  Electronic freedom on a microcontroller.
 * ===========================================================================
 *
 * File:         src/core/guard.h
 * Module:       Core / abuse tracking
 *
 * Purpose:      Abuse and usage tracking, all in fixed static tables.
 *
 *                  BanList   wrong sysop passwords per IP. BBS_BAN_TRIES failures inside
 *                  BBS_BAN_WINDOW_MS ban that IP for BBS_BAN_MS. RAM only, a
 *                  reboot clears it.
 *                  LoginGuard wrong account passwords per handle. BBS_LOCK_FAILS inside
 *                  BBS_LOCK_WINDOW_MS lock that handle for BBS_LOCK_MS. RAM
 *                  only: failures never write to flash.
 *
 *                  IPs are the raw 4-byte s_addr value, same byte order as the socket.
 *
 * Libraries:    none
 * Targets:      ESP32-WROOM-32E (ESP-IDF 5.3.1) and the Linux host build
 * See also:     README.md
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
#include <cstddef>
#include "../config.h"

class BanList {
public:
    struct Entry {
        uint32_t ip        = 0;
        uint8_t  fails     = 0;
        // ahead (1.2.1): a held answer to the login's sysop question was
        // tried in this window. In the padding after fails: no bytes.
        uint8_t  ahead     = 0;
        uint32_t firstFail = 0;
        // bannedAt (1.3.0): when the ban STARTED, 0 = not banned. It was
        // `until`, a deadline read as a signed difference, which came back
        // as a ban after 24.86 days for any entry nobody retired. A start
        // stamp asked through plat::since is monotonic over the ban's whole
        // life, and tick() retires it within a second of running out, so
        // nothing old is left standing for the clock to wrap onto.
        uint32_t bannedAt  = 0;
    };

    // banned: true while an active ban covers ip
    bool banned(uint32_t ip, uint32_t now);

    // fail: count a wrong password against ip alone. True if this failure
    // started a ban. False when the table is full of running bans, where the
    // failure is not recorded at all rather than taking a live ban's slot:
    // eight real bans are worth more than trading one of them for a ninth
    // (1.2.2, see slotFor). This is the SSH account-login strike; a wrong
    // STAFF password goes through staffFail, which cannot be exhausted.
    bool fail(uint32_t ip, uint32_t now);

    // staffFail (1.3.0): a wrong staff password. Counted per address as
    // fail() does, and when the table has no slot for the address (every
    // slot a running ban) it is counted in ONE board-wide spill counter
    // instead, so filling the table no longer switches the counting off.
    // `local` (the board's own network) is never spilled: a LAN caller is
    // counted per address when there is room and not at all when there is
    // not, as before, and can never trip or be stopped by the hold.
    //
    //   Counted  wrong, recorded, nothing started
    //   Banned   this address's own ban started
    //   Held     the spill counter tripped: staff elevation from outside the
    //            board's network is held for BBS_BAN_MS (staffHeld)
    //   Refused  local, and the table had no room: not recorded, and the
    //            caller treats it as Banned (hangs the call up), so a guess
    //            from the board's own network costs a whole login at least
    enum class Fail : uint8_t { Counted, Banned, Held, Refused };
    Fail staffFail(uint32_t ip, uint32_t now, bool local);

    // staffHeld (1.3.0): the spill counter tripped and its hold is running.
    // **What that does, said plainly because it is the price of the design:**
    // every staff password from outside the board's network is refused
    // WITHOUT being compared, for BBS_BAN_MS from the trip, whoever types it,
    // the real sysop included. Callers still connect, log in and use the
    // board; the board's own network still elevates; nothing is lifted. An
    // attacker can renew the hold (three more wrong ones after it ends) but
    // cannot raise the guess rate: at most BBS_BAN_TRIES checked guesses per
    // slot a window (a slot is only reused once its window has run out),
    // plus BBS_BAN_TRIES a window board-wide, however many addresses they
    // have. From outside the board's network, that is: see Refused for the
    // board's own. heldMinutes: what is left, rounded up.
    bool staffHeld(uint32_t now) const;
    uint32_t heldMinutes(uint32_t now) const;

    // clear: forget ip (correct password or UNBAN). False if not listed.
    // Never touches the spill counter or its hold: a right password from one
    // address says nothing about the guesses from the others.
    bool clear(uint32_t ip);

    // aheadTake: may a line typed ahead of the login's "Sysop password:"
    // be taken as the answer (1.2.1)? One a window per address, counted
    // here. A held answer that is wrong is never a failure, so without a
    // limit a burst would be a way round the ban for anybody who holds the
    // sysop's account password. False while banned or once used.
    bool aheadTake(uint32_t ip, uint32_t now);

    // aheadGive: the held answer was empty or withdrawn (ESC): give it back.
    void aheadGive(uint32_t ip);

    // at: entry i if it is an active ban (for BANS)
    bool at(uint8_t i, uint32_t now, Entry& out) const;

    // minutesLeft: what is left of e's ban, rounded up (BANS, DASH, SYS).
    static uint32_t minutesLeft(const Entry& e, uint32_t now);

    // full: every slot holds a running ban, so the next address to earn one
    // will not get it (1.2.2). BANS says so in its title, since a sysop
    // looking at eight bans and wondering why a ninth address keeps getting
    // in deserves the answer on their own screen, not only on the console.
    bool full(uint32_t now) const;

    // tick (1.3.0): retire every ban, window and hold that has run out. From
    // the BBS loop's once-a-second pass, the one clock on this table that is
    // guaranteed to run: banned() also sweeps, but only when somebody
    // connects, and a board nobody calls for 49.7 days would otherwise keep
    // a start stamp long enough for the millisecond clock to come round to it.
    void tick(uint32_t now);

private:
    // slotFor: the address's entry, made if need be. **Null when every slot
    // holds a ban that is still running**, which is what makes fail() and
    // aheadTake() refuse rather than evict (1.2.2). `now` is wanted so a ban
    // that has run out can be reclaimed here: banned() only clears an expired
    // entry when that same address is asked about again, so without it a
    // table of dead bans would read as full.
    Entry* slotFor(uint32_t ip, uint32_t now);
    // count: one failure in ip's own entry. 0 counted, 1 banned, -1 no slot.
    int count(uint32_t ip, uint32_t now);
    Entry slots_[BBS_BAN_SLOTS];
    uint32_t fullSaid_ = 0;      // when the console was last told the table is full
    // The spill counter (1.3.0): failures from addresses the full table had
    // no slot for, all in one count, and when its hold started (0 = none).
    uint8_t  spillFails_ = 0;
    uint32_t spillFirst_ = 0;
    uint32_t spillHeldAt_ = 0;
};

class LoginGuard {
public:
    // locked: true while the handle is locked out
    bool locked(const char* handle, uint32_t now);

    // fail: count a wrong password. True if this failure locked the handle,
    // or if the table had no slot for it, in which case the call is ended
    // and the failure is counted in the handle's spill bucket (1.3.0).
    bool fail(const char* handle, uint32_t now);

    // clear: a correct password forgets earlier failures. Never a spill
    // bucket's: handles share those, so an account of one's own would
    // otherwise wipe the count against somebody else's.
    void clear(const char* handle);

    // tick (1.3.0): retire every lock and window that has run out, for the
    // same reason as BanList::tick.
    void tick(uint32_t now);

private:
    struct Entry {
        char     handle[BBS_USER_MAX + 1] = {};
        uint8_t  fails     = 0;
        uint32_t firstFail = 0;
        // lockedAt (1.3.0): when the lock started, 0 = not locked. It was a
        // signed deadline with the same 24.86-day return as the ban's: a
        // handle nobody tried again was locked for another 24.86 days.
        uint32_t lockedAt  = 0;
    };
    Entry slots_[BBS_LOCK_SLOTS];

    // The spill buckets (1.3.0). A full table used to count nothing: one
    // wrong password against each of eight handles (WHO lists them, and
    // sign-up makes more) and every other account could be guessed at one
    // password a call, for ever. Every handle has a bucket by its name, so
    // there is nothing here to fill. The price is that handles sharing a
    // bucket share its lock, which only a full table can ever start.
    // spillN_ at BBS_LOCK_FAILS is a lock running from spillAt_, below it a
    // window that began then.
    static constexpr uint8_t kSpill = 8;
    static uint8_t bucketOf(const char* handle);
    void spillTidy(uint8_t b, uint32_t now);
    uint32_t spillAt_[kSpill] = {};
    uint8_t  spillN_[kSpill]  = {};
};

// ip helpers shared by the shell (dotted quad <-> raw s_addr bytes)
void ipToText(uint32_t ip, char* out, size_t n);
bool ipFromText(const char* s, uint32_t& out);

// localNet: is this address (network order) on the board's own network?
// RFC 1918, link local, 127.0.0.1, and 100.64/10 when cgnat is set (CONFIG
// network, SysConfig::cgnatLocal). The one rule the shell and the backup
// port both ask (1.1.1).
bool localNet(uint32_t netOrder, bool cgnat);

// cgnatAddr: in 100.64.0.0/10, so that a refusal can say which setting
// would let it in (a sysop on Tailscale after 1.1.1 turned it off).
bool cgnatAddr(uint32_t netOrder);

// peerAddr: a socket's peer as the board takes it. The same address on a
// board; the host build maps 127.0.0.3 to 100.64.0.3 for its tests.
uint32_t peerAddr(uint32_t netOrder);
