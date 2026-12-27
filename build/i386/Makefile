AS ?= as -32
CC ?= gcc
LD ?= ld
OBJCOPY ?= objcopy

GIT ?= git

ifeq ($(GIT),none)
  GIT_AVAILABLE = false
else
  GIT_AVAILABLE = true
endif

CFLAGS = -std=gnu11 -Wall -Wextra -Wshadow -m32 -march=i386 -DARCH_BITS=32 \
         -fpic -fno-builtin -ffreestanding -fomit-frame-pointer -fno-stack-protector -fvisibility=hidden \
         -fexcess-precision=standard -include compat/insn.h

OPT_SMALL = -Os
OPT_FAST  = -O3

# The linker scripts are shared with the i586 build.

LDS_DIR = ../i586/ldscripts
MS_LDS  = $(LDS_DIR)/memtest_shared.lds

# The lite build (make lite, lite-dos, lite-floppy) leaves out what a 386 or 486 machine
# can't have: USB, SPD and SMBus, ACPI, EFI setup, graphics modes, the IMC and the DIMM
# decoder. compat/stubs.c stands in for them, noefi.h drops the code left in shared files.

ifdef LITE
  O = lite/
  S = _lite
  CFLAGS += -include compat/noefi.h -Wno-type-limits
endif

LITE_OMIT = boot/efisetup.o \
            app/dimm_err.o \
            $(IMC_OBJS) \
            system/acpi.o \
            system/ehci.o \
            system/fat32.o \
            system/font.o \
            system/ohci.o \
            system/spd.o \
            system/uhci.o \
            system/usbhcd.o \
            system/usbmsd.o \
            system/xhci.o \
            system/x86/i2c.o \
            system/x86/memctrl.o

INC_DIRS = -I../../boot -I../../system -I../../system/imc -I../../system/x86 -I../../lib -I../../tests -I../../app -Iapp

SYS_OBJS = system/acpi.o \
           system/cpulocal.o \
           system/ehci.o \
           system/fat32.o \
           system/font.o \
           system/heap.o \
           system/hwquirks.o \
           system/keyboard.o \
           system/ohci.o \
           system/pci.o \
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
           system/x86/cpuid.o \
           system/x86/cpuinfo.o \
           system/x86/hwctrl.o \
           system/x86/i2c.o \
           system/x86/membw.o \
           system/x86/memctrl.o \
           system/x86/simd.o \
           system/x86/temperature.o \
           system/x86/vmem.o

IMC_SRCS = $(wildcard ../../system/imc/x86/*.c)
IMC_OBJS = $(subst ../../,,$(IMC_SRCS:.c=.o))

LIB_OBJS = lib/barrier.o \
           lib/libgcc.o \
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
           tests/mov_inv_walk1.o \
           tests/own_addr.o \
           tests/rowhammer.o \
           tests/test_helper.o \
           tests/tests.o

APP_OBJS = app/badram.o \
           app/config.o \
           app/dimm_err.o \
           app/display.o \
           app/error.o \
           app/main.o \
           app/reports.o \
           app/x86/interrupt.o

OBJS = boot/x86/startup.o boot/x86/insn.o boot/efisetup.o $(SYS_OBJS) $(IMC_OBJS) $(LIB_OBJS) $(TST_OBJS) $(APP_OBJS)

ifdef LITE
  OBJS := $(filter-out $(LITE_OMIT),$(OBJS)) lib/stubs.o
endif

OBJS := $(addprefix $(O),$(OBJS))

all: mt86plus$(S)

lite:
	$(MAKE) LITE=1 mt86plus_lite

lite-dos:
	$(MAKE) LITE=1 mt86plus_lite.exe

lite-floppy:
	$(MAKE) LITE=1 floppy_lite.img

-include $(OBJS:.o=.d)

boot/x86/header.o : ../../boot/sbat_csv.h

# compat/ makes the instructions a 386 or 486 may lack safe to use: insn.inc turns
# them into calls to insn.S, and libgcc.c provides what gcc can't inline for a 386.

$(O)boot/x86/startup.o: ../../boot/x86/startup32.S ../../boot/boot.h
	@mkdir -p $(@D)
	$(CC) -m32 -x assembler-with-cpp -c -I../../boot -include compat/insn.inc -o $@ $<

$(O)boot/x86/insn.o: compat/insn.S
	@mkdir -p $(@D)
	$(CC) -m32 -x assembler-with-cpp -c -o $@ $<

$(O)lib/libgcc.o $(O)lib/stubs.o: $(O)lib/%.o: compat/%.c
	@mkdir -p $(@D)
	$(CC) -c $(CFLAGS) $(OPT_SMALL) $(INC_DIRS) -o $@ $< -MMD -MP -MT $@ -MF $(@:.o=.d)

$(OBJS): compat/insn.h compat/insn.inc

boot/%.o: ../../boot/%.S ../../boot/boot.h app/build_version.h
	@mkdir -p $(@D)
	$(CC) -m32 -x assembler-with-cpp -c -I../../boot -Iapp -o $@ $<

$(O)boot/efisetup.o: ../../boot/efisetup.c
	@mkdir -p $(@D)
	$(CC) -c $(CFLAGS) $(OPT_SMALL) $(INC_DIRS) -o $@ $< -MMD -MP -MT $@ -MF $(@:.o=.d)

$(O)system/reloc.o: ../../system/reloc32.c
	@mkdir -p $(@D)
	$(CC) -c $(CFLAGS) -fno-strict-aliasing $(OPT_SMALL) $(INC_DIRS) -o $@ $< -MMD -MP -MT $@ -MF $(@:.o=.d)

$(O)system/rtc.o: app/build_version.h

$(O)system/%.o: ../../system/%.c
	@mkdir -p $(@D)
	$(CC) -c $(CFLAGS) $(OPT_SMALL) $(INC_DIRS) -o $@ $< -MMD -MP -MT $@ -MF $(@:.o=.d)

$(O)system/imc/x86/%.o: ../../system/imc/x86/%.c
	@mkdir -p $(@D)
	$(CC) -c $(CFLAGS) $(OPT_SMALL) $(INC_DIRS) -o $@ $< -MMD -MP -MT $@ -MF $(@:.o=.d)

$(O)system/x86/%.o: ../../system/x86/%.c
	@mkdir -p $(@D)
	$(CC) -c $(CFLAGS) $(OPT_SMALL)  $(INC_DIRS) -o $@ $< -MMD -MP -MT $@ -MF $(@:.o=.d)

$(O)lib/%.o: ../../lib/%.c
	@mkdir -p $(@D)
	$(CC) -c $(CFLAGS) $(OPT_SMALL) $(INC_DIRS) -o $@ $< -MMD -MP -MT $@ -MF $(@:.o=.d)

$(O)tests/%.o: CFLAGS += -Werror=stack-usage=1024
$(O)tests/%.o: ../../tests/%.c
	@mkdir -p $(@D)
	$(CC) -c $(CFLAGS) $(OPT_FAST) $(INC_DIRS) -o $@ $< -MMD -MP -MT $@ -MF $(@:.o=.d)

$(O)app/main.o: CFLAGS += -Werror=stack-usage=8192
$(O)app/%.o: ../../app/%.c app/build_version.h
	@mkdir -p $(@D)
	$(CC) -c $(CFLAGS) $(OPT_SMALL) $(INC_DIRS) -o $@ $< -MMD -MP -MT $@ -MF $(@:.o=.d)

$(O)app/x86/%.o: ../../app/x86/%.c app/build_version.h
	@mkdir -p $(@D)
	$(CC) -c $(CFLAGS) $(OPT_SMALL) $(INC_DIRS) -o $@ $< -MMD -MP -MT $@ -MF $(@:.o=.d)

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

$(O)memtest_shared: $(OBJS) $(MS_LDS) Makefile
	$(LD) --warn-common -static -T $(MS_LDS) -o $@ $(OBJS) && \
	$(LD) -shared -Bsymbolic -T $(MS_LDS) -o $@ $(OBJS)

$(O)memtest_shared.bin: $(O)memtest_shared
	$(OBJCOPY) -O binary -R .eh_frame -R .comment $< $@

# Build the PE/EFI binary with W^X sections
# The flat binary is split at the _etext_ro boundary (page-aligned in
# memtest_shared.lds) into an RX half (.text) and an RW half (.data)
# Both are then used by ld as raw binary inputs. The EFI linker script
# push them into separate PE sections via filename match

mt86plus$(S): $(O)memtest_shared.bin boot/x86/header.o $(LDS_DIR)/memtest_efi.lds
	$(eval SIZES=$(shell size -B -d $(O)memtest_shared | grep memtest_shared))
	$(eval SPLIT=$(shell nm -t d $(O)memtest_shared | awk '/ _etext_ro$$/{print $$1+0}'))
	dd if=$< of=$(O)memtest_text.bin bs=$(SPLIT) count=1 2>/dev/null
	dd if=$< of=$(O)memtest_data.bin bs=$(SPLIT) skip=1 2>/dev/null
	$(LD) --defsym=_bss_size=$(word 3,$(SIZES)) -T $(LDS_DIR)/memtest_efi.lds boot/x86/header.o -b binary $(O)memtest_text.bin $(O)memtest_data.bin -o $@

# MS-DOS executable: the real-mode loader stub (boot/x86/dos.S) followed by mt86plus.

mt86plus$(S).exe: mt86plus$(S) boot/x86/dos.o $(LDS_DIR)/memtest_dos.lds
	$(LD) -T $(LDS_DIR)/memtest_dos.lds boot/x86/dos.o -b binary $< -o $@

dos: mt86plus$(S).exe

floppy$(S).img: mt86plus$(S)
	dd if=/dev/zero of=$@ bs=1474560 count=1
	dd if=$< of=$@ bs=1474560 conv=notrunc

clean:
	rm -rf boot system lib tests app lite *.img memtest* mt86plus mt86plus_lite mt86plus*.exe
