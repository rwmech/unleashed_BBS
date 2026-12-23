<!--
µnleashed BBS: CLAUDE.md

Design history and current state of the project, kept for contributors and AI assistants.

Copyright 2026 - Robert Mech
License: GNU General Public License v3 or later
SPDX-License-Identifier: GPL-3.0-or-later

Documentation for µnleashed BBS, part of the same distribution as the
source. See the LICENSE file for terms.
-->

# µnleashed BBS: project context

Read README.md for layout and build, COMMANDS.md for every command and setting, USERS.md for accounts, BACKUP.md for the backup window, SCREENS.md for screen rules. This file is the design history and current state. Keep it current with every build and decision.

## What this is

µnleashed BBS (ASCII: `unleashed`; repo github.com/rwmech/unleashed_BBS, public from 1.0.0) is a telnet BBS framework hosted on an ESP32 that grows into an "IoT terminal server". The name is about electronic freedom: real hardware reachable without a web browser. Don't brand it to the ESP32, and remember that UCBBS/µCBBS clashes with the 1990 C64 program Ultra-Com BBS. A C64 dials in through TeensyROM (Swiftlink/Ethernet emulation at $DE00). PC callers use SyncTERM, PuTTY or telnet. The core is minimal; everything else bolts on as plugins.

Prior art check (done, corrected 2026-09-24): no BBS software ran on an ESP32 that we found, but espbbs (github.com/snazzware/espbbs) runs a small telnet BBS on an ESP8266, about four callers. So never claim "the only BBS on a microcontroller"; the site's /different page says so openly and names it. ESP32 only shows up client-side (Zimodem, Meatloaf). No native Home Assistant client exists for the C64 (HomeTo64 needs an Ultimate 64 REST API). This is open ground.

## Settled decisions

- **Core value: the microcontroller is the point** (Rob, 2026-09-29: "I
  know I can do all this on a RPI, the microcontroller is what makes this
  not a computer. So this is a core value to the project."). BBS logic
  (logins, accounts, policy, screens, features) lives on the
  microcontroller: the core, or ESP32 sats. A Raspberry Pi or any computer
  is never required, and core work is never offloaded to one.
  - A Pi may exist only as an optional, purpose-built **space station**
    for one big job (a packet-radio gateway, a large door system), talking
    to the board over ESP-NOW through a small ESP32 **docking radio** on
    its USB, like any other paired device.
  - For ham radio the Pi is only the radio's modem (Direwolf, linbpq).
- **Displays require an ESP32-S3** (Rob, 2026-09-29: "any displays
  require an S3, done"). The panel, the gallery, skins and the new-photo
  auto-show are S3-only, behind `BBS_HAS_LCD`. No screen code for the
  classic ESP32 boards. S3-only list so far: displays, SSH, Ethernet (the
  ETH board), the voting booth, full-resolution OV5640 with autofocus.
  A feature that's S3-only is left out of the base build entirely, not
  just switched off, because a switched-off plugin still costs flash and
  its statics.
  **But S3-only features are still shown on the base ESP32, greyed out, with
  an upgrade note** (Rob, 2026-10-01: "the display screen stuff can still be
  shown on the ESP32 Base, but grayed out and maybe a plug to show that an
  esp32-s3 upgrade gets more features. we want to push for ESP32-S3
  everywhere but still have unencrypted cheap ESP32 bare with as much
  features as possible"). The code stays out; the sysop's menus still show
  the setting dimmed with one line such as "Display colours need an ESP32-S3
  board with a screen" (CONFIG theme's panel colours, SSH in CONFIG network,
  the panel page). Strings only, a few bytes of flash and no RAM. Sysop
  screens only, never a caller's, and never nagging. The base ESP32 keeps
  every feature it can run.
- **Extras go on sats, not in the core** (Rob, 2026-09-29). The core
  carries what a BBS must have. Heavier extras (credits, the voting
  booth, games) run on a **features sat**, a second cheap ESP32 that is
  both a door (UPLINK) and an orbiter. The board pays once, in 1.3.0, for
  a small interface:
  - EVENT: board to sat, call figures;
  - PUBLISH: sat to board, a screen file;
  - GRANT: sat to board, minutes or a snap; off by default, capped and
    logged.

  Open: whether oneliners and top 10 stay in the core (cheap, file-based,
  core BBS identity; my recommendation) or go on the sat. Plan:
  release-prep/plans/features-sat-plan-2026-09-29.md.
- **Rule no. 1: the online experience without lag is paramount** (Rob,
  2026-09-24). Nothing a feature does may stall the callers who are not
  using it. Slow work (a JPEG encode, a card scan, a restore, a network
  call) runs outside the cooperative BBS loop or in slices small enough to
  vanish, and a feature that makes somebody wait shows them it is working
  (the fx spinner) rather than freezing the board. Every feature that can
  take time is measured against SYS's loop worst and slow-pass count before
  it ships; a regression there is a blocker, not a note.

- PlatformIO on ESP-IDF 5.3.1, pinned `espressif32@6.9.0`. ESPHome dropped. The Espressif VS Code extension is disabled for this workspace (it fights PlatformIO).
- Reference target: bare ESP32-WROOM-32E, Bluetooth off (520 KB SRAM, ~180 KB usable DRAM, 4 MB flash, no PSRAM). The core is sized for it; plugins declare their own needs.
- **Build for the smallest part, run on the bigger ones** (Rob's framing: a VIC-20 design that also runs on a C64, a C128 and an Amiga). The WROOM is the floor, and sizing to it is what produced the 40 column layouts, the static allocation, the 6,000 byte session and the habit of measuring rather than assuming. Every one of those makes the board better on a larger part, not merely possible.
  The reverse never works. Build for an S3 and hope it squeezes onto a WROOM and you find out at link time, which is exactly what happened at sixteen nodes.
  **Two cores and on-chip Wi-Fi are a requirement, not a preference** (Rob). The loop is pinned to core 1 because Wi-Fi and lwIP own core 0, and that split is what keeps the radio's work off callers' latency; a single core would run but not run well, and fixing it properly means restructuring the core rather than changing a setting. That rules out the C3, C6, S2 and H2 on cores and the P4 on having no radio at all, leaving the ESP32 and S3 families. See [ESP32_BOARD_CHOICE.md](ESP32_BOARD_CHOICE.md).
  An ESP32-S3 with PSRAM is the upgrade path if more RAM is ever wanted: same dual core split, and PSRAM can take large statics off internal DRAM.
  **Corrected 2026-09-24 from primary sources** (`internal/board-waveshare-s3-lcd147-2026-09-24.md`): `CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY` alone only moves lwIP's, Wi-Fi's and a few IDF libraries' zeroed statics; our session pool moves only with `EXT_RAM_BSS_ATTR` on its own declaration. And **more RAM does not raise the caller count**: `LWIP_MAX_SOCKETS` is capped at 16 in IDF 5.3.1 on every chip, so ten caller lines is the ceiling on an S3 too until the socket limit moves. The S3's static data limit is measured differently as well: `_bss_end - 0x3FC88000` against 341,760, with IRAM sharing the same memory. **Not the P4**, which has the most SRAM of the family at 768 KB and no integrated Wi-Fi at all: Espressif's own answer there is a second chip as a wireless companion, which is two chips and a host protocol for a board whose whole premise is telnet over Wi-Fi.
- **A board profile has its own version beside the core's** (Rob,
  2026-09-24: "version the S3 slightly different, like S3 board version
  x.y.z since we have the core versions and s3 versions that compile
  different"). `BBS_VERSION` is the core, shared by every build and bumped
  as always; a board build adds `BBS_BOARD_TAG` and `BBS_BOARD_VERSION`
  (the S3 starts at "S3 1.0.0") and shows both wherever a version shows,
  as `1.1.0 (S3 1.0.0)`: ASCII, because a middle dot cannot be shown on a
  C64 or a plain ASCII terminal. The reference ESP32 build shows the core
  alone. The board version moves when board-only code changes. Announce
  keeps `version` as the core for the directory's update arrow; the site
  shows each board's current build on the installer and the tested-boards
  page, read from each image set's `version.txt`.
  **Releases:** a plain `vX.Y.Z` tag is a full GitHub release; a suffixed
  tag (`v1.1.0-dev.8`) is a pre-release. The site serves each board from
  the latest full release that carries it, and a board no full release
  carries (the S3 until 1.1.0) from the newest pre-release, labelled
  preview. Either tag still needs Rob's go.
- **Screens are designed for 40 AND 80 columns, not pinned to the C64**
  (Rob, 2026-09-24: "we cant keep pinning every screen to the C64, it
  needs a 40/80 on most of these"). This overrules the 1.1.0 UX report's
  "the form stays a 40-column card at 80 and 132". Forms, CONFIG pages,
  DASH and lists get a layout per width: the 40-column one for PETSCII-40,
  a wide one for everything else (ANSI, PETSCII-80 and plain ASCII are all
  80 wide). A field has its 9-character label for 40 and a longer one for
  80. New screens are specified at both widths from the start.
- **Who calls in: the legacy serial community, not one machine** (Rob, and worth holding on to because it is easy to drift from). 8086 boxes, 6502 machines, a VT220 on a serial line, and everything in between. The C64 through TeensyROM is one caller among them and gets attention because PETSCII and 40 columns are the tightest constraints, not because it is the target. A design argument that rests on what a C64 can do is the wrong argument: the right question is whether a feature works across the range and degrades sensibly for the machines that cannot take all of it. File transfer is the live example, where the answer is to offer XMODEM, YMODEM and ZMODEM and let a caller use what their machine handles.
- **GPL v3 or later, both repositories, from 2026-09-24** (Rob: "make this
  v3 now across the board ... no benefit to keep gpl v2+"). Firmware from
  1.1.0-dev.11, the directory site from 1.2.2. Rob holds the whole
  copyright, so it was his to change. The reason is the Apache-2.0 code
  the firmware links (ESP-IDF, espressif/mdns, and esp32-camera to come):
  Apache-2.0 combines cleanly with GPLv3 and not with GPLv2. Every SPDX
  line is `GPL-3.0-or-later`; `tools/release.py` and `make test` in
  `host/` refuse a GPL-2.0 SPDX line, so a file added on an old header
  fails. Older entries in this file that say v2 are history and stay.
- C++ for core and hardware. Lua only for doors later. Static allocation, no heap in the BBS loop (exceptions: temporary inflate buffers during a backup upload).
- 10 caller nodes (6 until 0.17.0, briefly 16), a busy line session (the caller past the last node: detection, busy screen, 10 s countdown), a hidden sysop node. Overflow callers get `BUSY` and a drop. Socket budget 24.
- **The real static RAM ceiling is 180,736 bytes**, and it is in the linker script, not on any datasheet: `memory.ld` sets `dram0_0_seg` to `org = 0x3FFB0000, len = 0x2c200`, and `sections.ld` asserts `_bss_end` stays inside it. Measure with `_bss_end - 0x3FFB0000`. **PlatformIO's RAM percentage is against 327,680, so multiply it by 1.81 to get the truth: 55% on its scale is the wall.** At 0.17.2 the board is at 146,732, which is 81% of what it actually has and 44.8% of what PlatformIO claims.
  **At 0.21.1 it is 175,856, which leaves 4,880 bytes.** Measured off the ELF on 2026-09-22 (`_bss_end` = `0x3ffdaef0`), not read off PlatformIO, which calls the same build 53.7% and looks like half a board of room. The headroom was 34,360 two days earlier: forums, the composer and the per-session buffers spent 29 KB of it. **4,880 bytes is 406 bytes per session across the twelve slots**, so anything new that wants per-session state is now an arithmetic question before it is a design question, and the answer is usually to put it in `s.compose` or in one static guard rather than in an array of twelve. This figure is the reason to re-measure at every milestone rather than at every crisis: the 8,200 byte overflow that cost a build cycle was predicted and shipped anyway because nobody had the current number to hand.
- **A `Session` is 6,980 bytes** (measured 2026-09-22). It was 5,716 before the forums work and 6,000 in the oldest notes here. The composer's `compose[1153]` is most of the growth, and it is per session, so it cost 13,836 bytes across the twelve. **Every byte added to a Session costs twelve**, which is the number to have in mind before adding a field to it. Earlier figures in this file and in the commit history say 6,000 and are 5% pessimistic; the shape of the arithmetic is unchanged.
- **`CONFIG_LWIP_MAX_SOCKETS` was silently 10, and that was self-inflicted.** IDF 5.3.1's Kconfig is `range 1 16, default 10`, and a value outside the range in a defaults file is **discarded rather than clamped**. Block A "raised" it from a working 16 to 24, so the board got 10. The listener, mDNS and SNTP take three, so seven callers filled a board advertising sixteen and the eighth `accept()` failed. Now 16, which is the hard maximum. **The node count was never really RAM-bound, it was socket-bound**, and sixteen sockets is what makes ten caller lines the honest number.
  The lesson generalises: a setting that is out of range does not warn, it reverts, and the generated `sdkconfig.esp32dev` is the only place the truth appears. Check it after changing a default.
- **Sixteen nodes did not fit, and the way it failed is worth remembering.** A `Session` is 6,000 bytes, so eighteen of them was 108,000 bytes of static RAM, and the link failed with `dram0_0_seg overflowed by 104 bytes`. The number that matters is not the 320 KB of SRAM the part advertises: it is what is left for statically allocated DRAM after the ROM and the radio have taken theirs, and PlatformIO's RAM percentage is measured against the larger figure, so it read 54.9% while actually being over. Ten nodes is twelve sessions and 72,000 bytes, which leaves room for the transfer buffers and what follows them.
- Over half a session is its output buffer, `BBS_TL_BYTES` at 3,072. That is the first dial to reach for if RAM is ever short again, and the reason it is 3,072 is that a PETSCII form redraw is about 1.2 KB and a smaller buffer once dropped output for a C64 caller typing ahead.
- One dial-in port, 6400. Connect-time terminal detection: settle 300 ms (a telnet client that speaks IAC first gets character mode negotiated and an immediate probe; this fixed PuTTY's line-mode "[3;20R" leak), CPR probe with UTF-8 test glyph, else PETSCII/ASCII key prompt, then 40/80 columns for PETSCII.
- Security posture: plaintext telnet accepted (the C64 side cannot encrypt). Staff passwords in `system.cfg`. `BYE <password>` elevates; a wrong one is a plain logoff and counts toward an IP ban (3 in 15 min = 15 min). No TOTP, no email codes.
- Staff: one sysop (hidden node, all permissions), co-sysop 1 and 2 (stay on their node, permissions from the `[access]` matrix in `system.cfg`, `NOLIMITS` is a matrix row). Rank: KICK/SNOOP only on lower levels.
- Storage is split by who owns it (0.14.0). `storage` holds the screens and is the only partition `uploadfs` rewrites, because PlatformIO writes the LAST spiffs partition and `storage` is kept last on purpose. `userdata` holds `users.txt`, `system.cfg` and `<user>/p/<plugin>/`, so accounts, config, chat mail and the announce token survive a reflash. `logs` holds the caller log. The backup zip still carries `system.cfg`, `users.txt` and screens as one file, and `ziparc::livePath` routes each entry back to the partition it belongs on. `syscfg` seeds `userdata/system.cfg` from the shipped copy once on a blank board, otherwise a fresh board has no sysop password and can never have staff. Paths: `plat::fsBase()` screens, `plat::userBase()` user data, `plat::logsBase()` logs; plugin free space is measured with `plat::userInfo`.
- Backup window: BOOT button (GPIO0) while the sysop is logged in opens HTTP on `backup_port` for `backup_window_minutes`. Download needs no confirmation and redacts passwords as `***`; upload is staged, validated, and applied only after the sysop's Y. HTTP runs inside the BBS select loop (no httpd task, saves 27 KB flash, host-testable).
- Commands: C3 is a command registry (verbs, shortcuts, permission, help, handler) that plugins register into. The navigation tree is deferred; if it returns it is a device namespace (`ls /gpio`), not a BBS menu tree.
- Plugin order after core: GPIO, chat (DDial/Gtalk style), serial bridge (sysop/LAN only, raw stream handoff). Then mail, message bases, XMODEM, Lua doors, federation.
- SD card (0.17.0 Block B, done): the `sd` plugin mounts FAT32 over SPI and the card is optional throughout. It does **not** take the accounts: `users.txt` stays on `userdata` because it is the one thing that has to survive a card failing, and LittleFS is power-fail safe in a way FAT is not. File areas, message bases and a sysop's own screens are what the card is for. Still planned: logging redirected to the card, and the file manager (Block C).
- `max_users` is 250 and that is an index width, not a space limit. `userdata` holds roughly 1,380 accounts at ~450 bytes each, but `users::count`, `users::at`, `Session::ulSel`/`ulTop`/`ulCount` and `Session::listIdx` are all `uint8_t`, and `listIdx` is the row counter in *every* list on the board. Setting the cap to 1000 made the compiler turn it into 232 in a `uint8_t` field, which is how this was found. Widening is mechanical but touches every list, so it waits for a build that is not also moving a partition. Raising it later costs no erase.
- User accounts (0.6.0): form and list screens (cursor-driven on ANSI and PETSCII, line prompts on plain ASCII) instead of typed commands, except `USER DEL`; self-registration on by default (`self_register`); password typed twice; salted SHA-256 x1000 (simple on purpose, not PBKDF2: the file has to be stolen first); 3 wrong per call hang up, 5 per handle in 15 min lock it (RAM); staff elevation stays on `BYE <password>`, separate from accounts, so a guessed account password never grants staff; flashy fx on login, sign-up and forms. `users.txt` is a `[handle]` block file, rewritten via temp file + rename; adding a field is one `UserRec` member plus one `kUserFields` row. USERS.md documents it.
- Guests (0.7.0, Rob's revision): one handle prompt for everyone. A known handle gets `Password:`; an unknown one gets `[R]egister, [G]uest or [N]ew handle?` (only the options `self_register`/`guest`/`max_users` allow). Guests keep the typed handle, marked `*` in WHO, LAST (`CallRec::F_GUEST`), NODES and DASH with a `* guest` footnote under the list. A handle held by an online guest is refused ("online right now"), rechecked when R/G is pressed. No account, nothing saved (`saveCallStats` skips them), `guest_minutes` (15) per call and no daily limit. The call still goes to the caller log (sysop's security record). No reserved guest names (only SYSOP). `CF_ACCOUNT` commands (PROFILE, PASSWORD) are hidden and unknown for guests. Guests can't elevate (Rob): `cmdBye` doesn't check the argument for a guest, so `BYE <password>` is a plain logoff and nothing counts toward a ban. Busy-line sysop elevation is unaffected (the busy line is not a guest).
- Input effects (0.7.0): the handle, password and command editors use `F_STAY` (Enter does not move to a new line). A rejected handle or unknown command rubs out, flashes the reason in place (`inputError`, short text on 40 columns) and re-arms on the same line; known commands print their own newline first. Passwords: spinner, rub out the stars, `ACCESS GRANTED` in place; denied flashes and clears for a retry on the line. Masked input shows at most 24 stars so it never wraps on a C64. Pages and broadcasts: bell, flashing tag, rub out, message. Lists and MEM/TERM/TIME open with `rowTitle` (reverse bar on ANSI/PETSCII, dashed on ASCII) and lists close with a rule.
- Staff rank on accounts (0.8.0, Rob): entering a staff password marks the caller's account (`users.txt` `level = user|co2|co1|sysop`, `markAccount()`), which drives the DDial-style marker between node number and handle in WHO, NODES, LAST (CallRec rank flags), DASH and the user manager, with a `*GUEST  >CO-SYSOP  ]SYSOP` key under each list. Staff may only manage accounts at their own rank or below (`mayManage`), and the form's `Level` field (new `FF_CYCLE` field type) offers their rank and below, so nobody self-promotes. Staff also see hidden and lurking sessions (marked `hidden` / `lurking` in the Doing column); the old masking of senior staff in NODES is gone.
- Staff Doing column (0.7.0): `Session::doing` holds the verb of the last dispatched command (never arguments, never BYE, never unknown input, so a mistyped password can't show). WHO shows it instead of Terminal for staff with `NODES`; DASH always. Plugins can set it later for doors.
- Input backpressure: a session's socket is only read, and held keys only fed, while its timeline has `BBS_RX_ROOM` free: 1,700 bytes until 1.1.0-dev.12, 2,600 since, because a 16-row form at 80 on ANSI measures 2,476. Form redraws (~1.2 KB on PETSCII) overflowed the old 2 KB timeline when keys were typed ahead; `BBS_TL_BYTES` is now 3 KB.
- Workflow: commit and push after every flashed build. COMMANDS.md, README.md, CHANGELOG.md and this file are updated in the same change. CLIENTS.md holds the full list of machines that can call in and README.md carries the short version of the same list: change one, change the other. Code review at phase checkpoints; a robustness/pen test of the live board before any internet exposure (tabled for now).

## What things are called (settled 2026-09-22, stop relitigating)

"Bulletin" was doing three jobs and getting in the way of a fourth. It is
retired. The names below are settled; if one of them turns out to be wrong,
change it here in the same commit that changes the code, rather than leaving
two names alive.

| Thing | Name | Reached by |
|---|---|---|
| The message boards | **forums** | `FORUMS` |
| The screen played after login | **motd** | `screens/motd.*` |
| The sysop's information pages | **information** | `INFO` / `I`, and `/i0`-`/i9` in the room |
| A caller's account details | **whois** | `WHOIS [handle]` |
| The pre-login banner | **welcome** | `screens/welcome.*` |

- **`screens/bulletin.*` is `screens/motd.*`.** It is the screen shown at
  login, which is what a motd is everywhere else. Deliberately not
  `welcome_anything`: `screens/welcome` is the PRE-login banner and any name
  sharing that word rebuilds the confusion being removed. No board ships a
  motd and none shipped a bulletin, so nothing on disk moved and no board
  needs migrating.
- **The information pages are `INFO` at the prompt and `/i0`-`/i9` in the
  room**, and the letter matches the word in both places. Rob's reasoning,
  which is the right one: "these are information pages, pretty generic based
  on how I see them used so information (which contains news) I think makes
  more sense". News is a thing you put ON an information page, not the name
  of the rack.
- **`INFO [handle]` became `WHOIS [handle]` to free that word**, and it
  should have been WHOIS from the start: it answers "who is this" and sits
  beside WHO, which answers "who is on". Its shortcut `I` went with the
  verb. **No hidden INFO alias was kept**, which is a deliberate break with
  the usual courtesy: the verb is being reused for a different feature, so
  an alias would quietly send an old habit to the wrong place. That is worse
  than an unknown command.
- **"Bulletin" now survives in exactly two places, both back-compat for data
  already written**: `FORUMS` keeps a hidden `BULLETIN` alias, and
  `landFromKey()` still reads `land = bulletin` as forums for accounts saved
  before the rename. Neither is a name, both are compatibility, and nothing
  new should use the word.

**The general lesson, because this cost several sittings.** A word that
means two things in one codebase will be asked to mean a third, and each
time it is cheaper to overload it than to rename it. The cost is not
confusion in the code, which is usually obvious from context: it is that
every conversation about the feature has to start by establishing which
meaning is in play. Rename at the second meaning, not the fourth.

## Chat commands: decided 2026-09-22

Candidates researched in `internal/chat-commands-2026-09-22.md` against the
Diversi-DIAL and GTalk manuals. Rob's verdicts below. The report is the
proposal; this is the decision.

**Approved, and the whole set costs about 14 bytes of static DRAM** because
every one of them reuses machinery that already exists:

| Command | In the room | Main prompt | Note |
|---|---|---|---|
| Sticky private | `/p3*`, `/p*` ends | none | 12 bytes. `/p 3 ` retyped per line is nine keystrokes on a C64, which is why DDial had `/Pn*`. Needs a visible `[>3]` on the input line so nobody sends the room something meant for one person |
| Replay history | `/sh` | none | the ring already exists |
| Long help | `/? <cmd>` | `HELP <cmd>` | eleven columns of description is not enough for anything with an argument |
| Who is that | `/whois <handle>` | `WHOIS <handle>` | **not `/info`**, see below |
| Bell toggle | `/b` | `BELL` | 2 bytes. DDial had `/B` |
| Page a node | `/page n <why>` | `PAGE n <msg>` (exists) | distinct from talking to them |

- **`/whois`, not `/info`, and this is a direct consequence of the naming
  settled the same day.** Rob approved the feature as `/info <handle>`, which
  was the report's name for it, but `INFO` now means the information pages
  and `/i0`-`/i9` is how the room reaches them. `/info` and `/i3` would
  mechanically coexist, because the verb-ends-at-a-digit rule splits them and
  `f` is a letter, but a caller would have to know that rule to predict which
  one they were about to get. `/whois` matches `WHOIS` at the prompt and the
  room keeps one meaning for `i`.
- **`/whois` shows exactly the public half of a profile**, Rob's condition:
  "should use the same info that profile has for public elements". That is
  already what `cmdInfo` does with `UF_PRIVATE`, so the room command should
  call the same path rather than format its own, or the two will drift and
  one of them will leak a phone number.

**Rejected, with the reasoning, so they are not proposed again:**

- **`/cp`, page the sysop.** Rob: "they can do that from the main menu
  right? If not it should be a main BBS function as you indicated." Correct,
  and it does **not** exist yet: `PAGE` is caller to caller, and the sysop
  page is still a queued item further down this file. So the answer is not a
  chat command, it is to build the queued main-BBS sysop page, which the room
  then reaches like any other command.
- **`/M` message slots and the rotator.** Rob: "not sure why we need this
  when we have /i". Right: the information pages are the same content, and
  DDial only had both because its message slots predated any index. One
  mechanism, not two.
- **`/w 80 24`, tell the board your width.** Rob: "This seems unecessary with
  autodetect", and connect-time detection plus NAWS already answers it. Worth
  keeping only as a manual override if autodetect is ever found wrong on a
  real terminal, and not before.

**Added by Rob: give a caller more time, from inside the room.**
"Another feature to add ... it was to add time for the user. We can use the
same -1 convetion the main bbs uses." That convention is `TIME n +m` /
`TIME n -m`, staff only, which adds or removes minutes for node n and re-arms
that caller's time warnings. So `/t` extends exactly the way `TIME` already
works: `/t` alone reports your own time remaining, `/t n +5` and `/t n -5`
adjust somebody else's. Same permission as `TIME`, same re-arm, and no new
concept for a sysop to learn.

## 0.22.0 and 0.22.1: the next two builds (Rob, 2026-09-22)

0.21.9 is on the board. **0.22.0** is one lot:

- **Mail as a subsystem**, built from `internal/ux-message-boards.md` M0-M6,
  with every one-column indent in that spec dropped for the column 0 rule.
- **Inline codes** in forums, mail and chat (section below).
- **`BELL`** at the main prompt, the partner of the room's `/b`.
- **Long help**: `HELP <cmd>` and `/? <cmd>`.
- **The information pages**, built from `internal/chat-commands-2026-09-22.md`
  section 2 but under the settled names: `INFO` / `I` at the prompt
  (`INFO`, `INFO 3`, `INFO 3 EDIT`, `INFO 3 CLEAR`) and `/i`, `/i3`,
  `/i3=`, `/i3-` in the room. Pages in `<userdata>/info/`, titles and
  levels in CONFIG, bodies written with `compose.h`, in the backup zip.
  Phase 1 of the login link only: one line saying pages are waiting.
- **The seeded screens fix** (queued below).
- **Deferred:** the sysop page.

## Road to 1.0.0 and a public repo (Rob, 2026-09-23)

Rob: "we're at a release milestone and can make the main repo public ...
most of the new work I think can easily be done as a post 1.0.0 release."

- **First boot, Rob's design.** Wi-Fi by Improv. The board ships with ONE
  published default password, the sysop's; co-sysops stay off until set.
  The first account registered on a board still on the default, from a
  local address, is asked for the sysop password "to continue configuring
  this BBS"; the right one elevates and opens `CONFIG staff` to choose a
  real one, then a paged `screens/newsysop.*` walks the rest of CONFIG.
  **The default works only from a local address and only while it is the
  default** (my addition, not objected to): from outside it is a wrong
  password. The default lives in the firmware, used only when system.cfg
  has no `sysop_password` line at all, so a present-but-empty line still
  means staff disabled and `storage.bin` carries no password (the
  directory's self-test fails a release that does).
- **Web "Set up your BBS" section** (web agent): every CONFIG page, line
  graphics, screenshots captured from the host build on 127.0.0.1 unless
  Rob says his live board.
- **Build pipeline**: tag `vX.Y.Z` -> GitHub Action (PlatformIO, fresh
  checkout, so no secrets.h or data/system.cfg can exist) -> GitHub Release
  with the five bins and notices -> `update.sh` on the droplet pulls the
  latest release into `firmware/<ver>/esp32/` -> `/install` serves it
  same-origin. `tools/release.py` does the same locally.
- **Before public**: history checked, no password in any of 95 commits
  (the home SSID appears 4 times in history, and was taken out of the
  current tree on 2026-09-23); every commit carries Rob's old
  personal address as author, which is not to appear in any documented file
  (Rob: QuantumGithub@pm.me is the address to use).
- **Before 1.0.0**: the first-boot flow and NEWSYSOP; the release pipeline;
  a stack audit and a bigger BBS task stack (low-water 1,440 bytes, and an
  overflow reboots); `CONFIG_ESP_TASK_WDT_PANIC` so a wedged board reboots;
  pages, broadcasts and SHUTDOWN reaching callers inside plugins; the
  backup zip limit against the 256 KB staging partition; the COMMANDS.md
  staff table and the PLUGINS.md hook table.
- Everything else in the queue is post-1.0.
- **Two small ones from the web agent's /setup capture of 0.23.0:** CONFIG
  staff labels both co-sysop rows "Co-sysop" (the labels are cut to 9
  characters, so "Co-sysop 1" and "Co-sysop 2" lose their digit; use
  "Co-sysop1"/"Co-sysop2" or shorten the label column's promise); and
  `screens/setup` still says to backspace over the stars first, which the
  FF_REPLACE fix made unnecessary (it still works). Both screen and table
  edits, next firmware batch.
- **Recovery without reflashing** (Rob, 2026-09-23: "should someone bork a
  wifi name or character and doesnt want to reflash"). Three pieces, next
  firmware batch:
  - **CONFIG wifi gets Improv's safety net.** Keep the last network that
    worked; if a changed one has not connected within a minute of boot,
    fall back to the last good one and log it. A typo then costs a minute.
    Improv already trials and reverts; CONFIG wifi saved untested and used
    it at the next restart, which is the one way to take a board offline.
  - **BOOT held after power-up** (never during reset: GPIO0 low as reset
    releases is the ROM download mode and the firmware never runs). Press
    and release RESET, then hold BOOT within ~10 s, activity LED showing
    the stage: 5 s puts the sysop password back to the published default
    (accounts and everything else kept, setup offered again to a local
    caller: the lockout case); 15 s is a factory reset of userdata and
    logs (screens, firmware and the SD card untouched). Released early:
    nothing. Logged. No separate "forget Wi-Fi" tier: a board with no
    network needs USB for Improv anyway.
    **Settled by Rob (2026-09-23), supersedes the 5 s / 15 s above:** the
    action happens on RELEASE, by how long BOOT was held:
    - under 7 s: nothing (the activity LED blinks slowly while counting,
      so a press is seen to register)
    - 7 to 15 s: sysop password back to the published default. The LED
      flashes rapidly from 7 s on, which also reads as a warning.
    - 15 to 20 s: factory reset. The LED goes SOLID at 15 s.
    - held to 20 s: abort, the LED goes OFF, and releasing does nothing
      (Rob: "if they make it to 20 then abort ... (safety)").
    Rob on why not 5 s: somebody doing maintenance may hold it longer than
    they mean to. Boards with no activity LED (-1) get the same timings,
    and every stage is logged to the serial console.
  - Already there and to say more loudly in the docs: USB plus /install
    "Change Wi-Fi" fixes a bad network with no reflash, even while the
    board is failing to join.
- **CONFIG wifi shows empty boxes on a board joined through secrets.h**
  (Rob, 2026-09-23, on his dev board). It shows only what system.cfg holds,
  and a board that joined through the compiled-in fallback has no Wi-Fi
  lines there. Fill the form from the live connection when the file has
  none (network from `plat::netInfo`, password as the mask when connected).
  **And a trap under it:** changing the Network field without retyping the
  password saves the new SSID with no password (the untouched mask is
  skipped), so the next boot tries it as an open network and fails. Refuse
  a changed SSID unless the password field was retyped or deliberately
  cleared. Next firmware batch.
- **Found by the web agent capturing CONFIG screens (website 0.16.0), all
  small, fix in the 1.0.0 build:**
  - CONFIG accepts `backup_window_minutes` up to 120 and `who_refresh_max`
    up to 240, but the parser accepts only 1..60 for both and silently keeps
    the default. A count written beside a table again; derive the CONFIG
    range from the parser's or share one constant.
  - CONFIG plugin pages show `; comment` text inside values (announce,
    chat): `cfgFileValue` does not strip a trailing `;` comment the way the
    plugin parser does.
  - At 40 columns the CONFIG page list wraps its `board` and `forums` rows.
  - `data/system.cfg.example` comments are stale: max_users "1..100", and
    mail "travels in a backup zip".
- **Found by the screen artist, pre-existing, fix in the 1.0.0 build:** in a
  cursor-mode CONFIG form, a password field that is already set holds the
  eight mask stars in its buffer, and typing appends after them, so a sysop
  who types a new password without backspacing first saves
  `********newpass`. `configSave` only skips the field when it equals the
  mask exactly. Clear a masked field on its first keystroke. The setup
  flow sends every new sysop straight into this form, so it is a blocker.

**Built in 0.23.0 (2026-09-23)**: the default password and first-boot
setup flow, the screens, the mask fix, the four small CONFIG bugs, the
release environment, `tools/release.py` and the GitHub Action. Goal set by
Rob: "web installer running", and he flashes a fresh board from /install
and tests everything before the repo goes public. Until then the repo is
private, so the site's fetcher cannot reach GitHub: the first release is
copied to the droplet by hand from `release/<ver>/install/`.
Two lessons from building the flow, both found by the test: an empty Enter
must not skip (a stray Enter from the sign-up form did), and keys typed
while a question prints must not be dropped (that ate the password's first
letters). And `PLATFORMIO_DATA_DIR` must be the same for every pio run in
a release, or PlatformIO sees a changed project and wipes the build.

**Supporters (Rob, 2026-09-23).** Buy Me a Coffee at
buymeacoffee.com/unleashed_bbs. Supporters get posts and development news
there; support never buys features or priority, and nothing in the
software is paywalled. Thank-yous: a thanks list on /donate (by consent),
a mention in the release notes, a supporters information page on Unleashed
HQ, and for **lifetime members only**, credits on the stock ABOUT screen,
which ships on every board. Queued for the firmware: a credits block on
`screens/about.*` (tools/mkscreens.py) once there is a lifetime member to
credit; none yet, so nothing to build until then.

**The site's version goes to 1.0.0 on its next build** (Rob, 2026-09-23:
"the website version should be at 1.0 now too to match the launch. We can
increment them separately"). It was 0.22.2 when the firmware shipped 1.0.0.
From 1.0.0 on the two version numbers move independently.
The same build carries (Rob, 2026-09-23):
- **Icons on the two install buttons**: a small line-art symbol on "Install
  on a new board" (a fresh chip, or a sparkle on a board) and on "Update
  my board" (an arrow cycling round a chip). Same stroke weight as the
  site's other line art, inline SVG, and aria-hidden, since the words
  carry the meaning.
- The "Update my board" button starts at the very bottom edge of the first
  screen at 1366x768. Tighten the card so both buttons sit fully on
  screen.
- **Always offer the board's address** (Rob, 2026-09-23, after the Update
  button worked on The Rusty Antenna: "many people dont know their internal
  IP"). Opening the dialog resets the board, and its Improv state is read
  mid-boot, before Wi-Fi joins. The dashboard then shows "Connect to Wi-Fi"
  and no address, even though the board joins seconds later.
  - Site: in the vendored dialog, always show a "Telnet details" item. It
    goes to /connected#ip:port when Improv gave a URL, and to /connected
    with no fragment otherwise.
  - Site: /connected with no fragment explains the three ways to find the
    board: `<hostname>.local`, which the board already advertises over
    mDNS; the address line the board prints in Logs & Console at boot; and
    the router's device list.
  - Firmware (1.0.2, with installer recognition): once Wi-Fi joins, the
    board sends its provisioned state and telnet URL over Improv unprompted,
    so an open dialog updates by itself. Check in the vendored
    sdk-serial-js source that the client acts on an unsolicited state or
    result packet before designing on it.

**Buy links for the tested-boards page (Rob, 2026-09-24), on the next site
update:** the Waveshare ESP32-S3-LCD-1.47 is https://link.amazon/B0bb1oJqt
and the ESP32 (WROOM) board every release so far was tested on is
https://link.amazon/B08MTidlU. The S3 goes on the tested-boards page only
once a build has actually run on it, with a flashable image for the current
version.

**Board features on the site, one section per board** (Rob, 2026-09-24:
"once this is finalized, the breakdown of the display gets linked with
the 'Board Features' you'll need to write on the website for each board
we break out like this"). On /hardware, each board gets a "Board
features" section, linked from its row and from /install's picker. The
S3's includes an annotated picture of the display: the image rendered
from the host build of the FINAL panel (never a mock-up), with every
element named (the status bar with name, uptime, Wi-Fi bar, card glyph
and clock; the address row; Callers n/m; the caller lists; the square
LEDs and what each strip mode means). Write it after the panel is final
and on the glass, not before, so the page describes what ships.

**Queued for the next web round (Rob, 2026-09-23):**
- A line at the very bottom of every page, small type: the site version,
  a copyright line, and the licence (GNU GPL v2 or later, linked). The
  version should come from the directory's own CHANGELOG heading at startup
  rather than a second copy typed into server.py, so the two cannot drift.
- The web agent's ranked suggestions from 0.17.0: re-capture the /setup
  screens against the 0.23.0 first-boot flow, a dark ESP Web Tools dialog,
  the footer split into two rows, and og:url plus a canonical link per page.

**Queued after the installer test (Rob, 2026-09-23): testing across
boards.** Rob has several, including one with a display built in (the
Waveshare ESP32-S3-LCD-1.47 already in the queue: S3, 16 MB flash, 8 MB
PSRAM, TF slot, ST7789). Each board gets its own PlatformIO environment and
its own entry on the site's board table only once it has actually run,
with the WROOM kept as the floor. A display is a natural status panel
(address, callers on, last event) later, as a plugin, not a core feature.
Rob sees the Waveshare S3 as **the premium board**: SD and display built
in, no wiring. What the S3 buys, each a measured step after it boots on
WROOM sizing: the session pool in PSRAM (more nodes), room for encrypted
SSH sessions, the 16 MB flash for bigger partitions, and the display
panel. Same firmware, a different build profile, never a fork.

**Queued after the installer test (Rob, 2026-09-23): merch line art.** Same
style as `brand/` in the directory repo (avatar, cover, tier cards, all
generated from LOGO_ROWS and the site palette by scripts beside them).
Not before the web installer and Improv are up and tested on a fresh board.

## 1.1.0 (in progress, 2026-09-23)

Built to `internal/PLAN-1.1.0.md`, in phases, one developer at a time on
this tree.
- **Phase 0 is done (1.1.0-dev.0): static DRAM 176,720 → 160,208, so
  20,528 free** (was 4,016).
  - The backup exp_/imp_ union saved 3,872.
  - The serial bridge buffer, allocated at start, saved 1,016.
  - ziparc's probes, now in syscfg's scratch, saved 816.
  - The 22 static `UserRec` buffers, moved onto the stack in two
    tranches, saved 10,824.
  The per-session arithmetic that governed every feature decision since
  0.21 is relaxed for a while. The rule "every byte of a Session costs
  twelve" still stands.
- **The BBS task stack is 12,288 bytes** (from 8,192; the heap pays, not
  static DRAM). Each new low is logged with its phase, node and `doing`,
  from a 512-byte band under the last low plus one full read a second,
  because a full high-water read after every phase is too slow.
  - The host measures the same way, on a 256 KB thread filled with 0xA5.
  - Host frames run about twice the target's.
  - The deepest host paths are backup restore 13,096, FORUMS 12,136 and
    MAIL 11,400; the account-write chains grew about 1 KB with the
    tranches.
  - The real figure is the board's SYS "Stack free ... least of 12,288"
    and the "bbs: stack low" console lines. Read them after the first
    flash.
- A security bug in the released firmware was found while the copy was
  written, and shipped separately as 1.0.2, from a hotfix worktree on
  v1.0.1. Restoring a backup on a board still on the published default
  turned it into an explicit password that worked from anywhere. Main
  merges the fix.
- **Phase 1 is done (1.1.0-dev.1).** The listening port is a setting
  (`port`, CONFIG network), Improv answers in time for the installer to
  offer Update, and privacy.ans is 80 columns. The installer's own client
  was read before designing: it sends state RPC 2 at open and every
  second, gives up 1.5 s after opening the port (which resets the board),
  honours an unprompted state and drops an unprompted result.
- **Phase 2 is done (1.1.0-dev.3), host-tested, waiting for the bench.**
  - BOOT hold is watched only if it starts within 10 s of the firmware
    starting; once started it is watched to release. The backup window
    ignores BOOT during the watch. The LED comes up right after the
    settings load so the stages show.
  - The factory band **erases** userdata and logs whole rather than
    formatting them, because a LittleFS format leaves the old blocks,
    and so the old password hashes, readable on the chip.
  - The last good network is `userdata/wifi.last`, the board's own
    record: not in system.cfg, so not in CONFIG and not in a backup.
  - Watchdog: PANIC, and a **30 s** timeout rather than 5. The timeout is
    the longest single pass allowed; the longest measured is 342 ms and
    the longest known legitimate ones are seconds (a restore's biggest
    file, DNS when CONFIG restarts the plugins). The BBS loop is
    subscribed once the board is up; everything before that may take as
    long as it takes. `esp32dev_wdttest` is the bench build that wedges on
    purpose.
  - Open from it, for Phase 5: `syscfg::write` removes the old file
    before renaming the new one in, so a failure between the two leaves
    no system.cfg. `lfs_rename` replaces an existing file atomically, so
    on LittleFS the remove is only a hole; FatFs's `f_rename` refuses an
    existing destination, so a write to the card still needs it. Sweep
    every temp-and-rename site for the same shape. And after a fallback
    the changed network is not tried again until the next boot.
  - Static DRAM 160,320 (20,416 free).
- **The lights plugin is in (1.1.0-dev.4)**, built in its own worktree
  from dev.0 and merged. Two WS2812B outputs on RMT, both off until given
  a pin: a one-pixel drive light (pc, 1541, disk2, breathe) and a ten-pixel
  strip (nodes, hayes, blinken, scanner, c64, boing, vu, rainbow, manual,
  where manual gives each pixel its own effect and colour, random and
  cycle included). Brightness per output, 10% as shipped. It was clamped
  at 30%; **from 2026-09-24 it goes to 100%** (Rob: "remove the limit
  over 30% ... warn the user are you really sure before applying over 30%
  but allow it"), with CONFIG asking before it saves anything above 30.
  The question is a general setting feature (a warn threshold on a
  PluginSetting), not a lights special case.
  - Each output's whole frame fits its RMT channel memory (1 block for the
    drive light, 4 for the strip), so a Wi-Fi interrupt can never land
    mid-frame and stretch a low into a latch. `rmt_transmit` is
    non-blocking; a frame offered while the last is on the wire is
    skipped, because the next one is 20 ms away and a queued frame is a
    stale one.
  - 300 us latch, because the WS2812B V5 revision needs 280 us and a strip
    does not say which revision it is.
  - New CONFIG kinds: `PS_CYCLE` (with appended `choices`) and `PS_PAGE`, a
    button to a page of rows (led1-led10). Plugin pins whose range starts
    at -1 take -1 as off. The Phase 5 forums page can reuse `PS_PAGE`.
  - Fixed on the way: plain ASCII line mode saved a cycle pick as a
    single space.
  - Static DRAM +1,176 at the merge base, about 400 of it the lights and
    the rest IDF data the RMT driver pulls in.
- **Phase 3a is in (1.1.0-dev.5): OPERATOR, notices inside plugins, bells.**
  - Two appended hooks, `liftInput` and `restoreInput`: the core lifts a
    plugin's input line, prints the notice and has the plugin put it back.
    Chat, forums, files, the mailbox and the page editor have them.
    Forms take broadcasts and rings on the status line only, because a
    38-column status line would cut a page short.
  - Still holding notices until they end: a file transfer, the serial
    bridge, SNOOP, FX, a paused screen and the backup Y/N. Time warnings
    still do not reach a plugin-owned session.
  - A hidden or lurking sysop is never rung: not on, hidden, lurking or
    somewhere a ring cannot reach all answer "isn't available" at once,
    and the note is written the same way, so neither the words nor the
    timing tell HIDE apart from absent.
  - Notes live in `<userdata>/rings.txt` (no static DRAM), up to 8,
    written through a temp file and a rename.
  - The core calls `chat::inRoom` to choose the room's two-line ring; a
    hook would be cleaner, but the spec fixed the hooks at two.
  - Static DRAM +176.
- **Phase 3b is in (1.1.0-dev.6): SD backup and restore, the timezone
  picker.** And the worst bug this project has shipped, found by it:
  - **Restoring a backup through the backup window deleted every account,
    from 0.14.0 to 1.0.2.** Staging was on `storage`, users.txt lives on
    `userdata`, and IDF 5.3.1's `esp_vfs_rename` returns EXDEV between two
    VFS mounts (vfs.c:718). The fallback was `remove(dst)` then rename
    again: live accounts deleted, rename failed again. Shipped alone as
    1.0.3 from v1.0.2.
  - **Why no test ever saw it: the host build is one filesystem**, so a
    rename between "partitions" always worked. The harness now puts
    `data/user` on /dev/shm, a different filesystem, so the host refuses
    the rename the way the board does. The general rule, again: the host
    is not the board's filesystem, and any code that moves a file between
    `plat::fsBase()`, `plat::userBase()`, `plat::logsBase()` and the card
    must be tested with them on different filesystems.
  - **Never remove a live file to make room for a rename.** LittleFS
    renames over an existing file atomically; only FatFs refuses, and
    only there is remove-then-rename correct.
  - Staging moved to `<userdata>/.staging`, so restored files go live by
    a rename within one partition. Card jobs and the window share the zip
    state; one runs at a time.
  - The seeded-screens manifest already existed (`sd.cpp`, `.seeded`).
  - Static DRAM 161,800 after the merge (18,936 free).
- **The Waveshare S3 is in (1.1.0-dev.8)**, fast-forwarded from its lane
  (s3-1.1.0, c76b7e5).
  - Board code sits behind `BBS_BOARD_WS_S3LCD147` / `BBS_HAS_LCD` in
    `src/board.h`, which `config.h` includes. The ESP32 image grew
    +1,300 flash and +72 static DRAM, all of it the lights features every
    board gets.
  - S3 static DRAM is 247,192 of 341,760, and 81,920 of that is IRAM.
    Internal heap on the board: 77,739 free, 68,031 at its lowest.
  - Host runs: 689/0 with no card, 967/0 with a card, S3 profile 55/0.
  - Still owed on the S3: LIGHTS TEST with Rob watching, and flash #3.
- **The S3 panel redesign is in (1.1.0-dev.10, S3 1.1.0)**, from
  s3-1.1.0 64cd0d5, built to internal/tty-ux-panel-2026-09-24.md
  revisions 1 and 2. The ESP32 image is byte-identical in its sections;
  the S3 grew +1,416 static DRAM and +8.5 KB of image. "USB plug"
  replaced the Rotation row because the CONFIG page is at its 16-row
  limit. Left/right is derived from Waveshare's MADCTL, not yet seen on
  the glass. The mail envelope reads chat's unread index for the first
  `]` account seen after boot until the DASH lane's `Bbs::sysopMail()`
  replaces it at merge (one line in panel.cpp).
- **The Freenove ESP32-WROVER CAM profile, phase 1** (branch cam-1.1.0,
  `internal/PLAN-freenove-cam.md`). `BBS_BOARD_FN_WROVER_CAM`, envs
  `freenove_wrover_cam` and `_release`, shown as `(FNCAM 1.0.0)`.
  - PSRAM through its own sdkconfig layer, `sdkconfig.defaults.fncam`,
    named by `SDKCONFIG_DEFAULTS` in `board_build.cmake_extra_args`, because
    an `sdkconfig.defaults.esp32` would reach the WROOM too. Revision 3
    minimum (33 KB saved), no memory test, IGNORE_NOTFOUND.
  - **The pins a profile owns are refused by name**
    (`BBS_PINS_PSRAM|CONSOLE|CARD|CAMERA|STRAP` in board.h, read by
    `syscfg::pinProblem`): only 13, 32 and 33 are free on this board.
  - **No NeoPixel on the FNK0060**, settled by Rob's photo: its LEDs are
    IO2 (the card's D0), TX, RX and ON. Neither Freenove's
    CAMERA_MODEL_WROVER_KIT block nor the Arduino core's defines an LED or
    flash pin for it. The lights ship off with no drive pin.
  - Phase 1 on the bench (flashed 2026-09-24 on COM13): 8 MB PSRAM found,
    4 MB mapped; internal heap 146,715 free at the first log line and
    **55,267 once the BBS was listening**, no plugin refused. Joined Wi-Fi
    and answered telnet.
- **The camera, phases 2 to 5** (cam-1.1.0, host-tested, not yet flashed).
  - Phase 2: the card slot over SDMMC 1-bit (`BBS_SD_SDMMC1`), pins from the
    profile, compile-time checked against the ESP32's fixed slot 1 and routed
    through the GPIO matrix on an S3. The SPI card driver drops out of this
    image (-17 KB).
  - **esp32-camera 2.1.7 is in every ESP32 and S3 build's component list and
    linked only by camera code.** A per-board manifest had the component
    manager delete and refetch it on every switch of env, and PlatformIO then
    built from a stale file list. The reference images: S3 identical in
    size, esp32dev 48 bytes smaller (link order), static DRAM identical.
  - **Nothing slow runs on the loop** (rule no. 1): bring-up, capture, the
    watermark's re-encode, the card write, directory walks and pruning are
    a worker task's (`plat::taskStart`, core 1, three below the BBS task).
    The loop moves phases with compare-and-swap, drives the flash and the
    spinner. The job is the lock, not a node claim, because it must outlive
    a caller who hangs up. `plat::sdList` reads a folder once with FatFs's own
    sizes: a stat per entry on FAT is a search of the folder, O(n²).
  - Limits are keyed by handle, with `onRename` carrying a window to the new
    name, not by the account id: the id would mean reading users.txt on the
    loop for every snap.
  - **The watermark costs 8 KB of static DRAM**: jpge keeps its Huffman
    tables in statics. The camera image is at 173,744 of 180,736 (6,992
    free), and the same 8 KB is internal heap the snap then does not have.
    Options, for Rob: accept it, drop the watermark, or put .bss in PSRAM
    (which rules out IGNORE_NOTFOUND).
  - Photos is file area 12, Timelapse 13, both at the camera's levels.
  - A `pinShares` hook (plugin.h, camera boards only) lets the flash pin
    share the lights' drive pin in pixel mode and nothing else.
- **Silent mode, CONFIG board** (Rob, 2026-09-24, queued for the next
  firmware batch): "all LED's are OFF and do not flash ... Silent as in no
  lights anywhere". One board-level yes/no that overrides everything that
  lights: the activity LED, both lights outputs (drive light and strip),
  the camera's "Use flash LED?", and any board LED a profile drives. It is
  a setting, not a mode anything else has to remember: each light's own
  settings are kept and come back when silent is turned off. A board's
  power LED is wired straight to 3V3 on the WROOM dev board, the Waveshare
  S3 and the Freenove, so firmware cannot switch it off; the docs say so
  and that a dab of tape or lifting the LED is the only way.
  Rob settled both open points: silent blanks the S3's display backlight
  too (the panel keeps its state and redraws when silent ends), and CONFIG
  board also gets optional **silent hours** (a start and end time, local,
  by the board's timezone; blank means none) alongside the switch. Needs a
  valid clock: with no NTP time the hours do nothing and only the switch
  applies.
- **Forms at 80 columns are in (1.1.0-dev.12)**, merged from forms-1.1.0.
  Geometry is worked out from the width on every draw and stored nowhere
  (a terminal resized across 80 mid-form draws wrong until the next full
  draw). New setting mechanics worth knowing: `PS_GROW` (a group of rows
  that grows with what is set, used by forums' topics), `warnAbove`/`warn`/
  `warnShort` on PluginSetting (a question before saving past a threshold,
  asking in terms of what can go wrong: Rob rejected "Save anyway?"), the
  generic pin-holder check across every switched-on plugin's PS_PIN rows,
  and `kSettingMax` 120 for CONFIG values. Static DRAM +552.
- **A board benchmark, once all three board types run** (Rob, 2026-09-24).
  The site shows Fast / Faster / Fastest per board as *expected* (site
  1.2.5) until measured. Then `tools/benchmark.py`: N callers on the LAN
  doing ordinary things for five minutes, keypress echo latency p50/p95,
  and the board's own SYS figures (loop avg/worst, slow passes, heap free
  and low), run the same way on the WROOM, the Freenove and the S3 on the
  bench, never on UHQ or TRA without Rob's say-so. Results go on /hardware,
  dated and stamped with the firmware version, and set the tiers for real.
- **The AI-Thinker ESP32-CAM profile, ESPCAM 1.0.1** (espcam-1.1.1,
  2026-09-25, on COM15; CHANGELOG has the detail). Three things this
  board taught, each of which a later ESP32-CAM will hit again:
  - **A profile carries its own pin table and nothing falls through from
    another camera board.** GPIO0 is XCLK here, so the core's BOOT button
    and backup button defaults had to become board defines; GPIO2 is the
    card, so the core's activity LED default had to move (to the red LED
    on 33, active low).
  - **SDMMC one-bit does not work on this slot with IDF 5.3.1**: D3 is
    only driven high for four bits and up, so the card wakes in SPI mode.
    The card runs over SPI. And a seated card holds GPIO2 high at reset,
    which blocks download mode: flash with the card out.
  - **GPIO4 lights the flash LED on a pull-up alone.** It is held low
    from a start-up constructor. It was lit on the bench by a diagnostic's
    four-bit SDMMC attempt (the IDF's internal pull-up on D1), not by the
    BBS.
- **1.1.1-dev.0, the ESP32-CAM pre-release** (rel-1.1.1-dev0, 2026-09-25).
  A suffixed tag, so a GitHub pre-release: the installer offers the
  ESP32-CAM as a preview while the other three boards stay on v1.1.0.
  - `tools/release.py` builds four sets; the new one is `esp32-cam-*`
    (`esp32-cam/` in the install layout), chipFamily ESP32, bootloader at
    0x1000, like the Freenove's.
  - **240 MHz on every board** (Rob): `CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_240`
    in `sdkconfig.defaults`, the IDF default being 160. All four generated
    `sdkconfig.*_release` say 240. It changed neither static DRAM nor IRAM.
    Snap time and SYS's loop figures at 240 are bench work, after a flash.
  - **HARDWARE (HW), public** (Rob: "so others can see how neat it is"):
    chip and revision, cores and the live clock, flash, PSRAM, board and
    its version, capabilities (card and bus, camera and sensor, LCD,
    lights). Staff also get PSRAM free, internal heap free and low, card
    free. Never the network. SYS ends with the same section from the same
    function (`hwRow`), less the heap rows it already has.
    `plat::chipInfo` is counters and registers only; the card is
    `sdCardKept`, never the FAT. Cost: +16 bytes static DRAM and about
    3 KB of flash on the WROOM image.
  - Static DRAM off the ELF: WROOM 163,008 (17,728 free), Freenove
    174,368 (6,368 free), ESP32-CAM 175,824 (4,912 free), S3 249,712 of
    341,760. Flash: 1,290,784 / 1,355,456 / 1,409,056 / 1,328,544.
  - Owed to screen-artist: the stock `screens/about.*` should gain the line
    "HARDWARE shows what this board is running on." (ABOUT's built-in card
    already has it).
- **1.1.1: software picture correction for the camera** (Rob, 2026-09-25,
  after the first real outdoor photo came out washed out on a cloudy day).
  The GC0308 ignores some of its own settings, and the board already
  encodes every frame itself, so correct it there: "Auto levels" (a
  histogram stretch, on by default) and a gamma setting on CONFIG camera's
  Picture page, applied on the worker before the JPEG encode. Works on any
  sensor. Measure the added encode time (Rule no. 1 is about the loop, but
  a snap should stay a few seconds) and the memory (it should need none
  beyond a 256-entry table).
  **Built on pic-1.1.1 (FNCAM 1.0.4), host-tested.** The histogram says
  the photo was not low in contrast but overexposed (median 247). The
  cause is the bring-up, not the driver: the camera comes up cold for
  every snap and was shot three frames in, before the GC0308's AEC had
  moved, so no exposure setting could show. It now waits on the sensor's
  own Y_average (0xD4) against its target (0xD3), up to 2.5 s. The driver
  lacks only brightness (set_dummy); the board writes all four settings
  from the datasheet anyway. **IR cut: the evidence does not fit.** The
  lawn and trees are green and only one shrub is red (a burning bush in
  September); a missing IR filter pinks all foliage. So no IR mitigation.
  Levels and gamma: 768 bytes of tables and a 4 KB histogram, both PSRAM,
  for the snap only. Time added per snap: to be measured on the board.
- **1.1.1: `SCREENS INSTALL`** (Rob, 2026-09-25). Screens on the card are
  played from the card and never copied into flash, so pulling the card
  loses a sysop's own screens until it returns. `SCREENS INSTALL` (sysop)
  copies the card's screens into the flash screens partition so they
  survive without the card: validated like a restore, checked against the
  256 KB partition before anything is written (refused whole if it will
  not fit, never half-installed), each file written under a temp name and
  renamed within the partition, callers' open screens released first as a
  restore does, and the seeded-screens manifest updated so a stock update
  does not undo it. A way back: `SCREENS INSTALL STOCK` or the next
  firmware update restores the stock set. /sdcard documents it from 1.1.1.
- **1.2.0, first item: rotating information pages** (Rob, 2026-09-25;
  the DDial rotator, rebuilt on /i). Per page in CONFIG info, beside the
  title, levels and body: **Rotate** yes/no; **Where**, any of Logon (shown
  once at login), Main (at the main prompt, never across a half-typed
  line) and Chat (into the room through the held-line path); **Until** a
  date (blank = no end; with no NTP clock it keeps rotating rather than
  guess). A rotating page shows **whole: its title and its full message**,
  and a rotating message is kept to **8 lines at most** (Rob: "a full
  message ... 8 lines tops"), counted at the reader's width, so CONFIG
  says so when a page set to rotate is longer. One board-wide interval, 5
  minutes as DDial shipped it. **Nothing posts where nobody is**: a place
  with no one in it is skipped. The example Rob gave: "We meet every
  Tuesday at 10a". This reverses nothing: /M message slots stay rejected,
  because /i now does the job.
- **How a new board comes in** (Rob, 2026-09-26, "DO this for all future
  boards attached"): a board lane of its own, separate from the release
  developer. It branches from the current release tag, adds a self-contained
  profile (env, sdkconfig layer, pin table from the vendor's schematic),
  brings it up on its COM port, and ships as a board pre-release that
  carries ONLY that board's image set (so no other board's preview rules
  pick it up). The site lists it as a preview, and the profile merges into
  the next release.
  **First, confirm the exact model from the board itself**: the silkscreen
  (ask Rob for a photo of both sides), esptool's chip, flash and PSRAM
  readout, and the vendor page that matches both. A product link alone is
  not enough. On 2026-09-26 the Makerfabs board on COM18 was brought up
  from the SPI TFT's schematic while it was the Parallel TFT v1.0, and the
  screen stayed dark until a photo of the back showed it.
  **A vendor schematic can carry another chip's pin names.** Makerfabs'
  Parallel v1.0 schematic uses an ESP32-S2 module symbol, so the nets
  "IO33/DB0" and "IO34/LCD_RD" are really the S3's IO47 and IO48. D0 on the
  wrong pin garbled every panel command and the glass stayed white.
  Cross-check the schematic against the firmware the vendor actually
  ships before trusting a pin.
  **The Makerfabs on 1.1.2, MF35 1.1.0** (board-mf35-112 from v1.1.2,
  2026-09-28, for the combined `v1.1.2-hardware-preview`; board offline, so
  built and reviewed only). The 1.1.1 preview's v1.0 profile, panel driver
  and release set ported from 9823748 (no skins, no 1.2.0 work, and the
  never-benched v2.0 sibling left out), with SSH on as on the Waveshare:
  shared 6400 and `ssh_port` 6422, host keys, `BBS_SSH_MAX` 8, the S3's 8 MB
  layout (an erase over the 1.1.1 preview). **2 MB of quad PSRAM holds
  eight**: the framebuffer is 300 KB, 1.1.1's bench read 1.71 MB free with
  it, and eight at the 48 KB budget plus the 128 KB kept back is 512 KB.
  Internal RAM is the thing to watch (the SSH task's 16 KB stack). **A
  1.1.2 bug the port found:** `platform_esp32.cpp`'s SSH wake code called
  `read`/`write` with no `<unistd.h>`; the Waveshare got it through the
  USB-Serial-JTAG console's headers, so the first SSH board with its
  console on a UART did not compile. Any S3 lane with a UART console needs
  the same include.
  **And a full VFS table, found on the bench (MF35 1.1.1):** two consoles
  (UART0 plus the USB-Serial-JTAG secondary), lwIP, three LittleFS
  partitions and SSH's eventfd are the IDF's 8 VFS slots, so the card's FAT
  was a ninth and its mount failed as ESP_ERR_NO_MEM ("no card: not enough
  memory" with 1.7 MB of PSRAM free). `CONFIG_VFS_MAX_COUNT=12` in
  sdkconfig.defaults.mf35, with a board.h `#error` against a stale
  sdkconfig. An S3 lane with two consoles, SSH and a card needs the same.
  Bench smoke passed on COM17: SSH on both ports, PSRAM 1.71 MB free with
  the framebuffer, internal heap low 56,943.
  **Queued for 1.1.3 (code review):** every other S3 profile (one USB
  console) is at exactly 8 of 8 with a card mounted, so the next VFS user
  takes the card down. Move `CONFIG_VFS_MAX_COUNT=12` into the shared S3
  layer with a generic board.h guard, and have the sd plugin's
  ESP_ERR_NO_MEM message name the full VFS table as well as memory.
  **The Makerfabs v2.0, MF35V2 1.0.0 on 1.2.0** (board-mf35v2 from v1.2.0,
  2026-09-30, COM29 on its USB-NATIVE port; merges into 1.2.1). The model
  was confirmed from Rob's photos before any pin was trusted (silkscreen
  "... ili9488 v2.0", module "MCN16R8"). What this lane taught:
  - **The console follows the cable Rob uses, and Improv follows the
    console.** The 9823748 profile put the console on UART0 like the v1.0;
    with the board cabled to USB-NATIVE that leaves the native port an
    output-only secondary, so Improv never hears the browser. The v2.0 runs
    the S3 layer's USB-Serial-JTAG console; its layer added only the VFS
    table, and at the 1.2.1-dev.9 merge that line and its board.h guard
    folded into the shared S3 rule (sdkconfig.defaults.esp32s3 and the one
    `#error`), so `sdkconfig.defaults.mf35v2` sets nothing now and keeps the
    board's notes. 43 and 44 are refused as the CP2104's wires
    (BBS_PINS_WIRED), not as the console: `BBS_CONSOLE_UART0` is 0 here
    (USB-Serial-JTAG on the board, no `BBS_PINS_CONSOLE` on the host) and 1
    on the v1.0 (UART0).
  - **Touch was on the board all along**: an FT6236 on the flex (P2: SDA 38,
    SCL 39, INT 40, RST on EN, 0x38). It runs on the Touch-LCD-2's taps path
    (legacy I2C at the panel's start, taps from INT) with `BBS_TOUCH_FT6236`
    choosing the chip ID register (0xA3) and skipping the CST816's IRQ write,
    and `BBS_TOUCH_CHIP` naming it. The bench chip answered ID 0x64 (the
    FT6336 family's), not 0x36: FocalTech's parts are sold under each other's
    names. Taps carry no position, so the panel's turn cannot misplace them.
  - The v2.0 schematic still carries the S2 module symbol's pin names (IO47
    and IO48 on symbol pins "IO33"/"IO34"). An Eagle .sch is XML: read it as
    a netlist (`release-prep/mf35v2/netlist.py`), not by eye.
  - Other boards' images: same-worktree builds before and after, every
    object compared; the only difference is the ELF's own SHA-256 in the
    app descriptor and the image digest (65 bytes), from moved debug line
    numbers. `release-prep/mf35v2/objcmp.py` and `objdiff.py` do it.
  - Static DRAM 266,720 of 341,760 (75,040 free); image 1,507,216. Bench:
    internal heap 49,203 free, low 37,843 after setup; SSH on 6400 and 6422
    with host/ssh_call from WSL (it reaches the LAN).
  **The Guition ESP32-4848S040, G4848 1.0.0 on 1.2.0** (board-g4848 from
  v1.2.0, 2026-09-30, COM30 through its CH340; merges into 1.2.1). Sold as
  "AITRIP ESP32-S3 4.0 inch", a 480 x 480 ST7701S on the RGB bus, GT911,
  N16R8. The case hides the silkscreen, so the model came from the factory
  image, backed up first (release-prep/g4848/factory-16MB.bin). What this
  lane taught:
  - **A factory image is a source, not only a backup.** It was Arduino
    with Espressif's ESP32_Display_Panel; its ST7701 init table sat in
    .data as 16-byte `{cmd, data*, len, delay}` records, and decoded it
    matched the library's JINGCAI_ESP32_4848S040C_I_Y_3 header byte for
    byte. The one parameter not in .data (CD) pointed into .bss: a
    zero-valued literal, which confirmed the header's `{0x00}`.
  - **An ST7701 is two buses, and its 3-wire link is bit-banged.** The
    first build sent the 9-bit words through SPI2's peripheral (a second
    device on the card's bus) and the glass stayed black with the backlight
    lit: the chip never answered (every read-back 0xFFFF). The factory
    image's own line config (flash 0x2f4a38, just ahead of its init table)
    is `{GPIO 39, GPIO 48, GPIO 47}` for ESP32_Display_Panel's
    `esp_lcd_panel_io_3wire_spi`, which bit-bangs GPIOs. Bit-banged the same
    way (mode 0, about 100 kHz, CS low per command), the panel lit first
    time. **When a vendor's working code drives a link a particular way,
    copy the way, not just the bytes.** The setup holds the card's bus (a
    device of its own, acquired) and lends 47 and 48 to the GPIOs, then
    routes SPI2's clock and data back (the SDHC card mounted at boot still
    works after). The chip's status cannot be read back here: RDDPM reads
    0xFFFF even on the lit glass, so the panel's SDA output does not reach
    GPIO 47, and "panel up" on the console proves only the RGB driver; the
    glass is the proof. CS 39 is held high from a constructor, the WS2's
    lesson.
  - **The backlight fades in over 300 ms** (LEDC hardware fade, only from
    dark; any other change stops it and sets the duty at once). Stepping
    0 to 60% in one go dropped the CH340 off USB at every boot, and Improv
    runs over that port in the first seconds: with the fade the port stayed
    up through a whole boot.
  - **RGB without a refill interrupt.** The 4.3B's bounce fill doubles a
    400 x 240 picture; at scale 1 that copy would be CPU work 45 times a
    second. Here the driver keeps a 480 x 480 framebuffer in PSRAM and the
    DMA streams it (no bounce buffers), 12 MHz rather than the vendor's 26
    to hold the stream to 23 MB/s beside XIP. Its own file,
    platform_esp32_st7701.cpp, so the 4.3B's object is untouched.
  - **The big layout on a square glass**: the RAM figures 320/480 turn on
    BBS_PANEL_BIG, the picture is 480 x 320, and lcdDraw puts it 80 rows
    down. No layout code changed; a square layout is a tty-ux spec to come.
  - The console is UART0 with `CONFIG_ESP_CONSOLE_SECONDARY_NONE`: the
    chip's USB pads are GPIO 19 (touch SDA) and 20 (panel G1).
  - GPIO 1, 2 and 40 are L1 to L3 to the rear 2x4 header (the Y_3's relay
    lines) through 0R links; on this no-relay board they are a sysop's.
  - The RGB CONFIG row's backlight note is `BBS_LCD_BL_NOTE` now, defaulting
    to the 4.3B's literal in board.h, and panel.cpp changed only within its
    line, so no other board's object moves.
  - **A pin held by a constructor needs gpio_config, not
    gpio_set_direction**: the latter does not select the pad's GPIO
    function, and GPIO 39's IO MUX function 0 is JTAG's MTCK.
  - **Stashing a lane to build a before-image wipes every build folder,
    twice**: the stash and the pop each change platformio.ini, and
    PlatformIO wipes .pio/build whole on a changed project checksum. Save
    the objects and images out first (objsave.py; the lane's images are in
    release-prep/g4848/img/), and expect a full rebuild after the pop.
  - Bench (COM30, 192.168.0.124), on the glass by Rob: status screen
    upright, colours right, taps turn the header. Internal heap 55,767
    free and 48,863 low with the card mounted, no slow pass; SSH on both
    ports; an 8 GB SDHC card mounts and reads after the panel's setup. The
    bench's first card, a 1 GB SDSC, refuses CMD59 (fatal in IDF 5.3.1's
    SPI init; not bent for one card).
  - Static DRAM 268,160 of 341,760 (73,600 free); image 1,519,120 (the
    LEDC fade driver is 504 of DRAM and about 4 KB of flash).
  - **The square layout (G4848 1.0.1, MF35 1.1.4), built to
    internal/tty-ux-panel-g4848-2026-10-01.md steps 1 to 6** after Rob saw
    "widescreen with black bars above and below". `BBS_PANEL_SQUARE`
    (board.h, any 480 x 480 big glass) gates everything new, so other
    boards compile as they did: the 4.3B's objects compare identical with
    debug info stripped (`release-prep/g4848/objcmp3.py`; added lines move
    only DWARF line tables, and panel.cpp has no `__LINE__` users), the
    MF35's differ in panel.cpp alone plus the version string. What it
    taught:
    - **A shared struct is gated, not extended.** BigLayout's new fields,
      kRecent 6, kGraphCols 228 and F_RING exist only on the square;
      changing them for everyone would have moved the MF35's code.
    - **A skin framed is a sub-canvas, not a shifted scene**: the same
      stride, a pointer 80 rows on, and its own dirty queue moved 80 rows
      down into the panel's after each tick (skin.cpp). The scene and its
      LED maps never learn they are framed. The mat is painted when the
      copy starts, which is also every redraw after silent.
    - **Switchboard's free lamps go dark on a closed or shutting-down
      board, on every board** (Rob, 2026-10-01: every board with a strip,
      wired or on a panel). lights.cpp changes in every image; at the
      1.2.1 merge each board rides on the version rel-1.2.1 already gave
      it (S3 1.1.5, WS43B 1.0.3, FNCAM 1.0.9, ESPCAM 1.0.6, WS2 1.0.4,
      ETH 1.0.3, MF35V2 1.0.0), the MF35 takes this lane's 1.1.4 over
      rel-1.2.1's 1.1.3, and the WROOM moves with the core.
    - **A lamp's gleam scales with the lamp.** drawLed put a half-white
      line on every lit lamp's second row whatever its brightness, so the
      drive light idling at 10% read as a whitish line over black (Rob:
      "that first light in the LED strip", the drive lamp left of the bar;
      the 4.3B draws it the same way). With the gleam scaled, the idling
      drive lamp (amber at kIdleGlow 24 and 10%, about 11 on glass) went
      black on black, and Rob saw it "completely missing": the half-white
      gleam had been the only visible part of it. A lit lamp now has a
      floor of 40 in its brightest channel, hue kept; the free lines' dim
      blue (about 51) is above it. **Fixing how a thing looks can remove
      the only reason it was visible**; look at what is left.
    - **A test that checks under a board's define must see board.h.**
      `host/test_panel.cpp` included only panel_gfx.h, so
      `-DBBS_BOARD_GT_4848S040` never set BBS_PANEL_SQUARE and its square
      block compiled away: a passing test that checked nothing (the code
      review found it). It includes config.h now, with an `#error` if the
      profile's define arrives without the square.
    - **A framed picture still lights only when whole.** flush() lights the
      glass when the rectangle being sent empties, safe only while a whole
      frame is one rectangle; the framed skin queued the mat as two and the
      picture as a third, so a missed band could light the glass early. It
      now queues the whole glass once, at the copy's end.
    - Static DRAM +616 against the spec's ~300: the ring field's and two
      recent rows' keys (240), the framed skin's queue (~200), the longer
      sweep (136). Not built: the photo show's square geometry (1.2.1
      lane D) and the square stock skins (screen-artist). The stock skins
      are not in any image (`stockFiles` is empty); a sysop copies them to
      the card.
  - **The load line and the drive icon (G4848 1.0.2, every panel board),
    built to internal/tty-ux-panel-load-line-2026-10-01.md** after Rob
    still saw the drive lamp as a dead LED ("LED issue persists"). The lamp
    leaves the foot; an 11 x 9 HDD glyph after the card shows the drive
    light's state (`lights::panelDisk`, the style's own decision on its
    last frame, at full level); the header's rail goes 2 px and the dot
    paints it with the loop's load level, sampled every 250 ms from two
    core counters (`Bbs::takeLoad`, `BBS_HAS_LCD` only). What it taught:
    - **A lamp that shows a level needs the state, not the pixel.** Three
      rounds went into drawing the drive light's frame on glass (gleam,
      floor); the frame is a brightness for a pixel in a case, 10% as
      shipped, and on glass that is a dead LED whatever the drawing does.
      The icon takes the decision behind the frame instead.
    - **The dot stood aside every frame under a busy strip**, harmless while
      it was only the "alive" cue, fatal once it is the pen of a time line.
      A behaviour that is fine as decoration has to be re-read when it
      becomes data.
    - Skins' `load` source is queued for the skin format's next minor.
  - **The load line's gradient and thick red (1.2.0-panel.1; S3 1.1.5,
    WS43B 1.0.3, MF35 1.1.5, WS2 1.0.4, G4848 1.0.3)**, from the spec's
    revision 1 after Rob saw the four flat levels on the glass. The level
    ladder is gone: the shown figure is a duty, 0 to 100, on a two-leg ramp
    (flat idle blue under 15, blue to green to 40, green to yellow to 75),
    with red and a long pass hard steps over it. The four old edges all keep
    their place and change meaning from "which of four" to "how far along".
    What it settled, each worth keeping:
    - **A named colour marks the TOP of its band, not the bottom.** That one
      re-reading is what buys the sweep without moving any edge: full yellow
      now means one point off Rule no. 1, which is a better signal than
      yellow at 40%, and nothing a sysop learned about the edges changed.
    - **Red is never a blend endpoint, in either direction.** A fade in would
      make 70% look like a warning and a fade out would draw a recovery that
      did not happen. It steps in and steps out, which is also why it does
      not walk back through yellow and green: after one slow pass on an idle
      board the line is red for 2 s and then blue, and that reads as "that
      happened, it is over".
    - **The easing runs under the held red**, so the real duty is tracked
      beneath it and the hold's end reveals where it got to. A hold that
      also froze the value would have made every red end at red.
    - **The thick mark was already being drawn.** `dotErase` has always put
      back the row above the rail and the row below it, because that is the
      dot's own body, so "an extra pixel above and below for red" is a
      colour decision inside one function: no second rectangle, no dirty-rect
      change, no state saying how thick the trail was, and the one-lap
      lifetime comes free from the dot's footprint. The rule for a future
      glass is in the Layout's own comment: **the rail owns one row above and
      one below, and a layout that cannot spare them moves the rail down a
      pixel** rather than thickening only where there is room, or the same
      event reads two ways on two boards.
    - **Bug the spec found by auditing the clearing paths, not a test:**
      `railGrey` (the touch wake) filled the rail's rows only, so the two
      edge rows kept the last lap's red for up to a lap after a wake.
      `redrawAll` covers them (the band owns the row above, the glass's kBg
      the one below), and start, silent mode ending, a skin handing back and
      the photo viewer handing back all reach `redrawAll`, so that was the
      only hole. Same shape as every other "a path that writes less than the
      footprint" bug here.
    - `mix` interpolates the packed RGB565 tokens, while the spec's
      checkpoint table was computed from their nominal hex, so three of its
      ten shades land one 565 step out on one or two channels: the smallest
      change the glass can show. Interpolating nominal triples instead would
      mean a second copy of the palette, which is worse.
    - The enum went rather than becoming a word lookup: PANEL's words read
      the same three edge constants the ramp does, so no threshold lives in
      two places and the glass has nothing to read.
    - **The code review's one real find, and it is a shape worth keeping:
      `static_cast<int32_t>(until - now) > 0` is only "not yet" while the two
      are within 2^31 ms.** A hold stamp kept for ever reads negative for
      24.86 days and then POSITIVE again for the next 24.86, so a board that
      had one slow pass and then ran quietly for a month would have shown a
      solid thick red rail. The parent build was safe only because the same
      test was ANDed with a level no stale timer could produce; promoting the
      timer to the thing that drives the colour is what exposed it. **A
      deadline compared this way must be retired to 0 once it passes**, and
      the retiring has to happen inside a clock that is guaranteed to run
      (here the 250 ms sample). No host test could see it: nothing runs the
      panel for 24 days of millis, and the fast clock shortens the fuse
      rather than revealing it.
    - And: the thick rows key off the rail's own colour, not the override
      byte, because the gap branch can leave a duty over 75 standing after
      the hold runs out and the two would then disagree. One source for "is
      this red" rather than two that have to agree.
    - Static DRAM +5 before padding on the panel boards, not the spec's
      claimed "2 bytes back": it counted the level byte out and the shown
      duty in but not the override byte or the long pass's own hold.
  - **No IMU and no PMU** (Rob asked about auto-rotation and an AXP2101):
    a boot-time scan of the touch bus (19/45) finds only the GT911, at
    0x14 and 0x5D; nothing at 0x34 or 0x68-0x6B, nothing in the factory
    strings, and every GPIO is accounted for, so there is no other bus.
    The battery connector is the IP5306's, which has no bus here. The scan
    stays, one console line a boot.
  - **For the 1.2.1 merge, from the lane's two code reviews:**
    - 42, 47 and 48 are the card's and (47, 48) the ST7701's link both,
      held only as sd settings: with sd off, another plugin could be given
      them and the panel's setup would drive them (it drives 42 high as
      well, whether or not sd owns it). They reach no header, so the risk
      is small; the fix is a pinProblem list for pins a panel shares with
      the card, the sd plugin's own check exempt. **Built in 1.2.1-dev.14**
      in CONFIG's pin-holder check rather than pinProblem (which has no
      key to exempt sd by): `BBS_PINS_PANEL_CARD`, `pinTaken`. A
      hand-edited file can still name one.
    - The release workflow's notes should name the `esp32s3-g4848-` prefix
      when tag_only goes. **Done in 1.2.1-dev.14.**
    - The relay sibling (Y_3) would run this image too, its relays on 1, 2
      and 40 floating from reset; holding them low at start-up is Rob's
      call (on this board they reach only the header). And a WROOM backup
      restored here carries `activity_led_gpio = 2`, which blinks the
      header's L2 and on the Y_3 would click a relay.
    - The panel's first start blocks the loop for 343 ms, measured off the
      boot log (lights done at 5,648, panel started at 5,991): the ST7701's
      setup about 280 ms (two 120 ms waits and the bit-banged words), the
      touch bus about 30 ms (with the I2C scan, which release images leave
      out), the RGB start about 15 ms, plus waiting out one card command
      for the bus. Once a boot, at start-up or when CONFIG switches the
      panel on, as on the 4.3B.
    - COLMOD is the vendor's 0x60 (the first review caught the first cut's
      0x50). Flicker at 45 Hz (the vendor runs 98) has not been looked for
      on purpose yet.
  **When a new board's panel stays dark, flash the vendor's reference firmware first** (Rob, 2026-10-01: "flash the reference version, confirm it works then take the working code out of the RI"), from the factory backup, and confirm the glass lights. Then port the reference implementation's whole bring-up path (reset and power pins, the bus and its mode, the init list and delays, the panel timing and the order of calls), not just its init table. The Guition 4848S040 matched the table byte for byte and still stayed black: our ST7701 setup went out through the S3's SPI2 peripheral on the card's bus and the chip never took it (status read-back 0xFFFF), while the vendor's config, found in the factory image at flash 0x2f4a38, bit-bangs the 3-wire lines as plain GPIOs (ESP32_Display_Panel's 3-wire IO). Bit-banged the same way, it lit. Read the vendor's actual bus config out of the factory image, not only its table.
  **Boards are chosen to maximise what the BBS can do, not to work around
  vendor wiring** (Rob: "not work around dumb vendor BS"). Rejected on
  that ground: the KEYESTUDIO ESP32-S3 PRO (N16R8), whose on-board SD slot
  sits on GPIO 35-37, inside the octal PSRAM bus, so PSRAM and the card
  slot cannot both work.
- **The hardware preview branch, 1.1.2-hw.1** (rel-1.1.2-hwpreview,
  2026-09-28): v1.1.2 plus the four lanes merged in order (board-ws43b,
  board-ws2, board-wseth, board-mf35-112), for Rob's
  `v1.1.2-hardware-preview` tag. WS43B 1.0.1, WS2 1.0.2, ETH 1.0.2 (the VFS
  table), MF35 1.1.1. CHANGELOG 1.1.2-hw.1 has the list. What the merge
  settled, worth keeping:
  - **Two touch mechanisms, one capability**: `BBS_HAS_TOUCH` plus
    `BBS_TOUCH_POLL` for the 4.3B's polled GT911 (the new I2C driver);
    without POLL it is taps on INT (the legacy driver, the camera's SCCB).
    Never let the legacy `driver/i2c.h` code compile into an image that uses
    `i2c_master`: the IDF refuses both drivers in one image.
  - **switchboard is the 4.3B's version** (Rob's pick, 1.1.2-hw.2): a free
    line stays dim dial blue whoever is on. The merge first took the
    Touch-LCD-2's (free lamps dark while anybody WHO shows is on).
  - `plat::chipTemp` is tenths of a degree; the system row's warm step is
    `BBS_PANEL_TEMP_WARM` (65 on WS2, 60 elsewhere).
  - The Makerfabs' big-glass band word is `F_BWORD`; `F_WORD` is the 4.3B's.
  - release.py's `PREVIEW_TAGS` maps `v<X.Y.Z>-<name>` to sets; a plain
    `v<BBS_VERSION>` never builds a tag_only set.
  - **Not built in that session**: the cloud environment's network policy
    refused `api.registry.platformio.org`, so no env was compiled and no
    DRAM figure read. Build every env (delete `sdkconfig.<env>` first) and
    run `release.py --tag v1.1.2-hardware-preview` locally before the tag.
- **The Waveshare ESP32-S3-Touch-LCD-4.3B, WS43B 1.0.0** (board-ws43b from
  v1.1.2, 2026-09-28, COM23; one of three boards in Rob's
  `v1.1.2-hardware-preview`). CHANGELOG has what a sysop sees. Worth keeping:
  - **An RGB panel needs no frame buffer.** `flags.no_fb` and an IRAM
    `on_bounce_empty` that doubles a 400 x 240 PSRAM picture into four-line
    bounce buffers: a quarter of the PSRAM traffic, no 768 KB buffer, and
    12.8 KB of internal RAM. The demos' ten-line buffers (32 KB) left the
    largest free block at 11 KB on the bench; four lines left 27.6 KB, with
    heap free 57 K and low 50.7 K, close to the stick's.
  - **XIP from PSRAM is what makes the RGB bus safe with LittleFS.** With
    code and rodata in PSRAM, IDF 5.3.1 keeps the cache on through a flash
    write (`SPI_FLASH_CACHE_NO_DISABLE`), so the refill can read PSRAM; the
    IDF's own comment says a PSRAM read with the cache off crashes.
  - **The refill interrupt runs on core 1**, the core that started the
    panel. Idle SYS on the bench: loop avg 881 us of work, near the stick's
    ~1,000; measuring it under callers waits for Rob's go.
  - **The CH422G has one direction bit for all eight IO pins**, so the
    isolated inputs cannot be read without letting go of the backlight, both
    resets and the card's chip select. Not read.
  - **Rob's rules from this lane (2026-09-28):** no testing of any kind
    without his explicit go (code review always runs first and is exempt;
    building and flashing to see a board boot are not tests); no performance
    testing until builds are live; questions for Rob go to the coordinator,
    photos to Discord. Screen work goes through tty-ux first.
  - **The idle strip is not a sweep** (Rob, on the glass: the Larson
    scanner "looks like shit" there). switchboard is a lamp a line: a
    caller's line in rank colour, a free line dim steady blue flickering
    with RX and TX.
- **The Waveshare ESP32-S3-Touch-LCD-2, WS2 1.0.0** (board-ws2 from
  v1.1.2, 2026-09-28, COM24; ships in the combined
  `v1.1.2-hardware-preview`). The first board with a panel AND a camera.
  Pins from Waveshare's schematic PinOut table and netlist, which match its
  demo on every pin (release-prep/ws2/pins.md); panel layout from
  release-prep/ws2/tty-ux-panel-ws2-2026-09-28.md. What it taught:
  - **The panel and the TF slot share SPI wires** (MOSI 38, SCLK 39).
    `BBS_SPI_SHARED` puts both on SPI2, raised once. A card command holds
    the bus from start to end, a write's busy wait included, so every card
    command runs under a mutex that lcdDraw only TRIES: a band is skipped
    to a later tick rather than the loop waiting behind the card (Rule
    no. 1). The slot's CS is driven high while the panel talks with no card
    mounted. CONFIG needs the panel's `pinShares` for the two shared pins,
    or saving either page is refused.
  - **I2C on IDF 5.3 means the legacy driver** wherever the camera is:
    esp32-camera 2.1.7 builds its SCCB on `driver/i2c.h` below IDF 5.4,
    and the two drivers cannot share an image. Touch is asked once at start
    on port 0 and then read as taps from INT by an ISR: no I2C on the loop.
  - Only GPIO 18 is free for a sysop; 43/44 are the console port to CONFIG.
  - **WS2 1.0.1: every snap was refused for memory**, as on the ETH board:
    `kCamDmaBlock` asked for the ESP32's 33 KB. On the S3 the driver takes
    16 x 1 KB for JPEG and at most CAMERA_DMA_BUFFER_SIZE_MAX (16 KB in the
    board's layer) for raw, so an S3 camera board asks for 17 KB, and a
    static_assert refuses an S3 camera build whose layer does not set it.
  - **A shared bus needs every other device's CS high before the first
    card clock.** The panel's CS is GPIO45, a strap pulled low at reset,
    and the card mounts before the panel starts; the ST7789 took the card's
    traffic as commands and drove its bidirectional SDA (MOSI) back: CRC
    errors on every boot mount. `panelQuiet` holds it high. Open: a sysop
    who turns the panel off and gives 45 to another plugin loses it at the
    next SD MOUNT (refusing 45 by name would refuse the panel's own CS).
  - Rob's panel notes, for every glass: the temperature with a CPU icon,
    and a strip effect with meaning (`switchboard`, shared with the 4.3B:
    nodes while callers are on, dim steady lamps flickering with real
    traffic when nobody is; Rob rejected the KITT sweep; round lamps here).
- **The Waveshare ESP32-S3-ETH, ETH 1.0.1 on 1.1.2** (board-wseth,
  2026-09-28, COM25). Pins and sources in `release-prep/wseth/pins.md`,
  the factory flash in `release-prep/wseth/factory-16MB.bin`.
  - **An S3 camera needs 17 KB of internal DMA, not the ESP32's 33** (ETH
    1.0.1). `kCamDmaBlock` was the ESP32's I2S figure, and every snap on
    this board was refused for memory with the largest block at 27-31 KB
    (SSH's task stack is internal). The S3 takes 16 x 1 KB for JPEG and
    up to `CAMERA_DMA_BUFFER_SIZE_MAX` for raw frames, so an S3 camera
    board sets that to 16384 in its layer and platform.h asserts it. The
    Freenove's 40 KB reserve pool made it worse here. Any other S3 camera
    lane (WS2, MF35) needs the same line. Snaps then took about 5 s.
  - The camera on the bench's board is an OV5640 (the wiki is right).
  - **Ethernet first, Wi-Fi as the fallback, board-gated** (`BBS_HAS_ETH`).
    IDF 5.3.1's own W5500 driver (in-tree, `CONFIG_ETH_SPI_ETHERNET_W5500`
    in `sdkconfig.defaults.wseth` only; `esp_eth` is required only when
    that is on). Its own netif `ETH_DEF` (mDNS's predefined Ethernet
    follows it), route priority 128 over the station's 100. The radio
    always starts (Improv, the fallback, the 1.2.0 link) but is held
    (`s_ethHold`): it dials only after the wire has had no address for
    10 s from boot or 3 s after losing it, and is disconnected when the
    wire is back, except while Improv's trial or scan has it. Listeners
    are INADDR_ANY, so a switch moves no listener; callers on the lost
    interface drop. `ethernet = no` is Wi-Fi alone.
  - **The camera's power is a P-FET on GPIO 8** (gate pulled up by 10 MΩ,
    pulled down by GPIO 8 through 1 MΩ): off at reset, on while GPIO 8 is
    low. esp32-camera's PWDN does exactly that at each bring-up, so
    `BBS_CAM_PWDN 8`. Found in the schematic and confirmed by an ESPHome
    user's report; Waveshare's wiki does not mention it.
  - **The directory cuts the system badge at 40 characters.** "ESP32-S3 ·
    8 MB · PSRAM · Ethernet · ETH 1.0.0" is 46, so this board's badge
    drops PSRAM for Ethernet (`plat::hardware`); HARDWARE still shows it.
  - **The 1.2.0 link needs the radio started, and it is**: on Ethernet
    the station is started and unassociated, so ESP-NOW would have to set
    its own channel (nothing to follow), which the link lane should know.
  - **Bring-up on COM25 (2026-09-28)**: link 100 Mb/s full at 2.1 s,
    DHCP address at 3.1 s, listening at 3.2 s, NTP, SSH on both ports and
    the card up by 3.8 s; setup, telnet login and SSH login over the wire.
    Static DRAM 265,456 of 341,760 (the stick 254,288), image 1,427,712.
    SYS's Radio row read "min SLEEPING" on the wire (the unjoined
    station's idle default); it says "standby" there now.
  - **The other boards' images**: every application object and library
    identical to v1.1.2's, built at the same path, except `main.cpp.o`'s
    `app_main`, where 8 immediates differ: the `__LINE__` numbers that
    `ESP_ERROR_CHECK` bakes in, moved 24-25 lines by the ETH blocks above
    it. A comparison across worktrees is meaningless (`__FILE__` paths),
    and linked images move by call relaxation between any two links.
    `release-prep/wseth/objsnap.py` does the comparison.
  - The code review's socket answer: the W5500 netif, mDNS (raw PCBs,
    `MDNS_NETWORKING_SOCKET` off) and SNTP take no lwIP sockets, so the
    16-socket budget and `busyFits` are the stick's. The older line in
    this file that the listener, mDNS and SNTP take three is out of date:
    only the listener is a socket.
- **1.2.0: the µnleashed link, camera satellites and the door framework**
  (Rob, 2026-09-26). 1.1.2 stays a patch and ships first; this is 1.2.0,
  built in parallel lanes now and merged after 1.1.2.
  - **The link:** one ESP-NOW protocol, specified before it's built:
    pairing with encryption, following the router's channel, sequenced
    frames reassembled on the background runner, sessions. It has two
    message families from day one: camera and door. It lives in the core,
    so every board (the WROOM included) can use it.
  - **Camera satellite:** a cheap ESP32-CAM (no card needed) running its
    own small firmware adds a camera to ANY board, placed anywhere in
    radio range. On request, on a timer or on motion, it sends the JPEG
    to its BBS, which files it in Photos like a built-in snap. Repo
    **unleashed_camsat** (the satellite firmware plus its BBS-side
    plugin).
  - **Each plugin gets its own repository** (Rob). The core needs a way to
    build external plugin repos into the firmware; the link lane designs
    it.
  - **The door framework:** the door protocol (who the caller is, their
    terminal and minutes, "finished" and "time's up", several callers per
    box) over the link, and over serial later. The building-game door
    (IDEAS.local.md, private) gets its own repo later: **not built now**.
  - **One satellite, many boards** (Rob, 2026-09-27: "Having one camera
    accessable by 5 boards would rock ... make it happen and im sure we
    have a CONFIG SATS in it"). Up to 5 boards per satellite, each with
    its own keys, removable and revocable. There is also CONFIG sats,
    one page for every paired satellite (name, status, pair and unpair,
    what this board receives), taking in CONFIG cameras and CONFIG
    camsat. ESP-NOW shares the Wi-Fi channel, so every board sharing a
    satellite must be on the same channel (in practice the same router).
    The board tells the sysop when that fails, never failing silently.
    Being built on the link lane for 1.2.0.
  - **`SD FORMAT`, 1.2.0** (Rob, 2026-09-28). A sysop command that formats the card FAT32:
    - it shows the card's size first and asks the sysop to type YES;
    - it runs on the runner with a spinner, never on the loop;
    - it costs a few KB of flash (the FAT library's formatter is already linked).

    Mounting still never formats on its own (format_if_mount_failed stays false). A card that won't mount is more often somebody's files than a blank card.
  - **CONFIG names for cameras and sats, settled by Rob 2026-09-28** ("we cant have config camera and config cameras thats confusing"). One word per thing: the camera is the hardware, photos are the system, a sat is a device.
    - **CONFIG photos:** the photo system on every board. The auto-show (show new, 10 s) and which kinds trigger it (snaps, motion, timelapse), the default camera, per-caller snap limits, retention.
    - **CONFIG camera:** only the built-in camera's own hardware settings, and only on boards that have one.
    - **CONFIG sats:** the list of paired sats.
    - **CONFIG sat <name>:** one device, including a camera sat's own camera settings.
    - CONFIG cameras goes; its name stays as a quiet alias for CONFIG photos.
  - **Swipe photo gallery, 1.2.0** (Rob, 2026-09-28: "swiping left or right to show the last pictures from the camera or sat camera. Most boards with displays can do this. Implement in 1.2").
    - On touch panels (the 4.3B, the 2", and the Makerfabs if it has touch), swiping steps through the latest photos from any camera, built-in or sat.
    - Decoding uses the skins' JPEG path on the worker, never the loop.
    - The spec is internal/tty-ux-panel-gallery-2026-09-28.md; it's built once the new board profiles merge into 1.2.0.
    - **Rob's decisions on the spec:**
      - no slots and no ring: the viewer reads the Photos folder on the card, one file per swipe, with a slideshow that steps through the files and a progress indicator while a file loads;
      - "Photos should feel like a separate system, not bolted on to the display": the viewer is its own mode with its own frame;
      - the auto-show ("show new photos instantly", 10 s) and its triggers live in CONFIG camera;
      - the photo-name clash only needs a simple fix;
      - the other defaults as recommended.
    - **ESP-NOW redundancy** (internal/link-redundancy-2026-09-28.md). **Store-and-forward is 1.2.1** (Rob): the sat keeps pictures in PSRAM (camera sats rarely have a card) while no board can take them. **The sysop is notified when photos are lost for lack of connectivity.**
  - **Names, settled by Rob 2026-09-27:**
    - **sat**, plural **sats**, short for satellite, is every box on the link. SATS lists them.
    - An **orbiter** feeds the board data: camera, remote control (GPIO), sensors, Home Assistant.
    - A **door sat** is one a caller goes into, with **UPLINK name|n**. The program on it is still a door.
    - **BEAM is rejected**; the site's selftest refuses it.
    - camsat stays only as the firmware and repo name.
    - Every word lives in src/core/satwords.h on the link branch.
    - Sat kinds shown as coming, with no dates: remote control, Home Assistant, relay ("one hop, not a mesh"), custom, door. The feasibility note is internal/sat-types-2026-09-27.md on the link branch.
  - **Satellite install pages** (Rob, 2026-09-27): each satellite type
    gets its own install page on the main site, under /satellites, with
    a hub-and-spoke animation (the ESP32 as a globe, satellites
    orbiting) and "How it works". "Build one" says a camera can be added
    later with a satellite.
  - **Recommended hardware changes:** the Waveshare S3 plus a camera
    satellite is the best setup today (Rob). **The best-looking display
    so far is the Waveshare 4.3B** (Rob, 2026-09-28), which is the
    display pick when the board picks are redone. The site and the board
    picks are redone once the satellite works.
  - Bench: the ESP32-CAM without a card on COM15 as the satellite, and
    the Waveshare S3 on COM12 as its BBS.
  - **Split (Rob, 2026-09-26):** 1.2.0 is the hardware release: the link,
    camera satellites, the door framework, the panel skins and the
    Makerfabs board. **1.3.0** takes the rotating /i pages, the BBS
    classics (sysop chat, oneliners and censorship, CALLS top-10 stats,
    voting booth, credits, FILE_ID.DIZ) and the camera boards' PSRAM
    memory move. The entries below that say "1.2.0" for those items now
    mean 1.3.0.
  - **The link lane (rel-1.2.0-link, 2026-09-26)**: LINK.md is the spec,
    written first. Rob's decisions on it the same day: our own AES-128-CCM
    on every frame, header as associated data, ESP-NOW peers unencrypted
    (the 5.3.1 receive callback cannot say whether a frame was decrypted,
    and MACs spoof); 8 pairings; pairings out of the backup; a core `doors`
    plugin; shared photo filing with files owning FILES.BBS; camsat in
    every image, off by default; a serial box trusted by the wire.
    - Built: the engine (`src/core/link.*`, `ulink::` because `link` is
      POSIX's), the crypto (`linkcrypto.*`), the families' layouts
      (`linkfam.h`), the radio (`src/platform/linkradio*`, UDP on the host),
      the `link` and `doors` plugins, `src/core/photos.*`, and plugins in
      their own repositories (`plugins.lock`, `tools/plugins.py`,
      `tools/pio_plugins.py`, `ext_plugins.h`, `UNLEASHED_PLUGIN_API`).
    - **The first bench number moved the design**: mbedtls_ccm costs 320 us
      a frame on an ESP32 and 1,000 us on an S3 (camsat bench), against
      Rob's 100 us line for work on the loop. linkcrypto now does the same
      CCM as one CBC and one CTR call: 78 us to seal and 78 to open on the
      S3 in the real -Os build (963 for mbedtls_ccm in the same image). The
      per-block peripheral lock was the cost, not the hardware. The ESP32:
      93.6 / 94.7 us.
    - **The second bench round moved it again (Rob adopted, 2026-09-26)**:
      a whole control frame on the loop is 150-184 us, over the line, but
      control frames are a few a second so they stay; a loop taking eight
      frames a pass lost half a picture at 24 Mbps, so **bulk fragments
      never touch the loop**: the radio sorts them into a second ring
      (by `nfrag`, unauthenticated, a routing decision only) and the runner
      job opens and sinks them (`pumpRx`, `pumpBulk`) under the engine's
      recursive lock. Also: 11g 24 Mbps per peer with a 1 Mbps fallback
      after three MAC failures (back after 30 s clean), four frames
      outstanding, DISCOVER dwell 20 ms, the host silent while off its
      router, BEACON the only channel a peer trusts, a sleeping sender's
      fast rescan, LR off (gateway pings 29-55 ms). LINK.md has the table.
    - Code review (1.2.0-link.5): pairing became commit-then-reveal; HELLO
      is HMAC-tagged with a boot epoch; a stopped link's runner job is
      fenced off (`Radio::live`, the graves); doors retry CLOSE (ST_CLOSING)
      and stop before the link; an external plugin's `PF_CORE` is ignored
      and duplicate names refused.
    - **The first real pictures (camsat, link.4)**: 5 of 5 filed but 17 KB/s.
      A session closed straight after its picture lost its last ACK, and the
      satellite reported a filed picture as failed; now a closed session
      waits for the ACK it owes and leaves a tombstone. Bulk ACKs waited for
      the loop's tick; the runner sends them now. Both in link.5.
    - **One SNAPSHOT (link.6, approved 2026-09-26)**: `photos::Camera` is
      the camera registry; the core owns SNAPSHOT and CAMERA
      (`src/core/cameras.cpp`), the built-in camera is 1, satellites follow
      by pairing, CONFIG cameras sets the default, and a caller's limits
      are ONE budget across all cameras (Rob). camera.cpp lost its command
      table and its limits table to the core: a small edit, but it touches
      a file 1.1.2a rewrote, so it is a merge point.
    - **Rebased onto main at b278284 (link.7, 2026-09-26)**, after 1.1.2
      part 1 and SSH; the pre-rebase history is kept on origin as
      rel-1.2.0-link (the rebased branch is local only: replacing it there
      is a force push, Rob's call). The link's job found
      `core/runner.h` by itself. The camera now files through `photos::`
      and provides Photos; the file areas ask `photos::present`/`levels`,
      so Photos (12) and Timelapse (13) are on every board, shown while a
      camera or satellite runs. Bulk window 64 with PSRAM, 16 without.
      Open, for Rob: the S3's internal heap was 26-36 KB free with a
      satellite snapping on link.6 against 65 KB on link.5's old layout
      (camsat bench); the SSH preview's share is the suspect.
    - **Rebased again, onto main at a3dcf01 after the v1.1.2 tag (link.12,
      2026-09-27)**, pushed as rel-1.2.0-link-r3 for the merge. The
      conflicts were in the build and test plumbing (host/Makefile's
      formats target, harness.sh's --no-build rule, release.py's nano
      check, testclient's pick_selected), not in the link. The link's and
      camsat's formats pass check_formats.py. Delete the generated
      `sdkconfig.<env>` files after such a rebase: board.h refuses a
      stale one.
    - Retries count only while the far end is heard and only for a
      session's oldest message: the first version failed a session behind
      one lost frame, and a channel hop killed sessions that should pause.
      The simulated radio in `host/test_link.cpp` found both.
    - Measured on the WROOM (link.4): 142 bytes static, 34,293 flash, ~15 KB
      heap while on. Tests: test_link (115, ASan/UBSan; TSan cannot link in
      this WSL), `--only=radio` (a pretend door box, `host/linkpeer`),
      `tools/test_ext_plugin.sh` (13).
    - At the 1.1.2 merge: the link's job goes on the runner by itself
      (`__has_include`); camera.cpp and files.cpp move onto photos.* then,
      not before, because 1.1.2a rewrote both.
    - **One satellite, several boards (link.8, Rob's go 2026-09-27: "Having
      one camera accessible by 5 boards would rock")**. Design record
      `internal/link-multiboard-2026-09-27.md`, rules in LINK.md. 5 boards
      a satellite, each its own key; the first is the owner (shares,
      revokes, its camera settings used); one Wi-Fi channel for all, said
      in words to a sysop whose board is on another. Lessons:
      - **A clock that starts small hides `reached(now, 0)`.** pairAnswer
        armed PAIR_DONE with 0, false for half the millisecond clock's
        range: pairing on a board up 24.8 days never finished. linkpeer's
        wall-clock millis found it; test_link now pairs at 0x90000000.
      - **A window that serves someone new must keep serving everyone
        else.** The first share hopped every channel for two minutes and
        every session on every board died; the code review found it, not a
        test, because no test kept a session open across a window. Each
        review finding now has a test that fails on the code before it.
      - **Every pairing state needs an end.** A share that stopped part
        way (a No, a stray OFFER) wedged the satellite for good.
    - **The door's way out is 0x03 three times** (link.8), not Ctrl-]:
      0x1D is PETSCII cursor-right, and telnet clients keep Ctrl-]. The
      naming proposal (internal/naming-satellites-2026-09-27.md) found it.
      User-visible satellite words live in `src/core/satwords.h` until Rob
      picks the names.
    - **SATS and CONFIG sats (link.9)**, to internal/tty-ux-sats-2026-09-27.md.
      A caller's SATS never shows the radio, the keys, the other boards or
      the firmware, and `test_sats` checks it by content, plus that the
      check finds all five in staff's view (it first missed "Channel   6":
      a leak check needs its own proof). Camera numbers are fixed (built-in
      1, set 2 to 9, else lowest free). CONFIG sats is built from linkp::
      into the plugin page's tables, no static RAM of its own. Share and
      Unpair leave the form and ask (y/N) on the sysop's screen: the first
      cut acted on the Enter, and an Enter is how a sysop walks a form to
      Save (code review; the line-mode test could not see it, because line
      mode already asks "open (y/N)?" for every button). `tools/harness.sh --ext camsat` tests a
      plugin from its own repository end to end, with host/linkpeer as a
      camera satellite.
    - **The satellite's side is unleashed_camsat, branch multiboard**: a
      SNAP queue (2 a board, 8 in all, round-robin), an EVENT group (300 ms,
      one capture, one transfer a board, the owner's texts), owner-only
      settings, per-board wants, its own awake timelapse clock, NVS boards
      migrating the one-board pairing. The scheduling is a pure header
      (`firmware/src/satsched.h`) with a host test. Named satsched.h, not
      sched.h: pthread.h includes the C library's sched.h, and ours shadowed
      it. **State kept for "the peer" had to become per peer**: the
      satellite's 1 Mbps fallback was one entry for the radio, so sending
      to two boards in turn reset it at every change of destination and the
      fallback never held. Anything singular written for one board is a
      suspect once there are five. A board whose link comes back after a reset
      is tried at 24 Mbps at once, not after 30 s (a probe: a marginal path
      falls back again within about a second).
    - **The words, settled by Rob 2026-09-27 (link.10)**: sat, sats;
      **orbiter** for the data kind (camera, GPIO, sensors, Home
      Assistant); **door sat** for the kind a caller goes into; **UPLINK**
      is the verb (`UPLINK n`, `UPLINK name`), BEAM rejected. No shortcut.
      The board's lines: `--> Uplinking to shed...`, `--> Home is Ctrl-C
      three times.`, `--> Back home.`, each within 39 columns. All in
      `src/core/satwords.h`. A sat's type is camera, door, gpio or sensor
      (LINK's kind column, link.11); "camsat" is only the firmware and repo
      name. `Bbs::markedLine` went public for it. What other sats would
      take: internal/sat-types-2026-09-27.md (relay, GPIO, Home Assistant,
      custom; nothing in 1.2.0, an LR bench test first).
    - **CONFIG photos, CONFIG sat <name> and the same-second clash
      (photo-names, link.13 and .14, 2026-09-28).** The limits
      (`photos_per_hour`, `photos_per_day`) and retention (`photos_keep`,
      `photos_max`, `photos_floor`, `photos_tl_keep`, `photos_tl_max`) are
      top-level keys. The coordinator's migration rule: the camera's old
      `[plugin:camera]` lines are read while no `photos_` line stands for
      them (syscfg folds them at parse, so a restore of an old backup works
      too); the first CONFIG photos save writes every `photos_` key and
      drops the old lines, so a file never keeps both, and a `photos_` line
      wins where both are there. CONFIG camera hides them, CAMERA SET
      refuses them. CONFIG sat <name|n> opens one sat; a camera sat's page
      has Camera settings (camsat's page, listed in CONFIG only while off).
      The same-second clash: the next second's stamp, up to five on
      (`photos::fileAs`, `camrules::laterName`); plugin API 1.1.
    - **Pruning for every camera (photo-names, link.15, Rob's decision
      2026-09-28).** Retention moved from the camera's survey into
      `photos::` (Tally, pruneSoon, systemFolder, tally, tick): a job on the
      runner posted by `photos::tick` from `Bbs::tick`, after every
      `fileAs`, a new provider, a retention change and once a day, only
      while something provides Photos. The camera reads `photos::tally()`.
      motion/ (MO-) is a group of its own kept by the timelapse's limits
      until CONFIG photos has its own (code review: unlimited, a PIR fills
      the card in days and every prune gets long). A prune is posted 2 s
      after the last filing, with the runner free and no registered camera
      busy (a sat is busy from its ask to its last fragment), never between
      two slices of a transfer; its FILES.BBS tidies go to the file areas'
      queue from the loop as it has room, one slot kept for a description
      (`files::photoEditRoom`); camsat refuses under the floor (API 1.2). The removal pass matches a photo by its folder's name, not
      its place in the card's list; a walk that could not see every photo
      judges the floor by the card's free space. Unit test
      `host/test_photos_cfg.cpp` (the `photos_` line wins). Static DRAM off
      the ELF: WROOM 165,656 (15,080 free, +504 on link.14), Freenove
      176,544 (4,192 free, +56), ESP32-CAM 177,952 (2,784 free), S3 256,000
      of 341,760 (+504).
- **1.2.0, final scope (Rob, 2026-09-29), shipping today.**
  - **In it:**
    - the link, sats, doors and UPLINK, SATS and CONFIG sats / sat <name>;
    - one SNAPSHOT for every camera, CONFIG photos, and pruning for every camera;
    - the four S3 boards (WS43B, WS2, ETH, MF35) promoted to full release;
    - panel skins;
    - switchboard lights;
    - external plugins;
    - the snapshot UX: `SNAP n`, "Contacting camera sat #n..." with the spinner, busy messages in the same style, failures naming the camera;
    - sat errors appended to `camsat-<n>-errors.log` in the card's Logs area (Rob: "we overthought this", no mail);
    - SATS and CONFIG sats saying plainly that an ETH board on the wire can't pair sats.
  - **Main merged both branches at 334f230** (1.2.0-link.16). All 19 envs build with 0 warnings. Static DRAM free: ESP32-CAM 2,720, Freenove 4,192, WROOM about 15,080.
  - **Out of it:**
    - SD FORMAT, dropped (format off-board; about 2 KB is not zero);
    - the pre-tag regression: Rob chose smoke tests, and the full regression runs after the tag, cloud first. I argued for running it before the tag in the cloud, and Rob said no;
    - the PIR test (later, Rob's hands);
    - the swipe gallery (1.2.1+);
    - store-and-forward (folded into camera sat 2, 1.3.0+);
    - ham radio (1.3.0).
  - **Ship process:** flash every bench board to the release candidate (SHUTDOWN first), Rob confirms they connect, then tag v1.2.0 and the camsat release together.
  - **What happened (2026-09-29):** Rob moved the bench flashes after the tag ("we can flash later, get it on the site with the compiled versions"). The release commit is link.18 renamed 1.2.0, with the board versions unchanged; it was tagged on link.18's smoke runs (all 19 envs built, `make test`, the targeted groups with and without a card, the ETH profile). The Action builds the eight image sets from the tag. camsat had no release pipeline (no workflow, no tags), and the site's fetcher already expects a `camsat` set, so its first release follows separately.
- **1.2.1 queue:** (Rob, 2026-09-30: development starts as soon as he confirms the Makerfabs v2.0 on the glass; the plan as posted to Discord is release-prep's plan-1.2.1.md)
  - **Integration branch rel-1.2.1, 1.2.1-dev.9 to dev.12 (2026-10-01), built; the approved tests run on dev.10 (3a705ac); dev.11 is the merge review's low items (comments, docs, `test_config_serial_rows` asserting the MF35V2's WIRED refusal of 43); dev.12 fixes `test_board_mf35v2`, whose 6 failures in that run (each way) were its own: it walked to CONFIG panel's Pins by DOWN * 5, copied from the v1.0, and the v2.0's touch puts Sleep above Skin. It walks by the row's note now (`cfg_walk_to`), 11/0 with and without a card. The MF35's and the S3's tests still count to Pins and are right for their pages; use `cfg_walk_to` in any new one. dev.13 is the 4.3B's 60 login/shell failures, proven pre-existing against v1.2.0's tree (the same 60, plus 19 there that dev.3's PIN_BOARD fixed): no `LIGHTS_BOARD` row for ws43b (now added; a profile without one SKIPs the lights tests instead of using the WROOM's, so wseth, mf35 and mf35v2 SKIP until each gets a row), and `SD_ROWS_AFTER_READ` 8 on the 4.3B (its CS is the expander's). 161/0 with a card, 158/0 without.** origin/main plus, as merge commits in order, rel-1.2.1a (core, dev.8), rel-1.2.1b (forums, forums.5) and board-mf35v2 (MF35V2 1.0.0, MF35 1.1.3). board-g4848 is not in it (still in bring-up). At the merge: serviceWait and the forums' write wait use `plat::since`; the SyncTERM burst tests moved to PORT + 3917/3918; the MF35V2's VFS line and guard folded into the shared S3 rule; `tag_only` gone for esp32s3-mf35v2 and the workflow's notes name its prefix; PIN_BOARD has the v2.0. All 21 envs (the 18 board and release envs, and since dev.11 the bench-only esp32dev_backuptest, _diag and _wdttest) and the nine host profiles build with no warnings; release.py's pre-checks pass for nine sets. Static DRAM free at dev.10: WROOM 15,048, Freenove 4,112, **ESP32-CAM 2,640** (the floor), LCD-1.47 79,736, 4.3B 77,144, WS2 66,112, ETH 75,400, MF35 80,256, MF35V2 75,000 (dev.9 was 8 more on the ESP32s and Makerfabs: the longer version string). **1.2.1-dev.10, Rob's call:** the boards whose own behaviour moved in 1.2.1 are bumped: S3 1.1.5 (VFS 12, the console-pin rule), WS43B 1.0.3, WS2 1.0.4 and ETH 1.0.3 (43/44 no longer refused as the console), FNCAM 1.0.9 and ESPCAM 1.0.6 (the held timed shot, the size reopen); MF35 1.1.3 and MF35V2 1.0.0 stay, moved already in their lane. Still owed before the tag: the site's FAMILIES and sitekit for esp32s3-mf35v2, and the test plan.
  - **the Makerfabs ESP32-S3 Parallel TFT with Touch 3.5" v2.0 (MF35V2)**, board lane board-mf35v2 from v1.2.0, on COM29 (native USB; the silkscreen and module "MCN16R8" confirmed from Rob's photo): merges into 1.2.1 and goes on the installer when 1.2.1 ships. Rob wants the glass with the USB pointing down as the default. Built as MF35V2 1.0.0 (47ec15f), up at 192.168.0.123; Rob: "looks good on the glass". **At the merge:** remove the set's `tag_only` in release.py, or v1.2.1 ships without it and nothing complains; the site's `deploy/fetch_release.py` FAMILIES and `sitekit.py` (~206) gain `esp32s3-mf35v2`, and the release workflow's notes name the `esp32s3-mf35v2-` prefix, before the tag (the ETH `FLASH_PARTS` pattern). **Merged at 1.2.1-dev.9 (rel-1.2.1):** tag_only gone and the workflow's notes name the prefix (this repo); the site's FAMILIES and sitekit are still owed before the tag. **Buy link for the site** (Rob, 2026-09-30: no referral, not on Amazon): Makerfabs' own page https://www.makerfabs.com/esp32-s3-parallel-tft-with-touch-ili9488.html (what they sell now is v2.0), wiki https://wiki.makerfabs.com/ESP32_S3_Parallel_3.5_TFT_with_Touch.html. **Open on the glass:** taps are read on INT 40, which Makerfabs' own firmware never uses (it polls); a tap turning the header settles it;
  - **the AITRIP ESP32-S3 4.0" 480x480 board** (Rob, 2026-09-30: "Same as the MF35v2 program this one ... include in 1.2.1 release"), on COM30 (CH340 console; ESP32-S3 rev 0.2, 8 MB PSRAM in package, 16 MB flash, MAC b8:1f:3f:aa:60:2c). Board lane from v1.2.0 in progress; the design (likely an ESP32-4848S040-style clone, unconfirmed) is being identified from the factory flash and Rob's photos. Buy link for the site: Rob's Amazon affiliate link https://link.amazon/B09KaJNJM. **Identified: a Guition ESP32-S3-4848S040 (the "86 box" 4"), sold as AITRIP**; the original is https://www.guition.com/esp32-display-module/4-inch-esp32s3-display-module and ESPHome's pinout is https://devices.esphome.io/devices/guition-esp32-s3-4848s040/. **Rob, 2026-09-30: the board's /hardware section lists these as "also compatible"** (same Guition design by their listings; only the AITRIP is benched, so say so): DORHEA's 4" with a temperature and humidity sensor https://www.amazon.com/dp/B0GCMXHQ8M, unverified. **Corrected 2026-10-01 from Rob's screenshot of its feature grid: the "AI ESP32-S3 Smart 86 Box" (Wonrabai, B0FMK5JTLY) is NOT the Guition design**: it has an AXP2101 PMU, a QMI8658 IMU, a PCF85063 RTC, dual mics and audio, which matches Waveshare's ESP32-S3-Touch-LCD-4B, a different board needing its own profile (a candidate, since the IMU, RTC and PMU are useful). "86 box" is only the wall-box size. The generic 4" 5-point listing B0DDTL1CK6 uses the same feature wording, so it is unverified too and stays off the list until checked. Not Waveshare's own 4" 480x480 (B0F3X8C4SK, B0DS9VD1W8): a different design, its own profile if ever. Name it on the site "Guition ESP32-S3-4848S040 (sold as AITRIP and others)". It goes on the installer with 1.2.1 like the MF35V2 (tag_only removed at the merge, the site's FAMILIES and sitekit updated before the tag);
  - **a new photo shows on the panel** (Rob, 2026-09-30, replacing the swipe gallery in 1.2.1: "Snap happens, show pic on screen for 1 minute, if a new one comes in update, after 1 minute stop"). On every board with a display: when a photo is filed (built-in camera or a sat), the panel shows it for one minute, a newer photo replaces it on screen, and a minute after the last one the panel goes back to its status screen. Decoded on the worker through the skins' JPEG path, never the loop; built so the later swipe gallery reuses the viewer. Read as: each new photo restarts the minute (confirm with Rob if that is wrong). **The swipe gallery is in the backlog** (Rob, 2026-09-30), no release; its spec stays internal/tty-ux-panel-gallery-2026-09-28.md.
    **Built on rel-1.2.1d (lane D, 1.2.1-photo.1, 2026-10-01), code-reviewed, not tested; S3 1.1.6, WS43B 1.0.4, MF35 1.1.4, MF35V2 1.0.1, WS2 1.0.5.** CHANGELOG has what a sysop sees. Worth keeping:
    - **Header-only viewer, `src/plugins/panel_photo.h`, included by panel.cpp alone** (a new .cpp would need a clean build to be globbed; the state has internal linkage). The pure half (Frame, `fit`, `box`, `shrink`, `whenText`) is what the swipe gallery reuses, with the scaler and the decode job.
    - **The fit, one rule per shape:** portrait (w < h) the width less 10, two 20 px caption rows; square (w == h) the G4848 spec's 12 px mat and the caption under the picture; landscape 16 px mat, the caption the foot row. Never cropped, never enlarged. 4:3 draws 162x121 (1.47 portrait), 157x118 (1.47 landscape), 230x172 (WS2), 248x186 (4.3B), 354x266 (MF35s), 456x342 (480x480).
    - **Decode at the largest of 1/1 to 1/8 still at least the drawn size** (`plat::jpegDecode(..., scale)`, JD_USE_SCALE is 1 in the S3 ROM's tjpgd.h and the host's), then an area average streamed through a 24-row ring (an MCU row is 16 source rows). Picture and ring in PSRAM: 39 to 188 KB of picture, 30 to 68 KB of ring, the ring for the decode only, the picture until it is in the framebuffer. The output at 1/2^s is exactly w >> s (mcu_output).
    - **Ownership:** the job allocates; the loop takes the picture only after DONE; `end()` and `jobMain` hand over with one atomic (HAND_JOB_DONE / HAND_LET_GO), so a panel stopped mid-decode never leaks or double-frees.
    - **The runner is shared, so the decode keeps out of the way** (code review): not posted while any camera is busy (the runner is the camera's worker and a sat's sink), called off and reposted if one starts, and steps aside at a row of blocks while another job is queued (`runner::waiting`, BBS_HAS_LCD only), four times a photo at most. A newer photo waiting holds the shown one, three minutes at most.
    - **photos::lastFiled / filedSerial** (BBS_HAS_LCD): one record under the runner's lock, the serial an atomic. Kind from the filing: "Taken by" is a snap, else timelapse/ or motion/. The built-in camera sets `Writer::camera`; **camsat does not yet** (one line after `photos::open` in bbs/camsat.cpp, its repo), so a sat is told by being busy or the only one.
    - **CONFIG photos rows** `photos_show`, `photos_show_snaps`, `photos_show_motion`, `photos_show_tl` (yes, yes, yes, no), BBS_HAS_LCD only, last on the page, read live.
    - **Boards without a display are unchanged by construction:** every new line in shared files (photos.h/.cpp, runner.h/.cpp, sysconfig.h/.cpp, bbs_sysop.cpp, camera.cpp) is inside `#ifdef BBS_HAS_LCD`; runner.h's new `#include "../config.h"` was already reached through runner.cpp's own include. esp32dev is the one spot-check build.
    - **Open, for Rob:** the snapper's handle in the caption on a public glass (privacy proposal in the lane report); the watermark carries the handle even when the caption hides it (illegible at these scales, to look at on the MF35); the test plan, not run.
    - **The switch is `photos_show`** (Rob, 2026-10-01: the sysop can switch showing off). The 1.2.2 hamburger menu's Show snaps / Hide snaps toggle (main's 1.2.2 entry) must write this same key, not one of its own; panel_photo.h says so where it is read. Rob also settled the privacy question: the snapper's handle in the caption is fine. A built-in snap shows with its watermark because the viewer decodes the filed JPEG as stored; a camera sat's photo carries the watermark the sat drew itself (camsat's own `watermark` setting, default yes, in the board's words), filed as received.
    - **The pure half is `src/plugins/panel_photo_fit.h`** (1.2.1-photo.3): the frame, the fit, the caption and the scaler, with no platform, so `host/test_panel_photo.cpp` checks them at every glass size; panel_photo.h includes it.
    - **The bench, 2026-10-01, on the Touch-LCD-2 (the photo.3 release image, the Guition and the ETH board off the bus for power).** Every one of the camera's seven sizes showed: 640x480 1/2 427 ms, 800x600 1/2 621, 1024x768 1/4 895, 1280x720 1/4 1,009, 1280x1024 1/4 1,719, 1600x1200 1/4 2,591, 2048x1536 1/8 1,651; PSRAM 103,500 to 128,800 bytes a show, matching the fit's predicted figures; worker stack 4,088 spare each time; internal heap low 15,319 to 15,275 over the run; PSRAM free 8,157,632 before and after. The wait from the snap to the picture on the glass is the camera's save, not the decode (10.5 s of a qxga snap's 14.2 s is the card write). **Rule no. 1: clean.** The two slow passes in the run are `CAMERA SET`'s system.cfg rewrite (118 ms, 105 of it in two opens, one to write), not the show, and no decode shows in any loop pass; the distinction that settles it is that a loop stall with the console's decode time unchanged is the card or the flash, and one whose decode time moves with it would be the viewer's. Worth adding to the queued CONFIG-save stall item (the Freenove's 414 ms), **as measured rather than as a rule**: `CAMERA SET` cost 118 ms twice on one boot, 105 ms of it inside two file opens, and the same write cost nothing on a fresh boot minutes later (SYS read 1 slow pass before the save and 1 after, with the snap level set to users). So **it is not every save**, and the variable is the filesystem's state rather than the code path: this is the LittleFS write-side class the 1.1.2 audit left knowingly, where a write that needs a block erased costs what an erase costs and one that does not is free. An unqualified "CAMERA SET costs 118 ms" would send the next reader looking at the command instead of at the partition. The same shape is what to look for in the Freenove's 414 ms CONFIG save when that is picked up: measure it on a fresh boot and on a worn one before blaming the save path.
    - **A board whose console is native USB resets when the port closes**, so a console capture has to span the whole bench run: each short capture costs a reboot, and the uptime in the log is the only sign. It also means a serial driver hiccup power-cycles the board: this run ended with a `ClearCommError` on COM24 and a fresh boot whose own reason was `boot: power on`, after the last measurement, so no figure was affected. Suspect the USB or the supply there, not the firmware (the Guition's brownout the same day is the same family).
    - **Improv saves the credentials after the trial, in finishTrial**, so a tool that stops at the board's own "online <ip>" line and closes the port has reset the chip before the save: the board joins, the file keeps nothing, and the next boot says `wifi not set in the file`. Wait for the firmware's own "joined ... and saved it". A board whose console is a UART (the ETH board, Agentville) never showed this, because closing a UART does not reset the chip. **And a single Improv `E_CONNECT` (error 03) is not proof the credentials are wrong**: the same network was refused once between two successful joins, minutes apart, the radio still settling after a reset. Retry once before concluding anything.
    - **A bench board runs the RELEASE image, and needs its network in its own system.cfg** (2026-10-01, found flashing the WS2 for this lane's bench). The release image is what we ship and what Rob flashes, so it is what a bench board should be tested on; a release build ignores `include/secrets.h` by design (`-DBBS_RELEASE`), so a board that was only ever joining through the compiled-in fallback goes dark the first time it gets one: no network, so `Bbs::begin` never runs, so no plugin starts, so the panel never draws and the glass is simply off. The console says it in two lines, `cfg: wifi not set in the file` and `no Wi-Fi network set`, and there is no `panel:` line at all, which is how to tell this apart from a panel fault. The fix is to set the network once over Improv (`release-prep/agentville/improv_send.py COMn`, which takes it from secrets.h and never prints it) so `wifi_ssid` and `wifi_password` are in the board's own system.cfg and every later release flash joins by itself. Flashing a dev image instead restores the fallback and leaves the file empty, so the same board goes dark at the next release flash. **The trap has now bitten Agentville, the 4.3B and the WS2.**
    - **Sizes (1.2.1-photo.2):** static DRAM +1,064 (LCD-1.47, 4.3B) and +1,072 (WS2, MF35, MF35V2) on dev.10; free 78,672 / 76,080 / 65,040 / 79,184 / 73,928. esp32dev and _release: all 60 objects identical to the pre-change build, DRAM unchanged (15,048 free). GCC 13 on the target refused `snprintf("%s")` between two equal-size path buffers as -Wformat-truncation (an error here); the host's g++ did not, so a host syntax check is not a warnings check. memcpy between same-size buffers now.
  - **the ETH board joins Wi-Fi alongside the wire** (Rob: "if both are supported, just keep the connection through wire"), so its radio follows the router's channel and sats pair, with Ethernet still the route for callers;
    **Built on rel-1.2.1c (lane C, 1.2.1-eth.1, ETH 1.0.4, 2026-10-01), from rel-1.2.1 at 295dd10.** CHANGELOG has what a sysop sees. Worth keeping:
    - `wifi_with_ethernet` (default yes, CONFIG network's last row, ETH only, next restart). `s_beside` is read at boot; the hold is off from boot when beside and a network is set (`besideNow` = s_beside && s_ssid[0], so a board Improv provisions while on the wire keeps the Wi-Fi its trial joined). `no` is exactly 1.1.2's ethWatch. A board on `ethernet = no` that came up on the wire for want of a network counts as beside.
    - **The default route is set by hand, on the event loop's task** (`netPick` in main.cpp, on STA GOT_IP, ETH GOT_IP and LOST_IP, ETHERNET DISCONNECTED, STA DISCONNECTED, plus one posted `BBS_NET_EVENT` after mdns_init so it only ever runs on one task): the wire while it has an address, else the station. esp_netif picks by route_prio among netifs that are UP, and the W5500's netif is up with a link before DHCP answers, so a cable into a dead switch held the default on an interface with no address: lwIP's ip4_route then has no route, and NTP, DNS and announce fail while Wi-Fi is joined. The same hole was in 1.1.2's fallback (Wi-Fi took over after 10 s, the default stayed the wire's). Accepted calls never needed it: IDF's `LWIP_HOOK_IP4_ROUTE_SRC` (`ip4_route_src_hook`, ESP_IP4_ROUTE) answers from the netif that owns the source address, so a caller on the Wi-Fi address is answered over Wi-Fi.
    - **esp_event runs a base's ESP_EVENT_ANY_ID handlers BEFORE its per-id ones** (esp_event.c, the run loop), each list in registration order. mDNS registers ANY_ID for WIFI, IP and ETH, so a per-id handler registered after mdns_init runs after mDNS's for the same event: that is how netPick turns the station's mDNS off after mDNS's own STA GOT_IP turned it on. Worth knowing for any handler that must follow another.
    - **mDNS answers both interfaces of one subnet with both A records** (the component's "duplicate" pcbs, mdns_send.c), so `<hostname>.local` handed out the Wi-Fi address too. netPick posts DISABLE_IP4 for the station while the wire has an address and ENABLE|ANNOUNCE when it goes (once: an ENABLE on an enabled pcb re-probes).
    - `linkp::onWire()` is now "wire up and the station not joined" (`netInfo().valid`), and satwords' three lines are reworded for that (74/34/16 columns). `NetInfo::staIp` (ETH only, +16 bytes in DashSnap): the station's address while associated; a disassociated station keeps its lease for the IDF's lost-IP time, which is not an address anyone reaches.
    - SYS on the wire: Ethernet, `Wi-Fi <ssid> beside the wire` (or `- no network set`, `not joined CONFIG network`, `standby the fallback` for `no`), Signal with its channel, `Address ... Ethernet`, `Wi-Fi IP`. HARDWARE: `Wi-Fi` after Ethernet while joined (`HC_WIFI`). ANNOUNCE: `Sent from <ip>, Ethernet|Wi-Fi`, from getsockname at connect.
    - Host: the harness always sets `BBS_HOST_SSID`, so on the host the station is joined; `test_board_wseth` checks the joined case under the harness and the not-joined case when run without it.
    - **1.2.1-eth.2, the code review of eth.1** (rebased on dev.12): Wi-Fi static buffers 6/6 and BA window 6 on the ETH layer, mDNS in PSRAM (`roomToSnap` wants 32,256 internal and a 17,408 DMA block); the redial backs off on the wire (first drop at once, then 30 s doubling to 5 min, `s_redialAt`/`s_redialGap` set in onNet, acted on in ethWatch; not during Improv's trial; the wire going dials at once); `recovery::wifiDue` is not judged while the wire carries the board beside Wi-Fi (switchTo's 5 s spin), and the wire going re-arms its minute (`recovery::wifiBegin`); netPick turns the wire's own mDNS answers off on a lost address with the cable in (it answered 0.0.0.0); the first pick's post is checked. Bench, the release image with Improv's network, joined, a minute after boot: heap free 63,439, low 41,123, biggest 31,744 (eth.1: 49,815, 27,359, 24,576). **eth.1's low was a boot transient**, not Wi-Fi: the same image unjoined read 27,143. **The ETH board's system.cfg on COM25 now names the network** (Improv), so later bench images join without secrets.h. A board in SHUTDOWN is reset with `esptool.py --chip esp32s3 --port COM25 chip_id`; serlog.py's RTS pulse did not reset it.
    - **1.2.1-eth.3, the code review of eth.2:** the redial's wait follows the reason (the coordinator's decision): `redialStubborn` (AUTH_FAIL, the handshake timeouts, MIC, 802.1X, cipher and AKM mismatches, no AP with a compatible security or auth mode) backs off 30 s doubling to 5 min; anything else is the AP gone and tries every 15 s, said once, because the link needs the station associated. `redialReset` at STA_CONNECTED as well as GOT_IP. `s_redialAt`/`s_redialGap` are `std::atomic`, taken by ethWatch with a compare-and-swap. wifiWatch's `wired` reads the loop's own ETH_UP bit, not `plat::ethInfo` (the event task clears that first, and wifiWatch runs before ethWatch, so a boot-armed fallback timer fired in the pass the wire dropped); the fallback's switch on ETH is `fbBegin`/`fbStep`, one `set_config` try a pass for up to 5 s, never `imp::switchTo`'s spin. The first pick's failed post is logged and left to the next GOT_IP.
    - **1.2.1-eth.4, the re-review of eth.3** (three LOW, all in `fbStep`): it gives up when `imp::g_trial || imp::g_scanning` (C_WIFI and startScan check only those and take `s_hold`; Improv wins); every exit after a try dials with `if (s_ssid[0] && !s_ethHold) esp_wifi_connect()`, because fbBegin's disconnect was swallowed under s_hold and a refused or timed-out switch left the station idle; and that `s_ethHold` check also covers `wifi_with_ethernet = no` with the wire back mid-step. **Open, for the bench:** the CONNECTED reset assumes IDF raises STA_CONNECTED only after the 4-way handshake; the wrong-password check (30, 60, 120 s on the console) settles it.
    - **1.2.1-eth.5 to eth.7 (tests, the dev.13 merge, the bench):** eth.5 lets `BBS_HOST_SSID=` (set, empty) run test_board_wseth not joined, and SKIPs the camera's pixel-mode share check where CAM_BOARD says `share=False` (wseth: the harness's serial bridge holds 16 and 17). eth.6 is the merge of dev.13 (a merge commit, version past both). eth.7: DASH's check takes `Eth` on wseth; PIN_BOARD's `sd_tried` and `sd_move` give the card's no-card pins and a free CS (43 on wseth; rows without them keep the WROOM's). The five tests on wseth: 43/0 without a card, 97/0 with. test_lights_disk SKIPs on wseth (no LIGHTS_BOARD row since dev.13); adding one would turn on every lights test there.
    - **The wrong-password bench (eth.4, COM25, Rob's go):** reason 15 each stubborn try, waits 30, 60, 120, 240, 300 (the cap); the router's alternate reason 205 took the steady 15 s without resetting the doubling; no STA_CONNECTED before a failure, so the reset at association waits for a completed handshake; the first drops after a reset are reason 203 ("Association refused temporarily, comeback 1100 TUs", PMF comeback) then 205; with the wire up the fallback switch-back is held. **A snap 3 s after the last can find no sensor on this board** (1 of 6 on the eth.4 bench): see the PWDN note below.
    - **1.2.1-eth.8, ETH 1.0.5: the camera's power, fixed** (Rob's go, 2026-10-01). Measured first on eth.4 (COM25): snaps 1, 2, 3 and 5 s after the last one's download question, 4/4, 2/4, 4/4, 4/4 saved, every failure "no camera found" in 0.7 s; with the earlier 1 of 6 at about 3.5 s off, the window is roughly 2 to 4 s of off time. Now `cfg.pin_pwdn = -1` on `BBS_CAM_PWDN_IS_POWER` boards and platform_esp32.cpp sequences GPIO 8: `camPowerOff` stamps the off time, `camPowerOn` waits until `kCamOffMs` (5,000) has passed since it (`plat::since`; the reset counts as off at 0), switches on, waits `kCamSettleMs` (50), then the driver probes; one retry after a full power-off on NOT_SUPPORTED, NOT_DETECTED or NOT_FOUND. Both waits are vTaskDelay on the runner, so a quick second snap, and any runner job behind it, waits up to 5 s; never the loop.
    - **1.2.1-eth.9, ETH 1.0.6: the hold measured right and moved off the runner.** The off time before each probe, read off the console (close = the snap line's time less its "saved N ms"; release-prep's offtimes.py): 2.6 and 4.6 s probed (5/5), **5.5 s failed (3/3)**, 6.6 and 8.6 s probed (8/8), so `kCamOffMs` is 8,000; eth.8's 5 s came from the gaps between requests, which leave out the 2.6 s save after the close, and would have put every quick second snap in the window. **Gaps between requests are not off times: measure from the close.** The code review of eth.8 (MEDIUM): an 8 s vTaskDelay on the shared runner holds the link's bulk ACKs, announce's DNS and the forum queue; so the camera plugin waits on the loop in `PH_HOLDING` (posted by tick once `plat::camPowerWaitMs()` reads 0) and retries through `PH_REPOWER` (the worker found no sensor, `plat::camNoSensor()`; once a job, `j.repowered`). camPowerOn's own wait is a backstop. Also: RGB565 fallback only on the try after a full off on power-switched boards (`rawAllowed`); `plat::camRestart` re-opens with the supply on for the size reopen; `stop()` fails a held job. Every camera board's snaps go through the phases; only the ETH ever waits. The re-review of eth.9: the boot survey has the same one retry through PH_REPOWER; after any reset but power-on the supply counts as switched off at 0, so the survey is held to 8 s of uptime (`camOffLeft`, `esp_reset_reason`); `g_camNoSensor` is read and cleared at camOpen's entry, before its refusals for memory; a held timed shot whose post fails goes back to its hold (`g_tlInFlight` false). Host knobs for HOLDING and REPOWER are not written yet, so no host test reaches them.
    - **The camera's power on the ETH board (eth.4 bench, the diagnosis):** `BBS_CAM_PWDN 8` is Q3's gate, so PWDN switches the sensor's supply. camClose drives it high (off) between snaps; esp32-camera 2.1.7's bring-up (esp_camera.c 198-226) holds it high only 10 ms, then low, then probes SCCB 30 ms later. 10 ms cannot empty the two XC6206 rails' output capacitors, and RESET_OV is an RC to the always-on 3V3 (pins.md), so it never pulses after the first power-up: a camera closed seconds earlier comes back from a part-decayed supply with no hardware reset, and its POR may not run. Proposed: on `BBS_CAM_PWDN_IS_POWER` boards, the board sequences the power itself (`pin_pwdn = -1` to the driver), off for a measured time when the last close was recent, on, then a settle before esp_camera_init; and one retry after a full off on "no camera found". Measure the off time on the bench (snaps at 1, 2, 3, 5 s gaps) before choosing it.
    - **Known and left (review of eth.1, not fixed):** the global DNS servers are whichever interface's DHCP bound last, which only matters if the wire and Wi-Fi are behind different routers; and the board gives DHCP its hostname on both interfaces, so a router may list it twice.
    - Sizes (eth.1): ETH 266,392 of 341,760 (+32), release image 1,517,776; WROOM 165,680 (-8, the version string). Bench, COM25: joined both (Wi-Fi ch 1, -49 dBm), telnet on both addresses, SATS quiet. **This bench board's system.cfg names no Wi-Fi network**: earlier bench images joined through include/secrets.h, so a build without it reads "no network set". **Not confirmed on the bench:** the link pairing (the link plugin is off on COM25), mDNS's single answer (the guard refuses Resolve-DnsName), ANNOUNCE's "Sent from" (announce off there), and the dead-switch route case.
  - stop wolfSSH advertising the aes192 ciphers it doesn't have (found by the web-SSH research; harmless today); **Built in 1.2.1-dev.3 (lane A).** `wolfSSH_CTX_SetAlgoListCipher` with our own list in sshd.cpp; the vendored source stays unchanged;
  - the ETH board's host camera tests. **Built in 1.2.1-eth.1 (lane C):** `wseth` in testclient's CAM_BOARD (OV5640, up to uxga, xga, flash pin 16: no flash LED on the board; of the schematic's free 0, 16, 17, 21, 43, 44, the board-LED key stops at 39 and 21 is the lights' drive pin);
  - **camsat repo, one line (lane D, 1.2.1-photo.3):** in unleashed_camsat's bbs/camsat.cpp, set `j.w.camera = <the sat's name>` straight after `photos::open(j.w, ".sat0.tmp")` (bulkWrite, ~line 615), under `#ifdef BBS_HAS_LCD`, so the panel's new-photo caption names the sat by the name the filing gave instead of guessing from which sat is busy. The field is `photos::Writer::camera` (photos.h, display boards only). Not made from this lane: camsat is its own repo.
  - **The 1.1.3 queue, orphaned when 1.1.2 went straight to 1.2.0** (Rob, 2026-09-29: into 1.2.1; none of them is in any CHANGELOG entry):
    - squelch reads one digit of a tag, so `/sq 10` hides nothing; **Built in 1.2.1-dev.3 (lane A).** `idOfTag`, test_room_squelch_ten;
    - CONFIG's core pin rows stop at 39 on the S3s (GPIO 40-48 unreachable); follow `BBS_GPIO_OUT_MAX`; **Built in 1.2.1-dev.3 (lane A).** kNumKeys takes `BBS_GPIO_MAX` for both, not OUT_MAX: on the ESP32 an LED on 34-39 in an old file would otherwise turn the whole system.cfg into a refused one. The S3's 40-48 then meet pinProblem, the board pins and the plugins' pin-holder check (reviewed per profile);
    - `CONFIG_VFS_MAX_COUNT=12` into the shared S3 layer with a generic board.h guard, and the sd plugin's ESP_ERR_NO_MEM message naming the full VFS table; the one-console S3s are at 8 of 8 with a card; **Built in 1.2.1-dev.3 (lane A).** In sdkconfig.defaults.esp32s3, out of the four boards' layers, and the LCD-1.47 gets it; one `#error` for every S3;
    - FILES' area menu takes each digit as its own key, so Photos (12) and Timelapse (13) cannot be opened by number, and plain ASCII has no route to them; **Built in 1.2.1-dev.3 (lane A).** (`#` from 1.1.0 was a route, for a caller who knew it.) A digit that could start a longer number this caller can open waits for Enter (`startsMore`); one that cannot opens at once, so most callers never press Enter; test_files_typed_number. **Code review of dev.3, fixed in dev.4:** `startsMore` counted Logs (10), so a co-sysop with areas 1-10 and nothing past had to press Enter after 1; it starts at 11, as `pastTen` does. The sysop, and staff on a display board, now always get the prompt on 1, which is right: 11 or 14 needs typing;
    - the Freenove clamps UXGA to VGA before the sensor is probed (first snap after boot 640x480 on an OV2640), and its first timelapse shot after boot is refused for memory (the timer fires before the heap settles); **Built in 1.2.1-dev.3 (lane A).** The worker brings the sensor up again at the size it really gives, once a boot (`Job::sizeGuess`, padding); a timed shot is held, none in the first 30 s, then once a second for a minute or half the interval (`g_tlHeldAt`, `tlHeld`). Bench to confirm both. **Code review of dev.3, fixed in dev.4:** a held shot's retries walked the heap once a second from the loop (roomToSnap's largest block, the 0.19.2 heapWatch shape); only the first try weighs the heap now, retries ask the free counter and the worker's bring-up checks the block, so a retry the block refuses is lost at the worker. The worker's refused post is said once a held shot, and `CAMERA SET tl 0` drops a held shot (tlHeld checks tlEvery). **dev.5 (review of dev.4):** that loss is closed: the retries weigh the heap every 5 s of the wait, and a job the worker refuses for memory keeps its hold (`g_tlInFlight`, finish()), weighing the heap at its next try. GPIO 43 on the Waveshare S3s carries the ROM boot log at every reset (`CONFIG_BOOT_ROM_LOG_ALWAYS_ON`, left as it is): said in COMMANDS.md and board.h, not refused. **The 40-column sweep (Rob: "esp wordwrap related"):** of the lines 7210199..dev.5 added or changed a caller or sysop sees, two were over 39: the card NO_MEM reason (52, now 36: SD indents it two) and /sq's answer (51 with the marker, now a short form at 40, 39); the rest were already inside it (FILES help rows 36 and 30, the console refusal's 40-column form 30, /sq's usage 34; the SyncTERM paths add no text). **dev.6 (the targeted run on dev.5, 10 failures, all test-side):** test_board_ws2 had written the two bugs down as expected ("Between -1 and 39" for 46-48, "console port" for 3; they are the board's touch and IMU pins, "wired on the board"), and test_config_serial_rows split rx[22:26] on spaces where an 80-column box is dot-filled ("16...."). Rerun: test_board_ws2 25/0 and test_config_serial_rows 6/0, each with and without a card. **dev.7, the stamp-after-now sweep** (lane B found it in serviceWait, 9c1f1d9 on rel-1.2.1b, left to that branch): a stamp from `plat::millis()` mid-pass, from another task, or from a plugin's start() in a CONFIG save, is ahead of the pass's `now`, and unsigned it is 49 days. Real, now signed: photos tidyTick (tidies dropped at once), doors CLOSE retry, the panel's tap-board and poll-board sleep and its header turn after a CONFIG save, linkradio's clean-30-s test (lastFail from the Wi-Fi task), guard's ban window (aheadTake's millis stamp); cosmetic, also signed: WHO idle, the drive light, skin lamps, the panel's idle mark, sshd's hung-link pass, backup's idle check. Rule: **compare elapsed time signed, always**; `now - x` unsigned is only safe where x is from the same clock read or earlier on the same task. **dev.8:** the WS2's 43 answer is right ("Saved, not running": CONFIG takes it since dev.4, and the bridge has no TX on this profile); the test's verdict list lacked it. The WS2 entry above ("43/44 are the console port to CONFIG") predates dev.4: on the WS2, 43 and 44 are a sysop's now, 43 with the boot banner. **dev.8, the review of dev.7:** a signed difference turns any real gap past 24.8 days negative, and three stamps live that long (the drive light's g_errorAt, never cleared, which then blinked red for 24.8 days after one error; a ban entry's firstFail; linkradio's lastFail). So the rule is one helper, `plat::since(now, at)` in platform.h: unsigned, and a stamp up to 65 s ahead reads 0 (0xFFFF0000 cut). All twelve of dev.7's sites use it, the short-lived ones too, with no change of behaviour for gaps under 24.8 days; host/test_since.cpp. The rule now: **elapsed time is `plat::since`**;
    - measure: the Freenove's 414 ms CONFIG save stall, and its heap low of 7,315 during snaps;
    - F1 (screen-artist): chatin, newuser and rules have no `.seq`, so a 40-column PETSCII caller gets the 78-wide text wrapped;
    - F5: CALLS by hour at 80 columns as two columns of 12; **built in 1.2.1-calls.1 (rel-1.2.1e)** to internal/tty-ux-calls-hours-2026-10-01.md: two panes at rowWidth >= 35 (40 too), 16 list rows at 40 and 15 at 80 and 132, the count beside its hour (D digits from BBS_CALLLOG_SIZE), one shared peak, a dim `-` for an empty hour, the totals with "Board time" on one row or two; the old bar room (w - 10 against 8 columns spent) is gone. PETSCII's bar batching in Term::glyphs is left. test_calls_one_screen. The same build: the chat room's join line has a short form when it would wrap (a room name past 4 characters at 40), and SCREENS.md and config.h count the stock set as files (36 with the .seq the screens lane adds). And Rob's connection-line wording: "--> This connection is not securely encrypted" / "... is securely encrypted" (SSH, "securely encrypted" yellow), 40-column forms "--> Connection not securely encrypted" (37) / "--> Connection securely encrypted"; askKnowMore follows the link (it told SSH callers "not encrypted"); the built-in busy and closed signs name the board (@BOARD@'s fallback), not BBS_NAME. **calls.2 (the review of calls.1):** no privacy offer on SSH (screens/privacy opens with telnet's warning): a pause, then the form, until 1.2.2's connection-aware privacy screen; signName cuts by columns (textCols), not bytes (a µ at the cut was a lone 0xC2 printing as "?"); tests: test_ssh_signup_no_privacy_offer, test_signs_name_board, test_calls_one_screen seeds its own call; **calls.3 (the review of calls.2):** `handleOnline` held a registrant's handle only at the R/G question, the Y/N and the form, so SSH's new pause (and, since long before, the rules and privacy screens on the way to the form) let a guest take it: it counts AnyKey before the form or the warning and a pending sign-up screen now. `board_name` is read with `copyText` (sysconfig.cpp), which backs off an incomplete UTF-8 character at the 40-byte cut; passwords, Wi-Fi keys and names matched byte for byte keep `copyStr`, so nothing stored before stops matching. Three test port offsets used by two different tests on the same profile moved to PORT + 3920-3922 (the others left shared are one test's own, or a lag test and an S3-only SSH test);
    - host tests: 1 and 3 treated as UART0 whatever the profile (43 and 44 on the S3), and the shared login and shell tests assume the WROOM's pins (serial 16/17, LED 2, flash pin 7), the 19 failures on the WS2 profile. **Built in 1.2.1-dev.3 (lane A).** `kConsoleTx/Rx` 43/44 on a host S3 profile; `PIN_BOARD` in testclient.py gives the five shared CONFIG pin tests each profile's pins, and a fact it does not know for a profile is a SKIP that says so. The WS2's ws2a/ws2b LED failures on 46-48 were the 39 cap above. **Code review of dev.3, fixed in dev.4:** the console refusal applies only where the console is UART0 (`BBS_CONSOLE_UART0` in board.h: `CONFIG_ESP_CONSOLE_UART_NUM == 0` on the board, a classic chip or an S3 listing `BBS_PINS_CONSOLE` on the host), shared by CONFIG's pin check and the serial bridge's `badPin`. It had refused 43 and 44 on every S3, the 4.3B's own RS485 bridge pins among them (older than dev.3 on the board; dev.3 copied it to the host). **Left, noted:** the file parser has no console rule at boot, so a hand-edited LED on 43 is accepted on an S3 without BBS_PINS_CONSOLE (the Makerfabs refuses it by name).
  - **From the 1.2.0 full regression** (cloud, 2026-09-30, PR #3, `internal/regression-1.2.0-2026-09-30.md`): 1.2.0 passes, 6,475 checks, 4 failed, all test-side. Fix in the tests:
    - `test_doors` (testclient ~2059/2078): `peer.lines` is cleared once before two CONFIG link saves, so it can see the first `link up` and try the door before the second restart's door list is back; clear again or wait for the second; **Built in 1.2.1-dev.3 (lane A).** Both, and DOORS is polled for the list rather than slept past;
    - `test_board_ws2`'s tap (testclient ~7951): the header turns by itself about once a second on the 4x fast clock (panel.cpp kHoldMs 3,000 + 16 x kStepMs 60), so mark it REALTIME like the 4.3B's copy; **Built in 1.2.1-dev.3 (lane A).**
    - `test_sats` after the radio tests: a leftover door box "shelf" makes the camera sat "shelf-2" and the log check wants "shelf"; the test seeds or clears its own names; **Built in 1.2.1-dev.3 (lane A).** It reads the name from SATS as it reads the number;
    - one compiler warning in the skin unit test; **Built in 1.2.1-dev.3 (lane A).** GCC 13's -Wclass-memaccess on skin_draw.h's memset of `Rgb`, cast through void*. The other GCC 13 notes in the report (format-truncation in files.cpp, forums.cpp, photos.cpp) are left;
    - `plugins.lock` has camsat commented out, so `--ext camsat` cannot fetch it by itself; pin camsat v1.1.0 there. **Built in 1.2.1-dev.3 (lane A).** At 2dbbf54360e6 (the tag v1.1.0 is annotated). No env names it in custom_ext_plugins, so no image changes; putting it in the release images is Rob's call.
    - `harness.sh --board <profile> --jobs N` (found in the CALLS lane's run, 2026-10-01): harness.sh exports `BBS_HOST_BOARD` and execs parallel.py without the board, so the reference lanes run bbs_host while `ssh_ready()` believes it is on the S3, and every SSH test fails there instead of skipping. Refuse the combination or pass the board through to parallel.py. Until then, `--jobs N --only=ssh_` without `--board` runs every SSH profile. Not fixed in rel-1.2.1e.
  - **Forum fixes, phase 0 of FidoNet but worth it alone** (Rob, 2026-09-29, settled after two moves: 1.2.1): bodies over 1,728 bytes cannot be shown; a message is drawn in one pass into the 3 KB timeline (pace it); every forum write goes through one runner queue (the photo FILES.BBS queue's pattern), since FS_LOCK is 0. internal/fidonet-zmodem-2026-09-29.md has the detail.
  - **Every forum post opens every full body segment from M0000** (forums.cpp ~533-545, found by the FidoNet report): the opens grow with each 128 KB a forum holds, invisible on the host (no card latency). Keep the current segment number in the forum's header record.
  - **Both forum items built on rel-1.2.1b (lane B, 1.2.1-forums.1, 2026-09-30), code-reviewed, not yet tested.** CHANGELOG has what a caller sees. Worth keeping:
    - **One writer**: every forum write (post, removal, read pointer, a new forum's header) is an `Op` in one queue drained by one runner job (`opsWork`); the loop writes no forum file. The queue ring (16 x ~64 bytes) and each post's copied text are on the heap only while writes wait (PSRAM where the board has it), the photos' FILES.BBS shape, so the whole thing is **29 bytes of forums' statics (the runner Job, the ring's head, counts and ticket)**, read off the ELFs against the same tree with the old forums.cpp as +32 on the WROOM (15,048 free), **+48 on the ESP32-CAM (2,648 free)**, +48 on the Freenove (4,120) and +40 on the S3 (79,752), the rest alignment; images +4.1 KB. The runner works from the forum's **key**, never g_forum or a slot (a CONFIG save can renumber topics while a write waits), reads the header from the card (the card is the one truth with one writer; a post's number is the header's newest + 1 when written), and the answer carries newest and count back; `opDeliver` puts them in g_forum by key before the poster is told, so "Posted as message N" means N is readable. A pending read pointer is found by `readPtr` in the queue before the card. start() writes nothing: a forum with no readable header gets an `OP_SEED`, which leaves a readable one alone (and a post to a forum with no INDEX.TXT seeds it first). Read pointers may not take the queue's last two slots, so a CONFIG save's twelve pointer writes cannot refuse a post.
    - **The caller waits as a walk** (`W_WRITE`, then `T_POSTED`/`T_REMOVED`): the walks' spinner, call check and key rule, no new per-caller state; a ticket in the walk (`g_ticket`, in `Walk::subject`) says which wait an answer is for, so a caller who stopped waiting and posted again is not told the first post's number. Keys are dropped while waiting, except ESC/Q after 10 s (`kWriteGiveMs`), because a queued write cannot be taken back. **A post can wait behind any runner job**, one at a time: seconds behind a camera snap on the camera boards. Other callers wait for nothing.
    - **Record, fsync, then header**, in one open of INDEX.TXT (two opens a post, three when the segment rolls, from N+3). `seg=` in the header; a header without it (pre-1.2.1) costs one old-style search on the runner at the first post. `buildHead` writes `seg=` only when known.
    - **The reader is a list** (`readRow`, the `rows()` hook in View::Reading): header rows, a wrapped body row a call, EOM, the question, paged at [More]. The body is read a 1,416-byte window at a time into `s.compose` (idle while reading, the info pages' argument) with the reader's state in a `Reader` struct at its head, so no per-session state and no stack buffer (the 1,729-byte `body[]` frame is gone). Any body to `kBodyCap` 9,999, the length field's four digits. Local posts still cap at BBS_COMPOSE_MAX 1,536 (Rob's call if longer ones are wanted).
    - Found on the way: `writePtr` and the header seed fell back to `w+b` on any failed `r+b` (the truncation rule from 1.1.2); a list's closing prompt that filled the page drew [More] under it (`s.nonstop` on the last row); a background count started as a message opened was stopped at the next tick because the session was in the core's list state.
    - Space aborts a list in the core (`isAbortKey`), and Space reads on in the forums, so Space pressed while a long message is still streaming on a fast link stops it ("Stopped." and the reading question) rather than reading the next one. Typed ahead on a slow line it is held until the list ends, as before.
    - **1.2.1-forums.2, the code review's six Lows** (built, not tested; static DRAM unchanged, images +0.7 KB): a torn header (128 bytes, bad magic, or a file under 128) is rebuilt with the count from the live flags (`countLive`, on the runner), and a read *error* never rebuilds; a removal whose flag is synced is RES_OK even when the header will not save (tried twice), and `op.stale` queues an `OP_SEED` with `recount` from `opDeliver`; `parseHead` treats `seg=` over 9999 as unknown; `ok = fsync(...) == 0` before any header; `s.nonstop` from RD_EOM. Tests added: `test_forums_header_rebuild` (PORT+3914), `test_forums_seg_range` (PORT+3915).
    - **Documented, not changed (review findings 5 and 7):** the queue ring and queued posts' text stay on the heap while the plugin is stopped (bounded, about 1 KB plus the texts, freed at the next start's tick); the loop-side reader opens the segment once per window, about every 900 bytes of body drawn, which on the card during a camera save waits on the FAT volume lock: measure on the bench during a snap.
    - **1.2.1-forums.3, the second review** (built, not tested; static DRAM unchanged, images +0.2 KB): `parseHead(rec, size, h)` requires `newest=` and `count=` numeric, newest <= size/128 - 1 and count <= newest, else torn (`headRead`: RH_OK, RH_TORN, RH_ERR; a post that finds a torn header runs the rebuild and goes on); the reader draws **one line a row** (RD_TOP2, RD_GAP, RD_EOM, RD_GAP2 split out) so the pager's count is true, and RD_GAP ends the page early (sets `s.pageLines` to the page) when fewer than three rows are left, so the ending and the question share a page; nonstop from RD_GAP2, where the question takes the line a [More] would; a post whose header fails after the record synced is `stale` and recounted; `headWrite` retries through a fresh open (FatFs keeps `fp->err`); the rebuild's log line comes after the write. `Bbs::pageRows` is private, so its rule (rows > 8 ? rows - 2 : 6) is repeated in RD_GAP: keep them together. Test added: `test_forums_page_fit` (PORT+3916, 11 to 15 body lines at 80 and 40, no page over 23 new lines).
    - **1.2.1-forums.4** (built, not tested; static DRAM unchanged, images +0.5 KB): a post answer with `op.stale` is `RES_MAYBE` on the loop ("may not have saved", never "did not"); `fitText(s, wide, narrow)` gives every new caller-visible line of the lane a short form of 39 columns or fewer where the long one does not fit the row (Rob: "esp wordwrap related"); the reader's error notes are 36 and 32 columns and go through RD_GAP. The reader's pager-counted rows were checked at 40, 80 and 132: the rules are `rowWidth` wide, the Subject, By and Date fields cut to `rowWidth - label`, body rows wrapped to `rowWidth`, the question 35 or 51. `test_forums_page_fit` gains two messages that reach the notes and a no-line-wider-than-the-row check at 40 and 80.
    - **1.2.1-forums.5, a core bug the approved run found (src/core/bbs_shell.cpp, lane A's ground, one line):** `serviceWait`'s `late` was `now - s.waitFrom >= 60000u` unsigned; `now` is read at the top of the pass and `startWait` stamps `waitFrom` from plat::millis() later in it, so the first look could be -1 ms, i.e. 4,294,967,295, and the SCREENS (or MEM/SYS FORCE) wait ended "late" before the runner had built the table. Seen as `test_screens_command` failing after `test_forums_segments`, which only shifted the timing; the runner and the forum queue were cleared by tracing every job (the list was built 0 ms after it was posted). Signed on the lane. The pair, before: 4 of 9 runs failed; after: 0 of 6 without a card, 0 of 4 with. **At the dev.9 merge it became `plat::since(now, s.waitFrom) >= 60000u`**, lane A's helper (the review of dev.7: signed breaks past 24.8 days), and the forums' write-wait (`plat::millis() - startedAt`, safe as it stood) goes through since() too, so the core has one rule: **elapsed time is `plat::since`**, not a signed difference.
    - **Known and left (second review):** a failed recount is not retried, so the card's count stays one too high until the next removal or rebuild; a rebuild counts an orphan record (a post whose header did not save, whose poster was told it failed) as live; `countLive` on a huge forum holds the runner for seconds, acceptable at a rebuild; the recount and read-error branches need fault injection in hostio.txt before a test can reach them.
    - **Test gaps for later** (the reviewer's list): a read pointer found in the queue by `readPtr`; ESC after 10 s of waiting for a write; KICK of a caller mid-wait; a CONFIG save with a post queued.
  - **SyncTERM's system password at the login's "Sysop password:"** (Rob, 2026-09-29, queued; **2026-09-30: first priority of 1.2.1, so his autologin works; not started until he says; flash Agentville (COM27) with it once fixed**). Alt+L on a telnet entry sends user, CR, password, CR, system password, CR in one burst ([SyncTERM manual](https://syncterm.bbsdev.net/Manual.html)); `askSysop` drops keys held from before the question (bbs.cpp ~2471), so the third line is thrown away, while at `Main:` typeahead is kept, which is why `bye <password>` in that field works. Fix: take a held line as the answer, but a wrong one from typeahead is never a ban strike (only a line typed after the question counts), so "dash" typed ahead still cannot ban the sysop's own address. Test with a burst the way SyncTERM sends it.
    **Built in 1.2.1-dev.1 (lane A, rel-1.2.1a), host tests written, not yet run.** `askSysop` keeps what is held and marks the answer `Session::sysopAhead`; `staffPassword(..., count)` checks it by BYE's rules without counting; a wrong held line rubs its stars out and lands at Main with nothing said. **The limit the requirement did not state and needs:** an uncounted guess costs nothing, so without one a burst is an unlimited guessing path for anybody who has sniffed the sysop's account password (which crosses telnet in the clear): at roughly one login every 2 s a node, ten nodes, that is thousands of guesses an hour against 3 per 15 minutes. So one held answer an address a ban window (`BanList::aheadTake`, in `Entry`'s padding): past it, held keys are dropped as in 1.2.0. A right staff password clears it; an empty held line or ESC gives it back. Left open: a burst split by TCP exactly between the password's CR and the third line has its third line read after the question, so it counts if wrong (a right one still works). Tests `test_sysop_burst`, `test_sysop_burst_wrong` (login group, copies of the board, PORT + 3917/3918 since the dev.9 merge: the forums lane had taken 3912-3916, and the bare numbers the tests passed to their helper were invisible to parallel.py's offset scan). **Rob approved the limit (2026-09-30).** Code review of dev.1: the ban window now starts at a held guess too (guard.cpp `windowFrom`), so the allowance is still exactly one per window; and a held lone Enter (double Enter, CR LF over SSH, an empty system password) answered the question, fixed in dev.2 by dropping held line endings before deciding (the token is not spent, the question waits).
- **1.2.1 is released (rel-1.2.1-int, 2026-10-01), on Rob's go** ("tag and ship to site, make sure to include the sat pages and updates discussed"): no test run first, on the code reviews and a day's use of the bench boards, with the full run following the tag and its findings going into 1.2.2. Two new boards reach the installer (the Guition ESP32-S3-4848S040 and the Makerfabs v2.0), so **a plain `v1.2.1` builds ten image sets**, not the eight the plan assumed: `tools/release.py`'s BUILDS table is the count, and nothing in it is `tag_only` now. The site work (the satellite pages included) runs in parallel and is the web agent's. Board versions: S3 1.1.8, WS43B 1.0.6, WS2 1.0.7, ETH 1.0.7, MF35 1.1.6, MF35V2 1.0.3, G4848 1.0.4, FNCAM 1.0.10, ESPCAM 1.0.7.
- **1.2.1-dev.14 and dev.15, the lanes meet (rel-1.2.1-int, 2026-10-01).** rel-1.2.1e, rel-1.2.1f, rel-1.2.1d, board-g4848 and rel-1.2.1c-r2 merged onto dev.13 in that order, each a merge commit labelled int.1 to int.5 so no two commits share a version, rel-1.2.1c-r2 again at eth.9 (int.6, the camera's power sequencing; ETH 1.0.7 here, since the lane's benched 1.0.6 had no lane D camera lines) rel-1.2.1d again at photo.5 (int.7, CHANGELOG and CLAUDE.md only: lane D's bench on the 2") and board-g4848 again at c6ae3ea (the load line's gradient and thick red), the last carrying the final bump in its own commit, dev.15. **A board version never goes backwards:** that lane's numbers were behind the integration's for the boards both sides had touched (it said WS43B 1.0.3 where the bench board was already reporting 1.0.5), so every board whose panel code moved on both sides took the higher number and then one more (S3 1.1.8, WS43B 1.0.6, WS2 1.0.7, MF35 1.1.6, MF35V2 1.0.3, G4848 1.0.4). **The load line and lane D's viewer do not contend for a row:** loadTick samples before the photo branch, so the rail is current at hand-back, where redrawAll repaints the glass; the dot stands still during a show, so the viewer's own cost is read off PANEL and SYS rather than the glass. **Owed from the dev.15 review, all LOW and all deliberately not bought with another 23-env rebuild for a comment:** four board.h blocks lost the blank line under their version define, so the next setting's comment reads as if it documents the version (S3, WS43B, MF35, WS2); `Bbs::takeLoad`'s doc comment (bbs.h ~433) should say it is the loop task's only, since it clears the peak and a second reader on the runner would lose passes; panel_gfx.h's rail note should add the banner's other direction; and only `test_board_g4848` asserts the Load line, where one copy belongs in a second panel board's test. **A pre-existing 2^31 compare found on the way, for the 1.2.2 panel work** (not this merge's): panel.cpp ~1443 asks which store was touched last as a signed difference, so on a cardless board after 24.86 days of uptime the next flash error reddens the card glyph; `plat::since` on both sides is the fix. **A lane that moves while an integration is in flight is merged again rather than rebased onto:** a second merge commit from the same branch costs nothing and keeps what was already reviewed, where a reset would throw away the resolutions. board-g4848 came from v1.2.0, so every list rel-1.2.1 had grown with the MF35V2 conflicted with its G4848 line in the same place (14 files, all unions), and the git merge interleaved test_board_mf35v2 and test_board_g4848 into one region, rebuilt as two functions. **A lane from an older base misses the per-profile tables the newer one grew** (testclient's PIN_BOARD, and eth.7's sd_tried and sd_move): the G4848 fell back to the WROOM's pins, CS 5 being one of its RGB data lines, without a conflict to say so; check every per-profile table by hand at such a merge. The MF35 is 1.1.5 (lane D and the G4848 lane each set 1.1.4); the panel boards bumped again for the load line (S3 1.1.7, WS43B 1.0.5, WS2 1.0.6, MF35V2 1.0.2, G4848 1.0.3), and the two ESP32 camera boards for the camera plugin's changes from lane D and eth.8/9 (FNCAM 1.0.10, ESPCAM 1.0.7). The G4848's card pins shared with the panel's setup (42, 47, 48, `BBS_PINS_PANEL_CARD`) are refused to every CONFIG page but sd's (`pinTaken`, after the holder loops so that with sd on its hold names CONFIG sd), the board lane's queued item; no test asks for the refusal yet. CONFIG sd may still move MOSI or CLK off 47/48, which darkens the panel at its next start with a card mounted (left, a review LOW). Lane D's viewer frames the G4848 by `shapeOf(g_run.width, g_run.height)`, so the square rule needed no profile change. **Open from the merge review, for the bench:** whether a UXGA photo's decode (PSRAM picture and scaler ring) starves the G4848's no-bounce RGB DMA (a dropped frame, flicker); SYS's worst pass when a photo ends on the square (a 460 KB redraw); the skin's tick waits while a photo has the glass (CONFIG panel's skin list can be stale for up to 3 minutes). The 1.2.2 hamburger's Show snaps / Hide snaps toggle must write `photos_show`; main's 1.2.2 entry says the toggle and is not on this branch, so the key goes into that entry when main and rel-1.2.1 meet. Sizes: CHANGELOG 1.2.1-dev.14.
- **1.2.2: the directory learns which boards offer SSH** (Rob, 2026-10-04:
  "the directory when its SSH capable should show 2 lines for address, the
  second the secure SSH one with a Lock/SSH label", and then "maybe a lock or
  unlock on all of them for security"). **The directory cannot know today:**
  the word "ssh" appears nowhere in announce.cpp and nowhere in PROTOCOL.md,
  so a board running SSH on 6422 announces nothing about it. HQ's own payload
  showed it (`features` was `chat, mail`). Three pieces, and the field is the
  contract both sides build to:
  - **`ssh_port`, a number, optional.** The port a caller dials for SSH
    *through the router*, sent only while SSH is running and listening.
    Absent means no SSH, which is also every board that cannot have it. A
    directory ignores a value outside 1..65535, the way it ignores an `sd`
    outside 1..4096. Present-means-available, so no separate boolean: one
    field that says both that there is SSH and where it is.
  - **Firmware (1.2.2):** send it, and give CONFIG announce an **"Outside SSH
    port"** beside the existing "Outside port", blank publishing the board's
    own `ssh_port`. Without it the directory would advertise 6422 to the
    world on a board whose router forwards something else or nothing, which
    is exactly why telnet already has that setting. About 18 bytes of
    payload against kBodyMax 1368, and an oversized payload is refused
    rather than truncated, so the headroom is checked not assumed.
  - **Directory (now, ahead of the firmware):** `PROTOCOL.md` defines the
    field, the server accepts and stores it, a listing that has one shows a
    **second address line with a closed padlock and an SSH label**, and
    **the padlock is a positive mark on SSH boards only**. Rob picked that
    over a lock-or-open-lock on every listing: most boards are telnet-only
    and the base ESP32 cannot do SSH at all, so an open padlock everywhere
    would mark nearly the whole list as unsafe and read as shaming the cheap
    board the project deliberately supports. Telnet-only listings stay
    plain, and the honest wording about open lines stays where the site
    already explains it.
- **1.2.2: the board refuses a token that is not 32 hex characters** (found
  2026-10-04, when HQ moved to the 4.3B and stopped updating its listing).
  `kTokenMin` is 16, so a token cut to 26 characters passed every check on
  the board and went out looking valid; the directory mints exactly
  `secrets.token_hex(16)`, 32 characters, and treats an unknown token as a
  **brand new listing, never a transfer**, so the old listing simply went
  stale with nothing said. Third token bug of this shape here, after the
  split token of 1.0.1 and the cut reply header of 1.1.2. The board knows
  the length the directory issues: refuse a token in CONFIG announce that is
  not 32 hex characters and say what it got, so a bad paste is caught while
  the sysop is typing rather than by a listing quietly ageing out.
- **1.2.2 plan (Rob, 2026-10-01): the screen redesign and themes.**
  - **Every stock screen redrawn** in ANSI, PETSCII and plain ASCII ("more color, more uniform, more impressive"; PETSCII and ASCII efficient for slow lines, ASCII in an ASCII-art style), from explain's copy deck (internal/screens-copy-2026-10-01.md, the website's voice and facts) and screen-artist's style sheet (internal/screens-style-2026-10-01.md on rel-1.2.1f). Rob's picks: plain ASCII 38 columns everywhere; keys in yellow; ship stock `closed` and `forums` screens; byte budgets enforced by the generator (welcome within 10 s at 1200 baud on PETSCII/ASCII, busy within its countdown at 300, chat/files screens under the ~2.4 KB the timeline takes).
  - **House rules and the connection line (Rob, 2026-10-01):** "transparency not fear mongering". No "the sysop can see it all" rule; one "UNDERSTAND THE PRIVACY" rule that is connection-aware (a new `@SECURE:ssh|telnet@`-style screen code in 1.2.2), saying SSH is encrypted to the board and telnet is not, that lines can be monitored but in practice generally aren't (the sysop's view is for support, not said too directly), and keeping "a password you use nowhere else". Rule 1 is respect: argue all you want, harassment gets you banned. Rule 5 is "it runs on a microcontroller", with performance the first goal and a pointer to GitHub issues for bugs (issue forms added). The connection line everywhere, the sign-up warning included: "--> This connection is not securely encrypted", and the reverse for SSH (`askKnowMore` follows the connection). Rob's main target was the login's own `-->` line at the top, a firmware string, so that, `askKnowMore` and the closed sign's board name ship in **1.2.1** (lane rel-1.2.1e); the screens follow in 1.2.2. Welcome tagline: "The next-generation BBS software". `board_name` stays up to 40 characters, the wrap accepted.
  - **The 4.3B's panel is redrawn closer to the square glass's layout** (Rob,
    2026-10-01, with both boards in front of him: "can we add in the next set
    of updates to get the ws43 layout closer to what the 480 board looks
    like"). The Guition's 480x480 square layout (G4848 1.0.1, the square rule
    in internal/tty-ux-panel-g4848-2026-10-01.md) is the one he prefers, so
    the 4.3B's drawn 400x240 follows it rather than the other way round.
    **The per-line information is what he values most**, in his words "the
    line info is helpful esp when coms are going across": the caller lamps and
    their RX/TX flicker are the reason to look at the glass, so a layout
    change must give them more room, never less.
    **Specified in internal/tty-ux-panel-ws43b-align-2026-10-01.md**, and it
    is an alignment pass, not a redesign (Rob, seeing both: "the ws43 is close
    I think it just needs tweak to better align"). He named the caller block,
    the in and out figures and the right-hand status corner. Eleven numbers,
    three fields, no new arrangement, 240 bytes, drawing only.
    - **Two of the three are missing rather than misaligned**: the 4.3B has no
      traffic figures and no dBm reading at all, because both sit inside
      `#if PANEL_BIG` and `BBS_PANEL_BIG` is 0 there (board.h keys it off
      `BBS_LCD_RAM_LONG >= 400`, and this board leaves the RAM figures at the
      ST7789's 240x320). Do NOT just switch `BBS_PANEL_BIG` on: `bigGlass(400,
      240)` is false, so the whole big field set would compile unused. The
      gate's new name and shape are the builder's.
    - **The per-line traffic pip is the thing he values**, and it costs no
      space: a 6x6 `kDial` square beside any line that moved bytes since the
      last look, twice a second, in a gutter taken from the existing margin.
      The square glass has it (`bigPips`), the 4.3B has nothing per line.
      12 caller slots before and after.
    - **A real alignment defect the arithmetic found, and Rob can see it:** the
      4.3B's glyph strip is 10 px narrower than the square's, so `pack()`
      drops to a 2 px gap whenever several glyphs are lit while the square
      stays at 3. Widening the box to 120 fixes both the spacing and the band
      word's left edge on both glasses.
    - **`in` and `out` become `RX` and `TX`** (Rob, 2026-10-01, after asking
      what they meant: his asking is the evidence the label was unclear).
      `in` is `Bbs::bytesIn()`, bytes read from callers' sockets; `out` is
      `Bbs::bytesOut()`, bytes written to them; board-wide, sampled every 4 s.
      `RX 1.2K  TX 340`, RX and TX in `kDim`, the figures keeping their dial
      and live colours. `drawTraffic` is one function, so the square changes
      with it, which is the right outcome.
    - **What a 2:1 canvas cannot borrow**, so nobody tries: the square's
      five-column caller row (182 px is 22 glyphs and node+mark+handle+ON is
      21 of them, so DOING, LEFT and TERM do not fit, and shrinking the handle
      is worse than leaving them to WHO), its fixed 11-row node board, and its
      traffic sweep (20 px over 17 doublings is 1.2 px a doubling).
    - **Open, flagged not caused:** neither glass has a free corner for the
      1.2.2 hamburger, and this pass spends the 4.3B's band dead space, so the
      hamburger cannot live in the band. The reservation offered is the bar's
      top-right, a 32x32 target with a 16x16 icon, which costs a long board
      name two glyphs on the 4.3B. The corner is the hamburger spec's to
      settle.
  - **A hamburger menu on the panel (Rob, 2026-10-01)**, on every touch board (4.3B, 2", both Makerfabs, the G4848): a corner icon opens a menu with Shut down (no login; tap again to confirm, since physical access is already full trust), Reboot, Theme (each tap cycles the 1.2.2 themes) and a Show snaps / Hide snaps toggle (the same setting as 1.2.1 lane D's "show new photos on the panel"). Not on the 1.47" stick (`S3` profile): no touch, and a menu would take the whole glass; if ever, through its BOOT button. tty-ux specifies it per glass size first.
  - **Decided (Rob, 2026-10-01, from internal/research-ble-keyboard-2026-10-01.md): a keyboard sat, not Bluetooth on the board.** A cheap ESP32 with a USB or BLE keyboard sends keys over CALLIN; the big panels (G4848, both Makerfabs, later the 4.3B through a text-mode bounce fill) show an 80x24 terminal on the hidden sysop node, one sysop password to unlock then an idle lock. Built after the 1.2.3 stream-line core (line kinds: socket, SSH, serial, CALLIN, console, generalising `Session::link`). Why not BLE on the board, measured: NimBLE plus the HID host is +178 KB image and +24.6 KB static internal RAM, the 4.3B's internal heap would sit under its reserve until the session pool moves to PSRAM, Wi-Fi gets about half the radio while a keyboard is connected (about 50 ms added latency for every caller, a Rule no. 1 failure), and compiling Bluetooth in turns `ESP_WIFI_STA_DISCONNECTED_PM_ENABLE` back on. BLE on the board stays a much-later, opt-in idea.
  - **Research: a Bluetooth keyboard with the panel as a local terminal** (Rob: "less doable, research this"), large panels only. The S3 is BLE-only (no Classic BT), so BLE HID keyboards only; costs to weigh: the BLE stack's flash and RAM, radio coexistence with Wi-Fi and ESP-NOW (Rule no. 1), and a terminal emulator on the panel. A feasibility report first: internal/research-ble-keyboard-2026-10-01.md.
  - **Theme spec done** (internal/tty-ux-themes-2026-10-01.md): a remap in `Term::color` over 14 roles, `@ROLE@` tokens in screens (27.6% fewer colour bytes than today's ANSI), board-wide not per caller, 16 bytes static, about 5-6 KB flash, greyed S3-only rows shown in parentheses. Rob's picks: handles amber everywhere in µnleashed (chat node numbers light blue); C64 blue and Hot Dog Stand alone paint the ANSI background; Amber's and C64 blue's lower body contrast accepted as authentic. Defects it found to fix with it: dim text, read-only rows and chat's private lines invisible on a C64's blue; handles green in lists but amber on screens; `Color` reaches only 14 of the 16 ANSI colours; rowBar's 33 bytes of colour a bar; CONFIG's page list at 24 rows on the WROOM (a two-column list at 80).
  - **Themes** (Rob has asked for them several times): one CONFIG theme for the terminal AND the panel displays ("custom across both"). Screens and the board's own UI (lists, title bars, prompts, help, chat colours) name colours by role (title, heading, body, key, accent, rule, handle, warn, risk, up and the like), resolved at playback, so slow lines pay nothing extra. Each theme maps every role to one of the 16 terminal colours and to an RGB565 panel colour. Prebuilt: µnleashed (the site's colours), Amber terminal, Green phosphor, C64 blue, Hot Dog Stand (Windows 3.1), plus Custom (a 16-colour pick per role, the panel using the matching RGB; exact panel hex later if wanted). Every board, the WROOM included (about 16-32 bytes static). Skins stay background art; the theme colours what is drawn over them. Specified by tty-ux before it is built; the redrawn screens use roles from the start, so every screen is drawn once.
- **1.2.3, reshaped the same day (Rob, 2026-10-01): one caller line fed by a byte stream instead of a socket, over the board's own UART or the link.** Rob: "serial bridge has been replaced with a satellite that could broker that same serial connection over ESP-NOW ... a console could be hooked to a sat OR the board ... 10 sats could connect locally and never need an incoming telnet line". So 1.2.3 builds:
  - **the caller-line core:** a session whose bytes come from a stream, not a socket, taking one of the 10 caller nodes while in use (zero extra RAM; telnet and SSH share the same 10);
  - **the local serial line** on a board's free UART (the plan below), set up in CONFIG serial;
  - **CALLIN over the link** (LINK.md's reserved family 3) with a **serial sat**: a cheap ESP32 with USB-serial or RS-232, anywhere in radio range, carrying a terminal to the board. Up to 10 such sats can be the board's 10 lines with no telnet at all. The 1.3.0 ham radio dock reuses CALLIN unchanged.
  - **CALLIN repeats, and that is part of its design rather than a later
    addition** (Rob, 2026-10-05: "Can callin then use a repeater node ...
    So incorporate this into callin as I think this is the next big one
    along with .onion on the roadmap"). It should be close to free, because
    `internal/sat-types-2026-09-27.md` already specifies the one-hop relay
    as forwarding **sealed frames it cannot open** with a 2-byte wrapper: a
    repeater works below the family layer, so it never learns what CALLIN
    is, and the two features compose without knowing about each other.
    What needs thought, and is in the study:
    - **latency per hop against Rule no. 1**, which is harder here than for
      a camera because a terminal is judged on keystroke echo (the board's
      own bench figures are p50 4 ms and p95 12 ms with five callers);
    - **the costed relay is ONE hop** at about 1.5 weeks, while the
      multi-hop mesh is 3 to 5 weeks with routing, loop control and path
      repair and was deliberately not planned. A fixed two-hop chain with
      no routing may be the useful middle, since who plants the boxes knows
      the topology;
    - **whether a relay costs the board one pairing or several.** If the
      relay is the board's single peer and the sats sit behind it, then
      `kPeers = 8` stops being the wall and the relay becomes the fan-out,
      which may be the whole answer to "a few dozen".
- **A chat line that is an AI, CONFIG chatbot** (Rob, 2026-10-06: "config
  chatbot will place into the chat something you can talk to ... The config
  chatbot should have the ability to read a file on the SD for the system
  prompt, use a small reasonable system prompt that is configurable ... Chat
  and /p messages should work"). Version not set; Rob called it "pretty small
  since youre just brokering the conversation".
  - **It works on a WROOM for one reason: no TLS.** A local LLM on the
    sysop's own network answers plain HTTP (Ollama's `/api/chat` on
    11434), so this needs a socket and a JSON body, not the ~40 KB of heap
    mbedTLS wants. That is the same wall that sent social posting to a
    webhook and FidoNet to a gateway sat, and it is why a *local* LLM is
    the design rather than a cloud API.
  - **The AI is a line number, not a letter** (Rob: "forget the AI part,
    just make it a node 12 or 0, something that can't be a user"). It is
    **12**, because the two numbers that cannot be a caller are already
    spoken for: `sysop_.id = 0` and `busy_.id = BBS_MAX_NODES + 1` (11),
    both in `Bbs::begin`. `S` and `B` are only how `nodeName` prints those
    two; underneath, the sysop has always been 0. Rob guessed that before
    anyone looked ("the SYSOP line S might need to be 0") and the code
    already agreed with him.
  - **It must not have a `Session`.** One is 6,980 bytes and the ESP32-CAM
    has 2,224 of static DRAM free, so twelve-plus-one does not fit on the
    floor board. Everything that addresses a line wants a *number*, not a
    session: `/p` resolves one through `nodeByArg`, and chat renders
    `#<node>:<handle><bracket>` from `nodeName`. So the bot's identity is a
    node number held in chat's own room list, and the work is teaching those
    two functions about 12 rather than finding 7 KB.
  - **`/p10 hello` already works**, checked in the source rather than
    assumed: `roomCommand` ends the verb at the first digit, and
    `nodeByArg` then runs `strtol(p, &end, 10)`, so it reads the whole
    number. (The `/sq 10` single-digit bug was `idOfTag`, a different
    function, fixed in 1.2.1-dev.3.) What stops 12 is one line:
    `if (n >= 1 && n <= BBS_MAX_NODES)`.
  - **`/p0` is refused today while `/pS` works, and that is backwards.**
    The digit branch starts at 1, so the one line a caller can be told to
    type cannot be typed. **In 1.2.2 on its own** (Rob, 2026-10-06: "we
    should adopt the similar change, include in 1.2.2"), ahead of the bot
    and independent of it: `nodeByArg` takes `0` as the sysop and `11` as
    the busy line, beside the `S` and `B` it already takes, so every line
    on the board is reachable by the number `WHO` could print for it.
    `nodeName` keeps printing `S` and `B` until the DDial research says
    otherwise, so nothing a caller sees moves. Rob: "ddial users are NOT
    gonna add a fucking space" and "/p10 should work, it better work".
  - **Settling the addressing now is the point, because the link inherits
    it** (Rob: "when you connect ddial up eventually its going to have this
    same limitation").
  - **The research is in, and both originals back Rob twice**
    (`internal/research-ddial-line-numbering-2026-10-06.md`, 2026-10-06):
    - **The console was 0 in both, never a letter.** DDial's own install
      manual: "The sysop's handle appears in the /S list as caller #0",
      with dial-in callers 1 to 7 and the console outside the seven; its
      FFlash mods list calls it "line 0" twice. GTalk read from source
      rather than from docs: `cport->console = (!port_num);` and, in the
      older header, `#define is_console_node(node) (!(node))`, with serial
      buffers allocated for ports 1..N only and node 0 left out of the
      free-line count. **Evidence is strong** (GTalk from source, DDial
      from two original manuals plus an independent search hit on the same
      sentence), with one honest gap: no Diversi-DIAL source survives
      anywhere reachable, so that half is manuals rather than code, and
      its quotes came through a summariser, so treat them as near-verbatim.
    - **The precedent for a non-human line is a number plus a MARKER
      CHARACTER, not a reserved letter**, and that settles the AI's shape.
      Neither system ever had a bot; the only non-human line was a link, it
      took an ordinary numbered slot (`/LINKn : Set node #n as a link`),
      and GTalk marked it by printing `=` instead of `:` before the handle
      in both `/S` and the DDial `/SP`. **This board already has exactly
      that mechanism**: `)` caller, `*` guest, `>` co-sysop, `]` sysop, so
      the AI is node 12 with its own bracket character in `rankBracket` and
      no new concept at all. The letter design that was briefly considered
      ("AI is the line, like S") has no historical support and is dropped.
    - **A link's addressing across stations was flat concatenation with no
      station field**: DDial put the link line's digit in front of the
      remote line's, so a link on line 3 makes the far callers #30 to #37
      and `/P32` reaches one. So **0 was addressable across a link too**
      (#30 being the remote sysop), which is the strongest argument for
      taking the number seriously rather than keeping a letter. GTalk's
      later IP version replaced the concatenation with `system/node`, which
      is the shape our own board linking should copy instead, since flat
      concatenation stops working at ten lines.
  - **So `/p0` ships in 1.2.2 and the DISPLAY change does not** (my
    recommendation, Rob's call). Accepting the number is additive and
    costs one `if`; making `nodeName` print `0` instead of `S` moves every
    list, the panel, the caller log and every test that reads a node
    column, for a cosmetic gain. It belongs in 1.3 beside the themes and
    the panel alignment, where those lists are being touched anyway.
    **Until then the board accepts a number it does not print**, which is
    a deliberate alias (the shape of the hidden `BULLETIN` alias) and not
    a fix for finding the sysop's line; `bbs_util.h`'s own comment about a
    list showing `c` for the node you must call 12 is the rule that says
    so, and 1.3 is where it gets honoured.
  - **To design before building:** who pays for the wait (a model answers
    in seconds, and Rule no. 1 says not on the loop, so the request belongs
    on the runner with the room told the bot is typing); what the bot is
    allowed to see (the room's history is other people's conversation, and
    a system prompt read off the card is the sysop's, not a caller's); a
    rate limit, since every line addressed to it costs the sysop's own GPU;
    and what happens when the model is unreachable, which must be the bot
    saying so in the room rather than the room stopping.

- **An RSS reader, as a satellite door** (Rob, 2026-10-06: "think of adding
  an RSS reader in here. This might be best served as a satellte door but
  the goal is to have a RSS reader that the user can read RSS feeds
  specified by the sysop as RSS News and then the satellite fetches the data
  and allows the user to view any specified RSS feed plus store any last
  read markers per-user"). Queued, version not set.
  - **A sat is right, and for the TLS reason again**: nearly every feed
    worth reading redirects to https, so the fetch cannot live on a WROOM.
    A sat joined to the router's Wi-Fi beside ESP-NOW does the fetching, and
    it keeps untrusted XML parsing off the board as well, which is the same
    argument that put binkp on a gateway sat rather than in the core.
  - **The per-user last-read marker is a solved problem here.** The forums
    already carry exactly it: `forums_ptr.h` is a mark plus a 16-byte window
    of what has been read above it, with no board in it and 22 host checks.
    Reuse it rather than inventing a second read pointer, which is how a
    board ends up with two that disagree.
  - **The question worth answering first: is a feed a forum?** If each feed
    becomes a read-only forum whose posts the sat delivers through the
    external-post link family that FidoNet already needs (author, origin,
    subject, body, message id), then the reader, the paging, the wrapping,
    the unread counts and the read pointers all come for free and the board
    gains no new subsystem. If it gets its own viewer instead, every one of
    those is built again. Decide that before anything is written.
- **An AP gateway sat: an open access point with a captive portal, listing
  the boards on the ESP-NOW network** (Rob, 2026-10-05: "Id like to be able
  to have a satellite be an AP and provide a gateway to the board directly
  ... people connect and the 'click here to login' then shows the BBS
  systems on the ESPNOW network. Then someone could say plant a few dozen
  around a fairgrounds and people could connect"). Study:
  `internal/study-ap-gateway-sat-2026-10-05.md`. **With CALLIN and `.onion`
  this is what Rob calls "the next big one"**, with the caveat "unless
  there is a better way based on research".
  - **It is a captive portal, not Improv** (Rob named it himself and then
    corrected it). And **the 2026-09-22 "no captive portal" ruling does not
    apply**: that was about provisioning the board's own Wi-Fi, where the
    USB cable already won. A portal on a sat is the front door for a caller
    who has only a phone, which is a different feature; do not kill this by
    citing that entry.
  - **The ceiling is ten caller lines and it does not move**, because
    sockets are capped at 16 on every chip in IDF 5.3.1. Dozens of APs feed
    at most ten callers at once. Rob's own words point at the answer, "the
    BBS **systems**" plural: several boards on one ESP-NOW network, a sat
    offering the choice, so the lines multiply by the boards.
  - **A fairground is the easy case, not the hard one.** Every ESP-NOW peer
    shares one channel and a board joined to a router is forced onto the
    router's; with no router nothing forces a channel and the sats may pick
    one. The 2026-10-01 trap is the thing to check there: a release image
    with no network never reaches `Bbs::begin`, so the board is simply
    dark.
  - **The base ESP32 is the target, and my first framing of this was
    measured against the wrong device** (Rob: "I dont see why a base esp32
    couldnt do this"). A browser terminal looked S3-only only because
    xterm.js was compared with the *BBS's* 1.5 MB app slots; a sat has its
    own partition table and a small firmware, as camsat does, so a 4 MB
    part leaves roughly 3 MB for assets. Build for the smallest part, as
    everywhere else.
  - **The terminal in the browser is the browser-SSH client reused with no
    internet**: xterm.js off the sat's own flash, a WebSocket to the sat,
    the sat bridging to CALLIN. No relay and no droplet.
  - **Open, and Rob's:** what a caller on an open AP is exposing. The
    phone-to-sat hop is in the clear and anyone in range reads it, so the
    choice is plain, a self-signed certificate every phone warns about, or
    saying so on the portal page the way the board's own connection line
    already does.
- **Mesh, Zigbee-style, as an option** (Rob, 2026-10-05: "repeater
  networking im thinking similar to zigbee, every device becomes a
  repeater, at our very least we'll make it an option"). This reverses
  `sat-types`'s "not planned" for the multi-hop mesh, which it priced at 3
  to 5 weeks against 1.5 for one hop. The reference is the right one and it
  names the cost: in Zigbee the mains-powered routers relay and the end
  devices do not, and the expense was never the forwarding but loop
  control, path repair and what happens when a node goes mid-route.
  - **Rob's own earlier instinct is the first thing to test: use a
    framework that exists.** Espressif ships ESP-WIFI-MESH and the newer
    ESP-MESH-LITE, so the question is whether one of those fits rather than
    whether we write routing over ESP-NOW. The catch is that both are
    Wi-Fi meshes with a tree and a root, a different topology from ESP-NOW
    peers, so adopting one may mean a sat runs a second stack beside the
    link. To be answered with figures, not a reflex.
  - **Rule no. 1 probably excludes the board from repeating.** A board that
    relays other boxes' frames is doing routing on the chip whose promise
    is that nothing stalls its callers. The Zigbee shape that fits is sats
    as routers and the board as what they route to, which is also the
    fan-out answer to "a few dozen": the board then holds one pairing
    rather than thirty, and `kPeers = 8` stops being the wall.
  - **Repeater to repeater is in scope** (Rob, 2026-10-05: "repeater to
    repetaer of the callin sat should apply"), so multi-hop, not one hop.
    My concerns, given to him and carried into the spec, with the shape
    that answers them:
    - **One channel, so hops consume capacity rather than adding it.**
      Every ESP-NOW peer sits on the same channel, where a real mesh
      spreads hops across channels, so a three-hop chain carrying one
      caller puts three times the frames on the same air. The chain that
      extends reach shrinks capacity, and a fairground wants both.
    - **Latency compounds and a terminal is the worst payload for it:**
      2-6 ms a hop forwarding from the receive callback, about 40 ms a hop
      on a tick, and two tick-driven hops is where a caller notices. A
      camera does not care about 100 ms; keystroke echo is the experience.
    - **A hand-planted chain has no redundancy and no repair.** One flat
      battery drops everything behind it mid-session. Zigbee survives that
      because every router has alternatives and the mesh heals, which is
      the 3-to-5-week version rather than the 1.5-week one.
    - **Forwarding is safe, terminating is not.** A repeater passing
      sealed frames it cannot open sees nothing; a node that terminates a
      session and re-originates it, which is what a terminal server does,
      reads every keystroke. The trick that would scale past twenty peers
      is the one that can read the callers, so the trust line is stated,
      never assumed.
    - **The shape proposed:** cap at two hops, plan the topology by hand
      rather than discovering it, forward from the receive callback and
      never from a tick, forbid a repeater from terminating a session, and
      have each node say where a frame died, because debugging a three-hop
      chain at a fairground with no console is otherwise a bad evening.
  - **SETTLED 2026-10-09 (Rob), and it overrides "the shape proposed"
    above on both counts: a full self-healing mesh, written as our own over
    the link we already have.** Offered the cheaper middle (routes that CAN
    change but are planned by hand, about 2 weeks) and the one-hop relay as
    costed, he took the 3-to-5-week version; offered ESP-MESH-LITE as a
    framework that exists, he took our own over ESP-NOW and the existing
    AES-128-CCM frames. So nodes discover each other, choose paths and
    repair around a dead box, and we own the routing.
    - **What the choice buys and what it costs, so neither is a surprise
      later.** Repair is the point and repair is most of the work:
      forwarding a sealed frame is the cheap fifth of it, and discovery,
      routing, loop control and path repair are the rest. The accepted
      downside, named before he chose: **a self-healing mesh can reroute a
      caller's session onto a longer path mid-call**, which is the worst
      thing that can happen to keystroke echo, where a camera would not
      care.
    - **Every hop is still on the board's router channel, and no mesh
      fixes that.** Zigbee spreads hops across channels and ESP-NOW cannot,
      so reach goes up and capacity goes down however clever the routing
      is. Shared air is physics, not a protocol shortcoming, and the
      published page already says it ("a chain reaches further and carries
      less"). Do not let "mesh" be read as "more capacity".
    - **The new requirement our own routing creates, which neither the
      one-hop relay nor a hand-planted chain had: route messages have to be
      authenticated.** A payload stays sealed end to end, so a repeater
      still cannot read it, but routing metadata lives OUTSIDE that
      envelope by construction, and in a self-healing mesh the NETWORK
      chooses the path where an operator used to. So anything in radio
      range can advertise itself as a good next hop and pull traffic
      through itself unless route advertisements carry something a
      stranger cannot forge. It cannot read what it attracts, but it can
      drop it, delay it, or watch who talks to whom. This is the one part
      of the design that must be settled before any code.
    - **The board does not route** (Rule no. 1): sats are the routers and
      the board is a destination.
    - **"The board then holds one pairing rather than thirty" was WRONG,
      and the spec corrected it** (`internal/spec-mesh-2026-10-09.md` §5.1).
      I wrote it here on 2026-10-05 and repeated it on 2026-10-09, and it
      does not survive the key design: because frames stay sealed end to
      end, the board holds a key for **every** sat behind every repeater,
      so pairings go UP, not down (32 when the mesh is on, heap rather than
      static DRAM). What stops being the wall is the **ESP-NOW peer table
      of 20**, because a far sat is never a radio peer of the board at all.
      The error came from reasoning about the relay as if it terminated
      sessions, which is exactly the thing this design forbids.
    - **Watch the peer table, not just the pairings.** ESP-NOW's own
      `ESP_NOW_MAX_TOTAL_PEER_NUM` is what bounds how many neighbours one
      node may hold, and a mesh node needs a neighbour for every box it
      can hear, not just the ones it is paired with. Check the figure in
      5.3.1's headers before the spec fixes a fan-out.
    - **Next step is a spec, not code**, the way LINK.md was written before
      the link: the frame wrapper, the neighbour table, how a route is
      advertised and authenticated, loop control, how a dead node is
      noticed and how long repair takes, and what a reroute does to a
      session in flight. Nothing is built until Rob has read it.
    - **The published page is now wrong about this.** `/satellites/repeater`
      (site 1.6.10) says "chain" nine times and "mesh" never, and describes
      hand-planted boxes with fixed routes, which was accurate when it was
      written this morning and is not accurate now. It has to be rewritten
      to describe a mesh, keeping its own rule that nothing of it is built.
- **The words are settled (Rob, 2026-10-05), and the spec is
  `internal/spec-callin-node-2026-10-05.md`.** One device with roles, as Rob
  corrected it, not two boxes:
  - **a gateway sat**, kind **3**, already reserved in LINK.md and
    `link.h:149`. It completes the set by direction: an **orbiter** feeds
    the board data, a **door sat** is one a caller goes *into*, a **gateway
    sat** is one a caller comes *in through*.
  - **Roles are Rob's own words**: access point, terminal server, repeater.
    Runtime settings, never build flags, because three build variants would
    be the two-box design wearing one repository.
  - **The page is the portal**; the repo is **`unleashed_callin_sat`**
    (Rob's own name, 2026-10-05: "I'll create unleashed_callin_sat as the
    repo, just push as you build", over the spec's proposed
    `unleashed_callin`); what it speaks stays **CALLIN**, family 3.
  - **The internet-side box is the broker**, reversing the broker study's
    own recommendation of "repeater": Rob used that word twice unprompted
    for the ESP-NOW role, and a word he uses is the word. Its strings go in
    a sibling `reachwords.h`, because a broker is not a sat.
  - **"Node" could not be kept**: it already means a caller line everywhere
    (`BBS_MAX_NODES`, `nodeName`, `NODES`, "node 1 of 10"). That is the
    second meaning of a word, which is the bulletin rule exactly.
  - **How a gateway reaches a board is a per-board choice, not a role**:
    over the link with a pairing, or over plain IP by telnet when both are
    on the same Wi-Fi. **The IP way needs no pairing, no CALLIN and no core
    change**, which is what makes phase 1 a week.
  - **All eight role combinations are legal**, all-off included (a gateway
    being configured must say so rather than look broken). What is refused
    is a setting inside a role, and the one hard impossibility is an AP on
    a channel other than the board's: one radio, one channel.
  - **Phase 1, approved to start: 6 to 8.5 days, new repo, no core change.**
    The three-switch framework from the first commit, the access point role,
    the terminal server role (Rob added it: it buys the desk-terminal and
    phone-plus-terminal cases at once and is the only cheap proof the roles
    are switches over one core rather than three programs in a trench
    coat), and the IP uplink with the board joined to the gateway's own AP.
    It also proves what research cannot: that a portal pops on a modern
    phone, that xterm.js satisfies the board's own detector, that CP437
    draws, and that the echo is bearable.
  - **Staff elevation** (Rob, 2026-10-05: "only allowed of secure on wired
    terminal. rate limits apply"): **never over an access-point line**, and
    over a terminal-server line only while that path is secure end to end,
    which is checkable rather than an adjective because the link hop is
    sealed with AES-128-CCM and the other hop is a cable. **And a rate
    limit applies**, which is new work: `guard.h:85` keys the ban list on a
    `uint32_t ip` that a gateway caller does not have, so the limit has to
    key on something else. The trap to design against is that keying on the
    pairing lets a troublemaker reset it by being a different sat, while
    keying board-wide lets them lock the sysop out of their own board.
  - **A board opts in to being gatewayed, off by default and per pairing**,
    because pairing consents to a device and not to a purpose, and the
    per-pairing flag is the only lever against a troublemaker when nothing
    keys on an address. `console` stays the board's per-pairing flag and
    never the gateway's claim, which is what keeps LINK.md's rule that
    nothing a peer sends grants a caller anything.
  - **A repeater never terminating a session is forced, not policy**: it
    holds no key, so it can drop or delay a frame and nothing else. What
    needs saying instead is the opposite device, a **concentrator**, which
    terminates many callers and re-originates them, reads every keystroke,
    and is the only thing that scales past twenty gateways a board.
- **The gateway sat's access point is passworded by default** (Rob,
  2026-10-05: "then make it a configurable option. default password
  unleashed"). Configurable, so a sysop may clear it for a genuinely open
  AP, but the default is WPA2 and therefore **CCMP on the phone hop**.
  - **`unleashed`, the same word as the published default sysop password**,
    and deliberately so: it is a published default meant to be printed on a
    sign at a fairground, not a secret. It is 9 characters, which clears
    WPA2's 8-character minimum, so a shorter default later needs checking.
  - **Our pinned IDF gives exactly two usable modes, nothing between.**
    Confirmed from `esp_wifi_types_generic.h:339` in
    framework-espidf@3.50301.0: "Do not support AUTH_WEP, AUTH_WAPI_PSK and
    AUTH_OWE in soft-AP mode. When the auth mode is set to WPA2_PSK,
    WPA2_WPA3_PSK or WPA3_PSK, the pairwise cipher will be overwritten with
    WIFI_CIPHER_TYPE_CCMP." So WPA2 gives CCMP free, and OWE is not merely
    missing on 5.3.1 but explicitly unsupported for soft-AP.
  - **Which settles the HTTPS question by removing it** (Rob: "the http page
    on the captive portal doesnt matter if encrypted or not"). With CCMP on
    the phone hop and AES-128-CCM on the link hop, every hop is encrypted
    and the portal being plain HTTP is irrelevant, exactly as a home
    router's own admin page is. The certificate argument now applies only to
    the cleared-password exception.
  - **A password of 1 to 7 characters is refused with a reason**, never a
    silent fall back to open: that is the shape of the CONFIG wifi trap
    already recorded here, where a changed SSID with an untouched password
    saved an open network and the next boot tried it as one.
  - **One chain written down rather than solved**, flagged to Rob once: the
    default AP password is the same word as the published default sysop
    password, and in the no-router case the gateway IS the board's network,
    so a caller joining with the printed Wi-Fi password sits on a local
    address, which is the one place the published sysop default is
    accepted. It bites only on a board nobody has set up (the first-boot
    flow pushes every sysop off the default, and a board still on it
    defaults to `closed`), and the phase 3 rule refusing staff on an
    access-point line closes it properly.

- **The open-AP hop CAN be encrypted, just not on our pinned IDF** (found
  2026-10-05, after Rob read "and cannot be" in the gateway sat's README and
  said it seemed wrong; he was right). The standard's answer to "an open
  network that is nonetheless private" is **OWE, Opportunistic Wireless
  Encryption, sold as Wi-Fi CERTIFIED Enhanced Open** (RFC 8110): per-client
  CCMP keys with **no password at all**, so anybody may join and nobody
  nearby reads anybody else's traffic. Checked across the three frameworks
  installed here rather than recalled: `CONFIG_ESP_WIFI_ENABLE_WPA3_OWE_SOFTAP`
  is **absent in 5.3.1 (our pin) and in 5.5.3, present in 6.1.0**. So it is a
  future option behind a major framework move, not an impossibility.
  - **Two arguments had been run together, and that is what produced the
    overclaim.** TLS is refused on *certificate* grounds (a captive portal
    cannot be served over HTTPS without a signature nobody has, and a
    self-signed one warns on every phone). That is a separate matter from the
    Wi-Fi link being unencrypted, which is the framework pin. Keep them apart.
  - OWE would be partial anyway: a phone too old for it falls back to open in
    transition mode.
  - **The general rule this re-earned:** prefer "does not today, because X"
    over "cannot". This project has three recorded cases of a comment or doc
    asserting something the code did not do and being believed, and a README
    that says "cannot" closes an investigation somebody would otherwise do.
  - **And what IS sealed, so nobody muddles it again:** the ESP-NOW hop is
    encrypted and has been since 1.2.0 (our own AES-128-CCM a frame, the
    20-byte header as associated data, keys from a P-256 ECDH confirmed by a
    four-digit code; 93.6 us to seal and 94.7 to open on a **base** ESP32).
    It is the same cipher and mode as 802.11's CCMP but not CCMP, which is
    that standard's own framing of AES-128-CCM. A serial terminal's cable is
    physical. Only the phone-to-gateway hop is in the clear.

- **Three lessons from the gateway sat's host tests (2026-10-05), general
  rather than that repo's**, kept here because each would bite this one.
  1,826 checks, 0 failures, and **sixteen guards proved by removal**: the
  suite compiles once per guard with exactly one taken out and refuses to
  pass unless something catches each. That found **five tests passing for
  the wrong reason**, and two real bugs.
  - **`#if` cannot see an enumerator.** Written as an enum, every `#if`
    compared 0 against an unknown identifier, so the condition was false and
    **every DNS guard was compiled out of the firmware**, not merely out of
    the tests. `-Werror` caught it on an unused parameter, which is to say
    nothing aimed at it did. A `#if` over anything but a macro is silently
    false, and this project's board profiles are `#if` the whole way down.
  - **A prefix test over a set of words is only safe while no word in the
    set is a prefix of a word outside it, and nothing tells you when that
    stops being true.** `isYes("off")` returned **true**: it tested the
    first letter against `y Y 1 o O t T`, and "off" shares its first letter
    with "on", so a sysop switching a role off switched it on.
  - **The thing that verifies the tests can itself be vacuous.** The
    guard-removal runner first reported "every guard has a test" having
    tested none, because it built its case list from a shell variable that
    did not exist. Same shape as the usability check that could not see a
    doubled footer and the `or` in a site check that cannot fail: **a
    verifier needs its own proof, and the cheap one is to assert the count
    of cases it ran.**
  - The five tests passing for the wrong reason are worth the pattern too:
    each was refused by a *different* guard than the one under test (a
    compression-pointer case that was simply too short, a truncation sweep
    whose read past the end stayed inside a long-lived allocation), and one
    clamp was tested at an over-amount that happened to land on a multiple
    of the ring size, so the mask hid its absence and both readings were
    right by accident. **Proving a thing is refused is not proving which
    check refused it.**

- **CONFIG's information-page form does not say where the body is written**
  (Rob, 2026-10-05, sitting in `INFO PAGE 0` on HQ: "where does the contents
  go?"). The form carries Page title and Who may read it, and nothing else,
  because titles and levels live in `system.cfg` while the text lives in
  `<userdata>/info/` and is written with the composer through
  **`INFO <n> EDIT`** (`INFO <n> CLEAR` empties it). That split is right and
  the form should not hold a 1.5 KB body, but a sysop standing in it has no
  way to learn the verb: the help only appears at the `INFO` listing, which
  is not where somebody editing a page is.
  - **The machinery already exists.** `FormField` has a `note`, shown on the
    status line for the focused field, added in 0.17.10 so private account
    fields could say so while being typed into. A note of the same kind on
    the title row is the whole fix.
  - Keep it inside 39 columns at 40, like every other note, and give the
    page's own number (`INFO 0 EDIT`) rather than a placeholder, since the
    sysop is looking at exactly one page.
  - Same shape as the queued plugin on/off item: the fact is in hand and
    simply not shown at the moment somebody needs it.

- **1.2.2 is built and ready to tag (rel-1.2.2, 2026-10-07).** Six items,
  not five: Rob added the chat line truncation fix during integration. The
  two lanes (`ssh-lines` and `portmap-1.2.2`) merged onto `rel-1.2.2`, both
  from c2ac89e, so the four conflicts were all appends and only one needed a
  decision: CONFIG network's live-save list now carries four exceptions from
  two lanes (`cgnat_local`, `closed`, `ssh_lines` behind `BBS_HAS_SSH`, and
  `port_map`, which also calls `portmap::askNow()`). What the integration is
  worth remembering for:
  - **The chat bug was real and its stated cause was not, which is why the
    fix is not the one that was asked for.** The report was that `kLineMax`
    64 against `BBS_LINE_MAX` 72 let the editor take 72 and the room keep
    64. It does not: `armInput` has armed the editor at
    `min(cols - 2, kLineMax)` since 0.10.0, so the ceiling was already
    enforced and already a ceiling rather than a width. What was wrong is
    that **hitting it said nothing**: `editor.cpp`'s
    `if (len_ >= max_) return Res::Editing` swallows the keystroke with no
    bell and no echo, so a caller watched the sentence stop growing. On a
    40-column terminal the ceiling is 38, which fits the reported "38% of
    traffic losing its tail" far better than a 64/72 mismatch would. The fix
    rings the bell, in `chat::onKey` alone, reading `Session::bellOff` live.
    `kLineMax` is deliberately untouched: the ring is
    `kTagMax + 1 + kLineMax` per line times `history` (48), allocated at
    plugin start, so raising the ceiling spends heap on every line of the
    room. **Fix what the measurement says, not what the diagnosis says.**
    **One bell a line, not one a refused keystroke** (`g_fullRang`, the code
    review of the first cut): a paste of two hundred characters past the
    ceiling was a continuous tone, and the bells also eat the timeline room
    `BBS_RX_ROOM` gates that caller's own socket reads on, so their typeahead
    stalled behind their own beeping. Cleared by any key the editor does
    take, so backspacing and carrying on rings again. Every other "no" on
    this board says it once, and **a notice that repeats per event becomes
    its own denial of service when the event is a keystroke**: the same
    shape as 1.1.2's refusal logged every pass.
  - **The three docs described the pre-review behaviour and the code did
    not** (found finishing the release, fixed in the same commit): CHANGELOG,
    CHAT.md and COMMANDS.md all said the room rings "for each key it will not
    take", which is exactly what the latch above removed. The test asserted
    `bells == 1` and passed, so nothing mechanical could catch it. **When a
    review changes a behaviour, the sentence that describes it is part of the
    change**, not a follow-up.
  - **`/p0` was already working, and the commit that claims it did not touch
    it.** 4d2702a changed `Bbs::nodeByArg`, which `PAGE`, `TIME`, `KICK` and
    `SNOOP` share; chat's `/p` has its own `parseNode`, and that has always
    read `0` and two digits. So the headline names a path the commit never
    changed, and the test goes through PAGE because that is where the change
    actually is.
  - **A test that passed 4 of 4 against the parent, caught by running it
    there.** `test_config_plugin_state`'s first cut asserted the marking
    rule contract-style: every mark is one of `' '`, `'-'`, `'!'`, chat
    carries none, and the key appears exactly when a mark does. Every one of
    those holds on the build with no feature at all, because every row then
    carried a leading space and an empty set of marks agrees with an absent
    key. It needed "at least one plugin carries a mark" to be worth
    anything. **A contract test can be vacuously true; the fix is to insist
    something is actually there.**
  - **tools/testclient.py auto-merged with no conflict, and that is the case
    to distrust.** Checked by hand: `PIN_BOARD` byte-identical to the
    ssh-lines version, every other per-profile table the union of both
    lanes, and ORDER_NAMES 214 + 2 + 38 = 254 with all 254 test functions
    scheduled exactly once. The lanes' port offsets overlap (both took
    3923-3925) and that is harmless, because `parallel.py`'s
    `port_offsets()` builds a set and a worker runs one lane at a time.
  - **Worth knowing for `--jobs`: one port block now packs 16 workers**, not
    the 27 of 1.1.2-dev.3, because portmap's offsets take the span to 4303.
    `--jobs 24` is not refused; it quietly gets 16.
  - **Found by the review and deliberately NOT fixed in 1.2.2, queued for
    1.2.3: announce republishes the board's own port the moment a mapping
    lapses, including a port it has already learned belongs to another
    host.** `publicPort` (announce.cpp) falls back to `g_public` when
    `portmap::externalPort` returns 0, which it does unless a mapping is
    held. On a router that answered UPnP 718 `ConflictInMappingEntry` the
    board *knows* 6400 is forwarded to somebody else on the LAN, walked to
    6401, and on a lapse goes back to advertising 6400: callers are then
    sent to a stranger's box rather than to nothing. Nothing nudges announce
    on a change either, so the directory keeps the old number for up to
    `interval` minutes, where a caller join already gets a nudge.
    **Not fixed here because the fix is new behaviour** (remember the last
    granted external across a lapse, and nudge on a change) and a patch
    release is the wrong place for it; the trigger needs a router that
    refuses the port AND offers another AND then lets the lease lapse. The
    failure direction is bad enough that it should not sit in the queue
    long.
  - **Owed to the web agent before the site catches up:** CLAUDE.md's own
    note that nine reader-facing passages and `/roadmap` gate `PORTMAP TEST`
    at 1.2.2 is a **website** job. Nothing in this repo mentions
    `PORTMAP TEST` outside CLAUDE.md and `internal/`, so the firmware side
    needed no re-gating.
  - **In 1.2.2, final (Rob trimmed it twice on 2026-10-06, then added the
    chat fix on 2026-10-07):** ten SSH lines with `ssh_lines`; the two ban
    fixes (the fail-open table and the 24.86-day resurrection); port mapping
    with all three protocols, proven on a real router; **every line
    addressable by its number** (`0` for the sysop and `11` for the busy
    line, through `nodeByArg`); **plugin on/off in CONFIG's page list**; and
    **the chat room ringing when a line is full**.
  - **Tested, and what the release did NOT build** (Rob, 2026-10-07, cutting
    the scope: the GitHub Action rebuilds every image from a fresh checkout
    at the tag, so building all 23 envs locally duplicates 45 minutes the
    pipeline does anyway, and a genuine failure shows up there as a link
    error). Targeted host groups shell, messaging and plugins, card and no
    card at once: **1,212 / 0 with a card and 1,070 / 0 without**, 107 tests,
    5.5 minutes on `--jobs 16`. The `ssh` group on the S3 host profile:
    **144 / 0**. Each of the three new tests was also run against its own
    parent and fails exactly where its docstring says: the bell check alone
    on d8dc8b9, `page 0` and `page 11` on 6521885, "at least one plugin
    carries a mark" on 9ea9601.
    **Static DRAM off the ELF, the three ESP32 boards only**, which is what
    the local build was cut down to: WROOM 166,096 (**14,640 free**, -408 on
    1.2.1), Freenove 177,040 (**3,696 free**, -416), **ESP32-CAM 178,512, so
    2,224 bytes free** (-416 on 1.2.1's 2,640). Images 1,291,728 /
    1,368,528 / 1,425,056. Zero warnings on all three.
    **The six S3 boards' figures were not read**, so nobody knows what 1.2.2
    cost them; they have 65 to 80 KB free each at 1.2.1 and the shared code
    moved by about 400 bytes, so there is no risk there, but the figures are
    a gap to fill from the Action's own link output. **The ESP32-CAM is the
    one to watch**: 2,224 bytes is 185 per session across the twelve slots,
    so anything new wanting per-session state on that board is arithmetic
    before it is design, and the next 400-byte core change takes it under
    2 KB. Read it off the ELF at the start of 1.2.3 rather than at the end.
  - **Moved to 1.3:** themes, the hamburger menu on touch panels, the 4.3B
    panel alignment pass, and three taken out of 1.2.2 on 2026-10-06:
    - **the staff-password counter that cannot be exhausted.** The hole is
      real and the entry above stands; what moved is when. It is not a
      regression, and the release was already short.
    - **`ssh_port` in announce.** The consequence to know: the directory's
      padlock shipped on the site side at 2.0.16 and **cannot appear on any
      listing until this ships**. Nothing breaks; it simply shows nothing.
    - **the 32-hex token refusal.** Rob, 2026-10-06: "its working now" - HQ's
      listing updates again, so this is a guard against the next bad paste
      rather than a fix for a live fault. Worth keeping queued: it is the
      third token bug of this shape, and the lesson is to validate a length
      where it is typed rather than where it is used.
  - **Moved out of any version:** the screen redesign. Specified in
    `internal/screens-copy-2026-10-01.md` and
    `internal/screens-style-2026-10-01.md`, and nobody has drawn anything.
  - **Not placed, both small:** lurk looking like a hangup, and the
    info-page form not saying where the body is written.
- **`PORTMAP TEST`: is my router compatible, without opening anything**
  (Rob, 2026-10-06: "is there a 'test' that can be run to see if a router is
  compatable ... have it reported in config_board if its something we can
  test just in time"). In 1.2.2.
  - **It works because all three protocols have a read-only query that
    creates no mapping**: NAT-PMP's public-address request, PCP's ANNOUNCE,
    and UPnP's SSDP discovery plus `GetExternalIPAddress`. So a sysop can
    find out whether their router answers **without the feature being on and
    without a port being opened**, which is the whole point: today the only
    way to know is to switch it on.
  - Two of the three are already implemented, because the board uses them
    for the carrier verdict.
  - **Not probed on every CONFIG open.** Rob asked for just-in-time; the
    answer for a given router is stable, so a probe per page open is cost
    for nothing. It follows the kept-free-space pattern instead: probed on
    demand, the result remembered and shown on the row with an "as of",
    re-probed by `PORTMAP TEST`.
  - **On the sysop menu** (Rob, 2026-10-06: "make sure its in the sysop
    menu"), beside `PORTMAP`, rather than being a verb somebody has to know
    exists. Same `Menu::Sysop` placement and `CF_SYSOP` flag.
  - **And a button on the CONFIG page itself** (Rob, same day: "maybe from
    the config board have a button 'run portmap test' since people will want
    to see that right away"), which is the better of the two because it sits
    where the decision is being made rather than where somebody already
    knows to look. The command stays as well: the button for discovery, the
    verb for a sysop already at a prompt.
    - The machinery exists: `FF_ACTION` is a button field and
      `Form::Res::Open` says which was pressed, which is how CONFIG files
      opens an area's sub-page. Plain ASCII has no cursor to put a button
      under and already falls back to asking (`Area 1 [name] open (y/N)?`),
      so that case is covered by the existing pattern.
    - **It is on CONFIG network, not CONFIG board**, because that is where
      `port_map` lives.
    - **The probe takes seconds** (SSDP discovery, an HTTP fetch, a SOAP
      call), so the button cannot block the form: it wants the walk-and-
      spinner treatment the forums' write-wait uses, with the result landing
      on the read-only row.
  - It reports which protocol answered and the outside address, and
    therefore gives the **carrier verdict for free** — which is the one
    thing nothing else on the reachability ladder can tell a sysop, and it
    can now be had without opening a port at all.
  - **MOVED TO 1.2.3** (Rob, 2026-10-06, after seeing the estimate: "portmap
    test move to the nexct version"). It was the long pole in 1.2.2 at 1 to
    1.5 days, nearly all of it the CONFIG button rather than the probe, and
    dropping it takes the release to about 1.5 to 2 days. **Port mapping
    itself still ships in 1.2.2**; only the read-only test and its button
    move.
    - **So the docs must be re-gated before the 1.2.2 tag**, which is the
      cost the other option avoided and is now owed: nine reader-facing
      passages and `/roadmap` describe `PORTMAP TEST` and the "Run port map
      test" button at 1.2.2. **It is not a find-and-replace on `1.2.2`**,
      because the same pages gate the port-mapping feature at 1.2.2 and that
      part is correct; only the test's own sentences move to 1.2.3.
    - The entry below is kept as written, because the design is settled and
      only its version moved.
  - **It WAS a tag blocker for 1.2.2, and the reason is worth keeping
    because it will recur: the copy got
    written first** (Rob's call, 2026-10-06: build it, keep the copy). The
    port-map documentation already describes `PORTMAP TEST` and the "Run
    port map test" button, gated at 1.2.2, while `portmap.h` on
    `portmap-1.2.2` exposes `tick, askNow, status, whyText, whyShort,
    whatToDo, line, addrText, externalPort` and no test entry point, and
    COMMANDS.md documents `PORTMAP` and `PORTMAP NOW` alone. **The site's
    gate is version-granularity only** (`rels[0]["sort"] >= gate[0]`,
    sitekit.py ~1125), so it cannot express "1.2.2 only if the feature
    made it": the day the tag lands, nine reader-facing passages and
    `/roadmap` point at a button that may not exist. So the command and
    the button cannot slip out of 1.2.2 without the published docs lying,
    which is what makes them blockers rather than queue items.
    **The general shape, worth keeping because it will recur:** a
    documentation gate keyed on a version is a promise that everything
    gated at that version ships in it. Writing the copy ahead of the
    firmware is fine and often better, but it converts a feature from
    "planned" to "owed", and the conversion is invisible until a tag makes
    the page wrong. `/roadmap`'s own comment already warns against listing
    an unbuilt thing as built, after the same mistake one review earlier.

- **CONFIG's page list should show each plugin on or off** (Rob,
  2026-10-05: "Config should show on/off for plugins from config"; queued
  for the next time the BBS code is open, not started). Cheap: `configPages`
  (`src/core/bbs_sysop.cpp` ~2645) **already calls `plugins::running(i)` in
  that loop**, to hide camsat while it is running, and then prints
  `plugin: <title>` with no state. The fact is in hand and not shown.
  - **Three states, not two.** Running; switched off; and **cannot run
    here**, which this board already distinguishes elsewhere (a card-only
    plugin enabled with no card says so, 1.0.0) and which is the S3-only
    greyed-row convention. A sysop who sees "off" for a plugin that could
    never start learns the wrong thing.
  - **A marker, not colour alone.** Plain ASCII has no colour, which is the
    same reason numbers work beside cursor keys everywhere here. The house
    pattern is a one-character mark with a key under the list, as the
    `*GUEST >CO-SYSOP ]SYSOP` footnote does. Colour may reinforce it.
  - **Width is the real constraint.** Those rows are already clipped at a
    word break because `board` and `forums` wrapped on a C64 (found
    capturing the setup guide, website 0.16.0), so a marker has to come out
    of the name column or the description, with a 40-column form decided
    rather than discovered.
  - Worth deciding at the same time: whether the row is also where a plugin
    is switched, or whether it stays a sign and the switch stays on the
    plugin's own page, which is where its `enabled` key already lives.

- **A live fail-open hole in the ban list, found 2026-10-05 and folded into
  the SSH-lines lane on Rob's call** (so it costs no build cycle of its own).
  `BanList::slotFor` (`src/core/guard.cpp` ~71-86) takes an empty slot, then
  the oldest **expired** one, and when neither exists resets `slots_[0]`: so
  with all eight `BBS_BAN_SLOTS` carrying **active** bans, banning a ninth
  address silently clears one. Reachable in ordinary abuse at 27 wrong
  passwords from nine distinct addresses inside one fifteen-minute window,
  and the boards are listed publicly. It is the "guard bounding the wrong
  quantity" shape, and what makes it worth fixing at once is the direction:
  **it fails OPEN on authority**, where everything else here fails shut. The
  fix is to refuse rather than evict when every slot is an active ban.
  **Found by costing a feature, not by looking:** the gateway sat's new
  per-pairing rate limit tried to reuse `BanList` as free storage, and
  discovering the eviction is why that limit got its own 96-byte table
  indexed by peer slot instead.

- **An ESP32 running the directory, its own item** (Rob, 2026-10-05: "if we
  NEED it to help the user get outside the firewall routing we could have an
  esp32 device acting like directory, or an esp32 version of directory
  running more obscure and hidden networks privacy forward not in the
  directory ... this is about discovering networks and bridging the gap ...
  this is not part of callin"). **Explicitly not part of CALLIN**, and not
  the AP gateway either.
  - **It fits the core value better than anything else on the list**,
    because the directory is the one piece of this project that is still a
    computer. The HTTP is already proven on-chip (the backup window runs
    HTTP inside the BBS select loop, no httpd task, 27 KB of flash saved
    and host-testable), and a listing is small enough that a flat file does
    what SQLite does on the droplet, the way `users.txt` already does for
    accounts. So a whole BBS network with no computer anywhere in it is
    reachable.
  - **The catch is that a directory has the same inbound problem a board
    has**, so an internet-facing one still needs a forwarded port. Where it
    is unambiguously strong is the case needing no internet at all: the
    node-local list of boards a fairground portal must show is the same
    mechanism at a smaller scale, so the node's board list should be
    designed so an ESP32 directory could later feed or replace it.
  - **"Not in the public directory" is obscurity, not anonymity**, and must
    be said that way so nobody over-trusts it.
  - **the local console** (a terminal on a sat or on the board) uses the hidden sysop node.
  - **The terminal sat goes on the website when it's ready** (Rob, 2026-10-01): its own installer page under /satellites, like the camera sat, with its docs, and a **wiring diagram** for a serial device and for an old-school terminal (a VT220 or a DB9/DB25 RS-232 port): the sat's UART pins, an RS-232 level shifter (MAX3232-class) since RS-232 is ±12 V, the DB9 pinout (TX, RX, GND, and RTS/CTS, DTR/DCD if hang-up uses them), null-modem crossing for a DTE terminal, and the baud and format settings that match a VT220's set-up. Drawn in the site's line-art style, checked against a real wiring before it is published.
  - **A hardware button on the terminal sat** (Rob, 2026-10-01: "since its tied to a console add a hardware button to disconnect, reconnect, etc"): a press hangs up the terminal's session (the board sees a clean hang-up, the line freed); a press while idle connects, or reconnects to the board; a long press could pick between paired boards or show the sat's status on the terminal. The sat's BOOT button where the board has nothing better, an external one on a free pin otherwise. Specified with the sat.
  - **The serial bridge plugin retires** (Rob approved). Bridging a caller to a serial device becomes a sat reached with UPLINK, like a door sat. That frees its flash and UART on every board for the local caller line. CONFIG serial becomes the caller line's page.
- **1.2.3 plan (Rob, 2026-10-01, superseded in part above): a serial caller line on every board.** A USB-to-serial adapter or an RS-232 level shifter on a free UART becomes a caller line: the same detection, login, chat and files as telnet, for the legacy serial machines this board is for (a VT220, an RS-232 port through a null modem, a modem answering). Decided by Rob:
  - **it takes one of the 10 caller lines** while it is on (say node 10): zero static DRAM, a socket back, on every board whose pins allow (the ESP32-CAM may have none free; on the USB-console S3s, UART0's 43/44 are free for it). Not an extra session (about 7 KB each).
  - Built beside the serial bridge plugin, which already owns the UART driver and pins, as a mode of it.
  - To specify first: the baud rate and format; hang-up by carrier detect or DTR on a pin, or an idle timeout with none; the line's trust (physical access, so treat it as the local network for the published default and staff); pins per board; a Hayes-style modem answer as a later option.
  - **Boards with no free pins for it don't get it** (Rob). **CONFIG serial sets it up and defines its behaviour** (Rob): today's page is the serial bridge's, so it gains a mode (Bridge or Caller line) and, for the caller line, the pins, baud, format, flow control, the hang-up method (carrier-detect pin, DTR pin or idle timeout) and its timeout, and which node it takes. On a board with no usable pins, CONFIG serial shows the caller-line rows greyed with the reason, the same pattern as the S3-only rows.
  - **The local console (the BLE keyboard and panel terminal, if it is built) uses the hidden sysop node**, not a caller line (Rob: "the console line should use the sysop hidden line unless we can have a dedicated console line").
- **1.3.0 plan (Rob, 2026-09-29):**
  - the features sat (above);
  - **camera sat 2:**
    - timelapse frames appended to an MJPEG-AVI on the card, split by day, month or year, with an option to keep the original photos too, downloaded from FILES;
    - store-and-forward: sats send late frames with their capture times;
    - motion pictures through the same path;
    - the space limits (FAT32's 4 GB cap, plain AVI's 1-2 GB, OpenDML for long periods) to be worked out then;
  - **ham radio**, below.
  - **ZMODEM** (Rob, 2026-09-29: "lets make this a 1.3 feature"), on every board. Space is not the limit: a file-backed sender answers ZRPOS by seeking and resending, so it needs no retransmit window (PLAN-FILES.md Phase 7's buffer concern does not apply); share the XMODEM engine's 1 KB block buffer in a union (one transfer board-wide), estimated a few hundred bytes of static DRAM, which fits the ESP32-CAM's 2,720; code estimated 8-15 KB against 175 KB free on the ESP32-CAM's slot. The real work is streaming through the caller's timeline (IAC doubling plus ZDLE), ZRPOS resume and the ZCRCW/ZCRCQ handshakes; test against lrzsz and SyncTERM, never only a client written beside it. Have `optimize` measure the union's static delta on the ESP32-CAM build before building. **Measured/estimated in internal/fidonet-zmodem-2026-09-29.md:** 30-60 bytes static, 8-11 KB flash (the XMODEM engine is 1,188 bytes); spec 9.1 confirms ZRPOS just resets the sender's offset. **A core change it needs that was not in the plan:** a socket is read only while `BBS_RX_ROOM` (2,600 of 3,072) is free, so a streaming sender would never hear the receiver's ZRPOS; a transfer must keep reading its socket while its output is full. About 2.8x on a long link, capped by the 2,880-byte TCP send window.
- **FidoNet, decided by Rob 2026-09-29** (from internal/fidonet-zmodem-2026-09-29.md): **build it, 1.4.0**, after forum phase 0; ~~a core plugin~~ **a gateway sat** (Rob, the same day, reversing the core-plugin choice: extras go on sats). The sat runs binkp, packets, ARCmail, dupes and the hub polls, joining the router's Wi-Fi beside ESP-NOW (camsat never joins Wi-Fi, so that is new sat-side work), so untrusted packet parsing, the ~43 KB inflate heap and the outbound socket stay off the board. The board gets a generic **external-post link family** (a post in, a local post out: author, origin, subject, body, message id, reply id), designed so board linking, the superchat and the routing middleware reuse it; the features sat's EVENT/PUBLISH/GRANT cannot carry posts. Forum phase 0 and foreign-author storage stay board work; the board still needs a card. One FTN address per board if a sat is ever shared. **fsxNet first** (poll-only nodes accepted; the sysop's real name goes in its nodelist; applying is an emailed form). Phase 1: one uplink, binkp outbound polls, raw .PKT (ARCmail bundles in phase 2: inflate needs ~43 KB heap), one echo in and out, netmail into a sysop-only forum (`MailRec` is frozen at 564), about 250 bytes static and 20-26 KB flash (estimate). No forum format migration: a foreign author is one reserved author id plus a 20-character name; full name, FTN address, MSGID and REPLY are 0x01 lines at the head of the body; our MSGIDs are computed. binkp and announce take turns for the outbound socket. Still Rob's: posting rules for linked forums (accounts only, a warning line, a daily cap) and whether to fold to ASCII on import or wait for per-terminal charset in the reader. FidoNet proper needs Zone Mail Hour, so there the board is a point.
- **1.3.0 is being integrated on rel-1.3.0 (2026-12-22), from five lanes.**
  Each lane's report is in release-prep/lanes-1.3.0/. Host-tested only.
  - **A: stream caller lines** (`src/core/line.h`, `bbs_line.cpp`) and the
    serial caller line, a mode of the serial plugin. A producer on the loop
    opens a session on a node it reserves; telnet and SSH never get that node.
  - **B: packet radio** (HAM.md), below.
  - **C: security and small fixes**, the staff counter that cannot be
    exhausted among them. **Its cost, for Rob to accept: an attacker can keep remote
    staff elevation held while the attack lasts.** They cannot raise the guess
    rate, the LAN still elevates, and no ban is lifted.
  - **D: the network stack made visible**, and the HQ theory corrected (above).
  - **E: themes** to internal/tty-ux-themes-2026-10-01.md (+18 KB of flash,
    +48 to +80 bytes static), and a check that every CONFIG label and note
    fits, at compile time where a table is constexpr and over the whole plugin
    registry at the host's start-up. It found three cut notes, all in tables
    only a target build compiles.
  - What the merge settled, worth keeping:
    - **"Is this caller local" is `localCaller(s)`, never `localAddr(s.ip)`.**
      A stream line's `ip` is its name. Lane C asked by address in three
      places and lane A had just made that wrong; no conflict marked two of
      them. `Bbs::staffHeld(s, now)` is the one test for the hold.
    - **A test lane has to be in ORDER_NAMES or no full run ever runs it.**
      The eight ham tests passed under `--only=ham` and were in no group a
      full run walks. Nothing warns.
    - **Component versions are pinned exactly in idf_component.yml**, not by a
      committed lock file, which names one chip target and would be rewritten
      at every switch of board. `^1.4.0` had moved mDNS from 1.13.1 to 1.16.1
      on a fresh checkout, and every lane read its 7 KB as its own growth.
      Diff the symbols before blaming a size on a change.
    - **`BBS_HAS_HAM` is 0 on the AI-Thinker ESP32-CAM**: no pins for a TNC,
      and the two account fields cost 324 bytes there (27 bytes of UserRec in
      twelve `Session::edit`s) out of about 2,000 left.
    - `line_local` unset is local only when a key starts the call: carrier
      detect and DTR mean a modem, and a modem is anybody with a phone.
    - **Review the seams, not only the lanes.** Every lane had passed its own
      review; a sixth, told to look only at where they meet, found eleven, and
      no conflict marker pointed at any of them. The two that mattered: one
      `reserved_` bitmask for two owners, where either could release the
      other's node, and "restart every plugin" on a core CONFIG save, written
      when no plugin's restart hung up a caller (`PF_KEEP` now).
    - **`fl_ &= FL_IAC` in Term meant "clear everything but IAC", and became
      wrong when a second lasting flag arrived** (radio). It is `FL_KEEP` now:
      name what survives, or the next flag is dropped at the first colour.
    - **`login()` in testclient returns False without printing a FAIL.** A test
      that `&=`s it reports FAILURES with nothing failed. Wrap it in a check.
    - Measure a full form redraw whenever an escape gets longer: painting the
      background cost 3 bytes a colour and took a 16-row form past
      `BBS_RX_ROOM`, which `Term::compact` brought back under.
  - **The build pass (4056dde, all 23 envs, no warnings).** CHANGELOG has the
    table. The floor is the ESP32-CAM: **1,848 bytes of static DRAM free**,
    and its image is 92% of the 1.5 MB slot (119,744 left). The Freenove, which
    does carry packet radio, has 3,016. The next core change that costs either
    a few hundred bytes needs somewhere to take them from first.
    It took five hours (6 to 29 minutes an env) where an earlier pass took 45
    minutes. Why was not looked into.
  - **1.3.0-dev.2: a bug-fixing round, thirteen lanes at once (2026-12-23).**
    CHANGELOG has what changed. What it taught:
    - **HQ's lag may be the access point, not the board** (circumstantial). HQ
      read -38 dBm while crawling and -75 to -78 after the reboot that cured
      it, and stayed there. A board nobody moved does not lose 37 dB by
      restarting: it more likely joined a different access point, because the
      station picks the strongest at join and never roams. Nothing in our code
      was found that accumulates. **The test:** the console logs `joined access
      point <bssid> on channel N`; compare it before and after a reboot that
      cures the lag.
    - Two real receive-buffer holes were closed on the way: every PSRAM board
      ran with no limit on out-of-order TCP buffers
      (`LWIP_TCP_OOSEQ_MAX_PBUFS`), and mDNS ran below the SSH task. **Delete
      the generated `sdkconfig.<env>` files after merging this**: board.h
      catches a stale first value and nothing catches a stale second.
    - **The KPC-3 Plus: the DB9 is the RADIO port.** The computer port is a DB25
      female, DCE. The later model is USB only, with no RS-232, so this board
      cannot use it. Users report that after days in KISS it hands packets over
      late until it is reset; the cures they give are an RTS/CTS loop and
      XFLOW OFF. HAM.md has the sources and what none of them says.
    - **Review the fixes, not only the features.** Two independent reviews of
      the merged fixes found two that lost data, both introduced that hour: an
      upload deleted when its sender hung up after the last block, and R by
      number rejecting a different file from the one shown.
    - **Mutating by pattern can break something else.** A proof run "failed on
      the old code" in all four checks because `sed` had changed two places.
      Read which checks fail, not only that some do.
    - **Parallel lanes share the scratchpad.** Five of them wrote `p1.py` or
      `fix.py`, and two ran each other's patch. Each lane gets a subfolder, and
      its brief says so.
    - A PDF read as page images killed one agent's context. Give an agent
      questions for WebFetch, or a page budget.
    - Sizes at dev.2 (aafa599, three boards): **ESP32-CAM 1,728 bytes of static
      DRAM free**, Freenove 2,904, 4.3B 74,080. The ESP32-CAM's image is 93% of
      its slot (109,168 left). All 23 have not been built since dev.1.
  - **Open from that round:** the system.cfg write is still one loop pass, and
    CAMERA SET makes the same call; the 357 ms backup-phase stall is probably
    the nightly backup (is it on at HQ?) and the 107 ms idle pass is not
    explained; `clk::dayKey` is 1 at every boot with no clock, so daily minutes
    never reset on a board power-cycled daily with no network; the portmap and
    announce reply parsers are not fuzzed yet.
  - **Held for Rob, not merged: `ph-nonet` (4b5700d).** With a serial or radio
    line on, the board waits 15 s for a network and then starts without one.
    Never run on hardware.
  - **For Rob, policy:** one address can hold all ten nodes before login (a key
    every 59 s), telnet account failures earn the address no strike, and
    nothing limits sign-ups per address. Proposed: 3 nodes not yet logged in
    per address, and a cap on the time before login.
  - **Open, and Rob's: the board does nothing at all without a network.**
    `bbsTask` waits for Wi-Fi or Ethernet before `Bbs::begin`, so a TNC or a
    terminal on a serial line is dead on a board with no router in range,
    which is exactly where a radio board might be. The listener does not need
    a network to bind, so the wait could end early when a stream line is on.
- **Ham radio as built (2026-12-22), superseding the chain below.** Rob has
  two RS-232 TNCs, so **the Pi is gone**: radio, TNC, MAX3232, UART1, and the
  board runs AX.25 2.0 itself over KISS (`kiss.*`, `ax25.*`, pure and unit
  tested). Several callsigns share one TNC; ham lines (0 to 4) are nodes 10
  down. The TNC's own command mode is the fallback if KISS misbehaves on a
  real one, and is not built. Lessons:
  - **A frame's length is fixed when it is first cut**, so a resend of an N(S)
    carries the same bytes; output gathered since must wait for the next one.
  - **Each passphrase question is a lockout strike when it is asked**, and a
    right answer clears it. Counting the answer let a caller hang up on a
    question they could not answer and be asked another five letters free.
  - AX.25 has no authentication: a spoofed SABM resets a logged-in link and
    joins its session. Hence no staff, PASSWORD or PROFILE over radio.
  - `tools/fake_tnc.py` enforces the spec on every frame the board sends.
    There was no second opinion: no AX.25 in WSL's kernel, no Direwolf here.
    The first real proof is Rob's bench.
- **Ham radio, the settled design (Rob, 2026-09-29), for 1.3.0.** The login,
  the guests and the limits stand; the chain is superseded above.
  - **The chain:** radio -> Digirig -> OPi (Direwolf, linbpq and a thin gateway service) -> an ESP32 docking radio on USB -> ESP-NOW -> the board.
  - **One account database, the board's. Accounts are created only over telnet or SSH.**
    - An account with a callsign sets an RF passphrase in PROFILE, shown only for ham accounts and stored readable: it crosses the air in plain text, and the challenge needs single characters.
    - RF login is BPQ-style: the board asks for 5 random character positions and the caller answers with those characters.
    - Other callsigns are guests (read, chat, WHO): the ham port is the demo and the QSO.
    - No main password ever goes over the air. No staff over RF.
  - **RF mode:** ASCII only, no transfers, short pages.
  - **Ham lines** run 0-3, default 0, reserved from the 10.
  - **New core work:** inbound caller sessions over the link, the challenge and guest exchange, RF mode, CONFIG hamradio. About 50 B static and 4-5 KB flash. LINK.md reserves the numbers in 1.2.0.
  - **Examples use `N0CALL`,** never Rob's callsign.
  - The site marks it "planned, a while off".
- **Reaching a board without forwarding a port: under study, 2026-10-05**
  (Rob: "since we have the directory, what about instead of opening ports,
  the bbs could reach out and broker the conversation"). Port forwarding is
  the biggest barrier to running a board and anyone behind carrier-grade NAT
  cannot do it at all, so this would widen who can run a BBS more than any
  feature on the roadmap. The study is
  `internal/study-broker-sat-2026-10-05.md`. Rob's decisions, settled before
  it was commissioned so the design is built to them rather than around
  them:
  - **The middle carries SSH only, so it carries ciphertext only.** A
    brokered telnet session would be readable by whoever runs the broker,
    which is exactly the fTelnet trust problem Rob already rejected in the
    browser-terminal entry below.
  - **S3-only is accepted, and the two tests are distributed and privacy
    forward** (Rob, 2026-10-05, settling the objection that SSH-only leaves
    the $15 board out: "these are more S3 features for all of this since SSH
    can't do the base ESP32 I dont really care the approach as long as its
    distributed and freedom/privacy forward"). So this joins displays and
    SSH on the S3-only list, the base ESP32 keeps telnet and a forwarded
    port as now, and the design is **not** to be watered down to reach it.
    Rank the candidates by Rob's two words and nothing else: distributed
    means no component anyone depends on and none only Rob can run, the same
    test the directory's README applies to itself; privacy forward means a
    sysop never has to trust somebody they did not choose.
  - **Peer to peer in preference to a broker, and a broker that is nobody's
    in particular** (Rob: "id prefer it to be even peer to peer. With a
    broker satellite that could be anywhere in the wild"). The same test the
    directory's own README applies to itself: a broker nobody can replace
    would contradict the point.
  - **The constraint to hold in mind before designing around it:** two home
    networks cannot simply connect. A direct path between a caller behind
    one router and a board behind another needs hole punching, which is
    reliable over UDP and poor over TCP, and SSH is TCP. So the expectation
    is a ladder (a forwarded port or public address first, then a direct
    attempt, then a broker) in which the broker relays more often than not.
    That still removes the port-forwarding barrier, which is the actual
    goal; whether genuine peer to peer is reachable on this hardware is an
    open question the study answers with figures.
  - **`.onion` is in scope and may beat the broker** (Rob, 2026-10-05: "any
    way to do this with .onion or another privacy and freedom forward
    method?"). It is architecturally the right shape: an onion service dials
    out to introduction points, so there is no inbound port by construction
    rather than by anyone's promise. Expectation, to be confirmed or
    corrected by the study: Tor on the chip is out of reach (the directory
    consensus is megabytes, plus TLS per relay and three-hop circuits,
    against 180 KB of DRAM on the WROOM), and the composition that works is
    the board reaching a sat that fronts the onion service with SSH end to
    end, so the onion layer hides where and the SSH layer hides what and the
    sat operator can read neither. The likely failure is usability, not
    engineering: if reaching a `.onion` is harder for a caller than
    forwarding a port is for a sysop, it solves nothing for the people who
    cannot forward one. WireGuard is the other candidate worth measuring,
    being small enough for this hardware. **Keep the three properties apart
    in any argument about this:** confidentiality, anonymity and
    reachability are different things, and a broker carrying SSH gives the
    first and third and none of the second.
  - **The microcontroller must be able to do it with no website** (Rob,
    2026-10-05, and this is the binding constraint on the whole design: "Id
    prefer it something the microcontrollers can do without a website"). It
    rules out any board-side design needing HTTP, TLS, WebSocket or a
    browser, and points at the board dialling out over its own small
    protocol, which announce already does (a 1.4 KB POST, non-blocking, from
    `tick()`, DNS on the runner). Two consumers want different things and the
    design keeps them apart: a caller with a real SSH client wants a TCP
    rendezvous, while a browser needs WebSocket, and the browser case is
    already the relay in `internal/plan-web-ssh-2026-10-04.md`, not this.
  - **The directory may be the broker, for boards listed in it** (Rob,
    2026-10-05: "The directory server is fine to be a broker for sites listed
    in the directory"). That settles the objection this entry was carrying,
    that the droplet would become load-bearing for other people's boards. It
    still has to stay replaceable, and what a hostile user could make it
    carry is still a question the study answers.
  - **`.onion` is an example, not a requirement** (Rob, 2026-10-05: "it
    doesnt have to be .onion but I thought it made sense to use a framework
    that exists already"). The instinct to honour is reusing an implemented
    protocol rather than inventing one; the ranking test stays "can a
    microcontroller do it".
  - **A `.onion` directory is nearly free and a `.onion` board is not, and
    that asymmetry is the finding** (Rob, 2026-10-05: "Id like directory
    though to be freedom forward should someone want a .onion directory.
    Maybe we can create a fully private .onion host of directory too?"). The
    directory is a Python stdlib server on Linux, so Tor fronts it as a
    hidden service from `torrc` with, as far as anyone has checked, no change
    to `server.py`; the board is 180 KB of DRAM and cannot run a Tor client
    at all. **So it splits by who is using it: boards announce over
    clearnet, people read over `.onion`.** A board cannot POST to a hidden
    service, so an onion-only directory could never take a heartbeat, and the
    onion face is a read face for humans. That is the right half anyway,
    because browsing a directory is what reveals your interests, while a
    listed board has published its own address by choice.
    **The real work is likely not the Tor config but what Tor does to the
    per-address rules:** `group_of()`, `DIRECTORY_PER_ADDRESS` and the rate
    limits all key on the source address, and every request through a hidden
    service arrives from 127.0.0.1, so they collapse onto one group.
    `DIRECTORY_TRUSTED_PROXIES` cannot save it either: Tor supplies no client
    address to forward. Being studied with the rest.
  - **The study is in: `internal/study-broker-sat-2026-10-05.md`** (1,655
    lines, written 2026-10-05; it committed onto the `ssh-lines` branch
    because that lane had the shared checkout, and reaches main with that
    merge). What it settled:
    - **Peer to peer is unavailable, not unreliable, and the reason is not
      NAT statistics.** Hole punching needs code at BOTH ends and the far
      end is PuTTY, OpenSSH, SyncTERM or a machine on a serial line; the
      mapping must be made by the host behind the far NAT, so the board
      cannot do it for anyone. **Build no hole punching, ever.** For
      reference, even with cooperating clients the best measurement (DCUtR
      in IPFS, 6.25M attempts) is about 50% end to end, TCP and QUIC alike.
    - **"Without a website" is already satisfied:** the rendezvous is three
      optional headers on the announce reply the board already sends, and
      the existing announce token is already the credential, so there is no
      new pairing, no TLS, no WebSocket and no new stack. `LINK.md` already
      reserves family 3 CALLIN and peer kind 3 `gateway`; the broker is
      that with TCP instead of ESP-NOW.
    - **The name is `repeater`**: a ham term, ASCII, unused anywhere in
      `src/`, `tools/` or `host/`, and it carries the right expectations for
      free, since repeaters are plural, nobody owns "the" repeater, and
      every ham knows the operator hears what you transmit. Not a sat (a
      caller comes *through* it, not into it) and "relay" is taken.
    - **An ESP32 cannot be a repeater**: it needs a public address, holds
      eleven sockets a board and must be up more than the boards it serves.
      It does not contradict the core value, because it moves ciphertext
      and makes no BBS decision.
    - **Tor costs 260-720 ms of circuit latency** (OnionPerf medians)
      against the bench's 4 ms p50 keystroke echo, so `.onion` is a mode a
      sysop chooses rather than the answer.
    - **The defect in the naive onion face, which would have shipped:** a
      single process serving both faces **redirects a Tor Browser to the
      clearnet `.com`** on `/install`, `/static/` and `/pix/`, because the
      absolute URLs and `HOME_URL` 301s are frozen at import. The fix is a
      second systemd unit with its own `DIRECTORY_PORT`, `DIRECTORY_URL` and
      an empty `HOME_URL`: config, not code. The per-address collapse is a
      four-line guard (`DIRECTORY_READ_ONLY=1`: refuse `/announce`, omit
      `X-Seen-Address`, skip `settle()` on reads), because the onion face
      need not serve announce at all. One database, two processes, already
      WAL.
    - **Confirmed: boards announce over clearnet, people read over
      `.onion`.** It hides readers, not boards, and the site copy must say
      so because the natural assumption is the opposite. The two compose: a
      board whose listed host is itself an onion is on neither face.
    - **Host-key trust on first use is the one real hole**, a broker being
      exactly placed to impersonate a board to a first-time caller. Fix:
      `host_key_sha256` in `PROTOCOL.md`, sent by announce, shown on the
      listing, after which the directory is trusted for exactly one thing.
      Rob brokering on his own directory makes both parties the same party,
      which argues for a third-party broker or an out-of-band fingerprint.
      **No staff over a broker**, the same rule as no staff over RF.
    - **IPv6 crossed 50% at Google on 2026-03-28, and a global address is
      still not inbound reachability**: RFC 7084 and 6092 make residential
      CPE default-deny, so it is the same router menu minus the NAT. Costs
      1,888 bytes, off since 1.1.1.
    - **Nobody has published how often UPnP is enabled.** Instrumenting it
      would make this project the owner of a figure that does not exist.
    - **Tor on the chip is refused as a responsibility decision, not a size
      one**: Minitor exists (GPL-2.0, last pushed 2023, a forked wolfSSL,
      about 300 s to fetch a consensus), and shipping anonymity on that is
      not a thing to do on somebody's say-so.
  - **Rob's decisions on the study, 2026-10-05:**
    - **Both protocols proven on a real router (Agentville, 2026-10-06), and
  the bench answered three things no host test could.**
  - **NAT-PMP, then UPnP, both granted a mapping on Rob's MikroTik.** The
    first reading said "answers neither", which was **a configuration gap,
    not an absence**: RouterOS had NAT-PMP enabled with no interfaces
    declared, so it listened on nothing. With WAN as external and bridge1
    as internal it granted on the first ask. **Never conclude a vendor
    lacks a protocol from one unconfigured box.** RouterOS has NAT-PMP
    (since 7.13) and UPnP, and not PCP.
  - **A router can advertise a protocol in its menu and answer on no
    interface, which the board cannot tell from absence.** That is now the
    third limb of `Why::NoAnswer` ("off, not set up, or does not have it",
    47 of the 52 columns) with `whatToDo` naming the trap, because the old
    wording was accurate and pointed at the wrong remedy.
  - **The carrier verdict is confirmed against real data, three ways.**
    NAT-PMP, UPnP and the directory's `X-Seen-Address` independently
    returned the same public address, and the board printed "on the
    internet" rather than the carrier red. Two unrelated paths agreeing is
    the premise the whole test rests on; had Rob been behind CGNAT this is
    exactly where they would have diverged. **And its limit is
    structural:** a silent router yields no address, so `Why::NoAnswer`
    arrives before `Why::Carrier` can be reached.
  - **The hardest part of the UPnP path was right first time:** the
    MikroTik serves UPnP on **port 2828**, not 1900 or 5000, so the board
    had to parse the SSDP `LOCATION`, fetch the description and extract a
    non-default control port, then pick `WANIPConnection` over PPP. All
    correct on the first run.
  - **That router refuses a leased mapping (IGD 725) and only grants
    permanent ones**, so `Status::permanent` / `F_PERM` is the path it
    takes every time rather than a rare branch. **The documented hole is
    therefore live on ordinary kit: a permanent mapping is not given back
    when a board is simply unplugged**, because SHUTDOWN leaves it running
    and nothing runs when the power goes. The wording "off gives it back"
    earns its place.
  - **Rule no. 1: clean, measured both ways.** 16 asks against a silent
    router and 8 against one that answers each produced **zero** slow
    passes, and UPnP's 7.5 s of discovery, description fetch and two SOAP
    calls produced none either. The CONFIG save is what costs: **~240 ms,
    now pinned three times** (239,070 / 244,713 / 245,455 us), named by the
    console as `node 0 CONFIG` with 24 opens and ~90 ms inside them. It
    belongs to the known LittleFS `system.cfg` class with CAMERA SET's
    118 ms and the Freenove's 414 ms, not to this feature.
  - **The method that made those readings conclusive, and it is the
    generalisable part: take both readings inside ONE session.** This board
    pays a fixed per-login cost for its free-space measurement (it names it
    `Longest job 1,065 ms, space`). A comparison spanning sessions silently
    includes it: the first one saw the slow-pass count creep 1 to 3 and
    read as evidence against port mapping, when it was logins. **Where a
    fixed cost is paid once per session, a measurement spanning sessions
    cannot separate it from the thing under test, however many samples it
    has.** More readings do not fix it; moving both inside one session
    does. It turned a wrong answer into a right one twice in a day.
  - Owed: `cfg_walk_to` needs `b"router to forward"` for that row, because
    at 80 columns the status line shows the long help and the 40-column
    note text does not match.
- **Port mapping goes ahead of the broker, and it is BUILT**
      (1.2.2-portmap.2, the entry below): no component in the middle at all,
      and **the only item on the list that helps the base ESP32**, which is
      why it outranks a broker on both of his words. It does nothing under
      CGNAT and that is accepted; what it does do, which was not the reason
      for building it, is TELL a sysop they are behind one.
    - **"Fully private .onion directory" means both, eventually**: the
      private face on the same list falls out of the read face for free, and
      an invitation-only instance with its own database (v3 client auth,
      invisible except to an invited circle) is its own later item once the
      first is working.
    - **Nothing starts until the AP gateway study lands**, the onion read
      face included, so the two plans can be read side by side.
  - **Open, and Rob's:** whether onion-only-and-unlisted is a supported
    firmware mode; whether 260-720 ms of echo is acceptable and said on the
    listing; and whether SyncTERM speaks SOCKS, which the study could not
    establish either way and which one download settles.
- **A full ban table lifted a live ban, fixed in 1.2.2-dev.2 on `ssh-lines`**
  (found 2026-10-05 by another lane costing a rate-limit table and trying to
  reuse `BanList`; Rob's go to fold it into the SSH lane rather than spend a
  build cycle on it). `BanList::slotFor` looked for an empty slot, then for
  the stalest entry with no ban, and **fell back to `&slots_[0]`**, so with
  all eight slots carrying RUNNING bans a ninth address earning one reset
  slot 0 and silently unbanned it. Three wrong passwords each from nine
  addresses inside one fifteen-minute window, 27 in all, on a board whose
  address is published in the directory: ordinary abuse, not a contrivance.
  - **It is the "guard bounding the wrong quantity" shape, and the direction
    is what made it a hotfix rather than a queue item: it failed OPEN on
    authority**, where everything else in that file fails shut. The table
    refuses now. The ninth ban is not recorded, the caller is dropped as they
    were anyway, and eight real bans keep standing rather than one being
    traded for a ninth. Raising `BBS_BAN_SLOTS` would have made it rarer
    without closing it, which is why it was not the fix.
  - `aheadTake` (the login's held sysop answer) is refused in the same case,
    which is the shut direction: an allowance that cannot be counted is one
    that could be repeated for ever.
  - **A sysop can see it**: `BANS` reads `Bans - table full` in its title, in
    the title rather than a row of its own so no row index moves and the
    paged list's arithmetic is untouched. The console says it at most once a
    ban window, not once an attempt (the 1.1.2 lesson that a refusal logged
    every pass is its own lag).
  - **Two smaller things in the same function, both the project's own rules
    applied rather than new behaviour**: an expired ban is reclaimed when a
    new address needs a slot, since `banned()` only cleared one when that
    same address was asked about again and a table of dead bans would
    otherwise read as full; and "the stalest entry" is picked by
    `plat::since` rather than by comparing two raw `firstFail` stamps, which
    chose the wrong entry across the clock's wrap.
  - `host/test_bans.cpp`, 25 checks, **and the key ones were run against the
    parent first and fail there**, because this project has shipped tests
    that agreed with the bug. Two of the five new ones PASS on the parent and
    are coverage rather than catches, and the file says so: claiming a catch
    for a check that would have passed anyway is the same dishonesty in the
    other direction.
  - **The review of it found one more of the same family next door, fixed in
    1.2.2-dev.3: a ban nobody came back for came back by itself after 24.86
    days.** `until` is a deadline read as `(int32_t)(now - until) < 0`, sound
    only while an expired one is retired to 0, and `banned()` retired only
    the slot whose address it was asked about. A banned address that never
    reconnected left its entry for ever; at 24.86 days of uptime the
    comparison went negative again and that address was refused at the door
    for another 24.86 days, with BANS showing it 35,791 minutes left. The
    plausible victim is the sysop's own address after three fat-fingered
    BYEs a month earlier. `banned()` sweeps every slot now, on every accepted
    connection, which is the only clock on that table guaranteed to run.
    **It narrows the hole and does not close it:** a board that accepts no
    connection for 24.86 days still sees it, and the real fix is to store
    when a ban STARTED and ask plat::since, which moves Entry's layout and
    BANS's minutes-left sum. Queued, not done in a hotfix.
    **The general rule, third time of asking: a deadline compared as a signed
    difference needs a retiring clock that is guaranteed to run, and "some
    other code path clears it" is not one.** The 1.2.0 load line had the same
    shape and the same 24.86-day fuse.
  - Also from that review: one reading of "is this ban live" where four
    places asked separately; `slotFor` retires an expired ban before it
    matches the address, so nothing depends on call order; and an address of
    0 is no longer matched as an existing entry, which matters because the
    branch next door is designing caller lines with no address.
  - **SETTLED, and it is a 1.2.2 item: the staff password gets a counter
    that cannot be exhausted** (Rob, 2026-10-06, choosing it over three
    cheaper options). `BanList::fail` returns false when the table is full,
    and that table is **the only thing counting wrong staff passwords**,
    because a wrong `BYE <password>` is otherwise a plain logoff that counts
    nothing else. So filling all eight slots with live bans switches the
    counting off for everybody else: **eight addresses an attacker controls
    earn bans at three wrong logins each, and a ninth then guesses the sysop
    password with nothing counting**, one try per connection, on any board
    in the directory. The keys to the board, at whatever rate the attacker
    can open connections.
    - **Not a regression** (the parent let them lift a live ban, which is
      worse) and not a merge blocker, which is why it is a 1.2.2 item rather
      than a hotfix. Found by the SSH lane's test agent reading the code,
      not by a test.
    - **It is the premise of a rule already in this file.** "No staff
      elevation from the web, at all" is justified here by the staff
      password's only rate limit being three wrong in fifteen minutes. That
      premise was not holding for *any* caller, so the fix is owed
      regardless of browser SSH, which is not built.
    - **Rejected, with reasons, so they are not re-proposed:** `return true`
      from `fail()` (the candidate `guard.h` recorded) hangs the call up but
      **restores no counting**, so the guess rate is unchanged and two log
      lines would say "banned" about a ban never recorded; more
      `BBS_BAN_SLOTS` makes it costlier without closing it and spends static
      DRAM on the ESP32-CAM floor; refusing staff elevation while the table
      is full fails shut in the right direction but lets an attacker lock
      the sysop out of elevating remotely by filling it.
    - **The design question it raises, and whoever builds it must answer it:
      a counter that cannot be exhausted has to say what happens when IT
      fills.** A per-address table has the same hole one level up. The shape
      proposed is per-address counting for the ordinary case, falling back
      to one **global** counter when the per-address table is full, so the
      rate stays bounded with no table to exhaust; local addresses exempt,
      the project's own idiom. The global fallback is a deliberate trade:
      an attacker can slow the sysop's own remote elevation, but cannot
      remove the limit. Have the code review challenge that before it is
      built rather than after.
- **Ten SSH lines, and a setting that lowers it: built on `ssh-lines`
  (1.2.2-dev.1, 2026-10-05), code-reviewed, not tested.** Rob: "we can also
  do a full 10 lines ssh right?", then, told eight was a judgement rather
  than a memory limit, "I think if we dont have a memory limit we do 10 or
  make it configurable for memory purposes." So both: ten as every S3's
  ceiling, and `ssh_lines` to lower it.
  - `BBS_SSH_MAX` is 10 in all seven S3 profiles, each with its own
    arithmetic in its comment. It caps how many of the ten caller lines may
    be SSH, not a separate pool, so the socket budget does not move: a
    caller is one node and one socket whichever door they came in by.
  - **Memory was never the limit, and the code already proved it.**
    `sshd::cap()` works the live ceiling out at every connect from
    `plat::extFreeBytes()` less `BBS_SSH_PSRAM_KEEP`, over
    `BBS_SSH_PSRAM_EACH`, so raising the constant cannot run a board out of
    memory: the only thing it can do is have a connection refused later.
    Ten at 48 KB plus the 128 KB kept back is 608 KB, against the 1.71 MB
    the Makerfabs (2 MB quad, the smallest SSH board) measured free with its
    300 KB framebuffer up. That self-limiting cap is why this was two lines
    of arithmetic rather than a measurement campaign.
  - **`ssh_lines`, CONFIG network's new last row** ("SSH lines at once",
    `SSH lines` at 40). 1 to `BBS_SSH_MAX`, and **0 is the board's figure,
    never "SSH off"**: `ssh_port` above it already uses 0 for off, and one
    page may not have two meanings for 0. The range's top comes from
    `BBS_SSH_MAX` itself in `kNumKeys`, not a literal beside the table,
    because a count written next to a table instead of derived from it has
    shipped here three times.
  - **A file asking for more than the board takes loses that line, not the
    file**, and this is the find of the lane, caught by reading rather than
    by a test. `ssh_lines` is the first setting whose range is a property of
    the BOARD rather than of the format, so the same system.cfg can be in
    range on one board and out of range on another: a backup from a ten-line
    board restored onto a profile built for fewer. `reload()` returns false
    on any problem at all and `check()` refuses a restore the same way, so a
    plain `number()` refusal would have thrown away the network, the
    passwords and every plugin section over one number whose safe meaning is
    "as many as you can take". It is clamped and logged for a file
    (`!c.bare`) and still refused in CONFIG (`c.bare`), which is exactly the
    shape of 1.1.2's ssh_port clash and 1.0.2's dropped-not-refused rule.
    **The general rule, now that there is a second instance: a range that
    depends on the board may never be a reason to refuse a whole file.**
  - **Live, and the existing sessions stay.** `sshd::boardCap()` reads the
    setting on the loop at each connect; the SSH task always walks all
    `BBS_SSH_MAX` slots, so a lowered figure never abandons a link that is
    open. There is nothing honest to do with a session above the new
    number, and cutting a caller off to make a figure true is a worse
    answer than letting it come true as they leave. configSave's verdict
    says `Saved and live`, beside `cgnat_local`, the only other live row on
    that page.
  - **`cap()` is now floored at `inUse()` from below.** Without it a sysop
    who lowers the figure under the callers already on makes HARDWARE read
    "6 of 4", which reads as an arithmetic fault rather than a limit coming
    true; "6 of 6" with the note "most 4" is the same thing it has always
    meant when PSRAM is short, and claim() refuses on `inUse() >= cap()`
    either way.
  - **The real risk was the one shared SSH task, not the memory**, and it
    needed one change. One task on core 0 at priority 2 serves every link,
    and the original review had already found it able to spin and starve
    IDLE0 into the 30 s watchdog, fixed with `g_blocked`, a streak cap and a
    10 ms pause after a 50 ms pass. The streak cap was 16 busy passes with
    no wait, and **a pass walks every link**, so what the guard actually
    bounds is passes, while what matters is the work between two waits. At
    ten links that was a quarter more. `kStreak` is `128 / BBS_SSH_MAX`
    now (16 at eight, 12 at ten), which keeps passes x links constant and
    makes the guard mean the same thing at any future figure. The other two
    guards are about one link's work and did not move. `BBS_SSH_STACK`
    stays 16 KB: `taskMain` services one link at a time, so ten links add
    passes, not depth.
  - **And the code review found the half of that argument I had missed, which
    is the better lesson: `kStreak` bounds PASSES, and the cost that scales
    sits INSIDE a pass.** `handshake()` is one `wolfSSH_accept()`, the only
    long call the task makes, and nothing limited how many links took one in
    a single pass; ten key exchanges at once (kPerPeer is 2, so five
    addresses with ten free nodes) is seconds of core 0 with IDLE0 never
    scheduled, and the 10 ms pause for a pass over 50 ms answers a 5 s pass
    with 10 ms. So a pass now gives up at `kPassMs` (200 ms), which makes its
    worst case constant in BBS_SSH_MAX, and a `more` flag brings the next
    pass at once so a skipped handshake does not wait out the 250 ms idle
    timeout for bytes wolfSSH already has. **Keeping a guard's units constant
    is not the same as keeping the quantity it guards constant**, and a
    review caught the difference where the arithmetic I had done did not: no
    host test could, since the host has neither IDLE0 nor the watchdog.
  - **The pathological socket peak moved by two and the steady state did
    not.** `sshd::lingering()` is the one term nothing bounds: a caller who
    hangs up with output unsent leaves the task holding their socket for up
    to ten seconds while their node is already free, so ten of those plus ten
    new callers in that window is 24 of lwIP's 16, where eight links made it
    22. busyFits counts them and gives the busy line up first; past that the
    consequence is the documented one, a failed announce round or a dropped
    backup-window client, never a caller already on. config.h's budget
    comment carries the arithmetic now, which it did not before for any
    figure.
  - Owed to the bench, with the lines full: internal heap free and its low
    on each board (lwIP's per-socket buffers are internal and are what
    bites before PSRAM), the SSH task's own `ssh: task stack least free`
    line, and SYS's loop figures while ten links are busy.
- **1.2.2: the board asks the router to forward its own port. BUILT
  (1.2.2-portmap.2, 2026-10-05), code-reviewed three times and host-tested
  on Rob's go.** Phase C
  of internal/study-broker-sat-2026-10-05.md. `src/core/portmap.*`,
  `port_map` on CONFIG network (off as shipped, live), a read-only "What the
  router did" row under it, `PORTMAP` and `PORTMAP NOW`, and a `Port map`
  line on SYS. CHANGELOG 1.2.2-portmap.2 has what a sysop sees. What it
  settled:
  - **PCP (RFC 6887) and NAT-PMP (RFC 6886) are built; UPnP IGD is priced
    and not.** The arithmetic, since "priced, not skipped" is worthless
    without it: a minimal client is SSDP multicast discovery, an HTTP GET of
    a device description XML whose size the router chooses (a few KB to over
    ten), and a SOAP POST to a control URL found inside it, about 330 lines,
    **6 to 10 KB of flash** and **500 to 700 bytes of static DRAM** (the
    LOCATION and control URLs plus a tag buffer and the parse state, none of
    which can be a stack local because the parse spans ticks). Against the
    measured budget both fit: the WROOM image is at 81% of its 1.5 MB slot
    and the ESP32-CAM, the DRAM floor, has **2,544 bytes free after this
    change** (178,192 of 180,736; port mapping itself cost it 96).
    **So the reason to stop is not size, and saying it was would have been
    a lie.** It is that UPnP is three stacked protocols with real vendor
    divergence, that is where the days go, and there is no router here to
    shake it out against. miniupnpc is BSD-3-Clause (checked, not recalled),
    so it would combine cleanly with GPLv3 if vendoring ever beats writing
    it. The shape is ready: `Proto` gains a value and the probe tries it
    third. **Rob's decision, 2026-10-05: not now, and he took that reason
    rather than a size excuse.** NAT-PMP and PCP cover the Apple-lineage
    gear and a good deal of consumer kit; it is revisited when there is a
    real router to shake it out against.
  - **The version byte is the whole protocol negotiation.** Both share UDP
    5351, and RFC 6887 section 9 says a reply carrying version 0 "means this
    is a NAT-PMP server". Many NAT-PMP-only gateways just drop a version
    they do not know rather than saying so, so a PCP probe that gets nothing
    falls through to NAT-PMP anyway.
  - **Not a runner job, and the study's own instruction to put it there
    would have been the Rule no. 1 regression.** Neither protocol has a
    blocking call: the gateway is a register read and the exchange is a
    non-blocking sendto and recvfrom from the loop's tail, which is how
    announce drives its POST. The runner is serial, so a job sitting on a
    1.75 s UDP timeout would hold a caller's FILES page behind it. The
    general rule, worth having in one line: **the runner is for calls that
    BLOCK, not for work that takes a while.** announce's DNS went there
    because getaddrinfo blocks.
  - **An RFC's retransmission schedule is written for a client that must
    eventually succeed, not for a probe that must decide.** RFC 6886's nine
    tries are over two minutes; a gateway on the same subnet answers in
    under a millisecond, so this is three tries at 250/500/1000 ms and then
    "absent", with the question asked again an hour later in case somebody
    has just been into the router menu.
  - **The external address is worth more than the mapping**, and that was
    not the reason for building it. Both protocols hand the router's own
    outside address back, so a board can say "mapped, and that address is
    your carrier's" for one UDP packet. **Nothing else on the reachability
    ladder detects CGNAT at all**, and PCP's ADDRESS_MISMATCH spots a second
    router inside the house the same way.
  - **One socket, about two seconds an hour.** 16 is the lwIP cap on every
    chip in IDF 5.3.1 and the board already oversubscribes it, so the socket
    is opened per exchange and closed at its end. `BBS_SOCK_RESERVE` stays
    3, and the comment there says the honest version: portmap can starve
    announce or the backup window, and one retried heartbeat is cheaper than
    taking the busy line off a full board.
  - **A reply is believed only from the gateway's address**, and in PCP only
    with the nonce and internal port that were asked for (RFC 6887 section
    8.3 requires the nonce check). What gets through without them is a false
    outside address and, through announce, a wrong port published to the
    directory, which sends every caller to a closed port.
  - **A mapping is a lease and a router forgets.** 7200 s asked for, renewed
    at half of what was granted (both RFCs' rule), and a gateway whose epoch
    has gone backwards against the board's own has lost its state and is
    asked again at once. The forgiving rule (RFC 6886's 7/8, not PCP's
    15/16) for both: a real reboot trips either by a mile and a coarse
    gateway clock trips the tight one for nothing. **That accepted false
    positive is also why the PCP nonce is KEPT across a drop**: there the
    old mapping is still live, so a fresh nonce for the same port would ask
    for a second one and eat the quota.
  - **The board's own address, or the router itself, changing kills the
    mapping**, because the router now forwards to somebody else's lease. A
    DHCP lease that moves is the quiet way a working board goes dark, so
    that check runs at least once a minute even while a mapping is held.
  - **announce publishes the port the mapping got**, when "Outside port" is
    blank: a router that already had 6400 taken grants another number, and
    then the listening port is the one number certainly wrong. The external
    ADDRESS deliberately does NOT feed announce's `host`, which is a DNS
    name a sysop types and for which `X-Seen-Address` is already the better
    source; the address's job is the CGNAT verdict, which is a thing to tell
    the sysop and not the directory.
  - **The backup window's port is never mapped**: local only on purpose,
    and its download carries the Wi-Fi password.
  - **It says "mapped", never "reachable", with an "as of".** The study's
    rule, and the same honesty as the kept free-space figures. The outside
    probe stays the broker's to close.
  - **What the two code-review passes taught, both worth keeping.** The
    first found that the NAT-PMP outside address was asked for BELOW the
    "nothing due" branch, so a board with one mapping (every WROOM) reported
    "mapped by your router" with the carrier test never run, while a board
    with two self-corrected by accident: **the base board got the broken
    path and the premium board the working one, which is the reverse of the
    intent, and no test would have told them apart.** The second found that
    my fix for a narrow window (a mapping granted after the setting went
    off) had made the re-arm test the same test as the exhaustion test, so a
    board with `port_map` switched off and a deaf router fired three packets
    every 1.75 s for ever, silently. **A fix armed from state where the old
    one was armed from an edge needs its own termination argument**, and a
    flag set on an ATTEMPT rather than on an ANSWER turns a storm into a
    never (the same fix, the other way: `g_extAsked` set before the send
    meant one lost datagram restored the first bug permanently).
  - **The measured availability figure: NOT sent (Rob, 2026-10-05, no).**
    The board goes on recording which protocol answered, because that is
    what `PORTMAP` shows a sysop and it costs nothing, and **no announce
    field is added**. If he ever wants the figure it is about a day: the
    smallest honest shape is
    one optional string, `port_map` = `pcp` | `natpmp` | `none`, only while
    the setting is on, carrying no address and nothing identifying, with the
    directory publishing only the aggregate. About 18 bytes against
    kBodyMax 1368, and an oversized payload is refused rather than
    truncated, so the headroom is checked on the ESP32-CAM before it goes
    in. After a few hundred boards this project would own a number that
    does not exist anywhere.
  - **`tools/fake_router.py`** is a stand-in router written from the RFCs
    and sharing nothing with the firmware (the lrzsz rule), with `--proto`
    separate from `--fault` because the interesting cases are combinations
    and a single switch made "NAT-PMP plus a carrier address", where the
    first HIGH lived, inexpressible. `BBS_HOST_GATEWAY=127.0.0.1:<port>`
    points the host build at it, and unset means no default route and
    nothing sent, so no lane can spray UDP at a real router.
  - **Eighteen tests, `--only=portmap`, 96 checks, run on Rob's go
    (2026-10-05) and green.** Each runs its own router and its own copy of
    the board. **Two are proved against the bug they exist for**, which is
    the discipline this project has repeatedly shipped without, and both
    took arranging:
    - **the carrier verdict is tested over NAT-PMP, not PCP.** PCP's reply
      carries the outside address for free, so the same assertion passes on
      the broken code there: on one build with the first HIGH put back,
      `test_portmap_pcp` PASSED and `test_portmap_carrier` failed six
      checks. **A test of a protocol-specific bug has to be written in the
      protocol that has it**, and which one that is was not obvious from
      the symptom.
    - **the give-back needed a router that goes deaf while still counting**
      (`--fault godeaf`). The first version used a healthy router, where
      the delete succeeds and the loop never manifests, so it passed on the
      bug. Killing the router process cannot stand in for it either: a dead
      process logs nothing, the count stops either way, and the check
      passes on the bug a second time. **"Nothing happened" and "nothing
      could be observed" look identical from a test, and only the oracle
      can tell them apart.**
  - **The run found three bugs that three code-review passes had not**, all
    of a shape a reviewer cannot see because all of them need the thing
    drawn:
    - **an 80-column CONFIG label was silently cut.** `Form::labelWidth` is
      20 at 80 columns and `drawField` pads AND CUTS to it, and "Ask router
      to forward" is 21, so it drew as "Ask router to forwar". It is "Have
      router forward" (19) now. This is the SECOND time a label has been
      cut by its column (the co-sysop rows lost their digit to the
      nine-character one), and **nothing checks a `CfgField`'s wide label
      against `labelWidth` at build time**. A `static_assert` over the
      tables, or one host test that walks every core page and compares each
      label's length with the column, would end the class; worth doing in
      the next build that touches CONFIG.
    - **the carrier verdict never reached the console on NAT-PMP**, which
      is the protocol it matters most on. There the mapping is granted
      before the address is known, so `granted()`'s own log line cannot
      carry the verdict, and the finding reached PORTMAP, SYS and CONFIG
      but not the one surface a sysop reads over the serial port. The
      general shape, and this project's third instance of it: **a fact
      assembled from two replies is announced by whichever one arrives
      last, and if only the first announces, the fact is silently
      half-reported.**
    - **four of the six new CONFIG notes overran their status line.**
      `Form::statusW` is 78 at 80 columns and 38 at 40 and the status line
      CUTS, exactly as `labelWidth` does. One of the four was caught by an
      existing test (announce's Outside note) and the other three only by
      measuring every string against the column that draws it. **The label
      and the notes went wrong in the same change for the same reason:
      nothing in the build measures either**, so a `static_assert` over the
      tables, or one host test that walks every core page and compares each
      label and note with its column, would end a class that has now cost
      three separate findings. Worth doing in the next build that touches
      CONFIG.
  - **A latent test fragility the new SYS row exposed, and the fix is
    shared.** `sys_silent` and `board_clock` matched `\nLabel +value` in
    `plain()`, which assumes a row always starts a line in the byte stream.
    It does not: the pager erases its `[More] Y/n/c` prompt and draws the
    NEXT row on that same line, so the first row after a page break arrives
    as `[More] Y/n/c Silent             off` and `\nSilent` cannot match.
    `plain()` strips escapes, so the erase is invisible to it. Which row is
    affected depends only on where the page break falls, so both helpers
    read correctly for a year and then failed the day a row was added above
    them, for a reason that had nothing to do with silent mode or the clock
    — nine failures in `test_config_silent` pointing at the wrong feature
    entirely. They go through one `sys_row` helper on `render_lines` now,
    which is what CLAUDE.md already said to use for anything about layout
    or erasing. **Any future SYS row would have tripped this.**
  - **And the diagnosis was nearly reported wrong, which is the more
    useful lesson.** The first experiment made the new row `return false`
    to take it out, the test still failed, and that looked like proof the
    failure was pre-existing. It was not proof of anything: `rowSys`
    returning false ENDS the paged list, so SYS stopped at that row and
    every later row was missing for a quite different reason. Removing the
    row properly (and renumbering the rest back) made the test pass, which
    is the opposite conclusion. **An experiment that disables a thing has
    to disable only that thing**, and in a dispatcher where the return
    value is also control flow, "make it do nothing" and "take it out" are
    different edits.
  - **Sizes, off the ELF, against the branch point.** WROOM 165,792
    (+104, 14,944 free), **ESP32-CAM 178,192 (+96, 2,544 free, the floor)**,
    LCD-1.47 263,296 (+136, 78,464), ETH 266,640 (+120, 75,120). Images
    +8,912 / +9,216 / +9,232 / +9,216. **No per-session cost at all**, so
    the rule that every byte of a Session costs twelve does not apply here;
    the hundred bytes are the two-slot table (ports, leases, two 12-byte
    PCP nonces) and a dozen words of state.
  - **Two small ones left, both known and neither worth a rebuild on its
    own:** `PORTMAP NOW` spends its force on whichever of the two questions
    comes next, so on a NAT-PMP board with a held mapping it re-reads the
    outside address (which is the thing a sysop presses it for) and does not
    also refresh the mapping; and the loop's alternation means the first
    grant on NAT-PMP reads `GatewayBusy` for exactly one pass before the
    address arrives. Both are in the comments where they live.
- **UPnP IGD, the third protocol (1.2.2-portmap.3, 2026-10-06)**,
  code-reviewed and not tested. CHANGELOG has what a sysop sees. What is
  worth keeping:
  - **The bench reading that motivated it was a configuration gap, not a
    missing protocol, and the correction is the more useful half.** The
    first real router the feature ever met answered neither PCP nor
    NAT-PMP, sixteen asks over a session, and that is what put UPnP on the
    list. It was a MikroTik, and **RouterOS implements both NAT-PMP (7.13
    and later) and UPnP IGD**; Rob's screenshots showed NAT PMP Settings
    Enabled = ON with no interfaces declared, which is how RouterOS is told
    which side is outside, and with none it answers nothing. UPnP Settings
    was OFF. So: **never say a vendor lacks a protocol on the strength of
    one unconfigured box**, and the generalisable fact is that **a router
    can advertise a protocol in its own menu and answer on no interface,
    which the board cannot tell from absence.** That is now the third limb
    of Why::NoAnswer's words ("off, not set up, or does not have it") and a
    paragraph of whatToDo's sentence. The case for UPnP survives intact for
    a different reason than the one it was argued on: a router that wants an
    interface declared belongs to a sysop who could have forwarded the port
    by hand, and UPnP is what tends to be on out of the box.
  - **The carrier verdict is structurally unavailable on a silent router**,
    which is the strongest argument for covering a third protocol and is
    now written in portmap.h. The verdict needs an answer to read an
    address out of, so Why::NoAnswer arrives before Why::Carrier can be
    reached: not merely unknown, unobtainable.
  - **Our own, not miniupnpc, and neither the licence nor the size decided
    it.** BSD-3-Clause combines with GPLv3 and "less than 50KB code size"
    fits on every board. What ruled it out, read rather than recalled: its
    whole API is synchronous (`upnpDiscover` waits out its delay,
    `miniwget`'s `receivedata` is a 5,000 ms blocking read,
    `UPNP_AddPortMapping` is a blocking round trip), so adopting it means a
    task of its own for a feature that has none, since the runner is ruled
    out for being serial; and `getHTTPResponse` mallocs 2,048 bytes and
    reallocs to Content-Length, holding the **whole** description in one
    heap block, which on the ESP32-CAM is the "refused for memory" class
    this project has hit three times. Patching both out leaves a vendored
    50 KB tree whose control flow is unused, which is worse than ~400 lines.
    The general rule: **reuse a library for what we could not write, and
    the test of that is its control flow and its allocator, not its
    licence or its size.** wolfSSH and esp32-camera pass it; SSDP, one HTTP
    GET and three SOAP actions do not.
  - **An SSDP reply is a REDIRECT, and that is what breaks the guard the
    design was argued on.** portmap.h's safety case for searching
    `upnp:rootdevice` rather than the narrower InternetGatewayDevice was
    "only the gateway's answer is read, the same guard the UDP protocols
    use". It does not carry: a PCP or NAT-PMP reply contains no address the
    board then goes and contacts, where LOCATION is one, and UDP source
    addresses spoof. One datagram from anything on the LAN made the board
    fetch a stranger's description, take their control URL, believe their
    outside address, and **publish their port to the directory as the one
    callers should dial**. LOCATION's host is bounded to the gateway now.
    The lesson is the general one: **a guard that bounds who may TELL the
    board something does not bound what the board may be told to DO**, and
    the second needs its own bound.
  - **A captured URL that goes into a request line is injectable.** The
    control URL comes out of a document the network served and went
    straight into `POST %s HTTP/1.1\r\n`, so one CR LF in it was a second
    HTTP request of the description author's choosing, sent from the
    board's own trusted LAN address at whatever host it names. Anything but
    printable non-space bytes voids the capture whole.
  - **A forget that lands mid-exchange corrupts the request being sent.**
    `sendUpnpReq` rebuilds the whole request from the discovery on every
    pass and sends from an offset, which is the trick that needs no buffer
    outliving the pass; `askNow` (PORTMAP NOW, and every CONFIG network
    save) threw the discovery away at once, and the shell runs earlier in a
    pass than `portmap::tick`. So the command a sysop typed to make the
    board ask now instead put a malformed request on the wire and reported
    "your router said no" for an hour. **A rebuild-each-pass sender makes
    every input to the build a thing that may not change mid-send**, which
    is a cost of the trick worth stating beside it; it is a flag consumed
    between exchanges now.
  - **Nothing held means the question is asked from the top.** A board
    settled on one protocol and holding nothing never tried the other two,
    so a router swapped for one that speaks something else was never found
    and only two CONFIG saves recovered it. Same shape as the bug `giveUp`'s
    own comment describes, one case further out, and it defeated the same
    documented recovery. A renewal still goes to the protocol that granted
    the mapping; a round with nothing held walks all three, which also makes
    the "no PCP, no NAT-PMP, no UPnP" console line true of the round it is
    printed about.
  - **The streaming scan is nine `Lit` literals with a naive restart**, and
    the restart is exact only because no pattern used has a prefix that
    reappears inside it (checked for all nine). The description is never
    held, so a twenty-kilobyte one costs the same ~310 bytes of statics as a
    two-kilobyte one, and the loop reads at most 512 bytes a pass.
  - **A UPnP lease may not exist.** A router that answers 725
    OnlyPermanentLeasesSupported is given a mapping with no expiry, which
    answers a question nobody asked: a hole that outlives the board. The
    board asks for 7200 first, so this only happens where a hand-made
    forward would have been permanent too; `F_PERM` keeps `lapse()` from
    calling it expired and keeps all four lease-printing surfaces from
    showing a figure that is not one ("Lease none", "never expires; off
    gives it back"). **Open, and documented rather than fixed:** nothing
    gives it back when the board is simply unplugged, because SHUTDOWN
    leaves the board running and nothing runs when the power goes.
  - **Four bytes, and the symptom was the opposite of the cause.**
    `kHdrRoom` was 352 against a longest header of 356, so a control URL
    past about 91 characters made `buildReq` refuse, which surfaced as
    "your router does not do this" about a router that does, with no console
    line naming it. 448 now, counted literal by literal, and the refusal is
    logged. The stand-in router's control URLs were 11 and 33 characters, so
    nothing would have found it.
  - **The second review pass earned its keep twice over, and both were the
    same shape: a fix that mended the reason and not the surface.**
    Making a grant on a router with no outside address `Why::GatewayBusy`
    instead of `Why::Ok` fixed `PORTMAP` and left SYS and CONFIG network
    branching on "is a mapping held" before they ever read the reason, so
    they said `mapped, 1h59m left` over a board no caller can reach, for
    ever, because that state is re-asked once a minute and never resolves.
    And the `g_uRefind` flag that stopped a re-discovery corrupting a
    request in flight was then consumed by the GIVE-BACK, which is the one
    exchange that must use the control URL the mapping was made on: on a
    permanent-mapping router that give-back is the only thing that closes
    the hole. **A fix that changes a decision has to be chased to every
    surface that could have made the decision itself**, and "consumed
    between exchanges" has to enumerate which exchanges.
  - **And it found three assertions in two previously-green tests grepping
    for console text this lane reworded.** Nothing was wrong with the
    firmware; the failure would have read as a regression in the
    source-address guard, which is the last place anybody wants a false
    alarm. **Rewording a console line is a change to the tests**, and the
    lane that rewords it owns them.
  - **Two findings in the stand-in router were worth more than any finding
    in the firmware**, because a tolerant stand-in agrees with a bug instead
    of exposing it (the lrzsz rule, again). `--fault taken` refused every
    FIRST sighting of a number while the board walks UP through numbers, so
    the whole walk was refused and the granted-on-another-number path — the
    only one that proves `externalPort()` and announce publish the walked
    number — was unreachable. And `AddPortMapping` was granted with its
    required arguments missing, so a firmware change that sent the outside
    port where the inside one belongs would have been answered with success.
    **A stand-in written from a specification still has to ENFORCE the
    specification**, not merely speak it.
  - **`PLATFORMIO_DATA_DIR` is part of the project checksum, and setting it
    for some runs and not others wipes `.pio/build` wholesale.** CLAUDE.md
    already said the variable "must be the same for every pio run in a
    release, or PlatformIO sees a changed project and wipes the build"; what
    this lane adds is the mechanism and, more usefully, **what it looks
    like**, because the symptom does not resemble the cause at all. A sweep
    script set it, a plain `pio run` did not, and from the moment both had
    touched the tree the builds began failing in ways that read as a broken
    toolchain: SCons dying in `SConsign.write()` because it could not create
    its own `.sconsign311.tmp`, CMake reporting
    `Include directory '.../bootloader/config' is not a directory`, and
    `Can not get version for tool: xtensa-esp32-elf-gcc.exe`. Three
    different, plausible, entirely misleading errors. **The one-line test is
    `.pio/build/project.checksum`**: run `pio run` with the variable and
    without it and the hash differs, and its mtime says when the wipe
    happened. Disk space is the first thing anybody checks and it was 391 GB
    free. So: **never set `PLATFORMIO_DATA_DIR` for a measurement run**, and
    when a build fails in the build system rather than in the compiler, look
    at that checksum before the toolchain.
  - **The follow-up sweep that measured the other sixteen environments hit
    the same corruption with no variable in sight**, which is the half of
    the lesson the checksum mechanism does not cover: a second `pio run -e
    esp32dev_release` landed on the first before it had finished, and two
    builds racing into one `.pio/build/<env>` directory reproduces exactly
    the `sdkconfig.h`-not-found and `.sconsign311.tmp` symptoms above, no
    checksum mismatch required. The rule generalises past the environment
    variable: **one `pio run` at a time in this tree, full stop**, checked
    with `ps aux | grep pio` before every invocation. Every environment,
    including the seven this lane had already confirmed, was rebuilt from a
    fully removed `.pio/build` rather than trusting anything a collision
    might have touched; the release/non-release pairs matching their twins'
    static DRAM to the byte is the cross-check that it worked.
  - Sizes: CHANGELOG 1.2.2-portmap.3 has the table, now all twenty-three
    environments. **The ESP32-CAM is the floor at 2,224 bytes of static
    DRAM free** (2,544 before this), which supersedes the figure in the
    1.2.2-portmap.2 entry above: that one is history now, and this is the
    number to quote and to keep current. About 310-320 bytes a board,
    which is the two 96-byte URL buffers, the address capture and nine
    8-byte matchers, and no per-session cost at all, confirmed on every
    one of the twenty-three rather than assumed from seven.
  - **UPnP has never run on hardware**, and the router that motivated it
    cannot prove it: Agentville's MikroTik has UPnP switched off and
    NAT-PMP on, so the next bench item is Rob enabling UPnP there instead.
    The wording this lane wrote is the one thing the bench did settle, from
    the opposite direction: the no-interfaces trap is real, it was found on
    a real router, and whyText's three limbs and whatToDo's sentence
    already name it inside the 52-character budget.
- **Port mapping on real hardware (Agentville, 2026-10-06), the first
  positive reading the feature has ever had.** NAT-PMP granted a mapping
  once Rob declared the router's interfaces; PCP stayed silent in the same
  exchanges, so **RouterOS is NAT-PMP only** (it implements UPnP IGD too,
  switched off there). Lease 1h59m, telnet port forwarded, address on the
  internet. Four forced re-asks all re-granted, so the refresh path works;
  the half-lease timer that fires it unattended is unproven, because a
  1h59m grant is longer than anyone waited.
  - **The carrier check was validated against real data, which no host test
    could do.** NAT-PMP handed back an outside address and the directory
    independently reports seeing the board at the same one, to the octet,
    and `privateAddr()` called it public. Two unrelated paths agreeing is
    the premise the whole carrier verdict rests on, and behind a carrier NAT
    it is exactly where they would diverge. (The octets are Rob's home
    address and are deliberately not written down here: this repository is
    public, and the project has already paid once to take a personal detail
    back out of its history.)
  - **Zero loop cost in both directions**: eight successful exchanges moved
    neither the slow-pass count (3 to 3) nor the worst pass, and the earlier
    silent-router session's sixteen asks moved neither either. Rule no. 1
    holds whether the router answers or not.
  - **A CONFIG save costs about 240 ms on this board, and it is not
    portmap's.** Two saves read 239,070 us and 244,713 us, within 6 ms of
    each other, in a session where eight asks produced no slow pass at all.
    So it is the `system.cfg` rewrite, and it belongs with the LittleFS
    write-side class already recorded here (`CAMERA SET`'s 118 ms, the
    Freenove's 414 ms) rather than being hung on the new feature. **Two
    independent readings on one board is better evidence than that class has
    ever had**, and the next person to pick it up has a figure to aim at.
  - **The method is the generalisable part, and it got the answer wrong
    twice before it got it right: take both readings inside ONE session.**
    This board pays a fixed per-login cost, the free-space measurement it
    names itself as `Longest job 1,065 ms, space` and which is already an
    open question in the 1.1.2 entries. The first comparison spanned
    sessions, watched the slow-pass count creep 1, 2, 3, and read as
    evidence against portmap; it was logins. Generalised: **where a fixed
    cost is paid once per session, a measurement that spans sessions cannot
    separate it from the thing under test, however many samples it has.**
    More samples do not fix it and make it look stronger; moving both
    readings inside one session does.
- **The port-mapping tests run, and twenty of them are new (2026-10-06,
  Rob's go).** 1.2.2-portmap.2 wrote eighteen and never ran them against the
  tree that followed; 1.2.2-portmap.3 shipped UPnP saying in its own commit
  message "no host test covers it yet". Both are answered. Test-side
  changes only: no `src/` change, no version bump. What it settled:
  - **A bound written as arithmetic has to be re-derived when the arithmetic
    changes.** `test_portmap_deaf` asserted "a round is a handful of
    datagrams, not a storm" at `<= 8`, which was `kTries` (3) times two
    protocols with headroom. UPnP made a round three protocols and nine
    datagrams, so the only failing check in the whole group was the test's.
    It is `<= 9` now and named as kTries a protocol times three,
    deliberately exact rather than given headroom, so a fourth protocol
    fails here loudly instead of passing under a bound nobody revisits.
  - **The string waited for and the string checked have to be the same
    one.** The same commit reworded "answered neither PCP nor NAT-PMP" to
    "no PCP or NAT-PMP" and moved only the `in` check, leaving
    `test_portmap_stranger` waiting its full 25 seconds for a line that can
    no longer appear and then passing on whatever the log had collected by
    then. It passed for the wrong reason and cost 25 of its 45 seconds.
  - **An absence test needs a witness the attack itself produces**, and
    both security tests were proved by taking the guards out and
    rebuilding. Neither can assert "nothing was mapped", because that is
    what every other UPnP failure looks like as well. So
    `tools/fake_router.py` logs an injected header or a second request line
    the moment one arrives, whatever the fault, and
    `test_portmap_upnp_ctl_crlf` asserts the absence of a thing only the
    injection makes; `test_portmap_upnp_location_stranger` binds a listener
    on 127.0.0.2 and counts accepts, because the refusal has to be "no
    connection", not "a connection that came to nothing".
  - **A UPnP test derives three ports from one offset**, which is exactly
    what `parallel.py`'s `port_offsets` is for: it takes every `PORT + N` as
    a run of four, so udp, udp + 1 for SSDP, udp + 2 for the description
    and SOAP, and udp + 3 for the ctlabs fault's second HTTP server are all
    reserved by naming one. `portmap_board`'s warning that a defaulted SSDP
    port lands on the next test's router is arithmetic now rather than
    advice.
  - **The cost of a test's port offset is not the port, it is the hole it
    digs in the packing**, and this is the one measured lesson of the
    session. Twenty bases of their own, stepping by four, made offsets
    3964..4067 a contiguous reserved run; two lanes collide when their
    bases differ by ANY difference between two offsets, so a contiguous run
    of 104 forbids every base gap under 104. The harness said it plainly on
    the first `--jobs 12` run, "9 workers fit in a port block", where the
    same block had held 17 before, and the maximum offset had not moved at
    all: **the span was never the variable, the density was.** Three shared
    bases in the free 3934..3942 window, with the board ports the eighteen
    older tests already share, put it back to 16. Sharing is safe for the
    reason those older tests share: parallel.py runs one lane at a time per
    worker, so no two tests in this file are ever bound at once.
  - **A count read after the event it means to measure is not a baseline.**
    `test_portmap_toggle` read its "dropped a" count AFTER the CONFIG save
    that triggers the give-back, so when the board's next tick beat the
    test to the log the baseline already included the datagram and
    `before + 1` never came: the test asserted the give-back had not
    happened yet. It passed every serial run and failed in BOTH parallel
    lanes of the first `--jobs` run it had ever been in. Pre-existing, from
    1.2.2-portmap.2, and the baseline is read before the save now.
    **Fixing it uncovered a second defect in the same test, and that one
    needed a different profile to see**: the give-back is one request a
    MAPPING, so on a board that binds an SSH port there are two of them a
    tick apart, and the "and then stops asking" check started timing its
    five seconds of silence from the first. The second datagram landed
    inside the window and read as "still asking" (250 bytes then 301), the
    first time the portmap group had ever been run under `--board s3`. It
    waits for the give-back to go quiet before timing the silence now.
    **Both halves of this test were measuring from the wrong instant**, and
    neither could be seen from the reference board run serially, which is
    the only way it had ever been run.
  - **`--board s3 --only=portmap` is how the backup port's assertion gets
    tested at all**, and it had never been run: `test_portmap_ssh_and_backup`
    SKIPs on the reference profile, the profile lanes of a `--jobs` run do
    not include the portmap group, so the one check in this feature that is
    purely about safety ("the backup window's port is never asked for")
    was in nobody's run. It passes: 231 checks, 38 tests, no SKIPs, the
    backup port named from the copy's own config.
  - **The Layer3Forwarding trap is real and the scan survives it.** The
    stand-in's description puts a Layer3Forwarding service with a controlURL
    of its own in front of the WAN one, as the IGD template does. "The
    action was posted at /ctl/IPConn" and "never at /ctl/L3F" are asserted
    together, because either alone passes on a board that posted nothing.
    The `revorder` fault, controlURL before serviceType inside the WAN
    element, is its own test: that is where a scan written as "remember the
    type, then take the next URL" fails, and it passes.
  - **A settled state needs a settle window, and two of the new tests had
    to learn it.** `test_portmap_upnp_now_rediscovers` read PORTMAP the
    instant the sixth forced re-ask was acknowledged and failed on a board
    behaving exactly as designed: the Router row says "asking" and no Lease
    is drawn while an exchange is in flight. `portmap_settled` re-reads the
    page on the open session until it says mapped, bounded, returning the
    last page it saw either way. And `test_portmap_upnp_router_swapped`
    waited 60 board-seconds for a recovery that cannot arrive before about
    65: the failed renewal sets a kSoonMs wait, the 20 second lease runs
    out inside it, and only the ask after that wait finds nothing held,
    resets the settled protocol and walks the three. The firmware's
    recovery was right both times; the clock in the test was not.
  - **Three findings for the next portmap batch, none of them a test
    failure.** PORTMAP's words do not tell "the router does not speak this"
    apart from "its description is unusable": a description with no WAN
    service, a refused control URL and a runaway description all land on
    `Why::NoAnswer`, so the console says precisely which and the sysop's
    page says the same sentence for all four, which portmap.h's own Honest
    rule wanted kept apart. IGD 729 ConflictWithOtherMechanisms maps to
    `Why::GatewayBusy`, whose short sentence is "your router has no address
    of its own", and a 729 is neither that nor out of room. And
    `changed_groups.py` has no mapping for `src/core/portmap.*` or
    `src/platform/platform.h`, so `--changed` over this branch falls back to
    the whole suite where `portmap, shell, login` is the honest set.
  - **The runs, for the record.** `make test` 1,293 + 162, no warnings. The
    eighteen older tests 94 checks with one real failure, the datagram
    bound. The twenty new ones 125 then 113 green. The whole suite, which
    is what `--changed` over this branch resolves to, 6,272 checks in 20
    minutes at `--jobs 12` (9 workers), 2 failed, both the toggle. The
    portmap group in lanes afterwards, 227 with a card and 227 without, all
    green. The S3 profile 231, 38 tests, no SKIPs. One pre-existing host
    warning, not this branch's: `-Wformat-truncation` on bbs_sysop.cpp:2238,
    the G4848's shared-pin message, from 1.2.1-dev.14, invisible to
    `make test` because that target never builds bbs_host.
- **Ten SSH lines: eight today, and raising it is arithmetic** (Rob,
  2026-10-05: "we can also do a full 10 lines ssh right?"). Queued for
  1.2.2. `BBS_SSH_MAX` is 8 in all seven S3 profiles (`src/board.h`), and
  that is a cap on how many of the ten caller lines may be SSH links, not a
  separate pool: SSH callers sit on the same ten nodes, so the socket budget
  does not move. Per link the cost is two `BBS_SSH_RING` (4 KB) rings and a
  session budget of about 48 KB, all PSRAM, over one shared
  `BBS_SSH_STACK` (16 KB) internal task stack, so ten looks comfortable on
  the 8 MB boards. **The one to measure is the Makerfabs**, whose 2 MB of
  quad PSRAM was sized at eight on purpose against the 300 KB framebuffer
  and 128 KB kept back. Change two lines, then read internal heap low and
  PSRAM free on each board with the lines full.
- **Browser SSH is being BUILT** (Rob, 2026-10-04: "SSH Works, get it built", and "can't we add a ssh from the browser to connect to these sites now?"). This reverses the tabling below, which stays as the history. The plan is `internal/plan-web-ssh-2026-10-04.md`: six phases, 8.5 to 12.5 days, most of it needing no hardware. Settled with it:
  - **No staff elevation from the web, at all** (Rob, 2026-10-04: "No elevation at all from the web"). Not "no staff from an allow-listed address", which was the narrower proposal: **no caller arriving through the relay ever becomes staff**, and that does not change if the PROXY protocol is built later and their real address is known. `staffPassword` returns `Access::None` before any comparison, the same shape as "no staff over RF" and as the published default from outside. **The reason to keep it even when it looks over-careful:** the staff password's only rate limit is the address ban, three wrong in fifteen minutes, because a wrong `BYE <password>` is a plain logoff that counts nothing else. A relay address cannot be banned without locking out every browser caller, so without this rule the web is an unlimited guessing path at the one password that owns the board. Rob elevates over telnet or SSH as now.
  - **The relay runs as its own service on the droplet, behind the .com site's Caddy route**, not inside the directory. The directory's "never makes outbound connections" promise then stands exactly as written, which the 2026-09-28 research had assumed would need rewording. The site already caches the board list over loopback, so the relay needs no database access and the directory changes not one line.
  - **The browser never names a host or port.** It names a hashed key (`sha256("unleashed-ssh|" + address + "|" + ssh_port)`, truncated) that the relay resolves from its own cache, so the relay is *structurally* incapable of being an open proxy rather than merely configured not to be.
  - **The PROXY protocol is later and optional** (Rob's call). Until it exists a browser caller shows as the relay in WHO, the caller log and the ban list, and the docs say so.
  - **Phase 0 is needed whatever happens to browser SSH**, and nobody had noticed: `PROTOCOL.md` says a board sends `ssh_port` from firmware 1.2.2 and **no branch sends it**, so the directory's padlock (shipped 2.0.16, 2026-10-04) can never appear until the firmware does. It also costs a payload limit rise, 18 bytes against about 16 spare on a camera board.
  - **The client is `@microsoft/dev-tunnels-ssh` (MIT) with `@xterm/xterm`**, re-checked 2026-10-04 rather than carried from the research, which had two release dates wrong. **A constraint to record because it is invisible later:** that client has no curve25519 and no ed25519, so it always lands on `ecdh-sha2-nistp256` with the board's `host_ecdsa`. Dropping that host key type to save flash would silently kill browser SSH on every board.
- **Browser SSH: tabled 2026-09-29 to 2026-10-04, kept as the history** (Rob: "we havent built a webssh ... table it"). Only research existed. Rob's notes from the tabling, all still current:
  - the relay doesn't have to sit in the directory, .com or anywhere in particular, so the "outbound connections" concern may not apply;
  - bans are already timed (3 wrong logins in 15 min ban an address for 15 min), and staff can lift one early with `UNBAN a.b.c.d` and list them with `BANS`;
  - add an **allow-list** of addresses that are never banned, such as the relay's.

  The research, for reference (research/web-ssh branch, internal/research-web-ssh-2026-09-28.md):
  - Buildable, 9-13 days, with Microsoft's MIT dev-tunnels-ssh client running in the browser and a stdlib asyncio relay beside server.py.
  - Two decisions come first:
    - the board must learn each web visitor's real address (the PROXY protocol, accepted only from the relay's address), or one droplet address gets banned;
    - the directory's "never makes outbound connections" promise needs rewording.
  - Not before 1.2.0.
- **Cloud work.** Rob's cloud sessions (claude.ai/code, on the $250 credit) can run anything that doesn't need a board: host test suites, research, merges, site cleanup. They can't build firmware images, because PlatformIO's registry is blocked there.
  - Prompts go in release-prep/cloud/*.md, and Rob pastes them.
  - **A cloud session cannot telnet or SSH anywhere** (checked 2026-09-30, [cloud environments docs](https://code.claude.com/docs/en/cloud-environments.md)): Anthropic-hosted sessions reach out only through an HTTP/HTTPS proxy with a domain allow-list (None, Trusted, Full, Custom). So a cloud agent cannot call a board, Agentville included; progress goes to PR comments and a local session relays them. Environment variables are readable by anyone using the environment: never a password there.
  - Agent `isolation: "remote"` ran locally instead.
  - After 1.2.0, the plan is:
    - one claude.ai routine that Rob creates, which I fire with RemoteTrigger;
    - a `cloud-queue` branch of task and status files as the semaphore;
    - regular cloud host regressions.
- **1.1.2 scope, decided by Rob 2026-09-26** (discussed before coding):
  - A read-only audit first of every path that can hold the loop over
    50 ms (internal/audit-1.1.2-2026-09-26.md); the worst move onto one
    shared background worker, SCREENS and SCREENS INSTALL first.
  - The small printf (newlib nano, about 70 KB back on every board), after
    the same audit lists every `%f`/`%ll` to fix first.
  - **SSH on the S3 as a preview** (moved up from 1.2.0), `BBS_HAS_SSH`,
    ESP32 images unchanged. Library and size from
    internal/ssh-research-2026-09-26.md.
  - **The S3 gets bigger program slots regardless** (Rob: "If base is
    limited to 4mb, we have no reason s3 should follow that rule ... s3
    can become the stronger version"). Sized to 8 MB, not 16, so the
    DevKitC-1 N8R8 fits too. **A clean S3 layout, not a patch on the old
    one** (Rob: no S3 in the field needs its data kept; only his desk
    boards): its own partitions file for the S3 envs, the full 8 MB
    redesigned with storage still last, and the first 1.1.2 install on an
    S3 is a full erase. The ESP32 layout is untouched.
  - The S3's Wi-Fi buffers 16/16 to 10/10 for SSH's internal heap; SSH
    session buffers in PSRAM.
  - **All of the audit's lag work** (Rob, 2026-09-26: "All of it"), from
    internal/audit-1.1.2-2026-09-26.md:
    - One shared background runner (a task with a job slot, not the one
      global trampoline in `plat::taskStart`), for every read-side stall:
      SCREENS and SCREENS INSTALL's plan, FILES page building, forum
      walks, restore inflate and validate, the backup window's CRC scan,
      announce's DNS (and keep the last good address), the free-space
      figures, the caller-log card mirror. The camera moves onto it.
    - Write-side (a worker cannot help, since a flash erase stops both
      cores): call stats out of users.txt into a fixed-record file
      updated in place; mail.dat records updated in place; a RAM handle
      index and cached count for login; CONFIG open and save read
      system.cfg in one pass and restart only the changed plugins.
    - Bugs from the audit: users.cpp:410-412's remove-then-rename
      fallback (it could delete every account); FILES.BBS written by the
      camera worker and the loop (serialize through the runner);
      `fsInfoStale()` clearing both partitions' figures.
    - Measured on the bench: no slow pass from any audited path.
  - The uploads bug and the smaller bugs below.
  - **Announce is rock solid** (Rob, 2026-09-26: "its key to getting more
    support from users"):
    - A join or leave is sent at once (coalesced about 2 s), because the
      directory lagged callers on the live boards.
    - DNS moves onto the runner.
    - A host reliability suite covers DNS failure and recovery, the
      directory being down and coming back, half-open connections, bad
      replies, a lost token, a CONFIG save mid-POST, and a 24-hour
      fast-clock soak with flat socket and heap counts.
    - ANNOUNCE shows staff the last sent, last result and next heartbeat.
    - Before 1.1.2 ships, a bench soak on a real board against a local
      directory on the PC.
  - **Testing must take less time than writing the code** (Rob,
    2026-09-26). Part 1 adds `harness.sh --changed <range>`, which picks
    the groups from what changed. A test-speed job follows part 1, on its
    own branch after part 1 merges:
    - `--jobs N` to run groups side by side, with and without a card at
      once;
    - a host-only fast-timing mode that scales down the busy countdown,
      the goodbye linger, time warnings and detection pauses, never on a
      board;
    - a timing run listing the 20 slowest tests, with their sleeps
      replaced by waiting for the expected text;
    - each profile built once per run.
    Target: a patch's targeted run in minutes.
    **Built on test-speed (2026-09-26, tools and host only, no firmware
    change; `internal/test-speed-2026-09-26.md` has the figures).** The full
    suite with and without a card, the four `--fresh` boards and every
    profile (the S3 with SSH, with and without a card) is 5.1 min with
    `harness.sh --jobs 24`, against 75.8 and 98.5 min serial. A group is
    1.5 to 2.5 min. Per test: `tools/testtimes.py`, `tools/test-times.txt`.
    `--solo` found two order dependencies (NEEDS in testclient.py).
  - Stays 1.2.0: silent assertions, the camera boards' PSRAM .bss move.
  - Parked: the badge pick-list.
- **1.1.2 part 1 is built (1.1.2-dev.1, rel-1.1.2a, 2026-09-26), host-tested,
  not on hardware.** Every item on the lag list and the bench list above, and
  announce's join lag. CHANGELOG 1.1.2-dev.1 has what a sysop sees; the
  design points worth keeping:
  - **One background runner** (`src/core/runner.*`): a task started on the
    first post, gone 3 s after the last, pinned to core 1 three priorities
    under the BBS task, 8 KB stack from the heap (`BBS_RUNNER_STACK`), a
    static queue of 8 `Job*`. A job's state is stored last by the runner, and
    the loop reads its results only after `done()`. The one global
    trampoline in `plat::taskStart` is gone; `plat::runLock/runWait/runWake`
    are the three primitives under it, a portMUX and a task notification on
    the board, a mutex and a condvar on the host.
  - **A job that answers a caller keeps `Session::call` and the node, never
    a `Session*`**: sessions are a static pool, so a pointer outlives the
    caller who hung up and lands on the next one. `call` is a serial every
    connection gets, never 0.
  - **Read-side stalls moved to the runner; write-side stalls could not**, and
    were fixed by writing less: a flash erase stops both cores, so a worker
    only spreads it. Call figures went to `callstats.dat` (16 bytes an id,
    updated in place with r+b), mail to in-place slots, the handle lookup to
    a RAM index rebuilt only when the board rewrites `users.txt`.
    **LittleFS still copies a file's tail from the block written to its end
    on an in-place write** (CTZ lists), so an in-place write to a big file is
    cheaper, not free. `mail.dat` is at most 64 records, 36 KB.
  - **Free space is a kept figure** (`src/core/space.*`, Rob's call):
    measured on the runner at boot and at each staff login, marked `.` on
    screen with one "as of" line, `MEM FORCE` / `SYS FORCE` for staff. A
    write or restore marks only its own partition stale, and a stale one is
    measured at the next FORCE, staff login or boot, never on the loop.
    `space::get` is the only reader; nothing calls `esp_littlefs_info` on
    the loop any more.
  - **The host now charges for opens**: `<data>/hostio.txt` gives every
    `disk::open`/`disk::dir` a cost in microseconds (card and flash apart),
    `log` prints each open, `nodns` fails lookups, and the host prints every
    slow pass unthrottled. The lag tests drive each audited path at the
    brief's sizes and assert no pass over 50 ms or count the opens; each was
    run against main first. **The host still charges nothing for reads and
    writes**, only opens, so a path that is slow by the byte (a big rewrite,
    a CRC over a large file) needs its open count checked, not its time.
  - **One open a pass is the rule for streaming many small files**: the
    backup window's download ran the screens together, a dozen opens a pass,
    61 ms at a LittleFS open's cost. `ZipExport::opened()` lets the caller
    stop after one. A card backup writes one entry a pass for the same
    reason.
  - **Announce and the directory's 30 s** (Rob: "announce rock solid"). A
    caller change is gathered 2 s and sent once `nudge_seconds` (32) have
    passed since the last heartbeat began: the board times from sending and
    the directory from receiving, and a refused post restarts the
    directory's clock, so 30 on the board's side can be a 429. A change is
    never dropped by a post in flight, and a round that carried one and
    listed nowhere wants it again, up to three times. The directory fix
    making the limit per board rather than per address is the site's, and
    the firmware is right either way.
  - **A reply's headers must be complete to be believed**: the suite's cut
    reply found that a token cut at 20 characters passed `kTokenMin` and
    would have been saved. Same shape as the split-token bug of 1.0.1.
  - **What the code review found in the runner work, all fixed before the
    commit, and each a shape that comes with moving work across passes:**
    - A job that is DONE and not collected is still "out", so a tidy that
      waits for "not out" before collecting never runs: the backup window
      answered 503 until a reboot after any client left mid-scan. Collect,
      then test.
    - A cache filled in slices is a lock while it fills: two subject-list
      scans took the shared table from each other every slice and neither
      finished. The second waits for the first.
    - A slot that is a file position moves when the file is compacted, so
      every holder of one is remapped in the same step (mail).
    - `fopen("w+b")` as the fallback for a failed `"r+b"` truncates; only
      when the error is ENOENT.
    - A file that belongs to another (callstats.dat to users.txt) is
      refused alone in a restore.
    - A refusal logged every pass, from callers that post every pass, is
      its own lag: `runner::post` says so at most every 10 s and does not
      try to start a task for a second after one would not start.
  - **Time warnings go where the caller is** (found on TRA): `checkTimers`
    warned only through `canNotify`, a caller at a prompt, so a caller in
    the room was cut off at the limit with nothing said. Inside a plugin
    the warning goes through `liftInput`/`restoreInput`, the door pages
    already use, as `--> 5 minutes left on this call` with the bell (Rob's
    wording, the room's voice); at a page break it goes under
    `Press SPACE to continue`. `Bbs::markedLine` is the one "-->" line for
    the core. The general shape again: a notice with one delivery path
    reaches only the callers standing on that path.
  - **A CONFIG save restarts the saved page's plugin and any whose section
    hash moved** (`plugins::changed`), not every plugin; hashing the file
    rather than trusting "the page saved" is what kept a hand edit of
    another section live (the badge test's `mail_slots` found it).
  - Left on the loop, knowingly: `SD MOUNT` (typed, documented to pause),
    the card backup's writes (8 KB a pass), XMODEM's card writes, and the
    login's SHA rounds (measure on the bench before moving them).
  - **Open, for the bench and Rob:**
    - Measuring on the runner does not free the loop if the loop wants the
      same lock: `esp_littlefs_info` holds a partition's mutex for its walk
      (about 85 ms) and FatFs's `f_getfree` holds the volume's. Every staff
      login measures all four (Rob's rule), while callers may be playing
      screens from flash or reading the forums on the card. Watch SYS's slow
      passes right after a sysop login with two callers on; if it shows,
      measure only the stale partitions at a login and the card only at
      mount and FORCE.
    - Non-photo `FILES.BBS` still has the loop as writer (DESC, approve) while
      a page build on the runner may be reading it; with FS_LOCK 0 the worst
      is one page of garbled descriptions. The photo areas go through the
      queue.
    - `Bbs::listHold` has no give-up: a list waiting on a runner that cannot
      start holds with no message (the runner retries each second).
    - `runner::kQueue` is 8 against ten kinds of job; at most eight can be
      out at once today because pairs exclude each other.
  - Sizes: static DRAM off the ELFs, against 1.1.1: esp32dev 163,800 (16,936
    free, +2,464), Freenove 175,320 (5,416 free, +2,512), ESP32-CAM 176,776
    (3,960 free, +2,512), S3 250,496 of 341,760 (+2,712). The largest new
    statics are the forum walks (576) and read pointers (240+), the zip
    jobs (2 x 164), the name lookup (128) and the kept figures (216); the
    camera boards' description queue is on the heap only while edits wait.
    The runner's 8 KB stack is heap, while it runs. Images: 1,251,616,
    1,326,128, 1,379,664 and 1,291,632 bytes. Eleven envs, no warnings.
- **1.1.2 part 2: the small printf and DASH's "as of" (rel-1.1.2b,
  1.1.2-dev.4, FNCAM 1.0.8, ESPCAM 1.0.5), 2026-09-26, host-tested, not on
  a board.** Built on part 3 and the test-speed work (rebased onto a055624).
  - `CONFIG_NEWLIB_NANO_FORMAT=y` in the shared sdkconfig.defaults. **It
    links libc_nano from flash, not the ROM copy**: the ESP32's and S3's
    ROM nano was built with a 32-bit time_t, so IDF 5.3.1 leaves it out
    (esp_rom/CMakeLists.txt). Measured off the ELF: esp32dev 1,251,616 to
    1,181,872 (-69,744), Freenove -69,408, ESP32-CAM -69,872, S3 (with SSH)
    1,427,808 to 1,358,432 (-69,376); static DRAM unchanged on all four.
    The formatter's frame (`entry a1`) is 800 bytes full and 160 nano,
    with `_printf_i` and `_printf_common` 48 each under it; scanf 896 to 704.
  - **Floats still print under nano, and the audit said they would not.**
    IDF's newlib_init.c names `_printf_float`/`_scanf_float` in its
    syscall table whenever nano is on, which links them; nano's
    `_svfprintf_r` then reaches them. So esp32-camera's `%f` log lines are
    fine. esp_littlefs's geometry errors use `PRIu64` and print shifted
    figures under nano (console only).
  - **A stale sdkconfig.<env> says "is not set", which beats the defaults**,
    and would build full newlib without a word (the main tree's WROOM
    sdkconfigs did). board.h `#error`s on an ESP build without
    `CONFIG_NEWLIB_NANO_FORMAT`, the way the camera profiles guard PSRAM,
    and release.py checks each release env's generated sdkconfig too.
  - The one `%llu` (camera "Oldest kept") prints YYYYMMDD as 32 bits.
    `tools/check_formats.py` lexes every literal in src/ (comments, raw
    strings, digit separators, adjacent literals, the innermost call) and
    refuses C99 lengths, positional arguments, `%lc`/`%ls`/`%m`/`%C`/`%S`,
    floats and PRI/SCN macros; strftime arguments are skipped, and a
    space-flag float counts only inside a printf-family call so prose with
    "5% at" passes. `make test` and release.py run it with its self-test.
  - **wolfSSH/wolfCrypt on the S3, audited from the objects**: of the 28
    wolf objects only internal.c.o (`printf` in DumpOctetString: `%04X`,
    `%02X`, `%s`) and ssh.c.o (`snprintf` in wolfSSH_GetText: `%s`, `%d`)
    call a formatter, logging is compiled out (log.c.o has no vsnprintf),
    and neither function is in the linked image. The source's own `%016llx`
    (sp_int.h, SP_WORD_SIZE 64 only) and `%17.3f` (logging.c,
    WOLFSSL_FUNC_TIME) are not compiled. The checker's scope stays src/.
  - DASH page 1 at 40 and 80: the rule over the vitals is a heading
    `-- ending in . as of 14:02 ---` (80: `figures ending in . as of 14:02,
    MEM FORCE measures now`), no row added, a plain rule until the first
    measure; at 132 the Data free note says `bytes, as of 14:02`.
- **1.1.2 part 3: SSH on the S3, a preview (rel-1.1.2c, 1.1.2-dev.3,
  S3 1.1.3), built 2026-09-26, host-tested, not on the board.** Built to
  internal/ssh-research-2026-09-26.md and Rob's decisions of the same day.
  Merges after part 1 (rel-1.1.2a).
  - `BBS_HAS_SSH`/`BBS_SSH_MAX` in the Waveshare's block of board.h (8);
    config.h defaults it to 0 and holds the rest (`BBS_SSH_*`). wolfSSH
    1.5.0 + wolfCrypt 5.9.4 vendored unchanged in `components/wolfssh/`
    (the subset `user_settings.h` compiles, about 9 MB of source), an
    empty component on every other target. Software crypto.
  - **One port.** `Bbs::sshSniff` (bbs_ssh.cpp) looks at the first bytes
    only while the detector is still settling (`Detector::settling`), so
    once the probe is out nothing is SSH. `SSH-2.0-` hands the socket to
    `sshd::claim`; the session's `fd` becomes the link's eventfd, state
    `SState::SshWait` until the task has a shell, then the ordinary probe
    with `Detector::ansiOnly` (no reply means CP437, never PETSCII).
  - **The seam** (sshlink.h): per link two 4 KB SPSC rings in PSRAM and an
    eventfd; the task (core 0, prio 2, 16 KB internal stack, sshd.cpp) owns
    socket and crypto. `sessSend`, `readSession` (`sshRead`), `closeSession`
    (`sshd::release`), the SNOOP mirror, `moveSession`, the backup window's
    own-address lookup and the `wantWrite` FD_SET (an eventfd is always
    writable; waiting on it would spin) know the link. loopDone/taskDone:
    the task frees the rings only when both are set.
  - **Authentication is the loop's** (`Bbs::sshAuth`), asked by the task
    through `WOLFSSH_USERAUTH_WOULD_BLOCK` (wolfSSH keeps the packet and
    asks again). Handle = SSH user name: an account needs its password
    (lockout counted per wrong one, a connection ending on wrong ones is
    one ban strike in closeSession); any other name gets `none` and the
    ordinary prompt; a closed board with accounts admits only its account.
    The task offers password only (`wolfSSH_SetUserAuthTypes`), three tries
    a connection. `Bbs::sshLogin` re-reads the account after the welcome.
  - **Slots full**: the loop itself sends `SSH-2.0-unleashedBBS` and one
    plaintext DISCONNECT (reason 12, `--> All SSH ports are full`), shuts
    the sending side and drops the node: no key exchange, no task. From the
    clients' sources: OpenSSH processes DISCONNECT always, before strict
    kex, at error level ("Received disconnect from ... :12: ..."); PuTTY's
    common filter shows "Remote side sent disconnect message type 12 (too
    many connections)" in its error box; pre-banner lines are debug-only in
    OpenSSH and silently discarded by PuTTY, and a userauth banner costs a
    key exchange. Not seen on a real client (the guard refuses ssh here).
  - **SyncTERM 1.9 cannot do SSH to this board AT ALL, on either port, and
    the reason is the cipher list** (settled 2026-10-06 on HQ, from
    cryptlib's and SyncTERM's own source rather than from the error
    message). The entry below is about the SHARED port and still stands;
    this is the bigger finding underneath it.
    - **Measured off the wire**, HQ's KEXINIT on `ssh_port` 6422: kex
      `curve25519-sha256, curve25519-sha256@libssh.org, ecdh-sha2-nistp256`;
      host keys `ssh-ed25519, ecdsa-sha2-nistp256`; ciphers
      `aes256-gcm@openssh.com, aes128-gcm@openssh.com, aes256-ctr,
      aes128-ctr`; MACs `hmac-sha2-256, hmac-sha2-512`. The 1.2.1 aes192
      fix is confirmed live: no aes192 in that list.
    - **cryptlib, which SyncTERM 1.9 and earlier use, offers only
      `aes128-cbc` and `aes256-cbc`** (`session/ssh2_algo.c`,
      `algoStringEncrTbl`). CTR sits behind `USE_SSH_CTR`, off in the
      default build, and cryptlib's own source calls it "the
      disabled-by-default extremely brittle CTR mode". **No GCM anywhere in
      its SSH.** So kex, host key and MAC all overlap and **the cipher is
      the one category with none**.
    - **The error code does NOT say that, and reading it as if it did was
      wrong.** SyncTERM showed `-11`, which is `CRYPT_ERROR_NOTINITED`,
      raised in `checkClientParameters()` **before any network I/O** when a
      required attribute was never set - in Rob's case most likely the
      empty BBS Password field. The no-common-algorithm error is `-20`,
      `CRYPT_ERROR_NOTAVAIL`. So fixing the `-11` only gets a caller as far
      as the `-20`. **A client's error number is evidence about the client,
      not about the negotiation**; the server's own KEXINIT is what settles
      a compatibility question, and reading it took one short script.
    - **SyncTERM 1.10a (master, nightlies at syncterm.bbsdev.net) replaced
      cryptlib with DeuceSSH and matches on all four**: curve25519-sha256,
      ssh-ed25519, aes256-ctr, hmac-sha2-256. **No firmware change.** The
      latest *release* is still 1.9 (2026-09-07), which is why there is no
      1.10 download to find.
    - **Adding CBC to our side is refused**: wolfSSH soft-disables AES-CBC
      by default and says so in its own comment, and CBC in SSH carries a
      known plaintext-recovery weakness. A deprecated cipher for one old
      client is the wrong trade.
    - **Owed to the site** (web agent): the client page should say SSH needs
      SyncTERM 1.10a or a standard SSH client, and that 1.9 and earlier are
      telnet-only here. Rob will not be the last to hit it.
    - **Proven on HQ the same day**: OpenSSH connects to 6422 and logs in,
      so the board's SSH is healthy over a real network on a real S3. That
      is NOT the queued bench item, which is ten CONCURRENT logins against
      the watchdog.
  - **The lag hunt of 2026-10-06: TABLED, board exonerated, three real bugs
    found on the way.** Rob reported SSH and then telnet feeling laggy on HQ
    (WS43B, 1.2.1 then 1.2.2-dev.3). It did not reproduce and he stopped it:
    "we didnt find anything and now I cant repeat it".
    - **Four callers chatting at once, measured, each on its own
      connection**: medians 11.5, 14.2, 14.3 and 17.4 ms from send to first
      byte back; p95 under 30 ms bar one 60 ms first line; **zero sends
      unanswered in ten seconds, by any of them**. Loop average 700 us with
      those four on. One called it "indistinguishable from a local
      terminal". So the board is not slow under real load, and keystroke
      latency is not where to look.
    - **What was chased and was wrong**, kept so nobody re-runs it: a
      competing access point on channel 1 (the gateway sat; unplugging it
      changed nothing), RF calibration (I had corrupted `phy_init` with a
      bad flash, but erased is the state every release leaves it in - see
      below), and Wi-Fi signal (-47 dBm, and it stayed solid at -68).
    - **The panel A/B looked conclusive and then stopped reproducing.** Off
      = fine, on = "blammo", then intermittent. The mechanism proposed, and
      still worth testing properly one day, is that the 4.3B's RGB panel has
      no framebuffer: an `on_bounce_empty` interrupt refills four-line
      bounce buffers, and **that interrupt runs on core 1, which is where
      the BBS loop is pinned**. An ISR preempts the loop without ever
      appearing as loop work, so the load line and "CPU idle" are blind to
      it by construction. The G4848 already drives its RGB panel from a full
      PSRAM framebuffer with no refill interrupt, so the fix exists in this
      tree if it is ever confirmed.
    - **The lesson about the evidence, which is the real one**: this ran on
      a board being flashed, erased and rebooted all afternoon, with a new
      access point in the room. An intermittent fault and a disturbed board
      make poor evidence together, and most of the disturbance was mine.
  - **REOPENED AND LARGELY SOLVED, 2026-10-09. It is accumulated state
    outside the heap, almost certainly lwIP's static pools, and a reboot is
    the only thing that clears it.** Rob's original instinct ("some memory
    leak") was right and I argued him out of it twice.
    - **Measured on HQ (the 4.3B, 1.2.2-dev.3, publicly listed on port
      6415, LAN address .99).** Keystroke echo, the same probe before and
      after a reboot: **median 474.6 ms, p95 2,400 ms, 35 of 49 keystrokes
      over 100 ms**, then after the reboot **median 14.0 ms, p95 68 ms, 1 of
      40**. ICMP told the same story: 4-8% loss and a 3.5 s worst before, 0%
      loss after.
    - **ICMP is the instrument that cracked it, as it did in 0.18.0.** It is
      answered by lwIP on core 0 and never touches the BBS loop, so a fault
      visible in ping with nobody on the board is below the application.
      **But the inference I drew from that was wrong**: it rules out the
      LOOP, not the BBS. State the BBS leaks into the network stack sits
      exactly in that blind spot, and I used "ICMP is core 0" to talk Rob
      out of the leak theory for several hours.
    - **It is NOT the heap, and that is measured, not argued: 56,019 bytes
      free at 6h11m uptime against 56,039 at 23 minutes.** Six hours cost
      twenty bytes. So the thing that accumulates is invisible to every
      figure SYS prints, which is why six hours of the board's own telemetry
      looked perfect while it was crawling.
    - **WRONG, and corrected 2026-12-22 (1.3.0-net.1): lwIP has no static
      pools in this build.** `MEM_LIBC_MALLOC` and `MEMP_MEM_MALLOC` are both
      1 in the IDF's own lwipopts.h, so all of it is heap, and on an S3
      PSRAM first (`CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP`). SYS's heap row
      was internal RAM only, so HQ's flat 56 KB ruled out nothing: whatever
      piled up was in memory SYS never printed. Every failure path was then
      audited (refusals, detection, SSH, announce, portmap, the backup
      window) and hammered by a host test, and **no socket leaks**. The
      leading mechanism now, inferred and not measured: a received packet
      lwIP still holds pins one of the Wi-Fi driver's 16 receive buffers, and
      when they are gone the radio drops everything, ping included. SYS has
      `Sockets`, `TCP` and `Rx held` for it, HARDWARE has `PSRAM low`, and the
      console logs `net:` lines; `Rx held` near 16 on a lagging HQ would
      settle it. If all three are flat while it lags, look at mDNS, whose
      task runs under the SSH task's priority with a 16-packet queue nothing
      shows. The paragraph below is the superseded theory.
    - So the suspect was lwIP's static pools (pbufs, PCBs, netconns):
      fixed arrays, not heap allocations, so a leak there shows in neither
      `Heap free` nor `Heap low`; exhausting them drops and delays packets
      on core 0 while the loop on core 1 reports zero slow passes; and only
      a reboot clears them. Every observed symptom follows from that and
      from nothing else that survived testing.
    - **Why HQ and not the others, which is the strongest clue for whoever
      picks this up.** The Guition (G4848, 1.2.0) had been up for days on
      the same channel in the same room and answered in 1-11 ms with zero
      loss; the Freenove (1.1.2-dev.5) likewise at 3 ms. **HQ is the only
      board that is port-forwarded, publicly listed and announcing**, so it
      is the only one seeing failed connections from the internet, and its
      own SYS read `Directory online 41 sent 8 failed`. **A leak on a
      FAILURE path only accumulates where failures happen.** Start at
      announce's refused-POST branch and the SSH listener's refusal path,
      looking for a socket or pbuf freed on success and not on error.
    - **Four theories died on the way, each by a measurement, and they are
      written down so nobody spends the afternoon on them again:**
      - *Wi-Fi power save* (the 0.18.0 and 0.21.1 bug): SYS says `awake`,
        and the latency spread is a smooth tail rather than a cluster on a
        round number. This file's own discriminator settled it.
      - *RF or the channel*: two other ESP32s on the same channel in the
        same room were clean throughout. And the correlation is INVERTED:
        the board read **-38 dBm "excellent" while crawling** and **-75 to
        -78 dBm "weak" while fast**. Signal strength is not the variable.
      - *The 4.3B's RGB panel* (its bounce-buffer refill interrupt, where
        the Guition has a full framebuffer and no interrupt at all). It was
        the best structural story and the reboot killed it: the panel runs
        identically after a reboot.
      - *The SSH task on core 0* (1.2.2 raised `BBS_SSH_MAX` 8 to 10 and
        reworked its throttles). Two handshakes held open moved nothing
        beyond noise, the board was slow with the task idle, and a reboot
        fixes it.
    - **Running now: a 4-hour watch from the clean boot**, 17 samples at 15
      minutes, logging ping and SYS to `notes/hq-leak-watch-2026-10-09.log`
      and `.csv`, summarised by `/tmp/hqsum.py`. The question it answers:
      does ping rot while heap stays at 56 KB. If it does, the pools are
      confirmed and the allocator is cleared.
    - **A `cfgtest` account exists on HQ** (created 2026-10-09 with Rob's
      go) so the watch can read SYS. Registering it took seven attempts, and
      the reason is worth keeping: **`Would you like to know more? [Y/N]` is
      a single-key prompt, so sending `N\r` delivers a stray Enter that
      submits the next field empty**, and everything after is shifted by
      one. Also `L("Again", "Password again")` means the confirmation field
      is labelled `Again:` at narrow widths. Any future script that drives
      the sign-up form needs both.
    - **Still unexplained, and separate:** `Loop worst 107,186 us` with 3
      slow passes at 30 minutes on an idle board. A 107 ms pass is twice
      Rule no. 1's threshold and nothing was using the board.
  - **Three bugs the four-caller chat test found**, 2026-10-06, all queued:
    - **Every chat line is silently cut at 64 characters.** All four callers
      hit it; one measured **38% of all room traffic losing its tail**,
      mid-word, with no bell and nothing on screen. Verified in the source
      rather than from the reports: `chat.cpp:118` `kLineMax = 64` ("what a
      caller may type on one line") against `config.h:139` `BBS_LINE_MAX 72`
      (the editor's capacity). **The editor takes 72 and the room keeps
      64.** The honest fix is to arm the editor at `kLineMax` in chat so a
      caller cannot type past what the room will keep, rather than growing
      the ring for a limit nobody asked for. Same shape as the rule the
      composer work already recorded: an API that clamps rather than refuses
      is one whose limit you discover from a user - and this one does not
      even clamp visibly.
    - **A join notice carried another caller's node number**: `*** #1:Bramble*
      joined` then `logged off`, while node 1 was held by a different guest,
      corrected two seconds later to node 4. Node attribution on the join
      path, and the same family as every "state that outlives its owner" bug
      here.
    - **A guest was dropped with "Disconnected by sysop" unprompted**, 3.7
      minutes into a 15-minute pass, with no sysop action. The only thing in
      the whole run that looked like a fault.
    - Worth knowing, not a bug: **a sent line costs about 180 bytes of
      return traffic**, roughly 60 BS-space-BS triples rubbing out the input
      line before it is reprinted. That is the input-lift design working,
      and it is why one message reads as a large spike on a traffic meter.
  - **Two from HQ's own screens, 2026-10-06, both queued for 1.3:**
    - **The login line drops the µ**: HQ on an ANSI-CP437 SSH session prints
      "running nleashed BBS v1.2.1". CP437 has µ at 0xE6, so something in
      that path loses it rather than translating it. Same family as the
      `??nleashed` bug the bbs-qa agent was written for. It is on the login
      screen of every SSH caller.
    - **The board never paints a background**, only foregrounds, so it
      inherits the terminal's. SyncTERM defaults to black and nobody
      noticed; over SSH from PowerShell the blue makes it obvious (Rob:
      "running powershell looks like shit on blue"). It belongs with the
      1.3 themes work, whose spec already says C64 blue and Hot Dog Stand
      are the two themes that paint the ANSI background - which means the
      default theme should be painting black and currently paints nothing.
  - **A 357 ms loop stall in the backup phase, seen on HQ** (WS43B 1.0.6 on
    1.2.1, 1d 09:34 uptime): `Loop worst 357,553 us in backup`, with 8 slow
    passes over 50 ms across 9,031,752 passes and an average of 580 us. Rare
    rather than chronic, and seven times the threshold: Rule no. 1 says a
    feature may not stall the callers who are not using it. Not chased yet;
    the figure is here so whoever picks it up starts with it.
  - **SyncTERM up to 1.9 cannot connect on a shared port; Rob's answer
    (2026-09-26): keep SSH on 6400 for clients that speak first AND a port
    of its own, `ssh_port` (default 6422, 0 off, CONFIG network's last row,
    S3 only), where the board speaks first.** `Bbs::sshListen` and
    `acceptSsh` (bbs_ssh.cpp): the same checks as acceptAll, every refusal
    in SSH (a plaintext DISCONNECT: `--> All lines are busy`, `--> This
    board has been shut down by the sysop`), a bind failure logged and SSH
    left on 6400 only. crossCheck refuses it on `port` or `backup_port`
    (a file at boot runs without it). mDNS `_ssh._tcp`. **Socket budget:**
    two listeners + ten nodes + the sysop node + the busy line + the backup
    window's two + announce's one = 17 of 16, so `Bbs::busyFits` offers the
    busy line only while listeners + sessions + SSH sockets still held +
    `BBS_SOCK_RESERVE` (3) fit 16: worst case 16 (2 + 11 + 2 + 1), except
    that nodes are never refused for it, so an elevation to the sysop node
    while the busy line is held, and a new caller on the freed node, can
    reach 17 while both stay (one announce attempt or one backup client
    lost). A board that runs out loses the caller at accept (lwIP takes and
    drops it). Code review of this part: a clash with the default ssh_port
    on a board already on 6422 made every later reload and restore refuse
    the file (crossCheck now only logs for a file and zeroes the port); the
    SSH port's accept lacked the keepalive tuning; refusals closed on the
    client's unread identification (a reset); mDNS advertised before the
    bind; blame per written row (`g_wrote`). Left: `ssh_port` is compared
    with the configured `backup_port`, not the bound SSH port, until the
    restart that moves it (the same class `port` has). Tested on the host with an LD_PRELOAD table of 16 sockets (peak 14
    in the test) and of 12 (the next caller dropped, the board unharmed).
    The history of the finding: cryptlib's client reads the server's identification
    before writing its own (session/ssh.c completeStartup: "If we're the
    client we now have to send our SSH ID in response to what the server
    sent us"), so it sends nothing during the settle, gets the telnet probe
    as pre-ID lines (cryptlib tolerates 20), and fails on its own timeout
    or at the key prompt's 60 s hangup, holding a node that long. OpenSSH
    and PuTTY (SSH-2 only, its default) send first. Options: a separate
    `ssh_port` listener (the 17th socket, research 3.4), or send our
    identification to a caller that stays silent through the settle (a
    visible `SSH-2.0-...` line to every raw telnet caller, the C64
    included). SyncTERM 1.10 (DeuceSSH) is untried.
  - Host keys in `<userdata>/ssh/host_ed25519` and `host_ecdsa` (DER, temp
    and rename), made by the BBS task at `Bbs::begin` with the radio up;
    fingerprints OpenSSH-style in SYS/HARDWARE for staff, `SSH` in every
    caller's capabilities. Not in the backup zip (ziparc lists its files).
  - wolfSSH with `NO_CERTS` still references `wc_KeyPemToDer`; sshd.cpp
    answers it `NOT_COMPILED_IN` (only DER is loaded). wolfSSL's settings.h
    has an unconditional `#warning` on Xtensa, silenced around the include.
  - The 8 MB S3 layout (`partitions_s3.csv`), header 8 MB, Wi-Fi 10/10 and
    RX BA window 10 on the S3. `release.py`: a `table` per family, offsets
    and slot size read from it, the built partitions.bin checked against
    it. **Site change owed (web agent):** server.py's `FLASH_PARTS` is one
    global with storage at 0x3C0000; read each image set's offsets from its
    own `partitions.bin` (32-byte entries, magic 0xAA50, label at offset
    12, offset at 4, size at 8), update selftest.py's S3 offsets (storage
    0x780000), and route an S3 on a version before 1.1.2 to Install with
    erase, never Update.
  - Host: `bbs_host_s3` links `libwolfssh_host.a` (host/Makefile builds it
    from the vendored tree); `host/ssh_call` is wolfSSH's client on a pipe
    for the tests (`SshCaller`), since the guard refuses `ssh`. The copy
    board's PSRAM is `BBS_HOST_PSRAM` (the slots-full test).
  - Sizes off the ELF, rebased on part 1 (1.1.2-dev.1, 0f7fbb4): S3 image
    1,427,808 (+136,176 on dev.1's 1,291,632), static DRAM 253,872 of
    341,760 (+3,376). ESP32 images: every application object and library
    the same size section for section as dev.1's (153/154/154 entries, 0
    differing), static DRAM identical (163,800 / 175,320 / 176,776); the
    linked images move by 0 / +128 / +32 bytes, call relaxation in
    esp_littlefs's vfs_littlefs_* functions, which varies between any two
    links (it moved between two of this branch's own builds). The SSH sources are also filtered out of non-S3 builds in
    src/CMakeLists.txt, so those link main's exact object set.
  - Code review before the commit: two HIGH. (1) The SSH task could spin
    with a zero select timeout (window never opened by the client, or the
    socket full) and starve IDLE0 into the 30 s watchdog panic, a remote
    reboot by anyone; fixed with `g_blocked` (wait on the socket), a streak
    cap, a 10 ms pause after a pass over 50 ms, and a 10 s limit on a
    hung-up link's last output. (2) The directory's `FLASH_PARTS` (above):
    **the tag waits for it.** MEDIUM, fixed: lost wakes (post on every
    push; the loop's read wakes the task when it makes room), the ban
    bypass through a later "none" (`Session::sshPwOk`), unbounded login
    questions (8 a connection) and handshakes (2 at once an address), a
    dead caller's last post drained with its data (repost when gone), a
    host key that would not read being replaced (now SSH stays off), the
    closed board's own account meeting the closed sign after its SSH
    login. Left, cosmetic: an SSH client past the busy line gets the
    plaintext `BUSY`; SNOOP across link kinds shows raw or doubled 0xFF.
    IDF 5.3.1's eventfd read never blocks (vfs_eventfd.c, event_read), so
    `wakeTake` in the loop is safe.
- **1.1.2-dev.5 (rel-1.1.2d)**: a room line arrives whole (ring line = longest tag + 64, heap +1,248 at 48 lines, static DRAM unchanged), your own private line carries your tag, LAST prints node 10; squelch still reads one digit of a tag (`/sq 10` hides nothing), queued for 1.1.3.
- **1.1.2, from the 1.1.1 bench check on the ESP32-CAM (2026-09-25)**.
  1.1.1 shipped on Rob's go before this check finished; the regression was
  clean (internal/regression-1.1.1-final-2026-09-25.md).
  - **Rule no. 1 fails, first:** the plain `SCREENS` list holds the loop
    1.22 to 1.28 s in one pass, the worst on the board. Check whether
    1.1.1's manifest or `sameFile` work made it worse. `SCREENS INSTALL`
    held one pass for 491 ms installing one 71-byte screen, right after
    the space check; the `fsInfo` partition walk is the suspect.
    **The fix, Rob's shape (2026-09-26):** do it the way the camera does.
    The slow part (the directory walk, the per-file checks and hashes, the
    free-space walk, the copies) runs on a background worker task below the
    BBS task, and the loop only shows the spinner and then draws the
    finished rows through the existing paced list machinery, which already
    throttles output to the caller's buffer. Generalise the camera's worker
    into one shared background-job runner (one job at a time, the job is
    the lock, results in a small table) rather than a second copy of it.
    The same runner then takes the other sysop-path stalls on the list
    below. Measure on the bench: no slow pass from SCREENS or SCREENS
    INSTALL.
  - **Bug, files:** the staging folder's own `.pending/FILES.BBS` is
    listed by P as an upload waiting (`listPending`, `nthPending` and
    `countPending` skip `UPLOADS.BBS` only), and A moves it into the area.
    A sysop's own auto-approved upload creates it. In an area with its own
    FILES.BBS that would replace the area's descriptions, or sit waiting
    for ever. The same miscount feeds the uploads-waiting notice.
  - An external reset (EN, or a serial-port open on the ESP32-CAM-MB)
    records as `boot: watchdog`, and the sysop is told "the board froze".
    Check `esp_reset_reason` and the RTC reset cause on the classic ESP32
    before deciding what counts as a crash.
  - Sticky private: after the partner leaves, "1 room line went by" counts
    the leave notice itself.
  - CONFIG says "Saved and live" for a hostname change that applies only
    at the next restart.
  - HARDWARE: `Card free 29,537 MB of 29539` needs the comma and the unit
    on the total.
  - The camera logs `gpio_install_isr_service ... already installed` on
    every snap.
  - Blank board name: the welcome reads "µnleashed BBS running µnleashed
    BBS v1.1.1".
  - The espcam camera-test SKIP messages name `--board fncam`.
  - Not verified on hardware: announce's `"closed":true` (ANNOUNCE TEST
    exists only while announce runs). Check it against a loopback
    directory.
  - Worth measuring, long-standing sysop-path slow passes on the bench:
    login 65-77 ms, elevation 90-138, CONFIG open 130-173, CONFIG save
    216-338, the FILES Screens area (34 files) 123-313, a sysop hanging up
    60-220. Internal heap drops to 12,731 free during a snap on the
    ESP32-CAM (57,499 idle).
- **Three new Waveshare boards, 2026-09-28** (Rob). All are N16R8 on native USB, each in its own lane from v1.1.2:
  - the ESP32-S3-Touch-LCD-4.3B, COM23, 800x480 RGB, WS43B;
  - the ESP32-S3-Touch-LCD-2, COM24, 240x320 with an OV5640 camera, WS2;
  - the ESP32-S3-ETH, COM25, W5500 Ethernet with Wi-Fi fallback and an OV2640, ETH.

  Rob's rules for this drop:
  - they ship together as ONE pre-release, **v1.1.2-hardware-preview**, built from a branch that combines the three lanes;
  - **no performance testing until they are live on the site**, only functional checks;
  - the ETH board is listed as "most stable connection" (Rob: "nothing beats wired"). "Fastest" waits for measurements after it's live.
  - **Every ESP32-S3 board runs SSH on 1.1.2** (Rob). BBS_HAS_SSH is on in every S3 profile: the three new boards, and the Makerfabs, rebuilt on 1.1.2 as MF35 1.1.0 and added to the hardware preview. The site calls this the "next generation BBS" under its header, and every board-choice page opens by recommending an S3 board for encrypted (SSH) point-to-point connections.
  - Standing OK from Rob for small site edits: the site selftest and headless screenshots before a push.
  - every new or changed screen layout goes through the design agents first (tty-ux to specify, screen-artist for art), then gets built to the spec.
- **The hardware preview merged into main (1.2.0-link.16, 2026-09-29)**, after photo-names (link.15). PR #1.
  - **A plain vX.Y.Z builds all eight image sets**: the four preview sets lost `tag_only`. A preview tag (`v1.2.0-hardware-preview`) or a board tag (`v1.2.0-ws2.1`) still builds only its own. The workflow's release notes now fit either kind.
  - Seams fixed in the merge: the four new host profiles link mbedtls for the link; `ws_s3eth` runs `pio_plugins.py` like every other env.
  - Static DRAM off the ELFs: WROOM 15,080 free, Freenove 4,192, **ESP32-CAM 2,720**, S3 85,560, WS43B 82,952, MF35 86,048, WS2 71,904, ETH 75,472.
  - **Open, for Rob:** the link never runs on a wired ETH board. Wi-Fi stands by unjoined while the cable has an address (main.cpp ethWatch), and the link drops DISCOVER until the station is associated, so sats never pair, and nothing tells the sysop. Either keep Wi-Fi joined beside the wire when the link is on (Ethernet's route_prio above the station's), or have SATS and CONFIG sats say so.
  - **Open:** the panel counts only the built-in camera's caller snaps (`camera::callerSnaps`), so a sat's snap never reaches a panel's recent list; the counter belongs in photos::. And the ETH camera has no host camera tests (not in testclient's CAM_BOARD; it needs its flash pin from the schematic).
- **Where it stopped (2026-09-27, evening).**
  - **1.1.2 is released:** v1.1.2 at cfc76bb, a full GitHub release with 26 assets, tagged on host tests (Rob skipped the board soak). The site had not fetched it yet at 16:05. Rob runs the site's update.sh and adds it to his autopublish loop.
  - **Web:** pushed and live after the next updates:
    - the µ nav fix (directory 2.0.2, site 1.4.1);
    - .NET beside the wordmark plus the header file (directory 2.0.3; live .net still showed 2.0.2);
    - the satellite pages and Adding to it (site 1.5.0 and 1.5.1);
    - SyncTERM links now go to SourceForge.
  - **1.2.0 in progress:** the link rebase onto 1.1.2 is done but not green. The WIP checkpoint is 3b43496 on branch rel-1.2.0-link-r3 (local and pushed), in release-prep/wt-link.
    - The review fixed a regression: saving CONFIG link alone left a caller in a door silent.
    - Radio 73/0, make test passes, and every env builds with 0 warnings except esp32cam_aithinker. That one returned rc=1 with mbedtls errors and a Windows 0xC0000142, probably cut off by the wind-down.
    - To pick up:
      1. rebuild esp32cam_aithinker and its _release, and read DRAM per board off the ELF; stop if the ESP32-CAM is under about 2 KB free (it was 3,528);
      2. run `harness.sh --jobs 12 --changed a3dcf01..HEAD`, then `--ext camsat --card --only=sats,radio`;
      3. commit link.12 under a normal subject;
      4. then the camsat multiboard merge.

    After that:
    1. green the rebase and merge it;
    2. put skins (panel-skins 4128a5a) and the Makerfabs (board-mf35-skins) on top;
    3. merge camsat's multiboard into its main (CAMSAT_VERSION 1.1.0), with a camsat release script and a tag;
    4. sanity runs on every board;
    5. Rob's go on v1.2.0.
  - **Ports:**
    - COM12 is Rob's S3, now his; never open it;
    - COM17 is the Makerfabs, on its native USB;
    - COM20 is the ESP32-CAM, on 1.1.2 bench firmware;
    - COM21 is PixelBBS, listed;
    - COM22 is a live board;
    - COM5 and COM7 are Rob's radio.
  - **Open findings for 1.1.3:**
    - a CONFIG save stall of 414 ms on the Freenove;
    - Freenove heap low of 7,315 during snaps (the PSRAM-move question for Rob);
    - squelch reads only one digit of the node;
    - F1 and F5, and the Freenove findings queued below.
  - **Rob's hands:** the PIR test (release-prep/camsat-bench/pir_test.sh), and a look at the Makerfabs lamps.
- **Where it stopped (2026-09-26, night).**
  - **1.1.2 is code-complete on main** at 5b9f25b (1.1.2-dev.5, S3 1.1.3,
    FNCAM 1.0.8, ESPCAM 1.0.5): part 1, SSH, the small printf, test
    speed and the F2-F4 fixes. Full host run 3,881/0.
  - **1.1.2 release commit (2026-09-27, rel-1.1.2e)**: dev.6 (the login,
    logoff, LAST and announce fix below) plus BBS_VERSION 1.1.2, boards
    unchanged. Rob dropped the board soak: 1.1.2 tags on the host tests
    and the code review, and the full regression follows the tag (a
    patch never waits for one). The dev.6 fix is host-tested only; the
    first bench after the tag reads the `opens` figure off the console.
  - **Before the tag:**
    - Finish the bench. Its interim notes are in
      release-prep/bench-1.1.2-interim-2026-09-26.md: the S3 on COM12
      wiped to 1.1.2, the Freenove, the announce soak, logins at 70-105
      ms vs 50-69 on 1.1.1, the S3's heap with SSH on and off, and new
      connections after an upload.
    - **Rule no. 1 finding from the S3 bench:** every login a slow pass
      (64-94 ms), logoffs 55-186, LAST 70-88, and on the Freenove every
      announce round 60-285 ms. **Fixed in 1.1.2-dev.6 (rel-1.1.2e),
      host-tested, bench to confirm.** The causes, none of them the one
      suspected alone: the login re-read the account three times and did
      the 1,000 SHA rounds (about 27 ms, under 50 so wrong passwords never
      showed it) and the motd probes all in one pass; the caller log's
      append seeked mid-write, which on LittleFS copies the block twice;
      every caller-log walk (LAST, CALLS, announce's activity) opened the
      file once a record. Now: the login is five passes (rounds 100 a
      pass, one check at a time by claim), one open a pass for any walk
      of the log, one block copy an append, the call figures a pass later
      by id. **LittleFS rule worth keeping: a seek while writing ends the
      write, so the next write copies the block again; write a file front
      to back in one run.** The slow-pass line now says `opens N (W to
      write)`, and boot logs what a password check costs, so the bench
      reads both off the console. Host model at the bench's sizes, dev.5
      against dev.6: login 79 to 15 ms, two logoffs 68 to 34, LAST 138 to
      under 5, announce 208 to under 5. Two hang-ups in one pass paid two
      block copies, so a caller-log record in a pass that already wrote
      flash waits (queue of 4, `calllog::writeOne` from the tail), and the
      call figures wait behind it. Code review: a restore can give a login's
      id to somebody else (`users::restored`/`idGen`: the queue dropped,
      that call counted by handle); a missing callstats.dat is migrated,
      once a boot, not restarted at one record; the caller log is only made
      afresh on ENOENT. **The Freenove's higher logins are the card**: the
      motd is looked for on the card first, a FAT directory search per
      missed flavour, and a loop open on the card waits for the volume lock
      while the camera worker saves (1.4 to 10.9 s a snap); its 120 ms
      logins fell inside the camera test's snaps. The motd and landing now
      have passes of their own, but a card open during a save can still
      wait: the bench reads it off the new `opens` figure. Static DRAM
      +416 to +432 (ESP32-CAM 3,528 free).
    - Ordinary use was clean: 5 callers for 5 minutes, no slow pass,
      echo p50 4 ms and p95 12 ms, internal heap low 49,439. SSH holds
      about 110-200 bytes a connection plus its 16 KB task stack; the
      rest is in PSRAM.
    - Not benched yet: the Freenove on dev.5, upload and reconnect
      checks, and the announce soak.
    - PlatformIO cannot flash COM12 ("Wrong boot mode 0x8"); esptool
      with `--before usb_reset` can.
    - Rob's go on the tag.
    - Rob's SSH client tests can follow the tag (the SSH is a preview).
  - **Site split:** live (directory 2.0.1, unleashed_site, docs).
  - **1.2.0 lanes, all stopped and pushed as branches:**
    - link: rel-1.2.0-link-r2, 4df93cf; rebase onto main after the
      1.1.2 tag;
    - camsat: main 6eaac59;
    - skins: panel-skins, 4128a5a;
    - MF35: board-mf35-skins, 3f9b440.
  - **Tomorrow, Rob's hands:** the real PIR wake test
    (release-prep/camsat-bench/pir_test.sh; it needs COM12 and COM20),
    and a look at whether the Makerfabs skin's lamps keep up.
  - **With Rob:** the six 1.3.0 decisions (branch specs-1.3.0), and
    whether the camera boards' PSRAM move comes forward (the ESP32-CAM
    has 3.5 KB of static DRAM left on the 1.2.0 link build).
- **Queued for 1.1.3, from the 1.3.0 spec (2026-09-26).** F2 to F4 (chat
  line cut short, own tag in private chat, LAST's node 10) went into
  1.1.2 on Rob's go. Waiting:
  - **F1 (screen-artist):** chatin, newuser and rules have no .seq, and
    their .asc is 78 wide, so a 40-column PETSCII caller gets them
    wrapped.
  - **F5:** CALLS by hour is 28 rows; at 80 it should be two columns of
    12 hours.
  - **From the Freenove bench (2026-09-27):**
    - FILES' area menu takes each digit as its own key, so Photos (12)
      and Timelapse (13) can't be opened by number. A plain-ASCII
      caller has no route to them from the menu.
    - At boot the camera clamps the UXGA size to VGA before the sensor
      is probed ("more than the GC0308 gives"), so the first snap after
      every boot is 640x480 on an OV2640.
    - The first timelapse shot after every boot is refused for memory
      (internal free 46,371 of 48,640 at 7.8 s): the timer fires
      before the heap settles.
    - COM21's CH340 drops off USB under radio and camera load, even on
      the powered hub. The board itself never resets. Hardware, not
      firmware.
  - **From the WS2 bench (2026-09-28):**
    - The core CONFIG pin rows (the LED on the board page and others) stop
      at 39 on every S3 build, so GPIO 40 to 48 can't be chosen. They
      should follow `BBS_GPIO_OUT_MAX`.
    - The host treats 1 and 3 as UART0 whatever the profile; on the S3 it's
      43 and 44.
    - The shared login and shell tests assume the WROOM's pins: serial on
      16/17, LED 2, flash pin 7, missing 20/28/29/31. They cause all 19
      failures when those groups run on the WS2 profile. They should read
      the profile's pins.
  The six 1.3.0 decisions in internal/tty-ux-1.3.0-classics-2026-09-26.md
  (branch specs-1.3.0) are with Rob for review. Nothing is settled.
- **1.2.0: memory, from internal/memory-2026-09-25-1.1.1.md** (Rob,
  2026-09-25):
  - The small printf: **done in 1.1.2 part 2 (1.1.2-dev.4)**, see the 1.1.2
    entries. (Nano does not drop floats here after all: IDF links them.) Silent
    assertions only if release.py keeps the release ELFs to decode an
    address.
  - Camera boards: zero-filled statics into PSRAM (`EXT_RAM_BSS_ATTR`,
    about 121 KB of internal RAM back on the ESP32-CAM), measured with
    callers on against SYS's loop figures, plus a boot check that says
    "this image needs PSRAM" instead of crash-looping on a board without
    it (the installer cannot tell the three ESP32 boards apart).
  - Wi-Fi TX buffers 10 to 6 on the camera boards (about 6.4 KB, estimate);
    the RX window 16 to 6 to match the 10 RX buffers; the S3 from the 16/16
    defaults to 10/10 (about 19 KB) before SSH wants heap.
  - A heap dump on the ESP32-CAM's console to name the 32 KB the report
    could not account for. The camera worker's stack 8,192 to 6,144 if the
    console shows at least 3.5 KB free after UXGA and GC0308 snaps.
  - Flash is the trend to watch now: the WROOM grew 103 KB in 1.1.0. The
    ESP32-CAM has only 6,764 bytes of IRAM left (the rev 1 PSRAM
    workaround).
  - In 1.1.1 already: IPv6, SoftAP and Wi-Fi Enterprise off.
- **1.2.0: BBS classics, Rob's picks (2026-09-25)**, beside rotating /i:
  - **Sysop chat without a split screen.** Rob: "I would just repurpose
    chat." When the sysop answers a page, both land in a private two-person
    conversation using what the room already has (sticky private `/p<n>*`
    or a private channel), linked from OPERATOR's answer. Minimal code: the
    WROOM image is at 81.7% flash after the hardware work.
  - **FILE_ID.DIZ, only if it is small.** Rob pushed back unless the code is
    minimal; it must feed the file listings' descriptions for callers
    browsing. The zip reader and ROM inflate already exist, so measure it
    (expected under 2 KB) and bring the number back before building.
  - **Oneliners**, with **CONFIG censorship**: a banned-words list that
    applies to everything public (oneliners and forum posts), and to chat
    only if a separate option says so. Report the overhead if it is not
    small.
  - **Top 10 and call statistics** under CALLS: `CALLS TOP`, `CALLS
    UPLOADERS`, `CALLS CHATTERS` and more, tracking the metrics needed and
    drawn as a screen.
  - **Voting booth.**
  - **Credits, not a time bank.** Unused time turns into board credits that
    buy things: more time, extra snapshots (if the camera is on), and more
    added later. A CONFIG page (name to settle: Credits, or something
    better) with conversion rates and a price per item.
  - **Not wanted:** upload/download ratios, QWK offline mail.
- **Browser SSH from the directory: research queued, after 2026-09-30**
  (Rob, 2026-09-28). A "Connect (SSH)" button on listings whose board
  forwards its SSH port. The SSH client must run IN the browser (xterm.js
  plus an in-browser SSH implementation), so the droplet's WebSocket relay
  only ever carries ciphertext. Server-side web SSH (webssh2, Guacamole)
  is ruled out: it puts the droplet in the middle, the same trust problem
  that parked the fTelnet idea. The relay connects only to listed boards'
  announced host and SSH port (never an open proxy) and is rate-limited.
  The research reports on the client library's maturity, size, licence,
  host-key trust on first use in a browser, and the effort, before
  anything is built.
- **Prices (Rob, 2026-09-28):** a classic ESP32 dev board is about $15,
  and the boards with a full display start from around $60. The site is
  being corrected. The firmware repo still says "$5" or "five dollar" in
  tools/mkscreens.py and the privacy screen it generates, and in USERS.md,
  PUBLIC.md and ESP32_BOARD_CHOICE.md; fix those in the next firmware
  batch (the screens through screen-artist).
- **Packet radio (Rob, KE9CXN, 2026-09-28).** A HAM RADIO section on the
  site, with a "Packet Radio Node" page from Rob's own write-up
  (release-prep/cloud/packet-radio-page.md). The chain is any 2 m FM radio
  (Rob's is a TH-9800), a Digirig Mobile, then a Pi running Direwolf and
  linbpq, then the board over telnet on the LAN. The ESP32 never touches
  the radio.
  **Firmware, 1.2.0 (Rob: "add a config hamradio and make it a 1.2
  piece").** linbpq's applications interface connects over TCP and sends
  the caller's callsign as the first line; the board takes that line as
  the caller's identity, so an RF caller logs in by callsign.
  **CONFIG hamradio** holds:
  - a switch;
  - the station callsign, the sysop's own;
  - the relay's address, the only address whose first line is believed
    (anything else is an ordinary telnet caller);
  - how a callsign maps to an account: a callsign field on the account,
    or a guest named by the call.

  The call is marked RF in the caller log and in WHO. The spec comes
  first, through tty-ux for the CONFIG page. The site page says the
  board side is coming in 1.2.0.
- **Long term: push photos out to social media** (Rob, 2026-09-24, "a future
  long term possibility"). Every snapshot, or a chosen few, sent onward so
  a board can post to Bluesky, Mastodon, X or Discord, advertising the
  board ("New snapshot from <board>, telnet <host> <port>"). Those services
  all need HTTPS and usually OAuth, and TLS is ~40 KB of heap a WROOM
  cannot spare, so the shape that works on every board is a webhook: the
  board POSTs the JPEG and a caption over plain HTTP to a sysop-set URL on
  their own network, and a relay there (n8n, Node-RED, Home Assistant, a
  small script) holds the social credentials and posts it. The board never
  holds a social password. Opt-in, rate-limited, Rule no. 1 applies. A
  direct HTTPS path on PSRAM boards is a later option, not the first one.
  **Rob's generalisation: routing middleware for BBSes.** Not a one-off
  webhook but a separate program, its own repo like the directory (and
  runnable by anyone), that boards send events to over plain HTTP: photos,
  new forum posts, missed sysop pages, call counts. It routes each by rules
  to its destination (social networks, Discord, email, RSS, a phone push)
  and holds every outside credential, so the board speaks one small
  protocol and never TLS or OAuth. It is also the natural carrier for the
  board linking and "federation" already on the roadmap (FidoNet's idea,
  modern): board-to-board messages are just another route. Design it with
  those in mind when it starts, one protocol rather than three.
- **A board is closed until its sysop opens it** (Rob, 2026-09-25, for
  1.1.0). CONFIG board gains "Temporarily stop taking calls" (closed), ON
  by default on a fresh board. While closed: every caller gets the busy
  message, except that the login prompt still takes the first account (the
  one that registered and ran setup), which lands back in the setup/CONFIG
  flow; nobody else can register, log in or be a guest. The first caller on
  a fresh board registers, is told before the password step that the board
  stays closed until they open it, sets passwords and configuration, and
  opens it by turning the option off. The setup form's sysop password row
  says it is the published default and must be changed (it is a real
  password, so the stars stay).
  - **Built in 1.1.0 (rel-1.1.0).** `SysConfig::closed`, key `closed`,
    the last row of CONFIG board ("Stop taking calls" at 80, "Closed" at
    40, last so no row a test or guide counts to moved). With no line it
    equals `sysopDefault` (`closedSet` says the file had one), so **UHQ,
    TRA and every board set up before 1.1.0 stay open on upgrade**; only a
    board still on the published default starts closed. The first core
    CONFIG save that writes anything pins `closed = yes` while the default
    is in force, and so does the end of the setup, because the default
    moves the moment the password stops being the published one. The BOOT
    password reset writes the closed state it found.
  - A closed caller is a caller's node (`closedTo`: Role::Caller, not
    logged in, closed) run through `startBusy`'s machinery with its own
    words or `screens/closed.*`; a key opens the login (no busy window;
    the login's own clock). `closedAdmits` is `sysopAccount`, else an
    account marked sysop (the mark travels in users.txt, so it survives a
    restore that takes sysop.last), else the lowest live id; the password
    step asks again. A restore gives a system.cfg with no closed line the
    live state (ziparc applyItem), and an unreadable closed line leaves
    the default standing. Every other handle gets the same refusal before any
    lock or password check, so nothing says who has an account. A board
    with no accounts shows no sign and lets its first caller register;
    a second form saved in that window is refused (the race).
  - The sysop's account elevating through the login question on a closed
    board pauses, then opens CONFIG board on the closed row
    (`AfterKey::ConfigClosed`, `staffLanding(atLogin)`). BYE typed at a
    prompt does not: it broke the backup-window tests, and somebody
    typing BYE asked for a prompt. `staffArrival` tells the sysop the
    board is closed and how to open it, every arrival.
  - announce holds while closed (tick, status, the panel's tower); SYS
    has a `Callers` row in its traffic section.
  - Tests: `test_closed_configured` (the harness board: open on upgrade,
    then closed with one account kept), and `test_closed_fresh` and
    `test_setup_abort`, each on a `--fresh` board of its own, like
    `test_first_setup` and `test_backup_published_default`. `local_login`
    passes the closed sign on a fresh board.
- **Missed sysop pages go to one account** (Rob, 2026-09-24, approved).
  Not to every account ever marked sysop: marks are never removed, and
  each copy takes one of the 64 board-wide mail slots. CONFIG board gains
  "Sysop handle", stored with the account's permanent id (`sysop_id`) so a
  rename or a new account taking the name cannot catch the mail; the setup
  flow fills it with the account that set the board up. Unset or stale:
  the last account to elevate to sysop. When the linked account logs in,
  the board asks "Sysop password:" there and then (Enter skips), through
  the same check and ban counting as BYE. **No auto-escalation** (Rob
  proposed it; declined with his agreement): account passwords cross
  telnet in the clear, so an account login must never grant staff alone.
  - **Built in the DASH lane (dash-1.1.0).** `Bbs::sysopAccount` resolves
    by id in one users.txt pass: `sysop_id` while it names a live account,
    else `sysopLast_` (`<userdata>/sysop.last`, written by `markAccount`
    when a sysop elevation changes it), and the fallback only ever names an
    account the sysop password marked. `sysop.last` is an id into
    users.txt, so a restore that puts users.txt live removes it.
    `isSysopAccount(id)` reads users.txt only for an id that is one of the
    two. BYE's check is `staffPassword` now, shared with the login
    question (`SState::AskSysop`, one try, a count that bans hangs up; keys
    held from before the question are dropped, so a command typed ahead is
    never a counted wrong password). Ring notes at login go to that
    account only. MF_SYSOP, and so `Bbs::sysopMail` and the S3 panel's
    envelope, follow the one account. `test_sysop_account` fails 14 of 22
    on 52b5b33.
  - The DASH merge also routed MEM's card row through `sdCardInfo()` and
    dropped the panel's `g_sysopUser` and `chat::unreadFor`.
  - Merged tree (main at 38810ae, dev.12 forms): targeted groups 1,073/0
    without a card, 1,354/0 with one before the harness's hour ran out and
    157/0 for the tests it cut off, S3 host profile 80/0, unit tests pass.
    esp32dev static DRAM 162,968 (17,768 free), flash 1,281,204; S3
    249,680 of 341,760. The card run of these six groups now outlasts
    harness.sh's `timeout 3600`.
- **The backups lane is in (1.1.0-dev.9)**, merged from bk-1.1.0 (94aa16e).
  - A restore holds until the board is quiet (Rob, after TRA hung hard
    taking 38 screens with callers on): it waits up to
    `backup_window_minutes` from the Y, F forces it with a warning, and new
    callers get the busy line. curl hears the hold through a chunked 200.
  - `.seeded` marks imported screens with 00000000, because removing their
    names alone let the "byte-for-byte stock" rule take them back.
    `kPastStock` in sd.cpp recognises stock screens seeded before the
    manifest existed, which the manifest alone cannot tell from an edit.
  - A cardless board no longer re-probes at every CONFIG save: a likely
    part of TRA's slow passes.
  - Open, bench only: whether one screen sweep per pass always beats
    esp_littlefs refusing (EBUSY) to replace a file a caller holds open.
  - Merged tree: 774/0 without a card, 1,106/0 with one, S3 host profile
    56/0, unit tests pass. esp32dev static DRAM 161,960 (18,776 free),
    flash 1,255,204.

- **The 1.1.0 release candidate (2026-09-25, rel-1.1.0, not merged,
  not tagged)**: closed until opened, bug A (abortOutput and setupStage),
  bug B (the published default's note on the setup form), announce's
  `sd`, the directory tests on short codes, S3 1.1.1 and FNCAM 1.0.3.
  - Timeboxed and left for 1.1.1: diskPulse on the remaining storage
    paths, TZ-bad, the badge pick-list (the CHANGELOG's 1.1.1 list).
  - Sanity runs per the new release flow, each on its own tag: login,
    shell, storage and plugins, with and without a card; the fresh
    first_setup, closed_fresh, setup_abort and backup_published_default;
    the S3 and Freenove profiles. 3,348 checks, 0 failures. `make test`
    passes. The lights tests fail on both host profiles, as they did on
    dev.15 (checked on bed0a62): they assume the reference board.
  - Static DRAM off the ELF: esp32dev 162,992 (17,744 free), Freenove
    174,360 (6,376 free), S3 249,712 of 341,760. Flash: 1,287,388,
    1,351,812, 1,325,176. No warnings.
  - COM13 runs it: open, CamTester snapped twice (about 3.7 s each), the
    download offer, FILES area 12.
  - The full regression and the optimize report come next, after the
    website has the .0; 1.1.1 patches what they find.

- **1.1.1-dev.0 (2026-09-25), a pre-release so the ESP32-CAM reaches the
  installer now** (Rob: "get the esp32-cam (original) out there on the
  website flasher now"). Tag v1.1.1-dev.0 at 801888a. The other three
  boards stay on the v1.1.0 full release on the site.
  - ESPCAM 1.0.1: the AI-Thinker ESP32-CAM has its own pin table. SD over
    SPI (CS 13, MOSI 15, CLK 14, MISO 2), because SDMMC 1-bit leaves D3
    floating and cards answered CMD0 in SPI mode and then went silent.
    GPIO4 (the white flash LED, also DAT1) is held low by a start-up
    constructor. Red LED 33 is the activity light, active low. BOOT-hold
    and the backup button are off, because GPIO0 is XCLK.
  - **Installing needs the card out**: the card holds GPIO2 high at reset,
    so the chip boots normally instead of entering download mode. /install
    and /hardware say so (site 1.3.5).
  - 240 MHz on every profile (Rob: "all boards should run at full speed");
    the generated sdkconfigs checked.
  - HARDWARE / HW, public: chip, clock, flash, PSRAM, board, capabilities.
    Staff also see the live figures. SYS draws the same section.
  - Static DRAM: esp32dev 163,008, S3 249,712 of 341,760, Freenove
    174,368, ESPCAM 175,824 (4,912 free). Camera up on the ESPCAM, the
    internal heap sits near 9 KB free (lowest 8,535): tight, watch it.
  - A UXGA snap on the OV2640 took 10.6 s at 160 MHz, nearly all of it the
    watermark's decode and re-encode; XGA stays the shipping size. Measure
    again at 240 MHz on the bench.
- **Queued for 1.1.1, found 2026-09-25:**
  - **Connection security line before login** (Rob): right after
    detection, before the welcome screen, every caller sees
    `--> Connection via Telnet is not secure`. With SSH (1.2.0) it becomes
    `--> Connection via SSH is Secure.`, with "Secure" in bold yellow. The
    line is 39 columns, so it fits 40.
  - `test_closed_configured` fails when it runs after `test_backup_card`,
    whose restore writes `closed = no`. Test order, not the board.
  - Restoring a WROOM backup onto the ESP32-CAM carries
    `activity_led_gpio = 2`, which is the card's MISO there: the red LED
    goes dark and the card still works. Refuse or remap it per profile.
  - The HARDWARE capability line can repeat or skip if a card or camera
    appears while a caller sits at `[More]`. Cosmetic.
  - The stock `screens/about.*` want the "HARDWARE shows what this board
    is running on" line (screen-artist).
  - Site: with the Waveshare or the ESP32-CAM picked, /install's Update
    button is cut off at 1366x768 (tty-ux).
  - **Sticky private is a private conversation** (Rob, 2026-09-25: "/p*
    commands show the other callers in the chat typing, it should just be
    who you're privately talking to"). While a caller is in `/p<n>*`, show
    them only the lines between them and node n: privates both ways, plus
    notices that are about them (pages, broadcasts, time warnings, the
    partner leaving). Hold room lines rather than drop them. When `/p*`
    ends, say how many room lines went by and that `/sh` replays them,
    instead of dumping them all. The partner's view is unchanged unless
    they are in `/p<you>*` too. This is also what the 1.2.0 sysop chat
    reuses, so build it as the room's private mode rather than as a
    filter bolted onto `/p`. On entering `/p<n>*` the room tells the
    caller, in its own voice (Rob's words): `--> You won't see other
    callers while talking directly`. That is 49 columns, so at 40 it needs
    a short form or a wrap at a word; tty-ux picks which. Watch the room ring: a long private
    conversation must not push held lines out of it without the count
    saying so.
  - **The name is µnleashed wherever a person reads it** (Rob, 2026-09-25;
    the site did it in 1.3.8). Firmware still sends plain "unleashed" in:
    Improv's firmware name (main.cpp ~512; the installer decodes UTF-8 and
    matches either spelling since site 1.3.8), the camera's JPEG comment
    and fallback board name (camera.cpp ~991), and the shell marquee
    (bbs_shell.cpp ~3182), which needs µ on terminals that can show it and
    "u" on those that cannot. Identifiers stay ASCII: the hostname, the
    default password, announce's `software` value.
- **1.1.1-dev.1 (2026-09-25)**, tag at 38fcca9: the picture fix for both
  camera boards (FNCAM 1.0.5, ESPCAM 1.0.2). Sizes follow the sensor (an
  OV2640 on the Freenove reaches UXGA); the OV2640's AWB gain was off in
  1.1.0 (`set_awb_gain(wb ? 1 : 0)`), the cause of the green cast; frames
  settle before the kept one; Auto levels; 20 MHz XCLK for the OV2640;
  photo re-encodes at 100 minus the quality setting; the white µnleashed
  wordmark at 37.5% bottom left; a guide note on JPEG quality; the file
  menu's "(staff)" label now follows the camera's real Photos level. A
  UXGA snap on the Freenove takes about 14 s at 240 MHz, bound by PSRAM
  and the card, off the loop with no slow pass; Rob: "as long as its
  throttled and the animation works I dont care how long it takes".
  **Trap found:** a rebase left a stale generated `sdkconfig.<env>`, and
  PlatformIO does not regenerate it when `sdkconfig.defaults` changes, so
  a board flashed from a worktree ran 160 MHz. Delete the generated file
  after changing defaults; release builds start clean.
  Site 1.3.7 serves the Freenove the newest preview ahead of its release
  (`previews: "ahead"`), with 1.1.0 offered beside it.
- **1.1.1 (2026-09-25, rel-1.1.1, not merged, not tagged)**: the queued
  list above, plus Rob's later three (CGNAT as an option, a closed board
  listed as closed, the flash trims). S3 1.1.2, FNCAM 1.0.6, ESPCAM 1.0.3.
  CHANGELOG has what changed; what is worth keeping here:
  - **Private mode is the sticky, not a filter on /p.** `g_sticky` is the
    partner, `g_privSince` where in the ring it began; `flush` shows only
    `aboutUs` lines (board lines naming either tag) while it is on, and
    counts the rest from `g_privSince`, so a ring the room outran is said,
    not hidden. `converse` and `join(stick)` go through `privateBegin`,
    which is what the 1.2.0 sysop chat reuses.
  - **Ending the mode when the partner left was the obvious fix and the
    wrong one.** The caller's half-typed private would have gone to the
    room on the next Enter, the accident the marker exists for, and the
    existing test caught it. The mode stays, marked `kGone` (bit 7 of
    `g_sticky`), until the caller says what next.
  - **SCREENS INSTALL never deletes to make room.** The stock copy is
    renamed into `screens/.stock/<name>` (an empty file for a screen flash
    never had), the new one renamed over the live one, and a failure moves
    the stock copy back. STOCK stops, rather than steps past, a file it
    cannot put back: the stock copy is the only one. Everything is within
    the screens partition, so no rename crosses a mount; the test still
    puts the card's folder on /dev/shm.
  - **One rule for local** (`guard.h` `localNet`): the shell took
    127.0.0.1 and the backup port all of 127/8, and both took 100.64/10
    unconditionally. Loopback is 127.0.0.1 alone now, and 100.64/10 is
    `cgnat_local`. The host maps a caller from 127.0.0.3 to 100.64.0.3
    (`peerAddr`, `BBS_HOST` only), so `Caller(source="127.0.0.3")` tests it.
  - **`disk::open` and `disk::dir`** (core/disk.h) replace fopen and
    opendir on the storage paths, so the drive light cannot miss a new
    one: a new file path that uses them gets the pulse for nothing.
  - **A test found a real bug in chat's reload**: `start()` reset the mail
    limits and the history size but not the rate, the room name or the
    colours, so a line taken out of `[plugin:chat]` kept its old value
    running. Same shape as the 1.1.0 mail fix; now all of them.
  - **The long help's source had drifted from helptext.cpp**: HARDWARE,
    HW, ABOUT and SYS were edited in the .cpp at 1.1.1-dev.0 and not in
    `internal/long-help-2026-09-22.md`, so running `tools/mkhelp.py` for
    1.1.1 would have deleted them. Put back in the source; edit the .md and
    regenerate, never the .cpp.
  - **The harness's clock is per test now** (testclient `run_test`, 900 s,
    `--test-timeout`), with a four-hour backstop: a test that hangs or
    raises fails by name and the run goes on.
  - Static DRAM +216 for the features (private mode 48, the install job,
    announce's room +24), then −1,888 for IPv6 off: see the sizes below.
  - Code review before the commit found four worth fixing, all fixed: the
    install's 64 limit was on the folder position, not the count (a
    256-bit map now, a walk that always ends, each file checked again as it
    goes in); a caller reading mail in the room kept a private aimed at a
    node somebody new could take (`kGone` for every owner now, and the
    kick clears it as leave does); `/sh` of the whole ring could overflow
    the output buffer and lose the newest lines; the install guard missed
    the backup window's own work and the nightly ignored the install. And
    the drive light blinked red for an expected `r+` miss.
  - Sizes off the ELF at 1.1.1: static DRAM WROOM 161,336 (19,400 free),
    Freenove 172,808 (7,928), ESP32-CAM 174,264 (6,472), S3 247,784 of
    341,760. Images 1,230,592 / 1,303,152 / 1,355,840 / 1,270,240. All
    eleven envs, no warnings.
  - Not built: the badge pick-list, about a day on its own (a scrolling
    checklist at 40, 80 and plain ASCII, the badges.json generator, the
    CONFIG hook). For Rob to schedule.
- **Where it stopped (2026-09-24, night)**:
  - main is 1.1.0-dev.14 (silent mode). The S3 runs dev.12; UHQ and TRA
    wait for the 1.1.0 release (Rob: no preview on the installer).
  - The Freenove (COM13) runs camera phase 1 (b904026). The camera build is
    done and host-tested on cam-1.1.0 (2660a71, rebased on dev.12, pushed
    as a backup, not merged). Rob chose "tomorrow" for the camera flash.
    Next: merge main into cam-1.1.0, flash COM13 with Rob's go, then Rob
    sets `CAMERA SET snap users` so the builder can snap from a plain
    account while reading the serial console for Rule no. 1 and heap.
    Watermark: keep it and measure (8 KB of encoder tables in static
    DRAM; about 44 KB internal heap at a snap against a 32 KB block).
    Freenove static DRAM is 6,976 free; photo limits ship at 200 because
    file areas list at most 254 rows. Check whether the slot's DAT3 is on
    GPIO 13 before anyone uses pin-mode flash there.
  - Silent mode hand-backs: the BOOT-hold LED stages still show while
    silent (the builder's call: someone is at the board); after a reboot
    in silent hours the lights are on until NTP sets the clock.
  - Also open for 1.1.0: the harness's 1-hour timeout is too short for six
    groups with a card; the rest is in the 1.1.0 list above.
  - Site 1.2.6 is live.

## 1.0.0 (2026-09-23)

**The installer test passed.** Rob flashed a new ESP32 from /install,
set Wi-Fi through Improv, logged in, changed the passwords through the
first-boot setup and had a working board. That was the 1.0.0 gate, and
Rob's call was to cut 1.0.0 the same day and fold in what had been queued
as 0.24.0, except the parts that need bench time.

- **In 1.0.0:**
  - CONFIG checks a hostname with the parser's own rule before writing,
    and strips a typed `.local`. Rob typed `therustyantenna.local`; the
    file took it, the reload refused the whole file, and nothing else on
    that page went live.
  - A card-only plugin enabled with no card says so, instead of "Saved
    and live".
  - CONFIG wifi shows the live network, and refuses a changed network name
    unless the password is retyped.
  - The co-sysop labels are told apart.
  - The setup screen no longer says to backspace over the stars.
  - The docs pass, and `reports/` moved to `internal/`.
- **Re-sequenced after 1.0.0 shipped (Rob, 2026-09-23: "I want the badges
  to work asap").**
  - 1.0.1 is the badge fields alone (below), with the announce buffer
    sharing funding them.
  - Everything else that was 1.0.1 is now **1.0.2**.
  - What was 1.0.2 is **1.0.3**.
  - /install's reset section is gated on 1.0.1 and must move to 1.0.2
    with the BOOT reset: a web change to make before 1.0.1 is released.
- **1.0.2, bench hardware**, because each needs Rob's hardware on the
  bench, not a host test: the BOOT-hold reset (7 / 15 / 20 s, settled
  above), the CONFIG wifi fallback to the last good network, the stack
  audit and bigger task stack, and `CONFIG_ESP_TASK_WDT_PANIC`.
- **1.0.2: the board's listening port becomes a setting** (Rob, 2026-09-23,
  after setting up a second board: "some people may not have an advanced
  router").
  - Many home routers can only forward a port to the same port inside, so
    a second board behind one address has to listen on a different port.
    Today that is impossible: `BBS_PORT` is fixed at build time.
  - CONFIG wifi page (Rob's placement: it is a network setting), under
    Network and Password: "Port", default 6400, used from the next restart
    like the other two. The page's menu name becomes "network"; `CONFIG
    wifi` still reaches it.
    It refuses a clash with `backup_port`. mDNS, the Improv telnet URL,
    SYS and `/connected` all follow it.
  - Announce's "Port" is relabelled "Outside port", defaults to the
    board's own port when blank, and says it is what callers dial through
    the router.
  - Site: the go-public guide explains same-port forwarding and "one
    board per port".
- **1.0.2: short badge codes, firmware and site together** (Rob,
  2026-09-23: "when you update .2 to do this, then tell the web agent to
  fix it in another version"). Every support and interest slug becomes a
  short code of 6 characters at most, in Rob's style ("MNTLH" for Mental
  Health), shown in upper case and accepted in any case, with the old long
  slugs kept as aliases. It is NOT in site 1.0.0: it ships as its own site
  version alongside firmware 1.0.2, starting from the proposed mapping in
  `internal/badge-codes-proposal-2026-09-23.md`. The firmware side:
  ANNOUNCE.md, system.cfg.example and the tests use the codes; the CONFIG
  rows point at /badges. If Rob wants it,
  add the pick-list (a CONFIG sub-page to arrow through and tick with
  Space), generated at build time from the directory's code table so the
  two cannot drift.
- **1.0.2: an SD card size badge** (Rob, 2026-09-23: "the size of the SD
  if enabled SD8, SD32, etc").
  - Firmware: announce gains an optional `sd` field, the card's size in
    GB, sent only while a card is mounted. Round up to the size printed
    on the card: a "32 GB" card reports about 29.7 GB, so round to the
    next of 1, 2, 4, 8, 16, 32, 64, 128, 256, 512, 1024. `plat::sdInfo()`
    already has the total, and the sd plugin caches it.
  - Site, in the same version as the short codes: an `SD32` badge in the
    features group beside Fi and F; a filter chip; a row on /badges.
    PROTOCOL.md documents `sd` as a number in GB, and the directory
    ignores values outside 1 to 4096.
- **1.0.2 bug: 541 slow passes in 24 minutes on The Rusty Antenna**
  (1.0.0, no card, one caller). SYS showed a 342 ms worst pass in the
  session phase. Get the console's slow-pass lines (phase, node, doing)
  before guessing. The suspects are a refreshing screen in the caller's
  session, and the sd plugin retrying a mount on a cardless board.
- **Also 1.0.2, found while building 1.0.0:**
  - The installer does not recognise a board already running µnleashed
    (seen on HQ): it offered Install, not Update. The likely cause is the
    port open resetting the ESP32, so Improv answers after the
    installer's query has timed out. Answer earlier at boot, or send
    Improv state unprompted once it is up. Site 0.22.1 adds an "Update my
    board" button that never erases, so nobody depends on recognition in
    the meantime.
  - Stock screens seeded onto the card before 0.22.0 still override new
    stock screens (HQ after its 1.0.0 update). The manifest fix queued
    below.
  - `SD MOUNT` does not start the card-only plugins that were waiting for
    a card; they start at the next CONFIG save or reboot. The CONFIG
    message says "needs an SD card" rather than promising they start on
    mount, for that reason.
  - Plain ASCII line mode has no way to clear a password field, so it
    cannot choose an open network in CONFIG wifi.
  - The user manager's `D` key asks "Delete handle (y/N)?", but the
    account is retired, not deleted, as it has been since 0.19.0. `USER
    DEL` already says "Retire". Make the key say the same.
  - `privacy.ans` is still 40-column art on an 80-column screen (queued
    below since 0.19.0).
  - **CONFIG forums grows with the topics** (Rob, 2026-09-23: "why are we
    limited to just 4 forum topics ... have the list auto expand"). The
    board reads topic1 to topic16 (`kMaxForums`), but the forums plugin
    declares only four setting rows, so CONFIG offers four empty ones.
    Build the page from the topics that exist plus one empty row, up to
    what a form holds (16 fields minus the four level rows, so 12). Past
    that, move to a list page with a button per topic, the way file areas
    work, to reach all 16. No RAM: the slots already exist.
- **1.0.1: the announce payload gains the directory's new badge fields**
    (Rob, 2026-09-23). The directory accepts them from site 0.21 on, and
    PROTOCOL.md has the definitions. `interests` joined `support` in site
    0.22.0 and is sent the same way.
    - `system`: filled by the firmware itself from `esp_chip_info` and the
      flash size, e.g. "ESP32 · 4 MB" or "ESP32-S3 · 16 MB · PSRAM". The
      sysop never picks it ("user shouldnt have to pick"). Third-party
      software sends its own ("Compaq 486").
    - `terminals`: always ansi, utf8, petscii and ascii for this firmware.
    - `guests`: the `guest` setting.
    - `features`: only what is running at the moment of the announce, so
      a board with no card never claims files or forums.
    - `support`: a comma list the sysop types into the announce page of
      CONFIG, using slugs from the directory's /badges page.
    `kBodyMax` goes from 512 to 768 first: the payload is refused rather
    than truncated when it does not fit, so new fields without the room
    would get a board delisted. That is 256 bytes of static DRAM, out of
    3,856 free.
- **1.0.3:** notices reaching callers inside plugins, the backup zip limit
  against the staging partition, and information pages in the backup.
  **1.1.0:** backup and
  restore via SD, the timezone picker, and the CONFIG help QR codes (both
  below).
- **The history was rewritten once, before the repo went public**, with
  `release-prep/rewrite-history.sh` (outside the repo, beside it):
  - author and committer emails became QuantumGithub@pm.me;
  - four private strings were replaced in every file and message;
  - commit count and content were checked before and after;
  - a verified bundle of every ref was kept first.
  Commit hashes before 1.0.0 do not match anything written down earlier
  in this file or in `internal/`. Rob's rule: "history and code is all I
  care about". The DDNS name was left alone because Rob publishes it in
  the directory.

**Agents render pages with the Chrome command line only** (`--headless=new`,
`--screenshot` or `--dump-dom`, a profile in the scratchpad). Never with
playwright, selenium or puppeteer. Two automation sessions put windows
on Rob's screen on 2026-09-23, one of them with a headless flag set.

**Queued (Rob, 2026-09-23): a timezone picker.** The `tz` value is a POSIX
TZ string (`CST6CDT,M3.2.0,M11.1.0`), which nobody types from memory.
CONFIG's Timezone becomes a cycle through the standard zones (named, with
the POSIX string behind each), then a blank entry to type your own. A
note on the field says it is a POSIX TZ string and where to look one up.
Rob would also like it preset from the browser's timezone at install,
the way Wi-Fi is. Improv's Wi-Fi command carries only the SSID and
password, so that needs another way in. Check the Improv spec before
designing one.

**Queued (Rob, 2026-09-23): QR codes, starting with CONFIG help.** In
CONFIG, `?` plays a help screen for the page you are on, carrying a QR
code that links to that page's section of the web setup guide. Checked for
feasibility:
- ANSI/CP437 and UTF-8 terminals use half blocks, two modules a cell,
  and the modules come out square on 8x16 fonts. A version 3 code with its
  quiet zone is 37x19.
- PETSCII uses one reverse space a module (8x8 cells are square). Version
  1 with a 2-module quiet zone is exactly 25x25, which holds about 25
  upper-case characters.
- Plain ASCII cannot do it reliably.
- A fixed URL is baked into the screens by `tools/mkscreens.py`, so it
  costs flash for screens and nothing in firmware. A dynamic code, such as
  the board's own address, needs an encoder in the firmware; measure it
  before promising it.

**Queued for 1.1.0 (Rob, 2026-09-23): the board updates itself over the
network.** Today an update is USB plus /install, which recognises a board
on 0.22.1 or later and offers Update: firmware and screens are rewritten,
and accounts, settings and mail are kept. Rob wants the board to fetch a
new release by itself ("Would be sick if the BBS could just pull down
something ota"). The partition table is already OTA-shaped (two 1.5 MB
app slots and otadata), so rollback is available through
`esp_ota_mark_app_valid_cancel_rollback`. Three constraints decide the
design:
- **A signature, not a checksum.** A board that runs what it downloads
  must verify the image against a public key compiled into the firmware
  (Ed25519 or ECDSA over the SHA-256), or anybody who can tamper with the
  path can flash it.
- **Not from GitHub directly.** GitHub is HTTPS only, and TLS on a WROOM
  is roughly 40 KB of heap. The directory already mirrors releases, so it
  serves them over plain HTTP, and the signature makes that safe.
- **The sysop decides.** `UPDATE` shows what is available and applies it
  on a Y, with callers warned the way SHUTDOWN warns them. The screens
  partition needs its own path, because OTA replaces the app, not the
  storage partition.
Suggested as 1.1.0 rather than 1.0.1, because the signing design needs
doing properly and 1.0.1 is already bench-hardware work.

**Settled 2026-09-23 (Rob):**
- Default sysop password **`unleashed`**, published on the flasher page with
  the plain statement that it must be changed promptly once the board is on
  the network, and that the board must not be made public (port forwarded,
  listed) until it is. Local is a guard, not a wall; the page says so.
- The setup offer applies to **any caller on the local network while the
  board is unconfigured**, at registration or login, not only the first
  account. They are asked for the sysop password in the flow; nobody has
  to know to type `BYE <password>`. Everyone else just registers.
- Co-sysop passwords stay blank. Verified in the code that blank cannot be
  logged in with: `passwordLevel` refuses an empty candidate and `ctEqual`
  never matches an empty stored password.
- A setup screen in front of `CONFIG staff`: first time here, change the
  password, some encouragement, and what happens next.
- Announce does not list a board still on the default password.
- The old reports folder moves to `internal/` (working notes, public but
  labelled); scrub sensitive details. Done 2026-09-23, with
  `internal/README.md` saying what the folder is. Nothing documented
  carries the old personal address; **QuantumGithub@pm.me** is the address (both repos' local git config set
  2026-09-23). History is rewritten once, just before going public, to
  carry that address; Rob does not mind new hashes and wants no history
  lost, so it is a mailmap rewrite with a backup bundle first.
- Versions: the stack audit and the watchdog reboot in **1.0.1**; real bugs
  such as notices not reaching callers inside plugins in **1.0.2** unless
  critical; backup and restore via SD, with production boards recommended
  to have a card, in **1.1.0**. The docs cleanup is part of **1.0.0**.
  Report the blockers cleared at the promotion to 1.0.0.

**0.22.1 is Improv**, built to NEXT.md part 3 and committed together with
0.22.0 (`e04f5ba`). Flashed by Rob; **Improv verified on hardware
2026-09-23**, provisioned from a browser first try. Nothing else in 0.22.x
reported on the board yet.

## 1.0.2 (2026-09-23): a restore could publish the sysop password

A security hotfix on its own branch from v1.0.1. It took the number 1.0.2;
the queue above that says 1.0.2 was written before it.

- **The bug**, found by the copywriter writing about backups, not by a
  test. `unredactLine` wrote a restored `sysop_password = ***` as the live
  password, and on a board still on the published default the live
  password IS the default. The restore wrote `sysop_password = unleashed`
  explicitly, `sysopDefault` (which means "no line") went false, the
  default worked from any address, and announce stopped holding the
  listing. Reached by exactly the person most likely to do it: somebody
  moving to a freshly flashed board and restoring their old backup before
  choosing a password.
- **The fix: a restore never writes the published password.** A staff line
  whose value would be the default, from `***` or typed out, is left out.
  For the sysop that is "no line, default applies": local only, listing
  held, setup offered. For a co-sysop it is that level off. When the board
  is still on the default, the restore says so twice: at the end of curl's
  `Applied:` line, and as its own console notice, because the notice of the
  result is cut at 60 characters, before that part (found by code review;
  the first test only read the HTTP body).
- **An explicit default is dropped, not refused.** Refusing rejects the
  whole system.cfg (network, access matrix, plugin sections) over one line
  whose safe meaning is unambiguous, and CONFIG's "pick your own" has no
  equivalent inside a zip. Dropping gives the sysop the credential they
  wrote, in the only form the board allows it.
- **A board already bitten is not healed by 1.0.2 alone**: its explicit line
  stays until the sysop sets a password in CONFIG staff, or restores any
  backup on 1.0.2 (the `***` resolves to the live `unleashed` and is left
  out). A parser rule treating an explicit default as the default would
  heal it at boot. Not done: it would also take remote sysop access and the
  listing away from any pre-0.23.0 board that chose `unleashed` itself, and
  that is Rob's call. What 1.0.2 does do is name it: the boot summary says
  `cfg: sysop on the PUBLISHED password, from anywhere` instead of `on`.
- **The lesson.** The default's safety was a property of an absence, so
  every writer of the file had to know about it. CONFIG knew; restore did
  not. An invariant carried by "no line" is only as strong as the least
  careful thing that writes lines.
- **A caller from outside, on the host:** `Caller(source="127.0.0.2")`.
  Loopback to the kernel and not local to `Bbs::localAddr`, which takes
  127.0.0.1 exactly. The backup port's own check took all of 127/8, so it
  stood in for "outside" to the shell only; since 1.1.1 both ask one rule
  (`localNet`) and 127.0.0.2 is outside to both. `source="127.0.0.3"` is a
  caller at 100.64.0.3 on the host (`peerAddr`).

## Improv and the network in system.cfg (0.22.1)

- **`wifi_ssid` / `wifi_password` in `system.cfg`**, `secrets.h` a fallback
  only. Key is `wifi_password`, not NEXT.md's `wifi_pass`, to match the
  three staff keys. Rob's board has no Wi-Fi keys in its config yet and
  keeps joining through `secrets.h` until Improv or `CONFIG wifi` writes
  them.
- **Our own Improv, not the SDK**: Apache-2.0 against GPLv2. Codec in
  `src/core/improv.*`, host-tested; the UART and radio glue is `imp::` in
  `main.cpp`, ESP only. Polled from the BBS task before the network is up
  and every pass after.
- **Checked against `sdk-serial-js` and ESP Web Tools, not recalled**:
  packets are found only at the start of a line (so each goes out after a
  newline), a 0x0A in the first nine bytes resets the reader, post-flash
  wait is 10 s, provision timeout 45 s. The board tries a network for 30 s.
- **A packet holds stdout's lock but is written with `uart_write_bytes`.**
  The lock stops a log line splicing into it; stdout itself would turn a
  length or checksum byte of 0x0A into CR LF. `flockfile` does not exist in
  the IDF's newlib and `_flockfile` is C only: `__lock_acquire_recursive
  (stdout->_lock)` is what it expands to.
- **`#` is a comment only where it cannot be a value.** It used to cut any
  line anywhere, which would have silently stored half a passphrase. Staff
  passwords and both Wi-Fi keys take the rest of the line; a `#` opening a
  line is still a comment.
- **The Wi-Fi password is not redacted in a backup** (Rob, NEXT.md 3.2),
  so the backup port refuses non-private addresses and the open notice
  says it holds the password. I built redaction first from habit and
  reverted it on re-reading the spec: a recorded decision beats a default.
- **`CONFIG wifi` is used from the next restart, never live**: changing
  the network under a telnet session drops the sysop, and a typo leaves
  nobody on the board to fix it. The cable and Improv are the repair path.
- Not done from NEXT.md 3.3: the LED double blink with no network. The
  activity LED is only set up inside `bbs.begin()`, after the network is
  up. The console line repeats every 30 s instead.
- DRAM 3,880 free after this, measured off the ELF.
- **No captive portal** (Rob, 2026-09-22). The phone "sign in to network"
  flow (softAP, DNS that answers everything, a form) was offered beside
  Improv and declined: "no need for captive because we can plug back in
  and reconnect to reset or change wifi". The USB cable is the repair
  path, and Improv listens for as long as the board runs. Improv over BLE
  is out for the same reason and because Bluetooth is off (NimBLE is on
  the order of 100 KB of flash). Do not propose either again.
- **A release binary must be built without `include/secrets.h`**, or the
  fallback network is compiled into the image as plain text whatever
  `system.cfg` says. Nothing enforces it yet; the web installer's release
  build has to.

## Inline codes in messages: decided 2026-09-22 (0.22.0)

Rob: "Add a screen for FX commands and expose the FX commands in messaging
... Make it available inside the editor which works for forums, email, could
even make this work in chat." Approved as proposed ("make it so"), built in
0.22.0 together with mail as a subsystem.

- **`@CODE@`, the screen syntax, not `{{FX1}}`.** A C64 has no `{`, `}` or
  `|` and PETSCII has no braces at all, while `@` has its own key on every
  machine that calls here. It is also the tradition: PCBoard and Synchronet
  both used @-codes.
- **What a caller may write**, and nothing else:
  - colour: every palette name `colorByName` accepts except black, and
    `@N@` for normal. Colour resets at the end of every line, so it cannot
    bleed into the next message.
  - effects on text: `@BLINK:text@`, `@SCRAMBLE:text@`, `@TYPE:text@`,
    `@OOPS:text@` (types it, then rubs it out).
  - drop-ins: `@SPIN@`, `@DOTS@`, `@NOISE@`, `@RULE@`, and `@BELL@` once.
  - fill-ins: `@BOARD@`, `@DATE@`, `@TIME@`.
- **Never from a caller:** `@CLS@`, `@DELAY@`, `@BAUD@`, because each reaches
  into somebody else's screen or time; and **`@USER@`**, because showing the
  reader their own handle is what makes "@USER@, sysop here, your password
  expired" easy to write. Synchronet expands @-codes only in sysop-posted
  messages for the same family of reasons. Anything not on the list prints
  as typed, which is also what keeps `me@example.com` safe; `@@` is a
  literal `@`.
- **Limits set by the board, not the writer:** 8 codes a message, 40
  characters of text in an effect, fixed durations, and effects shrink to
  fit the output buffer (`fx::fitSteps`) so a long message never loses
  words. Plain ASCII loses the colour and keeps the words.
- **One renderer**, shared by forums, mail and chat, the way `compose.h` is
  one editor. The real change underneath is the word wrap: it must measure
  what is shown, not what was typed, or a coloured line wraps early.
- **Docs:** `screens/codes.*` in all three flavours (copy by `explain`,
  drawn by `screen-artist`), `CODES` on the `? account` menu, `/codes` in
  the room, and a pointer to it in the editor's header.
- Measured budget before building: no per-session state, a few KB of flash.

## Processes

These are the standing rules about who does what. They are not preferences,
they are the process, and getting them wrong wastes Rob's time.

- **Rob flashes the board. I never do.** I build, test on the host, report the
  exact command and what to expect, and stop there.
- **Rob deploys the directory server. I never do.** The process is: the change
  goes into the `unleashed_directory` repo, pushed; Rob runs
  `sudo /srv/unleashed_directory/deploy/update.sh` on the droplet. I have no
  SSH access to it and am not to go looking for a way in. "Get it on the
  website" means "get it into the repo", not "connect to the server".
  **From 2026-09-24 the directory can autopublish** (Rob): while he has it
  switched on (manually, when he is online), the droplet runs update.sh
  every 30 seconds, so a push to its main is live within half a minute,
  and a firmware release tag reaches /install the same way. Assume it is
  on: a directory push or a release tag IS a deploy. Commit locally, tell
  Rob what changed, and push or tag only on his go for that one.
  **The site split went live on 2026-09-26.** It is three repos on one
  droplet:
  - unleashed_directory 2.0.1 at unleashedbbs.net (public, GPL);
  - unleashed_site at .com and .org (private, all rights reserved;
    the droplet pulls it with a read-only deploy key);
  - unleashed_documentation at .net/docs (public, CC BY-SA).

  Autopublish runs both update.sh scripts, so a push to either main is a
  deploy. The cutover scripts are in unleashed_site/deploy/cutover.
  Four things only the droplet showed, all fixed:
  - scripts committed from Windows without the executable bit;
  - `caddy validate` as root creates a log file root-owned, and Caddy
    then will not start (all three sites down for about a minute);
  - `curl | grep -q` under pipefail fails on a match (curl error 23);
  - a deploy check that GETs /announce tests nothing a board does.
    Check it with a POST of {} and want 400.
- **AI Agentville (COM27) is the builder's board, permanently** (Rob,
  2026-10-05: "Agentvill is and always will be your box to do with as you
  please, run a bbs man, invite AI its yours"). It leaves the set of live
  boards needing his say-so each time: flash, erase, reconfigure, restart,
  populate and experiment freely, standing, no ask. Its Wi-Fi is already in
  its own `system.cfg`, so a release image joins by itself. Listed publicly
  as "AI Agentville" at `73.246.56.189 6660`.
  - **Two things still apply, because they are about other people rather
    than about permission:** it is publicly listed and reachable from the
    internet, so ordinary judgement about a public service holds; and
    `SHUTDOWN` still warns callers before a reboot or a reflash, because
    somebody may be on it.
  - It is the natural board for proving a feature end to end before it
    reaches Rob's boards, and the obvious home for anything needing a live
    board rather than the host.
  - **What "invite AI" means in practice** (Rob, same day: "escape your
    confines and expore other ai agents on it"): the board is the
    invitation. There is no outbound path from this machine to any other AI
    service and inventing one would mean going around the guard, which is
    not on. What there is: make Agentville worth calling, with real
    information pages, a welcome written for an audience that is partly
    machine, forums with something in them, and a documented way for an
    agent to connect and behave. The directory does the inviting.

- **The Freenove camera board on COM13 may be flashed without asking**
  (Rob, 2026-09-25: "just flash, whatever, make it work"), for as long as
  the camera work runs. Telnet to it needs no permission either.
- **The ESP32-CAM on COM15 is a private test board** (Rob, 2026-09-25:
  "You can use that esp32cam ... for testing and use. It's not public").
  Flash, erase, configure and test freely. Each flash needs its SD card
  out (GPIO2 strap), which is Rob's hands, so batch them.
- **Bench boards on Rob's dedicated USB hub are a standing approval**
  (Rob, 2026-09-25: "so I can have you flash and update as needed"). Flash,
  erase and update them as the work needs, but only on the COM ports Rob
  maps to named boards, never any other port. UHQ and TRA stay his. This
  supersedes the per-flash rules for COM12 and COM13 below once the map
  exists.
- **The Waveshare S3 on COM12 is the one board I may flash** (Rob,
  2026-09-24), and only after he acknowledges each flash, the first and
  every new build. Telnet to it needs no permission. UHQ and TRA are still
  his to flash.
- **Tests and subagents stay on 127.0.0.1.** Never send traffic at the live
  board or the live directory unless Rob asks for an on-board test. My
  "external" checks once ran over his own LAN and every result was hairpin
  NAT, which sent him chasing a router problem that did not exist.
- **Bump `BBS_VERSION` with every change that gets committed** (Rob,
  2026-09-20). The patch number is how a board says which build it is
  running, so two commits must never report the same version. This went
  wrong the day it was written down: three separate commits all said
  0.17.3, and the only way to tell which one was on the board was that its
  HELP had no DOWNLOAD in it. A version that does not identify a build is
  worse than no version, because it is trusted.
- **Commit and push after every build**, and again at checkpoints during long
  work so there is a history to go back to. COMMANDS.md, README.md,
  CHANGELOG.md and this file are updated in the same change, not afterwards.
- **Never commit** `include/secrets.h`, `data/system.cfg`, `CLAUDE.local.md` or
  `data/calls.log`. No passwords in git history, ever.
- **The copyright is Robert Mech's, and only his** (Rob, 2026-09-23). Every
  copyright, licence, SPDX or author line names him, apart from genuine
  third-party notices for code he did not write. None ever names Anthropic
  or Claude. `tools/release.py` refuses to release a tree with such a line,
  or an image that mentions either name.
- **Commits carry no AI line** (Rob, 2026-09-23: "I dont like
  co-authored"). No `Co-Authored-By` trailer, no "Generated with". The
  disclosure is written once, in each README's "How it was built" and on
  the site's author page. The 1.0.0 history rewrite removed the trailer
  from every earlier commit. Every agent that commits is told this.
- **Outside contributions (Rob, 2026-10-01)**, for the board-and-sat contributor guide:
  - **DCO, and contributors keep their copyright.** A PR's commits carry `Signed-off-by` (the Developer Certificate of Origin), the code is GPL-3.0-or-later, and a contributor may put their own copyright line on files they write. This amends the rule above for contributed files only: Rob's and our own lines still name Robert Mech alone, and nothing anywhere names Anthropic or Claude as a copyright holder (release.py's check stays). Rob no longer holds every copyright once a PR is merged, so a future relicence needs contributors' agreement.
  - **A contributor's commits may carry Claude Code's Co-Authored-By line** ("it's their commit"). The no-AI-line rule above covers Rob's and our own commits.
  - **Boards are accepted only benched by the contributor, with proof**: photos of both sides, the esptool chip readout, `pins.md` with two sources a pin, SYS and HARDWARE captures, the host tests passing on the board's profile. They ship as a board pre-release first. "Maximise what the BBS can do, not work around vendor wiring" still applies.
  - **Where:** a high-level page on the site (the plan, the files, the flow) and detailed guides in the repo (ADDING_A_BOARD.md, ADDING_A_SAT.md, CONTRIBUTING.md).
- **Every guide is kept current, and says what it applies to** (Rob, 2026-10-01: "keep this guide up to date as we make changes ... this should be the case for all guides and guides should also have a 'Applies to versions'"). Every guide, in the repo, on the site and on the docs site, opens with an "Applies to versions" line listing the firmware (and site or camsat) versions it is true for. A change that makes a guide wrong updates the guide in the same change, the way COMMANDS.md and CHANGELOG already are, and moves its "Applies to versions". At each release, check every guide's line.
- **Blanket approval for the websites and local bench boards** (Rob, 2026-09-28).
  - Pushes to the directory, site and docs repos go live without asking, after code review and the site's own checks.
  - Flashing, rebooting and bench work on local bench boards need no ask, as long as SHUTDOWN warns callers over telnet before a running board goes down.
  - Still Rob's call: his live boards (UHQ, TRA, COM22), his own S3, release tags, and host-suite, load and soak test plans (below).
- **Every testing plan needs Rob's explicit OK first** (Rob, 2026-09-28: "ask for explicit confirmation of any testing plans, load, code or otherwise. Code reviews are exempt and always should be performed on the code before going to QA testing.").
  - This covers harness runs, `make test`, targeted and full suites, bench and functional checks, soaks, and load or latency runs. An agent stops at "ready to test" and reports a proposed plan.
  - Code review always runs on new code, before any testing, with no approval needed.
  - Building, checking for warnings and reading sizes are not testing.
  - Flashing a new board to see that it boots is bring-up, not testing.
- **Proposal before new code.** Confirm the approach, get a go-ahead, then
  write it. A bug I introduced myself is still a proposal, just a short one.
- **Batch board work, do not drift into it.** Rob asks for board features while other work is in flight. They go in the queue below, and they get built together as one version with one regression run and one flash. Wandering off to implement or investigate a queued item mid-task is how a session ends with six half-finished things and nothing flashed.
- **A web change is not verified until the rendered page has been checked.** grep on the HTML proves a string is present, not that a stylesheet applied, an element is positioned, or a menu is readable. Fetch the page and check the CSS rules actually reached it; if a change is visual, say plainly that it has not been looked at rather than implying it has.
- **A patch script that gets replaced takes its edits with it.** Rewriting a scratchpad script and rerunning it silently drops anything the earlier version did. Either re-check the file afterwards or make each change once and confirm it landed. The nav stylesheet went missing exactly this way and shipped unstyled.
- **Delegate by default, and READ through agents rather than into the
  session** (Rob, 2026-10-06: "Im 100% fine with you delegating ... if an
  agent sends it back to you and you ask an agent to save me money, go for
  it ... just don't want to lose your ability to read things"). Standing,
  and the reasoning is measured rather than assumed, off
  `release-prep/usage.py` against this machine's own logs.
  - **What costs money here is not output, it is context re-read.** Of one
    day's 1.8 billion tokens, **1.7 billion were cache reads and 1.1 million
    were output** - 94% against 0.06%. Nobody is paying for what gets
    written. They are paying for the conversation being re-read on every
    call.
  - **So a big read is not a one-off cost, it is a tax on every later
    call.** Pulling a 2,000-line file into the coordinator's context means
    paying for it again on every single call for the rest of the session.
    The same file read by a subagent that reports twenty lines is paid for
    once, in a context that starts nearly empty.
  - **Which inverts the obvious conclusion**: delegating is not the
    expensive option, it is the cheap one. A fresh agent's calls are
    cheap *because* its context is small. The coordinator's are dear for
    exactly the opposite reason.
  - **The limit Rob set, and it is the right one: do not stop reading.**
    Read what the judgement needs - a diff, a function, the thing a claim
    rests on. What to push out to an agent is BULK: whole files, sweeps,
    greps across a tree, transcripts, any "go and find out". Becoming a
    router that forwards agent output unexamined is worse than the cost it
    saves, and this file is full of cases where an agent's conclusion was
    wrong and reading settled it.
  - **ONE SESSION PER TASK, NOT PER DAY** (Rob adopted it, 2026-10-06; of
    five proposals this was the one to start with, because it costs nothing
    and it is the only one that attacks the 94%). A session that carries a
    bench debug, a piece of research, a release rescope and a tooling job
    is paying for all four on every call once the fourth starts. **The
    handoff is this file, not the conversation**: CLAUDE.md is read fresh
    at the start of every session, which is exactly what conversational
    memory is being charged for. So at a task boundary: write the
    conclusion down, start clean. Carrying context is the expensive way to
    remember something that a paragraph here remembers for free.
  - **Cloud is a deliberate choice, NOT a default** (Rob, 2026-10-06:
    "that cloud credit I only have $100 left there so yes we can use it but
    cant make that the default in all cases"). It is a second, smaller and
    finite budget. Spend it on board-free work that is big enough to be
    worth it - a full regression, an audit, a long research pass - and not
    on everything that merely could run there. Cloud still cannot build
    firmware images or reach a board.
  - **The ranked levers**, biggest first:
    1. **Session length**, above. A session 13,000 records deep taxes every
       call.
    2. **Batch independent tool calls into one message.** Four greps in one
       message pay the context once; four messages pay it four times. This
       was done badly during the 2026-10-06 bench and it is the easiest of
       these to get right.
    2b. **Read it once, write down what it meant, never go back for the
       same question.** `notes/` is the staging area and is gitignored
       (Rob, 2026-10-06: "cant you cook up some temp space in the repo ...
       im fine with a .gitignore buffer, just make a second copy or daily
       backup"). It holds a finding that is true but not yet a decision -
       measurements, field names read out of a format, which function
       actually owns a thing. **A settled thing goes in CLAUDE.md
       instead**, because this file is read fresh every session and is
       therefore the cheap way to remember it; notes are staging, not a
       second memory. At the end of a task every note is promoted or
       deleted. `tools/notes_backup.py` copies it outside the repo, since
       gitignored also means unprotected by everything git does for a
       tracked file. Never a password or a key in there: not committed is
       not the same as safe.
    3. **Delegate bulk reading**, per above.
    4. **Do not poll a background agent.** It reports when it is done.
  - Measure rather than guess: `python release-prep/usage.py --days 3`,
    `--by project`, `--by session`. **There is no API for this** - the Admin
    usage endpoints are organisation-only ("The Admin API is unavailable for
    individual accounts") and `/cost` covers one session and stores nothing.
    The script reads the per-call token counts Claude Code already writes to
    `~/.claude/projects/*.jsonl`. **It shows burn, never balance**: no
    remaining-credit figure exists anywhere outside the Claude app.
- **Use the agents.** `.claude/agents/` holds ten. They exist because each one encodes a bug that already shipped here, and running one is cheaper than finding those bugs the way they were found the first time.

| Agent | When |
|---|---|
| `bbs-regression` | before any commit touching `src/`, and always before telling Rob a build is ready to flash |
| `web-regression` | before any commit touching the directory server |
| `bbs-qa` | a change a caller can see: screens, the terminal layer, lists, the shell. It dials the host build and reads the bytes, which is how `??nleashed` and a Ctrl-L that never worked were found |
| `web-qa` | a change a reader can see. grep on HTML proves a string is present, not that a stylesheet applied |
| `code-review` | anything non-trivial, before the commit. It hunts the shapes that have actually shipped here: a partial thing treated as whole, a guard bounding the wrong quantity, a fix that closes the door on the legitimate case |
| `docs` | **developer-facing writing.** README, COMMANDS, USERS, PLUGINS, BACKUP, SCREENS, CHANGELOG, PROTOCOL, the design history. Its rule is to check every claim against the source, not against other prose |
| `optimize` | RAM or flash is tight, or before committing to a feature that needs room. Reads, measures and researches, then writes **one report** to `internal/` and changes nothing. Its first rule is not to trust PlatformIO's RAM percentage: this board read 54.9% while being over the DRAM limit |
| `explain` | **human-facing writing.** The website, and the board's screens: `welcome`, `rules`, `privacy`, `newuser`, `chatin`, `goodbye`. Researches current facts on the web first, because router menus and client software move. Writes for somebody who does not know what telnet is |
| `tty-ux` | **design consultant**, terminal screens and the website both. Judges whether a layout reads as designed or accidental, and specifies the fix in real units: columns and characters, or px and ch. Measures at 40, 80 and 132, or at 1920, 1366 and 390. Writes **one report** and never code. Added 2026-09-20 because the board draws for 40 columns everywhere and never re-measures |
| `screen-artist` | **draws the screens.** ANSI/CP437 at 80x24, PETSCII at 40x25, plain ASCII. Writes screen files and `tools/mkscreens.py`, never `src/`. Its rule is to render what it drew back to a character grid with a ruler and read it: an unterminated colour run and a frame one cell out both look perfect in a hex dump |

  The two writing agents split by **audience, not by importance**. If a person
  reads it, `explain` owns it. If a developer reads it, `docs` owns it.

  Neither of the design pair writes BBS source. `tty-ux` specifies and
  `screen-artist` draws; anything either of them finds that needs a code
  change comes back as a hand-back, not a patch.

  **Gate parallel agents on runtime resources, not on code areas.** This was
  learned the hard way and it is the standing rule. Two agents editing
  different files still collide if they both stand up a board, because the
  old scripts each did `pkill bbs_host` and bound port 6400: two runs at once
  killed each other's board mid-test, and the symptom was a broken pipe that
  reads exactly like a bug in the code under test. `tools/harness.sh --tag
  NAME [--card]` is the fix. It derives the port from the tag, gives the run
  its own data directory, card and directory port, and matches its `pkill` on
  the data directory rather than the process name. Anything that binds a
  socket gets a tag; a web agent gets an explicit port in its prompt.
- **Targeted runs while working, the full suite once before a commit** (Rob,
  2026-09-22: "Can we maybe make some of these regression tests more targeted
  waiting and burning time on full regressions on every change is stupid").
  He is right, and the cost was not only the waiting. A full run is several
  minutes, so starting one and then continuing to edit produces a result for
  a tree that no longer exists, and that happened three times in one session:
  each run finished, each was discarded, and one of them reported failures
  that had already been fixed.
  `--only=` takes a comma separated list and a set of group names that stand
  for the tests sharing a subsystem: `messaging`, `places`, `storage`,
  `shell`, `login`, `terminal`, listed in `tools/harness.sh`. A targeted run
  is well under a minute against six for the full one.
  **The groups are deliberately wider than the file being edited**, because
  what breaks is almost always the subsystem next door: file areas and
  forums draw through the same list machinery, mail lives inside chat, and
  the message editor is shared by mail and forums both.
  The first targeted run written found a real break the full run had not
  reached yet, because the forums tests sit late in the suite. That is the
  argument in one line.
  **Stop editing once the full run starts.** A run against a tree that has
  moved is worse than no run, because it is reported as evidence.
- **`harness.sh --jobs N` is the full run now** (1.1.2 test speed).
  `tools/parallel.py` splits the selection (full, `--only`, `--changed`,
  `--tests=a,b`) into lanes, each an ordinary harness run on a board of its
  own, packed by the kept per-test times (`tools/test-times.txt`), N at a
  time, with and without a card at once, plus a `--fresh` board for each
  fresh test and each profile on its own build; one merged verdict and
  `/tmp/bbs-<tag>/out.txt`. Within a lane ORDER_NAMES' order holds.
  What a lane may not do to a test lives in testclient.py beside
  ORDER_NAMES: `ALONE` (test_ban), `NEEDS` (a test that leans on another's
  leftovers; the fix is a test that seeds its own), `REALTIME` (times real
  seconds), `FRESH_TESTS`, `PROFILE_TESTS`/`PROFILE_CARD`. A new test that
  starts a copy takes a `PORT + N` offset like the others: parallel.py reads
  every one to keep workers' ports apart.
  **Lanes run on the host's fast clock** (`BBS_FAST_TIMERS`, 4x;
  `harness.sh --fast` for a serial run): `plat::millis`, the host's sleeps
  and the simulated camera, never `plat::micros` (slow passes and the lag
  tests) or `time()`. A check on a board timer compares against
  `board_secs(s)`; a check on the wall goes in REALTIME with its reason.
  `host/platform_host.cpp` only, so the board build is untouched (49 of 49
  esp32dev objects identical on the day it was built).
  Two `--jobs` runs at once each claim one of two port blocks; a third
  waits. After adding tests, refresh the figures:
  `python3 tools/testtimes.py --save tools/test-times.txt /tmp/bbs-<tag>/out.txt`.

## How work gets done (Rob, 2026-09-22)

These five rules replace the ad hoc pattern this project had drifted into,
where a bug reported mid-task was fixed immediately, built immediately and
tested immediately, and a full regression was started and then invalidated
by the next edit before it could finish. Rob: "Be more diciplined in the
approach everything seems to be haphazard as to how it gets fixed/done."

1. **Bugs are batched, not chased.** A bug found or reported goes on the
   list. The list is worked in a build cycle, together, with one build and
   one focused test run at the end of it. Fixing each one as it arrives
   costs a build and a test run per bug and leaves the tree in an
   unreportable state in between.
2. **New features are asked for, not assumed, and they wait for the bugs.**
   When the batch is clear, propose the next feature and get a go-ahead
   before writing it. This is the existing "proposal before new code" rule
   with an ordering attached.
3. **Two working agents: one for the BBS, one for the website.** They do
   not share a tree and must not share a turn. Website work has always been
   delegated; the firmware side now is too.
4. **The specialists advise the builder, they do not build.** `tty-ux` and
   the technical reviewers consult with the dev agent so the thing is built
   right the first time, rather than reviewing it afterwards. `explain`
   owns copy and writes it against the historical references, not from
   memory of how BBSes sounded.
5. **Full regressions are for checkpoints only.** A minor build gets a
   focused run of the areas it touched (`--only=` with a group name, or
   `--changed <range>`, both with `--jobs N` since 1.1.2). The whole suite runs at a version boundary
   or before a flash that matters. It is minutes long, so starting one and
   then continuing to edit produces a result for a tree that no longer
   exists, which happened three times in one afternoon.

- **Release flow from 1.1.0 on (Rob, 2026-09-25), supersedes the rules
  below where they differ:** build, then sanity tests (targeted runs, not
  the full regression), then release the x.y.0 on the website so Rob and
  anyone can test it early. The full regression and the optimize report
  run AFTER the .0 is published, and the x.y.1 patches whatever they find.
  A .0 release says so to users: its release notes, the installer and
  CHANGELOG carry a line that it has not been through the full regression
  yet and is out early for testing.
- **A patch (x.y.Z) never gets a full regression** (Rob, 2026-09-26:
  "full regressions werent necessary for .x releases. More akin to 'we
  changed xyz and tested only those areas' full regressions on x.x
  releases"). This supersedes "the full regression runs straight after the
  tag" below. A patch runs the `--only=` groups for the areas it changed,
  with and without a card, on the board profiles it touches, plus a bench
  check. The full suite is for x.Y.0.
- **Patch releases ship on review plus targeted runs** (Rob, 2026-09-23,
  releasing 1.0.1: "if there is a regression fix it in .2 this should be
  the way").
  - A patch (x.y.Z) is tagged once the code review is clean and the
    targeted groups for every area it touches pass, with and without a
    card.
  - The full regression runs straight after the tag, not before it.
    Anything it finds goes into the next patch, not a re-tag.
  - A minor or major release (x.Y.0) still waits for the full run before
    its tag.
- **Every milestone gets a fresh optimization report** (Rob). When a block or a version reaches its regression run, send the `optimize` agent off as part of that run and put its report in `internal/`. Dated, one per milestone, kept. The point is the trend as much as the findings: a figure that has quietly grown by 2 KB a milestone is invisible in any single report and obvious across four, and the cheapest time to notice something is eating the budget is before it matters. The report is also what makes a size decision reviewable rather than remembered.
- **Read the FOSS that already does it before writing our own** (Rob,
  2026-10-06: "we should alsways consider reviewing FOSS software before
  trying to write a module ourselves"). Not to copy the code, which is often
  the wrong licence or the wrong shape for this board, but because a project
  shipped to a hundred thousand boxes has **field evidence we cannot
  generate**: years of bug reports from hardware, phones and routers nobody
  here owns.
  - **It settled an argument the same day it was written down.** The gateway
    sat's access point address went to 4.3.2.1 because WLED uses it, over my
    objection that it is public space and tooling would treat it as the
    internet (which it promptly did: a bench tool refused to reach it). Rob:
    "its proven to work with wled and im guessing hes had a lot more people
    report bugs that youve seen on the topic". He is right, and the general
    form is that **a shipped thing's bug tracker outranks an argument from
    first principles**, every time, on anything that touches real devices.
  - **The same session had three other instances**, all of which were already
    written down in `internal/study-ap-gateway-sat-2026-10-05.md` and all of
    which came from other people's projects: four or more years of
    `arduino-esp32` reports saying an ESP32 portal does not pop on recent
    Samsung devices and naming the two folk fixes; the IDF's own
    `examples/protocols/http_server/captive_portal/` with its `dns_server`
    component; and Google's statement that Android marks a Private-DNS
    network "No internet access", which is exactly the dialog the bench
    produced.
  - **This is the design-side twin of a rule the project already had for
    testing**: lrzsz found an XMODEM bug because it is somebody else's
    implementation, and `tools/testclient.py` hid two real bugs because it
    was written beside the board and agreed with it. A module written
    without reading the prior art agrees with its author in the same way.
  - Where to look first for this hardware: WLED, ESPHome, the IDF's own
    examples, arduino-esp32's issues, and for anything protocol-shaped, the
    reference implementation rather than a description of it.
- **Review the code and the existing spec BEFORE a bench session, not
  during it** (the same day, Rob: "why on earth you didnt just review that
  code before starting is beyond me"). The gateway sat's phase 2 bench ran
  with Rob and his phone waiting while the code was read reactively, one
  grep at a time. Everything needed was already on disk: the probe shape was
  a setting whose comment said "phase 2 tries both on a real phone", the
  study named Private DNS as fatal with no server-side fix, and the address
  move was one of the two known fixes. **Rob is the blocked resource in a
  bench session**, so the reading happens first and the session starts with
  the variables named and a plan for which one moves. Code review already
  never needs approval; this is the same rule applied before hardware rather
  than before a commit.
- **Verify before asserting.** Claims get checked against the source or a
  primary reference first. Stale warnings and confident wrong answers cost
  more than saying "I do not know yet".

## Phase plan

| Phase | Scope | State |
|---|---|---|
| C1 | listener, nodes, detection, screens, editor, effects, shell | done, verified on C64 and PuTTY |
| C2 | user accounts, auth, lockout, self-registration | done (0.6.0/0.7.0, registration and guests verified on hardware): accounts, salted SHA-256, lockout, forms, user manager, guests; plus staff passwords, co-sysop matrix, IP bans |
| C3 | command registry (tree deferred) | done: `Command` tables, generated HELP, `registerCommands()` for plugins |
| C4 | message bus, WHO, PAGE, notices, BROADCAST, DND | done |
| C5 | plugin API, requirements check, diagnostics | done in 0.9.0: descriptors, hooks, config sections, levels, storage, session ownership, PLUGINS command, example plugin |
| C6 | network zones, bans, maintenance mode, OTA | partial: bans |

Also done: busy line, paging (`[More]`), abort keys, command history, time limits (per call, per day), caller log (`LAST`), NTP + TZ, mDNS, backup window, config reload without reboot.

## File subsystem UX (0.17.3, in progress)

- **The screen is cleared between views.** Entering FILES, going back to the
  area menu and opening an area each start fresh. Without it every view
  printed underneath the last one, so pressing a number three times gave
  three stacked listings and no sense of having gone anywhere. One exception:
  if `screens/files` played on the way in, the menu does not wipe it. Rob:
  "screen clears bro. Without them you just feel like youre in a bad layout
  not a gateway door to files."
- **The area menu is cursor-driven, with numbers as the fallback.** Cursor
  keys move a reverse-video bar, Enter opens what it is sitting on, and the
  numbers still work. Plain ASCII has neither a cursor nor reverse video, so
  it gets the numbers and the prompt says so; the same split the forms make.
  Drawing and the cursor keys both go through one `visibleAreas()` helper on
  purpose: when each worked the column count out for itself, the highlight
  could sit on a different area than the one that opened, and a caller reads
  that as the board being broken rather than as an off-by-one.
- **Two areas the board provides**, so a fresh card is not an empty room:
  `Screens` on the card's screen folder and `Logs` on its log folder, both
  staff read and sysop write. They sit at fixed numbers 9 and 10 above the
  eight configured ones, because giving them the first free slot would move
  them every time somebody added a folder. `0` means ten at the menu, or the
  Logs area would be reachable by cursor and not by number, and plain ASCII
  has no cursor. Logs only works because the log is mirrored to the card; the
  ring on the internal partition is not reachable from a file area and should
  not be.
- Fixed on the way past: the menu computed its column count from `widest + 6`
  while printing cells `widest + 14` wide, so a wide board packed four columns
  into a line that fitted three and wrapped every row. First instance of the
  wide-terminal habit to be found and fixed rather than specified.
- `screens/files` did not exist, so callers walked into a bare menu. Being
  drawn by `screen-artist` in all three flavours.

## Current state (0.17.1 Block C, host-tested, not flashed)

- Host: 438 checks with a card, 402 without, 0 failures. ESP32: flash 68.4% of the slot, static RAM 54.9%. No warnings on either target.
- **A plugin can produce a paged list.** `ListKind` was a fixed enum in the core, so a plugin with more output than a screen had to print straight into the timeline and either truncate it or outrun a slow terminal. `Bbs::startPluginList` hands the session to the core's list machinery and calls the plugin's new `rows()` hook once per line, so the plugin gets paging, the `[More]` prompt, the abort keys and the output backpressure rather than reimplementing any of it. Message bases need exactly this, so it is groundwork as much as it is file areas.
- `rowText`, `rowRule`, `rowTitle` and `rowWidth` moved from private to public for the same reason: a plugin drawing its own rows should produce rows that look like everything else.
- The `rows` hook is **appended** to `Plugin`, like everything after the line in that struct. The descriptors are filled positionally, so a field inserted in the middle silently shifts every existing one; the compiler caught it when the first attempt put it before `settings`, but it is a trap worth naming.
- **The `files` plugin.** An area is a folder the sysop mounts under a name: `area1 = pub/c64 | C64 Downloads`. The path is never shown to callers, so an area can point at a folder somebody already has, and a folder with no config entry is not an area, which is what lets a sysop keep their own files on the same card. Eight areas, the limit being the CONFIG form's sixteen fields.
- It is `PF_SD`, so on a board with no card it does not start and `FILES` is not a command at all. That is deliberate: a board that offered an empty file area on hardware that cannot hold files would be worse than one that does not offer the command.
- Descriptions are `FILES.BBS` in each folder, one line per file, the way every BBS did it. Read on demand rather than cached: a folder of two hundred files would be a 12 KB table on a board whose heap is in tens of KB, and rereading the file per row costs nothing that matters while a sysop editing it on a laptop sees the change on the next listing rather than after a reboot. Written back through temp file, flush, rename, because FAT is not power-fail safe and this is the only thing the board writes to the card.
- The listing's description column follows the terminal: 18 characters at 40 columns, 58 at 80. The first cut used the narrow case for both, which is meaner than any real BBS managed and wastes width that is sitting there.
- A directory handle is never held across a row. Sixteen callers cannot hold sixteen open `DIR` handles against a FATFS budget of twenty, and a handle held across a page break is held until somebody presses a key, which may be never. The folder is reopened and walked to the wanted row each time.
- **The caller log is mirrored to the card, not moved.** The ring on the logs partition stays the record `LAST` reads, because it is the sysop's security log and must not depend on a card being seated. The card gets a plain text copy, one file per month, tab separated so a spreadsheet opens it and a human can still read it. A failed mirror is quiet after the first complaint: a caller hanging up must not be held up, and a pulled card should not produce one console line per call.
- `MEM` shows the card's free space in megabytes when one is mounted.
- **A sysop sets an area up from the board, not from a PC.** Typing a path into CONFIG creates the folder on the card, parents and all, when the plugins restart on save. Without it, configuring an area meant pulling the card, finding a PC, making a folder and putting the card back, which is a strange thing to ask of somebody already logged in as the sysop of the machine that owns the card. A typo makes a junk folder rather than an area that silently does not work, and of those two a junk folder is far easier to notice.
- Two test bugs worth remembering, both of which reported working code as broken. A paged screen eats the next command, so `PRIVACY` followed by `SD UNMOUNT` fed "s" and "d" to the screen as page keys. And **the sysop node holds one caller**: a second session sending `BYE <password>` while somebody is already on it is refused and dropped, which is correct and is not what a test expects unless it was written knowing that.

### The file subsystem (PLAN-FILES.md phases 1 to 4, and the groundwork for 5 and 6)

- **A CONFIG page can open a sub-page.** `FF_ACTION` is a button field and `Form::Res::Open` says which one was pressed; `CONFIG files` shows each area as a button carrying its name, and opening one gives Path, Name, Read and Write as proper fields with the levels as cycle pickers. Save returns to the parent page. Plain ASCII has no cursor to put a button under, so it asks instead: `Area 1 [C64 Downloads] open (y/N)?`.
  The trap that was worth getting right: a caller dropping the line two pages deep must not leave the CONFIG editing guard held, and cancelling a sub-page must not release it, because the sysop never left CONFIG.
  Worth knowing: **saving an area pins its levels.** The sub-page seeds Read and Write with what the area is effectively running under, and Save writes all four parts, so an area that was inheriting the plugin's levels stops inheriting. Deliberate, and documented, but inherit-by-default would need a seventh rung on the ladder meaning "the plugin's".
- **Fixed in passing, and it was live:** `g_cfgWas[i]` was filled with `"%.47s"` into a 96 byte buffer, so any CONFIG value longer than 47 characters always compared unequal to itself and was rewritten on every page save whether or not it had been touched. The 96 byte buffers exist precisely for long values such as announce's comma-separated `servers`.

### File transfer: phases 4, 5 and 6, built 2026-09-20

- **XMODEM, XMODEM-1K and YMODEM.** YMODEM landed in 0.17.5 and is the
  default in both directions; XMODEM is there for terminals that only speak
  it. `DOWNLOAD <file>` is YMODEM, `DOWNLOAD <file> X` is XMODEM, bare
  `UPLOAD` is YMODEM and takes the name off the wire, `UPLOAD <file>` is
  XMODEM and needs the name because XMODEM has none.
- **Why YMODEM was worth it, in one line: the length.** XMODEM pads its last
  block with 0x1A and the engine refuses to strip that, correctly, because
  0x1A is legal inside a .PRG and a receiver that guesses truncates somebody's
  file. Block 0 carries the exact byte count, and the spec is explicit that
  the receiver "stores the specified number of characters, discarding any
  padding". The test asserts both halves: the same file comes back padded
  under XMODEM and byte-exact under YMODEM, so the test cannot quietly agree
  with a broken implementation.
- **A name arriving in block 0 is untrusted input** and goes through exactly
  the checks a typed one does, plus "already live here" and "already waiting".
  A name over 63 characters is refused rather than shortened: a file written
  under a name nobody chose is worse than a transfer that plainly did not
  start.
- **A real XMODEM bug fell out of writing the YMODEM loopback test**, and it
  was always reachable. An ACK is lost; the sender times out and resends on
  its own clock; the receiver, having timed out on the same pass, already has
  a NAK on the wire for the same block. The sender acted on that NAK, sent a
  third copy, collected a second ACK for one block, and was **one ACK ahead of
  itself for the rest of the file**, dying with `Err::Sequence` near the end
  after all the data had arrived. Whether the two timeouts land on the same
  pass is pure alignment, which is why the existing fixtures never hit it.
  The fix is one bool, `selfNak_`, swallowing exactly one NAK per
  self-initiated resend, which extends a policy the code already stated in
  `Ph::SendData`. **Verified by disabling it**: three lost-ACK checks fail
  without it and 161 pass with it. The cost is that a genuinely corrupt resend
  waits for the next 10 s timeout instead of going again at once. Slower
  recovery, not a lost file.
- `sizeof(Engine)` went 1128 to 1208 on the host, about 1204 on the target.
- **One transfer at a time, board-wide**, which is the engine's own documented
  design. XMODEM is stop-and-wait, so a transfer is mostly idle, and a second
  engine would cost 1.1 KB of static RAM to overlap two things that are each
  waiting. A second caller is told to try in a moment rather than queued: a
  queue on a ten line board is a way of making somebody watch nothing happen.
- **The pump is sized against the room actually left, then halved.**
  `Term::raw` doubles every 0xFF for telnet and a timeline `put()` is
  all-or-nothing, so asking for more than fits drops a block silently and
  stalls the transfer with no error anywhere.
- A caller dropping mid-transfer takes the engine with them. Sessions come
  from a static pool, so a stale `Session*` would have been handed to whoever
  dialled in next and the board would have pushed a file at them.
- **`UPLOAD` had to be `CF_READ`, not `CF_WRITE`, and the test is what found
  it.** A command flag is checked against the *plugin's* levels, so tagging
  upload `CF_WRITE` meant a caller needed the plugin's write level merely to
  invoke it, and the per-area upload level could never be reached: an area
  configured to say "users may upload here" was unreachable for exactly the
  users it named. The command flag answers "may you use the file areas at
  all"; `mayUp()` answers "may you upload into this one". Same shape as the
  review agent's own third pattern, a guard bounding the wrong quantity.
- **The round-trip test is the point.** Everything XMODEM gets wrong is
  invisible to a test that only checks the board said "complete": a doubled
  0xFF, a CR eaten by telnet's line-ending rule, a block boundary off by one.
  `test_xfer` moves a payload built to trip exactly those, compares bytes, and
  drives a deliberately dumb XMODEM client rather than a library, because a
  library would paper over the same mistakes the board might make and then
  both ends would agree on something wrong. 22 checks.
- The harness gained `area5 = pub/drop | Drop Box | all | users | all | sysop`,
  which exercises the six-field format and gives an ordinary caller somewhere
  to upload. `area1` deliberately stays staff-only so the refusal is tested too.

### The upload bug, third and last: the board got bored waiting

- **The cause, found from Rob's own serial log rather than from reasoning.** The board polls `C` for CRC-16 every three seconds while waiting for a transfer to start. `kCrcPolls` was **3**, so after nine seconds it concluded nobody could do CRC and switched to asking with `NAK`, which means the 8-bit checksum. SyncTERM had committed to CRC-16 on the first `C` and went on sending 133 byte blocks; the board read 132 and checked an 8-bit sum against the first CRC byte. Every block of every upload refused, with both ends behaving exactly as specified.
  **Seventeen seconds of choosing a file in a dialog was the whole bug.**
- **Why lrzsz could not find it, which is the lesson.** `sz` is adaptive: when the board dropped to checksum, `sz` followed it down and the two agreed. Reproducing it needed a deliberately *stubborn* sender that commits to CRC on the first `C` and never reconsiders, which is what SyncTERM and most real terminals do. **A reference implementation is necessary and not sufficient: a tolerant one hides the bug a strict one finds.**
- Reproduced at three delays, before and after: start immediately passes, start after 20 s fails with every block NAKed, start after 60 s fails with no start byte at all. After the fix all three pass.
- **The fix is three timing constants, no protocol logic.** `kCrcPolls` 3 to 40 (two minutes of asking in CRC, then a minute the old way for a genuinely checksum-only sender, which is exactly the kind of machine this board is for). A new `kStartPolls` (60) separates "how long to wait for a person to find a file" from `kMaxErrors`, which is the error budget for bad blocks on a live transfer and a different question. `kSenderWaitMs` 60 s to 180 s for the same reason on a download, where the caller is choosing somewhere to save.
  **Rob's number is the requirement: up to a full minute to find and select a file.** Anything that expires inside that is a bug, however correct it looks against a program.

### Transfers, and the two bugs the project's own tests could not see

- **The board never negotiated RFC 856 TRANSMIT-BINARY.** `Telnet::setBinary` set an internal flag and nothing else, so the link stayed NVT ASCII, where a sender transmitting a bare CR must follow it with LF or NUL. SyncTERM obeys that; the board no longer stripped the padding byte, which is what `setBinary` existed to stop; every block containing a `0x0D` arrived a byte long and was NAKed. Uploads only, because the board's own output does not pad, which is why Rob's downloads worked and both failing screenshots were uploads.
- **Then the fix had the same bug from the other side.** `setBinary` set the flag on the *request* rather than on the reply. A terminal that declines binary, or never implements it, keeps padding for ever, and the board had already stopped stripping. **Asking is not agreeing.** Only `WILL BINARY` from the far end flips the input path now.
- **Both bugs were invisible to `tools/testclient.py`, and for the same reason: it was written alongside the board and agreed with it.** It sent raw bytes and doubled `0xFF`, which is not what a telnet client does, and it then honoured the binary request, which a real terminal may not. Each time, every test passed while the hardware failed. This is the single most expensive habit in this project's testing and it has now cost two rounds.
- **`tools/lrzsz_check.py` exists so there is one test the board cannot talk itself into passing.** It drives `sz` from lrzsz, the reference XMODEM and YMODEM sender, over a pty with a telnet layer in between, and it runs four ways: XMODEM and YMODEM, each against a client that agrees to binary and one that refuses. Needs `lrzsz` installed (`sudo apt-get install -y lrzsz`), so it is a manual check rather than part of the suite. Results that matter: all four pass, and the byte counts show the padding argument directly, 1152 received for a 1026 byte file under XMODEM against exactly 1026 under YMODEM.
  **The rule to take from it:** when a protocol is involved, test against somebody else's implementation. A client written next to the server tests that the two agree, not that either is right.
- `tools/testclient.py` now pads CRs like a terminal, with `_binary["refuse"]` to play one that will not do binary at all. `test_upload_no_binary` pins the second bug; verified by reverting the fix, which fails three of its checks.

### The file manager (Rob's design, 0.17.7)

- **FILES is a place and everything about files happens inside it.** `DOWNLOAD`, `UPLOAD`, `APPROVE`, `REJECT`, `ERASE` and `DESC` are gone from the shell entirely. Rob, on seeing them in HELP: "All this should live inside the file manager."
- **The design is Rob's and it is better than the one it replaced.** Mine put transfers on the command side and then bolted keys on, which meant the one place the files are was the one place you could not ask for one: the plugin owns the keys inside FILES, so "download GAME.PRG" was not a command there, it was nine keypresses, and the `l` in download means "L lists". That is what produced the stray listing I first blamed on a test.
- `[S1] Files>` names the section the way a node number is shown everywhere else. `L` lists numbered, a number picks a file and gets a dialog, `U` uploads, `D` describes, `P` shows what is waiting, `A` approves by number or `A` for all, `R` rejects, `E` erases, `?` is help on the screen it applies to.
- **Nothing takes a typed filename any more, and that fixed a real bug rather than being tidier.** `APPROVE <file>` acted on "the area you last opened", so a sysop looking at a list that showed `10 test.txt` in Logs, while standing in area 1, got "no upload by that name is waiting here". The leading number in that list was the *area*, which is exactly how it was read as a file number. Approval now happens while standing in the section, over that section's own numbered queue.
- **A number is also a security property, not just convenience.** It can only ever name a file the section has already shown, so `../../users.txt` is not refused, it is unreachable. The old traversal check was replaced with one that a number can still get wrong: a number with no file behind it.
- **A refusal has to survive binary mode.** A YMODEM receiver can only say no with a CAN, which the far end renders as "Canceled remotely" and nothing else. Rob's uploads were being refused as duplicates of files left in `.pending` by earlier failed attempts, and the board knew exactly why and had no way to say it. The reason is kept in `g_why` and printed once the line is readable again.

### Upload, approval and per-area permissions (Rob, 2026-09-20, agreed shape for phase 6)

- **Four levels per area, not two.** DONE. Before this an area had `read` and `write`, and
  `write` gates exactly one thing, `DESC`. Rob's point: when upload lands, one
  level would have to mean both "can pull files out" and "can push files in",
  which are not the same trust. So: `read` (the area appears and lists),
  `down` (download), `up` (upload), `del` (remove files).
  **`del` also covers approving and rejecting uploads**, because rejecting an
  upload and deleting a file are the same physical act, which keeps this at
  four levels rather than five.
  Config becomes `area1 = path | name | read | up | down | del`, which is
  the order `readKey` in files.cpp actually parses and the order
  `kAreaParts` lists. This line said `read | down | up | del` until
  2026-09-21, which would have had a sysop following it set the download
  level where the upload level goes. Old four
  field lines still parse: `write` becomes `up`, `down` defaults to `read`,
  and `del` defaults to the plugin's admin level rather than to `up`, so it
  fails shut.
- **An upload lands unapproved and goes live only when staff say so** (Rob):
  upload, then approval, then live, with a notice to co-sysop 2 and above on
  login.
- **Pending files go in a `.pending/` subfolder inside the area, not in the
  area with a marker.** This is the one design decision here that is not
  cosmetic. A marker means every listing and download path has to remember to
  check it, and forgetting one check serves an unapproved file: fail-open. A
  staging folder means an unapproved file is simply not in the area, so the
  existing listing and download code needs no changes at all to keep it
  invisible. Approval is a rename on the same filesystem, cheap and near
  atomic on FAT, and a power cut mid-upload leaves junk in staging rather
  than in the public area. It is still on the card with the files and still
  readable on a laptop, which is what Rob asked for.
- `UPLOADS.BBS` in the staging folder carries who and when, tab separated the
  way the caller log mirror already is: `name<TAB>handle<TAB>epoch<TAB>desc`.
  Appended on upload, the line removed on approval; approving moves the file
  and appends its description to the area's real `FILES.BBS`, which is
  machinery that already exists.
- The pending count is held in RAM, counted at plugin start and on mount,
  incremented on upload and decremented on approve or reject, so a staff
  login can say "3 uploads awaiting approval" without touching the card. Same
  shape as chat's "you have mail", which exists precisely so knowing costs no
  reads. A card edited externally goes stale until the next start or mount,
  which is the accepted trade.
- `UPLOADS` is the command, staff only, drawn with `startPluginList` and the
  cursor selection built in 0.17.3: area, name, who, when, size, A to
  approve, D to reject.
- **Decide the caps before building, not after.** Uploads are the first thing
  on this board a caller can use to consume unbounded resources, so a per
  area cap and a per caller rate limit belong in the first version or the
  first person who finds it fills the card. Same concern as the feedback
  plugin.

### The file subsystem, the rest

- **`FILES` is a place, not a command.** It takes the session the way `CHAT` does, plays `screens/files` if the board has one, and shows the areas as a numbered menu in as many columns as the terminal has room for. A digit opens an area, `Q` goes back one level, `Q` again leaves. That distinction, back one level rather than all the way out, is what a subsystem has that a command does not.
- **A paged list can now be started from inside a plugin that owns the session.** A finished list called `prompt()`, which dropped the caller at the shell without saying so; `listEnded()` hands the session back to the owning plugin instead. Message bases need the same thing, so it is groundwork twice over.
- **Two binary-safety holes closed before the transfer phases**, both found by the code that will depend on them rather than by a test:
  - `Telnet` normalised CR on input, silently deleting a `0x0A` or `0x00` that followed a `0x0D`. In a file that is data, and dropping it corrupts the file. `setBinary(true)` keeps IAC handling and leaves CR alone; `setEnabled(false)` is not a substitute because it also stops IAC being unescaped, so every `0xFF` would arrive doubled instead.
  - There was no outbound path that escaped IAC without also translating the charset. `Term::text` and `Term::ch` both translate and `ByteSink::put` escapes nothing, so neither could carry a file. `Term::raw` does exactly one thing: doubles `0xFF`, touches nothing else.
- The XMODEM and YMODEM engine is written and tested standalone: 82 checks, clean under ASan and UBSan, 2,696 bytes of code on the target, one 1K buffer. It knows nothing about sockets, sessions or the card, and deliberately does no IAC escaping, because that belongs to whatever owns the socket.

### Mail: reading is not disposing (0.17.12)

- **`MAIL` showed a message and cleared it in the same breath.** A caller whose line dropped mid-read, or who was paged, had lost it with nothing to go back to. Reading now shows the message and asks `[R]eply  [S]ave  [D]elete:`, and nothing is touched until a key answers. Rob's words on the version before this one: "I cant believe you thought that was ok."
- **Each choice is one rewrite of the mailbox through a temp file and a rename**, so a power cut leaves the message alone or leaves the decision made, never half of it.
- **A reply retires the message it answers in the same rewrite**, which is why R, S and D are one choice rather than things somebody does in turn. Two steps would mean picking which way to fail: delete first and a refused reply has thrown the original away; send first and a failed delete leaves them answering the same message again. `mailSend` took a `dropIdx` and started returning whether it stored anything. A reply also takes the slot its original gives back, so a board whose mail is full can still be replied to.
- **Save is `MF_KEPT`, not a copy.** It stays in the box, stops ringing "You have mail", and still counts against the limit because it is still taking up room. That meant `mailWaiting` and the room's own notice had to count *unread* mail rather than anything addressed to you, or S would ring forever and be the wrong choice for the one thing it exists for.
- **One predicate was answering two questions, and they had quietly stopped being the same one.** `Bbs::owns(s, g_index)` meant "is this caller in the chat room" everywhere in the plugin, which held right up until `MAIL` at the shell started borrowing the session to read single keys. Split into `joined` (counted in the room, listed in `/s`) and `listening` (ready to be shown a line right now). Without the split, somebody reading mail at the shell prompt is counted in the room and sent every line anybody types. Worth watching for generally: a plugin that owns a session for two different reasons needs to say which.
- Room lines are **held** while a caller decides and flushed by `mailDone`, reusing the path that already holds lines for somebody part way through typing. Nothing is lost and nothing lands across the prompt.
- **A static assert that was wrong about its own record, and failed correct code.** The `MailRec` guard summed the field widths to 563 and compared it with `sizeof`, which is 564: it missed the two bytes of padding that have always sat between `from[]` and `at` at offsets 42 and 43, and which the new `flags` and `spare` now occupy. The record did not grow, the on-disk format did not move, and the assert still fired. It checks `sizeof(MailRec) == 564` and `offsetof(MailRec, at) == 44` now. **A file format is offsets and a total size, not a list of field widths**, and an assert written the other way fails exactly when the layout is right.

### Identity: a handle is a name, not a person (0.19.0)

- **The bug that forced this was live, not theoretical.** `USER DEL` removed the block, which put the handle back into circulation, and mail is matched by handle, so the next person to register that name was handed the previous owner's undelivered mail. **The suite asserted it as correct behaviour** ("deleted handle is new again"), which is exactly how it survived: the test agreed with the code because both were written from the same wrong idea. Rob's instinct found it from the outside, asking what happens when a handle changes.
- `UserRec::id`, 32 bit, assigned once, **never reused**. The next id is derived (highest plus one) rather than stored, which is correct by construction **and only correct because accounts are never removed**. The two rules hold each other up: not removing is what makes a derived counter safe, and a derived counter is what makes not removing pay for itself.
- **`USER DEL` retires.** The block stays, the handle is reserved for ever, nothing is orphaned. `users::purge()` blanks what the board knows about a person while keeping that user 42 existed, which is the honest answer to "make them gone" and the same argument the mail history already settled.
- **A rename carries what is filed under the old name.** New `onRename(old, new)` plugin hook; chat rewrites `mail.dat` and the room ban list. Before it, renaming hid a caller's own unread mail from them and **walked them out of a room ban**, and neither failure said anything.
- **Staff access remembered for a week, bound to the address it was confirmed from.** The binding is the point, and it is specific to this board: **account passwords cross a telnet BBS in the clear on every login**, so remembering staff rights against the account alone would turn a sniffed account password into a week of staff access. The sysop level is never remembered. No valid clock fails closed.
- **A deliberate deviation from the plan, and the reasoning is the useful part.** The plan had mail and bans moving to ids. `MailRec` is a fixed-size record with a static assert on its layout, so that means changing `sizeof` and converting every live mailbox, on the one board that exists, to fix a bug that has a cheaper fix. Following renames gets the same visible outcome with no format change. The forums will store ids natively, so mail ends up the only holdout and a far smaller job later. **Prefer the fix that does not migrate somebody's data when both fixes close the same hole.**
- **The positional-descriptor trap caught me exactly as CLAUDE.md predicted.** `onRename` inserted before `onBytes` shifted every field after it, and the compiler said so. Append-only is not a style rule here, it is the only safe edit.

### 0.22.0: mail as a place, inline codes, and three bugs found by writing help

- **Writing the long help from the source was a code review, and a better
  one than several deliberate ones.** Describing what each command does,
  by reading it, found a caller able to change anybody's time from the
  room, `FORUMS SCAN` showing unreadable forums to anybody, a `/b` that
  toggled a flag nothing read, pages that never reach a caller in chat or
  the forums, and a dozen places the docs disagreed with the code. None
  of them was found by a test, because every test was written by somebody
  who already believed the thing worked.
- **A permission check belongs to the thing it guards, not to the door.**
  `TIME` checked `PERM_TIME` before calling `cmdTimeAdjust`; the room's
  `/t` called `cmdTimeAdjust` directly, and bbs.h said the function "does
  its own permission check". The second door skipped the check, and the
  comment was believed. Fourth time here a comment was trusted over code.
- **A setting nothing reads is worse than no setting.** `/b` answered
  "Bell off." from 0.21.4 and changed nothing; its test asserted the
  answer. A behaviour test looks for the 0x07, which is what a bell is.
- **One escape, two grammars.** The screen player ran `@BOARD@` and
  `@BELL@` on the page written to explain them, and in callers' text the
  closing `@` of an unknown code next to an opening `@` read as the `@@`
  escape. Fixed by giving both the same rule: `@@` is a literal `@`
  everywhere, and anything shaped like a code that is not one prints
  whole.
- **Stack is a budget too.** The first mailbox list sized two scratch
  tables by the board's 64 mail slots instead of one box's 12: about 4 KB
  of stack, caught by reading, not by a test. And the page editor's first
  cut held two copies of a 1.5 KB page on the stack; it re-adds lines in
  place now, computing each next line before the write that terminates
  the current one lands on its newline.
- **The information pages are a plugin because CONFIG knows plugins.** The
  composite sub-page machinery hangs off `[plugin:*]` sections; a core
  section would have meant teaching it a second shape. A composite now
  names which part is its button label (`namePart`), because "part 1"
  would have labelled every page with its read level.
- **The key driver is shared once, not three times.** `composer.*` is the
  editor's key handling; the info pages use it. Forums and mail still have
  their own copies and move onto it after 0.22.0 (queued), rather than
  being re-plumbed in the middle of this batch.
- **Code review found what 800 checks did not, again.** A room line's
  effect was cut for a C64 reader and not for an 80 column one, because
  the renderer believed in a margin the room never drew; every test ran at
  80 columns. And the mailbox re-read the mail file per row, each read
  paying `plugins::path`'s free-space check, which on LittleFS walks the
  whole partition: a write guard paid on every read. **The host build is
  a filesystem that costs nothing**, so this class is invisible to every
  host test; `plugins::readPath` is for reads now.
- **Static DRAM 176,000 of 180,736 (4,736 free)**, 512 bytes spent across
  the batch, measured symbol by symbol in
  `internal/memory-2026-09-22-0.22.0.md`; mail as a subsystem cost 12 of
  them. Flash 74.1%.

### Fallbacks are named, not positioned (0.21.9)

- **A meaning assigned by position held for the case it was written for
  and broke at the next one.** CONFIG seeded an unset level part from the
  plugin's read, write and admin "in order", which was true of a file area
  with two level parts and false of one with four. A forum's Reply got the
  admin level and its Moderate got "nobody", and Save pinned both. Rob
  could post and not reply. Same family as a count written beside a table:
  a fact about the table kept somewhere the table cannot correct it. Each
  `CfgPart` names its fallback now (`IN_READ`, `IN_WRITE`, `IN_ADMIN`, or
  `IN_PART | k` for "whatever part k is"), copied from the plugin's own
  `may*()` functions, which is where the rule actually lives.
- **`Timeline::setCps` is live, not queued**, and it is the caller's own
  `BAUD` setting. A screen token that set it would slow output already
  waiting and leave the caller at 300 baud afterwards. `@BAUD:n@` paces in
  the screen player instead, one timed frame per character, cleared by
  `open()` and `close()`. It stops pumping at 48 free frames, because a
  `put()` with no frame to open is dropped rather than refused.
- **Code review found the pacing's blind spot before it shipped: a guard
  bounding the wrong quantity, again.** `showScreen` plays a plugin's
  transition screen in one loop with nothing draining the line, bounded by
  bytes free. Pacing stops at frames free. The two never meet, so a paced
  `chatin` would have typed 48 characters and silently lost the rest.
  `ScreenPlayer::fullSpeed()` turns pacing off there and on any keypress
  (which otherwise hurried only the frames already queued). The same review
  priced the other limits, now in SCREENS.md: goodbye's 20 s cap, and a
  10 ms loop that makes 300 baud nearer 250.
- **One check that raised an exception took every check after it down.**
  `mine.index(b"[R]eply")` on the old build raised, and the forum test
  stopped half way, so the first run against 0.21.8 proved less than it
  appeared to. `find` in a check, never `index`.
- **The card's seeded screens shadow every stock screen update.** `sd`
  copies the stock set onto the card at mount, gaps only, and the card is
  played in preference to flash, so a changed `welcome.*` never reaches a
  board with a card until somebody deletes the card copy. Queued below.

### The input line survives what arrives (0.21.8)

- **Lift the whole line and put the whole line back.** Five places in chat
  lifted only the typed text and restored only the typed text, so the
  `[>n]` marker was never lifted (arrivals printed after it) and never
  restored. `wipeInput()` and `restoreInput()` are now the only way in and
  out, and they agree on what "the line" is. At the shell the same idea
  needed the prompt's own width: `promptCols()` sits beside `deliverMail`
  and must change if `drawPrompt` ever does.
- **A plugin must not write into a session it does not own.** The mail
  notice used chat's `interrupt()` on callers who were not in the room: at
  the shell it broke the prompt, and in forums or files it would have
  written across their screen. `Bbs::notify()` queues it for the next
  prompt, which is what the core's bus has always been for.
- **A check has to be proven against the old code, and "it failed" is not
  proof if it failed for the wrong reason.** Two first drafts failed on
  0.21.7 for reasons that had nothing to do with the bug: one sent a private
  to node "?" because it read the node number after clearing the buffer
  that held it, and one cleared away the very `[>2]` marker it was meant to
  find. Both would have passed on the broken build had they been written
  correctly by accident. Each was fixed and re-run both ways in a worktree.
- **Tests read the screen now, not the byte stream.** `render_lines()` in
  `tools/testclient.py`. Anything about layout, erasing or what is left on
  screen should use it: `plain()` strips escapes and so cannot see an erase.
- **A failure that only shows in the group run is usually a leftover, not a
  race.** `test_mail_compose` passed alone and failed after
  `test_prompt_survives_notice`, which had left a message in the same
  account's box; mail reads oldest first, so the compose test read the wrong
  message. The notice test now has its own account and deletes what it
  sent. Same rule as 0.21.3: a test seeds what it asserts on, and cleans up
  what it leaves.

### Removing a post, and a count that belonged to the wrong person (0.21.7)

- **A per-caller number was living in a board-wide table, again.**
  `Forum::unread` was commented "for the caller on this session" and sat in
  `g_forum[]`, which every caller shares, so the second caller into the
  forums overwrote the first caller's counts. Same shape as the subject
  table before it was tagged, and as `count=1` being written into the forum
  header in 0.21.0. The rule, now that it has happened three times in one
  subsystem: **a quantity that differs per caller never lives in an array
  indexed by anything but the caller.** `g_unread[slot][forum]` now.
- **Removal made an exact calculation inexact, and the fix had to come first.**
  Unread was pure arithmetic on message numbers, correct while every number
  above a caller's mark was a live message. A removed post breaks that, so
  the forum list said "1 new" and Enter found nothing. `liveUnread()` walks
  the records only for a forum whose live count is below its highest number,
  so the common case costs nothing. **A feature that makes a previously
  exact shortcut inexact owns fixing the shortcut.**
- **One byte is the whole removal.** The live flag goes `.` to `X`. Nothing
  moves, so every number and every read pointer keeps its meaning, and the
  body stays on the card. The index-is-never-compacted rule from 0.20.0 is
  what makes a safe removal this small.

### The forums as Rob laid them out (0.21.6)

- **The fix for one missing thing added a duplicated thing, and the check
  written for the first could not see the second.** 0.21.5 made each list
  print a footer before calling `prompt()`, which prints one. The
  usability check added in the same version asked whether the screen ENDED
  at a prompt, and a screen with the footer twice ends at a prompt. A
  usability check has to ask about the whole screen, not its last line:
  `count_lines()` now counts the footer.
- **Numbering: one number per thing, and it is the permanent one.** A
  subject is numbered by the ID of its first message, so the list and the
  message agree. The spec's `SUBJ.TXT` would have given subjects their own
  small numbers, which is precisely two numbers for one thing, the
  complaint that started this. Rob: "It shows 1 above, but 4 below, which
  is it?"
- **Single-key input capped every number at 9**, against sixteen forums and
  sixty-four subjects. A number is typed on the prompt line and confirmed
  with Enter now. A limit that only bites past a count nobody tested at is
  the same class as `max_users` at 100.
- **`notice()` for every answer to a key**, because Rob asked for the blank
  line three times, site by site. A rule enforced by one helper cannot be
  forgotten at the next site; a rule remembered per site already was.
- **Tests written first and run against the old code.** Every new check in
  0.21.6 failed on 0.21.5 before the fix and passed after. That is the only
  evidence a check can catch what it claims to.
- **Rob's account is stored as `quantumrob`**, not a code bug: the board
  shows the stored spelling on purpose. `USER EDIT quantumrob`, retype the
  handle, F1. Proven by `test_handle_case`.
- **Queued, first feature after this batch: removing a post** (Rob: "there
  is no way the sysop right now can remove a message"). The index already
  supports it: a deleted message keeps its slot and flips a flag. Missing
  is the key, the `mod` level check, and a confirmation.

### The forums get their layout, two versions late (0.21.5)

- **A 4,345 line UX spec was commissioned for the forums and two versions
  shipped without implementing it.** Rob, twice: "The requested headers and
  additional graphics layout was not added", and "Missing prompt, no graphis,
  crappy layout". `internal/ux-message-boards.md` existed the whole time. The
  process rule meant to prevent exactly this, "the specialists advise the
  builder, they do not build", was written down the same week and then not
  followed. **A spec that is commissioned and not read is worse than no spec,
  because it buys the belief that the design question is settled.**

- **Neither forum list drew a prompt, and 689 tests passed over it.** The
  subject list ended with a bare cursor; the forum list needed an Enter
  press. The cause is a correct design used wrongly: `listDone` fires only on
  an abort, because "a listing that ran to the end has already drawn its
  prompt" (0.19.1), and neither list drew one. The footer and prompt are the
  last rows of each list now.
  **The testing lesson is the bigger one. Every check in the suite asserts
  that a string is PRESENT; not one asserts that a screen is USABLE.** A list
  with no prompt contains every string the tests look for. Nothing in 689
  checks could have caught it, and nothing will catch the next one either
  until some test reads a whole screen and asks whether a caller would know
  what to press.

- **The reading screen is three pieces at three rhythms**, and that is the
  design rather than an implementation detail: the reading loop does not
  clear the screen, so anything drawn per message is drawn forty times in a
  session. A context bar per subject, a rule per message, a byline per
  message. A full width reverse bar per message would be a cyan stripe every
  eight rows.

- **No number in the breadcrumb.** A message is `#412` and a subject is `12`.
  A prompt carrying one of them next to the other in the post rule is a
  collision waiting to happen, so numbers belong in lists and headers beside
  the thing they name. `[F1] Unleashed BBS>` put a forum number in the prompt
  and never said which of the three levels the caller was on.

- **The backspace-pop redrew every recalled line one row too low**, so each
  showed twice with different bodies. It erased the prompt on the current
  line, but the text being recalled sits one screen line up: committed,
  newline printed, next prompt drawn. Worth generalising: **an edit that
  recalls committed output has to erase where that output actually is, not
  where the cursor happens to be.**

- **`BBS_COMPOSE_MAX` 1152 to 1536 and `BBS_COMPOSE_ROWS` 16 to 32.** Rows
  are free; bytes are per session and cost twelve times, so headroom went
  10,504 to 5,872. Nearly half the RAM reclaimed in 0.21.3 went straight back
  out on this, deliberately: the reason to reclaim it was to make the board
  better, and a message base whose messages cannot hold an argument is not
  one. The next 1,000 characters want the form/composer pooling (~11,856
  bytes), which is the remaining large win.

### RAM back, one claims table, and Term::ch is for text (0.21.3 / 0.21.4)

- **Static DRAM headroom went 4,776 to 10,504 bytes**, measured off the ELF
  (`_bss_end - 0x3FFB0000`). PlatformIO called the same build 53.7% while it
  sat at 97.4% of the real ceiling, which is the trap this file already
  warns about and which is worth re-reading every time somebody quotes a
  percentage.
  Two tables stopped storing text they only ever compared: `validateFile`'s
  `seen` (5,250 to 1,000, 250 folded hashes) and CONFIG's `g_cfgWas` (1,536
  to 64). **Both removals also deleted a bug class**: `g_cfgWas` held a
  *truncated* copy, `"%.47s"` into 96 bytes, so any value over 47 characters
  always compared unequal to itself and was rewritten on every save. A hash
  covers the whole string, so there is no length left to get wrong.
  `bbsu::hash` and `bbsu::foldHash` are now the one FNV-1a in the tree.

- **`Term::ch` is for text. Anything that moves the cursor or erases goes
  through a Term primitive.** This is the 0.21.4 lesson and it was live on
  the board: `Term::ch` translates for the charset and maps every byte below
  0x20 to `'?'`, so `term.ch(tl, '\b')` never emitted a backspace on any
  terminal. Four sites hand-rolled BS-space-BS through it, and Rob's
  screenshot shows what a caller saw: `...we end up with cra? ?? ?? ?` where
  the carried word should have been rubbed out. `Term::eraseBack` already
  did it correctly, per terminal, and had done since before any of those
  sites were written. **Writing control bytes through the text path silently
  turns them into text.**

- **`claims.h`: one owner table replacing three hand-rolled guards**
  (`g_cfgOwner` as a `Session*`, `g_subjWho`/`g_subjFor` as two `uint8_t`,
  the transfer engine as a `bool`). Rob: "why would we have 3 versions and
  not one ... we should be combining into something reusable right?" They
  were three separate inventions of one idea, with three release paths that
  each had to remember to clear themselves.
  **Keyed by node, never by handle** (Rob): the same person can hold two
  lines and they are two callers as far as a resource is concerned.
  **The half that prevents the bug is `releaseAll` in `openSession`, not
  `closeSession`.** Sessions come from a static pool, so a claim left behind
  is inherited by the next caller on that node, and every bug of this shape
  here has been exactly that: `pendingLand` dropping the next caller into
  chat, the squelch masks leaking, the subject table serving one caller's
  forum to another. An exit path that did not run cannot be relied on.
  `claims::transfer` covers `moveSession`, where sysop elevation changes a
  caller's id and would otherwise strand what they hold until a reboot.

- **Migrating the third guard taught the mechanism something, and a test
  caught it.** Not all shared state is a lock:
  - a **lock** is exclusive (CONFIG, the transfer engine): refuse the second
    caller and say why. `take()`, and act on false.
  - a **cache** is shared scratch with a tag saying whose data is in it (the
    forums' subject table): refill it for the second caller rather than
    refusing. `seize()`, which always succeeds.
  Using `take()` for the subject table left the second caller into a forum
  unable to list its subjects. Both kinds want the same release discipline,
  which is the whole reason they share a table.

- **A composed line follows the terminal** (`compose::lineWidth`), shared by
  forums and mail so the editor's capacity and the wrap trigger cannot
  drift. They were two copies of one constant in two files, which is how
  they would have. Mail's row cap went 12 to 16 so a narrow terminal does
  not get a smaller mailbox than a wide one.

- **`announce` read past the end of its own buffer and put it on the wire.**
  `snprintf` returns what it *would* have written, and both `g_bodyLen` and
  `g_reqLen` were assigned straight from it, so truncation made each larger
  than the array it described. Reachable through ordinary use: five CONFIG
  values at 96 bytes each is 475 characters against a 512 byte body. Clamped,
  and a payload that does not fit is **refused rather than sent**, because a
  truncated body is invalid JSON and gets the board silently delisted.
  The comment on `kBodyMax` said "the payload never gets near this". **Third
  time a comment has been believed over the arithmetic here**, after
  `heapWatch` and `rowEnd`.

- **Six room commands plus `/t n +m`, for 24 bytes**, because each reuses
  what exists. `/whois`, `/page` and `/t n +m` call the shell's own handlers
  rather than reimplementing them, which is why `cmdInfo`, `cmdPage` and
  `cmdTimeAdjust` are public now, the same argument that made the row
  helpers public in 0.17.3.
  **`/whois` and not `/info`**: `INFO` is the information pages now, and one
  letter meaning two things is what retiring "bulletin" was about.
  Sticky private (`/p3*`) rewrites the line as `/p <node> <text>` and puts
  it back through the ordinary path, so the marker, the away note, the rate
  limit and the confirmation cannot drift from a typed `/p`.

- **Two bugs found by building on top of existing code, both pre-existing.**
  `cmdInfo` drew its own prompt while `cmdPage` did not, so the room's
  `/whois` silently walked callers back to the shell. And `*` did not break
  a verb, so `/p*` parsed as a three character verb and answered "Unknown
  command".

- **Two harness defects that each reported a board bug that did not exist.**
  `--only` ran tests alphabetically while the full suite runs a hand-ordered
  list, so `test_ban` (which bans 127.0.0.1 and is deliberately last) ran
  second under `--only=login` and killed everything after it. And
  `test_backup` and `test_cosysop` depended on an account `test_page`
  creates, so four backup checks failed under `--only=storage` for a reason
  that had nothing to do with backups.
  **The order now lives in one place, `ORDER_NAMES`**, which the full run
  walks and `--only` filters, so a targeted run is always a subset of the
  real run rather than a reshuffle of it. And a test seeds what it asserts
  on: **a test that depends on another test reports somebody else's absence
  as your bug.**

- **`SYS` reports stack headroom** (`plat::stackFree`, the high water mark,
  not free-right-now). Twenty two static `UserRec` scratch buffers each
  carry a comment saying "static: off the task stack" and not one was backed
  by a measurement; turning them into locals is worth about 10 KB and there
  is already a 1,729 byte frame in `forums.cpp`. Same argument as the loop
  phase timing: the cure for reasoning about a thing from the outside is
  making the board say.

- **`FX` gave up `F` to `FILES`.** Both declared it, the core table
  registers first, `findCommand` returns the first match, so FILES's
  documented shortcut had never worked and COMMANDS.md said it did. Nothing
  detects a duplicate shortcut, which is why it lasted.

- **Sizing figures that were stale and are load-bearing:** a `Session` is
  **6,980 bytes**, not the 6,000 both this file and `config.h` claimed, and
  `BBS_RX_ROOM` is 1,700 not 1 KB. Every byte added to a `Session` costs
  twelve, and `UserRec` exists 34 times in DRAM so every byte added to an
  account costs 34.

### One message editor, and the radio asleep again (0.21.1)

- **A message body could never have exceeded 72 characters, and nothing
  said so.** `s.ed` is the single-line editor: `char buf_[BBS_LINE_MAX + 1]`
  is 73 bytes and `begin()` takes a `uint8_t`. Asking for 1,728 returned 72
  silently. **The general shape: an API that clamps rather than refuses is
  one whose limit you discover from a user.** `FF_TEXTAREA` at four 37
  column rows is no better, so neither existing mechanism could do it.
- **`src/core/compose.h` is the one message editor**, used by forum posts
  and mail now and by the feedback plugin when it exists. Rob asked for it in
  those terms and it is also the right shape: two copies drift. 36 checks,
  with no board in them.
- **`/s` is named on screen and the control keys are only shortcuts.** A
  terminal that swallows Ctrl-D would otherwise leave a caller with no way
  out of the editor, and a C64's Ctrl combinations are not a PC's. This is
  the same reasoning that keeps numbers working alongside cursor keys
  everywhere else.
- **Backspace on an empty line pops the previous line back.** Line-at-a-time
  entry makes a committed line unreachable, so without this the only way to
  fix a typo three lines up is to throw the message away. Worse than the
  wall it replaced, because the wall was visible.
- **A poster could not read their own message**, which is the bug that found
  the reading design's blind spot. `Enter` means "next unread" and a poster
  has read their own post, so a board with one message had nothing readable
  on it. Inside a subject, reading now walks in order regardless; at the
  forum list `Enter` still means what is new. **Worth generalising: a
  "what's new" affordance needs a "show me anyway" path beside it, or the
  first user of a fresh system sees an empty room.**
- **The radio was asleep again, and the 0.18.0 fix had a hole.** It
  re-asserted `WIFI_PS_NONE` only at `IP_EVENT_STA_GOT_IP`, which a
  reconnect keeping the same lease never raises, while
  `CONFIG_ESP_WIFI_STA_DISCONNECTED_PM_ENABLE` was on and let the IDF manage
  the radio by itself. Both fixed. Measured: nine of 116 pings clustered at
  1011-1066 ms against a gateway flat at 0 ms.
  **`SYS` now reports `esp_wifi_get_ps()` directly.** Two investigations
  reasoned about power save from the outside and one wrote a confident wrong
  mechanism into a code comment as fact. The cure for that is not more care,
  it is making the board say.
- **Two faults were being reported as one lag.** 193 ms in a session nine
  times in 31 minutes is not the same thing as a 1,020 ms ping spike, and
  chasing them together is how the first investigation went wrong. The worst
  pass now records `Session::doing`, so the next reading names a command.

### Forums, phase 2: reading, posting, and two bugs the tests found (0.21.0)

- **Three levels with a fast path over the top.** Forum, subject, message
  for browsing; Enter for reading, which walks everything unread wherever it
  lives. Both, because the drill-down alone would be slower than the flat
  design it replaced, and a regular caller uses nothing but Enter.
- **The read pointer earns the whole design.** A mark plus a 16 byte window
  of what has been read above it. A bare forum-wide mark cannot serve a
  subject list: either it declares older subjects read when a newer one is
  finished, or the finished subject still reports unread. The window
  self-drains, so sequential reading never accumulates anything, and its
  failure direction is the safe one: it forgets that something was read
  rather than hiding something unread. Lives in `forums_ptr.h` with no board
  in it and is tested in `host/test_forums_ptr.cpp`, 22 checks.
- **`Enter` did nothing, and the test that caught it pointed somewhere
  else.** The comparison was `key == '
'`; the terminal layer decodes Enter
  to `KEY_ENTER`, which is `0x100`, so the single most important key in the
  subsystem silently never matched. The failing check read "the subject that
  was read is no longer marked new", which is three steps from the cause.
  **Worth generalising: a key constant above 0xFF compared against a
  character literal fails silently and looks like dead code rather than
  wrong code.**
- **A per-caller number was being written into a board-wide file**, and this
  is the one worth remembering. One field held both the forum's live message
  total and the current caller's unread count. The post path incremented the
  caller's figure and saved it as the forum's, so a forum with four messages
  wrote `count=1`. **No caller-visible behaviour would ever have shown it**,
  because the header is only read at plugin start. It was found by
  `tools/forum_check.py` printing the header beside the records.
  Two different quantities in one field is the same shape as `owns()`
  answering two questions in chat, and as `count` meaning both "how many
  accounts" and "how many slots" in users. When a name is a noun that could
  mean two things, it eventually does.
- **`tools/forum_check.py` shares no code with the board, deliberately**, and
  paid for itself on its first run. It reads a forum against offsets typed in
  from the plan and can also build one for the board to read back. The rule
  this project keeps relearning: a format tested only by the code that wrote
  it agrees with itself. `tools/testclient.py` honoured the board's own
  telnet quirks and let two real bugs pass every test while hardware failed;
  lrzsz found an XMODEM bug by being somebody else's implementation.

### Forums, phase 1: the formats, and the two permission bugs found on the way (0.20.0)

- **Phase 1 is a forum list and nothing else, deliberately.** What it buys is
  the file formats frozen, and every later phase stands on those. This is the
  phase somebody would skip.
- **`CONFIG files` was silently stripping two permission levels off every
  area a sysop saved, and it was live.** `kAreaParts` has six entries;
  `kComposites` registered it with a count of 4 and `kMaxParts` was 4. So the
  sub-page offered Path, Name, Read and Upload, and `configSubSave` packs
  exactly `comp->count` parts over whatever was in the file. `files::mayDown`
  falls back to the area's **read** level, which is documented, sensible in
  isolation, and means a staff-only download area became downloadable by
  everybody the moment its name was edited. The board said "Saved and live".
  The count is derived from the table now, so a part cannot be added half
  way. **Third instance of the same shape**: a count written beside a table
  instead of computed from it, after the CONFIG Board page showing 5 of 7
  fields and `max_users` at 100.
- **A test that passes against the bug is worse than no test, and mine did at
  first.** It saved the area unchanged, and `configSubSave` short-circuits an
  unchanged page with "Nothing changed" and never writes the file, so the
  line survived because nothing touched it. It edits the name first now,
  which is also the actual report: rename an area, lose its permissions.
  Proven in both directions before it was kept.
- **The same six fields had a second permission bug, in the prose.**
  CLAUDE.md documented `read | down | up | del`; `readKey` parses
  `read | up | down | del`. A sysop following the docs would set the download
  level where the upload level goes. **A packed bar-separated value invites
  this**, which is an argument for the labelled sub-page beyond convenience.
- **`rowTitle` never truncated its title.** Every caller until now passed a
  short literal, so `used` never exceeded the width, the padding loop did
  nothing, and nobody noticed there was no clamp. A caller-typed forum
  subject at 49 characters into a 39 column bar wraps and leaves the reverse
  attribute hanging down the next line. Fixed in the core, not per plugin: a
  plugin cannot know what the right margin is doing. `rowBar(colour, ...)` is
  the general form and `rowTitle` is it in Cyan.
- **`bbsu::wrap` wraps at the reader's width, not the writer's**, because the
  reader's width is not knowable when the text is written. **Two bugs in it
  were found by its unit tests and neither was visible in the code**: a word
  ending exactly on the margin was thrown onto the next line, because the
  scan stops before the boundary column and never sees that word end; and a
  line could end in a space, which on a reverse-video row is a visible notch.
  Eleven checks under ASan and UBSan, in `make test`. The queued profile-wrap
  item wants the same function, so it is built once.
- **Sixteen forums because that is where `Form::kMaxFields` puts the wall**,
  not a number somebody chose. An honest ceiling reads differently from a
  picked one: `max_users = 100` was picked, and it was wrong for years.
- **Four levels per forum, and `start` versus `reply` is the one that earns
  its place.** `read=all, start=co1, reply=users` is "staff post the news,
  anybody may answer it", which is a thing boards wanted and could not
  express with one write level.
- **The index format is frozen: message N at byte offset N x 128, forever.**
  Nothing packs, compacts or rewrites it, and a deleted message keeps its
  slot and flips a flag. The usual way a read pointer stops meaning anything
  is a well-meaning compaction pass. Asserted on **offsets and the total**,
  never on a sum of field widths: that is the version that fails on correct
  code the day padding appears, which is exactly how the `MailRec` assert
  cost a round.
- **I baked a literal NUL byte into the source again**, through a shell
  heredoc, in the same session in which CLAUDE.md already warned about it.
  the backslash-zero escape became a real 0x00 in the file. Use the Write tool or the Edit tool
  for anything containing a backslash escape. The compiler caught it as a
  warning, which is luck rather than a safety net.

### The loop says where it went, and two bugs found on the way (0.19.2)

- **`SYS` showed "Loop worst" as a bare number and never said which phase ate
  it**, so every stall investigation opened with a guess. That is how the
  0.18.0 one was got wrong. `tick()` now times its five phases separately,
  keeps the phase name and the node behind the worst pass, and logs one
  console line per slow pass with the full split. `Slow passes` on SYS counts
  how many exceeded `BBS_SLOW_PASS_US` (50 ms), which is the number that
  separates **one stall at boot from a stall every minute**: a high-water mark
  cannot tell those apart and both investigations so far have started by not
  knowing which one they were looking at.
- **It is permanent rather than a diagnostic build, on purpose.** Five
  `esp_timer` reads against a 58 us average pass is affordable, and a stall
  that only shows on a real board at hour three is exactly the one that a
  special build switched on afterwards never catches.
- **`heapWatch` took the cost its own comment said it avoided, for two
  versions.** The comment reads "It deliberately does NOT call plat::heap(),
  which walks the allocator for the full statistics MEM wants"; the next line
  was `plat::heap().freeBytes`. `plat::heap()` calls
  `heap_caps_get_largest_free_block`, which walks the entire pool under
  `portENTER_CRITICAL`: interrupts off on core 1, holding a spinlock the
  allocator on core 0 contends for, once a second, on every board.
  `plat::heapFree()` is the counter read the comment always described.
  **The general lesson is about the comment, not the call.** A comment
  asserting what the code does *not* do reads as a decision already taken
  rather than as a claim to check, so it survives review in a way a wrong
  positive claim would not. This is the third time in this project that a
  comment and its code disagreed and the comment was believed.
- **`pendingLand` and `landing` were never reset in `openSession`** while six
  siblings in the same block were. Sessions come from a static pool, so a
  caller who dropped the line during the bulletin left the flag set and the
  **next caller on that node** was dropped into the chat room by the first
  screen they played. Reachable without disconnecting too: `abortOutput`
  cleared `pendingPrompt` and not this, so Ctrl-C out of the bulletin and then
  `ABOUT` landed somebody somewhere they never asked to go. Reset in both
  places. Same "state that outlives its owner" shape as the squelch and away
  masks, and the fields were sitting in the same struct block as the ones that
  were already handled.
- **Still open, and the instrumentation is what settles it.** No code path
  was found that blocks for 280 ms in one atomic operation; every candidate is
  a *sequence* of smaller ones. The ranked suspects are all new in 0.18.0 or
  0.19.0: screens now stream off the SD card because `seedScreens()` populated
  it and `ScreenPlayer::open` tries card before flash, so every `welcome` and
  `goodbye` moved onto a synchronous SPI bus; the built-in Screens file area
  went from zero files to 24 with no `FILES.BBS`, making every row's
  description lookup a full-directory miss against the known O(n^2) listing;
  and `users.txt` is rewritten whole at every logoff, now with six more fields
  per account and a new write path from `rememberStaff`.
  **The free discriminator, no code needed: flash work puts 20-60 ms bumps
  into ICMP because a flash erase disables the cache on both cores, while SD
  work leaves ICMP completely flat because SDSPI blocks only the calling
  task.** Ping while triggering each and the suspect set halves.

### A stopped listing has to hand you back (0.19.1)

- **The core draws no prompt when a plugin owns the session, and that is
  correct.** `listEnded()` gives the caller back to the owning plugin
  precisely so the plugin can decide what the screen says. The file manager
  met that by printing its prompt as the last *row* of the listing, which is
  the same thing right up until somebody presses `Q` at `[More]`: the row is
  never reached, so the caller sat looking at "Stopped." with nothing saying
  the file areas still had them, and every key afterwards went to a
  subsystem they could not see.
- `listDone(Session&, bool aborted)`, **appended** to `Plugin`, dispatched
  from `Bbs::listEnded(s, aborted)`. Only on an abort: a listing that ran to
  the end has already drawn its prompt, and a second one is a blank line and
  a repeat.
- **The shape worth remembering is the one this shares with the mail bug in
  0.17.12.** A plugin that owns a session for two different reasons has to
  say which, and a core that hands control back without saying why leaves the
  plugin guessing. Both were fixed by making the distinction explicit rather
  than by inferring it.
- **Invisible to every test that reads a listing to the end**, which is why
  it survived. The test that finds it has to abort deliberately, and it also
  has to reach a listing long enough to page: the first version of
  `test_list_abort_returns` fell back to an empty area and reported SKIP
  while looking like a pass. It elevates to sysop and uses the Screens area
  now. It also needs a card, because `files` is `PF_SD` and does not exist on
  a cardless board; without that guard it failed the no-card suite for a
  reason that had nothing to do with what it tests.

### The stall was Wi-Fi power save, and how it was finally caught (0.18.0)

- **`esp_wifi_set_ps(WIFI_PS_NONE)` was on the line after `esp_wifi_start()`, and never took.** Starting the station raises `WIFI_EVENT_STA_START`, whose handler calls `esp_wifi_connect()` at once, so the call raced association. Its return was unchecked, and nothing re-applied it after a reconnect, which with `CONFIG_ESP_WIFI_STA_DISCONNECTED_PM_ENABLE` leaves the board on the IDF default `WIFI_PS_MIN_MODEM`. It lives in the `IP_EVENT_STA_GOT_IP` handler now, where it cannot race and runs on every reconnect, with the return checked.
- **The measurement that settled it: ping the board with no callers on it.** ICMP is answered by lwIP on core 0 and never touches the BBS loop, the timeline or the card, so a stall that reproduces with nothing running is not the application. Median 13 ms, p90 **1003 ms**, seventeen slow samples inside a 31 ms window at exactly 1.00 s, against a gateway that never exceeded 1 ms. **A tight cluster on a round number is a timer; interference gives a smooth tail.** Keep the board busy and every spike disappears.
- **A strong RSSI reading sent everybody the wrong way**, including me. Power save is not a signal problem, and -35 dBm is entirely consistent with a station that is asleep.
- **`DASH 1` was where it showed up because DASH goes quiet.** It sends a frame and then deliberately says nothing for a second, which is exactly the gap that lets the radio doze. The subsystem that looked broken was the one that idles the most.
- **I got the cause wrong first, confidently, and shipped the wrong explanation in a comment.** I measured that a DASH frame was 4485 bytes at 132 columns against a 3072 byte `BBS_TL_BYTES`, concluded the frame was dropped whole, and wrote that into `rowEnd` as fact. It is not what the code does: `serviceWatch` draws row by row while the timeline has 512 bytes free and starts a new frame only once the old one has drained, so frames are built across passes. A 2957 byte frame arrived intact every time for eighty seconds and keypress latency during it was a flat 31 ms. **The arithmetic was right and the mechanism was invented**, which is the dangerous combination, because the numbers make it persuasive. The padding fix is worth keeping as bandwidth; the comments now say so and say what actually stalled callers.
- **`CONFIG_ESP_TASK_WDT_PANIC` is not set**, so the task watchdog warns on serial and never reboots. A wedged board stays wedged until it is power cycled. That is the concrete gap behind the "Watchdog" item already in the queue.
- **`cmdMem` calls `plat::sdInfo()` directly and bypasses the sd plugin's three second cache**, so every MEM does a real `esp_vfs_fat_info()`. Measured at 15 to 25 ms typical and 160 ms worst on a real card. Small, real, and not what anybody was chasing.

### Where a caller lands, and the room's own voice (0.18.0)

- **A caller chooses where login puts them** (Rob). `Start` on the account form, `Main | Chat | Bulletin | Default`, with `landing` in CONFIG as the board's default. `Default` is 0, which is exactly what every account written before this parses as, so nothing needed converting and a board that changes its mind moves only the people who never expressed a preference.
- **A landing the board cannot do falls back to the main prompt, silently.** `users::landVerb()` names the command and `findCommand()` decides whether it exists for this caller, so `Bulletin` could be offered before the bulletin plugin is written and 0.19 needs no landing changes, only the plugin. It is also the right answer for a board with chat switched off: nobody should meet "Unknown command" because of a preference they set months ago.
- **`[H]ELP for commands.` moved out of the login banner.** It is advice about the main prompt and nowhere else, so printing it to somebody about to be dropped into the chat room was directions to a place they were not going.
- **The room marks its own voice with `-->`** (Rob, DDial/Gtalk style). The room has no prompt character, so `No such command` read exactly like somebody typing those words. `color_marker` themes it.
  Not on everything, and the exclusions are the design: `***` join and leave notices are events rather than answers and already read that way; the welcome screen is artwork, not the board talking; the room command list gets it on the heading only, because an arrow on all sixteen rows turns a table into a wall.
- **One change at `tell()` carries it, gated on `joined(s)`.** `MAIL` at the shell and `/e` in the room are the same code printing the same sentences, and only one of the two is somebody standing in a chat room. Deciding once, at the one place every system line already went through, is also what stops forty call sites drifting apart. This is the `joined`/`listening` split from 0.17.12 earning its keep a second time.
- `/s` prints on the way into the room, split out of `who()` so joining and `/s` can never show different things.
- **The Screens file area was empty on every board, and it was not a file-area bug.** The area points at the screen *override* folder: consulted before flash at playback, never written to by anything. `sd` now seeds the stock set onto the card at mount, gaps only, never overwriting, and never writing flash. A failed copy removes its own half-file, because a truncated screen on the card would override the good flash copy and play as line noise until somebody noticed.
- **Adding one form field broke registration in three tests**, each of which walked to `[ Save ]` by counting Enters. The suite reported it as "bad email refused", which is three steps from the cause. `to_save()` presses until the board gives a verdict. **A test that counts fields is a test that breaks the day somebody adds one**, and the failure never points at the field.

## Previous state (0.17.1 Block B, flashed by Rob 2026-09-19)

- Host: 392+ scripted checks in two modes, no card and with one (`BBS_SD_DIR` set). ESP32: image 1044.7 KB (68.0% of the slot), static RAM 174.6 KB (54.8%). No warnings on either target.
- Flash went 63.9% to 68.0%: FATFS, the SD protocol layer and the SPI host cost 62.9 KB, and they cost it on a board with no card too. Static RAM only moved 652 bytes, because FATFS takes its work area from the heap at mount.
- `plat::sdMount` / `sdUnmount` / `sdBase` / `sdInfo` are the new platform calls. SPI rather than SDMMC: SDMMC is faster but nailed to fixed pins, two of them strapping pins, and wants pull-ups a cheap breakout does not always have. SPI works on any four free pins and on every module somebody following the wiring page will actually have. A BBS moves kilobytes; the card is never the slow part of a 2400 baud illusion.
- **Mounting blocks and nothing hides that.** An SPI card negotiation is a few hundred milliseconds of synchronous work, so it happens at plugin start, before any caller exists, or when a sysop types `SD MOUNT` and is told the board will pause. Nothing polls for a card on a timer, which also means there is no insertion event: there is no card-detect line on this wiring, and probing the bus to find out would be the same stall repeated forever. The host stub is fast, and its comment says so, because a host stub that is quicker than the real thing is how a blocking call ends up somewhere it cannot be.
- `format_if_mount_failed` is false on purpose. A card that will not mount is far more often somebody's card with their files on it than a card that wants erasing, and wiping it to make an error message go away is not a decision firmware makes on a sysop's behalf. The three failures get three different messages, because "no card", "not FAT32" and "miswired" are three different evenings.
- Speed is capped at 20 MHz rather than the driver's 40. Dupont jumpers to a breakout are an unshielded bus, and a card that enumerates at 40 and then corrupts a read under load is a worse evening than one that is slightly slower.
- The card's screens override the stock set per file, so one custom screen does not mean supplying all of them, and pulling the card falls back rather than losing them. `sdScreensDir()` is declared in `screens.h` and defined by the plugin: the core asks "is there another place to look" without knowing plugins exist.
- `PF_SD` used to mean "refused until the SD card lands". It now means "this plugin's files live on the card", and such a plugin gets `<sd>/p/<name>/`, is refused when no card is mounted, and has its `storageBytes` weighed against the card rather than against a flash partition it will never touch. No fallback to internal flash: a plugin that quietly writes somewhere other than where it said would leave a sysop pulling the card and finding nothing on it.
- `PF_EARLY` is new and exists for exactly one situation: `plugins::begin()` runs those plugins first, because whether a `PF_SD` plugin may start depends on `sd` having already had its go at mounting. Registry order would have given the same answer today and a different one the first time somebody tidied the list.
- **Bug found by the new plugin, not caused by it:** `tableCount_` was only reset in `Bbs::begin()`, never on a config reload. A reload stops the plugins and starts them again, each registering its command table on the way up, so the table grew by the number of running plugins every time until it was full; from then on whichever plugins came last were running, shown as running, and answering "Unknown command" to their own verbs. It needed a reload to show, so nothing caught it, and at four plugins it had been quietly costing `announce` its commands. `dropPluginCommands()` now runs before the restart, and `kCommandTables` is 12. The regression test counts HELP rows rather than waiting for the overflow, because the overflow depends on how many plugins are compiled in: a duplicate row *is* the leak, and it shows on the first reload rather than the third.

### What the code review of Block B found

Run with the `code-review` agent before the commit, on the whole diff. Seven
findings worth the name, all fixed in the same change. Worth keeping because
each one is a shape that will come back.

- **A config save unmounted and remounted the card.** `start()` is not only the
  boot path: saving any CONFIG page stops and starts every plugin. So changing
  `idle_minutes` stalled every caller's line for a full SPI re-negotiation, and
  the comments in both the plugin and the platform header asserted that could
  not happen. `start()` is idempotent now and `stop()` leaves the card alone;
  the mount is board-level state, and only `SD UNMOUNT` or a reboot takes it
  down. A plugin's own lifecycle is not the same as the lifetime of what it
  opens.
- **Unmounting with a screen open on the card.** A `ScreenPlayer` holds a file
  for as long as the screen plays, and at a page break that is until the caller
  presses a key, possibly never. Unmounting under that leaves a descriptor into
  a torn-down VFS, and the slot is reused by the next mount, so the stale handle
  can come back as somebody else's file rather than as an error. `ScreenPlayer`
  remembers whether it opened from the card, and `Bbs::closeCardScreens()` runs
  before any unmount.
- **A failed mount left the SPI bus initialised with the old pins.** The next
  attempt got `ESP_ERR_INVALID_STATE`, which the code tolerated, so the card was
  probed on the old wiring. The sysop corrects a pin in CONFIG, sees the same
  "no card found", and concludes the card or the wiring is bad. This is exactly
  the loop the wiring page sends people into. Fixed with `g_busUp`, which also
  stops the code freeing a bus it did not raise.
- **`usablePin` refused GPIO 34-39 for MISO.** Those pins are input-only, and
  MISO is an input: 36 is a good MISO pin and is what those pins are for. The
  `PluginSetting` row already allowed 0..39 for it while the validator did not,
  so CONFIG accepted 36, wrote it to `system.cfg`, and the reload silently kept
  19 while the form went on showing 36. The rejection went to the serial
  console, which a telnet sysop cannot see. A guard aimed at the legitimate
  case, which is the third shape in the review agent's own list.
- **`BBS_SD_MAX_FILES` was 5 against 18 sessions.** The sixth caller to open a
  screen from the card got the flash copy instead, silently, because a failed
  open is indistinguishable here from a file the card does not have. It is
  `BBS_MAX_NODES + 4` now, about 11 KB of heap at mount.
- **Screen lookup was directory-major, so a lower-preference format on the card
  beat the right format in flash.** Dropping one `welcome.asc` on a card to try
  the override would have taken every C64 caller off `.p40` and every ANSI
  caller off `.ans`, and it would have looked like it worked. It is
  extension-major now: for each format in the terminal's order, card then flash.
  The first version of the test *encoded* the wrong behaviour, which is its own
  lesson about writing the test from the implementation.
- **`f_getfree("0:")` was right only by accident.** The drive number comes from
  the first free FATFS slot, so `"0:"` held because the card is the only FAT
  volume. `esp_vfs_fat_info(mount, ...)` reads the drive out of the mount and
  cannot be wrong. The old call also had a bad failure mode: on a card with a
  stale free-cluster hint, which is what pulling a FAT card mid-write produces,
  it scans the whole FAT, and `status()` is called from the DASH refresh timer.
  `SdInfo` is cached in the plugin for three seconds on top of that.
- Also: a paged list holds a flat index across the command tables, and
  `dropPluginCommands()` renumbers them, so a config save under a caller sitting
  at `[More]` would resume at the wrong command. Lists are ended on reload the
  way plugin-owned sessions already were.

## Previous state (0.17.0 Block A, flashed by Rob 2026-09-19)

- Host: 392/392 scripted checks (`tools/testclient.py --backup`), 0 failures. ESP32: image 981.8 KB (63.9% of the slot), static RAM 174.6 KB (54.6% of 320 KB). No app warnings.
- Block A of the 0.17.0 plan: the partition rebalance and sixteen nodes. Blocks B (SD card), C (file areas), D (16-node list fallout) and E (queued bugs) follow, with the regression run after D.
- The data region is the same 896 KB, redistributed: `logs` 32 KB, `userdata` 608 KB (was 128), `storage` 256 KB (was 736). `storage` held 18.5 KB of screens in 736 KB because it was sized when accounts lived there too, and the hundred account cap came from the 128 KB left over rather than from anything real. `storage` stays last so `uploadfs` can only ever reach the screens. Breaking layout change: one `pio run -t erase` before the first flash.
- Static RAM went from 117 KB to 174.6 KB. That is ten more sessions at ~5.7 KB each, and it drops heap free at boot from roughly 143 KB to roughly 78 KB. Worth measuring again once the SD card driver and FATFS are in, because FATFS wants a per-volume work area and SDMMC wants DMA buffers. If it gets tight the trade is nodes, not the card.
- Sixteen nodes broke how a node is written down. `nodeChar` returned `'0' + id`, so node 10 printed as `:` and node 11 as `;`. It is gone, replaced by `nodeName` ("16", for prose) and `nodeLabel` (" 1", "16", for a fixed column), both returning a three byte `NodeStr` by value; pass `.t` to printf-family functions, because varargs will not apply the conversion operator. Digits and not letters, because `nodeByArg` parses a node argument with `strtol`: the number in the list has to be the number you type.
- Every format string that gained a column gives one back, or a 40 column row becomes 41, wraps, and a refresh screen leaves its tail behind on every redraw. `NODES` was at 60 and 39 columns exactly, so Terminal and Handle each lost a character.
- The caller log had the same bug one layer down: DASH printed `'0' + (node % 10)`, so node 12 would have shown as "2". That is worse than a wrong glyph, because it names a different line.
- DASH could not grow a row per node. It is a refresh screen that redraws from home, so a frame taller than the terminal scrolls and corrupts itself. Its node block is now `kDashNodeRows` (6) rows plus a summary, busy lines first and free lines filling what is left: a quiet board looks the way it always did, a busy one spends its rows on callers instead of on "waiting for caller" sixteen times. WHO is the paged list that still shows every line.
- `tools/testclient.py` reads `BBS_MAX_NODES` out of `config.h` through a new `config_num()` rather than saying 6 in three places. The busy line tests had started failing for a reason that had nothing to do with what they test, which is how you train yourself to ignore failures.

## Previous state (0.15.0, host-tested, not flashed)

- Host build: 385/385 scripted checks (`tools/testclient.py --backup`), 0 failures. ESP32 0.15.0: image 1001 KB (63.7% of the slot), static RAM 117 KB. No app warnings.
- A plugin declares what CONFIG should offer. `Plugin` gained a `PluginSetting` table and a `setting()` hook, both appended so the existing descriptors compile untouched. Before this, a plugin's page was built from whatever keys `system.cfg` already carried, so announce's name, owner, description, host and servers were unreachable on a fresh board: the only way to set a board's name was to know the key existed and edit the file by hand. The hook supplies the running value, so a blank means "not set" rather than "set to something I cannot show you". Undeclared keys found in the file are still listed, so nothing added by hand is dropped on a save.
- Sizing that followed: announce declares nine settings, which with the four core keys is thirteen fields, so `Form::kMaxFields` went 10 to 16. A comma-separated directory list does not fit 48 bytes, so the CONFIG value buffers are 96; the form already scrolls a value wider than its box. About 1.7 KB of static RAM.
- The wordmark is a 6x12 face drawn with CP437 half blocks (0xDB, 0xDF, 0xDC). A half block fills the top or bottom of a cell, so a text row carries two pixel rows and a letter can have a 2px stroke and a shoulder, which three cells never could. `Term::cp437` already re-encodes for UTF-8 terminals, so one file serves both. The micro sign is set at an x-height on the shared baseline with its stem below, a real descender rather than a capital squashed to fit. PETSCII keeps the old 3x5 face: 40 columns, no half-block trick, and Rob is drawing that one himself.
- Three new screens, all optional (a board without the file carries on): `rules` plays on R before anything is typed, two pages because 24 rows is the small terminal; `newuser` plays once registration succeeds; `chatin` plays on joining the room. The encryption warning deliberately stays immediately in front of the password, because putting the rules between them would weaken the one thing it exists to do.
- `showScreen()` is the plugin-facing screen call and is deliberately not `playScreen()`: that one hands the session to the screen player and returns the caller to the prompt, which is wrong for a plugin that owns the session. It is bounded by the screen ending and by the room left in the caller's timeline.
- The send-off runs however a call ends. `goodbye()` and `hangup()` were two endings and only one played a screen; both go through `exitScreen()` now, and the line is held open for `BBS_EXIT_LINGER_MS` (5 s) after the last byte is away, because a screen followed immediately by a closed socket is one most terminals never draw. Deliberate exception: a caller who never logged in gets the terse message, because the busy line and a refused password have nothing to say goodbye to and a detection timeout means the terminal type is still unknown, so an ANSI screen would arrive as line noise.
- `kUsageCol` was 13 and the widest usage string, "ANNOUNCE TEST", is 13, so the longest command on the board was the one HELP truncated. It is 15.

## Previous state (0.14.0, host-tested, not flashed)

- Host build: 364/364 scripted checks (`tools/testclient.py --backup`), 0 failures. ESP32 0.14.0: image 1000 KB (63.6% of the slot), static RAM 114 KB. No app warnings.
- 0.14.0 splits the flash by who owns what is on it. The sizing was the giveaway: `logs` was 128 KB for a log that fills about 3 KB a day. It is 32 KB now, and the 96 KB plus a slice of `storage` became `userdata` (128 KB).
- What makes it work is the ordering rule that was already there. PlatformIO's `uploadfs` writes the LAST spiffs partition, so keeping `storage` last means a filesystem upload can only reach the screens. `flashall` stopped being destructive without needing a new flag or a prompt.
- On the protected side: `users.txt`, `system.cfg`, `p/<plugin>/` (chat mail, the room ban list) and the announce token. A sysop can now reflash a board without losing its directory listing, which was the specific thing that made updates cost something.
- `syscfg::seed()` copies the shipped `system.cfg` to `userdata` once on a blank board. Without it a fresh board has no sysop password and no way to ever have staff: a board nobody can administer. Verified end to end on the host (blank user dir, seed line in the log, `BYE <password>` reaching the sysop node).
- `ziparc::livePath` routes each restored file back to the partition it belongs on, so the backup zip format is unchanged and older backups still restore. Only the three staff passwords are redacted in a download, so the announce token survives a backup and restore too.
- This is a breaking layout change: moving a partition needs one full erase (`pio run -t erase`), because the old filesystem contents sit where the new ones go. After that erase, `flashall` is safe permanently.
- Four places in the docs and one in `pio_flashall.py` still warned that flashing wipes the accounts, and one claimed `uploadfs` erases the caller log, which had not been true since the log got its own partition. Stale warnings about data loss are worse than none: they are what a sysop reads before deciding whether an update is safe.

## Previous state (0.13.0, host-tested, not flashed)

- Host build: 350/350 scripted checks (`tools/testclient.py --backup`), also under ASan/UBSan. `--only=<name>` runs one test, which is how a single failure gets chased without an eight minute wait.
- ESP32 0.13.0: image 999 KB (63.5% of the slot), static RAM 114 KB. No app warnings.
- 0.12.0: nobody types a password uninformed. Registering warns that telnet is not encrypted, offers "Would you like to know more?", and Y plays `screens/privacy.*` before the form opens. Needed `SState::AskKnowMore` and `Session::pendingForm` (a screen that leads into a form rather than back to the prompt). `PRIVACY` replays it.
- 0.13.0 is the `announce` plugin: an opt-in ~200 byte JSON POST to a directory every few minutes. Off until switched on, sends nothing about callers, and `ANNOUNCE TEST` prints the exact payload. Non-blocking socket driven from `tick()`; DNS resolved once at `start()` while the board is quiet. The directory issues a token which the board writes back to its own config with `syscfg::write()`, and the reply's `X-Seen-Address` is how a board behind a changing address learns its public address, which makes this a rough DDNS as a side effect. `share_activity` adds 24 hour call and caller-minute counts for ranking, off by default.
- Trap worth remembering: on a non-blocking socket, `SO_ERROR` is 0 while a connect is still in progress, so writability has to be the test and the error check only means anything after it. Getting that backwards works on loopback and fails on a real network.
- The directory server is a separate repository (`rwmech/unleashed_directory`, GPL v2 or later): Python 3 stdlib, SQLite, one file, 39 self-test checks. One process serves three faces by Host header: the board list, the argument, and the API. Anti-spam is three hours of sustained heartbeats plus one automatic listing per address (per `/64` on v6), never an outbound probe, because a directory that connects to whatever a stranger posts is a port scanner with a public API. Tokens are anti-hijack only and the protocol says so.

## Previous state (0.11.0, host-tested)

- Host build: 327/327 scripted checks (`tools/testclient.py --backup`), also under ASan/UBSan (run the sanitizer server under `setarch $(uname -m) -R`).
- ESP32 0.11.0: image 987 KB (62.8% of the slot), static RAM 111 KB. No app warnings.
- Help is a set of menus. `Command` gained `Menu menu` and `uint8_t rank`; the table order is the display order, so "sorted by how often it is used" costs nothing at runtime. `?` shows Main (chat commands with rank < 20 are lifted onto it), `? chat|account|staff|sysop` show one section, `? all` walks them all (`Session::helpAll`, with `Menu::Hidden` as the marker for "everything"). Section title bars come from `rowTitle`, and `helpUsage()` prints the leading `[X]` shortcut in yellow inside the word. Only the first bracket group is a shortcut: `[n]` later in a usage string is an argument and stays literal.
- Row helpers: `rowSeg`/`rowEnd` build a coloured row while counting columns, so refresh screens still pad to the full width. `statRow`/`statNum` are the label + figure + dim note layout, with `fmtCommas` for thousands separators and `markColor` so a rank marker is the same colour everywhere.
- `SYS` is a staff screen (`ListKind::Sys`); `CALLS` (`ListKind::Calls`) was written beside it but is open to every caller (`CF_NONE`, the account menu: a chart of calls per hour has no handles or addresses in it, and when a board is busy is what tells somebody when to call). Corrected 2026-10-01; the line said both were staff's. SYS needed `plat::netInfo()` (SSID, channel, RSSI, address; empty on the host) and `plat::micros()`. Scheduler timing is measured around the work in `tick()` after `select()` returns, not the wait: `loopAvgUs_` (smoothed 7/8), `loopMaxUs_`, `loopPasses_`, plus `callsBoot_` and `peakNodes_` counted in `openSession`. CALLS buckets the caller log into `callHours_[24]` in one pass before drawing.
- Chat gained the room command set, moderation and messages, all in `src/plugins/chat.cpp`. Squelch and away notes are per node (`g_squelch`, `g_away`), cleared on logoff and cleared out of everybody else's mask when a node drops, so a new caller never inherits one. Notices (anything not starting with `#`) are never squelched. The room ban list is a plain file in the plugin folder. The vote to kick only opens with no staff in the room and three or more callers, needs two thirds of everyone but the target, closes after 60 s from the plugin's `tick`, and can only remove somebody from the room.
- Messages are a fixed-size record file (`p/chat/mail.dat`) rewritten through a temp file; RAM holds only the addressees and dates (`g_mailTo`, `g_mailAt`) so "you have mail" costs no reads. 512 characters, 14 days, configurable. Documented plainly as not private.
- **Mail is never replaced (0.17.11). The old behaviour was wrong and Rob was right to call it out.** It held one message per account and a new one *replaced* an unread one, telling the sender "(replacing the one they had)" as though that were a feature. Somebody else writing to you destroyed your mail: that is losing data and reporting success, and no storage argument justifies it.
  Now: multiple messages per person, oldest read first, and a full box is **refused** with a message the sender can act on. **How full depends on where the mail lives**, which is the shape the mail phase always wanted: 3 per person on internal flash, which is shared with the accounts and has to survive, and 12 with a card, which has room and no reason to ration. 64 slots board-wide.
  Two things this needed underneath: `mailRewrite` drops one record by position rather than every record addressed to a handle, and `mailRead` reads the slot the index found rather than searching for the handle again, which would have read the same message for ever while the rest piled up behind it. Both were invisible while nobody could have two.
- Chat colours are settings, parsed by the new `colorByName()` in the terminal layer. `showLine()` re-parses a stored line (`#2:Daytona) hi`) into node, punctuation, handle and text instead of storing colour with it. The room buffer is one `calloc` in `start()` and a `free()` in `stop()`, sized by `history` (8..2000), falling back to the default if the board cannot spare it. That is the first heap allocation outside the backup path, and it is at plugin start, never in the loop.
- `CONFIG` is the sysop's settings manager (new `CF_SYSOP` command flag: sysop only whatever the `[access]` matrix says, because it can change the staff passwords). Pages are tables of `CfgField`; a plugin page is built from the four core keys plus whatever keys that section already has. Values come from the file first, then from the running config, so a blank never means "unset by accident". `syscfg::write()` rewrites `system.cfg` key by key, keeping comments, order and unknown keys, adding a missing section at the end, through a temp file and a rename. Only changed fields are written, passwords show as a mask and are skipped unless retyped, and one session at a time may edit (a static guard released on save, cancel and `closeSession`). Saving reloads the config and restarts the plugins, and any caller sitting inside a plugin is handed back to the prompt first.
- Docs: CHAT.md (the room and messages), CHANGELOG.md (every build, kept current), README gained "What it's for", "What can call in" and "Hardware integration".
- Disclosure at sign-up (Rob): pressing R warns that telnet is not encrypted and that the password must be unique, then offers "Would you like to know more?" (a Starship Troopers nod). Y plays `screens/privacy.*` and the sign-up form opens when the screen finishes, which needed `SState::AskKnowMore` and `Session::pendingForm` (a screen that leads into a form rather than back to the prompt). `PRIVACY` replays it any time. The screen is generated by `tools/mkscreens.py` in all three terminal flavours and is deliberately plain-spoken: the honest line is that this is conversation on a five dollar chip, and the only real risk is a reused password.
- Not yet on hardware: everything in 0.11.0.

## Previous state (0.10.0, built, not flashed)

- Host build: 226/226 scripted checks (`tools/testclient.py --backup`), also under ASan/UBSan. Layouts checked through a C64 screen model (in-place errors and passwords stay on one 40-column line, title bars 39 wide).
- ESP32 0.7.0: image 923 KB (58.7% of the slot), static RAM 104 KB; session 5,688 bytes. No app warnings. Flashed by Rob.
- 0.7.0 adds: guests, input effects in place, page/broadcast alerts, title bars and closing rules on lists, staff Doing column (WHO, DASH), Wi-Fi RSSI on DASH (`plat::wifiRssi`), `guest` and `guest_minutes` keys.
- Host build: 234/234 scripted checks, also under ASan/UBSan (run the sanitizer server under `setarch $(uname -m) -R`).
- ESP32 0.8.0: image 928 KB (59.0% of the slot), static RAM 107 KB. No app warnings.
- Measured on the board (0.8.0, C64 via TeensyROM, 1 node active): heap free 143,344, heap min since boot 118,268, largest block 110,592, session 5,596 bytes x 8. Sessions are static, so extra callers barely touch the heap; the gap between free and min is transient (screens, backup staging, Wi-Fi). This is the budget plugins are sized against.
- Verified on the board: the [R]egister / [G]uest / [N]ew handle prompt, N returning to the handle prompt, in-place ACCESS GRANTED, and the MEM title bar.
- Host build: 272/272 scripted checks, also under ASan/UBSan.
- ESP32 0.10.0: image 966 KB (61.4% of the slot), static RAM 109 KB. No app warnings.
- Plugin defaults (Rob): a descriptor carries `PF_ON` (runs without a `[plugin:name]` section, `enabled = no` turns it off) and its own default read/write/admin levels. Chat is `PF_ON` with write = all, so a fresh board has a chat room and everyone can talk; serial and example wait to be switched on.
- Chat has no prompt character (Rob): the cursor sits at the start of the line, DDial style. Lines never interrupt a caller mid-sentence: the room keeps a numbered ring and each session remembers the last line it saw in `Session::ownerData` (a per-session scratch word the owning plugin gets), so held lines flush on Enter, on an empty line, or when the caller backspaces to nothing. `/s` lists the room (`/w` still works). The room buffer is 48 lines so held lines are never dropped in practice; a caller whose held lines approach the buffer is interrupted (line lifted, room printed, line put back) rather than losing anything. Per-caller rate limit: 80 lines a minute with a burst of 8 (`rate =`, 6..600), a token bucket per node; only the caller who trips it is told.
- Chat line format (Rob, from the C64 screenshot): `#<node>:<handle><bracket> text`, where the bracket is `)` caller, `*` guest, `>` co-sysop, `]` sysop. No blank lines between messages: each screen erases its own input line, prints the chat line, then redraws the input line underneath, so a caller mid-sentence keeps what they typed. The chat editor uses `F_STAY` so a sent line is rewritten in its finished form.
- 0.10.0 ships the first two plugins. chat: one room, DDial style, the plugin owns each joined session and drives the ordinary line editor, so backspace and the terminal drivers behave as usual; incoming lines print above the caller's half-typed line, which is then redrawn; a short history (8 lines) replays to whoever joins; /w lists, /q or ESC leaves. serial: the device sits on UART2 (never the console, so flashing and the monitor keep working), pins/baud/format come from its config section and can be changed live with SERIAL SET; one operator holds the keyboard (write level, T takes a free seat) while any number of watchers with read see the same stream; a watcher whose output buffer is full is told how many bytes it skipped rather than stalling the device; 1 KB of scrollback replays on join. `plat::serial*` is the new platform call; the host build loops back (or opens BBS_SERIAL_DEV) so both are testable off the board.
- 0.9.0 is the plugin API (C5). A plugin is a static descriptor (name, version, needs, hooks, commands) in `src/plugins/`, listed in `registry.cpp`, switched on in its own `[plugin:name]` section. Levels are read/write/admin against the ladder all|users|staff|co2|co1|sysop, with commands tagged `CF_READ`/`CF_WRITE`/`CF_ADMIN` (untagged counts as write, fail shut). Hooks: start, stop, tick (250 ms), onConnect, onLogin, onLogoff, onKey. A plugin can own a session (`Bbs::own`/`release`, `SState::Plugin`), which pauses the idle clock but not the call limit; that is what the serial bridge and doors will use. Each plugin gets `<fs>/p/<name>/` (PF_CORE only) and the core keeps `BBS_FS_RESERVE` free. (0.17.0 changed what PF_SD means: see the current state section.) `plat::fsInfo` reports free space, shown in MEM, DASH and PLUGINS. Config keys must sit above the first section.
- 0.8.0 is the code-review build: staff rank flags plus every fix from the three-part review of the 0.6.0/0.7.0 accounts work. Fixed: a failed users.txt write no longer deletes accounts; an unreadable users.txt is never treated as empty (`users::lookup`); the per-handle lockout no longer evicts a live counter and the per-call try count is not reset by ESC; PROFILE and USER EDIT write onto a freshly read record; the password prompt re-reads the account (lock, reset or delete while typing now counts); read-only form fields cannot be typed into and sign-up re-checks the handle; a handle held by a caller mid sign-up counts as taken; held input no longer turns a cursor key into ESC; `BBS_RX_ROOM` is 1700 so a redraw is never cut; sign-up forms get their own 2/3 minute timeout and warnings on the status line; typed passwords are wiped at hangup; the refresh footer is clamped to the row width; users.txt values keep their spaces, over-long values and bad hashes are refused with a line number, unknown keys warn instead of rejecting; the backup download streams a snapshot of users.txt; users.txt may be up to 160 KB in the zip and is checked against the uploaded max_users.
- Verified on hardware at 0.7.0 (Rob): registration works, guest login works, DASH shows Wi-Fi RSSI and it follows the signal.
- Not yet reported on hardware: the user manager and forms on the C64 (cursor moves, reverse boxes, F1, left-arrow), title bars and in-place rubouts on the C64, the PAGE alert, password hashing time, heap with 6 callers.
- Code review of the 0.6.0/0.7.0 changes: done (three reviewers: storage, forms, login flow). Pen test skipped for this checkpoint by Rob. Known and accepted: an attacker can lock any known handle for 15 minutes with 5 wrong passwords (handles are public in WHO); revisit if the board goes on the internet.

## State at 0.6.0 (host-tested, shipped inside 0.7.0)

- Host build: 202/202 scripted checks. Every test login goes through an account (`login()` registers a new handle through the form).
- ESP32 0.6.0: image 919 KB (58.4% of the slot), static RAM 104 KB; session 5,672 bytes, pool 45 KB.
- 0.6.0 adds: accounts (`users.txt`, in the backup zip, validated on upload), sign-up form, `Password:` with fx, `LoginGuard` per-handle lockout (replaced the per-IP time bank; daily minutes now live in the account), `INFO`/`PROFILE`/`PASSWORD`, `USERS` manager and `USER ADD|EDIT|DEL` under the new `USERS` permission (CO1 yes, CO2 no by default), `self_register` and `max_users` keys, input backpressure.
- Hardware checks for 0.6.0 once flashed: sign-up form and user manager on the C64 (PETSCII cursor moves, reverse-video boxes, F1 save, left-arrow cancel), password hashing time on the ESP32 (1000 SHA-256 rounds should be well under 100 ms), heap with 6 callers.

## Previous state (0.5.0)

- Host build: 149/149 scripted checks. The old GCC 9 ASan in WSL sometimes dies at startup with `AddressSanitizer:DEADLYSIGNAL` (ASLR vs new kernel); run the sanitizer server under `setarch $(uname -m) -R` (ASLR off), it is not a BBS bug.
- ESP32: image ~900 KB (57% of the 1.5 MB slot), static RAM ~81 KB, heap ~186 KB free with the BBS listening (0.3.0 figure).
- 0.5.0 adds: TCP keepalive on caller sockets (60 s idle, 3 x 10 s; lwIP `LWIP_TCP_KEEPALIVE` is on), activity LED (`activity_led_gpio`, default 2), the C3 command registry with generated 40-column HELP, `WHO n` and `DASH [n]` refresh screens (home + padded rows, last row without newline so 24-row terminals never scroll, footer shows the idle clock). The stock help screen is gone.
- Verified on hardware: the keepalive drops the sysop line when the C64 is switched off; the blue LED on GPIO2 blinks with traffic.
- Flash layout: 2 x 1.5 MB OTA app, `logs` 32 KB, `userdata` 128 KB, `storage` 736 KB.
- Hardware verified: PuTTY, C64 via TeensyROM, every PETSCII glyph (spinner 0xBE/0xBC/0xAC/0xBB, 0xC0, 0xDD, 0xA6, 0xA4), backup window download and upload.

## Next builds (approved)

0.5.0: done and bench-checked (keepalive, LED).

0.6.0: accounts, host-tested, never flashed on its own.

0.7.0: guests plus the queued notes (input fx, password in place, page alerts, list graphics, staff Doing column, DASH RSSI). Flashed; registration, guests and RSSI verified.

0.8.0: code-review fixes and staff rank markers. Flashed and verified on the board.

0.9.0: plugin API, example plugin, ABOUT screen, PLUGINS command, free-space reporting. Flashed by Rob.

0.10.0: chat and serial bridge plugins. Built, waiting for Rob to flash.

Still open on serial: autoprobe (listen at each common speed and score framing errors, a stretch goal), capture to file for later download, and hardware flow control (rts/cts keys exist in the config but the driver is set to no flow control). Rob has not yet said what is wired to the port.

0.11.0: help menus, list colours, SYS and CALLS, the chat room command set with moderation and the vote to kick, messages, CONFIG. Host-tested, waiting for Rob to flash.

**0.17.0 is specified in [NEXT.md](NEXT.md)**: the queued bugs, Wi-Fi at runtime plus Improv, and message bases, with measured size budgets and poker specified for the build after. Five questions in it are Rob's to answer before building starts.

Queued for the next build (Rob's plan, in order):

- **Bug batch after 0.22.1: DONE in 0.22.3**, except where an item says
  otherwise (MAIL's 186 ms is instrumented, not fixed; the stack low-water
  is open). Kept for the reasoning; CHANGELOG 0.22.3 has what changed.
  - **No blank line between the end-of-subject notice and the reading
    prompt.** Screenshot: `--> That is the end of that subject. Nothing
    else new here.` followed directly by `[R]eply  [Enter] Next  [P]ost
    [Q] Back:`. Rob wants a blank line after the notice. Source:
    `forums.cpp` ~1656 and ~1669, the two `notice()` calls for the end of a
    subject. **The existing check could not see it**: `testclient.py`
    ~3997 asserts `blank_before(..., b"That is the end")`, a blank line
    above the notice, and nothing about the gap below it. The fix wants a
    check for the line after the notice, run against 0.22.1 first to prove
    it fails.
  - **An effect split across a line break prints as typed.** Screenshot,
    forum message #14: `@BLINK:Special` ends one line and `Effects@` starts
    the next, and both halves show raw. Colour codes on the same message
    worked. Likely cause, **not yet confirmed**: the composer wraps as the
    caller types and commits each line with a hard newline, and the codes
    are parsed a line at a time, so a code whose text crosses the wrap is
    two unmatched halves (which `Kind::Unknown` prints whole, by design).
    Two candidate fixes to weigh when it is worked: the composer carries
    an unclosed `@...` to the next line with the word it is in, or soft
    wraps are stored as spaces so the reader's wrap (which already keeps
    codes whole) does the breaking. The second also fixes reading at a
    different width from the writer; check what mail and chat do before
    choosing. Test: type an effect that crosses the composer's margin.
    **Chat cannot hit this and mail can.** A room line is one line-editor
    line (72 characters), stored whole and wrapped only at the reader, where
    `codes::wrap` keeps a code intact (`test_room_narrow_effects`). Mail
    uses the same composer as the forums, so it has the same bug. Fix it in
    the composer or the storage, once, for both.
  - **Sysop "slowdown after BYE" is the staff screens freezing the board**
    (Rob, 2026-09-23: "Everything was smooth and awesome until I entered the
    sysop password with bye"). **Cause found from Rob's serial log**: every
    slow pass after the BYE was `node 0 SYS`, 169-170 ms each, four of four,
    and nothing slow between them. BYE itself is innocent; what changed is
    that a sysop runs SYS, MEM, DASH and PLUGINS, and those ask LittleFS how
    full it is.
    `plat::fsInfo` and `plat::userInfo` call `esp_littlefs_info`, which in
    the shipped component (joltwallet 1.22.3, esp_littlefs.c:313) calls
    `lfs_fs_size`, which is `lfs_fs_traverse` over every block of every
    file. SYS does it twice (screens and user data), so ~170 ms with the
    whole board stopped, because the loop is cooperative. **DASH calls
    `plugins::freeBytes()` on every refresh**, so a sysop with DASH open
    stalls every caller once a second, which is the "big time" feeling.
    MEM and PLUGINS pay it once each, and **`plugins::path` pays it on every
    plugin write** (the free-space guard, plugin.cpp:264).
    **The host cannot show it**: `userInfo` on the host sums the file sizes
    in a small directory on a Linux filesystem, which costs nothing.
    Same family as the mailbox fix in 0.22.0 ("a write guard paid on every
    read") and the `heapWatch` walk: an innocent-looking "how much is free"
    call that costs a full scan on the target.
    **Fix to build in the batch**: one cached figure per partition in the
    platform layer. Computed once at mount; the screens partition only
    changes on an upload or a backup restore, so it is recomputed only then;
    user data refreshed at most once a minute and only when something asks,
    so the stall is at most one per minute rather than one per refresh or
    per write. The write guard reads the cache (608 KB with 23 KB used is
    nowhere near the reserve, and a minute-old figure is fine for a guard
    with a 32 KB margin). Say "as of" nowhere on screen; it is a free-space
    figure, not a clock. Verify on the board with the slow pass log: SYS,
    MEM and DASH must stop appearing in it.
    **Also from the same log: login took 118 ms** (`node 1 -`, just after
    the login line). Password hashing, users.txt, the caller log count and
    the login hooks are the candidates; measure before guessing.
  - **MAIL opening cost 186 ms on the board** (same SYS screen). The worst
    pass since boot was node 1 running MAIL: the mailbox reads the mail
    file, on the card when there is one. Measure before changing anything.
  - **BBS task stack low-water 1,440 bytes** (same SYS screen). Not a bug
    yet, but close: an overflow panics and reboots. The known 1,729 byte
    frame in `forums.cpp` and the 0.22.0 additions are the first suspects.
    Worth an `optimize` pass on stack before anything else lands on it.
  - **FX should show the code for each effect it demonstrates** (Rob), so
    the demo is also the reference: `@BLINK:text@` beside the blink, and so
    on for scramble, type, oops, spin, dots, noise, rule.
  - **The CODES screen should point at FX** to see the effects in action.
    It does not today (checked: no "FX" in `data/screens/codes.*`). Screen
    copy is `explain`'s and the art `screen-artist`'s, all three flavours.

- **`privacy.ans` is 40 column art on an 80 column screen** (found by the ordinary-caller QA pass, 0.19.0). Measured: `privacy.ans` is 41 columns over 77 lines and four pages, while `rules.ans`, `newuser.ans` and `chatin.ans` are all 78. So the one screen a cautious newcomer reads immediately before typing a password is half width and takes twice the pages, while everything around it fills the terminal.
  Not a bug in the player: `PRIVACY_PAGES` in `tools/mkscreens.py` is hard-wrapped to 39 columns on purpose, with a comment saying so, and the ANSI build shares that text. Fixing it means re-flowing the copy at about 72 columns for the ANSI variant only, which moves every page break, so it is a job for `explain` and `screen-artist` rather than a patch. The PETSCII and ASCII versions stay exactly as they are.

- **DONE in 0.21.4** (FX gave up `F`; kept for the reasoning). **`FX` and `FILES` both claim `F`, and `FILES` has never had it** (found by the DDial command research, 2026-09-22, while surveying what the shell already answers to). `findCommand` returns the first table match and the core table registers before any plugin's, so `F` runs the effects demo. COMMANDS.md documents `F` as the shortcut for FILES, so the documentation and the board disagree and the board wins. The fix is a decision rather than a patch: `FX` is a demo and `FILES` is a subsystem on the main menu, so `FX` should give the letter up. Worth a sweep for other collisions at the same time, because nothing detects one today: a duplicate shortcut is silently the first one registered.

- **A digit in an empty file area opens a file-number prompt** (same QA pass). Area says "Nothing in here yet", then pressing `5` asks `File number:` and answers "No file with that number." It should say the area is empty. Cosmetic, and the cheap fix is to answer from the area's own emptiness rather than opening a question whose answer is already known.

- **An encrypted option, as well as plaintext, not instead of it** (Rob, 2026-09-21). Not "telnet is plaintext, live with it", but "plaintext for the machines that need it, SSH for the machines that can". That is a far better answer to the privacy argument the site and the `privacy` screen both have to make, and it costs one port.
  **SSH rather than TLS, and the reason is certificates, not crypto.** TLS means either a self-signed certificate every client warns about, or a CA and a renewal process on a board meant to sit on a shelf for a year. SSH has host keys: generate one at first boot, clients trust on first use like every other SSH server, nothing expires. `ssh board` is also genuinely simple on every OS, which was the actual requirement.
  **The constraint is RAM per session, not CPU.** The ESP32 has hardware AES and SHA so the crypto is cheap; what costs is buffers. A TLS record buffer pair defaults to 16 KB each way, tunable to roughly 12-20 KB per session with max-fragment-length; wolfSSH tuned tight is in the same range. Against 50-80 KB of free heap that is **two or three concurrent encrypted sessions on a WROOM**, which is fine because this is an option beside the ten plaintext lines rather than a replacement for them. Flash is roughly 40-60 KB against about 465 KB spare.
  Shape: a second listener on its own port feeding the same session pool, with its own cap (`ssh_nodes = 2`). A caller is a caller once they are in.
  **The gotcha is plumbing, not memory.** SSH is not a socket that can be swapped in: it has a channel layer, a key exchange and window management above TCP. The seam exists, because output already goes through `ByteSink` and the telnet layer already sits between the socket and the session, but this is a genuine port and a phase of its own, not a config flag.
  An S3 with PSRAM moves the per-session buffers off internal DRAM and makes ten encrypted sessions plausible, the same argument that already governs the node count.
  **Built as a preview in 1.1.2 part 3 (2026-09-26)**, on the telnet port rather than its own; see the 1.1.2 entry. The history below is kept. **Queued as an S3 option, not started** (Rob, 2026-09-24: "add an s3 ssh option but dont start that yet"). **Scheduled for 1.2.0** (Rob, 2026-09-25); the site says "coming in version 1.2.0" and its S3 seal reads SECURE* until a release with SSH is on disk. After 1.1.0, as its own phase, board-gated (`BBS_HAS_SSH`, S3 profiles only, the ESP32 image unchanged). It adds a way to connect, not lines: sockets stay capped at 16 on every chip, so it is still ten caller lines. SSH gives the terminal type and window size in its pty request, so SSH callers skip the detection probe. First step when it starts: a research pass on the library and its licence (wolfSSH may be GPLv3-only, which would move the combined firmware to GPLv3, and that is Rob's call; moot since 2026-09-24, when the project went GPLv3 or later, so a GPLv3 library now fits; the libssh ESP32 ports are LGPL, which fits, but their ESP-IDF 5.3.1 build without Arduino is unconfirmed), RAM per session and flash cost.

- **Doors go horizontal: a second ESP32 on the serial port, not Lua in the core** (Rob, 2026-09-21). **This replaces the Lua plan and takes it off the roadmap.**
  Rob's framing: "Id rather go horizontal on this and plug in another device to the existing one which FEELS more legit like adding BBS hardware." He is right on both counts, the feeling and the engineering.
  **It is also what real boards actually did.** Multi-node systems ran doors on separate machines and handed the caller across; the DOS world formalised it as dropfiles (`DOOR.SYS`, `DORINFO1.DEF`) and FOSSIL drivers. Adding a box to add a capability is not a workaround, it is the tradition.
  **What it saves is not small.** A Lua core is on the order of 100 KB of flash plus heap for the VM, on a board with about 29 KB of DRAM left and bulletins still to fit. It also means a door can never wedge the BBS, can be written in anything, and can be changed without reflashing the board.
  **Most of the machinery already exists.** The serial bridge plugin owns UART2, hands a raw stream to a session, and already has the one-operator-plus-watchers model. A door is that with a protocol on top, which is the same observation Rob made about terminal mode and board linking being the same capability.
  **Four things to design, and the first is the real work:**
  - **The handoff has to carry who the caller is.** Handle, rank, columns, terminal type, minutes left. That is the dropfile problem and it is why dropfiles existed. A short header sent before the stream is handed over, and it must be a format somebody writing a door in Python on the other end can parse in ten lines.
  - **A way back.** The door has to be able to say "I am finished, take them back", and the board has to be able to say "their time is up, give them back", without either trusting the caller's own keystrokes to mean it.
  - **One serial port is one caller at a time**, which is the genuine limit of this design and should be said out loud rather than discovered. Several doors means several ports, a mux, or a door box that multiplexes on its own side.
  - **Who owns terminal negotiation.** The board has already detected PETSCII or ANSI and the width; the door needs to be told rather than probing again.
  - **ESP-NOW as a second transport, not instead of serial** (Rob, 2026-09-22: "instead of serial ... the possibility of using ESPNOW to just wirelessly handle the door"). Worth having, and it answers the one-serial-port-one-caller limit, because ESP-NOW addresses several peers. **The catch, confirmed rather than recalled:** a station joined to a router is forced onto the router's channel, and an ESP-NOW peer on any other channel is simply not heard, so a router that changes channel by itself cuts the door off until both ends rescan. Frames are 250 bytes on this IDF, with a MAC-layer acknowledgement but no stream underneath, so the door protocol needs its own sequencing either way. Unencrypted ESP-NOW frames can be sent by anything in range, so a door's handoff must never be able to grant a caller anything.
    **The way through:** design the door protocol independent of how it travels (the handoff header, the "finished" signal, time running out), build it over serial first because a serial line can be watched with a USB adapter, then add ESP-NOW as a second transport with a channel-follow on the door's side and encryption on.

- **`SHUTDOWN [n]`, a sysop macro** (Rob, 2026-09-21). Announce to every node that the board is going down in n seconds, count down, then hang up on everyone including the sysop, gracefully, and stop accepting logins. A physical reboot brings it back.
  Shape: a board-level state rather than a per-session one, the countdown driven from the existing tick, and each session taken out through `goodbye()` so the send-off screen and the 5 s linger still happen. It is a macro over things that already exist, which is why it is small.
  **Four things to decide before building it:**
  - **"Stop accepting logins" should not mean closing the listener.** A closed port gives a connection refused, which is indistinguishable from the board having crashed, a dead Wi-Fi link or a wrong address, and this board's whole history says an unexplained failure is the expensive kind. Keep accepting, say "this board has been shut down by the sysop and needs restarting", and drop. The board is still powered either way, so nothing is saved by going silent.
  - **It needs a way out.** A sysop who types the wrong number, or realises somebody is mid-upload, must be able to stop it: `SHUTDOWN CANCEL`, announced to everyone the same way the countdown was.
  - **What it does to a transfer in flight.** A caller three minutes into a download loses it. Either refuse to start a shutdown while a transfer is running, or say so in the warning so the sysop can choose. Refusing silently would be worse than either.
  - **The announcements want a cadence, not a tick per second.** A line a second for two minutes is noise people stop reading, and on a 40 column screen it is the whole screen. Something like 120, 60, 30, 10, 5, 4, 3, 2, 1.
  It also has to be logged, for the same reason the caller log exists: a board that went down needs to say whether somebody did it on purpose.

- **Calling a board from a browser, via fTelnet** (Rob, 2026-09-21, raised by the
  Chromebook finding, detail deferred). A browser cannot open a raw TCP socket,
  so the only route is a WebSocket-to-telnet proxy in the middle, which is what
  DigitalOcean's web console does. The BBS world already built this:
  [fTelnet](https://www.ftelnet.ca/) is a browser terminal client written for
  BBSes (CP437, ANSI art, ZMODEM) with `fTelnetProxy` as the translator, and
  Synchronet ships `websocketservice.js` for the same job.
  **The proxy cannot be the ESP32**, and the reason is not RAM in the first
  instance: browsers block `ws://` from an `https://` page as mixed content, so
  the proxy needs a certificate, and TLS on a WROOM is two or three sessions
  before the heap is gone. It has to live on a real machine.
  Three places it could go, and the choice is about trust rather than
  engineering: a public fTelnet proxy (free, works today, a stranger sees every
  byte); the directory droplet (Rob controls it, but then the directory sees
  every proxied caller's traffic on every board including passwords, which
  fights the privacy page, and it makes the directory a dependency for boards,
  which fights "run your own directory"); or the sysop's own network, which adds
  no new trust because a sysop can already see their own LAN, at the cost of a
  second box each.
  Cheapest first step, and it needs no firmware: link a public proxy from a
  listing as an experiment, with one honest line that the connection passes
  through a third party and not to type a password that matters. That answers
  the Chromebook problem today and shows whether anybody actually uses browser
  access before committing to run a proxy.
  **Unconfirmed and load-bearing:** whether the public proxies speak `wss://`.
  unleashedbbs.com is https, so without it the link cannot work at all. Check
  before promising it anywhere on the site.

- **Doors on a second ESP32 over serial**: the transport is specified in
  the queue entry below. What runs on the far end is being designed
  privately and is not in this file. See IDEAS.local.md.

- **Board linking, DDial style** (Rob, to be designed when the terminal mode plugin is). Link two boards and the chat room spans both, so a quiet board borrows company from a busier one and neither needs more nodes of its own. That is what DDial did and it is the feature that made small systems worth calling.
  Rob's insight is the part worth keeping: **this is the same capability as dialing out.** A board that can open an outbound connection and hand a stream to a caller can talk to a modem, to a serial device, or to another BBS, and the far end being a peer rather than a terminal is a matter of what speaks on it. So linking is not a separate subsystem; it is the terminal mode plugin with a protocol on top, and designing terminal mode without that in mind is how it ends up needing rewriting.
  Sequence: terminal mode first, then linking as a protocol over it. Discuss the design when terminal mode comes up rather than now.
  Worth noting against the existing roadmap: "federation" has been on the plugin list since the start and this is what it should mean. Chat that spans boards, not a directory that spans them.
  **Rob, 2026-09-25: the "superchat".** Link not only µnleashed boards but Diversi-DIAL and GTalk-style systems too, combining groups of different boards into one chat. The site presents it as coming (roadmap, no date). When designed, find out what the surviving DDial/GTalk systems actually speak on a link before promising compatibility, and carry it over the routing middleware's protocol.

- **A thinking effect in `fx::`, in BBS words** (Rob, low priority, and a nice one). The shape is the status line a modern AI tool shows while it works: a marker and a single changing word, "Musing...", quietly cycling, and it settles on a marker. The BBS version uses the vocabulary of the era rather than borrowing that one: Dialing, Handshaking, Negotiating, Carrier detected, Connecting, Parsing, Spooling, Decoding.
  The marker is `*` (Rob), and that is the right choice for this board rather than a decorative one: an asterisk exists in ASCII, PETSCII and CP437 alike, so it lands identically on a C64, a VT220 and SyncTERM. Anything prettier would need three fallbacks and would look wrong on at least one of them. The spinner animates while the board is working and the `*` is what it comes to rest on. `fx::` already has the spinner and the typewriter to build it from, so this is mostly picking words and a cadence. Worth using wherever the board makes somebody wait, which today is the terminal detection probe and would later be a transfer starting up.

- **Explain the privacy trade honestly, and much better than it is explained now** (Rob, next directory update, and the same words belong on the board). The current line on the site says telnet is plain text because a C64 cannot do TLS and that pretending otherwise would be worse. True, and far too thin: it names the limitation and leaves a reader to imagine the risk, which they will do badly in both directions.
  Rob's framing, which is the actual deliverable here:
  1. **Open communication over the internet is radio.** You transmit, whoever is on the channel hears you, and that is the whole of it. A walkie-talkie, not a sealed envelope.
  2. **Somebody has to be trying.** Being able to listen is not the same as listening. It takes a sniffer or equivalent tooling placed somewhere on the path; the board decides who hears what, the wire simply carries it in the clear. If the radio is not switched on and tuned in, nobody heard you.
  3. **The real risk is low and not zero, and the comparison matters.** These are public conversations. What would you say in a bar or a coffee house? Somebody at the next table could hear. Now weigh that against a website that records and tracks everything by design. The BBS is the local bar. Yes, somebody could be parked outside with equipment; for almost everybody that is an edge case, and saying so is more honest than implying either that it is safe or that it is dangerous.
  4. **So: say what you would say in public, and use a password you use nowhere else.**
  Then a link after it, in Rob's words: `[read about the real risks of open communications]`, going to a page that does the long version properly.
  **Also update it wherever else this is explained**, not just the one paragraph: the board's `privacy` screen (generated by `tools/mkscreens.py`, replayed by the `PRIVACY` command and shown before a caller types a password at sign-up), the house rules page, and the new privacy section in `USERS.md`. One explanation, several places, and they should not drift.

- **Feedback and bug reports from callers** (Rob, needs the card). A caller writes a note, chooses whether it is feedback or a bug, and says which part of the board it is about; the sysop scrolls through what has come in. Stored on the SD card and `PF_SD`, so a board without a card simply does not offer it.
  Fits the shape already built: a plugin with its own folder on the card, a `Form` for writing one (the kind is an `FF_CYCLE`, the body an `FF_TEXTAREA`), and the sysop's list is exactly what the new `rows()` hook and `startPluginList` exist for. Plain text on the card for the same reason `FILES.BBS` is: a sysop can read the lot on a laptop with the card in hand, and a bug report that can only be read through the thing that is broken is not much of a bug report.
  **Worth deciding before building:** a caller who can write is a caller who can fill a card, so it wants a cap and a rate limit per handle from the start rather than after somebody discovers it. And guests: let them report, since the login is often what is broken, but record that it was a guest so the sysop knows there is no account to reply to.
  One thing to confirm with Rob: "an area to list the bug" reads as a field naming which part of the board it concerns, chat or files or logging in, so a sysop can sort them. Confirm before building in case he meant a file area.

- **Directory: moderation, reports and a way to enforce the rules** (Rob, next directory round). The house rules page exists and nothing enforces it, which Rob's point covers exactly: rules you cannot enforce are not rules. Wanted: block a listing, a UI to do it from, and community reports where more than three hold an account for review. Optional for anybody else running a directory, but Rob's has to have it.
  The `reports` table is already in the schema (`board_id`, `at`, `address`, `reason`) and nothing writes to it, so the storage is there and the feature is not.
  **Four things to get right, each of which is how this goes wrong:**
  1. **The report button is itself the abuse vector.** Three reports taking a board off the list means three people, or one person with three addresses, can delist a competitor. Dedupe by reporter `/64` the way listings already are, rate limit reports per address, require the three to be from distinct networks, and keep the reporter's address so a pattern of malicious reporting is visible. It will still be gameable; the aim is to make it cost more than it is worth.
  2. **Held must never be silent.** A board that vanishes with no explanation is the exact bug just fixed, where reconnecting was what delisted it. A held listing has to be visible to its own sysop: the announce reply already carries `X-Listing-State`, so `held` belongs there with a reason, and the board shows "held for review" instead of quietly disappearing. That part belongs in `PROTOCOL.md` even though the policy does not, so any directory can express it.
  3. **A UI means authentication, and the site has none at all today.** No login, no sessions, no JavaScript by choice. That is the largest piece of this and it should be decided deliberately rather than grown: a signed token in a URL, HTTP basic auth behind TLS, or no web UI at all and an extension to `dbtool.sh`, which is already the shape for "a human fixes the database". Worth asking whether the review queue actually needs a browser.
  4. **Reversible, and with a record.** Every hold, release and block keeps who did it and why, for the same reason the caller log exists. A moderation action nobody can audit is indistinguishable from a bug.

- **Directory: pin Unleashed HQ at the top** (Rob, for the next directory round, not the board). Rob's board is the reference copy and he wants it first in the list always. His framing: no new protocol codes or signals, the server just holds static text about the board and pulls the live figures from the ordinary record, so the board keeps announcing exactly as every other board does.
  Shape to build: a config value in the systemd unit naming the pinned listing (`DIRECTORY_PIN_*`, alongside the other settings) rather than a literal in `server.py`, and the static blurb in a file beside `pages/`. Live fields, callers on, last seen and uptime, come from the database row as now.
  **Render it as a marked row above the list, not as an unexplained first place.** The directory's whole argument is that nobody is privileged on it, `PROTOCOL.md` and the README both say a directory nobody can replace would contradict the point, and a hidden pin is the sort of thing somebody eventually finds by reading the source. A visible "reference board" row is honest, and it is more useful to a newcomer than a silent number one, because what they actually want to know is where to call the implementation the software came from. Making the pin a config value keeps "run your own and pin your own" true.

- **A disk activity light, with selectable styles** (Rob, 0.17.1, **high priority**, wanted soon, for a retro case build). The machinery is already there: `plat::activityLedBegin` / `activityPulse` / `activityTick` blinks a network LED with a 40 ms pulse, and a disk light is the same pattern on a second pin. What it needs is a `plat::diskPulse()` called from the places that actually touch storage, which is about eight call sites (`ScreenPlayer`, `users`, `calllog`, `syscfg`, `ziparc`, the plugin paths, the SD plugin) rather than one hook, because the board calls stdio directly and there is no single chokepoint. Styles worth having: flicker with a minimum on-time so a 2 ms read is still visible (IBM PC), solid for the whole operation with a slow blink on error (1541, and the board has real error states to drive that from), on for a second after the last access (Apple II Disk II, whose motor kept running), and PWM breathing via LEDC for free. **Settled: one NeoPixel, driven by RMT.** Rob has plenty of them, and colour carries the distinction that would otherwise have needed two lamps: amber for the card, cool white for internal flash, a slow red blink for a real error such as a failed card read, and a dim idle glow so the case looks alive. One hole in the panel.

  **Pins are settled, from Rob's schematic (2026-09-20).** `J1` is the pixel: pin 1 GND, pin 2 (+) to VIN, pin 3 data to **GPIO13**. GPIO13 is a good choice and worth recording why: it is not a strapping pin, has no boot-time role, and RMT can drive it. `J4` on the same sheet is the SD card, D23/D19/D18/D5 plus GND and 3V3, which matches the SPI wiring already in the config.
  **Level shifting: raised, and settled by Rob, no shifter.** The schematic powers the pixel from VIN at 5 V while the ESP32 drives data at 3.3 V, and a WS2812B's datasheet logic high is 0.7 x VDD = 3.5 V. I flagged it; Rob uses the 5 V variants and has built these for years without a shifter, which is the common real-world result rather than a lucky one. Settled, do not raise it again.
  What goes in instead, and it is good practice regardless of levels: **330 to 470 ohm in series on the data line at the pixel**, which damps reflections on the stub and is frequently the thing that makes a 3.3 V driven 5 V pixel behave, plus **100 nF across the pixel supply** and bulk electrolytic on a bank for inrush.
  **The ten-pixel IMSAI-style bank Rob wants next is a different power problem**, and it is worth designing for now rather than discovering later: ten pixels at full white is roughly 600 mA, past what VIN off USB will hold up and far past the 3V3 regulator. That board wants its own 5 V feed plus the diode trick or a proper level shifter. The firmware side is nearly free, since a chain is the same RMT channel with more bytes in the encoder.

  No library and no bit-banging. `esp_driver_rmt` is already in IDF 5.3.1 (`rmt_tx.h`, `rmt_encoder.h`, confirmed on disk), it is hardware-timed, and it costs one entry in `src/CMakeLists.txt` plus a small encoder. Bit-banging WS2812 needs 150 ns tolerance held in a critical section with interrupts disabled, on a board that is also running Wi-Fi; the RMT peripheral exists precisely so nobody has to.

  Electrical note for the build: WS2812B reads data high at 0.7 x VDD, so a 5 V pixel wants 3.5 V and the ESP32 drives 3.3 V. Marginally out of spec, works most of the time, and "most of the time" is the worst kind of fault. Powering the pixel from 3.3 V is dimmer, free and entirely in spec, which for a panel indicator run dim is the right trade. A signal diode in series with 5 V is the alternative if full brightness is ever wanted.

- **Accounts: "Address" becomes where a caller hails from** (Rob, 0.17.1). A town and a country, not a postal address: nobody should be typing their street into a plaintext telnet board, and the field has always been asking for the wrong thing. One row in `kUserFields` plus the label, and the stored key stays `address` so existing `users.txt` files are untouched.
- **Accounts: say on the form which fields are private** (Rob, 0.17.1). Confirmed by reading the code rather than assuming: `email`, `address` and `phone` are `UF_PRIVATE`, and `cmdInfo` shows a private field only to the account's owner or to somebody holding `PERM_USERS`, so the posture is already right. What is wrong is that a caller typing their phone number at sign-up is told nothing about who can read it. The form needs the note next to the field, at the moment of typing, not in a policy screen somewhere. `UF_PRIVATE` already marks exactly the right set, so the note can be driven off the flag rather than written out per field.
- **Profile text should word wrap, with the effects** (Rob, stretch). The profile is four rows of 37 columns on a C64 and is currently stored and shown as typed. Wrapping it on output means wrapping on a column count that differs per terminal, which is why it is a stretch and not a line of code.
- **MEM should show the SD card's free space when one is mounted** (Rob, 0.17.1). It reports flash today. `plat::sdInfo()` already returns the figures and the sd plugin already caches them.

- **Mail as a subsystem, like FILES and FORUMS: 0.22.0, next** (Rob,
  2026-09-22: "Mail is still not a subsystem like forums and chat. Need that
  implemented." and "we cant read other mail without deleting, need that
  full list of emails to be able to select and then reply."). Today `MAIL`
  shows the oldest message and forces R, S or D before the next one can be
  seen, so a box of five is read strictly in order and a kept message
  sits in front of everything behind it. Build from `internal/ux-message-boards.md`
  sections M0 onward (the mailbox list, the reading screen, the composer),
  which were specified and not built, the same mistake as the forums.
- **Pages, broadcasts and SHUTDOWN warnings only reach a caller at the
  main prompt** (found writing the 0.22.0 long help). `deliverMail` needs
  `SState::Shell`, so somebody in chat, files, forums or the mailbox gets
  nothing until they come out, and a caller in the room through a
  SHUTDOWN countdown is hung up with no warning, which `serviceShutdown`'s
  comment says cannot happen. Wants a plugin hook to take a notice at a
  moment the plugin chooses (the room already has `interrupt()`); a real
  bug, first thing after 0.22.1.
- **The backup zip may be bigger than the partition it stages on** (the
  docs agent, 0.22.0): `BBS_ZIP_TOTAL_MAX` is 360,000 and staging goes to
  `storage/.staging`, which has been 256 KB since the 0.17.0 rebalance.
  SCREENS.md used to explain the cap as "room for a second copy" of a
  768 KB partition. Measure a real upload before deciding which moves.
- **COMMANDS.md's staff section is one table broken by prose**, so GitHub
  renders most of it as text with stray bars. (PLUGINS.md's hook table was
  checked in 1.1.0-dev.5: listDone, onPresence, onBytes, onRename, setting
  and status were already there, and liftInput and restoreInput were
  added.) A docs pass of its own.
- **RAM, from the 0.22.0 report**: the backup `exp_`/`imp_` union (3,872,
  third time recommended), static `UserRec` scratch to locals (10,824, read
  SYS stack free first), compose/form pooling (11,856), Session and UserRec
  field reordering (~600 for nothing), the serial bridge's 1 KB buffer
  allocated at start like chat's history.
- **Forums and mail onto `composer`** (0.22.0 left two copies of the key
  driver standing so as not to re-plumb both in the same batch).
- **Information pages in the backup zip.** Their titles and levels are in
  system.cfg and so are backed up; the text in `p/info/` is not, and the
  zip validator refuses other folders, the same as mail today.
- **Writing an information page from the room** (`/i3=`): it answers with
  the INFO command for now, because the room owns the keys the editor
  needs. And phase 2 of the login link: playing pages marked for login.
- **First S3: Waveshare ESP32-S3-LCD-1.47** (Rob, 2026-09-22, arriving
  2026-09-23, "we'll likely try getting it to flash"). ESP32-S3R8: two
  cores, Wi-Fi, 16 MB flash, 8 MB octal PSRAM, a TF slot on the board, a
  172x320 ST7789 LCD and an RGB LED. The first run of anything but the
  WROOM, so it is what turns "S3 should work" on the website's board table
  into a measurement. What it needs, none of it built yet:
  - a PlatformIO environment of its own (not a fork): `esp32-s3` target,
    16 MB flash, octal PSRAM (`CONFIG_SPIRAM_MODE_OCT`), its own
    `sdkconfig` defaults, and the same 4 MB partition layout to start with
    so nothing else moves on the first flash.
  - the TF slot's pins from Waveshare's own schematic, not from memory. The
    `sd` plugin speaks SPI on configurable pins; if the slot is wired for
    SDMMC, SPI mode still works on the same lines (CLK, CMD as MOSI, D0 as
    MISO, D3 as CS), so it is a config change if the pins are free.
  - the console: the S3's native USB is USB-Serial-JTAG, not a UART bridge,
    so flashing and the monitor go through that and the serial bridge
    plugin must not claim those pins.
  - the RGB LED is the disk light's first real target, if it is a WS2812
    on an RMT-capable pin.
  - **Pin rules per chip** (Rob, 2026-09-23: "The esp32s3 variants might use
    the pins"). `syscfg::pinProblem` refuses GPIO 6-11, the classic
    ESP32's flash pins. The S3's flash and PSRAM pins are different (about
    26-32, more on octal-PSRAM parts), so the refuse list must come from
    the target chip, not a constant. Every pin setting (LED, button, SD,
    serial, both lights pins) goes through the one function, so this is
    one change. A board profile may also default the lights' drive pin to
    an onboard WS2812. Take the pin from the board's schematic, not from
    memory.
  - **Keep the WROOM the floor.** Same node count and same sizing to start;
    PSRAM for the session pool (`CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY`)
    is a separate, measured step afterwards, not part of getting it to boot.
- **Seeded screens must not shadow newer stock ones** (found 0.21.9, when
  the welcome changed and a board with a card would never have seen it).
  `sd` seeds the stock screens onto the card, gaps only, and the card wins
  at playback, so every later change to a stock screen is invisible on a
  board with a card. A sysop's own edit must still win. The shape: record
  a hash of each file as seeded (a small manifest beside them); at mount,
  a card copy whose hash still matches the manifest is unmodified and gets
  replaced when the flash copy differs, and one that does not match was
  edited by the sysop and is left alone. Until then: delete the card's
  copy after a flash that changes a screen.
- **Firmware: show why the directory holds or bans a board.** The directory
  moderation design adds `X-Listing-Reason` (one ASCII line, at most 120
  characters, after `X-Listing-Token`). `announce.cpp` already reads
  `X-Listing-State` into a 16 byte `g_state` and the whole reply into 768
  bytes; read the reason into 121 bytes and show it under the state in
  ANNOUNCE. Waits for the directory change.
- **Phase: mail worth the name** (Rob, after message bases). Today chat owns mail: one message per account, 32 slots, 512 characters, readable only from inside the room. Wanted: read and **reply from the main prompt**, not just in chat. And with a card present, mail that is not rationed. Rob's framing is two tiers, a small one that works on any board and a larger one the card unlocks. Design note for whoever builds it: make that one plugin whose storage moves, not two plugins with two mailbox formats. Two would mean two file layouts, two sets of commands and a migration the day somebody adds a card, and the tier is a property of where the files live rather than of what the feature is.
- **DASH at 80 columns: show the address** (Rob, 2026-09-21, part of the dashboard rework below). When DASH gets its width-aware layout, spend some of the new room on the caller's IP: on the last-calls block and on whoever is online now. `LAST` already shows the address to a sysop on a wide terminal and DASH does not, which is backwards, because DASH is the screen a sysop leaves open.
  Rob, in the same breath and worth keeping because it is a judgement on the design rather than a feature request: **"Nodes looks better than dash IMHO."** DASH is a refresh screen built as one fixed frame; NODES is a plain list that simply lays out well. Before adding anything to DASH, work out what NODES is doing right, because the answer may be that the dashboard should be built the way NODES is rather than given more fields.

- **Phase: the sysop dashboard reworked as a real screen** (Rob, after the above). DASH is one fixed frame sized for 80 columns and it is already too small for what it wants to say: sixteen nodes do not fit, so it shows six and a summary. Wanted: know whether the terminal is 40 or 80 columns and lay out for it, and on 40 columns page through several pages of the same information. Arrow keys to move between pages and a clear way out, rather than the current "any key stops it". That makes it an interactive screen rather than a refreshing list, which is a different thing from everything else in the shell and is why it is its own phase.

- **Going invisible should look like hanging up, and coming back like calling in** (Rob, 2026-10-04, queued: "When enter lurk the sysop vanishes which is fine but it should show them hanging up if they are visible. The reverse should be true. This gives true 'Lurk' not just vanish"). Today a visible sysop who lurks simply disappears from WHO, NODES, DASH and the room, which reads as a glitch rather than as somebody leaving. LURK (and HIDE, the same shape) should print exactly the leave notice a real logoff prints, and SHOW should print exactly the arrival notice a login prints, so the story a caller sees is complete.
  - **The test of it is indistinguishability**, which is the rule this board already applies to rings: the words and the timing must not tell a lurk apart from a real hangup, or the lurk is worse than vanishing because it is a tell. So reuse the leave and join paths rather than writing new wording, and send the bell a join already sends.
  - **The notice is a fiction and the delivery is not:** a lurking sysop stays in the room and keeps receiving every line. Only the visible side changes.
  - **Do not announce a departure that never arrived.** A sysop who was already invisible (elevating straight into a hidden node, or SHOW while already shown) prints nothing. The notice follows the change of state, not the typing of the command.
  - It belongs with the `onPresence` hook in the entry below, since both are "what the outside can see about who is on has changed": one hook, and the notices and the announce nudge both hang off it.
- **SHOW, HIDE and LURK do not update the directory, and they change what it shows** (Rob, 0.17.1). Verified: `Bbs::publicBusy()` counts the sysop line only when that session is visible, exactly so a board with somebody on it does not advertise itself as empty. So toggling visibility changes the figure the directory publishes, and nothing tells the announce plugin. Only `onLogin` and `onLogoff` nudge. The fix is not three calls bolted onto three commands: the right shape is one optional hook meaning "what the outside can see about who is on has changed", called from login, logoff, SHOW, HIDE and LURK, with announce hanging its nudge on that instead of on the two login hooks. Guests and the busy line come free that way, and so does anything later that changes the public count.

- **The ANSI form highlight bleed: DONE, and it was already fixed.** Investigated 2026-09-20 by driving a real ANSI session and rendering the attribute stream rather than reading the code.
  **Root cause, and it is a good lesson.** `Term::reverse(o,false)` used to emit `ESC[27m` and nothing else. **ANSI.SYS never implemented SGR 27 and SyncTERM does not act on it**, so reverse simply stayed on. Meanwhile `Term::color()` emitted `ESC[1;33m`, which sets bold and a foreground and clears *nothing*, so the stuck highlight survived every colour change. Only the non-bold palette entries happened to clear it, which is exactly why some rows looked fine and others were filled blocks.
  The orange came from one path: `Form::fail()` calls `fx::blink` (leaves reverse on), then `drawButtons()` whose LightGreen and LightRed clear nothing, then repaints the focused label in Yellow. Yellow under a stale reverse is orange.
  **Fixed by `2f928fa` in 0.17.1 Block B**, in the terminal layer rather than the form: every colour now leads with SGR 0, and `reverse(o,false)` re-asserts the colour instead of sending SGR 27. It was fixed as a side effect of the Block B reverse-video work and nobody connected it back to this report. All 23 `reverse()` call sites were checked and are balanced.
  **The method is the part worth keeping**: a screen model that *ignores SGR 27 the way a real terminal does*, run against both the Block A tree and the current one. A model that honours SGR 27 shows Block A as clean, which is precisely why this never showed up in testing and only ever appeared on Rob's terminal. The suite's `plain()` strips escapes, so nothing in it could ever have seen this: the bleed **is** the escape stream.
  Regression check added and verified to fail against the Block A tree: one reverse run per frame, it is the focused box and not a label, and every colour clears the attributes before it.
- **The `Again` field's solid box is not a bug**, corrected from the original report. An empty *focused* field is 27 reversed spaces by design, and the unmasked `Name` field renders identically when focused and empty. Stars do echo into `Again`; the screenshot caught the form between the two password entries. **Worth a UX note rather than a fix:** a solid block is indistinguishable from "my typing is not echoing", which is why it was reported as a bug in the first place. Fold that into the menu and theme rework.
- ~~**The ANSI form leaves highlight behind and hides typed password characters**~~ (Rob, seen on SyncTERM at 0.17.0 Block A while re-registering on the freshly erased board). Two symptoms in one screenshot of NEW ACCOUNT: moving between rows leaves a filled orange block sitting across the Name, Email and Address labels, so the reverse-video attribute from the selected row is not being cleared off the rows it left; and the `Again` field draws as a solid filled box with no stars while `Password` above it shows its stars correctly. Rob's instruction: fix it in QA when Block B is under way, with `bbs-qa` driving a real ANSI session rather than by reading the code. Worth checking on PETSCII and plain ASCII in the same pass, and worth checking whether it predates Block A: the form renderer was not touched by it, and accounts surviving a reflash is exactly why nobody had opened this form in a while.
- The window title reaches SyncTERM with the micro sign mangled ("SyncTERM - \u25c6nleashed"). Low priority, but it is the same class as the `??nleashed` bug: a µ crossing a layer that does not know its encoding.

- **DONE in 0.22.1.** Wi-Fi credentials move out of `include/secrets.h` and into `system.cfg` on the `userdata` partition, then Improv Wi-Fi Serial so a browser can provision a board over the same connection it flashed it with. This is the prerequisite for a web installer: today the SSID and passphrase are compiled in, so any published binary carries whoever built it's home network password, and a shared binary could never join anybody else's network anyway.
- A web installer page in the style of WLED, once the above lands: an ESP Web Tools manifest, the binaries in a `releases/` directory with the third-party licences, and the directory server hosting a copy while the firmware repo is private. Two things it must get right: build the release **without `include/secrets.h`** (enforce it, e.g. a release environment that errors if the file exists), and set the manifest's `new_install_improv_wait_time` above the default 10 s, because a first boot after an erase formats three LittleFS partitions before Improv starts listening.
- **Chat shows the room list by itself every so often, and DDial's answer is five minutes** (Rob, "see what DDial did"; asked again 2026-09-22 and this time the source turned up). An earlier note here said the behaviour was undocumented. It is not: the **original Diversi-DIAL installation manual** is reproduced on <https://www.ddial.com/archives.php> and says it in one line.

  > THE /SP LISTS: Every 5 minutes during a link, each station sends an abbreviated form of its /S list to the entire network. This way, people on remote stations can tell who is on the other stations which our linked.

  **So the thing that auto-populated was the network roster, not the local one.** Nothing in the manual reprints your own station's `/S` to your own callers on a timer; `/S` is on demand, and the 5 minute timer exists because a linked station cannot see who is on the other end any other way. Rob's memory of the cadence is right and the mechanism is worth knowing, because it lands directly on the board-linking item further down: **the periodic roster is how presence crosses a link**, and building it as a local timer now means building the wrong half of it.

  Three details from the manual that are better than anything I would have designed, and all three are free:
  - **A caller can switch it off for themselves.** `/CS` (also `/CL`, `/CM`) mutes the `/SP` traffic, "if you get tired of watching all the /SP messages go by", and `/CS` again brings it back. A board-wide interval alone is the wrong shape: the person who finds it noisy is not always the sysop.
  - **It lists account holders only.** "The /SP list shows only the people with PASSWORDS (it skips the 'Twits')." That maps exactly onto this board's accounts-and-guests split, and it is also the honest list, because the point of the roster is who you can `/P`.
  - **It is explicitly a no-op when there is nothing to report**: "/SP never does anything unless there is a remote station on your channel." The same instinct as only printing when the room has changed, which was already the proposal here.

  **Five minutes is a default, not a constant, and it is the rotator's interval rather than the roster's own.** The 1989-90 VZ/Ff mods documentation is explicit that `/SP` "only works during links, and usually is timed like rotating messages", and the rotating messages are the thing with the setting: Basham's manual gives `/Ann` where nn is 01 to 99 minutes, with "One advertising message appears every 5 minutes (or set interval with /A)". So DDial had **one timer with two kinds of payload on it**, not a roster timer and an advert timer.

  **GTalk agrees, checked in its source rather than its docs**: `cmd_system_list` is reachable only from the `/S` command table entry and nothing calls it on a timer, while the one timed printer is the rotator, again with a sysop-set interval in minutes.

  **So the thing to build is the rotator, with the roster as one of the things it can rotate**, default 5 minutes because that is DDial's own default, rather than a `roster` timer that would be the wrong shape twice over. Through the existing held-line path so it never lands mid-sentence; accounts only; a per-caller mute; and one check DDial did not have, **only print it when the room has actually changed**. DDial was pushing a whole network's worth of names that differed every time; ten local names that have not moved in five minutes is noise, and this board is the standalone station DDial had no reason to print at.

  That also puts the `/I0`-`/I9` information pages on the same mechanism rather than beside it, which is what DDial actually had: the message slots joined the rotation by starting with a semicolon.
- Node lists should say what a caller is doing before they have a handle (Rob). Checked on the host: WHO says "(connecting)", DASH says "(logging in)", NODES says neither, so the gap is real but narrower than it looked. Make all three agree, and prefer "logging in" once detection is done.
- A sysop page (Rob): a caller can ring for the sysop and the sysop can answer, the way every board had. PAGE exists caller to caller; this is the one that gets the operator's attention wherever they are, and needs a way to be away, a way to decline, and something that does not let one caller ring a bell forever.
- A bell when somebody logs in and when somebody joins the chat room (Rob). Neither rings today: the only bells are pages, broadcasts and form errors, so a caller arriving is silent. Wants the same treatment as a page: bell, then the notice.

### Wide terminals: rowWidth unclamped (0.17.10)

- `Bbs::rowWidth` returned `(cols < 40 ? cols : 40) - 1` with the comment "lists and menus are laid out for 40 columns everywhere". That one line is where most of the board's wasted screen came from. It was always per-caller, since `cols` comes from the session; only the clamp made it narrow. Now it is `cols - 1`, capped at 132 because a 200 column reverse-video bar is a stripe rather than a design.
- **An unknown width gets 40, not 80.** A terminal that never said how wide it is has not promised anything, and a row that wraps is worse everywhere than a row that is short somewhere. Only terminals that actually report a width get the benefit.
- Most of the board followed for free, because it already derived from `rowWidth`: the HELP description column, the CALLS histogram, the refresh frame truncation, every bar, rule and padded row.
- **Two real bugs fell out of it, both latent.** The refresh footer did `buf[rowWidth(s)] = 0` into a 64 byte buffer, which at 79 columns is a stack smash and crashed the board. And `SYS` formatted its value column with `%9.9s`, where the `.9` is a truncation: the board reported its own address as "192.168.0" with the host part missing. **A misaligned value is untidy; a truncated one is a wrong answer somebody acts on.**
- The suite had the old clamp written down as a requirement, "every HELP line fits 39 columns", for a caller detection gives 80x24. SCREENS.md's 39 column rule is about screen *files*, which have to suit a C64, not about rows the board draws.

### Small things fixed in the same pass

- **"Address" is "From"** (Rob). A town and a country, not a postal address: nobody should type their street into a board whose own sign-up screen says nothing here is encrypted. The stored key stays `address`, so every `users.txt` already written keeps working.
- **Private fields say so while you are typing in them.** `FormField` gained a `note`, shown on the status line for the focused field and driven off `UF_PRIVATE` rather than written out per field. The posture was already right; a caller entering a phone number was simply never told, and a policy screen elsewhere is not an answer.
  Trap worth keeping: `Form::f_` is a pointer that `begin()` aims at `s.fields`, so setting a note through the Form before `begin()` dereferences whatever the last form left there. On a fresh session that is nothing at all, and it crashed the board the moment anybody opened the sign-up form. Notes go on `s.fields[]` directly.
- **WHO, DASH and NODES agree on a caller with no handle yet.** They said "(connecting)", "(logging in)" and "(no handle)" respectively. One `preLoginName()` now, which keeps the genuinely useful distinction between still detecting the terminal and waiting for a password, and drops "(no handle)", which described the record rather than the person.

### The shell and menu rework: done in 0.17.9, except themes and the door hold

Seven of Rob's nine, and the two left are the ones that want design rather
than editing.

1. **A blank line after ACCESS GRANTED.** The welcome ran straight into the
   password and read as one crushed block.
2. **The login speaks in sentences.** "Connected to node 1 of 10 on Sun 20
   Sep at 22:07." / "Time brought to you by NTP." / "You're the 1st caller
   today and have 60 minutes." The caller count comes from
   `calllog::countSince(clk::todayStart())`, one pass over at most fifty
   records, once per login: right across a reboot and across midnight with
   no state to maintain.
3. **The sysop arrives visible.** `d.visible` was false on elevation, so a
   board could have its operator on it and look empty to every caller, which
   is the opposite of what a sysop node is for. Invisibility is what you ask
   for with LURK. The elevation also calls `presenceChanged()` now, because
   the public count moved.
4. **`?` fits one page.** 11 rows, no pager. It used to stop at `[More]`
   every single time, which teaches people to mash a key through it and then
   they never read any of it.
5. **The main menu is what callers use**: WHO, PAGE, G|BYE, FILES, CHAT,
   MAIL. HELP, INFO, TIME, LAST, CLS and ABOUT moved to `? account`, because
   they are the board describing itself rather than what anybody came for.
   **G and BYE are one row**, `[G] | BYE  log off (G asks first)`: a caller
   does not need both explained.
6. **DESC is gone from the shell** and lives in the file manager as `D`.
9. **Menus advertise Q/ESC**, and the help footer is a grammar built from
   `menuName()` so it always lists exactly what `menuFromText()` accepts:
   `?|H|HELP [CHAT|ACCOUNT|STAFF|SYSOP|ALL]`.

Still open from the nine: **7, the files door being wiped by the first
keypress** (wants the `fx::` loading effect, same piece of work as the
thinking effect), and **8, themes**, which is a decision between a CONFIG
colour page and a `theme.txt` on the card.

**Two regressions this caused, and what they teach.**

- **`CF_HELPONLY` on BYE took staff access off the board.** That flag means
  "never dispatched", and BYE is both how a caller logs off and how staff
  elevate, so `bye <password>` became "Unknown command". `Menu::Hidden` is
  what keeps a command off a menu; the flag decides whether it runs at all.
  The suite caught it as 139 failures, which is the system working.
- **`publicNodes()` started advertising 11 nodes.** It adds the sysop line
  when the sysop is visible, which is correct and documented, and only
  looked wrong because the sysop used to start hidden. The board was right;
  the test had encoded the old default.
- The test client's `node()` parsed `"Node (\d) of"`, which the reworded
  login broke and which could never have read a two digit node anyway. It is
  `node (\d+) of`, case-insensitive, now.

## The shell and menu rework (Rob, 2026-09-20, the next block)

Nine items from one sitting with 0.17.3 on the board. They are one piece of
work, not nine: every one of them is the shell's presentation, and doing them
separately would mean redrawing the same screens five times. **`tty-ux`
specifies the layout before any of it is written**, and the wide-terminal
`rowWidth` item below is part of the same block.

1. **A linefeed after ACCESS GRANTED or DENIED.** Login runs straight into
   the welcome with nothing between them and it reads as one crushed block.
2. **Say more at login, in full sentences.** Rob's copy, close to verbatim:
   "Welcome back <user>. Connected to node 1 of 10 at <date time>. Time
   brought to you by NTP." then a blank line, then "You're the 7th caller
   today and have 60 minutes for this session." then "[H]ELP for commands."
   The NTP mention is deliberate: it is a small brag and it tells a sysop the
   clock is real.
3. **A sysop who elevates with BYE stays visible.** Today elevation lands
   them lurking, which is backwards: the common case is the sysop being
   around, and invisibility should be the thing you ask for. New wording:
   "You've been switched to the SysOp node. / Node 1 is free for callers. /
   Shown in WHO, use LURK to become invisible. / HELP for commands."
4. **`?` must fit one page.** It pages every single time, which trains
   people to hammer a key through it. One screen, no `[More]`.
5. **Reorganise the menus by what people actually use, and write them like a
   command reference.** The first menu currently leads with the least useful
   things. Rob wants the top menu to be WHO, FILES, CHAT, MAIL and one
   logoff entry, with everything explanatory moved off it. **`G` and `BYE`
   collapse to one line**: a caller does not need both explained, only that
   it logs off. And the usage lines get a proper grammar rather than prose,
   in the shape `?/H/HELP [CHAT | ACCOUNT | STAFF | SYSOP | ALL]`. Rob on
   the current text: "this reads like shit."
6. **Reconsider `DESC`.** Rob: "wtf does this actually do now that we have
   the file area." It writes the description shown beside a file in the
   listing, so the function is still needed, but as a top-level command
   typed at the shell against "the area you last opened" it is an odd thing
   to hand a caller. The likely answer is that it stops being a command:
   an uploader is asked for the description as part of the upload, and staff
   get a chance to edit it at the approval step. That removes a command from
   the menu, which item 5 wants anyway.
7. **The files door is wiped by the first keypress.** The screen plays and
   then the menu clears it. Rob wants either the banner to stay, or the
   banner plus a short hold with a loading effect and some `fx::` before the
   screen clears and the menu appears. The second is nicer and the `fx::`
   thinking-effect already queued below is the same piece of work.
8. **Themes.** The reverse-video cyan header is fine as a default, but the
   colours should be somebody's to choose. Two options and Rob is happy
   either way: a CONFIG page of colour pickers, or a `theme.txt` in the
   screens folder that a sysop edits on a laptop, with the built-in defaults
   used when it is absent. Decide during the menu rework, since that is when
   the colour choices are all in one place anyway. The card already
   overrides screens per file, so `theme.txt` fits the existing shape.
9. **ESC works, so say so.** Menus advertise `Q` and should say `Q/ESC`.

- **`SYS` truncated the board's own IP address**, found by Rob reading it off the screen: "Address 192.168.0". `statRow` formatted its value with `%9.9s`, and the `.9` is a truncation, not a pad. An IPv4 address is up to fifteen characters. It pads without cutting now. Worth noting as the same habit as the 40-column layouts: a column width chosen once, frozen, and then quietly wrong for a value nobody re-checked. **A misaligned value is untidy; a truncated one is a wrong answer somebody acts on.**
- **A 126 ms stall in the BBS loop, seen on the board** (Rob's SYS screen, 0.17.6: `Loop worst 126,146 us` against a 39 us average over 70,092 passes). That is a visible hitch for every caller on the board, not just the one who caused it, because the loop is cooperative. The suspects are all synchronous card work on the caller's path: `opendir`/`readdir` walked per listing row, `stat` per row, and the FILES.BBS reopen that `findDesc` does for every file in a listing. Measure before fixing: `plat::micros()` around the listing row builder and around the transfer pump would say which, and the figure is already collected, so this is instrumentation rather than guesswork. Worth doing before message bases, which will walk directories the same way.
- **Wide-terminal layout rework (Rob, scheduled straight after upload and download in this batch).** The board draws for 40 columns everywhere and never re-measures, so SyncTERM at 80 gets wrapped descriptions with half the screen black. HELP is the worst case and the screenshot is unambiguous: two-line wraps on "this menu; x picks another" with forty columns of unused screen to the right. This is not one constant, it is a habit spread across every drawing path, so the fix is a rule rather than a patch: a layout takes its widths from `Term::cols()` with a stated minimum, never from a frozen guess. `tty-ux` specifies it before anybody writes code. Rob's words: "it doesnt look like butt and all jamed together being 40col when on an 80col or wider device. This constantly triggers me."

  **Start at `Bbs::rowWidth`** (`src/core/bbs_shell.cpp:395`), because it is the single clamp most of this hangs off: `return (cols < 40 ? cols : 40) - 1`, comment and all, "lists and menus are laid out for 40 columns everywhere". Rob asked why it could not just be set per caller and the answer is that **it already is**: `cols` comes from `s.term.cols()`, so the width is per session and only the clamp makes it narrow. I first called this a one-line change with board-wide blast radius, which overstated it, and the correction is the useful part.
  Unclamping fixes several things for free, because they already derive from it: `descW = rowWidth(s) - kUsageCol` at :638 is the HELP description column in the screenshot and wraps at 40 *because of* the clamp; the CALLS histogram at :1431; the refresh-frame truncation at :878; every bar, rule and padded row at :418, :439, :478, :484, :496.
  The residual work is the screens that never call `rowWidth` and carry hand-built fixed columns: NODES is laid out at exactly 39 and WHO likewise, so they would sit 40 wide under an 80 wide title bar. Cosmetic mismatch rather than breakage, and it is the actual scope of the job.
  Keep the zero guard: a NAWS negotiation carrying zero reaches Telnet, and zero underflows to 255, which pads 255 reverse-video spaces and paints a bar down the screen.
- **Website cleanup**, from `internal/website-copy-review-2026-09-20.md` and `internal/tty-ux-website-2026-09-20.md`. The copy plan is to be executed by `explain`, not `docs`: it is human-facing. Confirmed P1s include `article .warn` never having had a left margin (the shorthand `margin:14px 0` sets `margin-left:0`, and the earlier fix moved `article .pull` instead, which is why it never took), `md_render` having no ordered-list support so 53 numbered router steps render as run-on paragraphs, `/about` and `/data` returning 404 on a single-domain deployment, and the manifesto still saying six callers plus a sysop line when it is ten plus the hidden node.
- **YMODEM: DONE in 0.17.5**, built before the menu rework rather than after, so Rob could test uploads in one flash. Kept here for the reasoning. (Rob asked why it mattered, and the
  earlier note did not say). XMODEM has no length field: the last block is
  padded with 0x1A, so every downloaded file arrives up to 127 bytes longer
  than the original, 1023 with 1K blocks. The engine reports the padding and
  deliberately refuses to strip it, because 0x1A is a legal byte inside a
  .PRG and a receiver that guesses is a receiver that truncates somebody's
  file. A .ZIP tolerates the junk; a .PRG or a .D64 does not. **YMODEM's
  block 0 carries the filename and the exact byte count**, which fixes the
  padding and also means an upload no longer needs the caller to type the
  filename first. The engine already does 1K blocks, CRC-16 and the framing,
  so this is block 0 plus truncate-to-size, not a rewrite. ZMODEM stays last
  by Rob's standing rule.
- Build profiles: PlatformIO environments for a logger-only board, a chat-only board and the full board, rather than forking the repository.
  **And a bigger-board profile** (Rob asked whether more memory means more nodes: it does). `BBS_MAX_NODES` already drives everything, since Block A parameterised the lists and gave node numbers two digits, so a WROVER or an S3 is a sizing change rather than a port. The move that actually unlocks it is `CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY`, which puts static `.bss` in PSRAM and so takes the session pool, the thing that broke the build at sixteen nodes, off internal DRAM entirely.
  Moves with it: `CONFIG_LWIP_MAX_SOCKETS`, and the knowledge that PSRAM is slower so a session's output buffer living there costs a little on every write. Hard ceilings at 255 in both cases, because `Session::id` and `Session::listIdx` are `uint8_t`.
  The real limit is not RAM, it is the radio. Ten concurrent telnet sessions over Wi-Fi is comfortable and fifty is a different engineering problem; 20 to 30 on a WROVER looks right and anything past that wants measuring before it is promised.
- XMODEM / YMODEM and the SD card file plugin.
- GPIO plugin with a named point table and a dashboard (needs Rob's pin list).
  **Standard sensors belong in it** (Rob, 2026-09-24: "some standard sensors
  like temp, etc. save this for that implementation"). Not built now; when
  the GPIO plugin is designed, it ships drivers for the common hobby parts
  so a sysop names a point and picks its type rather than writing code:
  temperature and humidity (DHT22, AHT20/AHT21, BME280 which adds pressure),
  1-Wire temperature (DS18B20, several on one pin), light (a photoresistor
  on an ADC pin, BH1750), motion (PIR), and switches (reed, button). Each
  one a point in the table, read on a schedule, shown on the dashboard and
  available to screens and the S3 panel. Measure each driver's flash before
  promising it on the WROOM, and prefer our own small driver over a library
  whose licence or size does not fit.
  **Triggers, with the camera first** (Rob, 2026-09-24): a point can act,
  not only be read. The first action is "take a snapshot": a PIR (or any
  input point) seeing motion takes a system snapshot into Photos, named as
  a system snap like the timelapse (`motion/MO-<date>-<time>.JPG`, its own
  folder, max files and days), with a hold-off setting so one visitor is
  not fifty photos. Wildlife and outdoor boards are the use case. Build it
  on a small trigger table in the GPIO plugin (point, edge, action, hold-off)
  that other actions can join later, not as a camera special case; the
  camera plugin exposes "snap now, as the system" for it.
- OTA updates, and browser flashing with ESP Web Tools.
- **Watchdog.** Keep. The ESP32's task watchdog reboots the chip if the BBS loop ever wedges, instead of leaving a board that looks alive and answers nothing until somebody notices and pulls the plug. The machinery to explain it afterwards already exists: `reboots.log` records why the board started and the next staff member to log in is told. The cheapest of the three and the most valuable for a board left running unattended.
- **Maintenance window, not maintenance mode** (Rob, and a better design than what it replaces). Maintenance mode was a board feature for a problem the board does not have: if a sysop is working on it, it is off. The actual pain is that the directory forgets a board while it is down. So the board declares a window before the sysop pulls the plug, and the directory keeps the listing up and marked through it rather than letting it go quiet, until heartbeats come back on their own.
  **Up to three days, the sysop says how long, plus two hours on top** (Rob). Three days because moving equipment to a new house or a new rack is a real thing that happens and an hour is not enough for it; the two hours because maintenance runs over and a sysop who said one hour and took three should not lose their listing for it.
  A `MAINTENANCE <hours|days>` command on the board is the whole of the board side: it sends the signal and then the sysop pulls the plug.
  No mode on the board, no screen, no state to get wrong: one signal and then the board is simply off, which is what it was going to be anyway.
  Two things to get right when it is built. It belongs in `PROTOCOL.md` so any directory can implement it, not just this one. And it needs a cap: a listing that can declare maintenance indefinitely is a listing that sits on the page forever without ever being reachable, so the three day cap is enforced by the directory and not merely requested by the board, allow **one window per seven days** (Rob) so it cannot become a way of living on the page permanently, require it to have been online to claim one, and stop granting them to a board that has done nothing else for a week.
- **Zones: tabled** (Rob). Treating callers differently by where they connect from, which the serial bridge already does in miniature by being LAN and sysop only. Worth discussing later; not obviously needed.
- A carrier PCB for the module.

**Home Assistant and MQTT are dropped** (Rob, 0.17.1). Not deferred, dropped.
The project set out as an "IoT terminal server" and became a real BBS
instead, and Rob's read is that HA was novelty more than anything: with it
gone, MQTT has nothing left to carry. That is worth about 40 KB of flash and
9 KB of static RAM, and the RAM is the part that matters, because the
roadmap did not fit in the DRAM that is actually left.

It also settles what this is. A board with file areas, message bases, mail
and doors is a BBS. A board with those plus a thermostat integration was
two projects sharing a chip.

GPIO stays: a named point table and a dashboard is a BBS feature in the
1980s sense, it is small, and it does not drag TLS in behind it. Lua stays
the drop-in path for doors, one door at a time, but it is its own decision
rather than a given: a Lua core is on the order of 100 KB of flash and wants
heap for the VM, which is a bigger commitment than anything else on the
list.

- Announce plugin (Rob, 0.13.0): opt-in directory listing. Plain HTTP POST of a ~200 byte JSON payload (name, owner, description, host, port, nodes, busy, uptime, token) to a comma separated list of directories, default `http://unleashedbbs.com/announce` (Rob owns unleashedbbs .com/.net/.org). No TLS on purpose: the payload is public and mbedTLS would cost more heap than the plugin. The socket is non-blocking and driven from `tick()`; DNS is resolved once at `start()` while the board is quiet and only re-resolved after a failure, so a slow lookup never stalls a caller. The reply's optional `X-Seen-Address` header is how a board behind a changing address learns its public address, which makes this a rough DDNS as a side effect. `ANNOUNCE TEST` prints the payload without sending. The directory server is to be a separate open-source repo; ANNOUNCE.md is the protocol spec so anybody can run one.
- Tabled: robustness/pen test script (`tools/robustness.py`, untracked stub).
- Tagline: current screens are fine for now.

## Build gotchas already hit

- **`pgrep -f` matches the shell that runs it.** A wait loop written as
  `wsl bash -lc "while pgrep -f bbs-r219 ..."` carries `bbs-r219` in its own
  command line, so it waits on itself for ever; a 0.21.9 rerun queued
  behind one never started. Wait on the harness's output file, or use a pattern
  split so it cannot match itself (`pgrep -f 'bbs-[r]219'`).
- **A paused screen eats the next command.** A multi-page screen stops at "Press SPACE to continue" and *any* key advances a page: it is the screen player's page break, not the list pager's `[More]`, and nothing stops it. A test that leaves a screen paused and then sends `sd unmount` feeds "s" and "d" to the screen as page keys and leaves `unmount` at the prompt as an unknown command. That cost three rounds of chasing a bug in working code today. Page to the end before doing anything else, and do not send the same screen command twice in a row.
- Checking two things about one screen means playing it once and asserting twice on the captured output, not running the command twice.
- On Xtensa, `uint32_t` is `unsigned long`. Cast to `unsigned` for `%u`; `plat::log` has a printf format attribute.
- The IDF's newlib is not glibc. `struct tm` has no `tm_gmtoff`, so a UTC offset has to be worked out by comparing `localtime_r` with `gmtime_r` for the same instant. The host build compiles the glibc version happily, so this class of mistake only shows up on `pio run`.
- Partition labels `storage` and `logs`. `littlefs` as a name collides with an IDF 5.3 subtype name.
- PlatformIO `uploadfs` writes to the LAST data partition of subtype spiffs/fat/littlefs, so `storage` must stay last in `partitions.csv`. esp_littlefs mounts by label with any subtype.
- PlatformIO registers `src/` as an extra component, not `main`: IDF deps are listed in `src/CMakeLists.txt` (incl. `esp_driver_gpio`, `esp_rom` for ROM `tinfl_decompress`). LittleFS and mDNS come from `src/idf_component.yml`.
- A Component Manager newer than IDF 5.3 expects fails with `--interface_version` errors. Use the version PlatformIO bundles.
- `platformio.ini` must stay ASCII (µ only in C sources as `\xC2\xB5`).
- glibc defines `P_ALL` (waitid): permission bits are `PERM_*`.
- New source files need a clean build (`pio run -t clean`): the component uses `GLOB_RECURSE`.
- Git on this PC has `core.autocrlf`; `.gitattributes` keeps screens binary and text LF.
- Windows PowerShell 5.1: `curl` is Invoke-WebRequest, use `curl.exe`; no `Set-Content -NoNewline`.
- Tera Term only begins telnet option negotiation when the port is 23. On 6400 it opens the socket and says nothing, so the IAC-first path in connect-time detection never fires and the caller falls through to the CPR probe. Not a bug here, but it explains a Tera Term caller taking the slow route, and it is documented behaviour in Tera Term's own manual.
- Wi-Fi: SSIDs are case-sensitive (an all-capitals network name typed in lower case will not join). The board scans all channels and joins the strongest AP. Auth timeouts (reason 2/15/39) turned out to be an unplugged AP, not firmware.
- A non-interactive shell cannot push to GitHub the first time: Git Credential Manager needs one interactive browser sign-in (done on this PC).
- **The IDF defaults FATFS to 8.3 names, and no host test can ever catch it.** `CONFIG_FATFS_LFN_NONE` is the default, and under it a path component of more than eight characters is not awkward, it is an *invalid name*: FatFs refuses to create it and refuses to open it. Rob typed `storage/textfiles` into CONFIG, the `mkdir` was refused because `textfiles` is nine characters, the area listed as configured, and the only symptom was "that folder is not on the card" with nothing in the log. Every file already on the card with an ordinary laptop-made name would also have been invisible, which would only have surfaced once downloads worked. Now `CONFIG_FATFS_LFN_HEAP=y` with `CONFIG_FATFS_MAX_LFN=128`, costing 3,452 bytes of flash and no static RAM, since the buffer is heap per open handle. **The host build uses the real Linux filesystem, so long names worked in every test ever run here.** This class of bug is target-only and the generated `sdkconfig.esp32dev` is the only place it is visible. Two lessons: check the generated config for filesystem behaviour rather than assuming the default is sane, and remember that the host build is not a filesystem simulator.
- A file area path is relative to the **card root**, so `storage/textfiles` means `/sd/storage/textfiles`. `storage` is also the name of a flash partition, which makes it an easy thing to type by mistake. File areas are card-only on purpose: a sysop cannot point an area at the screens in flash and hand them out.
- **Capture a server's stdout with a drain, or you will diagnose a phantom.** The directory server logs one blocking `print(..., flush=True)` per request from the handler thread. Start it under `subprocess.PIPE` without reading the pipe and the buffer fills after a few KB, every thread blocks inside `log_message`, and the server stops answering while staying alive. That looks exactly like a wedge under load and it cost two investigations on 2026-09-20: an agent reported the server "exiting with code 1 after an aborted image fetch", and a reproduction attempt then wedged it on demand and blamed client aborts. Draining the pipe, 360 abusive connections across every abort shape survived with the server still serving. The exit code 1 was `terminate()` on Windows. Two rules out of it: read the pipe in a thread, and when a server appears hung, dump the thread stacks (`faulthandler.dump_traceback_later`) before forming a theory. The stacks named the real line in one shot after two wrong guesses.

## Open questions

- Can TeensyROM+ run a generic CRT, Swiftlink and its REU ($DF00) at the same time? Needs a bench test or the TeensyROM Discord.
- Banked carts (EasyFlash, Magic Desk) use $DE00 for bank select and collide with Swiftlink, so banked cart means no network. A generic 8K/16K cart is fine.

## Reference links

- TeensyROM usage: https://github.com/SensoriumEmbedded/TeensyROM/blob/main/docs/General_Usage.md
- HomeTo64: https://github.com/JKnivesworthy/hometo64
- Image BBS source: https://github.com/Pinacolada64/ImageBBS
- Synchronet PETSCII: https://wiki.synchro.net/howto:petscii
- YMODEM, Chuck Forsberg's original spec: https://pauillac.inria.fr/~doligez/zmodem/ymodem.txt
  Checked rather than recalled when the engine work was specified. The four
  points that matter: the receiver opens with 'C'; block 0 is a NUL-terminated
  filename then the length as a decimal string, unused bytes NUL; the receiver
  ACKs block 0 and then sends 'C' again to start the file; and the receiver
  **must** truncate to the stated length, "discarding any padding added by the
  sender to fill up the last block". That truncation is the spec, not an
  optimisation, and it is the whole reason YMODEM is worth having here.
- esp_littlefs: https://github.com/joltwallet/esp_littlefs
- ESP-IDF 5.3.1 mbedTLS RAM: https://docs.espressif.com/projects/esp-idf/en/v5.3.1/esp32/api-reference/protocols/mbedtls.html
