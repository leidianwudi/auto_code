#include <fcntl.h>
#include <io.h>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QThread>
#include <cstdio>

#include "game_automation/capability/screen/image_codec.h"

/// @brief 模拟外部 ADB/VBox 命令协议，仅供回归；不连接设备或注入真实输入。
int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  _setmode(_fileno(stdout), _O_BINARY);
  const auto args = app.arguments().mid(1);
  const QString logRoot = qEnvironmentVariable("GAME_BACKEND_FIXTURE_LOG");
  if (!logRoot.isEmpty()) {
    QDir().mkpath(logRoot);
    QFile log(QDir(logRoot).filePath("commands.jsonl"));
    if (log.open(QIODevice::Append))
      log.write(QJsonDocument(QJsonArray::fromStringList(args)).toJson(QJsonDocument::Compact) +
                '\n');
  }
  const QString captureFailureFlag = qEnvironmentVariable("GAME_BACKEND_FIXTURE_FAIL_AFTER_INPUT");
  if (!captureFailureFlag.isEmpty() && args.contains("input")) {
    QFile flag(captureFailureFlag);
    if (flag.open(QIODevice::WriteOnly)) flag.write("applied");
  }
  QByteArray output;
  if (args.contains("list2"))
    output = QStringLiteral("0,测试,游戏,0,0,1,123,456\n1,同名实例,0,0,0,-1,-1\n").toUtf8();
  else if (args.contains("devices"))
    output =
        "List of devices attached\ntest-device device product:fixture\noffline-device offline\n";
  else if (args.contains("get-serialno"))
    output = "test-device\n";
  else if (args.contains("packages"))
    output = "package:com.example.game\n";
  else if (args.contains("get-state"))
    output = "device\n";
  else if (args.contains("size"))
    output = "Physical size: 64x48\n";
  else if (args.contains("showvminfo"))
    output = "VMState=\"running\"\n";
  else if (args.contains("screencap") || args.contains("screenshotpng")) {
    if (!captureFailureFlag.isEmpty() && QFileInfo::exists(captureFailureFlag)) return 2;
    if (args.contains("blocked")) QThread::sleep(60);
    GameTest::Frame frame;
    frame.width = 64;
    frame.height = 48;
    frame.bgra = QByteArray(64 * 48 * 4, '\x60');
    QTemporaryDir temporary;
    const QString path =
        args.contains("screenshotpng") ? args.last() : temporary.filePath("frame.png");
    GameTest::encodeImagePng(frame, path);
    if (args.contains("screencap")) {
      QFile file(path);
      if (!file.open(QIODevice::ReadOnly)) return 2;
      output = file.readAll();
    }
  }
  if (!output.isEmpty()) std::fwrite(output.constData(), 1, output.size(), stdout);
  return 0;
}
