#include "CurriculumDialog.h"

#include <QLabel>
#include <QPushButton>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QHeaderView>
#include <QCheckBox>
#include <QComboBox>
#include <QLineEdit>
#include <QDoubleSpinBox>
#include <QSplitter>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QFileDialog>
#include <QInputDialog>
#include <QDialogButtonBox>
#include <QMessageBox>
#include <QRegularExpression>
#include <QHash>
#include <QSet>
#include <QSignalBlocker>
#include <algorithm>
#include <cmath>

namespace {
const QString kGenEdSummaryId = QStringLiteral("__GENED_SUMMARY__");
}

CurriculumDialog::CurriculumDialog(CurriculumPlan &curriculumPlan,
                                   QVector<Semester> &sems,
                                   bool isEnglish,
                                   QWidget *parent)
    : QDialog(parent), plan(curriculumPlan), semesters(sems), english(isEnglish)
{
    setWindowFlag(Qt::WindowMinimizeButtonHint, true);
    setWindowFlag(Qt::WindowMaximizeButtonHint, true);
    setWindowTitle(L("培养方案与毕业学分统计", "Curriculum & Graduation Credits"));
    resize(1150, 670);

    // ---- 顶部操作栏 ----
    importPdfBtn = new QPushButton(L("上传培养方案 PDF...", "Upload Curriculum PDF..."), this);
    QFont boldBtnFont = importPdfBtn->font();
    boldBtnFont.setBold(true);
    importPdfBtn->setFont(boldBtnFont);

    planTitleLabel = new QLabel(this);
    QFont titleFont = planTitleLabel->font();
    titleFont.setPointSize(10);
    titleFont.setBold(true);
    planTitleLabel->setFont(titleFont);

    editTotalBtn = new QPushButton(L("修改总学分要求", "Edit Total Credits"), this);
    addCatBtn    = new QPushButton(L("新增类别", "Add Category"), this);
    editCatBtn   = new QPushButton(L("编辑类别", "Edit Category"), this);
    delCatBtn    = new QPushButton(L("删除类别", "Delete Category"), this);

    auto *topBar = new QHBoxLayout;
    topBar->addWidget(importPdfBtn);
    topBar->addSpacing(8);
    topBar->addWidget(planTitleLabel, 1);
    topBar->addWidget(editTotalBtn);
    topBar->addWidget(addCatBtn);
    topBar->addWidget(editCatBtn);
    topBar->addWidget(delCatBtn);

    // ---- 大学英语个人修读学分自选栏（0 / 2 / 4 / 6 / 8 学分） ----
    englishBar = new QWidget(this);
    auto *engLabel = new QLabel(
        L("大学英语个人要求：", "Your College English Requirement:"),
        englishBar);
    QFont engLabelFont = engLabel->font();
    engLabelFont.setBold(true);
    engLabel->setFont(engLabelFont);

    englishCombo = new QComboBox(englishBar);
    englishCombo->addItem(L("0 学分（免修）", "0 cr (Exempted)"), 0.0);
    englishCombo->addItem(L("2 学分", "2 cr"), 2.0);
    englishCombo->addItem(L("4 学分", "4 cr"), 4.0);
    englishCombo->addItem(L("6 学分", "6 cr"), 6.0);
    englishCombo->addItem(L("8 学分", "8 cr"), 8.0);

    auto *engHint = new QLabel(
        L("（按个人英语分级选择；若培养方案规定不足 8 学分需补足总学分，可通过选修/通识课补齐）",
          "(Select according to your placement level; make up any total credit shortfall with electives if required)"),
        englishBar);
    engHint->setStyleSheet("color: #64748B;");

    auto *engLayout = new QHBoxLayout(englishBar);
    engLayout->setContentsMargins(2, 0, 2, 0);
    engLayout->addWidget(engLabel);
    engLayout->addWidget(englishCombo);
    engLayout->addWidget(engHint, 1);

    // ---- 总体与大类进度摘要栏 ----
    summaryLabel = new QLabel(this);
    summaryLabel->setWordWrap(true);
    summaryLabel->setStyleSheet(
        "QLabel { background: #F8FAFC; border: 1px solid #CBD5E1; border-radius: 6px; padding: 8px 10px; }");

    // ---- 左侧：各类别最低要求与已完成学分统计表 ----
    auto *leftWidget = new QWidget(this);
    auto *leftTitle = new QLabel(
        L("各类别完成统计（双击类别可修改最低要求）：",
          "Category Completion Summary (double-click to edit requirement):"),
        leftWidget);

    catTable = new QTableWidget(leftWidget);
    catTable->setColumnCount(4);
    catTable->setHorizontalHeaderLabels({
        L("课程类别", "Category"),
        L("已完成", "Completed"),
        L("最低要求", "Min Req."),
        L("状态", "Status")
    });
    catTable->horizontalHeader()->setMinimumSectionSize(64);
    catTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    catTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    catTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    catTable->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    catTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    catTable->setSelectionMode(QAbstractItemView::SingleSelection);
    catTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    catTable->verticalHeader()->setVisible(false);
    catTable->verticalHeader()->setDefaultSectionSize(28);
    leftWidget->setMinimumWidth(480);

    auto *leftLayout = new QVBoxLayout(leftWidget);
    leftLayout->setContentsMargins(0, 0, 4, 0);
    leftLayout->addWidget(leftTitle);
    leftLayout->addWidget(catTable, 1);

    // ---- 右侧：当前选中类别的课程添加/移出面板 ----
    auto *rightWidget = new QWidget(this);
    selectedCatLabel = new QLabel(rightWidget);
    QFont secFont = selectedCatLabel->font();
    secFont.setBold(true);
    selectedCatLabel->setFont(secFont);

    // 针对按「学时」统计类别（如劳动教育课）的补充/实践学时输入栏
    extraHoursBar = new QWidget(rightWidget);
    auto *extraHoursLabel = new QLabel(
        L("课外/其他实践学时（非课表课程部分）：", "Extra / Non-course Practice Hours:"),
        extraHoursBar);
    extraHoursSpin = new QDoubleSpinBox(extraHoursBar);
    extraHoursSpin->setRange(0.0, 1000.0);
    extraHoursSpin->setDecimals(1);
    extraHoursSpin->setSingleStep(2.0);
    extraHoursSpin->setSuffix(L(" 学时", " hrs"));
    auto *extraHoursHint = new QLabel(
        L("（下方课程可单独设置每门课的「课程学时」，两者自动累加）",
          "(Set per-course hours in the table below; both add up automatically)"),
        extraHoursBar);
    extraHoursHint->setStyleSheet("color: #64748B;");

    auto *extraHoursLayout = new QHBoxLayout(extraHoursBar);
    extraHoursLayout->setContentsMargins(0, 2, 0, 2);
    extraHoursLayout->addWidget(extraHoursLabel);
    extraHoursLayout->addWidget(extraHoursSpin);
    extraHoursLayout->addWidget(extraHoursHint, 1);
    extraHoursBar->setVisible(false);

    assignedTable = new QTableWidget(rightWidget);
    assignedTable->setColumnCount(5);
    assignedTable->setHorizontalHeaderLabels({
        L("已归入本类的课程", "Courses in Category"),
        L("学期", "Term"),
        L("学分", "Credits"),
        L("课程学时", "Hours"),
        L("成绩", "Score")
    });
    assignedTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    assignedTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    assignedTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    assignedTable->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    assignedTable->horizontalHeader()->setSectionResizeMode(4, QHeaderView::ResizeToContents);
    assignedTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    assignedTable->setSelectionMode(QAbstractItemView::ExtendedSelection);
    assignedTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    assignedTable->verticalHeader()->setVisible(false);
    assignedTable->verticalHeader()->setDefaultSectionSize(26);

    // 中间转移操作条
    assignBtn    = new QPushButton(L("↑ 加入当前类别", "↑ Add to Category"), rightWidget);
    unassignBtn  = new QPushButton(L("↓ 从本类移出", "↓ Remove from Category"), rightWidget);
    editHoursBtn = new QPushButton(L("设置课程学时...", "Set Course Hours..."), rightWidget);
    editHoursBtn->setVisible(false);

    onlyUnassignedCb = new QCheckBox(L("仅显示未分类课程", "Unassigned only"), rightWidget);
    onlyUnassignedCb->setChecked(true);

    auto *transferLayout = new QHBoxLayout;
    transferLayout->addWidget(assignBtn);
    transferLayout->addWidget(unassignBtn);
    transferLayout->addWidget(editHoursBtn);
    transferLayout->addStretch(1);
    transferLayout->addWidget(onlyUnassignedCb);

    auto *poolHint = new QLabel(
        L("已录入课程列表（可多选或双击加入当前类别）：",
          "Recorded Courses (multi-select or double-click to add to selected category):"),
        rightWidget);

    poolTable = new QTableWidget(rightWidget);
    poolTable->setColumnCount(5);
    poolTable->setHorizontalHeaderLabels({
        L("课程名称", "Course"),
        L("学期", "Term"),
        L("学分", "Credits"),
        L("成绩", "Score"),
        L("当前归属", "Current Category")
    });
    poolTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    poolTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    poolTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    poolTable->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    poolTable->horizontalHeader()->setSectionResizeMode(4, QHeaderView::ResizeToContents);
    poolTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    poolTable->setSelectionMode(QAbstractItemView::ExtendedSelection);
    poolTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    poolTable->verticalHeader()->setVisible(false);
    poolTable->verticalHeader()->setDefaultSectionSize(26);

    auto *rightLayout = new QVBoxLayout(rightWidget);
    rightLayout->setContentsMargins(4, 0, 0, 0);
    rightLayout->addWidget(selectedCatLabel);
    rightLayout->addWidget(extraHoursBar);
    rightLayout->addWidget(assignedTable, 1);
    rightLayout->addLayout(transferLayout);
    rightLayout->addWidget(poolHint);
    rightLayout->addWidget(poolTable, 1);

    // ---- 左右分栏 ----
    auto *splitter = new QSplitter(Qt::Horizontal, this);
    splitter->addWidget(leftWidget);
    splitter->addWidget(rightWidget);
    splitter->setStretchFactor(0, 14);
    splitter->setStretchFactor(1, 13);
    splitter->setSizes({550, 560});

    // ---- 底部关闭栏 ----
    auto *noteLabel = new QLabel(
        L("注：仅及格课程（成绩 ≥ 60 或 P）计入已完成学分/学时；通识课需同时满足四个系列各自最低学分及通识总学分。",
          "Note: Only passed courses (score >= 60 or P) count. General Ed requires meeting both each series minimum and the total."),
        this);
    noteLabel->setStyleSheet("color: #64748B;");
    auto *closeBtn = new QPushButton(L("完成并保存", "Done"), this);
    connect(closeBtn, &QPushButton::clicked, this, &QDialog::accept);

    auto *bottomLayout = new QHBoxLayout;
    bottomLayout->addWidget(noteLabel, 1);
    bottomLayout->addWidget(closeBtn);

    auto *mainLayout = new QVBoxLayout(this);
    mainLayout->addLayout(topBar);
    mainLayout->addWidget(englishBar);
    mainLayout->addWidget(summaryLabel);
    mainLayout->addWidget(splitter, 1);
    mainLayout->addLayout(bottomLayout);

    // ---- 信号槽 ----
    connect(importPdfBtn, &QPushButton::clicked, this, &CurriculumDialog::importPdf);
    connect(editTotalBtn, &QPushButton::clicked, this, &CurriculumDialog::editTotalCredits);
    connect(addCatBtn,    &QPushButton::clicked, this, &CurriculumDialog::addCategory);
    connect(editCatBtn,   &QPushButton::clicked, this, &CurriculumDialog::editSelectedCategory);
    connect(delCatBtn,    &QPushButton::clicked, this, &CurriculumDialog::removeSelectedCategory);
    connect(englishCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &CurriculumDialog::onEnglishCreditSelected);

    connect(catTable, &QTableWidget::itemSelectionChanged,
            this, &CurriculumDialog::onCategorySelectionChanged);
    connect(catTable, &QTableWidget::cellDoubleClicked, this, [this](int, int) {
        editSelectedCategory();
    });

    connect(assignBtn,    &QPushButton::clicked, this, &CurriculumDialog::assignSelectedCourses);
    connect(unassignBtn,  &QPushButton::clicked, this, &CurriculumDialog::unassignSelectedCourses);
    connect(editHoursBtn, &QPushButton::clicked, this, &CurriculumDialog::editSelectedCourseHours);
    connect(extraHoursSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
            this, &CurriculumDialog::onExtraHoursChanged);
    connect(onlyUnassignedCb, &QCheckBox::toggled, this, [this](bool) {
        refreshCourseTables();
    });

    connect(poolTable, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        poolTable->selectRow(row);
        assignSelectedCourses();
    });

    // 在已归入课程表中：若处于「学时」类别且双击「课程学时」列（或整行），优先编辑学时；其它类别双击移出
    connect(assignedTable, &QTableWidget::cellDoubleClicked, this, [this](int row, int col) {
        assignedTable->selectRow(row);
        const int selIdx = findCategoryIndex(currentSelectedCategoryId());
        const bool isHourCat = (selIdx >= 0 && plan.categories[selIdx].unit == "学时");
        if (isHourCat && col == 3) {
            editSelectedCourseHours();
        } else if (!isHourCat) {
            unassignSelectedCourses();
        }
    });

    refreshAll();
}

QString CurriculumDialog::courseDisplayName(const Course &c) const
{
    QString primary   = english ? c.nameEn.trimmed() : c.name.trimmed();
    QString secondary = english ? c.name.trimmed()   : c.nameEn.trimmed();
    if (!primary.isEmpty())
        return primary;
    if (!secondary.isEmpty())
        return secondary;
    return L("（未命名课程）", "(Unnamed Course)");
}

QString CurriculumDialog::semesterDisplayName(const Semester &s) const
{
    static const char *zhTerm[] = {"第1学期", "第2学期", "小学期"};
    static const char *enTerm[] = {"T1", "T2", "Summer"};
    int t = (s.term >= 0 && s.term <= 2) ? s.term : 0;
    return english
        ? QString("%1 %2").arg(s.year, enTerm[t])
        : QString("%1 %2").arg(s.year, zhTerm[t]);
}

CurriculumDialog::CourseEval CurriculumDialog::evaluateCourse(const Course &c) const
{
    CourseEval ev;
    bool okH = false;
    double hr = c.hours.trimmed().toDouble(&okH);
    if (okH && hr >= 0.0)
        ev.hours = hr;

    bool okC = false;
    double cr = c.credit.trimmed().toDouble(&okC);
    if (!okC || cr < 0.0) {
        ev.statusNote = L("学分无效", "Invalid credit");
        return ev;
    }
    ev.credit = cr;

    const QString scStr = c.score.trimmed();
    if (scStr.isEmpty()) {
        ev.statusNote = L("未填成绩", "No score");
        return ev;
    }

    const QString up = scStr.toUpper();
    if (up == "P") {
        ev.passed = true;
        return ev;
    }
    if (up == "NP") {
        ev.statusNote = L("未通过(NP)", "Failed(NP)");
        return ev;
    }

    bool okS = false;
    double sc = scStr.toDouble(&okS);
    if (!okS || sc < 0.0 || sc > 100.0) {
        ev.statusNote = L("成绩无效", "Invalid score");
        return ev;
    }
    if (sc >= 60.0) {
        ev.passed = true;
    } else {
        ev.statusNote = L("未及格(<60)", "Failed(<60)");
    }
    return ev;
}

QString CurriculumDialog::currentSelectedCategoryId() const
{
    int row = catTable->currentRow();
    if (row < 0 || row >= catTable->rowCount())
        return {};
    QTableWidgetItem *it = catTable->item(row, 0);
    return it ? it->data(Qt::UserRole).toString() : QString();
}

int CurriculumDialog::findCategoryIndex(const QString &catId) const
{
    if (catId.isEmpty() || catId == kGenEdSummaryId)
        return -1;
    for (int i = 0; i < plan.categories.size(); ++i) {
        if (plan.categories[i].id == catId)
            return i;
    }
    return -1;
}

int CurriculumDialog::findEnglishCategoryIndex() const
{
    for (int i = 0; i < plan.categories.size(); ++i) {
        const QString &nm = plan.categories[i].name;
        if (nm.contains("大学英语") || nm.contains("College English", Qt::CaseInsensitive))
            return i;
    }
    for (int i = 0; i < plan.categories.size(); ++i) {
        if (plan.categories[i].id == "1-1" && plan.categories[i].name.contains("英语"))
            return i;
    }
    return -1;
}

void CurriculumDialog::applyEnglishCredits(double engCredits)
{
    const int engIdx = findEnglishCategoryIndex();
    if (engIdx < 0)
        return;

    CurriculumCategory &engCat = plan.categories[engIdx];
    engCat.minRequired = engCredits;

    if (!engCat.groupCode.isEmpty()) {
        static const QRegularExpression rangeRe("^\\s*(\\d+(?:\\.\\d+)?)\\s*[~～〜\\-－—–至]\\s*(\\d+(?:\\.\\d+)?)");
        for (CurriculumGroup &g : plan.groups) {
            if (g.code == engCat.groupCode) {
                auto m = rangeRe.match(g.rawReqText);
                if (m.hasMatch()) {
                    const double low  = m.captured(1).toDouble();
                    const double high = m.captured(2).toDouble();
                    if (std::abs((high - low) - 6.0) < 0.01 && low >= 2.0)
                        g.minCredits = (low - 2.0) + engCredits;
                }
                break;
            }
        }
    }
}

void CurriculumDialog::onEnglishCreditSelected(int comboIdx)
{
    if (comboIdx < 0)
        return;
    const double cr = englishCombo->itemData(comboIdx).toDouble();
    applyEnglishCredits(cr);
    refreshAll(currentSelectedCategoryId());
}

bool CurriculumDialog::promptCourseHours(Course &c)
{
    bool okCur = false;
    double defHours = c.hours.trimmed().toDouble(&okCur);
    if (!okCur || defHours <= 0.0) {
        bool okCr = false;
        double cr = c.credit.trimmed().toDouble(&okCr);
        defHours = (okCr && cr > 0.0) ? (cr * 16.0) : 16.0;
    }

    bool ok = false;
    double val = QInputDialog::getDouble(
        this,
        L("设置课程学时", "Set Course Hours"),
        L("请输入课程「%1」的学时数：", "Enter hours for course \"%1\":")
            .arg(courseDisplayName(c)),
        defHours, 0.0, 1000.0, 1, &ok);
    if (!ok)
        return false;

    c.hours = QString::number(val, 'g', -1);
    return true;
}

void CurriculumDialog::editSelectedCourseHours()
{
    const QString catId = currentSelectedCategoryId();
    const auto selected = assignedTable->selectionModel()->selectedRows();
    if (selected.isEmpty()) {
        QMessageBox::information(
            this,
            L("提示", "Notice"),
            L("请先在上方「已归入本类的课程」列表中选中要设置学时的课程。",
              "Please select a course in the assigned courses list above first."));
        return;
    }

    bool changed = false;
    for (const QModelIndex &mi : selected) {
        QTableWidgetItem *it = assignedTable->item(mi.row(), 0);
        if (!it) continue;
        int sIdx = it->data(Qt::UserRole).toInt();
        int cIdx = it->data(Qt::UserRole + 1).toInt();
        if (sIdx >= 0 && sIdx < semesters.size() &&
            cIdx >= 0 && cIdx < semesters[sIdx].courses.size()) {
            if (promptCourseHours(semesters[sIdx].courses[cIdx]))
                changed = true;
        }
    }

    if (changed)
        refreshAll(catId);
}

void CurriculumDialog::onExtraHoursChanged(double val)
{
    const QString catId = currentSelectedCategoryId();
    const int idx = findCategoryIndex(catId);
    if (idx < 0 || plan.categories[idx].unit != "学时")
        return;

    plan.categories[idx].extraHours = val;
    refreshSummaryAndCategoryTable(catId);
    // 同步刷新右侧标题行中的已完成总学时文字
    const CurriculumCategory &cat = plan.categories[idx];
    double courseHrs = 0.0, courseCr = 0.0;
    for (const Semester &s : semesters) {
        for (const Course &c : s.courses) {
            if (c.categoryId == cat.id) {
                CourseEval ev = evaluateCourse(c);
                if (ev.passed) {
                    courseHrs += ev.hours;
                    courseCr  += ev.credit;
                }
            }
        }
    }
    const double totalHrs = courseHrs + cat.extraHours;
    selectedCatLabel->setText(
        L("当前类别：%1  —  已完成 %2 / 最低要求 %3 学时（课程 %4 学分）",
          "Selected: %1  —  Completed %2 / Min %3 hrs (%4 course cr)")
            .arg(cat.name)
            .arg(totalHrs, 0, 'g', -1)
            .arg(cat.minRequired, 0, 'g', -1)
            .arg(courseCr, 0, 'g', -1));
}

void CurriculumDialog::importPdf()
{
    const QString path = QFileDialog::getOpenFileName(
        this,
        L("选择培养方案 PDF 文件", "Select Curriculum PDF"),
        QString(),
        L("PDF 文件 (*.pdf)", "PDF Files (*.pdf)"));
    if (path.isEmpty())
        return;

    CurriculumPlan parsed;
    QString err;
    if (!CurriculumParser::parsePdfFile(path, parsed, err, english)) {
        QMessageBox::warning(this, L("导入失败", "Import Failed"), err);
        return;
    }

    if (!plan.categories.isEmpty()) {
        auto ret = QMessageBox::question(
            this,
            L("更新培养方案", "Replace Curriculum"),
            L("已从 PDF 提取出 %1 个课程类别（最低总学分：%2）。\n"
              "更新培养方案后，相同类别编号下已分配的课程及已填学时会自动保留，其余课程退回未分类。\n"
              "确定导入吗？",
              "Extracted %1 categories (min total credits: %2).\n"
              "Courses assigned to matching category IDs will be preserved; others become unassigned.\n"
              "Continue?")
                .arg(parsed.categories.size())
                .arg(parsed.minTotalCredits, 0, 'g', -1));
        if (ret != QMessageBox::Yes)
            return;
    }

    // 保留旧方案同 ID 类别上的课外补充学时
    QHash<QString, double> prevExtraHours;
    for (const CurriculumCategory &oldCat : plan.categories) {
        if (oldCat.extraHours > 0.0)
            prevExtraHours.insert(oldCat.id, oldCat.extraHours);
    }

    QSet<QString> validIds;
    for (CurriculumCategory &cat : parsed.categories) {
        validIds.insert(cat.id);
        if (prevExtraHours.contains(cat.id))
            cat.extraHours = prevExtraHours.value(cat.id);
    }
    for (Semester &s : semesters) {
        for (Course &c : s.courses) {
            if (!c.categoryId.isEmpty() && !validIds.contains(c.categoryId))
                c.categoryId.clear();
        }
    }

    plan = std::move(parsed);

    if (findEnglishCategoryIndex() >= 0) {
        const QStringList engOpts = {
            L("0 学分（免修）", "0 cr (Exempted)"),
            L("2 学分", "2 cr"),
            L("4 学分", "4 cr"),
            L("6 学分", "6 cr"),
            L("8 学分", "8 cr")
        };
        bool okEng = false;
        QString picked = QInputDialog::getItem(
            this,
            L("选择大学英语学分要求", "Select College English Credits"),
            L("请选择您个人的「大学英语」修读学分要求（后续也可随时在界面上方修改）：",
              "Select your personal College English credit requirement (can be changed anytime above):"),
            engOpts, 1, false, &okEng);
        int idx = okEng ? engOpts.indexOf(picked) : 1;
        if (idx < 0) idx = 1;
        applyEnglishCredits(idx * 2.0);
    }

    refreshAll();

    QMessageBox::information(
        this,
        L("导入成功", "Imported Successfully"),
        L("成功导入培养方案%1！\n共提取 %2 个课程子类别（通识课已细分为 Ⅰ~Ⅳ 四个系列），毕业最低总学分要求：%3。",
          "Imported curriculum%1!\nExtracted %2 categories (General Ed split into Series I-IV), min total credits: %3.")
            .arg(plan.majorName.isEmpty() ? QString() : QString("「%1」").arg(plan.majorName))
            .arg(plan.categories.size())
            .arg(plan.minTotalCredits, 0, 'g', -1));
}

void CurriculumDialog::editTotalCredits()
{
    bool ok = false;
    double val = QInputDialog::getDouble(
        this,
        L("毕业最低总学分", "Minimum Graduation Credits"),
        L("请输入毕业所需的最低总学分数：", "Enter minimum total credits required for graduation:"),
        plan.minTotalCredits, 0.0, 500.0, 1, &ok);
    if (!ok)
        return;
    plan.minTotalCredits = val;
    plan.rawTotalText = QString::number(val, 'g', -1);
    refreshAll(currentSelectedCategoryId());
}

bool CurriculumDialog::askCategoryInfo(const QString &dlgTitle, CurriculumCategory &cat, bool isNew)
{
    QDialog dlg(this);
    dlg.setWindowTitle(dlgTitle);

    auto *nameEdit = new QLineEdit(cat.name, &dlg);
    nameEdit->setPlaceholderText(L("例如：2-1 专业基础课", "e.g. 2-1 Major Foundation"));

    auto *minSpin = new QDoubleSpinBox(&dlg);
    minSpin->setRange(0.0, 1000.0);
    minSpin->setDecimals(1);
    minSpin->setSingleStep(1.0);
    minSpin->setValue(cat.minRequired);

    auto *unitCombo = new QComboBox(&dlg);
    unitCombo->addItem(L("学分", "Credits"), "学分");
    unitCombo->addItem(L("门", "Courses"), "门");
    unitCombo->addItem(L("学时", "Hours"), "学时");
    int uIdx = unitCombo->findData(cat.unit);
    unitCombo->setCurrentIndex(uIdx >= 0 ? uIdx : 0);

    auto *genEdCheck = new QCheckBox(L("属于通识教育课系列（参与通识总学分汇总）",
                                       "Part of General Ed series"), &dlg);
    genEdCheck->setChecked(cat.isGenEdSeries);

    QComboBox *groupCombo = nullptr;
    if (!plan.groups.isEmpty()) {
        groupCombo = new QComboBox(&dlg);
        groupCombo->addItem(L("（不归属大类）", "(None)"), QString());
        for (const CurriculumGroup &g : plan.groups)
            groupCombo->addItem(QString("%1. %2").arg(g.code, g.name), g.code);
        int gIdx = groupCombo->findData(cat.groupCode);
        groupCombo->setCurrentIndex(gIdx >= 0 ? gIdx : 0);
    }

    auto *form = new QFormLayout;
    form->addRow(L("类别名称：", "Category Name:"), nameEdit);
    form->addRow(L("最低要求：", "Minimum Req.:"), minSpin);
    form->addRow(L("统计单位：", "Unit:"), unitCombo);
    if (groupCombo)
        form->addRow(L("所属大类：", "Parent Group:"), groupCombo);
    form->addRow(QString(), genEdCheck);

    auto *box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

    auto *lay = new QVBoxLayout(&dlg);
    lay->addLayout(form);
    lay->addWidget(box);

    if (dlg.exec() != QDialog::Accepted)
        return false;

    const QString nm = nameEdit->text().trimmed();
    if (nm.isEmpty())
        return false;

    if (isNew && cat.id.isEmpty()) {
        int seq = 1;
        while (findCategoryIndex(QString("custom_%1").arg(seq)) >= 0)
            ++seq;
        cat.id = QString("custom_%1").arg(seq);
    }
    cat.name = nm;
    cat.minRequired = minSpin->value();
    cat.unit = unitCombo->currentData().toString();
    cat.isGenEdSeries = genEdCheck->isChecked();
    if (cat.isGenEdSeries && plan.genEdMinTotal <= 0.0)
        plan.genEdMinTotal = 12.0;
    if (groupCombo)
        cat.groupCode = groupCombo->currentData().toString();
    cat.rawReqText = QString("%1 %2").arg(QString::number(cat.minRequired, 'g', -1), cat.unit);
    return true;
}

void CurriculumDialog::addCategory()
{
    CurriculumCategory cat;
    cat.minRequired = 2.0;
    cat.unit = "学分";
    if (!askCategoryInfo(L("新增课程类别", "Add Category"), cat, true))
        return;

    plan.categories.push_back(cat);
    refreshAll(cat.id);
}

void CurriculumDialog::editSelectedCategory()
{
    const QString selId = currentSelectedCategoryId();
    if (selId == kGenEdSummaryId) {
        bool ok = false;
        double curTotal = (plan.genEdMinTotal > 0.0) ? plan.genEdMinTotal : 12.0;
        double val = QInputDialog::getDouble(
            this,
            L("修改通识教育课总学分要求", "Edit General Ed Total Credits"),
            L("请输入通识教育课四个系列合计所需的最低总学分数：",
              "Enter minimum total credits across all General Ed series:"),
            curTotal, 0.0, 200.0, 1, &ok);
        if (!ok)
            return;
        plan.genEdMinTotal = val;
        refreshAll(kGenEdSummaryId);
        return;
    }

    const int idx = findCategoryIndex(selId);
    if (idx < 0)
        return;
    CurriculumCategory edited = plan.categories[idx];
    if (!askCategoryInfo(L("编辑课程类别", "Edit Category"), edited, false))
        return;

    plan.categories[idx] = edited;
    if (idx == findEnglishCategoryIndex())
        applyEnglishCredits(edited.minRequired);
    refreshAll(edited.id);
}

void CurriculumDialog::removeSelectedCategory()
{
    const int idx = findCategoryIndex(currentSelectedCategoryId());
    if (idx < 0)
        return;

    const CurriculumCategory &cat = plan.categories[idx];
    auto ret = QMessageBox::question(
        this,
        L("删除类别", "Delete Category"),
        L("确定删除类别「%1」吗？\n已归入该类的课程将恢复为未分类。",
          "Delete category \"%1\"?\nCourses assigned to it will become unassigned.")
            .arg(cat.name));
    if (ret != QMessageBox::Yes)
        return;

    const QString removedId = cat.id;
    plan.categories.remove(idx);
    for (Semester &s : semesters)
        for (Course &c : s.courses)
            if (c.categoryId == removedId)
                c.categoryId.clear();

    refreshAll();
}

void CurriculumDialog::onCategorySelectionChanged()
{
    refreshCourseTables();
}

void CurriculumDialog::assignSelectedCourses()
{
    QString catId = currentSelectedCategoryId();
    if (catId.isEmpty()) {
        QMessageBox::information(this, L("提示", "Notice"),
            L("请先在左侧选择一个课程类别（可先上传培养方案 PDF 或新增类别）。",
              "Please select a category on the left first."));
        return;
    }

    const auto selected = poolTable->selectionModel()->selectedRows();
    if (selected.isEmpty())
        return;

    if (catId == kGenEdSummaryId) {
        QStringList seriesNames;
        QStringList seriesIds;
        for (const CurriculumCategory &c : plan.categories) {
            if (c.isGenEdSeries) {
                seriesNames << c.name;
                seriesIds   << c.id;
            }
        }
        if (seriesIds.isEmpty())
            return;
        bool ok = false;
        QString chosen = QInputDialog::getItem(
            this,
            L("选择通识课系列", "Select General Ed Series"),
            L("请选择将所选课程归入哪一个通识系列：", "Assign selected course(s) to which General Ed series:"),
            seriesNames, 0, false, &ok);
        if (!ok)
            return;
        int sIdx = seriesNames.indexOf(chosen);
        if (sIdx < 0)
            return;
        catId = seriesIds[sIdx];
    }

    const int catIdx = findCategoryIndex(catId);
    const bool needHours = (catIdx >= 0 && plan.categories[catIdx].unit == "学时");

    for (const QModelIndex &mi : selected) {
        QTableWidgetItem *it = poolTable->item(mi.row(), 0);
        if (!it) continue;
        int sIdx = it->data(Qt::UserRole).toInt();
        int cIdx = it->data(Qt::UserRole + 1).toInt();
        if (sIdx >= 0 && sIdx < semesters.size() &&
            cIdx >= 0 && cIdx < semesters[sIdx].courses.size()) {
            Course &course = semesters[sIdx].courses[cIdx];
            // 若目标类别按「学时」统计（如劳动教育课），归入时让用户直接输入该课程的学时
            if (needHours) {
                bool okH = false;
                double curH = course.hours.trimmed().toDouble(&okH);
                if (!okH || curH <= 0.0) {
                    if (!promptCourseHours(course))
                        continue;
                }
            }
            course.categoryId = catId;
        }
    }

    refreshAll(currentSelectedCategoryId() == kGenEdSummaryId ? kGenEdSummaryId : catId);
}

void CurriculumDialog::unassignSelectedCourses()
{
    const QString keepId = currentSelectedCategoryId();
    const auto selected = assignedTable->selectionModel()->selectedRows();
    if (selected.isEmpty())
        return;

    for (const QModelIndex &mi : selected) {
        QTableWidgetItem *it = assignedTable->item(mi.row(), 0);
        if (!it) continue;
        int sIdx = it->data(Qt::UserRole).toInt();
        int cIdx = it->data(Qt::UserRole + 1).toInt();
        if (sIdx >= 0 && sIdx < semesters.size() &&
            cIdx >= 0 && cIdx < semesters[sIdx].courses.size()) {
            semesters[sIdx].courses[cIdx].categoryId.clear();
        }
    }

    refreshAll(keepId);
}

void CurriculumDialog::refreshAll(const QString &keepCatId)
{
    const QString targetId = keepCatId.isEmpty() ? currentSelectedCategoryId() : keepCatId;
    refreshSummaryAndCategoryTable(targetId);
    refreshCourseTables();
}

void CurriculumDialog::refreshSummaryAndCategoryTable(const QString &keepCatId)
{
    const int engIdx = findEnglishCategoryIndex();
    englishBar->setVisible(engIdx >= 0);
    if (engIdx >= 0) {
        QSignalBlocker eb(englishCombo);
        const double curEng = plan.categories[engIdx].minRequired;
        int matchCombo = -1;
        for (int i = 0; i < englishCombo->count(); ++i) {
            if (std::abs(englishCombo->itemData(i).toDouble() - curEng) < 0.01) {
                matchCombo = i;
                break;
            }
        }
        if (matchCombo >= 0)
            englishCombo->setCurrentIndex(matchCombo);
    }

    QSet<QString> validCatIds;
    QHash<QString, QString> catToGroup;
    for (const CurriculumCategory &cat : plan.categories) {
        validCatIds.insert(cat.id);
        catToGroup.insert(cat.id, cat.groupCode);
    }

    QHash<QString, double> catCredits;
    QHash<QString, double> catCourseHours;
    QHash<QString, int>    catPassedCourses;
    QHash<QString, double> groupCredits;

    double totalPassedCredits      = 0.0;
    double assignedPassedCredits   = 0.0;
    double unassignedPassedCredits = 0.0;

    for (const Semester &s : semesters) {
        for (const Course &c : s.courses) {
            if (c.name.isEmpty() && c.nameEn.isEmpty() && c.credit.isEmpty() && c.score.isEmpty())
                continue;
            const CourseEval ev = evaluateCourse(c);
            const bool hasCat = !c.categoryId.isEmpty() && validCatIds.contains(c.categoryId);

            if (ev.passed) {
                totalPassedCredits += ev.credit;
                if (hasCat) {
                    assignedPassedCredits += ev.credit;
                    catCredits[c.categoryId] += ev.credit;
                    catCourseHours[c.categoryId] += ev.hours;
                    catPassedCourses[c.categoryId] += 1;
                    const QString gCode = catToGroup.value(c.categoryId);
                    if (!gCode.isEmpty())
                        groupCredits[gCode] += ev.credit;
                } else {
                    unassignedPassedCredits += ev.credit;
                }
            }
        }
    }

    int    genEdTotalSeries = 0;
    int    genEdMetSeries   = 0;
    double genEdDoneCredits = 0.0;
    for (const CurriculumCategory &cat : plan.categories) {
        if (cat.isGenEdSeries) {
            ++genEdTotalSeries;
            const double cr = catCredits.value(cat.id, 0.0);
            genEdDoneCredits += cr;
            if (cr + 1e-9 >= cat.minRequired)
                ++genEdMetSeries;
        }
    }

    // 1. 顶部方案标题
    if (plan.categories.isEmpty() && plan.majorName.isEmpty()) {
        planTitleLabel->setText(L("当前尚未导入培养方案（请点击左侧按钮上传 PDF，或手动新增类别）",
                                  "No curriculum loaded yet (upload a PDF or add categories manually)"));
    } else {
        const QString titleName = plan.majorName.isEmpty()
            ? L("自定义培养方案", "Custom Curriculum")
            : plan.majorName;
        planTitleLabel->setText(L("当前方案：%1", "Curriculum: %1").arg(titleName));
    }

    // 2. 总体进度与大类汇总文字
    QStringList summaryLines;
    if (plan.minTotalCredits > 0.0) {
        const double diff = plan.minTotalCredits - assignedPassedCredits;
        const QString reqDisp = (!plan.rawTotalText.isEmpty() && plan.rawTotalText.contains(QRegularExpression("[~～]")))
            ? QString("%1（原区间 %2）").arg(plan.minTotalCredits, 0, 'g', -1).arg(plan.rawTotalText)
            : QString::number(plan.minTotalCredits, 'g', -1);

        const QString statusStr = (diff <= 1e-9)
            ? L("✅ 已达到最低总学分", "✅ Met min total")
            : L("距最低总学分还差 %1 学分", "%1 cr remaining").arg(diff, 0, 'g', -1);

        summaryLines.push_back(
            L("<b>毕业总学分</b>：已归类完成 <b>%1</b> / 最低要求 <b>%2</b> 学分（%3）"
              "&nbsp;&nbsp;|&nbsp;&nbsp;全部已修总学分：%4（未分类：%5 学分）",
              "<b>Graduation Credits</b>: Assigned <b>%1</b> / Min <b>%2</b> cr (%3)"
              "&nbsp;&nbsp;|&nbsp;&nbsp;All Passed: %4 (Unassigned: %5 cr)")
                .arg(assignedPassedCredits, 0, 'g', -1)
                .arg(reqDisp)
                .arg(statusStr)
                .arg(totalPassedCredits, 0, 'g', -1)
                .arg(unassignedPassedCredits, 0, 'g', -1));
    } else {
        summaryLines.push_back(
            L("<b>已归类完成学分</b>：<b>%1</b> 学分&nbsp;&nbsp;|&nbsp;&nbsp;全部已修总学分：%2（未分类：%3 学分）",
              "<b>Assigned Credits</b>: <b>%1</b> cr&nbsp;&nbsp;|&nbsp;&nbsp;All Passed: %2 (Unassigned: %3 cr)")
                .arg(assignedPassedCredits, 0, 'g', -1)
                .arg(totalPassedCredits, 0, 'g', -1)
                .arg(unassignedPassedCredits, 0, 'g', -1));
    }

    if (!plan.groups.isEmpty()) {
        QStringList gParts;
        for (const CurriculumGroup &g : plan.groups) {
            const double done = groupCredits.value(g.code, 0.0);
            const bool ok = (done + 1e-9 >= g.minCredits);
            gParts.push_back(QString("%1. %2：<b>%3</b> / %4 %5")
                .arg(g.code, g.name)
                .arg(done, 0, 'g', -1)
                .arg(g.minCredits, 0, 'g', -1)
                .arg(ok ? "✅" : ""));
        }
        summaryLines.push_back(L("大类小计：", "Major Groups: ") + gParts.join("&nbsp;&nbsp;&nbsp;|&nbsp;&nbsp;&nbsp;"));
    }
    summaryLabel->setText(summaryLines.join("<br>"));

    // 3. 填充左侧类别表
    auto fmtUnit = [&](const QString &u) {
        if (!english) return QString(" ") + u;
        if (u == "门")   return QString(" course(s)");
        if (u == "学时") return QString(" hrs");
        return QString(" cr");
    };

    QSignalBlocker blocker(catTable);
    catTable->setRowCount(0);
    int rowToSelect = -1;
    bool insertedGenEdHeader = false;

    for (int i = 0; i < plan.categories.size(); ++i) {
        const CurriculumCategory &cat = plan.categories[i];

        if (cat.isGenEdSeries && !insertedGenEdHeader) {
            insertedGenEdHeader = true;
            const int hRow = catTable->rowCount();
            catTable->insertRow(hRow);

            const double reqTotal = (plan.genEdMinTotal > 0.0) ? plan.genEdMinTotal : 12.0;
            const bool totalOk  = (genEdDoneCredits + 1e-9 >= reqTotal);
            const bool seriesOk = (genEdMetSeries == genEdTotalSeries);
            const bool bothOk   = totalOk && seriesOk;

            auto *hName = new QTableWidgetItem(
                L("1-8 通识教育课（四类总计）", "1-8 General Ed (Total)"));
            hName->setData(Qt::UserRole, kGenEdSummaryId);
            hName->setToolTip(L("需同时满足下方四个系列各自的最低学分，且四类总学分不少于 %1 学分（双击可修改总学分要求）",
                                "Must meet each of the 4 series minimums below AND total >= %1 cr (double-click to edit)")
                                  .arg(reqTotal, 0, 'g', -1));

            auto *hDone = new QTableWidgetItem(
                L("%1 学分 (%2/%3类)", "%1 cr (%2/%3)")
                    .arg(genEdDoneCredits, 0, 'g', -1)
                    .arg(genEdMetSeries)
                    .arg(genEdTotalSeries));
            auto *hReq = new QTableWidgetItem(
                L("≥ %1 学分", ">= %1 cr").arg(reqTotal, 0, 'g', -1));

            QString hStatusText;
            if (bothOk) {
                hStatusText = L("✅ 全部达标", "✅ All Met");
            } else if (!totalOk && seriesOk) {
                hStatusText = L("总差 %1 学分", "Need %1 cr")
                                  .arg(reqTotal - genEdDoneCredits, 0, 'g', -1);
            } else if (totalOk && !seriesOk) {
                hStatusText = L("差 %1 类未满", "%1 series short")
                                  .arg(genEdTotalSeries - genEdMetSeries);
            } else {
                hStatusText = L("差 %1 分 / %2 类", "Need %1 cr / %2s")
                                  .arg(reqTotal - genEdDoneCredits, 0, 'g', -1)
                                  .arg(genEdTotalSeries - genEdMetSeries);
            }
            auto *hStatus = new QTableWidgetItem(hStatusText);

            hDone->setTextAlignment(Qt::AlignCenter);
            hReq->setTextAlignment(Qt::AlignCenter);
            hStatus->setTextAlignment(Qt::AlignCenter);

            QFont bf = hName->font();
            bf.setBold(true);
            const QColor hBg = bothOk ? QColor(0xDC, 0xFC, 0xE7) : QColor(0xF1, 0xF5, 0xF9);
            for (QTableWidgetItem *it : {hName, hDone, hReq, hStatus}) {
                it->setFont(bf);
                it->setBackground(hBg);
            }
            hStatus->setForeground(bothOk ? QColor(0x15, 0x80, 0x3D) : QColor(0xB4, 0x53, 0x09));

            catTable->setItem(hRow, 0, hName);
            catTable->setItem(hRow, 1, hDone);
            catTable->setItem(hRow, 2, hReq);
            catTable->setItem(hRow, 3, hStatus);

            if (keepCatId == kGenEdSummaryId)
                rowToSelect = hRow;
        }

        const int row = catTable->rowCount();
        catTable->insertRow(row);

        const double doneCr  = catCredits.value(cat.id, 0.0);
        const double doneHrs = catCourseHours.value(cat.id, 0.0) + cat.extraHours;
        const int doneCnt    = catPassedCourses.value(cat.id, 0);

        const QString dispName = cat.isGenEdSeries ? (QString("  └ ") + cat.name) : cat.name;
        auto *nameItem = new QTableWidgetItem(dispName);
        nameItem->setData(Qt::UserRole, cat.id);
        if (!cat.rawReqText.isEmpty())
            nameItem->setToolTip(L("说明：%1", "Requirement: %1").arg(cat.rawReqText));

        QString doneText;
        if (cat.unit == "门") {
            doneText = L("%1 门 (%2分)", "%1 (%2 cr)")
                           .arg(doneCnt)
                           .arg(doneCr, 0, 'g', -1);
        } else if (cat.unit == "学时") {
            doneText = (doneCr > 0.0)
                ? L("%1 学时 (%2分)", "%1 hrs (%2 cr)")
                      .arg(doneHrs, 0, 'g', -1)
                      .arg(doneCr, 0, 'g', -1)
                : L("%1 学时", "%1 hrs").arg(doneHrs, 0, 'g', -1);
        } else {
            doneText = QString("%1%2").arg(doneCr, 0, 'g', -1).arg(fmtUnit(cat.unit));
        }

        const bool isEngRow = (i == engIdx);
        QString reqText;
        if (isEngRow && cat.minRequired <= 0.0) {
            reqText = L("0 学分(免修)", "0 cr (Exempt)");
        } else {
            reqText = QString("%1%2").arg(cat.minRequired, 0, 'g', -1).arg(fmtUnit(cat.unit));
            if (!isEngRow && !cat.rawReqText.isEmpty() && cat.rawReqText.contains(QRegularExpression("[~～]")))
                reqText += QString(" (%1)").arg(cat.rawReqText.section(' ', 0, 0));
        }

        QString statusText;
        bool isMet = false;

        if (cat.unit == "门") {
            if (doneCnt + 1e-9 >= cat.minRequired) {
                isMet = true;
                statusText = L("✅ 已达标", "✅ Met");
            } else {
                statusText = L("差 %1 门", "Need %1")
                                 .arg(std::max(0.0, cat.minRequired - doneCnt), 0, 'g', -1);
            }
        } else if (cat.unit == "学时") {
            if (doneHrs + 1e-9 >= cat.minRequired) {
                isMet = true;
                statusText = L("✅ 已达标", "✅ Met");
            } else {
                statusText = L("差 %1 学时", "Need %1 hrs")
                                 .arg(std::max(0.0, cat.minRequired - doneHrs), 0, 'g', -1);
            }
        } else {
            if (doneCr + 1e-9 >= cat.minRequired) {
                isMet = true;
                statusText = (isEngRow && cat.minRequired <= 0.0)
                    ? L("✅ 免修达标", "✅ Exempted")
                    : L("✅ 已达标", "✅ Met");
            } else {
                statusText = L("差 %1 学分", "Need %1 cr")
                                 .arg(std::max(0.0, cat.minRequired - doneCr), 0, 'g', -1);
            }
        }

        auto *doneItem   = new QTableWidgetItem(doneText);
        auto *reqItem    = new QTableWidgetItem(reqText);
        auto *statusItem = new QTableWidgetItem(statusText);

        doneItem->setTextAlignment(Qt::AlignCenter);
        reqItem->setTextAlignment(Qt::AlignCenter);
        statusItem->setTextAlignment(Qt::AlignCenter);

        const QColor bgColor = isMet ? QColor(0xF0, 0xFD, 0xF4) : Qt::white;
        const QColor stColor = isMet ? QColor(0x15, 0x80, 0x3D) : QColor(0xB4, 0x53, 0x09);

        for (QTableWidgetItem *it : {nameItem, doneItem, reqItem, statusItem})
            it->setBackground(bgColor);
        statusItem->setForeground(stColor);

        catTable->setItem(row, 0, nameItem);
        catTable->setItem(row, 1, doneItem);
        catTable->setItem(row, 2, reqItem);
        catTable->setItem(row, 3, statusItem);

        if (!keepCatId.isEmpty() && cat.id == keepCatId)
            rowToSelect = row;
    }

    if (rowToSelect < 0 && catTable->rowCount() > 0)
        rowToSelect = 0;
    if (rowToSelect >= 0)
        catTable->selectRow(rowToSelect);

    const QString activeId = currentSelectedCategoryId();
    editCatBtn->setEnabled(!activeId.isEmpty());
    delCatBtn->setEnabled(!activeId.isEmpty() && activeId != kGenEdSummaryId);
}

void CurriculumDialog::refreshCourseTables()
{
    const QString selCatId = currentSelectedCategoryId();
    const bool isGenEdSummary = (selCatId == kGenEdSummaryId);
    const int selIdx = findCategoryIndex(selCatId);
    const bool isHourCat = (selIdx >= 0 && plan.categories[selIdx].unit == "学时");

    editCatBtn->setEnabled(isGenEdSummary || selIdx >= 0);
    delCatBtn->setEnabled(selIdx >= 0);
    assignBtn->setEnabled(isGenEdSummary || selIdx >= 0);
    unassignBtn->setEnabled(isGenEdSummary || selIdx >= 0);

    // 仅当选中按「学时」统计的类别（如劳动教育课）时，展示课程学时列、设置学时按钮及补充学时输入框
    assignedTable->setColumnHidden(3, !isHourCat);
    editHoursBtn->setVisible(isHourCat);
    extraHoursBar->setVisible(isHourCat);
    if (isHourCat) {
        QSignalBlocker hb(extraHoursSpin);
        extraHoursSpin->setValue(plan.categories[selIdx].extraHours);
    }

    QHash<QString, QString> catNames;
    QSet<QString> genEdSeriesIds;
    for (const CurriculumCategory &cat : plan.categories) {
        catNames.insert(cat.id, cat.name);
        if (cat.isGenEdSeries)
            genEdSeriesIds.insert(cat.id);
    }

    assignedTable->setRowCount(0);
    poolTable->setRowCount(0);

    double selPassedCredits = 0.0;
    double selPassedHours   = 0.0;
    int selPassedCount      = 0;
    const bool onlyUnassigned = onlyUnassignedCb->isChecked();

    for (int sIdx = 0; sIdx < semesters.size(); ++sIdx) {
        const Semester &sem = semesters[sIdx];
        const QString semDisp = semesterDisplayName(sem);

        for (int cIdx = 0; cIdx < sem.courses.size(); ++cIdx) {
            const Course &c = sem.courses[cIdx];
            if (c.name.isEmpty() && c.nameEn.isEmpty() && c.credit.isEmpty() && c.score.isEmpty())
                continue;

            const CourseEval ev = evaluateCourse(c);
            const QString cName = courseDisplayName(c);
            const QString effCatId = catNames.contains(c.categoryId) ? c.categoryId : QString();
            const QString scoreText = ev.passed
                ? c.score.trimmed()
                : (c.score.trimmed().isEmpty()
                       ? ev.statusNote
                       : QString("%1 (%2)").arg(c.score.trimmed(), ev.statusNote));

            const bool belongsToCurrent = isGenEdSummary
                ? genEdSeriesIds.contains(effCatId)
                : (!selCatId.isEmpty() && effCatId == selCatId);

            if (belongsToCurrent) {
                if (ev.passed) {
                    selPassedCredits += ev.credit;
                    selPassedHours   += ev.hours;
                    ++selPassedCount;
                }

                int row = assignedTable->rowCount();
                assignedTable->insertRow(row);

                const QString dispCourse = isGenEdSummary
                    ? QString("[%1] %2").arg(catNames.value(effCatId), cName)
                    : cName;

                auto *nIt  = new QTableWidgetItem(dispCourse);
                nIt->setData(Qt::UserRole, sIdx);
                nIt->setData(Qt::UserRole + 1, cIdx);
                auto *smIt = new QTableWidgetItem(semDisp);
                auto *crIt = new QTableWidgetItem(c.credit.trimmed());

                const bool hasHours = !c.hours.trimmed().isEmpty();
                auto *hrIt = new QTableWidgetItem(
                    hasHours ? L("%1 学时", "%1 hrs").arg(c.hours.trimmed())
                             : L("双击设置", "Double-click"));
                hrIt->setToolTip(L("双击此单元格或点击下方「设置课程学时」按钮修改学时",
                                   "Double-click or use 'Set Course Hours' below to edit hours"));

                auto *scIt = new QTableWidgetItem(scoreText);
                crIt->setTextAlignment(Qt::AlignCenter);
                hrIt->setTextAlignment(Qt::AlignCenter);
                scIt->setTextAlignment(Qt::AlignCenter);

                if (!hasHours)
                    hrIt->setForeground(QColor(0xB4, 0x53, 0x09));
                else
                    hrIt->setForeground(QColor(0x1D, 0x4E, 0xD8));

                if (!ev.passed) {
                    for (QTableWidgetItem *it : {nIt, smIt, crIt, hrIt, scIt})
                        it->setForeground(QColor(0x94, 0xA3, 0xB8));
                }

                assignedTable->setItem(row, 0, nIt);
                assignedTable->setItem(row, 1, smIt);
                assignedTable->setItem(row, 2, crIt);
                assignedTable->setItem(row, 3, hrIt);
                assignedTable->setItem(row, 4, scIt);
            } else {
                if (onlyUnassigned && !effCatId.isEmpty())
                    continue;

                int row = poolTable->rowCount();
                poolTable->insertRow(row);

                auto *nIt  = new QTableWidgetItem(cName);
                nIt->setData(Qt::UserRole, sIdx);
                nIt->setData(Qt::UserRole + 1, cIdx);
                auto *smIt = new QTableWidgetItem(semDisp);
                auto *crIt = new QTableWidgetItem(c.credit.trimmed());
                auto *scIt = new QTableWidgetItem(scoreText);
                auto *catIt = new QTableWidgetItem(
                    effCatId.isEmpty() ? L("未分类", "Unassigned") : catNames.value(effCatId));

                crIt->setTextAlignment(Qt::AlignCenter);
                scIt->setTextAlignment(Qt::AlignCenter);
                if (effCatId.isEmpty())
                    catIt->setForeground(QColor(0xB4, 0x53, 0x09));
                else
                    catIt->setForeground(QColor(0x47, 0x55, 0x69));

                if (!ev.passed) {
                    for (QTableWidgetItem *it : {nIt, smIt, crIt, scIt})
                        it->setForeground(QColor(0x94, 0xA3, 0xB8));
                }

                poolTable->setItem(row, 0, nIt);
                poolTable->setItem(row, 1, smIt);
                poolTable->setItem(row, 2, crIt);
                poolTable->setItem(row, 3, scIt);
                poolTable->setItem(row, 4, catIt);
            }
        }
    }

    if (isGenEdSummary) {
        const double reqTotal = (plan.genEdMinTotal > 0.0) ? plan.genEdMinTotal : 12.0;
        selectedCatLabel->setText(
            L("当前选中：1-8 通识教育课（四类总计）  —  已完成 %1 / 总要求 %2 学分（可直接选中下方 Ⅰ~Ⅳ 系列添加课程）",
              "Selected: 1-8 General Ed (4-Series Total)  —  Completed %1 / Min %2 cr")
                .arg(selPassedCredits, 0, 'g', -1)
                .arg(reqTotal, 0, 'g', -1));
    } else if (selIdx >= 0) {
        const CurriculumCategory &cat = plan.categories[selIdx];
        if (cat.unit == "门") {
            selectedCatLabel->setText(
                L("当前类别：%1  —  已完成 %2 / 最低要求 %3 门（共 %4 学分）",
                  "Selected: %1  —  Completed %2 / Min %3 course(s) (%4 cr total)")
                    .arg(cat.name)
                    .arg(selPassedCount)
                    .arg(cat.minRequired, 0, 'g', -1)
                    .arg(selPassedCredits, 0, 'g', -1));
        } else if (cat.unit == "学时") {
            const double totalHrs = selPassedHours + cat.extraHours;
            selectedCatLabel->setText(
                L("当前类别：%1  —  已完成 %2 / 最低要求 %3 学时（课程 %4 学分）",
                  "Selected: %1  —  Completed %2 / Min %3 hrs (%4 course cr)")
                    .arg(cat.name)
                    .arg(totalHrs, 0, 'g', -1)
                    .arg(cat.minRequired, 0, 'g', -1)
                    .arg(selPassedCredits, 0, 'g', -1));
        } else {
            selectedCatLabel->setText(
                L("当前类别：%1  —  已完成 %2 / 最低要求 %3 学分",
                  "Selected: %1  —  Completed %2 / Min %3 cr")
                    .arg(cat.name)
                    .arg(selPassedCredits, 0, 'g', -1)
                    .arg(cat.minRequired, 0, 'g', -1));
        }
    } else {
        selectedCatLabel->setText(
            L("请先在左侧选择或创建一个课程类别",
              "Select or create a category on the left first"));
    }
}
