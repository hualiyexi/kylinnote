#ifndef KYLINMEMO_RECURRENCE_H
#define KYLINMEMO_RECURRENCE_H

#include "ChineseHolidaysGenerated.h"

#include <QDate>
#include <QString>
#include <QVector>

namespace kl {
namespace recurrence {

enum class Kind { None, Rrule, ForgettingCurve };

// Parsed local recurrence rule. Storage always uses canonical() (without
// RRULE:/ERULE: prefixes), matching the existing database column style.
struct Rule {
    Kind kind = Kind::None;
    QString frequency;              // DAILY / WEEKLY / MONTHLY / YEARLY
    int interval = 1;               // 1..999
    QVector<int> byDay;             // Qt::Monday(1)..Qt::Sunday(7), sorted
    bool skipHoliday = false;       // TT_SKIP includes HOLIDAY
    bool skipWeekend = false;       // TT_SKIP includes WEEKEND
    bool skipOfficialWorkday = false; // TT_SKIP=OFFICIAL_WORKDAY
    int cycle = 0;                  // ERULE CYCLE, 0-based
};

bool parse(const QString &text, Rule *rule, QString *error = nullptr);
QString canonical(const Rule &rule);
QString displayName(const Rule &rule);
bool usesCalendar(const Rule &rule);

// Unknown holiday years are errors; they must never be treated as ordinary days.
bool validateDateCoverage(const Rule &rule, const QDate &date, QString *error = nullptr);

// Forgetting-curve offsets relative to the series start: day 1,2,4,7,15,30,45,60...
// Cycle 0 is the start day itself (day 1).
qint64 forgettingCurveOffsetDays(int cycle);

// nextDate computes the next occurrence date after current.
// - anchorDay: series anchor day (month end / leap-day restoration, 0 = derive)
// - seriesStart: original series start date in the series calendar/timezone
// - currentCycle: entity recurrenceCycle for ERULE rules
bool nextDate(const QDate &current, const Rule &rule, int anchorDay, const QDate &seriesStart,
              int currentCycle, QDate *next, QString *error = nullptr);

} // namespace recurrence
} // namespace kl

#endif // KYLINMEMO_RECURRENCE_H
