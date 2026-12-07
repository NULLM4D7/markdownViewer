#include "networktextbrowser.h"
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QImage>
#include <QTextDocument>
#include <QTextBlock>
#include <QTextCursor>
#include <QMovie>
#include <QFile>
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
    return QTextBrowser::loadResource(type, name);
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
                    imgFormat.setWidth(image.width());
                    imgFormat.setHeight(image.height());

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
}
