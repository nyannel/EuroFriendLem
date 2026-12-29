// MinGW-w64's libstdc++ config does not expose std::aligned_alloc even though
// the C++17 library code in VST3 SDK expects it (GCC mingw posix target).
// Provide the declaration for the SDK; the plug-in itself does not use
// DataExchange buffers.
#pragma once
#include <cstddef>
#if defined(__MINGW32__) && !defined(_MSC_VER)
#include <malloc.h>
namespace std {
inline void* aligned_alloc(std::size_t alignment, std::size_t size) {
    const std::size_t a = alignment < sizeof(void*) ? sizeof(void*) : alignment;
    return ::_aligned_malloc(size, a);
}
}  // namespace std
#endif
