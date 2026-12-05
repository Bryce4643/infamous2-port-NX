/* The in-game graphics menu (hz_menu.h). L+R+ZL+ZR held together opens and closes it.
 *
 *   Up / Down      move between settings
 *   A              on/off settings flip; number and choice settings start editing (value in yellow):
 *                  then Up / Down change it by one step, Left / Right by a big step, A or B ends editing
 *   Left / Right   (not editing) change the selected setting directly
 *   B              close (or end editing)
 *
 * Every change is applied while the game runs: through the engine's live setter where it registered one
 * (ps3_settings.h, the same path as logs/cmd.txt), else into the environment for the code that reads it on
 * its next pass (the detail ladder each second, for instance). Number edits apply 250 ms after the last
 * press so holding a direction does not restart frame generation on every step. "Save to env.txt" writes the
 * menu's values into env.txt, so they hold on the next start too. */
#include <hz_menu.h>
#include <hz_fps_hud.h>
#include <switch.h>
#include <ps3emu/ps3_settings.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define HZ_MENU_ENV "sdmc:/switch/infamous2-port/env.txt"

extern volatile int g_pad_overlay_open;   /* engine/libs/input/cellPad.c: the game sees a neutral pad */

enum { K_HEADER, K_INT, K_FLOAT, K_TOGGLE, K_CHOICE, K_ACTION };
enum { OFF_NONE, OFF_AT_MIN, OFF_AT_MAX };
enum { ACT_SAVE = 1, ACT_CLOSE };

typedef struct {
    const char *label, *key;
    int kind;
    double min, max, step, big;
    const char *def;        /* when the environment does not have it */
    int off_at;             /* which end of the range means "the feature off" */
    const char *off_text;   /* shown there, e.g. OFF / FULL */
    const char *off_value;  /* written there, e.g. 0 / -1 */
    const char *choices;    /* K_CHOICE: "off|fxaa|smaa"; K_INT/K_FLOAT: a unit suffix */
    const char *hint;
    int action;
} hz_menu_item;

static const hz_menu_item s_items[] = {
    {"FRAME RATE", 0, K_HEADER},
    {"FPS CAP", "PS3RECOMP_FPS_CAP", K_INT, 0, 60, 1, 5, "30", OFF_AT_MIN, "OFF", "0", "",
     "A, THEN UP/DOWN 1 FPS, LEFT/RIGHT 5"},
    {"FPS COUNTER", "HZ_FPS_HUD", K_TOGGLE, 0, 1, 1, 1, "1", 0, 0, 0, 0, "THE BASE/TOTAL FPS IN THE CORNER"},
    {"FRAME GENERATION", 0, K_HEADER},
    {"FRAME GEN", "PS3RECOMP_LSFG", K_TOGGLE, 0, 1, 1, 1, "0", 0, 0, 0, 0, "MORE PICTURES, NOT MORE GAME FRAMES"},
    {"FG MULTIPLIER", "PS3RECOMP_LSFG_MULTIPLIER", K_INT, 2, 4, 1, 1, "2", 0, 0, 0, "X", "2X = 30 TO 60 FPS"},
    {"FG MOTION DETAIL", "PS3RECOMP_LSFG_FLOW", K_INT, 25, 100, 5, 25, "25", 0, 0, 0, "%",
     "HIGHER: FEWER ARTIFACTS, MORE GPU TIME"},
    {"FG QUALITY MODE", "PS3RECOMP_LSFG_QUALITY", K_TOGGLE, 0, 1, 1, 1, "0", 0, 0, 0, 0, "MORE GPU TIME"},
    {"DETAIL", 0, K_HEADER},
    {"DETAIL REDUCTION", "HZ_DETAIL_STEP", K_INT, 0, 20, 1, 5, "0", OFF_AT_MIN, "NONE", "0", "",
     "THE GAME'S OWN DETAIL LADDER AS A FLOOR"},
    {"AUTO REDUCTION UP TO", "HZ_DETAIL_AUTO", K_INT, 0, 20, 1, 5, "0", OFF_AT_MIN, "OFF", "0", "",
     "MORE REDUCTION ONLY WHILE FPS IS LOW"},
    {"AUTO WHEN FPS BELOW", "HZ_DETAIL_AUTO_LOW", K_INT, 15, 30, 1, 5, "27", 0, 0, 0, "",
     "AUTO STEPS BACK ABOVE 29.5 FPS"},
    {"DETAIL DISTANCE", "HZ_DETAIL_LOD", K_FLOAT, 0.1, 1.05, 0.05, 0.25, "-1", OFF_AT_MAX, "FULL", "-1", "",
     "LOWER: OBJECTS SIMPLIFY CLOSER"},
    {"SUN SHADOW MAPS", "HZ_DETAIL_SHADOWS", K_INT, 0, 4, 1, 1, "-1", OFF_AT_MAX, "FULL", "-1", "",
     "SHADOW CASCADES AT MOST"},
    {"PICTURE", 0, K_HEADER},
    {"ANTI-ALIASING", "PS3RECOMP_AA", K_CHOICE, 0, 2, 1, 1, "off", 0, 0, 0, "off|fxaa|smaa", "SMOOTHS EDGES; SMAA COSTS MORE"},
    {"SHARPEN", "PS3RECOMP_SHARPEN", K_FLOAT, 0, 1, 0.1, 0.5, "0", OFF_AT_MIN, "OFF", "0", "", "SHARPENS THE PICTURE"},
    {"CPU TUNING", 0, K_HEADER},
    {"SPU TRIANGLE CULLING", "PS3RECOMP_MESH_TRIM", K_TOGGLE, 0, 1, 1, 1, "0", 0, 0, 0, 0, "ON: LESS GPU WORK"},
    {"GEOMETRY SAMPLED CHECK", "PS3RECOMP_ENG_GEOM_SPARSE", K_INT, 0, 32, 1, 4, "8", OFF_AT_MIN, "OFF", "0", "",
     "FULL CHECK EVERY ~N FRAMES"},
    {"GEOMETRY CHECK EVERY", "PS3RECOMP_ENG_GEOM_EVERY", K_INT, 1, 30, 1, 5, "4", OFF_AT_MIN, "OFF", "1", "",
     "SETTLED MESHES CHECKED EVERY N FRAMES"},
    {"TEXTURE CHECK EVERY", "PS3RECOMP_ENG_TEXHASH_EVERY", K_INT, 1, 30, 1, 5, "4", OFF_AT_MIN, "OFF", "1", "",
     "SETTLED TEXTURES CHECKED EVERY N FRAMES"},
    {"SHADOW CPU ROWS", "PS3RECOMP_VK_SHADOW_CPU_ROWS", K_TOGGLE, 0, 1, 1, 1, "1", 0, 0, 0, 0, "EXACT; SAVES CPU"},
    {"", 0, K_HEADER},
    {"SAVE TO ENV.TXT", 0, K_ACTION, 0, 0, 0, 0, 0, 0, 0, 0, 0, "KEEP THESE SETTINGS FOR THE NEXT START", ACT_SAVE},
    {"CLOSE", 0, K_ACTION, 0, 0, 0, 0, 0, 0, 0, 0, 0, "OR PRESS B / L+R+ZL+ZR", ACT_CLOSE},
};
enum { N_ITEMS = sizeof s_items / sizeof s_items[0] };

static double s_value[N_ITEMS];
static int s_sel = 1, s_editing, s_open, s_hud_on = 1, s_pending = -1;
static uint64_t s_pending_due, s_note_until;
static char s_note[HZ_MENU_COLS + 1];
static double s_fps = -1;
static Mutex s_view_lock;
static hz_menu_view s_view;
static volatile int s_visible;

int hz_menu_visible(void) { return __atomic_load_n(&s_visible, __ATOMIC_RELAXED); }
int hz_menu_hud_on(void) { return __atomic_load_n(&s_hud_on, __ATOMIC_RELAXED); }

int hz_menu_copy(hz_menu_view *view)
{
    if (!hz_menu_visible()) { view->open = 0; return 0; }
    mutexLock(&s_view_lock);
    memcpy(view, &s_view, sizeof *view);
    mutexUnlock(&s_view_lock);
    return view->open;
}

static uint64_t now_ms(void) { return armTicksToNs(armGetSystemTick()) / 1000000ull; }

static int choice_count(const char *c)
{
    int n = 1;
    for (; *c; ++c) n += *c == '|';
    return n;
}
static void choice_name(const char *c, int index, char *out, size_t size)
{
    for (int i = 0; i < index && c; ++i) { c = strchr(c, '|'); if (c) ++c; }
    size_t n = 0;
    if (c) while (c[n] && c[n] != '|') ++n;
    if (n >= size) n = size - 1;
    memcpy(out, c ? c : "", n);
    out[n] = 0;
}

static int is_off(const hz_menu_item *it, double v)
{
    return (it->off_at == OFF_AT_MIN && v <= it->min + 1e-6) || (it->off_at == OFF_AT_MAX && v >= it->max - 1e-6);
}

/* The value the environment holds now (or the item's default) as a menu position. */
static double read_value(const hz_menu_item *it)
{
    const char *e = getenv(it->key);
    if (!e || !*e) e = it->def;
    if (it->kind == K_CHOICE) {
        const int n = choice_count(it->choices);
        for (int i = 0; i < n; ++i) {
            char name[16];
            choice_name(it->choices, i, name, sizeof name);
            if (!strcasecmp(name, e)) return i;
        }
        return 0;
    }
    if (it->kind == K_TOGGLE) return strcmp(e, "0") != 0 && *e ? 1 : 0;
    double v = strtod(e, NULL);
    if (it->off_value && it->off_at && !strcmp(e, it->off_value))
        return it->off_at == OFF_AT_MIN ? it->min : it->max;
    if (it->off_at == OFF_AT_MAX && v < 0) return it->max;   /* -1 and friends: the feature off */
    if (v < it->min) v = it->min;
    if (v > it->max) v = it->max;
    return v;
}

/* The string the setting gets for a menu position. */
static void value_string(const hz_menu_item *it, double v, char *out, size_t size)
{
    if (it->kind == K_CHOICE) { choice_name(it->choices, (int)(v + 0.5), out, size); return; }
    if (it->kind == K_TOGGLE) { snprintf(out, size, "%d", v >= 0.5); return; }
    if (it->off_at && is_off(it, v)) { snprintf(out, size, "%s", it->off_value); return; }
    if (it->kind == K_INT) snprintf(out, size, "%d", (int)(v + (v >= 0 ? 0.5 : -0.5)));
    else snprintf(out, size, "%.2f", v);
}

/* What the menu shows for a value. */
static void value_label(const hz_menu_item *it, double v, char *out, size_t size)
{
    if (it->kind == K_CHOICE) {
        choice_name(it->choices, (int)(v + 0.5), out, size);
        for (char *c = out; *c; ++c) if (*c >= 'a' && *c <= 'z') *c -= 32;
        return;
    }
    if (it->kind == K_TOGGLE) { snprintf(out, size, "%s", v >= 0.5 ? "ON" : "OFF"); return; }
    if (it->off_at && is_off(it, v)) { snprintf(out, size, "%s", it->off_text); return; }
    if (it->kind == K_INT) snprintf(out, size, "%d%s", (int)(v + 0.5), it->choices ? it->choices : "");
    else snprintf(out, size, "%.2f%s", v, it->choices ? it->choices : "");
}

static void apply_item(int i)
{
    const hz_menu_item *it = &s_items[i];
    char v[32];
    if (!it->key) return;
    value_string(it, s_value[i], v, sizeof v);
    if (!strcmp(it->key, "HZ_FPS_HUD")) __atomic_store_n(&s_hud_on, s_value[i] >= 0.5, __ATOMIC_RELAXED);
    const int live = ps3_setting_applier(it->key) ? ps3_setting_apply(it->key, v) : (setenv(it->key, v, 1), 0);
    fprintf(stderr, "[menu] %s=%s (%s)\n", it->key, v, live ? "applied now" : "set");
}

static void flush_pending(void)
{
    if (s_pending >= 0) { apply_item(s_pending); s_pending = -1; }
}

static void note(const char *text)
{
    snprintf(s_note, sizeof s_note, "%s", text);
    s_note_until = now_ms() + 3000;
}

/* env.txt: each menu setting's line replaced (an active KEY= line first, else a commented #KEY= line),
 * the rest added at the end. Written beside it and renamed over it. */
static void save_env(void)
{
    static char in[96 * 1024], out[112 * 1024];
    size_t n = 0, o = 0;
    unsigned char done[N_ITEMS] = {0};
    FILE *f = fopen(HZ_MENU_ENV, "rb");
    if (f) { n = fread(in, 1, sizeof in - 1, f); fclose(f); }
    in[n] = 0;
    for (int pass = 0; pass < 2; ++pass) {   /* pass 0: active lines; pass 1: commented ones */
        char *line = in;
        while (*line) {
            char *end = strchr(line, '\n');
            const size_t len = end ? (size_t)(end - line) : strlen(line);
            const char *p = line + (pass && *line == '#' ? 1 : 0);
            for (int i = 0; i < N_ITEMS; ++i) {
                const hz_menu_item *it = &s_items[i];
                const size_t kl = it->key ? strlen(it->key) : 0;
                if (!kl || done[i] || strncmp(p, it->key, kl) || p[kl] != '=') continue;
                if (!pass && *line == '#') continue;
                char v[32], repl[96];
                value_string(it, s_value[i], v, sizeof v);
                const int rl = snprintf(repl, sizeof repl, "%s=%s", it->key, v);
                /* the line is rewritten in place: shift the rest of the buffer */
                const size_t tail = strlen(line + len);
                if (n - len + (size_t)rl >= sizeof in) break;
                memmove(line + rl, line + len, tail + 1);
                memcpy(line, repl, (size_t)rl);
                n = n - len + (size_t)rl;
                done[i] = 1;
                end = strchr(line, '\n');
                break;
            }
            if (!end) break;
            line = end + 1;
        }
    }
    memcpy(out, in, n); o = n;
    int added = 0;
    for (int i = 0; i < N_ITEMS; ++i) {
        const hz_menu_item *it = &s_items[i];
        char v[32];
        if (!it->key || done[i] || o + 128 >= sizeof out) continue;
        if (!added++) o += (size_t)snprintf(out + o, sizeof out - o, "%s# Saved from the in-game menu (L+R+ZL+ZR)\n",
                                            o && out[o - 1] != '\n' ? "\n" : "");
        value_string(it, s_value[i], v, sizeof v);
        o += (size_t)snprintf(out + o, sizeof out - o, "%s=%s\n", it->key, v);
    }
    f = fopen(HZ_MENU_ENV ".tmp", "wb");
    if (!f) { note("SAVE FAILED: CANNOT WRITE ENV.TXT"); return; }
    int ok = fwrite(out, 1, o, f) == o;
    if (fclose(f)) ok = 0;
    if (ok) { remove(HZ_MENU_ENV); ok = rename(HZ_MENU_ENV ".tmp", HZ_MENU_ENV) == 0; }
    fprintf(stderr, "[menu] env.txt saved (%zu bytes, %d line(s) added)\n", o, added);
    note(ok ? "SAVED TO ENV.TXT" : "SAVE FAILED");
}

static void layout(void)
{
    hz_menu_view v;
    char value[24];
    memset(&v, 0, sizeof v);
    v.open = s_open;
    if (s_fps >= 0) snprintf(v.text[0], sizeof v.text[0], " GRAPHICS MENU            BASE %4.1f FPS", s_fps);
    else snprintf(v.text[0], sizeof v.text[0], " GRAPHICS MENU");
    v.style[0] = HZ_MENU_TITLE;
    int r = 1;
    for (int i = 0; i < N_ITEMS && r < HZ_MENU_ROWS - 3; ++i, ++r) {
        const hz_menu_item *it = &s_items[i];
        if (it->kind == K_HEADER) {
            snprintf(v.text[r], sizeof v.text[r], " %s", it->label);
            v.style[r] = HZ_MENU_HEADER;
            continue;
        }
        if (it->kind == K_ACTION) value[0] = 0;
        else value_label(it, s_value[i], value, sizeof value);
        if (i == s_sel && s_editing) {
            char boxed[32];
            snprintf(boxed, sizeof boxed, "< %s >", value);
            snprintf(v.text[r], sizeof v.text[r], "   %-26s%15s ", it->label, boxed);
        } else {
            snprintf(v.text[r], sizeof v.text[r], "   %-28s%13s ", it->label, value);
        }
        v.style[r] = i == s_sel ? (s_editing ? HZ_MENU_EDITING : HZ_MENU_SELECTED) : HZ_MENU_NORMAL;
    }
    ++r;   /* a blank line */
    snprintf(v.text[r], sizeof v.text[r], " %s", now_ms() < s_note_until ? s_note : s_items[s_sel].hint ? s_items[s_sel].hint : "");
    v.style[r++] = HZ_MENU_HINT;
    snprintf(v.text[r], sizeof v.text[r], "%s", s_editing ? " UP/DOWN STEP  LEFT/RIGHT BIG STEP  A DONE"
                                                          : " UP/DOWN MOVE  A SELECT  B CLOSE");
    v.style[r++] = HZ_MENU_HINT;
    v.rows = r;
    for (int i = 0; i < r; ++i)
        for (char *c = v.text[i]; *c; ++c) {
            if (*c >= 'a' && *c <= 'z') *c -= 32;
            if ((unsigned char)*c < 32 || (unsigned char)*c > 95) *c = ' ';
        }
    mutexLock(&s_view_lock);
    s_view = v;
    mutexUnlock(&s_view_lock);
}

static void change(int i, int dir, int big)
{
    const hz_menu_item *it = &s_items[i];
    if (it->kind == K_HEADER || it->kind == K_ACTION) return;
    if (it->kind == K_TOGGLE) { s_value[i] = s_value[i] >= 0.5 ? 0 : 1; apply_item(i); return; }
    if (it->kind == K_CHOICE) {
        const int n = choice_count(it->choices);
        s_value[i] = (double)((((int)(s_value[i] + 0.5) + dir) % n + n) % n);
    } else {
        double v = s_value[i] + dir * (big ? it->big : it->step);
        if (v < it->min) v = it->min;
        if (v > it->max) v = it->max;
        if (it->kind == K_INT) v = (double)(long)(v + 0.5);
        else v = (double)(long)(v / it->step + 0.5) * it->step;   /* no drift from repeated float steps */
        if (v == s_value[i]) return;
        s_value[i] = v;
    }
    if (s_pending >= 0 && s_pending != i) flush_pending();
    s_pending = i;
    s_pending_due = now_ms() + 250;
}

static void move(int dir)
{
    int i = s_sel;
    for (int k = 0; k < N_ITEMS; ++k) {
        i = (i + dir + N_ITEMS) % N_ITEMS;
        if (s_items[i].kind != K_HEADER) { s_sel = i; return; }
    }
}

static void open_menu(void)
{
    for (int i = 0; i < N_ITEMS; ++i)
        if (s_items[i].key) s_value[i] = read_value(&s_items[i]);
    s_editing = 0;
    s_open = 1;
    g_pad_overlay_open = 1;
    layout();
    __atomic_store_n(&s_visible, 1, __ATOMIC_RELEASE);
    fprintf(stderr, "[menu] opened\n");
}

static void close_menu(void)
{
    flush_pending();
    s_editing = 0;
    s_open = 0;
    __atomic_store_n(&s_visible, 0, __ATOMIC_RELEASE);
    layout();
    fprintf(stderr, "[menu] closed\n");
}

static void *menu_thread(void *unused)
{
    (void)unused;
    PadState pad;
    padInitializeAny(&pad);
    svcSetThreadPriority(threadGetCurHandle(), 44);   /* it sleeps 16 ms at a time: answer at once when it wakes */
    const u64 combo = HidNpadButton_L | HidNpadButton_R | HidNpadButton_ZL | HidNpadButton_ZR;
    const u64 dirs[4] = {HidNpadButton_Up | HidNpadButton_StickLUp, HidNpadButton_Down | HidNpadButton_StickLDown,
                         HidNpadButton_Left | HidNpadButton_StickLLeft, HidNpadButton_Right | HidNpadButton_StickLRight};
    uint64_t dir_since[4] = {0}, dir_next[4] = {0}, release_by = 0, fps_tick = 0, fps_frames = 0, fps_at = 0;
    int combo_was = 0, releasing = 0;
    u64 held_was = 0;
    for (;;) {
        svcSleepThread(16000000ull);
        padUpdate(&pad);
        const u64 held = padGetButtons(&pad);
        const u64 down = held & ~held_was;
        held_was = held;
        const uint64_t now = now_ms();
        const int c = (held & combo) == combo;
        if (c && !combo_was) {
            if (s_open) { close_menu(); releasing = 1; release_by = now + 1500; }
            else { releasing = 0; open_menu(); }
        }
        combo_was = c;
        /* closed: the game gets the pad back once the buttons that closed the menu are up */
        if (releasing && (!held || now >= release_by)) { releasing = 0; if (!s_open) g_pad_overlay_open = 0; }
        if (!s_open) continue;
        if (now - fps_tick >= 500) {   /* the game's own frames a second, for the title line */
            const uint64_t f = hz_guest_frame_count();
            if (fps_tick && now > fps_at) s_fps = (double)(f - fps_frames) * 1000.0 / (double)(now - fps_at);
            fps_tick = now; fps_frames = f; fps_at = now;
        }
        int fire[4] = {0};
        for (int d = 0; d < 4; ++d) {
            if (!(held & dirs[d])) { dir_since[d] = 0; continue; }
            if (!dir_since[d]) { dir_since[d] = now; dir_next[d] = now + 350; fire[d] = 1; }
            else if (now >= dir_next[d]) { dir_next[d] = now + 70; fire[d] = 1; }
        }
        if (c) memset(fire, 0, sizeof fire);
        const hz_menu_item *it = &s_items[s_sel];
        if (s_editing) {
            if (fire[0]) change(s_sel, +1, 0);
            if (fire[1]) change(s_sel, -1, 0);
            if (fire[2]) change(s_sel, -1, 1);
            if (fire[3]) change(s_sel, +1, 1);
            if (down & (HidNpadButton_A | HidNpadButton_B)) { s_editing = 0; flush_pending(); }
        } else {
            if (fire[0]) { flush_pending(); move(-1); }
            if (fire[1]) { flush_pending(); move(+1); }
            if (fire[2]) change(s_sel, -1, 0);
            if (fire[3]) change(s_sel, +1, 0);
            if (down & HidNpadButton_A) {
                if (it->kind == K_TOGGLE) change(s_sel, +1, 0);
                else if (it->kind == K_INT || it->kind == K_FLOAT || it->kind == K_CHOICE) s_editing = 1;
                else if (it->action == ACT_SAVE) { flush_pending(); save_env(); }
                else if (it->action == ACT_CLOSE) { close_menu(); releasing = 1; release_by = now + 1500; continue; }
            } else if (down & HidNpadButton_B) {
                close_menu(); releasing = 1; release_by = now + 1500; continue;
            }
        }
        if (s_pending >= 0 && now >= s_pending_due) flush_pending();
        layout();
    }
    return NULL;
}

void hz_menu_start(void)
{
    static int started;
    pthread_t t;
    if (started) return;
    started = 1;
    mutexInit(&s_view_lock);
    { const char *e = getenv("HZ_FPS_HUD"); s_hud_on = !(e && !strcmp(e, "0")); }
    { const char *e = getenv("HZ_MENU"); if (e && !strcmp(e, "0")) return; }
    if (pthread_create(&t, NULL, menu_thread, NULL) == 0) {
        pthread_detach(t);
        fprintf(stderr, "[menu] graphics menu ready: hold L+R+ZL+ZR\n");
    } else {
        fprintf(stderr, "[menu] could not start the menu thread\n");
    }
}
