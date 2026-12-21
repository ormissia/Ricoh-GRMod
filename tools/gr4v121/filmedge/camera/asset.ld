ENTRY(gr135_writer)

SECTIONS {
    . = IMAGE_BASE;
    .text : {
        KEEP(*(.text.film_entry))
        *(.text .text.*)
        *(.rodata .rodata.*)
    }
    /DISCARD/ : { *(.ARM.exidx* .ARM.extab* .note.* .comment) }
}

ASSERT(gr135_writer == ADDR(.text), "gr135_writer must be the first instruction")
