/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The CD-ROM² unit's drive: a SCSI target that takes one command at a time. Its commands are the ones
// Hudson's CD-ROM BIOS manual describes the BIOS by, with NEC's numbers for them; how long the bus takes was
// measured on real consoles with a logic analyser (docs/PLAN.md has the sources).

#include "cd/cd.h"

#include <string.h>

// What the drive does by itself, at stepAt
enum Step { NONE, SELECTED, RELEASE, SEIZE, TURN, RUN, SOUGHT, FINISH };

enum { GOOD = 0, CHECK = 2 };
enum {
	NOT_READY = 0x04, NO_DISC = 0x0B, NOT_AUDIO = 0x1C, NOT_DATA = 0x1D, BAD_COMMAND = 0x20, BAD_ADDRESS = 0x21,
	BAD_PARAMETER = 0x22, NOT_PLAYING = 0x2C,
};

#define REQUEST_FALLS CD_US(1.1) // after the program's ACK
#define NEXT_BYTE 54             // from one byte of data to the next
#define NEXT_COMMAND_BYTE CD_US(20)
// From a sector's last byte to the next one's first, when it has that already. A loader looks for this pause after the
// last byte, and gives the read up if an interrupt of its own lasted longer.
#define NEXT_SECTOR CD_MS(1)
#define THINKS CD_US(300)        // before it answers a command
#define SECTOR_FIFTHS 1431818    // five sectors' time at single speed: 75 a second
#define SPIN_UP CD_MS(1800)

// How many sectors go by in five of those times. The PC-FX's drive is double speed.
static int32_t inFifths(const struct Cd* c) {
	return (c->standard ? 10 : 5) * (c->quick ? 4 : 1);
}

static void step(struct CdState* s, int32_t at, enum Step what) {
	s->stepAt = at;
	s->step = (uint8_t) what;
}

static void freeBus(struct CdState* s) {
	s->phase = CD_FREE;
	s->request = s->taken = s->held = false;
	s->requestAt = CD_NEVER;
	s->reading = s->audioWait = false;
	step(s, CD_NEVER, NONE);
}

void driveReset(struct Cd* c) {
	struct CdState* const s = &c->s;
	freeBus(s);
	c->attention = false;
	s->length = 0;
	s->status = s->sense = 0;
	s->motor = CD_STOPPED;
	s->motorAt = CD_NEVER;
	s->headAt = s->partAt = CD_NEVER;
	s->head = s->start = s->ahead = s->wanted = 0;
	s->left = 0;
	s->audio = CD_SILENT;
	s->playMode = 3;
	s->playFrom = 0;
	s->playTo = c->disc.end;
	memset(s->q, 0, sizeof s->q);
}

const uint8_t* driveRaw(struct Cd* c, int32_t lba) {
	if (c->rawAt != lba) {
		memset(c->raw, 0, sizeof c->raw);
		if (c->disc.read && lba >= 0 && lba < c->disc.end) {
			c->disc.read(c->disc.image, lba, c->raw);
		}
		c->rawAt = lba;
	}
	return c->raw;
}

// --- Where the head is ---

static int32_t root(int64_t n) {
	int64_t r = 0;
	for (int64_t bit = INT64_C(1) << 40; bit; bit >>= 2) {
		if (n >= r + bit) {
			n -= r + bit;
			r = (r >> 1) + bit;
		} else {
			r >>= 1;
		}
	}
	return (int32_t) r;
}

// How far from the middle a sector is, in µm. The track starts 25 mm out, and each sector takes as much of
// the disc as a track 1.6 µm wide and about 16.7 mm long does.
static int32_t radius(int32_t lba) {
	return root(INT64_C(625000000) + (int64_t) (lba < 0 ? 0 : lba) * 8488);
}

static int32_t seekTime(const struct Cd* c, int32_t from, int32_t to) {
	int32_t const away = to - from;
	int32_t time;
	if (away >= 0 && away < 8) {
		time = away * (SECTOR_FIFTHS / (c->standard ? 10 : 5)); // it's coming by
	} else {
		int32_t const across = radius(to) - radius(from);
		int32_t const um = across < 0 ? -across : across;
		if (c->standard) {
			// The PC-FX's drive is six years younger. Double-speed drives of its day took 0.3 s on average, which is over
			// a third of the disc, 11 mm: 0.16 s, and 13 µs for each µm
			time = um < 100 ? CD_MS(60) : CD_MS(160) + um * 279;
		} else {
			time = um < 100 ? CD_MS(100) : CD_MS(230) + um * 1783;
		}
	}
	return c->quick ? time / 4 : time;
}

static int trackAt(const struct Cd* c, int32_t lba) {
	const struct PceDisc* const d = &c->disc;
	int track = d->first;
	for (int i = d->first; i <= d->last && i < 100; i++) {
		track = lba >= d->tracks[i].lba ? i : track;
	}
	return track;
}

static bool dataAt(const struct Cd* c, int32_t lba) {
	return c->disc.tracks[trackAt(c, lba)].control & 4;
}

// The same by the sector's own subchannel Q, which is right in the gap before a track too
static bool dataSector(struct Cd* c, int32_t lba) {
	const uint8_t* const q = driveRaw(c, lba) + 2352;
	unsigned first = 0;
	for (unsigned i = 0; i < 8; i++) {
		first = first << 1 | (q[i] >> 6 & 1);
	}
	return (first & 15) == 1 ? first & 0x40 : dataAt(c, lba);
}

// Whether a sector can be read: what's in it counts, not what the contents say. A magazine's disc has two programs in
// tracks that are down as audio, and its menu starts them.
static bool synced(const uint8_t* raw) {
	static const uint8_t sync[12] = { 0, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 0 };
	return !memcmp(raw, sync, sizeof sync);
}

static bool readable(struct Cd* c, int32_t lba) {
	return dataSector(c, lba) || synced(driveRaw(c, lba));
}

// --- The bus ---

static void ask(struct CdState* s, int32_t at) {
	s->requestAt = at;
	s->taken = s->held = false;
}

static void enter(struct CdState* s, enum CdPhase phase, int32_t at) {
	s->phase = (uint8_t) phase;
	s->at = 0;
	s->request = false;
	ask(s, at);
}

static void finish(struct CdState* s, int32_t now, uint8_t status, uint8_t sense) {
	s->status = status;
	s->sense = sense;
	s->reading = s->audioWait = false;
	step(s, CD_NEVER, NONE);
	enter(s, CD_STATUS, now + CD_US(50));
	s->bus = status;
}

static void fail(struct Cd* c, int32_t now, uint8_t sense) {
	finish(&c->s, now, CHECK, sense);
	if (c->log) {
		c->log(&c->s, true);
	}
}

static void reply(struct CdState* s, int32_t now, uint8_t length) {
	s->replyLength = length;
	enter(s, CD_DATA_IN, now + CD_US(50));
	s->bus = s->reply[0];
	s->expected = (uint16_t) length;
}

// The same for the PC-FX's, whose answers are longer: each byte is made as it's sent (answer, below)
static uint8_t answer(struct Cd* c, unsigned at);

static void replyLong(struct Cd* c, int32_t now, unsigned length, unsigned room) {
	struct CdState* const s = &c->s;
	s->expected = (uint16_t) (length < room ? length : room);
	if (!s->expected) {
		finish(s, now, GOOD, 0);
		return;
	}
	enter(s, CD_DATA_IN, now + CD_US(50));
	s->bus = answer(c, 0);
}

// The next sector of a read, if the head has been past it
static void nextSector(struct Cd* c, int32_t now) {
	struct CdState* const s = &c->s;
	if (s->wanted >= s->ahead) {
		s->requestAt = CD_NEVER; // nextSector again when it has
		return;
	}
	// A Photo CD's sectors are of mode 2, which has eight more bytes ahead of the data
	const uint8_t* const raw = driveRaw(c, s->wanted);
	memcpy(s->sector, raw + (c->standard && synced(raw) && (raw[15] & 3) == 2 ? 24 : 16), CD_SECTOR);
	s->at = 0;
	s->bus = s->sector[0];
	ask(s, now + (c->standard ? CD_US(20) : NEXT_SECTOR));
	// The buffer has room again
	if (s->headAt == CD_NEVER && s->ahead - s->wanted < CD_AHEAD && s->ahead < c->disc.end) {
		s->headAt = now + SECTOR_FIFTHS / inFifths(c);
	}
}

// With ATN the program asks to send a message, which the drive takes before anything else
static void listen(struct CdState* s, int32_t now) {
	step(s, CD_NEVER, NONE);
	enter(s, CD_MESSAGE_OUT, now + CD_US(50));
}

// The System Card reads data at its own pace, and never asks whether the next byte is there: a faster processor has to
// find it sooner
static int32_t paced(const struct Cd* c, int32_t time) {
	return c->percent > 100 ? (int32_t) ((int64_t) time * 100 / c->percent) : time;
}

// The byte on the bus has been taken, and REQ and ACK are both low again
static void nextByte(struct Cd* c, int32_t now, bool quick) {
	struct CdState* const s = &c->s;
	s->requestAt = CD_NEVER;
	if (s->step == RELEASE) {
		return; // it's giving the command up
	}
	if (c->attention && s->phase != CD_FREE && s->phase != CD_MESSAGE_OUT) {
		listen(s, now);
		return;
	}
	switch (s->phase) {
	case CD_DATA_IN:
		s->at++;
		if (s->reading) {
			if (s->at < CD_SECTOR) {
				s->bus = s->sector[s->at];
				ask(s, now + paced(c, quick ? NEXT_BYTE - 12 : NEXT_BYTE / 2));
				return;
			}
			s->wanted++;
			if (--s->left > 0) {
				nextSector(c, now);
				return;
			}
		} else if (c->standard) {
			if (s->at < s->expected) {
				s->bus = answer(c, s->at);
				ask(s, now + NEXT_BYTE);
				return;
			}
		} else if (s->at < s->replyLength) {
			s->bus = s->reply[s->at];
			ask(s, now + NEXT_BYTE);
			return;
		}
		finish(s, now, GOOD, 0);
		break;
	case CD_COMMAND:
		ask(s, now + NEXT_COMMAND_BYTE);
		break;
	case CD_DATA_OUT:
		ask(s, now + NEXT_BYTE);
		break;
	case CD_STATUS:
		enter(s, CD_MESSAGE, now + CD_US(50));
		s->bus = 0;
		break;
	case CD_MESSAGE:
		freeBus(s);
		break;
	case CD_MESSAGE_OUT:
		if (s->out == 6 || s->out == 12) { // "abort", and "reset", which is taken for the same
			s->left = 0;
			freeBus(s);
		} else if (s->length) {
			finish(s, now, GOOD, 0);
		} else {
			enter(s, CD_COMMAND, now + CD_US(50));
		}
		break;
	default:
		break;
	}
}

static unsigned commandLength(uint8_t first) {
	switch (first >> 5) {
	case 0:
		return 6;
	case 5:
		return 12;
	default:
		return 10;
	}
}

// The drive has seen ACK: what the program sent is taken in, and REQ will fall
static void take(struct Cd* c, int32_t now) {
	struct CdState* const s = &c->s;
	s->taken = true;
	if (s->phase == CD_COMMAND) {
		if (s->length < sizeof s->command) {
			s->command[s->length++] = s->out;
		}
		if (s->command[0] == 0xFF) {
			freeBus(s);
		} else if (s->length >= commandLength(s->command[0])) {
			s->phase = CD_BUSY;
			step(s, now + THINKS, RUN);
		}
	} else if (s->phase == CD_DATA_OUT) {
		if (s->expected) {
			s->expected--;
		}
		if (!s->expected) {
			s->phase = CD_BUSY;
			step(s, now + CD_US(100), FINISH);
		}
	}
}

void driveAcknowledge(struct Cd* c, int32_t now, bool ack) {
	struct CdState* const s = &c->s;
	if (ack == s->acknowledge) {
		return;
	}
	s->acknowledge = ack;
	if (ack) {
		if (s->request && !s->taken) {
			take(c, now);
			if (s->request) {
				s->requestAt = now + REQUEST_FALLS;
			}
		}
	} else if (s->held) {
		ask(s, now + CD_US(1));
	} else if (s->taken && !s->request) {
		s->taken = false;
		nextByte(c, now, false);
	}
}

void driveAttention(struct Cd* c, int32_t now, bool on) {
	struct CdState* const s = &c->s;
	bool const was = c->attention;
	c->attention = on;
	// While a byte is on the bus it waits for that to be taken
	if (on && !was && !s->request && !s->taken && (s->phase == CD_BUSY || (s->phase == CD_DATA_IN && s->requestAt == CD_NEVER))) {
		listen(s, now);
	}
}

void driveTake(struct Cd* c, int32_t now) {
	struct CdState* const s = &c->s;
	take(c, now);
	s->request = s->taken = s->held = false;
	nextByte(c, now, true);
}

void driveSelect(struct Cd* c, int32_t now) {
	struct CdState* const s = &c->s;
	switch (s->phase) {
	case CD_FREE:
		if (s->step == NONE) {
			step(s, now + CD_US(100), SELECTED);
		}
		break;
	case CD_STATUS:
	case CD_MESSAGE:
		break;
	default:
		// The command is given up. What plays goes on.
		s->reading = s->audioWait = false;
		if (s->step < RELEASE || s->step > TURN) {
			step(s, now + CD_US(986), RELEASE);
		}
		break;
	}
}

// --- Commands ---

static uint8_t bcd(int n) {
	return (uint8_t) (n / 10 % 10 << 4 | n % 10);
}

static int fromBcd(uint8_t b) {
	return (b >> 4) * 10 + (b & 15);
}

static void msf(uint8_t* to, int32_t frames) {
	to[0] = bcd(frames / 75 / 60);
	to[1] = bcd(frames / 75 % 60);
	to[2] = bcd(frames % 75);
}

// The place a play or a search names; -1 for none
static int32_t place(const struct Cd* c) {
	const uint8_t* const b = c->s.command;
	switch (b[9] >> 6) {
	case 0:
		return b[3] << 16 | b[4] << 8 | b[5];
	case 1:
		return (fromBcd(b[2]) * 60 + fromBcd(b[3])) * 75 + fromBcd(b[4]) - 150;
	case 2: {
		int const track = fromBcd(b[2]);
		return track < c->disc.first ? -1 : track > c->disc.last ? c->disc.end : c->disc.tracks[track].lba;
	}
	default:
		return c->s.head;
	}
}

static void silence(struct CdState* s) {
	s->audio = CD_SILENT;
	s->partAt = CD_NEVER;
}

static void read(struct Cd* c, int32_t now, int32_t lba, int32_t count) {
	struct CdState* const s = &c->s;
	if (lba < 0 || lba > c->disc.end - count) {
		fail(c, now, BAD_ADDRESS);
		return;
	}
	if (!readable(c, lba)) {
		fail(c, now, NOT_DATA);
		return;
	}
	bool const played = s->audio != CD_SILENT;
	silence(s);
	s->reading = true;
	s->left = count;
	int32_t const sector = SECTOR_FIFTHS / inFifths(c);
	if (played || lba < s->start || lba > s->ahead || lba < s->ahead - CD_AHEAD) {
		int32_t const from = s->head;
		s->start = s->ahead = s->head = lba;
		s->headRest = 0;
		s->headAt = now + seekTime(c, from, lba) + sector;
	} else if (s->headAt == CD_NEVER) {
		s->headAt = now + sector;
	}
	s->wanted = lba;
	enter(s, CD_DATA_IN, CD_NEVER); // (the command's last ACK, if it's still there, isn't for the data)
	nextSector(c, now);
}

static void search(struct Cd* c, int32_t now) {
	struct CdState* const s = &c->s;
	int32_t const lba = place(c);
	if (lba < 0 || lba >= c->disc.end) {
		fail(c, now, BAD_ADDRESS);
		return;
	}
	if (dataSector(c, lba)) {
		fail(c, now, NOT_AUDIO);
		return;
	}
	s->playFrom = lba;
	s->playTo = c->disc.end;
	s->playAfter = s->command[1] & 1;
	silence(s);
	s->audio = CD_SEEKING;
	s->headAt = CD_NEVER;
	s->start = s->ahead = 0;
	int32_t const time = seekTime(c, s->head, lba);
	s->head = lba;
	step(s, now + time, SOUGHT);
}

static void play(struct Cd* c, int32_t now) {
	struct CdState* const s = &c->s;
	int32_t const to = place(c);
	int const mode = s->command[1] & 7;
	if (s->audio == CD_SILENT) {
		fail(c, now, NOT_PLAYING);
		return;
	}
	s->playTo = s->command[9] >> 6 == 3 || to < 0 || to > c->disc.end ? c->disc.end : to;
	s->playMode = mode & 4 ? s->playMode : (uint8_t) mode;
	if (s->audio == CD_PAUSED) {
		cdPlay(s, now, s->head);
	}
	if (s->playMode == 1 || s->playMode == 2) {
		s->audioWait = true;
		s->phase = CD_BUSY;
	} else {
		finish(s, now, GOOD, 0);
	}
}

static void contents(struct Cd* c, int32_t now) {
	struct CdState* const s = &c->s;
	const struct PceDisc* const d = &c->disc;
	memset(s->reply, 0, sizeof s->reply);
	switch (s->command[1]) {
	case 0:
		s->reply[0] = bcd(d->first);
		s->reply[1] = bcd(d->last);
		reply(s, now, 4);
		return;
	case 1:
		msf(s->reply, d->end + 150);
		reply(s, now, 4);
		return;
	case 2: {
		int const track = fromBcd(s->command[2]);
		if (track > d->last || (track && track < d->first)) {
			break;
		}
		int const n = track ? track : d->first;
		msf(s->reply, d->tracks[n].lba + 150);
		s->reply[3] = d->tracks[n].control;
		reply(s, now, 4);
		return;
	}
	default:
		break;
	}
	fail(c, now, BAD_PARAMETER);
}

static void where(struct Cd* c, int32_t now) {
	struct CdState* const s = &c->s;
	s->reply[0] = s->audio == CD_PLAYING ? 0 : s->audio == CD_PAUSED ? 2 : 3;
	s->reply[1] = s->q[0] >> 4;
	s->reply[2] = s->q[1];
	s->reply[3] = s->q[2];
	memcpy(s->reply + 4, s->q + 3, 3);
	memcpy(s->reply + 7, s->q + 7, 3);
	reply(s, now, 10);
}

// --- The PC-FX's commands ---

static int32_t big(const uint8_t* b, unsigned bytes) {
	uint32_t v = 0;
	while (bytes--) {
		v = v << 8 | *b++;
	}
	return (int32_t) v;
}

// Byte i of an address: minutes, seconds and frames, or the sector's number
static uint8_t addressByte(int32_t lba, bool time, unsigned i) {
	int32_t const frames = lba + 150;
	int32_t const v = time ? (frames / 4500) << 16 | (frames / 75 % 60) << 8 | frames % 75 : lba;
	return (uint8_t) ((uint32_t) v >> (24 - 8 * i));
}

static unsigned firstListed(const struct Cd* c) {
	return c->s.command[6] > c->disc.first ? c->s.command[6] : c->disc.first;
}

static unsigned contentsLength(const struct Cd* c) {
	unsigned const from = firstListed(c);
	return 4 + 8 * ((from <= c->disc.last ? c->disc.last - from + 1u : 0) + 1);
}

static uint8_t answer(struct Cd* c, unsigned at) {
	const struct CdState* const s = &c->s;
	const struct PceDisc* const d = &c->disc;
	bool const time = s->command[1] & 2;
	switch (s->command[0]) {
	case 0x03:
		return at == 0 ? 0x70 : at == 2 ? (!s->reply[0] ? 0 : s->reply[0] < BAD_COMMAND ? 2 : 5) : at == 7 ? 10 :
			at == 12 ? (s->reply[0] == NO_DISC ? 0x3A : s->reply[0]) : 0;
	case 0x12: {
		// As games that look for the console's own drive have it in their lists
		static const uint8_t kind[8] = { 5, 0x80, 2, 0, 31 };
		return at < 8 ? kind[at] : at < 32 ? (uint8_t) "NEC     CD-ROM DRIVE:FX "[at - 8] : ' ';
	}
	case 0x1A: // how it reads: eight bytes about the sectors follow the first four, and they're of 2048 bytes
		return at == 0 ? 11 : at == 3 || at == 10 ? 8 : 0;
	case 0x42: {
		// Where the head is, from subchannel Q
		bool const playing = s->audio == CD_PLAYING;
		switch (at) {
		case 1: return playing ? 0x11 : s->audio == CD_PAUSED ? 0x12 : 0x15;
		case 3: return 12;
		case 4: return 1;
		case 5: return (uint8_t) (s->q[0] << 4 | s->q[0] >> 4);
		case 6: return (uint8_t) fromBcd(s->q[1]);
		case 7: return (uint8_t) fromBcd(s->q[2]);
		default: break;
		}
		if (at >= 8 && at < 16) {
			const uint8_t* const q = s->q + (at < 12 ? 7 : 3);
			int32_t const frames = (fromBcd(q[0]) * 60 + fromBcd(q[1])) * 75 + fromBcd(q[2]);
			return time ? addressByte(frames - 150, true, at & 3) : addressByte(at < 12 ? frames - 150 : frames, false, at & 3);
		}
		return 0;
	}
	case 0x44: // a sector's own header: its mode, and where it is
		return at == 0 ? driveRaw(c, big(s->command + 2, 4))[15] & 3 : at < 4 ? 0 : addressByte(big(s->command + 2, 4), time, at - 4);
	case 0x43: {
		unsigned const length = contentsLength(c) - 2;
		if (at < 4) {
			return at == 0 ? (uint8_t) (length >> 8) : at == 1 ? (uint8_t) length : at == 2 ? d->first : d->last;
		}
		unsigned const n = firstListed(c) + (at - 4) / 8, i = (at - 4) % 8;
		bool const end = n > d->last;
		if (i >= 4) {
			return addressByte(end ? d->end : d->tracks[n].lba, time, i - 4);
		}
		return i == 1 ? 0x10 | (end ? d->tracks[d->last].control : d->tracks[n].control) : i == 2 ? (end ? 0xAA : (uint8_t) n) : 0;
	}
	default:
		// The PC Engine's commands. (Of DE 03's 22 bytes, 15 to 17 are where the last session starts: 0 when there's
		// only one.)
		return at < sizeof s->reply ? s->reply[at] : 0;
	}
}

static void playFrom(struct Cd* c, int32_t now, int32_t from, int32_t to) {
	struct CdState* const s = &c->s;
	if (from < 0 || from >= c->disc.end) {
		fail(c, now, BAD_ADDRESS);
		return;
	}
	if (dataSector(c, from)) {
		fail(c, now, NOT_AUDIO);
		return;
	}
	s->playFrom = from;
	s->playTo = to > c->disc.end ? c->disc.end : to;
	s->playMode = 3;
	s->playAfter = true;
	silence(s);
	s->audio = CD_SEEKING;
	s->headAt = CD_NEVER;
	s->start = s->ahead = 0;
	int32_t const time = seekTime(c, s->head, from);
	s->head = from;
	step(s, now + time, SOUGHT);
}

static int32_t fromTime(const uint8_t* b) {
	return (b[0] * 60 + b[1]) * 75 + b[2] - 150;
}

// False if it's none of these
static bool runStandard(struct Cd* c, int32_t now) {
	struct CdState* const s = &c->s;
	const uint8_t* const b = s->command;
	switch (b[0]) {
	case 0x12:
		replyLong(c, now, 36, b[4]);
		return true;
	case 0x01: // back to the start: a game stops for good if it's refused
	case 0x1B: // start or stop
	case 0x1E: // keep the tray shut
	case 0x2B: // seek
		finish(s, now, GOOD, 0);
		return true;
	case 0x1A: // (what's written back with 15 changes nothing: each sector tells its own mode)
		replyLong(c, now, 12, b[4]);
		return true;
	case 0x25:
		fail(c, now, BAD_COMMAND);
		return true;
	case 0xDE:
		if (b[1] != 3 || b[2] != 0xB0) {
			return false;
		}
		memset(s->reply, 0, sizeof s->reply);
		replyLong(c, now, 22, 22);
		return true;
	case 0xDB: // games that find the console's own drive send this until it succeeds. What it does isn't known.
	case 0xDC:
		finish(s, now, GOOD, 0);
		return true;
	case 0x28:
		if (!big(b + 7, 2)) {
			finish(s, now, GOOD, 0);
			return true;
		}
		read(c, now, big(b + 2, 4), big(b + 7, 2));
		return true;
	case 0xA8: { // the same, with room for more sectors
		int32_t const many = big(b + 6, 4);
		if (many < 0 || many > c->disc.end) {
			fail(c, now, BAD_ADDRESS);
		} else if (!many) {
			finish(s, now, GOOD, 0);
		} else {
			read(c, now, big(b + 2, 4), many);
		}
		return true;
	}
	case 0x42:
		replyLong(c, now, b[2] & 0x40 ? 16 : 4, (unsigned) big(b + 7, 2));
		return true;
	case 0x43:
		if (b[6] > c->disc.last && b[6] != 0xAA) {
			fail(c, now, BAD_PARAMETER);
			return true;
		}
		replyLong(c, now, contentsLength(c), (unsigned) big(b + 7, 2));
		return true;
	case 0x44: {
		int32_t const lba = big(b + 2, 4);
		if (lba < 0 || lba >= c->disc.end) {
			fail(c, now, BAD_ADDRESS);
		} else if (!readable(c, lba)) {
			fail(c, now, NOT_DATA);
		} else {
			replyLong(c, now, 8, (unsigned) big(b + 7, 2));
		}
		return true;
	}
	case 0x45:
		playFrom(c, now, big(b + 2, 4), big(b + 2, 4) + big(b + 7, 2));
		return true;
	case 0x47:
		playFrom(c, now, fromTime(b + 3), fromTime(b + 6));
		return true;
	case 0x4B:
		if (s->audio != CD_PLAYING && s->audio != CD_PAUSED) {
			fail(c, now, NOT_PLAYING);
			return true;
		}
		if (b[8] & 1 && s->audio == CD_PAUSED) {
			cdPlay(s, now, s->head);
		} else if (!(b[8] & 1)) {
			s->audio = CD_PAUSED;
			s->partAt = CD_NEVER;
		}
		finish(s, now, GOOD, 0);
		return true;
	default:
		return false;
	}
}

static void run(struct Cd* c, int32_t now) {
	struct CdState* const s = &c->s;
	uint8_t const what = s->command[0];
	if (c->log) {
		c->log(s, false);
	}
	if (what == 0x03 && c->standard) {
		s->reply[0] = s->sense;
		s->sense = 0;
		replyLong(c, now, 18, s->command[4]);
		return;
	}
	if (what == 0x03) {
		memset(s->reply, 0, sizeof s->reply);
		s->reply[0] = 0x70;
		s->reply[7] = 2;
		s->reply[9] = s->sense;
		s->sense = 0;
		reply(s, now, s->command[4] && s->command[4] < 10 ? s->command[4] : s->command[4] ? 10 : 4);
		return;
	}
	if (c->noDisc) {
		fail(c, now, NO_DISC);
		return;
	}
	if (s->motor == CD_STOPPED) {
		s->motor = CD_STARTING;
		s->motorAt = now + SPIN_UP / (c->quick ? 4 : 1);
	}
	if (s->motor == CD_STARTING && now < s->motorAt) {
		if (what == 0) {
			fail(c, now, NOT_READY);
		} else {
			// Anything else waits until the disc is up to speed
			step(s, s->motorAt, RUN);
		}
		return;
	}
	s->motor = CD_READY;
	s->motorAt = CD_NEVER;
	if (c->standard && runStandard(c, now)) {
		return;
	}
	switch (what) {
	case 0x00:
		finish(s, now, GOOD, 0);
		break;
	case 0x08:
		read(c, now, (s->command[1] & 0x1F) << 16 | s->command[2] << 8 | s->command[3], s->command[4] ? s->command[4] : 256);
		break;
	case 0x15:
		s->expected = s->command[4];
		if (s->expected) {
			enter(s, CD_DATA_OUT, now + CD_US(50));
		} else {
			finish(s, now, GOOD, 0);
		}
		break;
	case 0xD8:
		search(c, now);
		break;
	case 0xD9:
		play(c, now);
		break;
	case 0xDA:
		if (s->audio == CD_SILENT) {
			fail(c, now, NOT_PLAYING);
			break;
		}
		s->audio = CD_PAUSED;
		s->partAt = CD_NEVER;
		finish(s, now, GOOD, 0);
		break;
	case 0xDD:
		where(c, now);
		break;
	case 0xDE:
		contents(c, now);
		break;
	default:
		fail(c, now, BAD_COMMAND);
		break;
	}
}

void driveMusicEnd(struct Cd* c, int32_t now) {
	struct CdState* const s = &c->s;
	if (s->playMode == 1 && s->playFrom < s->playTo) {
		int32_t const time = seekTime(c, s->head, s->playFrom);
		s->head = s->playFrom;
		s->part = 0;
		s->partAt = now + time;
		return;
	}
	silence(s);
	if (s->audioWait) {
		finish(s, now, GOOD, 0);
	}
}

// --- Time ---

int32_t driveNext(const struct CdState* s) {
	int32_t next = s->requestAt < s->stepAt ? s->requestAt : s->stepAt;
	return s->headAt < next ? s->headAt : next;
}

int32_t driveBurst(const struct Cd* c, uint32_t bytes) {
	const struct CdState* const s = &c->s;
	if (s->phase != CD_DATA_IN || !s->reading || s->requestAt == CD_NEVER || s->request || s->taken || s->held || s->acknowledge || c->attention) {
		return driveNext(s);
	}
	uint32_t const left = CD_SECTOR - s->at;
	int32_t const last = s->requestAt + (int32_t) ((bytes < left ? bytes : left) - 1) * paced(c, NEXT_BYTE - 12);
	int32_t const next = last < s->stepAt ? last : s->stepAt;
	return s->headAt < next ? s->headAt : next;
}

static void doStep(struct Cd* c, int32_t now) {
	struct CdState* const s = &c->s;
	enum Step const what = (enum Step) s->step;
	step(s, CD_NEVER, NONE);
	switch (what) {
	case RELEASE:
		s->phase = CD_FREE;
		s->request = s->taken = s->held = false;
		s->requestAt = CD_NEVER;
		s->reading = s->audioWait = false;
		step(s, now + CD_US(17.6), SEIZE);
		break;
	case SELECTED:
	case SEIZE:
		s->phase = CD_BUSY;
		step(s, now + CD_US(53.8), TURN);
		break;
	case TURN:
		s->length = 0;
		enter(s, CD_COMMAND, now + CD_US(15.5));
		break;
	case RUN:
		run(c, now);
		break;
	case SOUGHT:
		s->audio = CD_PAUSED;
		cdTakeQ(s, driveRaw(c, s->head));
		if (s->playAfter) {
			cdPlay(s, now, s->head);
		}
		finish(s, now, GOOD, 0);
		break;
	case FINISH:
		finish(s, now, GOOD, 0);
		break;
	default:
		break;
	}
}

void driveEvent(struct Cd* c, int32_t now) {
	struct CdState* const s = &c->s;
	if (s->stepAt == now) {
		doStep(c, now);
	}
	if (s->requestAt == now) {
		s->requestAt = CD_NEVER;
		if (!s->taken && !s->request && s->acknowledge) {
			// A program that looks only once a frame has to see REQ low before it lets ACK go
			s->held = true;
		} else if (s->taken) {
			s->request = false;
			if (!s->acknowledge) {
				s->taken = false;
				nextByte(c, now, false);
			}
		} else {
			s->request = true;
		}
	}
	if (s->headAt == now) {
		// One more sector is in the buffer
		bool const waited = s->reading && s->wanted == s->ahead;
		s->ahead++;
		s->head = s->ahead;
		int32_t const parts = inFifths(c);
		int32_t const whole = SECTOR_FIFTHS + s->headRest;
		s->headRest = (uint8_t) (whole % parts);
		s->headAt = now + whole / parts;
		int32_t const from = s->reading ? s->wanted : s->wanted > s->start ? s->wanted : s->start;
		if (s->ahead - from >= CD_AHEAD || s->ahead >= c->disc.end || !(dataAt(c, s->ahead) || readable(c, s->ahead))) {
			s->headAt = CD_NEVER;
		}
		if (waited) {
			nextSector(c, now);
		}
	}
}

void driveEject(struct Cd* c, int32_t now) {
	struct CdState* const s = &c->s;
	bool const busy = s->phase == CD_DATA_IN || s->phase == CD_BUSY;
	s->motor = CD_STOPPED;
	s->motorAt = s->headAt = CD_NEVER;
	s->start = s->ahead = s->head = 0;
	silence(s);
	if (busy && s->step != TURN) {
		fail(c, now, NO_DISC);
	}
}

// --- States ---

static void inRange(int32_t* v, int32_t low, int32_t high) {
	*v = *v < low || *v > high ? low : *v;
}

void driveLoaded(struct Cd* c) {
	struct CdState* const s = &c->s;
	int32_t const end = c->disc.end;
	s->phase = s->phase > (c->standard ? CD_MESSAGE_OUT : CD_MESSAGE) ? CD_FREE : s->phase;
	s->step = s->step > FINISH ? NONE : s->step;
	s->motor = s->motor > CD_READY ? CD_STOPPED : s->motor;
	s->audio = s->audio > CD_SEEKING ? CD_SILENT : s->audio;
	s->length = s->length > sizeof s->command ? 0 : s->length;
	s->replyLength = s->replyLength > sizeof s->reply ? 0 : s->replyLength;
	if (s->phase == CD_DATA_IN) {
		if (s->reading) {
			s->at = s->at < CD_SECTOR ? s->at : 0;
		} else if (!c->standard) { // (the PC-FX's answers are made as they're sent)
			s->at = s->at < sizeof s->reply ? s->at : 0;
		}
	}
	inRange(&s->head, 0, end);
	inRange(&s->start, 0, end);
	inRange(&s->ahead, 0, end);
	inRange(&s->wanted, 0, end);
	inRange(&s->left, 0, c->standard ? end : 256);
	inRange(&s->playFrom, 0, end);
	inRange(&s->playTo, 0, end);
	s->playMode &= 3;
	s->headRest = s->headRest < inFifths(c) ? s->headRest : 0;
}
