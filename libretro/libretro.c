/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "libretro.h"
#include "discs.h"
#include "linksession.h"
#include "options.h"
#include "pce.h"
#include "extras.h"
#include "pcfx.h"
#include "stickdpad.h"

#include <file/archive_file.h>
#include <file/file_path.h>
#include <lists/string_list.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

// The libretro core: the PC Engine, the TurboGrafx-16 and the SuperGrafx, playing HuCards and
// CD-ROM² discs, and the PC-FX, playing its own.

static retro_environment_t environ_cb;
static retro_video_refresh_t video_cb;
static retro_audio_sample_batch_t audio_batch_cb;
static retro_input_poll_t input_poll_cb;
static retro_input_state_t input_state_cb;

static struct Pce pce;
static bool loaded;
static bool isFx; // what's loaded runs on the PC-FX, and pce isn't used
static struct PcfxFrame fxFrame;

// Link Mode Together: a second console with the same card, controller 2's, and how the two are shown
static struct Pce* second;
static struct PceLink cable;
// Link Mode Separate: the cable to another device's console, while there's one
static struct PceFar* far;
static bool farMidway; // the network keeps the frame waiting, and the next call goes on with it
static bool separate, farBusy, farFailed, farReset;
static bool farHeard, farMet; // the other's greeting has come here; and ours has got there, or its first word has come
static uint16_t farOther;
static bool secondStarted; // it has the first's save memory
enum { SHOW_SIDE, SHOW_STACKED, SHOW_FIRST, SHOW_SECOND, SHOWS };
static int screens, screensOption;
static unsigned shownWidth, shownHeight;
static double shownAspect;

#define CARD_EXTENSIONS "pce|sgx|hes"
#define EXTENSIONS CARD_EXTENSIONS "|" DISC_EXTENSIONS "|zip|7z"

#define PCE_DEVICE_PAD6 RETRO_DEVICE_SUBCLASS(RETRO_DEVICE_JOYPAD, 1)

#define VOLUMES { { "0", "0%" }, { "25", "25%" }, { "50", "50%" }, { "75", "75%" }, { "100", "100%" }, { "125", "125%" }, \
	{ "150", "150%" }, { "200", "200%" }, { NULL, NULL } }

// Keys and values match saved configurations; labels are what the menu shows. The sections and their
// order are Arqulators' (docs/OPTIONS.md), the same in every arq emulator.
static struct retro_core_option_v2_definition optionDefinitions[] = {
	{ "arq_pce_mode", "Mode", NULL,
		"Exact: everything happens at the moment it does on the console. Balanced: the picture is made a line at "
		"a time, which looks the same in nearly every game and is faster. Fast: also leaves out the time the "
		"picture takes from the processor, for slow devices. Save states work across all three.",
		NULL, "system", { { "exact", "Exact" }, { "balanced", "Balanced" }, { "fast", "Fast" }, { NULL, NULL } },
		"exact" },
	{ "arq_pce_model", "Console", NULL,
		"Which console plays the game. Automatic: a SuperGrafx for .sgx files, and otherwise a "
		"TurboGrafx-16, which plays Japanese games too. Nearly all American games refuse to run on a PC Engine. "
		"Applies on Restart.",
		NULL, "system", { { "auto", "Automatic" }, { "pcengine", "PC Engine" }, { "turbografx", "TurboGrafx-16" },
		{ "supergrafx", "SuperGrafx" }, { NULL, NULL } }, "auto" },
	{ "arq_pce_system_card", "System Card", NULL,
		"The card that starts a disc, from the system folder. Automatic: the newest one there, or the Games "
		"Express card for its own discs. A few discs need an older one. Applies when a game next starts.",
		NULL, "system", { { "auto", "Automatic" }, { "3", "3.0" }, { "3u", "3.0, American" }, { "2", "2.0" }, { "2u", "2.0, American" },
		{ "1", "1.0" }, { "gexpress", "Games Express" }, { NULL, NULL } }, "auto" },
	// (three of the values are as 1.0 had them, so that its settings still hold)
	{ "arq_pce_overclock", "Processor Speed", NULL,
		"The console's processor against its own speed. Over 100% takes out slowdown; under it is slower than the console. The "
		"music and the picture keep their speed. Some games go wrong with it. Not with Link Mode.",
		NULL, "system", { { "25", "25%" }, { "50", "50%" }, { "75", "75%" }, { "off", "100%" }, { "125", "125%" }, { "1.5x", "150%" },
		{ "175", "175%" }, { "200", "200%" }, { "225", "225%" }, { "250", "250%" }, { "275", "275%" }, { "3x", "300%" },
		{ "325", "325%" }, { "350", "350%" }, { "375", "375%" }, { "400", "400%" }, { NULL, NULL } }, "off" },
	{ "arq_pce_fx_speed", "Processor Speed", NULL,
		"The PC-FX's processor against the console's own. Over 100% takes out slowdown and asks more of this device; under "
		"it is slower than the console. The music and the picture keep their speed. Some games go wrong with it.",
		NULL, "system", { { "25", "25%" }, { "50", "50%" }, { "75", "75%" }, { "100", "100%" }, { "125", "125%" }, { "150", "150%" },
		{ "175", "175%" }, { "200", "200%" }, { "225", "225%" }, { "250", "250%" }, { "275", "275%" }, { "300", "300%" },
		{ "325", "325%" }, { "350", "350%" }, { "375", "375%" }, { "400", "400%" }, { NULL, NULL } }, "100" },
	{ "arq_pce_crop", "Crop Borders", NULL,
		"On: only the game's picture is shown. Off: everything a television could show, with the borders around "
		"it.",
		NULL, "video", { { "enabled", "On" }, { "disabled", "Off" }, { NULL, NULL } }, "enabled" },
	{ "arq_pce_sprite_limit", "Sprite Limit", NULL,
		"The console shows 16 sprites' worth on a line, and what's over that flickers or goes missing. No Limit shows all "
		"of it; the game still sees the console's limit. A few games hide things with the limit, which then show.",
		NULL, "video", { { "16", "16 per Line" }, { "none", "No Limit" }, { NULL, NULL } }, "16" },
	{ "arq_pce_sound_chip", "Sound Chip", NULL,
		"HuC6280: the first consoles' chip, which can click as a sound's level changes. HuC6280A: the later "
		"consoles', which doesn't.",
		NULL, "audio", { { "huc6280", "HuC6280" }, { "huc6280a", "HuC6280A" }, { NULL, NULL } }, "huc6280" },
	{ "arq_pce_cd_volume", "CD Volume", NULL, "How loud a disc's music is.",
		NULL, "audio", VOLUMES, "100" },
	{ "arq_pce_adpcm_volume", "ADPCM Volume", NULL, "How loud the CD-ROM unit's voices and samples are.",
		NULL, "audio", VOLUMES, "100" },
	{ "arq_pce_multitap", "Multitap", NULL,
		"Joins up to five controllers. Automatic: plugged in when a second controller is. A few games for one "
		"player don't work with it plugged in.",
		NULL, "input", { { "auto", "Automatic" }, { "enabled", "On" }, { "disabled", "Off" }, { NULL, NULL } }, "auto" },
	{ "arq_pce_turbo", "Turbo Buttons", NULL,
		"X and Y: held on a 2-button pad, they press I and II again and again. The others: that button itself does, on any "
		"pad, as with the switches on the consoles' own.",
		NULL, "input", { { "off", "Off" }, { "x y", "X and Y" }, { "i", "I" }, { "ii", "II" }, { "both", "I and II" }, { NULL, NULL } },
		"off" },
	{ "arq_pce_turbo_period", "Turbo Period", NULL, "How many frames each press and release of a turbo button take together.",
		NULL, "input", { { "2", "2 Frames" }, { "4", "4 Frames" }, { "6", "6 Frames" }, { "8", "8 Frames" }, { "12", "12 Frames" },
		{ "16", "16 Frames" }, { NULL, NULL } }, "4" },
	{ "arq_pce_run_select", "Run + Select Reset", NULL,
		"Most games start again when Run and Select are held together. Off: Select isn't passed on while Run is held.",
		NULL, "input", { { "enabled", "On" }, { "disabled", "Off" }, { NULL, NULL } }, "enabled" },
	{ "arq_pce_left_stick_dpad", "Left Stick as D-Pad", NULL,
		"The left stick presses the D-pad too. Off: the game ignores the left stick.",
		NULL, "input", { { "enabled", "On" }, { "disabled", "Off" }, { NULL, NULL } }, "enabled" },
	{ "arq_pce_mouse_speed", "Mouse Speed", NULL, "How far the pointer goes for each move of the mouse.",
		NULL, "input", { { "50", "50%" }, { "75", "75%" }, { "100", "100%" }, { "150", "150%" }, { "200", "200%" },
		{ NULL, NULL } }, "100" },
	{ "arq_pce_link", "Link Mode", NULL,
		"The link cable of the handheld consoles (PC Engine GT, TurboExpress), for the HuCards with a mode for it. "
		"Together: two consoles with the same card on this device, the second on controller 2 or netplay's second "
		"player. Separate: one console on each device, joined by RetroArch's netplay. It needs a quick network, and "
		"runs slower the slower that is. Applies when a game next starts.",
		NULL, "link", { { "together", "Together" }, { "separate", "Separate" }, { "off", "Off" }, { NULL, NULL } }, "off" },
	{ "arq_pce_link_screen", "Screen Layout", NULL,
		"How the two consoles' pictures are arranged. R2 and L2 change it while playing.",
		NULL, "link", { { "side by side", "Side by Side" }, { "top and bottom", "Top and Bottom" }, { "player 1", "Player 1 Only" },
		{ "player 2", "Player 2 Only" }, { NULL, NULL } }, "side by side" },
	{ "arq_pce_cd_memory", "CD-ROM Memory", NULL,
		"What a disc has beside the CD-ROM unit's own memory. Arcade Card: the most, and right for nearly every "
		"disc. Super System Card: 192 KB. None: the first System Cards'. Applies when a game next starts.",
		NULL, "media", { { "arcade", "Arcade Card" }, { "super", "Super System Card" }, { "plain", "None" }, { NULL, NULL } }, "arcade" },
	{ "arq_pce_memory_base", "Memory Base 128", NULL,
		"A 128 KB save unit that some later discs can use beside the console's own 2 KB. Discs only. Each game's is "
		"kept in its .rtc file. Applies when a game next starts.",
		NULL, "media", { { "enabled", "On" }, { "disabled", "Off" }, { NULL, NULL } }, "enabled" },
	{ "arq_pce_cd_speed", "Disc Speed", NULL,
		"Fast: the drive finds and reads data four times as fast. Music keeps its speed. Scenes that follow the "
		"disc can go out of step.",
		NULL, "media", { { "normal", "Normal" }, { "fast", "Fast" }, { NULL, NULL } }, "normal" },
	{ "arq_pce_archives", "Archives", NULL,
		"How a disc in a .zip or .7z is read. In Place reads it from the archive as it is (a .7z, or a CHD "
		"inside, goes to RAM). RAM refuses a disc it has no room for; Compressed RAM needs about a quarter "
		"less. Applies when a game next starts.",
		NULL, "media", { { "in_place", "In Place" }, { "ram", "RAM" }, { "ram_compressed", "Compressed RAM" }, { "storage", "Storage" },
		{ NULL, NULL } }, "in_place" },
	{ NULL, NULL, NULL, NULL, NULL, NULL, { { NULL, NULL } }, NULL },
};

static struct retro_core_option_v2_category categories[] = {
	{ "system", "System", "The console, and how closely it is followed." },
	{ "video", "Video", "How the picture is shown." },
	{ "audio", "Audio", "The sound." },
	{ "input", "Input", "The controllers." },
	{ "link", "Link", "Two consoles joined by a cable." },
	{ "media", "Media and Saves", "The CD-ROM unit and its discs." },
	{ NULL, NULL, NULL },
};

static struct retro_core_options_v2 options = { categories, optionDefinitions };

static unsigned devices[PCE_PLAYERS] = { RETRO_DEVICE_JOYPAD, RETRO_DEVICE_JOYPAD, RETRO_DEVICE_JOYPAD, RETRO_DEVICE_JOYPAD,
	RETRO_DEVICE_JOYPAD };

void retro_set_environment(retro_environment_t cb) {
	environ_cb = cb;
	bool noGame = false;
	cb(RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME, &noGame);
	static const struct retro_controller_description kinds[] = {
		{ "2-Button Pad", RETRO_DEVICE_JOYPAD },
		{ "6-Button Pad", PCE_DEVICE_PAD6 },
		{ "Mouse", RETRO_DEVICE_MOUSE },
		{ "None", RETRO_DEVICE_NONE },
	};
	static const struct retro_controller_info info[] = {
		{ kinds, 4 }, { kinds, 4 }, { kinds, 4 }, { kinds, 4 }, { kinds, 4 }, { NULL, 0 },
	};
	cb(RETRO_ENVIRONMENT_SET_CONTROLLER_INFO, (void*) info);
	discsEnvironment(cb);
	optionsGive(cb, &options);
}

void retro_set_video_refresh(retro_video_refresh_t cb) {
	video_cb = cb;
}

void retro_set_audio_sample(retro_audio_sample_t cb) {
	(void) cb;
}

void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb) {
	audio_batch_cb = cb;
}

void retro_set_input_poll(retro_input_poll_t cb) {
	input_poll_cb = cb;
}

void retro_set_input_state(retro_input_state_t cb) {
	input_state_cb = cb;
}

void retro_init(void) {
}

void retro_deinit(void) {
}

unsigned retro_api_version(void) {
	return RETRO_API_VERSION;
}

void retro_get_system_info(struct retro_system_info* info) {
	memset(info, 0, sizeof(*info));
	info->library_name = "arqPCE";
	info->library_version = "1.1.1";
	info->valid_extensions = EXTENSIONS;
	info->need_fullpath = true;
	info->block_extract = true;
}

// The options that only a PC Engine has aren't listed for a PC-FX disc
static void showOptions(void) {
	static const char* const names[] = {
		"arq_pce_mode", "arq_pce_model", "arq_pce_system_card", "arq_pce_overclock", "arq_pce_crop", "arq_pce_sound_chip", "arq_pce_cd_memory", "arq_pce_memory_base",
	};
	for (unsigned i = 0; i < sizeof names / sizeof *names; i++) {
		struct retro_core_option_display const d = { names[i], !isFx };
		environ_cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY, (void*) &d);
	}
	struct retro_core_option_display const speed = { "arq_pce_fx_speed", isFx };
	environ_cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY, (void*) &speed);
	struct retro_core_option_display const cards = { "arq_pce_link", !isFx && !pce.cd && !pce.hes.on };
	environ_cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY, (void*) &cards);
	struct retro_core_option_display const linked = { "arq_pce_link_screen", second != NULL };
	environ_cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY, (void*) &linked);
	struct retro_core_option_display const tap = { "arq_pce_multitap", !isFx && !second };
	environ_cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY, (void*) &tap);
}

static struct retro_game_geometry geometryNow(void) {
	if (pce.hes.on) {
		return (struct retro_game_geometry) { PLAYER_WIDTH, PLAYER_HEIGHT, PCE_MAX_WIDTH, PCE_MAX_HEIGHT, 4 / 3.0f };
	}
	if (isFx) {
		unsigned const width = fxFrame.width ? fxFrame.width : 256, height = fxFrame.height ? fxFrame.height : 240;
		return (struct retro_game_geometry) { width, height, PCE_MAX_WIDTH, PCE_MAX_HEIGHT, (float) (1024 * (2.0 / 7) / height) };
	}
	if (second) {
		return (struct retro_game_geometry) { shownWidth ? shownWidth : 512, shownHeight ? shownHeight : 224, 2 * PCE_MAX_WIDTH,
			2 * PCE_MAX_HEIGHT, (float) (shownWidth ? shownAspect : 2048 * (2.0 / 7) / 224) };
	}
	return (struct retro_game_geometry) { pce.width ? pce.width : 256, pce.height ? pce.height : 224, PCE_MAX_WIDTH, PCE_MAX_HEIGHT,
		(float) (pce.width ? pce.aspect : 1024 * (2.0 / 7) / 224) };
}

void retro_get_system_av_info(struct retro_system_av_info* info) {
	memset(info, 0, sizeof(*info));
	info->geometry = geometryNow();
	info->timing.fps = PCE_CLOCK / (PCE_LINE * 263.0);
	info->timing.sample_rate = PCE_SOUND_RATE;
}

// --- Controllers ---

static const struct Button {
	unsigned id;
	uint16_t bit;
	const char* name;
} buttons[] = {
	{ RETRO_DEVICE_ID_JOYPAD_UP, PCE_UP, "Up" },
	{ RETRO_DEVICE_ID_JOYPAD_DOWN, PCE_DOWN, "Down" },
	{ RETRO_DEVICE_ID_JOYPAD_LEFT, PCE_LEFT, "Left" },
	{ RETRO_DEVICE_ID_JOYPAD_RIGHT, PCE_RIGHT, "Right" },
	{ RETRO_DEVICE_ID_JOYPAD_A, PCE_I, "I" },
	{ RETRO_DEVICE_ID_JOYPAD_B, PCE_II, "II" },
	{ RETRO_DEVICE_ID_JOYPAD_SELECT, PCE_SELECT, "Select" },
	{ RETRO_DEVICE_ID_JOYPAD_START, PCE_RUN, "Run" },
	{ RETRO_DEVICE_ID_JOYPAD_Y, PCE_III, "III" },
	{ RETRO_DEVICE_ID_JOYPAD_X, PCE_IV, "IV" },
	{ RETRO_DEVICE_ID_JOYPAD_L, PCE_V, "V" },
	{ RETRO_DEVICE_ID_JOYPAD_R, PCE_VI, "VI" },
};
// The PC-FX's pad, which always has six. Its two switches stay where they are put: a press moves one.
static const struct FxButton {
	unsigned id;
	uint32_t bit;
	const char* name;
} fxButtons[] = {
	{ RETRO_DEVICE_ID_JOYPAD_UP, 0x100, "Up" },
	{ RETRO_DEVICE_ID_JOYPAD_DOWN, 0x400, "Down" },
	{ RETRO_DEVICE_ID_JOYPAD_LEFT, 0x800, "Left" },
	{ RETRO_DEVICE_ID_JOYPAD_RIGHT, 0x200, "Right" },
	{ RETRO_DEVICE_ID_JOYPAD_A, 1, "I" },
	{ RETRO_DEVICE_ID_JOYPAD_B, 2, "II" },
	{ RETRO_DEVICE_ID_JOYPAD_Y, 4, "III" },
	{ RETRO_DEVICE_ID_JOYPAD_X, 8, "IV" },
	{ RETRO_DEVICE_ID_JOYPAD_L, 0x10, "V" },
	{ RETRO_DEVICE_ID_JOYPAD_R, 0x20, "VI" },
	{ RETRO_DEVICE_ID_JOYPAD_SELECT, 0x40, "Select" },
	{ RETRO_DEVICE_ID_JOYPAD_START, 0x80, "Run" },
	{ RETRO_DEVICE_ID_JOYPAD_L2, 0x1000, "Switch 1" },
	{ RETRO_DEVICE_ID_JOYPAD_R2, 0x4000, "Switch 2" },
};
#define FX_BUTTONS (sizeof fxButtons / sizeof *fxButtons)
#define FX_SWITCHES 0x5000u
#define FX_PLAYERS 2
static uint32_t switches[FX_PLAYERS], switchesHeld[FX_PLAYERS];
#define BUTTONS (sizeof buttons / sizeof *buttons)
#define BUTTONS_OF_TWO 8 // how many of them a two-button pad has

// What the core itself carries from frame to frame, and so has in its states, after the console's: run-ahead and
// netplay go back to them
static struct Carried {
	uint32_t magic;
	uint32_t frames; // which turbo buttons go by
	uint8_t song, songHeld; // the music player's, and the buttons it last saw
	uint8_t pad[2];
} carried;
#define CARRIED_MAGIC 0x31435041 // "APC1"

enum { TURBO_I = 1, TURBO_II = 2, TURBO_XY = 4 };
static unsigned turbo, turboPeriod = 4;
static bool runSelect = true; // the two together reach the game

static int mouseSpeed = 100;
static bool stickDpad = true; // the left stick presses a pad's cross too
static int mouseRestX[PCE_PLAYERS], mouseRestY[PCE_PLAYERS]; // hundredths of a step, kept for the next frame
static bool secondHeld; // another player than the first has pressed something

static void describeButtons(void) {
	struct retro_input_descriptor descriptors[PCE_PLAYERS * (BUTTONS + 4) + 5];
	static const struct Button player[] = {
		{ RETRO_DEVICE_ID_JOYPAD_LEFT, 0, "Previous Song" }, { RETRO_DEVICE_ID_JOYPAD_RIGHT, 0, "Next Song" },
		{ RETRO_DEVICE_ID_JOYPAD_UP, 0, "10 Songs On" }, { RETRO_DEVICE_ID_JOYPAD_DOWN, 0, "10 Songs Back" },
		{ RETRO_DEVICE_ID_JOYPAD_START, 0, "Start Again" },
	};
	size_t n = 0;
	for (size_t i = 0; pce.hes.on && i < sizeof player / sizeof *player; i++) {
		descriptors[n++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_JOYPAD, 0, player[i].id, player[i].name };
	}
	for (unsigned port = 0; stickDpad && !pce.hes.on && port < (isFx ? FX_PLAYERS : second ? 2 : PCE_PLAYERS); port++) {
		if (devices[port] == RETRO_DEVICE_JOYPAD || devices[port] == PCE_DEVICE_PAD6) {
			descriptors[n++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT,
				RETRO_DEVICE_ID_ANALOG_X, "Left / Right" };
			descriptors[n++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT,
				RETRO_DEVICE_ID_ANALOG_Y, "Up / Down" };
		}
	}
	for (unsigned port = 0; isFx && port < FX_PLAYERS; port++) {
		for (size_t i = 0; i < FX_BUTTONS && (devices[port] == RETRO_DEVICE_JOYPAD || devices[port] == PCE_DEVICE_PAD6); i++) {
			descriptors[n++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_JOYPAD, 0, fxButtons[i].id, fxButtons[i].name };
		}
	}
	for (unsigned port = 0; second && port < 2; port++) {
		descriptors[n++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R2, "Next Layout" };
		descriptors[n++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L2, "Previous Layout" };
	}
	for (unsigned port = 0; !isFx && !pce.hes.on && port < (second ? 2 : PCE_PLAYERS); port++) {
		if (turbo & TURBO_XY && devices[port] == RETRO_DEVICE_JOYPAD) {
			descriptors[n++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_X, "Turbo I" };
			descriptors[n++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y, "Turbo II" };
		}
		size_t const count = devices[port] == RETRO_DEVICE_JOYPAD ? BUTTONS_OF_TWO : devices[port] == PCE_DEVICE_PAD6 ? BUTTONS : 0;
		for (size_t i = 0; i < count; i++) {
			descriptors[n++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_JOYPAD, 0, buttons[i].id, buttons[i].name };
		}
	}
	descriptors[n] = (struct retro_input_descriptor) { 0, 0, 0, 0, NULL };
	environ_cb(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, descriptors);
}

static void plugIn(void) {
	for (unsigned n = 0; n < PCE_PLAYERS; n++) {
		pce.port[n] = devices[n] == RETRO_DEVICE_JOYPAD ? PCE_PAD : devices[n] == PCE_DEVICE_PAD6 ? PCE_PAD6
			: devices[n] == RETRO_DEVICE_MOUSE ? PCE_MOUSE : PCE_NOTHING;
	}
	if (second) {
		// One controller each
		second->port[0] = pce.port[1];
		pce.port[1] = PCE_NOTHING;
		pce.tap = second->tap = false;
		return;
	}
	bool const automatic = !optionIs(environ_cb, "arq_pce_multitap", "enabled") && !optionIs(environ_cb, "arq_pce_multitap", "disabled");
	pce.tap = automatic ? secondHeld : optionIs(environ_cb, "arq_pce_multitap", "enabled");
}

void retro_set_controller_port_device(unsigned port, unsigned device) {
	if (port >= PCE_PLAYERS) {
		return;
	}
	devices[port] = device == PCE_DEVICE_PAD6 || device == RETRO_DEVICE_MOUSE || device == RETRO_DEVICE_NONE ? device
		: RETRO_DEVICE_JOYPAD;
	if (loaded) {
		plugIn();
		describeButtons();
	}
}

static void moveMouse(unsigned port, int* x, int* y) {
	mouseRestX[port] += input_state_cb(port, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_X) * mouseSpeed;
	mouseRestY[port] += input_state_cb(port, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_Y) * mouseSpeed;
	*x = mouseRestX[port] / 100;
	*y = mouseRestY[port] / 100;
	mouseRestX[port] %= 100;
	mouseRestY[port] %= 100;
}

// Turbo buttons let go for the second half of each period, and Select while Run is held, if they aren't to meet
static uint32_t pressed(uint32_t held, uint32_t one, uint32_t two, uint32_t select, uint32_t run) {
	if (carried.frames % turboPeriod >= turboPeriod / 2) {
		held &= ~((turbo & TURBO_I ? one : 0) | (turbo & TURBO_II ? two : 0));
	}
	return !runSelect && held & run ? held & ~select : held;
}

static void readFxControllers(void) {
	for (unsigned port = 0; port < FX_PLAYERS; port++) {
		uint32_t held = 0;
		int x = 0, y = 0;
		if (devices[port] == RETRO_DEVICE_MOUSE) {
			moveMouse(port, &x, &y);
			held |= input_state_cb(port, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_LEFT) ? 0x10000 : 0;
			held |= input_state_cb(port, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_RIGHT) ? 0x20000 : 0;
		} else if (devices[port] != RETRO_DEVICE_NONE) {
			unsigned const stick = stickDpad ? stickDpadHeld(input_state_cb, port) : 0;
			for (size_t i = 0; i < FX_BUTTONS; i++) {
				held |= input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, fxButtons[i].id) || (stick >> fxButtons[i].id & 1) ? fxButtons[i].bit : 0;
			}
			held &= ~((held & 0x500) == 0x500 ? 0x500u : 0) & ~((held & 0xA00) == 0xA00 ? 0xA00u : 0);
			held = pressed(held, 1, 2, 0x40, 0x80);
			switches[port] ^= held & ~switchesHeld[port] & FX_SWITCHES;
			switchesHeld[port] = held & FX_SWITCHES;
			held = (held & ~FX_SWITCHES) | switches[port];
		}
		pcfxPort(port, devices[port] == RETRO_DEVICE_MOUSE ? PCFX_MOUSE : devices[port] == RETRO_DEVICE_NONE ? PCFX_NOTHING : PCFX_PAD, held, x, y);
	}
}

// The music player: left and right change the song, up and down by ten, and Run starts it again
static void playSongs(void) {
	static const struct Button keys[] = {
		{ RETRO_DEVICE_ID_JOYPAD_LEFT, 1, NULL }, { RETRO_DEVICE_ID_JOYPAD_RIGHT, 2, NULL }, { RETRO_DEVICE_ID_JOYPAD_DOWN, 4, NULL },
		{ RETRO_DEVICE_ID_JOYPAD_UP, 8, NULL }, { RETRO_DEVICE_ID_JOYPAD_START, 16, NULL },
	};
	uint8_t held = 0;
	for (size_t i = 0; i < sizeof keys / sizeof *keys; i++) {
		held |= input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, keys[i].id) ? (uint8_t) keys[i].bit : 0;
	}
	uint8_t const now = held & (uint8_t) ~carried.songHeld;
	carried.songHeld = held;
	if (now) {
		carried.song = (uint8_t) (carried.song - (now & 1) + (now >> 1 & 1) - 10 * (now >> 2 & 1) + 10 * (now >> 3 & 1));
		hesPlay(&pce, carried.song);
	}
}

static void readControllers(void) {
	if (pce.hes.on) {
		playSongs();
		return;
	}
	if (isFx) {
		readFxControllers();
		return;
	}
	for (unsigned port = 0; port < PCE_PLAYERS; port++) {
		uint16_t held = 0;
		if (devices[port] == RETRO_DEVICE_MOUSE) {
			int x, y;
			moveMouse(port, &x, &y);
			pce.motionX[port] = (int16_t) x;
			pce.motionY[port] = (int16_t) y;
			held |= input_state_cb(port, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_LEFT) ? PCE_I : 0;
			held |= input_state_cb(port, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_RIGHT) ? PCE_II : 0;
			held |= input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START) ? PCE_RUN : 0;
			held |= input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT) ? PCE_SELECT : 0;
		} else if (devices[port] != RETRO_DEVICE_NONE) {
			size_t const count = devices[port] == PCE_DEVICE_PAD6 ? BUTTONS : BUTTONS_OF_TWO;
			unsigned const stick = stickDpad ? stickDpadHeld(input_state_cb, port) : 0;
			for (size_t i = 0; i < count; i++) {
				held |= input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, buttons[i].id) || (stick >> buttons[i].id & 1) ? buttons[i].bit : 0;
			}
			if (turbo & TURBO_XY && count == BUTTONS_OF_TWO && carried.frames % turboPeriod < turboPeriod / 2) {
				held |= input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_X) ? PCE_I : 0;
				held |= input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y) ? PCE_II : 0;
			}
			held = (uint16_t) pressed(held, PCE_I, PCE_II, PCE_SELECT, PCE_RUN);
			// A cross can't be held both ways at once, and some games go wrong if it seems to be
			held &= (uint16_t) ~((held & (PCE_UP | PCE_DOWN)) == (PCE_UP | PCE_DOWN) ? PCE_UP | PCE_DOWN : 0);
			held &= (uint16_t) ~((held & (PCE_LEFT | PCE_RIGHT)) == (PCE_LEFT | PCE_RIGHT) ? PCE_LEFT | PCE_RIGHT : 0);
		}
		pce.buttons[port] = held;
		if (port && held && !secondHeld) {
			secondHeld = true;
			plugIn();
		}
	}
	if (second) {
		second->buttons[0] = pce.buttons[1];
		second->motionX[0] = pce.motionX[1];
		second->motionY[0] = pce.motionY[1];
	}
}

// --- Running ---

static void readOptions(void) {
	pce.mode = optionIs(environ_cb, "arq_pce_mode", "fast") ? PCE_FAST
		: optionIs(environ_cb, "arq_pce_mode", "balanced") ? PCE_BALANCED : PCE_EXACT;
	pce.overscan = optionIs(environ_cb, "arq_pce_crop", "disabled");
	pce.everySprite = optionIs(environ_cb, "arq_pce_sprite_limit", "none");
	if (isFx) {
		pcfxEverySprite(pce.everySprite);
		struct retro_variable v = { "arq_pce_fx_speed", NULL };
		int const percent = environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &v) && v.value ? atoi(v.value) : 100;
		pcfxSpeed(percent < 25 || percent > 400 ? 100 : (unsigned) percent);
	} else if (loaded) {
		// Two consoles on a cable count each other's cycles
		bool const alone = !second && !separate;
		struct retro_variable v = { "arq_pce_overclock", NULL };
		const char* const speed = environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &v) && v.value ? v.value : "off";
		int const percent = !strcmp(speed, "3x") ? 300 : !strcmp(speed, "1.5x") ? 150 : atoi(speed);
		pceSetSpeed(&pce, !alone || percent < 25 || percent > 400 ? 100 : (unsigned) percent);
	}
	static const struct OptionChoice turbos[] = { { "off", 0 }, { "x y", TURBO_XY }, { "i", TURBO_I }, { "ii", TURBO_II },
		{ "both", TURBO_I | TURBO_II } };
	static const struct OptionChoice periods[] = { { "2", 2 }, { "4", 4 }, { "6", 6 }, { "8", 8 }, { "12", 12 }, { "16", 16 } };
	unsigned const turboWas = turbo;
	turbo = (unsigned) optionChoice(environ_cb, "arq_pce_turbo", turbos, sizeof turbos / sizeof *turbos, 0);
	turboPeriod = (unsigned) optionChoice(environ_cb, "arq_pce_turbo_period", periods, sizeof periods / sizeof *periods, 4);
	runSelect = !optionIs(environ_cb, "arq_pce_run_select", "disabled");
	if (turbo != turboWas) {
		describeButtons();
	}
	pceSetCentredSound(&pce, optionIs(environ_cb, "arq_pce_sound_chip", "huc6280a"));
	static const struct OptionChoice speeds[] = { { "50", 50 }, { "75", 75 }, { "100", 100 }, { "150", 150 }, { "200", 200 } };
	mouseSpeed = optionChoice(environ_cb, "arq_pce_mouse_speed", speeds, sizeof speeds / sizeof *speeds, 100);
	bool const stick = !optionIs(environ_cb, "arq_pce_left_stick_dpad", "disabled");
	if (stick != stickDpad) {
		stickDpad = stick;
		describeButtons();
	}
	struct Cd* const drive = isFx ? pcfxDrive() : pce.cd;
	if (drive) {
		static const struct OptionChoice volumes[] = { { "0", 0 }, { "25", 25 }, { "50", 50 }, { "75", 75 }, { "100", 100 }, { "125", 125 },
			{ "150", 150 }, { "200", 200 } };
		drive->musicVolume = optionChoice(environ_cb, "arq_pce_cd_volume", volumes, 8, 100);
		drive->voiceVolume = optionChoice(environ_cb, "arq_pce_adpcm_volume", volumes, 8, 100);
		drive->quick = optionIs(environ_cb, "arq_pce_cd_speed", "fast");
	}
	plugIn();
	if (second) {
		second->mode = pce.mode;
		second->overscan = pce.overscan;
		second->everySprite = pce.everySprite;
		pceSetCentredSound(second, pce.s.psg.centred);
	}
	// R2 and L2 change the layout too; the option wins only when it changes
	static const struct OptionChoice layouts[] = { { "side by side", SHOW_SIDE }, { "top and bottom", SHOW_STACKED },
		{ "player 1", SHOW_FIRST }, { "player 2", SHOW_SECOND } };
	int const layout = optionChoice(environ_cb, "arq_pce_link_screen", layouts, SHOWS, SHOW_SIDE);
	screens = layout != screensOption ? layout : screens;
	screensOption = layout;
}

// --- Link Mode ---

static bool linkSecond(void) {
	second = calloc(1, sizeof *second);
	if (!second || !pceLoad(second, pce.rom, (size_t) pce.romBanks * 0x2000, pce.model)) {
		free(second);
		second = NULL;
		return false;
	}
	pceLink(&cable, &pce, second);
	secondStarted = false;
	shownWidth = shownHeight = 0;
	screensOption = -1;
	return true;
}

static void unlinkSecond(void) {
	if (second) {
		pceUnlink(&cable);
		pceUnload(second);
		free(second);
		second = NULL;
	}
}

static void say(const char* text);

// Separate: a packet of ours is this byte, and then what farlink.c says; or a greeting, and whether the other's has come
enum { FAR_PACKET = 5, FAR_GREETING = 6 };

static void farLeave(void) {
	pceFarFree(far);
	far = NULL;
	farMidway = false;
	farReset = false;
	farHeard = farMet = false;
}

// Plugs the cable in or out, as the session has it. Only between frames. What's said before the other knows who is on
// the cable is lost, and farlink.c says everything once, so it goes in when both are known to hear each other
static void farPlug(void) {
	bool const joined = separate && loaded && arqLinkSessionOnCable();
	uint16_t const other = joined ? arqLinkSessionCable(arqLinkSessionCable(0) == arqLinkSessionSelf()) : 0;
	if (!joined || other != farOther) {
		if (far) {
			say("Link cable out");
		}
		farLeave();
		farOther = other;
	}
	farFailed &= joined;
	if (joined && !far && !farFailed && farMet) {
		far = pceFarNew(&pce, arqLinkSessionCable(0) == arqLinkSessionSelf() ? 0 : 1);
		say("Link cable in");
	}
}

static void farCable(void) {
	if (!farBusy) {
		farPlug();
	}
}

static void farPacket(const uint8_t* packet, size_t size, uint16_t from) {
	if (size < 2 || (packet[0] != FAR_PACKET && packet[0] != FAR_GREETING) || !arqLinkSessionPartner(from)) {
		return;
	}
	farCable();
	if (!far && from == farOther) {
		farHeard = true;
		farMet |= packet[0] == FAR_PACKET || packet[1];
		farCable();
	}
	if (packet[0] == FAR_GREETING) {
		return;
	}
	if (far && from == farOther && !pceFarTake(far, packet + 1, size - 1)) {
		farFailed = true;
	}
}

// Every frame until the cable is in
static void farGreet(void) {
	if (!far && !farFailed && loaded && arqLinkSessionOnCable()) {
		arqLinkSessionSend((const uint8_t[]) { FAR_GREETING, farHeard }, 2);
	}
}

static const struct ArqLinkSession farSession = {
	.protocol = "arqPCE link 2",
	.players = 1,
	.cableChanged = farCable,
	.packet = farPacket,
	.frame = farGreet,
};

// Says what there is to say, and whether the frame is done
static bool farPump(void) {
	static uint8_t packet[1 + PCE_FAR_PACKET];
	for (;;) {
		bool const done = pceFarDone(far);
		size_t const size = pceFarSend(far, packet + 1);
		if (!size) {
			return done || farFailed || !arqLinkSessionPartner(farOther);
		}
		packet[0] = FAR_PACKET;
		arqLinkSessionSend(packet, 1 + size);
	}
}

// ARQPCE_LINKSTATS=1: what the network costs, every five seconds
static void farCount(int64_t from, bool done) {
	static unsigned frames, stalls, reruns;
	static int64_t waited, since;
	static int wanted = -1;
	wanted = wanted < 0 ? getenv("ARQPCE_LINKSTATS") != NULL : wanted;
	int64_t const now = arqLinkNow();
	waited += now - from;
	frames += done;
	stalls += !done;
	if (wanted && frames >= 300) {
		fprintf(stderr, "link: %.1f fps, %.2f ms a frame here, run again %.2f times a frame, %u stalls\n", frames * 1e9 / (double) (now - since),
			(double) waited / 1e6 / frames, (pceFarReruns(far) - reruns) / (double) frames, stalls);
	}
	if (frames >= 300) {
		frames = stalls = 0;
		waited = 0;
		since = now;
		reruns = pceFarReruns(far);
	}
}

// A frame of the console here, as the other's lines have it. False if the network keeps it waiting: nothing is shown,
// and the next call goes on with it
static bool runFar(void) {
	int64_t const from = arqLinkNow();
	farBusy = true;
	pce.unseen = false;
	pceFarBegin(far, farReset);
	farReset = false;
	arqLinkSessionWait(farPump, 40000000);
	bool const joined = arqLinkSessionPartner(farOther), done = pceFarDone(far);
	farBusy = false;
	farCount(from, done);
	if (farFailed || !joined) {
		// The console is at the end of a frame all the same, and goes on alone
		farLeave();
		say("Link cable out");
		return true;
	}
	return done;
}

static void changeLayout(void) {
	static bool held[2][2];
	for (unsigned port = 0; port < 2; port++) {
		for (unsigned k = 0; k < 2; k++) {
			bool const now = input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, k ? RETRO_DEVICE_ID_JOYPAD_R2 : RETRO_DEVICE_ID_JOYPAD_L2) != 0;
			screens = now && !held[port][k] ? (screens + (k ? 1 : SHOWS - 1)) % SHOWS : screens;
			held[port][k] = now;
		}
	}
}

// A console's picture in the middle of its part, black around it
static void place(uint32_t* to, unsigned pitch, unsigned width, unsigned height, const struct Pce* p) {
	unsigned const w = p->picture ? p->width : 0, h = p->picture ? p->height : 0;
	unsigned const left = (width - w) / 2, top = (height - h) / 2;
	for (unsigned y = 0; y < height; y++, to += pitch) {
		if (y < top || y >= top + h) {
			memset(to, 0, width * sizeof *to);
			continue;
		}
		memset(to, 0, left * sizeof *to);
		memcpy(to + left, p->picture + (y - top) * p->pitch, w * sizeof *to);
		memset(to + left + w, 0, (width - left - w) * sizeof *to);
	}
}

static void runTogether(void) {
	if (!secondStarted) {
		// The first's save memory came after the game did
		memcpy(second->s.backup, pce.s.backup, PCE_BACKUP);
		secondStarted = true;
	}
	changeLayout();
	pceLinkRunFrame(&cable);

	// One console's sound, or both, the second's made as long as the first's: they differ by a sample or two
	static int16_t mixed[2 * PCE_SOUND_FRAMES];
	const int16_t* sound = screens == SHOW_SECOND ? second->sound : pce.sound;
	unsigned frames = screens == SHOW_SECOND ? second->soundFrames : pce.soundFrames;
	if (screens < SHOW_FIRST && second->soundFrames) {
		for (unsigned i = 0; i < frames; i++) {
			unsigned const from = i * second->soundFrames / frames;
			for (unsigned c = 0; c < 2; c++) {
				mixed[2 * i + c] = (int16_t) ((pce.sound[2 * i + c] + second->sound[2 * from + c]) / 2);
			}
		}
		sound = mixed;
	}
	if (frames) {
		audio_batch_cb(sound, frames);
	}

	static uint32_t both[2 * PCE_MAX_WIDTH * PCE_MAX_HEIGHT];
	const struct Pce* const one = screens == SHOW_SECOND && second->picture ? second : &pce;
	const uint32_t* picture = one->picture;
	unsigned width = one->width, height = one->height, pitch = one->pitch;
	double aspect = one->aspect;
	if (screens < SHOW_FIRST) {
		width = second->picture && second->width > width ? second->width : width;
		height = second->picture && second->height > height ? second->height : height;
		bool const stacked = screens == SHOW_STACKED;
		pitch = stacked ? width : 2 * width;
		place(both, pitch, width, height, &pce);
		place(both + (stacked ? height * pitch : width), pitch, width, height, second);
		picture = both;
		*(stacked ? &height : &width) *= 2;
		aspect *= stacked ? 0.5 : 2;
	}
	if (width != shownWidth || height != shownHeight || aspect != shownAspect) {
		shownWidth = width;
		shownHeight = height;
		shownAspect = aspect;
		struct retro_game_geometry g = geometryNow();
		environ_cb(RETRO_ENVIRONMENT_SET_GEOMETRY, &g);
	}
	video_cb(picture, width, height, pitch * sizeof(uint32_t));
}

void retro_reset(void) {
	if (loaded && far) {
		farReset = true;
	} else if (loaded && isFx) {
		pcfxReset();
	} else if (loaded) {
		pceReset(&pce);
		if (second) {
			pceReset(second);
			pceLink(&cable, &pce, second);
		}
	}
}

// NULL: the last picture again. A frontend that keeps it goes by the size it's told now, so that has to be that one's
static void show(const uint32_t* picture, unsigned w, unsigned h, size_t dots) {
	static unsigned width = 256, height = 240;
	static size_t pitch = 256;
	if (picture) {
		width = w;
		height = h;
		pitch = dots;
	}
	video_cb(picture, width, height, pitch * sizeof(uint32_t));
}

// Whether the frontend shows nothing of this frame, as with those that run-ahead goes through first
static bool unseen(void) {
	int enabled = RETRO_AV_ENABLE_VIDEO;
	bool dupe = false;
	return environ_cb(RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE, &enabled) && !(enabled & RETRO_AV_ENABLE_VIDEO) &&
		environ_cb(RETRO_ENVIRONMENT_GET_CAN_DUPE, &dupe) && dupe;
}

void retro_run(void) {
	bool updated = false;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &updated) && updated) {
		readOptions();
	}
	input_poll_cb();
	readControllers();
	if (!far || !farMidway) {
		cheatsRun(isFx ? NULL : &pce);
		if (second) {
			cheatsRun(second);
		}
	}
	if (isFx) {
		carried.frames++;
		unsigned const width = fxFrame.width, height = fxFrame.height;
		bool const hidden = unseen();
		pcfxRun(&fxFrame, hidden);
		if (fxFrame.width != width || fxFrame.height != height) {
			struct retro_game_geometry g = geometryNow();
			environ_cb(RETRO_ENVIRONMENT_SET_GEOMETRY, &g);
		}
		if (fxFrame.soundFrames) {
			audio_batch_cb(fxFrame.sound, fxFrame.soundFrames);
		}
		show(hidden ? NULL : fxFrame.picture, fxFrame.width, fxFrame.height, fxFrame.pitch);
		return;
	}
	if (second) {
		pce.unseen = false;
		carried.frames++;
		runTogether();
		return;
	}
	unsigned const width = pce.width, height = pce.height;
	double const aspect = pce.aspect;
	pce.unseen = unseen();
	if (far) {
		farMidway = !runFar();
		if (farMidway) {
			show(NULL, 0, 0, 0);
			return;
		}
	} else {
		pceRunFrame(&pce);
	}
	carried.frames++;
	if (pce.hes.on) {
		if (pce.soundFrames) {
			audio_batch_cb(pce.sound, pce.soundFrames);
		}
		show(pce.unseen ? NULL : playerPicture(carried.song), PLAYER_WIDTH, PLAYER_HEIGHT, PLAYER_WIDTH);
		return;
	}
	if (pce.width != width || pce.height != height || pce.aspect != aspect) {
		struct retro_game_geometry g = geometryNow();
		environ_cb(RETRO_ENVIRONMENT_SET_GEOMETRY, &g);
	}
	if (pce.soundFrames) {
		audio_batch_cb(pce.sound, pce.soundFrames);
	}
	show(pce.unseen ? NULL : pce.picture, pce.width, pce.height, pce.pitch);
}

// --- Loading ---

static uint8_t* readFile(const char* path, size_t* size) {
	FILE* f = path ? fopen(path, "rb") : NULL;
	if (!f) {
		return NULL;
	}
	fseek(f, 0, SEEK_END);
	long const length = ftell(f);
	fseek(f, 0, SEEK_SET);
	uint8_t* data = length > 0 ? malloc((size_t) length) : NULL;
	if (data && fread(data, 1, (size_t) length, f) != (size_t) length) {
		free(data);
		data = NULL;
	}
	fclose(f);
	*size = data ? (size_t) length : 0;
	return data;
}

// A file in a .zip or .7z
static uint8_t* archiveRead(const char* archive, const char* name, size_t* size) {
	char inner[4096];
	int const written = snprintf(inner, sizeof(inner), "%s#%s", archive, name);
	if (written < 0 || (size_t) written >= sizeof(inner)) {
		return NULL;
	}
	void* data = NULL;
	int64_t length = 0;
	if (!file_archive_compressed_read(inner, &data, NULL, &length) || length <= 0) {
		free(data);
		return NULL;
	}
	*size = (size_t) length;
	return data;
}

static bool named(const char* name, const char* extension) {
	const char* const dot = name ? strrchr(name, '.') : NULL;
	return dot && !strcasecmp(dot + 1, extension);
}

static void say(const char* text) {
	struct retro_message message = { text, 360 };
	environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
}

// Where achievements and cheat searches find each memory: at its address in the processor's 2 MiB
static void describeMemory(void) {
	static struct retro_memory_descriptor d[4];
	unsigned n = 0;
	if (isFx) {
		size_t ram, internal, all;
		uint8_t* const memory = pcfxRam(&ram);
		uint8_t* const saves = pcfxSaves(&internal, &all);
		d[n++] = (struct retro_memory_descriptor) { RETRO_MEMDESC_SYSTEM_RAM, memory, 0, 0, 0, 0, ram, NULL };
		d[n++] = (struct retro_memory_descriptor) { RETRO_MEMDESC_SAVE_RAM, saves, 0, 0xE0000000, 0, 0, internal, NULL };
		d[n++] = (struct retro_memory_descriptor) { RETRO_MEMDESC_SAVE_RAM, saves + internal, 0, 0xE8000000, 0, 0, all - internal, NULL };
		struct retro_memory_map map = { d, n };
		environ_cb(RETRO_ENVIRONMENT_SET_MEMORY_MAPS, &map);
		return;
	}
	d[n++] = (struct retro_memory_descriptor) { RETRO_MEMDESC_SYSTEM_RAM, pce.s.ram, 0, 0x1F0000, 0, 0,
		pce.model == PCE_SUPERGRAFX ? PCE_RAM : 0x2000, NULL };
	d[n++] = (struct retro_memory_descriptor) { RETRO_MEMDESC_SAVE_RAM, pce.s.backup, 0, 0x1EE000, 0, 0, PCE_BACKUP, NULL };
	if (pce.cd) {
		d[n++] = (struct retro_memory_descriptor) { RETRO_MEMDESC_SYSTEM_RAM, pce.cd->s.ram, 0, 0x100000, 0, 0, CD_RAM, NULL };
		if (pce.cd->memory != PCE_CD_PLAIN) {
			d[n++] = (struct retro_memory_descriptor) { RETRO_MEMDESC_SYSTEM_RAM, pce.cd->s.superRam, 0, 0xD0000, 0, 0, CD_SUPER_RAM, NULL };
		}
	}
	struct retro_memory_map map = { d, n };
	environ_cb(RETRO_ENVIRONMENT_SET_MEMORY_MAPS, &map);
}

// Whether what's loaded is a disc, for the app's achievements
bool arqPceDisc(void);
bool arqPceDisc(void) {
	return loaded && (isFx || pce.cd);
}

bool arqPceFx(void);
bool arqPceFx(void) {
	return loaded && isFx;
}

static enum PceModel modelFor(enum PceModel automatic) {
	return optionIs(environ_cb, "arq_pce_model", "pcengine") ? PCE_PC_ENGINE
		: optionIs(environ_cb, "arq_pce_model", "turbografx") ? PCE_TURBOGRAFX
		: optionIs(environ_cb, "arq_pce_model", "supergrafx") ? PCE_SUPERGRAFX : automatic;
}

static bool loadDisc(const char* path) {
	if (!discsOpen(path)) {
		return false;
	}
	size_t size = 0;
	struct PceDisc const first = discsFirst();
	if (pcfxIs(&first)) {
		uint8_t* const bios = discsBios(&size);
		isFx = bios && pcfxLoad(bios, size, &first);
		free(bios);
		if (isFx) {
			discsDrive(pcfxDrive());
		} else {
			discsClose();
		}
		return isFx;
	}
	bool american = false, express = false;
	uint8_t* const card = discsCard(&size, &american, &express);
	bool const ok = card && pceLoad(&pce, card, size, modelFor(american ? PCE_TURBOGRAFX : PCE_PC_ENGINE)) && discsInsert(&pce, american, express)
		&& (optionIs(environ_cb, "arq_pce_memory_base", "disabled") || pceAddMemoryBase(&pce));
	free(card);
	if (!ok) {
		pceUnload(&pce);
		discsClose();
	}
	return ok;
}

// A card's file, read whole: a .zip's or .7z's first card, or "archive#card" as a frontend names one picked in it.
// super is whether it's named as a SuperGrafx's.
static uint8_t* cardRead(const char* path, size_t* size, bool* super) {
	uint8_t* data = NULL;
	*super = named(path, "sgx");
	if (path_is_compressed_file(path)) {
		struct string_list* const games = file_archive_get_file_list(path, CARD_EXTENSIONS);
		if (games && games->size) {
			*super = named(games->elems[0].data, "sgx");
			data = archiveRead(path, games->elems[0].data, size);
		}
		string_list_free(games);
		return data;
	}
	const char* const inside = strrchr(path, '#');
	data = readFile(path, size);
	if (!data && inside) {
		char archive[4096];
		snprintf(archive, sizeof archive, "%.*s", (int) (inside - path), path);
		data = archiveRead(archive, inside + 1, size);
	}
	return data;
}

// For the app, which hashes the card for its achievements
uint8_t* arqPceCard(const char* path, size_t* size);
uint8_t* arqPceCard(const char* path, size_t* size) {
	bool super;
	return cardRead(path, size, &super);
}

static bool loadCard(const struct retro_game_info* game) {
	// A frontend may hand over a whole .zip or .7z: then it's the first game in it
	const uint8_t* data = game->data;
	size_t size = game->size;
	uint8_t* own = NULL;
	bool super = named(game->path, "sgx");
	if (game->path && (!data || path_is_compressed_file(game->path))) {
		data = own = cardRead(game->path, &size, &super);
	}
	bool const ok = data && (hesIs(data, size) ? hesLoad(&pce, data, size)
		: pceLoad(&pce, data, size, modelFor(super ? PCE_SUPERGRAFX : PCE_TURBOGRAFX)));
	free(own);
	if (!ok) {
		say("arqPCE: this game couldn't be read");
	}
	return ok;
}

bool retro_load_game(const struct retro_game_info* game) {
	loaded = isFx = false;
	cheatsForget();
	carried = (struct Carried) { .magic = CARRIED_MAGIC };
	fxFrame = (struct PcfxFrame) { NULL };
	memset(switches, 0, sizeof switches);
	memset(switchesHeld, 0, sizeof switchesHeld);
	if (!game || (!game->data && !game->path)) {
		return false;
	}
	enum retro_pixel_format format = RETRO_PIXEL_FORMAT_XRGB8888;
	if (!environ_cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &format)) {
		return false;
	}
	if (!(game->path && discsIs(game->path) ? loadDisc(game->path) : loadCard(game))) {
		return false;
	}
	loaded = true;
	secondHeld = false;
	carried.song = pce.hes.song;
	bool const isCard = !isFx && !pce.cd && !pce.hes.on;
	if (isCard && pce.model != PCE_SUPERGRAFX && optionIs(environ_cb, "arq_pce_link", "together") && !linkSecond()) {
		say("arqPCE: there's no memory for a second console");
	}
	separate = isCard && pce.model != PCE_SUPERGRAFX && optionIs(environ_cb, "arq_pce_link", "separate");
	arqLinkSessionOffer(environ_cb, separate ? &farSession : NULL);
	// (only the same card's consoles are joined)
	uint32_t card = 0;
	for (size_t i = 0; separate && i < (size_t) pce.romBanks * 0x2000; i++) {
		card = card * 31 + pce.rom[i];
	}
	arqLinkSessionSetKind(separate ? (uint8_t) (1 + card % 255) : 0);
	readOptions();
	showOptions();
	describeButtons();
	describeMemory();
	bool achievements = true;
	environ_cb(RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS, &achievements);
	return true;
}

bool retro_load_game_special(unsigned type, const struct retro_game_info* info, size_t num) {
	(void) type;
	(void) info;
	(void) num;
	return false;
}

void retro_unload_game(void) {
	if (loaded) {
		farLeave();
		cheatsForget();
		separate = false;
		arqLinkSessionSetKind(0);
		if (isFx) {
			pcfxUnload();
		} else {
			unlinkSecond();
			pceUnload(&pce);
		}
		discsClose();
		loaded = isFx = false;
	}
}

unsigned retro_get_region(void) {
	return RETRO_REGION_NTSC;
}

static size_t consoleStateSize(void) {
	return isFx ? pcfxStateSize() : second ? pceLinkStateSize(&cable) : pceStateSize(&pce);
}

size_t retro_serialize_size(void) {
	return loaded ? consoleStateSize() + sizeof carried : 0;
}

bool retro_serialize(void* data, size_t size) {
	if (!loaded || size < retro_serialize_size()) {
		return false;
	}
	if (isFx) {
		pcfxSave(data);
		memset((uint8_t*) data + pcfxStateSize(), 0, size - pcfxStateSize());
		memcpy((uint8_t*) data + pcfxStateSize(), &carried, sizeof carried);
		return true;
	}
	// The frontend compares and keeps all of it, whatever this one needs
	size_t const took = second ? pceLinkSave(&cable, data) : pceSave(&pce, data);
	memset((uint8_t*) data + took, 0, size - took);
	memcpy((uint8_t*) data + consoleStateSize(), &carried, sizeof carried);
	return true;
}

bool retro_unserialize(const void* data, size_t size) {
	if (!loaded || far) {
		return false; // (with far, the other console wouldn't go back with this one)
	}
	bool const ok = isFx ? pcfxLoadState(data, size) : second ? pceLinkLoad(&cable, data, size) : pceLoadState(&pce, data, size);
	secondStarted |= ok && second; // its save memory is the state's
	if (ok) {
		// States from before there was this go on from where the core is
		struct Carried c = { 0 };
		if (size >= consoleStateSize() + sizeof c) {
			memcpy(&c, (const uint8_t*) data + consoleStateSize(), sizeof c);
		}
		carried = c.magic == CARRIED_MAGIC ? c : carried;
		pce.hes.song = carried.song;
	}
	return ok;
}

void retro_cheat_reset(void) {
	cheatsClear();
}

void retro_cheat_set(unsigned index, bool enabled, const char* code) {
	(void) index;
	if (enabled && code && !cheatsAdd(code)) {
		say("arqPCE: a cheat code wasn't understood (1F1234:56 puts 56 at 1F1234)");
	}
}

static void* fxMemory(unsigned id, size_t* size) {
	size_t internal;
	*size = 0;
	return id == RETRO_MEMORY_SAVE_RAM ? pcfxSaves(&internal, size) : id == RETRO_MEMORY_SYSTEM_RAM ? pcfxRam(size) : NULL;
}

void* retro_get_memory_data(unsigned id) {
	size_t size;
	if (loaded && isFx) {
		return fxMemory(id, &size);
	}
	if (loaded && id == RETRO_MEMORY_RTC) {
		// Not a clock, but the one other memory a frontend keeps in a file
		return pce.base ? pce.base->memory : NULL;
	}
	return !loaded ? NULL : id == RETRO_MEMORY_SAVE_RAM ? pce.s.backup : id == RETRO_MEMORY_SYSTEM_RAM ? pce.s.ram
		: id == RETRO_MEMORY_VIDEO_RAM ? (void*) pce.s.vdc[0].vram : NULL;
}

size_t retro_get_memory_size(unsigned id) {
	size_t size;
	if (loaded && isFx) {
		fxMemory(id, &size);
		return size;
	}
	if (loaded && id == RETRO_MEMORY_RTC) {
		return pce.base ? PCE_MEMORY_BASE : 0;
	}
	return !loaded ? 0 : id == RETRO_MEMORY_SAVE_RAM ? PCE_BACKUP : id == RETRO_MEMORY_SYSTEM_RAM
		? (pce.model == PCE_SUPERGRAFX ? PCE_RAM : 0x2000) : id == RETRO_MEMORY_VIDEO_RAM ? sizeof pce.s.vdc[0].vram : 0;
}
