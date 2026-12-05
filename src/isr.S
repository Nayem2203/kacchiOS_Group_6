/* isr.S - GDT reload and interrupt/exception entry stubs
 *
 * Every vector 0..47 gets a tiny stub that normalises the stack (pushes a dummy
 * error code when the CPU does not) and then jumps to isr_common, which saves
 * the registers and calls the C function interrupt_dispatch(trap_frame_t *).
 */
.section .text

.global gdt_flush
gdt_flush:
    mov  4(%esp), %eax
    lgdt (%eax)
    mov  $0x10, %ax
    mov  %ax, %ds
    mov  %ax, %es
    mov  %ax, %fs
    mov  %ax, %gs
    mov  %ax, %ss
    ljmp $0x08, $1f                 /* reload CS */
1:  ret

.macro ISR_NOERR n
isr_stub_\n:
    pushl $0                        /* dummy error code */
    pushl $\n                       /* vector number */
    jmp   isr_common
.endm

.macro ISR_ERR n
isr_stub_\n:
    pushl $\n                       /* CPU already pushed the error code */
    jmp   isr_common
.endm

/* Exceptions that push an error code: 8, 10-14, 17, 21, 29, 30 */
.irp n, 0,1,2,3,4,5,6,7,9,15,16,18,19,20,22,23,24,25,26,27,28,31
    ISR_NOERR \n
.endr
.irp n, 8,10,11,12,13,14,17,21,29,30
    ISR_ERR \n
.endr
/* IRQ0..IRQ15 -> vectors 32..47 */
.irp n, 32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47
    ISR_NOERR \n
.endr

.extern interrupt_dispatch
isr_common:
    pusha
    cld                             /* C code expects DF = 0 */
    pushl %esp                      /* arg: pointer to trap_frame_t */
    call  interrupt_dispatch
    addl  $4, %esp
    popa
    addl  $8, %esp                  /* drop vector + error code */
    iret

.section .data
.global isr_stub_table
isr_stub_table:
.irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47
    .long isr_stub_\n
.endr
