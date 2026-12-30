/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "libretro.h"
#include "pce.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The core's discs: the images, those of an .m3u or added in the menu swapped, archives, and the System Card
// a disc needs.

#define DISC_EXTENSIONS "cue|chd|ccd|iso|m3u|mds|ecm"

void discsEnvironment(retro_environment_t cb);
// Whether a disc is what this path is, or the archive holds
bool discsIs(const char* path);
// Opens it; the machine takes it once the System Card runs. False, with the player told why, if it can't be.
bool discsOpen(const char* path);
void discsClose(void);
// A System Card from the system folder, by the option and the disc; free it. NULL, with the player told, if there's none.
uint8_t* discsCard(size_t* size, bool* american, bool* express);
// The PC-FX's BIOS from there, the same
uint8_t* discsBios(size_t* size);
struct PceDisc discsFirst(void);
// The drive that swapped discs go in, when it's not discsInsert's
void discsDrive(struct Cd* drive);
// Plugs the unit in and the disc into it. express: the card is the Games Express one.
bool discsInsert(struct Pce* p, bool american, bool express);
