/**
 * @file parameter_dialog.cpp
 * @brief 编辑本次运行参数覆盖；未勾选项继承默认值，取消不修改调用方数据。
 */
#include "parameter_dialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QVBoxLayout>

#include "src/util/ui/component/aui_combo_box.h"
#include "src/util/ui/component/aui_config_dialog.h"
#include "src/util/ui/component/aui_message_box.h"
#include "src/util/ui/component/aui_number_edit.h"

namespace GameTest {
/// @brief 根据流程变量生成参数表，校验整个候选后一次替换覆盖对象。
bool editRunParameters(QWidget *parent, const QJsonObject &defaults, QJsonObject *overrides) {
  if (!overrides) return false;
  QDialog dialog(parent);
  const auto frame = beginConfigDialog(&dialog, QStringLiteral("运行参数（未勾选则继承默认值）"),
                                       QMargins(16, 12, 16, 12), 8);
  auto *form = new QFormLayout;
  form->setSpacing(8);
  frame.contentLayout->addLayout(form);
  struct Field {
    QString key;
    QCheckBox *enabled;
    QWidget *editor;
    QJsonValue::Type type;
  };
  QVector<Field> fields;
  // 仅展示支持人工输入的基础类型，对象型步骤输出不作为运行覆盖输入。
  for (auto it = defaults.begin(); it != defaults.end(); ++it) {
    if (!it.value().isString() && !it.value().isDouble() && !it.value().isBool()) continue;
    const auto value = (overrides->contains(it.key()) ? overrides->value(it.key()) : it.value());
    auto *row = new QWidget(&dialog);
    auto *line = new QHBoxLayout(row);
    line->setContentsMargins(0, 0, 0, 0);
    auto *enabled = new QCheckBox(QStringLiteral("覆盖"), row);
    enabled->setChecked(overrides->contains(it.key()));
    line->addWidget(enabled);
    QWidget *editor;
    if (it.value().isDouble()) {
      auto *number = new AuiNumberEdit(row);
      if (value.isDouble())
        number->setNumber(value.toDouble());
      else
        number->setText(value.toVariant().toString());
      editor = number;
    } else if (it.value().isBool()) {
      auto *boolean = AuiComboBox::create(row);
      boolean->addItem(QStringLiteral("是"), true);
      boolean->addItem(QStringLiteral("否"), false);
      boolean->setCurrentIndex(value.toBool() ? 0 : 1);
      editor = boolean;
    } else
      editor = new QLineEdit(value.toString(), row);
    line->addWidget(editor, 1);
    editor->setEnabled(enabled->isChecked());
    QObject::connect(enabled, &QCheckBox::toggled, editor, &QWidget::setEnabled);
    form->addRow(it.key(), row);
    fields.append({it.key(), enabled, editor, it.value().type()});
  }
  if (fields.isEmpty())
    frame.contentLayout->addWidget(
        new QLabel(QStringLiteral("请先在流程变量中声明数字、文本或布尔输入参数。"), &dialog));
  finishConfigDialog(&dialog, frame);
  dialog.setMinimumWidth(460);
  dialog.resize(460, dialog.sizeHint().height());
  while (dialog.exec() == QDialog::Accepted) {
    // 在副本上应用勾选项，任一校验失败保留原覆盖和整张表的输入。
    auto candidate = *overrides;
    bool valid = true;
    for (const auto &field : fields) {
      if (!field.enabled->isChecked()) {
        candidate.remove(field.key);
        continue;
      }
      if (field.type == QJsonValue::Double) {
        double number;
        if (!qobject_cast<AuiNumberEdit *>(field.editor)->readNumber(&number)) {
          AuiMessageBox::show(&dialog, QStringLiteral("参数未保存"),
                              field.key + QStringLiteral("：请输入有限数字"));
          valid = false;
          break;
        }
        candidate[field.key] = number;
      } else if (field.type == QJsonValue::Bool)
        candidate[field.key] = qobject_cast<QComboBox *>(field.editor)->currentData().toBool();
      else
        candidate[field.key] = qobject_cast<QLineEdit *>(field.editor)->text();
    }
    if (valid) {
      *overrides = candidate;
      return true;
    }
  }
  return false;
}
}  // namespace GameTest
