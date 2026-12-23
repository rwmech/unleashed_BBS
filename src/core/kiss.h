/*
 * ===========================================================================
 *  µnleashed BBS
 *  Electronic freedom on a microcontroller.
 * ===========================================================================
 *
 * File:         src/core/kiss.h
 * Module:       Core / KISS framing for a packet radio TNC
 *
 * Purpose:      The byte framing a TNC in KISS mode speaks on its serial
 *               port (Chepponis and Karn, "The KISS TNC", 1987): every frame
 *               is FEND, a command byte, the data with FEND and FESC escaped,
 *               and FEND. The command byte's high nibble is the TNC's radio
 *               port, the low nibble what the frame is: 0 an AX.25 frame
 *               (the TNC has already checked and stripped the FCS), 1 to 5
 *               the timing parameters, 0xFF "leave KISS".
 *
 *               And the TNCs' own ways into KISS, as data rather than
 *               literals: a Kantronics takes INTFACE KISS then RESET (with
 *               XFLOW OFF first, and its autobaud and callsign questions
 *               answered when it is fresh from the factory: Ear), a
 *               TNC-2 class unit (MFJ, PacComm, the TAPR TNC-2 and its
 *               clones) KISS ON then RESTART. Each is a list of lines with a
 *               wait after each, which the ham plugin sends one at a time
 *               from its tick, so nothing waits on the BBS loop.
 *
 * Design:       Pure code: no platform, no heap, no session. The decoder is
 *               a streaming state machine holding at most one frame of
 *               kMaxFrame bytes; a frame that would be longer is dropped
 *               whole, never cut, because a cut AX.25 frame parses as a
 *               shorter valid one with the wrong data in it.
 *
 * Interfaces:   kiss::encode, kiss::Decoder, kiss::Model, kiss::initSteps,
 *               kiss::Ear, kiss::parseCustom, kiss::kExit
 * Depends on:   nothing
 * Libraries:    none (libc)
 * Targets:      ESP32-WROOM-32E (ESP-IDF 5.3.1) and the Linux host build
 * See also:     HAM.md, src/core/ax25.h, host/test_ax25.cpp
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

namespace kiss {

constexpr uint8_t FEND  = 0xC0;
constexpr uint8_t FESC  = 0xDB;
constexpr uint8_t TFEND = 0xDC;
constexpr uint8_t TFESC = 0xDD;

// The low nibble of the command byte.
enum Cmd : uint8_t {
    CMD_DATA     = 0,   // an AX.25 frame, no FCS
    CMD_TXDELAY  = 1,   // keyup delay, in 10 ms units
    CMD_PERSIST  = 2,   // p-persistence, 0..255 (p = (P + 1) / 256)
    CMD_SLOTTIME = 3,   // slot interval, in 10 ms units
    CMD_TXTAIL   = 4,   // obsolete in the spec, still honoured by some
    CMD_DUPLEX   = 5,   // 0 half duplex, anything else full
    CMD_HARDWARE = 6,   // vendor specific, never sent
    CMD_RETURN   = 0xFF // the whole byte: leave KISS
};

// kMaxFrame: the longest AX.25 frame a KISS port carries here, without the
// FCS: two addresses and eight digipeaters (70), control and PID (2), and
// 256 bytes of information (AX.25's N1 default), rounded up. A TNC that
// sends longer is not speaking AX.25 2.x on our behalf.
constexpr size_t kMaxFrame = 340;

// encodedMax: the most bytes encode() can write for n bytes of data: both
// FENDs, the command byte escaped, every data byte escaped.
constexpr size_t encodedMax(size_t n) { return 2 + 2 + 2 * n; }

// encode: one KISS frame into out. Returns the length written, or 0 when
// cap is too small (nothing half-written is meant to be sent).
size_t encode(uint8_t port, uint8_t cmd, const uint8_t* data, size_t n,
              uint8_t* out, size_t cap);

// The "leave KISS" frame, C0 FF C0. Sent before a text init (Xastir's
// habit), so a TNC already in KISS is put back at its command prompt first
// rather than reading the init lines as a frame to transmit.
extern const uint8_t kExit[3];

// ---------------------------------------------------------------------------
// Decoder: feed bytes as they arrive, one at a time. push() returns true
// when a whole frame is ready; read it with port(), cmd(), data() and len()
// before the next push, which starts on the next frame.
//
// Bytes outside a frame are ignored, so a TNC's banner or a command prompt
// echoed before KISS took hold costs nothing. Back-to-back FENDs are one
// boundary, as the spec allows. A frame with a bad escape or one too long
// is dropped and counted in errors(); the next FEND starts clean.
// ---------------------------------------------------------------------------
class Decoder {
public:
    void reset() { len_ = 0; esc_ = false; bad_ = false; in_ = false; }
    bool push(uint8_t c);

    uint8_t        port() const { return cmdByte_ == CMD_RETURN ? 0 : (cmdByte_ >> 4); }
    uint8_t        cmd()  const { return cmdByte_ == CMD_RETURN ? CMD_RETURN : (cmdByte_ & 0x0F); }
    const uint8_t* data() const { return buf_; }
    size_t         len()  const { return outLen_; }
    uint32_t       errors() const { return errors_; }
    uint32_t       frames() const { return frames_; }

private:
    uint8_t  buf_[kMaxFrame];
    uint16_t len_     = 0;      // bytes after the command byte
    uint16_t outLen_  = 0;      // the finished frame's length
    uint8_t  cmdByte_ = 0;
    bool     haveCmd_ = false;
    bool     esc_     = false;
    bool     bad_     = false;
    bool     in_      = false;  // a FEND has been seen
    uint32_t errors_  = 0;
    uint32_t frames_  = 0;
};

// ---------------------------------------------------------------------------
// How a TNC is put into KISS.
//
// Each model is a list of steps: bytes to send (with no terminator added:
// the CR is in the text) and how long to wait after them before the next.
// The waits are generous on purpose, because an old TNC answering a command
// with a page of text at 9600 baud takes a while, and a line sent while it
// is still talking can be lost.
// ---------------------------------------------------------------------------
enum class Model : uint8_t {
    Kiss,         // already in KISS: send nothing (the parameters still go)
    Kantronics,   // KPC-3, KPC-3+, KPC-9612: INTFACE KISS, RESET
    Tnc2,         // TAPR TNC-2 and clones, MFJ-1270/1274, PacComm: KISS ON, RESTART
    Custom,       // the sysop's own lines
};

struct Step {
    const char* text;   // bytes to send, may hold control characters
    uint8_t     len;    // how many
    bool        prompt; // go on as soon as the TNC shows "cmd:"; waitMs is then the most to wait
    uint16_t    waitMs; // pause after sending, before the next step
};

// initSteps: the preset's steps, and how many. Custom has none here: its
// lines come from parseCustom.
const Step* initSteps(Model m, uint8_t& count);

// ---------------------------------------------------------------------------
// Ear: what a TNC that is not in KISS yet is saying, fed a byte at a time.
// Only the three things the way in has to act on: the command prompt, and
// the two questions a Kantronics asks when it is fresh from the factory or a
// hard reset ("PRESS (*) TO SET BAUD RATE" at one speed after another until
// a "*" comes back, then "ENTER YOUR CALLSIGN=>"). At the wrong speed the
// first is noise, so a match means the speeds agree now.
// ---------------------------------------------------------------------------
enum class Said : uint8_t { Nothing, Prompt, Baud, Call };

class Ear {
public:
    Said push(uint8_t c);
private:
    char tail_[8] = {};     // the last eight characters, bit 7 off
};

// modelName / modelFromText: the words CONFIG and system.cfg use
// ("kiss", "kantronics", "tnc2", "custom").
const char* modelName(Model m);
bool        modelFromText(const char* t, Model& out);

// parseCustom: the sysop's init text, lines separated by '|', into steps
// over a caller-owned buffer. "^C" is Ctrl-C (0x03), "^[" is ESC, "^^" a
// literal caret; every line gets a CR. Each step waits waitMs. Returns how
// many steps were made, at most maxSteps; 0 for empty text. The steps point
// into buf, so buf must outlive them.
uint8_t parseCustom(const char* text, char* buf, size_t bufCap,
                    Step* steps, uint8_t maxSteps, uint16_t waitMs);

// The timing parameters, sent as KISS frames once the TNC is in KISS.
struct Params {
    uint8_t txDelay  = 30;   // 300 ms
    uint8_t persist  = 63;   // p = 0.25
    uint8_t slotTime = 10;   // 100 ms
    uint8_t txTail   = 0;
    uint8_t duplex   = 0;
};

// paramFrames: all five parameter frames for port into out, back to back.
// Returns the bytes written, 0 when cap is too small.
size_t paramFrames(const Params& p, uint8_t port, uint8_t* out, size_t cap);

} // namespace kiss
