#include "FilterSpec.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QJsonValue>
#include <QSet>
#include <QStringList>

#include <cmath>

namespace kl {
namespace filterspec {
namespace {

constexpr int kFilterVersion = 1;
constexpr int kMaxNodes = 100;
constexpr int kMaxDepth = 5;
constexpr int kMaxString = 500;
constexpr int kMaxArray = 100;

const QSet<QString> kNormalKeys = {
    QStringLiteral("version"), QStringLiteral("mode"), QStringLiteral("listIds"),
    QStringLiteral("tags"), QStringLiteral("date"), QStringLiteral("startDate"),
    QStringLiteral("endDate"), QStringLiteral("priorities"), QStringLiteral("kinds"),
    QStringLiteral("status"), QStringLiteral("keyword"),
};
const QSet<QString> kAdvancedKeys = {
    QStringLiteral("version"), QStringLiteral("mode"), QStringLiteral("root"),
};
const QSet<QString> kGroupKeys = {
    QStringLiteral("id"), QStringLiteral("op"), QStringLiteral("children"),
};
const QSet<QString> kLeafKeys = {
    QStringLiteral("id"), QStringLiteral("field"), QStringLiteral("operator"), QStringLiteral("value"),
};
const QSet<QString> kRangeKeys = {
    QStringLiteral("start"), QStringLiteral("end"),
};

const QStringList kDatePresets = {
    QStringLiteral("any"), QStringLiteral("none"), QStringLiteral("today"),
    QStringLiteral("tomorrow"), QStringLiteral("week"), QStringLiteral("overdue"),
};
const QStringList kKinds = {QStringLiteral("task"), QStringLiteral("note")};
const QStringList kNormalStatuses = {
    QStringLiteral("any"), QStringLiteral("active"), QStringLiteral("completed"), QStringLiteral("abandoned"),
};
const QStringList kConditionStatuses = {
    QStringLiteral("active"), QStringLiteral("completed"), QStringLiteral("abandoned"),
};
const QStringList kAdvancedFields = {
    QStringLiteral("list"), QStringLiteral("tag"), QStringLiteral("date"), QStringLiteral("priority"),
    QStringLiteral("kind"), QStringLiteral("status"), QStringLiteral("text"),
};
const QStringList kOperators = {
    QStringLiteral("equals"), QStringLiteral("notEquals"), QStringLiteral("contains"), QStringLiteral("notContains"),
    QStringLiteral("before"), QStringLiteral("after"), QStringLiteral("range"), QStringLiteral("in"),
    QStringLiteral("notIn"),
};

bool fail(QString *error, const QString &message)
{
    if (error) *error = message;
    return false;
}

bool checkUnknownKeys(const QJsonObject &object, const QSet<QString> &allowed, const QString &label,
                      QString *error)
{
    const QStringList keys = object.keys();
    for (const QString &key : keys) {
        if (!allowed.contains(key)) {
            return fail(error, label + QStringLiteral("包含未知字段「") + key + QStringLiteral("」"));
        }
    }
    return true;
}

bool isLeapYear(int year)
{
    return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

bool isValidDate(const QString &text)
{
    if (text.size() != 10) return false;
    for (int index = 0; index < 10; ++index) {
        if (index == 4 || index == 7) {
            if (text.at(index) != QLatin1Char('-')) return false;
            continue;
        }
        const ushort code = text.at(index).unicode();
        if (code < '0' || code > '9') return false;
    }
    const int year = text.mid(0, 4).toInt();
    const int month = text.mid(5, 2).toInt();
    const int day = text.mid(8, 2).toInt();
    if (year < 1000 || month < 1 || month > 12 || day < 1) return false;
    static const int daysInMonth[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const int limit = month == 2 && isLeapYear(year) ? 29 : daysInMonth[month - 1];
    return day <= limit;
}

bool parseOptionalText(const QJsonValue &value, const QString &label, QString *out, QString *error)
{
    if (!value.isString()) return fail(error, label + QStringLiteral("必须是字符串"));
    const QString text = value.toString().trimmed();
    if (text.size() > kMaxString) {
        return fail(error, label + QStringLiteral("不能超过 %1 个字符").arg(kMaxString));
    }
    *out = text;
    return true;
}

bool parseNonEmptyString(const QJsonValue &value, const QString &label, QString *out, QString *error)
{
    if (!parseOptionalText(value, label, out, error)) return false;
    if (out->isEmpty()) return fail(error, label + QStringLiteral("不能为空"));
    return true;
}

bool parseChoice(const QJsonValue &value, const QStringList &choices, const QString &label, QString *out,
                 QString *error)
{
    if (value.isString() && choices.contains(value.toString())) {
        *out = value.toString();
        return true;
    }
    return fail(error, label + QStringLiteral("必须是 ") + choices.join(QStringLiteral("、"))
                           + QStringLiteral(" 之一"));
}

bool parseStringList(const QJsonValue &value, const QString &label, bool caseInsensitive, bool allowEmpty,
                     QJsonArray *out, QString *error)
{
    if (!value.isArray()) return fail(error, label + QStringLiteral("必须是字符串数组"));
    const QJsonArray raw = value.toArray();
    if (raw.size() > kMaxArray) {
        return fail(error, label + QStringLiteral("最多包含 %1 项").arg(kMaxArray));
    }
    if (!allowEmpty && raw.isEmpty()) return fail(error, label + QStringLiteral("至少需要一项"));
    QJsonArray result;
    QSet<QString> seen;
    for (const QJsonValue &item : raw) {
        QString text;
        if (!parseNonEmptyString(item, label + QStringLiteral("中的项"), &text, error)) return false;
        const QString key = caseInsensitive ? text.toLower() : text;
        if (seen.contains(key)) continue;
        seen.insert(key);
        result.append(text);
    }
    *out = result;
    return true;
}

bool parseChoiceList(const QJsonValue &value, const QStringList &choices, const QString &label, bool allowEmpty,
                     QJsonArray *out, QString *error)
{
    if (!value.isArray()) return fail(error, label + QStringLiteral("必须是数组"));
    const QJsonArray raw = value.toArray();
    if (raw.size() > kMaxArray) {
        return fail(error, label + QStringLiteral("最多包含 %1 项").arg(kMaxArray));
    }
    if (!allowEmpty && raw.isEmpty()) return fail(error, label + QStringLiteral("至少需要一项"));
    QJsonArray result;
    QSet<QString> seen;
    for (const QJsonValue &item : raw) {
        QString choice;
        if (!parseChoice(item, choices, label, &choice, error)) return false;
        if (seen.contains(choice)) continue;
        seen.insert(choice);
        result.append(choice);
    }
    *out = result;
    return true;
}

bool parsePriority(const QJsonValue &value, const QString &label, int *out, QString *error)
{
    if (!value.isDouble()) return fail(error, label + QStringLiteral("必须是 0 到 3 的整数"));
    const double number = value.toDouble();
    if (!std::isfinite(number) || std::floor(number) != number || number < 0.0 || number > 3.0) {
        return fail(error, label + QStringLiteral("必须是 0 到 3 的整数"));
    }
    *out = static_cast<int>(number);
    return true;
}

bool parsePriorityList(const QJsonValue &value, const QString &label, bool allowEmpty, QJsonArray *out,
                       QString *error)
{
    if (!value.isArray()) return fail(error, label + QStringLiteral("必须是数字数组"));
    const QJsonArray raw = value.toArray();
    if (raw.size() > kMaxArray) {
        return fail(error, label + QStringLiteral("最多包含 %1 项").arg(kMaxArray));
    }
    if (!allowEmpty && raw.isEmpty()) return fail(error, label + QStringLiteral("至少需要一项"));
    QJsonArray result;
    QSet<int> seen;
    for (const QJsonValue &item : raw) {
        int priority = 0;
        if (!parsePriority(item, label, &priority, error)) return false;
        if (seen.contains(priority)) continue;
        seen.insert(priority);
        result.append(priority);
    }
    *out = result;
    return true;
}

bool parseDateValue(const QJsonValue &value, const QString &label, bool optional, QString *out, QString *error)
{
    if (!value.isString()) return fail(error, label + QStringLiteral("必须是 YYYY-MM-DD 字符串"));
    const QString text = value.toString().trimmed();
    if (text.isEmpty()) {
        if (optional) {
            *out = QString();
            return true;
        }
        return fail(error, label + QStringLiteral("格式无效，应为 YYYY-MM-DD"));
    }
    if (!isValidDate(text)) return fail(error, label + QStringLiteral("格式无效，应为 YYYY-MM-DD"));
    *out = text;
    return true;
}

bool parseDateRange(const QJsonValue &value, QJsonObject *out, QString *error)
{
    if (!value.isObject()) return fail(error, QStringLiteral("日期范围必须是包含 start 和 end 的对象"));
    const QJsonObject raw = value.toObject();
    if (!checkUnknownKeys(raw, kRangeKeys, QStringLiteral("日期范围"), error)) return false;
    QString start;
    QString end;
    if (!parseDateValue(raw.value(QStringLiteral("start")), QStringLiteral("开始日期"), false, &start, error))
        return false;
    if (!parseDateValue(raw.value(QStringLiteral("end")), QStringLiteral("结束日期"), false, &end, error))
        return false;
    if (start > end) return fail(error, QStringLiteral("开始日期不能晚于结束日期"));
    QJsonObject range;
    range.insert(QStringLiteral("start"), start);
    range.insert(QStringLiteral("end"), end);
    *out = range;
    return true;
}

bool fieldSupportsOperator(const QString &field, const QString &operatorName)
{
    if (field == QLatin1String("list") || field == QLatin1String("priority")
        || field == QLatin1String("kind") || field == QLatin1String("status")) {
        return operatorName == QLatin1String("equals") || operatorName == QLatin1String("notEquals")
            || operatorName == QLatin1String("in") || operatorName == QLatin1String("notIn");
    }
    if (field == QLatin1String("tag")) {
        return operatorName == QLatin1String("equals") || operatorName == QLatin1String("notEquals")
            || operatorName == QLatin1String("contains") || operatorName == QLatin1String("notContains")
            || operatorName == QLatin1String("in") || operatorName == QLatin1String("notIn");
    }
    if (field == QLatin1String("date")) {
        return operatorName == QLatin1String("equals") || operatorName == QLatin1String("notEquals")
            || operatorName == QLatin1String("before") || operatorName == QLatin1String("after")
            || operatorName == QLatin1String("range");
    }
    if (field == QLatin1String("text")) {
        return operatorName == QLatin1String("contains") || operatorName == QLatin1String("notContains");
    }
    return false;
}

bool parseConditionValue(const QString &field, const QString &operatorName, const QJsonValue &value,
                         QJsonValue *out, QString *error)
{
    if (field == QLatin1String("list")) {
        if (operatorName == QLatin1String("equals") || operatorName == QLatin1String("notEquals")) {
            QString text;
            if (!parseNonEmptyString(value, QStringLiteral("清单 ID"), &text, error)) return false;
            *out = QJsonValue(text);
            return true;
        }
        QJsonArray array;
        if (!parseStringList(value, QStringLiteral("清单列表"), false, false, &array, error)) return false;
        *out = QJsonValue(array);
        return true;
    }
    if (field == QLatin1String("tag")) {
        if (operatorName == QLatin1String("in") || operatorName == QLatin1String("notIn")) {
            QJsonArray array;
            if (!parseStringList(value, QStringLiteral("标签列表"), true, false, &array, error)) return false;
            *out = QJsonValue(array);
            return true;
        }
        QString text;
        if (!parseNonEmptyString(value, QStringLiteral("标签"), &text, error)) return false;
        *out = QJsonValue(text);
        return true;
    }
    if (field == QLatin1String("date")) {
        if (operatorName == QLatin1String("range")) {
            QJsonObject range;
            if (!parseDateRange(value, &range, error)) return false;
            *out = QJsonValue(range);
            return true;
        }
        QString text;
        if (!parseDateValue(value, QStringLiteral("日期"), false, &text, error)) return false;
        *out = QJsonValue(text);
        return true;
    }
    if (field == QLatin1String("priority")) {
        if (operatorName == QLatin1String("in") || operatorName == QLatin1String("notIn")) {
            QJsonArray array;
            if (!parsePriorityList(value, QStringLiteral("优先级列表"), false, &array, error)) return false;
            *out = QJsonValue(array);
            return true;
        }
        int priority = 0;
        if (!parsePriority(value, QStringLiteral("优先级"), &priority, error)) return false;
        *out = QJsonValue(priority);
        return true;
    }
    if (field == QLatin1String("kind")) {
        if (operatorName == QLatin1String("in") || operatorName == QLatin1String("notIn")) {
            QJsonArray array;
            if (!parseChoiceList(value, kKinds, QStringLiteral("类型列表"), false, &array, error)) return false;
            *out = QJsonValue(array);
            return true;
        }
        QString choice;
        if (!parseChoice(value, kKinds, QStringLiteral("类型"), &choice, error)) return false;
        *out = QJsonValue(choice);
        return true;
    }
    if (field == QLatin1String("status")) {
        if (operatorName == QLatin1String("in") || operatorName == QLatin1String("notIn")) {
            QJsonArray array;
            if (!parseChoiceList(value, kConditionStatuses, QStringLiteral("状态列表"), false, &array, error))
                return false;
            *out = QJsonValue(array);
            return true;
        }
        QString choice;
        if (!parseChoice(value, kConditionStatuses, QStringLiteral("状态"), &choice, error)) return false;
        *out = QJsonValue(choice);
        return true;
    }
    QString text;
    if (!parseNonEmptyString(value, QStringLiteral("文本"), &text, error)) return false;
    *out = QJsonValue(text);
    return true;
}

struct ValidationState {
    int nodes = 0;
};

bool parseNodeId(const QJsonObject &raw, const ValidationState &state, bool looksLikeGroup, QString *out,
                 QString *error)
{
    const QString prefix = looksLikeGroup ? QStringLiteral("group") : QStringLiteral("condition");
    if (!raw.contains(QStringLiteral("id"))) {
        *out = prefix + QLatin1Char('-') + QString::number(state.nodes);
        return true;
    }
    const QJsonValue value = raw.value(QStringLiteral("id"));
    if (!value.isString()) return fail(error, QStringLiteral("条件 id 必须是字符串"));
    const QString id = value.toString().trimmed();
    if (id.isEmpty()) {
        *out = prefix + QLatin1Char('-') + QString::number(state.nodes);
        return true;
    }
    if (id.size() > kMaxString) {
        return fail(error, QStringLiteral("条件 id 不能超过 %1 个字符").arg(kMaxString));
    }
    *out = id;
    return true;
}

bool validateNode(const QJsonValue &rawValue, int depth, ValidationState *state, QJsonObject *out,
                  QString *error)
{
    if (!rawValue.isObject()) return fail(error, QStringLiteral("条件节点必须是对象"));
    const QJsonObject raw = rawValue.toObject();
    state->nodes += 1;
    if (state->nodes > kMaxNodes) {
        return fail(error, QStringLiteral("筛选条件最多包含 %1 个节点").arg(kMaxNodes));
    }

    const bool looksLikeGroup = raw.contains(QStringLiteral("children")) || raw.contains(QStringLiteral("op"));
    QString id;
    if (!parseNodeId(raw, *state, looksLikeGroup, &id, error)) return false;

    if (looksLikeGroup) {
        if (depth > kMaxDepth) {
            return fail(error, QStringLiteral("条件组嵌套不能超过 %1 层").arg(kMaxDepth));
        }
        // QJsonObject is a value tree, so decoded JSON cannot contain cycles.
        // Recursive/deeply nested input is rejected by the group depth limit.
        if (!checkUnknownKeys(raw, kGroupKeys, QStringLiteral("条件组"), error)) return false;
        const QJsonValue opValue = raw.value(QStringLiteral("op"));
        if (!opValue.isString() || (opValue.toString() != QLatin1String("and")
                                    && opValue.toString() != QLatin1String("or"))) {
            return fail(error, QStringLiteral("条件组操作必须是 and 或 or"));
        }
        const QJsonValue childrenValue = raw.value(QStringLiteral("children"));
        if (!childrenValue.isArray()) return fail(error, QStringLiteral("条件组的 children 必须是数组"));
        const QJsonArray rawChildren = childrenValue.toArray();
        if (rawChildren.size() > kMaxArray) {
            return fail(error, QStringLiteral("条件组最多包含 %1 个子节点").arg(kMaxArray));
        }
        QJsonArray children;
        for (const QJsonValue &childValue : rawChildren) {
            QJsonObject child;
            if (!validateNode(childValue, depth + 1, state, &child, error)) return false;
            children.append(child);
        }
        QJsonObject group;
        group.insert(QStringLiteral("id"), id);
        group.insert(QStringLiteral("op"), opValue.toString());
        group.insert(QStringLiteral("children"), children);
        *out = group;
        return true;
    }

    if (!checkUnknownKeys(raw, kLeafKeys, QStringLiteral("条件"), error)) return false;
    const QJsonValue fieldValue = raw.value(QStringLiteral("field"));
    if (!fieldValue.isString()) return fail(error, QStringLiteral("条件字段必须是字符串"));
    const QString field = fieldValue.toString();
    if (!kAdvancedFields.contains(field)) {
        return fail(error, QStringLiteral("未知的筛选字段「") + field + QStringLiteral("」"));
    }
    const QJsonValue operatorValue = raw.value(QStringLiteral("operator"));
    if (!operatorValue.isString()) return fail(error, QStringLiteral("条件操作符必须是字符串"));
    const QString operatorName = operatorValue.toString();
    if (!kOperators.contains(operatorName)) {
        return fail(error, QStringLiteral("未知的操作符「") + operatorName + QStringLiteral("」"));
    }
    if (!fieldSupportsOperator(field, operatorName)) {
        return fail(error, QStringLiteral("字段「") + field + QStringLiteral("」不支持操作符「")
                               + operatorName + QStringLiteral("」"));
    }
    if (!raw.contains(QStringLiteral("value"))) return fail(error, QStringLiteral("条件缺少值"));
    QJsonValue parsedValue;
    if (!parseConditionValue(field, operatorName, raw.value(QStringLiteral("value")), &parsedValue, error))
        return false;
    QJsonObject leaf;
    leaf.insert(QStringLiteral("id"), id);
    leaf.insert(QStringLiteral("field"), field);
    leaf.insert(QStringLiteral("operator"), operatorName);
    leaf.insert(QStringLiteral("value"), parsedValue);
    *out = leaf;
    return true;
}

bool validateNormal(const QJsonObject &raw, QJsonObject *out, QString *error)
{
    if (!checkUnknownKeys(raw, kNormalKeys, QStringLiteral("普通过滤器"), error)) return false;

    QJsonArray listIds;
    if (raw.contains(QStringLiteral("listIds"))) {
        if (!parseStringList(raw.value(QStringLiteral("listIds")), QStringLiteral("清单筛选"), false, true,
                             &listIds, error))
            return false;
    }

    QJsonArray tags;
    if (raw.contains(QStringLiteral("tags"))) {
        if (!parseStringList(raw.value(QStringLiteral("tags")), QStringLiteral("标签筛选"), true, true, &tags,
                             error))
            return false;
    }

    QString date = QStringLiteral("any");
    if (raw.contains(QStringLiteral("date"))) {
        if (!parseChoice(raw.value(QStringLiteral("date")), kDatePresets, QStringLiteral("日期预设"), &date,
                         error))
            return false;
    }

    QString startDate;
    if (raw.contains(QStringLiteral("startDate"))) {
        if (!parseDateValue(raw.value(QStringLiteral("startDate")), QStringLiteral("开始日期"), true, &startDate,
                            error))
            return false;
    }

    QString endDate;
    if (raw.contains(QStringLiteral("endDate"))) {
        if (!parseDateValue(raw.value(QStringLiteral("endDate")), QStringLiteral("结束日期"), true, &endDate,
                            error))
            return false;
    }
    if (!startDate.isEmpty() && !endDate.isEmpty() && startDate > endDate) {
        return fail(error, QStringLiteral("开始日期不能晚于结束日期"));
    }

    QJsonArray priorities;
    if (raw.contains(QStringLiteral("priorities"))) {
        if (!parsePriorityList(raw.value(QStringLiteral("priorities")), QStringLiteral("优先级筛选"), true,
                               &priorities, error))
            return false;
    }

    QJsonArray kinds;
    if (raw.contains(QStringLiteral("kinds"))) {
        if (!parseChoiceList(raw.value(QStringLiteral("kinds")), kKinds, QStringLiteral("类型筛选"), true, &kinds,
                             error))
            return false;
    }

    QString status = QStringLiteral("any");
    if (raw.contains(QStringLiteral("status"))) {
        if (!parseChoice(raw.value(QStringLiteral("status")), kNormalStatuses, QStringLiteral("状态筛选"), &status,
                         error))
            return false;
    }

    QString keyword;
    if (raw.contains(QStringLiteral("keyword"))) {
        if (!parseOptionalText(raw.value(QStringLiteral("keyword")), QStringLiteral("关键词"), &keyword, error))
            return false;
    }

    QJsonObject spec;
    spec.insert(QStringLiteral("version"), kFilterVersion);
    spec.insert(QStringLiteral("mode"), QStringLiteral("normal"));
    spec.insert(QStringLiteral("listIds"), listIds);
    spec.insert(QStringLiteral("tags"), tags);
    spec.insert(QStringLiteral("date"), date);
    spec.insert(QStringLiteral("startDate"), startDate);
    spec.insert(QStringLiteral("endDate"), endDate);
    spec.insert(QStringLiteral("priorities"), priorities);
    spec.insert(QStringLiteral("kinds"), kinds);
    spec.insert(QStringLiteral("status"), status);
    spec.insert(QStringLiteral("keyword"), keyword);
    *out = spec;
    return true;
}

bool validateAdvanced(const QJsonObject &raw, QJsonObject *out, QString *error)
{
    if (!checkUnknownKeys(raw, kAdvancedKeys, QStringLiteral("高级过滤器"), error)) return false;
    const QJsonValue rootValue = raw.value(QStringLiteral("root"));
    if (!rootValue.isObject()) return fail(error, QStringLiteral("高级过滤器缺少条件组 root"));
    const QJsonObject rootRaw = rootValue.toObject();
    if (!rootRaw.contains(QStringLiteral("children")) && !rootRaw.contains(QStringLiteral("op"))) {
        return fail(error, QStringLiteral("高级过滤器的根节点必须是条件组"));
    }
    ValidationState state;
    QJsonObject root;
    if (!validateNode(rootValue, 1, &state, &root, error)) return false;
    QJsonObject spec;
    spec.insert(QStringLiteral("version"), kFilterVersion);
    spec.insert(QStringLiteral("mode"), QStringLiteral("advanced"));
    spec.insert(QStringLiteral("root"), root);
    *out = spec;
    return true;
}

} // namespace

bool normalize(const QJsonObject &input, QJsonObject *normalized, QString *error)
{
    if (error) error->clear();
    const QJsonValue version = input.value(QStringLiteral("version"));
    if (!version.isDouble() || version.toDouble() != static_cast<double>(kFilterVersion)) {
        return fail(error, QStringLiteral("不支持的过滤器版本，仅支持版本 %1").arg(kFilterVersion));
    }
    const QJsonValue modeValue = input.value(QStringLiteral("mode"));
    QJsonObject result;
    if (modeValue.isString() && modeValue.toString() == QLatin1String("normal")) {
        if (!validateNormal(input, &result, error)) return false;
    } else if (modeValue.isString() && modeValue.toString() == QLatin1String("advanced")) {
        if (!validateAdvanced(input, &result, error)) return false;
    } else {
        return fail(error, QStringLiteral("未知的过滤器模式，仅支持 normal 或 advanced"));
    }
    if (normalized) *normalized = result;
    return true;
}

bool normalizeJson(const QString &json, QString *normalizedJson, QString *error)
{
    if (error) error->clear();
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(json.toUtf8(), &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        return fail(error, QStringLiteral("过滤器 JSON 解析失败：") + parseError.errorString());
    }
    if (!document.isObject()) return fail(error, QStringLiteral("过滤器定义必须是对象"));
    QJsonObject normalized;
    if (!normalize(document.object(), &normalized, error)) return false;
    if (normalizedJson) {
        *normalizedJson = QString::fromUtf8(QJsonDocument(normalized).toJson(QJsonDocument::Compact));
    }
    return true;
}

} // namespace filterspec
} // namespace kl
