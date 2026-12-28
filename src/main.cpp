#include "QtCompat.h"
#include <QApplication>
#include <QCommandLineParser>
#include <QFileInfo>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>
#include <cstdio>
#include "Common.h"
#include "app/KylinMemoApp.h"
#include "app/Branding.h"
#include "app/LegacyImport.h"
#include "app/SingleInstanceGuard.h"
#include "app/TrayController.h"
#include "platform/InstanceChannel.h"
#include "platform/SystemShadow.h"
#ifdef Q_OS_LINUX
#include "platform/DesktopBranding.h"
#endif
#include "ui/AppStyle.h"

namespace {

bool offerLegacyImport(const QString &source, const QString &target)
{
    const QString title = QStringLiteral("导入麒麟清单数据");
    QString failure;
    for (;;) {
        QMessageBox choice(failure.isEmpty() ? QMessageBox::Question : QMessageBox::Warning, title,
            failure.isEmpty()
                ? QStringLiteral("发现旧版麒麟清单数据。完全退出麒麟清单后，可以将数据库和附件复制到麒麟备忘录。")
                : failure,
            QMessageBox::NoButton);
        choice.setTextFormat(Qt::PlainText);
        choice.setInformativeText(QStringLiteral("不会修改旧数据，也不会导入设置或自启项。\n"
            "选择不导入并开始使用后，已初始化的目录将不再自动提示导入。也可以退出，下次再决定。"));
        auto *importButton = choice.addButton(failure.isEmpty() ? QStringLiteral("导入") : QStringLiteral("重试"),
                                               QMessageBox::AcceptRole);
        auto *freshButton = choice.addButton(QStringLiteral("不导入，开始使用"), QMessageBox::DestructiveRole);
        auto *laterButton = choice.addButton(QStringLiteral("退出，下次决定"), QMessageBox::RejectRole);
        choice.setDefaultButton(laterButton);
        choice.setEscapeButton(laterButton);
        choice.exec();
        if (choice.clickedButton() == freshButton) return true;
        if (choice.clickedButton() != importButton) return false;

        QMessageBox progress(QMessageBox::Information, title,
            QStringLiteral("正在复制并校验旧数据。取消不会初始化麒麟备忘录的数据目录。"),
            QMessageBox::Cancel);
        progress.setWindowModality(Qt::ApplicationModal);
        progress.show();
        const auto result = kl::legacyimport::importData(source, target, &failure, [&progress] {
            QApplication::processEvents();
            return !progress.isVisible();
        });
        progress.hide();
        if (result == kl::legacyimport::Result::Imported) return true;
        if (result == kl::legacyimport::Result::Cancelled) return false;
    }
}

} // namespace

int main(int argc, char* argv[]) {
    QCoreApplication::setApplicationName(QStringLiteral("kylinmemo"));
    QCoreApplication::setApplicationVersion(QStringLiteral(KYLINMEMO_VERSION));
    QCoreApplication::setOrganizationName(QStringLiteral("kylinmemo"));
#ifdef Q_OS_LINUX
    // deb 安装/卸载钩子没有 DISPLAY，只需 QCoreApplication 来写系统菜单覆盖。
    const bool refreshSystemBranding = argc == 2
        && qstrcmp(argv[1], "--refresh-system-branding") == 0;
    const bool clearSystemBranding = argc == 2
        && qstrcmp(argv[1], "--clear-system-branding") == 0;
    if (refreshSystemBranding || clearSystemBranding) {
        QCoreApplication coreApp(argc, argv);
        QString error;
        const bool ok = refreshSystemBranding
            ? kl::DesktopBranding::refreshSystem(&error)
            : kl::DesktopBranding::clearSystem(&error);
        if (!ok)
            std::fprintf(stderr, "Desktop branding: %s\n", qPrintable(error));
        return ok ? 0 : 1;
    }
#endif
#if QT_VERSION >= QT_VERSION_CHECK(5, 6, 0)
    QApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
#endif
    QApplication::setAttribute(Qt::AA_UseHighDpiPixmaps);
    QApplication app(argc, argv);
    kl::Branding::load();
    QApplication::setApplicationDisplayName(kl::Branding::displayName());
    app.setQuitOnLastWindowClosed(false);
    // 所有窗口阴影由应用自绘：禁止系统给无边框浮层补直角投影。
    kl::disableNativeWindowShadows();
    QCommandLineParser parser;
    parser.setApplicationDescription(kl::Branding::displayName() + QStringLiteral("：本地任务、日程与桌面便签"));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addOption({QStringLiteral("background"), QStringLiteral("在后台启动（用于用户开启的登录自启）")});
    parser.addOption({QStringLiteral("data-dir"),
                      QStringLiteral("使用独立的数据目录（调试/便携运行）"),
                      QStringLiteral("directory")});
    parser.addOption(
        {QStringLiteral("smoke-test"), QStringLiteral("使用临时数据启动并在2秒后退出，供安装包自检")});
    parser.process(app);
    if (parser.isSet(QStringLiteral("data-dir")))
        qputenv("KYLINMEMO_DATA_DIR", QDir(parser.value(QStringLiteral("data-dir"))).absolutePath().toUtf8());
    else if (parser.isSet(QStringLiteral("smoke-test"))) {
        // 每次独立目录，避免重复自检被上一个实例的锁或数据库影响。
        const QString smokeDir = QDir::current().absoluteFilePath(QStringLiteral("smoke-data"));
        if (!QDir().mkpath(smokeDir)) {
            std::fprintf(stderr, "Cannot create smoke-test data directory.\n");
            return 1;
        }
        QTemporaryDir smokeData(smokeDir + QStringLiteral("/run-XXXXXX"));
        if (smokeData.isValid())
            qputenv("KYLINMEMO_DATA_DIR", smokeData.path().toUtf8());
        smokeData.setAutoRemove(false);
        if (smokeData.path().isEmpty() || !QDir(smokeData.path()).exists()) {
            std::fprintf(stderr, "Cannot create smoke-test data directory.\n");
            return 1;
        }
    }
    if (!kl::envString("KYLINMEMO_DATA_DIR").isEmpty()) {
        // 独立调试目录同时隔离界面偏好，测试不修改真实用户配置。
        QSettings::setPath(
            QSettings::IniFormat, QSettings::UserScope, kl::dataDirPath() + QStringLiteral("/settings"));
    }
    // --data-dir / --smoke-test 在 parser.process() 之后才确定 KYLINMEMO_DATA_DIR；
    // 在此重读一次品牌，保证 <dataDir>/branding 配置先于窗口图标与 KylinMemoApp 生效。
    // Branding::load() 幂等且会先恢复默认再套用当前配置。
    kl::Branding::load();
    QApplication::setApplicationDisplayName(kl::Branding::displayName());
    // --smoke-test / --data-dir / KYLINMEMO_DATA_DIR 都是隔离运行：
    // 不写真实开机自启，也不自动上报测试统计。
    const bool isolatedRun = parser.isSet(QStringLiteral("smoke-test"))
        || !kl::envString("KYLINMEMO_DATA_DIR").isEmpty();
    kl::AppStyle::apply(app);
    app.setWindowIcon(kl::TrayController::trayIcon());
    const bool background = parser.isSet(QStringLiteral("background"));
    const QString target = kl::dataDirPath();
    const QString source = isolatedRun ? QString() : kl::legacyimport::sourcePath();
    // Hold a sibling lock during consent, publication and normal lock acquisition.
    // The existing lock inside the data directory remains the normal runtime lock.
    kl::SingleInstanceGuard importGate(
        QFileInfo(target).absoluteDir().filePath(QStringLiteral(".kylinmemo-import.lock")));
    if (!isolatedRun) {
        const auto gate = importGate.acquire();
        if (gate == kl::SingleInstanceGuard::AlreadyRunning) return 0;
        if (gate != kl::SingleInstanceGuard::Acquired) {
            if (!background) {
                QMessageBox::warning(nullptr, QStringLiteral("无法锁定数据目录"),
                                     QStringLiteral("请检查数据目录的权限后重试。"));
            }
            return 1;
        }
        const auto action = kl::legacyimport::startupAction(source, target, false, background);
        if (action == kl::legacyimport::StartupAction::Defer) return 0;
        if (action == kl::legacyimport::StartupAction::Ask && !offerLegacyImport(source, target)) return 0;
    }
    kl::SingleInstanceGuard guard(kl::lockFilePath());
    const auto acquired = guard.acquire();
    importGate.release();
    if (acquired == kl::SingleInstanceGuard::AlreadyRunning) {
        QString error;
        if (!kl::InstanceChannel::notifyRunningInstance(&error))
            std::fprintf(stderr, "Cannot activate existing instance: %s\n", qPrintable(error));
        return 0;
    }
    if (acquired != kl::SingleInstanceGuard::Acquired) {
        std::fprintf(stderr, "Cannot create or lock data directory.\n");
        return 1;
    }
    kl::KylinMemoApp application;
    QString error;
    const bool hidden = parser.isSet(QStringLiteral("background")) || parser.isSet(QStringLiteral("smoke-test"));
    if (!application.init(&error, hidden, isolatedRun)) {
        if (parser.isSet(QStringLiteral("smoke-test")))
            std::fprintf(stderr, "Startup failed: %s\n", qPrintable(error));
        else
            QMessageBox::critical(nullptr,
                                  QStringLiteral("无法启动%1").arg(kl::Branding::displayName()),
                                  error + QStringLiteral("\n请检查数据目录权限后重试。原有数据不会被覆盖。"));
        return 1;
    }
    if (parser.isSet(QStringLiteral("smoke-test"))) {
        QTimer::singleShot(2000, &app, [&app]() {
            std::fprintf(stdout, "KylinMemo smoke-test: initialization and SQLite succeeded.\n");
            std::fflush(stdout);
            app.exit(0);
        });
    }
    const int result = app.exec();
    application.shutdown();
    guard.release();
    return result;
}
