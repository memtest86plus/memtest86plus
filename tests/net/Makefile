CC ?= cc
.DEFAULT_GOAL := all
CFLAGS ?= -O1 -g
CFLAGS += -std=gnu11 -Wall -Wextra -Werror -Wshadow -fno-builtin -DNET_HOSTED -DCONFIG_NETWORKING=1 -DCONFIG_NET_DIAGS=1 -include test_rx.h
CPPFLAGS += -iquote ../../system/net -I../../system/net -I../../system/net/ipxe -I.
DRIVER_INCLUDES := -I../../lib
TESTS := test_pci test_resources test_dma test_mmio test_config test_config_rxless test_packets test_mtlog test_netconsole test_compat test_intel test_intel_rxless test_lifecycle test_terminal test_realtek test_realtek_rxless test_skge test_skge_rxless test_sky2 test_sky2_rxless test_tg3 test_tg3_rxless test_bnxt test_bnxt_rxless test_intelx test_intelx_rxless test_marvell test_marvell_rxless test_screen
.PHONY: all check clean sanitize
# Rebuild fixtures that include production source when those files change.
$(TESTS): .generated/production.stamp
.generated/production.stamp: $(wildcard ../../system/net/*.c ../../system/net/*.h ../../system/net/drivers/*/*.c ../../system/net/drivers/*/*.h ../../system/net/ipxe/*.c ../../system/net/ipxe/*.h) test_support.h test_rx.h
	@mkdir -p $(@D)
	@touch $@

# The compat fixtures provide their own malloc(), which cannot be interposed
# by ASan. Run ASan only for fixtures that use the host allocator, and UBSan
# for the full suite.
ASAN_TESTS := test_pci test_resources test_dma test_mmio test_config test_config_rxless test_packets test_mtlog test_netconsole test_lifecycle test_terminal test_screen
sanitize:
	$(MAKE) clean
	$(MAKE) check CFLAGS="-O1 -g -std=gnu11 -Wall -Wextra -Werror -Wshadow -fno-builtin -DNET_HOSTED -DCONFIG_NETWORKING=1 -DCONFIG_NET_DIAGS=1 -include test_rx.h -fsanitize=undefined -fno-omit-frame-pointer"
	$(MAKE) clean
	$(MAKE) check CFLAGS="-O1 -g -std=gnu11 -Wall -Wextra -Werror -Wshadow -fno-builtin -DNET_HOSTED -DCONFIG_NETWORKING=1 -DCONFIG_NET_DIAGS=1 -include test_rx.h -fsanitize=address,undefined -fno-omit-frame-pointer" TESTS="$(ASAN_TESTS)"
all: $(TESTS)
check: all
	@set -e; for test in $(TESTS); do ./$$test; done
clean:
	rm -f $(TESTS) *.o *.d
	rm -rf .generated

test_pci: test_pci.c ../../system/net/pci.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(filter %.c,$^) -o $@

test_resources: test_resources.c ../../system/net/pci.c ../../system/net/memory.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(filter %.c,$^) -o $@

test_dma: test_dma.c ../../system/net/dma.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(filter %.c,$^) -o $@

test_compat: test_compat.c ../../system/net/dma.c ../../system/net/ipxe/ipxe_compat.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(DRIVER_INCLUDES) -ffunction-sections -fdata-sections $(filter %.c,$^) $(DEAD_STRIP) -o $@

test_mmio: test_mmio.c ../../system/net/mmio.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(filter %.c,$^) -o $@

test_config: test_config.c ../../system/net/config.c ../../system/net/ethernet.c ../../lib/parse.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -ffunction-sections -fdata-sections $(filter %.c,$^) $(DEAD_STRIP) -o $@

test_config_rxless: test_config_rxless.c ../../system/net/config.c ../../system/net/ethernet.c ../../lib/parse.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -DCONFIG_NET_RX=0 -ffunction-sections -fdata-sections $(filter %.c,$^) $(DEAD_STRIP) -o $@

test_packets: test_packets.c ../../system/net/ethernet.c ../../system/net/arp.c ../../system/net/ipv4.c ../../system/net/udp.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(filter %.c,$^) -o $@

REPORT_INCLUDES := -iquote ../../boot -iquote ../../system -iquote ../../system/x86 -iquote ../../lib -iquote ../../tests -iquote ../../app -iquote .generated
test_mtlog: test_mtlog.c ../../app/reports.c .generated/build_version.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(REPORT_INCLUDES) -DARCH_BITS=64 -fno-builtin -ffunction-sections -fdata-sections test_mtlog.c $(DEAD_STRIP) -o $@
test_netconsole: test_netconsole.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $^ -o $@
# Darwin and ELF linkers both discard unrelated code from these fixtures.
ifeq ($(shell uname -s),Darwin)
DEAD_STRIP := -Wl,-dead_strip
else
DEAD_STRIP := -Wl,--gc-sections
endif

test_intel: test_intel.c ../../system/net/drivers/memtest_common.c ../../system/net/dma.c ../../system/net/ipxe/ipxe_compat.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(DRIVER_INCLUDES) -ffunction-sections -fdata-sections $(filter %.c,$^) $(DEAD_STRIP) -o $@

test_intel_rxless: test_intel.c ../../system/net/drivers/memtest_common.c ../../system/net/dma.c ../../system/net/ipxe/ipxe_compat.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(DRIVER_INCLUDES) -DCONFIG_NET_RX=0 -ffunction-sections -fdata-sections $(filter %.c,$^) $(DEAD_STRIP) -o $@

test_intelx: test_intelx.c ../../system/net/drivers/memtest_common.c ../../system/net/dma.c ../../system/net/ipxe/ipxe_compat.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(DRIVER_INCLUDES) -Wno-unused-function -ffunction-sections -fdata-sections $(filter %.c,$^) $(DEAD_STRIP) -o $@

test_intelx_rxless: test_intelx.c ../../system/net/drivers/memtest_common.c ../../system/net/dma.c ../../system/net/ipxe/ipxe_compat.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(DRIVER_INCLUDES) -DCONFIG_NET_RX=0 -Wno-unused-function -ffunction-sections -fdata-sections $(filter %.c,$^) $(DEAD_STRIP) -o $@

test_lifecycle: test_lifecycle.c ../../system/net/config.c ../../system/net/ethernet.c ../../system/net/netconsole.c ../../system/net/dma.c ../../system/net/console.c ../../system/terminal.c ../../lib/parse.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -I../../boot -I../../system -DARCH_BITS=64 -fno-builtin -ffunction-sections -fdata-sections $(filter %.c,$^) $(DEAD_STRIP) -o $@

test_terminal: test_terminal.c ../../system/terminal.c ../../system/net/console.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(filter %.c,$^) -o $@

test_realtek: test_realtek.c ../../system/net/drivers/memtest_common.c ../../system/net/dma.c ../../system/net/eeprom.c ../../system/net/phy.c ../../system/net/ipxe/mii.c ../../system/net/ipxe/ipxe_compat.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(DRIVER_INCLUDES) -ffunction-sections -fdata-sections $(filter %.c,$^) $(DEAD_STRIP) -o $@

test_realtek_rxless: test_realtek.c ../../system/net/drivers/memtest_common.c ../../system/net/dma.c ../../system/net/eeprom.c ../../system/net/phy.c ../../system/net/ipxe/mii.c ../../system/net/ipxe/ipxe_compat.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(DRIVER_INCLUDES) -DCONFIG_NET_RX=0 -ffunction-sections -fdata-sections $(filter %.c,$^) $(DEAD_STRIP) -o $@

test_tg3: test_tg3.c ../../system/net/drivers/memtest_common.c ../../system/net/dma.c ../../system/net/ipxe/ipxe_compat.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(DRIVER_INCLUDES) -Wno-unused-function -ffunction-sections -fdata-sections $(filter %.c,$^) $(DEAD_STRIP) -o $@

test_tg3_rxless: test_tg3.c ../../system/net/drivers/memtest_common.c ../../system/net/dma.c ../../system/net/ipxe/ipxe_compat.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(DRIVER_INCLUDES) -DCONFIG_NET_RX=0 -Wno-unused-function -ffunction-sections -fdata-sections $(filter %.c,$^) $(DEAD_STRIP) -o $@

test_skge: test_skge.c ../../system/net/drivers/memtest_common.c ../../system/net/dma.c ../../system/net/ipxe/ipxe_compat.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(DRIVER_INCLUDES) -Wno-unused-function -ffunction-sections -fdata-sections $(filter %.c,$^) $(DEAD_STRIP) -o $@

test_skge_rxless: test_skge.c ../../system/net/drivers/memtest_common.c ../../system/net/dma.c ../../system/net/ipxe/ipxe_compat.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(DRIVER_INCLUDES) -DCONFIG_NET_RX=0 -Wno-unused-function -ffunction-sections -fdata-sections $(filter %.c,$^) $(DEAD_STRIP) -o $@

test_sky2: test_sky2.c ../../system/net/drivers/memtest_common.c ../../system/net/dma.c ../../system/net/ipxe/ipxe_compat.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(DRIVER_INCLUDES) -Wno-unused-function -ffunction-sections -fdata-sections $(filter %.c,$^) $(DEAD_STRIP) -o $@

test_sky2_rxless: test_sky2.c ../../system/net/drivers/memtest_common.c ../../system/net/dma.c ../../system/net/ipxe/ipxe_compat.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(DRIVER_INCLUDES) -DCONFIG_NET_RX=0 -Wno-unused-function -ffunction-sections -fdata-sections $(filter %.c,$^) $(DEAD_STRIP) -o $@

test_bnxt: test_bnxt.c ../../system/net/drivers/memtest_common.c ../../system/net/dma.c ../../system/net/ipxe/ipxe_compat.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(DRIVER_INCLUDES) -Wno-unused-function -Wno-unused-parameter -ffunction-sections -fdata-sections $(filter %.c,$^) $(DEAD_STRIP) -o $@

test_bnxt_rxless: test_bnxt.c ../../system/net/drivers/memtest_common.c ../../system/net/dma.c ../../system/net/ipxe/ipxe_compat.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(DRIVER_INCLUDES) -DCONFIG_NET_RX=0 -Wno-unused-function -Wno-unused-parameter -ffunction-sections -fdata-sections $(filter %.c,$^) $(DEAD_STRIP) -o $@

test_marvell: test_marvell.c ../../system/net/drivers/memtest_common.c ../../system/net/dma.c ../../system/net/ipxe/ipxe_compat.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(DRIVER_INCLUDES) -Wno-unused-function -Wno-unused-parameter -ffunction-sections -fdata-sections $(filter %.c,$^) $(DEAD_STRIP) -o $@

test_marvell_rxless: test_marvell.c ../../system/net/drivers/memtest_common.c ../../system/net/dma.c ../../system/net/ipxe/ipxe_compat.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(DRIVER_INCLUDES) -DCONFIG_NET_RX=0 -Wno-unused-function -Wno-unused-parameter -ffunction-sections -fdata-sections $(filter %.c,$^) $(DEAD_STRIP) -o $@

.generated/build_version.h: ../../app/version.h
	@mkdir -p $(@D)
	@cp $< $@

test_screen: test_screen.c ../../system/screen.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(REPORT_INCLUDES) -I../../boot -DARCH_BITS=64 -fno-builtin -ffunction-sections -fdata-sections test_screen.c $(DEAD_STRIP) -o $@
