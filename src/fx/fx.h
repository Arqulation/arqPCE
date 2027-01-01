/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "../cd/cd.h"
#include "v810.h"
#include "../snd/huc6280psg.h"

// Its HuC6270s have twice the memory that a PC Engine's has, so they are built apart (fx/vdc.c), by other names
#define VDC_WORDS 0x10000
#define vdcDots fxVdcDots
#define vdcLeft fxVdcLeft
#define vdcLine fxVdcLine
#define vdcLoaded fxVdcLoaded
#define vdcPlain fxVdcPlain
#define vdcPowerOn fxVdcPowerOn
#define vdcQuickWrite fxVdcQuickWrite
#define vdcRead fxVdcRead
#define vdcRebase fxVdcRebase
#define vdcReset fxVdcReset
#define vdcRun fxVdcRun
#define vdcSetDot fxVdcSetDot
#define vdcShown fxVdcShown
#define vdcWrite fxVdcWrite
#include "../vdc.h"

#include <stddef.h>

// NEC's PC-FX: a V810 with 2 MiB, two HuC6270s ("7up"), the HuC6272 ("King": four backgrounds, 1 MiB of its
// own, and the disc drive's bus) and the HuC6261 ("Tetsu"), which puts their pictures together.
//
// Times are in clocks of the V810, which are those of the 21.48 MHz crystal.

#define FX_LINE 1365
#define FX_WIDTH 341
#define FX_HEIGHT 240
#define FX_RAM 0x200000
#define FX_MISS 3 // clocks for a word of program that the cache has not: a guess
#define FX_BIOS 0x100000
#define FX_BACKUP 0x8000
#define FX_CARD 0x20000 // the external backup memory
#define FX_KRAM 0x80000 // King's memory, in halfwords: two pages

// The interrupts, as their bits in the mask at port E40; the level of each is 15 less the bit, until a
// program sets another at E80 and EC0
enum { FX_IRQ_3D, FX_IRQ_VDC_B, FX_IRQ_KING, FX_IRQ_VDC_A, FX_IRQ_PAD, FX_IRQ_EXTERNAL, FX_IRQ_TIMER };

// The HuC6271's decoder: its code tables, and what a picture's first strip sets for the rest
#define RAINBOW_WIDTH 256
#define FX_STRIP 0x4000 // the most bytes that are looked at for one
#define RAINBOW_COLOUR 0x1000000u
struct Rainbow {
	uint16_t codes[2][4096];
	uint8_t tables[2][64], scale;
	uint8_t unknown; // the last kind of strip it doesn't know
	bool exact;      // the last strip's codes ended by where it does
	bool blind;      // the codes are only read past, and no dots made
};
void rainbowPowerOn(struct Rainbow* r);
unsigned rainbowStrip(struct Rainbow* r, const uint8_t* p, unsigned size, uint32_t* dots);

struct FxPad {
	bool busy, done, input;
	uint8_t control;
	int32_t at;
	uint32_t data;
};

struct FxState {
	struct V810 cpu;
	int32_t lineAt; // when the line started
	uint16_t line;
	bool longFrame, frameDone;

	uint8_t mask; // interrupts held back
	uint16_t priority[2];

	uint8_t timerControl;
	uint16_t timerPeriod;
	int32_t timerAt; // when it next runs out
	bool timerIrq;

	uint8_t backupOpen;
	struct FxPad pad[2];

	// Tetsu
	uint8_t mixerSelect;
	uint16_t mixer[32];
	uint16_t colourAddress;
	uint16_t colours[512];

	// King
	uint8_t kingSelect;
	uint32_t king[128];
	uint8_t programAddress;
	uint16_t kingEvents;  // what it interrupts for, as its status register has them
	bool copying;         // the drive's data, into its memory
	bool half;            // of a halfword: its low byte is there
	bool sending;         // a program gives the drive bytes by itself, through a buffer of one
	bool sendFull;
	uint8_t send;
	uint8_t low;
	uint16_t program[16];
	struct FxVoice {
		uint32_t at;     // the halfword it's at
		uint8_t nibble;  // and which four bits of it
		int16_t level, before; // what it decoded last, 12 bits, and the one before that
		uint8_t size;    // which of the steps' sizes is next
		int32_t left, right; // what it gives the mixer now
	} voice[2];
	uint8_t voiceEvents; // register 53
	uint8_t voiceTicks;

	// The HuC6230
	struct Psg psg;
	struct Mixer mix;
	int32_t soundOffset; // from the start of the mixer's block to the frame's
	uint8_t voiceControl, loud[6]; // the voices' left and right, and the disc's

	uint8_t ram[FX_RAM];
	uint8_t saves[FX_BACKUP + FX_CARD]; // the console's own, and the card's
	uint16_t kram[FX_KRAM];
	struct Vdc vdc[2];
};

struct Fx {
	struct FxState s;
	uint8_t bios[FX_BIOS];
	// What's plugged in, and what it says this frame: a pad's buttons as it sends them, or a mouse's two (bits 16 and 17)
	// and how far it went
	enum FxPort { FX_PAD, FX_MOUSE, FX_NOTHING } port[2];
	uint32_t buttons[2];
	int motionX[2], motionY[2];
	struct Cd cd; // the drive alone: its interface is King
	uint32_t yuv[512]; // the colours, as Y8U8V8
	// Video: what's left of the transfer, and the strip shown now with the one decoded for after it
	struct Rainbow rainbow;
	uint32_t video[2][16 * RAINBOW_WIDTH];
	uint32_t videoAt, videoScroll;
	uint8_t videoLeft, videoShown;
	bool videoReady[2];
	int videoLine; // where the shown strip started
	// Nobody will see this frame: a frontend runs one ahead of what it shows. It has no picture made, and its strips
	// are only read past; what's needed to make the last two whole afterwards is kept.
	bool unseen;
	bool everySprite; // more than 16 on a line are drawn (../vdc.h)
	struct FxLate {
		bool wanted;
		uint8_t tables[2][64], scale;
		uint8_t bytes[FX_STRIP];
	} late[2];
	unsigned videoStrips, videoExact; // how many there were, and how many decoded whole, for the tests
	uint32_t picture[FX_HEIGHT * FX_WIDTH];
	unsigned width, height;
	int16_t sound[2 * MIXER_ROOM]; // the frame's, at PCE_SOUND_RATE
	unsigned soundFrames;
	struct PsgFast psgFast;
	// At another speed, a frame's clocks are times as many over (both the same: as the console's). The processor's clock and
	// limit are in its own then while it runs, and in the console's, as all else always is, once a port is used.
	struct FxSpeed {
		int32_t times, over;
		int32_t own, was; // the processor's clock as the port was used, and that in the console's
		int32_t due;      // the limit in the console's
	} speed;
	int32_t limit;
	int32_t others; // and without the drive
	int32_t driveAt; // its next event, which may be before the limit: only a port shows it
	bool stale; // a port was used in a way that can change what the next use finds, before the limit
	// The loop the processor is in, if it only waits: see again() in fx.c
	struct FxLoop {
		uint32_t at;       // its branch
		bool changed;      // since it was last there, memory was written or a port used
		bool looks;        // it reads ports
		uint8_t times;     // how often it came back with nothing different
		uint32_t r[32], psw;
		bool loaded;
		uint8_t stored;
		int32_t clock, limit;
	} loop;
	struct Jit* jit; // the recompiler, if there is one: fx/jit.h
	// Told of each access to a port nothing answers, for the tests
	void (*fault)(struct Fx* f, uint32_t code, uint32_t at); // and of each exception and TRAP
	void (*unknown)(struct Fx* f, uint32_t port, uint32_t value, bool write);
};

// disc may be NULL, for an open tray, and is copied; its image stays the caller's
void fxInsert(struct Fx* f, const struct PceDisc* disc);
bool fxLoad(struct Fx* f, const uint8_t* bios, size_t size);
void fxReset(struct Fx* f);
// A cheat's: a byte of the main memory
bool fxPoke(struct Fx* f, uint32_t address, uint8_t value);
void fxRunFrame(struct Fx* f);
// The processor has times clocks for every over the console's has. Between frames; states are the same with it
void fxSetSpeed(struct Fx* f, unsigned times, unsigned over);
// Between frames
size_t fxStateSize(void);
void fxSave(struct Fx* f, uint8_t* data);
bool fxLoadState(struct Fx* f, const uint8_t* data, size_t size); // false, with nothing changed, if it's not one

// --- Inside ---

void fxDrawLine(struct Fx* f, unsigned row);
void fxVideoWhole(struct Fx* f); // makes the strips that an unseen frame left
void fxColour(struct Fx* f, unsigned n);
uint32_t fxKingRead(struct Fx* f, unsigned a, bool wide);
void fxDriveReset(struct Fx* f);
enum {
	FX_KING_RASTER = 0x800, // the one of King's events that reading them ends
	FX_KING_BUS = 5,        // the register with the drive's bus
	FX_KING_DATA = 0x0E,    // the one that is its memory
};
void fxKingLine(struct Fx* f, unsigned line); // at the start of each
void fxKingRun(struct Fx* f, int32_t now); // the drive, and what it gives King
int32_t fxKingNext(const struct Fx* f);
void fxKingWrite(struct Fx* f, unsigned a, uint32_t value, bool wide);

void fxSoundReset(struct Fx* f);
void fxSoundWrite(struct Fx* f, uint32_t port, uint8_t value);
void fxSoundEnd(struct Fx* f, int32_t end); // of the frame
void fxMusic(struct Fx* f); // the disc's next piece
void fxVoiceNibble(struct FxState* s, unsigned n, unsigned nibble);
void fxVoiceLevel(struct Fx* f, unsigned n, int32_t now, unsigned part, unsigned of);
