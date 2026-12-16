// PS4 fork: loads the game's generated code (game.so) at startup.
//
// Why: an eboot holding the ~310 MB of generated code is refused by the
// kernel (processSpawn 0x80aa001a after do_execve, measured on FW 12.50),
// while test apps with as much code, or with all its imports, start. So the
// eboot keeps only the runtime, and the generated code is a shared object
// (tools/ps4/build_ps4.py --split) mapped here into memory that may hold code:
// system flexible memory, read-write-execute (tools/ps4/probe/memtest.c showed
// code runs there), or regular flexible memory when the system pool is short.
//
// Relocations: R_X86_64_RELATIVE, _64, GLOB_DAT and JUMP_SLOT. Symbols that
// game.so does not define (the runtime's rt_* and libc) come from
// p2_game_imports, a table generated from game.so's undefined symbols and
// linked into the eboot. The runtime reaches game.so through rt_game_modules,
// rt_game_module_count (runtime/modules.h with RT_GAME_DYNAMIC) and the
// forwarders below (rt_load_images, rt_lookup, rt_import_name).
#include "rt.h"
#include "modules.h"
#if defined(RT_GAME_DYNAMIC) && RT_GAME_DYNAMIC
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include <orbis/libkernel.h>

#ifndef R_X86_64_GLOB_DAT
#define R_X86_64_64 1
#define R_X86_64_GLOB_DAT 6
#define R_X86_64_JUMP_SLOT 7
#define R_X86_64_RELATIVE 8
#endif

typedef struct { const char *name; void *address; } P2GameImport;
extern const P2GameImport p2_game_imports[];   // generated (build_ps4.py --split)
extern const size_t p2_game_import_count;

const GuestModule *rt_game_modules;
size_t rt_game_module_count;
static int (*game_load_images)(const char *directory);
static gfn (*game_lookup)(uint32_t target);
static const char *(*game_import_name)(uint32_t target);

int rt_load_images(const char *directory) { return game_load_images(directory); }
gfn rt_lookup(uint32_t target) { return game_lookup(target); }
const char *rt_import_name(uint32_t target) { return game_import_name(target); }

typedef int32_t (*map_flexible_fn)(void **addr, size_t len, int32_t prot, int32_t flags, const char *name);

static char game_error[256];
const char *p2_game_error(void) { return game_error; }

static int fail(const char *format, const char *detail, long value) {
    snprintf(game_error, sizeof(game_error), format, detail, value);
    fprintf(stderr, "game.so: %s\n", game_error);
    return -1;
}

static int read_at(int fd, void *dst, size_t size, off_t offset) {
    for (size_t done = 0; done < size;) {
        ssize_t got = pread(fd, (char *)dst + done, size - done, offset + (off_t)done);
        if (got <= 0) return -1;
        done += (size_t)got;
    }
    return 0;
}

static int import_compare(const void *key, const void *entry) {
    return strcmp(key, ((const P2GameImport *)entry)->name);
}
static void *import_address(const char *name) {   // p2_game_imports is sorted by name
    const P2GameImport *found = bsearch(name, p2_game_imports, p2_game_import_count, sizeof(*found), import_compare);
    return found ? found->address : NULL;
}

// Maps size bytes read-write-execute: system flexible memory first, then regular.
static void *map_code(size_t size, const char **where) {
    void *at = NULL;
    if (((map_flexible_fn)(void *)sceKernelMapNamedSystemFlexibleMemory)(&at, size, 0x07, 0, "p2 game.so") == 0) {
        *where = "system flexible memory";
        return at;
    }
    at = NULL;
    if (((map_flexible_fn)(void *)sceKernelMapNamedFlexibleMemory)(&at, size, 0x07, 0, "p2 game.so") == 0) {
        *where = "flexible memory";
        return at;
    }
    return NULL;
}

// game.so's dynamic symbols, kept for p2_game_symbol (PGO writer, runtime/ps4/main_ps4.c).
static const Elf64_Sym *loaded_symtab;
static const char *loaded_strtab;
static size_t loaded_symbols;
static uint8_t *loaded_base;
void *p2_game_symbol(const char *name) {
    for (size_t i = 1; loaded_symtab && i < loaded_symbols; ++i)
        if (loaded_symtab[i].st_shndx != SHN_UNDEF && !strcmp(loaded_strtab + loaded_symtab[i].st_name, name))
            return loaded_base + loaded_symtab[i].st_value;
    return NULL;
}
int p2_game_load(const char *path, char *summary, size_t summary_size) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return fail("cannot open %s (errno %ld)", path, errno);
    Elf64_Ehdr eh;
    if (read_at(fd, &eh, sizeof(eh), 0) || memcmp(eh.e_ident, ELFMAG, SELFMAG) || eh.e_type != ET_DYN ||
        eh.e_machine != EM_X86_64 || eh.e_phentsize != sizeof(Elf64_Phdr) || eh.e_phnum > 64) {
        close(fd);
        return fail("%s is not an x86-64 shared object%ld", path, 0);
    }
    Elf64_Phdr ph[64];
    if (read_at(fd, ph, sizeof(Elf64_Phdr) * eh.e_phnum, (off_t)eh.e_phoff)) { close(fd); return fail("%s: short read%ld", path, 0); }

    uint64_t end = 0;
    const Elf64_Phdr *dynamic = NULL;
    for (int i = 0; i < eh.e_phnum; ++i) {
        if (ph[i].p_type == PT_LOAD && ph[i].p_vaddr + ph[i].p_memsz > end) end = ph[i].p_vaddr + ph[i].p_memsz;
        if (ph[i].p_type == PT_DYNAMIC) dynamic = &ph[i];
        if (ph[i].p_type == PT_TLS && ph[i].p_memsz) { close(fd); return fail("%s has thread-local data%ld", path, 0); }
    }
    size_t size = (size_t)((end + 0x3fff) & ~(uint64_t)0x3fff);
    const char *where = NULL;
    uint8_t *base = map_code(size, &where);
    if (!base) { close(fd); return fail("no memory for the %s MiB of code (%ld)", "game", (long)(size >> 20)); }
    for (int i = 0; i < eh.e_phnum; ++i) {
        if (ph[i].p_type != PT_LOAD) continue;
        if (read_at(fd, base + ph[i].p_vaddr, ph[i].p_filesz, (off_t)ph[i].p_offset)) {
            close(fd);
            return fail("%s: read error (errno %ld)", path, errno);
        }
        memset(base + ph[i].p_vaddr + ph[i].p_filesz, 0, ph[i].p_memsz - ph[i].p_filesz);
    }
    close(fd);
    if (!dynamic) return fail("%s has no dynamic section%ld", path, 0);

    const Elf64_Dyn *dyn = (const Elf64_Dyn *)(base + dynamic->p_vaddr);
    const Elf64_Rela *rela = NULL, *jmprel = NULL;
    size_t rela_size = 0, jmprel_size = 0, symbols = 0;
    const Elf64_Sym *symtab = NULL;
    const char *strtab = NULL;
    const uint32_t *hash = NULL;
    void (*const *init_array)(void) = NULL;
    size_t init_count = 0;
    for (; dyn->d_tag != DT_NULL; ++dyn) {
        switch (dyn->d_tag) {
        case DT_RELA: rela = (const Elf64_Rela *)(base + dyn->d_un.d_ptr); break;
        case DT_RELASZ: rela_size = dyn->d_un.d_val; break;
        case DT_JMPREL: jmprel = (const Elf64_Rela *)(base + dyn->d_un.d_ptr); break;
        case DT_PLTRELSZ: jmprel_size = dyn->d_un.d_val; break;
        case DT_SYMTAB: symtab = (const Elf64_Sym *)(base + dyn->d_un.d_ptr); break;
        case DT_STRTAB: strtab = (const char *)(base + dyn->d_un.d_ptr); break;
        case DT_HASH: hash = (const uint32_t *)(base + dyn->d_un.d_ptr); break;
        case DT_INIT_ARRAY: init_array = (void (*const *)(void))(base + dyn->d_un.d_ptr); break;
        case DT_INIT_ARRAYSZ: init_count = dyn->d_un.d_val / sizeof(void *); break;
        }
    }
    if (!symtab || !strtab || !hash) return fail("%s: no symbol table or DT_HASH%ld", path, 0);
    symbols = hash[1];   // nchain: number of symbols

    unsigned missing = 0;
    const Elf64_Rela *tables[2] = {rela, jmprel};
    size_t sizes[2] = {rela_size, jmprel_size}, applied = 0;
    for (int t = 0; t < 2; ++t) {
        for (size_t i = 0; tables[t] && i < sizes[t] / sizeof(Elf64_Rela); ++i) {
            const Elf64_Rela *r = &tables[t][i];
            uint64_t *where_to = (uint64_t *)(base + r->r_offset);
            uint32_t type = ELF64_R_TYPE(r->r_info), index = ELF64_R_SYM(r->r_info);
            if (type == R_X86_64_RELATIVE) { *where_to = (uint64_t)(uintptr_t)base + (uint64_t)r->r_addend; ++applied; continue; }
            if (type != R_X86_64_64 && type != R_X86_64_GLOB_DAT && type != R_X86_64_JUMP_SLOT)
                return fail("unsupported relocation type %s%ld", "", (long)type);
            if (index >= symbols) return fail("bad symbol index%s %ld", "", (long)index);
            const Elf64_Sym *sym = &symtab[index];
            uint64_t value;
            if (sym->st_shndx != SHN_UNDEF) value = (uint64_t)(uintptr_t)base + sym->st_value;
            else {
                void *address = import_address(strtab + sym->st_name);
                if (!address) {
                    if (ELF64_ST_BIND(sym->st_info) != STB_WEAK && missing++ < 5)
                        fprintf(stderr, "game.so: unresolved symbol %s\n", strtab + sym->st_name);
                    value = 0;
                } else value = (uint64_t)(uintptr_t)address;
            }
            *where_to = value + (type == R_X86_64_64 ? (uint64_t)r->r_addend : 0);
            ++applied;
        }
    }
    if (missing) return fail("%s symbols the eboot does not provide (%ld)", "unresolved", (long)missing);

    // The five symbols the runtime needs.
    struct { const char *name; void **slot; } wanted[] = {
        {"rt_modules", (void **)&rt_game_modules},       {"rt_load_images", (void **)&game_load_images},
        {"rt_lookup", (void **)&game_lookup},            {"rt_import_name", (void **)&game_import_name},
    };
    const size_t *module_count = NULL;
    loaded_symtab = symtab; loaded_strtab = strtab; loaded_symbols = symbols; loaded_base = base;
    for (size_t i = 1; i < symbols; ++i) {
        const Elf64_Sym *sym = &symtab[i];
        if (sym->st_shndx == SHN_UNDEF) continue;
        const char *name = strtab + sym->st_name;
        if (!strcmp(name, "rt_module_count")) module_count = (const size_t *)(base + sym->st_value);
        for (size_t w = 0; w < sizeof(wanted) / sizeof(wanted[0]); ++w)
            if (!strcmp(name, wanted[w].name)) *wanted[w].slot = base + sym->st_value;
    }
    if (!rt_game_modules || !module_count || !game_load_images || !game_lookup || !game_import_name)
        return fail("%s lacks the runtime's entry points%ld", path, 0);
    rt_game_module_count = *module_count;
    for (size_t i = 0; init_array && i < init_count; ++i)
        if (init_array[i] && init_array[i] != (void (*)(void))-1) init_array[i]();
    snprintf(summary, summary_size, "%zu MiB of code in %s, %zu relocations, %zu modules", size >> 20, where,
             applied, rt_game_module_count);
    return 0;
}
#endif   // RT_GAME_DYNAMIC
