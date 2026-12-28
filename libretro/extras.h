/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "pce.h"

#include <stdbool.h>
#include <stdint.h>

// --- Cheats ---

// A code is an address and a byte, 1F1218:09, or several joined by +. The address is the processor's own: 21 bits on a
// PC Engine, and in the main memory of a PC-FX.
#define CHEATS_MOST 1024

void cheatsClear(void);              // what they changed in a card's program goes back
void cheatsForget(void);             // the same, once that program is gone
bool cheatsAdd(const char* code);    // false, and nothing added, if it isn't one or there's no room
void cheatsRun(struct Pce* p);       // before each frame; NULL for the PC-FX

// --- The music player ---

// Its picture: the song's number, 256x224
const uint32_t* playerPicture(uint8_t song);
#define PLAYER_WIDTH 256
#define PLAYER_HEIGHT 224
