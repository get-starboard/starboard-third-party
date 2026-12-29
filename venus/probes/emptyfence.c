// Spike: does a fence on an empty vkQueueSubmit wait for work submitted earlier to the same queue?
// Submits a short GPU job with fence A, then a marker with fence B, waits for B, then looks at A.
// The spec says A must be signalled once B is. "early" counts the times it was not, or the job's last write was missing.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <vulkan/vulkan.h>

#define SIZE (16u << 20)
#define COPIES 6
#define ROUNDS 40
static VkDevice dev; static VkQueue q; static VkCommandPool pool; static VkPhysicalDeviceMemoryProperties mp;
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static uint32_t mem_type(uint32_t bits, uint32_t want) {
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if ((bits >> i & 1) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    return 0;
}
static VkBuffer buffer(uint32_t size, uint32_t want, void **map) {
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT };
    VkBuffer b; vkCreateBuffer(dev, &bi, NULL, &b);
    VkMemoryRequirements r; vkGetBufferMemoryRequirements(dev, b, &r);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, r.size, mem_type(r.memoryTypeBits, want) };
    VkDeviceMemory m; if (vkAllocateMemory(dev, &ai, NULL, &m)) { printf("alloc failed\n"); exit(1); }
    vkBindBufferMemory(dev, b, m, 0);
    if (map) vkMapMemory(dev, m, 0, VK_WHOLE_SIZE, 0, map);
    return b;
}
static VkCommandBuffer cmd(void) {
    VkCommandBufferAllocateInfo ai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 };
    VkCommandBuffer c; vkAllocateCommandBuffers(dev, &ai, &c);
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO }; vkBeginCommandBuffer(c, &bi);
    return c;
}
static void barrier(VkCommandBuffer c, VkPipelineStageFlags dst, VkAccessFlags acc) {
    VkMemoryBarrier b = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_TRANSFER_WRITE_BIT, acc };
    vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_TRANSFER_BIT, dst, 0, 1, &b, 0, NULL, 0, NULL);
}

int main(void) {
    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, "emptyfence", 1, NULL, 0, VK_API_VERSION_1_1 };
    VkInstanceCreateInfo ii = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, NULL, 0, &app };
    VkInstance inst; if (vkCreateInstance(&ii, NULL, &inst)) return 1;
    uint32_t n = 1; VkPhysicalDevice pd; vkEnumeratePhysicalDevices(inst, &n, &pd);
    vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    float pr = 1;
    VkDeviceQueueCreateInfo qi = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, NULL, 0, 0, 1, &pr };
    VkDeviceCreateInfo di = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, NULL, 0, 1, &qi };
    if (vkCreateDevice(pd, &di, NULL, &dev)) return 1;
    vkGetDeviceQueue(dev, 0, 0, &q);
    VkCommandPoolCreateInfo pi = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, NULL, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, 0 };
    vkCreateCommandPool(dev, &pi, NULL, &pool);
    VkBuffer a = buffer(SIZE, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, NULL), b = buffer(SIZE, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, NULL);
    uint32_t *out; VkBuffer o = buffer(4096, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, (void **)&out);
    VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    VkFence fa, fb; vkCreateFence(dev, &fi, NULL, &fa); vkCreateFence(dev, &fi, NULL, &fb);
    VkCommandBuffer job = cmd(), nop = cmd(), bar = cmd();
    vkEndCommandBuffer(nop);
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT };
    vkCmdPipelineBarrier(bar, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    vkEndCommandBuffer(bar);
    vkEndCommandBuffer(job);

    static const char *names[] = { "control: fence on the job itself", "no batches + fence (what the server does)",
                                   "one batch, no command buffers", "one batch, empty command buffer", "one batch, barrier only" };
    for (int mode = 0; mode < 5; mode++) {
        int early = 0, missing = 0; double tb = 0, ta = 0;
        for (uint32_t r = 1; r <= ROUNDS; r++) {
            uint32_t v = mode * 1000 + r;
            VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
            vkBeginCommandBuffer(job, &bi);
            vkCmdFillBuffer(job, a, 0, SIZE, v);
            for (int i = 0; i < COPIES; i++) {
                VkBufferCopy c = { 0, 0, SIZE };
                barrier(job, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
                vkCmdCopyBuffer(job, i & 1 ? b : a, i & 1 ? a : b, 1, &c);
            }
            barrier(job, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
            VkBufferCopy c = { SIZE - 4096, 0, 4096 };
            vkCmdCopyBuffer(job, a, o, 1, &c);
            barrier(job, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
            vkEndCommandBuffer(job);
            VkFence both[2] = { fa, fb }; vkResetFences(dev, 2, both);
            double t = now();
            VkSubmitInfo s = { VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &job };
            vkQueueSubmit(q, 1, &s, fa);
            VkSubmitInfo m = { VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = mode >= 3, .pCommandBuffers = mode == 3 ? &nop : &bar };
            VkFence w = fa;
            if (mode) { w = fb; vkQueueSubmit(q, mode > 1, mode > 1 ? &m : NULL, fb); }
            vkWaitForFences(dev, 1, &w, VK_TRUE, 2000000000ull);
            early += vkGetFenceStatus(dev, fa) != VK_SUCCESS;
            missing += out[1023] != v;
            tb += now() - t;
            vkWaitForFences(dev, 1, &fa, VK_TRUE, 2000000000ull);
            ta += now() - t;
            vkQueueWaitIdle(q);
        }
        printf("%-44s early %2d/%d  data missing %2d/%d  marker at %.2f ms, job done at %.2f ms\n",
               names[mode], early, ROUNDS, missing, ROUNDS, tb / ROUNDS, ta / ROUNDS);
    }
    return 0;
}
