#include "window_target.h"

#include <vector>

#include "game_automation/runner/game_types.h"

namespace GameTest {
namespace {
/// @brief 提取 UTF-16 窗口信息，避免标题含中文时绑定失败。
QString titleOf(HWND window) {
  std::vector<wchar_t> text(GetWindowTextLengthW(window) + 1);
  GetWindowTextW(window, text.data(), int(text.size()));
  return QString::fromWCharArray(text.data());
}
}  // namespace

WindowTarget::~WindowTarget() {
  if (m_process) CloseHandle(m_process);
}

void WindowTarget::bind(const QJsonObject &target) {
  struct Query {
    QJsonObject target;
    std::vector<HWND> matches;
  } query{target, {}};
  if (target["title"].toString().isEmpty() && target["className"].toString().isEmpty())
    throw Error(ExitPackage, "package", "Window target needs title or className");
  EnumWindows(
      [](HWND window, LPARAM value) -> BOOL {
        auto &query = *reinterpret_cast<Query *>(value);
        if (!IsWindowVisible(window) || IsIconic(window)) return TRUE;
        wchar_t buffer[256]{};
        GetClassNameW(window, buffer, 256);
        const QString title = titleOf(window);
        const QString className = QString::fromWCharArray(buffer);
        const bool exact = query.target["match"].toString("contains") == "exact";
        const auto matches = [exact](const QString &actual, const QString &wanted) {
          return wanted.isEmpty() || (exact ? actual == wanted : actual.contains(wanted));
        };
        DWORD processId = 0;
        GetWindowThreadProcessId(window, &processId);
        const int wantedPid = query.target["processId"].toInt(0);
        if (matches(title, query.target["title"].toString()) &&
            matches(className, query.target["className"].toString()) &&
            (wantedPid == 0 || DWORD(wantedPid) == processId))
          query.matches.push_back(window);
        return TRUE;
      },
      reinterpret_cast<LPARAM>(&query));
  if (query.matches.size() != 1)
    throw Error(ExitEnvironment, "environment",
                QString("Expected one target window, found %1").arg(query.matches.size()));
  m_window = query.matches.front();
  if (target["activate"].toBool(true)) SetForegroundWindow(m_window);
  DWORD processId = 0;
  GetWindowThreadProcessId(m_window, &processId);
  if (m_process) CloseHandle(m_process);
  m_process =
      OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
  if (!m_process)
    throw Error(ExitEnvironment, "environment", "Cannot retain target process identity");
  m_processId = processId;
  m_target = target;
  m_target["processId"] = int(m_processId);
}

QJsonObject WindowTarget::info(bool requireForeground) const {
  DWORD processId = 0;
  GetWindowThreadProcessId(m_window, &processId);
  if (!m_process || WaitForSingleObject(m_process, 0) != WAIT_TIMEOUT ||
      !IsWindow(m_window) || processId != m_processId || !IsWindowVisible(m_window) ||
      IsIconic(m_window))
    throw Error(ExitEnvironment, "environment", "Bound window is gone, hidden, or minimized");
  if (requireForeground && GetForegroundWindow() != m_window)
    throw Error(ExitEnvironment, "environment", "Target lost foreground focus; no input sent");
  RECT rect{};
  POINT origin{};
  if (!GetClientRect(m_window, &rect) || !ClientToScreen(m_window, &origin))
    throw Error(ExitEnvironment, "environment", "Cannot obtain client rectangle");
  return {{"title", titleOf(m_window)},
          {"x", int(origin.x)},
          {"y", int(origin.y)},
          {"w", int(rect.right)},
          {"h", int(rect.bottom)},
          {"dpiScale", double(GetDpiForWindow(m_window)) / 96.0}};
}
}  // namespace GameTest
