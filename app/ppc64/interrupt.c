// SPDX-License-Identifier: GPL-2.0
//
// The C part of the PowerPC (ppc64le) exception handler. The exception
// vectors are at fixed addresses at the start of memory, so we install a
// small stub at each one that jumps to the assembler part of the handler in
// boot/ppc64/startup.S. That saves the interrupted context in a trap_regs
// struct on the stack and calls interrupt(). We don't use interrupts on this
// architecture (waiting CPUs poll), so every exception that gets here is
// reported as fatal, except for a machine check that reports an uncorrectable
// memory error, which is what we are here to find.

#include <stdbool.h>
#include <stdint.h>

#include "boot.h"

#include "cache.h"
#include "hwctrl.h"
#include "keyboard.h"
#include "screen.h"
#include "serial.h"
#include "smp.h"

#include "config.h"
#include "display.h"
#include "error.h"
#include "test.h"

#include "registers.h"

#include "interrupt.h"

//------------------------------------------------------------------------------
// Types
//------------------------------------------------------------------------------

// Match the context frame layout in boot/ppc64/startup.S.

struct trap_regs {
    uint64_t    r[32];
    uint64_t    lr;
    uint64_t    ctr;
    uint64_t    cr;
    uint64_t    xer;
    uint64_t    srr0;
    uint64_t    srr1;
    uint64_t    hsrr0;
    uint64_t    hsrr1;
    uint64_t    dar;
    uint64_t    dsisr;
    uint64_t    hdar;
    uint64_t    hdsisr;
    uint64_t    vec;
    uint64_t    pad;
};

//------------------------------------------------------------------------------
// Constants
//------------------------------------------------------------------------------

// The exception vectors occupy this range of (real) addresses. The closest
// are 0x20 bytes apart, so install a stub at every such step.

#define VECTORS_START       0x0100
#define VECTORS_END         0x1800
#define VECTOR_SPACING      0x20

// The address of the assembler part of the handler is stored here, just
// above the vectors, where the stubs can load it with an absolute address.
// This must lie within the low memory reserved by system/ppc64/fdtsetup.c.

#define HANDLER_SLOT        0x1900

// Instruction encodings for the stubs.

#define SPR_FIELD(spr)      ((((spr) & 0x1F) << 16) | (((spr) >> 5) << 11))

#define INSN_MTSPR(spr, rs) (0x7C0003A6 | ((rs) << 21) | SPR_FIELD(spr))
#define INSN_MFSPR(rt, spr) (0x7C0002A6 | ((rt) << 21) | SPR_FIELD(spr))
#define INSN_LD_ABS(rt, d)  (0xE8000000 | ((rt) << 21) | (d))   // ld rt, d(0)
#define INSN_LI(rt, value)  (0x38000000 | ((rt) << 21) | (value))
#define INSN_BLR            0x4E800020

//------------------------------------------------------------------------------
// Private Functions
//------------------------------------------------------------------------------

static const char *vector_name(uint64_t vec)
{
    switch (vec) {
      case 0x100: return "System reset";
      case 0x200: return "Machine check";
      case 0x300: return "Data storage";
      case 0x380: return "Data segment";
      case 0x400: return "Instruction storage";
      case 0x480: return "Instruction segment";
      case 0x500: return "External";
      case 0x600: return "Alignment";
      case 0x700: return "Program";
      case 0x800: return "FP unavailable";
      case 0x900: return "Decrementer";
      case 0x980: return "HV decrementer";
      case 0xC00: return "System call";
      case 0xD00: return "Trace";
      case 0xE00: return "HV data storage";
      case 0xE20: return "HV instruction storage";
      case 0xE40: return "HV emulation assist";
      case 0xE60: return "HV maintenance";
      case 0xF20: return "Vector unavailable";
      case 0xF40: return "VSX unavailable";
      case 0xF60: return "Facility unavailable";
      case 0xF80: return "HV facility unavailable";
      default:    return "Other";
    }
}

// Returns true if the exception at the given vector saves its state in the
// hypervisor save/restore registers.
static bool uses_hsrr(uint64_t vec)
{
    return vec == 0x980 || (vec >= 0xE00 && vec < 0xF00) || vec == 0xF80;
}

//------------------------------------------------------------------------------
// Public Functions
//------------------------------------------------------------------------------

// Defined in boot/ppc64/startup.S.
extern uint8_t exception_common[];

// Called by the startup code on the boot CPU, on first entry and after each
// program relocation (as the handler has then moved).
void install_exception_vectors(void)
{
    *(volatile uint64_t *)HANDLER_SLOT = (uintptr_t)exception_common;

    for (uintptr_t vec = VECTORS_START; vec < VECTORS_END; vec += VECTOR_SPACING) {
        volatile uint32_t *stub = (volatile uint32_t *)vec;

        // Pass the interrupted r1 in SPRG0, the interrupted LR in SPRG1, and
        // the vector address in r1.
        stub[0] = INSN_MTSPR(SPR_SPRG0, 1);
        stub[1] = INSN_MFSPR(1, SPR_LR);
        stub[2] = INSN_MTSPR(SPR_SPRG1, 1);
        stub[3] = INSN_LD_ABS(1, HANDLER_SLOT);
        stub[4] = INSN_MTSPR(SPR_LR, 1);
        stub[5] = INSN_LI(1, vec);
        stub[6] = INSN_BLR;
    }

    cache_sync_code_range((void *)VECTORS_START, (void *)VECTORS_END);
}

// Returns true if the given address is in the memory that the calling CPU
// currently has mapped for testing.
static bool is_under_test(uintptr_t addr)
{
    int context = test_context_index();
    for (int i = 0; i < vm_map_size[context]; i++) {
        if (addr >= (uintptr_t)vm_map[context][i].start
        &&  addr <  (uintptr_t)(vm_map[context][i].end + 1)) {
            return true;
        }
    }
    return false;
}

// Works out which address the interrupted instruction was reading or writing,
// from the instruction itself and the values in the registers. This returns
// false if it isn't a load or store that we know how to read. If the
// instruction also updates its base register, update_reg is set to that
// register's number, and to -1 otherwise.
static bool decode_access(const struct trap_regs *trap_regs, uint64_t *addr, int *update_reg)
{
    uint32_t insn = *(const uint32_t *)trap_regs->srr0;

    int opcode = insn >> 26;
    int ra     = (insn >> 16) & 0x1F;
    int rb     = (insn >> 11) & 0x1F;

    // A base register number of 0 means no base register.
    uint64_t base   = ra != 0 ? trap_regs->r[ra] : 0;
    bool     update = false;

    if (opcode == 31) {
        // The loads and stores with this opcode that add two registers to
        // make the address. Anything else with this opcode is refused: most
        // of it isn't a memory access at all. The few loads and stores left
        // out are the string ones and those that take a length, which
        // compilers don't generate and which access a variable number of
        // bytes.
        switch ((insn >> 1) & 0x3FF) {
          case 53:   // ldux
          case 55:   // lwzux
          case 119:  // lbzux
          case 311:  // lhzux
          case 373:  // lwaux
          case 375:  // lhaux
          case 567:  // lfsux
          case 631:  // lfdux
          case 181:  // stdux
          case 183:  // stwux
          case 247:  // stbux
          case 439:  // sthux
          case 695:  // stfsux
          case 759:  // stfdux
            update = true;
            break;
          case 21:   // ldx
          case 23:   // lwzx
          case 87:   // lbzx
          case 279:  // lhzx
          case 341:  // lwax
          case 343:  // lhax
          case 532:  // ldbrx
          case 534:  // lwbrx
          case 790:  // lhbrx
          case 149:  // stdx
          case 151:  // stwx
          case 215:  // stbx
          case 407:  // sthx
          case 660:  // stdbrx
          case 662:  // stwbrx
          case 918:  // sthbrx
          case 20:   // lwarx
          case 52:   // lbarx
          case 84:   // ldarx
          case 116:  // lharx
          case 276:  // lqarx
          case 150:  // stwcx.
          case 182:  // stqcx.
          case 214:  // stdcx.
          case 694:  // stbcx.
          case 726:  // sthcx.
          case 535:  // lfsx
          case 599:  // lfdx
          case 791:  // lfdpx
          case 855:  // lfiwax
          case 887:  // lfiwzx
          case 663:  // stfsx
          case 727:  // stfdx
          case 919:  // stfdpx
          case 983:  // stfiwx
          case 7:    // lvebx
          case 39:   // lvehx
          case 71:   // lvewx
          case 103:  // lvx
          case 359:  // lvxl
          case 135:  // stvebx
          case 167:  // stvehx
          case 199:  // stvewx
          case 231:  // stvx
          case 487:  // stvxl
          case 12:   // lxsiwzx
          case 76:   // lxsiwax
          case 268:  // lxvx
          case 332:  // lxvdsx
          case 333:  // lxvpx
          case 364:  // lxvwsx
          case 524:  // lxsspx
          case 588:  // lxsdx
          case 780:  // lxvw4x
          case 781:  // lxsibzx
          case 812:  // lxvh8x
          case 813:  // lxsihzx
          case 844:  // lxvd2x
          case 876:  // lxvb16x
          case 140:  // stxsiwx
          case 396:  // stxvx
          case 461:  // stxvpx
          case 652:  // stxsspx
          case 716:  // stxsdx
          case 908:  // stxvw4x
          case 909:  // stxsibx
          case 940:  // stxvh8x
          case 941:  // stxsihx
          case 972:  // stxvd2x
          case 1004: // stxvb16x
            break;
          default:
            return false;
        }
        *addr = base + trap_regs->r[rb];
    } else if (opcode >= 32 && opcode <= 55) {
        // lwz to stfdu: a register and a 16-bit offset. The odd numbered
        // ones are the forms with update, except for stmw.
        update = (opcode & 1) != 0 && opcode != 47;
        *addr  = base + (int16_t)insn;
    } else if (opcode == 58 || opcode == 62) {
        // ld, ldu, lwa, std, stdu: as above, but the bottom two bits of the
        // offset say which instruction it is.
        update = (insn & 0x3) == 1;
        *addr  = base + (int16_t)(insn & 0xFFFC);
    } else {
        return false;
    }
    *update_reg = (update && ra != 0) ? ra : -1;
    return true;
}

// If the exception is a machine check caused by reading memory that has an
// uncorrectable error, reports the error and arranges to carry on after the
// instruction that read it. The memory controller gives the CPU nothing for
// the data, so the register the instruction was loading is left as it was.
static bool handle_memory_error(struct trap_regs *trap_regs)
{
    if (trap_regs->vec != 0x200) {
        return false;
    }
    // The interrupted code must have been in a state it can be returned to.
    if ((trap_regs->srr1 & (SRR1_MC_LOADSTORE | MSR_RI)) != (SRR1_MC_LOADSTORE | MSR_RI)
    ||  (trap_regs->dsisr & DSISR_MC_UE) == 0) {
        return false;
    }
    // It must also have been our own code, not the firmware's, which runs
    // with its own idea of what the registers hold.
    if (trap_regs->srr0 < (uintptr_t)_start || trap_regs->srr0 >= (uintptr_t)_end) {
        return false;
    }
    // The CPU doesn't give us the address of the memory for this kind of
    // machine check (DAR is not set), so work it out from the instruction.
    uint64_t addr;
    int update_reg;
    if (!decode_access(trap_regs, &addr, &update_reg)) {
        return false;
    }
    // Only carry on from an error in the memory being tested. An error
    // anywhere else has corrupted the program's own data, and may have been
    // found while this CPU held the locks that reporting it needs.
    if (!is_under_test(addr)) {
        return false;
    }
    // This is the address of the first byte the instruction accesses. A
    // vector load reads 16 bytes or more, and the error may be anywhere in
    // them: the CPU doesn't say where.
    uecc_error(addr);

    // Carry on after the instruction, which for a store means that nothing
    // was stored. (Whether a store is ever reported like this, rather than
    // later and not as a load or store, isn't known; the latter is not
    // handled here and stops the program.) An instruction that takes an
    // exception changes nothing, so if it also updates its base register,
    // make that update here. Without it, a loop that steps through memory with such
    // instructions would use the same address on every remaining iteration.
    if (update_reg >= 0) {
        trap_regs->r[update_reg] = addr;
    }
    trap_regs->srr0 += 4;
    return true;
}

void interrupt(struct trap_regs *trap_regs)
{
    if (handle_memory_error(trap_regs)) {
        return;
    }

    // Don't wait for the error mutex: it may be held by a stopped CPU, or by
    // this very CPU if the interrupt was taken inside the error reporting path.
    // Never released: holding the UI lock keeps NUMA teams off the dump.
    spin_trylock(error_mutex);
    spin_trylock(ui_mutex);

    bool hv = uses_hsrr(trap_regs->vec);
    uint64_t pc    = hv ? trap_regs->hsrr0  : trap_regs->srr0;
    uint64_t msr   = hv ? trap_regs->hsrr1  : trap_regs->srr1;
    uint64_t dar   = hv ? trap_regs->hdar   : trap_regs->dar;
    uint64_t dsisr = hv ? trap_regs->hdsisr : trap_regs->dsisr;

    clear_message_area();

    display_pinned_message(0, 0, "Unexpected exception on CPU %i", smp_my_cpu_num());
    display_pinned_message(2, 0, "Type: %s (%x)", vector_name(trap_regs->vec), (uintptr_t)trap_regs->vec);
    display_pinned_message(3, 0, "  PC: %016x", (uintptr_t)pc);
    display_pinned_message(4, 0, " MSR: %016x", (uintptr_t)msr);
    display_pinned_message(5, 0, " DAR: %016x", (uintptr_t)dar);
    display_pinned_message(6, 0, "DSISR %016x", (uintptr_t)dsisr);
    display_pinned_message(7, 0, "  CR: %016x", (uintptr_t)trap_regs->cr);
    display_pinned_message(8, 0, " CTR: %016x", (uintptr_t)trap_regs->ctr);

    display_pinned_message(3, 25,  "LR: %016x", (uintptr_t)trap_regs->lr);
    display_pinned_message(4, 25,  "R1: %016x", (uintptr_t)trap_regs->r[1]);
    display_pinned_message(5, 25,  "R2: %016x", (uintptr_t)trap_regs->r[2]);
    display_pinned_message(6, 25,  "R3: %016x", (uintptr_t)trap_regs->r[3]);
    display_pinned_message(7, 25,  "R4: %016x", (uintptr_t)trap_regs->r[4]);
    display_pinned_message(8, 25,  "R5: %016x", (uintptr_t)trap_regs->r[5]);
    display_pinned_message(9, 25,  "R6: %016x", (uintptr_t)trap_regs->r[6]);
    display_pinned_message(10, 25, "R7: %016x", (uintptr_t)trap_regs->r[7]);
    display_pinned_message(11, 25, "R8: %016x", (uintptr_t)trap_regs->r[8]);
    display_pinned_message(12, 25, "R9: %016x", (uintptr_t)trap_regs->r[9]);
    display_pinned_message(13, 25, "R0: %016x", (uintptr_t)trap_regs->r[0]);

    if (trap_regs->vec == 0x200) {
        // The usual cause, given what we are doing. DAR is only meaningful
        // if the fault was detected on a data access.
        display_pinned_message(10, 0, "Hardware fault, possibly");
        display_pinned_message(11, 0, "uncorrectable memory");
        display_pinned_message(12, 0, "error near DAR");
    }

    display_pinned_message(0, 50, "Stack:");
    for (int i = 0; i < 12; i++) {
        uintptr_t addr = trap_regs->r[1] + sizeof(uint64_t)*(11 - i);
        uint64_t data = *(uint64_t *)addr;
        display_pinned_message(1 + i, 50, "%012x %016x", addr, (uintptr_t)data);
    }

    clear_screen_region(ROW_FOOTER, 0, ROW_FOOTER, SCREEN_WIDTH - 1);
    prints(ROW_FOOTER, 0, "Press any key to reboot...");

    // The firmware console may be the only display, and nothing else will
    // update it now.
    if (enable_tty || enable_tty_log) {
        tty_full_redraw();
    }

    while (get_key() == 0) { }
    reboot();
}
