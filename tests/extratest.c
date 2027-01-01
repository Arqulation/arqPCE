/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// extratest <core.so>: what the libretro core adds to the console, with a card and a music file made up for it: turbo
// buttons, Run and Select, cheats, the faster processor and the music player, each also with every frame run twice
// from a state, as run-ahead does

#include "libretro.h"

#include <dlfcn.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned bad;
static const char* options[8][2];
static bool changed;
static unsigned held; // by libretro's numbers
static uint32_t pictureSum;
static unsigned loud;

static void check(const char* what, long got, long wanted) {
	printf("%-62s %6ld, wanted %6ld%s\n", what, got, wanted, got == wanted ? "" : " WRONG");
	bad += got != wanted;
}

static bool environment(unsigned command, void* data) {
	switch (command) {
	case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
		return true;
	case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
		*(bool*) data = changed;
		changed = false;
		return true;
	case RETRO_ENVIRONMENT_GET_VARIABLE: {
		struct retro_variable* const v = data;
		v->value = NULL;
		for (unsigned i = 0; i < 8; i++) {
			v->value = options[i][0] && !strcmp(v->key, options[i][0]) ? options[i][1] : v->value;
		}
		return v->value != NULL;
	}
	default:
		return false;
	}
}

static void video(const void* data, unsigned width, unsigned height, size_t pitch) {
	pictureSum = 0;
	for (unsigned y = 0; data && y < height; y++) {
		const uint32_t* const row = (const uint32_t*) ((const uint8_t*) data + y * pitch);
		for (unsigned x = 0; x < width; x++) {
			pictureSum = pictureSum * 31 + row[x];
		}
	}
}

static void sample(int16_t left, int16_t right) {
	(void) left, (void) right;
}

static size_t sound(const int16_t* data, size_t frames) {
	for (size_t i = 0; i < 2 * frames; i++) {
		loud = (unsigned) abs(data[i]) > loud ? (unsigned) abs(data[i]) : loud;
	}
	return frames;
}

static void poll(void) {
}

static int16_t input(unsigned port, unsigned device, unsigned index, unsigned id) {
	(void) index;
	return !port && device == RETRO_DEVICE_JOYPAD && id < 32 && held >> id & 1;
}

static void set(const char* key, const char* value) {
	for (unsigned i = 0; i < 8; i++) {
		if (!options[i][0] || !strcmp(options[i][0], key)) {
			options[i][0] = key;
			options[i][1] = value;
			break;
		}
	}
	changed = true;
}

#define CORE(name) static typeof(&name) p_##name;
#define ALL CORE(retro_set_environment) CORE(retro_set_video_refresh) CORE(retro_set_audio_sample) CORE(retro_set_audio_sample_batch) \
	CORE(retro_set_input_poll) CORE(retro_set_input_state) CORE(retro_init) CORE(retro_load_game) CORE(retro_unload_game) CORE(retro_run) \
	CORE(retro_serialize_size) CORE(retro_serialize) CORE(retro_unserialize) CORE(retro_get_memory_data) CORE(retro_cheat_reset) CORE(retro_cheat_set)
ALL
#undef CORE

// The card reads the first controller's buttons again and again into $2010, counts how often from $2011 on, and keeps
// a byte of its own, at $E150, in $2014
static const uint8_t program[] = {
	0xD4, 0xA9, 0xFF, 0x53, 0x01, 0xA9, 0xF8, 0x53, 0x02, 0xA2, 0xFF, 0x9A, // CSH, the mapping, the stack
	0xA9, 0x01, 0x8D, 0x00, 0x10, 0xA9, 0x03, 0x8D, 0x00, 0x10, 0xA9, 0x01, 0x8D, 0x00, 0x10, 0x9C, 0x00, 0x10, // to its buttons
	0xEA, 0xEA, 0xEA, 0xEA, 0xAD, 0x00, 0x10, 0x49, 0xFF, 0x29, 0x0F, 0x85, 0x10, // held ones as 1
	0xAD, 0x50, 0xE1, 0x85, 0x14,
	0xE6, 0x11, 0xD0, 0x02, 0xE6, 0x12, // INC $11, and $12 as it goes round
	0x80, 0xD5,
};

static uint8_t card[0x2000], state[2][1 << 20];
static const uint8_t* ram;

static void load(void* data, size_t size, const char* name) {
	struct retro_game_info const game = { name, data, size, NULL };
	if (!p_retro_load_game(&game)) {
		printf("%s didn't load\n", name);
		exit(1);
	}
	ram = p_retro_get_memory_data(RETRO_MEMORY_SYSTEM_RAM);
}

// A frame. ahead: then one more, and back
static void frame(bool ahead) {
	p_retro_run();
	if (ahead) {
		size_t const size = p_retro_serialize_size();
		if (size > sizeof *state || !p_retro_serialize(state[0], size)) {
			exit(1);
		}
		p_retro_run();
		check("  the state goes back", p_retro_unserialize(state[0], size), true);
		p_retro_serialize(state[1], size);
		check("  and is the same saved again", memcmp(state[0], state[1], size), 0);
	}
}

// What the game sees of these buttons over 12 frames, a digit each
static void sees(const char* what, unsigned hold, const char* wanted, bool ahead) {
	char got[13] = "";
	held = 0;
	p_retro_unload_game();
	load(card, sizeof card, "card.pce");
	frame(false);
	frame(false);
	held = hold;
	unsigned const before = bad;
	for (unsigned i = 0; i < 12; i++) {
		if (ahead) {
			// (its checks are told of only if they fail)
			p_retro_run();
			got[i] = "0123456789ABCDEF"[ram[0x10] & 15];
			size_t const size = p_retro_serialize_size();
			p_retro_serialize(state[0], size);
			p_retro_run();
			p_retro_run();
			bad += !p_retro_unserialize(state[0], size);
		} else {
			frame(false);
			got[i] = "0123456789ABCDEF"[ram[0x10] & 15];
		}
	}
	bool const ok = !strcmp(got, wanted) && bad == before;
	printf("%-62s %s, wanted %s%s\n", what, got, wanted, ok ? "" : " WRONG");
	bad += !ok;
}

static long rounds(const char* speed) {
	set("arq_pce_overclock", speed);
	frame(false);
	unsigned const from = ram[0x11] | ram[0x12] << 8;
	for (unsigned i = 0; i < 4; i++) {
		frame(false);
	}
	return ((ram[0x11] | ram[0x12] << 8) - from) & 0xFFFF;
}

int main(int argc, char** argv) {
	void* const core = argc > 1 ? dlopen(argv[1], RTLD_NOW) : NULL;
	if (!core) {
		fprintf(stderr, "usage: extratest <core.so>\n");
		return 2;
	}
#define CORE(name) p_##name = (typeof(&name)) dlsym(core, #name);
	ALL
	p_retro_set_environment(environment);
	p_retro_init();
	p_retro_set_video_refresh(video);
	p_retro_set_audio_sample(sample);
	p_retro_set_audio_sample_batch(sound);
	p_retro_set_input_poll(poll);
	p_retro_set_input_state(input);
	memset(card, 0xEA, sizeof card);
	memcpy(card, program, sizeof program);
	card[0x150] = 0x33;
	for (unsigned i = 0x1FF6; i < 0x2000; i += 2) {
		card[i] = 0x00;
		card[i + 1] = 0xE0;
	}
	load(card, sizeof card, "card.pce");

	enum { A = 1 << RETRO_DEVICE_ID_JOYPAD_A, B = 1 << RETRO_DEVICE_ID_JOYPAD_B, X = 1 << RETRO_DEVICE_ID_JOYPAD_X,
		Y = 1 << RETRO_DEVICE_ID_JOYPAD_Y, SELECT = 1 << RETRO_DEVICE_ID_JOYPAD_SELECT, RUN = 1 << RETRO_DEVICE_ID_JOYPAD_START };
	sees("I and II held, no turbo", A | B, "333333333333", false);
	sees("X and Y on a pad of two, no turbo", X | Y, "000000000000", false);
	set("arq_pce_turbo", "x y");
	sees("X and Y as turbo", X | Y, "003300330033", false);
	sees("the same with two frames run ahead each time", X | Y, "003300330033", true);
	sees("X alone, with II held", X | B, "223322332233", false);
	set("arq_pce_turbo", "i");
	sees("I as turbo, II not", A | B, "223322332233", false);
	set("arq_pce_turbo", "both");
	set("arq_pce_turbo_period", "2");
	sees("both, two frames each", A | B, "303030303030", false);
	set("arq_pce_turbo", "off");
	sees("Run and Select", SELECT | RUN, "CCCCCCCCCCCC", false);
	set("arq_pce_run_select", "disabled");
	sees("Run and Select, with no reset", SELECT | RUN, "888888888888", false);
	sees("Select alone", SELECT, "444444444444", false);
	held = 0;

	long const plain = rounds("off");
	check("1.5 times the processor, in hundredths", (rounds("1.5x") * 100 + plain / 2) / plain, 150);
	check("3 times", (rounds("3x") * 100 + plain / 2) / plain, 300);
	for (unsigned percent = 25; percent <= 400; percent += 25) {
		char value[8], what[64];
		snprintf(value, sizeof value, "%u", percent);
		snprintf(what, sizeof what, "the processor at %u%%, in hundredths", percent);
		const char* const name = percent == 100 ? "off" : percent == 150 ? "1.5x" : percent == 300 ? "3x" : value;
		check(what, (rounds(name) * 100 + plain / 2) / plain, percent);
		// Run-ahead saves and loads every frame
		p_retro_serialize(state[0], p_retro_serialize_size());
		check("  and after a state is saved", (rounds(name) * 100 + plain / 2) / plain, percent);
		static uint8_t straight[sizeof state[0]], again[sizeof state[0]];
		p_retro_serialize(state[0], p_retro_serialize_size());
		for (unsigned i = 0; i < 20; i++) {
			frame(false);
		}
		p_retro_serialize(straight, p_retro_serialize_size());
		p_retro_unserialize(state[0], p_retro_serialize_size());
		for (unsigned i = 0; i < 20; i++) {
			frame(false);
			p_retro_serialize(again, p_retro_serialize_size());
			p_retro_unserialize(again, p_retro_serialize_size());
		}
		p_retro_serialize(again, p_retro_serialize_size());
		check("  twenty frames straight, and with a state loaded after each", memcmp(straight, again, p_retro_serialize_size()), 0);
	}
	size_t const size = p_retro_serialize_size();
	p_retro_serialize(state[0], size);
	set("arq_pce_overclock", "off");
	frame(false);
	check("a fast one's state loads in a plain one", p_retro_unserialize(state[0], size), true);
	check("and runs at the plain one's speed, in hundredths", (rounds("off") * 100 + plain / 2) / plain, 100);

	p_retro_cheat_set(0, true, "1f0030:5A+1F0031:0b");
	p_retro_cheat_set(1, true, "000150:77");
	p_retro_cheat_set(2, false, "1F0032:11");
	frame(true);
	frame(false);
	check("a cheat's byte", ram[0x30], 0x5A);
	check("and its second", ram[0x31], 0x0B);
	check("one that's off", ram[0x32], 0);
	check("one in the card's program", ram[0x14], 0x77);
	p_retro_cheat_reset();
	frame(false);
	check("the program as it was, once they're off", ram[0x14], 0x33);
	static const char* const wrong[] = { "", "hello", "1F0030", "1F0030:", "1F0030:123", "123456789:00", "1F0030:01+", "1F0030:??", "1F0030:01 02" };
	for (unsigned i = 0; i < sizeof wrong / sizeof *wrong; i++) {
		p_retro_cheat_set(0, true, wrong[i]);
	}
	p_retro_cheat_set(0, true, "FFFFFFFF:01+1FF000:00+200000:01");
	((uint8_t*) ram)[0x30] = 0;
	frame(false);
	check("codes that aren't any change nothing", ram[0x30], 0);
	p_retro_cheat_reset();
	p_retro_unload_game();

	// The music file: its start keeps the song's number at $2000 and turns the display's interrupt on, whose handler
	// counts at $2001 and plays a square wave
	static const uint8_t start[] = { 0x85, 0x00, 0x03, 0x05, 0x13, 0x08, 0x23, 0x00, 0x60 }; // STA $00, ST0 5, ST1 8, ST2 0, RTS
	static const uint8_t blank[] = {
		0x48, 0xAD, 0x00, 0x00, 0xE6, 0x01, // PHA, the display's status, INC $01
		0x9C, 0x00, 0x08, 0xA9, 0xFF, 0x8D, 0x01, 0x08, 0x8D, 0x05, 0x08, // channel 0, balance
		0xA9, 0xDF, 0x8D, 0x04, 0x08, 0xA5, 0x01, 0x4A, 0xA9, 0x00, 0x90, 0x02, 0xA9, 0x1F, 0x8D, 0x06, 0x08, // direct output, up or down
		0x68, 0x40,
	};
	static uint8_t file[0x20 + 0x2000];
	memcpy(file, "HESM", 4);
	file[5] = 7;
	file[7] = 0xE0;
	static const uint8_t mapping[8] = { 0xFF, 0xF8, 0, 0, 0, 0, 0, 0 };
	memcpy(file + 8, mapping, 8);
	memcpy(file + 0x10, "DATA", 4);
	file[0x15] = 0x20;
	memcpy(file + 0x20, start, sizeof start);
	memcpy(file + 0x120, blank, sizeof blank);
	for (unsigned i = 0x1FF6; i < 0x2000; i += 2) {
		file[0x20 + i] = 0x00;
		file[0x21 + i] = 0xE1;
	}
	load(file, sizeof file, "music.hes");
	for (unsigned i = 0; i < 20; i++) {
		p_retro_run();
	}
	check("a music file starts with its own song", ram[0], 7);
	check("its handler runs once a frame, nearly", ram[1] >= 18 && ram[1] <= 20, true);
	loud = 0;
	p_retro_run();
	p_retro_run();
	check("and is heard", loud > 1000, true);
	uint32_t const seven = pictureSum;
	held = 1 << RETRO_DEVICE_ID_JOYPAD_RIGHT;
	for (unsigned i = 0; i < 5; i++) {
		frame(i == 0);
	}
	check("right: the next song, once", ram[0], 8);
	check("with its number shown", pictureSum != seven, true);
	held = 1 << RETRO_DEVICE_ID_JOYPAD_DOWN;
	frame(false);
	frame(false);
	check("down: ten back, round past the first", ram[0], 254);
	held = 0;
	p_retro_unload_game();
	file[0x20 + 0x1FFF] = 0;
	load(file, 0x300, "short.hes");
	p_retro_run();
	check("one that ends too soon still loads", ram[0], 7);
	p_retro_unload_game();
	printf(bad ? "%u wrong\n" : "all as it should be\n", bad);
	return bad != 0;
}
