#pragma once

#include <objbase.h>

#include "game_automation/runner/game_types.h"

namespace GameTest {
/// @brief 能力可在 worker、probe 或线程中单独使用，不依赖 GUI 隐式初始化 COM。
class ComApartment {
public:
  ComApartment() : m_result(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {
    if (FAILED(m_result) && m_result != RPC_E_CHANGED_MODE)
      throw Error(ExitEnvironment, "environment", "Cannot initialize COM apartment");
  }
  ~ComApartment() {
    if (SUCCEEDED(m_result)) CoUninitialize();
  }
  ComApartment(const ComApartment &) = delete;
  ComApartment &operator=(const ComApartment &) = delete;

private:
  HRESULT m_result;
};
}  // namespace GameTest
