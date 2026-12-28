/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQULATORS_HUC6280_H
#define ARQULATORS_HUC6280_H

#include <stdbool.h>
#include <stdint.h>

// Hudson's HuC6280: its registers, and those of what is on the chip beside the processor (the mapping
// registers, the timer, the interrupt controller, the output port). The instructions are in huc6280.inc,
// which each machine includes with its own bus defined (huc6280.inc lists what), so a bus access is
// inlined into every cycle. The sound generator on the chip is snd/huc6280psg.

enum {
	HUC6280_C = 1, HUC6280_Z = 2, HUC6280_I = 4, HUC6280_D = 8, HUC6280_B = 16, HUC6280_T = 32,
	HUC6280_V = 64, HUC6280_N = 128
};

// The three interrupt lines that can be masked, by their bits in the interrupt registers ($1402, $1403)
enum { HUC6280_IRQ2, HUC6280_IRQ1, HUC6280_TIMER, HUC6280_LINES };

// How a block transfer moves an address: up, down, not at all, or up then back down in turns
enum { HUC6280_UP, HUC6280_DOWN, HUC6280_FIXED, HUC6280_TURNS };

#define HUC6280_NEVER INT32_MAX

// A block transfer that the machine has stopped between two bytes: length is what's left of it, 0 if there is none
struct HuC6280Transfer {
	uint16_t source, dest, length;
	uint8_t from, to; // HUC6280_UP and on
	uint8_t turn, pad;
};

struct HuC6280 {
	// The time, in ticks of the 21.48 MHz crystal. The machine may take the same number off every time
	// here with Rebase, so it never runs out.
	int32_t clock;
	// Ticks a cycle: 3 at high speed (CSH), 12 at low (CSL)
	int32_t cycle;
	uint16_t pc;
	uint8_t a, x, y, s, p;
	// I as the instruction being run found it, which is what the interrupt lines are sampled against
	uint8_t masked;
	uint8_t mpr[8];
	// What the mapping registers' own bus last carried: TMA with no register picked reads it
	uint8_t mprBus;
	// The last byte read from or written to $0800-$17FF, which fills the bits a register there lacks
	uint8_t ioBuffer;
	// The output port ($1000)
	uint8_t port;

	// Interrupt lines: when each was last pulled and last let go. A line is active at t from on to
	// before off. changed is a bit for each line that may be active, or was a moment ago; or 0 if none of them
	// can be taken, however the I flag is, until one is pulled or the disable register changes.
	int32_t on[HUC6280_LINES], off[HUC6280_LINES];
	uint8_t changed;
	// The interrupt disable register, what it held before its last write, and when that was
	uint8_t disable, disableBefore;
	int32_t disableAt;
	bool nmi;

	// The timer: its reload value, whether it runs, the count it was stopped at, and when it next
	// underflows (HUC6280_NEVER while stopped)
	uint8_t timerReload, timerCount;
	bool timerOn;
	int32_t timerAt;
};

#endif
