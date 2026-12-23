/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// fxrun <bios> [frames] [every]: runs a PC-FX with no disc, says what it does that nothing answers, and
// writes a picture (fNNNN.ppm) every so many frames.

#include "fx/fx.h"

#include <stdio.h>
#include <stdlib.h>

static unsigned frame;

static void unknown(struct Fx* f, uint32_t port, uint32_t value, bool write) {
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

int main(int argc, char** argv) {
	static struct Fx fx;
	static uint8_t bios[FX_BIOS + 1];
	FILE* const file = argc > 1 ? fopen(argv[1], "rb") : NULL;
	size_t const size = file ? fread(bios, 1, sizeof bios, file) : 0;
	if (!fxLoad(&fx, bios, size)) {
		fprintf(stderr, "fxrun <bios> [frames] [every]\n");
		return 1;
	}
	fx.unknown = unknown;
	unsigned const frames = argc > 2 ? (unsigned) atoi(argv[2]) : 600, every = argc > 3 ? (unsigned) atoi(argv[3]) : 60;
	for (frame = 1; frame <= frames && !fx.s.cpu.dead; frame++) {
		fxRunFrame(&fx);
		if (frame % every) {
			continue;
		}
		const struct FxState* const s = &fx.s;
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
	printf("mixer\n");
	if (fx.s.cpu.dead) {
		printf("frame %u: the processor stopped at %08X, %08X\n", frame, fx.s.cpu.pc, fx.s.cpu.ecr);
	}
	return 0;
}
