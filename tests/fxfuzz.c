/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// fxfuzz [rounds [seed [bios [disc [frames]]]]]: the PC-FX's save states. One of a running machine gives the same
// pictures and sound again; those with bytes changed at random are loaded and run on from, which
// -fsanitize=address,undefined watches. Without a BIOS a program made up of random bytes runs.

#include "fx/fx.h"
#include "image.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t seed = 1;

static uint32_t next(void) {
	seed ^= seed << 13;
	seed ^= seed >> 17;
	return seed ^= seed << 5;
}

static uint32_t run(struct Fx* f, unsigned frames) {
	uint32_t hash = 1;
	for (unsigned n = 0; n < frames; n++) {
		f->buttons[0] = n * 37 & 0xFFF;
		fxRunFrame(f);
		for (unsigned i = 0; i < FX_HEIGHT * FX_WIDTH; i++) {
			hash = hash * 31 + f->picture[i];
		}
		for (unsigned i = 0; i < 2 * f->soundFrames; i++) {
			hash = hash * 31 + (uint16_t) f->sound[i];
		}
	}
	return hash;
}

int main(int argc, char** argv) {
	unsigned const rounds = argc > 1 ? (unsigned) atoi(argv[1]) : 40;
	seed = argc > 2 ? (uint32_t) atoi(argv[2]) | 1 : 1;
	struct Fx* const f = calloc(1, sizeof *f);
	uint8_t* const bios = calloc(1, FX_BIOS);
	size_t const n = fxStateSize();
	uint8_t* const good = malloc(n);
	uint8_t* const bad = malloc(n);
	if (!f || !bios || !good || !bad) {
		return 2;
	}
	FILE* const file = argc > 3 ? fopen(argv[3], "rb") : NULL;
	if (argc > 3 && (!file || fread(bios, 1, FX_BIOS, file) != FX_BIOS)) {
		fprintf(stderr, "fxfuzz: %s isn't a BIOS\n", argv[3]);
		return 2;
	}
	if (file) {
		fclose(file);
	}
	for (unsigned i = 0; !file && i < 0x8000; i++) {
		bios[i] = (uint8_t) next();
	}
	fxLoad(f, bios, FX_BIOS);
	struct Disc* const image = argc > 4 ? discOpen(argv[4]) : NULL;
	if (image) {
		struct PceDisc const disc = imageDisc(image);
		fxInsert(f, &disc);
	}
	if (!file) {
		// The made-up program soon stops, so the chips get something to do from here
		for (unsigned i = 0; i < sizeof f->s.kram / 2; i++) {
			f->s.kram[i] = (uint16_t) next();
		}
		for (unsigned i = 0; i < 128; i++) {
			f->s.king[i] = next();
		}
		for (unsigned i = 0; i < 512; i++) {
			f->s.colours[i] = (uint16_t) next();
			fxColour(f, i);
		}
		f->s.mixer[0] = 0x7F00;
		f->s.voiceControl = 12;
		memset(f->s.loud, 40, sizeof f->s.loud);
	}
	unsigned const frames = argc > 5 ? (unsigned) atoi(argv[5]) : 5;
	for (unsigned i = 0; i < frames; i++) {
		f->buttons[0] = i % 100 < 6 && i > 650 ? i / 100 & 1 ? 0x80 : 1 : 0;
		fxRunFrame(f);
	}
	fxSave(f, good);
	uint32_t const first = run(f, 10);
	bool const took = fxLoadState(f, good, n);
	fxSave(f, bad);
	bool const kept = !memcmp(good, bad, n);
	uint32_t const again = run(f, 10);
	printf("a state replays: %s\n", took && kept && first == again ? "right" : "WRONG");
	memcpy(bad, good, n);
	bad[0] ^= 1;
	bool const refused = !fxLoadState(f, bad, n) && !fxLoadState(f, good, n - 1);
	printf("what isn't one is refused: %s\n", refused ? "right" : "WRONG");

	size_t const machine = 16, drive = machine + sizeof(struct FxState), video = drive + offsetof(struct CdState, adpcm);
	size_t const small = offsetof(struct FxState, ram);
	for (unsigned r = 0; r < rounds; r++) {
		memcpy(bad, good, n);
		for (unsigned i = 1 + next() % 40; i; i--) {
			size_t at;
			switch (next() % 6) {
			case 0: at = machine + next() % (n - machine); break;
			case 1:
			case 2: at = machine + next() % small; break;
			case 3: at = machine + offsetof(struct FxState, vdc) + next() % 400; break;
			case 4: at = drive + next() % (video - drive); break;
			default: at = video + next() % 160; break;
			}
			bad[at] = next() % 3 ? (uint8_t) next() : next() & 1 ? 0xFF : 0;
		}
		if (fxLoadState(f, bad, n)) {
			run(f, 3);
		}
	}
	printf("%u spoilt states run\n", rounds);
	if (image) {
		discClose(image);
	}
	free(good);
	free(bad);
	free(bios);
	free(f);
	return took && first == again && refused ? 0 : 1;
}
