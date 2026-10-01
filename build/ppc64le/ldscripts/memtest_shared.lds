OUTPUT_FORMAT("elf64-powerpcle")
OUTPUT_ARCH(powerpc:common64);

ENTRY(_start);

/* kexec enters the image at the start of its first loadable segment, at an
   address of its own choosing, so everything goes in a single segment with
   the startup code first. */
PHDRS {
	load    PT_LOAD    FLAGS(7);  /* RWX */
	dynamic PT_DYNAMIC FLAGS(6);
}

SECTIONS {
	. = 0;
	.text : {
		_start = .;
		KEEP(*(.head.text))
		*(.text)
		*(.text.*)
		*(.sfpr)
		*(.glink)
		_etext = . ;
	} :load = 0x00000000
	.rodata : {
		*(.rodata)
		*(.rodata.*)
	} :load
	.dynsym     : { *(.dynsym)   } :load
	.dynstr     : { *(.dynstr)   } :load
	.hash       : { *(.hash)     } :load
	.gnu.hash   : { *(.gnu.hash) } :load
	.shstrtab   : { *(.shstrtab) }

	.rela.dyn     : { *(.rela.dyn) *(.rela.*)        } :load

	. = ALIGN(4096);

	.data : {
		 _data = .;
		*(.data)
		*(.data.*)
	} :load
	.branch_lt : { *(.branch_lt) } :load
	/* The TOC, through which all data is addressed. The linker places the
	   TOC pointer (.TOC.) 0x8000 bytes after the start of this section. */
	.got : {
		*(.got)
		*(.toc)
	} :load
	.plt : { *(.plt) } :load
	/* Define _DYNAMIC here so the sanity-check static link (which has no
	   dynamic section) still resolves the reference in reloc64.c. */
	.dynamic    : { _DYNAMIC = .; *(.dynamic) } :load :dynamic
	_edata = . ;
	. = ALIGN(16);
	.bss : {
		_bss = .;
		*(.dynbss)
		*(.sbss)
		*(.sbss.*)
		*(.bss)
		*(.bss.*)
		*(COMMON)
		. = ALIGN(16);
		_stacks = .;
		*(.stacks)
		/* _end must be at least 256 byte aligned */
		. = ALIGN(256);
		_end = .;
	} :load
	/DISCARD/ : { *(*) }
}
