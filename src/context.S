/* context.S - low-level context switch
 *
 * void ctx_switch(uint32_t *old_esp, uint32_t new_esp);
 *
 * Only the state the C calling convention requires us to preserve is saved
 * (EBX, ESI, EDI, EBP) plus EFLAGS. EAX/ECX/EDX are caller-saved, so the
 * compiler has already spilled anything it needs across the call.
 *
 * The same routine works whether the old process stopped because it called
 * sched_yield() or because the timer interrupt fired: in the interrupt case the
 * interrupted register state is already sitting on the old stack (pushed by
 * isr_common) and is restored when the old process is eventually switched back
 * in and unwinds through the interrupt return path.
 */
.section .text
.global ctx_switch
ctx_switch:
    movl  4(%esp), %eax         /* eax = &old->esp */
    movl  8(%esp), %edx         /* edx = new esp   */

    pushfl                      /* save the old context */
    pushl %ebp
    pushl %ebx
    pushl %esi
    pushl %edi
    movl  %esp, (%eax)          /* old->esp = esp  */

    movl  %edx, %esp            /* --- the actual switch of stacks --- */

    popl  %edi                  /* restore the new context */
    popl  %esi
    popl  %ebx
    popl  %ebp
    popfl
    ret                         /* resumes where the new process last called ctx_switch
                                   (or enters proc_trampoline for a brand-new process) */
