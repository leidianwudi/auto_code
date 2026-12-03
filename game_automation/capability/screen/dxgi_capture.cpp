#include "dxgi_capture.h"

#include <d3d11.h>
#include <dxgi1_2.h>
#include <wincodec.h>
#include <windows.h>
#include <wrl/client.h>

#include <QFileInfo>
#include <vector>

#include "game_automation/runner/game_types.h"

namespace GameTest {
using Microsoft::WRL::ComPtr;

/// @brief 保留 HRESULT 供定位设备/格式错误，而不是将黑帧猜作特定原因。
static void check(HRESULT hr, const char *stage, int code = ExitEnvironment) {
  if (FAILED(hr))
    throw Error(code, code == ExitEnvironment ? "environment" : "capability",
                QString("%1 failed, HRESULT=0x%2").arg(stage).arg(quint32(hr), 8, 16, QChar('0')));
}

struct DesktopCapture::State {
  bool comInitialized = false;
  HWND window = nullptr;
  HANDLE process = nullptr;
  QJsonObject target;
  ~State() {
    if (process) CloseHandle(process);
  }
  DWORD processId = 0;
  HMONITOR monitor = nullptr;
  RECT outputRect{};
  ComPtr<ID3D11Device> device;
  ComPtr<ID3D11DeviceContext> context;
  ComPtr<IDXGIOutputDuplication> duplication;
  /// @brief staging 纹理按桌面尺寸缓存；每帧 CreateTexture2D 的驱动开销显著。
  ComPtr<ID3D11Texture2D> staging;
  D3D11_TEXTURE2D_DESC stagingDesc{};
  Frame desktop;
};

DesktopCapture::DesktopCapture() : m_state(std::make_unique<State>()) {
  const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  if (hr != RPC_E_CHANGED_MODE) check(hr, "CoInitializeEx");
  m_state->comInitialized = SUCCEEDED(hr);
}

DesktopCapture::~DesktopCapture() {
  const bool initialized = m_state->comInitialized;
  m_state.reset();
  if (initialized) CoUninitialize();
}

/// @brief 提取 UTF-16 窗口信息，避免标题含中文时绑定失败。
static QString titleOf(HWND window) {
  std::vector<wchar_t> text(GetWindowTextLengthW(window) + 1);
  GetWindowTextW(window, text.data(), int(text.size()));
  return QString::fromWCharArray(text.data());
}

QJsonObject DesktopCapture::bind(const QJsonObject &target) {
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
  m_state->duplication.Reset();
  m_state->context.Reset();
  m_state->device.Reset();
  m_state->staging.Reset();
  m_state->stagingDesc = {};
  m_state->desktop = {};
  m_state->window = query.matches.front();
  if (target["activate"].toBool(true)) SetForegroundWindow(m_state->window);
  GetWindowThreadProcessId(m_state->window, &m_state->processId);
  if (m_state->process) CloseHandle(m_state->process);
  m_state->process =
      OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, m_state->processId);
  if (!m_state->process) throw Error(ExitEnvironment, "environment", "Cannot retain target process identity");
  m_state->target = target;
  m_state->target["processId"] = int(m_state->processId);
  m_state->monitor = MonitorFromWindow(m_state->window, MONITOR_DEFAULTTONULL);

  ComPtr<IDXGIFactory1> factory;
  check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)), "CreateDXGIFactory1");
  ComPtr<IDXGIAdapter1> selected;
  ComPtr<IDXGIOutput> selectedOutput;
  for (UINT adapterIndex = 0;; ++adapterIndex) {
    ComPtr<IDXGIAdapter1> adapter;
    if (factory->EnumAdapters1(adapterIndex, &adapter) == DXGI_ERROR_NOT_FOUND) break;
    for (UINT outputIndex = 0;; ++outputIndex) {
      ComPtr<IDXGIOutput> output;
      if (adapter->EnumOutputs(outputIndex, &output) == DXGI_ERROR_NOT_FOUND) break;
      DXGI_OUTPUT_DESC desc{};
      check(output->GetDesc(&desc), "GetDesc");
      if (desc.Monitor == m_state->monitor) {
        if (desc.Rotation != DXGI_MODE_ROTATION_IDENTITY)
          throw Error(ExitEnvironment, "environment", "Rotated display is not enabled in this profile");
        selected = adapter;
        selectedOutput = output;
        m_state->outputRect = desc.DesktopCoordinates;
      }
    }
  }
  if (!selected) throw Error(ExitEnvironment, "environment", "No matching DXGI display output");
  check(D3D11CreateDevice(selected.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                          D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                          &m_state->device, nullptr, &m_state->context),
        "D3D11CreateDevice");
  ComPtr<IDXGIOutput1> output1;
  check(selectedOutput.As(&output1), "IDXGIOutput1");
  check(output1->DuplicateOutput(m_state->device.Get(), &m_state->duplication), "DuplicateOutput");
  return windowInfo();
}

QJsonObject DesktopCapture::windowInfo(bool requireForeground) const {
  DWORD processId = 0;
  GetWindowThreadProcessId(m_state->window, &processId);
  if (!m_state->process || WaitForSingleObject(m_state->process, 0) != WAIT_TIMEOUT ||
      !IsWindow(m_state->window) || processId != m_state->processId ||
      !IsWindowVisible(m_state->window) || IsIconic(m_state->window))
    throw Error(ExitEnvironment, "environment", "Bound window is gone, hidden, or minimized");
  if (requireForeground && GetForegroundWindow() != m_state->window)
    throw Error(ExitEnvironment, "environment", "Target lost foreground focus; no input sent");
  RECT rect{};
  POINT origin{};
  if (!GetClientRect(m_state->window, &rect) || !ClientToScreen(m_state->window, &origin))
    throw Error(ExitEnvironment, "environment", "Cannot obtain client rectangle");
  const auto &out = m_state->outputRect;
  if (origin.x < out.left || origin.y < out.top || origin.x + rect.right > out.right ||
      origin.y + rect.bottom > out.bottom || rect.right <= 0 || rect.bottom <= 0)
    throw Error(ExitEnvironment, "environment", "Client area must fit in one bound display");
  return {{"title", titleOf(m_state->window)},
          {"x", int(origin.x)},
          {"y", int(origin.y)},
          {"w", int(rect.right)},
          {"h", int(rect.bottom)},
          {"dpiScale", double(GetDpiForWindow(m_state->window)) / 96.0}};
}

/// @brief 从整屏 BGRA 帧裁出客户区；越界或非法尺寸返回空帧。
/// 纯函数便于离线单测覆盖负坐标、越界与全帧等裁剪边界。
Frame cropClientFrame(const Frame &desktop, int x, int y, int width, int height) {
  Frame frame;
  frame.width = width;
  frame.height = height;
  if (width <= 0 || height <= 0 || x < 0 || y < 0 || x + width > desktop.width ||
      y + height > desktop.height || desktop.width <= 0 || desktop.height <= 0 ||
      desktop.bgra.size() < qsizetype(desktop.width) * desktop.height * 4)
    return frame;
  frame.bgra.resize(qsizetype(width) * height * 4);
  for (int row = 0; row < height; ++row)
    memcpy(frame.bgra.data() + qsizetype(row) * width * 4,
           desktop.bgra.constData() + (qsizetype(y + row) * desktop.width + x) * 4, width * 4);
  return frame;
}

Frame DesktopCapture::capture() { return captureBounded(false); }

Frame DesktopCapture::captureBounded(bool rebuilt) {
  const auto window = windowInfo(true);
  DXGI_OUTDUPL_FRAME_INFO info{};
  ComPtr<IDXGIResource> resource;
  const HRESULT hr = m_state->duplication->AcquireNextFrame(50, &info, &resource);
  if (!rebuilt && (hr == DXGI_ERROR_ACCESS_LOST || hr == DXGI_ERROR_DEVICE_REMOVED ||
                   hr == DXGI_ERROR_DEVICE_RESET)) {
    // 只重建一次当前进程绑定，新的桌面/设备仍不满足条件时明确失败。
    const auto target = m_state->target;
    bind(target);
    return captureBounded(true);
  }
  if (hr != DXGI_ERROR_WAIT_TIMEOUT) {
    check(hr, "AcquireNextFrame");
    // 无论复制/映射是否失败，都释放获得的 DDA 帧。
    struct Release {
      IDXGIOutputDuplication *duplication;
      ~Release() { duplication->ReleaseFrame(); }
    } release{m_state->duplication.Get()};
    ComPtr<ID3D11Texture2D> texture;
    check(resource.As(&texture), "Frame texture");
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    // 复用缓存的 staging 纹理；桌面分辨率/格式变化才重建。
    if (!m_state->staging || m_state->stagingDesc.Width != desc.Width ||
        m_state->stagingDesc.Height != desc.Height ||
        m_state->stagingDesc.Format != desc.Format) {
      D3D11_TEXTURE2D_DESC requested = desc;
      requested.BindFlags = 0;
      requested.MiscFlags = 0;
      requested.Usage = D3D11_USAGE_STAGING;
      requested.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
      m_state->staging.Reset();
      check(m_state->device->CreateTexture2D(&requested, nullptr, &m_state->staging),
            "Staging texture");
      m_state->stagingDesc = desc;
    }
    m_state->context->CopyResource(m_state->staging.Get(), texture.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    check(m_state->context->Map(m_state->staging.Get(), 0, D3D11_MAP_READ, 0, &mapped), "Map");
    Frame desktop;
    desktop.width = int(desc.Width);
    desktop.height = int(desc.Height);
    desktop.bgra.resize(qsizetype(desc.Width) * desc.Height * 4);
    for (int row = 0; row < desktop.height; ++row)
      memcpy(desktop.bgra.data() + qsizetype(row) * desktop.width * 4,
             static_cast<const char *>(mapped.pData) + qsizetype(row) * mapped.RowPitch,
             desktop.width * 4);
    m_state->context->Unmap(m_state->staging.Get(), 0);
    m_state->desktop = std::move(desktop);
  }
  if (m_state->desktop.bgra.isEmpty())
    throw Error(ExitEnvironment, "environment", "No desktop frame received before capture timeout");
  const int x = window["x"].toInt() - m_state->outputRect.left;
  const int y = window["y"].toInt() - m_state->outputRect.top;
  Frame frame = cropClientFrame(m_state->desktop, x, y, window["w"].toInt(), window["h"].toInt());
  if (frame.bgra.isEmpty())
    throw Error(ExitEnvironment, "environment", "Client area is outside the captured desktop frame");
  frame.updated = hr != DXGI_ERROR_WAIT_TIMEOUT && info.LastPresentTime.QuadPart != 0;
  return frame;
}

Frame DesktopCapture::readImage(const QString &path) {
  ComPtr<IWICImagingFactory> factory;
  check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                         IID_PPV_ARGS(&factory)),
        "WIC factory", ExitPackage);
  ComPtr<IWICBitmapDecoder> decoder;
  check(factory->CreateDecoderFromFilename(reinterpret_cast<LPCWSTR>(path.utf16()), nullptr,
                                           GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder),
        "Read image", ExitPackage);
  ComPtr<IWICBitmapFrameDecode> decoded;
  check(decoder->GetFrame(0, &decoded), "Decode frame", 4);
  ComPtr<IWICFormatConverter> converter;
  check(factory->CreateFormatConverter(&converter), "Pixel converter", 4);
  check(converter->Initialize(decoded.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone,
                              nullptr, 0, WICBitmapPaletteTypeCustom),
        "Convert BGRA", 4);
  UINT width = 0, height = 0;
  check(converter->GetSize(&width, &height), "Image size", 4);
  if (width == 0 || height == 0 || quint64(width) * height > 32 * 1024 * 1024)
    throw Error(ExitPackage, "package", "Image exceeds pixel budget or has empty size");
  Frame frame;
  frame.width = int(width);
  frame.height = int(height);
  frame.bgra.resize(qsizetype(width) * height * 4);
  check(converter->CopyPixels(nullptr, width * 4, UINT(frame.bgra.size()),
                              reinterpret_cast<BYTE *>(frame.bgra.data())),
        "Read pixels", 4);
  return frame;
}

void DesktopCapture::saveImage(const Frame &frame, const QString &path) {
  ComPtr<IWICImagingFactory> factory;
  check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                         IID_PPV_ARGS(&factory)),
        "WIC factory", 6);
  ComPtr<IWICStream> stream;
  check(factory->CreateStream(&stream), "WIC stream", 6);
  check(stream->InitializeFromFilename(reinterpret_cast<LPCWSTR>(path.utf16()), GENERIC_WRITE),
        "Evidence file", 6);
  ComPtr<IWICBitmapEncoder> encoder;
  check(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder), "PNG encoder", 6);
  check(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache), "PNG initialize", 6);
  ComPtr<IWICBitmapFrameEncode> encoded;
  check(encoder->CreateNewFrame(&encoded, nullptr), "PNG frame", 6);
  check(encoded->Initialize(nullptr), "PNG frame initialize", 6);
  check(encoded->SetSize(frame.width, frame.height), "PNG size", 6);
  WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
  check(encoded->SetPixelFormat(&format), "PNG pixel format", 6);
  if (format != GUID_WICPixelFormat32bppBGRA)
    throw Error(ExitInternal, "capability", "PNG encoder rejected BGRA format");
  check(encoded->WritePixels(frame.height, frame.width * 4, UINT(frame.bgra.size()),
                             reinterpret_cast<BYTE *>(const_cast<char *>(frame.bgra.constData()))),
        "PNG write", 6);
  check(encoded->Commit(), "PNG frame commit", 6);
  check(encoder->Commit(), "PNG commit", 6);
}
}  // namespace GameTest

namespace GameTest {
QJsonArray DesktopCapture::adapters() {
  ComPtr<IDXGIFactory1> factory;
  check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)), "CreateDXGIFactory1");
  QJsonArray result;
  for (UINT index = 0;; ++index) {
    ComPtr<IDXGIAdapter1> adapter;
    const HRESULT status = factory->EnumAdapters1(index, &adapter);
    if (status == DXGI_ERROR_NOT_FOUND) break;
    check(status, "EnumAdapters1");
    DXGI_ADAPTER_DESC1 description{};
    check(adapter->GetDesc1(&description), "GetDesc1");
    result.append(
        QJsonObject{{"deviceId", int(index)},
                    {"luid", QString("%1:%2")
                                 .arg(quint32(description.AdapterLuid.HighPart), 8, 16, QChar('0'))
                                 .arg(description.AdapterLuid.LowPart, 8, 16, QChar('0'))},
                    {"name", QString::fromWCharArray(description.Description)},
                    {"dedicatedVideoMemoryBytes", double(description.DedicatedVideoMemory)},
                    {"software", bool(description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)}});
  }
  return result;
}
}  // namespace GameTest
