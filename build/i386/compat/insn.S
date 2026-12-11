// SPDX-License-Identifier: GPL-2.0
//
// insn.S provides run-time guarded versions of the instructions a 386 or 486
// may lack. They are called through the macros in insn.inc, in place of the
// instruction, so they preserve all registers but the instruction's outputs.
//
// Copyright (C) 2026 Sam Demeulemeester

#define CAP_PROBED	0x01
#define CAP_486		0x02
#define CAP_CPUID	0x04
#define CAP_TSC		0x08

	.text
	.code32

# Returns ZF=0 if the EFLAGS bits in %ecx can be toggled. Clobbers %eax, %edx.

flag_toggles:
	pushfl
	popl	%eax
	movl	%eax, %edx
	xorl	%ecx, %eax
	pushl	%eax
	popfl
	pushfl
	popl	%eax
	pushl	%edx
	popfl
	xorl	%edx, %eax
	testl	%ecx, %eax
	ret

# Returns the CPU capabilities in %eax, probing them on first use.

get_caps:
	pushl	%esi
	call	0f
0:	popl	%esi
	addl	$_GLOBAL_OFFSET_TABLE_+[.-0b], %esi
	movzbl	i386_caps@GOTOFF(%esi), %eax
	testl	%eax, %eax
	jnz	2f

	pushl	%ebx
	pushl	%ecx
	pushl	%edx
	pushl	%edi
	movl	$CAP_PROBED, %edi

	movl	$0x00040000, %ecx	# AC: 486 or later
	call	flag_toggles
	jz	1f
	orl	$CAP_486, %edi

	movl	$0x00200000, %ecx	# ID: CPUID available
	call	flag_toggles
	jz	1f
	orl	$CAP_CPUID, %edi

	xorl	%eax, %eax
	.byte	0x0f, 0xa2		# cpuid
	testl	%eax, %eax
	jz	1f
	movl	$1, %eax
	.byte	0x0f, 0xa2		# cpuid
	testb	$0x10, %dl
	jz	1f
	orl	$CAP_TSC, %edi
1:
	movl	%edi, %eax
	movb	%al, i386_caps@GOTOFF(%esi)
	popl	%edi
	popl	%edx
	popl	%ecx
	popl	%ebx
2:
	popl	%esi
	ret

# Without CPUID, report a max leaf of 1, no vendor and family 3 or 4.

	.globl	i386_cpuid
	.hidden	i386_cpuid
i386_cpuid:
	pushl	%eax
	call	get_caps
	movl	%eax, %edx
	popl	%eax
	testb	$CAP_CPUID, %dl
	jz	0f
	.byte	0x0f, 0xa2		# cpuid
	ret
0:
	xorl	%ebx, %ebx
	xorl	%ecx, %ecx
	cmpl	$1, %eax
	ja	2f
	je	1f
	movl	$1, %eax
	xorl	%edx, %edx
	ret
1:
	movl	$0x300, %eax
	testb	$CAP_486, %dl
	jz	3f
	movl	$0x400, %eax
3:
	xorl	%edx, %edx
	ret
2:
	xorl	%eax, %eax
	xorl	%edx, %edx
	ret

# A 386 has no internal cache and no wbinvd.

	.globl	i386_wbinvd
	.hidden	i386_wbinvd
i386_wbinvd:
	pushl	%eax
	call	get_caps
	testb	$CAP_486, %al
	popl	%eax
	jz	0f
	.byte	0x0f, 0x09		# wbinvd
0:
	ret

# Without a TSC, the time is always 0.

	.globl	i386_rdtsc
	.hidden	i386_rdtsc
i386_rdtsc:
	call	get_caps
	testb	$CAP_TSC, %al
	jz	0f
	.byte	0x0f, 0x31		# rdtsc
	ret
0:
	xorl	%eax, %eax
	xorl	%edx, %edx
	ret

# In .data, as the first use comes before the BSS is cleared.

	.data

	.globl	i386_caps
	.hidden	i386_caps
i386_caps:
	.byte	0
