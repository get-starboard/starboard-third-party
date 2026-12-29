// Spike: does the host driver store every mip level right when each is written with host image copy?
// Writes a known pattern into each level of a mipmapped RGBA8 image, one call per level as Zink does,
// then reads the levels back with host image copy and with a GPU copy to a buffer, and counts wrong texels.
// A control uploads the same pattern through a staging buffer and vkCmdCopyBufferToImage.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

static VkInstance inst;
static VkPhysicalDevice pd;
static VkDevice dev;
static VkQueue queue;
static uint32_t qfam;
static VkCommandPool pool;
static VkPhysicalDeviceMemoryProperties mp;
static PFN_vkCopyMemoryToImageEXT copyMemToImage;
static PFN_vkCopyImageToMemoryEXT copyImageToMem;
static PFN_vkTransitionImageLayoutEXT transitionLayout;

static uint32_t texel(uint32_t lvl, uint32_t x, uint32_t y) {
    return (x & 0xff) | (y & 0xff) << 8 | (lvl * 17 + 3) << 16 | (uint32_t)((x ^ y ^ lvl) & 0xff) << 24;
}

static uint32_t find_mem(uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    return UINT32_MAX;
}

static VkCommandBuffer begin(void) {
    VkCommandBufferAllocateInfo ai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, pool,
                                       VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 };
    VkCommandBuffer cb;
    vkAllocateCommandBuffers(dev, &ai, &cb);
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL,
                                    VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
    vkBeginCommandBuffer(cb, &bi);
    return cb;
}

static void submit(VkCommandBuffer cb) {
    vkEndCommandBuffer(cb);
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, 0, NULL, NULL, 1, &cb };
    vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE);
    vkQueueWaitIdle(queue);
    vkFreeCommandBuffers(dev, pool, 1, &cb);
}

static void barrier(VkCommandBuffer cb, VkImage img, VkImageLayout from, VkImageLayout to, uint32_t levels) {
    VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, VK_ACCESS_MEMORY_WRITE_BIT,
                               VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, from, to,
                               VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, img,
                               { VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1 } };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0,
                         NULL, 1, &b);
}

static VkBuffer host_buffer(VkDeviceSize size, VkDeviceMemory *mem, void **map) {
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, size,
                              VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                              VK_SHARING_MODE_EXCLUSIVE };
    VkBuffer b;
    vkCreateBuffer(dev, &bi, NULL, &b);
    VkMemoryRequirements r;
    vkGetBufferMemoryRequirements(dev, b, &r);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, r.size,
                                find_mem(r.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                               VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    vkAllocateMemory(dev, &ai, NULL, mem);
    vkBindBufferMemory(dev, b, *mem, 0);
    vkMapMemory(dev, *mem, 0, VK_WHOLE_SIZE, 0, map);
    return b;
}

static uint32_t lw(uint32_t w, uint32_t l) { return w >> l ? w >> l : 1; }

/* Count wrong texels per level in a tightly packed readback of all levels. */
static int check(const char *what, const uint32_t *px, uint32_t w, uint32_t h, uint32_t levels) {
    int bad_total = 0;
    printf("  %s:", what);
    for (uint32_t l = 0; l < levels; l++) {
        uint32_t W = lw(w, l), H = lw(h, l), bad = 0, fx = 0, fy = 0, got = 0;
        for (uint32_t y = 0; y < H; y++)
            for (uint32_t x = 0; x < W; x++)
                if (px[y * W + x] != texel(l, x, y)) {
                    if (!bad) { fx = x; fy = y; got = px[y * W + x]; }
                    bad++;
                }
        printf(" L%u(%ux%u)=%u", l, W, H, bad);
        if (bad) printf("[first %u,%u got %08x want %08x]", fx, fy, got, texel(l, fx, fy));
        bad_total += bad;
        px += W * H;
    }
    printf("\n");
    return bad_total;
}

static void run(uint32_t w, uint32_t h, int use_hic) {
    uint32_t levels = 1;
    while ((w >> levels) || (h >> levels)) levels++;
    VkDeviceSize total = 0;
    for (uint32_t l = 0; l < levels; l++) total += (VkDeviceSize)lw(w, l) * lw(h, l) * 4;

    VkImageCreateInfo ii = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, NULL, 0, VK_IMAGE_TYPE_2D,
                             VK_FORMAT_R8G8B8A8_UNORM, { w, h, 1 }, levels, 1, VK_SAMPLE_COUNT_1_BIT,
                             VK_IMAGE_TILING_OPTIMAL,
                             VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                 VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_HOST_TRANSFER_BIT_EXT,
                             VK_SHARING_MODE_EXCLUSIVE, 0, NULL, VK_IMAGE_LAYOUT_UNDEFINED };
    VkImage img;
    if (vkCreateImage(dev, &ii, NULL, &img)) { printf("  create image failed\n"); return; }
    VkMemoryRequirements r;
    vkGetImageMemoryRequirements(dev, img, &r);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, r.size,
                                find_mem(r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
    VkDeviceMemory imem;
    vkAllocateMemory(dev, &ai, NULL, &imem);
    vkBindImageMemory(dev, img, imem, 0);

    uint32_t *src = malloc(total);
    {
        uint32_t *p = src;
        for (uint32_t l = 0; l < levels; l++)
            for (uint32_t y = 0; y < lw(h, l); y++)
                for (uint32_t x = 0; x < lw(w, l); x++) *p++ = texel(l, x, y);
    }

    VkDeviceMemory smem, rmem;
    void *smap, *rmap;
    VkBuffer sbuf = host_buffer(total, &smem, &smap);
    VkBuffer rbuf = host_buffer(total, &rmem, &rmap);
    memset(rmap, 0, total);

    if (use_hic) {
        VkHostImageLayoutTransitionInfoEXT t = { VK_STRUCTURE_TYPE_HOST_IMAGE_LAYOUT_TRANSITION_INFO_EXT, NULL, img,
                                                 VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                                                 { VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1 } };
        transitionLayout(dev, 1, &t);
        const uint32_t *p = src;
        for (uint32_t l = 0; l < levels; l++) {
            uint32_t W = lw(w, l), H = lw(h, l);
            VkMemoryToImageCopyEXT reg = { VK_STRUCTURE_TYPE_MEMORY_TO_IMAGE_COPY_EXT, NULL, p, W, 0,
                                           { VK_IMAGE_ASPECT_COLOR_BIT, l, 0, 1 }, { 0, 0, 0 }, { W, H, 1 } };
            VkCopyMemoryToImageInfoEXT ci = { VK_STRUCTURE_TYPE_COPY_MEMORY_TO_IMAGE_INFO_EXT, NULL, 0, img,
                                              VK_IMAGE_LAYOUT_GENERAL, 1, &reg };
            VkResult res = copyMemToImage(dev, &ci);
            if (res) printf("  copy to level %u failed %d\n", l, res);
            p += W * H;
        }
    } else {
        memcpy(smap, src, total);
        VkCommandBuffer cb = begin();
        barrier(cb, img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, levels);
        VkDeviceSize off = 0;
        for (uint32_t l = 0; l < levels; l++) {
            uint32_t W = lw(w, l), H = lw(h, l);
            VkBufferImageCopy c = { off, 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, l, 0, 1 }, { 0, 0, 0 }, { W, H, 1 } };
            vkCmdCopyBufferToImage(cb, sbuf, img, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
            off += (VkDeviceSize)W * H * 4;
        }
        submit(cb);
    }

    /* GPU readback, the view the sampler gets. */
    VkCommandBuffer cb = begin();
    barrier(cb, img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, levels);
    VkDeviceSize off = 0;
    for (uint32_t l = 0; l < levels; l++) {
        uint32_t W = lw(w, l), H = lw(h, l);
        VkBufferImageCopy c = { off, 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, l, 0, 1 }, { 0, 0, 0 }, { W, H, 1 } };
        vkCmdCopyImageToBuffer(cb, img, VK_IMAGE_LAYOUT_GENERAL, rbuf, 1, &c);
        off += (VkDeviceSize)W * H * 4;
    }
    VkMemoryBarrier hb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &hb, 0, NULL, 0, NULL);
    submit(cb);
    check("gpu readback", rmap, w, h, levels);

    if (use_hic) {
        uint32_t *back = calloc(1, total), *p = back;
        for (uint32_t l = 0; l < levels; l++) {
            uint32_t W = lw(w, l), H = lw(h, l);
            VkImageToMemoryCopyEXT reg = { VK_STRUCTURE_TYPE_IMAGE_TO_MEMORY_COPY_EXT, NULL, p, W, 0,
                                           { VK_IMAGE_ASPECT_COLOR_BIT, l, 0, 1 }, { 0, 0, 0 }, { W, H, 1 } };
            VkCopyImageToMemoryInfoEXT ci = { VK_STRUCTURE_TYPE_COPY_IMAGE_TO_MEMORY_INFO_EXT, NULL, 0, img,
                                              VK_IMAGE_LAYOUT_GENERAL, 1, &reg };
            copyImageToMem(dev, &ci);
            p += W * H;
        }
        check("host readback", back, w, h, levels);
        free(back);
    }

    free(src);
    vkDestroyBuffer(dev, sbuf, NULL);
    vkDestroyBuffer(dev, rbuf, NULL);
    vkFreeMemory(dev, smem, NULL);
    vkFreeMemory(dev, rmem, NULL);
    vkDestroyImage(dev, img, NULL);
    vkFreeMemory(dev, imem, NULL);
}

int main(void) {
    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, "hicmip", 1, NULL, 0, VK_API_VERSION_1_3 };
    VkInstanceCreateInfo ici = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, NULL, 0, &app };
    if (vkCreateInstance(&ici, NULL, &inst)) { printf("no instance\n"); return 1; }
    uint32_t n = 1;
    vkEnumeratePhysicalDevices(inst, &n, &pd);
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(pd, &props);
    vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    printf("device: %s api %u.%u.%u driver %08x\n", props.deviceName, VK_VERSION_MAJOR(props.apiVersion),
           VK_VERSION_MINOR(props.apiVersion), VK_VERSION_PATCH(props.apiVersion), props.driverVersion);

    VkFormatProperties3 fp3 = { VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3 };
    VkFormatProperties2 fp2 = { VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2, &fp3 };
    vkGetPhysicalDeviceFormatProperties2(pd, VK_FORMAT_R8G8B8A8_UNORM, &fp2);
    printf("RGBA8 optimal host transfer: %s\n",
           fp3.optimalTilingFeatures & VK_FORMAT_FEATURE_2_HOST_IMAGE_TRANSFER_BIT_EXT ? "yes" : "no");

    float prio = 1;
    VkDeviceQueueCreateInfo qi = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, NULL, 0, 0, 1, &prio };
    VkPhysicalDeviceHostImageCopyFeaturesEXT hic = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HOST_IMAGE_COPY_FEATURES_EXT,
                                                     NULL, VK_TRUE };
    const char *exts[] = { "VK_EXT_host_image_copy", "VK_KHR_copy_commands2", "VK_KHR_format_feature_flags2" };
    VkDeviceCreateInfo di = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &hic, 0, 1, &qi, 0, NULL, 3, exts };
    if (vkCreateDevice(pd, &di, NULL, &dev)) { printf("no device\n"); return 1; }
    vkGetDeviceQueue(dev, qfam, 0, &queue);
    VkCommandPoolCreateInfo pi = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, NULL, 0, qfam };
    vkCreateCommandPool(dev, &pi, NULL, &pool);
    copyMemToImage = (PFN_vkCopyMemoryToImageEXT)vkGetDeviceProcAddr(dev, "vkCopyMemoryToImageEXT");
    copyImageToMem = (PFN_vkCopyImageToMemoryEXT)vkGetDeviceProcAddr(dev, "vkCopyImageToMemoryEXT");
    transitionLayout = (PFN_vkTransitionImageLayoutEXT)vkGetDeviceProcAddr(dev, "vkTransitionImageLayoutEXT");
    if (!copyMemToImage || !copyImageToMem || !transitionLayout) { printf("no host copy entry points\n"); return 1; }

    static const uint32_t sizes[][2] = { { 64, 64 }, { 128, 128 }, { 256, 256 }, { 128, 64 }, { 64, 32 }, { 32, 128 } };
    for (unsigned i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        printf("%ux%u staging copy:\n", sizes[i][0], sizes[i][1]);
        run(sizes[i][0], sizes[i][1], 0);
        printf("%ux%u host image copy:\n", sizes[i][0], sizes[i][1]);
        run(sizes[i][0], sizes[i][1], 1);
    }
    return 0;
}
