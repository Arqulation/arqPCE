/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// statefuzz <game> [rounds] [seed]: loads save states with bytes changed at random and runs on from them.
// Built with -fsanitize=address,undefined it finds what a spoilt state could make the emulator do wrong;
// without, only a hang or a crash.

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
		fprintf(stderr, "statefuzz <game> [rounds] [seed]\n");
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
	for (unsigned i = 0; i < 120; i++) {
		pceRunFrame(p);
	}
	size_t const n = pceStateSize();
	uint8_t* const good = malloc(n);
	uint8_t* const bad = malloc(n);
	pceSave(p, good);
	// The big memories take most of a state and can hold anything: aim at the rest
	size_t const first = 16;
	size_t const small = first + offsetof(struct PceState, ram);
	for (unsigned r = 0; r < rounds; r++) {
		memcpy(bad, good, n);
		unsigned const changes = 1 + next() % 40;
		for (unsigned i = 0; i < changes; i++) {
			size_t at;
			switch (next() % 4) {
			case 0:
				at = first + next() % (n - first);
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
		if (pceLoadState(p, bad, n)) {
			for (unsigned i = 0; i < 3; i++) {
				pceRunFrame(p);
			}
		}
	}
	printf("%u spoilt states run\n", rounds);
	free(good);
	free(bad);
	pceUnload(p);
	free(p);
	return 0;
}
