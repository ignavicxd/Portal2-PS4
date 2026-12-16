// PS4 fork (task T033): the runtime's native Direct3D 9 contract
// (runtime/d3d9/d3d9metal.h, written for mtld3d on Apple) on top of DXVK's
// d3d9, so shaderapivk.so renders through Vulkan: Mesa RADV on the PS4
// (DolphinPS4's GNM winsys), any Vulkan driver on the Linux test host.
//
// Built inside DXVK's d3d9 library by tools/build_dxvk.sh (added to
// src/d3d9/meson.build, exported in d3d9.sym). What the contract asks and
// how it is met here:
// - HWND values are the host SDL_Window*: DXVK native's SDL2 WSI takes the
//   same handles (on the PS4, its VideoOut WSI ignores them).
// - Lock pointers in guest memory: DXVK returns Vulkan-mapped or heap
//   memory; runtime/d3d9.c gives the game guest copies of those locks
//   ("shadow" locks), so alloc_app is not needed here.
// - vendor_id/device_id: passed to DXVK as d3d9.customVendorId/DeviceId
//   (Source picks its per-vendor paths from them), ahead of DXVK_CONFIG.
// - blocking_begin/end: not used yet (waits inside DXVK keep the guest gate).
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "d3d9_include.h"
#include "d3d9metal.h"   // runtime/d3d9/d3d9metal.h, copied next to this file

extern "C" IDirect3D9 *__stdcall Direct3DCreate9(UINT nSDKVersion);

namespace {
  D3D9MetalHost g_host;
  bool g_ready = false;

  std::string hex(unsigned value) {
    char text[16];
    std::snprintf(text, sizeof(text), "%04x", value);
    return text;
  }
}

extern "C" DLLEXPORT int d3d9metal_init(const D3D9MetalHost *host) {
  if (!host)
    return D3D9METAL_E_NULL;
  if (g_ready)
    return D3D9METAL_E_ALREADY;
  if (host->size < offsetof(D3D9MetalHost, cache_dir) || !host->alloc_app || !host->free_app
   || !host->blocking_begin || !host->blocking_end)
    return D3D9METAL_E_INVALID;
  std::memset(&g_host, 0, sizeof(g_host));
  std::memcpy(&g_host, host, host->size < sizeof(g_host) ? host->size : sizeof(g_host));

  // Vendor/device the game sees; the user's DXVK_CONFIG comes after (last one wins).
  std::string config;
  if (g_host.vendor_id)
    config += "d3d9.customVendorId = " + hex(g_host.vendor_id) + ";";
  if (g_host.device_id)
    config += "d3d9.customDeviceId = " + hex(g_host.device_id) + ";";
  if (const char *given = std::getenv("DXVK_CONFIG"))
    config += given;
  if (!config.empty())
    setenv("DXVK_CONFIG", config.c_str(), 1);
#ifndef P2_DXVK_PS4
  // DXVK native picks no window system by itself: SDL2, the runtime's (HWND = SDL_Window*).
  setenv("DXVK_WSI_DRIVER", "SDL2", 0);
#endif
  if (g_host.cache_dir && !std::getenv("DXVK_STATE_CACHE_PATH"))
    setenv("DXVK_STATE_CACHE_PATH", g_host.cache_dir, 0);

  g_ready = true;
  std::fprintf(stderr, "d3d9metal-dxvk: ready (DXVK_CONFIG=%s)\n", config.c_str());
  return D3D9METAL_OK;
}

extern "C" DLLEXPORT void *d3d9metal_Direct3DCreate9(unsigned sdk_version) {
  return g_ready ? Direct3DCreate9(sdk_version) : nullptr;
}
