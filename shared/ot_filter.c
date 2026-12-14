/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ot_filter.h"
#include "df_dsp.h"
#include "ot_svf.h"

struct ot_drive_coef { int gain_q12, threshold; };
#include "ot_dist_map.h"

extern void ot_hp(int *, int, const int *, int *);
extern void ot_lp(int *, int, const int *, int *);
extern void ot_hp_ramp(int *, const int *, int *);
extern void ot_lp_ramp(int *, const int *, int *);

struct ot_section {
    int state[2];
    struct df_coef coef;
    int frequency, q;
};

struct ot_voice {
    struct ot_section section[4];
    int drive, started;
};

static struct ot_voice voices[8];

void ot_filter_reset(unsigned voice)
{
    struct ot_voice *v = &voices[voice];
    v->drive = 0;
    v->started = 0;
    for (int i = 0; i < 4; ++i) {
        v->section[i].state[0] = 0;
        v->section[i].state[1] = 0;
        v->section[i].frequency = -1;
    }
}

typedef void (*section_process)(int *, int, const int *, int *);
typedef void (*section_ramp)(int *, const int *, int *);

/* Interpolate neighbouring response anchors. Split before multiplying
 * to keep the signed product in range, including full cutoff sweeps. */
static int interpolate(int a, int b, int f)
{
    int d = b - a;
    return a + (d >> 5) * f + (((d & 31) * f + 16) >> 5);
}

enum { FIXED_SLOPE = 128 };

static void render_section(struct ot_section *section, section_process process,
                           section_ramp ramp, int *audio, int frequency, int q)
{
    if (section->frequency == frequency && section->q == q) {
        process(audio, 32, (const int *)&section->coef, section->state);
        return;
    }
    struct df_coef next;
    int f = q >= 127 ? 0 : q & 31;
    const int *anchor = ot_svf[frequency][q == FIXED_SLOPE ? 5 : (q == 127 ? 4 : q >> 5)];
    if (!f) {
        next.a1 = anchor[0];
        next.a2 = anchor[1];
        next.a3 = anchor[2];
        next.c1 = anchor[3];
    } else {
        const int *upper = ot_svf[frequency][(q >> 5) + 1];
        next.a1 = interpolate(anchor[0], upper[0], f);
        next.a2 = interpolate(anchor[1], upper[1], f);
        next.a3 = interpolate(anchor[2], upper[2], f);
        next.c1 = interpolate(anchor[3], upper[3], f);
    }
    next.c0 = next.c2 = 0;
    if (section->frequency < 0) {
        process(audio, 32, (const int *)&next, section->state);
    } else {
        /* The output taps read only a1, a2, a3 and c1. Build the exact
         * floor-rounded quarter steps once per coefficient. */
        const int old[] = {section->coef.a1, section->coef.a2,
                           section->coef.a3, section->coef.c1};
        const int target[] = {next.a1, next.a2, next.a3, next.c1};
        int interpolated[4][4];
        for (int i = 0; i < 4; ++i) {
            const int delta = target[i] - old[i];
            const int quarter = delta >> 2;
            interpolated[0][i] = old[i] + quarter;
            interpolated[1][i] = old[i] + (delta >> 1);
            interpolated[2][i] = target[i] - quarter - ((delta & 3) != 0);
            interpolated[3][i] = target[i];
        }
        ramp(audio, &interpolated[0][0], section->state);
    }
    section->coef = next;
    section->frequency = frequency;
    section->q = q;
}

/* Q27 endpoints and weights 1..7 leave room for rounding in int32.
 * The eighth sample is already the exact destination. */
static int fade(int a, int b, int weight)
{
    return a + (((b - a) * weight + 4) >> 3);
}

static void run_stage(struct ot_section *section, section_process process,
                      section_ramp ramp, int *audio, int enabled, int frequency, int q, int smooth)
{
    int was_enabled = section->frequency >= 0;
    int crossing = smooth && enabled != was_enabled;
    int dry[7];
    if (crossing)
        for (int i = 0; i < 7; ++i)
            dry[i] = audio[i];
    if (enabled) {
        if (!was_enabled)
            section->state[0] = section->state[1] = 0;
        render_section(section, process, ramp, audio, frequency, q);
    } else if (crossing) {
        process(audio, 7, (const int *)&section->coef, section->state);
        section->frequency = -1;
    }
    if (crossing)
        for (int i = 0; i < 7; ++i)
            audio[i] = fade(dry[i], audio[i], enabled ? i + 1 : 7 - i);
}

static int apply_drive(int x, struct ot_drive_coef c, int drive)
{
    /* -6 dB pre-drive headroom for Digitakt's hotter voice bus, Q15 cubic
     * soft-clipper, and smooth gain compensation as DIST rises (0 dB match at
     * DIST=1, tapering down at high DIST so loudness rises gently, not hugely). */
    int hx = df_clampi(x >> 1, -(c.threshold << 1), c.threshold << 1);
    int y = (hx >> 12) * c.gain_q12 + ((hx & 4095) * c.gain_q12 >> 12);
    const int limit = 0x04000000; /* 2^26 in Q27 */
    int u = df_clampi(y, -limit, limit) >> 11; /* Q15 in [-32768, 32768] */
    int u2 = (u * u) >> 15;
    int u3 = (u * u2) >> 15;
    int out = ((3 * u - u3) >> 1) << 11; /* [-2^26, 2^26] */
    int trim = 341; /* 1.00x unity across DIST 1..42 (no early volume drop) */
    if (drive > 42) {
        int d = drive - 42; /* 1..85 */
        trim = 341 - ((d * 3435) >> 10); /* 341 at 42 -> 56 (~-15.7 dB) at 127 */
        if (trim < 56)
            trim = 56;
    }
    return (out >> 8) * trim;
}

void ot_filter_run(unsigned voice, int *audio, const struct ot_filter_params *p)
{
    struct ot_voice *v = &voices[voice];
    const int base = df_clampi(p->base + (p->envelope_targets_width ? 0 : p->envelope), 0, 127);
    const int width = df_clampi(p->width + (p->envelope_targets_width ? p->envelope : 0), 0, 127);
    const int high_edge = df_clampi(base + width, 0, 127);
    const int hp = !!p->hp24, lp = !!p->lp24;
    const int resonance = p->resonance > 127 ? 127 : p->resonance;
    const int hq = (p->q_target & 1) ? resonance : 0;
    const int lq = (p->q_target & 2) ? resonance : 0;
    int smooth = v->started;
    int silent = !audio[0] && (base || high_edge != 127);
    if (silent)
        for (int i = 1; i < 32; ++i)
            if (audio[i]) {
                silent = 0;
                break;
            }
    int before[4][2];
    if (silent)
        for (int i = 0; i < 4; ++i) {
            before[i][0] = v->section[i].state[0];
            before[i][1] = v->section[i].state[1];
        }
    run_stage(&v->section[0], ot_hp, ot_hp_ramp, audio, base != 0,
              base, hq, smooth);
    run_stage(&v->section[1], ot_hp, ot_hp_ramp, audio, base && hp,
              base, FIXED_SLOPE, smooth);
    run_stage(&v->section[2], ot_lp, ot_lp_ramp, audio, high_edge != 127,
              high_edge, lq, smooth);
    run_stage(&v->section[3], ot_lp, ot_lp_ramp, audio, high_edge != 127 && lp,
              high_edge, FIXED_SLOPE, smooth);

    /* Never infer integrator silence from the last cascade output alone. */
    if (silent) {
        /* At sub-bass settings the quantised integrators can freeze at
         * nonzero DC. Only release a larger residual when every active
         * state is stationary and the entire output block is constant. */
        int quiet = 1, frozen = 1;
        for (int i = 0; i < 4; ++i) {
            const struct ot_section *sec = &v->section[i];
            if (sec->frequency < 0)
                continue;
            for (int j = 0; j < 2; ++j) {
                int x = sec->state[j];
                if (x < -512 || x > 512)
                    quiet = 0;
                if (x != before[i][j] || x < -16384 || x > 16384)
                    frozen = 0;
            }
        }
        for (int i = 0; (quiet || frozen) && i < 32; ++i) {
            if (audio[i] < -512 || audio[i] > 512)
                quiet = 0;
            if (audio[i] != audio[0] || audio[i] < -16384 || audio[i] > 16384)
                frozen = 0;
        }
        if (quiet || frozen) {
            for (int i = 0; i < 4; ++i)
                v->section[i].state[0] = v->section[i].state[1] = 0;
            if (frozen && !quiet)
                for (int i = 0; i < 32; ++i)
                    audio[i] = (audio[i] * (31 - i) + 16) >> 5;
            else if (audio[0] || !frozen)
                for (int i = 0; i < 32; ++i)
                    audio[i] = 0;
        }
    }

    int drive = p->dist & 127;
    int start = 0;
    if (smooth && drive != v->drive) {
        struct ot_drive_coef old = ot_drive_map[v->drive];
        struct ot_drive_coef next = ot_drive_map[drive];
        for (; start < 7; ++start) {
            int x = audio[start];
            int a = v->drive ? apply_drive(x, old, v->drive) : x;
            int b = drive ? apply_drive(x, next, drive) : x;
            audio[start] = fade(a, b, start + 1);
        }
    }
    if (drive)
        for (int i = start; i < 32; ++i)
            audio[i] = apply_drive(audio[i], ot_drive_map[drive], drive);
    v->drive = drive;
    v->started = 1;
}
