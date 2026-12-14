/* Digi Filter: the FLTR page's FREQ/RES response *curve* for the new modes.
 *
 * The stock page draws the curve itself, from UI-model state, so nothing the
 * DSP writes reaches it (see RE_NOTES.md). Patching the page's drawView vtable
 * word (0x401842a0) with an op:ptr site does not survive a multi-mod build:
 * that slot is the shared track-parameter page view class, and core's ev_draw
 * event trampoline owns it whenever a mod subscribes to ev_draw (see RE_NOTES
 * §11). So instead this mod subscribes to core's ev_draw: after the whole frame
 * has been drawn (stock curve included) digifilter_draw paints over it.
 *
 * The handler walks the view controller's view list (the same list drawAll
 * iterates), takes the top view, and when its page kind is the FLTR kind (6)
 * and the active track's TYPE is one of ours, paints the BP/BP2 band-pass bell,
 * the COMB/TRASH comb teeth, or the OB4/OB2 ladder's lowpass over the graph area.
 *
 * The curve is the same shape the DSP makes (filter_tables.h): BP/BP2 a
 * state-variable band pass at FREQ with RESO, COMB/TRASH the harmonic peaks of a
 * comb at FREQ. It is drawn in the same graph box the stock page uses so it
 * reads as the same UI.
 */

/* ---- firmware addresses (OS 1.54) ---- */
#define F_400c19a6 0x400c1bce
#define F_401a9d9c 0x401aa09c
#define F_4197b6b4 0x4197c6b4
#define F_4197cf88 0x4197df88
#define F_4199dc44 0x4199ec44
/* ---- end of the firmware addresses ---- */

typedef int int32;
typedef unsigned int uint32;

#include "../shared/filter_tables.h"
#include "ot_mode.h"

/* the firmware's drawing primitives (OS 1.54) */
typedef void (*fillrect_t)(void *bmp, int x0, int y0, int x1, int y1, int colour);
#define FILLRECT ((fillrect_t)F_400c19a6)    /* colour 0 clear, 1 set, -1 invert */
/* The page kind: the view's kind vector is at +124, its end at +128 and the
 * shown index at +144; kind = vector[index] (as digieq/digipoly read it). */
#define VIEW_KINDS(view) (*(int32 **)((char *)(view) + 124))
#define VIEW_KINDS_END(view) (*(int32 **)((char *)(view) + 128))
#define VIEW_INDEX(view) (*(int32 *)((char *)(view) + 144))

/* The view controller drawAll (0x400ca382) walks: a circular list of view nodes
 * whose sentinel is embedded at ctrl+0x14, with the first node at *(ctrl+0x1c).
 * A node's view object is at +8 and its next at +0. The controller is the
 * second argument of an ev_draw handler. */
#define CTRL_SENTINEL(ctrl) ((char *)(ctrl) + 0x14)
#define CTRL_HEAD(ctrl) (*(char **)((char *)(ctrl) + 0x1c))
#define NODE_VIEW(node) (*(void **)((char *)(node) + 8))
#define NODE_NEXT(node) (*(char **)(node))

/* the active track and the pattern's kit (RE_NOTES): kit + 0x20 + t*0xa2 is the
 * track's sound block, slot s a word at +0x14 + 2s. */
#define UI_KIT (*(unsigned char *volatile *)F_4199dc44)
#define ACTIVE_TRACK (*(volatile int *)F_4197b6b4)
#define FSLOT(kit, t, s) ((int)(*(unsigned short *)((kit) + 0x20 + (t) * 0xa2 + 0x14 + 2 * (s))))
#define FS_TYPE 0x19
#define FS_FREQ 0x1a
#define FS_RESO 0x1b
/* COMB/TRASH controls on the second page: spare sound slots (47/48), driven by
 * two commandeered 'Error' descriptors (see page2_setup). They coexist with the
 * stock Base/Width/Env Delay/SRR knobs, which are left untouched; the comb
 * feedback is the RESO/GAIN knob (slot 0x1b). */
#define FS_HARM 0x2f
#define FS_DAMP 0x30

/* the FLTR page kind. The page-kind list is at view+124 (vector), the index at
 * view+144; kind -> layout is 0x400657b2 (20 x 44 bytes at RAM 0x4197cf88),
 * whose +8.. are the 8 knob descriptor ids. The FLTR page's layout is
 * {ATK, DEC, SUS, REL, FREQ, RESO, TYPE, ENV} = ids {34,35,36,37,30,32,33,38}
 * = kind 6 (confirmed from the gui.snap RAM layout table). The second FLTR
 * page (FLTR pressed again) is kind 7 = {EnvDelay, -, -, SRR, Base, Width, -,
 * Routing} = ids {39,0,0,42,40,41,0,43}; the '-' entries are empty dotted boxes
 * (descriptor id 0). */
#define FLTR_KIND 6
#define FLTR2_KIND 7

/* kind -> layout: 20 entries of 44 bytes at RAM 0x4197cf88 (function
 * 0x400657b2). Entry +8..+39 are the 8 encoder descriptor ids (32-bit). */
#define LAYOUT_TABLE ((unsigned)F_4197cf88)
#define LAYOUT_STRIDE 44
#define LAYOUT_PAGE2 (LAYOUT_TABLE + FLTR2_KIND * LAYOUT_STRIDE)
#define LAYOUT_IDS ((volatile unsigned *)(LAYOUT_PAGE2 + 8))

/* The parameter descriptor table (0x401a9d9c, 0x34 bytes each). Descriptors 0..16
 * are unused 'Error' placeholders (group 0xffff); for COMB/TRASH we commandeer
 * 13/14/15 as real filter descriptors for the new knobs and restore them after.
 * Field offsets: +2 group, +6 slot, +14 range, +18 step, +0x30 short name. */
#define DESC_TABLE ((unsigned)F_401a9d9c)
#define DESC_STRIDE 0x34
#define DESC_NEW0 14
#define DESC_NEW1 15
#define PARAM_WIDGET(id, offset) (*(volatile unsigned *)(0x4197e2f8 + (id) * 84 + (offset)))
#define WIDGET_FLAGS 0
#define WIDGET_FORMAT 32
#define DESC_TEMPLATE 42                 /* copy SRR's fields (it draws a dial), override the rest */

static const char DF_L_HARM[] = "HARM";
static const char DF_L_DAMP[] = "DAMP";

enum { FM_BP, FM_BP2, FM_COMB, FM_TRASH, FM_NMODES };
#define FM_FIRST_TYPE 8
/* the OB-1 modes (filter.c, docs/ob1.md): TYPE 12, 13; here modes FM_NMODES and FM_NMODES + 1 */
#define FM_OB4 FM_NMODES
#define FM_OB2 (FM_NMODES + 1)
#include "../shared/ob1_vcf.h"
#include "../shared/ob1_tables.h"

/* Graph box: the FLTR page's FREQ/RES response area (screen 128 x 64, firmware
 * bitmap row 0 = the bottom). Measured off the stock page: the box is x 20..71,
 * E.fb rows 40..56 (top-origin) = firmware rows 7..23. */
#define GX0 20
#define GX1 71
#define GY0 7
#define GY1 23

/* The small filter-type box to the right of the response graph (same rows as
 * the graph box). The 17x17 cell includes the stock border; the stock page
 * draws an "EQ n" glyph and name inside it. */
#define TBX0 77
#define TBX1 93
#define TBY0 7
#define TBY1 23

static int32 curve[128];                 /* raw response per frequency step */
static int curve_lowpass;                /* OB4/OB2: no taper on the left, a lowpass runs flat to the edge */

static int clampi(int v, int lo, int hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

static int32 mulsh(int32 a, int32 b, int sh)
{
    uint32 ua = a < 0 ? -(uint32)a : (uint32)a, ub = b < 0 ? -(uint32)b : (uint32)b;
    uint32 al = ua & 0xffff, ah = ua >> 16, bl = ub & 0xffff, bh = ub >> 16;
    uint32 ll = al * bl, lh = al * bh, hl = ah * bl, hh = ah * bh;
    uint32 mid = (ll >> 16) + (lh & 0xffff) + (hl & 0xffff);
    uint32 lo = (ll & 0xffff) | (mid << 16);
    uint32 hi = hh + (lh >> 16) + (hl >> 16) + (mid >> 16);
    if ((a < 0) != (b < 0)) {
        lo = ~lo + 1;
        hi = ~hi + (lo == 0);
    }
    return (int32)((hi << (32 - sh)) | (lo >> sh));
}

static uint32 udivq16(uint32 x, uint32 y)     /* floor(x * 65536 / y) */
{
    uint32 rem = x, q = 0;
    int i;
    for (i = 0; i < 16; i++) {
        rem <<= 1;
        q <<= 1;
        if (rem >= y) {
            rem -= y;
            q |= 1;
        }
    }
    return q;
}

/* log2(v) x 256, v > 0 (LOG2Q8 as Digi EQ) */
static const unsigned short LOG2Q8[256] = {
    0, 3, 6, 8, 11, 14, 16, 19, 22, 24, 27, 29, 32, 34, 37, 39,
    42, 45, 47, 50, 52, 54, 57, 59, 62, 64, 67, 69, 71, 74, 76, 78,
    81, 83, 85, 88, 90, 92, 94, 97, 99, 101, 103, 105, 108, 110, 112, 114,
    116, 119, 121, 123, 125, 127, 129, 131, 133, 135, 138, 140, 142, 144, 146, 148,
    150, 152, 154, 156, 158, 160, 162, 164, 166, 168, 169, 171, 173, 175, 177, 179,
    181, 183, 185, 186, 188, 190, 192, 194, 196, 197, 199, 201, 203, 205, 206, 208,
    210, 212, 213, 215, 217, 219, 220, 222, 224, 225, 227, 229, 231, 232, 234, 236,
    237, 239, 241, 242, 244, 246, 247, 249, 250, 252, 254, 255, 257, 259, 260, 262,
    263, 265, 267, 268, 270, 271, 273, 274, 276, 277, 279, 281, 282, 284, 285, 287,
    288, 290, 291, 293, 294, 296, 297, 299, 300, 302, 303, 305, 306, 308, 309, 311,
    312, 314, 315, 316, 318, 319, 321, 322, 324, 325, 326, 328, 329, 331, 332, 333,
    335, 336, 338, 339, 340, 342, 343, 345, 346, 347, 349, 350, 351, 353, 354, 355,
    357, 358, 359, 361, 362, 363, 365, 366, 367, 369, 370, 371, 373, 374, 375, 377,
    378, 379, 380, 382, 383, 384, 386, 387, 388, 389, 391, 392, 393, 394, 396, 397,
    398, 399, 401, 402, 403, 404, 406, 407, 408, 409, 411, 412, 413, 414, 415, 417,
    418, 419, 420, 421, 423, 424, 425, 426, 427, 429, 430, 431, 432, 433, 434, 436,
};

static int log2q8(uint32 v)
{
    int p = 31;
    uint32 m;
    while (!(v >> p))
        p--;
    m = p >= 8 ? v >> (p - 8) : v << (8 - p);
    return p * 256 + LOG2Q8[m & 255];
}

/* BP/BP2: the band-pass magnitude of the same trapezoidal SVF the DSP runs
 * (a1 = 1/(1+g(g+k)), c0 = -1, c1 = k, c2 = 0): at the frequency step x, with
 * r = g(x)/g(f): for r <= 1 the response is r*k / sqrt((1-r^2)^2 + (r k)^2)
 * (band gain), in half-dB. k is scaled down (narrow: *3/4, wide: *1/2) so the
 * bell is narrower than the DSP's as-drawn Q. */
static int bp_db2(int fi, int qi, int x, int wide)
{
    int32 g = wide ? G27[fi] << 1 : G27[fi];     /* BP2: roughly double the width */
    /* k in Q16 (k27 >> 11): the products below must stay under 2^32 (the old
     * Q27 k made num^2 wrap, which drew noise). */
    int32 k = (K27[wide ? (qi >> 1) : qi] >> 11) * (wide ? 1 : 3) / (wide ? 2 : 4);
    int32 G = G27[x], t, num, den, n, d;
    /* r = |g(x)/g(f)| in Q16, then the band gain is r*k / sqrt((1-r^2)^2+(r k)^2). */
    if (G <= g)
        t = udivq16(G, (uint32)g);
    else
        t = udivq16((uint32)g, G);
    num = mulsh(k, t, 16);                        /* r*k */
    den = (1 << 16) - mulsh(t, t, 16);            /* 1 - r^2 */
    if (den < 0)
        den = -den;
    n = mulsh(num, num, 16);
    d = mulsh(den, den, 16) + n;
    if (n <= 0)
        return -200;
    if (d <= 0)
        return 200;
    return ((log2q8(n) - log2q8(d)) * 1541 + 32768) >> 16;
}

/* Q15 cos(2*pi*i/256): the comb's phase cos(2*pi*f*D/fs) is looked up here. */
static const short COS15[256] = {
     32767,  32757,  32728,  32678,  32609,  32521,  32412,  32285,
     32137,  31971,  31785,  31580,  31356,  31113,  30852,  30571,
     30273,  29956,  29621,  29268,  28898,  28510,  28105,  27683,
     27245,  26790,  26319,  25832,  25329,  24811,  24279,  23731,
     23170,  22594,  22005,  21403,  20787,  20159,  19519,  18868,
     18204,  17530,  16846,  16151,  15446,  14732,  14010,  13279,
     12539,  11793,  11039,  10278,   9512,   8739,   7962,   7179,
      6393,   5602,   4808,   4011,   3212,   2410,   1608,    804,
         0,   -804,  -1608,  -2410,  -3212,  -4011,  -4808,  -5602,
     -6393,  -7179,  -7962,  -8739,  -9512, -10278, -11039, -11793,
    -12539, -13279, -14010, -14732, -15446, -16151, -16846, -17530,
    -18204, -18868, -19519, -20159, -20787, -21403, -22005, -22594,
    -23170, -23731, -24279, -24811, -25329, -25832, -26319, -26790,
    -27245, -27683, -28105, -28510, -28898, -29268, -29621, -29956,
    -30273, -30571, -30852, -31113, -31356, -31580, -31785, -31971,
    -32137, -32285, -32412, -32521, -32609, -32678, -32728, -32757,
    -32767, -32757, -32728, -32678, -32609, -32521, -32412, -32285,
    -32137, -31971, -31785, -31580, -31356, -31113, -30852, -30571,
    -30273, -29956, -29621, -29268, -28898, -28510, -28105, -27683,
    -27245, -26790, -26319, -25832, -25329, -24811, -24279, -23731,
    -23170, -22594, -22005, -21403, -20787, -20159, -19519, -18868,
    -18204, -17530, -16846, -16151, -15446, -14732, -14010, -13279,
    -12539, -11793, -11039, -10278,  -9512,  -8739,  -7962,  -7179,
     -6393,  -5602,  -4808,  -4011,  -3212,  -2410,  -1608,   -804,
         0,    804,   1608,   2410,   3212,   4011,   4808,   5602,
      6393,   7179,   7962,   8739,   9512,  10278,  11039,  11793,
     12539,  13279,  14010,  14732,  15446,  16151,  16846,  17530,
     18204,  18868,  19519,  20159,  20787,  21403,  22005,  22594,
     23170,  23731,  24279,  24811,  25329,  25832,  26319,  26790,
     27245,  27683,  28105,  28510,  28898,  29268,  29621,  29956,
     30273,  30571,  30852,  31113,  31356,  31580,  31785,  31971,
     32137,  32285,  32412,  32521,  32609,  32678,  32728,  32757,
};

/* Feedback-comb magnitude |1 / (1 - g e^-jwD)| from the cos of the phase wD
 * (Q15). log2q8(|den|^2) falls at the teeth (den -> 0) and rises between them,
 * so 4600 - log2q8(den) peaks at the teeth. g in Q15 (RESO). */
static int comb_mag(int c, int g)
{
    int gc = mulsh(g, c, 15);
    int den = (1 << 15) + mulsh(g, g, 15) - 2 * gc;   /* |1 - g e^-jwD|^2, Q15 */
    int l;
    if (den < 0)
        den = -den;
    if (den < 1)
        den = 1;
    l = log2q8((uint32)den);                          /* ~3840 quiet .. ~4480 */
    if (l > 4600)
        l = 4600;
    return 4600 - l;                                  /* quiet ~240, tooth ~1690 */
}

/* The tooth phase step per display column, so the teeth are laid out evenly (the
 * graph x-axis is logarithmic; a literal harmonic comb crams every tooth into the
 * top octave). FREQ (fi) sets the density across the whole range with no dead
 * zone, so turning FREQ sweeps the teeth from end to end; Q12 so it is
 * fractional. The box is only ~50 px, so the step is capped (< 64) to keep the
 * teeth at least a pixel apart and crisp. */
#define TOOTH_Q (5 << 12)                      /* step at fi = 0, Q12 */
#define comb_dstep(fi) (TOOTH_Q + (fi) * ((64 << 12) - TOOTH_Q) / 127)

/* COMB: sharp, evenly spaced teeth (depth from the Feedback knob, 0..127). */
static int comb_db2(int fi, int fb, int x)
{
    int idx = ((x * comb_dstep(fi)) >> 12) & 255;
    return comb_mag(COS15[idx], fb * 235);
}

/* TRASH: a denser comb (its own series) with a lower feedback, but the same
 * continuous sweep over FREQ. */
static int trash_db2(int fi, int fb, int x)
{
    int idx = ((x * comb_dstep(fi) * 3 / 2) >> 12) & 255;
    return comb_mag(COS15[idx], fb * 130);
}

static int col2step(int x)
{
    return (x - GX0 - 1) * 127 / (GX1 - GX0 - 2);
}

#define CH (GY1 - GY0 - 4)              /* the drawn curve's height, in rows */

/* build the logical per-column curve (0 = floor, +CH = peak) for the active
 * track's mode. The displayed depth scales with FREQ/RESO directly, so turning a
 * knob moves the curve instead of the normaliser flattening it; it clamps only
 * at the extreme ends. */
/* OB4/OB2: the ladder's response from OB1_CURVE (half-dB by FREQ steps from the cutoff), between the two
 * rows around RESO (0, 16, .. 112, then 127), drawn from -36 dB (the floor) to +18 dB, so RESO 0's passband
 * sits at 2/3 height and a resonant peak rises above it. */
#define OB_FLOOR2 (-72)
#define OB_SPAN2  108
static void ob_curve(int mode, int fi, int qi)
{
    const signed char (*c)[129] = OB1_CURVE[mode == FM_OB2];
    int lvl = qi >> 4, span = lvl < 7 ? 16 : 15, frac = qi - 16 * lvl, x;   /* row lvl + 1: 16 steps up, 127 from 112 */
    fi = OB1_POSITION[fi];
    for (x = 0; x < 128; x++) {
        int d = clampi(x - fi + 64, 0, 128);
        int v = c[lvl][d] + (c[lvl + 1][d] - c[lvl][d]) * frac / span;
        curve[x] = CH * clampi(v - OB_FLOOR2, 0, OB_SPAN2) / OB_SPAN2;
    }
}

static void build_curve(int mode, int fi, int qi)
{
    int x, pass;
    curve_lowpass = mode >= FM_OB4;
    if (mode >= FM_OB4) {
        ob_curve(mode, fi, qi);
        return;
    }
    if (mode == FM_COMB || mode == FM_TRASH) {
        /* the teeth sit above the quiet floor; the floor is the comb's own
         * minimum, so Feedback raises the teeth from it (clamps only at max). */
        int base = (mode == FM_COMB) ? 240 : 120;
        for (x = 0; x < 128; x++) {
            int v = (mode == FM_COMB) ? comb_db2(fi, qi, x)
                                      : trash_db2(fi, qi, x);
            int d = v - base;
            curve[x] = CH * (d < 0 ? 0 : d > 1500 ? 1500 : d) / 1500;
        }
    } else {
        /* BP/BP2: the peak height from Q (deeper with RESO), the shape from the
         * SVF magnitude, then smoothed (the integer ratio/log2 result steps). */
        int depth = CH * (5 + qi) / 20;
        for (x = 0; x < 128; x++) {
            int32 d = bp_db2(fi, qi, x, mode == FM_BP2);   /* ~ +50 .. -78 dB */
            if (d > 0)
                d = 0;
            curve[x] = (int32)depth * 50 / (50 - d);       /* 0 .. depth */
        }
        for (pass = 0; pass < 3; pass++) {
            int32 prev = curve[0];
            for (x = 1; x < 127; x++) {
                int32 cur = curve[x];
                curve[x] = (prev + 2 * cur + curve[x + 1]) / 4;
                prev = cur;
            }
        }
    }
}

/* Map the logical curve to a row, then taper it towards the floor at both box
 * edges so the curve never ends in a vertical "brickwall". */
static int curve_y(int s, int v)
{
    int w = (s < 8 && !curve_lowpass) ? s : (s > 119) ? (127 - s) : 8;
    return GY0 + 2 + v * w / 8;
}

/* TYPE-box icons: 17x17 bitmaps (row 0 = bottom, bit x = column TBX0+x).
 * Ported from the Digitone adapter. Each icon includes the cell border, so
 * clearing the full cell removes the stock "EQ n" artwork cleanly. */
static const unsigned BP_GLYPH[17] = {
    0x0FFFE, 0x10001, 0x17FFD, 0x10FE1, 0x10FE1, 0x10FE1, 0x10FE1, 0x10FE1, 0x107C1, 0x107C1, 0x107C1, 0x107C1, 0x10381, 0x10381, 0x10381, 0x10101, 0x0FFFE,
};
static const unsigned BP2_GLYPH[17] = {
    0x0FFFE, 0x10001, 0x17FFD, 0x17FFD, 0x17FFD, 0x17FFD, 0x13FF9, 0x13FF9, 0x13FF9, 0x11FF1, 0x11FF1, 0x10FE1, 0x10FE1, 0x107C1, 0x10381, 0x10101, 0x0FFFE,
};
static const unsigned COMB_GLYPH[17] = {
    0x0FFFE, 0x10001, 0x17FFD, 0x17FFD, 0x17FFD, 0x17FFD, 0x17FFD, 0x14925, 0x14925, 0x14925, 0x14925, 0x14925, 0x14925, 0x14925, 0x14925, 0x14925, 0x0FFFE,
};
static const unsigned TRASH_GLYPH[17] = {
    0x0FFFE, 0x10001, 0x13FF9, 0x12449, 0x12449, 0x12449, 0x12449, 0x12449, 0x12449, 0x12449, 0x12449, 0x12009, 0x17FFD, 0x10381, 0x10001, 0x10001, 0x0FFFE,
};
static const unsigned OB4_GLYPH[17] = {
    0x0FFFE, 0x10001, 0x10FFD, 0x10FFD, 0x10FFD, 0x107FD, 0x107FD, 0x107FD, 0x103FD, 0x103FD, 0x103FD, 0x10381, 0x10381, 0x10381, 0x10381, 0x10381, 0x0FFFE,
};
static const unsigned OB2_GLYPH[17] = {
    0x0FFFE, 0x10001, 0x17FFD, 0x17FFD, 0x17FFD, 0x17FFD, 0x13FFD, 0x11FFD, 0x10FFD, 0x107FD, 0x103FD, 0x10381, 0x10381, 0x10381, 0x10381, 0x10381, 0x0FFFE,
};
/* Octatrack OT emblem (17x17 Digitakt icon frame). */
static const unsigned OT_GLYPH[17] = {
    0x0FFFE, 0x10001, 0x10001, 0x10001, 0x11879, 0x118FD, 0x118CD, 0x118CD, 0x118CD, 0x118CD, 0x118CD, 0x17EFD, 0x17E79, 0x10001, 0x10001, 0x10001, 0x0FFFE,
};

static void type_glyph(void *bmp, int mode)
{
    static const unsigned *const glyphs[] = {
        BP_GLYPH, BP2_GLYPH, COMB_GLYPH, TRASH_GLYPH, OB4_GLYPH, OB2_GLYPH, OT_GLYPH,
    };
    const unsigned *g = glyphs[mode == DF_OT_TYPE ? 6 : (mode >= 0 && mode < 6 ? mode : 5)];
    int r;
    FILLRECT(bmp, TBX0, TBY0, TBX1, TBY1, 0);
    for (r = 0; r < 17; r++) {
        unsigned rowbits = g[r];
        int x = 0;
        while (x < 17) {
            int start;
            if (!(rowbits & (1u << x))) {
                x++;
                continue;
            }
            start = x;
            while (x < 17 && (rowbits & (1u << x)))
                x++;
            FILLRECT(bmp, TBX0 + start, TBY0 + r, TBX0 + x - 1, TBY0 + r, 1);
        }
    }
}

/* read the active track's TYPE/FREQ/RESO from the pattern's kit */
static int read_track(int *type, int *fi, int *qi)
{
    unsigned char *kit = UI_KIT;
    int t = ACTIVE_TRACK;
    int ty;
    if (!kit || t < 0 || t > 7)
        return 0;
    ty = FSLOT(kit, t, FS_TYPE) >> 8;      /* the slot word is the value << 8 */
    if (ty < FM_FIRST_TYPE || ty > FM_FIRST_TYPE + FM_OB2)
        return 0;
    *type = ty - FM_FIRST_TYPE;
    *fi = clampi((unsigned)FSLOT(kit, t, FS_FREQ) >> 8, 0, 127);
    /* COMB/TRASH: the feedback is the RESO/GAIN knob (slot 0x1b), 0..127.
     * BP/BP2: the DSP caps RESO at 13/15 (see filter.c) — match it so the
     * drawn curve shows the resonance the audio gets. */
    if (*type == FM_COMB || *type == FM_TRASH || *type >= FM_OB4)
        *qi = clampi((unsigned)FSLOT(kit, t, FS_RESO) >> 8, 0, 127);
    else
        *qi = clampi((unsigned)FSLOT(kit, t, FS_RESO) >> 11, 0, 15) * 13 / 15;
    if (*type >= FM_OB4)                  /* the OB ladder uses 75% of the RESO travel */
        *qi = ob1_reso_depth(*qi);
    return 1;
}

/* the active track's TYPE, or -1 */
static int active_type(void)
{
    unsigned char *kit = UI_KIT;
    int t = ACTIVE_TRACK;
    if (!kit || t < 0 || t > 7)
        return -1;
    return FSLOT(kit, t, FS_TYPE) >> 8;
}

static void copy_descriptor(volatile void *dst, const volatile void *src)
{
    volatile unsigned *out = dst;
    const volatile unsigned *in = src;
    for (unsigned i = 0; i < DESC_STRIDE / sizeof(unsigned); ++i) {
        unsigned word = in[i];
        /* Keep the load and store separate. A ColdFire MOVE with a
         * postincrement source can advance the base of its indexed destination. */
        __asm__ volatile ("" : "+d"(word));
        out[i] = word;
    }
}

/* Filter descriptor for a spare sound slot, using the stock SRR definition. */
static void df_desc(unsigned id, int slot, const char *name)
{
    volatile unsigned char *d = (volatile unsigned char *)(DESC_TABLE + id * DESC_STRIDE);
    const volatile void *t = (const volatile void *)(DESC_TABLE + DESC_TEMPLATE * DESC_STRIDE);
    copy_descriptor(d, t);
    *(volatile unsigned short *)(d + 2) = 6;
    *(volatile unsigned short *)(d + 6) = (unsigned short)slot;
    *(volatile unsigned short *)(d + 14) = 0x7f00;
    *(volatile unsigned short *)(d + 18) = 0x0100;
    *(volatile unsigned *)(d + 0x30) = (unsigned)name;
}

static const char *ot_choice(unsigned slot, int value);

static void ot_format_choice(char *out, unsigned slot, unsigned word)
{
    const char *label = ot_choice(slot, word >> 8);
    while (*label)
        *out++ = *label++;
    *out = 0;
}

static void ot_format_slope(void *ctx, unsigned word, char *out)
{
    (void)ctx;
    ot_format_choice(out, OT_HP_SLOT, word);
}
static void ot_format_target(void *ctx, unsigned word, char *out)
{
    (void)ctx;
    ot_format_choice(out, OT_Q_TARGET_SLOT, word);
}
static void ot_format_env(void *ctx, unsigned word, char *out)
{
    (void)ctx;
    ot_format_choice(out, OT_ENV_TARGET_SLOT, word);
}
static void ot_format_hold(void *ctx, unsigned word, char *out)
{
    (void)ctx;
    ot_format_choice(out, OT_HOLD_SLOT, word);
}

static void ot_page_setup(int enabled)
{
    static const struct {
        unsigned id, max;
        const char *label, *name;
        void (*format)(void *, unsigned, char *);
    } knobs[] = {
        {38, 127, "DPTH", "Filter Envelope Depth", 0},
        {37, 127, "DIST", "Filter Distortion", (void (*)(void *, unsigned, char *))0x4005f8ce},
        {30, 127, "BASE", "Filter Base", (void (*)(void *, unsigned, char *))0x4005f8ce},
        {31, 127, "WDTH", "Filter Width", (void (*)(void *, unsigned, char *))0x4005f8ce},
        {36, 127, "Q", "Filter Resonance", (void (*)(void *, unsigned, char *))0x4005f8ce},
        {40, 1, "HP", "High-pass Slope", ot_format_slope},
        {41, 1, "LP", "Low-pass Slope", ot_format_slope},
        {39, 3, "Q TGT", "Resonance Target", ot_format_target},
        {11, 1, "ENV", "Envelope Target", ot_format_env},
        {12, 1, "HOLD", "Filter Envelope Hold", ot_format_hold},
    };
    enum { COUNT = sizeof(knobs) / sizeof(knobs[0]) };
    static const unsigned page1[8] = {34, 35, 38, 37, 30, 31, 33, 36};
    static const unsigned page2[8] = {40, 41, 39, 42, 11, 12, 0, 43};
    static unsigned old[COUNT][DESC_STRIDE / sizeof(unsigned)];
    static unsigned old_widget[COUNT], old_format[COUNT];
    static unsigned old_page1[8];
    static int active;
    volatile unsigned *p1 = (volatile unsigned *)(LAYOUT_TABLE + FLTR_KIND * LAYOUT_STRIDE + 8);

    if (active != enabled) {
        for (unsigned i = 0; i < COUNT; ++i) {
            unsigned id = knobs[i].id;
            volatile unsigned *d = (volatile unsigned *)(DESC_TABLE + id * DESC_STRIDE);
            if (enabled) {
                copy_descriptor(old[i], d);
                old_widget[i] = PARAM_WIDGET(id, WIDGET_FLAGS);
                old_format[i] = PARAM_WIDGET(id, WIDGET_FORMAT);
                if (knobs[i].format)
                    PARAM_WIDGET(id, WIDGET_FORMAT) = (unsigned)knobs[i].format;
                if (id == 11 || id == 12)
                    df_desc(id, id == 11 ? OT_ENV_TARGET_SLOT : OT_HOLD_SLOT, knobs[i].label);
                *(volatile unsigned *)(d + 0x28 / sizeof(unsigned)) = (unsigned)knobs[i].name;
                *(volatile unsigned *)(d + 0x30 / sizeof(unsigned)) = (unsigned)knobs[i].label;
                if (knobs[i].max < 127) {
                    *(volatile unsigned short *)((volatile unsigned char *)d + 14) = (unsigned short)(knobs[i].max << 8);
                    *(volatile unsigned short *)((volatile unsigned char *)d + 18) = 0;
                    d[5] = 1;                       /* the stock ROUT list parameter */
                    PARAM_WIDGET(id, WIDGET_FLAGS) = PARAM_WIDGET(43, WIDGET_FLAGS);
                }
            } else {
                copy_descriptor(d, old[i]);
                PARAM_WIDGET(id, WIDGET_FLAGS) = old_widget[i];
                PARAM_WIDGET(id, WIDGET_FORMAT) = old_format[i];
            }
        }
        for (unsigned i = 0; i < 8; ++i) {
            if (enabled)
                old_page1[i] = p1[i];
            else
                p1[i] = old_page1[i];
        }
        active = enabled;
    }
    if (enabled) {
        for (unsigned i = 0; i < 8; ++i) {
            if (p1[i] != page1[i])
                p1[i] = page1[i];
            if (LAYOUT_IDS[i] != page2[i])
                LAYOUT_IDS[i] = page2[i];
        }
    }
}

/* The second FLTR page (kind 7) for COMB/TRASH: add the comb's Harmonics and
 * Damping controls on the free C/G encoders, leaving the stock Base/Width/Env
 * Delay/SRR knobs exactly as they are (and the comb feedback is the RESO/GAIN
 * knob on page 1). We commandeer two unused 'Error' descriptors (14/15) as
 * filter descriptors on spare sound slots, put them in C/G and restore the
 * stock layout/descriptors for every other TYPE. Called every UI tick (from
 * filter.c's digifilter_tick) before the page is drawn and before encoders
 * turn, so the stock input/display path does all the work.
 *
 * kind 7 stock = {39,0,0,42,40,41,0,43}; comb = {39,0,14,42,40,41,15,43}
 * (encoders A..H; 0 = the empty dotted box). */
static void page2_setup(void)
{
    static const unsigned stock[8] = { 39, 0, 0, 42, 40, 41, 0, 43 };
    static const unsigned combm[8] = { 39, 0, 14, 42, 40, 41, 15, 43 };
    static unsigned orig[2][DESC_STRIDE / sizeof(unsigned)];
    static int init, last = -1;
    int ty = active_type(), comb = ty == FM_FIRST_TYPE + FM_COMB ||
                                    ty == FM_FIRST_TYPE + FM_TRASH;
    const unsigned *m = comb ? combm : stock;
    int i;
    ot_page_setup(ty == DF_OT_TYPE);
    if (ty == DF_OT_TYPE)
        return;
    if (!init) {
        init = 1;
        for (i = 0; i < 2; i++) {
            const volatile void *descriptor = (const volatile void *)(DESC_TABLE + (DESC_NEW0 + i) * DESC_STRIDE);
            copy_descriptor(orig[i], descriptor);
        }
    }
    if (comb != last) {                          /* only rewrite on a state change */
        last = comb;
        if (comb) {
            df_desc(DESC_NEW0, FS_HARM, DF_L_HARM);
            df_desc(DESC_NEW1, FS_DAMP, DF_L_DAMP);
        } else {
            for (i = 0; i < 2; i++) {
                volatile void *descriptor = (volatile void *)(DESC_TABLE + (DESC_NEW0 + i) * DESC_STRIDE);
                copy_descriptor(descriptor, orig[i]);
            }
        }
    }
    for (i = 0; i < 8; i++)
        if (LAYOUT_IDS[i] != m[i])
            LAYOUT_IDS[i] = m[i];
}

static void *ui_controller;
static unsigned ui_ticks;
static struct {
    const unsigned char *kit;
    int track, kind, encoder;
    unsigned fraction;
    unsigned updated;
} ot_edit;

void digifilter_page2_sync(void *ctrl)
{
    ui_controller = ctrl;
    ++ui_ticks;
    page2_setup();
}

/* the page kind the view is showing (digieq/digipoly read the vector + index) */
static int view_kind(void *view)
{
    int32 *v = VIEW_KINDS(view), *e = VIEW_KINDS_END(view);
    int i = VIEW_INDEX(view);
    if (!v || i < 0 || i >= e - v)
        return -1;
    return v[i];
}

/* This vtable entry is the inner FLTR renderer. The outer drawView remains
 * owned by core. OT's layout has no stock ADSR or frequency graph, so use
 * the stock eight-knob renderer for both OT pages. */
void df_filter_page_draw(void *view, void *bmp)
{
    page2_setup();
    int kind = view_kind(view);
    if ((kind == FLTR_KIND || kind == FLTR2_KIND) && active_type() == DF_OT_TYPE) {
        unsigned char *kit = UI_KIT;
        int track = ACTIVE_TRACK;
        volatile unsigned short *sound = (kit && track >= 0 && track < 8)
            ? (volatile unsigned short *)(kit + 0x34 + track * 0xa2) : 0;
        unsigned short base_saved = 0, width_saved = 0;
        if (sound && kind == FLTR_KIND) {
            base_saved = sound[OT_BASE_SLOT];
            width_saved = sound[OT_WIDTH_SLOT];
            sound[OT_BASE_SLOT] = base_saved & 0xff00;
            sound[OT_WIDTH_SLOT] = width_saved & 0xff00;
        }
        ((void (*)(void *, void *))0x40031802)(view, bmp);
        if (sound && kind == FLTR_KIND) {
            sound[OT_BASE_SLOT] = base_saved;
            sound[OT_WIDTH_SLOT] = width_saved;
        }
    } else {
        ((void (*)(void *, void *))0x400379ca)(view, bmp);
    }
}

/* The track-parameter page view in the controller's list (drawAll iterates the
 * list and calls each view's drawView, so the view is present whenever its page
 * is shown). Its kind is the currently shown page, so we look for a FLTR kind
 * rather than assuming the view is the last one: other screens/overlays stay in
 * the list too. Returns the view and sets *kind to FLTR_KIND (page 1) or
 * FLTR2_KIND (page 2). */
static void *page_view(void *ctrl, int *kind)
{
    char *node, *sent;
    if (!ctrl)
        return 0;
    sent = CTRL_SENTINEL(ctrl);
    for (node = CTRL_HEAD(ctrl); node && node != sent; node = NODE_NEXT(node)) {
        void *view = NODE_VIEW(node);
        int k = view && *(const unsigned *)view == 0x40184590 ? view_kind(view) : -1;
        if (k == FLTR_KIND || k == FLTR2_KIND) {
            if (kind)
                *kind = k;
            return view;
        }
    }
    return 0;
}

/* The comb controls' value (0..127) from the active track's spare slots. */
static int comb_val(int slot)
{
    unsigned char *kit = UI_KIT;
    int t = ACTIVE_TRACK;
    if (!kit || t < 0 || t > 7)
        return 0;
    return clampi((unsigned)FSLOT(kit, t, slot) >> 8, 0, 127);
}

static void dial_px(void *bmp, int x, int y)
{
    FILLRECT(bmp, x, y, x, y, 1);
}

/* A stock-style round dial (like SRR's): a circle with a needle, in the empty
 * cell the commandeered descriptors leave on the second FLTR page. The value
 * 0..127 sweeps the needle from lower-left to lower-right through straight up. */
#define DIAL_R 8
static void draw_dial(void *bmp, int cx, int cy, int v)
{
    int x = DIAL_R, y = 0, e = 0;
    while (x >= y) {
        dial_px(bmp, cx + x, cy + y); dial_px(bmp, cx + y, cy + x);
        dial_px(bmp, cx - y, cy + x); dial_px(bmp, cx - x, cy + y);
        dial_px(bmp, cx - x, cy - y); dial_px(bmp, cx - y, cy - x);
        dial_px(bmp, cx + y, cy - x); dial_px(bmp, cx + x, cy - y);
        y++;
        if (e <= 0)
            e += 2 * y + 1;
        if (e > 0) {
            x--;
            e -= 2 * x + 1;
        }
    }
    {
        int idx = (v - 64) * 200 / 127;
        int dx = (COS15[(idx - 64) & 255] * DIAL_R) >> 15;
        int dy = (COS15[idx & 255] * DIAL_R) >> 15;
        int k;
        for (k = 1; k <= DIAL_R; k++)
            dial_px(bmp, cx + dx * k / DIAL_R, cy + dy * k / DIAL_R);
    }
}

static const unsigned char ot_slots[2][8] = {
    {OT_ATK_SLOT, OT_DEC_SLOT, OT_DEPTH_SLOT, OT_DIST_SLOT, OT_BASE_SLOT, OT_WIDTH_SLOT, 0, OT_Q_SLOT},
    {OT_HP_SLOT, OT_LP_SLOT, OT_Q_TARGET_SLOT, 0, OT_ENV_TARGET_SLOT, OT_HOLD_SLOT, 0, 0},
};

static void ot_store(volatile unsigned short *sound, int track, unsigned slot, unsigned word)
{
    sound[slot] = (unsigned short)word;
    ((void (*)(int,int,int))0x400771e8)(word, track, slot);
}

/* Filter words are shared with stock. Keep a separate live copy of each
 * mode's settings while the kit is being edited. A loaded OT Sound only
 * contains the OT words, so its first stock selection uses stock defaults. */
enum { FILTER_WORDS = 0x23 - OT_BASE_SLOT + 1 };
static struct {
    unsigned short stock[FILTER_WORDS], ot[FILTER_WORDS];
    unsigned char stock_valid, ot_valid;
} filter_banks[8];
static const unsigned char *filter_bank_kit;

static void ot_bank_select(const unsigned char *kit)
{
    if (filter_bank_kit == kit)
        return;
    filter_bank_kit = kit;
    for (int i = 0; i < 8; ++i) {
        filter_banks[i].stock_valid = 0;
        filter_banks[i].ot_valid = 0;
    }
}

static void ot_switch(volatile unsigned short *sound, int track, int entering)
{
    static const unsigned short stock_defaults[FILTER_WORDS] = {
        127 << 8, 0, 64 << 8, 0, 64 << 8, 0, 64 << 8, 0, 127 << 8, 0
    };
    static const unsigned short open_ot[FILTER_WORDS] = {
        2, (127 << 8) | 1, 64 << 8, 0, 64 << 8, 0, 0, 0, 0, 3 << 8
    };
    unsigned short *save = entering ? filter_banks[track].stock : filter_banks[track].ot;
    const unsigned short *load = entering ? filter_banks[track].ot : filter_banks[track].stock;
    int loaded = entering ? filter_banks[track].ot_valid : filter_banks[track].stock_valid;
    for (unsigned i = 0; i < FILTER_WORDS; ++i)
        save[i] = sound[OT_BASE_SLOT + i];
    if (!loaded)
        load = entering ? open_ot : stock_defaults;
    for (unsigned i = 0; i < FILTER_WORDS; ++i) {
        unsigned word = load[i];
        if (entering && !loaded && (i == OT_ATK_SLOT - OT_BASE_SLOT || i == OT_DEC_SLOT - OT_BASE_SLOT))
            word = save[i];
        ot_store(sound, track, OT_BASE_SLOT + i, word);
    }
    if (entering)
        filter_banks[track].stock_valid = 1;
    else
        filter_banks[track].ot_valid = 1;
}

int df_ot_encoder(void *brain, void *event)
{
    typedef void (*native_encoder_t)(void *, void *);
    const native_encoder_t native_encoder = (native_encoder_t)0x40008550;
    int kind, track = ACTIVE_TRACK;
    void *ctrl = ui_controller;
    unsigned char *kit = UI_KIT;
    if (!kit || track < 0 || track >= 8 || !page_view(ctrl, &kind))
        return 0;

    unsigned encoder = *(const unsigned *)((const char *)event + 12) - 1;
    int delta = *(const int *)((const char *)event + 16);
    if (encoder >= 8 || !delta)
        return 0;

    volatile unsigned short *sound = (volatile unsigned short *)(kit + 0x34 + track * 0xa2);
    int page = kind == FLTR2_KIND;
    int type = sound[FS_TYPE] >> 8;
    ot_bank_select(kit);
    if (!page && encoder == 6) {
        native_encoder(brain, event);
        int entering = sound[FS_TYPE] >> 8 == DF_OT_TYPE;
        if (entering != (type == DF_OT_TYPE))
            ot_switch(sound, track, entering);
        ot_edit.kit = 0;
        return 1;
    }
    if (type != DF_OT_TYPE)
        return 0;

    unsigned slot = ot_slots[page][encoder];
    if (!slot) {
        ot_edit.kit = 0;
        return 0;
    }
    if (kit != ot_edit.kit || track != ot_edit.track || kind != ot_edit.kind ||
        (int)encoder != ot_edit.encoder || ui_ticks - ot_edit.updated >= 24) {
        ot_edit.fraction = 0;
    }
    ot_edit.kit = kit;
    ot_edit.track = track;
    ot_edit.kind = kind;
    ot_edit.encoder = (int)encoder;
    ot_edit.updated = ui_ticks;

    if (!page) {
        /* Preserve stock acceleration, fine adjustment and the UI edit state.
         * BASE/WIDTH also carry the setup flags in their fractional bytes. */
        int donor = slot == OT_BASE_SLOT || slot == OT_WIDTH_SLOT;
        unsigned flags = sound[slot] & 255;
        if (donor)
            sound[slot] = (unsigned short)((sound[slot] & 0xff00) | ot_edit.fraction);
        native_encoder(brain, event);
        if (donor) {
            ot_edit.fraction = sound[slot] & 255;
            sound[slot] = (unsigned short)((sound[slot] & 0xff00) | flags);
        }
    } else {
        /* Require 3 detents (12 counts) on Q TGT so it isn't touchy. */
        if (slot == OT_Q_TARGET_SLOT) {
            static int q_acc;
            q_acc += delta;
            if (q_acc >= 12 || q_acc <= -12) {
                int cur = (sound[slot] >> 8) & 3;
                int next = clampi(cur + (q_acc > 0 ? 1 : -1), 0, 3);
                q_acc = 0;
                if (next != cur)
                    ot_store(sound, track, slot, (unsigned short)(next << 8));
            }
        } else {
            native_encoder(brain, event);
            if (slot == OT_ENV_TARGET_SLOT || slot == OT_HOLD_SLOT) {
                unsigned donor = slot == OT_ENV_TARGET_SLOT ? OT_BASE_SLOT : OT_WIDTH_SLOT;
                sound[donor] = (unsigned short)((sound[donor] & 0xff00) | (1 + !!(sound[slot] >> 8)));
            }
        }
    }
    *((unsigned char *)ctrl + 0x20) = 1;
    return 1;
}

static void ot_centered_text(void *bmp, int x, int y, const char *format, int number, const char *label)
{
    typedef void (*text_t)(void *, const void *, int, int, int, const char *, ...);
    const text_t text = (text_t)0x400c27e8;
    const void *stock_font = (const void *)0x4208dc70;
    if (label)
        text(bmp, stock_font, x, y, 2, "%s", label);
    else
        text(bmp, stock_font, x, y, 2, format, number);
}

static const char *ot_choice(unsigned slot, int value)
{
    static const char *const targets[] = {"OFF", "HP", "LP", "BOTH"};
    switch (slot) {
    case OT_ENV_TARGET_SLOT: return value ? "WDTH" : "BASE";
    case OT_HOLD_SLOT: return value ? "ON" : "OFF";
    case OT_Q_TARGET_SLOT: return targets[value & 3];
    case OT_HP_SLOT:
    case OT_LP_SLOT: return value ? "24" : "12";
    default: return 0;
    }
}

/* Match the native SRR route selector's stacked, centred value treatment. */
static void ot_setup_choice(void *bmp, int x, int y, unsigned slot)
{
    const char *label = ot_choice(slot, comb_val(slot));
    const char *name;
    switch (slot) {
    case OT_HP_SLOT: name = "HP"; break;
    case OT_LP_SLOT: name = "LP"; break;
    case OT_Q_TARGET_SLOT: name = "Q TGT"; break;
    case OT_ENV_TARGET_SLOT: name = "ENV"; break;
    default: name = "HOLD"; break;
    }
    FILLRECT(bmp, x - 11, y - 7, x + 11, y - 1, 0);
    ot_centered_text(bmp, x, y - 7, 0, 0, name);
    FILLRECT(bmp, x - 10, y, x + 10, y + 16, 0);
    if (slot == OT_HP_SLOT || slot == OT_LP_SLOT) {
        ot_centered_text(bmp, x, y + 9, 0, 0, label);
        ot_centered_text(bmp, x, y + 2, 0, 0, "dB");
    } else if (slot == OT_HOLD_SLOT) {
        /* Stock Digitakt LFO.T toggle switch glyph (KNOB_GFX at 0x4000f2bc). */
        void (*draw_knob)(void *, int, int, int, int, void *, int, int) =
            (void (*)(void *, int, int, int, int, void *, int, int))0x4000f2bc;
        int on = comb_val(slot) != 0;
        draw_knob(0, 24, on << 8, 0, 0, bmp, x - 10, y);
    } else {
        ot_centered_text(bmp, x, y + 6, 0, 0, label);
    }
}

/* core's ev_draw handler: the frame (stock curve included) is already drawn, so
 * paint ours over it when the FLTR page is up and the active track uses a mode.
 * (bmp, ctrl): ctrl is the view controller drawAll walks. */
void digifilter_draw(void *bmp, void *ctrl)
{
    static int curve_mode = -1, curve_fi = -1, curve_qi = -1;
    int kind = -1, mode, fi, qi, x;
    if (!bmp || !page_view(ctrl, &kind))
        return;
    if (active_type() == DF_OT_TYPE) {
        if (kind == FLTR_KIND)
            type_glyph(bmp, DF_OT_TYPE);
        else {
            ot_setup_choice(bmp, 33, 34, OT_HP_SLOT);
            ot_setup_choice(bmp, 59, 34, OT_LP_SLOT);
            ot_setup_choice(bmp, 85, 34, OT_Q_TARGET_SLOT);
            ot_setup_choice(bmp, 33, 7, OT_ENV_TARGET_SLOT);
            ot_setup_choice(bmp, 59, 7, OT_HOLD_SLOT);
        }
        return;
    }
    if (!read_track(&mode, &fi, &qi))
        return;
    if (kind == FLTR2_KIND) {
        /* The commandeered descriptors draw the HARM/DAMP labels but no value
         * widget (their slot is past the model's range), so paint a stock round
         * dial in each of the two free cells. */
        if (mode == FM_COMB || mode == FM_TRASH) {
            draw_dial(bmp, 85, 41, comb_val(FS_HARM));
            draw_dial(bmp, 85, 15, comb_val(FS_DAMP));
        }
        return;
    }
    /* Page 1: the stock page drew its response for this (to it, unknown) TYPE,
     * so clear the graph interior before painting ours. */
    FILLRECT(bmp, GX0 + 1, GY0 + 1, GX1 - 1, GY1 - 1, 0);
    if (mode != curve_mode || fi != curve_fi || qi != curve_qi) {
        build_curve(mode, fi, qi);
        curve_mode = mode;
        curve_fi = fi;
        curve_qi = qi;
    }
    {
        int prev = -1;
        for (x = GX0 + 1; x < GX1; x++) {
            int s = col2step(x);
            int y = curve_y(s, curve[s]);
            if (prev < 0)
                prev = y;
            FILLRECT(bmp, x, prev < y ? prev : y, x, prev < y ? y : prev, 1);
            prev = y;
        }
    }
    type_glyph(bmp, mode);
}
