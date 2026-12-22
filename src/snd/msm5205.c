/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Written from OKI's description of its ADPCM and the MSM5205's data sheet.

#include "snd/msm5205.h"

#define STEPS 49

// 16 * 1.1^n
static const int16_t sizes[STEPS] = {
	16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209,
	230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552
};

void msm5205Reset(struct Msm5205* m) {
	m->level = 0;
	m->step = 0;
}

int msm5205Next(struct Msm5205* m, unsigned nibble) {
	int const size = sizes[m->step];
	int change = size >> 3;
	change += nibble & 1 ? size >> 2 : 0;
	change += nibble & 2 ? size >> 1 : 0;
	change += nibble & 4 ? size : 0;
	int const level = nibble & 8 ? m->level - change : m->level + change;
	// The data sheet: there's no protection from overflow, so past the top comes the bottom
	m->level = (int16_t) (((level + 2048) & 4095) - 2048);
	// Small moves make the next step a size smaller, large ones up to eight sizes larger
	int const step = m->step + (nibble & 4 ? 2 * (int) (nibble & 3) + 2 : -1);
	m->step = (uint8_t) (step < 0 ? 0 : step >= STEPS ? STEPS - 1 : step);
	return m->level & ~3;
}

void msm5205Loaded(struct Msm5205* m) {
	m->level = (int16_t) (((m->level + 2048) & 4095) - 2048);
	m->step = m->step < STEPS ? m->step : STEPS - 1;
}
