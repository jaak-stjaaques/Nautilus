/* SPDX-License-Identifier: GPL-3.0-only */
/* NAUTILUS: an FM-1 firmware on Dinghy. An instrument that climbs for ever.
 *
 * Every note is a Shepard tone: eight partials an octave apart, heard through a window. Let it rise and it rises, and
 * rises, and never gets anywhere. The CLIMB walks every voice up (or down) the scale for ever; OCT+ and OCT- walk it
 * by hand, and so does the SELECT knob, an endless knob for an endless staircase. The arp can speed up for ever (a
 * Risset rhythm), the progression can rise a step every time round, and it all comes back where it started.
 *
 *   HOME  the shell: CLIMB, WALK (STEPS, GLIDES, SLIDE), CENTER, WIDTH. HOME again: the climb stands still / goes on
 *   EDIT  the voice (ALGORITHM: PEARL, REED, WIND): its own knob, STRETCH, DRIFT, SPREAD. Hold EDIT: a new voice
 *   ENV   ATTACK, DECAY, SUSTAIN, RELEASE
 *   LFO   TARGET (TIDE, WIDTH, VIBRATO, TREMOLO, SPIN), RATE, DEPTH, SHAPE. LFO again: on / off
 *   ARP   PATTERN (UP .. SPIRAL, PARADOX), RATE, ACCEL (faster for ever, or slower), GATE. ARP again: on / off
 *   SEQ   REC, then keys (SEL: a rest). RATE, STEPS, SPIRAL (a step higher every time round), GATE. PLAY plays it
 *   FX    ECHO, TIME, HALL, SHIMMER (FX again: FEEDBACK, SIZE, DRY, RISE)
 *   GLO   KEY (or press a key), SCALE, VOICES, TEMPO (GLO again: MIDI CH, SYNC)
 *   SEL   HOLD: the notes stay; hold SEL: silence
 *   OCT+ / OCT-  a step up / down the stairs; held, on and on
 *
 * The files: nautilus.h (the Shepard voices, the climb, the arp and its Risset; the audio interrupt), effects.h and
 * shimmer.h (echo, hall, shimmer in parallel), scale.h (48 scales), this file (the notes, the keys, the progression,
 * the sounds, the pages). platform.c and the kit_*.h are Dinghy's. */
#include <stdint.h>
#define APP_NAME "NAUTILUS"
static void app_idle(void);
static void clock_rt(uint32_t st);
#define LCD_IDLE app_idle                       /* while the screen's DMA runs: MIDI in */
#define MIDI_RT_HOOK(st) clock_rt(st)           /* clock and transport as they arrive: kit_clock.h */
#define LCD_MIRROR 1                            /* FM-1 Mirror: kit_mirror.h */
#define CV_MAX (240u * 150u)
#define BACKUP_TAG0 'N'
#define BACKUP_TAG1 'A'
#include "platform.c"

#include "kit_clock.h"
#include "scale.h"
#include "nautilus.h"
#include "effects.h"

static void live_note(uint32_t on, uint32_t note, uint32_t vel);
static void live_panic(void);
static void midi_program(uint32_t p);
#define MIDI_NOTE(on, note, vel) live_note(on, note, vel)
#define MIDI_PANIC() live_panic()
#define MIDI_PROGRAM(p) midi_program(p)
#include "kit_midi.h"

/* ------------------------------------------------------------------------------------------------ the sound */
static int32_t output_level(int32_t sample)
{
    int32_t m = sample < 0 ? -sample : sample;  /* a soft ceiling (as LOOPHEADS) */
    if (m > 20000) {
        int32_t excess = m - 20000;
        m = 20000 + 12000 * excess / (12000 + excess);
    }
    return sample < 0 ? -m : m;
}

static const int32_t engine_gain[ENGINES] = {15000, 14000, 40000};   /* Q15: four voices at once stay under the ceiling */

static void app_audio(int32_t *out, uint32_t frames)
{
    clock_audio(frames);
    voices_block(out, frames);
    int32_t g = engine_gain[pat.engine % ENGINES];
    for (uint32_t i = 0; i < 2u * frames; i++) out[i] = mul15(out[i], g);
    effects_process(out, frames);
    int32_t vol = midi_vol_q15();
    for (uint32_t i = 0; i < 2u * frames; i++) out[i] = (output_level(out[i]) * vol) >> 15;
}

#include "kit_mirror.h"
#define BACKUP_STOP() (live_panic(), clock_stop())
#include "kit_backup.h"

/* ---------------------------------------------------------------------------------------------- settings
 * The key, the scale and the voices are the music, not the sound: they stay when another sound is loaded, and SAVE
 * keeps them with the MIDI settings. */
#define LONG_MS 700u
#define EDIT_HOLD_MS 300u
#define SET_VER 1u
static struct { uint8_t ver, ch, sync_int, tempo, key, scale, voices, pad; } set = {SET_VER, 0, 0, 90, 0, 1, 4, 0};

static char *put_num(char *p, int32_t v, int sign)
{
    char tmp[12];
    uint32_t n = 0, u = (uint32_t)(v < 0 ? -v : v);
    if (v < 0) *p++ = '-';
    else if (sign && v > 0) *p++ = '+';
    do { tmp[n++] = (char)('0' + u % 10u); u /= 10u; } while (u);
    while (n) *p++ = tmp[--n];
    *p = 0;
    return p;
}

static char *put_str(char *p, const char *s)
{
    while (*s) *p++ = *s++;
    *p = 0;
    return p;
}

static const char *const pc_names[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
static const char *pc_name(int32_t pitch_q8) { int32_t n = ((pitch_q8 + 128) >> 8) % 12; return pc_names[n < 0 ? n + 12 : n]; }

static void scale_apply(void)
{
    scale_select(set.scale);
    scale_now.transpose = (int8_t)set.key;
    retune_seq++;
}

static int32_t lowest_note(void) { return 53; }   /* F3, the lowest key */

/* ------------------------------------------------------------------------------------------------- the sounds
 * 8 to start from and 8 USER slots that SAVE fills. A sound is the voice, the window, the climb, the envelope, the
 * LFO, the arp and the FX. */
#define FACTORY 8u
#define USERS 8u
static const char *const factory_names[FACTORY] = {
    "ENDLESS STAIR", "RISSET FALL", "CATHEDRAL", "TRADE WIND", "BARBER POLE", "FOREVER FASTER", "PARADOX",
    "DEEP CHAMBER"
};
/* engine chr stretch drift | spread walk center width | climb accel | attack decay sustain release |
 * lfo-to rate depth shape | pattern arate gate lfo-on | arp-on echo etime hall | shim fdbk size dry | rise */
static const patch_t factory[FACTORY] = {
    {ENG_PEARL, 0, 0, 10,    40, WALK_STEPS, 50, 80,   6, 0,    30, 50, 80, 62,
     LT_TIDE, 20, 30, LS_SINE,   AP_UP, 3, 60, 0,    0, 25, 5, 50,    0, 40, 70, 90,   0, {0}},
    {ENG_PEARL, 20, 0, 15,   60, WALK_SLIDE, 55, 90,   -3, 0,   45, 60, 85, 70,
     LT_SPIN, 25, 50, LS_SINE,   AP_UP, 3, 60, 1,    0, 0, 7, 70,     30, 40, 85, 85,  0, {0}},
    {ENG_PEARL, 70, 10, 20,  50, WALK_GLIDES, 40, 70,  3, 0,    65, 60, 90, 75,
     LT_TIDE, 15, 20, LS_SINE,   AP_UP, 3, 60, 0,    0, 0, 7, 85,     15, 40, 95, 80,  0, {0}},
    {ENG_WIND, 20, 0, 30,    70, WALK_SLIDE, 60, 75,   2, 0,    55, 60, 90, 75,
     LT_TIDE, 18, 60, LS_SINE,   AP_UP, 3, 60, 1,    0, 0, 7, 60,     0, 40, 80, 90,   0, {0}},
    {ENG_REED, 60, 0, 10,    100, WALK_SLIDE, 55, 85,  7, 0,    20, 50, 85, 50,
     LT_SPIN, 40, 80, LS_RISE,   AP_UP, 3, 60, 1,    0, 20, 5, 40,    0, 35, 60, 90,   0, {0}},
    {ENG_PEARL, 30, 0, 10,   50, WALK_STEPS, 55, 70,   0, 2,    8, 45, 70, 45,
     LT_TIDE, 20, 20, LS_SINE,   AP_UP, 3, 50, 0,    1, 30, 5, 45,    10, 45, 70, 90,  0, {0}},
    {ENG_REED, 30, 0, 10,    80, WALK_STEPS, 50, 65,   -4, 0,   10, 45, 75, 55,
     LT_TIDE, 20, 20, LS_SINE,   AP_PARADOX, 1, 70, 0, 1, 25, 7, 55,    0, 40, 75, 90,   0, {0}},
    {ENG_PEARL, 10, 25, 40,  40, WALK_GLIDES, 22, 40,  -2, 0,   70, 70, 95, 80,
     LT_WIDTH, 12, 40, LS_TRIANGLE, AP_UP, 3, 60, 1,  0, 0, 7, 70,     20, 40, 90, 85,  1, {0}},
};
static struct { uint32_t magic; patch_t user[USERS]; } store;
#define PRESET_MAGIC 0x4E415531u                /* "NAU1" */
#define PRESET_BLOB 0u
static uint8_t preset, last_user = FACTORY;

static void preset_name(uint8_t p, char *b)
{
    if (p < FACTORY) { put_str(b, factory_names[p]); return; }
    put_str(b, "USER ");
    b[5] = (char)('1' + p - FACTORY);
    b[6] = 0;
}

#define ECHOS 9u
static int patch_ok(const patch_t *s)           /* a sound read from flash, checked value by value */
{
    return s->engine < ENGINES && s->chr <= 100 && s->stretch <= 100 && s->drift <= 100 && s->spread <= 100 &&
           s->walk < WALKS && s->center <= 100 && s->width <= 100 && s->climb >= -9 && s->climb <= 9 &&
           s->accel >= -5 && s->accel <= 5 && s->attack <= 100 && s->decay <= 100 && s->sustain <= 100 &&
           s->release <= 100 && s->lfo_target < LFO_TARGETS && s->lfo_rate <= 100 && s->lfo_depth <= 100 &&
           s->lfo_shape < LFO_SHAPES && s->arp_pattern < ARP_PATTERNS && s->arp_rate < ARP_RATES && s->gate >= 5 &&
           s->gate <= 100 && s->lfo_on <= 1 && s->arp_on <= 1 && s->echo <= 100 && s->echo_time < ECHOS &&
           s->hall <= 100 && s->shimmer <= 100 && s->feedback <= 90 && s->size <= 100 && s->dry <= 100 && s->rise <= 1;
}

static void preset_load(uint8_t p)
{
    if (p >= FACTORY + USERS) p = 0;
    preset = p;
    patch_t next = p < FACTORY ? factory[p] : store.user[p - FACTORY];
    if (!patch_ok(&next)) next = factory[p % FACTORY];
    pat = next;
    if (p >= FACTORY) last_user = p;
}

static void presets_init(void)
{
    if (blob_load(PRESET_BLOB, &store, sizeof store) < 0 || store.magic != PRESET_MAGIC) {
        store.magic = PRESET_MAGIC;
        for (uint32_t i = 0; i < USERS; i++) store.user[i] = factory[i];
    }
    for (uint32_t i = 0; i < USERS; i++) if (!patch_ok(&store.user[i])) store.user[i] = factory[i];
}

static void midi_program(uint32_t p) { preset_load((uint8_t)(p % (FACTORY + USERS))); }

/* ------------------------------------------------------------------------------------- the derived settings */
static const uint8_t echo_clocks[ECHOS] = {3, 4, 6, 8, 9, 12, 18, 24, 36};
static const char *const echo_names[ECHOS] = {"1/32", "1/16 T", "1/16", "1/8 T", "1/16 D", "1/8", "1/8 D", "1/4", "1/4 D"};
static const uint16_t climb_ticks[9] = {768, 384, 192, 96, 48, 24, 12, 6, 3};   /* |CLIMB| 1..9: 8 bars .. 1/32 */
static const char *const climb_names[9] = {"8 BARS", "4 BARS", "2 BARS", "1 BAR", "1/2", "1/4", "1/8", "1/16", "1/32"};

static uint32_t blocks_of(uint32_t ms) { uint32_t b = ms * 2756u / 1000u; return b ? b : 1u; }
static uint32_t lfo_mhz(void)                   /* 0.02 .. 10 Hz, in thousandths */
{
    uint32_t e = pat.lfo_rate * 9u * 768u / 100u, oct = e / 768u;
    return ((20u * (exp2_q30[e % 768u] >> 14)) >> 16) << oct;
}
static uint32_t bpm_now(void) { uint32_t b = (clock_bpm10() + 5u) / 10u; return b < 30u ? 30u : b > 300u ? 300u : b; }
static int32_t center_note(void) { return 40 + pat.center * 50 / 100; }   /* E2 .. F#6: the window's middle */
static uint32_t width_tenths(void) { return 80u * 256u / (1024u - pat.width * 768u / 100u); }   /* octaves x 10 */
static uint32_t isqrt(uint32_t v) { uint32_t r = 0, b = 1u << 30; while (b > v) b >>= 2; while (b) { if (v >= r + b) { v -= r + b; r = (r >> 1) + b; } else r >>= 1; b >>= 2; } return r; }

static uint8_t climb_still;                     /* HOME again: the climb stands still */
static void sound_publish(void)
{
    atk_step = ENV_ONE / (int32_t)blocks_of(time_ms[pat.attack]);
    dec_fall = (int32_t)fall_q24[pat.decay > 99u ? 99u : pat.decay];
    sus_lvl = ENV_ONE / 100 * pat.sustain;   /* (no 64-bit division on the chip: no libgcc) */
    rel_fall = (int32_t)fall_q24[pat.release > 99u ? 99u : pat.release];
    center_q8 = center_note() * 256;
    wscale = 1024 - pat.width * 768 / 100;
    chr_q15 = pat.chr * 327;
    stretch_q8 = pat.stretch * 77 / 100;        /* up to 0.3 semitones an octave */
    drift_q8 = pat.drift * 26 / 100;            /* up to 10 cents */
    spread_q15 = pat.spread * 327;
    {   /* WIND's band: BREATH 0 a whistle .. 100 a hiss; the gain keeps it as loud as a sine */
        uint32_t e = pat.chr * 5u * 768u / 100u, k = (96u * (exp2_q30[e % 768u] >> 14) >> 16) << (e / 768u);
        if (k < 16u) k = 16u;
        if (k > 12000u) k = 12000u;
        wind_k = (int32_t)k;
        wind_gain = (int32_t)(149u * isqrt(((65536u - k) << 8) / k) / 16u);   /* Q8: ~11000 RMS, whatever the band */
    }
    lfo_inc = lfo_mhz() * 97392u / 1000u;
    lfo_on_now = pat.lfo_on;
    uint32_t bpm = bpm_now(), tick = 110250u / bpm;   /* frames a tick (24 a quarter) */
    int32_t c = climb_still ? 0 : pat.climb;
    walk_dir = c > 0 ? 1 : c < 0 ? -1 : 0;
    walk_period = climb_ticks[(c < 0 ? -c : c ? c : 1) - 1] * tick;
    lever_period = (pat.walk == WALK_SLIDE ? 8u : 6u) * tick;   /* (SLIDE: an octave a bar) */
    arp_tick_frames = arp_div[pat.arp_rate % ARP_RATES] * tick;
    voices_now = set.voices;
    /* the FX */
    static uint32_t previous = ~0u, hall_prev = ~0u;
    shim_amount = pat.shimmer;
    shim_step = pat.rise ? 32768u : 65536u;
    dry_q15 = pat.dry * 327;
    uint32_t hs = (uint32_t)pat.hall | (uint32_t)pat.size << 8;
    if (hs != hall_prev) { hall_prev = hs; hall_configure(pat.hall != 0, (uint8_t)(40u + pat.size * 70u / 100u), 40, pat.hall); }
    uint32_t state = bpm | (uint32_t)pat.echo_time << 9 | (uint32_t)pat.feedback << 13 | (uint32_t)pat.echo << 20;
    if (state == previous) return;
    previous = state;
    delay_configure(pat.echo != 0, delay_tempo_samples(bpm, echo_clocks[pat.echo_time % ECHOS]), pat.feedback, pat.echo);
}

/* ---------------------------------------------------------------------------------------------- the notes
 * What sounds is a set of steps of the scale: the keys held, the notes HOLD keeps, MIDI's, the progression's. Without
 * the arp each step is a voice (the set's changes become note on / off for the interrupt); with it, the set is what
 * the arp plays. A step is kept as a bit: steps -64 .. 63. */
#define STEP_LO (-64)
typedef struct { uint32_t w[4]; } stepset_t;
static void ss_add(stepset_t *s, int32_t st) { st -= STEP_LO; if (st >= 0 && st < 128) s->w[st >> 5] |= 1u << (st & 31); }
static void ss_del(stepset_t *s, int32_t st) { st -= STEP_LO; if (st >= 0 && st < 128) s->w[st >> 5] &= ~(1u << (st & 31)); }
static int ss_has(const stepset_t *s, int32_t st) { st -= STEP_LO; return st >= 0 && st < 128 && (s->w[st >> 5] >> (st & 31) & 1u); }
static int ss_empty(const stepset_t *s) { return !(s->w[0] | s->w[1] | s->w[2] | s->w[3]); }
static int ss_same(const stepset_t *a, const stepset_t *b) { for (int i = 0; i < 4; i++) if (a->w[i] != b->w[i]) return 0; return 1; }

static stepset_t keys_set, hold_set, midi_set, sounding;
static uint8_t hold_on;
static int32_t seq_note = -999;                 /* the progression's note sounding now (-999: none) */
static uint8_t midi_held[128 / 8];
static int32_t midi_step_of[128];
static uint8_t last_out = 0;                    /* the last note sent out (MIDI): the arp's */

static void ev_push(uint8_t type, uint8_t id, int32_t step, int32_t extra, int32_t vel)
{
    if (ev_w - ev_r >= EV_N) return;
    note_ev_t *e = &ev_q[ev_w % EV_N];
    e->type = type; e->id = id; e->step = (int16_t)step; e->extra = (int16_t)extra; e->vel = (int16_t)vel;
    ev_w++;
}

static uint8_t midi_out_note(int32_t step) { return (uint8_t)(60 + (note_pitch(step, 0) + 128) / 256 % 12); }
static uint8_t sent_note[128];                  /* the note each step sent out (the CLIMB may have moved it since) */

static stepset_t published;
static uint8_t arp_was_on;
static void notes_update(void)
{
    stepset_t want = keys_set;
    for (int i = 0; i < 4; i++) want.w[i] |= hold_set.w[i] | midi_set.w[i];
    if (seq_note != -999) ss_add(&want, seq_note);
    uint32_t ch = midi_out_ch();
    if (pat.arp_on) {
        if (!arp_was_on || !ss_same(&want, &published)) {
            int16_t list[ARP_MAX];
            uint32_t n = 0;
            for (int32_t st = 0; st < 128 && n < ARP_MAX; st++) if (want.w[st >> 5] >> (st & 31) & 1u) list[n++] = (int16_t)(st + STEP_LO);
            uint32_t had = arp_n;
            arp_n = 0;
            for (uint32_t i = 0; i < n; i++) arp_list[i] = list[i];
            arp_n = n;
            if (!had && n) arp_restart = 1;
            published = want;
        }
        if (!arp_was_on) { ev_push(EV_ALL_OFF, 0, 0, 0, 0); sounding = (stepset_t){{0}}; arp_restart = 1; }
        arp_was_on = 1;
        arp_on_now = 1;
        return;
    }
    if (arp_was_on) { arp_was_on = 0; arp_on_now = 0; arp_n = 0; ev_push(EV_ALL_OFF, 0, 0, 0, 0); }
    for (int32_t st = 0; st < 128; st++) {
        uint32_t a = want.w[st >> 5] >> (st & 31) & 1u, b = sounding.w[st >> 5] >> (st & 31) & 1u;
        if (a == b) continue;
        int32_t step = st + STEP_LO;
        if (b) { ev_push(EV_OFF, (uint8_t)(st), 0, 0, 0); if (sent_note[st]) midi_send(0x80u | ch, sent_note[st], 0); sent_note[st] = 0; }
        else { ev_push(EV_ON, (uint8_t)(st), step, 0, 30000); sent_note[st] = midi_out_note(step); midi_send(0x90u | ch, sent_note[st], 100); }
    }
    sounding = want;
}

static void midi_all_off(void)                  /* every note this sent, off */
{
    uint32_t ch = midi_out_ch();
    for (uint32_t i = 0; i < 128u; i++) if (sent_note[i]) { midi_send(0x80u | ch, sent_note[i], 0); sent_note[i] = 0; }
    if (last_out) { midi_send(0x80u | ch, last_out, 0); last_out = 0; }
}

static void arp_switched(void)                  /* ARP on or off: the set plays again from nothing */
{
    midi_all_off();
    ev_push(EV_ALL_OFF, 0, 0, 0, 0);
    sounding = (stepset_t){{0}};
    arp_restart = 1;
}

static void midi_arp_out(void)                  /* the arp's notes out over MIDI (the interrupt can't send) */
{
    static uint32_t mo_r;
    uint32_t ch = midi_out_ch();
    while (mo_r != mo_w) {
        uint32_t i = mo_r % MIDI_OUT_N;
        if (last_out) midi_send(0x80u | ch, last_out, 0);
        last_out = mo_note[i];
        midi_send(0x90u | ch, last_out, mo_on[i] > 127u ? 127u : mo_on[i]);
        mo_r++;
    }
}

/* ---------------------------------------------------------------------------------- the progression (SEQ) */
#define SEQ_MAX 16u
#define SEQ_REST (-128)
static const uint8_t seq_ticks[] = {6, 12, 24, 48, 96};
static const char *const seq_rate_names[] = {"1/16", "1/8", "1/4", "1/2", "1 BAR"};
#define SEQ_RATES (sizeof seq_ticks)
static struct { int8_t note[SEQ_MAX]; uint8_t n, rate, gate; int8_t spiral; } seq = {{0}, 0, 1, 80, 0};
static uint8_t rec_on, rec_fresh;
static int32_t seq_step = -1, seq_loop;         /* the step sounding (-1: none), how many times round */

static void seq_record(int32_t step)            /* (SEQ_REST: a rest) */
{
    if (rec_fresh) { seq.n = 0; rec_fresh = 0; }
    if (seq.n < SEQ_MAX) seq.note[seq.n++] = (int8_t)clampi(step, -127, 127);
}

static void seq_poll(void)
{
    if (!clk_run || !seq.n) { seq_step = -1; seq_note = -999; return; }
    uint32_t per = seq_ticks[seq.rate % SEQ_RATES], t = clk_tick, i = t / per;
    seq_step = (int32_t)(i % seq.n);
    seq_loop = (int32_t)(i / seq.n);
    uint32_t in = t % per, on = seq.gate >= 100u || in * 100u < per * seq.gate;
    int8_t st = seq.note[seq_step];
    int32_t sz = scale_now.size ? scale_now.size : 1, rise = (int32_t)((seq_loop * seq.spiral) % sz);   /* (SPIRAL: an */
    seq_note = st == SEQ_REST || !on ? -999 : st + rise;                                                /* octave is the same) */
}

/* ---------------------------------------------------------------------------------------------- MIDI in */
static void live_note(uint32_t on, uint32_t note, uint32_t vel)
{
    (void)vel;
    note &= 127u;
    if (on) {
        midi_held[note / 8u] |= (uint8_t)(1u << (note % 8u));
        midi_step_of[note] = scale_note_step((int32_t)note);
        ss_add(&midi_set, midi_step_of[note]);
        if (rec_on) seq_record(midi_step_of[note]);
    } else if (midi_held[note / 8u] >> (note % 8u) & 1u) {
        midi_held[note / 8u] &= (uint8_t)~(1u << (note % 8u));
        int32_t st = midi_step_of[note], still = 0;
        for (uint32_t n = 0; n < 128u; n++) if ((midi_held[n / 8u] >> (n % 8u) & 1u) && midi_step_of[n] == st) still = 1;
        if (!still) ss_del(&midi_set, st);
    }
}
static void live_panic(void)
{
    for (uint32_t i = 0; i < sizeof midi_held; i++) midi_held[i] = 0;
    midi_set = hold_set = (stepset_t){{0}};
    hold_on = 0;
    midi_all_off();
    ev_push(EV_ALL_OFF, 0, 0, 0, 0);
    sounding = (stepset_t){{0}};
    arp_n = 0;
}

/* -------------------------------------------------------------------------------------------- the screen
 * As LOOPHEADS, BUOY, PLUMB, CLEPSYDRA, SWELL: IBM Plex Mono, the title and the battery on top, the NOTE LINE under it
 * on every page (the notes, and a barber pole that turns as the staircase climbs), a picture, the four knobs numbered
 * underneath, a hint at the bottom. The colours are the shell's: pearl (the voices), coral (the climb), sea (the air
 * the effects make). */
#include "ui_font.h"
#include "nautilus_boot_logo.h"

#define C_BG RGB(10, 12, 24)
#define C_PEARL RGB(236, 226, 216)
#define C_PEARL_DIM RGB(96, 94, 104)
#define C_CORAL RGB(248, 164, 112)
#define C_CORAL_DIM RGB(118, 70, 54)
#define C_SEA RGB(104, 204, 200)
#define C_SEA_DIM RGB(40, 84, 92)
#define C_LILAC RGB(184, 160, 240)
#define C_KEY RGB(236, 234, 228)
#define C_OFF RGB(136, 142, 158)
#define C_RULE RGB(40, 46, 64)
#define C_GRAPH RGB(22, 26, 42)
#define C_SHELL RGB(74, 68, 84)
#define UI_LEFT 15u
#define UI_WIDTH 210u
#define UI_FOOTER_Y 218u
#define UI_BATTERY_WIDTH 27u
#define LINE_Y 46u
#define PIC_Y 66u
#define PIC_H 64u
#define ROW_Y 136u
#define ROW_H 19u
#define BOOT_LOGO_MS 1800u
#define BOX_X 8u
#define BOX_W 224u

static const uint16_t voice_colour[VOICES_MAX] = {C_PEARL, C_CORAL, C_SEA, C_LILAC};

enum { P_HOME, P_ARP, P_SEQ, P_EDIT, P_ENV, P_LFO, P_FX, P_GLO };
static uint8_t fx_page2, glo_page2;

static void ui_text(uint32_t x, uint32_t y, uint32_t width, const felucca_font_t *font, const char *text, uint16_t color, int align)
{
    draw_text_box_bg(x, y, width, font, text, color, align, C_BG);
}
static void ui_divider(uint32_t y, uint16_t color) { lcd_fill(UI_LEFT, y, UI_WIDTH, 1, color); }
static void ui_footer(const char *hint, uint16_t color) { ui_text(UI_LEFT, UI_FOOTER_Y, UI_WIDTH, &UI_SMALL, hint, color, 1); }

static void ui_row(uint32_t knob, const char *label, const char *value, uint16_t value_colour)
{
    char n[3] = {(char)('1' + knob), ' ', 0};
    cv_begin(UI_WIDTH, UI_BODY.h, C_BG);
    if (*label) {
        int32_t x = cv_text(0, 0, &UI_BODY, n, C_OFF, C_BG);
        cv_text(x, 0, &UI_BODY, label, C_KEY, C_BG);
        cv_text((int32_t)UI_WIDTH - text_w(&UI_BODY, value), 0, &UI_BODY, value, value_colour, C_BG);
    }
    cv_blit(UI_LEFT, ROW_Y + knob * ROW_H);
}

#if !BOARD_SMK37
static uint8_t read_battery_level(uint32_t now)
{
    static uint32_t last_read;
    static int32_t average;
    static uint8_t level = UINT8_MAX;
    if (now - last_read >= 250u) {
        last_read = now;
        int32_t raw = fm1_adc_read(FM1_ADC_BATT);
        if (raw > 0) {
            average = average ? average + (raw * 16 - average) / 4 : raw * 16;
            level = average >= 591 * 16 ? 3 : average >= 561 * 16 ? 2 : average >= 531 * 16 ? 1 : 0;
        }
    }
    return level;
}

static void draw_battery(uint8_t level)
{
    uint16_t outline = level == UINT8_MAX ? C_RULE : C_OFF;
    cv_begin(UI_BATTERY_WIDTH, 12, C_BG);
    cv_rect(0, 0, 24, 12, outline);
    cv_rect(1, 1, 22, 10, C_BG);
    cv_rect(24, 4, 3, 4, outline);
    if (level != UINT8_MAX)
        for (uint32_t i = 0; i < level; i++) cv_rect(3 + i * 6, 3, 5, 6, C_CORAL);
    cv_blit(UI_LEFT + UI_WIDTH - UI_BATTERY_WIDTH, 17);
}
#endif

static void draw_boot_logo(void)
{
    lcd_fill(0, 0, 240, 240, C_BG);
    uint32_t run = 0, remaining = 0;
    uint16_t color = 0;
    for (uint32_t y = 0; y < BOOT_LOGO_HEIGHT; y += cv_h) {
        cv_begin(BOOT_LOGO_WIDTH, BOOT_LOGO_HEIGHT - y, C_BG);
        uint16_t *pixel = cv_px;
        uint32_t pixels = cv_w * cv_h;
        while (pixels) {
            if (!remaining) {
                remaining = boot_logo_runs[run++];
                color = swap16(boot_logo_runs[run++]);
            }
            uint32_t count = remaining < pixels ? remaining : pixels;
            remaining -= count;
            pixels -= count;
            while (count--) *pixel++ = color;
        }
        cv_blit(BOOT_LOGO_X, BOOT_LOGO_Y + y);
    }
    ui_text(UI_LEFT, 214, UI_WIDTH, &UI_SMALL, "v" APP_VER, C_OFF, 1);
}

static void fmt(char *b, int32_t v, const char *unit) { put_str(put_num(b, v, 0), unit); }
static void fmt_ms(char *b, uint32_t ms)
{
    if (ms < 1000u) { fmt(b, (int32_t)ms, " MS"); return; }
    char *p = put_num(b, (int32_t)(ms / 1000u), 0);
    if (ms < 10000u && ms % 1000u) { *p++ = '.'; *p++ = (char)('0' + ms % 1000u / 100u); }
    put_str(p, " S");
}
static void fmt_hz(char *b, uint32_t mhz)
{
    char *p;
    if (mhz < 1000u) { p = put_str(b, "0."); *p++ = (char)('0' + mhz / 100u); *p++ = (char)('0' + mhz / 10u % 10u); put_str(p, " HZ"); return; }
    p = put_num(b, (int32_t)(mhz / 1000u), 0);
    *p++ = '.'; *p++ = (char)('0' + mhz % 1000u / 100u);
    put_str(p, " HZ");
}

static void cv_disc(int32_t cx, int32_t cy, int32_t r, uint16_t c)
{
    for (int32_t dy = -r; dy <= r; dy++)
        for (int32_t dx = -r; dx <= r; dx++)
            if (dx * dx + dy * dy <= r * r + r / 2) cv_pset(cx + dx, cy + dy, c);
}

static uint16_t dim(uint16_t c, int32_t a)      /* a colour at a (Q15) of its brightness, over the background */
{
    int32_t r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31, br = 1, bg = 3, bb = 3;   /* (C_BG, in 565) */
    r = br + (r - br) * a / 32767; g = bg + (g - bg) * a / 32767; b = bb + (b - bb) * a / 32767;
    return (uint16_t)(r << 11 | g << 5 | b);
}

static const char *climb_text(char *b, int32_t c)
{
    if (!c) return "STILL";
    put_str(put_str(b, c > 0 ? "UP " : "DOWN "), climb_names[(c < 0 ? -c : c) - 1]);
    return b;
}

/* the notes sounding, by name, lowest pitch class first: "C  E  G" (none: "") */
static char *notes_text(char *b, uint32_t max_names)
{
    uint32_t seen = 0, n = 0;
    char *q = b;
    *q = 0;
    for (int32_t pcs = 0; pcs < 12; pcs++)
        for (uint32_t k = 0; k < VOICES_MAX; k++) {
            if (vc[k].level_now < 600 || k >= set.voices) continue;
            int32_t p = ((vc[k].pc_now + 128) >> 8) % 12;
            if (p != pcs || (seen >> p & 1u) || n >= max_names) continue;
            seen |= 1u << p;
            if (n++) q = put_str(q, " ");
            q = put_str(q, pc_names[p]);
        }
    return b;
}

/* --- the NOTE LINE, on every page: the notes (HOME: the key and the scale), and the barber pole */
static int32_t pole_pos(void) { return walk_steps * 512 + slide_q8 * 2; }
static void draw_note_line(uint8_t page)
{
    char b[40];
    cv_begin(UI_WIDTH, 16, C_BG);
    if (page == P_HOME) {
        char *q = put_str(b, pc_names[set.key % 12u]);
        q = put_str(q, " ");
        int32_t x = cv_text(0, 1, &UI_SMALL, b, C_PEARL, C_BG);
        cv_text(x, 1, &UI_SMALL, scales[scale_now.scale].name, C_OFF, C_BG);
    } else {
        notes_text(b, 4);
        cv_text(0, 1, &UI_SMALL, *b ? b : "-", C_PEARL, C_BG);
    }
    /* the pole: stripes that run up (to the right) as the stairs climb, down as they fall */
    int32_t w = 44, x0 = (int32_t)UI_WIDTH - w, ph = (pole_pos() >> 7) & 15;
    uint8_t moving = (walk_dir && !climb_still) || lever;
    cv_rect(x0 - 8, 0, 8, 16, C_BG);
    for (int32_t y = 3; y < 13; y++)
        for (int32_t x = 0; x < w; x++) {
            int32_t s = ((x - y - ph + 64) >> 2) & 3;
            cv_pset(x0 + x, y, s == 0 ? (moving ? C_CORAL : C_CORAL_DIM) : s == 2 ? C_PEARL_DIM : C_GRAPH);
        }
    cv_blit(UI_LEFT, LINE_Y);
}

/* --- HOME: the shell. On the left a nautilus: a spiral, one turn an octave; every partial of every voice is a pearl
 * on it, at its pitch class's angle (the key at the top), its size how loud the window lets it be. As a note climbs
 * the pearls turn and move out along the shell, the outer ones fade and new ones grow at the heart. On the right the
 * same partials as lines across the window, low to high: they march right and vanish, and come back from the left. */
#define SHELL_CX 32
#define SHELL_CY 32
static int32_t shell_r(int32_t x)               /* the spiral's radius at x (0 .. SPAN_Q8): 2 .. 31, growing as a shell */
{
    uint32_t e = (uint32_t)clampi(x, 0, SPAN_Q8) * 2u * 768u / (uint32_t)SPAN_Q8, oct = e / 768u;
    uint32_t g = (exp2_q30[e % 768u] >> 14) << oct;    /* Q16: 2^(2x) */
    return 2 + (int32_t)((g - 65536u) * 29u / (3u * 65536u));
}
static void shell_xy(int32_t x, int32_t lo, int32_t *px, int32_t *py)
{
    uint32_t a = (uint32_t)wrap_oct(lo + x - (int32_t)set.key * 256) * 1398101u;   /* 2^32 a turn: x 2^32 / 3072 */
    int32_t r = shell_r(x);
    *px = SHELL_CX + (r * sinq(a)) / 32767;
    *py = SHELL_CY - (r * sinq(a + 0x40000000u)) / 32767;
}

static void draw_home_pic(void)
{
    cv_begin(BOX_W, PIC_H, C_BG);
    int32_t lo = center_q8 - SPAN_Q8 / 2, ws = wscale, norm = ws * 32;
    for (int32_t x = 96; x < SPAN_Q8; x += 40) {   /* the shell */
        int32_t px, py;
        shell_xy(x, lo, &px, &py);
        cv_pset(px, py, C_SHELL);
    }
    for (int32_t k = 0; k < 6; k++) {           /* its chambers: a wall every quarter turn on the outer whorls */
        int32_t x = SPAN_Q8 - OCT_Q8 * 2 + k * OCT_Q8 / 3, px, py, qx, qy;
        shell_xy(x, lo, &px, &py);
        shell_xy(x - OCT_Q8, lo, &qx, &qy);
        cv_line(px, py, qx, qy, C_SHELL);
    }
    int32_t top_x, top_y;
    shell_xy(SPAN_Q8 - wrap_oct(lo - (int32_t)set.key * 256), lo, &top_x, &top_y);
    cv_rect(SHELL_CX, 0, 1, 2, C_CORAL);        /* the key, at the top */
    /* the window, and the partials as lines across it */
    int32_t sx = 74, sw = BOX_W - sx - 2, base = PIC_H - 4, hgt = PIC_H - 12;
    cv_rect(sx, base + 1, sw, 1, C_RULE);
    for (int32_t i = 0; i < sw; i += 2) {
        int32_t a = mul15(window_q15(i * SPAN_Q8 / sw, ws), 32767);
        cv_pset(sx + i, base - a * hgt / 32767, C_SHELL);
    }
    for (uint32_t k = 0; k < VOICES_MAX; k++) {
        voice_t *v = &vc[k];
        if (v->level_now < 200 || k >= set.voices) continue;
        int32_t rel = wrap_oct(v->pc_now - lo), lv = v->level_now;
        for (uint32_t i = 0; i < PARTS; i++) {
            int32_t x = rel + OCT_Q8 * (int32_t)i, a = mul15(window_q15(x, ws), norm);
            int32_t shown = mul15(a, lv);
            if (shown < 300) continue;
            int32_t px, py, h = mul15(window_q15(x, ws), lv) * hgt / 32767, lx = sx + x * sw / SPAN_Q8;
            cv_rect(lx, base - h, 2, h + 1, voice_colour[k]);
            shell_xy(x, lo, &px, &py);
            cv_disc(px, py, 1 + mul15(window_q15(x, ws), lv) / 11000, voice_colour[k]);
        }
    }
    cv_blit(BOX_X, PIC_Y);
}

static void draw_home_rows(void)
{
    char v[24];
    ui_row(0, "CLIMB", climb_text(v, pat.climb), climb_still ? C_OFF : C_CORAL);
    ui_row(1, "WALK", walk_names[pat.walk % WALKS], C_CORAL);
    int32_t c = center_note();
    put_num(put_str(v, pc_names[c % 12]), c / 12 - 1, 0);
    ui_row(2, "CENTER", v, C_PEARL);
    uint32_t w = width_tenths();
    char *p = put_num(v, (int32_t)(w / 10u), 0);
    if (w % 10u) { *p++ = '.'; *p++ = (char)('0' + w % 10u); }
    put_str(p, " OCT");
    ui_row(3, "WIDTH", v, C_PEARL);
}

/* --- EDIT: one partial's wave, as the engine's knob turns it */
static void draw_edit_pic(void)
{
    cv_begin(BOX_W, PIC_H, C_BG);
    cv_rect(0, PIC_H / 2, BOX_W, 1, C_GRAPH);
    uint8_t e = pat.engine % ENGINES;
    int32_t m = chr_q15, prev = PIC_H / 2;
    static uint32_t nz = 0x777u;
    int32_t y_lp = 0;
    for (uint32_t i = 0; i < BOX_W; i++) {
        uint32_t idx = (i * 2u * 2048u / BOX_W) & 2047u;   /* two cycles */
        int32_t a = wt_sine[idx], s;
        if (e == ENG_WIND) {
            nz = nz * 1664525u + 1013904223u;
            y_lp += ((((int32_t)(nz >> 16) - 32768)) - y_lp) * (2000 + pat.chr * 200) >> 15;
            s = clampi((a * (12000 + clampi(y_lp * 3, -20000, 20000))) >> 15, -32767, 32767);
        } else s = a + (((wt_b[e][idx] - a) * m) >> 15);
        int32_t y = (int32_t)PIC_H / 2 - s * ((int32_t)PIC_H / 2 - 4) / 32767;
        if (i) cv_line((int32_t)i - 1, prev, (int32_t)i, y, C_PEARL);
        prev = y;
    }
    cv_text(BOX_W - text_w(&UI_SMALL, "x 8 OCTAVES"), PIC_H - 13, &UI_SMALL, "x 8 OCTAVES", C_OFF, C_BG);
    cv_blit(BOX_X, PIC_Y);
}

static void draw_edit_rows(void)
{
    char v[16];
    uint8_t e = pat.engine % ENGINES;
    fmt(v, pat.chr, "%");
    ui_row(0, engine_char_names[e], e != ENG_WIND && !pat.chr ? "PURE" : v, C_PEARL);
    if (pat.stretch) { char *p = put_str(v, "+"); fmt(p, pat.stretch * 30 / 100, " CENT"); }
    ui_row(1, "STRETCH", pat.stretch ? v : "OFF", C_PEARL);
    fmt(v, pat.drift, "%");
    ui_row(2, "DRIFT", v, C_PEARL);
    fmt(v, pat.spread, "%");
    ui_row(3, "SPREAD", pat.spread ? v : "MONO", C_PEARL);
}

/* --- ENV */
static void draw_env_pic(void)
{
    cv_begin(UI_WIDTH, PIC_H, C_BG);
    int32_t base = PIC_H - 6, top = 6, W = (int32_t)UI_WIDTH, h = base - top;
    cv_rect(0, base, W, 1, C_RULE);
    int32_t xa = 2 + pat.attack * 60 / 100, xd = xa + 4 + pat.decay * 50 / 100, xs = W - 70, xr = xs + 6 + pat.release * 60 / 100;
    int32_t ys = base - h * pat.sustain / 100, prev = base;
    for (int32_t x = 0; x < W; x++) {
        int32_t y;
        if (x <= xa) y = base - h * x / (xa ? xa : 1);
        else if (x <= xd) y = top + (ys - top) * (x - xa) / (xd - xa ? xd - xa : 1);
        else if (x <= xs) y = ys;
        else if (x <= xr) y = ys + (base - ys) * (x - xs) / (xr - xs ? xr - xs : 1);
        else y = base;
        cv_rect(x, y, 1, base - y, C_GRAPH);
        if (x) cv_line(x - 1, prev, x, y, C_PEARL);
        prev = y;
    }
    for (uint32_t k = 0; k < VOICES_MAX; k++) {  /* the voices now */
        if (k >= set.voices) continue;
        int32_t lv = vc[k].level_now, y = base - h * lv / 32767;
        if (lv > 200) cv_rect(W - 30 + (int32_t)k * 7, y, 5, base - y, voice_colour[k]);
    }
    cv_blit(UI_LEFT, PIC_Y);
}

static void draw_env_rows(void)
{
    char v[16];
    fmt_ms(v, time_ms[pat.attack]);
    ui_row(0, "ATTACK", v, C_PEARL);
    fmt_ms(v, time_ms[pat.decay]);
    ui_row(1, "DECAY", v, C_PEARL);
    fmt(v, pat.sustain, "%");
    ui_row(2, "SUSTAIN", v, C_PEARL);
    fmt_ms(v, time_ms[pat.release]);
    ui_row(3, "RELEASE", v, C_PEARL);
}

/* --- LFO: its shape, and where it is */
static void draw_lfo_pic(void)
{
    cv_begin(UI_WIDTH, PIC_H, C_BG);
    int32_t mid = PIC_H / 2, depth = pat.lfo_on ? pat.lfo_depth : 0, prev = mid;
    uint16_t c = depth ? C_PEARL : C_PEARL_DIM;
    static const int16_t rnd[8] = {12000, -20000, 26000, -6000, 18000, -28000, 4000, -14000};
    for (uint32_t x = 0; x < UI_WIDTH; x++) {
        uint32_t ph = x * (0xFFFFFFFFu / UI_WIDTH);
        int32_t v;
        switch (pat.lfo_shape) {
        case LS_TRIANGLE: { int32_t t = (int32_t)(ph >> 16); v = t < 32768 ? t * 2 - 32767 : (65535 - t) * 2 - 32767; break; }
        case LS_RISE: v = (int32_t)(ph >> 16) - 32768; break;
        case LS_FALL: v = 32767 - (int32_t)(ph >> 16); break;
        case LS_RANDOM: v = rnd[x * 8u / UI_WIDTH]; break;
        default: v = sinq(ph); break;
        }
        int32_t y = mid - v * (depth ? depth : 20) * 26 / (32768 * 100);
        if (x) cv_line((int32_t)x - 1, prev, (int32_t)x, y, c);
        prev = y;
    }
    int32_t x = (int32_t)((lfo_ph >> 16) * UI_WIDTH >> 16);
    cv_rect(x, 0, 1, PIC_H, depth ? C_CORAL : C_RULE);
    cv_text(0, 0, &UI_SMALL, lfo_target_names[pat.lfo_target % LFO_TARGETS], depth ? C_CORAL : C_OFF, C_BG);
    cv_blit(UI_LEFT, PIC_Y);
}

static void draw_lfo_rows(void)
{
    char v[16];
    ui_row(0, "TARGET", lfo_target_names[pat.lfo_target % LFO_TARGETS], C_PEARL);
    fmt_hz(v, lfo_mhz());
    ui_row(1, "RATE", v, C_PEARL);
    fmt(v, pat.lfo_depth, "%");
    ui_row(2, "DEPTH", v, C_PEARL);
    ui_row(3, "SHAPE", lfo_shape_names[pat.lfo_shape % LFO_SHAPES], C_PEARL);
}

/* --- ARP: the notes it plays; with ACCEL its three layers of pulses, the loud ones big */
static void draw_arp_pic(void)
{
    cv_begin(UI_WIDTH, PIC_H, C_BG);
    uint32_t n = arp_n;
    if (!pat.arp_on) cv_text(0, 2, &UI_SMALL, "ARP: START IT", C_CORAL, C_BG);
    else if (!n) cv_text(0, 2, &UI_SMALL, "HOLD KEYS (SEL: HOLD)", C_OFF, C_BG);
    else {
        int32_t w = 24, x = 0;
        for (uint32_t i = 0; i < n && i < 8u; i++) {
            const char *name = pc_name(note_pitch(arp_list[i], 0));
            cv_rect(x, 0, w, 15, C_GRAPH);
            cv_text(x + 3, 1, &UI_SMALL, name, C_PEARL, C_GRAPH);
            x += w + 3;
        }
    }
    int32_t y0 = 22;
    if (pat.accel) {                            /* Risset: the slowest layer on top */
        for (uint32_t k = 0; k < 3u; k++) {
            int32_t a = (int32_t)arp_layer_pub[k], gap = 32 >> k, y = y0 + 6 + (int32_t)k * 13;
            int32_t shift = (int32_t)(risset_s_pub * (uint32_t)gap / 768u);
            for (int32_t x = -gap; x < (int32_t)UI_WIDTH - 40; x += gap) {
                int32_t px = x + (pat.accel > 0 ? shift : -shift);
                if (px < 0) continue;
                cv_disc(px + 2, y, a > 24000 ? 3 : a > 9000 ? 2 : 1, dim(k == 1 ? C_CORAL : C_PEARL, clampi(a + 3000, 0, 32767)));
            }
        }
        cv_text((int32_t)UI_WIDTH - 36, y0 + 13, &UI_SMALL, pat.accel > 0 ? ">>>" : "<<<", C_CORAL, C_BG);
    } else {
        int32_t gap = 6 * (int32_t)arp_div[pat.arp_rate % ARP_RATES] / 4 + 3;
        for (int32_t x = 2; x < (int32_t)UI_WIDTH; x += gap) cv_disc(x, y0 + 19, 2, C_PEARL_DIM);
    }
    cv_blit(UI_LEFT, PIC_Y);
}

static void draw_arp_rows(void)
{
    char v[16];
    ui_row(0, "PATTERN", arp_pattern_names[pat.arp_pattern % ARP_PATTERNS], C_PEARL);
    ui_row(1, "RATE", arp_rate_names[pat.arp_rate % ARP_RATES], C_PEARL);
    if (pat.accel) fmt(put_str(v, pat.accel > 0 ? "FASTER " : "SLOWER "), pat.accel < 0 ? -pat.accel : pat.accel, "");
    ui_row(2, "ACCEL", pat.accel ? v : "OFF", C_CORAL);
    fmt(v, pat.gate, "%");
    ui_row(3, "GATE", v, C_PEARL);
}

/* --- SEQ: the progression, a box a note; SPIRAL: the round it is on */
static void draw_seq_pic(void)
{
    cv_begin(UI_WIDTH, PIC_H, C_BG);
    if (!seq.n) {
        cv_text(0, 8, &UI_SMALL, rec_on ? "PLAY THE NOTES, ONE BY ONE" : "EMPTY. REC, THEN PLAY NOTES", rec_on ? C_CORAL : C_OFF, C_BG);
        cv_text(0, 26, &UI_SMALL, "SEL: A REST    HOLD SEQ: CLEAR", C_OFF, C_BG);
    }
    int32_t w = ((int32_t)UI_WIDTH - 3 * 3) / 4, h = 14;
    for (uint32_t i = 0; i < seq.n; i++) {
        int32_t x = (int32_t)(i % 4u) * (w + 3), y = (int32_t)(i / 4u) * (h + 2);
        uint8_t cur = (int32_t)i == seq_step;
        cv_rect(x, y, w, h, cur ? C_CORAL_DIM : C_GRAPH);
        if (cur) cv_rect(x, y + h - 1, w, 1, C_CORAL);
        const char *name = "-";
        if (seq.note[i] != SEQ_REST) name = pc_name(note_pitch(seq.note[i] + (seq_step >= 0 ? seq_loop * seq.spiral : 0), 0));
        cv_text(x + 3, y + 1, &UI_SMALL, name, cur ? C_KEY : C_PEARL, cur ? C_CORAL_DIM : C_GRAPH);
    }
    cv_blit(UI_LEFT, PIC_Y);
}

static void draw_seq_rows(void)
{
    char v[16];
    ui_row(0, "RATE", seq_rate_names[seq.rate % SEQ_RATES], C_PEARL);
    fmt(v, seq.n, seq.n == 1 ? " STEP" : " STEPS");
    ui_row(1, "STEPS", seq.n ? v : "EMPTY", C_PEARL);
    if (seq.spiral) fmt(put_str(v, seq.spiral > 0 ? "UP " : "DOWN "), seq.spiral < 0 ? -seq.spiral : seq.spiral, "");
    ui_row(2, "SPIRAL", seq.spiral ? v : "OFF", C_CORAL);
    fmt(v, seq.gate, "%");
    ui_row(3, "GATE", seq.gate >= 100 ? "TIED" : v, C_PEARL);
}

/* --- FX: the signal path. The voices split into four that run side by side, and meet at the output */
static void draw_fx_pic(void)
{
    static const char *const names[4] = {"DRY", "ECHO", "HALL", "SHIMMER"};
    uint8_t amt[4] = {pat.dry, pat.echo, pat.hall, pat.shimmer};
    cv_begin(UI_WIDTH, PIC_H, C_BG);
    int32_t xs = 46, xe = (int32_t)UI_WIDTH - 32;
    cv_text(0, 24, &UI_SMALL, "SHELL", C_CORAL, C_BG);
    cv_text(xe + 6, 24, &UI_SMALL, "OUT", C_KEY, C_BG);
    cv_rect(36, 30, 10, 1, C_CORAL);
    for (uint32_t i = 0; i < 4u; i++) {
        int32_t y = 6 + (int32_t)i * 16;
        uint16_t c = amt[i] ? (i ? C_SEA : C_PEARL) : C_RULE;
        cv_rect(xs, y < 30 ? y : 30, 1, y < 30 ? 30 - y : y - 30 + 1, c);
        cv_rect(xe, y < 30 ? y : 30, 1, y < 30 ? 30 - y : y - 30 + 1, c);
        cv_rect(xs, y, 12, 1, c);
        cv_rect(xe - 12, y, 12, 1, c);
        cv_text(xs + 16, y - 6, &UI_SMALL, names[i], c, C_BG);
        int32_t bw = (int32_t)amt[i] * 50 / 100;
        cv_rect(xe - 66, y - 2, 50, 4, C_GRAPH);
        cv_rect(xe - 66, y - 2, bw, 4, c);
    }
    cv_blit(UI_LEFT, PIC_Y);
}

static void draw_fx_rows(void)
{
    char v[16];
    if (fx_page2) {
        fmt(v, pat.feedback, "%");
        ui_row(0, "FEEDBACK", v, C_SEA);
        fmt(v, pat.size, "%");
        ui_row(1, "HALL SIZE", v, C_SEA);
        fmt(v, pat.dry, "%");
        ui_row(2, "DRY", v, C_PEARL);
        ui_row(3, "RISE", pat.rise ? "A FIFTH" : "AN OCTAVE", C_SEA);
        return;
    }
    fmt(v, pat.echo, "%");
    ui_row(0, "ECHO", v, C_SEA);
    ui_row(1, "TIME", echo_names[pat.echo_time % ECHOS], C_SEA);
    fmt(v, pat.hall, "%");
    ui_row(2, "HALL", v, C_SEA);
    fmt(v, pat.shimmer, "%");
    ui_row(3, "SHIMMER", v, C_SEA);
}

/* --- GLO: the key, its scale on a keyboard */
static void draw_glo_pic(void)
{
    cv_begin(UI_WIDTH, PIC_H, C_BG);
    int32_t x = cv_text(0, 0, &UI_LARGE, pc_names[set.key % 12u], C_CORAL, C_BG);
    cv_text(x + 8, 4, &UI_SMALL, scales[scale_now.scale].name, C_PEARL, C_BG);
    static const uint8_t white[7] = {0, 2, 4, 5, 7, 9, 11}, black[5] = {1, 3, 6, 8, 10};
    static const uint8_t black_at[5] = {1, 2, 4, 5, 6};
    int32_t ww = 14, y = 26, kh = 34;
    for (uint32_t o = 0; o < 2u; o++)
        for (uint32_t i = 0; i < 7u; i++) {
            int32_t kx = (int32_t)(o * 7u + i) * (ww + 1);
            uint8_t in = scale_contains((uint8_t)white[i]), root = white[i] == set.key % 12u;
            cv_rect(kx, y, ww, kh, root ? C_CORAL : in ? C_PEARL : C_PEARL_DIM);
        }
    for (uint32_t o = 0; o < 2u; o++)
        for (uint32_t i = 0; i < 5u; i++) {
            int32_t kx = (int32_t)(o * 7u + black_at[i]) * (ww + 1) - 5;
            uint8_t in = scale_contains((uint8_t)black[i]), root = black[i] == set.key % 12u;
            cv_rect(kx, y, 9, 20, C_BG);
            cv_rect(kx + 1, y, 7, 19, root ? C_CORAL : in ? C_SEA : C_GRAPH);
        }
    cv_blit(UI_LEFT, PIC_Y);
}

static void draw_glo_rows(void)
{
    char v[16];
    if (glo_page2) {
        if (set.ch) fmt(v, set.ch, "");
        ui_row(0, "MIDI CH", set.ch ? v : "OMNI", C_KEY);
        ui_row(1, "SYNC", set.sync_int ? "INTERNAL" : "AUTO", C_KEY);
        ui_row(2, "", "", C_KEY);
        ui_row(3, "", "", C_KEY);
        return;
    }
    ui_row(0, "KEY", pc_names[set.key % 12u], C_CORAL);
    ui_row(1, "SCALE", scales[scale_now.scale].name, C_PEARL);
    fmt(v, set.voices, set.voices == 1 ? " (MONO)" : "");
    ui_row(2, "VOICES", v, C_PEARL);
    fmt(v, (int32_t)bpm_now(), clk_ext() ? " MIDI" : " BPM");
    ui_row(3, "TEMPO", v, C_KEY);
}

/* ------------------------------------------------------------------------------------- knobs and keys */
static int32_t step_clamp(int32_t v, int32_t d, int32_t lo, int32_t hi)
{
    v += d;
    return v < lo ? lo : v > hi ? hi : v;
}
static uint8_t pct(uint8_t v, int32_t d) { return (uint8_t)step_clamp(v, d * 2, 0, 100); }
static uint8_t knob(uint8_t v, int32_t d, int32_t hi) { return (uint8_t)step_clamp(v, d, 0, hi); }

static void edit_page(uint8_t page, const int32_t s[4])
{
    switch (page) {
    case P_HOME:
        pat.climb = (int8_t)step_clamp(pat.climb, s[0], -9, 9);
        if (s[0]) climb_still = 0;
        pat.walk = knob(pat.walk, s[1], WALKS - 1);
        pat.center = pct(pat.center, s[2]);
        pat.width = pct(pat.width, s[3]);
        break;
    case P_EDIT:
        pat.chr = pct(pat.chr, s[0]);
        pat.stretch = pct(pat.stretch, s[1]);
        pat.drift = pct(pat.drift, s[2]);
        pat.spread = pct(pat.spread, s[3]);
        break;
    case P_ENV:
        pat.attack = pct(pat.attack, s[0]);
        pat.decay = pct(pat.decay, s[1]);
        pat.sustain = pct(pat.sustain, s[2]);
        pat.release = pct(pat.release, s[3]);
        break;
    case P_LFO:
        pat.lfo_target = knob(pat.lfo_target, s[0], LFO_TARGETS - 1);
        pat.lfo_rate = pct(pat.lfo_rate, s[1]);
        pat.lfo_depth = pct(pat.lfo_depth, s[2]);
        pat.lfo_shape = knob(pat.lfo_shape, s[3], LFO_SHAPES - 1);
        if (s[2] > 0) pat.lfo_on = 1;
        break;
    case P_ARP:
        pat.arp_pattern = knob(pat.arp_pattern, s[0], ARP_PATTERNS - 1);
        pat.arp_rate = knob(pat.arp_rate, s[1], ARP_RATES - 1);
        if (s[2]) { pat.accel = (int8_t)step_clamp(pat.accel, s[2], -5, 5); arp_restart = 1; }
        pat.gate = (uint8_t)step_clamp(pat.gate, s[3] * 5, 5, 100);
        break;
    case P_SEQ:
        seq.rate = knob(seq.rate, s[0], SEQ_RATES - 1);
        if (s[1]) seq.n = (uint8_t)step_clamp(seq.n, s[1], seq.n ? 1 : 0, seq.n);   /* (it only trims) */
        seq.spiral = (int8_t)step_clamp(seq.spiral, s[2], -7, 7);
        seq.gate = (uint8_t)step_clamp(seq.gate, s[3] * 5, 10, 100);
        break;
    case P_FX:
        if (fx_page2) {
            pat.feedback = (uint8_t)step_clamp(pat.feedback, s[0] * 2, 0, 90);
            pat.size = pct(pat.size, s[1]);
            pat.dry = pct(pat.dry, s[2]);
            if (s[3]) pat.rise = s[3] > 0;
        } else {
            pat.echo = pct(pat.echo, s[0]);
            pat.echo_time = knob(pat.echo_time, s[1], ECHOS - 1);
            pat.hall = pct(pat.hall, s[2]);
            pat.shimmer = pct(pat.shimmer, s[3]);
        }
        break;
    default:
        if (glo_page2) {
            if (s[0]) { set.ch = (uint8_t)step_clamp(set.ch, s[0], 0, 16); midi_ch = set.ch; }
            if (s[1]) { set.sync_int = s[1] > 0; clock_set_sync(set.sync_int); }
        } else {
            if (s[0]) { set.key = (uint8_t)((set.key + 120 + s[0]) % 12); scale_apply(); }
            if (s[1]) {
                int32_t sc = set.scale, d = s[1] > 0 ? 1 : -1;
                for (int32_t n = s[1] > 0 ? s[1] : -s[1]; n > 0; n--)
                    do { sc = (sc + d + (int32_t)SCALE_COUNT) % (int32_t)SCALE_COUNT; } while (scales[sc].steps == 0x001u);
                set.scale = (uint8_t)sc;
                scale_apply();
            }
            if (s[2]) set.voices = (uint8_t)step_clamp(set.voices, s[2], 1, VOICES_MAX);
            if (s[3]) { set.tempo = (uint8_t)step_clamp(set.tempo, s[3], 40, 240); clk_tempo = set.tempo; }
        }
        break;
    }
}

static uint8_t button_page(uint32_t button)
{
    switch (button) {
    case BTN_HOME: return P_HOME;
    case BTN_ARP: return P_ARP;
    case BTN_SEQ: return P_SEQ;
    case BTN_EDIT: return P_EDIT;
    case BTN_ENV: return P_ENV;
    case BTN_LFO: return P_LFO;
    case BTN_FX: return P_FX;
    case BTN_GLO: return P_GLO;
    default: return 0xFF;
    }
}

static const char *page_title(uint8_t page, char *b)
{
    switch (page) {
    case P_HOME: notes_text(b, 4); return *b ? b : "NAUTILUS";
    case P_EDIT: put_str(put_str(b, "VOICE  "), engine_names[pat.engine % ENGINES]); return b;
    case P_ENV: return "ENVELOPE";
    case P_LFO: return pat.lfo_on ? "LFO  ON" : "LFO  OFF";
    case P_ARP: return pat.arp_on ? "ARP  ON" : "ARP  OFF";
    case P_SEQ: return rec_on ? "SEQ  REC" : clk_run ? "SEQ  >" : "SEQ";
    case P_FX: return fx_page2 ? "FX  2" : "FX";
    default: return glo_page2 ? "GLO  2" : "GLO";
    }
}

static uint16_t title_colour(uint8_t page)
{
    switch (page) {
    case P_HOME: return C_KEY;
    case P_FX: return C_SEA;
    case P_ARP: return pat.accel ? C_CORAL : C_PEARL;
    default: return C_PEARL;
    }
}

static const char *message;
static uint32_t message_at;
static void say(const char *text) { message = text; message_at = fm1_ms; }

static void draw_footer(uint8_t page)
{
    switch (page) {
    case P_HOME: ui_footer(hold_on ? "HOLDING   SEL: LET GO" : climb_still ? "HOME: CLIMB ON" : "OCT+ UP   OCT- DOWN   SEL HOLD", hold_on ? C_CORAL : C_OFF); break;
    case P_EDIT: ui_footer("ALGORITHM: PEARL REED WIND", C_OFF); break;
    case P_ENV: ui_footer(hold_on ? "SEL: LET GO" : "SEL: HOLD THE NOTES", C_OFF); break;
    case P_LFO: ui_footer("LFO: ON / OFF", C_OFF); break;
    case P_ARP: ui_footer(pat.arp_on ? "ARP: STOP IT" : "ARP: START IT", C_OFF); break;
    case P_SEQ: ui_footer(rec_on ? "REC: DONE   SEL: A REST" : seq.n ? "PLAY: PLAY IT   REC: AGAIN" : "REC: RECORD NOTES", rec_on ? C_CORAL : C_OFF); break;
    case P_FX: ui_footer(fx_page2 ? "FX: ECHO HALL SHIMMER" : "FX: FEEDBACK SIZE DRY RISE", C_OFF); break;
    default: ui_footer(glo_page2 ? "GLO: KEY SCALE VOICES" : "A KEY SETS THE KEY   GLO: MIDI", C_OFF); break;
    }
}

#define MIX(v) (h = (h ^ (uint32_t)(v)) * 16777619u)
static uint32_t page_state(uint8_t page)
{
    uint32_t h = 2166136261u;
    switch (page) {
    case P_HOME:
        MIX(set.key); MIX(pat.center); MIX(pat.width); MIX(set.voices);
        for (uint32_t k = 0; k < VOICES_MAX; k++) { MIX(vc[k].pc_now >> 3); MIX(vc[k].level_now >> 11); }
        break;
    case P_EDIT: MIX(pat.engine); MIX(pat.chr); if (pat.engine == ENG_WIND) MIX(fm1_ms / 120u); break;
    case P_ENV: MIX(pat.attack); MIX(pat.decay); MIX(pat.sustain); MIX(pat.release); for (uint32_t k = 0; k < VOICES_MAX; k++) MIX(vc[k].level_now >> 10); break;
    case P_LFO: MIX(pat.lfo_on); MIX(pat.lfo_depth); MIX(pat.lfo_shape); MIX(pat.lfo_target); MIX(lfo_ph >> 25); break;
    case P_ARP:
        MIX(pat.arp_on); MIX(arp_n); MIX(pat.accel); MIX(pat.arp_rate); MIX(walk_steps);
        for (uint32_t i = 0; i < arp_n && i < 8u; i++) MIX(arp_list[i]);
        if (pat.accel) { MIX(risset_s_pub >> 3); MIX(arp_layer_pub[0] >> 11); }
        break;
    case P_SEQ: MIX(seq.n); MIX(seq_step); MIX(rec_on); MIX(seq_loop); MIX(walk_steps); for (uint32_t i = 0; i < seq.n; i++) MIX(seq.note[i]); MIX(set.key); MIX(set.scale); break;
    case P_FX: MIX(pat.dry); MIX(pat.echo); MIX(pat.hall); MIX(pat.shimmer); break;
    default: MIX(set.key); MIX(set.scale); MIX(bpm_now()); MIX(clk_ext()); break;
    }
    return h;
}

static uint32_t row_state(uint8_t page)
{
    uint32_t h = 2166136261u;
    MIX(fx_page2); MIX(glo_page2);
    switch (page) {
    case P_HOME: MIX(pat.climb); MIX(pat.walk); MIX(pat.center); MIX(pat.width); MIX(climb_still); break;
    case P_EDIT: MIX(pat.engine); MIX(pat.chr); MIX(pat.stretch); MIX(pat.drift); MIX(pat.spread); break;
    case P_ENV: MIX(pat.attack); MIX(pat.decay); MIX(pat.sustain); MIX(pat.release); break;
    case P_LFO: MIX(pat.lfo_target); MIX(pat.lfo_rate); MIX(pat.lfo_depth); MIX(pat.lfo_shape); break;
    case P_ARP: MIX(pat.arp_pattern); MIX(pat.arp_rate); MIX(pat.accel); MIX(pat.gate); break;
    case P_SEQ: MIX(seq.rate); MIX(seq.n); MIX(seq.spiral); MIX(seq.gate); break;
    case P_FX: MIX(pat.echo); MIX(pat.echo_time); MIX(pat.hall); MIX(pat.shimmer); MIX(pat.feedback); MIX(pat.size); MIX(pat.dry); MIX(pat.rise); break;
    default: MIX(set.key); MIX(set.scale); MIX(set.voices); MIX(set.tempo); MIX(set.ch); MIX(set.sync_int); MIX(bpm_now()); MIX(clk_ext()); break;
    }
    return h;
}
#undef MIX

static void draw_page(uint8_t page, uint8_t whole)
{
    switch (page) {
    case P_HOME: draw_home_pic(); if (whole) draw_home_rows(); break;
    case P_EDIT: draw_edit_pic(); if (whole) draw_edit_rows(); break;
    case P_ENV: draw_env_pic(); if (whole) draw_env_rows(); break;
    case P_LFO: draw_lfo_pic(); if (whole) draw_lfo_rows(); break;
    case P_ARP: draw_arp_pic(); if (whole) draw_arp_rows(); break;
    case P_SEQ: draw_seq_pic(); if (whole) draw_seq_rows(); break;
    case P_FX: draw_fx_pic(); if (whole) draw_fx_rows(); break;
    default: draw_glo_pic(); if (whole) draw_glo_rows(); break;
    }
}

static void randomise_voice(void)               /* hold EDIT: a new voice (and a new window, envelope, LFO) */
{
    static uint32_t s = 0x6d2b79f5u;
    s ^= fm1_ms;
    pat.engine = (uint8_t)(rnd_next(&s) % ENGINES);
    pat.chr = (uint8_t)(rnd_next(&s) % 101u);
    pat.stretch = (uint8_t)(rnd_next(&s) % 3u == 0u ? rnd_next(&s) % 60u : 0u);
    pat.drift = (uint8_t)(rnd_next(&s) % 50u);
    pat.spread = (uint8_t)(20u + rnd_next(&s) % 81u);
    pat.center = (uint8_t)(20u + rnd_next(&s) % 60u);
    pat.width = (uint8_t)(30u + rnd_next(&s) % 71u);
    pat.attack = (uint8_t)(10u + rnd_next(&s) % 60u);
    pat.decay = (uint8_t)(30u + rnd_next(&s) % 50u);
    pat.sustain = (uint8_t)(40u + rnd_next(&s) % 61u);
    pat.release = (uint8_t)(40u + rnd_next(&s) % 50u);
    pat.lfo_target = (uint8_t)(rnd_next(&s) % LFO_TARGETS);
    pat.lfo_rate = (uint8_t)(10u + rnd_next(&s) % 50u);
    pat.lfo_depth = (uint8_t)(10u + rnd_next(&s) % 50u);
    pat.lfo_shape = (uint8_t)(rnd_next(&s) % LFO_SHAPES);
}

static uint32_t idle_ok;
static void app_idle(void) { if (idle_ok) midi_poll(1); }

static int32_t key_step(uint32_t k) { return scale_note_step(lowest_note() + (int32_t)k); }

/* ----------------------------------------------------------------------------------------------- the loop */
static void app_main(void)
{
    uint32_t held_since[14] = {0};
    uint16_t long_done = 0, was_on_page = 0;
    uint8_t page = P_HOME, drawn_page = 0xFF;
    uint32_t prev_keys = 0, drawn_state = 0, drawn_rows = 0, drawn_footer = ~0u, title_state = ~0u, drawn_line = ~0u;
    int32_t key_step_of[27] = {0};
    static char msg[40];
#if !BOARD_SMK37
    uint8_t battery_drawn = UINT8_MAX;
#endif

    if (settings_load(&set, sizeof set) || set.ver != SET_VER) {
        set.ver = SET_VER; set.ch = 0; set.sync_int = 0; set.tempo = 90; set.key = 0; set.scale = 1; set.voices = 4;
    }
    if (set.ch > 16u) set.ch = 0;
    if (set.tempo < 40u || set.tempo > 240u) set.tempo = 90;
    if (set.key > 11u) set.key = 0;
    if (set.scale >= SCALE_COUNT) set.scale = 1;
    if (set.voices < 1u || set.voices > VOICES_MAX) set.voices = 4;
    set.sync_int &= 1u;
    midi_ch = set.ch;
    clk_tempo = set.tempo;
    clock_set_sync(set.sync_int);
    scale_apply();
    presets_init();
    preset_load(0);
    voices_init();
    sound_publish();

    draw_boot_logo();
    uint32_t boot_started = fm1_ms;
    for (;;) {
        if (mirror_poll()) drawn_page = 0xFF;
        if (backup_poll()) { platform_poll(); continue; }
        platform_poll();
        clock_poll();
        uint32_t now = fm1_ms, rel;
        uint32_t b = fm1_input_edges(&rel);
        uint32_t held_b = fm1_in.buttons;

        /* ---- buttons: pages on press; holds; taps on release */
        for (uint32_t i = 0; i < 14; i++) {
            uint32_t bit = 1u << i;
            if (b & bit) {
                held_since[i] = now;
                long_done &= (uint16_t)~bit;
                uint8_t to = button_page(i);
                if (to != 0xFF) {
                    if (page == to) was_on_page |= (uint16_t)bit; else was_on_page &= (uint16_t)~bit;
                    page = to;
                }
            }
            uint32_t hold_ms = i == BTN_EDIT ? EDIT_HOLD_MS : LONG_MS;
            if ((held_b & bit) && !(long_done & bit) && now - held_since[i] >= hold_ms && !(b & bit)) {
                if (i == BTN_EDIT && page == P_EDIT && (was_on_page & bit)) {
                    long_done |= (uint16_t)bit;
                    randomise_voice();
                    say("A NEW VOICE");
                }
                if (i == BTN_SEL) {             /* hold SEL: silence */
                    long_done |= (uint16_t)bit;
                    live_panic();
                    say("SILENCE");
                }
                if (i == BTN_SEQ && page == P_SEQ) {
                    long_done |= (uint16_t)bit;
                    seq.n = 0;
                    seq_step = -1;
                    say("SEQ CLEARED");
                }
            }
            if ((rel & bit) && !(long_done & bit)) {
                if (i == BTN_HOME && (was_on_page & bit)) {
                    climb_still = !climb_still;
                    say(climb_still ? "THE CLIMB STANDS STILL" : "THE CLIMB GOES ON");
                }
                if (i == BTN_ARP && (was_on_page & bit)) {
                    pat.arp_on = !pat.arp_on;
                    arp_switched();
                    say(pat.arp_on ? "ARP ON" : "ARP OFF");
                }
                if (i == BTN_LFO && (was_on_page & bit)) { pat.lfo_on = !pat.lfo_on; say(pat.lfo_on ? "LFO ON" : "LFO OFF"); }
                if (i == BTN_FX && (was_on_page & bit)) fx_page2 = !fx_page2;
                if (i == BTN_GLO && (was_on_page & bit)) glo_page2 = !glo_page2;
                if (i == BTN_PLAY) {
                    clock_toggle();
                    if (!seq.n) say("NO SEQ: REC IT ON SEQ");
                }
                if (i == BTN_REC) {
                    rec_on = !rec_on;
                    rec_fresh = rec_on;
                    if (rec_on) page = P_SEQ;
                    say(rec_on ? "REC: PLAY THE NOTES" : "RECORDED");
                }
                if (i == BTN_SEL) {
                    if (rec_on) { seq_record(SEQ_REST); say("A REST"); }
                    else {
                        hold_on = !hold_on;
                        if (hold_on) hold_set = keys_set; else hold_set = (stepset_t){{0}};
                        say(hold_on ? "HOLD: THE NOTES STAY" : "LET GO");
                    }
                }
            }
        }
        if (b & (1u << BTN_SAVE)) {             /* SAVE: the sound into a USER slot (and the settings) */
            uint8_t slot = preset >= FACTORY ? preset : last_user;
            store.user[slot - FACTORY] = pat;
            store.magic = PRESET_MAGIC;
            int ok = blob_save(PRESET_BLOB, &store, sizeof store) >= 0;
            settings_save(&set, sizeof set);
            preset = last_user = slot;
            char *p = put_str(msg, ok ? "SAVED TO " : "COULD NOT SAVE ");
            preset_name(slot, p);
            say(msg);
        }

        /* ---- OCT+ / OCT-: up / down the stairs (held: on and on) */
        uint32_t up = held_b >> BTN_OCT_UP & 1u, down = held_b >> BTN_OCT_DOWN & 1u;
        lever = up && !down ? 1u : down && !up ? 2u : 0u;

        /* ---- encoders: SELECT walks the stairs; ALGORITHM the voice; PRESETS a sound */
        int32_t e = fm1_enc_take(ENC_SELECT);
        if (e) walk_nudge += e;
        e = fm1_enc_take(ENC_ALGORITHM);
        if (e) {
            pat.engine = (uint8_t)step_clamp(pat.engine, e, 0, ENGINES - 1);
            put_str(put_str(msg, "VOICE: "), engine_names[pat.engine]);
            say(msg);
        }
        e = fm1_enc_take(ENC_PRESETS);
        if (e) {
            uint8_t arp_was = pat.arp_on;
            preset_load((uint8_t)step_clamp(preset, e, 0, FACTORY + USERS - 1));
            if (pat.arp_on != arp_was) arp_switched();
            arp_restart = 1;
            preset_name(preset, msg);
            say(msg);
        }
        int32_t steps[4];
        for (uint32_t k = 0; k < 4; k++) steps[k] = fm1_enc_take(ENC_KNOB1 + k);
        if (steps[0] || steps[1] || steps[2] || steps[3]) edit_page(page, steps);

        /* ---- the keys: a note a key, snapped to the scale. On GLO a key sets the KEY. With HOLD a key comes or goes */
        uint32_t keys = fm1_in.notes, kdown = keys & ~prev_keys, kup = prev_keys & ~keys;
        prev_keys = keys;
        for (uint32_t k = 0; k < 27u; k++) {
            if (kdown >> k & 1u) {
                if (page == P_GLO && !glo_page2) {
                    set.key = (uint8_t)((lowest_note() + (int32_t)k) % 12);
                    scale_apply();
                    put_str(put_str(msg, "KEY: "), pc_names[set.key]);
                    say(msg);
                }
                key_step_of[k] = key_step(k);
                if (hold_on && !rec_on) {
                    if (ss_has(&hold_set, key_step_of[k])) ss_del(&hold_set, key_step_of[k]);
                    else ss_add(&hold_set, key_step_of[k]);
                }
                if (rec_on) seq_record(key_step_of[k]);
            }
            (void)kup;
        }
        keys_set = (stepset_t){{0}};
        for (uint32_t k = 0; k < 27u; k++) if (keys >> k & 1u) {
            if (hold_on && !rec_on && !ss_has(&hold_set, key_step_of[k])) continue;   /* (HOLD: a key pressed again lets go) */
            ss_add(&keys_set, key_step_of[k]);
        }

        midi_poll(0);
        seq_poll();
        sound_publish();
        notes_update();
        midi_arp_out();
        if (message && now - message_at > 1500u) message = 0;

        /* ---- LEDs: the keys held lit; the scale's notes glow (the key's own brighter: lit with HOLD) */
        for (uint32_t k = 0; k < 27u; k++) {
            int32_t n = lowest_note() + (int32_t)k, pc = n % 12;
            uint8_t held = keys >> k & 1u, kept = hold_on && ss_has(&hold_set, scale_note_step(n)) && scale_contains((uint8_t)pc);
            fm1_led_key(KEY_LED(k), held || kept);
            fm1_led_key_glow(KEY_LED(k), scale_contains((uint8_t)pc));
        }
        static uint32_t beat_seen, beat_t, step_seen, step_t;
        if (clk_ui_beat != beat_seen) { beat_seen = clk_ui_beat; beat_t = now; }
        if ((uint32_t)walk_steps != step_seen) { step_seen = (uint32_t)walk_steps; step_t = now; }
        fm1_led_key(BTN_OCT_UP, lever == 1u || (walk_dir > 0 && now - step_t < 90u));
        fm1_led_key(BTN_OCT_DOWN, lever == 2u || (walk_dir < 0 && now - step_t < 90u));
        fm1_led_key_glow(BTN_OCT_UP, walk_dir > 0 && !climb_still);
        fm1_led_key_glow(BTN_OCT_DOWN, walk_dir < 0 && !climb_still);
        fm1_led_key(BTN_PLAY, clk_run && now - beat_t > 90u);
        fm1_led_key(BTN_REC, rec_on && (now / 300u) % 2u == 0);
        fm1_led_key(BTN_SEL, hold_on);
        fm1_led_key(BTN_HOME, page == P_HOME);
        fm1_led_key_glow(BTN_HOME, climb_still);
        fm1_led_key(BTN_SEQ, page == P_SEQ);
        fm1_led_key_glow(BTN_SEQ, seq.n != 0);
        fm1_led_key(BTN_EDIT, page == P_EDIT);
        fm1_led_key(BTN_ENV, page == P_ENV);
        fm1_led_key(BTN_LFO, page == P_LFO);
        fm1_led_key_glow(BTN_LFO, pat.lfo_on && pat.lfo_depth);
        fm1_led_key(BTN_ARP, page == P_ARP);
        fm1_led_key_glow(BTN_ARP, pat.arp_on);
        fm1_led_key(BTN_FX, page == P_FX);
        fm1_led_key(BTN_GLO, page == P_GLO);
        fm1_led_key(BTN_SAVE, message && message == msg && now - message_at < 1500u && preset >= FACTORY);

        /* ---- the screen */
        if (drawn_page == 0xFF && now - boot_started < BOOT_LOGO_MS && !b && !keys) continue;
        idle_ok = 1;
        uint8_t whole = page != drawn_page;
        if (whole) {
            lcd_fill(0, 0, 240, 240, C_BG);
            ui_divider(40, C_RULE);
            ui_divider(211, C_RULE);
            drawn_page = page;
            drawn_footer = drawn_line = title_state = ~0u;
#if !BOARD_SMK37
            battery_drawn = UINT8_MAX - 1u;
#endif
        }
        char tb[40];
        const char *title = page_title(page, tb);
        uint32_t ts = 2166136261u;
        for (const char *c = title; *c; c++) ts = (ts ^ (uint8_t)*c) * 16777619u;
        ts ^= (uint32_t)page << 24 ^ (uint32_t)title_colour(page) << 8;
        if (ts != title_state) {
            lcd_fill(UI_LEFT, 10, UI_WIDTH - UI_BATTERY_WIDTH - 4u, 26, C_BG);
            ui_text(UI_LEFT, 13, UI_WIDTH - UI_BATTERY_WIDTH - 8u, &UI_LARGE, title, title_colour(page), 0);
            title_state = ts;
        }
        char nb[40];
        notes_text(nb, 4);
        uint32_t ls = (uint32_t)(pole_pos() >> 7) ^ (uint32_t)page << 20 ^ (uint32_t)set.key * 7919u ^ (uint32_t)set.scale * 104729u ^
                      (uint32_t)(walk_dir + 2) << 26 ^ (uint32_t)climb_still << 29 ^ (uint32_t)(lever != 0) << 30;
        for (const char *c = nb; *c; c++) ls = (ls ^ (uint8_t)*c) * 16777619u;
        if (ls != drawn_line) { draw_note_line(page); drawn_line = ls; }
        uint32_t ps = page_state(page), rs = row_state(page);
        if (whole || ps != drawn_state || rs != drawn_rows) {
            draw_page(page, whole || rs != drawn_rows);
            drawn_state = ps;
            drawn_rows = rs;
        }
        uint32_t fs = (uint32_t)(uintptr_t)message ^ message_at * 31u ^ (uint32_t)page << 3 ^ (uint32_t)hold_on << 8 ^
                      (uint32_t)pat.arp_on << 9 ^ (uint32_t)rec_on << 10 ^ (uint32_t)fx_page2 << 11 ^ (uint32_t)glo_page2 << 12 ^
                      (uint32_t)climb_still << 13 ^ (uint32_t)(seq.n != 0) << 16;
        if (fs != drawn_footer) {
            if (message) ui_footer(message, C_KEY); else draw_footer(page);
            drawn_footer = fs;
        }
#if !BOARD_SMK37
        uint8_t battery_level = read_battery_level(now);
        if (battery_drawn != battery_level) { draw_battery(battery_level); battery_drawn = battery_level; }
#endif
        idle_ok = 0;
    }
}
