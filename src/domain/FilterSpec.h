#ifndef KYLINLIST_FILTERSPEC_H
#define KYLINLIST_FILTERSPEC_H

#include <QJsonObject>
#include <QString>

namespace kl {
namespace filterspec {

// Validates and canonicalizes a saved filter definition. The accepted JSON
// schema and normalization rules mirror web/src/filters.ts. On success,
// *normalized (when non-null) receives a canonical QJsonObject and *error
// (when non-null) is cleared. On failure, returns false, leaves *normalized
// untouched, and writes a non-empty message to *error (when non-null).
bool normalize(const QJsonObject &input, QJsonObject *normalized, QString *error);

// Parses json, then applies normalize(). On success, *normalizedJson (when
// non-null) receives a deterministic compact JSON representation. Failure
// semantics match normalize(); non-object JSON is rejected.
bool normalizeJson(const QString &json, QString *normalizedJson, QString *error);

} // namespace filterspec
} // namespace kl

#endif // KYLINLIST_FILTERSPEC_H
