# lutdev for the Canon EOS 5D Mark II (1.0.3)

A Magic Lantern module that puts your own 3D LUT (`.cube`), a Pixelmator Pro Fade, a fine film grain and a film-scan frame into every JPEG L, inside the camera, before the camera writes it. When the card lamp goes off, the photo on the card has your look, at full size, with Canon's EXIF and thumbnail.

## How

Canon develops a shot into YUV 4:2:2 in memory (U Y0 V Y1, chroma signed; top half at 0x5CAFCE80, bottom half at 0x5E000000, pitch 11232) and hands it to its hardware JPEG encoder through `sdfExecuteYuvToJpegPath` (/F at ROM FF888884, the top half's address in r0, the size in r3, 0 = L; /R at FF8867A0 with the bottom half's). `module/ld_direct.c` hooks both with ML's `patch_hook_function` (only on a 5D Mark II 2.1.2 with the expected instructions) and holds Canon's task at /F while `module/lutdev.c` (`ld_direct_work`) puts the LUT, frame and grain into the picture in place with `engine/ld_yuv.c` (`ld_yuv_span2`: keys in Y/Cb/Cr, a colour cache of 4096 results, runs without per-pixel frame or grain tests; byte-identical to the reference). Then Canon encodes and writes the photo, thumbnail included. 20-30 s a photo alone with grain and frame on the camera's ARM946 (about 156 MHz), 35-55 s each in a series while Canon develops the next one (beta 20 log: 57 photos, median 40 s); 1.5 s without a LUT. Canon is never held longer than 120 s; anything unexpected leaves the photo as shot. Found with ten debug builds: notes in `research/jpcore_5d2.md`, their code in `research/spy/`.

## The ceiling (after 1.0.3)

1.0.3 is about as fast as lutdev gets on this camera. What we looked into after it, and where it stops:

- **The CPU is the limit.** One ARM946E-S at about 160 MHz, 8 KB caches, about 200 ns a cache miss. With everything on, a photo is one pass over 21 M pixels (read, colour, grain, write) plus halation. After 1.0.3's colour cache the LUT lookups themselves are no longer the bulk: 0.8-3.2 M a daylight photo.
- **Coarser colour keys** (the lowest bit of Cb and Cr dropped before the cache): 36-81 % fewer lookups on six photos, but by instruction and cache-miss counts only 0.5-2 s a photo (3-8 %), the colour off by ΔE 0.2-0.8 on average (about 4 at most on rare saturated pixels) and no longer the same bytes as 1.0.3. Not taken.
- **DIGIC 4's own image hardware.** The firmware has memory-to-memory engines for copying (CPY), resizing (RSZ), rotation, histograms, JPEG decoding, a linear colour conversion with 8 coefficients (COL) and the Auto Lighting Optimizer's low-resolution brightness map ("Lucky"); the only colour table outside development is for playback (ImagePlayer). None of them does a 3D LUT. RSZ or Lucky could take at most the 2-4 s of halation, at the price of locking engines while Canon itself is working on the photo.
- **Canon's picture styles.** The one place the camera colours a picture in hardware, for free, is development through the picture style. A `.cube` inside a user picture style would save about 9 s a photo: grain, halation, frame and scan exposure would stay in software, and Fade turned out to be almost a plain tone curve per channel (ΔE 0.07 from the Pixelmator LUT on six photos). A read-only module (`research/psdump/`) read the style properties on the camera: a User Def. slot keeps only its base style and four sliders, the three 16.7 KB blocks for a style loaded from a computer are empty, and the colour of Canon's own styles sits in the firmware. Canon's style files are encrypted (one XOR key for `.pse` and `.pf2`); a 1.2 KB `.pf2` such as Emerald is too small for a 3D table, and the 434 KB `.pf3` size matches two 33^3 16-bit tables that cannot fit the 5D Mark II's slot. Loading any style needs EOS Utility 2, which no longer runs on current macOS. With no sure way in, only three slots and a computer needed to change looks, we stopped here.
- **The 5D Mark III** would not help much: DIGIC 5+'s "17 times" is Canon's image hardware, and Magic Lantern's developers found its general CPU about as fast as the 5D Mark II's.

So about 20-28 s a photo with everything on is where the 5D Mark II ends. Notes: `research/jpcore_5d2.md`.

## 1.0.3

The same photos, byte for byte, a third faster. A bench build (`LD_BENCH=1 ./build.sh`) measured the camera first: an ARM946E-S at about 160 MHz, 8 KB instruction and data caches, 4 KB TCMs that Canon uses, the picture and our buffers in cached RAM, a cache miss about 200 ns; the LUT pass took 80-85 % of a photo. So:

- **Rows coloured in place**, through the cached alias: no copies in and out (1.5-1.7 s a photo).
- **A colour cache of 8192 sets of two** (128 KB, the newer entry first) in place of 4096 of one (32 KB): a daylight frame with fine detail works out its LUT results 3.2 M times instead of 8.3 M.
- **The grain loop by hand in ARM code** (`engine/ld_yuv.c`, `yuv_run_g13_asm`): gcc kept half the loop's state on the stack; the common path now runs straight down without a taken branch. About a third cheaper than the C loop.

On the camera, singles with everything on: a window with a plant 41.7 s -> 28.1 s (-33 %), bare trees 43.9 s -> 24.7 s (-44 %). With the LUT alone (no Fade, grain, frame, halation) a photo takes about 9.5 s.

Tests: simulator 104, hooks 19, engine identical to the reference; the ARM build (asm included) identical to 1.0.2 on six full photos with three LUTs, with and without grain and frame, and the camera's own engine objects identical under qemu-arm.

## 1.0.2

- **Halation, faster, the same picture.** Every photo comes out byte for byte as in 1.0.1, with less work: each of the three grids is blended down to the row once (in the live 16 px columns only), so a pair only blends across, its place in each grid stepping by a constant; an 8 px stretch whose largest possible glow rounds to 0 is skipped; the colour step works the pair's chroma once and clamps by a table.
- Counted as ARM946 instructions (built as for the camera, run under qemu-arm) on three full photos from the card: 16 % fewer on a morning frame, 15 % on an HP5 frame, 31 % on a night frame with many lamps. On the camera that should be about 4.0 s instead of 4.8 for the morning frame alone and about a third less halation time at night; the log's `(halation ... s)` will show it.
- Tests: simulator 104, hooks 19, engine identical to the reference; halation output identical to 1.0.1 on five photos from the card, and the ARM build identical to the host.

## 1.0.1

- **Halation reworked.** Beta 27's glow (light above 0.75 of white, on a 32 px grid) was too wide and too weak to see: under 0.1 % of a frame changed by more than 2 levels. Now it comes from near-clipped light only and lies as a dense warm line right along the edge where that light meets something dark (a window frame against the sky, people against a sunset, a lamp at night), with a faint tail; nothing on the light itself or on what is already bright, nothing on daylight frames without clipped light.
- `HALATION_AMOUNT` is 0-100, 50 medium (default), 100 strong; `HALATION_FROM` 80. A card with beta 27's defaults 30 / 75 gets 50 / 80; values of your own stay.
- **Light on memory.** Halation now takes about 170 KB a photo instead of 2 MB: only its 16 px grid (the wide tail) is kept whole; the 4 px and 8 px grids roll down the picture with the colouring and are measured again from the rows just ahead, which are still as shot. The edge and its first 8 px are byte for byte what the first 1.0.1 build gave; the tail moved to a 16 px grid and is within a few per cent. If even that memory is missing, the photo goes without halation and scan exposure, and the log says so.
- The log gives halation's own time: `photo IMG_nnnn: ..., 24.6 s (halation 1.2 s)`. First morning on the camera (24 photos, Portra 400 S, HP5, Delta): every photo done, none short of memory; 29-55 s a photo, of it halation 5-15 s (5 s alone, 7-15 s in a series while Canon develops the next one).
- Tests: simulator 104 checks (two for the settings, two for the log and the memory), hooks 19, engine identical to the reference; the halation's 4 px and 8 px grids identical to the whole-grid build on three photos, on the host and as ARM946 code under qemu-arm.

## 1.0.0

The first release: beta 27b as tested in the field (photos IMG_9883-9952), from here on versions 1.x.y.

- Version in the log (`lutdev 1.0.0 started: ...`) and in the LUT menu's second help line; `LD_VERSION` in `module/lutdev.c`.
- `SCAN_TARGET` default 5 (beta 27: 7), the value chosen on the camera.
- Portra 400 S (`luts/PORTRA4S.CUB`, `2PORTRA.CUB` on the card) made anew from six RAW+JPEG L pairs (`tools/canon/`): Canon's JPEG (Standard) is undone to scene light by a measured curve and matrix (Canon puts white 3.14 stops over mid grey, beta 27's LUT assumed 2.47), then spektrafilm's Portra 400 on Portra Endura, then moved toward the input in Oklab (lightness 50%, colour 70%) for open shadows. Grey 32/64/128/255 -> 25/57/127/235 (beta 27's: 17/41/128/209). Made for Picture Style Standard, contrast 0, Auto Lighting Optimizer off (C.Fn II-4).
- Card LUTs in the package: Portra 400 S, Ilford Delta 400, Ilford HP5 Plus 400, FADE.CUB.
- Checked in the field: the first shot after start-up is logged with its number (27b).

## Beta 27

- Halation (`engine/ld_glow.c`, menu Halation, H box; reworked in 1.0.1): before the LUT, every pixel of every second row is measured. Each 4 x 4 px cell gets its source, ((light - `HALATION_FROM`) / (1 - `HALATION_FROM`))^2 with `HALATION_FROM` 0.80 linear, so only near-clipped light counts. Three spreads, mixed 0.6 / 0.32 / 0.08: one [1 2 1] pass on the 4 px grid (about 3 px), two passes on an 8 px grid (about 8 px) and seven on a 16 px grid (about 30 px). Each pixel takes the mix less its own source, times how dark it is (nothing from 0.8 of white up), times `HALATION_AMOUNT` / 25 (50 medium, 100 strong), tinted 1 / 0.42 / 0.15, added in linear light. The result: a dense warm line right along the edge where clipped light meets dark, as on film; daylight frames without clipped light stay as they are. About 170 KB of memory a photo: the 16 px grid is kept whole, the 4 px and 8 px grids roll down with the colouring (16 rows each), measured again from the rows ahead where the 16 px grid saw light. Without the memory the photo goes without halation and scan exposure, and the log says so; with halation on, the log gives its time, `(halation 1.2 s)`.
- Scan exposure (menu): the same pass gives the frame's log-average light; a frame darker than `SCAN_TARGET` (0.07) is raised by up to `SCAN_MAX` (1.0 stop), highlights rolled off from 0.7 rather than clipped, never darkened. Done by remapping the LUT's 3x256 input index tables (`ld_glow_expose_lut`), so no cost a pixel. Integer only: tables from `tools/gen_glow_tab.py`.
- Cell: G B F H in a row; under G the progress as a plain number 0..100; the dots right of it; boxes 25 px high. Box text in Terminus Bold 20 (`FONT_MONO_20`), placed by its ink (rows 2..14 of `term20.rbf`), 4 px clear of the frame above and below; Sans 23 placed by its cell sat on the top edge (27b).
- A photo whose /F call comes before its shot was noted (the UI task busy loading a LUT, or a shot right after start-up) is logged with its file number, the one after the newest noted (27b; it was logged as a bare `photo:`).
- Flicker: `CBR_KEYPRESS_RAW` gives a semaphore on GMT_OLC_INFO_CHANGED (59 on the 5D2), which Canon sends as it redraws; the UI task waits on it (10 ms timeout) while photos are in hand and puts the cell back at once.
- LUTs (`luts/`): `PORTRA4S.CUB`, spektrafilm Kodak Portra 400 on Portra Endura, sRGB to sRGB, 33^3; `DELTA400.CUB`, Pat David's Ilford Delta 400 (G'MIC, 13^3). spektrafilm has no black-and-white stocks. Both CC BY-SA 4.0, credited inside.

## Beta 26

- The cell on one left edge (the boxes'): the LUT's name, G and the first dot.
- Four dots at most (the camera says busy at the fifth shot); with four waiting a red "wait" after them.

## Beta 25

- The dots 8 px below the boxes (4 looked joined on the camera's screen), drawn row by row with bmp_fill (`ld_dot`) instead of ML's fill_circle.

## Beta 24

- `FRAME_MIN` (default 6 px, `ld_frame_cfg.thin`): after the shift each side's edge is lifted by a smooth maximum to at least FRAME_MIN + half the soft ramp, so solid black never gets thinner than 6 px and no side vanishes (0: as in betas 21-23).

## Beta 23

- The dots start under G, from its left edge (beta 22 centred the row in the cell, so it began under B); 18 px apart.

## Beta 22

- The frame's edge nearly straight and slightly blurred, as on a scan: `FRAME_ROUGH` default 1 (a LUTDEV.CFG without `FRAME_SOFT` that has 4 or 5 gets 1), new `FRAME_SOFT` (default 12 px: the whole ramp from black to picture; `ld_frame_cfg.soft`, 1..50, 0 = the old 5).
- The cell's boxes read G (grain), B (border: the frame), F (fade); before: G, F, M.

## Beta 21

- One note a shot (`ld_note_shot`), taken as the file number steps: LUT, Grain, Frame, Fade and the JPEG size of that moment (`pic_quality`; RAW alone makes no encoder call and is not noted). `ld_direct.c` now offers every /F call with its size code (`want(size)`), from any context, before it decides; `ld_direct_want` takes the oldest note under `cli()`. A photo gets the LUT it was shot with (beta 20 read the menu when Canon reached the photo, so a LUT switched while photos waited in Canon's buffer went to them too). A note of another size than the call's means out of step: the notes are dropped and the photo goes by the menu, as before; a call with no note waiting makes the next note be skipped. Notes left over are dropped once Canon is idle (1.5 s, or 10 s with a note waiting).
- Dots in the cell, one a photo not yet done (the one in hand first): grey for a black-and-white LUT (`ld_lut_is_mono`: every node's chroma within 3 levels; found once per LUT while idle, `ld_mono_step`), yellow for colour; five, then "+". Repainted with the progress, slot by slot.
- The frame sits off centre as on a scan (`FRAME_SHIFT`, default 30 px; `fr_shift`: -m..m, more often far from 0): one side wider, the other thinner or gone. Defaults now `FRAME_W=30`, `FRAME_ROUGH=5`; a LUTDEV.CFG without `FRAME_SHIFT` that still has the old defaults 6 and 4 gets the new ones. The frame's seed is the photo's own file number.
- Log: `photo IMG_nnnn: ...`, and `series: N photos, up to M waiting at once` after a series.

## Beta 20

- The cell: Canon clears it about 4 times a second while a photo is in hand (diag 2: 108 times in 28 s). Its pixels are kept and copied straight back into the bitmap within 10 ms (`ld_cell_save`, `ld_cell_restore`) instead of drawing it again.
- JPEG L only, for good (M and S are not wanted). Diag 2 (EDMAC 13 at /R, the top half's transfer): for M and S Canon develops the full 5616x3744 picture too and scales it on the way to the encoder; the read starts 2 rows + 4 px (M, 5610 px wide) or 16 rows + 24 px (S, 5568 px) into the top half and takes 1872 rows (rows overlap the halves). M and S would take as long as L, so they stay as shot.

## Beta 19

- Fade: menu Fade OFF/ON, `ML/LUTS/FADE.CUB` (Pixelmator Pro: Fade alone, Export Adjustments as LUT), any size that fits memory (Pixelmator exports 35^3). Folded into the chosen LUT's nodes as it is read (`ld_cube_parse_post`, `ld_post_apply`: tetrahedral, float), in the UI task while the camera is idle: no time per photo. Folding at 33 nodes: 0.03 levels mean, 0.6 max. The cell has four boxes: G, F, M (Fade), progress.

## Beta 18

- JPEG L, M and S, Fine and Normal: the diagnostic build (`LD_DIAG=1`) showed r3 = 0, 1, 2 for L, M, S (Fine and Normal alike), the size table at +0x58, +0x60, +0x78 (4080x2720, 2784x1856), both halves at the same addresses as L. The cell is not drawn on the sensor-cleaning screen (`sensor_cleaning`, `ml_shutdown_requested`).

## Beta 17

- The cell no longer blinks while the lamp is on: when only the progress changes, only its box is repainted, the number printed over the old one with its background (`ld_pct_box`). Progress in steps of 10%.

## Beta 16

- The background developer of betas 1-15 is gone (its JPEG decoder and encoder, the queue on the card, the screen preview, the palette cover, the LED): 41 KB instead of 112. Beta 14 is the last with it.
- One cell on the shooting screen (`CELL_X/Y/W/H`, default 475, 119, 210, 85): the LUT's name, then three boxes side by side: G and F (green on, grey off) and the progress over every photo shot since the camera was idle (an empty grey box when there is none).
- Menu: LUT, Grain, Frame. Picture Style switches the LUT. Keys of the old developer in `LUTDEV.CFG` are dropped at the first start.

## Build and test

```
./build.sh /path/to/magiclantern_simplified      # at ed3e7c0: card/ML/modules/lutdev.mo
sh sim/run_sim.sh                                # lutdev.c on the desktop: 104 checks
cc -DLD_DIRECT_TEST -Isim -Imodule -pthread sim/direct_test.c module/ld_direct.c   # the hooks: 19 checks
cc -O2 -DLD_YUV_REF -Iengine sim/yuv_eq.c engine/ld_yuv.c engine/ld_lut.c engine/ld_frame.c -lm   # engine vs reference: a.out test/data/WARMTEST.CUB 1024 640
```

`tools/arm9_cyc.py` (with `tools/arm9_cyc.sh`) is a rough ARM946E-S cycle model over qemu-arm traces; `tools/make_test_data.py` writes the test LUTs (`test/data`). `LD_DIAG=1 ./build.sh` builds a diagnostic module that logs Canon's encoder calls; `LD_BENCH=1 ./build.sh` a bench module that reads the CPU's CP15 registers and times its caches and memory once after start, and logs each photo's steps.

User guide (Russian): `README_RU.md`. GPL v2. Not affiliated with Canon Inc. No warranty.

`lutdev.mo` SHA-256: `f5ed47932d29cd5d224789635e93b425b58b68b9d8329b4fe75f4ee756f898ab`
