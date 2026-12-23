<!--
µnleashed BBS: COMMANDS.md

Every command, key, limit and system.cfg setting the BBS understands.

Copyright 2026 - Robert Mech
License: GNU General Public License v3 or later
SPDX-License-Identifier: GPL-3.0-or-later

Documentation for µnleashed BBS, part of the same distribution as the
source. See the LICENSE file for terms.
-->

# µnleashed BBS: command reference

Applies to versions: firmware 1.3.0. This file tracks every command and key the BBS understands, and is updated with each build that changes them. A number in brackets, such as (1.2.1), is the version a thing arrived in.

## Calling in

- Port 6400 as shipped, telnet or raw TCP; `port` in `system.cfg` (`CONFIG network`) moves it from the next restart. `unleashed.local` resolves on the LAN through mDNS, which advertises the port the board is listening on.
- 10 caller nodes. When all ten are busy, the next caller gets the busy line (see below), and anyone beyond that gets `BUSY` and an immediate hangup.
- The terminal type is detected on connect:
  - Telnet clients (PuTTY, SyncTERM) are switched to character mode and detected straight away.
  - Other ANSI terminals are detected automatically within about 2 s.
  - If there is no answer, the BBS shows `HIT DEL OR BACKSPACE`. INST/DEL on a C64 selects PETSCII, and Backspace on a PC selects ASCII.
  - PETSCII callers then answer `40 OR 80 COLUMNS (4/8)?`.
- Once the terminal is known, before any screen, every caller is told how they are connected: `--> This connection is not securely encrypted`, or over SSH `--> This connection is securely encrypted` with "securely encrypted" in bold yellow (Rob's wording, 1.2.1; it was "Connection via Telnet is not secure" from 1.1.1 and "... SSH is Secure." from 1.1.2). Under 47 columns it is `--> Connection not securely encrypted` (37) and `--> Connection securely encrypted`, so it fits a C64. The busy line and the closed sign say it too, and their built-in signs name the board (its name, else its hostname, as `@BOARD@`) rather than the software (1.2.1).
- **SSH, on the S3 boards (1.1.2, a preview).** The same port takes SSH: `ssh -p 6400 <handle>@<board>`. No second port and nothing to switch on. The board tells an SSH client from a telnet one by its first bytes (`SSH-2.0-`, which RFC 4253 has every client send at once) during the connect's 300 ms settle; everything else is telnet exactly as before. An SSH caller takes an ordinary node: it is a way in, not more lines.
  - **The SSH user name is your handle.** An account's handle asks for that account's password (SSH password authentication), checked by the board, and you arrive logged in: no `Enter your handle:` and no `Password:`. Any other name gets in with no password asked and lands at the ordinary handle prompt, where a new caller registers or visits as a guest. On a closed board with accounts, only the account it admits gets in, and every other name gets the same no.
  - Staff rights never come from an account password alone, over SSH as over telnet: `BYE <password>`, or the sysop account's question at login.
  - Three wrong passwords end the connection. Each wrong one counts toward the handle's lockout (5 in 15 minutes lock it for 15 minutes, as at the prompt), and a connection that ends on wrong passwords with no right one counts once toward the address's ban (3 in 15 minutes ban it for 15 minutes, telnet included).
  - The terminal's size comes from the client (the pty request, and a resize later); the character set still comes from the probe, so SyncTERM gets CP437 and OpenSSH or PuTTY UTF-8. An SSH caller is always ANSI: no PETSCII or ASCII question. There is no telnet on an SSH link, so XMODEM and YMODEM bytes cross untouched.
  - **Up to 10 SSH callers at once** from 1.2.2 on every S3 board, which is every caller line: SSH is no longer a narrower door than telnet. It was 8 through 1.2.1. Two things can lower it. `ssh_lines` (`CONFIG network`, below) is the sysop's own figure, 1 to 10, and `0` means the board's. And the board admits fewer when its PSRAM cannot hold another session at the moment one connects (about 48 KB each, with 128 KB kept back), so raising the figure can never run a board out of memory, only have a connection refused. `HARDWARE` and `SYS` show both: `SSH  3 of 10  in use, most 10`, the first number what is on, the second what may be on as things stand, and the note the ceiling. Beyond that the client is told `--> All SSH ports are full` and the connection closes, before any key exchange: OpenSSH prints `Received disconnect from <board> port 6400:12: --> All SSH ports are full`, PuTTY shows it in its error box. A telnet caller is never refused because of SSH.
  - The board's host keys (Ed25519 and ECDSA P-256) are made on it at the first start and kept in userdata (`ssh/`). Staff see their fingerprints in `SYS` and `HARDWARE`, to publish or to check against what a client shows the first time. They are not in the backup zip, so a downloaded backup cannot make another board answer as this one; a factory reset or an erase makes new ones, and a returning caller's client then warns that the key changed.
  - **SSH also has a port of its own, 6422 as shipped** (`ssh_port`, `CONFIG network`, **SSH's own port**; 0 turns it off). There the board speaks first: it sends its SSH identification the moment a client connects, with no terminal detection. It is for a client that waits to hear the server before it says anything, which on the shared port only ever hears the telnet probe and gives up. **It does not make SyncTERM 1.9 or older work**: their SSH library offers only the `aes128-cbc` and `aes256-cbc` ciphers and the board takes only AES-GCM and AES-CTR, so the two have no cipher in common on either port. Use SyncTERM 1.10a or later, or a standard SSH client. OpenSSH (Linux, macOS, Windows), PuTTY and Termius send first and work on either port. The same slots, logins and `--> All SSH ports are full` on both. mDNS advertises it as `_ssh._tcp`. See [CLIENTS.md](CLIENTS.md).
  - With every node, the sysop node and the busy line in use, a caller on the SSH port is told `--> All lines are busy`. When SSH's port is on, the busy line is the first thing the board gives up for sockets: lwIP has 16 in all, and with the second listener the busy line is offered only while the sysop node is free, which keeps two for the backup window and one for announce.
- A line whose far end disappears without hanging up (a C64 switched off, a pulled cable) is dropped within about 90 seconds, staff lines included.

## Logging in

Full guide to accounts: [USERS.md](USERS.md).

- A hint above the first prompt says how to get in: `New? Type a handle to join or visit.` (it follows the `self_register` and `guest` settings).
- `Enter your handle:` is the same for everyone. It accepts letters, digits, space, `-`, `_` and `.`, up to 20 characters. A handle must start with a letter or digit, and `SYSOP` is reserved. Case doesn't matter.
- A handle that isn't accepted rubs out in place, the reason flashes on the same line and rubs out too, and you type again on that line. 40-column screens get a short reason (`Reserved handle`), wider ones the full sentence.
- A known handle asks `Password:`. After Enter the stars spin, rub out and turn into `ACCESS GRANTED` on the same line. A wrong password flashes `ACCESS DENIED` there and clears for another try. 3 wrong passwords hang up the call; 5 for one handle within 15 minutes lock that handle for 15 minutes. ESC goes back to the handle prompt.
- An unknown handle shows `<handle> is new here.` and asks `[R]egister, [G]uest or [N]ew handle?`, offering only what `self_register` and `guest` allow (no `[R]egister` once `max_users` is reached).
  - `R` opens the sign-up form: password twice, name, email, and optional From (town and country), phone and profile.
  - `G` logs in as a guest under that handle (see Guests below).
  - `N`, ESC or Ctrl-C go back to the handle prompt. Other keys are ignored.
- A handle a guest is using right now is refused in place (`That handle is online right now.`).
- With sign-ups and guests both off, an unknown handle is refused in place (`No account. The sysop creates accounts here.`).
- A locked account is refused before the password.
- If nothing is typed at the handle prompt, a warning appears at 30 s, followed by your partial input redrawn. The line hangs up at 60 s.
- After login you see your node, the date and time, your call count and your remaining time. If `screens/motd.*` exists, it plays next.
- Then you land wherever your account's `Start` says: the main prompt, the chat room, or the forums (the message boards). `Start` is `Default` on a new account, which follows the board's `landing` setting. `[H]ELP for commands.` is printed only when the main prompt is where you actually end up, because it is advice about that prompt and nowhere else. A landing this board cannot do falls back to the main prompt without complaint.

### Guests

- Type any handle that has no account, then `G`. On by default; `guest = no` turns it off.
- Guests keep the handle they typed. WHO, LAST, NODES and DASH mark them with `*` (`Visitor*`), and WHO, LAST and NODES explain it with a `* guest` footnote under the list.
- Nothing is saved: no account, no profile, no call count. The call still appears in `LAST`, like every call, marked `*`.
- Nobody else can take a guest's handle while the guest is on. Once they leave, the handle is free again (and anyone may register it).
- 15 minutes per call (`guest_minutes`), with the usual warnings at 5 and 1 minute. No daily limit.
- `PROFILE` and `PASSWORD` don't exist for guests (not in HELP, answered as unknown). `WHOIS` without a handle says `Guests have no account.`
- Everything else works, including `PAGE`.
- Guests can't become staff. `BYE <anything>` from a guest is a plain logoff; the password isn't checked and doesn't count toward a ban.

## Keys

| Key | Where | Effect |
|---|---|---|
| Up / Down arrow (C64: CRSR up/down) | command prompt | recall earlier commands (last 4) |
| Space, Ctrl-C, ESC (C64: SPACE, RUN/STOP, left-arrow) | lists, screens, FX demo | stop the output |
| any other key | animations, screens | skip delays |
| Y, Enter or Space | `[More] Y/n/c` | next page |
| N, Q, ESC or Ctrl-C | `[More] Y/n/c` | stop; inside a subsystem such as FILES this returns you to that subsystem's prompt, not to the main one |
| C | `[More] Y/n/c` | continue without pausing |
| any key | `WHO n`, `NODES n` refresh | stop refreshing, back to the prompt |
| Left / Right, `<` `>` `-` `+`, `1`-`3` | `DASH n` | previous / next page, or that page; Enter redraws now |
| Up / Down, then `K` or `S` | `DASH n` (ANSI and PETSCII) | pick a line, then `KICK` or `SNOOP` it at the prompt |
| Q, ESC, Ctrl-C or Space | `DASH n` | stop refreshing, back to the prompt; other keys are ignored |
| ESC or Ctrl-C | command prompt | clear the line |
| Enter on an unknown command | command prompt | the line rubs out, `Unknown command. Type HELP.` (C64: `?SYNTAX  ERROR`) flashes in its place, then you type again on the same line |
| Up / Down (C64: CRSR) | forms | previous / next field |
| Enter (C64: RETURN) | forms | next field; on `Save` / `Cancel` do that |
| Left / Right | forms | move between `Save` and `Cancel` |
| F1 | forms | save from any field |
| ESC or Ctrl-C (C64: left-arrow, RUN/STOP) | forms | cancel without saving |
| Up / Down, Enter, A, D, Q | `USERS` manager | move, edit, add, delete, quit |

Plain ASCII terminals get forms as one question per line, ending in `Save (Y/n)?`.

Paging pauses at the screen height minus 2 (23 lines on a C64, 22 on an 80x24 terminal). Art screens (`.ans`, `.seq`) are never paged.

## Caller commands

Commands are case-insensitive. The letter in brackets is a shortcut: `W` is the same as `WHO`. Lists (HELP, WHO, LAST, NODES, BANS, DASH) and MEM, TERM and TIME open with a title bar (reverse video on ANSI and PETSCII, a dashed rule on plain ASCII); lists close with a rule.

| Command | Shortcut | What it does |
|---|---|---|
| `HELP` | `H`, `?` | The commands you use most, generated from the command table: only what you may run, 40 columns wide on every terminal, the shortcut letter picked out inside the word. The last line names the other menus. |
| `? chat` | | Chat and messages. |
| `? account` | | Your account, your terminal, your profile. |
| `? staff` | | Staff tools (staff only). |
| `? sysop` | | Sysop tools (sysop only). |
| `? all` | | Every menu in turn, each with its own heading. |
| `MAIL` | | **Goes into your mailbox**, a numbered list with `*` marking what is new: a number reads that message, Enter reads the oldest new one, `W` writes to somebody, `?` the keys, `Q` or ESC leaves. Reading shows a header (`#n of m`, who it is from, when) and the body, then asks `[R]eply  [S]ave  [D]elete`, plus `Enter` for the next new message and `Q` back to the list. Nothing is touched until you answer. **`MAIL handle` opens the message editor** described below, the same one a forum post uses; `MAIL handle your message` still puts a short one on a single line. See [CHAT.md](CHAT.md). |
| `BELL` | | Toggle whether other callers' bells reach you this call: pages, broadcasts, somebody logging in (wherever you are: the prompt, the room, the forums, the file areas, your mailbox) or joining the room, a private line, a ring for the sysop, `@BELL@` in a message. The line itself still arrives; only the bell stops. Your own mistakes still beep. The same setting as `/b` in the room. |
| `CODES` | | The colour and effect codes you can put in a forum post, a mail message or a chat line. Plays `screens/codes` if the board has one, or a short summary if not. |
| `INFO [n]` | `I` | The board's information pages: `INFO` lists them, `INFO n` reads one with `[More]`. Staff with the write level get `INFO n EDIT` and `INFO n CLEAR`. In the room: `/i`, `/in`, `/in-`. |
| `WHO` | `W` | Who is on each node: a marker, handle, terminal, minutes on, idle time (mm:ss). The busy line is never listed, and a hidden sysop or co-sysop looks like a free line to callers. Staff see hidden and lurking sessions, marked `hidden` or `lurking`, and with `NODES` get a Doing column (the last command each caller ran, verb only, never arguments) instead of the terminal. |
| `WHO n` | `W n` | The same list redrawn in place every n seconds (`who_refresh_min`..`who_refresh_max`, default 1..30) until you press a key. The footer shows the idle clock: refreshing is not input, so the idle hangup still counts down. |
| `MEM` | `M` | Heap statistics and session sizing, and the free space on the board's storage and card. The heap figures are read fresh every time. The storage figures are **kept** (1.1.2): measuring them walks the whole partition, which on a board held every caller for as long as 170 ms, so they are measured in the background at boot and at every staff login and shown from what was kept. A kept figure ends in `.`, and one line under them says when they were taken: `Figures ending in . are as of 14:02.` (`Ending in .: as of 14:02.` at 40 columns). A partition the board has just filled in bulk (a restore, `SCREENS INSTALL`) is measured again at the next staff login. `MEM FORCE` (staff) measures now, in the background, with a spinner, then draws MEM; for anybody else it says it is for staff. |
| `TERM` | `T` | Terminal type, size, telnet mode, emulated line speed. |
| `CLS` | `C` | Clear the screen. |
| `FX` | | TTY effects demo. |
| `TIME` | | Date and time, minutes online, minutes left. |
| `LAST` | | The last 50 calls, newest first. |
| `CALLS` | | The caller log bucketed by hour of the day, as a bar chart in two panes of 12 hours (1.2.1: one screen at 40, 80 and 132), with the busiest hour named; the hours are the board's own time. Public: it names no handles and no addresses, and knowing when a board is busy is what tells somebody when to call. |
| `ABOUT` | | What this BBS is, its version and its license. Plays `screens/about.*`, so a sysop can rewrite it. |
| `HARDWARE` | `HW` | What the board runs on (1.1.1), for every caller, guests included: the chip and its revision (`ESP32-D0WDQ6` `rev 1.0`, `ESP32-S3` `rev 0.2`), the CPU clock as it is running now and the number of cores, the flash, the PSRAM (the chip's size, and how much of it is mapped when that is less; `none` without), the board profile and its version with the board's name (`ESPCAM 1.0.1` `AI-Thinker ESP32-CAM`, or `ESP32 (reference)`), and `Capabilities`: what this image has and has running, a card and its size and bus (`32 GB SD card (SPI)`, or `SD slot (SDMMC), empty` on a board with a slot and no card in), a camera and its sensor once the sensor has answered and while a card is in (the camera needs one), the LCD panel, the LED lights once a pin is wired. `SSH` too, on a board where it runs (1.1.2). Staff (co-sysop 2 and up) also see PSRAM free and, from 1.3.0, its lowest since boot (`PSRAM low`: on an S3 that is where lwIP and the Wi-Fi driver allocate), internal heap free and its lowest, and card free (as the board last measured it), and on an SSH board the SSH sessions in use against the cap (`2 of 10`, fewer when PSRAM is short) and both host keys' fingerprints (`Ed25519  SHA256:...`, split over two lines at 40 columns). It never shows the network: address, Wi-Fi and signal stay in `SYS`. Every figure is a register or counter read. At 40 columns a board name that does not fit beside its row goes on the line under it, and the capabilities wrap under their label. |
| `CHAT` | | Join the chat room (the `chat` plugin). Everything you type goes to everyone in the room, tagged DDial style: `#2:Daytona) hi`. The bracket is the rank: `)` a caller, `*` a guest, `>` a co-sysop, `]` the sysop. There is no prompt character: the cursor waits at the start of the line. While you are typing, nothing from the room lands on your screen; the lines wait and print in order when you press Enter. The room buffers 48 lines, and one caller may send 80 lines a minute (`rate =`), with 8 in a burst; going over tells that caller alone, and the room never sees it. A line holds 64 characters, or two fewer than your terminal is wide if that is less, and **from 1.2.2 the room rings your bell once when you reach it** instead of swallowing the key in silence (once a line, not once a keystroke, so a long paste is not a continuous tone; `/b` silences it with the rest). `/s` lists who is there, `/?` lists every room command, `/q` or ESC leaves, and `/q+` leaves and logs off. Private lines, away notes, squelch, kicks, the vote to kick and messages are all in [CHAT.md](CHAT.md). |
| `SERIAL` | | Watch the serial device (the `serial` plugin in bridge mode). `T` takes the keyboard if you are allowed and it is free, ESC leaves. `SERIAL STATUS` prints the port, `SERIAL SET 9600 8N1` changes the line. With the plugin in caller-line mode (1.3.0) there is nothing to watch: `SERIAL` says so, and `SERIAL STATUS` says whether the line is free or which node its caller is on. |
| `WHOIS [handle]` | | An account: name, member since, last call, calls, profile. Email, address and phone only on your own account (or with `USERS`). Laid out like the forms: 9 column labels under a 39 column rule at 40 columns, the longer labels under a 79 column rule at 80 (1.1.0). |
| `PRIVACY` | | What the board knows about you: that telnet is not encrypted, how your password is stored, what the sysop can see, and the one rule that matters. Plays `screens/privacy.*`, so a sysop can rewrite it. The same screen is offered during sign-up. |
| `PROFILE` | | Form to change your name, email, From, phone and profile. Not for guests. While packet radio runs (1.3.0) it also has **Callsign** (your call, as on the air; blank or `-` for none, and one another account carries, or another account's handle, is refused) and, once the account has a call, **RF pass**: 8 to 16 characters, five of which a radio login asks for by position. Stored readable, never your password; see HAM.md. Not over radio. |
| `PASSWORD` over radio | | Refused, as `PROFILE` is: no account password ever crosses the air (1.3.0). |
| `PASSWORD` | | Form: current password, then the new one twice. Not for guests. |
| `SNAPSHOT [n\|name]` | | Boards with a camera, built in or a satellite on the link (1.2.0: one verb for every camera, and no `SNAPSHOT` at all on a board with none). Bare, it uses CONFIG photos' Default, else the built-in camera, else the first that is up; `SNAPSHOT 2` or `SNAPSHOT garden` picks one as `CAMERA` and `SATS` number and name them: the built-in camera is 1, and a satellite keeps the number CONFIG sats gives it (auto: the lowest free), so a number never moves when another satellite is paired or forgotten. A camera sat says what it is doing, by its number (1.2.0-link.18): `--> Contacting camera sat #2...` with a spinner; busy with other boards' pictures, `--> Camera sat #2 is busy, 2 ahead of you...` while the board asks again, and with another caller's picture on the air here, the same line while you wait your turn (any key leaves the line); a failure is one line, `--> Camera sat #2 didn't answer.` (or `took too long.`, `'s picture came damaged.`, `'s camera gave no picture.`, `is full, try again soon.`). At 40 columns they say `Sat #2`. Each sat keeps a log on the card, `camsat-<n>-errors.log` in the Logs area. Your limits below are one count across every camera. Takes a photo; refused with no SD card in, before the clock is set, over your limit (10 an hour, 20 a day, rolling; the sysop is exempt), or while the card is under its space floor. As shipped only staff may actually take one (the Snap setting); anyone else is told it isn't open to them. Offers `Download it now? [Y]es [X]modem [N]o` afterwards when you may download from Photos and nothing else is transferring. Hidden alias `SNAP`. One photo at a time on the whole board (1.1.2): while the built-in camera is taking one, anybody else is told `--> Camera in use by node 3, try again in a minute` (`by the board` for a timed one), wrapped at a word on 40 columns. Settings, naming and retention: see `camera` under Plugins below. |
| `PAGE n message` | | Send a one-line message to node n: a bell, a flashing ` PAGE ` tag that rubs out, then the message. It reaches them wherever they are (see "Notices" below). |
| `OPERATOR [reason]` | `O` | Ring for the sysop. Without a reason it asks `What do you need the sysop for?`, and nothing typed sends nothing. If the sysop can be asked, you see `Ringing the sysop` and a spinner for up to 45 seconds, and any key stops it; if they answer you are both put in the chat room, and what you type goes to the sysop only. Otherwise what you wrote is saved as a note for them. One ring every 3 minutes, three a call, one at a time on the whole board. See "Ringing for the sysop" below. |
| `DND` | | Toggle do-not-disturb: pages to you are refused. |
| `BAUD n` | | Emulate 300, 1200, 2400, 9600 or 19200 bps. `BAUD OFF` for full speed. |
| `G` | | Log off after a `Log off (Y/N)?` confirm. |
| `BYE` | | Log off now. `OFF`, `LOGOFF` and `QUIT` do the same. |

A marker sits between the node number and the handle in WHO, NODES, LAST, DASH and the user manager, with a key line under the list (not on DASH, which has no row to spare and shows the same markers as the lists that do):

```
1 NormalUser
2*GuestUser
3>CoSysop
4]Sysop
---------------------------------------
*GUEST  >CO-SYSOP  ]SYSOP
```

The marker follows the account, so staff are marked even before they type `BYE <password>` on this call. Guests are always `*`.

Other nodes see `*** handle is on node n` and `*** handle left node n` when callers come and go. An arrival rings a bell for everyone who gets it, unless they have `BELL` off.

### Notices

Pages, broadcasts, `SHUTDOWN`'s countdown, "You have mail", arrivals and departures, and a ring for the sysop reach a caller wherever they are (1.1.0):

- **At the main prompt**, the prompt and whatever was typed on it are lifted, the notice goes where they were, and they come back underneath.
- **In the chat room, the forums, the file areas, the mailbox, or writing an information page**, the input line is lifted the same way, and whatever was being asked is asked again underneath with what had been typed. In the room that is the `[>n]` marker and the half-typed line.
- **In a form** (sign-up, `PROFILE`, `PASSWORD`, `USER ADD`/`EDIT`, `CONFIG`) or at `[More]`, `Log off (Y/N)?` or the handle and password prompts, only a broadcast gets through, on the form's status line or above the question, because that is how `SHUTDOWN` warns. A ring for the sysop reaches a sysop in a form or the user manager on the status line too. Everything else waits, in order, until there is room to read it.
- **Never during a file transfer**: the line is binary then. The notices wait for the transfer to end.

A plugin that owns a session gets notices only if it offers the `liftInput` and `restoreInput` hooks (see PLUGINS.md); one that does not keeps the old behaviour and they wait for the prompt. The serial bridge is one.

### Ringing for the sysop

`OPERATOR` (`O`) at the prompt and `/o` in the chat room. "Ring" is the word throughout, so it is never confused with `PAGE`, which is caller to caller.

**The caller.** `O can't upload to Drop Box` rings at once; a bare `O` asks `What do you need the sysop for?` first, and Enter on nothing, or ESC, answers `Nothing sent.` A reason is up to 60 characters. What happens next:

| What happened | The caller is told |
|---|---|
| The sysop answers | `The sysop answered. You're in the chat room, and what you type goes to the sysop only. /q leaves.` Both are in the room in a private conversation (`/p n*`) already aimed at each other: `[>S]` on the caller's input line, `[>3]` on the sysop's, and the room's other lines wait until it ends (1.1.1). `/p*` ends it and says how many went by; `/q` leaves the room. |
| The sysop declines | `The sysop can't talk right now. What you wrote is saved for them.` |
| The sysop is on and has pages off (DND) | `The sysop is away. What you wrote is saved for them.`, at once |
| No sysop is on, or the sysop is hidden (`HIDE`) or lurking | `The sysop isn't available. What you wrote is saved for them.`, at once |
| 45 seconds pass | `No answer. What you wrote is saved for the sysop.` |
| The caller presses a key | `You stopped ringing. What you wrote is saved for the sysop.` |

A hidden or lurking sysop is never rung and gets exactly the answer, and the speed, of a sysop who is not on, so `OPERATOR` cannot be used to find out whether somebody is hiding.

Limits, each refused in place of the question: `Three rings is the most for one call.`, `Already rung. Try again in n minutes.` (one ring every 3 minutes, counted from when the last one started), and `One ring at a time. Try in a minute.` (one ring on the whole board at once). A ring that reaches nobody still counts. Guests may ring; the sysop sees `(3, guest)`.

**The sysop.** Any session with the sysop level can be rung: the sysop node, or a second sysop session on a caller line. A session at the prompt or in a subsystem is preferred to one sitting in a refreshing `DASH` or `WHO n`. Where the sysop is decides how the ring looks:

- At the prompt, in the forums, the file areas, the mailbox or the page editor: a bell, a flashing ` RING ` tag, `quantumrob (3) is ringing: can't upload to Drop Box`, then `[A]nswer [D]ecline [X] Away [Q] Later:`. `A` answers. `D` declines. `X` turns DND on (the sysop is away, and rings are saved as notes) and declines. `Q`, or any other key, leaves it ringing: `Still ringing. O answers while it does.` Keys typed while the notice was still being drawn are not taken as an answer. Answering from inside the forums, the file areas or the page editor leaves it: a post or page being written there is not kept.
- In the chat room: `--> quantumrob (3) is ringing: ...` and `--> /o answers, /o- declines.`, and no question, because the keys there are the room's.
- In a form: `RING quantumrob (3). ESC, then O.` on the status line, or `RING from node 3. ESC, then O.` when the handle does not fit.
- A bare `O` at the prompt asks the question again while the ring is still going. With no ring it shows any notes rings have left (below), the same way as at login; with none it says `Nobody is ringing.` and, while mail is on, `Missed rings go to MAIL.`
- If the caller stops or the ring runs out: `quantumrob (3) stopped ringing. It is in MAIL.`; if they hang up: `quantumrob (3) hung up. It is in MAIL.` (`Their note is saved.` instead when it became a note). Said in place of the question if it is still up.

**Missed rings go to MAIL (1.1.0).** A ring nobody answered (no answer, declined, away, the sysop not available, the caller stopping or hanging up) becomes a MAIL message to the sysop's account: the one `CONFIG board` names as **Sysop** (`sysop_handle`, below), or, while that is unset or names an account that is gone, the last account to elevate to sysop. One account, not every account the sysop password has ever marked: marks are never taken off, and each copy would take one of the board's 64 mail slots. It comes from the caller's handle, a guest's marked `*` (`Visitor*`) and said to be a guest in the text, since a guest has no account to reply to. Its first line is `Ring:` and the reason, the second where it rang from and when: `Rang from node 3 at 22:14.` So the sysop's `You have mail.`, `DASH`'s waiting row and the display panel's letter icon all count missed rings without knowing rings exist. It is ordinary mail and follows MAIL's rules: the sysop's box, when full, refuses it (3 messages without a card, 12 with one), and the sysop is told `You have mail.` if they are on. An answered ring leaves nothing. The rate limits and one ring at a time are unchanged.

**Notes, the fallback.** A missed ring that MAIL cannot take leaves a note instead, so a ring is never lost: when the board has no sysop account yet (none named in `CONFIG board` and nobody has typed `BYE <password>`), when mail is switched off (`mail_slots = 0`), or when the sysop's box is full. Notes are kept in `rings.txt` on the user data partition, so a restart does not lose them. The newest 8 are kept. They are shown to the sysop at the next elevation, at login to the sysop's account, or at a bare `O`, and then cleared. `DASH` says how many are waiting:

```
2 rings while you were off:
22 Sep 22:14 quantumrob (3): can't
upload to Drop Box
Shown once. They are cleared now.
```

`Only the last 8 are kept.` appears above the last line when more than 8 rang.

## Codes in messages

A forum post, a mail message and a chat line can all carry `@-codes`: colour, a few effects, and a few fill-ins. `CODES` at the prompt (or `/codes` in the room) shows the list. Up to 8 codes act in one message; past that, and anything not on the list, prints as typed, so `me@example.com` stays a plain email address.

| Code | Does |
|---|---|
| `@RED@ @YELLOW@ @LTGREEN@ ...` | switch colour (the C64 palette, no black) |
| `@N@` | back to normal |
| `@BLINK:text@` `@SCRAMBLE:text@` `@TYPE:text@` `@OOPS:text@` | flash it, scramble it in, type it, or type it and rub it out, up to 40 characters |
| `@SPIN@` `@DOTS@` `@NOISE@` `@RULE@` | a spinner, three dots, a burst of line noise, a rule to the edge |
| `@BELL@` | rings once a message, only if the reader has `BELL` on |
| `@BOARD@` `@DATE@` `@TIME@` | this board's name, today's date, the time |
| `@@` | a literal `@` |

Deliberately left out: `@CLS@`, `@DELAY@` and `@BAUD@`, which reach into somebody else's screen or timing, and `@USER@`, which would let a message greet its reader by name and make "sysop here, your password expired" easy to write. Screens (see below) keep all of those; they are the sysop's words, not a caller's.

## Timeouts and limits

| Limit | Default | Behavior |
|---|---|---|
| Handle prompt idle | 30 s / 60 s | warning, then hangup |
| Sign-up form idle | 2 min / 3 min | warning on the form's status line, then hangup |
| Shell idle | 20 min (`idle_minutes`) | warning 1 minute before, then hangup |
| Per call | 60 min (`call_minutes`) | warnings at 5 and 1 minute left, then hangup |
| Per day | 480 min (`day_minutes`) | counted per account, saved at each logoff; checked at login |
| Guest call | 15 min (`guest_minutes`) | warnings at 5 and 1 minute left, then hangup; no daily limit |

Staff holding `NOLIMITS` (the sysop always does) are exempt from idle and time limits.

The call warnings reach a caller wherever they are (1.1.2). At a prompt they read `5 minutes left.`; inside the chat room, the forums, the file areas or the mailbox they come in the board's own voice with the bell, `--> 5 minutes left on this call`, the way a page does; at a screen's `Press SPACE to continue` the line goes under it and the question again. A form shows them on its status line. Inside a plugin a caller is never idle (watching is not idling), so the idle warning has nowhere else to go.

## Busy line

When all 10 nodes are in use:

1. The caller is detected like anyone else and shown `screens/busy.*`.
2. `Disconnecting in 10` counts down, then the line hangs up.
3. Pressing a key during the countdown opens a handle prompt (no account password, no sign-up). The only command that works from there is `BYE <sysop password>`, which must come within 60 s. Anything else, co-sysop passwords included, logs off.

## Staff: sysop and co-sysops

### Levels

| Level | Password key | Where it lives | Permissions |
|---|---|---|---|
| Sysop | `sysop_password` | hidden sysop node `[S] Sysop:`, frees its caller node | always all |
| Co-sysop 1 | `cosysop1_password` | stays on its caller node | `CO1` column of `[access]` |
| Co-sysop 2 | `cosysop2_password` | stays on its caller node | `CO2` column of `[access]` |

There is one sysop node. A caller on the board's own network who enters the sysop password while it is in use gets full sysop rights in place on their own caller node instead, the same way a co-sysop does, and stays visible in WHO; from outside the local network, a second sysop login is a plain logoff. Any number of callers can hold co-sysop levels at once.

Entering a staff password also marks that caller's account with the rank, which is what the `>` and `]` markers in the lists come from. The mark stays until staff change it in `USER EDIT`. Guests and the busy line have no account, so nothing is marked.

### Getting in

Log in with your account as usual, then type `BYE <password>` at the command prompt. Staff access is separate from accounts on purpose: guessing an account password never grants staff rights.

- Everything after `BYE ` is echoed as `*`, and the line is never stored in history or logs.
- The sysop password moves you to the sysop node. This also works from the busy line, so the sysop can get in when every node is full.
- A co-sysop password grants that level in place. The busy line has no node to keep, so a co-sysop password there is a plain logoff.
- Wrong staff passwords are counted per address: three inside 15 minutes ban that address for 15 minutes. **The count cannot be switched off by filling the ban table (1.3.0).** When all eight ban slots are busy (running bans, or addresses still inside their 15-minute window), a wrong staff password from an address with no slot counts board-wide instead, and three of those **hold every staff password from outside the board's own network for 15 minutes**: during the hold the password is not even compared, so the right one fails too, and the caller is told `Remote staff access held for 12 min.` Callers still connect, log in and use the board; the board's own network still elevates; nothing is lifted. Somebody attacking the board can renew the hold, but cannot raise their guess rate. A wrong staff password from the board's own network with the table full is not counted, and the call is ended. `BANS` and `SYS` say when the hold is on.
- Only a raise in level counts. Entering the same or a lower level's password is a plain logoff.
- A wrong password is an ordinary logoff. 3 wrong passwords from one IP within 15 minutes ban that IP for 15 minutes; banned connections are dropped silently.
- Guests can't elevate: from a guest, `BYE <password>` is a plain logoff whatever the password. Staff log in with their account first.
- An empty password in `system.cfg` disables that level.
- **The sysop's own account** (1.1.0) is asked for the sysop password as it logs in: `Sysop password:`, and Enter (RETURN on a Commodore) or ESC skips it. The account is the one `CONFIG board` names as **Sysop**, or the last account to elevate to sysop while that is unset. It is BYE's own check: the published default only from the board's own network, and a wrong password counted toward the same IP ban. One try: a wrong one says so and the login carries on; the right one moves the caller to the sysop node. A line already typed when the question appears is taken as the answer (1.2.1), which is how SyncTERM's autologin (Alt+L sends the handle, the password and the entry's system password in one burst) reaches the sysop node without a keypress. A held line that is wrong is a skip, said as nothing and never counted toward the ban, because it may be a command typed straight after the password; only a line typed after the question counts. One held answer an address a ban window (15 minutes): past that, held keys are dropped as before 1.2.1 and the question waits for a typed answer, so a burst is no way round the ban. In practice a wrong stored system password is ignored once; within 15 minutes the question then waits for you to type it. Line endings held on their own (a double Enter, a client's CR LF, an entry with no system password) are not an answer: the question waits. Not asked while the board is on the published default (the setup offer below asks instead), or from outside the board's network while the sysop node is taken. The account password alone never makes anybody staff: account passwords cross telnet in the clear on every login.
- **A new board** has no `sysop_password` line, so the published default `unleashed` stands in (a line that spells `unleashed` out counts as no line, 1.1.0), and only from the board's own network. A caller on that network who logs in or signs up is asked for it right away and walked through `CONFIG staff` and a short tour; nobody needs to know about `BYE`. ESC (the left arrow on a Commodore) skips the question. `CONFIG staff` will not accept `unleashed` as a chosen password, and the directory listing waits until a real one is set. See README.md, "First boot".

### Staff commands

All caller commands still work. Node arguments are `1`-`10`, `S` or `0` (sysop node) and `B` or `11` (busy line): **from 1.2.2 every line answers to the number it carries**, so the number you read in WHO is the number you type, which is what DDial and GTalk both did (each numbered its console 0). `12` and anything higher is still not a line. It applies wherever a node is an argument, so `PAGE`, `TIME`, `KICK` and `SNOOP` all take it. A command that isn't granted answers like an unknown command, and HELP lists only the commands you hold.

| Command | Permission | What it does |
|---|---|---|
| `DASH` | `DASH` | The dashboard's first page, once. A row for every line in node order, 1 to 10, then `S` and `B`: handle, what each caller is doing (last command, or connect / login / sign-up), idle, minutes left, address and terminal. Then what is waiting on you (ring notes, uploads to approve, your unread mail, a backup upload waiting for its Y), two rows of vitals (uptime, heap free and lowest, stack least, loop average and worst, slow passes; Wi-Fi signal, channel and whether the radio is awake, free data space, free card space, the directory listing, the backup window), headed by a rule that says when the kept figures were measured (`-- ending in . as of 14:02 ---` at 40 columns, `-- figures ending in . as of 14:02, MEM FORCE measures now ---` at 80; a plain rule until the first measure), and as many of the last calls as the screen has room for, under a count of today's. At 40 columns the same first page, with the address and terminal on page 2. A figure worth worrying about is red: heap under the reserve, stack under 1 KB, the radio asleep, the listing held, a slow pass since the last frame. |
| `DASH ALL` | `DASH` | Every page in turn as one paged list: page 2 at 80 columns is each plugin's own line, the bans and the last 5 calls with addresses; at 40, page 2 is where each line is calling from and the plugins, page 3 the last calls with addresses and the bans. How a plain terminal sees the whole dashboard at once. |
| `DASH n` | `DASH` | The dashboard redrawn every n seconds (same limits as `WHO n`), each page exactly the height of the screen so it never scrolls. `<` `>` (or Left/Right, `-` `+`) turn pages, `1`-`3` go to one, Enter redraws now, Q, ESC, Ctrl-C or Space stop, and any other key is ignored. On ANSI and PETSCII, Up and Down pick a line (a reverse-video bar), `K` kicks it and `S` snoops it, through `KICK` and `SNOOP` and their own permission and rank rules; on a line somebody new has taken since the frame was drawn, either key redraws it instead. Plain ASCII picks pages by number and has no pick. At 132 columns it is one page, with the board's figures beside the lines, and the free data space's note says when the kept figures were measured. The frame opens no file: every figure is a count the board keeps, the free data and card space are the kept figures (see `MEM`) and end in `.`, and the day's calls and the last five are kept in memory by the caller log. |
| `NODES` | `NODES` | Every line, the sysop and busy lines included, drawn exactly as the dashboard's node rows: handle, what each is doing, idle, minutes left, address and the whole terminal name at 80 columns; handle, address and a five-letter terminal at 40. `NODES n` redraws every n seconds until you press a key, the same bounds as `WHO n`. |
| `KICK n [message]` | `KICK` | Disconnect node n. The caller sees `Disconnected by sysop: message`, and you are told who it was. The console names who kicked whom. |
| `BROADCAST message` | `BROADCAST` | Send `*** Sysop: message` to every logged-in node, announced like a page with a bell and a flashing ` SYSOP ` tag. Delivered wherever each caller is, the way a page is, and also on the status line of a form (`Sysop: message`, cut to 38 columns), so nobody misses one by being in the middle of `PROFILE`. See "Notices". |
| `SNOOP n` | `SNOOP` | Mirror node n's output to your screen. `Q`, ESC or Ctrl-C stops. Both terminals must be the same type, and only one watcher per node. |
| `TIME n +m` / `TIME n -m` | `TIME` | Add or remove minutes for node n. `TIME n off` (also `-1`, `none`, `unlimited`, `nolimit`) takes that node off the clock entirely, no idle hangup either, until it hangs up; `TIME off` with no node does the same for your own line. Otherwise the caller's time warnings re-arm. |
| `SHOW` | `HIDE` | List yourself in WHO (pages on). Everybody else gets exactly the line a login posts, `*** Rob is on node S` (1.3.0), and the chat room its `joined` line. |
| `HIDE` | `HIDE` | Remove yourself from WHO. The sysop and co-sysops both start visible; `LURK` is how you go invisible. Going invisible reads as hanging up (1.3.0): everybody else gets exactly the line a logoff posts (`*** Rob logged off` from the sysop node, `*** Cora left node 3` from a caller's), and the chat room its `logged off` line, and only when you were visible: HIDE while hidden says nothing. A hidden sysop in the room still sees every line, comes and goes without a notice, and is left out of `/s` and its count. A visible sysop hanging up now posts the same leave line, so the two read the same. `LAST`, `CALLS` and `WHOIS` count the call as ended when you hide, `PAGE` and the room's `/p` answer as they do for an empty line, and `SHOW` starts a new call. Staff see the hidden part in `LAST` as a row of its own, marked `hidden`. |
| `LURK` | `HIDE` | Toggle lurking: hidden from WHO and pages refused. Going in reads as hanging up, as HIDE does (1.3.0). |
| `BANS` | `BANS` | Active IP bans and minutes remaining. The board holds eight at once; while all eight are running the title reads **`Bans - table full`** (and **`Bans - table full, staff held`** while remote staff access is held, 1.3.0; see Getting in), and the next address to earn a ban does not get one (from 1.2.2 it is refused rather than taking a live ban's place, so no existing ban is ever lifted to make room). `UNBAN` frees a slot. |
| `PLUGINS` | any staff | Every plugin compiled in: version, whether it is running, and why not. Also free disk space (the kept figure, see `MEM`) and the reserve. |
| `SYS` | any staff | The whole board on one screen, in groups: network (SSID, signal in dBm with a word for what it means, channel, address, port, and what the router forwards: `Port map`), memory (internal heap free, the lowest it has been, the biggest block, session size), storage (used, free, what is held back for the board), load (uptime, why the board last restarted, clock, whether the board is in silent mode and why, scheduler work per pass in microseconds, worst pass **and which phase of the loop it happened in**, how many passes have run over 50 ms since boot, passes since boot) and traffic (nodes busy and the peak, calls answered since boot, records in the caller log, plugins running, active IP bans, and from 1.3.0 what the network stack itself holds: **`Sockets`** open of the 16 lwIP has, with the peak and, in yellow, any the board cannot account for (`2 not board's`: open in every reading for half a minute and held by no listener, caller, SSH link, backup window or router exchange, which is a leaked socket); **`TCP`** connections up, and at 80 columns opening, closing, in time-wait, the peak and any retransmitting; **`Rx held`**, received packets lwIP is keeping for somebody (out of order, refused, or waiting in a socket nobody has read), yellow at half the Wi-Fi driver's receive buffers and red at three quarters, because past that the radio drops what arrives, a ping included. Those three are read from lwIP's own lists on lwIP's own thread every 2 s and never wait (`-` and `not read yet` until the first reading; if lwIP's thread stops answering, `Sockets` turns yellow with how old its figures are, `as of 14 s ago`, and the console says so once); `all the board's` appears only once a whole half minute has been judged. The console logs a `net:` line when the count of sockets nobody holds changes, and a `net: most yet ...` line with every figure at most once a minute when connections or held packets reach a new peak, so a serial capture over hours shows whether anything is building up. On the host build only `Sockets` is real. The heap figure is internal RAM: on an S3 with PSRAM the network stack lives in PSRAM and is not in it, which is what `Rx held` and HARDWARE's `PSRAM low` are for), then hardware (1.1.1): `HARDWARE`'s rows, drawn by the same code, without the heap rows memory already has. The storage figures are kept, as `MEM`'s are, marked `.` with the line saying when; `SYS FORCE` measures them first, with a spinner. Load also shows the background runner (1.1.2): the least its stack has had free, out of what it has, and the longest job it has run and what it was. Any staff level can run it, though it is grouped with the sysop tools below. |
| `SATS [n]` | everybody the cameras' levels allow | The camera satellites (1.2.0), for callers: each one's number for SNAPSHOT (`*` the default), name, type, whether it is awake, asleep or not answering, and its last picture. Nothing of the radio, the keys, the other boards or the firmware. Staff see a summary with the channel, signal, rate, the boards sharing it and its uptime (the MAC and the key's fingerprint at 132 columns), and `SATS n` one satellite in full: status, signal both ways, channel, rate, MAC, frames, losses, sensor, schedule, pictures, the key's fingerprint, the owner and the other boards. The MAC, the fingerprint and the other boards' names need the NODES permission as well. No shortcut. **SATS against LINK:** SATS is what the satellites are doing, for anybody; LINK is the sysop's radio and pairing tool. |
| `CAMERA [n\|name] ...` | any staff | Boards with a camera (1.2.0: every camera, built in or a satellite). With one camera, `CAMERA` is that camera's own view, as below, and `CAMERA SET` still reaches it. With more, `CAMERA` lists them numbered (a `*` marks SNAPSHOT's default, then up, busy or down and a short status) and `CAMERA n ...` is camera n's own view and commands. The built-in camera's view: what is stored (callers' photos and timed ones counted separately, with their card space), the card's free space against its floor, the last photo taken and who took it, and (for anybody but the sysop) your own limits used this hour and today. `CAMERA SET key value` (sysop only) changes a camera setting live, written to `system.cfg`, the same keys as `CONFIG camera`, except the flash pin and the flash's pin mode, which are set in `CONFIG camera` because it checks what else holds the pin (1.3.0). A yes or no setting takes only a yes or a no. Hidden alias `CAM`. |
| `FILES` / `F` | all | **Goes into the file area**, the way `CHAT` goes into the room, rather than printing a list and returning. A screen plays on the way in if the board has `screens/files`, then the areas appear as a numbered menu laid out in as many columns as the terminal has room for. A digit opens an area (`0` is ten), `Q` goes back one level and `Q` again leaves. An area numbered past 10 (the sysop's Backups, and on a camera board Photos and Timelapse too) is its digits and Enter (1.2.1): a digit that could start a longer number the caller can open (1, with Photos at 12) waits for the rest and Enter, and one that cannot opens its area at once, so a caller with areas 1 to 8 never presses Enter. `#`, the number and Enter (1.1.0) and the cursor keys still work. `FILES n` enters and opens that area in one go. Only on a board with a card: the plugin does not start without one, so on a cardless board the command does not exist rather than offering an empty file area. |
| `FORUMS` | all | **Goes into the message boards**, the way `FILES` and `CHAT` go into theirs. Three levels: topic areas the sysop sets up (`CONFIG forums`), subjects that callers start inside them, and the messages in each subject. A screen plays on the way in if the board has `screens/forums`. Only on a board with a card, the same as `FILES`: the plugin does not start without one, so on a cardless board the command does not exist rather than offering empty boards. `FORUMS SCAN` needs the forums plugin's admin level (`co1` by default) and prints what the board thinks is on the card. |
| `SD` | sysop | SD card status: type, mount point, free space (kept, see `MEM`), and where screens are coming from. With no card it says which pins it tried, because "no card found" without them sends you to re-seat a card that was never the problem. |
| `SD MOUNT` | sysop | Mount the card without rebooting. **Pauses the whole board** for a few hundred milliseconds while it negotiates over SPI, which is why it is typed rather than retried on a timer. Says `Mounted: SDHC, a 30,436 MB card.`: the card's size, from its own register. How much of it is free is measured in the background afterwards (1.1.2), since counting a FAT card's free space reads its whole allocation table. |
| `SD UNMOUNT` | sysop | Flush and release, so the card can be pulled safely. Screens fall back to the stock set. The card stays out until `SD MOUNT`, a change of its pins in `CONFIG sd`, or a restart: a `CONFIG` save does not put it back (1.1.0). Refused while the board is working on the card in the background (`The board is using the card. Try again in a moment.`, or the camera's own words while a photo is being taken). |
| `UNBAN a.b.c.d` | `UNBAN` | Lift a ban. |
| `PORTMAP` | sysop | What the board asked your router to forward and what came of it (1.2.2, `port_map`). Which protocol answered (PCP, NAT-PMP, UPnP or none), your router's own outside address and whether that address is on the internet at all, the outside port each of the telnet and SSH ports got, how long the lease has left (or `none`, on a UPnP router that will only make a mapping that never expires), and after a lapse the port the router last granted, in yellow with `last granted; announce keeps it` (1.3.0), when it was last asked, and how many asks have got nowhere. Then the reason in a sentence, and what to do about it. A router that answered nothing may have the feature off, may have it on but not yet told which of its own connections is the outside one (which some prosumer routers want and which looks from the board exactly like absence), or may not have it at all; `PORTMAP` names all three because they want three different evenings. It says **mapped**, never **reachable**: the router granting a mapping proves it did as it was asked, and whether a packet from outside arrives needs somebody outside to try. The one-line version is on `SYS` and on `CONFIG network`. |
| `PORTMAP NOW` | sysop | Ask your router again now, rather than waiting out the hour, for every port it forwards and for your router's own outside address. What to press after switching UPnP or NAT-PMP on in the router's menu. On a UPnP router it reads the router's description again too, since that is what a changed menu moves. |
| `SCREENS` | any staff | Every screen by name, one row each: the size of each of `.ans`, `.asc` and `.seq`, and where callers get that copy from. At 80 columns that reads `flash`, `card, seeded` (the stock copy the board put on the card) or `card, own` (one the sysop edited or imported); at 40 it is `F`, `C` or `O`, with the key under the list. Read from the folders when asked, in the background with a spinner (1.1.2), and kept for a few seconds so `SCREENS` again, or `SCREENS INSTALL` straight after, does not read them twice. |
| `SCREENS VIEW name[.ext] [FLASH]` | any staff | Plays one screen. With no extension, the one your terminal would get; with one, exactly that file, if your terminal can show it (`.asc` anywhere, `.ans` on ANSI, `.seq` on PETSCII; otherwise it says which kind the file is and which your terminal is). `FLASH` plays the stock copy even where the card overrides it. A name is a screen's name only: no paths. |
| `SCREENS INSTALL [STOCK]` | sysop | Copies your own screens from the card into flash, so they play with the card out (1.1.1). Your own means every screen in the card's `screens` folder that is not the board's seeded stock copy and not already in flash byte for byte; a card's `CLOSED.ASC` goes in as `closed.asc`. The whole set is checked first, the way a restore checks a zip: a name that is not a screen's, an empty file, one over 64 KB, more than 64 of them or more than 256 KB, or more than the screens partition has room for, and nothing is installed: `Not enough room in flash: 96 KB needed, 52 KB free.` Then each goes in whole or not at all, a step at a time with a spinner, anybody reading a flash screen let go of it first. The stock copy each replaces is kept in flash in `screens/.stock`, and the card's manifest marks the installed ones as yours so a new firmware's stock screens never replace them on the card. `Installed 2 screens in flash. They play from flash with the card out. SCREENS INSTALL STOCK undoes it.` `SCREENS INSTALL STOCK` puts the stock set back from `.stock` and removes screens flash never had: `Stock screens back: 1 put back, 1 removed.` A firmware update does the same, since it rewrites the screens partition. Neither runs beside a backup or a restore. |
| `USERS` | `USERS` | User manager: cursor list of accounts with edit, add and retire (ANSI, PETSCII; `D` retires, as `USER DEL` does). A paged list on plain ASCII. |
| `USER ADD` | `USERS` | Add-account form: handle, password, fields, Level, Locked. |
| `USER EDIT handle` | `USERS` | Edit-account form. Empty `New pass` (`New password` at 80 columns) keeps the password. Renames follow callers who are online. |
| `USER DEL handle` | `USERS` | **Retires** the account after `Retire handle? (y/N)`. They cannot log in and the handle stays reserved for ever, so nothing they left behind is orphaned and nobody else can register that name. Not your own account. |
| `DROP` | any staff | Co-sysop: give up staff access. Sysop: leave the sysop node for a free caller node. Time limits apply again from now. |

Staff may only add, edit, lock, rename or delete accounts at their own rank or below, and the `Level` field only offers their own rank and below. So a co-sysop cannot touch the sysop's account, and nobody can promote themselves. `Space` steps the `Level` field through the choices, or press the first letter (`u`, `2`, `1`, `s`).

Rank rules:
- `KICK` and `SNOOP` only work on callers and lower levels. Co-sysop 1 can act on co-sysop 2; nobody can act on the sysop.
- A hidden co-sysop shows as a free line in WHO to ordinary callers. Staff running `NODES` see every session regardless of rank; a hidden one is dimmed, not masked.
- Any staff level sees sysop-node calls in `LAST`. `NODES` permission also shows caller IPs there on wide screens.

### Writing a message

**One editor, everywhere.** A forum post, a reply and a mail message are all
written the same way, so learning it once is enough. The feedback system will
use it too when it is built. The only thing that does not is a line of chat,
which is one line by nature.

The screen clears, a header says what is being written and who it is for, and
then you type. Lines are entered one at a time.

| Key | What it does |
|---|---|
| Enter | Finishes the line and starts the next one. A blank line is a blank line: it separates paragraphs and does not end the message. |
| `/s` | On a line of its own, sends it. **This is the one to remember**: it works on every keyboard, including a C64. |
| ~~Ctrl-D, Ctrl-Z~~ | **Gone.** They were offered and never reached the board: SyncTERM eats Ctrl-D, and a C64's Ctrl combinations are not a PC's. A key the board advertises and does not answer to is worse than no shortcut, because the caller assumes the board has frozen. `/s` works on every keyboard. |
| `/a` | On a line of its own, throws the message away. ESC does the same. |
| Backspace on an empty line | **Takes the previous line back for editing**, with the cursor at its end. Repeat it to walk back through the whole message, down to nothing. |

**Long lines wrap as you type.** Fill a line and the board breaks it at the
last space and carries the unfinished word down to the next one, rather than
refusing further keystrokes. A word longer than the whole line is left whole,
because there is nowhere to break it.

A forum post holds 32 lines and 1,536 characters; a mail message holds 16
lines and 512 characters, which is what the mail record has room for. The line counter on the left says where you are.

**Inside `FORUMS`, keys rather than commands**, the same as the file areas.

| Key | What it does |
|---|---|
| Enter, Space | The next message you have not read, wherever it is. From the forum list it walks *into* the first forum with something new, so a caller who only ever presses Enter never has to navigate at all. Inside a subject it reads that conversation in order and then rolls on to the rest of the forum rather than dead-ending. |
| a number, then Enter | On the forum list, opens that forum. Anywhere else, opens that subject and starts reading it. **A subject's number is the ID of the message that started it**, so the number in the list is the number the message shows when it opens, and it never changes. The number is typed on the prompt line; Backspace to nothing or ESC abandons it. |
| `P` | Post a new subject here. Asks for the subject, then the message. |
| `D` | **Remove the message on screen**, for callers holding the forum's `mod` level (the sysop by default). Asks `Remove message #N? (y/N)` first and only `y` removes it. The message disappears from the lists and from every caller's unread count; it is not erased from the card, and the removal is written to the log with who did it. It is offered under a message as `[D]elete` (`[D]el` on a narrow screen) only to callers who may. |
| `R` | Reply to the message on screen. No subject is asked for: a reply carries its parent's, and grouping means the subject is drawn once as the screen's title rather than on every message. |
| `L` | Back to the list you came from. |
| `?` | The keys, on one screen. |
| `Q`, ESC | Back one level. Reading goes back to the subjects, subjects back to the forums, and `Q` at the forum list leaves. |

**Under a message the board asks what to do with it**, the way mail does: `[R]eply  [Enter] Next  [P]ost  [Q] Back:`, with `[D]elete` for a moderator. The lists keep their footer and the `Forums>` breadcrumb, because on a list the question is where to go; under a message it is what to do with the thing just read. The keys the question leaves out, a number to jump and `?` for help, still work there.

**The screen is not cleared between messages**, deliberately, and it is the one place in the board where that rule is reversed. Reading is a scroll rather than a view: the message before is the context for this one, and somebody glancing back at what they just read should be able to. Entering, listing and help all still clear.

Message bodies are **word-wrapped at your terminal's width when they are read**, not at the width they were typed. A message written at 72 columns on SyncTERM reads on a C64, and one written at 35 columns does not sit in a stripe down an 80 column screen.

**A message longer than your screen stops at `[More] Y/n/c`** (1.2.1), like every list on the board: `Y`, Space or Enter the next page, `C` the rest without stopping, `N` or `Q` stops there and asks the reading question (the message still counts as read). It is drawn a row at a time as your terminal takes it, so a slow line is paced rather than overrun, and a body of any length the forum format holds (9,999 characters) is shown whole; one written on this board is at most 1,536.

**A post is confirmed once it is on the card** (1.2.1): `Posted as message N.` comes when the board has written it, usually at once, with a spinner if the card takes a moment. The number it gives is there to read straight away. Behind a long job on the board's background worker, such as a camera snap, it can take a few seconds; after 10 seconds ESC or Q hands you back while the post still lands. A removal is the same.

**Unread counts are per caller and they add up.** A forum's count is the sum of its subjects' counts, both computed the same way, because a forum claiming twelve whose subjects sum to nine reads as a broken board. Guests keep no read pointer, having no account for one to belong to.

**Everything else about files happens inside `FILES`, not here.** It is a
place, not a set of commands: the section has its own `[S1] Files>` prompt
and its own keys, and a caller who is standing in it should not have to
leave to use it.

| key in a section | who | what it does |
|---|---|---|
| `L` | area's read | Lists this section's files, numbered. |
| a number | area's download | Picks that file, then asks: `Download NAME? [Y]es [X]modem [N]o`. Y is YMODEM, which carries the exact length so the file arrives byte for byte. X is plain XMODEM for terminals that only speak it, and pads the last block with `0x1A`. |
| `U` | area's upload | Receives a file. Enter alone uses YMODEM and takes the name off the wire; type a name only if your terminal speaks XMODEM alone. **It waits for staff approval before anyone else sees it**, except in the sysop's Backups area, where a `.zip` of 27 characters or fewer goes straight in and `RESTORE SD` lists it (1.1.0). |
| `D` | area's upload | Describes a file by number. Describing is part of putting one somewhere, so it follows the upload level. |
| `P` | area's delete | Lists the uploads waiting for approval in this section, numbered. |
| `A` | area's delete | Approves one by number, or `A` for all of them. |
| `R` | area's delete | Rejects one by number, asking by name first (1.3.0), or `A` for all of them. |
| `E` | area's delete | Erases a file by number. Never `FILES.BBS`, which is the section's catalogue rather than one of its files. |
| `?` | all | What the keys do, on the screen they apply to. |
| `Q` `ESC` | all | Back one level. Again to leave. |

Nothing here takes a typed filename. A number can only ever mean a file the
section has just shown you, which is why there is no way to name something
outside it and no way to approve a file that is waiting somewhere else.

### Sysop screens

`SYS` and `PLUGINS` also live here in spirit, but any staff level can run them: see the staff commands table above.

| Command | What it does |
|---|---|
| `ANNOUNCE` | Whether this board is listed in a directory, when each one last answered, the port it publishes and where that came from (`Outside`, `the board's`, `router mapping`, or `last mapping` after a lapse, 1.3.0), and on an SSH board the SSH port it publishes, and the public address the directory sees, then when the last heartbeat went and what came back, and when the next is due (1.1.2): `Last sent 14:02: listed`, `Next in 9m 58s`, with `a caller change` or `backing off` after it when either applies. `ANNOUNCE TEST` prints the exact payload and sends nothing; `ANNOUNCE NOW` sends a heartbeat immediately. A caller arriving or leaving, and `SHOW`, `HIDE` and `LURK`, send one within seconds. Off until switched on: see [ANNOUNCE.md](ANNOUNCE.md). |
| `LIGHTS` | The lights plugin's two outputs: each one's pin, effect, brightness and colour order, and the colours it was last sent, in hex. `LIGHTS TEST` shows red, green, blue and then white on every pixel, a second each, for checking the wiring and the order. In silent mode every pixel is dark, the title says `silent` and `LIGHTS TEST` is refused. Off until switched on (on as shipped on the Waveshare S3): see `lights` under Plugins below. |
| `PANEL` | Boards with a display only (the Waveshare ESP32-S3-LCD-1.47, ESP32-S3-Touch-LCD-4.3B and ESP32-S3-Touch-LCD-2, the Makerfabs ESP32-S3 Parallel TFT 3.5" v1.0 and v2.0, and the Guition ESP32-4848S040): what the panel is running on (controller, size and offsets as turned, where the USB plug is, pins, bus clock) and everything it is showing, as text, top to bottom: the bar's current page, the band's glyphs in words, the antenna's fill, the clock, the heading, each list row (a recent row as `login`, `guest`, `logoff`, `page` or `ring`, then its time and handle), the system row, and the number of LEDs in its strip. On the Touch-LCD-2 a recent row can also be `snap` (a caller's photo), the system row ends with the chip's temperature (`41C`), and a line under the backlight's says whether the touch controller answered and when the glass goes dark (`Touch CST816 0xB6, awake, never sleeps`). On the Makerfabs's 480 x 320 glass the fields are its own, in reading order: the board's name, the slot, the glyphs, the band's word, the antenna, the dBm, the clock, the heading, each of the eleven node rows (`S] handle DOING 12m CP437`, or the bare node number when the line is free), the calls today, the four recent events, the traffic (`14 in 1.2K out`) and the system cells. `Dark:` and why, when it is not lit. From 1.2.0 also the skin on the glass (`Skin status`, `Skin c64`), when the skin set is not the one showing a red line saying why (`Not c64: skin.txt line 12: led 3's box overlaps led 2's (line 11)`, `Not c64: loading`), and the skins CONFIG offers (`Skins status c64 pc`). While a skin has the glass the field list is left out: its figures are drawn on the skin, not in the layout the list describes. From 1.2.1, above `bands sent`: two lines about new photos, `Photos on, snaps motion: showing, 41 s left` (or `loading one`, `3 shown`, or `Photos off`), and once one has been decoded `Last photo 1024x768 at 1/2, 412 ms`, or `Last photo not shown:` and why; then the load line (`Load      9% blue, longest pass 3 ms, 7 s a lap`, or `no reading yet`) and the drive icon (`Drive     idle, style pc`; idle, card, flash, error or off). While a photo has the glass the field list is the status layout's last words, not what is on the glass. See `panel` under Plugins below. |
| `SHUTDOWN [n]` | Take the board off the air on purpose. Announces to every node, counts down n seconds (5 to 3600, default 60), then hangs up on everyone including you, each with the ordinary send-off. `SHUTDOWN CANCEL` stops a countdown and says so. Afterwards the board keeps answering and tells callers it has been shut down, rather than refusing connections in a way that looks like a crash. A physical reboot brings it back. Any transfer running when the countdown ends is lost, and the warning says so. |
| `BACKUP SD` | The zip the backup window gives, onto the SD card: `unleashed-YYYYMMDD-HHMM.zip` in the card's `backup` folder, with a dot a file while it writes and then `Saved: 14 files, 31 KB.` It holds the Wi-Fi password as typed, and says so. `BACKUP SD SCREENS` writes `screens-YYYYMMDD-HHMM.zip`, the screens alone. Two in one minute would share a name, so the second is refused. `BACKUP` on its own explains the difference from the backup window (1.1.0). |
| `RESTORE SD [SCREENS] [n]` | On its own, the card's backups, newest first and numbered. With a number or a zip's name, checks it exactly as an upload through the backup window is checked, shows what it would replace (a full restore always shows `Replaces`, `Accounts`, `Removes` and `Staff`) and asks `Restore now? (y/N)`; N or 60 seconds is `Not restored.` With anybody else on the board, Y waits for them to leave (`Waiting for 2 callers to leave. F applies it now, N gives up.`), `F` puts it back at once with a warning to them, and after `backup_window_minutes` it gives up: `Not restored: callers stayed on.` New callers get the busy line meanwhile. `SCREENS` puts only the zip's screens back, onto the card's `screens` folder, and never removes anything; deleting them from the card undoes it (1.1.0). The zips are also the sysop's Backups file area, `FILES` 11, to download and upload over the line. Details: [BACKUP.md](BACKUP.md#backups-on-the-sd-card). |
| `CONFIG` | The settings, page by page. On its own it lists the pages: `board`, `theme`, `limits`, `accounts`, `backup`, `staff`, `network`, `photos`, and one per plugin (`colours` is reached from `theme`). **From 1.2.2 each plugin row says whether it is running**, with a mark in front of its name: nothing at all when it is running, `-` when it is switched off, and `!` when it is switched on in `system.cfg` and still not running, which means this board cannot run it. The third is the one worth having: a plugin that keeps its files on the card cannot start without one, and showing that as "off" would teach a sysop that switching it on is all that is wanted. A key under the list explains whichever marks are on show, and is left out when everything is running. A character rather than colour alone, because plain ASCII has neither colour nor reverse video. `network` is the one page that is mostly not live: the Wi-Fi network, the ports and the Ethernet rows are used from the next restart (`cgnat_local`, `port_map` and `ssh_lines` are live), a passphrase under 8 characters is refused before it is written, and so is a port equal to the backup window's. A network saved here that has not joined within a minute of the restart is given up for the last one that did (1.1.0), so a typo costs a minute. `CONFIG wifi`, its name before 1.1.0, still opens it. `CONFIG limits` opens that page as the same kind of form the user manager uses: Up and Down move, F1 saves, ESC cancels. Only what you changed is written, the rest of `system.cfg` is left exactly as it was, comments included, and the board reloads the new settings straight away. Passwords show as `********` and are only written when you type a new one. One sysop edits at a time. |

`CONFIG` is the sysop's own command: co-sysops do not get it whatever the `[access]` matrix says, because it can change the staff passwords. So are `BACKUP` and `RESTORE`, because a restore replaces the settings and the accounts and a backup holds the Wi-Fi password.

A setting whose value is several values packed with bars, as a file area is,
is not a text box on its page. It is a button showing the area's name, and
Enter (or space) on it opens **that area as a page of its own**: Path, Name,
Read and Write, with the two levels stepped through with space or picked with
their first letter rather than spelled out. Save or ESC comes back to the
page the button was on. The file still keeps the bar-separated form, so a
`system.cfg` edited by hand on a laptop reads and parses exactly as before.
On a plain ASCII terminal, which has no cursor to put a button under, the row
becomes `File area 1 [C64 Downloads] open (y/N)?` instead.

Every page has two layouts (1.1.0), chosen by the width of the terminal. Under
80 columns, and when the width is unknown, it is the 40 column card that fits
a C64, with nine column labels (`Board LED`, `Guest min`). At 80 columns and
wider the labels say more (`Onboard LED GPIO`, `Guest call minutes`), the box
is 56 columns so a long value such as announce's Directory URLs shows whole,
and some rows carry a longer note on the status line. Plain ASCII is 80
columns, so its prompts use the long labels. The page list is the same single
column at every width.

A plugin with more settings than one page holds has a button to a page of
them: `CONFIG lights` has Pixels, a list of sixteen pixels, each a button to
its own two-row page, `CONFIG panel` has Pins, and `CONFIG chat` has Colours,
the eleven colours of a room line. Escape on the list comes back to the
plugin's page. The list takes the page's place, so it will not open over
changes you have not saved: F1 first.
Such a group is shown in place while it fits (1.1.0): `CONFIG forums` shows
the topics that are set and one empty row to add the next, so the page grows
a row at a time, and once that would pass the twelve rows a page has, the
topics become one button, Topics, to a page of all sixteen.

A pin (`PS_PIN` on a plugin's page, the LED and the backup button on the
core's) is refused when something else on the board already holds it (1.1.0):
GPIO 0, which is BOOT (the backup button alone may be BOOT, since it usually
is); the console's pins where the console is UART0 (1 and 3 on the ESP32
boards, 43 and 44 on the Makerfabs; the Waveshare S3s' console is their own
USB, so UART0 is free there, 1.2.1; on the Waveshare S3s, GPIO 43 shows the
chip's boot messages for a moment at every reset, so avoid it for a LED or a
relay); the other core pin; and every
pin of every plugin that is switched on, the SD card's four, the serial
bridge's two and the lights' two among them. `sd` is on as shipped, card or
no card, because it tries the card on those pins at every start: on a board
with nothing wired to them, `enabled = no` on `CONFIG sd` frees them. The
refusal names the holder,
`Taken: sd, CLK pin` at 40 columns and
`GPIO 18 is taken: CONFIG sd, Clock GPIO. Pick another.` at 80. A plugin that
is off holds nothing, and a page that switches its plugin on is checked for
every pin it has, since that is when it takes them.

`CONFIG hamradio` (1.3.0) is packet radio through a KISS TNC on UART1: the
station callsign, the TNC model (`kiss`, `kantronics`, `tnc2`, `custom` and
its Init lines), RX and TX pins, the serial speed, the radio lines kept from
the ten (0 to 4, nodes 10 down), the radio caller's columns, a Link page
(window, paclen, TXDELAY, persistence, slot time, duplex), a Beacon page
(text, minutes) and the third-party switch. HAM.md has every row.

`CONFIG serial` (1.1.0) has the bridge's pins, speed and format: RX, TX, a
baud rate from 300 to 115200 and a format of `8N1`, `7E1`, `8E1`, `7O1` or
`8N2`. A fresh board shows what the bridge runs with: 16, 17, 115200, 8N1.
On the ESP32, TX cannot be 34 to 39, which can only listen. Below them
(1.3.0) are `Mode` (bridge or caller) and the `Caller` button, a page of the
caller line's own rows: flow control, the RTS and CTS pins, how the line
hangs up and its pin, whether that pin is active low or high, whether the
line counts as local, the idle limit and the node it takes. The button says
`needs RX and TX pins` on a board whose file gives the port none. `CONFIG chat`
has the room's name, its line rate and history, its mail limits and the
Colours page.

A field that steps through words (a level, yes or no, an effect) takes the
word's first letter, and the same letter again steps to the next word that
starts with it: `c` twice on a level is `co2` then `co1`. On a plain ASCII
terminal the letter shows the word it picked and Enter keeps it, and the word
may be typed out (1.3.0): `staff` is staff, `co1` is co1. There the
choices are also listed, numbered, above the question (`1 all  2 users  3
staff ...`), and a number and Enter picks that one (1.1.0): a letter cannot
reach every choice of a long list such as the timezones. A number that is
not on the list is refused and the question asked again.

## Backup window (sysop)

The sysop can download and upload everything that matters (`system.cfg`, `users.txt`, the information pages and the screens) as one `.zip`, without reflashing. Full steps: [BACKUP.md](BACKUP.md).

- Log in as sysop, then press BOOT on the board. The console shows `*** Backup open 5 min: http://<ip>:8080/backup.zip`.
- Download: `curl.exe -o backup.zip http://<ip>:8080/backup.zip`. No confirmation; staff passwords come out as `***`, account passwords only as salted hashes, and the Wi-Fi password as typed. Local addresses only.
- Upload: `curl.exe -T backup.zip http://<ip>:8080/restore`. The sysop console shows what arrived and asks `Accept upload (Y/N)?`.
  - `Y` applies it at once, `N` discards it. No answer in 2 minutes counts as `N`.
  - While the question is on screen, only `Y`, `N`, ESC or Ctrl-C are accepted.
- The window closes after `backup_window_minutes` or when the sysop logs off.
- With an SD card, `BACKUP SD` and `RESTORE SD` do the same from the sysop's prompt, with the zip kept on the card (1.1.0). One zip job runs at a time: while the window has a client the card commands say `A backup or restore is already running.`, and while a card job runs the window answers `503 busy`.

## Screens

Files in `screens/`, chosen by terminal type. Names, formats and upload limits: [SCREENS.md](SCREENS.md).

| Name | When |
|---|---|
| `welcome` | after detection |
| `about` | the `ABOUT` command |
| `motd` | after login (optional, none ships) |
| `busy` | busy line |
| `goodbye` | logoff |
| `codes` | the `CODES` command and `/codes` in the room |

@-codes: `@BBS@ @BOARD@ @VER@ @NODE@ @NODES@ @USER@ @TERM@ @COLS@ @DATE@ @TIME@ @CLS@ @BELL@ @DELAY:ms@ @SPIN:ms@ @BAUD:n@`. Full list, rules and `@@` as a literal `@`: [SCREENS.md](SCREENS.md#-codes). These are the screen player's own codes, not the message codes above: a screen is the sysop's words and can do more with them.

## system.cfg

On a running board, edit `system.cfg` through the backup zip ([BACKUP.md](BACKUP.md)); it applies without a reboot. For a fresh board, `data/system.cfg` (git-ignored, copy from `data/system.cfg.example`) goes on with `pio run -t flashall`, and the board copies it to `userdata` the first time it boots. From then on that copy is the board's, and reflashing does not overwrite it.

| Key | Default | Meaning |
|---|---|---|
| `board_name` | empty | this board's own name, shown instead of the software's; empty falls back to the software name |
| `hostname` | `unleashed` | DHCP and mDNS name (`unleashed.local`), `a-z 0-9 -`, applies at reboot |
| `tz` | `UTC0` | POSIX TZ string, e.g. `CST6CDT,M3.2.0,M11.1.0`. See the Timezone note under this table. One the board's C library cannot read is refused by `CONFIG`, and a file's is dropped at boot with a console line and the clock kept on what it had (1.1.1) |
| `ntp_server` | `pool.ntp.org` | clock source |
| `sysop_password` | none set | sysop level. No line at all, or a line that spells it out (1.1.0), means the published default `unleashed` stands in, honoured from the board's own network only (see "First boot" in README.md); a blank line disables the level outright |
| `cosysop1_password` | empty | co-sysop 1 level, empty = disabled |
| `cosysop2_password` | empty | co-sysop 2 level, empty = disabled |
| `wifi_ssid` | empty | Wi-Fi network name, up to 32 characters; set by Improv, `CONFIG network` or by hand. Empty falls back to `include/secrets.h` on a build that has one. A network that has not joined within 60 s of boot is given up for the last one that did, kept by the board in `userdata/wifi.last` (1.1.0) |
| `wifi_password` | empty | its passphrase, 8 to 64 characters, or empty for an open network. Used only from the next restart, never live |
| `port` | `6400` | The port callers dial. Used from the next restart. It cannot be the backup window's port. Takes 1 to 65535; as shipped, `6400`. If callers reach the board from the internet, the forward on your router has to point at the new number too. mDNS, SYS, the console's `dial in` line, Improv's telnet link and announce's default all follow it |
| `cgnat_local` | `no` | `yes`: `100.64.0.0/10`, the carrier-grade NAT range Tailscale also uses, counts as the board's own network (1.1.1, `CONFIG network`, **CGNAT/Tailscale LAN**, `CGNAT` at 40 columns). It trusts everybody behind the same carrier NAT, not only your own Tailscale devices, which is why it is off. It moves every "local" rule at once: the published default password's local-only rule, a second sysop taking sysop in place, and the backup window's port. Live, where most of that page waits for the next restart (`port_map`, and `ssh_lines` on an S3, are the other live ones) |
| `camera` | empty | The camera a bare `SNAPSHOT` uses, by the name `CAMERA` shows (1.2.0, `CONFIG photos`, **Default camera**; `CONFIG cameras` still opens it). Empty, or a name not on the air just now: the built-in camera, else the first that is up |
| `photos_per_hour` | `10` | Each caller's snaps an hour, every camera together (1.2.0, `CONFIG photos`, **Snaps an hour**, `Per hour` at 40). 1 to 20; the sysop has no limit |
| `photos_per_day` | `20` | And a day (**Snaps a day**, `Per day`), 1 to 20. A caller's rolling window holds 20, so no limit goes past it |
| `photos_keep` | `30` | Days a caller's photo is kept, 0 for ever (**Keep photos, days**). Was the camera's `keep` before 1.2.0 |
| `photos_max` | `200` | The most callers' photos kept, oldest out first, 0 no limit (**Keep at most**). Was the camera's `max` |
| `photos_floor` | empty | MB the card keeps free, the oldest photos going first; empty is a tenth of the card, 512 MB at most (**Card kept free, MB**). Was the camera's `floor` |
| `photos_tl_keep` | `7` | Days a timelapse photo is kept (**Keep timelapse, days**). Was the camera's `tl_keep` |
| `photos_tl_max` | `200` | The most timelapse photos kept (**Timelapse at most**). Was the camera's `tl_max` |
| `photos_show` | `yes` | Boards with a display only (1.2.1, `CONFIG photos`, **New photos on panel**, `On panel` at 40): a photo just filed by any camera, built in or a sat, shows on the panel for a minute, a newer one replacing it (see `panel` under Plugins). `no`: never. Elsewhere the key is unknown and ignored |
| `photos_show_snaps` | `yes` | Which photos take the panel (**Show new snaps**, `Snaps`): a `SNAPSHOT`, a caller's or the sysop's, from any camera |
| `photos_show_motion` | `yes` | (**Show motion shots**, `Motion`) a picture a motion sensor set off, on any camera |
| `photos_show_tl` | `no` | (**Show timelapse**, `Timelapse`) each timelapse frame as it is filed; off as shipped, since a frame a minute would hold the panel for good |
| `theme` | `unleashed` | The board's look (1.3.0, `CONFIG theme`): `unleashed`, `amber`, `green`, `c64`, `hotdog` or `custom`. One theme for every caller and, on an S3 board with a screen, the display too. Live on Save. A word it does not know is logged and the default kept; CONFIG refuses it. See "Themes" under this table |
| `theme_<role>` | the µnleashed colours | Custom's colour for one role (1.3.0, `CONFIG colours`): `theme_title`, `theme_head`, `theme_rule`, `theme_body`, `theme_dim`, `theme_value`, `theme_key`, `theme_action`, `theme_handle`, `theme_ident`, `theme_up`, `theme_warn`, `theme_risk`, `theme_busy`, each one of the sixteen names (`black`, `white`, `red`, `cyan`, `purple`, `green`, `blue`, `yellow`, `orange`, `brown`, `ltred`, `darkgrey`, `grey`, `ltgreen`, `ltblue`, `ltgrey`). Read only while `theme = custom` |
| `idle_minutes` | `20` | shell idle hangup, 0 = never |
| `landing` | `main` | where a caller goes after login when their account has not said: `main`, `chat` or `forums` |
| `sysop_handle` | empty | the sysop's own account (1.1.0, `CONFIG board`, **Sysop**): missed rings are mailed to it, and it is asked for the sysop password at login. `CONFIG` refuses a handle with no live account and writes it in `users.txt`'s spelling. Empty: the last account to elevate to sysop, which the board keeps in `userdata/sysop.last` across a restart (a restore that brings back `users.txt` clears it, since it is an id into that file) |
| `sysop_id` | `0` | that account's permanent id, written by `CONFIG board` and the setup flow alongside `sysop_handle`. The id is what counts: a renamed account keeps the mail, and a new account taking the old handle does not get it. An id that matches no live account falls back to the last account to elevate. 0 is not set |
| `call_minutes` | `60` | per-call limit, 0 = unlimited |
| `day_minutes` | `480` | per-day limit, 0 = unlimited |
| `backup_port` | `8080` | HTTP port while the backup window is open; never the same as `port` |
| `ssh_port` | `6422` | S3 boards only (1.1.2): SSH's own port, where the board speaks first, for a client that waits to hear the server. It does not help SyncTERM 1.9 and older, which share no cipher with the board (see [CLIENTS.md](CLIENTS.md)). `0` turns it off; SSH still works on `port`. Never the same as `port` or `backup_port` (a file read at boot runs without it and says why). Used from the next restart. `CONFIG network`: **SSH's own port**, `SSH port` at 40 columns |
| `ssh_lines` | `10` | S3 boards only (1.2.2): the most SSH callers at once, so a sysop can keep the PSRAM for something else. 1 to this board's own figure (10 on every S3 that has SSH), and `0` means that figure. It cannot turn SSH off, and is not meant to: the lowest it goes is 1, and `0` means the board's figure rather than none. `ssh_port`'s own `0` turns off SSH's second port only, never SSH. **Live**, as `cgnat_local` and `port_map` on that page are: `sshd::boardCap()` reads it at each connection, so lowering it stops the next SSH caller and the callers already on stay until they leave, which is why `HARDWARE` can read `6 of 6` with the note saying `most 4` for a while. Raising it is live too. A board whose PSRAM is short at the moment somebody connects admits fewer whatever this says. A **file** that asks for more than the board takes has that one line lowered to the board's figure and said on the console, not refused, because the same file can be in range on one board and out of range on another and refusing it would throw away the network, the passwords and every plugin section over one number; `CONFIG` still refuses a number out of range, so the sysop who typed it is told. `CONFIG network`: **SSH lines at once**, `SSH lines` at 40 columns |
| `ethernet` | `yes` | Boards with an Ethernet port only (the Waveshare ESP32-S3-ETH, 1.1.2). `yes`: the wire first, over DHCP; Wi-Fi joins only when Ethernet has had no address for 10 s from boot or 3 s after losing it, and stands down again when it comes back. Callers on the interface that went away are dropped; the listeners answer on both. `no`: Wi-Fi alone, the Ethernet chip left off. Used from the next restart. SYS shows the interface in use (`Ethernet 100 Mb/s full duplex`, Wi-Fi `standby`), HARDWARE lists it. `CONFIG network`: **Ethernet first**, `Ethernet` at 40 columns. Set up Wi-Fi as well: the wire carries callers and is the steadier connection, Wi-Fi is the fallback and is what the sats need. From 1.2.1 Wi-Fi joins beside the wire (`wifi_with_ethernet`) and the table above is that setting's `no` |
| `wifi_with_ethernet` | `yes` | Boards with an Ethernet port only (1.2.1). `yes`: with `ethernet = yes` and a network set, Wi-Fi joins as well as the wire and stays joined, so the radio is on the router's channel and the link's sats pair. The wire stays the board's address: the default route is the wire's while it has an address and the station's otherwise, `<hostname>.local` answers with the wire's address while it has one, and announce's heartbeats leave by it. A caller may still dial the Wi-Fi address; neither interface coming or going drops a caller on the other. While the wire has an address, a Wi-Fi network that will not answer is redialled at once after the first drop; then a failure that cannot fix itself (a wrong password, a handshake timeout) waits 30 s, doubling to 5 minutes (one console line a try), and an access point that has gone is tried every 15 s (said once), so the sats are back soon after the router. The last-good-network fallback waits until the wire goes. `no`: the 1.1.2 behaviour above, Wi-Fi standing by unjoined while the wire has an address (and the link cannot reach a sat then). SYS shows both interfaces (`Wi-Fi <network> beside the wire`, its signal and channel, `Address ... Ethernet`, `Wi-Fi IP`), HARDWARE lists `Wi-Fi` after Ethernet while it is joined, and ANNOUNCE says `Sent from <address>, Ethernet` or `Wi-Fi`. SATS and CONFIG sats say `On Ethernet, but Wi-Fi hasn't joined: sats can't pair. See CONFIG network.` (`Wi-Fi not joined` at 40) only when the station is not joined. Used from the next restart. `CONFIG network`: **Wi-Fi beside wire**, `Wi-Fi too` at 40 columns |
| `port_map` | `no` | **Every board** (1.2.2). `yes`: the board asks the router on its own network to forward its ports to it, so you never open a router menu. It asks in PCP (RFC 6887) first, falls back to NAT-PMP (RFC 6886), both UDP to the router on port 5351, and then to **UPnP IGD** (1.2.2), which is the one most consumer routers have: an SSDP search, then the router's own device description, then SOAP to the control service named in it. A router's own menu usually calls the whole family **UPnP** or **NAT-PMP**. Where it works the result is exactly a port forward you made by hand: direct, nobody in the middle. It maps the telnet port and, on a board with one, the SSH port, **never the backup window's**. A mapping is a lease: 7200 s is asked for and it is renewed at half of whatever the router granted, and a router that restarts and forgets is noticed from its own clock and asked again at once. A UPnP router that will only make a mapping that never expires is given one, shown as `Lease none` rather than as a figure, and re-asked hourly anyway; **that one stays in the router until you switch this setting off while the board is running**, so a board unplugged for good leaves a forward behind, exactly as a forward you made by hand would. A lease is always asked for first, so this only happens on a router that refuses leases. A UPnP router that says the outside number belongs to another machine on your network is asked for the next two numbers up, and `ANNOUNCE` then publishes whichever it got, **and goes on publishing it if the mapping lapses** (1.3.0): before, a lapse sent the board's own port again, which on that router is the other machine's. A change in the published port sends a heartbeat at once rather than at the next interval. Switching `port_map` off, or a different router, forgets it. **It does nothing behind carrier-grade NAT**, and the board says so plainly instead of claiming to be reachable. Off as shipped, because some sysops have turned this off in the router on purpose. `CONFIG network`: **Have router forward**, `Port map` at 40 columns, with a read-only **What the router did** row under it (`Mapped` at 40). `PORTMAP` has the detail. Live: a save acts at once and asks the router there and then |
| `backup_window_minutes` | `5` | how long one button press keeps the window open (1..60) |
| `backup_button_gpio` | `0` | button pin, active low (BOOT on dev boards), -1 = no window. Refused: 6 to 11 (flash) and pins the chip does not have (20, 24, 28 to 31 on the WROOM) |
| `who_refresh_min` | `1` | lowest `WHO n` / `DASH n` refresh, seconds |
| `who_refresh_max` | `30` | highest `WHO n` / `DASH n` refresh, seconds |
| `activity_led_gpio` | `2` | The board's own LED, which blinks on network traffic (the blue LED on DOIT-style boards), not a pixel; -1 = none. `Onboard LED GPIO` on `CONFIG board`, `Board LED` at 40 columns. Refused: 6 to 11 (flash) and pins the chip does not have (20, 24, 28 to 31 on the WROOM), and on `CONFIG board` a pin something else holds |
| `silent` | `no` | `yes`: silent mode, every light the firmware drives off and kept off (1.1.0, `CONFIG board`, **Silent: lights off**, `Silent` at 40 columns). See "Silent mode" under this table |
| `silent_from` | empty | silent hours start, `HH:MM` local by `tz`, 00:00 to 23:59; empty for none. `Silent hours from`, `Silent at` at 40 columns |
| `silent_until` | empty | and end: the lights are back at this time. Both or neither: a file that sets one end, or the same time twice, is read as no hours and says so on the console, and `CONFIG` refuses it. May be earlier than `silent_from`, which crosses midnight (22:00 to 07:00) |
| `closed` | see note | `yes`: closed to callers (1.1.0, `CONFIG board`, **Stop taking calls**, `Closed` at 40 columns, the page's last row). With no line it is `yes` exactly while the sysop password is the published default, so a fresh board starts closed and a board with its own sysop password stays open. See "Closed to callers" under this table |
| `self_register` | `yes` | `no`: unknown handles can't sign up, staff add accounts |
| `max_users` | `250` | account limit, 1..250. Not a space limit: `userdata` holds roughly 1,380 accounts. The cap is that the list indices are `uint8_t`, which reaches into every list on the board, so raising it is its own piece of work. The SD card does not help and is not meant to: accounts stay on internal flash so they survive the card failing. |
| `guest` | `yes` | `no`: unknown handles are not offered `[G]uest` |
| `guest_minutes` | `15` | per guest call, 0 = unlimited; guests have no daily limit |

**The photo system's keys moved out of the camera in 1.2.0** (`CONFIG photos`: Rob's naming, one word per thing). A board whose file still has the camera's `keep`, `max`, `floor`, `tl_keep` or `tl_max` in `[plugin:camera]` runs with those, and `CONFIG photos` shows them, until a `photos_` line is written for them: the first save of `CONFIG photos` writes a `photos_` key for each old line and drops the old lines, so a file never keeps both. Where both are there anyway (a line put back by hand), the `photos_` line wins. A restore of an older backup is read the same way. `CAMERA SET` refuses the old keys, and `CONFIG camera` no longer shows them.

Keys must appear above the first `[section]` line. Sections are `[access]` for the staff matrix and `[plugin:name]` for each plugin (see [PLUGINS.md](PLUGINS.md)).

**Themes** (1.3.0, `CONFIG theme`, the second page). The board's own screens, lists, prompts and chat name colours by what they mean (a title, a key to press, a handle, a warning) and the theme says what each meaning looks like, on ANSI, on PETSCII and, on an S3 board with a screen, on the display. Plain ASCII has no colour and is unchanged. Five are prebuilt: **µnleashed** (the site's colours), **Amber terminal**, **Green phosphor**, **C64 blue** and **Hot Dog Stand**. **Custom** is a colour for each of the fourteen roles, set on **CONFIG colours** (the page's **Colours** button), which starts from any of the five. **Preview** draws every role in the theme the form holds, unsaved, and a key goes back to the form. Every theme paints its background on ANSI, black for the default. Chat's `color_*` settings default to `theme`; a colour set there by name stays that colour. A screen's own palette names (`@BLUE@`) stay what they say; its role tokens (`@KEY@`) follow the theme (see SCREENS.md).

**Timezone** and **TZ string** (`tz`, on `CONFIG board` since 1.1.0): Timezone picks a zone by name from a list, and TZ string shows the rule behind it, which is what the board keeps. Pick **Custom** to type your own. As shipped, `UTC`.

A TZ string is the POSIX form the board's C library reads. One it cannot read (a typo, a missing rule, `America/Chicago`, which is a zone name and not a rule) used to leave the board on UTC with nothing said; since 1.1.1 the row refuses it: `not a TZ string the board can read`. It starts with the zone's short name and its offset from UTC in hours, counted **west**, so US zones are positive and zones east of London are negative. A zone with daylight saving adds the summer name and when the clocks change: `EST5EDT,M3.2.0,M11.1.0` is US Eastern, changing on the second Sunday of March and the first Sunday of November.

If your place is not in the list, a Linux computer can tell you its string: `tail -n 1 /usr/share/zoneinfo/Europe/Paris`, with your own area and city, prints it. The answer is only as current as that computer's time zone data, and the rules do change: British Columbia, Alberta and the Northwest Territories all stopped changing their clocks in 2026, and lists of these strings made before then give the old rules. If your government changes the rules, type the new string as Custom; the board does not update its list by itself.

The list is 34 zones and Custom, in `src/core/tzones.h`. A `tz` in the file that is exactly one of their strings opens as that zone's name; anything else opens as Custom with the string. Picking a zone writes its string into the row below, and typing into the string makes the zone Custom.

**Closed to callers** (1.1.0, `CONFIG board`, **Stop taking calls**): a new
board is closed until its sysop opens it. While it is:

- every caller gets the busy line's sign and its countdown, worded "Closed
  by the sysop for now" (or `screens/closed.*` when the board has one). A key
  during the countdown opens a login that takes one account: the sysop's
  (`sysop_handle`; else the last account to elevate; else the board's first
  account). Any other handle, with an account or without, gets "Closed by
  the sysop. Call again later." before any password, and the line drops;
- no sign-ups and no guests. A board with no accounts at all shows its
  first caller no sign: they register, and that is the account let in
  afterwards;
- `ANNOUNCE` holds the listing, and `SYS` says `Callers  closed`;
- callers already on stay on, and the busy line keeps its own rules.

The sysop's account, logging in on a closed board and answering "Sysop
password:", goes on to `CONFIG board` with the cursor on the row that opens
it. The setup writes `closed = yes` out when it ends, and so does the first
`CONFIG` save of a fresh board, so choosing a password never opens a board by
itself. The BOOT password reset writes out the state it found.

**Silent mode** (1.1.0, `CONFIG board`): every light the firmware drives goes
off and stays off, with nothing flashing. That is the activity LED, both of
the lights plugin's outputs (the drive light and the strip), the display
panel's backlight on a board with one, the camera's flash, and any LED a
board profile drives. It is an override, not a change to any of them: each
keeps its own settings, and when silent ends each carries on as it was. The
panel keeps its picture's state and draws the whole glass again before it
lights. `LIGHTS` says `silent` in its title and `LIGHTS TEST` is refused;
`PANEL` says `silent` and `Backlight 0%, silent mode`.

- **Silent** (`silent`) is the switch.
- **Silent hours** (`silent_from`, `silent_until`) make it silent every day
  between two times, local by the Timezone above. The start is silent and
  the end is lit again, so 22:00 to 07:00 is dark from 22:00 and lit at
  07:00. They need the clock: until NTP has set it the hours do nothing and
  only the switch applies. With both set, the switch wins.
- `SYS` says whether the board is silent and why, on its own row under the
  clock: `on switch`, `on hours until 07:00` (`hrs until` at 40 columns),
  `off hours from 22:00`, or `off hours need clock`. The console logs each
  change.
- The switch takes effect as the page is saved; the hours are checked once
  a second. After a restart inside silent hours the lights come on until
  NTP has set the clock (seconds on a board with internet, and all night on
  one without), because until then the board does not know it is night. The
  switch has no such gap.
- A time in the file that is not `HH:MM` is read as no time and the console
  says so; `CONFIG` refuses it.
- One exception: holding BOOT after a reset (see "Resetting the board" in
  README.md) still shows its stages on the activity LED, because somebody
  standing at the board holding the button asked to see them.

**The power LED cannot be switched off.** On every board this firmware
supports (the WROOM dev boards, the Waveshare S3, the Freenove) the red power
LED is wired straight to 3V3, with no GPIO in its path, so no firmware and no
setting can turn it off. A piece of tape over it, or lifting the LED off the
board, is the only way.

### Plugins

Ten plugins ship with the firmware on every board, `hamradio` besides on
every board but the ESP32-CAM, and the panel and the camera on the boards
that have them, plus an `example` plugin that is the
template for writing your own ([PLUGINS.md](PLUGINS.md)):

| Plugin | What it does | Defaults |
|---|---|---|
| `chat` | one chat room, DDial style, with a few lines of history for whoever joins | `read = all`, `write = all` |
| `serial` | shares a serial device: one operator types, any number watch | `read = all`, `write = staff` |
| `announce` | posts a small heartbeat to a directory so the board can be found | `sysop` throughout |
| `sd` | mounts an optional SD card and lets its screens override the stock ones | `sysop` throughout |
| `files` | publishes folders on the card as file areas callers can browse | `read = all`, `write = staff` |
| `forums` | topic message boards on the card | `read = all`, `write = users`, `admin = co1` |
| `info` | the ten information pages, `INFO` / `/i` | `read = all`, `write = sysop` |
| `lights` | a disk light and a strip of 1 to 16 pixels (WS2812B) for a board in a case | `sysop` throughout |
| `panel` | the board's own display as a status panel (boards with one only) | `sysop` throughout |
| `camera` | photos from the board's own camera, into their own file areas (camera boards only) | `read = all`, `write = staff`, `admin = sysop` |
| `hamradio` | 1.3.0. Packet radio callers through a KISS TNC ([HAM.md](HAM.md)); not on the ESP32-CAM | `read = all`, `write = all`, `admin = staff` |
| `link` | 1.2.0. The µnleashed link: ESP-NOW to paired devices beside the board ([LINK.md](LINK.md)) | `read = staff`, `write = staff`, `admin = sysop` |
| `doors` | 1.2.0. Doors on a door sat over the link | `read = users`, `write = users`, `admin = sysop` |

Chat, `sd` and `info` are on by default, even with no section in `system.cfg`; `enabled = no` turns any of them off. `files` is also on by default once a card is mounted and an area is configured. `sd` on a board with no card costs one failed mount at boot and then nothing. `forums`, the serial bridge, `announce`, `lights`, `camera`, `hamradio`, `link` and `doors` wait to be switched on: `forums` because a sysop sets the topic areas up first, the serial bridge and the lights because they need wiring, `announce` because it is the one thing that talks out, and `camera` because even a board built with one should have a sysop's say before it starts taking photos. On a board whose pixel and display are part of the board (the Waveshare S3), `lights` and `panel` are on as shipped. Turning any of them off costs nothing: no commands, no hooks, no memory.

The SD card is optional and the board is complete without one. What goes on
it is the things that grow without limit and can be lost: file areas, message
boards (`FORUMS`), and a sysop's own screens. What stays on internal flash is
everything that has to survive the card failing, which is the accounts, the
configuration and the caller log. FAT32 rather than LittleFS so the card can
be pulled and read on any laptop, and the price of that is that FAT is not
safe against losing power mid-write, which is why nothing that matters lives
there.

```
[plugin:sd]
enabled = yes
cs      = 5         ; GPIO. Move to 4 if the board will not boot with a card
mosi    = 23
clk     = 18
miso    = 19
screens = yes       ; screens on the card override the stock set, per file
nightly = no        ; yes: a full backup on the card at 03:00, the last 7 kept
speed   = 20000     ; the card's bus, kHz, 400 to 40000: lower it for long wires
```

The four pins and the 20,000 kHz are the reference board's. A board with a
slot of its own ships with its slot's wiring; where the slot is SDMMC (the
Freenove) the pin lines are ignored, and on the Waveshare 4.3B `cs` is,
because chip select is on that board's I2C expander.

`nightly` (1.1.0, `Nightly` on `CONFIG sd`) makes a full backup into the
card's `backup` folder every night at 03:00 local time, named
`nightly-YYYYMMDD.zip`, and keeps the last seven. Only those names are ever
pruned, never a backup made by hand with `BACKUP SD`. A night that could not
be backed up (no card, a full card, no clock) is logged and told to staff at
their next arrival. See [BACKUP.md](BACKUP.md#the-nightly-backup).

Wiring: `3V3` (**not VIN**), `GND`, `CS` to D5, `MOSI` to D23, `CLK` to D18,
`MISO` to D19. GPIO5 is a strapping pin, so if the board will not start with
the card attached, move `CS` to D4 and set `cs = 4`.

A fresh card is seeded with the stock screens at mount, so the Screens file
area is never empty. A later firmware update that changes a stock screen
updates the card's copy too the next time it mounts, unless the sysop edited
that file: a screen you touched is yours and is never overwritten. So is one
put there by `RESTORE SD SCREENS`, even one identical to a stock screen: the
card's record (`screens/.seeded`) marks it as yours. A copy seeded by a board
older than that record (0.18.0 to 0.22.0) that nobody edited is recognised
and refreshed too, from 1.1.0.

A mount the board makes also clears away any zip `BACKUP SD` or the nightly
backup left half written in the `backup` folder (`name.zip.tmp`, from a card
pulled or power lost part way). Nothing else there is touched.

On a board with no card, the board looks for one at boot, and again at
`SD MOUNT` or when its pins change in `CONFIG sd`, but not at every `CONFIG`
save: each look holds every caller up, and the answer does not change until
somebody fits a card (1.1.0).

The board provides three file areas of its own above the eight configured
ones: 9 is `Screens` (the card's screens folder) and 10 is `Logs` (the caller
log mirror), both staff to read and the sysop to change, and 11 is `Backups`
(the card's `backup` folder), the sysop's alone. A backup can be downloaded
there by YMODEM or XMODEM, and a `.zip` uploaded there goes in at once, with
no approval, for `RESTORE SD` to restore (1.1.0). A camera board adds two
more, 12 (`Photos`) and 13 (`Timelapse`): see `camera` under Plugins below.

A file area is a folder on the card that the sysop mounts under a name. The
path is never shown to callers, so an area can point at a folder you already
have, and a folder with no entry here is not an area at all, which is what
lets you keep your own files on the same card.

```
[plugin:files]
enabled = yes
read    = all        ; who may browse
write   = staff      ; who may write descriptions
area1   = pub/c64 | C64 Downloads
area2   = pub/text | Text Files
area3   = screens | Screens | staff | sysop
```

Up to eight areas, and an area may set its own read and write levels after
the name. Leave them off and it uses the plugin's; set one through
`CONFIG files` and both are written down, because the form shows you the
level the area is running under and saving it is you agreeing to it. An area a caller may not
read is not listed for them, and opening it by number is refused in the same
words as a number that is not an area at all, so the command cannot be used
to find out which numbers are hiding something. The number is the config
slot, the same for everybody, rather than a position in whatever list you
happen to see.

The path is relative to the card, and the board creates the folder when it
starts, so setting an area up does not mean pulling the card and finding a
PC.

`screens` is worth knowing about: it is the folder the board already reads
its screen overrides from, the one `SD` prints. Mounting it as a staff area
gives you a view of your own screens from the board. Note that is `screens`,
not `admin/screens`; any other path is just an ordinary folder that no
screen comes from.

Each area carries four permission levels of its own, and they are separate
because they are different kinds of trust:

```
area1 = pub/c64 | C64 Downloads | read | upload | download | delete
```

- **read** sees the area in the menu and lists what is in it
- **upload** puts files in, and writes descriptions
- **download** takes files out
- **delete** removes files, and approves or rejects uploads

All four are optional and each falls back on its own: read to the plugin's
`read`, upload to the plugin's `write`, **download to that area's own read**,
and delete to the plugin's `admin`. `CONFIG files` shows an unset level as
exactly that fallback, so what you see before saving is what the area was
already running under. Delete never inherits from upload, so an
area that says nothing about deletion does not get it from permission to
upload.

Upload sits before download in that line even though it reads oddly. It is
where the old single `write` level used to be, and moving it would silently
have turned every already-configured area's upload level into its download
level.

An area an ordinary caller may not read is not listed for them at all, and
opening it by number is refused in the same words as a number that is not an
area, so the menu cannot be used to find out which numbers are hiding
something.

Descriptions live in `FILES.BBS` inside each folder, one line per file,
`name description`, the way every BBS did it, with a name that has a space in
it in quotes (`"My File.txt" description`, 1.3.0); the board rewrites that file
through a temp file and a rename, because FAT is not safe against losing
power mid-write.

Downloading and uploading are XMODEM and YMODEM, both driven from inside
`FILES` with the keys in the table further up this page: a number downloads,
`U` uploads. An upload lands in a staging folder and is invisible to
everyone but staff until it is approved; one that breaks off part way is
removed (1.3.0), so the same name can be sent again.

Each plugin reads its own section:

```
[plugin:example]
enabled = yes
read    = all        ; all | users | staff | co2 | co1 | sysop
write   = staff
admin   = sysop
greeting = howdy     ; the plugin's own keys
```

- `read` covers looking, `write` changing something, `admin` configuring the plugin itself.
- Commands you may not run are hidden from HELP and answer as unknown.
- A plugin that is off contributes nothing: no commands, no hooks, no memory.
- `PLUGINS` shows what is compiled in and what is running.

The serial bridge adds its own keys:

```
[plugin:serial]
enabled = yes
read  = all         ; who may watch
write = staff       ; who may hold the keyboard and change the line
admin = sysop
rx = 16             ; UART2 defaults on a WROOM-32E; any free pin works
tx = 17
baud = 115200
format = 8N1
```

- It uses the second UART, never the console, so flashing and `pio device monitor` keep working.
- Pins 6 to 11 (flash), 1 and 3 (the console; on an S3 whose console is UART0, 43 and 44), and pins the chip does not have (20, 24, 28 to 31 on the WROOM) are refused, and a transmit pin must not be 34 to 39, which are input only.
- One operator at a time. Watchers see the same stream, and a terminal that cannot keep up is told how much it skipped instead of holding up the device.
- While you are in the serial session or the chat room, the idle timeout pauses; your call time limit still counts.

**The serial caller line (1.3.0).** `mode = caller` turns the same port into
a caller line: a terminal (a VT220, a home computer's RS-232 port through a
null modem) or a modem on the UART is a caller, on one of the ten caller
nodes, with the same terminal detection, login, chat and files as telnet.
The port's pins, speed and format are the ones above; through RS-232 it
needs a MAX3232-class level shifter, never the port's +/-12 V straight onto
a pin.

```
[plugin:serial]
enabled = yes
mode = caller
line_node = 10        ; the node it takes; telnet and SSH never get it while the line is on
line_hangup = idle    ; idle | dcd | dtr
line_pin = -1         ; dcd: the carrier input; dtr: the board's DTR output
line_active = low     ; low behind a MAX3232, which inverts RS-232's levels
line_flow = none      ; none | xonxoff | rtscts
line_rts = -1         ; rtscts: the board's RTS out and CTS in
line_cts = -1
line_idle = 10        ; minutes with no key before the line hangs up (1 to 60)
line_local = auto     ; yes, no, or auto: the board's own network only when line_hangup is idle
```

- **How a call starts and ends.** `idle`: the first key on a quiet line
  answers it (that key is not passed on), and the idle limit or a logoff
  ends it. A modem's own words are not a key: `RING`, `OK`, `NO CARRIER` and
  the like leave the line alone, `CONNECT` answers it, and `NO CARRIER` on a
  line of its own ends the call (verbose codes, `ATV1`; a modem set to
  numbers wants `dcd`). Typing it ends nothing, and with `line_local = yes`,
  a terminal rather than a modem, it is never looked for, pasted or not. `dcd`: the line answers when the pin's signal goes
  active (a modem's carrier, or a terminal's DTR on a null modem) and hangs
  up a fifth of a second after it drops, so a bounce ends nobody's call.
  After a logoff with the carrier still up, a key calls again. `dtr`: as `idle`, and the board holds its own DTR active
  on the pin while the line is ready and drops it for a moment at every
  hang-up, so a modem hangs up too. After a call the line rests for a
  second and a half before it answers again.
- **The node is kept.** While the line is on, telnet and SSH callers never
  get its node, even with the line idle: with the other nine full they meet
  the busy line. The directory counts one line fewer while it is idle. A
  caller who rings while the node is taken (a sysop who dropped back onto
  it) is told the line is busy, in plain text.
- **Local.** A line you can only reach by sitting at it counts as the
  board's own network: the published default sysop password works from it,
  the first-boot setup is offered on it, and `BYE <password>` takes the
  sysop node as from the LAN. With `line_local = auto`, as shipped, that is so only when
  `line_hangup` is `idle`: `dcd` and `dtr` mean a modem, which anybody can
  dial, so say `line_local = yes` for a terminal wired that way. Either way three wrong staff passwords in fifteen minutes refuse
  staff on the line for the rest of the fifteen, since a line has no
  address to ban.
- **Flow control.** `xonxoff` takes Ctrl-S and Ctrl-Q as the terminal's own
  (they never reach the board), and sends the same two to the terminal when
  a paste outruns the caller's output. Not during a file transfer, whose
  blocks may hold either byte, nor for a PETSCII caller, whose HOME and
  cursor down they are; a line that moves files is better on `none` or
  `rtscts`. `rtscts` needs both pins.
- **Seven data bits** (`7E1`, `7O1`): an ANSI terminal gets its colours and
  plain ASCII in place of line drawing. PETSCII and file transfers need
  `8N1`.
- **Idle.** The line's limit runs on the same clock as a telnet caller's
  idle timeout, so it pauses where that one does (in the chat room, in the
  serial bridge, for a caller given `TIME n -1`). Pausing the screen with
  Ctrl-S counts as a key, so the limit runs from the pause, and a terminal
  left paused that long is hung up wherever its caller is.
- The terminal is detected as over telnet, with no telnet: an ANSI terminal
  that answers the cursor probe gets ANSI, anything else is asked for
  PETSCII or ASCII. A CONFIG save of this page from the line itself keeps
  the call.

#### lights

Two NeoPixel (WS2812B) outputs, both off until you give them a pin. Set it
all up with `CONFIG lights`, or in the file:

```
[plugin:lights]
enabled      = yes
drive_pin    = 13       ; -1 is off, as shipped
drive_fx     = pc       ; pc | 1541 | disk2 | breathe | off
drive_bright = 10       ; percent, 1 to 100 (past 30: see Power, below)
strip_pin    = 14       ; -1 is off, as shipped
strip_fx     = nodes    ; nodes | hayes | blinken | scanner | c64 | boing | vu | rainbow | manual | off | wifi | switchboard
strip_bright = 10       ; percent, 1 to 100 (past 30: see Power, below)
led3         = sparkle | random   ; manual mode: led1 to led16, effect | colour
strip_count  = 10       ; pixels on the strip, 1 to 16
drive_order  = GRB      ; the order the bytes go out in:
strip_order  = GRB      ; GRB | RGB | BRG | RBG | GBR | BGR
```

- **Drive pin**: one pixel that shows storage at work. Amber when the SD
  card is read or written, cool white for the board's own flash, a slow red
  blink after a storage error, and a dim glow in between. Every flash is
  held long enough to see, so a read that takes two milliseconds still
  shows. `-1` is off, as shipped.
- **Drive fx**: how the drive light behaves. The colours are the same in
  every style.
  - `pc`, as shipped: a short flash on each access, and a flicker through a
    long one, like an IBM PC/XT.
  - `1541`: solid for the whole access, like the Commodore drive.
  - `disk2`: stays lit about a second after the last access, like the
    Apple II Disk II, whose motor kept running.
  - `breathe`: a slow pulse at rest, with the access colour on top.
  - `off`.
- **Strip pin**: the strip. `-1` is off, as shipped.
- **Strip len**: how many pixels the strip has, 1 to 16, 10 as shipped (1.1.0,
  Rob: "could be 8 could be 10, could be 1"). Used when the plugin restarts,
  which saving the page does. CONFIG refuses more than 16, and a bigger
  number written into `system.cfg` is read as 16: sixteen is what the
  Pixels page can list, one row a pixel, and what both chips can send
  whole. Every effect is drawn for the length there is, and nothing past
  the end is drawn or sent.
- **Strip**: what the strip shows.
  - `nodes`, as shipped: each pixel is one caller line, pixel 1 being node
    1. Dark while the line is free, the caller's rank colour while somebody
    is on (the colours WHO uses: grey for a caller, dark grey for a guest,
    yellow for a co-sysop), and a flicker when that line has traffic. A
    hidden or lurking co-sysop looks like a free line, as in WHO. A strip
    shorter than the board's ten lines shows the first ones only: on eight
    pixels, nodes 9 and 10 have none. A longer one leaves the pixels past
    the tenth line dark.
  - `hayes`: a Hayes Smartmodem's front panel on the first eight pixels,
    left to right, from the board's real state. HS: a caller faster than
    2400 baud (`BAUD`), and on while nobody is on. AA: taking calls, off
    once a `SHUTDOWN` starts. CD: a caller connected. OH: a line in use,
    the busy line included. RD and SD: bytes received and sent, on any
    line. TR: the board is listening. MR: power. Pixels past the eighth stay
    dark; a strip shorter than eight shows the first lamps only.
  - `blinken`: an IMSAI's front-panel lamps, changing faster the busier the
    board is.
  - `scanner`: a light sweeping end to end with a fading tail (on one
    pixel, it stays lit).
  - `c64`: the breadbin Commodore's badge stripes, red, orange, yellow,
    green and blue, in a slow chase.
  - `boing`: the Amiga ball, red and white, bouncing end to end (on three
    pixels or fewer it fills the strip and spins in place).
  - `vu`: a bar of the board's traffic that falls back slowly, green for
    the first six tenths of the strip, then yellow, then red.
  - `rainbow`: the colours, cycling along the strip.
  - `manual`: each pixel its own effect and colour; see below.
  - `off`.
  - `wifi` (1.1.0): the board's Wi-Fi signal as a meter, like the bars on a
    phone. The lit length follows the signal the board reads once a second:
    -90 dBm or weaker lights one pixel, -50 dBm or stronger lights them all,
    and in between it is in proportion (on ten pixels, -70 dBm lights five).
    The colour is `SYS`'s word for the signal: green from -67 dBm (good or
    excellent), amber from -75 (fair), red below it (weak). The last lit
    pixel breathes a little so the meter reads as live. Not joined to a
    network, one red pixel breathes slowly.
  - `switchboard` (1.1.2, the default on the Waveshare ESP32-S3-Touch-LCD-4.3B
    and ESP32-S3-Touch-LCD-2; `nodes` everywhere else): `nodes` while anybody
    is on, so the lit count is the callers on; with nobody on, every lamp dim
    and steady in the site's dial blue, the even lamps flickering up with
    bytes in and the odd ones with bytes out, as a modem's RD and SD lamps
    did. A free lamp is blue because a caller can dial into that line, so
    while the board is closed (CONFIG board's "Stop taking calls") or a
    SHUTDOWN is counting down, the free lamps are dark (1.2.1), on a wired
    strip and on a panel's light bar alike.
- **Drive %** and **Strip %**: brightness, as a percentage of full, 1 to
  100, each output its own, 10 as shipped (1.1.0; it was capped at 30). Past
  30 is allowed and is your call, and CONFIG asks you to confirm first,
  because of what it draws (see Power, below): one question for the page
  naming the rows, `Strip %>30: brownout risk. Keep? (y/N)` on a 40
  column screen and `Strip % over 30 may brown out the board without a 5 V
  supply. Keep it? (y/N)` at 80 (the drive light says it runs the pixel
  hot). Only Y saves; anything else leaves the
  page open with nothing saved. Plain ASCII asks the same, then asks the row
  again. A number past 100 written into `system.cfg` is read as 100. A dim
  colour never goes out at a low percentage: a lit channel stays at least 1.
- **Drive ord** and **Strip ord**: the order each output's bytes go out in
  (1.1.0). `GRB` as shipped, the WS2812B's own; some strips sold as WS2812
  want `RGB` or `BRG`, and the Waveshare S3's onboard pixel ships as `RGB`.
  Run `LIGHTS TEST`: if the first colour is not red, try another order.
  `LIGHTS` shows the order at the end of each output's line, and the
  colours it reports are always red, green and blue as meant, whatever
  order they went out in.
- Neither pin can be one the flash uses (6 to 11 on the WROOM; 26 to 37,
  and USB's 19 and 20, on an S3) or one the chip does not have (20, 24, 28
  to 31 on the WROOM; 22 to 25 on an S3), and the two cannot be the same
  pin. A change applies when the plugin restarts, which saving
  the page does. GPIO13 is a good pin for either: it has no job at boot.
  CONFIG also refuses a pin the board already uses (1.1.0): the activity
  LED's (2 as shipped), the BOOT button (0), the console's, and any other
  switched-on plugin's, the SD card's four among them; see CONFIG above.
- `LIGHTS` (sysop) shows each output, its setting and the colours it was
  last sent, in hex, with the Hayes panel's labels in `hayes`. `LIGHTS TEST`
  shows red, green, blue and then white on every pixel of both, a second
  each; a strip that shows green for red is not a GRB strip.
- Silent mode (`CONFIG board`, 1.1.0) puts both outputs out and keeps them
  out, whatever their effects; their settings are untouched and they carry
  on as they were when it ends. `LIGHTS TEST` is refused while it lasts.

**Manual mode.** `CONFIG lights` has a Pixels button. It opens a list of
sixteen pixels, and each of those opens a page of two rows (Escape goes
back a page). Only the first Strip len of them are drawn:

- **Effect**: `solid`, `blink`, `breathe`, `flicker` (a candle), `sparkle`
  (an occasional twinkle), `traffic` (flickers with the board's traffic),
  `node` (lit while that pixel's caller line is in use, as in `nodes`) or
  `off`.
- **Colour**: `red`, `orange`, `amber`, `yellow`, `green`, `cyan`, `blue`,
  `purple`, `pink`, `white`, `random` or `cycle`. `random` is a new colour
  at each blink, breath or twinkle, and every few seconds for the others. `cycle`
  turns slowly through the colours, each pixel a step ahead of the one
  before, so the strip never changes in step.

A pixel nobody has set is `solid` and `cycle`. On a form, the same letter
twice steps to the next choice that starts with it: `p` is purple, `p`
again is pink.

**Power, before you wire the strip.** One pixel draws at most about 60 mA
at full white, which the board's own 5 V pin handles from USB. Ten draw
about 600 mA at full white, and the board itself needs up to about 400 mA
when its radio transmits. The firmware ships the strip at 10%, roughly
60 mA. At 30% it is roughly 180 mA, and with the board's own draw on top
even that is close to what a USB 2 port supplies (500 mA on USB 2, 900 mA
on USB 3). Past 30% it is more than USB gives: 50% is about 300 mA for ten
pixels at white, 100% about 600 mA, and sixteen pixels at 100% nearly a
full ampere. A strip that bright must have its own 5 V supply; drawn from
USB, the voltage sags, the board browns out and restarts, and the port may
cut the power altogether. So wire the strip to stand on its own:

- Give the strip its own 5 V supply, rated 1 A or more, and join its
  ground to the board's ground. Without the shared ground the data line
  has nothing to be measured against, and the pixels show nonsense.
- Put a 330 to 470 ohm resistor in the data line, close to the first
  pixel.
- Put a 100 nF capacitor across the strip's 5 V and ground, at the strip.
  If the strip flickers when it changes colour, a larger electrolytic
  across the same two points helps; Adafruit suggests 500 to 1000
  microfarads.
- Connect ground first and disconnect it last.

#### panel

Boards with a display only (the list is at `PANEL`, under Sysop screens
above). On any other board there is no such plugin, no page and no command.
What follows is the Waveshare ESP32-S3-LCD-1.47's 1.47" ST7789 (1.1.0), the
first of them; where the 4.3B and the Touch-LCD-2 differ is further down. On
as shipped, portrait with the plug at the top, laid out like a phone's
status bar over two lists, top to bottom:

- The bar: the board's name, the address and port to dial, and the uptime
  with the SD card's free space, in turn, 3 s each with a fade between.
  With no network the address reads `no network` in red. While a caller is
  ringing the sysop it says `<handle> is ringing` instead, for as long as
  the ring lasts.
- The band: glyphs that show only while they are true, left to right: the
  SD card (always: filled with a card, hollow without, red when a card will
  not mount or a read failed), a bell while a caller rings (blinking), a
  letter while the sysop has unread mail, uploads waiting for approval, an
  open padlock while the backup window is open, a tower for the directory
  listing (green listed, amber waiting or held, red failing), a person
  while staff are on (red for the sysop, yellow for a co-sysop), a warning
  after a restart that was not clean (until staff have been on), and an
  hourglass after a slow pass in the last minute. Then the Wi-Fi antenna,
  which fills from the bottom with the signal (-90 to -50 dBm; green, amber
  and red on the same thresholds as SYS; all red when not joined), and the
  clock.
- A dot travelling along the rail under the band: the board is alive.
- `Callers 4/11`, counted as the directory counts them (a hidden sysop is
  not on), then who is on, the sysop's line first, with the rank mark and
  how long each has been on; past ten, the tenth row reads `+N more`. The
  rows the callers leave go to the recent logins, logoffs, pages and rings,
  newest first.
- The free heap and the calls today, and on a landscape panel the most
  lines busy at once since boot.
- The lights plugin's strip as a row of square LEDs, the same effect and
  colours at the same length, whether or not a strip is wired. A dimmed
  strip is drawn brighter than its figures would make it, because 10% on
  glass is a black a person reads as off.

In silent mode (`CONFIG board`, 1.1.0) the backlight goes off and nothing is
sent to the glass; when it ends the whole glass is drawn again, with what
happened meanwhile, and lit at its own Bright % once all of it is out.

Hidden and lurking staff never appear in the lists or as an event, and do
not light the person glyph. The letter follows the sysop's account, which
the panel learns when the sysop is first on after a boot. Everything shown
is a figure the board already keeps in RAM; the card's free space is the sd
plugin's figure, renewed once a minute.

**A new photo takes the glass** (1.2.1, every board with a display). When a
camera, the built-in one or a camera sat, files a photo of a kind `CONFIG
photos` shows (snaps and motion shots as shipped, timelapse frames not), the
panel shows it for one minute: the whole picture fitted inside the glass,
never cropped or enlarged, on a slate mat with a black keyline, `PHOTOS  NEW`
(`TIMELAPSE  NEW` for a frame) along the top, a violet strip under it that
shrinks as the minute runs out, and a caption with the kind's icon, the
camera's number and name, the caller who took a snap (not one hiding or
lurking just now, whom the glass would be announcing) and when it was taken
(`today 14:32`, `27 Sep 14:32`). In portrait the caption takes two rows, the
time on the second; a name or handle too long for the row is cut, the
handle first. A newer photo replaces it and starts the minute again, and the
one on the glass stays while the newer one decodes. A minute after the last
the status layout, or the skin, comes back whole. A tap ends it on a touch
board; a ring, or a `SHUTDOWN` counting down, ends it at once and the photo
does not come back after; silent mode shows none, and saves none up; a
panel its Sleep has darkened lights for the photo and sleeps again its Sleep
minutes after. A `CONFIG panel` save ends one that is showing. The picture
is decoded off the loop (the background runner), at 1/1, 1/2, 1/4 or 1/8 and
then averaged down, into PSRAM that is freed once the picture is on the
glass: 39 KB (the 1.47) to 188 KB (the Makerfabs) for a 4:3 photo, and a
30 to 68 KB ring for the decode only. A photo the decoder cannot draw is not
shown, and `PANEL` and the console say why.

`CONFIG panel` holds everything a board with another panel, or a panel whose
spec changes, would need to change, and every default is the board
profile's:

```
[plugin:panel]
enabled   = yes
skin      = status ; status, or a skin folder in the card's skins/ (1.1.2)
pin1_mosi = 45     ; the Pins page: SDA
pin2_sclk = 40     ; SCL
pin3_cs   = 42     ; -1 for a panel with CS tied low
pin4_dc   = 41
pin5_rst  = 39     ; -1 resets it by command
pin6_bl   = 48     ; -1 for a backlight that is always on
width     = 172    ; the glass with the USB plug up
height    = 320
xoff      = 34     ; where that sits in the controller's RAM, plug up
yoff      = 0
orientation = up   ; up | left | right | down: where the USB plug is
invert    = yes    ; an IPS panel is normally black
mirror    = yes    ; text back to front: flip this
colours   = BGR    ; RGB | BGR: red and blue swapped, flip this
spi_mhz   = 10     ; 10 | 20 | 40 (the panel's own limit is 62.5)
backlight = 60     ; percent, 0 dark
```

- **Skin** (`skin`, 1.1.2; `Panel skin` at 80 columns) is what the glass
  shows: `status`, the layout above, as shipped; or a skin, a folder of the
  SD card's `skins/` holding a picture (`background.jpg`, the glass's size)
  and a manifest (`skin.txt`) saying where the drive light, the activity
  light, the strip's LEDs, the status lines and the clock go. The board lights
  the LEDs over the picture as real lamps (the drive light in the skin's own
  style, pc, 1541, disk2 or breathe, from the same disk state as a wired one;
  the strip in the lights plugin's effect whether or not a strip is wired)
  and writes the chosen status lines in their rectangle. The row cycles
  through `status` and the skins on the card drawn for this glass's size, in
  name order, and keeps the one in the file even while it is not on the
  card. The skin is read and decoded on a task of its own, never the BBS
  loop; the status layout shows until it is ready, and again whenever it
  cannot be used (no card, no such folder, a fault in `skin.txt`, a picture
  of the wrong size or a kind the board cannot decode), with the reason in
  `PANEL` and the console, the line of `skin.txt` included. A skin that
  failed is read again at the next CONFIG save (any page), when a card comes
  or goes, or when a file for it arrives in the Skins area; never every
  tick. The format, the rules and the tool that checks them are
  [SKINS.md](SKINS.md). A skin also reaches the card through the BBS: the
  **Skins** file area (12 on a board with a display, 14 with a camera too;
  the sysop uploads, straight in, no approval) takes a skin as the pair
  `<name>.txt` and `<name>.jpg` over YMODEM, and CONFIG offers it once both
  are in. The controller is named by `PANEL` and `PLUGINS`; its
  row (Driver) gave its place to this one, the page being full.
- **USB plug** (`orientation`) turns the picture: where the USB plug is as
  you face the screen. `up` is portrait as shipped; `left` and `right` draw
  the landscape layout at 320 by 172 (the callers and the recent events in
  two columns, three caller rows, and the most lines busy at once added to
  the system row); `down` is portrait upside down. Width, Height and the
  offsets stay the glass as it sits with the plug up, and the panel works
  out the turn, the offsets on the other axis included, from them. A file
  written before this setting, which says `rotation`, is read as the plug
  position it meant (90 is right and 270 left on this glass).
- A window that runs past the controller's own 240 by 320 is refused at
  start, and `PANEL` says so.
- A save restarts the plugin like any other; a panel whose settings did not
  change stays lit through it. A new turn resets the panel and keeps it dark
  until the whole new picture has been drawn.

On the **Waveshare ESP32-S3-Touch-LCD-4.3B** (1.1.2, WS43B 1.0.0) the panel
is an 800 x 480 ST7262 on the S3's RGB bus, and the page is shorter, because
the bus, the size and the timing are the board's wiring:

```
[plugin:panel]
enabled   = yes
backlight = 100    ; 0 off, anything else on: the backlight has no dimmer
sleep     = 0      ; minutes with no tap before the backlight goes off; 0 never
```

- **Driver** names the controller, ST7262.
- **Light** (`backlight`) is on or off: the boost that lights the panel has
  an enable on the board's I2C expander and no dimming input.
- **Sleep min** (`sleep`, 0 to 240) turns the backlight off after that many
  minutes with no tap; a tap or a ring turns it back on. Silent mode keeps it
  dark whatever is tapped.
- The picture is drawn at 400 by 240 and shown at twice the size. It is the
  landscape layout grown for the glass
  (internal/tty-ux-panel-ws43b-2026-09-28.md): a taller bar with the rotating
  slot in the large face, `SHUTTING DOWN` or `CLOSED to callers` in the band
  while the board is in either state, two columns of a heading and six rows
  (`Callers n/m` on the left, `Calls n today` on the right), callers running
  on from the left column into the right before any are folded into `+N
  more`, a system row of free heap, peak and the chip's own temperature (the
  die, not the room), and the lights as a light bar across the foot.
- **A tap** on the glass (GT911 touch) turns the bar's slot to its next page
  at once and holds it ten seconds, long enough to read the address off it;
  on a sleeping panel the tap only wakes it. `PANEL` counts the taps.

**The Waveshare ESP32-S3-Touch-LCD-2** (WS2 1.0.0, a board pre-release) has
the same panel on a 2" 240 by 320 glass with touch and a camera, drawn to
`release-prep/ws2/tty-ux-panel-ws2-2026-09-28.md`:

- The width goes to whole handles in the lists and a longer uptime page
  (`up 3h 14m, 7.4 GB free`). The system row has three figures: the free
  heap (a memory stick), the calls today, and the chip's own temperature
  (a CPU), `41C`, amber from 65 and red from 75, `--C` with no reading.
- A camera glyph at the end of the band while a picture is being taken,
  the caller's or the timelapse's, and a caller's snap in the recent list
  with a camera icon. The timelapse's shots are never listed.
- The strip is round lamps, and the lights plugin ships on with no pin
  and the `switchboard` effect (a lamp a line in the caller's rank colour
  while anybody is on; dim steady lamps that flicker with real traffic
  while nobody is), since the glass is the only strip this board has.
- **A tap on the glass** turns the header to its next page at once (the
  board's own turns fade; a tap cuts). CONFIG panel's first row is
  **Sleep** (`sleep = 0`, minutes to dark, 0 never, as shipped) in place of
  Driver: after that long with no tap the backlight goes off, the panel goes
  on drawing, and a tap or a caller ringing the sysop lights it again. In
  silent mode a tap does nothing.
- The panel and the SD card share their SPI wires on this board. A panel
  band is never waited for behind a card command: it goes on a later tick.
  CONFIG lets the panel's MOSI and clock be the card's.

**Every panel, from 1.2.1** (internal/tty-ux-panel-load-line-2026-10-01.md):

- **A drive icon** sits right after the card in the band's row of glyphs: a
  small drive whose 3 x 3 light shows what the lights plugin's drive light
  is doing, at full level whatever its brightness: amber while the card is
  read or written, cool white for internal flash, dark at rest, blinking red
  for a storage error, each by the drive light's own style. Faint while the
  lights plugin is off or the style is `off`. No drive lamp in the foot any
  more; the 4.3B's and the Guition's light bars span it.
- **The rail under the header is a load line**, 2 px tall (1 on the 4.3B,
  doubled by the glass). Four times a second the panel reads how much of the
  time the BBS loop spent working and shows it as a shade: plain blue under
  15%, then blending through green, reached at 40%, to yellow just short of
  75%. A single pass of 25 ms turns it yellow for a second. Red, at 75% or
  for a slow pass, comes in at once rather than blending, is drawn thicker,
  and is held two seconds. The moving dot wears that colour and paints the rail behind it,
  so a lap of the rail (7 to 19 s, by the glass) is the last few seconds of
  load, newest just left of the dot. Grey means no reading yet, after a
  start, silent mode, a skin or waking from sleep. A busy strip effect
  slows the dot to half speed rather than stopping it.

A value out of range is logged and the default is kept. An upload with a bad value is rejected, so it never replaces a working config.

#### camera

Camera boards only (the Freenove ESP32-WROVER CAM, the AI-Thinker
ESP32-CAM, the Waveshare ESP32-S3-Touch-LCD-2 and the Waveshare
ESP32-S3-ETH). `SNAPSHOT`
takes a photo for a caller; the board can also take one of its own on a
timer (the timelapse), or on request from another plugin later (a motion
sensor). Bringing the sensor up, taking the frame, drawing the watermark and
writing the card all run on a worker task off the BBS loop, so a photo never
adds lag for anyone else on the board.

Once a boot, when the plugin first counts the photos on the card, it also
brings the sensor up and straight down again (no picture, no flash) to see
whether one answers; every snap looks again. The directory's camera badge
(announce's `camera` feature, ANNOUNCE.md) is sent only while one did.

```
[plugin:camera]
enabled    = yes
snap       = staff      ; who may take a photo, as shipped
photos     = all        ; who may see and download photos, as shipped
size       = vga        ; qvga | vga | svga | xga | hd | sxga | uxga | qxga, what the sensor gives
quality    = 10         ; 4 to 40, lower is better
names      = date       ; date | date+handle | by handle
watermark  = yes
flash_mode = off        ; off | pixel | pin, as shipped on the Freenove board
flash_pin  = 13
flash_lead = 0          ; ms the flash is on before the shot
tl_min     = 0          ; minutes between the board's own photos, 0 to 1440
tl_sec     = 0          ; and seconds, 0 to 59; both 0 is off, under 10 s is 10
pic_flip   = no
pic_mirror = no
pic_bright = 0          ; -2 to 2
pic_contrast = 0
pic_sat    = 0          ; saturation
pic_exposure = 0
pic_wb     = auto       ; auto | sunny | cloudy | office | home
pic_effect = none       ; none | negative | grey | red | green | blue | sepia
pic_levels = yes        ; Auto levels: stretch each photo to full black and white
pic_gamma  = 1.0        ; 0.6 | 0.7 | 0.8 | 0.9 | 1.0 | 1.1 | 1.2 | 1.4 | 1.6
```

- **Snap** and **Photos**: who may take a picture, and who may see and
  download what has been taken, `all | users | staff | co2 | co1 | sysop`.
  Staff and everyone, as shipped: a fresh board lets a photo be taken by
  staff only and seen by anybody. A caller told at login that the board has
  a camera, and that it also shoots on a timer, only when Snap is open below
  staff and Timelapse is running: nobody is invited to a feature closed to
  them.
- **Size**: the choices follow the sensor the board found (1.1.1): a
  GC0308 offers `qvga` (320x240) and `vga` (640x480), an OV2640 goes on
  through `svga`, `xga`, `hd`, `sxga` and `uxga` (1600x1200). Until a
  sensor has been brought up the board's own list is offered (`qvga | vga`
  on the Freenove, whose FNK0060 on the bench carries a GC0308, though
  Freenove document an OV2640). A size saved for a bigger sensor is kept
  in the file, and the snap uses the largest this sensor gives, logged
  once (`camera: size uxga is more than the GC0308 gives; using vga`), so
  a camera swapped back gets its size back. CAMERA names the sensor
  (`Sensor GC0308, up to vga`, or that none was found, or that none has
  been looked for yet) and the size in use.
- **Quality**: JPEG quality, 4 to 40, lower is better (the sensor's own
  scale). 10 as shipped (12 before 1.1.1), which an OV2640's frame buffer
  holds at UXGA; a frame that does not come whole twice running is tried
  two steps lower and the board logs it. A photo encoded again for the
  watermark or the correction is encoded at 100 minus this, 90 as
  shipped, so the re-encode never costs the sensor's quality back.
- **Names**: how a caller's photo is filed.
  - `date`, as shipped: `SNAP-20260924-171204.JPG`.
  - `date+handle`: `SNAP-20260924-171204-quantumrob.JPG`.
  - `by handle`: `quantumrob/SNAP-20260924-171204.JPG`, one folder a caller.
  A guest's folder or file name is prefixed `guest-`. The board's own shots
  (the timelapse) are always `timelapse/TL-20260924-171200.JPG`, whatever
  Names says. A handle is cut to 19 characters and stripped of anything FAT
  cannot hold; an empty one becomes `caller`.
- **Watermark**: board name, date and who in the bottom right corner, and
  the µnleashed wordmark in the bottom left (the site's own drawing, white
  blended in at 37.5%, the text's height; left out when it would come near
  the text, which at QVGA it usually does). On by default, both together;
  when
  it cannot be drawn (no codec, or a bad frame) the photo is saved unmarked
  rather than not saved at all.
- **Retention is `CONFIG photos`' since 1.2.0** (`photos_keep`,
  `photos_max`, `photos_floor`, `photos_tl_keep`, `photos_tl_max`, in the
  core keys above), the rules unchanged: callers' own photos (the Photos
  folder and its handle folders, counted as one group) are kept 30 days and
  200 photos as shipped, 0 being forever / no limit (a file area lists 254
  rows at most, so a folder kept under that stays listable whole). The
  floor, empty as shipped, is a tenth of the card, 512 MB at most; a number
  is exact. While the card is under it, the oldest photos are removed to
  make room, the timelapse's before the callers'. **It applies to every
  camera's photos** since 1.2.0-link.15, a camera sat's included: the board
  prunes Photos itself, in the background, after any picture is filed, when
  a camera starts, when these settings change, and once a day. A sat's
  `motion/` pictures (`MO-`) are the board's own shots too: kept by the
  timelapse's days and count until they have settings of their own, and
  first to go for the floor. A sat, like the built-in camera, takes no
  picture while the card is under its floor. **Nothing that is
  not exactly a photo a camera wrote** (`PREFIX-YYYYMMDD-HHMMSS.JPG`, its
  own prefix or a system folder's) is ever counted or touched, so a sysop's
  own files on the card are never at risk. If removing every photo the camera owns still would not
  reach the floor, none of them is removed for it: `SNAPSHOT` is refused
  instead (`The card is too full for another photo.`) until space is freed
  some other way.
- **Flash**, **Timelapse** and **Picture** are pages of their own: a plugin
  page holds twelve rows and the camera has more settings than that.

**Flash** (its own page):
- **Mode**: `off`, as shipped (the Freenove board has no pixel of its own);
  `pixel`, where the shot borrows the lights plugin's drive light (or, with
  no drive light running, the camera's own pixel on Flash pin) and drives it
  full white; or `pin`, where Flash pin is driven high for the exposure, for
  an LED, a relay or a flash unit.
- **Pin**: the GPIO for `pin` mode, or for the camera's own pixel in `pixel`
  mode when there is no drive light to borrow. -1 is none. **It may share
  its GPIO with the lights plugin's drive pin, and only in `pixel` mode**:
  the flash then *is* that pixel going white, so nothing is really
  contending for the wire. In `pin` mode the two cannot share (Rob: "In pin
  mode they can't share"), and `CONFIG` refuses the pin the ordinary way,
  held by whichever plugin claimed it first.
- **Lead ms**: how long the flash is on before the shutter, 0 to 1000. A
  pixel flash adds about 40 ms of its own on top, one more frame reaching
  the strip.
- In silent mode (`CONFIG board`) the flash never lights, in either mode:
  a snap still works and the photo is taken without it, with no lead. A
  flash already lit when silent mode starts goes out at once.

**Timelapse** (its own page): the board's own photos, on a timer.
- **Every min** and **and sec**: the time between shots, up to 1440 minutes
  (a day). Both 0, as shipped, is off. Minutes and seconds rather than one
  figure because a form's number stops at 65,535 and a day is 86,400
  seconds. Anything under 10 seconds in all is taken as 10: the sensor has
  to come up and take a frame each time, which is a second or two by itself.
- The timelapse's own retention is `CONFIG photos`' (`photos_tl_keep`,
  `photos_tl_max`, 7 days and 200 shots as shipped): a group separate from
  callers' photos, so a fast series can never crowd out what callers took.
Timed photos go in `Photos/timelapse/`, area 13 below, never inside Photos
itself.

**Picture** (its own page): the sensor's own adjustments, `0`/`no`/`auto`/
`none` as shipped throughout, and the board's own correction.
- **Flip** and **Mirror**: upside down, and left-right mirrored.
- **Bright**, **Contrast**, **Colour** (saturation) and **Exposure**: -2 to
  2 each. On a GC0308 the board writes all four to the sensor itself
  (1.1.1): its driver has no brightness at all. Brightness is the luma
  offset (0xB5, 16 a step), contrast 0xB3, colour 0xB1 and 0xB2 (16 a
  step either side of 0x40), and exposure the auto exposure's target
  (0xD3, 72 as shipped, 12 a step: 48 to 96).
- **Levels** (Auto levels): `yes` as shipped. Every photo is stretched so
  its darkest half percent is black and its brightest half percent white,
  a channel at a time, which also takes out a colour cast; each channel
  stays within 32 of the three's common points, so a green lawn is not
  turned grey. A flat frame is never stretched more than about five times.
- **Gamma**: `1.0` as shipped, changing nothing. Lower darkens the middle
  tones, which is what a washed-out sky wants; higher lightens them.
- Levels and Gamma work on any sensor. They run on the camera's worker
  before the encode, from a 768-byte table built from a histogram of the
  frame, never a second copy of the picture: a GC0308's raw frame is read
  once for the histogram, an OV2640's JPEG is decoded at an eighth of its
  size for it and then re-encoded, as the watermark does.
- The camera comes up from cold for every photo, so frames are thrown
  away until the sensor has settled rather than the three it used to get:
  a GC0308 until its own frame average meets its target (up to 2.5 s), an
  OV2640 until its exposure and gain hold still for two frames, four at
  least (up to 1.5 s), which also gives its white balance time. Every
  automatic control is switched on at each bring-up (exposure, AEC2, gain,
  white balance and its gain) with White choosing the mode, and on an
  OV2640 its own lens shading, raw gamma and pixel corrections. The first outdoor
  photo on the bench was taken before the exposure had moved at all, which
  is why it was white and why Exposure seemed to do nothing.
- **White**: `auto | sunny | cloudy | office | home`.
- **Effect**: `none | negative | grey | red | green | blue | sepia`.

**Per-caller limits.** Ten photos an hour and twenty a day, each a rolling
window (the oldest one ages out rather than the count resetting on the
clock's hour or day), so a refusal names the real time the next one is
allowed rather than "wait until midnight". The sysop is exempt. Kept in RAM
only, so a reboot forgets them; a `CONFIG` save does not, since only a
restart of the board clears the count. An account is counted by its handle,
and a rename carries the count to the new one so it cannot be used to start
again. A guest is counted by address **and** by the handle they typed,
whichever is tighter, so a guest cannot get around the limit by reconnecting
under another name or from another address alone.

**The download offer.** After a caller's own snapshot, if they are still on
the line, may download from Photos (the Photos area's own level, not just
Snap), and the transfer engine is free, they are asked `Download it now?
[Y]es [X]modem [N]o`: `Y` is YMODEM, `X` plain XMODEM, anything else leaves
it where it is. If somebody else is already transferring, they are told so
and where to find it instead. The board's own shots are never offered:
nobody is waiting on those.

**Photos (area 12)** and **Timelapse (area 13)**, above the eight
configured file areas and the board's own three (Screens 9, Logs 10,
Backups 11). On any board with a camera, built in or a satellite on the
link (1.2.0), and shown only while one is running. Their levels are the
camera's own settings (Snap, Photos and the plugin's admin level; with a
built-in camera and a satellite both, the more open of the two), never a `files` area's `read | up | down |
del` line, and `CONFIG files` does not offer them. Seeing and downloading
follow **Photos**; uploading is the sysop alone, always (a caller adds a
photo only through `SNAPSHOT`, never by uploading one); removing follows the
camera plugin's `admin` level, `sysop` as shipped and set the same way as
any other plugin's. A caller's `by handle` folder lists one level down, as
`handle/name`, the same as any listing walks a folder.

**On the Freenove ESP32-WROVER CAM**, `CONFIG` refuses a pin the board has
already wired to something, the same way it refuses one another switched-on
plugin already holds: the PSRAM chip select and clock (16, 17), the
console/CH340 that flashes the board and carries Improv (1, 3), the SD
card's SDMMC lines (2, 14, 15), every wired camera data and control line
(4, 5, 18, 19, 21, 22, 23, 25, 26, 27, 34, 35, 36, 39), and GPIO12, a
strapping pin that stops the board booting if it is pulled high at reset.
What is left for a sysop to wire up is **13, 32 and 33**: 13 is the flash
pin as shipped (with Flash mode off), and 32 and 33 are the serial bridge's
default RX and TX, free for the flash or anything else while that plugin is
off.

**On the AI-Thinker ESP32-CAM** (ESPCAM), the same rule refuses the PSRAM
(16, 17), the console (1, 3), every camera line including its power-down
pin (0, 5, 18, 19, 21, 22, 23, 25, 26, 27, 32, 34, 35, 36, 39) and GPIO12,
the flash-voltage strap. The card runs over SPI on the slot's own lines
(CS 13, MOSI 15, CLK 14, MISO 2), which are the `sd` plugin's settings, so
CONFIG names the `sd` plugin as their holder. That leaves **4 and 33**: 4 is
the board's bright white flash LED, the camera's flash pin as shipped with
Flash mode off, held low from the first instruction so it never lights on
its own; 33 is the small red LED (lit when the pin is low), which is the
board's activity LED. The serial bridge ships with no pins on this board.

GPIO 0 is the ESP32-CAM's camera clock, so this board has **no BOOT
button** for the firmware: the BOOT-hold password and factory resets are
off, and the backup window's `Button` is -1 (CONFIG backup says so on that
row). A backup window button can still be wired to a free pin. To flash
an ESP32-CAM, **take the SD card out first** and put it back after: GPIO2
is both the card's MISO and a download-mode strap, and a seated card holds
it high at reset, so the board boots its old firmware instead of taking
the new one.

#### link

1.2.0. The board's end of the µnleashed link, ESP-NOW to devices beside it
(a camera satellite, a door sat). [LINK.md](LINK.md) is the whole of it.
Off as shipped; `[plugin:link] enabled = yes` or CONFIG link turns it on,
and the radio starts with it. It has no settings of its own beyond the
levels.

| Command | Who | What it does |
|---|---|---|
| `LINK` | staff (the plugin's read level) | The paired devices, one row each: number (from 1), name, kind, up or down, the signal as the board hears it, and at 60 columns and wider when it was last heard, whether its code was checked, and for a shared satellite how many boards share it and which owns it, with the other boards under it. **LINK is the sysop's radio and pairing tool; SATS is what the satellites are doing, for anybody.** Then frames in and out, retries, drops by reason, the time the board spends on each frame (average and worst) and how full its two receive rings have been (the loop's and the picture fragments'). Says so when a device has dropped to the slower radio rate after failed sends, and when all 8 pairings are taken. |
| `LINK PAIR` | sysop | Opens pairing for 2 minutes. Put the device in pairing mode (a satellite with no pairing is in it for 5 minutes after it boots); when it answers the board asks `Pair door "shelf" 02:00:00:00:1a:2b, code 4821? (y/N)`. Y pairs it, and the board then asks whether the device shows the same code, which a device prints on its serial console: Y there marks the pairing checked. Q stops. |
| `LINK FORGET n` | sysop | Forgets pairing n (numbered from 1, as LINK lists them). A satellite that is up is told first, so it frees this board's place; one out of reach keeps counting this board until its owner revokes it or it is reset. The device has to be paired again. |
| `LINK NAME n name` | sysop | Renames pairing n: one word of up to 16 characters, not a name another camera has, because `SNAPSHOT name` takes one word. |
| `LINK SHARE n` | sysop, the satellite's owner | Lets one more board pair with satellite n for 2 minutes: run `LINK PAIR` on that board then. A satellite takes 5 boards at most, all on one Wi-Fi channel. Only the board that paired it first (its owner) may. |
| `LINK REVOKE n board` | sysop, the satellite's owner | Takes another board off satellite n; board is its number under n in LINK, or its name. That board is told. |

**CONFIG sats** (sysop, 1.2.0; also `CONFIG satellites`): each sat as a button (`Camera 2  garden  awake  shared by 3, owner`), then Pair a satellite (runs LINK PAIR), Default camera (opens CONFIG photos), and the Wi-Fi channel. **CONFIG sat <name>** opens one sat's page directly (any case; `No sat called x.` otherwise). A sat's page sets its **name** (one word, unique), its **camera number** (auto, or 2 to 9) and whether this board **receives its timelapse** and **its motion** pictures (snapshots always come), and shows its type, status, signal, owner and the other boards. A camera sat's page has **Camera settings**, the camsat plugin's page (size, sleep, timelapse, motion and the rest; every camera sat this board owns runs them, and a sat another board owns runs its owner's); `CONFIG camsat` still opens it, unlisted. Share (the owner) and Unpair leave CONFIG, ask `(y/N)` on the sysop's screen, and on Y run LINK SHARE or LINK FORGET. What this board receives goes to the satellite at once.

**The CONFIG names for cameras and sats** (Rob, 2026-09-28: one word per thing): `CONFIG photos` is the photo system (the default camera, the limits, the retention, and on a board with a display whether a new photo shows on the panel, 1.2.1), `CONFIG camera` the built-in camera's hardware, `CONFIG sats` the list, `CONFIG sat <name>` one device. `CONFIG cameras` and `CONFIG camsat` still open their pages, unlisted.

**Two cameras in the same second** (1.2.0): the built-in camera and a camera sat stamp a picture the same second (every timelapse slot starts on the same second for both). The second is filed under the next second's stamp, up to five seconds on, never over the first; only if all six names are taken is it refused, as before.

Pairings are kept in `p/link/peers` on the user partition and are not in a
backup: a restored board pairs its devices again. SYS and HARDWARE have a
`Radio link` row for staff (`on, ch 6,` and how many devices are up).

#### hamradio

1.3.0. Packet radio callers through an RS-232 TNC in KISS mode; the board
runs AX.25 itself. On every board but the AI-Thinker ESP32-CAM, which is
built without it. Off as shipped, and no calls with `lines = 0`. HAM.md has
the wiring, the keys (`call`, `tnc`, `init`, `rx`, `tx`, `baud`, `lines`,
`cols`, `air_window`, `air_paclen`, `air_txdelay`, `air_persist`,
`air_slot`, `air_duplex`, `beacon_text`, `beacon_min`, `third_party`) and how
a radio caller logs in: by callsign and five letters of the account's RF
pass, or as a guest named by the call; never staff.

| Command | Who | What it does |
|---|---|---|
| `HAM` | staff | The TNC (model, in KISS or starting), frames in and out, bad frames, KISS errors and frames lost for want of room, and each radio line: the station, its link state, its node, frames resent. |

Over radio: no echo, no effects, no bells, CR line ends, 16-row pages; no
file transfers, no `PROFILE`, no `PASSWORD`; with `third_party = no`, no
`CHAT`, `MAIL`, `FORUMS`, `PAGE` or `UPLINK`. WHO, NODES, DASH and LAST
show the terminal as `Radio`.

#### doors

1.2.0. Doors run on a door sat, another device on the link (LINK.md,
"Family 2"). The board hands a caller over with one line saying who they
are, what terminal they have and how long they have left, and takes them
back. Off as shipped; needs the link on.

| Command | Who | What it does |
|---|---|---|
| `DOORS` | users | The doors the door sats on the air offer, numbered. One HELP row with UPLINK: `DOORS \| UPLINK`. |
| `DOORS n` | users | The same as `UPLINK n`. |
| `UPLINK` | users | The same as `DOORS`. No shortcut letter. |
| `UPLINK n` | users | Goes into door n: `--> Uplinking to shed...`, then `--> Home is Ctrl-C three times.` Everything typed goes to the door, and everything it sends comes to the terminal as it is. Back at the prompt, with `--> Back home.`, when the door finishes (its own words first), when the call's time runs out (the door is told with fifteen seconds left and has ten to save; `--> Time's up.`), when the sat goes quiet (`--> Lost the signal.`), or on **the home key: the break key three times within a second and a half** (Ctrl-C on a PC terminal, RUN/STOP on PETSCII), which always works. |
| `UPLINK name` | users | Goes into the door of that name, or to the sat of that name: straight in when it has one door, its doors listed when it has more. Any case. A door's name is tried before a sat's. |

#### forums

Each forum is one `topic` line in `[plugin:forums]`, `topic1` to `topic16`, and
`CONFIG forums` has a button for each, with the seven parts as fields:

```
[plugin:forums]
enabled = yes
topic1 = general | General | Anything goes
topic2 = news | News | From the sysop | all | co1 | users | sysop
```

The parts are `key | name | about | read | start | reply | mod`. The key is the
forum's folder on the card (letters, digits, `_` and `-`, up to 12), the name
up to 24 characters and the about line up to 40. `start` is who may open a
subject and `reply` who may answer one, so the second line above is staff
posting news that any account may answer. A level left out falls back: read
and reply to the plugin's `read` and `write`, start to that forum's own reply,
mod to the plugin's `admin`.

#### info

The ten information pages. `page0` to `page9` in `[plugin:info]` hold each
page's title and who may read it; the text is written on the board with
`INFO n EDIT`, up to 1,536 characters. `CONFIG info` has a button for each.

```
[plugin:info]
page0 = House rules          ; a title of up to 24 characters
page1 = Staff notes | staff  ; and who may read it, else the plugin's read level
```

### [access] matrix

Every line after `[access]` is a matrix row until the next `[section]` line, so no `key = value` line may follow it there. `X` = allowed, `-` = denied. The SYSOP column is for reference only, since the sysop always has everything. Rows you leave out keep the defaults shown here.

```
[access]
# permission   SYSOP  CO1  CO2
NODES          X      X    X
KICK           X      X    -
BROADCAST      X      X    X
SNOOP          X      X    -
TIME           X      X    X
BANS           X      X    X
UNBAN          X      -    -
HIDE           X      X    -
NOLIMITS       X      X    X
DASH           X      X    X
USERS          X      X    -
```

| Permission | Grants |
|---|---|
| `NODES` | `NODES`, caller IPs in `LAST` |
| `KICK` | `KICK` |
| `BROADCAST` | `BROADCAST` |
| `SNOOP` | `SNOOP` |
| `TIME` | `TIME n +/-m` |
| `BANS` | `BANS` |
| `UNBAN` | `UNBAN` |
| `HIDE` | `SHOW`, `HIDE`, `LURK` |
| `NOLIMITS` | no idle hangup, no per-call or per-day limit |
| `DASH` | `DASH`, `DASH n` |
| `USERS` | `USERS`, `USER ADD/EDIT/DEL`, private fields in `WHOIS` |

The boot log prints each level's permission bits (`cfg: sysop on  co1 off perms 0x7bf ...`) so you can confirm what loaded. A bad row is skipped at boot and the rest is used; a `CONFIG` save or a restore refuses a file that has one, naming the line.

`flashall` and `uploadfs` rewrite the storage partition, which holds the screens. The live config and the accounts are on `userdata` and the caller log is on `logs`, so neither is touched. A backup is still worth having before a big change, and it is the only way back if you move a partition, because that needs a full erase.
