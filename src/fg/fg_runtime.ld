PHDRS {
    text PT_LOAD FLAGS(5);
}
SECTIONS {
    . = 0x0;
    .text : {
        *(.text.entry)
        *(.text*)
    } :text
    .rodata : {
        *(.rodata*)
    }
    .data : {
        *(.data*)
    }
    .bss : {
        *(.bss*)
        *(COMMON)
    }
    /DISCARD/ : {
        *(.comment)
        *(.note*)
        *(.eh_frame*)
        *(.got*)
        *(.plt*)
    }
    ASSERT(SIZEOF(.rodata) == 0, "XOM violation: .rodata must be empty")
    ASSERT(SIZEOF(.data) == 0, "XOM violation: .data must be empty")
    ASSERT(SIZEOF(.bss) == 0, "XOM violation: .bss must be empty")
}
