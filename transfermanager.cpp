#include <QStringView>
#include "transfermanager.h"

#include <QCryptographicHash>
#include <QDebug>
#include <QMetaObject>
#include <QPointer>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>

#include <cmath>

using namespace Qt::StringLiterals;

static QString nowHttpDate()
{
    return QLocale::c().toString(QDateTime::currentDateTimeUtc(), u"ddd, dd MMM yyyy HH:mm:ss 'GMT'"_s);
}

TransferManager::TransferManager(QuarkApi *api, QObject *parent)
    : QObject(parent), m_api(api)
{
    connect(&m_speedTimer, &QTimer::timeout, this, &TransferManager::updateSpeed);
    m_speedTimer.start(1000);
}

int rowOf(const QList<TransferItem *> &l, const TransferItem *t)
{
    return int(std::find(l.cbegin(), l.cend(), t) - l.cbegin());
}

void TransferManager::enqueueDownload(const QString &fid, const QString &fileName,
                                      qint64 size, const QString &saveDir)
{
    auto *t = new TransferItem;
    t->kind = TransferItem::Download;
    t->fid = fid;
    t->fileName = fileName;
    t->total = size;
    // 避免重名冲突
    QString base = saveDir + u'/' + fileName;
    QString final_ = base;
    int n = 1;
    while (QFileInfo::exists(final_))
        final_ = base + u" (%1)"_s.arg(++n);
    t->localPath = final_;
    t->state = TransferItem::Queued;
    m_items.append(t);
    emit itemAdded(int(m_items.size()) - 1);
    pump();
}

void TransferManager::enqueueUpload(const QString &localPath, const QString &remoteDir)
{
    auto *t = new TransferItem;
    t->kind = TransferItem::Upload;
    t->fileName = QFileInfo(localPath).fileName();
    t->localPath = localPath;
    t->remoteDir = remoteDir;
    t->total = QFileInfo(localPath).size();
    t->state = TransferItem::Queued;
    m_items.append(t);
    emit itemAdded(int(m_items.size()) - 1);
    pump();
}

void TransferManager::cancel(TransferItem *t)
{
    t->cancelRequested = true;
    t->state = TransferItem::Canceled;
    t->error = u"已取消"_s;
    if (t->kind == TransferItem::Download) {
        QFile::remove(t->localPath + u".part"_s);
        --m_activeDownloads;
    } else {
        --m_activeUploads;
    }
    emit itemChanged(rowOf(m_items, t));
    pump();
}

void TransferManager::remove(TransferItem *t)
{
    if (t->state == TransferItem::Running || t->state == TransferItem::Preparing)
        cancel(t);
    const int row = rowOf(m_items, t);
    if (row >= 0) {
        m_items.removeAt(row);
        delete t;
    }
    // 行号整体变化，简单起见通知刷新全部
    emit itemAdded(-1);
}

void TransferManager::failItem(TransferItem *t, const QString &err)
{
    t->state = TransferItem::Failed;
    t->error = err;
    if (t->kind == TransferItem::Download) --m_activeDownloads; else --m_activeUploads;
    emit itemChanged(rowOf(m_items, t));
    pump();
}

void TransferManager::finishItem(TransferItem *t)
{
    t->state = TransferItem::Done;
    t->done = t->total;
    t->speed.clear();
    if (t->kind == TransferItem::Download) --m_activeDownloads; else --m_activeUploads;
    emit itemChanged(rowOf(m_items, t));
    pump();
}

void TransferManager::pump()
{
    bool anyActive = false;
    for (auto *t : m_items)
        if (t->state == TransferItem::Queued || t->state == TransferItem::Preparing
            || t->state == TransferItem::Running)
            anyActive = true;
    if (!anyActive) emit allTransfersFinished();

    for (auto *t : m_items) {
        if (t->state != TransferItem::Queued) continue;
        if (t->kind == TransferItem::Download && m_activeDownloads < kMaxConcurrentDownloads)
            startDownload(t);
        else if (t->kind == TransferItem::Upload && m_activeUploads < kMaxConcurrentUploads)
            startUpload(t);
    }
}

// ---------------------------------------------------------------- 下载

void TransferManager::startDownload(TransferItem *t)
{
    t->state = TransferItem::Preparing;
    ++m_activeDownloads;
    emit itemChanged(rowOf(m_items, t));

    m_api->fetchDownloadUrl(t->fid, [this, t](bool ok, const QString &url, const QString &err) {
        if (t->cancelRequested) return;
        if (!ok) { failItem(t, err); return; }

        CurlHttp::Headers hdrs;
        hdrs << qMakePair(QByteArray("User-Agent"), m_api->userAgent().toUtf8())
             << qMakePair(QByteArray("Cookie"), m_api->cookieHeader().toUtf8())
             << qMakePair(QByteArray("Referer"), QByteArray("https://pan.quark.cn/"));

        t->state = TransferItem::Running;
        const QString partPath = t->localPath + u".part"_s;
        QPointer<TransferManager> self(this);
        auto progress = [self, t](qint64 done, qint64 total) {
            // 工作线程回调 → 投递回主线程
            QMetaObject::invokeMethod(self, [self, t, done, total]() {
                if (!self || t->cancelRequested) return;
                t->done = done;
                if (total > 0) t->total = total;
                emit self->itemChanged(rowOf(self->m_items, t));
            }, Qt::QueuedConnection);
        };
        m_http.getToFile(url, hdrs, partPath, progress,
                         [this, t, partPath](const HttpResult &r) {
            if (t->cancelRequested) return;
            if (!r.error.isEmpty() || r.status >= 400) {
                QFile::remove(partPath);
                failItem(t, r.error.isEmpty() ? u"HTTP %1"_s.arg(r.status) : r.error);
                return;
            }
            QFile::remove(t->localPath);
            if (!QFile::rename(partPath, t->localPath)) {
                failItem(t, u"保存文件失败"_s);
                return;
            }
            finishItem(t);
        });
    });
}

// ---------------------------------------------------------------- 上传

void TransferManager::startUpload(TransferItem *t)
{
    t->state = TransferItem::Preparing;
    t->hashPhase = true;
    ++m_activeUploads;
    emit itemChanged(rowOf(m_items, t));

    // 流式计算 md5 + sha1
    auto *file = new QFile(t->localPath);
    if (!file->open(QIODevice::ReadOnly)) {
        delete file;
        failItem(t, u"无法读取文件"_s);
        return;
    }
    auto *md5 = new QCryptographicHash(QCryptographicHash::Md5);
    auto *sha1 = new QCryptographicHash(QCryptographicHash::Sha1);
    auto *computed = new qint64(0);   // lambda 内可变
    // 分块读，通过队列回调推进（避免大数据一次读入）
    auto *ioTimer = new QTimer(this);
    ioTimer->setInterval(0);
    connect(ioTimer, &QTimer::timeout, this, [=, this]() {
        constexpr qint64 kChunk = 4 * 1024 * 1024;
        const QByteArray buf = file->read(kChunk);
        if (!buf.isEmpty()) {
            md5->addData(buf);
            sha1->addData(buf);
            *computed += buf.size();
            t->done = *computed;
            emit itemChanged(rowOf(m_items, t));
        }
        if (!file->atEnd()) return;
        ioTimer->stop();
        ioTimer->deleteLater();
        delete computed;
        const QString md5hex = QString::fromLatin1(md5->result().toHex());
        const QString sha1hex = QString::fromLatin1(sha1->result().toHex());
        delete md5; delete sha1; delete file;
        t->hashPhase = false;
        t->done = 0;
        uploadAfterHash(t, md5hex, sha1hex);
    });
    ioTimer->start();
}

void TransferManager::uploadAfterHash(TransferItem *t, const QString &md5hex, const QString &sha1hex)
{
    const qint64 size = t->total;
    const QFileInfo fi(t->localPath);
    const qint64 mtime = fi.lastModified().isValid()
                             ? fi.lastModified().toMSecsSinceEpoch()
                             : QDateTime::currentMSecsSinceEpoch();
    QJsonObject preBody{{u"pdir_fid"_s, t->remoteDir},
                        {u"file_name"_s, t->fileName},
                        {u"file_size"_s, double(size)},
                        {u"size"_s, double(size)},
                        {u"md5"_s, md5hex},
                        {u"sha1"_s, sha1hex},
                        {u"l_created_at"_s, double(mtime)},
                        {u"l_updated_at"_s, double(mtime)},
                        {u"format_type"_s, QuarkApi::formatTypeForFile(t->fileName)}};
    m_api->uploadPre(preBody, [this, t](const ApiResult &r) {
        if (!r.ok) { failItem(t, u"pre: "_s + r.error); return; }
        const QJsonObject d = r.data;
        if (d.value(u"finish"_s).toBool()) {
            t->fid = d.value(u"fid"_s).toString();
            finishItem(t);   // 秒传
            return;
        }
        // 组装分片表（4MB/片，content_md5 用 base64 —— 协议关键点）
        const int partCount = int((t->total + kPartSize - 1) / kPartSize);
        QJsonArray partList;
        QFile hashFile(t->localPath);
        if (!hashFile.open(QIODevice::ReadOnly)) { failItem(t, u"读文件失败"_s); return; }
        for (int i = 0; i < partCount; ++i) {
            const QByteArray buf = hashFile.read(kPartSize);
            partList.append(QJsonObject{
                {u"part_number"_s, i + 1},
                {u"part_size"_s, double(buf.size())},
                {u"content_md5"_s, QString::fromLatin1(
                    QCryptographicHash::hash(buf, QCryptographicHash::Md5).toBase64())},
                {u"content_type"_s, u"application/octet-stream"_s}});
        }
        hashFile.close();

        QJsonObject guBody{{u"task_id"_s, d.value(u"task_id"_s)},
                           {u"bucket"_s, d.value(u"bucket"_s)},
                           {u"obj_key"_s, d.value(u"obj_key"_s)},
                           {u"upload_id"_s, d.value(u"upload_id"_s)},
                           {u"part_info_list"_s, partList}};
        m_api->uploadGetUrls(guBody, [this, t, d](const ApiResult &r2) {
            if (!r2.ok) { failItem(t, u"getUploadUrls: "_s + r2.error); return; }
            const QJsonObject ud = r2.data;
            const QString ossDate = ud.value(u"headers"_s).toObject().value(u"X-Oss-Date"_s).toString();
            // part_number -> url/signature 映射
            QMap<int, QPair<QString, QString>> urlMap;
            QString ossHost;
            for (const auto &v : ud.value(u"upload_urls"_s).toArray()) {
                const QJsonObject uo = v.toObject();
                const QString url = uo.value(u"upload_url"_s).toString();
                const QString sig = uo.value(u"signature_info"_s).toObject().value(u"signature"_s).toString();
                urlMap.insert(int(uo.value(u"part_number"_s).toDouble()), qMakePair(url, sig));
                if (ossHost.isEmpty()) ossHost = QUrl(url).host();
            }
            // 顺序 PUT 各分片
            t->state = TransferItem::Running;
            t->done = 0;
            emit itemChanged(rowOf(m_items, t));

            auto putNext = std::make_shared<std::function<void(int)>>();
            *putNext = [this, t, d, ud, ossDate, urlMap, ossHost, putNext](int partIdx) mutable {
                const int partCount = urlMap.size();
                if (partIdx > partCount) {
                    // 全部分片完成 → complete
                    // 1) 组 XML
                    QString xml = u"<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<CompleteMultipartUpload>\n"_s;
                    for (const auto &pe : std::as_const(t->etags))
                        xml += u"<Part>\n<PartNumber>%1</PartNumber>\n<ETag>%2</ETag>\n</Part>\n"_s
                                   .arg(pe.number).arg(pe.etag);
                    xml += u"</CompleteMultipartUpload>\n";
                    const QByteArray xmlBytes = xml.toUtf8();
                    const QString md5b64 = QString::fromLatin1(
                        QCryptographicHash::hash(xmlBytes, QCryptographicHash::Md5).toBase64());
                    const QString cbB64 = QString::fromLatin1(
                        QJsonDocument(QJsonObject{
                            {u"callbackUrl"_s, d.value(u"callback"_s).toObject().value(u"callbackUrl"_s)},
                            {u"callbackBody"_s, d.value(u"callback"_s).toObject().value(u"callbackBody"_s)}})
                            .toJson(QJsonDocument::Compact)
                            .toBase64());
                    const QString date2 = nowHttpDate();
                    const QString canonical =
                        u"POST\n%1\napplication/xml\n%2\nx-oss-callback:%3\nx-oss-date:%2\n"_s
                            .arg(md5b64, date2, cbB64)
                        + u"x-oss-user-agent:quark-linux/1.0\n/%1/%2?uploadId=%3"_s
                              .arg(d.value(u"bucket"_s).toString(),
                                   d.value(u"obj_key"_s).toString(),
                                   d.value(u"upload_id"_s).toString());
                    m_api->uploadAuth({{u"task_id"_s, d.value(u"task_id"_s)},
                                       {u"auth_info"_s, d.value(u"auth_info"_s)},
                                       {u"auth_meta"_s, canonical}},
                        [this, t, d, ossHost, xmlBytes, md5b64, cbB64, date2](const ApiResult &r3) {
                            if (!r3.ok) { failItem(t, u"auth: "_s + r3.error); return; }
                            // 2) CompleteMultipartUpload 直发 OSS
                            QUrl completeUrl(u"https://%1/%2?uploadId=%3"_s
                                                 .arg(ossHost, d.value(u"obj_key"_s).toString(),
                                                      d.value(u"upload_id"_s).toString()));
                            CurlHttp::Headers ch;
                            ch << qMakePair(QByteArray("User-Agent"), m_api->userAgent().toUtf8())
                               << qMakePair(QByteArray("Content-Type"), QByteArray("application/xml"))
                               << qMakePair(QByteArray("Authorization"),
                                            r3.data.value(u"auth_key"_s).toString().toUtf8())
                               << qMakePair(QByteArray("Content-MD5"), md5b64.toUtf8())
                               << qMakePair(QByteArray("x-oss-callback"), cbB64.toUtf8())
                               << qMakePair(QByteArray("x-oss-date"), date2.toUtf8())
                               << qMakePair(QByteArray("x-oss-user-agent"), QByteArray("quark-linux/1.0"));
                            m_http.post(completeUrl, ch, xmlBytes,
                                [this, t, d](const HttpResult &r) {
                                    if (t->cancelRequested) return;
                                    if (!r.error.isEmpty() || (r.status >= 400 && r.status != 500)) {
                                        failItem(t, u"complete: "_s
                                                 + (r.error.isEmpty()
                                                        ? QString::number(r.status) : r.error));
                                        return;
                                    }
                                    // 3) finish 注册
                                    m_api->uploadFinish({{u"obj_key"_s, d.value(u"obj_key"_s)},
                                                         {u"task_id"_s, d.value(u"task_id"_s)}},
                                        [this, t](const ApiResult &r4) {
                                            if (!r4.ok) { failItem(t, u"finish: "_s + r4.error); return; }
                                            t->fid = r4.data.value(u"fid"_s).toString();
                                            finishItem(t);
                                        });
                                });
                        });
                    return;
                }
                const auto pr = urlMap.value(partIdx);
                QFile f(t->localPath);
                if (!f.open(QIODevice::ReadOnly)) { failItem(t, u"读文件失败"_s); return; }
                f.seek(qint64(partIdx - 1) * kPartSize);
                const QByteArray chunk = f.read(kPartSize);
                const QString pMd5 = QString::fromLatin1(
                    QCryptographicHash::hash(chunk, QCryptographicHash::Md5).toBase64());
                CurlHttp::Headers ph;
                ph << qMakePair(QByteArray("User-Agent"), m_api->userAgent().toUtf8())
                   << qMakePair(QByteArray("Content-Type"), QByteArray("application/octet-stream"))
                   << qMakePair(QByteArray("Authorization"), pr.second.toUtf8())
                   << qMakePair(QByteArray("x-oss-date"), ossDate.toUtf8())
                   << qMakePair(QByteArray("Content-MD5"), pMd5.toUtf8());
                QPointer<TransferManager> self(this);
                auto progress = [self, t, partIdx](qint64 up, qint64) {
                    QMetaObject::invokeMethod(self, [self, t, partIdx, up]() {
                        if (!self || t->cancelRequested) return;
                        t->done = qint64(partIdx - 1) * kPartSize + up;   // 简化：按片推进
                        emit self->itemChanged(rowOf(self->m_items, t));
                    }, Qt::QueuedConnection);
                };
                m_http.put(QUrl(pr.first), ph, chunk, progress,
                    [this, t, partIdx, putNext](const HttpResult &r) {
                        if (t->cancelRequested) return;
                        const QString etag = QString::fromLatin1(r.etag);
                        if (!r.error.isEmpty() || etag.isEmpty()) {
                            failItem(t, u"分片 %1 上传失败: "_s.arg(partIdx)
                                     + (r.error.isEmpty() ? u"HTTP %1"_s.arg(r.status) : r.error));
                            return;
                        }
                        t->etags.append({partIdx, etag});
                        t->done = qint64(partIdx) * kPartSize;
                        emit itemChanged(rowOf(m_items, t));
                        (*putNext)(partIdx + 1);
                    });
            };
            (*putNext)(1);
        });
    });
}

void TransferManager::updateSpeed()
{
    for (int i = 0; i < m_items.size(); ++i) {
        TransferItem *t = m_items[i];
        if (t->state != TransferItem::Running) {
            if (!t->speed.isEmpty()) { t->speed.clear(); emit itemChanged(i); }
            t->lastBytes = 0;
            continue;
        }
        const qint64 delta = t->done - t->lastBytes;
        t->lastBytes = t->done;
        const double bps = double(delta);
        if (bps >= 1) {
            t->speed = bps < 1024 ? QString::number(int(bps)) + u" B/s"_s
                      : bps < 1024 * 1024 ? QString::number(bps / 1024, 'f', 1) + u" KB/s"_s
                                          : QString::number(bps / 1024 / 1024, 'f', 2) + u" MB/s"_s;
            emit itemChanged(i);
        }
    }
}
