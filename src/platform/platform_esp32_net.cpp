/*
 * ===========================================================================
 *  µnleashed BBS
 *  Electronic freedom on a microcontroller.
 * ===========================================================================
 *
 * File:         src/platform/platform_esp32_net.cpp
 * Module:       Platform / what the network stack is holding (1.3.0)
 *
 * Purpose:      plat::netSample and plat::netStats (platform.h): sockets
 *               open, TCP connections by state, and the received packets
 *               lwIP is keeping for somebody, read from lwIP's own lists for
 *               SYS and the console.
 *
 * Design:       Why it exists. HQ (the 4.3B, port-forwarded and listed) went
 *               slow over hours with SYS's heap flat, and the flat heap was
 *               read as "not a leak". It could not have shown one: on an S3
 *               with PSRAM, CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP puts lwIP's
 *               allocations and the Wi-Fi driver's receive buffers in PSRAM
 *               (lwipopts.h, mem_clib_malloc), and lwIP here has no fixed
 *               pools at all (MEMP_MEM_MALLOC 1), so a connection or packet
 *               that never goes away costs PSRAM, which SYS's internal heap
 *               figure leaves out. The board needs to be able to say what the
 *               stack holds, so this file says it.
 *
 *               How it reads them without stalling anybody. The lists belong
 *               to lwIP's thread (tcpip_thread, core 0) and are only safe to
 *               walk there. netSample posts one walk with tcpip_try_callback,
 *               which never waits (a full mailbox is "try again next time"),
 *               at most every kEveryMs, and collects the answer on a later
 *               pass. One walk in flight at a time; it writes g_next, the
 *               loop copies it to g_last once it says it is done. The walk is
 *               a few dozen pointer hops.
 *
 *               What the walk may touch. Sockets: only whether each slot of
 *               lwIP's table has a netconn, compared as pointers and never
 *               followed, because the application frees a closed socket's
 *               netconn on its own thread (netconn_free, api_lib.c). A
 *               connection's netconn IS followed, for its receive mailbox,
 *               but only when the connection's callback_arg is one of those
 *               pointers: such a netconn cannot be freed while its pcb still
 *               points at it, since the delete (lwip_netconn_do_delconn,
 *               api_msg.c) runs on this same thread and clears the pcb's
 *               argument before the application may free anything. Matching
 *               against the socket table also keeps the walk off any pcb a
 *               raw-API user owns, whose argument is not a netconn, and off a
 *               connection lwIP has accepted and nobody has accept()ed yet:
 *               that one's mailbox can be freed by the application's thread
 *               (netconn_drain, when its listener closes) while its pcb still
 *               points at it, and it is never in the socket table. That is
 *               load-bearing: do not widen the match.
 *
 * Libraries:    lwIP 2.1 as ESP-IDF 5.3.1 ships it (its private headers,
 *               read only), FreeRTOS queues
 * Targets:      every ESP32 and ESP32-S3 build
 * See also:     src/platform/platform.h (NetStats), src/core/bbs_shell.cpp
 *               (SYS's rows), host/platform_host.cpp (the host's /proc count)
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

#if defined(ESP_PLATFORM)

#include "platform.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "lwip/opt.h"
#include "lwip/tcpip.h"
#include "lwip/pbuf.h"
#include "lwip/api.h"
#include "lwip/priv/tcp_priv.h"       // tcp_active_pcbs, tcp_tw_pcbs, tcp_listen_pcbs
// sockets_priv.h has no C++ guard of its own, and lwip_socket_dbg_get_socket
// is a C function: without this the link looks for a C++ name.
extern "C" {
#include "lwip/priv/sockets_priv.h"   // lwip_socket_dbg_get_socket
}
#include <atomic>
#include <cstring>

namespace plat {
namespace {

constexpr uint32_t kEveryMs = 2000;
constexpr uint8_t  kSocks   = CONFIG_LWIP_MAX_SOCKETS;

NetStats            g_last;            // the loop's: the last answer, with the peaks
NetStats            g_next;            // the walk's, while one is out
std::atomic<uint8_t> g_stage{0};       // 0 none out, 1 posted, 2 answered
uint32_t            g_postedAt = 0;
bool                g_everPosted = false;
uint8_t             g_knownAtPost = 0;
uint16_t            g_postFails = 0;

uint8_t sat8(uint32_t v)   { return static_cast<uint8_t>(v > 255 ? 255 : v); }
uint16_t sat16(uint32_t v) { return static_cast<uint16_t>(v > 65535 ? 65535 : v); }

uint32_t waiting(sys_mbox_t* mb) {
    if (!mb || !*mb || !(*mb)->os_mbox) return 0;
    return static_cast<uint32_t>(uxQueueMessagesWaiting((*mb)->os_mbox));
}

// walk: on lwIP's own thread. Everything it reads is that thread's.
void walk(void*) {
    NetStats n;
    n.lwip    = true;
    n.valid   = true;
    n.sockMax = kSocks;
#ifdef CONFIG_ESP_WIFI_DYNAMIC_RX_BUFFER_NUM
    n.rxBufs  = sat8(CONFIG_ESP_WIFI_DYNAMIC_RX_BUFFER_NUM);
#endif

    const netconn* conns[kSocks];
    uint8_t nc = 0;
    for (uint8_t i = 0; i < kSocks; ++i) {
        lwip_sock* ls = lwip_socket_dbg_get_socket(LWIP_SOCKET_OFFSET + i);
        if (ls && ls->conn) conns[nc++] = ls->conn;
    }
    n.socks = nc;
    auto ours = [&](void* arg) -> netconn* {
        for (uint8_t k = 0; k < nc; ++k) if (conns[k] == arg) return const_cast<netconn*>(conns[k]);
        return nullptr;
    };

    uint32_t backlog = 0, held = 0, tx = 0;
    uint32_t listen = 0, opening = 0, up = 0, closing = 0, tw = 0, resend = 0;
    for (tcp_pcb_listen* l = tcp_listen_pcbs.listen_pcbs; l; l = l->next) {
        ++listen;
        if (netconn* c = ours(l->callback_arg)) backlog += waiting(&c->acceptmbox);
    }
    for (tcp_pcb* p = tcp_active_pcbs; p; p = p->next) {
        switch (p->state) {
            case SYN_SENT:
            case SYN_RCVD:    ++opening; break;
            case ESTABLISHED: ++up;      break;
            default:          ++closing; break;
        }
        if (p->refused_data) held += pbuf_clen(p->refused_data);
#if TCP_QUEUE_OOSEQ
        for (tcp_seg* s = p->ooseq; s; s = s->next) if (s->p) held += pbuf_clen(s->p);
#endif
        tx += p->snd_queuelen;
        if (p->nrtx) ++resend;                   // reset to 0 by the next ACK
        if (netconn* c = ours(p->callback_arg)) held += waiting(&c->recvmbox);
    }
    for (tcp_pcb* p = tcp_tw_pcbs; p; p = p->next) ++tw;

    n.listen   = sat8(listen);
    n.opening  = sat8(opening);
    n.up       = sat8(up);
    n.closing  = sat8(closing);
    n.timeWait = sat8(tw);
    n.backlog  = sat8(backlog);
    n.resending = sat8(resend);
    n.held     = sat16(held);
    n.txQueued = sat16(tx);
    g_next = n;
    g_stage.store(2, std::memory_order_release);
}

} // namespace

void netSample(uint32_t now, uint8_t (*known)(void*), void* ctx) {
    if (g_stage.load(std::memory_order_acquire) == 2) {
        NetStats n = g_next;
        n.known     = g_knownAtPost;
        n.answerMs  = static_cast<uint16_t>(since(now, g_postedAt) > 65535 ? 65535 : since(now, g_postedAt));
        n.postFails = g_postFails;
        n.at        = now ? now : 1;
        const uint32_t conns = static_cast<uint32_t>(n.opening) + n.up + n.closing + n.timeWait;
        n.tcpPeak  = g_last.tcpPeak  > conns   ? g_last.tcpPeak  : sat8(conns);
        n.sockPeak = g_last.sockPeak > n.socks ? g_last.sockPeak : n.socks;
        n.heldPeak = g_last.heldPeak > n.held  ? g_last.heldPeak : n.held;
        g_last = n;
        g_stage.store(0, std::memory_order_release);
    }
    if (g_stage.load(std::memory_order_acquire) != 0) return;
    if (g_everPosted && since(now, g_postedAt) < kEveryMs) return;
    g_everPosted  = true;
    g_postedAt    = now;
    // What the board holds, read now, beside the walk it is to be compared
    // with: a caller arriving or leaving between the two readings would
    // otherwise move one and not the other (the code review).
    g_knownAtPost = known ? known(ctx) : 0;
    g_stage.store(1, std::memory_order_release);
    // A full mailbox: nothing out, counted, asked again next time. Called
    // only once the board is up (Bbs::tick), so lwIP's thread exists: posting
    // to one that does not is an assert, not a refusal. The message itself is
    // a small heap allocation on this task (memp under MEMP_MEM_MALLOC), one
    // every 2 s, taken knowingly against "no heap in the loop".
    if (tcpip_try_callback(walk, nullptr) != ERR_OK) {
        if (g_postFails < 65535) ++g_postFails;
        g_last.postFails = g_postFails;
        g_stage.store(0, std::memory_order_release);
    }
}

// netStats: the last answer, and how long the walk out now has waited. A walk
// lwIP's thread never answers (the thread stuck, or its mailbox backed up
// behind something) freezes the figures; waitMs is what says they are stale.
NetStats netStats() {
    NetStats n = g_last;
    n.waitMs = g_stage.load(std::memory_order_acquire) == 1 ? since(millis(), g_postedAt) : 0;
    return n;
}

} // namespace plat

#endif // ESP_PLATFORM
