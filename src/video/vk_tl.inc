/* vk_tl.inc: the 3D path of vk_present.c (included at its end, it shares its
 * device, swapchain and command buffer). Draws a TLFrame (tl_frame.h): the
 * original's screen-space polygons, with a 32-bit depth buffer, one pipeline per
 * blend/depth combination and the fixed function in shaders/tl.frag. They go to
 * an image of our own (t_color: the frame's size in the window, or a share of it,
 * with MSAA or without) and from there to the window, as in NicoEngine's
 * r3d_renderer.cpp, whose names this has: color, color_ms, ensure_targets,
 * apply_pending. With FXAA (vkp_set_fxaa), HDR LIGHTING or BLOOM (vkp_set_post) the 3D
 * part of the frame goes into t_post through compose.frag before the HUD is drawn on it,
 * as NicoEngine composes its 3D image under the HUD, with its shaders. */
#include "tl_frame.h"
#include "tl_vert.h"            /* spv_tl_vert, spv_tl_frag, spv_compose_vert, spv_fxaa_frag: built from shaders/ */
#include "tl_frag.h"
#include "shadow_frag.h"         /* spv_shadow_frag */
#include "compose_vert.h"
#include "compose_frag.h"           /* spv_compose_frag */
#include "bloom_frag.h"             /* spv_bloom_frag */
#include "depth_frag.h"             /* spv_depth_frag, spv_depth_ms_frag, spv_ao_frag, spv_ao_apply_frag */
#include "depth_ms_frag.h"
#include "ao_frag.h"
#include "ao_apply_frag.h"

#define TLFN(name) static PFN_##name t_##name;
TLFN(vkCreateRenderPass) TLFN(vkDestroyRenderPass) TLFN(vkCreateFramebuffer) TLFN(vkDestroyFramebuffer)
TLFN(vkCreateImageView) TLFN(vkDestroyImageView) TLFN(vkCreateShaderModule)
TLFN(vkCreatePipelineLayout) TLFN(vkCreateGraphicsPipelines) TLFN(vkCreateDescriptorSetLayout)
TLFN(vkCreateDescriptorPool) TLFN(vkAllocateDescriptorSets) TLFN(vkUpdateDescriptorSets)
TLFN(vkCreateSampler) TLFN(vkDestroySampler) TLFN(vkCmdBeginRenderPass) TLFN(vkCmdEndRenderPass) TLFN(vkCmdBindPipeline)
TLFN(vkCmdBindDescriptorSets) TLFN(vkCmdBindVertexBuffers) TLFN(vkCmdBindIndexBuffer)
TLFN(vkCmdPushConstants) TLFN(vkCmdDrawIndexed) TLFN(vkCmdSetViewport) TLFN(vkCmdSetScissor)
TLFN(vkUnmapMemory) TLFN(vkCmdCopyImageToBuffer) TLFN(vkCmdClearAttachments)
TLFN(vkDestroyPipeline) TLFN(vkCmdDraw)

static char t_snap_path[MAX_PATH * 3];
static VkpReadFn t_read;

typedef struct { float src[4]; float fog[4]; float fogp[4]; unsigned flags; float aref; float samples; float order; float lens[4]; float up[4]; } TLPush;

static int t_ready;
static VkRenderPass t_pass;
static VkDescriptorSetLayout t_dsl;
static VkPipelineLayout t_layout;

/* SUN SHADOWS (not in the original): the game's world drawn from the sun into a depth map each
   frame, as Sega Rally 2 Native does (R3DRenderer::record_shadows), and its polygons darker where
   something stands between them and the sun. The game's light is baked into its vertices' colours
   and has no direction (their brightness and the way the faces turn do not go together in any of
   the seven tracks, test PC, 2026-12-10), so the sun is ours: vkp_set_sun */
static int t_shadow_size;
#define T_CASCADES 3   /* side by side, as in tl.frag */
typedef struct {
    float shadow[T_CASCADES][16], sun[4], params[4];
    float cascade[T_CASCADES][4];   /* normal offset, depth bias, blend start and end in metres */
    float sky[4], env[4];
} TLSun;   /* tl.vert, shadow.frag and tl.frag, set 1 binding 1 */
static VkDescriptorSetLayout t_dsl_sun;
static VkDescriptorPool t_sun_pool;
static VkDescriptorSet t_sun_set;
static VkBuffer t_sun_buf;
static VkDeviceMemory t_sun_mem;
static TLSun *t_sun_ptr;
static VkSampler t_shadow_sampler;
static VkRenderPass t_shadow_pass;
static VkFramebuffer t_shadow_fb;
static VkPipeline t_shadow_pipe;
static int t_shadow_bad;
static float t_lens[3];                         /* vkp_set_lens's */
static float t_axes[9];                         /* vkp_set_world's */
static float t_sun_strength;                    /* vkp_set_sun's: how much of the light a shadow takes, 0 none */
static float t_sky_light;                       /* ... and how much of that the sky gives back where it is seen (tl.frag) */
static int t_sun_on, t_shadows_on;              /* ... SUN (the sun's own light) and SUN SHADOWS */
static float t_sun_dir[3] = { -0.45f, 0.45f, 0.77f };   /* towards the sun, in the world (z up) */
/* What the cars mirror (tl.frag's world_reflection): the last frame's 3D, before the HUD, made small
   and blurred down its mipmaps; the sun's set, binding 2 */
#define T_ENV_W 512
#define T_ENV_H 256
#define T_ENV_LEVELS 7
static VkImage t_env;
static VkDeviceMemory t_env_mem;
static VkImageView t_env_view;
static VkSampler t_env_sampler;
static int t_env_made;                          /* its layout is set (t_env_start) */
static int t_env_had;                           /* it has the last frame's 3D */
static float t_sun_place[2], t_track_sun[2] = { -1, 0 };    /* vkp_set_sun's and vkp_set_track_sun's: azimuth, elevation */
static VkShaderModule t_vs, t_fs, t_shadow_fs;
static VkSampler t_sampler, t_sampler_clamp;
static VkDescriptorPool t_pool;

/* How it is drawn (vkp_set_msaa, vkp_set_supersample, vkp_set_aniso), and what it is set up for */
static int t_msaa_wanted = 1;
static float t_supersample = 1.0f;
static int t_aniso_wanted, t_aniso = -1;       /* (-1: no samplers yet) */
static float t_view[4];                         /* vkp_set_view's, all 0: the whole frame */
static VkSampleCountFlagBits t_samples = VK_SAMPLE_COUNT_1_BIT;

/* The frame: an image, and with MSAA the one with the samples, resolved into it.
   What was drawn stays there for the next frame: the original draws into a back
   buffer it never clears, so where no polygon falls the previous frame stays.
   Hollywood's studio gate shows the street beyond that way (no polygon reaches the
   gate's openings from up close; ours came out black, Sergi's F9s, 2026-11-30). */
typedef struct { VkImage img; VkDeviceMemory mem; VkImageView view; } TImage;
static TImage t_color, t_color_ms, t_depth;
static TImage t_shadow;                         /* SUN SHADOWS' map */
static VkFramebuffer t_fb;
static int t_w, t_h;
static int t_color_valid;               /* it has a frame, ready to be copied from */

/* The composition (compose.frag): t_color's 3D, smoothed by FXAA (without MSAA), with HDR
   LIGHTING's exposure and tone curve and BLOOM's diffusion and glow, into t_post; and the HUD
   drawn on that, in t_fb_post (t_post, with MSAA t_post_ms resolved into it, and the depth).
   With HDR LIGHTING or BLOOM the 3D is drawn in half floats (t_format), as NicoEngine's: what
   our sun lights brighter than white is kept for the tone curve */
static int t_fxaa_wanted;
static float t_sharpen_wanted;          /* vkp_set_sharpen's */
static float t_lod_bias_wanted, t_lod_bias;   /* ... and the samplers' */
static int t_hdr_wanted;                /* vkp_set_post's */
static float t_bloom_wanted;
static VkFormat t_format;               /* t_color's, and the pass's: the window's, or half floats */
static TImage t_post, t_post_ms;
static VkFramebuffer t_fb_post;
static VkSampler t_post_sampler;
static VkShaderModule t_compose_vs, t_compose_fs, t_bloom_fs;
static VkPipeline t_compose_pipe;
static int t_compose_bad;               /* (its pipeline could not be made) */
static VkImage t_shown;                 /* what went to the window last: t_color or t_post */
/* BLOOM and HDR LIGHTING's exposure (bloom.frag): the 3D reduced to a quarter and blurred, in
   t_bloom_a (through t_bloom_b), and its average log brightness, eased, in t_exposure */
#define T_POST_SETS 6                   /* compose.frag's (t_color), bloom.frag's from t_bloom_a and t_bloom_b, depth.frag's,
                                           ao.frag's and ao_apply.frag's */
static VkDescriptorSetLayout t_dsl_post;
static VkPipelineLayout t_post_layout;
static VkDescriptorPool t_post_pool;
static VkDescriptorSet t_post_sets[T_POST_SETS];
static TImage t_bloom_a, t_bloom_b, t_exposure;
static int t_qw, t_qh;                  /* t_bloom_a's and t_bloom_b's size */
static VkRenderPass t_quarter_pass, t_exposure_pass;
static VkFramebuffer t_fb_bloom_a, t_fb_bloom_b, t_fb_exposure;
static VkPipeline t_bloom_pipe, t_measure_pipe;
static int t_exposure_made;
static double t_exposure_at;            /* when it was last measured */
typedef struct { float p[4], q[4], r[4]; } TPostPush;
/* AMBIENT OCCLUSION (ao.frag, as Sega Rally 2 Native's): the depth as distances (t_far, depth.frag),
   the occlusion at half the size from it (t_ao), and that multiplied into t_color (ao_apply.frag)
   before the composition */
static int t_ao_wanted;
static TImage t_far, t_ao;
static int t_hw, t_hh;                  /* t_ao's size */
static VkRenderPass t_far_pass, t_ao_pass, t_apply_pass;   /* (t_apply_pass: t_format's, made with t_pass) */
static VkFramebuffer t_fb_far, t_fb_ao, t_fb_apply;
static VkShaderModule t_depth_fs, t_depth_ms_fs, t_ao_fs, t_apply_fs;
static VkPipeline t_depth_pipe, t_ao_pipe, t_apply_pipe;
static VkSampler t_near_sampler;

/* The game's 2D page (g_pic) as a texture, to go under the polygons */
static VkDescriptorSet t_page_set;
static VkImageView t_page_view;
static unsigned t_page_of;              /* the g_pic_made it is of */

/* pipelines by key (TL_KEY_*), and for a second pass (t_second_passes) its first one's depth bias */
#define T_KEY_FLAT   0x8000u
#define T_KEY_BIASED 0x10000u
#define T_PIPES 128
static unsigned t_pipe_key[T_PIPES];
static VkPipeline t_pipe[T_PIPES];
static int t_npipes;

/* textures by slot */
#define T_TEX 4096
typedef struct { VkImage img; VkDeviceMemory mem; VkImageView view; VkDescriptorSet set, set_clamp; int w, h; } TTex;
static TTex t_tex[T_TEX];

/* geometry, host visible, grown as needed */
static VkBuffer t_vb, t_ib, t_nb;
static VkDeviceMemory t_vb_mem, t_ib_mem, t_nb_mem;
static void *t_vb_ptr, *t_ib_ptr, *t_nb_ptr;
static VkDeviceSize t_vb_size, t_ib_size, t_nb_size;   /* t_nb: each vertex's normal (t_car_normals), w 1; 0 none */

static int t_buffer(VkBuffer *b, VkDeviceMemory *m, void **ptr, VkDeviceSize *size, VkDeviceSize need,
                    VkBufferUsageFlags usage)
{
    if (need <= *size) return 1;
    if (*b) { vkDeviceWaitIdle(g_dev); t_vkUnmapMemory(g_dev, *m); vkDestroyBuffer(g_dev, *b, NULL); vkFreeMemory(g_dev, *m, NULL); }
    VkDeviceSize n = *size ? *size : 1 << 20;
    while (n < need) n *= 2;
    VkBufferCreateInfo bci = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    bci.size = n;
    bci.usage = usage;
    if (vkCreateBuffer(g_dev, &bci, NULL, b) != VK_SUCCESS) return 0;
    VkMemoryRequirements mr;
    vkGetBufferMemoryRequirements(g_dev, *b, &mr);
    VkMemoryAllocateInfo mai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    mai.allocationSize = mr.size;
    mai.memoryTypeIndex = memory_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (vkAllocateMemory(g_dev, &mai, NULL, m) != VK_SUCCESS) return 0;
    vkBindBufferMemory(g_dev, *b, *m, 0);
    vkMapMemory(g_dev, *m, 0, VK_WHOLE_SIZE, 0, ptr);
    *size = n;
    return 1;
}

static void t_barrier(VkImage img, uint32_t level, uint32_t count, VkImageLayout from, VkImageLayout to)
{
    VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
    b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img;
    b.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    b.subresourceRange.baseMipLevel = level;
    b.subresourceRange.levelCount = count;
    b.subresourceRange.layerCount = VK_REMAINING_ARRAY_LAYERS;
    vkCmdPipelineBarrier(g_cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         0, 0, NULL, 0, NULL, 1, &b);
}

static void t_blit(VkImage from, uint32_t from_level, int fx, int fy, int fw, int fh,
                   VkImage to, uint32_t to_level, int tx, int ty, int tw, int th)
{
    VkImageBlit r = { 0 };
    r.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    r.srcSubresource.mipLevel = from_level;
    r.srcSubresource.layerCount = 1;
    r.srcOffsets[0].x = fx; r.srcOffsets[0].y = fy;
    r.srcOffsets[1].x = fx + fw; r.srcOffsets[1].y = fy + fh; r.srcOffsets[1].z = 1;
    r.dstSubresource = r.srcSubresource;
    r.dstSubresource.mipLevel = to_level;
    r.dstOffsets[0].x = tx; r.dstOffsets[0].y = ty;
    r.dstOffsets[1].x = tx + tw; r.dstOffsets[1].y = ty + th; r.dstOffsets[1].z = 1;
    vkCmdBlitImage(g_cmd, from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   1, &r, VK_FILTER_LINEAR);
}

static int t_image(VkImage *img, VkDeviceMemory *mem, VkFormat format, int w, int h, int levels,
                   VkSampleCountFlagBits samples, VkImageUsageFlags usage)
{
    VkImageCreateInfo ici = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = format;
    ici.extent.width = w; ici.extent.height = h; ici.extent.depth = 1;
    ici.mipLevels = levels; ici.arrayLayers = 1; ici.samples = samples;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = usage;
    if (vkCreateImage(g_dev, &ici, NULL, img) != VK_SUCCESS) { *img = VK_NULL_HANDLE; return 0; }
    VkMemoryRequirements mr;
    vkGetImageMemoryRequirements(g_dev, *img, &mr);
    VkMemoryAllocateInfo mai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    mai.allocationSize = mr.size;
    mai.memoryTypeIndex = memory_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (vkAllocateMemory(g_dev, &mai, NULL, mem) != VK_SUCCESS || vkBindImageMemory(g_dev, *img, *mem, 0) != VK_SUCCESS) {
        vkDestroyImage(g_dev, *img, NULL);
        if (*mem) vkFreeMemory(g_dev, *mem, NULL);
        *img = VK_NULL_HANDLE; *mem = VK_NULL_HANDLE;
        return 0;
    }
    return 1;
}

static int t_target(TImage *t, VkFormat format, VkImageAspectFlags aspect, VkSampleCountFlagBits samples, VkImageUsageFlags usage)
{
    if (!t_image(&t->img, &t->mem, format, t_w, t_h, 1, samples, usage)) return 0;
    VkImageViewCreateInfo vci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.format = format;
    vci.image = t->img;
    vci.subresourceRange.aspectMask = aspect;
    vci.subresourceRange.levelCount = 1; vci.subresourceRange.layerCount = 1;
    return t_vkCreateImageView(g_dev, &vci, NULL, &t->view) == VK_SUCCESS;
}

/* The highest MSAA level the card has (for colour and depth), not above `samples` */
static VkSampleCountFlagBits t_msaa_level(int samples)
{
    VkPhysicalDeviceProperties p;
    vkGetPhysicalDeviceProperties(g_phys, &p);
    VkSampleCountFlags counts = p.limits.framebufferColorSampleCounts & p.limits.framebufferDepthSampleCounts;
    VkSampleCountFlagBits level = VK_SAMPLE_COUNT_1_BIT;
    for (int s = 2; s <= samples && s <= 8; s *= 2)
        if (counts & (VkSampleCountFlags)s) level = (VkSampleCountFlagBits)s;
    return level;
}

static VkRenderPass t_one_pass(VkFormat format, VkAttachmentLoadOp load, VkImageLayout layout);
/* The pass the polygons are drawn in, for t_samples (and AMBIENT OCCLUSION's into t_color, for t_format) */
static int t_make_pass(void)
{
    const int ms = t_samples != VK_SAMPLE_COUNT_1_BIT;
    VkAttachmentDescription att[3];
    memset(att, 0, sizeof att);
    att[0].format = t_format;
    att[0].samples = t_samples;
    att[0].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;          /* the last frame under this one */
    att[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att[0].initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    att[0].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    att[1] = att[0];
    att[1].format = VK_FORMAT_D32_SFLOAT;
    att[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    att[1].storeOp = VK_ATTACHMENT_STORE_OP_STORE;      /* (AMBIENT OCCLUSION reads it) */
    att[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    att[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    att[2] = att[0];                                     /* MSAA: what it is resolved into */
    att[2].samples = VK_SAMPLE_COUNT_1_BIT;
    att[2].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    VkAttachmentReference cref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkAttachmentReference dref = { 1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
    VkAttachmentReference rref = { 2, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sub = { 0 };
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &cref;
    sub.pResolveAttachments = ms ? &rref : NULL;
    sub.pDepthStencilAttachment = &dref;
    VkSubpassDependency dep = { 0 };
    dep.srcSubpass = VK_SUBPASS_EXTERNAL;
    dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                       VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    dep.dstStageMask = dep.srcStageMask;
    dep.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    dep.dstAccessMask = dep.srcAccessMask | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
    VkRenderPassCreateInfo rpi = { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
    rpi.attachmentCount = ms ? 3 : 2;
    rpi.pAttachments = att;
    rpi.subpassCount = 1;
    rpi.pSubpasses = &sub;
    rpi.dependencyCount = 1;
    rpi.pDependencies = &dep;
    if (t_vkCreateRenderPass(g_dev, &rpi, NULL, &t_pass) != VK_SUCCESS) {
        t_pass = VK_NULL_HANDLE;
        LOG("vk tl: render pass failed (MSAA %dx)", (int)t_samples);
        return 0;
    }
    t_apply_pass = t_one_pass(t_format, VK_ATTACHMENT_LOAD_OP_LOAD, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    return t_apply_pass != VK_NULL_HANDLE;
}

static void t_bind_texture(const TTex *t)
{
    VkDescriptorImageInfo dii[2] = { { t_sampler, t->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
                                     { t_sampler_clamp, t->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } };
    VkWriteDescriptorSet wr[2] = { { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET }, { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET } };
    for (int k = 0; k < 2; ++k) {
        wr[k].dstSet = k ? t->set_clamp : t->set;
        wr[k].descriptorCount = 1;
        wr[k].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        wr[k].pImageInfo = &dii[k];
    }
    t_vkUpdateDescriptorSets(g_dev, 2, wr, 0, NULL);
}

/* The textures' samplers, and the textures with them. Without mipmaps as the original's:
   bilinear, always of the whole texture. With them NicoEngine's. */
static void t_make_samplers(void)
{
    if (t_aniso >= 0) {
        vkDeviceWaitIdle(g_dev);
        t_vkDestroySampler(g_dev, t_sampler, NULL);
        t_vkDestroySampler(g_dev, t_sampler_clamp, NULL);
    }
    t_aniso = t_aniso_wanted;
    t_lod_bias = t_lod_bias_wanted;
    VkSamplerCreateInfo sci = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sci.maxLod = 0;
    if (t_aniso) {
        sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        sci.maxLod = VK_LOD_CLAMP_NONE;
        sci.maxAnisotropy = (float)t_aniso < g_max_aniso ? (float)t_aniso : g_max_aniso;
        sci.anisotropyEnable = g_max_aniso > 1.0f;
        sci.mipLodBias = t_lod_bias;            /* (SHARPEN) */
    }
    t_vkCreateSampler(g_dev, &sci, NULL, &t_sampler);
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    t_vkCreateSampler(g_dev, &sci, NULL, &t_sampler_clamp);
    for (int i = 0; i < T_TEX; ++i)
        if (t_tex[i].set) t_bind_texture(&t_tex[i]);
    t_page_of = 0;                                      /* t_page() again */
    LOG("vk tl: textures %s", t_aniso ? "with mipmaps" : "without mipmaps");
}

/* The sun's set: the shadow map, its sampler (depth compared: 1 where lit) and the frame's TLSun */
static int t_make_sun(void)
{
    VkDescriptorPoolSize ps[2] = { { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 }, { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1 } };
    VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    dpi.maxSets = 1;
    dpi.poolSizeCount = 2;
    dpi.pPoolSizes = ps;
    if (t_vkCreateDescriptorPool(g_dev, &dpi, NULL, &t_sun_pool) != VK_SUCCESS) return 0;
    VkDescriptorSetAllocateInfo dai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
    dai.descriptorPool = t_sun_pool;
    dai.descriptorSetCount = 1;
    dai.pSetLayouts = &t_dsl_sun;
    if (t_vkAllocateDescriptorSets(g_dev, &dai, &t_sun_set) != VK_SUCCESS) return 0;
    VkDeviceSize size = 0;
    if (!t_buffer(&t_sun_buf, &t_sun_mem, (void **)&t_sun_ptr, &size, sizeof(TLSun), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT)) return 0;
    memset(t_sun_ptr, 0, sizeof *t_sun_ptr);
    int w = t_w, h = t_h;                         /* (t_target makes its images t_w x t_h) */
    /* Three 2048 tiles on desktop. Keep the atlas within smaller devices' limits too. */
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(g_phys, &props);
    uint32_t limit = props.limits.maxImageDimension2D;
    if (props.limits.maxFramebufferWidth < limit) limit = props.limits.maxFramebufferWidth;
    if (props.limits.viewportBoundsRange[1] < limit) limit = (uint32_t)props.limits.viewportBoundsRange[1];
    t_shadow_size = limit >= T_CASCADES * 2048 ? 2048 : (int)(limit / T_CASCADES);
    t_w = T_CASCADES * t_shadow_size; t_h = t_shadow_size;
    int made = t_target(&t_shadow, VK_FORMAT_D32_SFLOAT, VK_IMAGE_ASPECT_DEPTH_BIT, VK_SAMPLE_COUNT_1_BIT,
                        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    t_w = w; t_h = h;
    if (!made) return 0;
    VkSamplerCreateInfo sci = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    sci.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;   /* (0: nearer the sun than anything) */
    sci.compareEnable = VK_TRUE;
    sci.compareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;          /* lit: as near the sun as what the map has */
    t_vkCreateSampler(g_dev, &sci, NULL, &t_shadow_sampler);
    /* the pass: depth only, nearer the sun the larger (cleared to 0), read by the next pass */
    VkAttachmentDescription att = { 0 };
    att.format = VK_FORMAT_D32_SFLOAT;
    att.samples = VK_SAMPLE_COUNT_1_BIT;
    att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    att.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkAttachmentReference dref = { 0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sub = { 0 };
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.pDepthStencilAttachment = &dref;
    VkSubpassDependency dep[2] = { { 0 }, { 0 } };
    dep[0].srcSubpass = VK_SUBPASS_EXTERNAL; dep[0].dstSubpass = 0;
    dep[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    dep[0].dstStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    dep[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
    dep[0].dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    dep[1].srcSubpass = 0; dep[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    dep[1].srcStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    dep[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    dep[1].srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    dep[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    VkRenderPassCreateInfo rpi = { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
    rpi.attachmentCount = 1; rpi.pAttachments = &att;
    rpi.subpassCount = 1; rpi.pSubpasses = &sub;
    rpi.dependencyCount = 2; rpi.pDependencies = dep;
    if (t_vkCreateRenderPass(g_dev, &rpi, NULL, &t_shadow_pass) != VK_SUCCESS) return 0;
    VkFramebufferCreateInfo fci = { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
    fci.renderPass = t_shadow_pass;
    fci.attachmentCount = 1; fci.pAttachments = &t_shadow.view;
    fci.width = T_CASCADES * t_shadow_size; fci.height = t_shadow_size; fci.layers = 1;
    if (t_vkCreateFramebuffer(g_dev, &fci, NULL, &t_shadow_fb) != VK_SUCCESS) return 0;
    /* the cars' mirror: half floats (what HDR LIGHTING keeps above white too), its mipmaps blurred
       by the card's own blits */
    if (!t_image(&t_env, &t_env_mem, VK_FORMAT_R16G16B16A16_SFLOAT, T_ENV_W, T_ENV_H, T_ENV_LEVELS, VK_SAMPLE_COUNT_1_BIT,
                 VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT))
        return 0;
    VkImageViewCreateInfo vci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
    vci.image = t_env;
    vci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    vci.subresourceRange.levelCount = T_ENV_LEVELS; vci.subresourceRange.layerCount = 1;
    if (t_vkCreateImageView(g_dev, &vci, NULL, &t_env_view) != VK_SUCCESS) return 0;
    VkSamplerCreateInfo eci = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    eci.magFilter = eci.minFilter = VK_FILTER_LINEAR;
    eci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    eci.addressModeU = eci.addressModeV = eci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    eci.maxLod = VK_LOD_CLAMP_NONE;
    if (t_vkCreateSampler(g_dev, &eci, NULL, &t_env_sampler) != VK_SUCCESS) return 0;
    VkDescriptorImageInfo dii = { t_shadow_sampler, t_shadow.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkDescriptorImageInfo eii = { t_env_sampler, t_env_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkDescriptorBufferInfo dbi = { t_sun_buf, 0, sizeof(TLSun) };
    VkWriteDescriptorSet wr[3] = { { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET }, { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET },
                                   { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET } };
    wr[0].dstSet = wr[1].dstSet = wr[2].dstSet = t_sun_set;
    wr[0].dstBinding = 0; wr[0].descriptorCount = 1; wr[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; wr[0].pImageInfo = &dii;
    wr[1].dstBinding = 1; wr[1].descriptorCount = 1; wr[1].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; wr[1].pBufferInfo = &dbi;
    wr[2].dstBinding = 2; wr[2].descriptorCount = 1; wr[2].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; wr[2].pImageInfo = &eii;
    t_vkUpdateDescriptorSets(g_dev, 3, wr, 0, NULL);
    return 1;
}

/* A pass with one colour attachment, kept in `layout` before and after (the barriers around it are
   the frame's), cleared or loaded */
static VkRenderPass t_one_pass(VkFormat format, VkAttachmentLoadOp load, VkImageLayout layout)
{
    VkAttachmentDescription att = { 0 };
    att.format = format;
    att.samples = VK_SAMPLE_COUNT_1_BIT;
    att.loadOp = load;
    att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att.initialLayout = att.finalLayout = layout;
    VkAttachmentReference cref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sub = { 0 };
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &cref;
    VkRenderPassCreateInfo rpi = { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
    rpi.attachmentCount = 1; rpi.pAttachments = &att;
    rpi.subpassCount = 1; rpi.pSubpasses = &sub;
    VkRenderPass pass = VK_NULL_HANDLE;
    if (t_vkCreateRenderPass(g_dev, &rpi, NULL, &pass) != VK_SUCCESS) return VK_NULL_HANDLE;
    return pass;
}

/* The images of a size: w x h, one level, and its view */
static int t_sized(TImage *t, VkFormat format, int w, int h, VkImageUsageFlags usage)
{
    if (!t_image(&t->img, &t->mem, format, w, h, 1, VK_SAMPLE_COUNT_1_BIT, usage)) return 0;
    VkImageViewCreateInfo vci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.format = format;
    vci.image = t->img;
    vci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    vci.subresourceRange.levelCount = 1; vci.subresourceRange.layerCount = 1;
    return t_vkCreateImageView(g_dev, &vci, NULL, &t->view) == VK_SUCCESS;
}

/* The composition's and BLOOM's: their sets' layout (three images: the picture, the bloom and the
   exposure), their pipelines' layout, their sets, the passes of a quarter of the size and of
   the exposure, and the exposure's image */
static int t_make_post(void)
{
    VkDescriptorSetLayoutBinding b[3];
    for (unsigned i = 0; i < 3; ++i) {
        VkDescriptorSetLayoutBinding one = { i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL };
        b[i] = one;
    }
    VkDescriptorSetLayoutCreateInfo dli = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    dli.bindingCount = 3; dli.pBindings = b;
    if (t_vkCreateDescriptorSetLayout(g_dev, &dli, NULL, &t_dsl_post) != VK_SUCCESS) return 0;
    VkPushConstantRange pcr = { VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(TPostPush) };
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pli.setLayoutCount = 1; pli.pSetLayouts = &t_dsl_post;
    pli.pushConstantRangeCount = 1; pli.pPushConstantRanges = &pcr;
    if (t_vkCreatePipelineLayout(g_dev, &pli, NULL, &t_post_layout) != VK_SUCCESS) return 0;
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 3 * T_POST_SETS };
    VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    dpi.maxSets = T_POST_SETS; dpi.poolSizeCount = 1; dpi.pPoolSizes = &ps;
    if (t_vkCreateDescriptorPool(g_dev, &dpi, NULL, &t_post_pool) != VK_SUCCESS) return 0;
    VkDescriptorSetLayout layouts[T_POST_SETS];
    for (int i = 0; i < T_POST_SETS; ++i) layouts[i] = t_dsl_post;
    VkDescriptorSetAllocateInfo dai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
    dai.descriptorPool = t_post_pool; dai.descriptorSetCount = T_POST_SETS; dai.pSetLayouts = layouts;
    if (t_vkAllocateDescriptorSets(g_dev, &dai, t_post_sets) != VK_SUCCESS) return 0;
    t_quarter_pass = t_one_pass(VK_FORMAT_R16G16B16A16_SFLOAT, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    t_far_pass = t_one_pass(VK_FORMAT_R32_SFLOAT, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    t_ao_pass = t_one_pass(VK_FORMAT_R8_UNORM, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    if (!t_far_pass || !t_ao_pass) return 0;
    t_exposure_pass = t_one_pass(VK_FORMAT_R16_SFLOAT, VK_ATTACHMENT_LOAD_OP_LOAD, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    if (!t_quarter_pass || !t_exposure_pass) return 0;
    if (!t_sized(&t_exposure, VK_FORMAT_R16_SFLOAT, 1, 1,
                 VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT))
        return 0;
    VkFramebufferCreateInfo fci = { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
    fci.renderPass = t_exposure_pass;
    fci.attachmentCount = 1; fci.pAttachments = &t_exposure.view;
    fci.width = fci.height = fci.layers = 1;
    return t_vkCreateFramebuffer(g_dev, &fci, NULL, &t_fb_exposure) == VK_SUCCESS;
}

static int t_init(void)
{
    if (t_ready) return t_ready > 0;
#define TL(name) t_##name = (PFN_##name)vkGetDeviceProcAddr(g_dev, #name)
    TL(vkCreateRenderPass); TL(vkDestroyRenderPass); TL(vkCreateFramebuffer); TL(vkDestroyFramebuffer);
    TL(vkCreateImageView); TL(vkDestroyImageView); TL(vkCreateShaderModule);
    TL(vkCreatePipelineLayout); TL(vkCreateGraphicsPipelines); TL(vkCreateDescriptorSetLayout);
    TL(vkCreateDescriptorPool); TL(vkAllocateDescriptorSets); TL(vkUpdateDescriptorSets);
    TL(vkCreateSampler); TL(vkDestroySampler); TL(vkCmdBeginRenderPass); TL(vkCmdEndRenderPass); TL(vkCmdBindPipeline);
    TL(vkCmdBindDescriptorSets); TL(vkCmdBindVertexBuffers); TL(vkCmdBindIndexBuffer);
    TL(vkCmdPushConstants); TL(vkCmdDrawIndexed); TL(vkCmdSetViewport); TL(vkCmdSetScissor);
    TL(vkUnmapMemory); TL(vkCmdCopyImageToBuffer); TL(vkCmdClearAttachments);
    TL(vkDestroyPipeline); TL(vkCmdDraw);
    t_ready = -1;

    t_samples = t_msaa_level(t_msaa_wanted);
    t_format = t_hdr_wanted || t_bloom_wanted > 0 ? VK_FORMAT_R16G16B16A16_SFLOAT : g_swap_format;
    if (!t_make_pass()) return 0;

    VkDescriptorSetLayoutBinding b = { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL };
    VkDescriptorSetLayoutCreateInfo dli = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    dli.bindingCount = 1;
    dli.pBindings = &b;
    t_vkCreateDescriptorSetLayout(g_dev, &dli, NULL, &t_dsl);
    VkDescriptorSetLayoutBinding sb[3] = {
        { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL },
        { 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, NULL },
        { 2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL } };
    dli.bindingCount = 3;
    dli.pBindings = sb;
    t_vkCreateDescriptorSetLayout(g_dev, &dli, NULL, &t_dsl_sun);
    VkDescriptorSetLayout sets[2] = { t_dsl, t_dsl_sun };
    VkPushConstantRange pcr = { VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(TLPush) };
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pli.setLayoutCount = 2;
    pli.pSetLayouts = sets;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &pcr;
    t_vkCreatePipelineLayout(g_dev, &pli, NULL, &t_layout);

    VkShaderModuleCreateInfo smi = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    smi.codeSize = sizeof spv_tl_vert;
    smi.pCode = spv_tl_vert;
    t_vkCreateShaderModule(g_dev, &smi, NULL, &t_vs);
    smi.codeSize = sizeof spv_tl_frag;
    smi.pCode = spv_tl_frag;
    t_vkCreateShaderModule(g_dev, &smi, NULL, &t_fs);
    smi.codeSize = sizeof spv_shadow_frag;
    smi.pCode = spv_shadow_frag;
    t_vkCreateShaderModule(g_dev, &smi, NULL, &t_shadow_fs);
    smi.codeSize = sizeof spv_compose_vert;
    smi.pCode = spv_compose_vert;
    t_vkCreateShaderModule(g_dev, &smi, NULL, &t_compose_vs);
    smi.codeSize = sizeof spv_compose_frag;
    smi.pCode = spv_compose_frag;
    t_vkCreateShaderModule(g_dev, &smi, NULL, &t_compose_fs);
    smi.codeSize = sizeof spv_bloom_frag;
    smi.pCode = spv_bloom_frag;
    t_vkCreateShaderModule(g_dev, &smi, NULL, &t_bloom_fs);
    smi.codeSize = sizeof spv_depth_frag; smi.pCode = spv_depth_frag;
    t_vkCreateShaderModule(g_dev, &smi, NULL, &t_depth_fs);
    smi.codeSize = sizeof spv_depth_ms_frag; smi.pCode = spv_depth_ms_frag;
    t_vkCreateShaderModule(g_dev, &smi, NULL, &t_depth_ms_fs);
    smi.codeSize = sizeof spv_ao_frag; smi.pCode = spv_ao_frag;
    t_vkCreateShaderModule(g_dev, &smi, NULL, &t_ao_fs);
    smi.codeSize = sizeof spv_ao_apply_frag; smi.pCode = spv_ao_apply_frag;
    t_vkCreateShaderModule(g_dev, &smi, NULL, &t_apply_fs);
    VkSamplerCreateInfo sci = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    t_vkCreateSampler(g_dev, &sci, NULL, &t_post_sampler);
    sci.magFilter = sci.minFilter = VK_FILTER_NEAREST;
    t_vkCreateSampler(g_dev, &sci, NULL, &t_near_sampler);

    /* the textures' sets (two each) and the page's */
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, T_TEX * 2 + 1 };
    VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    dpi.maxSets = T_TEX * 2 + 1;
    dpi.poolSizeCount = 1;
    dpi.pPoolSizes = &ps;
    t_vkCreateDescriptorPool(g_dev, &dpi, NULL, &t_pool);
    VkDescriptorSetAllocateInfo dai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
    dai.descriptorPool = t_pool;
    dai.descriptorSetCount = 1;
    dai.pSetLayouts = &t_dsl;
    if (t_vkAllocateDescriptorSets(g_dev, &dai, &t_page_set) != VK_SUCCESS) return 0;
    t_make_samplers();
    if (!t_make_sun() || !t_make_post()) return 0;
    t_ready = 1;
    unsigned white = 0xffffffffu;
    vkp_texture(0, 1, 1, &white);                 /* slot 0: untextured polygons */
    LOG("vk tl: ready");
    return 1;
}

/* The game's depth test (D3DCMPFUNC) for our depth, which is the nearer the larger (shaders/tl.vert):
   LESS is GREATER and so on, and the depth buffer starts at 0 */
static VkCompareOp t_cmp(unsigned d3d)
{
    static const VkCompareOp turned[8] = { VK_COMPARE_OP_NEVER, VK_COMPARE_OP_GREATER, VK_COMPARE_OP_EQUAL,
                                           VK_COMPARE_OP_GREATER_OR_EQUAL, VK_COMPARE_OP_LESS, VK_COMPARE_OP_NOT_EQUAL,
                                           VK_COMPARE_OP_LESS_OR_EQUAL, VK_COMPARE_OP_ALWAYS };
    return d3d >= 1 && d3d <= 8 ? turned[d3d - 1] : VK_COMPARE_OP_GREATER_OR_EQUAL;
}

static VkBlendFactor t_blend(unsigned d3d)
{
    switch (d3d) {
    case 1: return VK_BLEND_FACTOR_ZERO;
    case 2: return VK_BLEND_FACTOR_ONE;
    case 3: return VK_BLEND_FACTOR_SRC_COLOR;
    case 4: return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
    case 5: return VK_BLEND_FACTOR_SRC_ALPHA;
    case 6: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case 7: return VK_BLEND_FACTOR_DST_ALPHA;
    case 8: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
    case 9: return VK_BLEND_FACTOR_DST_COLOR;
    case 10: return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
    case 11: return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
    default: return VK_BLEND_FACTOR_ONE;
    }
}

/* The pipelines' keys made in earlier runs, kept beside the pipeline cache (<its file>.keys, a
   hexadecimal key a line): vkp_prepare makes them all at start-up, so that a race does not wait
   for one the first time its polygons are drawn (about 12 ms each on the test PC with nothing in the
   driver's own cache) */
static unsigned t_known[T_PIPES];
static int t_nknown, t_known_read;

static void t_read_known(void)
{
    if (t_known_read) return;
    t_known_read = 1;
    char path[MAX_PATH + 8];
    if (!g_pcache_file[0]) return;
    snprintf(path, sizeof path, "%s.keys", g_pcache_file);
    FILE *f = fopen(path, "r");
    if (!f) return;
    unsigned key;
    while (t_nknown < T_PIPES && fscanf(f, "%x", &key) == 1) {
        int seen = 0;
        for (int i = 0; i < t_nknown && !seen; ++i) seen = t_known[i] == key;
        if (!seen) t_known[t_nknown++] = key;
    }
    fclose(f);
}

/* key was made: one more for the file, if it is new */
static void t_remember(unsigned key)
{
    t_read_known();
    for (int i = 0; i < t_nknown; ++i) if (t_known[i] == key) return;
    if (t_nknown >= T_PIPES || !g_pcache_file[0]) return;
    t_known[t_nknown++] = key;
    char path[MAX_PATH + 8];
    snprintf(path, sizeof path, "%s.keys", g_pcache_file);
    FILE *f = fopen(path, "a");
    if (f) fprintf(f, "%x\n", key), fclose(f);
    vkp_save_pipeline_cache();      /* (a new one is rare: the first time it is drawn) */
}

static VkPipeline t_pipeline(unsigned key)
{
    for (int i = 0; i < t_npipes; ++i) if (t_pipe_key[i] == key) return t_pipe[i];
    if (t_npipes >= T_PIPES) return t_pipe[0];
    VkPipelineShaderStageCreateInfo st[2] = { { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO },
                                              { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO } };
    st[0].stage = VK_SHADER_STAGE_VERTEX_BIT; st[0].module = t_vs; st[0].pName = "main";
    st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT; st[1].module = t_fs; st[1].pName = "main";
    VkVertexInputBindingDescription vb[2] = { { 0, sizeof(TLVert), VK_VERTEX_INPUT_RATE_VERTEX },
                                              { 1, 4 * sizeof(float), VK_VERTEX_INPUT_RATE_VERTEX } };   /* t_nb */
    VkVertexInputAttributeDescription va[5] = {
        { 0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 0 },
        { 1, 0, VK_FORMAT_B8G8R8A8_UNORM, 16 },
        { 2, 0, VK_FORMAT_B8G8R8A8_UNORM, 20 },
        { 3, 0, VK_FORMAT_R32G32_SFLOAT, 24 },
        { 4, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 0 } };
    VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    vi.vertexBindingDescriptionCount = 2; vi.pVertexBindingDescriptions = vb;
    vi.vertexAttributeDescriptionCount = 5; vi.pVertexAttributeDescriptions = va;
    VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
    vp.viewportCount = 1; vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;              /* the game culls its own polygons */
    rs.lineWidth = 1.0f;
    /* What the game blends onto a wall with the depth test (the shadows and light of Mexico's
       houses, multiplied in) are polygons of their own on the wall's plane, or nearly: with
       LESSEQUAL a part of their pixels could lose to it, in stripes that move (Sergi
       2026-12-06). tl.vert draws them a little nearer (TL_NEARER); this adds more where the
       polygon is seen edge on (nearer is larger here). The game sets no ZBIAS */
    if ((key & T_KEY_BIASED) || ((key & TL_KEY_BLEND) && (key & TL_KEY_ZTEST) && !(key & T_KEY_FLAT))) {
        rs.depthBiasEnable = VK_TRUE;
        rs.depthBiasConstantFactor = 4.0f;
        rs.depthBiasSlopeFactor = 1.0f;
    }
    VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
    ms.rasterizationSamples = t_samples;
    VkPipelineDepthStencilStateCreateInfo ds = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
    ds.depthTestEnable = (key & TL_KEY_ZTEST) != 0;
    ds.depthWriteEnable = (key & TL_KEY_ZWRITE) != 0 && (key & TL_KEY_ZTEST) != 0;
    ds.depthCompareOp = t_cmp((key >> 11) & 15);
    VkPipelineColorBlendAttachmentState cb = { 0 };
    cb.colorWriteMask = 0xf;
    if (key & TL_KEY_BLEND) {
        cb.blendEnable = VK_TRUE;
        cb.srcColorBlendFactor = cb.srcAlphaBlendFactor = t_blend((key >> 1) & 15);
        cb.dstColorBlendFactor = cb.dstAlphaBlendFactor = t_blend((key >> 5) & 15);
        cb.colorBlendOp = cb.alphaBlendOp = VK_BLEND_OP_ADD;
    }
    VkPipelineColorBlendStateCreateInfo cbs = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
    cbs.attachmentCount = 1; cbs.pAttachments = &cb;
    VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dsi = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
    dsi.dynamicStateCount = 2; dsi.pDynamicStates = dyn;
    VkGraphicsPipelineCreateInfo gp = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
    gp.stageCount = 2; gp.pStages = st;
    gp.pVertexInputState = &vi; gp.pInputAssemblyState = &ia; gp.pViewportState = &vp;
    gp.pRasterizationState = &rs; gp.pMultisampleState = &ms; gp.pDepthStencilState = &ds;
    gp.pColorBlendState = &cbs; gp.pDynamicState = &dsi;
    gp.layout = t_layout; gp.renderPass = t_pass;
    VkPipeline p = VK_NULL_HANDLE;
    if (t_vkCreateGraphicsPipelines(g_dev, g_pcache, 1, &gp, NULL, &p) != VK_SUCCESS) {
        LOG("vk tl: pipeline %#x failed", key);
        return t_npipes ? t_pipe[0] : VK_NULL_HANDLE;
    }
    t_pipe_key[t_npipes] = key;
    t_pipe[t_npipes++] = p;
    t_remember(key);
    return p;
}

/* The shadow map's: the game's opaque polygons with the depth test, depth only, nearer the sun
   the larger; the colour key and the alpha test cut them as they cut the picture (shadow.frag) */
static VkPipeline t_shadow_pipeline(void)
{
    if (t_shadow_pipe || t_shadow_bad) return t_shadow_pipe;
    VkPipelineShaderStageCreateInfo st[2] = { { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO },
                                              { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO } };
    st[0].stage = VK_SHADER_STAGE_VERTEX_BIT; st[0].module = t_vs; st[0].pName = "main";
    st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT; st[1].module = t_shadow_fs; st[1].pName = "main";
    VkVertexInputBindingDescription vb[2] = { { 0, sizeof(TLVert), VK_VERTEX_INPUT_RATE_VERTEX },
                                              { 1, 4 * sizeof(float), VK_VERTEX_INPUT_RATE_VERTEX } };   /* t_nb */
    VkVertexInputAttributeDescription va[5] = {
        { 0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 0 },
        { 1, 0, VK_FORMAT_B8G8R8A8_UNORM, 16 },
        { 2, 0, VK_FORMAT_B8G8R8A8_UNORM, 20 },
        { 3, 0, VK_FORMAT_R32G32_SFLOAT, 24 },
        { 4, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 0 } };
    VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    vi.vertexBindingDescriptionCount = 2; vi.pVertexBindingDescriptions = vb;
    vi.vertexAttributeDescriptionCount = 5; vi.pVertexAttributeDescriptions = va;
    VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
    vp.viewportCount = 1; vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.lineWidth = 1.0f;
    rs.depthClampEnable = VK_FALSE;
    /* (the farther from the sun, against the polygons' own shadow on themselves; more where they slope) */
    rs.depthBiasEnable = VK_TRUE;
    rs.depthBiasConstantFactor = -4.0f;
    rs.depthBiasSlopeFactor = -2.0f;
    VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo ds = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
    ds.depthTestEnable = VK_TRUE;
    ds.depthWriteEnable = VK_TRUE;
    ds.depthCompareOp = VK_COMPARE_OP_GREATER;
    VkPipelineColorBlendStateCreateInfo cbs = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
    VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dsi = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
    dsi.dynamicStateCount = 2; dsi.pDynamicStates = dyn;
    VkGraphicsPipelineCreateInfo gp = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
    gp.stageCount = 2; gp.pStages = st;
    gp.pVertexInputState = &vi; gp.pInputAssemblyState = &ia; gp.pViewportState = &vp;
    gp.pRasterizationState = &rs; gp.pMultisampleState = &ms; gp.pDepthStencilState = &ds;
    gp.pColorBlendState = &cbs; gp.pDynamicState = &dsi;
    gp.layout = t_layout; gp.renderPass = t_shadow_pass;
    if (t_vkCreateGraphicsPipelines(g_dev, g_pcache, 1, &gp, NULL, &t_shadow_pipe) != VK_SUCCESS) {
        LOG("vk tl: the shadow map's pipeline failed");
        t_shadow_pipe = VK_NULL_HANDLE;
        t_shadow_bad = 1;
    }
    return t_shadow_pipe;
}

/* The cars' bodies smooth (TL_CAR; Sega Rally 2 Native's R3DSceneBuilder::smooth_car_normals): each
   corner's normal the average of the faces round the same point that are within about 70 degrees of
   its own, in the view space of tl.vert, so the paint's reflection (tl.frag's clear_coat) glides over
   the panels instead of jumping from facet to facet, and a crease stays one. The game draws each
   polygon with its own copies of the corners, projected once: the same point is the same three floats.
   Only the opaque ones: the glass is see-through layers laid over an opaque base, the same corners
   again (a rear window, five of them: Sergi's F9, Mexico, 2026-12-11), and with them the window's
   two triangles leaned towards the roof and the boot and showed as such.
   out: 4 floats a vertex, w 1 where there is one, 0 elsewhere */
static int t_car_smoothed(const TLBatch *b)
{
    return (b->flags & TL_CAR) && b->flags != TL_CLEAR_Z && !(b->key & TL_KEY_BLEND);
}
static const TLVert *t_corner(const TLFrame *f, unsigned vi) { return &f->verts[vi < (unsigned)f->nverts ? vi : 0]; }
static void t_car_normals(const TLFrame *f, float *out)
{
    static unsigned *tri_v, *corner_next, *head;   /* (kept from frame to frame) */
    static float *fnorm;
    static int room_tris, room_hash;
    memset(out, 0, (size_t)(f->nverts + 4) * 4 * sizeof(float));
    if (t_lens[2] <= 0) return;
    int ntris = 0;
    for (int b = 0; b < f->nbatches; ++b)
        if (t_car_smoothed(&f->batches[b])) ntris += (int)f->batches[b].count / 3;
    if (!ntris) return;
    if (ntris > room_tris) {
        room_tris = ntris * 2;
        tri_v = realloc(tri_v, (size_t)room_tris * 3 * sizeof *tri_v);
        corner_next = realloc(corner_next, (size_t)room_tris * 3 * sizeof *corner_next);
        fnorm = realloc(fnorm, (size_t)room_tris * 6 * sizeof *fnorm);   /* weighted, then unit */
        if (!tri_v || !corner_next || !fnorm) { room_tris = 0; return; }
    }
    int hash = 1;
    while (hash < ntris * 6) hash <<= 1;
    if (hash > room_hash) {
        room_hash = hash;
        head = realloc(head, (size_t)hash * sizeof *head);
        if (!head) { room_hash = 0; return; }
    }
    memset(head, 0xff, (size_t)hash * sizeof *head);
    const unsigned mask = (unsigned)hash - 1, none = 0xffffffffu;
    int t = 0;
    for (int b = 0; b < f->nbatches; ++b) {
        const TLBatch *bt = &f->batches[b];
        if (!t_car_smoothed(bt)) continue;
        for (unsigned k = 0; k + 2 < bt->count; k += 3, ++t) {
            float p[3][3];
            for (int j = 0; j < 3; ++j) {
                const TLVert *v = t_corner(f, tri_v[t * 3 + j] = f->idx[bt->first + k + j]);
                float w = fabsf(v->rhw) > 1e-8f ? 1.0f / v->rhw : 1.0f;
                p[j][0] = (v->x - t_lens[0]) / t_lens[2] * w;
                p[j][1] = -(v->y - t_lens[1]) / t_lens[2] * w;
                p[j][2] = -w;
            }
            float a[3] = { p[1][0] - p[0][0], p[1][1] - p[0][1], p[1][2] - p[0][2] };
            float c[3] = { p[2][0] - p[0][0], p[2][1] - p[0][1], p[2][2] - p[0][2] };
            float n[3] = { a[1] * c[2] - a[2] * c[1], a[2] * c[0] - a[0] * c[2], a[0] * c[1] - a[1] * c[0] };
            if (n[0] * p[0][0] + n[1] * p[0][1] + n[2] * p[0][2] > 0) n[0] = -n[0], n[1] = -n[1], n[2] = -n[2];   /* towards the camera */
            float l = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            for (int j = 0; j < 3; ++j) fnorm[t * 6 + j] = n[j], fnorm[t * 6 + 3 + j] = l > 0 ? n[j] / l : 0;
            for (int j = 0; j < 3; ++j) {   /* the corner into its point's list */
                const TLVert *v = t_corner(f, tri_v[t * 3 + j]);
                unsigned bits[3];
                memcpy(&bits[0], &v->x, 4); memcpy(&bits[1], &v->y, 4); memcpy(&bits[2], &v->rhw, 4);
                unsigned s = ((bits[0] * 73856093u) ^ (bits[1] * 19349663u) ^ (bits[2] * 83492791u)) & mask;
                while (head[s] != none) {
                    const TLVert *o = t_corner(f, tri_v[head[s]]);
                    if (o->x == v->x && o->y == v->y && o->rhw == v->rhw) break;
                    s = (s + 1) & mask;
                }
                corner_next[t * 3 + j] = head[s];
                head[s] = (unsigned)(t * 3 + j);
            }
        }
    }
    for (int s = 0; s < hash; ++s)
        for (unsigned c = head[s]; c != none; c = corner_next[c]) {
            const float *own = &fnorm[(c / 3) * 6 + 3];
            float sum[3] = { 0, 0, 0 };
            for (unsigned o = head[s]; o != none; o = corner_next[o]) {
                const float *on = &fnorm[(o / 3) * 6];
                if (own[0] * on[3] + own[1] * on[4] + own[2] * on[5] < 0.34f) continue;   /* (cos 70 degrees; at 50 the
                   models, some 350 points a car, still showed their faces in the reflection: Sergi, 2026-12-11) */
                sum[0] += on[0]; sum[1] += on[1]; sum[2] += on[2];
            }
            float l = sqrtf(sum[0] * sum[0] + sum[1] * sum[1] + sum[2] * sum[2]);
            if (l <= 0) continue;
            float *n = &out[tri_v[c] * 4];
            n[0] = sum[0] / l; n[1] = sum[1] / l; n[2] = sum[2] / l; n[3] = 1.0f;
        }
}

/* A polygon drawn a second time over itself, with the depth test EQUAL: the game lays the cars'
   chrome on them so (its PLAYERCAR_ShowChrome and OTHERCARS_ShowChrome: every polygon of the car
   again, a dark map of glints blended a third in, on the same corners float for float: 307 of 307
   triangles in Sergi's F9, Mexico, 2026-12-11), as it does with some of Hollywood. EQUAL holds only
   where the second depth is the first one bit for bit, and each polygon's is moved by its place in
   the frame (tl.vert's pc.order), by its blending (TL_NEARER) and by its pipeline's depth bias.
   With its own of these the second pass was a hair off its first one and came through here and
   there, as the rounding fell: one triangle of a rear window darker than the rest, the back of a
   car going dark and back as it went (Sergi, 2026-12-11 and 12, with all of our options off too).
   So each of its triangles is drawn with what its first pass had: the last polygon before it on
   the same three corners that wrote the depth.
   A run: the triangles in a row of one second pass with the same first one */
typedef struct { unsigned first, count; int base; } TRun;
static TRun *t_run;
static int *t_run_of;      /* each batch's first run; the next one's is its end */
static int t_seconds;      /* 0: the frame has no second pass */
static int t_is_second(const TLBatch *b)
{
    return b->flags != TL_CLEAR_Z && !(b->flags & TL_CASTER_ONLY) && (b->key & TL_KEY_ZTEST) && ((b->key >> 11) & 15) == 3;   /* D3DCMP_EQUAL */
}
/* The game's chrome is a textured SRCALPHA/INVSRCALPHA pass with depth EQUAL.
   The car tag is on the underlying polygon. Keep unmatched triangles, glass layers
   and the scenery's own EQUAL passes (Hollywood). */
static int t_legacy_chrome(const TLBatch *overlay, const TLBatch *base)
{
    return overlay != base && (base->flags & TL_CAR) &&
           (overlay->flags & TL_TEXTURED) && (overlay->key & TL_KEY_BLEND) &&
           ((overlay->key >> 1) & 15) == 5 && ((overlay->key >> 5) & 15) == 6;
}
/* a triangle's three corners (x, y, rhw as they are), in one order whichever it gives them in */
static void t_tri_key(const TLFrame *f, unsigned first, unsigned k[9])
{
    for (int j = 0; j < 3; ++j) {
        const TLVert *v = t_corner(f, f->idx[first + j]);
        memcpy(&k[j * 3], &v->x, 4); memcpy(&k[j * 3 + 1], &v->y, 4); memcpy(&k[j * 3 + 2], &v->rhw, 4);
    }
    for (int a = 0; a < 2; ++a)
        for (int b = a + 1; b < 3; ++b)
            if (memcmp(&k[a * 3], &k[b * 3], 12) > 0) {
                unsigned t[3];
                memcpy(t, &k[a * 3], 12); memcpy(&k[a * 3], &k[b * 3], 12); memcpy(&k[b * 3], t, 12);
            }
}
static void t_second_passes(const TLFrame *f)
{
    static unsigned *slot_first;   /* (kept from frame to frame) */
    static int *slot_batch;
    static int room_hash, room_runs, room_batches;
    t_seconds = 0;
    int last = -1, ntris = 0;
    for (int b = 0; b < f->nbatches; ++b)
        if (t_is_second(&f->batches[b])) last = b;
    if (last < 0) return;
    for (int b = 0; b <= last; ++b) ntris += (int)f->batches[b].count / 3;
    if (f->nbatches + 1 > room_batches) {
        room_batches = (f->nbatches + 1) * 2;
        t_run_of = realloc(t_run_of, (size_t)room_batches * sizeof *t_run_of);
        if (!t_run_of) { room_batches = 0; return; }
    }
    if (ntris + 1 > room_runs) {
        room_runs = (ntris + 1) * 2;
        t_run = realloc(t_run, (size_t)room_runs * sizeof *t_run);
        if (!t_run) { room_runs = 0; return; }
    }
    int hash = 1024;
    while (hash < ntris * 2) hash <<= 1;
    if (hash > room_hash) {
        room_hash = hash;
        slot_first = realloc(slot_first, (size_t)hash * sizeof *slot_first);
        slot_batch = realloc(slot_batch, (size_t)hash * sizeof *slot_batch);
        if (!slot_first || !slot_batch) { room_hash = 0; return; }
    }
    memset(slot_batch, 0xff, (size_t)hash * sizeof *slot_batch);
    const unsigned mask = (unsigned)hash - 1;
    int runs = 0;
    for (int b = 0; b <= f->nbatches; ++b) {
        t_run_of[b] = runs;
        if (b > last) continue;
        const TLBatch *bt = &f->batches[b];
        if (bt->flags == TL_CLEAR_Z) { memset(slot_batch, 0xff, (size_t)hash * sizeof *slot_batch); continue; }   /* nothing before it is in the depth */
        const int second = t_is_second(bt);
        if (!second && (!(bt->key & TL_KEY_ZTEST) || !(bt->key & TL_KEY_ZWRITE) || (bt->flags & TL_CASTER_ONLY))) continue;
        for (unsigned k = 0; k + 2 < bt->count; k += 3) {
            unsigned key[9], other[9];
            t_tri_key(f, bt->first + k, key);
            unsigned s = 0;
            for (int j = 0; j < 9; ++j) s = (s ^ key[j]) * 16777619u;
            for (s &= mask; slot_batch[s] >= 0; s = (s + 1) & mask) {
                t_tri_key(f, slot_first[s], other);
                if (!memcmp(key, other, sizeof key)) break;
            }
            if (!second) { slot_first[s] = bt->first + k; slot_batch[s] = b; continue; }
            const int base = slot_batch[s] >= 0 ? slot_batch[s] : b;   /* (none: as itself) */
            TRun *r = runs > t_run_of[b] ? &t_run[runs - 1] : NULL;
            if (r && r->base == base) r->count += 3;
            else { t_run[runs].first = bt->first + k; t_run[runs].count = 3; t_run[runs].base = base; ++runs; }
        }
    }
    t_seconds = 1;
}

/* What casts a shadow: what has the depth test and is solid, which the game also draws with
   its blending on when it writes the depth (the cars: their paint is blended, alpha 255) */
static int t_casts(unsigned key)
{
    return (key & TL_KEY_ZTEST) && (!(key & TL_KEY_BLEND) || (key & TL_KEY_ZWRITE));
}

/* What takes the shadows: those, and what is laid over them with an alpha blend (the road's
   marks, the shadows the game draws); not light added on (dst ONE) or a colour multiplied in */
static int t_sunlit(unsigned key)
{
    if (!(key & TL_KEY_ZTEST)) return 0;
    if (!(key & TL_KEY_BLEND)) return 1;
    unsigned src = (key >> 1) & 15, dst = (key >> 5) & 15;   /* D3DBLEND */
    return (key & TL_KEY_ZWRITE) || (src == 5 && dst == 6);   /* SRCALPHA, INVSRCALPHA */
}
/* Fit orthographic maps to the camera, including the casters towards the sun. */
static int t_sun_frame(float vw, float vh, float vx0, float vy0)
{
    if (t_sun_strength <= 0 || !(t_sun_on || t_shadows_on) || t_lens[2] <= 0 || !t_sun_ptr) return 0;
    float L[3];
    for (int i = 0; i < 3; ++i) L[i] = t_sun_dir[0] * t_axes[i] + t_sun_dir[1] * t_axes[3 + i] + t_sun_dir[2] * t_axes[6 + i];
    float ll = sqrtf(L[0] * L[0] + L[1] * L[1] + L[2] * L[2]);
    if (ll < 0.5f) return 0;                     /* (no camera yet) */
    for (int i = 0; i < 3; ++i) L[i] /= ll;
    /* the map's x and y: across the sun, from the world's x (the same in the world as the camera turns) */
    const float *wx = t_axes;
    float X[3] = { wx[1] * L[2] - wx[2] * L[1], wx[2] * L[0] - wx[0] * L[2], wx[0] * L[1] - wx[1] * L[0] };
    float xl = sqrtf(X[0] * X[0] + X[1] * X[1] + X[2] * X[2]);
    if (xl < 1e-3f) { X[0] = 1; X[1] = X[2] = 0; xl = 1; }
    for (int i = 0; i < 3; ++i) X[i] /= xl;
    float Y[3] = { L[1] * X[2] - L[2] * X[1], L[2] * X[0] - L[0] * X[2], L[0] * X[1] - L[1] * X[0] };
    t_sun_ptr->sun[0] = L[0]; t_sun_ptr->sun[1] = L[1]; t_sun_ptr->sun[2] = L[2];
    t_sun_ptr->sun[3] = t_sun_strength;
    t_sun_ptr->sky[0] = t_sky_light;
    t_sun_ptr->sky[1] = (float)t_hdr_wanted;      /* HDR LIGHTING: a stronger sun (tl.frag) */
    t_sun_ptr->env[0] = (float)t_env_had;         /* the cars' mirror has the world (tl.frag) */
    t_sun_ptr->params[0] = 1.0f / (float)t_shadow_size;
    t_sun_ptr->params[1] = (float)t_sun_on;      /* SUN: warmer, a little stronger where it falls (tl.frag) */
    t_sun_ptr->params[2] = (float)t_shadows_on;  /* SUN SHADOWS: the maps are drawn and read */
    t_sun_ptr->params[3] = TL_CASTER_RANGE;
    /* Fit each full frustum from the eye so adjacent maps overlap throughout the blend. */
    static const float ranges[T_CASCADES][2] = { {13, 20}, {52, 80}, {200, TL_SHADOW_RANGE} };
    for (int k = 0; k < T_CASCADES; ++k) {
        float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
        for (int zi = 0; zi < 2; ++zi)
            for (int c = 0; c < 4; ++c) {
                float z = zi ? ranges[k][1] : 0.0f;
                float sx = vx0 + ((c & 1) ? vw : 0.0f), sy = vy0 + ((c & 2) ? vh : 0.0f);
                float p[3] = { (sx - t_lens[0]) / t_lens[2] * z, -(sy - t_lens[1]) / t_lens[2] * z, -z };
                float l[3] = { p[0] * X[0] + p[1] * X[1] + p[2] * X[2], p[0] * Y[0] + p[1] * Y[1] + p[2] * Y[2],
                               p[0] * L[0] + p[1] * L[1] + p[2] * L[2] };
                for (int i = 0; i < 3; ++i) { if (l[i] < lo[i]) lo[i] = l[i]; if (l[i] > hi[i]) hi[i] = l[i]; }
            }
        /* square, and on whole texels: it does not shimmer as the camera moves */
        float size = hi[0] - lo[0] > hi[1] - lo[1] ? hi[0] - lo[0] : hi[1] - lo[1];
        size *= 1.02f;  /* leave room for texel snapping, the normal offset and PCF */
        float texel = size / (float)t_shadow_size;
        float cx = floorf((lo[0] + hi[0]) * 0.5f / texel) * texel, cy = floorf((lo[1] + hi[1]) * 0.5f / texel) * texel;
        float zmin = lo[2] - 4.0f, zmax = hi[2] + 400.0f, zr = zmax - zmin;   /* (what stands up to 400 nearer the sun) */
        float *m = t_sun_ptr->shadow[k];        /* column-major: view space to the map (x, y -1..1, z 0..1) */
        for (int i = 0; i < 3; ++i) {
            m[i * 4 + 0] = X[i] * 2.0f / size;
            m[i * 4 + 1] = Y[i] * 2.0f / size;
            m[i * 4 + 2] = L[i] / zr;
            m[i * 4 + 3] = 0;
        }
        m[12] = -cx * 2.0f / size;
        m[13] = -cy * 2.0f / size;
        m[14] = -zmin / zr;
        m[15] = 1;
        t_sun_ptr->cascade[k][0] = 1.5f * texel;
        t_sun_ptr->cascade[k][1] = 1.5f * texel / zr;
        t_sun_ptr->cascade[k][2] = ranges[k][0];
        t_sun_ptr->cascade[k][3] = ranges[k][1];
    }
    return 1;
}

/* One triangle over the whole target (compose.vert) and a shader of the composition's, nothing
   tested; blended by the fragment's alpha or not */
static VkPipeline t_fullscreen(VkRenderPass pass, VkShaderModule fs, VkSampleCountFlagBits samples, int blend)   /* blend 2: multiplied */
{
    VkPipelineShaderStageCreateInfo st[2] = { { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO },
                                              { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO } };
    st[0].stage = VK_SHADER_STAGE_VERTEX_BIT; st[0].module = t_compose_vs; st[0].pName = "main";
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
    ms.rasterizationSamples = samples;
    VkPipelineDepthStencilStateCreateInfo ds = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
    VkPipelineColorBlendAttachmentState cb = { 0 };
    cb.colorWriteMask = 0xf;
    if (blend == 2) {
        cb.blendEnable = VK_TRUE;
        cb.srcColorBlendFactor = VK_BLEND_FACTOR_DST_COLOR;
        cb.dstColorBlendFactor = VK_BLEND_FACTOR_ZERO;
        cb.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
        cb.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        cb.colorBlendOp = cb.alphaBlendOp = VK_BLEND_OP_ADD;
    } else if (blend) {
        cb.blendEnable = VK_TRUE;
        cb.srcColorBlendFactor = cb.srcAlphaBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        cb.dstColorBlendFactor = cb.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        cb.colorBlendOp = cb.alphaBlendOp = VK_BLEND_OP_ADD;
    }
    VkPipelineColorBlendStateCreateInfo cbs = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
    cbs.attachmentCount = 1; cbs.pAttachments = &cb;
    VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dsi = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
    dsi.dynamicStateCount = 2; dsi.pDynamicStates = dyn;
    VkGraphicsPipelineCreateInfo gp = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
    gp.stageCount = 2; gp.pStages = st;
    gp.pVertexInputState = &vi; gp.pInputAssemblyState = &ia; gp.pViewportState = &vp;
    gp.pRasterizationState = &rs; gp.pMultisampleState = &ms; gp.pDepthStencilState = &ds;
    gp.pColorBlendState = &cbs; gp.pDynamicState = &dsi;
    gp.layout = t_post_layout; gp.renderPass = pass;
    VkPipeline pipe = VK_NULL_HANDLE;
    if (t_vkCreateGraphicsPipelines(g_dev, g_pcache, 1, &gp, NULL, &pipe) != VK_SUCCESS) return VK_NULL_HANDLE;
    return pipe;
}

/* The composition's (in t_pass, so that it goes in the same pass as the HUD's polygons after it),
   and BLOOM's */
static VkPipeline t_compose_pipeline(void)
{
    if (t_compose_pipe || t_compose_bad) return t_compose_pipe;
    if (!t_bloom_pipe) t_bloom_pipe = t_fullscreen(t_quarter_pass, t_bloom_fs, VK_SAMPLE_COUNT_1_BIT, 0);
    if (!t_measure_pipe) t_measure_pipe = t_fullscreen(t_exposure_pass, t_bloom_fs, VK_SAMPLE_COUNT_1_BIT, 1);
    if (!t_ao_pipe) t_ao_pipe = t_fullscreen(t_ao_pass, t_ao_fs, VK_SAMPLE_COUNT_1_BIT, 0);
    t_depth_pipe = t_fullscreen(t_far_pass, t_samples != VK_SAMPLE_COUNT_1_BIT ? t_depth_ms_fs : t_depth_fs, VK_SAMPLE_COUNT_1_BIT, 0);
    t_apply_pipe = t_fullscreen(t_apply_pass, t_apply_fs, VK_SAMPLE_COUNT_1_BIT, 2);
    t_compose_pipe = t_fullscreen(t_pass, t_compose_fs, t_samples, 0);
    if (!t_compose_pipe || !t_bloom_pipe || !t_measure_pipe || !t_ao_pipe || !t_depth_pipe || !t_apply_pipe) {
        LOG("vk tl: the composition's pipelines failed");
        t_compose_bad = 1;
        t_compose_pipe = VK_NULL_HANDLE;
    }
    return t_compose_pipe;
}

/* The cars' mirror: its layout set once, grey till the first 3D is in it (outside a pass) */
static void t_env_start(void)
{
    if (t_env_made || !t_env) return;
    t_barrier(t_env, 0, T_ENV_LEVELS, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkClearColorValue grey = { { 0.5f, 0.5f, 0.5f, 1.0f } };
    VkImageSubresourceRange all = { VK_IMAGE_ASPECT_COLOR_BIT, 0, T_ENV_LEVELS, 0, 1 };
    vkCmdClearColorImage(g_cmd, t_env, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &grey, 1, &all);
    t_barrier(t_env, 0, T_ENV_LEVELS, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    t_env_made = 1;
}
/* ... and this frame's 3D put in it, from t_color (w x h, a colour attachment, and left one), for
   the next frame's cars */
static void t_env_take(int w, int h)
{
    if (!t_env_made) return;
    t_barrier(t_color.img, 0, 1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    t_barrier(t_env, 0, T_ENV_LEVELS, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    t_blit(t_color.img, 0, 0, 0, w, h, t_env, 0, 0, 0, T_ENV_W, T_ENV_H);
    for (uint32_t l = 1; l < T_ENV_LEVELS; ++l) {
        t_barrier(t_env, l - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        t_blit(t_env, l - 1, 0, 0, T_ENV_W >> (l - 1), T_ENV_H >> (l - 1), t_env, l, 0, 0, T_ENV_W >> l, T_ENV_H >> l);
    }
    t_barrier(t_env, 0, T_ENV_LEVELS - 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    t_barrier(t_env, T_ENV_LEVELS - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    t_barrier(t_color.img, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
}

/* BLOOM and HDR LIGHTING's exposure, from t_color (read now): it reduced into t_bloom_a, blurred
   across into t_bloom_b and down into t_bloom_a again, and its average brightness into t_exposure,
   eased. Without them, t_bloom_a and t_exposure are only made readable (compose.frag has them) */
static void t_post_draw(VkFramebuffer fb, VkRenderPass pass, int w, int h, VkPipeline pipe, VkDescriptorSet set,
                        const TPostPush *pp)
{
    VkRenderPassBeginInfo rb = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
    rb.renderPass = pass;
    rb.framebuffer = fb;
    rb.renderArea.extent.width = (uint32_t)w; rb.renderArea.extent.height = (uint32_t)h;
    t_vkCmdBeginRenderPass(g_cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport v = { 0.0f, 0.0f, (float)w, (float)h, 0.0f, 1.0f };
    t_vkCmdSetViewport(g_cmd, 0, 1, &v);
    t_vkCmdSetScissor(g_cmd, 0, 1, &rb.renderArea);
    t_vkCmdBindPipeline(g_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    t_vkCmdBindDescriptorSets(g_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, t_post_layout, 0, 1, &set, 0, NULL);
    t_vkCmdPushConstants(g_cmd, t_post_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof *pp, pp);
    t_vkCmdDraw(g_cmd, 3, 1, 0, 0);
    t_vkCmdEndRenderPass(g_cmd);
}
static void t_bloom_draw(VkFramebuffer fb, VkRenderPass pass, int w, int h, VkPipeline pipe, VkDescriptorSet set,
                         float tw, float th, float mode, float w4)
{
    TPostPush bp = { { tw, th, mode, w4 }, { 0 }, { 0 } };
    t_post_draw(fb, pass, w, h, pipe, set, &bp);
}
/* AMBIENT OCCLUSION, from the depth (t_pass just ended): it as distances into t_far, the occlusion
   from them into t_ao, and that multiplied into t_color. vx0.. vh: the part of the game's frame the
   target shows */
static void t_occlusion(float vx0, float vy0, float vw, float vh)
{
    VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
    b.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = t_depth.img;
    b.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT; b.subresourceRange.levelCount = 1; b.subresourceRange.layerCount = 1;
    vkCmdPipelineBarrier(g_cmd, VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    /* (Sega Rally 2 Native's: a radius of 1.5 to 6 of its units, 0.85 of the strength, 12% of the
       picture's height at most on the screen. Here 3 m, the game's units) */
    TPostPush ap = { { t_lens[0], t_lens[1], t_lens[2], 0.0f },
                     { vx0, vy0, vw / (float)t_w, vh / (float)t_h },
                     { 3.0f, 0.85f, 0.12f * (float)t_h, 0.0f } };
    t_barrier(t_far.img, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    t_bloom_draw(t_fb_far, t_far_pass, t_w, t_h, t_depth_pipe, t_post_sets[3], 0, 0, 0, 0);
    t_barrier(t_far.img, 0, 1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    t_barrier(t_ao.img, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    t_post_draw(t_fb_ao, t_ao_pass, t_hw, t_hh, t_ao_pipe, t_post_sets[4], &ap);
    t_barrier(t_ao.img, 0, 1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    t_post_draw(t_fb_apply, t_apply_pass, t_w, t_h, t_apply_pipe, t_post_sets[5], &ap);
}

static void t_bloom(int on, int lit)
{
    /* A change from the dark car selection screen to the grid is a cut. Meter the first
       sunlit frame immediately, then keep the normal adaptation while driving. */
    static int was_lit;
    const int grid = lit && !was_lit;
    was_lit = lit && on;
    if (!t_exposure_made) {                 /* a typical scene's to begin with: exposure 1 */
        t_barrier(t_exposure.img, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkClearColorValue start = { { logf(0.17f), 0.0f, 0.0f, 0.0f } };
        VkImageSubresourceRange one = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        vkCmdClearColorImage(g_cmd, t_exposure.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &start, 1, &one);
        t_barrier(t_exposure.img, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        t_exposure_made = 1;
    }
    if (!on) {
        t_barrier(t_bloom_a.img, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        return;
    }
    const float qx = 1.0f / (float)t_qw, qy = 1.0f / (float)t_qh;
    t_barrier(t_bloom_a.img, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    t_bloom_draw(t_fb_bloom_a, t_quarter_pass, t_qw, t_qh, t_bloom_pipe, t_post_sets[0],
                 1.0f / (float)t_w, 1.0f / (float)t_h, 0.0f, 0.0f);
    t_barrier(t_bloom_a.img, 0, 1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    t_barrier(t_bloom_b.img, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    t_bloom_draw(t_fb_bloom_b, t_quarter_pass, t_qw, t_qh, t_bloom_pipe, t_post_sets[1], qx, qy, 1.0f, 3.0f);
    t_barrier(t_bloom_b.img, 0, 1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    t_barrier(t_bloom_a.img, 0, 1, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    t_bloom_draw(t_fb_bloom_a, t_quarter_pass, t_qw, t_qh, t_bloom_pipe, t_post_sets[2], qx, qy, 2.0f, 3.0f);
    t_barrier(t_bloom_a.img, 0, 1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    /* the exposure: towards this frame's by as much as 0.6 s takes it (Sega Rally 2 Native's ease) */
    double now = now_seconds(), dt = t_exposure_at > 0 ? now - t_exposure_at : 1.0;
    t_exposure_at = now;
    if (dt > 0.25) dt = 0.25;
    t_barrier(t_exposure.img, 0, 1, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    t_bloom_draw(t_fb_exposure, t_exposure_pass, 1, 1, t_measure_pipe, t_post_sets[1], qx, qy, 3.0f,
                 grid ? 1.0f : (float)(1.0 - exp(-dt / 0.6)));
    t_barrier(t_exposure.img, 0, 1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}

static void t_destroy_targets(void)
{
    TImage *all[9] = { &t_color, &t_color_ms, &t_depth, &t_post, &t_post_ms, &t_bloom_a, &t_bloom_b, &t_far, &t_ao };
    VkFramebuffer *fbs[7] = { &t_fb, &t_fb_post, &t_fb_bloom_a, &t_fb_bloom_b, &t_fb_far, &t_fb_ao, &t_fb_apply };
    for (int i = 0; i < 7; ++i) {
        if (*fbs[i]) t_vkDestroyFramebuffer(g_dev, *fbs[i], NULL);
        *fbs[i] = VK_NULL_HANDLE;
    }
    for (int i = 0; i < 9; ++i) {
        if (all[i]->view) t_vkDestroyImageView(g_dev, all[i]->view, NULL);
        if (all[i]->img) vkDestroyImage(g_dev, all[i]->img, NULL);
        if (all[i]->mem) vkFreeMemory(g_dev, all[i]->mem, NULL);
        memset(all[i], 0, sizeof *all[i]);
    }
    t_w = t_h = t_color_valid = 0;
}

/* The composition's sets: compose.frag's (t_color, the bloom, the exposure), and bloom.frag's
   from t_bloom_a and from t_bloom_b (their own images: what they draw into is in another) */
static void t_write_post_sets(void)
{
    VkImageView first[T_POST_SETS] = { t_color.view, t_bloom_a.view, t_bloom_b.view, t_depth.view, t_far.view, t_far.view };
    for (int s = 0; s < T_POST_SETS; ++s) {
        VkSampler at = s >= 3 ? t_near_sampler : t_post_sampler;   /* (the depth and the distances: as they are) */
        VkDescriptorImageInfo dii[3] = { { at, first[s], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
                                         { at, s == 5 ? t_ao.view : t_bloom_a.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
                                         { t_post_sampler, t_exposure.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } };
        VkWriteDescriptorSet wr = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
        wr.dstSet = t_post_sets[s];
        wr.descriptorCount = 3;
        wr.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        wr.pImageInfo = dii;
        t_vkUpdateDescriptorSets(g_dev, 1, &wr, 0, NULL);
    }
}

/* The images the frame is drawn in, w x h */
static int t_ensure_targets(int w, int h)
{
    if (t_fb && t_w == w && t_h == h) return 1;
    vkDeviceWaitIdle(g_dev);
    t_destroy_targets();
    t_w = w; t_h = h;
    t_qw = (w + 3) / 4; t_qh = (h + 3) / 4;
    t_hw = (w + 1) / 2; t_hh = (h + 1) / 2;
    const int ms = t_samples != VK_SAMPLE_COUNT_1_BIT;
    const VkImageUsageFlags quarter = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    if (!t_target(&t_color, t_format, VK_IMAGE_ASPECT_COLOR_BIT, VK_SAMPLE_COUNT_1_BIT,
                  VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT) ||
        (ms && !t_target(&t_color_ms, t_format, VK_IMAGE_ASPECT_COLOR_BIT, t_samples, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)) ||
        !t_target(&t_post, t_format, VK_IMAGE_ASPECT_COLOR_BIT, VK_SAMPLE_COUNT_1_BIT,
                  VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT) ||
        (ms && !t_target(&t_post_ms, t_format, VK_IMAGE_ASPECT_COLOR_BIT, t_samples, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)) ||
        !t_target(&t_depth, VK_FORMAT_D32_SFLOAT, VK_IMAGE_ASPECT_DEPTH_BIT, t_samples,
                  VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT) ||
        !t_sized(&t_bloom_a, VK_FORMAT_R16G16B16A16_SFLOAT, t_qw, t_qh, quarter) ||
        !t_sized(&t_bloom_b, VK_FORMAT_R16G16B16A16_SFLOAT, t_qw, t_qh, quarter) ||
        !t_sized(&t_far, VK_FORMAT_R32_SFLOAT, w, h, quarter) ||
        !t_sized(&t_ao, VK_FORMAT_R8_UNORM, t_hw, t_hh, quarter)) {
        LOG("vk tl: no memory for %dx%d, MSAA %dx", w, h, (int)t_samples);
        t_destroy_targets();
        return 0;
    }
    VkImageView at[3] = { ms ? t_color_ms.view : t_color.view, t_depth.view, t_color.view };
    VkFramebufferCreateInfo fci = { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
    fci.renderPass = t_pass;
    fci.attachmentCount = ms ? 3 : 2; fci.pAttachments = at;
    fci.width = w; fci.height = h; fci.layers = 1;
    if (t_vkCreateFramebuffer(g_dev, &fci, NULL, &t_fb) != VK_SUCCESS) { t_destroy_targets(); return 0; }
    /* the composition's: the same pass, into t_post (with MSAA, resolved into it) */
    at[0] = ms ? t_post_ms.view : t_post.view;
    at[2] = t_post.view;
    if (t_vkCreateFramebuffer(g_dev, &fci, NULL, &t_fb_post) != VK_SUCCESS) t_fb_post = VK_NULL_HANDLE;
    fci.renderPass = t_quarter_pass;
    fci.attachmentCount = 1;
    fci.width = (uint32_t)t_qw; fci.height = (uint32_t)t_qh;
    fci.pAttachments = &t_bloom_a.view;
    if (t_vkCreateFramebuffer(g_dev, &fci, NULL, &t_fb_bloom_a) != VK_SUCCESS) t_fb_bloom_a = VK_NULL_HANDLE;
    fci.pAttachments = &t_bloom_b.view;
    if (t_vkCreateFramebuffer(g_dev, &fci, NULL, &t_fb_bloom_b) != VK_SUCCESS) t_fb_bloom_b = VK_NULL_HANDLE;
    fci.renderPass = t_ao_pass;
    fci.width = (uint32_t)t_hw; fci.height = (uint32_t)t_hh;
    fci.pAttachments = &t_ao.view;
    if (t_vkCreateFramebuffer(g_dev, &fci, NULL, &t_fb_ao) != VK_SUCCESS) t_fb_ao = VK_NULL_HANDLE;
    fci.renderPass = t_far_pass;
    fci.width = (uint32_t)w; fci.height = (uint32_t)h;
    fci.pAttachments = &t_far.view;
    if (t_vkCreateFramebuffer(g_dev, &fci, NULL, &t_fb_far) != VK_SUCCESS) t_fb_far = VK_NULL_HANDLE;
    fci.renderPass = t_apply_pass;
    fci.pAttachments = &t_color.view;
    if (t_vkCreateFramebuffer(g_dev, &fci, NULL, &t_fb_apply) != VK_SUCCESS) t_fb_apply = VK_NULL_HANDLE;
    t_write_post_sets();
    LOG("vk tl: 3D drawn at %dx%d (scale %.2f), MSAA %dx%s", w, h, (double)t_supersample, (int)t_samples,
        t_format == VK_FORMAT_R16G16B16A16_SFLOAT ? ", half floats" : "");
    return 1;
}

void vkp_set_msaa(int samples) { t_msaa_wanted = samples < 1 ? 1 : samples > 8 ? 8 : samples; }
void vkp_set_fxaa(int on) { t_fxaa_wanted = on; }
void vkp_set_sharpen(float amount, float lod_bias)
{
    t_sharpen_wanted = amount < 0 ? 0 : amount > 1 ? 1 : amount;
    t_lod_bias_wanted = lod_bias < -2 ? -2 : lod_bias > 0 ? 0 : lod_bias;
}
void vkp_set_post(int hdr, float bloom, int ao)
{
    t_hdr_wanted = hdr; t_bloom_wanted = bloom < 0 ? 0 : bloom; t_ao_wanted = ao;
}
void vkp_set_supersample(float factor) { t_supersample = factor < 0.5f ? 0.5f : factor > 4.0f ? 4.0f : factor; }
void vkp_set_view(float x0, float y0, float x1, float y1) { t_view[0] = x0; t_view[1] = y0; t_view[2] = x1; t_view[3] = y1; }
void vkp_set_lens(float cx, float cy, float f) { t_lens[0] = cx; t_lens[1] = cy; t_lens[2] = f; }
void vkp_set_world(const float axes[9]) { memcpy(t_axes, axes, sizeof t_axes); }
/* t_sun_dir: the track's sun, or where vkp_set_sun puts it */
static void t_sun_aim(void)
{
    const float *place = t_track_sun[0] >= 0 ? t_track_sun : t_sun_place;
    float a = place[0] * 3.14159265f / 180.0f, e = place[1] * 3.14159265f / 180.0f;
    t_sun_dir[0] = cosf(e) * cosf(a); t_sun_dir[1] = cosf(e) * sinf(a); t_sun_dir[2] = sinf(e);
}
void vkp_set_sun(int sun, int shadows, float strength, float azimuth, float elevation, float sky)
{
    t_sun_on = sun; t_shadows_on = shadows;
    t_sun_strength = strength < 0 ? 0 : strength > 1 ? 1 : strength;
    t_sky_light = sky < 0 ? 0 : sky > 1 ? 1 : sky;
    t_sun_place[0] = azimuth; t_sun_place[1] = elevation;
    t_sun_aim();
}
void vkp_set_track_sun(float azimuth, float elevation)
{
    t_track_sun[0] = azimuth; t_track_sun[1] = elevation;
    t_sun_aim();
}
int vkp_sun_now(float out[44])
{
    if (!t_sun_ptr) return 0;
    /* Preserve F9's SUN1 record: the nearest and outermost maps and their biases. */
    memcpy(out, t_sun_ptr->shadow[0], 16 * sizeof(float));
    memcpy(out + 16, t_sun_ptr->shadow[T_CASCADES - 1], 16 * sizeof(float));
    memcpy(out + 32, t_sun_ptr->sun, 4 * sizeof(float));
    memcpy(out + 36, t_sun_ptr->params, 4 * sizeof(float));
    memcpy(out + 40, t_sun_ptr->cascade[0], 2 * sizeof(float));
    memcpy(out + 42, t_sun_ptr->cascade[T_CASCADES - 1], 2 * sizeof(float));
    return 1;
}
void vkp_set_aniso(int taps) { t_aniso_wanted = taps < 0 ? 0 : taps > 16 ? 16 : taps; }

/* What changed while running: the textures' samplers, or for the samples or the format the
   pass, its pipelines and its images again (between frames: the last one is waited for) */
static int t_apply_pending(void)
{
    if (t_aniso != t_aniso_wanted || t_lod_bias != t_lod_bias_wanted) t_make_samplers();
    VkSampleCountFlagBits want = t_msaa_level(t_msaa_wanted);
    VkFormat format = t_hdr_wanted || t_bloom_wanted > 0 ? VK_FORMAT_R16G16B16A16_SFLOAT : g_swap_format;
    if (want == t_samples && format == t_format && t_pass) return 1;
    vkDeviceWaitIdle(g_dev);
    t_destroy_targets();
    for (int i = 0; i < t_npipes; ++i) t_vkDestroyPipeline(g_dev, t_pipe[i], NULL);
    t_npipes = 0;
    VkPipeline *made[3] = { &t_compose_pipe, &t_depth_pipe, &t_apply_pipe };   /* (of t_pass, t_samples or t_format) */
    for (int i = 0; i < 3; ++i) {
        if (*made[i]) t_vkDestroyPipeline(g_dev, *made[i], NULL);
        *made[i] = VK_NULL_HANDLE;
    }
    t_compose_bad = 0;
    if (t_pass) t_vkDestroyRenderPass(g_dev, t_pass, NULL);
    if (t_apply_pass) t_vkDestroyRenderPass(g_dev, t_apply_pass, NULL);
    t_samples = want;
    t_format = format;
    return t_make_pass();
}

/* g_pic, for the polygon that draws it under the others */
static void t_page(void)
{
    if (t_page_view && t_page_of == g_pic_made) return;
    if (t_page_view) t_vkDestroyImageView(g_dev, t_page_view, NULL);      /* (its image is gone already) */
    VkImageViewCreateInfo vci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;         /* as the textures' */
    vci.format = VK_FORMAT_B8G8R8A8_UNORM;
    vci.image = g_pic;
    vci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    vci.subresourceRange.levelCount = 1; vci.subresourceRange.layerCount = 1;
    t_vkCreateImageView(g_dev, &vci, NULL, &t_page_view);
    VkDescriptorImageInfo dii = { t_sampler_clamp, t_page_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet wr = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
    wr.dstSet = t_page_set;
    wr.descriptorCount = 1;
    wr.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    wr.pImageInfo = &dii;
    t_vkUpdateDescriptorSets(g_dev, 1, &wr, 0, NULL);
    t_page_of = g_pic_made;
}

/* One texture: argb is 0xAARRGGBB per pixel. Synchronous: it is rare (a texture is
   sent again only when the game changed it). Its mipmaps are of two kinds, a layer each,
   as a texture that has a colour key is also drawn without it (a car's, in California):
   there the key's colour is one more. */
int vkp_texture(int slot, int w, int h, const unsigned *argb)
{
    if (!g_ok || slot < 0 || slot >= T_TEX || w <= 0 || h <= 0) return 0;
    if (!t_init()) return 0;
    TTex *t = &t_tex[slot];
    int levels = 1, size = tl_mips_size(w, h);
    while (w >> levels || h >> levels) ++levels;
    vkWaitForFences(g_dev, 1, &g_fence, VK_TRUE, UINT64_MAX);   /* not in use by a frame */
    if (!t->img || t->w != w || t->h != h) {
        if (t->img) {
            vkDeviceWaitIdle(g_dev);
            t_vkDestroyImageView(g_dev, t->view, NULL);
            vkDestroyImage(g_dev, t->img, NULL);
            vkFreeMemory(g_dev, t->mem, NULL);
        }
        VkImageCreateInfo ici = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = VK_FORMAT_B8G8R8A8_UNORM;
        ici.extent.width = w; ici.extent.height = h; ici.extent.depth = 1;
        ici.mipLevels = (uint32_t)levels; ici.arrayLayers = 2; ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        if (vkCreateImage(g_dev, &ici, NULL, &t->img) != VK_SUCCESS) return 0;
        VkMemoryRequirements mr;
        vkGetImageMemoryRequirements(g_dev, t->img, &mr);
        VkMemoryAllocateInfo mai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
        mai.allocationSize = mr.size;
        mai.memoryTypeIndex = memory_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        vkAllocateMemory(g_dev, &mai, NULL, &t->mem);
        vkBindImageMemory(g_dev, t->img, t->mem, 0);
        VkImageViewCreateInfo vci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
        vci.format = VK_FORMAT_B8G8R8A8_UNORM;
        vci.image = t->img;
        vci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        vci.subresourceRange.levelCount = (uint32_t)levels; vci.subresourceRange.layerCount = 2;
        t_vkCreateImageView(g_dev, &vci, NULL, &t->view);
        if (!t->set) {
            VkDescriptorSetLayout layouts[2] = { t_dsl, t_dsl };
            VkDescriptorSet sets[2];
            VkDescriptorSetAllocateInfo dai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
            dai.descriptorPool = t_pool;
            dai.descriptorSetCount = 2;
            dai.pSetLayouts = layouts;
            if (t_vkAllocateDescriptorSets(g_dev, &dai, sets) != VK_SUCCESS) return 0;
            t->set = sets[0];
            t->set_clamp = sets[1];
        }
        t_bind_texture(t);
        t->w = w; t->h = h;
    }
    /* through the picture's staging buffer when it is big enough, else a temporary one */
    VkBuffer sb; VkDeviceMemory sm; void *sp = NULL; VkDeviceSize ss = 0;
    sb = VK_NULL_HANDLE; sm = VK_NULL_HANDLE;
    if (!t_buffer(&sb, &sm, &sp, &ss, (VkDeviceSize)size * 2 * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT)) return 0;
    for (int layer = 0; layer < 2; ++layer) {
        unsigned *px = (unsigned *)sp + (size_t)layer * size;
        memcpy(px, argb, (size_t)w * h * 4);
        tl_mips(px, w, h, layer);
    }
    vkResetCommandBuffer(g_cmd, 0);
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(g_cmd, &bi);
    t_barrier(t->img, 0, (uint32_t)levels, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkBufferImageCopy copy[32] = { { 0 } };
    VkDeviceSize at = 0;
    for (int l = 0; l < levels; ++l) {
        int lw = w >> l ? w >> l : 1, lh = h >> l ? h >> l : 1;
        copy[l].bufferOffset = at;
        copy[l].imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        copy[l].imageSubresource.mipLevel = (uint32_t)l;
        copy[l].imageSubresource.layerCount = 1;
        copy[l].imageExtent.width = (uint32_t)lw; copy[l].imageExtent.height = (uint32_t)lh; copy[l].imageExtent.depth = 1;
        at += (VkDeviceSize)lw * lh * 4;
    }
    for (int layer = 0; layer < 2; ++layer) {
        vkCmdCopyBufferToImage(g_cmd, sb, t->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, (uint32_t)levels, copy);
        for (int l = 0; l < levels; ++l) {
            copy[l].bufferOffset += (VkDeviceSize)size * 4;
            copy[l].imageSubresource.baseArrayLayer = 1;
        }
    }
    t_barrier(t->img, 0, (uint32_t)levels, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    vkEndCommandBuffer(g_cmd);
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    si.commandBufferCount = 1;
    si.pCommandBuffers = &g_cmd;
    vkResetFences(g_dev, 1, &g_fence);
    vkQueueSubmit(g_queue, 1, &si, g_fence);
    vkWaitForFences(g_dev, 1, &g_fence, VK_TRUE, UINT64_MAX);
    t_vkUnmapMemory(g_dev, sm);
    vkDestroyBuffer(g_dev, sb, NULL);
    vkFreeMemory(g_dev, sm, NULL);
    return 1;
}

/* the picture of the window read back (vkp_read_next, F9's vkp_snapshot_next) */
static VkBuffer t_snap;
static VkDeviceMemory t_snap_mem;
static void *t_snap_ptr;
static VkDeviceSize t_snap_size;

static void t_snap_record(uint32_t idx)
{
    if ((t_snap_path[0] || t_read) && t_buffer(&t_snap, &t_snap_mem, &t_snap_ptr, &t_snap_size,
                                   (VkDeviceSize)g_extent.width * g_extent.height * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT)) {
        barrier(g_images[idx], VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
        VkBufferImageCopy c = { 0 };
        c.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        c.imageSubresource.layerCount = 1;
        c.imageExtent.width = g_extent.width; c.imageExtent.height = g_extent.height; c.imageExtent.depth = 1;
        t_vkCmdCopyImageToBuffer(g_cmd, g_images[idx], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, t_snap, 1, &c);
        barrier(g_images[idx], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                VK_ACCESS_TRANSFER_READ_BIT, 0);
    }
}

/* The frame recorded, to the window */
static void t_submit(uint32_t idx)
{
    VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    si.waitSemaphoreCount = 1; si.pWaitSemaphores = &g_acquired; si.pWaitDstStageMask = &wait_stage;
    si.commandBufferCount = 1; si.pCommandBuffers = &g_cmd;
    si.signalSemaphoreCount = 1; si.pSignalSemaphores = &g_done[idx];
    vkQueueSubmit(g_queue, 1, &si, g_fence);
    VkPresentInfoKHR pi = { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
    pi.waitSemaphoreCount = 1; pi.pWaitSemaphores = &g_done[idx];
    pi.swapchainCount = 1; pi.pSwapchains = &g_swap; pi.pImageIndices = &idx;
    VkResult r = queue_present(&pi);
    if (t_snap) {
        vkWaitForFences(g_dev, 1, &g_fence, VK_TRUE, UINT64_MAX);
        if (t_read) t_read((const unsigned *)t_snap_ptr, (int)g_extent.width, (int)g_extent.height);
        t_read = NULL;
        FILE *o = t_snap_path[0] ? fopen(t_snap_path, "wb") : NULL;
        if (o) {
            BITMAPFILEHEADER fh = { 0 };
            BITMAPINFOHEADER ih = { 0 };
            fh.bfType = 0x4d42;
            fh.bfOffBits = sizeof fh + sizeof ih;
            fh.bfSize = fh.bfOffBits + g_extent.width * g_extent.height * 4;
            ih.biSize = sizeof ih;
            ih.biWidth = (LONG)g_extent.width;
            ih.biHeight = -(LONG)g_extent.height;
            ih.biPlanes = 1;
            ih.biBitCount = 32;
            fwrite(&fh, sizeof fh, 1, o);
            fwrite(&ih, sizeof ih, 1, o);
            fwrite(t_snap_ptr, 4, (size_t)g_extent.width * g_extent.height, o);   /* B8G8R8A8, as BMP wants */
            fclose(o);
            LOG("snapshot: %s", t_snap_path);
        }
        t_snap_path[0] = 0;
        t_vkUnmapMemory(g_dev, t_snap_mem);
        vkDestroyBuffer(g_dev, t_snap, NULL);
        vkFreeMemory(g_dev, t_snap_mem, NULL);
        t_snap = VK_NULL_HANDLE; t_snap_mem = VK_NULL_HANDLE; t_snap_ptr = NULL; t_snap_size = 0;
    }
    if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR) { vkDeviceWaitIdle(g_dev); create_swapchain(); }
}

void vkp_present_tl(const void *frame_ptr, int src_w, int src_h, const unsigned *background)
{
    const TLFrame *f = (const TLFrame *)frame_ptr;
    if (!g_ok || !f || src_w <= 0 || src_h <= 0 || !t_init()) return;
    if (!g_swap && !create_swapchain()) return;
    double t0 = now_seconds();
    vkWaitForFences(g_dev, 1, &g_fence, VK_TRUE, UINT64_MAX);
    g_waited += now_seconds() - t0;
    VkSurfaceCapabilitiesKHR caps;
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(g_phys, g_surface, &caps);
    if (caps.currentExtent.width != g_extent.width || caps.currentExtent.height != g_extent.height ||
        g_vsync_made != g_vsync_wanted) {
        vkDeviceWaitIdle(g_dev);
        if (!create_swapchain()) return;
    }
    /* the game's frame fitted in the window with its aspect kept, and the size it is drawn at;
       with vkp_set_view, only that part of it (which can be wider than the frame) */
    int W = (int)g_extent.width, H = (int)g_extent.height;
    const int part = t_view[2] > t_view[0] && t_view[3] > t_view[1];
    const float vx0 = part ? t_view[0] : 0.0f, vy0 = part ? t_view[1] : 0.0f;
    const float vw = part ? t_view[2] - t_view[0] : (float)src_w, vh = part ? t_view[3] - t_view[1] : (float)src_h;
    double aspect = (double)vw / vh;
    int dw = W, dh = (int)(W / aspect + 0.5);
    if (dh > H) { dh = H; dw = (int)(H * aspect + 0.5); }
    int w = (int)((float)dw * t_supersample + 0.5f), h = (int)((float)dh * t_supersample + 0.5f);
    VkPhysicalDeviceProperties card;
    vkGetPhysicalDeviceProperties(g_phys, &card);
    int most_w = (int)card.limits.maxFramebufferWidth, most_h = (int)card.limits.maxFramebufferHeight;
    if (w > most_w || h > most_h) { w = dw; h = dh; }
    if (w < 1 || h < 1 || !t_apply_pending() || !t_ensure_targets(w, h)) return;
    /* the game's polygons, and the one its 2D page is drawn on */
    if (!t_buffer(&t_vb, &t_vb_mem, &t_vb_ptr, &t_vb_size, (VkDeviceSize)(f->nverts + 4) * sizeof(TLVert), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) ||
        !t_buffer(&t_nb, &t_nb_mem, &t_nb_ptr, &t_nb_size, (VkDeviceSize)(f->nverts + 4) * 4 * sizeof(float), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) ||
        !t_buffer(&t_ib, &t_ib_mem, &t_ib_ptr, &t_ib_size, (VkDeviceSize)(f->nidx + 6) * 4, VK_BUFFER_USAGE_INDEX_BUFFER_BIT))
        return;
    memcpy(t_vb_ptr, f->verts, (size_t)f->nverts * sizeof(TLVert));
    t_car_normals(f, (float *)t_nb_ptr);
    t_second_passes(f);
    memcpy(t_ib_ptr, f->idx, (size_t)f->nidx * 4);
    for (unsigned i = 0; i < 4; ++i) {
        float x = (float)(i & 1), y = (float)(i >> 1);
        TLVert corner = { x * src_w, y * src_h, 0.0f, 1.0f, 0xffffffffu, 0, x, y };
        ((TLVert *)t_vb_ptr)[f->nverts + (int)i] = corner;
    }
    for (unsigned i = 0; i < 6; ++i) ((unsigned *)t_ib_ptr)[f->nidx + (int)i] = (unsigned)f->nverts + (i < 3 ? i : 6 - i);
    if (background && (src_w != g_pic_w || src_h != g_pic_h) && !create_picture(src_w, src_h)) background = NULL;
    if (background) memcpy(g_stage_ptr, background, (size_t)src_w * src_h * 4);

    uint32_t idx;
    double ta = now_seconds();
    VkResult r = vkAcquireNextImageKHR(g_dev, g_swap, UINT64_MAX, g_acquired, VK_NULL_HANDLE, &idx);
    g_waited += now_seconds() - ta;
    if (r == VK_ERROR_OUT_OF_DATE_KHR) { vkDeviceWaitIdle(g_dev); create_swapchain(); return; }
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) return;
    vkResetFences(g_dev, 1, &g_fence);
    vkResetCommandBuffer(g_cmd, 0);
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(g_cmd, &bi);

    /* the game's 2D page, when there is one */
    if (background) {
        t_barrier(g_pic, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkBufferImageCopy copy = { 0 };
        copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        copy.imageSubresource.layerCount = 1;
        copy.imageExtent.width = src_w; copy.imageExtent.height = src_h; copy.imageExtent.depth = 1;
        vkCmdCopyBufferToImage(g_cmd, g_stage, g_pic, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        t_barrier(g_pic, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        t_page();
    }
    t_barrier(t_color.img, 0, 1, t_color_valid ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
              VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    if (t_color_ms.img && !t_color_valid)
        t_barrier(t_color_ms.img, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    /* SUN SHADOWS: the shadow map first */
    const int lit = t_sun_frame(vw, vh, vx0, vy0);   /* SUN or SUN SHADOWS */
    const int sun = lit && t_shadows_on && t_shadow_pipeline();   /* the maps */
    static int shadow_made;
    if (!shadow_made && !sun) {                         /* (the set has it: readable, though nothing reads it) */
        VkImageMemoryBarrier ib = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
        ib.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        ib.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; ib.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        ib.srcQueueFamilyIndex = ib.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        ib.image = t_shadow.img;
        ib.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT; ib.subresourceRange.levelCount = 1; ib.subresourceRange.layerCount = 1;
        vkCmdPipelineBarrier(g_cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &ib);
    }
    shadow_made = 1;
    if (sun) {
        VkClearValue sclear;
        memset(&sclear, 0, sizeof sclear);
        VkRenderPassBeginInfo spb = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
        spb.renderPass = t_shadow_pass;
        spb.framebuffer = t_shadow_fb;
        spb.renderArea.extent.width = T_CASCADES * t_shadow_size; spb.renderArea.extent.height = t_shadow_size;
        spb.clearValueCount = 1;
        spb.pClearValues = &sclear;
        t_vkCmdBeginRenderPass(g_cmd, &spb, VK_SUBPASS_CONTENTS_INLINE);
        VkDeviceSize szero[2] = { 0, 0 };
        VkBuffer sbufs[2] = { t_vb, t_nb };
        t_vkCmdBindVertexBuffers(g_cmd, 0, 2, sbufs, szero);
        t_vkCmdBindIndexBuffer(g_cmd, t_ib, 0, VK_INDEX_TYPE_UINT32);
        t_vkCmdBindPipeline(g_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, t_shadow_pipe);
        t_vkCmdBindDescriptorSets(g_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, t_layout, 1, 1, &t_sun_set, 0, NULL);
        int sbound = -1;
        for (int k = 0; k < T_CASCADES; ++k) {
        VkViewport sv = { (float)(k * t_shadow_size), 0.0f, (float)t_shadow_size, (float)t_shadow_size, 0.0f, 1.0f };
        VkRect2D sr = { { k * t_shadow_size, 0 }, { t_shadow_size, t_shadow_size } };
        t_vkCmdSetViewport(g_cmd, 0, 1, &sv);
        t_vkCmdSetScissor(g_cmd, 0, 1, &sr);
        for (int i = 0; i < f->nbatches; ++i) {
            const TLBatch *b = &f->batches[i];
            if (b->flags == TL_CLEAR_Z || (b->flags & TL_NO_CAST) || !t_casts(b->key) || !b->count) continue;
            int tex = (b->tex > 0 && b->tex < T_TEX && t_tex[b->tex].set) ? b->tex : 0;
            int want = tex * 2 + ((b->flags & TL_CLAMP) ? 1 : 0);
            if (want != sbound) {
                VkDescriptorSet set = (b->flags & TL_CLAMP) ? t_tex[tex].set_clamp : t_tex[tex].set;
                t_vkCmdBindDescriptorSets(g_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, t_layout, 0, 1, &set, 0, NULL);
                sbound = want;
            }
            TLPush pc;
            memset(&pc, 0, sizeof pc);
            pc.src[0] = vw; pc.src[1] = vh;
            pc.flags = (tex ? b->flags : (b->flags & ~(unsigned)TL_TEXTURED)) | TL_SHADOW_MAP;
            if (t_aniso) pc.flags |= TL_MIPMAPS;
            pc.aref = b->aref;
            pc.samples = 1.0f;
            pc.lens[0] = t_lens[0]; pc.lens[1] = t_lens[1]; pc.lens[2] = t_lens[2];
            pc.up[3] = (float)k;                    /* which map (tl.vert) */
            t_vkCmdPushConstants(g_cmd, t_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, &pc);
            t_vkCmdDrawIndexed(g_cmd, b->count, 1, b->first, 0, 0);
        }
        }
        t_vkCmdEndRenderPass(g_cmd);
    }
    VkClearValue clear[2];
    memset(clear, 0, sizeof clear);
    clear[1].depthStencil.depth = 0.0f;                 /* (the farthest: t_cmp) */
    VkRenderPassBeginInfo rpb = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
    rpb.renderPass = t_pass;
    rpb.framebuffer = t_fb;
    rpb.renderArea.extent.width = w; rpb.renderArea.extent.height = h;
    rpb.clearValueCount = 2;
    rpb.pClearValues = clear;
    t_env_start();
    t_vkCmdBeginRenderPass(g_cmd, &rpb, VK_SUBPASS_CONTENTS_INLINE);

    g_last_frame = VKP_LAST_TL;
    VkViewport v = { 0.0f, 0.0f, (float)w, (float)h, 0.0f, 1.0f };
    VkRect2D sc = rpb.renderArea;
    t_vkCmdSetViewport(g_cmd, 0, 1, &v);
    t_vkCmdSetScissor(g_cmd, 0, 1, &sc);
    VkDeviceSize zero[2] = { 0, 0 };
    VkBuffer bufs[2] = { t_vb, t_nb };
    t_vkCmdBindVertexBuffers(g_cmd, 0, 2, bufs, zero);
    t_vkCmdBindIndexBuffer(g_cmd, t_ib, 0, VK_INDEX_TYPE_UINT32);
    /* Direct3D puts a pixel's centre on the integer coordinate, Vulkan half a pixel on: half of
       one of ours, as a card drawing at this size would. With more than one sample per pixel, by
       MSAA or by the scale, not at all: a polygon from the picture's left edge would leave half
       of its first column empty (a dark line down the side) */
    const int one = t_samples == VK_SAMPLE_COUNT_1_BIT && w == dw && h == dh;
    const float half_x = one ? 0.5f * vw / (float)w : 0.0f, half_y = one ? 0.5f * vh / (float)h : 0.0f;
    VkPipeline bound = VK_NULL_HANDLE;
    int bound_tex = -1;
    t_vkCmdBindDescriptorSets(g_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, t_layout, 1, 1, &t_sun_set, 0, NULL);
    /* The composition: after the last polygon with the depth test (the HUD comes after, without
       it; a frame with none, a 2D page of the menus, is left alone) */
    const int smooth = t_fxaa_wanted && t_samples == VK_SAMPLE_COUNT_1_BIT;
    const int effects = t_hdr_wanted || t_bloom_wanted > 0, sharp = t_sharpen_wanted > 0;
    const int occlusion = t_ao_wanted && t_lens[2] > 0 && t_fb_far && t_fb_ao && t_fb_apply;
    int hud = f->nbatches + 1, took_env = 0;
    /* Deferred shadow batches follow the HUD, but do not belong to the visible 3D. */
    if ((smooth || effects || occlusion || sharp) && t_fb_post && t_fb_bloom_a && t_fb_bloom_b && t_compose_pipeline())
        for (int i = f->nbatches - 1; i >= 0; --i)
            if (!(f->batches[i].flags & (TL_CLEAR_Z | TL_CASTER_ONLY)) &&
                (f->batches[i].key & TL_KEY_ZTEST)) { hud = i + 1; break; }
    t_shown = t_color.img;
    if (!t_color_valid) {                               /* no frame before this one: black under it */
        VkClearAttachment ca = { VK_IMAGE_ASPECT_COLOR_BIT, 0, { { { 0.0f, 0.0f, 0.0f, 1.0f } } } };
        VkClearRect cr = { sc, 0, 1 };
        t_vkCmdClearAttachments(g_cmd, 1, &ca, 1, &cr);
    }
    if (background && (bound = t_pipeline(0)) != VK_NULL_HANDLE) {
        TLPush pc;
        memset(&pc, 0, sizeof pc);
        pc.src[0] = vw; pc.src[1] = vh;             /* (the part of the frame shown fills the target) */
        pc.src[2] = -vx0; pc.src[3] = -vy0;
        pc.flags = TL_TEXTURED | 7u << 8;               /* D3DTBLEND_COPY */
        pc.samples = 1.0f;
        t_vkCmdBindPipeline(g_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, bound);
        t_vkCmdBindDescriptorSets(g_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, t_layout, 0, 1, &t_page_set, 0, NULL);
        t_vkCmdPushConstants(g_cmd, t_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, &pc);
        t_vkCmdDrawIndexed(g_cmd, 6, 1, (uint32_t)f->nidx, 0, 0);
    }
    for (int i = 0; i <= f->nbatches; ++i) {
        if (i == hud) {   /* the 3D composed into t_post, and the rest on it */
            t_vkCmdEndRenderPass(g_cmd);
            if (occlusion) t_occlusion(vx0, vy0, vw, vh);
            if (lit && t_sun_on) t_env_take(w, h);   /* the selection screen has a lens too */
            took_env = lit && t_sun_on && t_env_made;
            t_barrier(t_color.img, 0, 1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            t_bloom(effects, lit);
            t_barrier(t_post.img, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
            if (t_post_ms.img)
                t_barrier(t_post_ms.img, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
            rpb.framebuffer = t_fb_post;
            t_vkCmdBeginRenderPass(g_cmd, &rpb, VK_SUBPASS_CONTENTS_INLINE);
            t_vkCmdSetViewport(g_cmd, 0, 1, &v);
            t_vkCmdSetScissor(g_cmd, 0, 1, &sc);
            bound = t_compose_pipe;
            bound_tex = -1;
            t_vkCmdBindPipeline(g_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, bound);
            t_vkCmdBindDescriptorSets(g_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, t_post_layout, 0, 1, &t_post_sets[0], 0, NULL);
            TPostPush cp = { { (float)smooth, (float)t_hdr_wanted, t_bloom_wanted, t_sharpen_wanted } };
            t_vkCmdPushConstants(g_cmd, t_post_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof cp, &cp);
            t_vkCmdDraw(g_cmd, 3, 1, 0, 0);
            /* (the sun's set again: the composition's layout has another set 0) */
            t_vkCmdBindDescriptorSets(g_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, t_layout, 1, 1, &t_sun_set, 0, NULL);
            t_shown = t_post.img;
        }
        if (i == f->nbatches) break;
        const TLBatch *b = &f->batches[i];
        if (b->flags == TL_CLEAR_Z) {
            VkClearAttachment ca = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, clear[1] };
            VkClearRect cr = { sc, 0, 1 };
            t_vkCmdClearAttachments(g_cmd, 1, &ca, 1, &cr);
            continue;
        }
        if (b->flags & TL_CASTER_ONLY) continue;        /* our copy of the track: for the shadow map alone */
        /* a second pass in its runs, each as its first pass was (t_second_passes); the rest whole */
        const int runs = t_seconds ? t_run_of[i + 1] - t_run_of[i] : 0;
        for (int r = runs ? t_run_of[i] : -1; r < (runs ? t_run_of[i + 1] : 0); ++r) {
            const TLBatch *first_pass = r < 0 ? b : &f->batches[t_run[r].base];
            /* Only matched EQUAL runs, and only while the enhanced coat is active. */
            if (r >= 0 && lit && t_sun_on && t_legacy_chrome(b, first_pass)) continue;
            const int nearer = (first_pass->key & TL_KEY_BLEND) && (first_pass->key & TL_KEY_ZTEST);
            VkPipeline p = t_pipeline(r < 0 ? b->key : b->key | (nearer ? T_KEY_BIASED : T_KEY_FLAT));
            if (!p) continue;
            if (p != bound) { t_vkCmdBindPipeline(g_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p); bound = p; }
            int tex = (b->tex > 0 && b->tex < T_TEX && t_tex[b->tex].set) ? b->tex : 0;
            int want = tex * 2 + ((b->flags & TL_CLAMP) ? 1 : 0);
            if (want != bound_tex) {
                VkDescriptorSet set = (b->flags & TL_CLAMP) ? t_tex[tex].set_clamp : t_tex[tex].set;
                t_vkCmdBindDescriptorSets(g_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, t_layout, 0, 1, &set, 0, NULL);
                bound_tex = want;
            }
            TLPush pc;
            memset(&pc, 0, sizeof pc);
            pc.src[0] = vw; pc.src[1] = vh;
            pc.src[2] = half_x - vx0; pc.src[3] = half_y - vy0;
            pc.fog[0] = ((b->fog_color >> 16) & 255) / 255.0f;
            pc.fog[1] = ((b->fog_color >> 8) & 255) / 255.0f;
            pc.fog[2] = (b->fog_color & 255) / 255.0f;
            pc.flags = tex ? b->flags : (b->flags & ~(unsigned)TL_TEXTURED);
            if (t_aniso) pc.flags |= TL_MIPMAPS;
            if ((b->key & TL_KEY_BLEND) && (b->key & TL_KEY_ZTEST)) pc.flags |= TL_DECAL;
            if (nearer) pc.flags |= TL_NEARER;
            if (lit && t_sunlit(b->key)) pc.flags |= TL_SUNLIT;
            pc.aref = b->aref;
            pc.samples = (float)t_samples;
            pc.order = f->nidx ? (float)first_pass->first / (float)f->nidx : 0.0f;   /* later nearer (tl.vert) */
            pc.fogp[0] = (float)b->fog_mode;
            pc.fogp[1] = b->fog_start;
            pc.fogp[2] = b->fog_end;
            pc.fogp[3] = b->fog_density;
            /* the game's lens, for the view space (tl.vert); lens.w: SPB_SHOW_NORMALS=1 shows its 3D's
               normals in the place of its colours (a debugging aid) */
            static int show_normals = -1;
            if (show_normals < 0) show_normals = getenv("SPB_SHOW_NORMALS") ? atoi(getenv("SPB_SHOW_NORMALS")) : 0;
            pc.lens[0] = t_lens[0]; pc.lens[1] = t_lens[1]; pc.lens[2] = t_lens[2];
            pc.lens[3] = show_normals && t_lens[2] > 0 && (b->key & TL_KEY_ZTEST) ? (float)show_normals : 0.0f;
            pc.up[0] = t_axes[6]; pc.up[1] = t_axes[7]; pc.up[2] = t_axes[8];
            t_vkCmdPushConstants(g_cmd, t_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, &pc);
            if (r < 0) t_vkCmdDrawIndexed(g_cmd, b->count, 1, b->first, 0, 0);
            else t_vkCmdDrawIndexed(g_cmd, t_run[r].count, 1, t_run[r].first, 0, 0);
        }
    }
    t_vkCmdEndRenderPass(g_cmd);
    if (t_shown == t_post.img) {
        t_barrier(t_color.img, 0, 1, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        t_barrier(t_post.img, 0, 1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    } else
        t_barrier(t_color.img, 0, 1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    t_color_valid = 1;
    t_env_had = took_env;

    /* to the window, between black bars */
    t_barrier(g_images[idx], 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkClearColorValue black = { { 0.0f, 0.0f, 0.0f, 1.0f } };
    VkImageSubresourceRange whole = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    vkCmdClearColorImage(g_cmd, g_images[idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &whole);
    t_barrier(g_images[idx], 0, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    t_blit(t_shown, 0, 0, 0, w, h, g_images[idx], 0, (W - dw) / 2, (H - dh) / 2, dw, dh);
    if (!u_over(idx))
        t_barrier(g_images[idx], 0, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);

    t_snap_record(idx);
    vkEndCommandBuffer(g_cmd);
    t_submit(idx);
}

void vkp_read_next(VkpReadFn fn) { t_read = fn; }

void vkp_snapshot_next(const char *bmp_path)
{
    strncpy(t_snap_path, bmp_path, sizeof t_snap_path - 1);
    t_snap_path[sizeof t_snap_path - 1] = 0;
}
