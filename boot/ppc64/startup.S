// SPDX-License-Identifier: GPL-2.0
//
// startup.S contains the 64-bit startup code for both the BSP and APs on
// PowerPC (ppc64le) OpenPOWER machines. There is no UEFI on these machines:
// the program is a plain ELF image which is either started directly by the
// firmware (skiboot) or, more usually, loaded by kexec from the Petitboot
// bootloader.
//
// The BSP is entered at the very start of the image (_start) with a pointer
// to a flattened device tree in r3. The APs are entered at startup64, by an
// OPAL firmware call, with their hardware ID in r3. In both cases the CPU is
// in hypervisor real mode (address translation off, so all physical memory
// is directly addressable). The firmware enters us in BIG-ENDIAN mode, and
// kexec may enter us in either mode, so the first thing to do is to make
// sure we are in little-endian mode. After each program relocation, all
// CPUs re-enter at startup.
//
// Where the CPU supports it, we then turn address translation on, with all
// memory mapped at its own address (see system/ppc64/mmu.h). The CPU number
// is kept in r13, which the C code is compiled not to use.
//

#define __ASSEMBLY__

#include "boot.h"

#include "registers.h"

// Exception context frame layout. This must match struct trap_regs in
// app/ppc64/interrupt.c

#define CTX_R(n)	((n) * 8)
#define CTX_LR		256
#define CTX_CTR		264
#define CTX_CR		272
#define CTX_XER		280
#define CTX_SRR0	288
#define CTX_SRR1	296
#define CTX_HSRR0	304
#define CTX_HSRR1	312
#define CTX_DAR		320
#define CTX_DSISR	328
#define CTX_HDAR	336
#define CTX_HDSISR	344
#define CTX_VEC		352
#define CTX_SIZE	368

// The size of the stack frame we create before calling C code, and of the
// area we skip below an interrupted stack pointer (the ABI allows code to
// use up to 288 bytes below the stack pointer).

#define FRAME_SIZE	64
#define RED_ZONE_SIZE	512

// Switches the CPU to little-endian mode if it is in big-endian mode. The
// first instruction is a no-op if read as big-endian and a branch over the
// trampoline if read as little-endian. The trampoline is big-endian code
// (written here as data) that flips MSR[LE] and returns to the instruction
// following it. It uses r10, r11, LR, SRR0, and SRR1. (This is the same
// sequence as used by Linux.)

	.macro	FIXUP_ENDIAN
	tdi	0, 0, 0x48
	b	191f
	.long	0xa600607d	// mfmsr   r11
	.long	0x01006b69	// xori    r11, r11, 1
	.long	0x00004039	// li      r10, 0
	.long	0x6401417d	// mtmsrd  r10, 1
	.long	0x05009f42	// bcl     20, 31, $+4
	.long	0xa602487d	// mflr    r10
	.long	0x14004a39	// addi    r10, r10, 20
	.long	0xa6035a7d	// mtsrr0  r10
	.long	0xa6037b7d	// mtsrr1  r11
	.long	0x2400004c	// rfid
191:
	.endm

// Sets r2 to this copy of the program's TOC pointer, which all C code (and
// the macro below) uses to address data. Uses LR.

	.macro	LOAD_TOC
	bcl	20, 31, 192f
192:	mflr	r2
	addis	r2, r2, (.TOC. - 192b)@ha
	addi	r2, r2, (.TOC. - 192b)@l
	.endm

// Sets register rd to the address of a symbol. Needs r2 to be set up.

	.macro	LOAD_ADDR, rd, sym
	addis	\rd, r2, \sym\()@toc@ha
	addi	\rd, \rd, \sym\()@toc@l
	.endm

// Enables the floating point registers (the compiler may use them) and
// machine check exceptions (so a hardware fault gets reported by our exception
// handler instead of stopping the machine), marks the state as recoverable,
// turns off external interrupts (we don't use them, and whatever started us
// should have left them off), and turns off address translation (we may get
// here with it on, after relocating the program; mmu_start() turns it on
// again). MSR[ME] can't be changed by mtmsrd, so this has to be done by a
// return from interrupt to the next instruction. Uses r0, r11, LR, SRR0, and
// SRR1.

	.macro	INIT_MSR
	mfmsr	r0
	li	r11, 0
	ori	r11, r11, (MSR_IR | MSR_DR | MSR_EE)
	andc	r0, r0, r11
	ori	r0, r0, (MSR_ME | MSR_FP | MSR_RI)
	oris	r0, r0, ((MSR_VEC | MSR_VSX) >> 16)
	bcl	20, 31, 193f
193:	mflr	r11
	addi	r11, r11, (194f - 193b)
	mtsrr0	r11
	mtsrr1	r0
	rfid
194:
	.endm

	.section ".head.text", "ax"

// The image entry point. kexec requires this to be at the very start of the
// image, and copies the first 0x100 bytes of the image to address 0.

	.globl	head
head:
	FIXUP_ENDIAN
	b	first_entry

	// kexec stores a flag here.
	.org	0x5c
	.long	0

	// With some firmware, kexec leaves the other CPUs spinning here until
	// released. With OPAL firmware they are returned to the firmware
	// instead, so this is never used.
	.org	0x60
	b	.

	.org	0x100

first_entry:
	mr	r31, r3			// the device tree pointer

	INIT_MSR
	LOAD_TOC

	// Clear the BSS, which includes the stacks. This must only be done
	// here, on first entry: the BSS is preserved across relocation.
	LOAD_ADDR r3, _bss
	LOAD_ADDR r4, _end
	subf	r4, r3, r4
	mtctr	r4
	subi	r3, r3, 1
	li	r0, 0
0:	stbu	r0, 1(r3)
	bdnz	0b

	li	r13, 0			// the BSP is CPU 0

	// Set up the BSP stack.
	LOAD_ADDR r1, _stacks
	addi	r1, r1, (BSP_STACK_SIZE - LOCALS_SIZE - FRAME_SIZE)
	li	r0, 0
	std	r0, 0(r1)

	// Apply our dynamic relocations. This must be done before calling
	// any other C code.
	bl	reloc

	// Collect the platform information from the device tree and set up
	// the firmware interface.
	mr	r3, r31
	bl	fdt_setup

	b	startup

// The entry point for AP boot (via the OPAL_START_CPU firmware call, in
// big-endian mode, with our hardware ID in r3).

	.globl	startup64
startup64:
	FIXUP_ENDIAN

	INIT_MSR
	LOAD_TOC

	// Find our CPU number, by looking up our hardware ID.
	LOAD_ADDR r4, ap_hw_id_table
	LOAD_ADDR r5, ap_hw_id_count
	lwz	r5, 0(r5)
	li	r13, 0
0:	cmplw	r13, r5
	bge	1f
	sldi	r6, r13, 2
	lwzx	r7, r4, r6
	cmplw	r7, r3
	beq	startup
	addi	r13, r13, 1
	b	0b
1:	b	1b			// we aren't listed: wait here forever

// The main entry point and the entry point for restart after relocation.
// Our CPU number is in r13.

	.globl	startup
startup:
	INIT_MSR
	LOAD_TOC

	// Some of the startup actions are not thread safe. Use a mutex
	// to protect this section of code. r30 is preserved by C code.
	LOAD_ADDR r30, startup_mutex
	li	r10, 1
0:	lwarx	r11, 0, r30
	cmpwi	r11, 0
	bne	0b
	stwcx.	r10, 0, r30
	bne	0b
	isync

	// Set up our stack.
	LOAD_ADDR r1, _stacks
	mulli	r10, r13, AP_STACK_SIZE
	add	r1, r1, r10
	addi	r1, r1, (BSP_STACK_SIZE - LOCALS_SIZE - FRAME_SIZE)
	li	r0, 0
	std	r0, 0(r1)

	bl	reloc

	// The boot parameters and the exception handler are part of the
	// program image, so the BSP must update the pointers to them every
	// time the program has been relocated.
	cmpdi	r13, 0
	bne	1f
	bl	fdt_boot_params
	LOAD_ADDR r4, boot_params_addr
	std	r3, 0(r4)
	bl	install_exception_vectors
1:
	// Turn on address translation. The translation tables are also part
	// of the program image: the first CPU to get here updates them.
	bl	mmu_start

	// Now that device memory can be accessed, the BSP looks for a
	// display. This only does anything the first time through.
	cmpdi	r13, 0
	bne	3f
	bl	gfx_init
3:
	// Release the startup mutex
	lwsync
	li	r0, 0
	stw	r0, 0(r30)

	// Run Memtest86+.
	bl	main
2:	b	2b

// The common part of the exception handler. The stubs installed at the
// exception vectors by install_exception_vectors() branch here with the
// vector address in r1, the interrupted r1 in SPRG0, and the interrupted
// LR in SPRG1.

	.globl	exception_common
exception_common:
	mtspr	SPR_SPRG2, r1
	mfspr	r1, SPR_SPRG0
	subi	r1, r1, (RED_ZONE_SIZE + CTX_SIZE)
	clrrdi	r1, r1, 4
	std	r0,  CTX_R(0)(r1)
	mfspr	r0, SPR_SPRG0
	std	r0,  CTX_R(1)(r1)
	std	r2,  CTX_R(2)(r1)
	std	r3,  CTX_R(3)(r1)
	std	r4,  CTX_R(4)(r1)
	std	r5,  CTX_R(5)(r1)
	std	r6,  CTX_R(6)(r1)
	std	r7,  CTX_R(7)(r1)
	std	r8,  CTX_R(8)(r1)
	std	r9,  CTX_R(9)(r1)
	std	r10, CTX_R(10)(r1)
	std	r11, CTX_R(11)(r1)
	std	r12, CTX_R(12)(r1)
	std	r13, CTX_R(13)(r1)
	std	r14, CTX_R(14)(r1)
	std	r15, CTX_R(15)(r1)
	std	r16, CTX_R(16)(r1)
	std	r17, CTX_R(17)(r1)
	std	r18, CTX_R(18)(r1)
	std	r19, CTX_R(19)(r1)
	std	r20, CTX_R(20)(r1)
	std	r21, CTX_R(21)(r1)
	std	r22, CTX_R(22)(r1)
	std	r23, CTX_R(23)(r1)
	std	r24, CTX_R(24)(r1)
	std	r25, CTX_R(25)(r1)
	std	r26, CTX_R(26)(r1)
	std	r27, CTX_R(27)(r1)
	std	r28, CTX_R(28)(r1)
	std	r29, CTX_R(29)(r1)
	std	r30, CTX_R(30)(r1)
	std	r31, CTX_R(31)(r1)
	mfspr	r0, SPR_SPRG1
	std	r0, CTX_LR(r1)
	mfspr	r0, SPR_SPRG2
	std	r0, CTX_VEC(r1)
	mfctr	r0
	std	r0, CTX_CTR(r1)
	mfcr	r0
	std	r0, CTX_CR(r1)
	mfxer	r0
	std	r0, CTX_XER(r1)
	mfsrr0	r0
	std	r0, CTX_SRR0(r1)
	mfsrr1	r0
	std	r0, CTX_SRR1(r1)
	mfspr	r0, SPR_HSRR0
	std	r0, CTX_HSRR0(r1)
	mfspr	r0, SPR_HSRR1
	std	r0, CTX_HSRR1(r1)
	mfdar	r0
	std	r0, CTX_DAR(r1)
	mfdsisr	r0
	std	r0, CTX_DSISR(r1)
	mfspr	r0, SPR_HDAR
	std	r0, CTX_HDAR(r1)
	mfspr	r0, SPR_HDSISR
	std	r0, CTX_HDSISR(r1)

	INIT_MSR
	LOAD_TOC

	mr	r31, r1
	subi	r1, r1, FRAME_SIZE
	li	r0, 0
	std	r0, 0(r1)

	// The handler may need to write to a display.
	bl	mmu_resume

	mr	r3, r31
	bl	interrupt

	// The handler only returns from an exception that it has dealt with,
	// which is always one that saved its state in SRR0 and SRR1. Go back
	// to the interrupted code, at the address the handler left in the
	// saved SRR0. Once we start loading SRR0 and SRR1 another exception
	// would lose them, so say that we can't recover from one.
	mr	r1, r31
	li	r0, 0
	mtmsrd	r0, 1
	ld	r0, CTX_SRR0(r1)
	mtsrr0	r0
	ld	r0, CTX_SRR1(r1)
	mtsrr1	r0
	ld	r0, CTX_LR(r1)
	mtlr	r0
	ld	r0, CTX_CTR(r1)
	mtctr	r0
	ld	r0, CTX_CR(r1)
	mtcr	r0
	ld	r0, CTX_XER(r1)
	mtxer	r0
	ld	r0,  CTX_R(0)(r1)
	ld	r2,  CTX_R(2)(r1)
	ld	r3,  CTX_R(3)(r1)
	ld	r4,  CTX_R(4)(r1)
	ld	r5,  CTX_R(5)(r1)
	ld	r6,  CTX_R(6)(r1)
	ld	r7,  CTX_R(7)(r1)
	ld	r8,  CTX_R(8)(r1)
	ld	r9,  CTX_R(9)(r1)
	ld	r10, CTX_R(10)(r1)
	ld	r11, CTX_R(11)(r1)
	ld	r12, CTX_R(12)(r1)
	ld	r13, CTX_R(13)(r1)
	ld	r14, CTX_R(14)(r1)
	ld	r15, CTX_R(15)(r1)
	ld	r16, CTX_R(16)(r1)
	ld	r17, CTX_R(17)(r1)
	ld	r18, CTX_R(18)(r1)
	ld	r19, CTX_R(19)(r1)
	ld	r20, CTX_R(20)(r1)
	ld	r21, CTX_R(21)(r1)
	ld	r22, CTX_R(22)(r1)
	ld	r23, CTX_R(23)(r1)
	ld	r24, CTX_R(24)(r1)
	ld	r25, CTX_R(25)(r1)
	ld	r26, CTX_R(26)(r1)
	ld	r27, CTX_R(27)(r1)
	ld	r28, CTX_R(28)(r1)
	ld	r29, CTX_R(29)(r1)
	ld	r30, CTX_R(30)(r1)
	ld	r31, CTX_R(31)(r1)
	ld	r1,  CTX_R(1)(r1)
	rfid
	b	.

// void call_on_stack(void (*fn)(void), void *stack_top)

	.globl	call_on_stack
call_on_stack:
	mflr	r0
	std	r0, 16(r1)
	stdu	r1, -FRAME_SIZE(r1)
	std	r2, 24(r1)
	std	r31, 32(r1)
	mr	r31, r1			// r31 keeps our stack pointer across the call
	clrrdi	r1, r4, 4
	subi	r1, r1, FRAME_SIZE
	li	r0, 0
	std	r0, 0(r1)
	mr	r12, r3			// the ABI passes the function address in r12
	mtctr	r12
	bctrl
	mr	r1, r31
	ld	r2, 24(r1)
	ld	r31, 32(r1)
	addi	r1, r1, FRAME_SIZE
	ld	r0, 16(r1)
	mtlr	r0
	blr

// int64_t opal_call(uint64_t arg0, uint64_t arg1, uint64_t arg2, uint64_t arg3,
//                   uint64_t arg4, uint64_t arg5, uint64_t arg6, uint64_t token)
//
// Calls the OPAL firmware. The firmware is big-endian code: it must be
// entered in big-endian mode with address translation off, with the call
// token in r0, the OPAL base address in r2, and the arguments in r3 onwards.
// It returns, still in that mode, to the address in LR. It preserves r1 and
// r13-r31.

	.globl	opal_call
opal_call:
	mflr	r0
	std	r0, 16(r1)
	mfcr	r0
	stw	r0, 8(r1)
	stdu	r1, -FRAME_SIZE(r1)
	std	r2, 24(r1)
	mfmsr	r12
	std	r12, 32(r1)		// the MSR to restore on return

	mr	r0, r10			// the call token

	// Return (in big-endian mode) to opal_return.
	bcl	20, 31, 0f
0:	mflr	r11
	addi	r11, r11, (opal_return - 0b)
	mtlr	r11

	// Enter the firmware with MSR[LE], MSR[IR], and MSR[DR] clear.
	li	r11, (MSR_LE | MSR_IR | MSR_DR)
	andc	r12, r12, r11
	mtspr	SPR_HSRR1, r12
	LOAD_ADDR r11, opal_entry_addr
	ld	r12, 0(r11)
	mtspr	SPR_HSRR0, r12
	LOAD_ADDR r11, opal_base_addr
	ld	r2, 0(r11)
	hrfid

opal_return:
	FIXUP_ENDIAN
	ld	r12, 32(r1)
	mtmsrd	r12
	isync
	ld	r2, 24(r1)
	addi	r1, r1, FRAME_SIZE
	lwz	r0, 8(r1)
	mtcr	r0
	ld	r0, 16(r1)
	mtlr	r0
	blr

	.previous

// Variables.

	.data
	.align	4

	.globl	ap_startup_addr
ap_startup_addr:
	.quad	0			// filled in at run time

	.globl	boot_params_addr
boot_params_addr:
	.quad	0

	.globl	ap_hw_id_count
ap_hw_id_count:
	.long	0

startup_mutex:
	.long	0

	.globl	ap_hw_id_table
ap_hw_id_table:
	.fill	(MAX_APS + 1), 4, 0

	.previous

// Main stack area.

	.section    ".stacks", "aw", %nobits
	.align  4

	. = . + STACKS_SIZE

	.previous
