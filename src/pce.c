/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "pce.h"

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

// The frame ends once a television has shown the last of it, so what the program reads of the controllers
// in the vertical blank is as fresh as it can be
#define FRAME_END 256

// The 2 KiB of battery-backed memory that a CD-ROM unit or a save adapter adds. A program opens it before
// it's used.
#define BACKUP_AT 0x1EE000

static bool second(const struct Pce* p) {
	return p->model == PCE_SUPERGRAFX;
}

// --- Time ---

static void updateIrq(struct Pce* p) {
	struct PceState* const s = &p->s;
	const struct Vdc* const a = &s->vdc[0];
	const struct Vdc* const b = &s->vdc[1];
	bool const active = a->irq || (second(p) && b->irq);
	bool const was = s->cpu.off[HUC6280_IRQ1] == HUC6280_NEVER;
	if (active != was) {
		int32_t at = a->irqAt;
		if (second(p)) {
			at = active ? (a->irq ? a->irqAt : b->irqAt) : (a->irqAt > b->irqAt ? a->irqAt : b->irqAt);
		}
		pceCpuIrq(p, HUC6280_IRQ1, active, at);
	}
}

static void updateCdIrq(struct Pce* p, int32_t now) {
	bool const active = cdIrq(p);
	if (active != (p->s.cpu.off[HUC6280_IRQ2] == HUC6280_NEVER)) {
		pceCpuIrq(p, HUC6280_IRQ2, active, now);
	}
}

static void cdUpTo(struct Pce* p, int32_t now) {
	// Its events end where the processor stops for them, so now is when an interrupt came
	cdRun(p, now);
	updateCdIrq(p, now);
}

static void run(struct Pce* p, int32_t now) {
	struct PceState* const s = &p->s;
	vdcRun(&s->vdc[0], now);
	if (second(p)) {
		vdcRun(&s->vdc[1], now);
	}
	updateIrq(p);
	if (p->cd && (now >= p->cd->next || now - p->cd->s.now > 100)) {
		cdUpTo(p, now);
	}
}

void pceSetLimit(struct Pce* p) {
	const struct PceState* const s = &p->s;
	int32_t limit = s->lineAt + PCE_LINE;
	limit = s->vdc[0].next < limit ? s->vdc[0].next : limit;
	if (second(p) && s->vdc[1].next < limit) {
		limit = s->vdc[1].next;
	}
	if (p->cd && p->cd->next < limit) {
		limit = p->cd->next;
	}
	limit = s->cpu.timerAt < limit ? s->cpu.timerAt : limit;
	limit = p->stopping && p->stop < limit ? p->stop : limit;
	p->limit = s->frameDone ? INT32_MIN : limit;
}

// The sound up to now, into the frame's
static void takeSound(struct Pce* p, int32_t now) {
	struct PceState* const s = &p->s;
	if (p->cd) {
		// It may be a little behind, with a voice's next sample due before now
		cdUpTo(p, now);
	}
	int32_t const end = now + s->soundOffset;
	psgRun(&s->psg, &p->psgFast, &s->mixer, end / 6 > s->psg.now ? end / 6 : s->psg.now);
	unsigned const frames = (unsigned) end / PCE_SAMPLE;
	unsigned const room = PCE_SOUND_FRAMES - p->soundFrames;
	int16_t lost[2 * MIXER_ROOM];
	mixerTake(&s->mixer, frames, MIXER_UNIT, frames <= room ? p->sound + 2 * p->soundFrames : lost);
	p->soundFrames += frames <= room ? frames : 0;
	psgRebase(&s->psg, (int32_t) frames * (PCE_SAMPLE / 6));
	s->soundOffset -= (int32_t) frames * PCE_SAMPLE;
}

void pceCatchUp(struct Pce* p, int32_t now) {
	struct PceState* const s = &p->s;
	while (now - s->lineAt >= PCE_LINE) {
		run(p, s->lineAt + PCE_LINE);
		videoEndLine(p);
		s->lineAt += PCE_LINE;
		s->line++;
		if (s->line == FRAME_END) {
			s->frameDone = true;
		}
		if (s->lineAt + s->soundOffset > PCE_SAMPLE * (MIXER_ROOM - 200)) {
			takeSound(p, s->lineAt);
		}
		if (s->line >= (s->longFrame ? 263 : 262)) {
			s->line = 0;
			s->longFrame = s->vceControl & 4;
		}
		videoStartLine(p);
	}
	run(p, now);
	pceSetLimit(p);
}

bool pceFrameOver(const struct Pce* p, int32_t now) {
	const struct PceState* const s = &p->s;
	int32_t const lines = FRAME_END - s->line + (s->line < FRAME_END ? 0 : s->longFrame ? 263 : 262);
	return s->frameDone || now - s->lineAt >= lines * PCE_LINE;
}

// --- The bus ---

static __attribute__((noinline, cold)) void partCycle(struct Pce* p, struct HuC6280* c) {
	c->clock += pceTicks(p, c, 1);
}

// The video chips take the processor a cycle more
static inline __attribute__((always_inline)) void busCycle(struct Pce* p, struct HuC6280* c) {
	if (__builtin_expect(p->rate != 0, 0)) {
		partCycle(p, c);
	} else {
		c->clock += c->cycle;
	}
}

void pceStore(struct Pce* p, struct HuC6280* c, unsigned n, uint8_t value) {
	struct Vdc* const v = &p->s.vdc[second(p) && p->s.storeSecond];
	busCycle(p, c);
	p->loop.busy = true;
	if (vdcQuickWrite(v, n ? n + 1 : 0, value)) {
		return;
	}
	pceCatchUp(p, c->clock);
	vdcWrite(v, &c->clock, n ? n + 1 : 0, value);
	pceSetLimit(p);
}

// The displays' addresses. On a SuperGrafx: the first display, the HuC6202, the second and nothing, eight
// bytes each.
static uint8_t displayRead(struct Pce* p, struct HuC6280* c, uint32_t a) {
	struct PceState* const s = &p->s;
	unsigned n = 0;
	if (second(p)) {
		switch (a >> 3 & 3) {
		case 1:
			switch (a & 7) {
			case 0:
			case 1:
				return s->priority[a & 1];
			case 2:
			case 4:
				return (uint8_t) s->window[a >> 2 & 1];
			case 3:
			case 5:
				return s->window[a >> 2 & 1] >> 8;
			default:
				return 0;
			}
		case 2:
			n = 1;
			break;
		case 3:
			return 0xFF;
		default:
			break;
		}
	}
	uint8_t const v = vdcRead(&s->vdc[n], &c->clock, a & 3);
	updateIrq(p);
	pceSetLimit(p);
	return v;
}

static void displayWrite(struct Pce* p, struct HuC6280* c, uint32_t a, uint8_t value) {
	struct PceState* const s = &p->s;
	unsigned n = 0;
	if (second(p)) {
		uint16_t* const w = &s->window[a >> 2 & 1];
		switch (a >> 3 & 3) {
		case 1:
			videoDraw(p, c->clock);
			switch (a & 7) {
			case 0:
			case 1:
				s->priority[a & 1] = value;
				break;
			case 2:
			case 4:
				*w = (*w & 0x300) | value;
				break;
			case 3:
			case 5:
				*w = (uint16_t) ((*w & 0xFF) | (value & 3) << 8);
				break;
			case 6:
				s->storeSecond = value & 1;
				break;
			default:
				break;
			}
			return;
		case 2:
			n = 1;
			break;
		case 3:
			return;
		default:
			break;
		}
	}
	vdcWrite(&s->vdc[n], &c->clock, a & 3, value);
	pceSetLimit(p);
}

uint8_t pceIoRead(struct Pce* p, struct HuC6280* c, uint32_t a) {
	if (a < 0x1FE000) {
		if (p->cd && p->cd->arcadeRam && a >> 15 == 0x80000 >> 15) {
			return arcadeData(p->cd, a >> 13 & 3, false, 0);
		}
		return p->s.backupOpen && a >> 11 == BACKUP_AT >> 11 ? p->s.backup[a & 0x7FF] : 0xFF;
	}
	switch (a >> 10 & 7) {
	case 0:
		busCycle(p, c);
		pceCatchUp(p, c->clock);
		return displayRead(p, c, a);
	case 1:
		busCycle(p, c);
		return videoRead(p, c->clock, a & 7);
	case 6: {
		if (a & 0x200) {
			return p->cd && p->cd->arcadeRam ? arcadeRead(p->cd, a) : 0xFF;
		}
		if ((a & 0xF) == 3) {
			// The CD-ROM² unit's: using it locks the backup memory
			p->s.backupOpen = false;
		}
		if (!p->cd) {
			return 0xFF;
		}
		uint8_t const v = cdRead(p, c->clock, a & 0xFF);
		updateCdIrq(p, c->clock);
		pceSetLimit(p);
		return v;
	}
	case 7:
		return p->hes.on ? hesWait(a) : 0xFF;
	default:
		return pceCpuHardwareRead(p, a);
	}
}

void pceIoWrite(struct Pce* p, struct HuC6280* c, uint32_t a, uint8_t value) {
	if (a < 0x1FE000) {
		if (p->cd && p->cd->arcadeRam && a >> 15 == 0x80000 >> 15) {
			arcadeData(p->cd, a >> 13 & 3, true, value);
		} else if (p->bigCard && a >= 0x1FF0 && a <= 0x1FF3) {
			p->s.bank = a & 3;
			pceMap(p);
		} else if (p->s.backupOpen && a >> 11 == BACKUP_AT >> 11) {
			p->s.backup[a & 0x7FF] = value;
		} else if (p->romBanks == 0x40 && a >> 15 == 0x80000 >> 15) {
			// Where a 512 KiB card's program would repeat, one card has memory. Nothing in a dump says so,
			// but no other card writes there.
			p->s.cardRamOn = true;
			p->s.cardRam[a & (PCE_CARD_RAM - 1)] = value;
			pceMap(p);
		}
		return;
	}
	switch (a >> 10 & 7) {
	case 0:
		busCycle(p, c);
		if ((!second(p) || !(a & 0x18)) && vdcQuickWrite(&p->s.vdc[0], a & 3, value)) {
			break;
		}
		pceCatchUp(p, c->clock);
		displayWrite(p, c, a, value);
		break;
	case 1:
		busCycle(p, c);
		pceCatchUp(p, c->clock);
		videoWrite(p, c->clock, a & 7, value);
		pceSetLimit(p);
		break;
	case 6:
		if (a & 0x200) {
			if (p->cd && p->cd->arcadeRam) {
				arcadeWrite(p->cd, a, value);
			}
			break;
		}
		if ((a & 0xF) == 7 && (value & 0x80)) {
			p->s.backupOpen = true;
		} else if ((a & 0xF) == 3) {
			p->s.backupOpen = false;
		}
		if (p->cd) {
			cdWrite(p, c->clock, a & 0xFF, value);
			updateCdIrq(p, c->clock);
			pceSetLimit(p);
		}
		break;
	case 7:
		break;
	default:
		pceCpuHardwareWrite(p, a, value);
		break;
	}
}

// What each 8 KiB bank of the processor's 2 MiB is
void pceMap(struct Pce* p) {
	struct PceState* const s = &p->s;
	memset(p->read, 0, sizeof p->read);
	memset(p->write, 0, sizeof p->write);
	unsigned const n = p->romBanks;
	for (unsigned i = 0; i < 0x80 && n; i++) {
		unsigned bank;
		if (p->bigCard) {
			bank = i < 0x40 ? i : 0x40 + 0x40 * s->bank + (i & 0x3F);
			bank = bank < n ? bank : bank % n;
		} else if (n == 0x30) {
			// 384 KiB: a 256 KiB chip, then a 128 KiB one, which is there again from the middle on
			bank = i < 0x30 ? i : i < 0x40 ? i & 0x1F : 0x20 + (i & 0xF);
		} else if (n == 0x60) {
			// 768 KiB: 512 and 256
			bank = i < 0x40 ? i : 0x40 + (i & 0x1F);
		} else {
			bank = i % n;
		}
		p->read[i] = p->rom + (size_t) bank * 0x2000;
	}
	for (unsigned i = 0; i < 4 && s->cardRamOn; i++) {
		p->read[0x40 + i] = p->write[0x40 + i] = s->cardRam + i * 0x2000;
	}
	for (unsigned i = 0; i < 4; i++) {
		p->read[0xF8 + i] = p->write[0xF8 + i] = s->ram + (second(p) ? i * 0x2000 : 0);
	}
	struct Cd* const cd = p->cd;
	for (unsigned i = 0; i < 8 && cd; i++) {
		p->read[0x80 + i] = p->write[0x80 + i] = cd->s.ram + i * 0x2000;
	}
	for (unsigned i = 0; i < 0x18 && cd && cd->memory != PCE_CD_PLAIN; i++) {
		p->read[0x68 + i] = p->write[0x68 + i] = cd->s.superRam + i * 0x2000;
	}
	for (unsigned i = 0; i < 4 && cd && cd->arcadeRam; i++) {
		p->read[0x40 + i] = NULL;
	}
}

// --- The machine ---

void pceReset(struct Pce* p) {
	struct PceState* const s = &p->s;
	vdcReset(&s->vdc[0]);
	vdcReset(&s->vdc[1]);
	s->priority[0] = s->priority[1] = 0x11;
	s->window[0] = s->window[1] = 0;
	s->storeSecond = false;
	s->bank = 0;
	s->backupOpen = false;
	s->player = s->scan = 0;
	s->transfer = (struct HuC6280Transfer) { 0 };
	pceMap(p);
	updateIrq(p);
	if (p->cd) {
		cdReset(p);
		updateCdIrq(p, s->cpu.clock);
	}
	psgPowerOn(&s->psg);
	pceCpuReset(p);
	if (p->hes.on) {
		hesStart(p);
	}
}

static void powerOn(struct Pce* p) {
	struct PceState* const s = &p->s;
	bool const centred = s->psg.centred;
	memset(s, 0, sizeof *s);
	s->psg.centred = centred;
	s->cpu.p = HUC6280_I | HUC6280_B;
	s->cpu.s = 0xFF;
	s->cpu.mpr[0] = 0xFF;
	s->cpu.mpr[1] = 0xF8;
	for (unsigned i = 0; i < HUC6280_LINES; i++) {
		s->cpu.on[i] = s->cpu.off[i] = INT32_MIN / 2;
	}
	s->cpu.timerAt = HUC6280_NEVER;
	s->line = FRAME_END;
	vdcPowerOn(&s->vdc[0]);
	vdcPowerOn(&s->vdc[1]);
	videoColours(p);
	videoStartLine(p);
	pceReset(p);
}

static uint8_t mirrored(uint8_t b) {
	b = (uint8_t) (b >> 4 | b << 4);
	b = (uint8_t) ((b & 0xCC) >> 2 | (b & 0x33) << 2);
	return (uint8_t) ((b & 0xAA) >> 1 | (b & 0x55) << 1);
}

static bool load(struct Pce* p, const uint8_t* rom, size_t size, enum PceModel model, bool plain) {
	mixerInit();
	pceUnload(p);
	// Some copiers put 512 bytes of their own first
	if (!plain && size % 0x2000 == 512) {
		rom += 512;
		size -= 512;
	}
	if (size < 0x2000 || size > 0x40 * 0x2000 * 5) {
		return false;
	}
	unsigned const banks = (unsigned) ((size + 0x1FFF) / 0x2000);
	p->rom = malloc((size_t) banks * 0x2000);
	if (!p->rom) {
		return false;
	}
	memset(p->rom, 0xFF, (size_t) banks * 0x2000);
	memcpy(p->rom, rom, size);
	// A TurboGrafx-16 card's data lines are the other way round, and so are some of their dumps. A program
	// starts in the bank that holds its reset vector, from $E000 up, which says which way this is.
	if (!plain && p->rom[0x1FFF] < 0xE0 && mirrored(p->rom[0x1FFF]) >= 0xE0) {
		for (size_t i = 0; i < size; i++) {
			p->rom[i] = mirrored(p->rom[i]);
		}
	}
	p->romBanks = banks;
	p->bigCard = banks > 0x80;
	p->model = model;
	memset(p->dots, 0, sizeof p->dots);
	memset(p->rows, 0, sizeof p->rows);
	for (unsigned i = 0; i < 263; i++) {
		p->rows[i].dot = 4;
	}
	p->width = 0;
	if (!p->fastCycle) {
		pceSetSpeed(p, 100);
	}
	p->frameRate = PCE_CLOCK / (PCE_LINE * 263.0);
	powerOn(p);
	// Empty, as the CD-ROM unit's own program leaves it: a mark, where it ends, and where the next save goes
	static const uint8_t empty[8] = { 'H', 'U', 'B', 'M', 0x00, 0x88, 0x10, 0x80 };
	memcpy(p->s.backup, empty, sizeof empty);
	return true;
}

bool pceLoad(struct Pce* p, const uint8_t* rom, size_t size, enum PceModel model) {
	return load(p, rom, size, model, false);
}

bool pceLoadPlain(struct Pce* p, const uint8_t* rom, size_t size, enum PceModel model) {
	return load(p, rom, size, model, true);
}

bool pceAddCd(struct Pce* p, const struct PceDisc* disc, enum PceCdMemory memory) {
	struct Cd* const c = calloc(1, sizeof *c);
	if (!c) {
		return false;
	}
	if (memory == PCE_CD_ARCADE) {
		c->arcadeRam = calloc(1, ARCADE_RAM);
		if (!c->arcadeRam) {
			free(c);
			return false;
		}
	}
	c->memory = memory;
	c->musicVolume = c->voiceVolume = 100;
	c->percent = p->percent;
	c->noDisc = !disc;
	if (disc) {
		c->disc = *disc;
	}
	p->cd = c;
	cdPowerOn(p);
	pceReset(p);
	return true;
}

void pceUnload(struct Pce* p) {
	if (p->cd) {
		free(p->cd->arcadeRam);
		free(p->cd);
		p->cd = NULL;
	}
	free(p->base);
	p->base = NULL;
	free(p->rom);
	p->rom = NULL;
	p->romBanks = 0;
	p->hes.on = false;
}

void pceSetCentredSound(struct Pce* p, bool centred) {
	p->s.psg.centred = centred;
}

// cpupart.c's
__attribute__((cold)) uint8_t pceIoReadPart(struct Pce* p, struct HuC6280* c, uint32_t a) {
	return pceIoRead(p, c, a);
}

__attribute__((cold)) void pceIoWritePart(struct Pce* p, struct HuC6280* c, uint32_t a, uint8_t value) {
	pceIoWrite(p, c, a, value);
}

__attribute__((cold)) void pceStorePart(struct Pce* p, struct HuC6280* c, unsigned n, uint8_t value) {
	pceStore(p, c, n, value);
}

void pceSetSpeed(struct Pce* p, unsigned percent) {
	// A cycle of 12 ticks would look like the low speed's
	bool const whole = 300 % percent == 0 && percent != 25;
	uint32_t const rate = whole ? 0 : (300u << 16) / percent;
	if (rate != p->rate) {
		p->rate = rate;
		p->part = 0;
	}
	int32_t const near = (int32_t) ((300 + percent / 2) / percent);
	p->fastCycle = near > 11 ? 11 : near < 1 ? 1 : near;
	p->percent = percent;
	if (p->cd) {
		p->cd->percent = percent;
	}
	pceCpuSpeed(p);
}

bool pcePoke(struct Pce* p, uint32_t address, uint8_t value, uint8_t** undo, uint8_t* was) {
	unsigned const bank = address >> 13, at = address & 0x1FFF;
	*undo = NULL;
	if (bank > 255) {
		return false;
	}
	if (p->write[bank]) {
		p->write[bank][at] = value;
		return true;
	}
	if (!p->read[bank]) {
		return false;
	}
	uint8_t* const rom = p->rom + (p->read[bank] - p->rom) + at;
	if (*rom != value) {
		*undo = rom;
		*was = *rom;
		*rom = value;
	}
	return true;
}

// The clock starts again from 0 at the start of the line it's in
static void rebase(struct Pce* p) {
	struct PceState* const s = &p->s;
	int32_t const end = s->lineAt;
	takeSound(p, end);
	s->soundOffset += end;
	pceCpuRebase(p, end);
	vdcRebase(&s->vdc[0], end);
	vdcRebase(&s->vdc[1], end);
	if (p->cd) {
		cdRebase(p, end);
	}
	s->mouseAt = s->mouseAt < INT32_MIN / 2 + end ? INT32_MIN / 2 : s->mouseAt - end;
	s->lineAt = 0;
	if (p->link) {
		pceLinkRebase(p, end);
	}
}

static void step(struct Pce* p) {
	struct PceState* const s = &p->s;
	pceCpuRun(p);
	// A block transfer can leave the processor many lines ahead
	do {
		int32_t const lineEnd = s->lineAt + PCE_LINE;
		pceCatchUp(p, s->cpu.clock < lineEnd ? s->cpu.clock : lineEnd);
	} while (!s->frameDone && s->cpu.clock - s->lineAt >= PCE_LINE);
}

void pceRunFrame(struct Pce* p) {
	struct PceState* const s = &p->s;
	s->frameDone = false;
	p->soundFrames = 0;
	if (p->rate) {
		// What isn't in a state starts afresh, so that a frame after one is the same as without
		p->part = 0;
		p->loop.busy = true;
	}
	s->vdc[0].everySprite = s->vdc[1].everySprite = p->everySprite;
	s->vdc[0].pace = s->vdc[1].pace = (uint8_t) p->mode;
	pceSetLimit(p);
	while (!s->frameDone) {
		step(p);
	}
	videoFinish(p);
	rebase(p);
	p->frameRate = PCE_CLOCK / (PCE_LINE * (s->longFrame ? 263.0 : 262.0));
}

void pceRunTo(struct Pce* p, int64_t clock) {
	struct PceState* const s = &p->s;
	s->vdc[0].everySprite = s->vdc[1].everySprite = p->everySprite;
	s->vdc[0].pace = s->vdc[1].pace = (uint8_t) p->mode;
	p->stopping = true;
	p->stop = (int32_t) clock;
	s->frameDone = false;
	pceSetLimit(p);
	while (s->cpu.clock < p->stop) {
		step(p);
		if (s->frameDone) {
			videoFinish(p);
			if (p->picture != p->scaled) {
				// The next frame is drawn over it
				for (unsigned y = 0; y < p->height; y++) {
					memcpy(p->scaled + y * p->width, p->picture + y * p->pitch, p->width * sizeof *p->scaled);
				}
				p->picture = p->scaled;
				p->pitch = p->width;
			}
			s->frameDone = false;
			pceSetLimit(p);
		}
	}
	p->stopping = false;
}

void pceEndRun(struct Pce* p) {
	rebase(p);
}

// --- States ---

#define STATE_MAGIC 0x45435041 // "APCE"
#define STATE_VERSION 4
// Older ones that still load: 3 was without struct PceState's transfer, and 2 held all of the rest whatever the console
#define STATE_VERSION_WHOLE 2

struct StateHeader {
	uint32_t magic, version, model, size;
};

struct StateRun {
	size_t at, size;
};

// The runs of struct PceState a state holds, one after another. Left out is what this console can't reach: a
// card's own memory unless it's a 512 KiB one, and outside a SuperGrafx the RAM above 8 KiB and the second
// display.
static unsigned stateRuns(const struct Pce* p, uint32_t version, struct StateRun run[5]) {
	size_t const end = offsetof(struct PceState, transfer);
	size_t at = 0;
	unsigned n = 0;
	if (p->romBanks != 0x40) {
		run[n++] = (struct StateRun) { at, offsetof(struct PceState, cardRam) - at };
		at = offsetof(struct PceState, cardRam) + PCE_CARD_RAM;
	}
	if (!second(p)) {
		size_t const ram = offsetof(struct PceState, ram);
		run[n++] = (struct StateRun) { at, ram + 0x2000 - at };
		at = ram + PCE_RAM;
		size_t const display = offsetof(struct PceState, vdc) + sizeof(struct Vdc);
		run[n++] = (struct StateRun) { at, display - at };
		at = end;
	}
	if (at < end) {
		run[n++] = (struct StateRun) { at, end - at };
	}
	if (version >= STATE_VERSION) {
		run[n++] = (struct StateRun) { end, sizeof p->s.transfer };
	}
	return n;
}

// How many bytes of struct PceState a state holds
static size_t stateKept(const struct Pce* p, uint32_t version) {
	if (version == STATE_VERSION_WHOLE) {
		return offsetof(struct PceState, transfer);
	}
	struct StateRun run[5];
	size_t size = 0;
	for (unsigned i = 0, n = stateRuns(p, version, run); i < n; i++) {
		size += run[i].size;
	}
	return size;
}

// With a CD-ROM² unit, its state follows, and what has been written of an Arcade Card's memory
size_t pceStateSize(const struct Pce* p) {
	size_t size = sizeof(struct StateHeader) + stateKept(p, STATE_VERSION);
	if (p->cd) {
		size += sizeof(struct CdState);
		if (p->cd->arcadeRam) {
			size += sizeof(struct ArcadeState) + ARCADE_RAM;
		}
	}
	size += p->base ? sizeof *p->base : 0;
	return size;
}

// What machine it's a state of
static uint32_t kind(const struct Pce* p) {
	return (uint32_t) p->model | (p->cd ? (p->cd->memory + 1u) << 8 : 0);
}

static void flag(bool* b) {
	unsigned char c;
	memcpy(&c, b, 1);
	*b = c != 0;
}

// No value in a state may lead the machine outside its memory or into a loop. It's done as one is saved too, so
// that whoever loads it goes on from the same bytes: netplay compares them.
static void tidy(struct Pce* p) {
	struct PceState* const s = &p->s;
	flag(&s->frameDone);
	flag(&s->longFrame);
	flag(&s->storeSecond);
	flag(&s->backupOpen);
	flag(&s->cardRamOn);
	s->cardRamOn &= p->romBanks == 0x40;
	flag(&s->psg.centred);
	// States are made between frames, where the line starts at 0 and the processor is at most an
	// instruction past it
	s->lineAt = 0;
	s->line = s->line < (s->longFrame ? 263 : 262) ? s->line : 0;
	s->cpu.clock = s->cpu.clock < 0 || s->cpu.clock > 65536 * 6 * 12 * 2 ? 0 : s->cpu.clock;
	s->soundOffset = s->soundOffset < 0 || s->soundOffset >= PCE_SAMPLE ? 0 : s->soundOffset / 3 * 3;
	s->psg.now = s->psg.now < 0 || s->psg.now > 600 ? 0 : s->psg.now;
	s->drawn = s->drawn > PCE_LINE / 2 ? 0 : s->drawn;
	s->colourAddress &= 0x1FF;
	for (unsigned i = 0; i < 512; i++) {
		s->colours[i] &= 0x1FF;
	}
	s->window[0] &= 0x3FF;
	s->window[1] &= 0x3FF;
	s->player = s->player > PCE_PLAYERS ? PCE_PLAYERS : s->player;
	s->mouseStep &= 3;
	s->bank &= 3;
	s->transfer.from &= 3;
	s->transfer.to &= 3;
	s->transfer.turn &= 1;
	s->transfer.pad = 0;
	pceCpuLoaded(p);
	psgLoaded(&s->psg);
	mixerLoaded(&s->mixer);
	vdcLoaded(&s->vdc[0], 0);
	vdcLoaded(&s->vdc[1], 0);
	s->vdc[1].dot = s->vdc[0].dot;
	if (p->cd) {
		cdLoaded(p->cd);
	}
}

size_t pceSave(struct Pce* p, uint8_t* data) {
	tidy(p);
	struct StateHeader const h = { STATE_MAGIC, STATE_VERSION, kind(p), (uint32_t) stateKept(p, STATE_VERSION) };
	uint8_t* at = data;
	memcpy(at, &h, sizeof h);
	at += sizeof h;
	struct StateRun run[5];
	for (unsigned i = 0, n = stateRuns(p, STATE_VERSION, run); i < n; i++) {
		memcpy(at, (const uint8_t*) &p->s + run[i].at, run[i].size);
		at += run[i].size;
	}
	const struct Cd* const c = p->cd;
	if (c) {
		memcpy(at, &c->s, sizeof c->s);
		at += sizeof c->s;
		if (c->arcadeRam) {
			memcpy(at, &c->arcade, sizeof c->arcade);
			at += sizeof c->arcade;
			memcpy(at, c->arcadeRam, c->arcade.top);
			at += c->arcade.top;
		}
	}
	if (p->base) {
		at += memoryBaseSave(p->base, at);
	}
	pceCpuSpeed(p);
	return (size_t) (at - data);
}

bool pceLoadState(struct Pce* p, const uint8_t* data, size_t size) {
	struct StateHeader h;
	if (size < sizeof h) {
		return false;
	}
	memcpy(&h, data, sizeof h);
	bool const whole = h.version == STATE_VERSION_WHOLE;
	size_t const kept = stateKept(p, h.version);
	if (h.magic != STATE_MAGIC || h.version < STATE_VERSION_WHOLE || h.version > STATE_VERSION || h.model != kind(p) || h.size != kept) {
		return false;
	}
	size_t need = sizeof h + kept + (p->cd ? sizeof p->cd->s : 0);
	size_t const arcadeAt = need;
	need += p->cd && p->cd->arcadeRam ? sizeof p->cd->arcade : 0;
	if (size < need) {
		return false;
	}
	struct Cd* const c = p->cd;
	size_t baseAt = need;
	if (p->base && !(c && c->arcadeRam) && !memoryBaseFits(data + baseAt, size - baseAt)) {
		return false;
	}
	if (c && c->arcadeRam) {
		struct ArcadeState a;
		memcpy(&a, data + arcadeAt, sizeof a);
		if (a.top > ARCADE_RAM || size - need < a.top) {
			return false;
		}
		baseAt += a.top;
		if (p->base && !memoryBaseFits(data + baseAt, size - baseAt)) {
			return false;
		}
		// Above that there's still nothing
		if (c->arcade.top > a.top) {
			memset(c->arcadeRam + a.top, 0, c->arcade.top - a.top);
		}
		c->arcade = a;
		memcpy(c->arcadeRam, data + need, a.top);
	}
	struct PceState* const s = &p->s;
	bool const centred = s->psg.centred;
	s->transfer = (struct HuC6280Transfer) { 0 };
	if (whole) {
		memcpy(s, data + sizeof h, kept);
	} else {
		const uint8_t* from = data + sizeof h;
		struct StateRun run[5];
		for (unsigned i = 0, n = stateRuns(p, h.version, run); i < n; i++) {
			memcpy((uint8_t*) s + run[i].at, from, run[i].size);
			from += run[i].size;
		}
	}
	flag(&s->psg.centred);
	s->psg.centred = centred;
	if (c) {
		memcpy(&c->s, data + sizeof h + kept, sizeof c->s);
	}
	tidy(p);
	if (p->base) {
		memoryBaseLoad(p->base, data + baseAt, size - baseAt);
	}
	pceCpuSpeed(p);
	pceMap(p);
	videoColours(p);
	return true;
}
