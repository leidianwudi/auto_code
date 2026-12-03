#include "input_backend.h"

#include "adb_input.h"
#include "send_input.h"
#include "vm_input.h"
#include "game_automation/runner/game_types.h"

namespace GameTest {
std::unique_ptr<InputBackend> createInputBackend(const QJsonObject &source) {
  const QString type = source["type"].toString();
  if (type == "window") return std::make_unique<NativeInputBackend>();
  if (type == "adb") return std::make_unique<AdbInput>(source["adb"].toObject());
  if (type == "vm") return std::make_unique<VmInput>(source["vm"].toObject());
  throw Error(ExitPackage, "package", "Input backend requires window, adb or vm source");
}
}  // namespace GameTest
