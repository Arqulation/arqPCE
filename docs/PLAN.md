# Plan

arqPCE is for NEC's PC Engine family: the PC Engine and TurboGrafx-16, the SuperGrafx, then the CD-ROM²
and, last, the PC-FX. This file says what it's written from, in what order, and how each step is checked.

## What it's written from

It is our own code, written from Hudson's manuals and from measurements of the console. No emulator's
code is ported. Other emulators are run beside it to find differences; they aren't evidence of how the
hardware behaves, and neither are FPGA cores, whose code isn't read.

| Source | Used for | Terms |
| --- | --- | --- |
| Hudson's manuals: HuC6280 hardware and software, HuC6280 PSG, HuC6270, HuC6260 | Everything they cover | The makers' documents, read for facts; not redistributed. |
| Logic analyser captures of a console at 42.95 MHz (srg320, March 2020), kept with the MiSTer core's documents | Bus cycles of the CPU, the VDC's memory slots, sprite DMA, dot and line lengths | Measurements, read for facts. Only the repository's `docs` folder was opened. |
| NEC's V810 manuals; the PC-FXGA pages by Buppu, in Alex Marshall's translation; liberis (MIT); Matej Horvat's notes | The PC-FX | Read for facts. |
| Charles MacDonald's TurboGrafx-16 and SuperGrafx hardware notes (2001-2004) | The gaps in the manuals; the HuC6202 | Asks for credit (given in the README) and not to be redistributed. |
| dshadoff's oscilloscope and test ROM readings on a Duo (MiSTer issues 204 and 248) | Where the VDC latches its scroll and control registers; the visible part of a line | Public posts, read for facts. |
| Hudson's CD-ROM² BIOS manual | What the drive's commands do and answer, the error codes, where a disc's program is | As the other manuals |
| John Brandwood's CD-ROM² and ADPCM routines, in pce-devel/huc | The unit's registers as a program uses them, each command's bytes, how fast the voice memory is | Boost 1.0. Read for facts; no code taken. |
| Logic analyser readings of the CD-ROM²'s bus by dshadoff and John Brandwood (MiSTer issue 220) | How long selecting, aborting and each byte take | Public posts, read for facts. |
| Ki's and the Mednafen team's notes on the ADPCM hardware, kept with HuC's examples | When the length counter and its flags change | GPL-2.0-or-later. Read for facts; no code taken. |
| Tomaitheous's notes on the Arcade Card, kept with HuC's examples | Its registers | Freely given. |
| OKI's MSM5205 data sheet, and a circuit diagram of the CD-ROM² unit | The voice chip; how the sounds are mixed | Read for facts; not redistributed. |
| Paul Clifford's PSG notes, David Michel's and others' notes in HuC's `doc/pce` | Cross-checks | Freely given documents. |

Tests, run from outside this repository and never committed to it:

| Test | License | What it is |
| --- | --- | --- |
| SingleStepTests' huc6280 | MIT | Random states for every opcode, made with Mesen: a comparison, not evidence |
| John Brandwood's `rom-bare-*test` programs, in pce-devel/huc | Boost 1.0 | Hardware timing tests: scroll latches, DMA, VRAM access, block transfers |
| regis galland's PCEngine_TestRoms | None stated | Scroll latches, map sizes, sprites |
| Peter Lemon's PCE programs | None stated | A first picture, a first sample |
| John Brandwood's `scsitest`, `okitest` and `fastcd`, in pce-devel/huc | Boost 1.0 | The CD-ROM²'s bus, the voice chip's flags, and fast loading. Each is a HuCard and a disc, so no System Card is needed. |
| alewman's `pcenginecd-python`, its records of what it ran | MIT | What a System Card 3.0 reads at $18C5 to $18C7. Only the records were read, not the program. |
| HuC's and HuCC's example programs, and small tests by other authors | Theirs; none is kept here | Homebrew that uses most of the machine |
| Beetle PCE and Beetle SuperGrafx (Mednafen, GPL-2.0) | GPL-2.0 | Run beside arqPCE to compare pictures |

## Milestones

1 to 7 are written, as far as the README's Status table says they are checked. For 7, a real System Card and games
come next.

1. **Skeleton**: this plan, CMake, the core's files laid out like the other arq emulators', a headless
   runner. Test: it builds.
2. **The HuC6280**: instructions, mapping, speeds, block transfers, timer, interrupt registers. Written as
   one include file with its bus as macros (`src/cpu`), so that it can move to Arqulators when a second
   emulator needs it (arqCADE will). Test: SingleStepTests for registers, memory and cycles; the captures
   for the order of the bus cycles.
3. **HuCard programs**: the HuC6270, HuC6260, PSG, pads, HuCard loading. Test: the timing programs against
   the readings from a console where there are any, and against Mednafen where there aren't; the homebrew
   above starts, with picture and sound.
4. **SuperGrafx**: the second VDC, the HuC6202, 32 KiB of RAM. Test: HuC's SuperGrafx examples.
5. **States and modes**: save states, run-ahead; Exact, Balanced and Fast as Arqulators' STRUCTURE.md
   describes them. Test: a state replays the same picture and sound; the modes in lockstep.
6. **Frontend**: the options in Arqulators' order, controllers (2 and 6 buttons, multitap, mouse), the app.
7. **CD-ROM²**: the drive, music, ADPCM, backup RAM, then the Super System Card's RAM and the Arcade Card, on
   Arqulators' disc reader. Test: `cdtest`, with a disc made up for it; Brandwood's test programs; the free discs,
   started by a stand-in for the System Card written for that. Then a System Card and games, on their owner's machine.
8. **PC-FX** (running games): the V810, the HuC6261, HuC6271, HuC6272 and HuC6273, beside two of this HuC6270. The
   V810 would go in Arqulators, whether or not the Virtual Boy ends up here.
   Its recompiler (`src/fx/jit*.c`) is laid out like arqGBA's. A block counts its own clocks, and is entered only if
   nothing can be due before its end; once something has been, three times, it gets a careful copy that looks before
   each instruction. The exact processor runs new code, what follows a trap or an exception, and what's left of a block
   when something is due in it. One backend (`jit-a64.c`) makes AArch64 code, 32-bit ARM's through `jit-a32.h`, and
   x86-64's through Arqulators' `x64a64.h`. `jittest` runs random programs both ways and compares the whole state every frame.

## What's shared

From Arqulators: the libretro pieces (options, archives, link script), the app and the disc reader.
Its 65C02 (`cpu/m6502`) isn't used: the HuC6280 takes its cycles in another order (a zero page read is four
cycles, not three) and has 23 instructions of its own, so one file for both would be mostly switches.
The HuC6280 and its PSG are written to move there.

## Rule for sources

Code from another source is adapted, never copied as it is, and GPL code may be used.
Facts that have to be exact (opcodes, timings, chip tables) stay exact. So far nothing here is adapted from
other code: it's all written from the documents above. If that changes, the source, its licence and its
author go here and in the README.

## Design

- A clock of 21.477 MHz counts everything; a line is 1365 of them, a frame 262 or 263 lines.
- The CPU runs an instruction at a time, a bus cycle at a time. The VDC is brought up to the CPU's clock
  only when the CPU touches it, or when it has an interrupt or a line to do, so an untouched line is
  drawn in one go and still comes out the same as one drawn dot by dot.
- The CD-ROM² unit is a struct of its own, there only while a disc is played: the drive (`src/cd/drive.c`) and the
  interface, voices and music (`src/cd/cd.c`). It too runs only when it's touched or has something to do. Music goes
  to the mixer a quarter of a sector at a time.
- All state is in one flat struct, and the CD-ROM² unit's in another after it. A state holds the Arcade Card's
  memory only as far as it has been written.

## Still to decide

None of these blocks the work.

- The name arqPCE is marked as to confirm in the roadmap.
- The Virtual Boy: here, with the PC-FX's V810, or on its own.
- Whether the HuC6280 moves to Arqulators now or when arqCADE needs it.
