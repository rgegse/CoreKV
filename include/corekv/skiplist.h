// ============================================================================
// SkipList：跳表（MemTable 的核心有序结构）
//
// 为什么用跳表而不是红黑树/AVL 树？
//   1. 实现简单：跳表只用「多层链表 + 随机层数」，没有树的旋转/染色等
//      复杂平衡操作，写代码和调试都容易得多（LevelDB 选它的核心理由）
//   2. 范围查询天然友好：链表本身有序，顺序遍历 O(1) 找到下一个
//   3. 并发友好：加锁粒度好控制（本教学实现先做单线程版）
//   4. 配合 Arena：节点一次性分配，不用频繁 malloc
//
// 跳表的本质：给有序链表加「快速通道」。
//   第 0 层是完整链表（含所有元素）
//   第 1 层每 ~2 个元素抽一个
//   第 2 层每 ~4 个元素抽一个
//   ... 查找时从最高层往下跳，跳过大部分元素，达到 O(log n)
//
// 节点的层数通过随机数决定（抛硬币：正面就加一层），期望层数 2。
// ============================================================================

#pragma once

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <random>
#include <string>

#include "corekv/arena.h"
#include "corekv/slice.h"

namespace corekv {

class SkipList {
 private:
  struct Node;

 public:
  // 构造函数：传入 Arena（节点从它分配）和比较器
  explicit SkipList(Arena* arena);

  SkipList(const SkipList&) = delete;
  SkipList& operator=(const SkipList&) = delete;

  // 插入一个键。若 key 已存在则不重复插入（由上层 MemTable 决定覆盖逻辑）
  void Insert(const Slice& key);

  // 查找 key，返回是否包含
  bool Contains(const Slice& key) const;

  // 迭代器：支持范围查询（从小到大遍历）
  class Iterator {
   public:
    explicit Iterator(const SkipList* list);
    bool Valid() const;
    Slice key() const;
    void Next();
    void Prev();
    void Seek(const Slice& target);   // 定位到第一个 >= target 的节点
    void SeekToFirst();
    void SeekToLast();

   private:
    const SkipList* list_;
    Node* node_;
  };

 private:
  static constexpr int kMaxHeight = 12;  // 最大层数，2^12 足够覆盖千万级数据

  int RandomHeight();  // 随机生成新节点的层数
  bool KeyIsAfterNode(const Slice& key, Node* n) const;

  Node* NewNode(const Slice& key, int height);
  Node* FindGreaterOrEqual(const Slice& key, Node** prev) const;
  Node* FindLessThan(const Slice& key) const;
  Node* FindLast() const;

  Arena* const arena_;
  Node* const head_;  // 头节点（不存数据，只做哨兵）

  // 随机数引擎（用于层数生成）
  std::mt19937 rng_;
};

// 节点结构：存 key 和「指向各层下一个节点的指针数组」。
// next 数组从 Arena 单独分配（长度 = height），避免柔性数组的未定义行为。
struct SkipList::Node {
  explicit Node(const Slice& k, int h) : key(k.data(), k.size()), height(h) {}

  std::string key;
  int height;       // 该节点有多少层
  Node** next;      // 指向 next 数组（长度 height，从 Arena 分配）
};

}  // namespace corekv
