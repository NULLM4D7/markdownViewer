#ifndef NETWORKTEXTBROWSER_H
#define NETWORKTEXTBROWSER_H

#include <QTextBrowser>
#include <QNetworkAccessManager>
#include <QHash>
#include <QSet>
#include <QUrl>

class QNetworkReply;
class QMovie;
class QBuffer;

class NetworkTextBrowser : public QTextBrowser
{
    Q_OBJECT
public:
    explicit NetworkTextBrowser(QWidget *parent = nullptr);
    ~NetworkTextBrowser() override;

    // 补齐所有“只有宽度、没有高度”的图片尺寸。
    // Qt 的 QTextImageHandler 在拿不到图片资源时无法按宽度推算高度，
    // 会把文档总高度算成负数（约 -2^25），导致后续段落全部塌成 0 高度、
    // 整片内容不可见。必须在渲染后、首次布局前调用。
    void ensureImageSizes();

    // 告知哪些图片的高度是预处理阶段临时估算的（按真实图片比例重算）
    void setProvisionalImages(const QSet<QString> &names);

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

    QHash<QUrl, QMovie *> gifMovies;     // GIF 动画对象（url -> movie），本地与远程共用
    QHash<QUrl, QBuffer *> gifBuffers;   // 远程 GIF 的数据缓冲，需与 QMovie 同生命周期
    QSet<QString> provisionalNames;      // 预处理阶段临时估算过高度的图片名（按真实比例重算）

};

#endif // NETWORKTEXTBROWSER_H
