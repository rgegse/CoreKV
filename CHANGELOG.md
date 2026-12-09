# CoreKV 更新日志

这份日志记录每一次较大的改动，重点写清楚**为什么改、怎么改、数据变化、踩了什么坑**。
目的是隔一段时间回来看，也能快速跟上项目状态。

阅读建议：每条改动都按固定结构写——

- **背景**：改动前存在什么问题（不是「我想优化」，而是「具体哪里慢/错」）
- **改法**：核心思路和关键代码位置
- **数据**：benchmark 前后对比（同一台机器、同一数据量）
- **踩坑**：过程中遇到的 bug 和修法（这部分最有价值）

---

## 目录

- [2026-12-09 · BloomFilter 接入读路径](#2026-12-09--bloomfilter-接入读路径) — **未提交**
- [2026-12-04 · flush 后台异步化 + manifest 锁内化](#2026-12-04--flush-后台异步化--manifest-锁内化) — 已提交 `88da225`
- [2026-12-03 · 手撸 socket + HTTP 网络服务](#2026-12-03--手撸-socket--http-网络服务) — 已提交 `4eceba9`
- [2026-12-03 · 加锁支持多线程](#2026-12-03--加锁支持多线程) — 已提交 `91a8a51`
- [2026-11-28 · seq 版本号机制修复正确性 bug](#2026-11-28--seq-版本号机制修复正确性-bug) — 已提交 `8f8f870`

---

## 2026-12-09 · BloomFilter 接入读路径

**状态：未提交**（工作区改动，改了 4 个文件）

### 背景

做「距离勉强能用还差什么」的差距分析时发现一个反直觉的事实：**BloomFilter 模块早就写好了，但完全没接入读路径。**

用 grep 搜 `src/` 全部源码，`bloom_filter` 只出现在它自己的实现文件里，
`GetFromSSTable` 里一次都没调用。后果是 `Get` 要遍历 manifest 里所有 SSTable 文件，
逐个打开、二分定位、块内线性扫描。文件数量一多（L0 堆 10 个文件），
读一次 key 就要做 10 次文件查找——这就是 LSM 的**读放大**问题。

同时发现 BloomFilter 本身有个隐藏缺陷：位图大小是**固定**的。

```cpp
// 改动前：位图大小写死
bits_ = bits_per_key * 1024;   // 恒为 10240 bit，等于硬编码假设 1024 个 key
```

现有单元测试只加 1000 个 key，正好卡在 1024 的假设上所以能过——这是巧合。
实际 SSTable 的 key 数量是任意的：10 万个 key 塞进 10240 bit 的位图，
位图会被塞满，误报率趋近 100%，过滤器彻底失效。

### 改法

**1. 位图大小随 key 数量伸缩**（`bloom_filter.h` / `bloom_filter.cpp`）

```cpp
// 改动后
explicit BloomFilter(int bits_per_key = 10, size_t key_count = 1024);
// 位图 bit 数 = bits_per_key * key_count，下限 64 bit（避免小表退化成全 1）
```

默认 `key_count = 1024` 保持向后兼容，旧的单元测试不用改也能过。

**2. SSTable 落盘格式扩展**（`sstable.cpp`）

```
改动前：[data blocks][index block][footer 16B]

改动后：[data blocks][index block][filter block][footer 28B]
                                    ├─ bits 4B
                                    └─ 位图 bytes...
        footer: [magic 8B][index_offset 8B][filter_offset 8B][filter_size 4B]
```

`Build` 时遍历所有 key 填 filter 并落盘；`Open` 时解析回来。

**3. 读路径接入**（`sstable.cpp` 的 `SSTable::Get`）

```cpp
bool SSTable::Get(const Slice& key, ...) const {
  // 先查 filter：说「一定没有」就直接返回，跳过二分定位 + 块内扫描
  if (has_filter_ && !filter_.MayContain(key)) {
    return false;
  }
  // ...原有的二分定位 + 线性查找
}
```

关键性质：**布隆过滤器没有假阴性**——filter 说不存在，就一定不存在，可安全跳过。
假阳性只会多走一次正常查找，不影响正确性。

**4. 向后兼容**

老格式文件（16 字节 footer）仍能正常打开，`has_filter_` 保持 `false`，
退化为不查 filter，行为与接入前完全一致。

### 数据

Windows 实机，10 万条，Release 构建：

| 场景 | 接入前 | 接入后 | 变化 |
|------|--------|--------|------|
| **随机读** | 107,671 ops/s | **163,012 ops/s** | **+51%** |
| 顺序写 | 257,295 | 246,245 | -4%（噪声） |
| 随机写 | 230,296 | 226,728 | -2%（噪声） |
| 覆盖写 | 162,270 | 156,009 | -4%（噪声） |

写路径的微小波动在噪声范围内（写路径本来就不查 filter）。
**42/42 测试通过，随机读命中 100000/100000。**

### 跨平台验证（Linux 云服务器，2026-12-09）

在 64 核云服务器上重新 Release 构建，`ctest` 全部通过，benchmark 跑 3 轮取中位数：

| 场景 | 中位数吞吐 | 平均吞吐 | 范围 | 中位数延迟 |
|------|-----------|---------|------|-----------|
| 顺序写 | 548,213 ops/s | 544,700 | 530k–556k | 1.82 µs/op |
| 随机写 | 394,557 ops/s | 395,030 | 394k–396k | 2.53 µs/op |
| 随机读 | 611,407 ops/s | 616,672 | 610k–629k | 1.64 µs/op |
| 覆盖写 | 375,409 ops/s | 351,736 | **243k–437k** | 2.66 µs/op |

随机读 3 轮都是 100000/100000 命中。

环境：Linux x86_64、g++ 13.3 `-O2`、64 核、246 GiB 内存、overlayfs；
数据目录约 9.2 MB。

**结论**：

- 顺序写、随机写、随机读稳定在 40 万～60 万 ops/s，波动范围窄。
- **随机读最快**（611k，1.64 µs/op），印证 BloomFilter + table_cache 查找路径有效。
- **覆盖写波动明显**（243k–437k，约 1.8 倍差距），平均吞吐（351,736）低于中位数
  （375,409），说明少数慢轮次拉低均值。符合 Compaction 触发时机、页缓存、
  文件系统调度带来的抖动。

**口径提醒**：这次是「云服务器 64 核」+「新代码」，而 `benchmark/PERFORMANCE.md`
里的旧 Linux 虚拟机数据是「共享宿主虚拟机」+「旧代码（同步 flush、无 BloomFilter）」。
两者硬件和代码都不同，**差异不能全部归因为代码改进**。要严格归因需在同一台机器上
切 git 版本对比。

### 重要：写吞吐 ≠ 持久化性能

本基准的写是 `fwrite` + `fflush`，**只保证数据进入 OS 页缓存，不等价于 `fsync` 真正落盘**。

在 246 GiB 内存的机器上，10 万条（9.2 MB）写完几乎全在内存里。这些数字**不能直接
当成生产级持久化性能**：

- 机器断电时，仍在 page cache 里的数据会丢（`kill -9` 能恢复，因为内核会刷盘）
- 要测真实持久化吞吐，需在写路径加 `fsync`/`fdatasync` 后重测，数字会大幅下降
- CoreKV 当前**没有 fsync 策略**，这是「距离勉强能用」第二档的已知短板

### 踩坑（3 个 bug，都是序列化/格式判定问题）

**Bug 1：Footer 格式判定顺序错 → 整个文件被误判非法**

新格式 footer 是 28 字节，magic 在 `size-28` 处。但我先按老格式检查 `size-16` 处的 magic，
而新格式文件在那个位置是 `index_offset` 的中间字节 → magic 校验失败 →
`Open` 直接返回 `nullptr`，所有读操作失败。

**修法**：判定顺序改成「**先探新格式，再退回老格式**」。

```cpp
// 3a. 先尝试新格式（末尾 28 字节处应有 magic，且 filter 区域必须自洽）
if (size >= 28) { /* 校验 magic + filter 区域合法性 */ }
// 3b. 新格式不成立，退回老格式（末尾 16 字节处有 magic）
if (!is_new_format) { /* ... */ }
```

**Bug 2：index block 终点算错 → segfault**

布局变成 `[index][filter][footer]` 后，index 的终点应该是 `filter_offset`，
但我还在用老格式的 `idx_end = footer` → 解析时越界读进 filter 区域，
`key_len` 读出 `3288615621` 这种垃圾值，`std::string` 构造时 segfault。

**修法**：`idx_end` 按格式分流，并补了越界保护。

```cpp
const char* idx_end = is_new_format
                          ? table->file_content_.data() + filter_offset
                          : footer;
while (idx_ptr < idx_end) {
  uint32_t key_len = ReadUint32(idx_ptr);
  if (idx_ptr + 4 + key_len + 8 > idx_end) return nullptr;  // 越界保护
  // ...
}
```

**Bug 3：`bits_` 反推错误 → filter 把存在的 key 全判成不存在（最隐蔽）**

`FromData` 里我用 `size * 8` 反推 `bits_`，但**位图字节数是向上取整的**：

```
10 个 key，bits_per_key = 10
  构建时 bits_ = 100
  字节数 = (100 + 7) / 8 = 13
  反推 size * 8 = 104   ← 与构建时不一致！
```

哈希位置用 `% bits_` 计算，取模范围从 100 变成 104 → **所有哈希位置错位** →
filter 把明明存在的 key 全判成「不存在」。表现是 `Open` 成功、
`FirstKey`/`LastKey` 都对，但**所有 Get 都 miss**。

**修法**：`bits` 显式序列化（filter block 加 4 字节头），不靠字节数反推。

```cpp
// Build：写出 bits
AppendUint32(&file, filter.bits());
file.append(filter_data.data(), filter_data.size());

// Open：读回 bits
uint32_t bits = ReadUint32(fp);
table->filter_ = BloomFilter::FromData(kBloomBitsPerKey, bits, fp + 4, size - 4);
```

**教训**：序列化时不能反推的参数，必须显式落盘。凡是参与「取模/哈希」的参数，
差一点都会导致整体错位，而且错得很隐蔽（不崩、只是静默返回错误结果）。

### 文件位置

| 文件 | 改动 |
|------|------|
| `include/corekv/bloom_filter.h` | 构造函数加 `key_count`；新增 `FromData` / `bits()`；加 `bits_per_key_` 成员 |
| `src/bloom_filter.cpp` | 位图按 key 数量分配；实现 `FromData` |
| `include/corekv/sstable.h` | 加 `kBloomBitsPerKey` 常量、`has_filter_` / `filter_` 成员、include bloom_filter |
| `src/sstable.cpp` | `Build` 写 filter、`Open` 读 filter（新老格式判定）、`Get` 先查 filter |

### 还没做

- **没有专门验证「filter 在读路径上生效」的测试**。现在只有 benchmark 数字，
  面试时想说「我测过它真的生效」还缺一个可验证的用例
  （比如统计 filter 跳过了多少次查找）。
- 建议补这个测试再提交。

---

## 2026-12-04 · flush 后台异步化 + manifest 锁内化

**状态：已提交 `88da225`（已推送 GitHub）**

### 背景

写路径瓶颈分析（读 `engine.cpp` / `wal.cpp` / `writebatch.h` 后得出）：

`Put` 写满 1MB 阈值后，会**同步调用 `FlushMemTable()` 刷盘，全程持锁**：

```cpp
// 改动前
if (mem_->ApproximateMemoryUsage() >= kMemTableSize) {
    return FlushMemTable();   // 在 Put 的锁里同步执行
}
```

`FlushMemTable` 要做 6 件事：遍历 MemTable 收集 KV → `SSTable::Build` 落盘 →
写 Manifest → 清 WAL → 重置 MemTable → 触发 Compaction。整段串行、阻塞、持锁。
写 10 万条大概触发 100 次这样的同步 flush，后续写全部排队等。

对比 LevelDB / badger-cj 的做法：flush 由后台线程异步做，memtable 满了就
「换一张新的 mutable memtable」，把旧的那张丢给后台线程慢慢刷。

### 改法

| 位置 | 改法 |
|------|------|
| `engine.h` | 新增 `immutable_` 队列、`flusher_` 线程、`cv_`、`stopping_`；新增 `FlushImmutable`/`FlusherLoop`/`MaybeClearWAL`，删掉旧 `FlushMemTable` |
| `Put`/`Delete` | 写满阈值不再刷盘，改为「旧表丢进 immutable + 换新表 + notify」，**立即返回** |
| `FlusherLoop` | 后台线程循环，取一张表在**锁外**刷盘 |
| `Get` | 改为 mutable → immutable（新到旧）→ SSTable 依次查找 |
| `Flush()` | 保持**同步语义**：切表后 `cv_.wait` 等队列空 |
| `MaybeClearWAL` | 只在「immutable 空 && mutable ≥ 半阈值」时清 WAL，且**锁内执行** |
| `FlushImmutable` | 拆成「锁内拿号 + 锁外 Build + 锁内登记」 |

**WAL 清空时机**（设计决策）：不是「刷完一张就清」，而是只在
「immutable 队列已空 **且** 当前 mutable 也快满」时才清，且是**整个文件清空**
（`wal_->Clear()` 截断文件），不是删部分记录。

原因：WAL 是顺序追加日志，按条删除需要 checkpoint 或分段，很麻烦。
生产级做法（LevelDB/RocksDB）是 WAL 分段——每张 MemTable 对应一段独立
WAL 文件，刷盘后删掉对应那一段，既简单又精确。当前实现是「所有 mutable
共用一个 WAL 文件」，所以用保守时机近似。

**锁粒度**：`FlushImmutable` 里只有纯磁盘 I/O（收集 KV + `SSTable::Build`）
在锁外，所有碰 `manifest_` 的操作（`next_file_number` / `AddFile` /
`MaybeScheduleCompact`）都在锁内。

### 数据

Windows 实机，10 万条，Release 构建：

| 场景 | 改动前（同步 flush） | 改动后 | 提升 |
|------|---------------------|--------|------|
| 顺序写 | 161,503 ops/s | **277,144 ops/s** | **+72%** |
| 随机写 | 133,822 ops/s | **254,283 ops/s** | **+90%** |
| 随机读 | 81,832 ops/s | 109,367 ops/s | +34% |
| 覆盖写 | 97,271 ops/s | **155,951 ops/s** | **+60%** |

写路径提升最明显，印证了「flush 同步阻塞是写路径最大瓶颈」的判断。
**42/42 测试通过，命中率 100%。**

### 踩坑（3 个 bug）

**Bug 1：析构段错误（`this=0x0`）**

析构兜底里 `FlushImmutable(std::move(mem_))` 把 `mem_` move 走后，
`FlushImmutable → MaybeClearWAL` 又读 `mem_->ApproximateMemoryUsage()`，
空指针解引用。

**修法**：先把旧表取出来、换一张新空表，再刷旧表。

```cpp
std::unique_ptr<MemTable> to_flush = std::move(mem_);
mem_ = std::make_unique<MemTable>();   // 先换新表，MaybeClearWAL 才不会读到空指针
FlushImmutable(std::move(to_flush));
```

**Bug 2：并发数据竞争段错误（最严重）**

后台线程 `MaybeClearWAL → wal_->Clear() → Flush() → batch_.Clear()`，
与主线程 `Put → wal_->Append()` **并发读写同一个 `WriteBatch`（vector）**，
string 析构时内存损坏。

**修法**：`MaybeClearWAL` 的判断 + `wal_->Clear()` 全部放进锁内，与 `Append` 互斥。

**Bug 3：随机读命中率 98.7%（1280 条读丢）**

`Flush()` 变成异步后，benchmark 里 `e.Flush()` 返回不代表数据已落盘，
立刻读会读丢。

**修法**：`Flush()` 恢复同步语义（`cv_.wait` 等队列空），
对外 API 的「Flush 返回 = 数据已落盘」这个契约不能悄悄改。

### 关键经验

1. **锁粒度原则**：锁内只做「资源切换/判断」，耗时的 Build/写 Manifest 放锁外。
   但 `wal_` 的 `Append`/`Clear` 必须互斥（共享 `WriteBatch`）——这是 WAL 清空时机的核心难点。
2. **异步化最危险的是「语义悄悄变了」**：`Flush()` 一异步，调用方「Flush 后立刻读」
   的假设就破了。对外 API 的语义要显式决定。
3. **`std::thread` 成员生命周期**：构造里启动、析构里「置 stopping → notify →
   join → 兜底刷 mutable」的顺序不能乱。

### 已知取舍

- 第 6 步 `MaybeScheduleCompact` 整个包在锁里，但它内部有 `Merge`（磁盘 I/O），
  compaction 触发时这把锁会持有较久，`Get` 会被阻塞。这是「正确性优先」的取舍。
  要优化需重构 `Compaction` 接口，把 `Merge` 挪到锁外。
- 「清 WAL 后、mutable 还没落盘」这个窗口如果崩溃，会丢 mutable 里那部分数据。
  WAL 分段才能彻底解决。

---

## 2026-12-03 · 手撸 socket + HTTP 网络服务

**状态：已提交 `4eceba9`（已推送 GitHub）**

### 背景

给引擎加网络层，目标：HTTP 协议 + `SET`/`GET`/`DEL` 三个命令跑通，
**手撸 socket 不引第三方库**（零依赖是这个项目的特色）。

### 改法

新增 `socket server/` 目录，3 个文件共 394 行：

| 文件 | 内容 |
|------|------|
| `stsr.h` | `HttpRequest` 结构体 + `HttpServer` 类声明 + `UrlDecode`/`ParseQuery` 自由函数 |
| `stsr.cpp` | socket 流程（socket → bind → listen → accept）、HTTP 解析、URL 解码、命令分发 |
| `main.cpp` | 入口 |

关键实现点：

- `bind` 用 `INADDR_ANY`（`0.0.0.0`），支持跨网段访问
- 加 `SO_REUSEADDR`，避免重启时 bind 失败

### 踩坑

**1. Linux 上链接 `build/libcorekv.a` 报大量 `R_AMD64_IMAGEBASE` 错误**

根因：那个 `.a` 是 Windows/MinGW 编译的（`.obj` 格式），Linux 的 `ld` 无法链接。

**修法**：删掉 build 目录，在 Linux 上重新 cmake 编译。

```bash
rm -rf build
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
```

**2. Windows 主机 curl `localhost:8080` 连不上**

根因：server 跑在 Linux 虚拟机里，`localhost` 指向 Windows 自己。
VMware NAT 网络下要用虚拟机 IP（`hostname -I` 查，本次是 `192.168.11.130`）。

### 已知短板

- **单线程串行**：`HandleConnection` 是「accept 一个 → 处理完 → 再 accept」，
  一次只服务一个连接。并发要上线程池或 epoll。
- 数据目录、端口写死，没做成命令行参数。
- 只有 `SET`/`GET`/`DEL`，没有 `EXISTS`/`KEYS`/`MGET`/`MSET`。

---

## 2026-12-03 · 加锁支持多线程

**状态：已提交 `91a8a51`（已推送 GitHub）**

### 背景

Engine 没有任何并发保护，多线程同时 `Put`/`Get` 会破坏内部状态。

### 改法

采用「**一把 mutex + lock_guard**」方案（用户指定的方案）：

- `engine.h`：加 `#include <mutex>` / `<atomic>`，`seq_` 改为 `std::atomic<uint64_t>`，
  新增 `mutable std::mutex mutex_`
- `engine.cpp`：`Put`/`Delete`/`Get`/`Flush` 四个公开方法第一行加 `lock_guard`
- 私有方法 `FlushMemTable`/`GetFromSSTable` 不加锁（调用者已持锁）

`mutex_` 是 `mutable` 的，因为 `Get` 是 `const` 方法但需要上锁。

### 验证

8 线程并发写 4 万条 + 读 4 万条，**0 失败**。

### 已知短板

一把大锁串行化所有操作，**读和写互相阻塞**。
`Get` 查 SSTable 时持锁读磁盘，并发读会互相等。
生产级做法是无锁跳表（CAS）+ MVCC 快照隔离。

---

## 2026-11-28 · seq 版本号机制修复正确性 bug

**状态：已提交 `8f8f870`（已推送 GitHub）**

### 背景

Code review 发现 6 个主要 bug，其中 4 个是**数据正确性问题**：

1. **删除复活** —— tombstone 无法区分「已删除」和「没找到」
2. **L0 内部无新旧** —— 只按 level 排序，同 level 的多个文件无法区分先后
3. **Compaction 保留旧值** —— 同 level 去重规则失效
4. **WAL 从不清空** —— flush 后旧记录残留，无限膨胀
5. **WAL 攒批丢数据** —— kill -9 最多丢 10 万条
6. **Compaction 崩溃窗口** —— 先删旧文件后加新文件，中间崩溃会丢数据

### 改法

**核心：引入 seq 版本号机制**（这是后来 MVCC 的雏形）

- `SSTable::KV` 加 `uint64_t seq` + `bool is_delete` 字段
- 落盘格式加 8 字节 seq + 1 字节删除标记
- Engine 持全局 `seq_`，`Put`/`Delete` 每次分配
- 读路径遍历所有版本，**比较 seq 取最新**
- Compaction 去重改为「**seq 大者胜**」
- WAL 记录带 seq 持久化

**问题 4**：加 `WAL::Clear()` 截断文件

**问题 6**：改为「**先 AddFile 新文件，后删旧文件**」——即使在删旧文件的半路崩溃，
重启后 Manifest 已能看到新文件，旧文件顶多变多余残留（下次 compaction 清），数据不丢。

**README 措辞诚实化**：不夸大功能。

改动量：12 个文件，247 增 79 删。

---

## 当前项目状态速查

### 测试

`42/42 通过`（`build/corekv_test`）

### 距离「勉强能用」的差距

按阻塞程度分三档：

**第一档 · 阻塞项（不补撑不住数据量）**

| 问题 | 现状 | 影响 |
|------|------|------|
| ~~读放大失控~~ | ~~BloomFilter 没接入~~ | **2026-12-09 已修** |
| 内存爆掉 | `SSTable::Open` 整文件读进内存 + `table_cache_` 只 push 不淘汰 | 几个 GB 就 OOM |
| Compaction 堆叠 | 只有 L0→L1 一层，L1 满了无处可去 | 空间和读放大持续涨 |

**第二档 · 短板（能用但一上量就出问题）**

| 问题 | 现状 |
|------|------|
| 并发度低 | Engine 一把大锁；HTTP server 单连接串行 |
| 持久化不严谨 | 无 fsync 策略（断电会丢，kill -9 能恢复）；清 WAL 后有丢数窗口 |
| 大 value 拖垮 | 所有 value 都塞进 MemTable/SSTable，没做 VLog 分离 |

**第三档 · 加分项（没有也能跑）**

- 迭代器 / 范围扫描（现在只能 `Get` 单个 key）
- 事务 / MVCC（已有 seq 版本号这个雏形，缺一致性快照和冲突检测）
- 数据压缩

### benchmark 复现方式

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
cd build
./corekv_test                      # 42 个单元测试
rm -rf ./bench_data && ./corekv_bench ./bench_data 100000
```

注意：**数字随平台波动明显**。同一份代码在 Windows 实机 / Linux 虚拟机 /
云服务器上能差 2-3 倍，对比时务必注明平台。完整口径见 `benchmark/PERFORMANCE.md`。

### 未提交的改动

- `README.md` — 重构版文档（加了架构图、磁盘格式、读写路径、「没做什么」清单）
- BloomFilter 接入读路径（4 个文件，见本文第一条）
