#pragma once

// Stands in for Grand Central Dispatch's dispatch_apply in the pixel routines brought over from Compositor's C files
// (Rendering/*.c), which run their bands with it: `body(index)` for every index below `count`, spread across the cores,
// returning once all are done.
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <thread>
#include <vector>

namespace pe::pixels {

template <typename Body>
void dispatchApply(size_t count, Body&& body) {
    if (count == 0) return;
    const size_t workers = std::min<size_t>(count, std::max(1u, std::thread::hardware_concurrency()));
    if (workers <= 1) {
        for (size_t i = 0; i < count; ++i) body(i);
        return;
    }
    std::atomic<size_t> next{0};
    const auto run = [&] {
        for (size_t i = next++; i < count; i = next++) body(i);
    };
    std::vector<std::thread> threads;
    threads.reserve(workers - 1);
    for (size_t i = 1; i < workers; ++i) threads.emplace_back(run);
    run();
    for (std::thread& thread : threads) thread.join();
}

// C's malloc, calloc and realloc, whose results convert to any pointer type as they do in C.
struct AnyPointer {
    void* pointer;
    template <typename T>
    operator T*() const { return static_cast<T*>(pointer); }
    explicit operator bool() const { return pointer != nullptr; }
};
inline AnyPointer anyMalloc(size_t size) { return {std::malloc(size)}; }
inline AnyPointer anyCalloc(size_t count, size_t size) { return {std::calloc(count, size)}; }
inline AnyPointer anyRealloc(void* pointer, size_t size) { return {std::realloc(pointer, size)}; }

} // namespace pe::pixels
