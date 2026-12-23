/*
 * ===========================================================================
 *  µnleashed BBS
 *  Electronic freedom on a microcontroller.
 * ===========================================================================
 *
 * File:         src/plugins/files.cpp
 * Module:       Plugin / file areas
 *
 * Purpose:      Publishes folders on the SD card as file areas a caller can
 *                  browse. An area is a folder the sysop mounts under a
 *                  human name: the config maps a path on the card to a name,
 *                  so /bbs/c64stuff becomes "C64 Downloads". A folder with
 *                  no config entry is not an area, which is what lets a
 *                  sysop keep their own files on the same card.
 *
 *               Descriptions live in FILES.BBS inside each folder, one line
 *                  per file, the way every BBS did it. A sysop can edit that
 *                  on a laptop with the card in hand, which is the whole
 *                  reason the card is FAT32 rather than LittleFS.
 *
 *               Transfer is XMODEM and XMODEM-1K, one at a time board-wide.
 *                  The engine in core/xmodem.h does the protocol and knows
 *                  nothing about sockets or files; this plugin feeds it from
 *                  onBytes, drains it into the caller's timeline, and nudges
 *                  it from tick() for timeouts. A transfer advances one block
 *                  per round trip, which is XMODEM being stop-and-wait rather
 *                  than the integration being slow.
 *
 *               No YMODEM yet, so there is no filename on the wire: a
 *                  download is named by the command and an upload is named
 *                  at a prompt before the line goes binary. That is how
 *                  boards did XMODEM uploads and it is not a workaround.
 *
 * Config:       [plugin:files]
 *                  enabled  yes
 *                  read     all        who may browse
 *                  write    staff      the fallback upload level
 *                  admin    sysop      the fallback delete level
 *                  area1..8 <path> | <name> | read | up | down | del
 *
 *               The four area levels are optional and each falls back on
 *                  its own: read to the plugin's read, up to the plugin's
 *                  write, down to THIS AREA's read, del to the plugin's
 *                  admin. Upload sits before download on the wire because
 *                  that is where the old single "write" level was, and
 *                  moving it would silently reinterpret every area already
 *                  configured.
 *
 * Commands:     FILES, FILES n, DOWNLOAD, UPLOAD, UPLOADS, APPROVE,
 *               REJECT, ERASE, DESC
 *
 * Protocol:     YMODEM by default both ways, XMODEM on request. YMODEM's
 *                  block 0 carries the name and the exact size, so a file
 *                  arrives byte-exact; XMODEM has no length field and pads
 *                  the last block with 0x1A, which the engine refuses to
 *                  strip because 0x1A is legal inside a .PRG.
 *
 * Depends on:   the sd plugin for a mounted card (PF_SD)
 * Targets:      ESP32-WROOM-32E (ESP-IDF 5.3.1) and the Linux host build
 * See also:     CLAUDE.md, NEXT.md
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

#include "../core/plugin.h"
#include "../core/cfgwidth.h"
#include "../core/disk.h"              // fopen and opendir that tell the drive light (1.1.1)
#include "../core/bbs.h"
#include "../core/claims.h"
#include "../core/bbs_util.h"
#include "../core/xmodem.h"
#include "../core/cardnames.h"   // the backup folder and the names RESTORE SD lists
#include "../core/runner.h"          // the listing's page, built off the loop (1.1.2)
#include "../platform/platform.h"
#include "../config.h"
#include "panel_feed.h"       // pendingCount, on a board with a display
#include "files.h"
#include "../core/photos.h"   // whether Photos is there, and its levels (1.2.0)
#include "camera_rules.h"     // its folder
#ifdef BBS_HAS_LCD
#include "skin.h"             // the Skins area (1.2.0): a skin uploaded is read again
#endif

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <new>
#include <unistd.h>          // rmdir: a handle folder the camera emptied             // the listing's page, placed on the heap (1.1.2)
#include <cstdlib>
#include <dirent.h>
#include <sys/stat.h>
#include <ctime>

using bbsu::ieq;

namespace {

const char* const kName = "files";

// Eight areas. The limit is the CONFIG form, which holds 16 fields and
// spends four on the core keys; eight areas plus those is twelve and leaves
// room. A board wanting more than eight has outgrown a form anyway.
// Eight the sysop configures, then three the board provides. The built-ins
// sit at fixed numbers ABOVE the configured ones so a number always means the
// same area: giving them the first free slot would move them every time
// somebody added a folder.
//
// Backups (1.1.0) is the card's backup folder, where BACKUP SD and the
// nightly backup write, so a sysop can take a backup home over the line they
// are already on, and bring one back to restore. Sysop only for everything:
// a full backup holds the Wi-Fi password as typed.
//
// Photos (1.1.0; any board with a camera or a satellite, 1.2.0) is the pictures' folder, at 12: seen and
// downloaded at the camera's Photos level, removed at its admin level, and
// uploaded into by the sysop alone. Its handle folders ("by handle" names)
// list one level down inside it, as handle/name. The board's own shots are
// an area of their own, Timelapse at 13, the same levels: a series of a few
// hundred timed shots inside Photos would bury the callers' photos, and
// every row of a listing walks its folder from the top.
//
// Skins (1.2.0, boards with a display) is the card's skins folder, after
// the others: the sysop's alone to send to, staff may look. A skin's two
// files uploaded there as a pair, <name>.txt and <name>.jpg, go in at once
// with no approval, as a backup does, and the panel reads the list again.
constexpr uint8_t kCfgAreas    = 8;
// Since 1.2.0 on every board: Photos is there while anything that takes
// pictures is (photos::present), the built-in camera or a camera satellite
// on the link, so a board with no camera of its own has one to show too.
constexpr uint8_t kBaseAreas   = kCfgAreas + 5;
constexpr uint8_t kAreaPhotos  = kCfgAreas + 3;   // shows as 12
constexpr uint8_t kAreaTimed   = kCfgAreas + 4;   // shows as 13
#ifdef BBS_HAS_LCD
constexpr uint8_t kAreaSkins   = kBaseAreas;      // shows as 14
constexpr uint8_t kMaxAreas    = kBaseAreas + 1;
#else
constexpr uint8_t kAreaSkins   = 0xFF;            // no such area
constexpr uint8_t kMaxAreas    = kBaseAreas;
#endif
constexpr uint8_t kAreaScreens = kCfgAreas;       // shows as 9
constexpr uint8_t kAreaLogs    = kCfgAreas + 1;   // shows as 10
constexpr uint8_t kAreaBackups = kCfgAreas + 2;   // shows as 11
constexpr uint8_t kPathMax  = 48;
constexpr uint8_t kNameMax  = 24;
// path | name | read | up | down | del, with " | " between each pair.
constexpr uint8_t kAreaValMax = kPathMax + kNameMax + 4 * 6 + 5 * 3;
constexpr uint8_t kDescMax  = 48;

// An upload lands here and is not in the area until staff move it.
//
// A staging folder rather than a flag on the file, and that is the whole
// safety argument: with a marker, every listing and download path has to
// remember to check it, and forgetting one check serves an unapproved file.
// Fail-open. With a folder, an unapproved file simply is not in the area, so
// the code that lists and sends needs no changes at all to keep it out of
// sight. Approval is then a rename on the same filesystem, which is cheap
// and near atomic on FAT, and a power cut mid-upload leaves junk in staging
// rather than in the public area.
//
// The leading dot is not decoration: the area listing already skips entries
// starting with one, so this folder is invisible to callers for free.
const char* const kPendDir  = ".pending";
const char* const kPendList = "UPLOADS.BBS";

// Caps, because an upload is the first thing on this board a caller can use
// to consume somebody else's resources. Without these the first person to
// find it fills the card.
constexpr uint8_t  kMaxPendPerArea = 20;
constexpr uint32_t kMaxUploadBytes = 4u * 1024u * 1024u;

// Backups takes a zip RESTORE SD will take: no bigger than the importer
// reads. XMODEM pads its last block, up to 1,023 bytes of 0x1A for
// XMODEM-1K, which the importer allows for, so an XMODEM upload may run
// that much over while it arrives.
constexpr uint32_t kMaxBackupBytes = BBS_ZIP_MAX_BYTES + 1024u;

// direct: an area whose uploads go in the moment they are whole, with no
// approval: the sysop's own Backups (1.1.0) and Skins (1.2.0), which only the
// sysop can send to, where making the sysop approve their own file is
// ceremony. They still land in staging first, so a transfer that breaks off
// never leaves half a file where it would be read.
bool direct(uint8_t area) {
    return area == kAreaBackups || area == kAreaSkins;
}

// skinFile: a name the Skins area takes: a skin's manifest or picture as a
// pair beside the folders, <name>.txt or <name>.jpg (SKINS.md), the name as
// a skin's folder would be.
bool skinFile(const char* f) {
#ifdef BBS_HAS_LCD
    char stem[40];
    snprintf(stem, sizeof(stem), "%.39s", f);
    char* dot = strrchr(stem, '.');
    if (!dot || (!ieq(dot, ".txt") && !ieq(dot, ".jpg"))) return false;
    *dot = '\0';
    return skin::validName(stem);
#else
    (void)f;
    return false;
#endif
}

// capFor: the most an upload into this area may be
uint32_t capFor(uint8_t area) {
    return area == kAreaBackups ? kMaxBackupBytes : kMaxUploadBytes;
}

// An area's own read and write levels, which are the plugin's unless the
// area says otherwise. Deferring these to the upload phase was a mistake:
// the first thing anybody wants is a staff-only area, and that has nothing
// to do with uploading. Same words and same ladder as everywhere else, so a
// sysop learns the vocabulary once.
// Four levels, because "write" was doing two jobs and they are not the same
// trust. Pulling a file out of an area and pushing one into it are different
// permissions on every BBS that ever ran, and lumping them together would
// have meant a board could not offer downloads to callers without also
// letting them upload.
//
// The wire order is path | name | read | up | down | del, and `up` sits
// where the old `write` was **on purpose**. Inserting `down` in its place
// would have silently turned every existing area's upload level into its
// download level, which is the exact class of change this project refuses
// to make quietly. Ugly order, no ambiguity, nothing reinterpreted.
struct Area {
    char      path[kPathMax + 1] = {};   // relative to the card root
    char      name[kNameMax + 1] = {};   // what a caller sees
    PlugLevel read  = PlugLevel::Nobody; // Nobody here means "use the fallback"
    PlugLevel up    = PlugLevel::Nobody; // was `write`, same position on the wire
    PlugLevel down  = PlugLevel::Nobody;
    PlugLevel del   = PlugLevel::Nobody;
};

Area    g_area[kMaxAreas];
uint8_t g_areas  = 0;

// Where the highlight is sitting, as an index into the list of areas THIS
// caller can see, not an area number. Two callers with different levels see
// different menus, so an area number would put the bar on the wrong row.
uint8_t g_sel[BBS_MAX_NODES + 2] = {};

// How many rows the section menu and its prompt took last time, so a cursor
// move can draw over exactly those rows instead of clearing the screen.
//
// Clearing on every keypress is what made the door screen flash away the
// moment anybody moved: the banner is drawn once on the way in and then
// wiped by the first cursor key. Redrawing in place leaves everything above
// the menu alone, which is the whole point of having put a banner there.
uint8_t g_menuRows[BBS_MAX_NODES + 2] = {};

// What the caller is being asked for, while they are being asked. 0 is
// nothing, and the two transfer prompts are the only users.
//
// This exists because DOWNLOAD and UPLOAD were shell commands while the
// plugin owns the caller's keys, so from inside a file area there was no way
// to reach either of them: the one place the files are was the one place you
// could not ask for one. Found on the board, not by a test, because every
// test drove the commands from the shell where they worked fine.
enum : uint8_t {
    AskNone = 0,
    AskNum,          // which numbered file (for a download)
    AskDelNum,       // which numbered file (to erase)
    AskUp,           // a name for XMODEM, or nothing at all for YMODEM
    AskApprove,      // which waiting upload to make live
    AskReject,       // which waiting upload to throw away
    AskYesDown,      // "Download GAME.PRG?" one key
    AskYesDel,       // "Erase GAME.PRG?" one key
    AskDescNum,      // which numbered file to describe
    AskDescText,     // the description itself
    AskUpDesc,       // describe the file that has just been uploaded
    AskArea,         // a section number typed out, # at the menu (1.1.0)
    AskYesRej,       // "Reject GAME.PRG?" one key (1.3.0)
};

// The file a yes/no question is about. A number chooses it, the question
// names it, and the answer acts on it, so the caller confirms a filename
// rather than a number they might have miscounted.
char g_pend[BBS_MAX_NODES + 2][kDescMax + 1] = {};

// Which section the just-finished upload went into. g_at is where the
// caller is standing, which is the same thing today and will not be the
// moment anything can move them while a transfer finishes.
uint8_t g_pendArea[BBS_MAX_NODES + 2] = {};
uint8_t g_ask[BBS_MAX_NODES + 2] = {};
uint8_t g_index  = 0;

// Which area a caller is in, 0xFF for the area menu. Per session, because
// two callers may be in two areas at once, and it is cleared on logoff so
// the next caller on that node does not inherit it: sessions come from a
// static pool.
uint8_t g_at[BBS_MAX_NODES + 2] = {};

// FILES is a place, not a command. The plugin owns the session while a
// caller is in it, so keys come here and the shell prompt is not drawn
// underneath. Q or ESC leaves. Modelled on the chat room, which works the
// same way and for the same reason.
enum class Where : uint8_t { Out, Menu, Area };
Where   g_where[BBS_MAX_NODES + 2] = {};

uint8_t slotOf(const Session& s) { return s.id <= BBS_MAX_NODES + 1 ? s.id : 0; }

// This caller against this area. An area that set no level of its own falls
// back, and what it falls back to is chosen per permission rather than all
// landing on the plugin's read level:
//
//   read  -> the plugin's read.   Seeing an area is the plugin's own gate.
//   up    -> the plugin's write.  Where the old `write` went, unchanged.
//   down  -> this area's READ.    If you can see what is in an area, taking
//            it is the least surprising default, and it is what the board
//            did before download existed. A sysop who wants "everyone can
//            look, members can fetch" sets it explicitly.
//   del   -> the plugin's ADMIN.  Never the area's write. Removing files is
//            the destructive one, so it fails shut: an area that says
//            nothing about deletion does not quietly inherit permission to
//            delete from permission to upload.
// photoMay: the Photos area's levels, from whatever takes the pictures
// (photos::levels), and none at all while nothing does. which: 0 read,
// 1 up, 2 down, 3 del.
bool photoMay(const Session& s, uint8_t which) {
    if (!photos::present()) return false;
    PlugLevel see = PlugLevel::Nobody, rm = PlugLevel::Sysop;
    photos::levels(see, rm);
    PlugLevel lv = which == 1 ? PlugLevel::Sysop : which == 3 ? rm : see;
    return plugins::mayUse(s, lv);
}
#define BBS_PHOTO_MAY(which) if (i == kAreaPhotos || i == kAreaTimed) return photoMay(s, which)

// The photos' description queue lives in PSRAM on a board that has it.
void* photoAlloc(size_t n) {
#if defined(BBS_HAS_CAMERA)
    return plat::camAlloc(n);
#elif defined(BBS_HAS_LCD)
    return plat::psramAlloc(n);                // a sat's photos on a panel board (1.2.0)
#else
    return malloc(n);
#endif
}
void photoFree(void* p) {
#if defined(BBS_HAS_CAMERA)
    plat::camFree(p);
#elif defined(BBS_HAS_LCD)
    plat::psramFree(p);
#else
    free(p);
#endif
}

// areaRead: the level an area is read at, the one place both the check
// (mayRead) and the menu's "(staff)" marker take it from. The photo areas'
// is the camera's Photos setting: their own read level is a placeholder
// that is never read, and the marker once read it and showed "(staff)"
// on Photos open to everyone (1.1.1). Nobody: inherit the plugin's.
PlugLevel areaRead(uint8_t i) {
    if (i == kAreaPhotos || i == kAreaTimed) {
        if (!photos::present()) return PlugLevel::Sysop;   // not shown at all (mayRead)
        PlugLevel see = PlugLevel::Sysop, rm = PlugLevel::Sysop;
        photos::levels(see, rm);
        return see;
    }
    return g_area[i].read;
}

bool mayRead(const Session& s, uint8_t i) {
    if (i >= g_areas || !g_area[i].path[0]) return false;
    if ((i == kAreaPhotos || i == kAreaTimed) && !photos::present()) return false;
    PlugLevel lv = areaRead(i);
    if (lv == PlugLevel::Nobody) lv = plugins::levelFor(g_index, 0);
    return plugins::mayUse(s, lv);
}

bool mayUp(const Session& s, uint8_t i) {
    if (i >= g_areas || !g_area[i].path[0]) return false;
    BBS_PHOTO_MAY(1);
    PlugLevel lv = g_area[i].up;
    if (lv == PlugLevel::Nobody) lv = plugins::levelFor(g_index, 1);
    return plugins::mayUse(s, lv);
}

bool mayDown(const Session& s, uint8_t i) {
    if (i >= g_areas || !g_area[i].path[0]) return false;
    BBS_PHOTO_MAY(2);
    PlugLevel lv = g_area[i].down;
    if (lv == PlugLevel::Nobody) lv = g_area[i].read;              // the area's
    if (lv == PlugLevel::Nobody) lv = plugins::levelFor(g_index, 0);
    return plugins::mayUse(s, lv);
}

bool mayDel(const Session& s, uint8_t i) {
    if (i >= g_areas || !g_area[i].path[0]) return false;
    BBS_PHOTO_MAY(3);
    PlugLevel lv = g_area[i].del;
    if (lv == PlugLevel::Nobody) lv = plugins::levelFor(g_index, 2);   // admin
    return plugins::mayUse(s, lv);
}

// Kept as the name DESC uses. Describing a file is part of putting one
// there, so it follows upload rather than being a fifth level.
bool mayWrite(const Session& s, uint8_t i) { return mayUp(s, i); }

// ---------------------------------------------------------------------------
// nthFile: the Nth file of an area, counting the way the listing numbers
// them, from 1.
//
// Walked rather than cached. A cached table would have to be per session and
// sized for the largest folder anybody might make, which on a board whose
// heap is measured in tens of KB is the wrong trade for something a caller
// does once per download. The folder is reopened, which is the same thing
// the listing itself does for every row.
// ---------------------------------------------------------------------------
bool areaPath(uint8_t i, char* out, size_t n);       // just below

bool pendPath(uint8_t i, char* out, size_t n);       // just below

// notUpload: a name in the staging folder that is not an upload: the list
// of who sent what, and the staging folder's own FILES.BBS (1.1.2). That one
// holds an upload's description while it waits, so it is there whenever
// anything is, and after a sysop's own upload went straight in it was left
// behind, listed by P as an upload waiting and moved into the area by A,
// where it would have replaced the area's own descriptions. The count the
// staff notice gives followed the same walk and was one too many.
bool notUpload(const char* name) {
    return name[0] == '.' || ieq(name, kPendList) || ieq(name, BBS_FILES_DESC);
}

// fitText: the wide form of a line when it fits this caller's row, else the
// narrow one, 39 columns at most (forums.cpp has the same).
const char* fitText(Session& s, const char* wide, const char* narrow) {
    return strlen(wide) <= Bbs::instance().rowWidth(s) ? wide : narrow;
}

// nthPending: the Nth upload waiting in a section, numbered the way the
// pending list shows them. Same walk as nthFile, different folder. One still
// arriving has its number too: left out, it moved every number after it when
// it landed, and R by number threw away the wrong file (1.3.0).
bool arriving(uint8_t area, const char* name);       // with the transfer, below

bool nthPending(uint8_t area, uint16_t want, char* out, size_t n) {
    char pd[160];
    if (!want || !pendPath(area, pd, sizeof(pd))) return false;
    DIR* d = disk::dir(pd);
    if (!d) return false;
    uint16_t seen = 0;
    bool found = false;
    struct dirent* e;
    while ((e = readdir(d)) != nullptr) {
        if (notUpload(e->d_name)) continue;
        if (++seen != want) continue;
        snprintf(out, n, "%.48s", e->d_name);
        found = true;
        break;
    }
    closedir(d);
    return found;
}

// photoEntry: the Photos area's want-th entry (from 1), as a name or as
// folder/name for a photo in a handle folder: the folder's photos in place
// of the folder, in the order readdir gives both. seen says how many were
// counted, for the listing's end. One level only, and the same walk for the
// listing and for a number typed against it.
struct PhotoWalk {
    uint16_t    want, seen;
    char*       out;
    size_t      n;
    bool        found;
    const char* sub;
};

bool photoSubEntry(void* ctx, const char* name, bool dir, uint32_t) {
    PhotoWalk* w = static_cast<PhotoWalk*>(ctx);
    if (dir || ieq(name, BBS_FILES_DESC)) return true;
    if (++w->seen != w->want) return true;
    snprintf(w->out, w->n, "%.20s/%.27s", w->sub, name);
    w->found = true;
    return false;
}

bool photoTopEntry(void* ctx, const char* name, bool dir, uint32_t) {
    PhotoWalk* w = static_cast<PhotoWalk*>(ctx);
    if (ieq(name, BBS_FILES_DESC)) return true;
    if (dir) {
        if (camrules::isSystemFolder(name)) return true;       // its own area
        char rel[96];
        snprintf(rel, sizeof(rel), "%s/%.60s", camrules::kPhotosDir, name);
        w->sub = name;
        plat::sdList(rel, photoSubEntry, w);
        return !w->found;
    }
    if (++w->seen != w->want) return true;
    snprintf(w->out, w->n, "%.48s", name);
    w->found = true;
    return false;
}

// One read of each folder (plat::sdList: the card's own entries, so no
// file is looked up by name), stopping at the one wanted.
bool photoEntry(const char* dir, uint16_t want, char* out, size_t n, uint16_t& seen) {
    (void)dir;
    PhotoWalk w{ want, 0, out, n, false, "" };
    plat::sdList(camrules::kPhotosDir, photoTopEntry, &w);
    seen = w.seen;
    return w.found;
}

bool nthFile(uint8_t area, uint16_t want, char* out, size_t n) {
    char dir[128];
    if (!want || !areaPath(area, dir, sizeof(dir))) return false;
    if (area == kAreaPhotos) { uint16_t seen = 0; return photoEntry(dir, want, out, n, seen); }
    DIR* d = disk::dir(dir);
    if (!d) return false;
    uint16_t seen = 0;
    bool found = false;
    struct dirent* e;
    while ((e = readdir(d)) != nullptr) {
        if (e->d_name[0] == '.') continue;
        if (ieq(e->d_name, BBS_FILES_DESC)) continue;
        if (++seen != want) continue;
        snprintf(out, n, "%.48s", e->d_name);
        found = true;
        break;
    }
    closedir(d);
    return found;
}

// fileNo: a number typed for a file, 0 when it is not one. Kept inside what
// the walks count in (1.3.0): 65537 came round to 1 and approved it.
uint16_t fileNo(const char* answer) {
    long want = strtol(answer, nullptr, 10);
    return want >= 1 && want <= 0xFFFF ? static_cast<uint16_t>(want) : 0;
}

// ---------------------------------------------------------------------------
// areaPath: the full path of an area, or false when the card is not there.
// ---------------------------------------------------------------------------
bool areaPath(uint8_t i, char* out, size_t n) {
    if (i >= g_areas || !plat::sdBase()[0]) return false;
    snprintf(out, n, "%s/%s", plat::sdBase(), g_area[i].path);
    return true;
}

// ---------------------------------------------------------------------------
// makeAreaDir: create an area's folder on the card, parents and all.
//
// So a sysop can set an area up from the board itself: type a path into
// CONFIG, save, and the folder is there. Without this, configuring an area
// meant pulling the card, finding a PC, making the folder and putting the
// card back, which is a strange thing to require of somebody who is already
// logged in as the sysop of the machine that owns the card.
//
// Only ever under the card's own mount point, and readKey has already
// refused any path with ".." in it, so this cannot reach the rest of the
// filesystem. A typo makes a junk folder rather than an area that silently
// does not work, and of those two a junk folder is much easier to notice.
// ---------------------------------------------------------------------------
bool makeAreaDir(const char* rel) {
    const char* base = plat::sdBase();
    if (!base[0] || !rel || !*rel) return false;

    char full[160];
    int n = snprintf(full, sizeof(full), "%s/%s", base, rel);
    if (n <= 0 || static_cast<size_t>(n) >= sizeof(full)) return false;

    // Walk the path making each component, because "pub/c64" needs "pub"
    // first and mkdir does not do that for you.
    size_t baseLen = strlen(base);
    for (char* q = full + baseLen + 1; *q; ++q) {
        if (*q != '/') continue;
        *q = '\0';
        mkdir(full, 0755);
        *q = '/';
    }
    if (mkdir(full, 0755) == 0) {
        plat::log("files: created %s", full);
        return true;
    }
    struct stat st;                       // already there is success
    return stat(full, &st) == 0 && S_ISDIR(st.st_mode);
}

// ---------------------------------------------------------------------------
// safeName: a filename a caller typed, with anything that could walk out of
// the area removed. A path separator or a pair of dots is refused outright
// rather than stripped: a caller who typed "../users.txt" gets told no, and
// quietly turning it into something else would hide what they tried.
// ---------------------------------------------------------------------------
bool safeName(const char* f) {
    if (!f || !*f || strlen(f) > 32) return false;
    if (strchr(f, '/') || strchr(f, '\\') || strstr(f, "..")) return false;
    for (const char* p = f; *p; ++p)
        if (static_cast<unsigned char>(*p) < 0x20) return false;
    return true;
}

// notForCard: why an upload may not have this name, or null when it may. On
// top of safeName (1.3.0): a leading dot is a file no listing shows, so staff
// were told of an upload P could not find; FAT drops a trailing dot or space,
// which made "FILES.BBS." the section's own list; and the last set is what
// FAT refuses outright, said here rather than as "could not store the file".
const char* notForCard(const char* f) {
    if (!safeName(f)) return "the board will not store that name";
    const char last = f[strlen(f) - 1];
    if (f[0] == '.' || f[0] == ' ' || last == '.' || last == ' ' || strpbrk(f, "\"*:<>?|"))
        return "that name will not go on the card";
    if (ieq(f, kPendList) || (!strncasecmp(f, BBS_FILES_DESC, sizeof(BBS_FILES_DESC) - 1) &&
                              (!f[sizeof(BBS_FILES_DESC) - 1] || f[sizeof(BBS_FILES_DESC) - 1] == '.')))
        return "that name is the section's own";
    return nullptr;
}

// pickedName: a name off one of this plugin's own lists, chosen by number. It
// is on the card already, so it may be longer than an upload's and have
// spaces in it, as a laptop's files do (1.3.0: those listed, and could not be
// downloaded, approved or erased, and erasing "My File.txt" took a file
// called "My"). A path out of the folder is all that is refused.
bool safeIn(uint8_t area, const char* f);
bool pickedName(uint8_t area, const char* f) {
    if (area == kAreaPhotos) return safeIn(area, f);
    return f && *f && f[0] != '.' && !strchr(f, '/') && !strchr(f, '\\');
}

// safeIn: safeName for an area. The Photos area (1.1.0) takes a longer name
// (a photo named by date and handle is up to 44 characters) and one folder
// level, handle/name, each side as safe as any name.
bool safeIn(uint8_t area, const char* f) {
    if (area == kAreaPhotos) {
        if (!f || !*f || strlen(f) > kDescMax) return false;
        if (strchr(f, '\\') || strstr(f, "..")) return false;
        const char* slash = strchr(f, '/');
        if (slash && (slash == f || !slash[1] || strchr(slash + 1, '/'))) return false;
        for (const char* p = f; *p; ++p)
            if (static_cast<unsigned char>(*p) < 0x20) return false;
        return true;
    }
    return safeName(f);
}

// descSplit: one line of FILES.BBS, taken apart in place: the file's name and
// the words after it, "" when there are none. The name ends at the first
// space, or is in quotes when it has one of its own (1.3.0).
void descSplit(char* line, char*& name, char*& text) {
    char* nl = strpbrk(line, "\r\n");
    if (nl) *nl = '\0';
    name = line;
    char* p  = line;
    char* close = *line == '"' ? strchr(line + 1, '"') : nullptr;
    if (close) { ++name; *close = '\0'; p = close + 1; }
    else       { while (*p && *p != ' ' && *p != '\t') ++p; if (*p) *p++ = '\0'; }
    while (*p == ' ' || *p == '\t') ++p;
    text = p;
}

// ---------------------------------------------------------------------------
// findDesc: the description for one file, from FILES.BBS in its folder.
//
// Read on demand rather than held in RAM. A folder of two hundred files
// would be a 12 KB table on a board whose heap is measured in tens of KB,
// and the list is drawn one row at a time anyway, so the file is walked once
// per row. That is more reads than a cache would need and it is the right
// trade here: no allocation, no staleness, and a sysop who edits FILES.BBS
// on a laptop sees the change on the next listing rather than after a
// reboot.
// ---------------------------------------------------------------------------
void findDesc(const char* dir, const char* file, char* out, size_t n) {
    out[0] = '\0';
    char p[160];
    snprintf(p, sizeof(p), "%.140s/%s", dir, BBS_FILES_DESC);
    FILE* f = disk::open(p, "r");
    if (!f) return;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        char *name, *text;
        descSplit(line, name, text);
        if (*text && ieq(name, file)) { snprintf(out, n, "%.*s", static_cast<int>(n) - 1, text); break; }
    }
    fclose(f);
}

// ---------------------------------------------------------------------------
// setDesc: write one description back, through a temp file and a rename.
//
// FAT is not power-fail safe and this is the only thing the board writes to
// the card, so it is worth doing properly: build the whole new file beside
// the old one, flush it to the card, then rename over the top. A board that
// loses power mid-write loses the temp file and keeps the descriptions.
//
// The old file is only replaced when all of it was read and all of the new
// one was written (1.3.0): one that would not open for any reason but not
// being there, or that stopped part way (a card pulled, a bad sector), used
// to be replaced by whatever had been read so far.
// ---------------------------------------------------------------------------
// On a camera board (1.1.0) the camera's worker writes FILES.BBS too, so its
// temp file has a name of its own, and it can drop the lines of every photo
// a prune took in one rewrite (drop, file null).
//
// addFrom: another FILES.BBS whose lines for the dropped names go in instead
// (1.3.0): approved uploads bring their descriptions with them (descsFollow).
bool setDesc(const char* dir, const char* file, const char* text, const char* tmpExt = ".tmp",
             bool (*drop)(void*, const char*) = nullptr, void* dropCtx = nullptr,
             const char* addFrom = nullptr) {
    char cur[160], tmp[176];
    snprintf(cur, sizeof(cur), "%s/%s", dir, BBS_FILES_DESC);
    snprintf(tmp, sizeof(tmp), "%s/%s%s", dir, BBS_FILES_DESC, tmpExt);

    errno = 0;
    FILE* in = disk::open(cur, "r");
    if (!in && errno != ENOENT) return false;        // there, and unreadable: leave it be
    if (!in && !*text && !addFrom) return true;      // nothing to take out of nothing
    FILE* out = disk::open(tmp, "w");
    if (!out) { if (in) fclose(in); return false; }

    bool bad = false, wrote = false;
    bool mid  = false;       // line carries on one longer than the buffer
    bool eat  = false;       // and that one is not being kept
    bool open = false;       // the last thing written has no newline after it yet
    char line[128], keep[128];
    char *name, *words;
    auto put = [&]() {       // the row for file, on a line of its own
        if (open) fputc('\n', out);                  // a PC's editor may leave the last line open
        open = false;
        // A name with a space in it goes in quotes, or its description would
        // start at the space and belong to no file at all (1.3.0).
        const char* q = strpbrk(file, " \t") ? "\"" : "";
        fprintf(out, "%s%s%s %s\n", q, file, q, text);
        wrote = true;
    };
    if (in) {
        while (fgets(line, sizeof(line), in)) {
            const size_t len  = strlen(line);
            const bool   ends = len && line[len - 1] == '\n';
            if (!mid) {
                memcpy(keep, line, len + 1);
                descSplit(keep, name, words);
                eat = drop && drop(dropCtx, name);   // gone with its file (photoDescDrop)
                if (!eat && file && ieq(name, file)) {
                    eat = true;                      // replaced here, or deleted by empty text
                    if (*text && !wrote) put();
                }
            }
            mid = !ends;
            if (eat) continue;
            fputs(line, out);
            open = !ends;
        }
        bad = ferror(in) != 0;
        fclose(in);
    }
    if (!wrote && file && *text) put();
    if (addFrom && drop) {
        FILE* from = disk::open(addFrom, "r");
        if (!from) bad = true;
        mid = eat = false;
        while (from && fgets(line, sizeof(line), from)) {
            const size_t len = strlen(line);
            if (!mid) {
                memcpy(keep, line, len + 1);
                descSplit(keep, name, words);
                eat = !drop(dropCtx, name);
                if (!eat && open) fputc('\n', out);
            }
            mid = !(len && line[len - 1] == '\n');
            if (eat) continue;
            fputs(line, out);
            open = mid;
        }
        if (from) { if (ferror(from)) bad = true; fclose(from); }
    }

    if (fflush(out) != 0 || ferror(out)) bad = true;
    if (fclose(out) != 0) bad = true;                // FAT says "full" here
    if (bad) { remove(tmp); return false; }
    // Renamed over the old file first (1.1.0). FAT will not rename over a
    // file and says EEXIST, and only then, with the new file whole beside
    // it, does the old one go. Removing it first on every path lost every
    // description in the area whenever the rename then failed.
    if (rename(tmp, cur) == 0) return true;
    if (errno != EEXIST) { remove(tmp); return false; }
    remove(cur);
    return rename(tmp, cur) == 0;
}

// Moved: names a batch of approvals or rejections dealt with, as hashes, so
// that their descriptions follow them in one rewrite of each file however
// many there were (1.3.0). A for all used to leave every description behind
// in the staging folder.
struct Moved { uint32_t h[kMaxPendPerArea]; uint8_t n; };

bool inMoved(void* ctx, const char* name) {
    const Moved& m = *static_cast<const Moved*>(ctx);
    const uint32_t h = bbsu::foldHash(name);
    for (uint8_t i = 0; i < m.n; ++i) if (m.h[i] == h) return true;
    return false;
}

// descsFollow: the uploader's own words go with the file into the area (to),
// or away with a rejected one (to null), and out of the staging folder's
// list, where the next upload of that name would have taken them for its own.
void descsFollow(const char* pend, const char* to, Moved& m) {
    if (!m.n) return;
    char from[192];
    snprintf(from, sizeof(from), "%.160s/%s", pend, BBS_FILES_DESC);
    struct stat st;
    if (stat(from, &st) != 0) return;                // nothing was described
    if (to && !setDesc(to, nullptr, "", ".tmp", inMoved, &m, from)) return;   // kept where it is
    setDesc(pend, nullptr, "", ".tmp", inMoved, &m);
}

// ---------------------------------------------------------------------------
// readKey: areaN = <path> | <name>
//
// One key per area rather than a section each, because a plugin gets one
// config section and the core has no notion of a section a plugin owns
// several of. The pipe is what a sysop will actually type; a path with a
// pipe in it is not a path anybody has.
// ---------------------------------------------------------------------------
void readKey(void* ctx, const char* key, const char* value) {
    (void)ctx;
    if (strncmp(key, "area", 4) != 0) return;
    long n = strtol(key + 4, nullptr, 10);
    if (n < 1 || n > kCfgAreas) return;

    // <path> | <name> | <read> | <write>, the last two optional. Split on
    // every bar rather than the first, so a sysop can say
    //   area1 = admin/screens | Screens | staff | sysop
    char parts[6][kPathMax + kNameMax + 4] = {};
    uint8_t np = 0;
    const char* p = value;
    while (np < 6) {
        const char* bar = strchr(p, '|');
        size_t len = bar ? static_cast<size_t>(bar - p) : strlen(p);
        while (len && (p[len - 1] == ' ' || p[len - 1] == '\t')) --len;
        while (len && (*p == ' ' || *p == '\t')) { ++p; --len; }
        snprintf(parts[np], sizeof(parts[0]), "%.*s", static_cast<int>(len), p);
        ++np;
        if (!bar) break;
        p = bar + 1;
    }

    // Accept the path however a sysop naturally writes it. SD prints the
    // screens folder as /sd/screens, so that is what somebody types, and
    // treating it as relative to the card turned it into /sd//sd/screens
    // and silently pointed the area at nothing. All four of these mean the
    // same folder:  /sd/screens   sd/screens   /screens   screens
    const char* rel = parts[0];
    while (*rel == '/') ++rel;
    const char* mount = plat::sdBase()[0] ? plat::sdBase() + 1 : "sd";   // past its slash
    size_t mlen = strlen(mount);
    if (!strncmp(rel, mount, mlen) && (rel[mlen] == '/' || !rel[mlen])) {
        rel += mlen;
        while (*rel == '/') ++rel;
    }

    Area a;
    snprintf(a.path, sizeof(a.path), "%.*s", kPathMax, rel);
    snprintf(a.name, sizeof(a.name), "%.*s", kNameMax, np > 1 && parts[1][0] ? parts[1] : parts[0]);
    // A level the ladder does not recognise is refused rather than guessed
    // at, and the area keeps the plugin's level. Guessing here would mean a
    // typo quietly opening a staff area to everybody.
    if (np > 2 && parts[2][0] && !plugins::levelFromText(parts[2], a.read))
        plat::log("files: area%ld read level '%s' is not a level, using the fallback", n, parts[2]);
    if (np > 3 && parts[3][0] && !plugins::levelFromText(parts[3], a.up))
        plat::log("files: area%ld upload level '%s' is not a level, using the fallback", n, parts[3]);
    if (np > 4 && parts[4][0] && !plugins::levelFromText(parts[4], a.down))
        plat::log("files: area%ld download level '%s' is not a level, using the fallback", n, parts[4]);
    if (np > 5 && parts[5][0] && !plugins::levelFromText(parts[5], a.del))
        plat::log("files: area%ld delete level '%s' is not a level, using the fallback", n, parts[5]);
    if (!a.path[0]) return;
    if (strstr(a.path, "..")) {                      // a sysop typo, not an attack
        plat::log("files: area%ld path has .. in it, ignored", n);
        return;
    }
    if (!a.name[0]) snprintf(a.name, sizeof(a.name), "%.*s", kNameMax, a.path);

    uint8_t i = static_cast<uint8_t>(n - 1);
    g_area[i] = a;
    if (i + 1 > g_areas) g_areas = static_cast<uint8_t>(i + 1);
}

// Defined with the transfer code below, but start() is what establishes the
// count in the first place.
void recountPending();

// clearBackupsStaging: Backups (and Skins, 1.2.0) take nothing for
// approval, so anything in their staging folder at start is half a file from
// a transfer the board restarted in the middle of (1.1.0). Left there it
// would count as an upload awaiting approval for ever, and twenty of them
// would refuse every upload. Only while no transfer is running.
void clearStaging(uint8_t area) {
    char pd[160];
    if (area == 0xFF || claims::held(claims::Res::Transfer) || !pendPath(area, pd, sizeof(pd))) return;
    for (uint8_t guard = 0; guard < 32; ++guard) {       // one at a time: never remove mid-walk
        char victim[64] = "";
        DIR* d = disk::dir(pd);
        if (!d) return;
        for (struct dirent* e = readdir(d); e; e = readdir(d)) {
            if (e->d_name[0] == '.') continue;
            snprintf(victim, sizeof(victim), "%.60s", e->d_name);
            break;
        }
        closedir(d);
        if (!victim[0]) return;
        char full[224];
        snprintf(full, sizeof(full), "%s/%s", pd, victim);
        if (remove(full) != 0) return;
        plat::log("files: removed %s, half an upload to %s", victim, g_area[area].name);
    }
}

void clearBackupsStaging() {
    clearStaging(kAreaBackups);
    clearStaging(kAreaSkins);
}

bool start(Bbs& bbs) {
    (void)bbs;
    g_index = plugins::indexOf(kName);
    g_areas = 0;
    for (uint8_t i = 0; i < kMaxAreas; ++i) g_area[i] = Area();
    for (uint8_t i = 0; i < BBS_MAX_NODES + 2; ++i) g_at[i] = 0xFF;
    plugins::forEachKey(g_index, readKey, nullptr);

    // The ones the board provides, so a fresh card is not an empty room.
    // Screens is the folder the screen player already reads its overrides
    // from and Logs is where the caller log is mirrored, so both are things
    // a sysop wants at hand and neither is anybody else's business: staff
    // may look, the sysop may change.
    //
    // Logs only works because the log is mirrored to the card. The ring on
    // the internal partition is not reachable from a file area and should
    // not be.
    Area& scr = g_area[kAreaScreens];
    snprintf(scr.path, sizeof(scr.path), "%s", BBS_SD_SCREEN_DIR);
    snprintf(scr.name, sizeof(scr.name), "%s", "Screens");
    scr.read  = PlugLevel::Staff;
    scr.down  = PlugLevel::Staff;
    scr.up    = PlugLevel::Sysop;
    scr.del   = PlugLevel::Sysop;

    Area& lg = g_area[kAreaLogs];
    snprintf(lg.path, sizeof(lg.path), "%s", BBS_SD_LOG_DIR);
    snprintf(lg.name, sizeof(lg.name), "%s", "Logs");
    lg.read  = PlugLevel::Staff;
    lg.down  = PlugLevel::Staff;
    lg.up    = PlugLevel::Sysop;
    lg.del   = PlugLevel::Sysop;

    // The card's backup folder (1.1.0). The sysop's alone, every level: a
    // full backup carries the Wi-Fi password as typed and every account's
    // password hash, which is nobody else's to read.
    Area& bk = g_area[kAreaBackups];
    snprintf(bk.path, sizeof(bk.path), "%s", cardbak::kDir);
    snprintf(bk.name, sizeof(bk.name), "%s", "Backups");
    bk.read  = PlugLevel::Sysop;
    bk.down  = PlugLevel::Sysop;
    bk.up    = PlugLevel::Sysop;
    bk.del   = PlugLevel::Sysop;

#ifdef BBS_HAS_LCD
    // The panel's skins (1.2.0): the folder skin.cpp reads. Staff may look;
    // only the sysop sends, and what the sysop sends goes straight in.
    Area& sk = g_area[kAreaSkins];
    snprintf(sk.path, sizeof(sk.path), "%s", "skins");
    snprintf(sk.name, sizeof(sk.name), "%s", "Skins");
    sk.read = sk.down = PlugLevel::Staff;
    sk.up   = sk.del  = PlugLevel::Sysop;
#endif

    // The camera's photos (1.1.0). Its levels are the camera's, asked for
    // each time (photoMay), so these stay the fallbacks and are never read.
    Area& ph = g_area[kAreaPhotos];
    snprintf(ph.path, sizeof(ph.path), "%s", camrules::kPhotosDir);
    snprintf(ph.name, sizeof(ph.name), "%s", "Photos");
    ph.read = ph.down = ph.up = ph.del = PlugLevel::Sysop;
    Area& tl = g_area[kAreaTimed];
    snprintf(tl.path, sizeof(tl.path), "%s/%s", camrules::kPhotosDir, camrules::kTlFolder);
    snprintf(tl.name, sizeof(tl.name), "%s", "Timelapse");
    tl.read = tl.down = tl.up = tl.del = PlugLevel::Sysop;

    g_areas = kMaxAreas;

    // Make each area's folder if it is not there yet. This runs at start,
    // and a CONFIG save restarts the plugins, so adding an area in CONFIG
    // creates its folder on the way back up with nothing else to do.
    uint8_t live = 0, made = 0;
    for (uint8_t i = 0; i < g_areas; ++i) {
        if (!g_area[i].path[0]) continue;
        ++live;
        char full[160];
        snprintf(full, sizeof(full), "%s/%s", plat::sdBase(), g_area[i].path);
        struct stat st;
        bool had = stat(full, &st) == 0 && S_ISDIR(st.st_mode);
        if (!had) {
            if (makeAreaDir(g_area[i].path)) {
                ++made;
            } else {
                // Say so. This failed silently once and cost real time: the
                // card was 8.3 only, a folder called "textfiles" is nine
                // characters and therefore not a valid name at all, so the
                // mkdir was refused, the area listed as configured, and the
                // only symptom a sysop ever saw was "that folder is not on
                // the card" with nothing anywhere explaining it.
                plat::log("files: area%u could not make %s, so it will not list",
                          static_cast<unsigned>(i + 1), full);
            }
        }
    }
    clearBackupsStaging();
    recountPending();
    plat::log("files: %u area%s, %u folder%s created",
              live, live == 1 ? "" : "s", made, made == 1 ? "" : "s");
    return true;
}

// stop: a CONFIG save restarts this plugin and sends whoever was in it back
// to the prompt, and a transfer goes with them (1.3.0). It was left running,
// and its blocks went out as line noise over that caller's prompt.
void xferDropped(Session& s, bool whole);
void xferStop();
void stop() { xferStop(); }

// A caller leaving takes their place in an area with them. Sessions are a
// static pool, so anything not cleared here is inherited by the next caller
// on that node.
// Defined with the rest of the transfer code further down; onLogoff is the
// one thing above it that has to know a caller can vanish mid-transfer.
void startSend(Bbs& b, Session& s, const char* name, bool xmo, uint32_t now);
void startRecv(Bbs& b, Session& s, const char* arg, uint32_t now);
void doApprove(Bbs& b, Session& s, const char* a);
void doReject(Bbs& b, Session& s, const char* a);
void doErase(Bbs& b, Session& s, const char* a);
void askFor(Session& s, uint8_t what, bool keep = false);
void askYes(Session& s, uint8_t what, const char* name);
void listPending(Bbs& b, Session& s, uint8_t area);
void filesHelp(Bbs& b, Session& s, uint8_t area);
enum Move : uint8_t { MV_OK, MV_GONE, MV_TAKEN, MV_COMING };
Move moveIn(Session& s, uint8_t area, const char* name);
bool doRejectQuiet(Bbs& b, Session& s, uint8_t area, const char* name);
void backToArea(Bbs& b, Session& s);
void filesPrompt(Session& s);          // defined below, used by listDone

// listDone: a listing has finished, one way or the other.
//
// The prompt is emitted as the last row of a listing that runs to the end,
// which works right up until somebody presses Q at [More]. Then the row is
// never reached, the core hands the session back here without drawing a
// shell prompt, and the caller is left staring at "Stopped." with no way to
// know the file areas still have them.
//
// Only on an abort: a listing that finished has already drawn its prompt,
// and drawing a second one would just be a blank line and a repeat.
void listDone(Session& s, bool aborted) {
    if (aborted) filesPrompt(s);
}

bool xferWhole();
void onLogoff(Session& s) {
    xferDropped(s, xferWhole());
    g_at[slotOf(s)]    = 0xFF;
    g_where[slotOf(s)]   = Where::Out;
    g_sel[slotOf(s)]     = 0;
    g_ask[slotOf(s)]     = AskNone;
    g_menuRows[slotOf(s)] = 0;
}

// ---------------------------------------------------------------------------
// areaMenu: the areas, numbered, in as many columns as the terminal has room
// for.
//
// One column at 40, two at 80, and the width of a column comes from the
// longest name rather than from a guess, so a board with short names gets
// more of them on a line. A C64 caller and a PuTTY caller should both get
// something that fits; giving both the narrow case is the mistake already
// made once with the description column.
//
// Areas the caller may not read are not here, and the numbers are still the
// config slots, so FILES 4 means area 4 to everybody.
// ---------------------------------------------------------------------------
// canPoint: this terminal can draw a highlight bar and send cursor keys.
// Plain ASCII can do neither, so it gets the numbers and nothing else,
// which is the same split the forms already make.
bool canPoint(Session& s) { return s.term.isAnsi() || s.term.isPet(); }

// visibleAreas: the areas this caller may see, in menu order, and the number
// of columns the menu will lay them out in.
//
// Drawing and the cursor keys both go through here on purpose. When they
// each worked it out for themselves the highlight could sit on a different
// area than the one that opened, and that is a bug a caller reads as the
// board being broken rather than as an off-by-one.
uint8_t visibleAreas(Session& s, uint8_t* out, uint8_t* perRow, uint8_t* widestOut) {
    uint8_t n = 0, widest = 0;
    for (uint8_t i = 0; i < g_areas; ++i) {
        if (!g_area[i].path[0] || !mayRead(s, i)) continue;
        out[n++] = i;
        uint8_t w = static_cast<uint8_t>(strlen(g_area[i].name));
        if (w > widest) widest = w;
    }
    if (widestOut) *widestOut = widest;
    if (perRow) {
        // A cell is "nn  " plus the name field, and the name field has to
        // hold the widest name plus the " (staff)" marker plus two spaces
        // between columns. The old arithmetic divided by widest + 6 while
        // printing widest + 14, so a wide board packed four columns into a
        // line that fitted three and wrapped every row.
        uint8_t cols  = s.term.cols() ? s.term.cols() : 40;
        uint8_t cellW = static_cast<uint8_t>(widest + 14);
        uint8_t pr    = static_cast<uint8_t>(cols / cellW);
        if (!pr) pr = 1;
        if (pr > 4) pr = 4;
        *perRow = pr;
    }
    return n;
}

// pastTen: this caller can see an area numbered past 10, which a single key
// cannot open: 1 to 9 are themselves and 0 is ten. Those take # and the
// number, typed and confirmed with Enter, the way the forums take numbers
// (1.1.0, when Backups became 11). Only the sysop sees one today.
bool pastTen(Session& s) {
    for (uint8_t i = 10; i < g_areas; ++i)
        if (g_area[i].path[0] && mayRead(s, i)) return true;
    return false;
}

// startsMore: could the digit d (1 to 9) be the first of a longer area
// number this caller can open, 12 for Photos, 13 for Timelapse? Then one
// key cannot mean the area d (1.2.1): the digit starts a number typed on
// the prompt line and Enter takes it, the forums' way since 0.21.6, and
// plain ASCII, which has no cursor, can reach every area by number. When
// it cannot, the digit opens area d at once, as it always has, so a caller
// with areas 1 to 8 never waits for an Enter.
//
// From 11 up, as pastTen: 10 is '0', a key of its own, so a co-sysop who
// sees 1 to 10 and nothing past (Logs is staff's) gets area 1 on the key.
bool startsMore(Session& s, uint8_t d) {
    for (uint8_t i = 10; i < g_areas; ++i) {
        const unsigned shown = i + 1u;
        if (shown / 10u == d && mayRead(s, i)) return true;
    }
    return false;
}

void areaMenu(Bbs& b, Session& s) {
    Term& t = s.term;
    Timeline& tl = s.tl;
    char buf[96];

    uint8_t visible[kMaxAreas];
    uint8_t widest = 0;
    uint8_t perRow = 1;
    uint8_t n = visibleAreas(s, visible, &perRow, &widest);

    // A config reload can take areas away underneath a caller who is sitting
    // on the menu, so the bar is clamped here rather than trusted.
    uint8_t slot = slotOf(s);
    if (n && g_sel[slot] >= n) g_sel[slot] = static_cast<uint8_t>(n - 1);

    uint8_t rows = 1;                     // the title bar
    b.rowTitle(s, "File areas");
    if (!n) {
        t.color(tl, Color::Grey);
        t.text(tl, "Nothing here yet. The sysop sets areas up in CONFIG.");
        t.nl(tl);
        g_menuRows[slot] = 2;
        return;
    }

    bool point = canPoint(s);
    t.color(tl, Color::LightGreen);
    for (uint8_t i = 0; i < n; ++i) {
        uint8_t a = visible[i];
        bool last = (i % perRow) == static_cast<uint8_t>(perRow - 1) || i + 1 == n;
        bool here = point && i == g_sel[slot];
        // An area with a read level of its own is marked, so a sysop can see
        // at a glance which ones a caller will not be shown. Lost when the
        // menu moved out of rows() into here, and only a test noticed.
        const PlugLevel rd = areaRead(a);
        bool shut = rd != PlugLevel::Nobody && rd != PlugLevel::All;
        char nm[kNameMax + 10];
        snprintf(nm, sizeof(nm), "%s%s", g_area[a].name, shut ? " (staff)" : "");
        // The highlight covers the number and the name together, because a
        // bar on the name alone reads as the name being special rather than
        // as this being the row you are standing on.
        // The last cell on a row is padded to the name width rather than the
        // full cell, so the bar still looks deliberate without ever reaching
        // the final column. Filling the final column makes the terminal wrap,
        // and the newline that follows then lands as a blank row.
        //
        // It is padded whether or not it is highlighted, and that matters:
        // the width has to be the same either way. It used to be widest + 8
        // when highlighted and nothing at all when not, which was invisible
        // while every redraw cleared the screen first. Once the menu started
        // drawing over itself in place, moving the bar OFF the last cell
        // printed a shorter line than the one underneath and left the old
        // reverse-video block sitting on the screen to the right of it.
        int pad = last ? static_cast<int>(widest + 8)
                       : static_cast<int>(widest + 10);
        snprintf(buf, sizeof(buf), "%2u  %-*.*s", static_cast<unsigned>(a + 1),
                 pad, static_cast<int>(widest + 8), nm);
        if (here) t.reverse(tl, true);
        t.text(tl, buf);
        if (here) t.reverse(tl, false);
        if (last) { t.nl(tl); ++rows; }
    }
    g_menuRows[slot] = rows;
}

// filesPrompt: the subsystem's own prompt line, drawn wherever a caller
// lands. The core's shell prompt is not running while the plugin owns the
// session, so this is the only thing telling them what to type.
void filesPrompt(Session& s) {
    Term& t = s.term;
    Timeline& tl = s.tl;
    t.nl(tl);
    t.color(tl, Color::Cyan);
    // Two tests, not one. A PETSCII C64 can point, so canPoint() alone put a
    // 49 character line on a 40 column screen, where it wrapped and cost a
    // row off a screen that only has 25. Pointing is about the terminal's
    // attributes; fitting is about its width, and they are not the same
    // question.
    bool wide = t.cols() >= 60;
    (void)wide;
    if (g_where[slotOf(s)] == Where::Area) {
        // What you can do here, then the prompt itself. Only what this
        // caller may actually do: a section they cannot upload to should
        // not advertise U at them and then refuse it.
        uint8_t at = g_at[slotOf(s)];
        bool up = at != 0xFF && mayUp(s, at);
        bool dl = at != 0xFF && mayDel(s, at);
        char line[96];
        if (t.cols() >= 60)
            snprintf(line, sizeof(line),
                     "L lists, a number downloads%s%s, ? help, Q/ESC back",
                     up ? ", U uploads, D describes" : "",
                     dl ? ", P pending" : "");
        else
            snprintf(line, sizeof(line), "L list, number gets%s%s, ? help, Q/ESC",
                     up ? ", U send" : "", dl ? ", P pend" : "");
        t.text(tl, line);
        t.nl(tl);
        // [S1] Files> : the section you are in, the way a node number is
        // shown everywhere else on the board.
        t.color(tl, Color::LightGreen);
        snprintf(line, sizeof(line), "[S%u] ", static_cast<unsigned>(at + 1));
        t.text(tl, line);
        t.color(tl, Color::White);
        t.text(tl, "Files> ");
        return;                      // no trailing newline: this is a prompt
    }
    else if (canPoint(s) && wide)
        t.text(tl, "Files: cursor keys and Enter, or a number. Q quits");
    else if (canPoint(s) && wide)
        t.text(tl, "Files: cursor keys and Enter, or a number. Q/ESC quits");
    else if (canPoint(s))
        t.text(tl, "Files: cursors, Enter, number. Q quits");   // 38, fits 40
    // No cursor to reach 11 with, so the one way there is said (1.1.0).
    else if (pastTen(s) && wide)
        t.text(tl, "Files: a number opens an area, # for 11 and up. Q quits");
    else if (pastTen(s))
        t.text(tl, "Files: number opens, # for 11+. Q quits");  // 39, fits 40
    else
        t.text(tl, "Files: number opens an area, Q quits");
    t.nl(tl);
    t.color(tl, Color::White);
}

// ===========================================================================
// The listing's page, built on the background runner (1.1.2).
//
// A row of a file listing used to cost a walk of the folder from the top to
// that row, a stat of the file (on FAT, a search of the folder), and a read
// of FILES.BBS from the top for its description: about twenty rows a pass,
// so a page of the Screens area (34 files) held the loop 123 to 313 ms on
// the bench, and 200 files would be about a second, for any caller with the
// area's read level (internal/audit-1.1.2-2026-09-26.md, item 5). The Photos
// area walked the Photos folder and every handle folder for every row.
//
// Now a page, kPage rows, is built at once by a runner job: the folder read
// once through plat::sdList (FatFs's own entries carry the sizes, so no file
// is looked up by name), FILES.BBS read once for all of the page's
// descriptions. The loop draws rows from it through the ordinary paced list,
// and a row the page does not have yet holds the list (Bbs::listHold) until
// the runner has built it.
//
// One page, shared, on the heap while anybody is listing: 2.5 KB that every
// board would otherwise keep in static DRAM, and the camera boards have 6 to
// 8 KB of that. Tagged with the area and the first row it holds; a caller
// who finds somebody else's page asks for their own, which is what a cache
// does (claims.h's seize). A finished build is the asker's until they have
// drawn from it or a second has gone by (g_pageFor), so two callers listing
// at once both get there: without it, whoever was serviced first took the
// other's build and asked for its own, and a slow terminal never drew.
// ===========================================================================
constexpr uint8_t kPage     = 24;
constexpr uint8_t kPageName = 49;

struct PageEnt {
    char     name[kPageName];
    uint32_t size;
    char     desc[kDescMax + 1];
};

struct Page {
    uint8_t  area    = 0xFF;
    uint16_t start   = 0;        // the first row this page holds (0-based)
    uint8_t  count   = 0;        // rows it holds
    bool     end     = false;    // the folder ends inside this page
    bool     missing = false;    // the folder is not on the card
    PageEnt  e[kPage];
};

struct PageJob {
    runner::Job job;
    Page*    page  = nullptr;
    uint8_t  area  = 0xFF;       // in
    uint16_t start = 0;          // in
    uint16_t gen   = 0;          // g_pageGen when it was asked for
    uint16_t call  = 0;          // Session::call of the caller who asked
    char     rel[kPathMax + 1] = {};   // in: the area's folder under the card
};
PageJob  g_pj;
Page*    g_page = nullptr;       // the loop's: read only once the job is DONE
bool     g_pageOk = false;       // g_page holds a finished build
uint16_t g_pageGen = 0;          // moved on by pageDrop: an older build is stale
uint16_t g_pageFor = 0;          // the caller a finished build waits for, 0 anybody
uint32_t g_pageAt  = 0;          // when it finished

// --- the runner's side -------------------------------------------------------

struct PageWalk {
    Page*       p;
    uint16_t    want;            // the row the page starts at
    uint16_t    seen;            // rows walked past so far
    const char* sub;             // Photos: the handle folder being walked, "" at the top
    bool        photos;
};

bool pageTake(PageWalk& w, const char* name, uint32_t size) {
    if (w.seen++ < w.want) return true;                   // before the page
    if (w.p->count >= kPage) return false;                // after it: stop
    PageEnt& e = w.p->e[w.p->count++];
    if (w.sub && *w.sub) snprintf(e.name, sizeof(e.name), "%.20s/%.27s", w.sub, name);
    else                 snprintf(e.name, sizeof(e.name), "%.48s", name);
    e.size    = size;
    e.desc[0] = '\0';
    return true;
}

bool pageSubEntry(void* ctx, const char* name, bool dir, uint32_t size) {
    PageWalk& w = *static_cast<PageWalk*>(ctx);
    if (dir || ieq(name, BBS_FILES_DESC)) return true;
    return pageTake(w, name, size);
}

bool pageEntry(void* ctx, const char* name, bool dir, uint32_t size) {
    PageWalk& w = *static_cast<PageWalk*>(ctx);
    if (ieq(name, BBS_FILES_DESC)) return true;           // the descriptions are not a file
    // The Photos area: a handle folder's photos in place of the folder, in
    // the order the card gives both, as photoEntry numbers them.
    if (w.photos && dir) {
        if (camrules::isSystemFolder(name)) return true;   // its own area
        char rel[96];
        snprintf(rel, sizeof(rel), "%s/%.60s", camrules::kPhotosDir, name);
        w.sub = name;
        const bool more = plat::sdList(rel, pageSubEntry, &w) && w.p->count < kPage;
        w.sub = "";
        runner::breathe();
        return more || w.p->count < kPage;
    }
    return pageTake(w, name, size);
}

// pageDescs: FILES.BBS once, for every row of the page.
void pageDescs(Page& p, const char* dir) {
    char path[192];
    snprintf(path, sizeof(path), "%.160s/%s", dir, BBS_FILES_DESC);
    FILE* f = disk::open(path, "r");
    if (!f) return;
    char line[128];
    uint8_t left = p.count;
    while (left && fgets(line, sizeof(line), f)) {
        char *nm, *sp;
        descSplit(line, nm, sp);
        if (!*sp) continue;
        for (uint8_t k = 0; k < p.count; ++k) {
            if (p.e[k].desc[0] || !ieq(nm, p.e[k].name)) continue;
            snprintf(p.e[k].desc, sizeof(p.e[k].desc), "%.*s", static_cast<int>(kDescMax), sp);
            --left;
            break;
        }
    }
    fclose(f);
}

void pageWork(runner::Job&) {
    Page& p = *g_pj.page;
    p.area    = g_pj.area;
    p.start   = g_pj.start;
    p.count   = 0;
    p.end     = false;
    p.missing = false;
    const bool photos = g_pj.area == kAreaPhotos;
    PageWalk w{ &p, g_pj.start, 0, "", photos };
    if (!plat::sdList(g_pj.rel, pageEntry, &w)) {
        p.missing = true;
        p.end     = true;
        return;
    }
    p.end = p.count < kPage;
    runner::breathe();
    const char* base = plat::sdBase();
    char dir[160];
    snprintf(dir, sizeof(dir), "%.40s/%.100s", base, g_pj.rel);
    if (photos) {
        // A photo in a handle folder has its description in that folder's
        // FILES.BBS: one read of each folder the page touches.
        for (uint8_t k = 0; k < p.count; ++k) {
            const char* slash = strchr(p.e[k].name, '/');
            if (!slash) continue;
            const size_t pl = static_cast<size_t>(slash - p.e[k].name) + 1;
            bool done = false;                      // this folder's lines were read for an earlier row
            for (uint8_t m = 0; m < k && !done; ++m) done = !strncmp(p.e[m].name, p.e[k].name, pl);
            if (done) continue;
            char sub[192];
            snprintf(sub, sizeof(sub), "%.150s/%.*s", dir, static_cast<int>(pl - 1 < 40 ? pl - 1 : 40), p.e[k].name);
            // The folder's own lines, read once for every row of it on the page.
            FILE* f = nullptr;
            char path[224];
            snprintf(path, sizeof(path), "%.200s/%s", sub, BBS_FILES_DESC);
            f = disk::open(path, "r");
            const size_t pre = static_cast<size_t>(slash - p.e[k].name) + 1;
            if (f) {
                char line[128];
                while (fgets(line, sizeof(line), f)) {
                    char *nm, *sp;
                    descSplit(line, nm, sp);
                    if (!*sp) continue;
                    for (uint8_t m = k; m < p.count; ++m) {
                        if (strncmp(p.e[m].name, p.e[k].name, pre) || p.e[m].desc[0]) continue;
                        if (ieq(nm, p.e[m].name + pre))
                            snprintf(p.e[m].desc, sizeof(p.e[m].desc), "%.*s", static_cast<int>(kDescMax), sp);
                    }
                }
                fclose(f);
            }
            runner::breathe();
        }
        pageDescs(p, dir);                          // the photos at the top of Photos
        return;
    }
    pageDescs(p, dir);
}

// --- the loop's side ---------------------------------------------------------

// pageFor: a finished page holding row want of area at, or null; asks the
// runner for one when there is none, so the caller holds the list meanwhile.
const PageEnt* pageRow(uint16_t call, uint8_t at, uint16_t want, bool& ended, bool& missing, uint16_t& seen) {
    ended = missing = false;
    seen  = 0;
    if (runner::done(g_pj.job)) {
        runner::collect(g_pj.job);
        // A page asked for before a file went in or out is not kept.
        g_pageOk  = g_pj.gen == g_pageGen;
        g_pageFor = g_pageOk ? g_pj.call : 0;
        g_pageAt  = plat::millis();
    }
    if (g_page && g_pageOk && runner::idle(g_pj.job) && g_page->area == at) {
        const Page& p = *g_page;
        if (want >= p.start && want < p.start + p.count) {
            if (g_pageFor == call) g_pageFor = 0;            // drawn from: anybody's now
            return &p.e[want - p.start];
        }
        if (p.end && want >= p.start + p.count) {
            ended   = true;
            missing = p.missing;
            seen    = static_cast<uint16_t>(p.start + p.count);
            if (g_pageFor == call) g_pageFor = 0;
            return nullptr;
        }
    }
    if (!runner::idle(g_pj.job)) return nullptr;                // one being built: wait for it
    // Somebody else's build, not yet drawn from: theirs for a second.
    if (g_pageFor && g_pageFor != call && plat::millis() - g_pageAt < 1000) return nullptr;
    g_pageFor = 0;
    if (!g_page) {
        g_page = static_cast<Page*>(malloc(sizeof(Page)));
        if (!g_page) return nullptr;
        new (g_page) Page();
    }
    g_pageOk      = false;
    g_pj.page     = g_page;
    g_pj.gen      = g_pageGen;
    g_pj.call     = call;
    g_pj.area     = at;
    g_pj.start    = static_cast<uint16_t>((want / kPage) * kPage);
    snprintf(g_pj.rel, sizeof(g_pj.rel), "%s", g_area[at].path);
    g_pj.job.work = pageWork;
    g_pj.job.name = "files page";
    runner::post(g_pj.job);
    return nullptr;
}

// pageDrop: the page is out of date (a file went in, out, or was described).
void pageDrop() {
    g_pageOk = false;
    ++g_pageGen;                     // and a build already out is stale when it lands
}

// pageRelease: back to the heap once nobody is listing and no build is out.
void pageRelease() {
    if (!g_page || !runner::idle(g_pj.job)) return;
    bool listing = false;
    Bbs::instance().eachSession([](void* ctx, Session& x) {
        if ((x.st == SState::List || x.st == SState::More) && x.list == ListKind::PlugRows &&
            x.listPlugin == g_index)
            *static_cast<bool*>(ctx) = true;
    }, &listing);
    if (listing) return;
    g_page->~Page();
    free(g_page);
    g_page   = nullptr;
    g_pageOk = false;
}

// ---------------------------------------------------------------------------
// rows: the paged list, both kinds. listIdx is the row, as in the core's own
// list builders, and returning false ends the list.
// ---------------------------------------------------------------------------
bool pageRowDraw(Session& s, uint8_t at, uint16_t want, const PageEnt& pe);

bool rows(Session& s) {
    Bbs& b = Bbs::instance();
    uint8_t at = g_at[slotOf(s)];
    if (at == 0xFF) return false;

    // ---- one area's files ------------------------------------------------
    char dir[128];
    if (!areaPath(at, dir, sizeof(dir))) return false;

    uint8_t i = s.listIdx;
    if (i == 0) { ++s.listIdx; b.rowTitle(s, g_area[at].name); return true; }

    // From the page the runner builds (1.1.2). Not there yet: hold the list,
    // with the row not taken, and look again next pass.
    {
        const uint16_t want = static_cast<uint16_t>(i - 1);
        bool ended = false, missing = false;
        uint16_t seen = 0;
        // The core counts a list's rows in a byte, and row 256 is row 0: a
        // folder of 254 files or more listed itself again from the title,
        // for ever (1.3.0). It stops short of that, says so, and a number
        // still reaches the files past it.
        if (i == 255) return false;
        const PageEnt* pe = pageRow(s.call, at, want, ended, missing, seen);
        if (!pe && !ended) { b.listHold(s); return true; }
        ++s.listIdx;
        // The last row there is room for ends the list and prompts. 253
        // files exactly is all of them, so only a 254th says there are more.
        if (i == 254 && !missing && (pe || want == seen)) {
            if (pe) b.rowText(s, Color::Grey, "More files than one list can show.");
            else    b.rowRule(s);
            filesPrompt(s);
            return true;
        }
        if (missing) {
            // The folder is made at start, so reaching this means it went
            // away afterwards: the card was pulled, or somebody deleted it
            // on a PC. Not "any more": it may never have been there.
            if (i == 1) {
                b.rowText(s, Color::LightRed, "That folder is not on the card.");
                if (plugins::mayUse(s, PlugLevel::Staff))
                    b.rowText(s, Color::Grey, "Check the area's path in CONFIG files.");
                return true;
            }
            return false;
        }
        if (!pe) {
            if (want == 0) {
                b.rowText(s, Color::Grey, "Nothing in here yet.");
                return true;
            }
            if (want == seen) { b.rowRule(s); return true; }
            // The subsystem's own prompt is the last thing the list emits.
            // The core hands the session back to this plugin when rows()
            // returns false, and draws no shell prompt, so if this is not
            // here the caller is left with no idea what to type.
            if (want == seen + 1) { filesPrompt(s); return true; }
            return false;
        }
        return pageRowDraw(s, at, want, *pe);
    }
}

// pageRowDraw: one row of a file listing, from the page.
bool pageRowDraw(Session& s, uint8_t at, uint16_t want, const PageEnt& pe) {
    Bbs& b = Bbs::instance();
    char buf[96];
    char fname[kDescMax + 1];
    snprintf(fname, sizeof(fname), "%s", pe.name);
    const unsigned long kb = (static_cast<unsigned long>(pe.size) + 1023u) / 1024u;
    const char* desc = pe.desc;
    // Name, size, then whatever width is left for the description. A 40
    // column terminal gets 18 characters of it and an 80 column one gets 58,
    // rather than both being cut to the narrow case: 18 characters is meaner
    // than any real BBS managed and there is no reason to spend the width
    // that is sitting there. 12 + 1 + 6 + 1 = 20 goes to the name and size.
    unsigned cols = s.term.cols() ? s.term.cols() : 40;
    // Backups (1.1.0) shows the whole name, which is how one backup is told
    // from another: unleashed-20260924-1455.zip cut to twelve characters is
    // every backup made that year. 27 is the longest name RESTORE SD lists,
    // and with the number and the size it is 37 columns, inside 40. What is
    // left over is the description, as elsewhere.
    unsigned nw   = at == kAreaBackups ? cardbak::kNameMax : 12;
    // A photo's name is its date, and its handle when it has one: 24
    // characters at 40 columns, the whole 44 at 80.
    if (at == kAreaPhotos || at == kAreaTimed) nw = cols >= 80 ? 44u : 24u;
    unsigned used = nw + 12;                    // "nn " + name + " " + "nnnnnK" + " ", and the margin
    unsigned dw   = cols > used + 1 ? cols - used : 1;
    if (dw > kDescMax) dw = kDescMax;
    // Numbered, because the number is how a caller picks a file. An
    // unnumbered listing followed by "type the name" is asking somebody to
    // retype what is already on their screen.
    snprintf(buf, sizeof(buf), "%2u %-*.*s %5luK %-*.*s",
             static_cast<unsigned>(want + 1), static_cast<int>(nw), static_cast<int>(nw), fname, kb,
             static_cast<int>(dw), static_cast<int>(dw), desc);
    b.rowText(s, Color::LightGrey, buf);
    return true;
}

// ---------------------------------------------------------------------------
// enter / leave / listArea: the subsystem.
// ---------------------------------------------------------------------------
// How the menu gets onto the screen.
//
//   Fresh   clear first: coming in from somewhere else
//   Keep    no clear: a door screen has just played and wiping it would be
//           the same as not having one
//   Again   draw over the rows it drew last time, touching nothing above
//
// Again is what a cursor key uses. Clearing on every keypress is what made
// the door banner flash away the moment anybody moved the highlight, and
// Rob's instinct was right: only the part below the header should refresh.
// The rows are identical in length between redraws, only the highlight
// moves, so drawing over them leaves no tails behind.
enum class Draw : uint8_t { Fresh, Keep, Again };

void showMenu(Bbs& b, Session& s, Draw how = Draw::Fresh) {
    // g_at is deliberately left alone: it is the area this caller last
    // opened, not where they are standing, and DESC at the command prompt
    // reads it. g_where is the one that says where they are.
    uint8_t slot = slotOf(s);
    g_where[slot] = Where::Menu;

    // +2 for the blank line and the hint line filesPrompt adds under the
    // menu. Only a terminal that can move its cursor can do this; anything
    // else falls back to a clear, which is what it always did.
    if (how == Draw::Again && canPoint(s) && g_menuRows[slot])
        s.term.up(s.tl, static_cast<uint8_t>(g_menuRows[slot] + 2));
    else if (how == Draw::Fresh)
        s.term.cls(s.tl);

    areaMenu(b, s);
    filesPrompt(s);
}

// listArea: hand the session to the core's list machinery for this area's
// files. The plugin still owns the session, so when the list finishes the
// core gives it back rather than dropping the caller at the shell prompt.
void listArea(Bbs& b, Session& s, uint8_t area) {
    g_where[slotOf(s)] = Where::Area;
    g_at[slotOf(s)]    = area;
    s.term.cls(s.tl);
    pageDrop();                          // a listing reads the folder as it is now (1.1.2)
    b.startPluginList(s, g_index);
}

// leave: hand the caller back to the shell, and say where they are going
// rather than what they have stopped doing.
//
// This said "Out of files.", which reads as the board having run out of
// them rather than as the caller stepping out of a room. A line a caller
// sees on the way out of every subsystem is worth getting right, and the
// forums will say the same thing in their own words.
void leave(Bbs& b, Session& s) {
    g_where[slotOf(s)] = Where::Out;
    s.term.nl(s.tl);
    s.term.color(s.tl, Color::Grey);
    s.term.text(s.tl, "Leaving the file areas. Returning to the BBS...");
    b.release(s);
}

void enter(Bbs& b, Session& s) {
    if (!plat::sdBase()[0]) {
        s.term.color(s.tl, Color::Grey);
        s.term.text(s.tl, "No card in the board, so no file areas.");
        b.prompt(s);
        return;
    }
    if (!b.own(s, g_index)) { b.prompt(s); return; }
    b.setDoing(s, "FILES");
    // No question carried in from last time. A caller can leave the file
    // areas without answering one: a config save hands them home, and a
    // sysop answering a ring is taken straight to the room (1.1.0). Without
    // this their next visit's keys went to a question nobody could see.
    g_ask[slotOf(s)] = AskNone;
    s.term.reset(s.tl);
    // A board with screens/files gets a way in. Without one the caller lands
    // on the menu, the same deal the chat room has with chatin.
    s.term.cls(s.tl);
    if (b.showScreen(s, "files")) s.term.nl(s.tl);
    showMenu(b, s, Draw::Keep);     // the screen just played: do not wipe it
}

// describePhoto: a photo's description, asked of the photos' one writer on the
// runner. A photo in a handle folder is described in that folder's file.
bool describePhoto(uint8_t at, const char* nm, const char* text) {
    char sub[24] = "";
    const char* slash = strchr(nm, '/');
    if (slash) {
        snprintf(sub, sizeof(sub), "%.*s", static_cast<int>(slash - nm < 23 ? slash - nm : 23), nm);
        nm = slash + 1;
    }
    if (at == kAreaTimed) {
        // The timed shots' folder sits under Photos by its own name.
        snprintf(sub, sizeof(sub), "%.23s", g_area[at].path + strlen(camrules::kPhotosDir) +
                 (g_area[at].path[strlen(camrules::kPhotosDir)] == '/' ? 1 : 0));
    }
    return files::photoDesc(sub, nm, text);
}

// onKey: the subsystem's keys. Digits pick an area, and they accumulate so
// area 12 is reachable on a board with twelve of them: a single keypress
// would cap the whole design at nine.
void onKey(Session& s, int k, uint32_t now) {
    Bbs& b = Bbs::instance();
    uint8_t slot = slotOf(s);

    // A question is open: the line editor owns the keys until it says
    // otherwise. Same editor the shell uses, so backspace and the abort
    // keys do what a caller already expects.
    // A yes/no dialog is open: one key answers it and nothing else does.
    if (g_ask[slot] == AskYesDown || g_ask[slot] == AskYesDel || g_ask[slot] == AskYesRej) {
        uint8_t what = g_ask[slot];
        g_ask[slot] = AskNone;
        bool xmo = (what == AskYesDown && (k == 'x' || k == 'X'));
        // Enter means yes for a download and no for an erase. The default
        // on a destructive question should never be the destructive one.
        bool yes = xmo || k == 'y' || k == 'Y' ||
                   (k == KEY_ENTER && what == AskYesDown);
        s.term.text(s.tl, xmo ? "X" : (yes ? "Y" : "N"));
        s.term.nl(s.tl);
        if (!yes) { backToArea(b, s); return; }
        if (what == AskYesDown) {
            char name[kDescMax + 1];
            snprintf(name, sizeof(name), "%s", g_pend[slot]);
            startSend(b, s, name, xmo, now);
        } else if (what == AskYesRej) {
            doReject(b, s, g_pend[slot]);
        } else {
            doErase(b, s, g_pend[slot]);
        }
        return;
    }

    // A typed question is open: the line editor owns the keys until it says
    // otherwise. The same editor the shell uses, so backspace and the abort
    // keys do what a caller already expects.
    if (g_ask[slot] != AskNone) {
        LineEditor::Res r = s.ed.key(k, s.term, s.tl);
        if (r == LineEditor::Res::Editing) return;
        uint8_t what = g_ask[slot];
        g_ask[slot] = AskNone;
        if (r == LineEditor::Res::Abort) { backToArea(b, s); return; }

        char answer[kDescMax + 1];
        snprintf(answer, sizeof(answer), "%s", s.ed.text());
        s.term.nl(s.tl);

        // A lone Q backs out, because the prompt line still on the screen
        // above says "Q/ESC back" and a caller has no way to know that
        // stopped being true once a question opened. ESC always worked; Q
        // was being typed into the answer, so the board looked deaf to the
        // key it had just advertised. No answer here is ever a bare Q.
        if ((answer[0] == 'q' || answer[0] == 'Q') && !answer[1]) {
            backToArea(b, s);
            return;
        }

        uint8_t at = g_at[slot];
        char name[kDescMax + 1];
        switch (what) {
        case AskArea: {
            // The same answer for a number that is no area and one this
            // caller may not read, as at a single key. Nothing typed is
            // nothing asked for.
            if (!answer[0]) { backToArea(b, s); return; }
            long want = strtol(answer, nullptr, 10);
            if (want >= 1 && want <= g_areas && g_area[want - 1].path[0] &&
                mayRead(s, static_cast<uint8_t>(want - 1))) {
                listArea(b, s, static_cast<uint8_t>(want - 1));
                return;
            }
            s.term.color(s.tl, Color::LightRed);
            s.term.text(s.tl, "No area by that number.");
            backToArea(b, s);
            return;
        }
        case AskDescNum: {
            if (!nthFile(at, fileNo(answer), name, sizeof(name))) {
                s.term.color(s.tl, Color::LightRed);
                s.term.text(s.tl, "No file with that number. L lists them.");
                backToArea(b, s);
                return;
            }
            snprintf(g_pend[slot], sizeof(g_pend[0]), "%s", name);
            askFor(s, AskDescText);
            return;
        }
        case AskUpDesc: {
            uint8_t area = g_pendArea[slot];
            char pd[160], dir[128];
            if (!pendPath(area, pd, sizeof(pd)) ||
                !areaPath(area, dir, sizeof(dir))) { backToArea(b, s); return; }

            // Somebody who can approve does not queue behind themselves.
            // Making a sysop approve their own upload is ceremony, not
            // review, and ceremony is what stops people using a thing. Its
            // description goes straight into the area (1.1.2): it went into
            // the staging folder first and was taken out again, which left
            // an empty FILES.BBS behind there that P then listed.
            if (mayDel(s, area)) {
                if (moveIn(s, area, g_pend[slot]) == MV_OK) {
                    if (answer[0]) setDesc(dir, g_pend[slot], answer);
                    pageDrop();
                    s.term.color(s.tl, Color::LightGreen);
                    char msg[80];
                    snprintf(msg, sizeof(msg), "%.40s is live.", g_pend[slot]);
                    s.term.text(s.tl, msg);
                } else {
                    s.term.color(s.tl, Color::LightRed);
                    s.term.text(s.tl, fitText(s, "Could not make it live. It is still waiting.",
                                              "Not made live. It is still waiting."));
                }
            } else {
                // The description lives beside the file while it waits, in
                // the staging folder's own FILES.BBS. Same format, same
                // code, and a sysop with the card in a laptop can read both.
                if (answer[0]) setDesc(pd, g_pend[slot], answer);
                s.term.color(s.tl, Color::Yellow);
                s.term.text(s.tl,
                    "Thanks. Staff will look at it before anyone else sees it.");
            }
            backToArea(b, s);
            return;
        }
        case AskDescText: {
            char dir[128];
            if (!areaPath(at, dir, sizeof(dir))) { backToArea(b, s); return; }
            // The photo areas' FILES.BBS has one writer, on the runner
            // (1.1.2): this is queued there like the camera's own, and a
            // photo in a handle folder is described in that folder's file.
            if (at == kAreaPhotos || at == kAreaTimed) {
                const bool queued = describePhoto(at, g_pend[slot], answer);
                pageDrop();
                s.term.color(s.tl, queued ? Color::LightGreen : Color::LightRed);
                s.term.text(s.tl, queued ? (answer[0] ? "Described." : "Description cleared.")
                                         : "The board is busy. Try again in a moment.");
                backToArea(b, s);
                return;
            }
            bool ok = setDesc(dir, g_pend[slot], answer);
            pageDrop();
            s.term.color(s.tl, ok ? Color::LightGreen : Color::LightRed);
            s.term.text(s.tl, ok ? (answer[0] ? "Described." : "Description cleared.")
                                 : "Could not write the description file.");
            backToArea(b, s);
            return;
        }
        case AskNum:
        case AskDelNum: {
            if (!nthFile(at, fileNo(answer), name, sizeof(name))) {
                s.term.color(s.tl, Color::LightRed);
                s.term.text(s.tl, "No file with that number. L lists them.");
                backToArea(b, s);
                return;
            }
            askYes(s, what == AskNum ? AskYesDown : AskYesDel, name);
            return;
        }
        // An empty answer is the YMODEM case, which is the whole reason the
        // question says "Enter alone": the sending terminal already knows
        // the filename and there is no reason to make somebody type it.
        case AskUp:      startRecv(b, s, answer, now); break;

        // Numbers, not filenames. A sysop clearing a queue should not be
        // retyping names off their own screen, and "A" doing the lot is the
        // whole reason the queue is worth having.
        case AskApprove:
        case AskReject: {
            bool all = answer[0] == 'a' || answer[0] == 'A';
            if (all) {
                // Each one that goes takes itself out of the folder, so the
                // next is the same number again. One that will not go (its
                // name is taken in the section) is stepped past and said:
                // it used to be tried twenty times and counted as twenty
                // approved (1.3.0). The descriptions go last, in one rewrite.
                Moved   m;
                m.n = 0;
                uint16_t at1 = 1, stuck = 0;
                while (m.n < kMaxPendPerArea && stuck < kMaxPendPerArea &&
                       nthPending(at, at1, name, sizeof(name))) {
                    bool ok = what == AskApprove ? moveIn(s, at, name) == MV_OK
                                                 : doRejectQuiet(b, s, at, name);
                    if (ok) m.h[m.n++] = bbsu::foldHash(name);
                    else    { ++at1; ++stuck; }
                }
                char pd[160], dir[128], msg[80];
                if (pendPath(at, pd, sizeof(pd)) && areaPath(at, dir, sizeof(dir)))
                    descsFollow(pd, what == AskApprove ? dir : nullptr, m);
                snprintf(msg, sizeof(msg), "%u upload%s %s.",
                         static_cast<unsigned>(m.n), m.n == 1 ? "" : "s",
                         what == AskApprove ? "approved" : "rejected");
                s.term.color(s.tl, m.n ? Color::LightGreen : Color::Grey);
                s.term.text(s.tl, m.n || stuck ? msg : "Nothing was waiting.");
                if (stuck) {
                    s.term.nl(s.tl);
                    s.term.color(s.tl, Color::LightRed);
                    snprintf(msg, sizeof(msg), "%u could not be, and still wait.",
                             static_cast<unsigned>(stuck));
                    s.term.text(s.tl, msg);
                }
                backToArea(b, s);
                return;
            }
            if (!nthPending(at, fileNo(answer), name, sizeof(name))) {
                s.term.color(s.tl, Color::LightRed);
                s.term.text(s.tl, "No upload with that number. P lists them.");
                backToArea(b, s);
                return;
            }
            if (arriving(at, name)) {
                s.term.color(s.tl, Color::Yellow);
                s.term.text(s.tl, "That one is still arriving.");
                backToArea(b, s);
                return;
            }
            // Approving says the name it took. Rejecting cannot be undone, so
            // it asks by name first, as erasing does (1.3.0): an upload that
            // landed since P was pressed may have moved the numbers.
            if (what == AskApprove) doApprove(b, s, name);
            else                    askYes(s, AskYesRej, name);
            return;
        }
        default:         backToArea(b, s); break;
        }
        return;
    }

    // The section prompt. Only inside a section: at the section menu a
    // letter is not a file operation, it is a mistyped number.
    if (g_where[slot] == Where::Area) {
        uint8_t at = g_at[slot];
        if (k >= '1' && k <= '9' && mayDown(s, at)) {
            // The digit they pressed starts the number, so one keypress is
            // enough for the first nine files and a second digit still
            // reaches the rest.
            askFor(s, AskNum);
            s.ed.key(k, s.term, s.tl);
            return;
        }
        // A digit is a file here, never another section: where a caller may
        // look and not take, it opened the section of that number (1.3.0).
        if (k >= '0' && k <= '9') {
            s.term.nl(s.tl);
            s.term.color(s.tl, Color::LightRed);
            s.term.text(s.tl, mayDown(s, at) ? "Files are numbered from 1."
                                             : "Not yours to download from here.");
            filesPrompt(s);
            return;
        }
        if ((k == 'u' || k == 'U') && mayUp(s, at))  { askFor(s, AskUp); return; }
        if ((k == 'e' || k == 'E') && mayDel(s, at)) { askFor(s, AskDelNum); return; }
        if ((k == 'a' || k == 'A') && mayDel(s, at)) { askFor(s, AskApprove); return; }
        if ((k == 'r' || k == 'R') && mayDel(s, at)) { askFor(s, AskReject); return; }
        if ((k == 'd' || k == 'D') && mayWrite(s, at)) {
            askFor(s, AskDescNum); return;
        }
        if ((k == 'p' || k == 'P') && mayDel(s, at)) {
            s.term.cls(s.tl);
            listPending(b, s, at);
            filesPrompt(s);
            return;
        }
        if (k == '?') {
            s.term.cls(s.tl);
            filesHelp(b, s, at);
            filesPrompt(s);
            return;
        }
    }

    if (k == 'q' || k == 'Q' || k == KEY_ESC || k == KEY_BREAK) {
        if (g_where[slot] == Where::Area) { showMenu(b, s); return; }   // back one level
        leave(b, s);
        return;
    }
    if (k == 'l' || k == 'L') {
        if (g_where[slot] == Where::Area) { listArea(b, s, g_at[slot]); return; }
        showMenu(b, s);
        return;
    }
    // # asks for a section number and takes it on Enter, which is the one
    // way past 10 without a cursor: 1 opens section 1 the moment it is
    // pressed, so 11 cannot be typed as two keys (1.1.0).
    if (k == '#' && g_where[slot] == Where::Menu) {
        askFor(s, AskArea);
        return;
    }
    if (k == '?' && g_where[slot] == Where::Menu) {
        s.term.cls(s.tl);
        b.rowTitle(s, "File sections");
        b.rowText(s, Color::White, "1 2 3    a number opens that section");
        if (pastTen(s)) {
            b.rowText(s, Color::White, "12       past 10: digits, then Enter");
            b.rowText(s, Color::White, "#        the same, asked first");
        }
        if (canPoint(s))
            b.rowText(s, Color::White, "cursors  move the bar, Enter opens");
        b.rowText(s, Color::White, "?        this");
        b.rowText(s, Color::White, "Q  ESC   leave the file areas");
        b.rowRule(s);
        showMenu(b, s, Draw::Keep);
        return;
    }
    // Cursor keys move the bar. Only on the menu: inside an area the list
    // pager owns the screen and moving a highlight that is not drawn would
    // just eat the key.
    if (g_where[slot] == Where::Menu && canPoint(s) &&
        (k == KEY_UP || k == KEY_DOWN || k == KEY_LEFT || k == KEY_RIGHT)) {
        uint8_t visible[kMaxAreas];
        uint8_t perRow = 1;
        uint8_t n = visibleAreas(s, visible, &perRow, nullptr);
        if (!n) return;
        int sel = g_sel[slot];
        // Left and right walk the whole menu rather than stopping at the end
        // of a row, so a caller who never works out that it is a grid can
        // still reach every area with one key.
        if (k == KEY_LEFT)  sel -= 1;
        if (k == KEY_RIGHT) sel += 1;
        if (k == KEY_UP)    sel -= perRow;
        if (k == KEY_DOWN)  sel += perRow;
        if (sel < 0)   sel = 0;
        if (sel >= n)  sel = n - 1;
        g_sel[slot] = static_cast<uint8_t>(sel);
        showMenu(b, s, Draw::Again);      // over the menu, not over the banner
        return;
    }
    if (k >= '0' && k <= '9') {
        // One keypress per area, and '0' means ten: the two built-in areas
        // sit at 9 and 10, so without that the Logs area would be reachable
        // by cursor but not by number, and plain ASCII has no cursor. A
        // digit that could begin a longer number this caller can open (1,
        // with Photos at 12) starts that number instead, and Enter takes it
        // (startsMore, 1.2.1). Only at the menu: inside an area a digit is a
        // file number, handled above.
        if (k != '0' && g_where[slot] == Where::Menu &&
            startsMore(s, static_cast<uint8_t>(k - '0'))) {
            askFor(s, AskArea);
            s.ed.key(k, s.term, s.tl);
            return;
        }
        uint8_t want = k == '0' ? 10 : static_cast<uint8_t>(k - '0');
        if (want >= 1 && want <= g_areas && g_area[want - 1].path[0] &&
            mayRead(s, static_cast<uint8_t>(want - 1))) {
            s.term.ch(s.tl, static_cast<char>(k));
            listArea(b, s, static_cast<uint8_t>(want - 1));
            return;
        }
        // Same answer for a number that is not an area and for one the
        // caller may not read, so pressing digits cannot be used to find out
        // which numbers are hiding something. Saying nothing at all would
        // leak just as little and leave the caller wondering if the board
        // heard them.
        s.term.nl(s.tl);
        s.term.color(s.tl, Color::LightRed);
        s.term.text(s.tl, "No area by that number.");
        filesPrompt(s);
        return;
    }
    if (k == KEY_ENTER) {
        if (g_where[slot] == Where::Menu && canPoint(s)) {
            uint8_t visible[kMaxAreas];
            uint8_t n = visibleAreas(s, visible, nullptr, nullptr);
            if (n) { listArea(b, s, visible[g_sel[slot]]); return; }
        }
        filesPrompt(s);
        return;
    }
}


// ===========================================================================
// Transfers.
//
// One at a time, board-wide. That is the engine's own documented design and
// it is the right one here: XMODEM is stop-and-wait, so a transfer spends
// almost all of its time waiting for the far end, and a second engine would
// cost 1.1 KB of static RAM to overlap two things that are each mostly idle.
// A caller asking while somebody else is transferring is told to wait rather
// than queued, because a queue on a board with ten lines is a way of making
// somebody sit and watch nothing happen.
//
// Nothing here blocks. The engine is fed from onBytes as the far end
// answers, drained into the caller's timeline, and nudged from tick() for
// timeouts and the receiver's start polling. A transfer therefore advances
// one block per round trip, which is XMODEM behaving correctly rather than
// the integration being slow.
// ===========================================================================
struct Xfer {
    // Who holds it is claims::Res::Transfer, keyed by node. This pointer is
    // the data path only: the engine has to push bytes into a specific
    // session's timeline. It is never the test for "is a transfer running",
    // because a Session* from a static pool is exactly the thing that goes
    // stale, and a stale one here had the board pushing a file at whoever
    // dialled in next.
    Session* s      = nullptr;
    FILE*    fp     = nullptr;
    bool     sending = false;
    uint8_t  area   = 0xFF;
    uint32_t started = 0;
    bool     ymodem = false;       // block 0 carried the name and the size
    bool     made   = false;       // receiving: this transfer created .pending/<name>
    bool     lost   = false;       // sending: the card stopped giving the file (1.3.0)
    uint32_t written = 0;          // receiving: bytes accepted, for the cap
    uint32_t movedAt = 0;          // when a byte last went either way (1.3.0)
    char     name[kDescMax + 1] = {};
    uint16_t lastFree = 0xFFFF;    // the caller's output room then
};

Xfer            g_x;
xmodem::Engine  g_eng;

// Why the board said no, in words, for after the line comes out of binary.
//
// A YMODEM receiver that refuses a file can only say so with a CAN, and the
// far end renders that as "Canceled remotely" with no reason at all. That is
// exactly what a sysop retrying an upload sees when an earlier attempt left
// a file of the same name waiting: the board knows precisely what is wrong
// and had no way to say it. Kept here and printed once the terminal can read
// text again.
char g_why[96] = {};

// How many uploads are waiting on staff, board-wide. Counted at start and on
// mount, then kept by hand as uploads arrive and are dealt with, so telling a
// staff member at login costs no reads at all. Same reasoning as chat's "you
// have mail". A card edited on a laptop goes stale until the next start,
// which is the accepted trade for a login that does not touch the card.
uint16_t g_pending = 0;

#ifdef BBS_HAS_LCD
}   // namespace

// The board's display shows an upload glyph while this is above 0
// (panel_feed.h). The same figure staff are told at login, so no read.
uint16_t files::pendingCount() { return g_pending; }

namespace {
#endif

// pendPath: an area's staging folder, or false when there is no card.
bool pendPath(uint8_t i, char* out, size_t n) {
    char dir[128];
    if (!areaPath(i, dir, sizeof(dir))) return false;
    snprintf(out, n, "%s/%s", dir, kPendDir);
    return true;
}

// arriving: this name in an area's staging folder is the upload coming in at
// this moment, not one waiting for staff (1.3.0). A for all, typed while a
// caller was sending, moved a file still being written. P numbers it and says
// so; A and R leave it alone.
bool arriving(uint8_t area, const char* name) {
    return g_x.s && !g_x.sending && g_x.made && g_x.area == area && ieq(name, g_x.name);
}

// countPending: how many real files are staged in one area. The list file is
// not one of them.
uint16_t countPending(uint8_t i) {
    char pd[160];
    if (!pendPath(i, pd, sizeof(pd))) return 0;
    DIR* d = disk::dir(pd);
    if (!d) return 0;
    uint16_t n = 0;
    struct dirent* e;
    while ((e = readdir(d)) != nullptr) {
        if (notUpload(e->d_name)) continue;
        ++n;
    }
    closedir(d);
    return n;
}

void recountPending() {
    g_pending = 0;
    for (uint8_t i = 0; i < g_areas; ++i)                // Backups and Skins have nothing to approve
        if (g_area[i].path[0] && !direct(i)) g_pending = static_cast<uint16_t>(g_pending + countPending(i));
}

// The engine asks for file data through this and never learns what a file
// is. A short read is taken as end of file, so this must return max until
// the file really ends.
uint16_t xferRead(void* ctx, uint8_t* dst, uint16_t max) {
    Xfer* x = static_cast<Xfer*>(ctx);
    if (!x->fp) return 0;
    size_t got = fread(dst, 1, max, x->fp);
    // A card pulled or failing reads as the end of the file to the engine,
    // which would finish the transfer and call half a file complete (1.3.0).
    // xferDrive cancels it.
    if (got < max && ferror(x->fp)) x->lost = true;
    return static_cast<uint16_t>(got);
}

// The engine hands a received block here. Returning false aborts the
// transfer with SinkFailed, which is how the size cap and a full card are
// both reported: the caller is told the upload failed rather than being left
// to discover a truncated file later.
bool xferWrite(void* ctx, const uint8_t* src, uint16_t len) {
    Xfer* x = static_cast<Xfer*>(ctx);
#ifdef BBS_XFER_DIAG
    plat::log("xfer: block accepted, %u bytes", static_cast<unsigned>(len));
#endif
    if (!x->fp) return false;
    if (x->written + len > capFor(x->area)) {
        plat::log("files: upload %s refused, over the size cap", x->name);
        return false;
    }
    if (fwrite(src, 1, len, x->fp) != len) return false;
    x->written += len;
    return true;
}

// xferOpen: YMODEM block 0 has named a file. This is the first moment the
// board learns what is being sent, and the name came off the wire from a
// caller, so it is checked exactly as hard as one typed at a prompt.
//
// Returning false aborts the transfer with SinkFailed, which is the right
// answer for every refusal here: the caller is told the upload failed rather
// than discovering later that the board quietly renamed or dropped it.
bool xferOpen(void* ctx, const char* name, uint32_t size) {
    Xfer* x = static_cast<Xfer*>(ctx);
#ifdef BBS_XFER_DIAG
    plat::log("xfer: block 0 named [%s] size %lu", name,
              static_cast<unsigned long>(size));
#endif
    char dir[128], pd[160], full[224];
    struct stat st;

    // The catalogue is the area's, not a caller's to overwrite, and a name
    // FAT will not take is said rather than failed on.
    if (const char* why = notForCard(name)) {
        snprintf(g_why, sizeof(g_why), "%s", why);
        plat::log("files: upload refused, a name from block 0 the card cannot have");
        return false;
    }
    // Backups takes what RESTORE SD will list and restore: a .zip, 27
    // characters at most, no bigger than the importer reads (1.1.0). Said
    // now rather than found out at RESTORE SD, after the whole transfer.
    if (x->area == kAreaBackups && !cardbak::listable(name)) {
        snprintf(g_why, sizeof(g_why), "Backups takes a .zip, 27 characters at most.");
        return false;
    }
    // Skins takes a skin's pair, and only that (1.2.0).
    if (x->area == kAreaSkins && !skinFile(name)) {
        snprintf(g_why, sizeof(g_why), "Skins takes <name>.txt and <name>.jpg, name 1-24 of A-Z 0-9 _ -.");
        return false;
    }
    uint32_t cap = x->area == kAreaBackups ? static_cast<uint32_t>(BBS_ZIP_MAX_BYTES) : kMaxUploadBytes;
    if (size > cap) {
        if (x->area == kAreaBackups)                     // RS-toobig's words
            snprintf(g_why, sizeof(g_why), "Too big: %lu KB. The limit is %u KB.",
                     static_cast<unsigned long>((size + 1023) / 1024),
                     static_cast<unsigned>(BBS_ZIP_MAX_BYTES / 1024));
        else
            snprintf(g_why, sizeof(g_why), "%lu bytes is over the %lu byte limit",
                     static_cast<unsigned long>(size),
                     static_cast<unsigned long>(kMaxUploadBytes));
        plat::log("files: upload %s refused, block 0 says %lu bytes",
                  name, static_cast<unsigned long>(size));
        return false;
    }
    if (!areaPath(x->area, dir, sizeof(dir))) return false;
    snprintf(full, sizeof(full), "%s/%.48s", dir, name);
    // A skin sent again replaces the one there: that is how a sysop
    // corrects one. Everywhere else a name already taken is refused.
    if (x->area != kAreaSkins && stat(full, &st) == 0) {
        snprintf(g_why, sizeof(g_why), "%.40s is already in this section", name);
        if (strlen(g_why) > Bbs::instance().rowWidth(*x->s))
            snprintf(g_why, sizeof(g_why), "Already here: %.25s", name);
        return false;
    }

    if (!pendPath(x->area, pd, sizeof(pd))) return false;
    mkdir(pd, 0755);
    snprintf(full, sizeof(full), "%s/%.48s", pd, name);
    if (stat(full, &st) == 0) {
        // The one a sysop hits constantly while testing: an earlier attempt
        // that failed still left its name in the staging folder.
        snprintf(g_why, sizeof(g_why),
                 "%.36s is already waiting for approval.", name);
        if (strlen(g_why) > Bbs::instance().rowWidth(*x->s))
            snprintf(g_why, sizeof(g_why), "Already waiting: %.22s", name);
        return false;
    }

    x->fp = disk::open(full, "wb");
    if (!x->fp) {
        snprintf(g_why, sizeof(g_why), "the card would not take that file");
        return false;
    }
    x->made = true;
    snprintf(x->name, sizeof(x->name), "%.48s", name);
    return true;
}

// placeBackup: an upload into Backups goes live the moment it is whole, out
// of the staging folder and into the area, with no approval (1.1.0). Only
// the sysop can upload there, and making the sysop approve their own backup
// is ceremony. It still lands in staging first, so a transfer that breaks
// off never leaves half a zip where RESTORE SD would list it.
bool placeBackup(uint8_t area, const char* name) {
    char dir[128], pd[160], from[224], to[224];
    if (!areaPath(area, dir, sizeof(dir)) || !pendPath(area, pd, sizeof(pd))) return false;
    snprintf(from, sizeof(from), "%s/%.48s", pd, name);
    snprintf(to,   sizeof(to),   "%s/%.48s", dir, name);
    if (rename(from, to) == 0) return true;
    // A skin's file replacing the one there (1.2.0): FatFs will not rename
    // over a file, so the old one goes first, with the new one whole in
    // staging; a failure after that leaves it there for P and A.
    if (area != kAreaSkins) return false;
    struct stat st;
    if (stat(to, &st) != 0) return false;
    remove(to);
    return rename(from, to) == 0;
}

// dropPartial: an upload that did not finish takes its half file out of
// staging with it. Backups and Skins did from the start (1.1.0); everywhere
// else it was left for staff to look at, where nothing told it apart from a
// whole one: P listed it, A put half a file in the section, and until then
// the caller's own second try was refused as already waiting (1.3.0).
void dropPartial(const Xfer& x) {
    if (x.sending || !x.made) return;
    char pd[160], full[224];
    if (!pendPath(x.area, pd, sizeof(pd))) return;
    snprintf(full, sizeof(full), "%s/%.48s", pd, x.name);
    remove(full);
}

// landUpload: a whole upload, closed and in staging, goes where it belongs.
// Backups and Skins: into the area at once (1.1.0), or false when it would not
// move. Anywhere else it is recorded next to the file it describes, so a
// sysop with the card in a laptop can see who sent what without the board
// running. Appended rather than rewritten: an append cannot lose the lines
// already there if the power goes. One path for a transfer that finished and
// for a caller who hung up once the file was across (1.3.0).
bool landUpload(Session& s) {
    if (direct(g_x.area)) {
        if (!placeBackup(g_x.area, g_x.name)) return false;
        plat::log("files: %s put %s in %s", s.user, g_x.name,
                  g_x.area == kAreaSkins ? "Skins" : "Backups");
#ifdef BBS_HAS_LCD
        if (g_x.area == kAreaSkins) skin::uploaded(g_x.name);
#endif
        return true;
    }
    char pd[160], lf[192];
    if (pendPath(g_x.area, pd, sizeof(pd))) {
        snprintf(lf, sizeof(lf), "%s/%s", pd, kPendList);
        FILE* f = disk::open(lf, "a");
        if (f) {
            fprintf(f, "%s\t%s\t%lu\t%lu\n", g_x.name, s.user,
                    static_cast<unsigned long>(time(nullptr)),
                    static_cast<unsigned long>(g_x.written));
            fclose(f);
        }
    }
    ++g_pending;
    return true;
}

// xferPump: move whatever the engine has ready into the caller's timeline.
//
// Sized against the room actually left, and halved, because Term::raw
// doubles every 0xFF for telnet: 1 KB of 0xFF becomes 2 KB on the wire, and
// a timeline put() is all-or-nothing, so asking for more than will fit
// silently drops the block and stalls the transfer with no error anywhere.
void xferPump(Session& s, uint32_t now) {
    uint8_t buf[256];
    for (;;) {
        size_t room = s.tl.freeBytes();
        if (room < 64) return;                       // let the socket drain
        size_t want = (room - 32) / 2;               // worst case IAC doubling
        if (want > sizeof(buf)) want = sizeof(buf);
        size_t n = g_eng.pull(buf, want, now);
        if (!n) return;
        s.term.raw(s.tl, buf, n);
    }
}

// xferEnd: close the file, put the terminal back, tell the caller, and hand
// the session to whoever should have it next.
void xferEnd(Bbs& b, Session& s) {
    char buf[160];
    // Whole is what the engine says and what the card says (1.3.0). The last
    // of an upload is still in the C library's buffer when the far end has
    // its last ACK, so a full or pulled card is only heard of at the close,
    // and the caller was told "complete" over a file missing its end. And a
    // YMODEM sender with nothing to send finishes without naming a file.
    bool whole = g_eng.done() && !g_x.lost;
    if (g_x.fp) {
        const bool err = ferror(g_x.fp) != 0;
        if ((fclose(g_x.fp) != 0 || err) && !g_x.sending) {
            if (whole) snprintf(g_why, sizeof(g_why), "the card did not take all of it");
            whole = false;
        }
        g_x.fp = nullptr;
    }
    if (whole && !g_x.sending && !g_x.made) {
        whole = false;
        snprintf(g_why, sizeof(g_why), "no file was sent");
    }

    b.setRawInput(s, false);
    s.tn.setBinary(s.tl, false);
    s.term.reset(s.tl);
    s.term.nl(s.tl);

    if (whole) {
        unsigned kb = static_cast<unsigned>((g_eng.bytes() + 512) / 1024);
        snprintf(buf, sizeof(buf), "%s complete: %s, %u KB in %u blocks, %s%s",
                 g_x.sending ? "Download" : "Upload", g_x.name, kb,
                 static_cast<unsigned>(g_eng.blocks()),
                 g_x.ymodem ? "YMODEM" : "XMODEM",
                 g_eng.crcMode() ? ", CRC" : ", checksum");
        s.term.color(s.tl, Color::LightGreen);
    } else {
        snprintf(buf, sizeof(buf), "%s failed: %s",
                 g_x.sending ? "Download" : "Upload",
                 g_x.lost ? (b.rowWidth(s) >= 44 ? "the card stopped reading it" : "the card stopped")
                          : g_eng.done() ? "nothing was stored" : g_eng.errorText());
        s.term.color(s.tl, Color::LightRed);
        if (g_why[0]) {
            s.term.text(s.tl, buf);
            s.term.nl(s.tl);
            snprintf(buf, sizeof(buf), "%s", g_why);
        }
    }
    s.term.text(s.tl, buf);
    s.term.nl(s.tl);

    plat::log("files: %s %s %s, %lu bytes, %u errors",
              g_x.sending ? "sent" : "received", g_x.name,
              whole ? "ok" : "failed",
              static_cast<unsigned long>(g_eng.bytes()),
              static_cast<unsigned>(g_eng.errors()));

    // Backups and Skins: in the area at once (1.1.0). The half file gone.
    bool direct = !g_x.sending && ::direct(g_x.area);
    if (direct && whole) {
        if (landUpload(s)) {
            const bool sk = g_x.area == kAreaSkins;
            s.term.color(s.tl, Color::LightGreen);
            snprintf(buf, sizeof(buf), "In %s: %.27s", sk ? "Skins" : "Backups", g_x.name);
            s.term.text(s.tl, buf);
            s.term.nl(s.tl);
            s.term.color(s.tl, Color::Grey);
            s.term.text(s.tl, sk ? "CONFIG panel offers it once its .txt and .jpg are both in." : "RESTORE SD lists it.");
        } else {
            // Still whole in staging, where P lists it and A puts it in.
            s.term.color(s.tl, Color::LightRed);
            s.term.text(s.tl, "Not moved in. P lists it, A adds it.");
        }
        s.term.nl(s.tl);
    } else if (!whole) {
        dropPartial(g_x);
    }

    bool    upOk   = !direct && !g_x.sending && whole && g_x.area != 0xFF;
    if (upOk) landUpload(s);
    uint8_t upArea = g_x.area;
    char    upName[kDescMax + 1];
    snprintf(upName, sizeof(upName), "%s", g_x.name);

    g_eng.reset();
    if (g_x.s) claims::release(claims::Res::Transfer, g_x.s->id);
    g_x = Xfer();
    g_why[0] = 0;

    // A file with no description is a filename in a list, which tells the
    // next caller nothing. Ask while the person who chose it is still here:
    // asking later means asking somebody who has moved on, and a sysop
    // writing descriptions for other people's uploads is how a file area
    // stops being maintained.
    if (upOk) {
        uint8_t slot = slotOf(s);
        snprintf(g_pend[slot], sizeof(g_pend[0]), "%s", upName);
        g_pendArea[slot] = upArea;
        askFor(s, AskUpDesc);
        return;
    }

    // Back exactly where they were, which for a transfer means the area
    // they were standing in rather than the menu above it. Somebody who
    // just fetched one file usually wants the next one, and sending them up
    // a level to walk back down is the kind of small rudeness that makes a
    // board feel unfinished.
    switch (g_where[slotOf(s)]) {
    case Where::Area: filesPrompt(s); break;
    case Where::Menu: showMenu(b, s); break;
    default:          b.prompt(s);    break;
    }
}

// xferDrive: one pass of feed, tick and pull. Both entry points share it so
// there is one order of operations rather than two that can drift.
//
// With BBS_XFER_DIAG defined it also narrates, because two rounds of
// reasoning from screenshots got the wrong answer and each one cost a flash.
// A terminal window shows what the far end thinks happened; this shows what
// the board actually received and what the engine made of it.
constexpr uint32_t kStuckMs = 600000;
void xferDrive(Session& s, const uint8_t* in, size_t n, uint32_t now) {
#ifdef BBS_XFER_DIAG
    static uint32_t fed = 0;
    if (in && n) {
        fed += n;
        char hex[64] = {};
        size_t show = n < 12 ? n : 12;
        for (size_t i = 0; i < show; ++i)
            snprintf(hex + i * 3, sizeof(hex) - i * 3, "%02X ", in[i]);
        plat::log("xfer: in %u (total %lu) [%s] st=%d err=%d blk=%lu",
                  static_cast<unsigned>(n), static_cast<unsigned long>(fed), hex,
                  static_cast<int>(g_eng.status()), static_cast<int>(g_eng.error()),
                  static_cast<unsigned long>(g_eng.blocks()));
    }
#endif
    if (in && n) g_eng.feed(in, n, now);
    g_eng.tick(now);
    if (g_x.lost && g_eng.running()) g_eng.cancel();     // tells the far end, too
    size_t before = s.tl.freeBytes();
    xferPump(s, now);
#ifdef BBS_XFER_DIAG
    if (before != s.tl.freeBytes())
        plat::log("xfer: out %u bytes, st=%d err=%d errs=%u",
                  static_cast<unsigned>(before - s.tl.freeBytes()),
                  static_cast<int>(g_eng.status()), static_cast<int>(g_eng.error()),
                  static_cast<unsigned>(g_eng.errors()));
#else
    (void)before;
#endif
    if (!g_eng.running() && !g_eng.pending()) {
        xferEnd(Bbs::instance(), s);
        return;
    }
    // A line that takes nothing leaves the engine waiting to send, with no
    // clock of its own running, and one transfer is all the board has: nobody
    // else could move a file and the card could not be unmounted (1.3.0). Ten
    // minutes with not a byte either way ends it, which no paused terminal
    // sits through by accident.
    const uint16_t room = static_cast<uint16_t>(s.tl.freeBytes());
    if (n || room != g_x.lastFree) {
        g_x.lastFree = room;
        g_x.movedAt  = now;
    } else if (plat::since(now, g_x.movedAt) >= kStuckMs) {
        plat::log("files: %s: nothing moved for ten minutes, given up", g_x.name);
        snprintf(g_why, sizeof(g_why), "nothing moved for ten minutes");
        if (g_eng.running()) g_eng.cancel();
        xferPump(s, now);
        xferEnd(Bbs::instance(), s);
    }
}

void onBytes(Session& s, const uint8_t* in, size_t n, uint32_t now) {
    if (g_x.s != &s) return;            // not this caller's transfer
    xferDrive(s, in, n, now);
}

// tick: timeouts and retries only. The transfer is driven by the far end
// answering, so this is what notices when it stops answering.
void editTick();                         // the photos' descriptions (below)

void tick(uint32_t now) {
    pageRelease();                       // the listing's page, once nobody lists (1.1.2)
    editTick();
    if (!g_x.s) return;
    xferDrive(*g_x.s, nullptr, 0, now);
}

// A caller dropping mid-transfer takes the engine with them. Sessions come
// from a static pool, so a stale pointer here would be handed to whoever
// dialled in next and the board would push a file at them.
// Staff are told once, at login, and only if there is something to tell.
// Costs no reads: g_pending is kept as uploads come and go.
void onLogin(Session& s) {
    if (!g_pending) return;
    if (!plugins::mayUse(s, PlugLevel::Staff)) return;
    char buf[80];
    // UPLOADS was a command until 0.17.7; P in the section lists them now.
    snprintf(buf, sizeof(buf), s.term.cols() >= 60
                 ? "%u upload%s awaiting approval. FILES, then P in a section lists them."
                 : "%u upload%s to approve. FILES, then P.",
             static_cast<unsigned>(g_pending), g_pending == 1 ? "" : "s");
    s.term.nl(s.tl);
    s.term.color(s.tl, Color::Yellow);
    s.term.text(s.tl, buf);
    s.term.nl(s.tl);
    s.term.reset(s.tl);
}

// xferWhole: the upload under way is across, with only the goodbye left.
bool xferWhole() { return !g_x.sending && g_x.made && g_eng.fileWhole(); }

// whole: from xferWhole. A file the board has ACKed the end of is an upload
// like any other, whatever became of the caller: the far end said it was
// sent. It was deleted with the half ones (1.3.0).
void xferDropped(Session& s, bool whole) {
    if (g_x.s != &s) return;
    if (g_x.fp) {
        if (ferror(g_x.fp)) whole = false;
        if (fclose(g_x.fp) != 0) whole = false;
        g_x.fp = nullptr;
    }
    const uint8_t area = g_x.area;
    char name[kDescMax + 1];
    snprintf(name, sizeof(name), "%.48s", g_x.name);
    if (whole) landUpload(s);
    else       dropPartial(g_x);
    g_eng.reset();
    if (g_x.s) claims::release(claims::Res::Transfer, g_x.s->id);
    g_x = Xfer();
    g_why[0] = 0;
    plat::log("files: transfer dropped, node %u left%s", static_cast<unsigned>(s.id),
              whole ? ", the file kept" : "");
    // Somebody who approves uploads does not queue behind themselves.
    if (whole && !direct(area) && mayDel(s, area)) moveIn(s, area, name);
}

// xferStop: the plugin is stopping with a transfer running (stop, above).
void xferStop() {
    if (!g_x.s) return;
    Session& s = *g_x.s;
    // Before the cancel, which makes a finished XMODEM a failed one. The far
    // end is told while the line is still binary: left alone it went on
    // sending its file at the main prompt.
    const bool whole = xferWhole();
    if (g_eng.running()) g_eng.cancel();
    xferPump(s, plat::millis());
    Bbs::instance().setRawInput(s, false);
    s.tn.setBinary(s.tl, false);
    xferDropped(s, whole);
}

// startSend: the download. Everything that can be refused is refused before
// the terminal is put into binary mode, because a refusal that arrives after
// the switch is a refusal the caller's terminal cannot read.
//
// name is one picked off a list, or a photo's from the camera, and it is the
// whole of it: a space is part of a name, not the end of it (1.3.0).
void startSend(Bbs& b, Session& s, const char* name, bool xmo, uint32_t now) {
    char buf[224];
    uint8_t at = g_at[slotOf(s)];
    char dir[128];

    // No file transfers over packet radio (1.3.0): a protocol built for a
    // wire, on a channel shared at 1200 baud, is the channel's whole hour.
    if (s.term.radio()) {
        s.term.text(s.tl, "No file transfers over radio.");
        backToArea(b, s);
        return;
    }

    if (at == 0xFF || !areaPath(at, dir, sizeof(dir))) {
        s.term.color(s.tl, Color::Grey);
        s.term.text(s.tl, "Open an area first with FILES n.");
        backToArea(b, s);
        return;
    }
    if (!mayDown(s, at)) {
        s.term.color(s.tl, Color::LightRed);
        s.term.text(s.tl, "This area is not yours to download from.");
        backToArea(b, s);
        return;
    }
    if (claims::held(claims::Res::Transfer)) {
        s.term.color(s.tl, Color::Grey);
        s.term.text(s.tl, "Somebody is transferring right now. Try in a moment.");
        backToArea(b, s);
        return;
    }

    if (!pickedName(at, name)) {
        s.term.color(s.tl, Color::LightRed);
        s.term.text(s.tl, "No such file in this area.");
        backToArea(b, s);
        return;
    }

    // YMODEM is the default because it is the one that does not damage the
    // file: XMODEM has no length field, so it pads the last block with 0x1A
    // and the caller receives a file up to 1023 bytes longer than the one on
    // the card. Anyone whose terminal only speaks XMODEM answers X.
    const bool useY = !xmo;

    snprintf(buf, sizeof(buf), "%s/%.48s", dir, name);
    FILE* fp = disk::open(buf, "rb");
    if (!fp) {
        s.term.color(s.tl, Color::LightRed);
        s.term.text(s.tl, "No such file in this area.");
        backToArea(b, s);
        return;
    }
    struct stat sst;
    uint32_t fsize = 0;
    if (stat(buf, &sst) == 0) fsize = static_cast<uint32_t>(sst.st_size);

    if (!b.own(s, g_index)) { fclose(fp); backToArea(b, s); return; }
    b.setDoing(s, "DOWNLOAD");

    g_x.s       = &s;
    claims::take(claims::Res::Transfer, s.id);
    g_x.fp      = fp;
    g_x.sending = true;
    g_x.ymodem  = useY;
    g_x.area    = at;
    g_x.started = now;
    snprintf(g_x.name, sizeof(g_x.name), "%.48s", name);

    // Told before the line goes binary, because after this the caller's
    // terminal is a transfer and nothing readable reaches it again until
    // the transfer ends.
    s.term.color(s.tl, Color::Cyan);
    snprintf(buf, sizeof(buf), "Sending %.48s. Start your %s receive now.",
             name, useY ? "YMODEM" : "XMODEM");
    s.term.text(s.tl, buf);
    s.term.nl(s.tl);
    if (useY) {
        s.term.color(s.tl, Color::Grey);
        s.term.text(s.tl, "XMODEM only? Answer X when it asks.");
        s.term.nl(s.tl);
    }
    s.term.reset(s.tl);

    s.tn.setBinary(s.tl, true);  // and the far end stops padding CRs
    b.setRawInput(s, true);      // and 0x1B is data, not an escape
    // YMODEM names the file; a Photos name with its handle folder goes out
    // as the photo's own name, since a receiver may not take a folder.
    const char* wire = strrchr(name, '/') ? strrchr(name, '/') + 1 : name;
    if (useY) g_eng.beginSendY(xferRead, &g_x, wire, fsize, now, true);
    else      g_eng.beginSend(xferRead, &g_x, now, true);
}

// startRecv: the upload. It lands in the area's staging folder and is not in
// the area at all until staff move it, so nothing else on the board has to
// know it exists.
void startRecv(Bbs& b, Session& s, const char* arg, uint32_t now) {
    char buf[224];        // holds "<pending dir 160>/<name 48>" with room over
    uint8_t at = g_at[slotOf(s)];
    char dir[128];

    // No file transfers over packet radio (1.3.0): a protocol built for a
    // wire, on a channel shared at 1200 baud, is the channel's whole hour.
    if (s.term.radio()) {
        s.term.text(s.tl, "No file transfers over radio.");
        backToArea(b, s);
        return;
    }

    if (at == 0xFF || !areaPath(at, dir, sizeof(dir))) {
        s.term.color(s.tl, Color::Grey);
        s.term.text(s.tl, "Open an area first with FILES n.");
        backToArea(b, s);
        return;
    }
    if (!mayUp(s, at)) {
        s.term.color(s.tl, Color::LightRed);
        s.term.text(s.tl, "This area is not yours to upload to.");
        backToArea(b, s);
        return;
    }
    if (claims::held(claims::Res::Transfer)) {
        s.term.color(s.tl, Color::Grey);
        s.term.text(s.tl, "Somebody is transferring right now. Try in a moment.");
        backToArea(b, s);
        return;
    }
    if (!direct(at) && countPending(at) >= kMaxPendPerArea) {
        s.term.color(s.tl, Color::LightRed);
        s.term.text(s.tl, "This area has all the uploads it can hold until staff clear some.");
        backToArea(b, s);
        return;
    }

    // No name means YMODEM: block 0 carries it, so the caller does not have
    // to type what their own terminal already knows. A name means the
    // caller's terminal only speaks XMODEM, which has no filename on the
    // wire and therefore needs one here.
    //
    // A name that was typed and will not do is refused, not taken for no name
    // at all (1.3.0): the board then sat waiting for YMODEM from a terminal
    // sending XMODEM. And it is the whole answer: "my game.prg" arrived as my.
    char name[kDescMax + 1] = {};
    while (*arg == ' ') ++arg;
    snprintf(name, sizeof(name), "%.*s", static_cast<int>(kDescMax), arg);
    for (size_t e = strlen(name); e && name[e - 1] == ' '; --e) name[e - 1] = '\0';
    const bool useY = !name[0];
    // Backups and Skins: straight in, no approval, and only what each takes.
    const bool backups = direct(at);
    const char* after  = at == kAreaSkins ? "It goes straight in. Send the skin's .txt and .jpg."
                       : backups ? "It goes straight in. RESTORE SD lists it."
                                 : "It waits for staff approval before anyone else sees it.";

    if (useY) {
        if (!b.own(s, g_index)) { backToArea(b, s); return; }
        b.setDoing(s, "UPLOAD");
        g_x.s       = &s;
        claims::take(claims::Res::Transfer, s.id);
        g_x.fp      = nullptr;            // xferOpen opens it when block 0 lands
        g_x.sending = false;
        g_x.ymodem  = true;
        g_x.made    = false;
        g_x.area    = at;
        g_x.started = now;
        g_x.written = 0;
        snprintf(g_x.name, sizeof(g_x.name), "%s", "(unnamed)");

        s.term.color(s.tl, Color::Cyan);
        s.term.text(s.tl, "Ready. Start your YMODEM send now.");
        s.term.nl(s.tl);
        s.term.color(s.tl, Color::Grey);
        s.term.text(s.tl, after);
        s.term.nl(s.tl);
        s.term.reset(s.tl);

        s.tn.setBinary(s.tl, true);
        b.setRawInput(s, true);
        g_eng.beginRecvY(xferOpen, xferWrite, &g_x, now);
        return;
    }
    // Never let an upload be named as the catalogue: approving it would
    // overwrite every description in the area.
    if (const char* why = notForCard(name)) {
        s.term.color(s.tl, Color::LightRed);
        snprintf(buf, sizeof(buf), "No, %s.", why);
        s.term.text(s.tl, buf);
        backToArea(b, s);
        return;
    }
    if (at == kAreaBackups && !cardbak::listable(name)) {
        s.term.color(s.tl, Color::LightRed);
        s.term.text(s.tl, "Backups takes a .zip, 27 characters at most.");
        backToArea(b, s);
        return;
    }
    if (at == kAreaSkins && !skinFile(name)) {
        s.term.color(s.tl, Color::LightRed);
        s.term.text(s.tl, "Skins takes <name>.txt and <name>.jpg, name 1-24 of A-Z 0-9 _ -.");
        backToArea(b, s);
        return;
    }

    struct stat st;
    snprintf(buf, sizeof(buf), "%s/%s", dir, name);
    if (at != kAreaSkins && stat(buf, &st) == 0) {      // a skin sent again replaces its file
        s.term.color(s.tl, Color::LightRed);
        s.term.text(s.tl, "There is already a file by that name here.");
        backToArea(b, s);
        return;
    }

    char pd[160];
    if (!pendPath(at, pd, sizeof(pd))) { backToArea(b, s); return; }
    mkdir(pd, 0755);                                   // first upload makes it

    snprintf(buf, sizeof(buf), "%s/%.48s", pd, name);
    if (stat(buf, &st) == 0) {
        s.term.color(s.tl, Color::LightRed);
        s.term.text(s.tl, fitText(s, "One by that name is already waiting for approval.",
                                  "That name is already waiting."));
        backToArea(b, s);
        return;
    }
    FILE* fp = disk::open(buf, "wb");
    if (!fp) {
        s.term.color(s.tl, Color::LightRed);
        s.term.text(s.tl, "Could not open that name on the card.");
        backToArea(b, s);
        return;
    }

    if (!b.own(s, g_index)) { fclose(fp); remove(buf); backToArea(b, s); return; }
    b.setDoing(s, "UPLOAD");

    g_x.s       = &s;
    claims::take(claims::Res::Transfer, s.id);
    g_x.fp      = fp;
    g_x.sending = false;
    g_x.made    = true;
    g_x.area    = at;
    g_x.started = now;
    g_x.written = 0;
    snprintf(g_x.name, sizeof(g_x.name), "%s", name);

    s.term.color(s.tl, Color::Cyan);
    s.term.text(s.tl, "Ready. Start your XMODEM send now.");
    s.term.nl(s.tl);
    s.term.color(s.tl, Color::Grey);
    s.term.text(s.tl, after);
    s.term.nl(s.tl);
    s.term.reset(s.tl);

    s.tn.setBinary(s.tl, true);
    b.setRawInput(s, true);
    g_eng.beginRecv(xferWrite, &g_x, now, true);
}

// askFor: put a one-line question under the listing and take an answer.
//
// The same LineEditor the shell uses, so backspace, the abort keys and the
// 40 column behaviour are the ones a caller already knows. Nothing here
// leaves the file area: the answer comes back to onKey and the caller is
// still standing in the same place afterwards, which is the whole point of
// FILES being somewhere you are rather than a command you ran.
void askFor(Session& s, uint8_t what, bool keep) {
    const char* q = "";
    switch (what) {
    case AskNum:     q = "File number: ";                  break;
    case AskDelNum:  q = "Erase which number? ";           break;
    case AskUp:      q = s.term.cols() >= 60
                         ? "Upload (Enter alone = YMODEM, or type a name): "
                         : "Upload (Enter = YMODEM): ";    break;
    case AskApprove: q = "Approve which number? (A = all) ";  break;
    case AskReject:  q = "Reject which number? (A = all) ";   break;
    case AskDescNum: q = "Describe which number? ";           break;
    case AskDescText: q = "Description (empty clears it): ";  break;
    case AskUpDesc:  q = "Describe it for the file list: ";   break;
    case AskArea:    q = "Section number: ";                  break;
    default:         q = "? ";                             break;
    }

    g_ask[slotOf(s)] = what;
    s.term.nl(s.tl);
    s.term.color(s.tl, Color::Cyan);
    s.term.text(s.tl, q);
    s.term.color(s.tl, Color::White);
    // keep: asked again after a notice (1.1.0), over what was being typed.
    if (keep && s.ed.active()) { s.ed.redraw(s.term, s.tl); return; }
    s.ed.begin(kDescMax, 0);
}

// askYes: the one-key confirmation, which is the "dialog" a caller sees
// before a transfer starts. Named rather than numbered on purpose: a number
// is easy to miscount off a listing, and a filename is not.
void askYes(Session& s, uint8_t what, const char* name) {
    char q[96];
    uint8_t slot = slotOf(s);
    snprintf(g_pend[slot], sizeof(g_pend[0]), "%s", name);
    g_ask[slot] = what;
    // The download dialog is also where the protocol is chosen, now that
    // there is no typed filename to hang a flag off. Y is YMODEM because
    // YMODEM is the one that does not pad the file; X is there for
    // terminals that only speak XMODEM.
    if (what == AskYesDown)
        snprintf(q, sizeof(q), "Download %.48s?  [Y]es  [X]modem  [N]o ", name);
    else
        snprintf(q, sizeof(q), "%s %.48s? [y/N] ", what == AskYesRej ? "Reject" : "Erase", name);
    s.term.nl(s.tl);
    s.term.color(s.tl, what == AskYesDown ? Color::Cyan : Color::LightRed);
    s.term.text(s.tl, q);
    s.term.color(s.tl, Color::White);
}

// backToArea: say something and leave the caller where they were.
//
// Every refusal in here used to call Bbs::prompt, which drops the caller at
// the shell. That is right for a command and wrong for a door: being told
// "no such file" should not also throw you out of the room.
void backToArea(Bbs& b, Session& s) {
    if (g_where[slotOf(s)] == Where::Out) { b.prompt(s); return; }
    s.term.nl(s.tl);
    filesPrompt(s);
}

// moveIn / doRejectQuiet: the file operation with nothing said.
//
// Approving twenty uploads should report "20 approved", not twenty lines of
// "X is live". The single-file forms keep their own messages because there
// the message is the whole feedback.
//
// moveIn never moves over a file that is there: FAT would not, and the reason
// is worth telling staff apart from the upload having gone (1.3.0). Nor does
// either of these touch one that is still arriving.
Move moveIn(Session& s, uint8_t area, const char* name) {
    if (arriving(area, name)) return MV_COMING;
    char dir[128], pd[160], from[224], to[224];
    if (!areaPath(area, dir, sizeof(dir))) return MV_GONE;
    if (!pendPath(area, pd, sizeof(pd))) return MV_GONE;
    snprintf(from, sizeof(from), "%s/%.48s", pd, name);
    snprintf(to,   sizeof(to),   "%s/%.48s", dir, name);
    struct stat st;
    if (stat(from, &st) != 0) return MV_GONE;
    if (stat(to, &st) == 0)   return MV_TAKEN;
    if (rename(from, to) != 0) return MV_GONE;
    if (g_pending) --g_pending;
    pageDrop();                          // a listing being built is out of date
    plat::log("files: %s approved %s into area %u",
              s.user, name, static_cast<unsigned>(area + 1));
    return MV_OK;
}

bool doRejectQuiet(Bbs& b, Session& s, uint8_t area, const char* name) {
    (void)b;
    char pd[160], full[224];
    if (arriving(area, name) || !pendPath(area, pd, sizeof(pd))) return false;
    snprintf(full, sizeof(full), "%s/%.48s", pd, name);
    if (remove(full) != 0) return false;
    if (g_pending) --g_pending;
    plat::log("files: %s rejected %s in area %u",
              s.user, name, static_cast<unsigned>(area + 1));
    return true;
}

// listPending: what is waiting in this section, numbered so staff never
// type a filename. Capped by kMaxPendPerArea, so it always fits a screen
// and never needs the pager.
void listPending(Bbs& b, Session& s, uint8_t area) {
    char pd[160], full[224], buf[120];
    struct stat st;
    uint16_t n = 0;

    b.rowTitle(s, "Waiting for approval");
    if (pendPath(area, pd, sizeof(pd))) {
        DIR* d = disk::dir(pd);
        if (d) {
            struct dirent* e;
            while ((e = readdir(d)) != nullptr) {
                if (notUpload(e->d_name)) continue;
                if (arriving(area, e->d_name)) {
                    snprintf(buf, sizeof(buf), "%2u %-24.24s arriving",
                             static_cast<unsigned>(++n), e->d_name);
                    b.rowText(s, Color::Grey, buf);
                    continue;
                }
                unsigned long kb = 0;
                snprintf(full, sizeof(full), "%s/%.48s", pd, e->d_name);
                if (stat(full, &st) == 0)
                    kb = (static_cast<unsigned long>(st.st_size) + 1023u) / 1024u;
                snprintf(buf, sizeof(buf), "%2u %-24.24s %5luK",
                         static_cast<unsigned>(++n), e->d_name, kb);
                b.rowText(s, Color::White, buf);
            }
            closedir(d);
        }
    }
    if (!n) b.rowText(s, Color::Grey, "Nothing waiting in this section.");
    else    b.rowText(s, Color::Grey, "A approves, R rejects. A number or A for all.");
    b.rowRule(s);
}

// filesHelp: what the keys do, on the one screen they apply to. A caller
// who has to leave a place to find out how to use it has been failed by it.
void filesHelp(Bbs& b, Session& s, uint8_t area) {
    bool up = area != 0xFF && mayUp(s, area);
    bool dl = area != 0xFF && mayDel(s, area);
    b.rowTitle(s, "Files: what the keys do");
    b.rowText(s, Color::White, "L        list this section's files, numbered");
    b.rowText(s, Color::White, "1 2 3    a number picks that file to download");
    if (up) {
        b.rowText(s, Color::White, "U        send a file to this section");
        b.rowText(s, Color::White, "D        describe a file by number");
    }
    if (dl) {
        b.rowText(s, Color::White, "P        list uploads waiting for approval");
        b.rowText(s, Color::White, "A        approve one by number, or A for all");
        b.rowText(s, Color::White, "R        reject one by number, or A for all");
        b.rowText(s, Color::White, "E        erase a file by number");
    }
    b.rowText(s, Color::White, "?        this");
    b.rowText(s, Color::White, "Q  ESC   back one level, again to leave");
    b.rowRule(s);
    b.rowText(s, Color::Grey, "Downloads offer YMODEM, or X for plain XMODEM.");
    if (up && area == kAreaBackups)
        b.rowText(s, Color::Grey, "A .zip sent here is in at once.");
    else if (up && area == kAreaSkins)
        b.rowText(s, Color::Grey, "A skin's .txt and .jpg sent here are in at once.");
    else if (up)
        b.rowText(s, Color::Grey,
                  "Uploads wait for staff before anyone else can see them.");
}

// ---------------------------------------------------------------------------
// The three staff actions, as functions rather than command bodies.
//
// A key pressed in the area and a command typed at the shell both land
// here, so there is one implementation of each and they cannot drift.
// ---------------------------------------------------------------------------
void doApprove(Bbs& b, Session& s, const char* name) {
          char buf[96], pd[160];
          uint8_t at = g_at[slotOf(s)];
          char dir[128];
          if (at == 0xFF || !areaPath(at, dir, sizeof(dir)) || !pendPath(at, pd, sizeof(pd))) {
              s.term.color(s.tl, Color::Grey);
              s.term.text(s.tl, "Open the area first with FILES n.");
              backToArea(b, s);
              return;
          }
          if (!mayDel(s, at)) {
              s.term.color(s.tl, Color::LightRed);
              s.term.text(s.tl, "Approving in this area is not yours to do.");
              backToArea(b, s);
              return;
          }
          // A rename on the same filesystem, which is what makes approval
          // cheap and near atomic. The file is in the area the instant this
          // returns, and was in nobody's way before it.
          const Move mv = pickedName(at, name) ? moveIn(s, at, name) : MV_GONE;
          if (mv != MV_OK) {
              s.term.color(s.tl, Color::LightRed);
              s.term.text(s.tl, mv == MV_TAKEN ? fitText(s, "There is a file by that name here already.",
                                                         "That name is in this section already.")
                                               : "No upload by that name is waiting here.");
              backToArea(b, s);
              return;
          }
          // The uploader's own words go with the file. Losing them at the
          // approval step would mean the description was only ever worth
          // asking for from staff.
          char desc[kDescMax + 1];
          findDesc(pd, name, desc, sizeof(desc));
          Moved m;
          m.h[0] = bbsu::foldHash(name);
          m.n    = 1;
          if (desc[0]) descsFollow(pd, dir, m);
          s.term.color(s.tl, Color::LightGreen);
          snprintf(buf, sizeof(buf), desc[0] ? "%.48s is live." : "%.48s is live. D describes it.", name);
          if (strlen(buf) > b.rowWidth(s)) {
              snprintf(buf, sizeof(buf), "%.30s is live.", name);
              s.term.text(s.tl, buf);
              if (!desc[0]) s.term.nl(s.tl);
              snprintf(buf, sizeof(buf), "%s", desc[0] ? "" : "D describes it.");
          }
          s.term.text(s.tl, buf);
          backToArea(b, s);
}

void doReject(Bbs& b, Session& s, const char* name) {
          char buf[96], pd[160];
          uint8_t at = g_at[slotOf(s)];
          if (at == 0xFF || !pendPath(at, pd, sizeof(pd))) {
              s.term.color(s.tl, Color::Grey);
              s.term.text(s.tl, "Open the area first with FILES n.");
              backToArea(b, s);
              return;
          }
          if (!mayDel(s, at)) {
              s.term.color(s.tl, Color::LightRed);
              s.term.text(s.tl, "Rejecting in this area is not yours to do.");
              backToArea(b, s);
              return;
          }
          if (!pickedName(at, name) || !doRejectQuiet(b, s, at, name)) {
              s.term.color(s.tl, Color::LightRed);
              s.term.text(s.tl, "No upload by that name is waiting here.");
              backToArea(b, s);
              return;
          }
          Moved m;
          m.h[0] = bbsu::foldHash(name);
          m.n    = 1;
          descsFollow(pd, nullptr, m);
          s.term.color(s.tl, Color::Yellow);
          snprintf(buf, sizeof(buf), "%.48s thrown away.", name);
          if (strlen(buf) > b.rowWidth(s)) snprintf(buf, sizeof(buf), "%.26s thrown away.", name);
          s.term.text(s.tl, buf);
          backToArea(b, s);
}

void doErase(Bbs& b, Session& s, const char* pick) {
          char buf[224];
          uint8_t at = g_at[slotOf(s)];
          char dir[128];
          if (at == 0xFF || !areaPath(at, dir, sizeof(dir))) {
              s.term.color(s.tl, Color::Grey);
              s.term.text(s.tl, "Open an area first with FILES n.");
              backToArea(b, s);
              return;
          }
          // The command's CF_ADMIN got them past the plugin's gate; this is
          // the area's own delete level, which may be higher and which
          // defaults to the plugin's admin rather than to its upload level.
          // Being allowed to put files somewhere is not the same as being
          // allowed to remove somebody else's.
          if (!mayDel(s, at)) {
              s.term.color(s.tl, Color::LightRed);
              s.term.text(s.tl, "This area is not yours to erase from.");
              backToArea(b, s);
              return;
          }
          char name[kDescMax + 1];
          snprintf(name, sizeof(name), "%s", pick);
          if (!pickedName(at, name)) {
              s.term.color(s.tl, Color::LightRed);
              s.term.text(s.tl, "No such file in this area.");
              backToArea(b, s);
              return;
          }
          // Not from under somebody (1.3.0): FAT frees the clusters at once,
          // and the rest of their download would be whatever landed there.
          if (g_x.s && g_x.sending && g_x.area == at && ieq(name, g_x.name)) {
              s.term.color(s.tl, Color::LightRed);
              s.term.text(s.tl, "Somebody is downloading that one now.");
              backToArea(b, s);
              return;
          }
          // Never the description file. FILES.BBS is the area's catalogue,
          // not one of its files, and losing it would silently take every
          // description with it.
          if (ieq(name, BBS_FILES_DESC)) {
              s.term.color(s.tl, Color::LightRed);
              s.term.text(s.tl, "That one belongs to the area, not to you.");
              backToArea(b, s);
              return;
          }
          snprintf(buf, sizeof(buf), "%s/%s", dir, name);
          if (remove(buf) != 0) {
              s.term.color(s.tl, Color::LightRed);
              s.term.text(s.tl, "No such file in this area.");
              backToArea(b, s);
              return;
          }
          plat::log("files: %s erased %s from area %u",
                    s.user, name, static_cast<unsigned>(at + 1));
          // Its description goes with it (1.3.0): the next file by that name
          // was listed under the old one's words. The photo areas' list is
          // the runner's to write, as in D.
          if (at == kAreaPhotos || at == kAreaTimed) {
              describePhoto(at, name, "");
          } else {
              char desc[kDescMax + 1];
              findDesc(dir, name, desc, sizeof(desc));
              if (desc[0]) setDesc(dir, name, "");
          }
          pageDrop();
#ifdef BBS_HAS_LCD
          if (at == kAreaSkins) skin::uploaded(name);   // the list again, and that skin off the glass
#endif
          s.term.color(s.tl, Color::LightGreen);
          snprintf(buf, sizeof(buf), "%s erased.", name);
          s.term.text(s.tl, buf);
          backToArea(b, s);
}

// ---------------------------------------------------------------------------
// The commands.
// ---------------------------------------------------------------------------
const Command kCommands[] = {
    { "FILES", "F", 0, CF_READ, "[F]ILES [n]", "the file areas",
      [](Bbs& b, Session& s, const char* a, uint32_t) {
          // A number that names nothing is refused at the shell, before the
          // door opens. Somebody who typed FILES 99 asked for one area, not
          // for the file areas in general, and dropping them inside a
          // subsystem they did not ask for means everything they type next
          // is swallowed by it: "term 80" came back as "File number: 80".
          //
          // An area they may not read is refused in the same words as one
          // that does not exist, so the command cannot be used to find out
          // which numbers are hiding something.
          long n = *a ? strtol(a, nullptr, 10) : 0;
          if (*a && (n < 1 || n > g_areas || !g_area[n - 1].path[0] ||
                     !mayRead(s, static_cast<uint8_t>(n - 1)))) {
              s.term.color(s.tl, Color::LightRed);
              s.term.text(s.tl, "No area by that number.");
              b.prompt(s);
              return;
          }
          enter(b, s);
          if (!b.owns(s, g_index) || !*a) return;      // entry refused, or no area asked for
          listArea(b, s, static_cast<uint8_t>(n - 1));
      },
      Menu::Main, 8 },
};

// ---------------------------------------------------------------------------
// liftInput / restoreInput: a page, a broadcast or a ring printed into the
// file areas (1.1.0). Never during a transfer: the line is binary then, and
// a notice would land in the middle of somebody's file. Otherwise the line is
// ended and whatever the caller was at is drawn again underneath: the menu
// with its bar (redrawn whole, because the bar moves by counting rows up and
// the notice has just added some), the section prompt, or the question they
// were answering, with what they had typed.
// ---------------------------------------------------------------------------
bool hookLift(Session& s) {
    if (g_x.s == &s || s.rawInput) return false;
    s.term.reset(s.tl);
    s.term.nl(s.tl);
    return true;
}

void hookRestore(Session& s) {
    Bbs& b = Bbs::instance();
    uint8_t slot = slotOf(s);
    uint8_t a = g_ask[slot];
    if (a == AskYesDown || a == AskYesDel || a == AskYesRej) {
        char name[kDescMax + 1];
        snprintf(name, sizeof(name), "%s", g_pend[slot]);
        askYes(s, a, name);
        return;
    }
    if (a != AskNone) { askFor(s, a, true); return; }
    if (g_where[slot] == Where::Menu) { showMenu(b, s, Draw::Keep); return; }
    filesPrompt(s);
}

constexpr PluginSetting kSettings[] = {
    // path + name + four level words, each at most 6, with " | " between.
    // The long labels are for 80 columns (1.1.0).
    { "area1", "Area 1", PS_TEXT, 0, 0, kAreaValMax, nullptr, nullptr, "File area 1" },
    { "area2", "Area 2", PS_TEXT, 0, 0, kAreaValMax, nullptr, nullptr, "File area 2" },
    { "area3", "Area 3", PS_TEXT, 0, 0, kAreaValMax, nullptr, nullptr, "File area 3" },
    { "area4", "Area 4", PS_TEXT, 0, 0, kAreaValMax, nullptr, nullptr, "File area 4" },
    { "area5", "Area 5", PS_TEXT, 0, 0, kAreaValMax, nullptr, nullptr, "File area 5" },
    { "area6", "Area 6", PS_TEXT, 0, 0, kAreaValMax, nullptr, nullptr, "File area 6" },
    { "area7", "Area 7", PS_TEXT, 0, 0, kAreaValMax, nullptr, nullptr, "File area 7" },
    { "area8", "Area 8", PS_TEXT, 0, 0, kAreaValMax, nullptr, nullptr, "File area 8" },
};
static_assert(cfgw::fields(kSettings),
              "a CONFIG label or note is wider than its column (cfgwidth.h)");

void setting(const char* key, char* out, size_t n) {
    if (strncmp(key, "area", 4) != 0) return;
    long i = strtol(key + 4, nullptr, 10) - 1;
    if (i < 0 || i >= kMaxAreas || !g_area[i].path[0]) return;
    const Area& a = g_area[i];
    if (a.read == PlugLevel::Nobody && a.up == PlugLevel::Nobody &&
        a.down == PlugLevel::Nobody && a.del == PlugLevel::Nobody) {
        snprintf(out, n, "%s | %s", a.path, a.name);
        return;
    }
    // Show what each one is actually running under, never a blank, because a
    // blank reads as "unset by accident" rather than as "inheriting".
    PlugLevel rd = a.read == PlugLevel::Nobody ? plugins::levelFor(g_index, 0) : a.read;
    PlugLevel up = a.up   == PlugLevel::Nobody ? plugins::levelFor(g_index, 1) : a.up;
    PlugLevel dn = a.down == PlugLevel::Nobody ? rd : a.down;
    PlugLevel dl = a.del  == PlugLevel::Nobody ? plugins::levelFor(g_index, 2) : a.del;
    snprintf(out, n, "%s | %s | %s | %s | %s | %s", a.path, a.name,
             plugins::levelName(rd), plugins::levelName(up),
             plugins::levelName(dn), plugins::levelName(dl));
}

const char* status() {
    static char line[64];
    if (!plat::sdBase()[0]) return nullptr;      // the sd plugin already says so
    uint8_t live = 0;
    for (uint8_t i = 0; i < g_areas; ++i) if (g_area[i].path[0]) ++live;
    snprintf(line, sizeof(line), "Files: %u area%s", live, live == 1 ? "" : "s");
    return line;
}

// ---------------------------------------------------------------------------
// waiting: the dashboard's "Waiting on you" row (1.1.0). Uploads to approve,
// for staff, from g_pending: kept as uploads come and go, so no read, and
// the same people onLogin tells about them.
// ---------------------------------------------------------------------------
bool waiting(const Session& s, char* out, size_t n) {
    if (!g_pending || !plugins::mayUse(s, PlugLevel::Staff)) return false;
    bool wide = s.term.cols() >= 60;
    snprintf(out, n, wide ? "%u upload%s to approve" : "%u upload%s",
             static_cast<unsigned>(g_pending), g_pending == 1 ? "" : "s");
    return true;
}

} // namespace

// ---------------------------------------------------------------------------
// files.h: the camera's ways in (1.1.0).
// ---------------------------------------------------------------------------
bool files::sendPhoto(Bbs& b, Session& s, const char* rel, bool xmodem, uint32_t now) {
    uint8_t slot = slotOf(s);
    if (!mayDown(s, kAreaPhotos)) {
        s.term.color(s.tl, Color::LightRed);
        s.term.text(s.tl, "Photos are not yours to download here.");
        b.prompt(s);
        return true;                    // said, and at the prompt
    }
    g_where[slot] = Where::Out;         // not in the file areas: back to the prompt after
    g_at[slot]    = kAreaPhotos;
    char name[kDescMax + 1];
    snprintf(name, sizeof(name), "%.48s", rel);
    startSend(b, s, name, xmodem, now);
    return true;
}

// ===========================================================================
// One writer for the photos' FILES.BBS (1.1.2).
//
// The camera's worker wrote the Photos folders' FILES.BBS itself, and so did
// the loop (DESC in the Photos area), two tasks on one FAT file with
// CONFIG_FATFS_FS_LOCK at 0: the last rename won and a description was lost,
// and the EEXIST fallback removed the live file while the other side might
// have had it open. Now the camera asks, through photoDesc and photoTidy,
// and never touches the file: its asks, and the loop's own for those areas,
// go into one small queue, and one job of this plugin's on the background
// runner makes them, one at a time. Every other area's FILES.BBS has only
// ever had the loop as its writer, and still does.
// ===========================================================================
namespace {
enum : uint8_t { EDIT_SET = 1, EDIT_TIDY = 2 };
struct Edit {
    uint8_t kind = 0;
    char    sub[24] = {};              // the handle folder under Photos, "" for Photos itself
    char    name[64] = {};
    char    text[kDescMax + 1] = {};
};
constexpr uint8_t kEdits = 4;
// On the heap (PSRAM where the board has it) only while edits wait: 552
// bytes of static DRAM on the two boards that have the least of it.
Edit*       g_edit      = nullptr;     // under the runner's lock
uint8_t     g_editHead  = 0;           // under the runner's lock
uint8_t     g_editCount = 0;
runner::Job g_editJob;

void photoFolder(char* out, size_t n, const char* sub) {
    if (sub && *sub) snprintf(out, n, "%s/%s/%.23s", plat::sdBase(), camrules::kPhotosDir, sub);
    else             snprintf(out, n, "%s/%s", plat::sdBase(), camrules::kPhotosDir);
}

// The names a folder holds, as hashes, for a tidy: one read of the folder.
struct Present { uint32_t* h; size_t n, cap; bool desc, other; };

uint32_t foldName(const char* s) { return bbsu::foldHash(s); }

bool presentAdd(void* ctx, const char* name, bool dir, uint32_t) {
    Present& p = *static_cast<Present*>(ctx);
    if (ieq(name, BBS_FILES_DESC)) { p.desc = true; return true; }
    p.other = true;
    if (dir) return true;
    if (p.n == p.cap) {
        const size_t cap = p.cap ? p.cap * 2 : 64;
        uint32_t* g = static_cast<uint32_t*>(photoAlloc(cap * sizeof(uint32_t)));
        if (!g) return false;
        if (p.h) { memcpy(g, p.h, p.n * sizeof(uint32_t)); photoFree(p.h); }
        p.h = g;
        p.cap = cap;
    }
    p.h[p.n++] = foldName(name);
    return true;
}

bool notPresent(void* ctx, const char* name) {
    const Present& p = *static_cast<const Present*>(ctx);
    const uint32_t h = foldName(name);
    for (size_t i = 0; i < p.n; ++i) if (p.h[i] == h) return false;
    return true;                                     // its file has gone: drop the line
}

void editRun(const Edit& e) {
    char dir[160];
    photoFolder(dir, sizeof(dir), e.sub);
    if (e.kind == EDIT_SET) {
        setDesc(dir, e.name, e.text, ".ctmp");
        return;
    }
    // TIDY: the lines of files that are gone, and a handle folder the
    // camera emptied goes, with its FILES.BBS if that is all it holds.
    char rel[96];
    if (e.sub[0]) snprintf(rel, sizeof(rel), "%s/%.23s", camrules::kPhotosDir, e.sub);
    else          snprintf(rel, sizeof(rel), "%s", camrules::kPhotosDir);
    Present p{ nullptr, 0, 0, false, false };
    if (!plat::sdList(rel, presentAdd, &p)) { photoFree(p.h); return; }
    if (p.desc) setDesc(dir, nullptr, "", ".ctmp", notPresent, &p);
    if (e.sub[0] && p.n == 0) {
        char fb[200];
        snprintf(fb, sizeof(fb), "%s/%s", dir, BBS_FILES_DESC);
        remove(fb);
        rmdir(dir);                                  // only goes when empty
    }
    photoFree(p.h);
}

void editWork(runner::Job&) {
    for (;;) {
        Edit e;
        plat::runLock();
        if (!g_editCount) { plat::runUnlock(); break; }
        e = g_edit[g_editHead];
        g_editHead = static_cast<uint8_t>((g_editHead + 1) % kEdits);
        --g_editCount;
        plat::runUnlock();
        editRun(e);
        runner::breathe();
    }
}

bool editQueue(uint8_t kind, const char* sub, const char* name, const char* text) {
    Edit e;
    e.kind = kind;
    snprintf(e.sub, sizeof(e.sub), "%.23s", sub ? sub : "");
    snprintf(e.name, sizeof(e.name), "%.63s", name ? name : "");
    snprintf(e.text, sizeof(e.text), "%.*s", static_cast<int>(kDescMax), text ? text : "");
    // The queue is made outside the lock (no allocating inside a critical
    // section), and taken inside it only if nobody made one meanwhile; it
    // can also be freed between the look and the lock, hence the second go.
    Edit* spare = nullptr;
    for (uint8_t tries = 0; tries < 2; ++tries) {
        plat::runLock();
        if (!g_edit && spare) { g_edit = spare; spare = nullptr; }
        if (g_edit) {
            const bool room = g_editCount < kEdits;
            if (room) {
                g_edit[(g_editHead + g_editCount) % kEdits] = e;
                ++g_editCount;
            }
            plat::runUnlock();
            if (spare) photoFree(spare);
            if (!room) plat::log("files: a photo's description was not written: the queue was full");
            return room;
        }
        plat::runUnlock();
        void* mem = photoAlloc(sizeof(Edit) * kEdits);
        if (!mem) break;
        spare = static_cast<Edit*>(mem);
        for (uint8_t i = 0; i < kEdits; ++i) new (&spare[i]) Edit();
    }
    if (spare) photoFree(spare);
    plat::log("files: a photo's description was not written: no memory for the queue");
    return false;
}
}   // namespace

namespace {
// editTick: post the edit job while edits wait and it is not out. The
// loop's: the camera queues from the runner and the runner's queue is the
// loop's to post to.
void editTick() {
    if (runner::done(g_editJob)) runner::collect(g_editJob);
    if (!runner::idle(g_editJob)) return;
    plat::runLock();
    const bool waiting = g_editCount != 0;
    Edit* drop = nullptr;
    if (!waiting && g_edit) { drop = g_edit; g_edit = nullptr; g_editHead = 0; }
    plat::runUnlock();
    if (drop) photoFree(drop);                 // nothing waits: back to the heap
    if (!waiting) return;
    g_editJob.work = editWork;
    g_editJob.name = "files descriptions";
    runner::post(g_editJob);
}
}   // namespace

bool files::photoDesc(const char* sub, const char* name, const char* text) {
    return editQueue(EDIT_SET, sub, name, text);
}

bool files::photoTidy(const char* sub) {
    return editQueue(EDIT_TIDY, sub, "", "");
}

bool files::photoEditRoom() {
    plat::runLock();
    const bool room = g_editCount + 1 < kEdits;      // one slot always kept for a description
    plat::runUnlock();
    return room;
}

extern const Plugin kFilesPlugin = {
    // PF_SD: the files are on the card, so this does not start without one.
    // PF_ON so a sysop who adds an area to system.cfg gets it on the next
    // reload rather than having to switch the plugin on as well.
    { kName, "File areas", "1.0", 0, 0, PF_CORE | PF_SD | PF_ON | PF_OWNCFG,
      PlugLevel::All, PlugLevel::Staff, PlugLevel::Sysop },
    start,
    stop,
    tick,
    nullptr,                 // onConnect
    onLogin,
    onLogoff,
    onKey,
    status,
    kCommands,
    sizeof(kCommands) / sizeof(kCommands[0]),
    kSettings,
    sizeof(kSettings) / sizeof(kSettings[0]),
    setting,
    rows,
    nullptr,                 // onPresence
    onBytes,
    nullptr,                 // onRename
    listDone,
    hookLift,                // liftInput: notices reach the file areas (1.1.0)
    hookRestore,             // restoreInput
    waiting,                 // waiting: uploads to approve, on the dashboard (1.1.0)
};
