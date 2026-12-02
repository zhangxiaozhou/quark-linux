#pragma once

#include <QByteArray>
#include <QMap>
#include <QObject>
#include <QUrl>

#include <functional>

// curl 传输结果
struct HttpResult {
    int status = 0;
    QByteArray body;
    QList<QByteArray> rawHeaders;   // 每行一个（含重复的 Set-Cookie）
    QString error;
    QByteArray etag;                // 便捷：PUT/HEAD 的 ETag
};

/*
 * 基于 libcurl 的异步 HTTP（工作线程执行，回调投递回对象所在线程）。
 *
 * 为什么不用 QNetworkAccessManager：夸克 WAF 对 drive-pc 的敏感端点做
 * TLS ClientHello 指纹校验，QSslSocket 的指纹被判为非浏览器 → 401 guest；
 * curl 的指纹实测可过（见 ~/quark-re/protocol.md 风险记录）。
 */
class CurlHttp : public QObject {
    Q_OBJECT
public:
    using Headers = QList<QPair<QByteArray, QByteArray>>;
    using DoneCb = std::function<void(const HttpResult &)>;
    using ProgressCb = std::function<void(qint64 done, qint64 total)>;

    explicit CurlHttp(QObject *parent = nullptr);
    ~CurlHttp() override;

    void get(const QUrl &url, const Headers &headers, DoneCb cb);
    // 原始 URL 版本：quark 直链含签名参数，过 QUrl::toString() 会被二次编码破坏，
    // 必须用 fromEncoded 保留原始百分号编码
    void getRaw(const QString &rawUrl, const Headers &headers, DoneCb cb);
    void post(const QUrl &url, const Headers &headers, const QByteArray &body, DoneCb cb);
    // 流式下载到文件（支持进度、可取消）
    void getToFile(const QString &rawUrl, const Headers &headers, const QString &filePath,
                   ProgressCb progress, DoneCb cb);
    void put(const QUrl &url, const Headers &headers, const QByteArray &body,
             ProgressCb progress, DoneCb cb);
    void cancelAll();
};
