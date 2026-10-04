CC ?= cc
CFLAGS ?= -O1 -g
CFLAGS += -std=gnu11 -Wall -Wextra -Werror -Wshadow -DNET_HOSTED -DCONFIG_NETWORKING=1
CPPFLAGS += -I../../system/net -I.
TESTS := test_pci test_resources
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
