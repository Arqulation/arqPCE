/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// statefuzz <game> [rounds] [seed] [disc [frames]]: loads save states with bytes changed at random and runs on from them.
// Built with -fsanitize=address,undefined it finds what a spoilt state could make the emulator do wrong;
// without, only a hang or a crash.

#include "image.h"
#include "pce.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t seed = 1;

static uint32_t next(void) {
	seed ^= seed << 13;
	seed ^= seed >> 17;
	return seed ^= seed << 5;
}

int main(int argc, char** argv) {
	FILE* const f = argc > 1 ? fopen(argv[1], "rb") : NULL;
	if (!f) {
		fprintf(stderr, "statefuzz <game> [rounds] [seed] [disc [frames]]\n");
		return 2;
	}
	static uint8_t rom[4 << 20];
	size_t const size = fread(rom, 1, sizeof rom, f);
	fclose(f);
	unsigned const rounds = argc > 2 ? (unsigned) atoi(argv[2]) : 200;
	seed = argc > 3 ? (uint32_t) atoi(argv[3]) | 1 : 1;
	enum PceModel const model = strstr(argv[1], ".sgx") ? PCE_SUPERGRAFX : PCE_PC_ENGINE;
	struct Pce* const p = calloc(1, sizeof *p);
	if (!p || !pceLoad(p, rom, size, model)) {
		return 2;
	}
	struct Disc* const image = argc > 4 ? discOpen(argv[4]) : NULL;
	if (image) {
		struct PceDisc const disc = imageDisc(image);
		pceAddCd(p, &disc, PCE_CD_ARCADE);
	}
	unsigned const frames = argc > 5 ? (unsigned) atoi(argv[5]) : 120;
	for (unsigned i = 0; i < frames; i++) {
		// RUN now and then, for a program that waits for it
		p->port[0] = PCE_PAD;
		p->buttons[0] = i % 300 > 290 ? PCE_RUN : 0;
		pceRunFrame(p);
	}
	size_t const n = pceStateSize(p);
	uint8_t* const good = malloc(n);
	uint8_t* const bad = malloc(n);
	size_t const used = pceSave(p, good);
	// The big memories take most of a state and can hold anything: aim at the rest
	size_t const first = 16;
	size_t const drive = first + sizeof(struct PceState);
	size_t const driveSmall = offsetof(struct CdState, adpcm);
	size_t const small = first + offsetof(struct PceState, ram);
	for (unsigned r = 0; r < rounds; r++) {
		memcpy(bad, good, used);
		unsigned const changes = 1 + next() % 40;
		for (unsigned i = 0; i < changes; i++) {
			size_t at;
			switch (next() % (image ? 8 : 4)) {
			case 0:
				at = first + next() % (used - first);
				break;
			case 4:
				at = drive + sizeof(struct CdState) + next() % sizeof(struct ArcadeState);
				break;
			case 5:
			case 6:
			case 7:
				at = drive + next() % driveSmall;
				break;
			case 1:
				at = first + next() % (small - first);
				break;
			case 2:
				at = first + next() % 1024;
				break;
			default:
				at = first + offsetof(struct PceState, vdc) + next() % 400;
				break;
			}
			bad[at] = next() % 3 ? (uint8_t) next() : next() & 1 ? 0xFF : 0;
		}
		p->mode = (enum PceMode) (r % 3);
		if (pceLoadState(p, bad, used)) {
			for (unsigned i = 0; i < 3; i++) {
				pceRunFrame(p);
			}
		}
	}
	printf("%u spoilt states run\n", rounds);
	free(good);
	free(bad);
	pceUnload(p);
	if (image) {
		discClose(image);
	}
	free(p);
	return 0;
}
