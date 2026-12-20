_Head:
  adr   x1, _Payload    /* Set _Entry address */
  b     _Start          /* Jump to the real code */

#if REQUIRES_KERNEL_HEADER == 1
_StackBase:
  .quad 0               /* Text Offset */

_StackSize:
  .quad FD_SIZE         /* Image Size */
  .quad 0               /* Flags */
  .quad 0               /* Reserved */
  .quad 0               /* Reserved */
  .quad 0               /* Reserved */
  .ascii "ARM\x64"      /* ARM64 Magic */
  .long 0               /* Reserved */
#endif

_Start:
  mov   x4, x1
  ldr   x5, =FD_BASE
  ldr   x6, =FD_SIZE
  cmp   x4, x5
  beq   _Entry
  b.gt  _CopyForward

  /* Check if [x4, x4+x6) overlaps [x5, x5+x6) */
  add   x7, x4, x6
  cmp   x7, x5
  b.ls  _CopyForward

_CopyBackward:
  add   x4, x4, x6
  add   x5, x5, x6
_CopyBackLoop:
  ldp   x2, x3, [x4, #-16]!
  stp   x2, x3, [x5, #-16]!
  subs  x6, x6, #16
  b.ne  _CopyBackLoop
  b     _CacheSync

_CopyForward:
  ldp   x2, x3, [x4], #16
  stp   x2, x3, [x5], #16
  subs  x6, x6, #16
  b.ne  _CopyForward

_CacheSync:
  /* Clean D-cache to PoC and invalidate I-cache for [FD_BASE, FD_BASE+FD_SIZE) */
  ldr   x4, =FD_BASE
  ldr   x6, =FD_SIZE
  add   x6, x4, x6
_CleanLoop:
  dc    civac, x4
  add   x4, x4, #64
  cmp   x4, x6
  b.lt  _CleanLoop
  dsb   sy
  ic    iallu
  dsb   sy
  isb

_Entry:
  ldr   x5, =FD_BASE
  dsb   sy
  isb
  br    x5

.ltorg
.align 4

_Payload:
