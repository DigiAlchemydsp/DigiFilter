# Reverse-engineering notes (per-track `digifilter`)

> **Version 1.2 targets Digitakt mk1 OS 1.54 only.** The sections below are the
> original 1.53 RE notes, kept for history; §14 lists the moved 1.54 addresses.

**Device: Digitakt mk1, OS 1.53 (historical).** Image = stock main OS at `0x40000400`,
len 2475584, sha256 `4b47a950…c5df` (`.syx` sha256 `9bdd44bb…`).

Marks: **[S]** static (image bytes), **[L]** verified live in digiemu.

Method: `tools/disas.py` (`m68k-elf-objdump -m m68k:cfv4e`) for real
disassembly; headless digiemu runs (`tests/digiemu_*.py`) for live confirmation.

---

## 1. The filter parameter slot map — SOLVED [S][L]

Descriptors at `0x401a9d9c`, 0x34 B each: `w0`=group, `w1`=slot, `w3`=range
`(max<<8)`, `w4`=step`<<8`, `w6`=`(CC<<16)|0xffff`, `w10`/`w11`/`w12` = long
name / group / short name. Filter group = 6.

| param | descriptor | slot | CC |
|---|---|---|---|
| Filter Type | `0x401aa450` | **0x19** | 76 |
| Frequency | `0x401aa3b4` | **0x1a** | 74 |
| Resonance | `0x401aa41c` | **0x1b** | 75 |
| Env. Depth | `0x401aa554` | 0x1c | |
| Attack…Release | `0x401aa484..520` | 0x1d–0x20 | |
| Base | `0x401aa5bc` | 0x21 | 84 |
| Width | `0x401aa5f0` | 0x22 | 85 |
| Env. Delay | `0x401aa588` | 0x23 | |
| Sample-rate redux | `0x401aa624` | 0x24 | |

Sound block = `kit + 0x20 + t*0xa2`, slot `s` word at `+0x14 + 2s`.
**TYPE range field `0x401aa45c = 0x00000700`** (max 7), step `0x401aa460`.

## 2. TYPE names — SOLVED [S][L]

Formatter **`0x40065336`**: `value = arg2>>8`; 0..2 via table `0x4018d214`
(`"OFF","LP","HP"`), else `"EQ:%d"` (`0x401c6a8a`) with `value-2`. The
formatter's address (`0x40065336`) is loaded by an immediate at **`0x401539b2`**
= the rename site.
Stock UI list: `OFF / LP / HP / EQ:1 … EQ:5` = 0..7.

## 3. Runtime settings and smoothing [S]

- Engine load `0x40077282(ptr,voice)`: `0x800014f0+4*(305+v)=ptr`;
  `memcpy(0x80001502+106v, ptr+0x14, 0x6a)`; tail-jumps `0x400749cc` which
  re-copies the 53 words as `word<<16` to `0x80002b50+212v`. 8-voice wrapper
  `0x400772e6`.
- `0x4007725a(ptr,v)`: `0x800018bc+v = byte ptr[0x7e]` (machine byte).
- Smoothing `0x40074b9e` returns `d0 = 0x80002760`; per-block smoothed record at
  **`0x80002760 + 106v`**. **TYPE byte at `0x80002760 + t*0x6a + 0x44`** [L].

## 4. The render and the filter calls

Render ISR `FUN_40077420` (vector 191). Per block:

- **Multimode `0x400757fe`** at `0x40077fa6`, args
  `(0x80002760, 0x4199e466, d5, d7, 0x80001f18)` [S][L]. `0x80001f18+2v` =
  per-voice frequency (index<<8, 0..0x7f00) [L]; `0x4199e466` = class array
  from the machine byte. Inner loop v=0..7, state stride 0x5e, arg1 stride
  0x6a, ends `0x40076234`; writes output `0x4ba8f280` and DMA descs
  `0x80001200`/`0x80001204`.
- **Per-voice filter `0x40072844`** called at `0x400780c4` — see §6.

## 5. `0x400797d8` is preset (de)serialisation, NOT the live sanitizer [S]

Old note called `0x40079a60` a live sanitizer; it is inside `0x400797d8` (only
caller `0x4007f07a`, blob magic `0xbeefbace`, format 8). It expands a saved
sound blob into a runtime struct with per-field clamps (e.g. `a2@0x30 ←
a3@0x10`, rejected if `> 11` at `0x4007990e`). Relevant to persistence (§8).

## 6. THE INTEGRATION POINT — per-voice filter call [S][L]

The render's voice loop sets up four arguments and calls the stock per-voice
filter through register `a3`:

- `0x400780a4` loads the stock filter target `0x40072844` into `a3`
  (digihealth rewrites this).
- `0x400780ba` computes the buffer pointer `0x80001a18 + v*0x80` — this is our
  `jsr` site.
- `0x400780c4` is the call itself; the pushed arguments are (voice index first)
  the voice index, the params record `0x800027a4 + v*0x6a`, the buffer
  `0x80001a18 + v*0x80`, and the active-mask bit. After the call the voice index
  advances by 106.

Function `0x40072844(params, buffer, active, voice)`:

| arg | value | meaning |
|---|---|---|
| params | `0x800027a4 + v*0x6a` | per-voice record; **byte 0 = TYPE** [L] |
| buffer | `0x80001a18 + v*0x80` | this voice's audio, **32 × int32**, in place |
| active | 0/1 | mask bit; the stock function ignores it |
| voice | 0..7 | voice == track for the checked tracks |

**Hook (1.0h).** digihealth 1.0 rewrites the target-load at `0x400780a4` (its
profiling wrapper), so we must not touch it. We instead hook the free
instruction just before the call, **`0x400780ba`** (the `jsr` site; that
instruction computes the buffer pointer; outside the FAST-AUDIO copied block) to
`digifilter_dispatch`
(filter_glue.s). It does the displaced `add`, then per voice points `a3` at
`digifilter_filt` for `params[0]` in 8..11 and restores the original `a3` (the
digihealth wrapper, or the stock function) otherwise. `digifilter_filt`
(filter.c) runs our DSP for our types and tail-calls `0x40072844` for stock
types, so a profiling wrapper keeps seeing stock voices.

**Mode set:** **BP, BP2 (wider BP), COMB, TRASH** (TYPE 8..11). Notch/all-pass/
peak were dropped (the stock types already cover them); PHASER was dropped
(unstable/laggy) and replaced by TRASH, a second comb at half the delay.

**Controls [L]:** the params record (`params = 0x800027a4 + v*0x6a`) holds, per
word, `+0` TYPE, `+2` FREQ (index<<8), `+4` RESO, `+6` ENV DEPTH (bias 0x4000);
slot `s` at `params + 2s - 0x32`. FLTR encoders, wire code = channel+1:
A(1) ATK 0x1d, B(2) DEC 0x1e, C(3) SUS 0x1f, D(4) REL 0x20, E(5) FREQ 0x1a,
F(6) RESO 0x1b, G(7) TYPE 0x19, H(8) ENV DEPTH 0x1c. RESO also mirrors engine
settings slot 0x1b (`0x80001502 + 106v + 0x36`).

**Filter envelope [L]:** FREQ at `params@2` is the *base*; the envelope is added
by the stock filter (and now by ours), see §10.

**Smoothing:** SVF coefficients are computed at the block's two ends and ramped
across four 8-frame sub-blocks; COMB/TRASH use a fractional, per-sample-smoothed
delay + feedback, saturated, with the delay tapered to 3..255.

**Validated [L]:** BP 1.6%, BP2 2.2%, COMB 0.0% (`comb_gain`), TRASH matches a
div-2 comb; the real UI path engages; cutoff tracks encoder E (0.0% each step);
a stock TYPE is **byte-identical** to the stock firmware; modulation is smooth
(max sample-to-sample jump BP 0.076 A, COMB 0.45 A, TRASH 0.39 A on a 1-step/
block cutoff sweep); extremes (fi 0/127) stable.

**Cost [L]:** instructions per voice per render block — stock TYPE 1 ~2400,
BP/BP2 ~1200 static / ~2400 swept (1.1a: cached coefficients), COMB/TRASH
~1730, OB4/OB2 ~3000. See §13.

## 7. The stock TYPE clamp (why the UI range alone is not enough) [L]

The raw TYPE byte is read each block at PC `0x40072fc8` (from `params+0x44`)
and clamped to the range 0..7 — the "max 7" constant lives at `0x40072fd0`.

The clamped value is stored to `0x8000f1e4 + v*4` with flag `0x8000f1dc + v`.
So the widened UI range is silently clamped to 7 in the stock DSP. **Do not ship
`0x40072fd0` (`72 07` → `72 0b`) alone** — types 8..11 would then reach the
stock coefficient stage out of range. It is only needed if we route new types
through the stock EQ path (not the chosen §6 design).

## 8. Persistence — PASS (static) [S]

The sound serializer/deserializer tables `0x401ac1d4` / `0x401ac28c` are each a
**permutation of all 46 savable slots 0..45** (checked in the image), and the
deserializer `0x4007a236` copies them word-for-word (`movew` from the blob). So
slot 0x19 (TYPE) round-trips verbatim; there is no clamp in the load path. The
only clamps touching TYPE are elsewhere and do not affect the stored value:

- `0x40072fd0` (the `max 7` constant) clamps the value only for the **stock
  DSP's** mode selection, and it writes a *separate* array (`0x8000f1e4+v*4`),
  not the kit; our hook reads the unclamped `params[0]`.
- the preset deserializer `0x400797d8` clamps one field at **11** (`0x4007990e`)
  — ≥ our maximum.

So TYPE 8..11 should survive save/reload. **Empirical confirmation pending:**
the save flow is the **PATTERN MENU (key 17) → "SAVE PATTERN TO PROJECT?"**
(string `0x401c4418`, handler around `0x4014d2cc`), followed by a YES confirm;
`tests/digiemu_filter_persist.py` drives a set/read pair around
`emu.portable --rebuild` but the menu sequence is not yet automated (a wrong
press can hit `CLEAR SEQUENCE`).

## 9. Open items

- **FREQ/RES response curve**: SOLVED (§10.4) — the FLTR page drawView is hooked
  and paints the BP/BP2/COMB/TRASH curves. Cosmetic only; audio is unaffected.
- **BP (TYPE 8) clipped at some frequencies**: FIXED (1.0k). The SVF
  (`filter_dsp.s`) now saturates its output to ±2^27 (like the comb), so a hot
  high-Q peak clips cleanly instead of wrapping the 32-bit sample. A soft-clip
  would be gentler but the hard clip is what the comb uses.
- **Empirical save/reload** of TYPE 8..11: the PATTERN MENU (key 17) →
  "SAVE PATTERN TO PROJECT?" (`0x401c4418`) + YES, then `emu.portable
  --rebuild`; static analysis says it round-trips (§8).
- Budget/coexistence with `digieq` etc. (our site is `0x400780ba`; Digi EQ owns
  `0x400721e6`).

## 10. Session 2: the filter envelope, the second page, cost, and the UI

Marked **[L]** where verified live in digiemu.

### 10.1 The filter envelope [L]

`0x40072844` builds the *modulated* cutoff as

```
cutoff(24.8) = (FREQ_word << 16) + envmod          ; clamped 0..0x7f000000
envmod       = ((-env_level) * ((ENV_word-0x4000) << 17)) >> 31   ; arithmetic
env_level    = *(int32*)(0x4199df58 + voice*12)
```

- `ENV_word` is `params@6`, biased 0x4000 (FLTR encoder H / slot 0x1c).
- `env_level` is the per-voice filter-envelope output. The envelope stage
  `0x40073304` (called each block from the render at `0x40078096`) walks 8
  voices: state at `0x4199df54 + v*12`, output at `0x4199df58 + v*12`. The stock
  filter reads it through the accessor `0x40073412(v)` (returns `*(v*12 +
  0x4199df58)`), and stores the raw `envmod` at `0x4399dad4 + v*4`.
- Fitted exactly (0 error) over live note data; `-env` is taken unsigned so
  `env = 0x80000000` (envelope start) gives `envmod = depth`.
- **Implemented** in `cutoff_index()` (filter.c). `fi = clamp((FREQ_word +
  (envmod>>16)) >> 8, 0, 127)`. Validated by `tests/digiemu_filter_env_mod.py`
  (BP, BP2, COMB; depth up/down and depth 0 control).

### 10.2 The second FLTR page: comb controls [L]

> **Superseded by §12 (1.0k):** this was the 1.0i design that reused the stock
> Base/Width/Env Delay/SRR slots. 1.0k keeps those stock controls and puts the
> comb's own Harmonics/Damping on the free C/G encoders, with the feedback on
> the RESO/GAIN knob.

The render params record carries every slot; slot `s` is at `params + 2s -
0x32`. Turning the second page's knobs moves these words (Base 0x21 at `+0x10`,
Env Delay 0x23 at `+0x14`, ...). The stock filter uses them as Base / Width /
Env Delay / SRR, but for COMB/TRASH it does not run, so we reuse them:
Base = delay offset (`>>8` samples), Width = harmonics divider 1..4 (Width max
= 1), Env Delay = damping (one-pole on the feedback), SRR = feedback trim. The
stock defaults leave the comb unchanged. Validated by
`tests/digiemu_filter_comb2.py` (delay/harmonics vs `comb_gain`).

### 10.3 Cost [L]

Measured with a per-voice instruction counter around the dispatch
(`0x400780ba` → `0x400780c6`), per voice per block:

| TYPE | before | after |
|---|---|---|
| 1 (stock) | 2397 | 2397 |
| 8/9 BP/BP2 | 4200/— | 2811/2825 |
| 10/11 COMB/TRASH | 5604 | 1744 |

The wins: `mulsh` is `always_inline`; the comb's per-sample interpolation and
feedback each became a single 32×32 multiply (`(fp*diff)>>16 ==
((fp>>1)*((diff)>>13))>>2`; `(g*val)>>27 == ((g>>12)*(val>>11))>>4`); and
`svf_run` computes the coefficients at the block ends and ramps between them
(2 `mode_coef`/div55 instead of 4).

### 10.4 The response-curve UI (SOLVED) [S][L]

The FLTR page is a track-parameter page (SRC/FLTR/AMP/LFO share one view class).
The page-kind list is the view's `+124` vector with the index at `+144`; the
kind -> layout table is `0x400657b2` (20 x 44 bytes at RAM `0x4197cf88`, whose
`+8..` are the 8 knob descriptor ids). The FLTR page's layout is
`{ATK,DEC,SUS,REL,FREQ,RESO,TYPE,ENV}` = ids `{34,35,36,37,30,32,33,38}`
(descriptor ids, from the ROM table at `0x401a9d9c`), i.e. **kind 6** —
confirmed by reading the layout table out of a `gui.snap`.

The track-parameter view class vtable is **`0x40184290`**; its drawView (slot 4,
`+0x10`) is the data word at **`0x401842a0`** = **`0x400379ca`**. That drawView
dispatches on the page kind: kind 6 (FLTR) -> `0x4003774a`, kind 7 (AMP) ->
`0x40037564`, else the generic page body `0x40031802`. Inside the FLTR body the
FREQ/RES curve is drawn by `0x4003197e` (single call site `0x400378ae`).

**Implementation (mod `digifilter`):** the curve is now painted from core's
`ev_draw` event (see §11): `digifilter` subscribes `digifilter_draw` (order 40),
which walks the view controller's view list (the one drawAll iterates, sentinel
at ctrl+0x14, first node at ctrl+0x1c, view at node+8), takes the view whose kind
is 6, and reads the active track's TYPE/FREQ/RESO from the pattern's kit (the
TYPE slot word is `type<<8`). It then clears the stock graph interior (x 20..71)
and paints (see below), and clears the small TYPE box (x 78..92, same rows) and
draws a fixed mini version of the mode there. The stock page is left untouched
for stock types.

Curve rendering (the display depth scales with FREQ/RESO directly, so a knob
sweeps the whole range and clamps only at the extremes):

- **BP/BP2** — the SVF band-pass magnitude at FREQ/RESO in half-dB (the DSP's own
  `g`/`k` tables), with `k` scaled down (`*3/4` narrow, `*1/2` wide) so the bell
  is narrower than the DSP's as-drawn Q, and smoothed by three in-place
  `[1,2,1]/4` passes. The peak height comes from Q (deeper with RESO).
- **COMB** — the feedback comb magnitude `|1 / (1 - g·e^{-jwD})|` (a 256-entry
  Q15 cosine table + `log2`), so the teeth sharpen with RESO. The x-axis is
  logarithmic, so a literal harmonic comb crams every tooth into the top octave;
  the teeth are laid out **evenly across the display**, their spacing from FREQ
  with **no dead zone** (the step is capped so they stay a pixel apart).
- **TRASH** — the same, denser (its own series) with a lower feedback.

Every curve is **tapered towards the floor at both box edges**, so it never ends
in a vertical "brickwall".

Earlier the curve finder (`digiemu_filter_curve_find.py`) ruled out writing the
DSP's coefficient RAM; the resolution is the event handler here, not the RAM.
Validated live by `tests/digiemu_filter_curve.py` (the graph pixels change for the
new modes, and BP and COMB draw different shapes).

**Caveat — the drawView vtable slot is shared with the `ev_draw` event (see
§11).** Patching the `0x401842a0` slot with `op:ptr` worked in single-mod builds
but was lost in multi-mod builds: it is the drawView slot of the shared
track-parameter page view class and core's `ev_draw` dispatcher owns it whenever
any mod subscribes to that event. Subscribing to `ev_draw` (done in 1.0i) instead
of patching the slot composes with the event chain.

---

## 11. Multi-mod build: the FLTR curve slot is overwritten by the `ev_draw` event [S]

**Finding (04/10).** The user flashed `ULTITAKT-2.XX.syx` (a 9-mod combined
build) and the FLTR curve was still stock, even though the syx *does* contain our
`digifilter` 1.0i (sha256 `17b7bc76…`, same as `out/digifilter-1.0i.elemod`).

The main OS image in that `.syx` (section id 3, decoded length 2526532, base
`0x40000400`) has:

| address | meaning | bytes found | expected (ours) |
|---|---|---|---|
| `0x401aa45c` | TYPE range | `00000b00` | `00000b00` ✓ |
| `0x401539b2` | TYPE name fmt ptr | `47be2cc0` | `47be2cc0` ✓ (digifilter_typefmt) |
| `0x400780ba` | per-voice filter call | `4eb947be2d18` | ✓ (digifilter_dispatch) |
| `0x401842a0` | **FLTR drawView ptr** | **`47be3892`** | `47be168a` ✗ |

- `digifilter_fltrdraw` in that linked build = `0x47be168a` (from the build's
  `.map.json`), but the slot holds `0x47be3892`.
- `0x47be3892` falls **inside `digimatrix_draw`** (`0x47be3620` … `0x47be39ac`),
  i.e. the slot was overwritten with a `digimatrix` function, not ours.

Why: `0x401842a0` is the drawView slot of the shared track-parameter page view
class. Core's **event system** installs its `ev_draw` dispatcher trampoline into
this slot whenever a mod subscribes to `ev_draw`. In `ULTITAKT`, `digimatrix`
(and one more mod) subscribe to `ev_draw` — the sidecar `.json` shows
`link.tables.ev_draw`: `at 0x47bea3bc`, **`entries: 2`** — so core's trampoline
owns the slot, and our raw `op:ptr` patch of the same address is lost. Single-mod
and 2-mod test builds don't trigger it, which is why `tests/digiemu_filter_curve.py`
passes but the device shows the stock curve.

**Fix (implemented, 1.0i):** stop patching `0x401842a0` with `op:ptr`. Instead
`digifilter` subscribes to `ev_draw` (`digifilter_draw`, order 40, like
`digimatrix_draw`) and paints the curve from that handler: it walks the view
controller's view list to the view whose page kind is 6, and draws when the
active TYPE is 8..11. The `0x401842a0` site is gone (3 sites now). This composes
with the event chain instead of fighting it; `elekloader.lint` reports the
combined `core + digifilter + digimatrix` set still links with no overlap, and
the title-page curve test passes on that combined build.

---

## 12. The second FLTR page: extra COMB/TRASH controls beside the stock ones [S][L]

The track-parameter page layouts are a **kind -> 44-byte entry** table in RAM:
`0x400657b2(kind)` returns `0x4197cf88 + kind*44` for `kind <= 19` (else -1).
An entry's `+8..+39` are the **8 encoder descriptor ids** (32-bit each);
descriptor id **0 is the empty dotted box**. The descriptor table is
`0x401a9d9c`, `0x34` bytes each; a descriptor's knob **short-name pointer is at
`+0x30`** (its long name at `+0x28`, group at `+0x2c`).

Read live from the snapshot, the two FLTR pages are

| kind | page | ids A..H |
|---|---|---|
| 6 | FLTR (page 1) | `34,35,36,37,30,32,33,38` (ATK,DEC,SUS,REL,FREQ,RESO,TYPE,ENV) |
| 7 | FLTR (page 2) | `39,0,0,42,40,41,0,43` (EnvDel, —, —, SRR, Base, Width, —, Routing) |

so on page 2 the **B, C, G encoders are unassigned** (id 0). Descriptors
`0..16` are unused `Error` placeholders (group `0xffff`, slot `0xffff`), so they
can be repurposed. The UI main loop's encoder dispatch is the `ev_enc` event
(`f(brain, ev)`, `ev+12` encoder 1-8, `ev+16` delta; stock path `0x40008550`).

**Feedback = the RESO/GAIN knob.** Slot `0x1b` is both the filter `Gain` and
`Resonance` descriptor (ids 31/32); on the FLTR page its label reads `GAIN`. For
COMB/TRASH that knob is the comb **feedback**, 0..127 (`RESO_word >> 8`, engine
slot `0x80001502+106v+0x36`), i.e. it combines the stock resonance/gain control
and the comb feedback, and it drives the response-curve teeth up. The feedback
maps 0..127 to **0 .. 31/32** (`gt = fb * ((ONE27/32)*31/127)`), near
self-oscillation for a metallic ringing comb; the per-sample output saturation
keeps it bounded. So there is no separate feedback control on page 2.

**Implementation (1.0k).** Rather than catch encoder events and paint text, the
mod lets the stock input/display path do the work (`filter_ui.c:page2_setup`,
called every `ev_tick`). When the active track's TYPE is COMB/TRASH it
**commandeers two `Error` descriptors** (`14/15`) into real filter descriptors —
group 6, a spare sound slot, range `0x7f00`, step `0x0100`, and the mod's
`HARM`/`DAMP` short names — and puts them in the free C/G slots of the kind-7
layout:

```
stock = [39, 0,  0, 42, 40, 41, 0,  43]
comb  = [39, 0, 14, 42, 40, 41, 15, 43]   (14->slot 0x2f, 15->0x30)
         A   B   C   D   E   F   G   H
```

The stock Base/Width/Env Delay/SRR/Routing knobs (ids 39/40/41/42/43) are left
exactly as they are, so both sets coexist; B stays an empty box. Any other TYPE
restores the stock layout and the original `Error` descriptor bytes.

The new values land in **spare sound slots 0x2f/0x30**, which the engine copies
with the other 53 words, so the DSP reads them from the render record (slot s at
`params + 2s - 0x32`, so 0x2f at `+0x2c`). The **sound serializer**, however, is
a permutation of the 46 savable slots **0..45** (`§8`), so those spare slots are
not part of a saved sound. For kit persistence the values (0..127, stored as
`value+1` so 0 means empty) are **mirrored into the low byte of Base/Width** —
which are savable and otherwise always 0 — and the spare slots are restored from
those low bytes after a load (`filter.c:df_persist`). The stock high bytes are
never touched.

Validated live by `tests/digiemu_filter_page2.py`: with TYPE=10, A/D/E/F/H move
the stock slots (`0x23/0x24/0x21/0x22/0x25`), B moves nothing and C/G move the
new slots (`0x2f/0x30`); the layout reads `[39,0,14,42,40,41,15,43]`;
descriptors 14/15 read group 6 on the new slots with names in the mod; switching
back to a stock TYPE restores `[39,0,0,42,40,41,0,43]` and the `Error`
descriptors.

**The value widget (1.0k).** A commandeered descriptor draws its *label* (the
short name) but **no value box**: the page's parameter model rejects a slot past
`0x2d` (all 46 sound slots are used), so the cell stays empty. The page-2 knob
cells sit on a 26 px grid at x `33/59/85/111`, the top row centred at y 47 and
the bottom row at y 21 (measured off the frame; the SRR dial is the col-4
reference). `digifilter_draw` therefore paints its own round dial — a midpoint
circle of radius 8 plus a needle whose angle is `(v-64)*200/127` through the
`COS15` table — into the two empty C/G cells (centres x 85, top row y 41, bottom
row y 15), matching SRR's look. This is drawn in `ev_draw`, so it needs no font
and the stock labels are untouched.

---

## 13. Optimization pass (1.1a)

The per-voice DSP is dominated by two costs: the SVF sample loop and the SVF
coefficient build (`mode_coef`, whose `div55` is a 32-step software division).
Both were attacked; the extra modes' output is **bit-for-bit identical** to 1.1
(checked by running the whole `digifilter_filt` path, baseline vs optimized,
over a sequence of blocks that steps FREQ/RESO and switches modes, and comparing
the 32-frame buffers and the filter state).

**Coefficient cache + fused block call** (`filter.c:svf_run`). The coefficients
were recomputed twice per block per voice (start and end indices) and fed to
four 8-frame `digifilter_svf` calls, each with its own register save/restore and
EMAC save/restore. The last block's set is now cached (`svf_c[v]`); when the
cutoff/resonance indices are unchanged (static knobs) the block runs **one**
`digifilter_svf` call for all 32 frames with **no** `mode_coef`; when they move,
one new set is built and ramped across the four sub-blocks (the linear ramp is
unchanged, so the result is identical). `mode_coef` also writes `c1 = k`
directly — `mulsh(k, ONE27, 27) == k` exactly for `k >= 0`.

**Dual-accumulator sample loop** (`filter_dsp.s`). The two multiplies that make
`v1` and the two that make `v2` are independent; they now accumulate in `ACC0`
and `ACC1` and interleave, so the `movclr.l` reads do not stall behind a serial
pair (the eMAC method of DSPLIBUM §2.2.1.6). This is a pipeline/cycle effect, not
an instruction-count one.

**Measured cost** (`tests/df_bench.py`, Unicorn, SDK flags — instruction count
per voice per 32-frame block, median; the bench is the regression guard):

| mode | 1.1 | 1.1a static | 1.1a swept |
|---|---|---|---|
| BP (8) | 3113 | **1229** | **2424** |
| BP2 (9) | 3125 | **1229** | **2429** |
| COMB (10) | 1726 | 1727 | 1727 |
| TRASH (11) | 1726 | 1727 | 1727 |

So BP/BP2 with static knobs are now **cheaper than the stock filter** (~2400),
and while the cutoff is swept (envelope/LFO) they cost ~22 % less than 1.1. The
comb and OB-1 paths are untouched.

**Not done (considered):** `div55` cannot be replaced by one hardware divide —
the MCF54418's `DIVU.L` takes a 32-bit dividend (the 68020-style 64-bit
`Dr:Dq` form is not a ColdFire instruction; the assembler rejects it). It now
runs only when the cutoff index changes, so it is off the static path entirely;
a reciprocal table or a Newton–Raphson reciprocal were left as unnecessary for
the one-per-moving-block frequency.

---

## 14. OS 1.54 [S]

The mod targets **Digitakt mk1 OS 1.54** (main sha256 `5c58bf9e…`,
`.syx` sha256 `f78ba80f…`, main_len 2479680). 1.54 moved the main OS by a few
hundred bytes, so the addresses the mod names moved with it. The 1.53 column
below is the pre-1.2 history; version 1.2 uses the 1.54 addresses directly.

| what | 1.53 | 1.54 |
|---|---|---|
| UI kit | `0x4199dc44` | `0x4199ec44` |
| per-voice env level | `0x4199df58` | `0x4199ef58` |
| active track | `0x4197b6b4` | `0x4197c6b4` |
| page kind→layout table | `0x4197cf88` | `0x4197df88` |
| parameter descriptor table | `0x401a9d9c` | `0x401aa09c` |
| fill-rect | `0x400c19a6` | `0x400c1bce` |
| TYPE range field (site) | `0x401aa45c` | `0x401aa75c` |
| TYPE name ptr (site) | `0x401539b2` | `0x40153bda` |
| per-voice filter call (site) | `0x400780ba` | `0x400780ba` (unmoved) |

Stable across both: the stock per-voice filter `0x40072844`, the formatter
`0x40065336`, and all SRAM operands (`0x80001502` engine, `0x80001f18` freq).
Validated live in digiemu: the audio DSP gives the same peaks as 1.53 (BP 1.3 %,
BP2 0.0 %, COMB 0.1 % vs the model) and the second FLTR page maps all eight
encoders and the restored layout correctly. See HANDOFF-OPTIMIZATION.md §8.

---

## 15. DSP optimization pass 2 (1.1b)

A second pass over the SVF, in the spirit of §13: the extra modes' audio is
**bit-for-bit identical** (checked by running the whole `digifilter_filt` path,
baseline vs new, over 400 blocks that step FREQ/RESO/ENV and switch BP↔BP2 and
comparing every 32-frame buffer). COMB/TRASH and OB4/OB2 are untouched.

**The division is gone** (`filter.c:mode_coef`, `svf_a1_tables.h`). `a1 =
floor(2^55 / ((1 << 24) + mulsh(g, g + k, 30)))` is the SVF's only division, a
32-step restoring loop of ~13 instructions (~450 total). It depends only on
(fi, the effective resonance index `qk`), and BP2 uses `qk >> 1`, so a single
14×128 table covers both modes: `mode_coef` now reads `SVF_A1[ek][fi]` and keeps
the two `mulsh` for a2/a3. The table is generated by `tools/gen_svf_a1.py`, which
compiles the real `mode_coef`/`div55` (`tools/gen_svf_a1.c`, `#define
SVF_A1_GEN`) with the SDK flags and runs it in Unicorn, so the values are exactly
what `div55` produced and the audio is bit-identical. 7 KB of `.run`.

**SVF sample loop** (`filter_dsp.s`), 34 → 29 instructions per sample:
- the `c2*v2` MAC is dropped (c2 is always 0 for the band pass);
- `ic1 = 2*v1 - ic1` / `ic2 = 2*v2 - ic2` double the state in place (v1/v2 are
  dead after the output MACs), 8 → 6 instructions;
- the ±2^27 clamp constants are hoisted out of the loop (registers, not a
  `move.l #imm` + `neg.l` per sample).

**Fused ramp path** (`digifilter_svf4`, `filter.c:svf_run`). While the cutoff
moves, the block ran four 8-frame `digifilter_svf` calls, each with its own
register and EMAC save/restore; `svf_run` now lerps the four sub-block
coefficient sets in C and runs them in **one** `digifilter_svf4` call, reloading
the coefficients between sub-blocks. Same inner loop, so the output is
identical; one prologue/epilogue instead of four.

**Measured cost** (`tests/df_bench.py`; 1.1a → now):

| mode | 1.1a static | now | 1.1a swept | now |
|---|---|---|---|---|
| BP (8) | 1229 | **1072** | 2424 | **1635** |
| BP2 (9) | 1229 | **1072** | 2429 | **1636** |
| COMB (10) | 1727 | 1727 | 1727 | 1727 |
| TRASH (11) | 1727 | 1727 | 1727 | 1727 |

BP/BP2 are now ~33 % cheaper than 1.1a while the cutoff is swept and ~13 %
cheaper with static knobs, and below the stock filter (~2400) either way.

**Footprint.** `.run` 15156 → 22484 B (+7.3 KB, the table), `.bss` unchanged,
RAM 26372 → 33700 of 131072; 3 sites, 107 relocations, `imports nothing`. Build
and `elekloader.lint` against core 2.1: OK. The 1.54 build reuses the same table
(the include is OS-independent); no moved addresses are touched.

**Files.** `filter.c` (table lookup + `svf_run` fuse), `filter_dsp.s`
(`digifilter_svf` loop, new `digifilter_svf4`), `svf_a1_tables.h` (generated),
`tools/gen_svf_a1.py` + `tools/gen_svf_a1.c` (generator), `tests/df_bench.py`
(reference numbers), `README.md`, `CHANGELOG.md`.

---

## 16. COMB/TRASH and OB pass: what DSPLIB does and does not offer

The Freescale DSPLIB (`DSPLIBUM`, `DSPLIBCOLDDFIRE.md`) was the starting point
for this pass. Its eMAC recipes are real, but the three kernels here do not map
onto its IIR32 or FFT routines:

- **IIR32** computes four output samples per iteration with four accumulators
  for a *dense* order-N IIR. The comb is `y[n] = x[n] + g y[n-D]`; its denominator
  is one delayed tap at D (3..255). A generic order-D IIR does O(D) MACs per
  sample, hundreds of times the direct delay-line read.
- **FFT32/FFT16** implement block convolution. The feedback comb is recursive,
  so a block FFT would need a truncation or a block-delay recursion, changing
  the sound and adding latency; at 32-frame blocks the transform costs more than
  the whole direct loop (~1700 instructions).
- The **OB ladder** is a serial nonlinear recurrence: each stage's input is the
  previous stage's output, and the feedback polynomial/saturation sits on the
  same chain. There are no four independent products to put in the four eMAC
  accumulators. Its `fmul` also uses `mac.l` + `movclr.l` already, but the
  operands are Q11/Q15/Q27, not Q31, so `mac.l`'s fixed `>>31` cannot replace the
  arbitrary shifts a `muls.l` path needs.

What did apply is the DSPLIB *method*: keep hot state in registers, specialize
the common branch (damping off; static knobs), and measure core clocks rather
than instructions. `tests/df_bench.py` now reports both, using digiemu's
`emu/cftiming.py` (MCF54418RM section 3.3.5 tables).

**Measured** (per voice per 32-frame block; instructions and core cycles):

| mode | before | after | |
|---|---|---|---|
| COMB / TRASH | 1727 / 2053 | **1693 / 2016** | damping-off path, no per-sample `damp` branch |
| OB4 at RESO 64 | 3183 / 5030 | **3213 / 4867** | coefficient cache + fbsat table |
| OB4 cache only | 3183 / 5030 | 3167 / 4956 | static knobs skip the divide |
| OB4 swept | 3185 / 5030 | 3247 / 4938 | cache check only in the coef path |

The OB number at RESO 64 replaces the old `df_bench` figure of ~1390: that bench
was writing the comb feedback field for OB, so it measured the zero-feedback path
(now ~1390, still correct). With resonance the nonlinear feedback chain dominates.
The remaining COMB cost is two `muls.l` per sample (4 cycles each) for fractional
interpolation and feedback. For OB, replacing the five-multiply saturation
polynomial with the table costs ~46 instructions but saves ~113 cycles a block
because the table's two loads and one `muls.l` are cheaper than three `muls.l`
plus the extra weight scaling.

**fbsat table.** `ob1_fbsat_table.h` has 513 entries (512 segments over
z = 0..32767), `tools/gen_ob1_fbsat.py` regenerates it, and `fbsat` interpolates
linearly. It is exact at the sampled points; the maximum error against the exact
polynomial is 1382 internal LSB over the full z sweep and 20k random y
(~1e-5 of full scale, about -100 dBFS). The full filter's measured output and
state drift was 0 LSB over 600 blocks of small/mid-resonance and large-signal
cases (`tests/ob1_table_accuracy.py`). `-DOB1_FBSAT_EXACT` restores the old
polynomial for comparison.

**Equivalence.** `tests/comb_equivalence.py`: 768 blocks across 8 voices, all
cutoffs, feedback, harmonics and damping settings, with mode changes; exact
output and all comb/SVF state versus `00b2d0f`. `tests/ob1_equivalence.py
--coldfire` stays exact for the old polynomial: build the candidate with
`-DOB1_FBSAT_EXACT` to run it. The shipped table path is covered by
`tests/ob1_table_accuracy.py` (600 blocks + the direct 32768-point z sweep).
Build and `elekloader.lint` against core 2.1 pass.

**Footprint.** `.run` 22484 → 25296 B (+2812 B: the 2.0 KB table, the inlined
damping-off copy, the cache checks and the table interpolation); `.bss` 9832 →
9928 B (+96 B, the coefficient-cache keys); RAM 33700 → 36608 of 131072.
3 sites, 113 relocations, `imports nothing`; `elekloader.lint` as core 2.1: OK.

**Files.** `filter.c` (`comb_nodamp`), `ob1_vcf.c` (coefficient cache, table
fbsat), `ob1_fbsat_table.h` + `tools/gen_ob1_fbsat.py` (generator),
`tests/df_bench.py` (OB RESO fix + cycle column), `tests/comb_equivalence.py`,
`tests/ob1_table_accuracy.py` (new), `README.md`, `CHANGELOG.md`.

---

## 17. OT filter (`TYPE 14`) and stock Base/Width stage (`0x40073168`) [S][L]

Digitakt OS 1.54 runs its native Base/Width filter (`0x40073168`) at `0x40078088`
**before** the per-voice TYPE dispatcher at `0x400780ba`, reading each voice's
`Base` (`0x21`, record `+0x54`) and `Width` (`0x22`, record `+0x56`) words.
Because OT stores `HP`/`LP` slopes (`0`/`1`) in those same slots, the native
Base/Width stage saw `WIDTH = 0` or `1` and attenuated OT voices by ~46 dB
before audio reached `df_ot_render`.

`mod.json` now hooks `0x40078088` (`jsr df_ot_base_width` in `ot_mode.c`), which
temporarily sets `Base = 0, Width = 127 << 8` only for `DF_OT_TYPE` voices
during `0x40073168` and restores the live slope words immediately after. Stock
voices are untouched. Verified in DigiEmu by `tests/ot_bus.py` (−12.04 dB on a
1 kHz sine, matching stock `OFF`, across all `HP`/`LP` and `Q TGT` states).
