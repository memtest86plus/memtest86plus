/* SPDX-License-Identifier: GPL-2.0 */
/* Copyright (C) 2026 Sam Demeulemeester */

/* Included in every i386 compile: routes instructions a 386 or 486 may lack to compat/insn.S. */

	.macro	cpuid
	call	i386_cpuid
	.endm

	.macro	wbinvd
	call	i386_wbinvd
	.endm

	.macro	rdtsc
	call	i386_rdtsc
	.endm
