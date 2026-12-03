#pragma once

#include <QJsonObject>
#include <memory>

#include "game_automation/capability/screen/dxgi_capture.h"
#include "game_automation/runner/case_package.h"

namespace GameTest {
/// @brief 固定 NCHW/float32 检测器；显式模型契约，禁止猜测 ONNX 输出布局。
class DetectorOnnx {
public:
  explicit DetectorOnnx(const CasePackage &package);
  ~DetectorOnnx();
  /// @brief 同步完成推理、解码与按类别 NMS，映射回客户区坐标。
  QJsonObject run(const Frame &frame, const QJsonObject &args);

  /// @brief 同一模型会话复用时刷新阈值和 ROI；运行时参数由调用方校验一致。
  void reconfigure(const CasePackage &package);

private:
  struct State;
  std::unique_ptr<State> m_state;
};
}  // namespace GameTest
