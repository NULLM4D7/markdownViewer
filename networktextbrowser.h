#ifndef NETWORKTEXTBROWSER_H
#define NETWORKTEXTBROWSER_H

#include <QTextBrowser>
#include <QNetworkAccessManager>
#include <QHash>
#include <QUrl>

class QNetworkReply;

class NetworkTextBrowser : public QTextBrowser
{
    Q_OBJECT
public:
    explicit NetworkTextBrowser(QWidget *parent = nullptr);

protected:
    QVariant loadResource(int type, const QUrl &name) override;

private slots:
    void onImageLoaded(QNetworkReply *reply);

private:
    QNetworkAccessManager *networkManager;
    QHash<QUrl, QImage> imageCache;    // 缓存已下载的图片
    QSet<QUrl> pendingRequests;        // 正在下载的图片，防止重复请求
};

#endif // NETWORKTEXTBROWSER_H