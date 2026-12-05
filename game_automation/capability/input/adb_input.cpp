#include "adb_input.h"

#include <QHash>
#include <QRegularExpression>

#include "game_automation/capability/util/command_runner.h"
#include "game_automation/runner/game_types.h"

namespace GameTest {
namespace {
/// @brief 将脚本按键名映射为 Android keyevent 名称；未知名称明确报错。
QString androidKey(const QString &code) {
  QString text = code.trimmed().toUpper();
  if (text.startsWith("KEYCODE_")) {
    if (!QRegularExpression("^KEYCODE_[A-Z0-9_]+$").match(text).hasMatch())
      throw Error(ExitScript, "script", "Invalid Android key code");
    return text;
  }
  if (text.startsWith("VK_")) text = text.mid(3);
  static const QHash<QString, QString> keys{
      {"BACK", "KEYCODE_BACK"},          {"HOME", "KEYCODE_HOME"},
      {"RECENTS", "KEYCODE_APP_SWITCH"}, {"ENTER", "KEYCODE_ENTER"},
      {"ESCAPE", "KEYCODE_ESCAPE"},      {"ESC", "KEYCODE_ESCAPE"},
      {"SPACE", "KEYCODE_SPACE"},        {"TAB", "KEYCODE_TAB"},
      {"SHIFT", "KEYCODE_SHIFT_LEFT"},   {"CTRL", "KEYCODE_CTRL_LEFT"},
      {"ALT", "KEYCODE_ALT_LEFT"},       {"UP", "KEYCODE_DPAD_UP"},
      {"DOWN", "KEYCODE_DPAD_DOWN"},     {"LEFT", "KEYCODE_DPAD_LEFT"},
      {"RIGHT", "KEYCODE_DPAD_RIGHT"}};
  if (keys.contains(text)) return keys.value(text);
  if (text.size() == 1 && text[0].isLetterOrNumber()) return "KEYCODE_" + text;
  bool ok = false;
  if (text.startsWith('F')) {
    const int number = text.mid(1).toInt(&ok);
    if (ok && number >= 1 && number <= 12) return "KEYCODE_F" + QString::number(number);
  }
  throw Error(ExitScript, "script", "Unsupported Android key code: " + code);
}
}  // namespace

struct AdbInput::State {
  QString program;
  QString serial;
  int x = 0;
  int y = 0;
  bool positioned = false;
};

AdbInput::AdbInput(QJsonObject config) : m_state(std::make_unique<State>()) {
  m_state->program = config["path"].toString().trimmed();
  if (m_state->program.isEmpty()) m_state->program = "adb";
  m_state->serial = config["serial"].toString().trimmed();
  if (m_state->serial.isEmpty())
    throw Error(ExitPackage, "package", "ADB source requires adb.serial");
}

AdbInput::~AdbInput() = default;

void AdbInput::validate(const QJsonObject &command) {
  const QString device = command["device"].toString();
  if (device == "gesture") {
    for (const auto &key : {"x1", "y1", "x2", "y2", "durationMs"}) {
      const auto value = command.value(key);
      if (!value.isDouble() || value.toDouble() != value.toInt(-1) || value.toInt() < 0 ||
          value.toInt() > (QString(key) == "durationMs" ? 2000 : 32768))
        throw Error(ExitScript, "script", "Invalid gesture parameter: " + QString(key));
    }
    if (command["durationMs"].toInt() < 100)
      throw Error(ExitScript, "script", "Gesture duration requires 100..2000ms");
    return;
  }
  if (device == "text") {
    const QString text = command["text"].toString();
    if (!command["text"].isString() || text.isEmpty() || text.size() > 512 ||
        !QRegularExpression("^[A-Za-z0-9 .,_@:/+-]+$").match(text).hasMatch())
      throw Error(ExitScript, "script",
                  "ADB text supports ASCII letters, digits, space and .,_@:/+- only");
    return;
  }
  if (device == "key") {
    androidKey(command["code"].toString());
    if (!command["down"].isBool())
      throw Error(ExitScript, "script", "Key input requires boolean down");
    return;
  }
  if (device == "absolute") {
    if (!command["x"].isDouble() || !command["y"].isDouble())
      throw Error(ExitScript, "script", "Absolute input requires numeric x/y");
    return;
  }
  if (device == "button") {
    if (!command["down"].isBool())
      throw Error(ExitScript, "script", "Button input requires boolean down");
    if (command["button"].toString("left") != "left")
      throw Error(ExitScript, "script", "ADB input supports left button only");
    return;
  }
  if (device == "relative")
    throw Error(ExitScript, "script", "ADB input does not support relative movement");
  throw Error(ExitScript, "script", "Unsupported input device");
}

void AdbInput::send(const QJsonObject &command) {
  validate(command);
  const QString device = command["device"].toString();
  if (device == "gesture") {
    QStringList args{"-s", m_state->serial, "shell", "input", "swipe"};
    for (const auto &key : {"x1", "y1", "x2", "y2", "durationMs"})
      args << QString::number(command[key].toInt());
    runCommand(m_state->program, args, 5000, "adb gesture");
    return;
  }
  if (device == "text") {
    QString text = command["text"].toString();
    text.replace(" ", "%s");
    runCommand(m_state->program, {"-s", m_state->serial, "shell", "input", "text", text}, 5000,
               "adb text");
    return;
  }
  if (device == "absolute") {
    m_state->x = command["x"].toInt();
    m_state->y = command["y"].toInt();
    m_state->positioned = true;
    return;
  }
  if (device == "button") {
    // tap 在按下时一次完成；抬起无动作，因此 ADB 通道没有需要异常释放的按住状态。
    if (!command["down"].toBool()) return;
    if (!m_state->positioned)
      throw Error(ExitScript, "script", "ADB tap requires an absolute position first");
    runCommand(m_state->program,
               {"-s", m_state->serial, "shell", "input", "tap", QString::number(m_state->x),
                QString::number(m_state->y)},
               15000, "adb input tap");
    return;
  }
  if (device == "key") {
    if (!command["down"].toBool()) return;
    runCommand(m_state->program,
               {"-s", m_state->serial, "shell", "input", "keyevent",
                androidKey(command["code"].toString())},
               15000, "adb input keyevent");
    return;
  }
  throw Error(ExitScript, "script", "Unsupported input device");
}

QString AdbInput::stateKey(const QJsonObject &) const { return {}; }
}  // namespace GameTest
