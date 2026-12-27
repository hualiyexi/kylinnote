#include "Recurrence.h"

#include <QSet>
#include <QStringList>
#include <algorithm>

namespace kl {
namespace recurrence {
namespace {

bool fail(QString *error, const QString &message)
{
    if (error) *error = message;
    return false;
}

QStringList splitKeepEmpty(const QString &text, QChar separator)
{
    return text.split(separator);
}

bool parseDecimal(const QString &text, qint64 minimum, qint64 maximum, qint64 *out)
{
    if (text.isEmpty()) return false;
    for (const QChar ch : text)
        if (ch < QLatin1Char('0') || ch > QLatin1Char('9')) return false;
    bool ok = false;
    const qint64 value = text.toLongLong(&ok);
    if (!ok || value < minimum || value > maximum) return false;
    // Reject leading zeroes so the canonical form is unique.
    if (QString::number(value) != text) return false;
    *out = value;
    return true;
}

int weekdayFromCode(const QString &code)
{
    static const char *const names[] = {"MO", "TU", "WE", "TH", "FR", "SA", "SU"};
    for (int i = 0; i < 7; ++i)
        if (code == QLatin1String(names[i])) return i + 1;
    return 0;
}

QString weekdayCode(int weekday)
{
    static const char *const names[] = {"MO", "TU", "WE", "TH", "FR", "SA", "SU"};
    return weekday >= 1 && weekday <= 7 ? QString::fromLatin1(names[weekday - 1]) : QString();
}

bool parseRruleBody(const QString &body, Rule *rule, QString *error)
{
    Rule parsed;
    parsed.kind = Kind::Rrule;
    const QStringList parts = splitKeepEmpty(body, QLatin1Char(';'));
    if (parts.isEmpty()) return fail(error, QStringLiteral("重复规则为空"));
    QSet<QString> seen;
    bool hasFrequency = false;
    bool hasByDay = false;
    for (const QString &part : parts) {
        if (part.isEmpty()) return fail(error, QStringLiteral("重复规则包含空片段"));
        const int equals = part.indexOf(QLatin1Char('='));
        if (equals <= 0 || equals == part.size() - 1)
            return fail(error, QStringLiteral("重复规则字段格式非法"));
        const QString key = part.left(equals).toUpper();
        const QString value = part.mid(equals + 1).toUpper();
        if (seen.contains(key)) return fail(error, QStringLiteral("重复规则字段重复"));
        seen.insert(key);
        if (key == QStringLiteral("FREQ")) {
            if (value != QStringLiteral("DAILY") && value != QStringLiteral("WEEKLY")
                && value != QStringLiteral("MONTHLY") && value != QStringLiteral("YEARLY"))
                return fail(error, QStringLiteral("重复规则 FREQ 非法"));
            parsed.frequency = value;
            hasFrequency = true;
        } else if (key == QStringLiteral("INTERVAL")) {
            qint64 interval = 0;
            if (!parseDecimal(value, 1, 999, &interval))
                return fail(error, QStringLiteral("重复规则 INTERVAL 必须为 1..999 的整数"));
            parsed.interval = static_cast<int>(interval);
        } else if (key == QStringLiteral("BYDAY")) {
            hasByDay = true;
            const QStringList days = splitKeepEmpty(value, QLatin1Char(','));
            if (days.isEmpty()) return fail(error, QStringLiteral("BYDAY 不能为空"));
            bool used[8] = {false, false, false, false, false, false, false, false};
            QVector<int> weekdays;
            for (const QString &day : days) {
                const int weekday = weekdayFromCode(day);
                if (weekday == 0) return fail(error, QStringLiteral("BYDAY 包含无效星期"));
                if (used[weekday]) return fail(error, QStringLiteral("BYDAY 包含重复星期"));
                used[weekday] = true;
                weekdays.append(weekday);
            }
            std::sort(weekdays.begin(), weekdays.end());
            parsed.byDay = weekdays;
        } else if (key == QStringLiteral("TT_SKIP")) {
            const QStringList tokens = splitKeepEmpty(value, QLatin1Char(','));
            if (tokens.isEmpty()) return fail(error, QStringLiteral("TT_SKIP 不能为空"));
            bool hasHoliday = false, hasWeekend = false, hasOfficialWorkday = false;
            for (const QString &token : tokens) {
                if (token == QStringLiteral("HOLIDAY")) {
                    if (hasHoliday) return fail(error, QStringLiteral("TT_SKIP 包含重复项"));
                    hasHoliday = true;
                } else if (token == QStringLiteral("WEEKEND")) {
                    if (hasWeekend) return fail(error, QStringLiteral("TT_SKIP 包含重复项"));
                    hasWeekend = true;
                } else if (token == QStringLiteral("OFFICIAL_WORKDAY")) {
                    if (hasOfficialWorkday) return fail(error, QStringLiteral("TT_SKIP 包含重复项"));
                    hasOfficialWorkday = true;
                } else {
                    return fail(error, QStringLiteral("TT_SKIP 包含不支持的取值"));
                }
            }
            if (hasOfficialWorkday) {
                if (hasHoliday || hasWeekend || tokens.size() != 1)
                    return fail(error, QStringLiteral("TT_SKIP=OFFICIAL_WORKDAY 不能与其他项组合"));
                parsed.skipOfficialWorkday = true;
            } else if (hasHoliday) {
                // HOLIDAY alone or HOLIDAY,WEEKEND in either input order.
                parsed.skipHoliday = true;
                parsed.skipWeekend = hasWeekend;
            } else {
                // Bare WEEKEND is not part of the supported set.
                return fail(error, QStringLiteral("TT_SKIP 包含不支持的取值"));
            }
        } else {
            return fail(error, QStringLiteral("重复规则包含不支持的扩展"));
        }
    }
    if (!hasFrequency || parsed.frequency.isEmpty())
        return fail(error, QStringLiteral("重复规则缺少 FREQ"));
    if (hasByDay && parsed.frequency != QStringLiteral("WEEKLY"))
        return fail(error, QStringLiteral("BYDAY 仅支持每周重复"));
    if (parsed.byDay.isEmpty()) parsed.byDay.clear();
    *rule = parsed;
    return true;
}

bool parseEruleBody(const QString &body, Rule *rule, QString *error)
{
    Rule parsed;
    parsed.kind = Kind::ForgettingCurve;
    const QStringList parts = splitKeepEmpty(body, QLatin1Char(';'));
    if (parts.isEmpty()) return fail(error, QStringLiteral("高级重复规则为空"));
    QSet<QString> seen;
    bool hasName = false, hasCycle = false;
    for (const QString &part : parts) {
        if (part.isEmpty()) return fail(error, QStringLiteral("高级重复规则包含空片段"));
        const int equals = part.indexOf(QLatin1Char('='));
        if (equals <= 0 || equals == part.size() - 1)
            return fail(error, QStringLiteral("高级重复规则字段格式非法"));
        const QString key = part.left(equals).toUpper();
        const QString value = part.mid(equals + 1).toUpper();
        if (seen.contains(key)) return fail(error, QStringLiteral("高级重复规则字段重复"));
        seen.insert(key);
        if (key == QStringLiteral("NAME")) {
            if (value != QStringLiteral("FORGETTINGCURVE"))
                return fail(error, QStringLiteral("高级重复规则 NAME 非法"));
            hasName = true;
        } else if (key == QStringLiteral("CYCLE")) {
            qint64 cycle = 0;
            if (!parseDecimal(value, 0, 999999999LL, &cycle))
                return fail(error, QStringLiteral("高级重复规则 CYCLE 非法"));
            parsed.cycle = static_cast<int>(cycle);
            hasCycle = true;
        } else {
            return fail(error, QStringLiteral("高级重复规则包含不支持的字段"));
        }
    }
    if (!hasName || !hasCycle)
        return fail(error, QStringLiteral("高级重复规则缺少 NAME 或 CYCLE"));
    *rule = parsed;
    return true;
}

bool isForgettingRule(const Rule &rule)
{
    return rule.kind == Kind::ForgettingCurve;
}

bool skipCandidate(const Rule &rule, const QDate &date, HolidayCoverage coverage)
{
    const bool weekend = date.dayOfWeek() == Qt::Saturday || date.dayOfWeek() == Qt::Sunday;
    if (rule.skipHoliday && coverage == HolidayCoverage::Holiday) return true;
    if (rule.skipWeekend && weekend && coverage != HolidayCoverage::Workday) return true;
    if (rule.skipOfficialWorkday) {
        // A make-up weekend (coverage Workday) is an official workday; a
        // statutory holiday is never one even when it falls on a weekday.
        const bool officialWorkday = coverage == HolidayCoverage::Workday
            || (coverage == HolidayCoverage::Ordinary && !weekend);
        if (officialWorkday) return true;
    }
    return false;
}

QDate nextCandidate(const QDate &from, const Rule &rule, int anchorDay, const QDate &seriesStart)
{
    if (!from.isValid()) return QDate();
    if (rule.kind != Kind::Rrule) return QDate();
    const int interval = qMax(1, rule.interval);
    if (rule.frequency == QStringLiteral("DAILY")) {
        if (from.year() > 9999 || from.addDays(interval).year() > 9999) return QDate();
        return from.addDays(interval);
    }
    if (rule.frequency == QStringLiteral("WEEKLY")) {
        if (rule.byDay.isEmpty()) {
            if (from.year() > 9999 || from.addDays(qint64(7) * interval).year() > 9999) return QDate();
            return from.addDays(qint64(7) * interval);
        }
        const QDate start = seriesStart.isValid() ? seriesStart : from;
        const QDate anchorWeek = start.addDays(1 - start.dayOfWeek());
        const QDate currentWeek = from.addDays(1 - from.dayOfWeek());
        const qint64 weeksSince = anchorWeek.daysTo(currentWeek) / 7;
        if (weeksSince >= 0 && weeksSince % interval == 0) {
            for (const int weekday : rule.byDay) {
                const QDate candidate = currentWeek.addDays(weekday - 1);
                if (candidate > from) return candidate;
            }
        }
        qint64 nextIndex = 0;
        if (weeksSince < 0) {
            nextIndex = 0;
        } else {
            nextIndex = (weeksSince / interval + 1) * interval;
        }
        QDate week = anchorWeek.addDays(nextIndex * 7);
        QDate candidate = week.addDays(rule.byDay.first() - 1);
        if (candidate <= from) {
            nextIndex += interval;
            week = anchorWeek.addDays(nextIndex * 7);
            candidate = week.addDays(rule.byDay.first() - 1);
        }
        return candidate.year() <= 9999 ? candidate : QDate();
    }
    if (rule.frequency == QStringLiteral("MONTHLY")) {
        const int zeroMonth = (from.month() - 1) + interval;
        const int year = from.year() + zeroMonth / 12;
        const int month = zeroMonth % 12 + 1;
        if (year > 9999) return QDate();
        const QDate first(year, month, 1);
        const QDate start = seriesStart.isValid() ? seriesStart : from;
        const int anchor = anchorDay > 0 ? anchorDay : start.day();
        const int day = qMin(anchor > 0 ? anchor : from.day(), first.daysInMonth());
        return QDate(year, month, day);
    }
    if (rule.frequency == QStringLiteral("YEARLY")) {
        const QDate anchor = seriesStart.isValid() ? seriesStart : from;
        const int anchorMonth = anchor.month();
        const int anchorDayOfMonth = anchorDay > 0 ? anchorDay : anchor.day();
        const int year = from.year() + interval;
        if (year > 9999) return QDate();
        const int day = qMin(anchorDayOfMonth, QDate(year, anchorMonth, 1).daysInMonth());
        return QDate(year, anchorMonth, day);
    }
    return QDate();
}

} // namespace

bool parse(const QString &text, Rule *rule, QString *error)
{
    if (!rule) return fail(error, QStringLiteral("输出规则不能为空"));
    if (error) error->clear();
    const QString value = text.trimmed();
    if (value.isEmpty() || value == QStringLiteral("none")) {
        *rule = Rule();
        return true;
    }
    if (value == QStringLiteral("daily") || value == QStringLiteral("weekly")
        || value == QStringLiteral("monthly") || value == QStringLiteral("yearly")) {
        Rule parsed;
        parsed.kind = Kind::Rrule;
        parsed.frequency = value.toUpper();
        parsed.interval = 1;
        *rule = parsed;
        return true;
    }
    if (value.startsWith(QStringLiteral("RRULE:"), Qt::CaseInsensitive)) {
        Rule parsed;
        if (!parseRruleBody(value.mid(6), &parsed, error)) return false;
        *rule = parsed;
        return true;
    }
    if (value.startsWith(QStringLiteral("ERULE:"), Qt::CaseInsensitive)) {
        Rule parsed;
        if (!parseEruleBody(value.mid(6), &parsed, error)) return false;
        *rule = parsed;
        return true;
    }
    if (value.startsWith(QStringLiteral("NAME="), Qt::CaseInsensitive)) {
        Rule parsed;
        if (!parseEruleBody(value, &parsed, error)) return false;
        *rule = parsed;
        return true;
    }
    if (value.startsWith(QStringLiteral("FREQ="), Qt::CaseInsensitive)) {
        Rule parsed;
        if (!parseRruleBody(value, &parsed, error)) return false;
        *rule = parsed;
        return true;
    }
    return fail(error, QStringLiteral("重复规则非法或包含未支持的扩展"));
}

QString canonical(const Rule &rule)
{
    if (rule.kind == Kind::None) return QString();
    if (rule.kind == Kind::ForgettingCurve)
        return QStringLiteral("NAME=FORGETTINGCURVE;CYCLE=%1").arg(rule.cycle);
    QStringList parts;
    parts.append(QStringLiteral("FREQ=%1").arg(rule.frequency));
    parts.append(QStringLiteral("INTERVAL=%1").arg(qMax(1, rule.interval)));
    if (!rule.byDay.isEmpty()) {
        QStringList days;
        for (const int weekday : rule.byDay) days.append(weekdayCode(weekday));
        parts.append(QStringLiteral("BYDAY=%1").arg(days.join(QLatin1Char(','))));
    }
    if (rule.skipOfficialWorkday) {
        parts.append(QStringLiteral("TT_SKIP=OFFICIAL_WORKDAY"));
    } else if (rule.skipHoliday) {
        parts.append(rule.skipWeekend ? QStringLiteral("TT_SKIP=HOLIDAY,WEEKEND")
                                      : QStringLiteral("TT_SKIP=HOLIDAY"));
    }
    return parts.join(QLatin1Char(';'));
}

QString displayName(const Rule &rule)
{
    if (rule.kind == Kind::None) return QStringLiteral("none");
    if (rule.kind == Kind::ForgettingCurve) return canonical(rule);
    if (rule.interval == 1 && rule.byDay.isEmpty() && !rule.skipHoliday
        && !rule.skipWeekend && !rule.skipOfficialWorkday)
        return rule.frequency.toLower();
    return canonical(rule);
}

bool usesCalendar(const Rule &rule)
{
    return rule.skipHoliday || rule.skipWeekend || rule.skipOfficialWorkday;
}

bool validateDateCoverage(const Rule &rule, const QDate &date, QString *error)
{
    if (error) error->clear();
    if (!usesCalendar(rule)) return true;
    if (!date.isValid()) return fail(error, QStringLiteral("重复任务日期无效"));
    if (chineseHolidayCoverage(date) == HolidayCoverage::Unknown)
        return fail(error, QStringLiteral("该年份缺少法定节假日数据，无法应用节假日相关重复规则"));
    return true;
}

qint64 forgettingCurveOffsetDays(int cycle)
{
    static const qint64 kEarly[] = {0, 1, 3, 6, 14, 29, 44}; // day 1,2,4,7,15,30,45
    if (cycle < 0) return -1;
    if (cycle <= 6) return kEarly[cycle];
    return 44 + qint64(cycle - 6) * 15; // day 60,75,90...
}

bool nextDate(const QDate &current, const Rule &rule, int anchorDay, const QDate &seriesStart,
              int currentCycle, QDate *next, QString *error)
{
    if (error) error->clear();
    if (!next) return fail(error, QStringLiteral("输出日期不能为空"));
    *next = QDate();
    if (!current.isValid()) return fail(error, QStringLiteral("当前重复日期无效"));
    if (rule.kind == Kind::None) return fail(error, QStringLiteral("非重复任务没有下一日期"));

    if (rule.kind == Kind::ForgettingCurve) {
        if (currentCycle < 0 || currentCycle >= 999999999)
            return fail(error, QStringLiteral("记忆曲线周期超出范围"));
        const int nextCycle = currentCycle + 1;
        const qint64 offset = forgettingCurveOffsetDays(nextCycle);
        if (offset < 0) return fail(error, QStringLiteral("记忆曲线周期超出范围"));
        const QDate start = seriesStart.isValid() ? seriesStart : current;
        const QDate candidate = start.addDays(offset);
        if (!candidate.isValid() || candidate.year() > 9999)
            return fail(error, QStringLiteral("下一重复日期超出范围"));
        *next = candidate;
        return true;
    }

    if (rule.frequency != QStringLiteral("DAILY") && rule.frequency != QStringLiteral("WEEKLY")
        && rule.frequency != QStringLiteral("MONTHLY") && rule.frequency != QStringLiteral("YEARLY"))
        return fail(error, QStringLiteral("重复规则 FREQ 非法"));
    if (rule.interval < 1 || rule.interval > 999)
        return fail(error, QStringLiteral("重复规则 INTERVAL 必须为 1..999 的整数"));
    for (const int weekday : rule.byDay)
        if (weekday < 1 || weekday > 7) return fail(error, QStringLiteral("BYDAY 包含无效星期"));

    const QDate start = seriesStart.isValid() ? seriesStart : current;
    QDate candidate = nextCandidate(current, rule, anchorDay, start);
    if (!candidate.isValid() || candidate <= current)
        return fail(error, QStringLiteral("下一重复日期超出范围"));
    int guard = 0;
    while (usesCalendar(rule)) {
        if (++guard > 20000) return fail(error, QStringLiteral("重复规则无法在有效日期内计算"));
        const HolidayCoverage coverage = chineseHolidayCoverage(candidate);
        if (coverage == HolidayCoverage::Unknown)
            return fail(error, QStringLiteral("该年份缺少法定节假日数据，无法应用节假日相关重复规则"));
        if (!skipCandidate(rule, candidate, coverage)) break;
        candidate = nextCandidate(candidate, rule, anchorDay, start);
        if (!candidate.isValid() || candidate.year() > 9999)
            return fail(error, QStringLiteral("下一重复日期超出范围"));
    }
    *next = candidate;
    return true;
}

} // namespace recurrence
} // namespace kl
