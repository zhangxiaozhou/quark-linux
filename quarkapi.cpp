#include <QStringView>
#include "quarkapi.h"

#include <QCoreApplication>
#include <QImage>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QTimer>
#include <QUuid>

using namespace Qt::StringLiterals;

static QString sessionFilePath()
{
    const QString base = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    return base + u"/session.json"_s;
}

static const char kDriveHost[] = "https://drive-pc.quark.cn";
static const char kUopHost[] = "https://uop.quark.cn";
static const char kPanHost[] = "https://pan.quark.cn";

// 登录链路诊断日志（追加写 login-debug.log）
static void appendLoginLog(const QString &tag, const QByteArray &body,
                           const QList<QByteArray> &headers)
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    QFile log(dir + u"/login-debug.log"_s);
    if (!log.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) return;
    QTextStream s(&log);
    s << u"\n=== "_s << tag << u' ' << QDateTime::currentDateTime().toString(Qt::ISODate)
      << u" ===\n"_s
      << u"body: "_s << QString::fromUtf8(body) << u"\n"_s;
    for (const QByteArray &h : headers)
        s << u"hdr: "_s << QString::fromLatin1(h) << u"\n"_s;
    s << u"=== 结束 ===\n"_s;
}
static const char kClientId[] = "532";

QuarkApi::QuarkApi(QObject *parent) : QObject(parent) {}

// ---------------------------------------------------------------- 会话

QString QuarkApi::cookieHeader() const
{
    QString h;
    for (const auto &c : m_cookies) {
        if (!h.isEmpty()) h += u"; ";
        h += c.name() + u'=' + c.value();
    }
    return h;
}

bool QuarkApi::loadSession()
{
    m_cookies.clear();
    QFile f(sessionFilePath());
    if (!f.open(QIODevice::ReadOnly)) return false;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject()) return false;
    const auto arr = doc.object().value(u"cookies"_s).toArray();
    for (const auto &v : arr) {
        const QJsonObject o = v.toObject();
        QNetworkCookie c(o.value(u"name"_s).toString().toUtf8(),
                         o.value(u"value"_s).toString().toUtf8());
        c.setDomain(o.value(u"domain"_s).toString());
        c.setPath(u"/"_s);
        m_cookies.append(c);
    }
    // 至少要有登录态主 Cookie
    const bool hasPus = std::any_of(m_cookies.cbegin(), m_cookies.cend(),
                                    [](const auto &c) { return c.name() == "__pus" || c.name() == "__puus"; });
    return hasPus;
}

bool QuarkApi::hasSession() const { return !m_cookies.isEmpty(); }

void QuarkApi::loadCookies(const QList<QNetworkCookie> &cookies)
{
    m_cookies = cookies;
    saveSession();
}

void QuarkApi::saveSession() const
{
    saveSessionTo(sessionFilePath());
}

void QuarkApi::saveSessionTo(const QString &path) const
{
    QJsonArray arr;
    for (const auto &c : m_cookies)
        arr.append(QJsonObject{{u"name"_s, QString::fromLatin1(c.name())},
                               {u"value"_s, QString::fromLatin1(c.value())},
                               {u"domain"_s, c.domain()}});
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        f.write(QJsonDocument(QJsonObject{{u"cookies"_s, arr}}).toJson());
}

QStringList QuarkApi::cookieNames() const
{
    QStringList out;
    for (const auto &c : m_cookies)
        out << QString::fromLatin1(c.name());
    return out;
}

void QuarkApi::clearSession()
{
    m_cookies.clear();
    QFile::remove(sessionFilePath());
}

// ---------------------------------------------------------------- 请求底层

QUrl QuarkApi::buildUrl(Host hostKind, const QString &path, const QUrlQuery &query) const
{
    QString base = hostKind == DriveHost ? QLatin1String(kDriveHost)
                 : hostKind == UopHost ? QLatin1String(kUopHost)
                                       : QLatin1String(kPanHost);
    // 调试用：QUARK_API_BASE=http://127.0.0.1:8899 可把 drive 请求指到本地抓包
    if (hostKind == DriveHost && qEnvironmentVariableIsSet("QUARK_API_BASE"))
        base = qEnvironmentVariable("QUARK_API_BASE");
    QUrl url(base + path);
    QUrlQuery q = query;
    if (hostKind == DriveHost) {
        q.addQueryItem(u"pr"_s, u"ucpro"_s);
        q.addQueryItem(u"fr"_s, u"pc"_s);
    }
    url.setQuery(q);
    return url;
}

CurlHttp::Headers QuarkApi::browserHeaders(bool post) const
{
    CurlHttp::Headers h;
    h << qMakePair(QByteArray("User-Agent"), m_userAgent.toUtf8())
      << qMakePair(QByteArray("Accept"), QByteArray("application/json, text/plain, */*"))
      << qMakePair(QByteArray("Referer"), QByteArray("https://pan.quark.cn/"))
      << qMakePair(QByteArray("Origin"), QByteArray("https://pan.quark.cn"))
      << qMakePair(QByteArray("sec-ch-ua"),
                   QByteArray("\"Chromium\";v=\"131\", \"Not.A/Brand\";v=\"24\", \"Google Chrome\";v=\"131\""))
      << qMakePair(QByteArray("sec-ch-ua-mobile"), QByteArray("?0"))
      << qMakePair(QByteArray("sec-ch-ua-platform"), QByteArray("\"Linux\""))
      << qMakePair(QByteArray("Sec-Fetch-Dest"), QByteArray("empty"))
      << qMakePair(QByteArray("Sec-Fetch-Mode"), QByteArray("cors"))
      << qMakePair(QByteArray("Sec-Fetch-Site"), QByteArray("same-site"));
    if (post)
        h << qMakePair(QByteArray("Content-Type"), QByteArray("application/json"));
    if (!m_cookies.isEmpty())
        h << qMakePair(QByteArray("Cookie"), cookieHeader().toUtf8());
    return h;
}

void QuarkApi::parseAndDispatch(const HttpResult &r, Callback cb)
{
    // 每个响应都可能轮转 __puus（Set-Cookie），必须滚动更新否则后续请求 401 guest
    harvestCookies(r.rawHeaders);
    ApiResult res;
    const QByteArray raw = r.body;
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(raw, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        res.error = u"响应解析失败: "_s + QString::fromUtf8(raw.left(200));
        cb(res);
        return;
    }
    const QJsonObject o = doc.object();
    const int status = int(o.value(u"status"_s).toDouble());
    res.code = int(o.value(u"code"_s).toDouble());
    const QJsonValue dataVal = o.value(u"data"_s);
    if (dataVal.isObject()) res.data = dataVal.toObject();
    else if (dataVal.isArray()) res.dataArray = dataVal.toArray();
    const QString msg = o.value(u"message"_s).toString();

    const bool okStatus = (status == 200) || (status == 2000000);
    if (r.error.isEmpty() && okStatus && (res.code == 0 || status == 2000000)) {
        res.ok = true;
    } else {
        res.error = msg.isEmpty() ? (r.error.isEmpty() ? u"HTTP %1"_s.arg(r.status) : r.error) : msg;
        // 未登录：HTTP 401 或业务码 31001
        if (r.status == 401 || res.code == 31001)
            emit sessionExpired();
    }
    cb(res);
}

void QuarkApi::send(Host host, const QString &path, const QUrlQuery &query,
                    const QJsonObject &body, Callback cb)
{
    const QUrl url = buildUrl(host, path, query);
    const CurlHttp::Headers hdrs = browserHeaders(!body.isEmpty());
    const QByteArray payload = body.isEmpty()
        ? QByteArray() : QJsonDocument(body).toJson(QJsonDocument::Compact);
    if (body.isEmpty())
        m_http.get(url, hdrs, [this, cb](const HttpResult &r) { parseAndDispatch(r, cb); });
    else
        m_http.post(url, hdrs, payload,
                    [this, cb](const HttpResult &r) { parseAndDispatch(r, cb); });
}

void QuarkApi::harvestCookies(const QList<QByteArray> &rawHeaders)
{
    bool changed = false;
    for (const QByteArray &h : rawHeaders) {
        const int idx = h.indexOf(':');
        if (idx <= 0 || h.left(idx).compare("Set-Cookie", Qt::CaseInsensitive) != 0)
            continue;
        const QByteArray cookieLine = h.mid(idx + 1).trimmed();
        const QByteArray nameValue = cookieLine.left(cookieLine.indexOf(';'));
        const int eq = nameValue.indexOf('=');
        if (eq <= 0) continue;
        QNetworkCookie c(nameValue.left(eq).trimmed(), nameValue.mid(eq + 1).trimmed());
        c.setDomain(u".quark.cn"_s);
        c.setPath(u"/"_s);
        auto it = std::find_if(m_cookies.begin(), m_cookies.end(),
                               [&c](const QNetworkCookie &x) { return x.name() == c.name(); });
        if (it != m_cookies.end()) {
            if (it->value() != c.value()) { *it = c; changed = true; }
        } else {
            m_cookies.append(c);
            changed = true;
        }
    }
    if (changed) {
        // 轮转后的 Cookie 落盘（去抖：30s 内多次轮转只存一次）
        if (!m_saveTimer) {
            m_saveTimer = new QTimer(this);
            m_saveTimer->setSingleShot(true);
            m_saveTimer->setInterval(30000);
            connect(m_saveTimer, &QTimer::timeout, this, [this]() { saveSession(); });
        }
        m_saveTimer->start();
    }
}

// ---------------------------------------------------------------- 登录

void QuarkApi::requestQrToken(std::function<void(bool, const QString &)> cb)
{
    m_loginRequestId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QUrlQuery q;
    q.addQueryItem(u"client_id"_s, QLatin1String(kClientId));
    q.addQueryItem(u"v"_s, u"1.2"_s);
    q.addQueryItem(u"request_id"_s, m_loginRequestId);
    send(UopHost, u"/cas/ajax/getTokenForQrcodeLogin"_s, q, {},
         [cb](const ApiResult &r) {
             // data: {members:{token}} — 兼容几种形态
             QString token = r.data.value(u"members"_s).toObject().value(u"token"_s).toString();
             if (token.isEmpty()) token = r.data.value(u"token"_s).toString();
             cb(!token.isEmpty() && r.ok, token.isEmpty() ? r.error : token);
         });
}

// st 兑换登录态：响应 Set-Cookie(__pus/__puus/__kp/…)，harvest 后持久化
void QuarkApi::exchangeServiceTicket(const QString &ticket,
                                     std::function<void(bool, const QString &)> cb)
{
    // 2026-12-04 抓官方 JS 实测：兑换 st 的正确端点是 /account/info?st=&lw=scan
    // （旧代码误用 /account/usercode?st=，那是"取 code"接口，故报 GET_SERVICE_CODE_ERROR）。
    // 该步只依赖 ctoken cookie（先 GET pan 首页暖身收割）+ 浏览器 UA/Referer，无需反爬 JS cookie。
    m_http.get(buildUrl(PanHost, u"/"_s, {}), browserHeaders(false),
               [this, ticket, cb](const HttpResult &warm) {
                   harvestCookies(warm.rawHeaders);   // 拿 ctoken
                   QUrlQuery q;
                   q.addQueryItem(u"st"_s, ticket);
                   q.addQueryItem(u"lw"_s, u"scan"_s);
                   m_http.get(buildUrl(PanHost, u"/account/info"_s, q), browserHeaders(false),
                              [this, cb](const HttpResult &r) {
                                  harvestCookies(r.rawHeaders);
                                  appendLoginLog(u"st 兑换响应"_s, r.body, r.rawHeaders);
                                  QJsonParseError err{};
                                  const QJsonDocument doc = QJsonDocument::fromJson(r.body, &err);
                                  if (err.error != QJsonParseError::NoError || !doc.isObject()) {
                                      cb(false, u"兑换响应解析失败"_s);
                                      return;
                                  }
                                  const QJsonObject o = doc.object();
                                  if (o.value(u"success"_s).toBool()) {
                                      saveSession();
                                      cb(true, QString());
                                  } else {
                                      cb(false, o.value(u"msg"_s).toString());
                                  }
                              });
               });
}

void QuarkApi::fetchAccountInfo(std::function<void(bool, const QString &, const QString &)> cb)
{
    m_http.get(buildUrl(PanHost, u"/account/info"_s, {}), browserHeaders(false),
               [this, cb](const HttpResult &r) {
                   harvestCookies(r.rawHeaders);
                   QJsonParseError err{};
                   const QJsonDocument doc = QJsonDocument::fromJson(r.body, &err);
                   const QJsonObject data = doc.object().value(u"data"_s).toObject();
                   QString name = data.value(u"nickname"_s).toString();
                   if (name.isEmpty())
                       name = data.value(u"mobilekps"_s).toString();   // 脱敏手机号兜底
                   cb(r.status == 200 && !name.isEmpty(), name,
                      data.value(u"avatarUri"_s).toString());
               });
}

void QuarkApi::pollQrStatus(const QString &token,
                            std::function<void(int, const QString &)> cb)
{    QUrlQuery q;
    q.addQueryItem(u"client_id"_s, QLatin1String(kClientId));
    q.addQueryItem(u"v"_s, u"1.2"_s);
    q.addQueryItem(u"request_id"_s, m_loginRequestId);
    q.addQueryItem(u"token"_s, token);
    m_http.get(buildUrl(UopHost, u"/cas/ajax/getServiceTicketByQrcodeToken"_s, q),
               browserHeaders(false),
               [this, cb](const HttpResult &r) {
                   harvestCookies(r.rawHeaders);
                   QJsonParseError err{};
                   const QJsonDocument doc = QJsonDocument::fromJson(r.body, &err);
                   if (err.error != QJsonParseError::NoError || !doc.isObject()) {
                       cb(2, u"响应异常: "_s + QString::fromUtf8(r.body.left(120)));
                       return;
                   }
                   const QJsonObject o = doc.object();
                   const int status = int(o.value(u"status"_s).toDouble());
                   if (status == 2000000) {
                       // 2026-12-02 实测：成功响应只给 service_ticket（不再直接 Set-Cookie 登录态），
                       // 需到 pan.quark.cn/account/usercode 兑换（流程挖自 pan.quark.cn 登录页 JS）
                       appendLoginLog(u"扫码成功响应"_s, r.body, r.rawHeaders);
                       const QString st = o.value(u"data"_s).toObject().value(u"members"_s)
                                             .toObject().value(u"service_ticket"_s).toString();
                       if (st.isEmpty()) {
                           cb(2, u"响应缺少 service_ticket"_s);
                           return;
                       }
                       exchangeServiceTicket(st, [cb](bool ok, const QString &err) {
                           cb(ok ? 1 : 2, ok ? QString() : u"登录态兑换失败："_s + err);
                       });
                   } else if (status == 50004001) {
                       cb(0, QString());    // 等待扫码
                   } else if (status == 50004002) {
                       cb(0, u"已扫码，请在手机上确认"_s);
                   } else {
                       cb(2, o.value(u"message"_s).toString());
                   }
               });
}

// ---------------------------------------------------------------- 网盘

void QuarkApi::searchFiles(const QString &query, int page, int size,
                           std::function<void(bool, const QJsonArray &, qint64, const QString &)> cb)
{
    QUrlQuery q;
    q.addQueryItem(u"q"_s, query);
    q.addQueryItem(u"_page"_s, QString::number(page));
    q.addQueryItem(u"_size"_s, QString::number(size));
    send(DriveHost, u"/1/clouddrive/file/search"_s, q, {},
         [cb](const ApiResult &r) {
             if (!r.ok) { cb(false, {}, 0, r.error); return; }
             cb(true, r.data.value(u"list"_s).toArray(),
                qint64(r.data.value(u"_total"_s).toDouble()), QString());
         });
}

void QuarkApi::fetchMember(Callback cb)
{
    QUrlQuery q;
    q.addQueryItem(u"fetch_subscribe"_s, u"true"_s);
    q.addQueryItem(u"_ch"_s, u"home"_s);
    send(DriveHost, u"/1/clouddrive/member"_s, q, {}, std::move(cb));
}

void QuarkApi::fetchFileList(const QString &pdirFid,
                             std::function<void(bool, const QJsonArray &, const QString &)> cb,
                             const QString &sort)
{
    constexpr int kPageSize = 50;
    constexpr int kMaxPages = 200;
    auto *acc = new QJsonArray;                       // 累积结果
    int page = 1;
    auto next = std::make_shared<std::function<void()>>();
    *next = [this, pdirFid, cb, acc, page, next, sort]() mutable {
        QUrlQuery q;
        q.addQueryItem(u"pdir_fid"_s, pdirFid);
        q.addQueryItem(u"_page"_s, QString::number(page));
        q.addQueryItem(u"_size"_s, QString::number(kPageSize));
        q.addQueryItem(u"_fetch_total"_s, u"1"_s);
        q.addQueryItem(u"_sort"_s, sort);
        send(DriveHost, u"/1/clouddrive/file/sort"_s, q, {},
             [cb, acc, page, next](const ApiResult &r) mutable {
                 if (!r.ok) {
                     cb(false, *acc, r.error);
                     delete acc;
                     return;
                 }
                 const QJsonArray list = r.data.value(u"list"_s).toArray();
                 for (const auto &v : list) acc->append(v);
                 if (list.size() < kPageSize || page >= kMaxPages) {
                     cb(true, *acc, QString());
                     delete acc;
                 } else {
                     // tq_gap=500：翻页间稍作停顿，拟人化限速
                     QTimer::singleShot(350, [next]() { (*next)(); });
                 }
             });
    };
    (*next)();
}

// 最近文件：官方 /behavior/recent/list 返回分组（播放/查看/转存…），
// 每组 files[] 是完整文件对象（含 fid/thumbnail/pdir_fid），拍平去重后复用文件列表 UI
void QuarkApi::fetchRecentFiles(int size,
                                std::function<void(bool, const QJsonArray &, const QString &)> cb)
{
    QJsonObject body{{u"item_size"_s, size},
                     {u"fetch_content_tag"_s, 1},
                     {u"fetch_pdir_name"_s, 1}};
    send(DriveHost, u"/1/clouddrive/behavior/recent/list"_s, {}, body,
         [cb](const ApiResult &r) {
             if (!r.ok) { cb(false, {}, r.error); return; }
             QJsonArray out;
             QStringList seen;
             for (const auto &gv : r.data.value(u"list"_s).toArray()) {
                 for (const auto &fv : gv.toObject().value(u"files"_s).toArray()) {
                     const QJsonObject o = fv.toObject();
                     const QString fid = o.value(u"fid"_s).toString();
                     if (fid.isEmpty() || seen.contains(fid)) continue;
                     seen << fid;
                     out.append(o);
                 }
             }
             cb(true, out, QString());
         });
}

void QuarkApi::fetchDownloadUrl(const QString &fid,
                                std::function<void(bool, const QString &, const QString &)> cb)
{
    send(DriveHost, u"/1/clouddrive/file/download"_s, {},
         QJsonObject{{u"fids"_s, QJsonArray{fid}}},
         [cb](const ApiResult &r) {
             if (!r.ok) { cb(false, QString(), r.error); return; }
             QString url = r.data.value(u"download_url"_s).toString();
             if (url.isEmpty() && !r.dataArray.isEmpty())
                 url = r.dataArray.first().toObject().value(u"download_url"_s).toString();
             if (url.isEmpty()) { cb(false, QString(), u"未获取到下载直链"_s); return; }
             cb(true, url, QString());
         });
}

void QuarkApi::downloadToFile(const QString &fid, const QString &filePath,
                              std::function<void(bool, const QString &)> cb)
{
    fetchDownloadUrl(fid, [this, filePath, cb](bool ok, const QString &url, const QString &err) {
        if (!ok) { cb(false, err); return; }
        CurlHttp::Headers hdrs;
        hdrs << qMakePair(QByteArray("User-Agent"), m_userAgent.toUtf8())
             << qMakePair(QByteArray("Cookie"), cookieHeader().toUtf8())
             << qMakePair(QByteArray("Referer"), QByteArray("https://pan.quark.cn/"));
        m_http.getToFile(url, hdrs, filePath, {},
                         [cb](const HttpResult &r) {
                             const bool ok = r.error.isEmpty() && r.status == 200;
                             cb(ok, ok ? QString()
                                       : (r.error.isEmpty() ? u"HTTP %1"_s.arg(r.status) : r.error));
                         });
    });
}

void QuarkApi::downloadImage(const QString &url, std::function<void(const QImage &)> cb)
{
    // 下载直链 CDN 校验登录 Cookie（同视频/缩略图 CDN），必须带上
    CurlHttp::Headers hdrs;
    hdrs << qMakePair(QByteArray("User-Agent"), m_userAgent.toUtf8())
      << qMakePair(QByteArray("Cookie"), cookieHeader().toUtf8())
      << qMakePair(QByteArray("Referer"), QByteArray("https://pan.quark.cn/"));
    m_http.getRaw(url, hdrs, [cb](const HttpResult &r) {
        qWarning() << "[dlimg] status:" << r.status << "bytes:" << r.body.size()
                   << "err:" << r.error;
        QImage img;
        if (r.status == 200)
            img.loadFromData(r.body);
        cb(img);
    });
}

// 缩略图：两跳——drive-pc 返回 302 到 CDN，CDN 校验登录 Cookie（同视频 CDN）。
// curl 已设跟随重定向，Cookie 头全程携带
void QuarkApi::fetchDocPreviewPages(const QString &fid,
    std::function<void(bool, const QJsonArray &, const QString &, const QString &)> cb)
{
    send(DriveHost, u"/1/clouddrive/doc/preview_image"_s, {},
         QJsonObject{{u"fid"_s, fid}},
         [cb](const ApiResult &r) {
             if (!r.ok) { cb(false, {}, {}, r.error); return; }
             cb(true, r.data.value(u"page_images"_s).toArray(),
                r.data.value(u"trans_status"_s).toString(), QString());
         });
}

void QuarkApi::fetchThumbnail(const QString &fid, const QString &kind,
                              std::function<void(const QImage &)> cb)
{
    const QString path = (kind == u"video"_s)
        ? u"/1/clouddrive/file/video/thumbnail"_s
        : u"/1/clouddrive/file/thumbnail"_s;
    QUrlQuery q;
    q.addQueryItem(u"fid"_s, fid);
    q.addQueryItem(u"size"_s, u"160"_s);
    CurlHttp::Headers hdrs;
    hdrs << qMakePair(QByteArray("User-Agent"), m_userAgent.toUtf8())
      << qMakePair(QByteArray("Cookie"), cookieHeader().toUtf8())
      << qMakePair(QByteArray("Referer"), QByteArray("https://pan.quark.cn/"));
    m_http.get(buildUrl(DriveHost, path, q), hdrs, [cb](const HttpResult &r) {
        QImage img;
        if (r.status == 200)
            img.loadFromData(r.body);
        cb(img);
    });
}

void QuarkApi::createFolder(const QString &pdirFid, const QString &name, Callback cb)
{
    send(DriveHost, u"/1/clouddrive/file"_s, {},
         QJsonObject{{u"pdir_fid"_s, pdirFid},
                     {u"file_name"_s, name},
                     {u"dir_path"_s, u""_s},
                     {u"dir_init_lock"_s, false}},
         std::move(cb));
}

void QuarkApi::renameFile(const QString &fid, const QString &newName, Callback cb)
{
    send(DriveHost, u"/1/clouddrive/file/rename"_s, {},
         QJsonObject{{u"fid"_s, fid}, {u"file_name"_s, newName}}, std::move(cb));
}

void QuarkApi::deleteFiles(const QStringList &fids, Callback cb)
{
    QJsonArray arr;
    for (const auto &f : fids) arr.append(f);
    send(DriveHost, u"/1/clouddrive/file/delete"_s, {},
         QJsonObject{{u"action_type"_s, 1}, {u"task_flag"_s, 0}, {u"filelist"_s, arr}},
         std::move(cb));
}

void QuarkApi::fetchTask(const QString &taskId, Callback cb)
{
    QUrlQuery q;
    q.addQueryItem(u"task_id"_s, taskId);
    q.addQueryItem(u"retry_count"_s, u"3"_s);
    send(DriveHost, u"/1/clouddrive/task"_s, q, {}, std::move(cb));
}

void QuarkApi::moveFiles(const QStringList &fids, const QString &toPdirFid, Callback cb)
{
    QJsonArray arr;
    for (const QString &f : fids) arr.append(f);
    send(DriveHost, u"/1/clouddrive/file/move"_s, {},
         QJsonObject{{u"action_type"_s, 1},
                     {u"filelist"_s, arr},
                     {u"to_pdir_fid"_s, toPdirFid},
                     {u"exclude_fids"_s, QJsonArray()}},
         std::move(cb));
}

void QuarkApi::copyFiles(const QStringList &fids, const QString &toPdirFid, Callback cb)
{
    QJsonArray arr;
    for (const QString &f : fids) arr.append(f);
    send(DriveHost, u"/1/clouddrive/file/copy"_s, {},
         QJsonObject{{u"action_type"_s, 1},
                     {u"filelist"_s, arr},
                     {u"to_pdir_fid"_s, toPdirFid},
                     {u"exclude_fids"_s, QJsonArray()}},
         std::move(cb));
}

// ---------------------------------------------------------------- 回收站

void QuarkApi::fetchRecycleList(int page, int size,
                                std::function<void(bool, const QJsonArray &, qint64, const QString &)> cb)
{
    QUrlQuery q;
    q.addQueryItem(u"_page"_s, QString::number(page));
    q.addQueryItem(u"_size"_s, QString::number(size));
    q.addQueryItem(u"_fetch_total"_s, u"1"_s);
    send(DriveHost, u"/1/clouddrive/file/recycle/list"_s, q, {},
         [cb](const ApiResult &r) {
             if (!r.ok) { cb(false, {}, 0, r.error); return; }
             cb(true, r.data.value(u"list"_s).toArray(),
                qint64(r.data.value(u"total"_s).toDouble()), QString());
         });
}

// recover/remove 同构：select_mode=1 按列表；实测端点存在（假 id 返回参数错误而非 404）
void QuarkApi::recycleOpBody(const QString &op, const QJsonObject &body, Callback cb)
{
    send(DriveHost, u"/1/clouddrive/file/recycle/"_s + op, {}, body, std::move(cb));
}

void QuarkApi::recycleOpRaw(const QString &op, int selectMode, const QStringList &filelist,
                            const QStringList &exclude, Callback cb)
{
    QJsonArray fl, ex;
    for (const QString &s : filelist) fl.append(s);
    for (const QString &s : exclude) ex.append(s);
    send(DriveHost, u"/1/clouddrive/file/recycle/"_s + op, {},
         QJsonObject{{u"select_mode"_s, selectMode},
                     {u"filelist"_s, fl},
                     {u"exclude_fids"_s, ex}},
         std::move(cb));
}

// 生产参数（官方客户端 app.asar 源码证明 + --recycle-probe 活体回归）：
// select_mode=2 + record_list(record_id) = 按选中；recover 带 lock_concurr_op=1
void QuarkApi::recycleRecover(const QStringList &recordIds, Callback cb)
{
    QJsonArray rl;
    for (const QString &s : recordIds) rl.append(s);
    recycleOpBody(u"recover"_s,
                  QJsonObject{{u"select_mode"_s, 2},
                              {u"record_list"_s, rl},
                              {u"lock_concurr_op"_s, 1}},
                  std::move(cb));
}

void QuarkApi::recycleRemove(const QStringList &recordIds, Callback cb)
{
    QJsonArray rl;
    for (const QString &s : recordIds) rl.append(s);
    recycleOpBody(u"remove"_s,
                  QJsonObject{{u"select_mode"_s, 2}, {u"record_list"_s, rl}},
                  std::move(cb));
}

void QuarkApi::recycleClearAll(Callback cb)
{
    recycleOpBody(u"remove"_s, QJsonObject{{u"select_mode"_s, 1}}, std::move(cb));
}

// ---------------------------------------------------------------- 分享

void QuarkApi::createShare(const QStringList &fids, const QString &title, int expiredType,
                           const QString &passcode, Callback cb)
{
    QJsonArray fl;
    for (const QString &f : fids) fl.append(f);
    QJsonObject body{{u"fid_list"_s, fl},
                     {u"title"_s, title},
                     {u"url_type"_s, 1},
                     {u"expired_type"_s, expiredType}};
    if (!passcode.isEmpty()) body[u"passcode"_s] = passcode;
    send(DriveHost, u"/1/clouddrive/share"_s, {}, body, std::move(cb));
}

void QuarkApi::myShares(int page, int size, Callback cb)
{
    QUrlQuery q;
    q.addQueryItem(u"_page"_s, QString::number(page));
    q.addQueryItem(u"_size"_s, QString::number(size));
    q.addQueryItem(u"_fetch_total"_s, u"1"_s);
    send(DriveHost, u"/1/clouddrive/share/mypage/detail"_s, q, {}, std::move(cb));
}

void QuarkApi::cancelShare(const QStringList &shareIds, Callback cb)
{
    QJsonArray arr;
    for (const QString &s : shareIds) arr.append(s);
    send(DriveHost, u"/1/clouddrive/share/delete"_s, {},
         QJsonObject{{u"share_ids"_s, arr}}, std::move(cb));
}

void QuarkApi::shareToken(const QString &pwdId, const QString &passcode, Callback cb)
{
    send(DriveHost, u"/1/clouddrive/share/sharepage/token"_s, {},
         QJsonObject{{u"pwd_id"_s, pwdId}, {u"passcode"_s, passcode}}, std::move(cb));
}

void QuarkApi::shareDetail(const QString &pwdId, const QString &stoken, int page, int size, Callback cb)
{
    // stoken 含 + / = ，QUrlQuery 不会完全编码（+ 被服务端当空格→"非法token"），
    // 必须 toPercentEncoding 后手动拼 query
    QUrl url(buildUrl(DriveHost, u"/1/clouddrive/share/sharepage/detail"_s, {}));
    url.setQuery(u"pr=ucpro&fr=pc&pwd_id=%1&_page=%2&_size=%3&_fetch_total=1&stoken=%4"_s
                     .arg(pwdId).arg(page).arg(size)
                     .arg(QString::fromUtf8(QUrl::toPercentEncoding(stoken))));
    m_http.get(url, browserHeaders(false), [this, cb](const HttpResult &r) {
        harvestCookies(r.rawHeaders);
        ApiResult res;
        res.ok = r.status == 200;
        const auto o = QJsonDocument::fromJson(r.body).object();
        res.code = o.value(u"code"_s).toInt();
        res.data = o.value(u"data"_s).toObject();
        res.dataArray = o.value(u"data"_s).toArray();
        if (!res.ok) res.error = o.value(u"message"_s).toString();
        cb(res);
    });
}

void QuarkApi::shareSave(const QString &pwdId, const QString &stoken, const QStringList &fidList,
                         const QStringList &fidTokenList, const QString &toPdirFid, Callback cb)
{
    QJsonArray fl, ftl;
    for (const QString &f : fidList) fl.append(f);
    for (const QString &t : fidTokenList) ftl.append(t);
    send(DriveHost, u"/1/clouddrive/share/sharepage/save"_s, {},
         QJsonObject{{u"pwd_id"_s, pwdId},
                     {u"stoken"_s, stoken},
                     {u"fid_list"_s, fl},
                     {u"fid_token_list"_s, ftl},
                     {u"to_pdir_fid"_s, toPdirFid}},
         std::move(cb));
}

void QuarkApi::fetchPlayInfo(const QString &fid,
                             std::function<void(bool, const QJsonObject &, const QString &)> cb)
{
    send(DriveHost, u"/1/clouddrive/file/v2/play"_s, {},
         QJsonObject{{u"fid"_s, fid}},
         [cb](const ApiResult &r) {
             if (!r.ok) { cb(false, QJsonObject(), r.error); return; }
             if (!r.data.contains(u"video_list"_s)) {
                 cb(false, QJsonObject(), u"该文件暂无可播放的视频流"_s);
                 return;
             }
             cb(true, r.data, QString());
         });
}

void QuarkApi::uploadPre(const QJsonObject &body, Callback cb)
{
    send(DriveHost, u"/1/clouddrive/file/upload/pre"_s, {}, body, std::move(cb));
}

void QuarkApi::uploadGetUrls(const QJsonObject &body, Callback cb)
{
    send(DriveHost, u"/1/clouddrive/file/upload/getUploadUrls"_s, {}, body, std::move(cb));
}

void QuarkApi::uploadAuth(const QJsonObject &body, Callback cb)
{
    send(DriveHost, u"/1/clouddrive/file/upload/auth"_s, {}, body, std::move(cb));
}

void QuarkApi::uploadFinish(const QJsonObject &body, Callback cb)
{
    send(DriveHost, u"/1/clouddrive/file/upload/finish"_s, {}, body, std::move(cb));
}

// ---------------------------------------------------------------- 工具

QString QuarkApi::formatTypeForFile(const QString &fileName)
{
    static const QHash<QString, QString> kMap = {
        // video
        {u"mp4"_s, u"video"_s}, {u"mkv"_s, u"video"_s}, {u"avi"_s, u"video"_s},
        {u"mov"_s, u"video"_s}, {u"flv"_s, u"video"_s}, {u"ts"_s, u"video"_s},
        {u"webm"_s, u"video"_s}, {u"m4v"_s, u"video"_s}, {u"wmv"_s, u"video"_s},
        {u"rmvb"_s, u"video"_s}, {u"3gp"_s, u"video"_s},
        // audio
        {u"mp3"_s, u"audio"_s}, {u"flac"_s, u"audio"_s}, {u"wav"_s, u"audio"_s},
        {u"ape"_s, u"audio  看I"_s}, {u"m4a"_s, u"audio"_s}, {u"aac"_s, u"audio"_s},
        {u"ogg"_s, u"audio"_s}, {u"wma"_s, u"audio"_s},
        // image
        {u"jpg"_s, u"image"_s}, {u"jpeg"_s, u"image"_s}, {u"png"_s, u"image"_s},
        {u"gif"_s, u"image"_s}, {u"bmp"_s, u"image"_s}, {u"webp"_s, u"image"_s},
        {u"heic"_s, u"image"_s}, {u"svg"_s, u"image"_s}, {u"tiff"_s, u"image"_s},
        // document
        {u"pdf"_s, u"document"_s}, {u"doc"_s, u"document"_s}, {u"docx"_s, u"document"_s},
        {u"ppt"_s, u"document"_s}, {u"pptx"_s, u"document"_s}, {u"xls"_s, u"document"_s},
        {u"xlsx"_s, u"document"_s}, {u"txt"_s, u"document"_s}, {u"md"_s, u"document"_s},
        {u"epub"_s, u"document"_s}, {u"csv"_s, u"document"_s},
    };
    const QString suffix = QFileInfo(fileName).suffix().toLower();
    return kMap.value(suffix, u"others"_s);
}
