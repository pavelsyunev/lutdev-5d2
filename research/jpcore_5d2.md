# Hardware JPEG on the 5D Mark II: first look at the firmware

Firmware 2.1.2, ROM1.BIN from the owner's camera (16 MB dump, two identical
8 MB halves; code runs at 0xFF800000, so offset 0x0xxxxx = 0xFF8xxxxx and also
0xFF0xxxxx). Addresses below are 0xFF8xxxxx. Forum posts use the mirror, e.g.
dfort's TTL_RegisterCBR 0xFF258E70 = 0xFFA58E70 here.

## Canon's still-JPEG encoder path

Source file name in the ROM: `DevelopPath\TwoInTwoOutJpegPath.c`, log tag `[TTJ]`.
It is the DIGIC 4 twin of the 5D3's `TwoInTwoOutLosslessPath` (`[TTL]`),
which Magic Lantern already drives on DIGIC 5 (modules/silent/lossless.c).

| Address | What (from its log strings) |
|:--|:--|
| FFA58C34 | Path_ChangeCBR |
| FFA58CE0 | Init (TakeSemaphore) |
| FFA58E70 | RegisterTwoInTwoOutJpegPathCompleteCBR |
| FFA58FC4 | UnregisterTwoInTwoOutJpegPathCompleteCBR |
| FFA59048 | UnLockEngineResources |
| FFA590A4 | stop: STOP RD1/RD2/WR1/WR2 |
| FFA591A8 | Start JPCORE |
| FFA59340..FFA593F8 | Write2/Write1/Read2/Read1 complete CBRs (EDMAC) |
| FFA59430 | JpCoreCompleteCBR |
| FFA59480 | JpCoreErrorCBR |
| FFA594C4 | start: START RD1/RD2/WR1/WR2, checks LuckyEnable, SamplePrecision |
| FFA59B0C | LockEngineResources |
| FFA59B58 | set up path (DM_INFO, F/NRES/LCLK) |
| FFA59DCC | GetPathResources |
| FFA59EAC | ReleasePathResources |

Argument block in RAM: 0x2AB90 (same role as TTL_Args). Shooting state: 0x369C.

## Callers

- FF888884 `sdfExecuteYuvToJpegPath(yuv?, ?, out?, picture_size, cbr_arg)`:
  picks width/height for the picture size (L/M/S/RAW+...), quality from
  FF88B960 ("Multistage PictureQuality"), finds objects LUCKY_ANGEL,
  ENABLE_FLAG, VARIABLE_DATA, stores r0 at args+0x54, r1 at +0x6C, r2 at +0x84,
  then FFA59038, FFA59DCC (resources), FFA58E70 (CBR), FFA59E3C (start).
- FF88AA40 `sdsYuvToJpegCompression` (a stage of Canon's develop state machine)
  calls it with buffers from the state at 0x369C (+0x50, +0x58, +0x48).
- FF889070 `ProcessTwoInTwoOutJpegPath(J)` / FF888C8C `(R)`: Mem1ToJpeg and the
  RAW (lossless CR2) variant of the same engine.

## Decoder

Playback has its own hardware JPEG decode: `[IMPD] StartJpegDecoding`,
`DEC RequestDecodeJpeg` (around FFA3B118..FFA3B518, FF988848..FF98BB78),
plus MJPEG decode/resize/rotate paths. Not explored yet.

## What is not known

- Exact meaning of the args block fields for lossy YUV 4:2:2 input
  (EDMAC connections, slice layout, quantisation / quality selection).
- Whether the path can run outside Canon's shooting job (resource lock list,
  JPCORE firmware loaded for the right mode: `JpCoreFirm`).
- Whether an encode can be split into horizontal bands (memory: a full
  5616x3744 YUV 4:2:2 frame is 42 MB, must come from shoot memory).
- QEMU almost certainly does not emulate JPCORE: tests run on the camera.

## Next experiment (if pursued)

1. Log Canon's own call: a debug build that hooks FF888884 / FFA594C4 and
   dumps the 0x2AB90 block and the EDMAC registers for one L Fine shot.
2. Replay it from a module on a test YUV buffer (small first, e.g. 640x480),
   lossless.c as the template.

## Spy build 1 (lutdev SPY 1, from beta 14)

`LD_SPY=1 ./build.sh ...` builds lutdev with module/ld_spy.c (card_spy/).
Hooks (patch_hook_function, cache lock, RAM only), 11 on firmware 2.1.2:
sdfExecuteYuvToJpegPath F/R, TTJ start / JpCoreCompleteCBR / JpCoreErrorCBR,
SDS overrun A/B, sdsYuvToJpegCompression F/R, sdsYuvToJpegComplete F/R,
sdsYuvToDcfCompression, DISP jpeg F. Logs r0-r3, two stack args, lr, CPSR,
Canon's state 0x369C or the TTJ block (0xC0 bytes) to ML/LOGS/LUTSPY.LOG.
Delay test at the first sdfExecuteYuvToJpegPath of each photo: 0, 1, 5, 20 s
(never in an interrupt); at the first wait of 5 s or more it saves 1 MB from
r0 and from r1 (the encoder's two inputs) to SPY_RD1.BIN, SPY_RD2.BIN.
Desktop test: sim/spy_test.c (15 checks). Resident size 106 KB; the ring
(64 events) is on the heap.

## Spy 1 results (owner's camera, 5 photos, JPEG L Fine)

- Hooks: 11 of 13 on; sdsYuvToJpegComplete/F and sdsYuvToDcfCompression
  failed with E_PATCH_CACHE_COLLISION (0x10). No error on the camera.
- Main photo: stage sdsYuvToJpegCompression/F gets two events, 0x80000003
  then 0x80000000 (sets state +0x38 and +0x34); only then
  sdfExecuteYuvToJpegPath/F(r0 = 0x5CAFCE80 YUV, r1 = 0, r2 = output
  memSuite, r3 = 0 = L) runs, so the YUV is complete at that point.
  The YUV address was the same on all 5 photos.
- TTJ block 0x2AB90 for the main photo: +0x36 width 0x15F0 (5616),
  +0x38 height 0x0EA0 (3744), +0x40 = 8 (Fine), RD1 chan 0x0D conn 0x10
  addr +0x54 = 0x5CAFCE80, WR1 chan 4 conn 5 memSuite +0x84,
  WR2 chan 0x11 conn 3 addr +0x9C = 0x41F10000.
- Encoder time: TTJ start to JpCoreCompleteCBR 138-159 ms for the full
  21 MP photo; CBR r1 = JPEG size (5.8-6.2 MB).
- Then a 160x120 encode (block 0x2AA70, from FFA59BD8) reads RD1 =
  0x41F10000, i.e. the main encode's WR2: the EXIF thumbnail is made from
  the same YUV as the photo (an in-place LUT would reach it too).
- Waits of 1, 5 and 20 s before the main encode: Canon simply waited,
  no overrun callback, no error; the photo was written normally.
- YUV format (SPY_RD1.BIN): pitch 11232 = 5616 x 2, bytes U Y V Y,
  U and V signed (0 = grey). Range not yet known (the dumped top rows
  were dark, Y 0..29).

## Spy build 2 (path B prototype)

`LD_SPY=1 ./build.sh` now builds the prototype: at sdfExecuteYuvToJpegPath/F
(JPEG L only, size from the table at state +0xA8), the hook hands Canon's
YUV to our task (lutdev_spy) and waits (up to 120 s). Photo 1 after start-up
is left as it is and 1 MB of its middle rows goes to SPY_MID.BIN; from
photo 2 on, ld_inplace (lutdev.c) runs engine/ld_yuv.c over the whole
picture through the cached alias (address & ~0x40000000), with
sync_caches() before and after. Background develop (q_add) is off in this
build. engine/ld_yuv.c matches a float64 tetrahedral reference within
0.5 level mean, 1.8 max (WARMTEST, SMALL17, IDENT33). Desktop test:
sim/spy_test.c (12 checks). Resident size 108 KB.

## Spy 2 results (owner's camera, 6 photos, LUT "Kodak Portra400", grain and frame off)

- The LUT went in before Canon's encoder on photos 2-6: Canon waited 27-30 s
  each, no error; photos written normally, with the LUT.
- SPY_MID.BIN (photo 1) vs the photo's JPEG: the buffer holds the JPEG's
  own Y, Cb, Cr (mean difference under 1 level, full range 0-255).
- Defect: the last ~90 rows were not processed. Canon keeps the bottom half
  of the picture (rows 1872-3743) apart: memory rows past 1871 of the top
  block are not picture. A bottom half at 0x5E000000 (r0 of
  sdfExecuteYuvToJpegPath/R on every photo) predicts exactly 90.0 rows
  left out, as seen.
- Time 27.2-29.5 s for the LUT, done through the cached alias with byte
  loads and stores.

## Spy build 3

- ld_inplace(top, bottom, w, h): rows < h/2 at top, the rest at the bottom
  half, which is taken from /R's r0 of the photo before (checked to lie
  past the top half, else one block). Photo 1: SPY_BOT.BIN = 1 MB from
  0x5E000000, to check against the JPEG's rows 1872+.
- The picture is read and written through its uncached address in 2 KB
  pieces (memcpy bursts) into cached memory; no cache maintenance needed.
- engine/ld_yuv.c ld_yuv_span: one 32-bit load and store per pixel pair,
  the colour conversion, LUT, frame (ld_frame_weight, new) and grain fused;
  byte-identical to the first version (ld_yuv_rows_ref, LD_YUV_REF) with
  and without frame and grain, whole rows and 300-pair pieces, 1024x768
  and 5616x3744. qemu-arm: 82 instructions a pixel against 97 (no frame,
  no grain).
- After each photo (sdsYuvToJpegComplete/R) the encoder's read DMA
  (channel 13: address, xa/xb/ya/yb/xn/yn, offsets, total) is logged.
- Resident size 111 KB (limit about 116 KB).

## Spy 3 results (5 photos, Portra400 + grain + frame)

- No band: the bottom half is at 0x5E000000. Confirmed three ways: /R's r0,
  the encoder's read DMA (channel 13 after the photo: address 0x1E000000,
  21026304 bytes = 1872 rows, 13 x 864 bytes a row in 8-row strips, i.e.
  one half per transfer), and SPY_BOT.BIN matching the JPEG's rows 1872+.
- LUT + grain + frame: 29.5-33.2 s (no faster than spy 2 without grain and
  frame). With grain the JPEG is 8.8-9.9 MB (6.1-7.1 MB without).
- Playback right after a shot: Canon shows "busy" and the previous photo,
  and does not move to the new one by itself when it is written.

## Spy build 4: timing

Photo 1: ld_bench (memory: uncached and cached, read and read+write of
half a picture; LUT alone in fast memory over half the rows, doubled, plain
and with grain + frame). Photos 2, 3, 4...: ld_inplace modes 0 (uncached
pieces), 1 (cached pieces), 2 (cached in place), with in / LUT / out times.
Resident size about 113 KB.

## Spy 4 results (Portra400 + grain + frame)

- Memory is not the problem. Uncached 2 KB pieces: in 2156 ms, LUT 28991 ms,
  out 973 ms. Cached pieces: in 768, LUT 29741, out 639. Cached in place:
  LUT 29417. So memory costs 1-3 s; the LUT pass itself is about 29 s.
- ld_bench printed "no LUT" (allocation while loading failed); removed.

## Spy build 5: colour cache

- engine/ld_yuv.c ld_yuv_span_c: exact direct-mapped cache of
  (packed Y/Cb/Cr key, LUT result), hash (k*0x9E3779B1)>>(32-bits); a miss
  falls back to tetrahedral interpolation. Byte-identical to the reference.
- Hit rate on real photos: 78-87 % with 4096 entries (last-key reuse alone:
  33-43 %). qemu-arm: 95 -> 61 instructions a pixel plain, 130 -> 95 with
  grain + frame.
- Mode fixed to cached 2 KB pieces. Odd photos 4096 entries (16 KB),
  even photos 16384 entries (64 KB), to compare. Resident size 112 KB.

## Spy 5 results (Portra400 + grain + frame)

| photo | scene | cache | LUT pass | Canon waited |
|:--|:--|--:|--:|--:|
| 1 | simple | 4096 | 24.7 s | 28.4 s (LUT load + grain build 2 s) |
| 2 | simple | 16384 | 23.8 s | 26.3 s |
| 3 | foliage | 4096 | 35.1 s | 36.8 s |
| 4 | foliage | 16384 | 39.8 s | 41.4 s |

- The cache helps simple scenes (spy 4: about 29 s), not foliage; the big
  cache is slower on foliage. The pace is set by the 8 KB data cache (ML
  src/cache_hacks.c, arm-mcr.h: 8 KB, 4-way, 32-byte lines), not by the
  instruction count: a 33^3 LUT is 287 KB, a lookup touches up to four
  lines (corners 8, 264 and 8712 bytes apart), and a 32 or 128 KB colour
  cache only adds misses.
- The user timed the card lamp at 46 and 56 s on photos 3 and 4: about
  9-15 s more than Canon waited for us. Not yet explained (spy 6 notes the
  job state and file number to see where).

## Spy build 6: the LUT's memory

- engine/ld_yuv.c ld_yuv_pack / ld_yuv_span_p, engine/ld_tetra.h
  ld_tetra3p: the LUT's nodes hold 8-bit values, so one word a node
  (Y | Cb << 8 | Cr << 16), each followed by the node one step up in blue.
  Same 287 KB; a cell's 8 corners lie in two 16-byte runs (two cache
  lines, not four); 4 loads a pixel, not 8. Byte-identical (yuv_eq: 33,
  17 and 33 LUTs, frame and grain on and off, interleaved with the old
  layout).
- ld_inplace takes four ways in turn by bands of 16 rows (old; old +
  cache 4096; packed; packed + cache 512 = 4 KB) and reports each scaled to
  a whole photo. Same output whichever way.
- ld_bench once at start: CPU clock (64 adds + subs + taken branch = 68
  cycles a loop), pointer chase in 4 KB (D-cache), 256 KB (RAM, cache
  miss) and 256 KB uncached; free AllocateMemory (for a bigger cell-major
  table later: 32 bytes a cell, one line a lookup, 1 MB for 33^3).
- ld_spy_watch: job state and file number changes, polled every 20 ms.
- Spy builds keep 16 queue slots, not 240 (nothing is queued): resident
  size 108 KB.

## Spy 6 results (Portra400 + grain + frame)

- ld_bench: CPU about 162 MHz; a dependent load 30 ns from the D-cache,
  201 ns on a miss, 310 ns uncached; AllocateMemory 2452 KB free.
- Whole-photo times, by way (bands of 16 rows, same photo):

| photo | scene | old | old + cache 4096 | packed | packed + cache 512 |
|:--|:--|--:|--:|--:|--:|
| 1 | simple | 32.0 s | 27.1 s | 31.7 s | 28.1 s |
| 2 | simple | 31.8 s | 24.8 s | 33.1 s | 27.1 s |
| 3 | colourful | 32.2 s | 32.8 s | 33.1 s | 33.5 s |
| 4 | colourful | 36.6 s | 40.6 s | 36.1 s | 39.7 s |

- The packed layout gains nothing: the LUT's lines mostly hit (a photo's
  colours use a small part of the cube). About 250 cycles a pixel at
  162 MHz for about 130 instructions: the CPU sets the pace.
- Timeline: job state 11 at the shutter, 10 about 0.25 s later, the LUT
  starts 0.35 s after the shutter, job state 0 about 0.7 s after Canon goes
  on. Camera job 32-42 s; the user's lamp 46-56 s: 14-17 s more, after the
  job (file number changes at the shutter, so it says nothing of the write).

## Spy build 7

- Adaptive colour cache (4096, old layout): bands of 16 rows; cache stays
  on while the band's hit rate is >= 70 %, else every 8th band probes.
  Band times logged by hit-rate bucket, with and without the cache.
  ld_yuv_stat counts lookups and hits (locals summed per span).
- ld_spy_watch also follows the card lamp (0xC02200BC, bit 1: LEDON 0x46,
  LEDOFF 0x44); off is noted after 0.3 s off (blinks ignored).
- Test plan: photo 1 with LUT OFF (Canon's own time and lamp), 2 simple,
  3 colourful.

## Spy 7 results (Portra400 + grain + frame)

- Card lamp (0xC02200BC): photo with LUT OFF 1.45 s; simple scene 30.8 s;
  foliage 36.7 s. The lamp goes off 0.04 s after job state 0: no hidden
  card time (the user's stopwatch read 46-56 s in spy 6). Short lamp
  blinks between shots are our own log writes.
- Simple: hit rate 92 %, cache on all 234 bands, LUT 25.5 s (108 ms a band
  of 16 rows). Foliage: 42 %, cache on 31 of 234 bands, LUT 33.6 s.
  Bands below 60 % hits: 152-158 ms with the cache, 133-144 without;
  60-69 %: 119 with, 130 without. Break-even about 60-65 %.
- Even at 92 % hits 25 s: about 190 cycles a pixel outside the LUT.

## Spy build 8: a faster loop

- tools/arm9_cyc.py: an ARM946E-S cycle model over qemu traces (taken
  branches, mul, load-use interlocks; no cache misses). /tmp/yv/cyc.sh runs
  it on a 512x256 real crop with STRONG.CUB.
- engine/ld_yuv.c ld_yuv_span2: keys are the pixel's own Y/Cb/Cr (no
  conversion for reused or cached colours), results kept as
  Cb | Y << 8 | Cr << 16 (chroma of the pair averaged in both lanes at
  once), rows in runs with no per-pixel frame or grain-wrap tests (the grain
  rows' 16 spare values allow running past the wrap point). Byte-identical
  to the reference (pieces of 37, 300, 512 pairs; widths up to 5616).
  Model, grain + frame: no cache 177 -> 143 cycles a pixel; cache 4096
  131 -> 77 (cache D-cache misses not modelled).
- Packed layout (spy 6) and ld_bench removed for room. Resident 113 KB.
- ld_inplace: v2 + adaptive cache (4096, >= 65 %). Before the photo is
  touched, ld_profile times nine ways on a copy of 8 blocks of 16 rows
  (copy only; v1; v1 + cache 4096; v2; v2 + cache 512 / 1024 / 4096; v2
  without grain and frame, with and without cache), scaled to a photo,
  with hit rates (about +8 s a photo).

## Spy 8 results (Portra400 + grain + frame)

| photo | scene | LUT pass (v2, adaptive) | spy 7 | hits |
|:--|:--|--:|--:|--:|
| 1 | simple | 15.4 s | 25.5 s | 97 % |
| 2 | foliage | 26.0 s | 33.6 s | 72 % (cache on 80 of 234 bands) |
| 3 | usual | 22.6 s | | 83 % (108 of 234) |

- Profile (whole-photo ms): v1 32.9 / 34.3 / 34.6 s; v2 26.5 / 30.4 / 28.1;
  v2 + cache 4096 18.1 / 26.1 / 26.9 (hits with Y/Cb/Cr keys 97 / 53 / 64 %);
  512 and 1024 entries worse. With v2 the cache pays even at 53 %.
- v2 + cache without grain/frame 7.9 / 18.4 / 17.8 s: but block 0 of the
  profile (rows 0-15) lies in the frame's top band, every pixel framed,
  scaled up 29 times: grain + frame looked far too dear. Spy 9 profiles
  blocks centred in each sixteenth.
- DryOS snprintf: "%%" swallows an argument (the "profile 0 ms").

## Spy build 9

- Cache 4096 always on (LD_CC_MIN 0). Profile: v2 with no cache, 4096,
  16384, 65536 entries; 4096 without grain, without frame, without both.

## Spy 9 results (same scenes as spy 8)

| photo | scene | LUT pass | spy 8 | hits |
|:--|:--|--:|--:|--:|
| 1 | simple | 14.5 s | 15.4 s | 97 % |
| 2 | foliage | 23.8 s | 26.0 s | 60 % |
| 3 | usual | 22.0 s | 22.6 s | 63 % |

- Profile noisy (no-grain and no-grain-no-frame differ by up to 7 s where
  they should match): other tasks taking the CPU, scaled up 29 times.
- Cleanest photo (1): grain about 9 s (17.4 -> 8.5), frame about 0. The
  model gives grain 23 cycles a pixel, about 3 s: three times less.
  Suspect: malloc memory handed out as the uncached alias.
- Bigger caches: 16384 entries hits 98 / 75 / 76 %, 65536 98 / 83 / 84 %;
  times unclear in the noise.

## Spy build 10

- LD_CACHED (spy builds): LUT, grain, colour cache, scratch and frame memory
  used through the cached alias; sync_caches before any free.
- Profile: memory addresses as malloc gave them; v2 + cache 4096 with
  memory as given vs cached; 16384; 65536; no grain. Each way runs twice a
  piece, the quicker counts.

## Spy 10 results

- malloc gave cached memory all along (LUT a9528c, grain b797b0, caches
  8xxxxx-cxxxxx): no uncached-memory penalty. LUT pass 16.1 / 25.7 /
  20.5 s, as spy 9. The profile's "quicker of two runs" is too kind (the
  second run finds the D-cache and colour cache warm): 10.5-13 s.
  Grain about 3.5 s (10.5 -> 7.1), as the model. Bigger caches: little.
- The user stopped the speed work here: stability first.

## Beta 15: Develop: In camera

- module/ld_direct.c: hooks /R (bottom half) and /F only (no debug
  hooks); only on a 5D Mark II 2.1.2 with the expected instructions; never
  waits in an interrupt or with interrupts off; JPEG L only (r3 == 0); size
  table checked; bottom half checked against the top, else 0x5E000000;
  Canon held at most 120 s (then the work stops at the next row, and the
  hook waits 10 s more for it); a photo arriving while our task is still
  busy is left alone (counted, logged). /R is hooked first.
- lutdev.c: Develop menu (In camera / Background), DEVELOP= in LUTDEV.CFG;
  in camera mode q_add queues nothing and the background developer idles;
  ld_direct_want refuses while a background job holds lut_now, with LUT
  OFF, in movie mode. ld_direct_work: ld_yuv_span2 + colour cache 4096,
  pieces of 512 pairs, sync_caches before and after; LUT, grain, frame as
  in the menu. One log line a photo.
- engine/ld_yuv.c: v1 loop only with -DLD_YUV_V1 / -DLD_YUV_REF (tests).
- Tests: sim phase 6 (123 checks in all), sim/direct_test.c (16),
  sim/yuv_eq.c (v2 vs reference), tools/same.sh (background output as
  beta 3). Module 111.6 KB.

## Beta 16

- Order seen in the spy logs: /F (our hold) comes first, /R after Canon
  goes on, so /R's address is the previous photo's (always 0x5E000000);
  the first photo after start-up takes the guess. Canon's screen picture
  (review) is made before /F: it shows Canon's colours; the file and its
  thumbnail have the LUT. "DISP jpeg/F" (FF88AFCC) never fired.
- The background developer removed (ld_dev.c, jpeg_dec/enc, se.c, queue,
  DCIM lookup, screen preview, palette cover and guard, LED, progress
  bars, Develop menu). lutdev.c rewritten around ld_direct: 856 lines,
  module 41 KB.
- Label: one cell (CELL_*), name + G / F / progress boxes; progress over
  the shots since Canon was last idle (file number steps at the shutter;
  the batch ends 1.5 s after job_state_ready_to_take_pic with nothing in
  our hands, so a shot that never reaches /F, another size or RAW only,
  cannot hold it).
- ld_direct work takes uintptr_t addresses, so the simulator runs the real
  work on a desktop picture and checks it against ld_yuv_span2 directly.

## Beta 17

- The user saw the cell blink while the lamp was on: every progress change
  cleared and repainted the whole cell (the large-type name takes a while
  on this CPU). Now the static part (name, G, F) is drawn once; a progress
  change repaints only its box (ld_pct_box: frame over frame, number over
  number with its background, only the gaps around it filled). Progress in
  steps of 10 %. Simulator: 39 checks.

## Diag 1 (all sizes and qualities)

- /F r3 = 0 L 5616x3744, 1 M 4080x2720, 2 S 2784x1856 (size table +0x58,
  +0x60, +0x78); Fine and Normal give the same r3. r0 always 0x5CAFCE80,
  /R r0 always 0x5E000000. Unheld (M, S), /R follows /F after 0.09 s.
- The bottom half's checksum at /F time differs from the one at /R: Canon
  is still finishing it when /F starts (sdsYuvToJpegCompression/R comes
  0.09 s after /F, even while we hold). We reach the bottom half only
  after the whole top half (seconds, even for S), so it is done by then.
- Row pitch for M and S assumed w * 2 as for L: checked by eye on the
  first M and S photos of beta 18.

## Beta 18

- JPEG L, M and S; cell not drawn while the sensor is cleaned or ML shuts
  down. Simulator 41 checks, direct_test 18.

## Beta 19: Fade

- The user's Pixelmator Pro Fade (95 %), exported as a LUT: 35^3, sRGB;
  black -> 19.3, white -> 255, mid-tones +1-2; not per channel (dark
  saturated colours are lifted less: 128,0,0 -> 129.4, 7.5, 7.5), so it is
  used as a 3D LUT. Folded into the chosen LUT at its 33^3 nodes (LUT
  first, then Fade); resampling error 0.03 levels mean, 0.61 max.
- ld_lut.c: ld_post (any n), ld_post_parse, ld_post_apply, ld_cube_parse_post,
  ld_cube_size. lutdev.c loads FADE.CUB (malloc n^3 x 6 bytes, freed after)
  and re-reads the LUT with it in the UI task while idle; the photo's own
  load is then a cache hit. Module 46 KB. Simulator 47 checks.

## Diag 2 (EDMAC 13 as /R starts: the top half's transfer)

| size | address | xa x (xn) + xb | row bytes | rows | start |
|:--|:--|:--|--:|--:|:--|
| L | 0x5CAFCE80 | 864 x 12 + 864 | 11232 | 1872 | row 0 |
| M | 0x5CB02648 | 880 x 12 + 660 | 11220 (5610 px) | 1872 | row 2, x 4 |
| S | 0x5CB28CB0 | 384 x 28 + 384 | 11136 (5568 px) | 1872 | row 16, x 24 |

- For M and S Canon develops the full 5616x3744 picture (pitch 11232) and
  scales it on the way to the encoder: beta 19 took the top half as 4080
  wide and h/2 rows (bands). M and S take as long as L.
- S reads top-half rows 16..1887, 16 past 1871: the halves overlap for the
  scaler. The bottom half's transfer (needs a hook after /R) is not known.
- The cell was cleared by Canon 108-110 times a photo (about 4 a second).
  Beta 20 copies it back from a saved copy within 10 ms.
- Clean-up: test-only engine code (ld_cube_parse, ld_lut_identity, the old
  apply and preview) only with -DLD_LUT_ALL / -DLD_YUV_REF; the wipe counter
  only in LD_DIAG; simulator stubs of the old developer and screen preview
  removed; stale tools (codec instruction counts, RGB reference) removed;
  make_test_data.py writes only the test LUTs. Module 45.9 KB.

## Beta 20 in the field (57 photos, 2 LUTs switched often)

- All 57 with their LUT, none left as shot. Time a photo: 20-55 s, median
  40.6 s. Alone 25-30 s; in a series 35-55 s each: Canon develops the next
  photo while we work and shares the CPU. A LUT switched just before a
  photo adds its load (about 3 s with Fade).
- Canon showed `busy` once in a series: its buffer full, nothing lost.
- Found while planning beta 21: the work read the menu when Canon reached
  the photo, so a LUT switched while photos waited went to them.

## Beta 21

- One note a shot at the file number's step (LUT, Grain, Frame, Fade,
  JPEG size from pic_quality: bit 0x10000 = a JPEG, (q >> 8) & 0xFF = size);
  each /F call (offered for every size and context now) takes the oldest.
  Size mismatch = out of step: notes dropped, the menu used, logged.
- Dots: one a photo not done; grey = black-and-white LUT (chroma of every
  node within 3 levels), yellow = colour; 5 then "+". fill_circle (ML).
- Frame: FRAME_SHIFT (default 30 px) moves the whole gate per photo after
  the minimum-width lift, so a side can thin to nothing; defaults 30/5/30.
- Log: file number per photo; "series: N photos, up to M waiting".
  M = the real depth of Canon's buffer when we hold it (to learn).

## Beta 22

- Frame edge after looking at real scans: nearly straight (FRAME_ROUGH 1)
  and slightly blurred (FRAME_SOFT 12 px, the whole black-to-picture ramp;
  beta 21 had a fixed 5). Boxes G, B (border), F (fade).

## Beta 23-24

- 23: dots start under G's left edge, 18 px apart.
- 24: FRAME_MIN (6 px): solid black never thinner after the shift (smooth
  max of the edge with MIN + soft/2); 200 photos checked in the simulator.

- 25: dots 8 px below the boxes (4 looked joined), drawn with bmp_fill rows.
- 26: name, G and first dot on one left edge; 4 dots max, red "wait" with 4 waiting (Canon busy at the 5th shot, per the user).

## Beta 27 (2026-12-09)

- Halation and scan exposure: engine/ld_glow.c. Measure pass reads cached rows after sync_caches (every 4th word of every 8th row); grid 176x117 for 5616x3744, 82 KB. Glow touched 36% of cells on a bright window scene (IMG_9852), 19% on IMG_9828, 1% on an ordinary street. Exposure folded into ix[3][256] of a per-photo copy of the ld_lut header (3 KB), nodes shared.
- Keys of Canon JPEGs (log-average linear light): 0.03-0.05 for dark interiors and backlit streets, 0.10-0.14 for bright frames. Target 0.07, max +1 stop.
- OLC wake: GMT_OLC_INFO_CHANGED = 59 (platform/5D2.212/gui.h) reaches module CBR_KEYPRESS_RAW (handle_module_keys runs after the OLC checks in gui-common.c). Not yet measured on the camera.

## 1.0.0 (2026-12-10)

- Beta 27b released as 1.0.0. Field log IMG_9883-9952: halation and scan work, 20-50 s a photo with everything on (RAW+JPEG L slows it a little), first shot after start-up numbered.
- Canon JPEG (Standard, contrast 0, WB shift included in RAW's as-shot WB) measured against RAW from six pairs (IMG_9939-9944, 35 k flat blocks): JPEG 118 = mid grey; white 3.14 stops over it (sRGB would be 2.46); shadows slightly lighter than plain sRGB (32 -> -3.3 stops vs -3.65). Matrix to libraw's sRGB close to identity (off-diagonals <= 0.12). Same exposure gave 0.27 stop brighter JPEGs on dark scenes: Auto Lighting Optimizer likely on.
- spektrafilm print chain gives dense blacks by itself (Endura's toe): 64 -> 51 even with Canon undone. Portra 400 S = that, moved halfway toward the input in Oklab.

## 1.0.1 (2026-12-11)

- Beta 27's halation measured on the field frames (IMG_9939-9944, through the host build of the engine): at 30 / 75 under 0.1 % of a frame changed by more than 2 levels, 9 at most. Canon's JPEG rarely rises above 0.75 linear except where clipped, and a 32 px grid cannot make the narrow edge that film shows.
- New: source ((L - 0.8) / 0.2)^2 from Y' per pixel, every 2nd row; 4 px grid (1404 x 936) one [1 2 1] pass, 8 px grid 2 and 28 passes, mixed 0.6 / 0.32 / 0.08; less the pixel's own source; times (1 - L / 0.8); amount / 25; tint 1 / 0.42 / 0.15. Matches the float prototype the user picked on IMG_9828 to within a few levels (column x 3700, rows 510-538). Memory 1.97 MB for 5616 x 3744.
- 1.0.1, light build (same version): the user asked for less memory risk. Only the 16 px grid (351 x 234, 82 KB, its source the ceiling of the mean of 4 x 4 fine cells, so any light keeps a cell above 0; 7 [1 2 1] passes, sigma ~30 px as the 28 passes on 8 px) is kept whole. The 4 px and 8 px grids roll down with the colouring in rings of 16 rows: each row of 4 px cells is measured again from the picture (rows still as shot, 4-30 px below the coloured row), spread across, then down from three rows, giving the same bytes as the whole-grid spreads (checked on IMG_9828, 9893, 9942: identical). Bands of 16 px rows without light are not read again (9828: 1584 rows read again, 9942: 944). 170,182 bytes for 5616 x 3744 against 1,974,088. Output against the whole-grid build: added light 0.97-0.98, max 14 levels in the deepest shadows where the tail crosses m = 0/1 at another pixel; same picture to the eye at x4 lift. ARM946 code under qemu-arm identical to the host. The log gives halation's time (get_us_clock around the measuring pass and each span). Module 72,772 B, SHA-256 de8c9702...
- 1.0.2: halation faster, output byte-identical to 1.0.1 (five photos from the card, host and ARM). Measured as ARM946 instructions: gcc -O2 -fwrapv -mcpu=arm946e-s run under qemu-arm with -d in_asm,exec,nochain, block sizes from the raw code bytes times the blocks' executions (checked against -one-insn-per-tb: 71.56 M both). The overlay (ld_glow_span) was 82 % of halation; per pair it blended three grids bilinearly. Now each grid is blended down once a row in the live 16 px columns (uint16 rows, one value past the end so the edge needs no test), a pair blends across with its place stepping by a constant (cell x 256: 128P - 64, 64P - 96, 32P - 112), an 8 px stretch whose largest possible glow rounds to 0 is skipped, the colour step takes the pair's chroma once and clamps by a table, and the loop keeps G's fields in locals. Tried and dropped: a SWAR test in the measure (more ARM instructions), splitting columns into near-light and tail-only (the tail that can reach 1 is always near light), forcing MLA (more instructions). Full photos, millions of ARM instructions: IMG_9983 878 -> 734, IMG_9987 626 -> 529, IMG_0001 (night) 1305 -> 906. Calibrated on IMG_9983 alone (4.8 s in the log, about 183 M instructions a second). On the night frames 60-70 % of the pairs about the lamps take a real warm lift, so the colour step is now most of the cost. Module 73,748 B, SHA-256 2ca27fec...
- 1.0.2-bench, the camera measured (log of 2026-12-16): CP15 id 41059461 (ARM946E-S), cache type 0F112112 (8 KB I and D, 4-way, 32-byte lines, write-back), TCM size 000C00C0 (4 KB each), control 0005107D (MPU, both caches, both TCMs on), DTCM at 0x40000000 and ITCM at 0 (4 KB, Canon's). MPU regions: 0 4 GB, 1 0..2 GB, 2 E0000000 512 MB, 3 C0000000 512 MB, 4 FF800000 8 MB, 5 0..512 MB, 6 F7800000 8 MB; regions 4-6 cacheable and bufferable (d/i cacheable 70, bufferable 70): RAM 0..1FFFFFFF write-back cached, the 0x40000000 alias not. 500000 x 18 ALU instructions in 61 ms (~150 M/s, ~160 MHz). Dependent loads: 2-4 KB 16 ns, 16 KB+ 185-200 ns (a line fill), uncached 183 ns; 3 MB read through the cache 33 ms (96 MB/s); memcpy 2 MB 30 ms. A photo (IMG_0015-0018, daylight): measure 2.0 s, halation 3.8-8.1 s with it, copies 1.6 s, LUT+grain+frame 30-35 s of 36-44.
- 1.0.3: in place; colour cache 2^13 sets x 2 ways (MRU first); yuv_run_g13_asm. ARM9E cycle model (qemu block counts, interlocks, branches taken/not) on IMG_0015: LUT pass 2572 -> 1508 M model cycles; camera 41.7 -> 28.1 s (window), 43.9 -> 24.7 s (trees); LUT alone ~9.5 s. Module 74,920 B, SHA-256 f5ed4793...

## After 1.0.3: the ceiling (2026-12-16)

- Coarser colour keys (k &= ~0x010001 before the cache, the LUT worked out at the bin's centre: Cb, Cr doubled plus one, shifts by 17): LUT lookups on IMG_0001/0009/0015/0018/9983/9995 1.55/2.14/3.16/1.97/0.84/1.64 M -> 0.99/1.05/0.81/0.38/0.18/1.06 M. ARM instructions (C loop, qemu-arm) saved 0.7-204 M, D1 read misses (cachegrind, 8 KB 4-way) 1.5-5.9 M fewer: 0.5-2 s a photo at 150 M instructions/s and 200 ns a miss. Against 1.0.3 with 2PORTRA: dE76 mean 0.23-0.80, p99 1.6-2.5, max 4.1; B&W LUTs max about 1. Dropping two bits: mean 1.6, max 7. Not taken.
- DIGIC 4 engines named in ROM1 (strings, 2.1.2): CPY RequestRectangleCopy, RSZ RequestResizeYuv (with "Lucky" in and out), LOT RequestRotationYuv, HST RequestHistPath, DEC RequestDecodeJpeg, COL RequestRectangleColor (COL ColorConversion at FF988158 stores 8 byte coefficients: a linear conversion), ImagePlayer's SetColorConvertTable (FFA45040, playback only), Dp_* tone/hue/saturation tables (direct printing). "Lucky" = Auto Lighting Optimizer's brightness map (LV_SetLuckyAngelRegisterPass, [DPATH] JPG_EN LUCKY Enable). No 3D colour table outside development.
- Picture styles on the camera, read by research/psdump (polling the property getter at FF85F344 once a second; ML's module property handlers are never registered with Canon after start-up on this build, as prop_update_registration only re-registers with CONFIG_UNREGISTER_PROP, which the 5D Mark II does not define; ML's snprintf has no %c or %u). 0x80000028 style in use (0x21 = User Def. 1); 0x02060001..9 per style: contrast, sharpness, saturation, colour tone as int32 (Monochrome: filter and toning in place of the last two, 0xDEADBEEF for unused); 0x0206000A..C User Def. base style (0x81 Standard .. 0x86 Monochrome); 0x04010001/3/5 PC_FLAVOR blocks of User Def. 1-3, all zeros (nothing ever loaded from a computer) and unchanged by any menu setting. The colour of Canon's styles is in the firmware.
- Style files: .pse and .pf2 start 00 00 xx 00 "PSP" 00, then the payload length (big-endian), then the payload XORed with one keystream (both files share it: 457 of 1231 bytes equal; where both are zero the key shows). About 40 % of Emerald (1243 bytes, 2006) decrypted by majority: mostly zeros and a few small integers (3, 0x7B, 0x82, 0xFF), parameters rather than a table; 1231 bytes cannot hold even a 9^3 table. pf3 (434,466-434,529 bytes per the ML forum) = 2 x 33^3 x 3 x 2 bytes (431,244) + about 3 KB, likely the sRGB and AdobeRGB 3D LUTs; the 5D2's PC_FLAVOR block is 16,680 bytes. EOS Utility 2 (needed for the 5D2) does not run on macOS 15.4 and later. Stopped here.
- Fade (Pixelmator Pro, FADE.CUB 35^3): neutral on greys (R = G = B exactly; 0 -> 19.3, joins the input near 60), slight cross-channel mixing only in saturated darks. The same curve per channel is dE76 0.07 mean, 1.9 max from the full LUT after 2PORTRA on six photos; on luma only 0.4 mean, 3.2 max.
