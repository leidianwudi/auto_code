#include "capture_backend.h"

#include "adb_capture.h"
#include "dxgi_capture.h"
#include "vm_capture.h"
#include "wgc_capture.h"
#include "game_automation/runner/game_types.h"

namespace GameTest {
std::unique_ptr<CaptureBackend> createCaptureBackend(const QJsonObject &source) {
  const QString type = source["type"].toString();
  if (type == "adb") return std::make_unique<AdbCapture>(source["adb"].toObject());
  if (type == "vm") return std::make_unique<VmCapture>(source["vm"].toObject());
  if (type != "window")
    throw Error(ExitPackage, "package", "Capture backend requires window, adb or vm source");
  const QString backend = source["capture"].toString("dda");
  if (backend == "dda") return std::make_unique<DesktopCapture>();
  if (backend == "wgc") return std::make_unique<WgcCapture>();
  throw Error(ExitPackage, "package", "source.capture must be dda or wgc");
}
}  // namespace GameTest
