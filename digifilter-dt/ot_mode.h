/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef DF_DT_OT_MODE_H
#define DF_DT_OT_MODE_H

enum {
    DF_OT_TYPE = 14,
    OT_BASE_SLOT = 0x1a, OT_WIDTH_SLOT = 0x1b, OT_DEPTH_SLOT = 0x1c,
    OT_ATK_SLOT = 0x1d, OT_DEC_SLOT = 0x1e, OT_Q_SLOT = 0x1f, OT_DIST_SLOT = 0x20,
    OT_HP_SLOT = 0x21, OT_LP_SLOT = 0x22, OT_Q_TARGET_SLOT = 0x23,
    OT_ENV_TARGET_SLOT = 0x2f, OT_HOLD_SLOT = 0x30, OT_AMP_HOLD_SLOT = 0x27,
};

void df_ot_envelopes(unsigned char *params, unsigned triggers, unsigned releases);
void df_ot_render(unsigned char *params, int *audio, unsigned voice, int entering);
void df_ot_sync_knobs(unsigned char *kit);

#endif
