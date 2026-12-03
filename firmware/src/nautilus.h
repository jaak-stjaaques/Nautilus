/* SPDX-License-Identifier: GPL-3.0-only */
/* NAUTILUS's voices: everything here runs in the audio interrupt (or is set up for it by the main loop).
 *
 *   A SHEPARD VOICE  a note is not one tone but eight, an octave apart, heard through a window that fades the
 *                    highest and the lowest away. Let the note rise and every partial rises with it; the top one
 *                    fades out as a new one fades in at the bottom. It sounds as if it climbs, and climbs, and never
 *                    leaves. (Roger Shepard's tones, 1964; Jean-Claude Risset's endless glissando, 1968.)
 *                    So a pitch here is only a pitch class, 0 .. 12 semitones: an octave up is the same note.
 *   THE CLIMB        every voice walks up (or down) the scale, a step at a time (STEPS, GLIDES), or slides
 *                    (SLIDE): forever, at the CLIMB's pace. OCT+ / OCT- and the SELECT knob walk it by hand.
 *   THE WINDOW       CENTER: where the window sits (dark .. bright); WIDTH: how many octaves you hear (2 .. 8).
 *   THE ENGINES      PEARL (sines that grow an organ's mixture: the twelfth and the seventeenth), REED (sines that
 *                    grow a soft saw's harmonics) and WIND (narrow bands of noise, a wind that whistles in tune).
 *                    No resonator, no plucked string: one wavetable morph, or a noise band, per partial.
 *   THE PEARL'S PAN  each partial sits left or right by where it is in its octave: as a note climbs, its partials
 *                    swing across, side to side (SPREAD).
 *   THE ARP          held notes in turn; ACCEL makes it a Risset rhythm: it speeds up (or slows down) for ever,
 *                    three layers of pulses an octave of tempo apart, the fastest fading out as a slower one fades in.
 *
 * Every number is an integer (no FPU): pitches in 1/256 semitone (Q8), levels in Q15, envelopes in Q24. The control
 * rate is a block of 16 frames. */
#include "nautilus_tables.h"

#define VOICES_MAX 4u
#define PARTS 8u                                /* partials a voice: 8 octaves */
#define OCT_Q8 3072                             /* an octave in Q8 semitones */
#define SPAN_Q8 (OCT_Q8 * (int32_t)PARTS)       /* the window's width at its widest */
#define SUB 16u
#define Q15 32767
#define ENV_ONE (1 << 24)

enum { ENG_PEARL, ENG_REED, ENG_WIND, ENGINES };
static const char *const engine_names[ENGINES] = {"PEARL", "REED", "WIND"};
static const char *const engine_char_names[ENGINES] = {"OVERTONES", "BITE", "BREATH"};

enum { WALK_STEPS, WALK_GLIDES, WALK_SLIDE, WALKS };
static const char *const walk_names[WALKS] = {"STEPS", "GLIDES", "SLIDE"};

enum { LT_TIDE, LT_WIDTH, LT_VIBRATO, LT_TREMOLO, LT_SPIN, LFO_TARGETS };
static const char *const lfo_target_names[LFO_TARGETS] = {"TIDE", "WIDTH", "VIBRATO", "TREMOLO", "SPIN"};
enum { LS_SINE, LS_TRIANGLE, LS_RISE, LS_FALL, LS_RANDOM, LFO_SHAPES };
static const char *const lfo_shape_names[LFO_SHAPES] = {"SINE", "TRIANGLE", "RISE", "FALL", "RANDOM"};

enum { AP_UP, AP_DOWN, AP_UPDOWN, AP_RANDOM, AP_SPIRAL, AP_PARADOX, ARP_PATTERNS };
static const char *const arp_pattern_names[ARP_PATTERNS] = {"UP", "DOWN", "UP-DOWN", "RANDOM", "SPIRAL", "PARADOX"};
static const uint8_t arp_div[] = {24, 12, 8, 6, 4, 3};   /* ticks of 24 a quarter */
static const char *const arp_rate_names[] = {"1/4", "1/8", "1/8 T", "1/16", "1/16 T", "1/32"};
#define ARP_RATES (sizeof arp_div)

/* ------------------------------------------------------------------------------------------- the sound patch */
typedef struct {
    uint8_t engine, chr, stretch, drift;        /* EDIT (ALGORITHM: the engine) */
    uint8_t spread, walk, center, width;        /* EDIT's SPREAD; HOME */
    int8_t climb, accel;                        /* HOME's CLIMB (-9 .. 9); ARP's ACCEL (-5 .. 5) */
    uint8_t attack, decay, sustain, release;    /* ENV */
    uint8_t lfo_target, lfo_rate, lfo_depth, lfo_shape;   /* LFO */
    uint8_t arp_pattern, arp_rate, gate, lfo_on;          /* ARP; LFO on */
    uint8_t arp_on, echo, echo_time, hall;      /* ARP on; FX */
    uint8_t shimmer, feedback, size, dry;       /* FX */
    uint8_t rise, pad[3];                       /* FX 2 (the shimmer's interval) */
} patch_t;
static patch_t pat;

/* ------------------------------------------------------------------------------------------------ helpers */
static inline int32_t sinq(uint32_t ph)         /* 2^32 a cycle -> -32767..32767 */
{
    uint32_t i = ph >> 22, f = (ph >> 6) & 0xFFFFu;
    int32_t a = sine1k[i], b = sine1k[i + 1u];
    return a + (((b - a) * (int32_t)f) >> 16);
}
static inline int32_t mul15(int32_t a, int32_t b) { return (int32_t)(((int64_t)a * b) >> 15); }
static inline int32_t clampi(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : v > hi ? hi : v; }
static uint32_t rnd_next(uint32_t *s) { *s = *s * 1664525u + 1013904223u; return *s >> 16; }
static inline int32_t wrap_oct(int32_t p) { p %= OCT_Q8; return p < 0 ? p + OCT_Q8 : p; }
static inline int32_t wrap_half(int32_t d)      /* a distance in pitch class: the short way round, -6 .. +6 semitones */
{
    d = wrap_oct(d);
    return d > OCT_Q8 / 2 ? d - OCT_Q8 : d;
}

static uint32_t pitch_inc(int32_t p)            /* a pitch (Q8 semitones) -> the phase step a frame */
{
    p = clampi(p, 0, 135 * 256);
    uint32_t oct = (uint32_t)p / 3072u, r = (uint32_t)p - oct * 3072u, i = r >> 2, f = r & 3u;
    uint32_t a = exp2_q30[i], ratio = a + (((exp2_q30[i + 1u] - a) * f) >> 2);
    return (uint32_t)(((uint64_t)INC_NOTE0 * ratio) >> 30) << oct;
}

static int32_t window_q15(int32_t x, int32_t wscale)   /* x: 0 .. SPAN_Q8 across the window; wscale Q8 (256: all 8) */
{
    if (x <= 0 || x >= SPAN_Q8) return 0;
    int32_t t = (int32_t)(((uint32_t)x << 16) / (uint32_t)SPAN_Q8);   /* Q16 0..1 (32-bit: the chip has no 64-bit divide) */
    t = 32768 + (((t - 32768) * wscale) >> 8);
    if (t <= 0 || t >= 65536) return 0;
    int32_t i = t >> 8, f = t & 255, a = hann257[i], b = hann257[i + 1];
    return a + (((b - a) * f) >> 8);
}

/* ------------------------------------------------------------------------------------------------ a voice */
enum { ST_OFF, ST_ATTACK, ST_DECAY, ST_RELEASE };
typedef struct {
    int32_t cur;                                /* Q8 pitch class 0 .. 3072 (an octave is the same note) */
    int32_t glide_left, gstep;                  /* Q8: how far the glide still goes, how far a block */
    int32_t step, extra;                        /* its note: a step of the scale (+ the CLIMB's), and semitones more (Q8) */
    uint32_t ph[PARTS], drift_ph[PARTS];
    int32_t env, env_prev;                      /* Q24 */
    int32_t vel;                                /* Q15 */
    int32_t gate;                               /* frames until an ARP note lets go (0: held) */
    int32_t nz[2];                              /* WIND: two noise bands' low-passes */
    uint32_t seed, age;
    uint8_t stage, id, fresh;
    int32_t level_now, pc_now;                  /* (for the screen) Q15, Q8 */
} voice_t;
static voice_t vc[VOICES_MAX];

/* ---- what the main loop publishes (one writer: the main loop) */
enum { EV_ON, EV_OFF, EV_ALL_OFF };
typedef struct { uint8_t type, id; int16_t step; int16_t extra; int16_t vel; } note_ev_t;
#define EV_N 32u
static note_ev_t ev_q[EV_N];
static volatile uint32_t ev_w, ev_r;            /* written by the main loop / by the ISR */

#define ARP_MAX 16u
static int16_t arp_list[ARP_MAX];               /* the steps the arp plays, low to high */
static volatile uint32_t arp_n;
static volatile uint32_t arp_restart, arp_on_now;
static volatile uint32_t arp_tick_frames = 5512; /* frames a step at the ARP's RATE */

static volatile int32_t walk_nudge;             /* the main loop's hand on the staircase: steps to walk now */
static volatile int32_t walk_dir;               /* the CLIMB: -1, 0, +1 */
static volatile uint32_t walk_period = 22050;   /* frames between two steps (STEPS, GLIDES); a semitone (SLIDE) */
static volatile uint32_t lever;                 /* OCT+ / OCT- held: 1 up, 2 down */
static volatile uint32_t lever_period = 2756;
static volatile uint32_t voices_now = 4;
static volatile uint32_t retune_seq;           /* the key or the scale changed: every voice to its note again */

/* the ISR's, for the screen and the main loop */
static volatile int32_t walk_steps;             /* how many steps the CLIMB has walked (the main loop reads) */
static volatile int32_t slide_q8;               /* the slide's pitch class offset, Q8 */
static volatile uint32_t arp_hits, arp_last_vel, arp_layer_pub[3], risset_s_pub;
#define MIDI_OUT_N 16u
static volatile uint8_t mo_note[MIDI_OUT_N], mo_on[MIDI_OUT_N];
static volatile uint32_t mo_w;

/* ---- the derived settings (the main loop works them out from the patch: dinghy.c, sound_publish) */
static volatile int32_t atk_step = ENV_ONE / 8, dec_fall = 16000000, rel_fall = 16000000, sus_lvl = ENV_ONE / 2;
static volatile int32_t center_q8 = 64 * 256, wscale = 512, chr_q15, stretch_q8, drift_q8, spread_q15;
static volatile int32_t wind_k = 400, wind_gain = 256;
static volatile uint32_t lfo_inc, lfo_on_now;

/* ------------------------------------------------------------------------------------------- the voices */
static uint32_t age_now;
static void voice_aim(voice_t *v, int32_t glide_blocks);

static int32_t note_pitch(int32_t step, int32_t extra)   /* a note's pitch class, the CLIMB walked in */
{
    int32_t n = scale_now.size ? scale_now.size : 1, s = (step + walk_steps) % n;   /* (an octave is the same note: */
    return wrap_oct(scale_step_pitch(s < 0 ? s + n : s) + extra);                     /* however far it has climbed) */
}

static void voice_start(voice_t *v, uint8_t id, int32_t step, int32_t extra, int32_t vel, int32_t glide_blocks)
{
    int32_t was_sounding = v->stage != ST_OFF && v->env > ENV_ONE / 64;
    v->id = id;
    v->step = step;
    v->extra = extra;
    v->vel = vel;
    v->gate = 0;
    v->age = ++age_now;
    if (was_sounding && glide_blocks) voice_aim(v, glide_blocks);   /* (mono: slide from where it is) */
    else { v->cur = note_pitch(step, extra); v->glide_left = 0; }
    v->stage = ST_ATTACK;                       /* from where it is: a voice still sounding is never cut */
    v->fresh = 1;
}

static void voice_aim(voice_t *v, int32_t glide_blocks)   /* go to its note (the CLIMB moved): the short way round */
{
    int32_t d = wrap_half(note_pitch(v->step, v->extra) - v->cur);
    if (!d) { v->glide_left = 0; return; }
    if (glide_blocks <= 1) { v->cur = wrap_oct(v->cur + d); v->glide_left = 0; return; }
    v->glide_left = d;
    v->gstep = d / glide_blocks;
    if (!v->gstep) v->gstep = d > 0 ? 1 : -1;
}

static voice_t *voice_pick(void)                /* a free one; or the oldest let go; or the oldest */
{
    uint32_t n = voices_now ? voices_now : 1u;
    voice_t *best = &vc[0];
    for (uint32_t i = 0; i < n; i++) if (vc[i].stage == ST_OFF) return &vc[i];
    uint32_t oldest = ~0u;
    for (uint32_t i = 0; i < n; i++) if (vc[i].stage == ST_RELEASE && vc[i].age < oldest) { oldest = vc[i].age; best = &vc[i]; }
    if (oldest != ~0u) return best;
    for (uint32_t i = 0; i < n; i++) if (vc[i].age < oldest) { oldest = vc[i].age; best = &vc[i]; }
    return best;
}

static void events_take(void)
{
    while (ev_r != ev_w) {
        note_ev_t e = ev_q[ev_r % EV_N];
        ev_r++;
        if (e.type == EV_ALL_OFF) {
            for (uint32_t i = 0; i < VOICES_MAX; i++) if (vc[i].stage != ST_OFF) vc[i].stage = ST_RELEASE;
        } else if (e.type == EV_OFF) {
            for (uint32_t i = 0; i < VOICES_MAX; i++)
                if (vc[i].id == e.id && (vc[i].stage == ST_ATTACK || vc[i].stage == ST_DECAY)) vc[i].stage = ST_RELEASE;
        } else {
            voice_t *v = voices_now <= 1u ? &vc[0] : voice_pick();
            voice_start(v, e.id, e.step, e.extra, e.vel, voices_now <= 1u ? 40 : 0);
        }
    }
    for (uint32_t i = voices_now; i < VOICES_MAX; i++) if (vc[i].stage != ST_OFF) vc[i].stage = ST_RELEASE;
}

/* ---------------------------------------------------------------------------- the staircase (the CLIMB) */
static uint32_t walk_cnt, lever_was;
static int32_t lever_cnt, nudge_seen;
static uint32_t retune_seen;
static uint32_t slide_frac;                     /* Q24 semitones, 0 .. 12 << 24: the slide's pitch class, fine */
#define SLIDE_OCT (12u << 24)
#define LEVER_DELAY 15435                       /* frames before a held OCT repeats (0.35 s) */

static void climb_block(uint32_t n)
{
    int32_t moved = 0, glide = 3;               /* blocks (STEPS: a click-free 1 ms) */
    if (pat.walk == WALK_GLIDES) glide = (int32_t)(walk_period / SUB) * 4 / 5;
    int32_t nudge = walk_nudge;
    if (nudge != nudge_seen) { moved += nudge - nudge_seen; nudge_seen = nudge; if (pat.walk == WALK_GLIDES) glide = 300; }
    uint32_t lv = lever, pressed = lv && !lever_was;
    lever_was = lv;
    if (pat.walk == WALK_SLIDE) {
        /* the slide: a semitone every walk_period frames, smoothly; OCT held slides faster (and wins) */
        uint32_t q = 0;
        int32_t dir = walk_dir;
        if (dir) q = (n << 24) / (walk_period ? walk_period : 1u);   /* (n <= 16: fits) */
        if (lv) { q = (n << 24) / (lever_period ? lever_period : 1u); dir = lv == 1u ? 1 : -1; }
        q %= SLIDE_OCT;
        if (dir > 0) { slide_frac += q; if (slide_frac >= SLIDE_OCT) slide_frac -= SLIDE_OCT; }
        else if (dir < 0) { slide_frac = slide_frac >= q ? slide_frac - q : slide_frac + SLIDE_OCT - q; }
        slide_q8 = (int32_t)(slide_frac >> 16);
    } else {
        if (walk_dir) {
            walk_cnt += n;
            if (walk_cnt >= walk_period) { walk_cnt -= walk_period; moved += walk_dir; }
        } else walk_cnt = 0;
        if (pressed) { moved += lv == 1u ? 1 : -1; lever_cnt = -LEVER_DELAY; glide = 3; }
        else if (lv) {                          /* held: on up (or down) the stairs, a step every 1/16 */
            lever_cnt += (int32_t)n;
            if (lever_cnt >= (int32_t)lever_period) { lever_cnt -= (int32_t)lever_period; moved += lv == 1u ? 1 : -1; glide = 3; }
        }
    }
    if (retune_seq != retune_seen && !moved) {
        retune_seen = retune_seq;
        for (uint32_t i = 0; i < VOICES_MAX; i++) if (vc[i].stage != ST_OFF) voice_aim(&vc[i], 40);
    }
    if (moved) {
        walk_steps += moved;
        for (uint32_t i = 0; i < VOICES_MAX; i++) if (vc[i].stage != ST_OFF) voice_aim(&vc[i], glide);
    }
}

/* ------------------------------------------------------------------------------ the arp, and its Risset */
static uint32_t arp_acc, arp_pos, arp_rnd = 0x2545F491u, risset_j;
static int32_t arp_spiral;
static uint8_t arp_rr, arp_first;
static const uint16_t risset_cycle[5] = {512, 256, 128, 64, 32};   /* finest ticks a doubling (multiples of 8) */

static int32_t arp_choose(int32_t *extra)       /* the next note of the pattern */
{
    uint32_t n = arp_n;
    *extra = 0;
    if (!n) return 0;
    if (n > ARP_MAX) n = ARP_MAX;
    int32_t i;
    switch (pat.arp_pattern) {
    case AP_DOWN: i = (int32_t)(n - 1u - arp_pos % n); break;
    case AP_UPDOWN: {
        uint32_t len = n > 1u ? 2u * n - 2u : 1u, k = arp_pos % len;
        i = (int32_t)(k < n ? k : len - k);
        break;
    }
    case AP_RANDOM: i = (int32_t)(rnd_next(&arp_rnd) % n); break;
    case AP_SPIRAL:                             /* up, and every round starts a step higher: it never comes back */
        i = (int32_t)(arp_pos % n);
        if (arp_pos && i == 0) arp_spiral = (arp_spiral + 1) % (scale_now.size ? scale_now.size : 1);
        return arp_list[i] + arp_spiral;
    case AP_PARADOX:                            /* each note, then a tritone away: is that up or down? */
        i = (int32_t)(arp_pos / 2u % n);
        if (arp_pos & 1u) *extra = 6 * 256;
        break;
    default: i = (int32_t)(arp_pos % n); break;
    }
    return arp_list[i];
}

static void arp_hit(int32_t vel, uint32_t gate_frames)
{
    int32_t extra, step = arp_choose(&extra);
    arp_pos++;
    uint32_t nv = voices_now ? voices_now : 1u;
    voice_t *v = &vc[arp_rr++ % nv];
    voice_start(v, 0xFF, step, extra, vel, 0);
    v->gate = (int32_t)gate_frames;
    arp_hits++;
    arp_last_vel = (uint32_t)vel;
    uint32_t w = mo_w;                          /* (MIDI out: the main loop sends it) */
    mo_note[w % MIDI_OUT_N] = (uint8_t)(60 + (note_pitch(step, extra) + 128) / 256 % 12);
    mo_on[w % MIDI_OUT_N] = (uint8_t)(vel >> 8 | 1);
    mo_w = w + 1u;
}

static void arp_block(uint32_t n)
{
    if (arp_restart) { arp_restart = 0; arp_acc = 0; arp_pos = 0; arp_spiral = 0; risset_j = 0; arp_first = 1; }
    if (!arp_on_now || !arp_n) return;
    if (arp_first) {                            /* the first note at once */
        arp_first = 0;
        arp_hit(Q15, arp_tick_frames * pat.gate / 100u + 64u);
        if (pat.accel) risset_j = 1;
        return;
    }
    int32_t accel = pat.accel;
    uint32_t base = arp_tick_frames;
    if (!accel) {                               /* a plain arp */
        arp_acc += n << 8;
        if (arp_acc < base << 8) return;
        arp_acc -= base << 8;
        arp_hit(Q15, base * pat.gate / 100u + 64u);
        return;
    }
    /* Risset: the finest of three layers ticks at half the RATE x 2^s; s runs 0 .. 1 (or back) over a cycle, then
     * every layer becomes the next one. Layer k (0 the slowest) is heard at hann((k + s) / 3). */
    uint32_t cyc = risset_cycle[clampi(accel < 0 ? -accel : accel, 1, 5) - 1];
    uint32_t sj = risset_j * 768u / cyc;        /* s in 1/768 */
    if (accel < 0) sj = 768u - sj;
    uint32_t m = exp2_q30[sj > 768u ? 768u : sj] >> 14;   /* Q16: the tempo's factor, 1 .. 2 */
    uint32_t fine = base / 2u;
    arp_acc += (uint32_t)(((uint64_t)n * m) >> 8);   /* Q8 frames */
    risset_s_pub = sj;
    if (arp_acc < fine << 8) return;
    arp_acc -= fine << 8;
    uint32_t j = risset_j, amp[3];
    for (uint32_t k = 0; k < 3u; k++) {
        uint32_t t = (k * 768u + sj) * 256u / (3u * 768u);   /* 0..256 */
        amp[k] = (uint32_t)hann257[t > 256u ? 256u : t];
        arp_layer_pub[k] = amp[k];
    }
    uint32_t v = amp[2];                        /* the fastest layer hits every tick, the middle every 2nd, the slowest every 4th */
    if (j % 2u == 0u && amp[1] > v) v = amp[1];
    if (j % 4u == 0u && amp[0] > v) v = amp[0];
    if (++risset_j >= cyc) risset_j = 0;
    if (v > 1500u) arp_hit((int32_t)v, fine * pat.gate / 100u * 256u / (m >> 8) + 64u);
}

/* ------------------------------------------------------------------------------------------------- the LFO */
static uint32_t lfo_ph, lfo_held_rnd = 0x51A3u;
static int32_t lfo_held;
static int32_t lfo_value(void)                  /* -32767 .. 32767, by SHAPE */
{
    uint32_t ph = lfo_ph;
    switch (pat.lfo_shape) {
    case LS_TRIANGLE: { int32_t t = (int32_t)(ph >> 16); return t < 32768 ? t * 2 - 32767 : (65535 - t) * 2 - 32767; }
    case LS_RISE: return (int32_t)(ph >> 16) - 32768;
    case LS_FALL: return 32767 - (int32_t)(ph >> 16);
    case LS_RANDOM: return lfo_held;
    default: return sinq(ph);
    }
}

/* -------------------------------------------------------------------------------------------- the render */
static const int16_t *const wt_b[ENGINES] = {wt_pipe, wt_reed, wt_sine};
static const int32_t morph_top[ENGINES] = {107 * 256, 99 * 256, 135 * 256};   /* above it a partial's overtones fade (no aliasing) */

static void voice_render(voice_t *v, int32_t *outl, int32_t *outr, uint32_t n, int32_t lfo_v, int32_t depth)
{
    /* ---- the envelope (a block; the level is drawn as a line across it) */
    v->env_prev = v->env;
    if (v->gate) {
        v->gate -= (int32_t)n;
        if (v->gate <= 0) { v->gate = 0; if (v->stage == ST_ATTACK || v->stage == ST_DECAY) v->stage = ST_RELEASE; }
    }
    switch (v->stage) {
    case ST_ATTACK:
        v->env += atk_step;
        if (v->env >= ENV_ONE) { v->env = ENV_ONE; v->stage = ST_DECAY; }
        break;
    case ST_DECAY: {
        int32_t s = sus_lvl;
        v->env = s + (int32_t)(((int64_t)(v->env - s) * dec_fall) >> 24);
        break;
    }
    case ST_RELEASE:
        v->env = (int32_t)(((uint64_t)(uint32_t)v->env * (uint32_t)rel_fall) >> 24);
        if (v->env < 400) { v->env = 0; v->stage = ST_OFF; }
        break;
    default: v->env = 0; break;
    }
    /* ---- the pitch: the glide, the slide, the vibrato */
    if (v->glide_left) {
        int32_t g = v->gstep;
        if ((g > 0 && g >= v->glide_left) || (g < 0 && g <= v->glide_left)) { g = v->glide_left; }
        v->cur = wrap_oct(v->cur + g);
        v->glide_left -= g;
    }
    int32_t pc = v->cur + slide_q8;
    if (pat.lfo_target == LT_VIBRATO) pc += mul15(lfo_v, depth) >> 8;   /* (up to half a semitone) */
    pc = wrap_oct(pc);
    v->pc_now = pc;
    if (!v->env && !v->env_prev) { v->level_now = 0; return; }
    v->level_now = v->env >> 9;

    /* ---- the window: CENTER, WIDTH (and the LFO's TIDE or WIDTH) */
    int32_t center = center_q8, ws = wscale;
    if (pat.lfo_target == LT_TIDE) center += mul15(lfo_v, depth) * 24 * 256 >> 15;   /* up to two octaves */
    if (pat.lfo_target == LT_WIDTH) ws = clampi(ws + (mul15(lfo_v, depth) * 384 >> 15), 256, 1024);
    int32_t lo = center - SPAN_Q8 / 2, rel = wrap_oct(pc - lo);
    int32_t norm = ws * 32;                     /* Q15: the eight partials' sum stays ~1 at any WIDTH */
    uint32_t spin = pat.lfo_target == LT_SPIN ? lfo_ph : 0u;
    int32_t spread = spread_q15;
    if (pat.lfo_target == LT_SPIN && depth > spread) spread = depth;

    int32_t al[PARTS], ar[PARTS], mo[PARTS];
    uint32_t inc[PARTS], live = 0, idx[PARTS];
    const int16_t *wb = wt_b[pat.engine % ENGINES];
    int32_t top = morph_top[pat.engine % ENGINES];
    for (uint32_t i = 0; i < PARTS; i++) {
        int32_t x = rel + OCT_Q8 * (int32_t)i;
        int32_t a = mul15(window_q15(x, ws), norm);
        if (a < 160) continue;                 /* (-46 dB: not worth the time) */
        int32_t p = lo + x + (((x - SPAN_Q8 / 2) / 12) * stretch_q8 >> 8);   /* STRETCH: octaves a little wide */
        v->drift_ph[i] += 4100u + i * 1311u + (uint32_t)(v - vc) * 977u;
        p += (sinq(v->drift_ph[i] << 6) * drift_q8) >> 15;
        if (p < 0) continue;
        inc[live] = pitch_inc(p);
        idx[live] = i;
        int32_t pan = mul15(sinq((uint32_t)x * 699051u + spin), spread);   /* left or right, by where it is in its octave */
        al[live] = mul15(a, 23170 - pan * 7 / 10);
        ar[live] = mul15(a, 23170 + pan * 7 / 10);
        mo[live] = p < top - 12 * 256 ? chr_q15 : p >= top ? 0 : mul15(chr_q15, (top - p) * 32767 / (12 * 256));
        live++;
    }

    int32_t trem = pat.lfo_target == LT_TREMOLO ? 32767 - ((mul15(lfo_v, depth) + depth) >> 1) * 3 / 4 : 32767;
    int32_t amp = mul15(v->vel, trem);
    int32_t e0 = v->env_prev >> 9, de0 = ((v->env >> 9) - e0) / (int32_t)n;
    int32_t e = (amp * e0) >> 15, de = (amp * de0) >> 15;
    static int32_t bl[SUB], br[SUB], nzb[2][SUB];
    for (uint32_t f = 0; f < n; f++) bl[f] = br[f] = 0;

    if (pat.engine == ENG_WIND) {
        /* two streams of noise, each low-passed into a narrow band: a sine times it is that band around the partial */
        int32_t k = wind_k, g = wind_gain;
        for (uint32_t s = 0; s < 2u; s++) {
            int32_t y = v->nz[s];
            for (uint32_t f = 0; f < n; f++) {
                v->seed = v->seed * 1664525u + 1013904223u;
                y += (((int32_t)(v->seed >> 16) - 32768) - y) * k >> 15;
                nzb[s][f] = clampi((y * g) >> 8, -32767, 32767);
            }
            v->nz[s] = y;
        }
        for (uint32_t j = 0; j < live; j++) {
            uint32_t ph = v->ph[idx[j]], dph = inc[j];
            const int32_t *nz = nzb[idx[j] & 1u];
            int32_t gl = al[j], gr = ar[j];
            for (uint32_t f = 0; f < n; f++) {
                ph += dph;
                int32_t s = (wt_sine[ph >> 21] * nz[f]) >> 15;
                bl[f] += (s * gl) >> 15;
                br[f] += (s * gr) >> 15;
            }
            v->ph[idx[j]] = ph;
        }
    } else {
        for (uint32_t j = 0; j < live; j++) {
            uint32_t ph = v->ph[idx[j]], dph = inc[j];
            int32_t gl = al[j], gr = ar[j], m = mo[j];
            if (m < 64) {
                for (uint32_t f = 0; f < n; f++) {
                    ph += dph;
                    int32_t s = wt_sine[ph >> 21];
                    bl[f] += (s * gl) >> 15;
                    br[f] += (s * gr) >> 15;
                }
            } else {
                for (uint32_t f = 0; f < n; f++) {
                    ph += dph;
                    uint32_t i = ph >> 21;
                    int32_t a = wt_sine[i], s = a + (((wb[i] - a) * m) >> 15);
                    bl[f] += (s * gl) >> 15;
                    br[f] += (s * gr) >> 15;
                }
            }
            v->ph[idx[j]] = ph;
        }
    }
    for (uint32_t f = 0; f < n; f++) {
        outl[f] += mul15(bl[f], e);
        outr[f] += mul15(br[f], e);
        e += de;
    }
}

/* -------------------------------------------------------------------------------------------- the block */
static void voices_block(int32_t *out, uint32_t frames)
{
    static int32_t ol[SUB], orr[SUB];
    events_take();
    for (uint32_t b = 0; b < frames; b += SUB) {
        uint32_t n = frames - b < SUB ? frames - b : SUB;
        climb_block(n);
        arp_block(n);
        uint32_t prev = lfo_ph;
        lfo_ph += lfo_inc * n;
        if (lfo_ph < prev) lfo_held = (int32_t)(rnd_next(&lfo_held_rnd) & 0xFFFFu) - 32768;
        int32_t depth = lfo_on_now ? pat.lfo_depth * 327 : 0, lv = lfo_value();
        for (uint32_t i = 0; i < n; i++) ol[i] = orr[i] = 0;
        for (uint32_t k = 0; k < VOICES_MAX; k++) voice_render(&vc[k], ol, orr, n, lv, depth);
        for (uint32_t i = 0; i < n; i++) { out[2u * (b + i)] += ol[i]; out[2u * (b + i) + 1u] += orr[i]; }
    }
}

static void voices_init(void)
{
    for (uint32_t k = 0; k < VOICES_MAX; k++) {
        vc[k].seed = 0x1234567u + k * 7919u;
        for (uint32_t i = 0; i < PARTS; i++) { vc[k].drift_ph[i] = (k * 8u + i) * 0x13579BDu; vc[k].ph[i] = i * 0x2000000u; }
    }
}
