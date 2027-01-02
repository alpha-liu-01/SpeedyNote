// Qualcomm's library for its NPU, libcdsprpc.so, where llama.cpp's part for the NPU looks for it.
//
// An app may use that library, but a program that an app starts doesn't find it: it is in the folder of the phone's maker.
// Android's own way there is android_load_sphal_library(). This library has the expected name, opens the real one in that
// way, and passes each call on. It is loaded before llama.cpp's (LargeModel.cpp), which then takes it.

#include <cstddef>
#include <cstdint>
#include <dlfcn.h>

#define PUBLIC __attribute__((visibility("default")))

#define NAMES(EACH) \
    EACH(rpcmem_alloc) EACH(rpcmem_alloc2) EACH(rpcmem_free) EACH(rpcmem_to_fd) EACH(fastrpc_mmap) EACH(fastrpc_munmap) \
    EACH(dspqueue_create) EACH(dspqueue_close) EACH(dspqueue_export) EACH(dspqueue_write) EACH(dspqueue_read) \
    EACH(dspqueue_read_noblock) EACH(remote_handle64_open) EACH(remote_handle64_invoke) EACH(remote_handle64_close) \
    EACH(remote_handle_control) EACH(remote_handle64_control) EACH(remote_session_control) EACH(remote_system_request)

extern "C" {
#define PLACE(name) __attribute__((visibility("hidden"))) void* real_##name = nullptr;
NAMES(PLACE)

// Jumps to the real one with everything as it came, whatever its parameters are
#define PASS_ON(name) \
    __asm__(".text\n.globl " #name "\n.type " #name ", %function\n.balign 16\n" #name ":\n" \
            "  hint #34\n  adrp x16, real_" #name "\n  ldr x16, [x16, :lo12:real_" #name "]\n  br x16\n.size " #name ", . - " #name "\n");
NAMES(PASS_ON)
void rpcmem_alloc();  // the one from above
}

namespace {

// Older phones don't have these three
void* allocate(int heap, uint32_t flags, size_t size)
{
    return reinterpret_cast<void* (*)(int, uint32_t, int)>(real_rpcmem_alloc)(heap, flags, int(size));
}

int readNow(void* queue, uint32_t* flags, uint32_t mostBuffers, uint32_t* buffers, void* list, uint32_t longest, uint32_t* length, uint8_t* message)
{
    using Read = int (*)(void*, uint32_t*, uint32_t, uint32_t*, void*, uint32_t, uint32_t*, uint8_t*, uint32_t);
    return reinterpret_cast<Read>(real_dspqueue_read)(queue, flags, mostBuffers, buffers, list, longest, length, message, 0);
}

int notThere()
{
    return 0x14;  // AEE_EUNSUPPORTED
}

bool open()
{
    void* const support = dlopen("libvndksupport.so", RTLD_NOW);
    const auto load = support ? reinterpret_cast<void* (*)(const char*, int)>(dlsym(support, "android_load_sphal_library")) : nullptr;
    void* library = load ? load("libcdsprpc.so", RTLD_NOW | RTLD_LOCAL) : nullptr;
    // Where there is no special way, that finds this library by its name, which would call itself without an end
    const auto isReal = [&library] {
        void* const one = library ? dlsym(library, "rpcmem_alloc") : nullptr;
        return one && one != reinterpret_cast<void*>(rpcmem_alloc);
    };
    if (!isReal()) {
        library = dlopen("/vendor/lib64/libcdsprpc.so", RTLD_NOW | RTLD_LOCAL);
    }
    if (!isReal()) {
        return false;
    }
#define FIND(name) real_##name = dlsym(library, #name);
    NAMES(FIND)
    if (!real_rpcmem_alloc2) {
        real_rpcmem_alloc2 = reinterpret_cast<void*>(allocate);
    }
    if (!real_dspqueue_read_noblock && real_dspqueue_read) {
        real_dspqueue_read_noblock = reinterpret_cast<void*>(readNow);
    }
    if (!real_remote_system_request) {
        real_remote_system_request = reinterpret_cast<void*>(notThere);
    }
#define IS_THERE(name) && real_##name
    return true NAMES(IS_THERE);
}

} // namespace

/// Whether this phone has one that can be used
extern "C" PUBLIC bool speedynote_npu()
{
    static const bool isOpen = open();
    return isOpen;
}
