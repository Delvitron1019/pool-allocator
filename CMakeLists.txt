cmake_minimum_required(VERSION 3.10)
project(pool_allocator CXX)

set(CMAKE_CXX_STANDARD 14)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

add_library(pool_allocator INTERFACE)
target_include_directories(pool_allocator INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)

add_executable(test_pool tests/test_pool.cpp)
target_link_libraries(test_pool PRIVATE pool_allocator)

add_executable(bench bench/bench.cpp)
target_link_libraries(bench PRIVATE pool_allocator)

enable_testing()
add_test(NAME unit COMMAND test_pool)
