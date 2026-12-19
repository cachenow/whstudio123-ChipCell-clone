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
