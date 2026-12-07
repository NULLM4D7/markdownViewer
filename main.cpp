#include "mainwindow.h"

#include <QApplication>
#include <QFileInfo>
#include <QIcon>

int main(int argc, char *argv[])
{
    QApplication a(argc, argv);
    a.setWindowIcon(QIcon(":/app.ico"));   // 新增：设置应用图标

    MainWindow w;
    w.show();

    // 使用 Qt 解析后的参数，正确处理中文路径和带空格的路径
    const QStringList args = QCoreApplication::arguments();
    if (args.size() > 1) {
        // 直接把路径交给 loadFile，由它内部判断能否打开并给出提示
        w.loadFile(args.at(1));
    }

    return QApplication::exec();
}
