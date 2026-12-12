CC ?= cc
CFLAGS ?= -O1 -g
CFLAGS += -std=gnu11 -Wall -Wextra -Werror -Wshadow -fno-builtin -DNET_HOSTED -DCONFIG_NETWORKING=1 -include test_rx.h
CPPFLAGS += -I../../system/net -I.
TESTS := test_pci test_resources test_dma test_mmio test_config test_config_rxless test_packets test_mtlog
.PHONY: all check clean
all: $(TESTS)
check: all
	@set -e; for test in $(TESTS); do ./$$test; done
clean:
	rm -f $(TESTS) *.o

test_pci: test_pci.c ../../system/net/pci.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $^ -o $@

test_resources: test_resources.c ../../system/net/pci.c ../../system/net/memory.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $^ -o $@

test_dma: test_dma.c ../../system/net/dma.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $^ -o $@

test_mmio: test_mmio.c ../../system/net/mmio.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $^ -o $@

test_config: test_config.c ../../system/net/config.c ../../system/net/ethernet.c ../../lib/parse.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -ffunction-sections -fdata-sections $(filter %.c,$^) $(DEAD_STRIP) -o $@

test_config_rxless: test_config_rxless.c ../../system/net/config.c ../../system/net/ethernet.c ../../lib/parse.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -DCONFIG_NET_RX=0 -ffunction-sections -fdata-sections $(filter %.c,$^) $(DEAD_STRIP) -o $@

test_packets: test_packets.c ../../system/net/ethernet.c ../../system/net/arp.c ../../system/net/ipv4.c ../../system/net/udp.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $^ -o $@

REPORT_INCLUDES := -I../../boot -I../../system -I../../system/x86 -I../../lib -I../../tests -I../../app -I../../build/x86_64/app
test_mtlog: test_mtlog.c ../../app/reports.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(REPORT_INCLUDES) -DARCH_BITS=64 -fno-builtin -ffunction-sections -fdata-sections test_mtlog.c $(DEAD_STRIP) -o $@
# Darwin and ELF linkers both discard unrelated code from these fixtures.
ifeq ($(shell uname -s),Darwin)
DEAD_STRIP := -Wl,-dead_strip
else
DEAD_STRIP := -Wl,--gc-sections
endif
