/* Arctian kernel_plus module linker script */
ENTRY(kernel_plus_main)

SECTIONS
{
    . = 0x00300000;

    .text : ALIGN(4K) { *(.text.entry) *(.text) *(.text.*) }
    .rodata : ALIGN(4K) { *(.rodata) *(.rodata.*) }
    .data : ALIGN(4K) { *(.data) *(.data.*) }
    .bss : ALIGN(4K)
    {
        bss_start = .;
        *(COMMON)
        *(.bss)
        *(.bss.*)
        bss_end = .;
    }

    ASSERT(bss_end <= 0x01000000,
           "kernel_plus: veri+bss DESKTOP_BASE (0x01000000) bolgesine tasiyor")

    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame) }
}
