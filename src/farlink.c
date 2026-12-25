/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The link cable (link.c) between consoles on two devices. The programs keep time by counting, with no clock on the
// cable, so each console has to see the other's lines as they were at that very moment, which is long past when a
// network tells of it. But a console only depends on the other where it reads the port. So for each frame:
//
// - Both devices run it, taking the other's lines to do what they did in the frame before.
// - Each tells the other what its console put on its lines and when, and what it read and when.
// - Now both know both consoles' lines and reads, and so, with no further word, whether each read what was there. One
//   that didn't goes back to the start of the frame, runs it again with the lines as told, and tells again.
// - Once both have read what was there, the frame is what a cable would have given, and is shown.
//
// A frame takes the network one way at the least, and once more for every answer to an answer in it that couldn't be
// foreseen.

#include "pce.h"

#include <stdlib.h>
#include <string.h>

enum { MOST_LINES = 3000, MOST_READS = 4000, QUEUE = 8, VERSION = 1 };

#define FRAME(longer) (PCE_LINE * ((longer) ? 263 : 262))
// Where frames end, on the first console's clock: right after its picture's end, where link.c ends them
#define AFTER 6

// Reads of the same value as far apart as each other, as a loop that waits makes them
struct Reads {
	int32_t at, step;
	uint32_t count;
	uint8_t value;
};

struct Report {
	uint32_t readCount;
	struct Reads reads[MOST_READS];
	bool longer;
};

struct PceFar {
	struct PceLink link;
	unsigned side, reruns;
	struct Pce* p;
	uint32_t frame;
	int64_t from, to; // the frame's, on both consoles' clock
	bool inFrame, sending, broken;
	bool told; // the other's first word on this frame has come
	bool waiting; // the other has to run it again, and tells what came of it
	bool resetting; // the frame starts with one
	struct Report report[2];
	uint32_t agreed[2]; // where in its lines the frame starts
	uint8_t* state;
	size_t size;
	// What the player held as the frame started
	uint16_t buttons[PCE_PLAYERS];
	int16_t motionX[PCE_PLAYERS], motionY[PCE_PLAYERS];
	int64_t base;
	uint8_t* queue[QUEUE];
	size_t queued[QUEUE];
	unsigned queueCount;
};

struct PceFar* pceFarNew(struct Pce* p, unsigned side) {
	struct PceFar* const f = calloc(1, sizeof *f);
	uint8_t* const state = malloc(pceStateSize(p));
	if (!f || !state) {
		free(f);
		free(state);
		return NULL;
	}
	f->state = state;
	f->p = p;
	f->side = side & 1;
	f->link.far = f;
	struct PceLinkEnd* const own = &f->link.end[f->side];
	own->console = p;
	own->before = p->s.cpu.port & 3;
	f->link.end[!f->side].before = 3;
	// (as far apart as pceLink has them, and for its reasons)
	own->base = f->side ? -(PCE_LINE * PCE_LINK_AHEAD + 400) : 0;
	f->to = 0;
	p->link = &f->link;
	return f;
}

void pceFarFree(struct PceFar* f) {
	if (f) {
		f->p->link = NULL;
		for (unsigned i = 0; i < f->queueCount; i++) {
			free(f->queue[i]);
		}
		free(f->state);
		free(f);
	}
}

unsigned pceFarReruns(const struct PceFar* f) {
	return f->reruns;
}

void pceFarRead(struct PceFar* f, int64_t at, uint8_t value) {
	struct Report* const r = &f->report[f->side];
	int32_t const t = (int32_t) (at - f->from);
	struct Reads* const last = r->readCount ? &r->reads[r->readCount - 1] : NULL;
	if (last && last->value == value && (last->count == 1 || t == last->at + last->step * (int32_t) last->count)) {
		last->step = last->count == 1 ? t - last->at : last->step;
		last->count++;
	} else if (r->readCount < MOST_READS) {
		r->reads[r->readCount++] = (struct Reads) { t, 0, 1, value };
	} else {
		f->broken = true;
	}
}

// The frame, from its start, with the other's lines as they're known
static void run(struct PceFar* f) {
	struct PceLinkEnd* const own = &f->link.end[f->side];
	own->count = f->agreed[f->side];
	own->base = f->base;
	f->report[f->side].readCount = 0;
	f->p->soundFrames = 0;
	memcpy(f->p->buttons, f->buttons, sizeof f->buttons);
	memcpy(f->p->motionX, f->motionX, sizeof f->motionX);
	memcpy(f->p->motionY, f->motionY, sizeof f->motionY);
	if (f->resetting) {
		int64_t const now = own->base + f->p->s.cpu.clock;
		pceReset(f->p);
		own->base = now - f->p->s.cpu.clock;
		pceLinkWrite(f->p, f->p->s.cpu.clock, f->p->s.cpu.port);
	}
	pceRunTo(f->p, f->to - own->base);
	f->report[f->side].longer = f->p->s.longFrame;
	pceEndRun(f->p);
	f->sending = true;
	f->broken |= own->count - own->first >= PCE_LINK_LINES - 1 || own->count - f->agreed[f->side] > MOST_LINES;
}

// Whether a console read what was on the lines
static bool right(const struct PceFar* f, unsigned side) {
	const struct Report* const r = &f->report[side];
	for (uint32_t i = 0; i < r->readCount; i++) {
		for (uint32_t n = 0; n < r->reads[i].count; n++) {
			int64_t const at = f->from + r->reads[i].at + (int64_t) r->reads[i].step * n;
			if (pceLinkSees(&f->link.end[!side], &f->link.end[side], at) != r->reads[i].value) {
				return false;
			}
		}
	}
	return true;
}

// With both consoles' latest word there: who has to run it again. Both devices come to the same here.
static void judge(struct PceFar* f) {
	bool const own = right(f, f->side);
	f->waiting = !right(f, !f->side);
	if (!own) {
		pceLoadState(f->p, f->state, f->size);
		f->reruns++;
		run(f);
		// Now it has read what the other's lines did. But the other may no longer have read what its own do
		f->waiting |= !right(f, !f->side);
	}
	if (!f->waiting) {
		f->inFrame = false;
		f->frame++;
	}
}

static void put(uint8_t** at, uint32_t v) {
	for (; v > 127; v >>= 7) {
		*(*at)++ = (uint8_t) (v | 128);
	}
	*(*at)++ = (uint8_t) v;
}

static uint32_t get(const uint8_t** at, const uint8_t* end) {
	uint32_t v = 0;
	for (unsigned by = 0; *at < end && by < 35; by += 7) {
		uint8_t const b = *(*at)++;
		v |= (uint32_t) (b & 127) << by;
		if (!(b & 128)) {
			return v;
		}
	}
	*at = end + 1; // too short
	return 0;
}

size_t pceFarSend(struct PceFar* f, uint8_t* data) {
	if (!f->sending) {
		return 0;
	}
	f->sending = false;
	const struct PceLinkEnd* const own = &f->link.end[f->side];
	const struct Report* const r = &f->report[f->side];
	uint8_t* at = data;
	put(&at, VERSION);
	put(&at, f->inFrame ? f->frame : f->frame - 1); // (its last word may be what ended the frame here)
	put(&at, own->before | r->longer << 2);
	put(&at, own->count - f->agreed[f->side]);
	int64_t last = f->from;
	for (uint32_t i = f->agreed[f->side]; i != own->count; i++) {
		const struct PceLines* const l = &own->lines[i % PCE_LINK_LINES];
		put(&at, (uint32_t) (l->at - last) << 2 | l->value);
		last = l->at;
	}
	put(&at, r->readCount);
	int32_t then = 0;
	for (uint32_t i = 0; i < r->readCount; i++) {
		if ((size_t) (at - data) > PCE_FAR_PACKET - 32) {
			f->broken = true;
			return 0;
		}
		const struct Reads* const n = &r->reads[i];
		put(&at, (uint32_t) (n->at - then) << 2 | n->value);
		put(&at, n->count);
		if (n->count > 1) {
			put(&at, (uint32_t) n->step);
		}
		then = n->at;
	}
	return (size_t) (at - data);
}

// The other's word on this frame
static bool take(struct PceFar* f, const uint8_t* at, const uint8_t* end) {
	unsigned const side = !f->side;
	struct PceLinkEnd* const e = &f->link.end[side];
	struct Report* const r = &f->report[side];
	uint32_t const flags = get(&at, end);
	if (!f->frame) {
		e->before = flags & 3;
	}
	r->longer = flags >> 2 & 1;
	uint32_t const lines = get(&at, end);
	if (lines > MOST_LINES) {
		return false;
	}
	e->count = f->agreed[side];
	int64_t last = f->from;
	for (uint32_t i = 0; i < lines; i++) {
		uint32_t const v = get(&at, end);
		last += v >> 2;
		e->lines[e->count++ % PCE_LINK_LINES] = (struct PceLines) { last, v & 3 };
	}
	uint32_t const reads = get(&at, end);
	if (reads > MOST_READS) {
		return false;
	}
	int32_t then = 0;
	uint32_t all = 0;
	for (uint32_t i = 0; i < reads; i++) {
		uint32_t const v = get(&at, end);
		then = (int32_t) ((uint32_t) then + (v >> 2)) & 0xFFFFFFF;
		uint32_t const count = get(&at, end);
		uint32_t const step = count > 1 ? get(&at, end) : 0;
		if (count > 100000 || (all += count) > 400000) {
			return false;
		}
		r->reads[i] = (struct Reads) { then, (int32_t) (step & 0xFFFFFF), count, v & 3 };
	}
	r->readCount = reads;
	return at == end;
}

static bool next(struct PceFar* f) {
	// One word at a time, those on the next frame once this one is done. The first of each needs this console's too.
	// And what it has to say itself goes first: it may be another thing after.
	if (!f->inFrame || f->broken || f->sending || !f->queueCount || (f->told && !f->waiting)) {
		return false;
	}
	uint8_t* const data = f->queue[0];
	const uint8_t* at = data;
	const uint8_t* const end = data + f->queued[0];
	f->broken |= get(&at, end) != VERSION || get(&at, end) != f->frame || !take(f, at, end);
	free(data);
	f->queueCount--;
	memmove(f->queue, f->queue + 1, f->queueCount * sizeof *f->queue);
	memmove(f->queued, f->queued + 1, f->queueCount * sizeof *f->queued);
	f->told = true;
	if (!f->broken) {
		judge(f);
	}
	return !f->broken;
}

bool pceFarTake(struct PceFar* f, const uint8_t* data, size_t size) {
	uint8_t* const copy = f->queueCount < QUEUE && size && size <= PCE_FAR_PACKET ? malloc(size) : NULL;
	if (!copy) {
		f->broken = true;
		return false;
	}
	memcpy(copy, data, size);
	f->queue[f->queueCount] = copy;
	f->queued[f->queueCount++] = size;
	return !f->broken;
}

bool pceFarDone(struct PceFar* f) {
	while (next(f)) {
	}
	return !f->inFrame && !f->sending;
}

void pceFarBegin(struct PceFar* f, bool reset) {
	if (f->inFrame || f->sending) {
		return;
	}
	struct PceLinkEnd* const own = &f->link.end[f->side];
	int64_t const length = FRAME(f->report[0].longer);
	int64_t const before = f->from;
	f->from = f->frame ? f->to : -(PCE_LINE * PCE_LINK_AHEAD + 400);
	f->to = (f->frame ? f->to : AFTER) + length;
	f->resetting = reset;
	for (unsigned i = 0; i < 2; i++) {
		struct PceLinkEnd* const e = &f->link.end[i];
		uint32_t const start = f->agreed[i], count = e->count;
		f->agreed[i] = count;
		if (i != f->side && f->frame > 1) {
			// It's taken to do again what it did
			for (uint32_t n = start; n != count; n++) {
				struct PceLines l = e->lines[n % PCE_LINK_LINES];
				l.at += f->from - before;
				e->lines[e->count++ % PCE_LINK_LINES] = l;
			}
		}
		while (e->first != f->agreed[i] && e->lines[e->first % PCE_LINK_LINES].at <= f->from - PCE_LINK_RISE - PCE_LINE) {
			e->before = e->lines[e->first++ % PCE_LINK_LINES].value;
		}
	}
	memcpy(f->buttons, f->p->buttons, sizeof f->buttons);
	memcpy(f->motionX, f->p->motionX, sizeof f->motionX);
	memcpy(f->motionY, f->p->motionY, sizeof f->motionY);
	f->base = own->base;
	f->size = pceSave(f->p, f->state);
	f->inFrame = true;
	f->told = f->waiting = false;
	run(f);
}
