# CoreKV

基于 LSM-Tree 的键值存储引擎，C++17 实现，对标 LevelDB 的核心架构。这是一个教学向项目，用于理解一个 KV 数据库在 SQL 之下是如何存储、持久化与恢复的。

## 模块结构

| 模块 | 作用 |
|------|------|
| Arena | 内存池分配器（bump allocation + 对齐 + 大块 fallback） |
| SkipList | 跳表，MemTable 的底层有序结构 |
| MemTable | 内存表，封装 SkipList，InternalKey 编码实现 key 覆盖 |
| WAL | 预写日志（Write-Ahead Log），CRC32 校验，持久化 + 恢复 |
| SSTable | 磁盘有序表，前缀压缩 + 重启点 + varint 编码 |
| BloomFilter | 布隆过滤器，加速 key 是否存在的判定 |
| CountMinSketch | Count-Min Sketch，频率统计（教学扩展） |
| Manifest | 元数据清单，记录 SSTable 文件结构，追加写 + 回放 |
| Compaction | 多路归并合并，同 key 去重（版本号大者胜出） |
| Engine | 对外接口层，串起全部模块，提供 Put / Get / Delete |

## 核心设计

- **写入流程**：`Put` → 先写 WAL（带版本号）→ 写 MemTable → 内存超阈值 flush 成 L0 的 SSTable → L0 文件数达阈值触发 Compaction 合并到 L1
- **读取流程**：`Get` → 先查 MemTable → 遍历 SSTable 比较版本号取最新，命中即停
- **版本号（seq）**：每次写分配一个全局递增的版本号，删除墓碑也带版本号，用于区分同 key 的新旧版本
- **删除**：写 tombstone（墓碑），物理删除推迟到 Compaction
- **持久化与恢复**：启动时重放 WAL 恢复未刷盘的数据，Manifest 自动 Recover SSTable 结构。注意：为提升写吞吐，WAL 采用攒批落盘，进程被强杀（如 `kill -9`）时最多丢失一个未刷盘的批次；正常退出时数据完整落盘

## 构建与测试

依赖：CMake ≥ 3.16，支持 C++17 的编译器（g++ 9+ / MinGW / clang 均可）。

```bash
# Linux / macOS
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)

# 跑测试
cd build && ctest --output-on-failure

# 跑性能基准（10 万条）
./corekv_bench ./bench_data 100000
```

在 Windows + MinGW/MSYS2 下开发时，可改用：

```bash
mkdir build && cd build
cmake .. -G "MinGW Makefiles"
mingw32-make corekv_test
./corekv_test.exe
```

## 测试

42 个单元测试，覆盖所有模块，不依赖 gtest，使用极简自研测试框架（`tests/test_framework.h`）。

## 性能基准

完整数据与口径说明见 [benchmark/PERFORMANCE.md](benchmark/PERFORMANCE.md)。

10 万条实测吞吐（Linux）：

| 场景 | 吞吐 |
|------|------|
| 顺序写 | 521,766 ops/s |
| 随机写 | 301,982 ops/s |
| 随机读 | 363,615 ops/s |
| 覆盖写 | 247,304 ops/s |

