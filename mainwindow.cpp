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
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextFragment>
#include <QTextCharFormat>
#include <QTextImageFormat>
#include <QTimer>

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

// 把 <img> 标签上形如 width="35%" 的属性换算成像素。
// Qt 6.12 的 setMarkdown 不认百分比：width="100%" 会被解析成 width="-2"，
// QTextDocumentLayout 拿到负宽度后把图片压成 0 高（整块看不见，甚至拖垮布局）。
// 这里只重建该属性，其余属性与引号风格保持不变。
static QString percentAttrToPixels(const QString &tag, const QString &attr, int ref)
{
    const QRegularExpression re(attr + R"RX(\s*=\s*(["']?)(\d+(?:\.\d+)?)\s*%\1)RX",
                                QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch m = re.match(tag);
    if (!m.hasMatch())
        return tag;

    const int px = qMax(1, qRound(m.captured(2).toDouble() * ref / 100.0));
    QString result = tag;
    result.replace(m.capturedStart(), m.capturedLength(),
                   attr + QStringLiteral("=\"") + QString::number(px) + QStringLiteral("\""));
    return result;
}

// 把形如
//     <img src="a.png" width=80%
//     class="center">
// 这种"属性折到下一行"的标签合并成一行。
// Qt 6.12 的 setMarkdown 只把第一行当标签，剩下的 "class="center">" 会被当成正文文本，
// 并且整张图会被并进上一个段落（表现为压住上下标题）。必须先合并成单行标签。
static QString collapseTagNewlines(const QString &text)
{
    static const QRegularExpression tagRe(R"(<(?:img|a|div|p|br|table|tr|td|th)\b[^>]*>)",
                                          QRegularExpression::CaseInsensitiveOption);
    QString out;
    out.reserve(text.size());
    int last = 0;
    QRegularExpressionMatchIterator it = tagRe.globalMatch(text);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        out += text.mid(last, m.capturedStart() - last);
        QString tag = m.captured();
        if (tag.contains(QLatin1Char('\n')) || tag.contains(QLatin1Char('\r'))) {
            tag.replace(QRegularExpression(R"([ \t]*[\r\n]+[ \t]*)"), QStringLiteral(" "));
        }
        out += tag;
        last = m.capturedStart() + m.capturedLength();
    }
    out += text.mid(last);
    return out;
}

// 保证"写了宽度的 <img>"同时带高度。
// Qt 6.12 的 QTextImageHandler 在拿不到图片资源时无法由宽度推算高度，
// 会把文档总高度算成负数（实测约 -2^25 / 8388625），此后所有段落都塌成 0 高度，
// 表现为"从某一节开始整片内容不可见、只剩一张图"，切换视图重建文档才恢复。
// 这里先按 16:9 估算高度撑住布局，真实图片到达后由 NetworkTextBrowser 按真实比例重算。
static QString ensureImageHeight(const QString &tag, QSet<QString> &provisional)
{
    static const QRegularExpression widthRe(
        R"(\bwidth\s*=\s*["']?(\d+(?:\.\d+)?)["']?)",
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression heightRe(
        R"(\bheight\s*=\s*["']?(\d+(?:\.\d+)?)["']?)",
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression srcRe(
        R"(\bsrc\s*=\s*["']?([^"'\s>]+)["']?)",
        QRegularExpression::CaseInsensitiveOption);

    const QRegularExpressionMatch wm = widthRe.match(tag);
    if (!wm.hasMatch())
        return tag;
    if (heightRe.match(tag).hasMatch())
        return tag;

    const qreal w = wm.captured(1).toDouble();
    if (w <= 0)
        return tag;

    const int h = qMax(1, qRound(w * 0.5625));

    const QString src = srcRe.match(tag).captured(1);
    if (!src.isEmpty())
        provisional.insert(src);

    QString out = tag;
    const int gt = out.lastIndexOf(QLatin1Char('>'));
    if (gt < 0)
        return tag;
    int insertAt = gt;
    if (gt > 0 && out.at(gt - 1) == QLatin1Char('/'))
        insertAt = gt - 1;
    out.insert(insertAt, QStringLiteral(" height=\"%1\" ").arg(h));
    return out;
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

    // 窗口完成首次布局后再渲染一次：此时预览区宽度才是真实值，
    // 百分比宽度（如 width="100%"）才能换算准确。
    QTimer::singleShot(0, this, [this]() {
        if (currentViewMode != 0) updatePreview();
    });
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

QString MainWindow::preprocessMarkdown(const QString &markdown, int imageRefWidth)
{
    QString result = markdown;

    // 1. 移除 GFM 特有的 markdown="1" 属性
    result.replace(QRegularExpression("markdown=\"1\""), "");

    // 1.2 合并"属性折到下一行"的标签（如 <img src="..." width=80% \n class="center">）。
    //     不合并的话 Qt 只认第一行为标签，后半截 "class="center">" 变成正文，
    //     图片还会被并进上一个段落而压住上下标题。
    result = collapseTagNewlines(result);

    // 1.3 <p> 与 <div> 等价处理：Qt 的 setMarkdown 不认块级容器，
    //     <p align="center"> 会让紧随其后的标题被并进图片所在的段落（表现为标题被图片压住）。
    //     统一改写成 <div>，复用下面 div 的对齐记录与"内容独立成段"逻辑。
    result.replace(QRegularExpression(R"(<p\b([^>]*)>)",
                                      QRegularExpression::CaseInsensitiveOption),
                   QStringLiteral("<div\\1>"));
    result.replace(QRegularExpression(R"(</p\s*>)",
                                      QRegularExpression::CaseInsensitiveOption),
                   QStringLiteral("</div>"));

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

    // 1.6 兼容 <div align="center"><img width="100%" ...></div> 这类"块级图片"。
    //     Qt 6.12 的 setMarkdown 无法解析百分比宽高：width="100%" 会变成 width="-2"，
    //     QTextDocumentLayout 得到负宽度后把图片压成 0 高（探针：文档高度从 280 变成 22），
    //     表现为整张图不显示。这里把百分比换算成像素，并记录 div 的对齐方式。
    {
        imageAlignments.clear();
        provisionalImages.clear();
        const int refW = imageRefWidth > 0 ? imageRefWidth : 800;

        // (a) 记录 <div align=...> 包裹的独立图片的对齐方式
        const QRegularExpression divRe(R"(<div\b([^>]*)>(.*?)</div>)",
                                       QRegularExpression::CaseInsensitiveOption |
                                       QRegularExpression::DotMatchesEverythingOption);
        const QRegularExpression srcRe(R"(<img\b[^>]*\bsrc\s*=\s*["']?([^"'\s>]+)["']?)",
                                       QRegularExpression::CaseInsensitiveOption);
        // 用于"div 内除了图片还有没有别的正文"的判断：必须匹配整个 <img> 标签，
        // 否则自闭合的 " />" 会残留，被误判成正文而跳过对齐。
        const QRegularExpression imgAnyRe(R"(<img\b[^>]*>)",
                                          QRegularExpression::CaseInsensitiveOption);
        const QRegularExpression alignRe(R"(\balign\s*=\s*["']?([a-zA-Z]+)["']?)",
                                         QRegularExpression::CaseInsensitiveOption);
        QRegularExpressionMatchIterator dit = divRe.globalMatch(result);
        while (dit.hasNext()) {
            const QRegularExpressionMatch m = dit.next();
            const QString inner = m.captured(2);
            // 嵌套 div / div 内还有正文的情况不处理，避免误判
            if (inner.contains(QRegularExpression(R"(<div\b)",
                                                  QRegularExpression::CaseInsensitiveOption)))
                continue;
            QString rest = inner;
            rest.remove(imgAnyRe);
            rest.remove(QRegularExpression(R"(<[^>]+>)"));
            if (!rest.trimmed().isEmpty())
                continue;

            const QString av = alignRe.match(m.captured(1)).captured(1).toLower();
            Qt::Alignment align = Qt::AlignLeft;
            if (av == QLatin1String("center")) align = Qt::AlignHCenter;
            else if (av == QLatin1String("right")) align = Qt::AlignRight;

            QRegularExpressionMatchIterator sit = srcRe.globalMatch(inner);
            while (sit.hasNext())
                imageAlignments.insert(sit.next().captured(1), align);
        }

        // (b) 把 <img> 上的百分比宽高换算成像素
        //     该 Qt 构建没有 replace(regex, functor)，用 globalMatch + 倒序替换。
        const QRegularExpression imgTagRe(R"(<img\b[^>]*/?>)",
                                          QRegularExpression::CaseInsensitiveOption);
        QVector<QPair<int, int>> imgPos;
        QStringList imgRepl;
        QRegularExpressionMatchIterator iit = imgTagRe.globalMatch(result);
        while (iit.hasNext()) {
            const QRegularExpressionMatch m = iit.next();
            QString tag = m.captured();
            const QString orig = tag;
            tag = percentAttrToPixels(tag, QStringLiteral("width"), refW);
            tag = percentAttrToPixels(tag, QStringLiteral("height"), refW);
            tag = ensureImageHeight(tag, provisionalImages);   // 宽度有、高度没 → 补高度
            if (tag != orig) {
                imgPos << qMakePair(m.capturedStart(), m.capturedLength());
                imgRepl << tag;
            }
        }
        for (int i = imgPos.size() - 1; i >= 0; --i)
            result.replace(imgPos.at(i).first, imgPos.at(i).second, imgRepl.at(i));
    }

    // 2. 兼容原生 HTML 表格：先转成 GFM 管道表格 + Markdown 图片。
    //    必须在剥离 <div> 之前处理，否则表格会与 div 一起被误处理；
    //    转成 GFM 后可绕开 Qt setMarkdown 丢弃原始 HTML 块的问题。
    result = convertHtmlTables(result);

    // 2.5 GFM 管道表格必须与前后段落用空行隔开。
    //     Qt 6.12 的 setMarkdown 在表格前没有空行时，会把整张表当成上一段的续行：
    //     "引导句 | method | batch-size | ... |----|----|" 挤成一行纯文本（探针 tables=0）。
    //     表格后紧跟正文同理，补一个空行避免被并进最后一行单元格。
    {
        const QRegularExpression sepRe(R"(^\|?[\s|:\-]+\|[\s|:\-]*$)",
                                       QRegularExpression::CaseInsensitiveOption);
        const QRegularExpression pipeLineRe(R"(^\s*\|)");
        QStringList lines = result.split('\n');
        QStringList outLines;
        outLines.reserve(lines.size() + 8);
        bool inFence = false;
        for (int i = 0; i < lines.size(); ++i) {
            const QString trimmed = lines[i].trimmed();
            if (trimmed.startsWith(QLatin1String("```"))
                || trimmed.startsWith(QLatin1String("~~~"))) {
                inFence = !inFence;
                outLines << lines[i];
                continue;
            }
            if (inFence) {
                outLines << lines[i];
                continue;
            }

            // 表格起始 = 本行是表头行，下一行是 |---|---| 分隔行
            bool tableStart = false;
            if (pipeLineRe.match(lines[i]).hasMatch() && i + 1 < lines.size()
                && sepRe.match(lines[i + 1].trimmed()).hasMatch()) {
                tableStart = true;
            }
            if (tableStart && !outLines.isEmpty() && !outLines.last().trimmed().isEmpty())
                outLines << QString();           // 表前补空行

            // 表格结束 = 本行仍属于表格、下一行不是表格行 → 表后补空行
            const bool isTableLine = pipeLineRe.match(lines[i]).hasMatch();
            outLines << lines[i];
            if (isTableLine && i + 1 < lines.size()) {
                const QString next = lines[i + 1];
                if (!pipeLineRe.match(next).hasMatch() && !next.trimmed().isEmpty())
                    outLines << QString();       // 表后补空行
            }
        }
        result = outLines.join('\n');
    }

    // 3. 简化不支持的复杂 div (如居中 div)，保留内容但让 div 内的内容另起一行（独立块）。
    //    Qt 的 setMarkdown 不支持块级 div，早先直接删标签会让 <div> 内的内容与前后正文
    //    挤在同一行/同一段落。这里改为：div 标签换成空行实现块级分隔。
    //    - 标签独占一行时，删掉后该行本身即为空行，无需再插换行；
    //    - 标签与其它内容同行时，替换成 "\n\n" 强制成段；
    //    - 管道表格行（以 | 开头）内不能插入换行，否则表格会被拆散，仍按原方式只删标签；
    //    - 代码围栏内的标签原样保留，避免破坏示例代码。
    //    另外：div 内只有图片时，Qt 会把该行并进上一个段落（实测中间有空行也挡不住），
    //    需要一个零宽空格作"段落起点"，图片才会真正另起一行。
    {
        const QRegularExpression divTagRe(R"(</?div\b[^>]*>)",
                                          QRegularExpression::CaseInsensitiveOption);
        const QRegularExpression divOpenRe(R"(<div\b[^>]*>)",
                                           QRegularExpression::CaseInsensitiveOption);
        const QRegularExpression divCloseRe(R"(</div\s*>)",
                                           QRegularExpression::CaseInsensitiveOption);
        const QRegularExpression imgOnlyRe(R"(^(?:\s*<img\b[^>]*?/?>)+\s*$)",
                                           QRegularExpression::CaseInsensitiveOption);

        QStringList dl = result.split('\n');
        int depth = 0;          // div 嵌套深度
        bool inFence = false;   // 是否处于 ``` / ~~~ 代码围栏内
        for (int i = 0; i < dl.size(); ++i) {
            const QString trimmed = dl[i].trimmed();
            if (trimmed.startsWith(QLatin1String("```"))
                || trimmed.startsWith(QLatin1String("~~~"))) {
                inFence = !inFence;
                continue;
            }
            if (inFence)
                continue;

            // 统计该行 div 开/闭标签数量，并推算本行内容是否位于 div 内
            int opens = 0;
            int closes = 0;
            for (auto it = divOpenRe.globalMatch(dl[i]); it.hasNext(); it.next()) ++opens;
            for (auto it = divCloseRe.globalMatch(dl[i]); it.hasNext(); it.next()) ++closes;
            const bool inDiv = (depth > 0) || (opens > 0);
            depth = qMax(0, depth + opens - closes);

            if (opens + closes > 0) {
                if (trimmed.startsWith('|')) {
                    dl[i].remove(divTagRe);        // 表格单元格内：只删标签
                    continue;
                }
                QString rest = dl[i];
                rest.remove(divTagRe);
                if (rest.trimmed().isEmpty())
                    dl[i].remove(divTagRe);        // 标签独占一行：删掉即为空行
                else
                    dl[i].replace(divTagRe, QStringLiteral("\n\n"));
            }

            if (inDiv && imgOnlyRe.match(dl[i]).hasMatch()) {
                // 去掉行首缩进（否则居中时图片会偏移；缩进 4 空格还会被当成代码块），
                // 再用零宽空格让图片独立成段。
                dl[i] = dl[i].trimmed();
                dl[i].prepend(QChar(0x200B));
            }
        }
        result = dl.join('\n');
    }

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

    // 百分比宽度按当前预览区可用宽度换算；窗口尚未完成布局时退回按窗口宽度估算。
    int refW = preview->viewport()->width();
    if (refW < 320) {
        const int winW = width();
        refW = (currentViewMode == 1) ? winW / 2 : winW;
    }
    refW = qMax(320, refW - 24);

    // 预处理 Markdown
    QString safeMarkdown = preprocessMarkdown(rawMarkdown, refW);

    if (!currentFilePath.isEmpty()) {
        QFileInfo fi(currentFilePath);
        preview->document()->setBaseUrl(QUrl::fromLocalFile(fi.absolutePath() + "/"));
    }

    // 高度是临时估算的图片清单：真实图片到达后要按真实比例重算高度
    preview->setProvisionalImages(provisionalImages);

    // 使用预处理后的内容渲染
    preview->setMarkdown(safeMarkdown);

    // 立刻补齐所有“有宽度无高度”的图片：否则 Qt 在图片资源尚未就绪时算不出高度，
    // 会把文档总高度算成负数，导致此后的段落全部塌成 0 高度、整片内容不可见
    // （表现为“从某一节开始看不见了，只剩一张图”，切一次视图重建文档才恢复）。
    preview->ensureImageSizes();

    // <div align="center"> 包裹的图片按块居中（markdown 本身无法表达块对齐）
    applyImageAlignments();

    // 强制一次完整重排。QTextDocumentLayout 是增量式的（单轮只排有限高度，约 2000px），
    // setMarkdown 后若不再整体排一遍，超出首轮高度的段落会一直保持 0 高度：
    // 表现为"从某一节开始整片内容不可见、只剩一张图"，切换视图（重建文档）才恢复。
    if (preview->document()->textWidth() > 0)
        preview->document()->setTextWidth(preview->document()->textWidth());
}

void MainWindow::applyImageAlignments()
{
    if (imageAlignments.isEmpty()) return;

    QTextDocument *doc = preview->document();
    QTextBlock block = doc->begin();
    while (block.isValid()) {
        bool found = false;
        QString name;
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment frag = it.fragment();
            if (frag.isValid() && frag.charFormat().isImageFormat()) {
                name = frag.charFormat().toImageFormat().name();
                found = true;
                break;
            }
        }
        if (found) {
            auto ait = imageAlignments.constFind(name);
            if (ait != imageAlignments.constEnd() && *ait != Qt::AlignLeft) {
                QTextCursor cursor(block);
                QTextBlockFormat fmt = cursor.blockFormat();
                fmt.setAlignment(*ait);
                cursor.setBlockFormat(fmt);
            }
        }
        block = block.next();
    }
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