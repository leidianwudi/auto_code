#pragma once
#include <QJsonObject>
class QWidget;
namespace GameTest {
/// @brief 共用的类型化参数表单；未勾选的字段继承流程默认值，对象输出不作为输入编辑。
bool editRunParameters(QWidget *parent, const QJsonObject &defaults, QJsonObject *overrides);
}  // namespace GameTest
