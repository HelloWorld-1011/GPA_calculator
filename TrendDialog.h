#ifndef TRENDDIALOG_H
#define TRENDDIALOG_H

#include <QDialog>
#include <QWidget>
#include <QVector>
#include <QString>

class QCheckBox;

// 折线图上的一个时间节点（小学期已并入同一年第2学期）
struct TrendPoint {
    QString axisLabel;          // X 轴短标签（可含换行）
    QString fullTitle;          // 悬停卡片完整学期名
    double  termCredit = 0.0;   // 本期已修总学分（含 P）
    double  gpaCredit  = 0.0;   // 本期参与绩点计算的学分
    double  termGpa    = 0.0;   // 本期 GPA
    double  cumGpa     = 0.0;   // 截至本期累计 GPA
    double  termScore  = 0.0;   // 本期加权均分
    double  cumScore   = 0.0;   // 截至本期累计加权均分
};

// 双纵轴自绘折线图画布：左轴 GPA，右轴加权均分
class TrendChartWidget : public QWidget
{
    Q_OBJECT

public:
    explicit TrendChartWidget(const QVector<TrendPoint> &points,
                              bool english,
                              QWidget *parent = nullptr);

    void setShowTermGpa(bool on);
    void setShowCumGpa(bool on);
    void setShowTermScore(bool on);
    void setShowCumScore(bool on);
    void setShowValueLabels(bool on);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    QString L(const QString &zh, const QString &en) const { return english ? en : zh; }
    QRectF plotArea() const;
    double indexToX(int i, const QRectF &plot) const;

    QVector<TrendPoint> points;
    bool english = false;

    bool showTermGpa     = true;
    bool showCumGpa      = true;
    bool showTermScore   = true;
    bool showCumScore    = true;
    bool showValueLabels = true;

    int hoverIndex = -1;
};

// 变化趋势弹窗
class TrendDialog : public QDialog
{
    Q_OBJECT

public:
    explicit TrendDialog(const QVector<TrendPoint> &points,
                         bool english,
                         QWidget *parent = nullptr);

private:
    QString L(const QString &zh, const QString &en) const { return english ? en : zh; }

    TrendChartWidget *chartWidget = nullptr;
    bool english = false;
};

#endif // TRENDDIALOG_H
