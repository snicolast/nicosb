/* vk_ui.inc: our menus over the game (vkp_present_ui), included by vk_present.c
 * only with SPB_VK_UI (the 64-bit program; the oracle has no menus). It is Sega
 * Rally 2 Native's ui_overlay.cpp with a render pass of its own: a picture of
 * the whole window with premultiplied alpha, drawn on the CPU (ui/frontend.cpp),
 * over the last frame of the game, the same blurred, or the menu's own backdrop
 * moving (shaders/backdrop.frag). And the notice of a new achievement over the
 * game's frames (vkp_ui_notice). */
#include "ui_frag.h"            /* spv_ui_frag, spv_backdrop_frag: built from shaders/ (compose_vert.h: vk_tl.inc) */
#include "backdrop_frag.h"

TLFN(vkCmdDraw)

typedef struct { float t, screen_aspect, pic_aspect, anchor_x, height, blurred, dust; } UPush;   /* backdrop.frag's */

/* an image the CPU fills, and its set */
typedef struct {
    VkImage img; VkDeviceMemory mem; VkImageView view; VkDescriptorSet set;
    int w, h;
    VkBuffer stage; VkDeviceMemory stage_mem; void *stage_ptr; VkDeviceSize stage_size;
    int dirty;                  /* new pixels in the staging buffer */
    float anchor_x;
} ULayer;
static ULayer u_ui, u_back[VKP_BACKDROPS], u_notice;
static int u_notice_on;                 /* vkp_ui_notice has a picture */
#define U_SETS (3 + VKP_BACKDROPS)

/* the last frame of the game (without its black bars), taken when the menu comes up */
static VkImage u_ground;
static VkDeviceMemory u_ground_mem;
static int u_ground_w, u_ground_h;

/* ... and the same blurred: halved U_LEVELS times, smoothed when drawn */
#define U_LEVELS 5
static VkImage u_frost;
static VkDeviceMemory u_frost_mem;
static VkImageView u_frost_view;        /* its smallest level */
static VkDescriptorSet u_frost_set;
static VkExtent2D u_frost_extent;
static int u_frost_ok;

static int u_ready;
static VkSampler u_sampler;
static VkDescriptorSetLayout u_dsl;
static VkDescriptorPool u_pool;
static VkPipelineLayout u_layout;
static VkPipeline u_pipe, u_back_pipe;

/* the window's images, drawn on */
static VkRenderPass u_pass;
static VkImageView u_views[8];
static VkFramebuffer u_fbs[8];
static unsigned u_window_of;            /* the g_swap_made they are of */

static int u_make_pass(void)
{
    VkAttachmentDescription att = { 0 };
    att.format = g_swap_format;
    att.samples = VK_SAMPLE_COUNT_1_BIT;
    att.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;             /* cleared, and the game's frame blitted, first */
    att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att.initialLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    att.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    VkAttachmentReference cref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sub = { 0 };
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &cref;
    VkSubpassDependency dep = { 0 };
    dep.srcSubpass = VK_SUBPASS_EXTERNAL;
    dep.srcStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    VkRenderPassCreateInfo rpi = { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
    rpi.attachmentCount = 1;
    rpi.pAttachments = &att;
    rpi.subpassCount = 1;
    rpi.pSubpasses = &sub;
    rpi.dependencyCount = 1;
    rpi.pDependencies = &dep;
    return t_vkCreateRenderPass(g_dev, &rpi, NULL, &u_pass) == VK_SUCCESS;
}

static void u_window(void)
{
    if (u_window_of == g_swap_made) return;
    vkDeviceWaitIdle(g_dev);
    for (uint32_t i = 0; i < 8; ++i) {
        if (u_fbs[i]) t_vkDestroyFramebuffer(g_dev, u_fbs[i], NULL);
        if (u_views[i]) t_vkDestroyImageView(g_dev, u_views[i], NULL);
        u_fbs[i] = VK_NULL_HANDLE;
        u_views[i] = VK_NULL_HANDLE;
    }
    for (uint32_t i = 0; i < g_nimages; ++i) {
        VkImageViewCreateInfo vci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vci.format = g_swap_format;
        vci.image = g_images[i];
        vci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        vci.subresourceRange.levelCount = 1; vci.subresourceRange.layerCount = 1;
        t_vkCreateImageView(g_dev, &vci, NULL, &u_views[i]);
        VkFramebufferCreateInfo fci = { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
        fci.renderPass = u_pass;
        fci.attachmentCount = 1; fci.pAttachments = &u_views[i];
        fci.width = g_extent.width; fci.height = g_extent.height; fci.layers = 1;
        t_vkCreateFramebuffer(g_dev, &fci, NULL, &u_fbs[i]);
    }
    u_window_of = g_swap_made;
}

/* A view of one level of an image, in a set */
static VkImageView u_show(VkImage img, VkFormat format, uint32_t level, VkDescriptorSet set)
{
    VkImageViewCreateInfo vci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.format = format;
    vci.image = img;
    vci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    vci.subresourceRange.baseMipLevel = level;
    vci.subresourceRange.levelCount = 1; vci.subresourceRange.layerCount = 1;
    VkImageView view = VK_NULL_HANDLE;
    t_vkCreateImageView(g_dev, &vci, NULL, &view);
    VkDescriptorImageInfo dii = { u_sampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet wr = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
    wr.dstSet = set;
    wr.descriptorCount = 1;
    wr.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    wr.pImageInfo = &dii;
    t_vkUpdateDescriptorSets(g_dev, 1, &wr, 0, NULL);
    return view;
}

/* A triangle over the whole window with this shader: over what is there, or covering it */
static VkPipeline u_pipeline(const uint32_t *code, size_t bytes, int blend)
{
    VkShaderModule vs, fs;
    VkShaderModuleCreateInfo smi = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    smi.codeSize = sizeof spv_compose_vert;
    smi.pCode = spv_compose_vert;
    t_vkCreateShaderModule(g_dev, &smi, NULL, &vs);
    smi.codeSize = bytes;
    smi.pCode = code;
    t_vkCreateShaderModule(g_dev, &smi, NULL, &fs);
    VkPipelineShaderStageCreateInfo st[2] = { { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO },
                                              { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO } };
    st[0].stage = VK_SHADER_STAGE_VERTEX_BIT; st[0].module = vs; st[0].pName = "main";
    st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT; st[1].module = fs; st[1].pName = "main";
    VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
    vp.viewportCount = 1; vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState cb = { 0 };
    cb.colorWriteMask = 0xf;
    cb.blendEnable = blend ? VK_TRUE : VK_FALSE;                        /* premultiplied alpha */
    cb.srcColorBlendFactor = cb.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    cb.dstColorBlendFactor = cb.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    VkPipelineColorBlendStateCreateInfo cbs = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
    cbs.attachmentCount = 1; cbs.pAttachments = &cb;
    VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dsi = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
    dsi.dynamicStateCount = 2; dsi.pDynamicStates = dyn;
    VkGraphicsPipelineCreateInfo gp = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
    gp.stageCount = 2; gp.pStages = st;
    gp.pVertexInputState = &vi; gp.pInputAssemblyState = &ia; gp.pViewportState = &vp;
    gp.pRasterizationState = &rs; gp.pMultisampleState = &ms;
    gp.pColorBlendState = &cbs; gp.pDynamicState = &dsi;
    gp.layout = u_layout; gp.renderPass = u_pass;
    VkPipeline p = VK_NULL_HANDLE;
    if (t_vkCreateGraphicsPipelines(g_dev, g_pcache, 1, &gp, NULL, &p) != VK_SUCCESS) {
        LOG("vk ui: pipeline failed");
        p = VK_NULL_HANDLE;
    }
    return p;                   /* (the modules stay: two of them, once) */
}

static int u_init(void)
{
    if (u_ready) return u_ready > 0;
    if (!t_init()) return 0;
    u_ready = -1;
    TL(vkCmdDraw);
    if (!u_make_pass()) { LOG("vk ui: render pass failed"); return 0; }
    VkSamplerCreateInfo sci = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    t_vkCreateSampler(g_dev, &sci, NULL, &u_sampler);
    VkDescriptorSetLayoutBinding b = { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL };
    VkDescriptorSetLayoutCreateInfo dli = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    dli.bindingCount = 1;
    dli.pBindings = &b;
    t_vkCreateDescriptorSetLayout(g_dev, &dli, NULL, &u_dsl);
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, U_SETS };
    VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    dpi.maxSets = U_SETS;
    dpi.poolSizeCount = 1;
    dpi.pPoolSizes = &ps;
    t_vkCreateDescriptorPool(g_dev, &dpi, NULL, &u_pool);
    for (int i = 0; i < U_SETS; ++i) {
        VkDescriptorSetAllocateInfo dai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
        dai.descriptorPool = u_pool;
        dai.descriptorSetCount = 1;
        dai.pSetLayouts = &u_dsl;
        if (t_vkAllocateDescriptorSets(g_dev, &dai, i == 0 ? &u_ui.set : i == 1 ? &u_frost_set : i == 2 ? &u_notice.set :
                                       &u_back[i - 3].set) != VK_SUCCESS)
            return 0;
    }
    VkPushConstantRange pcr = { VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(UPush) };
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pli.setLayoutCount = 1;
    pli.pSetLayouts = &u_dsl;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &pcr;
    t_vkCreatePipelineLayout(g_dev, &pli, NULL, &u_layout);
    u_pipe = u_pipeline(spv_ui_frag, sizeof spv_ui_frag, 1);
    u_back_pipe = u_pipeline(spv_backdrop_frag, sizeof spv_backdrop_frag, 0);
    if (!u_pipe || !u_back_pipe) return 0;
    u_ready = 1;
    return 1;
}

/* New pixels for a layer: they go to its image with the next frame */
static void u_fill(ULayer *l, const unsigned *bgra, int w, int h)
{
    if (!g_ok || w <= 0 || h <= 0 || !u_init()) return;
    vkWaitForFences(g_dev, 1, &g_fence, VK_TRUE, UINT64_MAX);           /* the staging buffer is free */
    if (!t_buffer(&l->stage, &l->stage_mem, &l->stage_ptr, &l->stage_size, (VkDeviceSize)w * h * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT))
        return;
    if (!l->img || l->w != w || l->h != h) {
        vkDeviceWaitIdle(g_dev);
        if (l->view) t_vkDestroyImageView(g_dev, l->view, NULL);
        if (l->img) vkDestroyImage(g_dev, l->img, NULL);
        if (l->mem) vkFreeMemory(g_dev, l->mem, NULL);
        l->view = VK_NULL_HANDLE; l->img = VK_NULL_HANDLE; l->mem = VK_NULL_HANDLE;
        if (!t_image(&l->img, &l->mem, VK_FORMAT_B8G8R8A8_UNORM, w, h, 1, VK_SAMPLE_COUNT_1_BIT,
                     VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT))
            return;
        l->view = u_show(l->img, VK_FORMAT_B8G8R8A8_UNORM, 0, l->set);
        l->w = w; l->h = h;
    }
    memcpy(l->stage_ptr, bgra, (size_t)w * h * 4);
    l->dirty = 1;
}

void vkp_ui_image(const unsigned *bgra, int w, int h) { u_fill(&u_ui, bgra, w, h); }

void vkp_ui_notice(const unsigned *bgra, int w, int h)
{
    u_notice_on = bgra != NULL;
    if (bgra) u_fill(&u_notice, bgra, w, h);
}

void vkp_ui_backdrop(int slot, const unsigned *bgra, int w, int h, float anchor_x)
{
    if (slot < 0 || slot >= VKP_BACKDROPS) return;
    u_fill(&u_back[slot], bgra, w, h);
    u_back[slot].anchor_x = anchor_x;
}

static void u_upload(ULayer *l)
{
    if (!l->dirty) return;
    t_barrier(l->img, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkBufferImageCopy copy = { 0 };
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy.imageSubresource.layerCount = 1;
    copy.imageExtent.width = l->w; copy.imageExtent.height = l->h; copy.imageExtent.depth = 1;
    vkCmdCopyBufferToImage(g_cmd, l->stage, l->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    t_barrier(l->img, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    l->dirty = 0;
}

/* The game's last frame to an image of its own: t_shown when it was polygons, else the picture */
static void u_take_ground(void)
{
    const int tl = g_last_frame == VKP_LAST_TL;
    VkImage from = !tl ? g_pic : t_color_valid ? t_shown : VK_NULL_HANDLE;
    int w = tl ? t_w : g_pic_w, h = tl ? t_h : g_pic_h;
    g_last_frame = VKP_LAST_TAKEN;
    u_frost_ok = 0;
    if (!from) return;
    if (w <= 0 || h <= 0) return;
    vkDeviceWaitIdle(g_dev);
    if (w != u_ground_w || h != u_ground_h) {
        if (u_ground) { vkDestroyImage(g_dev, u_ground, NULL); vkFreeMemory(g_dev, u_ground_mem, NULL); }
        u_ground_w = u_ground_h = 0;
        if (!t_image(&u_ground, &u_ground_mem, g_swap_format, w, h, 1, VK_SAMPLE_COUNT_1_BIT,
                     VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT))
            return;
        u_ground_w = w; u_ground_h = h;
    }
    vkResetCommandBuffer(g_cmd, 0);
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(g_cmd, &bi);
    t_barrier(u_ground, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    t_blit(from, 0, 0, 0, w, h, u_ground, 0, 0, 0, w, h);
    t_barrier(u_ground, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    vkEndCommandBuffer(g_cmd);
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    si.commandBufferCount = 1;
    si.pCommandBuffers = &g_cmd;
    vkQueueSubmit(g_queue, 1, &si, VK_NULL_HANDLE);
    vkDeviceWaitIdle(g_dev);
}

/* What is in the window now (the game, before the menu), halved U_LEVELS times, so the
   figures of the race become smudges */
static void u_make_frost(VkImage target)
{
    int w = (int)g_extent.width, h = (int)g_extent.height;
    if (w < 64 || h < 64) return;
    if (!u_frost || u_frost_extent.width != g_extent.width || u_frost_extent.height != g_extent.height) {
        vkDeviceWaitIdle(g_dev);
        if (u_frost_view) t_vkDestroyImageView(g_dev, u_frost_view, NULL);
        if (u_frost) { vkDestroyImage(g_dev, u_frost, NULL); vkFreeMemory(g_dev, u_frost_mem, NULL); }
        u_frost_view = VK_NULL_HANDLE;
        if (!t_image(&u_frost, &u_frost_mem, g_swap_format, w / 2, h / 2, U_LEVELS, VK_SAMPLE_COUNT_1_BIT,
                     VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT))
            return;
        u_frost_view = u_show(u_frost, g_swap_format, U_LEVELS - 1, u_frost_set);
        u_frost_extent = g_extent;
    }
    t_barrier(target, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    t_barrier(u_frost, 0, U_LEVELS, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    int lw = w / 2, lh = h / 2;
    t_blit(target, 0, 0, 0, w, h, u_frost, 0, 0, 0, lw, lh);
    for (uint32_t i = 1; i < U_LEVELS; ++i) {
        t_barrier(u_frost, i - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        int nw = lw / 2, nh = lh / 2;
        t_blit(u_frost, i - 1, 0, 0, lw, lh, u_frost, i, 0, 0, nw, nh);
        lw = nw; lh = nh;
    }
    t_barrier(u_frost, 0, U_LEVELS - 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    t_barrier(u_frost, U_LEVELS - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    t_barrier(target, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    u_frost_ok = 1;
}

static void u_full(const UPush *pc, VkPipeline pipe, VkDescriptorSet set)
{
    t_vkCmdBindPipeline(g_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    t_vkCmdBindDescriptorSets(g_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, u_layout, 0, 1, &set, 0, NULL);
    t_vkCmdPushConstants(g_cmd, u_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof *pc, pc);
    t_vkCmdDraw(g_cmd, 3, 1, 0, 0);
}

void vkp_present_ui(int backdrop, int blur_game, float seconds)
{
    if (!g_ok || !u_init()) return;
    vkWaitForFences(g_dev, 1, &g_fence, VK_TRUE, UINT64_MAX);
    if (g_last_frame == VKP_LAST_PICTURE || g_last_frame == VKP_LAST_TL) u_take_ground();
    if (!g_swap && !create_swapchain()) return;                 /* minimised */
    VkSurfaceCapabilitiesKHR caps;
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(g_phys, g_surface, &caps);
    if (caps.currentExtent.width != g_extent.width || caps.currentExtent.height != g_extent.height ||
        g_vsync_made != g_vsync_wanted) {
        vkDeviceWaitIdle(g_dev);
        if (!create_swapchain()) return;
    }
    if (!u_ui.img) return;
    u_window();
    uint32_t idx;
    VkResult r = vkAcquireNextImageKHR(g_dev, g_swap, UINT64_MAX, g_acquired, VK_NULL_HANDLE, &idx);
    if (r == VK_ERROR_OUT_OF_DATE_KHR) { vkDeviceWaitIdle(g_dev); create_swapchain(); return; }
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) return;
    vkResetFences(g_dev, 1, &g_fence);
    vkResetCommandBuffer(g_cmd, 0);
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(g_cmd, &bi);

    ULayer *back = backdrop >= 0 && backdrop < VKP_BACKDROPS && u_back[backdrop].img ? &u_back[backdrop] : NULL;
    u_upload(&u_ui);
    if (back) u_upload(back);

    /* the ground: black, and the game's last frame fitted as it was */
    int W = (int)g_extent.width, H = (int)g_extent.height;
    VkImage target = g_images[idx];
    t_barrier(target, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkClearColorValue black = { { 0.0f, 0.0f, 0.0f, 1.0f } };
    VkImageSubresourceRange whole = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    vkCmdClearColorImage(g_cmd, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &whole);
    t_barrier(target, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    int frozen = 0;
    if (!back && u_ground_w) {
        int dw = W, dh = (int)((long long)W * u_ground_h / u_ground_w);
        if (dh > H) { dh = H; dw = (int)((long long)H * u_ground_w / u_ground_h); }
        t_blit(u_ground, 0, 0, 0, u_ground_w, u_ground_h, target, 0, (W - dw) / 2, (H - dh) / 2, dw, dh);
        t_barrier(target, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        if (blur_game) {
            if (!u_frost_ok || u_frost_extent.width != g_extent.width || u_frost_extent.height != g_extent.height) {
                u_frost_ok = 0;
                u_make_frost(target);
            }
            frozen = u_frost_ok;
        }
    }

    VkRenderPassBeginInfo rpb = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
    rpb.renderPass = u_pass;
    rpb.framebuffer = u_fbs[idx];
    rpb.renderArea.extent = g_extent;
    t_vkCmdBeginRenderPass(g_cmd, &rpb, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport v = { 0.0f, 0.0f, (float)W, (float)H, 0.0f, 1.0f };
    VkRect2D sc = { { 0, 0 }, g_extent };
    t_vkCmdSetViewport(g_cmd, 0, 1, &v);
    t_vkCmdSetScissor(g_cmd, 0, 1, &sc);
    UPush pc = { seconds, (float)W / (float)H, (float)W / (float)H, 0.0f, (float)H, 2.0f, 0.0f };
    if (back) {
        pc.pic_aspect = (float)back->w / (float)back->h;
        pc.anchor_x = back->anchor_x;
        pc.blurred = backdrop == VKP_BACKDROP_BLURRED ? 1.0f : 0.0f;
        pc.dust = 1.0f;
        u_full(&pc, u_back_pipe, back->set);
    } else if (frozen)
        u_full(&pc, u_back_pipe, u_frost_set);
    u_full(&pc, u_pipe, u_ui.set);
    t_vkCmdEndRenderPass(g_cmd);
    t_snap_record(idx);
    vkEndCommandBuffer(g_cmd);
    t_submit(idx);
}

/* The notice over a frame of the game, in the window's bottom right corner: the image is taken
   as the frame's blit left it (TRANSFER_DST) and is then ready to be shown. 0, and nothing done,
   without one */
static int u_over(uint32_t idx)
{
    if (!u_notice_on || !u_notice.img || u_ready <= 0) return 0;
    u_window();
    if (!u_fbs[idx]) return 0;
    u_upload(&u_notice);
    VkRenderPassBeginInfo rpb = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
    rpb.renderPass = u_pass;
    rpb.framebuffer = u_fbs[idx];
    rpb.renderArea.extent = g_extent;
    t_vkCmdBeginRenderPass(g_cmd, &rpb, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport v = { (float)((int)g_extent.width - u_notice.w), (float)((int)g_extent.height - u_notice.h),
                     (float)u_notice.w, (float)u_notice.h, 0.0f, 1.0f };
    VkRect2D sc = { { 0, 0 }, g_extent };
    if (v.x > 0) { sc.offset.x = (int)v.x; sc.extent.width = (uint32_t)u_notice.w; }    /* (the triangle is larger) */
    if (v.y > 0) { sc.offset.y = (int)v.y; sc.extent.height = (uint32_t)u_notice.h; }
    t_vkCmdSetViewport(g_cmd, 0, 1, &v);
    t_vkCmdSetScissor(g_cmd, 0, 1, &sc);
    UPush pc = { 0 };
    u_full(&pc, u_pipe, u_notice.set);
    t_vkCmdEndRenderPass(g_cmd);
    return 1;
}
