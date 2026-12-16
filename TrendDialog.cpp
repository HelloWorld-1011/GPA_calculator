#include "TrendDialog.h"

#include <QPainter>
#include <QPainterPath>
#include <QMouseEvent>
#include <QCheckBox>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QDialogButtonBox>
#include <QPixmap>
#include <QIcon>
#include <QtMath>
#include <algorithm>
#include <cmath>

namespace {

// 配色方案：蓝色系对应左轴（GPA），橙色系对应右轴（加权均分）
const QColor kTermGpaColor  (0x25, 0x63, 0xEB);   // #2563EB 皇家蓝（实线+实心圆）
const QColor kCumGpaColor   (0x02, 0x84, 0xC7);   // #0284C7 天青蓝（虚线+空心圆）
const QColor kTermScoreColor(0xEA, 0x58, 0x0C);   // #EA580C 活力橙（实线+实心方块）
const QColor kCumScoreColor (0xD9, 0x77, 0x06);   // #D97706 琥珀橙（虚线+空心方块）

// 生成图例复选框左侧的线型+节点图标
QIcon makeLegendIcon(const QColor &color, bool dashed, bool square, bool hollow)
{
    const int w = 30, h = 16;
    QPixmap pix(w, h);
    pix.fill(Qt::transparent);

    QPainter p(&pix);
    p.setRenderHint(QPainter::Antialiasing, true);

    QPen pen(color, 2.2);
    if (dashed)
        pen.setStyle(Qt::DashLine);
    p.setPen(pen);
    p.drawLine(QPointF(1, h / 2.0), QPointF(w - 1, h / 2.0));

    // 中间绘制节点符号
    const QPointF c(w / 2.0, h / 2.0);
    p.setPen(QPen(color, 1.8));
    p.setBrush(hollow ? QBrush(Qt::white) : QBrush(color));
    if (square) {
        const double r = 3.6;
        p.drawRect(QRectF(c.x() - r, c.y() - r, r * 2, r * 2));
    } else {
        const double r = 3.8;
        p.drawEllipse(c, r, r);
    }
    return QIcon(pix);
}

// 计算整齐的坐标轴上下界（固定 divisions 等分，使左右双轴共用同一组水平网格线）
void computeNiceAxis(double dataMin, double dataMax,
                     double hardMin, double hardMax,
                     int divisions,
                     const QVector<double> &steps,
                     double snapUnit,
                     double &outMin, double &outMax)
{
    if (dataMin > dataMax) {
        outMin = hardMin;
        outMax = hardMax;
        return;
    }

    for (double step : steps) {
        const double span = step * divisions;
        if (span < (dataMax - dataMin))
            continue;

        const double mid = 0.5 * (dataMin + dataMax);
        const double unit = (snapUnit > 0.0) ? std::min(snapUnit, step) : step;
        double candMin = std::floor((mid - 0.5 * span) / unit + 0.5) * unit;

        if (candMin < hardMin)
            candMin = hardMin;
        double candMax = candMin + span;
        if (candMax > hardMax) {
            candMax = hardMax;
            candMin = std::max(hardMin, candMax - span);
        }

        // 保证上下各留约 10% 余量（触及物理边界 0 / 4.0 / 100 时允许贴边）
        const double pad = 0.10 * span;
        const bool okLow  = (dataMin >= candMin + pad - 1e-9) || (qFuzzyCompare(candMin + 1.0, hardMin + 1.0) && dataMin >= candMin - 1e-9);
        const bool okHigh = (dataMax <= candMax - pad + 1e-9) || (qFuzzyCompare(candMax + 1.0, hardMax + 1.0) && dataMax <= candMax + 1e-9);

        if (okLow && okHigh) {
            outMin = candMin;
            outMax = candMax;
            return;
        }
    }

    outMin = hardMin;
    outMax = hardMax;
}

} // namespace

// ======================== TrendChartWidget ========================

TrendChartWidget::TrendChartWidget(const QVector<TrendPoint> &pts,
                                   bool isEnglish,
                                   QWidget *parent)
    : QWidget(parent), points(pts), english(isEnglish)
{
    setMinimumSize(680, 400);
    setMouseTracking(true);
}

void TrendChartWidget::setShowTermGpa(bool on)     { showTermGpa = on;     update(); }
void TrendChartWidget::setShowCumGpa(bool on)      { showCumGpa = on;      update(); }
void TrendChartWidget::setShowTermScore(bool on)   { showTermScore = on;   update(); }
void TrendChartWidget::setShowCumScore(bool on)    { showCumScore = on;    update(); }
void TrendChartWidget::setShowValueLabels(bool on) { showValueLabels = on; update(); }

QRectF TrendChartWidget::plotArea() const
{
    const double left   = 68.0;
    const double right  = 68.0;
    const double top    = 38.0;
    const double bottom = 58.0;
    return QRectF(left, top,
                  std::max(80.0, width() - left - right),
                  std::max(80.0, height() - top - bottom));
}

double TrendChartWidget::indexToX(int i, const QRectF &plot) const
{
    if (points.size() <= 1)
        return plot.center().x();
    // 左右各留少量内边距，避免首尾节点贴在纵轴上
    const double pad = std::min(36.0, plot.width() * 0.06);
    const double usable = std::max(10.0, plot.width() - 2.0 * pad);
    return plot.left() + pad + usable * i / double(points.size() - 1);
}

void TrendChartWidget::mouseMoveEvent(QMouseEvent *event)
{
    if (points.isEmpty()) {
        if (hoverIndex != -1) { hoverIndex = -1; update(); }
        return;
    }

    const QRectF plot = plotArea();
    const QPointF pos = event->position();
    int best = -1;

    if (plot.adjusted(-28, -20, 28, 36).contains(pos)) {
        double bestDist = 1e9;
        for (int i = 0; i < points.size(); ++i) {
            double d = std::abs(pos.x() - indexToX(i, plot));
            if (d < bestDist) {
                bestDist = d;
                best = i;
            }
        }
        const double maxSnap = (points.size() <= 1)
            ? 80.0
            : std::max(40.0, (plot.width() / points.size()) * 0.6);
        if (bestDist > maxSnap)
            best = -1;
    }

    if (best != hoverIndex) {
        hoverIndex = best;
        update();
    }
}

void TrendChartWidget::leaveEvent(QEvent *)
{
    if (hoverIndex != -1) {
        hoverIndex = -1;
        update();
    }
}

void TrendChartWidget::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);

    // 白色圆角画布底色
    const QRectF cardRect = QRectF(rect()).adjusted(1, 1, -1, -1);
    p.setPen(QPen(QColor(0xE2, 0xE8, 0xF0), 1.0));
    p.setBrush(Qt::white);
    p.drawRoundedRect(cardRect, 8, 8);

    if (points.isEmpty()) {
        p.setPen(QColor(0x64, 0x74, 0x8B));
        QFont f = font();
        f.setPointSize(11);
        p.setFont(f);
        p.drawText(rect(), Qt::AlignCenter,
                   L("暂无可绘制的百分制课程数据\n请先在各学期中输入有效学分与成绩",
                     "No graded course data to plot yet.\nPlease enter valid credits and scores first."));
        return;
    }

    const bool anyGpa   = showTermGpa || showCumGpa;
    const bool anyScore = showTermScore || showCumScore;
    if (!anyGpa && !anyScore) {
        p.setPen(QColor(0x64, 0x74, 0x8B));
        QFont f = font();
        f.setPointSize(11);
        p.setFont(f);
        p.drawText(rect(), Qt::AlignCenter,
                   L("请在上方至少勾选一条曲线", "Please check at least one series above."));
        return;
    }

    const QRectF plot = plotArea();
    const int kDivisions = 5;

    // 1. 计算左右纵轴范围
    double gpaDataMin = 1e9, gpaDataMax = -1e9;
    double scoreDataMin = 1e9, scoreDataMax = -1e9;
    for (const TrendPoint &pt : points) {
        if (showTermGpa)   { gpaDataMin = std::min(gpaDataMin, pt.termGpa);     gpaDataMax = std::max(gpaDataMax, pt.termGpa); }
        if (showCumGpa)    { gpaDataMin = std::min(gpaDataMin, pt.cumGpa);      gpaDataMax = std::max(gpaDataMax, pt.cumGpa); }
        if (showTermScore) { scoreDataMin = std::min(scoreDataMin, pt.termScore); scoreDataMax = std::max(scoreDataMax, pt.termScore); }
        if (showCumScore)  { scoreDataMin = std::min(scoreDataMin, pt.cumScore);  scoreDataMax = std::max(scoreDataMax, pt.cumScore); }
    }

    double gpaMin = 0.0, gpaMax = 4.0;
    if (anyGpa) {
        computeNiceAxis(gpaDataMin, gpaDataMax, 0.0, 4.0, kDivisions,
                        {0.02, 0.04, 0.05, 0.10, 0.15, 0.20, 0.25, 0.40, 0.50, 0.80},
                        0.05, gpaMin, gpaMax);
    }

    double scoreMin = 60.0, scoreMax = 100.0;
    if (anyScore) {
        computeNiceAxis(scoreDataMin, scoreDataMax, 0.0, 100.0, kDivisions,
                        {0.5, 1.0, 2.0, 3.0, 4.0, 5.0, 8.0, 10.0, 15.0, 20.0},
                        0.5, scoreMin, scoreMax);
    }

    auto gpaToY = [&](double v) {
        double t = (gpaMax > gpaMin) ? (v - gpaMin) / (gpaMax - gpaMin) : 0.5;
        return plot.bottom() - t * plot.height();
    };
    auto scoreToY = [&](double v) {
        double t = (scoreMax > scoreMin) ? (v - scoreMin) / (scoreMax - scoreMin) : 0.5;
        return plot.bottom() - t * plot.height();
    };

    // 2. 绘制背景网格与左右纵轴刻度
    QFont axisFont = font();
    axisFont.setPointSize(9);
    p.setFont(axisFont);

    const double gpaStep = (gpaMax - gpaMin) / kDivisions;
    const int gpaDecimals = (gpaStep < 0.095) ? 3 : 2;
    const double scoreStep = (scoreMax - scoreMin) / kDivisions;
    const int scoreDecimals = (std::abs(scoreStep - std::round(scoreStep)) > 1e-4) ? 1 : 0;

    for (int i = 0; i <= kDivisions; ++i) {
        const double ratio = double(i) / kDivisions;
        const double y = plot.bottom() - ratio * plot.height();

        // 水平网格线
        p.setPen(QPen(i == 0 ? QColor(0x94, 0xA3, 0xB8) : QColor(0xE2, 0xE8, 0xF0),
                      i == 0 ? 1.2 : 1.0,
                      i == 0 ? Qt::SolidLine : Qt::DashLine));
        p.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));

        // 左轴刻度（GPA）
        if (anyGpa) {
            const double val = gpaMin + ratio * (gpaMax - gpaMin);
            p.setPen(QColor(0x1E, 0x40, 0xAF));
            QRectF lRect(4, y - 10, plot.left() - 10, 20);
            p.drawText(lRect, Qt::AlignRight | Qt::AlignVCenter,
                       QString::number(val, 'f', gpaDecimals));
        }

        // 右轴刻度（加权均分）
        if (anyScore) {
            const double val = scoreMin + ratio * (scoreMax - scoreMin);
            p.setPen(QColor(0x9A, 0x34, 0x12));
            QRectF rRect(plot.right() + 8, y - 10, width() - plot.right() - 12, 20);
            p.drawText(rRect, Qt::AlignLeft | Qt::AlignVCenter,
                       QString::number(val, 'f', scoreDecimals));
        }
    }

    // 左右纵轴边线与轴标题
    p.setPen(QPen(QColor(0xCB, 0xD5, 0xE1), 1.0));
    p.drawLine(QPointF(plot.left(), plot.top()), QPointF(plot.left(), plot.bottom()));
    p.drawLine(QPointF(plot.right(), plot.top()), QPointF(plot.right(), plot.bottom()));

    QFont titleFont = axisFont;
    titleFont.setBold(true);
    p.setFont(titleFont);
    if (anyGpa) {
        p.setPen(QColor(0x1E, 0x40, 0xAF));
        p.drawText(QRectF(10, 8, 160, 22), Qt::AlignLeft | Qt::AlignVCenter,
                   L("GPA（左轴）", "GPA (Left Axis)"));
    }
    if (anyScore) {
        p.setPen(QColor(0x9A, 0x34, 0x12));
        p.drawText(QRectF(width() - 200, 8, 190, 22), Qt::AlignRight | Qt::AlignVCenter,
                   L("加权均分（右轴）", "Weighted Avg (Right Axis)"));
    }

    // 3. 绘制 X 轴刻度与学期标签
    const int n = points.size();
    const double colWidth = (n > 1)
        ? std::max(48.0, (indexToX(1, plot) - indexToX(0, plot)) * 0.96)
        : 160.0;

    QFont xFont = axisFont;
    if (colWidth < 78.0)
        xFont.setPointSize(8);
    p.setFont(xFont);

    // 若学期非常多导致列宽过窄，自动按步长抽样显示 X 轴文字（悬停仍可看任意学期）
    const int labelStride = (colWidth < 52.0) ? std::max(1, int(std::ceil(56.0 / colWidth))) : 1;

    for (int i = 0; i < n; ++i) {
        const double x = indexToX(i, plot);

        // 悬停高亮竖线
        if (i == hoverIndex) {
            p.setPen(QPen(QColor(0x64, 0x74, 0x8B, 140), 1.2, Qt::DashLine));
            p.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
        }

        // X 轴短刻度
        p.setPen(QPen(QColor(0x94, 0xA3, 0xB8), 1.0));
        p.drawLine(QPointF(x, plot.bottom()), QPointF(x, plot.bottom() + 4));

        if (i % labelStride == 0 || i == n - 1 || i == hoverIndex) {
            p.setPen(i == hoverIndex ? QColor(0x0F, 0x17, 0x2A) : QColor(0x47, 0x55, 0x69));
            QFont curFont = xFont;
            if (i == hoverIndex)
                curFont.setBold(true);
            p.setFont(curFont);

            const double boxW = std::max(colWidth * labelStride, 90.0);
            QRectF xRect(x - boxW / 2.0, plot.bottom() + 6, boxW, 44);
            p.drawText(xRect, Qt::AlignHCenter | Qt::AlignTop, points[i].axisLabel);
        }
    }

    // 4. 绘制四条折线（先画累计虚线，再画单学期实线，层次更清晰）
    auto drawSeriesLine = [&](auto valueGetter, auto yMapper, const QColor &color, bool dashed, double widthPx) {
        if (n < 2)
            return;
        QPainterPath path;
        for (int i = 0; i < n; ++i) {
            QPointF pt(indexToX(i, plot), yMapper(valueGetter(points[i])));
            if (i == 0) path.moveTo(pt);
            else        path.lineTo(pt);
        }
        QPen pen(color, widthPx, dashed ? Qt::DashLine : Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        p.drawPath(path);
    };

    if (showCumGpa)
        drawSeriesLine([](const TrendPoint &pt) { return pt.cumGpa; }, gpaToY, kCumGpaColor, true, 2.0);
    if (showCumScore)
        drawSeriesLine([](const TrendPoint &pt) { return pt.cumScore; }, scoreToY, kCumScoreColor, true, 2.0);
    if (showTermGpa)
        drawSeriesLine([](const TrendPoint &pt) { return pt.termGpa; }, gpaToY, kTermGpaColor, false, 2.5);
    if (showTermScore)
        drawSeriesLine([](const TrendPoint &pt) { return pt.termScore; }, scoreToY, kTermScoreColor, false, 2.5);

    // 5. 绘制数据点标记
    auto drawMarkers = [&](auto valueGetter, auto yMapper, const QColor &color, bool square, bool hollow) {
        for (int i = 0; i < n; ++i) {
            const QPointF c(indexToX(i, plot), yMapper(valueGetter(points[i])));
            const bool hovered = (i == hoverIndex);
            const double r = hovered ? 5.6 : 4.2;

            if (hovered) {
                QColor halo = color;
                halo.setAlpha(45);
                p.setPen(Qt::NoPen);
                p.setBrush(halo);
                p.drawEllipse(c, r + 4.0, r + 4.0);
            }

            p.setPen(QPen(hollow ? color : Qt::white, hollow ? 2.0 : 1.5));
            p.setBrush(hollow ? QBrush(Qt::white) : QBrush(color));
            if (square)
                p.drawRect(QRectF(c.x() - r, c.y() - r, r * 2.0, r * 2.0));
            else
                p.drawEllipse(c, r, r);
        }
    };

    if (showCumGpa)
        drawMarkers([](const TrendPoint &pt) { return pt.cumGpa; }, gpaToY, kCumGpaColor, false, true);
    if (showCumScore)
        drawMarkers([](const TrendPoint &pt) { return pt.cumScore; }, scoreToY, kCumScoreColor, true, true);
    if (showTermGpa)
        drawMarkers([](const TrendPoint &pt) { return pt.termGpa; }, gpaToY, kTermGpaColor, false, false);
    if (showTermScore)
        drawMarkers([](const TrendPoint &pt) { return pt.termScore; }, scoreToY, kTermScoreColor, true, false);

    // 6. 绘制节点数值标注（自动错开同列重合标签）
    if (showValueLabels) {
        QFont valFont = font();
        valFont.setPointSize(8);
        valFont.setBold(true);
        p.setFont(valFont);
        const QFontMetricsF fm(valFont);

        struct LabelItem {
            double anchorY;
            double drawY;
            QString text;
            QColor color;
        };

        for (int i = 0; i < n; ++i) {
            const TrendPoint &pt = points[i];
            const double x = indexToX(i, plot);
            QVector<LabelItem> items;

            if (showTermGpa) {
                double y = gpaToY(pt.termGpa);
                items.push_back({y, y - 13.0, QString::number(pt.termGpa, 'f', 3), kTermGpaColor});
            }
            // 若同列累计 GPA 与单学期 GPA 数值完全相同（如第1学期），且单学期 GPA 已显示，则不重复标注相同数字
            if (showCumGpa && (!showTermGpa || std::abs(pt.cumGpa - pt.termGpa) >= 0.0005)) {
                double y = gpaToY(pt.cumGpa);
                items.push_back({y, y - 13.0, QString::number(pt.cumGpa, 'f', 3), kCumGpaColor});
            }
            if (showTermScore) {
                double y = scoreToY(pt.termScore);
                items.push_back({y, y + 14.0, QString::number(pt.termScore, 'f', 2), kTermScoreColor});
            }
            if (showCumScore && (!showTermScore || std::abs(pt.cumScore - pt.termScore) >= 0.005)) {
                double y = scoreToY(pt.cumScore);
                items.push_back({y, y + 14.0, QString::number(pt.cumScore, 'f', 2), kCumScoreColor});
            }

            if (items.isEmpty())
                continue;

            // 按初始 Y 排序并推开重叠的数值标签
            std::sort(items.begin(), items.end(), [](const LabelItem &a, const LabelItem &b) {
                return a.drawY < b.drawY;
            });
            const double minGap = fm.height() + 1.0;
            for (int pass = 0; pass < 3; ++pass) {
                for (int k = 1; k < items.size(); ++k) {
                    double overlap = minGap - (items[k].drawY - items[k - 1].drawY);
                    if (overlap > 0) {
                        items[k - 1].drawY -= overlap * 0.5;
                        items[k].drawY     += overlap * 0.5;
                    }
                }
            }

            for (const LabelItem &it : items) {
                const double tw = fm.horizontalAdvance(it.text) + 6.0;
                const double th = fm.height();
                const double cy = std::clamp(it.drawY, 18.0, plot.bottom() - 8.0);
                QRectF bg(x - tw / 2.0, cy - th / 2.0, tw, th);

                p.setPen(Qt::NoPen);
                p.setBrush(QColor(255, 255, 255, 215));
                p.drawRoundedRect(bg, 3, 3);

                p.setPen(it.color);
                p.drawText(bg, Qt::AlignCenter, it.text);
            }
        }
    }

    // 7. 绘制鼠标悬停详情浮窗
    if (hoverIndex >= 0 && hoverIndex < n) {
        const TrendPoint &pt = points[hoverIndex];
        const double hx = indexToX(hoverIndex, plot);

        QFont cardTitleFont = font();
        cardTitleFont.setPointSize(9);
        cardTitleFont.setBold(true);

        QFont cardBodyFont = font();
        cardBodyFont.setPointSize(9);

        const QFontMetricsF fmTitle(cardTitleFont);
        const QFontMetricsF fmBody(cardBodyFont);

        const QString lineGpa = L("单学期 GPA：%1   |   累计 GPA：%2",
                                  "Term GPA: %1   |   Cum. GPA: %2")
                                    .arg(pt.termGpa, 0, 'f', 3)
                                    .arg(pt.cumGpa, 0, 'f', 3);
        const QString lineScore = L("单学期均分：%1   |   累计均分：%2",
                                    "Term Avg: %1   |   Cum. Avg: %2")
                                      .arg(pt.termScore, 0, 'f', 2)
                                      .arg(pt.cumScore, 0, 'f', 2);
        const QString lineCredit = qFuzzyCompare(pt.termCredit, pt.gpaCredit)
            ? L("本期学分：%1", "Term Credits: %1").arg(pt.termCredit, 0, 'g', -1)
            : L("本期学分：%1（计绩点：%2）", "Term Credits: %1 (GPA Credits: %2)")
                  .arg(pt.termCredit, 0, 'g', -1)
                  .arg(pt.gpaCredit, 0, 'g', -1);

        double maxTextW = fmTitle.horizontalAdvance(pt.fullTitle);
        maxTextW = std::max(maxTextW, fmBody.horizontalAdvance(lineGpa));
        maxTextW = std::max(maxTextW, fmBody.horizontalAdvance(lineScore));
        maxTextW = std::max(maxTextW, fmBody.horizontalAdvance(lineCredit));

        const double padX = 12.0, padY = 9.0, lineGap = 4.0;
        const double rowH = fmBody.height();
        const double titleH = fmTitle.height();
        const double cardW = maxTextW + padX * 2.0;
        const double cardH = padY * 2.0 + titleH + rowH * 3 + lineGap * 3;

        // 自动决定浮窗放在竖线右侧还是左侧，并避开当前节点密集区
        double cardX = hx + 16.0;
        if (cardX + cardW > plot.right() - 4.0)
            cardX = hx - 16.0 - cardW;
        cardX = std::clamp(cardX, plot.left() + 4.0, std::max(plot.left() + 4.0, plot.right() - cardW - 4.0));

        double avgPointY = plot.center().y();
        int cnt = 0;
        double sumY = 0.0;
        if (showTermGpa)   { sumY += gpaToY(pt.termGpa);     ++cnt; }
        if (showCumGpa)    { sumY += gpaToY(pt.cumGpa);      ++cnt; }
        if (showTermScore) { sumY += scoreToY(pt.termScore); ++cnt; }
        if (showCumScore)  { sumY += scoreToY(pt.cumScore);  ++cnt; }
        if (cnt > 0) avgPointY = sumY / cnt;

        const double cardY = (avgPointY < plot.center().y())
            ? std::max(plot.top() + 6.0, plot.bottom() - cardH - 10.0)
            : (plot.top() + 8.0);

        QRectF card(cardX, cardY, cardW, cardH);

        // 轻微阴影
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(15, 23, 42, 24));
        p.drawRoundedRect(card.translated(2, 3), 7, 7);

        // 卡片主体
        p.setPen(QPen(QColor(0xCB, 0xD5, 0xE1), 1.0));
        p.setBrush(QColor(255, 255, 255, 246));
        p.drawRoundedRect(card, 7, 7);

        double curY = card.top() + padY;
        p.setFont(cardTitleFont);
        p.setPen(QColor(0x0F, 0x17, 0x2A));
        p.drawText(QRectF(card.left() + padX, curY, maxTextW, titleH),
                   Qt::AlignLeft | Qt::AlignVCenter, pt.fullTitle);
        curY += titleH + lineGap;

        p.setFont(cardBodyFont);
        p.setPen(kTermGpaColor);
        p.drawText(QRectF(card.left() + padX, curY, maxTextW, rowH),
                   Qt::AlignLeft | Qt::AlignVCenter, lineGpa);
        curY += rowH + lineGap;

        p.setPen(kTermScoreColor);
        p.drawText(QRectF(card.left() + padX, curY, maxTextW, rowH),
                   Qt::AlignLeft | Qt::AlignVCenter, lineScore);
        curY += rowH + lineGap;

        p.setPen(QColor(0x47, 0x55, 0x69));
        p.drawText(QRectF(card.left() + padX, curY, maxTextW, rowH),
                   Qt::AlignLeft | Qt::AlignVCenter, lineCredit);
    }
}

// ======================== TrendDialog ========================

TrendDialog::TrendDialog(const QVector<TrendPoint> &points,
                         bool isEnglish,
                         QWidget *parent)
    : QDialog(parent), english(isEnglish)
{
    setWindowFlag(Qt::WindowMinimizeButtonHint, true);
    setWindowFlag(Qt::WindowMaximizeButtonHint, true);
    setWindowTitle(L("绩点 / 加权均分变化趋势", "GPA & Weighted Average Trend"));
    resize(820, 540);

    auto *noteLabel = new QLabel(
        L("说明：同一学年的第3学期（小学期）已与第2学期合并计算；鼠标移至节点可查看详细数据。",
          "Note: Term 3 (Summer) is merged with Term 2 of the same academic year. Hover over points for details."),
        this);
    noteLabel->setStyleSheet("color: #475569;");
    noteLabel->setWordWrap(true);

    // 顶部图例与开关栏
    auto *cbTermGpa   = new QCheckBox(L("单学期 GPA", "Term GPA"), this);
    auto *cbCumGpa    = new QCheckBox(L("累计 GPA", "Cum. GPA"), this);
    auto *cbTermScore = new QCheckBox(L("单学期加权均分", "Term Weighted Avg"), this);
    auto *cbCumScore  = new QCheckBox(L("累计加权均分", "Cum. Weighted Avg"), this);
    auto *cbValues    = new QCheckBox(L("显示数值", "Show Values"), this);

    cbTermGpa->setIcon(makeLegendIcon(kTermGpaColor, false, false, false));
    cbCumGpa->setIcon(makeLegendIcon(kCumGpaColor, true, false, true));
    cbTermScore->setIcon(makeLegendIcon(kTermScoreColor, false, true, false));
    cbCumScore->setIcon(makeLegendIcon(kCumScoreColor, true, true, true));

    const QSize iconSz(30, 16);
    for (QCheckBox *cb : {cbTermGpa, cbCumGpa, cbTermScore, cbCumScore}) {
        cb->setIconSize(iconSz);
        cb->setChecked(true);
    }
    cbValues->setChecked(true);

    auto *legendLayout = new QHBoxLayout;
    legendLayout->setSpacing(14);
    legendLayout->addWidget(cbTermGpa);
    legendLayout->addWidget(cbCumGpa);
    legendLayout->addWidget(cbTermScore);
    legendLayout->addWidget(cbCumScore);
    legendLayout->addStretch(1);
    legendLayout->addWidget(cbValues);

    chartWidget = new TrendChartWidget(points, english, this);

    connect(cbTermGpa,   &QCheckBox::toggled, chartWidget, &TrendChartWidget::setShowTermGpa);
    connect(cbCumGpa,    &QCheckBox::toggled, chartWidget, &TrendChartWidget::setShowCumGpa);
    connect(cbTermScore, &QCheckBox::toggled, chartWidget, &TrendChartWidget::setShowTermScore);
    connect(cbCumScore,  &QCheckBox::toggled, chartWidget, &TrendChartWidget::setShowCumScore);
    connect(cbValues,    &QCheckBox::toggled, chartWidget, &TrendChartWidget::setShowValueLabels);

    auto *closeBtn = new QPushButton(L("关闭", "Close"), this);
    connect(closeBtn, &QPushButton::clicked, this, &QDialog::accept);
    auto *bottomLayout = new QHBoxLayout;
    bottomLayout->addStretch(1);
    bottomLayout->addWidget(closeBtn);

    auto *mainLayout = new QVBoxLayout(this);
    mainLayout->addWidget(noteLabel);
    mainLayout->addLayout(legendLayout);
    mainLayout->addWidget(chartWidget, 1);
    mainLayout->addLayout(bottomLayout);
}
