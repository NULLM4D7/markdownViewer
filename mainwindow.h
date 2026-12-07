#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include <QMainWindow>
#include <QPlainTextEdit>
#include <QSplitter>
#include <QStackedWidget>
#include <QToolButton>
#include <QLabel>      // 新增
#include "networktextbrowser.h" // 引入新头文件

QT_BEGIN_NAMESPACE
namespace Ui { class MainWindow; }
QT_END_NAMESPACE

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    void loadFile(const QString &path);

protected:
    void closeEvent(QCloseEvent *event) override;

private slots:
    void onTextChanged();
    void updatePreview();
    void toggleViewMode();
    void newFile();
    void openFile();
    bool saveFile();
    bool saveFileAs();
    void findText();

private:
    void setupUI();
    void setupMenus();
    void setupShortcuts();
    void setupCornerButtons();      // 新增：初始化右上角按钮
    void updateViewButtons();       // 新增：更新按钮选中状态
    void updateWindowTitle();       // 新增：统一更新标题和状态栏
    bool maybeSaveOnClose();
    void setViewMode(int mode);
    void saveToFile(const QString &path);

    Ui::MainWindow *ui;
    QPlainTextEdit *editor;
    NetworkTextBrowser *preview;
    QSplitter *splitter;
    QLabel *fileLabel;              // 新增：状态栏中的文件名标签
    // QStackedWidget *stack;

    // 新增：右上角视图切换按钮
    QToolButton *btnSource;
    QToolButton *btnSplit;
    QToolButton *btnPreview;

    QString currentFilePath;
    bool isModified = false;
    int currentViewMode = 1;

    QString preprocessMarkdown(const QString &markdown);
};

#endif // MAINWINDOW_H