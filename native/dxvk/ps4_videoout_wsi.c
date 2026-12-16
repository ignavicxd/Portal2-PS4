// PS4 fork (task T032): VK_KHR_surface and VK_KHR_swapchain on top of VideoOut,
// for DXVK on Mesa RADV (DolphinPS4's GNM winsys), which has no window system
// on the PS4. DXVK gets its Vulkan entry points through
// p2_ps4_wsi_get_instance_proc_addr: the surface and swapchain functions are
// answered here, everything else is RADV's (vk_icdGetInstanceProcAddr).
//
// - One surface (the TV), 1920x1080. VK_KHR_swapchain is reported by
//   vkEnumerateDeviceExtensionProperties and removed from vkCreateDevice.
// - Swapchain images: linear R8G8B8A8_UNORM images (VideoOut A8B8G8R8, as
//   DolphinPS4's Vulkan probe that runs on the console) in device-local,
//   host-visible memory (on the PS4 a GPU address is the CPU address),
//   bound 2 MiB aligned and registered with sceVideoOutRegisterBuffers.
// - vkAcquireNextImageKHR: next image in rotation, once VideoOut no longer
//   shows it; the semaphore/fence are signalled by an empty queue submission.
// - vkQueuePresentKHR: a submission waits the semaphores, then the winsys queues
//   a GPU-side flip behind it (ac_ps4_submit_flip), so the CPU does not wait
//   for the frame. P2_PS4_CPU_PRESENT=1 (or a failed GPU flip) goes back to a
//   fence the CPU waits, then sceVideoOutSubmitFlip (vsync for FIFO).
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan_core.h>

#include <orbis/VideoOut.h>
#include <orbis/libkernel.h>

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetInstanceProcAddr(VkInstance instance, const char *name);
int sceSysmoduleLoadModuleInternal(uint32_t id);

enum { IMAGES = 3, WIDTH = 1920, HEIGHT = 1080 };
#define FRAMEBUFFER_ALIGN ((VkDeviceSize)2 << 20)
#define SURFACE_HANDLE ((VkSurfaceKHR)(uintptr_t)0x50533453u)   // "PS4S"

typedef struct Swapchain {
    VkDevice device;
    VkImage images[IMAGES];
    VkDeviceMemory memory[IMAGES];
    uint32_t count, next;
    int buffer_set;
    uint64_t flips;   // submitted; flip n carries flipArg n
    int vsync;
    // The GNM winsys refuses submissions without command buffers (-EINVAL,
    // then VK_ERROR_DEVICE_LOST): acquire and present submit this one, a
    // single barrier recorded once (simultaneous use).
    VkCommandPool pool;
    VkCommandBuffer cmd;
} Swapchain;

static PFN_vkGetInstanceProcAddr real_gipa;
static PFN_vkGetDeviceProcAddr real_gdpa;
static VkPhysicalDevice gpu;
// The instance DXVK created: RADV answers instance and physical-device
// functions only for it (a NULL instance gives the global ones only).
static VkInstance current_instance;
static VkQueue queue;
static int video = -1;
static OrbisKernelEqueue flip_queue;

#define REAL(instance, name) ((PFN_##name)real_gipa(instance, #name))
#define DREAL(device, name) ((PFN_##name)real_gdpa(device, #name))
// GNM winsys (tools/ps4/setup_mesa.sh, ac_ps4_drm.c): sceGnmSubmitAndFlipCommandBuffers
// behind everything submitted so far; 0 on success.
int ac_ps4_submit_flip(int video, unsigned buffer, unsigned mode, int64_t arg);
static int gpu_flip = -1;   // present with a GPU-side flip (P2_PS4_CPU_PRESENT=1: CPU wait + flip)

static void wsi_log(const char *format, const char *detail, long value) {
    fprintf(stderr, "ps4 wsi: ");
    fprintf(stderr, format, detail, value);
    fprintf(stderr, "\n");
}

static int open_video(void) {
    if (video >= 0) return 1;
    sceSysmoduleLoadModuleInternal(0x80000022);   // VideoOut, as DolphinPS4's probe
    video = sceVideoOutOpen(0xff, 0, 0, NULL);
    if (video < 0) { wsi_log("%s %#lx", "sceVideoOutOpen failed", (long)video); return 0; }
    sceKernelCreateEqueue(&flip_queue, "p2 flip");
    sceVideoOutAddFlipEvent(flip_queue, video, NULL);
    return 1;
}

// ---------------------------------------------------------------- instance level
static const VkExtensionProperties surface_extension = {VK_KHR_SURFACE_EXTENSION_NAME, 25};

static VKAPI_ATTR VkResult VKAPI_CALL wsi_EnumerateInstanceExtensionProperties(const char *layer, uint32_t *count,
                                                                              VkExtensionProperties *out) {
    PFN_vkEnumerateInstanceExtensionProperties real = REAL(NULL, vkEnumerateInstanceExtensionProperties);
    if (layer) return real(layer, count, out);
    uint32_t have = 0;
    VkResult r = real(NULL, &have, NULL);
    if (r != VK_SUCCESS) return r;
    if (!out) { *count = have + 1; return VK_SUCCESS; }
    uint32_t room = *count, n = room < have ? room : have;
    r = real(NULL, &n, out);
    if (r < 0) return r;
    if (n < room) { out[n++] = surface_extension; *count = n; return r; }
    *count = n;
    return VK_INCOMPLETE;
}

// Strips the names this layer implements from an extension list (copy in *scratch).
static const char *const *strip(const char *const *names, uint32_t *count, const char *drop, const char ***scratch) {
    *scratch = malloc(sizeof(char *) * (*count + 1));
    uint32_t kept = 0;
    for (uint32_t i = 0; i < *count; ++i)
        if (strcmp(names[i], drop)) (*scratch)[kept++] = names[i];
    *count = kept;
    return *scratch;
}

static VKAPI_ATTR VkResult VKAPI_CALL wsi_CreateInstance(const VkInstanceCreateInfo *info, const VkAllocationCallbacks *alloc,
                                                        VkInstance *instance) {
    VkInstanceCreateInfo copy = *info;
    const char **scratch = NULL;
    copy.ppEnabledExtensionNames = strip(info->ppEnabledExtensionNames, &copy.enabledExtensionCount,
                                         VK_KHR_SURFACE_EXTENSION_NAME, &scratch);
    VkResult r = REAL(NULL, vkCreateInstance)(&copy, alloc, instance);
    if (r == VK_SUCCESS) {
        current_instance = *instance;
        real_gdpa = (PFN_vkGetDeviceProcAddr)real_gipa(current_instance, "vkGetDeviceProcAddr");
    }
    free(scratch);
    return r;
}

static VKAPI_ATTR void VKAPI_CALL wsi_DestroySurfaceKHR(VkInstance i, VkSurfaceKHR s, const VkAllocationCallbacks *a) {
    (void)i; (void)s; (void)a;
}
static VKAPI_ATTR VkResult VKAPI_CALL wsi_GetPhysicalDeviceSurfaceSupportKHR(VkPhysicalDevice d, uint32_t family,
                                                                            VkSurfaceKHR s, VkBool32 *supported) {
    (void)d; (void)s;
    *supported = family == 0;
    return VK_SUCCESS;
}
static VKAPI_ATTR VkResult VKAPI_CALL wsi_GetPhysicalDeviceSurfaceCapabilitiesKHR(VkPhysicalDevice d, VkSurfaceKHR s,
                                                                                 VkSurfaceCapabilitiesKHR *caps) {
    (void)d; (void)s;
    memset(caps, 0, sizeof(*caps));
    caps->minImageCount = 2;
    caps->maxImageCount = IMAGES;
    caps->currentExtent = (VkExtent2D){WIDTH, HEIGHT};
    caps->minImageExtent = caps->maxImageExtent = caps->currentExtent;
    caps->maxImageArrayLayers = 1;
    caps->supportedTransforms = caps->currentTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    caps->supportedCompositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    caps->supportedUsageFlags = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    return VK_SUCCESS;
}
static VKAPI_ATTR VkResult VKAPI_CALL wsi_GetPhysicalDeviceSurfaceFormatsKHR(VkPhysicalDevice d, VkSurfaceKHR s,
                                                                            uint32_t *count, VkSurfaceFormatKHR *out) {
    (void)d; (void)s;
    if (!out) { *count = 1; return VK_SUCCESS; }
    if (!*count) return VK_INCOMPLETE;
    out[0] = (VkSurfaceFormatKHR){VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
    *count = 1;
    return VK_SUCCESS;
}
static VKAPI_ATTR VkResult VKAPI_CALL wsi_GetPhysicalDeviceSurfacePresentModesKHR(VkPhysicalDevice d, VkSurfaceKHR s,
                                                                                 uint32_t *count, VkPresentModeKHR *out) {
    (void)d; (void)s;
    static const VkPresentModeKHR modes[] = {VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR};
    if (!out) { *count = 2; return VK_SUCCESS; }
    uint32_t n = *count < 2 ? *count : 2;
    memcpy(out, modes, n * sizeof(*modes));
    *count = n;
    return n < 2 ? VK_INCOMPLETE : VK_SUCCESS;
}

// Surface of the runtime's DXVK WSI driver (the window handle does not matter).
VkResult p2_ps4_wsi_create_surface(VkSurfaceKHR *surface) {
    if (!open_video()) return VK_ERROR_INITIALIZATION_FAILED;
    *surface = SURFACE_HANDLE;
    return VK_SUCCESS;
}

// ---------------------------------------------------------------- device level
static const VkExtensionProperties swapchain_extension = {VK_KHR_SWAPCHAIN_EXTENSION_NAME, 70};

static VKAPI_ATTR VkResult VKAPI_CALL wsi_EnumerateDeviceExtensionProperties(VkPhysicalDevice d, const char *layer,
                                                                            uint32_t *count, VkExtensionProperties *out) {
    PFN_vkEnumerateDeviceExtensionProperties real =
        (PFN_vkEnumerateDeviceExtensionProperties)real_gipa(current_instance, "vkEnumerateDeviceExtensionProperties");
    if (layer) return real(d, layer, count, out);
    uint32_t have = 0;
    VkResult r = real(d, NULL, &have, NULL);
    if (r != VK_SUCCESS) return r;
    if (!out) { *count = have + 1; return VK_SUCCESS; }
    uint32_t room = *count, n = room < have ? room : have;
    r = real(d, NULL, &n, out);
    if (r < 0) return r;
    if (n < room) { out[n++] = swapchain_extension; *count = n; return r; }
    *count = n;
    return VK_INCOMPLETE;
}

static VKAPI_ATTR VkResult VKAPI_CALL wsi_CreateDevice(VkPhysicalDevice d, const VkDeviceCreateInfo *info,
                                                      const VkAllocationCallbacks *alloc, VkDevice *device) {
    VkDeviceCreateInfo copy = *info;
    const char **scratch = NULL;
    copy.ppEnabledExtensionNames = strip(info->ppEnabledExtensionNames, &copy.enabledExtensionCount,
                                         VK_KHR_SWAPCHAIN_EXTENSION_NAME, &scratch);
    PFN_vkCreateDevice real = (PFN_vkCreateDevice)real_gipa(current_instance, "vkCreateDevice");
    VkResult r = real(d, &copy, alloc, device);
    free(scratch);
    if (r == VK_SUCCESS) gpu = d;
    return r;
}

static VKAPI_ATTR void VKAPI_CALL wsi_GetDeviceQueue(VkDevice device, uint32_t family, uint32_t index, VkQueue *out) {
    DREAL(device, vkGetDeviceQueue)(device, family, index, out);
    if (!queue && family == 0) queue = *out;
}

static uint32_t memory_type(VkPhysicalDevice d, uint32_t bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties props;
    ((PFN_vkGetPhysicalDeviceMemoryProperties)real_gipa(current_instance, "vkGetPhysicalDeviceMemoryProperties"))(d, &props);
    for (uint32_t i = 0; i < props.memoryTypeCount; ++i)
        if ((bits >> i & 1) && (props.memoryTypes[i].propertyFlags & want) == want) return i;
    return UINT32_MAX;
}

static void destroy_images(Swapchain *s) {
    for (uint32_t i = 0; i < s->count; ++i) {
        if (s->images[i]) DREAL(s->device, vkDestroyImage)(s->device, s->images[i], NULL);
        if (s->memory[i]) DREAL(s->device, vkFreeMemory)(s->device, s->memory[i], NULL);
    }
    if (s->pool) DREAL(s->device, vkDestroyCommandPool)(s->device, s->pool, NULL);
    s->pool = VK_NULL_HANDLE;
}

static VkResult make_barrier_cmd(Swapchain *s) {
    VkDevice device = s->device;
    VkCommandPoolCreateInfo pool = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = 0};
    VkResult r = DREAL(device, vkCreateCommandPool)(device, &pool, NULL, &s->pool);
    if (r != VK_SUCCESS) return r;
    VkCommandBufferAllocateInfo allocate = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                            .commandPool = s->pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                                            .commandBufferCount = 1};
    r = DREAL(device, vkAllocateCommandBuffers)(device, &allocate, &s->cmd);
    if (r != VK_SUCCESS) return r;
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                      .flags = VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT};
    r = DREAL(device, vkBeginCommandBuffer)(s->cmd, &begin);
    if (r != VK_SUCCESS) return r;
    VkMemoryBarrier barrier = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                               .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
                               .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT};
    DREAL(device, vkCmdPipelineBarrier)(s->cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                                        0, 1, &barrier, 0, NULL, 0, NULL);
    return DREAL(device, vkEndCommandBuffer)(s->cmd);
}

static VKAPI_ATTR VkResult VKAPI_CALL wsi_CreateSwapchainKHR(VkDevice device, const VkSwapchainCreateInfoKHR *info,
                                                            const VkAllocationCallbacks *alloc, VkSwapchainKHR *out) {
    (void)alloc;
    if (!open_video()) return VK_ERROR_SURFACE_LOST_KHR;
    if (info->oldSwapchain) {   // VideoOut has one buffer set per port here: release the old one first
        Swapchain *old = (Swapchain *)(uintptr_t)info->oldSwapchain;
        if (old->buffer_set >= 0) { sceVideoOutUnregisterBuffers(video, old->buffer_set); old->buffer_set = -1; }
    }
    Swapchain *s = calloc(1, sizeof(*s));
    if (!s) return VK_ERROR_OUT_OF_HOST_MEMORY;
    s->device = device;
    s->buffer_set = -1;
    s->vsync = info->presentMode != VK_PRESENT_MODE_IMMEDIATE_KHR;
    s->count = info->minImageCount < 2 ? 2 : info->minImageCount > IMAGES ? IMAGES : info->minImageCount;
    VkResult made = make_barrier_cmd(s);
    if (made != VK_SUCCESS) { destroy_images(s); free(s); return made; }
    void *addresses[IMAGES];
    uint32_t pitch_pixels = WIDTH;
    for (uint32_t i = 0; i < s->count; ++i) {
        VkImageCreateInfo image = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
            .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {WIDTH, HEIGHT, 1}, .mipLevels = 1, .arrayLayers = 1,
            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_LINEAR,
            .usage = info->imageUsage, .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        };
        VkResult r = DREAL(device, vkCreateImage)(device, &image, NULL, &s->images[i]);
        if (r != VK_SUCCESS) { destroy_images(s); free(s); return r; }
        VkMemoryRequirements req;
        DREAL(device, vkGetImageMemoryRequirements)(device, s->images[i], &req);
        uint32_t type = memory_type(gpu, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT |
                                                             VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
        if (type == UINT32_MAX) { destroy_images(s); free(s); return VK_ERROR_OUT_OF_DEVICE_MEMORY; }
        VkMemoryAllocateInfo allocate = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                                         .allocationSize = req.size + FRAMEBUFFER_ALIGN, .memoryTypeIndex = type};
        r = DREAL(device, vkAllocateMemory)(device, &allocate, NULL, &s->memory[i]);
        if (r != VK_SUCCESS) { destroy_images(s); free(s); return r; }
        void *mapped = NULL;
        r = DREAL(device, vkMapMemory)(device, s->memory[i], 0, VK_WHOLE_SIZE, 0, &mapped);
        if (r != VK_SUCCESS) { destroy_images(s); free(s); return r; }
        uintptr_t base = (uintptr_t)mapped, aligned = (base + FRAMEBUFFER_ALIGN - 1) & ~(uintptr_t)(FRAMEBUFFER_ALIGN - 1);
        DREAL(device, vkBindImageMemory)(device, s->images[i], s->memory[i], aligned - base);
        addresses[i] = (void *)aligned;
        VkImageSubresource sub = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0};
        VkSubresourceLayout layout;
        DREAL(device, vkGetImageSubresourceLayout)(device, s->images[i], &sub, &layout);
        pitch_pixels = (uint32_t)(layout.rowPitch / 4);
    }
    OrbisVideoOutBufferAttribute attribute;
    sceVideoOutSetBufferAttribute(&attribute, ORBIS_VIDEO_OUT_PIXEL_FORMAT_A8B8G8R8_SRGB, ORBIS_VIDEO_OUT_TILING_MODE_LINEAR,
                                  ORBIS_VIDEO_OUT_ASPECT_RATIO_16_9, WIDTH, HEIGHT, pitch_pixels);
    s->buffer_set = sceVideoOutRegisterBuffers(video, 0, addresses, (int)s->count, &attribute);
    if (s->buffer_set < 0) {
        wsi_log("%s %#lx", "sceVideoOutRegisterBuffers failed", (long)s->buffer_set);
        destroy_images(s); free(s);
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    wsi_log("%s, pitch %ld pixels", "swapchain ready", (long)pitch_pixels);
    *out = (VkSwapchainKHR)(uintptr_t)s;
    return VK_SUCCESS;
}

static VKAPI_ATTR void VKAPI_CALL wsi_DestroySwapchainKHR(VkDevice device, VkSwapchainKHR handle,
                                                         const VkAllocationCallbacks *alloc) {
    (void)device; (void)alloc;
    Swapchain *s = (Swapchain *)(uintptr_t)handle;
    if (!s) return;
    if (s->buffer_set >= 0) sceVideoOutUnregisterBuffers(video, s->buffer_set);
    destroy_images(s);
    free(s);
}

static VKAPI_ATTR VkResult VKAPI_CALL wsi_GetSwapchainImagesKHR(VkDevice device, VkSwapchainKHR handle,
                                                               uint32_t *count, VkImage *out) {
    (void)device;
    Swapchain *s = (Swapchain *)(uintptr_t)handle;
    if (!out) { *count = s->count; return VK_SUCCESS; }
    uint32_t n = *count < s->count ? *count : s->count;
    memcpy(out, s->images, n * sizeof(VkImage));
    *count = n;
    return n < s->count ? VK_INCOMPLETE : VK_SUCCESS;
}

// Signals a semaphore and/or fence once the queue reaches this point.
static VkResult signal(Swapchain *s, VkSemaphore semaphore, VkFence fence) {
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &s->cmd,
                           .signalSemaphoreCount = semaphore ? 1u : 0u, .pSignalSemaphores = &semaphore};
    return DREAL(s->device, vkQueueSubmit)(queue, 1, &submit, fence);
}

static VKAPI_ATTR VkResult VKAPI_CALL wsi_AcquireNextImageKHR(VkDevice device, VkSwapchainKHR handle, uint64_t timeout,
                                                             VkSemaphore semaphore, VkFence fence, uint32_t *index) {
    (void)timeout;
    Swapchain *s = (Swapchain *)(uintptr_t)handle;
    // The image in rotation was shown by flip (flips - count + 1); it is off screen once the
    // next one is on screen.
    if (s->flips >= s->count - 1) {
        int64_t needed = (int64_t)(s->flips - s->count + 2);
        for (int tries = 0; tries < 50; ++tries) {
            OrbisVideoOutFlipStatus status;
            memset(&status, 0, sizeof(status));
            if (sceVideoOutGetFlipStatus(video, &status) < 0 || status.flipArg >= needed) break;
            OrbisKernelEvent event;
            int got = 0;
            OrbisKernelUseconds wait = 5000;
            sceKernelWaitEqueue(flip_queue, &event, 1, &got, &wait);
        }
    }
    *index = s->next;
    s->next = (s->next + 1) % s->count;
    (void)device;
    return signal(s, semaphore, fence);
}

static VKAPI_ATTR VkResult VKAPI_CALL wsi_QueuePresentKHR(VkQueue q, const VkPresentInfoKHR *info) {
    VkResult result = VK_SUCCESS;
    for (uint32_t i = 0; i < info->swapchainCount; ++i) {
        Swapchain *s = (Swapchain *)(uintptr_t)info->pSwapchains[i];
        VkDevice device = s->device;
        VkPipelineStageFlags stages[16];
        for (unsigned k = 0; k < 16; ++k) stages[k] = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                               .waitSemaphoreCount = i == 0 ? (info->waitSemaphoreCount < 16 ? info->waitSemaphoreCount : 16) : 0,
                               .pWaitSemaphores = info->pWaitSemaphores, .pWaitDstStageMask = stages,
                               .commandBufferCount = 1, .pCommandBuffers = &s->cmd};
        const unsigned mode = s->vsync ? ORBIS_VIDEO_OUT_FLIP_VSYNC : ORBIS_VIDEO_OUT_FLIP_HSYNC;
        if (gpu_flip < 0) gpu_flip = getenv("P2_PS4_CPU_PRESENT") ? 0 : 1;
        if (gpu_flip) {
            // GPU-side flip: the flip is queued behind this submission (and the frame's work
            // before it), so the CPU goes on with the next frame instead of waiting for the GPU.
            // RADV submits synchronously (native timelines, no submit thread), so the frame is
            // in the GNM queue when vkQueueSubmit returns. Acquire waits on flipArg as before.
            VkResult r = DREAL(device, vkQueueSubmit)(q, 1, &submit, VK_NULL_HANDLE);
            if (r == VK_SUCCESS) {
                int flip = ac_ps4_submit_flip(video, info->pImageIndices[i], mode, (int64_t)(s->flips + 1));
                if (flip == 0) {
                    ++s->flips;
                } else {
                    wsi_log("%s %#lx", "GPU flip failed, presenting from the CPU from now on", (long)flip);
                    gpu_flip = 0;
                    r = DREAL(device, vkQueueWaitIdle)(q);
                    if (r == VK_SUCCESS) {
                        if (sceVideoOutSubmitFlip(video, (int)info->pImageIndices[i], mode, (int64_t)(s->flips + 1)) < 0)
                            r = VK_ERROR_SURFACE_LOST_KHR;
                        else
                            ++s->flips;
                    }
                }
            }
            if (info->pResults) info->pResults[i] = r;
            if (r != VK_SUCCESS) result = r;
            continue;
        }
        VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        VkFence fence = VK_NULL_HANDLE;
        DREAL(device, vkCreateFence)(device, &fence_info, NULL, &fence);
        VkResult r = DREAL(device, vkQueueSubmit)(q, 1, &submit, fence);
        if (r == VK_SUCCESS) r = DREAL(device, vkWaitForFences)(device, 1, &fence, VK_TRUE, UINT64_MAX);
        DREAL(device, vkDestroyFence)(device, fence, NULL);
        if (r == VK_SUCCESS) {
            int flip = sceVideoOutSubmitFlip(video, (int)info->pImageIndices[i], mode, (int64_t)(s->flips + 1));
            if (flip < 0) r = VK_ERROR_SURFACE_LOST_KHR;
            else ++s->flips;
        }
        if (info->pResults) info->pResults[i] = r;
        if (r != VK_SUCCESS) result = r;
    }
    return result;
}

// ---------------------------------------------------------------- lookup
#define ENTRY(name) {"vk" #name, (PFN_vkVoidFunction)wsi_##name}
static const struct { const char *name; PFN_vkVoidFunction fn; } device_entries[] = {
    ENTRY(CreateSwapchainKHR), ENTRY(DestroySwapchainKHR), ENTRY(GetSwapchainImagesKHR),
    ENTRY(AcquireNextImageKHR), ENTRY(QueuePresentKHR), ENTRY(GetDeviceQueue),
};
static PFN_vkVoidFunction find_device(const char *name) {
    for (size_t i = 0; i < sizeof(device_entries) / sizeof(device_entries[0]); ++i)
        if (!strcmp(name, device_entries[i].name)) return device_entries[i].fn;
    return NULL;
}

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL wsi_GetDeviceProcAddr(VkDevice device, const char *name) {
    PFN_vkVoidFunction mine = find_device(name);
    return mine ? mine : real_gdpa(device, name);
}

PFN_vkVoidFunction VKAPI_CALL p2_ps4_wsi_get_instance_proc_addr(VkInstance instance, const char *name);
static const struct { const char *name; PFN_vkVoidFunction fn; } instance_entries[] = {
    ENTRY(EnumerateInstanceExtensionProperties), ENTRY(CreateInstance), ENTRY(DestroySurfaceKHR),
    ENTRY(GetPhysicalDeviceSurfaceSupportKHR), ENTRY(GetPhysicalDeviceSurfaceCapabilitiesKHR),
    ENTRY(GetPhysicalDeviceSurfaceFormatsKHR), ENTRY(GetPhysicalDeviceSurfacePresentModesKHR),
    ENTRY(EnumerateDeviceExtensionProperties), ENTRY(CreateDevice), ENTRY(GetDeviceProcAddr),
};

PFN_vkVoidFunction VKAPI_CALL p2_ps4_wsi_get_instance_proc_addr(VkInstance instance, const char *name) {
    if (!real_gipa) {
        real_gipa = vk_icdGetInstanceProcAddr;
    }
    if (!strcmp(name, "vkGetInstanceProcAddr")) return (PFN_vkVoidFunction)p2_ps4_wsi_get_instance_proc_addr;
    for (size_t i = 0; i < sizeof(instance_entries) / sizeof(instance_entries[0]); ++i)
        if (!strcmp(name, instance_entries[i].name)) return instance_entries[i].fn;
    PFN_vkVoidFunction mine = find_device(name);
    return mine ? mine : real_gipa(instance, name);
}
