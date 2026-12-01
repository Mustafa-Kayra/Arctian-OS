/* Arctian desktop module linker script */
ENTRY(desktop_main)

SECTIONS
{
    . = 0x01000000;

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

    ASSERT(bss_end <= 0x04000000,
           "desktop: veri+bss APP_BASE (0x04000000) bolgesine tasiyor")

    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame) }
}
