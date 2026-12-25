/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// linktest: two consoles on a link cable, with cards made up for it: what each reads of the other's lines,
// that both see a change at its own moment, and that states change nothing.

#include "pce.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t cards[2][0x2000];
static struct Pce* p[2];
static struct PceLink cable;
static unsigned bad;

static void check(const char* what, long got, long wanted) {
	bool const ok = got == wanted;
	printf("%-58s %6ld, wanted %6ld%s\n", what, got, wanted, ok ? "" : " WRONG");
	bad += !ok;
}

static void boot(unsigned n, const uint8_t* code, size_t size) {
	static const uint8_t first[] = {
		0x78, 0xD4,       // SEI, CSH
		0xA9, 0xFF, 0x53, 0x01, 0xA9, 0xF8, 0x53, 0x02, // the ports at $0000, RAM at $2000
		0xA2, 0xFF, 0x9A, // stack
	};
	uint8_t* const card = cards[n];
	memset(card, 0xEA, sizeof cards[n]);
	memcpy(card, first, sizeof first);
	memcpy(card + sizeof first, code, size);
	for (unsigned i = 0; i < 5; i++) {
		card[0x1FF6 + 2 * i] = 0x00;
		card[0x1FF7 + 2 * i] = 0xE0;
	}
	if (!pceLoad(p[n], card, sizeof cards[n], PCE_PC_ENGINE)) {
		printf("a card can't be run\n");
		exit(1);
	}
}

static void hold(unsigned n, uint8_t lines) {
	uint8_t const code[] = {
		0xA9, lines, 0x8D, 0x00, 0x10, // the lines
		0xAD, 0x00, 0x10, 0x29, 0x03, 0x85, 0x10, // what's read, in $2010
		0x80, 0xF7,       // BRA
	};
	boot(n, code, sizeof code);
}

static void lines(void) {
	for (unsigned own = 2; own < 4; own++) {
		for (unsigned other = 0; other < 4; other++) {
			hold(0, (uint8_t) own);
			hold(1, (uint8_t) other);
			pceLink(&cable, p[0], p[1]);
			for (unsigned i = 0; i < 3; i++) {
				pceLinkRunFrame(&cable);
			}
			char what[80];
			snprintf(what, sizeof what, "read with %u out, %u from the other", own, other);
			check(what, p[0]->s.ram[0x10], (long) (other >> 1 | (other & own & 1) << 1));
			pceUnlink(&cable);
		}
	}
	hold(0, 3);
	for (unsigned i = 0; i < 3; i++) {
		pceRunFrame(p[0]);
	}
	check("read with 3 out and no cable", p[0]->s.ram[0x10], 0);
}

// States with bytes changed at random: refused or run, but nothing worse
static void spoilt(void) {
	size_t const room = pceLinkStateSize(&cable);
	uint8_t* const good = malloc(room);
	uint8_t* const state = malloc(room);
	size_t const size = pceLinkSave(&cable, good);
	uint32_t r = 1;
	unsigned ran = 0;
	for (unsigned i = 0; i < 400; i++) {
		memcpy(state, good, size);
		for (unsigned n = 0; n < 1 + i % 8; n++) {
			r = r * 1103515245 + 12345;
			// Half of them in the cable's own part
			state[(r >> 8) % (i & 1 ? 416 : size)] = (uint8_t) (r >> 3);
		}
		if (pceLinkLoad(&cable, state, size)) {
			pceLinkRunFrame(&cable);
			pceLinkRunFrame(&cable);
			ran++;
		}
	}
	printf("400 spoilt states, %u of them run\n", ran);
	check("the good one still loads", pceLinkLoad(&cable, good, size), 1);
	free(good);
	free(state);
}

// One raises CLR for 40 cycles and lowers it for 60, again and again; the other looks every 20 and counts
static void changes(bool states, uint8_t ram[2][0x2000]) {
	static const uint8_t sender[] = {
		0xA9, 0x02, 0x8D, 0x00, 0x10, // CLR up
		0xA0, 0x05, 0x88, 0xD0, 0xFD, // LDY, DEY, BNE: 30 less 2, and 2
		0x62, 0xEA,       // CLA, NOP
		0x8D, 0x00, 0x10, // down
		0xA0, 0x07, 0x88, 0xD0, 0xFD,
		0xE6, 0x12,       // how often, in $2012
		0x80, 0xE8,       // BRA
	};
	static const uint8_t reader[] = {
		0xA9, 0x02, 0x8D, 0x00, 0x10,
		0xAD, 0x00, 0x10, 0x29, 0x01, // CLR alone
		0xE8,             // INX
		0x9D, 0x00, 0x21, // each look, in $2100 on
		0x80, 0xF5,       // BRA
	};
	boot(0, reader, sizeof reader);
	boot(1, sender, sizeof sender);
	pceLink(&cable, p[0], p[1]);
	size_t const room = pceLinkStateSize(&cable);
	uint8_t* const state = malloc(room);
	unsigned between = 0;
	for (unsigned i = 0; i < 20; i++) {
		if (states) {
			size_t const size = pceLinkSave(&cable, state);
			check("a state's size is no more than was said", size <= room, 1);
			check("a state loads", pceLinkLoad(&cable, state, size), 1);
			uint8_t* const again = malloc(room);
			pceLinkSave(&cable, again);
			check("and saved again is the same to the byte", memcmp(state, again, size), 0);
			free(again);
			check("one cut short doesn't", pceLinkLoad(&cable, state, 10), 0);
		}
		pceLinkRunFrame(&cable);
		between += p[1]->s.line >= 256 || p[1]->s.line < 14;
	}
	check("the second is between pictures after each of 20 frames", between, 20);
	for (unsigned i = 0; i < 2; i++) {
		memcpy(ram[i], p[i]->s.ram, 0x2000);
	}
	free(state);
	if (states) {
		spoilt();
	}
	pceUnlink(&cable);
}

// One raises CLR for as long as reading a controller does, or for longer; the other looks all the time and counts
static unsigned pulses(unsigned rest) {
	uint8_t sender[64] = { 0xA2, 0x03, 0xA0, 0x01 }; // LDX, LDY
	unsigned n = 4;
	sender[n++] = 0x8E, sender[n++] = 0x00, sender[n++] = 0x10; // STX: up
	for (unsigned i = 0; i < rest; i++) {
		sender[n++] = 0xEA; // 2 cycles each
	}
	uint8_t const down[] = { 0x8C, 0x00, 0x10, 0x48, 0x68, 0x48, 0x68, 0x48, 0x68 }; // STY, and a rest
	memcpy(sender + n, down, sizeof down);
	n += sizeof down;
	sender[n++] = 0x80, sender[n] = (uint8_t) (4 - (int) n - 1), n++; // BRA
	static const uint8_t reader[] = {
		0xA9, 0x02, 0x8D, 0x00, 0x10,
		0xAD, 0x00, 0x10, 0x29, 0x01, // CLR alone
		0x18, 0x65, 0x10, 0x85, 0x10, // counted in $2010
		0x90, 0xF4,       // BCC: until 256
		0xE6, 0x11, 0x80, 0xF0,       // INC $2011
	};
	boot(0, reader, sizeof reader);
	boot(1, sender, n);
	pceLink(&cable, p[0], p[1]);
	// Whatever they were started with
	pceLinkRunFrame(&cable);
	unsigned const before = p[0]->s.ram[0x10] | p[0]->s.ram[0x11] << 8;
	for (unsigned i = 0; i < 5; i++) {
		pceLinkRunFrame(&cable);
	}
	pceUnlink(&cable);
	return (p[0]->s.ram[0x10] | p[0]->s.ram[0x11] << 8) - before;
}

// The same cards again, each console on a device of its own (farlink.c): both end as they do on a cable. And words from the
// other device with bytes changed at random: refused, or it waits, but nothing worse.
static void apart(uint8_t ram[2][0x2000]) {
	static uint8_t wired[2][0x2000], word[2][PCE_FAR_PACKET];
	memcpy(wired, ram, sizeof wired);
	for (unsigned spoil = 0; spoil < 40; spoil++) {
		for (unsigned i = 0; i < 2; i++) {
			pceUnload(p[i]);
			if (!pceLoad(p[i], cards[i], sizeof cards[i], PCE_PC_ENGINE)) {
				exit(1);
			}
		}
		struct PceFar* const f[2] = { pceFarNew(p[0], 0), pceFarNew(p[1], 1) };
		bool waits = false;
		uint32_t r = spoil * 7919;
		for (unsigned n = 0; n < (spoil ? 4 : 20) && !waits; n++) {
			pceFarBegin(f[0], false);
			pceFarBegin(f[1], false);
			for (unsigned ways = 0; !(pceFarDone(f[0]) & pceFarDone(f[1])) && !waits; ways++) {
				size_t const size[2] = { pceFarSend(f[0], word[0]), pceFarSend(f[1], word[1]) };
				waits = (!size[0] && !size[1]) || ways > 50000;
				for (unsigned i = 0; i < 2; i++) {
					for (unsigned k = 0; spoil && n == 2 && size[i] && k < spoil; k++) {
						r = r * 1103515245 + 12345;
						word[i][(r >> 8) % size[i]] = (uint8_t) (r >> 3);
					}
					waits |= size[i] && !pceFarTake(f[!i], word[i], size[i]);
				}
			}
		}
		if (!spoil) {
			check("apart, no frame waits for ever", waits, 0);
			check("apart, the first's memory is as on a cable", memcmp(p[0]->s.ram, wired[0], sizeof wired[0]), 0);
			check("apart, the second's too", memcmp(p[1]->s.ram, wired[1], sizeof wired[1]), 0);
		}
		pceFarFree(f[0]);
		pceFarFree(f[1]);
	}
}

int main(void) {
	p[0] = calloc(1, sizeof *p[0]);
	p[1] = calloc(1, sizeof *p[1]);
	lines();
	static uint8_t plain[2][0x2000], again[2][0x2000];
	changes(false, plain);
	unsigned up = 0, runs = 0, longest = 0, shortest = 256, length = 0;
	// 256 looks in a ring; the runs that are whole
	for (unsigned i = 0; i < 256; i++) {
		uint8_t const now = plain[0][0x100 + i], before = plain[0][0x100 + (i + 255) % 256];
		up += now;
		if (now != before) {
			if (runs && before) {
				longest = length > longest ? length : longest;
				shortest = length < shortest ? length : shortest;
			}
			runs++;
			length = 0;
		}
		length++;
	}
	printf("%u of 256 looks found it up, in %u runs of %u to %u\n", up, runs / 2, shortest, longest);
	check("every time it's up it's seen, for as long as it is", runs > 40 && longest - shortest <= 1, 1);
	changes(true, again);
	check("states change nothing", memcmp(plain, again, sizeof plain), 0);
	apart(plain);
	check("CLR up for 9 cycles, as to read a controller, isn't seen", pulses(2), 0);
	check("up for 35, it is", pulses(15) > 100, 1);
	printf(bad ? "%u WRONG\n" : "all right\n", bad);
	return bad != 0;
}
