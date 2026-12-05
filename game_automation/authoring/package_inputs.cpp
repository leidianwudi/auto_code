/**
 * @file package_inputs.cpp
 * @brief 收集游戏用例的实际输入，冻结执行字节并保留原始来源。
 */
#include "package_inputs.h"

#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSet>

#include "game_automation/common/json_io.h"
#include "game_automation/common/path_safety.h"
#include "game_automation/runner/game_types.h"
#include "src/engine/script/ac_builtin_loader.h"
#include "src/engine/script/ac_lexer.h"
#include "src/util/common/path_resolver.h"

namespace GameTest {
namespace {
void check(const std::atomic_bool *cancelled) {
  if (cancelled && cancelled->load())
    throw Error(ExitCancelled, "cancelled", QStringLiteral("准备已取消"));
}
/// @brief 分块读取避免大模型一次占满内存，同时保留取消检查点。
QByteArray hashFile(const QString &path, const std::atomic_bool *cancelled) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly))
    throw PackageInputError("inputs.read", QStringLiteral("无法读取输入文件：") + path);
  QCryptographicHash hash(QCryptographicHash::Sha256);
  while (!file.atEnd()) {
    check(cancelled);
    const auto bytes = file.read(256 * 1024);
    if (bytes.isEmpty() && file.error() != QFileDevice::NoError)
      throw PackageInputError("inputs.read",
                              QStringLiteral("输入读取失败，请检查文件权限和磁盘状态"));
    hash.addData(bytes);
  }
  return hash.result();
}
QJsonObject object(const QString &path, qint64 limit = 4 * 1024 * 1024) {
  QJsonObject value;
  QString error;
  if (!readJsonObject(path, limit, &value, &error)) throw PackageInputError("inputs.json", error);
  return value;
}
void save(const QString &path, const QByteArray &bytes) {
  QSaveFile file(path);
  if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
    throw PackageInputError("inputs.publish",
                            QStringLiteral("无法发布输入清单，请检查临时目录空间"));
}
}  // namespace
bool PackageInputs::excluded(const QString &relative) {
  const auto parts = QDir::fromNativeSeparators(relative).split('/', Qt::SkipEmptyParts);
  for (const auto &part : parts)
    if (QStringList{".git", ".svn", ".hg", ".ac_cache", "cache", "drafts", "evidence", "results"}
            .contains(part.toLower()))
      return true;
  return !parts.isEmpty() && parts.last().compare(".env", Qt::CaseInsensitive) == 0;
}
QStringList PackageInputs::builtinLocations(const QStringList &scripts) {
  QStringList locations{"builtin.d.ac"};
  for (const auto &script : scripts)
    if (script.endsWith(".ac", Qt::CaseInsensitive) &&
        !script.endsWith("builtin.d.ac", Qt::CaseInsensitive)) {
      const QString directory = QFileInfo(script).path();
      if (directory != ".") locations << directory + "/builtin.d.ac";
    }
  locations.removeDuplicates();
  locations.sort();
  return locations;
}
PackageInputs PackageInputs::collect(const QString &directory, const QStringList &profiles,
                                     const QMap<QString, QJsonObject> &overrides,
                                     const QString &modelsRoot, const std::atomic_bool *cancelled,
                                     const Progress &progress,
                                     const QStringList &compiledDependencies) {
  QElapsedTimer clock;
  clock.start();
  // 初始化包身份和去重表；文件路径统一规范化后再参与复制和预算统计。
  PackageInputs plan;
  if (containsLinkedComponent(directory))
    throw PackageInputError("inputs.linked",
                            QStringLiteral("用例路径包含链接或目录联接，请使用真实目录"));
  plan.root = QFileInfo(directory).canonicalFilePath();
  if (plan.root.isEmpty())
    throw PackageInputError("inputs.missing", QStringLiteral("用例目录不存在，请重新选择"));
  QMap<QString, QString> sourceTargets;
  std::function<QString(const QString &, bool)> add;
  // 登记单个依赖：校验边界、去重、统计预算，再计算原始与冻结字节身份。
  add = [&](const QString &path, bool explicitInput) {
    check(cancelled);
    const QFileInfo info(path);
    if (containsLinkedComponent(path))
      throw PackageInputError("inputs.linked", QStringLiteral("输入包含链接或目录联接：") + path);
    const QString source = info.canonicalFilePath();
    if (source.isEmpty() || !info.isFile())
      throw PackageInputError("inputs.missing", QStringLiteral("输入文件不存在：") + path);
    if (sourceTargets.contains(source)) return sourceTargets.value(source);
    const bool inside = source.startsWith(plan.root + '/', Qt::CaseInsensitive);
    QString relative =
        inside ? QDir(plan.root).relativeFilePath(source)
               : ".dependencies/" +
                     QString::fromLatin1(
                         QCryptographicHash::hash(source.toUtf8(), QCryptographicHash::Sha256)
                             .toHex()) +
                     "." + info.suffix();
    if (!explicitInput &&
        (excluded(relative) || info.fileName().compare(".env", Qt::CaseInsensitive) == 0))
      throw PackageInputError(
          "inputs.explicit",
          QStringLiteral("该文件需要在 manifest.inputs 中明确声明：") + relative);
    if (plan.files.size() >= MaxFiles || (plan.bytes += info.size()) > MaxBytes)
      throw PackageInputError("inputs.budget",
                              QStringLiteral("输入超过 10000 文件或 512MiB，请检查依赖与显式输入"));
    sourceTargets[source] = relative;
    plan.files[relative] = source;
    plan.hashes[relative] = hashFile(source, cancelled);
    plan.frozenHashes[relative] = plan.hashes[relative];
    if (overrides.contains(source)) {
      plan.replacements[relative] =
          QJsonDocument(overrides[source]).toJson(QJsonDocument::Indented);
      plan.frozenHashes[relative] =
          QCryptographicHash::hash(plan.replacements[relative], QCryptographicHash::Sha256);
    }
    if (progress) progress(plan.files.size(), plan.bytes);
    return relative;
  };
  auto inside = [&](const QString &relative, bool explicitInput = false) {
    if (relative.isEmpty() || QDir::isAbsolutePath(relative) || relative.contains(':') ||
        QDir::fromNativeSeparators(relative).split('/').contains(".."))
      throw PackageInputError("inputs.path", QStringLiteral("输入路径超出用例目录：") + relative);
    const QString original = QDir(plan.root).filePath(relative);
    if (containsLinkedComponent(original))
      throw PackageInputError("inputs.linked",
                              QStringLiteral("输入包含链接或目录联接：") + relative);
    const QString path = QFileInfo(original).canonicalFilePath();
    if (!path.startsWith(plan.root + '/', Qt::CaseInsensitive))
      throw PackageInputError("inputs.path", QStringLiteral("输入路径超出用例目录"));
    try {
      return add(path, explicitInput);
    } catch (PackageInputError &failure) {
      failure.details["path"] = relative;
      throw;
    }
  };
  // 从用例入口出发展开流程和脚本，不遍历收录历史结果或无关目录。
  inside("manifest.json");
  inside("case.json");
  const auto manifest = object(QDir(plan.root).filePath("manifest.json"));
  const auto config = object(QDir(plan.root).filePath("case.json"));
  QSet<QString> flows;
  std::function<void(const QString &)> flow;
  flow = [&](const QString &relative) {
    const QString target = inside(relative);
    if (flows.contains(target)) return;
    flows.insert(target);
    const QString path = plan.files[target];
    const auto document = overrides.contains(path) ? overrides[path] : object(path);
    std::function<void(const QJsonArray &)> walk = [&](const QJsonArray &steps) {
      for (const auto &value : steps) {
        const auto step = value.toObject();
        if (!step.value("enabled").toBool(true)) continue;
        // 录制图是编译器校验的输入，升级成目标动作后保留的元数据同样需要冻结。
        if (step["recording"].isObject()) {
          try {
            inside(step["recording"].toObject()["image"].toString());
          } catch (PackageInputError &failure) {
            failure.details["stepId"] = step["id"];
            failure.details["flow"] = relative;
            throw;
          }
        }
        const auto file = step["args"].toObject()["file"].toString();
        if (step["type"] == "subflow")
          flow(file);
        else if (step["type"] == "script")
          inside(file);
        walk(step["children"].toArray());
        walk(step["elseSteps"].toArray());
      }
    };
    walk(document["steps"].toArray());
  };
  const auto authoring = manifest["authoring"].toObject();
  if (authoring["mode"] == "visual") flow(authoring["flow"].toString());
  for (const auto &phase : {"entry", "setup", "teardown", "recovery"})
    if (manifest.contains(phase) && !(QString(phase) == "entry" && authoring["mode"] == "visual"))
      inside(manifest[phase].toString());
  for (const auto &value : manifest["inputs"].toArray()) inside(value.toString(), true);
  for (const auto &relative : compiledDependencies) inside(relative);
  // 目标方案资产取并集；默认方案仍需满足 runner 首次加载包时的路径检查。
  QStringList selected = profiles;
  selected << config["profile"].toString();
  selected.removeDuplicates();
  for (const auto &name : selected) {
    const auto profile = config["profiles"].toObject()[name].toObject();
    if (!name.isEmpty() && profile.isEmpty())
      throw PackageInputError("inputs.profile", QStringLiteral("分辨率方案不存在：") + name);
    const auto templates = profile.contains("templates") ? profile["templates"].toObject()
                                                         : config["templates"].toObject();
    for (const auto &value : templates) inside(value.toObject()["path"].toString());
  }
  if (config["source"].toObject()["type"] == "image")
    inside(config["source"].toObject()["path"].toString());
  const QString builtin = AcBuiltinLoader::findBuiltinFile(QDir(plan.root).filePath(
      authoring["mode"] == "visual" ? authoring["flow"].toString() : manifest["entry"].toString()));
  if (!builtin.isEmpty()) {
    // 执行器按固定名字发现声明；不能只把已确认版本藏在依赖目录中。
    const QString previous = add(builtin, true);
    if (previous != "builtin.d.ac") {
      if (plan.files.contains("builtin.d.ac"))
        throw PackageInputError("inputs.builtin_collision", QStringLiteral("内置声明冻结路径冲突"));
      plan.files["builtin.d.ac"] = plan.files.take(previous);
      plan.hashes["builtin.d.ac"] = plan.hashes.take(previous);
      plan.frozenHashes["builtin.d.ac"] = plan.frozenHashes.take(previous);
      if (plan.replacements.contains(previous))
        plan.replacements["builtin.d.ac"] = plan.replacements.take(previous);
      sourceTargets[QFileInfo(builtin).canonicalFilePath()] = "builtin.d.ac";
    }
  }
  if (plan.files.contains("builtin.d.ac")) {
    const QString origin = plan.files["builtin.d.ac"];
    const qint64 size = QFileInfo(origin).size();
    for (const auto &relative : builtinLocations(plan.files.keys())) {
      if (relative == "builtin.d.ac") continue;
      const QString existing = QDir(plan.root).filePath(relative);
      if (QFileInfo::exists(existing) &&
          hashFile(existing, cancelled) != plan.hashes["builtin.d.ac"])
        throw PackageInputError("inputs.builtin_collision",
                                QStringLiteral("脚本目录使用了不同版本的内置声明：") + relative);
      if (plan.files.contains(relative)) continue;
      if (plan.files.size() >= MaxFiles || (plan.bytes += size) > MaxBytes)
        throw PackageInputError("inputs.budget", QStringLiteral("内置声明副本超过输入预算"));
      plan.files[relative] = origin;
      plan.hashes[relative] = plan.hashes["builtin.d.ac"];
      plan.frozenHashes[relative] = plan.frozenHashes["builtin.d.ac"];
    }
  }
  // 词法分析沿用引擎；包外 import 归入依赖目录，复制时改写相对位置。
  QSet<QString> visited;
  std::function<void(const QString &, int)> imports;
  imports = [&](const QString &relative, int depth) {
    if (depth > 64)
      throw PackageInputError("inputs.depth", QStringLiteral("脚本导入超过 64 层，请检查循环依赖"));
    if (visited.contains(relative)) return;
    visited.insert(relative);
    const QString source = plan.files[relative];
    QFile file(source);
    if (!file.open(QIODevice::ReadOnly))
      throw PackageInputError("inputs.read", QStringLiteral("无法读取脚本，请检查文件权限"));
    const QByteArray bytes = plan.replacements.value(relative, file.readAll());
    QString text = QString::fromUtf8(bytes), error;
    const auto tokens = AcLexer::tokenize(text, error);
    struct Replace {
      int begin, end;
      QString value;
    };
    QVector<Replace> changes;
    for (int i = 1; i < tokens.size(); ++i) {
      if (tokens[i - 1].type != TokenType::kFrom || tokens[i].type != TokenType::kString) continue;
      const auto &token = tokens[i];
      const QString original = PathResolver::resolveImportPath(token.text, source);
      if (containsLinkedComponent(original))
        throw PackageInputError("inputs.linked",
                                QStringLiteral("脚本导入路径包含链接：") + token.text);
      const QString dependency = QFileInfo(original).canonicalFilePath();
      if (dependency.isEmpty())
        throw PackageInputError("inputs.import", QStringLiteral("导入脚本不存在：") + token.text);
      const QString target = add(dependency, false);
      imports(target, depth + 1);
      int end = token.loc.offset + 1;
      while (end < text.size()) {
        if (text[end] == '\\')
          end += 2;
        else if (text[end++] == '"')
          break;
      }
      const QString rewritten = QDir(QFileInfo(relative).path()).relativeFilePath(target);
      changes.append(
          {token.loc.offset, end,
           QString::fromUtf8(QJsonDocument(QJsonArray{rewritten}).toJson(QJsonDocument::Compact))
               .mid(1)
               .chopped(1)});
    }
    for (auto it = changes.crbegin(); it != changes.crend(); ++it)
      text.replace(it->begin, it->end - it->begin, it->value);
    if (!changes.isEmpty()) {
      plan.replacements[relative] = text.toUtf8();
      plan.frozenHashes[relative] =
          QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha256);
    }
  };
  const auto initial = plan.files.keys();
  for (const auto &relative : initial)
    if (relative.endsWith(".ac", Qt::CaseInsensitive)) imports(relative, 0);
  // import 闭包还可能引入新的脚本目录，同一策略覆盖后发现的目录。
  if (plan.files.contains("builtin.d.ac")) {
    for (const auto &relative : builtinLocations(plan.files.keys())) {
      if (plan.files.contains(relative)) continue;
      const auto size = QFileInfo(plan.files["builtin.d.ac"]).size();
      if (plan.files.size() >= MaxFiles || (plan.bytes += size) > MaxBytes)
        throw PackageInputError("inputs.budget", QStringLiteral("内置声明副本超过输入预算"));
      plan.files[relative] = plan.files["builtin.d.ac"];
      plan.hashes[relative] = plan.hashes["builtin.d.ac"];
      plan.frozenHashes[relative] = plan.hashes["builtin.d.ac"];
      imports(relative, 0);
    }
  }
  // 外部模型保持在授权模型根目录，记录摘要以供复制完成和执行前复核。
  const QString canonicalModels =
      QFileInfo(modelsRoot.isEmpty() ? qEnvironmentVariable("GAME_TEST_MODELS_ROOT") : modelsRoot)
          .canonicalFilePath();
  for (const auto &value : manifest["models"].toObject()) {
    const QString id = value.toObject()["id"].toString();
    const QString modelPath = QDir(canonicalModels).filePath(id);
    if (containsLinkedComponent(modelPath))
      throw PackageInputError("inputs.linked", QStringLiteral("模型路径包含链接或目录联接"));
    const QString directory = QFileInfo(modelPath).canonicalFilePath();
    if (canonicalModels.isEmpty() ||
        !directory.startsWith(canonicalModels + '/', Qt::CaseInsensitive))
      throw PackageInputError("inputs.model", QStringLiteral("模型不存在或超出授权目录：") + id);
    const auto meta = object(QDir(directory).filePath("meta.json"));
    for (const auto &name : {QString("meta.json"), meta["file"].toString("model.onnx")}) {
      const QFileInfo info(QDir(directory).filePath(name));
      const QString path = info.canonicalFilePath();
      if (containsLinkedComponent(info.absoluteFilePath()) ||
          !path.startsWith(directory + '/', Qt::CaseInsensitive))
        throw PackageInputError("inputs.model", QStringLiteral("模型文件超出授权目录"));
      plan.external[id + "/" + name] = path;
      plan.externalHashes[id + "/" + name] = hashFile(path, cancelled);
    }
  }
  plan.collectMs = clock.elapsed();
  return plan;
}
QJsonObject PackageInputs::description() const {
  QJsonArray inventory, models;
  for (auto it = files.begin(); it != files.end(); ++it)
    inventory.append(
        QJsonObject{{"path", it.key()},
                    {"source", it.value()},
                    {"sourceSha256", QString::fromLatin1(hashes.value(it.key()).toHex())},
                    {"sha256", QString::fromLatin1(frozenHashes.value(it.key()).toHex())}});
  for (auto it = external.begin(); it != external.end(); ++it)
    models.append(
        QJsonObject{{"path", it.value()},
                    {"sha256", QString::fromLatin1(externalHashes.value(it.key()).toHex())}});
  return {{"sourceRoot", root}, {"files", inventory}, {"external", models}};
}
void PackageInputs::copyTo(const QString &destination, const std::atomic_bool *cancelled,
                           const Progress &progress) const {
  QElapsedTimer clock;
  clock.start();
  // 每个文件独立原子提交；旧任务取消时只释放自身持有的临时目录。
  qint64 copied = 0;
  int count = 0;
  for (auto it = files.begin(); it != files.end(); ++it) {
    check(cancelled);
    const QString target = QDir(destination).filePath(it.key());
    if (!QDir().mkpath(QFileInfo(target).absolutePath()))
      throw PackageInputError("inputs.write",
                              QStringLiteral("无法创建运行包目录，请检查权限和磁盘空间"));
    QSaveFile output(target);
    if (!output.open(QIODevice::WriteOnly))
      throw PackageInputError("inputs.write",
                              QStringLiteral("无法复制输入文件，请检查权限和磁盘空间"));
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (replacements.contains(it.key())) {
      const auto bytes = replacements[it.key()];
      if (output.write(bytes) != bytes.size())
        throw PackageInputError("inputs.write", QStringLiteral("输入写入失败，请检查磁盘空间"));
      hash.addData(bytes);
      copied += bytes.size();
    } else {
      QFile input(it.value());
      if (!input.open(QIODevice::ReadOnly))
        throw PackageInputError("inputs.read", QStringLiteral("输入读取失败，请检查文件权限"));
      while (!input.atEnd()) {
        check(cancelled);
        const auto bytes = input.read(256 * 1024);
        if (bytes.isEmpty() && input.error() != QFileDevice::NoError)
          throw PackageInputError("inputs.read", QStringLiteral("输入读取失败，请检查文件权限"));
        if (output.write(bytes) != bytes.size())
          throw PackageInputError("inputs.write", QStringLiteral("输入写入失败，请检查磁盘空间"));
        hash.addData(bytes);
        copied += bytes.size();
        if (progress) progress(count, copied);
      }
    }
    if (hash.result() != frozenHashes.value(it.key()) || !output.commit())
      throw PackageInputError("inputs.changed",
                              QStringLiteral("冻结期间输入内容变化，请重新准备：") + it.key());
    if (progress) progress(++count, copied);
  }
  // 包文件全部提交后再核对外部模型，最后发布完整清单，避免半成品可执行。
  for (auto it = external.begin(); it != external.end(); ++it)
    if (hashFile(it.value(), cancelled) != externalHashes.value(it.key()))
      throw PackageInputError("inputs.model_changed",
                              QStringLiteral("冻结期间模型内容变化，请重新准备"));
  auto metadata = description();
  metadata["timing"] = QJsonObject{{"collectMs", collectMs},
                                   {"copyMs", clock.elapsed()},
                                   {"bytes", bytes},
                                   {"files", files.size()}};
  auto timing = metadata["timing"].toObject();
  for (auto it = preparationStats.begin(); it != preparationStats.end(); ++it)
    timing[it.key()] = it.value();
  metadata["timing"] = timing;
  save(QDir(destination).filePath(".game-inputs.json"), QJsonDocument(metadata).toJson());
}
void PackageInputs::verify(const QString &directory, const std::atomic_bool *cancelled) {
  const auto metadata = object(QDir(directory).filePath(".game-inputs.json"), 16 * 1024 * 1024);
  for (const auto &value : metadata["files"].toArray()) {
    const auto entry = value.toObject();
    const QString relative = entry["path"].toString();
    if (QDir::isAbsolutePath(relative) || relative.split('/').contains(".."))
      throw PackageInputError("inputs.path",
                              QStringLiteral("冻结清单含非法路径，请重新生成运行包"));
    if (QString::fromLatin1(hashFile(QDir(directory).filePath(relative), cancelled).toHex()) !=
        entry["sha256"])
      throw PackageInputError("inputs.changed",
                              QStringLiteral("冻结输入已被修改，请重新准备：") + relative);
  }
  for (const auto &value : metadata["external"].toArray()) {
    const auto entry = value.toObject();
    if (QString::fromLatin1(hashFile(entry["path"].toString(), cancelled).toHex()) !=
        entry["sha256"])
      throw PackageInputError("inputs.model_changed",
                              QStringLiteral("模型内容已变化，请恢复原模型或重新准备"));
  }
}
}  // namespace GameTest
