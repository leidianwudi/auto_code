#include <QByteArray>
#include <QElapsedTimer>
#include <QJsonObject>
#include <QLockFile>
#include <QStandardPaths>
#include <QThread>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <thread>

#include "game_automation/capability/screen/adb_capture.h"
#include "game_automation/capability/screen/dxgi_capture.h"
#include "game_automation/capability/util/command_runner.h"
#include "game_automation/capability/wait_predicate.h"
#include "game_automation/common/runner_events.h"
#include "game_automation/runner/game_types.h"
#include "game_automation/runner/run_support.h"
#include "game_automation/runner/task_identity.h"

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

/// @brief 构造一次 v2 尝试结果，供任务聚合和选择测试使用。
QJsonObject attemptResult(const QString &taskId, int attempt, const QString &status, int code,
                          bool executed = true) {
  return QJsonObject{{"resultSchemaVersion", GameTest::kResultVersion},
                     {"taskId", taskId},
                     {"caseId", "demo.case"},
                     {"logicalCaseId", "demo.case"},
                     {"gameId", "demo"},
                     {"targetId", ""},
                     {"profile", "native"},
                     {"round", 1},
                     {"attemptId", GameTest::attemptIdentity(taskId, attempt)},
                     {"attempt", attempt},
                     {"status", status},
                     {"exitCode", code},
                     {"failure", code == 0 ? QJsonValue(QJsonValue::Null)
                                           : QJsonValue(QJsonObject{{"kind", "assert"}})},
                     {"executed", executed},
                     {"snapshotId", "snapshot-1"},
                     {"resultDirectory", "attempt-" + QString::number(attempt)}};
}

/// @brief 身份拼接必须可区分目标/profile/轮次，并转义分隔符。
void testTaskIdentity() {
  CHECK(GameTest::taskIdentity("demo.case", "lane-1", "p", 1) !=
        GameTest::taskIdentity("demo.case", "lane-2", "p", 1));
  CHECK(GameTest::taskIdentity("demo.case", "", "p", 1) !=
        GameTest::taskIdentity("demo.case", "", "q", 1));
  CHECK(GameTest::taskIdentity("demo.case", "", "p", 1) !=
        GameTest::taskIdentity("demo.case", "", "p", 2));
  CHECK(GameTest::taskIdentity("a|b", "", "p%", 1).contains("%7C"));
  CHECK(GameTest::taskIdentity("a|b", "", "p%", 1).contains("%25"));
  CHECK(GameTest::attemptIdentity("task", 3) == QStringLiteral("task|a3"));
  CHECK(GameTest::attemptDirectoryName(2, 3) == QStringLiteral("r2-a3"));
  CHECK(GameTest::invalidCaseId("case.gcase").startsWith("invalid."));
  CHECK(GameTest::packageSelectionKey("missing-root", "missing-case").isEmpty());
}

/// @brief 先失败后通过：strict 选择、final 不选择，首次失败保留且不重复计数。
void testTaskAggregationAndRerunSelection() {
  const QString taskId = GameTest::taskIdentity("demo.case", "", "native", 1);
  QJsonArray attempts{attemptResult(taskId, 1, "failed", 1), attemptResult(taskId, 2, "passed", 0)};
  const auto tasks = GameTest::buildTaskResults(attempts);
  CHECK(tasks.size() == 1);
  const auto task = tasks.first().toObject();
  CHECK(task["attemptCount"].toInt() == 2);
  CHECK(task["firstFailure"].toObject()["exitCode"].toInt() == 1);
  CHECK(task["finalStatus"].toString() == "passed");
  CHECK(task["strictStatus"].toString() == "failed");
  CHECK(task["flaky"].toBool());
  CHECK(task["executed"].toBool());
  CHECK(task["snapshotId"].toString() == "snapshot-1");

  const QJsonObject baseline{{"resultSchemaVersion", GameTest::kResultVersion},
                             {"runId", "baseline"},
                             {"tasks", tasks},
                             {"attempts", attempts}};
  const auto strict = GameTest::buildRerunSelection(baseline, GameTest::RerunPolicy::Strict, {});
  CHECK(strict.failedTasks.size() == 1);
  const auto finalOnly = GameTest::buildRerunSelection(baseline, GameTest::RerunPolicy::Final, {});
  CHECK(finalOnly.failedTasks.isEmpty());
  CHECK(GameTest::selectedTasksForCase(strict, "demo.case", "", "native").size() == 1);
  CHECK(GameTest::selectedTasksForCase(strict, "demo.case", "", "other").isEmpty());
  CHECK(GameTest::selectedTasksForPackageKey(strict, "case.gcase").isEmpty());

  // 声明跳过不是失败，不能进入默认重跑。
  const QString skippedId = GameTest::taskIdentity("demo.skipped", "", "", 1);
  const auto skippedTasks =
      GameTest::buildTaskResults(QJsonArray{attemptResult(skippedId, 1, "skipped", 0, false)});
  const QJsonObject skippedBaseline{
      {"resultSchemaVersion", GameTest::kResultVersion},
      {"runId", "baseline"},
      {"tasks", skippedTasks},
      {"attempts", QJsonArray{attemptResult(skippedId, 1, "skipped", 0, false)}}};
  CHECK(GameTest::buildRerunSelection(skippedBaseline, GameTest::RerunPolicy::Strict, {})
            .failedTasks.isEmpty());
}

/// @brief 旧 summary 直接拒绝，不提供 v1 兼容读取。
void testSummaryVersionValidation() {
  bool rejected = false;
  try {
    GameTest::validateSummaryV2(
        QJsonObject{{"resultSchemaVersion", 1}, {"attempts", QJsonArray()}});
  } catch (const GameTest::Error &error) {
    rejected = error.code == GameTest::ExitPackage;
  }
  CHECK(rejected);
  bool accepted = true;
  try {
    GameTest::validateSummaryV2(QJsonObject{{"resultSchemaVersion", GameTest::kResultVersion},
                                            {"tasks", QJsonArray()},
                                            {"attempts", QJsonArray()}});
  } catch (const GameTest::Error &) {
    accepted = false;
  }
  CHECK(accepted);
}

/// @brief 外部命令预算：超限即时停止、stderr 有界、取消与超时受绝对预算约束。
void testCommandBudgets() {
  const QString powershell = QStandardPaths::findExecutable("powershell");
  const QString ping = QStandardPaths::findExecutable("ping");
  if (powershell.isEmpty() || ping.isEmpty()) return;
  bool outputLimited = false;
  try {
    GameTest::runCommand(powershell,
                         {"-NoProfile", "-Command", "[Console]::Out.Write('x' * 2097152)"}, 15000,
                         "budget", 1024, 1024);
  } catch (const GameTest::Error &error) {
    outputLimited = error.kind == "command_output";
    if (!outputLimited)
      std::printf("budget: kind=%s message=%s\n", qPrintable(error.kind),
                  qPrintable(error.message));
  }
  CHECK(outputLimited);

  bool diagnosticsBounded = false;
  try {
    GameTest::runCommand(
        powershell, {"-NoProfile", "-Command", "[Console]::Error.Write('x' * 2097152); exit 1"},
        15000, "diag", 64LL * 1024 * 1024, 1024);
  } catch (const GameTest::Error &error) {
    diagnosticsBounded = error.kind == "command_failed" && error.message.size() < 600 &&
                         error.message.contains("[stderr truncated]");
    if (!diagnosticsBounded)
      std::printf("diagnostics: kind=%s size=%lld message=%s\n", qPrintable(error.kind),
                  static_cast<long long>(error.message.size()), qPrintable(error.message));
  }
  CHECK(diagnosticsBounded);

  bool redacted = false;
  try {
    GameTest::runCommand(
        powershell,
        {"-NoProfile", "-Command", "[Console]::Error.Write('secret'); exit 1", "-gp", "secret"},
        5000, "redact");
  } catch (const GameTest::Error &error) {
    redacted = error.message.contains("[redacted]") && !error.message.contains("secret");
  }
  CHECK(redacted);

  std::atomic_bool cancel{false};
  std::thread trigger([&] {
    QThread::msleep(100);
    cancel = true;
  });
  GameTest::setCommandCancellation(&cancel);
  QElapsedTimer clock;
  clock.start();
  bool cancelled = false;
  try {
    GameTest::runCommand(ping, {"-n", "10", "127.0.0.1"}, 5000, "cancel");
  } catch (const GameTest::Error &error) {
    cancelled = error.kind == "command_cancelled" && clock.elapsed() < 2000;
  }
  GameTest::setCommandCancellation(nullptr);
  trigger.join();
  CHECK(cancelled);

  clock.restart();
  bool timedOut = false;
  try {
    GameTest::runCommand(ping, {"-n", "10", "127.0.0.1"}, 150, "timeout");
  } catch (const GameTest::Error &error) {
    timedOut = error.kind == "command_timeout";
  }
  CHECK(timedOut);
  CHECK(clock.elapsed() < 2500);
}

/// @brief 等待谓词：absent 必须完全消失，数量谓词只接受显式 minCount。
void testWaitPredicates() {
  GameTest::WaitCondition condition;
  QString error;
  CHECK(GameTest::parseWaitCondition("", false, false, 1, &condition, &error));
  CHECK(condition.predicate == GameTest::WaitPredicate::Present);
  CHECK(GameTest::waitConditionMatches(condition, 1));
  CHECK(!GameTest::waitConditionMatches(condition, 0));
  CHECK(GameTest::parseWaitCondition("absent", false, false, 1, &condition, &error));
  CHECK(GameTest::waitConditionMatches(condition, 0));
  CHECK(!GameTest::waitConditionMatches(condition, 1));
  // R4：absent + minCount>1 不再被解释为“数量不足”。
  CHECK(!GameTest::parseWaitCondition("absent", false, true, 2, &condition, &error));
  CHECK(GameTest::parseWaitCondition("countAtLeast", true, true, 2, &condition, &error));
  CHECK(!GameTest::waitConditionMatches(condition, 1));
  CHECK(GameTest::waitConditionMatches(condition, 2));
  CHECK(GameTest::parseWaitCondition("countBelow", true, true, 2, &condition, &error));
  CHECK(GameTest::waitConditionMatches(condition, 1));
  CHECK(!GameTest::waitConditionMatches(condition, 2));
  CHECK(!GameTest::parseWaitCondition("countAtLeast", false, true, 2, &condition, &error));
  CHECK(!GameTest::parseWaitCondition("countBelow", true, false, 1, &condition, &error));
  CHECK(!GameTest::parseWaitCondition("present", true, true, 2, &condition, &error));
}

}  // namespace

int main() {
  {
    const QJsonObject first{{"type", "adb"},
                            {"adb", QJsonObject{{"serial", "lease-regression-device"}}},
                            {"resourceId", "alias-a"}};
    auto same = first;
    same["resourceId"] = "alias-b";
    CHECK(GameTest::resourceLeasePath(first) == GameTest::resourceLeasePath(same));
    GameTest::ResourceLease owner(first);
    CHECK(owner.tryLock());
    GameTest::ResourceLease conflict(same);
    CHECK(!conflict.tryLock());
    auto other = first;
    other["adb"] = QJsonObject{{"serial", "lease-regression-other"}};
    GameTest::ResourceLease physicalConflict(other);
    CHECK(!physicalConflict.tryLock());
    other["resourceId"] = "alias-b";
    GameTest::ResourceLease rollbackCheck(other);
    CHECK(rollbackCheck.tryLock());
  }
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
  CHECK(GameTest::resourceLeasePath(aliasA) != GameTest::resourceLeasePath(aliasB));
  bool commonPhysicalLock = false;
  for (const auto &path : GameTest::resourceLeasePaths(aliasA))
    commonPhysicalLock |= GameTest::resourceLeasePaths(aliasB).contains(path);
  CHECK(commonPhysicalLock);
  {
    GameTest::ResourceLease owner(aliasA), conflict(aliasB);
    CHECK(owner.tryLock());
    CHECK(!conflict.tryLock());
  }
  CHECK(GameTest::resourceLeasePath({{"type", "window"}, {"resourceId", "one"}}) ==
        GameTest::resourceLeasePath({{"type", "window"}, {"resourceId", "two"}}));
  testCropClientFrame();
  testAdbScreenSize();
  testExitCodes();
  testRunnerEventDecoder();
  testTaskIdentity();
  testTaskAggregationAndRerunSelection();
  testSummaryVersionValidation();
  testCommandBudgets();
  testWaitPredicates();
  if (failures != 0) {
    std::printf("game_framework_tests: %d failure(s)\n", failures);
    return 1;
  }
  std::printf("game_framework_tests: crop and exit-code checks passed\n");
  return 0;
}
