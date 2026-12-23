/*
 * ===========================================================================
 *  µnleashed BBS
 *  Electronic freedom on a microcontroller.
 * ===========================================================================
 *
 * File:         src/core/bbs_rf.cpp
 * Module:       Core / packet radio callers
 *
 * Purpose:      What the core does for a caller who arrives over packet
 *               radio (1.3.0): a Line of kind Rf, opened by the ham plugin
 *               for each connected AX.25 callsign (src/plugins/ham.cpp).
 *
 *               The callsign identifies the caller. An account that carries
 *               that call (its base, the SSID aside) and a radio passphrase
 *               is asked for five of the passphrase's letters by position,
 *               the way BPQ does it, so the whole passphrase never crosses
 *               the air in one login and the account's own password never
 *               crosses it at all. Any other call is a guest named by the
 *               call. No staff over radio, whatever is typed: the line is
 *               F_NOSTAFF, and nothing here or in the remembered-staff path
 *               raises one.
 *
 *               The account is found by its callsign on the background
 *               runner, because that is a walk of users.txt and the radio
 *               login must not hold the other callers' loop (Rule no. 1).
 *
 *               Also here: the PROFILE and USER EDIT rows for the callsign
 *               and passphrase, and what the core refuses over radio.
 *
 * Copyright 2026 - Robert Mech
 * License:      GNU General Public License v3 or later
 * SPDX-License-Identifier: GPL-3.0-or-later
 * ===========================================================================
 */

#include "../config.h"
#if BBS_HAS_HAM                 // left out on a board with no pins for a TNC
#include "bbs.h"
#include "bbs_util.h"
#include "ax25.h"
#include "fx.h"
#include "runner.h"
#include "sysconfig.h"
#include "users.h"
#include "plugin.h"
#include "../platform/platform.h"

#include <cctype>
#include <cstdio>
#include <cstring>
#include <new>

namespace {

// ---------------------------------------------------------------------------
// The callsign lookup, one at a time board-wide. Only the handle comes back:
// the loop then reads the account through the handle index the way a telnet
// login does, so the runner's UserRec stays on the runner's stack. The job
// itself is taken from the heap when the radio first starts (rfPrepare) and
// kept, so a board that never runs the radio pays a pointer for it.
// ---------------------------------------------------------------------------
struct CallJob : runner::Job {
    char          base[8] = {};
    uint32_t      call    = 0;                  // Session::call it is for
    users::Lookup result  = users::Lookup::Missing;
    char          handle[BBS_USER_MAX + 1] = {};
};
CallJob* g_job = nullptr;

void callWork(runner::Job& j) {
    CallJob& c = static_cast<CallJob&>(j);
    UserRec u;
    c.result = users::byCall(c.base, 0, u);
    if (c.result == users::Lookup::Found) snprintf(c.handle, sizeof(c.handle), "%s", u.handle);
    memset(u.rfPass, 0, sizeof(u.rfPass));
}

// The base call from a station name such as "N0CALL-7": upper case, no SSID.
void baseOf(const char* name, char* out, size_t n) {
    size_t i = 0;
    for (; name[i] && name[i] != '-' && i + 1 < n; ++i)
        out[i] = static_cast<char>(toupper(static_cast<unsigned char>(name[i])));
    out[i] = '\0';
}

bool ieqc(char a, char b) {
    return toupper(static_cast<unsigned char>(a)) == toupper(static_cast<unsigned char>(b));
}

constexpr uint8_t kAsk = 5;                     // letters asked a login
constexpr uint8_t kBlanks = 5;                  // empty lines let by at the question

}  // namespace

// ---------------------------------------------------------------------------
// radioOn: the ham plugin is running, so the account rows mean something.
// ---------------------------------------------------------------------------
bool Bbs::radioOn() const {
    const uint8_t i = plugins::indexOf("hamradio");
    return i != 0xFF && plugins::running(i);
}

// rfPrepare: the lookup's job, from the heap once, at the radio's start.
bool Bbs::rfPrepare() {
    if (!g_job) g_job = new (std::nothrow) CallJob();
    return g_job != nullptr;
}

// ---------------------------------------------------------------------------
// rfStart: an RF caller, in place of the welcome and the handle prompt.
// One line of greeting: every byte is air time the channel shares.
// ---------------------------------------------------------------------------
void Bbs::rfStart(Session& s, uint32_t now) {
    Term& t = s.term;
    Timeline& tl = s.tl;
    t.setRadio(true);
    const SysConfig& c = syscfg::get();
    const char* name = c.boardName[0] ? c.boardName : (c.hostname[0] ? c.hostname : BBS_HOSTNAME);
    char buf[80];
    snprintf(buf, sizeof(buf), "%.40s, packet node %u.", name, s.id);
    t.nl(tl);
    t.text(tl, buf);
    t.nl(tl);
    // Accounts or none: a telnet caller may make a new board's first account,
    // but nobody can over the radio, and a guest is not let in while closed.
    if (closedTo(s)) {
        hangup(s, "Closed by the sysop for now. 73.", now);
        return;
    }
    s.lastInput = now;
    s.st = SState::RfWait;
    rfWait(s, now);
}

// ---------------------------------------------------------------------------
// rfWait: post the callsign lookup when the runner's slot is free, and act
// on the answer when it is this call's.
// ---------------------------------------------------------------------------
void Bbs::rfWait(Session& s, uint32_t now) {
    if (!g_job) { hangup(s, "The radio login is not ready. 73.", now); return; }
    if (runner::done(*g_job)) {
        if (g_job->call != s.call) {
            // Somebody else's answer, and they have gone (their own pass
            // would have collected it): free the slot for this one.
            bool theirs = false;
            for (Session* o : all_)
                if (o != &s && o->st == SState::RfWait && o->call == g_job->call) theirs = true;
            if (!theirs) runner::collect(*g_job);
            return;
        }
        const users::Lookup r = g_job->result;
        char handle[BBS_USER_MAX + 1];
        snprintf(handle, sizeof(handle), "%s", g_job->handle);
        runner::collect(*g_job);
        rfFound(s, r, handle, now);
        return;
    }
    if (!runner::idle(*g_job)) return;               // another caller's lookup
    if (!s.line) return;
    baseOf(s.line->name, g_job->base, sizeof(g_job->base));
    g_job->call   = s.call;
    g_job->handle[0] = '\0';
    g_job->work   = callWork;
    g_job->name   = "callsign";
    if (!runner::post(*g_job)) g_job->call = 0;       // tried again next pass
}

// ---------------------------------------------------------------------------
// rfFound: the account that carries this call, or none.
// ---------------------------------------------------------------------------
void Bbs::rfFound(Session& s, users::Lookup r, const char* handle, uint32_t now) {
    Term& t = s.term;
    Timeline& tl = s.tl;
    const SysConfig& cfg = syscfg::get();
    const char* call = s.line ? s.line->name : "";

    if (r == users::Lookup::Error) {
        hangup(s, "Accounts are unavailable. Try again shortly.", now);
        return;
    }
    if (r == users::Lookup::Found) {
        users::Lookup f = users::lookup(handle, s.edit);
        if (f != users::Lookup::Found) {
            hangup(s, "Accounts are unavailable. Try again shortly.", now);
            return;
        }
        snprintf(s.user, sizeof(s.user), "%s", s.edit.handle);
        if (s.edit.locked || logins_.locked(s.user, now)) {
            hangup(s, s.edit.locked ? "This account is locked. Ask the sysop."
                                    : "Too many wrong answers. Try again later.", now);
            return;
        }
        const size_t len = strnlen(s.edit.rfPass, sizeof(s.edit.rfPass));
        if (len >= BBS_RF_PASS_MIN) {
            // Five positions, all different, 1-based. Kept for the whole
            // call, so a wrong answer is asked the same letters again:
            // fresh ones each try would show a listener more of the
            // passphrase than a login ever needs to.
            uint8_t* pos = reinterpret_cast<uint8_t*>(s.pwC);
            for (uint8_t i = 0; i < kAsk; ++i) {
                uint8_t p;
                bool again;
                do {
                    p = static_cast<uint8_t>(1 + plat::random32() % len);
                    again = false;
                    for (uint8_t j = 0; j < i; ++j) if (pos[j] == p) again = true;
                } while (again);
                pos[i] = p;
            }
            pos[kAsk] = 0;                         // empty lines so far (rfAnswer)
            s.passTries = 0;
            char buf[48];
            snprintf(buf, sizeof(buf), "Hello %s.", s.user);
            t.text(tl, buf);
            t.nl(tl);
            rfAsk(s);
            return;
        }
        // An account with the call and no passphrase: in as a guest, said
        // why, unless the call is its handle too (below).
        s.edit = UserRec();
        s.user[0] = '\0';
        t.text(tl, "Set an RF pass in PROFILE by telnet.");
        t.nl(tl);
    }
    // A call that is an account's handle (every account from before 1.3.0
    // named after its owner's call) is that account's, not a guest's.
    {
        char base[8];
        baseOf(call, base, sizeof(base));
        UserRec other;
        const users::Lookup a = users::lookup(call, other);
        const users::Lookup b = users::lookup(base, other);
        if (a != users::Lookup::Missing || b != users::Lookup::Missing) {
            hangup(s, "Set Callsign and RF pass in PROFILE by telnet.", now);
            return;
        }
    }
    if (!cfg.guestEnabled) {
        hangup(s, "No guests on this board. 73.", now);
        return;
    }
    // A guest is named by the call, so the call has to be one a person
    // could hold and a handle the board allows: "SYSOP" and "Q" are valid
    // AX.25 calls.
    if (!ax25::validCall(call) || !users::validHandle(call) || bbsu::ieq(call, "SYSOP")) {
        hangup(s, "That call cannot log in here. 73.", now);
        return;
    }
    snprintf(s.user, sizeof(s.user), "%s", call);
    if (handleOnline(s, s.user)) {
        hangup(s, "Your call is on another line now. 73.", now);
        return;
    }
    loginGuest(s, now);
}

// ---------------------------------------------------------------------------
// rfAsk: the question, with the positions it wants.
// ---------------------------------------------------------------------------
void Bbs::rfAsk(Session& s) {
    // Each question is a strike against the handle when it is asked, and a
    // right answer clears them. So a caller who hangs up rather than answer,
    // and calls again for letters they know, pays exactly what a wrong
    // answer costs: five a quarter hour, then the handle is locked.
    const uint32_t now = plat::millis();
    if (logins_.locked(s.user, now) || logins_.fail(s.user, now)) {
        hangup(s, "Too many wrong answers. Try again later.", now);
        return;
    }
    const uint8_t* pos = reinterpret_cast<const uint8_t*>(s.pwC);
    char buf[64];
    snprintf(buf, sizeof(buf), "Passphrase letters %u %u %u %u %u:",
             pos[0], pos[1], pos[2], pos[3], pos[4]);
    s.term.text(s.tl, buf);
    s.term.nl(s.tl);
    s.ed.begin(BBS_PASS_MAX, LineEditor::F_STAY);
    s.st        = SState::RfAnswer;
    s.lastInput = plat::millis();
}

// ---------------------------------------------------------------------------
// rfAnswer: the letters, in the order asked. Spaces between them are fine,
// and case is not asked about: plenty of packet terminals send capitals
// only. Three wrong answers a call hang up, and each counts toward the
// handle's lockout exactly as a wrong password does.
// ---------------------------------------------------------------------------
void Bbs::rfAnswer(Session& s, uint32_t now) {
    Term& t = s.term;
    Timeline& tl = s.tl;
    const uint8_t* pos = reinterpret_cast<const uint8_t*>(s.pwC);
    char got[kAsk];
    uint8_t n = 0;
    bool over = false;
    for (const char* p = s.ed.text(); *p; ++p) {
        if (*p == ' ') continue;
        if (n < kAsk) got[n++] = *p;
        else over = true;
    }
    if (n == 0) {
        // An empty line is no answer: many terminals, and people, send a CR
        // as the link comes up. It is not a wrong one, and nothing is asked
        // again (air time); a station that sends only those is let go.
        uint8_t& blanks = reinterpret_cast<uint8_t*>(s.pwC)[kAsk];
        if (++blanks <= kBlanks) { s.ed.begin(BBS_PASS_MAX, LineEditor::F_STAY); return; }
        hangup(s, "No answer. 73.", now);
        return;
    }
    s.ed = LineEditor();
    if (logins_.locked(s.user, now)) {             // locked by another of this call's links
        memset(s.pwC, 0, sizeof(s.pwC));
        hangup(s, "Too many wrong answers. Try again later.", now);
        return;
    }
    UserRec fresh;                                 // as it is now: locked meanwhile?
    if (users::lookup(s.user, fresh) != users::Lookup::Found) {
        hangup(s, "That account is gone.", now);
        return;
    }
    // Still this station's: staff may have taken the call off the account
    // since the question was asked.
    char mine[8], theirs[8];
    baseOf(s.line ? s.line->name : "", mine, sizeof(mine));
    baseOf(fresh.callsign, theirs, sizeof(theirs));
    if (!theirs[0] || strcmp(mine, theirs) != 0) {
        memset(fresh.rfPass, 0, sizeof(fresh.rfPass));
        hangup(s, "That call is not on the account now.", now);
        return;
    }
    bool ok = n == kAsk && !over;
    const size_t len = strnlen(fresh.rfPass, sizeof(fresh.rfPass));
    for (uint8_t i = 0; ok && i < kAsk; ++i)
        if (pos[i] < 1 || pos[i] > len || !ieqc(got[i], fresh.rfPass[pos[i] - 1])) ok = false;
    memset(got, 0, sizeof(got));
    if (fresh.locked) { hangup(s, "This account is locked. Ask the sysop.", now); return; }
    if (ok) {
        memset(s.pwC, 0, sizeof(s.pwC));
        s.edit = fresh;
        memset(fresh.rfPass, 0, sizeof(fresh.rfPass));
        logins_.clear(s.user);
        t.text(tl, "OK.");
        t.nl(tl);
        completeLogin(s, now);
        return;
    }
    memset(fresh.rfPass, 0, sizeof(fresh.rfPass));
    ++s.passTries;                                 // the strike was taken when it was asked
    plat::log("bbs: node %u wrong radio answer for '%s' (%u)", s.id, s.user, s.passTries);
    if (s.passTries >= BBS_LOGIN_TRIES) {
        hangup(s, "Too many wrong answers. 73.", now);
        return;
    }
    t.text(tl, "Wrong.");
    t.nl(tl);
    rfAsk(s);
}

// ---------------------------------------------------------------------------
// radioRefuses: a command that does not go over radio, said and refused.
// Third-party traffic off (the ham plugin's switch) keeps the places where
// callers off the air write, the room, mail and the forums, off the air.
// ---------------------------------------------------------------------------
bool Bbs::radioRefuses(Session& s, const Command& c) {
    if (!s.term.radio()) return false;
    // Never over the air: the account's password (PASSWORD sends the old
    // and the new one), and the profile, which shows the private fields
    // and the radio passphrase itself.
    static const char* const kNever[] = { "PASSWORD", "PROFILE" };
    for (const char* v : kNever) {
        if (strcmp(c.verb, v) != 0) continue;
        s.term.text(s.tl, "Not over radio. Use telnet for that.");
        s.term.nl(s.tl);
        prompt(s);
        return true;
    }
    if (rfThirdParty_) return false;
    static const char* const kOff[] = { "CHAT", "MAIL", "FORUMS", "UPLINK", "PAGE" };
    for (const char* v : kOff) {
        if (strcmp(c.verb, v) != 0) continue;
        s.term.text(s.tl, "Not over radio here (third-party off).");
        s.term.nl(s.tl);
        prompt(s);
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// PROFILE and USER EDIT: the callsign, and the passphrase once there is one.
// Shown only while the radio runs. The passphrase row appears for an account
// that already had a call when the form opened, so a new call is saved first
// and the passphrase is set on the next PROFILE.
// ---------------------------------------------------------------------------
namespace {
// What a passphrase already set shows as, and a value nobody may choose.
constexpr char kRfMask[] = "********";
}  // namespace

uint8_t Bbs::addRadioFields(Session& s, uint8_t n) {
    if (!radioOn()) return n;
    auto L = [&](const char* narrow, const char* wideText) { return Form::pick(s.term, narrow, wideText); };
    uint8_t at = n;
    // The call as the form opened, to tell a save that changed it (pwB is
    // free on PROFILE and USER EDIT; formDone wipes it).
    snprintf(s.pwB, sizeof(s.pwB), "%s", s.edit.callsign);
    addField(s, n, L("Callsign", "Radio callsign"), s.edit.callsign,
             static_cast<uint8_t>(sizeof(s.edit.callsign) - 1), FF_NONE);
    if (at < Form::kMaxFields)
        s.fields[at].note = s.term.cols() >= 60 ? "Your call, as on the air. Blank or - for none."
                                               : "As on the air. Blank or -: none.";
    if (s.edit.callsign[0]) {
        at = n;
        // One already set shows as stars and the first key replaces it, but
        // what is typed shows: the login asks for its letters by position,
        // so somebody who mistyped it blind could never answer.
        const bool set = s.edit.rfPass[0] != '\0';
        if (set) snprintf(s.edit.rfPass, sizeof(s.edit.rfPass), "%s", kRfMask);
        addField(s, n, L("RF pass", "Radio passphrase"), s.edit.rfPass,
                 static_cast<uint8_t>(sizeof(s.edit.rfPass) - 1), set ? FF_REPLACE : FF_NONE);
        if (at < Form::kMaxFields)
            s.fields[at].note = s.term.cols() >= 60 ? "8 to 16. Sent in the clear by radio; never your password."
                                                   : "8-16. Not your password.";
    }
    return n;
}

namespace {
int8_t fieldFor(const Session& s, const char* buf) {
    for (uint8_t i = 0; i < Form::kMaxFields; ++i)
        if (s.fields[i].buf == buf) return static_cast<int8_t>(i);
    return -1;
}

// rfUntouched: the row still holds the stars it opened with. The flag goes
// with the first key, so stars somebody typed are not mistaken for them.
bool rfUntouched(const Session& s, int8_t i) {
    return (s.fields[i].flags & FF_REPLACE) && !strcmp(s.edit.rfPass, kRfMask);
}
}  // namespace

bool Bbs::checkRadioFields(Session& s) {
    const int8_t ci = fieldFor(s, s.edit.callsign);
    if (ci < 0) return true;                        // the rows were not on this form
    char* call = s.edit.callsign;
    // A lone "-" is none, as it is for a password on a plain ASCII form,
    // where Enter keeps what is there and nothing else could take it off.
    if (!strcmp(call, "-")) call[0] = '\0';
    for (char* p = call; *p; ++p) *p = static_cast<char>(toupper(static_cast<unsigned char>(*p)));
    if (call[0]) {
        ax25::Addr a;
        if (!ax25::validCall(call) || !ax25::parseCall(call, a)) {
            s.form.fail(static_cast<uint8_t>(ci), "A call like N0CALL-7, or - for none", s.term, s.tl);
            return false;
        }
        ax25::formatCall(a, call, sizeof(s.edit.callsign));
        char base[8], was[8];
        baseOf(call, base, sizeof(base));
        baseOf(s.pwB, was, sizeof(was));
        if (strcmp(base, was) != 0) {
            // Nobody may claim a call another account carries, or one that
            // is another account's handle: the station of that name would
            // be asked this account's letters and could never get in.
            UserRec other;
            const users::Lookup r = users::byCall(base, s.edit.id, other);
            // Only when nobody carries it: the lookup fills `other`, and the
            // account named after the call is often the one being edited.
            const bool handle = r != users::Lookup::Found &&
                                users::lookup(base, other) == users::Lookup::Found && other.id != s.edit.id;
            if (r == users::Lookup::Found || handle) {
                // Staff are told whose, so they can take it off there: no
                // list shows callsigns.
                char msg[40];
                if (s.formKind == FormKind::UserEdit)
                    snprintf(msg, sizeof(msg), "That call is %.20s's", other.handle);
                else
                    snprintf(msg, sizeof(msg), "That call is another account's");
                s.form.fail(static_cast<uint8_t>(ci), msg, s.term, s.tl);
                return false;
            }
            if (r == users::Lookup::Error) {
                s.form.fail(static_cast<uint8_t>(ci), "Accounts unavailable, try again", s.term, s.tl);
                return false;
            }
        }
    }
    // No call means no passphrase, but copyRadio does that at the write:
    // emptied here, a save refused for some other row and then made with the
    // call typed back in lost the passphrase without a word.
    const int8_t pi = fieldFor(s, s.edit.rfPass);
    if (pi >= 0 && call[0] && s.edit.rfPass[0] && !rfUntouched(s, pi)) {
        const size_t len = strlen(s.edit.rfPass);
        bool clean = true;
        for (const char* p = s.edit.rfPass; *p; ++p)
            if (*p <= ' ' || *p > '~') clean = false;
        if (len < BBS_RF_PASS_MIN || !clean || !strcmp(s.edit.rfPass, kRfMask)) {
            s.form.fail(static_cast<uint8_t>(pi), "8 to 16 letters, digits or signs", s.term, s.tl);
            return false;
        }
    }
    return true;
}

void Bbs::copyRadio(const Session& s, UserRec& to) {
    if (fieldFor(s, s.edit.callsign) < 0) return;
    snprintf(to.callsign, sizeof(to.callsign), "%s", s.edit.callsign);
    const int8_t pi = fieldFor(s, s.edit.rfPass);
    if (!s.edit.callsign[0]) memset(to.rfPass, 0, sizeof(to.rfPass));
    else if (pi >= 0 && !rfUntouched(s, pi))         // still the stars: the one in the file stands
        snprintf(to.rfPass, sizeof(to.rfPass), "%s", s.edit.rfPass);
}

// setEdit: the record about to be written, back into the form's buffers,
// which stay on screen if the write is refused. The passphrase row goes back
// to its stars rather than showing what was read from the file.
void Bbs::setEdit(Session& s, const UserRec& from) {
    const int8_t pi = fieldFor(s, s.edit.rfPass);
    const bool stars = pi >= 0 && rfUntouched(s, pi);
    s.edit = from;
    if (stars) snprintf(s.edit.rfPass, sizeof(s.edit.rfPass), "%s", kRfMask);
}

#endif  // BBS_HAS_HAM
