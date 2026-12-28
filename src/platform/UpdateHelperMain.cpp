#include <QCoreApplication>
#include <QCommandLineParser>
#include <cstdio>

#include "StandaloneUpdater.h"

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("kylinlist-updater"));
    QCoreApplication::setApplicationVersion(QStringLiteral(KYLINLIST_VERSION));
    QCoreApplication::setOrganizationName(QStringLiteral("kylinlist"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("麒麟备忘录独立安装助手"));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addOption({QStringLiteral("job"), QStringLiteral("安装任务 JSON 文件路径"),
                      QStringLiteral("path")});
    parser.process(app);
    if (!parser.isSet(QStringLiteral("job"))) {
        std::fprintf(stderr, "Missing --job <path>.\n");
        return 2;
    }
    return kl::updates::runStandaloneUpdaterJob(parser.value(QStringLiteral("job")));
}
