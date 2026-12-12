# Optional netconsole, shared by every architecture Makefile.
.DEFAULT_GOAL := all
NETWORK ?= 0
NET_RX ?= 0
NET_DRIVERS ?=
NET_DRIVERS_DIAGS ?=
ifneq ($(filter $(NETWORK),0 1),$(NETWORK))
  $(error NETWORK must be 0 or 1)
endif
ifneq ($(filter $(NET_RX),0 1),$(NET_RX))
  $(error NET_RX must be 0 or 1)
endif
ifeq ($(NETWORK),1)
  ifeq ($(filter $(NET_ARCH),i586 x86_64 aarch64 loongarch64),)
    $(error NETWORK=1 currently requires i586, x86_64, aarch64 or loongarch64)
  endif
endif
NET_AVAILABLE_DRIVERS := intel realtek skge sky2 tg3 bnxt intelx marvell
ifneq ($(filter-out $(NET_AVAILABLE_DRIVERS),$(NET_DRIVERS)),)
  $(error Unavailable NET_DRIVERS: $(filter-out $(NET_AVAILABLE_DRIVERS),$(NET_DRIVERS)))
endif
ifneq ($(filter-out $(NET_AVAILABLE_DRIVERS),$(NET_DRIVERS_DIAGS)),)
  $(error Unavailable NET_DRIVERS_DIAGS: $(filter-out $(NET_AVAILABLE_DRIVERS),$(NET_DRIVERS_DIAGS)))
endif
ifneq ($(filter-out $(NET_DRIVERS),$(NET_DRIVERS_DIAGS)),)
  $(error NET_DRIVERS_DIAGS must be a subset of NET_DRIVERS: $(filter-out $(NET_DRIVERS),$(NET_DRIVERS_DIAGS)))
endif
ifeq ($(NETWORK),1)
  ifeq ($(NET_RX),0)
    ifneq ($(filter bnxt,$(NET_DRIVERS) $(NET_DRIVERS_DIAGS)),)
      $(error bnxt requires NET_RX=1)
    endif
  endif
endif
NET_OBJS :=
IPXE_COMPAT_OBJS :=
ifeq ($(NETWORK),1)
  NET_OBJS += system/net/pci.o system/net/registry.o system/net/memory.o system/net/core.o system/net/config.o system/net/dma.o system/net/mmio.o \
              system/net/ethernet.o system/net/arp.o system/net/ipv4.o system/net/udp.o system/net/netconsole.o system/net/console.o system/net/drivers/memtest_common.o
  IPXE_COMPAT_OBJS += system/net/ipxe/ipxe_compat.o
  ifneq ($(filter intel,$(NET_DRIVERS)),)
    NET_OBJS += system/net/drivers/intel/intel_memtest.o
    IPXE_COMPAT_OBJS += system/net/ipxe/ipxe_compat.o
  endif
  ifneq ($(filter realtek,$(NET_DRIVERS)),)
    NET_OBJS += system/net/drivers/realtek/realtek_memtest.o system/net/eeprom.o system/net/phy.o system/net/ipxe/mii.o
    IPXE_COMPAT_OBJS += system/net/ipxe/ipxe_compat.o
  endif
  ifneq ($(filter skge,$(NET_DRIVERS)),)
    NET_OBJS += system/net/drivers/skge/skge_memtest.o
    IPXE_COMPAT_OBJS += system/net/ipxe/ipxe_compat.o
  endif
  ifneq ($(filter sky2,$(NET_DRIVERS)),)
    NET_OBJS += system/net/drivers/sky2/sky2_memtest.o
    IPXE_COMPAT_OBJS += system/net/ipxe/ipxe_compat.o
  endif
  ifneq ($(filter tg3,$(NET_DRIVERS)),)
    NET_OBJS += system/net/drivers/tg3/tg3_memtest.o
    IPXE_COMPAT_OBJS += system/net/ipxe/ipxe_compat.o
  endif
  ifneq ($(filter bnxt,$(NET_DRIVERS)),)
    NET_OBJS += system/net/drivers/bnxt/bnxt_memtest.o
    IPXE_COMPAT_OBJS += system/net/ipxe/ipxe_compat.o
  endif
  ifneq ($(filter intelx,$(NET_DRIVERS)),)
    NET_OBJS += system/net/drivers/intelx/intelx_memtest.o
    IPXE_COMPAT_OBJS += system/net/ipxe/ipxe_compat.o
  endif
  ifneq ($(filter marvell,$(NET_DRIVERS)),)
    NET_OBJS += system/net/drivers/marvell/marvell_memtest.o
    IPXE_COMPAT_OBJS += system/net/ipxe/ipxe_compat.o
  endif
  NET_OBJS += $(sort $(IPXE_COMPAT_OBJS))
endif
INC_DIRS += -I. -I../../system/net -I../../system/net/ipxe
CFLAGS += -include network_config.h
ifneq ($(filter aarch64 loongarch64,$(NET_ARCH)),)
  NET_CFLAGS += -mstrict-align
endif

# Generate before Make caches prerequisite timestamps (including included .d
# files). Recipe-only generation can miss driver switches in the same run.
NET_CONFIG_RESULT := $(shell sh ../gen-network-config.sh $(NETWORK) "$(sort $(NET_DRIVERS))" "$(sort $(NET_DRIVERS_DIAGS))" "$(NET_RX)" && printf ok)
ifneq ($(lastword $(NET_CONFIG_RESULT)),ok)
  $(error Failed to generate networking configuration)
endif
# Coarse filesystem/older Make timestamp resolution must not hide a switch.
NET_CONFIG_DEPS := network_config.h network_drivers.h
NET_CONFIG_IMAGES := memtest_shared memtest_shared.bin memtest.debug mt86plus \
                     esp.img memtest.iso grub-esp.img grub-memtest.iso
ifneq ($(filter i586 x86_64,$(NET_ARCH)),)
  NET_CONFIG_IMAGES += memtest.mbr floppy.img
endif
ifneq ($(filter changed,$(NET_CONFIG_RESULT)),)
  NET_CONFIG_DEPS += network-config-changed
endif
.PHONY: network-config-changed
network-config-changed:

network_config.h: ../network.mk ../gen-network-config.sh
	@sh ../gen-network-config.sh $(NETWORK) "$(sort $(NET_DRIVERS))" "$(sort $(NET_DRIVERS_DIAGS))" "$(NET_RX)"

# The generator writes both files; serialize the second target so parallel
# make cannot run two generators over the same .tmp files.
network_drivers.h: network_config.h
	@test -f $@

-include $(NET_OBJS:.o=.d)

system/net/%.o: ../../system/net/%.c network_config.h
	@mkdir -p $(@D)
	$(CC) -c $(CFLAGS) $(NET_CFLAGS) $(OPT_SMALL) $(INC_DIRS) -o $@ $< -MMD -MP -MT $@ -MF $(@:.o=.d)
