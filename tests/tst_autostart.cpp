#include <QtTest/QtTest>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

#include "app/updates/InstallIdentity.h"
#include "platform/Autostart.h"

#ifdef Q_OS_LINUX
#include <QTextCodec>
#include <unistd.h>

namespace {

bool writeFile(const QString &path, const QByteArray &data)
{
    QFile file(path);
    return QDir().mkpath(QFileInfo(path).absolutePath()) && file.open(QIODevice::WriteOnly)
        && file.write(data) == data.size() && file.flush();
}

QByteArray readFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

void restoreEnv(const char *key, const QByteArray &value)
{
    if (value.isNull()) qunsetenv(key);
    else qputenv(key, value);
}

} // namespace
#endif

using kl::Autostart;

class AutostartTest : public QObject {
    Q_OBJECT
#ifdef Q_OS_LINUX
    QTemporaryDir m_temp;
    QTextCodec *const m_oldCodec = QTextCodec::codecForLocale();
    const QByteArray m_oldHome = qgetenv("HOME");
    const QByteArray m_oldConfig = qgetenv("XDG_CONFIG_HOME");
    const QByteArray m_oldIdentity = qgetenv("KYLINMEMO_UPDATE_INSTALL_INFO_PATH");
    QString m_home, m_config, m_manifest, m_target, m_legacy;

    bool setVariant(const QString &variant)
    {
        return writeFile(m_manifest, QStringLiteral(
            "{\"product\":\"kylinmemo\",\"platform\":\"linux\",\"version\":\"%1\",\"arch\":\"%2\",\"variant\":\"%3\"}")
            .arg(QStringLiteral(KYLINMEMO_VERSION), kl::updates::currentBuildArch(), variant).toUtf8());
    }

private slots:
    void initTestCase()
    {
        // 旧构建容器可能只有 C locale；固定本测试进程的路径编码。
        QTextCodec::setCodecForLocale(QTextCodec::codecForName("UTF-8"));
    }

    void cleanupTestCase()
    {
        const bool removed = m_temp.remove();
        QTextCodec::setCodecForLocale(m_oldCodec);
        QVERIFY(removed);
    }

    void init()
    {
        // 在调用任何能改动自启项的 API 前，先核实 HOME、XDG 和实际目标均在临时目录。
        QVERIFY(m_temp.isValid());
        const QString root = QDir(m_temp.path()).filePath(QString::fromLatin1(QTest::currentTestFunction()));
        m_home = root + QStringLiteral("/home");
        m_config = root + QStringLiteral("/设置 目录");
        m_manifest = root + QStringLiteral("/install-info.json");
        m_target = m_config + QStringLiteral("/autostart/kylinmemo-user.desktop");
        m_legacy = m_home + QStringLiteral("/.config/autostart/kylinmemo.desktop");
        QVERIFY(QDir().mkpath(m_home));
        QVERIFY(qputenv("HOME", QFile::encodeName(m_home)));
        QVERIFY(qputenv("XDG_CONFIG_HOME", QFile::encodeName(m_config)));
        QVERIFY(qputenv("KYLINMEMO_UPDATE_INSTALL_INFO_PATH", QFile::encodeName(m_manifest)));
        QVERIFY(setVariant(QStringLiteral("user-bundle")));
        QCOMPARE(QDir::homePath(), m_home);
        QCOMPARE(Autostart::filePath(), m_target);
    }

    void cleanup()
    {
        Autostart::setArguments({QStringLiteral("--background")});
        restoreEnv("HOME", m_oldHome);
        restoreEnv("XDG_CONFIG_HOME", m_oldConfig);
        restoreEnv("KYLINMEMO_UPDATE_INSTALL_INFO_PATH", m_oldIdentity);
    }

    void userEntryLifecycle()
    {
        QVERIFY(writeFile(m_legacy, "keep system entry"));
        QVERIFY(!Autostart::isInstalled());
        QString error;
        QVERIFY2(Autostart::ensureInstalled(&error), qPrintable(error));
        QVERIFY(Autostart::isInstalled());
        const QByteArray original = readFile(m_target);
        const QByteArray command = "Exec=\"" + m_home.toUtf8() + "/.local/opt/kylinmemo/current/bin/kylinmemo\"";
        QVERIFY(original.split('\n').contains(command + " --background"));
        QVERIFY(original.split('\n').contains("X-KylinMemo-Managed=user-bundle"));
        QVERIFY(QFileInfo(m_target).permission(QFile::ExeOwner));
        QVERIFY(Autostart::ensureInstalled());
        QCOMPARE(readFile(m_target), original);
        Autostart::setArguments({QStringLiteral("--open"), QStringLiteral("任务 %u")});
        QVERIFY(Autostart::setEnabled(true));
        QVERIFY(readFile(m_target).split('\n').contains(command + QStringLiteral(" --open \"任务 %%u\"").toUtf8()));
        QVERIFY(Autostart::setEnabled(false));
        QVERIFY(!QFile::exists(m_target));
        QVERIFY(!Autostart::isInstalled());
        QVERIFY(Autostart::setEnabled(false));
        QCOMPARE(readFile(m_legacy), QByteArray("keep system entry"));
    }

    void escapedHomeMatchesInstaller()
    {
        const QString special = m_home + QStringLiteral("/用户 甲% $ ` \" \\");
        QVERIFY(QDir().mkpath(special));
        QVERIFY(qputenv("HOME", QFile::encodeName(special)));
        QCOMPARE(QDir::homePath(), special);
        QCOMPARE(Autostart::filePath(), m_target);
        QVERIFY(Autostart::ensureInstalled());
        const QByteArray expected = "Exec=\"" + m_home.toUtf8()
            + QStringLiteral(R"(/用户 甲%% \\$ \\` \\" \\\\/.local/opt/kylinmemo/current/bin/kylinmemo" --background)").toUtf8();
        QVERIFY(readFile(m_target).split('\n').contains(expected));
        QVERIFY(Autostart::isInstalled());
    }

    void missingOrRelativeConfigUsesHome()
    {
        const QString fallback = m_home + QStringLiteral("/.config/autostart/kylinmemo-user.desktop");
        QVERIFY(qunsetenv("XDG_CONFIG_HOME"));
        QCOMPARE(Autostart::filePath(), fallback);
        QVERIFY(Autostart::ensureInstalled());
        QVERIFY(qputenv("XDG_CONFIG_HOME", "relative"));
        QCOMPARE(Autostart::filePath(), fallback);
        QVERIFY(Autostart::isInstalled());
        QVERIFY(Autostart::setEnabled(false));
        QVERIFY(!QFile::exists(fallback));
    }

    void refusesUnmanagedEntries()
    {
        const QByteArray group = "[Desktop Entry]\n";
        const QByteArray marker = "X-KylinMemo-Managed=user-bundle\n";
        const QByteArray exec = "Exec=\"" + m_home.toUtf8() + "/.local/opt/kylinmemo/current/bin/kylinmemo\" --background\n";
        const QList<QByteArray> files = {
            group + exec,
            group + marker + "Exec=/usr/bin/kylinmemo --background\n",
            group + exec + "[Desktop Action Other]\n" + marker,
            group + exec + marker + marker,
            group + exec + marker + "Exec=/bin/true\n"
        };
        for (const auto &bytes : files) {
            QVERIFY(writeFile(m_target, bytes));
            QVERIFY(!Autostart::isInstalled());
            QString error;
            QVERIFY(!Autostart::ensureInstalled(&error));
            QVERIFY(!error.isEmpty());
            QVERIFY(!Autostart::setEnabled(false));
            QCOMPARE(readFile(m_target), bytes);
        }
    }

    void refusesLinkedEntries()
    {
        QVERIFY(Autostart::ensureInstalled());
        const QString other = m_home + QStringLiteral("/other.desktop");
        const QByteArray original = readFile(m_target);
        QVERIFY(QFile::rename(m_target, other));
        QVERIFY(::link(QFile::encodeName(other).constData(), QFile::encodeName(m_target).constData()) == 0);
        QVERIFY(!Autostart::ensureInstalled());
        QVERIFY(!Autostart::setEnabled(false));
        QVERIFY(QFile::remove(m_target));
        QVERIFY(QFile::link(other, m_target));
        QVERIFY(!Autostart::isInstalled());
        QVERIFY(!Autostart::ensureInstalled());
        QVERIFY(!Autostart::setEnabled(false));
        QCOMPARE(readFile(other), original);
        QVERIFY(QFile::remove(other));
        QVERIFY(!Autostart::ensureInstalled());
        QVERIFY(!Autostart::setEnabled(false));
        QVERIFY(QFileInfo(m_target).isSymLink());
    }

    void refusesLinkedConfigDirectory()
    {
        QVERIFY(::symlink(QFile::encodeName(m_home).constData(), QFile::encodeName(m_config).constData()) == 0);
        QVERIFY(!Autostart::ensureInstalled());
        QVERIFY(!QDir(m_home + QStringLiteral("/autostart")).exists());
    }

    void debVariantsKeepSeparateEntry()
    {
        QVERIFY(Autostart::ensureInstalled());
        const QByteArray original = readFile(m_target);
        for (const QString &variant : {QStringLiteral("system-qt")}) {
            QVERIFY(setVariant(variant));
            QCOMPARE(Autostart::filePath(), m_legacy);
            QVERIFY(!Autostart::isInstalled());
            QVERIFY(Autostart::ensureInstalled());
            QVERIFY(Autostart::isInstalled());
            const QByteArray legacy = readFile(m_legacy);
            QVERIFY(!legacy.contains("X-KylinMemo-Managed=user-bundle"));
            QVERIFY(!legacy.contains("/.local/opt/kylinmemo/current/"));
            QVERIFY(Autostart::setEnabled(false));
            QCOMPARE(readFile(m_target), original);
        }
    }
#else
private slots:
#endif
    void linuxOnly()
    {
#ifndef Q_OS_LINUX
        QSKIP("Linux desktop entries only; never touch the Windows Run key.");
#endif
    }
};

QTEST_GUILESS_MAIN(AutostartTest)
#include "tst_autostart.moc"
