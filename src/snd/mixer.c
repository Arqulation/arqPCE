/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "snd/mixer.h"

#include <math.h>
#include <stdbool.h>
#include <string.h>

// A step's shape adds up to this
#define UNIT MIXER_UNIT
// How slowly the average follows: 2^10 samples at 47.7 kHz, about 7 Hz
#define REST 10

int16_t mixerStep[MIXER_PHASES][MIXER_TAPS];
int16_t mixerPulse[MIXER_FINE][MIXER_TAPS + 1];

// How far a low-pass under a Blackman window reaches at x samples from its middle
static double lowPass(double x, double cut) {
	double const pi = 3.14159265358979323846;
	double const w = (x + MIXER_TAPS / 2) / MIXER_TAPS;
	double const s = fabs(x) < 1e-9 ? cut : sin(cut * pi * x) / (pi * x);
	return s * (0.42 - 0.5 * cos(2 * pi * w) + 0.08 * cos(4 * pi * w));
}

// A disc's 44100 samples a second. A pulse is a step up and then down again, so its shape here is how much
// it changes from each sample to the next, and adds up to nothing.
static void makePulses(void) {
	double const rate = 21477270.0 / 450 / 44100;
	for (unsigned p = 0; p < MIXER_FINE; p++) {
		double shape[MIXER_TAPS], sum = 0;
		for (unsigned i = 0; i < MIXER_TAPS; i++) {
			shape[i] = lowPass((double) i - (MIXER_TAPS / 2 - 1) - (double) p / MIXER_FINE, 0.92);
			sum += shape[i];
		}
		int before = 0;
		for (unsigned i = 0; i < MIXER_TAPS; i++) {
			int const now = (int) lrint(shape[i] / sum * rate * UNIT / 2);
			mixerPulse[p][i] = (int16_t) (now - before);
			before = now;
		}
		mixerPulse[p][MIXER_TAPS] = (int16_t) -before;
	}
}

void mixerInit(void) {
	static bool made;
	if (made) {
		return;
	}
	makePulses();
	// A low-pass at 0.9 of what the rate can carry
	for (unsigned p = 0; p < MIXER_PHASES; p++) {
		double shape[MIXER_TAPS], sum = 0;
		for (unsigned i = 0; i < MIXER_TAPS; i++) {
			shape[i] = lowPass((double) i - (MIXER_TAPS / 2 - 1) - (double) p / MIXER_PHASES, 0.9);
			sum += shape[i];
		}
		int total = 0;
		for (unsigned i = 0; i < MIXER_TAPS; i++) {
			mixerStep[p][i] = (int16_t) lrint(shape[i] / sum * UNIT);
			total += mixerStep[p][i];
		}
		// Every phase adds up to the same, or a level would drift
		mixerStep[p][MIXER_TAPS / 2 - 1] = (int16_t) (mixerStep[p][MIXER_TAPS / 2 - 1] + UNIT - total);
	}
	made = true;
}

static int16_t clamp(int64_t v) {
	return (int16_t) (v < -32768 ? -32768 : v > 32767 ? 32767 : v);
}

void mixerTake(struct Mixer* m, unsigned samples, int unit, int16_t* out) {
	for (unsigned i = 0; i < samples; i++) {
		m->levelLeft += m->left[i];
		m->levelRight += m->right[i];
		m->restLeft += (m->levelLeft - m->restLeft) >> REST;
		m->restRight += (m->levelRight - m->restRight) >> REST;
		out[2 * i] = clamp((m->levelLeft - m->restLeft) / unit);
		out[2 * i + 1] = clamp((m->levelRight - m->restRight) / unit);
	}
	memmove(m->left, m->left + samples, (MIXER_ROOM + MIXER_TAPS - samples) * sizeof(*m->left));
	memmove(m->right, m->right + samples, (MIXER_ROOM + MIXER_TAPS - samples) * sizeof(*m->right));
	memset(m->left + MIXER_ROOM + MIXER_TAPS - samples, 0, samples * sizeof(*m->left));
	memset(m->right + MIXER_ROOM + MIXER_TAPS - samples, 0, samples * sizeof(*m->right));
}

void mixerLoaded(struct Mixer* m) {
	int64_t* const levels[4] = { &m->levelLeft, &m->levelRight, &m->restLeft, &m->restRight };
	for (unsigned i = 0; i < 4; i++) {
		int64_t const most = INT64_C(1) << 40;
		*levels[i] = *levels[i] > most ? most : *levels[i] < -most ? -most : *levels[i];
	}
}
