/**
 * @file flow_value_editor.cpp
 * @brief 创建带类型的流程值编辑器，在字面值和变量引用之间保持明确的数据结构。
 */
#include "flow_value_editor.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QStackedWidget>

#include "src/util/ui/component/aui_combo_box.h"
#include "src/util/ui/component/aui_number_edit.h"

namespace GameTest {
/// @brief 控件类型从 JSON 值恢复，提交时保持数字、文本、布尔与变量引用的类型边界。
QWidget *createFlowValueEditor(QWidget *parent, QObject *receiver, const QJsonValue &value,
                               const QJsonObject &variables,
                               const std::function<void(const QJsonValue &)> &commit) {
  auto *row = new QWidget(parent);
  auto *layout = new QHBoxLayout(row);
  layout->setContentsMargins(0, 0, 0, 0);
  auto *kind = AuiComboBox::create(row);
  kind->setObjectName("flowValueType");
  kind->addItems({QStringLiteral("数字"), QStringLiteral("文本"), QStringLiteral("布尔"),
                  QStringLiteral("变量")});
  auto *stack = new QStackedWidget(row);
  stack->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  row->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  row->setMaximumHeight(34);
  auto *number = new AuiNumberEdit(stack);
  number->setNumber(value.toDouble());
  auto *text = new QLineEdit(value.toString(), stack);
  auto *boolean = AuiComboBox::create(stack);
  boolean->addItem(QStringLiteral("是"), true);
  boolean->addItem(QStringLiteral("否"), false);
  boolean->setCurrentIndex(value.toBool() ? 0 : 1);
  auto *variable = AuiComboBox::create(stack);
  variable->setEditable(true);
  variable->addItems(variables.keys());
  variable->setCurrentText(value.toObject()["var"].toString());
  variable->setToolTip(QStringLiteral("变量名或对象字段，例如 detection.x"));
  stack->addWidget(number);
  stack->addWidget(text);
  stack->addWidget(boolean);
  stack->addWidget(variable);
  const int index = value.isObject() ? 3 : (value.isBool() ? 2 : (value.isString() ? 1 : 0));
  kind->setCurrentIndex(index);
  stack->setCurrentIndex(index);
  layout->addWidget(kind);
  layout->addWidget(stack, 1);
  // 非法数值留在控件内供用户修正，不用默认值覆盖原流程内容。
  auto apply = [=] {
    if (kind->currentIndex() == 0) {
      double value;
      if (number->readNumber(&value)) commit(value);
    } else if (kind->currentIndex() == 1)
      commit(text->text());
    else if (kind->currentIndex() == 2)
      commit(boolean->currentData().toBool());
    else
      commit(QJsonObject{{"var", variable->currentText()}});
  };
  QObject::connect(kind, &QComboBox::activated, receiver, [=] {
    stack->setCurrentIndex(kind->currentIndex());
    apply();
  });
  QObject::connect(number, &QLineEdit::editingFinished, receiver, apply);
  QObject::connect(text, &QLineEdit::editingFinished, receiver, apply);
  QObject::connect(boolean, &QComboBox::activated, receiver, apply);
  QObject::connect(variable->lineEdit(), &QLineEdit::editingFinished, receiver, apply);
  QObject::connect(variable, &QComboBox::activated, receiver, apply);
  return row;
}
}  // namespace GameTest
