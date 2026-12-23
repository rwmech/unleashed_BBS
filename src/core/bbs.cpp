/*
 * ===========================================================================
 *  µnleashed BBS
 *  Electronic freedom on a microcontroller.
 * ===========================================================================
 *
 * File:         src/core/bbs.cpp
 * Module:       Core / sessions and scheduler
 *
 * Purpose:      BBS core loop: listener, 6 caller nodes, the busy line,
 *                  the hidden sysop node, connect-time detection, welcome and
 *                  motd screens, handle prompt, idle and time-limit timers,
 *                  message delivery, and paged output. Commands live in
 *                  bbs_shell.cpp and bbs_sysop.cpp.
 *
 * Libraries:    BSD sockets (lwIP on ESP32, libc on host)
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
#include "space.h"            // the kept free-space figures (1.1.2)
#include "runner.h"           // the background runner (1.1.2)
#include "bbs_util.h"
#include "fx.h"
#include "clock.h"
#include "sysconfig.h"
#include "calllog.h"
#include "photos.h"            // retention for every camera, on the runner (1.2.0)
#include "portmap.h"           // the router asked to forward the ports (1.2.2)
#include "plugin.h"
#include "recovery.h"
#include "silent.h"
#include "../plugins/chat.h"
#include "../plugins/announce.h"    // its post's socket, for SYS's count (1.3.0)
#include "../platform/platform.h"
#if BBS_HAS_SSH
#include "sshd.h"
#endif

#include <sys/types.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <climits>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <cctype>
#if __has_include("sdkconfig.h")
#include "sdkconfig.h"                 // CONFIG_ESP_TASK_WDT_TIMEOUT_S, on the board
#endif

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

using namespace bbsu;

namespace {

constexpr uint32_t kEscIdleMs = 150;     // lone ESC resolves after this

// The task watchdog's timeout, for the restart notice (BN-twdt-2). Filled in
// from the build's own setting so the words cannot drift from the timer; the
// host has no watchdog and says what sdkconfig.defaults sets.
#ifdef CONFIG_ESP_TASK_WDT_TIMEOUT_S
constexpr unsigned kWdtSecs = CONFIG_ESP_TASK_WDT_TIMEOUT_S;
#else
constexpr unsigned kWdtSecs = 30;
#endif
const char kBusyMsg[] = "\r\nBUSY\r\n";  // overflow beyond the busy line

// ---------------------------------------------------------------------------
// DirectSink: immediate best-effort send for telnet negotiation replies
// ---------------------------------------------------------------------------
class DirectSink : public ByteSink {
public:
    explicit DirectSink(int fd) : fd_(fd) {}
    bool put(const uint8_t* d, size_t n) override {
        return send(fd_, d, n, MSG_DONTWAIT | MSG_NOSIGNAL) == static_cast<ssize_t>(n);
    }
private:
    int fd_;
};

// ---------------------------------------------------------------------------
// sessSend: Timeline send callback, mirrors to a snooping sysop
// ---------------------------------------------------------------------------
// mirrorTo: a copy of a caller's output to the sysop snooping it, best
// effort, by whatever the sysop is connected through.
void mirrorTo(Session* w, const uint8_t* d, size_t n) {
    if (!w || !Bbs::live(*w) || w->st != SState::Snoop || !n) return;
    if (w->line) { w->line->ops->write(*w->line, d, n); return; }   // a sysop on a stream line
#if BBS_HAS_SSH
    if (w->link) { sshd::write(w->link, d, n); return; }            // a sysop on SSH
#endif
    send(w->fd, d, n, MSG_DONTWAIT | MSG_NOSIGNAL);
}

int sessSend(void* ctx, const uint8_t* d, size_t n) {
    Session* s = static_cast<Session*>(ctx);
    // A stream line (1.3.0): to the producer, which takes what its window or
    // buffer has room for. The rest waits for the next pass, as a full ring
    // does for SSH.
    if (s->line) {
        size_t w = s->line->ops->write(*s->line, d, n);
        if (w > n) w = n;
        mirrorTo(s->snooper, d, w);
        if (w < n) s->wantWrite = true;
        return static_cast<int>(w);
    }
#if BBS_HAS_SSH
    // An SSH caller: into the link's ring, for the SSH task to encrypt and
    // send. A full ring takes what fits; the rest waits for the next pass.
    if (s->link) {
        int w = sshd::write(s->link, d, n);
        if (w < 0) return -1;
        if (w > 0) mirrorTo(s->snooper, d, static_cast<size_t>(w));
        if (static_cast<size_t>(w) < n) s->wantWrite = true;
        return w;
    }
#endif
    ssize_t r = send(s->fd, d, n, MSG_DONTWAIT | MSG_NOSIGNAL);
    if (r < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK) { s->wantWrite = true; return 0; }
        return -1;
    }
    if (r > 0) mirrorTo(s->snooper, d, static_cast<size_t>(r));   // best effort
    if (static_cast<size_t>(r) < n) s->wantWrite = true;
    return static_cast<int>(r);
}

// ---------------------------------------------------------------------------
// keyTramp: Term::feed callback into Bbs::onKey
// ---------------------------------------------------------------------------
struct KeyCtx { Bbs* bbs; Session* s; uint32_t now; };

void keyTramp(void* c, int k) {
    KeyCtx* kc = static_cast<KeyCtx*>(c);
    kc->bbs->onKey(*kc->s, k, kc->now);
}

void setNonBlocking(int fd) {
    int fl = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, fl | O_NONBLOCK);
}

// sayLine: one line in one colour, ended.
void sayLine(Term& t, Timeline& tl, Color c, const char* text) {
    t.color(tl, c);
    t.text(tl, text);
    t.nl(tl);
}

} // namespace

// ===========================================================================
// Lifecycle
// ===========================================================================

Bbs& Bbs::instance() {
    static Bbs bbs;   // static storage, never on a task stack
    return bbs;
}

// ---------------------------------------------------------------------------
// begin: wire the session table, bind the single dial-in port
// ---------------------------------------------------------------------------
bool Bbs::begin(uint16_t port) {
    plat::markLoop();                 // the loop's task: its opens are the ones tallied (1.1.2)
    noteBoot();                       // why we are here, before anything else

    // Every account gets an identity before anything can refer to one.
    // Accounts written before ids existed carry 0, and this is the one pass
    // that fixes them: it runs before the listener is up, so nobody can be
    // logging in while the file is being rewritten.
    users::assignIds();
    // The call figures, out of users.txt into a file of their own (1.1.2):
    // once, on the first boot of this firmware; nothing on every one after.
    users::statsMigrate();
    // What a login's password check costs on this board (1.1.2), timed once
    // before anybody can call, so the bench reads it off the console. The
    // check itself runs a slice a pass (users::checkStep).
    plat::log("users: a password check is %lu us of work, done %u rounds a pass",
              static_cast<unsigned long>(users::checkMeasure()),
              static_cast<unsigned>(users::kCheckRounds));
    // The caller log's header and newest calls, read now rather than by the
    // first caller to log off or ask LAST (1.1.2).
    calllog::count();

    // The ring notes waiting from before the restart, counted once so the
    // dashboard can say so without opening the file.
    ringNotesWaiting_ = ringNoteCount();
    // And the last account to elevate to sysop, where missed rings go when
    // CONFIG names no sysop account (sysopAccount).
    sysopLastLoad();

    for (uint8_t i = 0; i < BBS_MAX_NODES; ++i) {
        nodes_[i].id   = static_cast<uint8_t>(i + 1);
        nodes_[i].role = Role::Caller;
        all_[i] = &nodes_[i];
    }
    busy_.id    = BBS_MAX_NODES + 1;
    busy_.role  = Role::Busy;
    sysop_.id   = 0;
    sysop_.role = Role::Sysop;
    all_[BBS_MAX_NODES]     = &busy_;
    all_[BBS_MAX_NODES + 1] = &sysop_;

    lfd_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (lfd_ < 0) { plat::log("bbs: socket() failed errno %d", errno); return false; }

    int one = 1;
    setsockopt(lfd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

    sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family      = AF_INET;
    addr.sin_port        = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);

    if (bind(lfd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0 ||
        listen(lfd_, BBS_LISTEN_BACKLOG) < 0) {
        plat::log("bbs: bind/listen on %u failed errno %d", port, errno);
        close(lfd_);
        lfd_ = -1;
        return false;
    }
    setNonBlocking(lfd_);
    port_ = port;

    uint8_t coreCount = 0;
    const Command* core = coreCommands(coreCount);
    tables_[0]  = CommandTable{ core, coreCount, 0xFF };
    tableCount_ = 1;

    plat::HeapStats h = plat::heap();
    heapBaseline_ = h.freeBytes;
    // The free-space figures, measured on the runner (1.1.2): every screen
    // and the plugins' write guard read what this finds.
    space::refresh(true);
    plat::backupButtonBegin(syscfg::get().backupGpio);
    plat::activityLedBegin(syscfg::get().ledGpio);
    plat::log("bbs: %s %s listening on %u, %u nodes", BBS_NAME, BBS_VERSION_SHOWN, port, BBS_MAX_NODES);
    plat::log("bbs: session %u bytes, pool %u bytes (static), heap free %u",
              static_cast<unsigned>(sizeof(Session)),
              static_cast<unsigned>(sizeof(Session) * kSessions),
              static_cast<unsigned>(h.freeBytes));
#if BBS_HAS_SSH
    // SSH on this same port (1.1.2), and on a port of its own where the
    // board speaks first. If it cannot start, telnet carries on as it always
    // has and SYS says why.
    if (sshd::begin()) sshListen();
#endif
    return true;
}

bool Bbs::registerCommands(const Command* list, uint8_t count, uint8_t plugin) {
    if (!list || !count || tableCount_ >= kCommandTables) return false;
    tables_[tableCount_++] = CommandTable{ list, count, plugin };
    return true;
}

// ---------------------------------------------------------------------------
// closeCardScreens: nobody may still be reading the card when it goes away.
//
// A ScreenPlayer holds an open file for as long as the screen is playing,
// and at a page break that is until the caller presses a key, which may be
// never. Unmounting under that leaves a descriptor pointing into a torn-down
// filesystem; on the board the VFS slot is reused by the next mount, so the
// stale handle can come back as somebody else's file rather than as an
// error. A screen that stops early is a far smaller thing.
//
// The caller is put back at the prompt rather than left staring at a half
// drawn screen with no way on.
// ---------------------------------------------------------------------------
void Bbs::closeCardScreens(const char* why) {
    endScreens(true, why ? why : "Screen ended: the card was removed.");
}

// ---------------------------------------------------------------------------
// endScreens: closeCardScreens for either place a screen is read from. A
// restore that replaces the board's own screens needs it too (1.1.0): on
// the board esp_littlefs refuses to rename over or remove a file somebody
// has open, so a caller paused at a page break of ABOUT held the restore of
// that one screen up, and it ended "with errors".
//
// Where the caller goes depends on where they were, and before 1.1.0 every
// one of them was put in the shell. A caller still on the welcome screen,
// not logged in, landed at no prompt with no account, and nothing they typed
// did anything until the line timed out. The welcome now ends as it would
// have: on to the handle prompt. The goodbye screen ends on its line noise,
// the busy line on its countdown, and a screen in the shell goes wherever it
// was leading, as if it had played to the end.
// ---------------------------------------------------------------------------
void Bbs::endScreens(bool card, const char* why) {
    uint32_t now = plat::millis();
    for (uint8_t i = 0; i < kSessions; ++i) {
        Session& s = *all_[i];
        if (s.st == SState::Free || !s.scr.active() || s.scr.onCard() != card) continue;
        s.scr.close();
        if (s.st == SState::Intro || s.st == SState::BusyWait) continue;   // serviceSession moves on
        if (s.st == SState::Closing) {
            if (s.pendingTail) {
                s.pendingTail = false;
                fx::lineNoise(s.term, s.tl, 12, 300);
                fx::hangup(s.term, s.tl);
            }
            continue;
        }
        if (s.st == SState::AnyKey || s.st == SState::More) s.st = SState::Shell;
        s.term.color(s.tl, Color::Grey);
        s.term.nl(s.tl);
        s.term.text(s.tl, why);
        if (s.st != SState::Shell) continue;
        if (!screenEnded(s, now) && s.loggedIn) prompt(s);
    }
}

// ---------------------------------------------------------------------------
// dropPluginCommands: forget every plugin's commands, keeping the core's.
//
// A config reload stops the plugins and starts them again, and each one
// registers its command table on the way up. Nothing was taking the old
// registrations back down, so the table grew by the number of running
// plugins on every reload until it was full, and from then on whichever
// plugins came last silently had no commands at all. Not a dangling pointer,
// because the tables are static, but a caller typing ANNOUNCE was told
// "Unknown command" on a board where the plugin was running fine.
//
// The core's tables stay (plugin 0xFF): table 0 is registered in begin(),
// and the cameras' verbs (cameras.cpp, 1.2.0) come and go with the cameras
// themselves, whichever plugins they belong to.
// ---------------------------------------------------------------------------
void Bbs::dropPluginCommands(uint32_t mask) {
    // The tables of the plugins in mask go; the rest close up behind them in
    // the order they were registered (1.1.2: a save of one plugin's page
    // restarts only that plugin, and only its commands are registered again).
    uint8_t w = 1;
    for (uint8_t t = 1; t < tableCount_; ++t) {
        const uint8_t pl = tables_[t].plugin;
        if (pl != 0xFF && pl < 32 && (mask & (1u << pl))) continue;
        tables_[w++] = tables_[t];
    }
    for (uint8_t t = w; t < tableCount_; ++t) tables_[t] = CommandTable{};
    tableCount_ = w;
}

bool Bbs::hasCommands(const Command* list) const {
    for (uint8_t t = 0; t < tableCount_; ++t) if (tables_[t].list == list) return true;
    return false;
}

void Bbs::dropCommands(const Command* list) {
    uint8_t keep = 0;
    for (uint8_t t = 0; t < tableCount_; ++t)
        if (t == 0 || tables_[t].list != list) tables_[keep++] = tables_[t];
    for (uint8_t t = keep; t < tableCount_; ++t) tables_[t] = CommandTable{};
    tableCount_ = keep;
}

// ===========================================================================
// Plugin-facing helpers
// ===========================================================================

// ---------------------------------------------------------------------------
// own: hand the session's keys to a plugin until it releases them. The
// caller keeps their node and their call time; only the idle clock pauses.
// ---------------------------------------------------------------------------
bool Bbs::own(Session& s, uint8_t plugin) {
    if (s.st == SState::Free || s.role == Role::Busy || !s.loggedIn) return false;
    s.owner     = plugin;
    s.ownerData = 0;
    s.ed    = LineEditor();
    s.st    = SState::Plugin;
    return true;
}

void Bbs::release(Session& s) {
    if (s.owner == 0xFF) return;
    s.owner     = 0xFF;
    s.rawInput  = false;         // whatever was transferring is not any more
    s.ownerData = 0;
    if (s.st == SState::Plugin) {
        s.term.reset(s.tl);
        s.term.cursor(s.tl, true);
        prompt(s);
    }
}

bool Bbs::owns(const Session& s, uint8_t plugin) const {
    return s.owner == plugin && s.st == SState::Plugin;
}

// sayTo: a line on a caller's screen, then put back whatever they were at
void Bbs::sayTo(Session& s, Color c, const char* text) {
    if (s.st == SState::Free || !live(s)) return;
    Term& t = s.term;
    t.reset(s.tl);
    t.nl(s.tl);
    t.color(s.tl, c);
    t.text(s.tl, text);
    t.reset(s.tl);
    if (s.st != SState::Plugin) redrawInput(s);
}

void Bbs::eachSession(EachFn fn, void* ctx) {
    if (!fn) return;
    for (Session* s : all_) fn(ctx, *s);
}

void Bbs::setDoing(Session& s, const char* what) {
    strncpy(s.doing, what ? what : "", BBS_DOING_MAX);
    s.doing[BBS_DOING_MAX] = '\0';
}

uint8_t Bbs::activeNodes() const {
    uint8_t n = 0;
    for (const auto& s : nodes_) if (s.st != SState::Free) ++n;
    return n;
}

// ---------------------------------------------------------------------------
// publicNodes / publicBusy: what the board looks like from outside.
//
// The sysop line is a seventh line that is not there most of the time and
// is hidden by default. When a sysop is on it and has made themselves
// visible, leaving them out means a board with somebody on it advertises
// itself as empty, so they count on both sides of the figure.
// ---------------------------------------------------------------------------
static bool sysopCounts(const Session& s) {
    return s.st != SState::Free && s.visible && !s.lurk;
}

const char* Bbs::preLoginName(const Session& s) {
    return (s.st == SState::Detect || s.st == SState::Intro) ? "(connecting)"
                                                             : "(logging in)";
}

// A node a stream line keeps (1.3.0) is not one an outside caller can reach
// while the line is idle, so it is not offered; with a caller on it, it is
// counted on both sides like any other.
uint8_t Bbs::publicNodes() const {
    uint8_t kept = 0;
    for (const auto& s : nodes_) if (s.st == SState::Free && (reserved_ & (1u << s.id))) ++kept;
    return static_cast<uint8_t>(BBS_MAX_NODES - kept + (sysopCounts(sysop_) ? 1 : 0));
}

uint8_t Bbs::publicBusy() const {
    return static_cast<uint8_t>(activeNodes() + (sysopCounts(sysop_) ? 1 : 0));
}

// ---------------------------------------------------------------------------
// tick: one pass of the cooperative scheduler
// ---------------------------------------------------------------------------
void Bbs::tick() {
    if (lfd_ < 0) return;

    fd_set rfds, wfds;
    FD_ZERO(&rfds);
    FD_ZERO(&wfds);
    int maxfd = lfd_;
    FD_SET(lfd_, &rfds);
#if BBS_HAS_SSH
    if (sshLfd_ >= 0) {
        FD_SET(sshLfd_, &rfds);
        if (sshLfd_ > maxfd) maxfd = sshLfd_;
    }
#endif
    for (Session* s : all_) {
        if (s->fd < 0) continue;
        // backpressure: leave input in the socket while earlier input waits
        // or the output buffer is nearly full (a pasted burst must not
        // overflow the Timeline and lose output)
        if (!s->rxLen && s->tl.freeBytes() >= BBS_RX_ROOM) FD_SET(s->fd, &rfds);
#if BBS_HAS_SSH
        // An SSH link's descriptor is always writable, so waiting on it would
        // spin; the SSH task drains the ring and the next pass pumps again.
        if (s->wantWrite && !s->link) FD_SET(s->fd, &wfds);
#else
        if (s->wantWrite) FD_SET(s->fd, &wfds);
#endif
        if (s->fd > maxfd) maxfd = s->fd;
    }
    backup_.addFds(rfds, wfds, maxfd);

    timeval tv;
    tv.tv_sec  = 0;
    tv.tv_usec = BBS_SELECT_MS * 1000;
    int r = select(maxfd + 1, &rfds, &wfds, nullptr, &tv);
    uint32_t now   = plat::millis();
    uint32_t work0 = plat::micros();        // time the work, not the wait
    if (r <= 0) { FD_ZERO(&rfds); FD_ZERO(&wfds); }
    disk::tally() = disk::Tally();          // what this pass opens (1.1.2)

    // Phase timing. Each mark is one plat::micros(), which is an esp_timer
    // read and costs well under a microsecond against an average pass of 58,
    // so this is affordable to leave in permanently. Leaving it in is the
    // point: a stall that only shows up on Rob's board at hour three is not
    // one a diagnostic build switched on afterwards will ever catch.
    uint32_t mark    = work0;
    uint32_t usAcc   = 0, usSess = 0, usBack = 0, usPlug = 0, usTail = 0;
    uint8_t  slowest = 0;                         // node whose service took longest
    const char* slowDoing = "";                   // and the verb it was running

    if (FD_ISSET(lfd_, &rfds)) {
        acceptAll(now);
        stackWatch("accept", nullptr);
    }
#if BBS_HAS_SSH
    if (sshLfd_ >= 0 && FD_ISSET(sshLfd_, &rfds)) {
        acceptSsh(now);
        stackWatch("accept", nullptr);
    }
#endif
    usAcc = plat::micros() - mark; mark += usAcc;

    {
        uint32_t worstSess = 0;
        for (Session* s : all_) {
            uint32_t s0 = plat::micros();
            bool worked = false;
            if (s->line && s->line->drop)                  { lineDrop(*s->line, now); worked = true; }
            else if (live(*s) && s->rxLen)                 { processInput(*s, now); worked = true; }  // held from before
            else if (s->line) {
                // A stream line (1.3.0) has no descriptor to wait on: its
                // producer is asked, on the same rule select() is given a
                // socket by, whenever the session has room for input.
                if (s->line->ops->read && s->tl.freeBytes() >= BBS_RX_ROOM) { lineRead(*s, now); worked = true; }
            }
            else if (s->fd >= 0 && FD_ISSET(s->fd, &rfds)) { readSession(*s, now);  worked = true; }
            if (s->st != SState::Free)                     { serviceSession(*s, now); worked = true; }
            // After the session, not after the loop, so a new low names the
            // caller and the verb. Only a session that ran anything can have
            // gone deeper, and a line that closed in this pass still counts:
            // the logoff's account write is one of the deep paths.
            if (worked) stackWatch("session", s);
            uint32_t sd = plat::micros() - s0;
            // Which caller, and what they were doing. A stall inside one
            // session is a different bug from one spread across all of
            // them, and the verb is what turns "in session" into something
            // worth opening a file over.
            if (sd > worstSess) { worstSess = sd; slowest = s->id; slowDoing = s->doing; }
        }
    }
    usSess = plat::micros() - mark; mark += usSess;

    backup_.service(rfds, wfds, now);
    serviceBackup(now);
    serviceCard(now);                 // BACKUP SD, RESTORE SD, the nightly one (1.1.0)
    serviceScreens(now);              // SCREENS INSTALL, a step a pass (1.1.1)
    stackWatch("backup", nullptr);
    usBack = plat::micros() - mark; mark += usBack;

    plugins::tick(now);
    stackWatch("plugins", nullptr);
    usPlug = plat::micros() - mark; mark += usPlug;

    plat::activityTick(now);
    space::tick();                   // a free-space measure the runner finished (1.1.2)
    calllog::mirrorTick();           // the caller log's card copy, on the runner (1.1.2)
    photos::tick(now);               // Photos kept in bounds, for every camera: the runner prunes (1.2.0)
    // The router asked to forward the board's ports (1.2.2, core/portmap.*).
    // The ports it is LISTENING on, not the configured ones: a port changed
    // in CONFIG waits for a restart, and forwarding the new number before
    // the board answers on it would send callers to a closed port. A load
    // and a compare in the passes where there is nothing due; the whole
    // thing is a non-blocking UDP exchange, never a runner job, because the
    // runner is serial and a job sitting on a 1.75 s timeout would hold a
    // caller's FILES page behind it.
#if BBS_HAS_SSH
    portmap::tick(now, port(), sshPort());
#else
    portmap::tick(now, port(), 0);
#endif
    board::silentTick(now);          // the switch and the hours: a compare, and a look once a second
    heapWatch(now);
    netWatch(now);                   // what lwIP holds, from lwIP's own thread (1.3.0)
    serviceShutdown(now);
    serviceRing(now);
    stackWatch("tail", nullptr);
    if (!stackCheckAt_ || now - stackCheckAt_ >= 1000) {     // the full read, once a second
        stackCheckAt_ = now ? now : 1;
        stackWatch(nullptr, nullptr);
        // The ban and lockout tables retire what has run out (1.3.0), from
        // this clock because it is the one guaranteed to run: a start stamp
        // left standing for 49.7 days would read as fresh again.
        bans_.tick(now);
        logins_.tick(now);
        // Today's count of calls (1.1.2): worked out here when the day turns
        // (or the clock first comes right), in a pass of the board's own,
        // rather than by whoever logs in first that day. One read of the
        // caller log, then a compare a second.
        calllog::today();
    }
    // Last in the pass, after everything that may write or read (1.1.2). A
    // finished call's figures, in a pass that has written nothing else to
    // flash: each write is a block copied with both cores stopped, and the
    // logoff that queued this one wrote the caller log in its own pass. A
    // hang-up's caller-log record waiting from a pass that had already
    // written goes first, and each write counts in the tally, so only one of
    // the two ever runs in a pass. Then the caller log's read handle for the
    // pass, closed.
    if (!disk::tally().writes) calllog::writeOne();
    if (!disk::tally().writes) users::statsTick();
    calllog::passEnd();
    usTail = plat::micros() - mark;

    uint32_t dt = plat::micros() - work0;

    // Name the phase that owned this pass. Ties do not matter; the biggest
    // one is the one worth looking at.
    const char* phase = "tail";
    uint32_t    worst = usTail;
    if (usAcc  > worst) { worst = usAcc;  phase = "accept";  }
    if (usSess > worst) { worst = usSess; phase = "session"; }
    if (usBack > worst) { worst = usBack; phase = "backup";  }
    if (usPlug > worst) { worst = usPlug; phase = "plugins"; }

    if (dt > loopMaxUs_) {
        loopMaxUs_  = dt;
        worstPhase_ = phase;
        worstNode_  = (phase[0] == 's' && phase[1] == 'e') ? slowest : 0;
        if (worstNode_ && slowDoing)
            snprintf(worstDoing_, sizeof(worstDoing_), "%s", slowDoing);
        else
            worstDoing_[0] = '\0';
    }

    // A slow pass says so on the console, with the split, so the next one of
    // these is read off a log rather than reasoned about. Rate limited to one
    // line a second: a board stalling every pass must not spend the rest of
    // its time describing it.
#ifdef BBS_HOST
    // A test's finer view (1.1.2): BBS_PASS_LOG_US=n logs every pass over n
    // microseconds that is not already a slow pass, so a lag test can say
    // how long the passes it drove took, not only that none reached 50 ms.
    static const uint32_t passLogUs = [] {
        const char* e = getenv("BBS_PASS_LOG_US");
        return e && *e ? static_cast<uint32_t>(strtoul(e, nullptr, 10)) : 0u;
    }();
    if (passLogUs && dt > passLogUs && dt <= BBS_SLOW_PASS_US)
        plat::log("host: pass %luus in %s node %u doing %s, opens %u (%u to write) %luus",
                  static_cast<unsigned long>(dt), phase, static_cast<unsigned>(slowest),
                  slowDoing && *slowDoing ? slowDoing : "-",
                  static_cast<unsigned>(disk::tally().opens), static_cast<unsigned>(disk::tally().writes),
                  static_cast<unsigned long>(disk::tally().us));
#endif
    if (dt > BBS_SLOW_PASS_US) {
        ++slowCount_;
        slowAt_ = now ? now : 1;
#ifdef BBS_HOST
        // Every slow pass, unthrottled, with what the slowest caller was
        // doing (1.1.2): the tests' pass timer. A test reads these lines for
        // the one path it drives, so the one-a-second limit below cannot
        // hide the pass it is looking for behind one it is not.
        plat::log("host: slow pass %luus in %s node %u doing %s, opens %u (%u to write) %luus",
                  static_cast<unsigned long>(dt), phase, static_cast<unsigned>(slowest),
                  slowDoing && *slowDoing ? slowDoing : "-",
                  static_cast<unsigned>(disk::tally().opens), static_cast<unsigned>(disk::tally().writes),
                  static_cast<unsigned long>(disk::tally().us));
#endif
        if (!slowLogAt_ || now - slowLogAt_ >= 1000) {
            slowLogAt_ = now ? now : 1;
            // The opens (1.1.2): how many files the loop opened in this pass,
            // how many of them to write (on flash, a block copied at the close
            // with both cores stopped), and the time the opens alone took.
            plat::log("bbs: slow pass %luus in %s (node %u %s): accept %lu session %lu "
                      "backup %lu plugins %lu tail %lu, opens %u (%u to write) %luus, "
                      "%lu slow since boot",
                      static_cast<unsigned long>(dt), phase,
                      static_cast<unsigned>(slowest),
                      slowDoing && *slowDoing ? slowDoing : "-",
                      static_cast<unsigned long>(usAcc),
                      static_cast<unsigned long>(usSess),
                      static_cast<unsigned long>(usBack),
                      static_cast<unsigned long>(usPlug),
                      static_cast<unsigned long>(usTail),
                      static_cast<unsigned>(disk::tally().opens),
                      static_cast<unsigned>(disk::tally().writes),
                      static_cast<unsigned long>(disk::tally().us),
                      static_cast<unsigned long>(slowCount_));
        }
    }

    loopAvgUs_ = loopAvgUs_ ? (loopAvgUs_ * 7 + dt) / 8 : dt;    // gentle average
    ++loopPasses_;
#ifdef BBS_HAS_LCD
    loadWorkUs_ += dt;                                            // the panel's load line
    if (dt > loadPeakUs_) loadPeakUs_ = dt;
#endif
}

// ===========================================================================
// Backup window
// ===========================================================================

// ---------------------------------------------------------------------------
// serviceBackup: button, notes to the sysop, the Y/N approval prompt
// ---------------------------------------------------------------------------
void Bbs::serviceBackup(uint32_t now) {
    bool sysopOn = sysop_.st != SState::Free && sysop_.loggedIn && live(sysop_);

    // The BOOT-hold watch owns the same button for the first seconds after a
    // start (1.1.0). A hold that is resetting the board is not a request for
    // the backup window, and would otherwise log that the sysop is not on.
    if (!recovery::bootWatching() && plat::backupButtonPressed(now) && !backup_.isOpen()) {
        if (sysopOn) {
            char ip[16] = "0.0.0.0";
            sockaddr_in a;
            socklen_t al = sizeof(a);
            // A sysop on a stream line has no socket to ask: the board's own
            // address is the one a browser on the network reaches.
            if (sysop_.line) snprintf(ip, sizeof(ip), "%s", plat::netInfo().ip);
            else
#if BBS_HAS_SSH
            if (sysop_.link) ipToText(sysop_.link->local, ip, sizeof(ip));   // the SSH task has the socket
            else
#endif
            if (getsockname(sysop_.fd, reinterpret_cast<sockaddr*>(&a), &al) == 0) {
                ipToText(a.sin_addr.s_addr, ip, sizeof(ip));
            }
            backup_.open(now, ip);
        } else if (now - lastBtnLog_ > 10000u) {
            lastBtnLog_ = now;
            plat::log("backup: button pressed, but the sysop is not on the sysop node");
        }
    }

    // the window belongs to the sysop session that opened it
    if (!sysopOn && (backup_.isOpen() || backup_.awaitingApproval())) {
        backup_.decide(false, "sysop left");
        backup_.close("sysop left");
    }

    BackupService::Note n;
    while (backup_.poll(n)) {
        if (sysopOn) post(sysop_, BusKind::Notice, nullptr, n.text);
    }

    if (!backup_.awaitingApproval()) {
        if (sysop_.st == SState::Approve) {             // decided elsewhere (timeout)
            sysop_.term.nl(sysop_.tl);
            prompt(sysop_);
        }
        approvalShown_ = false;
        return;
    }
    if (!approvalShown_ && sysopOn && sysop_.st == SState::Shell && sysop_.ed.active() &&
        !sysop_.scr.active() && sysop_.tl.empty() && sysop_.mb.empty()) {
        showApproval(sysop_);
    }
}

void Bbs::showApproval(Session& s) {
    Term& t = s.term;
    Timeline& tl = s.tl;
    t.reset(tl);
    t.nl(tl);
    t.bell(tl);
    t.color(tl, Color::Yellow);
    t.text(tl, backup_.approvalSummary());
    t.nl(tl);
    t.color(tl, Color::Grey);
    t.text(tl, backup_.approvalDetail());
    t.nl(tl);
    t.color(tl, Color::Yellow);
    t.text(tl, "Accept upload (Y/N)? ");
    t.color(tl, Color::White);
    s.ed = LineEditor();
    s.st = SState::Approve;
    approvalShown_ = true;
}

// ===========================================================================
// Connections
// ===========================================================================

// ---------------------------------------------------------------------------
// sayAndClose: a few words to a caller the board is not taking, and hang up.
//
// The sending side is shut so the words go ahead of the FIN, and what the
// caller has already sent (PuTTY opens with its telnet options) is read off
// first: closing on unread input is a reset, and a terminal that gets one may
// throw away the words with it (1.3.0; the SSH port has always done this).
// Never waits: what has not arrived yet is not waited for.
// ---------------------------------------------------------------------------
static void sayAndClose(int fd, const char* what, size_t len) {
    send(fd, what, len, MSG_DONTWAIT | MSG_NOSIGNAL);
    shutdown(fd, SHUT_WR);
    char sink[128];
    for (int k = 0; k < 8 && recv(fd, sink, sizeof(sink), MSG_DONTWAIT) > 0; ++k) {}
    close(fd);
}

// ---------------------------------------------------------------------------
// acceptAll: banned IPs dropped, free node, else the busy line, else BUSY
// ---------------------------------------------------------------------------
void Bbs::acceptAll(uint32_t now) {
    for (;;) {
        sockaddr_in a;
        socklen_t   al = sizeof(a);
        int fd = accept(lfd_, reinterpret_cast<sockaddr*>(&a), &al);
        if (fd < 0) break;

        uint32_t ipAddr = peerAddr(a.sin_addr.s_addr);   // the host's 127.0.0.3 (guard.h)
        char ip[16];
        ipToText(ipAddr, ip, sizeof(ip));

        if (bans_.banned(ipAddr, now)) {
            close(fd);
            plat::log("bbs: BANNED %s dropped", ip);
            continue;
        }

        // A board that has been shut down answers and says so. Closing the
        // listener instead would give a connection refused, which is
        // indistinguishable from a crashed board, a dead Wi-Fi link or a
        // wrong address, and an unexplained failure is the expensive kind.
        // The board is powered either way, so silence saves nothing.
        if (shutDone_) {
            static const char kDown[] =
                "\r\nThis board has been shut down by the sysop.\r\n"
                "It needs restarting before it can take calls again.\r\n";
            sayAndClose(fd, kDown, sizeof(kDown) - 1);
            plat::log("bbs: SHUTDOWN, refused %s", ip);
            continue;
        }

        setNonBlocking(fd);
        int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
        // a caller that vanishes without closing (C64 switched off) is
        // detected in about idle + interval * count seconds
        int ka[3] = { BBS_KEEPALIVE_IDLE_S, BBS_KEEPALIVE_INTVL_S, BBS_KEEPALIVE_CNT };
#if defined(TCP_KEEPIDLE) && defined(TCP_KEEPINTVL) && defined(TCP_KEEPCNT)
        setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE,  &ka[0], sizeof(int));
        setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &ka[1], sizeof(int));
        setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT,   &ka[2], sizeof(int));
#else
        (void)ka;
#endif
        plat::activityPulse(now);

        // A restore waiting for the board to go quiet, or being put live,
        // takes no new callers: they get the busy line, as if every node
        // were full, rather than a login to a board about to change under
        // them, accounts and all (1.1.0). The busy line still lets the
        // sysop in with BYE and the password.
        Session* slot = backup_.restoring() ? nullptr : freeNode();
        if (slot) {
            openSession(*slot, fd, ip, ipAddr, Role::Caller, now);
            continue;
        }
#if BBS_HAS_SSH
        // The socket budget: the busy line is the first thing given up when
        // the second listener would otherwise leave the backup window or
        // announce without a socket (config.h, BBS_SOCK_RESERVE).
        if (busy_.st == SState::Free && busyFits()) {
#else
        if (busy_.st == SState::Free) {
#endif
            openSession(busy_, fd, ip, ipAddr, Role::Busy, now);
            continue;
        }
        sayAndClose(fd, kBusyMsg, sizeof(kBusyMsg) - 1);
#if BBS_HAS_SSH
        plat::log(busy_.st == SState::Free ? "bbs: BUSY  %s (the busy line held back: socket budget)"
                                           : "bbs: BUSY  %s (overflow, dropped)", ip);
#else
        plat::log("bbs: BUSY  %s (overflow, dropped)", ip);
#endif
    }
}

// ---------------------------------------------------------------------------
// openSession: reset every per-call field and start detection
// ---------------------------------------------------------------------------
void Bbs::openSession(Session& s, int fd, const char* ip, uint32_t ipAddr, Role role, uint32_t now) {
    // Sessions come from a static pool, so this node may still be holding
    // something the last caller on it claimed and never released. Clearing
    // on the way IN is what makes the table safe: an exit path that did not
    // run cannot be relied on, and a stale claim hands the next caller a
    // hard refusal for something they never did.
    claims::releaseAll(s.id);
    // And a fresh allowance of rings for the sysop: three a call means this
    // call, not whatever the last caller on this node left of theirs.
    ringLimits_.forget(s.id);
    s.fd            = fd;
    s.st            = SState::Detect;
    s.call          = ++callSerial_;     // never 0: 0 is "no call" to a runner job
    if (!s.call) s.call = ++callSerial_;
    s.waitFor       = WaitFor::None;
    s.waitArg       = 0;
    s.role          = role;
    s.wantWrite     = false;
    s.negotiated    = false;
    s.rxLen         = 0;
    s.rxPos         = 0;
    s.rawInput      = false;     // a static pool: never inherit a transfer
    strncpy(s.ip, ip, sizeof(s.ip) - 1);
    s.ip[sizeof(s.ip) - 1] = '\0';
    s.ipAddr        = ipAddr;
    s.connectedAt   = now;
    s.lastInput     = now;
    s.lastRx        = now;
    s.closeAt       = 0;
    s.lingerAt      = 0;
    s.noLimits      = false;
    s.fxStep        = 0;
    s.savedCps      = 0;
    s.pendingPrompt = false;
    s.pendingForm   = FormKind::None;
    s.afterKey      = AfterKey::Prompt;
    s.pendingTail   = false;
    s.pendingKnowMore = false;
    s.newAccount      = false;
    s.setupStage      = 0;      // static pool: a half-finished setup is not inherited
    s.sysopAhead      = false;  // nor a held answer to the sysop question
    // Both of these were added in 0.18.0 and neither was reset here, which
    // matters because sessions come from a static pool. A caller who drops
    // the line while the motd is playing leaves pendingLand set, and the
    // next caller on that node is dropped into the chat room by the first
    // screen they play. The same caller can reach it without disconnecting:
    // abortOutput clears pendingPrompt and pendingForm and not these, so a
    // Ctrl-C out of the motd followed by ABOUT lands them somewhere they
    // did not ask to go.
    s.pendingLand   = false;
    s.landing       = false;
    // A half-written message must not survive into the next caller on this
    // node. Sessions come from a static pool, and this buffer is the largest
    // thing in one.
    s.compose[0]    = '\0';
    s.user[0]       = '\0';

    s.loggedIn      = false;
    s.loginAt       = 0;
    s.loginEpoch    = 0;
    s.dayUsedMin    = 0;
    s.timeAdjMin    = 0;
    s.timeWarned    = 0;
    s.idleWarned    = false;
    s.busyLoginUntil = 0;
    s.guest         = false;
    s.rank          = 0;
    s.doing[0]      = '\0';

    s.list          = ListKind::None;
    s.listIdx       = 0;
    s.listSub       = 0;
    s.pageLines     = 0;
    s.nonstop       = false;
    s.moreFrom      = MoreFrom::List;
    s.watch         = ListKind::None;
    s.watchSecs     = 0;
    s.dashPage      = 0;
    s.dashSel       = 0xFF;
    s.watchNext     = 0;
    s.countdown     = 0;
    if (noticeOwed_ == s.id) noticeOwed_ = 0xFF;   // owed to the last caller, not this one
    s.nextTick      = 0;

    s.passTries     = 0;
    s.formKind      = FormKind::None;
    s.confirm       = ConfirmKind::Logoff;
    s.backToUsers   = false;
    s.ulSel = s.ulTop = s.ulCount = 0;
    memset(s.pwA, 0, sizeof(s.pwA));
    memset(s.pwB, 0, sizeof(s.pwB));
    memset(s.pwC, 0, sizeof(s.pwC));
    s.origHandle[0] = '\0';
    s.edit          = UserRec();
    s.level         = Access::None;
    s.perms         = 0;
    s.dnd           = false;
    s.bellOff       = false;
    s.visible       = true;
    s.lurk          = false;
    s.histPos       = -1;
    s.snooper       = nullptr;
    s.line          = nullptr;   // lineOpen sets it after, for a stream line (1.3.0)
#if BBS_HAS_SSH
    s.link          = nullptr;   // a telnet caller until the settle says otherwise
    s.sniff         = 0;
    s.sshAuthed     = false;
    s.sshPwOk       = false;
#endif

    if (role == Role::Caller) {                  // what the board has handled since boot
        ++callsBoot_;
        uint8_t busy = static_cast<uint8_t>(activeNodes() + 1);
        if (busy > peakNodes_) peakNodes_ = busy;
    }

    s.tl.clear();
    s.tl.setCps(0);
    s.tn.reset();
    s.scr.close();
    s.term.setType(TermType::Unknown, Charset::Ascii, 80, 24);
    s.term.setRadio(false);            // a node a radio caller had (1.3.0) is a telnet one now
    s.term.setIacEscape(false);
    s.ed   = LineEditor();
    s.hist = LineHistory();
    s.mb.clear();
    s.det.start(now);

    s.owner         = 0xFF;
    s.acctId        = 0;                 // nobody's figures until a login says whose (1.1.2)
    plat::HeapStats h = plat::heap();
    s.heapAtOpen = h.freeBytes;
    if (role == Role::Busy) {
        plat::log("bbs: busy line CONNECT %s (all nodes in use)", s.ip);
    } else {
        plat::log("bbs: node %u CONNECT %s  nodes %u/%u  heap free %u",
                  s.id, s.ip, activeNodes(), BBS_MAX_NODES, static_cast<unsigned>(h.freeBytes));
    }
}

// ---------------------------------------------------------------------------
// logCall: see bbs.h. One path for a hang-up and for going hidden, so LAST,
// CALLS and WHOIS cannot tell the two apart. The hidden part is not another
// call of the account's: WHOIS would show its last call moving hours after
// everybody was told they had gone.
// ---------------------------------------------------------------------------
void Bbs::logCall(Session& s, uint32_t now, bool hidden) {
    // partAt and loginEpoch move on when staff hide or show, loginAt (the
    // clock of the time limits) does not. The length is the board's own
    // clock, never the time of day: a board with no network has none.
    const uint32_t secs = plat::since(now, s.partAt) / 1000u;
    CallRec r;
    strncpy(r.user, s.user, BBS_USER_MAX);
    strncpy(r.ip, s.ip, sizeof(r.ip) - 1);
    r.node    = s.id;
    r.term    = static_cast<uint8_t>(s.term.type());
    r.charset = static_cast<uint8_t>(s.term.charset());
    uint8_t rank = s.rank > static_cast<uint8_t>(s.level) ? s.rank : static_cast<uint8_t>(s.level);
    r.flags   = static_cast<uint8_t>((s.role == Role::Sysop ? CallRec::F_SYSOP : 0) |
                                     (hidden ? CallRec::F_HIDDEN : 0) |
                                     (s.guest ? CallRec::F_GUEST : 0) |
                                     (s.term.radio() ? CallRec::F_RF : 0) |
                                     (!s.guest && rank >= static_cast<uint8_t>(Access::Sysop)
                                          ? CallRec::F_RANK_SYSOP
                                          : (!s.guest && rank ? CallRec::F_RANK_CO : 0)));
    r.start   = s.loginEpoch;
    r.secs    = secs;
    calllog::append(r);
    saveCallStats(s, now, !hidden);              // queued: written by a later pass (1.1.2)
    s.partAt     = now;                          // the next part, if there is one
    s.loginEpoch = clk::epoch();
}

// showPart: see bbs.h. A hidden part under a minute is not worth one of the
// log's fifty places, but it is still time on the board.
void Bbs::showPart(Session& s, uint32_t now) {
    if (plat::since(now, s.partAt) >= 60000u) { logCall(s, now, true); return; }
    saveCallStats(s, now, false);
    s.partAt     = now;
    s.loginEpoch = clk::epoch();
}

// ---------------------------------------------------------------------------
// closeSession: log the call, bank the minutes, tell the others, release
// ---------------------------------------------------------------------------
void Bbs::closeSession(Session& s, const char* why, uint32_t now) {
    claims::releaseAll(s.id);          // and again on the way out, promptly
    configRelease(s);                        // a dropped line must not lock CONFIG out
    if (noticeOwed_ == s.id) noticeOwed_ = 0xFF;
    // A caller who rang hung up, or the sysop who was rung went: the other
    // one is told, and the note is written, while this session still says
    // who it was.
    ringClosed(s);

    // snoop links in both directions
    for (Session* o : all_) if (o->snooper == &s) o->snooper = nullptr;
    if (s.snooper) {
        Session* w = s.snooper;
        s.snooper = nullptr;
        if (w->st == SState::Snoop) stopSnoop(*w, "Node hung up.");
    }

    if (s.loggedIn) {
        for (uint8_t i = 0; i < plugins::count(); ++i) {          // tell the plugins first
            const Plugin* p = plugins::at(i);
            if (plugins::running(i) && p->onLogoff) p->onLogoff(s);
            if (plugins::running(i) && p->onPresence) p->onPresence(s);
        }
        s.owner = 0xFF;
        // Staff who went hidden had their call logged as it read to everybody
        // else, ended there; what is left is the hidden part (logCall).
        logCall(s, now, !s.visible || s.lurk);
        // The sysop node too since 1.3.0: a visible sysop hanging up used to
        // say nothing while LURK must say exactly what hanging up says, so a
        // silent logoff would have been the tell. Hidden staff leave quietly,
        // because the room already heard them leave when they went.
        if (s.role == Role::Caller || s.role == Role::Sysop) {
            if (s.visible && !s.lurk) {
                char msg[BBS_USER_MAX + 32];
                leaveText(s, msg, sizeof(msg));
                noticeAll(s, msg);
            }
        }
        s.loggedIn = false;
    }

    memset(s.pwA, 0, sizeof(s.pwA));                 // typed passwords never outlive the call
    memset(s.pwB, 0, sizeof(s.pwB));
    memset(s.pwC, 0, sizeof(s.pwC));
    s.form.wipe();
    // And the line editor (1.1.2): a password waiting its turn behind
    // another node's check sits there across passes, and a caller who hangs
    // up meanwhile must not leave it in the slot for the next one.
    s.ed = LineEditor();
#if BBS_HAS_SSH
    if (s.link) {
        // The SSH task sends what is still in the ring, closes the socket
        // and takes the slot back; fd was the link's wake descriptor, which
        // the link keeps. A connection that ended on a wrong password and no
        // right one counts once toward the address's ban, as a wrong staff
        // password at BYE does; getting in afterwards under another name,
        // with no password, does not undo it.
        if (sshd::wrongPasswords(s.link) && !s.sshPwOk && bans_.fail(s.ipAddr, now))
            plat::log("bbs: %s banned after failed SSH logins", s.ip);
        const char* why = sshd::why(s.link);
        if (*why) plat::log("bbs: node %s SSH ended: %s", nodeName(s).t, why);
        sshd::release(s.link);
        s.link = nullptr;
        s.fd   = -1;
    }
#endif
    if (s.line) {
        // A stream line (1.3.0): the producer is told, and hangs up its far
        // end once it has sent what the write callback took. lineClose
        // detaches the Line before it gets here, so a hang-up from the far
        // end is never reported back to the end that hung up.
        cline::Line* l = s.line;
        s.line  = nullptr;
        l->node = 0xFF;
        l->call = 0;
        l->drop = nullptr;
        l->ops->ended(*l, why);
    }
    if (s.fd >= 0) close(s.fd);
    s.fd = -1;
    s.scr.close();
    s.tl.clear();
    s.mb.clear();
    s.list = ListKind::None;
    s.st   = SState::Free;
    s.waitFor = WaitFor::None;
    screensTableRelease();            // a SCREENS reader hanging up (1.1.2)

    // The counter, not plat::heap(), which walks the heap for its largest
    // block with interrupts off: this is on every caller's hang-up (1.1.2).
    plat::log("bbs: node %s HANGUP (%s)  nodes %u/%u  heap free %u",
              nodeName(s).t, why, activeNodes(), BBS_MAX_NODES, static_cast<unsigned>(plat::heapFree()));
}

// ---------------------------------------------------------------------------
// moveSession: carry a live caller to another slot (sysop elevation, DROP).
// Member-wise copy keeps socket, terminal state and pending output; the
// source slot is released without closing anything.
// ---------------------------------------------------------------------------
void Bbs::moveSession(Session& from, Session& to, uint8_t newId, Role role) {
    // Anything this caller is holding moves with them. Their node id is
    // about to change, and a claim filed under the id they left can never be
    // released afterwards, because the owner no longer matches: the resource
    // would be locked until a reboot.
    claims::transfer(from.id, newId);
    // A ring names its caller and its sysop by id too, and a sysop who DROPs
    // or elevates after pressing Q is still the one being rung.
    if (ring_.from == from.id) ring_.from = newId;
    if (ring_.to == from.id)   ring_.to   = newId;
    ringLimits_.move(from.id, newId);
    if (noticeOwed_ == from.id) noticeOwed_ = newId;

    to      = from;
    to.id   = newId;
    to.role = role;

    from.fd       = -1;
    from.line     = nullptr;         // a stream line goes with the caller too (1.3.0)
    if (to.line) to.line->node = newId;
#if BBS_HAS_SSH
    from.link     = nullptr;         // the link went with the caller
#endif
    from.st       = SState::Free;
    from.loggedIn = false;
    from.snooper  = nullptr;
    from.list     = ListKind::None;
    from.scr.detach();
    from.tl.clear();
    from.mb.clear();
}

// ---------------------------------------------------------------------------
// readSession: socket -> telnet filter -> detector or key events
// ---------------------------------------------------------------------------
void Bbs::readSession(Session& s, uint32_t now) {
#if BBS_HAS_SSH
    if (s.link) { sshRead(s, now); return; }
#endif
    uint8_t raw[BBS_RX_CHUNK];
    uint8_t data[BBS_RX_CHUNK];

    ssize_t n = recv(s.fd, raw, sizeof(raw), MSG_DONTWAIT);
    if (n == 0) { closeSession(s, "remote", now); return; }
    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK) return;
        closeSession(s, errno == ECONNRESET ? "remote" : "read error", now);
        return;
    }
#if BBS_HAS_SSH
    // The connect settle: an SSH client's first bytes are "SSH-2.0-". One
    // comparison for a telnet client, whose first byte is IAC or a key.
    if (s.sniff != 0xFF && sshSniff(s, raw, static_cast<size_t>(n), now)) return;
#endif

    plat::activityPulse(now);
    rxSeen_  = static_cast<uint16_t>(rxSeen_ | (1u << s.id));   // for the lights
#if BBS_PANEL_BIG
    panelMoved_ = static_cast<uint16_t>(panelMoved_ | (1u << s.id));   // the panel's pips
#endif
    rxBytes_ += static_cast<uint32_t>(n);
    DirectSink ds(s.fd);
    size_t m = s.tn.filter(raw, static_cast<size_t>(n), data, ds);
    s.lastRx = now;

    // a telnet client spoke first: character mode now, then probe at once
    if (s.st == SState::Detect && s.tn.clientSpoke() && !s.negotiated) {
        s.tn.negotiate(ds);
        s.negotiated = true;
        s.det.probeNow(now, s.tl);
    }

    if (s.term.isAnsi() && s.tn.hasSize()) s.term.setGeometry(s.tn.cols(), s.tn.rows());

    memcpy(s.rxBuf, data, m);
    s.rxLen = static_cast<uint8_t>(m);
    s.rxPos = 0;
    processInput(s, now);
}

// ---------------------------------------------------------------------------
// processInput: handle held input bytes while the Timeline has room; the
// rest waits for the next pass (the socket is not read meanwhile)
// ---------------------------------------------------------------------------
void Bbs::processInput(Session& s, uint32_t now) {
    KeyCtx kc{ this, &s, now };
    while (s.rxPos < s.rxLen) {
        if (s.st == SState::Free) { s.rxLen = s.rxPos = 0; return; }
        if (s.st != SState::Detect && s.tl.freeBytes() < BBS_RX_ROOM) return;
        // The login's steps (1.1.2): what was typed after the password is
        // for the prompt the login ends at, so it waits in the buffer, as
        // it did when the login was one pass, rather than being dropped.
        if (s.st == SState::Waiting && s.waitFor >= WaitFor::Password) return;
        // A plugin in raw mode gets what is left of the buffer in one go,
        // undecoded. One call rather than a byte at a time, because a
        // transfer wants blocks and calling a protocol engine 1,024 times
        // for a 1K block is work for nothing.
        if (s.rawInput && s.owner != 0xFF && plugins::running(s.owner)) {
            // This runs before the byte is read below, so everything from
            // rxPos to rxLen is still theirs. An earlier version decremented
            // rxPos here as though a byte had already been taken, which on
            // the first pass underflowed a uint8_t to 255 and read a long
            // way past the buffer.
            const Plugin* p = plugins::at(s.owner);
            size_t left = static_cast<size_t>(s.rxLen - s.rxPos);
            if (p && p->onBytes && left) p->onBytes(s, s.rxBuf + s.rxPos, left, now);
            s.lastRx = now;
            s.rxLen = s.rxPos = 0;
            return;
        }
        uint8_t b = s.rxBuf[s.rxPos++];
        s.lastRx = now;                              // keeps ESC [ B from splitting into ESC
        if (s.st == SState::Detect) {
            if (s.det.feed(b, now, s.tl) == Detector::Result::Done) onDetected(s, now);
            continue;
        }
        s.term.feed(b, keyTramp, &kc);
    }
    s.rxLen = s.rxPos = 0;
}

// ---------------------------------------------------------------------------
// flush: drain the Timeline to the socket
// ---------------------------------------------------------------------------
void Bbs::flush(Session& s, uint32_t now) {
    if (!live(s) || s.tl.empty()) return;
    s.wantWrite = false;
    int sent = s.tl.pump(now, sessSend, &s);
    if (sent < 0) closeSession(s, "write error", now);
    else if (sent > 0) {
        plat::activityPulse(now);
        txSeen_  = static_cast<uint16_t>(txSeen_ | (1u << s.id));   // for the lights
#if BBS_PANEL_BIG
        panelMoved_ = static_cast<uint16_t>(panelMoved_ | (1u << s.id));   // the panel's pips
#endif
        txBytes_ += static_cast<uint32_t>(sent);
        // Before the login, a serial caller's clock starts when the question
        // has reached them (1.3.0): a welcome at 300 baud takes most of the
        // minute the handle prompt gives, and it was running all the while.
        if (s.line && s.line->kind == cline::Kind::Serial && !s.loggedIn && !s.idleWarned) s.lastInput = now;
    }
}

// ---------------------------------------------------------------------------
// screenEnded: a screen played in the shell is over, whether it ran to its
// end or was cut short (endScreens). One chain of "what comes next" for both,
// so a screen closed under a caller cannot strand them somewhere the screen
// ending would never have left them.
// ---------------------------------------------------------------------------
bool Bbs::screenEnded(Session& s, uint32_t now) {
    if (s.pendingForm != FormKind::None) {
        s.pendingForm = FormKind::None;      // a screen that leads into a form
        pauseFor(s, AfterKey::SignupForm);   // let them read it first
    } else if (s.pendingKnowMore) {
        s.pendingKnowMore = false;           // rules read, now the warning
        pauseFor(s, AfterKey::KnowMore);
    } else if (s.setupStage == 1) {
        // First-boot setup: the setup screen has been read, so the staff
        // passwords form comes next, not the prompt.
        s.pendingPrompt = false;
        setupConfig(s, now);
    } else if (s.pendingLand) {
        // Before pendingPrompt, because playScreen set that too and landing
        // does its own finishing.
        s.pendingLand   = false;
        s.pendingPrompt = false;
        landAfterLogin(s);
    } else if (s.pendingPrompt) {
        s.pendingPrompt = false;
        prompt(s);
    } else {
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// serviceSession: timers, screens, lists, effects, mail, output
// ---------------------------------------------------------------------------
void Bbs::serviceSession(Session& s, uint32_t now) {
    ScreenPlayer::Vars vars{ s.user, s.id, BBS_MAX_NODES };
    Term& t = s.term;
    Timeline& tl = s.tl;

    switch (s.st) {
        case SState::Detect: {
            Detector::Result r = s.det.tick(now, tl);
            if (r == Detector::Result::Done)    onDetected(s, now);
            if (r == Detector::Result::Timeout) hangup(s, "NO RESPONSE", now);
            break;
        }
        case SState::Intro:
            if (s.scr.active()) s.scr.pump(t, tl, vars);
            if (!s.scr.active()) {
#if BBS_HAS_SSH
                if (s.sshAuthed) { sshLogin(s, now); break; }   // the SSH login proved it
#endif
                loginHint(s);
                askName(s);
            }
            break;
#if BBS_HAS_SSH
        case SState::SshWait:
            sshWait(s, now);
            return;
#endif
        case SState::RfWait:
            rfWait(s, now);
            break;
        case SState::Shell:
            if (s.scr.active()) {
                bool more = s.scr.pump(t, tl, vars);
                if (s.scr.pageBreak()) {         // the screen asked for a page turn
                    pauseFor(s, AfterKey::ScreenNext);
                } else if (s.scr.paused()) {
                    showMore(s, MoreFrom::Screen);
                } else if (!more) {
                    screenEnded(s, now);
                }
            }
            break;
        case SState::List:
            serviceList(s);
            break;
        case SState::Watch:
            serviceWatch(s, now);
            break;
        case SState::Fx:
            if (tl.empty()) fxNext(s);
            break;
        case SState::Waiting:
            serviceWait(s, now);
            break;
        case SState::BusyWait:
            if (s.scr.active()) {
                s.scr.pump(t, tl, vars);
                // A far end that has stopped reading never lets the sign end,
                // and nothing else here is timed: it held the busy line, the
                // sysop's way in on a full board, for as long as it liked
                // (1.3.0).
                if (plat::since(now, s.connectedAt) >= BBS_FORM_TIMEOUT_MS) hangup(s, "IDLE TIMEOUT", now);
                break;
            }
            if (s.countdown == 0xFF) {                     // screen done: start counting
                t.reset(tl);
                t.nl(tl);
                t.color(tl, Color::Grey);
                t.text(tl, "Disconnecting in ");
                t.color(tl, Color::White);
                s.countdown = BBS_BUSY_COUNTDOWN;
                char num[4];
                snprintf(num, sizeof(num), "%u", s.countdown);
                t.text(tl, num);
                s.nextTick = now + 1000;
            } else if (static_cast<int32_t>(now - s.nextTick) >= 0) {
                char num[4];
                snprintf(num, sizeof(num), "%u", s.countdown);
                t.eraseBack(tl, static_cast<uint8_t>(strlen(num)));
                --s.countdown;
                snprintf(num, sizeof(num), "%u", s.countdown);
                t.text(tl, num);
                s.nextTick += 1000;
                if (s.countdown == 0) {
                    fx::hangup(t, tl);
                    s.st      = SState::Closing;
                    s.closeAt = now + 3000;
                }
            }
            break;
        case SState::Closing:
            if (s.scr.active()) {
                if (!s.scr.pump(t, tl, vars) && s.pendingTail) {
                    s.pendingTail = false;
                    fx::lineNoise(t, tl, 12, 300);
                    fx::hangup(t, tl);
                }
            }
            flush(s, now);
            if (s.st == SState::Closing) {
                bool drained = tl.empty() && !s.scr.active();
                // Start the clock the moment the last byte is away, not when
                // the send-off began: a slow terminal gets the same five
                // seconds to look at it as a fast one.
                if (drained && !s.lingerAt) s.lingerAt = now + BBS_EXIT_LINGER_MS;
                bool lingered = drained && static_cast<int32_t>(now - s.lingerAt) >= 0;
                if (lingered || static_cast<int32_t>(now - s.closeAt) >= 0)
                    closeSession(s, "hangup", now);
            }
            return;
        default:
            break;
    }

    if (s.st == SState::Free) return;

    if (static_cast<int32_t>(now - s.lastRx) >= static_cast<int32_t>(kEscIdleMs)) {
        KeyCtx kc{ this, &s, now };
        t.idle(keyTramp, &kc);
    }

    checkTimers(s, now);
    deliverMail(s);
    flush(s, now);
}

// ===========================================================================
// Flow
// ===========================================================================

// ---------------------------------------------------------------------------
// onDetected: lock the terminal, set telnet mode, start intro or busy
// ---------------------------------------------------------------------------
void Bbs::onDetected(Session& s, uint32_t now) {
    s.term.setType(s.det.type(), s.det.charset(), s.det.cols(), s.det.rows());

    bool telnet = false;
    if (s.line) {
        // A stream line (1.3.0): no telnet, so nothing is negotiated and an
        // 0xFF is a byte like any other (a file transfer crosses intact).
        s.term.setIacEscape(false);
        s.tn.setEnabled(false);
        // Seven data bits (7E1): an ANSI terminal's colours and cursor, and
        // art in ASCII, because the eighth bit never arrives.
        if ((s.line->flags & cline::F_7BIT) && s.term.isAnsi())
            s.term.setType(TermType::Ansi, Charset::Ascii, s.det.cols(), s.det.rows());
    } else
#if BBS_HAS_SSH
    if (s.link) {
        // SSH: no telnet at all, so no IAC is sent, read or doubled, and an
        // XMODEM or YMODEM block crosses intact. The size is the pty's.
        s.term.setIacEscape(false);
        s.term.setGeometry(s.link->cols.load(), s.link->rows.load());
    } else
#endif
    if (s.term.isPet()) {
        telnet = s.tn.clientSpoke();          // raw C64 clients never see IAC
        s.tn.setEnabled(telnet);
    } else if (s.term.isAnsi() || s.tn.clientSpoke()) {
        if (!s.negotiated) {
            DirectSink ds(s.fd);
            s.tn.negotiate(ds);
            s.negotiated = true;
        }
        telnet = true;
    }
#if BBS_HAS_SSH
    if (!s.link && !s.line) {
#else
    if (!s.line) {
#endif
    s.term.setIacEscape(telnet);
    if (s.term.isAnsi() && s.tn.hasSize()) s.term.setGeometry(s.tn.cols(), s.tn.rows());
    }

    plat::log("bbs: node %s %s (telnet %s)", nodeName(s).t, s.term.name(), telnet ? "on" : "off");
    for (uint8_t i = 0; i < plugins::count(); ++i) {
        const Plugin* p = plugins::at(i);
        if (plugins::running(i) && p->onConnect) p->onConnect(s);
    }
    // A closed board (1.1.0) shows every caller the busy line's sign, in
    // the closed wording, unless it has no accounts at all: then this is
    // the first caller on a fresh board, who registers and runs it.
#if BBS_HAS_SSH
    // The one account a closed board admits, already proved by its SSH
    // password, goes straight in rather than past the closed sign.
    if (lineKind(s) == cline::Kind::Rf) rfStart(s, now);       // radio: no welcome, its own login
    else if (s.role == Role::Busy || (closedTo(s) && users::count() > 0 && !s.sshAuthed)) startBusy(s, now);
#else
    if (lineKind(s) == cline::Kind::Rf) rfStart(s, now);       // radio: no welcome, its own login
    else if (s.role == Role::Busy || (closedTo(s) && users::count() > 0)) startBusy(s, now);
#endif
    else                                                              startIntro(s);
}

// ---------------------------------------------------------------------------
// closedTo: this caller meets the closed board (1.1.0). A caller's line not
// yet logged in, on a board CONFIG board has closed. The busy line is its
// own thing and keeps its own rules, and a caller already on stays on.
// ---------------------------------------------------------------------------
bool Bbs::closedTo(const Session& s) const {
    return s.role == Role::Caller && !s.loggedIn && syscfg::get().closed;
}

namespace {
// The fallback's pass: the lowest live id, and whether the id asked about
// is an account the sysop password marked. A restore can replace users.txt
// and take sysop.last with it, and a backup from before 1.1.0 names no
// sysop_id: the mark travels in users.txt, so it survives both.
struct ClosedFind {
    uint32_t id;
    uint32_t first  = 0;
    bool     marked = false;      // some live account carries the sysop mark
    bool     idMarked = false;    // and the one asked about is one of them
};
void closedFindRow(void* ctx, uint8_t, const UserRec& u) {
    ClosedFind& f = *static_cast<ClosedFind*>(ctx);
    if (u.retired || !u.id) return;
    if (!f.first || u.id < f.first) f.first = u.id;
    if (u.level >= static_cast<uint8_t>(Access::Sysop)) {
        f.marked = true;
        if (u.id == f.id) f.idMarked = true;
    }
}
} // namespace

// ---------------------------------------------------------------------------
// closedAdmits: the account a closed board lets log in (1.1.0, Rob).
// The sysop's account, as CONFIG board names it or the last to elevate
// names it (sysopAccount); with neither, an account the sysop password
// marked; with none of those, the first account, the one that registered
// on the fresh board and is on its way through setup. A pass or two over
// users.txt, at a login on a closed board only.
// ---------------------------------------------------------------------------
bool Bbs::closedAdmits(uint32_t id) {
    if (!id) return false;
    UserRec u;
    if (sysopAccount(u)) return u.id == id;
    ClosedFind f;
    f.id = id;
    users::range(0, 255, closedFindRow, &f);
    return f.marked ? f.idMarked : f.first == id;
}

// closedRefuse: the same words for a handle that exists and one that does
// not, so a closed board says nothing about who has an account on it.
void Bbs::closedRefuse(Session& s, uint32_t now) {
    s.user[0] = '\0';
    plat::log("bbs: node %u login refused, the board is closed", s.id);
    hangup(s, "Closed by the sysop. Call again later.", now);
}

// ---------------------------------------------------------------------------
// linkLine: whether the line is encrypted (1.1.1, Rob; his wording 1.2.1).
//
// Said to every caller once the terminal is known, before any screen, so
// nobody types a password without having been told. Telnet:
// "--> This connection is not securely encrypted", the words in light red;
// SSH: "--> This connection is securely encrypted", "securely encrypted" in
// bright yellow as "Secure." was. Those are 45 and 41 with the marker, so a
// terminal under 47 and 43 columns gets "--> Connection not securely encrypted" (37) and
// "--> Connection securely encrypted" (33): a C64 never wraps it. Until
// 1.2.1 it was "Connection via Telnet is not secure" / "... SSH is Secure.".
// ---------------------------------------------------------------------------
namespace {
struct Link { const char* name; bool secure; };
// linkOf: how this session reached the board: SSH on the boards that have
// it (1.1.2), telnet everywhere else.
// A stream line says what it is (1.3.0): a serial cable or the air, neither
// of them encrypted.
Link linkOf(const Session& s) {
    if (s.line) return Link{ cline::kindName(s.line->kind), false };
#if BBS_HAS_SSH
    if (s.link) return Link{ "SSH", true };
#endif
    return Link{ "Telnet", false };
}
} // namespace

void Bbs::linkLine(Session& s) {
    Term& t = s.term;
    Timeline& tl = s.tl;
    const Link l = linkOf(s);
    // The long form when the marker, it and two columns to spare fit.
    const bool wide = t.cols() > (l.secure ? 42 : 46);
    t.color(tl, Color::Cyan);
    t.text(tl, "--> ");
    t.color(tl, Color::Grey);
    t.text(tl, wide ? "This connection is " : "Connection ");
    if (l.secure) {
        t.color(tl, Color::Yellow);
        t.text(tl, "securely encrypted");
    } else {
        t.color(tl, Color::LightRed);
        t.text(tl, "not securely encrypted");
    }
    t.nl(tl);
}

// signName: the board's name for the built-in busy and closed signs (1.2.1):
// the board's own, else its hostname, as @BOARD@ (screens.cpp). They printed
// BBS_NAME, the software's name, which is not who answered the call. Cut to
// the screen, since a name may be 40 characters.
static void signName(Term& t, Timeline& tl) {
    const SysConfig& c = syscfg::get();
    const char* name = c.boardName[0] ? c.boardName : (c.hostname[0] ? c.hostname : BBS_HOSTNAME);
    // Cut by columns, not bytes: a byte cut through a µ leaves a lone 0xC2,
    // which prints as "?" (the "??nleashed" shape; code review of calls.1).
    t.textCols(tl, name, static_cast<uint8_t>(t.cols() > 1 ? t.cols() - 1 : 39));
}

// ---------------------------------------------------------------------------
// startIntro: detected banner, then the welcome screen
// ---------------------------------------------------------------------------
void Bbs::startIntro(Session& s) {
    Term& t = s.term;
    Timeline& tl = s.tl;
    char line[48];

    t.init(tl);
    t.color(tl, Color::LightGreen);
    snprintf(line, sizeof(line), "%s DETECTED", t.name());
    fx::typewriter(t, tl, line, 25);
    t.nl(tl);
    t.color(tl, Color::Grey);
    snprintf(line, sizeof(line), "Opening node %u ", s.id);
    fx::working(t, tl, line, 700, "OK");
    linkLine(s);
    t.reset(tl);
    // 300 ms was a beat before the welcome cleared the screen; the line
    // above is read, so it stays up long enough to be.
    fx::pause(tl, 900);

    s.st = SState::Intro;
    if (!s.scr.open("welcome", t)) {
        t.cls(tl);
        t.color(tl, Color::White);
        t.text(tl, BBS_NAME);
        t.nl(tl);
        t.color(tl, Color::Cyan);
        fx::rule(t, tl, static_cast<uint8_t>(t.cols() > 40 ? 40 : t.cols() - 2));
        t.nl(tl);
        t.color(tl, Color::Grey);
        t.text(tl, "No welcome screen found.\nUpload data/ with: pio run -t uploadfs\n");
        t.reset(tl);
    }
}

// ---------------------------------------------------------------------------
// startBusy: busy screen, then a countdown (BusyWait state). A key during
// the countdown opens a login that only a sysop password gets past.
// ---------------------------------------------------------------------------
void Bbs::startBusy(Session& s, uint32_t now) {
    (void)now;
    Term& t = s.term;
    Timeline& tl = s.tl;

    t.init(tl);
    // The busy line and the closed sign say how the line is connected too
    // (1.1.1): the caller is about to be asked for nothing, but a sysop's
    // account may type a password at either.
    linkLine(s);
    t.reset(tl);
    fx::pause(tl, 900);
    s.st        = SState::BusyWait;
    s.countdown = 0xFF;                       // not started until the screen ends
    if (closedTo(s)) {
        // The closed board (1.1.0): the busy line's sign and countdown in the
        // closed wording. screens/closed.* when a sysop has drawn one; the
        // words below otherwise. The last line is for the sysop, who may not
        // know their own board's closed sign has a door in it.
        if (s.scr.open("closed", t)) return;
        t.color(tl, Color::White);
        signName(t, tl);
        t.nl(tl);
        t.color(tl, Color::LightRed);
        t.text(tl, "Closed by the sysop for now.");
        t.nl(tl);
        t.color(tl, Color::Grey);
        t.text(tl, "Please try your call later.");
        t.nl(tl);
        t.color(tl, Color::DarkGrey);
        t.text(tl, "The sysop's account: any key logs in.");
        t.nl(tl);
        return;
    }
    if (!s.scr.open("busy", t)) {
        t.color(tl, Color::White);
        signName(t, tl);
        t.nl(tl);
        t.color(tl, Color::LightRed);
        t.text(tl, "Sorry, all lines are busy.");
        t.nl(tl);
        t.color(tl, Color::Grey);
        t.text(tl, "Please try your call later.");
        t.nl(tl);
    }
}

void Bbs::drawNamePrompt(Session& s) {
    Term& t = s.term;
    t.reset(s.tl);
    t.nl(s.tl);
    t.color(s.tl, Color::Cyan);
    t.text(s.tl, "Enter your handle: ");
    t.color(s.tl, Color::White);
}

void Bbs::askName(Session& s) {
    drawNamePrompt(s);
    armName(s);
}

// armName: take a handle on the current line (after an in-place error)
void Bbs::armName(Session& s) {
    s.ed.begin(BBS_USER_MAX, LineEditor::F_STAY);
    s.st         = SState::AskName;
    s.lastInput  = plat::millis();            // the 30/60 s clock starts at the prompt
    s.idleWarned = false;
}

// ---------------------------------------------------------------------------
// loginHint: one line above the first handle prompt saying how to get in
// ---------------------------------------------------------------------------
void Bbs::loginHint(Session& s) {
    const SysConfig& cfg = syscfg::get();
    const char* hint = nullptr;
    // A closed board only reaches here with no accounts (onDetected): its
    // first caller, who registers and runs it. No guests on a closed board.
    if (closedTo(s))                          hint = "New board: type a handle to set it up.";
    else if (cfg.guestEnabled && cfg.selfRegister) hint = "New? Type a handle to join or visit.";
    else if (cfg.guestEnabled)                hint = "New? Type a handle to visit as a guest.";
    else if (cfg.selfRegister)                hint = "New? Type a handle to join.";
    if (!hint) return;
    s.term.reset(s.tl);
    s.term.nl(s.tl);
    s.term.color(s.tl, Color::Grey);
    s.term.text(s.tl, hint);
}

// ---------------------------------------------------------------------------
// inputError: rub out what was typed, flash the reason in its place, rub
// that out too. The line stays put, so the caller can simply retype.
// used = columns already on the line before the input (the prompt).
// ---------------------------------------------------------------------------
void Bbs::inputError(Session& s, uint8_t used, const char* longMsg, const char* shortMsg) {
    Term& t = s.term;
    Timeline& tl = s.tl;
    uint8_t room = static_cast<uint8_t>(t.cols() > used + 1 ? t.cols() - used - 1 : 0);
    const char* msg = strlen(longMsg) <= room ? longMsg : shortMsg;
    if (strlen(msg) > room) msg = "";
    fx::rubout(t, tl, s.ed.shown(), 18);
    t.bell(tl);
    t.color(tl, Color::LightRed);
    fx::typeRubout(t, tl, msg, 12, 1100, 10);
    t.color(tl, Color::White);
}

// ---------------------------------------------------------------------------
// onHandle: one prompt for everyone. A known handle asks for its password;
// an unknown one offers [R]egister and/or [G]uest (per system.cfg) or a
// new handle. The editor leaves the cursor on the handle line: errors rub
// out in place, every other path starts its own line.
// ---------------------------------------------------------------------------
void Bbs::onHandle(Session& s, uint32_t now) {
    Term& t = s.term;
    Timeline& tl = s.tl;
    constexpr uint8_t kPromptLen = 19;               // "Enter your handle: "

    const char* p = s.ed.text();
    while (*p == ' ') ++p;
    size_t n = strlen(p);
    while (n && p[n - 1] == ' ') --n;
    if (!n) {                                        // just Enter: keep waiting on this line
        fx::rubout(t, tl, s.ed.shown(), 0);
        armName(s);
        return;
    }
    if (n > BBS_USER_MAX) n = BBS_USER_MAX;

    char name[BBS_USER_MAX + 1];
    memcpy(name, p, n);
    name[n] = '\0';

    if (ieq(name, "SYSOP")) {
        inputError(s, kPromptLen, "That handle is reserved.", "Reserved handle");
        armName(s);
        return;
    }
    if (!users::validHandle(name)) {                 // also stops terminal junk like "[3;20R"
        inputError(s, kPromptLen, "Use letters, digits, space - _ .", "A-Z 0-9 space - _ .");
        armName(s);
        return;
    }

    if (s.role == Role::Busy) {                      // busy line: no node, no account
        memcpy(s.user, name, n + 1);
        t.nl(tl);
        t.color(tl, Color::Grey);
        t.text(tl, "All nodes are in use.");
        t.nl(tl);
        prompt(s);
        return;
    }

    memcpy(s.user, name, n + 1);
    users::Lookup found = users::lookup(name, s.edit);
    if (found == users::Lookup::Error) {                // accounts unreadable: refuse, never
        s.user[0] = '\0';                               // offer the handle as new
        plat::log("bbs: node %u users.txt unreadable at login", s.id);
        inputError(s, kPromptLen, "Accounts are unavailable. Try again shortly.", "Try again shortly");
        armName(s);
        return;
    }
    if (found == users::Lookup::Found) {
        strncpy(s.user, s.edit.handle, BBS_USER_MAX);   // the account's own spelling
        // Before the lock checks, which would say the handle exists.
        if (closedTo(s) && !closedAdmits(s.edit.id)) { closedRefuse(s, now); return; }
        if (s.edit.locked) {
            plat::log("bbs: node %u locked account '%s'", s.id, s.user);
            hangup(s, "This account is locked. Ask the sysop.", now);
            return;
        }
        if (logins_.locked(s.user, now)) {
            hangup(s, "Too many wrong passwords. Try again later.", now);
            return;
        }
        askPassword(s);
        return;
    }

    // unknown handle
    const SysConfig& cfg = syscfg::get();
    // Closed (1.1.0): nobody new, except the first caller on a board with no
    // accounts yet, who may register (sign-ups off or not) and never visit.
    const bool closed = closedTo(s);
    if (closed && users::count() > 0) { closedRefuse(s, now); return; }
    const bool guestOk = cfg.guestEnabled && !closed;
    if (handleOnline(s, name)) {                     // a guest is already using it
        s.user[0] = '\0';
        inputError(s, kPromptLen, "That handle is online right now.", "Handle in use");
        armName(s);
        return;
    }
    bool canRegister = (cfg.selfRegister || closed) && users::count() < cfg.maxUsers;
    if (!canRegister && !guestOk) {
        s.user[0] = '\0';
        if (cfg.selfRegister) inputError(s, kPromptLen, "Sign-ups are closed: the BBS is full.", "BBS is full");
        else                  inputError(s, kPromptLen, "No account. The sysop creates accounts here.", "No such account");
        armName(s);
        return;
    }

    t.reset(tl);
    t.nl(tl);
    t.nl(tl);                                        // clear of what they typed
    t.color(tl, Color::White);
    t.text(tl, s.user);
    t.color(tl, Color::Yellow);
    fx::typewriter(t, tl, " is new here.", 12);
    t.nl(tl);                                        // a beat before the question
    t.nl(tl);
    t.color(tl, Color::Yellow);
    if (canRegister && guestOk)          t.text(tl, "[R]egister, [G]uest or [N]ew handle? ");
    else if (canRegister)                t.text(tl, "[R]egister or [N]ew handle? ");
    else                                 t.text(tl, "[G]uest or [N]ew handle? ");
    t.color(tl, Color::White);
    s.st        = SState::AskRegister;
    s.lastInput = plat::millis();
}

// ---------------------------------------------------------------------------
// onNewHandle: the answer to [R]egister / [G]uest / [N]ew handle
// ---------------------------------------------------------------------------
void Bbs::onNewHandle(Session& s, int k, uint32_t now) {
    Term& t = s.term;
    Timeline& tl = s.tl;
    const SysConfig& cfg = syscfg::get();
    const bool closed = closedTo(s);                 // the first caller on a closed board
    if (closed && users::count() > 0 && (k == 'r' || k == 'R')) {   // somebody else got there first
        closedRefuse(s, now);
        return;
    }
    bool canRegister = (cfg.selfRegister || closed) && users::count() < cfg.maxUsers;
    bool reg   = (k == 'r' || k == 'R') && canRegister;
    bool guest = (k == 'g' || k == 'G') && cfg.guestEnabled && !closed;

    if ((reg || guest) && handleOnline(s, s.user)) {  // taken while this caller chose
        t.ch(tl, reg ? 'R' : 'G');
        t.nl(tl);
        t.color(tl, Color::LightRed);
        t.text(tl, "That handle just came online.");
        s.user[0] = '\0';
        askName(s);
        return;
    }
    if (reg) {
        t.ch(tl, 'R');
        t.nl(tl);
        showRules(s);
    } else if (guest) {
        t.ch(tl, 'G');
        loginGuest(s, now);
    } else if (k == 'n' || k == 'N' || k == KEY_ESC || k == KEY_BREAK) {
        t.ch(tl, 'N');
        s.user[0] = '\0';
        askName(s);
    }
}

// ---------------------------------------------------------------------------
// showRules: pressing R gets the house rules before anything else. They are
// the terms of the place, so they come before the sign-up form rather than
// after it, and before the encryption warning, which stays immediately in
// front of the password where it does the most good.
//
// A board with no rules screen loses nothing: the flow carries straight on.
// ---------------------------------------------------------------------------
void Bbs::showRules(Session& s) {
    s.term.cls(s.tl);
    if (playScreen(s, "rules")) {
        s.pendingPrompt   = false;       // not back to a prompt: on to the warning
        s.pendingKnowMore = true;
        return;
    }
    askKnowMore(s);
}

// ---------------------------------------------------------------------------
// askKnowMore: before anybody types a password, say plainly whether the link
// is encrypted, and offer the whole story to those who want it. It told an
// SSH caller "not encrypted" until 1.2.1 (the copy deck); it follows the link
// now, as linkLine does, and the advice holds either way.
// ---------------------------------------------------------------------------
void Bbs::askKnowMore(Session& s) {
    Term& t = s.term;
    Timeline& tl = s.tl;
    const bool secure = linkOf(s).secure;
    t.color(tl, Color::Yellow);
    if (secure)
        t.text(tl, t.cols() >= 64 ? "This connection is encrypted. Still, use a password"
                                  : "Encrypted. Still, use a password");
    else
        t.text(tl, t.cols() >= 64 ? "This connection is not encrypted. Use a password"
                                  : "Not encrypted. Use a password");
    t.nl(tl);
    t.text(tl, t.cols() >= 64 ? "you do not use anywhere else." : "you use nowhere else.");
    t.nl(tl);
    // No privacy offer over SSH (1.2.1): screens/privacy opens "TELNET IS
    // NOT ENCRYPTED", the opposite of what was just said. A pause to read
    // the warning, then the form; a privacy screen that follows the
    // connection is 1.2.2's.
    if (secure) {
        pauseFor(s, AfterKey::SignupForm);
        return;
    }
    t.color(tl, Color::LightGreen);
    t.text(tl, "Would you like to know more? ");
    t.color(tl, Color::White);
    t.text(tl, "[Y/N] ");
    t.cursor(tl, true);
    s.st = SState::AskKnowMore;
}

// ---------------------------------------------------------------------------
// onKnowMore: Y plays screens/privacy.*, and the sign-up form opens when it
// finishes. Anything else goes straight to the form.
// ---------------------------------------------------------------------------
void Bbs::onKnowMore(Session& s, int k, uint32_t now) {
    Term& t = s.term;
    if (k == 'y' || k == 'Y') {
        t.ch(s.tl, 'Y');
        t.nl(s.tl);
        showPrivacy(s, AfterKey::SignupForm);
        return;
    } else if (k == 'n' || k == 'N' || k == KEY_ENTER || k == KEY_ESC || k == KEY_BREAK) {
        t.ch(s.tl, 'N');
        t.nl(s.tl);
        t.nl(s.tl);                                  // room to breathe before the form
    } else {
        return;                                      // any other key: keep waiting
    }
    startForm(s, FormKind::Signup, now);
}

// ---------------------------------------------------------------------------
// pauseFor: stop and let somebody read what was just printed. Anything that
// clears the screen next, a form or another screen, would otherwise wipe it
// before it could be read.
// ---------------------------------------------------------------------------
void Bbs::pauseFor(Session& s, AfterKey then) {
    Term& t = s.term;
    Timeline& tl = s.tl;
    t.nl(tl);
    t.color(tl, Color::Cyan);
    t.text(tl, t.isPet() ? "PRESS SPACE TO CONTINUE" : "Press SPACE to continue");
    t.cursor(tl, true);
    s.afterKey = then;
    s.st       = SState::AnyKey;
}

// onAnyKey: any key at all, then on with whatever we paused in front of
void Bbs::onAnyKey(Session& s, uint32_t now) {
    s.term.nl(s.tl);
    AfterKey then = s.afterKey;
    s.afterKey = AfterKey::Prompt;
    s.st       = SState::Shell;

    if (then == AfterKey::ScreenNext) {           // next page of a screen
        s.term.cls(s.tl);
        s.scr.resume();
        return;                                   // the player takes it from here
    }
    if (then == AfterKey::SignupForm) startForm(s, FormKind::Signup, now);
    else if (then == AfterKey::KnowMore) askKnowMore(s);   // rules read, now the warning
    else if (then == AfterKey::ConfigClosed) configClosedRow(s, now);   // a closed board's sysop
    else if (then == AfterKey::ConfigBack) configPreviewBack(s, now);    // CONFIG theme's preview
    else                              prompt(s);
}

// ---------------------------------------------------------------------------
// showPrivacy: play screens/privacy.*, which is an ordinary screen file so a
// sysop can say this in their own words. It uses form feeds as page breaks.
// The built-in text below is only the fallback for a board whose screens are
// missing: the real version lives on the filesystem, where text belongs.
// ---------------------------------------------------------------------------
void Bbs::showPrivacy(Session& s, AfterKey then) {
    Term& t = s.term;
    Timeline& tl = s.tl;
    t.cls(tl);
    if (playScreen(s, "privacy")) {
        s.pendingPrompt = then != AfterKey::SignupForm;
        s.pendingForm   = then == AfterKey::SignupForm ? FormKind::Signup : FormKind::None;
        return;
    }

    t.color(tl, Color::Cyan);                     // no screen file: the short version
    t.text(tl, "TELNET IS NOT ENCRYPTED");
    t.nl(tl);
    t.nl(tl);
    t.color(tl, Color::Grey);
    t.text(tl, "Everything you type crosses the network");
    t.nl(tl);
    t.text(tl, "readable, including your password. On the");
    t.nl(tl);
    t.text(tl, "board it is salted and hashed, which");
    t.nl(tl);
    t.text(tl, "protects the file, not the wire.");
    t.nl(tl);
    t.nl(tl);
    t.color(tl, Color::LightGreen);
    t.text(tl, "Use a password you use nowhere else.");
    t.nl(tl);
    pauseFor(s, then);
}

// handleOnline: another logged-in session uses this handle
bool Bbs::handleOnline(const Session& s, const char* handle) const {
    for (const Session* o : all_) {
        if (o == &s || !o->user[0] || !ieq(o->user, handle)) continue;
        if (o->loggedIn) return true;
        if (o->st == SState::AskRegister) return true;            // choosing R or G
        if (o->st == SState::AskKnowMore) return true;            // reading the disclosure
        if (o->st == SState::Form && o->formKind == FormKind::Signup) return true;
        // On the way to the form without being at it (1.2.1-calls.3): a
        // pause in front of the warning or the form (SSH has no Y/N
        // question, so its registrant sits here), or the rules or privacy
        // screen still playing towards one, page breaks included.
        if (o->st == SState::AnyKey &&
            (o->afterKey == AfterKey::SignupForm || o->afterKey == AfterKey::KnowMore))
            return true;
        if (o->pendingForm == FormKind::Signup || o->pendingKnowMore) return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// loginGuest: the typed handle, no account, no password, nothing saved.
// guest_minutes per call, no daily limit. Lists mark guests with '*'.
// ---------------------------------------------------------------------------
void Bbs::loginGuest(Session& s, uint32_t now) {
    Term& t = s.term;
    Timeline& tl = s.tl;

    s.guest = true;
    s.edit  = UserRec();
    plat::log("bbs: node %u guest login '%s'", s.id, s.user);

    t.reset(tl);
    t.nl(tl);
    t.color(tl, Color::Grey);
    fx::working(t, tl, "Issuing guest pass ", 700, "");
    t.color(tl, Color::Yellow);
    fx::scramble(t, tl, "GUEST ACCESS", 10, 55);
    t.nl(tl);
    completeLogin(s, now);
}

void Bbs::askPassword(Session& s) {
    Term& t = s.term;
    t.reset(s.tl);
    t.nl(s.tl);
    t.color(s.tl, Color::Cyan);
    fx::typewriter(t, s.tl, "Password: ", 15);
    t.color(s.tl, Color::White);
    s.ed.begin(BBS_PASS_MAX, LineEditor::F_MASK | LineEditor::F_STAY);
    s.st        = SState::AskPass;
    s.lastInput = plat::millis();
}

// ---------------------------------------------------------------------------
// readForLogin: the account read fresh, and whether typed is its password.
// edit gets the record only when it was found; on Missing or Error it is
// left alone, because a lookup that misses leaves whatever record it read
// last in its buffer, and that is somebody else's account.
//
// A frame of its own, never inlined, so the record is off the stack before
// onPassword goes on to completeLogin, which plays the motd and runs the
// caller's landing command. Held in onPassword's frame it would sit under
// all of that for nothing. It used to be a static, which cost 492 bytes of
// DRAM for the same reason in the other direction.
// ---------------------------------------------------------------------------
__attribute__((noinline))
static users::Lookup readForLogin(const char* handle, UserRec& edit) {
    UserRec fresh;
    users::Lookup found = users::lookup(handle, fresh);
    if (found == users::Lookup::Found) edit = fresh;
    return found;
}

// ---------------------------------------------------------------------------
// onPassword: verify in place. The stars spin, rub out and turn into
// ACCESS GRANTED, or ACCESS DENIED flashes and clears for another try on
// the same line. Three misses per call hang up, five per handle in
// 15 minutes lock it (RAM only).
//
// Over several passes since 1.1.2. This pass reads the account, answers a
// lock or a missing account at once, and starts the check; the rounds run
// a slice a pass (passwordStep) behind the spinner, which was always going
// to take 650 ms of the caller's time; the verdict and the greeting come in
// the pass that finishes them, and the motd and the landing each in a pass
// after that (arrive). In one piece the bench measured it at 64 to 94 ms,
// every login, with other callers waiting on it.
// ---------------------------------------------------------------------------
void Bbs::onPassword(Session& s, uint32_t now) {
    Term& t = s.term;
    Timeline& tl = s.tl;

    uint8_t stars = s.ed.shown();
    t.color(tl, Color::Grey);
    fx::spinner(t, tl, fx::Spin::Line, 650, 90);
    users::Lookup found = readForLogin(s.user, s.edit);
    fx::rubout(t, tl, stars, 20);

    if (found == users::Lookup::Found && (s.edit.locked || logins_.locked(s.user, now))) {
        s.ed = LineEditor();                         // wipe the typed password
        hangup(s, s.edit.locked ? "This account is locked. Ask the sysop."
                                : "Too many wrong passwords. Try again later.", now);
        return;
    }
    if (found == users::Lookup::Missing) {           // deleted while typing
        s.ed = LineEditor();
        hangup(s, "That account is gone.", now);
        return;
    }
    if (found == users::Lookup::Error) {
        s.ed = LineEditor();
        hangup(s, "Accounts are unavailable. Try again shortly.", now);
        return;
    }
    // s.edit already holds the account: readForLogin copied it there. The
    // typed password stays in the editor until the check has taken its
    // first round from it, which is this pass unless another node's check
    // is running (one at a time); passwordStep wipes it either way.
    s.waitFor  = WaitFor::Password;
    s.waitArg  = 0;                                  // 0: not begun, 1: the rounds are running
    s.waitFrom = now;
    s.st       = SState::Waiting;
    passwordStep(s, now);
}

// ---------------------------------------------------------------------------
// passwordStep: the check's next slice, from serviceWait, and the verdict
// when it is in. Begun here too, so a caller whose check had to wait for
// another node's begins it the moment that one ends.
// ---------------------------------------------------------------------------
void Bbs::passwordStep(Session& s, uint32_t now) {
    users::Check c;
    if (!s.waitArg) {
        // A check whose caller has stopped waiting for it (hung up on by the
        // board, say, and lingering over the goodbye) is not held for them:
        // their claim would otherwise go only when the session closes, which
        // can be twenty seconds away.
        const uint8_t o = claims::owner(claims::Res::Password);
        if (o != 0xFF && o != s.id) {
            bool waiting = false;
            for (const Session* h : all_)
                if (h->id == o && h->st == SState::Waiting && h->waitFor == WaitFor::Password) waiting = true;
            if (!waiting) claims::release(claims::Res::Password, o);
        }
        c = users::checkBegin(s.edit, s.ed.text(), s.id);
        if (c == users::Check::Busy) return;         // another node's: next pass
        s.ed = LineEditor();                         // wipe the typed password
        s.waitArg = 1;
        if (c == users::Check::Working) return;      // the rounds from the next pass
    } else {
        c = users::checkStep(s.id);
        if (c == users::Check::Working) return;
        if (c == users::Check::Busy) {
            // The check is no longer this node's, which nothing should do
            // while it waits on it. Not a wrong password, so not counted as
            // one: the caller is asked to call again.
            plat::log("bbs: node %s lost its password check", nodeName(s).t);
            s.waitFor = WaitFor::None;
            hangup(s, "The board lost track of that. Please call again.", now);
            return;
        }
    }
    s.waitFor = WaitFor::None;
    s.st      = SState::AskPass;                     // what the verdict was always given
    passwordVerdict(s, c == users::Check::Yes, now);
}

// passwordVerdict: what onPassword did with the answer, unchanged.
void Bbs::passwordVerdict(Session& s, bool ok, uint32_t now) {
    Term& t = s.term;
    Timeline& tl = s.tl;
    static constexpr char kDenied[] = "ACCESS DENIED";

    // Closed while this caller typed (1.1.0): the handle was let through
    // before, and the account is asked again now, before anything is said.
    if (ok && closedTo(s) && !closedAdmits(s.edit.id)) { closedRefuse(s, now); return; }
    // Locked while this one waited its turn (1.3.0): ten nodes can have a
    // guess each in the queue when the fifth wrong one locks the handle, and
    // the rest are not answered, right or wrong, or the limit is fifteen.
    if (logins_.locked(s.user, now)) {
        hangup(s, "Too many wrong passwords. Try again later.", now);
        return;
    }
    if (ok) {
        logins_.clear(s.user);
        t.color(tl, Color::LightGreen);
        fx::scramble(t, tl, "ACCESS GRANTED", 10, 55);
        t.nl(tl);
        t.nl(tl);            // the welcome crowded straight onto the password
        completeLogin(s, now);
        return;
    }

    ++s.passTries;
    bool lockedNow = logins_.fail(s.user, now);
    plat::log("bbs: node %u wrong password for '%s' (%u)", s.id, s.user, s.passTries);
    fx::lineNoise(t, tl, 14, 350);
    t.bell(tl);
    t.color(tl, Color::LightRed);
    fx::blink(t, tl, kDenied, 3, 140);
    if (lockedNow || s.passTries >= BBS_LOGIN_TRIES) {
        hangup(s, "Too many wrong passwords.", now);
        return;
    }
    fx::pause(tl, 500);
    fx::rubout(t, tl, sizeof(kDenied) - 1, 15);
    t.color(tl, Color::White);
    s.ed.begin(BBS_PASS_MAX, LineEditor::F_MASK | LineEditor::F_STAY);
    s.st        = SState::AskPass;
    s.lastInput = plat::millis();
}

// ---------------------------------------------------------------------------
// completeLogin: daily limit, greeting, arrival notice, motd, prompt.
// s.edit holds the account.
// ---------------------------------------------------------------------------
void Bbs::completeLogin(Session& s, uint32_t now) {
    Term& t = s.term;
    Timeline& tl = s.tl;

    const SysConfig& cfg = syscfg::get();
    s.dayUsedMin = (!s.guest && s.edit.dayKey == clk::dayKey(now)) ? s.edit.dayMinutes : 0;
    if (!s.guest && cfg.dayMinutes && s.dayUsedMin >= cfg.dayMinutes) {
        plat::log("bbs: node %u '%s' over daily limit", s.id, s.user);
        hangup(s, "Daily time limit reached. Call back tomorrow.", now);
        return;
    }

    s.loggedIn   = true;
    s.rank       = s.guest ? 0 : s.edit.level;
    s.loginAt    = now;
    s.partAt     = now;
    s.loginEpoch = clk::epoch();
    s.acctId     = s.guest ? 0 : s.edit.id;         // the call's figures go here (1.1.2)
    s.acctGen    = users::idGen();                  // unless a restore moves the ids on
    s.timeWarned = 0;

    char buf[96];          // full sentences need more room than fragments did
    t.reset(tl);
    t.color(tl, Color::LightGreen);
    fx::typewriter(t, tl, s.edit.calls ? "Welcome back, " : "Welcome, ", 18);
    t.color(tl, Color::Yellow);
    t.text(tl, s.user);
    t.color(tl, Color::LightGreen);
    t.text(tl, "!");
    t.nl(tl);

    // Sentences rather than a column of fragments. A caller arriving should
    // be told where they are and how long they have, the way a person would
    // say it. The NTP line is a small brag and it also tells a sysop the
    // clock is real rather than whatever the chip powered up believing.
    t.color(tl, Color::Grey);
    bool wide = t.cols() >= 60;
    if (clk::valid()) {
        char when[40];
        clk::fmt(when, sizeof(when), "%a %d %b at %H:%M");
        snprintf(buf, sizeof(buf), wide ? "Connected to node %u of %u on %s."
                                        : "Node %u of %u, %s.",
                 s.id, BBS_MAX_NODES, when);
    } else {
        snprintf(buf, sizeof(buf), "Connected to node %u of %u.",
                 s.id, BBS_MAX_NODES);
    }
    t.text(tl, buf);
    t.nl(tl);
    if (clk::valid() && wide) {
        t.color(tl, Color::DarkGrey);
        t.text(tl, "Time brought to you by NTP.");
        t.nl(tl);
        t.color(tl, Color::Grey);
    }
    t.nl(tl);

    // How many callers today, and how long you have, in one breath.
    int32_t left = secondsLeft(s, now);
    char mins[32];
    if (left == INT32_MAX) snprintf(mins, sizeof(mins), "no time limit");
    else snprintf(mins, sizeof(mins), "%ld minutes", static_cast<long>((left + 59) / 60));

    // The caller log's own count of today (1.1.0): one pass over the file
    // when the day starts, then kept as calls are logged, so a login opens
    // nothing for it. It stays right across a reboot, which counts the file
    // again, and across midnight, which does too.
    unsigned today = static_cast<unsigned>(calllog::today()) + 1u;
#ifdef BBS_HAS_LCD
    panelToday_ = static_cast<uint16_t>(today);      // the display's "23 today", no read of its own
#endif
    const char* ord = (today % 10 == 1 && today % 100 != 11) ? "st"
                    : (today % 10 == 2 && today % 100 != 12) ? "nd"
                    : (today % 10 == 3 && today % 100 != 13) ? "rd" : "th";
    snprintf(buf, sizeof(buf), "You're the %u%s caller today and have %s.",
             today, ord, mins);
    t.text(tl, buf);
    t.nl(tl);

    if (s.edit.calls) {
        char when[20];
        clk::fmtEpoch(when, sizeof(when), "%m/%d %H:%M", s.edit.lastCall);
        snprintf(buf, sizeof(buf), "This is call %u for you; the last was %s.",
                 s.edit.calls + 1u, when);
        t.text(tl, buf);
        t.nl(tl);
    }
    t.nl(tl);
    if (s.guest) {
        t.color(tl, Color::Yellow);
        t.text(tl, "Guest pass: nothing is saved.");
        t.nl(tl);
        t.color(tl, Color::Grey);
    }
    // Rings nobody answered, to the sysop's own account as it arrives
    // (1.1.0): the account the sysop password marked, the ] in WHO. An
    // elevation shows them too, for a sysop who never logs in as themselves.
    // Only that account (1.1.0): marks are never taken off, and a plain login
    // to any account ever marked would read the notes and clear them before
    // the sysop saw them. An elevation shows them too (staffArrival).
    // Asked in the order that costs nothing (1.1.2): notes waiting is a
    // count kept in RAM, and the account is the one in hand.
    if (!s.guest && ringNotesWaiting_ && s.rank >= static_cast<uint8_t>(Access::Sysop) &&
        isSysopAccount(s.edit))
        ringNotes(s);
    // The "[H]ELP for commands." line used to be printed here, to everybody.
    // It belongs to the main prompt and only to the main prompt: telling
    // somebody who is about to be put in the chat room to press H for
    // commands is advice for a place they are not going. landAfterLogin
    // prints it when that is in fact where they land.

    // Staff access confirmed within the week, from this same address, comes
    // back without the password being typed again. See restoreStaff.
    restoreStaff(s);

    plat::log("bbs: node %u login '%s'", s.id, s.user);
    for (uint8_t i = 0; i < plugins::count(); ++i) {
        const Plugin* p = plugins::at(i);
        if (plugins::running(i) && p->onLogin) p->onLogin(s);
        if (plugins::running(i) && p->onPresence) p->onPresence(s);
    }

    arrivalText(s, buf, sizeof(buf));
    noticeAll(s, buf, BusKind::Arrival);

    // The one account a closed board lets in (closedAdmits) is told so. On
    // the setup and sysop paths the words that follow say what to do.
    if (syscfg::get().closed && !s.guest && s.role == Role::Caller) {
        sayLine(t, tl, Color::Yellow, "This board is closed to callers.");
        t.nl(tl);
    }
    if (offerSetup(s)) return;       // asked first; arrive() follows if they skip
    if (offerSysop(s)) return;       // the sysop's account: the password, Enter skips
    arrive(s);
}

// ---------------------------------------------------------------------------
// arrive: the end of a login. A caller who just registered gets the short
// rules; everybody else gets whatever the board has to say today.
//
// In the next pass (1.1.2), and the landing in the pass after that when
// there is no screen. Finding a screen is up to six opens, one per flavour
// the terminal takes on the card and then in flash, and a board that ships
// no motd pays all of them every login; landing in the room or the forums
// opens more. Each in a pass of its own keeps each pass short. Keys typed
// meanwhile wait for the prompt (processInput).
// ---------------------------------------------------------------------------
void Bbs::arrive(Session& s) {
    s.waitFor  = WaitFor::Arrive;
    s.waitArg  = 0;
    s.waitFrom = plat::millis();
    s.st       = SState::Waiting;
}

void Bbs::arriveNow(Session& s) {
    const char* first = s.newAccount ? "newuser" : "motd";
    s.newAccount = false;
    s.waitFor = WaitFor::None;
    if (playScreen(s, first)) { s.pendingLand = true; return; }   // the screen finishes, then they land
    s.waitFor = WaitFor::Land;                                     // nothing to play: land next pass
    s.st      = SState::Waiting;
}

// ---------------------------------------------------------------------------
// offerSetup: an unconfigured board asks a caller on its own network to set
// it up (Rob, 1.0.0). "Unconfigured" is exactly "the sysop password is still
// the published default". Any caller on the local network is asked, at login
// or at the end of registration, not only the first account: whoever is
// sitting at the owner's network is who should finish it. Nobody has to know
// to type BYE. Callers from anywhere else are never asked and never told.
// ---------------------------------------------------------------------------
bool Bbs::offerSetup(Session& s) {
    if (!syscfg::get().sysopDefault || s.guest || s.role != Role::Caller || !localCaller(s))
        return false;
    Term& t = s.term;
    Timeline& tl = s.tl;
    bool wide = t.cols() >= 60;
    if (bootNote_ == recovery::NOTE_PASSWORD) {
        // The boot after a BOOT password reset (copy 6b.6). Whoever is here
        // owns a board with accounts and history on it, and "not set up yet"
        // was written for a fresh one. Fact, where to find it, what to do:
        // the prompt that follows asks for the thing the last line names.
        // Keyed on this boot's note, so a restart before anybody logs in
        // goes back to the fresh-board words, which are still roughly true.
        sayLine(t, tl, Color::Yellow, wide ? "The sysop password was reset with the BOOT button."
                                           : "The sysop password was reset with BOOT.");
        sayLine(t, tl, Color::Grey, wide ? "The published default is on the install page."
                                         : "The default is on the install page.");
        sayLine(t, tl, Color::Grey, "Enter it here, then choose a new one.");
        askSetup(s);
        return true;
    }
    sayLine(t, tl, Color::Yellow, "This board has not been set up yet.");
    sayLine(t, tl, Color::Grey, wide
        ? "You are on its own network, so you can do it now."
        : "You are on its network: do it now.");
    sayLine(t, tl, Color::Grey, wide
        ? "The sysop password is on the install page."
        : "The password is on the install page.");
    // Before the password step (1.1.0, Rob): the board stays shut to
    // everybody else until its new sysop opens it, and says where.
    if (syscfg::get().closed)
        sayLine(t, tl, Color::Yellow, wide
            ? "Closed to callers until you open it in CONFIG board."
            : "Closed to callers till you open it.");
    askSetup(s);
    return true;
}

void Bbs::askSetup(Session& s) {
    Term& t = s.term;
    t.reset(s.tl);
    t.nl(s.tl);
    t.color(s.tl, Color::Cyan);
    const char* skip = t.isPet() ? "<-" : "ESC";
    char q[48];
    snprintf(q, sizeof(q), t.cols() >= 60 ? "Sysop password (%s skips): " : "Sysop pw (%s skips): ", skip);
    t.text(s.tl, q);
    t.color(s.tl, Color::White);
    s.ed.begin(BBS_PASS_MAX, LineEditor::F_MASK | LineEditor::F_STAY);
    s.st        = SState::AskSetup;
    s.lastInput = plat::millis();
}

// ---------------------------------------------------------------------------
// onSetupPassword: the default makes them sysop and starts the setup,
// anything else asks again, and only ESC skips (skipSetup). Enter on nothing
// used to skip, and a stray Enter, pressed to get past the sign-up's welcome
// as the test suite did, threw the setup away for somebody who never read
// the question. No ban count and no hangup:
// only a local caller ever reaches this, the password it wants is published,
// and a typo here should cost a retype, not the call.
// ---------------------------------------------------------------------------
void Bbs::onSetupPassword(Session& s, uint32_t now) {
    Term& t = s.term;
    Timeline& tl = s.tl;
    bool empty = !s.ed.text()[0];
    bool right = !empty && syscfg::get().sysopDefault &&
                 syscfg::passwordLevel(s.ed.text()) == Access::Sysop;
    s.ed = LineEditor();                             // wipe what was typed
    t.nl(tl);
    if (empty) {
        askSetup(s);                                 // nothing typed: just ask again
        return;
    }
    if (!right) {
        sayLine(t, tl, Color::LightRed, t.isPet() ? "Not that one. Again, or <- skips."
                                                  : "That is not it. Try again, or ESC skips.");
        askSetup(s);
        return;
    }
    plat::log("bbs: node %u setup started by '%s' from %s", s.id, s.user, s.ip);
    linkSysop(s);                                    // whoever sets the board up is its sysop
    s.newAccount = false;                            // setup replaces the newuser screen
    elevate(s, now, true);
}

// skipSetup: ESC at the setup question. Said once, with how to do it later,
// and the login carries on as if nothing had been asked.
void Bbs::skipSetup(Session& s) {
    Term& t = s.term;
    Timeline& tl = s.tl;
    s.ed = LineEditor();
    t.nl(tl);
    sayLine(t, tl, Color::Grey, t.cols() >= 60
        ? "Skipped. BYE and the password, from this network, does it later."
        : "Skipped. BYE <password> does it later.");
    t.nl(tl);
    arrive(s);
}

// ---------------------------------------------------------------------------
// offerSysop: the sysop's own account has just logged in (1.1.0, Rob), so
// the board asks for the sysop password there and then rather than leaving
// it to BYE. Enter, or ESC, skips, and the login carries on.
//
// Asked, never assumed. Rob proposed that the account alone should make its
// owner the sysop, and agreed to this instead: account passwords cross
// telnet in the clear on every login, so an account login must never grant
// staff by itself, and the sysop's account is the one most worth sniffing.
//
// Not asked when the answer could not be used: a board still on the
// published default (offerSetup asks a local caller; from outside it works
// nowhere), and a sysop node already taken with this caller outside the
// board's network, where BYE would log them off rather than elevate.
// ---------------------------------------------------------------------------
bool Bbs::offerSysop(Session& s) {
    const SysConfig& c = syscfg::get();
    if (s.guest || s.role != Role::Caller || s.level >= Access::Sysop) return false;
    if (s.line && (s.line->flags & cline::F_NOSTAFF)) return false;   // never asked over radio
    // Nor on a line that has had its wrong ones this window: staffPassword
    // refuses a right answer there too, and ends the call for it.
    if (s.line && s.line->staffFails >= BBS_BAN_TRIES &&
        plat::since(plat::millis(), s.line->staffAt) < BBS_BAN_WINDOW_MS) return false;
    if (c.sysopDefault || !c.sysopPass[0]) return false;
    if (!s.edit.id || !bbsu::ieq(s.edit.handle, s.user)) return false;
    if (sysop_.st != SState::Free && !localCaller(s)) return false;
    if (!isSysopAccount(s.edit)) return false;       // the record in hand (1.1.2)
    askSysop(s);
    return true;
}

void Bbs::askSysop(Session& s) {
    Term& t = s.term;
    Timeline& tl = s.tl;
    t.reset(tl);
    const char* skip = t.isPet() ? "RETURN" : "Enter";
    char buf[48];
    snprintf(buf, sizeof(buf), t.cols() >= 60 ? "This is the sysop's account. %s skips."
                                              : "The sysop's account. %s skips.", skip);
    sayLine(t, tl, Color::Grey, buf);
    t.color(tl, Color::Cyan);
    t.text(tl, "Sysop password: ");       // 16 columns and 24 stars fit a C64's 40
    t.color(tl, Color::White);
    s.ed.begin(BBS_PASS_MAX, LineEditor::F_MASK | LineEditor::F_STAY);
    // Keys typed ahead of the question (1.2.1). SyncTERM's autologin sends
    // the handle, the password and the system password in one burst, so the
    // third line is already here, held since the login's first pass: it is
    // taken as the answer. Until 1.2.1 held keys were dropped, because they
    // may equally be a command typed straight after logging in ("dash"), and
    // a failed staff password is counted toward banning the address. So a
    // wrong held answer is a skip and never counted: only a line typed
    // after the question can be (onSysopPassword). Uncounted guesses need a
    // limit of their own, or the burst is a way round the ban for anybody
    // holding the sysop's account password: one held answer an address a
    // ban window (BanList::aheadTake), and past that they are dropped again.
    s.sysopAhead = false;
    // Line endings held on their own are not an answer (1.2.1, code review):
    // a double Enter at the password, a client's CR LF (SSH has no telnet
    // filter to eat the LF, and Term::feed takes 0x0A as Enter), or a
    // SyncTERM entry with no system password that still sends its CR would
    // each skip the question. They go, and the question waits for a typed
    // answer with the held try unspent, as in 1.2.0.
    while (s.rxPos < s.rxLen &&
           (s.rxBuf[s.rxPos] == 0x0D || s.rxBuf[s.rxPos] == 0x0A || s.rxBuf[s.rxPos] == 0x00))
        ++s.rxPos;
    if (s.rxPos < s.rxLen) {
        if (bans_.aheadTake(s.ipAddr, plat::millis())) s.sysopAhead = true;
        else s.rxLen = s.rxPos = 0;
    }
    s.st        = SState::AskSysop;
    s.lastInput = plat::millis();
}

// ---------------------------------------------------------------------------
// onSysopPassword: the answer, through staffPassword, which is BYE's own
// check: the default only from the board's network, a right one clearing
// the address's ban count, a wrong one counted toward the ban. One try: a
// wrong one says so and the login carries on, and a count that bans the
// address hangs up, the way a wrong BYE ends the call.
// ---------------------------------------------------------------------------
void Bbs::onSysopPassword(Session& s, uint32_t now) {
    Term& t = s.term;
    Timeline& tl = s.tl;
    bool empty = !s.ed.text()[0];
    bool banned = false;
    // A line typed ahead of the question (1.2.1): the same check, not counted.
    const bool ahead = s.sysopAhead;
    s.sysopAhead = false;
    const uint8_t stars = s.ed.shown();
    Access lv = empty ? Access::None : staffPassword(s, s.ed.text(), now, &banned, !ahead);
    s.ed = LineEditor();                             // wipe what was typed
    if (empty) {                                     // Enter on nothing: skip
        if (ahead) bans_.aheadGive(s.ipAddr);        // and a held one is given back
        t.nl(tl);
        t.nl(tl);
        arrive(s);
        return;
    }
    // Held (1.3.0): the answer was not compared, so a typed-ahead one is
    // given back rather than spent (code review), and the caller is told.
    if (lv == Access::None && !banned && staffHeld(s, now)) {
        if (ahead) bans_.aheadGive(s.ipAddr);
        t.nl(tl);
        sayHeld(s, now);
        arrive(s);
        return;
    }
    if (ahead && lv == Access::None) {
        // Held and wrong: a skip, said as nothing. The stars go, so the line
        // reads as the question left unanswered, and no "not the sysop
        // password": what was held may never have been meant as one.
        t.eraseBack(tl, stars);
        t.nl(tl);
        t.nl(tl);
        arrive(s);
        return;
    }
    t.nl(tl);
    if (lv == Access::Sysop) {
        // Taken while the question was up, and this caller is outside: BYE
        // would log them off here, which is no answer to a right password.
        if (sysop_.st != SState::Free && !localCaller(s)) {
            sayLine(t, tl, Color::Yellow, "The sysop node is in use.");
            t.nl(tl);
            arrive(s);
            return;
        }
        s.newAccount = false;
        elevate(s, now, false, true);
        return;
    }
    if (lv != Access::None) {                        // a co-sysop password: BYE takes it too
        if (lv > s.level) { coElevate(s, lv, now); return; }
        t.nl(tl);
        arrive(s);
        return;
    }
    if (banned) {
        hangup(s, "Too many wrong staff passwords.", now);
        return;
    }
    sayLine(t, tl, Color::LightRed, "That is not the sysop password.");
    t.nl(tl);
    arrive(s);
}

// sayHeld: one line saying remote staff access is held, when it is and this
// caller is outside the board's network (1.3.0). 36 columns at most.
void Bbs::sayHeld(Session& s, uint32_t now) {
    if (!staffHeld(s, now)) return;
    char buf[48];
    snprintf(buf, sizeof(buf), "Remote staff access held for %u min.",
             static_cast<unsigned>(bans_.heldMinutes(now)));
    sayLine(s.term, s.tl, Color::Yellow, buf);
    s.term.nl(s.tl);
}

// beginSetup: newly the sysop, so the setup screen, then the form. A board
// without the screen goes straight to the form rather than skipping a step.
void Bbs::beginSetup(Session& s, uint32_t now) {
    s.setupStage = 1;
    if (!playScreen(s, "setup")) setupConfig(s, now);
}

// setupConfig: the staff passwords form, as the setup's second step. Saving
// or cancelling it comes back through formDone, which plays the tour. If the
// form cannot open (another sysop session is in CONFIG), cmdConfig has said
// why and drawn the prompt, and the setup simply ends there.
void Bbs::setupConfig(Session& s, uint32_t now) {
    // Stage 2 only once the form is open. A form that could not open has
    // drawn the prompt already, and at stage 0 that prompt is the one that
    // carries the staff notices the setup screen held back (noticeOwed_);
    // at stage 2 they waited for a command more.
    s.setupStage = 0;
    cmdConfig(s, "staff", now);
    if (s.st == SState::Form) s.setupStage = 2;
}

// ---------------------------------------------------------------------------
// accountLanding: where this account asked to land, LAND_DEFAULT when it has
// not said or is not on file. Never inlined, so the record is off the stack
// before the landing command runs: landing in the forums or the chat room is
// a whole command dispatch, and a record held here would sit under it.
// ---------------------------------------------------------------------------
__attribute__((noinline)) static uint8_t accountLanding(const Session& s) {
    // The account the login just read, when it is still this caller's
    // (1.1.2): read again only if the session's record has since been put
    // to another use, which only a form after the login can do.
    if (s.edit.id && s.edit.id == s.acctId && bbsu::ieq(s.edit.handle, s.user)) return s.edit.land;
    UserRec u;
    return users::find(s.user, u) ? u.land : static_cast<uint8_t>(LAND_DEFAULT);
}

// ---------------------------------------------------------------------------
// landAfterLogin: put the caller where they asked to be put.
//
// The account decides; LAND_DEFAULT means it has not said, and the board's
// own setting fills in. Guests have no account, so they always get the
// board's setting.
//
// Anything the board cannot actually do falls back to the main prompt
// without comment. That is what lets Forums be offered as a choice before
// the forums plugin exists, and it is also the right answer for a board
// that has switched chat off: a caller should not be greeted with "Unknown
// command" because of a preference they set months ago.
// ---------------------------------------------------------------------------
void Bbs::landAfterLogin(Session& s) {
    uint8_t want = syscfg::get().landing;
    if (!s.guest) {
        uint8_t mine = accountLanding(s);
        if (mine != LAND_DEFAULT) want = mine;
    }

    const char* verb = users::landVerb(want);
    if (verb && findCommand(verb, s)) {
        s.landing = true;                       // "put here", not "typed it"
        runCommand(s, verb, plat::millis());
        s.landing = false;
        return;
    }

    Term& t = s.term;
    Timeline& tl = s.tl;
    t.color(tl, Color::Grey);
    t.text(tl, "[H]ELP for commands.");
    t.nl(tl);
    prompt(s);
}

// ---------------------------------------------------------------------------
// heapWatch: notice the board running out of memory before it dies of it.
//
// A board with no heap left does not report a problem, it reboots, and the
// only trace afterwards is that MEM's "heap low since boot" figure has gone
// UP, which it can only do across a restart. That is a terrible way to find
// out, and it is how the first one was found: two readings twelve minutes
// apart, 25,204 then 50,224, a counter that only falls having risen.
//
// So: sample once a second, remember the floor, and say something on the way
// down. The thresholds are logged once each, lowest-so-far, so a board
// drifting downward leaves a trail of single lines rather than a flood, and
// a board that recovers does not start shouting again at the same level.
//
// Sampling costs a counter read. It deliberately does NOT call
// plat::heap(), which walks the allocator for the full statistics MEM
// wants; this only needs one number and it is on the loop's own path.
//
// That paragraph was written in 0.18.0 and the line under it called
// plat::heap() anyway, so for two versions this took the exact cost the
// comment said it avoided: heap_caps_get_largest_free_block walks the whole
// pool under portENTER_CRITICAL, interrupts off on core 1 and a spinlock the
// allocator on core 0 contends for, once a second, on every board. It is
// plat::heapFree() now, which is what the comment always described.
// Worth remembering generally: a comment asserting what the code does not do
// is the kind that survives review, because it reads as a decision already
// taken rather than as a claim to check.
// ---------------------------------------------------------------------------
void Bbs::heapWatch(uint32_t now) {
    if (heapCheckAt_ && now - heapCheckAt_ < 1000) return;   // once a second
    heapCheckAt_ = now ? now : 1;

    uint32_t freeNow = plat::heapFree();
    if (!freeNow) return;                                    // host build says nothing
    if (freeNow < heapLow_) heapLow_ = freeNow;

    // Thresholds a human can act on. 40 KB is "worth knowing", 24 KB is
    // "this board is in trouble", 16 KB is "the next allocation may be the
    // one that kills it". Below 16 KB a backup upload cannot even start,
    // because inflating one wants about 43 KB of its own.
    static const uint32_t kSteps[] = { 40960u, 24576u, 16384u };
    for (uint32_t step : kSteps) {
        if (freeNow >= step) continue;
        if (heapStep_ && heapStep_ <= step) continue;        // already said this one
        heapStep_ = step;
        plat::log("heap: free %lu, low %lu since boot, %u callers on",
                  static_cast<unsigned long>(freeNow),
                  static_cast<unsigned long>(heapLow_),
                  static_cast<unsigned>(publicBusy()));
        break;
    }
}

// ---------------------------------------------------------------------------
// socketsKnown: the lwIP sockets the board itself holds at this moment, for
// SYS's count of what it can account for (1.3.0). The listeners, every
// session's own socket (not an SSH link's, whose descriptor is an eventfd and
// whose socket the SSH task holds), the SSH task's, the backup window's,
// port mapping's exchange and announce's post. Everything in src/ that opens
// a socket is on this list; a new one must be added, or every board using it
// reports a leak.
// ---------------------------------------------------------------------------
#if defined(BBS_HOST) && BBS_HAS_HAM
namespace ham { uint8_t hostSockets(); }      // BBS_HOST_TNC's TCP link (plugins/ham.cpp)
#endif

uint8_t Bbs::socketsKnown() const {
    uint32_t n = (lfd_ >= 0) ? 1u : 0u;
#if BBS_HAS_SSH
    if (sshLfd_ >= 0) ++n;
    n += sshd::socketsHeld();
#endif
    for (const Session* o : all_) {
#if BBS_HAS_SSH
        if (o->link) continue;
#endif
        if (o->fd >= 0) ++n;
    }
    n += backup_.sockets();
    if (portmap::status().asking) ++n;
    n += announce::sockets();
#if defined(BBS_HOST) && BBS_HAS_HAM
    n += ham::hostSockets();
#endif
    return static_cast<uint8_t>(n > 255 ? 255 : n);
}

uint8_t Bbs::knownTramp(void* self) { return static_cast<const Bbs*>(self)->socketsKnown(); }

// ---------------------------------------------------------------------------
// netWatch: the network stack's own figures (plat::netStats), once every two
// seconds, and the console told when they say something (1.3.0).
//
// The lag on HQ (2026-10-09) was state that built up over hours and went
// with a reboot, invisible to every figure the board printed: SYS's heap is
// internal RAM, and on an S3 with PSRAM lwIP lives in PSRAM. So the board now
// says what it never could:
//
//   - a socket that is open and that nothing on the board holds, which is a
//     leaked socket by definition. The board's own count is taken as the
//     walk is posted (plat::netSample), and the figure is the least over each
//     30 s window, because a connection being accepted or closed between the
//     two readings is a moment's mismatch where a leak is in every reading.
//     A reading where the board holds more than lwIP has is that moment the
//     other way round and is skipped rather than counted as none. Said on
//     the console when it changes.
//   - a new most-yet of connections or held received packets, at most once a
//     minute, so a board left running with a serial capture leaves a trail
//     that rises if anything is building up and stops if nothing is.
//   - lwIP's own thread not answering a walk for 10 s, once each time.
//
// On the host the count is the process's sockets from /proc, so the same
// arithmetic runs there and the test proves it. Costs a compare a pass; the
// walk of lwIP's lists is on lwIP's own thread.
// ---------------------------------------------------------------------------
void Bbs::netWatch(uint32_t now) {
    plat::netSample(now, knownTramp, this);
    if (netLookAt_ && plat::since(now, netLookAt_) < 2000) return;
    netLookAt_ = now ? now : 1;
    const plat::NetStats n = plat::netStats();

    if (n.waitMs >= 10000) {
        if (!netStuckSaid_) {
            netStuckSaid_ = true;
            plat::log("net: lwIP's thread has not answered for %u s (%u posts refused since boot)",
                      static_cast<unsigned>(n.waitMs / 1000), static_cast<unsigned>(n.postFails));
        }
        return;
    }
    if (netStuckSaid_ && !n.waitMs) {
        netStuckSaid_ = false;
        plat::log("net: lwIP's thread is answering again (%u ms)", static_cast<unsigned>(n.answerMs));
    }
    if (!n.valid || n.at == netSeenAt_) return;          // nothing new since the last look
    netSeenAt_ = n.at;

    if (n.known <= n.socks) {
        const uint8_t loose = static_cast<uint8_t>(n.socks - n.known);
        if (loose < netWinMin_) netWinMin_ = loose;
    }
    if (!netWinAt_) netWinAt_ = netLookAt_;
    if (plat::since(now, netWinAt_) >= 30000) {
        const uint8_t was = netLoose_;
        if (netWinMin_ != 0xFF) {                         // a window with no usable reading keeps the last
            netLoose_ = netWinMin_;
            netWindowed_ = true;
        }
        netWinMin_ = 0xFF;
        netWinAt_  = netLookAt_;
        if (netLoose_ != was)
            plat::log("net: %u socket%s open that nothing on the board holds (%u of %u open)",
                      static_cast<unsigned>(netLoose_), netLoose_ == 1 ? "" : "s",
                      static_cast<unsigned>(n.socks), static_cast<unsigned>(n.sockMax));
    }

    if (n.lwip && (n.tcpPeak > netSaidTcp_ || n.heldPeak > netSaidHeld_) &&
        (!netSaidAt_ || plat::since(now, netSaidAt_) >= 60000)) {
        netSaidAt_   = now ? now : 1;
        netSaidTcp_  = n.tcpPeak;
        netSaidHeld_ = n.heldPeak;
        plat::log("net: most yet %u connections, %u packets held; now %u up, %u opening, "
                  "%u closing, %u time-wait, %u resending, %u held, %u queued to send, "
                  "%u waiting accept, %u of %u sockets, answered in %u ms",
                  static_cast<unsigned>(n.tcpPeak), static_cast<unsigned>(n.heldPeak),
                  static_cast<unsigned>(n.up), static_cast<unsigned>(n.opening),
                  static_cast<unsigned>(n.closing), static_cast<unsigned>(n.timeWait),
                  static_cast<unsigned>(n.resending), static_cast<unsigned>(n.held),
                  static_cast<unsigned>(n.txQueued), static_cast<unsigned>(n.backlog),
                  static_cast<unsigned>(n.socks), static_cast<unsigned>(n.sockMax),
                  static_cast<unsigned>(n.answerMs));
    }
}

// ---------------------------------------------------------------------------
// stackWatch: log each new low in the BBS task's stack, and who set it.
//
// SYS has shown the least stack ever free since 0.21.3, and on 0.22.1 it said
// 1,440 of 8,192 with nothing to say which call got there. Reading frame sizes
// out of the ELF undercounts by 2 to 3 KB, because an interrupt's exception
// frame and the flash write under every fprintf land on this stack too, so
// the board has to name the path itself. This is the same few lines the slow
// pass log is, pointed at the stack.
//
// phase is the part of the pass that just ran and s the session it ran for,
// when there was one. Those calls take the cheap look (plat::stackDeeper,
// a band of BBS_STACK_BAND bytes). The tail's once-a-second call passes no
// phase and takes the full read, which catches a low the cheap look stepped
// over and one set between passes (Improv's poll on the board); that is
// logged as found late, because which phase did it is genuinely not known.
//
// Not rate limited like the slow pass: a new low can only happen so many
// times before there is no stack left to be low in.
// ---------------------------------------------------------------------------
void Bbs::stackWatch(const char* phase, const Session* s) {
    uint32_t f = (stackLow_ && phase) ? plat::stackDeeper(stackLow_) : plat::stackFree();
    if (!f) return;                                           // not deeper, or not measurable
    if (stackLow_ && f >= stackLow_) return;
    bool first = !stackLow_;
    stackLow_ = f;

    unsigned long size = plat::stackSize();
    unsigned long used = size > f ? size - f : 0;
    if (first) {
        plat::log("bbs: stack %lu of %lu free after start-up (%lu used)",
                  static_cast<unsigned long>(f), size, used);
    } else if (!phase) {
        plat::log("bbs: stack low %lu of %lu free (%lu used), found by the once-a-second read",
                  static_cast<unsigned long>(f), size, used);
    } else if (s) {
        plat::log("bbs: stack low %lu of %lu free (%lu used) in %s (node %u %s%s)",
                  static_cast<unsigned long>(f), size, used, phase,
                  static_cast<unsigned>(s->id), s->doing[0] ? s->doing : "-",
                  s->st == SState::Free ? ", line closed" : "");
    } else {
        plat::log("bbs: stack low %lu of %lu free (%lu used) in %s",
                  static_cast<unsigned long>(f), size, used, phase);
    }
}

// ---------------------------------------------------------------------------
// serviceShutdown: the countdown, and the end of it.
//
// Announcements go out on a cadence rather than once a second. A line a
// second for two minutes is noise people stop reading, and on a 40 column
// screen it is the whole screen; these are the points at which somebody
// would actually change what they are doing.
// ---------------------------------------------------------------------------
void Bbs::serviceShutdown(uint32_t now) {
    if (!shutEnds_) return;

    int32_t left = static_cast<int32_t>(shutEnds_ - now);
    if (left > 0) {
        static const uint32_t kSay[] = { 120, 60, 30, 10, 5, 4, 3, 2, 1 };
        uint32_t secs = static_cast<uint32_t>((left + 999) / 1000);
        for (uint32_t step : kSay) {
            if (secs > step) continue;
            // continue, not break. The list descends, so a threshold that
            // has already been announced must be stepped PAST to reach the
            // smaller ones behind it. Breaking here meant the first warning
            // went out and then every later pass hit the same already-said
            // entry and stopped, so 120 was announced and 60, 30 and the
            // rest never were.
            if (step >= shutSaid_) continue;       // already said this one
            shutSaid_ = step;
            char buf[72];
            snprintf(buf, sizeof(buf), "*** The board goes down in %lu second%s.",
                     static_cast<unsigned long>(step), step == 1 ? "" : "s");
            // Through the bus, the way BROADCAST goes, so it reaches a
            // caller whatever they are doing: mid-form, inside the chat
            // room, or part way through typing a line.
            for (Session* o : all_) {
                if (o->st == SState::Free || o->role == Role::Busy) continue;
                post(*o, BusKind::Broadcast, nullptr, buf);
            }
            break;
        }
        return;
    }

    // Time up. Everybody goes out through goodbye(), so the send-off screen
    // and the linger still happen: the last thing a caller sees should be
    // the board saying goodbye, not a socket closing under them.
    shutEnds_ = 0;
    shutDone_ = true;
    plat::log("bbs: SHUTDOWN complete, lines closed until restart");
    for (Session* o : all_) {
        if (o->st == SState::Free) continue;
        goodbye(*o, now);
    }
}

// accountIdNow: the id a handle has in the accounts live now, 0 for none.
// Only after a restore moved the ids on (1.1.2), so the record is on this
// frame alone and never on saveCallStats's ordinary path.
__attribute__((noinline)) static uint32_t accountIdNow(const char* handle) {
    UserRec u;
    return users::find(handle, u) ? u.id : 0;
}

// ---------------------------------------------------------------------------
// saveCallStats: at logoff, count the call and the day's minutes; when staff
// stop being hidden, the minutes alone (1.3.0), or HIDE was a way past the
// daily limit for a co-sysop without NOLIMITS
// ---------------------------------------------------------------------------
void Bbs::saveCallStats(Session& s, uint32_t now, bool call) {
    // One 16-byte record in place since 1.1.2 (users::statsPut), not users.txt
    // parsed and written back whole: that was every account on every
    // hang-up, 28 block erases at 250 accounts, each one stopping both cores.
    //
    // And queued, under the id the login read (1.1.2): the account is not
    // looked up again, and the record is read, added to and written back in
    // one open by a later pass (users::statsTick), because this pass has
    // just written the caller log and each write is a block copied.
    //
    // A restore since the login (users::idGen moved on) may have given that
    // id to somebody else, or to nobody yet: then the account is found by
    // handle in the accounts now live, as it was before 1.1.2.
    if (s.guest || s.role == Role::Busy || !s.acctId) return;
    const uint32_t id = s.acctGen == users::idGen() ? s.acctId : accountIdNow(s.user);
    if (!id) return;
    // Whole minutes begun since the login, less those begun before this part:
    // the parts of a call add up to what one call that long would cost,
    // however often it was split.
    const uint32_t upTo   = (plat::since(now, s.loginAt) / 1000u + 59u) / 60u;
    const uint32_t before = (plat::since(s.partAt, s.loginAt) / 1000u + 59u) / 60u;
    const uint32_t mins   = upTo > before ? upTo - before : 0;
    users::statsAdd(id, call ? s.loginEpoch : 0, clk::dayKey(now),
                    static_cast<uint16_t>(mins > 0xFFFF ? 0xFFFF : mins),
                    s.role == Role::Caller && !unlimited(s), call);
}

uint16_t Bbs::dayMinutesUsed(const char* handle, uint32_t now) {
    UserRec u;
    if (!users::find(handle, u)) return 0;
    const uint32_t day  = clk::dayKey(now);
    const uint32_t used = (u.dayKey == day ? u.dayMinutes : 0u) + users::statsPending(u.id, day);
    return static_cast<uint16_t>(used > 0xFFFF ? 0xFFFF : used);
}

// ---------------------------------------------------------------------------
// showScreen: a whole screen, now, without touching the session state.
// See bbs.h for why this is not playScreen.
// ---------------------------------------------------------------------------
bool Bbs::showScreen(Session& s, const char* name) {
    static ScreenPlayer one;                 // never the session's own player:
    if (!one.open(name, s.term)) return false;   // that one may be mid-screen
    one.setPaging(0);                        // no More: they asked to go, not to read
    // No @BAUD@ here. This loop plays the whole screen in one go and nothing
    // drains the line between passes, so a paced screen stopped at the
    // player's frame guard and the rest was discarded at close(), silently.
    one.fullSpeed();
    ScreenPlayer::Vars vars{ s.user, s.id, BBS_MAX_NODES };
    // Bounded twice over: by the screen ending, and by the room left to say
    // it in. A transition screen that does not fit is a transition screen
    // that was too long.
    for (uint16_t guard = 0; guard < 2000; ++guard) {
        if (s.tl.freeBytes() < 256) break;
        if (!one.pump(s.term, s.tl, vars)) break;
    }
    one.close();
    return true;
}

// ---------------------------------------------------------------------------
// playScreen: stream a screen inside the shell (paged), prompt after
// ---------------------------------------------------------------------------
bool Bbs::playScreen(Session& s, const char* name) {
    if (!s.scr.open(name, s.term)) return false;
    s.ed = LineEditor();                          // editor idle while it plays
    s.scr.setPaging(pageRows(s));
    s.pendingPrompt = true;
    s.pageLines     = 0;
    s.st            = SState::Shell;
    return true;
}

// ---------------------------------------------------------------------------
// drawPrompt / prompt: "[n] Main: " ("[S] Sysop: " on the sysop node)
// ---------------------------------------------------------------------------
void Bbs::drawPrompt(Session& s) {
    Term& t = s.term;
    Timeline& tl = s.tl;
    char buf[8];

    t.reset(tl);
    t.nl(tl);
    t.color(tl, Color::LightBlue);
    snprintf(buf, sizeof(buf), "[%s] ", nodeName(s).t);
    t.text(tl, buf);
    t.color(tl, Color::Yellow);
    t.text(tl, s.role == Role::Sysop ? "Sysop" : "Main");
    t.color(tl, Color::Grey);
    t.text(tl, ": ");
    t.color(tl, Color::White);
}

void Bbs::prompt(Session& s) {
    // Staff elevated on the setup path are told what the setup screen's
    // @CLS@ would have wiped, at the first prompt once the setup is over.
    if (noticeOwed_ == s.id && !s.setupStage && s.loggedIn) {
        noticeOwed_ = 0xFF;
        if (bootCrash_ || bootNoted_ || ringNotesWaiting_ || nightlyFail_ ||
            (syscfg::get().closed && s.level == Access::Sysop)) {
            s.term.reset(s.tl);
            s.term.nl(s.tl);
            staffArrival(s);
        }
    }
    drawPrompt(s);
    armPrompt(s);
}

// armPrompt: take a command on the current line (after an in-place error)
void Bbs::armPrompt(Session& s) {
    uint8_t cols = s.term.cols();
    uint8_t room = static_cast<uint8_t>(cols > 14 ? cols - 12 : 8);
    s.ed.begin(room < BBS_LINE_MAX ? room : BBS_LINE_MAX, LineEditor::F_BYEMASK | LineEditor::F_STAY);
    s.st        = SState::Shell;
    s.histPos   = -1;
    s.pageLines = 0;
    s.nonstop   = false;
    s.list      = ListKind::None;
}

void Bbs::hangup(Session& s, const char* msg, uint32_t now) {
    plat::log("bbs: node %s hangup: %s", nodeName(s).t, msg);
    s.scr.close();
    s.pendingTail = false;
    s.list = ListKind::None;
    s.term.nl(s.tl);
    s.term.color(s.tl, Color::LightRed);
    s.term.text(s.tl, msg);

    // Somebody who got as far as being a caller gets the send-off, however
    // the call ended: idle, out of time, kicked or banned. Somebody who
    // never logged in does not, and that is deliberate. The busy line and a
    // refused password have nothing to say goodbye to, and a detection
    // timeout means the terminal type is still unknown, so an ANSI screen
    // would arrive as line noise.
    if (s.loginAt) { s.term.nl(s.tl); exitScreen(s, now); return; }

    fx::hangup(s.term, s.tl);
    s.st       = SState::Closing;
    s.lingerAt = 0;
    s.closeAt  = now + 5000;
}

// ---------------------------------------------------------------------------
// goodbye: logoff screen, line noise, NO CARRIER
// ---------------------------------------------------------------------------
void Bbs::goodbye(Session& s, uint32_t now) {
    plat::log("bbs: node %s logoff", nodeName(s).t);
    s.term.reset(s.tl);
    s.term.nl(s.tl);
    exitScreen(s, now);
}

// ---------------------------------------------------------------------------
// exitScreen: the send-off, and the one place that decides how a call ends.
// Plays screens/goodbye if the board has one, otherwise says thank you in
// plain text, and either way finishes with line noise and NO CARRIER.
//
// The line is then held open for BBS_EXIT_LINGER_MS after everything has
// drained, because a screen that is sent and immediately followed by a
// closed socket is a screen most terminals never draw.
// ---------------------------------------------------------------------------
void Bbs::exitScreen(Session& s, uint32_t now) {
    Term& t = s.term;
    s.st       = SState::Closing;
    s.lingerAt = 0;
    s.closeAt  = now + 20000;          // cap, for a far end that stopped reading
    if (s.scr.open("goodbye", t)) {
        s.pendingTail = true;
        return;
    }
    t.color(s.tl, Color::LightGreen);
    t.text(s.tl, "Thanks for calling, ");
    t.text(s.tl, s.user[0] ? s.user : "caller");
    t.text(s.tl, "!");
    t.nl(s.tl);
    fx::lineNoise(t, s.tl, 12, 300);
    fx::hangup(t, s.tl);
}

// ===========================================================================
// Timers and notices
// ===========================================================================

// ---------------------------------------------------------------------------
// secondsLeft: the tighter of the per-call and per-day limits. Guests have
// guest_minutes per call and no daily limit.
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// noteBoot: why this boot happened, into the log on the logs partition and
// into a flag for the next staff login.
//
// The file is plain text and capped, because the point of it is to be read
// by a person who is wondering what happened last night, not to be complete
// for ever.
// ---------------------------------------------------------------------------
void Bbs::noteBoot() {
    // A BOOT-hold reset restarts the board, and the chip calls that a
    // software restart like any other. The note it left says what it was.
    uint8_t note = plat::restartNote();
    const char* noted = recovery::noteText(note);
    snprintf(bootReason_, sizeof(bootReason_), "%s", noted ? noted : plat::resetReason());
    bootNoted_ = noted != nullptr;
    bootNote_  = noted ? note : 0;
    bootCrash_ = !bootNoted_ && plat::resetWasCrash();
    plat::log("boot: %s", bootReason_);

    char path[96];
    snprintf(path, sizeof(path), "%s/%s", plat::logsBase(), BBS_REBOOT_FILE);

    // Count what is already there, and start again if it has grown past the
    // cap. Losing the oldest lines matters less than the file growing
    // without limit on a board that is genuinely stuck in a reboot loop.
    uint16_t lines = 0;
    long size = 0;
    if (FILE* r = disk::open(path, "r")) {
        char line[96];
        while (fgets(line, sizeof(line), r)) {
            ++lines;
            if (strstr(line, "crash") || strstr(line, "watchdog") || strstr(line, "brownout"))
                ++bootCrashes_;
        }
        fseek(r, 0, SEEK_END);
        size = ftell(r);
        fclose(r);
    }

    FILE* f = disk::open(path, size > BBS_REBOOT_MAX ? "w" : "a");
    if (!f) return;
    // This boot counts too (1.1.0), once its line is going in. The file
    // above was read before this boot's line is written below, so under the
    // cap the count was one short, and the login's "on record" figure left
    // out the very restart it was reporting.
    if (size > BBS_REBOOT_MAX) bootCrashes_ = bootCrash_ ? 1 : 0;
    else if (bootCrash_) ++bootCrashes_;

    char when[32];
    if (clk::valid()) clk::fmt(when, sizeof(when), "%Y-%m-%d %H:%M");
    else              snprintf(when, sizeof(when), "clock not set yet");
    fprintf(f, "%s  %s\n", when, bootReason_);
    fclose(f);
}

// ---------------------------------------------------------------------------
// bootNotice: the reason the board last started, to staff as they arrive,
// on the sysop node or on their own line. A crash in red, because a board
// that restarted on its own lost everybody on it; a BOOT reset in yellow,
// because somebody did it on purpose and the next sysop should know what
// became of the password or the accounts.
//
// The words are the copy's (internal/copy-1.1.0-2026-09-23.md, 6b.1), every
// line 39 columns or less so none wraps on a C64. The first says what a
// person would say happened; the chip's own word stays in reboots.log and
// SYS, where a bug report copies it from. The three watchdogs are one event
// to a sysop: the board stopped answering and something restarted it. Keyed
// on the note first, then on the chip's word, which the reboot counter also
// matches ("crash", "watchdog", "brownout"), so the two cannot disagree.
// ---------------------------------------------------------------------------
void Bbs::bootNotice(Session& s) {
    Term& t = s.term;
    Timeline& tl = s.tl;
    const char* first  = nullptr;
    const char* second = nullptr;
    Color c = Color::Yellow;
    bool counted = false;
    char buf[48];
    switch (bootNote_) {
        case recovery::NOTE_PASSWORD:                                  // BN-pw
            first  = "Last restart: password reset by BOOT.";
            second = "Sysop password only. Accounts are kept.";
            break;
        case recovery::NOTE_FACTORY:                                   // BN-fr
            first  = "Last restart: factory reset by BOOT.";
            second = "Accounts and settings were erased.";
            break;
        case recovery::NOTE_FACTORY_FAILED:                            // BN-ff
            c      = Color::LightRed;
            first  = "Last restart: factory reset FAILED.";
            second = "Reinstall with Erase everything first.";
            break;
        default:
            if (!bootCrash_) return;          // power on, a restart somebody asked for
            c = Color::LightRed;
            counted = true;
            if (!strcmp(bootReason_, "task watchdog")) {                // BN-twdt
                first = "Last restart: the board froze.";
                snprintf(buf, sizeof(buf), "A watchdog restarted it after %u s.", kWdtSecs);
                second = buf;
            } else if (strstr(bootReason_, "watchdog")) {               // BN-wdt
                first  = "Last restart: the board froze.";
                second = "A watchdog restarted it.";
            } else if (strstr(bootReason_, "brownout")) {               // BN-bo
                first  = "Last restart: the power dipped.";
                second = "Check the power supply and its cable.";
            } else {                                                    // BN-panic
                first  = "Last restart: the board crashed.";
                second = "The firmware stopped on an error.";
            }
            break;
    }
    sayLine(t, tl, c, first);
    sayLine(t, tl, Color::Grey, second);
    if (counted) {                                                      // BN-count
        snprintf(buf, sizeof(buf), "Unexpected restarts on record: %u.",
                 static_cast<unsigned>(bootCrashes_));
        sayLine(t, tl, Color::Grey, buf);
    }
    t.nl(tl);
}

// ---------------------------------------------------------------------------
// staffArrival: see bbs.h. The order is the one elevate always used.
// ---------------------------------------------------------------------------
void Bbs::staffArrival(Session& s) {
    // The free-space figures, measured again on the runner for whoever is
    // about to look at them (1.1.2, Rob): MEM, SYS and DASH read the kept
    // ones, and a staff login is when they are taken, never on the loop.
    space::refresh(true);
    bootNotice(s);
    // Rings nobody answered while the sysop was off (1.1.0), once, then gone.
    if (s.level == Access::Sysop) ringNotes(s);
    nightlyNotice(s);                 // last night's backup, if it did not happen (1.1.0)
    // A closed board (1.1.0), and how to open it, every time the sysop
    // arrives: a board shut and forgotten is a board nobody can call.
    if (s.level == Access::Sysop && syscfg::get().closed) {
        Term& t = s.term;
        bool wide = t.cols() >= 60;
        sayLine(t, s.tl, Color::Yellow, wide ? "This board is closed: callers get a closed sign."
                                             : "Closed: callers get a closed sign.");
        sayLine(t, s.tl, Color::Grey, wide ? "To open it, CONFIG board and set Stop taking calls to no."
                                           : "Open it: CONFIG board, Closed = no.");
    }
}

// ---------------------------------------------------------------------------
// unlimited: whether the clock applies to this call at all. Two ways to be
// off it: the caller's rank says so for every call, or a sysop typed
// TIME n -1 for this one.
// ---------------------------------------------------------------------------
bool Bbs::unlimited(const Session& s) const {
    return can(s, PERM_NOLIMITS) || s.noLimits;
}

int32_t Bbs::secondsLeft(const Session& s, uint32_t now) const {
    if (s.noLimits) return INT32_MAX;          // taken off the clock for tonight
    const SysConfig& c = syscfg::get();
    int32_t on   = static_cast<int32_t>((now - s.loginAt) / 1000u);
    int32_t adj  = static_cast<int32_t>(s.timeAdjMin) * 60;
    int32_t left = INT32_MAX;
    if (s.guest) {
        return c.guestMinutes ? static_cast<int32_t>(c.guestMinutes) * 60 + adj - on : INT32_MAX;
    }
    if (c.callMinutes) {
        int32_t v = static_cast<int32_t>(c.callMinutes) * 60 + adj - on;
        if (v < left) left = v;
    }
    if (c.dayMinutes) {
        int32_t v = (static_cast<int32_t>(c.dayMinutes) - s.dayUsedMin) * 60 + adj - on;
        if (v < left) left = v;
    }
    return left;
}

// ---------------------------------------------------------------------------
// checkTimers: idle warn/hangup, busy-line login window, time limits
// ---------------------------------------------------------------------------
void Bbs::checkTimers(Session& s, uint32_t now) {
    if (s.st == SState::Detect || s.st == SState::Closing || s.st == SState::Free) return;
    char msg[64];

    if (s.role == Role::Busy) {
        if (s.busyLoginUntil && static_cast<int32_t>(now - s.busyLoginUntil) >= 0) {
            hangup(s, "All nodes are in use. Try your call later.", now);
        }
        if (s.st == SState::BusyWait || s.busyLoginUntil) return;   // countdown or login window rules
    }

    if (s.st == SState::Plugin) {                          // a plugin owns the screen:
        s.lastInput = now;                                 // watching is not idling
    }
    bool inForm      = s.st == SState::Form || s.st == SState::UserList;
    bool signingUp   = inForm && !s.loggedIn;               // sign-up form: still a login
    bool login       = s.st == SState::AskName || s.st == SState::AskPass ||
                       s.st == SState::RfWait || s.st == SState::RfAnswer ||
                       s.st == SState::AskRegister || s.st == SState::AskKnowMore ||
                       s.st == SState::AnyKey || signingUp;
    uint32_t idleMin = syscfg::get().idleMinutes;           // 0 = shell never idles out
    if (!unlimited(s) && (login || idleMin)) {
        uint32_t limit = signingUp ? BBS_FORM_TIMEOUT_MS
                       : login     ? BBS_NAME_TIMEOUT_MS : idleMin * 60000u;
        uint32_t warn  = signingUp ? BBS_FORM_WARN_MS
                       : login     ? BBS_NAME_WARN_MS
                       : (limit > 2u * BBS_IDLE_WARN_BEFORE_MS ? limit - BBS_IDLE_WARN_BEFORE_MS : limit / 2u);
        // lastInput can be stamped a few ms after this tick's "now"
        int32_t  since = static_cast<int32_t>(now - s.lastInput);
        uint32_t idle  = since > 0 ? static_cast<uint32_t>(since) : 0;
        if (idle >= limit) {
            hangup(s, "IDLE TIMEOUT", now);
            return;
        }
        if (idle >= warn && !s.idleWarned && canNotify(s)) {
            s.idleWarned = true;
            unsigned left = static_cast<unsigned>((limit - idle + 999u) / 1000u);
            if (login) snprintf(msg, sizeof(msg), "Still there? Disconnecting in %u seconds.", left);
            else       snprintf(msg, sizeof(msg), "Idle: disconnecting in %u seconds.", left);
            warnNow(s, msg);
        }
    }

    if (s.loggedIn && s.role == Role::Caller && !unlimited(s)) {
        int32_t left = secondsLeft(s, now);
        if (left <= 0) {
            hangup(s, "TIME LIMIT REACHED", now);
            return;
        }
        uint8_t level = left <= BBS_TIME_WARN2_S ? 2 : (left <= BBS_TIME_WARN1_S ? 1 : 0);
        if (level > s.timeWarned) {
            long mins = (left + 59) / 60;
            if (canNotify(s)) {
                s.timeWarned = level;
                snprintf(msg, sizeof(msg), "%ld minute%s left.", mins, mins == 1 ? "" : "s");
                warnNow(s, msg);
            } else {
                // In the room, the forums, the files or the mailbox, or at a
                // screen's page break (1.1.2, found on TRA: Rob was cut off
                // mid-chat at his limit with no warning at all, because only
                // a caller at a prompt was ever told). The idle warning has
                // no such case: a plugin's session does not idle (above).
                snprintf(msg, sizeof(msg), "%ld minute%s left on this call", mins, mins == 1 ? "" : "s");
                if (warnElsewhere(s, msg)) s.timeWarned = level;
            }
        }
    }
}

// ---------------------------------------------------------------------------
// markedLine: see bbs.h. In the room (and chat's mailbox) the room's own
// voice, which marks in its own colour; elsewhere the same shape here.
// ---------------------------------------------------------------------------
void Bbs::markedLine(Session& s, Color c, const char* text) {
    if (s.st == SState::Plugin && s.owner != 0xFF && s.owner == plugins::indexOf("chat")) {
        chat::roomSay(s, c, text);
        return;
    }
    Term& t = s.term;
    const uint8_t w    = rowWidth(s);
    const uint8_t cols = w > 12 ? static_cast<uint8_t>(w - 4) : w;
    char line[160];
    const char* p = text;
    bool first = true;
    uint8_t guard = 0;
    while ((p = wrap(p, line, sizeof(line), cols)) != nullptr && ++guard < 8) {
        t.color(s.tl, Color::Cyan);
        t.text(s.tl, first ? "--> " : "    ");
        t.color(s.tl, c);
        t.text(s.tl, line);
        t.reset(s.tl);
        t.nl(s.tl);
        first = false;
        if (!*p) break;
    }
}

// ---------------------------------------------------------------------------
// warnElsewhere: see bbs.h.
// ---------------------------------------------------------------------------
bool Bbs::warnElsewhere(Session& s, const char* msg) {
    if (!s.tl.empty() || s.tl.freeBytes() < 512) return false;
    if (s.st == SState::Plugin) {
        // The same door a page comes in by (deliverPlugin), and the same
        // conditions: a plugin that cannot lift its line, a transfer or a
        // raw stream, or a screen the plugin is playing, waits.
        if (s.rawInput || s.scr.active()) return false;
        if (s.owner == 0xFF || !plugins::running(s.owner)) return false;
        const Plugin* p = plugins::at(s.owner);
        if (!p || !p->liftInput || !p->restoreInput) return false;
        if (!p->liftInput(s)) return false;
        if (!s.bellOff) s.term.bell(s.tl);
        markedLine(s, Color::Yellow, msg);
        p->restoreInput(s);
        return true;
    }
    if (s.st == SState::AnyKey) {
        // A page break ("Press SPACE to continue"), a screen's or a pause
        // before something: the line goes under it and the question again.
        Term& t = s.term;
        t.nl(s.tl);
        if (!s.bellOff) t.bell(s.tl);
        markedLine(s, Color::Yellow, msg);
        t.color(s.tl, Color::Cyan);
        t.text(s.tl, t.isPet() ? "PRESS SPACE TO CONTINUE" : "Press SPACE to continue");
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// canNotify: the session is sitting at a prompt with room to print
// ---------------------------------------------------------------------------
bool Bbs::canNotify(const Session& s) const {
    bool atPrompt = s.st == SState::AskName || s.st == SState::AskPass || s.st == SState::More ||
                    s.st == SState::Confirm || s.st == SState::Form || s.st == SState::UserList ||
                    (s.st == SState::Shell && s.ed.active() && !s.scr.active());
    return atPrompt && s.tl.freeBytes() > 512 && s.tl.freeFrames() > 16;
}

// ---------------------------------------------------------------------------
// warnNow: a timer warning where the caller is looking. A form has its own
// status line and the user manager its message row; anywhere else the
// warning goes above the prompt.
// ---------------------------------------------------------------------------
void Bbs::warnNow(Session& s, const char* msg) {
    if (s.st == SState::Form)     { s.form.status(msg, Color::Yellow, s.term, s.tl); return; }
    if (s.st == SState::UserList) { ulStatus(s, Color::Yellow, msg); return; }
    notify(s, Color::Yellow, msg);
}

// ---------------------------------------------------------------------------
// notify: print a line above the current input and redraw that input
// ---------------------------------------------------------------------------
void Bbs::notify(Session& s, Color c, const char* msg) {
    Term& t = s.term;
    t.reset(s.tl);
    t.nl(s.tl);
    t.color(s.tl, c);
    t.text(s.tl, msg);
    t.reset(s.tl);
    redrawInput(s);
}

void Bbs::redrawInput(Session& s) {
    Term& t = s.term;
    switch (s.st) {
        case SState::AskName:
            drawNamePrompt(s);
            s.ed.redraw(t, s.tl);
            break;
        case SState::AskPass:
            t.nl(s.tl);
            t.color(s.tl, Color::Cyan);
            t.text(s.tl, "Password: ");
            t.color(s.tl, Color::White);
            s.ed.redraw(t, s.tl);
            break;
        case SState::Shell:
            drawPrompt(s);
            s.ed.redraw(t, s.tl);
            break;
        case SState::More:
            t.nl(s.tl);
            t.color(s.tl, Color::LightBlue);
            t.text(s.tl, kMoreText);
            t.color(s.tl, Color::White);
            break;
        case SState::Confirm:
            t.nl(s.tl);
            t.color(s.tl, Color::Yellow);
            t.text(s.tl, s.confirm == ConfirmKind::DeleteUser
                             ? "Retire that account? The handle stays reserved (y/N)? "
                             : kConfirmText);
            t.color(s.tl, Color::White);
            break;
        default:
            t.nl(s.tl);
            break;
    }
}

// ---------------------------------------------------------------------------
// post: queue a bus message for one session
// ---------------------------------------------------------------------------
void Bbs::post(Session& to, BusKind kind, const Session* from, const char* text) {
    BusMsg m;
    m.kind     = kind;
    m.fromNode = (from && from->role == Role::Caller) ? from->id : 0;
    if (from) strncpy(m.from, from->user, BBS_USER_MAX);
    strncpy(m.text, text, BBS_LINE_MAX);
    if (!to.mb.push(m)) plat::log("bbs: node %s mailbox full, oldest dropped", nodeName(to).t);
}

// ---------------------------------------------------------------------------
// noticeAll: arrival/departure line to every other logged-in session
// ---------------------------------------------------------------------------
void Bbs::notify(Session& to, const char* text) {
    post(to, BusKind::Mail, nullptr, text);
}

void Bbs::noticeAll(const Session& about, const char* text, BusKind kind) {
    for (Session* o : all_) {
        if (o == &about || !o->loggedIn || o->role == Role::Busy) continue;
        post(*o, kind, &about, text);
    }
}

// promptCols: how wide "[n] Main: " or "[S] Sysop: " is on screen, so the
// whole prompt can be lifted rather than only what was typed after it. Kept
// beside deliverMail, the one place that needs it, and in step with
// drawPrompt, which draws exactly these parts.
static uint8_t promptCols(const Session& s) {
    return static_cast<uint8_t>(1 + strlen(nodeName(s).t) + 2 +
                                (s.role == Role::Sysop ? 5 : 4) + 2);
}

// ---------------------------------------------------------------------------
// deliverMail: print queued messages wherever the caller can take them.
//
// At the main prompt, as it always did. Inside a plugin that offers
// liftInput and restoreInput (1.1.0): the chat room, the forums, the file
// areas, the mailbox and the page editor, which is what lets a page, a
// broadcast, SHUTDOWN's countdown or a ring for the sysop reach somebody who
// is not at the prompt. In a form, or at a question with no room for more,
// only what cannot wait: a broadcast, which is how SHUTDOWN warns, and a
// ring for the sysop, each on the status line the way a timer warning is.
// Everything else waits in the queue, in order, for somewhere to go.
// ---------------------------------------------------------------------------
void Bbs::deliverMail(Session& s) {
    if (s.mb.empty() || s.role == Role::Busy) return;
    if (s.st == SState::Shell) {
        if (s.ed.active() && !s.scr.active() && s.tl.empty()) deliverShell(s);
        return;
    }
    if (s.st == SState::Plugin) { deliverPlugin(s); return; }
    // A ring stops a refreshing WHO n or DASH n, the way a key would: a
    // sysop with the dashboard up is at the keyboard, and the frame would
    // otherwise be redrawn over the question every few seconds. The ring is
    // shown at the prompt this puts them back at.
    if (s.st == SState::Watch && s.mb.has(Mailbox::bit(BusKind::Ring))) {
        stopWatch(s);
        return;
    }
    if (canNotify(s)) deliverUrgent(s);
}

// ---------------------------------------------------------------------------
// busLine: one queued message, the way every caller has always seen them: a
// bell for the kinds that ring, a flashing tag for a page or a broadcast,
// then the line. No newline either side; the caller decides the spacing.
// A Ring never comes here: it is a question, not a line.
// ---------------------------------------------------------------------------
void Bbs::busLine(Session& s, const BusMsg& m) {
    Term& t = s.term;
    Timeline& tl = s.tl;
    char line[BBS_USER_MAX + BBS_LINE_MAX + 32];
    Color c = Color::Cyan;
    const char* alert = nullptr;                 // pages and broadcasts flash first
    bool ring = false;                           // an arrival: a bell, no fanfare
    switch (m.kind) {
        case BusKind::Page:
            if (m.fromNode) snprintf(line, sizeof(line), "Page from %s (%u): %s", m.from, m.fromNode, m.text);
            else            snprintf(line, sizeof(line), "Page from Sysop: %s", m.text);
            c = Color::LightGreen;
            alert = " PAGE ";
            break;
        case BusKind::Broadcast:
            snprintf(line, sizeof(line), "*** Sysop: %s", m.text);
            c = Color::Yellow;
            alert = " SYSOP ";
            break;
        case BusKind::Mail:
            snprintf(line, sizeof(line), "%s", m.text);
            c = Color::Yellow;
            break;
        case BusKind::Arrival:
            snprintf(line, sizeof(line), "%s", m.text);
            ring = true;
            break;
        case BusKind::Notice:
        default:
            snprintf(line, sizeof(line), "%s", m.text);
            break;
    }
    t.reset(tl);
    if ((alert || ring) && !s.bellOff) t.bell(tl);
    if (alert) {                                 // flashing tag, rub it out, message
        t.color(tl, Color::LightRed);
        fx::blink(t, tl, alert, 3, 150);
        fx::pause(tl, 250);
        fx::rubout(t, tl, static_cast<uint8_t>(strlen(alert)), 25);
    }
    t.color(tl, c);
    t.text(tl, line);
}

// ---------------------------------------------------------------------------
// deliverShell: at the main prompt, idle.
// ---------------------------------------------------------------------------
void Bbs::deliverShell(Session& s) {
    Term& t = s.term;
    Timeline& tl = s.tl;
    BusMsg m;
    bool any = false;

    // Lift the prompt AND what was typed after it, so the notice goes where
    // the prompt was rather than after it or under a stale copy of it. Rob:
    // "back up and send the message then put the prompt back and use freaking
    // LF before the prompt!" The editor has no cursor keys, so the cursor is
    // always at the end of the typing and this lands exactly on column 0 on
    // every terminal; on a C64 a DEL past column 0 would wrap to the line above.
    t.reset(tl);
    t.eraseBack(tl, static_cast<uint8_t>(promptCols(s) + s.ed.shown()));
    if (t.radio()) t.nl(tl);                         // nothing rubs out over radio: a line of its own

    while (tl.freeBytes() > 768 && s.mb.pop(m)) {
        if (m.kind == BusKind::Ring) {
            if (!ringLive(s, m)) continue;
            if (any) t.nl(tl);                       // end the line before it
            // The notice and the one-key question. The prompt, and what was
            // typed on it, come back once the question is answered; anything
            // still queued behind the ring waits for that.
            ringShow(s, false);
            return;
        }
        if (any) t.nl(tl);                           // each after the first on its own line
        busLine(s, m);
        any = true;
    }
    // Always put the prompt back, even when nothing turned out to be worth
    // showing: it was lifted above.
    if (any) t.nl(tl);                               // the blank line before the prompt
    drawPrompt(s);
    s.ed.redraw(t, tl);
}

// ---------------------------------------------------------------------------
// deliverPlugin: inside a plugin that can lift its input line and put it
// back. Nothing while a transfer has the line in raw mode, while the plugin
// is still drawing, or when it has no hooks: those wait, as they always did.
// ---------------------------------------------------------------------------
void Bbs::deliverPlugin(Session& s) {
    if (s.rawInput || !s.tl.empty() || s.scr.active()) return;
    if (s.owner == 0xFF || !plugins::running(s.owner)) return;
    const Plugin* p = plugins::at(s.owner);
    if (!p || !p->liftInput || !p->restoreInput) return;
    if (!p->liftInput(s)) return;                    // "not now"

    Timeline& tl = s.tl;
    bool room = chat::inRoom(s);
    BusMsg m;
    while (tl.freeBytes() > 768 && s.mb.pop(m)) {
        if (m.kind == BusKind::Ring) {
            if (!ringLive(s, m)) continue;
            // In the room it is two lines and /o answers; anywhere else it is
            // the question, and the input goes back after the answer.
            if (ringShow(s, room)) return;
            continue;
        }
        busLine(s, m);
        s.term.nl(tl);
    }
    p->restoreInput(s);
}

// ---------------------------------------------------------------------------
// deliverUrgent: a form, the user manager, a [More] or a yes/no question.
// Only a broadcast (SHUTDOWN's countdown is one) and a ring for the sysop,
// taken out of the queue from among the rest, which keep their order.
// ---------------------------------------------------------------------------
void Bbs::deliverUrgent(Session& s) {
    bool form = s.st == SState::Form || s.st == SState::UserList;
    // A ring as well where a sysop can be (a form, the user manager, [More],
    // "Log off (Y/N)?"): a line saying who, and that ESC then O answers it.
    // Not the handle and password prompts, where no sysop ever is.
    bool sysopHere = form || s.st == SState::More || s.st == SState::Confirm;
    uint32_t mask = Mailbox::bit(BusKind::Broadcast) |
                    (sysopHere ? Mailbox::bit(BusKind::Ring) : 0u);
    BusMsg m;
    while (s.tl.freeBytes() > 512 && s.mb.take(mask, m)) {
        if (m.kind == BusKind::Ring) {
            if (ringLive(s, m)) ringFormHint(s);
            continue;
        }
        if (!s.bellOff) s.term.bell(s.tl);
        char line[BBS_LINE_MAX + 16];
        if (form) {
            // 38 columns of status line. The board's own lines already carry
            // "*** " (SHUTDOWN's), so they lose it rather than their end.
            if (!strncmp(m.text, "*** ", 4)) snprintf(line, sizeof(line), "%s", m.text + 4);
            else                             snprintf(line, sizeof(line), "Sysop: %s", m.text);
        } else {
            snprintf(line, sizeof(line), "*** Sysop: %s", m.text);
        }
        warnNow(s, line);
    }
}

// ===========================================================================
// Paged output
// ===========================================================================

uint8_t Bbs::pageRows(const Session& s) const {
    uint8_t rows = s.term.rows();
    return static_cast<uint8_t>(rows > 8 ? rows - 2 : 6);
}

// ---------------------------------------------------------------------------
// presenceChanged: somebody became visible or invisible.
//
// Called from the visibility commands as well as from login and logoff,
// because publicBusy counts a session only while it is visible: a sysop
// typing HIDE changes what the directory publishes without anybody hanging
// up, and before this nothing told the directory that.
// ---------------------------------------------------------------------------
void Bbs::presenceChanged(Session& s) {
    for (uint8_t i = 0; i < plugins::count(); ++i) {
        const Plugin* p = plugins::at(i);
        if (plugins::running(i) && p->onPresence) p->onPresence(s);
    }
}

// startPluginList: a plugin's own paged list. The plugin is remembered on
// the session because listRow is called back later, on a different pass of
// the loop, and by then the only thing that knows whose list this is is the
// session itself.
void Bbs::setRawInput(Session& s, bool on) {
    if (s.owner == 0xFF) return;                 // nobody to give the bytes to
    s.rawInput = on;
}

void Bbs::startPluginList(Session& s, uint8_t plugin) {
    s.listPlugin = plugin;
    startList(s, ListKind::PlugRows);
}

void Bbs::startList(Session& s, ListKind kind) {
    s.list      = kind;
    s.listIdx   = 0;
    s.listSub   = 0;
    s.listHeld  = false;
    s.pageLines = 0;
    s.nonstop   = false;
    s.ed        = LineEditor();
    s.st        = SState::List;
}

// ---------------------------------------------------------------------------
// serviceList: one row at a time while the Timeline has room
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// listEnded: where a caller goes when a list finishes or is stopped.
//
// The shell prompt, normally. But a list started from inside a plugin that
// owns the session belongs to a caller who is somewhere else: in the file
// area, or a message base later. Prompting them would drop them out of it
// without saying so, which is the sort of thing that reads as the board
// losing track of where you are.
//
// The plugin draws its own prompt as the last thing its rows() emits, so
// there is nothing to call back into: the session simply goes back to being
// the plugin's.
// ---------------------------------------------------------------------------
void Bbs::listEnded(Session& s, bool aborted) {
    screensTableRelease();            // SCREENS's table, once nobody is in it (1.1.2)
    if (s.owner != 0xFF && plugins::running(s.owner)) {
        s.st = SState::Plugin;
        // And say so. The plugin owns the screen now and the core will not
        // print a prompt for it, so without this the caller is left looking
        // at whatever the list stopped on.
        plugins::listDone(s.owner, s, aborted);
        return;
    }
    prompt(s);
}

void Bbs::serviceList(Session& s) {
    while (s.st == SState::List && s.tl.freeBytes() > 512 && s.tl.freeFrames() > 16) {
        if (!s.nonstop && s.pageLines >= pageRows(s)) {
            showMore(s, MoreFrom::List);
            return;
        }
        if (!listRow(s)) {
            s.listHeld = false;
            s.list = ListKind::None;
            listEnded(s);
            return;
        }
        if (s.listHeld) { s.listHeld = false; return; }   // not ready: the same row next pass
        ++s.pageLines;
    }
}

void Bbs::showMore(Session& s, MoreFrom from) {
    s.moreFrom = from;
    s.st       = SState::More;
    s.term.color(s.tl, Color::LightBlue);
    s.term.text(s.tl, kMoreText);
    s.term.color(s.tl, Color::White);
}

// ---------------------------------------------------------------------------
// abortOutput: drop pending output and the source, back to the prompt
// ---------------------------------------------------------------------------
void Bbs::abortOutput(Session& s) {
    s.scr.close();
    s.tl.clear();
    s.list          = ListKind::None;
    s.pendingPrompt = false;
    s.pendingForm   = FormKind::None;
    // Stopping the motd means stopping what it was leading to. Without
    // this, the landing survives the abort and fires on the next screen the
    // caller plays, which reads as the board moving them at random.
    s.pendingLand   = false;
    // And the setup screen's (1.1.0). Left armed, the next screen the sysop
    // played, ABOUT or anything, ended by opening CONFIG staff: the setup
    // coming back at random, long after it was stopped.
    s.setupStage    = 0;
    s.term.reset(s.tl);
    s.term.cursor(s.tl, true);
    s.term.nl(s.tl);
    s.term.color(s.tl, Color::Grey);
    s.term.text(s.tl, "Stopped.");
    listEnded(s, true);
}

// ===========================================================================
// Refresh screens (WHO n, DASH n)
// ===========================================================================

// ---------------------------------------------------------------------------
// idleSecondsLeft: seconds before the idle hangup, -1 when none applies
// ---------------------------------------------------------------------------
int32_t Bbs::idleSecondsLeft(const Session& s, uint32_t now) const {
    uint32_t mins = syscfg::get().idleMinutes;
    if (!mins || unlimited(s) || s.role == Role::Busy) return -1;
    int32_t since = static_cast<int32_t>(now - s.lastInput);
    if (since < 0) since = 0;
    int32_t left = static_cast<int32_t>(mins * 60u) - since / 1000;
    return left < 0 ? 0 : left;
}

void Bbs::startWatch(Session& s, ListKind kind, uint8_t secs) {
    s.watch     = kind;
    s.watchSecs = secs;
    s.dashPage  = 0;                                 // DASH opens on page 1, nothing picked
    s.dashSel   = 0xFF;
    s.watchNext = 0;                                 // draw the first frame now
    s.list      = kind;
    s.listIdx   = 0;
    s.listSub   = 0;
    s.listHeld  = false;
    s.ed        = LineEditor();
    s.st        = SState::Watch;
    s.term.cursor(s.tl, false);
    s.term.cls(s.tl);
}

// ---------------------------------------------------------------------------
// serviceWatch: draw a frame row by row as the Timeline has room, then wait
// watchSecs and redraw from the home position (no scrolling, no flicker)
// ---------------------------------------------------------------------------
void Bbs::serviceWatch(Session& s, uint32_t now) {
    Timeline& tl = s.tl;
    if (s.watchNext == 0) {
        while (s.st == SState::Watch && tl.freeBytes() > 512 && tl.freeFrames() > 16) {
            if (s.listSub == 0) {                    // content rows
                // listRow, not "DASH or else WHO": NODES n drew WHO's rows
                // under its own name until 1.1.0, because this line only
                // knew the two refresh screens that existed when it was
                // written.
                bool more = listRow(s);
                if (more) continue;
                s.listSub = 1;
            }
            if (!rowWatchFooter(s)) {                // frame complete
                s.watchNext = now + static_cast<uint32_t>(s.watchSecs) * 1000u;
                if (!s.watchNext) s.watchNext = 1;
                break;
            }
        }
        return;
    }
    if (static_cast<int32_t>(now - s.watchNext) >= 0 && tl.empty()) {
        s.term.home(tl);
        if (!s.term.isAnsi() && !s.term.isPet()) s.term.nl(tl);   // ASCII cannot home: new frame below
        s.listIdx   = 0;
        s.listSub   = 0;
        s.watchNext = 0;
    }
}

void Bbs::stopWatch(Session& s) {
    s.tl.clear();
    s.term.reset(s.tl);
    s.term.cursor(s.tl, true);
    s.watch = ListKind::None;
    s.list  = ListKind::None;
    if (s.term.isAnsi() || s.term.isPet()) {          // park below the frame before the prompt
        s.term.gotoXY(s.tl, 1, static_cast<uint8_t>(s.term.rows() > 2 ? s.term.rows() - 2 : 1));
    }
    prompt(s);
}

// ===========================================================================
// Input
// ===========================================================================

// ---------------------------------------------------------------------------
// onKey: route one key event by session state
// ---------------------------------------------------------------------------
void Bbs::onKey(Session& s, int k, uint32_t now) {
    s.lastInput  = now;
    s.idleWarned = false;
    Term& t = s.term;
    Timeline& tl = s.tl;

    switch (s.st) {
        case SState::Intro:
            tl.skipDelays();                 // any key fast-forwards
            s.scr.fullSpeed();               // including @BAUD@ text not queued yet
            return;

        case SState::AskName: {
            if (!tl.empty()) tl.skipDelays();
            LineEditor::Res r = s.ed.key(k, t, tl);
            if (r == LineEditor::Res::Abort) { askName(s); return; }
            if (r == LineEditor::Res::Done)  onHandle(s, now);
            return;
        }

        case SState::AskPass: {
            if (!tl.empty()) tl.skipDelays();
            LineEditor::Res r = s.ed.key(k, t, tl);
            if (r == LineEditor::Res::Abort) { askName(s); return; }   // ESC: another handle
            if (r == LineEditor::Res::Done)  onPassword(s, now);
            return;
        }

        case SState::RfAnswer: {
            LineEditor::Res r = s.ed.key(k, t, tl);
            if (r == LineEditor::Res::Abort) { hangup(s, "73.", now); return; }
            if (r == LineEditor::Res::Done)  rfAnswer(s, now);
            return;
        }

        case SState::AskSetup: {
            // Keys typed while the question is still printing are kept, like
            // at every other prompt. Only ESC skips (an Enter on nothing just
            // asks again), so a stray Enter cannot throw the setup away and
            // nothing needs dropping. Dropping them was tried first and ate
            // the first letters of the password along with the stray Enter.
            if (!tl.empty()) tl.skipDelays();
            LineEditor::Res r = s.ed.key(k, t, tl);
            if (r == LineEditor::Res::Abort) { skipSetup(s); return; }   // ESC, or <- on a C64
            if (r == LineEditor::Res::Done) onSetupPassword(s, now);
            return;
        }

        case SState::AskSysop: {
            // Keys held from before the question are the answer too since
            // 1.2.1 (askSysop, sysopAhead); anything after it is an answer,
            // and is kept even while the question is still printing, or a
            // quick typist loses the first letters (the setup question's
            // lesson). Enter on nothing and ESC both skip: this one is a
            // convenience, and a stray Enter costs only the BYE the sysop
            // would type anyway. A skip gives a held answer's try back.
            if (!tl.empty()) tl.skipDelays();
            LineEditor::Res r = s.ed.key(k, t, tl);
            if (r == LineEditor::Res::Abort) {
                if (s.sysopAhead) bans_.aheadGive(s.ipAddr);
                s.sysopAhead = false;
                s.ed = LineEditor(); t.nl(tl); t.nl(tl); arrive(s); return;
            }
            if (r == LineEditor::Res::Done) onSysopPassword(s, now);
            return;
        }

        case SState::AskRegister:
            if (!tl.empty()) tl.skipDelays();
            onNewHandle(s, k, now);
            return;

        case SState::AskKnowMore:
            if (!tl.empty()) tl.skipDelays();
            onKnowMore(s, k, now);
            return;

        case SState::AnyKey:
            if (!tl.empty()) { tl.skipDelays(); return; }   // still printing: let it finish
            onAnyKey(s, now);
            return;

        case SState::Waiting:
            // The runner is working for this caller: the spinner is the
            // answer to a key, as it is to BACKUP SD's (1.1.2).
            return;

        case SState::Form: {
            if (!tl.empty()) tl.skipDelays();
            Form::Res r = s.form.key(k, t, tl);
            if (r == Form::Res::Save)   formSave(s, now);
            if (r == Form::Res::Cancel) formCancel(s, now);
            if (r == Form::Res::Open)   formOpen(s, s.form.opened(), now);
            return;
        }

        case SState::UserList:
            if (!tl.empty()) tl.skipDelays();
            ulKey(s, k, now);
            return;

        case SState::Shell: {
            if (s.scr.active()) {            // a screen is playing
                if (isAbortKey(k)) abortOutput(s);
                else { tl.skipDelays(); s.scr.fullSpeed(); }
                return;
            }
            if (!tl.empty()) tl.skipDelays();
            if (!s.ed.active()) return;

            // Ctrl-L clears the screen, the way it does in every shell since
            // roughly forever, and SHIFT+CLR/HOME does it on a C64. Whatever
            // was half-typed is kept and redrawn underneath, because
            // clearing the screen is not the same as abandoning the line.
            if (k == KEY_CLEAR) {
                t.cls(tl);
                drawPrompt(s);
                s.ed.redraw(t, tl);
                return;
            }

            if (k == KEY_UP) {
                if (s.histPos + 1 < s.hist.count()) {
                    ++s.histPos;
                    s.ed.replace(s.hist.get(static_cast<uint8_t>(s.histPos)), t, tl);
                }
                return;
            }
            if (k == KEY_DOWN) {
                if (s.histPos > 0) {
                    --s.histPos;
                    s.ed.replace(s.hist.get(static_cast<uint8_t>(s.histPos)), t, tl);
                } else if (s.histPos == 0) {
                    s.histPos = -1;
                    s.ed.replace("", t, tl);
                }
                return;
            }

            LineEditor::Res r = s.ed.key(k, t, tl);
            if (r == LineEditor::Res::Abort) { t.nl(tl); prompt(s); return; }
            if (r == LineEditor::Res::Done) {
                char line[BBS_LINE_MAX + 1];
                strncpy(line, s.ed.text(), BBS_LINE_MAX);
                line[BBS_LINE_MAX] = '\0';
                s.hist.add(line);
                runCommand(s, line, now);
            }
            return;
        }

        case SState::List:
            if (isAbortKey(k)) abortOutput(s);
            else               tl.skipDelays();
            return;

        case SState::More: {
            bool cont = k == 'y' || k == 'Y' || k == ' ' || k == KEY_ENTER;
            bool non  = k == 'c' || k == 'C';
            bool stop = k == 'n' || k == 'N' || k == 'q' || k == 'Q' || k == KEY_ESC || k == KEY_BREAK;
            if (!cont && !non && !stop) return;
            t.eraseBack(tl, kMoreLen);
            if (stop) { abortOutput(s); return; }
            if (s.moreFrom == MoreFrom::List) {
                if (non) s.nonstop = true;
                s.pageLines = 0;
                s.st = SState::List;
            } else {
                if (non) s.scr.setPaging(0);
                s.scr.resume();
                s.st = SState::Shell;
            }
            return;
        }

        case SState::Confirm:
            if (s.confirm == ConfirmKind::DeleteUser) {      // default is No
                bool yes = k == 'y' || k == 'Y';
                if (!yes && k != 'n' && k != 'N' && k != KEY_ENTER && k != KEY_ESC && k != KEY_BREAK) return;
                t.ch(tl, yes ? 'Y' : 'N');
                t.nl(tl);
                s.confirm = ConfirmKind::Logoff;
                if (yes) {
                    // Retired, not removed. Deleting the block put the handle
                    // back into circulation, and mail is matched by handle,
                    // so the next person to register that name was handed
                    // the previous owner's undelivered mail. The suite used
                    // to assert that as correct ("deleted handle is new
                    // again"), which is how it survived.
                    users::Result r = users::retire(s.origHandle);
                    t.color(tl, r == users::Result::Ok ? Color::LightGreen : Color::LightRed);
                    t.text(tl, r == users::Result::Ok ? "Account retired. The handle stays reserved."
                                                      : "Could not retire that account.");
                    if (r == users::Result::Ok) {
                        plat::log("bbs: %s retired account '%s'", s.user, s.origHandle);
                        chat::sysopChanged();    // it may have been the sysop's (1.1.0)
                    }
                } else {
                    t.color(tl, Color::Grey);
                    t.text(tl, "Kept.");
                }
                if (s.backToUsers) { s.backToUsers = false; ulOpen(s); }
                else               prompt(s);
                return;
            }
            if (k == 'y' || k == 'Y') {
                t.ch(tl, 'Y');
                t.nl(tl);
                goodbye(s, now);
            } else if (k == 'n' || k == 'N' || k == KEY_ENTER || k == KEY_ESC || k == KEY_BREAK) {
                t.ch(tl, 'N');
                prompt(s);
            }
            return;

        case SState::Fx:
            if (isAbortKey(k)) s.fxStep = 0xFF;
            tl.skipDelays();
            return;

        case SState::Watch:
            // DASH has pages and a pick (1.1.0), so its keys mean something;
            // WHO n and NODES n still stop on any key.
            if (s.watch == ListKind::Dash) dashKey(s, k, now);
            else                           stopWatch(s);
            return;

        case SState::Plugin: {
            const Plugin* p = plugins::at(s.owner);
            if (!p || !plugins::running(s.owner)) { release(s); return; }
            if (!tl.empty()) tl.skipDelays();
            if (p->onKey) p->onKey(s, k, now);
            else          release(s);
            return;
        }

        case SState::BusyWait:
            if (s.scr.active()) { tl.skipDelays(); return; }
            t.nl(tl);
            // The busy line's login has a window of its own; a closed
            // board's caller is on a node, and the login's own clock serves.
            if (s.role == Role::Busy) s.busyLoginUntil = now + BBS_BUSY_LOGIN_MS;
            askName(s);
            return;

        case SState::Snoop:
            if (k == 'q' || k == 'Q' || k == KEY_ESC || k == KEY_BREAK) stopSnoop(s, nullptr);
            return;

        case SState::CardJob:
            cardKey(s, k);
            return;

        case SState::Approve:
            if (k == 'y' || k == 'Y') {
                t.ch(tl, 'Y');
                t.nl(tl);
                windowAccepted(s, now);                  // waits for a quiet board (1.1.0)
            } else if (k == 'n' || k == 'N' || k == KEY_ESC || k == KEY_BREAK) {
                t.ch(tl, 'N');
                t.nl(tl);
                approvalShown_ = false;
                s.st = SState::Shell;
                backup_.decide(false, "rejected by the sysop");
                prompt(s);
            }
            return;

        // OPERATOR (bbs_ring.cpp). The core's, whoever owns the session.
        case SState::RingWhy:
            ringWhyKey(s, k, now);
            return;

        case SState::Ringing:
            ringingKey(s, now);                      // any key stops it
            return;

        case SState::RingAsk:
            ringAskKey(s, k, now);
            return;

        default:
            return;
    }
}
