// PS4 fork (task T033): DXVK window-system driver for the PS4. One display
// (the TV, 1920x1080 at 60 Hz), windows are whatever HWND the game passes
// (the runtime's SDL dummy-driver window): every window is that display, full
// screen. The Vulkan surface and swapchain come from native/dxvk/
// ps4_videoout_wsi.c (VideoOut), whose vkGetInstanceProcAddr DXVK loads
// (patched src/vulkan/vulkan_loader.cpp). Copied into DXVK's src/wsi/ps4/ by
// tools/build_dxvk.sh ps4.
#if defined(DXVK_WSI_PS4)

#include "../wsi_platform.h"
#include "../wsi_monitor.h"
#include "../wsi_window.h"
#include "../../util/util_error.h"

#include <cstring>
#include <string>

extern "C" VkResult p2_ps4_wsi_create_surface(VkSurfaceKHR *surface);

namespace dxvk::wsi {

  namespace {
    constexpr uint32_t Width = 1920, Height = 1080, Hz = 60;

    HMONITOR theMonitor() { return reinterpret_cast<HMONITOR>(uintptr_t(1)); }

    void fillMode(WsiMode* mode) {
      mode->width = Width;
      mode->height = Height;
      mode->refreshRate = WsiRational{ Hz * 1000, 1000 };
      mode->bitsPerPixel = 32;
      mode->interlaced = false;
    }
  }

  class Ps4WsiDriver : public WsiDriver {
  public:
    std::vector<const char *> getInstanceExtensions() override {
      return { VK_KHR_SURFACE_EXTENSION_NAME };
    }

    HMONITOR getDefaultMonitor() override { return theMonitor(); }
    HMONITOR enumMonitors(uint32_t index) override { return index == 0 ? theMonitor() : nullptr; }
    HMONITOR enumMonitors(const LUID *[], uint32_t, uint32_t index) override { return enumMonitors(index); }

    bool getDisplayName(HMONITOR hMonitor, WCHAR (&Name)[32]) override {
      if (hMonitor != theMonitor())
        return false;
      std::wstring name = LR"(\\.\DISPLAY1)";
      std::memset(Name, 0, sizeof(Name));
      name.copy(Name, name.length(), 0);
      return true;
    }

    bool getDesktopCoordinates(HMONITOR hMonitor, RECT* pRect) override {
      if (hMonitor != theMonitor())
        return false;
      pRect->left = 0; pRect->top = 0; pRect->right = Width; pRect->bottom = Height;
      return true;
    }

    bool getDisplayMode(HMONITOR hMonitor, uint32_t modeNumber, WsiMode* pMode) override {
      if (hMonitor != theMonitor() || modeNumber != 0)
        return false;
      fillMode(pMode);
      return true;
    }

    bool getCurrentDisplayMode(HMONITOR hMonitor, WsiMode* pMode) override { return getDisplayMode(hMonitor, 0, pMode); }
    bool getDesktopDisplayMode(HMONITOR hMonitor, WsiMode* pMode) override { return getDisplayMode(hMonitor, 0, pMode); }
    WsiEdidData getMonitorEdid(HMONITOR) override { return {}; }

    void getWindowSize(HWND, uint32_t* pWidth, uint32_t* pHeight) override {
      if (pWidth) *pWidth = Width;
      if (pHeight) *pHeight = Height;
    }

    void resizeWindow(HWND, DxvkWindowState*, uint32_t, uint32_t) override { }
    bool setWindowMode(HMONITOR, HWND, DxvkWindowState*, const WsiMode&) override { return true; }
    bool enterFullscreenMode(HMONITOR, HWND, DxvkWindowState*, [[maybe_unused]] bool) override { return true; }
    bool leaveFullscreenMode(HWND, DxvkWindowState*, bool) override { return true; }
    bool restoreDisplayMode() override { return true; }
    HMONITOR getWindowMonitor(HWND) override { return theMonitor(); }
    bool isWindow(HWND hWindow) override { return hWindow != nullptr; }
    bool isMinimized(HWND) override { return false; }
    bool isOccluded(HWND) override { return false; }
    void updateFullscreenWindow(HMONITOR, HWND, bool) override { }

    VkResult createSurface(HWND, PFN_vkGetInstanceProcAddr, VkInstance, VkSurfaceKHR* pSurface) override {
      return p2_ps4_wsi_create_surface(pSurface);
    }
  };

  static bool createPs4WsiDriver(WsiDriver **driver) {
    *driver = new Ps4WsiDriver();
    return true;
  }

  WsiBootstrap Ps4WSI = {
    "PS4",
    createPs4WsiDriver
  };

}

#endif
