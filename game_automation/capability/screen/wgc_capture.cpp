#include "wgc_capture.h"

#include <d3d11.h>
#include <dwmapi.h>
#include <windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <utility>

#include <winrt/base.h>
#pragma warning(push, 0)
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <winrt/Windows.Graphics.h>
#pragma warning(pop)
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>

#include "game_automation/runner/game_types.h"
#include "window_target.h"

namespace GameTest {
using Microsoft::WRL::ComPtr;
namespace wgc = winrt::Windows::Graphics::Capture;
namespace wgdx = winrt::Windows::Graphics::DirectX;
namespace wd3d = winrt::Windows::Graphics::DirectX::Direct3D11;

namespace {
/// @brief 保留 HRESULT 供定位 WGC/D3D 错误，不将黑帧猜作特定原因。
void check(HRESULT hr, const char *stage) {
  if (FAILED(hr))
    throw Error(ExitEnvironment, "environment",
                QString("%1 failed, HRESULT=0x%2").arg(stage).arg(quint32(hr), 8, 16, QChar('0')));
}

QString fromHresult(const winrt::hresult_error &error) {
  return QString("HRESULT=0x%1 %2")
      .arg(quint32(error.code()), 8, 16, QChar('0'))
      .arg(QString::fromWCharArray(error.message().c_str()));
}

/// @brief 帧池回调与抓帧线程共享的最小状态，避免回调持有采集对象生命周期。
struct FrameSink {
  std::mutex mutex;
  std::condition_variable condition;
  wgc::Direct3D11CaptureFrame pending{nullptr};
  bool stopped = false;
};

/// @brief 关闭 Direct3D11CaptureFrame，异常路径也不长时间占用帧池缓冲。
struct FrameCloser {
  wgc::Direct3D11CaptureFrame frame{nullptr};
  ~FrameCloser() {
    if (frame) {
      try {
        frame.Close();
      } catch (const winrt::hresult_error &) {
      }
    }
  }
};
}  // namespace

struct WgcCapture::State {
  WindowTarget target;
  bool apartmentInitialized = false;
  wgc::GraphicsCaptureItem item{nullptr};
  wgc::Direct3D11CaptureFramePool pool{nullptr};
  wgc::GraphicsCaptureSession session{nullptr};
  wd3d::IDirect3DDevice rtDevice{nullptr};
  winrt::Windows::Graphics::SizeInt32 poolSize{};
  winrt::event_token frameToken{};
  bool frameTokenValid = false;
  std::shared_ptr<FrameSink> sink = std::make_shared<FrameSink>();
  ComPtr<ID3D11Device> device;
  ComPtr<ID3D11DeviceContext> context;
  ComPtr<ID3D11Texture2D> staging;
  D3D11_TEXTURE2D_DESC stagingDesc{};
  Frame last;

  ~State() {
    teardown();
    if (apartmentInitialized) winrt::uninit_apartment();
  }

  /// @brief 停止会话与回调；重复调用安全，回调已持有的 sink 由 shared_ptr 保活。
  void teardown() {
    if (!sink) return;
    {
      std::lock_guard lock(sink->mutex);
      sink->stopped = true;
      sink->pending = nullptr;
    }
    sink->condition.notify_all();
    if (pool && frameTokenValid) {
      pool.FrameArrived(frameToken);
      frameTokenValid = false;
    }
    if (session) {
      try {
        session.Close();
      } catch (const winrt::hresult_error &) {
      }
    }
    if (pool) {
      try {
        pool.Close();
      } catch (const winrt::hresult_error &) {
      }
    }
    session = nullptr;
    pool = nullptr;
    item = nullptr;
    rtDevice = nullptr;
    sink = nullptr;
    last = {};
  }
};

WgcCapture::WgcCapture() : m_state(std::make_unique<State>()) {
  try {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    m_state->apartmentInitialized = true;
  } catch (const winrt::hresult_error &error) {
    throw Error(ExitEnvironment, "environment",
                "WGC requires a multithreaded COM apartment: " + fromHresult(error));
  }
}

WgcCapture::~WgcCapture() = default;

QJsonObject WgcCapture::bind(const QJsonObject &target) {
  try {
    m_state->teardown();
    m_state->sink = std::make_shared<FrameSink>();
    m_state->target.bind(target);
    if (!wgc::GraphicsCaptureSession::IsSupported())
      throw Error(ExitEnvironment, "environment",
                  "Windows Graphics Capture is not supported on this Windows version");
#ifdef WDA_EXCLUDEFROMCAPTURE
    DWORD affinity = 0;
    if (GetWindowDisplayAffinity(m_state->target.hwnd(), &affinity) &&
        affinity == WDA_EXCLUDEFROMCAPTURE)
      throw Error(ExitEnvironment, "environment",
                  "Target window excludes itself from capture (WDA_EXCLUDEFROMCAPTURE)");
#endif
    check(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                            D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                            &m_state->device, nullptr, &m_state->context),
          "D3D11CreateDevice");
    ComPtr<IDXGIDevice> dxgiDevice;
    check(m_state->device.As(&dxgiDevice), "DXGI device");
    winrt::com_ptr<::IInspectable> inspectable;
    check(CreateDirect3D11DeviceFromDXGIDevice(dxgiDevice.Get(), inspectable.put()),
          "Direct3D interop device");
    m_state->rtDevice = inspectable.as<wd3d::IDirect3DDevice>();

    auto interop =
        winrt::get_activation_factory<wgc::GraphicsCaptureItem, ::IGraphicsCaptureItemInterop>();
    check(interop->CreateForWindow(m_state->target.hwnd(),
                                   winrt::guid_of<wgc::GraphicsCaptureItem>(),
                                   winrt::put_abi(m_state->item)),
          "WGC CreateForWindow");
    m_state->pool = wgc::Direct3D11CaptureFramePool::CreateFreeThreaded(
        m_state->rtDevice, wgdx::DirectXPixelFormat::B8G8R8A8UIntNormalized, 2,
        m_state->item.Size());
    m_state->poolSize = m_state->item.Size();
    const auto sink = m_state->sink;
    m_state->frameToken = m_state->pool.FrameArrived(
        [sink](auto const &sender, auto const &) {
          try {
            auto captured = sender.TryGetNextFrame();
            std::lock_guard lock(sink->mutex);
            if (sink->stopped) return;
            sink->pending = std::move(captured);
            sink->condition.notify_all();
          } catch (const winrt::hresult_error &) {
            // 会话关闭/窗口销毁时的回调失败由下一次 capture 的窗口校验统一报告。
          }
        });
    m_state->frameTokenValid = true;
    m_state->session = m_state->pool.CreateCaptureSession(m_state->item);
    m_state->session.IsCursorCaptureEnabled(false);
    try {
      if (auto borderless = m_state->session.try_as<wgc::IGraphicsCaptureSession3>())
        borderless.IsBorderRequired(false);
    } catch (const winrt::hresult_error &) {
      // Windows 10 早期版本不支持关闭捕获边框，保持系统默认。
    }
    m_state->session.StartCapture();
    return windowInfo(false);
  } catch (const Error &) {
    m_state->teardown();
    throw;
  } catch (const winrt::hresult_error &error) {
    m_state->teardown();
    throw Error(ExitEnvironment, "environment", "WGC bind failed: " + fromHresult(error));
  }
}

Frame WgcCapture::capture() {
  try {
    if (!m_state->sink || !m_state->pool)
      throw Error(ExitEnvironment, "environment", "WGC capture is not bound");
    // 先校验窗口仍可见、未最小化；最小化时 item.Size() 可能退化，不能用于重建帧池。
    (void)m_state->target.info(false);
    const auto currentSize = m_state->item.Size();
    if (currentSize.Width != m_state->poolSize.Width ||
        currentSize.Height != m_state->poolSize.Height) {
      m_state->pool.Recreate(m_state->rtDevice,
                             wgdx::DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, currentSize);
      m_state->poolSize = currentSize;
      std::lock_guard lock(m_state->sink->mutex);
      m_state->sink->pending = nullptr;
    }
    wgc::Direct3D11CaptureFrame captured{nullptr};
    {
      std::unique_lock lock(m_state->sink->mutex);
      // 静态窗口不会持续产生新帧：已有缓存时立即复用，只有首帧才等待。
      const auto wait = m_state->last.bgra.isEmpty() ? std::chrono::milliseconds(1000)
                                                     : std::chrono::milliseconds(0);
      const bool ready = m_state->sink->condition.wait_for(
          lock, wait, [&] { return m_state->sink->pending != nullptr || m_state->sink->stopped; });
      if (m_state->sink->stopped)
        throw Error(ExitEnvironment, "environment", "WGC session is closed");
      if (!ready || !m_state->sink->pending) {
        if (!m_state->last.bgra.isEmpty()) {
          Frame stale = m_state->last;
          stale.updated = false;
          return stale;
        }
        throw Error(ExitEnvironment, "environment",
                    "WGC did not deliver a frame before capture timeout");
      }
      captured = std::exchange(m_state->sink->pending, nullptr);
    }
    FrameCloser closer{std::move(captured)};
    ComPtr<ID3D11Texture2D> texture;
    check(closer.frame.Surface()
              .as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>()
              ->GetInterface(IID_PPV_ARGS(&texture)),
          "WGC frame texture");
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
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
            "WGC staging texture");
      m_state->stagingDesc = desc;
    }
    m_state->context->CopyResource(m_state->staging.Get(), texture.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    check(m_state->context->Map(m_state->staging.Get(), 0, D3D11_MAP_READ, 0, &mapped),
          "WGC map");
    Frame full;
    full.width = int(desc.Width);
    full.height = int(desc.Height);
    full.bgra.resize(qsizetype(desc.Width) * desc.Height * 4);
    for (int row = 0; row < full.height; ++row)
      memcpy(full.bgra.data() + qsizetype(row) * full.width * 4,
             static_cast<const char *>(mapped.pData) + qsizetype(row) * mapped.RowPitch,
             full.width * 4);
    m_state->context->Unmap(m_state->staging.Get(), 0);

    // WGC 抓到的是含标题栏的整窗；按 DWM 实际边界换算客户区裁剪矩形。
    // 帧到达后重新读取几何，避免抓到帧之前窗口移动造成裁剪偏移。
    const auto geometry = m_state->target.info(false);
    RECT bounds{};
    if (FAILED(DwmGetWindowAttribute(m_state->target.hwnd(), DWMWA_EXTENDED_FRAME_BOUNDS, &bounds,
                                     sizeof(bounds))))
      GetWindowRect(m_state->target.hwnd(), &bounds);
    const int boundsWidth = int(bounds.right - bounds.left);
    const int boundsHeight = int(bounds.bottom - bounds.top);
    if (boundsWidth <= 0 || boundsHeight <= 0)
      throw Error(ExitEnvironment, "environment", "Cannot measure target window bounds");
    const double scaleX = double(full.width) / boundsWidth;
    const double scaleY = double(full.height) / boundsHeight;
    const int x = qRound((geometry["x"].toInt() - bounds.left) * scaleX);
    const int y = qRound((geometry["y"].toInt() - bounds.top) * scaleY);
    const int width = std::min(qRound(geometry["w"].toInt() * scaleX), full.width - x);
    const int height = std::min(qRound(geometry["h"].toInt() * scaleY), full.height - y);
    Frame frame = cropClientFrame(full, x, y, width, height);
    if (frame.bgra.isEmpty())
      throw Error(ExitEnvironment, "environment",
                  "Client area is outside the captured window frame");
    frame.updated = true;
    m_state->last = frame;
    return frame;
  } catch (const Error &) {
    throw;
  } catch (const winrt::hresult_error &error) {
    throw Error(ExitEnvironment, "environment", "WGC capture failed: " + fromHresult(error));
  }
}

QJsonObject WgcCapture::windowInfo(bool requireForeground) const {
  return m_state->target.info(requireForeground);
}

QString WgcCapture::name() const { return QStringLiteral("wgc"); }
}  // namespace GameTest
