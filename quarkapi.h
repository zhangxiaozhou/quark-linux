#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QNetworkCookie>
#include <QObject>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>

#include <functional>

#include "curlhttp.h"

struct ApiResult {
    bool ok = false;
    QJsonObject data;      // response "data"（对象形态）
    QJsonArray dataArray;  // response "data"（数组形态，如 /file/download）
    QString error;
    int code = 0;
};

/*
 * 夸克网盘 API 客户端。
 * 协议细节见 ~/quark-re/protocol.md（2026-12-02 全链路实测）。
 *
 * 鉴权：Cookie（.quark.cn 域，手动拼 Cookie 头）+ 每响应 Set-Cookie 滚动更新。
 * 传输：libcurl（QNAM 的 TLS 指纹被夸克 WAF 拦截，见 curlhttp.h 注释）。
 */
class QuarkApi : public QObject {
    Q_OBJECT
public:
    using Callback = std::function<void(const ApiResult &)>;

    explicit QuarkApi(QObject *parent = nullptr);

    // ---- 会话 ----
    bool loadSession();
    // 网页登录收割：直接注入 Cookie 并持久化（WebLoginDialog 用）
    void loadCookies(const QList<QNetworkCookie> &cookies);
    bool hasSession() const;
    void saveSession() const;
    void saveSessionTo(const QString &path) const;   // 诊断副本用
    void clearSession();
    QString cookieHeader() const;
    QStringList cookieNames() const;                 // 诊断用
    QString userAgent() const { return m_userAgent; }

    // ---- 登录（uop.quark.cn，扫码）----
    // 申请二维码 token；成功后本对象持有 requestId（轮询要复用同一个）
    void requestQrToken(std::function<void(bool ok, const QString &tokenOrError)> cb);
    // state: 0=等待扫码 1=已确认(登录态 Cookie 已入袋) 2=已过期/失效
    void pollQrStatus(const QString &token,
                      std::function<void(int state, const QString &msg)> cb);
    // st 兑换：GET pan.quark.cn/account/usercode?st= → 响应 Set-Cookie 登录态
    // （2026-12-02 实测：扫码成功响应只给 service_ticket，不再直接下发 Cookie）
    void exchangeServiceTicket(const QString &ticket,
                               std::function<void(bool ok, const QString &err)> cb);
    // 账号昵称：GET pan.quark.cn/account/info（drive 的 /member 无昵称字段）
    // cb(ok, 昵称或脱敏手机号, 头像URL)；仅现有登录 Cookie 即可访问
    void fetchAccountInfo(std::function<void(bool ok, const QString &name,
                                             const QString &avatarUrl)> cb);

    // ---- 网盘 ----
    void fetchMember(Callback cb);
    void fetchFileList(const QString &pdirFid,
                       std::function<void(bool ok, const QJsonArray &list, const QString &err)> cb,
                       const QString &sort = QStringLiteral("file_type:asc,file_name:asc"));
    // 最近文件（跨目录）：POST /behavior/recent/list，返回拍平去重的文件对象数组
    void fetchRecentFiles(int size,
                          std::function<void(bool ok, const QJsonArray &list, const QString &err)> cb);
    // 全局搜索（跨目录）：body {q, _page, _size}；结果结构与 file/sort 一致
    void searchFiles(const QString &query, int page, int size,
                     std::function<void(bool ok, const QJsonArray &list,
                                        qint64 total, const QString &err)> cb);
    // 跨目录移动 / 复制（异步任务，返回 task_id 供 fetchTask 轮询）
    void moveFiles(const QStringList &fids, const QString &toPdirFid, Callback cb);
    void copyFiles(const QStringList &fids, const QString &toPdirFid, Callback cb);
    void fetchDownloadUrl(const QString &fid,
                          std::function<void(bool ok, const QString &url, const QString &err)> cb);
    // 下载文件到本地路径（取直链后流式落盘；字幕等小文件用，不走传输列表）
    void downloadToFile(const QString &fid, const QString &filePath,
                        std::function<void(bool ok, const QString &err)> cb);
    // 直接下载图片 URL（缩略图/头像/看图器）。**必须传原始 QString**：
    // 过 QUrl::toString() 会二次编码破坏 quark 直链的签名参数
    void downloadImage(const QString &url, std::function<void(const QImage &)> cb);
    // 文档预览：POST /1/clouddrive/doc/preview_image {fid}
    // → data.page_images[{page,img_url,page_width,page_height}] + trans_status(SUCCESS/RUNNING)
    void fetchDocPreviewPages(const QString &fid,
        std::function<void(bool ok, const QJsonArray &pages, const QString &status,
                           const QString &err)> cb);
    // 缩略图：/file/{video/,}thumbnail → 302 CDN（webp/png），需登录 Cookie 跟随
    // kind: "video" 走 video/thumbnail，"image" 走 thumbnail
    void fetchThumbnail(const QString &fid, const QString &kind,
                        std::function<void(const QImage &)> cb);
    void createFolder(const QString &pdirFid, const QString &name, Callback cb);
    void renameFile(const QString &fid, const QString &newName, Callback cb);
    void deleteFiles(const QStringList &fids, Callback cb);       // 异步任务
    void fetchTask(const QString &taskId, Callback cb);
    // ---- 回收站 ----
    // 列表：data.list 每项含 record_id/fid/file_name/size/move_recycle_at 等
    void fetchRecycleList(int page, int size,
                          std::function<void(bool ok, const QJsonArray &list,
                                             qint64 total, const QString &err)> cb);
    // 恢复到原位置 / 彻底删除（异步任务）。
    // 语义经官方客户端 7.5.5.832 app.asar 源码证明：
    //   select_mode=2 + record_list=[record_id…] = 按选中（**record_id 不是 fid**）
    //   select_mode=1 = 全部（清空）；recover 另带 lock_concurr_op=1
    // 历史坑：曾猜 filelist+mode1 致单删变全删；filelist 形状服务端 400
    void recycleRecover(const QStringList &recordIds, Callback cb);
    void recycleRemove(const QStringList &recordIds, Callback cb);
    void recycleClearAll(Callback cb);   // select_mode=1 全部
    // 诊断用：自定义 select_mode 的回收站操作（--recycle-probe 语义实测）
    void recycleOpRaw(const QString &op, int selectMode, const QStringList &filelist,
                      const QStringList &exclude, Callback cb);
    // 诊断用：完全自定义 body（字段名实测）
    void recycleOpBody(const QString &op, const QJsonObject &body, Callback cb);
    void fetchPlayInfo(const QString &fid,
                       std::function<void(bool ok, const QJsonObject &playData, const QString &err)> cb);
    // ---- 分享 ----
    // 创建分享：expired_type 1=永久 2=7天 3=30天 4=1天；passcode 空=自动提取码
    void createShare(const QStringList &fids, const QString &title, int expiredType,
                     const QString &passcode, Callback cb);
    void myShares(int page, int size, Callback cb);
    void cancelShare(const QStringList &shareIds, Callback cb);
    // 他人分享：pwd_id 从链接 /s/xxxx 解析；token 换 stoken，detail 列文件，save 转存
    void shareToken(const QString &pwdId, const QString &passcode, Callback cb);
    void shareDetail(const QString &pwdId, const QString &stoken, int page, int size, Callback cb);
    void shareSave(const QString &pwdId, const QString &stoken, const QStringList &fidList,
                   const QStringList &fidTokenList, const QString &toPdirFid, Callback cb);

    // ---- 上传原语（TransferManager 组合调用）----
    void uploadPre(const QJsonObject &body, Callback cb);
    void uploadGetUrls(const QJsonObject &body, Callback cb);
    void uploadAuth(const QJsonObject &body, Callback cb);
    void uploadFinish(const QJsonObject &body, Callback cb);

    // 上传用 format_type 映射
    static QString formatTypeForFile(const QString &fileName);

signals:
    void sessionExpired();

private:
    enum Host { DriveHost, UopHost, PanHost };
    QUrl buildUrl(Host host, const QString &path, const QUrlQuery &query) const;
    CurlHttp::Headers browserHeaders(bool post) const;
    void send(Host host, const QString &path, const QUrlQuery &query,
              const QJsonObject &body /* null => GET */, Callback cb);
    void harvestCookies(const QList<QByteArray> &rawHeaders);
    void parseAndDispatch(const HttpResult &r, Callback cb);

    CurlHttp m_http;
    QList<QNetworkCookie> m_cookies;
    QTimer *m_saveTimer = nullptr;   // Cookie 轮转后去抖落盘
    QString m_userAgent =
        QStringLiteral("Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36");
    QString m_loginRequestId;   // 扫码登录用的 request_id（申请与轮询必须一致）
};
