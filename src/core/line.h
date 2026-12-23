/*
 * ===========================================================================
 *  µnleashed BBS
 *  Electronic freedom on a microcontroller.
 * ===========================================================================
 *
 * File:         src/core/line.h
 * Module:       Core / stream caller lines
 *
 * Purpose:      A caller whose bytes come from a stream the board's own loop
 *               produces, rather than from a socket (1.3.0). The first two
 *               producers are the serial caller line (a terminal or a modem
 *               on a free UART, src/plugins/serialbridge.cpp) and the ham
 *               radio port (AX.25 over a KISS TNC, one stream a connected
 *               callsign).
 *
 *               A stream line is one of the ten caller nodes while it is in
 *               use. It is not an extra Session (each is about 7 KB) and it
 *               is not a socket: it costs a Session four bytes, a pointer to
 *               the producer's Line, and gives a socket back.
 *
 *               The kinds a caller can arrive by:
 *                 Socket  telnet: Session::line is null and fd is the socket
 *                 Ssh     Session::link (sshlink.h, S3 only), a task's rings;
 *                         unchanged by this file and never a Line
 *                 Serial  a Line, the serial caller line
 *                 Rf      a Line, a connected AX.25 callsign
 *                 Callin  a Line, later: a caller over the link (LINK.md 3)
 *                 Console a Line, later: a keyboard on a local panel
 *
 *               The producer runs ON THE BBS LOOP (a plugin's tick), unlike
 *               SSH, so nothing here is atomic and nothing here wakes a
 *               select(): the loop visits every session every pass anyway.
 *
 *  How a producer uses it (all Bbs members, see bbs.h "stream lines"):
 *
 *    lineReserve(node, true)   at start: keep the node off telnet and SSH,
 *                              so it is there when the line rings. Undo at
 *                              stop. A reserved node is still a caller node.
 *    lineOpen(l, nodes, now)   a call begins: the first free node of the
 *                              mask (bit n = node n). Null when none is free,
 *                              the board is shut down or a restore holds
 *                              callers off; *why says which, to tell the far
 *                              end. Detection runs as for telnet, unless
 *                              F_ASCII, which starts the login at once.
 *    input, either way:
 *      push: linePush(l, d, n, now) returns how many it took (0 to
 *            BBS_RX_CHUNK); keep the rest and offer it again later. 0 means
 *            the caller's output is backed up or earlier input is unread.
 *      pull: Ops::read, called by the core when the session can take input.
 *    output: Ops::write, called by the core with the session's next bytes;
 *            return how many were taken. Fewer than offered is backpressure
 *            (a full window, a TX buffer): the rest is offered again next
 *            pass and the session's typeahead waits behind it.
 *    lineClose(l, why, now)    the far end went (carrier dropped, DISC, N2
 *                              exceeded, idle): the session ends at once.
 *                              Ops::ended is NOT called for this one.
 *    lineHangup(l, msg, now)   the board ends the call, as an idle telnet
 *                              caller's is ended: msg on the screen, the
 *                              send-off, then Ops::ended. For a limit the
 *                              producer keeps (the serial line's idle one).
 *    l.drop = why              end the call at the core's next pass: safe
 *                              from anywhere, a callback or a plugin's
 *                              stop() included. Setting it back to null
 *                              before that pass takes it back (a plugin
 *                              restarted by a CONFIG save keeps its caller:
 *                              stop sets it, start clears it). Unlike
 *                              lineClose, Ops::ended IS called, so a
 *                              producer stopped meanwhile still learns the
 *                              call is over and can let its pins go.
 *    Ops::ended(l, why)        the board ended the call (logoff, KICK, time
 *                              up, a restore). Everything for the caller has
 *                              already been offered through write: send what
 *                              you hold, then hang up the far end.
 *
 *  Rules for the callbacks, which run inside the core's own pass:
 *    - never call back into the session from one (no linePush, lineClose or
 *      lineOpen from read, write or ended);
 *    - never block: a UART write that would wait is a short write;
 *    - the Line must outlive its session: keep it static, and lineClose it
 *      before the producer stops.
 *
 *  Identity: name is shown wherever a telnet caller's address would be (WHO
 *  and LAST for staff, the caller log, the console). ipAddr is 0, so the ban
 *  list never holds a stream line; F_LOCAL is what decides "on the board's
 *  own network" for the published default password, the setup offer and the
 *  sysop node, and F_NOSTAFF refuses staff outright. Since a line has no
 *  address to ban, wrong staff passwords are counted on the Line itself:
 *  BBS_BAN_TRIES in a window hangs the call up and refuses staff on that
 *  line for the rest of the window, whatever is typed.
 *
 * Libraries:    none
 * Targets:      ESP32 / ESP32-S3 (ESP-IDF 5.3.1) and the Linux host build
 * See also:     src/core/bbs.h (the members), src/core/sshlink.h (SSH's
 *               task-side equivalent), release-prep's seam-a.md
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

namespace cline {

enum class Kind : uint8_t { Socket = 0, Ssh, Serial, Rf, Callin, Console };

// Flags a producer sets on its Line before lineOpen.
enum : uint8_t {
    F_LOCAL   = 0x01,   // physical access: the board's own network, for the
                        // published default, setup and the sysop node
    F_NOSTAFF = 0x02,   // no staff, whatever is typed: BYE <password> is a
                        // plain logoff and counts nothing (RF)
    F_ASCII   = 0x04,   // no detection probe: plain ASCII at cols x rows
                        // from the first byte (RF: no ESC on the air)
    F_7BIT    = 0x08,   // seven data bits: nothing over 0x7F gets there, so
                        // no CP437 and no UTF-8, whatever the probe says
};

struct Line;

struct Ops {
    // read: optional. Up to cap bytes the caller sent, into buf; how many.
    // Called only when the session can take them, so whatever a producer
    // holds is never lost, only kept. Null: the producer pushes instead.
    size_t (*read)(Line& l, uint8_t* buf, size_t cap);
    // write: required. The session's output; how much was taken (0..n).
    size_t (*write)(Line& l, const uint8_t* d, size_t n);
    // ended: required. The board ended the call; why is the core's reason
    // ("hangup", "kicked", "idle"...), for a log line. Not called when the
    // producer itself called lineClose.
    void (*ended)(Line& l, const char* why);
};

struct Line {
    // The producer's. Set before lineOpen; read by the core, never written.
    const Ops* ops   = nullptr;
    void*      ctx   = nullptr;     // the producer's own, untouched
    Kind       kind  = Kind::Serial;
    uint8_t    flags = 0;
    uint8_t    cols  = 80;          // F_ASCII's geometry; otherwise detection's
    uint8_t    rows  = 24;
    char       name[16] = {};       // "Serial", "N0CALL-7": where an address shows
    // drop: end the call at the next pass, as lineClose would, with this as
    // the reason (a static string). The producer's to set or take back; the
    // core clears it when a session opens or ends.
    const char* drop = nullptr;

    // The core's. Set by lineOpen, cleared when the session ends. A producer
    // may read them: node is the caller node (0 once a sysop elevates over
    // it), 0xFF while no session is open; call is Session::call; nodes the
    // mask it was opened with, which DROP goes back into.
    uint8_t    node  = 0xFF;
    uint32_t   call  = 0;
    uint16_t   nodes = 0;
    // The core's too, and kept across calls: wrong staff passwords on this
    // line, the window they began (the ban list's rule, BBS_BAN_TRIES in
    // BBS_BAN_WINDOW_MS), since the ban list keys on an address.
    uint8_t    staffFails = 0;
    uint32_t   staffAt    = 0;

    bool open() const { return node != 0xFF; }
};

// kindName: how a caller of this kind reached the board, as the login's
// connection line and the logs say it ("Serial", "Radio").
inline const char* kindName(Kind k) {
    switch (k) {
        case Kind::Socket:  return "Telnet";
        case Kind::Ssh:     return "SSH";
        case Kind::Serial:  return "Serial";
        case Kind::Rf:      return "Radio";
        case Kind::Callin:  return "Satellite";
        case Kind::Console: return "Console";
    }
    return "Line";
}

} // namespace cline
