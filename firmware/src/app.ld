/* The application occupies a fixed flash partition. It starts at the
 * application vector address and ends before the reserved flash pages. */
ENTRY(Reset_Handler)

MEMORY
{
    FLASH (rx)  : ORIGIN = 0x0800C000, LENGTH = 0x00054D0C
    RAM   (rwx) : ORIGIN = 0x20000000, LENGTH = 0x0000EF58
}

__stack_top = 0x2000EF58;

SECTIONS
{
    .isr_vector ORIGIN(FLASH) :
    {
        KEEP(*(.isr_vector))
    } > FLASH

    .text :
    {
        *(.text.Reset_Handler)
        *(.text*)
        *(.rodata*)
        *(.glue_7)
        *(.glue_7t)
        KEEP(*(.init))
        KEEP(*(.fini))
    } > FLASH

    .ARM.extab : { *(.ARM.extab*) } > FLASH
    .ARM.exidx : { *(.ARM.exidx*) } > FLASH

    .data : ALIGN(4)
    {
        __data_start = .;
        *(.data*)
        . = ALIGN(4);
        __data_end = .;
    } > RAM AT > FLASH
    __data_load_start = LOADADDR(.data);

    .bss (NOLOAD) : ALIGN(4)
    {
        __bss_start = .;
        *(.bss*)
        *(COMMON)
        . = ALIGN(4);
        __bss_end = .;
    } > RAM

    .noinit (NOLOAD) : ALIGN(4)
    {
        *(.noinit*)
        . = ALIGN(4);
        __noinit_end = .;
    } > RAM

    /DISCARD/ : { *(.comment*) *(.note*) *(.eh_frame*) }
}

ASSERT(SIZEOF(.isr_vector) == 304, "Unexpected vector-table size");
ASSERT(__noinit_end <= 0x2000DF58, "Less than 4 KiB stack reserve");
ASSERT(LOADADDR(.data) + SIZEOF(.data) <= 0x08060D0C,
       "Application exceeds its flash partition");
