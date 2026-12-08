#include "VulkanLoader.hpp"
#include <mutex>
#include <string>

#if defined(_WIN32)
    #define WIN32_LEAN_AND_MEAN
    #define NOMINMAX
    #include <windows.h>
#else
    #include <dlfcn.h>
#endif

namespace aurea::vk {

#define AUREA_VK_DEFINE(name) PFN_##name name = nullptr;
AUREA_VK_GLOBAL_FUNCTIONS(AUREA_VK_DEFINE)
#undef AUREA_VK_DEFINE

PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr = nullptr;

namespace {
#if defined(_WIN32)
HMODULE g_library = nullptr;
#else
void* g_library = nullptr;
#endif
} // namespace

bool load_library() noexcept {
    // Initialization only; immutable bootstrap dispatch remains alive for all owners.
    static std::mutex initialization;
    std::lock_guard<std::mutex> lock(initialization);
    static bool initialized = false;
    if (initialized) return true;
    if (!vkGetInstanceProcAddr) {
#if defined(_WIN32)
    g_library = LoadLibraryA("vulkan-1.dll");
    if (!g_library) return false;
    vkGetInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
        reinterpret_cast<void*>(GetProcAddress(g_library, "vkGetInstanceProcAddr")));
#else
    g_library = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    if (!g_library) g_library = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!g_library) return false;
    vkGetInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(g_library, "vkGetInstanceProcAddr"));
#endif
    }
    if (!vkGetInstanceProcAddr) return false;
#define AUREA_VK_LOAD_GLOBAL(name) name = reinterpret_cast<PFN_##name>(vkGetInstanceProcAddr(nullptr, #name));
    AUREA_VK_GLOBAL_FUNCTIONS(AUREA_VK_LOAD_GLOBAL)
#undef AUREA_VK_LOAD_GLOBAL
    initialized = vkCreateInstance && vkEnumerateInstanceExtensionProperties
        && vkEnumerateInstanceLayerProperties;
    return initialized;
}

#if defined(_WIN32)
namespace {
/// A pasta mais nova do Edge/WebView2 que tem o SwiftShader. Só Arquivos de
/// Programas: lá quem grava é o instalador da Microsoft, com administrador.
std::wstring find_software_library() {
    std::wstring best;
    FILETIME newest{};
    for (const wchar_t* variable : {L"ProgramFiles(x86)", L"ProgramFiles"}) {
        wchar_t root[MAX_PATH]{};
        const DWORD n = GetEnvironmentVariableW(variable, root, MAX_PATH);
        if (!n || n >= MAX_PATH) continue;
        for (const wchar_t* product : {L"\\Microsoft\\EdgeWebView\\Application\\", L"\\Microsoft\\Edge\\Application\\", L"\\Google\\Chrome\\Application\\"}) {
            const std::wstring dir = std::wstring(root) + product;
            WIN32_FIND_DATAW item{};
            const HANDLE find = FindFirstFileW((dir + L"*").c_str(), &item);
            if (find == INVALID_HANDLE_VALUE) continue;
            do {
                if (!(item.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || item.cFileName[0] < L'0' || item.cFileName[0] > L'9') continue;
                const std::wstring file = dir + item.cFileName + L"\\vk_swiftshader.dll";
                if (GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
                if (best.empty() || CompareFileTime(&item.ftLastWriteTime, &newest) > 0) { best = file; newest = item.ftLastWriteTime; }
            } while (FindNextFileW(find, &item));
            FindClose(find);
        }
    }
    return best;
}
} // namespace

bool load_software_library() noexcept {
    static std::mutex loading;
    std::lock_guard<std::mutex> lock(loading);
    static bool loaded = false;
    if (loaded) return true;
    try {
        const std::wstring file = find_software_library();
        const HMODULE library = file.empty() ? nullptr : LoadLibraryExW(file.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (!library) return false;
        auto get = reinterpret_cast<PFN_vkGetInstanceProcAddr>(reinterpret_cast<void*>(GetProcAddress(library, "vkGetInstanceProcAddr")));
        if (!get) get = reinterpret_cast<PFN_vkGetInstanceProcAddr>(reinterpret_cast<void*>(GetProcAddress(library, "vk_icdGetInstanceProcAddr")));
        if (!get) return false;
        vkGetInstanceProcAddr = get;
#define AUREA_VK_LOAD_GLOBAL(name) name = reinterpret_cast<PFN_##name>(get(nullptr, #name));
        AUREA_VK_GLOBAL_FUNCTIONS(AUREA_VK_LOAD_GLOBAL)
#undef AUREA_VK_LOAD_GLOBAL
        loaded = vkCreateInstance && vkEnumerateInstanceExtensionProperties && vkEnumerateInstanceLayerProperties;
    } catch (...) {
        return false;
    }
    return loaded;
}
#endif

void load_instance(VkInstance instance, InstanceDispatch& functions) noexcept {
#define AUREA_VK_LOAD_INSTANCE(name) functions.name = reinterpret_cast<PFN_##name>(vkGetInstanceProcAddr(instance, #name));
    AUREA_VK_INSTANCE_FUNCTIONS(AUREA_VK_LOAD_INSTANCE)
    AUREA_VK_PLATFORM_INSTANCE_FUNCTIONS(AUREA_VK_LOAD_INSTANCE)
#undef AUREA_VK_LOAD_INSTANCE
}

void load_device(const InstanceDispatch& instanceFunctions, VkDevice device, DeviceDispatch& functions) noexcept {
#define AUREA_VK_LOAD_DEVICE(name) functions.name = reinterpret_cast<PFN_##name>(instanceFunctions.vkGetDeviceProcAddr(device, #name));
    AUREA_VK_DEVICE_FUNCTIONS(AUREA_VK_LOAD_DEVICE)
    AUREA_VK_PLATFORM_DEVICE_FUNCTIONS(AUREA_VK_LOAD_DEVICE)
#undef AUREA_VK_LOAD_DEVICE
}

} // namespace aurea::vk
