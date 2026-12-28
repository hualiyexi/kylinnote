#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QFileInfo>
#include <QLabel>
#include <QMessageBox>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

namespace {
const QString title = QStringLiteral("麒麟备忘录 · 用户安装");

// Don't abandon a transaction if Escape is pressed while copying or checking.
class BusyDialog final : public QDialog {
public:
    explicit BusyDialog(bool remove)
    {
        setWindowTitle(title);
        setWindowFlags(Qt::Dialog | Qt::CustomizeWindowHint | Qt::WindowTitleHint);
        auto *layout = new QVBoxLayout(this);
        layout->addWidget(new QLabel(remove ? QStringLiteral("正在移除程序，保留本地数据…")
                                           : QStringLiteral("正在校验文件并测试启动，请稍候…")));
        auto *progress = new QProgressBar;
        progress->setRange(0, 0);
        layout->addWidget(progress);
    }
    void reject() override {}
};

QString transactionScriptPath()
{
    return QCoreApplication::applicationDirPath() + QStringLiteral("/bin/kylinmemo-setup.sh");
}

bool runTransaction(bool remove)
{
    BusyDialog busy(remove);
    QProcess worker;
    worker.setProcessChannelMode(QProcess::MergedChannels);
    const QString script = transactionScriptPath();
    const QString action = remove ? QStringLiteral("uninstall") : QStringLiteral("install");
    QObject::connect(&worker,
                     static_cast<void (QProcess::*)(int, QProcess::ExitStatus)>(&QProcess::finished),
                     &busy, [&busy](int code, QProcess::ExitStatus status) {
        busy.done(status == QProcess::NormalExit && code == 0 ? QDialog::Accepted : QDialog::Rejected);
    });
#if QT_VERSION >= QT_VERSION_CHECK(5, 6, 0)
    QObject::connect(&worker, &QProcess::errorOccurred, &busy, [&busy](QProcess::ProcessError error) {
#else
    QObject::connect(&worker,
                     static_cast<void (QProcess::*)(QProcess::ProcessError)>(&QProcess::error),
                     &busy, [&busy](QProcess::ProcessError error) {
#endif
        if (error == QProcess::FailedToStart)
            busy.done(QDialog::Rejected);
    });
    QTimer::singleShot(0, &busy, [&worker, script, action] {
        // Arguments are passed directly, never interpolated into a command line.
        worker.start(QStringLiteral("/bin/bash"), {QStringLiteral("-p"), script, action});
    });
    if (busy.exec() == QDialog::Accepted)
        return true;
    QString detail = QString::fromUtf8(worker.readAll()).trimmed();
    if (detail.isEmpty())
        detail = worker.errorString();
    QMessageBox error(QMessageBox::Critical, title,
                      remove ? QStringLiteral("卸载未完成") : QStringLiteral("安装未完成"), QMessageBox::Ok);
    error.setTextFormat(Qt::PlainText);
    error.setInformativeText(detail.right(1200));
    error.exec();
    return false;
}
} // namespace

int main(int argc, char **argv)
{
    // The installer links the target desktop's system Qt. Don't import an
    // incompatible platform plugin from another desktop application.
    qunsetenv("QT_PLUGIN_PATH");
    qunsetenv("QT_QPA_PLATFORM_PLUGIN_PATH");
    qputenv("QT_QPA_PLATFORM", "xcb");
#if QT_VERSION >= QT_VERSION_CHECK(5, 6, 0)
    QApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
#endif
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    const bool check = argc == 2 && qstrcmp(argv[1], "--check-ui") == 0;
    const bool uninstall = argc == 2 && qstrcmp(argv[1], "--uninstall") == 0;
    if (argc != 1 && !uninstall && !check)
        return 2;
    const QString root = QDir::homePath() + QStringLiteral("/.local/opt/kylinmemo");
    const QString entry = root + QStringLiteral("/current/bin/kylinmemo");
    const bool installed = QFileInfo(root + QStringLiteral("/current")).isSymLink();
    if (!uninstall) {
        QMessageBox confirm(QMessageBox::Question, title,
                            QStringLiteral("麒麟备忘录 %1（%2）").arg(QStringLiteral(SETUP_VERSION),
                                                                    QStringLiteral(SETUP_ARCH)));
        confirm.setTextFormat(Qt::PlainText);
        QString info = QStringLiteral("只为当前用户安装到：\n%1\n\n请先从托盘退出麒麟备忘录。需要已配置的系统浏览器。")
                           .arg(root);
        if (QFileInfo::exists(QStringLiteral("/usr/bin/kylinmemo")))
            info += QStringLiteral("\n已检测到系统版。本次安装不会替换它；两者使用同一份本地数据。");
        if (installed)
            info += QStringLiteral("\n更新前请先备份任务和附件。旧版本将在新版本测试启动成功后才切换。");
        confirm.setInformativeText(info);
        auto *install = confirm.addButton(installed ? QStringLiteral("更新或重装") : QStringLiteral("安装"),
                                          QMessageBox::AcceptRole);
        if (installed)
            confirm.addButton(QStringLiteral("卸载…"), QMessageBox::DestructiveRole);
        auto *cancel = confirm.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
        confirm.setDefaultButton(install);
        if (check) { // CI exercises the same dialog, platform plugin and script path, never the transaction.
            const QFileInfo script(transactionScriptPath());
            if (!script.isFile() || !script.isReadable())
                return 1;
            QTimer::singleShot(0, cancel, &QPushButton::click);
        }
        confirm.exec();
        if (check)
            return confirm.clickedButton() == cancel && app.platformName() == QStringLiteral("xcb") ? 0 : 1;
        if (confirm.clickedButton() == install) {
            if (!runTransaction(false))
                return 1;
            QMessageBox done(QMessageBox::Information, title, QStringLiteral("安装完成。也可以从应用菜单启动麒麟备忘录。"));
            auto *launch = done.addButton(QStringLiteral("立即启动"), QMessageBox::AcceptRole);
            done.addButton(QStringLiteral("完成"), QMessageBox::RejectRole);
            done.exec();
            if (done.clickedButton() == launch && !QProcess::startDetached(entry, {}, QDir::homePath())) {
                QMessageBox::warning(nullptr, title, QStringLiteral("未能启动程序，请从应用菜单重试。"));
                return 1;
            }
            return 0;
        }
        if (confirm.buttonRole(confirm.clickedButton()) != QMessageBox::DestructiveRole)
            return 0;
    }
    QMessageBox remove(QMessageBox::Question, title,
                       QStringLiteral("卸载当前用户的麒麟备忘录？\n任务、设置、附件和备份都会保留。"));
    auto *accept = remove.addButton(QStringLiteral("卸载"), QMessageBox::DestructiveRole);
    remove.setDefaultButton(remove.addButton(QStringLiteral("取消"), QMessageBox::RejectRole));
    remove.exec();
    if (remove.clickedButton() != accept)
        return 0;
    if (!runTransaction(true))
        return 1;
    QMessageBox::information(nullptr, title, QStringLiteral("程序已卸载，本地数据已保留。"));
    return 0;
}
