/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The HuC6230: the HuC6280's six channels again, two voices of ADPCM that King reads from its memory, and the
// disc's music, each with its own level

#include "fx.h"
#include "../pce.h"

#include <string.h>

// How loud a voice can be before the whole is turned down by a fifth, so that two of them have room (fxSoundEnd).
// Against the tones and the music it's a guess: nothing gives it.
#define VOICE_LEVEL 20000
#define MOST 63

void fxSoundReset(struct Fx* f) {
	struct FxState* const s = &f->s;
	mixerInit();
	psgPowerOn(&s->psg);
	s->psg.centred = true;
	memset(&s->mix, 0, sizeof s->mix);
	s->soundOffset = 0;
	s->voiceControl = 0;
	memset(s->loud, 0, sizeof s->loud);
	f->soundFrames = 0;
}

static void psgTo(struct Fx* f, int32_t now) {
	struct FxState* const s = &f->s;
	int32_t const at = (now + s->soundOffset) / 6;
	psgRun(&s->psg, &f->psgFast, &s->mix, at > s->psg.now ? at : s->psg.now);
}

void fxSoundWrite(struct Fx* f, uint32_t port, uint8_t value) {
	struct FxState* const s = &f->s;
	unsigned const r = port >> 1;
	if (r < 10) {
		psgTo(f, s->cpu.clock);
		psgWrite(&s->psg, &f->psgFast, &s->mix, s->psg.now, r, value);
	} else if (r == 0x10) {
		s->voiceControl = value & 0x3F;
		for (unsigned n = 0; n < 2; n++) {
			if (value >> (4 + n) & 1) {
				s->voice[n].level = s->voice[n].before = 0;
				s->voice[n].size = 0;
			}
		}
	} else if (r > 0x10 && r < 0x17) {
		s->loud[r - 0x11] = value & MOST;
	} else if (f->unknown) {
		f->unknown(f, 0x100 | port, value, true);
	}
}

// --- The voices ---

// 16 * 1.1^n, as OKI's
static const int16_t sizes[49] = {
	16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209,
	230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552
};

void fxVoiceNibble(struct FxState* s, unsigned n, unsigned nibble) {
	struct FxVoice* const v = &s->voice[n];
	v->before = v->level;
	if (s->voiceControl >> (4 + n) & 1) {
		return;
	}
	int const size = sizes[v->size];
	int const change = (size * (2 * (int) (nibble & 7) + 1)) >> 3;
	int const level = nibble & 8 ? v->level - change : v->level + change;
	v->level = (int16_t) (level < -2048 ? -2048 : level > 2047 ? 2047 : level);
	int const next = v->size + (nibble & 4 ? 2 * (int) (nibble & 3) + 2 : -1);
	v->size = (uint8_t) (next < 0 ? 0 : next > 48 ? 48 : next);
}

// What the voice gives the mixer now, part of the way from its last level to this one
void fxVoiceLevel(struct Fx* f, unsigned n, int32_t now, unsigned part, unsigned of) {
	struct FxState* const s = &f->s;
	int32_t const loud = VOICE_LEVEL / 16 * f->cd.voiceVolume / 100;
	struct FxVoice* const v = &s->voice[n];
	bool const smooth = s->voiceControl >> (2 + n) & 1;
	int const level = smooth ? v->before + (v->level - v->before) * (int) part / (int) of : v->level;
	int32_t const left = level * loud / 128 * s->loud[2 * n] / MOST;
	int32_t const right = level * loud / 128 * s->loud[2 * n + 1] / MOST;
	if (left != v->left || right != v->right) {
		mixerAdd(&s->mix, (uint32_t) (now + s->soundOffset) / (PCE_SAMPLE / MIXER_PHASES), left - v->left, right - v->right);
		v->left = left;
		v->right = right;
	}
}

// --- The disc, and the frame ---

void fxMusic(struct Fx* f) {
	struct FxState* const s = &f->s;
	int32_t const loud = 2 * CD_MUSIC_LEVEL * f->cd.musicVolume / 100;
	cdPlayPart(&f->cd, &s->mix, s->soundOffset, loud * s->loud[4] / MOST, loud * s->loud[5] / MOST);
}

void fxSoundEnd(struct Fx* f, int32_t end) {
	struct FxState* const s = &f->s;
	psgTo(f, end);
	int32_t const all = end + s->soundOffset;
	unsigned const frames = (unsigned) (all / PCE_SAMPLE);
	f->soundFrames = frames < MIXER_ROOM ? frames : MIXER_ROOM;
	mixerTake(&s->mix, f->soundFrames, MIXER_UNIT * 5 / 4, f->sound);
	psgRebase(&s->psg, (int32_t) frames * (PCE_SAMPLE / 6));
	s->soundOffset = all - (int32_t) frames * PCE_SAMPLE;
}
