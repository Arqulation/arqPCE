/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The HuC6260 video colour encoder, which times the lines and turns the display's dots into colours; the
// SuperGrafx's HuC6202, which picks between two displays; and the picture they end up in.

#include "pce.h"

#include <string.h>

// What a television shows of a line, in ticks from the horizontal sync
#define SCREEN_LEFT 224
#define SCREEN_RIGHT 1352
#define SCREEN_TOP 14
#define SCREEN_BOTTOM 256

#define BORDER 0x100 // the colour around the display: the sprites' first
#define VCE_GREY 0x80

static uint8_t dotTicks(uint8_t control) {
	static const uint8_t ticks[4] = { 4, 3, 2, 2 };
	return ticks[control & 3];
}

static uint32_t colour(const struct PceState* s, unsigned n) {
	unsigned const c = s->colours[n];
	unsigned g = c >> 6 & 7, r = c >> 3 & 7, b = c & 7;
	if (s->vceControl & VCE_GREY) {
		unsigned const y = (299 * r + 587 * g + 114 * b) * 255 / 7000;
		return y << 16 | y << 8 | y;
	}
	return r * 255 / 7 << 16 | g * 255 / 7 << 8 | b * 255 / 7;
}

void videoColours(struct Pce* p) {
	for (unsigned n = 0; n < 512; n++) {
		p->rgb[n] = colour(&p->s, n);
	}
}

void videoStartLine(struct Pce* p) {
	struct PceState* const s = &p->s;
	unsigned const lines = s->longFrame ? 263 : 262;
	bool const sync = s->line == lines - 3;
	uint8_t const dot = dotTicks(s->vceControl);
	vdcLine(&s->vdc[0], s->lineAt, dot, sync);
	if (p->model == PCE_SUPERGRAFX) {
		vdcLine(&s->vdc[1], s->lineAt, dot, sync);
	}
	s->drawn = 0;
}

// One display's dots, border too, from from to to
static void stream(const struct Vdc* v, unsigned from, unsigned to, uint16_t* out, uint16_t border) {
	unsigned const left = vdcLeft(v), right = left + v->width;
	if (!vdcShown(v) || to <= left || from >= right) {
		for (unsigned x = from; x < to; x++) {
			*out++ = border;
		}
		return;
	}
	for (; from < left; from++) {
		*out++ = border;
	}
	unsigned const end = to < right ? to : right;
	vdcDots(v, from - left, end - left, out);
	out += end - from;
	for (unsigned x = end; x < to; x++) {
		*out++ = border;
	}
}

// The HuC6202: which display a dot comes from, by the windows it's in
static void join(const struct Pce* p, unsigned from, unsigned to, uint16_t* one, const uint16_t* two) {
	const struct PceState* const s = &p->s;
	int const left = SCREEN_LEFT / s->vdc[0].dot;
	uint8_t const areas[4] = { s->priority[1] >> 4, s->priority[1] & 15, s->priority[0] >> 4, s->priority[0] & 15 };
	for (unsigned i = 0; i < to - from; i++) {
		int const x = (int) (from + i) - left + 64;
		unsigned const in = (s->window[0] >= 64 && x < s->window[0]) | (s->window[1] >= 64 && x < s->window[1]) << 1;
		uint8_t const how = areas[in];
		uint16_t const a = one[i], b = two[i];
		uint16_t out;
		switch (how & 3) {
		case 0:
			out = 0;
			break;
		case 1:
			out = a;
			break;
		case 2:
			out = b;
			break;
		default: {
			bool const showsA = a & 15, showsB = b & 15;
			bool second;
			if (!showsA) {
				// Nothing in front: what's behind, or the backdrop, which either gives
				second = showsB;
			} else if (how >> 2 == 1) {
				second = showsB && (a & VDC_SPRITE) && !(b & VDC_SPRITE);
			} else if (how >> 2 == 2) {
				second = showsB && !(a & VDC_SPRITE) && (b & VDC_SPRITE);
			} else {
				second = false;
			}
			out = second ? b : a;
			break;
		}
		}
		one[i] = out;
	}
}

// The line's dots up to now, in the colours they have now
void videoDraw(struct Pce* p, int32_t now) {
	struct PceState* const s = &p->s;
	const struct Vdc* const v = &s->vdc[0];
	int32_t to = (now - v->dot0) / v->dot;
	int32_t const length = PCE_LINE / v->dot;
	to = to > length ? length : to;
	if (to <= s->drawn) {
		return;
	}
	if (p->unseen) {
		s->drawn = (uint16_t) to;
		return;
	}
	uint16_t dots[PCE_LINE / 2 + 4];
	unsigned const from = s->drawn, count = (unsigned) to - from;
	if (from == 0 && to == length && p->model != PCE_SUPERGRAFX && vdcShown(v) && vdcPlain(v)) {
		// The usual line: whole, and of the background alone
		uint32_t* const line = p->dots[s->line];
		uint32_t const border = p->rgb[BORDER];
		const uint8_t* const b = v->background + (v->scrollX & 7);
		unsigned const left = vdcLeft(v), right = left + v->width;
		unsigned x = 0;
		unsigned const from1 = left < count ? left : count, to1 = right < count ? right : count;
		for (; x < from1; x++) {
			line[x] = border;
		}
		for (; x < to1; x++) {
			line[x] = p->rgb[b[x - left]];
		}
		for (; x < count; x++) {
			line[x] = border;
		}
		s->drawn = (uint16_t) to;
		return;
	}
	stream(v, from, (unsigned) to, dots, BORDER);
	if (p->model == PCE_SUPERGRAFX) {
		uint16_t second[PCE_LINE / 2 + 4];
		stream(&s->vdc[1], from, (unsigned) to, second, BORDER);
		join(p, from, (unsigned) to, dots, second);
	}
	uint32_t* const out = p->dots[s->line] + from;
	for (unsigned i = 0; i < count; i++) {
		out[i] = p->rgb[dots[i]];
	}
	s->drawn = (uint16_t) to;
}

void videoEndLine(struct Pce* p) {
	struct PceState* const s = &p->s;
	const struct Vdc* v = &s->vdc[0];
	videoDraw(p, s->lineAt + PCE_LINE + v->dot);
	if (p->model == PCE_SUPERGRAFX && !vdcShown(v)) {
		v = &s->vdc[1];
	}
	p->rows[s->line] = (struct PceRow) { .dot = v->dot, .shown = vdcShown(v), .left = (uint16_t) vdcLeft(v), .width = v->width };
}

// The frame's picture. What's shown of a line is where most of the display's lines are (or everything a
// television would show), and lines of other widths are stretched to one that suits them all.
void videoFinish(struct Pce* p) {
	unsigned top = SCREEN_TOP, bottom = SCREEN_BOTTOM;
	int left = SCREEN_LEFT, right = SCREEN_RIGHT;
	if (!p->overscan) {
		unsigned best = 0, first = 0, last = 0;
		for (unsigned y = SCREEN_TOP; y < SCREEN_BOTTOM; y++) {
			const struct PceRow* const r = &p->rows[y];
			if (!r->shown) {
				continue;
			}
			first = first ? first : y;
			last = y;
			unsigned same = 1;
			while (y + 1 < SCREEN_BOTTOM && p->rows[y + 1].shown && p->rows[y + 1].dot == r->dot && p->rows[y + 1].left == r->left &&
				p->rows[y + 1].width == r->width) {
				last = ++y;
				same++;
			}
			if (same > best) {
				best = same;
				left = r->left * r->dot;
				right = left + r->width * r->dot;
			}
		}
		left = left < SCREEN_LEFT ? SCREEN_LEFT : left;
		right = right > SCREEN_RIGHT ? SCREEN_RIGHT : right;
		if (right - left < 512) {
			left = SCREEN_LEFT;
			right = SCREEN_RIGHT;
		}
		// 224 lines, unless the display needs more
		if (first >= 25 && last < 249) {
			top = 25;
			bottom = 249;
		} else {
			top = 16;
		}
		if (!best) {
			// Nothing shown at all: the shape stays as it was
			left = p->width ? SCREEN_LEFT + 32 : SCREEN_LEFT;
			right = p->width ? left + 1024 : SCREEN_RIGHT;
			top = 25;
			bottom = 249;
		}
	}
	uint8_t const dot = p->rows[top + (bottom - top) / 2].dot;
	bool same = !(left % dot);
	for (unsigned y = top; y < bottom && same; y++) {
		same = p->rows[y].dot == dot;
	}
	p->height = bottom - top;
	p->aspect = (right - left) * (2.0 / 7) / p->height;
	if (same) {
		p->width = (unsigned) (right - left) / dot;
		p->pitch = sizeof(p->dots[0]) / sizeof(p->dots[0][0]);
		p->picture = p->dots[top] + left / dot;
		return;
	}
	p->width = (unsigned) (right - left);
	p->pitch = PCE_MAX_WIDTH;
	p->picture = p->scaled;
	for (unsigned y = top; y < bottom && !p->unseen; y++) {
		uint32_t* const out = p->scaled + (y - top) * PCE_MAX_WIDTH;
		const uint32_t* const in = p->dots[y];
		uint8_t const d = p->rows[y].dot;
		for (int x = left; x < right; x++) {
			out[x - left] = in[x / d];
		}
	}
}

uint8_t videoRead(struct Pce* p, int32_t now, unsigned address) {
	struct PceState* const s = &p->s;
	(void) now;
	switch (address & 7) {
	case 4:
		return (uint8_t) s->colours[s->colourAddress];
	case 5: {
		uint8_t const v = (uint8_t) (0xFE | s->colours[s->colourAddress] >> 8);
		s->colourAddress = (s->colourAddress + 1) & 0x1FF;
		return v;
	}
	default:
		return 0xFF;
	}
}

void videoWrite(struct Pce* p, int32_t now, unsigned address, uint8_t value) {
	struct PceState* const s = &p->s;
	switch (address & 7) {
	case 0: {
		uint8_t const changed = s->vceControl ^ value;
		if (!changed) {
			break;
		}
		videoDraw(p, now);
		s->vceControl = value;
		if (changed & VCE_GREY) {
			videoColours(p);
		}
		uint8_t const dot = dotTicks(value), was = s->vdc[0].dot;
		if (dot != was) {
			// The dots already out keep their place on the screen
			unsigned const to = (unsigned) s->drawn * was / dot;
			uint32_t old[PCE_LINE / 2 + 4];
			memcpy(old, p->dots[s->line], sizeof old);
			for (unsigned i = 0; i < to && i < PCE_LINE / 2; i++) {
				p->dots[s->line][i] = old[i * dot / was];
			}
			vdcSetDot(&s->vdc[0], now, dot);
			if (p->model == PCE_SUPERGRAFX) {
				vdcSetDot(&s->vdc[1], now, dot);
			}
			int32_t const drawn = (now - s->vdc[0].dot0) / dot;
			s->drawn = (uint16_t) (drawn < 0 ? 0 : drawn > PCE_LINE / dot ? PCE_LINE / dot : drawn);
		}
		break;
	}
	case 2:
		s->colourAddress = (s->colourAddress & 0x100) | value;
		break;
	case 3:
		s->colourAddress = (uint16_t) ((s->colourAddress & 0xFF) | (value & 1) << 8);
		break;
	case 4:
	case 5: {
		uint16_t const was = s->colours[s->colourAddress];
		uint16_t const c = address & 1 ? (uint16_t) ((was & 0xFF) | (value & 1) << 8) : (uint16_t) ((was & 0x100) | value);
		if (c != was) {
			if (p->mode == PCE_EXACT) {
				videoDraw(p, now);
			}
			s->colours[s->colourAddress] = c;
			p->rgb[s->colourAddress] = colour(s, s->colourAddress);
		}
		if (address & 1) {
			s->colourAddress = (s->colourAddress + 1) & 0x1FF;
		}
		break;
	}
	default:
		break;
	}
}
