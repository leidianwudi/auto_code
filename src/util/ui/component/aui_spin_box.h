#pragma once
#include <QDoubleSpinBox>
#include <QSpinBox>

/// @brief 有界数值沿用全局 AuiStyle；编辑提交后才通知业务，避免逐字触发配置变更。
class AuiSpinBox {
public:
  static QSpinBox *create(QWidget *parent = nullptr) {
    auto *spin = new QSpinBox(parent);
    spin->setKeyboardTracking(false);
    spin->setAccelerated(true);
    return spin;
  }
  static QDoubleSpinBox *createDecimal(QWidget *parent = nullptr) {
    auto *spin = new QDoubleSpinBox(parent);
    spin->setKeyboardTracking(false);
    spin->setAccelerated(true);
    return spin;
  }
};
