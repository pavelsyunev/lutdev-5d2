# lutdev for the Canon EOS 5D Mark II (1.0.1)

[Русская версия](README_RU.md)

A Magic Lantern module that puts your own 3D LUT (`.cube`), a Pixelmator Pro Fade, a fine film grain and a film-scan frame into every JPEG L, inside the camera, before the camera writes it. When the card lamp goes off, the photo on the card has your look, at full size, with Canon's EXIF and thumbnail.

## What it looks like

### The menu

![lutdev's items on the Shoot tab of the Magic Lantern menu](docs/img/menu.png)

Six items on the **Shoot** tab of the Magic Lantern menu (trash button). What they say at the moment of the shutter is what that photo gets. The **Picture Style** button on the shooting screen steps through the LUTs.

### The cell on the shooting screen

![The cell: LUT name, G B F H, progress, dots, wait](docs/img/cell.png)

While photos are processed (the red card lamp is on, 20-50 s a photo), the cell shows the progress and one dot for each photo still waiting. You can keep shooting: Canon's buffer holds four.

### Before and after

The same frame (IMG_9942, a view from a window): Canon's JPEG with the LUT off, then Portra 400 S and Ilford HP5 Plus 400, each with Fade, grain, border and halation, run through lutdev's engine on a computer exactly as the camera does it.

| Canon, LUT off | Portra 400 S | Ilford HP5 Plus 400 |
| --- | --- | --- |
| ![Canon JPEG, LUT off](docs/img/window_canon.jpg) | ![Portra 400 S](docs/img/window_portra400s.jpg) | ![Ilford HP5 Plus 400](docs/img/window_hp5.jpg) |

### Straight from the camera

Ilford HP5 Plus 400 with Fade, grain, border and halation, as the camera wrote them (scaled to 1600 px):

| | |
| --- | --- |
| ![IMG_9910](docs/img/hp5_9910.jpg) | ![IMG_9913](docs/img/hp5_9913.jpg) |
| ![IMG_9915](docs/img/hp5_9915.jpg) | ![IMG_9938](docs/img/hp5_9938.jpg) |

At 100 %: the film-scan border with its soft, slightly uneven edge and the grain in a flat sky (left); detail stays sharp under the grain (right).

| | |
| --- | --- |
| ![Border and grain at 100 %](docs/img/crop_border_grain.jpg) | ![Detail at 100 %](docs/img/crop_detail.jpg) |

## Install

Download `lutdev-5D2-1.0.1.zip` from [Releases](../../releases). It holds `card/` laid out as the card root: `ML/modules/lutdev.mo`, `ML/SETTINGS/lutdev.en` and `ML/LUTS/` with Portra 400 S, Ilford Delta 400, Ilford HP5 Plus 400 and `FADE.CUB`. Copy the files one by one into the `ML` folder of a card with Magic Lantern `2025-06-20.5D2.212` (do not drag the whole `ML` folder: Finder would replace Magic Lantern). Canon EOS 5D Mark II, firmware 2.1.2, JPEG L, Picture Style Standard.

LUTs in `luts/`: `PORTRA4S.CUB` (card name `2PORTRA.CUB`), `DELTA400.CUB` (`5DELTA.CUB`), `HP5PLUS.CUB` (`6HP5.CUB`), all CC BY-SA 4.0 with credits inside; `FADE.CUB` is Pixelmator Pro's Fade at 95%, exported as a LUT.

## How

Canon develops a shot into YUV 4:2:2 in memory (U Y0 V Y1, chroma signed; top half at 0x5CAFCE80, bottom half at 0x5E000000, pitch 11232) and hands it to its hardware JPEG encoder through `sdfExecuteYuvToJpegPath` (/F at ROM FF888884, the top half's address in r0, the size in r3, 0 = L; /R at FF8867A0 with the bottom half's). `module/ld_direct.c` hooks both with ML's `patch_hook_function` (only on a 5D Mark II 2.1.2 with the expected instructions) and holds Canon's task at /F while `module/lutdev.c` (`ld_direct_work`) puts the LUT, frame and grain into the picture in place with `engine/ld_yuv.c` (`ld_yuv_span2`: keys in Y/Cb/Cr, a colour cache of 4096 results, runs without per-pixel frame or grain tests; byte-identical to the reference). Then Canon encodes and writes the photo, thumbnail included. 20-30 s a photo alone with grain and frame on the camera's ARM946 (about 156 MHz), 35-55 s each in a series while Canon develops the next one (beta 20 log: 57 photos, median 40 s); 1.5 s without a LUT. Canon is never held longer than 120 s; anything unexpected leaves the photo as shot. Found with ten debug builds: notes in `research/jpcore_5d2.md`, their code in `research/spy/`.

## 1.0.1

- **Halation reworked.** Beta 27's glow (light above 0.75 of white, on a 32 px grid) was too wide and too weak to see: under 0.1 % of a frame changed by more than 2 levels. Now it comes from near-clipped light only and lies as a dense warm line right along the edge where that light meets something dark (a window frame against the sky, people against a sunset, a lamp at night), with a faint tail; nothing on the light itself or on what is already bright, nothing on daylight frames without clipped light.
- `HALATION_AMOUNT` is 0-100, 50 medium (default), 100 strong; `HALATION_FROM` 80. A card with beta 27's defaults 30 / 75 gets 50 / 80; values of your own stay.
- Tests: simulator 102 checks (two new ones for the settings), hooks 19, engine identical to the reference.

## 1.0.0

The first release: beta 27b as tested in the field (photos IMG_9883-9952), from here on versions 1.x.y.

- Version in the log (`lutdev 1.0.0 started: ...`) and in the LUT menu's second help line; `LD_VERSION` in `module/lutdev.c`.
- `SCAN_TARGET` default 5 (beta 27: 7), the value chosen on the camera.
- Portra 400 S (`luts/PORTRA4S.CUB`, `2PORTRA.CUB` on the card) made anew from six RAW+JPEG L pairs (`tools/canon/`): Canon's JPEG (Standard) is undone to scene light by a measured curve and matrix (Canon puts white 3.14 stops over mid grey, beta 27's LUT assumed 2.47), then spektrafilm's Portra 400 on Portra Endura, then moved toward the input in Oklab (lightness 50%, colour 70%) for open shadows. Grey 32/64/128/255 -> 25/57/127/235 (beta 27's: 17/41/128/209). Made for Picture Style Standard, contrast 0, Auto Lighting Optimizer off (C.Fn II-4).
- Card LUTs in the package: Portra 400 S, Ilford Delta 400, Ilford HP5 Plus 400, FADE.CUB.
- Checked in the field: the first shot after start-up is logged with its number (27b).

## Beta 27

- Halation (`engine/ld_glow.c`, menu Halation, H box; reworked in 1.0.1): before the LUT, every pixel of every second row is measured. Each 4 x 4 px cell gets its source, ((light - `HALATION_FROM`) / (1 - `HALATION_FROM`))^2 with `HALATION_FROM` 0.80 linear, so only near-clipped light counts. Three spreads, mixed 0.6 / 0.32 / 0.08: one [1 2 1] pass on the 4 px grid (about 3 px), two and 28 passes on an 8 px grid (about 8 and 30 px). Each pixel takes the mix less its own source, times how dark it is (nothing from 0.8 of white up), times `HALATION_AMOUNT` / 25 (50 medium, 100 strong), tinted 1 / 0.42 / 0.15, added in linear light. The result: a dense warm line right along the edge where clipped light meets dark, as on film; daylight frames without clipped light stay as they are. About 2 MB of memory a photo; without it the photo goes without halation and scan exposure, and the log says so.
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
sh sim/run_sim.sh                                # lutdev.c on the desktop: 102 checks
cc -DLD_DIRECT_TEST -Isim -Imodule -pthread sim/direct_test.c module/ld_direct.c   # the hooks: 19 checks
cc -O2 -DLD_YUV_REF -Iengine sim/yuv_eq.c engine/ld_yuv.c engine/ld_lut.c engine/ld_frame.c -lm   # engine vs reference: a.out test/data/WARMTEST.CUB 1024 640
```

`tools/arm9_cyc.py` (with `tools/arm9_cyc.sh`) is a rough ARM946E-S cycle model over qemu-arm traces; `tools/make_test_data.py` writes the test LUTs (`test/data`). `LD_DIAG=1 ./build.sh` builds a diagnostic module that logs Canon's encoder calls.

User guide (Russian): `README_RU.md`. GPL v2. Not affiliated with Canon Inc. No warranty.

`lutdev.mo` SHA-256: `13c0e0bd1c9cf941d567af4411850a67fb92c6230b704d6b5c1099d6732e5991`
