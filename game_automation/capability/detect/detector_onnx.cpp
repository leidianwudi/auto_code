#include "detector_onnx.h"

#include <windows.h>
#define ORT_API_MANUAL_INIT
#include <dml_provider_factory.h>
#include <onnxruntime_cxx_api.h>

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <algorithm>
#include <cmath>
#include <functional>
#include <opencv2/imgproc.hpp>

#include "game_automation/common/json_io.h"
#include "game_automation/runner/game_types.h"

namespace GameTest {
struct DetectorOnnx::State {
  HMODULE library = nullptr;
  std::unique_ptr<Ort::Env> environment;
  std::unique_ptr<Ort::Session> session;
  CasePackage package;
  QJsonObject config;
  QJsonObject meta;
  QString modelVersion;
  QString ep;
  QJsonObject adapter;
  QString hash;
  QString metadataHash;
  std::string inputName;
  std::string outputName;
  int size = 640;
  QJsonArray classes;
  /// @brief 复用的预处理缓冲；每帧重新分配会在高频 detect 时造成周期性内存抖动。
  /// MemoryInfo 延迟到 Ort::InitApi 之后构造（该类型不可默认构造），指针随 State 释放。
  std::unique_ptr<Ort::MemoryInfo> memory;
  cv::Mat rgb;                ///< ROI 的 RGB 中转缓冲
  cv::Mat resized;            ///< 缩放后缓冲
  cv::Mat canvas;             ///< letterbox 画布（边框固定 114）
  std::vector<float> tensor;  ///< NCHW 输入缓冲（构造时按 inputSize 预留）
  /// @brief DLL 必须活到全部 ORT 对象销毁之后；MemoryInfo 的释放也须先于 FreeLibrary
  /// （成员析构晚于函数体，会把 Release 调用打在已卸载的 DLL 上）。
  ~State() {
    memory.reset();
    session.reset();
    environment.reset();
    if (library) FreeLibrary(library);
  }
};

/// @brief 模型描述使用严格 JSON，拒绝缺失及格式错误。
static QJsonObject modelObject(const QString &path) {
  QJsonObject object;
  QString error;
  if (!readJsonObject(path, 1024 * 1024, &object, &error))
    throw Error(ExitPackage, "package", error);
  return object;
}

/// @brief 只遍历 ONNX protobuf 的结构字段，跳过大权重字节；外置数据不能逃过模型 hash。
static void validateEmbeddedWeights(const QString &path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) throw Error(ExitPackage, "package", "Cannot inspect ONNX contract");
  enum Kind { Model, Graph, Node, Attribute, Tensor, Sparse, Function };
  const auto invalid = [] { throw Error(ExitPackage, "package", "Invalid or unsupported ONNX protobuf"); };
  const auto number = [&file, &invalid](qint64 end) -> quint64 {
    quint64 result = 0;
    for (int shift = 0; shift < 70; shift += 7) {
      char byte = 0;
      if (file.pos() >= end || !file.getChar(&byte)) invalid();
      const auto value = quint8(byte);
      if (shift == 63 && value > 1) invalid();
      result |= quint64(value & 127) << shift;
      if (!(value & 128)) return result;
    }
    throw Error(ExitPackage, "package", "Invalid ONNX varint");
  };
  std::function<void(Kind, qint64, int)> visit;
  visit = [&](Kind kind, qint64 end, int depth) {
    if (depth > 32) invalid();
    while (file.pos() < end) {
      const quint64 tag = number(end);
      const int field = int(tag >> 3), wire = int(tag & 7);
      if (field <= 0) invalid();
      if (wire == 0) {
        const auto value = number(end);
        if (kind == Tensor && field == 14 && value != 0)
          throw Error(ExitPackage, "package", "External ONNX weights are unsupported; embed all tensors");
        continue;
      }
      qint64 length = 0;
      if (wire == 1)
        length = 8;
      else if (wire == 5)
        length = 4;
      else if (wire == 2) {
        const auto size = number(end);
        if (size > quint64(end - file.pos())) invalid();
        length = qint64(size);
      } else
        invalid();
      if (length > end - file.pos()) invalid();
      const qint64 next = file.pos() + length;
      int child = -1;
      if (wire == 2) {
        if (kind == Tensor && field == 13)
          throw Error(ExitPackage, "package", "External ONNX data is not covered by single-file hash");
        if (kind == Model && field == 7) child = Graph;
        if (kind == Model && field == 25) child = Function;
        if (kind == Graph && field == 1) child = Node;
        if (kind == Graph && field == 5) child = Tensor;
        if (kind == Graph && field == 15) child = Sparse;
        if (kind == Node && field == 5) child = Attribute;
        if (kind == Attribute && (field == 5 || field == 10)) child = Tensor;
        if (kind == Attribute && (field == 6 || field == 11)) child = Graph;
        if (kind == Attribute && (field == 22 || field == 23)) child = Sparse;
        if (kind == Sparse && (field == 1 || field == 2)) child = Tensor;
        if (kind == Function && field == 7) child = Node;
        if (kind == Function && field == 11) child = Attribute;
      }
      if (child >= 0) visit(Kind(child), next, depth + 1);
      if (!file.seek(next)) invalid();
    }
  };
  visit(Model, file.size(), 0);
}

DetectorOnnx::DetectorOnnx(const CasePackage &package) : m_state(std::make_unique<State>()) {
  m_state->package = package;
  m_state->config = package.config["detector"].toObject();
  const QString alias = m_state->config["model"].toString();
  const auto reference = package.manifest["models"].toObject()[alias].toObject();
  const QString modelRoot = QString::fromUtf8(qgetenv("GAME_TEST_MODELS_ROOT"));
  const QString id = reference["id"].toString();
  const QString canonicalRoot = QFileInfo(modelRoot).canonicalFilePath();
  const QString directory = QFileInfo(QDir(modelRoot).filePath(id)).canonicalFilePath();
  if (id.isEmpty() || canonicalRoot.isEmpty() ||
      !directory.startsWith(canonicalRoot + '/', Qt::CaseInsensitive))
    throw Error(ExitPackage, "package", "Model id must resolve inside --models-root");
  m_state->meta = modelObject(QDir(directory).filePath("meta.json"));
  m_state->metadataHash = QString::fromLatin1(
      QCryptographicHash::hash(QJsonDocument(m_state->meta).toJson(QJsonDocument::Compact),
                               QCryptographicHash::Sha256)
          .toHex());
  const auto &meta = m_state->meta;
  const QString model =
      QFileInfo(QDir(directory).filePath(meta["file"].toString("model.onnx"))).canonicalFilePath();
  if (model.isEmpty() || !model.startsWith(directory + '/', Qt::CaseInsensitive))
    throw Error(ExitPackage, "package", "Model file escapes model directory or is missing");
  QFile file(model);
  if (!file.open(QIODevice::ReadOnly)) throw Error(ExitPackage, "package", "Cannot read ONNX model");
  QCryptographicHash hash(QCryptographicHash::Sha256);
  if (!hash.addData(&file)) throw Error(ExitPackage, "package", "Cannot hash ONNX model");
  m_state->hash = QString::fromLatin1(hash.result().toHex());
  if (reference["hash"].toString().toLower() != m_state->hash)
    throw Error(ExitPackage, "package", "Model SHA-256 does not match manifest");
  if (meta["contractVersion"].toInt() != 1 || reference["contractVersion"].toInt() != 1 ||
      meta["inputLayout"] != "NCHW" || meta["inputType"] != "float32" || meta["color"] != "RGB" ||
      meta["normalization"] != "0_1" || meta["letterbox"] != "center_114" ||
      (meta["outputFormat"] != "yolo_v8" && meta["outputFormat"] != "xyxy_score_class"))
    throw Error(ExitPackage, "package", "Unsupported model input/output contract");
  m_state->size = meta["inputSize"].toInt();
  m_state->classes = meta["classes"].toArray();
  m_state->modelVersion = meta["modelVersion"].toString();
  if (m_state->size < 32 || m_state->size > 2048 || m_state->classes.isEmpty() ||
      m_state->classes.size() > 1000 || m_state->modelVersion.isEmpty())
    throw Error(ExitPackage, "package", "Invalid model size, version or classes");
  m_state->tensor.resize(size_t(3) * size_t(m_state->size) * size_t(m_state->size));
  m_state->canvas.create(m_state->size, m_state->size, CV_8UC3);
  QSet<QString> uniqueClasses;
  for (const auto &value : m_state->classes) {
    if (!value.isString() || value.toString().isEmpty() || uniqueClasses.contains(value.toString()))
      throw Error(ExitPackage, "package", "Model classes must contain unique nonempty names");
    uniqueClasses.insert(value.toString());
  }
  if (m_state->config.contains("inputSize") &&
      m_state->config["inputSize"].toInt() != m_state->size)
    throw Error(ExitPackage, "package", "Detector inputSize differs from fixed model contract");
  m_state->ep = m_state->config["ep"].toString("directml");
  if (m_state->ep != "directml" && m_state->ep != "cpu")
    throw Error(ExitPackage, "package", "Supported EP values: directml, cpu (explicit offline baseline)");
  const QString sourceType = package.config["source"].toObject()["type"].toString();
  if (m_state->ep == "cpu" && (sourceType == "window" || sourceType == "adb" || sourceType == "vm"))
    throw Error(ExitEnvironment, "environment", "Live game detector profile requires GPU");

  if (m_state->ep == "directml") {
    const auto adapters = DesktopCapture::adapters();
    const auto selected = m_state->config.value("deviceId");
    const int deviceId = selected.isUndefined() ? 0 : selected.toInt(-1);
    if (deviceId < 0 || deviceId >= adapters.size() ||
        (!selected.isUndefined() && selected.toDouble(-1) != deviceId))
      throw Error(ExitPackage, "package", "Invalid DirectML deviceId");
    m_state->adapter = adapters[deviceId].toObject();
    const QString expected = m_state->config.value("deviceName").toString();
    if (m_state->adapter.value("software").toBool() ||
        (!expected.isEmpty() &&
         !m_state->adapter.value("name").toString().contains(expected, Qt::CaseInsensitive)))
      throw Error(ExitEnvironment, "environment", "DirectML adapter does not match configured GPU");
  }
  validateEmbeddedWeights(model);

  // 显式加载且手动初始化 C API，父进程和 IDE 不因静态初始化加载 ORT。
  const QString runtime = QDir(QCoreApplication::applicationDirPath()).filePath("onnxruntime.dll");
  m_state->library =
      LoadLibraryExW(reinterpret_cast<LPCWSTR>(runtime.utf16()), nullptr,
                     LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
  if (!m_state->library)
    throw Error(ExitEnvironment, "environment", "Cannot load ONNX Runtime/DirectML dependencies");
  using ApiBase = const OrtApiBase *(ORT_API_CALL *)();
  const auto getApi = reinterpret_cast<ApiBase>(GetProcAddress(m_state->library, "OrtGetApiBase"));
  if (!getApi || !getApi()->GetApi(ORT_API_VERSION))
    throw Error(ExitEnvironment, "environment", "ONNX Runtime C API version is unavailable");
  Ort::InitApi(getApi()->GetApi(ORT_API_VERSION));
  m_state->memory =
      std::make_unique<Ort::MemoryInfo>(Ort::MemoryInfo::CreateCpu(OrtArenaAllocator,
                                                                   OrtMemTypeDefault));
  try {
    m_state->environment = std::make_unique<Ort::Env>(ORT_LOGGING_LEVEL_WARNING, "game_automation");
    Ort::SessionOptions options;
    options.DisableMemPattern();
    options.SetExecutionMode(ExecutionMode::ORT_SEQUENTIAL);
    options.SetIntraOpNumThreads(1);
    if (m_state->ep == "directml") {
      const OrtDmlApi *api = nullptr;
      Ort::ThrowOnError(Ort::GetApi().GetExecutionProviderApi(
          "DML", ORT_API_VERSION, reinterpret_cast<const void **>(&api)));
      Ort::ThrowOnError(api->SessionOptionsAppendExecutionProvider_DML(
          options, m_state->config["deviceId"].toInt(0)));
      if (!m_state->config["allowCpuNodes"].toBool(false))
        options.AddConfigEntry("session.disable_cpu_ep_fallback", "1");
    }
    m_state->session = std::make_unique<Ort::Session>(
        *m_state->environment, reinterpret_cast<const wchar_t *>(model.utf16()), options);
    Ort::AllocatorWithDefaultOptions allocator;
    if (m_state->session->GetInputCount() != 1 || m_state->session->GetOutputCount() != 1)
      throw Error(ExitPackage, "package", "Detector contract requires one input and one output");
    m_state->inputName = m_state->session->GetInputNameAllocated(0, allocator).get();
    m_state->outputName = m_state->session->GetOutputNameAllocated(0, allocator).get();
    const auto inputType = m_state->session->GetInputTypeInfo(0);
    const auto inputInfo = inputType.GetTensorTypeAndShapeInfo();
    const auto shape = inputInfo.GetShape();
    if (inputInfo.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT ||
        shape != std::vector<int64_t>{1, 3, m_state->size, m_state->size})
      throw Error(ExitPackage, "package", "Model tensor is not fixed [1,3,inputSize,inputSize] float32");
  } catch (const Ort::Exception &error) {
    throw Error(ExitEnvironment, "environment", QString::fromUtf8(error.what()));
  }
}

void DetectorOnnx::reconfigure(const CasePackage &package) {
  std::lock_guard lock(m_runMutex);
  m_state->package = package;
  m_state->config = package.config.value("detector").toObject();
}

QJsonObject DetectorOnnx::run(const Frame &frame, const QJsonObject &args) {
  std::lock_guard lock(m_runMutex);
  QElapsedTimer total;
  total.start();
  const int size = m_state->size;
  cv::Rect region(0, 0, frame.width, frame.height);
  const QString roiName = args["roi"].toString(m_state->config["roi"].toString());
  if (!roiName.isEmpty()) {
    const auto rois = m_state->package.config["rois"].toObject();
    if (!rois.contains(roiName)) throw Error(ExitScript, "script", "Unknown detection ROI: " + roiName);
    const auto roi = rois[roiName].toObject();
    region = {roi["x"].toInt(), roi["y"].toInt(), roi["w"].toInt(), roi["h"].toInt()};
  }
  if (region.width <= 0 || region.height <= 0 || region.x < 0 || region.y < 0 ||
      region.x + region.width > frame.width || region.y + region.height > frame.height)
    throw Error(ExitPackage, "package", "Detection ROI outside frame");
  const double scale = std::min(double(size) / region.width, double(size) / region.height);
  const int resizedW = std::max(1, int(std::round(region.width * scale)));
  const int resizedH = std::max(1, int(std::round(region.height * scale)));
  const int left = (size - resizedW) / 2;
  const int top = (size - resizedH) / 2;
  cv::Mat source(frame.height, frame.width, CV_8UC4, const_cast<char *>(frame.bgra.constData()));
  // rgb/resized/canvas/tensor 均为 State 内复用缓冲，尺寸一致时 OpenCV 不再分配。
  cv::Mat &rgb = m_state->rgb;
  cv::Mat &resized = m_state->resized;
  cv::Mat &canvas = m_state->canvas;
  cv::cvtColor(source(region), rgb, cv::COLOR_BGRA2RGB);
  cv::resize(rgb, resized, {resizedW, resizedH});
  canvas.setTo(cv::Scalar(114, 114, 114));
  resized.copyTo(canvas(cv::Rect(left, top, resizedW, resizedH)));
  auto &tensor = m_state->tensor;
  for (int row = 0; row < size; ++row) {
    const auto pixels = canvas.ptr<cv::Vec3b>(row);
    for (int col = 0; col < size; ++col)
      for (int channel = 0; channel < 3; ++channel)
        tensor[size_t(channel) * size * size + row * size + col] = pixels[col][channel] / 255.0f;
  }
  const double preprocess = total.nsecsElapsed() / 1e6;
  const std::array<int64_t, 4> shape{1, 3, size, size};
  auto input = Ort::Value::CreateTensor<float>(*m_state->memory, tensor.data(), tensor.size(),
                                               shape.data(), shape.size());
  const char *inputNames[] = {m_state->inputName.c_str()};
  const char *outputNames[] = {m_state->outputName.c_str()};
  QElapsedTimer inference;
  inference.start();
  std::vector<Ort::Value> outputs;
  try {
    outputs =
        m_state->session->Run(Ort::RunOptions{nullptr}, inputNames, &input, 1, outputNames, 1);
  } catch (const Ort::Exception &error) {
    throw Error(ExitInternal, "capability", QString::fromUtf8(error.what()));
  }
  const double inferMs = inference.nsecsElapsed() / 1e6;
  const auto outputInfo = outputs[0].GetTensorTypeAndShapeInfo();
  const auto outputShape = outputInfo.GetShape();
  if (outputInfo.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT ||
      outputShape.size() != 3 || outputShape[0] != 1)
    throw Error(ExitPackage, "package", "Unsupported detector output tensor");
  const float *data = outputs[0].GetTensorData<float>();
  const bool yolo = m_state->meta["outputFormat"] == "yolo_v8";
  const int classes = int(m_state->classes.size());
  if ((yolo && outputShape[1] != classes + 4) || (!yolo && outputShape[2] != 6))
    throw Error(ExitPackage, "package", "Detector output dimensions disagree with classes/format");
  const int count = int(yolo ? outputShape[2] : outputShape[1]);
  if (count < 0 || count > 100000) throw Error(ExitPackage, "package", "Detector output count exceeds quota");
  const double conf = args["conf"].toDouble(m_state->config["conf"].toDouble(0.5));
  const double iou = args["iou"].toDouble(m_state->config["iou"].toDouble(0.45));
  if (!std::isfinite(conf) || !std::isfinite(iou) || conf < 0 || conf > 1 || iou < 0 || iou > 1)
    throw Error(ExitScript, "script", "conf/iou must be within 0..1");
  // 调用参数显式覆盖包默认值；空数组表示取消类别过滤。
  const auto selection =
      args.contains("classes") ? args.value("classes") : m_state->config.value("classes");
  const auto invalidClasses = [&args](const QString &message) {
    const bool supplied = args.contains("classes");
    throw Error(supplied ? ExitScript : ExitPackage, supplied ? "script" : "package", message);
  };
  QSet<QString> wanted;
  if (!selection.isUndefined()) {
    if (selection.isString())
      wanted.insert(selection.toString());
    else if (selection.isArray()) {
      for (const auto &value : selection.toArray()) {
        if (!value.isString()) invalidClasses("classes must contain class names");
        wanted.insert(value.toString());
      }
    } else
      invalidClasses("classes must be a name or array of names");
    for (const auto &name : wanted)
      if (!m_state->classes.contains(name)) invalidClasses("Unknown detector class: " + name);
  }
  const double minimum = m_state->config["minBoxPx"].toDouble(0);
  if (!std::isfinite(minimum) || minimum < 0)
    throw Error(ExitScript, "script", "minBoxPx must be nonnegative");
  const int maxCount = std::clamp(args["maxCount"].toInt(50), 1, 50);
  QJsonArray selectedClasses;
  for (const auto &name : m_state->classes)
    if (wanted.isEmpty() || wanted.contains(name.toString())) selectedClasses.append(name);
  const QString profile = m_state->package.config.value("profile").toString();
  const auto profileSettings =
      m_state->package.config.value("profiles").toObject().value(profile).toObject();
  const QJsonObject roi =
      roiName.isEmpty() ? QJsonObject{{"mode", "fullFrame"}}
                        : QJsonObject{{"mode", "named"}, {"name", roiName},   {"x", region.x},
                                      {"y", region.y},   {"w", region.width}, {"h", region.height}};
  // 保存真正进入推理与后处理的配置，不仅保存原始 case 中可能被覆盖的默认值。
  const QJsonObject effectiveConfig{
      {"schemaVersion", 1},
      {"implementationVersion", 1},
      {"profile", QJsonObject{{"name", profile},
                              {"guards", m_state->package.manifest.value("guards").toObject()},
                              {"uiScale", profileSettings.value("uiScale").toDouble(1)}}},
      {"roi", roi},
      {"preprocess", QJsonObject{{"inputLayout", "NCHW"},
                                 {"inputType", "float32"},
                                 {"color", "RGB"},
                                 {"normalization", "0_1"},
                                 {"letterbox", "center_114"},
                                 {"inputSize", size}}},
      {"decoder",
       QJsonObject{{"format", m_state->meta.value("outputFormat")}, {"nms", "classwise_greedy"}}},
      {"confidence", conf},
      {"nmsIou", iou},
      {"minBoxPx", minimum},
      {"classes", selectedClasses},
      {"maxDetections", maxCount}};
  struct Candidate {
    cv::Rect2d box;
    int category;
    double score;
  };
  std::vector<Candidate> candidates;
  for (int index = 0; index < count; ++index) {
    int category = 0;
    double score = -1;
    double x1 = 0, y1 = 0, x2 = 0, y2 = 0;
    if (yolo) {
      for (int label = 0; label < classes; ++label) {
        const double value = data[(label + 4) * count + index];
        if (value > score) {
          score = value;
          category = label;
        }
      }
      const double cx = data[index], cy = data[count + index];
      const double width = data[2 * count + index], height = data[3 * count + index];
      x1 = cx - width / 2;
      y1 = cy - height / 2;
      x2 = cx + width / 2;
      y2 = cy + height / 2;
    } else {
      x1 = data[index * 6];
      y1 = data[index * 6 + 1];
      x2 = data[index * 6 + 2];
      y2 = data[index * 6 + 3];
      score = data[index * 6 + 4];
      const double classValue = data[index * 6 + 5];
      if (!std::isfinite(classValue) || classValue < 0 || classValue >= classes ||
          std::floor(classValue) != classValue)
        continue;
      category = int(classValue);
    }
    if (!std::isfinite(score) || score < conf || category < 0 || category >= classes ||
        (!wanted.isEmpty() && !wanted.contains(m_state->classes[category].toString())) ||
        !std::isfinite(x1 + y1 + x2 + y2))
      continue;
    // 使用实际整数 resize 尺寸反变换，避免非整数 letterbox 带来的边缘误差。
    x1 = std::clamp((x1 - left) * region.width / resizedW, 0.0, double(region.width));
    x2 = std::clamp((x2 - left) * region.width / resizedW, 0.0, double(region.width));
    y1 = std::clamp((y1 - top) * region.height / resizedH, 0.0, double(region.height));
    y2 = std::clamp((y2 - top) * region.height / resizedH, 0.0, double(region.height));
    if (x2 <= x1 || y2 <= y1) continue;
    if (std::min(x2 - x1, y2 - y1) < minimum) continue;
    candidates.push_back({{x1 + region.x, y1 + region.y, x2 - x1, y2 - y1}, category, score});
  }
  std::stable_sort(candidates.begin(), candidates.end(),
                   [](const auto &a, const auto &b) { return a.score > b.score; });
  if (candidates.size() > 5000) candidates.resize(5000);
  std::vector<Candidate> kept;
  QJsonArray items;
  for (const auto &candidate : candidates) {
    bool suppressed = false;
    for (const auto &previous : kept) {
      const double intersection = (candidate.box & previous.box).area();
      if (candidate.category == previous.category &&
          intersection / (candidate.box.area() + previous.box.area() - intersection) > iou) {
        suppressed = true;
        break;
      }
    }
    if (suppressed) continue;
    kept.push_back(candidate);
    items.append(QJsonObject{{"cls", m_state->classes[candidate.category]},
                             {"classId", candidate.category},
                             {"x", candidate.box.x},
                             {"y", candidate.box.y},
                             {"w", candidate.box.width},
                             {"h", candidate.box.height},
                             {"conf", candidate.score}});
    if (int(kept.size()) == maxCount) break;
  }
  return {{"items", items},
          {"frameWidth", frame.width},
          {"frameHeight", frame.height},
          {"classes", m_state->classes},
          {"modelVersion", m_state->modelVersion},
          {"modelHash", m_state->hash},
          {"modelMetadataHash", m_state->metadataHash},
          {"effectiveConfig", effectiveConfig},
          {"ep", m_state->ep},
          {"device", m_state->adapter},
          {"inputSize", size},
          {"preprocessMs", preprocess},
          {"inferMs", inferMs},
          {"costMs", total.nsecsElapsed() / 1e6}};
}

DetectorOnnx::~DetectorOnnx() = default;
}  // namespace GameTest
