// Keep replacement allocation functions out of the code exercising them.
// Optimizing callers must see the same new/delete interface as the planner.
#include <cstdlib>
#include <new>

namespace acceptance {
void record_allocation(std::size_t size) noexcept;
}

void* operator new(std::size_t size) {
    acceptance::record_allocation(size);
    if (auto* p = std::malloc(size ? size : 1))
        return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t size) {
    return ::operator new(size);
}
void operator delete(void* ptr) noexcept {
    std::free(ptr);
}
void operator delete[](void* ptr) noexcept {
    std::free(ptr);
}
void operator delete(void* ptr, std::size_t) noexcept {
    std::free(ptr);
}
void operator delete[](void* ptr, std::size_t) noexcept {
    std::free(ptr);
}
