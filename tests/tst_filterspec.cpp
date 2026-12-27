#include <QtTest/QtTest>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QPair>
#include <QStringList>
#include <QVector>

#include "domain/FilterSpec.h"

using kl::filterspec::normalize;
using kl::filterspec::normalizeJson;

namespace {

struct BadCase {
    QString label;
    QJsonObject spec;
};

QJsonObject parseObject(const char *json)
{
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(QByteArray(json), &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        qFatal("invalid test JSON: %s", qPrintable(error.errorString()));
    }
    return document.object();
}

QJsonValue jsonValue(const char *json)
{
    const QByteArray wrapped = QByteArray("{\"value\":") + json + "}";
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(wrapped, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        qFatal("invalid test JSON value: %s", qPrintable(error.errorString()));
    }
    return document.object().value(QStringLiteral("value"));
}

QString compactString(const QJsonObject &object)
{
    return QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
}

QJsonObject normalSpec(const QJsonObject &fields = QJsonObject())
{
    QJsonObject spec;
    spec.insert(QStringLiteral("version"), 1);
    spec.insert(QStringLiteral("mode"), QStringLiteral("normal"));
    for (auto it = fields.constBegin(); it != fields.constEnd(); ++it)
        spec.insert(it.key(), it.value());
    return spec;
}

QJsonObject normalWith(const QString &key, const QJsonValue &value)
{
    QJsonObject fields;
    fields.insert(key, value);
    return normalSpec(fields);
}

QJsonObject groupObject(const QString &id, const QString &op, const QJsonArray &children)
{
    QJsonObject group;
    if (!id.isNull()) group.insert(QStringLiteral("id"), id);
    group.insert(QStringLiteral("op"), op);
    group.insert(QStringLiteral("children"), children);
    return group;
}

QJsonObject advancedSpecWithOp(const QJsonArray &children, const QString &op)
{
    QJsonObject spec;
    spec.insert(QStringLiteral("version"), 1);
    spec.insert(QStringLiteral("mode"), QStringLiteral("advanced"));
    spec.insert(QStringLiteral("root"), groupObject(QStringLiteral("root"), op, children));
    return spec;
}

QJsonObject advancedSpec(const QJsonArray &children)
{
    return advancedSpecWithOp(children, QStringLiteral("and"));
}

QJsonObject leaf(const QString &id, const QString &field, const QString &operatorName,
                 const QJsonValue &value)
{
    QJsonObject condition;
    condition.insert(QStringLiteral("id"), id);
    condition.insert(QStringLiteral("field"), field);
    condition.insert(QStringLiteral("operator"), operatorName);
    condition.insert(QStringLiteral("value"), value);
    return condition;
}

bool rejected(const QJsonObject &input, QString *errorOut)
{
    QJsonObject output;
    output.insert(QStringLiteral("sentinel"), true);
    QString error;
    const bool ok = normalize(input, &output, &error);
    if (ok) return false;
    if (error.isEmpty()) return false;
    if (output.size() != 1 || !output.value(QStringLiteral("sentinel")).toBool()) return false;
    if (errorOut) *errorOut = error;
    return true;
}

QJsonArray stringArray(const QStringList &values)
{
    QJsonArray array;
    for (const QString &value : values) array.append(value);
    return array;
}

} // namespace

class FilterSpecTest : public QObject
{
    Q_OBJECT

private slots:
    void normalDefaultsAndNormalization();
    void normalMultiSelectAndDateRanges();
    void normalRejectsMalformedValues();
    void normalNormalizeJsonAndDeterminism();
    void advancedNormalizationAndGeneratedIds();
    void advancedAllFieldOperators();
    void advancedRejectsMalformedNodes();
    void advancedFieldOperatorWhitelist();
    void advancedLimits();
    void advancedNormalizeJsonRoundTrip();
};

void FilterSpecTest::normalDefaultsAndNormalization()
{
    const QJsonObject expectedDefaults = parseObject(R"({
        "version":1,"mode":"normal","listIds":[],"tags":[],"date":"any",
        "startDate":"","endDate":"","priorities":[],"kinds":[],"status":"any","keyword":""
    })");

    QJsonObject output;
    QString error = QStringLiteral("stale error");
    QVERIFY2(normalize(parseObject(R"({"version":1,"mode":"normal"})"), &output, &error),
             qPrintable(error));
    QVERIFY(error.isEmpty());
    QCOMPARE(compactString(output), compactString(expectedDefaults));

    QJsonObject reordered;
    QVERIFY2(normalize(parseObject(R"({"mode":"normal","version":1})"), &reordered, &error),
             qPrintable(error));
    QCOMPARE(compactString(reordered), compactString(expectedDefaults));

    QJsonObject again;
    QVERIFY2(normalize(output, &again, &error), qPrintable(error));
    QCOMPARE(compactString(again), compactString(expectedDefaults));

    // Explicit empty normal arrays are valid and normalize to the same defaults.
    QJsonObject explicitEmpty;
    QVERIFY2(normalize(parseObject(R"({
        "version":1,"mode":"normal","listIds":[],"tags":[],"priorities":[],"kinds":[]
    })"), &explicitEmpty, &error), qPrintable(error));
    QCOMPARE(compactString(explicitEmpty), compactString(expectedDefaults));

    // Mirrors the frontend normalization fixture (tags use case-insensitive dedup,
    // preserving the first original spelling; keyword is trimmed but internal spaces stay).
    const QJsonObject input = parseObject(R"({
        "version":1,"mode":"normal",
        "listIds":[" work ","work","home"],
        "tags":["Urgent","urgent"," \u5de5\u4f5c "],
        "date":"today","startDate":" 2024-03-01 ","endDate":"2024-03-31",
        "priorities":[3,1,3],"kinds":["note","task","note"],"status":"active",
        "keyword":"  \u4f1a\u8bae  \u7eaa\u8981  "
    })");
    const QJsonObject expected = parseObject(R"({
        "version":1,"mode":"normal",
        "listIds":["work","home"],"tags":["Urgent","\u5de5\u4f5c"],
        "date":"today","startDate":"2024-03-01","endDate":"2024-03-31",
        "priorities":[3,1],"kinds":["note","task"],"status":"active",
        "keyword":"\u4f1a\u8bae  \u7eaa\u8981"
    })");
    QVERIFY2(normalize(input, &output, &error), qPrintable(error));
    QCOMPARE(compactString(output), compactString(expected));
    QCOMPARE(output.value(QStringLiteral("tags")).toArray().at(0).toString(), QStringLiteral("Urgent"));
    QCOMPARE(output.value(QStringLiteral("keyword")).toString(), QStringLiteral("\u4f1a\u8bae  \u7eaa\u8981"));
}

void FilterSpecTest::normalMultiSelectAndDateRanges()
{
    const QStringList presets = {
        QStringLiteral("any"), QStringLiteral("none"), QStringLiteral("today"),
        QStringLiteral("tomorrow"), QStringLiteral("week"), QStringLiteral("overdue"),
    };
    for (const QString &preset : presets) {
        QJsonObject output;
        QString error;
        QVERIFY2(normalize(normalWith(QStringLiteral("date"), preset), &output, &error),
                 qPrintable(preset + QStringLiteral(": ") + error));
        QCOMPARE(output.value(QStringLiteral("date")).toString(), preset);
    }

    // Several list/tag/priority/kind/status selections keep first-occurrence order.
    QJsonObject fields;
    fields.insert(QStringLiteral("listIds"), stringArray({QStringLiteral(" work "), QStringLiteral("home"),
                                                          QStringLiteral("work"), QStringLiteral("inbox")}));
    fields.insert(QStringLiteral("tags"), stringArray({QStringLiteral("Urgent"), QStringLiteral("urgent"),
                                                       QStringLiteral("Home")}));
    fields.insert(QStringLiteral("priorities"), QJsonArray{3, 0, 3, 1});
    fields.insert(QStringLiteral("kinds"), stringArray({QStringLiteral("task"), QStringLiteral("note"),
                                                        QStringLiteral("task")}));
    fields.insert(QStringLiteral("status"), QStringLiteral("completed"));
    QJsonObject output;
    QString error;
    QVERIFY2(normalize(normalSpec(fields), &output, &error), qPrintable(error));
    QCOMPARE(output.value(QStringLiteral("listIds")).toArray(),
             stringArray({QStringLiteral("work"), QStringLiteral("home"), QStringLiteral("inbox")}));
    QCOMPARE(output.value(QStringLiteral("tags")).toArray(),
             stringArray({QStringLiteral("Urgent"), QStringLiteral("Home")}));
    QCOMPARE(output.value(QStringLiteral("priorities")).toArray(), QJsonArray({3, 0, 1}));
    QCOMPARE(output.value(QStringLiteral("kinds")).toArray(),
             stringArray({QStringLiteral("task"), QStringLiteral("note")}));
    QCOMPARE(output.value(QStringLiteral("status")).toString(), QStringLiteral("completed"));

    // Optional inclusive date range, single-sided endpoints, equal endpoints, whitespace,
    // and leap-year dates.
    const QJsonObject startOnly = normalWith(QStringLiteral("startDate"), QStringLiteral(" 2024-03-10 "));
    QVERIFY2(normalize(startOnly, &output, &error), qPrintable(error));
    QCOMPARE(output.value(QStringLiteral("startDate")).toString(), QStringLiteral("2024-03-10"));
    QCOMPARE(output.value(QStringLiteral("endDate")).toString(), QString());

    const QJsonObject endOnly = normalWith(QStringLiteral("endDate"), QStringLiteral("2024-03-20"));
    QVERIFY2(normalize(endOnly, &output, &error), qPrintable(error));
    QCOMPARE(output.value(QStringLiteral("startDate")).toString(), QString());
    QCOMPARE(output.value(QStringLiteral("endDate")).toString(), QStringLiteral("2024-03-20"));

    QJsonObject rangeFields;
    rangeFields.insert(QStringLiteral("startDate"), QStringLiteral("2024-03-10"));
    rangeFields.insert(QStringLiteral("endDate"), QStringLiteral("2024-03-20"));
    QVERIFY2(normalize(normalSpec(rangeFields), &output, &error), qPrintable(error));
    QCOMPARE(output.value(QStringLiteral("startDate")).toString(), QStringLiteral("2024-03-10"));
    QCOMPARE(output.value(QStringLiteral("endDate")).toString(), QStringLiteral("2024-03-20"));

    rangeFields.insert(QStringLiteral("endDate"), QStringLiteral("2024-03-10"));
    QVERIFY2(normalize(normalSpec(rangeFields), &output, &error), qPrintable(error));

    rangeFields.insert(QStringLiteral("startDate"), QStringLiteral("2024-02-29"));
    rangeFields.insert(QStringLiteral("endDate"), QStringLiteral("2024-02-29"));
    QVERIFY2(normalize(normalSpec(rangeFields), &output, &error), qPrintable(error));

    const QJsonObject leap = normalWith(QStringLiteral("startDate"), QStringLiteral("2000-02-29"));
    QVERIFY2(normalize(leap, &output, &error), qPrintable(error));
    QCOMPARE(output.value(QStringLiteral("startDate")).toString(), QStringLiteral("2000-02-29"));

    // Every normal status choice is accepted, including defaults.
    for (const QString &status : {QStringLiteral("any"), QStringLiteral("active"),
                                  QStringLiteral("completed"), QStringLiteral("abandoned")}) {
        QVERIFY2(normalize(normalWith(QStringLiteral("status"), status), &output, &error),
                 qPrintable(status + QStringLiteral(": ") + error));
        QCOMPARE(output.value(QStringLiteral("status")).toString(), status);
    }
}

void FilterSpecTest::normalRejectsMalformedValues()
{
    QVector<BadCase> bad;
    auto add = [&bad](const char *label, const QJsonObject &spec) {
        bad.append(BadCase{QString::fromLatin1(label), spec});
    };

    add("version 2", parseObject(R"({"version":2,"mode":"normal"})"));
    add("version string", parseObject(R"({"version":"1","mode":"normal"})"));
    add("version bool", parseObject(R"({"version":true,"mode":"normal"})"));
    add("version missing", parseObject(R"({"mode":"normal"})"));
    add("mode other", parseObject(R"({"version":1,"mode":"other"})"));
    add("mode missing", parseObject(R"({"version":1})"));
    add("unknown key", parseObject(R"({"version":1,"mode":"normal","extra":true})"));

    add("listIds not array", parseObject(R"({"version":1,"mode":"normal","listIds":"work"})"));
    add("listIds null", parseObject(R"({"version":1,"mode":"normal","listIds":null})"));
    add("listIds empty item", parseObject(R"({"version":1,"mode":"normal","listIds":["work",""]})"));
    add("listIds blank item", parseObject(R"({"version":1,"mode":"normal","listIds":["   "]})"));
    add("listIds non-string item", parseObject(R"({"version":1,"mode":"normal","listIds":[1]})"));

    add("tags not array", parseObject(R"({"version":1,"mode":"normal","tags":"x"})"));
    add("tags blank item", parseObject(R"({"version":1,"mode":"normal","tags":["x","  "]})"));
    add("tags overlong item", normalWith(QStringLiteral("tags"),
                                         QJsonArray{QString(501, QLatin1Char('x'))}));

    add("date unknown preset", parseObject(R"({"version":1,"mode":"normal","date":"yesterday"})"));
    add("date non-string", parseObject(R"({"version":1,"mode":"normal","date":1})"));
    add("startDate bad day", parseObject(R"({"version":1,"mode":"normal","startDate":"2024-02-30"})"));
    add("endDate bad month", parseObject(R"({"version":1,"mode":"normal","endDate":"2024-13-01"})"));
    add("startDate low year", parseObject(R"({"version":1,"mode":"normal","startDate":"0999-01-01"})"));
    add("startDate zero month", parseObject(R"({"version":1,"mode":"normal","startDate":"2024-00-10"})"));
    add("startDate zero day", parseObject(R"({"version":1,"mode":"normal","startDate":"2024-01-00"})"));
    add("startDate april 31", parseObject(R"({"version":1,"mode":"normal","startDate":"2024-04-31"})"));
    add("startDate non-leap", parseObject(R"({"version":1,"mode":"normal","startDate":"2023-02-29"})"));
    add("startDate century non-leap", parseObject(R"({"version":1,"mode":"normal","startDate":"2100-02-29"})"));
    add("startDate malformed", parseObject(R"({"version":1,"mode":"normal","startDate":"2024-3-01"})"));
    add("startDate separator", parseObject(R"({"version":1,"mode":"normal","startDate":"2024/03/01"})"));
    add("startDate non-string", parseObject(R"({"version":1,"mode":"normal","startDate":20240301})"));
    add("startDate null", parseObject(R"({"version":1,"mode":"normal","startDate":null})"));
    add("endDate non-string", parseObject(R"({"version":1,"mode":"normal","endDate":true})"));
    add("range reversed", parseObject(R"({"version":1,"mode":"normal","startDate":"2024-03-10","endDate":"2024-03-09"})"));

    add("priority above range", parseObject(R"({"version":1,"mode":"normal","priorities":[4]})"));
    add("priority negative", parseObject(R"({"version":1,"mode":"normal","priorities":[-1]})"));
    add("priority fractional", parseObject(R"({"version":1,"mode":"normal","priorities":[1.5]})"));
    add("priority string", parseObject(R"({"version":1,"mode":"normal","priorities":["2"]})"));
    add("priority bool", parseObject(R"({"version":1,"mode":"normal","priorities":[true]})"));
    add("priority null", parseObject(R"({"version":1,"mode":"normal","priorities":[null]})"));
    add("priority not array", parseObject(R"({"version":1,"mode":"normal","priorities":2})"));
    {
        QJsonArray manyPriorities;
        for (int index = 0; index < 101; ++index) manyPriorities.append(0);
        add("priorities 101 raw", normalWith(QStringLiteral("priorities"), manyPriorities));
    }

    add("kinds unknown", parseObject(R"({"version":1,"mode":"normal","kinds":["event"]})"));
    add("kinds wrong case", parseObject(R"({"version":1,"mode":"normal","kinds":["Task"]})"));
    add("kinds non-string", parseObject(R"({"version":1,"mode":"normal","kinds":[1]})"));
    add("kinds null", parseObject(R"({"version":1,"mode":"normal","kinds":null})"));
    add("status unknown", parseObject(R"({"version":1,"mode":"normal","status":"deleted"})"));
    add("status non-string", parseObject(R"({"version":1,"mode":"normal","status":null})"));

    add("keyword non-string", parseObject(R"({"version":1,"mode":"normal","keyword":5})"));
    add("keyword null", parseObject(R"({"version":1,"mode":"normal","keyword":null})"));
    add("keyword 501", normalWith(QStringLiteral("keyword"), QString(501, QLatin1Char('k'))));

    QJsonArray listIds101;
    QJsonArray tags101;
    for (int index = 0; index < 101; ++index) {
        listIds101.append(QStringLiteral("l%1").arg(index));
        tags101.append(QStringLiteral("t%1").arg(index));
    }
    add("listIds 101", normalWith(QStringLiteral("listIds"), listIds101));
    add("tags 101", normalWith(QStringLiteral("tags"), tags101));

    for (const BadCase &item : bad) {
        QString error;
        QVERIFY2(rejected(item.spec, &error), qPrintable(item.label));
        QVERIFY2(!error.isEmpty(), qPrintable(item.label));
    }

    QString error;
    QVERIFY(rejected(parseObject(R"({"version":1,"mode":"normal","extra":true})"), &error));
    QVERIFY(error.contains(QStringLiteral("未知字段")));
    QVERIFY(rejected(parseObject(R"({"version":1,"mode":"normal","startDate":"2024-03-10","endDate":"2024-03-09"})"), &error));
    QVERIFY(error.contains(QStringLiteral("开始日期不能晚于结束日期")));
    QVERIFY(rejected(normalWith(QStringLiteral("keyword"), QString(501, QLatin1Char('k'))), &error));
    QVERIFY(error.contains(QStringLiteral("关键词")));
    QVERIFY(error.contains(QStringLiteral("500")));

    // Accepted boundaries.
    QJsonObject output;
    QVERIFY2(normalize(normalWith(QStringLiteral("keyword"), QString(500, QLatin1Char('k'))),
                       &output, &error), qPrintable(error));
    QCOMPARE(output.value(QStringLiteral("keyword")).toString().size(), 500);
    QVERIFY2(normalize(normalWith(QStringLiteral("keyword"),
                                  QStringLiteral("  ") + QString(500, QLatin1Char('k')) + QStringLiteral("  ")),
                       &output, &error), qPrintable(error));
    QCOMPARE(output.value(QStringLiteral("keyword")).toString().size(), 500);

    QJsonArray listIds100;
    QJsonArray tags100;
    for (int index = 0; index < 100; ++index) {
        listIds100.append(QStringLiteral("l%1").arg(index));
        tags100.append(QStringLiteral("%1").arg(index));
    }
    QVERIFY2(normalize(normalWith(QStringLiteral("listIds"), listIds100), &output, &error),
             qPrintable(error));
    QCOMPARE(output.value(QStringLiteral("listIds")).toArray().size(), 100);
    QVERIFY2(normalize(normalWith(QStringLiteral("tags"), tags100), &output, &error),
             qPrintable(error));
    QCOMPARE(output.value(QStringLiteral("tags")).toArray().size(), 100);

    QJsonArray priorities100;
    for (int index = 0; index < 100; ++index) priorities100.append(index % 4);
    QVERIFY2(normalize(normalWith(QStringLiteral("priorities"), priorities100), &output, &error),
             qPrintable(error));
    QCOMPARE(output.value(QStringLiteral("priorities")).toArray(), QJsonArray({0, 1, 2, 3}));

    QJsonArray kinds100;
    for (int index = 0; index < 100; ++index) kinds100.append(index % 2 == 0 ? QStringLiteral("task")
                                                                              : QStringLiteral("note"));
    QVERIFY2(normalize(normalWith(QStringLiteral("kinds"), kinds100), &output, &error),
             qPrintable(error));
    QCOMPARE(output.value(QStringLiteral("kinds")).toArray().size(), 2);

    QVERIFY2(normalize(parseObject(R"({"version":1,"mode":"normal","priorities":[0,3]})"), &output,
                       &error), qPrintable(error));
}

void FilterSpecTest::normalNormalizeJsonAndDeterminism()
{
    const char *first = R"({"version":1,"mode":"normal","listIds":[" work ","work"],"tags":["A","a"],"priorities":[3,1,3]})";
    const char *second = R"({"priorities":[3,1,3],"tags":["A","a"],"mode":"normal","listIds":[" work ","work"],"version":1})";
    QString firstJson;
    QString secondJson;
    QString error;
    QVERIFY2(normalizeJson(QString::fromLatin1(first), &firstJson, &error), qPrintable(error));
    QVERIFY2(normalizeJson(QString::fromLatin1(second), &secondJson, &error), qPrintable(error));
    QCOMPARE(firstJson, secondJson);

    const QJsonObject expected = parseObject(R"({
        "version":1,"mode":"normal","listIds":["work"],"tags":["A"],"date":"any",
        "startDate":"","endDate":"","priorities":[3,1],"kinds":[],"status":"any","keyword":""
    })");
    QCOMPARE(firstJson, compactString(expected));

    QString again;
    QVERIFY2(normalizeJson(firstJson, &again, &error), qPrintable(error));
    QCOMPARE(again, firstJson);
    QVERIFY2(normalizeJson(firstJson, nullptr, &error), qPrintable(error));

    QJsonObject normalizedObject;
    QVERIFY2(normalize(parseObject(first), &normalizedObject, &error), qPrintable(error));
    QVERIFY2(normalize(parseObject(first), nullptr, &error), qPrintable(error));

    const QStringList invalidJson = {
        QStringLiteral(""), QStringLiteral("{"), QStringLiteral("not json"),
        QStringLiteral("[]"), QStringLiteral("null"), QStringLiteral("1"), QStringLiteral("\"x\""),
    };
    for (const QString &json : invalidJson) {
        QString result = QStringLiteral("untouched");
        error.clear();
        QVERIFY2(!normalizeJson(json, &result, &error), qPrintable(json));
        QVERIFY2(!error.isEmpty(), qPrintable(json));
        QCOMPARE(result, QStringLiteral("untouched"));
    }

    QString result = QStringLiteral("untouched");
    error.clear();
    QVERIFY(!normalizeJson(QStringLiteral("{\"version\":2,\"mode\":\"normal\"}"), &result, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(result, QStringLiteral("untouched"));
}

void FilterSpecTest::advancedNormalizationAndGeneratedIds()
{
    QJsonObject output;
    QString error;

    const QJsonObject frontendInput = parseObject(R"({
        "version":1,"mode":"advanced",
        "root":{
            "op":"or",
            "children":[
                {"field":"tag","operator":"in","value":[" Urgent ","urgent","Home"]},
                {"id":" r ","field":"date","operator":"range",
                 "value":{"start":"2024-03-01","end":"2024-03-31"}}
            ]
        }
    })");
    const QJsonObject frontendExpected = parseObject(R"({
        "version":1,"mode":"advanced",
        "root":{
            "id":"group-1","op":"or",
            "children":[
                {"id":"condition-2","field":"tag","operator":"in","value":["Urgent","Home"]},
                {"id":"r","field":"date","operator":"range",
                 "value":{"start":"2024-03-01","end":"2024-03-31"}}
            ]
        }
    })");
    QVERIFY2(normalize(frontendInput, &output, &error), qPrintable(error));
    QCOMPARE(compactString(output), compactString(frontendExpected));

    const QJsonObject nestedInput = parseObject(R"({
        "version":1,"mode":"advanced",
        "root":{
            "op":"and",
            "children":[
                {"op":"or","children":[
                    {"field":"list","operator":"equals","value":" work "},
                    {"field":"text","operator":"contains","value":"  report  "}
                ]},
                {"id":" leaf ","field":"priority","operator":"in","value":[3,1,3,0]},
                {"field":"kind","operator":"equals","value":"note"}
            ]
        }
    })");
    const QJsonObject nestedExpected = parseObject(R"({
        "version":1,"mode":"advanced",
        "root":{
            "id":"group-1","op":"and",
            "children":[
                {"id":"group-2","op":"or","children":[
                    {"id":"condition-3","field":"list","operator":"equals","value":"work"},
                    {"id":"condition-4","field":"text","operator":"contains","value":"report"}
                ]},
                {"id":"leaf","field":"priority","operator":"in","value":[3,1,0]},
                {"id":"condition-6","field":"kind","operator":"equals","value":"note"}
            ]
        }
    })");
    QVERIFY2(normalize(nestedInput, &output, &error), qPrintable(error));
    QCOMPARE(compactString(output), compactString(nestedExpected));

    // Empty groups are valid, including the root.
    const QJsonObject emptyRoot = parseObject(R"({
        "version":1,"mode":"advanced","root":{"op":"and","children":[]}
    })");
    const QJsonObject emptyExpected = parseObject(R"({
        "version":1,"mode":"advanced","root":{"id":"group-1","op":"and","children":[]}
    })");
    QVERIFY2(normalize(emptyRoot, &output, &error), qPrintable(error));
    QCOMPARE(compactString(output), compactString(emptyExpected));

    // Nested empty groups are valid and keep their place in node numbering.
    const QJsonObject nestedEmpty = parseObject(R"({
        "version":1,"mode":"advanced",
        "root":{"op":"and","children":[
            {"op":"or","children":[]},
            {"field":"list","operator":"notEquals","value":"work"}
        ]}
    })");
    const QJsonObject nestedEmptyExpected = parseObject(R"({
        "version":1,"mode":"advanced",
        "root":{"id":"group-1","op":"and","children":[
            {"id":"group-2","op":"or","children":[]},
            {"id":"condition-3","field":"list","operator":"notEquals","value":"work"}
        ]}
    })");
    QVERIFY2(normalize(nestedEmpty, &output, &error), qPrintable(error));
    QCOMPARE(compactString(output), compactString(nestedEmptyExpected));

    // Whitespace-only ids are generated just like missing ids; explicit trimmed ids
    // are preserved.
    const QJsonObject idsInput = parseObject(R"({
        "version":1,"mode":"advanced",
        "root":{"id":" root ","op":"or","children":[
            {"field":"text","operator":"contains","value":"a"},
            {"id":"   ","field":"text","operator":"contains","value":"b"},
            {"id":" c ","field":"text","operator":"contains","value":"c"}
        ]}
    })");
    const QJsonObject idsExpected = parseObject(R"({
        "version":1,"mode":"advanced",
        "root":{"id":"root","op":"or","children":[
            {"id":"condition-2","field":"text","operator":"contains","value":"a"},
            {"id":"condition-3","field":"text","operator":"contains","value":"b"},
            {"id":"c","field":"text","operator":"contains","value":"c"}
        ]}
    })");
    QVERIFY2(normalize(idsInput, &output, &error), qPrintable(error));
    QCOMPARE(compactString(output), compactString(idsExpected));
}

void FilterSpecTest::advancedAllFieldOperators()
{
    struct OperatorCase {
        const char *field;
        const char *op;
        const char *value;
        const char *expected;
    };
    static const OperatorCase cases[] = {
        {"list", "equals", "\" work \"", "\"work\""},
        {"list", "notEquals", "\" home \"", "\"home\""},
        {"list", "in", "[\" A \",\"A\",\"a\",\" a \"]", "[\"A\",\"a\"]"},
        {"list", "notIn", "[\"x\",\"x\",\"y\"]", "[\"x\",\"y\"]"},
        {"tag", "equals", "\" Urgent \"", "\"Urgent\""},
        {"tag", "notEquals", "\" Home \"", "\"Home\""},
        {"tag", "contains", "\" urg \"", "\"urg\""},
        {"tag", "notContains", "\" home \"", "\"home\""},
        {"tag", "in", "[\" Urgent \",\"urgent\",\"Home\",\" home \"]", "[\"Urgent\",\"Home\"]"},
        {"tag", "notIn", "[\"X\",\"x\",\"Y\"]", "[\"X\",\"Y\"]"},
        {"date", "equals", "\" 2024-03-15 \"", "\"2024-03-15\""},
        {"date", "notEquals", "\" 2024-03-16 \"", "\"2024-03-16\""},
        {"date", "before", "\"2024-03-20\"", "\"2024-03-20\""},
        {"date", "after", "\"2024-03-01\"", "\"2024-03-01\""},
        {"date", "range", "{\"start\":\" 2024-03-01 \",\"end\":\"2024-03-31\"}",
         "{\"start\":\"2024-03-01\",\"end\":\"2024-03-31\"}"},
        {"priority", "equals", "2", "2"},
        {"priority", "notEquals", "0", "0"},
        {"priority", "in", "[2,0,2,3]", "[2,0,3]"},
        {"priority", "notIn", "[1,1]", "[1]"},
        {"kind", "equals", "\"note\"", "\"note\""},
        {"kind", "notEquals", "\"task\"", "\"task\""},
        {"kind", "in", "[\"note\",\"task\",\"note\"]", "[\"note\",\"task\"]"},
        {"kind", "notIn", "[\"task\",\"task\"]", "[\"task\"]"},
        {"status", "equals", "\"completed\"", "\"completed\""},
        {"status", "notEquals", "\"abandoned\"", "\"abandoned\""},
        {"status", "in", "[\"active\",\"completed\",\"active\"]", "[\"active\",\"completed\"]"},
        {"status", "notIn", "[\"completed\",\"completed\",\"active\"]", "[\"completed\",\"active\"]"},
        {"text", "contains", "\"  Report  \"", "\"Report\""},
        {"text", "notContains", "\"  missing  \"", "\"missing\""},
    };

    QJsonArray inputChildren;
    QJsonArray expectedChildren;
    for (const OperatorCase &item : cases) {
        const QString field = QString::fromLatin1(item.field);
        const QString op = QString::fromLatin1(item.op);
        const QString id = field + QLatin1Char('-') + op;
        inputChildren.append(leaf(id, field, op, jsonValue(item.value)));
        expectedChildren.append(leaf(id, field, op, jsonValue(item.expected)));
    }
    QCOMPARE(inputChildren.size(), 29);

    const QJsonObject expected = parseObject(R"({
        "version":1,"mode":"advanced","root":{"id":"root","op":"and","children":[]}
    })");
    QJsonObject expectedRoot = expected.value(QStringLiteral("root")).toObject();
    expectedRoot.insert(QStringLiteral("children"), expectedChildren);
    QJsonObject expectedSpec = expected;
    expectedSpec.insert(QStringLiteral("root"), expectedRoot);

    QJsonObject output;
    QString error;
    QVERIFY2(normalize(advancedSpec(inputChildren), &output, &error), qPrintable(error));
    QCOMPARE(compactString(output), compactString(expectedSpec));
}

void FilterSpecTest::advancedRejectsMalformedNodes()
{
    QVector<BadCase> bad;
    auto add = [&bad](const char *label, const QJsonObject &spec) {
        bad.append(BadCase{QString::fromLatin1(label), spec});
    };
    auto addChildren = [&add](const char *label, const QJsonArray &children) {
        add(label, advancedSpec(children));
    };
    auto single = [](const QJsonValue &condition) {
        QJsonArray children;
        children.append(condition);
        return children;
    };

    add("version 2", parseObject(R"({"version":2,"mode":"advanced","root":{"op":"and","children":[]}})"));
    add("unknown top-level key", parseObject(R"({"version":1,"mode":"advanced","root":{"op":"and","children":[]},"extra":1})"));
    add("missing root", parseObject(R"({"version":1,"mode":"advanced"})"));
    add("root null", parseObject(R"({"version":1,"mode":"advanced","root":null})"));
    add("root array", parseObject(R"({"version":1,"mode":"advanced","root":[]})"));
    add("root string", parseObject(R"({"version":1,"mode":"advanced","root":"x"})"));
    add("root empty object", parseObject(R"({"version":1,"mode":"advanced","root":{}})"));
    add("root leaf", parseObject(R"({"version":1,"mode":"advanced","root":{"id":"root","field":"text","operator":"contains","value":"x"}})"));
    add("root only extra key", parseObject(R"({"version":1,"mode":"advanced","root":{"id":"root","extra":true}})"));
    add("root explicit leaf id", parseObject(R"({"version":1,"mode":"advanced","root":{"id":"root","field":"list","operator":"equals","value":"work"}})"));
    add("root missing children", parseObject(R"({"version":1,"mode":"advanced","root":{"id":"root","op":"and"}})"));
    add("root missing op", parseObject(R"({"version":1,"mode":"advanced","root":{"id":"root","children":[]}})"));
    add("root children string", parseObject(R"({"version":1,"mode":"advanced","root":{"id":"root","op":"and","children":"x"}})"));
    add("root children null", parseObject(R"({"version":1,"mode":"advanced","root":{"id":"root","op":"and","children":null}})"));
    add("root op xor", parseObject(R"({"version":1,"mode":"advanced","root":{"id":"root","op":"xor","children":[]}})"));
    add("root op uppercase", parseObject(R"({"version":1,"mode":"advanced","root":{"id":"root","op":"AND","children":[]}})"));
    add("root op non-string", parseObject(R"({"version":1,"mode":"advanced","root":{"id":"root","op":1,"children":[]}})"));
    add("root unknown group key", parseObject(R"({"version":1,"mode":"advanced","root":{"id":"root","op":"and","children":[],"extra":true}})"));
    {
        QJsonObject spec = advancedSpec(single(groupObject(QStringLiteral("g"), QStringLiteral("and"), QJsonArray())));
        QJsonObject root = spec.value(QStringLiteral("root")).toObject();
        QJsonArray children = root.value(QStringLiteral("children")).toArray();
        QJsonObject group = children.at(0).toObject();
        group.insert(QStringLiteral("extra"), true);
        children.replace(0, group);
        root.insert(QStringLiteral("children"), children);
        spec.insert(QStringLiteral("root"), root);
        add("nested group unknown key", spec);
    }

    addChildren("child null", QJsonArray{jsonValue("null")});
    addChildren("child string", QJsonArray{jsonValue("\"x\"")});
    addChildren("child array", QJsonArray{jsonValue("[]")});
    addChildren("child number", QJsonArray{jsonValue("1")});
    {
        QJsonObject missingOpGroup = groupObject(QStringLiteral("g"), QStringLiteral("and"), QJsonArray());
        missingOpGroup.remove(QStringLiteral("op"));
        addChildren("child group op missing", QJsonArray{missingOpGroup});
    }
    addChildren("child group op invalid", QJsonArray{groupObject(QStringLiteral("g"), QStringLiteral("xor"), QJsonArray())});
    addChildren("child group children not array", QJsonArray{jsonValue("{\"id\":\"g\",\"op\":\"and\",\"children\":\"x\"}")});

    addChildren("leaf unknown key", single(jsonValue("{\"id\":\"c\",\"field\":\"text\",\"operator\":\"contains\",\"value\":\"x\",\"extra\":true}")));
    addChildren("leaf missing field", single(jsonValue("{\"id\":\"c\",\"operator\":\"contains\",\"value\":\"x\"}")));
    addChildren("leaf field non-string", single(jsonValue("{\"id\":\"c\",\"field\":1,\"operator\":\"contains\",\"value\":\"x\"}")));
    addChildren("leaf field null", single(jsonValue("{\"id\":\"c\",\"field\":null,\"operator\":\"contains\",\"value\":\"x\"}")));
    addChildren("leaf field unknown", single(leaf(QStringLiteral("c"), QStringLiteral("folder"), QStringLiteral("equals"), QStringLiteral("x"))));
    addChildren("leaf field empty", single(leaf(QStringLiteral("c"), QString(), QStringLiteral("equals"), QStringLiteral("x"))));
    addChildren("leaf field wrong case", single(leaf(QStringLiteral("c"), QStringLiteral("List"), QStringLiteral("equals"), QStringLiteral("x"))));
    addChildren("leaf missing operator", single(jsonValue("{\"id\":\"c\",\"field\":\"text\",\"value\":\"x\"}")));
    addChildren("leaf operator non-string", single(jsonValue("{\"id\":\"c\",\"field\":\"text\",\"operator\":1,\"value\":\"x\"}")));
    addChildren("leaf operator null", single(jsonValue("{\"id\":\"c\",\"field\":\"text\",\"operator\":null,\"value\":\"x\"}")));
    addChildren("leaf operator unknown", single(leaf(QStringLiteral("c"), QStringLiteral("text"), QStringLiteral("matches"), QStringLiteral("x"))));
    addChildren("leaf operator eval", single(leaf(QStringLiteral("c"), QStringLiteral("text"), QStringLiteral("eval"), QStringLiteral("x"))));
    addChildren("leaf operator wrong case", single(leaf(QStringLiteral("c"), QStringLiteral("text"), QStringLiteral("Contains"), QStringLiteral("x"))));
    addChildren("leaf date in", single(leaf(QStringLiteral("c"), QStringLiteral("date"), QStringLiteral("in"), jsonValue("[\"2024-01-01\"]"))));
    addChildren("leaf text equals", single(leaf(QStringLiteral("c"), QStringLiteral("text"), QStringLiteral("equals"), QStringLiteral("x"))));
    addChildren("leaf list contains", single(leaf(QStringLiteral("c"), QStringLiteral("list"), QStringLiteral("contains"), QStringLiteral("x"))));
    addChildren("leaf tag before", single(leaf(QStringLiteral("c"), QStringLiteral("tag"), QStringLiteral("before"), QStringLiteral("x"))));
    addChildren("leaf priority contains", single(leaf(QStringLiteral("c"), QStringLiteral("priority"), QStringLiteral("contains"), 1)));
    addChildren("leaf kind range", single(leaf(QStringLiteral("c"), QStringLiteral("kind"), QStringLiteral("range"), QStringLiteral("task"))));
    addChildren("leaf status before", single(leaf(QStringLiteral("c"), QStringLiteral("status"), QStringLiteral("before"), QStringLiteral("active"))));
    addChildren("leaf missing value", single(jsonValue("{\"id\":\"c\",\"field\":\"text\",\"operator\":\"contains\"}")));
    addChildren("leaf null value", single(leaf(QStringLiteral("c"), QStringLiteral("text"), QStringLiteral("contains"), QJsonValue())));
    addChildren("leaf empty text", single(leaf(QStringLiteral("c"), QStringLiteral("text"), QStringLiteral("contains"), QStringLiteral("   "))));
    addChildren("leaf overlong text", single(leaf(QStringLiteral("c"), QStringLiteral("text"), QStringLiteral("contains"),
                                                  QString(501, QLatin1Char('x')))));
    addChildren("leaf text number", single(leaf(QStringLiteral("c"), QStringLiteral("text"), QStringLiteral("contains"), 1)));

    addChildren("leaf list equals empty", single(leaf(QStringLiteral("c"), QStringLiteral("list"), QStringLiteral("equals"), QStringLiteral("  "))));
    addChildren("leaf list equals overlong", single(leaf(QStringLiteral("c"), QStringLiteral("list"), QStringLiteral("equals"),
                                                         QString(501, QLatin1Char('l')))));
    addChildren("leaf list equals non-string", single(leaf(QStringLiteral("c"), QStringLiteral("list"), QStringLiteral("equals"), 1)));
    addChildren("leaf list in empty", single(leaf(QStringLiteral("c"), QStringLiteral("list"), QStringLiteral("in"), QJsonArray())));
    addChildren("leaf list in not array", single(leaf(QStringLiteral("c"), QStringLiteral("list"), QStringLiteral("in"), QStringLiteral("work"))));
    addChildren("leaf list in blank item", single(leaf(QStringLiteral("c"), QStringLiteral("list"), QStringLiteral("in"),
                                                       QJsonArray{QStringLiteral("work"), QStringLiteral(" ")})));
    addChildren("leaf list in non-string item", single(leaf(QStringLiteral("c"), QStringLiteral("list"), QStringLiteral("notIn"),
                                                            QJsonArray{1})));
    addChildren("leaf list in null", single(leaf(QStringLiteral("c"), QStringLiteral("list"), QStringLiteral("in"), QJsonValue())));

    addChildren("leaf tag equals blank", single(leaf(QStringLiteral("c"), QStringLiteral("tag"), QStringLiteral("equals"), QStringLiteral("  "))));
    addChildren("leaf tag equals non-string", single(leaf(QStringLiteral("c"), QStringLiteral("tag"), QStringLiteral("equals"), 1)));
    addChildren("leaf tag contains overlong", single(leaf(QStringLiteral("c"), QStringLiteral("tag"), QStringLiteral("contains"),
                                                          QString(501, QLatin1Char('t')))));
    addChildren("leaf tag in empty", single(leaf(QStringLiteral("c"), QStringLiteral("tag"), QStringLiteral("in"), QJsonArray())));
    addChildren("leaf tag in blank item", single(leaf(QStringLiteral("c"), QStringLiteral("tag"), QStringLiteral("in"),
                                                      QJsonArray{QStringLiteral("a"), QStringLiteral("  ")})));
    addChildren("leaf tag notIn null", single(leaf(QStringLiteral("c"), QStringLiteral("tag"), QStringLiteral("notIn"), QJsonValue())));

    addChildren("leaf date bad day", single(leaf(QStringLiteral("c"), QStringLiteral("date"), QStringLiteral("before"), QStringLiteral("2024-02-30"))));
    addChildren("leaf date bad format", single(leaf(QStringLiteral("c"), QStringLiteral("date"), QStringLiteral("after"), QStringLiteral("03/15/2024"))));
    addChildren("leaf date empty", single(leaf(QStringLiteral("c"), QStringLiteral("date"), QStringLiteral("equals"), QStringLiteral("  "))));
    addChildren("leaf date non-string", single(leaf(QStringLiteral("c"), QStringLiteral("date"), QStringLiteral("equals"), 20240315)));
    addChildren("leaf date notEquals null", single(leaf(QStringLiteral("c"), QStringLiteral("date"), QStringLiteral("notEquals"), QJsonValue())));
    addChildren("leaf range not object", single(leaf(QStringLiteral("c"), QStringLiteral("date"), QStringLiteral("range"),
                                                      QJsonArray{QStringLiteral("2024-03-01"), QStringLiteral("2024-03-31")})));
    addChildren("leaf range string", single(leaf(QStringLiteral("c"), QStringLiteral("date"), QStringLiteral("range"),
                                                  QStringLiteral("2024-03-01..2024-03-31"))));
    addChildren("leaf range missing end", single(leaf(QStringLiteral("c"), QStringLiteral("date"), QStringLiteral("range"),
                                                       jsonValue("{\"start\":\"2024-03-01\"}"))));
    addChildren("leaf range missing start", single(leaf(QStringLiteral("c"), QStringLiteral("date"), QStringLiteral("range"),
                                                         jsonValue("{\"end\":\"2024-03-31\"}"))));
    addChildren("leaf range bad start", single(leaf(QStringLiteral("c"), QStringLiteral("date"), QStringLiteral("range"),
                                                     jsonValue("{\"start\":\"2024-02-30\",\"end\":\"2024-03-31\"}"))));
    addChildren("leaf range bad end", single(leaf(QStringLiteral("c"), QStringLiteral("date"), QStringLiteral("range"),
                                                   jsonValue("{\"start\":\"2024-03-01\",\"end\":\"2024-13-31\"}"))));
    addChildren("leaf range reversed", single(leaf(QStringLiteral("c"), QStringLiteral("date"), QStringLiteral("range"),
                                                    jsonValue("{\"start\":\"2024-03-20\",\"end\":\"2024-03-10\"}"))));
    addChildren("leaf range extra key", single(leaf(QStringLiteral("c"), QStringLiteral("date"), QStringLiteral("range"),
                                                     jsonValue("{\"start\":\"2024-03-01\",\"end\":\"2024-03-20\",\"extra\":1}"))));
    addChildren("leaf range non-string start", single(leaf(QStringLiteral("c"), QStringLiteral("date"), QStringLiteral("range"),
                                                            jsonValue("{\"start\":1,\"end\":\"2024-03-20\"}"))));
    addChildren("leaf range null value", single(leaf(QStringLiteral("c"), QStringLiteral("date"), QStringLiteral("range"), QJsonValue())));

    addChildren("leaf priority above range", single(leaf(QStringLiteral("c"), QStringLiteral("priority"), QStringLiteral("equals"), 4)));
    addChildren("leaf priority negative", single(leaf(QStringLiteral("c"), QStringLiteral("priority"), QStringLiteral("equals"), -1)));
    addChildren("leaf priority fractional", single(leaf(QStringLiteral("c"), QStringLiteral("priority"), QStringLiteral("equals"), 1.5)));
    addChildren("leaf priority string", single(leaf(QStringLiteral("c"), QStringLiteral("priority"), QStringLiteral("equals"), QStringLiteral("2"))));
    addChildren("leaf priority null", single(leaf(QStringLiteral("c"), QStringLiteral("priority"), QStringLiteral("notEquals"), QJsonValue())));
    addChildren("leaf priority in empty", single(leaf(QStringLiteral("c"), QStringLiteral("priority"), QStringLiteral("in"), QJsonArray())));
    addChildren("leaf priority in not array", single(leaf(QStringLiteral("c"), QStringLiteral("priority"), QStringLiteral("in"), 2)));
    addChildren("leaf priority in string item", single(leaf(QStringLiteral("c"), QStringLiteral("priority"), QStringLiteral("in"), jsonValue("[\"1\"]"))));
    addChildren("leaf priority in out of range", single(leaf(QStringLiteral("c"), QStringLiteral("priority"), QStringLiteral("notIn"), jsonValue("[4]"))));
    addChildren("leaf priority in fractional", single(leaf(QStringLiteral("c"), QStringLiteral("priority"), QStringLiteral("in"), jsonValue("[1.5]"))));

    addChildren("leaf kind unknown", single(leaf(QStringLiteral("c"), QStringLiteral("kind"), QStringLiteral("equals"), QStringLiteral("event"))));
    addChildren("leaf kind wrong case", single(leaf(QStringLiteral("c"), QStringLiteral("kind"), QStringLiteral("equals"), QStringLiteral("Task"))));
    addChildren("leaf kind non-string", single(leaf(QStringLiteral("c"), QStringLiteral("kind"), QStringLiteral("notEquals"), 1)));
    addChildren("leaf kind in empty", single(leaf(QStringLiteral("c"), QStringLiteral("kind"), QStringLiteral("in"), QJsonArray())));
    addChildren("leaf kind in unknown", single(leaf(QStringLiteral("c"), QStringLiteral("kind"), QStringLiteral("in"),
                                                     jsonValue("[\"task\",\"event\"]"))));
    addChildren("leaf kind in not array", single(leaf(QStringLiteral("c"), QStringLiteral("kind"), QStringLiteral("in"), QStringLiteral("task"))));

    addChildren("leaf status any equals", single(leaf(QStringLiteral("c"), QStringLiteral("status"), QStringLiteral("equals"), QStringLiteral("any"))));
    addChildren("leaf status unknown", single(leaf(QStringLiteral("c"), QStringLiteral("status"), QStringLiteral("equals"), QStringLiteral("deleted"))));
    addChildren("leaf status non-string", single(leaf(QStringLiteral("c"), QStringLiteral("status"), QStringLiteral("notEquals"), 1)));
    addChildren("leaf status in empty", single(leaf(QStringLiteral("c"), QStringLiteral("status"), QStringLiteral("in"), QJsonArray())));
    addChildren("leaf status in any", single(leaf(QStringLiteral("c"), QStringLiteral("status"), QStringLiteral("in"),
                                                   jsonValue("[\"any\"]"))));
    addChildren("leaf status notIn unknown", single(leaf(QStringLiteral("c"), QStringLiteral("status"), QStringLiteral("notIn"),
                                                          jsonValue("[\"active\",\"deleted\"]"))));

    {
        QJsonObject leafWithBadId = leaf(QStringLiteral("c"), QStringLiteral("text"),
                                         QStringLiteral("contains"), QStringLiteral("x"));
        leafWithBadId.insert(QStringLiteral("id"), 1);
        addChildren("leaf id numeric type", single(leafWithBadId));
        leafWithBadId.insert(QStringLiteral("id"), QJsonValue());
        addChildren("leaf id null", single(leafWithBadId));
        leafWithBadId.insert(QStringLiteral("id"), QString(501, QLatin1Char('i')));
        addChildren("leaf id overlong", single(leafWithBadId));
    }

    for (const BadCase &item : bad) {
        QString error;
        QVERIFY2(rejected(item.spec, &error), qPrintable(item.label + QStringLiteral(": ") + error));
        QVERIFY2(!error.isEmpty(), qPrintable(item.label));
    }

    QString error;
    QVERIFY(rejected(parseObject(R"({"version":1,"mode":"advanced","root":{"id":"root","field":"text","operator":"contains","value":"x"}})"), &error));
    QVERIFY(error.contains(QStringLiteral("根节点必须是条件组")));
    QVERIFY(rejected(advancedSpec(single(leaf(QStringLiteral("c"), QStringLiteral("folder"), QStringLiteral("equals"), QStringLiteral("x")))), &error));
    QVERIFY(error.contains(QStringLiteral("未知的筛选字段")));
    QVERIFY(rejected(advancedSpec(single(leaf(QStringLiteral("c"), QStringLiteral("text"), QStringLiteral("matches"), QStringLiteral("x")))), &error));
    QVERIFY(error.contains(QStringLiteral("未知的操作符")));
    QVERIFY(rejected(advancedSpec(single(leaf(QStringLiteral("c"), QStringLiteral("text"), QStringLiteral("contains"), QJsonValue()))), &error));
    QVERIFY(error.contains(QStringLiteral("文本")));
    QVERIFY(rejected(advancedSpec(single(jsonValue("{\"id\":\"c\",\"field\":\"text\",\"operator\":\"contains\"}"))), &error));
    QVERIFY(error.contains(QStringLiteral("条件缺少值")));
    QVERIFY(rejected(advancedSpec(single(jsonValue("{\"id\":\"c\",\"field\":\"text\",\"operator\":\"contains\",\"value\":\"x\",\"extra\":true}"))), &error));
    QVERIFY(error.contains(QStringLiteral("未知字段")));
    QVERIFY(rejected(advancedSpec(single(leaf(QStringLiteral("c"), QStringLiteral("date"), QStringLiteral("range"),
                                                jsonValue("{\"start\":\"2024-03-20\",\"end\":\"2024-03-10\"}")))), &error));
    QVERIFY(error.contains(QStringLiteral("开始日期不能晚于结束日期")));
    QVERIFY(rejected(advancedSpec(single(leaf(QStringLiteral("c"), QStringLiteral("date"), QStringLiteral("range"),
                                                jsonValue("{\"start\":\"2024-03-01\",\"end\":\"2024-03-20\",\"extra\":1}")))), &error));
    QVERIFY(error.contains(QStringLiteral("日期范围包含未知字段")));
    QVERIFY(rejected(advancedSpec(single(leaf(QStringLiteral("c"), QStringLiteral("list"), QStringLiteral("in"), QJsonArray()))), &error));
    QVERIFY(error.contains(QStringLiteral("至少需要一项")));
}

void FilterSpecTest::advancedFieldOperatorWhitelist()
{
    const QStringList fields = {
        QStringLiteral("list"), QStringLiteral("tag"), QStringLiteral("date"), QStringLiteral("priority"),
        QStringLiteral("kind"), QStringLiteral("status"), QStringLiteral("text"),
    };
    const QStringList allOperators = {
        QStringLiteral("equals"), QStringLiteral("notEquals"), QStringLiteral("contains"),
        QStringLiteral("notContains"), QStringLiteral("before"), QStringLiteral("after"),
        QStringLiteral("range"), QStringLiteral("in"), QStringLiteral("notIn"),
    };

    auto allowedOperators = [](const QString &field) {
        if (field == QLatin1String("list") || field == QLatin1String("priority")
            || field == QLatin1String("kind") || field == QLatin1String("status")) {
            return QStringList{QStringLiteral("equals"), QStringLiteral("notEquals"),
                               QStringLiteral("in"), QStringLiteral("notIn")};
        }
        if (field == QLatin1String("tag")) {
            return QStringList{QStringLiteral("equals"), QStringLiteral("notEquals"),
                               QStringLiteral("contains"), QStringLiteral("notContains"),
                               QStringLiteral("in"), QStringLiteral("notIn")};
        }
        if (field == QLatin1String("date")) {
            return QStringList{QStringLiteral("equals"), QStringLiteral("notEquals"),
                               QStringLiteral("before"), QStringLiteral("after"), QStringLiteral("range")};
        }
        return QStringList{QStringLiteral("contains"), QStringLiteral("notContains")};
    };

    auto valueFor = [](const QString &field, const QString &op) -> QJsonValue {
        if (op == QLatin1String("in") || op == QLatin1String("notIn")) {
            if (field == QLatin1String("priority")) return QJsonArray{1, 2};
            if (field == QLatin1String("kind")) return stringArray({QStringLiteral("task"), QStringLiteral("note")});
            if (field == QLatin1String("status")) return stringArray({QStringLiteral("active"), QStringLiteral("completed")});
            return stringArray({QStringLiteral("a"), QStringLiteral("b")});
        }
        if (field == QLatin1String("list") || field == QLatin1String("tag") || field == QLatin1String("text"))
            return QStringLiteral(" x ");
        if (field == QLatin1String("date")) {
            if (op == QLatin1String("range")) {
                QJsonObject range;
                range.insert(QStringLiteral("start"), QStringLiteral("2024-03-01"));
                range.insert(QStringLiteral("end"), QStringLiteral("2024-03-31"));
                return range;
            }
            return QStringLiteral("2024-03-15");
        }
        if (field == QLatin1String("priority")) return 2;
        if (field == QLatin1String("kind")) return QStringLiteral("task");
        if (field == QLatin1String("status")) return QStringLiteral("active");
        return QJsonValue();
    };

    int acceptedCount = 0;
    for (const QString &field : fields) {
        const QStringList allowed = allowedOperators(field);
        for (const QString &op : allOperators) {
            const bool shouldPass = allowed.contains(op);
            QJsonArray children;
            children.append(leaf(QStringLiteral("c"), field, op, valueFor(field, op)));
            const QJsonObject spec = advancedSpec(children);
            QJsonObject output;
            QString error;
            const bool ok = normalize(spec, &output, &error);
            const QString label = field + QLatin1Char(':') + op;
            if (shouldPass) {
                QVERIFY2(ok, qPrintable(label + QStringLiteral(" -> ") + error));
                const QJsonObject condition = output.value(QStringLiteral("root")).toObject()
                                                  .value(QStringLiteral("children")).toArray().at(0).toObject();
                QCOMPARE(condition.value(QStringLiteral("field")).toString(), field);
                QCOMPARE(condition.value(QStringLiteral("operator")).toString(), op);
                ++acceptedCount;
            } else {
                QVERIFY2(!ok, qPrintable(label));
                QVERIFY2(error.contains(QStringLiteral("不支持操作符")),
                         qPrintable(label + QStringLiteral(" -> ") + error));
            }
        }
    }
    QCOMPARE(acceptedCount, 29);
}

void FilterSpecTest::advancedLimits()
{
    QJsonObject output;
    QString error;

    // Root counts as node 1: 1 + 99 = 100 is allowed, 1 + 100 is rejected.
    QJsonArray leaves99;
    QJsonArray leaves100;
    for (int index = 0; index < 100; ++index) {
        const QJsonObject condition = leaf(QStringLiteral("c%1").arg(index), QStringLiteral("text"),
                                           QStringLiteral("contains"), QStringLiteral("x"));
        if (index < 99) leaves99.append(condition);
        leaves100.append(condition);
    }
    QVERIFY2(normalize(advancedSpec(leaves99), &output, &error), qPrintable(error));
    QCOMPARE(output.value(QStringLiteral("root")).toObject().value(QStringLiteral("children")).toArray().size(), 99);

    QVERIFY(!normalize(advancedSpec(leaves100), &output, &error));
    QVERIFY(error.contains(QStringLiteral("100")));
    QVERIFY(error.contains(QStringLiteral("节点")));

    QJsonArray children101;
    for (int index = 0; index < 101; ++index) {
        children101.append(leaf(QStringLiteral("c%1").arg(index), QStringLiteral("text"),
                                QStringLiteral("contains"), QStringLiteral("x")));
    }
    QVERIFY(!normalize(advancedSpec(children101), &output, &error));
    QVERIFY(error.contains(QStringLiteral("100")));
    QVERIFY(error.contains(QStringLiteral("子节点")));

    // Root depth 1 through fifth nested group (depth 5) is allowed; a leaf at
    // depth 6 is valid because only group nesting is depth-limited.
    QJsonObject nested = groupObject(QStringLiteral("g5"), QStringLiteral("and"),
                                     QJsonArray{leaf(QStringLiteral("deep"), QStringLiteral("text"),
                                                     QStringLiteral("contains"), QStringLiteral("x"))});
    for (int depth = 4; depth >= 2; --depth) {
        nested = groupObject(QStringLiteral("g%1").arg(depth), QStringLiteral("and"), QJsonArray{nested});
    }
    QJsonObject depthSpec;
    depthSpec.insert(QStringLiteral("version"), 1);
    depthSpec.insert(QStringLiteral("mode"), QStringLiteral("advanced"));
    depthSpec.insert(QStringLiteral("root"), groupObject(QStringLiteral("root"), QStringLiteral("and"),
                                                          QJsonArray{nested}));
    QVERIFY2(normalize(depthSpec, &output, &error), qPrintable(error));

    QJsonObject tooDeep = groupObject(QStringLiteral("g6"), QStringLiteral("and"), QJsonArray());
    for (int depth = 5; depth >= 2; --depth) {
        tooDeep = groupObject(QStringLiteral("g%1").arg(depth), QStringLiteral("and"), QJsonArray{tooDeep});
    }
    QJsonObject tooDeepSpec;
    tooDeepSpec.insert(QStringLiteral("version"), 1);
    tooDeepSpec.insert(QStringLiteral("mode"), QStringLiteral("advanced"));
    tooDeepSpec.insert(QStringLiteral("root"), groupObject(QStringLiteral("root"), QStringLiteral("and"),
                                                            QJsonArray{tooDeep}));
    QVERIFY(!normalize(tooDeepSpec, &output, &error));
    QVERIFY(error.contains(QStringLiteral("5")));
    QVERIFY(error.contains(QStringLiteral("嵌套")));

    // Very deep tree is rejected by depth, not by recursion overflow.
    QJsonObject deepNode = groupObject(QStringLiteral("deep"), QStringLiteral("and"), QJsonArray());
    for (int index = 0; index < 40; ++index)
        deepNode = groupObject(QStringLiteral("n%1").arg(index), QStringLiteral("and"), QJsonArray{deepNode});
    QJsonObject deepSpec;
    deepSpec.insert(QStringLiteral("version"), 1);
    deepSpec.insert(QStringLiteral("mode"), QStringLiteral("advanced"));
    deepSpec.insert(QStringLiteral("root"), deepNode);
    QVERIFY(!normalize(deepSpec, &output, &error));
    QVERIFY(error.contains(QStringLiteral("5")));

    // Array-length boundaries: raw length is checked before deduplication.
    QJsonArray listIds100;
    QJsonArray tags100;
    QJsonArray listIds101;
    QJsonArray tags101;
    for (int index = 0; index < 101; ++index) {
        listIds101.append(QStringLiteral(" l%1 ").arg(index));
        tags101.append(QStringLiteral("t%1").arg(index));
        if (index < 100) {
            listIds100.append(QStringLiteral("l%1").arg(index));
            tags100.append(QStringLiteral("t%1").arg(index));
        }
    }
    QVERIFY2(normalize(normalWith(QStringLiteral("listIds"), listIds100), &output, &error), qPrintable(error));
    QVERIFY2(normalize(normalWith(QStringLiteral("tags"), tags100), &output, &error), qPrintable(error));
    QVERIFY(!normalize(normalWith(QStringLiteral("listIds"), listIds101), &output, &error));
    QVERIFY(!normalize(normalWith(QStringLiteral("tags"), tags101), &output, &error));

    QJsonArray duplicates101;
    for (int index = 0; index < 101; ++index) duplicates101.append(0);
    QVERIFY(!normalize(normalWith(QStringLiteral("priorities"), duplicates101), &output, &error));
    QJsonArray duplicates100;
    for (int index = 0; index < 100; ++index) duplicates100.append(0);
    QVERIFY2(normalize(normalWith(QStringLiteral("priorities"), duplicates100), &output, &error),
             qPrintable(error));
    QCOMPARE(output.value(QStringLiteral("priorities")).toArray(), QJsonArray{0});

    QJsonArray hugeList;
    QJsonArray hugeTag;
    QJsonArray duplicateTag;
    for (int index = 0; index < 101; ++index) {
        hugeList.append(QStringLiteral("l%1").arg(index));
        hugeTag.append(QStringLiteral("t%1").arg(index));
    }
    for (int index = 0; index < 100; ++index) duplicateTag.append(QStringLiteral("TAG"));
    QVERIFY(!normalize(advancedSpec(QJsonArray{leaf(QStringLiteral("c"), QStringLiteral("list"),
                                                   QStringLiteral("in"), hugeList)}), &output, &error));
    QVERIFY(!normalize(advancedSpec(QJsonArray{leaf(QStringLiteral("c"), QStringLiteral("tag"),
                                                   QStringLiteral("in"), hugeTag)}), &output, &error));
    QVERIFY2(normalize(advancedSpec(QJsonArray{leaf(QStringLiteral("c"), QStringLiteral("tag"),
                                                   QStringLiteral("in"), duplicateTag)}), &output, &error),
             qPrintable(error));
    QCOMPARE(output.value(QStringLiteral("root")).toObject().value(QStringLiteral("children")).toArray().at(0)
                 .toObject().value(QStringLiteral("value")).toArray().size(), 1);

    QJsonArray duplicatePriorityIn;
    QJsonArray duplicateKindIn;
    QJsonArray duplicateStatusIn;
    for (int index = 0; index < 100; ++index) {
        duplicatePriorityIn.append(2);
        duplicateKindIn.append(QStringLiteral("task"));
        duplicateStatusIn.append(QStringLiteral("active"));
    }
    QVERIFY2(normalize(advancedSpec(QJsonArray{leaf(QStringLiteral("c"), QStringLiteral("priority"),
                                                   QStringLiteral("in"), duplicatePriorityIn)}), &output, &error),
             qPrintable(error));
    QCOMPARE(output.value(QStringLiteral("root")).toObject().value(QStringLiteral("children")).toArray().at(0)
                 .toObject().value(QStringLiteral("value")).toArray(), QJsonArray{2});
    QVERIFY2(normalize(advancedSpec(QJsonArray{leaf(QStringLiteral("c"), QStringLiteral("kind"),
                                                   QStringLiteral("notIn"), duplicateKindIn)}), &output, &error),
             qPrintable(error));
    QCOMPARE(output.value(QStringLiteral("root")).toObject().value(QStringLiteral("children")).toArray().at(0)
                 .toObject().value(QStringLiteral("value")).toArray(), stringArray({QStringLiteral("task")}));
    QVERIFY2(normalize(advancedSpec(QJsonArray{leaf(QStringLiteral("c"), QStringLiteral("status"),
                                                   QStringLiteral("in"), duplicateStatusIn)}), &output, &error),
             qPrintable(error));
    QCOMPARE(output.value(QStringLiteral("root")).toObject().value(QStringLiteral("children")).toArray().at(0)
                 .toObject().value(QStringLiteral("value")).toArray(), stringArray({QStringLiteral("active")}));

    QJsonArray duplicates101Kind;
    for (int index = 0; index < 101; ++index) duplicates101Kind.append(QStringLiteral("task"));
    QVERIFY(!normalize(advancedSpec(QJsonArray{leaf(QStringLiteral("c"), QStringLiteral("kind"),
                                                   QStringLiteral("in"), duplicates101Kind)}), &output, &error));
    QJsonArray duplicates101Status;
    for (int index = 0; index < 101; ++index) duplicates101Status.append(QStringLiteral("active"));
    QVERIFY(!normalize(advancedSpec(QJsonArray{leaf(QStringLiteral("c"), QStringLiteral("status"),
                                                   QStringLiteral("in"), duplicates101Status)}), &output, &error));
    QJsonArray duplicates101Priority;
    for (int index = 0; index < 101; ++index) duplicates101Priority.append(2);
    QVERIFY(!normalize(advancedSpec(QJsonArray{leaf(QStringLiteral("c"), QStringLiteral("priority"),
                                                   QStringLiteral("in"), duplicates101Priority)}), &output, &error));

    // String-length boundaries for IDs, values, and normal text fields.
    const QString id500 = QString(500, QLatin1Char('i'));
    const QString id501 = QString(501, QLatin1Char('i'));
    QVERIFY2(normalize(advancedSpec(QJsonArray{leaf(id500, QStringLiteral("text"), QStringLiteral("contains"),
                                                   QStringLiteral("x"))}), &output, &error),
             qPrintable(error));
    QCOMPARE(output.value(QStringLiteral("root")).toObject().value(QStringLiteral("children")).toArray().at(0)
                 .toObject().value(QStringLiteral("id")).toString().size(), 500);
    QVERIFY2(normalize(advancedSpec(QJsonArray{leaf(QStringLiteral(" ") + id500 + QStringLiteral(" "),
                                                   QStringLiteral("text"), QStringLiteral("contains"),
                                                   QStringLiteral("x"))}), &output, &error),
             qPrintable(error));
    QVERIFY(!normalize(advancedSpec(QJsonArray{leaf(id501, QStringLiteral("text"), QStringLiteral("contains"),
                                                   QStringLiteral("x"))}), &output, &error));
    QVERIFY(error.contains(QStringLiteral("500")));
    QVERIFY(error.contains(QStringLiteral("id")));

    const QString text500 = QString(500, QLatin1Char('t'));
    const QString text501 = QString(501, QLatin1Char('t'));
    QVERIFY2(normalize(advancedSpec(QJsonArray{leaf(QStringLiteral("c"), QStringLiteral("text"),
                                                   QStringLiteral("contains"),
                                                   QStringLiteral("  ") + text500 + QStringLiteral("  "))}),
                       &output, &error), qPrintable(error));
    QCOMPARE(output.value(QStringLiteral("root")).toObject().value(QStringLiteral("children")).toArray().at(0)
                 .toObject().value(QStringLiteral("value")).toString().size(), 500);
    QVERIFY(!normalize(advancedSpec(QJsonArray{leaf(QStringLiteral("c"), QStringLiteral("text"),
                                                   QStringLiteral("contains"), text501)}), &output, &error));
    QVERIFY(error.contains(QStringLiteral("500")));

    const QJsonObject keyword500 = normalWith(QStringLiteral("keyword"), text500);
    QVERIFY2(normalize(keyword500, &output, &error), qPrintable(error));
    QVERIFY(!normalize(normalWith(QStringLiteral("keyword"), text501), &output, &error));
    QVERIFY(error.contains(QStringLiteral("500")));

    QVERIFY(!normalize(advancedSpec(QJsonArray{leaf(QStringLiteral("c"), QStringLiteral("list"),
                                                   QStringLiteral("equals"), text501)}), &output, &error));
    QVERIFY(!normalize(advancedSpec(QJsonArray{leaf(QStringLiteral("c"), QStringLiteral("list"),
                                                   QStringLiteral("in"), QJsonArray{text501})}), &output, &error));

    // Whitespace-only optional keyword normalizes to empty string as in the frontend.
    QVERIFY2(normalize(normalWith(QStringLiteral("keyword"), QString(501, QLatin1Char(' '))), &output, &error),
             qPrintable(error));
    QCOMPARE(output.value(QStringLiteral("keyword")).toString(), QString());
}

void FilterSpecTest::advancedNormalizeJsonRoundTrip()
{
    const QString first = QStringLiteral(
        R"({"version":1,"mode":"advanced","root":{"op":"and","children":[)"
        R"({"field":"tag","operator":"in","value":["A","a"]},)"
        R"({"field":"text","operator":"contains","value":" x "}]}})");
    const QString second = QStringLiteral(
        R"({"root":{"children":[)"
        R"({"value":["A","a"],"operator":"in","field":"tag"},)"
        R"({"value":" x ","operator":"contains","field":"text"}],)"
        R"("op":"and"},"mode":"advanced","version":1})");

    QString firstJson;
    QString secondJson;
    QString error;
    QVERIFY2(normalizeJson(first, &firstJson, &error), qPrintable(error));
    QVERIFY2(normalizeJson(second, &secondJson, &error), qPrintable(error));
    QCOMPARE(firstJson, secondJson);

    const QJsonObject expected = parseObject(R"({
        "version":1,"mode":"advanced",
        "root":{"id":"group-1","op":"and","children":[
            {"id":"condition-2","field":"tag","operator":"in","value":["A"]},
            {"id":"condition-3","field":"text","operator":"contains","value":"x"}
        ]}
    })");
    QCOMPARE(firstJson, compactString(expected));

    QString again;
    QVERIFY2(normalizeJson(firstJson, &again, &error), qPrintable(error));
    QCOMPARE(again, firstJson);

    QString result = QStringLiteral("untouched");
    error.clear();
    QVERIFY(!normalizeJson(QStringLiteral(R"({"version":1,"mode":"advanced","root":{"op":"and","children":[{"field":"text","operator":"contains","value":""}]}})"),
                           &result, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(result, QStringLiteral("untouched"));
}

QTEST_GUILESS_MAIN(FilterSpecTest)
#include "tst_filterspec.moc"
