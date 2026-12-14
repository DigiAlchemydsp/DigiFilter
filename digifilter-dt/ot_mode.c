/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ot_mode.h"
#include "../shared/ot_filter.h"

#define ENV_ONE (1 << 16)

/* The first test build uses linear segments. Exact OT time curves need capture. */
struct ot_env {
    int level, step, phase, hold, remaining, length, error, remainder;
};
static struct ot_env envelopes[8];
static unsigned note_down, triggered, active_mask;

static int word(const unsigned char *params, unsigned slot)
{
    return *(const unsigned short *)(params + 2 * slot - 0x32);
}

static int value(const unsigned char *params, unsigned slot)
{
    int v = word(params, slot) >> 8;
    return v < 128 ? v : 127;
}

/* OS 1.54 runs the stock Base/Width stage before the TYPE dispatcher.
 * OT stores slopes in those same words. Present open cutoffs only during
 * that call, preserving the exact live words for OT and for subsequent blocks. */
void df_ot_base_width(int *audio, unsigned char *records, unsigned flags)
{
    unsigned short saved[8][2];
    unsigned mask = 0;
    for (unsigned v = 0; v < 8; ++v) {
        unsigned char *p = records + 106 * v;
        if (p[0x44] != DF_OT_TYPE)
            continue;
        unsigned short *bw = (unsigned short *)(p + 0x54);
        mask |= 1u << v;
        saved[v][0] = bw[0];
        saved[v][1] = bw[1];
        bw[0] = 0;
        bw[1] = 127 << 8;
    }
    ((void (*)(int *, unsigned char *, unsigned))0x40073168)(audio, records, flags);
    for (unsigned v = 0; mask; ++v, mask >>= 1) {
        if (mask & 1) {
            unsigned short *bw = (unsigned short *)(records + 106 * v + 0x54);
            bw[0] = saved[v][0];
            bw[1] = saved[v][1];
        }
    }
}

void df_ot_envelopes(unsigned char *params, unsigned triggers, unsigned releases)
{
    ((void (*)(unsigned char *, unsigned, unsigned))0x40073304)(params, triggers, releases);
    triggered = triggers;
    note_down = (note_down & ~releases) | triggers;
    for (unsigned voice = 0; voice < 8; ++voice) {
        if (params[0x44 + voice * 106] != DF_OT_TYPE)
            active_mask &= ~(1u << voice);
    }
}

static int duration(int knob)
{
    return 1 + (knob * knob >> 3);
}

/* Carry the division remainder so both ramps end on their exact block. */
static void begin_segment(struct ot_env *env, int knob)
{
    env->remaining = env->length = duration(knob);
    env->step = ENV_ONE / env->length;
    env->remainder = ENV_ONE - env->step * env->length;
    env->error = 0;
}

static int increment(struct ot_env *env)
{
    env->error += env->remainder;
    --env->remaining;
    if (env->error < env->length)
        return env->step;
    env->error -= env->length;
    return env->step + 1;
}

static void step_envelope(struct ot_env *env, const unsigned char *params, unsigned voice)
{
    if ((triggered >> voice) & 1) {
        env->phase = 1;
        env->level = 0;
        begin_segment(env, value(params, OT_ATK_SLOT));
    }
    if (env->phase == 1) {
        env->level += increment(env);
        if (env->remaining)
            return;
        env->level = ENV_ONE;
        env->phase = 2;
        int hold = value(params, OT_AMP_HOLD_SLOT);
        env->hold = !value(params, OT_HOLD_SLOT) ? 0 : hold == 127 ? -1 : duration(hold);
        begin_segment(env, value(params, OT_DEC_SLOT));
        return;
    }
    if (env->phase == 2) {
        if (env->hold == -1 && ((note_down >> voice) & 1))
            return;
        if (env->hold > 0) {
            --env->hold;
            return;
        }
        env->phase = 3;
    }
    if (env->phase == 3) {
        env->level -= increment(env);
        if (!env->remaining) {
            env->level = 0;
            env->phase = 0;
        }
    }
}

void df_ot_render(unsigned char *params, int *audio, unsigned voice, int entering)
{
    struct ot_env *env = &envelopes[voice];
    if (entering || !(active_mask & (1u << voice))) {
        active_mask |= 1u << voice;
        env->level = 0;
        env->phase = 0;
        ot_filter_reset(voice);
    }
    step_envelope(env, params, voice);
    int depth = value(params, OT_DEPTH_SLOT) - 64;
    if (depth == 63)
        depth = 64;
    int env_mod = (env->level * depth) >> 15;
    if (env_mod < -127)
        env_mod = -127;
    else if (env_mod > 127)
        env_mod = 127;
    struct ot_filter_params controls = {
        .base = value(params, OT_BASE_SLOT),
        .width = value(params, OT_WIDTH_SLOT),
        .resonance = value(params, OT_Q_SLOT),
        .hp24 = value(params, OT_HP_SLOT) != 0,
        .lp24 = value(params, OT_LP_SLOT) != 0,
        .q_target = value(params, OT_Q_TARGET_SLOT) & 3,
        .dist = value(params, OT_DIST_SLOT),
        .envelope = env_mod,
        .envelope_targets_width = value(params, OT_ENV_TARGET_SLOT) != 0,
    };
    /* The voice bus is Q31. The donor model's clipping ceiling and
     * drive table are Q27. Convert Q31 -> Q27 before processing, then
     * apply the native 1/4 output gain (* 4) to match stock LP/HP. */
    for (int i = 0; i < 32; ++i)
        audio[i] >>= 4;
    ot_filter_run(voice, audio, &controls);
    for (int i = 0; i < 32; ++i)
        audio[i] *= 4;
}

/* The serializer retains the complete BASE/WIDTH words, but omits the spare
 * slots. Use distinct low-byte donors for OT and COMB. The low byte encodes
 * an OT boolean as 1 or 2, keeping 0 available for pre-OT sounds. */
void df_ot_sync_knobs(unsigned char *kit)
{
    static unsigned char *previous_kit;
    static unsigned char previous_ot[8];
    static const unsigned spare[] = {OT_ENV_TARGET_SLOT, OT_HOLD_SLOT};
    static const unsigned donor[] = {OT_BASE_SLOT, OT_WIDTH_SLOT};
    if (!kit)
        return;
    for (int t = 0; t < 8; ++t) {
        volatile unsigned short *sound = (volatile unsigned short *)(kit + 0x34 + t * 0xa2);
        int ot = sound[0x19] == DF_OT_TYPE << 8;
        if (ot) {
            for (int i = 0; i < 2; ++i) {
                const unsigned mirror = sound[donor[i]] & 0xff;
                const unsigned value = mirror ? mirror == 2 : i == 0;
                if (sound[spare[i]] != value << 8) {
                    sound[spare[i]] = (unsigned short)(value << 8);
                    ((void (*)(int,int,int))0x400771e8)(value << 8, t, spare[i]);
                }
            }
        } else if (previous_ot[t] && kit == previous_kit) {
            unsigned a = sound[0x21] & 0xff, b = sound[0x22] & 0xff;
            sound[spare[0]] = a ? (a-1) << 8 : 0;
            sound[spare[1]] = b ? (b-1) << 8 : 0;
        }
        previous_ot[t] = ot;
    }
    previous_kit = kit;
}
