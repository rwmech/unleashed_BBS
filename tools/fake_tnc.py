#!/usr/bin/env python3
# ===========================================================================
#  µnleashed BBS
#  Electronic freedom on a microcontroller.
# ===========================================================================
#
# File:         tools/fake_tnc.py
# Module:       Tools / a stand-in KISS TNC and AX.25 stations, for the host
#
# Purpose:      What the host board's ham plugin talks to instead of a radio
#               (1.3.0). It listens on TCP as Direwolf's KISS port does (8001
#               by convention), the board connects to it, and it plays both
#               the TNC (KISS framing, and a TNC-2 class command prompt
#               until KISS ON and RESTART put it into KISS) and any number of
#               AX.25 stations on the "air" that connect to the board, type,
#               read and disconnect.
#
#               Written from the AX.25 2.2 specification (TAPR, revision of
#               2017) and the KISS paper (Chepponis and Karn, 1987), and
#               sharing no code with the firmware. That is the point of it:
#               a tester written beside the code agrees with the code. So it
#               ENFORCES the spec on everything the board transmits and keeps
#               a list of every violation:
#
#                 - a KISS frame with a bad escape, or for a port other than 0
#                 - an AX.25 frame that does not parse, or whose source is not
#                   the board's callsign (station identification)
#                 - a command that should be a response or the other way round
#                   (SABM, DISC, I are commands; UA, DM, FRMR responses)
#                 - an I frame longer than paclen, with a PID other than F0,
#                   or an N(S) outside the board's window as this station
#                   last told it (more than k frames beyond its N(R))
#                 - an N(R) acknowledging a frame this station never sent, or
#                   one that was dropped on the way (the board cannot have it)
#                 - an F bit set with no poll outstanding, or a poll (P=1)
#                   left unanswered past a deadline
#                 - anything at all after the board said UA to our DISC
#
#               Faults on purpose, both ways: drop the board's next frame of a
#               kind (it never reaches the station), drop or duplicate our own
#               next frame, send a frame out of sequence, poll.
#
# Use:          as a library from tools/testclient.py:
#                   tnc = FakeTnc(port=0, board="N0CALL", k=4, paclen=128)
#                   tnc.accept(timeout)          # the board connects
#                   st = tnc.station("N0CALL-1")
#                   st.connect()                 # SABM, UA
#                   st.send(b"hello\r")
#                   st.expect(b"Call:", 10)
#                   st.disconnect()
#                   assert not tnc.violations
#               or by hand:  python tools/fake_tnc.py --port 8001
#               (connects N0CALL-1 when the board arrives, stdin to the air)
#               and:         python tools/fake_tnc.py --self-test
#
# Libraries:    Python 3 standard library only
# Targets:      Linux (the host build's machine)
# See also:     src/core/ax25.h, src/core/kiss.h, HAM.md
#
# Copyright 2026 - Robert Mech
# License:      GNU General Public License v3 or later
# SPDX-License-Identifier: GPL-3.0-or-later
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the
# Free Software Foundation; either version 3 of the License, or (at your
# option) any later version.
#
# This program is distributed in the hope that it will be useful, but
# WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
# General Public License for more details.
#
# You should have received a copy of the GNU General Public License along
# with this program. If not, see <https://www.gnu.org/licenses/>. The full
# text is in the LICENSE file at the top of this repository.
# ===========================================================================

import argparse
import select
import socket
import sys
import time

FEND, FESC, TFEND, TFESC = 0xC0, 0xDB, 0xDC, 0xDD

# Control field values, modulo 8, P/F (0x10) clear. AX.25 2.2 section 4.3.
RR, RNR, REJ, SREJ = 0x01, 0x05, 0x09, 0x0D
SABM, SABME, DISC, DM, UA, FRMR, UI = 0x2F, 0x6F, 0x43, 0x0F, 0x63, 0x87, 0x03
PF = 0x10
PID_NONE = 0xF0

COMMAND_ONLY = {SABM: "SABM", SABME: "SABME", DISC: "DISC"}
RESPONSE_ONLY = {UA: "UA", DM: "DM", FRMR: "FRMR"}


# ---------------------------------------------------------------------------
# KISS
# ---------------------------------------------------------------------------
def kiss_wrap(data, cmd=0, port=0):
    out = bytearray([FEND])
    for b in bytes([((port & 0x0F) << 4) | (cmd & 0x0F)]) + bytes(data):
        if b == FEND:
            out += bytes([FESC, TFEND])
        elif b == FESC:
            out += bytes([FESC, TFESC])
        else:
            out.append(b)
    out.append(FEND)
    return bytes(out)


class KissReader:
    """Bytes in, (command byte, payload) frames out. Bad escapes recorded."""

    def __init__(self):
        self.buf = bytearray()
        self.inframe = False
        self.esc = False
        self.bad = False
        self.errors = []

    def feed(self, data):
        frames = []
        for b in data:
            if b == FEND:
                if self.inframe and self.buf and not self.bad:
                    frames.append((self.buf[0], bytes(self.buf[1:])))
                elif self.bad:
                    self.errors.append("a KISS frame with a bad escape")
                self.buf = bytearray()
                self.inframe = True
                self.esc = False
                self.bad = False
                continue
            if not self.inframe:
                continue
            if self.esc:
                self.esc = False
                if b == TFEND:
                    b = FEND
                elif b == TFESC:
                    b = FESC
                else:
                    self.bad = True
                    continue
            elif b == FESC:
                self.esc = True
                continue
            self.buf.append(b)
        return frames


# ---------------------------------------------------------------------------
# AX.25 addresses and frames, from section 3 of the spec
# ---------------------------------------------------------------------------
def split_call(text):
    if "-" in text:
        call, ssid = text.split("-", 1)
        return call.upper(), int(ssid)
    return text.upper(), 0


def addr_bytes(text, cbit, last):
    call, ssid = split_call(text)
    call = call.ljust(6)
    out = bytes([ord(c) << 1 for c in call])
    return out + bytes([(0x80 if cbit else 0) | 0x60 | ((ssid & 0x0F) << 1) | (1 if last else 0)])


def addr_text(seven):
    call = "".join(chr(b >> 1) for b in seven[:6]).rstrip(" ")
    ssid = (seven[6] >> 1) & 0x0F
    return call if ssid == 0 else f"{call}-{ssid}"


class Frame:
    def __init__(self):
        self.dest = ""
        self.src = ""
        self.digis = []          # [(call, repeated)]
        self.command = True
        self.legacy = False      # both C bits alike: a 1.x station
        self.ctl = 0
        self.pid = None
        self.info = b""

    def kind(self):
        if self.ctl & 1 == 0:
            return "I"
        return "S" if self.ctl & 3 == 1 else "U"

    def pf(self):
        return bool(self.ctl & PF)

    def nr(self):
        return (self.ctl >> 5) & 7

    def ns(self):
        return (self.ctl >> 1) & 7

    def stype(self):
        return self.ctl & 0x0F if self.kind() == "S" else self.ctl & ~PF & 0xFF

    def name(self):
        k = self.kind()
        if k == "I":
            return f"I ns={self.ns()} nr={self.nr()}"
        t = self.stype()
        names = {RR: "RR", RNR: "RNR", REJ: "REJ", SREJ: "SREJ", SABM: "SABM", SABME: "SABME",
                 DISC: "DISC", DM: "DM", UA: "UA", FRMR: "FRMR", UI: "UI"}
        n = names.get(t, f"ctl={self.ctl:02X}")
        return f"{n} nr={self.nr()}" if k == "S" else n


def parse_frame(b):
    """An AX.25 frame without FCS, or a string saying why not."""
    f = Frame()
    addrs = []
    at = 0
    while True:
        if at + 7 > len(b):
            return "the address field runs off the end"
        chunk = b[at:at + 7]
        for c in chunk[:6]:
            if c & 1:
                return "an address character with its low bit set"
            ch = chr(c >> 1)
            if not (ch.isdigit() or ("A" <= ch <= "Z") or ch == " "):
                return f"a character {ch!r} that is not A-Z, 0-9 or space"
        call = "".join(chr(c >> 1) for c in chunk[:6])
        if not call.strip(" ") or " " in call.rstrip(" "):
            return "an empty callsign, or a space inside one"
        addrs.append(chunk)
        at += 7
        if chunk[6] & 1:
            break
        if len(addrs) >= 10:
            return "more than eight digipeaters"
    if len(addrs) < 2:
        return "fewer than two addresses"
    f.dest = addr_text(addrs[0])
    f.src = addr_text(addrs[1])
    dc = bool(addrs[0][6] & 0x80)
    sc = bool(addrs[1][6] & 0x80)
    f.legacy = dc == sc
    f.command = dc and not sc
    for a in addrs[2:]:
        f.digis.append((addr_text(a), bool(a[6] & 0x80)))
    if at >= len(b):
        return "no control field"
    f.ctl = b[at]
    at += 1
    if f.kind() == "I" or (f.kind() == "U" and f.stype() == UI):
        if at >= len(b):
            return "an I or UI frame with no PID"
        f.pid = b[at]
        at += 1
    f.info = bytes(b[at:])
    return f


def build_frame(dest, src, ctl, command, info=b"", pid=None, digis=()):
    out = addr_bytes(dest, command, False)
    out += addr_bytes(src, not command, not digis)
    for i, (call, rep) in enumerate(digis):
        out += addr_bytes(call, rep, i + 1 == len(digis))
    out += bytes([ctl])
    if pid is not None:
        out += bytes([pid])
    return out + bytes(info)


# ---------------------------------------------------------------------------
# One station on the air
# ---------------------------------------------------------------------------
class Station:
    """An AX.25 2.0 station, modulo 8, written from the spec's SDL.

    Its own sending is plain go-back-N (k frames, T1, poll on timeout); its
    receiving takes frames in sequence only and REJs a gap once. What it
    gets from the board is checked against what the spec allows.
    """

    def __init__(self, tnc, call, k=4, paclen=128, t1=3.0, delayed_ack=0.0):
        self.tnc = tnc
        self.call = call
        self.k = k
        self.paclen = paclen
        self.t1 = t1
        self.delayed_ack = delayed_ack
        self.state = "disconnected"
        self.vs = self.va = self.vr = 0
        self.sent = {}            # ns -> info, frames not yet acknowledged
        self.queue = bytearray()  # bytes not yet framed
        self.received = bytearray()
        self.rej_sent = False
        self.t1_at = None
        self.ack_at = None
        self.poll_out = False     # we sent P=1 and wait for F=1
        self.board_poll = None    # deadline for the board's answer... ours to them
        self.must_answer_by = None  # the board polled us (unused: we answer at once)
        self.our_poll_deadline = None
        self.board_vr = 0         # what the board can have: I frames of ours delivered in sequence
        self.board_nr_seen = 0    # the last N(R) we delivered to the board
        self.nr_history = []      # (time, N(R)) delivered, for frames that crossed ours
        self.drop_rx = []         # kinds of the board's frames to drop on the way to us
        self.drop_tx = []         # kinds of our own frames to drop
        self.dup_tx = []          # kinds of our own frames to send twice
        self.events = []
        self.closed_by_board = False
        self.after_ua_to_disc = False
        self.refused = False
        self.delivered = {}       # N(S) -> the bytes accepted under it, to check resends

    # -- the air ---------------------------------------------------------
    def _tx(self, ctl, command, info=b"", pid=None, kind="?"):
        raw = build_frame(self.tnc.board, self.call, ctl, command, info, pid)
        if kind in self.drop_tx:
            self.drop_tx.remove(kind)
            self.tnc.log(f"{self.call}: (lost on air) {kind}")
            return False
        self.tnc._air_to_board(raw)
        if kind in self.dup_tx:
            self.dup_tx.remove(kind)
            self.tnc._air_to_board(raw)
        return True

    def _tx_s(self, t, command, pf):
        ctl = (self.vr << 5) | (PF if pf else 0) | t
        names = {RR: "RR", RNR: "RNR", REJ: "REJ"}
        if self._tx(ctl, command, kind=names[t]):
            self._delivered_nr(self.vr)
        self.ack_at = None

    def _tx_i(self, ns, info, pf=False):
        ctl = (self.vr << 5) | (PF if pf else 0) | (ns << 1)
        if self._tx(ctl, True, info, PID_NONE, kind="I"):
            self._delivered_nr(self.vr)
            if ns == self.board_vr:
                self.board_vr = (self.board_vr + 1) & 7
        self.ack_at = None
        if pf:
            self.poll_out = True
            self.our_poll_deadline = time.time() + 15

    def _delivered_nr(self, nr):
        now = time.time()
        self.board_nr_seen = nr
        self.nr_history.append((now, nr))
        self.nr_history = [(t, n) for (t, n) in self.nr_history if now - t < 5.0][-16:]

    def _ns_ok(self, ns):
        # The board may have at most k frames outstanding past its V(A),
        # which is some N(R) we delivered to it. A frame it sent just before
        # our latest N(R) reached it crosses that N(R) on the air, so any
        # N(R) of the last few seconds (or none yet: V(A) 0) will do.
        cands = [n for (_, n) in self.nr_history] or [0]
        if not self.nr_history:
            cands = [0]
        return any((ns - n) & 7 < self.tnc.k for n in cands + [self.board_nr_seen])

    # -- what tests call -------------------------------------------------
    def connect(self, timeout=20):
        self.state = "connecting"
        self.vs = self.va = self.vr = 0
        self.board_vr = 0
        self.board_nr_seen = 0
        self.nr_history = []
        self.refused = False
        self.closed_by_board = False
        self.delivered = {}
        deadline = time.time() + timeout
        tries = 0
        while time.time() < deadline:
            tries += 1
            self._tx(SABM | PF, True, kind="SABM")
            end = min(deadline, time.time() + self.t1)
            while time.time() < end and self.state == "connecting":
                self.tnc.pump(0.05)
            if self.state == "connected":
                return True
            if self.refused:
                return False
        return False

    def send(self, data):
        self.queue += bytes(data)
        self._pump_tx()

    def poll(self):
        """Send RR command with P=1: the board must answer RR or RNR F=1."""
        self._tx_s(RR, True, True)
        self.poll_out = True
        self.our_poll_deadline = time.time() + 10

    def disconnect(self, timeout=20):
        deadline = time.time() + timeout
        while self.queue or self.sent:
            if time.time() > deadline:
                break
            self.tnc.pump(0.05)
        self.state = "disconnecting"
        while time.time() < deadline:
            self._tx(DISC | PF, True, kind="DISC")
            end = min(deadline, time.time() + self.t1)
            while time.time() < end and self.state == "disconnecting":
                self.tnc.pump(0.05)
            if self.state == "after-disc":
                return True
        return False

    def expect(self, needle, timeout=15):
        """Pump until needle is in what the board has sent; True if it came."""
        needle = needle if isinstance(needle, bytes) else needle.encode()
        deadline = time.time() + timeout
        while time.time() < deadline:
            if needle in self.received:
                return True
            self.tnc.pump(0.05)
        return needle in self.received

    def take(self):
        """Everything received so far, and forget it."""
        out = bytes(self.received)
        self.received = bytearray()
        return out

    def wait_closed(self, timeout=20):
        deadline = time.time() + timeout
        while time.time() < deadline and self.state not in ("disconnected", "after-disc"):
            self.tnc.pump(0.05)
        return self.state in ("disconnected", "after-disc")

    # -- the board's frames arrive ---------------------------------------
    def _violation(self, what, f=None):
        self.tnc._violation(f"{self.call}: {what}" + (f" ({f.name()})" if f else ""))

    def _nr_ok(self, nr):
        # The board's N(R) acknowledges our frames up to nr-1. It may not
        # acknowledge one we never sent, nor one that never reached it.
        out = (self.vs - self.va) & 7
        if (nr - self.va) & 7 > out:
            return "acknowledges a frame this station never sent"
        if (nr - self.va) & 7 > (self.board_vr - self.va) & 7:
            return "acknowledges a frame that never reached it"
        return None

    def _ack(self, nr):
        while self.va != nr:
            self.sent.pop(self.va, None)
            self.va = (self.va + 1) & 7
        if self.va == self.vs:
            self.t1_at = None
        else:
            self.t1_at = time.time() + self.t1

    def board_frame(self, f):
        if self.state == "after-disc":
            if not (f.kind() == "U" and f.stype() in (UA, DM)):
                self._violation("sent a frame after it answered DISC", f)
            return
        k = f.kind()
        kind_name = "I" if k == "I" else f.name().split()[0]
        if kind_name in self.drop_rx:
            self.drop_rx.remove(kind_name)
            self.tnc.log(f"{self.call}: (board's {kind_name} lost on air)")
            return
        t = f.stype()
        if f.legacy:
            self._violation("both C bits alike: AX.25 2.0 says command or response", f)
        if k == "U":
            if t in COMMAND_ONLY and not f.command:
                self._violation(f"{COMMAND_ONLY[t]} sent as a response", f)
            if t in RESPONSE_ONLY and f.command:
                self._violation(f"{RESPONSE_ONLY[t]} sent as a command", f)
            if t == UA:
                if self.state == "connecting":
                    if not f.pf():
                        self._violation("UA to our SABM without F", f)
                    self.state = "connected"
                    self.vs = self.va = self.vr = 0
                    self.board_vr = 0
                    self.events.append("connected")
                elif self.state == "disconnecting":
                    self.state = "after-disc"
                    self.events.append("disconnected")
                # a UA anywhere else is a duplicate: harmless
                return
            if t == DM:
                if self.state == "connecting":
                    self.refused = True
                    self.state = "disconnected"
                    self.events.append("refused")
                else:
                    self.state = "disconnected"
                    self.closed_by_board = True
                    self.events.append("dm")
                return
            if t == DISC:
                self._tx(UA | (PF if f.pf() else 0), False, kind="UA")
                self.state = "disconnected"
                self.closed_by_board = True
                self.events.append("disc")
                return
            if t == SABM:
                # The board reset the link (or connects out): answer, restart.
                self._tx(UA | (PF if f.pf() else 0), False, kind="UA")
                self.state = "connected"
                self.vs = self.va = self.vr = 0
                self.board_vr = 0
                self.sent = {}
                self.delivered = {}
                self.events.append("reset")
                return
            if t == FRMR:
                self.events.append("frmr")
                return
            if t == UI:
                self.events.append("ui")
                self.tnc.beacons.append(f)
                return
            self._violation("a U frame of no known type", f)
            return

        if self.state != "connected":
            # The board closed this link itself (DISC or DM): an I or S frame
            # after that is the board talking on a link it ended.
            if self.closed_by_board and self.state == "disconnected":
                self._violation("an I or S frame after it closed the link", f)
            if f.command and f.pf():
                self._tx(DM | PF, False, kind="DM")
            return

        # S and I frames on a link: N(R) first.
        nr = f.nr()
        bad = self._nr_ok(nr)
        if bad:
            self._violation(bad, f)
            return
        if f.pf() and not f.command:
            if not self.poll_out:
                self._violation("F set with no poll of ours outstanding", f)
            self.poll_out = False
            self.our_poll_deadline = None
        if k == "S":
            if f.info:
                self._violation("an S frame with an information field", f)
            if t not in (RR, RNR, REJ):
                self._violation("an S frame AX.25 2.0 does not have", f)
            self.peer_busy = t == RNR
            self._ack(nr)
            if t == REJ or (f.pf() and not f.command and self.va != self.vs):
                self._resend()
            if f.command and f.pf():
                self._tx_s(RR, False, True)
            self._pump_tx()
            return

        # I frame
        if not f.command:
            self._violation("an I frame sent as a response", f)
        if f.pid != PID_NONE:
            self._violation(f"an I frame with PID {f.pid:#04x}, not F0", f)
        if len(f.info) > self.tnc.paclen:
            self._violation(f"an I frame of {len(f.info)} bytes, over paclen {self.tnc.paclen}", f)
        # A packet line is printable text and CR: no LF, no escape, no bell,
        # nothing that moves a cursor on a terminal that has none.
        bad_bytes = sorted({b for b in f.info if b != 0x0D and not (0x20 <= b < 0x7F)})
        if bad_bytes:
            self._violation("control or 8-bit bytes on the air: " +
                            " ".join(f"{b:02X}" for b in bad_bytes[:6]), f)
        # A frame already taken under this N(S), sent again, must be the
        # same bytes: a re-cut that moves the boundaries repeats or loses
        # data with every check above still passing.
        back = (self.vr - f.ns()) & 7
        if 1 <= back <= self.tnc.k and f.ns() in self.delivered and self.delivered[f.ns()] != f.info:
            self._violation(f"a resend of N(S) {f.ns()} carries different bytes", f)
        # The board may send N(S) from its V(A) (our last N(R) to it) up to
        # k - 1 beyond: never more than k frames outstanding.
        if not self._ns_ok(f.ns()):
            self._violation(f"N(S) {f.ns()} is k={self.tnc.k} or more past every N(R) we gave it", f)
        self._ack(nr)
        if f.ns() == self.vr:
            self.received += f.info
            self.delivered[f.ns()] = bytes(f.info)
            self.vr = (self.vr + 1) & 7
            self.rej_sent = False
            if f.pf():
                self._tx_s(RR, False, True)
            elif self.delayed_ack:
                if self.ack_at is None:
                    self.ack_at = time.time() + self.delayed_ack
            else:
                self._tx_s(RR, False, False)
        else:
            if not self.rej_sent:
                self.rej_sent = True
                self._tx_s(REJ, False, f.pf())
            elif f.pf():
                self._tx_s(RR, False, True)
        self._pump_tx()

    # -- our side of the link -------------------------------------------
    def _resend(self):
        self.vs = self.va
        self._pump_tx(resend=True)

    def _pump_tx(self, resend=False):
        if self.state != "connected" or getattr(self, "peer_busy", False):
            return
        while (self.vs - self.va) & 7 < self.k:
            if self.vs in self.sent:
                info = self.sent[self.vs]
            elif self.queue:
                info = bytes(self.queue[:self.paclen])
                del self.queue[:len(info)]
                self.sent[self.vs] = info
            else:
                break
            self._tx_i(self.vs, info)
            self.vs = (self.vs + 1) & 7
            if self.t1_at is None:
                self.t1_at = time.time() + self.t1

    def timers(self, now):
        if self.state != "connected":
            return
        if self.ack_at is not None and now >= self.ack_at:
            self._tx_s(RR, False, False)
        if self.t1_at is not None and now >= self.t1_at:
            # Go back and poll, the spec's timer recovery reduced: ask with
            # P=1 and resend on the F=1 answer (board_frame does).
            self.t1_at = now + self.t1
            self._tx_s(RR, True, True)
            self.poll_out = True
            self.our_poll_deadline = now + 15
        if self.our_poll_deadline is not None and now >= self.our_poll_deadline:
            self._violation("our poll (P=1) was not answered with F=1 in 15 s")
            self.our_poll_deadline = None
            self.poll_out = False


# ---------------------------------------------------------------------------
# The TNC
# ---------------------------------------------------------------------------
class FakeTnc:
    """A KISS TNC on TCP, and the stations on its air.

    model: "kiss"  KISS from the start (Direwolf's KISS port)
           "tnc2"  a command prompt until KISS ON then RESTART
           "kantronics"  a KPC-3 Plus, played from its manual (Rev H): see
                         _kpc_tick and _kpc_bytes. start says how it is found:
             "cmd"       at cmd:, set up before, INTFACE TERMINAL
             "fresh"     from the factory: autobaud, then the callsign
                         question, then cmd: with the NEWUSER command set
             "converse"  in converse mode, where a typed line goes on the air
             "kiss"      in KISS from an earlier start (kept over power off)
             "silent"    nothing it says reaches the board
             "deaf"      fresh, and nothing the board says reaches it
             "monitor"   as kiss, and out of KISS its monitor prints packets
                         that hold the words of its own questions
             "spoiled"   as cmd, and the first INTFACE KISS is not understood
             "stubborn"  as cmd, and no INTFACE KISS ever is
    """

    # The speeds the autobaud message is tried at. The manual gives the set
    # (ABAUD, p. 151) and not the order or the time spent on each.
    RATES = (1200, 2400, 4800, 9600, 19200)
    # Commands the manual does not list in the NEWUSER set (pp. 57, 58).
    NOT_NEWUSER = ("XFLOW",)

    def __init__(self, port=0, board="N0CALL", k=4, paclen=128, model="kiss", verbose=False,
                 start="cmd", baud=9600):
        self.board = board
        self.k = k
        self.paclen = paclen
        self.model = model
        self.verbose = verbose
        self.kiss_on = model == "kiss" or (model == "kantronics" and start in ("kiss", "monitor"))
        self.start = start
        self.baud = baud          # the speed the board's UART is at
        self.kpc = {"fresh": "autobaud", "deaf": "autobaud", "converse": "converse"}.get(start, "cmd")
        self.intface = {"fresh": "NEWUSER", "deaf": "NEWUSER", "kiss": "KISS", "monitor": "KISS"}.get(start, "TERMINAL")
        self.xflow = True         # the factory default (p. 42)
        self.mycall = "" if start in ("fresh", "deaf") else "N0CALL"
        self.refuse_kiss = {"spoiled": 1, "stubborn": 1000}.get(start, 0)
        self.heard = 0            # packets the monitor has printed
        self.rate = 0             # which of RATES the autobaud message is at
        self.rate_at = 0.0
        self.stars = 0            # "*" bytes that arrived in autobaud
        self.aired = []           # lines typed in converse: a real one transmits them
        self.cmdline = bytearray()
        self.commands = []        # lines typed at the command prompt
        self.params = {}          # KISS parameter frames seen: cmd -> value
        self.violations = []
        self.beacons = []
        self.stations = {}
        self.reader = KissReader()
        self.srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.srv.bind(("127.0.0.1", port))
        self.srv.listen(1)
        self.port = self.srv.getsockname()[1]
        self.conn = None
        self.frames_from_board = 0

    def log(self, msg):
        if self.verbose:
            print(f"fake_tnc: {msg}", file=sys.stderr)

    def _violation(self, what):
        self.violations.append(what)
        self.log(f"VIOLATION: {what}")

    def accept(self, timeout=20):
        self.srv.settimeout(timeout)
        try:
            self.conn, _ = self.srv.accept()
        except socket.timeout:
            return False
        self.conn.setblocking(False)
        return True

    def station(self, call, **kw):
        st = Station(self, call, k=kw.pop("k", self.k), paclen=kw.pop("paclen", self.paclen), **kw)
        self.stations[call] = st
        return st

    def close(self):
        for s in (self.conn, self.srv):
            try:
                if s:
                    s.close()
            except OSError:
                pass
        self.conn = None

    def connected(self):
        return self.conn is not None

    # -- bytes from the board --------------------------------------------
    def pump(self, wait=0.05):
        now = time.time()
        for st in list(self.stations.values()):
            st.timers(now)
        if self.model == "kantronics" and not self.kiss_on:
            self._kpc_tick(now)
        if not self.conn:
            time.sleep(wait)
            return
        r, _, _ = select.select([self.conn], [], [], wait)
        if not r:
            return
        try:
            data = self.conn.recv(4096)
        except (BlockingIOError, InterruptedError):
            return
        except OSError:
            data = b""
        if not data:
            self.log("the board hung up the TCP link")
            self.conn = None
            return
        if not self.kiss_on:
            (self._kpc_bytes if self.model == "kantronics" else self._command_bytes)(data)
            return
        for cmd, payload in self.reader.feed(data):
            self._kiss_frame(cmd, payload)
        for e in self.reader.errors:
            self._violation(e)
        self.reader.errors = []

    def _command_bytes(self, data):
        # A TNC at its command prompt: C0 FF C0 and Ctrl-C are noise to it,
        # every CR ends a line, and the right pair of lines turns KISS on.
        for b in data:
            if b in (0x0D, 0x0A):
                line = self.cmdline.decode("latin-1").strip().upper()
                self.cmdline = bytearray()
                if line:
                    self.commands.append(line)
                    self.log(f"cmd: {line}")
                    self._send_raw(b"\r\ncmd:")
                    if self.model == "tnc2" and line == "RESTART" and "KISS ON" in self.commands:
                        self.kiss_on = True
                continue
            if 0x20 <= b < 0x7F:
                self.cmdline.append(b)

    # -- a KPC-3 Plus that is not in KISS ---------------------------------
    def _say(self, text):
        if self.start != "silent":
            self._send_raw(text)

    def _kpc_tick(self, now):
        # AUTOBAUD (pp. 41, 151): the question at one speed after another. At
        # a speed that is not the board's it arrives as noise.
        if self.start == "monitor" and self.kpc == "cmd" and now - self.rate_at >= 0.2:
            self.rate_at = now
            self.heard += 1
            self._say(b"N0AAA>BEACON: %s\r\n" %
                      (b"send your CALLSIGN" if self.heard % 3 == 0 else b"PRESS (*) TO SET BAUD RATE"))
            return
        if self.kpc != "autobaud" or now - self.rate_at < 0.4:
            return
        self.rate_at = now
        self.rate = (self.rate + 1) % len(self.RATES)
        msg = b"\r\nPRESS (*) TO SET BAUD RATE\r\n"
        if self.RATES[self.rate] != self.baud:
            msg = bytes((b * 37 + 91) & 0xFF for b in msg)
        self._say(msg)

    def _kpc_signon(self):
        # RESET (p. 195) and the power-up: the sign-on, then the prompt.
        self._say(b"\r\nKANTRONICS KPC3P VERSION 9.1\r\ncmd:")

    def _kpc_bytes(self, data):
        for b in data:
            if self.kpc == "autobaud":
                # Only a "*" at the speed being listened at counts.
                if b == 0x2A:
                    self.stars += 1
                    if self.RATES[self.rate] == self.baud and self.start != "deaf":
                        self.kpc = "callsign"
                        self.cmdline = bytearray()
                        self._say(b"\r\nENTER YOUR CALLSIGN=> ")
                continue
            if b == 0x03:                       # COMMAND, Ctrl-C (p. 42)
                self.cmdline = bytearray()
                if self.kpc == "converse":
                    self.kpc = "cmd"
                    self._say(b"\r\ncmd:")
                continue
            if b not in (0x0D, 0x0A):
                self.cmdline.append(b)
                continue
            line = self.cmdline.decode("latin-1").strip().upper()
            self.cmdline = bytearray()
            if self.kpc == "converse":
                self.aired.append(line)
                continue
            if self.kpc == "callsign":
                if line:
                    self.mycall = line
                    self.kpc = "cmd"
                    self._kpc_signon()
                continue
            if not line:
                self._say(b"\r\ncmd:")
                continue
            self.commands.append(line)
            self.log(f"cmd: {line}")
            words = line.split()
            if words[0] in self.NOT_NEWUSER and self.intface == "NEWUSER":
                self._say(b"\r\nEH?\r\ncmd:")
            elif words[0] == "XFLOW" and len(words) == 2:
                self.xflow = words[1] != "OFF"
                self._say(b"\r\ncmd:")
            elif line == "INTFACE KISS" and self.refuse_kiss:
                self.refuse_kiss -= 1
                self._say(b"\r\nEH?\r\ncmd:")
            elif words[0] == "INTFACE" and len(words) == 2:
                self.intface = words[1]         # KISS waits for the RESET (p. 174)
                self._say(b"\r\ncmd:")
            elif line == "RESET":
                if self.intface == "KISS":
                    self.kiss_on = True         # and not a word (p. 142)
                    self.reader = KissReader()
                    return
                self._kpc_signon()
            else:
                self._say(b"\r\nEH?\r\ncmd:")

    def _send_raw(self, b):
        if self.conn:
            try:
                self.conn.sendall(b)
            except OSError:
                self.conn = None

    def _kiss_frame(self, cmd, payload):
        port = cmd >> 4
        kind = cmd & 0x0F
        if cmd == 0xFF:
            self.kiss_on = self.model == "kiss"
            self.log("the board left KISS")
            if self.model == "kantronics":
                self.kpc = "cmd"
                self.intface = "TERMINAL"
                self._kpc_signon()
            return
        if port != 0:
            self._violation(f"a KISS frame for port {port}")
            return
        if kind != 0:
            if len(payload) != 1:
                self._violation(f"KISS parameter {kind} with {len(payload)} bytes, not 1")
            else:
                self.params[kind] = payload[0]
            return
        self.frames_from_board += 1
        f = parse_frame(payload)
        if isinstance(f, str):
            self._violation(f"an AX.25 frame that does not parse: {f}")
            return
        if f.src != self.board:
            self._violation(f"a frame from {f.src}, not the board's callsign {self.board}")
        self.log(f"board -> {f.dest}: {f.name()} {f.info[:40]!r}")
        st = self.stations.get(f.dest)
        if st:
            st.board_frame(f)
        elif f.kind() == "U" and f.stype() == UI:
            self.beacons.append(f)
        elif not (f.kind() == "U" and f.stype() == DM):
            # A DM answers a station that is gone; anything else is the board
            # talking to a station nobody on this air is.
            self._violation(f"a {f.name()} to {f.dest}, a station that never called")

    def _air_to_board(self, raw):
        f = parse_frame(raw)
        if not isinstance(f, str):
            self.log(f"{f.src} -> board: {f.name()} {f.info[:40]!r}")
        self._send_raw(kiss_wrap(raw))


# ---------------------------------------------------------------------------
# Self-test: the encoders against bytes worked by hand from the spec. The
# board's own test (host/test_ax25.cpp) checks the same bytes; both match
# the spec, neither was made from the other.
# ---------------------------------------------------------------------------
def self_test():
    ok = True

    def check(what, cond):
        nonlocal ok
        print(f"  {'PASS' if cond else 'FAIL'}  {what}")
        ok = ok and cond

    sabm = build_frame("N0CALL", "N0CALL-1", SABM | PF, True)
    want = bytes([0x9C, 0x60, 0x86, 0x82, 0x98, 0x98, 0xE0,
                  0x9C, 0x60, 0x86, 0x82, 0x98, 0x98, 0x63, 0x3F])
    check("SABM N0CALL-1 to N0CALL, P set, as the spec lays it out", sabm == want)
    f = parse_frame(want)
    check("and it parses back", not isinstance(f, str) and f.command and f.src == "N0CALL-1"
          and f.stype() == SABM and f.pf())
    k = kiss_wrap(bytes([1, 0xC0, 2, 0xDB, 0xDC, 0xDD, 3]))
    check("KISS escapes", k == bytes([0xC0, 0x00, 0x01, 0xDB, 0xDC, 0x02, 0xDB, 0xDD, 0xDC, 0xDD, 0x03, 0xC0]))
    r = KissReader()
    frames = r.feed(b"cmd:" + k + bytes([0xC0, 0xC0]))
    check("KISS reader: banner ignored, one frame", len(frames) == 1 and frames[0][1] == bytes([1, 0xC0, 2, 0xDB, 0xDC, 0xDD, 3]))
    bad = r.feed(bytes([0xC0, 0x00, 0x41, 0xDB, 0x41, 0xC0]))
    check("KISS reader: a bad escape drops the frame", not bad and r.errors)
    check("a space inside a call is refused", isinstance(parse_frame(want[:2] + bytes([0x40]) + want[3:]), str))
    check("no PID on an I frame is refused", isinstance(parse_frame(want[:14] + bytes([0x00])), str))
    return ok


def main():
    ap = argparse.ArgumentParser(description="a stand-in KISS TNC over TCP, with AX.25 stations")
    ap.add_argument("--port", type=int, default=8001)
    ap.add_argument("--board", default="N0CALL")
    ap.add_argument("--call", default="N0CALL-1")
    ap.add_argument("--model", default="kiss", choices=["kiss", "tnc2", "kantronics"])
    ap.add_argument("--start", default="cmd", choices=["cmd", "fresh", "converse", "kiss", "silent",
                                                          "deaf", "monitor", "spoiled", "stubborn"],
                    help="how a kantronics TNC is found")
    ap.add_argument("--self-test", action="store_true")
    a = ap.parse_args()
    if a.self_test:
        good = self_test()
        print("fake_tnc self-test:", "passed" if good else "FAILED")
        sys.exit(0 if good else 1)
    tnc = FakeTnc(port=a.port, board=a.board, model=a.model, verbose=True, start=a.start)
    print(f"fake_tnc: listening on 127.0.0.1:{tnc.port}, waiting for the board", file=sys.stderr)
    if not tnc.accept(timeout=600):
        sys.exit("fake_tnc: nobody came")
    while not tnc.kiss_on:
        tnc.pump(0.1)
    st = tnc.station(a.call)
    if not st.connect():
        sys.exit("fake_tnc: the board did not answer the SABM")
    print(f"fake_tnc: {a.call} connected; type lines, Ctrl-D to disconnect", file=sys.stderr)
    while st.state == "connected":
        r, _, _ = select.select([sys.stdin], [], [], 0.05)
        if r:
            line = sys.stdin.readline()
            if not line:
                break
            st.send(line.rstrip("\n").encode() + b"\r")
        tnc.pump(0.05)
        out = st.take()
        if out:
            sys.stdout.write(out.decode("latin-1").replace("\r", "\n"))
            sys.stdout.flush()
    st.disconnect()
    if tnc.violations:
        print("fake_tnc: violations:", *tnc.violations, sep="\n  ", file=sys.stderr)
        sys.exit(1)


if __name__ == "__main__":
    main()
