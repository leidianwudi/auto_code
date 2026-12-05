/**
 * @file aui_icon.cpp
 * @brief 图标绘制工具类实现
 */

#include "aui_icon.h"

#include <QAction>
#include <QFont>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPolygonF>
#include <QtMath>

#include "aui_style.h"

void AuiIcon::applyIcon(QAction *action, const QString &name) {
  if (!action || name.isEmpty()) return;
  action->setProperty("auiActionIcon", name);
  action->setIconVisibleInMenu(true);
  auto refresh = [action]() {
    const QString name = action->property("auiActionIcon").toString();
    action->setIcon(name == "about" ? createAboutIcon() : createIcon(name));
  };
  refresh();
  // 动作可同时存在于多个菜单；每个动作只绑定一次，销毁时由 Qt 自动断开连接。
  if (action->property("auiActionIconBound").toBool()) return;
  action->setProperty("auiActionIconBound", true);
  QObject::connect(&SettingStore::ins(), &SettingStore::themeChanged, action, refresh);
  QObject::connect(&SettingStore::ins(), &SettingStore::colorsChanged, action, refresh);
}

QIcon AuiIcon::createIcon(const QString &name) {
  QIcon icon;
  for (bool active : {false, true}) {
    for (int size : {16, 18, 20, 24, 32, 36, 40, 48}) {
      QPixmap pixmap(size, size);
      pixmap.fill(Qt::transparent);
      QPainter p(&pixmap);
      p.setRenderHint(QPainter::Antialiasing);
      p.scale(size / 20.0, size / 20.0);
      const QColor color = active ? QColor("#3182ce") : AuiStyle::textColor();
      p.setPen(QPen(color, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
      p.setBrush(Qt::NoBrush);
      if (name == "help" || name == "about") {
        p.drawEllipse(QRectF(2, 2, 16, 16));
        if (name == "about") {
          p.drawPoint(QPointF(10, 6));
          p.drawLine(QPointF(10, 9), QPointF(10, 14));
        } else {
          QPainterPath question;
          question.moveTo(7, 7);
          question.cubicTo(7, 3, 14, 3, 13, 8);
          question.cubicTo(13, 10, 10, 10, 10, 12);
          p.drawPath(question);
          p.drawPoint(QPointF(10, 15));
        }
      } else if (name == "pin") {
        p.translate(10, 10);
        if (!active) p.rotate(35);
        p.setBrush(active ? QBrush(color) : QBrush(Qt::NoBrush));
        p.drawPolygon(QPolygonF{QPointF(-3, -7), QPointF(3, -7), QPointF(2, -1), QPointF(5, 2),
                                QPointF(-5, 2), QPointF(-2, -1)});
        p.drawLine(QPointF(0, 2), QPointF(0, 8));
      } else if (name == "navigation" || name == "properties" || name == "split") {
        p.drawRoundedRect(QRectF(2.5, 3, 15, 14), 1, 1);
        const qreal x = name == "split" ? 10 : name == "navigation" ? 7 : 13;
        p.drawLine(QPointF(x, 3), QPointF(x, 17));
        if (active) p.fillRect(QRectF(name == "navigation" ? 3.5 : 14, 4, 3, 12), color);
      } else if (name == "focus") {
        for (int i = 0; i < 4; ++i) {
          p.save();
          p.translate(10, 10);
          p.rotate(i * 90);
          const qreal edge = active ? 4 : 7;
          const qreal end = active ? 8 : 3;
          p.drawPolyline(
              QPolygonF{QPointF(-end, -edge), QPointF(-edge, -edge), QPointF(-edge, -end)});
          p.restore();
        }
      } else if (name == "sync" || name == "refresh") {
        p.drawArc(QRectF(3, 3, 14, 14), 30 * 16, 140 * 16);
        p.drawArc(QRectF(3, 3, 14, 14), 210 * 16, 140 * 16);
        p.drawPolyline(QPolygonF{QPointF(14, 2), QPointF(17, 6), QPointF(12, 6)});
        p.drawPolyline(QPolygonF{QPointF(6, 18), QPointF(3, 14), QPointF(8, 14)});
      } else if (name == "account") {
        p.drawEllipse(QRectF(7, 2.5, 6, 6));
        if (active) p.setBrush(color);
        p.drawRoundedRect(QRectF(3.5, 11, 13, 6.5), 3, 3);
      } else if (name == "bold" || name == "italic" || name == "underline") {
        QFont font("Segoe UI");
        font.setPixelSize(20);
        font.setBold(name == "bold");
        font.setItalic(name == "italic");
        // 按实际字形边界归一化，与线形图标保持相同视觉高度，不受字体行高留白影响。
        QPainterPath glyph;
        glyph.addText(QPointF(0, 0), font, name == "bold" ? "B" : name == "italic" ? "I" : "U");
        const QRectF bounds = glyph.boundingRect();
        const qreal height = name == "underline" ? 12.0 : name == "bold" ? 16.0 : 14.0;
        const qreal scale = height / qMax(1.0, bounds.height());
        p.save();
        p.translate(10, name == "underline" ? 9 : 10);
        p.scale(scale, scale);
        p.translate(-bounds.center());
        p.fillPath(glyph, color);
        p.restore();
        if (name == "underline") p.drawLine(QPointF(5, 17), QPointF(15, 17));
      } else if (name == "highlight") {
        p.drawPolygon(QPolygonF{QPointF(5, 11), QPointF(12, 3), QPointF(17, 7), QPointF(10, 15)});
        p.drawLine(QPointF(5, 11), QPointF(4, 15));
        p.setPen(QPen(active ? QColor("#e5a800") : color, 3));
        p.drawLine(QPointF(3, 18), QPointF(16, 18));
      } else if (name == "list" || name == "numbered") {
        for (int y : {5, 10, 15}) {
          if (name == "numbered") {
            QFont font("Segoe UI");
            font.setPixelSize(6);
            p.setFont(font);
            p.drawText(QRectF(1, y - 4, 4, 7), Qt::AlignCenter, QString::number(y / 5));
          } else
            p.drawEllipse(QPointF(3, y), 0.7, 0.7);
          p.drawLine(QPointF(7, y), QPointF(17, y));
        }
      } else if (name == "insert" || name == "new") {
        if (name == "insert") p.drawRoundedRect(QRectF(2.5, 2.5, 15, 15), 1.5, 1.5);
        p.drawLine(QPointF(10, 5), QPointF(10, 15));
        p.drawLine(QPointF(5, 10), QPointF(15, 10));
      } else if (name == "note" || name == "template" || name == "paragraph" || name == "heading" ||
                 name == "quote" || name == "code") {
        p.drawPolyline(QPolygonF{QPointF(12, 2), QPointF(4, 2), QPointF(4, 18), QPointF(16, 18),
                                 QPointF(16, 6), QPointF(12, 2), QPointF(12, 6), QPointF(16, 6)});
        if (name == "code") {
          p.drawPolyline(QPolygonF{QPointF(8, 9), QPointF(6, 11), QPointF(8, 13)});
          p.drawPolyline(QPolygonF{QPointF(12, 9), QPointF(14, 11), QPointF(12, 13)});
        } else if (name == "heading") {
          p.drawLine(QPointF(7, 9), QPointF(7, 15));
          p.drawLine(QPointF(13, 9), QPointF(13, 15));
          p.drawLine(QPointF(7, 12), QPointF(13, 12));
        } else if (name == "quote") {
          p.setBrush(color);
          p.drawRect(QRectF(6.5, 9, 2, 3));
          p.drawRect(QRectF(11.5, 9, 2, 3));
          p.drawLine(QPointF(8.5, 12), QPointF(7, 14));
          p.drawLine(QPointF(13.5, 12), QPointF(12, 14));
        } else {
          for (int y : {9, 12, 15}) p.drawLine(QPointF(7, y), QPointF(13, y));
        }
        if (name == "template") {
          p.setBrush(color);
          p.drawEllipse(QPointF(15, 16), 3, 3);
        }
      } else if (name == "book" || name == "notebook") {
        p.drawRoundedRect(QRectF(3, 2, 14, 16), 1.5, 1.5);
        p.drawLine(QPointF(6, 2), QPointF(6, 18));
        if (name == "book") {
          p.drawPolyline(QPolygonF{QPointF(11, 2), QPointF(11, 9), QPointF(13, 7), QPointF(15, 9),
                                   QPointF(15, 2)});
        } else {
          for (int y : {6, 10, 14}) p.drawLine(QPointF(1, y), QPointF(4, y));
          p.drawLine(QPointF(9, 7), QPointF(14, 7));
        }
      } else if (name == "folder" || name == "backup") {
        p.drawPolygon(QPolygonF{QPointF(2, 5), QPointF(8, 5), QPointF(10, 7), QPointF(18, 7),
                                QPointF(17, 17), QPointF(2, 17)});
        p.drawLine(QPointF(2, 9), QPointF(17, 9));
        if (name == "backup") {
          p.drawPolyline(QPolygonF{QPointF(8, 13), QPointF(10, 11), QPointF(12, 13)});
          p.drawLine(QPointF(10, 11), QPointF(10, 16));
        }
      } else if (name == "save") {
        p.drawPolygon(QPolygonF{QPointF(3, 2), QPointF(14, 2), QPointF(17, 5), QPointF(17, 18),
                                QPointF(3, 18)});
        p.drawRect(QRectF(6, 2, 7, 5));
        p.drawRect(QRectF(6, 11, 8, 7));
      } else if (name == "copy" || name == "paste" || name == "select-all") {
        if (name == "copy") {
          p.drawRoundedRect(QRectF(2, 2, 11, 12), 1, 1);
          p.setBrush(AuiStyle::background());
          p.drawRoundedRect(QRectF(7, 6, 11, 12), 1, 1);
        } else if (name == "paste") {
          p.drawRoundedRect(QRectF(4, 4, 12, 14), 1, 1);
          p.drawRoundedRect(QRectF(7, 2, 6, 4), 1, 1);
          for (int y : {10, 14}) p.drawLine(QPointF(7, y), QPointF(13, y));
        } else {
          p.setPen(QPen(color, 1.3, Qt::DashLine));
          p.drawRect(QRectF(2, 2, 16, 16));
          p.setPen(QPen(color, 1.5));
          for (int y : {6, 10, 14}) p.drawLine(QPointF(6, y), QPointF(14, y));
        }
      } else if (name == "star") {
        QPolygonF star;
        for (int i = 0; i < 10; ++i) {
          const qreal angle = qDegreesToRadians(-90.0 + i * 36);
          const qreal radius = i % 2 ? 3.7 : 8;
          star << QPointF(10 + qCos(angle) * radius, 10 + qSin(angle) * radius);
        }
        if (active) p.setBrush(color);
        p.drawPolygon(star);
      } else if (name == "delete") {
        p.drawPolyline(QPolygonF{QPointF(4, 6), QPointF(5, 18), QPointF(15, 18), QPointF(16, 6)});
        p.drawLine(QPointF(2, 5), QPointF(18, 5));
        p.drawPolyline(QPolygonF{QPointF(7, 5), QPointF(7, 2), QPointF(13, 2), QPointF(13, 5)});
        p.drawLine(QPointF(8, 9), QPointF(8, 14));
        p.drawLine(QPointF(12, 9), QPointF(12, 14));
      } else if (name == "restore" || name == "history") {
        p.drawArc(QRectF(3, 3, 14, 14), 35 * 16, 290 * 16);
        if (name == "restore") {
          p.drawPolyline(QPolygonF{QPointF(1, 4), QPointF(3, 8), QPointF(7, 6)});
          p.drawPolyline(QPolygonF{QPointF(7, 10), QPointF(10, 13), QPointF(14, 8)});
        } else {
          p.drawLine(QPointF(10, 6), QPointF(10, 10));
          p.drawLine(QPointF(10, 10), QPointF(13, 12));
        }
      } else if (name == "tag" || name == "tags") {
        if (active) p.setBrush(color);
        p.drawPolygon(QPolygonF{QPointF(2, 2), QPointF(10, 2), QPointF(18, 10), QPointF(10, 18),
                                QPointF(2, 10)});
        p.setBrush(active ? AuiStyle::background() : color);
        p.drawEllipse(QPointF(6, 6), 1, 1);
      } else if (name == "edit") {
        p.drawPolygon(QPolygonF{QPointF(3, 13), QPointF(13, 3), QPointF(17, 7), QPointF(7, 17),
                                QPointF(2, 18)});
        p.drawLine(QPointF(11, 5), QPointF(15, 9));
      } else if (name == "check" || name == "todo") {
        if (name == "todo") p.drawRoundedRect(QRectF(2, 2, 16, 16), 1, 1);
        p.drawPolyline(QPolygonF{QPointF(5, 10), QPointF(9, 14), QPointF(15, 6)});
      } else if (name == "import" || name == "export" || name == "download") {
        if (name == "export") {
          p.translate(10, 9);
          p.rotate(180);
          p.translate(-10, -9);
        }
        p.drawLine(QPointF(10, 2), QPointF(10, 13));
        p.drawPolyline(QPolygonF{QPointF(6, 9), QPointF(10, 13), QPointF(14, 9)});
        p.drawPolyline(QPolygonF{QPointF(3, 13), QPointF(3, 18), QPointF(17, 18), QPointF(17, 13)});
      } else if (name == "attachment" || name == "link") {
        if (name == "attachment") {
          QPainterPath path;
          path.moveTo(7, 10);
          path.lineTo(12, 5);
          path.cubicTo(15, 2, 19, 6, 16, 9);
          path.lineTo(8, 17);
          path.cubicTo(4, 21, -1, 15, 3, 11);
          path.lineTo(11, 3);
          p.drawPath(path);
        } else {
          p.translate(10, 10);
          p.rotate(-40);
          p.drawRoundedRect(QRectF(-8, -3, 9, 6), 3, 3);
          p.drawRoundedRect(QRectF(-1, -3, 9, 6), 3, 3);
        }
      } else if (name == "table" || name == "format") {
        p.drawRoundedRect(QRectF(2, 3, 16, 14), 1, 1);
        p.drawLine(QPointF(2, 7), QPointF(18, 7));
        if (name == "table") {
          p.drawLine(QPointF(2, 12), QPointF(18, 12));
          for (int x : {7, 12}) p.drawLine(QPointF(x, 7), QPointF(x, 17));
        } else if (active)
          p.fillRect(QRectF(3, 4, 14, 2), color);
      } else if (name == "undo" || name == "redo") {
        if (name == "redo") {
          p.translate(20, 0);
          p.scale(-1, 1);
        }
        QPainterPath path;
        path.moveTo(4, 7);
        path.cubicTo(18, 1, 22, 18, 9, 16);
        p.drawPath(path);
        p.drawPolyline(QPolygonF{QPointF(8, 3), QPointF(3, 7), QPointF(8, 11)});
      } else if (name == "cut") {
        p.drawEllipse(QPointF(5, 15), 3, 3);
        p.drawEllipse(QPointF(15, 15), 3, 3);
        p.drawLine(QPointF(7, 13), QPointF(16, 2));
        p.drawLine(QPointF(13, 13), QPointF(4, 2));
      } else if (name == "lock") {
        p.drawRoundedRect(QRectF(4, 9, 12, 9), 1, 1);
        p.drawArc(QRectF(6, 2, 8, 12), 0, 180 * 16);
        p.drawLine(QPointF(6, 8), QPointF(6, 9));
        p.drawLine(QPointF(14, 8), QPointF(14, 9));
        p.drawLine(QPointF(10, 12), QPointF(10, 15));
      } else if (name == "devices") {
        p.drawRoundedRect(QRectF(1, 3, 13, 10), 1, 1);
        p.drawLine(QPointF(7, 13), QPointF(7, 17));
        p.drawLine(QPointF(4, 17), QPointF(10, 17));
        p.setBrush(AuiStyle::background());
        p.drawRoundedRect(QRectF(12, 8, 7, 10), 1, 1);
      } else if (name == "conflict") {
        p.drawPolygon(QPolygonF{QPointF(10, 2), QPointF(19, 18), QPointF(1, 18)});
        p.drawLine(QPointF(10, 7), QPointF(10, 12));
        p.drawPoint(QPointF(10, 15));
      } else if (name == "storage") {
        p.drawRoundedRect(QRectF(2, 3, 16, 14), 2, 2);
        p.drawLine(QPointF(2, 12), QPointF(18, 12));
        p.drawPoint(QPointF(14, 15));
      } else if (name == "logout" || name == "exit") {
        p.drawPolyline(QPolygonF{QPointF(9, 3), QPointF(3, 3), QPointF(3, 17), QPointF(9, 17)});
        p.drawLine(QPointF(8, 10), QPointF(18, 10));
        p.drawPolyline(QPolygonF{QPointF(14, 6), QPointF(18, 10), QPointF(14, 14)});
      } else if (name == "theme") {
        p.drawEllipse(QRectF(3, 3, 14, 14));
        p.setBrush(color);
        p.drawPie(QRectF(3, 3, 14, 14), 90 * 16, 180 * 16);
      } else if (name == "zoom-in" || name == "zoom-out" || name == "search") {
        p.drawEllipse(QRectF(2, 2, 11, 11));
        p.drawLine(QPointF(12, 12), QPointF(18, 18));
        p.drawLine(QPointF(5, 7.5), QPointF(10, 7.5));
        if (name == "zoom-in") p.drawLine(QPointF(7.5, 5), QPointF(7.5, 10));
      } else if (name == "play") {
        p.setBrush(color);
        p.drawPolygon(QPolygonF() << QPointF(6, 4) << QPointF(16, 10) << QPointF(6, 16));
      } else if (name == "stop") {
        p.setBrush(color);
        p.drawRoundedRect(QRectF(5, 5, 10, 10), 1.5, 1.5);
      } else if (name == "step") {
        p.setBrush(color);
        p.drawPolygon(QPolygonF() << QPointF(4, 4) << QPointF(13, 10) << QPointF(4, 16));
        p.drawLine(QPointF(16, 4), QPointF(16, 16));
      } else if (name == "close") {
        p.drawLine(QPointF(5, 5), QPointF(15, 15));
        p.drawLine(QPointF(15, 5), QPointF(5, 15));
      } else if (name == "menu") {
        for (int y : {5, 10, 15}) p.drawLine(QPointF(3, y), QPointF(17, y));
      } else if (name == "settings") {
        paintProjectGear(&p, QPointF(10, 10));
      } else {
        p.setBrush(color);
        for (int x : {4, 10, 16}) p.drawEllipse(QPointF(x, 10), 1, 1);
      }
      p.end();
      icon.addPixmap(pixmap, QIcon::Normal, active ? QIcon::On : QIcon::Off);
    }
  }
  return icon;
}

/// 极坐标取点（角度制；齿轮轮廓顶点计算用）
static QPointF gearPolarPt(const QPointF &c, qreal deg, qreal r) {
  const qreal rad = qDegreesToRadians(deg);
  return QPointF(c.x() + r * qCos(rad), c.y() + r * qSin(rad));
}

/// 文件夹图标主描边色（createFolderIcon 与项目齿轮共用，保证颜色一致）
static QColor folderStrokeColor() {
  const bool dark = (SettingStore::ins().theme() == SettingStore::ThemeDark);
  return dark ? QColor(0xe8, 0xe8, 0xe8) : QColor(0x2b, 0x2b, 0x2b);
}

// ════════════════════════════════════════════════════════════
//  项目齿轮（VSCode 设置齿轮风格）
// ════════════════════════════════════════════════════════════

void AuiIcon::paintProjectGear(QPainter *painter, const QPointF &center) {
  constexpr int kTeeth = 6;            // 齿数
  constexpr qreal kTipR = 7.5;         // 齿顶半径（外径 15px，与 16px 文件夹/菜单图标视觉宽度一致）
  constexpr qreal kRootR = 5.2;        // 齿根半径（齿高 2.3，圆润厚重）
  constexpr qreal kTipHalfDeg = 12.0;  // 齿顶半角（齿顶弧占 24°，齿谷 36°）
  constexpr qreal kHoleR = 2.6;        // 中心孔半径
  constexpr qreal kGearWidth = 1.1;    // 齿轮笔宽

  painter->save();
  painter->setRenderHint(QPainter::Antialiasing, true);
  QPen pen(folderStrokeColor(), kGearWidth);  // 笔宽
  pen.setJoinStyle(Qt::RoundJoin);            // 齿尖/齿根圆角过渡，接近 VSCode 观感
  painter->setPen(pen);
  painter->setBrush(Qt::NoBrush);

  // 齿轮轮廓：齿顶圆弧 + 径向齿侧 + 齿谷圆弧交替（弧线按 4° 细分成短线段）
  QPolygonF gear;
  const qreal step = 360.0 / kTeeth;
  for (int i = 0; i < kTeeth; ++i) {
    const qreal a = i * step;
    for (qreal t = -kTipHalfDeg; t <= kTipHalfDeg; t += 4.0)
      gear << gearPolarPt(center, a + t, kTipR);  // 齿顶弧
    for (qreal t = kTipHalfDeg; t <= step - kTipHalfDeg; t += 4.0)
      gear << gearPolarPt(center, a + t, kRootR);  // 齿谷弧（齿侧由相邻点连线形成）
  }
  painter->drawPolygon(gear);                    // NoBrush → 只描边 = 空心
  painter->drawEllipse(center, kHoleR, kHoleR);  // 中心孔（空心）
  painter->restore();
}

// ════════════════════════════════════════════════════════════
//  构建按钮图标
// ════════════════════════════════════════════════════════════

QIcon AuiIcon::createBuildIcon(int size) {
  QPixmap px(size, size);
  px.fill(Qt::transparent);
  QPainter p(&px);
  p.setRenderHint(QPainter::Antialiasing);

  // 绘制三角形（接近铺满，仅留 1px 边距）
  p.setPen(Qt::NoPen);
  p.setBrush(AuiStyle::compileButtonColor());
  const double half = size * 0.5;
  QPolygonF tri;
  tri << QPointF(1.0, 1.0) << QPointF(size - 1.0, half) << QPointF(1.0, size - 1.0);
  p.drawPolygon(tri);
  p.end();
  return QIcon(px);
}

// ════════════════════════════════════════════════════════════
//  下拉框向下箭头图标
// ════════════════════════════════════════════════════════════

QIcon AuiIcon::createComboBoxDownArrow(int size) {
  // 使用 16x16 尺寸，内部绘制 10x6 的三角形
  QPixmap px(size, size);
  px.fill(Qt::transparent);
  QPainter p(&px);
  p.setRenderHint(QPainter::Antialiasing);
  p.setPen(Qt::NoPen);
  p.setBrush(AuiStyle::textColor());

  // 居中绘制倒三角，宽 10px、高 6px
  const double cx = size * 0.5;
  const double triW = 10.0;
  const double triH = 6.0;
  QPolygonF tri;
  tri << QPointF(cx - triW / 2.0, (size - triH) / 2.0)
      << QPointF(cx + triW / 2.0, (size - triH) / 2.0) << QPointF(cx, (size + triH) / 2.0);
  p.drawPolygon(tri);
  p.end();
  return QIcon(px);
}

// ════════════════════════════════════════════════════════════
//  全部折叠图标（VSCode 风格：顶部横线 + 向上箭头）
// ════════════════════════════════════════════════════════════

QIcon AuiIcon::createCollapseAllIcon(int size) {
  // 2x 超采样绘制再缩放，边缘更清晰
  const int s = qMax(8, size * 2);
  QPixmap pm(s, s);
  pm.fill(Qt::transparent);
  QPainter p(&pm);
  p.setRenderHint(QPainter::Antialiasing);
  QPen pen(AuiStyle::textColor(), 1.6 * 2.0);
  pen.setCapStyle(Qt::RoundCap);
  pen.setJoinStyle(Qt::RoundJoin);
  p.setPen(pen);
  p.setBrush(Qt::NoBrush);

  const double u = 2.0;  // 缩放因子（s/size）
  // 顶部横线
  p.drawLine(QPointF(3.0 * u, 3.5 * u), QPointF(13.0 * u, 3.5 * u));
  // 向上箭头（折叠 → 全部收起）
  QPainterPath path;
  path.moveTo(4.0 * u, 11.5 * u);
  path.lineTo(8.0 * u, 7.5 * u);
  path.lineTo(12.0 * u, 11.5 * u);
  p.drawPath(path);
  p.end();
  return QIcon(pm);
}

// ════════════════════════════════════════════════════════════
//  帮助图标（圆圈 + 问号）
// ════════════════════════════════════════════════════════════

QIcon AuiIcon::createHelpIcon(int size) {
  // 2x 超采样绘制再缩放，边缘更清晰
  const int s = qMax(8, size * 2);
  QPixmap pm(s, s);
  pm.fill(Qt::transparent);
  QPainter p(&pm);
  p.setRenderHint(QPainter::Antialiasing);

  const double u = 2.0;  // 缩放因子（s/size），16px 逻辑坐标系
  const QColor color = AuiStyle::textColor();

  // 圆圈（描边空心，与文件夹图标风格一致）
  p.setPen(QPen(color, 1.3 * u));
  p.setBrush(Qt::NoBrush);
  p.drawEllipse(QPointF(8.0 * u, 8.0 * u), 6.1 * u, 6.1 * u);

  // 问号（加粗文字，居中于圆心）
  QFont f = p.font();
  f.setBold(true);
  f.setPixelSize(qMax(6, qRound(9.5 * u)));
  p.setFont(f);
  p.setPen(QPen(color, 1.0));
  p.drawText(QRectF(0, 0, 16.0 * u, 16.0 * u), Qt::AlignCenter, QStringLiteral("?"));
  p.end();
  return QIcon(pm);
}

QIcon AuiIcon::createAboutIcon(int size) {
  // 2x 超采样绘制再缩放，边缘更清晰
  const int s = qMax(8, size * 2);
  QPixmap pm(s, s);
  pm.fill(Qt::transparent);
  QPainter p(&pm);
  p.setRenderHint(QPainter::Antialiasing);

  const double u = 2.0;  // 缩放因子（s/size），16px 逻辑坐标系
  const QColor color = AuiStyle::textColor();

  // 圆圈（与帮助图标同风格）
  p.setPen(QPen(color, 1.3 * u, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  p.setBrush(Qt::NoBrush);
  p.drawEllipse(QPointF(8.0 * u, 8.0 * u), 6.1 * u, 6.1 * u);

  // 感叹号：圆点 + 竖线，与 EasyBook 的关于标识一致
  p.setPen(QPen(color, 2.0 * u, Qt::SolidLine, Qt::RoundCap));
  p.drawPoint(QPointF(8.0 * u, 5.0 * u));
  p.setPen(QPen(color, 1.5 * u, Qt::SolidLine, Qt::RoundCap));
  p.drawLine(QPointF(8.0 * u, 7.4 * u), QPointF(8.0 * u, 10.8 * u));
  p.end();
  return QIcon(pm);
}

// ════════════════════════════════════════════════════════════
//  文件类型图标（ac / json / tpl）
// ════════════════════════════════════════════════════════════

QIcon AuiIcon::createFileTypeIcon(const QString &suffix, int size) {
  // 2x 超采样绘制再缩放，边缘更清晰
  const int s = qMax(8, size * 2);
  QPixmap pm(s, s);
  pm.fill(Qt::transparent);
  QPainter p(&pm);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.scale(2.0, 2.0);  // 以 size 为逻辑坐标绘制

  const bool dark = (SettingStore::ins().theme() == SettingStore::ThemeDark);
  const qreal w = size;

  // 无底框：除 jsontable 外均为纯文字标识——ac 蓝色「A」/ json 琥珀「J」/
  // jsonvue 琥珀「V」/ jsonsource 琥珀「S」/ jsonupload 紫色「U」/
  // jsontable 手绘迷你表格图形（青色，与 .ac 的字母「A」形色双重区分）/
  // acproj 紫色「P」/ tpl 绿色「T」，颜色随主题明暗调整
  QColor accent;
  QString glyph;
  int pixelSize;
  const QString suf = suffix.toLower();
  if (suf == QStringLiteral("ac")) {
    accent = dark ? QColor(0x4f, 0x9c, 0xf9) : QColor(0x2b, 0x6d, 0xe0);
    glyph = QStringLiteral("A");
    pixelSize = qMax(8, qRound(size * 0.78));
  } else if (suf == QStringLiteral("json")) {
    accent = dark ? QColor(0xe3, 0xa5, 0x18) : QColor(0xb5, 0x7e, 0x00);
    glyph = QStringLiteral("J");
    pixelSize = qMax(8, qRound(size * 0.78));
  } else if (suf == QStringLiteral("jsonvue")) {
    accent = dark ? QColor(0xe3, 0xa5, 0x18) : QColor(0xb5, 0x7e, 0x00);
    glyph = QStringLiteral("V");
    pixelSize = qMax(8, qRound(size * 0.78));
  } else if (suf == QStringLiteral("jsonsource")) {
    accent = dark ? QColor(0xe3, 0xa5, 0x18) : QColor(0xb5, 0x7e, 0x00);
    glyph = QStringLiteral("S");
    pixelSize = qMax(8, qRound(size * 0.78));
  } else if (suf == QStringLiteral("jsonupload")) {
    accent = dark ? QColor(0xb0, 0x7f, 0xe8) : QColor(0x7a, 0x4f, 0xc0);
    glyph = QStringLiteral("U");
    pixelSize = qMax(8, qRound(size * 0.78));
  } else if (suf == QStringLiteral("jsontable")) {
    accent = dark ? QColor(0x64, 0xd8, 0xcb) : QColor(0x00, 0x89, 0x7b);
    glyph.clear();  // 置空标记走下方手绘表格图形分支
    pixelSize = 0;
  } else if (suf == QStringLiteral("acproj")) {
    accent = dark ? QColor(0x9b, 0x8c, 0xf0) : QColor(0x5b, 0x4f, 0xc4);
    glyph = QStringLiteral("P");
    pixelSize = qMax(8, qRound(size * 0.78));
  } else {  // tpl 及未知后缀
    accent = dark ? QColor(0x4c, 0xb0, 0x5e) : QColor(0x2f, 0x8a, 0x44);
    glyph = QStringLiteral("T");
    pixelSize = qMax(8, qRound(size * 0.78));
  }

  if (glyph.isEmpty()) {
    // jsontable：手绘迷你表格图形（圆角外框 + 表头横线 + 表体竖线），
    // 与七个字母图标形色双重区分；线宽与帮助图标一致（1.3 逻辑像素）
    p.setPen(QPen(accent, 1.3));
    p.setBrush(Qt::NoBrush);
    const qreal side = w - 7.0;
    const QRectF r((w - side) / 2.0, (w - side) / 2.0, side, side);
    p.drawRoundedRect(r, 1.5, 1.5);
    const qreal headY = r.top() + r.height() * 0.32;
    p.drawLine(QPointF(r.left(), headY), QPointF(r.right(), headY));
    p.drawLine(QPointF(r.center().x(), headY), QPointF(r.center().x(), r.bottom()));
  } else {
    QFont f;
    f.setFamily(QStringLiteral("Segoe UI"));
    f.setBold(true);
    f.setPixelSize(pixelSize);
    p.setFont(f);
    p.setPen(accent);
    p.drawText(QRectF(0.0, 0.0, w, w), Qt::AlignCenter, glyph);
  }

  p.end();
  return QIcon(pm);
}

// ════════════════════════════════════════════════════════════
//  文件夹图标（展开 / 收起）
// ════════════════════════════════════════════════════════════

QIcon AuiIcon::createFolderIcon(bool open, int size) {
  // 2x 超采样绘制再缩放，边缘更清晰
  const int s = qMax(8, size * 2);
  QPixmap pm(s, s);
  pm.fill(Qt::transparent);
  QPainter p(&pm);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.scale(2.0, 2.0);

  const bool dark = (SettingStore::ins().theme() == SettingStore::ThemeDark);

  // 空心描边文件夹：仅画轮廓不填充（内部透出背景），主题感知配色。
  // 收起 = 带顶标签的矩形外框；展开 = 同款外框 + 内部梯形前板（开口文件夹）
  const QColor stroke = folderStrokeColor();  // 主描边（前板）
  const QColor strokeDim =
      dark ? QColor(0xa8, 0xa8, 0xa8) : QColor(0x6e, 0x6e, 0x6e);  // 次要描边（背板）
  const qreal pw = 1.2;
  p.setBrush(Qt::NoBrush);

  // 外框：带顶标签的矩形（标签与左壁齐平，右上收窄后接主体顶边），直角无圆角
  QPainterPath frame;
  frame.moveTo(2.2, 3.4);    // 标签左上角
  frame.lineTo(6.8, 3.4);    // 标签顶边
  frame.lineTo(8.4, 5.2);    // 标签右侧斜边
  frame.lineTo(13.6, 5.2);   // 主体顶边
  frame.lineTo(13.6, 12.9);  // 右壁
  frame.lineTo(2.2, 12.9);   // 底边
  frame.lineTo(2.2, 3.4);    // 左壁（含标签左侧，齐平）
  frame.closeSubpath();

  if (!open) {
    // 收起：仅外框，空心矩形 + 顶标签
    p.setPen(QPen(stroke, pw, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawPath(frame);
  } else {
    // 展开：外框（背板）+ 内部平行四边形前板。
    // 背板先画，但以前板区域为裁剪排除被前板遮挡的部分（只画可见处）；
    // 前板最后画，其主色描边覆盖裁剪边界的残边，形成正确的前后遮挡关系。
    QPainterPath front;      // 前板：平行四边形，底边与后板底边等宽，两侧边由底部向上向右倾斜
    front.moveTo(3, 12.9);   // 左下角（与后板底边左端对齐）
    front.lineTo(13, 12.9);  // 右下角（与后板底边右端对齐，底边等宽）
    front.lineTo(16, 8.2);   // 右上角（右斜边，向上向右倾斜）
    front.lineTo(6, 8.2);    // 左上角（顶边）
    front.closeSubpath();

    QPainterPath backVisible;  // 背板可见区域 = 整幅画布 - 前板区域
    backVisible.addRect(QRectF(-1.0, -1.0, 18.0, 18.0));
    backVisible = backVisible.subtracted(front);

    p.save();
    p.setClipPath(backVisible);
    p.setPen(QPen(strokeDim, pw, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawPath(frame);
    p.restore();

    p.setPen(QPen(stroke, pw, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawPath(front);
  }

  p.end();
  return QIcon(pm);
}
