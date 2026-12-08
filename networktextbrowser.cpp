#include "networktextbrowser.h"
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QImage>
#include <QTextDocument>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextImageFormat>
#include <QVector>
#include <QMovie>
#include <QFile>
#include <QBuffer>
#include <QSvgRenderer>
#include <QPainter>
#include <QRegularExpression>

namespace {

// 把 SVG 中的 foreignObject(XHTML <div>) 转成标准 <text> 元素。
// 现代在线 badge（如 trendshift.io）常用 foreignObject 排版文字，
// 而 Qt 的 QSvgRenderer 只支持 SVG Tiny 1.2，不渲染 foreignObject，
// 导致只剩边框/背景、文字全丢（表现为"白色矩形"）。
static QByteArray convertSvgForeignObjects(const QByteArray &data)
{
    QString s = QString::fromUtf8(data);
    if (!s.contains(QLatin1String("foreignObject"), Qt::CaseInsensitive))
        return data;

    const QRegularExpression foRe(R"(<foreignObject\b([^>]*)>(.*?)</foreignObject>)",
                                  QRegularExpression::CaseInsensitiveOption |
                                  QRegularExpression::DotMatchesEverythingOption);

    auto attr = [](const QString &tag, const QString &name) -> QString {
        const QRegularExpression re(name + R"RX(\s*=\s*"([^"]*)")RX",
                                    QRegularExpression::CaseInsensitiveOption);
        return re.match(tag).captured(1);
    };

    QVector<QPair<int, int>> pos;
    QStringList repl;
    QRegularExpressionMatchIterator it = foRe.globalMatch(s);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        const QString attrs = m.captured(1);
        const QString inner = m.captured(2);

        const QRegularExpression divRe(R"(<div\b[^>]*>(.*?)</div>)",
                                       QRegularExpression::CaseInsensitiveOption |
                                       QRegularExpression::DotMatchesEverythingOption);
        QString text = divRe.match(inner).captured(1);
        text.remove(QRegularExpression("<[^>]+>"));
        text = text.trimmed();
        if (text.isEmpty())
            continue;

        const QString x = attr(attrs, "x");
        const QString y = attr(attrs, "y");
        const QString w = attr(attrs, "width");
        const QString style = attr(attrs, "style");

        auto styleVal = [&style](const QString &key) -> QString {
            const QRegularExpression re(key + R"RX(\s*:\s*([^;]+))RX",
                                        QRegularExpression::CaseInsensitiveOption);
            return re.match(style).captured(1).trimmed();
        };
        QString fontSize = styleVal("font-size");
        fontSize.remove(QLatin1String("px"));
        if (fontSize.isEmpty()) fontSize = QStringLiteral("12");

        QString color = styleVal("color");
        const QRegularExpression rgbRe(R"RX(rgb\(\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*\))RX");
        const QRegularExpressionMatch rgb = rgbRe.match(color);
        if (rgb.hasMatch()) {
            color = QStringLiteral("#%1%2%3")
                .arg(rgb.captured(1).toInt(), 2, 16, QLatin1Char('0'))
                .arg(rgb.captured(2).toInt(), 2, 16, QLatin1Char('0'))
                .arg(rgb.captured(3).toInt(), 2, 16, QLatin1Char('0'));
        }
        if (color.isEmpty()) color = QStringLiteral("#000000");

        const QString weight = styleVal("font-weight");
        QString family = styleVal("font-family");
        if (family.isEmpty()) family = QStringLiteral("Arial");

        QString textX;
        if (styleVal("text-align").compare(QLatin1String("center"), Qt::CaseInsensitive) == 0
            && !w.isEmpty()) {
            const double cx = x.toDouble() + w.toDouble() / 2.0;
            textX = QStringLiteral(" text-anchor=\"middle\" x=\"%1\"").arg(cx, 0, 'f', 1);
        } else {
            textX = QStringLiteral(" x=\"%1\"").arg(x);
        }
        const double baseline = y.toDouble() + fontSize.toDouble() + 2.0;

        const QString node = QStringLiteral("<text%1 y=\"%2\" fill=\"%3\" font-size=\"%4px\" font-family=\"%5\" font-weight=\"%6\">%7</text>")
            .arg(textX).arg(baseline, 0, 'f', 1).arg(color, fontSize, family, weight, text.toHtmlEscaped());

        pos << qMakePair(m.capturedStart(), m.capturedLength());
        repl << node;
    }
    for (int i = pos.size() - 1; i >= 0; --i)
        s.replace(pos.at(i).first, pos.at(i).second, repl.at(i));

    return s.toUtf8();
}

// 用 QSvgRenderer 把（已转换的）SVG 渲染成 QImage，按 viewBox 尺寸、2x 抗锯齿。
static QImage renderSvgToImage(const QByteArray &data)
{
    QSvgRenderer renderer(data);
    if (!renderer.isValid())
        return QImage();

    QSize sz = renderer.defaultSize();
    if (sz.isEmpty())
        sz = renderer.viewBoxF().size().toSize();
    if (sz.isEmpty())
        sz = QSize(250, 53);

    // 以 2x 分辨率渲染再平滑缩回 1x：既保留抗锯齿质量，又让文档按 SVG 原始尺寸显示
    QImage hi(sz.width() * 2, sz.height() * 2, QImage::Format_ARGB32);
    hi.fill(Qt::transparent);
    QPainter painter(&hi);
    renderer.render(&painter);
    painter.end();
    return hi.scaled(sz, Qt::KeepAspectRatio, Qt::SmoothTransformation);
}

} // namespace

NetworkTextBrowser::NetworkTextBrowser(QWidget *parent)
    : QTextBrowser(parent)
    , networkManager(new QNetworkAccessManager(this))
{
    connect(networkManager, &QNetworkAccessManager::finished,
            this, &NetworkTextBrowser::onImageLoaded);
}

NetworkTextBrowser::~NetworkTextBrowser()
{
    clearGifMovies();
}

void NetworkTextBrowser::clearGifMovies()
{
    for (QMovie *movie : gifMovies) {
        movie->stop();
        movie->deleteLater();
    }
    gifMovies.clear();
    // QMovie 不接管 QIODevice，缓冲区必须等 movie 停止后再释放
    for (QBuffer *buf : gifBuffers) {
        buf->close();
        buf->deleteLater();
    }
    gifBuffers.clear();
}

void NetworkTextBrowser::setProvisionalImages(const QSet<QString> &names)
{
    provisionalNames = names;
}

void NetworkTextBrowser::ensureImageSizes()
{
    QTextDocument *doc = document();
    if (!doc)
        return;

    struct Edit {
        int pos;
        int len;
        QTextImageFormat fmt;
    };
    QVector<Edit> edits;

    for (QTextBlock block = doc->begin(); block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment frag = it.fragment();
            if (!frag.isValid() || !frag.charFormat().isImageFormat())
                continue;

            QTextImageFormat fmt = frag.charFormat().toImageFormat();
            const qreal w = fmt.width();
            if (w <= 0)
                continue;                       // 没有宽度：按图片自然尺寸，无需处理

            const QString name = fmt.name();
            if (fmt.height() > 0 && !provisionalNames.contains(name))
                continue;                       // 宽高齐全且不是估算值 → 保持原样

            const QUrl url(name);
            QImage img = doc->resource(QTextDocument::ImageResource, url).value<QImage>();
            if (img.isNull() || (img.width() <= 1 && img.height() <= 1))
                img = loadResource(QTextDocument::ImageResource, url).value<QImage>();

            if (!img.isNull() && img.width() > 1 && img.height() > 0) {
                // 已有真实图片：按真实比例落实高度
                fmt.setHeight(w * qreal(img.height()) / qreal(img.width()));
                provisionalNames.remove(name);
            } else {
                // 远程图片还没下载完：先保留估算高度撑住布局，等图片到达后再重算
                if (fmt.height() <= 0)
                    fmt.setHeight(w * 0.5625);
                provisionalNames.insert(name);
            }
            edits.append({frag.position(), frag.length(), fmt});
        }
    }

    if (edits.isEmpty())
        return;

    QTextCursor cur(doc);
    for (const Edit &e : edits) {
        cur.setPosition(e.pos);
        cur.setPosition(e.pos + e.len, QTextCursor::KeepAnchor);
        cur.setCharFormat(e.fmt);
    }
}

QVariant NetworkTextBrowser::loadResource(int type, const QUrl &name)
{
    // ---- 本地 GIF：启用动画 ----
    // 文档渲染图片时会调用 loadResource；这里为本地 gif 建立 QMovie，
    // 先返回第一帧，随后由 frameChanged 槽持续把新帧注入文档资源实现动画。
    if (type == QTextDocument::ImageResource && name.isLocalFile()) {
        const QString path = name.toLocalFile();
        if (path.endsWith(QLatin1String(".gif"), Qt::CaseInsensitive) && QFile::exists(path)) {
            if (!gifMovies.contains(name)) {
                QMovie *movie = new QMovie(path, QByteArray(), this);
                if (movie->isValid()) {
                    gifMovies.insert(name, movie);
                    connect(movie, &QMovie::frameChanged,
                            this, &NetworkTextBrowser::onGifFrameChanged);
                    movie->start();
                    return movie->currentImage();
                }
                delete movie;
            }
        }
    }

    // ---- 远程图片：异步下载 ----
    if (type == QTextDocument::ImageResource && !name.isLocalFile()) {
        if (name.scheme() == "http" || name.scheme() == "https") {
            // 1. 如果缓存里有，直接返回
            if (imageCache.contains(name)) {
                return imageCache.value(name);
            }

            // 2. 如果没在下载，发起异步请求
            if (!pendingRequests.contains(name)) {
                pendingRequests.insert(name);

                QNetworkRequest request(name);
                // 伪装成浏览器，防止部分服务器因为 UA 拒绝请求（比如 GitHub Page）
                request.setHeader(QNetworkRequest::UserAgentHeader,
                                  "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
                                  "(KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36");

// 处理重定向
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
                request.setAttribute(QNetworkRequest::FollowRedirectsAttribute, true);
#else
                request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
#endif

                networkManager->get(request);
            }

            // 3. 返回一个透明占位图（防止文档中出现红叉或空白）
            QImage placeholder(1, 1, QImage::Format_ARGB32);
            placeholder.fill(Qt::transparent);
            return placeholder;
        }
    }

    // 本地文件或非图片资源交给基类处理
    const QVariant res = QTextBrowser::loadResource(type, name);
    if (type == QTextDocument::ImageResource && !res.isValid()) {
        // 找不到图片时也返回一个透明占位图：让 Qt 始终能拿到 intrinsic size，
        // 避免“只有宽度没有高度”时把文档高度算成负数。
        QImage placeholder(16, 9, QImage::Format_ARGB32);
        placeholder.fill(Qt::transparent);
        return placeholder;
    }
    return res;
}

void NetworkTextBrowser::onGifFrameChanged(int frameNumber)
{
    Q_UNUSED(frameNumber);
    QMovie *movie = qobject_cast<QMovie *>(sender());
    if (!movie)
        return;

    // 找到该 movie 对应的 URL
    QUrl url;
    for (auto it = gifMovies.constBegin(); it != gifMovies.constEnd(); ++it) {
        if (it.value() == movie) {
            url = it.key();
            break;
        }
    }
    if (url.isEmpty() || !document())
        return;

    // 把当前帧注入文档资源，再请求视口重绘即可。
    // 注意：不要调用 markContentsDirty —— 那会触发全文档重新布局，
    // 进而反复回调 loadResource，造成重入甚至崩溃。
    document()->addResource(QTextDocument::ImageResource, url, movie->currentImage());
    viewport()->update();
}

void NetworkTextBrowser::onImageLoaded(QNetworkReply *reply)
{
    reply->deleteLater();
    QUrl url = reply->url();
    pendingRequests.remove(url);

    if (reply->error() != QNetworkReply::NoError) {
        return; // 下载失败，保持占位图
    }

    QByteArray data = reply->readAll();
    QImage image;

    // SVG 走专用渲染流程：先把 foreignObject 转成 <text>，再用 QSvgRenderer 光栅化。
    // 不能只用 QImage::loadFromData——它虽能解析 SVG，却不渲染 foreignObject 文字，
    // 结果只剩边框/背景（表现为白色矩形）。
    const QByteArray head = data.left(512).trimmed();
    const QString headText = QString::fromUtf8(head);
    if (head.startsWith("<?xml") || head.startsWith("<svg")
        || headText.contains(QLatin1String("<svg"), Qt::CaseInsensitive)) {
        image = renderSvgToImage(convertSvgForeignObjects(data));
    } else {
        image.loadFromData(data);
    }
    if (image.isNull()) {
        return;
    }

    // 1. 存入缓存
    imageCache.insert(url, image);

    // 2. 将图片资源注入到文档中
    document()->addResource(QTextDocument::ImageResource, url, image);

    // 3. 遍历文档，更新匹配该 URL 的图片尺寸（占位图是1x1，需改为实际尺寸）
    QTextBlock block = document()->begin();
    while (block.isValid()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            QTextFragment fragment = it.fragment();
            if (fragment.isValid() && fragment.charFormat().isImageFormat()) {
                QTextImageFormat imgFormat = fragment.charFormat().toImageFormat();

                // 匹配图片名称
                if (imgFormat.name() == url.toString()) {
                    // 计算最终显示尺寸。
                    //  - 源文显式给了宽+高（如表格 <img width="400" height="250">）→ 完全尊重；
                    //  - 源文只给了宽度（百分比宽度已在预处理中换算成像素）→ 保持宽度、按比例补高度；
                    //  - 没给尺寸 → 用原图自然尺寸，但超过视口宽度时等比缩小，避免撑出横向滚动条。
                    // 必须同时写入宽和高：只写宽会让 QTextDocumentLayout 在图片资源尚未就绪时
                    // 把高度算成 0（甚至负值），导致图片整块不显示。
                    qreal w = imgFormat.width();
                    qreal h = imgFormat.height();
                    // 宽度由我们按原文（如 width="100%"）定，高度是临时估算的
                    // → 拿到真实图片后必须按真实比例重算高度，否则比例会被锁死。
                    const bool widthAuthoritative = provisionalNames.remove(imgFormat.name());
                    if (widthAuthoritative && w > 0) {
                        h = w * image.height() / qMax(1, image.width());
                    } else if (w > 0 && h > 0) {
                        // 保持
                    } else if (w > 0) {
                        h = w * image.height() / qMax(1, image.width());
                    } else if (h > 0) {
                        w = h * image.width() / qMax(1, image.height());
                    } else {
                        w = image.width();
                        h = image.height();
                        const qreal maxW = qMax<qreal>(200, viewport()->width() - 24);
                        if (w > maxW) {
                            h = h * maxW / w;
                            w = maxW;
                        }
                    }
                    imgFormat.setWidth(w);
                    imgFormat.setHeight(h);

                    // 强制更新文档中的这个片段
                    QTextCursor cursor(document());
                    cursor.setPosition(fragment.position());
                    cursor.setPosition(fragment.position() + fragment.length(), QTextCursor::KeepAnchor);
                    cursor.setCharFormat(imgFormat);
                }
            }
        }
        block = block.next();
    }

    // 4. 远程 GIF 动画：复用本地 GIF 的帧注入机制。
    //    QMovie 从 QIODevice 读取，缓冲区不归它所有，必须与 movie 同生命周期，
    //    统一放进 gifBuffers 管理（clearGifMovies 时一起释放）。
    if ((data.startsWith("GIF87a") || data.startsWith("GIF89a"))
        && !gifMovies.contains(url)) {
        QBuffer *buf = new QBuffer(this);
        buf->setData(data);
        buf->open(QIODevice::ReadOnly);
        QMovie *movie = new QMovie(buf, QByteArray("GIF"), this);
        if (movie->isValid()) {
            gifBuffers.insert(url, buf);
            gifMovies.insert(url, movie);
            connect(movie, &QMovie::frameChanged,
                    this, &NetworkTextBrowser::onGifFrameChanged);
            movie->start();
        } else {
            delete movie;
            delete buf;
        }
    }
}
