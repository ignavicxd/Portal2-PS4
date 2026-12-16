#!/usr/bin/env python3
"""PS4 fork (task T033): adapts a copy of DXVK's tree for the PS4 build
(tools/build_dxvk.sh ps4). Idempotent; each edit checks its anchor.

- meson.build: no SDL/GLFW needed when the cross file sets p2_ps4 = true;
  DXVK_WSI_PS4 is defined instead.
- src/wsi: the PS4 driver (native/dxvk/wsi_platform_ps4.cpp), registered and
  chosen when DXVK_WSI_DRIVER is unset.
- src/vulkan/vulkan_loader.cpp: vkGetInstanceProcAddr comes from
  native/dxvk/ps4_videoout_wsi.c (RADV linked in, VideoOut swapchain), not dlopen.
- src/d3d9/meson.build: a static library (nothing is loaded at run time).

    python3 tools/dxvk_ps4_patch.py DXVK_TREE
"""
import sys
from pathlib import Path


def edit(path, anchor, replacement, marker):
    text = path.read_text()
    if marker in text:
        return
    if anchor not in text:
        sys.exit(f'{path}: anchor not found: {anchor[:60]!r}')
    path.write_text(text.replace(anchor, replacement, 1))


def main(tree):
    tree = Path(tree)
    edit(tree / 'meson.build',
         "  if (not lib_sdl3.found() and not lib_sdl2.found() and not lib_glfw.found())\n",
         "  if meson.is_cross_build() and meson.get_external_property('p2_ps4', false)\n"
         "    compiler_args += ['-DDXVK_WSI_PS4']  # PS4 fork: VideoOut (src/wsi/ps4)\n"
         "  elif (not lib_sdl3.found() and not lib_sdl2.found() and not lib_glfw.found())\n",
         'DXVK_WSI_PS4')
    edit(tree / 'src/wsi/meson.build',
         "  'glfw/wsi_window_glfw.cpp',\n",
         "  'glfw/wsi_window_glfw.cpp',\n  'ps4/wsi_platform_ps4.cpp',\n",
         'ps4/wsi_platform_ps4.cpp')
    edit(tree / 'src/wsi/wsi_platform.h',
         "#if defined(DXVK_WSI_GLFW)\n  extern WsiBootstrap GlfwWSI;\n#endif\n",
         "#if defined(DXVK_WSI_GLFW)\n  extern WsiBootstrap GlfwWSI;\n#endif\n"
         "#if defined(DXVK_WSI_PS4)\n  extern WsiBootstrap Ps4WSI;\n#endif\n",
         'Ps4WSI')
    edit(tree / 'src/wsi/wsi_platform.cpp',
         "#if defined(DXVK_WSI_GLFW)\n    &GlfwWSI,\n#endif\n",
         "#if defined(DXVK_WSI_GLFW)\n    &GlfwWSI,\n#endif\n#if defined(DXVK_WSI_PS4)\n    &Ps4WSI,\n#endif\n",
         '&Ps4WSI')
    edit(tree / 'src/wsi/wsi_platform.cpp',
         '#if defined(DXVK_WSI_WIN32)\n        hint = "Win32";\n#else',
         '#if defined(DXVK_WSI_WIN32)\n        hint = "Win32";\n#elif defined(DXVK_WSI_PS4)\n        hint = "PS4";\n#else',
         'hint = "PS4"')
    edit(tree / 'src/vulkan/vulkan_loader.cpp',
         "  static std::pair<HMODULE, PFN_vkGetInstanceProcAddr> loadVulkanLibrary() {\n",
         "  static std::pair<HMODULE, PFN_vkGetInstanceProcAddr> loadVulkanLibrary() {\n"
         "#if defined(DXVK_WSI_PS4)\n"
         "    // PS4 fork: RADV is linked in; native/dxvk/ps4_videoout_wsi.c adds the VideoOut swapchain.\n"
         "    return std::make_pair(HMODULE(nullptr), &p2_ps4_wsi_get_instance_proc_addr);\n"
         "#endif\n",
         'p2_ps4_wsi_get_instance_proc_addr);')
    edit(tree / 'src/vulkan/vulkan_loader.cpp',
         "namespace dxvk::vk {\n",
         "#if defined(DXVK_WSI_PS4)\n"
         "extern \"C\" PFN_vkVoidFunction VKAPI_CALL p2_ps4_wsi_get_instance_proc_addr(VkInstance instance, const char *name);\n"
         "#endif\n\nnamespace dxvk::vk {\n",
         'extern "C" PFN_vkVoidFunction VKAPI_CALL p2_ps4_wsi_get_instance_proc_addr')
    edit(tree / 'src/d3d9/meson.build',
         "d3d9_dll = shared_library(",
         "if meson.is_cross_build() and meson.get_external_property('p2_ps4', false)\n"
         "  # PS4 fork: linked into the eboot.\n"
         "  d3d9_dll = static_library(dxvk_name_prefix+'d3d9', d3d9_src, glsl_generator.process(d3d9_shaders),\n"
         "    dependencies : [ dxso_dep, dxvk_dep ], include_directories : dxvk_include_path)\n"
         "else\n"
         "d3d9_dll = shared_library(",
         "PS4 fork: linked into the eboot")
    # Managed textures keep a host-visible copy of every subresource next to the image (BACKED map
    # mode; the 32-bit unmapping is not built on x86-64). The PS4 app has ~2.5 GB of direct
    # memory for everything (GPU and the game's heap): once a managed texture is uploaded, drop
    # the copy as UnlockImage already does for D3DPOOL_DEFAULT; a later Lock reads the image back.
    edit(tree / 'src/d3d9/d3d9_device.cpp',
         "    pResource->ClearDirtyBoxes();\n"
         "    pResource->ClearNeedsUpload();\n"
         "  }\n",
         "    pResource->ClearDirtyBoxes();\n"
         "    pResource->ClearNeedsUpload();\n"
         "#ifdef DXVK_WSI_PS4\n"
         "    // PS4 fork: managed copy dropped once uploaded (tools/dxvk_ps4_patch.py).\n"
         "    if (pResource->GetMapMode() == D3D9_COMMON_TEXTURE_MAP_MODE_BACKED\n"
         "     && !pResource->IsDynamic() && !pResource->IsAnySubresourceLocked()\n"
         "     && pResource->GetFormatMapping().ConversionFormatInfo.FormatType == D3D9ConversionFormat_None)\n"
         "      pResource->DestroyBuffer();\n"
         "#endif\n"
         "  }\n",
         "PS4 fork: managed copy dropped once uploaded")
    # Every memory type draws from the same direct memory on the PS4 (2.5 GiB for the whole
    # app): when an allocation fails, the empty chunks of all heaps go back, not only those of
    # the failing heap (01.49/01.53: the second map load ran out while idle staging chunks of
    # the host-visible heap were still held).
    edit(tree / 'src/dxvk/dxvk_memory.cpp',
         "    if (vk->vkAllocateMemory(vk->device(), &memoryInfo, nullptr, &result.memory)) {\n"
         "      freeEmptyChunksInHeap(*type.heap, VkDeviceSize(-1), high_resolution_clock::time_point());\n",
         "    if (vk->vkAllocateMemory(vk->device(), &memoryInfo, nullptr, &result.memory)) {\n"
         "      // PS4 fork: one physical pool behind every heap\n"
         "      for (uint32_t i = 0; i < m_memHeapCount; i++)\n"
         "        freeEmptyChunksInHeap(m_memHeaps[i], VkDeviceSize(-1), high_resolution_clock::time_point());\n",
         "PS4 fork: one physical pool behind every heap")
    # 01.60 split screen: the game's heap ran out (guest 796 + GPU 1734 MiB = the whole 2560)
    # right after a new 256 MiB chunk. DXVK keeps up to one max-size empty chunk per device pool
    # (four per mapped pool) and grows chunks up to 256 MiB: cap them at 64 MiB on the PS4, so
    # less memory sits idle and an empty chunk appears sooner.
    edit(tree / 'src/dxvk/dxvk_memory.cpp',
         "    // Always use at least the minimum chunk size\n"
         "    return std::max(size, DxvkMemoryPool::MinChunkSize);\n",
         "#ifdef DXVK_WSI_PS4\n"
         "    // PS4 fork: 64 MiB chunks at most (direct memory shared with the game's heap)\n"
         "    size = std::min<VkDeviceSize>(size, 64ull << 20);\n"
         "#endif\n"
         "    // Always use at least the minimum chunk size\n"
         "    return std::max(size, DxvkMemoryPool::MinChunkSize);\n",
         "PS4 fork: 64 MiB chunks at most")
    # When the game's heap runs out of direct memory, runtime/ps4/vm_orbis.c calls
    # p2_dxvk_trim(): every empty chunk of every heap goes back (Mesa releases them once the GPU
    # is done, ac_ps4_reclaim in tools/ps4/mesa_ps4_extra.py).
    edit(tree / 'src/dxvk/dxvk_memory.h',
         "  class DxvkMemoryAllocator {\n"
         "    friend DxvkResourceAllocation;\n"
         "    friend DxvkLocalAllocationCache;\n"
         "    friend DxvkSharedAllocationCache;\n",
         "  class DxvkMemoryAllocator {\n"
         "    friend DxvkResourceAllocation;\n"
         "    friend DxvkLocalAllocationCache;\n"
         "    friend DxvkSharedAllocationCache;\n"
         "  public:\n"
         "    // PS4 fork: frees every empty chunk (p2_dxvk_trim, the game's heap ran out)\n"
         "    void p2Trim();\n"
         "  private:\n",
         "PS4 fork: frees every empty chunk")
    edit(tree / 'src/dxvk/dxvk_memory.cpp',
         "  DxvkMemoryAllocator::DxvkMemoryAllocator(DxvkDevice* device)\n",
         "  // PS4 fork: the allocator p2_dxvk_trim() trims (the last one created)\n"
         "  static std::atomic<DxvkMemoryAllocator*> p2_ps4_allocator = { nullptr };\n"
         "\n"
         "  void DxvkMemoryAllocator::p2Trim() {\n"
         "    std::unique_lock lock(m_mutex);\n"
         "    for (uint32_t i = 0; i < m_memHeapCount; i++)\n"
         "      freeEmptyChunksInHeap(m_memHeaps[i], VkDeviceSize(-1), high_resolution_clock::time_point());\n"
         "  }\n"
         "\n"
         "\n"
         "  DxvkMemoryAllocator::DxvkMemoryAllocator(DxvkDevice* device)\n",
         "static std::atomic<DxvkMemoryAllocator*> p2_ps4_allocator")
    edit(tree / 'src/dxvk/dxvk_memory.cpp',
         "    updateMemoryHeapBudgets();\n"
         "  }\n"
         "  \n"
         "  \n"
         "  DxvkMemoryAllocator::~DxvkMemoryAllocator() {\n",
         "    updateMemoryHeapBudgets();\n"
         "    p2_ps4_allocator.store(this);\n"
         "  }\n"
         "  \n"
         "  \n"
         "  DxvkMemoryAllocator::~DxvkMemoryAllocator() {\n"
         "    DxvkMemoryAllocator* p2_self = this;\n"
         "    p2_ps4_allocator.compare_exchange_strong(p2_self, nullptr);\n",
         "p2_ps4_allocator.store(this);")
    path = tree / 'src/dxvk/dxvk_memory.cpp'
    text = path.read_text()
    if 'extern "C" void p2_dxvk_trim' not in text:
        path.write_text(text.rstrip('\n') + '\n\n'
                        '// PS4 fork: called by runtime/ps4/vm_orbis.c when the game\'s heap runs out.\n'
                        'extern "C" void p2_dxvk_trim(void);\n'
                        'extern "C" void p2_dxvk_trim(void) {\n'
                        '  if (dxvk::DxvkMemoryAllocator* allocator = dxvk::p2_ps4_allocator.load())\n'
                        '    allocator->p2Trim();\n'
                        '}\n')
    path = tree / 'src/dxvk/dxvk_memory.cpp'
    text = path.read_text()
    if '#include <atomic>' not in text:
        path.write_text('#include <atomic>\n' + text)
    # libc++ on the PS4: util_math.h uses size_t without including stddef.h.
    path = tree / 'src/util/util_math.h'
    text = path.read_text()
    if '#include <stddef.h>' not in text:
        path.write_text(text.replace('#pragma once\n', '#pragma once\n\n#include <stddef.h>\n', 1))
    # Close the if/else after the shared_library(...) call.
    path = tree / 'src/d3d9/meson.build'
    text = path.read_text()
    if 'endif  # p2_ps4' not in text:
        start = text.index('d3d9_dll = shared_library(')
        end = text.index('\n)\n', start) + 3
        text = text[:end] + 'endif  # p2_ps4\n' + text[end:]
        path.write_text(text)


if __name__ == '__main__':
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    main(sys.argv[1])
