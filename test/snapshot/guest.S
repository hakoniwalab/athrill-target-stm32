/* SPDX-License-Identifier: MIT */
.syntax unified
.thumb

.equ ram, 0x20000000
.equ scs, 0xe000e000
.equ dwt, 0xe0001000

.section .vectors, "a"
.word ram + 0x10000, reset
.rept 9
.word fail
.endr
.word svc_handler
.word fail, fail, fail, tick, low, high

.text
.macro mix value
	ror r8, r8, #5
	eor r8, r8, \value
.endm

.macro count offset
	ldr r0, [r7, #\offset]
	mix r0
	adds r0, #1
	str r0, [r7, #\offset]
.endm

.thumb_func
.global reset
reset:
	ldr r7, =ram
	ldr r6, =scs
	ldr r5, =dwt
	mov r8, #0
	ldr r0, =ram + 0x8000
	msr psp, r0
	movs r0, #2
	msr control, r0
	isb
	ldr r0, =0x00f00000
	str r0, [r6, #0xd88]
	ldr r0, =0xc0000000
	str r0, [r6, #0xf34]
	mov r0, #0x01000000
	str r0, [r6, #0xdfc]
	movs r0, #1
	str r0, [r5]
	ldr r0, =0x20000000
	str r0, [r6, #0xd20]
	movw r0, #0x4080
	str r0, [r6, #0x400]
	movs r0, #3
	str r0, [r6, #0x100]
	vmov.f32 s0, #1.5
#ifdef DOUBLE
	vmov.f64 d2, #2.0
#endif

round:
	ldr r4, [r7, #4]
	mix r4
	tst r4, #1
	ite eq
	moveq r0, #7
	movne r0, #3
	movs r1, #151
	str r1, [r6, #0x14]
	str r1, [r6, #0x18]
	str r0, [r6, #0x10]

	/* IRQ0 waits behind both masks. */
	movs r0, #0x80
	msr basepri, r0
	cpsid i
	movs r0, #1
	str r0, [r6, #0x200]
	movs r1, #90
1:	mix r1
	subs r1, #1
	bne 1b
	ldr r0, [r6, #0x200]
	mix r0
	tst r0, #1
	beq fail
	cpsie i
	movs r0, #0
	msr basepri, r0
	svc #0

	/* A tick can clear the reservation. Retry until the store succeeds. */
	add r3, r7, #32
2:	ldrex r0, [r3]
	mix r0
	movs r1, #45
3:	subs r1, #1
	bne 3b
	adds r0, #1
	strex r2, r0, [r3]
	mix r2
	cmp r2, #0
	bne 2b

	/* Repeated mask changes and IT blocks in hot code. */
	movs r1, #197
4:	cpsid i
	tst r1, #1
	itete eq
	addeq r2, r2, #1
	addne r2, r2, #2
	eoreq r2, r2, r1
	eorne r2, r2, r4
	cpsie i
	subs r1, #1
	bne 4b
	mix r2
	sev
	wfe
	wfe
	wfi
	ldr r0, [r5, #4]
	mix r0
	ldr r0, [r6, #0x10]
	mix r0
	ldr r0, [r6, #0x18]
	mix r0
	vmov r0, s0
	mix r0
	ldr r1, =0x3fc00000
	cmp r0, r1
	bne fail
#ifdef DOUBLE
	vadd.f64 d3, d2, d2
	vmov r0, r1, d3
	mix r0
	mix r1
	ldr r0, =0x40100000
	cmp r1, r0
	bne fail
#endif
	ldr r0, [r7, #12]
	mix r0
	adds r4, #1
	cmp r0, r4
	bne fail
	ldr r0, [r7, #16]
	mix r0
	cmp r0, r4
	bne fail
	ldr r0, [r7, #20]
	mix r0
	cmp r0, r4
	bne fail
	ldr r0, [r7, #24]
	mix r0
	cmp r0, #0
	beq fail
	str r8, [r7, #8]
	str r4, [r7, #4]
	b round

.thumb_func
low:
	count 12
	/* Keep the interrupted FP context live across nested ticks. */
	movw r1, #520
1:	mix r1
	subs r1, #1
	bne 1b
	movs r0, #2
	str r0, [r6, #0x200]
	bx lr

.thumb_func
high:
	count 16
	ldr r0, [r6, #0x300]
	mix r0
	and r0, r0, #3
	cmp r0, #3
	bne fail
	vmov.f32 s0, #3.0
	bx lr

.thumb_func
tick:
	count 28
	ldr r0, [r6, #0x300]
	mix r0
	tst r0, #1
	beq 1f
	count 24
1:	ldr r0, [r5, #4]
	mix r0
	bx lr

.thumb_func
svc_handler:
	count 20
	bx lr

.thumb_func
fail:
	ldr r0, =ram
	movs r1, #1
	str r1, [r0]
	b .
