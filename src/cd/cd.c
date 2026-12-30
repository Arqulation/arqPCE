/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The interface unit between the console and its disc drive: the SCSI bus's registers, voice samples in
// memory of their own with the chip that plays them, the disc's music, the fader, and the interrupts.

#include "cd/cd.h"
#include "pce.h"

#include <string.h>

// Flags and the interrupts they may ask for ($1802 and $1803)
enum { HALF = 0x04, END = 0x08, SUBCODE = 0x10, MESSAGE = 0x20, DATA = 0x40, ACKNOWLEDGE = 0x80 };
// $180D
enum { WR_CLOCK = 1, SET_WR = 2, RD_CLOCK = 4, SET_RD = 8, SET_LENGTH = 0x10, PLAY = 0x20, AUTO = 0x40, CLEAR = 0x80 };

#define READ_TIME 72  // before another byte of the voice memory is there
#define WRITE_TIME 60 // and before it can take another
#define DMA_TIME 66
#define NIBBLE_256THS 171818 // 1/32000 of a second
#define PART_TWENTIETHS 1431818 // a quarter of a sector: 147 samples
#define PART_SAMPLES 147

// How loud the disc and the voice are at most, where the six channels together reach 31620
#define VOICE_LEVEL 20000

static uint8_t flags(const struct CdState* s) {
	uint8_t f = 0;
	if (s->request) {
		f |= s->phase == CD_DATA_IN ? DATA : s->phase == CD_STATUS || s->phase == CD_MESSAGE ? MESSAGE : 0;
	}
	return f | (s->subcode ? SUBCODE : 0) | (s->end ? END : 0) | (s->half ? HALF : 0);
}

bool cdIrq(const struct Pce* p) {
	return p->cd && (flags(&p->cd->s) & p->cd->s.mask & 0x7C);
}

// --- Volume ---

static int32_t fadeTime(const struct CdState* s) {
	return s->fade & 4 ? CD_MS(2500) : CD_MS(6000);
}

// How much of the disc's sound, or the voice's, is left: 0 to 256
static int32_t loudness(struct CdState* s, int32_t now, bool voice) {
	if (!(s->fade & 8) || !(s->fade & 2) == voice) {
		return 256;
	}
	int32_t const gone = now - s->fadeAt;
	if (gone > 0) {
		// Whole steps only, and the time they took: a voice sample alone is less than one
		int64_t const steps = (int64_t) gone * 65536 / fadeTime(s);
		int64_t const f = s->faded + steps;
		s->faded = f > 65536 ? 65536 : (int32_t) f;
		s->fadeAt += (int32_t) (steps * fadeTime(s) / 65536);
	}
	return (65536 - s->faded) >> 8;
}

// --- Voice samples ---

// The length counter goes down for a byte read, and up for one written, once the memory has done it
static void readCounted(struct CdState* s) {
	s->readCounts = false;
	if (s->control & SET_LENGTH) {
		return;
	}
	if (s->remaining) {
		s->remaining--;
		s->half = s->remaining < 0x8000;
	} else {
		s->end = true;
		s->half = false;
	}
}

static void writeCounted(struct CdState* s) {
	s->writeCounts = false;
	s->half = s->remaining < 0x8000;
	if (!(s->control & SET_LENGTH) && s->remaining < 0x1FFFF) {
		s->remaining++;
	}
}

static void countRun(struct CdState* s, int32_t now) {
	if (s->readCounts && s->readDone <= now) {
		readCounted(s);
	}
	if (s->writeCounts && s->writeDone <= now) {
		writeCounted(s);
	}
}

static void setPointers(struct CdState* s) {
	uint16_t const latch = (uint16_t) (s->latchHigh << 8 | s->latchLow);
	if (s->control & SET_LENGTH) {
		s->remaining = latch;
		s->end = false;
	}
}

static uint8_t voiceRead(struct CdState* s, int32_t now) {
	if (s->readCounts) {
		readCounted(s); // the program didn't wait
	}
	uint8_t const v = s->readBuffer;
	s->readBuffer = s->adpcm[s->readAt];
	s->readAt = s->control & SET_RD ? (uint16_t) (s->latchHigh << 8 | s->latchLow) : (uint16_t) (s->readAt + 1);
	s->readDone = now + READ_TIME;
	s->readCounts = true;
	return v;
}

static void voiceStore(struct CdState* s, uint8_t value) {
	s->adpcm[s->writeAt] = value;
	s->writeAt = s->control & SET_WR ? (uint16_t) (s->latchHigh << 8 | s->latchLow) : (uint16_t) (s->writeAt + 1);
}

static void voiceClear(struct CdState* s) {
	s->readAt = s->writeAt = 0;
	s->remaining = 0;
	s->end = s->half = false;
	s->readCounts = s->writeCounts = false;
	s->second = false;
	msm5205Reset(&s->voice);
}

static bool voiceMayPlay(const struct CdState* s) {
	return (s->control & PLAY) && !(s->control & CLEAR) && !(s->end && (s->control & AUTO));
}

static int32_t nibbleTime(struct CdState* s) {
	int32_t const time = (16 - s->rate) * NIBBLE_256THS + s->voiceRest;
	s->voiceRest = time & 0xFF;
	return time >> 8;
}

static void voiceLevel(struct Pce* p, int32_t at, int level) {
	struct Cd* const c = p->cd;
	struct CdState* const s = &c->s;
	int32_t const loud = (int32_t) ((int64_t) level * VOICE_LEVEL * loudness(s, at, true) * c->voiceVolume / (2048 * 25600));
	if (loud != s->voiceLevel) {
		mixerAdd(&p->s.mixer, (uint32_t) (at + p->s.soundOffset) / 6, loud - s->voiceLevel, loud - s->voiceLevel);
		s->voiceLevel = loud;
	}
}

static void voiceRun(struct Pce* p, int32_t now) {
	struct CdState* const s = &p->cd->s;
	if (!s->playing && !(s->control & PLAY) && !s->voiceLevel) {
		// Only the clock runs on
		if (s->voiceAt <= now) {
			int64_t const time = (16 - s->rate) * NIBBLE_256THS;
			int64_t const past = ((int64_t) (now - s->voiceAt) * 256) / time + 1;
			int64_t const on = past * time + s->voiceRest;
			s->voiceRest = on & 0xFF;
			s->voiceAt += (int32_t) (on >> 8);
		}
		return;
	}
	while (s->voiceAt <= now) {
		int32_t const at = s->voiceAt;
		s->voiceAt += nibbleTime(s);
		s->playing = voiceMayPlay(s);
		if (!s->playing) {
			s->second = false;
			msm5205Reset(&s->voice);
			voiceLevel(p, at, 0);
			continue;
		}
		unsigned nibble;
		if (!s->second) {
			s->playByte = s->adpcm[s->readAt++];
			nibble = s->playByte >> 4;
		} else {
			nibble = s->playByte & 15;
			if (!(s->control & SET_LENGTH)) {
				if (s->remaining) {
					s->remaining--;
				}
				if (!s->remaining) {
					s->half = !s->end; // unless it was over already
					s->end = true;
				} else {
					s->half = s->remaining < 0x8000;
				}
			}
		}
		s->second = !s->second;
		voiceLevel(p, at, msm5205Next(&s->voice, nibble));
	}
}

// When the voice will next set or clear a flag that asks for an interrupt
static int32_t voiceNext(const struct CdState* s) {
	if (!(s->mask & (END | HALF)) || !(s->playing || voiceMayPlay(s))) {
		return CD_NEVER;
	}
	uint32_t const n = s->remaining;
	int64_t bytes = CD_NEVER;
	if ((s->mask & HALF) && !s->half) {
		bytes = n >= 0x8000 ? n - 0x7FFF : 1;
	}
	if ((s->mask & END) && !s->end) {
		bytes = n < bytes ? (n ? n : 1) : bytes;
	}
	if (bytes == CD_NEVER) {
		return CD_NEVER;
	}
	int64_t const at = s->voiceAt + ((bytes * 2 - (s->second ? 1 : 0) - 1) * (16 - s->rate) * NIBBLE_256THS + s->voiceRest) / 256;
	return at < CD_NEVER ? (int32_t) at : CD_NEVER;
}

// --- From the disc straight to the voice memory ---

static void dmaRun(struct Cd* c, int32_t now) {
	struct CdState* const s = &c->s;
	while (s->dma && s->phase == CD_DATA_IN && s->request && !s->taken && now >= s->dmaAt) {
		int32_t const at = s->dmaAt;
		voiceStore(s, s->bus);
		writeCounted(s);
		driveTake(c, at);
		if (s->phase != CD_DATA_IN) {
			s->dma &= 2;
			break;
		}
		// Within a sector the bytes follow each other and nothing else can happen
		if (s->requestAt != CD_NEVER && s->reading && s->at && s->requestAt <= at + DMA_TIME) {
			s->request = true;
			s->requestAt = CD_NEVER;
			s->dmaAt = at + DMA_TIME;
		}
	}
}

static int32_t dmaNext(const struct CdState* s) {
	if (!s->dma || s->phase != CD_DATA_IN || !s->request || s->taken) {
		return CD_NEVER;
	}
	int32_t const bytes = s->reading ? CD_SECTOR - s->at : 1;
	int32_t at = s->dmaAt + (bytes - 1) * DMA_TIME;
	if ((s->mask & HALF) && s->half) {
		int32_t const on = s->dmaAt + (int32_t) (s->remaining < 0x8000 ? 0x8000 - s->remaining : 0) * DMA_TIME;
		at = on < at ? on : at;
	}
	return at;
}

// --- Music ---

void cdPlay(struct CdState* s, int32_t now, int32_t lba) {
	s->audio = CD_PLAYING;
	s->head = lba;
	s->headAt = CD_NEVER;
	s->part = 0;
	s->partRest = 0;
	s->partAt = now;
	s->subcodeAt = now;
	s->subcodeIndex = 97;
}

// Subchannel Q of the sector: bit 6 of its bytes
void cdTakeQ(struct CdState* s, const uint8_t* raw) {
	uint8_t q[12];
	for (unsigned i = 0; i < 12; i++) {
		unsigned byte = 0;
		for (unsigned b = 0; b < 8; b++) {
			byte = byte << 1 | (raw[2352 + 8 * i + b] >> 6 & 1);
		}
		q[i] = (uint8_t) byte;
	}
	// Only the kind that says where it is
	if ((q[0] & 15) == 1) {
		memcpy(s->q, q, sizeof q);
	}
}

static int16_t sampleAt(const uint8_t* raw, unsigned n) {
	return (int16_t) (raw[2 * n] | raw[2 * n + 1] << 8);
}

void cdPlayPart(struct Cd* c, struct Mixer* m, int32_t soundOffset, int32_t loudLeft, int32_t loudRight) {
	struct CdState* const s = &c->s;
	int32_t const at = s->partAt;
	if (s->part == 4) {
		s->part = 0;
		s->head++;
	}
	if (s->part == 0) {
		if (s->head >= s->playTo || s->head >= c->disc.end) {
			driveMusicEnd(c, at);
			return;
		}
		cdTakeQ(s, driveRaw(c, s->head));
		if (s->q[0] & 0x40) {
			driveMusicEnd(c, at); // data isn't played
			return;
		}
	}
	const uint8_t* const raw = driveRaw(c, s->head);
	if ((loudLeft | loudRight) && s->playMode) {
		// 512ths of a sample
		uint64_t const start = (uint64_t) (at + soundOffset) * MIXER_FINE;
		unsigned const first = s->part * PART_SAMPLES;
		for (unsigned i = 0; i < PART_SAMPLES; i++) {
			int32_t const left = sampleAt(raw, 2 * (first + i)) * loudLeft / 32768;
			int32_t const right = sampleAt(raw, 2 * (first + i) + 1) * loudRight / 32768;
			if (left | right) {
				uint64_t const time = start + (uint64_t) i * PART_TWENTIETHS * MIXER_FINE / (20 * PART_SAMPLES);
				mixerPlay(m, (uint32_t) (time / PCE_SAMPLE), left, right);
			}
		}
	}
	s->part++;
	int32_t const whole = PART_TWENTIETHS + s->partRest;
	s->partRest = whole % 20;
	s->partAt = at + whole / 20;
}

static void playPart(struct Pce* p) {
	struct Cd* const c = p->cd;
	int32_t const loud = (int32_t) ((int64_t) CD_MUSIC_LEVEL * 2 * loudness(&c->s, c->s.partAt, false) * c->musicVolume / 25600);
	cdPlayPart(c, &p->s.mixer, p->s.soundOffset, loud, loud);
}

// The subchannels come a byte at a time, 98 a sector
static void subcodeRun(struct CdState* s, int32_t now) {
	while (s->audio == CD_PLAYING && s->subcodeAt <= now) {
		s->subcode = true;
		s->subcodeIndex = s->subcodeIndex >= 97 ? 0 : s->subcodeIndex + 1;
		s->subcodeAt += PART_TWENTIETHS / 5 / 98;
	}
}

// Where in the disc's sound the drive is: the sample it plays
static int16_t musicSample(struct Cd* c, int32_t now, bool right) {
	struct CdState* const s = &c->s;
	if (s->audio != CD_PLAYING || !s->part || !s->playMode) {
		return 0;
	}
	int32_t const into = now - (s->partAt - PART_TWENTIETHS / 20);
	int32_t const n = into < 0 ? 0 : (int32_t) ((int64_t) into * 20 * PART_SAMPLES / PART_TWENTIETHS);
	unsigned const at = (s->part - 1u) * PART_SAMPLES + (unsigned) (n < PART_SAMPLES ? n : PART_SAMPLES - 1);
	return (int16_t) (sampleAt(driveRaw(c, s->head), 2 * at + right) * loudness(s, now, false) / 256);
}

// --- Time ---

static void setNext(struct Cd* c) {
	struct CdState* const s = &c->s;
	int32_t next = driveNext(s);
	next = s->partAt < next ? s->partAt : next;
	int32_t const dma = dmaNext(s), voice = voiceNext(s);
	next = dma < next ? dma : next;
	next = voice < next ? voice : next;
	if ((s->mask & SUBCODE) && s->audio == CD_PLAYING && !s->subcode && s->subcodeAt < next) {
		next = s->subcodeAt;
	}
	next = s->readCounts && s->readDone < next ? s->readDone : next;
	next = s->writeCounts && s->writeDone < next ? s->writeDone : next;
	c->next = next;
}

void cdRun(struct Pce* p, int32_t now) {
	struct Cd* const c = p->cd;
	struct CdState* const s = &c->s;
	for (;;) {
		int32_t at = driveNext(s);
		at = s->partAt < at ? s->partAt : at;
		int32_t const upTo = at < now ? at : now;
		countRun(s, upTo);
		dmaRun(c, upTo);
		if (driveNext(s) < at) {
			continue; // it put something new before that
		}
		voiceRun(p, upTo);
		subcodeRun(s, upTo);
		if (at > now) {
			break;
		}
		bool const asked = s->request;
		if (driveNext(s) == at) {
			driveEvent(c, at);
		}
		if (s->partAt == at) {
			playPart(p);
		}
		if (s->request && !asked) {
			s->dmaAt = at;
		}
	}
	s->now = now;
	setNext(c);
}

void cdRebase(struct Pce* p, int32_t by) {
	struct CdState* const s = &p->cd->s;
	int32_t* const times[] = {
		&s->requestAt, &s->stepAt, &s->motorAt, &s->headAt, &s->partAt, &s->subcodeAt, &s->readDone, &s->writeDone,
		&s->voiceAt, &s->dmaAt, &s->fadeAt,
	};
	for (unsigned i = 0; i < sizeof times / sizeof *times; i++) {
		if (*times[i] != CD_NEVER) {
			*times[i] = *times[i] < -(1 << 28) + by ? -(1 << 28) : *times[i] - by;
		}
	}
	s->now -= by;
	p->cd->next -= p->cd->next == CD_NEVER ? 0 : by;
}

// --- The registers ---

uint8_t cdRead(struct Pce* p, int32_t now, unsigned address) {
	static const uint8_t lines[] = {
		[CD_FREE] = 0, [CD_COMMAND] = 0x90, [CD_BUSY] = 0x80, [CD_DATA_OUT] = 0x80, [CD_DATA_IN] = 0x88,
		[CD_STATUS] = 0x98, [CD_MESSAGE] = 0xB8,
	};
	struct Cd* const c = p->cd;
	struct CdState* const s = &c->s;
	if ((address & 0xF0) == 0xC0) {
		// The Super System Card's mark, at $18C5, or the one of a Duo's own memory, at $18C1. An American card gives
		// the same bits on lines that slot has in the opposite order; a Duo's memory isn't in the slot.
		static const uint8_t own[4] = { 0x00, 0xAA, 0x55, 0x03 };
		static const uint8_t card[2][4] = { { 0xFF, 0xAA, 0x55, 0x03 }, { 0xFF, 0x55, 0xAA, 0xC0 } };
		const uint8_t* const mark = c->duo ? own : card[c->american];
		return c->memory >= PCE_CD_SUPER && (address & 12) == (c->duo ? 0 : 4) ? mark[address & 3] : 0xFF;
	}
	cdRun(p, now);
	uint8_t v = 0;
	switch (address & 0xF) {
	case 0x0:
		return lines[s->phase] | (s->request ? 0x40 : 0);
	case 0x1:
		return s->phase >= CD_DATA_IN ? s->bus : s->out;
	case 0x2:
		return s->mask | (s->acknowledge ? ACKNOWLEDGE : 0);
	case 0x3:
		// Bit 1: whose sample the disc's converter is being sent now. Bit 4 stays up while music is paused or
		// being found.
		return flags(s) | (s->audio == CD_PAUSED || s->audio == CD_SEEKING ? SUBCODE : 0) | ((int64_t) now * 88200 / (int32_t) PCE_CLOCK & 1 ? 2 : 0);
	case 0x4:
		return s->resetPort;
	case 0x5:
		return s->sampleLow;
	case 0x6:
		return s->sampleHigh;
	case 0x7:
		s->subcode = false;
		if (s->audio == CD_PLAYING && s->subcodeIndex >= 2) {
			v = driveRaw(c, s->head)[2352 + s->subcodeIndex - 2] & 0x7F;
		}
		break;
	case 0x8:
		if (s->phase >= CD_DATA_IN) {
			v = s->bus;
			// It answers for data alone: the System Card drops the rest of a sector with 2048 reads however much
			// is left, and then waits for the status
			if (s->phase == CD_DATA_IN && s->request && !s->taken && !s->acknowledge) {
				driveTake(c, now);
			}
		} else {
			v = s->out;
		}
		break;
	case 0xA:
		v = voiceRead(s, now);
		break;
	case 0xB:
		return s->dma;
	case 0xC:
		return (s->end ? 1 : 0) | (now < s->writeDone ? 4 : 0) | (s->playing ? 8 : 0) | (now < s->readDone ? 0x80 : 0);
	case 0xD:
		return s->control;
	default:
		return 0xFF;
	}
	setNext(c);
	return v;
}

void cdWrite(struct Pce* p, int32_t now, unsigned address, uint8_t value) {
	struct Cd* const c = p->cd;
	struct CdState* const s = &c->s;
	if ((address & 0xF0) == 0xC0) {
		return;
	}
	cdRun(p, now);
	switch (address & 0xF) {
	case 0x0:
		driveSelect(c, now);
		break;
	case 0x1:
		s->out = value;
		break;
	case 0x2:
		s->mask = value & 0x7F;
		driveAcknowledge(c, now, value & ACKNOWLEDGE);
		break;
	case 0x4:
		s->resetPort = value & 0xF;
		if (value & 2) {
			driveReset(c);
			s->mask = 0;
			s->acknowledge = false;
			s->subcode = false;
		}
		break;
	case 0x5: {
		bool const right = (int64_t) now * 88200 / (int32_t) PCE_CLOCK & 1;
		uint16_t const sample = (uint16_t) musicSample(c, now, right);
		s->sampleLow = (uint8_t) sample;
		s->sampleHigh = sample >> 8;
		break;
	}
	case 0x8:
		s->latchLow = value;
		setPointers(s);
		break;
	case 0x9:
		s->latchHigh = value;
		setPointers(s);
		break;
	case 0xA:
		if (s->writeCounts) {
			writeCounted(s);
		}
		voiceStore(s, value);
		s->writeCounts = true;
		s->writeDone = now + WRITE_TIME;
		break;
	case 0xB:
		s->dma = value & 3;
		s->dmaAt = now;
		break;
	case 0xD: {
		uint8_t const rises = value & ~s->control;
		uint16_t const latch = (uint16_t) (s->latchHigh << 8 | s->latchLow);
		s->control = value;
		if (value & CLEAR) {
			voiceClear(s);
			break;
		}
		setPointers(s);
		if (rises & RD_CLOCK) {
			s->readAt = value & SET_RD ? latch : (uint16_t) (s->readAt + 1);
		}
		if (rises & WR_CLOCK) {
			s->writeAt = value & SET_WR ? latch : (uint16_t) (s->writeAt + 1);
		}
		break;
	}
	case 0xE:
		s->rate = value & 15;
		break;
	case 0xF:
		if ((value & 8) && !(s->fade & 8)) {
			s->faded = 0;
		} else {
			loudness(s, now, s->fade & 2);
			s->faded = value & 8 ? s->faded : 0;
		}
		s->fadeAt = now;
		s->fade = value & 15;
		break;
	default:
		break;
	}
	setNext(c);
}

// --- The unit ---

void cdPowerOn(struct Pce* p) {
	struct Cd* const c = p->cd;
	memset(&c->s, 0, sizeof c->s);
	memset(&c->arcade, 0, sizeof c->arcade);
	c->rawAt = -1;
	c->s.dmaAt = c->s.fadeAt = c->s.subcodeAt = 0;
	cdReset(p);
}

void cdReset(struct Pce* p) {
	struct CdState* const s = &p->cd->s;
	driveReset(p->cd);
	s->mask = s->resetPort = 0;
	s->acknowledge = s->subcode = false;
	s->dma = s->control = s->rate = s->fade = 0;
	s->faded = 0;
	voiceClear(s);
	setNext(p->cd);
}

void cdChangeDisc(struct Cd* c, const struct PceDisc* disc) {
	c->rawAt = -1;
	c->noDisc = !disc;
	if (disc) {
		c->disc = *disc;
	} else {
		memset(&c->disc, 0, sizeof c->disc); // its image may be closed next
	}
	driveEject(c, c->s.now);
	setNext(c);
}

static void flag(bool* b) {
	unsigned char c;
	memcpy(&c, b, 1);
	*b = c != 0;
}

static void soon(int32_t* t) {
	*t = *t != CD_NEVER && (*t < 0 || *t > (1 << 28)) ? 0 : *t;
}

void cdLoaded(struct Cd* c) {
	struct CdState* const s = &c->s;
	bool* const flagged[] = {
		&s->request, &s->acknowledge, &s->taken, &s->held, &s->reading, &s->playAfter, &s->audioWait, &s->subcode, &s->end, &s->half,
		&s->playing, &s->second, &s->readCounts, &s->writeCounts,
	};
	for (unsigned i = 0; i < sizeof flagged / sizeof *flagged; i++) {
		flag(flagged[i]);
	}
	int32_t* const times[] = { &s->requestAt, &s->stepAt, &s->motorAt, &s->headAt, &s->partAt };
	for (unsigned i = 0; i < sizeof times / sizeof *times; i++) {
		soon(times[i]);
	}
	int32_t* const past[] = { &s->subcodeAt, &s->readDone, &s->writeDone, &s->voiceAt, &s->dmaAt, &s->fadeAt };
	for (unsigned i = 0; i < sizeof past / sizeof *past; i++) {
		*past[i] = *past[i] < -(1 << 28) || *past[i] > (1 << 20) ? 0 : *past[i];
	}
	s->now = 0;
	c->rawAt = -1;
	driveLoaded(c);
	if (s->audio != CD_PLAYING) {
		s->partAt = CD_NEVER;
	} else if (s->partAt == CD_NEVER) {
		s->partAt = 0;
	}
	s->part = s->part > 4 ? 0 : s->part;
	s->partRest = s->partRest < 20 ? s->partRest : 0;
	s->remaining &= 0x1FFFF;
	s->rate &= 15;
	s->dma &= 3;
	s->fade &= 15;
	s->mask &= 0x7F;
	s->voiceRest &= 0xFF;
	s->faded = s->faded < 0 || s->faded > 65536 ? 0 : s->faded;
	s->subcodeIndex = s->subcodeIndex < 98 ? s->subcodeIndex : 0;
	s->voiceLevel = s->voiceLevel < -65536 || s->voiceLevel > 65536 ? 0 : s->voiceLevel;
	msm5205Loaded(&s->voice);
	arcadeLoaded(c);
	setNext(c);
}
