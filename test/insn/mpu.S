/* Cortex-M7 guest. Check the fault frame before resuming past each access. */
.syntax unified
.cpu cortex-m7
.fpu fpv5-d16
.thumb
#include "macros.inc"

.equ SCS, 0xe000ed00
.equ DATA, 0x20000200
.equ STACK, 0x20001000

.section .vectors, "a"
.word STACK, reset_handler, fail, fault, fault
.rept 6
.word fail
.endr
.word supervisor

.text
.macro check reg, value
	ldr r3, =\value
	cmp \reg, r3
	bne fail
.endm

.macro set offset, value
	ldr r0, =\value
	str r0, [r4, #\offset]
.endm

.macro region n, base, attrs
	set 0x9c, (\base + 16 + \n)
	set 0xa0, \attrs
.endm

/* r8 = status, r9 = stacked PC, r10 = resume PC, r11 = MMFAR. */
.macro expect status, pc, resume, address
	mov r8, #\status
	ldr r9, =\pc
	ldr r10, =\resume
	ldr r11, =\address
.endm

.macro done
	cmp r8, #0
	bne fail
.endm

.global reset_handler
.thumb_func
reset_handler:
	ldr r4, =SCS
	ldr r5, =DATA
	ldr r0, [r4, #0x90]
	check r0, 0x800
	ldr r0, [r4, #0x94]
	check r0, 0
	set 0x24, 0x10000
	set 0x1c, 0x80000000
	region 0, 0x08000000, 0x0600001f
	region 1, 0x20000000, 0x1300001f
	region 2, DATA, 0x11000009
	set 0x94, 1
	dsb
	isb
	movs r6, #4
	movs r0, #42
	str r0, [r5]
	ldr r1, [r5]
	check r1, 42

	/* Leave a live MPU and a warmed data window at the snapshot. */
	movw r0, #1000
1:
	subs r0, #1
	bne 1b
	expect 0x82, 1f, 2f, DATA
1:
	ldrt r1, [r5]
2:
	done
	check r1, 42
	expect 0x82, 1f, 2f, DATA
1:
	strt r0, [r5]
2:
	done
	ldr r1, [r5]
	check r1, 42

	/* An SVC can read privileged RAM, then returns to unprivileged Thread. */
	movs r0, #1
	msr control, r0
	isb
	expect 0x82, 1f, 2f, DATA
1:
	ldr r1, [r5]
2:
	done
	/* Warm a user-readable window for the surrounding RAM. */
	ldr r1, [r5, #32]
	svc #1
	expect 0x82, 1f, 2f, DATA
1:
	ldr r1, [r5]
2:
	done
	svc #2
	mrs r0, control
	check r0, 0
	ldr r1, [r5]
	check r1, 42

	/* A read-only region, with an already cached load and a writeback store. */
	set 0xa0, 0x16000009
	ldr r1, [r5]
	expect 0x82, 1f, 2f, DATA
1:
	str r0, [r5], #4
2:
	done
	check r5, DATA
	ldr r1, [r5]
	check r1, 42
	expect 0x82, 1f, 2f, DATA-1
1:
	str r0, [r5, #-1]
2:
	done
	ldrb r1, [r5, #-1]
	check r1, 0
	set 0xa0, 0x10000009
	expect 0x82, 1f, 2f, DATA
1:
	ldr r1, [r5], #4
2:
	done
	check r5, DATA
	check r1, 0

	/* The first word of STM succeeds. The second hits the guard. */
	sub r2, r5, #4
	movs r0, #33
	expect 0x82, 1f, 2f, DATA
1:
	stmia r2!, {r0, r1}
2:
	done
	check r2, DATA-4
	ldr r1, [r2]
	check r1, 33
	/* A cached word at the end of an allowed span must not cover the guard. */
	expect 0x82, 1f, 2f, DATA
1:
	ldmia r2!, {r0, r1}
2:
	done
	check r2, DATA-4
	ldr r3, =DATA+4
	msr psp, r3
	movs r3, #2
	msr control, r3
	isb
	expect 0x82, 1f, 2f, DATA
1:
	push {r0, r1}
2:
	done
	mov r3, sp
	check r3, DATA+4
	ldr r3, =DATA-4
	mov sp, r3
	expect 0x82, 1f, 2f, DATA
1:
	pop {r0, r1}
2:
	done
	mov r3, sp
	check r3, DATA-4
	movs r3, #0
	msr control, r3
	isb
	b 1f
	.ltorg
1:

	/* Revoke execute permission on a function already decoded in flash. */
	bl cached
	check r0, 77
	region 3, cached, 0x16000009
	expect 1, cached, 1f, DATA
	bl cached
1:
	done
	/* A wide instruction starts two bytes before an XN region. */
	region 3, second, 0x16000009
	expect 1, wide, 1f, DATA
	bl wide
1:
	done
	set 0xa0, 0

	/* Disabled and masked MemManage both escalate to HardFault. */
	movs r6, #3
	set 0x24, 0
	expect 0x82, 1f, 2f, DATA
1:
	ldr r1, [r5]
2:
	done
	set 0x24, 0x10000
	cpsid i
	expect 0x82, 1f, 2f, DATA
1:
	ldr r1, [r5]
2:
	done
	cpsie i
	movs r6, #4

	set 0x98, 2
	set 0xa0, 0x11000009
	/* A denied frame keeps the decremented SP. The handler opens the guard. */
	region 3, STACK-32, 0x10000009
	expect 0x10, 0, 1f, DATA
	svc #0
1:
	done
	/* The SVC handler revokes access just before EXC_RETURN. */
	expect 8, 0, 1f, DATA
	svc #0
1:
	done
	/* Lazy FP preservation uses the saved Thread privilege. */
	movs r0, #4
	msr control, r0
	isb
	region 3, STACK-64, 0x10000009
	expect 0x20, lazy, after_lazy, DATA
	svc #3
	done
	set 0x94, 0
#ifdef SNAPSHOT
	ldr r0, =0x2155504d
	ldr r1, =0x20000000
	str r0, [r1]
#else
	USART_INIT
	PUTS "MPU PASS\n"
#endif
stop:
	b stop
	.ltorg

lazy:
	vmov s0, r0
after_lazy:
	bx lr

.thumb_func
supervisor:
	ldr r0, [r5]
	check r0, 42
	cmp r8, #0x20
	beq lazy
	cmp r8, #8
	bne 1f
	set 0xa0, 0x10000009
	bx lr
1:
	ldr r0, [sp, #24]
	ldrb r0, [r0, #-2]
	cmp r0, #2
	bne 2f
	movs r0, #0
	msr control, r0
2:
	bx lr

.thumb_func
fault:
	mrs r0, ipsr
	cmp r0, r6
	bne fail
	ldr r0, [r4, #0x28]
	cmp r0, r8
	bne fail
	str r0, [r4, #0x28]
	ldr r0, [r4, #0x34]
	cmp r0, r11
	bne fail
	cmp r6, #3
	bne 1f
	ldr r0, [r4, #0x2c]
	check r0, 0x40000000
	str r0, [r4, #0x2c]
1:
	cmp r9, #0
	beq 2f
	mov r2, sp
	tst lr, #4
	it ne
	mrsne r2, psp
	ldr r0, [r2, #24]
	cmp r0, r9
	bne fail
	str r10, [r2, #24]
	cmp r8, #0x20
	bne 3f
	set 0xa0, 0
3:
	mov r8, #0
	bx lr
2:
	mov r0, sp
	check r0, STACK-32
	set 0xa0, 0
	/* Recover from the damaged frame with a fresh Thread stack. */
	mov r0, r10
	mov r8, #0
	ldr r1, =STACK
	mov sp, r1
	sub sp, #32
	str r0, [sp, #24]
	mov r0, #0x01000000
	str r0, [sp, #28]
	bx lr

.thumb_func
fail:
	set 0x94, 0
#ifndef SNAPSHOT
	USART_INIT
	PUTS "MPU FAIL\n"
#endif
	b stop
	.ltorg

.balign 32
cached:
	movs r0, #77
	bx lr
.balign 32
.space 30
wide:
	.inst.n 0xf04f
second:
	.inst.n 0x004d
	bx lr
