/*
 * ===========================================================================
 *  µnleashed BBS
 *  Electronic freedom on a microcontroller.
 * ===========================================================================
 *
 * File:         src/plugins/camera.cpp
 * Module:       Plugins / camera (BBS_HAS_CAMERA boards only)
 *
 * Purpose:      Photos from the board's own camera, into the Photos area on
 *               the card (area 12). SNAPSHOT takes one for a caller, who is
 *               then offered the download; the board takes its own on a
 *               timer (the timelapse), and anything else can ask for one
 *               through camera::snapSystem. Built to
 *               internal/PLAN-freenove-cam.md and Rob's decisions after it.
 *
 * Design:       Rule no. 1 (Rob): the online experience without lag is
 *               paramount. So NOTHING the camera does that can take time
 *               runs on the BBS loop. The sensor's bring-up, the capture,
 *               the watermark's re-encode and the card write all run on a
 *               worker (a job on the background runner) on the loop's own
 *               core below the loop's priority: whenever the loop has
 *               anything to do, it runs and the worker waits. The loop only
 *               moves a job between phases, turns the flash on and off
 *               (never in silent mode: the photo is taken without it), and
 *               animates the caller's spinner. Counting what is kept, the
 *               card's space and pruning are the photo system's own job on
 *               the runner (photos.h, 1.2.0-link.15), for every camera.
 *
 *               One job at a time, board-wide, and the job is the lock
 *               rather than a claim keyed by node: a caller who hangs up in
 *               the middle does not cancel the photo (it is saved and
 *               counted), so the job has to outlive the node it came from.
 *
 *               A job's phases, and who moves each:
 *                 Idle     -> Working   loop: a snap starts the worker
 *                 Working  -> Ready     worker: the sensor is up and settled
 *                 Ready    -> Go        loop: the flash is on and has led
 *                 Go       -> Exposed   worker: the frame is taken
 *                 Exposed  -> Writing   loop: the flash is off
 *                 Writing  -> Done      worker: saved (or Failed)
 *                 Done     -> Idle      loop: the caller is told
 *               A survey job (at start) is Working -> Done. Pruning is
 *               the photo system's, for every camera (photos::tick,
 *               1.2.0-link.15).
 *
 *               The camera is brought up for each picture and down after,
 *               never left running: that gives the 32 KB of internal DMA
 *               memory it holds back to the board the rest of the time.
 *
 * Commands:     SNAPSHOT (SNAP)   take a photo (the snap level, staff as
 *                                 shipped), then "Download it now?"
 *               CAMERA (CAM)      staff: what is stored, the space, the
 *                                 last photo; CAMERA SET key value (admin)
 *
 * Libraries:    Espressif esp32-camera (Apache-2.0), through platform.h
 * Targets:      ESP32 and ESP32-S3 camera boards and the Linux host build
 * See also:     src/plugins/camera_rules.h, src/plugins/camera_mark.h,
 *               COMMANDS.md, PLUGINS.md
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

#include "../config.h"
#include "../core/disk.h"              // fopen and opendir that tell the drive light (1.1.1)

#ifdef BBS_HAS_CAMERA
#include "camera.h"
#include "camera_mark.h"
#include "camera_pic.h"
#include "camera_rules.h"
#include "files.h"
#include "lights.h"
#include "../core/bbs.h"
#include "../core/claims.h"
#include "../core/clock.h"
#include "../core/fx.h"
#include "../core/photos.h"            // the cameras' verbs and the shared budget (1.2.0)
#include "../core/plugin.h"
#include "../core/cfgwidth.h"
#include "../core/runner.h"            // the worker is a job on the background runner (1.1.2)
#include "../core/bbs_util.h"          // wrap: the busy line at the width
#include "../core/silent.h"
#include "../core/sysconfig.h"
#include "../platform/platform.h"

#include <atomic>
#include <new>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <strings.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

constexpr const char kName[] = "camera";
uint8_t g_index   = 0xFF;
bool    g_running = false;

// ---------------------------------------------------------------------------
// Settings (CONFIG camera). The main page holds twelve rows, the most a
// plugin page has room for; the flash, the timelapse and the picture each
// have a page of their own.
// ---------------------------------------------------------------------------
constexpr char kLevels[]  = "all|users|staff|co2|co1|sysop";
constexpr char kFlashes[] = "off|pixel|pin";
constexpr char kWbs[]     = "auto|sunny|cloudy|office|home";
constexpr char kEffects[] = "none|negative|grey|red|green|blue|sepia";

enum : uint8_t { FLASH_OFF = 0, FLASH_PIXEL = 1, FLASH_PIN = 2 };

struct Settings {
    PlugLevel snap     = PlugLevel::Staff;   // Rob: staff as shipped
    PlugLevel photos   = PlugLevel::All;     // Rob: everyone, guests included
    uint8_t   size     = BBS_CAM_SIZE;
    uint8_t   quality  = 10;                 // 1.1.1: 12 before; the frame buffer holds it at UXGA
    uint8_t   names    = camrules::NAME_DATE;
    bool      mark     = true;
    uint16_t  keepDays = 30;
    uint32_t  maxSnaps = 200;                // a file area lists 254 rows at most
    int32_t   floorMb  = -1;                 // -1: a tenth of the card, at most 512 MB
    uint8_t   flash    = BBS_CAM_FLASH;
    int8_t    flashPin = BBS_CAM_FLASH_PIN;
    uint16_t  lead     = 0;                  // ms the flash is on before the frame
    uint32_t  tlEvery  = 0;                  // tl_min * 60 + tl_sec, 0 off, else 10 or more
    uint16_t  tlMin    = 0;
    uint8_t   tlSec    = 0;
    uint16_t  tlKeep   = 7;
    uint32_t  tlMax    = 200;
    bool      flip = false, mirror = false;
    int8_t    bright = 0, contrast = 0, sat = 0, exposure = 0;
    uint8_t   wb = 0, effect = 0;
    bool      levels = true;                 // "Auto levels" (1.1.1): on as shipped
    uint8_t   gamma  = campic::kGammaNone;   // a word of campic::kGammas
};
Settings g_set;

// ---------------------------------------------------------------------------
// The sizes CONFIG offers follow the sensor (1.1.1): until a bring-up has
// found one, the profile's list (BBS_CAM_SIZES, what the board ships with);
// after it, every size that fits the sensor's largest frame. The worker
// sets the count, the loop rebuilds the words. A saved size is kept by its
// word, whatever the sensor: only the size a snap uses is brought down.
// ---------------------------------------------------------------------------
char                 g_sizeChoices[48] = BBS_CAM_SIZES;
std::atomic<uint8_t> g_sizeFound{ 0 };      // 0 until a bring-up says
uint8_t              g_sizeShown = 0;       // the count g_sizeChoices was built for

// sizeCount: how many sizes the camera offers now.
uint8_t sizeCount() {
    const uint8_t n = g_sizeFound.load();
    if (n) return n;
    uint8_t words = 1;
    for (const char* p = BBS_CAM_SIZES; *p; ++p) words += *p == '|';
    return words;
}

// sizeChoicesNow: the words brought up to date with the sensor, from the
// loop only.
void sizeChoicesNow() {
    const uint8_t n = g_sizeFound.load();
    if (!n || n == g_sizeShown) return;
    g_sizeShown = n;
    campic::sizeList(n, g_sizeChoices, sizeof(g_sizeChoices));
}

// wordAt: the n-th word of a bar-separated list, into out.
bool wordAt(const char* list, uint8_t n, char* out, size_t cap) {
    const char* p = list;
    for (uint8_t i = 0; i < n; ++i) {
        p = strchr(p, '|');
        if (!p) return false;
        ++p;
    }
    size_t len = strcspn(p, "|");
    snprintf(out, cap, "%.*s", static_cast<int>(len), p);
    return true;
}

// wordIndex: which word of a list v is, or -1.
int wordIndex(const char* list, const char* v) {
    char w[24];
    for (uint8_t i = 0; wordAt(list, i, w, sizeof(w)); ++i)
        if (!strcasecmp(w, v)) return i;
    return -1;
}

bool yes(const char* v) {
    return !strcasecmp(v, "yes") || !strcasecmp(v, "on") || !strcasecmp(v, "true") || !strcmp(v, "1");
}

// num: a whole number in lo..hi, or false.
bool num(const char* v, long lo, long hi, long& out) {
    char* end = nullptr;
    long n = strtol(v, &end, 10);
    if (!*v || !end || *end || n < lo || n > hi) return false;
    out = n;
    return true;
}

bool no(const char* v) {
    return !strcasecmp(v, "no") || !strcasecmp(v, "off") || !strcasecmp(v, "false") || !strcmp(v, "0");
}

// apply: one key into a settings copy. False for a value this camera will
// not take, which the caller logs or says. strict (CAMERA SET, 1.3.0): a
// yes or no setting takes a yes or a no; a file's other words are no, as
// they always were.
bool apply(Settings& g, const char* key, const char* v, bool strict = false) {
    long n = 0;
    int w;
    auto flag = [&](bool& to) { to = yes(v); return to || !strict || no(v); };
    if (!strcmp(key, "snap"))           { PlugLevel l; if (!plugins::levelFromText(v, l)) return false; g.snap = l; }
    else if (!strcmp(key, "photos"))    { PlugLevel l; if (!plugins::levelFromText(v, l)) return false; g.photos = l; }
    else if (!strcmp(key, "size"))      { if ((w = wordIndex(campic::kAllSizes, v)) < 0) return false; g.size = static_cast<uint8_t>(w); }
    else if (!strcmp(key, "quality"))   { if (!num(v, 4, 40, n)) return false; g.quality = static_cast<uint8_t>(n); }
    else if (!strcmp(key, "names"))     { if ((w = wordIndex(camrules::kSchemes, v)) < 0) return false; g.names = static_cast<uint8_t>(w); }
    else if (!strcmp(key, "watermark")) return flag(g.mark);
    else if (!strcmp(key, "keep"))      { if (!num(v, 0, 3650, n)) return false; g.keepDays = static_cast<uint16_t>(n); }
    else if (!strcmp(key, "max"))       { if (!num(v, 0, 60000, n)) return false; g.maxSnaps = static_cast<uint32_t>(n); }
    else if (!strcmp(key, "floor")) {
        if (!*v) { g.floorMb = -1; return true; }
        if (!num(v, 0, 60000, n)) return false;
        g.floorMb = static_cast<int32_t>(n);
    }
    else if (!strcmp(key, "flash_mode")){ if ((w = wordIndex(kFlashes, v)) < 0) return false; g.flash = static_cast<uint8_t>(w); }
    else if (!strcmp(key, "flash_pin")) { if (!num(v, -1, BBS_GPIO_OUT_MAX, n) || syscfg::pinProblem(n)) return false;
                                          g.flashPin = static_cast<int8_t>(n); }
    else if (!strcmp(key, "flash_lead")){ if (!num(v, 0, 1000, n)) return false; g.lead = static_cast<uint16_t>(n); }
    else if (!strcmp(key, "tl_min"))    { if (!num(v, 0, 1440, n)) return false; g.tlMin = static_cast<uint16_t>(n); }
    else if (!strcmp(key, "tl_sec"))    { if (!num(v, 0, 59, n)) return false; g.tlSec = static_cast<uint8_t>(n); }
    else if (!strcmp(key, "tl_keep"))   { if (!num(v, 0, 3650, n)) return false; g.tlKeep = static_cast<uint16_t>(n); }
    else if (!strcmp(key, "tl_max"))    { if (!num(v, 0, 60000, n)) return false; g.tlMax = static_cast<uint32_t>(n); }
    else if (!strcmp(key, "pic_flip"))  return flag(g.flip);
    else if (!strcmp(key, "pic_mirror"))return flag(g.mirror);
    else if (!strcmp(key, "pic_bright")){ if (!num(v, -2, 2, n)) return false; g.bright = static_cast<int8_t>(n); }
    else if (!strcmp(key, "pic_contrast")) { if (!num(v, -2, 2, n)) return false; g.contrast = static_cast<int8_t>(n); }
    else if (!strcmp(key, "pic_sat"))   { if (!num(v, -2, 2, n)) return false; g.sat = static_cast<int8_t>(n); }
    else if (!strcmp(key, "pic_exposure")) { if (!num(v, -2, 2, n)) return false; g.exposure = static_cast<int8_t>(n); }
    else if (!strcmp(key, "pic_wb"))    { if ((w = wordIndex(kWbs, v)) < 0) return false; g.wb = static_cast<uint8_t>(w); }
    else if (!strcmp(key, "pic_effect")){ if ((w = wordIndex(kEffects, v)) < 0) return false; g.effect = static_cast<uint8_t>(w); }
    else if (!strcmp(key, "pic_levels"))return flag(g.levels);
    else if (!strcmp(key, "pic_gamma")) { if ((w = wordIndex(campic::kGammas, v)) < 0) return false; g.gamma = static_cast<uint8_t>(w); }
    else return false;
    return true;
}

void readKey(void*, const char* key, const char* value) {
    if (!strcmp(key, "enabled") || !strcmp(key, "read") || !strcmp(key, "write") || !strcmp(key, "admin"))
        return;                                         // the core's
    if (!apply(g_set, key, value))
        plat::log("camera: %s = %s is not a value the camera takes, keeping its own", key, value);
}

// ---------------------------------------------------------------------------
// Per caller limits: one budget across every camera the board has (1.2.0,
// Rob), kept by the core (photos::budget and spend, cameras.cpp), which
// also carries an account's window across a rename.
// ---------------------------------------------------------------------------
// The photo each node was offered, so a timed shot or somebody else's
// finishing while a caller decides is never the one sent. Beside the limits,
// on the heap.
constexpr uint8_t kSlots = BBS_MAX_NODES + 2;
struct Offer { char rel[112]; };
Offer* g_offer = nullptr;

photos::Budget verdictFor(const Session& s, uint32_t now) { return photos::budget(s, now); }
void recordFor(const Session& s, uint32_t now) { photos::spend(s, now); }

// ---------------------------------------------------------------------------
// System folders (snapSystem): each its own group for pruning, which is the
// photo system's since 1.2.0-link.15 (photos::systemFolder), for every
// camera. The timelapse is one; a motion sensor's is another.
// ---------------------------------------------------------------------------
// plainWord: a folder or prefix snapSystem may be given: letters and digits.
bool plainWord(const char* w, size_t max) {
    size_t n = strlen(w);
    if (!n || n > max) return false;
    for (size_t i = 0; i < n; ++i) if (!isalnum(static_cast<unsigned char>(w[i]))) return false;
    return true;
}

// ---------------------------------------------------------------------------
// The job
// ---------------------------------------------------------------------------
// PH_HOLDING: posted only once the camera's supply has been off long enough
// (plat::camPowerWaitMs, a board whose PWDN line is a power switch; the loop
// waits, the runner is not held). PH_REPOWER: the worker found no sensor on
// such a board and asks for one more try after a full off (1.2.1-eth.9).
enum Ph : uint8_t { PH_IDLE, PH_WORKING, PH_READY, PH_GO, PH_EXPOSED, PH_WRITING, PH_DONE, PH_FAILED,
                    PH_HOLDING, PH_REPOWER };
enum Kind : uint8_t { K_CALLER, K_SYSTEM, K_SURVEY };

struct Job {
    std::atomic<uint8_t> ph{ PH_IDLE };
    uint8_t   kind = K_SURVEY;
    bool      probe = false;               // a survey that also looks for the sensor
    uint8_t   node = 0xFF;                 // the caller waiting on it
    bool      waiting = false;             // and still there (loop only)
    char      rel[112]    = {};            // under the Photos folder
    char      comment[200] = {};
    char      markText[96] = {};
    char      markBoard[48] = {};          // the watermark's pieces, in the font's
    char      markWhen[20]  = {};          // characters: fitted on the worker once
    char      markWho[32]   = {};          // the frame says how wide it really is
    bool      doMark = false;
    bool      raw = false;                 // RGB565 from the sensor, encoded in save
    uint8_t   jq = 80;                     // the re-encode's quality
    char      sizeWord[8] = {};
    plat::CamCfg cam;
    // the picture (camera_pic.h), copied when the job starts
    bool      levels = true;
    uint8_t   gammaT = 10;                 // tenths
    // The size CONFIG saved, and whether the sensor's own sizes were known
    // when the job started (1.2.1). Before the first bring-up of a boot they
    // are the profile's list, a guess, so the worker sizes again once the
    // sensor has said. In the padding before err: no bytes.
    uint8_t   savedSize = 0;
    bool      sizeGuess = false;
    bool      repowered = false;           // the one retry after a full power-off is spent
    // results
    char      err[72] = {};
    uint32_t  bytes = 0;
    uint16_t  w = 0, h = 0;
    bool      marked = false;
    uint32_t  msUp = 0, msShot = 0, msSave = 0, msAll = 0;
    uint32_t  msFix = 0;                   // the histogram and the tables
    uint8_t   settleFrames = 0;            // frames waited for the exposure
    uint16_t  meterA = 0, meterB = 0;      // the last meter reading (camMeter)
    uint8_t   meterKind = 0;               // plat::CamMeter
    uint32_t  srcBytes = 0;                // the sensor's own JPEG, before any re-encode
    uint8_t   qUsed = 0;                   // the sensor quality the frame was taken at
    bool      fixed = false;               // the tables changed the picture
    uint8_t   lo[3] = {}, hi[3] = {};      // the levels chosen
    uint32_t  stackFree = 0;
    uint32_t  freeUp = 0, dmaUp = 0;       // internal RAM with the camera up
    // loop side
    uint32_t  startedAt = 0, phaseAt = 0, spinAt = 0;
    uint8_t   spin = 0;
    bool      flashOn = false, flashOwn = false;
    bool      flashDark = false;           // on, but not lit: silent mode (board::silent)
    uint8_t   flashMode = 0;               // the flash as the job started
    int8_t    flashPin  = -1;
    uint16_t  flashLead = 0;
    char      handle[BBS_USER_MAX + 2] = {};    // a guest's has a * in front
    char      desc[48] = {};               // its FILES.BBS line
};
Job g_job;

char     g_last[112]  = {};                // the last photo, and who took it
char     g_lastBy[BBS_USER_MAX + 8] = {};
uint32_t g_lastAt = 0;
// The survey at start (the card's half-written photo cleared, the sensor
// looked for once a boot). Counting and pruning are the photo system's
// (photos::tick) since 1.2.0-link.15, for every camera.
#ifdef BBS_HAS_LCD
#endif
bool     g_surveyWanted = false;
// Whether a sensor answered, this boot: the directory's camera badge
// (announce's "camera" feature) is claimed only on SENSOR_FOUND. Written by
// the worker at each bring-up (the latest one wins), read by the loop. Not
// reset by a CONFIG save's restart: the sensor is the same sensor. Unknown
// until the first survey after boot looks, once, or the first snap.
enum : uint8_t { SENSOR_UNKNOWN, SENSOR_FOUND, SENSOR_MISSING };
std::atomic<uint8_t> g_sensor{ SENSOR_UNKNOWN };
uint32_t g_tlSlot = 0;
bool     g_tlPrimed = false;
// A timed shot that has fallen due and not been taken yet (1.2.1), since
// when (0: none), and which second of its wait it was last tried in. The first
// one after a boot fell due before the heap had settled and was refused for
// memory, and with it that slot's picture: 46,371 internal free of 48,640
// at 7.8 s on the Freenove.
uint32_t g_tlHeldAt = 0;
uint8_t  g_tlTried  = 0;          // 1 + the second last tried in, 0 none: zeroed, so .bss
bool     g_tlPostSaid = false;     // this held shot has said the worker would not start
// The held shot's job is on the worker (1.2.1-dev.5): the hold stays until
// finish() says how it went, and a refusal for memory keeps it. And when it
// last weighed the whole heap: 1 + the second of its wait, 0 = weigh next.
bool     g_tlInFlight = false;
uint8_t  g_tlWalked   = 0;
// No timed shot in a board's first 30 s, while start-up work (the survey's
// worker, the runner's stack, Wi-Fi) still holds internal RAM; a held one is
// tried once a second for up to a minute, or half the interval when that is
// shorter, and then goes, said once.
constexpr uint32_t kTlSettleMs = 30000;
constexpr uint32_t kTlHoldMs   = 60000;

// photosDir: the Photos folder on the card, or false with no card.
bool photosDir(char* out, size_t n) {
    const char* base = plat::sdBase();
    if (!base[0]) return false;
    snprintf(out, n, "%s/%s", base, camrules::kPhotosDir);
    return true;
}

// ---------------------------------------------------------------------------
// The worker's side. Everything from here to worker() runs on the worker
// task: the card, the sensor, the codec. It touches the job and nothing the
// loop is using, and says it is finished by setting the phase last.
// ---------------------------------------------------------------------------
struct FileOut {
    FILE*  f;
    size_t written;
    bool   ok;
};

bool fileOut(void* ctx, const uint8_t* p, size_t n) {
    FileOut* o = static_cast<FileOut*>(ctx);
    while (o->ok && n) {                   // 4 KB at a time, with a breath between
        size_t k = n > 4096 ? 4096 : n;
        if (fwrite(p, 1, k, o->f) != k) { o->ok = false; break; }
        o->written += k;
        p += k;
        n -= k;
        if (n) plat::taskSleep(0);
    }
    return o->ok;
}

bool comOut(void* ctx, const uint8_t* p, size_t n) {
    return static_cast<camrules::ComSink*>(ctx)->put(p, n);
}

struct MarkCtx {
    cammark::Box box;
    const char*  text;
    bool         laid;
    uint16_t     w, h;
};

void markRows(void* ctx, uint8_t* rgb, uint16_t width, uint16_t y0, uint16_t rows) {
    MarkCtx* m = static_cast<MarkCtx*>(ctx);
    if (!m->laid) { m->box = cammark::layout(width, m->h, m->text); m->laid = true; }
    cammark::drawRows(rgb, width, y0, rows, m->box, m->text);
}

// Each strip on its way to the encoder: the tables first (the correction),
// then the watermark on top, so the mark is never corrected.
struct PicCtx {
    const uint8_t (*lut)[256];            // null: nothing to correct
    MarkCtx*      mark;                   // null: no watermark
};

void picRows(void* ctx, uint8_t* rgb, uint16_t width, uint16_t y0, uint16_t rows) {
    PicCtx* p = static_cast<PicCtx*>(ctx);
    if (p->lut) campic::apply(p->lut, rgb, static_cast<size_t>(width) * rows);
    if (p->mark) markRows(p->mark, rgb, width, y0, rows);
}

void histPix(void* ctx, const uint8_t* rgb, size_t pixels) {
    campic::histRgb888(rgb, pixels, *static_cast<campic::Hist*>(ctx));
}

// tables: the correction for this picture, into lut (PSRAM, 768 bytes),
// from a histogram of the raw frame or of the JPEG at an eighth of its
// size. False when it would change nothing, or there was no room: the
// picture is then saved as it came, never refused for it.
bool tables(Job& j, const uint8_t* pic, size_t len, uint8_t (*lut)[256]) {
    const uint32_t t0 = plat::millis();
    campic::Hist* h = nullptr;
    if (j.levels) {
        h = static_cast<campic::Hist*>(plat::camAlloc(sizeof(campic::Hist)));
        if (h) {
            memset(h, 0, sizeof(*h));
            if (j.raw) campic::histRgb565(pic, j.w, j.h, 2, *h);
            else if (!plat::jpegHist(pic, len, histPix, h)) h->n = 0;
        }
    }
    campic::buildTables(h, j.levels, j.gammaT, lut, j.lo, j.hi);
    plat::camFree(h);
    j.msFix = plat::millis() - t0;
    j.fixed = !campic::identity(lut);
    return j.fixed;
}

void fail(Job& j, const char* why) {
    snprintf(j.err, sizeof(j.err), "%s", why);
    j.ph.store(PH_FAILED);
}

// sensorSizes: after a bring-up, which sizes the sensor gives.
void sensorSizes() {
    uint16_t w = 0, h = 0;
    if (plat::camMaxSize(w, h)) g_sizeFound.store(campic::sizeCountFor(w, h, 0));
}

// shoot: bring the sensor up, wait for the flash, take the frame, keep a
// copy, and put the sensor down again. The copy is what is written: the
// sensor's 32 KB of internal DMA memory is back before the card is touched.
// On any failure the phase goes straight to Failed, never through Exposed,
// so the loop has one phase to see and nothing to overwrite.
uint8_t* shoot(Job& j, size_t& len) {
    uint32_t t0 = plat::millis();
    char why[72] = "";
    if (!plat::camOpen(j.cam, why, sizeof(why))) {
        plat::camClose();
        // A power-switched sensor that did not answer: once more after a
        // full off, which the loop waits out (PH_REPOWER, then PH_HOLDING).
        if (!j.repowered && plat::camNoSensor()) {
            j.repowered = true;
            plat::log("camera: no sensor answered; once more after its power has been off");
            j.ph.store(PH_REPOWER);
            return nullptr;
        }
        g_sensor.store(SENSOR_MISSING);
        fail(j, why[0] ? why : "the camera would not start");
        return nullptr;
    }
    g_sensor.store(SENSOR_FOUND);
    sensorSizes();
    // The first snap of a boot was sized from the profile's list, before any
    // sensor had answered (1.2.1): an OV2640 in a GC0308 board's socket came
    // up at VGA with UXGA saved. Now the sensor has said, so a size that
    // comes out different is brought up again at it. Once a boot at most,
    // on the worker, never the loop.
    if (j.sizeGuess) {
        const uint8_t use = campic::clampSize(j.savedSize, sizeCount());
        if (strcmp(campic::kSizes[use].word, j.sizeWord) != 0) {
            plat::log("camera: the sensor gives %s; bringing it up again at that",
                      campic::kSizes[use].word);
            snprintf(j.sizeWord, sizeof(j.sizeWord), "%s", campic::kSizes[use].word);
            j.cam.size = j.sizeWord;
            if (!plat::camRestart(j.cam, why, sizeof(why))) {
                g_sensor.store(SENSOR_MISSING);
                plat::camClose();
                fail(j, why[0] ? why : "the camera would not start");
                return nullptr;
            }
        }
    }
    j.freeUp = plat::camInternalFree();                // what the camera left while it runs
    j.dmaUp  = plat::camDmaLargest();
    const uint8_t* buf = nullptr;
    uint16_t w = 0, h = 0;
    // The exposure and white balance settle over the first frames, and the
    // camera comes up cold for every photo, so frames are thrown away until
    // the sensor says it has settled (camera_pic.h): the GC0308 by its own
    // average against its target (Settle, at most kSettleMaxMs), the OV2640
    // by its exposure and gain holding still (Steady, at most
    // kSteadyMaxMs). A sensor with no meter gets the three frames it
    // always had.
    campic::Settle st;
    campic::Steady sd;
    const uint32_t settleFrom = plat::millis();
    for (int i = 0; i < 60; ++i) {
        if (plat::camGrab(buf, len, w, h)) plat::camRelease();
        ++j.settleFrames;
        uint16_t a = 0, b = 0;
        const plat::CamMeter kind = plat::camMeter(a, b);
        j.meterKind = kind;
        j.meterA = a;
        j.meterB = b;
        const uint32_t took = plat::millis() - settleFrom;
        if (kind == plat::CAM_METER_LUMA) {
            if (campic::settled(st, static_cast<uint8_t>(a), static_cast<uint8_t>(b), took) ||
                took >= campic::kSettleMaxMs) break;
        } else if (kind == plat::CAM_METER_EXPOSURE) {
            if (campic::steady(sd, a, b) || took >= campic::kSteadyMaxMs) break;
        } else if (i >= 2) {
            break;
        }
    }
    j.msUp = plat::millis() - t0;
    j.ph.store(PH_READY);
    uint32_t waitFrom = plat::millis();
    while (j.ph.load() == PH_READY && plat::millis() - waitFrom < 5000) plat::taskSleep(5);

    uint32_t t1 = plat::millis();
    uint8_t* copy = nullptr;
    j.qUsed = j.cam.quality;
    for (int tries = 0; tries < 4 && !copy; ++tries) {
        // A JPEG that did not come whole twice running at this quality may
        // be too big for the frame buffer (the driver sizes it by the frame,
        // a fifth of the pixels): one step down, said once.
        if (tries == 2 && !plat::camRaw() && j.qUsed < 40 && plat::camQuality(j.qUsed + 2)) {
            plat::log("camera: no whole frame at quality %u; trying %u", static_cast<unsigned>(j.qUsed),
                      static_cast<unsigned>(j.qUsed + 2));
            j.qUsed = static_cast<uint8_t>(j.qUsed + 2);
        }
        // The frame being filled when the flash came on began before it, so
        // it goes; the one after is the picture.
        if (plat::camGrab(buf, len, w, h)) plat::camRelease();
        if (!plat::camGrab(buf, len, w, h)) continue;
        size_t n = len;
        const bool raw = plat::camRaw();
        if (raw ? (w && h && n == static_cast<size_t>(w) * h * 2u) : camrules::jpegWhole(buf, n)) {
            j.raw = raw;
            copy = static_cast<uint8_t*>(plat::camAlloc(n));
            if (copy) { memcpy(copy, buf, n); len = n; j.w = w; j.h = h; j.srcBytes = static_cast<uint32_t>(n); }
        }
        plat::camRelease();
    }
    plat::camClose();
    j.msShot = plat::millis() - t1;
    if (!copy) { fail(j, "the camera gave no whole picture"); return nullptr; }
    j.ph.store(PH_EXPOSED);
    return copy;
}

// save: write the picture through the shared filing (photos.h, 1.2.0, the
// path a camera satellite's pictures take too): a temporary name in Photos,
// then one rename into place, and its FILES.BBS line asked of the file
// areas. Never over a photo that is there already (FatFs refuses a rename
// onto a name, and nothing removes one to make room).
void save(Job& j, const char* photos, const uint8_t* jpg, size_t len) {
    (void)photos;
    uint32_t t0 = plat::millis();
    // Its name, or one of the next seconds' (photos::kLater), must be free
    // before the work starts: a satellite may have filed a picture in the
    // same second (1.2.0).
    char free_[sizeof(j.rel)];
    if (!photos::freeName(j.rel, free_, sizeof(free_))) {
        fail(j, "a photo with that name is already there");
        return;
    }

    photos::Writer pw;
    if (!photos::open(pw, camrules::kTmpName)) { fail(j, "the card would not take the photo"); return; }
#ifdef BBS_HAS_LCD
    pw.camera = kName;                                 // the panel's caption names it (1.2.1)
#endif
    FILE* fp = pw.f;
    FileOut fo{ fp, 0, true };
    bool ok = false;
    if (j.doMark) {
        int max = cammark::maxGlyphs(j.w, j.h);
        if (max > static_cast<int>(sizeof(j.markText)) - 1) max = static_cast<int>(sizeof(j.markText)) - 1;
        cammark::fitText(j.markBoard, j.markWhen, j.markWho, max, j.markText, sizeof(j.markText));
    }
    // The correction's tables, in PSRAM beside the frame: 768 bytes, never a
    // second copy of the picture.
    uint8_t (*lut)[256] = static_cast<uint8_t (*)[256]>(plat::camAlloc(3 * 256));
    const bool fix = lut && tables(j, jpg, len, lut);
    MarkCtx mc{ {}, j.markText, false, j.w, j.h };
    PicCtx pc{ fix ? lut : nullptr, j.doMark ? &mc : nullptr };
    if (j.raw) {
        // No JPEG from the sensor: this is the encode, corrected, watermark
        // or not.
        camrules::ComSink sink(fileOut, &fo, j.comment);
        ok = plat::jpegRaw(jpg, j.w, j.h, j.jq, (fix || j.doMark) ? picRows : nullptr, &pc, comOut, &sink) &&
             fo.ok;
        j.marked = ok && j.doMark;
    } else if (j.doMark || fix) {
        // The sensor's own JPEG, decoded a strip at a time, corrected and
        // marked, and encoded again (the OV2640).
        camrules::ComSink sink(fileOut, &fo, j.comment);
        uint16_t w = 0, h = 0;
        ok = plat::jpegMark(jpg, len, j.jq, picRows, &pc, comOut, &sink, w, h) && fo.ok;
        j.marked = ok && j.doMark;
        if (!ok) {                                     // as it came rather than nothing
            static bool said = false;                  // once: on the host there is no codec at all
            if (!said) plat::log("camera: the photo could not be re-encoded; saving it as the sensor gave it");
            said = true;
            fclose(fp);
            fp = pw.f = disk::open(pw.tmp, "wb");
            fo = FileOut{ fp, 0, fp != nullptr };
        }
    }
    plat::camFree(lut);
    if (!ok && fp && !j.raw) {
        camrules::ComSink sink(fileOut, &fo, j.comment);
        ok = sink.put(jpg, len) && fo.ok;
    }
    pw.ok = ok && fp != nullptr;
    // Who took a caller's photo goes in its folder's FILES.BBS, as any file
    // is described. Not the board's own: their names say whose they are, and
    // a thousand-line FILES.BBS rewritten for every timed shot is card wear
    // and seconds of the card's time for nothing.
    if (!photos::fileAs(pw, j.rel, sizeof(j.rel), j.kind == K_CALLER ? j.desc : nullptr)) {
        fail(j, "the card would not take the photo");
        return;
    }
    j.bytes  = static_cast<uint32_t>(fo.written);
    j.msSave = plat::millis() - t0;
}

void worker(void*) {
    Job& j = g_job;
    uint32_t t0 = plat::millis();
    char photos[96];
    if (!photosDir(photos, sizeof(photos))) { fail(j, "no card in the slot"); return; }
    if (j.kind == K_SURVEY) {
        mkdir(photos, 0755);
        char tmp[160];
        snprintf(tmp, sizeof(tmp), "%s/%s", photos, camrules::kTmpName);
        remove(tmp);                                   // a photo a power cut interrupted
        if (j.probe) {
            // Once a boot, before anybody snaps: is there a sensor at all?
            // Brought up and straight down again, no frame, no flash. What
            // it finds is the camera badge on the directory (announce).
            char why[72] = "";
            const bool up = plat::camOpen(j.cam, why, sizeof(why));
            if (up) sensorSizes();
            plat::camClose();
            // A power-switched sensor that did not answer: once more after a
            // full off, as a snap does (re-review of eth.9). Still a survey.
            if (!up && !j.repowered && plat::camNoSensor()) {
                j.repowered = true;
                plat::log("camera: no sensor at start; once more after its power has been off");
                j.ph.store(PH_REPOWER);
                return;
            }
            g_sensor.store(up ? SENSOR_FOUND : SENSOR_MISSING);
            if (up) plat::log("camera: sensor %s found at start", plat::camSensor());
            else    plat::log("camera: no sensor at start: %s", why[0] ? why : "the camera would not start");
        }
        // Counting and pruning are the photo system's (photos::tick),
        // asked for when this camera starts providing Photos.
        j.msAll = plat::millis() - t0;
        j.stackFree = plat::taskStackFree();
        j.ph.store(PH_DONE);
        return;
    }
    size_t len = 0;
    uint8_t* jpg = shoot(j, len);
    if (!jpg) return;
    // The loop turns the flash off on Exposed and moves the job to Writing.
    // Waited for, so the flash is off before the card is written and the
    // caller is told "Developing..." however quick the write turns out to
    // be; not for ever, since the plugin may have been switched off.
    uint32_t waitFrom = plat::millis();
    while (j.ph.load() == PH_EXPOSED && plat::millis() - waitFrom < 2000) plat::taskSleep(5);
    save(j, photos, jpg, len);
    plat::camFree(jpg);
    if (j.ph.load() == PH_FAILED) return;
    // Filing it asked the photo system for a prune (photos::fileAs), which
    // runs as its own job on the runner after this one: every camera's
    // pictures are kept in bounds the same way (1.2.0-link.15).
    j.msAll = plat::millis() - t0;
    j.stackFree = plat::taskStackFree();
    j.ph.store(PH_DONE);
}

// ---------------------------------------------------------------------------
// The loop's side
// ---------------------------------------------------------------------------
// The worker is a job on the background runner since 1.1.2 (core/runner.h),
// whose task's stack is BBS_RUNNER_STACK: 8 KB, because encoding a raw frame
// (a GC0308's RGB565) and the survey after it left 2,008 of 6,144 free on the
// bench, and an overflow reboots the board.
constexpr uint32_t kWorkerStack = BBS_RUNNER_STACK;

// The camera's job on the runner. The camera's own phases (Job::ph) still
// carry the snap; this is only how the worker gets a task to run on, one
// job in the runner's queue like any other, and the runner's lock rather
// than the old one-global trampoline.
runner::Job g_run;

void runWork(runner::Job&) { worker(nullptr); }
// What a snap takes from internal RAM, the worker's own stack and its task
// block included: the loop's check before the worker is started, since the
// stack comes out of the same memory the camera's DMA block has to.
constexpr uint32_t kSnapInternal = plat::kCamInternal + kWorkerStack + 512;

// roomToSnap: whether internal RAM can take a snap now. The largest DMA
// block and the internal total both: the camera's DMA block has to be one
// piece, and the worker's stack and the driver's task come out of the same
// memory around it. A refusal is logged with the figures; the board's own
// shots (the timelapse) only the first of a run, so a board short of RAM
// does not log every interval.
bool roomToSnap(bool system) {
    static bool shortBefore = false;
    const uint32_t dma = plat::camDmaLargest(), internal = plat::camInternalFree();
    const bool ok = dma >= plat::kCamDmaBlock && internal >= kSnapInternal;
    if (!ok && (!system || !shortBefore))
        plat::log("camera: %s refused for memory: internal free %u of %u, largest DMA %u of %u",
                  system ? "a timed shot" : "a snap", static_cast<unsigned>(internal),
                  static_cast<unsigned>(kSnapInternal), static_cast<unsigned>(dma),
                  static_cast<unsigned>(plat::kCamDmaBlock));
    shortBefore = !ok;
    return ok;
}

// Busy until the runner has handed the job back too: the worker sets DONE
// on the camera's job a moment before it returns to the runner.
bool jobBusy() { return g_job.ph.load() != PH_IDLE || !runner::idle(g_run); }

void snapshotCfg(Job& j) {
    j.cam = plat::CamCfg();
    // The saved size, or the largest the sensor gives when it is more: said
    // once for each saved size and sensor, not at every snap.
    const uint8_t count = sizeCount();
    const uint8_t use   = campic::clampSize(g_set.size, count);
    j.savedSize = g_set.size;
    j.sizeGuess = !g_sizeFound.load();
    // Only once the sensor has said what it gives: before that the count is
    // the profile's list, and the worker sizes again after the bring-up.
    if (use != g_set.size && !j.sizeGuess) {
        static uint16_t said = 0xFFFF;
        const uint16_t now = static_cast<uint16_t>(g_set.size << 8 | count);
        if (said != now) {
            said = now;
            plat::log("camera: size %s is more than the %s gives; using %s",
                      campic::kSizes[g_set.size < campic::kSizeCount ? g_set.size : 0].word,
                      plat::camSensor()[0] ? plat::camSensor() : BBS_CAM_SENSOR, campic::kSizes[use].word);
        }
    }
    snprintf(j.sizeWord, sizeof(j.sizeWord), "%s", campic::kSizes[use].word);
    j.cam.size       = j.sizeWord;
    j.cam.quality    = g_set.quality;
    j.cam.flip       = g_set.flip;
    j.cam.mirror     = g_set.mirror;
    j.cam.bright     = g_set.bright;
    j.cam.contrast   = g_set.contrast;
    j.cam.saturation = g_set.sat;
    j.cam.exposure   = g_set.exposure;
    j.cam.wb         = g_set.wb;
    j.cam.effect     = g_set.effect;
    // The GC0308's settings its driver leaves out (camera_pic.h), written
    // by camOpen only when that is the sensor it finds.
    campic::Reg regs[6];
    const uint8_t nr = campic::gc0308Regs(g_set.bright, g_set.contrast, g_set.sat, g_set.exposure, regs);
    j.cam.regsPid = 0x9B;                              // GC0308_PID (esp32-camera sensor.h)
    j.cam.nRegs   = nr;
    for (uint8_t i = 0; i < nr; ++i) { j.cam.regs[i][0] = regs[i].reg; j.cam.regs[i][1] = regs[i].val; }
    j.levels = g_set.levels;
    j.gammaT = campic::gammaTenths(g_set.gamma);
    j.jq = campic::reencodeQuality(g_set.quality);      // 90 at the shipped 10
}

// postJob: the job onto the runner, or false (and idle) when it would not
// start. Once a held timed shot, which is tried again every second (code
// review of dev.3): unthrottled, a runner that would not start put a line on
// the console every second for a minute.
bool postJob(Job& j) {
    j.ph.store(PH_WORKING);
    g_run.work = runWork;
    g_run.name = "camera";
    if (runner::post(g_run)) return true;
    j.ph.store(PH_IDLE);
    const bool retry = j.kind == K_SYSTEM && g_tlHeldAt;
    if (!retry || !g_tlPostSaid) plat::log("camera: the worker would not start");
    if (retry) g_tlPostSaid = true;
    return false;
}

bool startJob(uint8_t kind, uint32_t now) {
    Job& j = g_job;
    j.kind = kind;
    j.repowered = false;
    j.err[0] = '\0';
    j.bytes = 0; j.w = j.h = 0; j.marked = false; j.raw = false;
    j.msUp = j.msShot = j.msSave = j.msAll = 0;
    j.msFix = 0; j.settleFrames = 0; j.meterA = j.meterB = 0; j.meterKind = 0; j.fixed = false;
    j.srcBytes = 0; j.qUsed = 0;
    j.freeUp = j.dmaUp = 0;
    j.startedAt = j.phaseAt = j.spinAt = now;
    j.flashOn = j.flashOwn = j.flashDark = false;
    // roomToSnap walks the heap, so only while the answer is still unknown:
    // once a boot, in practice.
    j.probe = kind == K_SURVEY && g_sensor.load() == SENSOR_UNKNOWN && roomToSnap(true);
    j.flashMode = g_set.flash;
    j.flashPin  = g_set.flashPin;
    j.flashLead = g_set.lead;
    snapshotCfg(j);
    // The camera's supply still has its off time to run (a board whose PWDN
    // line is a power switch): held in its own phase, posted by tick. Not a
    // survey that only tidies the card (1.3.0): it never starts the sensor,
    // and held it kept the camera "in use by the board" for the whole off
    // time after a CONFIG save.
    if ((kind != K_SURVEY || j.probe) && plat::camPowerWaitMs()) {
        j.ph.store(PH_HOLDING);
        return true;
    }
    return postJob(j);
}

// Local time and the photo's texts.
bool localNow(struct tm& t) {
    if (!clk::valid()) return false;
    time_t e = static_cast<time_t>(clk::epoch());
    localtime_r(&e, &t);
    return true;
}

void texts(Job& j, const struct tm& t, const char* who) {
    const SysConfig& c = syscfg::get();
    char when[20];
    strftime(when, sizeof(when), "%Y-%m-%d %H:%M", &t);
    char full[24];
    strftime(full, sizeof(full), "%Y-%m-%d %H:%M:%S", &t);
    // UTF-8, micro sign and all (1.1.1): a JPEG comment is bytes, and every
    // viewer that shows one reads UTF-8.
    snprintf(j.comment, sizeof(j.comment), "%s: %s, %s %s. %s %s",
             c.boardName[0] ? c.boardName : BBS_NAME, full,
             j.kind == K_CALLER ? "snapped by" : "taken by the board,", who, BBS_NAME,
             BBS_VERSION_SHOWN);
    if (j.kind == K_CALLER) snprintf(j.desc, sizeof(j.desc), "Taken by %s", who);
    else                    snprintf(j.desc, sizeof(j.desc), "Taken by the board (%s)", who);
    j.doMark = g_set.mark;
    j.markText[0] = '\0';
    if (j.doMark) {
        // Fitted in save(), to the frame the sensor actually gave: a sensor
        // brings a size it cannot do down to its largest.
        cammark::toFont(c.boardName, j.markBoard, sizeof(j.markBoard));
        cammark::toFont(who, j.markWho, sizeof(j.markWho));
        snprintf(j.markWhen, sizeof(j.markWhen), "%s", when);
    }
}

// flashLight: the light itself, pin or pixel, from the loop (the pins and
// the pixels are the loop's to drive).
void flashLight(Job& j, bool on) {
    if (j.flashMode == FLASH_PIN) {
        plat::pinOut(j.flashPin, on);
    } else if (j.flashMode == FLASH_PIXEL) {
        if (on) {
            j.flashOwn = !lights::flash(true);
            if (j.flashOwn && j.flashPin >= 0 && plat::pixelsBegin(0, j.flashPin, 1)) {
                const uint8_t white[3] = { 255, 255, 255 };
                plat::pixelsShow(0, white, 1);
            } else {
                j.flashOwn = false;
            }
        } else {
            lights::flash(false);
            if (j.flashOwn) plat::pixelsEnd(0);
            j.flashOwn = false;
        }
    }
}

// flashSet: the flash on or off for the exposure. In silent mode it is "on"
// but dark (flashDark): the job runs exactly as it would, with no lead, and
// the photo is taken without it (Rob: silent means no lights anywhere).
void flashSet(Job& j, bool on) {
    if (on == j.flashOn) return;
    j.flashOn = on;
    if (on && board::silent()) { j.flashDark = true; return; }
    if (!on && j.flashDark)    { j.flashDark = false; return; }
    flashLight(j, on);
}

// flashQuiet: silent mode starting while the flash is lit puts it out at
// once rather than at the end of the exposure. Asked every tick it is on.
void flashQuiet(Job& j) {
    if (!j.flashOn || j.flashDark || !board::silent()) return;
    flashLight(j, false);
    j.flashDark = true;
}

Session* waiter() {
    Job& j = g_job;
    if (!j.waiting || j.node == 0xFF) return nullptr;
    Session* s = nullptr;
    struct Find { uint8_t id; Session** out; } f{ j.node, &s };
    Bbs::instance().eachSession([](void* ctx, Session& x) {
        Find* ff = static_cast<Find*>(ctx);
        if (x.id == ff->id && x.loggedIn) *ff->out = &x;
    }, &f);
    if (!s || !Bbs::instance().owns(*s, g_index)) return nullptr;
    return s;
}

// spinTo: one frame of the caller's spinner, onto an empty line out, so a
// slow terminal spins slower rather than queueing frames.
void spinTo(Session& s, uint32_t now) {
    Job& j = g_job;
    if (static_cast<int32_t>(now - j.spinAt) < 0 || !s.tl.empty()) return;
    s.term.left(s.tl, 1);
    s.term.color(s.tl, Color::Yellow);
    fx::spinFrame(s.term, s.tl, fx::Spin::Line, ++j.spin);
    j.spinAt = now + 150;
}

void say(Session& s, Color c, const char* text) {
    s.term.color(s.tl, c);
    s.term.text(s.tl, text);
}

void notifyStaff(uint8_t fromNode) {
    struct Ctx { uint8_t from; } c{ fromNode };
    Bbs::instance().eachSession([](void* ctx, Session& x) {
        const Ctx* cc = static_cast<const Ctx*>(ctx);
        if (!x.loggedIn || x.id == cc->from || !plugins::mayUse(x, PlugLevel::Staff)) return;
        char msg[48];
        snprintf(msg, sizeof(msg), "Node %u took a photo.", static_cast<unsigned>(cc->from));
        Bbs::instance().notify(x, msg);
    }, &c);
}

// finish: the job is over; tell whoever is waiting and go idle.
void finish(uint32_t now) {
    Job& j = g_job;
    const bool ok = j.ph.load() == PH_DONE;
    sizeChoicesNow();                                  // the sensor may have said its sizes
    flashSet(j, false);
    if (ok) {
        if (j.kind != K_SURVEY) {
            snprintf(g_last, sizeof(g_last), "%.111s", j.rel);
            snprintf(g_lastBy, sizeof(g_lastBy), "%.21s", j.kind == K_CALLER ? j.handle : "the board");
            g_lastAt = clk::epoch();
            // Two lines: plat::log keeps 160 characters, and one line cut
            // the memory figures off the end.
            // What pruning removed is the photo system's own line now.
            plat::log("camera: %s %ux%u %u bytes%s, up %u ms, shot %u ms, saved %u ms, all %u ms",
                      j.rel, static_cast<unsigned>(j.w), static_cast<unsigned>(j.h),
                      static_cast<unsigned>(j.bytes), j.marked ? " marked" : "",
                      static_cast<unsigned>(j.msUp), static_cast<unsigned>(j.msShot),
                      static_cast<unsigned>(j.msSave), static_cast<unsigned>(j.msAll));
            plat::log("camera: worker stack %u free; internal %u free and largest DMA %u with the camera "
                      "up, largest DMA %u now",
                      static_cast<unsigned>(j.stackFree), static_cast<unsigned>(j.freeUp),
                      static_cast<unsigned>(j.dmaUp), static_cast<unsigned>(plat::camDmaLargest()));
            char luma[48] = "";
            if (j.meterKind == plat::CAM_METER_LUMA)
                snprintf(luma, sizeof(luma), " (average %u, aiming at %u)",
                         static_cast<unsigned>(j.meterA), static_cast<unsigned>(j.meterB));
            else if (j.meterKind == plat::CAM_METER_EXPOSURE)
                snprintf(luma, sizeof(luma), " (exposure %u, gain %u)",
                         static_cast<unsigned>(j.meterA), static_cast<unsigned>(j.meterB));
            if (!j.raw && j.srcBytes)
                plat::log("camera: the sensor's JPEG %u bytes at quality %u; saved %u bytes, %s %u",
                          static_cast<unsigned>(j.srcBytes), static_cast<unsigned>(j.qUsed),
                          static_cast<unsigned>(j.bytes),
                          j.marked || j.fixed ? "encoded again at" : "as it came, not", static_cast<unsigned>(j.jq));
            plat::log("camera: settled after %u frames%s; levels %u-%u %u-%u %u-%u, gamma %u.%u, "
                      "%s, %u ms",
                      static_cast<unsigned>(j.settleFrames), luma,
                      static_cast<unsigned>(j.lo[0]), static_cast<unsigned>(j.hi[0]),
                      static_cast<unsigned>(j.lo[1]), static_cast<unsigned>(j.hi[1]),
                      static_cast<unsigned>(j.lo[2]), static_cast<unsigned>(j.hi[2]),
                      static_cast<unsigned>(j.gammaT / 10), static_cast<unsigned>(j.gammaT % 10),
                      j.fixed ? "corrected" : "as it came", static_cast<unsigned>(j.msFix));
        }
    } else {
        plat::log("camera: %s failed: %s", j.kind == K_SURVEY ? "survey" : j.rel, j.err);
    }

    Session* s = waiter();
    const uint8_t kind = j.kind, node = j.node;
    // The held timed shot (tlHeld): filed, or refused for anything but
    // memory, and the hold is done. Refused for memory (the largest block,
    // which the counter could not see), it stays while inside its bound,
    // weighs the heap at its next try, and a slot that runs out is said once
    // by tlHeld ("waited ... and was not taken").
    if (kind == K_SYSTEM && g_tlInFlight) {
        g_tlInFlight = false;
        if (!ok && strstr(j.err, "memory")) g_tlWalked = 0;
        else                                g_tlHeldAt = 0;
    }
    j.node = 0xFF;
    j.waiting = false;
    j.ph.store(PH_IDLE);
    if (kind == K_CALLER && ok) notifyStaff(node);
    if (!s) return;

    Bbs& b = Bbs::instance();
    s->term.left(s->tl, 1);
    s->term.text(s->tl, " ");
    s->term.cursor(s->tl, true);
    s->term.nl(s->tl);
    char buf[160];
    if (!ok) {
        snprintf(buf, sizeof(buf), "No photo: %.71s.", j.err);
        say(*s, Color::LightRed, buf);
        b.release(*s);
        return;
    }
    snprintf(buf, sizeof(buf), "Photo saved: %.111s (FILES, area 12)", j.rel);
    // At 40 the area goes on a line of its own, so the name is never cut.
    if (strlen(buf) > b.rowWidth(*s)) snprintf(buf, sizeof(buf), "Photo saved: %.111s", j.rel);
    say(*s, Color::LightGreen, buf);
    s->term.nl(s->tl);
    if (!strstr(buf, "area 12")) {
        say(*s, Color::Grey, "It is in FILES, area 12.");
        s->term.nl(s->tl);
    }
    const uint8_t fi = plugins::indexOf("files");
    const bool filesOn = fi != 0xFF && plugins::running(fi);
    camrules::Offer o = camrules::offerFor(true, true, filesOn && plugins::mayUse(*s, g_set.photos),
                                           claims::held(claims::Res::Transfer));
    if (o == camrules::Offer::Ask && g_offer && s->id < kSlots) {
        snprintf(g_offer[s->id].rel, sizeof(g_offer[0].rel), "%.111s", j.rel);
        // 40 wide with its space, which wraps a 40-column screen.
        say(*s, Color::Cyan, b.rowWidth(*s) < 48 ? "Download it now? [Y]es [X]modem [N]o "
                                                  : "Download it now?  [Y]es  [X]modem  [N]o ");
        s->term.color(s->tl, Color::White);
        s->ownerData = 1;                               // awaiting the answer
        return;
    }
    if (o == camrules::Offer::Busy)
        say(*s, Color::Grey, "Somebody is transferring right now: it is in FILES, area 12.");
    else
        say(*s, Color::Grey, "It is kept in the Photos area.");
    b.release(*s);
    (void)now;
}

// ---------------------------------------------------------------------------
// tlHeld: the timed shot that is due, tried once a second until it is taken
// or its wait is over (g_tlHeldAt, 1.2.1). snapSystem says no for memory, a
// job already running, a card under its floor; each is worth a second look
// a second later, and none of them is worth losing the slot's picture over.
// ---------------------------------------------------------------------------
bool snapTimed(bool walk);                             // below, with snapSystem

void tlHeld(uint32_t now) {
    if (g_tlInFlight) return;                           // on the worker: finish() says
    // The timelapse turned off (CAMERA SET tl 0, which is live) while a shot
    // was held: the shot goes with it (code review of dev.3).
    if (!g_set.tlEvery) { g_tlHeldAt = 0; return; }
    if (now < kTlSettleMs) return;                      // the board is still coming up
    // The wait is counted from when the shot could first be tried: a shot
    // due in the first seconds waits out the start-up, then its minute.
    const uint32_t from  = g_tlHeldAt < kTlSettleMs ? kTlSettleMs : g_tlHeldAt;
    const uint32_t held  = now - from;
    uint32_t bound = static_cast<uint32_t>(g_set.tlEvery) * 500u;   // half the interval
    if (!bound || bound > kTlHoldMs) bound = kTlHoldMs;
    if (held > bound) {
        plat::log("camera: a timed shot waited %u s and was not taken",
                  static_cast<unsigned>(held / 1000u));
        g_tlHeldAt = 0;
        return;
    }
    const uint8_t sec = static_cast<uint8_t>(held / 1000u > 250u ? 250u : held / 1000u);
    if (g_tlTried && sec + 1u <= g_tlTried) return;     // once a second
    // The first try weighs the heap as every timed shot did before 1.2.1
    // (roomToSnap: the largest free block, a walk of the heap). A retry
    // must not walk it once a second from the loop (the 0.19.2 heapWatch
    // shape, code review of dev.3), so it weighs it again only every 5 s of
    // the wait, or after the worker refused for memory, and asks the free
    // counter in between; the worker's bring-up checks the largest block, as
    // it does for every snap. A counter that passes over a fragmented heap
    // costs one refused job, and finish() keeps the hold (dev.5).
    const bool walk = !g_tlWalked || sec + 1u >= g_tlWalked + 5u;
    g_tlTried = static_cast<uint8_t>(sec + 1u);
    if (walk) g_tlWalked = static_cast<uint8_t>(sec + 1u);
    if (snapTimed(walk)) g_tlInFlight = true;          // the hold goes when it is filed
}

// ---------------------------------------------------------------------------
// tick: every 20 ms (PF_FAST). Moves the job on, drives the flash and the
// spinner, and starts the timed shots and the survey at start. Never waits.
// ---------------------------------------------------------------------------
void tick(uint32_t now) {
    Job& j = g_job;
    if (runner::done(g_run)) runner::collect(g_run);   // the worker has returned
    const uint8_t ph = j.ph.load();
    if (ph == PH_IDLE) {
        // The last job may be idle to the camera and still returning on the
        // runner: a start now would be refused, and the survey's wish with
        // it (code review, 1.1.2). Next tick.
        if (!runner::idle(g_run)) return;
        struct tm t;
        bool clock = localNow(t);
        if (g_surveyWanted && plat::sdBase()[0]) {
            g_surveyWanted = false;
            startJob(K_SURVEY, now);
            return;
        }
        // The daily count and prune are the photo system's (photos::tick).
        if (clock) {
            uint32_t local = static_cast<uint32_t>(t.tm_hour * 3600 + t.tm_min * 60 + t.tm_sec) +
                             static_cast<uint32_t>(t.tm_yday) * camrules::kDay;
            if (camrules::tlDue(local, g_set.tlEvery, g_tlSlot, g_tlPrimed)) {
                if (g_tlHeldAt) plat::log("camera: a timed shot was not taken before the next was due");
                g_tlHeldAt = now ? now : 1;
                g_tlTried  = 0;
                g_tlPostSaid = false;
                g_tlWalked   = 0;
            }
        }
        if (g_tlHeldAt) tlHeld(now);
        return;
    }

    // The power switch's off time (1.2.1-eth.9): the job is posted once it
    // has run, with the spinner going meanwhile (spinTo below). A retry the
    // worker asked for waits for the worker to have returned, then the same.
    if (ph == PH_REPOWER) {
        if (runner::idle(g_run)) j.ph.store(PH_HOLDING);
    } else if (ph == PH_HOLDING) {
        if (runner::idle(g_run) && !plat::camPowerWaitMs() && !postJob(j)) {
            // A timed shot goes back to its hold, tried again each second,
            // as startJob's own refusal leaves it; a caller is told.
            if (j.kind == K_SYSTEM) g_tlInFlight = false;
            else fail(j, "the camera's worker would not start");
        }
    }

    Session* s = waiter();
    flashQuiet(j);                                      // silent mode, from Ready through Go
    if (ph == PH_READY) {
        if (!j.flashOn) {
            flashSet(j, true);
            j.phaseAt = now;
            if (s && (s->term.isAnsi() || s->term.isPet())) {   // the shutter: one reverse cell
                s->term.left(s->tl, 1);
                s->term.reverse(s->tl, true);
                s->term.text(s->tl, " ");
                s->term.reverse(s->tl, false);
                j.spinAt = now + 150;
            }
        }
        // The lead, and for a pixel one lights frame (20 ms) to reach it.
        // None for a flash that is dark: there is nothing to lead with.
        uint32_t lead = j.flashMode == FLASH_OFF || j.flashDark
                        ? 0 : j.flashLead + (j.flashMode == FLASH_PIXEL ? 40u : 0u);
        // Compared and swapped: the worker never moves past Ready on its
        // own but for its timeout, and a blind store must not undo it.
        uint8_t want = PH_READY;
        if (now - j.phaseAt >= lead) j.ph.compare_exchange_strong(want, PH_GO);
    } else if (ph == PH_EXPOSED) {
        flashSet(j, false);
        uint8_t want = PH_EXPOSED;
        j.ph.compare_exchange_strong(want, PH_WRITING);
        if (s) {                                        // "* Developing... /"
            s->term.left(s->tl, 1);
            say(*s, Color::LightGreen, "*");
            say(*s, Color::Grey, " Developing... ");
            s->term.color(s->tl, Color::Yellow);
            fx::spinFrame(s->term, s->tl, fx::Spin::Line, j.spin);
            j.spinAt = now + 150;
        }
    } else if (ph == PH_DONE || ph == PH_FAILED) {
        finish(now);
        return;
    }
    if (s) spinTo(*s, now);
}

// ---------------------------------------------------------------------------
// SNAPSHOT
// ---------------------------------------------------------------------------
void refuse(Bbs& b, Session& s, const char* why) {
    say(s, Color::LightRed, why);
    b.prompt(s);
}

void cmdSnapshot(Bbs& b, Session& s, const char*, uint32_t now) {
    if (!g_running || !plat::sdBase()[0]) { refuse(b, s, "The camera needs the SD card in."); return; }
    if (!plugins::mayUse(s, g_set.snap)) { refuse(b, s, "Taking photos is not open to you here."); return; }
    if (!clk::valid()) { refuse(b, s, "The board's clock is not set yet, and a photo is named by it."); return; }
    const uint32_t epoch = clk::epoch();
    const bool sysop = plugins::mayUse(s, PlugLevel::Sysop);
    photos::Budget v;
    if (!sysop) {
        v = verdictFor(s, epoch);
        if (!v.ok) {
            char at[8], buf[96];
            clk::fmtEpoch(at, sizeof(at), "%H:%M", v.nextAt);
            snprintf(buf, sizeof(buf), "That is %u %s; the next one is allowed at %s.",
                     static_cast<unsigned>(v.byDay ? v.perDay : v.perHour),
                     v.byDay ? "today" : "this hour", at);
            refuse(b, s, buf);
            return;
        }
    }
    if (photos::tally().known && !photos::tally().floorMet) {
        photos::pruneSoon();                           // count again: space may have been freed
        refuse(b, s, "The card is too full for another photo.");
        return;
    }
    if (jobBusy()) {
        // One snapshot at a time (Rob, 2026-09-26), and who has it, in the
        // room's voice: "--> Camera in use by node 3, try again in a minute".
        // The board's own shots (the timelapse, the daily count) have no
        // node. Nor is a hidden or lurking sysop's named to a caller
        // (1.3.0): it told them somebody was on a line WHO shows as free;
        // nor a caller's who has hung up, whose line may be somebody else's.
        // Wrapped at a word on a narrow terminal.
        char why[64], row[64];
        const Session* by = waiter();
        if (by && g_job.kind == K_CALLER && (s.perms || (by->visible && !by->lurk)))
            snprintf(why, sizeof(why), "Camera in use by node %u, try again in a minute",
                     static_cast<unsigned>(g_job.node));
        else
            snprintf(why, sizeof(why), "Camera in use by the board, try again in a minute");
        const uint8_t w = static_cast<uint8_t>(b.rowWidth(s) > 4 ? b.rowWidth(s) - 4 : 36);
        bool first = true;
        for (const char* q = bbsu::wrap(why, row, sizeof(row), w); ; q = bbsu::wrap(q, row, sizeof(row), w)) {
            say(s, Color::Cyan, first ? "--> " : "    ");
            say(s, Color::Yellow, row);
            s.term.nl(s.tl);
            first = false;
            if (!q || !*q) break;
        }
        b.prompt(s);
        return;
    }
    if (!roomToSnap(false)) {
        refuse(b, s, "The camera needs memory the board is using. Try in a minute.");
        return;
    }
    struct tm t;
    localNow(t);
    Job& j = g_job;
    j.kind = K_CALLER;
    if (!camrules::callerName(g_set.names, t, s.user, s.guest, j.rel, sizeof(j.rel))) {
        refuse(b, s, "That photo's name would be too long.");
        return;
    }
    snprintf(j.handle, sizeof(j.handle), "%s%s", s.guest ? "*" : "", s.user);
    texts(j, t, j.handle);
    if (!b.own(s, g_index)) { b.prompt(s); return; }
    b.setDoing(s, "SNAPSHOT");
    s.ownerData = 0;
    j.node    = s.id;
    j.waiting = true;
    if (!startJob(K_CALLER, now)) {
        j.waiting = false;
        say(s, Color::LightRed, "The camera would not start.");
        b.release(s);
        return;
    }
    if (!sysop) {
        recordFor(s, epoch);
        char buf[80];
        snprintf(buf, sizeof(buf), b.rowWidth(s) < 48 ? "Snapshot %u/%u this hour, %u/%u today." : "Snapshot %u of %u this hour, %u of %u today.",
                 static_cast<unsigned>(v.hour + 1), static_cast<unsigned>(v.perHour),
                 static_cast<unsigned>(v.day + 1), static_cast<unsigned>(v.perDay));
        say(s, Color::Grey, buf);
        s.term.nl(s.tl);
    }
    // The spinner, then "Developing...", then the result: no countdown and
    // nothing to smile for (Rob: a caller is not in front of the camera).
    s.term.cursor(s.tl, false);
    s.term.color(s.tl, Color::Yellow);
    fx::spinFrame(s.term, s.tl, fx::Spin::Line, 0);
}

// onKey: the download question, and nothing else: the keys a caller types
// while the photo is being taken are ignored.
void onKey(Session& s, int k, uint32_t now) {
    Bbs& b = Bbs::instance();
    if (s.ownerData != 1) return;
    s.ownerData = 0;
    s.term.cursor(s.tl, true);
    s.term.nl(s.tl);
    if (k == 'y' || k == 'Y' || k == 'x' || k == 'X') {
        char rel[112] = "";
        if (g_offer && s.id < kSlots) snprintf(rel, sizeof(rel), "%s", g_offer[s.id].rel);
        b.release(s);
        if (!files::sendPhoto(b, s, rel, k == 'x' || k == 'X', now)) b.prompt(s);
        return;
    }
    say(s, Color::Grey, "It is kept in the Photos area.");
    b.release(s);
}

void onLogoff(Session& s) {
    if (g_job.node == s.id) g_job.waiting = false;     // the photo is still saved and counted
}

void onLogin(Session& s) {
    if (!g_running) return;
    if (g_set.snap >= PlugLevel::Staff) return;
    s.term.nl(s.tl);
    s.term.color(s.tl, Color::Grey);
    s.term.text(s.tl, "This board has a camera callers can use.");
    s.term.nl(s.tl);
    if (g_set.tlEvery) {
        s.term.text(s.tl, "It also takes a photo of its own on a timer.");
        s.term.nl(s.tl);
    }
    s.term.reset(s.tl);
}

// ---------------------------------------------------------------------------
// CAMERA: what is stored, for staff; CAMERA SET for the admin level
// ---------------------------------------------------------------------------
void mb(char* out, size_t n, uint64_t bytes) {
    if (bytes >= 10ull * 1024 * 1024 * 1024) snprintf(out, n, "%u GB", static_cast<unsigned>(bytes >> 30));
    else snprintf(out, n, "%u MB", static_cast<unsigned>(bytes >> 20));
}

void cmdCamera(Bbs& b, Session& s, const char* arg, uint32_t) {
    while (*arg == ' ') ++arg;
    char buf[112];
    if (!strncasecmp(arg, "SET", 3) && (arg[3] == ' ' || !arg[3])) {
        if (!plugins::mayUse(s, plugins::levelFor(g_index, 2))) { refuse(b, s, "CAMERA SET is for the sysop."); return; }
        const char* p = arg + 3;
        while (*p == ' ') ++p;
        char key[24] = {};
        size_t k = 0;
        while (*p && *p != ' ' && k + 1 < sizeof(key)) key[k++] = *p++;
        while (*p == ' ') ++p;
        Settings trial = g_set;
        // Retention moved to the photo system (1.2.0): written here it would
        // be a line CONFIG photos overrides and then deletes.
        if (syscfg::photoOldKey(key)) { refuse(b, s, "That is CONFIG photos now, for every camera."); return; }
        // A pin goes through CONFIG's check of what else holds it (1.3.0):
        // set from here it could take the card's or the lights', live. The
        // mode too, since only a pixel may share the lights' pin.
        if (!strcmp(key, "flash_pin") || (!strcmp(key, "flash_mode") && !strcasecmp(p, "pin"))) {
            refuse(b, s, "Set the flash pin in CONFIG camera.");
            return;
        }
        if (!key[0] || !apply(trial, key, p, true)) { refuse(b, s, "CAMERA SET <key> <value>: not a value the camera takes."); return; }
        syscfg::KeyVal kv{ key, p };
        char err[64] = "";
        if (!syscfg::write(&kv, 1, "plugin:camera", err, sizeof(err))) { refuse(b, s, err[0] ? err : "Not written."); return; }
        trial.tlEvery = static_cast<uint32_t>(trial.tlMin) * 60u + trial.tlSec;
        if (trial.tlEvery > camrules::kTlMax) trial.tlEvery = camrules::kTlMax;
        if (trial.tlEvery && trial.tlEvery < camrules::kTlMin) trial.tlEvery = camrules::kTlMin;
        g_set = trial;
        snprintf(buf, sizeof(buf), "Set %s = %s, live now.", key, p);
        say(s, Color::LightGreen, buf);
        b.prompt(s);
        return;
    }
    b.rowTitle(s, "CAMERA");
    {
        // The sensor by name once a bring-up has found one: "not found"
        // and "not looked for yet" are different evenings.
        const uint8_t count = sizeCount();
        const uint8_t use   = campic::clampSize(g_set.size, count);
        const uint8_t sen   = g_sensor.load();
        if (sen == SENSOR_FOUND)
            snprintf(buf, sizeof(buf), "Sensor %s, up to %s", plat::camSensor(),
                     campic::kSizes[count ? count - 1 : 0].word);
        else if (sen == SENSOR_MISSING)
            snprintf(buf, sizeof(buf), "No sensor found (%s as shipped)", BBS_CAM_SENSOR);
        else
            snprintf(buf, sizeof(buf), "Sensor not looked for yet (%s as shipped)", BBS_CAM_SENSOR);
        b.rowText(s, sen == SENSOR_MISSING ? Color::LightRed : Color::White, buf);
        char saved[16] = "";
        if (use != g_set.size)
            snprintf(saved, sizeof(saved), " (saved %s)",
                     campic::kSizes[g_set.size < campic::kSizeCount ? g_set.size : 0].word);
        snprintf(buf, sizeof(buf), "Size %s%s, quality %u%s", campic::kSizes[use].word, saved,
                 static_cast<unsigned>(g_set.quality), g_set.mark ? ", watermarked" : "");
        b.rowText(s, Color::White, buf);
        char gw[8] = "1.0";
        wordAt(campic::kGammas, g_set.gamma, gw, sizeof(gw));
        snprintf(buf, sizeof(buf), "Levels %s, gamma %s", g_set.levels ? "auto" : "off", gw);
    }
    b.rowText(s, Color::White, buf);
    // What the photo system's last prune counted: every camera's photos.
    const photos::Tally& st = photos::tally();
    if (!st.known) {
        b.rowText(s, Color::Grey, jobBusy() || photos::pruning() ? "Counting the photos on the card..." : "No count yet.");
    } else {
        char cb[16], sb[16], fb[16], fl[16];
        mb(cb, sizeof(cb), st.callerBytes);
        mb(sb, sizeof(sb), st.systemBytes);
        mb(fb, sizeof(fb), st.cardFree);
        mb(fl, sizeof(fl), st.floor);
        snprintf(buf, sizeof(buf), "Photos %u (%s), timed %u (%s)", static_cast<unsigned>(st.callers), cb,
                 static_cast<unsigned>(st.system), sb);
        b.rowText(s, Color::White, buf);
        if (st.oldest) {
            // The key is YYYYMMDDhhmmss; its date half fits 32 bits, and it
            // has to: the board's printf is newlib nano (1.1.2), which has
            // no %ll and would print "lu" and shift every argument after it.
            unsigned d = static_cast<unsigned>(st.oldest / 1000000ull);
            snprintf(buf, sizeof(buf), "Oldest kept %04u-%02u-%02u", d / 10000, (d / 100) % 100, d % 100);
            b.rowText(s, Color::White, buf);
        }
        snprintf(buf, sizeof(buf), "Card free %s, floor %s%s", fb, fl, st.floorMet ? "" : " (UNDER)");
        b.rowText(s, st.floorMet ? Color::White : Color::LightRed, buf);
    }
    if (g_last[0]) {
        char at[20];
        clk::fmtEpoch(at, sizeof(at), "%Y-%m-%d %H:%M", g_lastAt);
        snprintf(buf, sizeof(buf), "Last %s by %s", at, g_lastBy);
        b.rowText(s, Color::White, buf);
        b.rowText(s, Color::Grey, g_last);
    }
    if (g_set.tlEvery) {
        snprintf(buf, sizeof(buf), "Timelapse every %u s, kept %u days", static_cast<unsigned>(g_set.tlEvery),
                 static_cast<unsigned>(g_set.tlKeep));
        b.rowText(s, Color::White, buf);
    }
    if (!plugins::mayUse(s, PlugLevel::Sysop)) {
        photos::Budget v = verdictFor(s, clk::epoch());
        snprintf(buf, sizeof(buf), "You: %u this hour, %u today", static_cast<unsigned>(v.hour),
                 static_cast<unsigned>(v.day));
        b.rowText(s, Color::Grey, buf);
    }
    b.rowRule(s);
    b.prompt(s);
}

// ---------------------------------------------------------------------------
// This camera in the board's list (1.2.0, photos.h): SNAPSHOT and CAMERA are
// the core's now, one pair for every camera. The levels the plugin's own
// command table used to apply (read for SNAPSHOT, write for CAMERA) are
// checked here instead.
// ---------------------------------------------------------------------------
bool camUp(void*) { return camera::running(); }
bool camBusy(void*) { return camera::busy(); }

void camSnap(void*, Bbs& b, Session& s, uint32_t now) {
    if (!plugins::mayUse(s, plugins::levelFor(g_index, 0))) { refuse(b, s, "Taking photos is not open to you here."); return; }
    cmdSnapshot(b, s, "", now);
}

const char* status();

void camLine(void*, char* out, size_t n) {
    const char* st = status();
    snprintf(out, n, "%s", st ? st : "");
}

void camCommand(void*, Bbs& b, Session& s, const char* arg, uint32_t now) {
    if (!plugins::mayUse(s, plugins::levelFor(g_index, 1))) { refuse(b, s, "The camera's details are for staff."); return; }
    cmdCamera(b, s, arg, now);
}

const photos::Camera kCam = { "camera", 0, nullptr, camUp, camBusy, camSnap, camLine, camCommand };

// This camera as a provider of the Photos area (photos.h): the file areas
// ask photos::present and photos::levels, not the camera, so a satellite's
// pictures and this camera's share one area at the more open of the two
// cameras' levels.
bool provRunning() { return camera::running(); }
void provLevels(PlugLevel& see, PlugLevel& rm) { camera::photosLevels(see, rm); }
const photos::Provider kProv = { "camera", provRunning, provLevels };

// ---------------------------------------------------------------------------
// CONFIG camera. Labels are 9 characters at 40 columns; the wide ones for
// 80 are the plan's wording.
// ---------------------------------------------------------------------------
constexpr PluginSetting kSettings[] = {
    { "snap",      "Snap",      PS_CYCLE, 0, 0, 6, "Who may take a photo.", kLevels,
      "Who may take a photo" },
    { "photos",    "Photos",    PS_CYCLE, 0, 0, 6, "Who may see and download photos.", kLevels,
      "Who may see photos" },
    // The choices follow the sensor the last bring-up found (g_sizeChoices).
    { "size",      "Size",      PS_CYCLE, 0, 0, 5, "What the sensor gives, to its largest.",
      g_sizeChoices, "Resolution" },
    // One direction on every sensor: the OV2640's own JPEG takes it as is,
    // and every re-encode (the GC0308's, the watermark's) is 100 minus it.
    { "quality",   "Quality",   PS_NUM,   4, 40, 2, "Lower: sharper, bigger. 10-12 is good.", nullptr,
      "JPEG quality", "4 to 40, lower is sharper and bigger; 10-12 suggested. Same on every sensor." },
    { "names",     "Names",     PS_CYCLE, 0, 0, 12, "SNAP-date, with handle, or by handle.",
      camrules::kSchemes, "Name snaps" },
    { "watermark", "Watermark", PS_YESNO, 0, 0, 3, "Board, date and who, in a corner.", nullptr,
      "Watermark" },
    // keep, max and floor, and tl_keep and tl_max below, are CONFIG photos'
    // since 1.2.0 (photos_keep and the rest): retention is the photo
    // system's, a camera sat's photos included. apply() still reads them, as
    // syscfg does, for a file written before.
    { "flash",     "Flash",     PS_PAGE,  0, 0, 12, "The light for a photo.", nullptr, "Flash" },
    { "tl",        "Timelapse", PS_PAGE,  0, 0, 16, "A photo every so often.", nullptr, "Timelapse" },
    { "pic",       "Picture",   PS_PAGE,  0, 0, 12, "Levels, brightness, colour, turn.", nullptr, "Picture settings" },

    // The flash's page
    { "flash_mode", "Mode",     PS_CYCLE, 0, 0, 5, "off, a pixel, or a pin driven high.", kFlashes,
      "Flash", "pixel: a WS2812 goes white. pin: the pin goes high (an LED, a relay, a flash)." },
    { "flash_pin",  "Pin",      PS_PIN,  -1, BBS_GPIO_OUT_MAX, 2, "-1 for none.", nullptr, "Flash pin" },
    { "flash_lead", "Lead ms",  PS_NUM,   0, 1000, 4, "On this long before the shot.", nullptr,
      "Flash lead (ms)" },

    // The timelapse's page
    // Minutes and seconds rather than one figure: a form's number stops at
    // 65,535 and a day is 86,400 seconds. Both 0 is off; under 10 s is 10.
    { "tl_min",    "Every min", PS_NUM,   0, 1440, 4, "Minutes; 1440 is a day. 0 0 is off.", nullptr,
      "Every (minutes)", "Minutes between the board's own photos, with the seconds below. Both 0 is off." },
    { "tl_sec",    "and sec",   PS_NUM,   0, 59, 2, "Seconds; the least is 10 in all.", nullptr,
      "and seconds", "Seconds on top of the minutes. The shortest interval is 10 seconds." },

    // The picture's page
    { "pic_flip",     "Flip",     PS_YESNO, 0, 0, 3, nullptr, nullptr, "Upside down" },
    { "pic_mirror",   "Mirror",   PS_YESNO, 0, 0, 3, nullptr, nullptr, "Mirror" },
    { "pic_bright",   "Bright",   PS_NUM,  -2, 2, 2, "-2 to 2.", nullptr, "Brightness" },
    { "pic_contrast", "Contrast", PS_NUM,  -2, 2, 2, "-2 to 2.", nullptr, "Contrast" },
    { "pic_sat",      "Colour",   PS_NUM,  -2, 2, 2, "-2 to 2.", nullptr, "Saturation" },
    { "pic_exposure", "Exposure", PS_NUM,  -2, 2, 2, "-2 to 2.", nullptr, "Exposure level" },
    { "pic_wb",       "White",    PS_CYCLE, 0, 0, 7, nullptr, kWbs, "White balance" },
    { "pic_effect",   "Effect",   PS_CYCLE, 0, 0, 8, nullptr, kEffects, "Effect" },
    // The board's own correction, on the worker before the encode, for any
    // sensor (camera_pic.h).
    { "pic_levels",   "Levels",   PS_YESNO, 0, 0, 3, "Stretch to full black and white.", nullptr,
      "Auto levels", "Stretches each photo to full black and white, and takes a colour cast out." },
    { "pic_gamma",    "Gamma",    PS_CYCLE, 0, 0, 3, "1.0 none; lower darkens the middle.",
      campic::kGammas, "Gamma", "1.0 changes nothing. Lower darkens the middle tones (a washed-out sky)." },
};
static_assert(cfgw::fields(kSettings),
              "a CONFIG label or note is wider than its column (cfgwidth.h)");

void setting(const char* key, char* out, size_t n) {
    char w[24];
    if      (!strcmp(key, "snap"))      snprintf(out, n, "%s", plugins::levelName(g_set.snap));
    else if (!strcmp(key, "photos"))    snprintf(out, n, "%s", plugins::levelName(g_set.photos));
    else if (!strcmp(key, "size"))      snprintf(out, n, "%s", campic::kSizes[campic::clampSize(g_set.size, sizeCount())].word);
    else if (!strcmp(key, "quality"))   snprintf(out, n, "%u", static_cast<unsigned>(g_set.quality));
    else if (!strcmp(key, "names"))     { wordAt(camrules::kSchemes, g_set.names, w, sizeof(w)); snprintf(out, n, "%s", w); }
    else if (!strcmp(key, "watermark")) snprintf(out, n, "%s", g_set.mark ? "yes" : "no");
    else if (!strcmp(key, "keep"))      snprintf(out, n, "%u", static_cast<unsigned>(g_set.keepDays));
    else if (!strcmp(key, "max"))       snprintf(out, n, "%u", static_cast<unsigned>(g_set.maxSnaps));
    else if (!strcmp(key, "floor"))     { if (g_set.floorMb >= 0) snprintf(out, n, "%d", static_cast<int>(g_set.floorMb)); }
    else if (!strcmp(key, "flash")) {
        if (g_set.flash == FLASH_PIN) snprintf(out, n, "pin %d", static_cast<int>(g_set.flashPin));
        else { wordAt(kFlashes, g_set.flash, w, sizeof(w)); snprintf(out, n, "%s", w); }
    }
    else if (!strcmp(key, "tl")) {
        if (g_set.tlEvery) snprintf(out, n, "every %u s", static_cast<unsigned>(g_set.tlEvery));
        else               snprintf(out, n, "off");
    }
    else if (!strcmp(key, "pic"))       snprintf(out, n, "%s", (g_set.flip || g_set.mirror || g_set.bright || g_set.contrast ||
                                                               g_set.sat || g_set.exposure || g_set.wb || g_set.effect ||
                                                               !g_set.levels || g_set.gamma != campic::kGammaNone)
                                                               ? "adjusted" : "as it comes");
    else if (!strcmp(key, "flash_mode")){ wordAt(kFlashes, g_set.flash, w, sizeof(w)); snprintf(out, n, "%s", w); }
    else if (!strcmp(key, "flash_pin")) snprintf(out, n, "%d", static_cast<int>(g_set.flashPin));
    else if (!strcmp(key, "flash_lead"))snprintf(out, n, "%u", static_cast<unsigned>(g_set.lead));
    else if (!strcmp(key, "tl_min"))    snprintf(out, n, "%u", static_cast<unsigned>(g_set.tlMin));
    else if (!strcmp(key, "tl_sec"))    snprintf(out, n, "%u", static_cast<unsigned>(g_set.tlSec));
    else if (!strcmp(key, "tl_keep"))   snprintf(out, n, "%u", static_cast<unsigned>(g_set.tlKeep));
    else if (!strcmp(key, "tl_max"))    snprintf(out, n, "%u", static_cast<unsigned>(g_set.tlMax));
    else if (!strcmp(key, "pic_flip"))  snprintf(out, n, "%s", g_set.flip ? "yes" : "no");
    else if (!strcmp(key, "pic_mirror"))snprintf(out, n, "%s", g_set.mirror ? "yes" : "no");
    else if (!strcmp(key, "pic_bright"))snprintf(out, n, "%d", g_set.bright);
    else if (!strcmp(key, "pic_contrast")) snprintf(out, n, "%d", g_set.contrast);
    else if (!strcmp(key, "pic_sat"))   snprintf(out, n, "%d", g_set.sat);
    else if (!strcmp(key, "pic_exposure")) snprintf(out, n, "%d", g_set.exposure);
    else if (!strcmp(key, "pic_wb"))    { wordAt(kWbs, g_set.wb, w, sizeof(w)); snprintf(out, n, "%s", w); }
    else if (!strcmp(key, "pic_effect")){ wordAt(kEffects, g_set.effect, w, sizeof(w)); snprintf(out, n, "%s", w); }
    else if (!strcmp(key, "pic_levels"))snprintf(out, n, "%s", g_set.levels ? "yes" : "no");
    else if (!strcmp(key, "pic_gamma")) { wordAt(campic::kGammas, g_set.gamma, w, sizeof(w)); snprintf(out, n, "%s", w); }
}

// pinShares: the flash pin may share its GPIO with the lights' drive light,
// and only in pixel mode, when the flash is that light going white (plugin.h).
// With anything else, and in pin mode with the drive light too, it is held.
bool pinShares(const char* key, const char* otherPlugin, const char* otherKey,
               const char* (*onPage)(const char* key)) {
    if (strcmp(key, "flash_pin") || strcmp(otherPlugin, "lights") || strcmp(otherKey, "drive_pin")) return false;
    const char* mode = onPage ? onPage("flash_mode") : nullptr;
    if (mode) return wordIndex(kFlashes, mode) == FLASH_PIXEL;
    return g_set.flash == FLASH_PIXEL;
}

// ---------------------------------------------------------------------------
// start / stop
// ---------------------------------------------------------------------------
bool start(Bbs& bbs) {
    (void)bbs;
    g_index = plugins::indexOf(kName);
    g_set = Settings();
    plugins::forEachKey(g_index, readKey, nullptr);
    // Retention is the photo system's (CONFIG photos, 1.2.0). Its own old
    // lines are still read by the parser above, so a file that has them is
    // not refused, but what counts is syscfg's: the photos_ line, or the old
    // line standing in for it, or the default.
    {
        const SysConfig& c = syscfg::get();
        g_set.keepDays = c.photosKeep;
        g_set.maxSnaps = c.photosMax;
        g_set.floorMb  = c.photosFloor;
        g_set.tlKeep   = c.photosTlKeep;
        g_set.tlMax    = c.photosTlMax;
    }
    g_set.tlEvery = static_cast<uint32_t>(g_set.tlMin) * 60u + g_set.tlSec;
    if (g_set.tlEvery > camrules::kTlMax) g_set.tlEvery = camrules::kTlMax;
    if (g_set.tlEvery && g_set.tlEvery < camrules::kTlMin) g_set.tlEvery = camrules::kTlMin;
    if (!g_offer) {                                      // once, kept across restarts
        g_offer = static_cast<Offer*>(plat::camAlloc(sizeof(Offer) * kSlots));
        if (g_offer) memset(g_offer, 0, sizeof(Offer) * kSlots);
    }
    // The timelapse's retention is the photo system's group (photos.h), with
    // CONFIG photos' limits; a start (a CONFIG save among them) asks for a
    // prune, since what it keeps may have changed.
    photos::pruneSoon();
    // The flash pin idles low from the start, so a relay never clicks at boot.
    if (g_set.flash == FLASH_PIN && g_set.flashPin >= 0) plat::pinOut(g_set.flashPin, false);
    g_tlPrimed = false;
    g_tlHeldAt = 0;                                    // a new interval: nothing held over
    g_tlInFlight = false;
    g_running  = true;
    // What a snap will find, for the bench: the sensor needs one 32 KB block
    // of internal DMA memory. One walk of the heap, at start only.
    plat::log("camera: on, %s, largest internal DMA block %u", g_set.mark ? "watermarked" : "unmarked",
              static_cast<unsigned>(plat::camDmaLargest()));
    // A job still running from before a CONFIG save carries on; a finished
    // one is told on the next tick. The survey clears a photo a power cut
    // left half written (the counting is the photo system's).
    const uint8_t p = g_job.ph.load();
    if (p == PH_DONE || p == PH_FAILED) { g_job.waiting = false; finish(plat::millis()); }
    if (!jobBusy()) g_surveyWanted = true;
    photos::addCamera(kCam);                           // SNAPSHOT and CAMERA reach it
    photos::provide(kProv);                            // and Photos is there while it runs
    return true;
}

void stop() {
    photos::removeCamera(kCam);
    photos::withdraw(kProv);
    g_running = false;
    // A job waiting out the camera's power-off time is not on the runner
    // yet, and only tick would post it: it ends here, told at the next
    // start (a CONFIG save restarts the plugin at once). A job still on the
    // runner that asks for a retry after this stays REPOWER until the next
    // start, which posts it: harmless, since the core has handed the caller
    // back and waiter() asks whether the plugin still owns them, and busy()
    // does not count it while the camera is off.
    const uint8_t p = g_job.ph.load();
    if (p == PH_HOLDING || (p == PH_REPOWER && runner::idle(g_run)))
        fail(g_job, "the camera was switched off");
    flashSet(g_job, false);                            // never left on by a plugin that stopped
}

const char* status() {
    static char line[48];
    if (jobBusy()) return "taking a photo";
    const char* sen = g_sensor.load() == SENSOR_FOUND ? plat::camSensor()
                    : g_sensor.load() == SENSOR_MISSING ? "no sensor" : "sensor not seen yet";
    const photos::Tally& st = photos::tally();
    if (!st.known) { snprintf(line, sizeof(line), "%s, no count yet", sen); return line; }
    snprintf(line, sizeof(line), "%s, %u photos, %u timed", sen, static_cast<unsigned>(st.callers),
             static_cast<unsigned>(st.system));
    return line;
}

// systemSnap: snapSystem, with the heap weighed whole (walk) or by the free
// counter alone, for the held timed shot's retries (tlHeld).
bool systemSnap(const char* folder, const char* prefix, uint16_t keepDays, uint32_t maxFiles, bool walk) {
    if (!g_running || !plat::sdBase()[0] || jobBusy()) return false;
    if (!plainWord(folder, 15) || !plainWord(prefix, 7)) return false;
    if (walk ? !roomToSnap(true) : plat::camInternalFree() < kSnapInternal) return false;
    if (photos::tally().known && !photos::tally().floorMet) return false;
    // Its folder a group of its own for retention, the photo system's.
    if (!photos::systemFolder(folder, prefix, keepDays, maxFiles)) return false;
    struct tm t;
    if (!localNow(t)) return false;
    Job& j = g_job;
    j.kind = K_SYSTEM;
    if (!camrules::systemName(folder, prefix, t, j.rel, sizeof(j.rel))) return false;
    snprintf(j.handle, sizeof(j.handle), "%s", folder);
    texts(j, t, folder);
    j.node = 0xFF;
    j.waiting = false;
    return startJob(K_SYSTEM, plat::millis());
}

bool snapTimed(bool walk) {
    return systemSnap(camrules::kTlFolder, camrules::kTlPrefix, g_set.tlKeep, g_set.tlMax, walk);
}

}   // namespace

// ---------------------------------------------------------------------------
// camera.h
// ---------------------------------------------------------------------------
bool camera::running() { return g_running && plat::sdBase()[0]; }
bool camera::found() { return g_sensor.load() == SENSOR_FOUND; }
bool camera::busy() {
    const uint8_t p = g_job.ph.load();
    // A retry asked for after the camera was switched off: nothing posts it
    // until the camera is on again, so it is no work on the card, and
    // counting it refused SD UNMOUNT until then (1.3.0).
    if (p == PH_REPOWER && !g_running) return false;
    return p != PH_IDLE && p != PH_DONE && p != PH_FAILED;
}

bool camera::shooting() {
    return camera::busy() && g_job.kind != K_SURVEY;
}


void camera::photosLevels(PlugLevel& see, PlugLevel& removeLevel) {
    see = g_set.photos;
    removeLevel = g_index != 0xFF ? plugins::levelFor(g_index, 2) : PlugLevel::Sysop;
}

bool camera::snapSystem(const char* folder, const char* prefix, uint16_t keepDays, uint32_t maxFiles) {
    return systemSnap(folder, prefix, keepDays, maxFiles, true);
}

extern const Plugin kCameraPlugin = {
    { kName, "Camera", "1.0", 0, 0, PF_CORE | PF_SD | PF_FAST,
      PlugLevel::All, PlugLevel::Staff, PlugLevel::Sysop },
    start,
    stop,
    tick,
    nullptr,                 // onConnect
    onLogin,
    onLogoff,
    onKey,
    status,
    nullptr,                 // commands: SNAPSHOT and CAMERA are the core's (kCam)
    0,
    kSettings,
    sizeof(kSettings) / sizeof(kSettings[0]),
    setting,
    nullptr,                 // rows
    nullptr,                 // onPresence
    nullptr,                 // onBytes
    nullptr,                 // onRename: the core carries the snap limits (photos::renamed)
    nullptr,                 // listDone
    nullptr,                 // liftInput
    nullptr,                 // restoreInput
    nullptr,                 // waiting
    pinShares,
};

#endif  // BBS_HAS_CAMERA
