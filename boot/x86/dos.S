// SPDX-License-Identifier: GPL-2.0
//
// dos.S supports starting Memtest86+ from MS-DOS in real mode. It is linked
// in front of an unmodified mt86plus image to form mt86plus.exe: DOS loads
// the whole file into conventional memory and enters the stub, which copies
// the image's setup code to a work area, points it at a 32-bit trampoline and
// jumps to it. The setup code builds the boot_params block right after itself,
// switches to protected mode and enters the trampoline, which copies the main
// program to HIGH_LOAD_ADDR and starts it. The DOS command tail is passed as
// the boot command line. There is no return to DOS.
//
// Copyright (C) 2026 Sam Demeulemeester
//
// Derived from the Memtest86+ v4.20 mt86+_loader.asm by Eric Auer (2003).

#define __ASSEMBLY__

#include "boot.h"

#define SETUP_SIZE	(SETUP_SECS * 512)

// Offsets in the work area: the setup code is at 0, boot_params follows it.

#define CMD_LINE	(SETUP_SIZE + 4096)
#define WORK_SIZE	(CMD_LINE + 256 + 2048)		/* command line + stack */

	.section ".dos", "awx", @progbits
	.code16

# The MZ header. The initial CS is the load segment - 2, so that all labels
# are file offsets.

	.ascii	"MZ"
	.word	_mz_last_page		# bytes in last page
	.word	_mz_pages		# pages in file
	.word	0			# number of relocations
	.word	2			# header size in paragraphs
	.word	WORK_SIZE >> 4		# min extra memory
	.word	WORK_SIZE >> 4		# max extra memory
	.word	_work_seg - 2		# initial SS
	.word	WORK_SIZE		# initial SP
	.word	0			# checksum
	.word	start			# initial IP
	.word	-2			# initial CS
	.word	0x1c			# relocation table offset
	.word	0			# overlay number
	.long	0

start:
	.arch	i8086
	movw	%ds, %bx		# the PSP segment
	movw	%cs, %ax
	movw	%ax, %ds
	movw	%bx, psp_seg

	# Check we have a 386 or later CPU...

	pushf
	xorw	%ax, %ax
	push	%ax
	popf
	pushf
	pop	%ax
	andw	$0xf000, %ax
	cmpw	$0xf000, %ax		# flags 15:12 stuck at 1 -> 8086/80186
	je	no_386
	movw	$0xf000, %ax
	push	%ax
	popf
	pushf
	pop	%ax
	testw	$0xf000, %ax		# flags 15:12 stuck at 0 -> 80286
	jz	no_386
	popf
	.arch	generic32

	# ...and that it is in real mode.

	smsw	%ax
	testb	$1, %al
	jnz	no_real_mode

	# Flush the DOS disk buffers and turn off the text display cursor.

	movb	$0x0d, %ah
	int	$0x21
	movb	$0x01, %ah
	xorb	%bh, %bh
	movw	$0x2000, %cx
	int	$0x10

	# Copy the setup code to the work area.

	movw	%cs, %ax
	addw	$_work_seg, %ax
	movw	%ax, %es
	movw	%ax, setup_ptr + 2
	movw	$(_image + 512), %si
	xorw	%di, %di
	movw	$SETUP_SIZE, %cx
	cld
	rep	movsb

	# Copy the command tail (less leading spaces) to the work area.

	movw	$CMD_LINE, %di
	pushw	%ds
	movw	psp_seg, %ds
	movw	$0x80, %si
	lodsb
	movzbw	%al, %cx
0:	jcxz	1f
	cmpb	$' ', (%si)
	jne	1f
	incw	%si
	decw	%cx
	jmp	0b
1:	movw	%cx, %dx
	rep	movsb
	xorb	%al, %al
	stosb
	popw	%ds

	# Fix up the Linux boot header: point cmd_line_ptr at the command line
	# (if any) and code32_start at the trampoline.

	xorl	%eax, %eax
	movw	%es, %ax
	shll	$4, %eax
	addl	$CMD_LINE, %eax
	testw	%dx, %dx
	jz	2f
	movl	%eax, %es:0x28		# cmd_line_ptr
2:
	xorl	%eax, %eax
	movw	%cs, %ax
	shll	$4, %eax		# linear address of file offset 0
	leal	trampoline(%eax), %edx
	movl	%edx, %es:0x14		# code32_start

	# Fix up the trampoline.

	addl	$(_image + 512 + SETUP_SIZE), %eax
	movl	%eax, main_addr
	movl	_image + 0x1f4, %eax	# sys_size (in 16 byte units)
	shll	$4, %eax
	movl	%eax, main_size

	# Jump to the setup code.

	ljmpw	*setup_ptr

no_386:
	popf
	movw	$no_386_msg, %dx
	jmp	exit
no_real_mode:
	movw	$no_real_mode_msg, %dx
exit:
	movb	$0x09, %ah
	int	$0x21
	movw	$0x4c01, %ax
	int	$0x21

# The setup code enters here in 32-bit protected mode, with A20 enabled,
# interrupts disabled, and the boot params pointer in %esi.

	.code32
trampoline:
	cld
	movl	%esi, %ebx
	.byte	0xbe			# movl $main_addr, %esi
main_addr:
	.long	0
	movl	$HIGH_LOAD_ADDR, %edi
	.byte	0xb9			# movl $main_size, %ecx
main_size:
	.long	0
	rep	movsb
	movl	%ebx, %esi
	movl	$HIGH_LOAD_ADDR, %eax
	movl	%eax, 0x214(%esi)	# boot_params.code32_start
	jmp	*%eax

# Local variables.

psp_seg:
	.word	0
setup_ptr:
	.word	0, 0

no_386_msg:
	.ascii	"Memtest86+ requires a 386 or later CPU.\r\n$"
no_real_mode_msg:
	.ascii	"Memtest86+ cannot be started in protected or V86 mode"
	.ascii	" (remove EMM386 or exit Windows).\r\n$"
