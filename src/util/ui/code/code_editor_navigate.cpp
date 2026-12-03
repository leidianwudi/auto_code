/**
 * @file code_editor_navigate.cpp
 * @brief 代码编辑器导航功能实现（从 code_editor.cpp 拆分）
 *
 * 包含以下功能：
 * - 标识符提取（identifierAtCursor）
 * - 符号定义查找（findSymbolDefinition / findPropertyDefinition）
 * - 转到定义（goToDefinition / goToTypeDefinition）
 * - 函数签名提示（showSignatureHelp）
 * - 引用查找与高亮（findSymbolReferences / highlightSymbolReferences）
 * - 悬停提示（showSymbolHover）
 * - 括号导航（jumpToMatchingBracket / selectBetweenBrackets）
 */

#include <QFile>
#include <QFileInfo>
#include <QTextStream>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QRegularExpression>
#include <QToolTip>

#include "code_editor.h"
#include "comment_scan.h"
#include "src/engine/ac_language.h"
#include "src/engine/semantic/workspace_index.h"
#include "src/engine/script/ac_symbol_table.h"
#include "src/util/common/code_constants.h"
#include "src/util/common/path_resolver.h"
#include "src/util/ui/component/aui_style.h"

// ──────────────────────────────────────────────────────────────
//  标识符提取与符号查找
// ──────────────────────────────────────────────────────────────

/// 在任意源码文本中查找名为 name 的符号定义行号（1-based），找不到返回 0。
/// 支持 function/class/interface/enum/let/const/var 定义，可带 export/static 前缀
/// （如 "export function add("、"public static function foo(" 之外的顶层定义）。
static int findDefinitionLineInSource(const QString &source, const QString &name) {
  if (source.isEmpty() || name.isEmpty()) return 0;
  const QStringList lines = source.split(QLatin1Char('\n'));
  const QString nm = QRegularExpression::escape(name);
  QRegularExpression defRe(
      QStringLiteral("^\\s*(?:export\\s+|static\\s+|async\\s+)*(function|class|interface|enum|let|const|var)\\s+") +
      nm + QStringLiteral("\\b"));
  for (int i = 0; i < lines.size(); ++i) {
    if (defRe.match(lines[i]).hasMatch()) return i + 1;
  }
  return 0;
}

QString CodeEditor::identifierAtCursor(int pos, int *startPos, int *endPos) const {
  const QString &text = cachedText();
  if (pos < 0 || pos >= text.size()) {
    if (startPos) *startPos = pos;
    if (endPos) *endPos = pos;
    return QString();
  }

  // 向前扫描标识符字符（支持 :: 静态访问）
  int start = pos;
  while (start > 0) {
    QChar ch = text[start - 1];
    if (!ch.isLetterOrNumber() && ch != QLatin1Char('_') && ch != QLatin1Char('$') &&
        !text.mid(start - 1, 2).startsWith(QStringLiteral("::"))) {
      break;
    }
    --start;
  }

  // 向后扫描标识符字符（支持 :: 静态访问）
  int end = pos;
  while (end < text.size()) {
    QChar ch = text[end];
    if (!ch.isLetterOrNumber() && ch != QLatin1Char('_') && ch != QLatin1Char('$') &&
        !text.mid(end, 2).startsWith(QStringLiteral("::"))) {
      break;
    }
    ++end;
  }

  if (start == end) {
    if (startPos) *startPos = pos;
    if (endPos) *endPos = pos;
    return QString();
  }

  if (startPos) *startPos = start;
  if (endPos) *endPos = end;
  return text.mid(start, end - start);
}

const AcSymbolEntry *CodeEditor::findSymbolDefinition(const QString &name) const {
  if (name.isEmpty()) return nullptr;

  // 使用 SymbolNavigator 进行查找
  return m_symbolNavigator.findDefinition(name);
}

const AcSymbolEntry *CodeEditor::findPropertyDefinition(const QString &propName) const {
  if (propName.isEmpty()) return nullptr;

  // 从光标位置向前扫描，收集完整属性链：a.b.c → [a, b, c]
  const QString &text = cachedText();
  int cursorPos = textCursor().position();

  // 向前找到当前标识符的起始位置
  int idEnd = cursorPos;
  int idStart = cursorPos;
  while (idEnd < text.size() &&
         (text[idEnd].isLetterOrNumber() || text[idEnd] == QLatin1Char('_') ||
          text[idEnd] == QLatin1Char('$'))) {
    ++idEnd;
  }
  while (idStart > 0 &&
         (text[idStart - 1].isLetterOrNumber() || text[idStart - 1] == QLatin1Char('_') ||
          text[idStart - 1] == QLatin1Char('$'))) {
    --idStart;
  }

  // 检查标识符前面是否是 '.'（属性访问）
  int dotPos = idStart - 1;
  if (dotPos < 0 || text[dotPos] != QLatin1Char('.')) return nullptr;

  // 向前收集完整属性链：a.b.c
  QStringList chain;  // 逆序收集后 prepend
  chain.prepend(propName);

  int scanPos = dotPos;
  while (scanPos > 0 && text[scanPos] == QLatin1Char('.')) {
    int objEnd = scanPos;
    int objStart = scanPos;
    while (objStart > 0 &&
           (text[objStart - 1].isLetterOrNumber() || text[objStart - 1] == QLatin1Char('_') ||
            text[objStart - 1] == QLatin1Char('$'))) {
      --objStart;
    }
    if (objStart == objEnd) break;
    chain.prepend(text.mid(objStart, objEnd - objStart));

    scanPos = objStart - 1;
    while (scanPos > 0 && text[scanPos].isSpace()) --scanPos;
    if (scanPos < 0 || text[scanPos] != QLatin1Char('.')) break;
  }

  if (chain.size() < 2) return nullptr;

  // 从链首开始逐级解析类型
  QString currentType;
  const AcSymbolEntry *result = nullptr;

  const AcSymbolEntry *objEntry = m_symbolNavigator.findDefinition(chain[0]);
  if (objEntry) {
    currentType = objEntry->returnType;
    if (currentType.isEmpty() || currentType == QString::fromLatin1(AcTypeName::kAny)) {
      currentType = chain[0];
      if (!currentType.isEmpty()) currentType[0] = currentType[0].toUpper();
    }
  }

  // 逐级解析属性链：a → TypeA → TypeA.b → TypeB → TypeB.c
  for (int i = 1; i < chain.size() && !currentType.isEmpty(); ++i) {
    QString qualifiedKey = currentType + QStringLiteral(".") + chain[i];
    result = m_symbolNavigator.findDefinition(qualifiedKey);
    if (!result) {
      // 尝试用变量名作为前缀（对象字面量属性）
      QString varKey = chain[0] + QStringLiteral(".") + chain[i];
      result = m_symbolNavigator.findDefinition(varKey);
      if (!result) break;
    }
    if (i < chain.size() - 1) {
      currentType = result->returnType;
      if (currentType.isEmpty() || currentType == QString::fromLatin1(AcTypeName::kAny)) break;
    }
  }

  if (result) return result;

  // 回退：遍历符号表查找名为 propName 的 kProperty 类型符号
  const auto &symbols = m_symbolNavigator.symbolTable();
  for (auto it = symbols.begin(); it != symbols.end(); ++it) {
    if (it.value().name == propName && it.value().kind == AcSymbolKind::kProperty) {
      return &it.value();
    }
  }

  return nullptr;
}

// ──────────────────────────────────────────────────────────────
//  转到定义 / 转到类型定义
// ──────────────────────────────────────────────────────────────

void CodeEditor::goToDefinition(const QString &name) {
  if (name.isEmpty() || !document()) return;

  // 光标位于 import { A as B } from "path" 子句内 → 跳转到源文件中 A 的定义
  // （必须在普通符号查找之前，避免误跳到当前文件的同名符号）
  if (resolveImportClauseDefinition(name)) return;

  // 优先检查属性访问上下文：obj.prop → 精确查找 objType.prop
  // 必须在 findSymbolDefinition 之前，避免找到同名的其他类属性（如 Array.length vs String.length）
  const AcSymbolEntry *entry = findPropertyDefinition(name);

  // 非属性访问场景，或属性查找失败时，使用普通符号查找
  if (!entry) {
    entry = findSymbolDefinition(name);
  }

  // 检查是否是 new ClassName() 上下文 → 转到类型定义
  if (!entry) {
    const QString &text = cachedText();
    QTextCursor cursor = textCursor();
    int pos = cursor.position();
    // 向前找 new 关键字
    int idStart = pos;
    while (idStart > 0 &&
           (text[idStart - 1].isLetterOrNumber() || text[idStart - 1] == QLatin1Char('_'))) {
      --idStart;
    }
    // 跳过空格
    int checkPos = idStart - 1;
    while (checkPos > 0 && text[checkPos].isSpace()) --checkPos;
    // 检查是否是 "new" 关键字
    if (checkPos >= 2 && text.mid(checkPos - 2, 3) == QStringLiteral("new") &&
        (checkPos == 2 || !text[checkPos - 3].isLetterOrNumber())) {
      goToTypeDefinition(name);
      return;
    }
  }

  if (!entry) {
    // 跨文件 import / 别名 / 成员：查询工作区语义索引（模块表 + 实时缓冲，
    // 与重命名/引用同一套语义，未保存的缓冲修改也能正确定位）
    const QTextCursor cur = textCursor();
    const SemanticSymbol s = WorkspaceIndex::ins().resolveDefinition(
        objectName(), cur.blockNumber() + 1, cur.positionInBlock(), name,
        &CodeEditor::provideFileContent);
    if (!s.key.isEmpty() && s.line > 0) {
      const QString targetPath = s.filePath;
      const int targetLine = s.line;
      emit aboutToNavigate(targetPath, targetLine);
      if (targetPath == objectName()) {
        QTextCursor cursor(document());
        QTextBlock block = document()->findBlockByNumber(targetLine - 1);
        if (block.isValid()) {
          cursor.setPosition(block.position());
          setTextCursor(cursor);
          ensureCursorVisible();
          setFocus();
        }
      } else {
        emit requestGoToLine(targetPath, targetLine);
      }
      return;
    }
  }

  if (!entry) return;

  // 确定目标位置
  QString targetPath = entry->filePath.isEmpty() ? objectName() : entry->filePath;
  int targetLine = entry->line;

  // 行号为 0 时，通过源码搜索定位
  if (targetLine <= 0) {
    targetLine = findSymbolLineByName(name);
    if (targetLine <= 0) targetLine = 1;  // 找不到时默认第 1 行
  }

  // 发射即将导航信号（用于记录历史，无论是否跨文件）
  emit aboutToNavigate(targetPath, targetLine);

  // 如果是当前文件，直接跳转
  if (targetPath == objectName()) {
    QTextCursor cursor(document());
    QTextBlock block = document()->findBlockByNumber(targetLine - 1);
    if (block.isValid()) {
      cursor.setPosition(block.position());
      setTextCursor(cursor);
      ensureCursorVisible();
      setFocus();
    }
  } else {
    // 跨文件跳转，发射信号让外部处理
    emit requestGoToLine(targetPath, targetLine);
  }
}

int CodeEditor::findSymbolLineByName(const QString &name) const {
  // 优先用统一定义扫描（支持 export/static 前缀）
  int line = findDefinitionLineInSource(cachedText(), name);
  if (line > 0) return line;

  const QString &text = cachedText();
  QStringList lines = text.split(QLatin1Char('\n'));

  // for-in 循环变量：for (name in 或 for (let name in
  QRegularExpression forInRe(QStringLiteral("\\bfor\\s*\\(\\s*(?:let\\s+)?") +
                             QRegularExpression::escape(name) + QStringLiteral("\\b"));

  for (int i = 0; i < lines.size(); ++i) {
    if (forInRe.match(lines[i]).hasMatch()) {
      return i + 1;  // 返回 1-based 行号
    }
  }

  // 如果没找到精确匹配，尝试简单搜索标识符
  QRegularExpression identRe(QStringLiteral("\\b") + QRegularExpression::escape(name) +
                             QStringLiteral("\\b"));
  for (int i = 0; i < lines.size(); ++i) {
    if (identRe.match(lines[i]).hasMatch()) {
      return i + 1;
    }
  }

  return 0;
}

bool CodeEditor::resolveImportClauseDefinition(const QString &name) {
  const QString &text = cachedText();
  if (text.isEmpty() || name.isEmpty()) return false;
  const int pos = textCursor().position();
  if (pos < 0 || pos > text.size()) return false;

  // 匹配所有 import 语句：import { A, B as C } from "path"
  QRegularExpression importRe(
      QStringLiteral("\\bimport\\s*\\{([^}]*)\\}\\s*from\\s*[\"']([^\"']+)[\"']"));
  auto mit = importRe.globalMatch(text);
  while (mit.hasNext()) {
    const auto m = mit.next();
    const int clauseStart = m.capturedStart(1);
    const int clauseEnd = m.capturedEnd(1);
    // 光标必须落在子句内（import { ... } 中的名字区域）
    if (pos < clauseStart || pos > clauseEnd) continue;

    // 逐个解析子句项，找光标命中的项（原导出名 或 别名）
    const QString clause = m.captured(1);
    QString originalName;
    QRegularExpression itemRe(
        QStringLiteral("\\b([A-Za-z_$][\\w$]*)\\s*(?:as\\s+([A-Za-z_$][\\w$]*))?"));
    auto iit = itemRe.globalMatch(clause);
    while (iit.hasNext()) {
      const auto im = iit.next();
      const int itemStart = clauseStart + im.capturedStart(0);
      const int itemEnd = clauseStart + im.capturedEnd(0);
      // 光标落在该项（含 as 别名部分）内即命中
      if (pos < itemStart || pos > itemEnd) continue;
      originalName = im.captured(1);
      break;
    }
    if (originalName.isEmpty()) return false;

    // 解析 import 源文件绝对路径
    const QString absPath = PathResolver::resolveImportPath(m.captured(2), objectName());
    if (absPath.isEmpty()) return false;

    // 读取源文件（优先已打开文件的实时缓冲，否则磁盘）
    QString src = provideFileContent(absPath);
    if (src.isEmpty()) {
      QFile f(absPath);
      if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QTextStream ts(&f);
        src = ts.readAll();
      }
    }
    const int targetLine = findDefinitionLineInSource(src, originalName);
    if (targetLine <= 0) return false;

    emit aboutToNavigate(absPath, targetLine);
    // 跨文件跳转，发射信号让外部处理（与 goToDefinition 的跨文件路径一致）
    emit requestGoToLine(absPath, targetLine);
    return true;
  }
  return false;
}

// ── 若光标位于 import ... from "path" 的路径字符串内，返回解析后的目标文件绝对路径 ──
QString CodeEditor::importPathAt(int pos) const {
  const QString &text = cachedText();
  pos = qBound(0, pos, text.size());

  // 覆盖两种 import 形式：
  //   import { A } from "path"   /   import "path"
  // 只关心路径字符串本身（不含子句内的名字），捕获其字符区间。
  QRegularExpression fromRe(
      QStringLiteral("\\bimport\\b(?:[^{]|\"[^\"]*\")*?from\\s*[\"']([^\"']+)[\"']"));
  auto mit = fromRe.globalMatch(text);
  while (mit.hasNext()) {
    const auto m = mit.next();
    const int valStart = m.capturedStart(1);
    const int valEnd = m.capturedEnd(1);
    // 路径字符串"内部"（含两端引号位置）都算命中，方便点击任意位置
    if (pos < valStart - 1 || pos > valEnd + 1) continue;
    const QString rel = m.captured(1);
    return PathResolver::resolveImportPath(rel, objectName());
  }
  return QString();
}

void CodeEditor::goToTypeDefinition(const QString &name) {
  if (name.isEmpty() || !document()) return;

  // 在符号表中查找类定义
  const AcSymbolEntry *entry = m_symbolNavigator.findDefinition(name);
  if (!entry || entry->kind != AcSymbolKind::kClass) {
    // 遍历查找类名匹配的条目
    const auto &symbols = m_symbolNavigator.symbolTable();
    for (auto it = symbols.begin(); it != symbols.end(); ++it) {
      if (it.value().name == name && it.value().kind == AcSymbolKind::kClass) {
        entry = &it.value();
        break;
      }
    }
  }

  if (!entry) return;

  QString targetPath = entry->filePath.isEmpty() ? objectName() : entry->filePath;
  int targetLine = entry->line;
  if (targetLine <= 0) {
    targetLine = findSymbolLineByName(name);
    if (targetLine <= 0) targetLine = 1;
  }

  emit aboutToNavigate(targetPath, targetLine);

  if (targetPath == objectName()) {
    QTextCursor cursor(document());
    QTextBlock block = document()->findBlockByNumber(targetLine - 1);
    if (block.isValid()) {
      cursor.setPosition(block.position());
      setTextCursor(cursor);
      ensureCursorVisible();
      setFocus();
    }
  } else {
    emit requestGoToLine(targetPath, targetLine);
  }
}

// ──────────────────────────────────────────────────────────────
//  函数签名提示
// ──────────────────────────────────────────────────────────────

void CodeEditor::showSignatureHelp() {
  if (m_validationMode != AcValidation) return;

  const QString &text = cachedText();
  QTextCursor cursor = textCursor();
  int pos = cursor.position();

  // 光标在 ( 之后，向前查找函数名
  // pos 现在在 ( 之后一位
  int parenPos = pos - 1;
  if (parenPos < 0 || text[parenPos] != QLatin1Char('(')) return;

  // 向前跳过空格
  int scanPos = parenPos - 1;
  while (scanPos > 0 && text[scanPos].isSpace()) --scanPos;

  // 提取函数名（支持 obj.method 形式）
  int nameEnd = scanPos + 1;
  int nameStart = scanPos;
  while (nameStart > 0 &&
         (text[nameStart - 1].isLetterOrNumber() || text[nameStart - 1] == QLatin1Char('_') ||
          text[nameStart - 1] == QLatin1Char('.') || text[nameStart - 1] == QLatin1Char('$'))) {
    --nameStart;
  }
  QString funcName = text.mid(nameStart, nameEnd - nameStart);
  if (funcName.isEmpty()) return;

  // 查找函数符号
  const AcSymbolEntry *entry = nullptr;

  // 如果是 obj.method 形式，查找 ClassName.method
  if (funcName.contains(QLatin1Char('.'))) {
    entry = m_symbolNavigator.findDefinition(funcName);
  }

  // 直接按函数名查找
  if (!entry) {
    entry = m_symbolNavigator.findDefinition(funcName);
  }

  // 如果函数名包含 .，尝试只匹配方法名部分
  if (!entry && funcName.contains(QLatin1Char('.'))) {
    QString methodName = funcName.section(QLatin1Char('.'), -1);
    const auto &symbols = m_symbolNavigator.symbolTable();
    for (auto it = symbols.begin(); it != symbols.end(); ++it) {
      if (it.value().name == methodName && it.value().kind == AcSymbolKind::kMethod) {
        entry = &it.value();
        break;
      }
    }
  }

  if (!entry) return;

  // 构建签名提示文本
  QString tip = entry->signature;
  if (!entry->returnType.isEmpty() && entry->returnType != QString::fromLatin1(AcTypeName::kVoid)) {
    tip += QStringLiteral("\n→ ") + entry->returnType;
  }

  // 显示在光标上方
  QRect rect = cursorRect();
  QPoint gpos = viewport()->mapToGlobal(QPoint(rect.x(), rect.y() - 20));
  QToolTip::showText(gpos, tip, this);
}

// ──────────────────────────────────────────────────────────────
//  引用查找与符号高亮
// ──────────────────────────────────────────────────────────────

QVector<QPair<int, QString>> CodeEditor::findSymbolReferences(const QString &name) const {
  QVector<QPair<int, QString>> refs;
  if (name.isEmpty()) return refs;

  // 复用公共标识符扫描（跳过注释/字符串，返回所有命中），转为"行号 + 行文本"
  const QString &text = cachedText();
  const auto ranges = findIdentifierRanges(text, name);
  for (const auto &r : ranges) {
    refs.append(rangeToLineInfo(text, r.first));
  }
  return refs;
}

/// @brief 格式化调试变量的悬停提示（类型 + 值）
static QString debugVarTooltip(const AcDebugVar &v) {
  const QJsonValue &val = v.value;
  QString type;
  QString value;
  if (val.isString()) {
    type = QString::fromLatin1(AcTypeName::kString);
    value = val.toString();
  } else if (val.isDouble()) {
    type = QString::fromLatin1(AcTypeName::kNumber);
    value = QString::number(val.toDouble());
  } else if (val.isBool()) {
    type = QString::fromLatin1(AcTypeName::kBoolean);
    value = val.toBool() ? QStringLiteral("true") : QStringLiteral("false");
  } else if (val.isNull()) {
    type = QString::fromLatin1(AcTypeName::kNull);
    value = QStringLiteral("null");
  } else if (val.isUndefined()) {
    type = QStringLiteral("Undefined");
    value = QStringLiteral("undefined");
  } else if (val.isArray()) {
    type = QString::fromLatin1(AcTypeName::kArray);
    const QJsonArray &a = val.toArray();
    value = QStringLiteral("Array(%1)").arg(a.size());
    QStringList preview;
    int n = qMin(a.size(), 5);
    for (int i = 0; i < n; ++i) {
      const QJsonValue &elem = a[i];
      if (elem.isString())
        preview << elem.toString();
      else if (elem.isDouble())
        preview << QString::number(elem.toDouble());
      else if (elem.isBool())
        preview << (elem.toBool() ? QStringLiteral("true") : QStringLiteral("false"));
      else if (elem.isArray())
        preview << QString::fromLatin1(AcTypeName::kArray);
      else if (elem.isObject())
        preview << QString::fromLatin1(AcTypeName::kObject);
      else if (elem.isNull())
        preview << QStringLiteral("null");
      else
        preview << QStringLiteral("undefined");
    }
    if (!preview.isEmpty())
      value += QStringLiteral(" [") + preview.join(QStringLiteral(", ")) + QStringLiteral("]");
  } else if (val.isObject()) {
    type = QString::fromLatin1(AcTypeName::kObject);
    value = QStringLiteral("Object(%1)").arg(val.toObject().size());
  } else {
    type = QString::fromLatin1(AcTypeName::kAny);
  }

  QString text = QStringLiteral("%1").arg(v.name);
  text += QStringLiteral("\n类型: ") + type;
  if (!value.isEmpty()) text += QStringLiteral("\n值: ") + value;
  return text;
}

void CodeEditor::showSymbolHover(int pos, const QPoint &globalPos) {
  if (m_validationMode != AcValidation) return;

  int idStart = 0, idEnd = 0;
  QString identifier = identifierAtCursor(pos, &idStart, &idEnd);
  if (identifier.isEmpty()) {
    QToolTip::hideText();
    return;
  }

  // 调试暂停时：命中调试变量则优先显示类型与值
  if (!m_debugVars.isEmpty()) {
    for (const auto &v : m_debugVars) {
      if (v.name == identifier) {
        m_currentHoverSymbol = identifier;
        QToolTip::showText(globalPos, debugVarTooltip(v), this);
        return;
      }
    }
  }

  // 同一符号不重复显示
  if (identifier == m_currentHoverSymbol) return;
  m_currentHoverSymbol = identifier;

  // 构建提示文本
  QString tipText = identifier;

  // 从符号表获取详细信息
  const AcSymbolEntry *entry = findSymbolDefinition(identifier);

  // 如果直接找不到，尝试属性访问上下文
  if (!entry) {
    entry = findPropertyDefinition(identifier);
  }

  if (entry) {
    // 显示签名
    if (!entry->signature.isEmpty()) {
      tipText = entry->signature;
    }

    // 显示返回类型
    if (!entry->returnType.isEmpty() &&
        entry->returnType != QString::fromLatin1(AcTypeName::kAny) &&
        entry->returnType != QString::fromLatin1(AcTypeName::kVoid)) {
      tipText += QStringLiteral("\n返回: ") + entry->returnType;
    }

    // 显示参数详情（函数/方法）
    if (!entry->params.isEmpty() &&
        (entry->kind == AcSymbolKind::kFunction || entry->kind == AcSymbolKind::kMethod)) {
      tipText += QStringLiteral("\n参数:");
      for (const auto &param : entry->params) {
        tipText += QStringLiteral("\n  ") + param.name + QStringLiteral(": ") +
                   (param.type.className.isEmpty() ? QString::fromLatin1(AcTypeName::kAny)
                                                   : param.type.className);
      }
    }

    // 显示符号类型和所属类
    QString kindStr;
    switch (entry->kind) {
      case AcSymbolKind::kFunction:
        kindStr = QStringLiteral("函数");
        break;
      case AcSymbolKind::kClass:
        kindStr = QStringLiteral("类");
        break;
      case AcSymbolKind::kMethod:
        kindStr = QStringLiteral("方法");
        break;
      case AcSymbolKind::kProperty:
        kindStr = QStringLiteral("属性");
        break;
      case AcSymbolKind::kVariable:
        kindStr = QString::fromUtf8(CodeConstants::UiText::kVariable);
        break;
      case AcSymbolKind::kParameter:
        kindStr = QStringLiteral("参数");
        break;
      default:
        break;
    }
    if (!kindStr.isEmpty()) {
      tipText += QStringLiteral("\n类型: ") + kindStr;
    }
    if (!entry->parentClass.isEmpty()) {
      tipText += QStringLiteral("\n所属: ") + entry->parentClass;
    }

    // 显示文件位置
    if (!entry->filePath.isEmpty() && entry->line > 0) {
      QFileInfo fi(entry->filePath);
      tipText += QStringLiteral("\n位置: ") + fi.fileName() + QStringLiteral(":") +
                 QString::number(entry->line);
    }
  }

  // 查找引用数量
  auto refs = findSymbolReferences(identifier);
  if (!refs.isEmpty()) {
    tipText += QStringLiteral("\n%1 引用").arg(refs.size());
  }

  // 使用标准 QToolTip 显示悬停提示
  QToolTip::showText(globalPos, tipText, this);
}

// ══════════════════════════════════════════════════════════════════════════════
//  统一高亮层（引用 / 查找面板 / 内嵌查找）
//  三套持久高亮收敛为 HighlightLayer 结构：applyHighlight 设置关键词并按 filler
//  填充选区，clearHighlight 清除，setLayerSelections 供外部（CodeFindBar）直接写入。
// ══════════════════════════════════════════════════════════════════════════════

QList<QTextEdit::ExtraSelection> CodeEditor::buildReferenceHighlights(const QString &name) {
  QList<QTextEdit::ExtraSelection> result;
  if (name.isEmpty()) return result;

  // 复用公共标识符扫描（跳过注释/字符串，与 findSymbolReferences 一致）
  const auto ranges = findIdentifierRanges(cachedText(), name);
  QTextCursor cursor(document());
  for (const auto &r : ranges) {
    cursor.setPosition(r.first);
    cursor.setPosition(r.first + r.second, QTextCursor::KeepAnchor);
    QTextEdit::ExtraSelection sel;
    sel.cursor = cursor;
    sel.format.setBackground(AuiStyle::referenceHighlightBackground());
    sel.format.setForeground(AuiStyle::modifiedColor());
    result.append(sel);
  }
  return result;
}

QList<QTextEdit::ExtraSelection> CodeEditor::buildSearchHighlights(const QString &text) {
  QList<QTextEdit::ExtraSelection> result;
  if (text.isEmpty()) return result;

  // 与引用高亮同款浅红样式；查找面板是全文搜索，注释/字符串中的匹配也高亮
  QRegularExpression re(QRegularExpression::escape(text),
                        QRegularExpression::CaseInsensitiveOption);
  QTextCursor cursor(document());
  auto it = re.globalMatch(cachedText());
  while (it.hasNext()) {
    const auto match = it.next();
    cursor.setPosition(match.capturedStart());
    cursor.setPosition(match.capturedEnd(), QTextCursor::KeepAnchor);
    QTextEdit::ExtraSelection sel;
    sel.cursor = cursor;
    sel.format.setBackground(AuiStyle::referenceHighlightBackground());
    sel.format.setForeground(AuiStyle::modifiedColor());
    result.append(sel);
  }
  return result;
}

void CodeEditor::applyHighlight(const QString &layerId, const QString &key) {
  auto it = m_highlightLayers.find(layerId);
  if (it == m_highlightLayers.end()) return;
  it->currentKey = key;
  it->selections = (key.isEmpty() || !it->filler)
                       ? QList<QTextEdit::ExtraSelection>()
                       : it->filler(key);
  // 性能优化：隐藏（藏于非当前标签页）的编辑器不绘制且无可见选区，只更新 layer
  // 选区即可，无需立即重跑 highlightCurrentLine + update()。其整套高亮在「变为可见」
  // 时（setActiveEditor / 切 tab 的刷新路径）统一重绘，避免切面板时对大量后台编辑器空转。
  if (!isVisible()) return;
  highlightCurrentLine();
  // 强制重绘视口：后台/未聚焦编辑器的 setExtraSelections 可能不会立刻重画，
  // 需显式 update()（否则 tpl 等文件要点击编辑器后才显示高亮）
  viewport()->update();
}

void CodeEditor::clearHighlight(const QString &layerId) {
  applyHighlight(layerId, QString());
}

void CodeEditor::setLayerSelections(const QString &layerId,
                                    const QList<QTextEdit::ExtraSelection> &selections) {
  auto it = m_highlightLayers.find(layerId);
  if (it == m_highlightLayers.end()) return;
  it->selections = selections;
}

void CodeEditor::setReferenceHighlightPositions(const QVector<RenameRef> &refs) {
  auto it = m_highlightLayers.find(QStringLiteral("reference"));
  if (it == m_highlightLayers.end()) return;
  // 语义结果：不按关键词填充（currentKey 置空，编辑时不按名字重扫）
  it->currentKey.clear();
  QList<QTextEdit::ExtraSelection> sels;
  QTextCursor cursor(document());
  for (const RenameRef &r : refs) {
    if (r.filePath != objectName()) continue;
    QTextBlock block = document()->findBlockByNumber(r.line - 1);
    if (!block.isValid()) continue;
    const int pos = block.position() + r.column;
    if (pos + r.length > block.position() + block.length() - 1) continue;
    cursor.setPosition(pos);
    cursor.setPosition(pos + r.length, QTextCursor::KeepAnchor);
    QTextEdit::ExtraSelection sel;
    sel.cursor = cursor;
    sel.format.setBackground(AuiStyle::referenceHighlightBackground());
    sel.format.setForeground(AuiStyle::modifiedColor());
    sels.append(sel);
  }
  it->selections = sels;
  // 与 applyHighlight 一致的隐藏编辑器优化：只更新选区，变为可见再统一重绘
  if (!isVisible()) return;
  highlightCurrentLine();
  viewport()->update();
}

void CodeEditor::reapplyEnabledHighlights() {
  // 仅重算已启用（关键词非空且有 filler）的高亮层，其余层保持不变；
  // 一次重算后统一刷新，避免逐层重复重绘
  for (auto &layer : m_highlightLayers) {
    if (!layer.currentKey.isEmpty() && layer.filler) {
      layer.selections = layer.filler(layer.currentKey);
    }
  }
  highlightCurrentLine();
  viewport()->update();
}

void CodeEditor::highlightSymbolReferences(const QString &name) {
  applyHighlight(QStringLiteral("reference"), name);
}

void CodeEditor::highlightSearchMatches(const QString &text) {
  applyHighlight(QStringLiteral("search"), text);
}

void CodeEditor::scheduleReferenceRehighlight() {
  // 仅在存在已启用的高亮层时重算；防抖由 m_refHighlightTimer 保证（连续编辑合并为一次）
  for (const auto &layer : m_highlightLayers) {
    if (!layer.currentKey.isEmpty() && layer.filler) {
      m_refHighlightTimer->start();
      return;
    }
  }
}

// ──────────────────────────────────────────────────────────────
//  括号导航（使用 BracketMatcher 模块）
// ──────────────────────────────────────────────────────────────

void CodeEditor::jumpToMatchingBracket() {
  QTextCursor cursor = textCursor();
  int pos = cursor.position();
  const QString &text = cachedText();

  if (pos <= 0 || pos > text.size()) return;

  QChar ch = text[pos - 1];
  QChar matchCh;
  int matchPos = BracketMatcher::findMatchingBracket(pos, ch, matchCh, text);

  if (matchPos >= 0) {
    cursor.setPosition(matchPos);
    setTextCursor(cursor);
  }
}

void CodeEditor::selectBetweenBrackets() {
  QTextCursor cursor = textCursor();
  int pos = cursor.position();
  const QString &text = cachedText();

  if (pos <= 0 || pos > text.size()) return;

  QChar ch = text[pos - 1];
  QChar matchCh;
  int matchPos = BracketMatcher::findMatchingBracket(pos, ch, matchCh, text);

  if (matchPos >= 0) {
    int start = qMin(pos - 1, matchPos);
    int end = qMax(pos - 1, matchPos);
    cursor.setPosition(start);
    cursor.setPosition(end + 1, QTextCursor::KeepAnchor);
    setTextCursor(cursor);
  }
}

// ──────────────────────────────────────────────────────────────
//  统一的导航目标判定（悬停手形与 Ctrl+点击跳转共用）
// ──────────────────────────────────────────────────────────────

bool CodeEditor::navigationTargetAt(int pos) const {
  switch (m_validationMode) {
    case JsonValidation: {
      // 与鼠标点击跳转完全一致：路径非空 + schema 中可解析到属性；
      // 或光标位于 "$schema" 的路径值内（可跳转打开 schema 文件）
      if (!m_schemaLoaded) return false;
      if (schemaRefRangeAt(pos)) return true;
      QString path = m_schema.propertyPathAt(cachedText(), pos);
      QString className, propName;
      return !path.isEmpty() && m_schema.propertyContext(path, &className, &propName) &&
             !propName.isEmpty();
    }
    case AcValidation: {
      // 与 AC 现状一致：任意标识符均可提示/尝试跳转；import 路径字符串也可跳转
      int start = 0, end = 0;
      if (!identifierAtCursor(pos, &start, &end).isEmpty()) return true;
      return !importPathAt(pos).isEmpty();
    }
    default:
      return false;
  }
}

// ── JSON 属性悬停提示（基于 $schema）──
void CodeEditor::showJsonPropertyHover(const QString &jsonPath, const QPoint &gpos) {
  if (m_validationMode != JsonValidation || !m_schemaLoaded) return;
  QString desc = m_schema.propertyDescription(jsonPath);
  if (desc.isEmpty()) {
    QToolTip::hideText();
    return;
  }
  QToolTip::showText(gpos, desc, this);
}

// ── 在 schema 文件中定位 className 类下 propName 属性的行号 ──
int CodeEditor::findSchemaPropertyLine(const QString &className, const QString &propName) const {
  QString text;
  {
    QFile f(m_schemaPath);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return 1;
    text = QString::fromUtf8(f.readAll());
  }

  // 先定位类定义块
  QRegularExpression classRe(
      QStringLiteral("[\"']?%1[\"']?\\s*:").arg(QRegularExpression::escape(className)));
  auto cm = classRe.match(text);
  if (!cm.hasMatch()) return 1;
  int searchFrom = cm.capturedStart();

  // 类块内优先定位 properties 块，再在其中找属性
  int propsIdx = text.indexOf(QStringLiteral("properties"), searchFrom);
  if (propsIdx >= 0 && (propsIdx - searchFrom) < 2000) searchFrom = propsIdx;

  QRegularExpression propRe(
      QStringLiteral("[\"']?%1[\"']?\\s*:").arg(QRegularExpression::escape(propName)));
  auto pm = propRe.match(text, searchFrom);
  if (!pm.hasMatch()) return 1;

  int matchPos = pm.capturedStart();
  int line = 1;
  for (int i = 0; i < matchPos && i < text.size(); ++i) {
    if (text[i] == QLatin1Char('\n')) ++line;
  }
  return line;
}

// ── 判断光标是否位于 "$schema": "..." 的字符串值内 ──
bool CodeEditor::schemaRefRangeAt(int pos, int *start, int *end) const {
  const QString &text = cachedText();
  pos = qBound(0, pos, text.size());

  // 1. 扫描找到 $schema 键（支持 "..." 或 JSON5 无引号）
  QRegularExpression keyRe(QStringLiteral("[\"']?\\$schema[\"']?\\s*:\\s*"));
  auto km = keyRe.match(text);
  if (!km.hasMatch()) return false;
  int afterColon = km.capturedEnd();

  // 2. 跳过空白，读取字符串值（单/双引号均可）
  int i = afterColon;
  while (i < text.size() && text[i].isSpace()) ++i;
  if (i >= text.size() || (text[i] != QLatin1Char('"') && text[i] != QLatin1Char('\'')))
    return false;
  QChar quote = text[i];
  ++i;  // 越过开引号
  int valStart = i;
  while (i < text.size() && text[i] != quote) ++i;
  int valEnd = i;  // 闭引号位置

  // 3. 光标是否落在字符串值区间内
  if (pos < valStart || pos > valEnd) return false;
  if (start) *start = valStart;
  if (end) *end = valEnd;
  return true;
}

void CodeEditor::setSymbolTable(const QHash<QString, AcSymbolEntry> &symbols) {
  m_symbolTable = symbols;
  m_symbolNavigator.setSymbolTable(symbols);
}
