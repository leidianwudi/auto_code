#pragma once

#include <QString>

namespace GameTest {
/// @brief 显式等待谓词；数量谓词只作用于检测结果，避免把“未消失”当成“完全消失”。
enum class WaitPredicate { Present, Absent, CountAtLeast, CountBelow };

struct WaitCondition {
  WaitPredicate predicate = WaitPredicate::Present;
  int minCount = 1;
};

/// @brief 机器可读谓词名，写入等待结果和观测。
inline QString waitPredicateName(WaitPredicate predicate) {
  switch (predicate) {
    case WaitPredicate::Absent:
      return QStringLiteral("absent");
    case WaitPredicate::CountAtLeast:
      return QStringLiteral("countAtLeast");
    case WaitPredicate::CountBelow:
      return QStringLiteral("countBelow");
    case WaitPredicate::Present:
      break;
  }
  return QStringLiteral("present");
}

/// @brief 解析 state/minCount；非法组合返回 false 并给出可操作错误。
/// @param quantityAllowed 当前能力是否支持数量谓词（检测为 true，模板为 false）。
inline bool parseWaitCondition(const QString &state, bool quantityAllowed, bool minCountProvided,
                               int minCount, WaitCondition *condition, QString *error) {
  WaitCondition parsed;
  if (state.isEmpty() || state == "present")
    parsed.predicate = WaitPredicate::Present;
  else if (state == "absent")
    parsed.predicate = WaitPredicate::Absent;
  else if (state == "countAtLeast")
    parsed.predicate = WaitPredicate::CountAtLeast;
  else if (state == "countBelow")
    parsed.predicate = WaitPredicate::CountBelow;
  else {
    if (error)
      *error = "wait state must be present, absent, countAtLeast or countBelow";
    return false;
  }
  const bool quantity = parsed.predicate == WaitPredicate::CountAtLeast ||
                        parsed.predicate == WaitPredicate::CountBelow;
  if (quantity && !quantityAllowed) {
    if (error) *error = "countAtLeast/countBelow require waitForDetection";
    return false;
  }
  if (quantity && !minCountProvided) {
    if (error) *error = "countAtLeast/countBelow require minCount";
    return false;
  }
  if (!quantity && minCountProvided && minCount != 1) {
    if (error) *error = "minCount requires countAtLeast or countBelow";
    return false;
  }
  parsed.minCount = quantity ? minCount : 1;
  if (condition) *condition = parsed;
  return true;
}

/// @brief 过滤后的观测数量是否满足谓词；“完全消失”只对应数量 0。
inline bool waitConditionMatches(const WaitCondition &condition, int count) {
  switch (condition.predicate) {
    case WaitPredicate::Absent:
      return count == 0;
    case WaitPredicate::CountAtLeast:
      return count >= condition.minCount;
    case WaitPredicate::CountBelow:
      return count < condition.minCount;
    case WaitPredicate::Present:
      break;
  }
  return count >= 1;
}
}  // namespace GameTest
