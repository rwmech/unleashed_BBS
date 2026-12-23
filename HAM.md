<!--
 ===========================================================================
  µnleashed BBS
  Electronic freedom on a microcontroller.
 ===========================================================================

 File:         HAM.md
 Module:       Documentation / packet radio

 Purpose:      Packet radio callers through an RS-232 TNC: wiring, putting
               the TNC in KISS mode, CONFIG hamradio, how a radio caller logs
               in and what they can do.

 Audience:     A licensed sysop with a TNC and a radio.

 Copyright 2026 - Robert Mech
 License:      GNU General Public License v3 or later
 SPDX-License-Identifier: GPL-3.0-or-later
 ===========================================================================
-->

# Packet radio

Applies to versions: firmware 1.3.0-ham.4 and later (unreleased; host-tested,
never yet on a radio).

The board takes calls over packet radio through an RS-232 TNC. The TNC is
only the modem: it is put in KISS mode and the board runs AX.25 itself, so
no computer sits between the radio and the BBS. Each station that connects is
a caller on one of the caller lines kept for radio, logged in by its
callsign.

Examples here use `N0CALL`. Use your own call.

## What you need

- A TNC with an RS-232 port that speaks KISS: Kantronics KPC-3, KPC-3+,
  KPC-9612; TAPR TNC-2 and its clones (MFJ-1270, MFJ-1274, PacComm and
  others). Any TNC already in KISS works too.
- A radio, wired to the TNC as its manual says.
- An RS-232 level shifter on the board's side: a MAX3232 module. RS-232 swings
  to about ±12 V and will destroy a GPIO wired to it directly.
- Two free GPIOs for the board's UART1 (the serial plugin keeps UART2, and can
  have a caller line of its own: the radio's lines step round its node). The
  AI-Thinker ESP32-CAM has none left once its card and camera are wired, so
  its build has no packet radio at all: no `CONFIG hamradio`, and an account's
  callsign and RF pass restored onto it from another board are dropped.

## Wiring

```
 ESP32                MAX3232 module              TNC serial port
 3V3  --------------- VCC
 GND  --------------- GND ----------------------- GND (DB9 5, DB25 7)
 TX pin (CONFIG) ---- T1IN   T1OUT -------------- the TNC's RXD (data into the TNC)
 RX pin (CONFIG) ---- R1OUT  R1IN  -------------- the TNC's TXD (data out of the TNC)
```

- Power the MAX3232 from 3V3, never 5 V: its TTL side then swings 0 to 3.3 V,
  which is what a GPIO takes.
- **Connect by function, not by pin number.** The board is the computer (DTE)
  end. A computer's pins are DB9: 2 RXD in, 3 TXD out, 5 GND; DB25: 2 TXD out,
  3 RXD in, 7 GND. Many TNC ports are wired like a modem (DCE) and take a
  straight cable from a computer; some are wired like a computer and need a
  null-modem cable (2 and 3 crossed). If nothing at all comes back, swap the
  two data wires first.
- **Handshake.** The board uses no hardware flow control. A TNC that waits for
  it can be told it is there with loops at the TNC's connector: RTS to CTS
  (DB9 7 to 8, DB25 4 to 5) and DTR to DSR and DCD (DB9 4 to 6 and 1, DB25 20
  to 6 and 8).
- **Serial speed is not air speed.** The TNC's serial port runs at whatever it
  was set to (often 9600, sometimes set by autobaud the first time it is
  powered); the air runs at 1200 on VHF AFSK or 9600 on G3RUH. CONFIG's Baud
  is the serial speed. Set the TNC's serial speed once from a PC terminal, as
  its manual says, before it goes in KISS.

## Putting the TNC in KISS mode

CONFIG hamradio's TNC row picks how:

| TNC | What the board sends | Leaving KISS |
|---|---|---|
| `kiss` | nothing: the TNC is already in KISS (or is a KISS-only modem) | |
| `kantronics` | `INTFACE KISS`, then `RESET` | `C0 FF C0` |
| `tnc2` | `KISS ON`, then `RESTART` | `C0 FF C0` |
| `custom` | the Init row's lines, split by `\|`, each ending in CR; `^C` is Ctrl-C, `^[` ESC, `^^` a caret | |

Before the commands the board sends `C0 FF C0` (leave KISS, in case the TNC is
already in it) and a Ctrl-C and a CR to wake a command prompt. It waits after
each step and never holds the other callers while it does. Once in KISS it
sends TXDELAY, persistence, slot time, TX tail and duplex as KISS frames.

A Kantronics remembers `INTFACE KISS` across power cycles; getting back to its
command prompt needs `C0 FF C0` from a PC terminal (the board leaves the TNC in
KISS when it stops).

## CONFIG hamradio

`CONFIG hamradio`, section `[plugin:hamradio]` in system.cfg. The plugin is off as shipped, and takes no
calls with Lines at 0 even when switched on.

| Row | Key | Meaning |
|---|---|---|
| Callsign | `call` | The board's own call, the source of every frame it sends. `N0CALL` or `N0CALL-1`. Required. |
| TNC | `tnc` | `kiss`, `kantronics`, `tnc2` or `custom` (above). |
| Init | `init` | Custom only: the lines that put the TNC in KISS. |
| RX pin / TX pin | `rx`, `tx` | UART1's pins, through the MAX3232. -1 is unset; the plugin will not start without both. |
| Baud | `baud` | Serial speed to the TNC, 1200 to 57600. |
| Lines | `lines` | Caller lines kept for radio, 0 to 4, taken from the ten: nodes 10 down. While the plugin runs, telnet and SSH callers never get them. |
| Columns | `cols` | How wide a radio caller's screen is taken to be, 32 to 132. 80 as shipped. |
| Link | `air_*` | A page: window (k, 1 to 7, 4), paclen (32 to 256, 128), TXDELAY (10 ms units, 30), persistence (0 to 255, 63), slot time (10 ms units, 10), full duplex (no). |
| Beacon | `beacon_*` | A page: text and minutes between beacons. 0 minutes is off; anything from 1 to 9 is taken as 10. The first goes when the TNC comes up. Sent as UI to `BEACON`. |
| 3rd party | `third_party` | Whether radio callers may use the chat room, mail, the forums, PAGE and UPLINK, where callers off the air write. Yes as shipped. |

A value outside its range in a hand-edited file is clamped and logged; CONFIG
refuses it.

`HAM` (staff) shows the TNC's state, the frame counts, and each radio line:
the station on it, its link state and node.

## How a radio caller logs in

The station's callsign identifies the caller; nobody types a handle.

- **A call an account carries.** An account carries a callsign in PROFILE or
  USER EDIT (by telnet or SSH: accounts are only made there). It is matched by
  the base call, so `N0CALL-7` finds the account that carries `N0CALL`. An
  account with a call can set an **RF pass**, 8 to 16 characters. The board
  asks for five of its letters by position, all different:
  `Passphrase letters 3 7 1 8 5:`. The caller types those five letters (spaces
  between them are fine, case is not asked about). Wrong, and the same letters
  are asked again; three wrong a call hangs up. An empty line is not an
  answer: a terminal that sends a CR as the link comes up costs nothing.
- **Every question counts as a strike against the handle when it is asked**,
  and a right answer clears them. So hanging up on the question costs what a
  wrong answer does: after five strikes in 15 minutes the handle is locked for
  15 minutes, the same lock (and the same count) as wrong telnet passwords.
- **The account's password never crosses the air**, and neither does the whole
  passphrase in one login. The passphrase is stored readable in users.txt,
  because the board has to check single letters of it, and because it crosses
  the air in the clear anyway: use one you use nowhere else. A backup carries
  it as it is (users.txt is not redacted); staff with USERS see it in USER
  EDIT.
- **An account with a call and no RF pass**, or an account whose handle is the
  call, is told to set them in PROFILE by telnet, and let go.
- **Any other call is a guest** named by the call (`Q0TEST-7`), on the
  board's guest rules, if guests are on and the call is a handle the board
  allows.
- **No staff over radio**, whatever is typed: `BYE <password>` is a plain
  logoff and nothing is compared or counted. Remembered staff access never
  comes back over radio either.

A call is carried by one account at a time, first come first served. Staff
with USERS put a wrong claim right in USER EDIT: setting the call on the right
account names the one that has it, and there an empty Callsign (or a lone `-`,
on plain ASCII) takes it off, passphrase and all.

## What a radio caller gets

Plain ASCII at the Columns setting and 16 rows, CR line ends, no detection
probe. No echo (their own terminal shows what they type and sends a line
whole), no rub-outs, no cursor movement, no bells, no animations: every byte
is air time the channel shares. Short frames are gathered for 150 ms before
they go, so a screen written in pieces is not a frame a piece.

Refused over radio always: `PROFILE` and `PASSWORD` (the profile holds the
private fields and the passphrase), and file transfers. Refused with the
third-party switch off: `CHAT`, `MAIL`, `FORUMS`, `PAGE` and `UPLINK`.

WHO, NODES and DASH show a radio caller's terminal as `Radio` and their call
where an address would be. LAST does the same, and the caller log on the card
marks the call `radio`.

## Things to know

- **AX.25 has no authentication.** Once a radio caller is logged in, anybody
  who sends a SABM from their call resets the link, and the session stays on
  (that is what a SABM on a live link means), so they can type into it. The
  passphrase protects the login, not the session.
- The call a guest arrives with is whatever the station says it is.
- A CONFIG save of the ham page restarts the plugin and drops its radio
  callers.
- Not built yet: the TNC's own terminal mode as a fallback (one connection,
  the TNC doing AX.25), and connecting out.

## Testing it without a radio

`tools/fake_tnc.py` is a KISS TNC on TCP with AX.25 stations on its air,
written from the AX.25 2.0 specification and sharing no code with the board.
It flags every frame of the board's the spec does not allow. On the host,
`BBS_HOST_TNC=127.0.0.1:8001` points the ham plugin at it instead of UART1:

```
python tools/fake_tnc.py --port 8001 --board N0CALL-10 --call N0CALL-7
BBS_HOST_TNC=127.0.0.1:8001 host/bbs_host data 6400
```

`tools/harness.sh --only=ham` runs the tests that use it.
