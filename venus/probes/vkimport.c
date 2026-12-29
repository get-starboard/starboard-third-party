// Spike: can the host driver import dma-heap memory, and does each shared-memory route stay coherent?
// Each test buffer has three thirds: the GPU fills A, the CPU writes B through the fd's mmap, the GPU copies B to C.
// The CPU then checks A and C through the mmap. Many rounds with new values catch stale caches.
#define VK_USE_PLATFORM_ANDROID_KHR
#include <errno.h>
#include <fcntl.h>
#include <linux/dma-buf.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <vulkan/vulkan.h>

struct dma_heap_allocation_data { uint64_t len; uint32_t fd; uint32_t fd_flags; uint64_t heap_flags; };
#define DMA_HEAP_IOCTL_ALLOC _IOWR('H', 0x0, struct dma_heap_allocation_data)

#define SIZE (3u << 20)
#define THIRD (SIZE / 3 / 4 * 4)
#define ROUNDS 200

static VkInstance inst;
static VkPhysicalDevice pd;
static VkDevice dev;
static VkQueue queue;
static uint32_t qfam;
static VkCommandPool pool;
static VkPhysicalDeviceMemoryProperties mp;
static PFN_vkGetMemoryFdKHR getMemoryFd;
static PFN_vkGetMemoryFdPropertiesKHR getMemoryFdProps;

static void flags(uint32_t f, char *out) {
    sprintf(out, "%s%s%s%s", f & 1 ? "device " : "", f & 2 ? "visible " : "", f & 4 ? "coherent " : "",
            f & 8 ? "cached " : "");
}

static int heap_alloc(const char *heap) {
    int h = open(heap, O_RDONLY | O_CLOEXEC);
    if (h < 0) return -1;
    struct dma_heap_allocation_data d = { .len = SIZE, .fd_flags = O_RDWR | O_CLOEXEC };
    int r = ioctl(h, DMA_HEAP_IOCTL_ALLOC, &d);
    close(h);
    return r ? -1 : (int)d.fd;
}

static void sync_fd(int fd, uint64_t f) {
    struct dma_buf_sync s = { f };
    ioctl(fd, DMA_BUF_IOCTL_SYNC, &s);
}

static VkBuffer make_buffer(VkExternalMemoryHandleTypeFlags t) {
    VkExternalMemoryBufferCreateInfo ext = { VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO, NULL, t };
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, t ? &ext : NULL, 0, SIZE,
                              VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                              VK_SHARING_MODE_EXCLUSIVE };
    VkBuffer b;
    return vkCreateBuffer(dev, &bi, NULL, &b) ? VK_NULL_HANDLE : b;
}

/* One round's GPU work: fill A with a, copy B to C. */
static int gpu_round(VkBuffer b, uint32_t a) {
    VkCommandBufferAllocateInfo ai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, pool,
                                       VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 };
    VkCommandBuffer cb;
    vkAllocateCommandBuffers(dev, &ai, &cb);
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL,
                                    VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
    vkBeginCommandBuffer(cb, &bi);
    VkMemoryBarrier hb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_HOST_WRITE_BIT,
                           VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &hb, 0, NULL, 0, NULL);
    vkCmdFillBuffer(cb, b, 0, THIRD, a);
    VkBufferCopy c = { THIRD, 2 * THIRD, THIRD };
    vkCmdCopyBuffer(cb, b, b, 1, &c);
    VkMemoryBarrier tb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &tb, 0, NULL, 0, NULL);
    vkEndCommandBuffer(cb);
    VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    VkFence f;
    vkCreateFence(dev, &fi, NULL, &f);
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
    int r = vkQueueSubmit(queue, 1, &si, f) || vkWaitForFences(dev, 1, &f, VK_TRUE, 5000000000ull);
    vkDestroyFence(dev, f, NULL);
    vkFreeCommandBuffers(dev, pool, 1, &cb);
    return r;
}

/* Runs the rounds through map (the fd's mmap or vkMapMemory). syncfd >= 0 brackets CPU access with DMA_BUF_IOCTL_SYNC. */
static void rounds(const char *name, VkBuffer b, uint32_t *map, int syncfd, VkDeviceMemory flushmem) {
    int bad_a = 0, bad_c = 0;
    for (int r = 0; r < ROUNDS; r++) {
        uint32_t a = 0xA0000000u + r, bv = 0xB0000000u + r;
        if (syncfd >= 0) sync_fd(syncfd, DMA_BUF_SYNC_START | DMA_BUF_SYNC_WRITE);
        for (uint32_t i = 0; i < THIRD / 4; i++) map[THIRD / 4 + i] = bv ^ i;
        if (syncfd >= 0) sync_fd(syncfd, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
        if (flushmem) {
            VkMappedMemoryRange mr = { VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, NULL, flushmem, 0, VK_WHOLE_SIZE };
            vkFlushMappedMemoryRanges(dev, 1, &mr);
        }
        if (gpu_round(b, a)) { printf("  %-34s GPU submit failed\n", name); return; }
        if (flushmem) {
            VkMappedMemoryRange mr = { VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, NULL, flushmem, 0, VK_WHOLE_SIZE };
            vkInvalidateMappedMemoryRanges(dev, 1, &mr);
        }
        if (syncfd >= 0) sync_fd(syncfd, DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ);
        int ba = 0, bc = 0;
        for (uint32_t i = 0; i < THIRD / 4; i++) {
            ba += map[i] != a;
            bc += map[2 * THIRD / 4 + i] != (bv ^ i);
        }
        if (syncfd >= 0) sync_fd(syncfd, DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ);
        bad_a += ba != 0;
        bad_c += bc != 0;
    }
    printf("  %-34s GPU->CPU stale in %3d/%d rounds, CPU->GPU stale in %3d/%d rounds\n", name, bad_a, ROUNDS, bad_c,
           ROUNDS);
}

static int pick_type(uint32_t bits, uint32_t want, uint32_t avoid) {
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want &&
            !(mp.memoryTypes[i].propertyFlags & avoid))
            return (int)i;
    return -1;
}

/* Today's route: the driver allocates exportable memory, the fd is mmapped like a dma-buf. */
static void test_export(uint32_t want, uint32_t avoid, const char *label) {
    VkBuffer b = make_buffer(VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT);
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(dev, b, &req);
    int t = pick_type(req.memoryTypeBits, want, avoid);
    if (t < 0) { printf("  export %-27s no such memory type\n", label); vkDestroyBuffer(dev, b, NULL); return; }
    VkExportMemoryAllocateInfo ex = { VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO, NULL,
                                      VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT };
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &ex, req.size, (uint32_t)t };
    VkDeviceMemory m;
    if (vkAllocateMemory(dev, &ai, NULL, &m)) { printf("  export %-27s allocate failed\n", label); return; }
    vkBindBufferMemory(dev, b, m, 0);
    VkMemoryGetFdInfoKHR gi = { VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR, NULL, m,
                                VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT };
    int fd = -1;
    if (getMemoryFd(dev, &gi, &fd)) { printf("  export %-27s get fd failed\n", label); return; }
    uint32_t *map = mmap(NULL, SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    char name[64];
    printf("  export type %d (%s)\n", t, label);
    if (map != MAP_FAILED) {
        snprintf(name, sizeof name, "fd mmap, no sync");
        rounds(name, b, map, -1, VK_NULL_HANDLE);
        snprintf(name, sizeof name, "fd mmap, DMA_BUF_IOCTL_SYNC");
        rounds(name, b, map, fd, VK_NULL_HANDLE);
        munmap(map, SIZE);
    } else {
        printf("  fd mmap failed: %s\n", strerror(errno));
    }
    void *vm;
    if (!vkMapMemory(dev, m, 0, VK_WHOLE_SIZE, 0, &vm)) {
        rounds("vkMapMemory (control)", b, vm, -1, (mp.memoryTypes[t].propertyFlags & 4) ? VK_NULL_HANDLE : m);
        vkUnmapMemory(dev, m);
    }
    close(fd);
    vkDestroyBuffer(dev, b, NULL);
    vkFreeMemory(dev, m, NULL);
}

/* The fix's route: memory from a dma heap, imported into the driver. */
static void test_import(const char *heap) {
    int fd = heap_alloc(heap);
    if (fd < 0) { printf("  %s: allocate failed: %s\n", heap, strerror(errno)); return; }
    VkMemoryFdPropertiesKHR fp = { VK_STRUCTURE_TYPE_MEMORY_FD_PROPERTIES_KHR };
    VkResult r = getMemoryFdProps(dev, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, fd, &fp);
    printf("  %s: vkGetMemoryFdPropertiesKHR=%d memoryTypeBits=0x%x\n", heap, r, fp.memoryTypeBits);
    VkBuffer b = make_buffer(VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT);
    if (!b) { printf("  %s: buffer with dma-buf handle type refused\n", heap); close(fd); return; }
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(dev, b, &req);
    uint32_t bits = req.memoryTypeBits & (r ? ~0u : fp.memoryTypeBits);
    int t = pick_type(bits, 2, 0);
    if (t < 0) { printf("  %s: no host-visible type to import into (bits 0x%x)\n", heap, bits); close(fd); return; }
    VkImportMemoryFdInfoKHR im = { VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR, NULL,
                                   VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, dup(fd) };
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &im, req.size, (uint32_t)t };
    VkDeviceMemory m;
    r = vkAllocateMemory(dev, &ai, NULL, &m);
    char f[64];
    flags(mp.memoryTypes[t].propertyFlags, f);
    printf("  %s: import into type %d (%s) = %d\n", heap, t, f, r);
    if (r) { close(fd); return; }
    vkBindBufferMemory(dev, b, m, 0);
    uint32_t *map = mmap(NULL, SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (map != MAP_FAILED) {
        rounds("fd mmap, no sync", b, map, -1, VK_NULL_HANDLE);
        rounds("fd mmap, DMA_BUF_IOCTL_SYNC", b, map, fd, VK_NULL_HANDLE);
        munmap(map, SIZE);
    }
    close(fd);
    vkDestroyBuffer(dev, b, NULL);
    vkFreeMemory(dev, m, NULL);
}

int main(void) {
    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1 };
    VkInstanceCreateInfo ci = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
    if (vkCreateInstance(&ci, NULL, &inst)) { puts("no instance"); return 1; }
    uint32_t n = 1;
    vkEnumeratePhysicalDevices(inst, &n, &pd);
    VkPhysicalDeviceProperties pp;
    vkGetPhysicalDeviceProperties(pd, &pp);
    printf("%s, driver 0x%x\n", pp.deviceName, pp.driverVersion);
    vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) {
        char f[64];
        flags(mp.memoryTypes[i].propertyFlags, f);
        printf("memory type %u: heap %u, %s\n", i, mp.memoryTypes[i].heapIndex, f);
    }
    VkPhysicalDeviceExternalBufferInfo info = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_BUFFER_INFO, NULL, 0,
                                                VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                                VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT };
    VkExternalBufferProperties ep = { VK_STRUCTURE_TYPE_EXTERNAL_BUFFER_PROPERTIES };
    vkGetPhysicalDeviceExternalBufferProperties(pd, &info, &ep);
    printf("dma-buf buffer features 0x%x (import=%d)\n", ep.externalMemoryProperties.externalMemoryFeatures,
           !!(ep.externalMemoryProperties.externalMemoryFeatures & 4));

    uint32_t qn = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(pd, &qn, NULL);
    VkQueueFamilyProperties qp[16];
    vkGetPhysicalDeviceQueueFamilyProperties(pd, &qn, qp);
    for (qfam = 0; qfam < qn && !(qp[qfam].queueFlags & VK_QUEUE_TRANSFER_BIT) && !(qp[qfam].queueFlags & 1); qfam++) {}
    float prio = 1;
    VkDeviceQueueCreateInfo qi = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, NULL, 0, qfam, 1, &prio };
    const char *exts[] = { "VK_KHR_external_memory_fd", "VK_EXT_external_memory_dma_buf" };
    VkDeviceCreateInfo di = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, NULL, 0, 1, &qi, 0, NULL, 2, exts };
    VkResult r = vkCreateDevice(pd, &di, NULL, &dev);
    if (r) { printf("device with dma-buf extensions: %d\n", r); return 1; }
    vkGetDeviceQueue(dev, qfam, 0, &queue);
    VkCommandPoolCreateInfo pci = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, NULL, 0, qfam };
    vkCreateCommandPool(dev, &pci, NULL, &pool);
    getMemoryFd = (PFN_vkGetMemoryFdKHR)vkGetDeviceProcAddr(dev, "vkGetMemoryFdKHR");
    getMemoryFdProps = (PFN_vkGetMemoryFdPropertiesKHR)vkGetDeviceProcAddr(dev, "vkGetMemoryFdPropertiesKHR");

    puts("today's route (driver export, fd mmapped by the guest):");
    test_export(2 | 4, 8, "visible+coherent, uncached");
    test_export(2 | 8, 0, "visible+cached");
    puts("the fix's route (dma heap, imported):");
    test_import("/dev/dma_heap/system-uncached");
    test_import("/dev/dma_heap/system");
    return 0;
}
