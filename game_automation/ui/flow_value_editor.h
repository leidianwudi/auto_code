#pragma once
#include <QJsonObject>
#include <QJsonValue>
#include <functional>

class QWidget;
class QObject;
namespace GameTest {
/// @brief 同一表单支持带类型的常量和变量路径，避免把变量绑定降格成普通字符串。
QWidget *createFlowValueEditor(QWidget *parent, QObject *receiver, const QJsonValue &value,
                               const QJsonObject &variables,
                               const std::function<void(const QJsonValue &)> &commit);
}  // namespace GameTest
