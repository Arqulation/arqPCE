/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// psgtest: the sound generator against what its manual says: how high a waveform sounds for each frequency
// setting, how much quieter each level is, that a silent setting is silent, direct output, the noise's
// clock and the pitch bend.

#include "snd/huc6280psg.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define RATE (21477270.0 / 450)
#define CLOCK 3579545.0
#define SAMPLES 40000

static struct Psg psg;
static struct Mixer mixer;
static double left[SAMPLES], right[SAMPLES];
static unsigned bad;

static void check(const char* what, double got, double wanted, double within) {
	bool const ok = fabs(got - wanted) <= within;
	printf("%-52s %10.3f, wanted %10.3f %s\n", what, got, wanted, ok ? "" : "WRONG");
	bad += !ok;
}

static void set(unsigned address, uint8_t value) {
	psgWrite(&psg, &mixer, psg.now, address, value);
}

static void run(void) {
	for (unsigned n = 0; n < SAMPLES; n += 500) {
		int16_t out[1000];
		psgRun(&psg, &mixer, 500 * MIXER_PHASES);
		mixerTake(&mixer, 500, out);
		psgRebase(&psg, 500 * MIXER_PHASES);
		for (unsigned i = 0; i < 500; i++) {
			left[n + i] = out[2 * i];
			right[n + i] = out[2 * i + 1];
		}
	}
}

// How strong a frequency is, over the second half (the start settles)
static double tone(const double* s, double hz) {
	double re = 0, im = 0;
	unsigned const n = SAMPLES / 2;
	for (unsigned i = 0; i < n; i++) {
		double const w = 0.5 - 0.5 * cos(2 * M_PI * i / n), a = 2 * M_PI * hz * i / RATE;
		re += s[n + i] * w * cos(a);
		im += s[n + i] * w * sin(a);
	}
	return 4 * sqrt(re * re + im * im) / n;
}

static double pitch(const double* s, double near) {
	double best = 0, at = 0;
	for (double hz = near * 0.97; hz < near * 1.03; hz += near * 0.0002) {
		double const t = tone(s, hz);
		if (t > best) {
			best = t;
			at = hz;
		}
	}
	return at;
}

static double loudness(const double* s) {
	double sum = 0, square = 0;
	unsigned const n = SAMPLES / 2;
	for (unsigned i = 0; i < n; i++) {
		sum += s[n + i];
		square += s[n + i] * s[n + i];
	}
	return sqrt(square / n - sum / n * sum / n);
}

static void start(void) {
	memset(&mixer, 0, sizeof mixer);
	psgPowerOn(&psg);
	set(1, 0xFF);
}

static void sine(unsigned channel, unsigned period, uint8_t level, uint8_t balance) {
	set(0, (uint8_t) channel);
	set(4, 0x40);
	set(4, 0);
	for (unsigned i = 0; i < 32; i++) {
		set(6, (uint8_t) lrint(15.5 + 15.4 * sin(2 * M_PI * i / 32)));
	}
	set(2, (uint8_t) period);
	set(3, (uint8_t) (period >> 8));
	set(5, balance);
	set(4, 0x80 | level);
}

int main(void) {
	mixerInit();
	static const unsigned periods[] = { 254, 1016, 127, 40, 4095 };
	for (unsigned i = 0; i < 5; i++) {
		start();
		sine(i, periods[i], 31, 0xFF);
		run();
		double const hz = CLOCK / 32 / periods[i];
		char what[64];
		snprintf(what, sizeof what, "channel %u, frequency setting %u, in Hz", i + 1, periods[i]);
		check(what, pitch(left, hz), hz, hz * 0.001);
	}
	start();
	sine(0, 254, 31, 0xFF);
	run();
	double const full = tone(left, CLOCK / 32 / 254);
	start();
	sine(0, 254, 27, 0xFF);
	run();
	check("level 4 lower, in dB", 20 * log10(tone(left, CLOCK / 32 / 254) / full), -6, 0.1);
	start();
	sine(0, 254, 31, 0xFB);
	run();
	check("right balance 4 lower, in dB, right", 20 * log10(tone(right, CLOCK / 32 / 254) / full), -12, 0.15);
	check("and left", 20 * log10(tone(left, CLOCK / 32 / 254) / full), 0, 0.01);
	start();
	set(1, 0xDF);
	sine(0, 254, 31, 0xFF);
	run();
	check("main left 2 lower, in dB", 20 * log10(tone(left, CLOCK / 32 / 254) / full), -6, 0.1);
	start();
	sine(0, 254, 31, 0x0F);
	run();
	check("left balance 0", loudness(left), 0, 0.01);
	start();
	set(1, 0x8F);
	sine(0, 254, 31, 0x7F);
	run();
	check("45 dB down", loudness(left), 0, 0.01);

	// A pitch far above hearing leaves nothing
	start();
	sine(0, 1, 31, 0xFF);
	run();
	check("frequency setting 1", loudness(left), 0, 0.6);

	// Direct output: a square wave by hand
	start();
	set(0, 2);
	set(5, 0xFF);
	set(4, 0xDF);
	for (unsigned n = 0; n < SAMPLES; n += 500) {
		int16_t out[1000];
		for (unsigned i = 0; i < 10; i++) {
			psgWrite(&psg, &mixer, (int32_t) (i * 50 * MIXER_PHASES), 6, i & 1 ? 31 : 0);
		}
		psgRun(&psg, &mixer, 500 * MIXER_PHASES);
		mixerTake(&mixer, 500, out);
		psgRebase(&psg, 500 * MIXER_PHASES);
		for (unsigned i = 0; i < 500; i++) {
			left[n + i] = out[2 * i];
		}
	}
	check("direct output, in Hz", pitch(left, RATE / 100), RATE / 100, 0.5);

	// The noise: a bit lasts 64 * NF clocks. Its spectrum's first gap is at that rate.
	start();
	set(0, 4);
	set(5, 0xFF);
	set(7, 0x80 | (31 - 8));
	set(4, 0x9F);
	run();
	double const gap = CLOCK / (64 * 8);
	check("noise at its clock, against below it", tone(left, gap) / (loudness(left) + 1) < 0.02, 1, 0);
	check("noise is heard", loudness(left) > 1000, 1, 0);

	// The second channel bends the first: at a fixed waveform value, by a fixed amount
	for (unsigned control = 1; control < 4; control++) {
		start();
		sine(0, 600, 31, 0xFF);
		set(0, 1);
		set(4, 0x40);
		set(4, 0);
		for (unsigned i = 0; i < 32; i++) {
			set(6, 24);
		}
		set(5, 0);
		set(2, 0xFF);
		set(3, 0xF);
		set(8, 1);
		set(9, (uint8_t) control);
		set(4, 0x80);
		run();
		double const hz = CLOCK / 32 / (600 + (8 << (2 * (control - 1))));
		check("pitch bend, in Hz", pitch(left, hz), hz, hz * 0.002);
	}
	printf(bad ? "%u wrong\n" : "all as the manual has it\n", bad);
	return bad != 0;
}
