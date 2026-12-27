#include "TextStatistics.h"

#include <QRegularExpression>
#include <QTextBoundaryFinder>
#include <QVector>

namespace kl {
namespace {

bool isEscaped(const QString &text, int position)
{
    int slashes = 0;
    for (int i = position - 1; i >= 0 && text.at(i) == QLatin1Char('\\'); --i) ++slashes;
    return slashes % 2 != 0;
}

int findToken(const QString &text, const QString &token, int from)
{
    int position = from;
    while ((position = text.indexOf(token, position)) >= 0) {
        if (!isEscaped(text, position)) return position;
        position += token.size();
    }
    return -1;
}

int closingBracket(const QString &text, int from)
{
    int depth = 0;
    for (int i = from; i < text.size(); ++i) {
        if (isEscaped(text, i)) continue;
        if (text.at(i) == QLatin1Char('[')) ++depth;
        else if (text.at(i) == QLatin1Char(']')) {
            if (depth == 0) return i;
            --depth;
        }
    }
    return -1;
}

int closingParenthesis(const QString &text, int from)
{
    int depth = 0;
    for (int i = from; i < text.size(); ++i) {
        if (isEscaped(text, i)) continue;
        if (text.at(i) == QLatin1Char('(')) ++depth;
        else if (text.at(i) == QLatin1Char(')')) {
            if (depth == 0) return i;
            --depth;
        }
    }
    return -1;
}

int closingStyleTag(const QString &text, const QString &opening, const QString &closing, int from)
{
    int depth = 0;
    for (int i = from; i < text.size(); ++i) {
        if (isEscaped(text, i)) continue;
        if (text.midRef(i, opening.size()) == opening) { ++depth; i += opening.size() - 1; }
        else if (text.midRef(i, closing.size()) == closing) {
            if (depth == 0) return i;
            --depth; i += closing.size() - 1;
        }
    }
    return -1;
}

void appendInline(QString *plain, const QString &text, int depth = 0)
{
    if (depth > 16) { *plain += text; return; }
    int i = 0;
    while (i < text.size()) {
        if (text.at(i) == QLatin1Char('\\') && i + 1 < text.size()) {
            *plain += text.at(i + 1);
            i += 2;
            continue;
        }
        if (text.at(i) == QLatin1Char('`')) {
            const int end = findToken(text, QStringLiteral("`"), i + 1);
            if (end > i + 1) {
                *plain += text.mid(i + 1, end - i - 1);
                i = end + 1;
                continue;
            }
        }
        if (text.at(i) == QLatin1Char('<')) {
            QString opening, closing;
            if (text.midRef(i, 3) == QLatin1String("<u>")) {
                opening = QStringLiteral("<u>");
                closing = QStringLiteral("</u>");
            } else {
                static const QRegularExpression mark(QStringLiteral("^<mark data-color=\"(yellow|green|blue|pink|purple)\">"));
                const QRegularExpressionMatch match = mark.match(text.mid(i));
                if (match.hasMatch()) {
                    opening = match.captured(0);
                    closing = QStringLiteral("</mark>");
                }
            }
            if (!opening.isEmpty()) {
                const int end = closingStyleTag(text, closing == QLatin1String("</mark>") ? QStringLiteral("<mark ") : opening,
                                                closing, i + opening.size());
                if (end > i + opening.size()) {
                    appendInline(plain, text.mid(i + opening.size(), end - i - opening.size()), depth + 1);
                    i = end + closing.size();
                    continue;
                }
            }
        }
        QString delimiter;
        if (text.mid(i, 2) == QStringLiteral("**") || text.mid(i, 2) == QStringLiteral("__")
            || text.mid(i, 2) == QStringLiteral("~~")) {
            delimiter = text.mid(i, 2);
        } else if (text.at(i) == QLatin1Char('*') || text.at(i) == QLatin1Char('_')) {
            delimiter = text.at(i);
        }
        if (!delimiter.isEmpty()) {
            const int end = findToken(text, delimiter, i + delimiter.size());
            if (end > i + delimiter.size()) {
                appendInline(plain, text.mid(i + delimiter.size(), end - i - delimiter.size()), depth + 1);
                i = end + delimiter.size();
                continue;
            }
        }
        if (text.at(i) == QLatin1Char('[')) {
            const int bracket = closingBracket(text, i + 1);
            if (bracket > i + 1 && bracket + 1 < text.size() && text.at(bracket + 1) == QLatin1Char('(')) {
                const int parenthesis = closingParenthesis(text, bracket + 2);
                if (parenthesis > bracket + 2) {
                    appendInline(plain, text.mid(i + 1, bracket - i - 1), depth + 1);
                    i = parenthesis + 1;
                    continue;
                }
            }
        }
        *plain += text.at(i);
        ++i;
    }
}

enum class CodeLine { Fence, Content, Normal };

CodeLine codeLine(const QStringList &lines, int line)
{
    bool inside = false;
    QChar marker;
    for (int i = 0; i <= line && i < lines.size(); ++i) {
        const QString trimmed = lines.at(i).trimmed();
        const bool fence = trimmed.startsWith(QStringLiteral("```")) || trimmed.startsWith(QStringLiteral("~~~"));
        if (i == line) return fence ? CodeLine::Fence : (inside ? CodeLine::Content : CodeLine::Normal);
        if (fence) {
            const QChar current = trimmed.at(0);
            if (!inside) { inside = true; marker = current; }
            else if (current == marker) inside = false;
        }
    }
    return CodeLine::Normal;
}

QString plainLine(const QString &source, CodeLine code)
{
    if (code == CodeLine::Fence) return QString();
    if (code == CodeLine::Content) return source;
    static const QRegularExpression prefix(QStringLiteral(
        "^([ \\t]*)(?:#{1,6}[ \\t]+|[-+*][ \\t]+(?:\\[[ xX]\\][ \\t]+)?|[0-9]+[.)][ \\t]+|>[ \\t]?)"));
    QString text = source;
    const QRegularExpressionMatch match = prefix.match(text);
    if (match.hasMatch()) text.replace(0, match.capturedLength(), match.captured(1));
    QString plain;
    appendInline(&plain, text);
    return plain;
}

} // namespace

QString statisticsPlainText(const QString &source)
{
    const QStringList lines = source.split(QLatin1Char('\n'), QString::KeepEmptyParts);
    QStringList plain;
    for (int i = 0; i < lines.size(); ++i) plain.append(plainLine(lines.at(i), codeLine(lines, i)));
    return plain.join(QLatin1Char('\n'));
}

TextStatistics statisticsFromPlainText(const QString &title, const QString &plainBody,
                                       const QStringList &checklist)
{
    const QString text = title + QLatin1Char('\n') + plainBody + QLatin1Char('\n') + checklist.join(QLatin1Char('\n'));
    TextStatistics result;
    QTextBoundaryFinder finder(QTextBoundaryFinder::Word, text);
    int start = 0;
    while (true) {
        const int end = finder.toNextBoundary();
        if (end < 0) break;
        const QString part = text.mid(start, end - start);
        for (const QChar ch : part) {
            if (ch.isLetterOrNumber()) {
                ++result.words;
                break;
            }
        }
        start = end;
    }
    QString characters = text;
    characters.remove(QLatin1Char('\r'));
    characters.remove(QLatin1Char('\n'));
    result.characters = characters.toUcs4().size();
    return result;
}

} // namespace kl
