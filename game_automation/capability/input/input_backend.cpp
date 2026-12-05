/**
 * @file input_backend.cpp
 * @brief 依据设备来源创建输入后端，不为未知来源隐式选择桌面输入。
 */
#include "input_backend.h"

#include "adb_input.h"
#include "game_automation/runner/game_types.h"
#include "send_input.h"
#include "vm_input.h"

namespace GameTest {
/// @brief 仅允许明确支持的设备来源；失败在准备阶段返回，避免向错误设备发送输入。
std::unique_ptr<InputBackend> createInputBackend(const QJsonObject &source) {
  const QString type = source["type"].toString();
  if (type == "window") return std::make_unique<NativeInputBackend>();
  if (type == "adb") return std::make_unique<AdbInput>(source["adb"].toObject());
  if (type == "vm") return std::make_unique<VmInput>(source["vm"].toObject());
  throw Error(ExitPackage, "package", "Input backend requires window, adb or vm source");
}
}  // namespace GameTest
