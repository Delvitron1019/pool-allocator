# Fixed-Block Pool Allocator

A single-header C++ pool allocator: fixed-size blocks, free-list reuse over a
preallocated arena, written to the standard `Allocator` interface so container
code compiles against either this or `std::allocator`.

```cpp
#include "pool_allocator.hpp"

pa::FixedBlockPool pool(64, 4096);              // 4096 blocks of 64 bytes
std::list<int, pa::PoolAllocator<int>> lst{pa::PoolAllocator<int>(pool)};
```

## Why it is faster

A general-purpose allocator has to serve requests of any size. That means
tracking the size of each block, searching for one that fits, and splitting or
coalescing as the heap fragments.

If every block is the same size, none of that applies. Any free block will
satisfy any request, so:

- **allocate** = pop the head of the free list
- **deallocate** = push onto the front of the free list

Both are a few instructions, neither searches, and neither calls into the OS
after construction. The arena is one allocation up front.

The free list costs no extra memory. A block is only on the list while it is
unused, so the next pointer is stored in the block's own first bytes — the list
is threaded through the storage it manages.

## Design notes

**Minimum block size.** A block must be at least `sizeof(void*)`, or it cannot
hold its own free-list link. Requests smaller than that are rounded up.

**Alignment.** Block size is rounded up to the requested alignment and the
arena start is aligned, so every block is suitable for the type stored in it.

**Reading the link.** The next pointer is read and written with `memcpy` rather
than a cast. While a block is in use it holds an object of some other type, and
reinterpreting those bytes as a pointer afterwards is only well defined through
a copy.

**Exhaustion is not fatal.** `FixedBlockPool::allocate` returns `nullptr` when
the arena is spent; `PoolAllocator` then falls back to `::operator new`. The
container keeps working, just without the win. Correctness does not depend on
sizing the arena correctly — only performance does.

**Multi-block requests.** `allocate(n)` with `n > 1` goes straight to the
fallback. A fixed-block pool cannot serve contiguous runs, so `std::vector`
will nearly always bypass it. This is a property of the design, not a bug —
node-based containers are the intended workload.

**The allocator does not own the pool.** It holds a reference. Rebinding is the
reason: a `std::list<T>` never allocates a `T`, it allocates an internal node
type, and the rebound allocator has to land on the same arena. Two allocators
compare equal exactly when they share a pool.

## Scope

Single-threaded. No locking, no atomics — adding them would cost most of what
the design buys. The arena is fixed at construction and does not grow.

## Build

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
./build/bench
```

Or without CMake:

```sh
make test
make bench && ./bench
```

Requires a C++14 compiler. CI builds and runs the tests on Linux, Windows and
macOS on every push.

## Tests

`tests/test_pool.cpp` — no framework, just assertions and a non-zero exit.
Covers block reuse, exhaustion and recovery, non-overlapping distinct blocks,
alignment, minimum block size, foreign-pointer rejection, the high-water mark,
rebinding through `std::list`, the fallback path when the arena is exhausted,
and allocator equality.

## Benchmark

`bench/bench.cpp` compares `PoolAllocator` against `std::allocator` on repeated
build-and-teardown of a `std::list`, reporting the median of several
repetitions.

Numbers are machine-specific and a CI runner is a noisy place to measure. Run
it on your own hardware before quoting it.
