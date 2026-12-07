#ifndef NETWORKTEXTBROWSER_H
#define NETWORKTEXTBROWSER_H

#include <QTextBrowser>
#include <QNetworkAccessManager>
#include <QHash>
#include <QSet>
#include <QUrl>

class QNetworkReply;
class QMovie;

class NetworkTextBrowser : public QTextBrowser
{
    Q_OBJECT
public:
    explicit NetworkTextBrowser(QWidget *parent = nullptr);
    ~NetworkTextBrowser() override;

protected:
    QVariant loadResource(int type, const QUrl &name) override;

private slots:
    void onImageLoaded(QNetworkReply *reply);
    void onGifFrameChanged(int frameNumber);

private:
    void clearGifMovies();

    QNetworkAccessManager *networkManager;
    QHash<QUrl, QImage> imageCache;      // 缓存已下载的图片
    QSet<QUrl> pendingRequests;          // 正在下载的图片，防止重复请求

    QHash<QUrl, QMovie *> gifMovies;     // 本地 GIF 的动画对象（url -> movie）
};

#endif // NETWORKTEXTBROWSER_H
