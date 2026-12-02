#pragma once

#include <QFile>
#include <QJsonObject>
#include <QObject>
#include <QTimer>

#include "quarkapi.h"

// 传输项（下载或上传）
struct TransferItem {
    enum Kind { Download, Upload };
    enum State { Queued, Preparing, Running, Done, Failed, Canceled };

    Kind kind = Download;
    State state = Queued;
    QString fid;          // 下载：文件 fid；上传：完成后回填
    QString fileName;
    QString localPath;    // 下载：保存路径；上传：源文件
    QString remoteDir;    // 上传：目标目录 fid
    qint64 total = 0;
    qint64 done = 0;
    QString speed;        // 人读速度
    QString error;
    bool hashPhase = false;   // 上传：正在计算哈希
    bool cancelRequested = false;

    // 内部
    QString etag;         // 上传 PUT 分片的 ETag 累积（每片记录）
    struct PartEtag { int number; QString etag; };
    QList<PartEtag> etags;
    qint64 lastBytes = 0;     // 测速
};

/*
 * 下载：file/download 拿直链 → 带 Cookie 流式落盘
 * 上传：md5/sha1 → pre(秒传判定) → getUploadUrls → PUT 分片
 *       → auth 换 complete 签名 → OSS CompleteMultipartUpload → finish
 */
class TransferManager : public QObject {
    Q_OBJECT
public:
    explicit TransferManager(QuarkApi *api, QObject *parent = nullptr);

    void enqueueDownload(const QString &fid, const QString &fileName, qint64 size,
                         const QString &saveDir);
    void enqueueUpload(const QString &localPath, const QString &remoteDir);

    QList<TransferItem *> items() const { return m_items; }
    void cancel(TransferItem *item);
    void remove(TransferItem *item);

signals:
    void itemAdded(int row);
    void itemChanged(int row);
    void allTransfersFinished();

private:
    void pump();                       // 调度队列
    void startDownload(TransferItem *t);
    void startUpload(TransferItem *t);
    void uploadAfterHash(TransferItem *t, const QString &md5hex, const QString &sha1hex);
    void failItem(TransferItem *t, const QString &err);
    void finishItem(TransferItem *t);
    void updateSpeed();

    QuarkApi *m_api;
    CurlHttp m_http;
    QList<TransferItem *> m_items;
    QTimer m_speedTimer;
    int m_activeDownloads = 0;
    int m_activeUploads = 0;
    static constexpr int kMaxConcurrentDownloads = 3;
    static constexpr int kMaxConcurrentUploads = 2;
    static constexpr qint64 kPartSize = 4 * 1024 * 1024;   // 服务端 metadata.part_size
};
