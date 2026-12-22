/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include <stdint.h>

// OKI's MSM5205, which turns 4-bit ADPCM into sound: each nibble moves the level up or down by a step, and
// makes the next step larger or smaller.

struct Msm5205 {
	int16_t level; // 12 bits, signed
	uint8_t step;  // which of the 49 step sizes comes next
};

void msm5205Reset(struct Msm5205* m);
// The level after one more nibble. The chip's converter has 10 bits, so the lowest two are off.
int msm5205Next(struct Msm5205* m, unsigned nibble);
void msm5205Loaded(struct Msm5205* m);
