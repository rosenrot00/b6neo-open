/* Application entry at 0x0800C000. Initialize the stack and safe output
 * states before handing control to the C application. */
.syntax unified
.arch armv7-m
.thumb

.section .isr_vector, "a", %progbits
.balign 512
.global interrupt_vectors
.type interrupt_vectors, %object
interrupt_vectors:
    .word __stack_top
    .word Reset_Handler
    /* DMA0 channel 2 is IRQ13, USB is IRQ20. */
    .rept 27
    .word Default_Handler
    .endr
    .word LCD_DMA_IRQHandler
    .rept 6
    .word Default_Handler
    .endr
    .word USB_HID_IRQHandler
    .rept 39
    .word Default_Handler
    .endr
.size interrupt_vectors, . - interrupt_vectors

.section .text.Reset_Handler, "ax", %progbits
.balign 4
.thumb_func
.global Reset_Handler
.type Reset_Handler, %function
Reset_Handler:
    cpsid i
    /* Initialize SP explicitly so entry also works when the bootloader
     * branches into the application. */
    ldr r0, =__stack_top
    msr msp, r0
    movs r0, #0
    msr control, r0
    isb sy
    /* Bootloader handoff need not be a hardware reset. Stop SysTick and
     * mask/purge external IRQ state before installing our vector table. */
    ldr r0, =0xE000E010
    movs r1, #0
    str r1, [r0]
    ldr r0, =0xE000E180
    mvn r1, #0
    str r1, [r0, #0]
    str r1, [r0, #4]
    str r1, [r0, #8]
    ldr r0, =0xE000E280
    str r1, [r0, #0]
    str r1, [r0, #4]
    str r1, [r0, #8]
    ldr r0, =0xE000ED08
    ldr r1, =interrupt_vectors
    str r1, [r0]
    dsb sy
    isb sy
    /* Both board calls use no initialized RAM or libc. Keep interrupts
     * masked while outputs are disarmed and verified. */
    bl board_safe_boot
    bl board_safe_check
    cmp r0, #1
    bne 5f

    ldr r0, =__data_load_start
    ldr r1, =__data_start
    ldr r2, =__data_end
1:
    cmp r1, r2
    bcs 2f
    ldrb r3, [r0], #1
    strb r3, [r1], #1
    b 1b
2:
    ldr r1, =__bss_start
    ldr r2, =__bss_end
    movs r3, #0
3:
    cmp r1, r2
    bcs 4f
    strb r3, [r1], #1
    b 3b
4:
    bl board_clock_irc8m
    cmp r0, #1
    bne 5f
    bl app_main
5:
    bl board_safe_boot
    b 5b
.size Reset_Handler, . - Reset_Handler

.balign 4
.thumb_func
.global Default_Handler
.type Default_Handler, %function
Default_Handler:
    /* All future active builds must fail with the output disarmed, even if
     * the fault happens before the application reaches its main loop. */
    cpsid i
    ldr r0, =crash_record
    movs r1, #0
    str r1, [r0]
    mrs r1, ipsr
    str r1, [r0, #4]
    mrs r2, msp
    ldr r3, =0x20000000
    cmp r2, r3
    blo .Lfault_no_stack
    ldr r3, =__stack_top - 32
    cmp r2, r3
    bhi .Lfault_no_stack
    ldr r1, [r2, #24]
    str r1, [r0, #8]
    b .Lfault_status
.Lfault_no_stack:
    movs r1, #0
    str r1, [r0, #8]
.Lfault_status:
    ldr r2, =0xE000ED28
    ldr r1, [r2]
    str r1, [r0, #12]
    ldr r1, [r2, #4]
    str r1, [r0, #16]
    ldr r1, =0x46364236
    str r1, [r0]
    dsb sy
.Lfault_disarm:
    ldr r0, =__stack_top
    msr msp, r0
    bl board_safe_boot
    b .Lfault_disarm
.size Default_Handler, . - Default_Handler

.section .noinit.crash, "aw", %nobits
.balign 4
.global crash_record
crash_record:
    .space 20
