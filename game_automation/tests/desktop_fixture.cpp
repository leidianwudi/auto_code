#include <windows.h>

#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <cstdio>

namespace {
/// @brief 受控窗口只记录自身收到的消息，供真实 SendInput 与强杀释放回归。
void emitEvent(const char *name, int value = 0) {
  const auto bytes =
      QJsonDocument(QJsonObject{{"type", name}, {"value", value}}).toJson(QJsonDocument::Compact) +
      '\n';
  std::fwrite(bytes.constData(), 1, bytes.size(), stdout);
  std::fflush(stdout);
}

LRESULT CALLBACK fixtureProc(HWND window, UINT message, WPARAM word, LPARAM value) {
  switch (message) {
    case WM_PAINT: {
      PAINTSTRUCT paint{};
      HDC dc = BeginPaint(window, &paint);
      RECT rect{};
      GetClientRect(window, &rect);
      FillRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
      SetTextColor(dc, RGB(0, 0, 0));
      const wchar_t *text = L"Game automation owned test window";
      TextOutW(dc, 20, 20, text, lstrlenW(text));
      EndPaint(window, &paint);
      return 0;
    }
    case WM_KEYDOWN:
      emitEvent("keyDown", int(word));
      return 0;
    case WM_KEYUP:
      emitEvent("keyUp", int(word));
      return 0;
    case WM_LBUTTONUP:
      emitEvent("click");
      return 0;
    case WM_DESTROY:
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(window, message, word, value);
}
}  // namespace

int main(int argc, char **argv) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  QCoreApplication app(argc, argv);
  const QString title = app.arguments().value(1, "GameAutomationFixture");
  WNDCLASSW type{};
  type.lpfnWndProc = fixtureProc;
  type.hInstance = GetModuleHandleW(nullptr);
  type.lpszClassName = L"GameAutomationFixture";
  type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  if (!RegisterClassW(&type)) return 1;
  HWND window =
      CreateWindowExW(WS_EX_TOPMOST, type.lpszClassName, reinterpret_cast<LPCWSTR>(title.utf16()),
                      WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 500, 360, nullptr, nullptr,
                      type.hInstance, nullptr);
  if (!window) return 1;
  SetForegroundWindow(window);
  UpdateWindow(window);
  emitEvent("ready");
  MSG message{};
  while (GetMessageW(&message, nullptr, 0, 0) > 0) {
    TranslateMessage(&message);
    DispatchMessageW(&message);
  }
  return 0;
}
