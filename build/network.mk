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
NET_AVAILABLE_DRIVERS :=
ifneq ($(filter-out $(NET_AVAILABLE_DRIVERS),$(NET_DRIVERS)),)
  $(error Unavailable NET_DRIVERS: $(filter-out $(NET_AVAILABLE_DRIVERS),$(NET_DRIVERS)))
endif
NET_OBJS :=
ifeq ($(NETWORK),1)
  NET_OBJS += system/net/pci.o system/net/registry.o system/net/memory.o system/net/core.o system/net/config.o system/net/dma.o system/net/mmio.o \
              system/net/ethernet.o system/net/arp.o system/net/ipv4.o system/net/udp.o
endif
INC_DIRS += -I. -I../../system/net
CFLAGS += -include network_config.h
ifneq ($(filter aarch64 loongarch64,$(NET_ARCH)),)
  NET_CFLAGS += -mstrict-align
endif

.PHONY: network-config-force
network_config.h: network-config-force ../network.mk ../gen-network-config.sh
	@sh ../gen-network-config.sh $(NETWORK) "$(sort $(NET_DRIVERS))" "$(sort $(NET_DRIVERS_DIAGS))" "$(NET_RX)"

-include $(NET_OBJS:.o=.d)

system/net/%.o: ../../system/net/%.c network_config.h
	@mkdir -p $(@D)
	$(CC) -c $(CFLAGS) $(NET_CFLAGS) $(OPT_SMALL) $(INC_DIRS) -o $@ $< -MMD -MP -MT $@ -MF $(@:.o=.d)

network_drivers.h: network_config.h
	@test -f $@
