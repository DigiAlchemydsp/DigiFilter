/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef OT_FILTER_H
#define OT_FILTER_H

struct ot_filter_params {
    unsigned char base, width, resonance, hp24, lp24, q_target, dist;
    signed char envelope;
    unsigned char envelope_targets_width;
};

void ot_filter_reset(unsigned voice);
void ot_filter_run(unsigned voice, int *audio, const struct ot_filter_params *params);

#endif
