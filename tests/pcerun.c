/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// pcerun: runs a HuCard, or a card and a disc, with no window, for tests and timing.
//   pcerun [options] <game.pce>
//   --frames N       how many frames (600)
//   --model M        engine, turbografx or supergrafx
//   --cd FILE        a disc image for the CD-ROM² unit (or none: an open tray)
//   --card M         the unit's memory: plain, super, duo (a Duo's own) or arcade (arcade)
//   --american       the System Card is an American one
//   --quick          its fast drive
//   --cd-log         each command the drive gets, on stderr
//   --mode M         exact, balanced or fast
//   --hold F-T:KEYS  from frame F to T, the first player holds KEYS: letters of UDLRSN12 (S select, N run)
//   --play SEED      from frame 1500, both players press things at random, the same ones each time; and says when the
//                    picture stands still for 20 seconds
//   --ppm F:FILE     frame F's picture
//   --wav FILE       the sound
//   --hash           a hash of every frame's picture and sound, and one of the lot
//   --memory         hash the processor, its memory and the display's instead: what a program works with
//   --states         saves and loads the state every frame, which must change nothing
//   --every-sprite   no limit of 16 on a line
//   --overscan       everything a television shows
//   --time           how long it took
//   --moves          how much happens in the second half: changed pictures, different pictures, sound, commands
//   --trace FILE     what the program did last (pcetrace only: the same runner built to watch it)

#include "image.h"
#include "pce.h"
#ifdef PCE_TRACE
#include "trace.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static uint64_t mix(uint64_t h, const void* data, size_t size) {
	const uint8_t* const p = data;
	for (size_t i = 0; i < size; i++) {
		h = (h ^ p[i]) * UINT64_C(0x100000001B3);
	}
	return h;
}

static uint8_t* readFile(const char* path, size_t* size) {
	FILE* const f = fopen(path, "rb");
	if (!f) {
		return NULL;
	}
	fseek(f, 0, SEEK_END);
	*size = (size_t) ftell(f);
	rewind(f);
	uint8_t* const data = malloc(*size + 1);
	if (data && fread(data, 1, *size, f) != *size) {
		free(data);
		fclose(f);
		return NULL;
	}
	fclose(f);
	return data;
}

static void writePpm(const struct Pce* p, const char* path) {
	FILE* const f = fopen(path, "wb");
	if (!f) {
		return;
	}
	fprintf(f, "P6\n%u %u\n255\n", p->width, p->height);
	for (unsigned y = 0; y < p->height; y++) {
		for (unsigned x = 0; x < p->width; x++) {
			uint32_t const c = p->picture[y * p->pitch + x];
			uint8_t const rgb[3] = { (uint8_t) (c >> 16), (uint8_t) (c >> 8), (uint8_t) c };
			fwrite(rgb, 1, 3, f);
		}
	}
	fclose(f);
}

struct Hold {
	unsigned from, to;
	uint16_t keys;
};

static uint16_t keysOf(const char* s) {
	static const char letters[] = "12SNURDL";
	uint16_t keys = 0;
	for (; *s; s++) {
		const char* const at = strchr(letters, *s);
		keys |= at ? (uint16_t) (1 << (at - letters)) : 0;
	}
	return keys;
}

static unsigned nowFrame, commands, lastCommand;
static bool cdLog;

static void logCommand(const struct CdState* s, bool failed) {
	if (!failed) {
		commands++;
		lastCommand = nowFrame;
#ifdef PCE_TRACE
		traceCommand();
#endif
	}
	if (!cdLog) {
		return;
	}
	if (failed) {
		fprintf(stderr, "%6u   failed: %02X\n", nowFrame, s->sense);
		return;
	}
	fprintf(stderr, "%6u ", nowFrame);
	for (unsigned i = 0; i < s->length; i++) {
		fprintf(stderr, " %02X", s->command[i]);
	}
	fputc('\n', stderr);
}

int main(int argc, char** argv) {
	unsigned frames = 600;
	enum PceModel model = PCE_PC_ENGINE;
	enum PceMode mode = PCE_EXACT;
	bool hash = false, states = false, timed = false, overscan = false, everySprite = false, every = false, memory = false;
	const char* path = NULL;
	const char* wav = NULL;
	const char* cd = NULL;
	bool memoryBase = false;
	enum PceCdMemory card = PCE_CD_ARCADE;
	bool duo = false, american = false, quick = false, moves = false;
	uint32_t play = 0;
	const char* tracePath = NULL;
	struct Hold holds[256];
	unsigned holdCount = 0;
	struct { unsigned frame; const char* path; } shots[64];
	unsigned shotCount = 0;
	for (int i = 1; i < argc; i++) {
		const char* const a = argv[i];
		const char* const v = i + 1 < argc ? argv[i + 1] : "";
		if (!strcmp(a, "--frames")) {
			frames = (unsigned) atoi(v), i++;
		} else if (!strcmp(a, "--model")) {
			model = *v == 's' ? PCE_SUPERGRAFX : *v == 't' ? PCE_TURBOGRAFX : PCE_PC_ENGINE, i++;
		} else if (!strcmp(a, "--cd")) {
			cd = v, i++;
		} else if (!strcmp(a, "--american")) {
			american = true;
		} else if (!strcmp(a, "--memory-base")) {
			memoryBase = true;
		} else if (!strcmp(a, "--card")) {
			duo = *v == 'd', card = *v == 'p' ? PCE_CD_PLAIN : *v == 's' || *v == 'd' ? PCE_CD_SUPER : PCE_CD_ARCADE, i++;
		} else if (!strcmp(a, "--quick")) {
			quick = true;
		} else if (!strcmp(a, "--cd-log")) {
			cdLog = true;
		} else if (!strcmp(a, "--mode")) {
			mode = *v == 'f' ? PCE_FAST : *v == 'b' ? PCE_BALANCED : PCE_EXACT, i++;
		} else if (!strcmp(a, "--hold") && holdCount < 256) {
			char keys[32] = "";
			struct Hold* const h = &holds[holdCount];
			if (sscanf(v, "%u-%u:%31s", &h->from, &h->to, keys) == 3) {
				h->keys = keysOf(keys);
				holdCount++;
			}
			i++;
		} else if (!strcmp(a, "--play")) {
			play = (uint32_t) atoi(v) | 1u << 16, i++;
		} else if (!strcmp(a, "--ppm") && shotCount < 64) {
			shots[shotCount].frame = (unsigned) atoi(v);
			shots[shotCount++].path = strchr(v, ':') ? strchr(v, ':') + 1 : "frame.ppm";
			i++;
		} else if (!strcmp(a, "--wav")) {
			wav = v, i++;
		} else if (!strcmp(a, "--hash")) {
			hash = true;
		} else if (!strcmp(a, "--hashes")) {
			hash = every = true;
		} else if (!strcmp(a, "--memory")) {
			hash = memory = true;
		} else if (!strcmp(a, "--states")) {
			states = true;
		} else if (!strcmp(a, "--every-sprite")) {
			everySprite = true;
		} else if (!strcmp(a, "--overscan")) {
			overscan = true;
		} else if (!strcmp(a, "--time")) {
			timed = true;
		} else if (!strcmp(a, "--moves")) {
			moves = true;
		} else if (!strcmp(a, "--trace")) {
			tracePath = v, i++;
		} else {
			path = a;
		}
	}
	size_t size = 0;
	uint8_t* const rom = path ? readFile(path, &size) : NULL;
	struct Pce* const p = calloc(1, sizeof *p);
	if (!rom || !p || !pceLoad(p, rom, size, model) || (memoryBase && !pceAddMemoryBase(p))) {
		fprintf(stderr, "pcerun: %s can't be run\n", path ? path : "(no game)");
		return 2;
	}
	free(rom);
	struct Disc* image = NULL;
	if (cd) {
		struct PceDisc disc = { 0 };
		if (strcmp(cd, "none")) {
			image = discOpen(cd);
			if (!image) {
				fprintf(stderr, "pcerun: %s isn't a disc\n", cd);
				return 2;
			}
			disc = imageDisc(image);
		}
		if (!pceAddCd(p, image ? &disc : NULL, card)) {
			return 2;
		}
		p->cd->duo = duo;
		p->cd->american = american;
		p->cd->quick = quick;
		p->cd->log = logCommand;
	}
	p->mode = mode;
	p->overscan = overscan;
	p->everySprite = everySprite;
	p->port[0] = PCE_PAD;
	if (play) {
		p->port[1] = PCE_PAD;
		p->tap = true;
	}
	uint16_t pressed[2] = { 0 };
	uint64_t still = 0;
	unsigned since = 0;
	FILE* const w = wav ? fopen(wav, "wb") : NULL;
	uint32_t samples = 0;
	if (w) {
		uint8_t const blank[44] = { 0 };
		fwrite(blank, 1, 44, w);
	}
	uint8_t* const state = malloc(pceStateSize(p));
	uint64_t h = UINT64_C(0xCBF29CE484222325);
	uint64_t seen[256], lastPicture = 0;
	unsigned different = 0, changed = 0, heard = 0, early = 0;
	struct timespec t0, t1;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	for (unsigned n = 0; n < frames; n++) {
		nowFrame = n;
		p->buttons[0] = 0;
		for (unsigned i = 0; i < holdCount; i++) {
			p->buttons[0] |= n >= holds[i].from && n <= holds[i].to ? holds[i].keys : 0;
		}
		if (play && n >= 1500) {
			// Something else every third of a second, and the second player's the same ten frames later. The
			// directions stay down, the buttons only for a moment. Never SELECT and RUN at once: that's a reset.
			static const uint16_t some[16] = { 1, 1, 1, 1, 1, 2, 2, 8, 0x10, 0x20, 0x20, 0x40, 0x80, 0x21, 0x11, 0 };
			unsigned const step = n % 20;
			if (!step) {
				play = play * 1664525 + 1013904223;
				pressed[0] = some[play >> 28];
			} else if (step == 10) {
				pressed[1] = pressed[0];
			}
			p->buttons[0] = step < 6 ? pressed[0] : pressed[0] & 0xF0;
			p->buttons[1] = step >= 10 && step < 16 ? pressed[1] : pressed[1] & 0xF0;
		}
		if (states) {
			// A machine that just had the state put back must go on the same
			size_t const took = pceSave(p, state);
			bool const centred = p->s.psg.centred; // a setting, which a state leaves alone
			memset(&p->s, 0xA5, sizeof p->s);
			p->s.psg.centred = centred;
			if (p->cd) {
				memset(&p->cd->s, 0xA5, sizeof p->cd->s);
			}
			if (!pceLoadState(p, state, took)) {
				fprintf(stderr, "pcerun: a state was refused\n");
				return 1;
			}
			// Saved again it must be the same to the byte: netplay compares it with the other player's
			uint8_t* const again = malloc(pceStateSize(p));
			if (!again || pceSave(p, again) != took || memcmp(state, again, took)) {
				fprintf(stderr, "pcerun: frame %u: a state changed when it was loaded\n", n);
				return 1;
			}
			free(again);
		}
#ifdef PCE_TRACE
		traceFrame(n, frames);
#endif
		pceRunFrame(p);
		if (play) {
			uint64_t f = p->width;
			for (unsigned y = 0; y < p->height; y++) {
				f = mix(f, p->picture + y * p->pitch, p->width * 4);
			}
			if (f != still || n + 1 == frames) {
				if (n - since > 1200) {
					printf("the picture st%s still from frame %u to %u\n", f != still ? "ood" : "ands", since, n);
				}
				still = f;
				since = n;
			}
		}
		if (moves && n >= frames / 2) {
			uint64_t f = UINT64_C(0xCBF29CE484222325);
			for (unsigned y = 0; y < p->height; y++) {
				f = mix(f, p->picture + y * p->pitch, p->width * 4);
			}
			changed += n > frames / 2 && f != lastPicture;
			lastPicture = f;
			unsigned i = 0;
			while (i < different && seen[i] != f) {
				i++;
			}
			if (i == different && different < 256) {
				seen[different++] = f;
			}
			int low = 32767, high = -32768;
			for (unsigned k = 0; k < 2 * p->soundFrames; k++) {
				low = p->sound[k] < low ? p->sound[k] : low;
				high = p->sound[k] > high ? p->sound[k] : high;
			}
			heard += high - low > 64;
		} else {
			early = commands;
		}
		if (hash) {
			uint64_t f = UINT64_C(0xCBF29CE484222325);
			if (memory) {
				f = mix(f, &p->s.cpu, sizeof p->s.cpu);
				f = mix(f, p->s.ram, sizeof p->s.ram);
				if (p->cd) {
					f = mix(f, p->cd->s.ram, sizeof p->cd->s.ram);
					f = mix(f, p->cd->s.adpcm, sizeof p->cd->s.adpcm);
				}
				f = mix(f, p->s.colours, sizeof p->s.colours);
				f = mix(f, p->s.vdc[0].vram, sizeof p->s.vdc[0].vram);
				f = mix(f, p->s.vdc[1].vram, sizeof p->s.vdc[1].vram);
			}
			for (unsigned y = 0; y < p->height && !memory; y++) {
				f = mix(f, p->picture + y * p->pitch, p->width * 4);
			}
			f = mix(f, p->sound, p->soundFrames * 4);
			h = mix(h, &f, sizeof f);
			if (every) {
				printf("%u %016llx\n", n, (unsigned long long) f);
			}
		}
		if (w) {
			fwrite(p->sound, 4, p->soundFrames, w);
			samples += p->soundFrames;
		}
		for (unsigned i = 0; i < shotCount; i++) {
			if (shots[i].frame == n) {
				writePpm(p, shots[i].path);
			}
		}
	}
	clock_gettime(CLOCK_MONOTONIC, &t1);
	if (w) {
		uint32_t const bytes = samples * 4, rate = (uint32_t) (PCE_SOUND_RATE + 0.5);
		uint32_t const head[11] = { 0x46464952, bytes + 36, 0x45564157, 0x20746D66, 16, 0x00020001, rate, rate * 4, 0x00100004,
			0x61746164, bytes };
		rewind(w);
		fwrite(head, 4, 11, w);
		fclose(w);
	}
	if (hash) {
		printf("%016llx\n", (unsigned long long) h);
	}
	if (timed) {
		double const s = (double) (t1.tv_sec - t0.tv_sec) + (double) (t1.tv_nsec - t0.tv_nsec) * 1e-9;
		printf("%.0f frames a second\n", frames / s);
	}
	if (moves) {
		printf("moves: %u frames, %u changed, %u different, %u with sound, %u commands; %u in all, the last in frame %u\n",
			frames - frames / 2, changed, different, heard, commands - early, commands, lastCommand);
	}
	if (tracePath) {
#ifdef PCE_TRACE
		printf("card's memory: %s\n", traceRefused() < 0 ? "not asked" : traceRefused() ? "refused" : "there");
		FILE* const f = fopen(tracePath, "w");
		if (f) {
			traceWrite(p, f);
			fclose(f);
		}
#else
		fprintf(stderr, "pcerun: --trace is pcetrace's\n");
#endif
	}
	free(state);
	if (p->base) {
		unsigned full = 0;
		uint32_t sum = 0;
		for (unsigned n = 0; n < PCE_MEMORY_BASE; n++) {
			full += p->base->memory[n] != 0;
			sum = sum * 31 + p->base->memory[n];
		}
		printf("memory base: woken %u times, %u bytes not 0, %08x\n", memoryBaseWoken, full, sum);
	}
	pceUnload(p);
	if (image) {
		discClose(image);
	}
	free(p);
	return 0;
}
