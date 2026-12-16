#!/usr/bin/env python3
"""PS4 fork: diagnostics added to DolphinPS4's GNM winsys (ac_ps4_drm.c, MIT)
in the Mesa build tree, after tools/ps4/setup_mesa.sh copied it there.

Every early -EINVAL / -ETIME of a submission or a sync-object wait is logged
once per site with its reason (radv/ps4: ...), so a VK_ERROR_DEVICE_LOST in
the game's log says which check refused the work. Idempotent.

    python3 tools/ps4/mesa_ps4_extra.py $P2_PS4_BUILD/src/mesa
"""
import re
import sys
from pathlib import Path

MARK = '/* p2: refusal diagnostics */'


def main(mesa):
    refusals(mesa)
    device_lost(mesa)
    shader_cache(mesa)
    empty_submit(mesa)
    cache_files(mesa)
    memory_stats(mesa)
    heap_sizes(mesa)
    reclaim(mesa)
    whole_pool(mesa)


HEAPS_MARK = '/* p2: real heap sizes */'


def heap_sizes(mesa):
    """The winsys reported 2 GiB of VRAM + 1 GiB of GTT, but the whole app has 2560 MiB of
    direct memory and the recompiled game holds ~720 MiB of it (01.50 startup report): DXVK saw
    a budget it could never reach, so it never freed idle chunks before the direct memory ran
    out (second map load, 01.49 and 01.53). 1344 + 448 MiB = what is left for the GPU."""
    path = Path(mesa) / 'src/amd/common/ac_ps4_drm.c'
    text = path.read_text()
    if HEAPS_MARK in text:
        return
    for old, new in (('#define PS4_VRAM_SIZE (2048ull << 20)', HEAPS_MARK + '\n#define PS4_VRAM_SIZE (1344ull << 20)'),
                     ('#define PS4_GTT_SIZE (1024ull << 20)', '#define PS4_GTT_SIZE (448ull << 20)')):
        if text.count(old) != 1:
            sys.exit(f'{path}: {old!r} not found')
        text = text.replace(old, new)
    path.write_text(text)
    print(f'{path}: heap sizes 1344 + 448 MiB')


STATS_MARK = '/* p2: GPU memory stats */'


def memory_stats(mesa):
    """01.21 ran out of direct memory loading the first map: log the GPU buffers' total every
    1000 submissions and with a failed allocation (with the guest's share: runtime/ps4/vm_orbis.c)."""
    path = Path(mesa) / 'src/amd/common/ac_ps4_drm.c'
    text = path.read_text()
    if STATS_MARK in text:
        return
    old = '   if (r) {\n      ps4_log("radv/ps4: sceGnmSubmitCommandBuffers('
    if text.count(old) != 1:
        sys.exit(f'{path}: submit result check not found')
    text = text.replace(old, '   ' + STATS_MARK + '\n'
                        r'   if (seq % 1000 == 0)' '\n'
                        r'      ps4_log("radv/ps4: GPU buffers %llu MiB in %llu\n", (unsigned long long)(dev->bo_bytes >> 20),' '\n'
                        r'              (unsigned long long)dev->bo_count);' '\n' + old)
    old = '      ps4_log("radv/ps4: allocating %llu bytes of direct memory failed (%#x)\\n",\n'
    if text.count(old) != 1:
        sys.exit(f'{path}: allocation failure log not found')
    text = text.replace(old, r'      ps4_log("radv/ps4: GPU buffers hold %llu MiB in %llu\n", (unsigned long long)(dev->bo_bytes >> 20),' '\n'
                        r'              (unsigned long long)dev->bo_count);' '\n'
                        '      { extern void vm_report_direct_memory_public(void) __attribute__((weak));\n'
                        '        if (vm_report_direct_memory_public) vm_report_direct_memory_public(); }\n' + old)
    path.write_text(text)
    print(f'{path}: GPU memory stats logged')


RECLAIM_MARK = '/* p2: reclaim for the guest */'


def reclaim(mesa):
    """01.60 split screen: the guest's heap ran out (guest 796 + GPU 1734 MiB = all 2560) right
    after DXVK took a mostly empty 256 MiB chunk. runtime/ps4/vm_orbis.c then asks DXVK to free
    its empty chunks (p2_dxvk_trim) and calls ac_ps4_reclaim: those frees wait in `deferred`
    until the GPU is done with them; wait for it (at most 500 ms) and release them now."""
    path = Path(mesa) / 'src/amd/common/ac_ps4_drm.c'
    text = path.read_text()
    if RECLAIM_MARK in text:
        return
    text += ('\n' + RECLAIM_MARK + '\n'
             'uint64_t ac_ps4_reclaim(void);\n'
             'uint64_t\n'
             'ac_ps4_reclaim(void)\n'
             '{\n'
             '   ac_drm_device *dev = ps4_last_device;\n'
             '   if (!dev)\n'
             '      return 0;\n'
             '   const uint64_t before = __atomic_load_n(&dev->bo_bytes, __ATOMIC_RELAXED);\n'
             '   simple_mtx_lock(&dev->lock);\n'
             '   const uint64_t seq = dev->last_seq;\n'
             '   const bool pending = dev->num_deferred != 0;\n'
             '   simple_mtx_unlock(&dev->lock);\n'
             '   if (pending)\n'
             '      ps4_wait_seq(dev, seq, os_time_get_nano() + 500000000ll);\n'
             '   simple_mtx_lock(&dev->lock);\n'
             '   ps4_run_deferred(dev);\n'
             '   simple_mtx_unlock(&dev->lock);\n'
             '   const uint64_t after = __atomic_load_n(&dev->bo_bytes, __ATOMIC_RELAXED);\n'
             '   return before > after ? before - after : 0;\n'
             '}\n')
    path.write_text(text)
    print(f'{path}: ac_ps4_reclaim')


POOL_MARK = '/* p2: one direct memory pool (01.62) */'


def whole_pool(mesa):
    """01.61's startup diagnostic found the missing 2 GiB: DolphinPS4's malloc (ps4_malloc.c)
    kept a fixed 2048 MiB of direct memory for the host heap. runtime/ps4/host_heap.c replaces
    it with a heap that grows with use, so the GPU, the guest and the host share all 4608 MiB.
    - Heap sizes: 2048 + 768 MiB (guest ~860 MiB at most so far, the host heap the rest).
    - A failed GPU allocation first asks the host heap to give back its empty regions
      (p2_host_heap_trim, weak: absent in builds without the runtime) and tries again."""
    path = Path(mesa) / 'src/amd/common/ac_ps4_drm.c'
    text = path.read_text()
    if POOL_MARK in text:
        return
    for old, new in (('#define PS4_VRAM_SIZE (1344ull << 20)', POOL_MARK + '\n#define PS4_VRAM_SIZE (2048ull << 20)'),
                     ('#define PS4_GTT_SIZE (448ull << 20)', '#define PS4_GTT_SIZE (768ull << 20)')):
        if text.count(old) != 1:
            sys.exit(f'{path}: {old!r} not found')
        text = text.replace(old, new)
    old = '   if (r) {\n      ps4_log("radv/ps4: GPU buffers hold %llu MiB in %llu\\n"'
    if text.count(old) != 1:
        sys.exit(f'{path}: allocation failure block not found')
    text = text.replace(old,
        '   if (r) {\n'
        '      extern size_t p2_host_heap_trim(void) __attribute__((weak));\n'
        '      if (p2_host_heap_trim && p2_host_heap_trim())\n'
        '         r = sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), bo->size + PS4_TAIL,\n'
        '                                           align, type, &bo->phys);\n'
        '   }\n' + old)
    path.write_text(text)
    print(f'{path}: heap sizes 2048 + 768 MiB, host heap trimmed before a GPU allocation fails')


FILES_MARK = '/* p2: PS4 disk cache files */'


def cache_files(mesa):
    """01.19: the disk cache found its directory but stayed 'unavailable': the index file was
    created with 0 bytes (posix_fallocate/ftruncate fail on the console's file system), and its
    MAP_SHARED file mapping is doubtful there too. On the PS4 the index (cache size + recently
    stored keys) lives in anonymous memory instead - only one process uses the cache, the size
    count restarts at 0 each launch (eviction late, never wrong reads). flock on the temporary
    files is also allowed to fail (single process)."""
    path = Path(mesa) / 'src/util/disk_cache_os.c'
    text = path.read_text()
    if FILES_MARK in text:
        return
    old = ('disk_cache_mmap_cache_index(void *mem_ctx, struct disk_cache *cache)\n{\n'
           '   int fd = -1;\n   bool mapped = false;\n')
    if text.count(old) != 1:
        sys.exit(f'{path}: disk_cache_mmap_cache_index not found')
    text = text.replace(old, old + (
        '#ifdef __PS4__\n   ' + FILES_MARK + '\n'
        '   {\n'
        '      (void)mem_ctx; (void)fd; (void)mapped;\n'
        '      const size_t size = sizeof(*cache->size) + CACHE_INDEX_MAX_KEYS * CACHE_KEY_SIZE;\n'
        '      cache->index_mmap = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);\n'
        '      if (cache->index_mmap == MAP_FAILED) {\n'
        '         fprintf(stderr, "mesa: disk cache index: anonymous mmap of %zu bytes failed\\n", size);\n'
        '         return false;\n'
        '      }\n'
        '      cache->index_mmap_size = size;\n'
        '      cache->size = (p_atomic_uint64_t *) cache->index_mmap;\n'
        '      cache->stored_keys = cache->index_mmap + sizeof(uint64_t);\n'
        '      return true;\n'
        '   }\n'
        '#endif\n'))
    old = '   if (err == -1)\n      goto done;\n\n   /* Now that we have the lock on the open temporary file'
    if text.count(old) != 1:
        sys.exit(f'{path}: flock check not found')
    text = text.replace(old, '#ifndef __PS4__\n   if (err == -1)\n      goto done;\n#else\n   (void)err;\n#endif\n\n'
                        '   /* Now that we have the lock on the open temporary file')
    path.write_text(text)
    print(f'{path}: anonymous index, flock optional on the PS4')


EMPTY_MARK = '/* p2: PS4 empty submissions */'


def empty_submit(mesa):
    """01.19's DEVICE_LOST: 'queue submit failed (-4): 0 command buffers, 1 waits, 0 signals'.
    A submission without command buffers goes to radv_amdgpu_cs_submit_zero, which merges the
    waits through sync files; the GNM winsys has none (-ENOSYS) -> VK_ERROR_DEVICE_LOST. The
    PS4 has one in-order GFX queue: once every waited point has been submitted (or signalled by
    the CPU), work submitted after it runs after it, so the CPU waits for availability only and
    the signals take the queue's last fence (unchanged code below)."""
    path = Path(mesa) / 'src/amd/vulkan/winsys/amdgpu/radv_amdgpu_cs.c'
    text = path.read_text()
    if EMPTY_MARK in text:
        return
    start = text.index('radv_amdgpu_cs_submit_zero(')
    old = '   if (sem_info->wait.syncobj_count || sem_info->wait.timeline_syncobj_count) {\n      int fd;\n'
    at = text.index(old, start)
    new = ('#ifdef __PS4__\n   ' + EMPTY_MARK + '\n'
           '   {\n'
           '      const unsigned flags = DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL | DRM_SYNCOBJ_WAIT_FLAGS_WAIT_AVAILABLE;\n'
           '      const unsigned binary = sem_info->wait.syncobj_count;\n'
           '      if (binary && ac_drm_cs_syncobj_wait(ctx->ws->dev, sem_info->wait.syncobj, binary, INT64_MAX,\n'
           '                                           flags, NULL))\n'
           '         return VK_ERROR_DEVICE_LOST;\n'
           '      if (sem_info->wait.timeline_syncobj_count &&\n'
           '          ac_drm_cs_syncobj_timeline_wait(ctx->ws->dev, sem_info->wait.syncobj + binary, sem_info->wait.points,\n'
           '                                          sem_info->wait.timeline_syncobj_count, INT64_MAX, flags, NULL))\n'
           '         return VK_ERROR_DEVICE_LOST;\n'
           '   }\n'
           '   if (0)\n'
           '#endif\n')
    text = text[:at] + new + text[at:]
    path.write_text(text)
    print(f'{path}: empty submissions without sync files')


CACHE_MARK = '/* p2: PS4 disk shader cache */'


def shader_cache(mesa):
    """01.18 left /data/portal2/cache/mesa empty: the disk cache reads MESA_SHADER_CACHE_DIR
    with secure_getenv and checks geteuid() == getuid(), and the console's libc/kernel answers
    for an app are not those of a normal Linux user. A homebrew app has no setuid to guard
    against: plain getenv and no user check on the PS4. Failures are logged."""
    mesa = Path(mesa)
    path = mesa / 'src/util/os_misc.c'
    text = path.read_text()
    if CACHE_MARK not in text:
        old = '   if (use_secure_getenv) {\n#ifdef HAVE_SECURE_GETENV\n'
        if text.count(old) != 1:
            sys.exit(f'{path}: secure_getenv block not found')
        text = text.replace(old, '   if (use_secure_getenv) {\n' + CACHE_MARK +
                            '\n#if defined(HAVE_SECURE_GETENV) && !defined(__PS4__)\n')
        path.write_text(text)
        print(f'{path}: plain getenv on the PS4')
    path = mesa / 'src/util/disk_cache_os.c'
    text = path.read_text()
    if CACHE_MARK not in text:
        old = '   /* If running as a users other than the real user disable cache */\n   if (!__normal_user())\n'
        if text.count(old) != 1:
            sys.exit(f'{path}: __normal_user check not found')
        text = text.replace(old, '   /* If running as a users other than the real user disable cache */\n' + CACHE_MARK +
                            '\n#ifndef __PS4__\n   if (!__normal_user())\n      return false;\n#endif\n   if (0)\n')
        path.write_text(text)
        print(f'{path}: no user check on the PS4')
    path = mesa / 'src/util/disk_cache.c'
    text = path.read_text()
    if CACHE_MARK not in text:
        old = '\n path_fail:\n'
        if text.count(old) != 1:
            sys.exit(f'{path}: path_fail label not found')
        text = text.replace(old, '\n path_fail:\n   ' + CACHE_MARK + '\n'
                            '   fprintf(stderr, "mesa: disk cache \'%s\' %s (%s)\\n", cache_dir_name, '
                            'cache->path_init_failed ? "unavailable" : "ready", cache->path ? cache->path : "no path");\n')
        path.write_text(text)
        print(f'{path}: cache creation logged')


LOST_MARK = '/* p2: device-lost diagnostics */'


def patch_once(path, edits):
    """edits: [(old, new)], each old text must occur exactly once."""
    text = path.read_text()
    if LOST_MARK in text:
        return
    for old, new in edits:
        if text.count(old) != 1:
            sys.exit(f'{path}: expected exactly one {old[:60]!r}')
        text = text.replace(old, new)
    path.write_text(text)
    print(f'{path}: device-lost diagnostics added')


def device_lost(mesa):
    """01.18 lost the device after ~1000 submissions with no refusal logged: say where the
    device was marked lost (vk_device/vk_queue set_lost), with which VkResult, and which early
    return of radv_queue_submit_normal produced it."""
    mesa = Path(mesa)
    log = ('fprintf(stderr, "vk: DEVICE_LOST marked at %s:%d: %s\\n", file, line, msg); '
           'fflush(stderr);')
    patch_once(mesa / 'src/vulkan/runtime/vk_device.c', [
        ('#include "vk_device.h"\n', '#include "vk_device.h"\n' + LOST_MARK + '\n#include <stdio.h>\n'),
        ('   /* This flushes out any per-queue device lost messages */\n   if (vk_device_is_lost(device))',
         '   ' + log + '\n   /* This flushes out any per-queue device lost messages */\n'
         '   if (vk_device_is_lost(device))'),
    ])
    patch_once(mesa / 'src/vulkan/runtime/vk_queue.c', [
        ('#include "vk_queue.h"\n', '#include "vk_queue.h"\n' + LOST_MARK + '\n#include <stdio.h>\n'),
        ('   if (queue->_lost.lost)\n      return VK_ERROR_DEVICE_LOST;\n\n   queue->_lost.lost = true;',
         '   ' + log + '\n   if (queue->_lost.lost)\n      return VK_ERROR_DEVICE_LOST;\n\n'
         '   queue->_lost.lost = true;'),
    ])
    why = ('fprintf(stderr, "radv: queue submit failed (%d): %u command buffers, %u waits, %u signals\\n", '
           'result, submission->command_buffer_count, submission->wait_count, submission->signal_count); ')
    fail_block = ('      radv_report_gpuvm_fault(device);\n'
                  '      result = vk_device_set_lost(&device->vk, "vkQueueSubmit() failed");\n'
                  '   }\n   return result;\n}\n\nstatic VkResult\nradv_queue_submit(')
    patch_once(mesa / 'src/amd/vulkan/radv_queue.c', [
        ('#include "radv_queue.h"\n', '#include "radv_queue.h"\n' + LOST_MARK + '\n#include <stdio.h>\n'),
        ('                                  &use_perf_counters, &use_ace);\n   if (result != VK_SUCCESS)\n'
         '      return result;\n',
         '                                  &use_perf_counters, &use_ace);\n   if (result != VK_SUCCESS) {\n'
         '      fprintf(stderr, "radv: radv_update_preambles = %d\\n", result);\n      return result;\n   }\n'),
        ('      result = radv_update_gang_preambles(queue);\n      if (result != VK_SUCCESS)\n'
         '         return result;\n',
         '      result = radv_update_gang_preambles(queue);\n      if (result != VK_SUCCESS) {\n'
         '         fprintf(stderr, "radv: radv_update_gang_preambles = %d\\n", result);\n'
         '         return result;\n      }\n'),
        ('   if (!cs_array)\n      return VK_ERROR_OUT_OF_HOST_MEMORY;\n',
         '   if (!cs_array) {\n      fprintf(stderr, "radv: cs_array malloc(%u) failed\\n", cs_array_size);\n'
         '      return VK_ERROR_OUT_OF_HOST_MEMORY;\n   }\n'),
        # radv_queue_submit_empty's fail label (followed by radv_queue_submit).
        (fail_block, '      ' + why + '\n' + fail_block),
    ])
    # radv_queue_submit's own fail label: the last occurrence (after the empty one was patched).
    path = mesa / 'src/amd/vulkan/radv_queue.c'
    text = path.read_text()
    tail = ('      radv_report_gpuvm_fault(device);\n'
            '      result = vk_device_set_lost(&device->vk, "vkQueueSubmit() failed");\n'
            '   }\n   return result;\n}\n')
    if text.count(why) == 1:
        at = text.rindex(tail)
        text = text[:at] + '      ' + why + '\n' + text[at:]
        path.write_text(text)


def refusals(mesa):
    path = Path(mesa) / 'src/amd/common/ac_ps4_drm.c'
    text = path.read_text()
    if MARK in text:
        return
    helper = (MARK + '\n'
              '#define P2_REFUSE(code, why) ({ static int p2_told; if (p2_told++ < 3) '
              'ps4_log("radv/ps4: refused (%s:%d): %s\\n", __func__, __LINE__, why); (code); })\n')
    # After ps4_log's definition.
    anchor = text.index('\nac_ps4_fprintf(FILE *f')
    anchor = text.rfind('\n', 0, anchor - 1)
    text = text[:anchor] + '\n' + helper + text[anchor:]

    def refuse(body, why_by_line):
        lines = body.split('\n')
        for i, line in enumerate(lines):
            m = re.search(r'return (-E[A-Z]+);', line)
            if m:
                context = ' '.join(l.strip() for l in lines[max(0, i - 2):i])[-90:].replace('"', "'")
                lines[i] = line.replace(m.group(0), f'return P2_REFUSE({m.group(1)}, "{m.group(1)} after: {context}");')
        return '\n'.join(lines)

    for func in ('ac_drm_cs_submit_raw2(', 'ps4_wait_common('):
        start = text.index(func)
        start = text.index('\n{', start)
        end = text.index('\n}\n', start)
        text = text[:start] + refuse(text[start:end], None) + text[end:]
    path.write_text(text)
    print(f'{path}: refusal diagnostics added')


if __name__ == '__main__':
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    main(sys.argv[1])
