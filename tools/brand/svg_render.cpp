// 品牌母版 SVG 光栅化辅助工具（仅生成资源时使用，不参与产品构建）。
// 使用 Qt 5.12 QSvgRenderer 直接渲染，保证提交进仓库的 PNG/ICO 与 Qt 实际显示一致。
// 用法：svg_render <master.svg> <out_dir> <size1> <size2> ...
#include <QCoreApplication>
#include <QDir>
#include <QImage>
#include <QPainter>
#include <QSvgRenderer>
#include <QStringList>
#include <cstdio>

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    const QStringList args = app.arguments();
    if (args.size() < 4) {
        std::fprintf(stderr, "usage: svg_render <svg> <out_dir> <size1> <size2> ...\n");
        return 2;
    }
    QSvgRenderer renderer(args.at(1));
    if (!renderer.isValid()) {
        std::fprintf(stderr, "invalid SVG master: %s\n", qPrintable(args.at(1)));
        return 1;
    }
    const QString outDir = args.at(2);
    if (!QDir().mkpath(outDir)) {
        std::fprintf(stderr, "cannot create output dir: %s\n", qPrintable(outDir));
        return 1;
    }
    for (int i = 3; i < args.size(); ++i) {
        const int size = args.at(i).toInt();
        if (size <= 0 || size > 1024) {
            std::fprintf(stderr, "invalid size: %s\n", qPrintable(args.at(i)));
            return 2;
        }
        QImage image(size, size, QImage::Format_ARGB32);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        renderer.render(&painter, QRectF(0, 0, size, size));
        painter.end();
        const QString outPath = QDir(outDir).filePath(QStringLiteral("icon-%1.png").arg(size));
        if (!image.save(outPath, "PNG")) {
            std::fprintf(stderr, "failed to save PNG: %s\n", qPrintable(outPath));
            return 1;
        }
    }
    return 0;
}
