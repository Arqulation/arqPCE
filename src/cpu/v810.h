/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <stdbool.h>
#include <stdint.h>

// NEC's V810 (uPD70732), the PC-FX's processor. v810.inc runs it.

enum {
	V810_Z = 1, V810_S = 2, V810_OV = 4, V810_CY = 8,
	V810_FPR = 0x10, V810_FUD = 0x20, V810_FOV = 0x40, V810_FZD = 0x80, V810_FIV = 0x100, V810_FRO = 0x200,
	V810_ID = 0x1000, V810_AE = 0x2000, V810_EP = 0x4000, V810_NP = 0x8000,
	V810_LEVEL = 0xF0000,
	V810_PSW = 0xFF3FF, // the bits there are
};

struct V810 {
	uint32_t r[32];
	uint32_t pc, psw;
	uint32_t eipc, eipsw, fepc, fepsw, ecr, chcw, adtre;
	int32_t clock;      // in its own clocks; the machine takes from it as time goes by
	int8_t level;       // the interrupt asked for, 0 to 15, or -1
	bool nmi;           // one is waiting
	bool halted;        // until an interrupt
	bool dead;          // a third exception inside the second: until a reset
	bool loaded;        // the last instruction was a load, so a load now takes a clock less
	uint8_t stored;     // how many stores in a row the last ones were, up to 2
	uint32_t tag[128];  // the instruction cache: an address's upper 22 bits, and in bits 0 and 1 which words are in
};
