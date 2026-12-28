/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// chiptest: parts no public test program reaches, run on the whole machine and held to the manuals and to
// Charles MacDonald's notes: the timer, which interrupt comes first, when one is taken after CLI, how a
// HuCard's banks repeat, dumps with their bits reversed, and the SuperGrafx's priorities and windows.

#include "pce.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct Pce* p;
static uint8_t card[0x80 * 0x2000];
static unsigned bad;

static void check(const char* what, long got, long wanted) {
	bool const ok = got == wanted;
	printf("%-58s %6ld, wanted %6ld%s\n", what, got, wanted, ok ? "" : " WRONG");
	bad += !ok;
}

// A card whose program is code, at $E000, with every interrupt's handler where handlers says
static void boot(const uint8_t* code, size_t size, const uint16_t vectors[5], enum PceModel model) {
	memset(card, 0xEA, 0x2000);
	memcpy(card, code, size);
	for (unsigned i = 0; i < 5; i++) {
		card[0x1FF6 + 2 * i] = (uint8_t) vectors[i];
		card[0x1FF7 + 2 * i] = vectors[i] >> 8;
	}
	pceLoad(p, card, 0x2000, model);
}

static void interrupts(void) {
	// CSH; MPR0 = $FF, MPR1 = $F8; timer reload 3, on; CLI; then INX for ever. The timer's handler counts
	// in $2000 and keeps X's value there in $2010 on.
	static const uint8_t code[] = {
		0xD4,             // CSH
		0xA9, 0xFF, 0x53, 0x01, 0xA9, 0xF8, 0x53, 0x02, // TAM
		0xA2, 0xFF, 0x9A, // stack
		0x64, 0x00,       // STZ $00
		0xA9, 0x03, 0x8D, 0x00, 0x0C, // reload 3
		0xA9, 0x01, 0x8D, 0x01, 0x0C, // start
		0x58,             // CLI
		0xEA, 0x80, 0xFD, // NOP, back to it
	};
	uint8_t program[0x200];
	memset(program, 0xEA, sizeof program);
	memcpy(program, code, sizeof code);
	// $E100: the timer's handler
	static const uint8_t timer[] = { 0x8D, 0x03, 0x14, 0xE6, 0x00, 0x40 };
	memcpy(program + 0x100, timer, sizeof timer);
	uint16_t const vectors[5] = { 0xE180, 0xE180, 0xE100, 0xE180, 0xE000 };
	program[0x180] = 0x40;
	boot(program, sizeof program, vectors, PCE_PC_ENGINE);
	for (unsigned i = 0; i < 10; i++) {
		pceRunFrame(p);
	}
	uint8_t const before = p->s.ram[0];
	for (unsigned i = 0; i < 24; i++) {
		pceRunFrame(p);
	}
	// Every 4 * 1024 cycles of three ticks
	long const ticks = 24L * PCE_LINE * 262;
	check("timer interrupts in 24 frames, reload 3 (low 8 bits)", (uint8_t) (p->s.ram[0] - before), ticks / (4 * 1024 * 3) & 0xFF);

	// All three lines at once: the timer first, then IRQ1, then IRQ2. Each handler writes its number and
	// lets its own line go.
	struct HuC6280* const c = &p->s.cpu;
	static const uint8_t wait[] = { 0x58, 0xE8, 0xEA, 0x80, 0xFD }; // CLI, INX, NOP, back to it. X was $FF
	memset(program, 0xEA, sizeof program);
	memcpy(program, code, 14);
	memcpy(program + 14, wait, sizeof wait);
	program[0x100] = 0x40;
	program[0x110] = 0x40;
	program[0x120] = 0x40;
	uint16_t const three[5] = { 0xE100, 0xE110, 0xE120, 0xE180, 0xE000 };
	boot(program, sizeof program, three, PCE_PC_ENGINE);
	c->timerAt = HUC6280_NEVER;
	for (unsigned i = 0; i < 3; i++) {
		c->on[i] = 0;
		c->off[i] = HUC6280_NEVER;
	}
	c->changed = 7;
	uint16_t seen[4] = { 0 };
	unsigned n = 0;
	uint8_t x = 0;
	for (unsigned i = 0; i < 200 && n < 3; i++) {
		p->limit = c->clock + 1;
		pceCpuRun(p);
		if (c->pc == 0xE100 || c->pc == 0xE110 || c->pc == 0xE120) {
			x = n ? x : c->x;
			seen[n++] = c->pc;
			unsigned const line = (c->pc - 0xE100u) / 16;
			c->off[line] = c->clock;
		}
	}
	check("first of three interrupts: the timer's", seen[0], 0xE120);
	check("then IRQ1", seen[1], 0xE110);
	check("then IRQ2", seen[2], 0xE100);
	check("the INX after CLI runs before it, so X is", x, 0);

	// A line nobody lets go of: each return from its handler still lets one instruction of the program run
	program[18] = 0xFC; // back to the INX
	boot(program, sizeof program, three, PCE_PC_ENGINE);
	c->timerAt = HUC6280_NEVER;
	c->on[HUC6280_TIMER] = 0;
	c->off[HUC6280_TIMER] = HUC6280_NEVER;
	c->changed = 7;
	unsigned taken = 0;
	for (unsigned i = 0; i < 200 && taken < 31; i++) {
		p->limit = c->clock + 1;
		pceCpuRun(p);
		taken += c->pc == 0xE120;
	}
	check("31 interrupts in a row, INX, NOP and BRA between: X", c->x, 10);

	// A line left active but disabled is looked at once, and is still taken as soon as it's enabled
	program[18] = 0xFD; // back to the NOP
	boot(program, sizeof program, three, PCE_PC_ENGINE);
	c->timerAt = HUC6280_NEVER;
	c->on[HUC6280_TIMER] = 0;
	c->off[HUC6280_TIMER] = HUC6280_NEVER;
	c->disable = 4;
	c->changed = 7;
	p->limit = c->clock + 3000;
	pceCpuRun(p);
	check("a disabled line is looked at once", c->changed, 0);
	check("and isn't taken", c->pc >= 0xE000 && c->pc < 0xE100, 1);
	pceCpuHardwareWrite(p, 0x1FF402, 0);
	for (unsigned i = 0; i < 3 && c->pc != 0xE120; i++) {
		p->limit = c->clock + 1;
		pceCpuRun(p);
	}
	check("once it's enabled, it is", c->pc, 0xE120);

	// The count goes past 0 before it starts again, so even a reload of 0 reads as something else
	c->timerOn = true;
	c->timerReload = 0;
	c->timerAt = c->clock + 1000;
	check("the timer's count, reload 0", pceIoRead(p, c, 0x1FEC00) & 0x7F, 0);
	c->timerAt = c->clock + 6;
	check("and just before it starts again", pceIoRead(p, c, 0x1FEC00) & 0x7F, 0x7F);
}

static void banks(void) {
	// Each bank's first byte is its number
	static const struct { unsigned banks, bank, wanted; } cases[] = {
		{ 0x20, 0x21, 0x01 }, { 0x20, 0x7F, 0x1F },
		{ 0x30, 0x1F, 0x1F }, { 0x30, 0x20, 0x20 }, { 0x30, 0x30, 0x10 }, { 0x30, 0x40, 0x20 }, { 0x30, 0x50, 0x20 },
		{ 0x40, 0x40, 0x00 }, { 0x60, 0x3F, 0x3F }, { 0x60, 0x40, 0x40 }, { 0x60, 0x60, 0x40 },
		{ 0x80, 0x7F, 0x7F },
	};
	unsigned wrong = 0;
	for (unsigned i = 0; i < sizeof cases / sizeof *cases; i++) {
		memset(card, 0xEA, sizeof card);
		for (unsigned b = 0; b < cases[i].banks; b++) {
			card[b * 0x2000] = (uint8_t) b;
		}
		card[0x1FFF] = 0xE0;
		pceLoad(p, card, cases[i].banks * 0x2000u, PCE_PC_ENGINE);
		wrong += p->read[cases[i].bank][0] != cases[i].wanted;
	}
	check("banks not where they repeat", (long) wrong, 0);
	// Memory on a 512 KiB card: a write is what shows it's there
	memset(card, 0xEA, sizeof card);
	card[0x1FFF] = 0xE0;
	pceLoad(p, card, 0x40 * 0x2000, PCE_PC_ENGINE);
	check("no memory on the card before a write", p->read[0x43][5], 0xEA);
	pceIoWrite(p, &p->s.cpu, 0x43 << 13 | 5, 0x5A);
	check("and after it", p->read[0x43][5] << 8 | p->read[0x43][6], 0x5A00);
	static uint8_t state[sizeof(struct PceState) + 64];
	size_t const size = pceSave(p, state);
	p->write[0x43][5] = 1;
	pceReset(p);
	check("a state keeps it", pceLoadState(p, state, size) ? p->read[0x43][5] : -1, 0x5A);
	// Reversed: the reset vector's $E0 reads as $07
	memset(card, 0, 0x2000);
	card[0] = 0x2B;
	card[0x1FFF] = 0x07;
	pceLoad(p, card, 0x2000, PCE_TURBOGRAFX);
	check("a reversed dump put right", p->read[0][0], 0xD4);
}

// --- The SuperGrafx ---

static void io(uint32_t address, uint8_t value) {
	pceIoWrite(p, &p->s.cpu, 0x1FE000 + address, value);
}

static void display(unsigned n, uint8_t r, uint16_t value) {
	io(n * 16, r);
	io(n * 16 + 2, (uint8_t) value);
	io(n * 16 + 3, value >> 8);
}

// Each display with a background in some columns and sprites in others, so that every pair of nothing, a
// background and a sprite meets somewhere
static const unsigned spriteAt[2][4] = { { 64, 80, 224, 1000 }, { 0, 16, 64, 160 } };

static char shows(unsigned n, unsigned column) {
	for (unsigned i = 0; i < 4; i++) {
		if (column * 8 >= spriteAt[n][i] && column * 8 < spriteAt[n][i] + 16) {
			return '2';
		}
	}
	return (n ? column / 2 : column / 4) & 1 ? '1' : '0';
}

static void scene(unsigned n) {
	struct Vdc* const v = &p->s.vdc[n];
	memset(v->vram, 0, sizeof v->vram);
	// Characters 256 (empty) and 257 (colour 1); sprite pattern at $5000, all colour 1
	for (unsigned i = 0; i < 8; i++) {
		v->vram[257 * 16 + i] = 0x00FF;
	}
	for (unsigned i = 0; i < 16; i++) {
		v->vram[0x5000 + i] = 0xFFFF;
	}
	for (unsigned row = 0; row < 32; row++) {
		for (unsigned column = 0; column < 32; column++) {
			bool const there = n ? (column / 2) & 1 : column / 4 & 1;
			v->vram[row * 32 + column] = (uint16_t) (256 + there + (n ? 0x1000 : 0));
		}
	}
	memset(v->sat, 0, sizeof v->sat);
	for (unsigned i = 0; i < 4; i++) {
		uint16_t* const s = v->sat + 4 * i;
		s[0] = 64 + 100;
		s[1] = (uint16_t) (32 + spriteAt[n][i]);
		s[2] = 0x5000 >> 5;
		s[3] = (uint16_t) (0x80 | n);
	}
	display(n, 5, 0x00C0);
	display(n, 9, 0);
	display(n, 7, 0);
	display(n, 8, 0);
}

#define ROW 108 // of the picture, through the sprites

static void superGrafx(void) {
	static const uint8_t halt[] = { 0xD4, 0x80, 0xFE };
	uint16_t const vectors[5] = { 0xE000, 0xE000, 0xE000, 0xE000, 0xE000 };
	boot(halt, sizeof halt, vectors, PCE_SUPERGRAFX);
	pceRunFrame(p);
	scene(0);
	scene(1);
	// Colour numbers to see: background 1 and 2 (1, 17), sprites 1 and 2 (257, 273), neither (0)
	static const uint16_t numbers[5] = { 0, 1, 17, 257, 273 };
	for (unsigned i = 0; i < 512; i++) {
		p->s.colours[i] = 0;
	}
	for (unsigned i = 0; i < 5; i++) {
		p->s.colours[numbers[i]] = (uint16_t) i;
	}
	videoColours(p);
	unsigned pairs = 0;
	for (unsigned mode = 0; mode < 4; mode++) {
		unsigned wrong = 0;
		io(8, 0x11);
		io(9, (uint8_t) ((mode << 2 | 3) << 4));
		pceRunFrame(p);
		pceRunFrame(p);
		for (unsigned column = 0; column < 32; column++) {
			char const one = shows(0, column), two = shows(1, column);
			// By MacDonald's notes: the first display in front, but in mode 1 its sprites behind the second's
			// background, and in mode 2 its background behind the second's sprites
			bool useSecond = one == '0' || (mode == 1 && one == '2' && two == '1') || (mode == 2 && one == '1' && two == '2');
			useSecond = useSecond && two != '0';
			unsigned const wanted = useSecond ? (two == '1' ? 2 : 4) : one == '0' ? 0 : one == '1' ? 1 : 3;
			uint32_t const got = p->picture[ROW * p->pitch + column * 8 + 3] & 0xFF;
			wrong += got != wanted * 255 / 7;
			pairs |= 1u << ((one - '0') * 3 + two - '0');
		}
		char what[64];
		snprintf(what, sizeof what, "priority setting %u: characters shown wrong", mode);
		check(what, (long) wrong, 0);
	}
	check("every pair of layers met", (long) pairs, 0x1FF);

	// Windows: the first 24 dots of the display wide, the second 48. Neither shows nothing, the first the
	// first display, the second the second, both both.
	unsigned const left = vdcLeft(&p->s.vdc[0]) - 224 / 4;
	unsigned const one = 64 + left + 24, two = 64 + left + 48;
	io(8, 0x23);
	io(9, 0x01);
	io(10, (uint8_t) one);
	io(11, one >> 8);
	io(12, (uint8_t) two);
	io(13, two >> 8);
	pceRunFrame(p);
	pceRunFrame(p);
	const uint32_t* const line = p->picture + ROW * p->pitch;
	check("both windows: the second's sprite through the first", line[3] & 0xFF, 4 * 255 / 7);
	check("the second window: the second display alone", line[27] & 0xFF, 4 * 255 / 7);
	check("no window: nothing", line[67] & 0xFF, 0);
	check("the first window's edge", line[23] & 0xFF, 4 * 255 / 7);
}

// A block transfer is one instruction, so a frame can end with the timer's count long run out and its interrupt
// still to come. A state made there has to keep it.
static void lateTimer(void) {
	static const uint8_t code[] = {
		0xD4,             // CSH
		0xA9, 0xFF, 0x53, 0x01, 0xA9, 0xF8, 0x53, 0x02, // TAM
		0xA2, 0xFF, 0x9A, // stack
		0x64, 0x00,       // STZ $00
		0xA9, 0x03, 0x8D, 0x00, 0x0C, // reload 3
		0xA9, 0x01, 0x8D, 0x01, 0x0C, // start
		0x58,             // CLI
		0xD3, 0x00, 0xE0, 0x00, 0x21, 0x00, 0x10, // TIN $E000, $2100, $1000: 54 lines
		0x80, 0xF7,       // back to it
	};
	uint8_t program[0x200];
	memset(program, 0xEA, sizeof program);
	memcpy(program, code, sizeof code);
	static const uint8_t timer[] = { 0x8D, 0x03, 0x14, 0xE6, 0x00, 0x40 }; // counts in $2000
	memcpy(program + 0x100, timer, sizeof timer);
	program[0x180] = 0x40;
	uint16_t const vectors[5] = { 0xE180, 0xE180, 0xE100, 0xE180, 0xE000 };
	uint8_t* const state = malloc(pceStateSize(p));
	struct HuC6280 last[60];
	unsigned late = 0, different = 0;
	for (unsigned pass = 0; pass < 2; pass++) {
		boot(program, sizeof program, vectors, PCE_PC_ENGINE);
		for (unsigned i = 0; i < 60; i++) {
			if (pass) {
				pceLoadState(p, state, pceSave(p, state));
			}
			pceRunFrame(p);
			const struct HuC6280* const c = &p->s.cpu;
			if (pass) {
				different += c->clock != last[i].clock || c->pc != last[i].pc || c->timerAt != last[i].timerAt;
			} else {
				late += c->clock - c->timerAt > 3 * 1024;
				last[i] = *c;
			}
		}
	}
	free(state);
	check("frames that end with the timer long due (some)", late > 0, 1);
	check("with a state put back before each: frames different", different, 0);
}

// With 263 lines to a frame, one that ends inside a block transfer can end on the last of them
static void lastLine(void) {
	static const uint8_t code[] = {
		0xD4,             // CSH
		0xA9, 0xFF, 0x53, 0x01, 0xA9, 0xF8, 0x53, 0x02, // TAM
		0xA9, 0x04, 0x8D, 0x00, 0x04, // 263 lines
		0xC3, 0xFF, 0x17, 0xFF, 0x3F, 0x01, 0x14, // TDD $17FF, $3FFF, $1401: 67 lines, then a read of the display
		0x80, 0xF7,       // back to it
	};
	uint8_t program[0x200];
	memset(program, 0xEA, sizeof program);
	memcpy(program, code, sizeof code);
	uint16_t const vectors[5] = { 0xE180, 0xE180, 0xE180, 0xE180, 0xE000 };
	program[0x180] = 0x40;
	uint8_t* const state = malloc(pceStateSize(p));
	static struct { int32_t clock; uint16_t pc, line; } last[1000];
	unsigned there = 0, different = 0;
	for (unsigned pass = 0; pass < 2; pass++) {
		boot(program, sizeof program, vectors, PCE_PC_ENGINE);
		for (unsigned i = 0; i < 1000; i++) {
			if (pass) {
				pceLoadState(p, state, pceSave(p, state));
			}
			pceRunFrame(p);
			const struct HuC6280* const c = &p->s.cpu;
			if (pass) {
				different += c->clock != last[i].clock || c->pc != last[i].pc || p->s.line != last[i].line;
			} else {
				there += p->s.line == 256;
				last[i].clock = c->clock;
				last[i].pc = c->pc;
				last[i].line = p->s.line;
			}
		}
	}
	free(state);
	check("frames of 1000 that stop at the picture's end", there, 1000);
	check("with a state put back before each: frames different", different, 0);
}

// A state holds what the console it was made on has, and one made before that still loads
static uint32_t picture(void) {
	uint32_t h = 2166136261u;
	for (unsigned y = 0; y < p->height; y++) {
		for (unsigned x = 0; x < p->width; x++) {
			h = (h ^ p->picture[y * p->pitch + x]) * 16777619u;
		}
	}
	return h;
}

// Colours written without end by transfers that cross the frames' ends, each way there is to move an address. Two
// frames run ahead and a state put back must change nothing of what's shown.
static void longTransfers(void) {
	static const uint8_t code[] = {
		0xD4,             // CSH
		0xA9, 0xFF, 0x53, 0x01, 0xA9, 0xF8, 0x53, 0x02, // TAM
		0xA2, 0xFF, 0x9A, // stack
		0xE3, 0x00, 0xE0, 0x04, 0x04, 0x00, 0x18, // TIA $E000, $0404, $1800
		0xF3, 0x04, 0x04, 0x00, 0x30, 0x01, 0x0A, // TAI $0404, $3000, $0A01
		0xD3, 0x00, 0xE4, 0x04, 0x04, 0x33, 0x13, // TIN $E400, $0404, $1333
		0x73, 0x00, 0xE0, 0x00, 0x34, 0x00, 0x08, // TII $E000, $3400, $0800
		0xC3, 0xFF, 0xEF, 0xFF, 0x3F, 0x77, 0x09, // TDD $EFFF, $3FFF, $0977
		0xE6, 0x00,       // INC $00
		0x80, 0xD9,       // back to the first
	};
	uint8_t program[0x1000];
	for (unsigned i = 0; i < sizeof program; i++) {
		program[i] = (uint8_t) (i * 167 >> 3);
	}
	memcpy(program, code, sizeof code);
	program[0x180] = 0x40;
	uint16_t const vectors[5] = { 0xE180, 0xE180, 0xE180, 0xE180, 0xE000 };
	uint8_t* const state = malloc(pceStateSize(p));
	uint32_t shown[300];
	unsigned stopped = 0, pictures = 0, others = 0, late = 0;
	uint8_t turns = 0;
	for (unsigned mode = 0; mode < 2; mode++) {
		p->mode = mode ? PCE_FAST : PCE_BALANCED;
		for (unsigned pass = 0; pass < 2; pass++) {
			boot(program, sizeof program, vectors, PCE_PC_ENGINE);
			p->overscan = true;
			for (unsigned i = 0; i < 300; i++) {
				pceRunFrame(p);
				uint32_t const h = picture();
				if (!pass) {
					shown[i] = h;
					stopped += p->s.transfer.length != 0;
					others += i && h != shown[i - 1];
					late += p->s.line != 256;
					continue;
				}
				pictures += h != shown[i];
				size_t const size = pceSave(p, state);
				pceRunFrame(p);
				pceRunFrame(p);
				pceLoadState(p, state, size);
			}
			if (!pass) {
				turns = p->s.ram[0];
			} else {
				check("long transfers: rounds, with frames run ahead", p->s.ram[0], turns);
			}
		}
	}
	p->overscan = false;
	p->mode = PCE_BALANCED;
	free(state);
	check("frames that end within one (some)", stopped > 100, 1);
	check("whose pictures change (some)", others > 100, 1);
	check("frames that go past the picture's end", late, 0);
	check("with frames run ahead: pictures different", pictures, 0);
}

// Twenty sprites on a line, two of them 32 dots wide: 22 cells, which the chip stops 16 into
static void manySprites(void) {
	static const uint8_t code[] = { 0xD4, 0xA9, 0xFF, 0x53, 0x01, 0xA9, 0xF8, 0x53, 0x02, 0x80, 0xFE };
	uint16_t const vectors[5] = { 0xE000, 0xE000, 0xE000, 0xE000, 0xE000 };
	uint8_t status[2] = { 0, 0 };
	unsigned solid[2] = { 0, 0 };
	for (unsigned all = 0; all < 2; all++) {
		boot(code, sizeof code, vectors, PCE_TURBOGRAFX);
		p->everySprite = all;
		scene(0);
		struct Vdc* const v = &p->s.vdc[0];
		memset(v->sat, 0, sizeof v->sat);
		for (unsigned i = 0; i < 20; i++) {
			uint16_t* const s = v->sat + 4 * i;
			bool const wide = i == 3 || i == 18;
			s[0] = 64 + 100;
			s[1] = (uint16_t) (32 + 11 * i);
			s[2] = 0x5000 >> 5;
			s[3] = (uint16_t) (0x80 | (wide ? 0x100 : 0));
		}
		// The second half of a wide one
		for (unsigned i = 0; i < 16; i++) {
			v->vram[0x5040 + i] = 0xFFFF;
		}
		display(0, 5, 0x0042);
		p->s.colours[0x101] = 0x1FF;
		videoColours(p);
		pceRunFrame(p);
		pceRunFrame(p);
		for (unsigned x = 0; x < p->width; x++) {
			solid[all] += p->picture[ROW * p->pitch + x] == 0xFFFFFF;
		}
		status[all] = v->status;
	}
	// 14 of the first 15 are 11 dots apart, and the wide one's second half reaches no further than the ones after it
	check("dots of the sprites the chip shows on a line", solid[0], 14 * 11 + 16);
	check("and with no limit: to the end of the wide one near the last", solid[1], 18 * 11 + 32);
	check("too many are told of either way", (status[0] & 2) && (status[1] & 2), true);
}

static void stateParts(void) {
	size_t const all = offsetof(struct PceState, transfer) + sizeof p->s.transfer;
	static const uint8_t code[] = { 0x80, 0xFE }; // BRA itself
	static const uint16_t vectors[5] = { 0xE000, 0xE000, 0xE000, 0xE000, 0xE000 };
	static uint8_t state[sizeof(struct PceState) + 64];
	size_t const header = 16, spare = PCE_CARD_RAM, upper = PCE_RAM - 0x2000, second = sizeof(struct Vdc);
	boot(code, sizeof code, vectors, PCE_SUPERGRAFX);
	check("a SuperGrafx state, without a card's memory", (long) pceStateSize(p), (long) (header + all - spare));
	p->s.ram[PCE_RAM - 1] = 0x5A;
	p->s.vdc[1].vram[7] = 0x1234;
	size_t size = pceSave(p, state);
	p->s.ram[PCE_RAM - 1] = 0;
	p->s.vdc[1].vram[7] = 0;
	check("it loads", pceLoadState(p, state, size), 1);
	check("with its upper RAM", p->s.ram[PCE_RAM - 1], 0x5A);
	check("and its second display", p->s.vdc[1].vram[7], 0x1234);
	boot(code, sizeof code, vectors, PCE_TURBOGRAFX);
	check("a TurboGrafx state, smaller by what it hasn't", (long) pceStateSize(p),
		(long) (header + all - spare - upper - second));
	p->s.ram[0x1FFF] = 0x33;
	p->s.backup[5] = 0x44;
	p->s.vdc[0].vram[7] = 0x4321;
	size = pceSave(p, state);
	check("all of it written", (long) size, (long) pceStateSize(p));
	p->s.ram[0x1FFF] = p->s.backup[5] = 0;
	p->s.vdc[0].vram[7] = 0;
	check("it loads", pceLoadState(p, state, size), 1);
	check("with its RAM, saves and display", p->s.ram[0x1FFF] << 8 | p->s.backup[5], 0x3344);
	check("and video RAM", p->s.vdc[0].vram[7], 0x4321);
	check("cut short it's refused", pceLoadState(p, state, size - 1), 0);
	// Version 3, without the transfer a frame's end stopped: there's none to go on with
	uint32_t version = 3;
	uint32_t const kept = (uint32_t) (size - header - sizeof p->s.transfer);
	memcpy(state + 4, &version, 4);
	memcpy(state + 12, &kept, 4);
	p->s.ram[0x1FFF] = 0;
	p->s.transfer.length = 5;
	check("a version 3 state loads", pceLoadState(p, state, size - sizeof p->s.transfer), 1);
	check("with its RAM, and no transfer", (long) p->s.ram[0x1FFF] << 16 | p->s.transfer.length, 0x330000);
	// Version 2, the whole machine but that
	uint32_t const whole = offsetof(struct PceState, transfer);
	version = 2;
	memcpy(state + 4, &version, 4);
	memcpy(state + 12, &whole, 4);
	memcpy(state + header, &p->s, whole);
	p->s.ram[0x1FFF] = 0;
	p->s.vdc[0].vram[7] = 0;
	check("a version 2 state loads", pceLoadState(p, state, header + whole), 1);
	check("with its RAM and video RAM", (long) p->s.ram[0x1FFF] << 16 | p->s.vdc[0].vram[7], 0x334321);
	memset(card, 0xEA, sizeof card);
	card[0x1FFF] = 0xE0;
	pceLoad(p, card, 0x40 * 0x2000, PCE_PC_ENGINE);
	check("a 512 KiB card's state has its memory", (long) pceStateSize(p), (long) (header + all - upper - second));
}

int main(void) {
	p = calloc(1, sizeof *p);
	if (!p) {
		return 2;
	}
	interrupts();
	lateTimer();
	lastLine();
	longTransfers();
	banks();
	superGrafx();
	manySprites();
	stateParts();
	printf(bad ? "%u wrong\n" : "all as documented\n", bad);
	pceUnload(p);
	free(p);
	return bad != 0;
}
