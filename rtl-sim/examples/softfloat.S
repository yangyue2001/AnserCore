# SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
# SPDX-License-Identifier: MulanPSL-2.0

.text
.global _start
_start:
    # Enable the FP unit, then check (3 + 3)^2 across F and D.
    .option norvc
    li t0,0x6000
    csrs mstatus,t0
    li t0,3
    fcvt.s.w f0,t0
    fadd.s f1,f0,f0
    fcvt.d.s f2,f1
    fmul.d f3,f2,f2
    fcvt.w.d t1,f3
    li t2,36
    bne t1,t2,fail

    # 0 / 0 must produce canonical NaN and set invalid.
    fmv.w.x f4,zero
    fdiv.s f5,f4,f4
    fmv.x.w t1,f5
    li t2,0x7fc00000
    bne t1,t2,fail
    frflags t1
    li t2,16
    bne t1,t2,fail
    li a0,80
    j out
fail:
    li a0,70
out:
    li a1,0x10000000
    sb a0,0(a1)
    li a0,10
    sb a0,0(a1)
loop:
    j loop
