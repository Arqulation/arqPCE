/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Written from Hudson's HuC6280 Programmable Sound Generator manual. The noise's shift register isn't
// documented there: the one here is this file's own choice.

#include "snd/huc6280psg.h"

#include <string.h>

enum { ON = 0x80, DIRECT = 0x40, NOISE = 0x80, LFO_HALT = 0x80 };

#define FOREVER INT32_MAX

// Levels, 1.5 dB apart; from 45 dB down nothing comes out
static const uint8_t gains[30] = {
	// 170 * 10^(-1.5 n / 20)
	170, 143, 120, 101, 85, 72, 60, 51, 43, 36, 30, 25, 21, 18, 15, 13, 11, 9, 8, 6, 5, 5, 4, 3, 3, 2, 2, 2, 1, 1
};

static int32_t gain(uint8_t master, uint8_t balance, uint8_t level) {
	if (!master || !balance || !level) {
		return 0;
	}
	unsigned const down = 2u * (15 - master) + 2u * (15 - balance) + (31 - level);
	return down < 30 ? gains[down] : 0;
}

static bool noisy(const struct Psg* p, unsigned n) {
	return n >= 4 && (p->channel[n].noise & NOISE);
}

static bool bent(const struct Psg* p) {
	return p->lfoControl & 3;
}

// What a channel gives now, and the change since what it gave before
static void output(struct Psg* p, struct Mixer* m, unsigned n, int32_t at) {
	struct PsgChannel* const c = &p->channel[n];
	int32_t left = 0, right = 0;
	if (c->control & ON) {
		int32_t v = c->control & DIRECT ? c->direct : noisy(p, n) ? (c->shift & 1 ? 31 : 0) : c->wave[c->index];
		// Doubled, so its middle, 15.5, is a whole number. All six channels at their loudest then just fit in
		// 16 bits, once the mixer has taken their average off.
		v = p->centred ? 2 * v - 31 : 2 * v;
		uint8_t const level = c->control & 31;
		left = v * gain(p->balance >> 4, c->balance >> 4, level);
		right = v * gain(p->balance & 15, c->balance & 15, level);
	}
	if (left != c->left || right != c->right) {
		mixerAdd(m, (uint32_t) at, left - c->left, right - c->right);
		c->left = left;
		c->right = right;
	}
}

static int32_t period(const struct Psg* p, unsigned n) {
	const struct PsgChannel* const c = &p->channel[n];
	if (noisy(p, n)) {
		unsigned const nf = ~c->noise & 31;
		return 64 * (int32_t) (nf ? nf : 1);
	}
	int32_t f = c->period;
	if (bent(p)) {
		if (n == 0) {
			// The second channel's waveform moves the first's period, by its value less 16
			static const uint8_t shifts[4] = { 0, 0, 2, 4 };
			f = (f + ((int32_t) p->channel[1].wave[p->channel[1].index] - 16) * (1 << shifts[p->lfoControl & 3])) & 0xFFF;
		} else if (n == 1) {
			return (f ? f : 4096) * (p->lfoPeriod ? p->lfoPeriod : 256);
		}
	}
	return f ? f : 4096;
}

static bool moves(const struct Psg* p, unsigned n) {
	const struct PsgChannel* const c = &p->channel[n];
	if (!(c->control & ON) || (c->control & DIRECT)) {
		return false;
	}
	return !(n == 1 && bent(p) && (p->lfoControl & LFO_HALT));
}

static void restart(struct Psg* p, unsigned n) {
	struct PsgChannel* const c = &p->channel[n];
	if (!moves(p, n)) {
		c->next = FOREVER;
	} else if (c->next == FOREVER) {
		c->next = p->now + period(p, n);
	}
}

static inline void step(struct Psg* p, struct Mixer* m, unsigned n) {
	struct PsgChannel* const c = &p->channel[n];
	int32_t const at = c->next;
	if (noisy(p, n)) {
		c->shift = c->shift >> 1 | ((c->shift ^ c->shift >> 11) & 1) << 17;
	} else {
		c->index = (c->index + 1) & 31;
	}
	c->next += period(p, n);
	output(p, m, n, at);
}

// Whole samples of a channel at a very high pitch, each added in one go. The sums are the same as step by step's.
static void wholeSamples(struct Psg* p, struct PsgFast* fast, struct Mixer* m, unsigned n, int32_t now) {
	struct PsgChannel* const c = &p->channel[n];
	int32_t const each = c->period;
	if (fast->channel[n].period != each || memcmp(fast->channel[n].wave, c->wave, sizeof c->wave)) {
		fast->channel[n].period = each;
		memcpy(fast->channel[n].wave, c->wave, sizeof c->wave);
		memset(fast->channel[n].made, 0, sizeof fast->channel[n].made);
	}
	uint8_t const level = c->control & 31;
	uint32_t const left = (uint32_t) gain(p->balance >> 4, c->balance >> 4, level);
	uint32_t const right = (uint32_t) gain(p->balance & 15, c->balance & 15, level);
	int32_t sample = c->next / MIXER_PHASES;
	int32_t within = c->next % MIXER_PHASES;
	int32_t const end = now / MIXER_PHASES < MIXER_ROOM ? now / MIXER_PHASES : MIXER_ROOM;
	unsigned index = c->index;
	for (; sample < end; sample++) {
		unsigned const which = index * (unsigned) each + (unsigned) within;
		int32_t* const sums = fast->channel[n].sample[which];
		if (!(fast->channel[n].made[which / 64] >> which % 64 & 1)) {
			fast->channel[n].made[which / 64] |= UINT64_C(1) << which % 64;
			memset(sums, 0, sizeof fast->channel[n].sample[which]);
			unsigned from = index;
			for (int32_t t = within; t < MIXER_PHASES; t += each) {
				unsigned const to = (from + 1) & 31;
				int32_t const change = 2 * (c->wave[to] - c->wave[from]);
				for (unsigned i = 0; i < MIXER_TAPS; i++) {
					sums[i] += mixerStep[t][i] * change;
				}
				from = to;
			}
		}
		int32_t* const l = m->left + sample;
		int32_t* const r = m->right + sample;
		for (unsigned i = 0; i < MIXER_TAPS; i++) {
			l[i] = (int32_t) ((uint32_t) l[i] + (uint32_t) sums[i] * left);
			r[i] = (int32_t) ((uint32_t) r[i] + (uint32_t) sums[i] * right);
		}
		int32_t const count = (MIXER_PHASES - within + each - 1) / each;
		index = (index + (unsigned) count) & 31;
		within += count * each - MIXER_PHASES;
	}
	c->index = (uint8_t) index;
	c->next = sample * MIXER_PHASES + within;
	int32_t const v = p->centred ? 2 * c->wave[index] - 31 : 2 * c->wave[index];
	c->left = v * (int32_t) left;
	c->right = v * (int32_t) right;
}

static void runChannel(struct Psg* p, struct PsgFast* fast, struct Mixer* m, unsigned n, int32_t now) {
	struct PsgChannel* const c = &p->channel[n];
	if (c->next >= now) {
		return;
	}
	// The first step always goes by itself: from then on, what the channel gives is what its registers say
	step(p, m, n);
	if (fast && c->next < now && !noisy(p, n)) {
		int32_t const each = period(p, n);
		uint8_t const level = c->control & 31;
		if (!gain(p->balance >> 4, c->balance >> 4, level) && !gain(p->balance & 15, c->balance & 15, level)) {
			int32_t const count = (now - c->next + each - 1) / each;
			c->index = (uint8_t) ((c->index + count) & 31);
			c->next += count * each;
			return;
		}
		if (each <= PSG_FAST_PERIOD && c->next >= 0) {
			// Up to the next sample's start, then whole ones
			int32_t const start = (c->next / MIXER_PHASES + 1) * MIXER_PHASES;
			while (c->next < start && c->next < now) {
				step(p, m, n);
			}
			if (c->next >= start && c->next / MIXER_PHASES < now / MIXER_PHASES && c->next / MIXER_PHASES < MIXER_ROOM) {
				wholeSamples(p, fast, m, n, now);
			}
		}
	}
	while (c->next < now) {
		step(p, m, n);
	}
}

void psgRun(struct Psg* p, struct PsgFast* fast, struct Mixer* m, int32_t now) {
	unsigned first = 0;
	if (bent(p)) {
		// These two go together, since one bends the other
		for (;;) {
			unsigned const n = p->channel[1].next <= p->channel[0].next;
			if (p->channel[n].next >= now) {
				break;
			}
			step(p, m, n);
		}
		first = 2;
	}
	for (unsigned n = first; n < 6; n++) {
		runChannel(p, fast, m, n, now);
	}
	p->now = now;
}

void psgWrite(struct Psg* p, struct PsgFast* fast, struct Mixer* m, int32_t now, unsigned address, uint8_t value) {
	psgRun(p, fast, m, now);
	unsigned const n = p->select;
	struct PsgChannel* const c = n < 6 ? &p->channel[n] : NULL;
	switch (address) {
	case 0:
		p->select = value & 7;
		return;
	case 1:
		p->balance = value;
		for (unsigned i = 0; i < 6; i++) {
			output(p, m, i, now);
		}
		return;
	case 8:
		p->lfoPeriod = value;
		return;
	case 9:
		p->lfoControl = value & 0x83;
		if (value & LFO_HALT) {
			p->channel[1].index = 0;
		}
		restart(p, 1);
		output(p, m, 1, now);
		return;
	default:
		break;
	}
	if (!c) {
		return;
	}
	switch (address) {
	case 2:
		c->period = (c->period & 0xF00) | value;
		break;
	case 3:
		c->period = (uint16_t) ((c->period & 0xFF) | (value & 15) << 8);
		break;
	case 4:
		c->control = value;
		if (value & DIRECT) {
			c->index = 0;
		}
		break;
	case 5:
		c->balance = value;
		break;
	case 6:
		if (c->control & DIRECT) {
			c->direct = value & 31;
		} else if (!(c->control & ON)) {
			c->wave[c->index] = value & 31;
			c->index = (c->index + 1) & 31;
		}
		break;
	case 7:
		if (n >= 4) {
			bool const was = noisy(p, n);
			c->noise = value;
			if (was != noisy(p, n)) {
				c->next = FOREVER;
			}
		}
		break;
	default:
		return;
	}
	restart(p, n);
	output(p, m, n, now);
}

void psgRebase(struct Psg* p, int32_t by) {
	p->now -= by;
	for (unsigned n = 0; n < 6; n++) {
		if (p->channel[n].next != FOREVER) {
			p->channel[n].next -= by;
		}
	}
}

void psgPowerOn(struct Psg* p) {
	bool const centred = p->centred;
	memset(p, 0, sizeof(*p));
	p->centred = centred;
	for (unsigned n = 0; n < 6; n++) {
		p->channel[n].shift = 1;
		p->channel[n].next = FOREVER;
	}
}

void psgLoaded(struct Psg* p) {
	p->select &= 7;
	p->lfoControl &= 0x83;
	for (unsigned n = 0; n < 6; n++) {
		struct PsgChannel* const c = &p->channel[n];
		for (unsigned i = 0; i < 32; i++) {
			c->wave[i] &= 31;
		}
		c->index &= 31;
		c->period &= 0xFFF;
		c->direct &= 31;
		c->shift = (c->shift & 0x3FFFF) ? c->shift & 0x3FFFF : 1;
		int32_t const loudest = 62 * gains[0];
		c->left = c->left > loudest ? loudest : c->left < -loudest ? -loudest : c->left;
		c->right = c->right > loudest ? loudest : c->right < -loudest ? -loudest : c->right;
		int32_t const longest = 4096 * 256;
		if (!moves(p, n)) {
			c->next = FOREVER;
		} else if (c->next < p->now || c->next > p->now + longest) {
			c->next = p->now + period(p, n);
		}
	}
}
