// ============================================================================
// SkipList 实现 —— 请你手搓
//
// 架构已定（见 include/corekv/skiplist.h），你只需填函数体。
//
// 关键实现细节提示：
//   - Node 结构定义在头文件里：存 std::string key、int height、Node** next。
//     next 数组不是内联在 Node 里，而是从 Arena 单独分配（长度 = height），
//     避免柔性数组的越界未定义行为（这是本项目踩过的坑）。
//   - head 哨兵节点高度固定为 kMaxHeight，简化查找逻辑。
//   - 查找算法（核心）：从最高层开始，每层尽量向右走，直到 next 的 key
//     >= 目标 key 就下降一层；降到第 0 层后，next 就是第一个 >= key 的节点。
//
// 你要实现的函数（对照头文件）：
//   1. 构造函数：保存 arena_，用 NewNode(Slice(), kMaxHeight) 建 head 哨兵
//   2. NewNode(key, height)：从 arena 分配 Node 对象（placement new），
//      再单独分配 next 数组，全部初始化为 nullptr
//   3. RandomHeight()：抛硬币决定层数（每加一层概率 1/4，期望层数约 1.33）
//   4. KeyIsAfterNode(key, n)：n 非空且 n->key 严格小于 key
//   5. FindGreaterOrEqual(key, prev)：返回第一个 >= key 的节点；
//      若 prev 非空，记录每层下降前的前驱节点（供 Insert 用）
//   6. FindLessThan(key)：返回最后一个 < key 的节点（可能是 head）
//   7. FindLast()：返回最后一个节点（可能是 head）
//   8. Insert(key)：先 FindGreaterOrEqual 判重，已存在则不插；
//      否则 RandomHeight 建新节点，自底向上把新节点接到各层 prev 之后
//   9. Contains(key)：FindGreaterOrEqual 后比较 key 是否相等
//   10. 迭代器：Iterator 各方法——Valid/key/Next/Prev/Seek/SeekToFirst/SeekToLast
//       （Next 沿第 0 层走，Seek 用 FindGreaterOrEqual，Prev 用 FindLessThan，
//        越过 head 视为无效）
// ============================================================================

#include "corekv/skiplist.h"

namespace corekv {

SkipList::SkipList(Arena* arena)
    : arena_(arena),
      head_(NewNode(Slice(), kMaxHeight)),
      rng_(std::random_device{}()) {
}


SkipList::Node* SkipList::NewNode(const Slice& key, int height) {
  // 1. 分配 Node 对象本身的内存（原始字节），再 placement new 出 Node
  char* mem = arena_->AllocateAligned(sizeof(Node));
  Node* n = new (mem) Node(key, height);

  // 2. 分配 next 数组的内存：height 个 Node* 指针
  n->next = reinterpret_cast<Node**>(
      arena_->AllocateAligned(sizeof(Node*) * height));

  // 3. 把 next 数组全部初始化为 nullptr
  for (int i = 0; i < height; ++i) {
    n->next[i] = nullptr;
  }

  // 4. 返回 n
  return n;
}


int SkipList::RandomHeight() {
  int kBranching = 4;
  int height = 1;
  while (height < kMaxHeight && (rng_() % kBranching) == 0) ++height;
  return height;
}

bool SkipList::KeyIsAfterNode(const Slice& key, Node* n) const {
  // n 非空且 n 的 key 严格小于给定 key
  return (n != nullptr) && (Slice(n->key).compare(key) < 0);
}

SkipList::Node* SkipList::FindGreaterOrEqual(const Slice& key,
                                             Node** prev) const {
  Node* x = head_;
  int level = kMaxHeight - 1;
  while (true) {
    Node* next = x->next[level];
    // 在当前层向右走，直到 next 的 key >= 目标 key
    if (KeyIsAfterNode(key, next)) {
      x = next;
    } else {
      // 该层无法再前进，若需要记录前驱则记下，然后下降一层
      if (prev != nullptr) prev[level] = x;
      if (level == 0) {
        return next;  // 第 0 层，next 就是第一个 >= key 的节点
      }
      --level;
    }
  }
}

SkipList::Node* SkipList::FindLessThan(const Slice& key) const {
  Node* x = head_;
  int level = kMaxHeight - 1;
  while (true) {
    Node* next = x->next[level];
    if (next == nullptr || Slice(next->key).compare(key) >= 0) {
      if (level == 0) {
        return x;  // 返回最后一个 < key 的节点（可能是 head）
      }
      --level;
    } else {
      x = next;
    }
  }
}

SkipList::Node* SkipList::FindLast() const {
  Node* x = head_;
  int level = kMaxHeight - 1;
  while (true) {
    Node* next = x->next[level];
    if (next == nullptr) {
      if (level == 0) return x;
      --level;
    } else {
      x = next;
    }
  }
}

void SkipList::Insert(const Slice& key) {
  Node* prev[kMaxHeight];
  Node* x = FindGreaterOrEqual(key, prev);

  // 若 key 已存在，不重复插入（上层负责覆盖语义）
  if (x != nullptr && Slice(x->key) == key) {
    return;
  }

  int height = RandomHeight();
  Node* n = NewNode(key, height);
  // 自底向上插入：把 n 接到各层的 prev 之后
  for (int i = 0; i < height; ++i) {
    n->next[i] = prev[i]->next[i];
    prev[i]->next[i] = n;
  }
}

bool SkipList::Contains(const Slice& key) const {
  Node* x = FindGreaterOrEqual(key, nullptr);
  return (x != nullptr) && (Slice(x->key) == key);
}

// ---------------------------------------------------------------------------
// 迭代器实现
// ---------------------------------------------------------------------------
SkipList::Iterator::Iterator(const SkipList* list)
    : list_(list), node_(nullptr) {}

bool SkipList::Iterator::Valid() const { return node_ != nullptr; }

Slice SkipList::Iterator::key() const {
  assert(Valid());
  return Slice(node_->key);
}

void SkipList::Iterator::Next() {
  assert(Valid());
  node_ = node_->next[0];
}

void SkipList::Iterator::Prev() {
  assert(Valid());
  node_ = list_->FindLessThan(node_->key);
  if (node_ == list_->head_) {
    node_ = nullptr;  // 越过 head 视为无效
  }
}

void SkipList::Iterator::Seek(const Slice& target) {
  node_ = list_->FindGreaterOrEqual(target, nullptr);
}

void SkipList::Iterator::SeekToFirst() {
  node_ = list_->head_->next[0];
}

void SkipList::Iterator::SeekToLast() {
  node_ = list_->FindLast();
  if (node_ == list_->head_) {
    node_ = nullptr;
  }
}

}  // namespace corekv
