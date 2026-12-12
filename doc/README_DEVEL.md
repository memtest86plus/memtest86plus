# Developer's Guide

This is the developer's guide to the Memtest86+ source code. The user's guide
can be found in the README.md file in the top level directory.

## Code Organisation

The source code is divided into the following categories, each contained in a
subdirectory of the same name:

* app

    The main application and framework for running the memory tests.

* boot

    The code that runs from the BIOS or bootloader entry point to the
    start of the main application.

* lib

    The subset of the C standard library that is used by Memtest86+ plus other
    hardware-independent low-level support functions.

* system

    Low-level support functions that interface to the hardware.

* tests

    The individual memory tests.

The boot code is mostly written in AT&T syntax x86 assembly language. The
remaining code is written in C with a smattering of inline assembly code.

Each category is further subdivided into multiple source files, splitting the
code into small units of closely related functionality. For the C code, the
API for each unit is defined in a header (`.h`) file and the implementation
(if required) is found in the correspondingly named source (`.c`) file.

## Code Documentation

Doxygen can be used to automatically generate HTML documentation for the API
for each code unit from the comments in the C header files. To regenerate the
documentation, change directory into the `doc` subdirectory and run `doxygen`.

## Coding Conventions

### C Code

Macro names and enumeration values are written in upper case separated by
underscores. All other identifiers are written in lower case separated by
underscores. Both excessive length and excessive abbreviation are avoided.

Line length is normally limited to 120 characters.

Indentation is 4 spaces. No hard tab characters are used.

Opening braces for function bodies are put on a new line. Other opening braces
are put on the same line as the construct that introduces them.

The C11 dialect is used. In particular, variable declarations and statements
are interspersed and loop variables are declared within the `for` loop
construct.

### Assembly Code

Labels are written in lower case separated by underscores. Op-codes and
register names are written in lower case.

Line length is normally limited to 120 characters.

Indentation is 8 spaces using hard tab characters.

The C preprocessor is used for defining constant values and expressions.
Macro names are written in upper case separated by underscores.


## Optional networking

Networking source is flat under `system/net/`; the UART-independent ANSI
renderer lives in `system/terminal.c/.h`. Hosted fixtures are under `tests/net/`,
separate from RAM tests. Read [networking ownership and configuration](networking.md)
and [validation commands](../tests/net/README.md) before changing these paths.

Pinned arenas may contain numeric PCI identities, states, arena offsets,
physical DMA addresses and permanent CPU mapping addresses. Never store a
movable-image pointer, callback, upstream networking object or temporary packet
pointer in them. Keep driver dispatch direct and the queue lock independent of
the error mutex. Preparation must refresh heap segment descriptors before
SMP/USB allocate; later reservation updates refresh testable-memory accounting
without resetting the heap. Relocation must suspend image-dependent service,
reconnect strong UC mappings and resume after the CPU rendezvous. DMA-stop
failure quarantines allocations. Each hardware wait and polling drain needs a
bounded failure path.

Measure runtime relocation entries and their pointer slots separately from
image size and permanent RAM reservations. Verify enabled/disabled and driver
switches without cleaning. Preserve i586 dynamic `.rel.dyn` entries as well as
the 64-bit `.rela.dyn` tables, including LoongArch. The i586 GOT reader uses
explicit assembly so Clang cannot treat an uninitialised register variable as
undefined; PLT-related tags may be absent in both ELF classes. Check upstream SHA256 locks whenever imports
change. Mock, QEMU and physical tests are distinct evidence; physical results
must include PCI ID/revision, board model and boot mode.
