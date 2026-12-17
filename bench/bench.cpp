// Benchmark: PoolAllocator vs std::allocator on repeated allocate/release.
//
// The workload is std::list, because a list allocates exactly one node per
// element -- the single-block pattern a fixed-block pool exists to serve.
// (std::vector would be a dishonest benchmark here: it asks for contiguous
// runs, which the pool cannot serve, so it would route through the fallback
// and measure nothing.)
//
// Each round builds a list, then tears it down, which is the churn case:
// blocks are returned and immediately reused, so the pool should never touch
// the OS after construction while std::allocator keeps calling into malloc.
//
// Reported numbers are the MEDIAN of several repetitions. The median rather
// than the mean because a scheduler hiccup on a shared CI runner skews a mean
// badly and a median barely at all. Run it yourself before quoting it: these
// figures are machine-specific and a CI runner is a noisy place to measure.

#include "pool_allocator.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <list>
#include <vector>

using Clock = std::chrono::steady_clock;

static double ms_since(Clock::time_point t0) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
}

// Returned so the optimiser cannot delete the loop that produced it.
static long long g_sink = 0;

template <typename ListT>
static double run_rounds(ListT& lst, int rounds, int n) {
    Clock::time_point t0 = Clock::now();
    for (int r = 0; r < rounds; ++r) {
        for (int i = 0; i < n; ++i) lst.push_back(i);
        for (int v : lst) g_sink += v;
        lst.clear();
    }
    return ms_since(t0);
}

static double median(std::vector<double> v) {
    std::sort(v.begin(), v.end());
    const std::size_t m = v.size() / 2;
    return (v.size() % 2) ? v[m] : (v[m - 1] + v[m]) / 2.0;
}

int main() {
    const int n = 20000;       // elements per round
    const int rounds = 50;     // build/teardown cycles per repetition
    const int reps = 7;        // repetitions, for the median

    std::printf("n=%d per round, %d rounds per rep, %d reps, median reported\n\n",
                n, rounds, reps);

    std::vector<double> std_times, pool_times;

    for (int rep = 0; rep < reps; ++rep) {
        {
            std::list<int> lst;
            std_times.push_back(run_rounds(lst, rounds, n));
        }
        {
            // Arena sized to the peak: one block per node, plus headroom so the
            // measurement is of the pool and not of the fallback path.
            pa::FixedBlockPool pool(64, n + 16);
            using Alloc = pa::PoolAllocator<int>;
            std::list<int, Alloc> lst{Alloc(pool)};
            pool_times.push_back(run_rounds(lst, rounds, n));
        }
    }

    const double s = median(std_times);
    const double p = median(pool_times);

    std::printf("std::allocator   %8.2f ms\n", s);
    std::printf("PoolAllocator    %8.2f ms\n", p);
    std::printf("speedup          %8.2fx\n", s / p);
    std::printf("\n(sink %lld -- ignore, exists to keep the loop alive)\n", g_sink);
    return 0;
}
