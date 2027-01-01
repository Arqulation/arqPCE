# Open questions

What the sources disagree on or don't say, what arqPCE does meanwhile, and what would settle it. The order
of trust is the maker's manual, then a measurement on a console. What another emulator does isn't evidence.

## The processor (HuC6280)

| Question | What arqPCE does | What would settle it |
| --- | --- | --- |
| **TSB and TRB, N and V.** The hardware and software manuals take them from the memory before the change. Charles MacDonald's notes take them from the result. | The manuals'. | A test on a console |
| **TSB and TRB, Z.** The manuals and MacDonald set it from the result. The 65C02 and SingleStepTests' files set it from A and memory together. | The manuals'. | A test on a console |
| **BBR and BBS, the order of their reads.** A logic analyser capture reads the zero page, then the offset. SingleStepTests' files have the offset first. | The capture's. It shows only if either is a chip's register. | More captures |
| **TMA with several registers picked.** Nothing documents it. | All of them read together (OR). | A test on a console |
| **An interrupt still asked for as RTI ends.** Nothing documents when it's taken. | One instruction runs first, as after CLI. A released card's timer handler returns without acknowledging while an earlier run of it is unfinished. If the interrupt came at once it would hang from 19 of 32 places in the frame it could be switched on in; this way it starts from all of them. | A test on a console |
| **The timer's count as it runs out.** The manual says it counts down to 0 and starts again. | It reads as $7F for its last four fast cycles. A released card sets a reload of 0 and waits for a count that isn't 0. How long it lasts is a guess. | A test on a console |
| **Decimal SBC of digits above 9.** Nothing documents it. | The 6502 family's arithmetic. 782 of SingleStepTests' 640,000 tests end otherwise. | A test on a console |

## The display (HuC6270 and HuC6260)

| Question | What arqPCE does | What would settle it |
| --- | --- | --- |
| **A memory copy still running as the display starts.** The manual cancels it. MacDonald thinks it pauses. | Cancels it. | A test on a console |
| **How long copies take.** The captures give four dots a word for the sprite table. Nothing gives a figure for a memory copy. | Four dots for both. | John Brandwood's `dmatest`, on a console. Here it shows 1000, 2366, 1684, 2366, 3732 and 2366. |
| **What a block transfer to the display costs.** | The captures' free slots while the background is fetched, none while sprites are, any other time in the blank. | `tiatest` and `mwrtest`, on a console |
| **Reads past the display's 64 KiB.** MacDonald: they give the lower half, sometimes spoilt. | The lower half. Beetle PCE gives 0, the one lasting difference found in the programs compared. | A test on a console |
| **262 or 263 lines.** MacDonald says always 263. A bit of the HuC6260's control register (2) is said elsewhere to choose. | The bit chooses. | A timing on a console |
| **The bits' own colours.** The HuC6260 makes its colours as brightness and two colour signals, each in steps, so what a television showed isn't quite an even red, green and blue. | Even steps. | The manual's table, as a palette option |
| **Which sprites a narrow display drops.** MacDonald saw it drop the last two for every step below 32 characters. | The table is read four dots an entry until the display ends. | A test on a console |

## The sound

| Question | What arqPCE does | What would settle it |
| --- | --- | --- |
| **How far the pitch bend shifts.** The manual: 0, 2 and 4 bits. Paul Clifford's notes: 0, 4 and 8. | The manual's. | A recording |
| **The noise's shift register.** Not documented. | 18 bits with taps at 0 and 11, this emulator's own. | A recording of a long run of it |
| **The HuC6280 against the HuC6280A.** The first is said to click as a level changes and the second not to. | The clicks are kept, and an option picks the A. | Recordings of both |

## The CD-ROM²

| Question | What arqPCE does | What would settle it |
| --- | --- | --- |
| **How long the head takes to move.** No measurement found. | From the disc's geometry: 0.1 s for a short hop, else 0.23 s and up to about 2.7 s more across the whole disc. Disc Speed (Fast) makes it a quarter. | Timings of reads far apart, on a console |
| **The pause between two sectors the drive has already.** A loader takes there being none as the read's end, even when an interrupt came first. | 1 ms | The same |
| **How much the drive reads ahead.** | Eight sectors past what was asked for, so a read that follows on doesn't wait. | The same |
| **How long the disc takes to start.** | 1.8 s from the first command. A look for a disc says not ready meanwhile; any other command waits. | A timing on a console |
| **The voice chip's clock.** The notes disagree: 32 kHz, or about 0.3% more. | 32 kHz divided by 1 to 16. | A recording of a long sample |
| **How loud the disc and the voices are beside the sound generator.** The circuit gives the mix, not each chip's level. | The disc at most 0.76 of the six channels together, a voice 0.63, with an option for each. | Recordings of a console |
| **The fader's curve.** | A straight line over 6 or 2.5 seconds. | A recording |
| **The Super System Card's mark at $18C5.** The Japanese System Card 3.0 looks for $AA and $55 there and takes the byte at $18C7 as it is; the American one looks for $55 and $AA, as MacDonald's notes have it, and doesn't read $18C7. The American slot has the data lines in the opposite order. Without that mark both look for $AA and $55 at $18C1, a Duo's own memory. | $AA, $55, $03 with a Japanese card. The same bits in the opposite order, $55, $AA, $C0, with an American one. Nothing at $18C1. | What each card gives at $18C0 to $18C7, read on a console that isn't a Duo: `scsitest` shows it |
| **What reading $1808 answers.** The System Card drops the rest of a sector with 2048 reads however much is left, and then waits for the drive's status. | A read there takes a byte of data and nothing else, so the status waits for the program. When it took the status too, 21 of 102 discs stopped at a blank screen or soon after. | A test on a console |
| **A Duo's own memory.** The Games Express card looks for $AA and $55 at $18C1, then writes $AA and $55 to $18C0, which opens the memory. The poster elmer read $00, $AA, $55, $03 and four times $FF at $18C0 to $18C7 on a Duo-R and a TurboDuo (Mednafen's forum, March 2019). | With that card, the 192 KiB are a Duo's, with those values. The memory is there without being opened. | What a Duo reads there before the writes |
| **$1803's bit 4.** MacDonald: up from the start of play until the motor stops, a pause and a search included. The interrupt it asks for comes with each subchannel byte. | Both: it reads as up during a pause or a search, and asks for an interrupt only for a byte. | A test on a console |
| **$1803's bit 1.** Said to be which side's sample $1805 and $1806 hold. | It follows the disc's 44.1 kHz left and right clock. | A test on a console |
| **Pausing or playing on when nothing plays.** | An error (2C). | A test on a console |
| **The first bytes of where the music is (DD).** The BIOS manual gives the fields, not every value of the first. | 0 playing, 2 paused, 3 stopped. | A test on a console |
| **The Arcade Card's trigger set to 11.** The notes say both "either byte" and "only $1AxA". | Only $1AxA. | A test on a console |

## The link cable

No description of it was found. This is what the programs of seven cards send, wait for and test.

| Question | What arqPCE does | What would settle it |
| --- | --- | --- |
| **How the two consoles are joined.** While a console holds CLR high its controller port answers with the other's lines. Bit 0 is the other's CLR. Bit 1 is a wire that both SELs share, low if either is: one card tells a handheld console from others by it, and in another what's sent arrives one bit late only this way, which its receiver puts right. | As the programs need it | Readings of $1000 on two joined consoles |
| **What the port reads with nothing plugged in.** | As on any other console: 0 with CLR high | The same |
| **How far apart the two are.** Each game waits for the other by counting, so how their frames lie against each other matters. | The second runs nine lines ahead, always | |
| **How fast its lines rise.** Two games by different makers have nearly the same code for the cable, and with lines that change at once both sometimes fail, depending on the moment one finds the other. They take the other's reading of its controller, which raises CLR for 9 cycles, for an answer, or read everything one bit late. If a line is only seen high at the other end once it has been so for a while, both work from every moment tried, with anything from 10 to 28 cycles. The programs also wait 35 cycles before each look at the cable, and 9 when they read a controller. | 18 cycles, in the middle; a line that goes low is seen at once | An oscilloscope on the cable's lines, or a card that tries shorter and shorter pulses on two joined consoles |

### With a console on each of two devices

What the programs do: there's no clock. A console puts a bit on SEL with CLR low and holds it for a counted time, and the
other counts as well and looks in the middle. In a match two of the cards tried say hello, exchange a few bits and answer
nearly every frame; the third says something only now and then. An answer comes some thousands of cycles after what it
answers, far sooner than any network brings it, and a console that reads its port a few cycles early or late gets another
bit. So Link Mode's Separate (`src/farlink.c`) can't pass the lines on as they change.

Each device runs the frame as if the other's lines did what they did in the last one, and then tells what its console put
on its lines, and what it read, with the cycle of each. Both then know who read something that wasn't there. That console
goes back to the start of the frame and runs it again. The frame is shown once both read what was there, and is then
exactly what a cable gives: `farrun` finds the same pictures on both consoles in all of 2400 frames of three cards.

| | Frames of 2400 that need the network one way only | The most ways in one | Bytes a frame, each way |
| --- | --- | --- | --- |
| Not linked | 2400 | 1 | 46 |
| The card that says little | 2383 | 3 | 49 |
| The two others | 1406 and 1134 | 11 and 12 | 330 |

One way is the least there can be: even consoles that say nothing have to hear that the other didn't.

Between a Raspberry Pi 5 and a Retroid Pocket 5 on the same home network, in RetroArch, over five seconds at a time: the
first card ran at 50 to 59 frames a second, the two others at 37 to 59. Matches were played on all three. Where the
network is slower Together is the better choice: both consoles run on each device, and only the buttons cross.

## Not done

- Games that stop at another processor speed: of 584 cards five (three games) did within 30 seconds at 150%, 300% or
  both. The three still run, each in a waiting loop of its own; one waits for a counter to be 8, and at another speed
  never sees it. Under 100% more do: of 98 cards three at 50% and nine at 25% within 40 seconds, and none at 75%.
- HES files that need memory of a CD-ROM² unit: the format's specification has none.
- CD+G, the graphics some music discs carry. The subchannels it comes in are there.
- HuCards with other mappings.
- The blur the HuC6260 can add between lines, and the dot it repeats when its table is touched.
- The V810: what isn't sure is in Arqulators' `docs/V810.md`.
- The PC-FX, whose BIOS reaches its menu: that the second HuC6270 is in front of the first is inferred from that
  menu. Guesses: the clocks that memory takes, how long a controller's transfer takes, the order of layers with
  the same priority, and which eighths cellophane "in front" uses. A document has the constant colour in front then. A
  game fades with the first two (the constant's go up as the picture's go down), and every other game that sets it has
  those two change nothing. King's register 5 is taken to be an NCR 5380's, from how the BIOS uses it. Not there yet:
  King's second picture. It isn't simply what's around the first background when that isn't endless: a game has the
  same picture as both, and would show everyone twice. Around a turned one it would change nothing in any game run.
- The mixer's register 14: each layer's mix counts whether or not bit 14 is set. A document has that bit turn all of it
  on. But the BIOS and seven games set mixes without it, and their maps, menus and boxes are only right with them.
- The PC-FX's raster counter: that line 0 is where the vertical sync starts is inferred. The usual 240-line picture then
  ends on line 262, and the BIOS's file maintenance, whose 256 lines the sync cuts short, only shows its windows if the
  vertical blank comes on lines 262 to 21.
- The PC-FX's 256-colour mode: bit 6 of the mixer's register 0 gives it to the HuC6270s' backgrounds, and bit 7 to their
  sprites. A background's dot is in 256 colours only where the second display's palette number has its top bit; the first
  display then has the upper four bits. That's from the games: four have pictures that need it, all with that bit, and
  one keeps its status line, in palette 0 of both, in 16 colours beside them. What it does when one display's background
  is off isn't known. Sprites don't look at the bit here, only at whether both displays have one there.
- King's backgrounds and the video are 256 dots across the whole picture, also when the HuC6270s have 341. That's from
  two games and a magazine's disc in that mode, whose borders and logos are only in the right place so. Which of two
  dots shows where one of the finer ones is across both isn't known.
- King's voices: the status at 53 has a voice's end whether or not its interrupt is on. One game leaves them off and
  waits for it.
- A sector is read as data if it starts with a data sector's sync pattern, whatever the contents call its track. A
  magazine's disc has two programs in tracks that are down as audio, and its menu starts one of them. That the PC Engine's
  own drive does the same is assumed.
- The PC-FX's drive reads at double speed, 150 sectors a second, always: what programs send with command 15 is all 0. A
  game's film needs about 94, and shows pictures before they've arrived at 75.
- How long the PC-FX's head takes to move isn't known: 0.16 s and up to 0.43 more across the whole disc, from what
  double-speed drives of 1994 took on average, 0.3 s. A game gives a limit: it reads 30 sectors from near the start with
  the head 24 mm away, and if that takes over 2.5 s its next read finds the first unfinished and it waits for ever.
- The interrupts' priorities can only be set while all of them are masked. That's from the BIOS's Photo CD player alone,
  which stays black otherwise.
- Photo CDs have only been tried with a made-up one of two pictures and one session: the player lists them, shows them
  and runs through them. The disc's last session is always said to be the first (the answer to DE 03 B0 is all 0), as no
  image kept here says where another starts. What the drive reads by isn't kept (15 sets it, 1A tells it): each sector's
  own header says where its data is, and 1A leaves out the page about sound that it's asked for.
- Drive command 01, back to the start, does nothing but succeed. One game sends it and stops for good if it's refused.
- King's registers, where a document and the games differ: the pages at 0F are bits 0, 4, 8 and 12 (the drive's,
  the backgrounds', the voices' and the video's: in five games those last two differ, and the video is always where
  bit 12 says), and the addresses of backgrounds 2 and 3 are at 28 to 2B.
- King's copies from the drive go round within a half of a page: a game's film goes on from there. So do the program's
  own reads and writes: a film's player reads a picture's header across the end of the upper half, and the BIOS's Photo CD
  player clears the lower half from 0x100 on, which leaves dots on the screen if that runs into the other. The video's fetches
  are taken to do the same. So does a background's picture: a game has one as big as a half that starts 0x2000 in.
  Whether the voices' do isn't known; they cross into the other half here.
- King's line interrupt ends when its status is read. A document has it end when the interrupt is turned off and on
  again, but a game turns it on with a handler that only reads the status, and would never leave that handler.
- The PC-FX's sound: how loud the tones, voices and music are against each other, that the levels of 0 to 63 are
  linear, that a voice stops at its limits, and what its smoothing does between two samples. The offsets into the
  colours have 8 bits, not the 7 a document gives: the BIOS's logo has its own at 256.
- The HuC6271's video, whose format no document found gives. It was worked out from the BIOS's opening, whose 450
  coded strips and 15 of runs all decode to exactly their end. Inferred: a few of the long codes, which follow from
  the order of the rest and were hardly or never seen; that the scale is for all but the level of a colour; how
  the scaled tables round; that the drawn strip is the one handed over 16 lines before; that colour 0 of the runs is
  see-through. Games also leave blocks out, with a code the BIOS never has: what
  shows there is taken to be see-through, and the levels to go on after it from before. Its registers 204 to 214 do nothing here. Two games' films look dim, and are stored so:
  another's are bright with the same tables and scale. A strip whose codes go on past its end isn't shown. What the
  chip shows of one isn't known.
