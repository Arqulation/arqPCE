/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// farrun [options] game: two consoles joined as on two devices (src/farlink.c), beside two on a cable (src/link.c), with
// no window and no network. Their pictures must be the same, and it's told how often each frame took the network.
//   --frames N, --hold P:A-B:KEYS   as linkrun's
//   --reset P:N                     player P's console is reset before frame N (the cable's isn't: nothing is compared then)
//   --each                          every frame that took it more than once
#include "pce.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t rom[4 << 20];
static size_t romSize;

static struct Pce* start(void) {
	struct Pce* const p = calloc(1, sizeof *p);
	if (!p || !pceLoad(p, rom, romSize, PCE_TURBOGRAFX)) {
		fprintf(stderr, "farrun: it can't be run\n");
		exit(2);
	}
	p->port[0] = PCE_PAD;
	return p;
}

static uint16_t keysOf(const char* s) {
	uint16_t keys = 0;
	for (; *s; s++) {
		keys |= *s == 'U' ? PCE_UP : *s == 'D' ? PCE_DOWN : *s == 'L' ? PCE_LEFT : *s == 'R' ? PCE_RIGHT : *s == '1' ? PCE_I
			: *s == '2' ? PCE_II : *s == 'S' ? PCE_SELECT : *s == 'N' ? PCE_RUN : 0;
	}
	return keys;
}

static uint64_t hashOf(const struct Pce* p) {
	uint64_t h = 0xCBF29CE484222325;
	for (unsigned y = 0; p->picture && y < p->height; y++) {
		for (unsigned x = 0; x < p->width; x++) {
			h = (h ^ p->picture[y * p->pitch + x]) * 0x100000001B3;
		}
	}
	return h;
}

int main(int argc, char** argv) {
	struct { unsigned player, from, to; uint16_t keys; } holds[256];
	unsigned holdCount = 0, frames = 600, resetPlayer = 0, resetAt = 0;
	bool each = false;
	const char* game = NULL;
	for (int i = 1; i < argc; i++) {
		char keys[16];
		if (!strcmp(argv[i], "--frames") && i + 1 < argc) {
			frames = (unsigned) atoi(argv[++i]);
		} else if (!strcmp(argv[i], "--hold") && i + 1 < argc && holdCount < 256 &&
			sscanf(argv[++i], "%u:%u-%u:%15s", &holds[holdCount].player, &holds[holdCount].from, &holds[holdCount].to, keys) == 4) {
			holds[holdCount++].keys = keysOf(keys);
		} else if (!strcmp(argv[i], "--reset") && i + 1 < argc) {
			sscanf(argv[++i], "%u:%u", &resetPlayer, &resetAt);
		} else if (!strcmp(argv[i], "--each")) {
			each = true;
		} else {
			game = argv[i];
		}
	}
	FILE* const file = game ? fopen(game, "rb") : NULL;
	if (!file || !(romSize = fread(rom, 1, sizeof rom, file))) {
		fprintf(stderr, "farrun [options] game\n");
		return 2;
	}
	fclose(file);
	struct Pce* p[2] = { start(), start() };
	struct Pce* q[2] = { start(), start() };
	static struct PceLink cable;
	pceLink(&cable, q[0], q[1]);
	struct PceFar* f[2] = { pceFarNew(p[0], 0), pceFarNew(p[1], 1) };
	unsigned trips[64] = { 0 }, most = 0, different = 0, apart = 0, first = 0;
	size_t bytes = 0, largest = 0;
	for (unsigned n = 0; n < frames; n++) {
		for (unsigned i = 0; i < 2; i++) {
			uint16_t keys = 0;
			for (unsigned k = 0; k < holdCount; k++) {
				keys |= (!holds[k].player || holds[k].player == i + 1) && n >= holds[k].from && n < holds[k].to ? holds[k].keys : 0;
			}
			p[i]->buttons[0] = q[i]->buttons[0] = keys;
			pceFarBegin(f[i], resetPlayer == i + 1 && resetAt == n);
		}
		pceLinkRunFrame(&cable);
		unsigned took = 0;
		while (!(pceFarDone(f[0]) & pceFarDone(f[1]))) {
			static uint8_t data[2][PCE_FAR_PACKET];
			size_t const size[2] = { pceFarSend(f[0], data[0]), pceFarSend(f[1], data[1]) };
			for (unsigned i = 0; i < 2; i++) {
				bytes += size[i];
				largest = size[i] > largest ? size[i] : largest;
				if (size[i] && !pceFarTake(f[!i], data[i], size[i])) {
					printf("frame %u: console %u didn't understand\n", n, !i + 1);
					return 1;
				}
			}
			if ((!size[0] && !size[1]) || ++took > 60000) {
				printf("frame %u: both wait\n", n);
				return 1;
			}
		}
		trips[took < 63 ? took : 63]++;
		most = took > most ? took : most;
		if (each && took > 1) {
			printf("frame %u: %u\n", n, took);
		}
		// The two take the second console's picture at moments a little apart, so it may be the cable's a frame before or after
		static uint64_t far[2][3], near[2][3];
		for (unsigned i = 0; i < 2 && !resetPlayer; i++) {
			memmove(far[i], far[i] + 1, 2 * sizeof **far);
			memmove(near[i], near[i] + 1, 2 * sizeof **near);
			far[i][2] = hashOf(p[i]);
			near[i][2] = hashOf(q[i]);
			if (n > 1 && far[i][1] != near[i][1]) {
				if (i && (far[i][1] == near[i][0] || far[i][1] == near[i][2])) {
					apart++;
				} else {
					first = different++ ? first : n - 1;
				}
			}
		}
	}
	printf("%u pictures differ", different);
	if (different) {
		printf(", from frame %u", first);
	}
	printf(", %u a frame apart; run again %u and %u times; %zu bytes a frame each way, %zu at most; ways a frame:", apart, pceFarReruns(f[0]), pceFarReruns(f[1]),
		bytes / 2 / frames, largest);
	for (unsigned i = 0; i < 64; i++) {
		if (trips[i]) {
			printf(" %u:%u", i, trips[i]);
		}
	}
	printf(", %u at most\n", most);
	return different != 0;
}
