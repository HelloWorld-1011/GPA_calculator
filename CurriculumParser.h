#ifndef CURRICULUMPARSER_H
#define CURRICULUMPARSER_H

#include <QString>
#include <QVector>

// 大类毕业学分要求（如 "1. 公共基础课程：45～51 学分"）
struct CurriculumGroup {
    QString code;               // 大类编号，如 "1", "2", "3"
    QString name;               // 大类名称，如 "公共基础课程"
    double  minCredits = 0.0;   // 最低学分要求（区间取下限，如 45）
    QString rawReqText;         // 原文要求描述，如 "45～51 学分"
};

// 具体课程类别要求（如 "1-1 大学英语：2～8 学分"、"2-1 专业基础课：19 学分"）
struct CurriculumCategory {
    QString id;                 // 唯一标识，如 "1-1", "1-8-1", "2-1", "custom_1"
    QString groupCode;          // 所属大类编号，如 "1", "2", "3"（可为空）
    QString name;               // 显示名称，如 "1-1 大学英语"
    double  minRequired = 0.0;  // 最低要求数值（区间取下限，如 2）
    QString unit = "学分";      // 单位："学分" | "门" | "学时"
    QString rawReqText;         // PDF 原文要求，如 "2～8 学分"、"1 门"
    bool    isGenEdSeries = false; // 是否属于通识教育课四个系列之一
    double  extraHours    = 0.0;   // 课外/实践直接录入的补充学时（用于按学时统计的类别）
};

// 一份培养方案的毕业学分要求结构
struct CurriculumPlan {
    QString majorName;              // 专业名称，如 "软件工程专业"
    double  minTotalCredits = 0.0;  // 毕业最低总学分，如 140 或 131
    QString rawTotalText;           // 毕业总学分原文，如 "140" 或 "131～137"
    double  genEdMinTotal   = 0.0;  // 通识教育课四类合计最低总学分（如 12）
    QVector<CurriculumGroup>    groups;
    QVector<CurriculumCategory> categories;

    bool isEmpty() const { return categories.isEmpty() && minTotalCredits <= 0.0; }
};

class CurriculumParser
{
public:
    // 从 PDF 文件提取全文并解析「毕业要求」中的毕业总学分与各类课程最低要求
    // 成功返回 true；失败返回 false 并在 errorMsg 中写入原因
    static bool parsePdfFile(const QString &filePath,
                             CurriculumPlan &outPlan,
                             QString &errorMsg,
                             bool english = false);

    // 从已提取的纯文本中解析培养方案毕业要求
    static bool parseFromText(const QString &fullText,
                              CurriculumPlan &outPlan,
                              QString &errorMsg,
                              bool english = false);

    // 从文字版 PDF 提取按页面/坐标排好序的 UTF-8 文本
    static QString extractPdfText(const QString &filePath, QString &errorMsg, bool english = false);
};

#endif // CURRICULUMPARSER_H
