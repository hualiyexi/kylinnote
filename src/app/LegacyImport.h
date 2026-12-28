#ifndef KYLINMEMO_LEGACYIMPORT_H
#define KYLINMEMO_LEGACYIMPORT_H

#include <QString>
#include <functional>

namespace kl {
namespace legacyimport {

// Only the old application's default data location, never a portable override.
QString sourcePath();

enum class StartupAction { Continue, Ask, Defer };
StartupAction startupAction(const QString &source, const QString &target, bool isolated, bool background);

enum class Result { Imported, Cancelled, SourceBusy, Failed };
// Call only after the user opts in, while this process owns the startup gate.
// The callback may request cancellation until the final directory rename.
Result importData(const QString &source, const QString &target, QString *error = nullptr,
                  const std::function<bool()> &cancelled = {});

} // namespace legacyimport
} // namespace kl

#endif // KYLINMEMO_LEGACYIMPORT_H
