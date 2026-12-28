#include "UpdateManifest.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>

namespace kl {
namespace updates {
namespace {

const QRegularExpression &versionPattern()
{
    static const QRegularExpression pattern(
        QStringLiteral("^(0|[1-9][0-9]*)\\.(0|[1-9][0-9]*)\\.(0|[1-9][0-9]*)$"));
    return pattern;
}

bool isHex64(const QString &text)
{
    if (text.size() != 64) return false;
    for (const QChar ch : text) {
        const ushort value = ch.unicode();
        const bool ok = (value >= '0' && value <= '9') || (value >= 'a' && value <= 'f');
        if (!ok) return false;
    }
    return true;
}

bool variantAllowed(const QString &platform, const QString &variant)
{
    if (platform == QStringLiteral("linux"))
        return variant == QStringLiteral("system-qt");
    if (platform == QStringLiteral("windows"))
        return variant == QStringLiteral("setup") || variant == QStringLiteral("portable");
    return false;
}

} // namespace

const UpdateArtifact *UpdateManifest::findArtifact(const QString &platform, const QString &arch,
                                                   const QString &variant) const
{
    // user-bundle 只从独立的 userBundles 池里选，artifacts 只放 linux system-qt
    // 与 windows setup/portable；旧 bundled-qt 已退休，不接受也不回退。
    const QVector<UpdateArtifact> &pool =
        variant == QStringLiteral("user-bundle") ? userBundles : artifacts;
    for (const UpdateArtifact &artifact : pool) {
        if (artifact.platform == platform && artifact.arch == arch && artifact.variant == variant)
            return &artifact;
    }
    return nullptr;
}

bool parseStrictVersion(const QString &text, VersionTriple *out)
{
    const QString trimmed = text.trimmed();
    if (!versionPattern().match(trimmed).hasMatch()) return false;
    const QStringList parts = trimmed.split(QLatin1Char('.'));
    bool ok[3] = {false, false, false};
    if (out) {
        out->major = parts.at(0).toInt(&ok[0]);
        out->minor = parts.at(1).toInt(&ok[1]);
        out->patch = parts.at(2).toInt(&ok[2]);
    } else {
        for (int i = 0; i < 3; ++i) parts.at(i).toInt(&ok[i]);
    }
    return ok[0] && ok[1] && ok[2];
}

int compareVersions(const VersionTriple &left, const VersionTriple &right)
{
    if (left.major != right.major) return left.major < right.major ? -1 : 1;
    if (left.minor != right.minor) return left.minor < right.minor ? -1 : 1;
    if (left.patch != right.patch) return left.patch < right.patch ? -1 : 1;
    return 0;
}

bool isValidArtifactPath(const QString &path, const QString &version)
{
    if (path.isEmpty() || path.startsWith(QLatin1Char('/'))
        || path.contains(QLatin1Char('\\')))
        return false;
    const QString prefix = QStringLiteral("files/") + version + QStringLiteral("/");
    if (!path.startsWith(prefix)) return false;
    const QString rest = path.mid(prefix.size());
    if (rest.isEmpty() || rest.startsWith(QLatin1Char('/')) || rest.endsWith(QLatin1Char('/')))
        return false;
    const QStringList segments = path.split(QLatin1Char('/'));
    for (const QString &segment : segments)
        if (segment.isEmpty() || segment == QStringLiteral("..") || segment == QStringLiteral("."))
            return false;
    return segments.size() >= 4;  // files/<version>/<target>/<文件名>
}

UpdateManifest parseManifest(const QByteArray &json, QString *error)
{
    auto fail = [error](const QString &message) {
        if (error) *error = message;
        return UpdateManifest();
    };
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return fail(QStringLiteral("更新清单不是有效的 JSON：%1").arg(parseError.errorString()));
    const QJsonObject object = document.object();
    UpdateManifest manifest;
    const int schemaVersion = object.value(QStringLiteral("schemaVersion")).toInt(-1);
    if (schemaVersion != 1)
        return fail(QStringLiteral("更新清单协议版本 %1 不受支持").arg(schemaVersion));
    manifest.schemaVersion = schemaVersion;
    manifest.channel = object.value(QStringLiteral("channel")).toString();
    if (manifest.channel != QStringLiteral("stable"))
        return fail(QStringLiteral("更新清单通道 %1 不受支持").arg(manifest.channel));
    manifest.version = object.value(QStringLiteral("version")).toString().trimmed();
    if (!parseStrictVersion(manifest.version, nullptr))
        return fail(QStringLiteral("更新清单版本号 %1 不是有效的 X.Y.Z").arg(manifest.version));
    manifest.publishedAt = object.value(QStringLiteral("publishedAt")).toString().trimmed();
    if (manifest.publishedAt.isEmpty())
        return fail(QStringLiteral("更新清单缺少发布时间"));
    manifest.notes = object.value(QStringLiteral("notes")).toString();
    const auto parsePool = [](const QJsonValue &poolValue, bool required, bool userBundlePool,
                              const QString &name, const QString &version,
                              QVector<UpdateArtifact> *out, QString *outError) -> bool {
        if (!poolValue.isArray()) {
            if (!required && poolValue.isUndefined()) return true;
            if (outError) *outError = QStringLiteral("更新清单 %1 不是数组").arg(name);
            return false;
        }
        const QJsonArray items = poolValue.toArray();
        if (required && items.isEmpty()) {
            if (outError) *outError = QStringLiteral("更新清单 %1 为空").arg(name);
            return false;
        }
        QVector<QString> targets;
        for (int i = 0; i < items.size(); ++i) {
            auto failItem = [outError, &name, i](const QString &detail) {
                if (outError) *outError = QStringLiteral("%1[%2] %3").arg(name).arg(i).arg(detail);
                return false;
            };
            const QJsonValue value = items.at(i);
            if (!value.isObject()) return failItem(QStringLiteral("不是对象"));
            const QJsonObject item = value.toObject();
            UpdateArtifact artifact;
            artifact.platform = item.value(QStringLiteral("platform")).toString().toLower();
            artifact.arch = item.value(QStringLiteral("arch")).toString().toLower();
            artifact.variant = item.value(QStringLiteral("variant")).toString().toLower();
            artifact.packageVersion = item.value(QStringLiteral("packageVersion")).toString().trimmed();
            artifact.path = item.value(QStringLiteral("path")).toString().trimmed();
            const QString hash = item.value(QStringLiteral("sha256")).toString().toLower();
            const QJsonValue sizeValue = item.value(QStringLiteral("size"));
            const double sizeDouble = sizeValue.toDouble(-1);
            if (artifact.platform != QStringLiteral("linux")
                && artifact.platform != QStringLiteral("windows"))
                return failItem(QStringLiteral("平台 %1 不受支持").arg(artifact.platform));
            if (artifact.arch != QStringLiteral("arm64") && artifact.arch != QStringLiteral("amd64"))
                return failItem(QStringLiteral("架构 %1 不受支持").arg(artifact.arch));
            if (userBundlePool) {
                // userBundles 只放 Linux 的 user-bundle；字段沿用 artifact。
                if (artifact.platform != QStringLiteral("linux")
                    || artifact.variant != QStringLiteral("user-bundle"))
                    return failItem(QStringLiteral("只允许 platform=linux 且 variant=user-bundle"));
            } else if (!variantAllowed(artifact.platform, artifact.variant)) {
                return failItem(QStringLiteral("安装形式 %1 不受支持").arg(artifact.variant));
            }
            if (artifact.packageVersion != version)
                return failItem(QStringLiteral("包版本 %1 与清单版本 %2 不一致")
                                    .arg(artifact.packageVersion, version));
            if (!isValidArtifactPath(artifact.path, version))
                return failItem(QStringLiteral("文件路径 %1 不合法").arg(artifact.path));
            if (!isHex64(hash)) return failItem(QStringLiteral("sha256 格式不正确"));
            // 先限定在 double 可精确表示整数的安全范围内，避免超大数转 qint64 溢出。
            if (!sizeValue.isDouble() || !(sizeDouble >= 0 && sizeDouble <= 9007199254740992.0)
                || sizeDouble != std::floor(sizeDouble))
                return failItem(QStringLiteral("size 不正确"));
            artifact.sha256 = hash;
            artifact.size = static_cast<qint64>(sizeDouble);
            const QString target = artifact.platform + QLatin1Char('-') + artifact.arch
                + QLatin1Char('-') + artifact.variant;
            if (targets.contains(target))
                return failItem(QStringLiteral("与其他条目重复：%1").arg(target));
            targets.append(target);
            out->append(artifact);
        }
        return true;
    };
    QString poolError;
    if (!parsePool(object.value(QStringLiteral("artifacts")), true, false,
                   QStringLiteral("artifacts"), manifest.version, &manifest.artifacts, &poolError))
        return fail(poolError);
    if (object.contains(QStringLiteral("userBundles"))) {
        manifest.userBundles.clear();
        if (!parsePool(object.value(QStringLiteral("userBundles")), false, true,
                       QStringLiteral("userBundles"), manifest.version, &manifest.userBundles,
                       &poolError))
            return fail(poolError);
    }
    // 可选的 history 数组：每项严格含合法 version、非空 publishedAt、notes 字符串；
    // 版本重复即拒绝，结果按版本升序规范化（与数组书写顺序无关）。
    if (object.contains(QStringLiteral("history"))) {
        const QJsonValue historyValue = object.value(QStringLiteral("history"));
        if (!historyValue.isArray())
            return fail(QStringLiteral("更新清单 history 不是数组"));
        const QJsonArray history = historyValue.toArray();
        QVector<ReleaseNote> notes;
        QVector<VersionTriple> seen;
        for (int i = 0; i < history.size(); ++i) {
            const QJsonValue value = history.at(i);
            if (!value.isObject())
                return fail(QStringLiteral("history[%1] 不是对象").arg(i));
            const QJsonObject item = value.toObject();
            ReleaseNote note;
            note.version = item.value(QStringLiteral("version")).toString().trimmed();
            if (!parseStrictVersion(note.version, nullptr))
                return fail(QStringLiteral("history[%1] 版本号 %2 不是有效的 X.Y.Z")
                                .arg(i).arg(note.version));
            note.publishedAt = item.value(QStringLiteral("publishedAt")).toString().trimmed();
            if (note.publishedAt.isEmpty())
                return fail(QStringLiteral("history[%1] 缺少发布时间").arg(i));
            if (!item.value(QStringLiteral("notes")).isString())
                return fail(QStringLiteral("history[%1] 缺少 notes 字符串").arg(i));
            note.notes = item.value(QStringLiteral("notes")).toString();
            VersionTriple triple;
            parseStrictVersion(note.version, &triple);
            for (const VersionTriple &existing : seen) {
                if (compareVersions(existing, triple) == 0)
                    return fail(QStringLiteral("history[%1] 版本 %2 重复")
                                    .arg(i).arg(note.version));
            }
            seen.append(triple);
            notes.append(note);
        }
        std::sort(notes.begin(), notes.end(), [](const ReleaseNote &left, const ReleaseNote &right) {
            VersionTriple a, b;
            parseStrictVersion(left.version, &a);
            parseStrictVersion(right.version, &b);
            return compareVersions(a, b) < 0;
        });
        manifest.history = notes;
    }
    if (error) error->clear();
    return manifest;
}

QVector<ReleaseNote> releaseNotesForUpgrade(const UpdateManifest &manifest,
                                            const QString &currentVersion)
{
    QVector<ReleaseNote> result;
    VersionTriple target;
    if (!parseStrictVersion(manifest.version, &target))
        return result;
    VersionTriple current;
    const bool comparable = parseStrictVersion(currentVersion, &current);
    if (manifest.history.isEmpty()) {
        // 旧清单协议：没有逐版本公告，回退为清单自身的 notes。
        if (!comparable || compareVersions(target, current) > 0) {
            ReleaseNote note;
            note.version = manifest.version;
            note.publishedAt = manifest.publishedAt;
            note.notes = manifest.notes;
            result.append(note);
        }
        return result;
    }
    for (const ReleaseNote &note : manifest.history) {
        VersionTriple version;
        if (!parseStrictVersion(note.version, &version)) continue;
        if (!comparable) continue;
        if (compareVersions(current, version) < 0 && compareVersions(version, target) <= 0)
            result.append(note);
    }
    return result;
}

} // namespace updates
} // namespace kl
