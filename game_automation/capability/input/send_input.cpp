#include "send_input.h"

#include <windows.h>

#include <QMap>

#include "game_automation/runner/game_types.h"

namespace GameTest {
/// @brief 显式映射常见键，未知名称报错而不悄悄发送空键。
static WORD keyCode(QString text) {
  text = text.toUpper();
  if (text.startsWith("VK_")) text = text.mid(3);
  if (text.size() == 1 &&
      ((text[0] >= '0' && text[0] <= '9') || (text[0] >= 'A' && text[0] <= 'Z')))
    return text[0].unicode();
  const QMap<QString, WORD> keys{{"ENTER", VK_RETURN},  {"ESCAPE", VK_ESCAPE}, {"ESC", VK_ESCAPE},
                                 {"SPACE", VK_SPACE},   {"TAB", VK_TAB},       {"SHIFT", VK_LSHIFT},
                                 {"CTRL", VK_LCONTROL}, {"ALT", VK_LMENU},     {"UP", VK_UP},
                                 {"DOWN", VK_DOWN},     {"LEFT", VK_LEFT},     {"RIGHT", VK_RIGHT}};
  if (keys.contains(text)) return keys.value(text);
  bool ok = false;
  const int number = text.mid(1).toInt(&ok);
  if (text.startsWith('F') && ok && number >= 1 && number <= 24) return WORD(VK_F1 + number - 1);
  throw Error(ExitScript, "script", "Unsupported key code: " + text);
}

QString NativeInput::stateKey(const QJsonObject &command) {
  return command["device"].toString() + ":" +
         command.value(command["device"] == "key" ? "code" : "button").toString().toUpper();
}

/// @brief 构造 INPUT 时只读取配置，不发送任何系统事件。
static INPUT buildInput(const QJsonObject &command) {
  INPUT input{};
  const QString device = command["device"].toString();
  const bool down = command["down"].toBool();
  if (device == "key") {
    input.type = INPUT_KEYBOARD;
    const WORD code = keyCode(command["code"].toString());
    input.ki.wScan = WORD(MapVirtualKeyW(code, MAPVK_VK_TO_VSC));
    input.ki.dwFlags = KEYEVENTF_SCANCODE | (down ? 0 : KEYEVENTF_KEYUP);
    if (code == VK_LEFT || code == VK_RIGHT || code == VK_UP || code == VK_DOWN)
      input.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
  } else {
    input.type = INPUT_MOUSE;
    if (device == "relative") {
      input.mi.dx = command["dx"].toInt();
      input.mi.dy = command["dy"].toInt();
      input.mi.dwFlags = MOUSEEVENTF_MOVE;
    } else if (device == "absolute") {
      const int left = GetSystemMetrics(SM_XVIRTUALSCREEN);
      const int top = GetSystemMetrics(SM_YVIRTUALSCREEN);
      const int width = GetSystemMetrics(SM_CXVIRTUALSCREEN);
      const int height = GetSystemMetrics(SM_CYVIRTUALSCREEN);
      input.mi.dx = LONG((qint64(command["x"].toInt()) - left) * 65535 / qMax(1, width - 1));
      input.mi.dy = LONG((qint64(command["y"].toInt()) - top) * 65535 / qMax(1, height - 1));
      input.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
    } else if (device == "button") {
      const auto button = command["button"].toString("left");
      if (button == "left")
        input.mi.dwFlags = down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP;
      else if (button == "right")
        input.mi.dwFlags = down ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP;
      else if (button == "middle")
        input.mi.dwFlags = down ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_MIDDLEUP;
      else
        throw Error(ExitScript, "script", "Unsupported mouse button");
    } else
      throw Error(ExitScript, "script", "Unsupported input device");
  }
  return input;
}

void NativeInput::validate(const QJsonObject &command) { (void)buildInput(command); }

void NativeInput::send(const QJsonObject &command) {
  INPUT input = buildInput(command);
  if (SendInput(1, &input, sizeof(input)) != 1)
    throw Error(ExitEnvironment, "environment", "SendInput failed; check focus, desktop and integrity levels");
}

void NativeInputBackend::send(const QJsonObject &command) { NativeInput::send(command); }

void NativeInputBackend::validate(const QJsonObject &command) { NativeInput::validate(command); }

QString NativeInputBackend::stateKey(const QJsonObject &command) const {
  const QString device = command["device"].toString();
  // 绝对/相对移动没有按住状态，不进入账本；键与按钮在异常时需要统一释放。
  return device == "key" || device == "button" ? NativeInput::stateKey(command) : QString();
}
}  // namespace GameTest
