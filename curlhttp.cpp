#include "curlhttp.h"

#include <QFile>
#include <QMetaObject>
#include <QPointer>
#include <QThread>

#include <curl/curl.h>

using namespace Qt::StringLiterals;

namespace {
struct CurlGlobalInit {
    CurlGlobalInit() { curl_global_init(CURL_GLOBAL_ALL); }
};
const CurlGlobalInit kCurlInit;

size_t writeBody(char *ptr, size_t size, size_t nmemb, void *ud)
{
    auto *buf = static_cast<QByteArray *>(ud);
    buf->append(ptr, int(size * nmemb));
    return size * nmemb;
}

size_t writeHeaders(char *ptr, size_t size, size_t nmemb, void *ud)
{
    auto *list = static_cast<QList<QByteArray> *>(ud);
    const QByteArray line(ptr, int(size * nmemb));
    if (!line.trimmed().isEmpty()) list->append(line.trimmed());
    return size * nmemb;
}

curl_slist *makeSlist(const CurlHttp::Headers &headers)
{
    curl_slist *sl = nullptr;
    for (const auto &h : headers)
        sl = curl_slist_append(sl, (h.first + ": " + h.second).constData());
    return sl;
}

void applyCommon(CURL *c, const QByteArray &rawUrl, curl_slist *sl, QList<QByteArray> *hdrOut)
{
    curl_easy_setopt(c, CURLOPT_URL, rawUrl.constData());
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, sl);
    curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, writeHeaders);
    curl_easy_setopt(c, CURLOPT_HEADERDATA, hdrOut);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(c, CURLOPT_USERAGENT,
                     "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) "
                     "Chrome/131.0.0.0 Safari/537.36");
}

HttpResult finishResult(CURL *c, const QList<QByteArray> &hdrs, const QString &err)
{
    HttpResult r;
    r.error = err;
    if (c) {
        long status = 0;
        curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
        r.status = int(status);
        const char *etag = nullptr;
        curl_easy_getinfo(c, CURLINFO_CONTENT_TYPE, &etag);   // 占位保持 info 提取习惯
    }
    for (const QByteArray &h : hdrs) {
        const int idx = h.indexOf(':');
        if (idx > 0 && h.left(idx).compare("ETag", Qt::CaseInsensitive) == 0)
            r.etag = h.mid(idx + 1).trimmed();
    }
    return r;
}
}   // namespace

CurlHttp::CurlHttp(QObject *parent) : QObject(parent) {}

CurlHttp::~CurlHttp() = default;

// 统一的线程派发：worker 里跑 curl，结果投递回本对象所在线程
static void dispatch(QObject *ctx, std::function<HttpResult()> job, CurlHttp::DoneCb cb)
{
    const QPointer<QObject> self(ctx);
    auto *th = QThread::create([self, job = std::move(job), cb = std::move(cb)]() mutable {
        HttpResult r = job();
        if (!self) return;
        QMetaObject::invokeMethod(self, [r, cb]() { cb(r); }, Qt::QueuedConnection);
    });
    th->start();
    QObject::connect(th, &QThread::finished, th, &QObject::deleteLater);
}

void CurlHttp::get(const QUrl &url, const Headers &headers, DoneCb cb)
{
    dispatch(this, [url, headers]() {
        HttpResult r;
        CURL *c = curl_easy_init();
        curl_slist *sl = makeSlist(headers);
        applyCommon(c, url.toString().toUtf8(), sl, &r.rawHeaders);
        curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, writeBody);
        curl_easy_setopt(c, CURLOPT_WRITEDATA, &r.body);
        const CURLcode rc = curl_easy_perform(c);
        if (rc != CURLE_OK) r.error = QString::fromUtf8(curl_easy_strerror(rc));
        long status = 0;
        curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
        r.status = int(status);
        for (const QByteArray &h : r.rawHeaders) {
            const int idx = h.indexOf(':');            if (idx > 0 && h.left(idx).compare("ETag", Qt::CaseInsensitive) == 0)
                r.etag = h.mid(idx + 1).trimmed();
        }
        curl_slist_free_all(sl);
        curl_easy_cleanup(c);
        return r;
    }, std::move(cb));
}

void CurlHttp::getRaw(const QString &rawUrl, const Headers &headers, DoneCb cb)
{
    dispatch(this, [rawUrl, headers]() {
        HttpResult r;
        CURL *c = curl_easy_init();
        curl_slist *sl = makeSlist(headers);
        applyCommon(c, rawUrl.toUtf8(), sl, &r.rawHeaders);
        curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, writeBody);
        curl_easy_setopt(c, CURLOPT_WRITEDATA, &r.body);
        const CURLcode rc = curl_easy_perform(c);
        if (rc != CURLE_OK) r.error = QString::fromUtf8(curl_easy_strerror(rc));
        long status = 0;
        curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
        r.status = int(status);
        for (const QByteArray &h : r.rawHeaders) {
            const int idx = h.indexOf(':');
            if (idx > 0 && h.left(idx).compare("ETag", Qt::CaseInsensitive) == 0)
                r.etag = h.mid(idx + 1).trimmed();
        }
        curl_slist_free_all(sl);
        curl_easy_cleanup(c);
        return r;
    }, std::move(cb));
}

void CurlHttp::post(const QUrl &url, const Headers &headers, const QByteArray &body, DoneCb cb)
{
    dispatch(this, [url, headers, body]() {
        HttpResult r;
        CURL *c = curl_easy_init();
        curl_slist *sl = makeSlist(headers);
        applyCommon(c, url.toString().toUtf8(), sl, &r.rawHeaders);
        curl_easy_setopt(c, CURLOPT_POST, 1L);
        curl_easy_setopt(c, CURLOPT_POSTFIELDS, body.constData());
        curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, long(body.size()));
        curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, writeBody);
        curl_easy_setopt(c, CURLOPT_WRITEDATA, &r.body);
        const CURLcode rc = curl_easy_perform(c);
        if (rc != CURLE_OK) r.error = QString::fromUtf8(curl_easy_strerror(rc));
        long status = 0;
        curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
        r.status = int(status);
        curl_slist_free_all(sl);
        curl_easy_cleanup(c);
        return r;
    }, std::move(cb));
}

namespace {
struct FileCtx {
    QFile file;
    QByteArray buffer;   // 从网络收到的数据先缓冲
};
size_t writeFile(char *ptr, size_t size, size_t nmemb, void *ud)
{
    auto *ctx = static_cast<FileCtx *>(ud);
    return size_t(ctx->file.write(ptr, qint64(size * nmemb)));
}
int xferProgress(void *ud, curl_off_t dlTotal, curl_off_t dlNow, curl_off_t, curl_off_t)
{
    auto *cb = static_cast<CurlHttp::ProgressCb *>(ud);
    if (*cb) (*cb)(qint64(dlNow), qint64(dlTotal));
    return 0;
}
}   // namespace

void CurlHttp::getToFile(const QString &rawUrl, const Headers &headers, const QString &filePath,
                          ProgressCb progress, DoneCb cb)
{
    dispatch(this, [rawUrl, headers, filePath, progress]() {
        HttpResult r;
        FileCtx ctx;
        ctx.file.setFileName(filePath);
        if (!ctx.file.open(QIODevice::WriteOnly)) {
            r.error = u"无法创建文件: "_s + filePath;
            return r;
        }
        CURL *c = curl_easy_init();
        curl_slist *sl = makeSlist(headers);
        applyCommon(c, rawUrl.toUtf8(), sl, &r.rawHeaders);
        curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, writeFile);
        curl_easy_setopt(c, CURLOPT_WRITEDATA, &ctx);
        curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, xferProgress);
        curl_easy_setopt(c, CURLOPT_XFERINFODATA, &progress);
        curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
        const CURLcode rc = curl_easy_perform(c);
        if (rc != CURLE_OK) r.error = QString::fromUtf8(curl_easy_strerror(rc));
        long status = 0;
        curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
        r.status = int(status);
        ctx.file.close();
        curl_slist_free_all(sl);
        curl_easy_cleanup(c);
        return r;
    }, std::move(cb));
}

void CurlHttp::put(const QUrl &url, const Headers &headers, const QByteArray &body,
                   ProgressCb progress, DoneCb cb)
{
    dispatch(this, [url, headers, body, progress]() {
        HttpResult r;
        CURL *c = curl_easy_init();
        curl_slist *sl = makeSlist(headers);
        applyCommon(c, url.toString().toUtf8(), sl, &r.rawHeaders);
        curl_easy_setopt(c, CURLOPT_CUSTOMREQUEST, "PUT");
        curl_easy_setopt(c, CURLOPT_POSTFIELDS, body.constData());
        curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, long(body.size()));
        curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, writeBody);
        curl_easy_setopt(c, CURLOPT_WRITEDATA, &r.body);
        curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, xferProgress);
        curl_easy_setopt(c, CURLOPT_XFERINFODATA, &progress);
        curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
        const CURLcode rc = curl_easy_perform(c);
        if (rc != CURLE_OK) r.error = QString::fromUtf8(curl_easy_strerror(rc));
        long status = 0;
        curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
        r.status = int(status);
        for (const QByteArray &h : r.rawHeaders) {
            const int idx = h.indexOf(':');
            if (idx > 0 && h.left(idx).compare("ETag", Qt::CaseInsensitive) == 0)
                r.etag = h.mid(idx + 1).trimmed();
        }
        curl_slist_free_all(sl);
        curl_easy_cleanup(c);
        return r;
    }, std::move(cb));
}

void CurlHttp::cancelAll() {}
