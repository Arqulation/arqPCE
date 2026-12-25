/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Two consoles joined by the cable of the handheld ones (the PC Engine GT and the TurboExpress). There's no
// port of its own for it: while a console holds CLR high, its controller port reads the other's CLR as bit 0,
// and as bit 1 a wire that both SELs share, low if either is. No one has written this down; it's what the
// games' own programs send, wait for and test a machine by. They keep time by counting, so each has to see
// the other's lines as they were at that very moment.
//
// Only a read needs the other console, so one runs alone until it reads, and then the other runs up to the
// same moment. What each put on its lines is kept for the other, which may be behind.

#include "pce.h"

#include <stdlib.h>
#include <string.h>

// A line that goes high takes a while to be seen so at the cable's other end; one that goes low is at once. The
// programs count on both. They look 35 cycles after they change a line, where a controller is read after 9, and
// they take the first CLR they see for an answer, though the other console raises its own for 9 cycles whenever
// it reads its controller.
// How long isn't known: from 10 to 28 cycles two games find each other whenever they meet, and with less or more they
// sometimes don't.
#define RISE PCE_LINK_RISE

// What has been high since then: the newest value that isn't after it, and all it had in that time
static uint8_t linesAt(const struct PceLinkEnd* e, int64_t at) {
	uint8_t seen = 3;
	for (uint32_t i = e->count; i != e->first;) {
		const struct PceLines* const l = &e->lines[--i % PCE_LINK_LINES];
		if (l->at <= at) {
			seen &= l->value;
			if (l->at <= at - RISE) {
				return seen;
			}
		}
	}
	return seen & e->before;
}

uint8_t pceLinkSees(const struct PceLinkEnd* other, const struct PceLinkEnd* own, int64_t at) {
	uint8_t const lines = linesAt(other, at);
	return (uint8_t) ((lines >> 1 & 1) | (lines & linesAt(own, at) & 1) << 1);
}

unsigned pceLinkReads[4]; // for the tests: how often each pair of lines was seen

bool pceLinkRead(struct Pce* p, int32_t now, uint8_t* value) {
	struct PceLink* const l = p->link;
	unsigned const side = p == l->end[1].console;
	struct PceLinkEnd* const other = &l->end[!side];
	int64_t const at = l->end[side].base + now;
	// The one that's being caught up is never ahead of the one that waits for it
	if (!l->catching && other->console) {
		l->catching = true;
		pceRunTo(other->console, at - other->base);
		l->catching = false;
	}
	*value = pceLinkSees(other, &l->end[side], at);
	if (l->far) {
		pceFarRead(l->far, at, *value);
	}
	pceLinkReads[*value]++;
	return true;
}

void pceLinkWrite(struct Pce* p, int32_t now, uint8_t value) {
	struct PceLink* const l = p->link;
	struct PceLinkEnd* const e = &l->end[p == l->end[1].console];
	if (e->count - e->first == PCE_LINK_LINES) {
		e->before = e->lines[e->first++ % PCE_LINK_LINES].value;
	}
	e->lines[e->count++ % PCE_LINK_LINES] = (struct PceLines) { e->base + now, value & 3 };
}

void pceLinkRebase(struct Pce* p, int32_t by) {
	struct PceLink* const l = p->link;
	l->end[p == l->end[1].console].base += by;
}

void pceLink(struct PceLink* l, struct Pce* first, struct Pce* second) {
	memset(l, 0, sizeof *l);
	l->end[0].console = first;
	l->end[1].console = second;
	// No two are switched on at the same moment. Were they in step, they'd look at the cable, and let go of
	// it, together every time, and never find each other. The second is ahead by less than the lines between two
	// pictures, so that when the first has finished a picture, and a state may be taken, neither is in one: what's
	// drawn so far isn't in a state.
	l->end[1].base = -(PCE_LINE * PCE_LINK_AHEAD + 400);
	for (unsigned i = 0; i < 2; i++) {
		l->end[i].before = l->end[i].console->s.cpu.port & 3;
		l->end[i].console->link = l;
	}
}

void pceUnlink(struct PceLink* l) {
	for (unsigned i = 0; i < 2; i++) {
		if (l->end[i].console) {
			l->end[i].console->link = NULL;
			l->end[i].console = NULL;
		}
	}
}

// What's older than both can't be asked for again
static void forget(struct PceLink* l) {
	int64_t const a = l->end[0].base + l->end[0].console->s.cpu.clock;
	int64_t const b = l->end[1].base + l->end[1].console->s.cpu.clock;
	int64_t const least = (a < b ? a : b) - RISE;
	for (unsigned i = 0; i < 2; i++) {
		struct PceLinkEnd* const e = &l->end[i];
		while (e->first != e->count && e->lines[e->first % PCE_LINK_LINES].at <= least) {
			e->before = e->lines[e->first++ % PCE_LINK_LINES].value;
		}
	}
	// Times stay small
	int64_t const by = l->end[0].base;
	for (unsigned i = 0; i < 2; i++) {
		l->end[i].base -= by;
		for (uint32_t n = l->end[i].first; n != l->end[i].count; n++) {
			l->end[i].lines[n % PCE_LINK_LINES].at -= by;
		}
	}
}

void pceLinkRunFrame(struct PceLink* l) {
	struct Pce* const a = l->end[0].console;
	struct Pce* const b = l->end[1].console;
	b->soundFrames = 0;
	pceRunFrame(a);
	l->catching = true;
	pceRunTo(b, l->end[0].base + a->s.cpu.clock - l->end[1].base);
	l->catching = false;
	pceEndRun(b);
	forget(l);
}

// --- States ---

// More than can be put on the lines in the time one takes to rise
#define KEPT 12
#define LINK_MAGIC 0x324B4E4C // "LNK2"

struct LinkState {
	int64_t base;
	struct PceLines lines[2][KEPT];
	uint32_t size[2]; // each console's
	uint8_t before[2], count[2];
	uint32_t magic;
};

size_t pceLinkStateSize(const struct PceLink* l) {
	return sizeof(struct LinkState) + pceStateSize(l->end[0].console) + pceStateSize(l->end[1].console);
}

size_t pceLinkSave(const struct PceLink* l, uint8_t* data) {
	struct LinkState s;
	memset(&s, 0, sizeof s);
	s.magic = LINK_MAGIC;
	s.base = l->end[1].base;
	uint8_t* at = data + sizeof s;
	for (unsigned i = 0; i < 2; i++) {
		const struct PceLinkEnd* const e = &l->end[i];
		s.before[i] = e->before;
		for (uint32_t n = e->first; n != e->count && s.count[i] < KEPT; n++) {
			s.lines[i][s.count[i]].at = e->lines[n % PCE_LINK_LINES].at;
			s.lines[i][s.count[i]++].value = e->lines[n % PCE_LINK_LINES].value;
		}
		size_t const took = pceSave(e->console, at);
		s.size[i] = (uint32_t) took;
		at += took;
	}
	memcpy(data, &s, sizeof s);
	return (size_t) (at - data);
}

bool pceLinkLoad(struct PceLink* l, const uint8_t* data, size_t size) {
	struct LinkState s;
	if (size < sizeof s) {
		return false;
	}
	memcpy(&s, data, sizeof s);
	size -= sizeof s;
	if (s.magic != LINK_MAGIC || s.size[0] > size || s.size[1] > size - s.size[0] || s.base < -PCE_LINK_FAR || s.base > PCE_LINK_FAR ||
		!pceLoadState(l->end[0].console, data + sizeof s, s.size[0]) ||
		!pceLoadState(l->end[1].console, data + sizeof s + s.size[0], s.size[1])) {
		return false;
	}
	for (unsigned i = 0; i < 2; i++) {
		struct PceLinkEnd* const e = &l->end[i];
		e->base = i ? s.base : 0;
		e->before = s.before[i] & 3;
		e->first = 0;
		e->count = s.count[i] < KEPT ? s.count[i] : KEPT;
		for (unsigned n = 0; n < e->count; n++) {
			int64_t const at = s.lines[i][n].at;
			e->lines[n] = (struct PceLines) { at < -PCE_LINK_FAR ? -PCE_LINK_FAR : at > PCE_LINK_FAR ? PCE_LINK_FAR : at,
				s.lines[i][n].value & 3 };
		}
	}
	return true;
}
