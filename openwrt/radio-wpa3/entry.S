/* Each redirected function starts with a 4 byte push, which is run here
 * before going on behind it. The last 1 keeps the processor in Thumb state. build.py checks the bytes in the firmware. */
	.syntax unified
	.thumb
	.section .text.entry, "ax"
	.macro orig name, addr, regs:vararg
	.global \name
	.thumb_func
\name:
	push.w	{\regs}
	ldr.w	pc, 1f
	.balign	4
1:	.word	\addr + 4 + 1
	.endm

	orig orig_ap_auth, 0x241000, r4, r5, r6, r7, r8, r9, r10, r11, lr
	orig orig_rsn_parse, 0x237b18, r4, r5, r6, r7, r8, r9, r10, r11, lr
	orig orig_rsn_build, 0x2375f4, r4, r5, r6, r7, r8, r9, r10, r11, lr
	orig orig_ioctl, 0x233950, r4, r5, r6, r7, r8, r9, r10, lr

/* An associated station with protected management frames that starts again gets
 * an open authentication answer from the firmware right away, whatever type it
 * asked for. Only for open authentication, or SAE cannot start again. Here lr
 * is the station and r8 the type; build.py puts a jump in place of the
 * "cmp lr, #0" at 0x26dafa. */
	.global wpa3_auth_again
	.thumb_func
wpa3_auth_again:
	cmp	lr, #0
	beq	2f
	cmp	r8, #0
	bne	2f
	ldr.w	pc, 3f
2:	ldr.w	pc, 4f
	.balign	4
3:	.word	0x26db00 + 1
4:	.word	0x26db32 + 1
