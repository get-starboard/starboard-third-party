// Spike: what the host Vulkan driver says about exporting buffer memory.
#include <stdio.h>
#include <vulkan/vulkan.h>
static void q(VkPhysicalDevice pd, VkExternalMemoryHandleTypeFlagBits t, VkBufferUsageFlags u, const char *n) {
    VkPhysicalDeviceExternalBufferInfo info = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_BUFFER_INFO, NULL, 0, u, t };
    VkExternalBufferProperties p = { VK_STRUCTURE_TYPE_EXTERNAL_BUFFER_PROPERTIES };
    vkGetPhysicalDeviceExternalBufferProperties(pd, &info, &p);
    VkExternalMemoryProperties m = p.externalMemoryProperties;
    printf("%-10s usage=0x%03x features=0x%x (export=%d import=%d dedicated=%d) exportFrom=0x%x compatible=0x%x\n", n, u,
           m.externalMemoryFeatures, !!(m.externalMemoryFeatures & 2), !!(m.externalMemoryFeatures & 4),
           !!(m.externalMemoryFeatures & 1), m.exportFromImportedHandleTypes, m.compatibleHandleTypes);
}
int main(void) {
    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1 };
    VkInstanceCreateInfo ci = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
    VkInstance inst; if (vkCreateInstance(&ci, NULL, &inst)) { puts("no instance"); return 1; }
    uint32_t n = 1; VkPhysicalDevice pd; vkEnumeratePhysicalDevices(inst, &n, &pd);
    VkPhysicalDeviceProperties pp; vkGetPhysicalDeviceProperties(pd, &pp); printf("%s\n", pp.deviceName);
    VkBufferUsageFlags us[] = { VK_BUFFER_USAGE_TRANSFER_SRC_BIT, 0x1ff };
    for (int i = 0; i < 2; i++) {
        q(pd, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, us[i], "dma-buf");
        q(pd, VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT, us[i], "opaque-fd");
        q(pd, VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID, us[i], "ahb");
    }
    return 0;
}
