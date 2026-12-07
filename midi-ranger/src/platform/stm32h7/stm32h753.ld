/*
 * stm32h753.ld - Linker script for the STM32H753ZI (NUCLEO-H753ZI).
 *
 * Code and constants in flash; .data, .bss and the stack in DTCM (fastest RAM,
 * zero wait states). DTCM is NOT reachable by DMA1/DMA2. Anything a DMA
 * stream touches must go in AXI SRAM or D2 SRAM via a section attribute,
 * e.g. __attribute__((section(".axi_bss"))). See plan/00, "H7 gotchas".
 *
 * Symbol names (_sidata, _sdata, _edata, _sbss, _ebss, _estack) are the ones
 * ST's startup_stm32h753xx.s expects.
 */
ENTRY(Reset_Handler)

_Min_Stack_Size = 0x4000; /* 16 KB; checked at link time below */

MEMORY
{
    ITCM    (rwx) : ORIGIN = 0x00000000, LENGTH = 64K
    FLASH   (rx)  : ORIGIN = 0x08000000, LENGTH = 2048K
    DTCM    (rw)  : ORIGIN = 0x20000000, LENGTH = 128K
    AXI     (rw)  : ORIGIN = 0x24000000, LENGTH = 512K
    SRAM_D2 (rw)  : ORIGIN = 0x30000000, LENGTH = 288K
    SRAM_D3 (rw)  : ORIGIN = 0x38000000, LENGTH = 64K
}

_estack = ORIGIN(DTCM) + LENGTH(DTCM);

SECTIONS
{
    .isr_vector :
    {
        . = ALIGN(4);
        KEEP(*(.isr_vector))
        . = ALIGN(4);
    } > FLASH

    .text :
    {
        . = ALIGN(4);
        *(.text)
        *(.text*)
        *(.glue_7)
        *(.glue_7t)
        *(.eh_frame)
        KEEP(*(.init))
        KEEP(*(.fini))
        . = ALIGN(4);
        _etext = .;
    } > FLASH

    .rodata :
    {
        . = ALIGN(4);
        *(.rodata)
        *(.rodata*)
        . = ALIGN(4);
    } > FLASH

    .ARM.extab : { *(.ARM.extab* .gnu.linkonce.armextab.*) } > FLASH
    .ARM :
    {
        __exidx_start = .;
        *(.ARM.exidx*)
        __exidx_end = .;
    } > FLASH

    .preinit_array :
    {
        PROVIDE_HIDDEN(__preinit_array_start = .);
        KEEP(*(.preinit_array*))
        PROVIDE_HIDDEN(__preinit_array_end = .);
    } > FLASH
    .init_array :
    {
        PROVIDE_HIDDEN(__init_array_start = .);
        KEEP(*(SORT(.init_array.*)))
        KEEP(*(.init_array*))
        PROVIDE_HIDDEN(__init_array_end = .);
    } > FLASH
    .fini_array :
    {
        PROVIDE_HIDDEN(__fini_array_start = .);
        KEEP(*(SORT(.fini_array.*)))
        KEEP(*(.fini_array*))
        PROVIDE_HIDDEN(__fini_array_end = .);
    } > FLASH

    _sidata = LOADADDR(.data);

    .data :
    {
        . = ALIGN(4);
        _sdata = .;
        *(.data)
        *(.data*)
        . = ALIGN(4);
        _edata = .;
    } > DTCM AT> FLASH

    .bss (NOLOAD) :
    {
        . = ALIGN(4);
        _sbss = .;
        __bss_start__ = _sbss;
        *(.bss)
        *(.bss*)
        *(COMMON)
        . = ALIGN(4);
        _ebss = .;
        __bss_end__ = _ebss;
    } > DTCM

    /* Reserve the stack so the link fails if .data + .bss crowd it out. */
    ._stack (NOLOAD) :
    {
        . = ALIGN(8);
        PROVIDE(end = .);
        PROVIDE(_end = .);
        . = . + _Min_Stack_Size;
        . = ALIGN(8);
    } > DTCM

    /* DMA-reachable RAM, zeroed by nobody: initialize it in code. */
    .axi_bss (NOLOAD) :
    {
        . = ALIGN(32); /* cache-line aligned */
        *(.axi_bss)
        *(.axi_bss*)
    } > AXI

    /* D2 / D3 SRAM (288 KB / 64 KB), zeroed by nobody: clock_init() enables D2SRAM1-3. */
    .d2_bss (NOLOAD) :
    {
        . = ALIGN(32);
        *(.d2_bss)
        *(.d2_bss*)
    } > SRAM_D2

    .d3_bss (NOLOAD) :
    {
        . = ALIGN(32);
        *(.d3_bss)
        *(.d3_bss*)
    } > SRAM_D3

    .ARM.attributes 0 : { *(.ARM.attributes) }
}
