/*
 * ===========================================================================
 *  µnleashed BBS
 *  Electronic freedom on a microcontroller.
 * ===========================================================================
 *
 * File:         src/core/guard.cpp
 * Module:       Core / abuse tracking
 *
 * Purpose:      Ban list and daily time bank (see guard.h).
 *
 * Libraries:    none (libc)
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

#include "guard.h"
#include "../platform/platform.h"
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <cctype>

namespace {

bool sameUser(const char* a, const char* b) {
    while (*a && *b) {
        if (toupper(static_cast<unsigned char>(*a)) != toupper(static_cast<unsigned char>(*b))) return false;
        ++a; ++b;
    }
    return *a == *b;
}

// banLive: e carries a ban that has not run out. The ONE reading of a ban's
// life (1.2.2): banned(), slotFor(), at() and full() each asked separately,
// and this project's own rule from the load line is one source for a fact
// rather than copies that have to agree.
//
// **A start stamp, not a deadline (1.3.0).** Up to 1.2.2 this read
// `(int32_t)(now - until) < 0`, which is "not yet" only while the two are
// within 2^31 ms of each other, so an expired deadline nobody retired came
// back as a ban after 24.86 days and stayed for 24.86 more. plat::since from
// when the ban started is monotonic for the ban's whole life; the only thing
// it cannot survive is the 32-bit clock coming all the way round (49.7 days)
// onto a stamp still standing, and tick() retires every expired entry within
// a second, from the loop, so none is left standing that long.
bool banLive(const BanList::Entry& e, uint32_t now) {
    return e.bannedAt && plat::since(now, e.bannedAt) < BBS_BAN_MS;
}

// stamp: a time to store where 0 means "none".
uint32_t stamp(uint32_t now) { return now ? now : 1; }

} // namespace

// ===========================================================================
// BanList
// ===========================================================================

// banned: an active ban covers ip. **Sweeps every slot, not only ip's**
// (1.2.2): this runs on every accepted connection, and tick() runs it once a
// second as well (1.3.0).
bool BanList::banned(uint32_t ip, uint32_t now) {
    bool hit = false;
    for (auto& e : slots_) {
        if (!e.bannedAt) continue;                // no ban, or counting a window
        if (!banLive(e, now)) { e = Entry(); continue; }    // ban expired: retired here
        if (e.ip == ip) hit = true;               // on, and the sweep carries on
    }
    return hit;
}

// tick: retire what has run out, from a clock that is guaranteed to run.
void BanList::tick(uint32_t now) {
    banned(0, now);                               // the sweep; 0 is no address
    for (auto& e : slots_) {
        // A window that has run out with no ban in it is forgotten too, so
        // its firstFail is never old enough to wrap.
        if (e.ip && !e.bannedAt && plat::since(now, e.firstFail) > BBS_BAN_WINDOW_MS) e = Entry();
    }
    if (spillHeldAt_ && plat::since(now, spillHeldAt_) >= BBS_BAN_MS) {
        spillHeldAt_ = 0;
        spillFails_  = 0;
        plat::log("guard: the staff password hold has run out; staff may elevate from outside again");
    }
    if (!spillHeldAt_ && spillFails_ && plat::since(now, spillFirst_) > BBS_BAN_WINDOW_MS) spillFails_ = 0;
    if (fullSaid_ && plat::since(now, fullSaid_) > BBS_BAN_WINDOW_MS) fullSaid_ = 0;
}

// ---------------------------------------------------------------------------
// slotFor: the address's entry, made if need be; null when every slot holds
// a ban that is still running.
//
// **This used to fall back to &slots_[0], and that was a live fail-open hole**
// (found 2026-10-05, fixed in 1.2.2). With all BBS_BAN_SLOTS carrying ACTIVE
// bans, a ninth address earning one reset slot 0, which silently lifted a
// real ban. So the table refuses: the ninth ban is not recorded, and eight
// real bans keep standing rather than one being traded for a ninth. Raising
// BBS_BAN_SLOTS would have made it rarer without closing it.
//
// What refusing cost, and 1.3.0 pays back: this table was the only thing
// counting wrong staff passwords, so a full table switched the counting off
// for everybody else. staffFail spills into one board-wide counter instead.
// ---------------------------------------------------------------------------
BanList::Entry* BanList::slotFor(uint32_t ip, uint32_t now) {
    // 0 is this table's empty-slot sentinel, so it cannot also be an
    // address (1.2.2): refused here so that no entry is ever MADE for it.
    if (!ip) return nullptr;
    Entry* slot   = nullptr;
    Entry* empty  = nullptr;
    Entry* oldest = nullptr;      // the stalest entry whose window has run out
    for (auto& e : slots_) {
        // A ban that has run out is as good as an empty slot, whoever owns
        // it. Retired BEFORE the ip match, so nothing here depends on
        // banned() having been called first.
        if (e.bannedAt && !banLive(e, now)) e = Entry();
        if (e.ip && e.ip == ip) { slot = &e; break; }
        if (!e.ip) { if (!empty) empty = &e; continue; }
        // Oldest by elapsed time, not by comparing two raw stamps (1.2.1).
        // **Only an entry whose window has run out** (1.3.0, code review):
        // taking over one still counting threw its count away, so nine
        // addresses taking each other's slots in turn kept every count under
        // three and never earned a ban, never filled the table with bans and
        // so never reached the spill counter either: unlimited guesses. A
        // table of live windows is full in the sense that matters, and the
        // failure spills.
        if (!e.bannedAt && plat::since(now, e.firstFail) > BBS_BAN_WINDOW_MS &&
            (!oldest || plat::since(now, e.firstFail) > plat::since(now, oldest->firstFail)))
            oldest = &e;
    }
    if (!slot) {
        slot = empty ? empty : oldest;
        if (!slot) {
            // Said at most once a ban window, not once an attempt: a refusal
            // logged on every pass is its own lag (the 1.1.2 lesson).
            if (!fullSaid_ || plat::since(now, fullSaid_) > BBS_BAN_WINDOW_MS) {
                char ip4[16];
                ipToText(ip, ip4, sizeof(ip4));
                plat::log("guard: all %d ban slots are running bans; %s is not banned (staff passwords count board-wide)",
                          static_cast<int>(BBS_BAN_SLOTS), ip4);
                fullSaid_ = stamp(now);
            }
            return nullptr;
        }
        *slot = Entry();
        slot->ip = ip;
    }
    return slot;
}

// full: every slot is a running ban, so the next address to earn one will
// not get it. BANS puts it in its title.
bool BanList::full(uint32_t now) const {
    for (const Entry& e : slots_) if (!e.ip || !banLive(e, now)) return false;
    return true;
}

// A window starts at the first thing counted in it, a failure or a held
// answer, and both are forgotten together when it runs out.
static void windowFrom(BanList::Entry& e, uint32_t now) {
    if ((!e.fails && !e.ahead) || plat::since(now, e.firstFail) > BBS_BAN_WINDOW_MS) {
        e.fails     = 0;
        e.ahead     = 0;
        e.firstFail = now;
    }
}

// count: one failure in ip's own entry. 1 started a ban, 0 counted (or the
// address is already banned), -1 there was no slot for it.
int BanList::count(uint32_t ip, uint32_t now) {
    Entry* slot = slotFor(ip, now);
    if (!slot) return -1;
    if (slot->bannedAt) return 0;                 // already banned
    windowFrom(*slot, now);
    if (++slot->fails >= BBS_BAN_TRIES) {
        slot->bannedAt = stamp(now);
        return 1;
    }
    return 0;
}

bool BanList::fail(uint32_t ip, uint32_t now) {
    // The table is full of running bans (slotFor): this failure is not
    // recorded, which is the refusal, and false is the truth, since it
    // started no ban. The caller is dropped by the code that called us.
    return count(ip, now) == 1;
}

// ---------------------------------------------------------------------------
// staffFail: see guard.h. The per-address count first, the spill counter
// only when the table had no room.
//
// **Why one counter and not a second table.** A second per-address table
// has the same hole one level up: fill it too and the counting goes off
// again. One counter has nothing to fill. Its cost is that it cannot tell
// the sysop from the attacker, so when it trips it holds every remote
// elevation, and that is the trade taken on purpose (Rob, 2026-10-06): an
// attacker can slow the sysop's remote elevation, never remove the limit.
// ---------------------------------------------------------------------------
BanList::Fail BanList::staffFail(uint32_t ip, uint32_t now, bool local) {
    const int r = count(ip, now);
    if (r == 1) return Fail::Banned;
    if (r == 0) return Fail::Counted;
    if (local) return Fail::Refused;              // the board's own network: never spilled
    if (spillHeldAt_ && plat::since(now, spillHeldAt_) < BBS_BAN_MS) return Fail::Held;
    // A hold that has run out but not yet been retired by tick() is retired
    // here, so its count starts from nothing now rather than tick zeroing a
    // count this call is about to start (code review: one free guess).
    if (spillHeldAt_) { spillHeldAt_ = 0; spillFails_ = 0; }
    if (!spillFails_ || plat::since(now, spillFirst_) > BBS_BAN_WINDOW_MS) {
        spillFails_ = 0;
        spillFirst_ = now;
    }
    if (++spillFails_ >= BBS_BAN_TRIES) {
        spillHeldAt_ = stamp(now);
        spillFails_  = 0;
        char ip4[16];
        ipToText(ip, ip4, sizeof(ip4));
        plat::log("guard: %u wrong staff passwords from addresses the full ban table had no room for (last %s); "
                  "staff elevation from outside the board's network held %u min",
                  static_cast<unsigned>(BBS_BAN_TRIES), ip4, static_cast<unsigned>(BBS_BAN_MS / 60000u));
        return Fail::Held;
    }
    return Fail::Counted;
}

bool BanList::staffHeld(uint32_t now) const {
    return spillHeldAt_ && plat::since(now, spillHeldAt_) < BBS_BAN_MS;
}

uint32_t BanList::heldMinutes(uint32_t now) const {
    if (!staffHeld(now)) return 0;
    return (BBS_BAN_MS - plat::since(now, spillHeldAt_) + 59999u) / 60000u;
}

uint32_t BanList::minutesLeft(const Entry& e, uint32_t now) {
    if (!banLive(e, now)) return 0;
    return (BBS_BAN_MS - plat::since(now, e.bannedAt) + 59999u) / 60000u;
}

bool BanList::clear(uint32_t ip) {
    if (!ip) return false;                        // 0 is no address, never an entry
    for (auto& e : slots_) {
        if (e.ip == ip) { e = Entry(); return true; }
    }
    return false;
}

// ---------------------------------------------------------------------------
// aheadTake / aheadGive: the login's sysop question taking a line typed
// ahead of it (1.2.1). See guard.h.
// ---------------------------------------------------------------------------
bool BanList::aheadTake(uint32_t ip, uint32_t now) {
    Entry* slot = slotFor(ip, now);
    // No slot to count the allowance in, so it is not given: a held answer
    // that cannot be counted is one that could be repeated for ever, and
    // this is the direction that fails shut.
    if (!slot) return false;
    if (slot->bannedAt) return false;
    windowFrom(*slot, now);
    if (slot->ahead) return false;
    slot->ahead = 1;
    return true;
}

void BanList::aheadGive(uint32_t ip) {
    if (!ip) return;
    for (auto& e : slots_) {
        if (e.ip != ip) continue;
        e.ahead = 0;
        if (!e.fails && !e.bannedAt) e = Entry();   // nothing else to remember
        return;
    }
}

bool BanList::at(uint8_t i, uint32_t now, Entry& out) const {
    if (i >= BBS_BAN_SLOTS) return false;
    const Entry& e = slots_[i];
    if (!e.ip || !banLive(e, now)) return false;
    out = e;
    return true;
}

// ===========================================================================
// LoginGuard
// ===========================================================================

namespace {
// lockLive: the same start-stamp reading as banLive (1.3.0).
template <typename E>
bool lockLive(const E& e, uint32_t now) {
    return e.lockedAt && plat::since(now, e.lockedAt) < BBS_LOCK_MS;
}
} // namespace

bool LoginGuard::locked(const char* handle, uint32_t now) {
    for (auto& e : slots_) {
        if (!e.lockedAt || !sameUser(e.handle, handle)) continue;
        if (lockLive(e, now)) return true;
        e = Entry();                              // lock expired
    }
    const uint8_t b = bucketOf(handle);
    spillTidy(b, now);
    return spillN_[b] >= BBS_LOCK_FAILS;
}

// bucketOf: the handle's spill bucket, the same for any spelling of it.
uint8_t LoginGuard::bucketOf(const char* handle) {
    uint32_t h = 2166136261u;                     // FNV-1a over the upper case
    for (; *handle; ++handle) h = (h ^ static_cast<uint8_t>(toupper(static_cast<unsigned char>(*handle)))) * 16777619u;
    return static_cast<uint8_t>((h ^ (h >> 16)) % kSpill);
}

// spillTidy: a bucket whose window or lock has run out counts nothing.
void LoginGuard::spillTidy(uint8_t b, uint32_t now) {
    const uint32_t age = plat::since(now, spillAt_[b]);
    if (spillN_[b] >= BBS_LOCK_FAILS ? age >= BBS_LOCK_MS : age > BBS_LOCK_WINDOW_MS) spillN_[b] = 0;
}

void LoginGuard::tick(uint32_t now) {
    for (uint8_t b = 0; b < kSpill; ++b) spillTidy(b, now);
    for (auto& e : slots_) {
        if (!e.handle[0]) continue;
        if (e.lockedAt ? !lockLive(e, now) : plat::since(now, e.firstFail) > BBS_LOCK_WINDOW_MS) e = Entry();
    }
}

// ---------------------------------------------------------------------------
// fail: count inside the window; reuse an empty or the oldest slot
// ---------------------------------------------------------------------------
bool LoginGuard::fail(const char* handle, uint32_t now) {
    Entry* slot  = nullptr;
    Entry* empty = nullptr;
    Entry* stale = nullptr;                          // window or lock has run out
    for (auto& e : slots_) {
        if (e.handle[0] && sameUser(e.handle, handle)) { slot = &e; break; }
        if (!e.handle[0]) { if (!empty) empty = &e; continue; }
        bool done = e.lockedAt ? !lockLive(e, now)
                               : plat::since(now, e.firstFail) > BBS_LOCK_WINDOW_MS;
        if (done && (!stale || plat::since(now, e.firstFail) > plat::since(now, stale->firstFail))) stale = &e;
    }
    if (!slot) {
        slot = empty ? empty : stale;
        // every slot holds a live counter or lock: never evict one, since
        // that is how an attacker would clear a victim's failures
        if (!slot) {
            // Counted in the handle's bucket (1.3.0, guard.h), and the call
            // ended either way, as before.
            const uint8_t b = bucketOf(handle);
            spillTidy(b, now);
            if (spillN_[b] >= BBS_LOCK_FAILS) return true;
            if (!spillN_[b]) spillAt_[b] = now;
            if (++spillN_[b] >= BBS_LOCK_FAILS) {
                spillAt_[b] = now;
                plat::log("guard: the lockout table is full; handles sharing %s's count locked %u min", handle,
                          static_cast<unsigned>(BBS_LOCK_MS / 60000u));
            }
            return true;
        }
        *slot = Entry();
        strncpy(slot->handle, handle, BBS_USER_MAX);
    }
    if (slot->lockedAt) {
        if (lockLive(*slot, now)) return false;
        slot->fails    = 0;                          // an expired lock: start again
        slot->lockedAt = 0;
    }
    if (!slot->fails || plat::since(now, slot->firstFail) > BBS_LOCK_WINDOW_MS) {
        slot->fails     = 0;
        slot->firstFail = now;
    }
    if (++slot->fails >= BBS_LOCK_FAILS) {
        slot->lockedAt = stamp(now);
        return true;
    }
    return false;
}

void LoginGuard::clear(const char* handle) {
    for (auto& e : slots_) {
        if (e.handle[0] && sameUser(e.handle, handle)) e = Entry();
    }
}

// ===========================================================================
// IP text helpers
// ===========================================================================

void ipToText(uint32_t ip, char* out, size_t n) {
    const uint8_t* p = reinterpret_cast<const uint8_t*>(&ip);
    snprintf(out, n, "%u.%u.%u.%u", p[0], p[1], p[2], p[3]);
}

bool ipFromText(const char* s, uint32_t& out) {
    uint8_t b[4];
    for (int i = 0; i < 4; ++i) {
        if (!isdigit(static_cast<unsigned char>(*s))) return false;
        char* end = nullptr;
        long v = strtol(s, &end, 10);
        if (v < 0 || v > 255) return false;
        b[i] = static_cast<uint8_t>(v);
        s = end;
        if (i < 3) {
            if (*s != '.') return false;
            ++s;
        }
    }
    if (*s && *s != ' ') return false;
    memcpy(&out, b, 4);
    return true;
}

// ---------------------------------------------------------------------------
// localNet: the one rule for "on the board's own network" (1.1.1).
//
// There were two: the shell's (Bbs::localAddr, on the dotted quad, which
// took 127.0.0.1 exactly) and the backup port's (on the raw address, which
// took all of 127/8), and both counted 100.64/10 unconditionally. That range
// is the carrier's shared space as much as Tailscale's, so since 1.1.1 it is
// local only when CONFIG network says so (SysConfig::cgnatLocal).
//
// Loopback is 127.0.0.1 alone. A board is never called over loopback; the
// host harness is, and it calls from 127.0.0.2 to stand for "from outside".
// ---------------------------------------------------------------------------
bool localNet(uint32_t netOrder, bool cgnat) {
    const uint8_t* o = reinterpret_cast<const uint8_t*>(&netOrder);
    if (o[0] == 127) return o[1] == 0 && o[2] == 0 && o[3] == 1;
    return o[0] == 10 ||
           (o[0] == 172 && (o[1] & 0xF0) == 16) ||
           (o[0] == 192 && o[1] == 168) ||
           (o[0] == 169 && o[1] == 254) ||                        // link local
           (cgnat && o[0] == 100 && (o[1] & 0xC0) == 64);         // 100.64/10
}

bool cgnatAddr(uint32_t netOrder) {
    const uint8_t* o = reinterpret_cast<const uint8_t*>(&netOrder);
    return o[0] == 100 && (o[1] & 0xC0) == 64;
}

// peerAddr: the address a caller is taken to have come from. The board's is
// the socket's. The host build has no carrier NAT to call from, so there a
// caller from 127.0.0.3 stands for one at 100.64.0.3 (test_cgnat_local),
// and nothing else changes.
uint32_t peerAddr(uint32_t netOrder) {
#ifdef BBS_HOST
    const uint8_t* o = reinterpret_cast<const uint8_t*>(&netOrder);
    if (o[0] == 127 && o[1] == 0 && o[2] == 0 && o[3] == 3) {
        const uint8_t cg[4] = { 100, 64, 0, 3 };
        uint32_t v;
        memcpy(&v, cg, 4);
        return v;
    }
#endif
    return netOrder;
}
