// pool_allocator.hpp -- a fixed-block pool allocator with a free list.
//
// The idea is narrow on purpose. A general allocator has to serve requests of
// any size, so it keeps size metadata and has to search or split. If every
// block is the same size, none of that is needed: a freed block is
// interchangeable with every other freed block, so "find a free block" is just
// "pop the head of a list", and "release a block" is "push it on the front".
// Both are a handful of instructions and neither touches the OS.
//
// The free list costs no extra memory. A block is only on the list while it is
// unused, so the first bytes of the block itself hold the next pointer. The
// list is threaded through the storage it manages.
//
// Scope: single-threaded, no synchronisation. Arena is fixed at construction
// and never grows.

#ifndef POOL_ALLOCATOR_HPP
#define POOL_ALLOCATOR_HPP

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>
#include <vector>

namespace pa {

// ---------------------------------------------------------------------------
// FixedBlockPool -- untyped engine. Hands out blocks of one fixed size.
// ---------------------------------------------------------------------------
class FixedBlockPool {
public:
    // block_size is rounded up so every block can hold a pointer (needed by the
    // free list) and stays aligned for the type being stored in it.
    FixedBlockPool(std::size_t block_size, std::size_t block_count,
                   std::size_t alignment = alignof(std::max_align_t))
        : block_size_(round_up(block_size < sizeof(void*) ? sizeof(void*) : block_size,
                               alignment)),
          block_count_(block_count),
          alignment_(alignment),
          arena_(nullptr),
          free_head_(nullptr),
          live_(0),
          high_water_(0) {
        if (block_count_ == 0) return;

        // One allocation up front. After this the pool never calls the OS again.
        // operator new is used rather than malloc so a failure throws bad_alloc
        // like the rest of the C++ allocation machinery.
        const std::size_t bytes = block_size_ * block_count_ + alignment_;
        raw_ = static_cast<unsigned char*>(::operator new(bytes));

        // Align the usable start of the arena by hand; std::align needs a
        // mutable size argument, so keep a local copy.
        void* p = raw_;
        std::size_t space = bytes;
        void* aligned = std::align(alignment_, block_size_ * block_count_, p, space);
        arena_ = static_cast<unsigned char*>(aligned);

        // Thread the free list through the arena: every block points at the
        // next, the last points at null. Built back to front so that the list
        // comes out in ascending address order, which is marginally kinder to
        // the prefetcher on a fresh pool.
        free_head_ = nullptr;
        for (std::size_t i = block_count_; i-- > 0;) {
            unsigned char* block = arena_ + i * block_size_;
            push_free(block);
        }
    }

    ~FixedBlockPool() { ::operator delete(raw_); }

    FixedBlockPool(const FixedBlockPool&) = delete;
    FixedBlockPool& operator=(const FixedBlockPool&) = delete;

    FixedBlockPool(FixedBlockPool&& other) noexcept { move_from(other); }
    FixedBlockPool& operator=(FixedBlockPool&& other) noexcept {
        if (this != &other) {
            ::operator delete(raw_);
            move_from(other);
        }
        return *this;
    }

    // Pop the head of the free list. Returns null when exhausted -- the caller
    // decides whether that is fatal or a cue to fall back to the heap.
    void* allocate() {
        if (free_head_ == nullptr) return nullptr;
        void* block = free_head_;
        free_head_ = next_of(free_head_);
        ++live_;
        if (live_ > high_water_) high_water_ = live_;
        return block;
    }

    // Push a block back on the front. No coalescing, no search: this is why
    // release is constant time regardless of how fragmented the usage was.
    void deallocate(void* p) {
        if (p == nullptr) return;
        push_free(static_cast<unsigned char*>(p));
        --live_;
    }

    bool owns(const void* p) const {
        const unsigned char* c = static_cast<const unsigned char*>(p);
        return arena_ != nullptr && c >= arena_ &&
               c < arena_ + block_size_ * block_count_;
    }

    std::size_t block_size() const { return block_size_; }
    std::size_t block_count() const { return block_count_; }
    std::size_t live() const { return live_; }
    std::size_t high_water() const { return high_water_; }

    std::size_t free_count() const {
        std::size_t n = 0;
        for (unsigned char* p = free_head_; p != nullptr; p = next_of(p)) ++n;
        return n;
    }

private:
    static std::size_t round_up(std::size_t n, std::size_t to) {
        return (n + to - 1) / to * to;
    }

    // The next pointer lives in the first sizeof(void*) bytes of a free block.
    // memcpy rather than a cast through a pointer-to-pointer: the block holds
    // an object of a different type while it is in use, and reading it as a
    // pointer afterwards is only well defined through a copy of the bytes.
    static unsigned char* next_of(unsigned char* block) {
        unsigned char* nxt;
        std::memcpy(&nxt, block, sizeof(nxt));
        return nxt;
    }

    void push_free(unsigned char* block) {
        std::memcpy(block, &free_head_, sizeof(free_head_));
        free_head_ = block;
    }

    void move_from(FixedBlockPool& o) {
        block_size_ = o.block_size_;
        block_count_ = o.block_count_;
        alignment_ = o.alignment_;
        raw_ = o.raw_;
        arena_ = o.arena_;
        free_head_ = o.free_head_;
        live_ = o.live_;
        high_water_ = o.high_water_;
        o.raw_ = nullptr;
        o.arena_ = nullptr;
        o.free_head_ = nullptr;
        o.block_count_ = 0;
        o.live_ = 0;
    }

    std::size_t block_size_;
    std::size_t block_count_;
    std::size_t alignment_;
    unsigned char* raw_ = nullptr;
    unsigned char* arena_;
    unsigned char* free_head_;
    std::size_t live_;
    std::size_t high_water_;
};

// ---------------------------------------------------------------------------
// PoolAllocator<T> -- the standard Allocator interface over a shared pool.
//
// Written so container code compiles against either this or std::allocator.
// The pool is held by reference, not owned: rebinding (which every node-based
// container does -- a std::list<T> never allocates a T, it allocates an
// internal node type) must land on the same arena, and copies of the allocator
// have to share state for that to work.
//
// allocate(n) with n > 1 falls back to ::operator new. A fixed-block pool
// cannot serve contiguous runs, so std::vector will route through the fallback
// almost always; that is expected, and it is why the benchmark uses std::list
// to show the pool doing its job.
// ---------------------------------------------------------------------------
template <typename T>
class PoolAllocator {
public:
    using value_type = T;

    template <typename U>
    struct rebind {
        using other = PoolAllocator<U>;
    };

    explicit PoolAllocator(FixedBlockPool& pool) noexcept : pool_(&pool) {}

    template <typename U>
    PoolAllocator(const PoolAllocator<U>& other) noexcept : pool_(other.pool()) {}

    T* allocate(std::size_t n) {
        if (n == 1) {
            if (void* p = pool_->allocate()) return static_cast<T*>(p);
            // Pool exhausted. Falling back keeps the allocator correct rather
            // than merely fast: the container still works, just without the win.
        }
        return static_cast<T*>(::operator new(n * sizeof(T)));
    }

    void deallocate(T* p, std::size_t n) noexcept {
        if (n == 1 && pool_->owns(p)) {
            pool_->deallocate(p);
            return;
        }
        ::operator delete(p);
    }

    FixedBlockPool* pool() const noexcept { return pool_; }

    // Two allocators are interchangeable exactly when they share an arena --
    // memory from one must be returnable to the other.
    template <typename U>
    bool operator==(const PoolAllocator<U>& o) const noexcept {
        return pool_ == o.pool();
    }
    template <typename U>
    bool operator!=(const PoolAllocator<U>& o) const noexcept {
        return !(*this == o);
    }

private:
    FixedBlockPool* pool_;
};

}  // namespace pa

#endif  // POOL_ALLOCATOR_HPP
