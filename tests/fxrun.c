/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// fxrun <bios> [frames] [every] [disc [buttons]]: runs a PC-FX, with a disc or an open tray, and says what it does that nothing answers, and
// presses the buttons (hexadecimal) for a moment every 100 frames once its menu is there, and
// writes a picture (fNNNN.ppm) every so many frames.

#include "fx/jit.h"
#include "image.h"

#include <math.h>
#include <stdio.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

static unsigned frame;
static unsigned long clipped, samples;
static double power;
static uint64_t hash = 0xCBF29CE484222325; // of every picture and sound

static void add(const void* data, size_t size) {
	const uint8_t* const p = data;
	for (size_t i = 0; i + 4 <= size; i += 4) {
		uint32_t v;
		memcpy(&v, p + i, 4);
		hash = (hash ^ v) * 0x100000001B3;
	}
}

static void unknown(struct Fx* f, uint32_t port, uint32_t value, bool write) {
	static bool lost;
	if (!lost && !write && port == f->s.cpu.pc && port >> 28 == 0xF) {
		lost = true;
		printf("frame %u: lost at %08X, registers", frame, port);
		for (unsigned i = 0; i < 32; i++) {
			printf(" %08X", f->s.cpu.r[i]);
		}
		printf("\n");
		FILE* const out = fopen("lost.bin", "wb");
		if (out) {
			fwrite(f->s.ram, 1, sizeof f->s.ram, out);
			fclose(out);
		}
	}
	static struct { uint32_t port, pc; bool write; } seen[400];
	static unsigned count;
	for (unsigned i = 0; i < count; i++) {
		if (seen[i].port == port && seen[i].write == write && seen[i].pc == f->s.cpu.pc) {
			return;
		}
	}
	if (count < 400) {
		seen[count].port = port;
		seen[count].pc = f->s.cpu.pc;
		seen[count++].write = write;
		printf("frame %u, %08X: %s %X%s %X\n", frame, f->s.cpu.pc, write ? "writes" : "reads", port & 0xFFFF0000 ? port : port,
			write ? "," : "", write ? value : 0);
	}
}

static void command(const struct CdState* s, bool failed) {
	static unsigned count;
	static uint8_t last;
	bool const poll = !s->command[0] || s->command[0] == 3;
	if (!(poll && (!last || last == 3)) && count++ < 400) {
		printf("frame %u, drive:", frame);
		for (unsigned i = 0; i < s->length; i++) {
			printf(" %02X", s->command[i]);
		}
		printf(failed ? " fails, %02X\n" : "\n", s->sense);
	}
	last = s->command[0];
}

static void fault(struct Fx* f, uint32_t code, uint32_t at) {
	static unsigned told;
	if (told++ < 20) {
		printf("frame %u: exception %X at %08X, from %08X\n", frame, code, at, f->s.cpu.r[31]);
	}
}

int main(int argc, char** argv) {
	static struct Fx fx;
	static uint8_t bios[FX_BIOS + 1];
	FILE* const file = argc > 1 ? fopen(argv[1], "rb") : NULL;
	size_t const size = file ? fread(bios, 1, sizeof bios, file) : 0;
	if (!fxLoad(&fx, bios, size)) {
		fprintf(stderr, "fxrun <bios> [frames] [every]\n");
		return 1;
	}
	jitInit(&fx);
	fx.unknown = unknown;
	fx.cd.log = command;
	if (argc > 4) {
		struct Disc* const image = discOpen(argv[4]);
		if (!image) {
			fprintf(stderr, "fxrun: %s isn't a disc\n", argv[4]);
			return 1;
		}
		struct PceDisc const disc = imageDisc(image);
		fxInsert(&fx, &disc);
	}
	fx.fault = fault;
	// FXVOLUME=music,voices: percent, to hear one without the other
	// FXSAVES: a file for the save memories, the console's 32 KiB and then the cartridge's 128
	FILE* const saves = getenv("FXSAVES") ? fopen(getenv("FXSAVES"), "rb") : NULL;
	if (saves) {
		printf("%zu bytes of saves\n", fread(fx.s.saves, 1, sizeof fx.s.saves, saves));
		fclose(saves);
	}
	if (getenv("FXVOLUME")) {
		sscanf(getenv("FXVOLUME"), "%d,%d", &fx.cd.musicVolume, &fx.cd.voiceVolume);
	}
	unsigned const frames = argc > 2 ? (unsigned) atoi(argv[2]) : 600, every = argc > 3 ? (unsigned) atoi(argv[3]) : 60;
	for (frame = 1; frame <= frames && !fx.s.cpu.dead; frame++) {
		// (and RUN, in turn with them)
		bool const press = argc > 5 && frame > 650 && frame % 100 < 6;
		fx.buttons[0] = !press ? 0 : frame / 100 & 1 ? 0x80 : (uint32_t) strtoul(argv[5], NULL, 16);
		// FXPLAY=seed: something else pressed every third of a second, at random but the same each time. With FXTALK it's
		// mostly button I, which gets further into a story.
		static uint32_t play, pressed;
		if (frame == 1 && getenv("FXPLAY")) {
			play = (uint32_t) atoi(getenv("FXPLAY")) | 1u << 16;
		}
		if (play && frame > 1500) { // (the disc is started from the BIOS's menu by then)
			if (frame % 20 == 0) {
				static const uint16_t any[16] = { 1, 1, 1, 1, 1, 2, 2, 0x80, 0x100, 0x200, 0x200, 0x400, 0x800, 0x201, 0x101, 0 };
				static const uint16_t talk[16] = { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0x400, 0x100, 0x200, 0x80 };
				const uint16_t* const some = getenv("FXTALK") ? talk : any;
				play = play * 1664525 + 1013904223;
				pressed = some[play >> 28];
			}
			// (the directions stay down, the buttons only for a moment)
			fx.buttons[0] = frame % 20 < 6 ? pressed : pressed & 0xF00;
			// The second pad has the same ten frames later: a game for two waits for its player for ever
			static uint32_t second;
			second = frame % 20 == 10 ? pressed : second;
			fx.buttons[1] = (frame + 10) % 20 < 6 ? second : second & 0xF00;
		}
		// FXKEYS=frame:buttons:frames,...: those held (hexadecimal) from then on for so long
		for (const char* k = getenv("FXKEYS"); k && *k; k = strchr(k, ',') ? strchr(k, ',') + 1 : NULL) {
			unsigned from, held, length;
			if (sscanf(k, "%u:%x:%u", &from, &held, &length) == 3 && frame >= from && frame < from + length) {
				fx.buttons[0] |= held;
			}
		}
		// FXSWAP=frame,disc: the tray opened then, and that disc in it two seconds later
		static unsigned swapAt;
		static char swapTo[1024];
		if (frame == 1 && getenv("FXSWAP")) {
			sscanf(getenv("FXSWAP"), "%u,%1023s", &swapAt, swapTo);
		}
		if (swapAt && frame == swapAt) {
			cdChangeDisc(&fx.cd, NULL);
			printf("tray open\n");
		} else if (swapAt && frame == swapAt + 120) {
			struct Disc* const other = discOpen(swapTo);
			if (other) {
				struct PceDisc const d = imageDisc(other);
				cdChangeDisc(&fx.cd, &d);
				printf("disc in\n");
			} else {
				printf("%s isn't a disc\n", swapTo);
			}
		}
		// With FXUNSEEN=n only every nth frame is seen, and the state after each must be as it would be
		fx.everySprite = getenv("FXEVERY") != NULL;
		fxSetSpeed(&fx, getenv("FXSPEED") ? (unsigned) atoi(getenv("FXSPEED")) : 2, 2); // in halves: 3 is 1.5 times
		fx.unseen = getenv("FXUNSEEN") && frame % (unsigned) atoi(getenv("FXUNSEEN"));
		fxRunFrame(&fx);
		// With FXEACH, what the processor and its memory are after each frame, to find where two runs part
		if (getenv("FXEACH")) {
			uint64_t const all = hash;
			hash = 0xCBF29CE484222325;
			add(&fx.s.cpu, offsetof(struct V810, loaded));
			uint64_t const cpu = hash;
			add(fx.s.cpu.tag, sizeof fx.s.cpu.tag);
			add(fx.s.ram, sizeof fx.s.ram);
			printf("each %u %016llX %016llX pc %08X clock %d\n", frame, (unsigned long long) cpu, (unsigned long long) hash, fx.s.cpu.pc, fx.s.cpu.clock);
			hash = all;
		}
		if (getenv("FXSTATES")) {
			static uint8_t* whole;
			whole = whole ? whole : malloc(fxStateSize());
			if (whole && frame % 10 == 5) {
				fxSave(&fx, whole);
				add(whole, fxStateSize());
			}
		}
		if (!getenv("FXSTATES")) { // (a hidden frame has none)
			add(fx.picture, sizeof fx.picture);
		}
		// How long the picture stays the same
		static uint32_t before;
		static unsigned since = 1;
		uint32_t now = 0;
		for (unsigned i = 0; i < sizeof fx.picture / sizeof *fx.picture; i++) {
			now = now * 31 + fx.picture[i];
		}
		if (now != before) {
			if (frame - since > 1200) {
				printf("the picture stood still from frame %u to %u\n", since, frame);
			}
			before = now;
			since = frame;
		}
		if (frame == frames && frame - since > 1200) {
			printf("the picture stands still from frame %u to the end\n", since);
		}
		add(fx.sound, 4 * fx.soundFrames);
		// With FXSTATE, every frame starts from a state, loaded over a machine with nothing of its own left
		if (getenv("FXSTATE")) {
			static uint8_t* state;
			state = state ? state : malloc(fxStateSize());
			if (!state) {
				return 1;
			}
			fxSave(&fx, state);
			memset(&fx.s, 0xA5, sizeof fx.s);
			memset(fx.video, 0xA5, sizeof fx.video);
			memset(fx.rainbow.tables, 0xA5, sizeof fx.rainbow.tables);
			memset(fx.yuv, 0xA5, sizeof fx.yuv);
			memset(&fx.cd.s, 0xA5, offsetof(struct CdState, adpcm));
			fx.videoAt = fx.videoScroll = 0;
			fx.videoLeft = fx.videoShown = 0;
			fx.cd.rawAt = -1;
			if (!fxLoadState(&fx, state, fxStateSize())) {
				printf("frame %u: its own state is refused\n", frame);
				return 1;
			}
			// Saved again it must be the same to the byte: netplay compares it with the other player's
			uint8_t* const again = malloc(fxStateSize());
			if (!again) {
				return 1;
			}
			fxSave(&fx, again);
			if (memcmp(state, again, fxStateSize())) {
				printf("frame %u: a state changed when it was loaded\n", frame);
				return 1;
			}
			free(again);
		}
		// The sound, with FXSOUND, as 16-bit stereo, and how loud it is
		static FILE* sound;
		if (getenv("FXSOUND")) {
			sound = sound ? sound : fopen("sound.raw", "wb");
			if (sound) {
				fwrite(fx.sound, 4, fx.soundFrames, sound);
			}
		}
		static int loudest;
		for (unsigned i = 0; i < 2 * fx.soundFrames; i++) {
			loudest = abs(fx.sound[i]) > loudest ? abs(fx.sound[i]) : loudest;
			clipped += fx.sound[i] == 32767 || fx.sound[i] == -32768;
			power += (double) fx.sound[i] * fx.sound[i];
			samples++;
		}
		if (frame % every) {
			continue;
		}
		// King's memory too, for the pictures it hands to the HuC6271
		if (getenv("FXKRAM")) {
			char kram[32];
			snprintf(kram, sizeof kram, "k%04u.bin", frame);
			FILE* const file = fopen(kram, "wb");
			if (file) {
				fwrite(fx.s.kram, 1, sizeof fx.s.kram, file);
				fclose(file);
			}
			printf("frame %u: video %X at %X from line %X, %X blocks, raster %X, pages %X\n", frame, fx.s.king[0x40], fx.s.king[0x41], fx.s.king[0x42],
				fx.s.king[0x43], fx.s.king[0x44], fx.s.king[0x0F]);
			printf("colours from %u:", (fx.s.mixer[7] & 127) * 2);
			for (unsigned i = 0; i < 512; i++) {
				printf("%s%04X", i % 32 ? " " : "\n  ", fx.s.colours[i]);
			}
			printf("\n");
		}
		const struct FxState* const s = &fx.s;
		printf("frame %u: loudest %d\n", frame, loudest);
		loudest = 0;
		printf("frame %u: %u strips of video, %u of them whole, last unknown kind %02X\n", frame, fx.videoStrips, fx.videoExact, fx.rainbow.unknown);
		printf("frame %u: pc %08X psw %05X mask %02X mixer %04X %04X %04X king modes %X order %X, displays %u+%u %u+%u, control %X %X\n", frame,
			s->cpu.pc, s->cpu.psw, s->mask, s->mixer[0], s->mixer[8], s->mixer[9], s->king[0x10], s->king[0x12],
			vdcLeft(&s->vdc[0]), s->vdc[0].width, vdcLeft(&s->vdc[1]), s->vdc[1].width, s->vdc[0].reg[5], s->vdc[1].reg[5]);
		char name[32];
		snprintf(name, sizeof name, "f%04u.ppm", frame);
		FILE* const out = fopen(name, "wb");
		if (!out) {
			return 1;
		}
		fprintf(out, "P6 %u %u 255\n", fx.width, fx.height);
		for (unsigned y = 0; y < fx.height; y++) {
			for (unsigned x = 0; x < fx.width; x++) {
				uint32_t const c = fx.picture[y * FX_WIDTH + x];
				fputc(c >> 16, out);
				fputc(c >> 8, out);
				fputc(c, out);
			}
		}
		fclose(out);
	}
	for (unsigned n = 0; n < 2; n++) {
		const struct Vdc* const v = &fx.s.vdc[n];
		for (unsigned i = 0; i < 64; i++) {
			const uint16_t* const e = v->sat + 4 * i;
			if (e[0] > 32 && e[0] < 304 && e[1]) {
				printf("display %u sprite %u: %d,%d pattern %X flags %04X\n", n, i, e[1] - 32, e[0] - 64, e[2], e[3]);
			}
		}
	}
	for (unsigned i = 0; i < 32; i++) {
		printf("%04X ", fx.s.mixer[i]);
	}
	printf("mixer\ndrive: phase %u request %u reading %u left %d at %u, wanted %d ahead %d, head due %d, king copying %u\n", fx.cd.s.phase, fx.cd.s.request, fx.cd.s.reading,
		fx.cd.s.left, fx.cd.s.at, fx.cd.s.wanted, fx.cd.s.ahead, fx.cd.s.headAt, fx.s.copying);
	printf("king:");
	for (unsigned i = 0; i < 0x60; i++) {
		printf("%s%X", i % 16 ? " " : "\n  ", fx.s.king[i]);
	}
	printf("\nking's program:");
	for (unsigned i = 0; i < 16; i++) {
		printf(" %04X", fx.s.program[i]);
	}
	printf("\n");
	for (unsigned i = 0; i < 32; i++) {
		printf("%08X ", fx.s.cpu.r[i]);
	}
	printf("registers, events %04X levels %04X %04X\n", fx.s.kingEvents, fx.s.priority[0], fx.s.priority[1]);
	for (unsigned n = 0; n < 2; n++) {
		const struct Vdc* const v = &fx.s.vdc[n];
		printf("display %u, status %02X irq %u:", n, v->status, v->irq);
		for (unsigned i = 0; i < 20; i++) {
			printf(" %04X", v->reg[i]);
		}
		printf("\n");
	}
	for (unsigned n = 0; n < 2; n++) {
		FILE* const out = fopen(n ? "vdc1.bin" : "vdc0.bin", "wb");
		if (out) {
			fwrite(fx.s.vdc[n].vram, 2, VDC_WORDS, out);
			fclose(out);
		}
	}
	FILE* const kram = fopen("kram.bin", "wb");
	if (kram) {
		fwrite(fx.s.kram, 1, sizeof fx.s.kram, kram);
		fclose(kram);
	}
	FILE* const kept = fopen("saves.bin", "wb");
	if (kept) {
		fwrite(fx.s.saves, 1, sizeof fx.s.saves, kept);
		fclose(kept);
	}
	FILE* const ram = fopen("ram.bin", "wb");
	if (ram) {
		fwrite(fx.s.ram, 1, sizeof fx.s.ram, ram);
		fclose(ram);
	}
	printf("clipped %lu of %lu samples, average level %.0f\n", clipped, samples, sqrt(power / (samples ? samples : 1)));
	printf("hash %016llX\n", (unsigned long long) hash);
	jitFree(&fx);
	if (fx.s.cpu.dead) {
		printf("frame %u: the processor stopped at %08X, %08X\n", frame, fx.s.cpu.pc, fx.s.cpu.ecr);
	}
	return 0;
}
