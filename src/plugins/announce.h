/*
 * ===========================================================================
 *  µnleashed BBS
 *  Electronic freedom on a microcontroller.
 * ===========================================================================
 *
 * File:         src/plugins/announce.h
 * Module:       Plugins / directory listing, what the core may ask it
 *
 * Purpose:      The one thing the core asks the announce plugin directly:
 *               whether its post has a socket open, for SYS's count of the
 *               sockets the board holds (1.3.0, Bbs::socketsKnown).
 *
 * See also:     src/plugins/announce.cpp, src/plugins/panel_feed.h (the
 *               display's question), src/core/bbs.cpp (netWatch)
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

namespace announce {
uint8_t sockets();          // 1 while a post's socket is open, else 0
// networkUp: the network has come to a board that started without one
// (1.3.0): the next heartbeat now, not at the end of a back-off that can
// have reached 16 minutes. Nothing while the plugin is not running.
void networkUp(uint32_t now);
}
