#pragma once
#include <QLineEdit>
#include <QLocale>
#include <QRegularExpression>
#include <cmath>
#include <limits>

/// @brief 保留 double 往返精度的统一数值输入；验证失败时保留文本，不截断或自动改值。
class AuiNumberEdit : public QLineEdit {
  Q_OBJECT
public:
  explicit AuiNumberEdit(QWidget *parent = nullptr) : QLineEdit(parent) {
    setToolTip(QStringLiteral("输入有限数字，支持科学计数法；不会自动截断或舍入"));
  }
  /// @brief 以可往返表示显示原始数值，不套用业务无关的范围或小数位限制。
  void setNumber(double number) {
    setText(QString::number(number, 'g', std::numeric_limits<double>::max_digits10));
  }
  /// @brief 业务字段可要求整数；未通过验证时调用方不得提交输入。
  void setIntegerOnly(bool value) {
    m_integerOnly = value;
    if (value) setToolTip(QStringLiteral("该字段要求整数，不会自动舍入"));
  }
  /// @brief 非法输入返回 false 且不改写输出，调用方应保留文本并提示修正。
  bool readNumber(double *result) const { return parseNumber(text(), result, m_integerOnly); }
  /// @brief 表单混合文本/数值字段复用相同验证规则。
  static bool parseNumber(const QString &text, double *result, bool integerOnly = false) {
    static const QRegularExpression syntax(
        "^[+-]?(?:[0-9]+(?:\\.[0-9]*)?|\\.[0-9]+)(?:[eE][+-]?[0-9]+)?$");
    const auto input = text.trimmed();
    if (!syntax.match(input).hasMatch()) return false;
    bool ok = false;
    const double value = QLocale::c().toDouble(input, &ok);
    if (!ok || !std::isfinite(value) || (integerOnly && std::trunc(value) != value)) return false;
    if (result) *result = value;
    return true;
  }

private:
  bool m_integerOnly = false;
};
