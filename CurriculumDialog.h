#ifndef CURRICULUMDIALOG_H
#define CURRICULUMDIALOG_H

#include <QDialog>
#include <QVector>
#include <QString>
#include "CurriculumParser.h"
#include "GpaWindow.h"

class QLabel;
class QPushButton;
class QTableWidget;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;

class CurriculumDialog : public QDialog
{
    Q_OBJECT

public:
    explicit CurriculumDialog(CurriculumPlan &plan,
                              QVector<Semester> &semesters,
                              bool english,
                              QWidget *parent = nullptr);

private slots:
    void importPdf();
    void editTotalCredits();
    void addCategory();
    void editSelectedCategory();
    void removeSelectedCategory();
    void onEnglishCreditSelected(int comboIdx);

    void onCategorySelectionChanged();
    void assignSelectedCourses();
    void unassignSelectedCourses();
    void editSelectedCourseHours();
    void onExtraHoursChanged(double val);

private:
    struct CourseEval {
        bool   passed = false;      // 是否通过（>=60 或 P）
        double credit = 0.0;        // 课程学分（>=0）
        double hours  = 0.0;        // 课程学时（>=0）
        QString statusNote;         // 未通过/未填成绩时的标注
    };

    QString L(const QString &zh, const QString &en) const { return english ? en : zh; }
    QString courseDisplayName(const Course &c) const;
    QString semesterDisplayName(const Semester &s) const;
    CourseEval evaluateCourse(const Course &c) const;
    QString currentSelectedCategoryId() const;
    int findCategoryIndex(const QString &catId) const;
    int findEnglishCategoryIndex() const;
    void applyEnglishCredits(double engCredits);
    bool promptCourseHours(Course &c);
    bool askCategoryInfo(const QString &dlgTitle, CurriculumCategory &cat, bool isNew);

    void refreshAll(const QString &keepCatId = QString());
    void refreshSummaryAndCategoryTable(const QString &keepCatId);
    void refreshCourseTables();

    CurriculumPlan    &plan;
    QVector<Semester> &semesters;
    bool english = false;

    QLabel         *planTitleLabel     = nullptr;
    QLabel         *summaryLabel       = nullptr;
    QWidget        *englishBar         = nullptr;
    QComboBox      *englishCombo       = nullptr;
    QPushButton    *importPdfBtn       = nullptr;
    QPushButton    *editTotalBtn       = nullptr;
    QPushButton    *addCatBtn          = nullptr;
    QPushButton    *editCatBtn         = nullptr;
    QPushButton    *delCatBtn          = nullptr;

    QTableWidget   *catTable           = nullptr;
    QLabel         *selectedCatLabel   = nullptr;
    QWidget        *extraHoursBar      = nullptr;
    QDoubleSpinBox *extraHoursSpin     = nullptr;
    QTableWidget   *assignedTable      = nullptr;
    QTableWidget   *poolTable          = nullptr;
    QPushButton    *assignBtn          = nullptr;
    QPushButton    *unassignBtn        = nullptr;
    QPushButton    *editHoursBtn       = nullptr;
    QCheckBox      *onlyUnassignedCb   = nullptr;
};

#endif // CURRICULUMDIALOG_H
