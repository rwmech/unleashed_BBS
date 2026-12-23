<!--
µnleashed BBS: SCREENS.md

Screen file formats, naming rules, @-codes and upload limits.

Copyright 2026 - Robert Mech
License: GNU General Public License v3 or later
SPDX-License-Identifier: GPL-3.0-or-later

Documentation for µnleashed BBS, part of the same distribution as the
source. See the LICENSE file for terms.
-->

# Screens: formats, rules and limits

Applies to versions: firmware 1.3.0.

Screens are the files in the backup zip under `screens/`. Edit them, upload them with the backup window ([BACKUP.md](BACKUP.md)), and the BBS uses them immediately.

## Names

`screens/<name>.<ext>`

- `<name>`: 1 to 8 characters, lowercase `a-z`, digits, `_` or `-`.
- `<ext>`: one of `asc` `ans` `seq` `p40` `p80`.
- Anything else in the zip is rejected on upload: other folders, other extensions, long or uppercase names.

The names the BBS looks for:

| Name | Shown |
|---|---|
| `welcome` | after terminal detection |
| `about` | the `ABOUT` command |
| `privacy` | the disclosure offered at sign-up and shown by `PRIVACY`. Rewrite it to match your board, but keep it honest: callers are deciding what password to type |
| `motd` | after login (optional) |
| `busy` | when every node is in use |
| `goodbye` | at logoff |
| `closed` | in place of `busy` while the board is closed to callers (optional; the board has built-in words) |
| `rules` | when a new caller picks `[R]egister`, before the sign-up |
| `newuser` | once a sign-up is saved |
| `chatin` `files` `forums` | on the way into `CHAT`, `FILES` and `FORUMS` (all optional) |
| `codes` | the `CODES` command and `/codes` in the chat room, listing the colour and effect codes a caller can put in a message |
| `setup` | first-boot setup: after a local caller gives the default sysop password, before `CONFIG staff` opens. What the job is and what comes next |
| `newsysop` | first-boot setup: after the `CONFIG staff` form, a paged tour of the rest of CONFIG, then the prompt |

There is no help screen: `HELP` is generated from the command table so it always matches the commands a caller can use.

## Page breaks

A screen can stop deliberately, rather than only when it has filled the
terminal. A **form feed** byte (`0x0C`) in the file means: wait for a key,
clear the screen, carry on. That turns a long screen into a short document
somebody will actually read, instead of a wall sliding past.

Ordinary paging still applies to anything that overflows: a screen that
fills the terminal shows `[More]` as before. The two do not fight.

`screens/privacy.*` is the worked example, four pages with its own
`Page 1 of 4` markers in the text. Nothing counts pages for you: if you
rewrite that screen, write your own numbers, or leave them out.

`tools/mkscreens.py` generates it, and is the easiest place to start from
if you want to write your own version for your board.

## Formats

The BBS picks the best file for each caller, first match wins:

| Caller | Tries |
|---|---|
| C64 40 columns | `.p40` `.seq` `.asc` |
| C128 80 columns | `.p80` `.seq` `.asc` |
| ANSI (PC) | `.ans` `.asc` |
| Plain ASCII | `.asc` |

- `.asc` plain ASCII text. Translated for every terminal, so one `.asc` covers everyone. Long ones pause with `[More]`.
- `.ans` ANSI art in CP437 (the classic PC BBS character set). UTF-8 callers get it converted automatically. SAUCE records are skipped.
- `.seq` / `.p40` / `.p80` raw PETSCII for Commodore callers.

Art files (`.ans`, `.seq`) are drawn with cursor movement and are never paged, so keep them to one screen.

## Layout rules

- Commodore and plain ASCII screens: at most 39 characters per line. A 40th character wraps on a C64 and adds a blank line.
- ANSI screens: 80 columns, 23 lines so the prompt fits.
- Keep `.asc` to plain ASCII. The one exception is `@BBS@`, which prints the name with a real µ where the terminal can show it.

## @-codes

Work in every format, upper or lower case:

| Code | Prints |
|---|---|
| `@BBS@` | the software's name |
| `@BOARD@` | this board's name, `board_name` in `system.cfg`, or the software's when that is empty |
| `@VER@` | version |
| `@NODE@` `@NODES@` | caller's node, number of nodes |
| `@USER@` | caller's handle |
| `@TERM@` `@COLS@` | terminal type, columns |
| `@DATE@` `@TIME@` | local date and time |
| `@CLS@` | clear screen |
| `@BELL@` | bell |
| `@DELAY:ms@` | pause, e.g. `@DELAY:500@` |
| `@SPIN:ms@` | spinner for that long |
| `@BAUD:n@` | send what follows as if over an n baud line, `@BAUD:0@` for full speed again. `@BAUD:300@` is 33 ms a character. It slows this screen only, never the caller's own `BAUD` setting, and it ends with the screen even if the file forgets `@BAUD:0@`. A key pressed while it types finishes the screen at full speed. Screens a plugin shows on the way in (`chatin`, `files`) always play at full speed, because they are drawn in one go. `goodbye` has twenty seconds from its first byte to the hangup, so pace a line of it, not all of it. The board's loop turns every 10 ms, so `@BAUD:300@` comes out nearer 250 and anything above about 1,200 looks the same. Keep it to a line or two: each character is a timed frame, and a caller on a slow screen is a caller waiting |
| `@TITLE@` `@HEAD@` `@RULE@` `@BODY@` `@DIM@` `@VALUE@` `@KEY@` `@ACTION@` `@HANDLE@` `@IDENT@` `@UP@` `@WARN@` `@RISK@` `@BUSY@` | a colour by its role (1.3.0), resolved by the board's theme as the screen plays, so one file looks right in every theme. `@TITLE@` is a bar on themes that draw one. The same role twice in a row is sent once. Plain ASCII prints nothing for them. The stock screens are written this way |
| `@BLACK@` `@WHITE@` `@RED@` `@CYAN@` `@BLUE@` ... `@LTGREY@` | that palette colour whatever the theme (1.3.0): for art that has to be a colour, a logo, a flag. Escape codes in an `.ans` or colour bytes in a `.seq` are also played as they are |
| `@@` | a literal `@`, only right after an `@` that just opened a token (so `@TIME@@DELAY:400@` is still a close and an open, as always). This is how `screens/codes` shows `@BELL@` as text instead of ringing it |

## Limits (enforced on upload)

A KB here is the board's, 1,024 bytes, and the exact figure is beside it,
because the board works the limits out in bytes and reports them in KB: a
zip one byte over reads as over, never as the limit itself.

| Limit | Value | Why |
|---|---|---|
| One file, unpacked | 64 KB (65,536 bytes) | keeps one screen from eating the storage |
| `users.txt`, unpacked | 160 KB (163,840 bytes) | a full board's accounts, with room |
| An information page, `info/n.txt` | 8 KB (8,192 bytes) | the editor writes 1.5 KB at most |
| Files per upload | 64 | fixed table on the board, and a board's own backup never has more |
| All files together, unpacked | 256 KB (262,144 bytes) | the board unpacks it all before any of it goes live |
| The `.zip` itself | 256 KB (262,144 bytes) | it is kept beside what it unpacks until the sysop answers |
| Room on the board | what is free when it arrives | see below |
| `system.cfg` | must pass the config checks | a bad config never replaces a working one |

Until 1.1.0 the last two were 360,000 and 400,000 bytes, which is more than
the partition the upload was unpacked on could ever hold: an upload inside
them could run out of room part way. The upload is unpacked on `userdata`
now (608 KB), and before anything is unpacked the board works out the room
it needs in the flash filesystem's own 4 KB blocks (every screen of more
than a few hundred bytes takes at least one) and compares it with what is
free, less 32 KB kept back for the accounts. Short of room, it says so and
takes nothing: `Board full: 180 KB needed, 120 KB free.`

The screens themselves still live on the `storage` partition, 256 KB, which
holds about 58 screen files of up to 4 KB each (the stock set is 12
screens in up to three flavours, 36 files and about 37 KB once every screen
has its `.seq`; a count of files, since each flavour is a file of its own). What has to fit is the restore at its fullest, not the set it ends
with (1.1.0): each screen is copied in beside the copy it replaces and only
then swapped, so for a moment both are there. So each screen counts as the
larger of its old and new copies, and the largest new one counts once more.
A screen past that point is rejected as `no room for it on the board`, before
anything is replaced.

A file over a limit is rejected with the reason and the rest of the upload still goes through. The sysop sees the count of rejected files before answering Y/N.

The same limits hold for a zip restored from the SD card (`RESTORE SD`,
[BACKUP.md](BACKUP.md#backups-on-the-sd-card)). `RESTORE SD SCREENS` checks
screens by these same rules and puts them on the card, where the room is
the card's, and marks them as yours in the card's record of what it seeded
(`screens/.seeded`), so a stock update never replaces them.

## Seeing them on the board

`SCREENS` (any staff level, 1.1.0) lists every screen by name, one row
each: the size of its `.ans`, `.asc` and `.seq`, and where callers get each
from: flash, or the card, and there whether it is still the stock copy the
board seeded or one you edited or imported. `SCREENS VIEW name` plays one as
your terminal would get it, `SCREENS VIEW name.seq` plays exactly that file
if your terminal can show it, and `FLASH` on the end plays the stock copy
even where the card overrides it. See [COMMANDS.md](COMMANDS.md).

## Keeping your screens without the card

Screens on the card are played from the card and never copied into flash,
so pulling the card takes your own screens with it until it comes back.
`SCREENS INSTALL` (sysop, 1.1.1) copies them into the screens partition:

- Which: every screen in the card's `screens` folder that is not the board's
  seeded stock copy and is not in flash already, byte for byte. A name the
  card has in capitals (`CLOSED.ASC`, written on a laptop) goes in in lower
  case.
- Checked whole first, by the limits above: a screen's name, none empty,
  none over 64 KB, no more than 64 of them and 256 KB together, and the room
  in the 256 KB partition, counted in 4 KB blocks with one more of the
  biggest for the moment it is swapped in. Anything wrong and nothing is
  installed.
- Each written beside the one it replaces and put live by a rename, so it
  is in whole or not at all. The stock copy it replaces moves to
  `screens/.stock/`, and a screen flash never had leaves an empty marker
  there instead. Anybody reading a flash screen is let go of it first, as a
  restore does.
- The card's `screens/.seeded` marks them as yours, so a later firmware's
  stock screens never replace them on the card.

`SCREENS INSTALL STOCK` puts the stock set back from `screens/.stock` and
removes the screens flash never had. A firmware update does the same, since
the installer rewrites the whole screens partition. With the card in, the
card's copies still win, as ever.

## Logs

Logs (the caller log behind `LAST`) live on their own 32 KB partition. They are fixed-size rings that cannot grow, they are not in the zip, and a restore never touches them.

## Regenerating the stock screens

Optional screens, each of which the board simply skips when the file is
absent:

| Screen | When it plays |
|---|---|
| `rules` | pressing R to register, before anything is typed. Two pages. |
| `newuser` | once a registration succeeds, in place of the motd |
| `chatin` | joining the chat room |
| `files` | entering the file subsystem, above the area menu |
| `goodbye` | every ending: BYE, idle, out of time, kicked or banned |

`files` is a door rather than a page: the area menu is drawn underneath it,
so it has to leave room. Budget about eight rows at 80 columns and seven at
40, which keeps the menu and its prompt on screen even with ten areas.
Entering the subsystem clears the screen first, and the menu deliberately
does not clear again afterwards, because wiping a screen that has just
played is the same as not having one.

`goodbye` is followed by a five second hold (`BBS_EXIT_LINGER_MS`) so the
screen is not cut off by the socket closing.

`tools/mkscreens.py` rebuilds the stock set in `data/screens/`. Those are only used for a fresh board (`pio run -t flashall`). Day to day, edit screens through the backup zip.
