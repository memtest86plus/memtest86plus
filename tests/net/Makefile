CC ?= cc
.DEFAULT_GOAL := all
CFLAGS ?= -O1 -g
CFLAGS += -std=gnu11 -Wall -Wextra -Werror -Wshadow -fno-builtin -DNET_HOSTED -DCONFIG_NETWORKING=1 -include test_rx.h
CPPFLAGS += -iquote ../../system/net -I../../system/net -I.
TESTS := test_pci test_resources test_dma test_mmio test_config test_config_rxless test_packets test_mtlog test_netconsole test_lifecycle test_terminal test_screen
.PHONY: all check clean sanitize
# Rebuild fixtures that include production source when those files change.
$(TESTS): .generated/production.stamp
.generated/production.stamp: $(wildcard ../../system/net/*.c ../../system/net/*.h ../../system/net/drivers/*/*.c ../../system/net/drivers/*/*.h ../../system/net/ipxe/*.c ../../system/net/ipxe/*.h) test_support.h test_rx.h
	@mkdir -p $(@D)
	@touch $@

sanitize:
	$(MAKE) clean
	$(MAKE) check CFLAGS="-O1 -g -std=gnu11 -Wall -Wextra -Werror -Wshadow -fno-builtin -DNET_HOSTED -DCONFIG_NETWORKING=1 -include test_rx.h -fsanitize=address,undefined -fno-omit-frame-pointer"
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

test_terminal: test_terminal.c ../../system/terminal.c ../../system/net/console.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(filter %.c,$^) -o $@

test_lifecycle: test_lifecycle.c ../../system/net/config.c ../../system/net/ethernet.c ../../system/net/netconsole.c ../../system/net/dma.c ../../system/net/console.c ../../system/terminal.c ../../lib/parse.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -I../../boot -I../../system -DARCH_BITS=64 -fno-builtin -ffunction-sections -fdata-sections $(filter %.c,$^) $(DEAD_STRIP) -o $@

test_screen: test_screen.c ../../system/screen.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(REPORT_INCLUDES) -I../../boot -DARCH_BITS=64 -fno-builtin -ffunction-sections -fdata-sections test_screen.c $(DEAD_STRIP) -o $@

.generated/build_version.h: ../../app/version.h
	@mkdir -p $(@D)
	@cp $< $@
