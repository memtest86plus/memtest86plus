# Default to the cross toolchain when not building on a PowerPC 64-bit host.
# A big-endian (ppc64) host's own toolchain can build the little-endian image.
# Overridable from the command line (make CC=... LD=... OBJCOPY=...).
ifneq ($(filter ppc64le ppc64,$(shell uname -m)),)
  CC = gcc
  LD = ld
  OBJCOPY = objcopy
else
  CC = powerpc64le-linux-gnu-gcc
  LD = powerpc64le-linux-gnu-ld
  OBJCOPY = powerpc64le-linux-gnu-objcopy
endif

GIT ?= git

ifeq ($(GIT),none)
  GIT_AVAILABLE = false
else
  GIT_AVAILABLE = true
endif

# r13 holds the CPU number (see boot/ppc64/startup.S), so the compiler must
# not use it. It must not use the vector registers either: they are left to
# the test kernels that are written with vector instructions.
ARCH_FLAGS = -mcpu=power8 -mtune=power9 -mlittle-endian -mabi=elfv2

CFLAGS = -std=gnu11 -Wall -Wextra -Wshadow $(ARCH_FLAGS) -DARCH_BITS=64 \
         -fpic -fno-builtin -ffreestanding -fomit-frame-pointer -fno-stack-protector -fvisibility=hidden \
         -mno-altivec -mno-vsx -ffixed-r13 -fno-delete-null-pointer-checks -fno-asynchronous-unwind-tables

# Keep the compiler's <limits.h> from including the C library's one. A
# big-endian host's C library may not have the headers for the ABI we build
# for, and we don't use anything from it.
CFLAGS += -D_LIBC_LIMITS_H_

ASFLAGS = $(ARCH_FLAGS) -Wa,-mregnames

# The image is a single read-write-execute segment (see the linker script);
# newer versions of ld warn about that unless told not to.
LDFLAGS = -z max-page-size=4096 \
          $(shell $(LD) --help 2>/dev/null | grep -q -e --no-warn-rwx-segments && echo --no-warn-rwx-segments)

ifeq ($(DEBUG), 1)
  CFLAGS+=-ggdb3 -DDEBUG_GDB
  OPT_SMALL=-Og
  OPT_FAST=-Og
else
  OPT_SMALL=-Os
  OPT_FAST=-O3
endif

MS_LDS=ldscripts/memtest_shared.lds

INC_DIRS = -I../../boot -I../../system -I ../../system/imc -I../../system/ppc64 -I../../lib -I../../tests -I../../app -Iapp

SYS_OBJS = system/acpi.o \
           system/cpulocal.o \
           system/ehci.o \
           system/fat32.o \
           system/font.o \
           system/heap.o \
           system/hwquirks.o \
           system/keyboard.o \
           system/ohci.o \
           system/pmem.o \
           system/reloc.o \
           system/rtc.o \
           system/screen.o \
           system/serial.o \
           system/smbios.o \
           system/spd.o \
           system/smp.o \
           system/timers.o \
           system/uhci.o \
           system/usbhcd.o \
           system/usbmsd.o \
           system/xhci.o \
           system/ppc64/ast.o \
           system/ppc64/i2c.o \
           system/ppc64/cpuid.o \
           system/ppc64/cpuinfo.o \
           system/ppc64/fdt.o \
           system/ppc64/fdtsetup.o \
           system/ppc64/gfx.o \
           system/ppc64/hwctrl.o \
           system/ppc64/memctrl.o \
           system/ppc64/mmu.o \
           system/ppc64/opal.o \
           system/ppc64/pci.o \
           system/ppc64/simd.o \
           system/ppc64/temperature.o \
           system/ppc64/vmem.o

LIB_OBJS = lib/barrier.o \
           lib/print.o \
           lib/read.o \
           lib/string.o \
           lib/unistd.o

TST_OBJS = tests/addr_walk1.o \
           tests/bit_fade.o \
           tests/block_move.o \
           tests/bus_stress.o \
           tests/modulo_n.o \
           tests/mov_inv_fixed.o \
           tests/mov_inv_rng.o \
           tests/vec_prsg.o \
           tests/ppc64/vec_prsg_vsx.o \
           tests/mov_inv_walk1.o \
           tests/own_addr.o \
           tests/rowhammer.o \
           tests/test_helper.o \
           tests/tests.o

APP_OBJS = app/badram.o \
           app/config.o \
           app/display.o \
           app/error.o \
           app/main.o \
           app/reports.o \
           app/ppc64/interrupt.o

# boot/startup.o must be first: the image entry point is the start of the image.
OBJS = boot/startup.o $(SYS_OBJS) $(LIB_OBJS) $(TST_OBJS) $(APP_OBJS)

all: mt86plus

debug: memtest.debug

-include $(subst .o,.d,$(SYS_OBJS))
-include $(subst .o,.d,$(LIB_OBJS))
-include $(subst .o,.d,$(TST_OBJS))
-include $(subst .o,.d,$(APP_OBJS))

boot/startup.o: ../../boot/ppc64/startup.S ../../boot/boot.h ../../system/ppc64/registers.h
	@mkdir -p boot
	$(CC) -x assembler-with-cpp -c $(ASFLAGS) -I../../boot -I../../system/ppc64 -o $@ $<

system/reloc.o: ../../system/reloc64.c
	@mkdir -p system
	$(CC) -c $(CFLAGS) -fno-strict-aliasing $(OPT_SMALL)  $(INC_DIRS)  -o $@ $< -MMD -MP -MT $@ -MF $(@:.o=.d)

system/rtc.o: app/build_version.h

system/%.o: ../../system/%.c
	@mkdir -p system
	$(CC) -c $(CFLAGS) $(OPT_SMALL)  $(INC_DIRS)  -o $@ $< -MMD -MP -MT $@ -MF $(@:.o=.d)

system/ppc64/%.o: ../../system/ppc64/%.c
	@mkdir -p system/ppc64/
	$(CC) -c $(CFLAGS) $(OPT_SMALL)  $(INC_DIRS)  -o $@ $< -MMD -MP -MT $@ -MF $(@:.o=.d)

lib/%.o: ../../lib/%.c
	@mkdir -p lib
	$(CC) -c $(CFLAGS) $(OPT_SMALL)  $(INC_DIRS)  -o $@ $< -MMD -MP -MT $@ -MF $(@:.o=.d)

tests/%.o: CFLAGS += -Werror=stack-usage=1024
tests/%.o: ../../tests/%.c
	@mkdir -p tests
	$(CC) -c $(CFLAGS) $(OPT_FAST) $(INC_DIRS)  -o $@ $< -MMD -MP -MT $@ -MF $(@:.o=.d)

tests/ppc64/%.o: ../../tests/ppc64/%.c
	@mkdir -p tests/ppc64
	$(CC) -c $(CFLAGS) $(OPT_FAST) $(INC_DIRS)  -o $@ $< -MMD -MP -MT $@ -MF $(@:.o=.d)

app/main.o: CFLAGS += -Werror=stack-usage=8192
app/%.o: ../../app/%.c app/build_version.h
	@mkdir -p app
	$(CC) -c $(CFLAGS) $(OPT_SMALL)  $(INC_DIRS)  -o $@ $< -MMD -MP -MT $@ -MF $(@:.o=.d)

app/ppc64/%.o: ../../app/ppc64/%.c app/build_version.h
	@mkdir -p app/ppc64
	$(CC) -c $(CFLAGS) $(OPT_SMALL)  $(INC_DIRS)  -o $@ $< -MMD -MP -MT $@ -MF $(@:.o=.d)

app/build_version.h: FORCE
	@mkdir -p app
	@( \
	  cp -f ../../app/version.h $@.tmp; \
	  if $(GIT_AVAILABLE) && test -d ../../.git ; then \
	    hash=`git rev-parse HEAD | cut -c1-7`; \
	    sed -i 's/GIT_HASH\s\".*"/GIT_HASH "'$$hash'"/' $@.tmp; \
	    bdate=`TZ=UTC git log -1 --format=%cd --date=format-local:'%Y-%m-%d %H:%M:%S'`; \
	    sed -i 's/BUILD_DATETIME\s".*"/BUILD_DATETIME "'"$$bdate"'"/' $@.tmp; \
	  else \
	    sed -i 's/GIT_HASH\s\".*"/GIT_HASH "unknown"/' $@.tmp; \
	  fi; \
	  cmp $@ $@.tmp 2>/dev/null || cp -f $@.tmp $@; \
	  rm -f $@.tmp; \
	)

FORCE:

# Link it statically once so I know I don't have undefined symbols and
# then link it dynamically so I have full relocation information.

memtest_shared: $(OBJS) $(MS_LDS) Makefile
	$(LD) $(LDFLAGS) --warn-common -static -T $(MS_LDS) -o $@ $(OBJS) && \
	$(LD) $(LDFLAGS) -shared -Bsymbolic -T $(MS_LDS) -o $@ $(OBJS)

memtest.debug: memtest_shared
	$(OBJCOPY) --only-keep-debug memtest_shared memtest.debug

# The bootable image is a plain ELF file, which can be loaded by kexec (e.g.
# from the Petitboot bootloader) or directly by the OPAL firmware (skiboot).

mt86plus: memtest_shared
	$(OBJCOPY) --strip-all -R .comment $< $@

# OpenPOWER machines have no boot sector to put a boot loader in. Their boot
# loader, Petitboot, is part of the firmware, and looks on every disk it finds
# for a boot loader configuration. So all a bootable image needs is the program
# and a configuration file that names it. An ISO image does for a CD, for a USB
# stick (written to the whole device), and for a BMC's virtual media.

memtest.iso: mt86plus ../../grub/petitboot.cfg
	@rm -rf iso
	@mkdir -p iso/boot/grub
	cp mt86plus iso/boot/mt86plus
	cp ../../grub/petitboot.cfg iso/boot/grub/grub.cfg
	xorrisofs -pad -R -J -volid MT86PLUS_PPC64LE -o ./memtest.iso ./iso

iso: memtest.iso

clean:
	rm -rf boot system lib tests app memtest* mt86plus iso *.iso
