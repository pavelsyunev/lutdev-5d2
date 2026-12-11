/*
 * sim_main.c - drive lutdev.c (beta 26) on the desktop as the camera would.
 *
 *   sim_main <card dir> phase1|phase2
 *
 * phase1: another camera or firmware: LUT list, menu, LUTDEV.CFG (old keys
 *         dropped), the LUT item says it is not working, nothing is done.
 * phase2: a 5D Mark II 2.1.2 (hooks on): Canon reaching its encoder gets
 *         the LUT, grain and frame in the picture, the same bytes as the
 *         engine gives; Canon held until done; the label cell (name, G, F,
 *         progress over the photos in hand); Picture Style switching; LUT
 *         OFF and movie mode left alone.
 * Prints PASS/FAIL lines; exit status is the number of failures. GPL v2.
 */
#include "../module/lutdev.c"
#include <unistd.h>

void sim_set_file_number(int n);

static int fails;
#define CHECK(c, ...) do { if (c) { printf("PASS  "); } else { printf("FAIL  "); fails++; } printf(__VA_ARGS__); printf("\n"); fflush(stdout); } while (0)

/* Canon's shooting settings screen, roughly: grey, with the empty cell
 * right of the exposure scale in navy (from the LABEL_GRID photo) */
#define CANON_GREY 20
#define CANON_NAVY 30
static void canon_screen(void)
{
    bmp_fill(CANON_GREY, 0, 0, 720, 480);
    bmp_fill(CANON_NAVY, 26, 25, 205, 86);        /* shutter-speed cell */
    bmp_fill(CANON_NAVY, 469, 113, 223, 98);      /* the label's cell */
}

static void menu_poke(void)
{
    struct menu_display_info info;
    int i;
    for (i = 0; i < sim_menu_count; i++) { memset(&info, 0, sizeof info); sim_menu_entries[i].update(&sim_menu_entries[i], &info); }
}

static void lut_rinfo(struct menu_display_info *info)
{
    memset(info, 0, sizeof *info);
    sim_menu_entries[0].update(&sim_menu_entries[0], info);
}

static int log_has(const char *s)
{
    char m[512], line[300]; FILE *f; int r = 0;
    snprintf(m, sizeof m, "%s/%s", sim_card, LD_LOGFILE);
    if (!(f = fopen(m, "r"))) return 0;
    while (fgets(line, sizeof line, f)) if (strstr(line, s)) r = 1;
    fclose(f);
    return r;
}

static char *cfg_text(void) { int n; return ld_slurp(LD_CFG, 4096, &n); }

/* a picture as Canon leaves it: U Y0 V Y1, chroma signed, smooth colours */
static void make_picture(uint8_t *p, int w, int h)
{
    int x, y;
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x += 2) {
            uint8_t *q = p + ((size_t)y * w + x) * 2;
            q[0] = (uint8_t)(int8_t)((x * 90 / w) - 45);
            q[1] = (uint8_t)(30 + (x + y) * 190 / (w + h));
            q[2] = (uint8_t)(int8_t)((y * 80 / h) - 40);
            q[3] = (uint8_t)(32 + (x + y + 1) * 190 / (w + h));
        }
}

/* what the engine gives for that picture, rows straight through */
static void expected(uint8_t *p, int w, int h, int grain, int frame, uint32_t shot)
{
    uint8_t *scr = malloc(ld_yuv_scratch_bytes(w));
    uint32_t *cache = malloc(ld_yuv_cache_bytes(12));
    int16_t *fmem = 0;
    ld_frame fr;
    ld_frame_cfg fc;
    int y;
    ld_yuv_prepare(scr);
    ld_yuv_cache_clear(cache, 12);
    if (frame) {
        fmem = malloc(ld_frame_bytes(w, h));
        fc.minw = cfg_fr_w; fc.rough = cfg_fr_rough; fc.shift = cfg_fr_shift; fc.soft = cfg_fr_soft; fc.thin = cfg_fr_min; fc.shot = shot;
        fc.gate = cfg_fr_gate < 0 ? fc.shot : (uint32_t)cfg_fr_gate;
        ld_frame_init(&fr, fmem, w, h, &fc);
    }
    for (y = 0; y < h; y++)
        ld_yuv_span2(&lut_now, frame ? &fr : 0, grain ? &grain_now : 0, (uint32_t *)(p + (size_t)y * w * 2), 0, w / 2, y, scr, cache, 12);
    free(scr); free(cache); if (fmem) free(fmem);
}

/* was `t` printed again since the ring stood at n0? */
static int printed_since(int n0, const char *t)
{
    int k;
    for (k = n0; k < sim_text_n; k++) if (!strcmp(sim_texts[k % 32], t)) return 1;
    return 0;
}

static void shoot(int num) { sim_set_file_number(num); msleep(250); }
/*
 * The cell (CELL 475,119 210x85; sim fonts), beta 27: the name at 119
 * (32 high), the boxes G B F H at 152 (25 high, from x 482), the progress
 * box under G at 179 (x 482..527), the dots right of it: centres 541 + 18 i
 * on row 191.
 */
static int dot(int i) { return sim_bmp[191][541 + 18 * i]; }
/* the progress box shows a number: something inside it besides navy */
static int pct_shown(void)
{
    int x, y;
    for (y = 181; y < 202; y++) for (x = 484; x < 526; x++) if (sim_bmp[y][x] != CANON_NAVY) return 1;
    return 0;
}
static int WARM, MONO;

static int wait_pct(const char *t, int ms)
{
    int t0 = get_ms_clock();
    while (get_ms_clock() - t0 < ms) { if (sim_screen_eq(t)) return 1; msleep(20); }
    return 0;
}

int main(int argc, char **argv)
{
    struct menu_display_info info;
    char *t;
    if (argc < 3) { fprintf(stderr, "usage: sim_main card phase1|phase2\n"); return 2; }
    snprintf(sim_card, sizeof sim_card, "%s", argv[1]);
    sim_set_file_number(5);
    if (!strcmp(argv[2], "phase2")) sim_direct = 1;     /* a 5D Mark II 2.1.2: hooks on */

    ld_init();
    ml_started = 1;

    if (!strcmp(argv[2], "phase1")) {
        CHECK(lut_count == 2, "two LUTs found, macOS ._ file ignored (%d)", lut_count);
        CHECK(lut_count == 2 && !strcmp(lut_name[1], "2SMALL") && !strcmp(lut_name[2], "Warm Test"),
              "menu: in file-name order, TITLE line or else the file name (\"%s\", \"%s\")", lut_name[1], lut_name[2]);
        CHECK(sim_menu_count == 6 && !strcmp(sim_menu_entries[0].name, "LUT") && !strcmp(sim_menu_entries[1].name, "Grain")
              && !strcmp(sim_menu_entries[2].name, "Frame") && !strcmp(sim_menu_entries[3].name, "Fade")
              && !strcmp(sim_menu_entries[4].name, "Halation") && !strcmp(sim_menu_entries[5].name, "Scan exposure"),
              "menu: LUT, Grain, Frame, Fade, Halation, Scan exposure");
        fade_on = 1;
        memset(&info, 0, sizeof info);
        sim_menu_entries[3].update(&sim_menu_entries[3], &info);
        CHECK(info.warning_level == MENU_WARN_NOT_WORKING, "Fade ON without ML/LUTS/FADE.CUB: the menu warns");
        fade_on = 0; menu_poke();
        t = cfg_text();
        CHECK(t && strstr(t, "LUT=WARMTEST.CUB") && strstr(t, "GRAIN=ON") && strstr(t, "FRAME_W=9"),
              "LUTDEV.CFG of beta 15 read: LUT, grain, frame width kept");
        CHECK(t && strstr(t, "FRAME_SHIFT=30") && strstr(t, "FRAME_ROUGH=1") && strstr(t, "FRAME_SOFT=12") && strstr(t, "FRAME_MIN=6"), "FRAME_SHIFT, FRAME_SOFT, FRAME_MIN and the new roughness written");
        CHECK(t && strstr(t, "CELL_X=475") && strstr(t, "CELL_H=85") && !strstr(t, "DEVELOP") && !strstr(t, "IDLE_MS")
              && !strstr(t, "NAME_X") && !strstr(t, "PROG_X") && !strstr(t, "QUALITY") && !strstr(t, "LED="),
              "and written again with the cell, the keys of the old developer dropped");
        if (t) free(t);
        lut_rinfo(&info);
        CHECK(!strcmp(info.rinfo, "Not working") && info.warning_level == MENU_WARN_NOT_WORKING,
              "not a 5D Mark II 2.1.2: the LUT item says it is not working");
        msleep(2000);
        CHECK(log_has("in camera: not a 5D Mark II 2.1.2"), "and the log says so");
        {
            uint8_t *p = malloc(64 * 32 * 2);
            make_picture(p, 64, 32);
            CHECK(sim_direct_fire(p, 64, 32) == 0, "nothing is done to a photo");
            free(p);
        }
    } else {
        const int W = 1024, H = 640;
        uint8_t *pic = malloc((size_t)W * H * 2), *ref = malloc((size_t)W * H * 2);
        int t0, ms;
        msleep(2000);
        WARM = ld_lut_index("WARMTEST.CUB") + 1; MONO = ld_lut_index("3MONO.CUB") + 1;
        CHECK(log_has("in camera: ready"), "start-up log: in camera ready");
        CHECK(lut_count == 3, "FADE.CUB in ML/LUTS is not one of the LUTs (%d)", lut_count);
        lut_sel = ld_lut_index("WARMTEST.CUB") + 1; grain_on = 1; frame_on = 0; menu_poke();
        lut_rinfo(&info);
        CHECK(!strcmp(info.rinfo, "JPEG") && info.warning_level == 0, "LUT item: JPEG");

        /* the label */
        canon_screen();
        msleep(600);
        CHECK(sim_screen_has("Warm Test"), "the LUT's name in its cell");
        CHECK(sim_text_fg("G") == COLOR_GREEN1, "G green: grain on");
        CHECK(sim_text_fg("B") == COLOR_GRAY(50), "B grey: border (frame) off");
        CHECK(!pct_shown(), "no progress while nothing is in hand");
        CHECK(sim_bmp[179][482] == COLOR_GRAY(50) && sim_bmp[190][482] == COLOR_GRAY(50) && sim_bmp[190][505] == CANON_NAVY,
              "an empty grey box under G");
        CHECK(sim_text_fg("H") == COLOR_GRAY(50) && sim_bmp[152][632] == COLOR_GRAY(50), "H grey in the old progress place: halation off");
        CHECK(sim_text_box_clear(482, 152, 4, 50, 46, 25), "G B F H each inside its box, 1 px or more clear of the frame");
        CHECK(sim_bmp[115][500] == CANON_NAVY && sim_bmp[208][500] == CANON_NAVY, "all inside the cell");
        {   /* four boxes, symmetric about the cell's middle */
            int y = 175, x, first = -1, last = -1;
            for (y = 140; y < 205; y++) if (sim_bmp[y][475 + 11] == COLOR_GREEN1) break;
            for (x = 475; x < 685; x++) if (sim_bmp[y][x] == COLOR_GREEN1 || sim_bmp[y][x] == COLOR_GRAY(50)) { if (first < 0) first = x; last = x; }
            CHECK(first >= 0 && abs((first - 475) - (685 - 1 - last)) <= 1, "the row of boxes centred (%d..%d)", first, last);
        }
        /* switching off: Canon's sensor-cleaning screen, the cell stays off it */
        sensor_cleaning = 1;
        bmp_fill(CANON_GREY, 0, 0, 720, 480);              /* Canon paints its cleaning screen */
        msleep(700);
        CHECK(!sim_screen_has("Warm Test") && sim_bmp[150][500] == CANON_GREY, "sensor cleaning: nothing drawn on it");
        sensor_cleaning = 0;
        canon_screen(); msleep(600);
        CHECK(sim_screen_has("Warm Test"), "and back on the shooting screen afterwards");
        frame_on = 1; menu_poke(); msleep(500);
        CHECK(sim_text_fg("B") == COLOR_GREEN1, "Frame on: B turns green");
        CHECK(sim_text_fg("F") == COLOR_GRAY(50), "F grey: Fade off");
        {   /* Fade: FADE.CUB folded into the LUT while the camera is idle */
            int black_off, black_on;
            black_off = (int)(lut_now.node[0] & 0xff);
            fade_on = 1; menu_poke();
            msleep(800);
            black_on = (int)(lut_now.node[0] & 0xff);
            CHECK(lut_loaded_fade == 1 && log_has(", with Fade"), "Fade on: the LUT read again with FADE.CUB, while idle");
            CHECK(black_on >= black_off + 10, "and its blacks lifted (Y %d -> %d)", black_off, black_on);
            CHECK(sim_text_fg("F") == COLOR_GREEN1, "F green: Fade on");
        }

        /* a shot */
        make_picture(pic, W, H); memcpy(ref, pic, (size_t)W * H * 2);
        sim_ready = 0;
        sim_set_file_number(6); msleep(400);
        t0 = get_ms_clock();
        CHECK(sim_direct_fire(pic, W, H) == 1, "Canon reaches its encoder: the photo is ours");
        CHECK(ld_direct_busy(), "Canon held meanwhile");
        sim_direct_wait();
        ms = get_ms_clock() - t0;
        expected(ref, W, H, 1, 1, 100u * 10000u + 6u);
        CHECK(!memcmp(pic, ref, (size_t)W * H * 2), "the picture: LUT, grain and frame, the same bytes as the engine (%d ms)", ms);
        msleep(400);
        CHECK(log_has("photo IMG_0006: Warm Test +fade +grain +frame, 1024x640"), "log: one line, the file, LUT, fade, grain, frame and size");
        CHECK(wait_pct("100", 1500), "100 once it is done, while Canon still writes");
        sim_ready = 1;
        msleep(2500);
        CHECK(!pct_shown(), "Canon idle again: the box empties");

        /* three shots in a row: the progress covers all, in steps of 10 */
        sim_ready = 0;
        sim_set_file_number(9); msleep(400);
        CHECK(wait_pct("0", 1500), "three shots: 0 before the first is done");
        {
            int n0 = sim_text_n;
            make_picture(pic, W, H);
            sim_direct_fire(pic, W, H); sim_direct_wait();
            CHECK(wait_pct("30", 1500), "the first done: 30 (a third, in steps of 10)");
            CHECK(!printed_since(n0, "Warm Test") && !printed_since(n0, "G") && !printed_since(n0, "F"),
                  "only the number repainted: name, G and F left alone");
            CHECK(sim_screen_has("Warm Test") && sim_text_fg("G") == COLOR_GREEN1, "and never wiped meanwhile");
        }
        {   /* Canon redraws its screen while photos are in hand: the cell is back at once */
            int t0 = get_ms_clock(), back = -1, n0 = sim_text_n;
            msleep(50);
            n0 = sim_text_n; t0 = get_ms_clock();
            bmp_fill(CANON_NAVY, 469, 113, 223, 98);
            while (get_ms_clock() - t0 < 400) { if (sim_screen_has("Warm Test")) { back = get_ms_clock() - t0; break; } msleep(2); }
            CHECK(back >= 0 && back <= 40, "Canon clears the cell mid-batch: put back within %d ms", back);
            CHECK(sim_text_fg("G") == COLOR_GREEN1 && pct_shown(), "as it was: G green, the progress there");
            CHECK(!printed_since(n0, "Warm Test"), "copied back, not drawn again");
        }
        make_picture(pic, W, H);
        sim_direct_fire(pic, W, H); sim_direct_wait();
        CHECK(wait_pct("60", 1500), "the second done: 60");
        make_picture(pic, W, H);
        sim_direct_fire(pic, W, H); sim_direct_wait();
        CHECK(wait_pct("100", 1500), "all three done: 100");
        sim_ready = 1; msleep(2500);
        CHECK(!pct_shown() && sim_screen_has("Warm Test"), "idle: the box empties, the name stays");
        CHECK(sim_bmp[190][505] == CANON_NAVY && sim_bmp[190][482] == COLOR_GRAY(50), "an empty grey box again");

        /* Picture Style */
        ld_keypress(MODULE_KEY_PICSTYLE); msleep(400);
        CHECK(lut_sel == 1 && sim_screen_has("2SMALL"), "Picture Style: the next LUT, its name in the cell");
        t = cfg_text();
        CHECK(t && strstr(t, "LUT=2SMALL.CUB"), "and saved");
        if (t) free(t);

        /* left alone */
        lut_sel = 0; menu_poke(); msleep(500);
        sim_ready = 0; shoot(10);
        make_picture(pic, W, H); memcpy(ref, pic, (size_t)W * H * 2);
        CHECK(sim_direct_fire(pic, W, H) == 0 && !memcmp(pic, ref, (size_t)W * H * 2), "LUT OFF: the photo is left as shot");
        sim_ready = 1; msleep(1800);
        CHECK(!sim_screen_has("Warm Test") && !sim_screen_has("2SMALL") && sim_bmp[150][500] == CANON_NAVY,
              "and the cell is empty");
        lut_sel = WARM; menu_poke();
        sim_movie = 1; shoot(11);
        CHECK(sim_direct_fire(pic, W, H) == 0, "movie mode: left alone");
        sim_movie = 0;
        sim_ready = 0; shoot(12);
        CHECK(batch_total == 1 && wait_pct("0", 1500), "a shot that never reaches the encoder shows 0 and a dot");
        sim_ready = 1; msleep(2500);
        CHECK(batch_total == 1, "Canon idle 1.5 s, but its note still waits");
        msleep(9000);
        CHECK(batch_total == 0 && shot_head == shot_tail && !pct_shown(), "idle 10 s: let go, the note dropped, the box empties");

        /* beta 21: each photo gets what the menu said when it was shot */
        CHECK(lut_mono[MONO - 1] == 1 && lut_mono[WARM - 1] == 0 && lut_mono[ld_lut_index("2SMALL.CUB")] == 0,
              "black-and-white LUTs found while idle (3MONO yes, WARMTEST and 2SMALL no)");
        sim_ready = 0;
        shoot(13);
        lut_sel = MONO; menu_poke(); shoot(14);
        lut_sel = WARM; menu_poke(); shoot(15);
        msleep(200);
        CHECK(dot(0) == COLOR_YELLOW && dot(1) == COLOR_GRAY(75) && dot(2) == COLOR_YELLOW && dot(3) == CANON_NAVY && !sim_screen_has("wait"),
              "three shots, the LUT switched between them: dots yellow, grey, yellow");
        make_picture(pic, W, H); sim_direct_fire(pic, W, H); sim_direct_wait();
        msleep(100);
        CHECK(dot(0) == COLOR_GRAY(75) && dot(1) == COLOR_YELLOW && dot(2) == CANON_NAVY, "the first done: its dot gone");
        make_picture(pic, W, H); sim_direct_fire(pic, W, H); sim_direct_wait();
        make_picture(pic, W, H); sim_direct_fire(pic, W, H); sim_direct_wait();
        msleep(100);
        CHECK(log_has("photo IMG_0013: Warm Test") && log_has("photo IMG_0014: Mono") && log_has("photo IMG_0015: Warm Test"),
              "each photo got the LUT it was shot with, not the one chosen when Canon got to it");
        CHECK(dot(0) == CANON_NAVY, "all done: no dots");
        shoot(21);                                   /* six at once */
        msleep(200);
        CHECK(dot(3) == COLOR_YELLOW && dot(4) != COLOR_YELLOW && sim_screen_has("wait") && sim_text_fg("wait") == COLOR_RED,
              "six waiting: four dots and a red wait");
        {   /* one left edge: the name, G and the progress box; the dots right of the progress */
            int yy, xx, name_x = 999, dot_x = 999, pct_x = 999;
            for (yy = 121; yy < 153; yy++) for (xx = 470; xx < 600; xx++) if (sim_bmp[yy][xx] != CANON_NAVY && xx < name_x) name_x = xx;
            for (xx = 470; xx < 600; xx++) if (sim_bmp[191][xx] == COLOR_YELLOW) { dot_x = xx; break; }
            for (xx = 470; xx < 600; xx++) if (sim_bmp[191][xx] != CANON_NAVY) { pct_x = xx; break; }
            CHECK(name_x == 482 && pct_x == 482 && dot_x == 536,
                  "name, G and the progress box at one left edge, the first dot 8 px right of the box (name %d, box %d, dot %d)", name_x, pct_x, dot_x);
        }
        {   /* clear space between the two rows: 177..178 empty under G */
            int yy, xx, clear = 1;
            for (yy = 177; yy <= 178; yy++) for (xx = 482; xx < 528; xx++) if (sim_bmp[yy][xx] != CANON_NAVY) clear = 0;
            CHECK(clear, "a gap of navy between the boxes and the progress row");
            CHECK(sim_bmp[203][500] != CANON_NAVY && sim_bmp[204][500] == CANON_NAVY, "all of it inside the cell's 85 rows (the progress box ends at 203)");
        }
        if (getenv("SIM_DUMP")) sim_dump(getenv("SIM_DUMP"));
        for (int k = 0; k < 6; k++) { make_picture(pic, W, H); sim_direct_fire(pic, W, H); sim_direct_wait(); }
        msleep(100);
        CHECK(!sim_screen_has("wait") && dot(0) == CANON_NAVY && log_has("photo IMG_0021: Warm Test"), "all six done, in order, the wait gone");

        pic_quality = 0x3010100; shoot(22);          /* M */
        pic_quality = 0x3010000; shoot(23);          /* L */
        msleep(100);
        CHECK(dot(0) == COLOR_YELLOW && dot(1) == CANON_NAVY, "an M shot gets no dot");
        make_picture(pic, W, H);
        CHECK(sim_direct_fire_size(pic, W, H, 1) == 0, "its encoder call is left alone");
        CHECK(sim_direct_fire(pic, W, H) == 1, "and the L after it is still matched");
        sim_direct_wait(); msleep(50);
        CHECK(log_has("photo IMG_0023: Warm Test"), "IMG_0023 logged");
        pic_quality = 0x4060000; shoot(24);          /* RAW alone: no encoder call */
        pic_quality = 0x3070000; shoot(25);          /* RAW + L */
        make_picture(pic, W, H); sim_direct_fire(pic, W, H); sim_direct_wait(); msleep(50);
        CHECK(log_has("photo IMG_0025: Warm Test") && !log_has("IMG_0024"), "RAW alone is not noted, RAW + L is");
        pic_quality = 0x3010000;
        lut_sel = 0; menu_poke(); shoot(26);
        lut_sel = WARM; menu_poke(); shoot(27);
        make_picture(pic, W, H); memcpy(ref, pic, (size_t)W * H * 2);
        CHECK(sim_direct_fire(pic, W, H) == 0 && !memcmp(pic, ref, (size_t)W * H * 2), "a shot with LUT OFF stays as shot");
        make_picture(pic, W, H);
        CHECK(sim_direct_fire(pic, W, H) == 1, "though the LUT is on again when Canon gets to it");
        sim_direct_wait(); msleep(50);
        CHECK(log_has("photo IMG_0027: Warm Test"), "and the next shot gets its LUT");
        shoot(28);
        CHECK(sim_direct_fire_size(pic, W, H, 1) == 0, "an L note, an M call: out of step");
        msleep(200);
        CHECK(log_has("out of step"), "logged");
        shoot(29);
        make_picture(pic, W, H); sim_direct_fire(pic, W, H); sim_direct_wait(); msleep(50);
        CHECK(log_has("photo IMG_0029: Warm Test"), "and in step again with the next shot");
        sim_ready = 1; msleep(2500);
        CHECK(log_has("series: ") && log_has("up to 6 waiting at once"), "series logged with the most waiting");

        /* the frame of beta 21: off centre, each photo its own */
        {
            ld_frame fa, fb; ld_frame_cfg c;
            int16_t *ma = malloc(ld_frame_bytes(5616, 3744)), *mb = malloc(ld_frame_bytes(5616, 3744));
            c.minw = 30; c.rough = 5; c.gate = 1; c.shift = 30; c.shot = 1000006; c.soft = 12; c.thin = 0;
            ld_frame_init(&fa, ma, 5616, 3744, &c);
            c.shot = 1000007;
            ld_frame_init(&fb, mb, 5616, 3744, &c);
            CHECK(abs(fa.bl - fa.br) > 8 || abs(fa.bt - fa.bb) > 8, "FRAME_SHIFT: one side wider than the other (l %d r %d t %d b %d)", fa.bl, fa.br, fa.bt, fa.bb);
            CHECK(fa.bl != fb.bl || fa.bt != fb.bt, "and another photo sits otherwise");
            c.shift = 300; c.shot = 1000006;
            ld_frame_init(&fa, ma, 5616, 3744, &c);
            CHECK(fa.lo < 0, "FRAME_MIN 0: a big shift takes the border off a side altogether");
            c.thin = 6;
            ld_frame_init(&fa, ma, 5616, 3744, &c);
            CHECK(fa.lo >= (6 + 6) * 16, "FRAME_MIN 6: however far, solid black at least 6 px (edge %d.%d px with the 6 px ramp)", fa.lo / 16, fa.lo % 16 * 10 / 16);
            c.shift = 30;
            {
                int k, bad = 0;
                for (k = 0; k < 200; k++) {
                    c.shot = 1000000 + (unsigned)k;
                    ld_frame_init(&fa, ma, 5616, 3744, &c);
                    if (fa.lo < (6 + 6) * 16) bad = 1;
                }
                CHECK(!bad, "200 photos, defaults: no side thinner than 6 px");
            }
            free(ma); free(mb);
        }

        /* beta 27 */
        t = cfg_text();
        CHECK(t && strstr(t, "HALATION=OFF") && strstr(t, "HALATION_AMOUNT=50") && strstr(t, "HALATION_FROM=80") &&
              strstr(t, "SCAN=OFF") && strstr(t, "SCAN_TARGET=5") && strstr(t, "SCAN_MAX=10"), "halation and scan keys in LUTDEV.CFG, both OFF");
        if (t) free(t);
        {   /* Canon's OLC event wakes the UI task: the cell back right after the redraw */
            struct event ev = { 0, LD_OLC_EVENT, 0, 0 };
            int t1, back = -1;
            sim_ready = 0; shoot(30); msleep(300);
            CHECK(batch_total == 1 && pct_shown(), "a photo in hand, its progress shown");
            msleep(30);
            bmp_fill(CANON_NAVY, 469, 113, 223, 98);
            t1 = get_ms_clock();
            CHECK(ld_keypress_raw((uintptr_t)&ev) == 1, "the OLC event is passed on to Canon");
            while (get_ms_clock() - t1 < 100) { if (sim_screen_has("Warm Test")) { back = get_ms_clock() - t1; break; } usleep(200); }
            CHECK(back >= 0 && back <= 6, "Canon redraws, its OLC event: the cell back in %d ms (a tick: up to 10)", back);
            make_picture(pic, W, H); sim_direct_fire(pic, W, H); sim_direct_wait();
            sim_ready = 1; msleep(2500);
        }
        {   /* halation: a glow beside a highlight, nothing far from it */
            uint8_t *a = malloc((size_t)W * H * 2), *b = malloc((size_t)W * H * 2);
            int x, y, near_x = W / 2 - 104, cy = H / 2, dv, far_same;
            hal_on = 1; menu_poke(); msleep(500);
            CHECK(sim_text_fg("H") == COLOR_GREEN1, "Halation on: H turns green");
            t = cfg_text(); CHECK(t && strstr(t, "HALATION=ON"), "and saved"); if (t) free(t);
            frame_on = 0; grain_on = 0; fade_on = 0; menu_poke(); msleep(1500);
            sim_ready = 0;
            hal_on = 0; shoot(31);
            hal_on = 1; shoot(32);
            for (int k = 0; k < 2; k++) {
                uint8_t *p = k ? b : a;
                make_picture(p, W, H);
                for (y = cy - 96; y < cy + 96; y++)                        /* a white window in the middle */
                    for (x = W / 2 - 96; x < W / 2 + 96; x += 2) {
                        uint8_t *q = p + ((size_t)y * W + x) * 2;
                        q[0] = 0; q[1] = 255; q[2] = 0; q[3] = 255;
                    }
                CHECK(sim_direct_fire(p, W, H) == 1, "photo %d in hand", 31 + k);
                sim_direct_wait();
            }
            msleep(100);
            CHECK(log_has("photo IMG_0031: Warm Test, ") && log_has("photo IMG_0032: Warm Test +halation"),
                  "each as shot: IMG_0031 without, IMG_0032 with halation");
            CHECK(log_has(" s (halation ") && !log_has("IMG_0031: Warm Test, 1024x640, 0.0 s (halation"),
                  "the log gives the halation's own time, only with halation");
            CHECK(ld_glow_bytes(5616, 3744) < 200 * 1024,
                  "halation memory for 5616 x 3744: %u KB (was 1928 KB)", (unsigned)(ld_glow_bytes(5616, 3744) / 1024));
            dv = (int)(int8_t)b[((size_t)cy * W + near_x) * 2 + 2] - (int)(int8_t)a[((size_t)cy * W + near_x) * 2 + 2];
            CHECK(dv >= 2 && b[((size_t)cy * W + near_x) * 2 + 1] >= a[((size_t)cy * W + near_x) * 2 + 1],
                  "8 px beside the window: redder (Cr +%d) and no darker", dv);
            far_same = !memcmp(a + ((size_t)40 * W) * 2, b + ((size_t)40 * W) * 2, (size_t)W * 2 * 40);
            CHECK(far_same, "far from it (rows 40..79): the same bytes");
            CHECK(!memcmp(a + ((size_t)cy * W + W / 2 - 8) * 2, b + ((size_t)cy * W + W / 2 - 8) * 2, 32),
                  "inside the highlight: not lit by itself");
            sim_ready = 1; msleep(2500);
            hal_on = 0;
            {   /* 1.0.1: beta 27's defaults 30 / 75 become 50 / 80; values of your own stay */
                cfg_hal_amount = 30; cfg_hal_thr = 75; ld_write_cfg(); ld_read_cfg();
                CHECK(cfg_hal_amount == 50 && cfg_hal_thr == 80, "an old card's halation 30 / 75 becomes 50 / 80");
                cfg_hal_amount = 40; cfg_hal_thr = 75; ld_write_cfg(); ld_read_cfg();
                CHECK(cfg_hal_amount == 40 && cfg_hal_thr == 75, "a halation of your own (40 / 75) stays");
                cfg_hal_amount = 50; cfg_hal_thr = 80; ld_write_cfg();
            }
            /* scan exposure: a dark frame brightened, never darkened */
            scan_on = 1; menu_poke(); msleep(300);
            sim_ready = 0; shoot(33);
            make_picture(a, W, H);
            for (y = 0; y < H; y++) for (x = 0; x < W * 2; x += 2) a[(size_t)y * W * 2 + x + 1] = (uint8_t)(a[(size_t)y * W * 2 + x + 1] / 4);
            memcpy(b, a, (size_t)W * H * 2);
            CHECK(sim_direct_fire(a, W, H) == 1, "a dark photo in hand");
            sim_direct_wait(); msleep(100);
            CHECK(log_has("photo IMG_0033: Warm Test +1.0EV"), "scan exposure: a dark frame +1.0 stop (SCAN_MAX)");
            {
                long sa = 0, sb = 0;
                for (x = 1; x < W * H * 2; x += 2) { sa += a[x]; sb += b[x]; }
                CHECK(sa > sb + (long)W * H / 2 * 8, "and brighter (mean Y %ld -> %ld)", sb / (W * H), sa / (W * H));
            }
            shoot(34);
            make_picture(a, W, H);
            sim_direct_fire(a, W, H); sim_direct_wait(); msleep(100);
            CHECK(log_has("photo IMG_0034: Warm Test, "), "a bright frame: left as metered");
            sim_ready = 1; msleep(2500);
            scan_on = 0; menu_poke();
            free(a); free(b);
        }
        {   /* beta 27b: Canon reaches its encoder before the UI task noted the shot */
            sim_ready = 0;
            sim_set_file_number(35);
            make_picture(pic, W, H);
            CHECK(sim_direct_fire(pic, W, H) == 1, "a call before its note: the photo still gets the LUT");
            sim_direct_wait(); msleep(400);
            CHECK(log_has("photo IMG_0035: Warm Test"), "and the log names its file (IMG_0035), not a bare \"photo:\"");
            sim_set_file_number(36); msleep(300);
            make_picture(pic, W, H); sim_direct_fire(pic, W, H); sim_direct_wait(); msleep(200);
            CHECK(log_has("photo IMG_0036: Warm Test") && shot_head == shot_tail, "the next shot noted as usual, no note left over");
            sim_ready = 1; msleep(2500);
        }
        free(pic); free(ref);
    }
    printf("%d failed\n", fails);
    return fails;
}
