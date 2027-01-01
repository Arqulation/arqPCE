/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// cdtest: the CD-ROM² unit, driven through its registers as a program does it, with a disc made up here:
// a track of music, a track of data and another of music. Nobody's System Card or game is needed.

#include "pce.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct Pce* p;
static unsigned bad;

static void near(const char* what, double got, double wanted, double by) {
	bool const ok = fabs(got - wanted) <= by;
	printf("%-62s %6.0f, wanted %6.0f within %.0f%s\n", what, got, wanted, by, ok ? "" : " WRONG");
	bad += !ok;
}

static void check(const char* what, long got, long wanted) {
	bool const ok = got == wanted;
	printf("%-62s %6ld, wanted %6ld%s\n", what, got, wanted, ok ? "" : " WRONG");
	bad += !ok;
}

// --- The disc ---

enum { DATA_AT = 750, THIRD_AT = 1500, LEAD_OUT = 1800 };

static uint8_t dataByte(int32_t lba, unsigned n) {
	return (uint8_t) (n * 7 + lba * 13 + (n >> 8));
}

static uint8_t bcd(int n) {
	return (uint8_t) (n / 10 << 4 | n % 10);
}

static unsigned reads;
static bool mislabelled; // the third track has data, though it's down as music

static bool photo;       // the second track is a Photo CD's: of mode 2, whose data starts eight bytes later

static void discRead(void* image, int32_t lba, uint8_t* raw) {
	reads++;
	(void) image;
	memset(raw, 0, 2352 + 96);
	int const track = lba < DATA_AT ? 1 : lba < THIRD_AT ? 2 : 3;
	int32_t const start = track == 1 ? 0 : track == 2 ? DATA_AT : THIRD_AT;
	if (track == 2 && photo) {
		memset(raw + 1, 255, 10);
		raw[15] = 2;
		raw[18] = raw[22] = 8;
		for (unsigned i = 0; i < 2048; i++) {
			raw[24 + i] = dataByte(lba, i);
		}
	} else if (track == 2) {
		for (unsigned i = 0; i < 2048; i++) {
			raw[16 + i] = dataByte(lba, i);
		}
	} else if (track == 3 && mislabelled) {
		memset(raw + 1, 255, 10);
		for (unsigned i = 0; i < 2048; i++) {
			raw[16 + i] = dataByte(lba, i);
		}
	} else {
		// 441 Hz on the left, twice that on the right
		for (int i = 0; i < 588; i++) {
			double const t = (lba * 588.0 + i) / 100;
			int16_t const l = (int16_t) lrint(16000 * sin(6.283185307179586 * t)), r = (int16_t) lrint(8000 * sin(12.566370614359172 * t));
			raw[4 * i] = (uint8_t) l;
			raw[4 * i + 1] = (uint8_t) (l >> 8);
			raw[4 * i + 2] = (uint8_t) r;
			raw[4 * i + 3] = (uint8_t) (r >> 8);
		}
	}
	int32_t const in = lba - start, abs = lba + 150;
	uint8_t const q[12] = { track == 2 ? 0x41 : 0x01, bcd(track), 1, bcd(in / 4500), bcd(in / 75 % 60), bcd(in % 75), 0, bcd(abs / 4500),
		bcd(abs / 75 % 60), bcd(abs % 75), 0, 0 };
	for (unsigned i = 0; i < 96; i++) {
		raw[2352 + i] = q[i / 8] >> (7 - i % 8) & 1 ? 0x40 : 0;
	}
}

static struct PceDisc const disc = {
	.read = discRead, .first = 1, .last = 3, .tracks = { [1] = { 0, 0 }, [2] = { DATA_AT, 4 }, [3] = { THIRD_AT, 0 } }, .end = LEAD_OUT,
};

// --- A program's side ---

static int64_t passed; // ticks since the start

static void frame(void) {
	int32_t const before = p->s.cpu.clock;
	pceRunFrame(p);
	passed += (int64_t) p->soundFrames * PCE_SAMPLE - before;
	passed += p->s.cpu.clock;
}

static void spend(int32_t ticks) {
	p->s.cpu.clock += ticks;
	passed += ticks;
	pceCatchUp(p, p->s.cpu.clock);
	if (p->s.line > 235 && p->s.line < 256) {
		frame(); // the program does nothing for the rest of it
	}
}

static uint8_t get(unsigned address) {
	spend(15);
	return pceIoRead(p, &p->s.cpu, 0x1FF800 + address);
}

static void put(unsigned address, uint8_t value) {
	spend(15);
	pceIoWrite(p, &p->s.cpu, 0x1FF800 + address, value);
}

static bool irq2(void) {
	return p->s.cpu.off[HUC6280_IRQ2] == HUC6280_NEVER;
}

static bool waitFor(uint8_t lines) {
	for (unsigned i = 0; i < 4000000; i++) {
		if ((get(0) & 0xF8) == lines) {
			return true;
		}
	}
	return false;
}

static void handshake(void) {
	put(2, get(2) | 0x80);
	while (get(0) & 0x40) {
	}
	put(2, get(2) & 0x7F);
}

static void command(const uint8_t* bytes, unsigned n) {
	put(1, 0x81);
	put(0, 0x81);
	for (unsigned i = 0; i < n; i++) {
		if (!waitFor(0xD0)) {
			return;
		}
		put(1, bytes[i]);
		handshake();
	}
}

static int status(void) {
	if (!waitFor(0xD8)) {
		return -1;
	}
	int const s = get(1);
	handshake();
	if (!waitFor(0xF8)) {
		return -2;
	}
	handshake();
	spend(100);
	return get(0) & 0x80 ? -3 : s;
}

static void answer(uint8_t* to, unsigned n) {
	for (unsigned i = 0; i < n; i++) {
		waitFor(0xC8);
		to[i] = get(1);
		handshake();
	}
}

static int simple(uint8_t what) {
	command((uint8_t[10]) { what }, what >= 0x20 ? 10 : 6);
	return status();
}

static int sense(void) {
	uint8_t s[10];
	command((uint8_t[6]) { 3, 0, 0, 0, 10 }, 6);
	answer(s, 10);
	status();
	return s[9];
}

static void readAt(int32_t lba, uint8_t count) {
	command((uint8_t[6]) { 8, (uint8_t) (lba >> 16), (uint8_t) (lba >> 8), (uint8_t) lba, count }, 6);
}

static void start(const struct PceDisc* d, enum PceCdMemory memory) {
	static uint8_t card[0x2000];
	memset(card, 0xEA, sizeof card);
	card[0] = 0x78; // SEI, then nothing for ever
	card[1] = 0x80;
	card[2] = 0xFE;
	card[0x1FFF] = 0xE0;
	card[0x1FFE] = 0;
	pceLoad(p, card, sizeof card, PCE_PC_ENGINE);
	pceAddCd(p, d, memory);
	passed = 0;
	frame();
}

static void ready(void) {
	while (simple(0)) {
		for (unsigned i = 0; i < 10; i++) {
			frame();
		}
	}
}

// --- What's tested ---

static void commands(void) {
	start(&disc, PCE_CD_PLAIN);
	check("a unit is there: the controller port's bit 7", pcePadsRead(p, 0) >> 7, 0);
	check("the bus is free", get(0), 0);
	check("the first look for a disc isn't ready", simple(0), 2);
	check("why: it's starting", sense(), 4);
	ready();
	check("later it is", simple(0), 0);
	uint8_t b[10];
	command((uint8_t[10]) { 0xDE, 0 }, 10);
	answer(b, 4);
	check("contents: first and last track", b[0] << 8 | b[1], 0x0103);
	check("its status", status(), 0);
	command((uint8_t[10]) { 0xDE, 1 }, 10);
	answer(b, 4);
	check("contents: the lead-out at 0:26:00", b[0] << 16 | b[1] << 8 | b[2], 0x002600);
	status();
	command((uint8_t[10]) { 0xDE, 2, 0x02 }, 10);
	answer(b, 4);
	check("contents: track 2 at 0:12:00, data", b[0] << 24 | b[1] << 16 | b[2] << 8 | b[3], 0x00120004);
	status();
	command((uint8_t[10]) { 0xDE, 2, 0x04 }, 10);
	check("contents: there's no track 4", status(), 2);
	check("why", sense(), 0x22);
	check("a command it doesn't have", simple(0x42), 2);
	check("why", sense(), 0x20);
	start(NULL, PCE_CD_PLAIN);
	check("with the tray open nothing is ready", simple(0), 2);
	check("why", sense(), 0x0B);
}

// A program that lets go of the last command byte's ACK only once the drive is long at the read
static void slowAcknowledge(void) {
	start(&disc, PCE_CD_PLAIN);
	ready();
	uint8_t const read[6] = { 0x08, 0, DATA_AT >> 8, DATA_AT & 255, 1 };
	put(1, 0x81);
	put(0, 0x81);
	for (unsigned i = 0; i < 6; i++) {
		waitFor(0xD0);
		put(1, read[i]);
		if (i < 5) {
			handshake();
		}
	}
	put(2, 0x80);
	frame();
	frame();
	put(2, 0);
	uint8_t b[2];
	answer(b, 2);
	check("ACK held into the read: its first two bytes", b[0] << 8 | b[1], dataByte(DATA_AT, 0) << 8 | dataByte(DATA_AT, 1));
}

static void dataAsMusic(void) {
	start(&disc, PCE_CD_PLAIN);
	ready();
	readAt(THIRD_AT + 10, 1);
	check("reading a track of music", status(), 2);
	mislabelled = true;
	start(&disc, PCE_CD_PLAIN);
	ready();
	readAt(THIRD_AT + 10, 100);
	unsigned wrong = 0;
	for (int32_t n = 0; n < 100; n++) {
		waitFor(0xC8);
		for (unsigned i = 0; i < 2048; i++) {
			wrong += get(8) != dataByte(THIRD_AT + 10 + n, i);
			spend(60);
		}
	}
	check("a hundred sectors of data down as music: bytes wrong", wrong, 0);
	check("status", status(), 0);
	mislabelled = false;
}

// What the PC-FX's Photo CD player asks its drive
static void photoCd(void) {
	photo = true;
	start(&disc, PCE_CD_PLAIN);
	p->cd->standard = true;
	ready();
	uint8_t b[22];
	command((uint8_t[10]) { 0x44, 0, 0, 0, DATA_AT >> 8, DATA_AT & 255, 0, 0, 1 }, 10);
	answer(b, 1);
	check("PC-FX: a Photo CD's sectors are of mode", b[0], 2);
	check("its status", status(), 0);
	command((uint8_t[6]) { 0x1A, 0, 0x0E, 0, 12 }, 6);
	answer(b, 12);
	check("PC-FX: how it reads: bytes that follow, and about sectors", b[0] << 8 | b[3], 0x0B08);
	check("bytes a sector", b[9] << 16 | b[10] << 8 | b[11], 2048);
	check("its status", status(), 0);
	command((uint8_t[10]) { 0xDE, 3, 0xB0 }, 10);
	memset(b, 255, sizeof b);
	answer(b, 22);
	check("PC-FX: no session but the first", b[15] | b[16] | b[17], 0);
	check("its status", status(), 0);
	command((uint8_t[10]) { 0xDE, 2, 0x02 }, 10);
	answer(b, 4);
	check("PC-FX: track 2 at 0:12:00, data", b[0] << 24 | b[1] << 16 | b[2] << 8 | b[3], 0x00120004);
	status();
	command((uint8_t[10]) { 0x28, 0, 0, 0, (DATA_AT + 16) >> 8, (DATA_AT + 16) & 255, 0, 0, 2 }, 10);
	unsigned wrong = 0;
	for (int32_t n = 0; n < 2; n++) {
		for (unsigned i = 0; i < 2048; i++) {
			answer(b, 1);
			wrong += b[0] != dataByte(DATA_AT + 16 + n, i);
		}
	}
	check("PC-FX: two of its sectors: bytes wrong", wrong, 0);
	check("its status", status(), 0);
	photo = false;
}

static void data(void) {
	start(&disc, PCE_CD_PLAIN);
	ready();
	readAt(DATA_AT + 40, 3);
	unsigned wrong = 0;
	for (unsigned n = 0; n < 3; n++) {
		waitFor(0xC8);
		for (unsigned i = 0; i < 2048; i++) {
			wrong += get(8) != dataByte(DATA_AT + 40 + (int32_t) n, i);
			spend(60);
		}
	}
	check("three sectors by $1808: bytes wrong", wrong, 0);
	check("status", status(), 0);
	int64_t const from = passed;
	readAt(DATA_AT + 43, 30);
	for (unsigned n = 0; n < 30; n++) {
		waitFor(0xC8);
		for (unsigned i = 0; i < 2048; i++) {
			wrong += get(8) != dataByte(DATA_AT + 43 + (int32_t) n, i);
			spend(60);
		}
	}
	status();
	int64_t const thirty = passed;
	check("the next thirty: bytes wrong", wrong, 0);
	// The System Card's loop takes 18 cycles for a byte, and never asks whether the next is there
	for (int32_t ticks = 1; ticks < 3; ticks++) {
		pceSetSpeed(p, 300 / (unsigned) ticks);
		readAt(DATA_AT + 80, 2);
		for (unsigned n = 0; n < 2; n++) {
			waitFor(0xC8);
			for (unsigned i = 0; i < 2048; i++) {
				wrong += get(8) != dataByte(DATA_AT + 80 + (int32_t) n, i);
				spend(18 * ticks - 15);
			}
		}
		check("two sectors with a faster processor: bytes wrong", wrong, 0);
		wrong = 0;
		status();
	}
	pceSetSpeed(p, 100);
	double const ms = (double) (thirty - from) * 1000 / PCE_CLOCK;
	near("and they come 75 a second, some read ahead already, in ms", ms, 350, 70);
	// Part of a sector, then more reads than it has left: the System Card always drops 2048
	readAt(DATA_AT, 1);
	for (unsigned i = 0; i < 512; i++) {
		waitFor(0xC8);
		get(8);
	}
	waitFor(0xC8);
	for (unsigned i = 0; i < CD_SECTOR; i++) {
		spend(45);
		get(8);
	}
	check("reads of $1808 past the data leave the status there", waitFor(0xD8), 1);
	check("and it's good", status(), 0);
	readAt(10, 1);
	check("reading music as data", status(), 2);
	check("why", sense(), 0x1D);
	readAt(LEAD_OUT, 1);
	check("reading past the end", status(), 2);
	check("why", sense(), 0x21);

	// Interrupts, and giving a command up
	put(2, 0x40);
	readAt(DATA_AT + 300, 4);
	put(2, 0x40);
	check("no interrupt while the head moves", irq2(), 0);
	waitFor(0xC8);
	check("an interrupt with the data", irq2(), 1);
	check("$1803 says which", get(3) & 0x60, 0x40);
	put(2, 0);
	check("none once it's masked", irq2(), 0);
	put(0, 0x81);
	check("given up: it asks for a command after 1 ms", waitFor(0xD0), 1);
	put(1, 0xFF);
	handshake();
	spend(100);
	check("and $FF frees the bus", get(0), 0);
	check("the next command works", simple(0), 0);
}

static void clearVoice(void) {
	put(0xD, 0x80);
	put(0xD, 0);
}

static void set(unsigned value, uint8_t what, uint8_t clock) {
	put(8, (uint8_t) value);
	put(9, (uint8_t) (value >> 8));
	put(0xD, what | clock);
	put(0xD, 0);
}

static void voice(void) {
	start(&disc, PCE_CD_PLAIN);
	ready();
	clearVoice();
	// A sector straight to the voice memory, at $1234
	set(0x1234, 2, 1);
	readAt(DATA_AT + 5, 2);
	put(0xB, 2);
	check("copied by itself: status", status(), 0);
	put(0xB, 0);
	unsigned wrong = 0;
	for (unsigned i = 0; i < 4096; i++) {
		wrong += p->cd->s.adpcm[0x1234 + i] != dataByte(DATA_AT + 5 + (int32_t) (i >> 11), i & 2047);
	}
	check("two sectors in the voice memory: bytes wrong", wrong, 0);
	check("the length counts them", (long) p->cd->s.remaining, 4096);
	// Read back: SET, a byte that loads the address, one that fetches, then the data
	put(8, 0x34);
	put(9, 0x12);
	put(0xD, 8);
	get(0xA);
	spend(100);
	put(0xD, 0);
	get(0xA);
	for (unsigned i = 0; i < 16; i++) {
		spend(80);
		wrong += get(0xA) != dataByte(DATA_AT + 5, i);
	}
	check("read back by $180A: bytes wrong", wrong, 0);

	// 16000 nibbles at 16 kHz: a second
	clearVoice();
	set(0x1234, 8, 4);
	set(8000, 0x10, 0);
	put(0xE, 14);
	put(2, 0x08);
	int64_t const from = passed;
	put(0xD, 0x60);
	while (!irq2()) {
		spend(50);
	}
	check("8000 bytes at 16 kHz take a second, in ms", (long) ((passed - from) * 1000 / (int64_t) PCE_CLOCK), 1000);
	spend(3000);
	check("over: $180C", get(0xC), 0x01);
	check("and the flags", get(3) & 0x0C, 0x0C);
}

static double level(unsigned channel) {
	double sum = 0;
	for (unsigned i = 0; i < p->soundFrames; i++) {
		sum += (double) p->sound[2 * i + channel] * p->sound[2 * i + channel];
	}
	return sqrt(sum / p->soundFrames);
}

// Rising zeros of a channel's sound over frames
static long waves(unsigned frames, unsigned channel) {
	long n = 0;
	int before = 0;
	for (unsigned f = 0; f < frames; f++) {
		frame();
		for (unsigned i = 0; i < p->soundFrames; i++) {
			int const v = p->sound[2 * i + channel];
			n += before < 0 && v >= 0;
			before = v;
		}
	}
	return n;
}

// The fader takes its time whatever rate the voice plays at
static void voiceFade(void) {
	for (uint8_t rate = 14; rate < 16; rate++) {
		start(&disc, PCE_CD_PLAIN);
		ready();
		clearVoice();
		set(0, 8, 4);
		set(0xF000, 0x10, 0);
		put(0xE, rate);
		put(0xD, 0x60);
		put(0xF, 0x0A);
		int64_t const from = passed;
		while (passed - from < 3 * (int64_t) PCE_CLOCK / (rate - 13)) {
			spend(1000);
		}
		double const faded = p->cd->s.faded;
		near(rate == 14 ? "half faded after 3 of 6 s at 16 kHz" : "a quarter faded after 1.5 of 6 s at 32 kHz", faded,
			rate == 14 ? 32768 : 16384, 500);
	}
}

static void music(void) {
	start(&disc, PCE_CD_PLAIN);
	ready();
	command((uint8_t[10]) { 0xD9, 3, 0, 0, 0, 0, 0, 0, 0, 0xC0 }, 10);
	check("nothing plays yet", status(), 2);
	check("why", sense(), 0x2C);
	command((uint8_t[10]) { 0xD8, 0, 0x02, 0, 0, 0, 0, 0, 0, 0x80 }, 10);
	check("a search for music in the data track", status(), 2);
	check("why", sense(), 0x1C);
	// Track 1 from 0:03:00 to 0:05:00
	command((uint8_t[10]) { 0xD8, 0, 0x00, 0x03, 0x00, 0, 0, 0, 0, 0x40 }, 10);
	check("a search for 0:03:00", status(), 0);
	frame();
	check("silence until it's told to play", level(0) < 1, 1);
	command((uint8_t[10]) { 0xD9, 3, 0x00, 0x05, 0x00, 0, 0, 0, 0, 0x40 }, 10);
	check("playing", status(), 0);
	frame();
	frame();
	double const factor = 24000.0 / 32768;
	near("as loud as it should be, left", level(0), 16000 * factor / sqrt(2), 60);
	near("and right", level(1), 8000 * factor / sqrt(2), 60);
	uint8_t q[10];
	command((uint8_t[10]) { 0xDD }, 10);
	answer(q, 10);
	status();
	check("where it is: playing, track 1", q[0] << 16 | q[2] << 8 | q[3], 0x000101);
	check("0:01 into it", q[5], 0x01);
	check("0:03 of the disc", q[8], 0x03);
	double const frames = PCE_CLOCK / (PCE_LINE * 262.0);
	near("441 Hz, left, in 60 frames", waves(60, 0), 441 * 60 / frames, 1);
	command((uint8_t[10]) { 0xDA }, 10);
	check("paused", status(), 0);
	frame();
	frame();
	check("silent then", level(0) < 40, 1);
	get(7);
	check("$1803's bit 4 stays up", get(3) & 0x10, 0x10);
	command((uint8_t[10]) { 0xD9, 2, 0x00, 0x05, 0x00, 0, 0, 0, 0, 0x40 }, 10);
	check("played on to its end: status when it's there", status(), 0);
	command((uint8_t[10]) { 0xDD }, 10);
	answer(q, 10);
	status();
	check("over", q[0], 3);
	check("at 0:04:74", q[8] << 8 | q[9], 0x0474);

	// Into the data track: it stops there
	command((uint8_t[10]) { 0xD8, 0, 0x00, 0x11, 0x00, 0, 0, 0, 0, 0x40 }, 10);
	status();
	int64_t const from = passed;
	command((uint8_t[10]) { 0xD9, 2, 0, 0, 0, 0, 0, 0, 0, 0xC0 }, 10);
	check("played up to the data track", status(), 0);
	near("which takes, in ms", (double) (passed - from) * 1000 / PCE_CLOCK, 1000, 40);

	// A search alone: the drive waits there, and says so
	command((uint8_t[10]) { 0xD8, 0, 0x03, 0, 0, 0, 0, 0, 0, 0x80 }, 10);
	check("a search for track 3", status(), 0);
	uint8_t sought[10];
	command((uint8_t[10]) { 0xDD }, 10);
	answer(sought, 10);
	status();
	check("where it is: paused, track 3", sought[0] << 16 | sought[2] << 8 | sought[3], 0x020301);
	check("at the place searched for", sought[7] << 16 | sought[8] << 8 | sought[9], 0x002200);

	// The third track, over and over, fading
	command((uint8_t[10]) { 0xD8, 1, 0x03, 0, 0, 0, 0, 0, 0, 0x80 }, 10);
	check("track 3 by its number", status(), 0);
	command((uint8_t[10]) { 0xD9, 1, 0, 0x22, 0x10, 0, 0, 0, 0, 0x40 }, 10);
	unsigned loud = 0;
	for (unsigned i = 0; i < 180; i++) {
		frame();
		loud += level(0) > 6000;
	}
	check("ten sectors repeated keep playing", loud > 60, 1);
	check("and the drive stays busy", get(0) & 0xF8, 0x80);
	put(0, 0x81);
	waitFor(0xD0);
	put(1, 0xFF);
	handshake();
	command((uint8_t[10]) { 0xD9, 3, 0, 0, 0, 0, 0, 0, 0, 0xC0 }, 10);
	check("it goes on to the end after that", status(), 0);
	put(0xF, 0x0C);
	for (unsigned i = 0; i < 75; i++) {
		frame();
	}
	near("half faded after 1.25 of 2.5 s", level(0), 8000 * factor / sqrt(2), 200);
	for (unsigned i = 0; i < 80; i++) {
		frame();
	}
	check("and then silent", level(0) < 1, 1);
}

static void memory(void) {
	start(&disc, PCE_CD_ARCADE);
	check("the card's mark, $18C5 to $18C7", get(0xC5) << 16 | get(0xC6) << 8 | get(0xC7), 0xAA5503);
	check("nothing where a Duo's is, $18C1 to $18C3", get(0xC1) << 16 | get(0xC2) << 8 | get(0xC3), 0xFFFFFF);
	p->cd->american = true;
	check("an American card's mark, the bits in the opposite order", get(0xC5) << 16 | get(0xC6) << 8 | get(0xC7), 0x55AAC0);
	check("and nothing at $18C1 to $18C3", get(0xC1) << 16 | get(0xC2) << 8 | get(0xC3), 0xFFFFFF);
	p->cd->duo = true;
	check("a Duo's own memory is the same with either card", (unsigned) get(0xC0) << 24 | get(0xC1) << 16 | get(0xC2) << 8 | get(0xC3), 0x00AA5503);
	p->cd->american = false;
	check("a Duo's mark", get(0xC1) << 16 | get(0xC2) << 8 | get(0xC3), 0xAA5503);
	check("and nothing where a card's is", get(0xC5) << 16 | get(0xC6) << 8 | get(0xC7), 0xFFFFFF);
	p->cd->duo = false;
	unsigned there = 0;
	for (unsigned bank = 0; bank < 256; bank++) {
		there += p->write[bank] != NULL;
	}
	check("banks to write to: 8 + 24, and the console's 4", there, 36);
	check("the Arcade Card's mark, $1AFF", get(0x2FF), 0x51);
	// Port 0: from $1FFFFE on, a byte at a time
	static const uint8_t setup[8] = { 0xFE, 0xFF, 0x1F, 0, 0, 1, 0, 0x11 };
	for (unsigned i = 0; i < 8; i++) {
		put(0x202 + i, setup[i]);
	}
	for (unsigned i = 0; i < 4; i++) {
		pceIoWrite(p, &p->s.cpu, 0x80000 + i, (uint8_t) (0xA0 + i)); // bank $40
	}
	check("its memory's end wraps to its start",
		p->cd->arcadeRam[0x1FFFFF] << 16 | p->cd->arcadeRam[0] << 8 | p->cd->arcadeRam[1], 0xA1A2A3);
	check("and the address moved", get(0x202) | get(0x203) << 8 | get(0x204) << 16, 0x200002);
	// Port 1: base + a signed offset
	static const uint8_t back[8] = { 0x02, 0, 0, 0xFF, 0xFF, 0, 0, 0x0A };
	for (unsigned i = 0; i < 8; i++) {
		put(0x212 + i, back[i]);
	}
	check("base 2, offset -1", get(0x210), 0xA3);
	put(0x21A, 0);
	check("the offset added to the base for good", get(0x212), 1);
	static const uint8_t word[4] = { 0x78, 0x56, 0x34, 0x12 };
	for (unsigned i = 0; i < 4; i++) {
		put(0x2E0 + i, word[i]);
	}
	put(0x2E4, 4);
	check("shifted left by 4: the low half", get(0x2E0) | get(0x2E1) << 8, 0x6780);
	put(0x2E5, 0xC);
	check("turned right by 4: the high half", get(0x2E2) | get(0x2E3) << 8, 0x0234);

	// Memory for saves: $1807 opens it, $1803 locks it
	pceIoWrite(p, &p->s.cpu, 0x1EE100, 0x5A);
	check("locked, saves read", pceIoRead(p, &p->s.cpu, 0x1EE100), 0xFF);
	put(7, 0x80);
	pceIoWrite(p, &p->s.cpu, 0x1EE100, 0x5A);
	check("open", pceIoRead(p, &p->s.cpu, 0x1EE100), 0x5A);
	get(3);
	check("locked again", pceIoRead(p, &p->s.cpu, 0x1EE100), 0xFF);
}

static void states(void) {
	start(&disc, PCE_CD_ARCADE);
	ready();
	put(0x209, 0x11);
	put(0x207, 1);
	for (unsigned i = 0; i < 1000; i++) {
		pceIoWrite(p, &p->s.cpu, 0x80000, (uint8_t) i);
	}
	command((uint8_t[10]) { 0xD8, 1, 0x01, 0, 0, 0, 0, 0, 0, 0x80 }, 10);
	status();
	for (unsigned i = 0; i < 5; i++) {
		frame();
	}
	uint8_t* const state = malloc(pceStateSize(p));
	size_t const size = pceSave(p, state);
	check("a state leaves out what's unused of 2 MiB", pceStateSize(p) - size == ARCADE_RAM - 1000, 1);
	static int16_t first[20][2 * PCE_SOUND_FRAMES];
	unsigned different = 0;
	for (unsigned i = 0; i < 20; i++) {
		frame();
		memcpy(first[i], p->sound, p->soundFrames * 4);
	}
	pceIoWrite(p, &p->s.cpu, 0x80000, 1);
	check("it loads", pceLoadState(p, state, size), 1);
	for (unsigned i = 0; i < 20; i++) {
		frame();
		different += memcmp(first[i], p->sound, p->soundFrames * 4) != 0;
	}
	check("and the music goes on the same: frames different", different, 0);
	check("what was written after it is gone", p->cd->arcadeRam[1000], 0);
	check("one cut short is refused", pceLoadState(p, state, size - 1), 0);
	// Another disc
	cdChangeDisc(p->cd, NULL);
	check("the tray opened", simple(0), 2);
	check("why", sense(), 0x0B);
	// The disc may be gone for good by now, so a state with its music playing mustn't read it
	reads = 0;
	pceLoadState(p, state, size);
	frame();
	check("a state loaded with the tray open reads no disc", reads, 0);
	cdChangeDisc(p->cd, &disc);
	ready();
	check("and closed", simple(0), 0);
	free(state);
}

// A voice sounds the same whatever the program does meanwhile: nothing, or reading the display's status over
// and over, which brings the unit up to date at other times
static void steadyVoice(void) {
	static uint8_t const polls[] = { 0xA9, 0xFF, 0x53, 0x01, 0xAD, 0x00, 0x00, 0x80, 0xFB };
	static uint32_t sums[3000];
	unsigned different = 0;
	for (unsigned pass = 0; pass < 2; pass++) {
		start(&disc, PCE_CD_PLAIN);
		struct CdState* const s = &p->cd->s;
		for (unsigned i = 0; i < CD_ADPCM; i++) {
			s->adpcm[i] = (uint8_t) (i * 37 ^ i >> 5);
		}
		set(0xFFFF, 0x10, 0);
		put(14, 15);
		put(13, 0x20);
		frame();
		if (pass) {
			memcpy(p->rom + 0x10, polls, sizeof polls);
			p->rom[2] = 0x0D;
		}
		for (unsigned i = 0; i < 3000; i++) {
			pceRunFrame(p);
			uint32_t sum = p->soundFrames;
			for (unsigned k = 0; k < 2 * p->soundFrames; k++) {
				sum = sum * 31 + (uint16_t) p->sound[k];
			}
			different += pass && sums[i] != sum;
			sums[i] = sum;
		}
	}
	check("a voice under a busy program and an idle one: frames different", different, 0);
}

int main(void) {
	p = calloc(1, sizeof *p);
	if (!p) {
		return 2;
	}
	commands();
	data();
	slowAcknowledge();
	dataAsMusic();
	photoCd();
	voice();
	steadyVoice();
	voiceFade();
	music();
	memory();
	states();
	pceUnload(p);
	free(p);
	printf(bad ? "%u WRONG\n" : "all right\n", bad);
	return bad != 0;
}
