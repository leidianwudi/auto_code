#include "adb_capture.h"

#include <QRegularExpression>

#include "game_automation/capability/util/command_runner.h"
#include "game_automation/runner/game_types.h"
#include "image_codec.h"

namespace GameTest {
bool parseAdbScreenSize(const QString &text, int *width, int *height) {
  static const QRegularExpression overrideSize("Override size:\\s*(\\d+)x(\\d+)");
  static const QRegularExpression physicalSize("Physical size:\\s*(\\d+)x(\\d+)");
  auto match = overrideSize.match(text);
  if (!match.hasMatch()) match = physicalSize.match(text);
  if (!match.hasMatch()) return false;
  const int parsedWidth = match.captured(1).toInt();
  const int parsedHeight = match.captured(2).toInt();
  if (parsedWidth <= 0 || parsedHeight <= 0) return false;
  if (width) *width = parsedWidth;
  if (height) *height = parsedHeight;
  return true;
}

struct AdbCapture::State {
  QString program;
  QString serial;
  int width = 0;
  int height = 0;
};

AdbCapture::AdbCapture(QJsonObject config) : m_state(std::make_unique<State>()) {
  m_state->program = config["path"].toString().trimmed();
  if (m_state->program.isEmpty()) m_state->program = "adb";
  m_state->serial = config["serial"].toString().trimmed();
  if (m_state->serial.isEmpty())
    throw Error(ExitPackage, "package", "ADB source requires adb.serial");
}

AdbCapture::~AdbCapture() = default;

QJsonObject AdbCapture::bind(const QJsonObject &) {
  const auto deviceState = [this] {
    return QString::fromUtf8(
               runCommand(m_state->program, {"-s", m_state->serial, "get-state"}, 10000,
                          "adb get-state"))
        .trimmed();
  };
  QString state;
  try {
    state = deviceState();
  } catch (const Error &) {
    // 模拟器通常以 127.0.0.1:端口 暴露 adb；首次运行先尝试连接一次。
    if (!m_state->serial.contains(':')) throw;
    runCommand(m_state->program, {"connect", m_state->serial}, 15000, "adb connect");
    state = deviceState();
  }
  if (state != "device")
    throw Error(ExitEnvironment, "environment", "ADB device is not ready: " + state);
  const QByteArray sizeOutput = runCommand(
      m_state->program, {"-s", m_state->serial, "shell", "wm", "size"}, 10000, "adb wm size");
  if (!parseAdbScreenSize(QString::fromUtf8(sizeOutput), &m_state->width, &m_state->height))
    throw Error(ExitEnvironment, "environment",
                "Cannot parse adb wm size output: " +
                    QString::fromUtf8(sizeOutput).trimmed().left(256));
  return windowInfo(false);
}

Frame AdbCapture::capture() {
  const QByteArray png = runCommand(m_state->program,
                                    {"-s", m_state->serial, "exec-out", "screencap", "-p"}, 15000,
                                    "adb screencap");
  Frame frame = decodeImageBytes(png, "ADB screenshot");
  // 设备旋转时 wm size 与实际帧可能不同，以最新帧为准更新点击边界。
  m_state->width = frame.width;
  m_state->height = frame.height;
  frame.updated = true;
  return frame;
}

QJsonObject AdbCapture::windowInfo(bool) const {
  if (m_state->width <= 0 || m_state->height <= 0)
    throw Error(ExitEnvironment, "environment", "ADB capture is not bound");
  return {{"title", "adb:" + m_state->serial},
          {"x", 0},
          {"y", 0},
          {"w", m_state->width},
          {"h", m_state->height},
          {"dpiScale", 1.0},
          {"serial", m_state->serial}};
}

QString AdbCapture::name() const { return QStringLiteral("adb"); }
}  // namespace GameTest
