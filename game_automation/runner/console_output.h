#pragma once

#include <QJsonObject>

namespace GameTest {
/// @brief 父进程使用有界输出队列，让慢消费者不阻塞看护与输入释放。
void startConsoleOutput();
/// @brief 限时排空输出，必要时取消管道写入；不无限等待外部消费者。
void finishConsoleOutput();
/// @brief 返回队列容量、丢弃数与写入故障快照，完整结果仍以磁盘文件为准。
QJsonObject consoleOutputStatistics();
/// @brief worker 保持直接协议输出；父进程启用队列后只做有界入队。
void publishConsoleEvent(const QJsonObject &event);
}  // namespace GameTest
