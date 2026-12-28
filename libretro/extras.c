/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Cheats, and the picture of the music player

#include "extras.h"
#include "pcfx.h"

#include <stdlib.h>
#include <string.h>

static struct Cheat {
	uint32_t address;
	uint8_t value;
} cheats[CHEATS_MOST];
static unsigned cheatCount;

// What was in a card's program where they changed it
static struct Undo {
	uint8_t* at;
	uint8_t was;
} undo[2 * CHEATS_MOST];
static unsigned undoCount;

void cheatsForget(void) {
	cheatCount = undoCount = 0;
}

void cheatsClear(void) {
	while (undoCount) {
		undoCount--;
		*undo[undoCount].at = undo[undoCount].was;
	}
	cheatCount = 0;
}

static int digit(char c) {
	return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

// A number of at most this many hex digits. False if there's none, or a longer one
static bool number(const char** at, unsigned most, uint32_t* value) {
	unsigned n = 0;
	*value = 0;
	for (; digit(**at) >= 0; ++*at) {
		if (++n > most) {
			return false;
		}
		*value = *value << 4 | (unsigned) digit(**at);
	}
	return n != 0;
}

static void skip(const char** at) {
	*at += strspn(*at, " \t\r\n");
}

bool cheatsAdd(const char* code) {
	unsigned count = cheatCount;
	for (;;) {
		uint32_t address, value;
		skip(&code);
		if (count == CHEATS_MOST || !number(&code, 8, &address)) {
			return false;
		}
		skip(&code);
		if (*code != ':') {
			return false;
		}
		code++;
		skip(&code);
		if (!number(&code, 2, &value)) {
			return false;
		}
		cheats[count++] = (struct Cheat) { address, (uint8_t) value };
		skip(&code);
		if (!*code) {
			cheatCount = count;
			return true;
		}
		if (*code != '+') {
			return false;
		}
		code++;
	}
}

void cheatsRun(struct Pce* p) {
	for (unsigned i = 0; i < cheatCount; i++) {
		if (!p) {
			pcfxPoke(cheats[i].address, cheats[i].value);
			continue;
		}
		struct Undo u;
		if (pcePoke(p, cheats[i].address, cheats[i].value, &u.at, &u.was) && u.at) {
			if (undoCount == 2 * CHEATS_MOST) {
				*u.at = u.was;
				continue;
			}
			undo[undoCount++] = u;
		}
	}
}

// Digits of 3x5, a row in three bits, the top one first
static const uint16_t digits[10] = { 075557, 026227, 071747, 071717, 055711, 074717, 074757, 071111, 075757, 075717 };

const uint32_t* playerPicture(uint8_t song) {
	static uint32_t dots[PLAYER_WIDTH * PLAYER_HEIGHT];
	static int drawn = -1;
	enum { SIZE = 12, STEP = 4 * SIZE };
	if (drawn == song) {
		return dots;
	}
	drawn = song;
	memset(dots, 0, sizeof dots);
	unsigned const count = song > 99 ? 3 : song > 9 ? 2 : 1;
	unsigned const left = (PLAYER_WIDTH - (count * STEP - SIZE)) / 2, top = (PLAYER_HEIGHT - 5 * SIZE) / 2;
	unsigned n = song;
	for (unsigned i = count; i-- > 0; n /= 10) {
		for (unsigned y = 0; y < 5 * SIZE; y++) {
			for (unsigned x = 0; x < 3 * SIZE; x++) {
				bool const on = digits[n % 10] >> (14 - (y / SIZE * 3 + x / SIZE)) & 1;
				dots[(top + y) * PLAYER_WIDTH + left + i * STEP + x] = on ? 0xE08030 : 0;
			}
		}
	}
	return dots;
}
