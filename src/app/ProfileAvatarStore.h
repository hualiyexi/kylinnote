#ifndef KYLINMEMO_PROFILEAVATARSTORE_H
#define KYLINMEMO_PROFILEAVATARSTORE_H

#include "../Common.h"

#include <QBuffer>
#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QImageWriter>
#include <QJsonObject>
#include <QList>
#include <QRect>
#include <QSaveFile>
#include <QSize>
#include <QString>
#include <QSet>
#include <QtEndian>
#include <cstring>

#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace kl {

namespace profileavatar {

// 头像接口与存储的固定限制；原图路径不接受任何请求方输入。
constexpr qint64 kMaxSourceBytes = 4 * 1024 * 1024; // 4 MiB raw upload
constexpr int kMaxDimension = 8192;                 // max side after orientation
constexpr qint64 kMaxPixels = 32000000;             // 32 MP decoded raster budget
constexpr int kOutputSize = 256;                    // canonical 256x256 square PNG
constexpr qint64 kMaxStoredBytes = 512 * 1024;      // sanity cap for a 256x256 PNG

inline QString apiPath() { return QStringLiteral("/api/v1/profile/avatar"); }

// 本机头像偏好：custom 表示已上传头像优先、否则回退产品 Logo；其余为内置变体（black/white/cinnabar/transparent）。
// 只保存稳定标识，拒绝未知值，避免把任意外部字符串写入设置。
inline QString defaultChoice() { return QStringLiteral("custom"); }
inline bool isValidChoice(const QString &choice)
{
    return choice == QLatin1String("custom") || choice == QLatin1String("black")
        || choice == QLatin1String("white") || choice == QLatin1String("cinnabar")
        || choice == QLatin1String("transparent");
}

} // namespace profileavatar

// 仅管理 <dataDir>/profile/avatar.png：固定本地 profile 目录 + 服务数据路径。
// 不读写 TaskStore、不发 snapshotChanged，也不依赖原生便签 flush。
class ProfileAvatarStore
{
public:
    // 默认使用 kl::dataDirPath()（含 KYLINMEMO_DATA_DIR 隔离覆盖）；显式 dataDir 仅供隔离测试。
    explicit ProfileAvatarStore(const QString &dataDir = QString())
        : m_dataDir(dataDir.trimmed().isEmpty() ? QString() : QDir(dataDir).absolutePath())
    {
    }

    struct Outcome {
        int status = 200;
        bool binaryPng = false; // true 时 body 为 png；否则 body 为 {ok} 或 {error}
        QByteArray png;
        QString error;
    };

    Outcome read() const
    {
        Outcome out;
        bool dirExists = false;
        QString storageError;
        // 正常缺省返回 204（避免 Chrome 78 把 404 计为控制台资源错误）；异常状态仍 JSON status。
        if (!ensureSafeProfileDir(false, &dirExists, &storageError)) {
            out.status = 404;
            out.error = QStringLiteral("头像存储状态异常。");
            return out;
        }
        if (!dirExists) {
            out.status = 204;
            return out;
        }
        const QString file = avatarFilePath();
        bool fileExists = false;
        const bool linkEntry = isLinkOrReparse(file, &fileExists);
        if (!fileExists && !linkEntry) {
            out.status = 204;
            return out;
        }
        // 绝不跟随链接/重解析点（含悬空链接、junction）或非普通文件读取。
        const QFileInfo info(file);
        if (linkEntry || !info.isFile() || !canonicalMatchesFile(file)
            || info.size() <= 0 || info.size() > profileavatar::kMaxStoredBytes) {
            out.status = 404;
            out.error = QStringLiteral("自定义头像不可用。");
            return out;
        }
        QFile handle(file);
        if (!handle.open(QIODevice::ReadOnly)) {
            out.status = 500;
            out.error = QStringLiteral("头像读取失败，请重试。");
            return out;
        }
        const QByteArray bytes = handle.read(profileavatar::kMaxStoredBytes + 1);
        if (handle.error() != QFileDevice::NoError || bytes.size() != info.size()) {
            out.status = 500;
            out.error = QStringLiteral("头像读取失败，请重试。");
            return out;
        }
        if (bytes.isEmpty() || bytes.size() > profileavatar::kMaxStoredBytes
            || !bytes.startsWith(QByteArray("\x89PNG\r\n\x1a\n", 8))) {
            out.status = 404;
            out.error = QStringLiteral("自定义头像不可用。");
            return out;
        }
        out.status = 200;
        out.binaryPng = true;
        out.png = bytes;
        out.error.clear();
        return out;
    }

    Outcome store(const QByteArray &contentType, const QByteArray &raw) const
    {
        Outcome out;
        QByteArray canonical;
        if (!renderCanonical(contentType, raw, &canonical, &out.status, &out.error)) return out;

        bool dirExists = false;
        if (!ensureSafeProfileDir(true, &dirExists, &out.error) || !dirExists) {
            out.status = 409;
            if (out.error.isEmpty()) out.error = QStringLiteral("头像存储路径不安全，请检查本地数据目录。");
            return out;
        }
        const QString file = avatarFilePath();
        bool fileExists = false;
        const bool linkEntry = isLinkOrReparse(file, &fileExists);
        // 既有目标必须是固定目录下的常规文件，拒绝覆盖链接/重解析点或特殊文件。
        if (linkEntry || (fileExists && (!QFileInfo(file).isFile() || !canonicalMatchesFile(file)))) {
            out.status = 409;
            out.error = QStringLiteral("头像目标文件路径不安全，已保留原有头像。");
            return out;
        }

        // 所有解码、裁剪、重编码均已完成；QSaveFile 原子替换且禁用直接写入回退，
        // 任一步失败（包括 commit 失败）原 avatar.png 保持字节不变，硬链接目标也不被就地改写。
        QSaveFile save(file);
        save.setDirectWriteFallback(false);
        if (!save.open(QIODevice::WriteOnly)) {
            out.status = 500;
            out.error = QStringLiteral("头像保存失败，请检查目录权限后重试。");
            return out;
        }
        if (save.write(canonical) != canonical.size()) {
            save.cancelWriting();
            out.status = 500;
            out.error = QStringLiteral("头像保存失败，请重试。");
            return out;
        }
        if (!save.commit()) {
            out.status = 500;
            out.error = QStringLiteral("头像保存失败，请重试。");
            return out;
        }
        out.status = 200;
        out.binaryPng = false;
        out.error.clear();
        return out;
    }

    Outcome remove() const
    {
        Outcome out;
        bool dirExists = false;
        if (!ensureSafeProfileDir(false, &dirExists, &out.error)) {
            out.status = 409;
            return out;
        }
        if (!dirExists) {
            out.status = 200; // 幂等恢复默认
            return out;
        }
        const QString file = avatarFilePath();
        bool fileExists = false;
        const bool linkEntry = isLinkOrReparse(file, &fileExists);
        if (!fileExists && !linkEntry) {
            out.status = 200;
            return out;
        }
        bool removed = false;
        if (linkEntry) {
            // 仅删除链接/junction 自身目录项，绝不跟随或删除目标内容。
            removed = removeLinkEntryOnly(file);
        } else {
            if (!QFileInfo(file).isFile() || !canonicalMatchesFile(file)) {
                out.status = 409;
                out.error = QStringLiteral("头像路径被非普通文件占用，未删除。");
                return out;
            }
            removed = QFile::remove(file);
        }
        if (!removed) {
            out.status = 500;
            out.error = QStringLiteral("头像移除失败，请稍后重试。");
            return out;
        }
        out.status = 200;
        out.error.clear();
        return out;
    }

    QString profileDirectory() const { return profileDirPath(); }
    QString avatarFilePath() const
    {
        return QDir(profileDirPath()).filePath(QStringLiteral("avatar.png"));
    }

private:
    QString dataDir() const
    {
        const QString path = m_dataDir.isEmpty() ? kl::dataDirPath() : m_dataDir;
        return QDir(path).absolutePath();
    }
    QString profileDirPath() const
    {
        return QDir(dataDir()).filePath(QStringLiteral("profile"));
    }
    static bool failStatus(int status, const QString &message, int *outStatus, QString *outError)
    {
        if (outStatus) *outStatus = status;
        if (outError) *outError = message;
        return false;
    }

    // 不跟随链接地检查路径自身：Windows 用 FILE_FLAG_OPEN_REPARSE_POINT 识别全部重解析点
    // （QFileInfo::isSymLink 在 Qt 5.12 漏判 NTFS junction，且 canonicalFilePath 不解析 junction）；
    // POSIX 用 lstat 识别符号链接（含悬空链接）。不可检查的现存项按不安全处理（fail closed）。
    static bool isLinkOrReparse(const QString &path, bool *exists)
    {
        if (exists) *exists = false;
#ifdef Q_OS_WIN
        const wchar_t *wide = reinterpret_cast<const wchar_t *>(path.utf16());
        HANDLE h = CreateFileW(wide, FILE_READ_ATTRIBUTES,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                               OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                               nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            h = CreateFileW(wide, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                            OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                            nullptr);
        }
        if (h == INVALID_HANDLE_VALUE) {
            const DWORD err = GetLastError();
            if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND || err == ERROR_INVALID_NAME)
                return false;
            if (exists) *exists = true; // 路径可能存在但无法安全打开检查 -> 拒绝操作
            return true;
        }
        BY_HANDLE_FILE_INFORMATION info;
        const BOOL got = GetFileInformationByHandle(h, &info);
        CloseHandle(h);
        if (!got) {
            if (exists) *exists = true;
            return true;
        }
        if (exists) *exists = true;
        return (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
        struct stat st;
        if (::lstat(QFile::encodeName(path).constData(), &st) != 0) return false;
        if (exists) *exists = true;
        return S_ISLNK(st.st_mode) != 0;
#endif
    }

    static bool removeLinkEntryOnly(const QString &path)
    {
#ifdef Q_OS_WIN
        const wchar_t *wide = reinterpret_cast<const wchar_t *>(path.utf16());
        HANDLE h = CreateFileW(wide, DELETE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                               OPEN_EXISTING,
                               FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT
                                   | FILE_FLAG_DELETE_ON_CLOSE,
                               nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            CloseHandle(h); // 最后一个句柄关闭时删除链接/junction 自身目录项
            if (GetFileAttributesW(wide) == INVALID_FILE_ATTRIBUTES) return true;
        }
        // 回退：DeleteFile/RemoveDirectory 对链接本身只删链接项，不触及目标。
        if (DeleteFileW(wide) != 0) return true;
        if (RemoveDirectoryW(wide) != 0) return true;
        return false;
#else
        return ::unlink(QFile::encodeName(path).constData()) == 0;
#endif
    }

    static bool canonicalMatchesFile(const QString &file)
    {
        const QFileInfo info(file);
        if (info.fileName() != QStringLiteral("avatar.png")) return false;
        const QString canonicalDir = QFileInfo(info.absolutePath()).canonicalFilePath();
        const QString canonicalFile = info.canonicalFilePath();
        if (canonicalDir.isEmpty() || canonicalFile.isEmpty()) return false;
        return QDir::cleanPath(canonicalFile)
            == QDir::cleanPath(QDir(canonicalDir).filePath(QStringLiteral("avatar.png")));
    }

    bool ensureSafeProfileDir(bool create, bool *exists, QString *error) const
    {
        if (exists) *exists = false;
        const QString base = dataDir();
        if (base.isEmpty() || base == QDir::rootPath()) {
            if (error) *error = QStringLiteral("头像数据目录未配置。");
            return false;
        }
        bool baseExists = false;
        if (isLinkOrReparse(base, &baseExists)) {
            if (error) *error = QStringLiteral("数据目录路径不安全。");
            return false;
        }
        if (baseExists && !QFileInfo(base).isDir()) {
            if (error) *error = QStringLiteral("数据目录路径不可用。");
            return false;
        }
        if (!baseExists) {
            if (!create) return true;
            if (!QDir().mkpath(base)) {
                if (error) *error = QStringLiteral("无法创建数据目录。");
                return false;
            }
            if (isLinkOrReparse(base, &baseExists) || !baseExists || !QFileInfo(base).isDir()) {
                if (error) *error = QStringLiteral("数据目录路径不安全。");
                return false;
            }
        }
        const QString canonicalBase = QFileInfo(base).canonicalFilePath();
        if (canonicalBase.isEmpty()) {
            if (error) *error = QStringLiteral("数据目录不可用。");
            return false;
        }
        // 子路径一律锚定在 canonical data 目录下，消除 8.3 短名/大小写差异。
        const QString expectedProfile = QDir(canonicalBase).filePath(QStringLiteral("profile"));
        for (int pass = 0; pass < 2; ++pass) {
            bool dirExistsFlag = false;
            const bool dirLink = isLinkOrReparse(expectedProfile, &dirExistsFlag);
            if (dirLink) {
                if (error) *error = QStringLiteral("头像目录不能是链接或联接，已拒绝访问。");
                return false;
            }
            if (dirExistsFlag) {
                const QFileInfo dirInfo(expectedProfile);
                if (!dirInfo.isDir() || dirInfo.canonicalFilePath().isEmpty()
                    || QDir::cleanPath(dirInfo.canonicalFilePath()) != QDir::cleanPath(expectedProfile)) {
                    if (error) *error = QStringLiteral("头像目录路径不安全，已拒绝访问。");
                    return false;
                }
                if (exists) *exists = true;
                return true;
            }
            if (!create) return true;
            if (pass == 0) {
                QDir(canonicalBase).mkdir(QStringLiteral("profile"));
                continue; // 复查创建结果（含并发占位失败）
            }
            break;
        }
        if (error) *error = QStringLiteral("无法创建头像目录。");
        return false;
    }

    static bool formatAllowedForMime(const QByteArray &mime, const QByteArray &detected)
    {
        if (mime == "image/png") return detected == "png";
        if (mime == "image/jpeg") return detected == "jpeg" || detected == "jpg";
        if (mime == "image/webp") return detected == "webp";
        return false;
    }

    static bool runtimeDecoderAvailable(const QByteArray &mime)
    {
        const QList<QByteArray> formats = QImageReader::supportedImageFormats();
        QSet<QByteArray> supported;
        for (const QByteArray &format : formats) supported.insert(format.toLower());
        if (mime == "image/png") return supported.contains("png");
        if (mime == "image/jpeg") return supported.contains("jpeg") || supported.contains("jpg");
        if (mime == "image/webp") return supported.contains("webp");
        return false;
    }

    static bool withinPixelLimits(const QSize &size)
    {
        if (!size.isValid() || size.width() <= 0 || size.height() <= 0) return false;
        if (size.width() > profileavatar::kMaxDimension || size.height() > profileavatar::kMaxDimension)
            return false;
        return qint64(size.width()) * qint64(size.height()) <= profileavatar::kMaxPixels;
    }

    static bool renderCanonical(const QByteArray &contentType, const QByteArray &raw,
                                QByteArray *png, int *status, QString *error)
    {
        if (raw.isEmpty())
            return failStatus(400, QStringLiteral("头像图片不能为空。"), status, error);
        if (raw.size() > profileavatar::kMaxSourceBytes)
            return failStatus(413, QStringLiteral("头像原图不能超过 4 MiB。"), status, error);

        const QByteArray mime = contentType.toLower().trimmed();
        if (mime != "image/png" && mime != "image/jpeg" && mime != "image/webp")
            return failStatus(415, QStringLiteral("仅支持 PNG、JPEG 或 WebP 图片。"), status, error);
        if (!runtimeDecoderAvailable(mime)) {
            return failStatus(415, mime == "image/webp"
                ? QStringLiteral("当前环境不支持 WebP 解码，请使用 PNG 或 JPEG。")
                : QStringLiteral("当前环境不支持该图片格式解码，请使用 PNG 或 JPEG。"), status, error);
        }

        QBuffer probeBuffer;
        probeBuffer.setData(raw);
        if (!probeBuffer.open(QIODevice::ReadOnly))
            return failStatus(422, QStringLiteral("图片内容无法读取。"), status, error);
        QImageReader probe(&probeBuffer);
        probe.setDecideFormatFromContent(true);
        const QByteArray detected = probe.format().toLower();
        if (!formatAllowedForMime(mime, detected))
            return failStatus(415, QStringLiteral("图片实际格式不在许可范围内或与 Content-Type 不符。"), status, error);

        QBuffer buffer;
        buffer.setData(raw);
        if (!buffer.open(QIODevice::ReadOnly))
            return failStatus(422, QStringLiteral("图片内容无法读取。"), status, error);
        QImageReader reader(&buffer);
        reader.setDecideFormatFromContent(true);
        // Qt 5.12 原生处理 EXIF Orientation（含旋转与镜像），像素烘入后再规范化输出。
        reader.setAutoTransform(true);
        if (!reader.canRead())
            return failStatus(422, QStringLiteral("图片文件损坏或无法解码。"), status, error);
        if (!withinPixelLimits(reader.size()))
            return failStatus(422, QStringLiteral("图片尺寸超出限制（单边不超过 8192 像素且总像素不超过 3200 万），或尺寸无效。"),
                              status, error);

        const QImage decoded = reader.read();
        if (decoded.isNull())
            return failStatus(422, QStringLiteral("图片解码失败，文件可能已损坏或被截断。"), status, error);
        if (!withinPixelLimits(decoded.size()))
            return failStatus(422, QStringLiteral("图片解码后尺寸超出限制。"), status, error);

        const QImage oriented = decoded.convertToFormat(QImage::Format_ARGB32);
        const int side = qMin(oriented.width(), oriented.height());
        const QRect square((oriented.width() - side) / 2, (oriented.height() - side) / 2, side, side);
        const QImage scaled = oriented.copy(square)
            .scaled(profileavatar::kOutputSize, profileavatar::kOutputSize,
                    Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
            .convertToFormat(QImage::Format_ARGB32);
        if (scaled.isNull() || scaled.width() != profileavatar::kOutputSize
            || scaled.height() != profileavatar::kOutputSize)
            return failStatus(500, QStringLiteral("头像缩放失败。"), status, error);

        // 从全新空白 QImage 逐行拷贝像素，不带入原图的 EXIF/文本/ICC/分辨率等任何元数据。
        QImage clean(profileavatar::kOutputSize, profileavatar::kOutputSize, QImage::Format_ARGB32);
        clean.fill(Qt::transparent);
        clean.setDotsPerMeterX(0);
        clean.setDotsPerMeterY(0);
        for (int y = 0; y < profileavatar::kOutputSize; ++y) {
            std::memcpy(clean.scanLine(y), scaled.constScanLine(y),
                        size_t(profileavatar::kOutputSize) * 4u);
        }

        QByteArray encoded;
        QBuffer out(&encoded);
        if (!out.open(QIODevice::WriteOnly))
            return failStatus(500, QStringLiteral("头像编码失败。"), status, error);
        QImageWriter writer(&out, "PNG");
        if (!writer.write(clean) || encoded.isEmpty())
            return failStatus(500, QStringLiteral("头像编码失败，请重试。"), status, error);
        QByteArray stripped;
        if (!stripPngAncillaryChunks(encoded, &stripped) || stripped.isEmpty())
            return failStatus(500, QStringLiteral("头像编码校验失败。"), status, error);
        *png = stripped;
        if (status) *status = 200;
        if (error) error->clear();
        return true;
    }

    // 仅保留 PNG 关键块（首字节 bit5==0，如 IHDR/IDAT/IEND），丢弃全部辅助元数据块。
    // 不改动保留块的 length/type/data/CRC 原字节，满足 PNG 规范对丢弃 ancillary 块的要求。
    static bool stripPngAncillaryChunks(const QByteArray &encoded, QByteArray *clean)
    {
        if (!clean || !encoded.startsWith(QByteArray("\x89PNG\r\n\x1a\n", 8))) return false;
        const char *raw = encoded.constData();
        const qint64 total = encoded.size();
        QByteArray out = QByteArray("\x89PNG\r\n\x1a\n", 8);
        qint64 pos = 8;
        bool sawIhdr = false, sawIdat = false, sawIend = false;
        while (pos < total) {
            if (sawIend || total - pos < 12) return false;
            const quint32 len = qFromBigEndian<quint32>(reinterpret_cast<const uchar *>(raw + pos));
            if (qint64(len) > total - pos - 12) return false;
            const char *type = raw + pos + 4;
            const bool critical = (static_cast<quint8>(type[0]) & 0x20u) == 0u;
            const QByteArray chunkType = encoded.mid(int(pos + 4), 4);
            if (!sawIhdr && chunkType != "IHDR") return false;
            if (chunkType == "IHDR") { if (sawIhdr) return false; sawIhdr = true; }
            if (chunkType == "IDAT") sawIdat = true;
            if (chunkType == "IEND") { if (len != 0) return false; sawIend = true; }
            if (critical) out.append(raw + pos, int(len) + 12);
            pos += qint64(len) + 12;
        }
        if (!sawIhdr || !sawIdat || !sawIend || pos != total) return false;
        *clean = out;
        return true;
    }

    QString m_dataDir;
};

} // namespace kl

#endif // KYLINMEMO_PROFILEAVATARSTORE_H
