#ifndef KYLINLIST_TEXTSTATISTICS_H
#define KYLINLIST_TEXTSTATISTICS_H

#include <QString>
#include <QStringList>

namespace kl {

struct TextStatistics {
    int words = 0;
    int characters = 0;
};

// Keep the detail information popup's editor-specific Markdown semantics.
QString statisticsPlainText(const QString &source);
TextStatistics statisticsFromPlainText(const QString &title, const QString &plainBody,
                                       const QStringList &checklist);

} // namespace kl

#endif
