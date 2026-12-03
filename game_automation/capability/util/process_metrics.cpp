#include "process_metrics.h"

// clang-format off
#include <windows.h>
#include <psapi.h>
#include <dxgi1_4.h>
// clang-format on
#include <wrl/client.h>

#include <QJsonArray>

namespace GameTest {
QJsonObject processMetrics() {
  QJsonObject result;
  PROCESS_MEMORY_COUNTERS_EX memory{};
  if (GetProcessMemoryInfo(GetCurrentProcess(),
                           reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&memory), sizeof(memory))) {
    result["workingSetBytes"] = double(memory.WorkingSetSize);
    result["peakWorkingSetBytes"] = double(memory.PeakWorkingSetSize);
    result["privateBytes"] = double(memory.PrivateUsage);
  }
  DWORD handles = 0;
  if (GetProcessHandleCount(GetCurrentProcess(), &handles)) result["handles"] = int(handles);
  using Microsoft::WRL::ComPtr;
  ComPtr<IDXGIFactory1> factory;
  QJsonArray adapters;
  if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
    for (UINT index = 0;; ++index) {
      ComPtr<IDXGIAdapter1> adapter;
      if (factory->EnumAdapters1(index, &adapter) != S_OK) break;
      DXGI_ADAPTER_DESC1 description{};
      adapter->GetDesc1(&description);
      ComPtr<IDXGIAdapter3> adapter3;
      QJsonObject entry{{"deviceId", int(index)},
                        {"name", QString::fromWCharArray(description.Description)}};
      DXGI_QUERY_VIDEO_MEMORY_INFO local{};
      if (SUCCEEDED(adapter.As(&adapter3)) &&
          SUCCEEDED(adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &local))) {
        entry["localBytes"] = double(local.CurrentUsage);
        entry["localBudgetBytes"] = double(local.Budget);
        DXGI_QUERY_VIDEO_MEMORY_INFO shared{};
        if (SUCCEEDED(
                adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &shared)))
          entry["sharedBytes"] = double(shared.CurrentUsage);
      } else
        entry["available"] = false;
      adapters.append(entry);
    }
  }
  result["gpu"] = adapters;
  return result;
}
}  // namespace GameTest
