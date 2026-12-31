/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "cd/cd.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The PC-FX, as the core runs it. It's apart from the PC Engine's because the two build the same display
// chip with different memories (fx/fx.h).

enum PcfxPort { PCFX_NOTHING, PCFX_PAD, PCFX_MOUSE };

struct PcfxFrame {
	const uint32_t* picture;
	unsigned width, height, pitch; // the pitch in dots
	const int16_t* sound;
	unsigned soundFrames;
};

// Whether a disc is a PC-FX's
bool pcfxIs(const struct PceDisc* disc);
bool pcfxLoad(const uint8_t* bios, size_t size, const struct PceDisc* disc);
void pcfxUnload(void);
struct Cd* pcfxDrive(void); // NULL while none is loaded
void pcfxReset(void);
// buttons as the pad sends them: I to VI, Select, Run, up, right, down, left, then the switches in bits 12 and 14.
// A mouse has its two in bits 16 and 17.
void pcfxPort(unsigned port, enum PcfxPort kind, uint32_t buttons, int x, int y);
void pcfxSpeed(unsigned times, unsigned over); // the processor's, against the console's
void pcfxEverySprite(bool on); // more than the chips' 16 on a line
bool pcfxPoke(uint32_t address, uint8_t value); // a cheat's; false outside the main memory
void pcfxRun(struct PcfxFrame* frame, bool unseen); // unseen: no picture is made
size_t pcfxStateSize(void);
void pcfxSave(uint8_t* data);
bool pcfxLoadState(const uint8_t* data, size_t size);
uint8_t* pcfxRam(size_t* size);
uint8_t* pcfxSaves(size_t* internal, size_t* all); // the console's own memory, then a card's
