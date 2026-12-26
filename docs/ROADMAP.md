# Roadmap

arqAMI emulates Commodore's Amigas in one core, the machine being a setting: A500, A500+, A600, A1200, CDTV and
CD32. Each milestone is done when the hardware tests for its chips pass, or their failures are listed here, and
every game of its kind starts and answers input.

## 1. The A500 and floppies

- [x] The 68000 (Arqulators') running Kickstart from memory
- [x] .adf images as the cells a drive reads (Arqulators, `floppy/`)
- [x] .ipf images: weak cells, long tracks, cells of uneven length
- [x] The two 8520 CIAs (Arqulators, `io/cia`): timers, the clocks, the serial port the keyboard uses
- [x] Agnus: each colour clock of a line given to refresh, disk, sound, sprites, bitplanes, copper, blitter or
      the CPU, which runs the others on while it waits
- [x] The copper; the blitter's copies, fills and lines at their real length
- [x] Denise: bitplanes, dual playfield, HAM, half-bright, sprites, collisions, a colour clock at a time
- [x] Paula: four sound channels and their modulation, interrupts, the disk's DMA, sync and bit clock, the
      potentiometer lines
- [x] Kickstart 1.3 to its insert-disk screen
- [ ] The chips' timing against tests with pictures from real machines (CIA, Agnus, Denise and Paula)
  - [x] The beam's registers, short and long fields, the copper's waits, the CIAs' clocks and alarms
  - [x] When the 68000 sees an interrupt, for each instruction. Left: one of the beam's 12 tables of values is 2 low
    throughout, and a trap or two sees an interrupt a row early
  - [x] The blitter: its slots for each set of channels, lines, its interrupt and busy flag. Left: a few rows of copies
    that use C and write D, and what a line of a width other than two words draws
  - [x] The 68000's trace exception, and what an address error saves
  - [x] Bitplane and sprite fetches, and the display window. Left: a sprite's registers written within a few clocks of
    its own fetch, one collision test, and window edges no beam position meets
  - [x] Sound
- [ ] Speed: only what changes worked out for each colour clock
- [x] Writing to disks, what's written kept beside the saves
- [x] Four drives, each past the first with the game's next disk in it
- [x] Joysticks, mouse, keyboard, the on-screen keyboard (arqZ80's, shared)
- [x] Disk swapping and playlists (arqMSX's, shared)
- [x] The memory expansion as an option, for early games that only start without it
- [ ] The machine a game needs, by a table of hashes

## 2. The A500+, A600 and A1200

- [x] The A500+ and A600 to their insert-disk screens (Kickstart 2.04, 2.05 and 3.1), and games on them
- [x] ECS: Agnus's megabyte, big blits and the copper's reach; Denise's super-high resolution, window and border
- [x] ECS: switching between 50 and 60 Hz
- [ ] ECS: programmable timings
- [x] The battery clock of the A500+ and of the A500's memory expansion
- [x] AGA: 8 bitplanes, 256 colours of 24 bits, HAM8, wide fetches, 64-dot sprites, lines doubled, against photos of an A1200
- [x] The 68EC020 (Arqulators): its instructions, cache and the bus of an A1200. How long its ROM takes is a guess
- [x] The A1200 at full speed on the slowest handheld, the picture drawn on a second core. Left: single frames over 20 ms
- [ ] The left edge of a sprite at a line's first bitplane word, which photos of every model have a dot or two sooner
- [x] Gayle's IDE port, and fast memory on an expansion board
- [ ] The battery clock

## 3. Hard-disk games

- [x] .lha archives (Arqulators, `disc/`)
- [x] A disk made in memory from the archive and booted from the machine's own IDE port with Kickstart's
      driver. WHDLoad itself is read from the system folder and never shipped
- [x] A game's own options, from its icon
- [x] What a game writes, in the save states and kept with the saves
- [x] An archive's other programs, such as a game's separate setup, in the frontend's disk control
- [ ] More than 8 MB of memory, which the largest installs ask for

## 4. CD32 and CDTV

- [x] Akiko: its chunky-to-planar register, the CD drive and the saved memory, as the machine's own ROM uses them.
  How long the drive takes to seek and to answer, and how loud its sound is beside Paula's, are guesses
- [x] The CD32's pads
- [x] The CDTV's DMAC, drive, kept memory and extended ROM, as its own driver uses them, with the same guesses
- [ ] The CDTV's memory cards
- [x] CD images and CD audio (Arqulators, `disc/`)

## How the hardware is decided

As Arqulators' docs/STRUCTURE.md says: the makers' manuals first, then tests on the hardware. What isn't
settled is in the comments of the part it's about.
