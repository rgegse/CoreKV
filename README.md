# CoreKV

一个基于 LSM-Tree 的键值存储引擎，C++17 实现，参考了 LevelDB 的核心架构。

这是我边学边做的教学项目：目标是把 KV 数据库「写入 → 落盘 → 崩溃恢复」这条链路完整跑通，代码力求好读，不追求生产级的性能和健壮性。**不建议直接用于生产环境。**

## 为什么做这个

写 KV 数据库最难的不是「怎么存」，而是「崩溃之后怎么不丢、不坏」：

- 内存里的数据掉电就没了 → WAL 预写日志
- 磁盘文件越积越多 → SSTable 分层 + Compaction 合并
- 同一个 key 有多个版本 → 全局递增的 seq + 墓碑（tombstone）
- 进程被强杀后重启 → 重放 WAL + 读 Manifest 恢复

CoreKV 把这些环节串成一条能跑通的链路，每个模块都小到可以单独读。

## 整体架构

```
                写入                              读取
                 │                                │
                 ▼                                ▼
        ┌─────────────────┐              ┌─────────────────┐
        │     Engine      │              │     Engine      │
        │  Put/Get/Delete │              │  Put/Get/Delete │
        └───────┬─────────┘              └────────┬────────┘
                │ 先写日志                         │ 先查内存
        ┌───────▼─────────┐              ┌────────▼─────────┐
        │      WAL        │              │  MemTable / 跳表 │
        └───────┬─────────┘              └────────┬─────────┘
                │                                 │ 未命中
                │                        ┌────────▼─────────┐
                │                        │  SSTable（L0/L1）│
                │                        └────────┬─────────┘
                │                                 │
                └──────────► MemTable ◄───────────┘
                          满了刷成 L0，L0 太多就合并到 L1
```

## 模块

| 模块 | 作用 |
|------|------|
| Arena | 简单的分块内存池 |
| SkipList | 跳表，MemTable 的底层有序结构 |
| MemTable | 内存表，封装 SkipList，用 seq 区分版本 |
| WAL | 预写日志，带 CRC 校验，攒批落盘 + 恢复 |
| SSTable | 磁盘有序表，前缀压缩 + 重启点 + varint |
| BloomFilter | 布隆过滤器（教学扩展，暂未接入查询路径） |
| CountMinSketch | 频率统计（教学扩展） |
| Manifest | 元数据清单，记录 SSTable 结构，追加写 + 回放 |
| Compaction | 多路归并，同 key 保留最新版本 |
| Engine | 对外接口，串起上面所有模块 |

## 读写路径

```
写入：Put/Delete → WAL → MemTable →（写满）切为 immutable → 后台刷成 L0 SSTable
                                              →（L0 文件过多）合并到 L1
读取：Get → MemTable → immutable → SSTable（按 seq 取最新版本；墓碑表示已删除）
```

删除不真的删数据，而是写一个带版本号的墓碑，物理删除推迟到 Compaction 时做。

## 持久化与恢复

启动时先重放 WAL，把还没刷盘的写入恢复到 MemTable，再读 Manifest 重建 SSTable 的文件列表。

一个诚实的说明：WAL 为提升写吞吐采用攒批落盘（攒满 10 万条才写文件），强杀进程时最多可能丢失最后一批未刷盘的写入，正常退出时数据完整落盘。这是学习实现里对「写吞吐」和「崩溃安全」的简化取舍。

## 构建与测试

依赖：CMake ≥ 3.16，支持 C++17 的编译器。

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
cd build && ctest --output-on-failure
```

Windows + MinGW/MSYS2 下可以改用：

```bash
mkdir build && cd build
cmake .. -G "MinGW Makefiles"
mingw32-make corekv_test
./corekv_test.exe
```

`benchmark/bench.cpp` 里有一个简单压测程序，结果仅供参考。

## 网络服务（可选）

`socket server/` 下是一个零第三方依赖的 HTTP 服务，手撸 socket + HTTP 解析，把引擎暴露成 SET / GET / DEL：

```bash
g++ -std=c++17 -pthread -Iinclude \
  "socket server/stsr.cpp" "socket server/main.cpp" \
  build/libcorekv.a -o corekv_server

./corekv_server    # 监听 8080

curl "http://localhost:8080/set?key=name&value=corekv"
curl "http://localhost:8080/get?key=name"
curl "http://localhost:8080/del?key=name"
```

## 还没做的

- 高并发：目前一把大锁串行化读写
- 事务 / MVCC：只有单 key 的 Put / Get / Delete
- 大值分离、SSTable 压缩、按需读 block 和页缓存
- 严格的 fsync 和 Compaction 原子提交

这些是生产级 KV 数据库的标配，留作后续学习的方向。

## License

MIT
