/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <stdint.h>

// Sound made of steps: a source says when its level changes and by how much, and what comes out holds
// those steps with everything above what the sample rate can carry left out. So a source that changes
// millions of times a second costs only its changes, and nothing folds back as noise.
//
// Times count ticks of 1/75 of a sample from the start of the block being made.

#define MIXER_PHASES 75
#define MIXER_TAPS 16
#define MIXER_ROOM 1024 // samples a block may hold

struct Mixer {
	int32_t left[MIXER_ROOM + MIXER_TAPS], right[MIXER_ROOM + MIXER_TAPS]; // the changes, each sample
	int64_t levelLeft, levelRight;  // the level so far, and
	int64_t restLeft, restRight;    // the slow average taken off it, as the console's capacitors do
};

// The steps' shape, for each place within a sample (made by mixerInit, the same on every machine)
extern int16_t mixerStep[MIXER_PHASES][MIXER_TAPS];
void mixerInit(void);

// The level changes by left and right at time
static inline void mixerAdd(struct Mixer* m, uint32_t time, int32_t left, int32_t right) {
	uint32_t const sample = time / MIXER_PHASES;
	if (sample >= MIXER_ROOM) {
		return;
	}
	const int16_t* const step = mixerStep[time % MIXER_PHASES];
	int32_t* const l = m->left + sample;
	int32_t* const r = m->right + sample;
	// (unsigned, since sums that pass 32 bits on the way come back)
	for (unsigned i = 0; i < MIXER_TAPS; i++) {
		l[i] = (int32_t) ((uint32_t) l[i] + (uint32_t) step[i] * (uint32_t) left);
		r[i] = (int32_t) ((uint32_t) r[i] + (uint32_t) step[i] * (uint32_t) right);
	}
}

// Music that is samples already, at a rate below this one's: each sample is one pulse, and what comes out is
// the smooth line through them. Time counts 1/MIXER_FINE of a sample.
#define MIXER_FINE 512
extern int16_t mixerPulse[MIXER_FINE][MIXER_TAPS + 1];

static inline void mixerPlay(struct Mixer* m, uint32_t time, int32_t left, int32_t right) {
	uint32_t const sample = time / MIXER_FINE;
	if (sample >= MIXER_ROOM - 1) {
		return;
	}
	const int16_t* const pulse = mixerPulse[time % MIXER_FINE];
	int32_t* const l = m->left + sample;
	int32_t* const r = m->right + sample;
	for (unsigned i = 0; i < MIXER_TAPS + 1; i++) {
		l[i] = (int32_t) ((uint32_t) l[i] + (uint32_t) pulse[i] * (uint32_t) left);
		r[i] = (int32_t) ((uint32_t) r[i] + (uint32_t) pulse[i] * (uint32_t) right);
	}
}

// After a save state is put back: a spoilt one's levels brought back into range
void mixerLoaded(struct Mixer* m);
// Ends a block of samples samples: writes them to out, 16-bit stereo
void mixerTake(struct Mixer* m, unsigned samples, int unit, int16_t* out); // unit: what's a step of out, MIXER_UNIT as they were added
#define MIXER_UNIT 32768
