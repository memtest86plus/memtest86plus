CC ?= cc
CFLAGS ?= -O1 -g
CFLAGS += -std=gnu11 -Wall -Wextra -Werror -Wshadow -DNET_HOSTED -DCONFIG_NETWORKING=1
CPPFLAGS += -I../../system/net -I.
TESTS := test_pci
.PHONY: all check clean
all: $(TESTS)
check: all
	@set -e; for test in $(TESTS); do ./$$test; done
clean:
	rm -f $(TESTS) *.o

test_pci: test_pci.c ../../system/net/pci.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $^ -o $@
