// PS4 fork: process entry point and SCE process parameters, replacing
// OpenOrbis' crt1.o so the eboot can declare its flexible memory size.
//
// The kernel loads the eboot's segments into the process's flexible memory
// (default 448 MiB, measured 444 MiB free with a tiny eboot), so Portal 2's
// ~330 MB of code leaves too little for the libc heap and the process is not
// started (CE-41839-5). _sceKernelMemParam's third field points at the
// flexible memory size the process asks for; the rest of the 5056 MiB game
// budget stays direct memory (runtime/ps4/vm_orbis.c backs the guest with it).
//
// Layout (same as OpenOrbis' crt1.o, which leaves every pointer null):
//   _sceProcessParam  0x50: size, "ORBI", 3 entries, SDK version, ...,
//                     +0x38 libc param, +0x40 kernel mem param, +0x48 fs param
//   _sceLibcParam     0x90: size, 0x0c entries, 1, +0x10 &sceLibcHeapSize,
//                     +0x20 &sceLibcHeapExtendedAlloc, +0x30 malloc replace,
//                     +0x38 new replace, +0x60 malloc replace for TLS
//   _sceKernelMemParam 0x30: size, +0x08 extended page table,
//                     +0x10 flexible memory size, +0x18 extended memory 1,
//                     +0x20 extended GPU page table
//
// P2_FLEXIBLE_MB: flexible memory to ask for (0: the system default).

#ifndef P2_FLEXIBLE_MB
#define P2_FLEXIBLE_MB 0
#endif

    .text
    .globl _start
    .type _start, @function
    .p2align 3
_start:
    jmp p2_start_c
    .p2align 3

    // rdi -> { int argc; char *argv[] }: __libc_start_main(main, argc, argv, _init, _fini, 0)
    .section .text.p2_start_c, "ax", @progbits
    .type p2_start_c, @function
p2_start_c:
    movl (%rdi), %esi
    leaq 8(%rdi), %rdx
    movq main@GOTPCREL(%rip), %rdi
    movq _init@GOTPCREL(%rip), %rcx
    movq _fini@GOTPCREL(%rip), %r8
    xorl %r9d, %r9d
    jmp __libc_start_main@PLT

    .weak _init
    .weak _fini

    .section .data.rel.ro._sceLibcParam, "aw", @progbits
    .p2align 3
p2_libc_param:
    .quad 0x90
    .long 0x0c
    .long 1
    .quad p2_libc_heap_size
    .quad 0
    .quad p2_libc_heap_extended_alloc
    .quad 0
    .quad p2_libc_malloc_replace
    .quad p2_libc_new_replace
    .quad 0, 0, 0, 0
    .quad p2_libc_malloc_replace_tls
    .zero 0x90 - 0x68

    .section .data.rel.ro._sceKernelMemParam, "aw", @progbits
    .p2align 3
p2_kernel_mem_param:
    .quad 0x30
    .quad 0
#if P2_FLEXIBLE_MB
    .quad p2_flexible_memory_size
#else
    .quad 0
#endif
    .quad 0, 0, 0

    .section .data.rel.ro._sceKernelFsParam, "aw", @progbits
    .p2align 3
p2_kernel_fs_param:
    .quad 0x10
    .quad 0

    // Empty replacement tables: the system libc keeps its own malloc.
    .section .data.rel.ro._sceLibcMallocReplace, "aw", @progbits
    .p2align 3
p2_libc_malloc_replace:
    .quad 0x70
    .quad 1
    .zero 0x60

    .section .data.rel.ro._sceLibcNewReplace, "aw", @progbits
    .p2align 3
p2_libc_new_replace:
    .quad 0x70
    .quad 2
    .zero 0x60

    .section .data.rel.ro._sceLibcMallocReplaceForTls, "aw", @progbits
    .p2align 3
p2_libc_malloc_replace_tls:
    .quad 0x38
    .quad 1
    .zero 0x28

    .section .data.sce_process_param, "aw", @progbits
    .p2align 3
p2_process_param:
    .quad 0x50
    .long 0x4942524f                        // "ORBI"
    .long 3
    .quad 0x04508101                        // SDK version (as OpenOrbis)
    .zero 0x38 - 0x18
    .quad p2_libc_param
    .quad p2_kernel_mem_param
    .quad p2_kernel_fs_param

    .data
    .p2align 3
p2_libc_heap_extended_alloc:
    .long 1
    .long 0
p2_libc_heap_size:
    .quad 0xffffffffffffffff                // system default
    .long 0
    .long 0
    .quad 0                                 // __dso_handle
    .quad 0
p2_flexible_memory_size:
    .quad P2_FLEXIBLE_MB * 1024 * 1024

    .globl __ps4Argv
    .section .bss.__ps4Argv, "aw", @nobits
    .p2align 4
__ps4Argv:
    .zero 0x20

    .section .note.GNU-stack, "", @progbits
