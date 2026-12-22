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
#define THINKS CD_US(300)        // before it answers a command
#define SECTOR_FIFTHS 1431818    // five sectors' time: 75 a second
#define SPIN_UP CD_MS(1800)

static void step(struct CdState* s, int32_t at, enum Step what) {
	s->stepAt = at;
	s->step = (uint8_t) what;
}

static void freeBus(struct CdState* s) {
	s->phase = CD_FREE;
	s->request = s->taken = false;
	s->requestAt = CD_NEVER;
	s->reading = s->audioWait = false;
	step(s, CD_NEVER, NONE);
}

void driveReset(struct Cd* c) {
	struct CdState* const s = &c->s;
	freeBus(s);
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
		time = away * (SECTOR_FIFTHS / 5); // it's coming by
	} else {
		int32_t const across = radius(to) - radius(from);
		int32_t const um = across < 0 ? -across : across;
		time = um < 100 ? CD_MS(100) : CD_MS(230) + um * 1783;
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

// --- The bus ---

static void ask(struct CdState* s, int32_t at) {
	s->requestAt = at;
	s->taken = false;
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
}

// The next sector of a read, if the head has been past it
static void nextSector(struct Cd* c, int32_t now) {
	struct CdState* const s = &c->s;
	if (s->wanted >= s->ahead) {
		s->requestAt = CD_NEVER; // nextSector again when it has
		return;
	}
	memcpy(s->sector, driveRaw(c, s->wanted) + 16, CD_SECTOR);
	s->at = 0;
	s->bus = s->sector[0];
	ask(s, now + CD_US(20));
	// The buffer has room again
	if (s->headAt == CD_NEVER && s->ahead - s->wanted < CD_AHEAD && s->ahead < c->disc.end) {
		s->headAt = now + SECTOR_FIFTHS / (c->quick ? 20 : 5);
	}
}

// The byte on the bus has been taken, and REQ and ACK are both low again
static void nextByte(struct Cd* c, int32_t now, bool quick) {
	struct CdState* const s = &c->s;
	s->requestAt = CD_NEVER;
	if (s->step == RELEASE) {
		return; // it's giving the command up
	}
	switch (s->phase) {
	case CD_DATA_IN:
		s->at++;
		if (s->reading) {
			if (s->at < CD_SECTOR) {
				s->bus = s->sector[s->at];
				ask(s, now + (quick ? NEXT_BYTE - 12 : NEXT_BYTE / 2));
				return;
			}
			s->wanted++;
			if (--s->left > 0) {
				nextSector(c, now);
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
	} else if (s->taken && !s->request) {
		s->taken = false;
		nextByte(c, now, false);
	}
}

void driveTake(struct Cd* c, int32_t now) {
	struct CdState* const s = &c->s;
	take(c, now);
	s->request = s->taken = false;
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

static void read(struct Cd* c, int32_t now) {
	struct CdState* const s = &c->s;
	int32_t const lba = (s->command[1] & 0x1F) << 16 | s->command[2] << 8 | s->command[3];
	int32_t const count = s->command[4] ? s->command[4] : 256;
	if (lba + count > c->disc.end) {
		fail(c, now, BAD_ADDRESS);
		return;
	}
	if (!dataSector(c, lba)) {
		fail(c, now, NOT_DATA);
		return;
	}
	bool const played = s->audio != CD_SILENT;
	silence(s);
	s->reading = true;
	s->left = count;
	int32_t const sector = SECTOR_FIFTHS / (c->quick ? 20 : 5);
	if (played || lba < s->start || lba > s->ahead || lba < s->ahead - CD_AHEAD) {
		int32_t const from = s->head;
		s->start = s->ahead = s->head = lba;
		s->headRest = 0;
		s->headAt = now + seekTime(c, from, lba) + sector;
	} else if (s->headAt == CD_NEVER) {
		s->headAt = now + sector;
	}
	s->wanted = lba;
	s->phase = CD_DATA_IN;
	s->request = false;
	s->at = 0;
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

static void run(struct Cd* c, int32_t now) {
	struct CdState* const s = &c->s;
	uint8_t const what = s->command[0];
	if (c->log) {
		c->log(s, false);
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
	switch (what) {
	case 0x00:
		finish(s, now, GOOD, 0);
		break;
	case 0x08:
		read(c, now);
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

static void doStep(struct Cd* c, int32_t now) {
	struct CdState* const s = &c->s;
	enum Step const what = (enum Step) s->step;
	step(s, CD_NEVER, NONE);
	switch (what) {
	case RELEASE:
		s->phase = CD_FREE;
		s->request = s->taken = false;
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
		if (s->taken) {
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
		int32_t const parts = c->quick ? 20 : 5;
		int32_t const whole = SECTOR_FIFTHS + s->headRest;
		s->headRest = (uint8_t) (whole % parts);
		s->headAt = now + whole / parts;
		int32_t const from = s->reading ? s->wanted : s->wanted > s->start ? s->wanted : s->start;
		if (s->ahead - from >= CD_AHEAD || s->ahead >= c->disc.end || !dataAt(c, s->ahead)) {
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
	s->phase = s->phase > CD_MESSAGE ? CD_FREE : s->phase;
	s->step = s->step > FINISH ? NONE : s->step;
	s->motor = s->motor > CD_READY ? CD_STOPPED : s->motor;
	s->audio = s->audio > CD_SEEKING ? CD_SILENT : s->audio;
	s->length = s->length > sizeof s->command ? 0 : s->length;
	s->replyLength = s->replyLength > sizeof s->reply ? 0 : s->replyLength;
	if (s->phase == CD_DATA_IN) {
		if (s->reading) {
			s->at = s->at < CD_SECTOR ? s->at : 0;
		} else {
			s->at = s->at < sizeof s->reply ? s->at : 0;
		}
	}
	inRange(&s->head, 0, end);
	inRange(&s->start, 0, end);
	inRange(&s->ahead, 0, end);
	inRange(&s->wanted, 0, end);
	inRange(&s->left, 0, 256);
	inRange(&s->playFrom, 0, end);
	inRange(&s->playTo, 0, end);
	s->playMode &= 3;
	s->headRest = s->headRest < 20 ? s->headRest : 0;
}
