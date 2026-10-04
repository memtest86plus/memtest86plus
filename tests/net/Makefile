CC ?= cc
CFLAGS ?= -O1 -g
CFLAGS += -std=gnu11 -Wall -Wextra -Werror -Wshadow -fno-builtin -DNET_HOSTED -DCONFIG_NETWORKING=1 -include test_rx.h
CPPFLAGS += -I../../system/net -I.
TESTS := test_pci test_resources test_dma test_mmio test_config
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

test_config: test_config.c ../../system/net/config.c ../../lib/parse.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $^ -o $@
