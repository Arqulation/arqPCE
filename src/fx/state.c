/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The PC-FX's save states: the machine, the drive, and the video that's between King's memory and the screen

#include "jit.h"
#include "../pce.h"

#include <string.h>

#define STATE_MAGIC 0x58465041 // "APFX"
#define STATE_VERSION 1
#define DRIVE_SIZE offsetof(struct CdState, adpcm) // the rest is a CD-ROM² unit's memory, which this one hasn't

struct Head {
	uint32_t magic, version, machine, drive;
};

struct Video {
	uint8_t tables[2][64];
	uint8_t scale, left, shown;
	bool ready[2];
	uint32_t at, scroll;
	int32_t line;
	uint32_t dots[2][16 * RAINBOW_WIDTH];
};

size_t fxStateSize(void) {
	return sizeof(struct Head) + sizeof(struct FxState) + DRIVE_SIZE + sizeof(struct Video);
}

static void flag(bool* b) {
	unsigned char c;
	memcpy(&c, b, 1);
	*b = c != 0;
}

static void inRange(int32_t* v, int32_t low, int32_t high) {
	*v = *v < low || *v > high ? 0 : *v;
}

// No value in a state, however it came there, may lead the machine outside its memory or into a loop
static void loaded(struct Fx* f) {
	struct FxState* const s = &f->s;
	int32_t const late = 1 << 20; // later than any of its times, which are from the frame's start
	bool* const flags[] = {
		&s->cpu.nmi, &s->cpu.halted, &s->cpu.dead, &s->cpu.loaded, &s->longFrame, &s->frameDone, &s->timerIrq, &s->copying, &s->half,
		&s->sending, &s->sendFull, &s->psg.centred, &s->pad[0].busy, &s->pad[0].done, &s->pad[0].input, &s->pad[1].busy, &s->pad[1].done,
		&s->pad[1].input,
	};
	for (unsigned i = 0; i < sizeof flags / sizeof *flags; i++) {
		flag(flags[i]);
	}
	s->cpu.r[0] = 0;
	s->cpu.pc &= ~1u;
	s->cpu.stored = s->cpu.stored > 2 ? 2 : s->cpu.stored;
	s->cpu.level = s->cpu.level < -1 || s->cpu.level > 15 ? -1 : s->cpu.level;
	inRange(&s->cpu.clock, 0, late);
	// States are made between frames
	s->lineAt = 0;
	s->line = s->line < (s->longFrame ? 263 : 262) ? s->line : 0;
	if (s->timerAt != INT32_MAX) {
		inRange(&s->timerAt, 0, late);
	}
	for (unsigned n = 0; n < 2; n++) {
		inRange(&s->pad[n].at, 0, late);
		struct FxVoice* const v = &s->voice[n];
		v->at &= 0x3FFFF;
		v->nibble &= 3;
		v->size = v->size > 48 ? 48 : v->size;
		v->level = v->level < -2048 || v->level > 2047 ? 0 : v->level;
		v->before = v->before < -2048 || v->before > 2047 ? 0 : v->before;
		inRange(&v->left, -65536, 65536);
		inRange(&v->right, -65536, 65536);
	}
	s->mask &= 0x7F;
	s->backupOpen &= 3;
	s->mixerSelect &= 31;
	s->colourAddress &= 511;
	s->kingSelect &= 127;
	s->voiceControl &= 0x3F;
	for (unsigned i = 0; i < 6; i++) {
		s->loud[i] &= 63;
	}
	inRange(&s->soundOffset, 0, PCE_SAMPLE - 1);
	inRange(&s->psg.now, 0, 600);
	psgLoaded(&s->psg);
	mixerLoaded(&s->mix);
	vdcLoaded(&s->vdc[0], 0);
	vdcLoaded(&s->vdc[1], 0);
	cdLoaded(&f->cd);
	f->cd.attention = s->king[1] >> 1 & 1;
	for (unsigned n = 0; n < 512; n++) {
		fxColour(f, n);
	}
}

void fxSave(struct Fx* f, uint8_t* data) {
	loaded(f); // whoever loads it then goes on from the same bytes
	struct Head const h = { STATE_MAGIC, STATE_VERSION, sizeof(struct FxState), DRIVE_SIZE };
	memcpy(data, &h, sizeof h);
	data += sizeof h;
	memcpy(data, &f->s, sizeof f->s);
	data += sizeof f->s;
	memcpy(data, &f->cd.s, DRIVE_SIZE);
	data += DRIVE_SIZE;
	struct Video v;
	memset(&v, 0, sizeof v);
	memcpy(v.tables, f->rainbow.tables, sizeof v.tables);
	v.scale = f->rainbow.scale;
	v.left = f->videoLeft;
	v.shown = f->videoShown;
	v.ready[0] = f->videoReady[0];
	v.ready[1] = f->videoReady[1];
	v.at = f->videoAt;
	v.scroll = f->videoScroll;
	v.line = f->videoLine;
	memcpy(v.dots, f->video, sizeof v.dots);
	memcpy(data, &v, sizeof v);
}

bool fxLoadState(struct Fx* f, const uint8_t* data, size_t size) {
	struct Head h;
	if (size < fxStateSize()) {
		return false;
	}
	memcpy(&h, data, sizeof h);
	if (h.magic != STATE_MAGIC || h.version != STATE_VERSION || h.machine != sizeof(struct FxState) || h.drive != DRIVE_SIZE) {
		return false;
	}
	data += sizeof h;
	memcpy(&f->s, data, sizeof f->s);
	data += sizeof f->s;
	memcpy(&f->cd.s, data, DRIVE_SIZE);
	data += DRIVE_SIZE;
	struct Video v;
	memcpy(&v, data, sizeof v);
	flag(&v.ready[0]);
	flag(&v.ready[1]);
	memcpy(f->rainbow.tables, v.tables, sizeof v.tables);
	f->rainbow.scale = v.scale & 15;
	f->videoLeft = v.left & 31;
	f->videoShown = v.shown & 1;
	f->videoReady[0] = v.ready[0];
	f->videoReady[1] = v.ready[1];
	f->videoAt = v.at;
	f->videoScroll = v.scroll;
	f->videoLine = v.line < 0 || v.line > 262 ? 0 : v.line;
	memcpy(f->video, v.dots, sizeof v.dots);
	loaded(f);
	f->stale = f->loop.changed = true;
	jitStateLoaded(f);
	return true;
}
