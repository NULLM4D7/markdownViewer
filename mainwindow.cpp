#include "mainwindow.h"
#include "./ui_mainwindow.h"
#include <QFileInfo>
#include <QFileDialog>
#include <QInputDialog>
#include <QMessageBox>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QStyle>
#include <QStatusBar>
#include <QRegularExpression>
#include <QVector>
#include <QtGlobal>
#include <QDockWidget>
#include <QLineEdit>
#include <QPushButton>
#include <QTextEdit>
#include <QTextDocument>
#include <QKeyEvent>
#include <QShortcut>
#include <QKeySequence>
#include <QGuiApplication>
#include <QPalette>

namespace {

// 将单元格内的常见 HTML 片段转成 "GFM 兼容的内联 HTML + Markdown"。
// 关键结论（Qt 6.12 实测）：
//   - GFM 单元格内可直接内联 <img src width alt/>，尺寸可被正确渲染；
//     若转成 ![alt](src) 则会丢失 width，导致 GIF 按原始巨大尺寸撑满表格。
//   - GFM 单元格内出现 <br> 会吞掉其后的文字，必须改成空格。
//   - <em>/<strong> 转成 Markdown 的 *...* / **...** 更稳妥。
QString cellHtmlToMarkdown(QString cell)
{
    // 先把 <img> 标签原样抠出，用占位符保护，避免被后续"去掉残留标签"误删。
    // 该 Qt 构建没有 replace(regex, functor) 重载，改用 globalMatch + 倒序替换。
    QRegularExpression imgRe(R"(<img\b[^>]*/?>)",
                             QRegularExpression::CaseInsensitiveOption);
    QVector<QPair<int, int>> imgPos;   // (start, length)
    QStringList imgTags;
    QRegularExpressionMatchIterator imgIt = imgRe.globalMatch(cell);
    while (imgIt.hasNext()) {
        const QRegularExpressionMatch m = imgIt.next();
        QString tag = m.captured();
        // 统一补成自闭合形式，确保 Qt markdown 解析器识别为 void 元素
        if (!tag.endsWith(QLatin1String("/>"))) {
            if (tag.endsWith(QLatin1Char('>')))
                tag.insert(tag.size() - 1, QLatin1Char('/'));
        }
        imgPos << qMakePair(m.capturedStart(), m.capturedLength());
        imgTags << tag;
    }
    for (int i = 0; i < imgTags.size(); ++i)
        cell.replace(imgPos.at(i).first, imgPos.at(i).second,
                     QStringLiteral("\x02%1\x02").arg(i));

    // <br> -> 空格（不能用 <br>，否则其后文字被吞）
    cell.replace(QRegularExpression(R"(<br\s*/?>)",
                                    QRegularExpression::CaseInsensitiveOption),
                 QStringLiteral(" "));

    // <em>/<i> -> *text*
    cell.replace(QRegularExpression(R"(<(em|i)\b[^>]*>(.*?)</\1>)",
                                    QRegularExpression::CaseInsensitiveOption |
                                    QRegularExpression::DotMatchesEverythingOption),
                 R"(*\2*)");

    // <strong>/<b> -> **text**
    cell.replace(QRegularExpression(R"(<(strong|b)\b[^>]*>(.*?)</\1>)",
                                    QRegularExpression::CaseInsensitiveOption |
                                    QRegularExpression::DotMatchesEverythingOption),
                 R"(**\2**)");

    // <a href="u">t</a> -> [t](u)
    cell.replace(QRegularExpression(R"(<a\b[^>]*href\s*=\s*["']?([^"'\s>]+)["']?[^>]*>(.*?)</a>)",
                                    QRegularExpression::CaseInsensitiveOption |
                                    QRegularExpression::DotMatchesEverythingOption),
                 R"([\2](\1))");

    // 其余残留标签一律去掉（<img> 已被占位符保护）
    cell.remove(QRegularExpression(R"(<[^>]+>)"));

    // 还原 <img> 占位符
    for (int i = 0; i < imgTags.size(); ++i)
        cell.replace(QStringLiteral("\x02%1\x02").arg(i), imgTags.at(i));

    // 转义管道符，避免破坏 GFM 表格结构
    cell.replace(QLatin1Char('|'), QLatin1String("\\|"));

    return cell.trimmed();
}

// 把原生 HTML <table> 转成 GFM 管道表格。
// Qt 的 QTextDocument::setMarkdown 基于 CommonMark，不渲染原始 HTML 块，
// 遇到 <table> 会整块丢弃；转成 GFM 表格后可被正确渲染。
QString convertHtmlTables(QString text)
{
    const QRegularExpression tableRe(R"(<table\b[^>]*>(.*?)</table>)",
                                     QRegularExpression::CaseInsensitiveOption |
                                     QRegularExpression::DotMatchesEverythingOption);

    // 先收集所有表格的位置与替换文本，再倒序替换（避免位置偏移）
    QVector<QPair<int, int>> tablePos;   // (start, length)
    QStringList tableText;

    QRegularExpressionMatchIterator tableIt = tableRe.globalMatch(text);
    while (tableIt.hasNext()) {
        const QRegularExpressionMatch m = tableIt.next();
        const QString body = m.captured(1);

        const QRegularExpression trRe(R"(<tr\b[^>]*>(.*?)</tr>)",
                                      QRegularExpression::CaseInsensitiveOption |
                                      QRegularExpression::DotMatchesEverythingOption);
        const QRegularExpression tdRe(R"(<t[dh]\b[^>]*>(.*?)</t[dh]>)",
                                      QRegularExpression::CaseInsensitiveOption |
                                      QRegularExpression::DotMatchesEverythingOption);

        QVector<QStringList> table;
        QRegularExpressionMatchIterator trIt = trRe.globalMatch(body);
        while (trIt.hasNext()) {
            const QString tr = trIt.next().captured(1);
            QStringList cells;
            QRegularExpressionMatchIterator tdIt = tdRe.globalMatch(tr);
            while (tdIt.hasNext())
                cells << cellHtmlToMarkdown(tdIt.next().captured(1));
            if (!cells.isEmpty())
                table << cells;
        }

        if (table.isEmpty()) {   // 无法解析时原样保留，不丢内容
            tablePos << qMakePair(m.capturedStart(), m.capturedLength());
            tableText << m.captured();
            continue;
        }

        int cols = 0;
        for (const QStringList &row : table)
            cols = qMax(cols, row.size());
        if (cols == 0) {
            tablePos << qMakePair(m.capturedStart(), m.capturedLength());
            tableText << m.captured();
            continue;
        }

        auto makeRow = [cols](const QStringList &cells) {
            QStringList padded = cells;
            while (padded.size() < cols)
                padded << QString();
            return QStringLiteral("| %1 |").arg(padded.join(QLatin1String(" | ")));
        };

        QStringList gfm;
        gfm << makeRow(table.first());              // 首行作表头
        QStringList seps(cols, QStringLiteral("---"));
        gfm << QStringLiteral("| %1 |").arg(seps.join(QLatin1String(" | "))); // 分隔行
        for (int i = 1; i < table.size(); ++i)
            gfm << makeRow(table.at(i));

        // 前后补空行，确保 GFM 表格作为独立块被解析
        tablePos << qMakePair(m.capturedStart(), m.capturedLength());
        tableText << (QStringLiteral("\n") + gfm.join(QLatin1Char('\n')) + QStringLiteral("\n"));
    }

    for (int i = tablePos.size() - 1; i >= 0; --i)
        text.replace(tablePos.at(i).first, tablePos.at(i).second, tableText.at(i));

    return text;
}

} // namespace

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
    setupFindBar();       // 底部停靠查找栏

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

    // 视图切换后，若查找栏打开且有查找词，按新视图重新定位/高亮
    if (findDock && findDock->isVisible() && findEdit && !findEdit->text().isEmpty()) {
        editorMatchIndex = -1;
        previewMatchIndex = -1;
        performFind(true, true);
    }
}

QString MainWindow::preprocessMarkdown(const QString &markdown)
{
    QString result = markdown;

    // 1. 移除 GFM 特有的 markdown="1" 属性
    result.replace(QRegularExpression("markdown=\"1\""), "");

    // 1.5 规范化 void 元素为自闭合形式（关键兼容点）。
    //     Qt 6.12 的 setMarkdown 遇到"非自闭合"的 <br> / <img ...>（结尾没有 />）
    //     会把标签之后的内容当作 HTML 属性区吞掉，导致标题/表格及其后整篇文档解析崩溃。
    //     实测自闭合的 <br />、<img ... /> 均可正常渲染且不影响后续内容。
    //     统一替换：不管原来是否带 /，都规范成自闭合形式。
    result.replace(QRegularExpression(R"(<br\b[^>]*>)",
                                      QRegularExpression::CaseInsensitiveOption),
                   QStringLiteral("<br />"));
    // <img ...> / <img .../> -> <img ... />（用捕获组保留全部属性，去掉尾部可能已有的 /）
    result.replace(QRegularExpression(R"(<img\b([^>]*?)/?>)",
                                      QRegularExpression::CaseInsensitiveOption),
                   QStringLiteral("<img\\1 />"));

    // 2. 兼容原生 HTML 表格：先转成 GFM 管道表格 + Markdown 图片。
    //    必须在剥离 <div> 之前处理，否则表格会与 div 一起被误处理；
    //    转成 GFM 后可绕开 Qt setMarkdown 丢弃原始 HTML 块的问题。
    result = convertHtmlTables(result);

    // 3. 简化不支持的复杂 div (如居中 div)，直接去掉 div 标签，保留内容
    // 注意：Qt 的 QTextDocument 支持简单 HTML，但块级 div 经常导致内部 markdown 不解析
    result.replace(QRegularExpression("<div[^>]*>"), "");
    result.replace(QRegularExpression("</div>"), "");

    // 3.5 兼容 <details>/<summary> 折叠块。
    //     Qt 的 setMarkdown 不支持 details，会把整个块内容挤成一段、丢失列表/代码块/链接结构。
    //     方案：把 <details><summary>标题</summary> 转成加粗行 "**▸ 标题**"（可折叠语义以符号示意），
    //     </details> 去掉，块内markdown保持原样即可正常解析（列表/代码块/链接均验证通过）。
    {
        // summary 标题内的 <b>/<strong> 先转成 markdown 粗体，避免残留 HTML 标签
        QRegularExpression openRe(R"(<details\b[^>]*>\s*<summary\b[^>]*>(.*?)</summary>)",
                                  QRegularExpression::CaseInsensitiveOption |
                                  QRegularExpression::DotMatchesEverythingOption);
        QVector<QPair<int, int>> pos;
        QStringList repl;
        QRegularExpressionMatchIterator dit = openRe.globalMatch(result);
        while (dit.hasNext()) {
            const QRegularExpressionMatch m = dit.next();
            QString title = m.captured(1).trimmed();
            // 标题内 <b>/<strong>/<i>/<em> 转 markdown
            title.replace(QRegularExpression(R"(</?(b|strong)\b[^>]*>)",
                                             QRegularExpression::CaseInsensitiveOption),
                          QStringLiteral("**"));
            title.replace(QRegularExpression(R"(</?(i|em)\b[^>]*>)",
                                             QRegularExpression::CaseInsensitiveOption),
                          QStringLiteral("*"));
            title.remove(QRegularExpression(R"(<[^>]+>)"));
            pos << qMakePair(m.capturedStart(), m.capturedLength());
            repl << QStringLiteral("**▸ %1**\n").arg(title);
        }
        for (int i = pos.size() - 1; i >= 0; --i)
            result.replace(pos.at(i).first, pos.at(i).second, repl.at(i));

        // 去掉 </details>，保留一个换行以维持块间分隔
        result.replace(QRegularExpression(R"(</details\s*>)",
                                          QRegularExpression::CaseInsensitiveOption),
                       QStringLiteral("\n"));
        // 兜底：万一有孤立 <details>（无 summary），直接去掉标签
        result.remove(QRegularExpression(R"(<details\b[^>]*>)",
                                         QRegularExpression::CaseInsensitiveOption));
    }

    // 4. 将纯文本的长链接转换为 Markdown 链接格式。
    //    排除已在 Markdown 链接 ](...)、HTML 属性 ="..." 中的 URL，避免误伤。
    // 注意：模式中含 )" 会提前终止原始字符串，故用普通字符串并转义引号
    const QString urlPattern = "(^|[^\\(\"'=])(https?://[^\\s\\)\"']+)";
    result.replace(QRegularExpression(urlPattern), R"(\1[\2](\2))");

    // 5. 处理 GitHub 徽章这种嵌套图片：[![alt](img_url)](link_url)
    // Qt 有时处理不了，我们可以把它降级为普通图片或纯文本链接，避免显示乱码
    // 这是一个简化的正则，能匹配大部分徽章
    QRegularExpression badgeRegex(R"(\[!\[([^\]]*)\]\(([^\)]+)\)\]\(([^\)]+)\))");
    result.replace(badgeRegex, R"(![\1](\2))"); // 降级为单层图片

    // 6. 处理原生管道表格中嵌套的复杂 HTML（比如赞助商表格里的 div 和 a 标签）。
    //    步骤 2 生成的 GFM 表格单元格里保留了内联 <img>（为了 width 尺寸），
    //    这里清理其它残留标签时，必须同时保护 <img> 与 ![alt](url) 不被误删。
    QStringList lines = result.split('\n');
    for (int i = 0; i < lines.size(); ++i) {
        if (lines[i].trimmed().startsWith('|') && lines[i].contains('<')) {
            // 同时匹配 Markdown 图片/链接 与 内联 <img> 标签，放入占位符
            QStringList placeholders;
            QRegularExpression keepRe(R"((!?\[[^\]]*\]\([^\)]*\)|<img\b[^>]*/?>))",
                                      QRegularExpression::CaseInsensitiveOption);
            QRegularExpressionMatchIterator li = keepRe.globalMatch(lines[i]);
            while (li.hasNext())
                placeholders << li.next().captured();

            for (int k = 0; k < placeholders.size(); ++k)
                lines[i].replace(placeholders.at(k), QStringLiteral("\x01%1\x02").arg(k));

            lines[i].remove(QRegularExpression("<[^>]+>"));

            for (int k = 0; k < placeholders.size(); ++k)
                lines[i].replace(QStringLiteral("\x01%1\x02").arg(k), placeholders.at(k));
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

// ---------- 底部停靠查找栏 ----------

void MainWindow::setupFindBar()
{
    findDock = new QDockWidget(tr("查找"), this);
    findDock->setObjectName(QStringLiteral("findDock"));
    findDock->setAllowedAreas(Qt::BottomDockWidgetArea);
    findDock->setFeatures(QDockWidget::DockWidgetClosable |
                          QDockWidget::DockWidgetMovable);

    QWidget *bar = new QWidget(findDock);
    QHBoxLayout *lay = new QHBoxLayout(bar);
    lay->setContentsMargins(8, 5, 8, 5);
    lay->setSpacing(6);

    QLabel *caption = new QLabel(tr("查找:"), bar);
    findEdit = new QLineEdit(bar);
    findEdit->setPlaceholderText(tr("输入查找内容..."));
    findEdit->setClearButtonEnabled(true);
    findEdit->setMinimumWidth(180);

    findStatus = new QLabel(tr("0 / 0"), bar);
    findStatus->setMinimumWidth(70);
    findStatus->setAlignment(Qt::AlignCenter);

    findPrevBtn = new QPushButton(tr("◀ 上一个"), bar);
    findNextBtn = new QPushButton(tr("查找下一个 ▶"), bar);
    QPushButton *closeBtn = new QPushButton(tr("关闭"), bar);
    findNextBtn->setDefault(true);

    lay->addWidget(caption);
    lay->addWidget(findEdit, 1);
    lay->addWidget(findStatus);
    lay->addWidget(findPrevBtn);
    lay->addWidget(findNextBtn);
    lay->addWidget(closeBtn);

    findDock->setWidget(bar);
    addDockWidget(Qt::BottomDockWidgetArea, findDock);
    findDock->hide();   // 默认隐藏，Ctrl+F 唤出

    connect(findEdit, &QLineEdit::textChanged, this, &MainWindow::onFindTextChanged);
    connect(findEdit, &QLineEdit::returnPressed, this, &MainWindow::findNext);
    connect(findNextBtn, &QPushButton::clicked, this, &MainWindow::findNext);
    connect(findPrevBtn, &QPushButton::clicked, this, &MainWindow::findPrevious);
    connect(closeBtn, &QPushButton::clicked, this, &MainWindow::closeFindBar);
    // 点击 dock 自带关闭按钮隐藏时，同步清除高亮
    connect(findDock, &QDockWidget::visibilityChanged, this, [this](bool visible) {
        if (!visible) clearFindHighlights();
    });

    // Esc 关闭查找栏（焦点在查找栏内时生效）
    QShortcut *esc = new QShortcut(QKeySequence(Qt::Key_Escape), findDock);
    esc->setContext(Qt::WidgetWithChildrenShortcut);
    connect(esc, &QShortcut::activated, this, &MainWindow::closeFindBar);
}

void MainWindow::collectMatches(QTextDocument *doc, const QString &term,
                                QVector<QTextCursor> &out) const
{
    out.clear();
    if (!doc || term.isEmpty()) return;
    QTextCursor from(doc);
    from.movePosition(QTextCursor::Start);
    while (true) {
        QTextCursor m = doc->find(term, from);
        if (m.isNull()) break;
        out.append(m);
        from.setPosition(m.selectionEnd());
    }
}

void MainWindow::clearFindHighlights()
{
    editor->setExtraSelections({});
    preview->setExtraSelections({});
    editorMatches.clear();
    previewMatches.clear();
    editorMatchIndex = -1;
    previewMatchIndex = -1;
    if (findStatus) findStatus->setText(tr("0 / 0"));
}

void MainWindow::performFind(bool forward, bool fromStart)
{
    if (!findEdit) return;
    const QString term = findEdit->text();
    if (term.isEmpty()) {
        clearFindHighlights();
        return;
    }

    // 依据当前视图模式决定查哪些视图：源码=0, 分屏=1, 预览=2
    const bool doEditor = (currentViewMode == 0 || currentViewMode == 1);
    const bool doPreview = (currentViewMode == 1 || currentViewMode == 2);

    if (doEditor) collectMatches(editor->document(), term, editorMatches);
    else editorMatches.clear();
    if (doPreview) collectMatches(preview->document(), term, previewMatches);
    else previewMatches.clear();

    // 推进各自索引；fromStart 时定位到第一个匹配
    auto advance = [fromStart, forward](int idx, int count) -> int {
        if (count <= 0) return -1;
        if (fromStart) return 0;
        if (forward) return (idx < 0) ? 0 : (idx + 1) % count;
        return (idx <= 0) ? count - 1 : idx - 1;
    };
    editorMatchIndex = advance(editorMatchIndex, editorMatches.size());
    previewMatchIndex = advance(previewMatchIndex, previewMatches.size());

    // 定位并滚动到当前匹配
    if (doEditor && editorMatchIndex >= 0) {
        QTextCursor c = editorMatches.at(editorMatchIndex);
        editor->setTextCursor(c);
        editor->ensureCursorVisible();
    }
    if (doPreview && previewMatchIndex >= 0) {
        QTextCursor c = previewMatches.at(previewMatchIndex);
        preview->setTextCursor(c);
        preview->ensureCursorVisible();
    }

    // 高亮所有匹配：当前项橙色，其余浅黄
    const QColor otherBg(255, 220, 80, 110);
    const QColor currentBg(255, 140, 30, 170);

    // 注意：Qt6 中 QPlainTextEdit::setExtraSelections 接受的正是
    // QList<QTextEdit::ExtraSelection>，并无独立的 QPlainTextEdit::ExtraSelection 类型
    QList<QTextEdit::ExtraSelection> esEditor;
    for (int i = 0; i < editorMatches.size(); ++i) {
        QTextEdit::ExtraSelection sel;
        sel.cursor = editorMatches.at(i);
        QTextCharFormat fmt;
        fmt.setBackground(i == editorMatchIndex ? currentBg : otherBg);
        sel.format = fmt;
        esEditor.append(sel);
    }
    editor->setExtraSelections(esEditor);

    QList<QTextEdit::ExtraSelection> esPreview;
    for (int i = 0; i < previewMatches.size(); ++i) {
        QTextEdit::ExtraSelection sel;
        sel.cursor = previewMatches.at(i);
        QTextCharFormat fmt;
        fmt.setBackground(i == previewMatchIndex ? currentBg : otherBg);
        sel.format = fmt;
        esPreview.append(sel);
    }
    preview->setExtraSelections(esPreview);

    // 状态文本
    if (findStatus) {
        if (currentViewMode == 1) {
            findStatus->setText(tr("源码 %1/%2  预览 %3/%4")
                                    .arg(editorMatchIndex + 1).arg(editorMatches.size())
                                    .arg(previewMatchIndex + 1).arg(previewMatches.size()));
            findStatus->setMinimumWidth(200);
        } else {
            const int idx = doEditor ? editorMatchIndex : previewMatchIndex;
            const int cnt = doEditor ? editorMatches.size() : previewMatches.size();
            findStatus->setText(tr("%1 / %2").arg(idx + 1).arg(cnt));
            findStatus->setMinimumWidth(70);
        }
    }
}

void MainWindow::findText()
{
    if (!findDock) return;
    findDock->show();
    findDock->raise();
    findEdit->setFocus();
    findEdit->selectAll();
    if (!findEdit->text().isEmpty())
        performFind(true, true);
}

void MainWindow::findNext()
{
    performFind(true, false);
}

void MainWindow::findPrevious()
{
    performFind(false, false);
}

void MainWindow::onFindTextChanged()
{
    // 输入变化：从第一个匹配重新定位
    editorMatchIndex = -1;
    previewMatchIndex = -1;
    performFind(true, true);
}

void MainWindow::closeFindBar()
{
    if (findDock) findDock->hide();
    clearFindHighlights();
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