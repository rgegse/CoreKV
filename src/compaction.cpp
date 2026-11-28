// ============================================================================
// Compaction 实现 —— 请你手搓
//
// 架构已定（见 include/corekv/compaction.h），你只需填两个函数：
//   - Merge：多路归并 N 个有序 SSTable → 1 个
//   - MaybeScheduleCompact：L0 文件数达标时触发 L0+L1 合并并更新 manifest
//
// 你可直接使用的工具（都已实现）：
//   - SSTable::Open(filename)：打开一个 sst 文件，返回 shared_ptr<SSTable>
//     （打开失败返回 nullptr）
//   - SSTable::Iterator it(table.get())：迭代一个表，从小到大
//       it.Valid()         是否还有元素
//       it.key() / it.value()  当前 key / value（返回 Slice）
//       it.Next()          前进到下一个元素
//   - SSTable::Build(filename, kvs)：把一组「已排序」的 KV 写盘
//       SSTable::KV { std::string key; std::string value; }
//   - SSTable::FirstKey() / LastKey()：返回 Slice（判断 key 范围）
//   - Slice 之间比较用 .compare() 或直接 .ToString() 转 string 再 < 比较
//   - manifest->files()：所有 FileMetaData（含 level / file_number / smallest / largest）
//   - manifest->next_file_number()：下一个可用编号
//   - manifest->RemoveFile(file_number) / AddFile(meta)
//
// 关键提示：
//   - Merge 里「相同 key 取层级小的」：用一个 vector<size_t> 记录每个输入
//     表对应的 level，比较 key 相等时看谁的 level 更小，小的那个胜出
//   - 多路归并不要每次全量扫描找最小值（O(n^2)），保持每个表一个 Iterator，
//     每次在所有「当前有效」的表里挑 key 最小的那个前进即可（教学版 O(k·n)）
//   - 文件名拼接：dir + "/" + std::to_string(file_number) + ".sst"
//   - 重叠判定：A.largest >= B.smallest && B.largest >= A.smallest
// ============================================================================

#include "corekv/compaction.h"

#include <algorithm>
#include <cstdio>

namespace corekv {

// ---------------------------------------------------------------------------
// 多路归并
// ---------------------------------------------------------------------------
Status Compaction::Merge(const std::vector<std::string>& inputs,
                         const std::vector<int>& input_levels,
                         const std::string& output_filename) {
  if(inputs.empty())
  {
    return Status::InvalidArgument("Compaction::Merge: inputs 为空");
  }
  if(inputs.size() != input_levels.size())
  {
    return Status::InvalidArgument("Compaction::Merge: 数量不一致");
  }

  std::vector<std::shared_ptr<SSTable>>all_context;
  std::vector<SSTable::Iterator>Iterators;
  std::vector<SSTable::KV>KVs;
  std::string last_key;
  int last_level = 0;
  bool has_last = false;

  for(const std::string& u:inputs)
  {
    std::shared_ptr<SSTable> cur = SSTable::Open(u);
    if(cur == nullptr)
    {
      return Status::IOError("Compaction::Merge: 无法打开输入文件 " );
    }
    Iterators.emplace_back(cur.get());
    all_context.push_back(cur);
  }
  while(true)
  {
    auto it = std::min_element(
    Iterators.begin(), Iterators.end(),
    [](const SSTable::Iterator& a, const SSTable::Iterator& b) {
      if (!a.Valid()) return false;       // 无效的排后面
      if (!b.Valid()) return true;        // 有效的排前面
      return a.key().compare(b.key()) < 0;
    });

    if (it == Iterators.end() || !it->Valid()) break;   // 全无效了

    size_t min_idx = it - Iterators.begin();             // 迭代器转下标
    std::string key = Iterators[min_idx].key().ToString();      // Slice → string
    std::string value = Iterators[min_idx].value().ToString();  // Slice → string
    int level = input_levels[min_idx];

    SSTable::KV cur_kv;cur_kv.key = key;cur_kv.value = value;

    // 去重：相同 key 在归并后连续出现，只跟上一条比
    if(!has_last || key != last_key)
    {
      KVs.push_back(cur_kv);
      last_key = key;
      last_level = level;
      has_last = true;
    }
    else if(level < last_level)
    {
      KVs.back() = cur_kv;   // 当前更新，覆盖上一条
      last_level = level;
    }

    Iterators[min_idx].Next();
  }
  return SSTable::Build(output_filename, KVs);
}

// ---------------------------------------------------------------------------
// 触发并执行一次 L0 → L1 合并
// ---------------------------------------------------------------------------
Status Compaction::MaybeScheduleCompact(Manifest* manifest,
                                        const std::string& dir) {
  int level_num = 0;
  std::string l0_smallest;
  std::string l0_largest;
  for(size_t i = 0;i < manifest->files().size();i++)
  {
    if(manifest->files()[i].level == 0)
    {
      level_num++;
      if(level_num == 1)
      {
        l0_smallest = manifest->files()[i].smallest;
        l0_largest  = manifest->files()[i].largest;
      }
      else
      {
        if(manifest->files()[i].largest > l0_largest)
        {
          l0_largest = manifest->files()[i].largest;
        }
        if(manifest->files()[i].smallest < l0_smallest)
        {
          l0_smallest = manifest->files()[i].smallest;
        }
      }
    }
  }
  if(level_num < kL0Trigger)
  {
    return Status::OK();
  }
  else
  {
    std::vector<FileMetaData> to_merge;
    std::vector<std::string>inputs;
    std::vector<int>input_levels;
    for (const auto& f : manifest->files()) {
      if (f.level == 0) {
        to_merge.push_back(f);              // L0 全收
      } else if (f.level == 1) {
        // L1 里与 L0 范围重叠的才收
        bool overlap = (f.largest >= l0_smallest) && (l0_largest >= f.smallest);
        if (overlap) {
          to_merge.push_back(f);
        }
      }  
    }
    uint64_t new_number = manifest->next_file_number();
    std::string new_dir = dir + "/" + std::to_string(new_number) + ".sst";
    for(const auto& fmd:to_merge)
    {
      inputs.push_back(dir + "/" + std::to_string(fmd.file_number) + ".sst");
      input_levels.push_back(fmd.level);
    }
    if(Merge(inputs,input_levels,new_dir).ok())
    {
      for(const FileMetaData& old_dir:to_merge)
      {
        manifest->RemoveFile(old_dir.file_number);
        std::string old_path = dir + "/" + std::to_string(old_dir.file_number) + ".sst";
        std::remove(old_path.c_str());
      }
      FileMetaData new_FileMetaData;
      new_FileMetaData.file_number = new_number;
      new_FileMetaData.level = 1;
      new_FileMetaData.smallest = l0_smallest;
      new_FileMetaData.largest  = l0_largest;
      manifest->AddFile(new_FileMetaData);
    }
  }
  return Status::OK();
}

}  // namespace corekv
