#!/usr/bin/env python3
"""PS4 fork (task T025): builds eboot.bin for the PS4 from the runtime and the
game's generated C (build/game/gen, made by tools/build_game.py on the Linux
host), with the clang 21 + OpenOrbis toolchain of tools/ps4/setup_wsl.sh.

    python3 tools/ps4/build_ps4.py [--release | --opt 2 [--fast-memory]] [--jobs N] [--no-link]

Objects go to $P2_PS4_BUILD/obj (memory-aware parallel compile shared with
tools/build_game.py); tools/ps4/link.sh links (lld, the linker script of
DolphinPS4's reference checkout, libkernel/libc, and runtime/ps4/crt1.S, which
asks for --flexible-mb of flexible memory: the kernel loads the ~330 MB of
code there), then create-fself signs $P2_PS4_BUILD/out/eboot.bin. Never distributed
(constitution I): it contains code generated from the user's own game files.
"""
import argparse
import json
import os
import shlex
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import build_game  # noqa: E402

# Homebrew-signed eboot, as DolphinPS4 does (ps4-dolphin.cmake ps4_add_eboot):
# its program authority ID; the auth info is read from that file (auth_info()).
PAID = '0x3100000000000002'


def auth_info(build):
    import re
    text = (build / 'ref/DolphinPS4/toolchain/ps4-dolphin.cmake').read_text()
    return re.search(r'set\(AUTH_INFO "([0-9A-F]+)"\)', text).group(1)
# System libraries: PacBrew's SDL2 (and what it links, minus Piglet: runtime/ps4/piglet_stub.c), FreeType, zlib.
LIBS = ['-lSDL2', '-lsamplerate', '-lSceSystemService', '-lSceSysUtil', '-lSceSysmodule', '-lSceUserService',
        '-lSceAudioOut', '-lScePad', '-lfreetype', '-lpng16', '-lz', '-lbz2', '-lSceNet', '-lm', '-lpthread']


def toolchain(build):
    """PS4_CC, runtime and generated-C flags from tools/ps4/env.sh."""
    script = ('. tools/ps4/env.sh >/dev/null && printf "%s\\n%s\\n%s\\n%s\\n" '
              '"$PS4_CC" "$P2_PS4_CFLAGS" "$P2_PS4_GEN_CFLAGS" "$OPENORBIS"')
    env = dict(os.environ, P2_PS4_BUILD=str(build))
    out = subprocess.run(['bash', '-c', script], cwd=ROOT, env=env, capture_output=True, text=True, check=True).stdout
    cc, cflags, gen_cflags, openorbis = out.splitlines()[:4]
    return cc, shlex.split(cflags), shlex.split(gen_cflags), Path(openorbis)


def runtime_sources():
    sources = sorted((ROOT / 'runtime').glob('*.c')) + sorted((ROOT / 'runtime/compat').glob('*.c'))
    sources += sorted((ROOT / 'runtime/ps4').glob('*.c'))
    sources += [ROOT / 'runtime/ios' / name for name in ('fontconfig_min.c', 'steam_stub.c', 'steam_stub_generated.c')]
    return sources


# --graphics: DXVK's d3d9 (tools/build_dxvk.sh ps4) and Mesa's RADV on GNM
# (tools/ps4/setup_mesa.sh), static, with the VideoOut swapchain layer.
DXVK_LIBS = ['src/d3d9/libdxvk_d3d9.a', 'src/dxso/libdxso.a', 'src/dxvk/libdxvk.a', 'src/wsi/libwsi.a',
             'src/spirv/libspirv.a', 'src/vulkan/libvkcommon.a', 'src/util/libutil.a',
             'subprojects/libdisplay-info/libdisplay-info.a']
MESA_LIBS = ['src/amd/vulkan/libvulkan_radeon.a', 'src/amd/common/libamd_common.a', 'src/amd/compiler/libaco.a',
             'src/amd/addrlib/libaddrlib.a', 'src/vulkan/util/libvulkan_util.a', 'src/compiler/spirv/libvtn.a',
             'src/compiler/nir/libnir.a', 'src/compiler/libcompiler.a', 'src/util/libxmlconfig.a',
             'src/util/libmesa_util.a', 'src/util/libmesa_util_simd.a', 'src/util/libmesa_util_clflush.a',
             'src/util/libmesa_util_clflushopt.a', 'src/util/libparson.a', 'src/util/blake3/libblake3.a',
             'src/c11/impl/libmesa_util_c11.a']


def graphics_link_args(build):
    dxvk = Path(os.environ.get('DXVK_PS4_SRC', Path.home() / 'src/dxvk-ps4')) / 'build-ps4'
    mesa = build / 'build/mesa'
    missing = [str(p) for p in [*(dxvk / lib for lib in DXVK_LIBS), *(mesa / lib for lib in MESA_LIBS)] if not p.exists()]
    if missing:
        sys.exit('missing graphics libraries (tools/build_dxvk.sh ps4, tools/ps4/setup_mesa.sh): ' + ', '.join(missing))
    sysroot = build / 'sysroot'
    openorbis = Path('/opt/pacbrew/ps4/openorbis')
    return ['-Wl,--start-group', *(str(dxvk / lib) for lib in DXVK_LIBS), '-Wl,--end-group',
            '-Wl,--whole-archive', *(str(mesa / lib) for lib in MESA_LIBS), '-Wl,--no-whole-archive',
            str(sysroot / 'lib/libc++.a'), str(sysroot / 'lib/libc++abi.a'), str(openorbis / 'lib/libunwind.a'),
            '-lSceVideoOut']


def steam_symbols(build, objects, cc, env):
    """p2_steam_symbols: name -> address of every function of the offline Steam
    stub (runtime/ios/steam_stub*.c), sorted, for runtime/steam.c on the PS4
    (no dlopen of the eboot there)."""
    nm = subprocess.run(['llvm-nm-21', '--defined-only', '-g', *objects], capture_output=True, text=True,
                        check=True).stdout
    names = sorted({line.split()[-1] for line in nm.splitlines()
                    if len(line.split()) == 3 and line.split()[1] == 'T'})
    source = build / 'steam_symbols.c'
    lines = ['// Generated by tools/ps4/build_ps4.py: functions of the offline Steam stub.',
             '#include <stddef.h>']
    lines += [f'extern char p2_steam_{i}[] __asm__("{name}");' for i, name in enumerate(names)]
    lines.append('typedef struct { const char *name; void *address; } P2SteamSymbol;')
    lines.append('const P2SteamSymbol p2_steam_symbols[] = {')
    lines += [f'    {{"{name}", p2_steam_{i}}},' for i, name in enumerate(names)]
    lines.append('};')
    lines.append(f'const size_t p2_steam_symbol_count = {len(names)};')
    source.write_text('\n'.join(lines) + '\n')
    obj = build / 'steam_symbols.o'
    flags = subprocess.run(['bash', '-c', '. tools/ps4/env.sh >/dev/null && printf %s "$PS4_BASE_FLAGS"'],
                           cwd=ROOT, env=env, capture_output=True, text=True, check=True).stdout.split()
    subprocess.run([cc, *flags, '-w', '-c', str(source), '-o', str(obj)], cwd=ROOT, check=True)
    print(f'steam stub: {len(names)} functions')
    return str(obj)


def check_oelf(path):
    """The console refuses an OELF whose read-write PT_LOAD appears twice (CE-41839-5)."""
    import struct
    data = path.read_bytes()[:1 << 16]
    phoff, = struct.unpack_from('<Q', data, 0x20)
    phnum, = struct.unpack_from('<H', data, 0x38)
    rw_loads = sum(1 for i in range(phnum)
                   if struct.unpack_from('<II', data, phoff + 56 * i) == (1, 6))
    if rw_loads != 1:
        sys.exit(f'{path}: {rw_loads} read-write PT_LOAD segments (expected 1): the console would refuse it')


def link_game_so(build, out, generated, cc, env):
    """--split / --game-only: links the generated objects into out/game.so (a shared object
    runtime/ps4/game_loader.c relocates at startup) and returns the names it needs from the eboot."""
    response = build / 'game.rsp'
    out.mkdir(parents=True, exist_ok=True)
    build_game.write_link_response(response, generated)
    game_so = out / 'game.so'
    openorbis = Path(subprocess.run(['bash', '-c', '. tools/ps4/env.sh >/dev/null && printf %s "$OPENORBIS"'],
                                    cwd=ROOT, env=env, capture_output=True, text=True, check=True).stdout)
    # P2_PS4_SYMBOL_ORDER=<file>: hot generated functions first, packed together (one
    # name per line, tools/ps4/hot_order.py from a P2_GUEST_PROFILE .hot file): the
    # console's small instruction cache and TLB see far fewer distinct pages. Needs the
    # generated code compiled with -ffunction-sections (env.sh P2_PS4_GEN_CFLAGS).
    order = os.environ.get('P2_PS4_SYMBOL_ORDER')
    ordering = [f'-Wl,--symbol-ordering-file={order}', '-Wl,--no-warn-symbol-ordering'] if order else []
    if order:
        print(f'game.so: link order from {order}')
    subprocess.run([cc, '--target=x86_64-pc-freebsd12-elf', '-fuse-ld=lld', '-nostdlib', '-shared',
                    '-Wl,--hash-style=sysv', '-Wl,-z,max-page-size=16384', '-Wl,--error-limit=0', '-Wl,--strip-debug', '-Wl,-Bsymbolic',
                    *ordering, f'@{response}', str(openorbis / 'lib/libclang_rt.builtins-x86_64.a'), '-o', str(game_so)],
                   cwd=ROOT, check=True)
    nm = subprocess.run(['llvm-nm-21', '-D', '--undefined-only', str(game_so)], capture_output=True, text=True,
                        check=True).stdout
    names = sorted({line.split()[-1] for line in nm.splitlines() if line.strip()})
    print(f'game.so: {game_so.stat().st_size / 1e6:.0f} MB, {len(names)} imports from the eboot')
    (out / 'game-imports.txt').write_text('\n'.join(names) + '\n')
    known = set(read_import_list(IMPORT_LIST))
    unknown = [n for n in names if n not in known]
    if unknown:
        sys.exit(f'game.so needs symbols the released eboot does not provide ({IMPORT_LIST.name}): '
                 + ', '.join(unknown))
    return names


# What game.so may take from the eboot. The released eboot is built without the game (--clean) and
# resolves exactly this list; a game.so built on the player's PC is checked against it (--game-only).
IMPORT_LIST = ROOT / 'tools/ps4/game_imports.txt'


def read_import_list(path):
    return [line.strip() for line in path.read_text().splitlines() if line.strip() and not line.startswith('#')]


def imports_object(build, names, cc, env):
    """p2_game_imports: the sorted table of what game.so needs from the eboot (runtime rt_* symbols, libc)."""
    names = sorted(set(names))
    source = build / 'game_imports.c'
    lines = ['// Generated by tools/ps4/build_ps4.py --split: what game.so takes from the eboot.',
             '#include <stddef.h>']
    # Assembler names: libc functions (sin, memcpy...) clash with clang's builtin declarations.
    lines += [f'extern char p2_import_{i}[] __asm__("{name}");' for i, name in enumerate(names)]
    lines.append('typedef struct { const char *name; void *address; } P2GameImport;')
    lines.append('const P2GameImport p2_game_imports[] = {')
    lines += [f'    {{"{name}", p2_import_{i}}},' for i, name in enumerate(names)]
    lines.append('};')
    lines.append(f'const size_t p2_game_import_count = {len(names)};')
    source.write_text('\n'.join(lines) + '\n')
    obj = build / 'game_imports.o'
    flags = subprocess.run(['bash', '-c', '. tools/ps4/env.sh >/dev/null && printf %s "$PS4_BASE_FLAGS"'],
                           cwd=ROOT, env=env, capture_output=True, text=True, check=True).stdout.split()
    subprocess.run([cc, *flags, '-w', '-c', str(source), '-o', str(obj)], cwd=ROOT, check=True)
    return str(obj)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--opt', default='2', choices=['0', '1', '2', '3', 's', 'z'], help='generated code')
    parser.add_argument('--runtime-opt', default='2', choices=['0', '1', '2', '3', 's', 'z'])
    parser.add_argument('--fast-memory', action='store_true',
                        help='no software check of guest memory accesses (RT_FAST_MEMORY, see rt.h): '
                             'unmapped pages and guards still fault in hardware (vm_orbis.c). At -O2 the '
                             'code is smaller than checked -Oz (sample shards: -18%%)')
    parser.add_argument('--release', action='store_true', help='build to play: --opt 2 --fast-memory')
    parser.add_argument('--jobs', type=int, default=os.cpu_count() or 1)
    parser.add_argument('--no-link', action='store_true', help='compile only')
    parser.add_argument('--flexible-mb', type=int, default=1024,
                        help='flexible memory the process asks for (0: system default, 448 MiB)')
    parser.add_argument('--game-build', type=Path, default=ROOT / 'build/game', help='Linux build tree (gen/, prep/)')
    parser.add_argument('--graphics', action='store_true',
                        help='link DXVK + RADV + the VideoOut swapchain (-vulkan renders on the console)')
    parser.add_argument('--split', action='store_true',
                        help='generated code in out/game.so, loaded at startup (runtime/ps4/game_loader.c)')
    parser.add_argument('--pgo-generate', action='store_true',
                        help='instrument the generated code (IR PGO, no value profiling) and link the LLVM '
                             'profile runtime ($P2_PS4_BUILD/profile-rt) into game.so; the eboot writes the '
                             'counters to /data/portal2/pgo/game.profraw every 30 s (runtime/ps4/main_ps4.c)')
    parser.add_argument('--pgo-list', type=Path,
                        help='with --pgo-generate: instrument only these functions (clang -fprofile-list, '
                             '"fun:fn_<addr>" lines; the sampled ones, from tools/ps4/hot_order.py)')
    parser.add_argument('--pgo-use', type=Path,
                        help='compile the generated code with this merged profile (llvm-profdata-21 merge)')
    parser.add_argument('--clean', action='store_true',
                        help='eboot without any game code (the released package): game.so is built on the '
                             "player's PC (--game-only) and its imports are tools/ps4/game_imports.txt")
    parser.add_argument('--game-only', action='store_true',
                        help="only out/game.so from the player's generated C (the installer's build); "
                             'checked against tools/ps4/game_imports.txt')
    args = parser.parse_args()
    if args.clean:
        args.split = True
    if args.release:
        args.opt, args.fast_memory = '2', True
    build = Path(os.environ.get('P2_PS4_BUILD', Path.home() / 'portal2ps4-build'))
    cc, cflags, gen_cflags, openorbis = toolchain(build)
    sys.stdout.reconfigure(line_buffering=True)

    if args.clean:
        manifest, program = {'shards': []}, 'portal2_linux'
    else:
        manifest = json.loads((args.game_build / 'gen/manifest.json').read_text())
        program = json.loads((args.game_build / 'prep/layout.json').read_text())['program']
    # compat.h comes in through -include, which the object cache's include scan
    # does not see: its digest goes into the flags (the cache key) instead.
    import hashlib
    compat = hashlib.sha256((ROOT / 'runtime/compat/compat.h').read_bytes()).hexdigest()[:16]
    runtime_flags = [f'-O{args.runtime_opt}', '-g', *cflags, f'-DP2_COMPAT_DIGEST=0x{compat}',
                     *(['-DRT_GAME_DYNAMIC=1'] if args.split else []),
                     *(['-DRT_D3D9METAL_STATIC=1'] if args.graphics else [])]
    generated_flags = [f'-O{args.opt}', '-gline-tables-only', *gen_cflags,
                       *(['-DRT_FAST_MEMORY'] if args.fast_memory else [])]
    if args.pgo_generate:
        generated_flags += ['-fprofile-generate', '-mllvm', '-disable-vp=true']
        if args.pgo_list:
            digest = hashlib.sha256(args.pgo_list.read_bytes()).hexdigest()[:16]
            generated_flags += [f'-fprofile-list={args.pgo_list}', f'-DP2_PGO_LIST_DIGEST=0x{digest}']
    if args.pgo_use:
        # The object cache keys on the flags: the profile's digest goes in with its path.
        digest = hashlib.sha256(args.pgo_use.read_bytes()).hexdigest()[:16]
        generated_flags += [f'-fprofile-use={args.pgo_use}', f'-DP2_PGO_DIGEST=0x{digest}',
                            '-Wno-profile-instr-unprofiled', '-Wno-profile-instr-out-of-date',
                            '-Wno-profile-instr-missing', '-Wno-backend-plugin']
    units = [] if args.game_only else [(str(p), runtime_flags) for p in runtime_sources()]
    if not args.game_only:
        units.append((str(ROOT / 'src/main.c'), [*runtime_flags, '-Dmain=p2_main', f'-DRT_GAME_PROGRAM="{program}"']))
    if args.graphics and not args.game_only:
        units.append((str(ROOT / 'native/dxvk/ps4_videoout_wsi.c'),
                      [*runtime_flags, '-Wno-error', f'-I{build}/src/mesa/include']))
    runtime_count = len(units)
    sources = args.game_build / 'gen/src'
    if not args.clean:
        units += [(str(sources / name), generated_flags) for name in sorted(manifest['shards'])]
        units.append((str(sources / 'dispatch.c'), generated_flags))
        units += [(str(p), generated_flags) for p in sorted((args.game_build / 'gen/pe').glob('pe_*.c'))]

    identity = subprocess.run([cc, '--version'], capture_output=True, text=True, check=True).stdout + 'ps4-v1'
    started = time.time()
    objects, compiled, cpu = build_game.compile_units(units, build / 'obj', args.jobs, identity, compiler=cc)
    print(f'{compiled}/{len(units)} files compiled in {time.time() - started:.0f} s ({cpu:.0f} s CPU)')
    if args.no_link:
        return 0

    out = build / 'out'
    out.mkdir(parents=True, exist_ok=True)
    response = build / 'link.rsp'
    elf = out / 'eboot.elf'
    env = dict(os.environ, PSB=str(build), P2_PS4_BUILD=str(build), P2_FLEXIBLE_MB=str(args.flexible_mb))
    if args.game_only:
        link_game_so(build, out, objects, cc, env)
        return 0
    if args.clean:
        objects = objects + [imports_object(build, read_import_list(IMPORT_LIST), cc, env)]
    elif args.split:
        runtime_archives = [str(build / 'profile-rt/libclang_rt.profile-ps4.a')] if args.pgo_generate else []
        names = link_game_so(build, out, objects[runtime_count:] + runtime_archives, cc, env)
        objects = objects[:runtime_count] + [imports_object(build, names, cc, env)]
    stub_objects = [obj for (source, _), obj in zip(units, objects) if Path(source).name.startswith('steam_stub')]
    objects = objects + [steam_symbols(build, stub_objects, cc, env)]
    build_game.write_link_response(response, objects)
    extra = graphics_link_args(build) if args.graphics else []
    link = [str(ROOT / 'tools/ps4/link.sh'), f'@{response}', *extra, *LIBS, '-Wl,--error-limit=0', '-o', str(elf)]
    print(f'link (flexible memory {args.flexible_mb} MiB): ' + ' '.join(link[:1] + link[2:]))
    subprocess.run(link, cwd=ROOT, env=env, check=True)
    create_fself = build / 'host-tools/bin/create-fself'
    if not create_fself.exists():
        sys.exit(f'missing {create_fself}: run tools/ps4/build_create_fself.sh (the PacBrew one '
                 'duplicates the data segment of large eboots, which the console refuses)')
    subprocess.run([str(create_fself), f'-in={elf}', f'-out={out / "eboot.oelf"}',
                    '--eboot', str(out / 'eboot.bin'), '--paid', PAID, '--authinfo', auth_info(build)],
                   cwd=ROOT, env=dict(env, OO_PS4_TOOLCHAIN=str(openorbis)), check=True)
    check_oelf(out / 'eboot.oelf')
    size = (out / 'eboot.bin').stat().st_size
    print(f'eboot.bin: {size / 1e6:.0f} MB in {out}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
