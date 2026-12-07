#include "mainwindow.h"
#include "./ui_mainwindow.h"
#include <QFileInfo>
#include <QFileDialog>
#include <QInputDialog>
#include <QMessageBox>
#include <QHBoxLayout>
#include <QStyle>
#include <QStatusBar>
#include <QRegularExpression>

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , ui(new Ui::MainWindow)
    , btnSource(nullptr)
    , btnSplit(nullptr)
    , btnPreview(nullptr)
{
    ui->setupUi(this);
    setupUI();
    setupMenus();
    setupShortcuts();
    setupCornerButtons(); // 在初始化最后调用

    // 新增：在状态栏左侧添加文件名标签
    fileLabel = new QLabel(this);
    fileLabel->setContentsMargins(8, 0, 0, 0); // 左边留点边距
    statusBar()->addWidget(fileLabel);

    connect(editor, &QPlainTextEdit::textChanged, this, &MainWindow::onTextChanged);

    // 初始化标题
    updateWindowTitle();
}

MainWindow::~MainWindow()
{
    delete ui;
}

void MainWindow::setupUI()
{
    // 左侧：源码编辑区
    editor = new QPlainTextEdit(this);
    editor->setLineWrapMode(QPlainTextEdit::WidgetWidth);

    // 右侧：渲染预览区（只读）
    preview = new NetworkTextBrowser(this);
    preview->setOpenExternalLinks(true);

    // 分屏容器，直接作为中央控件
    splitter = new QSplitter(Qt::Horizontal, this);
    splitter->addWidget(editor);
    splitter->addWidget(preview);
    splitter->setChildrenCollapsible(false);   // 防止用户把某一侧拖成 0

    setCentralWidget(splitter);                // ★ 直接设置中央控件
    setViewMode(1);                            // 默认分屏
}

void MainWindow::toggleViewMode()
{
    currentViewMode = (currentViewMode + 1) % 3;
    setViewMode(currentViewMode);
}

// 修改：切换视图后，同步按钮状态
void MainWindow::setViewMode(int mode)
{
    currentViewMode = mode;
    switch (mode) {
    case 0: // 仅源码
        editor->show();
        preview->hide();
        editor->setFocus();
        break;

    case 1: // 分屏
        editor->show();
        preview->show();
        // 按 1:1 分配宽度；用大数值避免窗口尚未布局时比例失效
        splitter->setSizes({1000000, 1000000});
        updatePreview();
        editor->setFocus();
        break;

    case 2: // 仅预览
        editor->hide();
        preview->show();
        updatePreview();
        break;
    }
    updateViewButtons();
}

QString MainWindow::preprocessMarkdown(const QString &markdown)
{
    QString result = markdown;

    // 1. 移除 GFM 特有的 markdown="1" 属性
    result.replace(QRegularExpression("markdown=\"1\""), "");

    // 2. 简化不支持的复杂 div (如居中 div)，直接去掉 div 标签，保留内容
    // 注意：Qt 的 QTextDocument 支持简单 HTML，但块级 div 经常导致内部 markdown 不解析
    result.replace(QRegularExpression("<div[^>]*>"), "");
    result.replace(QRegularExpression("</div>"), "");

    // 3. 将纯文本的长链接转换为 Markdown 链接格式
    // 匹配不在括号内的 http/https 链接
    QRegularExpression urlRegex(R"((?<![\[\(])(https?://[^\s\)]+))");
    QRegularExpressionMatchIterator it = urlRegex.globalMatch(result);

    // 由于替换会改变字符串位置，我们需要倒序替换，或者使用 QRegularExpression 的 replace
    // 这里使用一个简单的替换逻辑：如果不是以 ]( 开头，就把它包起来
    result.replace(QRegularExpression(R"((^|[^\("])(https?://[^\s\)]+))"), R"(\1[\2](\2))");

    // 4. 处理 GitHub 徽章这种嵌套图片：[![alt](img_url)](link_url)
    // Qt 有时处理不了，我们可以把它降级为普通图片或纯文本链接，避免显示乱码
    // 这是一个简化的正则，能匹配大部分徽章
    QRegularExpression badgeRegex(R"(\[!\[([^\]]*)\]\(([^\)]+)\)\]\(([^\)]+)\))");
    result.replace(badgeRegex, R"(![\1](\2))"); // 降级为单层图片

    // 5. 处理表格中嵌套的复杂 HTML（比如赞助商表格里的 div 和 a 标签）
    // 因为 Qt 的表格不支持单元格内的复杂渲染，我们可以把单元格里的 HTML 标签去掉，只保留文字
    // 这里的逻辑比较复杂，简单粗暴的方法是：如果行是以 | 开头，则替换掉内部的 HTML
    QStringList lines = result.split('\n');
    for (int i = 0; i < lines.size(); ++i) {
        if (lines[i].trimmed().startsWith('|')) {
            // 将 | <div...> <a...>文字</a> | 转为 | 文字 |
            lines[i].remove(QRegularExpression("<[^>]+>"));
        }
    }
    result = lines.join('\n');

    return result;
}

void MainWindow::updatePreview()
{
    if (currentViewMode == 0) return;

    QString rawMarkdown = editor->toPlainText();

    // 预处理 Markdown
    QString safeMarkdown = preprocessMarkdown(rawMarkdown);

    if (!currentFilePath.isEmpty()) {
        QFileInfo fi(currentFilePath);
        preview->document()->setBaseUrl(QUrl::fromLocalFile(fi.absolutePath() + "/"));
    }

    // 使用预处理后的内容渲染
    preview->setMarkdown(safeMarkdown);
}

void MainWindow::setupMenus()
{
    QMenu *fileMenu = menuBar()->addMenu(tr("文件(&F)"));
    fileMenu->addAction(tr("新建(&N)"), QKeySequence::New, this, &MainWindow::newFile);
    fileMenu->addAction(tr("打开(&O)..."), QKeySequence::Open, this, &MainWindow::openFile);
    fileMenu->addAction(tr("保存(&S)"), QKeySequence::Save, this, &MainWindow::saveFile);
    fileMenu->addAction(tr("另存为(&A)..."), QKeySequence::SaveAs, this, &MainWindow::saveFileAs);
    fileMenu->addSeparator();
    fileMenu->addAction(tr("退出(&X)"), QKeySequence::Quit, this, &QWidget::close);

    QMenu *editMenu = menuBar()->addMenu(tr("编辑(&E)"));
    editMenu->addAction(tr("撤销(&U)"), QKeySequence::Undo, editor, &QPlainTextEdit::undo);
    editMenu->addAction(tr("重做(&R)"), QKeySequence::Redo, editor, &QPlainTextEdit::redo);
    editMenu->addSeparator();
    editMenu->addAction(tr("查找(&F)..."), QKeySequence::Find, this, &MainWindow::findText);
    editMenu->addSeparator();
    editMenu->addAction(tr("切换视图模式(&V)"), QKeySequence("Ctrl+Shift+V"), this, &MainWindow::toggleViewMode);
}

void MainWindow::setupShortcuts()
{
    // QPlainTextEdit 自带 Ctrl+Z / Ctrl+Y，无需手动绑定
    // Ctrl+S / Ctrl+F 已通过 QAction 快捷键处理，此处无需重复
}

void MainWindow::onTextChanged()
{
    isModified = true;
    updateWindowTitle(); // 文本改变时触发星号显示
    updatePreview(); // 实时渲染
}

void MainWindow::newFile()
{
    if (!maybeSaveOnClose()) return;
    editor->clear(); // 会触发 onTextChanged，但这无所谓，下面会重置状态
    currentFilePath.clear();
    isModified = false;
    updateWindowTitle(); // 替换原本的 setWindowTitle
    updatePreview();
}

void MainWindow::openFile()
{
    if (!maybeSaveOnClose()) return;
    QString path = QFileDialog::getOpenFileName(this, tr("打开 Markdown 文件"), QString(),
                                                tr("Markdown 文件 (*.md *.markdown);;所有文件 (*)"));
    if (path.isEmpty()) return;
    loadFile(path);
}

bool MainWindow::saveFile()
{
    if (currentFilePath.isEmpty()) return saveFileAs();
    saveToFile(currentFilePath);
    return true;
}

bool MainWindow::saveFileAs()
{
    QString path = QFileDialog::getSaveFileName(this, tr("另存为"), QString(),
                                                tr("Markdown 文件 (*.md)"));
    if (path.isEmpty()) return false;
    saveToFile(path);
    return true;
}

void MainWindow::loadFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QMessageBox::warning(
            this, tr("打开失败"),
            tr("无法打开文件：\n%1\n\n错误：%2")
                .arg(path, file.errorString()));
        return;
    }

    editor->setPlainText(QString::fromUtf8(file.readAll()));
    currentFilePath = path;
    isModified = false;
    updateWindowTitle();
    updatePreview();
}

void MainWindow::saveToFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) return;
    file.write(editor->toPlainText().toUtf8());
    currentFilePath = path;
    isModified = false;
    setWindowTitle(tr("Markdown Viewer - %1").arg(QFileInfo(path).fileName()));
    updateWindowTitle(); // 替换原本的 setWindowTitle
}

void MainWindow::findText()
{
    bool ok;
    QString text = QInputDialog::getText(this, tr("查找"), tr("查找内容:"), QLineEdit::Normal,
                                         QString(), &ok);
    if (!ok || text.isEmpty()) return;

    // 从当前光标之后开始查找
    bool found = editor->find(text);
    if (!found) {
        // 回到开头再找一次
        QTextCursor cursor = editor->textCursor();
        cursor.movePosition(QTextCursor::Start);
        editor->setTextCursor(cursor);
        found = editor->find(text);
    }
    if (!found)
        QMessageBox::information(this, tr("查找"), tr("未找到 \"%1\"").arg(text));
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if (maybeSaveOnClose())
        event->accept();
    else
        event->ignore();
}

bool MainWindow::maybeSaveOnClose()
{
    if (!isModified) return true;

    auto ret = QMessageBox::warning(
        this, tr("未保存的修改"),
        tr("文档已被修改，是否保存？"),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);

    switch (ret) {
    case QMessageBox::Save:
        return saveFile(); // 保存成功返回 true，失败或取消返回 false
    case QMessageBox::Discard:
        return true;
    case QMessageBox::Cancel:
    default:
        return false;
    }
}

// 新增：创建右上角按钮组
void MainWindow::setupCornerButtons()
{
    QWidget *cornerWidget = new QWidget(this);
    QHBoxLayout *layout = new QHBoxLayout(cornerWidget);
    layout->setContentsMargins(0, 0, 10, 0); // 右侧留点边距
    layout->setSpacing(4);

    auto createButton = [this](const QString &text, const QString &tooltip, QStyle::StandardPixmap icon) {
        QToolButton *btn = new QToolButton(this);
        btn->setText(text);
        btn->setToolTip(tooltip);
        btn->setCheckable(true);
        btn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon); // 文本+图标，如不需要图标可用 Qt::ToolButtonTextOnly
        btn->setIcon(style()->standardIcon(icon));
        return btn;
    };

    // 创建三个按钮
    btnSource  = createButton(tr("源码"), tr("仅查看并编辑源码"), QStyle::SP_FileDialogDetailedView);
    btnSplit   = createButton(tr("分屏"), tr("一半源码一半渲染"), QStyle::SP_TitleBarNormalButton);
    btnPreview = createButton(tr("预览"), tr("全渲染模式"), QStyle::SP_FileDialogContentsView);

    layout->addWidget(btnSource);
    layout->addWidget(btnSplit);
    layout->addWidget(btnPreview);

    // 将按钮容器放置到菜单栏右上角
    menuBar()->setCornerWidget(cornerWidget, Qt::TopRightCorner);

    // 绑定点击事件
    connect(btnSource,  &QToolButton::clicked, this, [this]() { setViewMode(0); });
    connect(btnSplit,   &QToolButton::clicked, this, [this]() { setViewMode(1); });
    connect(btnPreview, &QToolButton::clicked, this, [this]() { setViewMode(2); });

    updateViewButtons();
}

// 新增：更新按钮选中状态（视觉上高亮当前模式）
void MainWindow::updateViewButtons()
{
    if (!btnSource || !btnSplit || !btnPreview) return;

    btnSource->setChecked(currentViewMode == 0);
    btnSplit->setChecked(currentViewMode == 1);
    btnPreview->setChecked(currentViewMode == 2);
}

// 新增：统一更新标题和状态栏
void MainWindow::updateWindowTitle()
{
    QString fileName = currentFilePath.isEmpty() ? tr("未命名") : QFileInfo(currentFilePath).fileName();

    // 1. 更新窗口标题：Qt 会自动将 [*] 替换为 *（前提是调用了 setWindowModified）
    setWindowTitle(tr("%1[*] - Markdown Viewer").arg(fileName));
    setWindowModified(isModified);

    // 2. 更新状态栏 Label
    if (fileLabel) {
        fileLabel->setText(tr("当前文件: %1%2").arg(fileName, isModified ? " *" : ""));
    }
}