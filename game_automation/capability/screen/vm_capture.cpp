#include "vm_capture.h"

#include <QFile>
#include <QTemporaryDir>

#include "game_automation/capability/util/command_runner.h"
#include "game_automation/capability/vm/vm_config.h"
#include "game_automation/runner/game_types.h"
#include "image_codec.h"

namespace GameTest {
struct VmCapture::State {
  VmConfig config;
  int width = 0;
  int height = 0;
  Frame primed;
  bool hasPrimed = false;
};

VmCapture::VmCapture(QJsonObject config) : m_state(std::make_unique<State>()) {
  m_state->config = VmConfig::parse(config);
}

VmCapture::~VmCapture() = default;

QJsonObject VmCapture::bind(const QJsonObject &) {
  if (m_state->config.provider == "virtualbox") {
    const QByteArray info = runCommand(m_state->config.tool,
                                       {"showvminfo", m_state->config.name, "--machinereadable"},
                                       m_state->config.timeoutMs, "VBoxManage showvminfo");
    if (!info.contains("VMState=\"running\""))
      throw Error(ExitEnvironment, "environment",
                  "VirtualBox VM is not running: " + m_state->config.name);
  }
  // 先抓一帧确定尺寸，并让同一次尝试的首次 capture 直接复用，避免重复截图。
  m_state->primed = captureOnce();
  m_state->hasPrimed = true;
  return windowInfo(false);
}

QJsonObject VmCapture::windowInfo(bool) const {
  if (m_state->width <= 0 || m_state->height <= 0)
    throw Error(ExitEnvironment, "environment", "VM capture is not bound");
  return {{"title", "vm:" + m_state->config.name},
          {"x", 0},
          {"y", 0},
          {"w", m_state->width},
          {"h", m_state->height},
          {"dpiScale", 1.0},
          {"provider", m_state->config.provider},
          {"name", m_state->config.name}};
}

Frame VmCapture::capture() {
  if (m_state->hasPrimed) {
    m_state->hasPrimed = false;
    Frame frame = std::move(m_state->primed);
    m_state->primed = {};
    return frame;
  }
  return captureOnce();
}

Frame VmCapture::captureOnce() {
  QTemporaryDir directory;
  if (!directory.isValid())
    throw Error(ExitInternal, "capability", "Cannot create temporary directory for VM capture");
  const QString path = directory.filePath("screen.png");
  runCommand(m_state->config.tool, m_state->config.captureArguments(path),
             m_state->config.timeoutMs,
             m_state->config.provider == "virtualbox" ? "VBoxManage screenshotpng"
                                                      : "vmrun captureScreen");
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly) || file.size() <= 0)
    throw Error(ExitEnvironment, "environment", "VM capture did not produce a screenshot");
  const QByteArray bytes = file.readAll();
  Frame frame = decodeImageBytes(bytes, "VM screenshot");
  m_state->width = frame.width;
  m_state->height = frame.height;
  frame.updated = true;
  return frame;
}

QString VmCapture::name() const { return QStringLiteral("vm"); }
}  // namespace GameTest
