!
! Start-up for a SAROO menu app (Firm_Saturn/app_api.h): loaded at 0x06004000 and called by
! the menu as  void start(const APP_API *api).  Clears the app's .bss and calls
! app_main(api). Returning goes back to the menu's app_run(), which calls app_exit() (back to
! the main menu). The app runs on the menu's stack.
!

.section .text.start
.global start
.align	2
start:
	sts.l	pr, @-r15
	mov.l	r14, @-r15
	mov	r4, r14			! the menu's APP_API

	mov.l	bss_start, r0
	mov.l	bss_end, r1
	mov	#0, r2
1:
	cmp/hs	r1, r0
	bt	2f
	mov.b	r2, @r0
	bra	1b
	add	#1, r0
2:
	mov.l	main_ptr, r0
	jsr	@r0
	mov	r14, r4			! (delay slot) app_main(api)

	mov.l	@r15+, r14
	lds.l	@r15+, pr
	rts
	nop

.align	4
bss_start:	.long __bss_start
bss_end:	.long __bss_end
main_ptr:	.long _app_main
