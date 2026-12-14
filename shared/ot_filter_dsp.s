| SPDX-License-Identifier: GPL-2.0-or-later
| The DigiFilter SVF block kernels with high-pass and low-pass output taps.
        .text
        | Read and restore the raw accumulator words in signed integer mode.
        | Fractional reads can round or saturate according to the caller's MACSR.
        .macro ot_save_emac
        move.l  %macsr, %d0
        move.l  %d0, 60(%sp)
        move.l  #0, %macsr
        move.l  %acc0, %d0
        move.l  %d0, 64(%sp)
        move.l  %acc1, %d0
        move.l  %d0, 68(%sp)
        move.l  %accext01, %d0
        move.l  %d0, 72(%sp)
        move.l  #0x20, %macsr
        moveq   #0, %d0
        move.l  %d0, %acc0
        move.l  %d0, %acc1
        move.l  %d0, %accext01
        .endm

        .macro ot_restore_emac
        move.l  #0, %macsr
        move.l  64(%sp), %d0
        move.l  %d0, %acc0
        move.l  68(%sp), %d0
        move.l  %d0, %acc1
        move.l  72(%sp), %d0
        move.l  %d0, %accext01
        move.l  60(%sp), %d0
        move.l  %d0, %macsr
        .endm

        .macro ot_static name, highpass
        .balign 2
        .globl \name
\name:
        lea     -80(%sp), %sp
        movem.l %d0-%d7/%a0-%a6, (%sp)          | 0..59
        ot_save_emac

        movea.l 84(%sp), %a0                    | buf
        move.l  88(%sp), %d7                    | frames
        movea.l 92(%sp), %a1                    | coef
        movea.l 0(%a1), %a2                     | a1
        movea.l 4(%a1), %a3                     | a2
        movea.l 8(%a1), %a4                     | a3
        .if \highpass
        movea.l 16(%a1), %a6                    | c1
        .endif
        movea.l 96(%sp), %a1                    | state
        move.l  (%a1), %d4                      | ic1
        move.l  4(%a1), %d5                     | ic2
        move.l  %a1, 76(%sp)                    | state ptr for the write-back

        tst.l   %d7
        beq.w   .Ldone\@
        move.l  #0x08000000, %d6                | +2^27 for the output clamp (c2 was 0)
        move.l  #-134217728, %d1
        movea.l %d1, %a1                        | -2^27, for the clamp (a1 is free in the loop)
        movea.l #0x10000000, %a5                | +2^28 for the integrator range check
.Ls\@:    move.l  (%a0), %d0                      | v0
        move.l  %d0, %d1
        sub.l   %d5, %d1                        | v3 = v0 - ic2
        mac.l   %a2, %d4, %acc0                 | v1 += a1*ic1
        mac.l   %a3, %d4, %acc1                 | v2 += a2*ic1
        mac.l   %a3, %d1, %acc0                 | v1 += a2*v3
        mac.l   %a4, %d1, %acc1                 | v2 += a3*v3
        movclr.l %acc0, %d2                     | v1
        movclr.l %acc1, %d3
        add.l   %d5, %d3                        | v2 = ic2 + ...
        .if \highpass
        mac.l   %a6, %d2, %acc0
        movclr.l %acc0, %d1
        asl.l   #4, %d1
        add.l   %d1, %d0
        sub.l   %d3, %d0
        .else
        move.l  %d3, %d0
        .endif
        | ic1 = 2*v1 - ic1, ic2 = 2*v2 - ic2: v1/v2 are dead after the output, so
        | the doublings update the state in place (no copies)
        add.l   %d2, %d2
        sub.l   %d4, %d2
        move.l  %d2, %d4
        add.l   %d3, %d3
        sub.l   %d5, %d3
        move.l  %d3, %d5
        | Clamp ic1/ic2 to [-2^28, 2^28 - 1] so high-Q cascades cannot wrap 32-bit math.
        add.l   %a5, %d2
        add.l   %a5, %d3
        or.l    %d3, %d2
        andi.l  #0xe0000000, %d2
        bne.w   .Lic_clamp\@
.Lic_ok\@:
        | saturate the output to +-2^27 (as the comb does): a high-Q peak clips
        | there instead of wrapping the 32-bit sample (BP distortion fix)
        cmp.l   %d6, %d0
        ble.s   .Lc1\@
        move.l  %d6, %d0
        bra.s   .Lc2\@
.Lc1\@:   cmp.l   %a1, %d0
        bge.s   .Lc2\@
        move.l  %a1, %d0
.Lc2\@:   move.l  %d0, (%a0)+
        subq.l  #1, %d7
        bne.w   .Ls\@

        movea.l 76(%sp), %a1
        move.l  %d4, (%a1)                      | ic1
        move.l  %d5, 4(%a1)                     | ic2
.Ldone\@:
        ot_restore_emac
        movem.l (%sp), %d0-%d7/%a0-%a6
        lea     80(%sp), %sp
        rts
.Lic_clamp\@:
        move.l  #0x0fffffff, %d1
        move.l  #-268435456, %d2
        cmp.l   %d1, %d4
        ble.s   .Lic1lo\@
        move.l  %d1, %d4
        bra.s   .Lic2chk\@
.Lic1lo\@:
        cmp.l   %d2, %d4
        bge.s   .Lic2chk\@
        move.l  %d2, %d4
.Lic2chk\@:
        cmp.l   %d1, %d5
        ble.s   .Lic2lo\@
        move.l  %d1, %d5
        bra.w   .Lic_ok\@
.Lic2lo\@:
        cmp.l   %d2, %d5
        bge.w   .Lic_ok\@
        move.l  %d2, %d5
        bra.w   .Lic_ok\@
        .endm
        .macro ot_ramp name, highpass
        .balign 2
        .globl \name
\name:
        lea     -84(%sp), %sp
        movem.l %d0-%d7/%a0-%a6, (%sp)          | 0..59
        ot_save_emac

        movea.l 88(%sp), %a0                    | buf
        movea.l 92(%sp), %a1                    | coef4
        movea.l 96(%sp), %a5                    | state
        move.l  (%a5), %d4                      | ic1
        move.l  4(%a5), %d5                     | ic2
        move.l  %a5, 76(%sp)                    | state ptr for the write-back
        lea     128(%a0), %a5
        move.l  %a5, 80(%sp)                    | buf end
        move.l  #0x10000000, %d6                | +2^28 for the integrator range check

.L4blk\@: movea.l 0(%a1), %a2                     | a1
        movea.l 4(%a1), %a3                     | a2
        movea.l 8(%a1), %a4                     | a3
        .if \highpass
        movea.l 12(%a1), %a6                    | c1
        .endif
        lea     16(%a1), %a1                    | the next sub-block's set
        moveq   #8, %d7
.L4s\@:   move.l  (%a0), %d0                      | v0
        move.l  %d0, %d1
        sub.l   %d5, %d1                        | v3 = v0 - ic2
        mac.l   %a2, %d4, %acc0                 | v1 += a1*ic1
        mac.l   %a3, %d4, %acc1                 | v2 += a2*ic1
        mac.l   %a3, %d1, %acc0                 | v1 += a2*v3
        mac.l   %a4, %d1, %acc1                 | v2 += a3*v3
        movclr.l %acc0, %d2                     | v1
        movclr.l %acc1, %d3
        add.l   %d5, %d3                        | v2 = ic2 + ...
        .if \highpass
        mac.l   %a6, %d2, %acc0
        movclr.l %acc0, %d1
        asl.l   #4, %d1
        add.l   %d1, %d0
        sub.l   %d3, %d0
        .else
        move.l  %d3, %d0
        .endif
        add.l   %d2, %d2                        | ic1 = 2*v1 - ic1
        sub.l   %d4, %d2
        move.l  %d2, %d4
        add.l   %d3, %d3                        | ic2 = 2*v2 - ic2
        sub.l   %d5, %d3
        move.l  %d3, %d5
        add.l   %d6, %d2
        add.l   %d6, %d3
        or.l    %d3, %d2
        andi.l  #0xe0000000, %d2
        bne.w   .L4ic_clamp\@
.L4ic_ok\@:
        cmp.l   #0x08000000, %d0                | saturate the output to +-2^27
        ble.s   .L4c1\@
        move.l  #0x08000000, %d0
        bra.s   .L4c2\@
.L4c1\@:  cmp.l   #-134217728, %d0
        bge.s   .L4c2\@
        move.l  #-134217728, %d0
.L4c2\@:  move.l  %d0, (%a0)+
        subq.l  #1, %d7
        bne.w   .L4s\@
        movea.l 80(%sp), %a5
        cmpa.l  %a5, %a0
        bne.w   .L4blk\@

        movea.l 76(%sp), %a1
        move.l  %d4, (%a1)                      | ic1
        move.l  %d5, 4(%a1)                     | ic2
        ot_restore_emac
        movem.l (%sp), %d0-%d7/%a0-%a6
        lea     84(%sp), %sp
        rts
.L4ic_clamp\@:
        move.l  #0x0fffffff, %d1
        move.l  #-268435456, %d2
        cmp.l   %d1, %d4
        ble.s   .L4ic1lo\@
        move.l  %d1, %d4
        bra.s   .L4ic2chk\@
.L4ic1lo\@:
        cmp.l   %d2, %d4
        bge.s   .L4ic2chk\@
        move.l  %d2, %d4
.L4ic2chk\@:
        cmp.l   %d1, %d5
        ble.s   .L4ic2lo\@
        move.l  %d1, %d5
        bra.w   .L4ic_ok\@
.L4ic2lo\@:
        cmp.l   %d2, %d5
        bge.w   .L4ic_ok\@
        move.l  %d2, %d5
        bra.w   .L4ic_ok\@
        .endm

        ot_static ot_hp, 1
        ot_static ot_lp, 0
        ot_ramp ot_hp_ramp, 1
        ot_ramp ot_lp_ramp, 0
