# arqPCE

A libretro core, with its own standalone app, for NEC's PC Engine, TurboGrafx-16, SuperGrafx and PC-FX,
for ARM and x86 handhelds. It plays HuCards and CD-ROM² discs, with the Super System Card's and the Arcade Card's
memory, and the PC-FX's discs.

It's written from the makers' manuals for the chips and from measurements on consoles, not from another
emulator's code.

## Status

Version 1.0.1. All of 102 game discs get into their game or its menus, 101 with a real System Card
3.0 and a Games Express disc with that maker's own card. In ten minutes each of buttons pressed at random, none crashed.
The one that stopped was the Games Express disc, which has been fixed since.

| Part | State | Checked | Not checked |
| --- | --- | --- | --- |
| HuC6280 processor | Done | SingleStepTests, 640,000 tests: 587,568 give the same registers, memory, length and order of cycles. The other 52,432 are known differences: 40,000 are the order of BBR's and BBS's reads, most of the rest are block transfers longer than the files record, and docs/OPEN.md has the others | The timer and interrupts are held to the manual (`chiptest`), not to a console |
| HuC6270 display | Done | 29 free programs compared with Beetle's picture at one moment each. 17 are the same dot for dot. 4 show other timing figures, 5 show memory and colours they never set, 2 place their enemies at random, and 1 reads past the display's memory (docs/OPEN.md). When a write to the scroll registers still counts for the next line agrees with John Brandwood's measurements at all three dot clocks. | How long its copies and the processor's writes take, against a console |
| HuC6260 colours | Done | As above | The exact shades |
| Sound | Done | Pitch, level, balance, direct output, noise rate and pitch bend against the manual (`psgtest`) | Against a recording. What the noise sounds like is a guess. |
| Controllers | Two-button and six-button pads, multitap, mouse | Read as programs read them (`padtest`) | With games |
| SuperGrafx | Done | Three free programs, and every priority setting and the windows against Charles MacDonald's notes (`chiptest`) | Against a console |
| HuCard sizes and mappings | Up to 2.5 MiB | Programs up to 128 KiB, and one of 2 MiB. How the other sizes repeat, and dumps with their bits reversed, by a made-up card (`chiptest`). 584 commercial cards ran for a minute each with buttons pressed at intervals: none stays blank, 539 keep changing the picture with sound, 18 do so with next to none, and 27 stop at a picture: 8 are System Cards without a disc, and the other 19 go on with other buttons | Any of them played through |
| Save states | Done | Saving and loading every frame changes nothing, over 1,200 frames of 584 commercial cards and 2,400 of 102 discs. 10,000 states with bytes changed at random, 6,000 of them of the CD-ROM² unit, ran without a memory error. | |
| Exact, Balanced and Fast | Done | Over 1,500 frames of 584 HuCards, Balanced leaves everything a program can read the same as Exact. Where its picture differs at all, seven frames of each card compared had at most 0.4% of their dots different. Fast runs them all; events come a little earlier or later, so what a game leaves to chance can go another way. On a handheld's slow core (one of the Retroid Pocket Classic 6's), Exact ran 24 cards at 280 to 822 frames a second and 11 discs at 180 to 283; Fast was only a few percent faster. | Discs' pictures in Balanced and Fast |
| CD-ROM² drive | Done: data, music, table of contents, subchannels, disc swapping | John Brandwood's `scsitest`: all 16 parts run, with the bus phases, interrupts and aborts his console readings describe. `cdtest`, with a disc made up for it, checks every byte read. 17 of 19 free discs run, started by a stand-in for the System Card written for testing. The other two start, but write with the real card's letters. 102 game discs with a real System Card 3.0, as above | Any of them played through. How long a seek takes is a model, not a measurement |
| ADPCM | Done | `okitest`'s flags and 17-bit length are as its author read them on a console. The voice decoded matches Beetle PCE's (correlation over 0.9 in 25 of 28 tenths of a second) | How loud it is beside the rest |
| Fader, saves' memory, CD-ROM² interrupts | Done | `cdtest` | With games |
| Super System Card | Done | 12 free discs that need it | With games |
| Memory Base 128 | Done | Driven by a program as the notes on it say: waking it, writing, reading back, and a state in the middle of a read (`padtest`). One game saved to it, listed the file, loaded it and deleted it. With it plugged in, the discs that don't look for it run as before | Other games' saves |
| Link cable of the handheld consoles (PC Engine GT, TurboExpress) | Two consoles on one device, or one on each of two | Seven commercial cards with a mode for it, on two consoles each: all find each other and start playing. A state saved and loaded before every frame changes nothing. What each console reads, and when, with cards made up for it (`linktest`). Two of them over netplay between two devices with both consoles on each, and three with one on each | Against a real cable: how it works is taken from what the games' programs do (docs/OPEN.md). A match played through |
| Arcade Card | Done | One free disc that needs it, and `cdtest` | With games |
| PC-FX | New: processor, both displays, backgrounds, video, sound, drive, pads, mouse, saves' memory, save states | 20 commercial discs, each run ten minutes with buttons pressed at random: none crashed or stopped. 57 more discs, ten minutes each the same way: none crashed or stopped. The processor passes 1.5 million checks made from its manual. The BIOS starts a program from the backup cartridge, which takes writes only once it's opened. After a restart one game listed the save it had made, and another loaded its own. A state replays exactly (`fxfuzz`), and 1,480 states with bytes changed at random ran without a memory error. On a handheld's slow core (one of the Retroid Pocket Classic 6's), the slowest of 82 discs ran its first 50 seconds at about 80 frames a second, and half of them at 125 or more; full speed is 60 | Any game played through, how the sound is balanced, the mouse with a game. docs/OPEN.md has what's inferred |

No game has been played through yet. On a Raspberry Pi 5 and a Retroid Pocket 5, 60 of those cards gave the same
picture and sound in every frame as on x86-64. The 32-bit ARM build gives the same for every free program tried, under
QEMU, and on a Raspberry Pi 5 it runs the 20 PC-FX discs the same with its recompiler as without.

## Legal

- **Your own games.** arqPCE comes with no games and doesn't download any. Play only games you own, dumped
  from your own cards or bought legally. arqPCE doesn't support or promote piracy.
- **Independent.** arqPCE is not affiliated with or endorsed by NEC, Hudson Soft or Konami. Their systems'
  names are their owners' trademarks.

## What it opens

- **HuCards**: `.pce` for the PC Engine and TurboGrafx-16, `.sgx` for the SuperGrafx. They need no BIOS.
- **Music**: `.hes`, the sound programs of games. Left and right pick the song, up and down go by ten, and Run starts
  it again.
- **Discs**: `.cue`, `.chd`, `.ccd`, `.mds`, `.iso` and `.ecm`, and an `.m3u` that lists a game's discs.
- Either inside a `.zip` or `.7z`.

Discs need a System Card, dumped from your own, in the frontend's system folder:

| File | Card |
| --- | --- |
| `syscard3.pce` | Super System Card 3.0, which runs nearly every disc |
| `syscard3u.pce` | Its American version. `syscard3.pce` can be the American one too |
| `syscard2.pce`, `syscard2u.pce` | System Card 2.0, and its American version |
| `syscard1.pce` | System Card 1.0 |
| `gexpress.pce` | The card that Games Express's discs need |

The first of these that's there is used, unless the System Card option picks another. A Games Express disc takes its
own card first, with the memory a Duo has built in.

A PC-FX disc is known by itself, and needs that console's BIOS there instead: `pcfx.rom`.

## Options

- **System**: Mode, Console, System Card and Overclock. Exact does everything when the console does. Balanced draws
  the picture a line at a time. Fast also counts the processor's time an instruction at a time, and leaves out its
  waits for the display. States load in any of them. Nearly all American games refuse to run with Console set to PC
  Engine; Automatic plays both. Overclock gives the processor 1.5 or 3 times the cycles in the same time, which takes
  out slowdown; some games go wrong with it. Processor Speed is the PC-FX's, 25% to 400% of the console's. Over 100% it asks
  much more of the device: a slow handheld that keeps up without it may not with it.
- **Video**: Crop Borders, and Sprite Limit: No Limit draws what the console leaves out past 16 sprites on a line. The
  game can't tell.
- **Audio**: Sound Chip, the first consoles' HuC6280 or the later HuC6280A. CD Volume and ADPCM Volume.
- **Input**: Multitap, Turbo Buttons and Turbo Period, Run + Select Reset (off: the two together don't start a game
  again), Left Stick as D-Pad (on unless it's turned off) and Mouse Speed. Each player's controller is picked in the
  frontend: a two-button pad, a six-button pad or a mouse.
- **Link**: Link Mode, the handheld consoles' cable, for the HuCards with a mode for it. Together runs two consoles with
  the same card, the second on controller 2 or netplay's second player. Separate runs one on each of two devices, joined
  by netplay (docs/OPEN.md says what that costs). Only the first console's saves are kept. Screen
  Layout puts the two side by side or one above the other, or shows one alone.
- **Media and Saves**: CD-ROM Memory (an Arcade Card, a Super System Card or neither), Memory Base 128, Disc Speed,
  and how discs in archives are read. The Memory Base 128 is a 128 KB save unit that some later discs can use; each
  game's is kept in its `.rtc` file, and the console's own saves in `.srm`.
  A PC-FX has its 128 KB backup cartridge plugged in, already formatted; its saves are in the `.srm` after the
  console's own.

With a PC-FX disc only Processor Speed, the volumes, Sprite Limit, Turbo Buttons, Run + Select Reset, Left Stick as D-Pad, Mouse Speed,
Disc Speed and Archives apply, so the others aren't listed.

On 64-bit ARM, 32-bit ARM (ARMv7) and x86-64 a PC-FX game's program is recompiled, which changes its
speed and nothing else: a state is the same to the byte. `ARQPCE_JIT=0` in the environment turns that off. On other
processors, and where a system lets no program make code, it runs in blocks prepared beforehand, which most often is
slower than recompiled and faster than an instruction at a time; `ARQPCE_JIT=2` has that anywhere.

## Cheats

Codes are an address and a byte in hex, `1F1218:09`, or several joined by `+`, as in RetroArch's cheat files for these
consoles. The address is the processor's own, from `1F0000` for a console's RAM, and in the main memory for a PC-FX. The
byte is put there before every frame. A code for a card's own program works too, and is undone when it's turned off.

## Controls

| Pad | RetroPad |
| --- | --- |
| D-pad | D-pad, or the left stick with Left Stick as D-Pad on |
| I, II | A, B |
| III, IV, V, VI | Y, X, L, R |
| Select, Run | Select, Start |
| Next and previous Screen Layout, with Link Mode on | R2, L2 |
| The PC-FX pad's switches 1 and 2 | L2, R2: a press moves the switch, and it stays there |

## Building

    git submodule update --init
    cmake -S . -B build
    cmake --build build

That makes `arq_pce_libretro.so`. Add `-DARQ_PCE_APP=ON` for the app, `arq_pce`, which needs SDL2.

## Tests

    ./build/pcerun --frames 600 --ppm 599:frame.ppm game.pce   # runs a game with no window
    ./build/pcerun --cd game.cue syscard3.pce                  # a disc (--cd-log lists the drive's commands)
    ./build/pcetrace --cd game.cue --trace last.txt syscard3.pce # what a disc's program did last, if it stops
    ./build/cdtest                                             # the CD-ROM² unit, with a disc made up for it
    ./build/psgtest                                            # the sound generator
    ./build/chiptest                                           # interrupts, card banks, the SuperGrafx
    ./build/fxrun pcfx.rom 6000 600 game.cue                   # a PC-FX disc
    ./build/fxfuzz                                             # the PC-FX's save states
    ./build/jittest 1 400 3                                    # its recompiler, against the exact processor
    ./build/padtest                                            # the controllers
    ./build/linktest                                           # two consoles on a link cable
    ./build/linkrun --ppm 599:frame.ppm game.pce               # a game on two of them
    ./build/farrun game.pce                                    # the same as if on two devices, against the cable
    ./build/ssttest <SingleStepTests>/v1                       # the processor
    ./build/extratest build/arq_pce_libretro.so                # turbo buttons, cheats, the faster processor and music files
    ./build/coretest build/arq_pce_libretro.so game.pce        # the libretro core and its states
    ./build/statefuzz game.pce                                 # spoilt states

## Credits

- Mamiya, whose specification describes the HES music format.
- Hudson Soft, whose manuals describe the HuC6280, its sound generator, the HuC6270, the HuC6260 and the CD-ROM²'s
  BIOS, and OKI, whose data sheet describes the MSM5205.
- Charles MacDonald, whose notes on the TurboGrafx-16 and the SuperGrafx fill in what the manuals leave out.
- srg320, whose logic analyser captures show when the chips do what.
- John Brandwood, whose test programs and measurements set the timing of a line and of the CD-ROM²'s bus.
- BlockoS and David Shadoff, whose notes describe the Memory Base 128.
- alewman, whose records of a System Card starting settled its mark.
- dshadoff, for readings of the display and the CD-ROM²'s bus on real consoles.
- Ki and the Mednafen team, for their notes on the ADPCM hardware, and Tomaitheous, for notes on the Arcade Card.
- Paul Clifford and Emanuel Schleussinger, for their notes on the sound and the display.
- SingleStepTests, for the processor's tests, and Beetle PCE and Mednafen, to compare pictures with.
- [Arqulators](https://github.com/Arqulation/Arqulators): the libretro pieces and the app.

## Licence

GPL-2.0-or-later. See LICENSE.
