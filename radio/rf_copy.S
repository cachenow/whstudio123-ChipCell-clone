/* CPU1 task only; positive multiples of4 words, pointers16-byte aligned.
 * SPDX-License-Identifier: GPL-3.0-or-later */
.section .iram1,"ax",@progbits
.align 4
.global s31_rf_copy_pie
.type s31_rf_copy_pie,@function
s31_rf_copy_pie:
    srli a2,a2,2
    esp.lp.setup 0,a2,.Lrfcopy_end
        esp.vld.128.ip q0,a1,16
.Lrfcopy_end: esp.vst.128.ip q0,a0,16
    ret
.size s31_rf_copy_pie,.-s31_rf_copy_pie
.align 4
.global s31_rf_zero_pie
.type s31_rf_zero_pie,@function
s31_rf_zero_pie:
    esp.zero.q q0
    srli a1,a1,2
    esp.lp.setup 0,a1,.Lrfzero_end
.Lrfzero_end: esp.vst.128.ip q0,a0,16
    ret
.size s31_rf_zero_pie,.-s31_rf_zero_pie

/* CPU1. Add four interleaved signed IQ16 corrections to four IQ10
 * samples per iteration. Split into unsigned 16-bit lanes first, so
 * carry from I never reaches Q. Both operands modulo 1024. */
.align 4
.global s31_overlay_pie
.type s31_overlay_pie,@function
s31_overlay_pie:
    addi sp,sp,-16
    li a3,0x000003ff
    sw a3,0(sp)
    li a3,0x03ff0000
    sw a3,4(sp)
    mv a3,sp
    esp.vldbc.32.ip q5,a3,4
    esp.vldbc.32.ip q6,a3,0
    esp.orq q7,q5,q6
    li a3,6
    esp.movx.w.sar a3
    mv a3,a0
    esp.lp.setup 0,a2,.Loverlay_end
        esp.vld.128.ip q0,a3,16
        esp.vld.128.ip q1,a1,16
        esp.vsl.32 q2,q0
        esp.andq q0,q0,q5
        esp.andq q2,q2,q6
        esp.orq q0,q0,q2
        esp.andq q1,q1,q7
        esp.vadd.s16 q0,q0,q1
        esp.andq q1,q0,q6
        esp.andq q0,q0,q5
        esp.vsr.u32 q1,q1
        esp.orq q0,q0,q1
.Loverlay_end: esp.vst.128.ip q0,a0,16
    addi sp,sp,16
    ret
.size s31_overlay_pie,.-s31_overlay_pie
