/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The HuC6272's registers and backgrounds, and the HuC6261, which joins all the pictures

#include "fx.h"

#include <string.h>

enum {
	KING_BUS = 0, KING_LINES, KING_BUS_MODE, KING_EXPECTED, KING_BUS_STATUS = 5, KING_BUS_IN, KING_BUS_START, KING_COPY_AT = 9,
	KING_COPY_LEFT, KING_COPY,
	KING_READ_AT = 0x0C, KING_WRITE_AT = 0x0D, KING_DATA = FX_KING_DATA, KING_PAGES = 0x0F, KING_MODES = 0x10, KING_ORDER = 0x12,
	KING_PROGRAM_AT = 0x13, KING_PROGRAM = 0x14, KING_PROGRAM_ON = 0x15, KING_ENDLESS = 0x16, KING_ADDRESSES = 0x20, KING_SIZES = 0x2C,
	KING_SCROLL = 0x30, KING_TURN = 0x38, KING_VIDEO = 0x40, KING_RASTER = 0x44, KING_VOICES = 0x50, KING_VOICE = 0x51, KING_VOICE_EVENTS = 0x53,
	KING_VOICE_AT = 0x58
};

// The program's own reads and writes, the drive's copies, the video and the backgrounds go round within a half of a page:
// a film's data is a ring that ends with one, with a picture's header sometimes across that end, and a picture as big as a
// half can start anywhere in it
static uint32_t inHalf(uint32_t at, uint32_t by) {
	return (at & 0x20000) | ((at + by) & 0x1FFFF);
}

// Bits 0 to 16 of an address count halfwords in a half of a page, bit 17 is which half, 18 to 27 are what's added after each
// (signed), and bit 31 is the page
static uint32_t step(uint32_t* at) {
	uint32_t const a = (*at & 0x3FFFF) | (*at >> 31) << 18;
	int32_t const by = (int32_t) (*at << 4) >> 22;
	*at = (*at & ~0x3FFFFu) | inHalf(*at & 0x3FFFF, (uint32_t) by);
	return a;
}

// --- The disc drive's bus. King is its initiator, with registers like an NCR 5380's. ---

enum { LINE_SELECT = 2, LINE_IN = 4, LINE_CONTROL = 8, LINE_MESSAGE = 16, LINE_REQUEST = 32, LINE_BUSY = 64, LINE_RESET = 128 };
enum { EVENT_VOICE = 0x400, EVENT_RASTER = FX_KING_RASTER, EVENT_COPIED = 0x2000, EVENT_PHASE = 0x4000 };

// This drive spins its disc up by itself
void fxDriveReset(struct Fx* f) {
	struct CdState* const d = &f->cd.s;
	bool const turning = d->motor == CD_READY;
	driveReset(&f->cd);
	if (!f->cd.noDisc) {
		d->motor = turning ? CD_READY : CD_STARTING;
		d->motorAt = turning ? CD_NEVER : f->s.cpu.clock + CD_MS(1800);
	}
}

static uint8_t lines(const struct Fx* f) {
	static const uint8_t phase[] = {
		[CD_FREE] = 0, [CD_COMMAND] = LINE_BUSY | LINE_CONTROL, [CD_BUSY] = LINE_BUSY, [CD_DATA_OUT] = LINE_BUSY,
		[CD_DATA_IN] = LINE_BUSY | LINE_IN, [CD_STATUS] = LINE_BUSY | LINE_CONTROL | LINE_IN,
		[CD_MESSAGE] = LINE_BUSY | LINE_CONTROL | LINE_IN | LINE_MESSAGE, [CD_MESSAGE_OUT] = LINE_BUSY | LINE_CONTROL | LINE_MESSAGE,
	};
	uint32_t const own = f->s.king[KING_LINES];
	return (uint8_t) (phase[f->cd.s.phase] | (f->cd.s.request ? LINE_REQUEST : 0) | (own & 4 ? LINE_SELECT : 0) | (own & 0x80));
}

static uint8_t onBus(const struct Fx* f) {
	return lines(f) & LINE_IN ? f->cd.s.bus : (uint8_t) f->s.king[KING_BUS];
}

// Copies what the drive has ready, and minds the phase
static void copy(struct Fx* f, int32_t now) {
	struct FxState* const s = &f->s;
	struct CdState* const d = &f->cd.s;
	if (!(s->king[KING_BUS_MODE] & 2) || !d->request) {
		return;
	}
	if (s->sendFull && (lines(f) >> 2 & 7) == (s->king[KING_EXPECTED] & 7)) {
		s->sendFull = false;
		d->out = s->send;
		driveTake(&f->cd, now);
		return;
	}
	if ((lines(f) >> 2 & 7) != (s->king[KING_EXPECTED] & 7)) {
		// Only once for each phase the program didn't expect
		if (s->copying || !(s->king[KING_BUS_MODE] & 0x100)) {
			s->kingEvents |= EVENT_PHASE;
			s->king[KING_BUS_MODE] |= 0x100;
			s->copying = false;
		}
		return;
	}
	if (!s->copying || d->phase != CD_DATA_IN) {
		return;
	}
	uint8_t const v = d->bus;
	driveTake(&f->cd, now);
	if (!s->half) {
		s->low = v;
	} else {
		uint32_t* const at = &s->king[KING_COPY_AT];
		s->kram[(*at & 0x3FFFF) | (s->king[KING_PAGES] & 1) << 18] = (uint16_t) (s->low | v << 8);
		*at = inHalf(*at, 1);
	}
	s->half = !s->half;
	s->king[KING_COPY_LEFT]--;
	if (!(s->king[KING_COPY_LEFT] & 0x3FFFF)) {
		s->king[KING_COPY_LEFT] = 0;
		s->copying = false;
		s->kingEvents |= s->king[KING_COPY] & 2 ? EVENT_COPIED : 0;
		s->king[KING_COPY] &= ~1u;
	}
}

// When the drive's next event is that a program can notice without looking: not each byte that's copied
int32_t fxKingNext(const struct Fx* f) {
	const struct FxState* const s = &f->s;
	if (!s->copying || s->sendFull || !(s->king[KING_BUS_MODE] & 2) || (lines(f) >> 2 & 7) != (s->king[KING_EXPECTED] & 7)) {
		return driveNext(&f->cd.s);
	}
	uint32_t const left = s->king[KING_COPY_LEFT] & 0x3FFFF;
	return driveBurst(&f->cd, left ? left : 0x40000);
}

void fxKingRun(struct Fx* f, int32_t now) {
	int32_t at;
	copy(f, now);
	for (;;) {
		at = driveNext(&f->cd.s);
		if (f->cd.s.partAt < at && f->cd.s.partAt <= now) {
			fxMusic(f);
			continue;
		}
		if (at > now) {
			break;
		}
		driveEvent(&f->cd, at);
		copy(f, at);
	}
}

// --- Sampled sound: two voices, from King's memory. The HuC6230 decodes them. ---

static void voiceStart(struct FxState* s, unsigned n) {
	s->voice[n].at = (s->king[KING_VOICE_AT + 4 * n] << 8) & 0x3FFFF;
	s->voice[n].nibble = 0;
}

static void voiceEvent(struct FxState* s, unsigned n, unsigned what) {
	// what is 0 for its end and 1 for the address between, whose interrupts are bits 1 and 2. The status has them
	// without: a game with both off waits there for a voice to end.
	s->voiceEvents |= (uint8_t) (1u << (2 * n + what));
	if (s->king[KING_VOICE + n] >> (1 + what) & 1) {
		s->kingEvents |= EVENT_VOICE;
	}
}

static void voiceStep(struct FxState* s, unsigned n) {
	struct FxVoice* const v = &s->voice[n];
	const uint32_t* const r = &s->king[KING_VOICE_AT + 4 * n];
	fxVoiceNibble(s, n, s->kram[v->at | (s->king[KING_PAGES] >> 8 & 1) << 18] >> 4 * v->nibble & 15);
	v->nibble = (v->nibble + 1) & 3;
	if (v->nibble) {
		return;
	}
	bool const end = v->at == (r[1] & 0x3FFFF);
	v->at = (v->at + 1) & 0x3FFFF;
	if (end) {
		if (s->king[KING_VOICE + n] & 1) {
			voiceStart(s, n);
		} else {
			s->king[KING_VOICES] &= ~(1u << n);
		}
		voiceEvent(s, n, 0);
	}
	if (v->at == ((r[2] << 6) & 0x3FFFF)) {
		voiceEvent(s, n, 1);
	}
}

// Every 16 lines King hands over a strip, which is shown while the next one is decoded. With the BIOS's start
// at line 6, that puts its first strip at the top of the picture.

static void video(struct Fx* f, unsigned line) {
	struct FxState* const s = &f->s;
	if (s->king[KING_VIDEO] & 1 && line == (s->king[KING_VIDEO + 2] & 0x1FF)) {
		f->videoAt = s->king[KING_VIDEO + 1] & 0x3FFFF;
		f->videoLeft = s->king[KING_VIDEO + 3] & 31;
		f->videoReady[0] = f->videoReady[1] = false;
		f->videoLine = (int) line;
	} else if ((int) line - f->videoLine != 16 || !(f->videoLeft || f->videoReady[!f->videoShown])) {
		return;
	}
	f->videoLine = (int) line;
	f->videoReady[f->videoShown] = false;
	f->videoShown ^= 1;
	if (!f->videoLeft) {
		return;
	}
	f->videoLeft--;
	const uint16_t* const page = s->kram + (s->king[KING_PAGES] >> 12 & 1 ? 0x40000 : 0);
	struct FxLate* const late = &f->late[!f->videoShown];
	uint8_t* const bytes = late->bytes;
	for (unsigned i = 0; i < FX_STRIP / 2; i++) {
		uint16_t const v = page[inHalf(f->videoAt, i) & 0x3FFFF];
		bytes[2 * i] = (uint8_t) v;
		bytes[2 * i + 1] = (uint8_t) (v >> 8);
	}
	uint32_t* const dots = f->video[!f->videoShown];
	late->wanted = f->rainbow.blind = f->unseen;
	if (f->unseen) {
		memcpy(late->tables, f->rainbow.tables, sizeof late->tables);
		late->scale = f->rainbow.scale;
	} else {
		memset(dots, 0, sizeof f->video[0]);
	}
	f->rainbow.exact = false;
	unsigned const used = rainbowStrip(&f->rainbow, bytes, FX_STRIP, dots);
	f->rainbow.blind = false;
	f->videoStrips += used != 0;
	f->videoExact += f->rainbow.exact;
	f->videoReady[!f->videoShown] = used && f->rainbow.exact;
	f->videoAt = inHalf(f->videoAt, (used + 1) / 2);
	f->videoLeft = used ? f->videoLeft : 0;
}

void fxVideoWhole(struct Fx* f) {
	struct Rainbow* const r = &f->rainbow;
	for (unsigned n = 0; n < 2; n++) {
		struct FxLate* const late = &f->late[n];
		if (!late->wanted) {
			continue;
		}
		late->wanted = false;
		uint8_t tables[2][64];
		uint8_t const scale = r->scale, unknown = r->unknown;
		bool const exact = r->exact;
		memcpy(tables, r->tables, sizeof tables);
		memcpy(r->tables, late->tables, sizeof tables);
		r->scale = late->scale;
		memset(f->video[n], 0, sizeof f->video[n]);
		rainbowStrip(r, late->bytes, FX_STRIP, f->video[n]);
		memcpy(r->tables, tables, sizeof tables);
		r->scale = scale;
		r->unknown = unknown;
		r->exact = exact;
	}
}

void fxKingLine(struct Fx* f, unsigned line) {
	struct FxState* const s = &f->s;
	video(f, line);
	if (s->king[KING_VIDEO] & 2 && line == (s->king[KING_RASTER] & 0x1FF)) {
		s->kingEvents |= EVENT_RASTER;
	}
	// Two samples a line at the fastest rate, 31.47 kHz
	unsigned const every = 1u << (s->king[KING_VOICES] >> 2 & 3);
	for (unsigned i = 0; i < 2; i++) {
		unsigned const part = ++s->voiceTicks & (every - 1);
		for (unsigned n = 0; n < 2; n++) {
			if (!part && s->king[KING_VOICES] >> n & 1) {
				voiceStep(s, n);
			}
			fxVoiceLevel(f, n, s->lineAt + (int32_t) i * (FX_LINE / 2), part + 1, every);
		}
	}
}

static void busWrite(struct Fx* f, unsigned r, uint32_t was, uint32_t v) {
	struct FxState* const s = &f->s;
	int32_t const now = s->cpu.clock;
	switch (r) {
	case KING_BUS:
		f->cd.s.out = (uint8_t) v;
		break;
	case KING_LINES:
		if (v & ~was & 0x80) {
			fxDriveReset(f);
			break;
		}
		// The drive is number 2 on the bus: no other answers
		if (v & ~was & 4 && s->king[KING_BUS] & 4) {
			driveSelect(&f->cd, now);
		}
		driveAttention(&f->cd, now, v & 2);
		driveAcknowledge(&f->cd, now, v & 0x10);
		break;
	case KING_BUS_MODE:
		s->copying &= v >> 1 & 1;
		s->sending &= v >> 1 & 1;
		s->sendFull &= v >> 1 & 1;
		s->king[r] = v & 0xFF;
		break;
	case KING_BUS_START:
		s->copying = s->king[KING_COPY] & 1;
		s->sending = s->sendFull = false;
		s->half = false;
		copy(f, now);
		break;
	case KING_COPY_AT:
		s->king[r] = v & 0x3FFFF;
		break;
	case KING_COPY_LEFT:
		s->king[r] = v & 0x3FFFE;
		break;
	default:
		break;
	}
}

// Whether a byte waits that a program copying by itself may take or give at 606
static bool ready(const struct Fx* f) {
	const struct FxState* const s = &f->s;
	if (s->sending) {
		return !s->sendFull; // it has room for a byte, whether or not the drive wants one
	}
	return s->king[KING_BUS_MODE] & 2 && !s->copying && f->cd.s.request && (lines(f) >> 2 & 7) == (s->king[KING_EXPECTED] & 7);
}

static uint32_t busRead(struct Fx* f, unsigned r, bool upper) {
	struct FxState* const s = &f->s;
	switch (r) {
	case KING_BUS:
	case KING_BUS_IN:
		return onBus(f);
	case KING_BUS_STATUS:
		if (upper) {
			uint32_t const v = onBus(f);
			if (ready(f) && !s->sending) {
				driveTake(&f->cd, s->cpu.clock);
			}
			return v << 16;
		}
		// As a 5380's: the data request, the interrupt, whether the phase is the expected one, and the ACK line
		return (ready(f) ? 0x40u : 0) | (s->kingEvents & EVENT_PHASE ? 0x10 : 0) |
			((lines(f) >> 2 & 7) == (s->king[KING_EXPECTED] & 7) ? 8 : 0) | f->cd.s.acknowledge;
	case KING_BUS_START:
		s->kingEvents &= ~EVENT_PHASE;
		return 0;
	default:
		return s->king[r];
	}
}

uint32_t fxKingRead(struct Fx* f, unsigned a, bool wide) {
	struct FxState* const s = &f->s;
	if (a < 4) {
		uint32_t const bus = lines(f);
		if (a & 2) {
			return bus;
		}
		uint32_t const v = s->kingSelect | s->kingEvents | (wide ? bus << 16 : 0);
		// A game turns the line's interrupt on with a handler that only reads this, so that must be enough to end it
		s->kingEvents &= ~EVENT_RASTER;
		return v;
	}
	unsigned const r = s->kingSelect;
	uint32_t v;
	if (r == KING_DATA) {
		v = s->kram[step(&s->king[KING_READ_AT])];
		return wide ? v | (uint32_t) s->kram[step(&s->king[KING_READ_AT])] << 16 : v;
	}
	if (r == KING_VOICE_EVENTS) {
		v = s->voiceEvents;
		s->voiceEvents = 0;
		s->kingEvents &= ~EVENT_VOICE;
		return v;
	}
	if (r == KING_COPY) {
		// (Not by reading the events: other interrupts' handlers do that, to put the selected register back)
		s->kingEvents &= ~EVENT_COPIED;
	}
	v = r <= KING_COPY ? busRead(f, r, a & 2 && !wide) : s->king[r];
	if ((r == 4 || r == 8) && f->unknown) {
		f->unknown(f, 0x10000 | r, v, false);
	}
	return wide ? v : a & 2 ? v >> 16 : v & 0xFFFF;
}

void fxKingWrite(struct Fx* f, unsigned a, uint32_t value, bool wide) {
	struct FxState* const s = &f->s;
	if (a < 4) {
		s->kingSelect = a & 2 ? s->kingSelect : value & 0x7F;
		return;
	}
	unsigned const r = s->kingSelect;
	if (r == KING_DATA) {
		s->kram[step(&s->king[KING_WRITE_AT])] = (uint16_t) value;
		if (wide) {
			s->kram[step(&s->king[KING_WRITE_AT])] = (uint16_t) (value >> 16);
		}
		return;
	}
	if (r == KING_PROGRAM) {
		s->program[s->programAddress++ & 15] = (uint16_t) value;
		return;
	}
	if (r == KING_PROGRAM_AT) {
		s->programAddress = value & 15;
	}
	if (r == KING_BUS_STATUS) {
		if (!(a & 2)) {
			s->sending = s->king[KING_BUS_MODE] >> 1 & 1;
			s->sendFull = false;
		} else if (s->sending) {
			s->send = (uint8_t) value;
			s->sendFull = true;
			copy(f, s->cpu.clock);
		} else if (ready(f)) {
			f->cd.s.out = (uint8_t) value;
			driveTake(&f->cd, s->cpu.clock);
		}
		return;
	}
	uint32_t* const to = &s->king[r];
	uint32_t const was = *to;
	*to = wide ? value : a & 2 ? (*to & 0xFFFF) | value << 16 : (*to & 0xFFFF0000) | (value & 0xFFFF);
	if (r <= KING_COPY) {
		if (r == KING_COPY && !(*to & 2)) {
			s->kingEvents &= ~EVENT_COPIED;
		}
		busWrite(f, r, was, *to);
	} else if (r == KING_VIDEO && !(*to & 2)) {
		s->kingEvents &= ~EVENT_RASTER;
	} else if (r == KING_VOICES) {
		for (unsigned n = 0; n < 2; n++) {
			if (*to & ~was & 1u << n) {
				voiceStart(s, n);
			}
		}
	}
	if ((r == 4 || r == 8 || r > 0x3F) && f->unknown) {
		f->unknown(f, 0x10000 | r, value, true);
	}
}

// --- The backgrounds ---

// A dot: a colour number, or with DIRECT its own Y8U8V8
#define DIRECT 0x80000000u
#define CLEAR 0xFFFFFFFFu
#define SOLID 0x40000000u // never see-through

static uint32_t yuv16(uint16_t c) {
	return DIRECT | (uint32_t) (c >> 8) << 16 | (c & 0xF0u) << 8 | (c & 15u) << 4;
}

// One dot of a picture whose rows of eight dots each take so many halfwords
static uint32_t dotAt(const uint16_t* page, uint32_t at, unsigned mode, unsigned x) {
	switch (mode) {
	case 1: {
		unsigned const n = page[at & 0x3FFFF] >> (14 - 2 * x) & 3;
		return n ? n : CLEAR;
	}
	case 2: {
		unsigned const n = page[(at + (x >> 2)) & 0x3FFFF] >> (12 - 4 * (x & 3)) & 15;
		return n ? n : CLEAR;
	}
	case 3: {
		unsigned const n = page[(at + (x >> 1)) & 0x3FFFF] >> (8 - 8 * (x & 1)) & 255;
		return n ? n : CLEAR;
	}
	case 4: {
		uint16_t const c = page[(at + x) & 0x3FFFF];
		return c >> 8 ? yuv16(c) : CLEAR;
	}
	default: {
		// Two dots have their own Y and share U and V
		uint16_t const y = page[(at + (x & ~1u)) & 0x3FFFF], c = page[(at + (x | 1)) & 0x3FFFF];
		unsigned const l = y >> (8 - 8 * (x & 1)) & 255;
		return l ? DIRECT | l << 16 | c : CLEAR;
	}
	}
}

// King fetches only what its program has: 16 accesses, over and over, each to a halfword of eight dots' picture (or
// of its table). A dot whose halfword isn't fetched doesn't show. Gives those that do, as bits.
static unsigned fetched(const struct FxState* s, unsigned n, unsigned mode) {
	unsigned words = 0, dots = 0;
	for (unsigned i = 0; i < 16; i++) {
		uint16_t const code = s->program[i];
		if (!(code & 0x100) && (code >> 6 & 3) == n && code & 0x20) {
			return 0xFF; // for a turned one, each access is wherever its dot is
		}
		if (!(code & 0x100) && (code >> 6 & 3) == n && (code >> 3 & 3) < 2) {
			words |= 1u << (code & 7);
		}
	}
	for (unsigned x = 0; x < 8; x++) {
		unsigned const need = mode == 1 ? 1 : mode == 2 ? 1u << (x >> 2) : mode == 3 ? 1u << (x >> 1) : mode == 4 ? 1u << x : 3u << (x & ~1u);
		dots |= (words & need) == need ? 1u << x : 0;
	}
	return dots;
}

// The eight dots of a cell's row, as colours; colours is yuv from the background's first, wrapping at 512
static inline void cellDots(const uint32_t* yuv, unsigned first, const uint16_t* page, uint32_t at, unsigned mode, uint32_t* out) {
	uint16_t const w = page[at & 0x3FFFF];
	switch (mode) {
	case 1:
		for (unsigned x = 0; x < 8; x++) {
			unsigned const n = w >> (14 - 2 * x) & 3;
			out[x] = n ? yuv[(n + first) & 511] : CLEAR;
		}
		break;
	case 2: {
		uint32_t const both = (uint32_t) w << 16 | page[(at + 1) & 0x3FFFF];
		for (unsigned x = 0; x < 8; x++) {
			unsigned const n = both >> (28 - 4 * x) & 15;
			out[x] = n ? yuv[(n + first) & 511] : CLEAR;
		}
		break;
	}
	case 3:
		for (unsigned x = 0; x < 8; x += 2) {
			uint16_t const two = page[(at + x / 2) & 0x3FFFF];
			out[x] = two >> 8 ? yuv[((two >> 8) + first) & 511] : CLEAR;
			out[x + 1] = two & 255 ? yuv[((two & 255) + first) & 511] : CLEAR;
		}
		break;
	default:
		for (unsigned x = 0; x < 8; x++) {
			out[x] = dotAt(page, at, mode, x);
		}
		break;
	}
}

// A background's row, as colours. Returns whether there may be anything in it.
static bool background(const struct FxState* s, const uint32_t* yuv, unsigned n, unsigned row, unsigned width, uint32_t* out) {
	static const uint8_t halfwords[8] = { 0, 1, 2, 4, 8, 8, 8, 8 };
	unsigned const whole = s->king[KING_MODES] >> 4 * n & 15, mode = whole & 7;
	bool const table = whole & 8;
	for (unsigned x = 0; x < width; x++) {
		out[x] = CLEAR;
	}
	if (!mode || !(s->king[KING_PROGRAM_ON] & 1)) {
		return false;
	}
	unsigned const first = (s->mixer[5 + n / 2] >> 8 * (n & 1) & 255) * 2;
	const uint16_t* const page = s->kram + (s->king[KING_PAGES] >> 4 & 1 ? 0x40000 : 0);
	static const uint8_t bases[4] = { 0, 4, 8, 10 }; // the first two have a second picture's after theirs
	unsigned const base = KING_ADDRESSES + bases[n];
	uint32_t const sizes = s->king[KING_SIZES + n];
	unsigned const high = 1u << (sizes & 15), wide = 1u << (sizes >> 4 & 15);
	unsigned const across = wide >> 3 ? wide >> 3 : 1, words = halfwords[mode];
	uint32_t const cells = (s->king[base] & 0x1FF) << 10, picture = (s->king[base + 1] & 0x1FF) << 10;
	unsigned const dots = fetched(s, n, mode);
	bool const endless = s->king[KING_ENDLESS] >> n & 1; // else it's there once
	// The first can be turned and scaled: 8.8 fixed point, about a middle
	bool const turned = !n && s->king[KING_ORDER] >> 12 & 1;
	const uint32_t* const r = &s->king[KING_TURN];
	int const atX = (int16_t) s->king[KING_SCROLL + 2 * n], atY = (int16_t) s->king[KING_SCROLL + 2 * n + 1];
	int const dx = atX - (int16_t) r[4], dy = (int) row + atY - (int16_t) r[5];
	int const a = (int16_t) r[0], b = (int16_t) r[1], c = (int16_t) r[2], d = (int16_t) r[3];
	for (unsigned i = 0; i < width; i++) {
		unsigned x = i + (unsigned) atX, y = row + (unsigned) atY;
		if (turned) {
			x = (unsigned) (((a * (dx + (int) i) + b * dy) >> 8) + (int16_t) r[4]);
			y = (unsigned) (((c * (dx + (int) i) + d * dy) >> 8) + (int16_t) r[5]);
		}
		if (!endless && (x >= wide || y >= high)) {
			continue; // (left of it and above it too, which are huge here)
		}
		x &= wide - 1;
		y &= high - 1;
		if (turned) {
			if (!(dots >> (x & 7) & 1)) {
				continue;
			}
			uint16_t const cell = table ? page[(cells + (y >> 3) * across + (x >> 3)) & 0x3FFFF] : 0;
			uint32_t const at = inHalf(picture, (table ? (cell & 0xFFFu) * 8 + (y & 7) : y * across + (x >> 3)) * words);
			uint32_t const dot = dotAt(page, at, mode, x & 7);
			unsigned const colours = !table || mode > 2 ? 0 : (unsigned) (cell >> 12) << (mode == 1 ? 2 : 4);
			out[i] = dot == CLEAR || dot & DIRECT ? dot : yuv[((dot | colours) + first) & 511];
			continue;
		}
		// Up to eight dots of a cell at once. Its first dot was looked at above, which the others go with.
		uint16_t const cell = table ? page[(cells + (y >> 3) * across + (x >> 3)) & 0x3FFFF] : 0;
		uint32_t const at = inHalf(picture, (table ? (cell & 0xFFFu) * 8 + (y & 7) : y * across + (x >> 3)) * words);
		unsigned const colours = !table || mode > 2 ? 0 : (unsigned) (cell >> 12) << (mode == 1 ? 2 : 4);
		unsigned const from = x & 7, count = 8 - from < width - i ? 8 - from : width - i;
		uint32_t eight[8];
		bool const direct = count == 8 && dots == 0xFF;
		cellDots(yuv, first + colours, page, at, mode, direct ? out + i : eight);
		for (unsigned k = 0; !direct && k < count; k++) {
			if (dots >> (from + k) & 1) {
				out[i + k] = eight[from + k];
			}
		}
		i += count - 1;
	}
	return true;
}

// --- Tetsu ---

static int clip(int n, int most) {
	return n < 0 ? 0 : n > most ? most : n;
}

static uint32_t rgb(uint32_t c) {
	int const l = (int) (c >> 16 & 255) << 10, cb = (int) (c >> 8 & 255) - 128, cr = (int) (c & 255) - 128;
	int const r = (l + 1436 * cr + 512) >> 10, g = (l - 352 * cb - 731 * cr + 512) >> 10, b = (l + 1815 * cb + 512) >> 10;
	return (uint32_t) (clip(r, 255) << 16 | clip(g, 255) << 8 | clip(b, 255));
}

// "Cellophane": eighths of the colour in front and of the one behind, as registers 10 to 15 have them
static inline uint32_t mix(const uint16_t* eighths, uint32_t front, uint32_t back) {
	int const fy = front >> 16 & 255, by = back >> 16 & 255;
	int const y = ((eighths[0] >> 8 & 15) * fy + (eighths[1] >> 8 & 15) * by) >> 3;
	int const fu = (int) (front >> 8 & 255) - 128, bu = (int) (back >> 8 & 255) - 128;
	int const fv = (int) (front & 255) - 128, bv = (int) (back & 255) - 128;
	int const u = ((eighths[0] >> 4 & 15) * fu + (eighths[1] >> 4 & 15) * bu) / 8 + 128;
	int const v = ((eighths[0] & 15) * fv + (eighths[1] & 15) * bv) / 8 + 128;
	return DIRECT | (uint32_t) (clip(y, 255) << 16 | clip(u, 255) << 8 | clip(v, 255));
}

void fxColour(struct Fx* f, unsigned n) {
	uint16_t const c = f->s.colours[n];
	f->yuv[n] = yuv16(c);
}

// These two have no branches, for the compiler to do several dots at a time
static void over(uint32_t* restrict line, const uint32_t* restrict dots, unsigned width) {
	for (unsigned x = 0; x < width; x++) {
		line[x] = dots[x] == CLEAR ? line[x] : dots[x];
	}
}

static void mixOver(uint32_t* restrict line, const uint32_t* restrict dots, unsigned width, const uint16_t* of) {
	uint16_t const eighths[2] = { of[0], of[1] };
	for (unsigned x = 0; x < width; x++) {
		uint32_t const c = dots[x], both = mix(eighths, c, line[x]);
		uint32_t const in = c & SOLID ? c : both;
		line[x] = c == CLEAR ? line[x] : in;
	}
}

static void show(uint32_t* restrict out, const uint32_t* restrict line, unsigned width) {
	for (unsigned x = 0; x < width; x++) {
		out[x] = rgb(line[x]);
	}
}

// Where the picture starts, in ticks from the line's start
#define PICTURE_LEFT 268

// Returns whether it shows anything
static bool display(const struct Vdc* v, unsigned width, unsigned dot, uint16_t* out) {
	int const left = (int) vdcLeft(v), from = PICTURE_LEFT / (int) dot;
	memset(out, 0, width * sizeof *out);
	int const start = from > left ? from : left, end = left + v->width < from + (int) width ? left + v->width : from + (int) width;
	if (!vdcShown(v) || start >= end) {
		return false;
	}
	vdcDots(v, (unsigned) (start - left), (unsigned) (end - left), out + (start - from));
	return true;
}

// The layers, as the cellophane register has them. The HuC6270s' backgrounds and sprites are one picture to
// them, so a dot of either hides the other's.
enum { LAYER_TILES, LAYER_SPRITES, LAYER_KING, LAYER_VIDEO = LAYER_KING + 4, LAYERS };

// A dot of video, unless its Y, U and V are all in the ranges that are see-through
static inline uint32_t keyed(const uint16_t* key, uint32_t c) {
	uint32_t const y = c >> 16 & 255, u = c >> 8 & 255, v = c & 255;
	uint32_t const in = (uint32_t) (y <= key[0] >> 8) & (uint32_t) (y >= (key[0] & 255u)) & (uint32_t) (u <= key[1] >> 8) &
		(uint32_t) (u >= (key[1] & 255u)) & (uint32_t) (v <= key[2] >> 8) & (uint32_t) (v >= (key[2] & 255u));
	return in ? CLEAR : DIRECT | c;
}

// King's backgrounds and the video are 256 dots across the picture whatever the HuC6270s are at: theirs take four ticks,
// and in a picture of 341 the displays' take three. A maker's logo is only in the middle that way.
#define KING_WIDTH 256
static void widen(uint32_t* dots) {
	for (unsigned x = FX_WIDTH; x-- > 0;) {
		dots[x] = dots[x * 3 / 4];
	}
}

void fxDrawLine(struct Fx* f, unsigned row) {
	struct FxState* const s = &f->s;
	uint16_t const mode = s->mixer[0], cellophane = s->mixer[14];
	unsigned const width = mode & 8 ? 341 : 256;
	f->width = width;
	uint32_t layer[LAYERS][FX_WIDTH];
	bool on[LAYERS] = { false };
	if (mode & 0x300) {
		uint16_t one[FX_WIDTH], two[FX_WIDTH];
		unsigned const dot = mode & 8 ? 3 : 4;
		bool const first = display(&s->vdc[0], width, dot, one), second = display(&s->vdc[1], width, dot, two);
		bool const any = first || second;
		// The second display is in front: the BIOS puts its cursor and text there, over the first's buttons
		uint16_t dots[FX_WIDTH], some = 0;
		for (unsigned x = 0; any && x < width; x++) {
			uint16_t const a = two[x] & 15 ? two[x] : one[x], shown = a & 15 ? a : 0;
			dots[x] = shown;
			some |= shown;
		}
		for (unsigned x = 0; any && mode & 0x40 && x < width; x++) {
			if (two[x] & 0x80 && !((one[x] | two[x]) & VDC_SPRITE)) {
				// 256 colours for a background, the upper four bits from the first display again. It's the second's
				// palette number that asks for them, with its top bit: a game has its status line in 16 beside it.
				dots[x] = (uint16_t) ((one[x] & 15) << 4 | (two[x] & 15));
				some |= dots[x];
			} else if (one[x] & VDC_SPRITE && !(two[x] & VDC_SPRITE) && two[x] & 0x80) {
				dots[x] = one[x]; // a sprite of the first display's isn't hidden by half a background
			}
		}
		for (unsigned x = 0; some && mode & 0x80 && x < width; x++) {
			if (one[x] & two[x] & VDC_SPRITE && one[x] & 15 && two[x] & 15) {
				// 256 colours: the first display has the upper four bits of a dot's number, the second the lower. Where
				// only one has a sprite it's as ever: a game has some of its people in one display only.
				dots[x] = (uint16_t) (VDC_SPRITE | (one[x] & 15) << 4 | (two[x] & 15));
			}
		}
		on[LAYER_TILES] = some && mode & 0x100;
		on[LAYER_SPRITES] = some && mode & 0x200;
		for (unsigned x = 0; some && x < width; x++) {
			uint16_t const a = dots[x];
			bool const sprite = a & VDC_SPRITE;
			layer[LAYER_TILES][x] = layer[LAYER_SPRITES][x] = CLEAR;
			if (a) {
				uint32_t const c = f->yuv[((a & 255u) + (s->mixer[4] >> (sprite ? 8 : 0) & 255) * 2) & 511];
				// Of the sprites, only some palettes' are see-through
				bool const solid = sprite && !(s->mixer[15] >> (a >> 4 & 15) & 1);
				layer[sprite ? LAYER_SPRITES : LAYER_TILES][x] = solid ? c | SOLID : c;
			}
		}
	}
	for (unsigned n = 0; n < 4; n++) {
		if (mode >> (10 + n) & 1 && s->king[KING_ORDER] >> 3 * n & 7) {
			uint32_t* const dots = layer[LAYER_KING + n];
			on[LAYER_KING + n] = background(s, f->yuv, n, row, KING_WIDTH, dots);
			if (on[LAYER_KING + n] && width > KING_WIDTH) {
				widen(dots);
			}
		}
	}

	int const strip = (int) f->s.line - f->videoLine;
	if (mode & 0x4000 && f->videoReady[f->videoShown] && strip >= 0 && strip < 16) {
		const uint32_t* const dots = f->video[f->videoShown] + strip * RAINBOW_WIDTH;
		const uint16_t* const key = s->mixer + 10; // the most and the least Y, U and V of what's see-through
		on[LAYER_VIDEO] = true;
		uint32_t* const out = layer[LAYER_VIDEO];
		unsigned const from = f->videoScroll & (RAINBOW_WIDTH - 1), across = RAINBOW_WIDTH;
		memcpy(out, dots + from, (RAINBOW_WIDTH - from) * sizeof *out);
		memcpy(out + RAINBOW_WIDTH - from, dots, from * sizeof *out);
		uint32_t some = 0;
		for (unsigned x = 0; x < across; x++) {
			some |= out[x];
		}
		if (some & RAINBOW_COLOUR) {
			for (unsigned x = 0; x < across; x++) {
				// Colour 0 is taken to be see-through, as in King's backgrounds: the BIOS puts a maker's logo on a wall
				unsigned const n = out[x] & 127;
				if (out[x] & RAINBOW_COLOUR) {
					out[x] = n ? f->yuv[(n + (s->mixer[7] & 255) * 2) & 511] : CLEAR;
				} else {
					out[x] = keyed(key, out[x]);
				}
			}
		} else {
			uint16_t const range[3] = { key[0], key[1], key[2] };
			for (unsigned x = 0; x < across; x++) {
				out[x] = keyed(range, out[x]);
			}
		}
		if (width > KING_WIDTH) {
			widen(out);
		}
	}

	// From the back to the front. Nothing says what two layers with the same priority do.
	uint32_t const constant = yuv16(s->mixer[13]);
	bool const mixed = cellophane & 0x4000, front = cellophane & 0x8000;
	uint32_t line[FX_WIDTH];
	for (unsigned x = 0; x < width; x++) {
		line[x] = mixed && !front ? constant : f->yuv[0];
	}
	static const uint8_t order[LAYERS] = { LAYER_KING + 3, LAYER_KING + 2, LAYER_KING + 1, LAYER_KING, LAYER_VIDEO, LAYER_TILES, LAYER_SPRITES };
	for (unsigned p = 0; p < 8; p++) {
		for (unsigned i = 0; i < LAYERS; i++) {
			unsigned const n = order[i];
			unsigned const priority = n < LAYER_KING ? s->mixer[8] >> 4 * n : n == LAYER_VIDEO ? s->mixer[8] >> 8 : s->mixer[9] >> 4 * (n - LAYER_KING);
			if (!on[n] || (priority & 7) != p) {
				continue;
			}
			// (whether or not the constant colour is mixed in too, which is all that bit 14 is about: games set only this)
			unsigned const set = cellophane >> 2 * n & 3;
			if (!set) {
				over(line, layer[n], width);
				continue;
			}
			mixOver(line, layer[n], width, s->mixer + 14 + 2 * set);
		}
	}
	// In front, the constant colour is mixed with all of it, by the first two eighths: a game's fades
	if (mixed && front && (s->mixer[16] || s->mixer[17] != 0x888)) {
		for (unsigned x = 0; x < width; x++) {
			line[x] = mix(s->mixer + 16, constant, line[x]);
		}
	}
	show(f->picture + row * FX_WIDTH, line, width);
}
