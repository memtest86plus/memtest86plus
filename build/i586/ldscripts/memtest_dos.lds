OUTPUT_FORMAT("binary")
OUTPUT_ARCH("i386")

SECTIONS {
	. = 0;
	.dos : {
		*(.dos)
		. = ALIGN(16);
	}
	.memtest : {
		_image = . ;
		*(.data)
	}
	_file_size = . ;
	.shstrtab : { *(.shstrtab) }
	/DISCARD/ : { *(*) }

	_mz_last_page = _file_size % 512;
	_mz_pages     = (_file_size + 511) / 512;
	_work_seg     = (_file_size + 15) / 16;
}
