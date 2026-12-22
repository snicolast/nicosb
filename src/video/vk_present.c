/* vk_present.c: see vk_present.h.
 *
 * The simplest Vulkan path that scales well: the picture goes into a host-visible
 * buffer, is copied into an image, and that image is blitted (linear filter) into
 * the swapchain image, centred with its aspect kept, over a black clear. No
 * shaders, no render pass. FIFO present, so the game waits for the display.
 */
#include "vk_present.h"

#define VK_NO_PROTOTYPES 1
#define VK_USE_PLATFORM_WIN32_KHR 1
#include <vulkan/vulkan.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static VkpLogFn LOG;
static HWND g_hwnd;
static HMODULE g_lib;
static int g_ok;

#define VKFN(name) static PFN_##name name;
VKFN(vkGetInstanceProcAddr) VKFN(vkCreateInstance) VKFN(vkDestroyInstance)
VKFN(vkEnumeratePhysicalDevices) VKFN(vkGetPhysicalDeviceProperties) VKFN(vkGetPhysicalDeviceFeatures)
VKFN(vkGetPhysicalDeviceQueueFamilyProperties) VKFN(vkGetPhysicalDeviceMemoryProperties)
VKFN(vkCreateWin32SurfaceKHR) VKFN(vkDestroySurfaceKHR)
VKFN(vkGetPhysicalDeviceSurfaceSupportKHR) VKFN(vkGetPhysicalDeviceSurfaceCapabilitiesKHR)
VKFN(vkGetPhysicalDeviceSurfaceFormatsKHR) VKFN(vkGetPhysicalDeviceSurfacePresentModesKHR) VKFN(vkGetDeviceProcAddr)
VKFN(vkCreateDevice) VKFN(vkDestroyDevice) VKFN(vkGetDeviceQueue) VKFN(vkDeviceWaitIdle)
VKFN(vkCreateSwapchainKHR) VKFN(vkDestroySwapchainKHR) VKFN(vkGetSwapchainImagesKHR)
VKFN(vkAcquireNextImageKHR) VKFN(vkQueuePresentKHR) VKFN(vkQueueSubmit)
VKFN(vkCreateCommandPool) VKFN(vkDestroyCommandPool) VKFN(vkAllocateCommandBuffers)
VKFN(vkBeginCommandBuffer) VKFN(vkEndCommandBuffer) VKFN(vkResetCommandBuffer)
VKFN(vkCreateFence) VKFN(vkDestroyFence) VKFN(vkWaitForFences) VKFN(vkResetFences)
VKFN(vkCreateSemaphore) VKFN(vkDestroySemaphore)
VKFN(vkCreateBuffer) VKFN(vkDestroyBuffer) VKFN(vkGetBufferMemoryRequirements)
VKFN(vkCreateImage) VKFN(vkDestroyImage) VKFN(vkGetImageMemoryRequirements)
VKFN(vkAllocateMemory) VKFN(vkFreeMemory) VKFN(vkBindBufferMemory) VKFN(vkBindImageMemory)
VKFN(vkMapMemory)
VKFN(vkCmdPipelineBarrier) VKFN(vkCmdCopyBufferToImage) VKFN(vkCmdBlitImage)
VKFN(vkCmdClearColorImage)
VKFN(vkEnumerateDeviceExtensionProperties) VKFN(vkGetPhysicalDeviceFeatures2) VKFN(vkWaitForPresentKHR)
VKFN(vkCreatePipelineCache) VKFN(vkDestroyPipelineCache) VKFN(vkGetPipelineCacheData)

static VkInstance g_inst;
static VkPhysicalDevice g_phys;
static VkDevice g_dev;
static VkQueue g_queue;
static uint32_t g_family;
static float g_max_aniso = 1.0f;                /* the most anisotropic taps of its samplers, 1 without them */
static VkSurfaceKHR g_surface;
static VkSwapchainKHR g_swap;
static VkFormat g_swap_format;
static VkExtent2D g_extent;
static uint32_t g_nimages;
static VkImage g_images[8];
static VkCommandPool g_pool;
static VkCommandBuffer g_cmd;
static VkFence g_fence;
static VkSemaphore g_acquired, g_done[8];         /* (one per image of the window: the screen may still be waiting for another's) */
static int g_present_wait;                       /* VK_KHR_present_wait is there */
static int g_queue_depth;                        /* vkp_set_queue's */
static uint64_t g_present_id, g_first_id = 1;    /* the last present's id; the swapchain's first */

/* the picture: a staging buffer and the image it is copied into */
static VkBuffer g_stage;
static VkDeviceMemory g_stage_mem;
static unsigned *g_stage_ptr;
static VkImage g_pic;
static VkDeviceMemory g_pic_mem;
static int g_pic_w, g_pic_h;
static unsigned g_pic_made, g_swap_made;      /* how many times: whoever keeps views of them looks */

/* The pipelines compiled in earlier runs (vkp_set_pipeline_cache_file): every pipeline is made
   through it */
static VkPipelineCache g_pcache;
static char g_pcache_file[MAX_PATH];
static size_t g_pcache_saved;                    /* bytes of the file as last read or written */

/* which of the two the game's last frame was (the menus go over it, vk_ui.inc) */
enum { VKP_LAST_NONE, VKP_LAST_PICTURE, VKP_LAST_TL, VKP_LAST_TAKEN };
static int g_last_frame;

static int load_global(void)
{
    g_lib = LoadLibraryA("vulkan-1.dll");
    if (!g_lib) { LOG("vk: no vulkan-1.dll (is the graphics driver installed?)"); return 0; }
    vkGetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)GetProcAddress(g_lib, "vkGetInstanceProcAddr");
    vkCreateInstance = (PFN_vkCreateInstance)vkGetInstanceProcAddr(NULL, "vkCreateInstance");
    return vkCreateInstance != NULL;
}

#define IFN(name) name = (PFN_##name)vkGetInstanceProcAddr(g_inst, #name)
#define DFN(name) name = (PFN_##name)vkGetDeviceProcAddr(g_dev, #name)

static uint32_t memory_type(uint32_t bits, VkMemoryPropertyFlags want)
{
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(g_phys, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    return 0;
}

/* The pipeline cache, from its file when that was written for this very GPU and driver (header
   version one: size, version, vendor, device, the cache's UUID; anything else, a file from
   another card or an older driver, is left out), as Sega Rally 2 Native's and NicoEngine's */
static void pcache_load(const VkPhysicalDeviceProperties *props)
{
    unsigned char *data = NULL;
    long size = 0;
    FILE *f = g_pcache_file[0] ? fopen(g_pcache_file, "rb") : NULL;
    if (f) {
        fseek(f, 0, SEEK_END);
        size = ftell(f);
        fseek(f, 0, SEEK_SET);
        data = size > 0 ? (unsigned char *)malloc((size_t)size) : NULL;
        if (data && fread(data, 1, (size_t)size, f) != (size_t)size) free(data), data = NULL;
        fclose(f);
    }
    if (data) {
        uint32_t head[4];
        memcpy(head, data, size >= 16 ? 16 : 0);
        if (size < 16 + VK_UUID_SIZE || head[0] < 16 + VK_UUID_SIZE || head[0] > (uint32_t)size ||
            head[1] != VK_PIPELINE_CACHE_HEADER_VERSION_ONE || head[2] != props->vendorID ||
            head[3] != props->deviceID || memcmp(data + 16, props->pipelineCacheUUID, VK_UUID_SIZE)) {
            LOG("vk: %s is from another GPU or driver: the pipelines are compiled again", g_pcache_file);
            free(data), data = NULL;
        }
    }
    VkPipelineCacheCreateInfo cci = { VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO };
    cci.initialDataSize = data ? (size_t)size : 0;
    cci.pInitialData = data;
    if (vkCreatePipelineCache(g_dev, &cci, NULL, &g_pcache) != VK_SUCCESS) {
        cci.initialDataSize = 0;   /* the driver refused the file: an empty cache */
        cci.pInitialData = NULL;
        if (vkCreatePipelineCache(g_dev, &cci, NULL, &g_pcache) != VK_SUCCESS) g_pcache = VK_NULL_HANDLE;
    } else {
        g_pcache_saved = cci.initialDataSize;
    }
    free(data);
}

void vkp_set_pipeline_cache_file(const char *path)
{
    snprintf(g_pcache_file, sizeof g_pcache_file, "%s", path ? path : "");
}

void vkp_save_pipeline_cache(void)
{
    size_t size = 0;
    if (!g_pcache || !g_pcache_file[0]) return;
    if (vkGetPipelineCacheData(g_dev, g_pcache, &size, NULL) != VK_SUCCESS || !size || size == g_pcache_saved) return;
    void *data = malloc(size);
    if (!data) return;
    if (vkGetPipelineCacheData(g_dev, g_pcache, &size, data) == VK_SUCCESS) {
        /* written aside and then moved over: a run cut short leaves the old file whole */
        char tmp[MAX_PATH + 8];
        snprintf(tmp, sizeof tmp, "%s.tmp", g_pcache_file);
        FILE *f = fopen(tmp, "wb");
        int ok = f && fwrite(data, 1, size, f) == size;
        if (f) ok = fclose(f) == 0 && ok;
        if (ok && MoveFileExA(tmp, g_pcache_file, MOVEFILE_REPLACE_EXISTING)) g_pcache_saved = size;
        else DeleteFileA(tmp);
    }
    free(data);
}

static int create_instance_and_device(void)
{
    const char *iext[] = { VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME };
    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO };
    app.pApplicationName = "Speed Busters Native";
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo ici = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
    ici.pApplicationInfo = &app;
    ici.enabledExtensionCount = 2;
    ici.ppEnabledExtensionNames = iext;
    if (vkCreateInstance(&ici, NULL, &g_inst) != VK_SUCCESS) { LOG("vk: vkCreateInstance failed"); return 0; }
    IFN(vkDestroyInstance); IFN(vkEnumeratePhysicalDevices); IFN(vkGetPhysicalDeviceProperties);
    IFN(vkGetPhysicalDeviceFeatures); IFN(vkEnumerateDeviceExtensionProperties); IFN(vkGetPhysicalDeviceFeatures2);
    IFN(vkGetPhysicalDeviceQueueFamilyProperties); IFN(vkGetPhysicalDeviceMemoryProperties);
    IFN(vkCreateWin32SurfaceKHR); IFN(vkDestroySurfaceKHR); IFN(vkGetPhysicalDeviceSurfaceSupportKHR);
    IFN(vkGetPhysicalDeviceSurfaceCapabilitiesKHR); IFN(vkGetPhysicalDeviceSurfaceFormatsKHR); IFN(vkGetPhysicalDeviceSurfacePresentModesKHR);
    IFN(vkGetDeviceProcAddr); IFN(vkCreateDevice);

    VkWin32SurfaceCreateInfoKHR sci = { VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR };
    sci.hinstance = GetModuleHandleA(NULL);
    sci.hwnd = g_hwnd;
    if (vkCreateWin32SurfaceKHR(g_inst, &sci, NULL, &g_surface) != VK_SUCCESS) { LOG("vk: no surface"); return 0; }

    VkPhysicalDevice devs[8];
    uint32_t n = 8;
    vkEnumeratePhysicalDevices(g_inst, &n, devs);
    /* a discrete GPU first, then whatever can present to the window */
    for (int pass = 0; pass < 2 && !g_phys; ++pass)
        for (uint32_t d = 0; d < n && !g_phys; ++d) {
            VkPhysicalDeviceProperties p;
            vkGetPhysicalDeviceProperties(devs[d], &p);
            if (pass == 0 && p.deviceType != VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) continue;
            VkQueueFamilyProperties q[16];
            uint32_t nq = 16;
            vkGetPhysicalDeviceQueueFamilyProperties(devs[d], &nq, q);
            for (uint32_t f = 0; f < nq; ++f) {
                VkBool32 present = VK_FALSE;
                vkGetPhysicalDeviceSurfaceSupportKHR(devs[d], f, g_surface, &present);
                if ((q[f].queueFlags & VK_QUEUE_GRAPHICS_BIT) && present) {
                    g_phys = devs[d];
                    g_family = f;
                    LOG("vk: %s, queue family %u", p.deviceName, f);
                    break;
                }
            }
        }
    if (!g_phys) { LOG("vk: no device can present to the window"); return 0; }

    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
    qci.queueFamilyIndex = g_family;
    qci.queueCount = 1;
    qci.pQueuePriorities = &prio;
    const char *dext[3] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
    uint32_t ndext = 1;
    /* VK_KHR_present_id and _wait, where the driver has them: how many pictures may wait for the
       screen (vkp_set_queue), as Sega Rally 2 Native's */
    VkPhysicalDevicePresentIdFeaturesKHR fid = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_FEATURES_KHR };
    VkPhysicalDevicePresentWaitFeaturesKHR fwait = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_WAIT_FEATURES_KHR };
    {
        VkExtensionProperties ext[512];
        uint32_t ne = 512;
        int has_id = 0, has_wait = 0;
        if (vkEnumerateDeviceExtensionProperties(g_phys, NULL, &ne, ext) >= 0)
            for (uint32_t i = 0; i < ne; ++i) {
                has_id |= !strcmp(ext[i].extensionName, VK_KHR_PRESENT_ID_EXTENSION_NAME);
                has_wait |= !strcmp(ext[i].extensionName, VK_KHR_PRESENT_WAIT_EXTENSION_NAME);
            }
        if (has_id && has_wait && vkGetPhysicalDeviceFeatures2) {
            VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
            fid.pNext = &fwait;
            f2.pNext = &fid;
            vkGetPhysicalDeviceFeatures2(g_phys, &f2);
            g_present_wait = fid.presentId && fwait.presentWait;
        }
        if (g_present_wait) {
            dext[ndext++] = VK_KHR_PRESENT_ID_EXTENSION_NAME;
            dext[ndext++] = VK_KHR_PRESENT_WAIT_EXTENSION_NAME;
            fid.presentId = VK_TRUE, fwait.presentWait = VK_TRUE;
            fid.pNext = &fwait, fwait.pNext = NULL;
        }
        LOG("vk: present wait %s", g_present_wait ? "yes" : "no");
    }
    VkPhysicalDeviceFeatures has, want = { 0 };
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceFeatures(g_phys, &has);
    vkGetPhysicalDeviceProperties(g_phys, &props);
    want.samplerAnisotropy = has.samplerAnisotropy;
    if (has.samplerAnisotropy) g_max_aniso = props.limits.maxSamplerAnisotropy;
    VkDeviceCreateInfo dci = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    dci.enabledExtensionCount = ndext;
    dci.ppEnabledExtensionNames = dext;
    if (g_present_wait) dci.pNext = &fid;
    dci.pEnabledFeatures = &want;
    if (vkCreateDevice(g_phys, &dci, NULL, &g_dev) != VK_SUCCESS) { LOG("vk: vkCreateDevice failed"); return 0; }
    DFN(vkDestroyDevice); DFN(vkGetDeviceQueue); DFN(vkDeviceWaitIdle);
    DFN(vkCreateSwapchainKHR); DFN(vkDestroySwapchainKHR); DFN(vkGetSwapchainImagesKHR);
    DFN(vkAcquireNextImageKHR); DFN(vkQueuePresentKHR); DFN(vkQueueSubmit);
    DFN(vkCreateCommandPool); DFN(vkDestroyCommandPool); DFN(vkAllocateCommandBuffers);
    DFN(vkBeginCommandBuffer); DFN(vkEndCommandBuffer); DFN(vkResetCommandBuffer);
    DFN(vkCreateFence); DFN(vkDestroyFence); DFN(vkWaitForFences); DFN(vkResetFences);
    DFN(vkCreateSemaphore); DFN(vkDestroySemaphore);
    DFN(vkCreateBuffer); DFN(vkDestroyBuffer); DFN(vkGetBufferMemoryRequirements);
    DFN(vkCreateImage); DFN(vkDestroyImage); DFN(vkGetImageMemoryRequirements);
    DFN(vkAllocateMemory); DFN(vkFreeMemory); DFN(vkBindBufferMemory); DFN(vkBindImageMemory);
    DFN(vkMapMemory);
    DFN(vkCmdPipelineBarrier); DFN(vkCmdCopyBufferToImage); DFN(vkCmdBlitImage); DFN(vkCmdClearColorImage);
    if (g_present_wait) DFN(vkWaitForPresentKHR);
    if (!vkWaitForPresentKHR) g_present_wait = 0;
    DFN(vkCreatePipelineCache); DFN(vkDestroyPipelineCache); DFN(vkGetPipelineCacheData);
    vkGetDeviceQueue(g_dev, g_family, 0, &g_queue);
    pcache_load(&props);

    VkCommandPoolCreateInfo pci = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pci.queueFamilyIndex = g_family;
    vkCreateCommandPool(g_dev, &pci, NULL, &g_pool);
    VkCommandBufferAllocateInfo cai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    cai.commandPool = g_pool;
    cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cai.commandBufferCount = 1;
    vkAllocateCommandBuffers(g_dev, &cai, &g_cmd);
    VkFenceCreateInfo fci = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    vkCreateFence(g_dev, &fci, NULL, &g_fence);
    VkSemaphoreCreateInfo smi = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
    vkCreateSemaphore(g_dev, &smi, NULL, &g_acquired);
    for (int i = 0; i < 8; ++i) vkCreateSemaphore(g_dev, &smi, NULL, &g_done[i]);
    return 1;
}

static double g_refresh = 1.0 / 60;              /* vkp_set_queue's: a refresh, seconds */
void vkp_set_queue(int depth, double refresh)
{
    g_queue_depth = depth < 0 ? 0 : depth;
    if (refresh > 0) g_refresh = refresh;
}

static double now_seconds(void)
{
    static LARGE_INTEGER f;
    LARGE_INTEGER t;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart / (double)f.QuadPart;
}

/* vkQueuePresentKHR, then (VK_KHR_present_wait) until no more than vkp_set_queue's pictures wait
   for the screen: the picture goes out that many refreshes after it is drawn instead of after
   the whole swapchain (Sega Rally 2 Native's). With 1 the game's next frame starts as this one
   reaches the screen: the least latency VSYNC can have. When refreshes are missed twice within
   2 s (the game or the GPU slower than usual for a while), one more for 10 s, as Sega Rally 2
   Native's (on the test PC, windowed at 60 Hz, 1 missed one refresh in 30 and 2 none). A picture that does
   not get there in a tenth of a second (a window dragged) is not waited for any longer */
static double g_waited;                          /* vkp_take_waited's */
double vkp_take_waited(void) { double w = g_waited; g_waited = 0; return w; }

static VkResult queue_present(VkPresentInfoKHR *pi)
{
    static double went_out, last_miss = -100, extra_until;
    VkPresentIdKHR pid = { VK_STRUCTURE_TYPE_PRESENT_ID_KHR };
    uint64_t id = 0;
    if (g_present_wait) {
        id = ++g_present_id;
        pid.swapchainCount = 1;
        pid.pPresentIds = &id;
        pid.pNext = pi->pNext;
        pi->pNext = &pid;
    }
    VkResult r = vkQueuePresentKHR(g_queue, pi);
    double now = now_seconds();
    int depth = g_queue_depth + (g_queue_depth > 0 && now < extra_until);
    if (g_present_wait && depth > 0 && r == VK_SUCCESS && id + 1 >= g_first_id + (uint64_t)depth &&
        vkWaitForPresentKHR(g_dev, g_swap, id + 1 - (uint64_t)depth, 100000000ull) == VK_SUCCESS) {
        double before = now;
        now = now_seconds();
        g_waited += now - before;
        double gap = now - went_out;
        if (gap > 1.5 * g_refresh && gap < 0.25) {          /* (longer: the game was not drawing) */
            if (now - last_miss < 2 && now >= extra_until) LOG("vk: refreshes missed: %d pictures waiting for a while", depth + 1);
            if (now - last_miss < 2) extra_until = now + 10;
            last_miss = now;
        }
        went_out = now;
    }
    return r;
}

static int g_vsync_wanted = 1, g_vsync_made = 1;     /* vkp_set_vsync's, and the swapchain's */
void vkp_set_vsync(int mode) { g_vsync_wanted = mode < 0 ? 0 : mode > 2 ? 2 : mode; }

/* (Re)creates the swapchain at the window's current size. 0 while minimised. */
static int create_swapchain(void)
{
    VkSurfaceCapabilitiesKHR caps;
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(g_phys, g_surface, &caps);
    if (caps.currentExtent.width == 0 || caps.currentExtent.height == 0) return 0;
    VkSurfaceFormatKHR formats[32];
    uint32_t nf = 32;
    vkGetPhysicalDeviceSurfaceFormatsKHR(g_phys, g_surface, &nf, formats);
    VkSurfaceFormatKHR fmt = formats[0];
    for (uint32_t i = 0; i < nf; ++i)
        if (formats[i].format == VK_FORMAT_B8G8R8A8_UNORM) fmt = formats[i];
    VkSwapchainKHR old = g_swap;
    VkSwapchainCreateInfoKHR ci = { VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR };
    ci.surface = g_surface;
    ci.minImageCount = caps.minImageCount + 1 <= (caps.maxImageCount ? caps.maxImageCount : 8)
                       ? caps.minImageCount + 1 : caps.minImageCount;
    ci.imageFormat = fmt.format;
    ci.imageColorSpace = fmt.colorSpace;
    ci.imageExtent = caps.currentExtent;
    ci.imageArrayLayers = 1;
    ci.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                   VK_IMAGE_USAGE_TRANSFER_SRC_BIT;          /* F9 reads it back */
    ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ci.preTransform = caps.currentTransform;
    ci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    /* VSYNC (vkp_set_vsync), as Sega Rally 2 Native's: ON FIFO, ADAPTIVE FIFO_RELAXED, OFF
       MAILBOX, else IMMEDIATE (drivers always offer that on Windows), FIFO when the one wanted
       is not there. SPB_VK_NOVSYNC=1: OFF whatever it is, to test what a 120 Hz screen does to
       the game on a 60 Hz one (the recompiled build pushed every car aside on a 120 Hz PC, at 120
       frames a second, 2026-11-30) */
    VkPresentModeKHR modes[16];
    uint32_t nm = 16;
    vkGetPhysicalDeviceSurfacePresentModesKHR(g_phys, g_surface, &nm, modes);
    int vsync = GetEnvironmentVariableA("SPB_VK_NOVSYNC", NULL, 0) > 0 ? 0 : g_vsync_wanted;
    VkPresentModeKHR want[2] = { VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_FIFO_KHR };
    if (vsync == 2) want[0] = VK_PRESENT_MODE_FIFO_RELAXED_KHR;
    if (vsync == 0) want[0] = VK_PRESENT_MODE_MAILBOX_KHR, want[1] = VK_PRESENT_MODE_IMMEDIATE_KHR;
    ci.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    for (int k = 1; k >= 0; --k)
        for (uint32_t i = 0; i < nm; ++i)
            if (modes[i] == want[k]) ci.presentMode = want[k];
    g_vsync_made = g_vsync_wanted;
    g_first_id = g_present_id + 1;      /* (the ids before are the old swapchain's) */
    ci.clipped = VK_TRUE;
    ci.oldSwapchain = old;
    if (vkCreateSwapchainKHR(g_dev, &ci, NULL, &g_swap) != VK_SUCCESS) { LOG("vk: swapchain failed"); g_swap = 0; return 0; }
    if (old) vkDestroySwapchainKHR(g_dev, old, NULL);
    g_swap_format = fmt.format;
    g_extent = caps.currentExtent;
    ++g_swap_made;
    g_nimages = 8;
    vkGetSwapchainImagesKHR(g_dev, g_swap, &g_nimages, g_images);
    LOG("vk: swapchain %ux%u, %u images, format %d", g_extent.width, g_extent.height, g_nimages, (int)fmt.format);
    return 1;
}

static void destroy_picture(void)
{
    if (g_stage) vkDestroyBuffer(g_dev, g_stage, NULL);
    if (g_stage_mem) vkFreeMemory(g_dev, g_stage_mem, NULL);
    if (g_pic) vkDestroyImage(g_dev, g_pic, NULL);
    if (g_pic_mem) vkFreeMemory(g_dev, g_pic_mem, NULL);
    g_stage = 0; g_stage_mem = 0; g_pic = 0; g_pic_mem = 0; g_stage_ptr = NULL;
}

static int create_picture(int w, int h)
{
    destroy_picture();
    VkBufferCreateInfo bci = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    bci.size = (VkDeviceSize)w * h * 4;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    vkCreateBuffer(g_dev, &bci, NULL, &g_stage);
    VkMemoryRequirements mr;
    vkGetBufferMemoryRequirements(g_dev, g_stage, &mr);
    VkMemoryAllocateInfo mai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    mai.allocationSize = mr.size;
    mai.memoryTypeIndex = memory_type(mr.memoryTypeBits,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    vkAllocateMemory(g_dev, &mai, NULL, &g_stage_mem);
    vkBindBufferMemory(g_dev, g_stage, g_stage_mem, 0);
    vkMapMemory(g_dev, g_stage_mem, 0, VK_WHOLE_SIZE, 0, (void **)&g_stage_ptr);

    VkImageCreateInfo ici = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = VK_FORMAT_B8G8R8A8_UNORM;          /* 0x00RRGGBB in memory */
    ici.extent.width = w;
    ici.extent.height = h;
    ici.extent.depth = 1;
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    vkCreateImage(g_dev, &ici, NULL, &g_pic);
    ++g_pic_made;
    vkGetImageMemoryRequirements(g_dev, g_pic, &mr);
    mai.allocationSize = mr.size;
    mai.memoryTypeIndex = memory_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    vkAllocateMemory(g_dev, &mai, NULL, &g_pic_mem);
    vkBindImageMemory(g_dev, g_pic, g_pic_mem, 0);
    g_pic_w = w;
    g_pic_h = h;
    LOG("vk: picture %dx%d", w, h);
    return g_stage_ptr != NULL;
}

int vkp_init(HWND hwnd, VkpLogFn log)
{
    LOG = log;
    g_hwnd = hwnd;
    g_ok = load_global() && create_instance_and_device() && create_swapchain();
    LOG("vk: %s", g_ok ? "ready" : "NOT ready");
    return g_ok;
}

static void barrier(VkImage img, VkImageLayout from, VkImageLayout to,
                    VkAccessFlags src_access, VkAccessFlags dst_access)
{
    VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
    b.oldLayout = from;
    b.newLayout = to;
    b.srcAccessMask = src_access;
    b.dstAccessMask = dst_access;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img;
    b.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    b.subresourceRange.levelCount = 1;
    b.subresourceRange.layerCount = 1;
    vkCmdPipelineBarrier(g_cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         0, 0, NULL, 0, NULL, 1, &b);
}

/* An achievement's notice over the frame (vk_ui.inc): 1 when it was drawn, and the image is ready to be shown */
#ifdef SPB_VK_UI
static int u_over(uint32_t idx);
#else
static int u_over(uint32_t idx) { (void)idx; return 0; }
#endif

void vkp_present(const unsigned *pixels, int w, int h, int pitch)
{
    if (!g_ok || w <= 0 || h <= 0) return;
    if (!g_swap && !create_swapchain()) return;           /* minimised */
    double t0 = now_seconds();
    vkWaitForFences(g_dev, 1, &g_fence, VK_TRUE, UINT64_MAX);
    g_waited += now_seconds() - t0;
    if (w != g_pic_w || h != g_pic_h)
        if (!create_picture(w, h)) return;

    /* the window may have changed size since the last frame */
    VkSurfaceCapabilitiesKHR caps;
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(g_phys, g_surface, &caps);
    if (caps.currentExtent.width != g_extent.width || caps.currentExtent.height != g_extent.height ||
        g_vsync_made != g_vsync_wanted) {
        vkDeviceWaitIdle(g_dev);
        if (!create_swapchain()) return;
    }
    uint32_t idx;
    double ta = now_seconds();
    VkResult r = vkAcquireNextImageKHR(g_dev, g_swap, UINT64_MAX, g_acquired, VK_NULL_HANDLE, &idx);
    g_waited += now_seconds() - ta;
    if (r == VK_ERROR_OUT_OF_DATE_KHR) { vkDeviceWaitIdle(g_dev); create_swapchain(); return; }
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) return;
    vkResetFences(g_dev, 1, &g_fence);

    g_last_frame = VKP_LAST_PICTURE;
    for (int y = 0; y < h; ++y)
        memcpy(g_stage_ptr + (size_t)y * w, pixels + (size_t)y * pitch, (size_t)w * 4);

    vkResetCommandBuffer(g_cmd, 0);
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(g_cmd, &bi);

    barrier(g_pic, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
    VkBufferImageCopy copy = { 0 };
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy.imageSubresource.layerCount = 1;
    copy.imageExtent.width = w;
    copy.imageExtent.height = h;
    copy.imageExtent.depth = 1;
    vkCmdCopyBufferToImage(g_cmd, g_stage, g_pic, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    barrier(g_pic, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);

    VkImage dst = g_images[idx];
    barrier(dst, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
    VkClearColorValue black = { { 0.0f, 0.0f, 0.0f, 1.0f } };
    VkImageSubresourceRange range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    vkCmdClearColorImage(g_cmd, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &range);

    barrier(dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);

    /* fit, keeping the picture's aspect */
    int W = (int)g_extent.width, H = (int)g_extent.height;
    int dw = W, dh = (int)((long long)W * h / w);
    if (dh > H) { dh = H; dw = (int)((long long)H * w / h); }
    int dx = (W - dw) / 2, dy = (H - dh) / 2;
    VkImageBlit blit = { 0 };
    blit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    blit.srcSubresource.layerCount = 1;
    blit.srcOffsets[1].x = w; blit.srcOffsets[1].y = h; blit.srcOffsets[1].z = 1;
    blit.dstSubresource = blit.srcSubresource;
    blit.dstOffsets[0].x = dx; blit.dstOffsets[0].y = dy;
    blit.dstOffsets[1].x = dx + dw; blit.dstOffsets[1].y = dy + dh; blit.dstOffsets[1].z = 1;
    vkCmdBlitImage(g_cmd, g_pic, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
    if (!u_over(idx))
        barrier(dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                VK_ACCESS_TRANSFER_WRITE_BIT, 0);
    vkEndCommandBuffer(g_cmd);

    VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    si.waitSemaphoreCount = 1;
    si.pWaitSemaphores = &g_acquired;
    si.pWaitDstStageMask = &wait_stage;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &g_cmd;
    si.signalSemaphoreCount = 1;
    si.pSignalSemaphores = &g_done[idx];
    vkQueueSubmit(g_queue, 1, &si, g_fence);
    VkPresentInfoKHR pi = { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
    pi.waitSemaphoreCount = 1;
    pi.pWaitSemaphores = &g_done[idx];
    pi.swapchainCount = 1;
    pi.pSwapchains = &g_swap;
    pi.pImageIndices = &idx;
    r = queue_present(&pi);
    if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR) { vkDeviceWaitIdle(g_dev); create_swapchain(); }
}

void vkp_shutdown(void)
{
    if (!g_dev) return;
    vkDeviceWaitIdle(g_dev);
    destroy_picture();
    vkDestroySemaphore(g_dev, g_acquired, NULL);
    for (int i = 0; i < 8; ++i) vkDestroySemaphore(g_dev, g_done[i], NULL);
    vkDestroyFence(g_dev, g_fence, NULL);
    vkDestroyCommandPool(g_dev, g_pool, NULL);
    if (g_swap) vkDestroySwapchainKHR(g_dev, g_swap, NULL);
    vkp_save_pipeline_cache();
    if (g_pcache) vkDestroyPipelineCache(g_dev, g_pcache, NULL);
    vkDestroyDevice(g_dev, NULL);
    vkDestroySurfaceKHR(g_inst, g_surface, NULL);
    vkDestroyInstance(g_inst, NULL);
    g_dev = NULL;
    g_ok = 0;
}

#include "vk_tl.inc"
#ifdef SPB_VK_UI
#include "vk_ui.inc"
#endif

int vkp_prepare(VkpProgressFn progress)
{
#ifdef SPB_VK_UI
    if (!g_ok || !u_init()) return 0;
#else
    if (!g_ok || !t_init()) return 0;
#endif
    t_read_known();
    const int fxaa = (t_fxaa_wanted && t_samples == VK_SAMPLE_COUNT_1_BIT) || t_hdr_wanted || t_bloom_wanted > 0 || t_ao_wanted,
              of = t_nknown + fxaa;
    const int known = t_nknown;      /* (t_known does not grow while they are made: all are in it) */
    for (int i = 0; i < known; ++i) {
        t_pipeline(t_known[i]);
        if (progress) progress(i + 1, of);
    }
    if (fxaa) {
        t_compose_pipeline();
        if (progress) progress(of, of);
    }
    vkp_save_pipeline_cache();
    return 1;
}
