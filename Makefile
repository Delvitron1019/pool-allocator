# Plain-make path, for when CMake is not around.
CXX ?= g++
CXXFLAGS ?= -std=c++14 -O2 -Wall -Wextra -Iinclude

all: test_pool bench

test_pool: tests/test_pool.cpp include/pool_allocator.hpp
	$(CXX) $(CXXFLAGS) tests/test_pool.cpp -o test_pool

bench: bench/bench.cpp include/pool_allocator.hpp
	$(CXX) $(CXXFLAGS) bench/bench.cpp -o bench

test: test_pool
	./test_pool

clean:
	rm -f test_pool bench *.exe

.PHONY: all test clean
