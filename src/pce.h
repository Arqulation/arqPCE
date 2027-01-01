/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "cd/cd.h"
#include "cpu/huc6280.h"
#include "snd/huc6280psg.h"
#include "snd/mixer.h"
#include "vdc.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// arqPCE: NEC's PC Engine and TurboGrafx-16, and the SuperGrafx, playing HuCards
// and CD-ROM² discs.

enum PceModel { PCE_PC_ENGINE, PCE_TURBOGRAFX, PCE_SUPERGRAFX };

// How closely the machine is followed. A state from one runs in the others.
enum PceMode {
	PCE_EXACT,    // everything where in time it happens
	PCE_BALANCED, // the picture is made a line at a time
	PCE_FAST,     // and what the display does to the processor's time is left out
};

enum PcePort { PCE_NOTHING, PCE_PAD, PCE_PAD6, PCE_MOUSE };

enum {
	PCE_I = 1 << 0, PCE_II = 1 << 1, PCE_SELECT = 1 << 2, PCE_RUN = 1 << 3,
	PCE_UP = 1 << 4, PCE_RIGHT = 1 << 5, PCE_DOWN = 1 << 6, PCE_LEFT = 1 << 7,
	PCE_III = 1 << 8, PCE_IV = 1 << 9, PCE_V = 1 << 10, PCE_VI = 1 << 11,
};

#define PCE_CLOCK 21477270.0 // the crystal, in Hz
#define PCE_LINE 1365        // its ticks a line
#define PCE_SAMPLE 450       // and a sample of sound: 47727 Hz
#define PCE_SOUND_RATE (PCE_CLOCK / PCE_SAMPLE)
#define PCE_PLAYERS 5
#define PCE_RAM 0x8000
#define PCE_CARD_RAM 0x8000
#define PCE_BACKUP 0x800
#define PCE_MAX_WIDTH 1130
#define PCE_MAX_HEIGHT 242
// The most sound one frame makes. It's about 800, but a block transfer can hold a frame open for longer.
#define PCE_SOUND_FRAMES 0x3000

struct PceState {
	struct HuC6280 cpu;
	struct Psg psg;
	struct Mixer mixer;
	int32_t soundOffset; // ticks between the mixer's block and the clock's zero

	// Where the frame is
	int32_t lineAt;  // when the line started
	uint16_t line;   // of the frame, from the first after the vertical sync
	bool frameDone;
	uint16_t drawn;  // dots of the line sent to the picture

	// The HuC6260 video colour encoder: its control register, table address and table
	uint8_t vceControl;
	uint16_t colourAddress;
	uint16_t colours[512];
	bool longFrame; // 263 lines, not 262

	// The SuperGrafx's HuC6202, which joins the two displays
	uint8_t priority[2];
	uint16_t window[2];
	bool storeSecond; // ST0, ST1 and ST2 go to the second display

	// The controllers' side
	uint8_t player; // the one the tap has picked
	uint8_t scan;   // how many times they were read: a six-button pad gives its other half every second time
	uint8_t mouseStep;
	int8_t mouseX[PCE_PLAYERS], mouseY[PCE_PLAYERS];
	int32_t mouseAt;

	uint8_t bank; // the 512 KiB of a big HuCard shown in its second half
	bool backupOpen;
	bool cardRamOn; // the HuCard has memory of its own, in banks $40 to $43
	uint8_t cardRam[PCE_CARD_RAM];
	uint8_t ram[PCE_RAM];
	uint8_t backup[PCE_BACKUP];
	struct Vdc vdc[2];
	struct HuC6280Transfer transfer; // one that the frame's end stopped
};

// A Memory Base 128, if one is plugged in (see memorybase.c)
#define PCE_MEMORY_BASE 0x20000
struct MemoryBase {
	struct MemoryBaseState {
		uint32_t at, length, left; // in bits
		uint8_t present; // 1, which tells its state from nothing
		uint8_t step, shift, out, reading;
		uint8_t pad[3];
	} s;
	uint8_t memory[PCE_MEMORY_BASE];
};

// Two consoles on a link cable (see link.c)
#define PCE_LINK_LINES 4096
#define PCE_LINK_AHEAD 9 // lines
#define PCE_LINK_FAR (PCE_LINE * 263ll * 8)
struct PceLink {
	struct PceLinkEnd {
		struct Pce* console;
		int64_t base; // when its clock was 0
		// What it put on its lines and when, from first to count, and what was there before
		struct PceLines {
			int64_t at;
			uint8_t value;
		} lines[PCE_LINK_LINES];
		uint32_t first, count;
		uint8_t before;
	} end[2];
	bool catching;
	struct PceFar* far; // the other console is on another device (see farlink.c), and end[]'s console NULL
};

struct Pce {
	struct PceState s;
	struct PceLink* link; // or NULL
	struct MemoryBase* base; // or NULL
	enum PceModel model;
	enum PceMode mode;
	unsigned percent; // the processor's speed against the console's (pceSetSpeed)
	int32_t fastCycle; // ticks a cycle at high speed: 3 on the console. To the nearest, if it's no whole number
	uint32_t rate; // the ticks then, in 65536ths (else 0)
	uint32_t part; // and what's left over of one
	struct PceHes { // a music file is loaded, not a card (see hes.c)
		bool on;
		uint8_t song; // the one a reset starts
		uint16_t request;
		uint8_t mpr[8];
	} hes;
	uint8_t* rom; // rounded up to whole 8 KiB banks
	unsigned romBanks;
	bool bigCard;
	struct Cd* cd; // the CD-ROM² unit, or NULL
	const uint8_t* read[256]; // each 8 KiB bank's memory, or NULL
	uint8_t* write[256];

	// What the player holds, for the next frame
	enum PcePort port[PCE_PLAYERS];
	uint16_t buttons[PCE_PLAYERS];
	int16_t motionX[PCE_PLAYERS], motionY[PCE_PLAYERS]; // a mouse's, right and down
	bool tap; // a multitap is plugged in; else the first player's controller is

	// How the picture is shown: everything a television's tube could show, or only the display
	bool overscan;
	bool everySprite; // more than the chip's 16 on a line are drawn, though the program is told of too many all the same
	bool unseen; // nobody will see this frame (a frontend runs one ahead of what it shows): no picture is made

	// The last frame: 0RGB8888, pitch pixels a row
	const uint32_t* picture;
	unsigned width, height, pitch;
	double aspect; // of the whole picture, width to height

	int16_t sound[2 * PCE_SOUND_FRAMES];
	unsigned soundFrames;
	double frameRate;

	// Made from the state
	uint32_t rgb[512];
	struct PceRow { // each line of the frame, as drawn
		uint8_t dot;     // ticks a dot
		bool shown;
		uint16_t left, width; // the display's, in dots
	} rows[263];
	uint32_t dots[263][PCE_LINE / 2 + 4];
	uint32_t scaled[PCE_MAX_HEIGHT * PCE_MAX_WIDTH];
	struct PsgFast psgFast;
	int32_t limit; // the processor runs until then
	int32_t stop;  // and not past this while it's run by pceRunTo
	bool stopping;
	// The last loop taken: where to, how the processor was, when, and whether anything but plain memory
	// was read, or any was written, since
	struct PceLoop {
		uint32_t registers;
		int32_t at;
		uint16_t pc;
		uint8_t s;
		bool busy;
	} loop;
};

// The game is copied. False if it isn't one.
bool pceLoad(struct Pce* p, const uint8_t* rom, size_t size, enum PceModel model);
// The same with no guess at what kind of dump it is
bool pceLoadPlain(struct Pce* p, const uint8_t* rom, size_t size, enum PceModel model);
// A HES music file, and one of its songs
bool hesIs(const uint8_t* data, size_t size);
bool hesLoad(struct Pce* p, const uint8_t* data, size_t size);
void hesPlay(struct Pce* p, uint8_t song);
// Plugs a CD-ROM² unit in, for a card just loaded: a System Card, which starts its disc, or any other.
// disc may be NULL, for an open tray, and is copied; its image stays the caller's.
bool pceAddCd(struct Pce* p, const struct PceDisc* disc, enum PceCdMemory memory);
// Plugs a Memory Base 128 in, for as long as the game is loaded
bool pceAddMemoryBase(struct Pce* p);
extern unsigned memoryBaseWoken;
void memoryBaseClock(struct MemoryBase* m, bool bit);
size_t memoryBaseSave(const struct MemoryBase* m, uint8_t* data);
bool memoryBaseFits(const uint8_t* data, size_t size);
void memoryBaseLoad(struct MemoryBase* m, const uint8_t* data, size_t size);
void pceUnload(struct Pce* p);
void pceReset(struct Pce* p);
void pceRunFrame(struct Pce* p);

// Joins two consoles, both just started or both at the end of a frame. Each then runs only by pceLinkRunFrame: a
// frame of the first, and the second for as long, which has its last whole picture and its sound since.
void pceLink(struct PceLink* l, struct Pce* first, struct Pce* second);
void pceUnlink(struct PceLink* l);
void pceLinkRunFrame(struct PceLink* l);
size_t pceLinkStateSize(const struct PceLink* l);
size_t pceLinkSave(const struct PceLink* l, uint8_t* data);
bool pceLinkLoad(struct PceLink* l, const uint8_t* data, size_t size);
// A console on a link cable whose other end is on another device (see farlink.c). side: 0 for one of them and 1 for the
// other. The console was just started, or is at the end of a frame.
struct PceFar* pceFarNew(struct Pce* p, unsigned side);
void pceFarFree(struct PceFar* f);
// Runs a frame, as far as it can be known, with the buttons the console has now. Then come pceFarTake's packets, until
// pceFarDone
void pceFarBegin(struct PceFar* f, bool reset);
// What to send the other device, if there's anything: its size
size_t pceFarSend(struct PceFar* f, uint8_t* data);
#define PCE_FAR_PACKET 32768
// What came from it. False if it can't be understood
bool pceFarTake(struct PceFar* f, const uint8_t* data, size_t size);
// Whether the frame is as it stays: the console then has its picture and sound
bool pceFarDone(struct PceFar* f);
// How often it was run again
unsigned pceFarReruns(const struct PceFar* f);

// The sound generator's version: the HuC6280A of later machines doesn't click when a level changes
void pceSetCentredSound(struct Pce* p, bool centred);

// The processor's high speed, in hundredths of the console's (25 to 400). Nothing else gets faster or slower, and a
// state can be loaded at any.
void pceSetSpeed(struct Pce* p, unsigned percent);
// A cheat's: a byte at an address of the processor's 2 MiB. In a card's program it stays, and *undo is where (else
// NULL), with what was there. False if there's no memory.
bool pcePoke(struct Pce* p, uint32_t address, uint8_t value, uint8_t** undo, uint8_t* was);

// As much as one takes at most
size_t pceStateSize(const struct Pce* p);
// How much this one takes. Only between frames, as is loading one
size_t pceSave(struct Pce* p, uint8_t* data);
// False, and nothing changed, if it isn't a state of this model's
bool pceLoadState(struct Pce* p, const uint8_t* data, size_t size);

// --- Inside ---

// Runs until its clock reaches this, through the ends of frames
void pceRunTo(struct Pce* p, int64_t clock);
// Then takes its sound and starts its clock again from 0 at the start of the line it's in
void pceEndRun(struct Pce* p);
uint8_t pceLinkSees(const struct PceLinkEnd* other, const struct PceLinkEnd* own, int64_t at);
void pceFarRead(struct PceFar* f, int64_t at, uint8_t value);
#define PCE_LINK_RISE (3 * 18) // ticks: see link.c
extern unsigned pceLinkReads[4];
bool pceLinkRead(struct Pce* p, int32_t now, uint8_t* value);
void pceLinkWrite(struct Pce* p, int32_t now, uint8_t value);
void pceLinkRebase(struct Pce* p, int32_t by);

// Brings everything but the processor up to its clock
void pceCatchUp(struct Pce* p, int32_t now);
// Whether the frame has ended by now, though its lines may not have been run yet
bool pceFrameOver(const struct Pce* p, int32_t now);
// How far the processor may run before something else happens
void pceSetLimit(struct Pce* p);
uint8_t pceIoRead(struct Pce* p, struct HuC6280* c, uint32_t address);
void pceIoWrite(struct Pce* p, struct HuC6280* c, uint32_t address, uint8_t value);
void pceStore(struct Pce* p, struct HuC6280* c, unsigned n, uint8_t value);
void pceMap(struct Pce* p);
void hesStart(struct Pce* p);
uint8_t hesWait(uint32_t address);

void pceCpuRun(struct Pce* p);
#ifdef PCE_TRACE
// The test's own (tests/trace.c)
void pceTrace(struct Pce* p);
void traceIo(const struct Pce* p, uint32_t address, uint8_t value, bool write);
#endif
void pceCpuReset(struct Pce* p);
void pceCpuSpeed(struct Pce* p);

// Its run and a transfer's rest where p->rate is set (cpupart.c)
void pcePartRun(struct Pce* p, struct HuC6280* c);
void pcePartTransfer(struct Pce* p, struct HuC6280* c, struct HuC6280Transfer t);

uint8_t pceIoReadPart(struct Pce* p, struct HuC6280* c, uint32_t a);
void pceIoWritePart(struct Pce* p, struct HuC6280* c, uint32_t a, uint8_t value);
void pceStorePart(struct Pce* p, struct HuC6280* c, unsigned n, uint8_t value);

// The ticks n cycles take, where a fast one is no whole number of them (p->rate)
static inline int32_t pceTicks(struct Pce* p, const struct HuC6280* c, int32_t n) {
	if (c->cycle == 12) {
		return n * 12;
	}
	p->part += (uint32_t) n * p->rate;
	int32_t const ticks = (int32_t) (p->part >> 16);
	p->part &= 0xFFFF;
	return ticks;
}
void pceCpuRebase(struct Pce* p, int32_t by);
void pceCpuLoaded(struct Pce* p);
void pceCpuIrq(struct Pce* p, unsigned line, bool active, int32_t at);
uint8_t pceCpuHardwareRead(struct Pce* p, uint32_t address);
void pceCpuHardwareWrite(struct Pce* p, uint32_t address, uint8_t value);

uint8_t pcePadsRead(struct Pce* p, uint8_t port);
void pcePadsWrite(struct Pce* p, int32_t now, uint8_t before, uint8_t value);

void videoColours(struct Pce* p);
void videoStartLine(struct Pce* p);
void videoDraw(struct Pce* p, int32_t now);
void videoEndLine(struct Pce* p);
void videoFinish(struct Pce* p);
uint8_t videoRead(struct Pce* p, int32_t now, unsigned address);
void videoWrite(struct Pce* p, int32_t now, unsigned address, uint8_t value);
