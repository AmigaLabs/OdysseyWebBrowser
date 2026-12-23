/*
 * ariaos4-arm-odyssey.ld - the link of Odyssey (a relocatable file), as clib4-exe.ld
 * has it, with the code in three sections. One
 * section of each kind, every one at address 0, so the ELF loader places a
 * handful of sections and not one per function. The constructor and
 * destructor tables keep crtbegin's head first and crtend's end last; the
 * unwind index is bounded by __exidx_start and __exidx_end for C++ exceptions,
 * and __dso_handle, which C++ static destructors name, is the data's start.
 */
SECTIONS
{
  /* Odyssey's code in three sections, each within reach of its own veneer
     pools (a Thumb branch reaches 16 MB): JavaScriptCore with WTF, WebCore,
     and the rest. The libraries are thin archives, whose members ld names by
     path: archive:member patterns do not match them. */
  .text.jsc 0 : { *(.text.jsc) *Source/JavaScriptCore/*(.text .text.* .gnu.linkonce.t.*) *Source/WTF/*(.text .text.* .gnu.linkonce.t.*) }
  .text.wc 0 : { *(.text.wc) *Source/WebCore/CMakeFiles/WebCore.dir/*(.text .text.* .gnu.linkonce.t.*) }
  .text 0 : { *(.text .text.* .gnu.linkonce.t.*) }
  .ARM.extab 0 : { *(.ARM.extab .ARM.extab.* .gnu.linkonce.armextab.*) }
  .ARM.exidx 0 : { __exidx_start = .; *(.ARM.exidx .ARM.exidx.* .gnu.linkonce.armexidx.*) __exidx_end = .; }
  .rodata 0 : { *(.rodata .rodata.* .gnu.linkonce.r.*) }
  .ctors 0 : { KEEP(*crtbegin.o(.ctors)) KEEP(*(EXCLUDE_FILE(*crtend.o) .ctors)) KEEP(*(SORT(.ctors.*))) KEEP(*crtend.o(.ctors)) }
  .dtors 0 : { KEEP(*crtbegin.o(.dtors)) KEEP(*(EXCLUDE_FILE(*crtend.o) .dtors)) KEEP(*(SORT(.dtors.*))) KEEP(*crtend.o(.dtors)) }
  .init_array 0 : { KEEP(*crtbegin.o(.init_array)) KEEP(*(SORT(.init_array.*))) KEEP(*(EXCLUDE_FILE(*crtend.o) .init_array)) KEEP(*crtend.o(.init_array)) }
  .fini_array 0 : { KEEP(*crtbegin.o(.fini_array)) KEEP(*(SORT(.fini_array.*))) KEEP(*(EXCLUDE_FILE(*crtend.o) .fini_array)) KEEP(*crtend.o(.fini_array)) }
  .data 0 : { PROVIDE(__dso_handle = .); *(.data .data.* .gnu.linkonce.d.*) }
  .bss 0 : { *(.bss .bss.* .gnu.linkonce.b.* COMMON) }
  /* the transactional memory clones of libstdc++: no libitm here */
  /DISCARD/ : { *(.tm_clone_table) }
}
