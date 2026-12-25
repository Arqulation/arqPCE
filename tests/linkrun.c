/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// linkrun [options] game [second game]: runs two consoles on a link cable, with no window.
//   --frames N           how many
//   --hold P:A-B:KEYS    player P (1 or 2, or 0 for both) holds these from frame A to before B: U D L R, 1 2,
//                        S(elect), N (Run)
//   --ppm N:FILE         both pictures of frame N, side by side
//   --states             a state saved and loaded before every frame
//   --hash               a hash of all pictures and sound
//   --unplugged          no cable
#include "pce.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint64_t mix(uint64_t h, const void* data, size_t size) {
	const uint8_t* const b = data;
	for (size_t i = 0; i < size; i++) {
		h = (h ^ b[i]) * 0x100000001B3;
	}
	return h;
}

static struct Pce* start(const char* path) {
	static uint8_t rom[4 << 20];
	FILE* const f = fopen(path, "rb");
	size_t const size = f ? fread(rom, 1, sizeof rom, f) : 0;
	if (f) {
		fclose(f);
	}
	struct Pce* const p = calloc(1, sizeof *p);
	// Automatic's console
	if (!p || !pceLoad(p, rom, size, PCE_TURBOGRAFX)) {
		fprintf(stderr, "linkrun: %s can't be run\n", path);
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

static void picture(struct Pce* const p[2], const char* path) {
	FILE* const f = fopen(path, "wb");
	if (!f) {
		return;
	}
	unsigned const h = p[0]->height > p[1]->height ? p[0]->height : p[1]->height;
	fprintf(f, "P6\n%u %u\n255\n", p[0]->width + p[1]->width, h);
	for (unsigned y = 0; y < h; y++) {
		for (unsigned i = 0; i < 2; i++) {
			for (unsigned x = 0; x < p[i]->width; x++) {
				uint32_t const c = y < p[i]->height ? p[i]->picture[y * p[i]->pitch + x] : 0;
				fputc(c >> 16 & 255, f), fputc(c >> 8 & 255, f), fputc(c & 255, f);
			}
		}
	}
	fclose(f);
}

int main(int argc, char** argv) {
	struct { unsigned player, from, to; uint16_t keys; } holds[256];
	struct { unsigned frame; const char* path; } shots[64];
	unsigned holdCount = 0, shotCount = 0, frames = 600;
	const char* games[2] = { NULL };
	bool states = false, hash = false, unplugged = false;
	for (int i = 1; i < argc; i++) {
		const char* const a = argv[i];
		const char* const v = i + 1 < argc ? argv[i + 1] : "";
		if (!strcmp(a, "--frames")) {
			frames = (unsigned) atoi(v), i++;
		} else if (!strcmp(a, "--hold") && holdCount < 256) {
			char keys[32] = "";
			if (sscanf(v, "%u:%u-%u:%31s", &holds[holdCount].player, &holds[holdCount].from, &holds[holdCount].to, keys) == 4) {
				holds[holdCount++].keys = keysOf(keys);
			}
			i++;
		} else if (!strcmp(a, "--ppm") && shotCount < 64) {
			shots[shotCount].frame = (unsigned) atoi(v);
			shots[shotCount++].path = strchr(v, ':') ? strchr(v, ':') + 1 : "frame.ppm";
			i++;
		} else if (!strcmp(a, "--states")) {
			states = true;
		} else if (!strcmp(a, "--hash")) {
			hash = true;
		} else if (!strcmp(a, "--unplugged")) {
			unplugged = true;
		} else {
			games[games[0] != NULL] = a;
		}
	}
	if (!games[0]) {
		fprintf(stderr, "linkrun [options] game [second game]\n");
		return 2;
	}
	struct Pce* const p[2] = { start(games[0]), start(games[1] ? games[1] : games[0]) };
	static struct PceLink link;
	if (!unplugged) {
		pceLink(&link, p[0], p[1]);
	}
	size_t const room = unplugged ? 0 : pceLinkStateSize(&link);
	uint8_t* const state = malloc(room + 1);
	uint64_t h = 0xCBF29CE484222325;
	for (unsigned n = 0; n < frames; n++) {
		for (unsigned i = 0; i < 2; i++) {
			p[i]->buttons[0] = 0;
			for (unsigned k = 0; k < holdCount; k++) {
				if ((!holds[k].player || holds[k].player == i + 1) && n >= holds[k].from && n < holds[k].to) {
					p[i]->buttons[0] |= holds[k].keys;
				}
			}
		}
		if (unplugged) {
			pceRunFrame(p[0]);
			pceRunFrame(p[1]);
		} else {
			if (states) {
				size_t const size = pceLinkSave(&link, state);
				if (!pceLinkLoad(&link, state, size)) {
					printf("state refused at frame %u\n", n);
					return 1;
				}
				uint8_t* const again = malloc(room + 1);
				if (!again || pceLinkSave(&link, again) != size || memcmp(state, again, size)) {
					printf("state changed when loaded at frame %u\n", n);
					return 1;
				}
				free(again);
			}
			pceLinkRunFrame(&link);
		}
		if (!p[1]->picture) {
			continue; // not a whole frame yet
		}
		for (unsigned i = 0; i < 2; i++) {
			for (unsigned y = 0; hash && y < p[i]->height; y++) {
				h = mix(h, p[i]->picture + y * p[i]->pitch, p[i]->width * 4);
			}
			h = hash ? mix(h, p[i]->sound, p[i]->soundFrames * 4) : h;
		}
		for (unsigned k = 0; k < shotCount; k++) {
			if (shots[k].frame == n) {
				picture(p, shots[k].path);
			}
		}
	}
	if (hash) {
		printf("%016llx\n", (unsigned long long) h);
	}
	printf("lines seen: %u %u %u %u\n", pceLinkReads[0], pceLinkReads[1], pceLinkReads[2], pceLinkReads[3]);
	pceUnlink(&link);
	free(state);
	for (unsigned i = 0; i < 2; i++) {
		pceUnload(p[i]);
		free(p[i]);
	}
	return 0;
}
