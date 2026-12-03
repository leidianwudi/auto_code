#include "vm_input.h"

#include <QHash>

#include <windows.h>

#include "game_automation/capability/util/command_runner.h"
#include "game_automation/capability/vm/vm_config.h"
#include "game_automation/runner/game_types.h"

namespace GameTest {
namespace {
/// @brief 脚本按键名到 Windows VK 的映射；未知名称明确报错。
WORD keyCode(QString text) {
  text = text.toUpper();
  if (text.startsWith("VK_")) text = text.mid(3);
  if (text.size() == 1 &&
      ((text[0] >= '0' && text[0] <= '9') || (text[0] >= 'A' && text[0] <= 'Z')))
    return text[0].unicode();
  static const QHash<QString, WORD> keys{
      {"ENTER", VK_RETURN},  {"ESCAPE", VK_ESCAPE}, {"ESC", VK_ESCAPE},    {"SPACE", VK_SPACE},
      {"TAB", VK_TAB},       {"SHIFT", VK_LSHIFT},  {"CTRL", VK_LCONTROL}, {"ALT", VK_LMENU},
      {"UP", VK_UP},         {"DOWN", VK_DOWN},     {"LEFT", VK_LEFT},     {"RIGHT", VK_RIGHT}};
  if (keys.contains(text)) return keys.value(text);
  bool ok = false;
  const int number = text.mid(1).toInt(&ok);
  if (text.startsWith('F') && ok && number >= 1 && number <= 24) return WORD(VK_F1 + number - 1);
  throw Error(ExitScript, "script", "Unsupported key code: " + text);
}

/// @brief VirtualBox 扫描码需要区分扩展键，否则方向键等会按成主键盘区键位。
bool extendedKey(WORD key) {
  switch (key) {
    case VK_LEFT:
    case VK_RIGHT:
    case VK_UP:
    case VK_DOWN:
    case VK_INSERT:
    case VK_DELETE:
    case VK_HOME:
    case VK_END:
    case VK_PRIOR:
    case VK_NEXT:
    case VK_RCONTROL:
    case VK_RMENU:
    case VK_DIVIDE:
    case VK_NUMLOCK:
      return true;
    default:
      return false;
  }
}

QStringList scanCodes(WORD key, bool down) {
  const UINT scan = MapVirtualKeyW(key, MAPVK_VK_TO_VSC);
  if (scan == 0) throw Error(ExitScript, "script", "Cannot map key to VirtualBox scancode");
  QStringList result;
  if (extendedKey(key)) result.append(QStringLiteral("e0"));
  const UINT code = down ? (scan & 0xff) : ((scan & 0xff) | 0x80);
  result.append(QString::number(code, 16).rightJustified(2, '0'));
  return result;
}
}  // namespace

struct VmInput::State {
  VmConfig config;
};

VmInput::VmInput(QJsonObject config) : m_state(std::make_unique<State>()) {
  m_state->config = VmConfig::parse(config);
}

VmInput::~VmInput() = default;

void VmInput::validate(const QJsonObject &command) {
  const QString device = command["device"].toString();
  if (m_state->config.hasInputCommand()) {
    if (device != "key" && device != "button" && device != "absolute" && device != "relative")
      throw Error(ExitScript, "script", "Unsupported VM input device");
    if ((device == "key" || device == "button") && !command["down"].isBool())
      throw Error(ExitScript, "script", "VM key/button input requires boolean down");
    if (device == "key") keyCode(command["code"].toString());
    if (device == "absolute" && (!command["x"].isDouble() || !command["y"].isDouble()))
      throw Error(ExitScript, "script", "VM absolute input requires numeric x/y");
    if (device == "relative" && (!command["dx"].isDouble() || !command["dy"].isDouble()))
      throw Error(ExitScript, "script", "VM relative input requires numeric dx/dy");
    return;
  }
  if (m_state->config.provider != "virtualbox")
    throw Error(ExitScript, "script",
                "vmrun has no native input injection; configure vm.inputCommand");
  if (device != "key")
    throw Error(ExitScript, "script",
                "VirtualBox CLI injects keyboard only; configure vm.inputCommand for mouse");
  if (!command["down"].isBool())
    throw Error(ExitScript, "script", "VM key input requires boolean down");
  keyCode(command["code"].toString());
}

void VmInput::send(const QJsonObject &command) {
  if (m_state->config.hasInputCommand()) {
    const QStringList expanded = m_state->config.expandInput(command);
    if (expanded.isEmpty()) throw Error(ExitInternal, "capability", "Empty vm.inputCommand");
    runCommand(expanded.first(), expanded.mid(1), m_state->config.timeoutMs, "vm input");
    return;
  }
  const QString device = command["device"].toString();
  if (device != "key")
    throw Error(ExitScript, "script", "Unsupported VirtualBox input device");
  const WORD key = keyCode(command["code"].toString());
  QStringList args{"controlvm", m_state->config.name, "keyboardputscancode"};
  args.append(scanCodes(key, command["down"].toBool()));
  runCommand(m_state->config.tool, args, m_state->config.timeoutMs,
             "VBoxManage keyboardputscancode");
}

QString VmInput::stateKey(const QJsonObject &command) const {
  const QString device = command["device"].toString();
  if (device != "key" && device != "button") return {};
  const QString value =
      device == "key" ? command["code"].toString() : command["button"].toString("left");
  return "vm:" + m_state->config.provider + ":" + device + ":" + value.toUpper();
}
}  // namespace GameTest
