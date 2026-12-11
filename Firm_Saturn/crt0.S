!
! Bart's Custom Sega Saturn Start-Up Code
! Bart Trzynadlowski, 2001
! Public domain
!
! For use with the GNU C Compiler. This code has been tested with gcc version
! cygnus-2.7-96q3.
!
! Make sure this is the first file linked into your project, so that it is at
! the very beginning. Use the BART.LNK linker script. Load the resulting
! binary at 0x6004000 on the Sega Saturn and begin execution there.
!

.section .text

!
! Entry point
!
.global start
.align	4
start:
	bra		_next_start
	nop

_func_table:
	.long	0x00000000
	.long	0x00000000
	.long	0x00000000
	.long	0x00000000
	.long	0x00000000
	.long	0x00000000
	.long	0x00000000
	.long	0x00000000
	.long	0x00000000
	.long	0x00000000
	.long	0x00000000
	.long	0x00000000
	.long	0x00000000
	.long	0x00000000
	.long	0x00000000
	.long	0x00000000

_next_start:
	! Disable interrupts
	mov     #0xf,r0
	shll2   r0
	shll2   r0
	ldc     r0,sr

	! set ASR0
	mov.l   asr0_ptr, r0
	mov.l	asr0_val, r1
	mov.l	r1, @r0
	mov		#0x13, r1
	mov.l	r1, @(8,r0)

!	! Relocate self
!	mova	_real, r0
!	mov.l	start_ptr, r1
!_real:
!	shlr8	r0
!	shll8	r0
!	cmp/eq	r1, r0
!	bt		_clear_bss

!	mov.l	end_ptr, r2
!1:
!	mov.l	@r0, r3
!	mov.l	r3, @r1
!	add		#4, r0
!	add		#4, r1
!	cmp/hs	r2, r1
!	bf		1b

_clear_bss:
	! Clear BSS
	mov.l   bss_start,r0
	mov.l   bss_end,r1
	mov     #0,r2
1:
	mov.b   r2,@r0
	add     #1,r0
	cmp/hs  r1,r0
	bf		1b

    ! Set initial stack pointer. Stack is from 0x6002000-0x6003FFF
    mov.l   stack_ptr,r15
    ! Jump to _main()
    mov.l   main_ptr,r0
    jsr		@r0
    nop

    ! Once _main() has terminated, disable interrupts and loop infinitely
    mov     #0xf,r0
    shll2   r0
    shll2   r0
    ldc     r0,sr
end:
    bra     end
    nop

.align	4

start_ptr:  .long start
end_ptr:    .long __ip_end
main_ptr:   .long __main
stack_ptr:  .long __stack_end
bss_start:  .long __bss_start
bss_end:    .long __bss_end
asr0_ptr:   .long 0x25fe00b0
asr0_val:   .long 0x38803880


! A+B+C+Start in a game: the game calls the BIOS vector at 0x0600026C, which read_1st() points
! here. Interrupts off, the A-bus wait states back, the menu's own stack (the game's may be in
! the work RAM menu_return() clears), then menu_return(), which doesn't come back.
.global _menu_return_entry
.align	2
_menu_return_entry:
	mov     #0xf,r0
	shll2   r0
	shll2   r0
	ldc     r0,sr
	mov.l   asr0_ptr2, r0
	mov.l	asr0_val2, r1
	mov.l	r1, @r0
	mov.l   stack_ptr2,r15
	mov.l   return_ptr,r0
	jmp		@r0
	nop

.align	4
asr0_ptr2:  .long 0x25fe00b0
asr0_val2:  .long 0x38803880
stack_ptr2: .long __stack_end
return_ptr: .long _menu_return


!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!

