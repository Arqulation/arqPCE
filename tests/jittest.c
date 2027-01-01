/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Programs made at random, run by the PC-FX's exact processor and by its recompiler: the machine must end every frame
// the same to the byte. jittest [first seed] [seeds] [frames]

#include "fx/jit.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CODE (base + 0x10000)
#define NEXT (base + 0xF000) // the program that picks the next block
#define BLOCKS 128
#define BLOCK 64
#define DATA (base + 0x40000)

static uint32_t base; // the memory's first megabyte or its second
static uint32_t apart; // how much further every other block is
static uint32_t seed;

static uint32_t any(void) {
	seed ^= seed << 13;
	seed ^= seed >> 17;
	seed ^= seed << 5;
	return seed;
}

static uint32_t below(uint32_t n) {
	return any() % n;
}

static uint8_t* at;

static void put(uint32_t v) {
	at[0] = (uint8_t) v;
	at[1] = (uint8_t) (v >> 8);
	at += 2;
}

static void op(unsigned code, unsigned r2, unsigned r1) {
	put(code << 10 | r2 << 5 | r1);
}

// r2 picks the next block, r3 to r5 hold addresses, and r28 counts rounds: they are left alone
static unsigned to(void) {
	unsigned const n = below(32);
	return (n >= 2 && n <= 5) || n == 28 ? n / 2 + 6 : n;
}

static uint32_t place(unsigned b) {
	return CODE + b * BLOCK + (b & 1 ? apart : 0);
}

static uint32_t target(void) {
	return place(below(BLOCKS));
}

static void instruction(uint32_t pc, bool rewrites, bool stuck) {
	static const uint8_t simple[] = { 0x00, 0x01, 0x01, 0x02, 0x03, 0x03, 0x04, 0x05, 0x07, 0x08, 0x0A, 0x0C, 0x0D, 0x0E, 0x0F, 0x10, 0x11, 0x11, 0x12, 0x13, 0x13, 0x14, 0x15, 0x17 };
	static const uint8_t wide[] = { 0x28, 0x29, 0x2C, 0x2D, 0x2E, 0x2F };
	static const uint8_t loads[] = { 0x30, 0x31, 0x33 }, stores[] = { 0x34, 0x35, 0x37 };
	unsigned const kind = below(100);
	if (kind < 50) {
		op(simple[below(sizeof simple)], to(), below(32));
	} else if (kind < 62) {
		op(wide[below(sizeof wide)], to(), below(32));
		put(below(3) ? below(64) - 32 : any());
	} else if (kind < 74) {
		op(loads[below(3)], to(), 3);
		put(below(0x400));
	} else if (kind < 85) {
		op(stores[below(3)], below(32), 3);
		put(below(0x400));
	} else if (kind < 86 && rewrites) {
		op(stores[below(3)], below(32), 4);
		put(below(BLOCKS * BLOCK));
	} else if (kind < 88) {
		op(loads[below(3)], to(), below(32)); // from anywhere
		put(any());
	} else if (kind < 90) {
		// Ports that tell something: the pads, the mixer, King, the interrupts and the timer
		static const uint16_t ports[] = { 0x000, 0x040, 0x300, 0x400, 0x500, 0x600, 0x604, 0xE00, 0xE40, 0xF00, 0xF80, 0xFC0 };
		static const uint8_t in[] = { 0x38, 0x39, 0x3B };
		// (r5 has where they are as memory)
		bool const io = below(2);
		op(io ? in[below(3)] : loads[below(3)], to(), io ? 0 : 5);
		put(ports[below(12)]);
	} else if (kind < 91) {
		static const uint16_t ports[] = { 0x000, 0x300, 0x400, 0x500, 0x600, 0x604, 0xF80 };
		static const uint8_t out[] = { 0x3C, 0x3D, 0x3F };
		bool const io = below(2);
		op(io ? out[below(3)] : stores[below(3)], below(32), io ? 0 : 5);
		put(ports[below(7)]);
	} else if (kind < 93) {
		op(below(2) ? 0x09 : 0x0B, to(), below(32));
	} else if (kind < 94) {
		op(0x3E, to(), below(32));
		put((uint32_t[]) { 0, 2, 3, 4, 5, 6, 7, 11 }[below(8)] << 10);
	} else if (kind < 95) {
		op(below(2) ? 0x1D : 0x18, to(), below(2) ? 5 : 4);
	} else {
		// A branch forwards or back, not always taken
		uint32_t const there = stuck && !below(4) ? pc - 2 * below(20) : pc + 2 + 2 * below(12);
		put(0x8000 | below(16) << 9 | ((there - pc) & 0x1FE));
	}
}

static void program(struct Fx* f, bool rewrites, bool stuck) {
	for (unsigned n = 0; n < FX_RAM; n += 4) {
		uint32_t const v = n >= DATA && n < DATA + 0x800 ? any() : 0;
		memcpy(f->s.ram + n, &v, 4);
	}
	at = f->s.ram + NEXT;
	op(0x2F, 1, 0); // a number at random from the last one
	put(0x41C6);
	op(0x2C, 1, 1);
	put(0x4E6D);
	op(0x08, 2, 1);
	op(0x29, 2, 2);
	put(0x3039);
	op(0x00, 1, 2);
	op(0x15, 1, 16);
	op(0x2D, 1, 1);
	put(BLOCKS - 1);
	op(0x14, 1, 6);
	op(0x01, 1, 4);
	op(0x06, 0, 1);
	for (unsigned b = 0; b < BLOCKS; b++) {
		uint32_t const start = place(b);
		at = f->s.ram + start;
		unsigned const size = 4 + 2 * below(20);
		bool const rounds = !below(3);
		uint32_t back = start;
		if (rounds) {
			op(0x10, 28, 1 + below(15));
			back += 2;
			if (!below(4)) { // many
				op(0x14, 28, 5);
				back += 2;
			}
		}
		while (at < f->s.ram + start + size) {
			instruction((uint32_t) (at - f->s.ram), rewrites, stuck);
		}
		if (rounds) {
			op(0x11, 28, 31);
			put(0x8000 | (below(2) ? 10 : 15) << 9 | ((back - (uint32_t) (at - f->s.ram)) & 0x1FE)); // while not 0, or more
		}
		uint32_t const pc = (uint32_t) (at - f->s.ram);
		uint32_t const there = below(3) || b == BLOCKS - 1 ? NEXT : place(b + 1 + below(BLOCKS - b - 1));
		if (below(3)) {
			uint32_t const by = there - pc;
			put(0x2A << 10 | (below(4) ? 0 : 1 << 10) | (by >> 16 & 0x3FF));
			put(by);
		} else {
			// movhi, movea, jmp
			op(0x2F, 1, 0);
			put((there + 0x8000) >> 16);
			op(0x28, 1, 1);
			put(there);
			op(0x06, 0, 1);
		}
	}
}

static void handlers(uint8_t* bios) {
	for (unsigned n = 0; n < 0x20; n++) {
		at = bios + FX_BIOS - 0x200 + 16 * n;
		if (n < 0x10) {
			// The timer's interrupt answered, by its port
			op(0x10, 20, 3);
			op(0x3D, 20, 0);
			put(0xF00);
		} else if (n != 0x1A && n != 0x1B && n != 0x1C) {
			// Past the instruction that couldn't be done, of two bytes or (floating point) four
			op(0x1D, 20, 0);
			op(0x11, 20, n == 0x16 ? 4 : 2);
			op(0x1C, 20, 0);
		}
		op(0x19, 0, 0); // RETI
	}
}

int main(int argc, char** argv) {
	uint32_t const first = argc > 1 ? (uint32_t) atoi(argv[1]) : 1, seeds = argc > 2 ? (uint32_t) atoi(argv[2]) : 200;
	unsigned const frames = argc > 3 ? (unsigned) atoi(argv[3]) : 4;
	struct Fx* const f[2] = { calloc(1, sizeof(struct Fx)), calloc(1, sizeof(struct Fx)) };
	uint8_t* const bios = calloc(1, FX_BIOS);
	size_t const size = fxStateSize();
	uint8_t* const state[2] = { malloc(size), malloc(size) };
	handlers(bios);
	unsigned wrong = 0;
	for (uint32_t n = first; n < first + seeds; n++) {
		for (unsigned k = 0; k < 2; k++) {
			jitFree(f[k]);
			setenv("ARQPCE_JITSMALL", n % 2 ? "1" : "0", 1); // so that code memory is used again and again
			fxLoad(f[k], bios, FX_BIOS);
			if (k && !jitInit(f[k])) {
				printf("no recompiler here\n");
				return 0;
			}
			uint32_t const mixed = n * 2654435761u;
			fxSetSpeed(f[k], mixed >> 27 & 1 ? 100 : 25 + (mixed >> 28) * 25, 100); // half of them at 25 to 400%
			seed = n * 2654435761u | 1;
			base = n % 4 == 2 ? 0x1A0000 : 0;
			apart = n % 4 == 3 ? 0x100000 : 0;
			bool const rewrites = n % 4 == 0, interrupts = n % 3 == 0;
			program(f[k], rewrites, n % 8 == 1);
			struct V810* const c = &f[k]->s.cpu;
			for (unsigned r = 1; r < 32; r++) {
				c->r[r] = below(4) ? any() : below(64);
			}
			c->r[2] = any();
			c->r[3] = DATA;
			c->r[4] = CODE;
			c->r[5] = 0x80000000;
			c->pc = target();
			c->chcw = n % 11 < 4 ? 0 : 2;
			c->psw = interrupts ? 0 : V810_ID;
			if (n % 7 < 3) { // the address trap: often where nothing is, as games have it
				c->psw |= V810_AE;
				c->adtre = n % 7 ? target() + 2 * below(12) : 0;
			}
			if (interrupts) {
				f[k]->s.timerControl = 3;
				f[k]->s.timerPeriod = (uint16_t) (20 + below(200));
				f[k]->s.timerAt = 300;
				f[k]->s.mask = 0;
			}
		}
		for (unsigned frame = 1; frame <= frames; frame++) {
			for (unsigned k = 0; k < 2; k++) {
				fxRunFrame(f[k]);
				fxSave(f[k], state[k]);
			}
			if (memcmp(state[0], state[1], size)) {
				const struct V810* const a = &f[0]->s.cpu;
				const struct V810* const b = &f[1]->s.cpu;
				printf("seed %u frame %u: pc %08X %08X, psw %X %X, clock %d %d", n, frame, a->pc, b->pc, a->psw, b->psw, a->clock, b->clock);
				for (unsigned r = 0; r < 32; r++) {
					if (a->r[r] != b->r[r]) {
						printf(", r%u %X %X", r, a->r[r], b->r[r]);
					}
				}
				for (unsigned r = 0; r < 128; r++) {
					if (a->tag[r] != b->tag[r]) {
						printf(", tag %u %X %X", r, a->tag[r], b->tag[r]);
						break;
					}
				}
				printf("\n");
				wrong++;
				break;
			}
			// Half the time on from a state, as run-ahead does
			if (n % 5 == 0) {
				fxLoadState(f[1], state[0], size);
			}
		}
		if (getenv("JITTEST_ENDS")) {
			const struct V810* const c = &f[1]->s.cpu;
			printf("seed %u: pc %08X psw %X ecr %X eipc %08X level %d halted %d dead %d loaded %d stored %d r5 %X control %d irq %d at %d period %d mask %X\n", n, c->pc, c->psw, c->ecr, c->eipc, c->level,
				c->halted, c->dead, c->loaded, c->stored, c->r[5], f[1]->s.timerControl, f[1]->s.timerIrq, f[1]->s.timerAt, f[1]->s.timerPeriod, f[1]->s.mask);
		}
		if (wrong >= 10) {
			break;
		}
	}
	for (unsigned k = 0; k < 2; k++) {
		jitFree(f[k]);
		free(f[k]);
		free(state[k]);
	}
	free(bios);
	printf("%u programs went another way\n", wrong);
	return wrong != 0;
}
