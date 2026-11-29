# ============================================================================
# CoreKV —— 基于 LSM-Tree 的键值存储引擎（教学实现）
#
# 对标 LevelDB 的核心架构，包含：
#   - SkipList 内存表 + Arena 内存池
#   - WAL 日志（崩溃恢复）
#   - SSTable 编码格式（前缀压缩 + 重启点）
#   - 多层级合并 Compaction + Manifest 元数据
# ============================================================================

cmake_minimum_required(VERSION 3.16)
project(corekv LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(CMAKE_CXX_FLAGS_RELEASE "-O2")

# 静态库：corekv
add_library(corekv
  src/status.cpp
  src/arena.cpp
  src/skiplist.cpp
  src/wal.cpp
  src/memtable.cpp
  src/sstable.cpp
  src/bloom_filter.cpp
  src/count_min_sketch.cpp
  src/manifest.cpp
  src/compaction.cpp
  src/engine.cpp
)

target_include_directories(corekv PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)

# 开启测试
enable_testing()
add_executable(corekv_test
  tests/test_main.cpp
  tests/test_arena.cpp
  tests/test_skiplist.cpp
  tests/test_wal_memtable.cpp
  tests/test_sstable.cpp
  tests/test_bloom.cpp
  tests/test_count_min.cpp
  tests/test_manifest.cpp
  tests/test_compaction.cpp
  tests/test_engine.cpp
)
target_link_libraries(corekv_test PRIVATE corekv)
add_test(NAME corekv_test COMMAND corekv_test)

# 性能基准测试（benchmark）
add_executable(corekv_bench
  benchmark/bench.cpp
)
target_link_libraries(corekv_bench PRIVATE corekv)
