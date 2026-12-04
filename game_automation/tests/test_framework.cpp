#include <QByteArray>
#include <QJsonObject>
#include <QLockFile>
#include <cstdio>
#include <cstring>

#include "game_automation/capability/screen/adb_capture.h"
#include "game_automation/capability/screen/dxgi_capture.h"
#include "game_automation/common/runner_events.h"
#include "game_automation/runner/game_types.h"
#include "game_automation/runner/run_support.h"

/// @brief game_framework 纯函数回归：客户区裁剪边界与退出码聚合，不弹窗、不抓屏。
namespace {

int failures = 0;

#define CHECK(cond)                                              \
  do {                                                           \
    if (!(cond)) {                                               \
      std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); \
      ++failures;                                                \
    }                                                            \
  } while (false)

/// @brief 构造 width×height 的 BGRA 帧，像素值 = 行号（用于验证行序与行距）。
GameTest::Frame makeFrame(int width, int height) {
  GameTest::Frame frame;
  frame.width = width;
  frame.height = height;
  frame.bgra.resize(qsizetype(width) * height * 4);
  for (int row = 0; row < height; ++row)
    std::memset(frame.bgra.data() + qsizetype(row) * width * 4, row % 256, size_t(width) * 4);
  return frame;
}

void testCropClientFrame() {
  const auto desktop = makeFrame(100, 80);

  // 常规裁剪：行数据按源步距对齐，像素行号保持一致
  const auto cropped = GameTest::cropClientFrame(desktop, 10, 20, 30, 25);
  CHECK(cropped.width == 30);
  CHECK(cropped.height == 25);
  CHECK(cropped.bgra.size() == qsizetype(30) * 25 * 4);
  for (int row = 0; row < 25; ++row)
    CHECK(quint8(cropped.bgra[qsizetype(row) * 30 * 4]) == quint8((20 + row) % 256));

  // 全帧裁剪等于原帧
  const auto full = GameTest::cropClientFrame(desktop, 0, 0, 100, 80);
  CHECK(full.bgra == desktop.bgra);

  // 非法输入一律返回空帧，不崩溃、不读越界内存
  CHECK(GameTest::cropClientFrame(desktop, -1, 0, 10, 10).bgra.isEmpty());
  CHECK(GameTest::cropClientFrame(desktop, 0, -1, 10, 10).bgra.isEmpty());
  CHECK(GameTest::cropClientFrame(desktop, 0, 0, 0, 10).bgra.isEmpty());
  CHECK(GameTest::cropClientFrame(desktop, 0, 0, 10, 0).bgra.isEmpty());
  CHECK(GameTest::cropClientFrame(desktop, 71, 0, 30, 10).bgra.isEmpty());
  CHECK(GameTest::cropClientFrame(desktop, 0, 71, 10, 10).bgra.isEmpty());
  CHECK(GameTest::cropClientFrame(desktop, 0, 0, 101, 10).bgra.isEmpty());
  // 源帧数据不完整时拒绝裁剪
  GameTest::Frame truncated = desktop;
  truncated.bgra.truncate(desktop.bgra.size() - 1);
  CHECK(GameTest::cropClientFrame(truncated, 0, 0, 100, 80).bgra.isEmpty());
}

void testAdbScreenSize() {
  int width = 0;
  int height = 0;
  CHECK(GameTest::parseAdbScreenSize("Physical size: 1080x1920\n", &width, &height));
  CHECK(width == 1080);
  CHECK(height == 1920);
  // Override size 优先于 Physical size
  CHECK(GameTest::parseAdbScreenSize("Physical size: 1080x1920\nOverride size: 720x1280\n", &width,
                                     &height));
  CHECK(width == 720);
  CHECK(height == 1280);
  CHECK(!GameTest::parseAdbScreenSize("garbage", &width, &height));
}

void testExitCodes() {
  // 终态映射与 README 退出码表一致
  CHECK(GameTest::statusFor(GameTest::ExitOk) == QStringLiteral("passed"));
  CHECK(GameTest::statusFor(GameTest::ExitAssertion) == QStringLiteral("failed"));
  CHECK(GameTest::statusFor(GameTest::ExitTimeout) == QStringLiteral("timeout"));
  CHECK(GameTest::statusFor(GameTest::ExitCancelled) == QStringLiteral("cancelled"));
  CHECK(GameTest::statusFor(GameTest::ExitPackage) == QStringLiteral("error"));

  // 聚合保留最高优先级失败：内部 > 包 > 环境 > 超时 > 脚本 > 断言 > 取消 > 通过
  CHECK(GameTest::aggregateCode(GameTest::ExitOk, GameTest::ExitOk) == GameTest::ExitOk);
  CHECK(GameTest::aggregateCode(GameTest::ExitOk, GameTest::ExitAssertion) ==
        GameTest::ExitAssertion);
  CHECK(GameTest::aggregateCode(GameTest::ExitAssertion, GameTest::ExitCancelled) ==
        GameTest::ExitAssertion);
  CHECK(GameTest::aggregateCode(GameTest::ExitScript, GameTest::ExitTimeout) ==
        GameTest::ExitTimeout);
  CHECK(GameTest::aggregateCode(GameTest::ExitPackage, GameTest::ExitEnvironment) ==
        GameTest::ExitPackage);
  CHECK(GameTest::aggregateCode(GameTest::ExitCancelled, GameTest::ExitInternal) ==
        GameTest::ExitInternal);
  CHECK(GameTest::aggregateCode(GameTest::ExitOk, 99) == GameTest::ExitInternal);
  CHECK(GameTest::aggregateCode(-1, GameTest::ExitOk) == GameTest::ExitInternal);
}

/// @brief JSONL 解码：跨 append 的半行拼接、多行顺序、非法/空行跳过与超限清空。
void testRunnerEventDecoder() {
  GameTest::RunnerEventDecoder decoder;
  QJsonObject event;

  // 半行跨两次 append 才能解析
  CHECK(decoder.append("{\"type\":\"start\"}\n{\"type\":", 4096));
  CHECK(decoder.next(&event));
  CHECK(event.value("type").toString() == QStringLiteral("start"));
  CHECK(!decoder.next(&event));
  CHECK(decoder.append("\"log\",\"text\":\"a\"}\n", 4096));
  CHECK(decoder.next(&event));
  CHECK(event.value("type").toString() == QStringLiteral("log"));
  CHECK(!decoder.next(&event));
  CHECK(decoder.pendingBytes() == 0);

  // 空行、非 JSON、非对象、空对象行一律跳过，不在输出中出现
  CHECK(decoder.append("\n   \nnot-json\n[1,2]\n{}\n{\"ok\":1}\n", 4096));
  CHECK(decoder.next(&event));
  CHECK(event.value("ok").toInt() == 1);
  CHECK(!decoder.next(&event));

  // 超限视为协议异常：缓冲清空并返回 false
  CHECK(!decoder.append(QByteArray(4097, 'x'), 4096));
  CHECK(decoder.pendingBytes() == 0);

  // clear 丢弃未消费的半行
  CHECK(decoder.append("{\"type\":\"log\"}", 4096));
  decoder.clear();
  CHECK(decoder.pendingBytes() == 0);
  CHECK(decoder.append("\n{\"type\":\"end\"}\n", 4096));
  CHECK(decoder.next(&event));
  CHECK(event.value("type").toString() == QStringLiteral("end"));
}

}  // namespace

int main() {
  const QJsonObject adb{{"type", "adb"}, {"adb", QJsonObject{{"serial", "same-device"}}}};
  const QString lockPath = GameTest::resourceLeasePath(adb);
  QLockFile first(lockPath), second(lockPath);
  first.setStaleLockTime(0);
  second.setStaleLockTime(0);
  CHECK(first.tryLock());
  CHECK(!second.tryLock());
  first.unlock();
  CHECK(second.tryLock());
  second.unlock();
  const QJsonObject aliasA{
      {"type", "adb"}, {"resourceId", "physical-1"}, {"adb", QJsonObject{{"serial", "alias-a"}}}};
  const QJsonObject aliasB{
      {"type", "adb"}, {"resourceId", "physical-1"}, {"adb", QJsonObject{{"serial", "alias-b"}}}};
  CHECK(GameTest::resourceLeasePath(aliasA) == GameTest::resourceLeasePath(aliasB));
  CHECK(GameTest::resourceLeasePath({{"type", "window"}, {"resourceId", "one"}}) ==
        GameTest::resourceLeasePath({{"type", "window"}, {"resourceId", "two"}}));
  testCropClientFrame();
  testAdbScreenSize();
  testExitCodes();
  testRunnerEventDecoder();
  if (failures != 0) {
    std::printf("game_framework_tests: %d failure(s)\n", failures);
    return 1;
  }
  std::printf("game_framework_tests: crop and exit-code checks passed\n");
  return 0;
}
