#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include <QMainWindow>
#include <QPlainTextEdit>
#include <QSplitter>
#include <QStackedWidget>
#include <QToolButton>
#include <QLabel>      // 新增
#include <QTextCursor>
#include <QVector>
#include <QHash>
#include <QSet>
#include "networktextbrowser.h" // 引入新头文件

QT_BEGIN_NAMESPACE
namespace Ui { class MainWindow; }
class QDockWidget;
class QLineEdit;
class QPushButton;
class QTextDocument;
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
    void findText();                 // Ctrl+F：弹出并聚焦底部查找栏
    void findNext();                 // 查找下一个（回车/按钮）
    void findPrevious();             // 查找上一个
    void closeFindBar();             // 关闭查找栏并清除高亮
    void onFindTextChanged();        // 输入变化时即时查找

private:
    void setupUI();
    void setupMenus();
    void setupShortcuts();
    void setupCornerButtons();      // 新增：初始化右上角按钮
    void setupFindBar();             // 新增：底部停靠查找栏
    void updateViewButtons();       // 新增：更新按钮选中状态
    void updateWindowTitle();       // 新增：统一更新标题和状态栏
    bool maybeSaveOnClose();
    void setViewMode(int mode);
    void saveToFile(const QString &path);
    void performFind(bool forward, bool fromStart = false);  // 核心查找逻辑
    void clearFindHighlights();      // 清除两个视图的高亮
    void collectMatches(QTextDocument *doc, const QString &term,
                        QVector<QTextCursor> &out) const;    // 收集某文档的所有匹配
    void applyImageAlignments();     // 按 <div align=...> 记录的信息对齐图片块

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

    // 底部停靠查找栏
    QDockWidget *findDock = nullptr;
    QLineEdit *findEdit = nullptr;
    QPushButton *findPrevBtn = nullptr;
    QPushButton *findNextBtn = nullptr;
    QLabel *findStatus = nullptr;
    QVector<QTextCursor> editorMatches;
    QVector<QTextCursor> previewMatches;
    int editorMatchIndex = -1;
    int previewMatchIndex = -1;

    // <div align="center"> 等包裹的独立图片，记录其对齐方式（渲染后再设块对齐）
    QHash<QString, Qt::Alignment> imageAlignments;

    // 高度只是"先按 16:9 撑住布局"的图片（src 列表），真实图片到达后需按真实比例重算
    QSet<QString> provisionalImages;

    QString preprocessMarkdown(const QString &markdown, int imageRefWidth = 800);
};

#endif // MAINWINDOW_H