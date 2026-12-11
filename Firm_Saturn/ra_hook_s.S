! The achievements hook's interrupt wrappers and its frame (ra_hook.c, ra_runs.h,
! devdocs/12-achievements.md).
!
! Vectors 0x40 and 0x41 (V-blank-in, V-blank-out) hold these while a game runs. Each runs the
! game's own handler first and does the hook's work after it: it keeps r0, pushes a frame like
! the one the CPU pushed (SR, and the tail here as the return address) and jumps to the game's
! handler with every register as it found it. The handler's rte lands in the tail, which keeps
! the registers, does the frame, puts everything back and returns to the game through the CPU's
! own frame. The game's handler sees exactly its usual stack. (The first build set r4 in the
! delay slot before keeping it, so every V-blank changed the game's r4: Astal crashed at once,
! 2026-10-26.)
!
! The frame is here, not in C, since 2026-10-29 23:48. The hook's code is fetched from the
! cartridge every frame, a 16-byte cache line at a time (~10 us a line: the game's code has
! pushed it out of the cache since), and the C frame ran ~1.5 KB of it, ~100 lines: about 1 ms of
! its 1.59, the rest being the reads. Dragon Force's opening movie stuck with it (and with the
! same work done but nothing sent to the MCU, so it was the time). This does the same in ~55
! lines, the rare work out of line (a block's second pass, the first frame, the Y page's
! figures, DIV and MOD). What it does is ra_runs.h's: rr_frame(), rr_refresh(), re_frame(), in
! that order, then the frame's end record. The PC check (devdocs/12) runs this very code,
! instruction by instruction, against ra_runs.h on every set's watch list.
!
! Registers: the tail keeps r1-r7, MACL, MACH and PR on the game's stack (44 bytes with the r0
! the entry kept, as the idle hook's that ran: on the game's stack the C hook's ~140 bytes froze
! Dragon Force after the SEGA screen), then r8-r14 on the hook's own stack in cartridge SDRAM
! (RA_HOOK_STACK). The work runs at the V-blank's interrupt level: nothing of the game's but
! V-blank-in nests on the hook's stack. Through the frame: r12 the hash's multiplier (K), r13
! the frame's low 16 bits (in each record's head), r14 the next record's slot, MACH the frame's
! records (.Llog counts them). The hook's arrays are read uncached (they're read once a frame;
! the cached window would push the game's lines out).

	.section .text
	.align	2
	.global	_ra_vbi_entry
	.global	_ra_vbo_entry

! ra_hook.h's numbers (this file has no preprocessor): the PC check uses ra_hook.h's and would
! catch one out of step
	.equ	RA_WORDS,  0x223e2000      ! RA_WORDS_ADDR: +0 the MCU's word list (little-endian)
	.equ	RUNH,      RA_WORDS+0x1800 ! RA_WORDS_RUNH
	.equ	STREAM,    RA_WORDS+0x2400 ! RA_WORDS_STREAM
	.equ	ELAST,     RA_WORDS+0x3000 ! RA_WORDS_ELAST
	.equ	BLKH,      RA_WORDS+0x3500 ! RA_WORDS_BLKH
	.equ	ENT,       RA_WORDS+0x3680 ! RA_WORDS_ENT
	.equ	BLKS,      RA_WORDS+0x44c0 ! RA_WORDS_BLKS
	.equ	IDX,       RA_WORDS+0x4800 ! RA_WORDS_IDX
	.equ	EPREV,     RA_WORDS+0x5400 ! RA_WORDS_EPREV
	.equ	EPRIOR,    RA_WORDS+0x5900 ! RA_WORDS_EPRIOR
	.equ	STAT,      0x223ebf00      ! RA_WATCH_ADDR + RA_STAT
	.equ	LOG,       0x223ec000      ! RA_LOG_ADDR
	.equ	RING,      LOG+0x20        ! + RA_LOG_HDR
	.equ	RING_END,  RING+1500*8     ! RA_LOG_RECORDS
	.equ	STATE,     0x223ebd00      ! RA_WATCH_ADDR + RA_WATCH_STATE: RA_STATE (ra_hook.c)
	.equ	S_FRAME,   0
	.equ	S_PTR,     4
	.equ	S_WRIT,    8
	.equ	S_COUNT,   12
	.equ	S_WORDS,   16
	.equ	S_RUNS,    20
	.equ	S_RNEXT,   24
	.equ	S_FIRST,   28
	.equ	S_VBO,     32
	.equ	S_BOOST,   36
	.equ	S_MAX,     40

! a little-endian word for the MCU
	.macro	BSWAP r
	swap.b	\r,\r
	swap.w	\r,\r
	swap.b	\r,\r
	.endm

! vector 0x40
_ra_vbi_entry:
	mov.l	r0,@-r15
	stc	sr,r0
	mov.l	r0,@-r15
	mov.l	.Lvbi_tail,r0
	mov.l	r0,@-r15
	mov.l	.Lvbi_next,r0
	mov.l	@r0,r0
	jmp	@r0
	mov.l	@(8,r15),r0
	.align	2
.Lvbi_tail:
	.long	_ra_after_vbi
.Lvbi_next:
	.long	_ra_vbi_next

! vector 0x41
_ra_vbo_entry:
	mov.l	r0,@-r15
	stc	sr,r0
	mov.l	r0,@-r15
	mov.l	.Lvbo_tail,r0
	mov.l	r0,@-r15
	mov.l	.Lvbo_next,r0
	mov.l	@r0,r0
	jmp	@r0
	mov.l	@(8,r15),r0
	.align	2
.Lvbo_tail:
	.long	_ra_after_vbo
.Lvbo_next:
	.long	_ra_vbo_next

! After the game's V-blank-in handler (@r15: the r0 kept, then the CPU's frame). The frame is
! V-blank-out's, which sets S_VBO to 1, and V-blank-in sets it back to 0, so V-blank-in finds a
! 0 only when no V-blank-out came since the last: a game that masks it in the SCU. Then the frame
! is done here. (The C hook's V-blank-in called ra_tick() every time, ~0.1 ms of the vblank.)
	.global	_ra_after_vbi
_ra_after_vbi:
	mov.l	r1,@-r15
	mov.l	.Lvbo_flag,r1
	mov.l	@r1,r0
	tst	r0,r0
	bt	.Lsave                      ! no V-blank-out since: the frame here (r0, r1 kept)
	mov	#0,r0
	mov.l	r0,@r1
	mov.l	@r15+,r1
	mov.l	@r15+,r0
	rte
	nop
	.align	2
.Lvbo_flag:
	.long	STATE+S_VBO

! An RA address's work RAM (real() in C): r5 the address, r1 its bytes; r6 the real address of
! RA address 0 there (the real byte of RA byte x is at r6 + (x ^ 1), an aligned word's at r6 + x),
! T set when they aren't all in work RAM; r0 used.
.Lreal:
	mov.l	.Lfffff,r6
	and	r5,r6
	add	r1,r6
	mov.l	.L1M,r0
	cmp/hi	r0,r6                       ! past its megabyte
	bt	1f
	cmp/hs	r0,r5
	mov.l	.Llow,r6
	bf	1f                          ! low work RAM (T clear)
	shll	r0
	cmp/hs	r0,r5                       ! past work RAM
	mov.l	.Lhigh,r6
1:	rts
	nop

! A record: r1 its number (the MCU's word, nw + entry, or RA_LOG_END), r0 the value. Into the
! slot at r14 (the head (number << 16) | the frame's low bits, both little-endian), r14 on (to
! the ring's start past its end), MACH counted; r1 used.
.Llog:
	shll16	r1
	or	r13,r1
	BSWAP	r1
	mov.l	r1,@r14
	swap.b	r0,r1
	swap.w	r1,r1
	swap.b	r1,r1
	mov.l	r1,@(4,r14)
	sts	mach,r1
	add	#1,r1
	lds	r1,mach
	mov.l	.Lring_end,r1
	add	#8,r14
	cmp/eq	r1,r14
	bf	1f
	mov.l	.Lring,r14
1:	rts
	nop

! The free-running timer (frt() in C): r0; r1 used
.Lfrt:
	mov.w	.Lfrc,r1
	mov.b	@r1+,r0                     ! FRCH, which latches FRCL
	mov.b	@r1,r1
	extu.b	r1,r1
	shll8	r0
	or	r1,r0
	rts
	extu.w	r0,r0
.Lfrc:
	.word	0xfe12                      ! 0xFFFFFE12

! After the game's V-blank-out handler: the frame.
	.global	_ra_after_vbo
_ra_after_vbo:
	mov.l	r1,@-r15
	mov.l	.Lvbo_flag2,r1
	mov	#1,r0
	mov.l	r0,@r1                      ! (V-blank-in leaves the frame to it)
.Lsave:
	mov.l	r2,@-r15                    ! on the game's stack (work RAM, fast): with r0 and r1,
	mov.l	r3,@-r15                    ! 44 bytes
	mov.l	r4,@-r15
	mov.l	r5,@-r15
	mov.l	r6,@-r15
	mov.l	r7,@-r15
	sts.l	macl,@-r15
	sts.l	mach,@-r15
	sts.l	pr,@-r15
	mov	r15,r1
	mov.l	.Lstack,r15                 ! the hook's own stack
	mov.l	r1,@-r15                    ! the game's stack pointer, to go back to
	mov.l	r8,@-r15
	mov.l	r9,@-r15
	mov.l	r10,@-r15
	mov.l	r11,@-r15
	mov.l	r12,@-r15
	mov.l	r13,@-r15
	mov.l	r14,@-r15
	bsr	.Lfrt
	add	#-12,r15                    ! @r15: the first frame's flag, then t2; @4: t0; @8: (t1-t0) << 16 | the words' records
	mov.l	.Lstate,r13
	mov.l	@(S_FIRST,r13),r1
	mov.l	r0,@(4,r15)
	mov.l	r1,@r15
	! the CD level's boost (ra_boost(), ra_hook.c), when what the MCU asks and what's done differ
	mov.l	.Lstat_bc,r1
	mov.l	@r1,r0
	mov.l	@(S_BOOST,r13),r1
	tst	r0,r0
	movt	r0
	tst	r1,r1
	movt	r1
	cmp/eq	r0,r1
	bt	1f
	mov.l	.Lboost,r0
	jsr	@r0
	nop
1:	mov.l	@(S_FRAME,r13),r0
	mov.l	@(S_PTR,r13),r14
	mov.l	@(S_RUNS,r13),r11
	extu.w	r0,r13
	mov	#0,r1
	lds	r1,mach
	mov.l	.Lstream,r8
	mov	#-32,r9
	mov	#-4,r5
	mov.l	.Lblkh,r10
	mov.l	.LK,r12
	mov.l	@r15,r0
	tst	r0,r0
	bt	.Lp1_block
	bra	.Lall                       ! the first frame: every run logged
	nop

	! The plain words (rr_frame()): per block of 8 runs the hash of its words in one chain,
	! against its hash as last logged. r8 the stream, r4 the word after the last run (the next
	! run starts its gap on), r9 -32 (a run's code from there up is RR_ESC's: its start in the
	! next two), r5 -4, r10 the block's hash as last logged, r11 the runs left, r7 the block's
	! runs left, r6 its hash so far, r3 the run's words left.
.Lp1_block:
	tst	r11,r11
	bt	.Lp1_done
	mov	#8,r7
	cmp/hs	r7,r11
	bt	1f
	mov	r11,r7
1:	sub	r7,r11
	mov.l	.LH0,r6
.Lp1_run:
	mov.w	@r8+,r0
	cmp/hs	r9,r0
	bt	.Lp1_esc
	extu.w	r0,r2
	shlr2	r2
	shlr	r2
	and	r5,r2                       ! the gap in bytes: (code >> 5) * 4
	add	r2,r4
.Lp1_go:
	and	#31,r0
	add	#1,r0
	mov	r0,r3
2:	mov.l	@r4+,r0                     ! h = (h ^ v) * K; h ^= h >> 16 (rr_hm())
	xor	r0,r6
	mul.l	r12,r6
	dt	r3
	sts	macl,r6
	mov	r6,r0
	shlr16	r0
	bf/s	2b
	xor	r0,r6
	dt	r7
	bf	.Lp1_run
	mov.l	@r10+,r0
	cmp/eq	r0,r6
	bt	.Lp1_block
	bsr	.Lpass2                     ! moved: its runs' own hashes, the moved ones logged
	nop
	mov	#-32,r9                     ! (pass 2's to use)
	bra	.Lp1_block
	mov	#-4,r5
.Lp1_esc:
	mov.w	@r8+,r2                     ! RR_ESC: its start word, in work RAM's other half or far on
	shll16	r2
	mov.w	@r8+,r1
	extu.w	r1,r1
	or	r1,r2
	shll2	r2
	mov.l	.L1M,r1
	cmp/hs	r1,r2
	mov.l	.Llow,r4
	bf	1f
	mov.l	.Lhigh,r4
1:	bra	.Lp1_go
	add	r2,r4
.Lp1_done:
	bsr	.Lfrt
	nop
	mov.l	@(4,r15),r1
	sub	r1,r0
	shll16	r0
	sts	mach,r1
	extu.w	r1,r1
	or	r1,r0
	mov.l	r0,@(8,r15)

	! The refresh (rr_refresh()): one number a frame logged though unchanged, in turn, the
	! words' then the entries'. r11 nw, r10 n (kept for the entries).
	mov.l	.Lstate,r2
	mov.l	@(S_RNEXT,r2),r3
	mov.l	@(S_WORDS,r2),r11
	mov.l	@(S_COUNT,r2),r10
	mov	r3,r1
	add	#1,r1
	mov	r10,r0
	add	r11,r0
	cmp/hs	r0,r1
	bf	1f
	mov	#0,r1
1:	mov.l	r1,@(S_RNEXT,r2)
	cmp/hs	r11,r3
	bt	3f
	mov.l	.Lwords,r0                  ! a word: its address from the MCU's list, its value now
	mov	r3,r1
	shll2	r1
	mov.l	@(r0,r1),r5
	BSWAP	r5
	shlr2	r5
	shll2	r5
	bsr	.Lreal
	mov	#4,r1
	bt	5f                          ! outside work RAM: not in the runs, not logged
	mov	r5,r0
	bra	4f
	mov.l	@(r0,r6),r0
3:	mov	r3,r0                       ! an entry: its value as last logged
	sub	r11,r0
	shll2	r0
	mov.l	.Lelast,r1
	mov.l	@(r0,r1),r0
4:	bsr	.Llog
	mov	r3,r1
5:
	! The entries (re_frame()), in order: r8 the packed one (8 bytes), r9 its RE_LAST, r10 the
	! ones left, r11 its record's number (nw + i), r12 the first frame's flag. In the loop: r7
	! the entry's first word, r6 c, r5 a, r4 the value, r3 its value as last logged.
	mov.l	@r15,r12
	mov.l	.Lent,r8
	mov.l	.Lelast,r9
	tst	r10,r10
	bt	.Le_done
.Le_loop:
	mov.l	@r8+,r7                     ! a | kind << 21 | size << 24 | op << 27 | RE_KEEP
	mov.l	@r8+,r6
	mov.l	@r9,r3
	mov.l	.Lamask,r5
	and	r7,r5
	mov	r7,r0
	shlr16	r0
	shlr2	r0
	shlr2	r0
	shlr	r0
	and	#7,r0                       ! kind
	tst	r0,r0
	bt/s	.Le_have                    ! 0: reads 0 (outside work RAM)
	mov	#0,r4
	cmp/eq	#1,r0
	bt	.Le_read                    ! READ: at a
	mov	r5,r2                       ! the others: entry a's value (0 when a comes later), this
	shll2	r2                          ! frame's or, for an INDIRECT_PREV, the frame before's
	mov.l	.Lelast,r1
	add	r1,r2
	cmp/hs	r9,r2
	bt	2f
	cmp/eq	#4,r0
	bf	7f
	mov.w	.Lprev_d,r1
	add	r1,r2
7:	cmp/eq	#6,r0                       ! INDIRECT_PRIOR: the value before its last change
	bf	7f
	mov.w	.Lprior_d,r1
	add	r1,r2
7:	cmp/eq	#7,r0                       ! PAST: the frame before's (c 0) or before its last change
	bf	1f
	tst	r6,r6
	bt	8f
	mov.w	.Lprior_d,r1
	bra	1f
	add	r1,r2
8:	mov.w	.Lprev_d,r1
	add	r1,r2
1:	mov.l	@r2,r4
2:	cmp/eq	#2,r0
	bt	.Le_arith
	cmp/eq	#5,r0
	bt	.Le_run                     ! RUN: a run's head
	cmp/eq	#7,r0
	bt	.Le_have                    ! PAST: that value, as it is
	mov	r4,r5                       ! the pointer reads: at its value plus c
	add	r6,r5
.Le_read:
	! read_size(a, size): its bytes, little-endian from the last down or big-endian up; 0
	! when any is outside work RAM. RA byte x is the real byte at x ^ 1.
	mov	r7,r0
	shlr16	r0
	shlr8	r0
	and	#7,r0                       ! size
	mov	#0,r4
	cmp/eq	#7,r0
	bt	.Le_have
	mov	#3,r1
	cmp/hi	r1,r0                       ! T: big-endian (4-6)
	mov	r0,r1
	add	#1,r1                       ! bytes: size + 1
	bf	1f
	add	#-3,r1                      ! ... or size - 2
1:	bsr	.Lreal
	movt	r2                          ! the step: 1 up (big-endian), or (below) -1
	bt	.Le_have                    ! not all in work RAM: 0
	tst	r2,r2
	bf	3f
	mov	#-1,r2
	add	r1,r5
	add	#-1,r5                      ! little-endian: from its last byte
3:	mov	r5,r0
	xor	#1,r0
	mov.b	@(r0,r6),r0
	extu.b	r0,r0
	shll8	r4
	or	r0,r4
	dt	r1
	bf/s	3b
	add	r2,r5
.Le_have:
	mov	r7,r0                       ! RE_KEEP (bit 30): its value the frame before kept
	shll	r0
	shll	r0
	bf	1f
	mov.w	.Lprev_d,r0
	mov.l	r3,@(r0,r9)
1:	cmp/eq	r3,r4
	bt	4f                          ! the same: logged on the first frame only
	mov	r7,r0                       ! moved: RE_KEEPP (bit 31): its value before kept (the prior)
	shll	r0
	bf	2f
	mov.w	.Lprior_d,r0
	bra	2f
	mov.l	r3,@(r0,r9)
4:	tst	r12,r12
	bt	3f
2:	mov.l	r4,@r9                      ! moved (or the first frame): logged
	mov	r4,r0
	bsr	.Llog
	mov	r11,r1
3:
.Le_next:
	add	#4,r9
	dt	r10
	bt/s	.Le_done
	add	#1,r11
	bra	.Le_loop
	nop
	.align	2
.Lprev_d:
	.word	EPREV-ELAST                 ! (mov.w reaches 510 bytes on: here, within the loop's reach)
.Lprior_d:
	.word	EPRIOR-ELAST
.Le_run:
	! RUN (kind 5; re_frame()'s head, 2026-10-30): r4 the parent's value, r6 c | count << 24,
	! r7 with the entries' size in bits 24-26, r3 the hash as last checked. The aligned words
	! covering the count reads of that size at the parent's value plus c are hashed as the
	! plain words are (r4; 0 when they aren't all in work RAM): the same, and not the first
	! frame, and the count entries after it are skipped (their values are what they logged
	! last); else the hash is kept (never logged) and they run as usual. r7 the count after;
	! r0-r2, r5, r6 used.
	mov	r7,r0
	shlr16	r0
	shlr8	r0
	and	#7,r0                       ! the entries' size code
	mov	#3,r1
	cmp/hi	r1,r0                       ! T: big-endian (4-6)
	mov	r0,r1
	add	#1,r1                       ! a read's bytes: size + 1
	bf	1f
	add	#-3,r1                      ! ... or size - 2
1:	mov	r6,r7
	shlr16	r7
	shlr8	r7                          ! the count
	mul.l	r1,r7
	mov	#-1,r0
	shlr8	r0
	and	r0,r6                       ! the first offset
	mov	r4,r5
	add	r6,r5                       ! the first byte's RA address
	sts	macl,r2                     ! the span: count reads' bytes
	mov	r2,r1
	bsr	.Lreal
	mov	#0,r4
	bt	.Lrun_cmp                   ! not all in work RAM: the hash 0
	add	r5,r2
	add	#-1,r2
	shlr2	r2
	shll2	r2
	add	r6,r2                       ! the last word's real address
	shlr2	r5
	shll2	r5
	add	r6,r5                       ! the first's
	mov.l	.LH0,r4
	mov.l	.LK,r1
1:	mov.l	@r5+,r0                     ! h = (h ^ v) * K; h ^= h >> 16 (rr_hm())
	xor	r0,r4
	mul.l	r1,r4
	cmp/hi	r2,r5
	sts	macl,r4
	mov	r4,r0
	shlr16	r0
	bf/s	1b
	xor	r0,r4
.Lrun_cmp:
	cmp/eq	r3,r4
	bf	1f
	tst	r12,r12
	bf	1f
	mov	r7,r0                       ! the same: its entries skipped
	shll2	r0
	add	r0,r9
	shll	r0
	add	r0,r8
	add	r7,r11
	bra	.Le_next
	sub	r7,r10
1:	bra	.Le_next
	mov.l	r4,@r9                      ! moved (or the first frame): the hash kept
.Le_arith:
	! ARITH: r4 the parent's value, r6 c, the op in bits 27-29. AND first: the pointer masks
	mov	r7,r0
	shlr16	r0
	shlr8	r0
	shlr2	r0
	shlr	r0
	and	#7,r0
	cmp/eq	#4,r0
	bf	1f
	bra	.Le_have
	and	r6,r4                       ! AND
1:	tst	r0,r0
	bf	1f
	bra	.Le_have
	add	r6,r4                       ! ADD
1:	cmp/eq	#1,r0
	bf	1f
	bra	.Le_have
	sub	r6,r4                       ! SUB
1:	bra	.Le_arith2
	nop

.Le_done:
	! The frame's end record, its value the frame's number; the state
	bsr	.Lfrt
	nop
	mov.l	r0,@r15                     ! t2
	mov.l	.Lstate,r2
	mov.l	@(S_FRAME,r2),r0
	bsr	.Llog
	mov	#-1,r1                      ! RA_LOG_END
	mov.l	.Lstate,r2
	mov.l	@(S_FRAME,r2),r3
	add	#1,r3
	mov.l	r3,@(S_FRAME,r2)
	mov.l	r14,@(S_PTR,r2)
	mov.l	@(S_WRIT,r2),r4
	sts	mach,r0
	add	r0,r4
	mov.l	r4,@(S_WRIT,r2)
	tst	r12,r12
	bt	1f
	mov	#0,r0
	mov.l	r0,@(S_FIRST,r2)
1:	bsr	.Lfrt
	nop
	mov.l	@(4,r15),r1
	sub	r1,r0
	extu.w	r0,r5                       ! this frame's time, from the start of the work
	mov.l	.Lstate,r2
	mov.l	@(S_MAX,r2),r1
	cmp/hi	r1,r5
	bf	1f
	mov.l	r5,@(S_MAX,r2)
	mov	r5,r0
	BSWAP	r0
	mov.l	.Llog_m,r1
	mov.l	r0,@(0x10,r1)               ! the most
1:	mov	r3,r0                       ! the Y page's figures every 16th frame, on the one after
	and	#15,r0                      ! the 16th: frame & 15 == 1 (r3 is frame + 1)
	cmp/eq	#2,r0
	bf	.Lfig_done
	bra	.Lfigures
	nop
.Lfig_done:
	BSWAP	r4
	mov.l	.Llog_m,r1
	mov.l	r4,@r1                      ! the records written: last, what it counts is complete
	add	#12,r15
	mov.l	@r15+,r14
	mov.l	@r15+,r13
	mov.l	@r15+,r12
	mov.l	@r15+,r11
	mov.l	@r15+,r10
	mov.l	@r15+,r9
	mov.l	@r15+,r8
	mov.l	@r15+,r1
	mov	r1,r15                      ! back on the game's stack
	lds.l	@r15+,pr
	lds.l	@r15+,mach
	lds.l	@r15+,macl
	mov.l	@r15+,r7
	mov.l	@r15+,r6
	mov.l	@r15+,r5
	mov.l	@r15+,r4
	mov.l	@r15+,r3
	mov.l	@r15+,r2
	mov.l	@r15+,r1
	mov.l	@r15+,r0
	rte
	nop
	.align	2
.Lvbo_flag2:
	.long	STATE+S_VBO
.Lstack:
	.long	0x023e8000                  ! RA_HOOK_STACK
.Lstate:
	.long	STATE
.Lstat_bc:
	.long	STAT+0xbc
.Lboost:
	.long	_ra_boost
.Lstream:
	.long	STREAM
.Lblkh:
	.long	BLKH
.LK:
	.long	0x9e3779b1
.Lwords:
	.long	RA_WORDS
.Lelast:
	.long	ELAST
.Lent:
	.long	ENT
.Lamask:
	.long	0x1fffff
.Lfffff:
	.long	0xfffff
.Llog_m:
	.long	LOG
.L1M:
	.long	0x100000
.Llow:
	.long	0x20200000
.Lhigh:
	.long	0x25f00000
.LH0:
	.long	0x811c9dc5
.Lring_end:
	.long	RING_END
.Lring:
	.long	RING

! ---------------------------------------------------------------------------------------------
! Out of the every-frame lines

	.align	2
.Le_arith2:
	cmp/eq	#5,r0
	bf	1f
	bra	.Le_have
	xor	r6,r4                       ! XOR
1:	cmp/eq	#2,r0
	bf	1f
	mul.l	r6,r4
	bra	.Le_have
	sts	macl,r4                     ! MULT
1:	cmp/eq	#7,r0
	bf	1f
	sub	r4,r6
	bra	.Le_have
	mov	r6,r4                       ! SUBFROM: c - v
1:	mov.l	r3,@-r15                    ! DIV, MOD: ra_arith() (ra_hook.c; r4 v, r5 op, r6 c),
	mov.l	r7,@-r15                    ! r3, r7 and MACH kept
	sts.l	mach,@-r15
	mov.l	.Larith,r1
	jsr	@r1
	mov	r0,r5
	mov	r0,r4
	lds.l	@r15+,mach
	mov.l	@r15+,r7
	bra	.Le_have
	mov.l	@r15+,r3

	! The first frame: every block's second pass, every run logged
.Lall:
	tst	r11,r11
	bt	.Lall_done
	mov	#8,r0
	cmp/hs	r0,r11
	bt	1f
	mov	r11,r0
1:	sub	r0,r11
	add	#4,r10
	bsr	.Lpass2
	nop
	bra	.Lall
	nop
.Lall_done:
	bra	.Lp1_done
	nop

	! A block's second pass (rr_block()): r10 is past its hash, r11 the runs after it. Each run's
	! hash against its own as last logged (RR_RUNH); one that moved, or every one on the first
	! frame, logged, every word, its new hash that of the values logged; the block's hash the
	! chain of the values logged or read. r4, r8, r10, r11 kept; in it r8 the stream, r4 the word
	! after the last run, r9 the run's length, r10 the words' numbers (RR_IDX), r11 the run's
	! hash, r7 the runs left, r6 the block's hash, r5 the run's, r2 the block's before the run.
.Lpass2:
	sts.l	pr,@-r15
	mov.l	r4,@-r15
	mov.l	r8,@-r15
	mov.l	r10,@-r15
	mov.l	r11,@-r15
	mov.l	.Lblkh_r,r0
	mov	r10,r1
	add	#-4,r1
	sub	r0,r1                       ! block * 4
	mov	r1,r2
	shll	r2                          ! its first run
	mov	r2,r11
	shll2	r11
	mov.l	.Lrunh,r0
	add	r0,r11
	mov.l	.Lstate_r,r0
	mov.l	@(S_RUNS,r0),r7
	mov.l	@r15,r0
	sub	r0,r7
	sub	r2,r7                       ! its runs
	mov.l	.Lblks,r0
	shll	r1
	add	r1,r0
	mov.l	@(4,r0),r4                  ! RR_BLKS: the end of the run before it
	mov.l	@r0,r1                      ! ... its stream offset | its first word's place << 16
	extu.w	r1,r8
	shll	r8
	mov.l	.Lstream_r,r0
	add	r0,r8
	shlr16	r1
	shll	r1
	mov.l	.Lidx,r10
	add	r1,r10
	add	#1,r4
	shll2	r4                          ! the word after that run, its address
	mov.l	.L1M_r,r1
	cmp/hs	r1,r4
	mov.l	.Llow_r,r0
	bf	1f
	mov.l	.Lhigh_r,r0
1:	add	r0,r4
	mov.l	.LH0_r,r6
.Lp2_run:
	mov.w	@r8+,r0
	mov	#-32,r1
	cmp/hs	r1,r0
	bt	.Lp2_esc
	extu.w	r0,r2
	shlr2	r2
	shlr	r2
	mov	#-4,r1
	and	r1,r2
	add	r2,r4
.Lp2_go:
	and	#31,r0
	add	#1,r0
	mov	r0,r9
	mov	r0,r3
	mov	r6,r2
	mov.l	.LH0_r,r5
2:	mov.l	@r4+,r0                     ! the run's hash and the block's
	xor	r0,r5
	mul.l	r12,r5
	sts	macl,r5
	mov	r5,r1
	shlr16	r1
	xor	r1,r5
	xor	r0,r6
	mul.l	r12,r6
	sts	macl,r6
	mov	r6,r1
	shlr16	r1
	dt	r3
	bf/s	2b
	xor	r1,r6
	mov.l	@r11,r1
	cmp/eq	r1,r5
	bf	3f
	mov.l	@(20,r15),r0                ! (the first frame's flag)
	tst	r0,r0
	bf	3f
	add	r9,r10                      ! the same: past its words' numbers
	bra	4f
	add	r9,r10
3:	mov	r9,r0                       ! moved: from its first word again, logged
	shll2	r0
	sub	r0,r4
	mov	r2,r6
	mov.l	.LH0_r,r5
	mov	r9,r3
5:	mov.l	@r4+,r0
	xor	r0,r5
	mul.l	r12,r5
	sts	macl,r5
	mov	r5,r1
	shlr16	r1
	xor	r1,r5
	xor	r0,r6
	mul.l	r12,r6
	sts	macl,r6
	mov	r6,r1
	shlr16	r1
	xor	r1,r6
	bsr	.Llog
	mov.w	@r10+,r1                    ! its number in the list
	dt	r3
	bf	5b
	mov.l	r5,@r11
4:	add	#4,r11
	dt	r7
	bf	.Lp2_run
	mov.l	@(4,r15),r0
	add	#-4,r0
	mov.l	r6,@r0                      ! the block's hash
	mov.l	@r15+,r11
	mov.l	@r15+,r10
	mov.l	@r15+,r8
	mov.l	@r15+,r4
	lds.l	@r15+,pr
	rts
	nop
.Lp2_esc:
	mov.w	@r8+,r2
	shll16	r2
	mov.w	@r8+,r1
	extu.w	r1,r1
	or	r1,r2
	shll2	r2
	mov.l	.L1M_r,r1
	cmp/hs	r1,r2
	mov.l	.Llow_r,r4
	bf	1f
	mov.l	.Lhigh_r,r4
1:	bra	.Lp2_go
	add	r2,r4

	! The Y page's figures (Firm_Apps/achievements): in the log's header the frames (r3), this
	! frame's time (r5) and the FRT's divider (the game's setting); in RA_STAT +D0 the words'
	! time, +D4 the entries', +D8 the words' records
.Lfigures:
	mov.l	.Llog_r,r1
	mov	r3,r0
	BSWAP	r0
	mov.l	r0,@(8,r1)
	mov	r5,r0
	BSWAP	r0
	mov.l	r0,@(12,r1)
	mov.w	.Ltcr,r2
	mov.b	@r2,r0
	and	#3,r0                       ! CKS: 8, 32, 128, or an external clock (0)
	mov	#8,r2
	cmp/eq	#3,r0
	bf	2f
	bra	3f
	mov	#0,r2
1:	shll2	r2
	add	#-1,r0
2:	tst	r0,r0
	bf	1b
3:	BSWAP	r2
	mov.l	r2,@(0x1c,r1)
	mov.l	.Lstat_d0,r1
	mov.l	@(8,r15),r2
	mov	r2,r0
	shlr16	r0
	mov	r0,r6
	BSWAP	r0
	mov.l	r0,@r1
	mov.l	@r15,r0
	mov.l	@(4,r15),r7
	sub	r7,r0
	sub	r6,r0
	extu.w	r0,r0
	BSWAP	r0
	mov.l	r0,@(4,r1)
	extu.w	r2,r0
	BSWAP	r0
	mov.l	r0,@(8,r1)
	bra	.Lfig_done
	nop
	.align	2
.Larith:
	.long	_ra_arith
.Lblkh_r:
	.long	BLKH
.Lrunh:
	.long	RUNH
.Lstate_r:
	.long	STATE
.Lblks:
	.long	BLKS
.Lstream_r:
	.long	STREAM
.Lidx:
	.long	IDX
.L1M_r:
	.long	0x100000
.Llow_r:
	.long	0x20200000
.Lhigh_r:
	.long	0x25f00000
.LH0_r:
	.long	0x811c9dc5
.Llog_r:
	.long	LOG
.Lstat_d0:
	.long	STAT+0xd0
.Ltcr:
	.word	0xfe16                      ! 0xFFFFFE16: TCR

	.global	_ra_hook_s_end
_ra_hook_s_end:                             ! (for the PC check: the end of this code)
