// ============================================================================
// Compaction：多层级合并（LSM-Tree 的「整理」阶段）
//
// 为什么需要它：LSM-Tree 写数据是「追加写」——数据先进 MemTable，满了就
// flush 成一个 L0 的 SSTable。这样写很快，但会导致：
//   - 同一个 key 出现多个版本（旧的散落在不同文件里，读时要挨个查）
//   - L0 文件越堆越多（L0 文件之间 key 范围可以重叠）
//
// Compaction 就是定期把多个 SSTable「归并整理」成一个更大的有序文件：
//   1. 多路归并（merge）：像归并排序的 merge 步骤，把 N 个有序表合成 1 个
//   2. 去重：同一个 key 只保留最新版本（层级低 = 越新，L0 比 L1 新）
//   3. 结果依然有序，可以继续参与下一次合并
//
// 做完之后：文件更少、每个 key 版本更少、读更快、磁盘更紧凑。
//
// 本模块是「教学版核心归并器」，不做 LevelDB 那种「按文件大小分级 + 逐层
// 触发」的复杂调度，只聚焦你要手搓的关键逻辑：
//   - 多路归并算法本身
//   - 同 key 去重时「保留谁」的版本选择
//   - 用已有 SSTable::Build 把结果落盘
// ============================================================================

#pragma once

#include <memory>
#include <string>
#include <vector>

#include "corekv/manifest.h"
#include "corekv/sstable.h"
#include "corekv/status.h"

namespace corekv {

class Compaction {
 public:
  // 多路归并 N 个已排序的 SSTable，输出到 output_filename。
  //
  // 参数：
  //   - inputs：要合并的 SSTable 文件路径列表（每个文件内部已有序）
  //   - input_levels：每个输入文件对应的层级（与 inputs 一一对应，用于去重）
  //                   层级越小越「新」。同 key 冲突时保留层级更小的那个。
  //   - output_filename：归并结果的输出路径（调用 SSTable::Build 落盘）
  //
  // 返回：
  //   - OK：归并成功，结果已写到 output_filename
  //   - InvalidArgument：inputs 为空
  //   - IOError / Corruption：读输入或写输出失败（透传 SSTable 的错误）
  //
  // 关键点（你要实现的核心逻辑）：
  //   - 每个输入表开一个 Iterator，像归并排序那样每次取「当前 key 最小」的
  //     那个前进（多路归并）
  //   - 相同 key：保留 input_levels 更小的那个版本（越小越新），跳过其余的
  //   - 把所有去重后的 (key, value) 收集成 vector<SSTable::KV>，最后统一
  //     交给 SSTable::Build 写盘
  static Status Merge(const std::vector<std::string>& inputs,
                      const std::vector<int>& input_levels,
                      const std::string& output_filename);

  // 判断是否该触发 L0 → L1 的合并，并执行一次。
  //
  // 简化触发策略：当 manifest 里 L0 的文件数 >= kL0Trigger（默认 4）时，
  // 把「全部 L0 文件 + L1 里 key 范围重叠的文件」一起 Merge 成一个新的 L1
  // 文件，再更新 manifest（删旧、加新）。
  //
  // 参数：
  //   - manifest：当前元数据清单（读 L0/L1 文件列表、更新结构）
  //   - dir：SSTable 文件所在目录（用于拼接 目录 + file_number + ".sst"）
  //
  // 返回：
  //   - OK：无需合并，或合并成功
  //   - 出错时透传底层错误
  //
  // 关键点（你要实现的核心逻辑）：
  //   1. 统计 L0 文件数，< kL0Trigger 直接返回 OK（不用合并）
  //   2. 收集要合并的输入：全部 L0 文件 + L1 里与「L0 的 key 范围」重叠的文件
  //      （重叠判定：A.largest >= B.smallest && B.largest >= A.smallest）
  //   3. 分配一个新的 file_number（用 manifest.next_file_number()），
  //      输出文件名 = dir + "/" + 编号 + ".sst"
  //   4. 调 Merge 归并（L0 的 level=0，L1 的 level=1）
  //   5. 成功则：manifest.RemoveFile 删掉所有输入文件、manifest.AddFile 加新文件
  //   6. （可选）把磁盘上被合并的旧 .sst 文件 std::remove 掉
  static Status MaybeScheduleCompact(Manifest* manifest,
                                     const std::string& dir);

 private:
  // L0 文件数达到该阈值就触发合并
  static const int kL0Trigger = 4;
};

}  // namespace corekv
