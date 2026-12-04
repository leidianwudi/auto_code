#include "api_contract.h"

#include <QMap>

#include "game_api.h"
#include "game_automation/runner/game_types.h"

namespace GameTest {
QStringList backendCapabilities(const QJsonObject &source) {
  const QString type = source["type"].toString();
  QStringList caps;
  if (type != "none") caps << "capture";
#ifdef GAME_WITH_VISION
  caps << "template" << "detect";
#endif
  if (type == "adb") caps << "key.tap" << "mouse.tap";
  if (type == "window")
    caps << "key.tap" << "key.hold" << "mouse.tap" << "mouse.hold" << "mouse.relative";
  if (type == "vm") {
    const auto vm = source["vm"].toObject();
    if (!vm["inputCommand"].toArray().isEmpty())
      caps << "key.tap" << "key.hold" << "mouse.tap" << "mouse.hold" << "mouse.relative";
    else if (vm["provider"] == "virtualbox")
      caps << "key.tap" << "key.hold";
  }
  return caps;
}

void preflightCapabilities(const CasePackage &package, bool imageOverride) {
  const auto required = package.manifest["requiredCapabilities"];
  if (!required.isUndefined() && !required.isArray())
    throw Error(ExitPackage, "package", "requiredCapabilities must be an array");
  const auto caps = backendCapabilities(imageOverride ? QJsonObject{{"type", "image"}}
                                                      : package.config["source"].toObject());
  for (const auto &value : required.toArray())
    if (!value.isString() || !caps.contains(value.toString()))
      throw Error(ExitPackage, "capability",
                  "Backend lacks required capability: " + value.toString());
}

QJsonArray gameApiDescriptors() {
  const QMap<QString, QStringList> parameters{
      {"step", {"name:string", "state:begin|end"}},
      {"echo", {"...:any"}},
      {"findTemplate", {"name:string", "roi?:string", "threshold?:number"}},
      {"findAll", {"name:string", "roi?:string", "threshold?:number"}},
      {"detect", {"roi?:string", "classes?:string[]", "conf?:number", "iou?:number"}},
      {"detectCached", {"roi?:string", "classes?:string[]", "conf?:number", "iou?:number"}},
      {"waitFor",
       {"name:string", "timeoutMs:integer", "intervalMs?:integer=50", "stableFrames?:integer=1",
        "state?:present|absent"}},
      {"waitForDetection",
       {"timeoutMs:integer", "classes?:string[]", "minCount?:integer=1", "intervalMs?:integer=50",
        "stableFrames?:integer=1", "state?:present|absent"}},
      {"key", {"code:string", "holdMs?:integer=40 (held backends only)"}},
      {"keyDown", {"code:string"}},
      {"keyUp", {"code:string"}},
      {"click", {"x:integer", "y:integer", "button?:string=left", "holdMs?:integer"}},
      {"clickOn",
       {"name:string", "roi?:string", "threshold?:number", "button?:string", "holdMs?:integer"}},
      {"mouseMoveRel", {"dx:integer", "dy:integer"}},
      {"sleep", {"ms:integer"}},
      {"log", {"text:string"}},
      {"saveEvidence", {"tag?:string"}},
      {"assert", {"condition:boolean", "message?:string"}},
      {"assertFound", {"name:string", "roi?:string", "threshold?:number"}}};
  const QMap<QString, QString> returns{
      {"now", "{ms:number}"},
      {"params", "case.params object"},
      {"metrics", "process metrics object"},
      {"echo", "input object"},
      {"capture", "frame descriptor"},
      {"windowInfo", "source geometry"},
      {"findTemplate", "{found:boolean,frameId,conf,x,y,w,h,...}"},
      {"findAll", "{found:boolean,items:array,...}"},
      {"detect", "{items:array,frameId,...}"},
      {"detectCached", "{items:array,frameId,...}"},
      {"waitFor", "{matched:boolean,timedOut:boolean,stableFrames,elapsedMs,found,...}"},
      {"waitForDetection", "{matched:boolean,timedOut:boolean,stableFrames,elapsedMs,items,...}"},
      {"saveEvidence", "{path:string}"},
      {"step", "{ok:true}|{costMs:number}"},
      {"assertFound", "template result; sticky assertion failure on missing"}};
  QJsonArray result;
  for (const auto &name : gameFunctions())
    result.append(QJsonObject{
        {"name", name},
        {"parameters", QJsonArray::fromStringList(parameters.value(name))},
        {"returns", returns.value(name, "{ok:boolean,...}")},
        {"completion",
         "synchronous; waits are cancellable; input completes when backend command returns"}});
  return result;
}
}  // namespace GameTest
