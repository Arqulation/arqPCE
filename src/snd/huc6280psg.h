/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "snd/mixer.h"

#include <stdbool.h>
#include <stdint.h>

// The sound generator in the HuC6280: six channels that each play a waveform of 32 steps of 5 bits, or
// what the processor writes; two of them can play noise, and the second can bend the first's pitch.
//
// Times count its clock, 3.58 MHz, from the start of the mixer's block.

struct PsgChannel {
	uint8_t wave[32];
	uint8_t index;   // the waveform's step that plays, or is written next
	uint16_t period; // the frequency register
	uint8_t control; // on, direct, and its level
	uint8_t balance;
	uint8_t direct;  // what the processor wrote for direct output
	uint8_t noise;
	uint32_t shift;  // the noise's shift register
	int32_t next;    // when the next step (or the noise's next bit) is
	int32_t left, right; // what it gives the mixer now
};

struct Psg {
	struct PsgChannel channel[6];
	uint8_t select, balance, lfoPeriod, lfoControl;
	bool centred; // the HuC6280A's: the waveform swings around the middle, so a change of level doesn't click
	int32_t now;
};

void psgPowerOn(struct Psg* p);
void psgRun(struct Psg* p, struct Mixer* m, int32_t now);
void psgWrite(struct Psg* p, struct Mixer* m, int32_t now, unsigned address, uint8_t value);
// A new block of the mixer's starts, by later than the last
void psgRebase(struct Psg* p, int32_t by);
void psgLoaded(struct Psg* p);
