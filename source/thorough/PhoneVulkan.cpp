// The Vulkan that ggml's library is linked to on Android, instead of the system's.
//
// The system always gives the driver that came with the phone. On Adreno chips that one is slower at this than the
// processor, so Mesa's (Turnip) is in the package, and opened here. Only this program uses it, and only to calculate:
// what the app draws keeps the phone's own driver. On other chips there is no Vulkan here, and the processor is used.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <string>
#include <unistd.h>

#include <vulkan/vulkan.h>

namespace {

// How Android opens a driver: hardware/hardware.h and hardware/hwvulkan.h, which the NDK doesn't have
struct Device;
struct Module {
    struct Methods {
        int (*open)(const Module* module, const char* id, Device** device);
    };
    uint32_t tag;
    uint16_t moduleVersion, halVersion;
    const char *id, *name, *author;
    const Methods* methods;
    void* library;
    uint64_t reserved[32 - 7];
};
struct Device {
    uint32_t tag, version;
    Module* module;
    uint64_t reserved[12];
    int (*close)(Device* device);
    PFN_vkEnumerateInstanceExtensionProperties extensions;
    PFN_vkCreateInstance create;
    PFN_vkGetInstanceProcAddr get;
};
static_assert(sizeof(void*) == 8 && sizeof(Module) == 248, "only for 64 bit");

VkInstance instance = VK_NULL_HANDLE;   // ggml makes one

const Device* open()
{
    if (access("/dev/kgsl-3d0", F_OK) != 0) {
        return nullptr;   // not an Adreno
    }
    Dl_info here{};
    if (!dladdr(reinterpret_cast<const void*>(&open), &here) || !here.dli_fname) {
        return nullptr;
    }
    std::string path = here.dli_fname;
    path = path.substr(0, path.rfind('/') + 1) + "libspeedynote-turnip.so";
    void* const library = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    const auto module = library ? static_cast<const Module*>(dlsym(library, "HMI")) : nullptr;
    Device* device = nullptr;
    if (!module || module->methods->open(module, "vk0", &device) != 0 || !device) {
        if (std::getenv("SPEEDYNOTE_THOROUGH_LOG")) {
            const char* const why = library ? nullptr : dlerror();
            std::fprintf(stderr, "Turnip can't be opened: %s\n", why ? why : "no device");
        }
        return nullptr;
    }
    return device;
}

const Device* driver()
{
    static const Device* const device = open();
    return device;
}

template<typename Function>
Function find(const char* name)
{
    return reinterpret_cast<Function>(driver()->get(instance, name));
}

} // namespace

extern "C" {

VkResult vkEnumerateInstanceVersion(uint32_t* version)
{
    *version = VK_API_VERSION_1_3;
    return VK_SUCCESS;
}

VkResult vkEnumerateInstanceLayerProperties(uint32_t* count, VkLayerProperties*)
{
    *count = 0;
    return VK_SUCCESS;
}

VkResult vkEnumerateInstanceExtensionProperties(const char* layer, uint32_t* count, VkExtensionProperties* list)
{
    if (driver()) {
        return driver()->extensions(layer, count, list);
    }
    *count = 0;
    return VK_SUCCESS;
}

VkResult vkCreateInstance(const VkInstanceCreateInfo* wanted, const VkAllocationCallbacks* memory, VkInstance* made)
{
    const VkResult result = driver() ? driver()->create(wanted, memory, made) : VK_ERROR_INCOMPATIBLE_DRIVER;
    if (result == VK_SUCCESS) {
        instance = *made;
    }
    return result;
}

PFN_vkVoidFunction vkGetInstanceProcAddr(VkInstance from, const char* name)
{
    const struct {
        const char* name;
        PFN_vkVoidFunction function;
    } own[] = {
        {"vkGetInstanceProcAddr", reinterpret_cast<PFN_vkVoidFunction>(vkGetInstanceProcAddr)},
        {"vkCreateInstance", reinterpret_cast<PFN_vkVoidFunction>(vkCreateInstance)},
        {"vkEnumerateInstanceVersion", reinterpret_cast<PFN_vkVoidFunction>(vkEnumerateInstanceVersion)},
        {"vkEnumerateInstanceLayerProperties", reinterpret_cast<PFN_vkVoidFunction>(vkEnumerateInstanceLayerProperties)},
        {"vkEnumerateInstanceExtensionProperties", reinterpret_cast<PFN_vkVoidFunction>(vkEnumerateInstanceExtensionProperties)},
    };
    for (const auto& one : own) {
        if (std::strcmp(name, one.name) == 0) {
            return one.function;
        }
    }
    return driver() ? driver()->get(from, name) : nullptr;
}

PFN_vkVoidFunction vkGetDeviceProcAddr(VkDevice device, const char* name)
{
    return driver() ? find<PFN_vkGetDeviceProcAddr>("vkGetDeviceProcAddr")(device, name) : nullptr;
}

// ggml calls these two by name
void vkGetPhysicalDeviceFeatures2(VkPhysicalDevice device, VkPhysicalDeviceFeatures2* features)
{
    find<PFN_vkGetPhysicalDeviceFeatures2>("vkGetPhysicalDeviceFeatures2")(device, features);
}

void vkCmdCopyBuffer(VkCommandBuffer commands, VkBuffer from, VkBuffer to, uint32_t count, const VkBufferCopy* regions)
{
    static const auto copy = find<PFN_vkCmdCopyBuffer>("vkCmdCopyBuffer");
    copy(commands, from, to, count, regions);
}

} // extern "C"
