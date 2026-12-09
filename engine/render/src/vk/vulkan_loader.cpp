// See vulkan.h.
#include "dream/render/vk/vulkan.h"

#if defined(DREAM_VK_RUNTIME)
#include <dlfcn.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>

#define DREAM_VK_DEFINE(name) PFN_##name name = nullptr;
DREAM_VK_GLOBAL(DREAM_VK_DEFINE)
DREAM_VK_INSTANCE(DREAM_VK_DEFINE)
#undef DREAM_VK_DEFINE

namespace dream::render::vk {

namespace {
PFN_vkGetInstanceProcAddr g_get_proc = nullptr;
}  // namespace

bool load_global(std::string& error) {
    if (g_get_proc)
        return true;
    const char* driver = std::getenv("DEADCAST_VULKAN_DRIVER");
    if (driver && *driver) {
        // A driver without a loader: the loader-driver interface spoken to it directly, as a loader would
        void* lib = dlopen(driver, RTLD_NOW | RTLD_LOCAL);
        if (!lib) {
            error = std::string("Vulkan: ") + dlerror();
            return false;
        }
        using Negotiate = VkResult(VKAPI_PTR*)(std::uint32_t*);
        const auto negotiate = reinterpret_cast<Negotiate>(dlsym(lib, "vk_icdNegotiateLoaderICDInterfaceVersion"));
        const auto get_proc = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(lib, "vk_icdGetInstanceProcAddr"));
        std::uint32_t version = 5;
        if (!negotiate || !get_proc || negotiate(&version) != VK_SUCCESS) {
            error = std::string("Vulkan: ") + driver + " is not a Vulkan driver";
            return false;
        }
        g_get_proc = get_proc;
        std::printf("vulkan: %s, driver interface %u\n", driver, version);
    } else {
        void* lib = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
        if (!lib) {
            error = std::string("Vulkan: ") + dlerror();
            return false;
        }
        g_get_proc = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(lib, "vkGetInstanceProcAddr"));
        if (!g_get_proc) {
            error = "Vulkan: libvulkan.so.1 has no vkGetInstanceProcAddr";
            return false;
        }
    }
#define DREAM_VK_LOAD(name) name = reinterpret_cast<PFN_##name>(g_get_proc(VK_NULL_HANDLE, #name));
    DREAM_VK_GLOBAL(DREAM_VK_LOAD)
#undef DREAM_VK_LOAD
    if (!vkCreateInstance || !vkEnumerateInstanceExtensionProperties) {
        error = "Vulkan: the driver gives no vkCreateInstance";
        g_get_proc = nullptr;
        return false;
    }
    return true;
}

void load_instance(VkInstance instance) {
#define DREAM_VK_LOAD(name) name = reinterpret_cast<PFN_##name>(g_get_proc(instance, #name));
    DREAM_VK_INSTANCE(DREAM_VK_LOAD)
#undef DREAM_VK_LOAD
}

}  // namespace dream::render::vk
#endif
