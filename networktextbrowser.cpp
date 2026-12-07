#include "networktextbrowser.h"
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QImage>
#include <QTextDocument>
#include <QTextBlock>
#include <QTextCursor>

NetworkTextBrowser::NetworkTextBrowser(QWidget *parent)
    : QTextBrowser(parent)
    , networkManager(new QNetworkAccessManager(this))
{
    connect(networkManager, &QNetworkAccessManager::finished,
            this, &NetworkTextBrowser::onImageLoaded);
}

QVariant NetworkTextBrowser::loadResource(int type, const QUrl &name)
{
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
    if (!image.loadFromData(data)) {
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