#pragma once

#include <QElapsedTimer>
#include <QJsonArray>
#include <QMap>
#include <QSet>
#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>

#include "assets/asset_store.h"
#include "game_automation/runner/case_package.h"
#include "game_automation/runner/result_writer.h"
#include "input/input_backend.h"
#include "screen/capture_backend.h"

#ifdef GAME_WITH_VISION
#include <opencv2/core.hpp>
#endif

namespace GameTest {
class DetectorOnnx;
class DetectorPool;
class FlowDebugger;

/// @brief 每次尝试的独立能力状态；游戏差异全部从包配置获取。
class GameContext {
public:
  GameContext(CasePackage package, QString output, ResultWriter &writer);
  ~GameContext();
  /// @brief 执行环境检查，离线图片与真实窗口模式明确分开。
  void initialize(const QString &imageOverride = {});
  /// @brief 常驻离线试跑刷新图片与配置，兼容的模型会话保持暖态。
  bool reloadOffline(CasePackage value, const QString &image);
  /// @brief 可取消的有界等待，业务阶段和整个尝试均可截止。
  void pause(int milliseconds);
  /// @brief 取消和截止检查，供阻塞能力在工作中重复调用。
  void checkpoint() const;
  /// @brief 抓取新帧并更新帧版本与计时。
  QJsonObject capture();
  /// @brief 按包中的模板和命名 ROI 匹配，不隐式刷新当前帧。
  QJsonObject findTemplate(const QJsonObject &args, bool all = false);
  /// @brief 缓存键覆盖帧、模型和全部推理参数。
  QJsonObject detect(const QJsonObject &args, bool cached);
  /// @brief 将当前帧写入独立证据目录并发布工件事件。
  QString evidence(const QString &tag);
  /// @brief 经焦点、租约和看护确认发送输入。
  void input(QJsonObject command);
  /// @brief 释放本尝试按下的输入，不依赖脚本 finally。
  void releaseInputs();
  /// @brief 控制线程确认看护已记录输入 down，解除工作线程等待。
  void acknowledge(qint64 ticket);
  /// @brief 记录有界样本窗口及总耗时，用于报告 P50/P95/P99。
  void recordTiming(const QString &name, double milliseconds);
  /// @brief 返回最近 2048 个样本的分位数及全部样本数，不伪称完整分布。
  QJsonObject timingSummary() const;

  CasePackage package;
  QString output;
  ResultWriter &writer;
  std::unique_ptr<CaptureBackend> screen;
  Frame frame;
  bool live = false;
  bool entryStarted = false;
  bool allowInput = false;
  /// @brief 进程内 lane 由本线程立即确认输入账本，不等待父进程回执。
  bool autoAcknowledgeInput = false;
  std::shared_ptr<DetectorPool> detectorPool;
  std::shared_ptr<FlowDebugger> flowDebugger;
  std::atomic_bool cancelled{false};
  std::atomic_bool timedOut{false};
  std::atomic<qint64> phaseDeadline{0};
  QElapsedTimer timer;
  QJsonObject failure;
  QJsonObject latestAssertion;
  QJsonObject latestObservation;
  QString activePhase;
  QString activeFlowStep;
  QStringList flowStack;
  int flowSequence = 0;
  quint64 assertionCount = 0;
  quint64 assertionTotal = 0;
  quint64 assertionSucceeded = 0;
  quint64 assertionFailed = 0;
  quint64 fatalCount = 0;
  QJsonObject fatalFailure;
  int fatalCode = 0;
  QJsonObject timings;
  QJsonObject environment;
  QMap<QString, QVector<double>> samples;
  QMap<QString, qint64> sampleCounts;
  QMap<QString, qint64> steps;
  QSet<QString> stepNames;
  QJsonArray artifacts;
  int logCount = 0;

private:
  AssetStore m_assets;
  std::unique_ptr<InputBackend> m_input;
  QString m_imagePath;
  QByteArray m_modelIdentity;
  int m_evidenceCount = 0;
  qint64 m_frameCounter = 0;
  QMap<QString, QJsonObject> m_pressed;
  QJsonObject m_cachedDetection;
  QByteArray m_detectionKey;
  /// @brief 模板常量校验缓存键（vision 构建专用；非 vision 构建恒空）。
  QString m_patternKey;
#ifdef GAME_WITH_VISION
  std::shared_ptr<DetectorOnnx> m_detector;
  /// @brief 复用的模板匹配缓冲；模板+尺度不变时跳过重复 meanStdDev 校验。
  cv::Mat m_templateGray;
  cv::Mat m_templatePattern;
  cv::Mat m_templateScores;
#endif
  std::mutex m_ackMutex;
  std::condition_variable m_ackCondition;
  qint64 m_inputTicket = 0;
  qint64 m_ackTicket = 0;
};
}  // namespace GameTest
