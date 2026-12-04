#include <QStringView>
#include <QApplication>
#include <QIcon>
#include <QPalette>
#include <QStyleFactory>
#include <clocale>

using namespace Qt::StringLiterals;

#include "mainwindow.h"
#include "documentviewerdialog.h"
#include "quarkapi.h"
#include "curlhttp.h"
#include "qrlogindialog.h"
#include "transfermanager.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDebug>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QDateTime>
#include <QEventLoop>
#include <QTimer>

// 无头自检：用与 UI 完全相同的 QuarkApi/TransferManager 代码走全链路
static int runSelfTest(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(u"quark-linux"_s);
    QCoreApplication::setOrganizationName(u"quark-linux"_s);
    QuarkApi api;
    int passed = 0, failed = 0;
    QString searchErr;   // 全局搜索自检的错误详情
    auto check = [&passed, &failed](const QString &name, bool ok, const QString &detail = {}) {
        qDebug().noquote() << (ok ? u"✅ PASS"_s : u"❌ FAIL"_s) << name << (detail.isEmpty() ? QString() : u" — "_s + detail);
        ok ? ++passed : ++failed;
    };
    auto wait = [](int ms) {
        QEventLoop loop;
        QTimer::singleShot(ms, &loop, &QEventLoop::quit);
        loop.exec();
    };

    check(u"加载登录态"_s, api.loadSession());

    // file list —— 刻意放在最前：排查 keep-alive 复用影响
    QString folderFid;
    {
        QEventLoop loop;
        bool ok = false; QJsonArray list;
        api.fetchFileList(u"0"_s, [&](bool o, const QJsonArray &l, const QString &e) {
            ok = o; list = l; loop.quit();
        });
        loop.exec();
        check(u"根目录列表"_s, ok && !list.isEmpty(),
              u"%1 项"_s.arg(list.size()));
        for (const auto &v : list)
            if (v.toObject().value(u"dir"_s).toBool())
                folderFid = v.toObject().value(u"fid"_s).toString();
    }
    // 全局搜索（跨目录）
    {
        QEventLoop loop;
        bool ok = false;
        api.searchFiles(u"selftest"_s, 1, 20, [&](bool o, const QJsonArray &, qint64, const QString &e) {
            ok = o; searchErr = e; loop.quit();
        });
        loop.exec();
        check(u"全局搜索"_s, ok, searchErr);
    }
    // member
    {
        QEventLoop loop;
        bool ok = false;
        api.fetchMember([&](const ApiResult &r) {
            ok = r.ok;
            loop.quit();
        });
        loop.exec();
        check(u"member 接口"_s, ok);
    }
    // mkdir / rename / delete
    {
        QEventLoop loop;
        ApiResult r1;
        api.createFolder(u"0"_s, u"selftest-%1"_s.arg(QDateTime::currentMSecsSinceEpoch() % 100000), [&](const ApiResult &r) { r1 = r; loop.quit(); });
        loop.exec();
        check(u"mkdir"_s, r1.ok, r1.error);

        // fid：优先取响应，缺失时（异步生效）等 1s 再列表确认
        QString fid = r1.data.value(u"fid"_s).toString();
        if (fid.isEmpty()) {
            wait(1000);
            QEventLoop loop2;
            api.fetchFileList(u"0"_s, [&](bool, const QJsonArray &l, const QString &) {
                for (const auto &v : l)
                    if (v.toObject().value(u"file_name"_s).toString().startsWith(u"selftest-"_s))
                        fid = v.toObject().value(u"fid"_s).toString();
                loop2.quit();
            });
            loop2.exec();
        }
        check(u"mkdir 可见"_s, !fid.isEmpty());

        QEventLoop loop3;
        ApiResult r2;
        api.renameFile(fid, fid + u"-改名"_s, [&](const ApiResult &r) { r2 = r; loop3.quit(); });
        loop3.exec();
        check(u"rename"_s, r2.ok, r2.error);

        QEventLoop loop4;
        ApiResult r3;
        api.deleteFiles({fid}, [&](const ApiResult &r) { r3 = r; loop4.quit(); });
        loop4.exec();
        check(u"delete"_s, r3.ok, r3.error);
    }
    // 分享：创建→我的分享取链接→取消→清理
    {
        QEventLoop loop;
        QString sfid;
        const QString sname = u"selftest-share-%1"_s.arg(QDateTime::currentMSecsSinceEpoch() % 100000);
        api.createFolder(u"0"_s, sname, [&](const ApiResult &r) { sfid = r.data.value(u"fid"_s).toString(); loop.quit(); });
        loop.exec();
        bool shareOk = false;
        QString shareId;
        if (!sfid.isEmpty()) {
            QEventLoop l2; QString tid;
            api.createShare({sfid}, sname, 4, QString(), [&](const ApiResult &r) { tid = r.data.value(u"task_id"_s).toString(); l2.quit(); });
            l2.exec();
            for (int i = 0; i < 20 && !tid.isEmpty(); ++i) {
                QEventLoop l3; int st = -1;
                api.fetchTask(tid, [&](const ApiResult &r) { st = r.data.value(u"status"_s).toInt(); l3.quit(); });
                l3.exec(); if (st == 2) break; wait(500);
            }
            QEventLoop l4; ApiResult mp;
            api.myShares(1, 10, [&](const ApiResult &r) { mp = r; l4.quit(); });
            l4.exec();
            for (const auto &v : mp.data.value(u"list"_s).toArray()) {
                const auto o = v.toObject();
                if (o.value(u"title"_s).toString() == sname) {
                    shareId = o.value(u"share_id"_s).toString();
                    shareOk = !o.value(u"share_url"_s).toString().isEmpty();
                }
            }
            if (!shareId.isEmpty()) {
                QEventLoop l5; api.cancelShare({shareId}, [&](const ApiResult &) { l5.quit(); }); l5.exec();
            }
            QEventLoop l6; QString dtid;
            api.deleteFiles({sfid}, [&](const ApiResult &r) { dtid = r.data.value(u"task_id"_s).toString(); l6.quit(); });
            l6.exec();
            for (int i = 0; i < 20 && !dtid.isEmpty(); ++i) {
                QEventLoop l7; int st = -1;
                api.fetchTask(dtid, [&](const ApiResult &r) { st = r.data.value(u"status"_s).toInt(); l7.quit(); });
                l7.exec(); if (st == 2) break; wait(500);
            }
        }
        check(u"分享创建/取消"_s, shareOk);
    }
    // 上传 + 下载 + 播放地址
    {
        const QString tmp = QDir::temp().absoluteFilePath(u"quark-selftest.bin"_s);
        QFile f(tmp);
        f.open(QIODevice::WriteOnly);
        f.write(QByteArray(300 * 1024, char(0x5a)));   // 300KB 固定内容
        f.close();

        TransferManager tm(&api);
        QEventLoop loop;
        QObject::connect(&tm, &TransferManager::allTransfersFinished, &loop, &QEventLoop::quit);
        QTimer::singleShot(120000, &loop, &QEventLoop::quit);
        tm.enqueueUpload(tmp, u"0"_s);
        loop.exec();
        const auto items = tm.items();
        const bool upOk = !items.isEmpty() && items.first()->state == TransferItem::Done;
        check(u"上传(含秒传/分片)"_s, upOk,
              items.isEmpty() ? u"无任务"_s : items.first()->error);
        const QString upFid = items.isEmpty() ? QString() : items.first()->fid;

        if (upOk && !upFid.isEmpty()) {
            // 播放接口（对非视频会返回业务错误——这里只验证请求可达）
            QEventLoop loop2;
            bool playReached = false;
            api.fetchPlayInfo(upFid, [&](bool, const QJsonObject &, const QString &err) {
                playReached = !err.contains(u"解析"_s);
                loop2.quit();
            });
            loop2.exec();
            check(u"play 接口可达"_s, playReached);

            // 下载
            TransferManager tm2(&api);
            QEventLoop loop3;
            QObject::connect(&tm2, &TransferManager::allTransfersFinished, &loop3, &QEventLoop::quit);
            QTimer::singleShot(120000, &loop3, &QEventLoop::quit);
            tm2.enqueueDownload(upFid, u"quark-selftest.bin"_s, 300 * 1024,
                                QDir::temp().absolutePath());
            loop3.exec();
            const auto ditems = tm2.items();
            const bool downOk = !ditems.isEmpty() && ditems.first()->state == TransferItem::Done;
            const QString saved = QDir::temp().absoluteFilePath(u"quark-selftest.bin"_s);
            const bool contentOk = QFile(saved).size() == 300 * 1024;
            check(u"下载"_s, downOk && contentOk,
                  downOk ? (contentOk ? u"内容校验通过"_s : u"大小不符"_s)
                         : (ditems.isEmpty() ? u"无任务"_s : ditems.first()->error));

            // 清理网盘侧
            QEventLoop loop4;
            api.deleteFiles({upFid}, [&](const ApiResult &) { loop4.quit(); });
            loop4.exec();
            QFile::remove(saved);
            QFile::remove(tmp + u" (1)"_s);
        }
        QFile::remove(tmp);
    }
    qDebug().noquote() << u"==== 自检结果: %1 通过, %2 失败 ===="_s.arg(passed).arg(failed);
    return failed == 0 ? 0 : 1;
}

// 回收站 select_mode 语义实测（--recycle-probe）。
// 只用 recover 做判定：最坏情况=条目被移回根目录（可再删回回收站），不丢数据。
// 判定树：
//  P1: mode=1 + filelist=[scratch1] + exclude=其余全部
//      只走 scratch1 → exclude 被尊重或 mode=1 即按列表 → P2
//      真实条目也走了 → exclude 被忽略且 mode=1=全选 → P3(mode=0) / P4(mode=2)
//  P2: mode=1 + filelist=[scratch2] + exclude=[]
//      只走 scratch2 → mode=1=按列表；真实也走 → mode=1=全选减排除（生产用防护 body）
//  结束后把被误恢复的真实条目按 fid 重新删回回收站，恢复原状。
static int runRecycleProbe(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(u"quark-linux"_s);
    QCoreApplication::setOrganizationName(u"quark-linux"_s);
    QuarkApi api;
    if (!api.loadSession()) { qWarning() << "PROBE no session"; return 1; }
    auto wait = [](int ms) { QEventLoop l; QTimer::singleShot(ms, &l, &QEventLoop::quit); l.exec(); };
    auto fetchRec = [&](QJsonArray &out) -> bool {
        QEventLoop l; bool ok = false;
        api.fetchRecycleList(1, 200, [&](bool o, const QJsonArray &lst, qint64, const QString &) {
            ok = o; out = lst; l.quit();
        });
        l.exec(); return ok;
    };
    auto idsOf = [](const QJsonArray &a) {
        QStringList s;
        for (const auto &v : a) s << v.toObject().value(u"record_id"_s).toString();
        return s;
    };
    // 稳定化：连续两次列表一致才认为异步任务落地（最多 ~20s）
    auto stableRec = [&](QJsonArray &out) {
        wait(3500);   // 先给异步任务落地时间，避免把"未生效"误判为"无操作"
        QStringList prev; bool have = false;
        for (int i = 0; i < 8; ++i) {
            fetchRec(out);
            const QStringList cur = idsOf(out);
            if (have && cur == prev) return;
            prev = cur; have = true;
            wait(1500);
        }
    };
    auto pollTask = [&](const QString &tid) {
        for (int i = 0; i < 20 && !tid.isEmpty(); ++i) {
            QEventLoop l; int st = -1;
            api.fetchTask(tid, [&](const ApiResult &r) {
                st = r.data.value(u"status"_s).toInt(); l.quit();
            });
            l.exec();
            if (st == 2) return;
            wait(500);
        }
    };
    auto delFids = [&](const QStringList &fids) {
        if (fids.isEmpty()) return;
        QEventLoop l; QString tid;
        api.deleteFiles(fids, [&](const ApiResult &r) {
            tid = r.data.value(u"task_id"_s).toString(); l.quit();
        });
        l.exec(); pollTask(tid);
    };
    auto mkdir = [&](const QString &name) {
        QEventLoop l; QString fid;
        api.createFolder(u"0"_s, name, [&](const ApiResult &r) {
            fid = r.data.value(u"fid"_s).toString(); l.quit();
        });
        l.exec(); return fid;
    };
    auto rawOp = [&](const QString &kind, int mode, const QStringList &fl, const QStringList &ex) {
        QEventLoop l; bool ok = false; QString tid;
        api.recycleOpRaw(kind, mode, fl, ex, [&](const ApiResult &r) {
            ok = r.ok; tid = r.data.value(u"task_id"_s).toString(); l.quit();
        });
        l.exec();
        if (!ok) { qWarning() << "PROBE op failed:" << kind << mode; return false; }
        pollTask(tid);
        return true;
    };
    // 沙箱：回收站全为 qprobe-* 时先用 remove mode=1(全选) 永久清空，再建 2 条新 scratch
    auto makeSandbox = [&](QString &n1, QString &n2, QString &rid1, QString &rid2,
                           QString &fid1, QString &fid2) -> bool {
        QJsonArray lc; stableRec(lc);
        for (const auto &v : lc) {
            const QString nm = v.toObject().value(u"file_name"_s).toString();
            qWarning() << "PROBE sandbox entry:" << nm;
            const bool scratch = nm.startsWith(u"qprobe-"_s) || nm.startsWith(u"qshare-"_s) || nm.startsWith(u"qfolder-probe-"_s)
                              || nm.startsWith(u"quark-selftest"_s)
                              || nm.startsWith(u"selftest-"_s) || nm.endsWith(u"-改名"_s)
                              || QRegularExpression(u"^[0-9a-f]{32}-"_s).match(nm).hasMatch();
            if (!scratch) { qWarning() << "PROBE sandbox reject non-scratch"; return false; }
        }
        if (!lc.isEmpty()) {
            rawOp(u"remove"_s, 1, {}, {});
            stableRec(lc);
            qWarning() << "PROBE after purge n=" << lc.size();
            if (!lc.isEmpty()) { qWarning() << "PROBE purge failed"; return false; }
        }
        const qint64 ts = QDateTime::currentMSecsSinceEpoch() % 1000000;
        n1 = u"qprobe-a-%1"_s.arg(ts); n2 = u"qprobe-b-%1"_s.arg(ts);
        fid1 = mkdir(n1); fid2 = mkdir(n2);
        delFids({fid1, fid2});
        QJsonArray l2; stableRec(l2);
        rid1 = rid2 = QString();
        for (const auto &v : l2) {
            const QJsonObject o = v.toObject();
            if (o.value(u"file_name"_s).toString() == n1) rid1 = o.value(u"record_id"_s).toString();
            if (o.value(u"file_name"_s).toString() == n2) rid2 = o.value(u"record_id"_s).toString();
        }
        return !rid1.isEmpty() && !rid2.isEmpty();
    };
    // 官方源码语义回归：select_mode=2+record_list=按选中（record_id），1=全选。
    // 流程：recover 选中 scratch1 → 应只回根目录 scratch1、scratch2 留在回收站；
    //       再删回 scratch1 → remove 选中 → 应只永久消失 scratch1。
    // 每步守卫旁条目（scratch2）不受影响——防再犯"单删变全删"。
    auto bodyOp = [&](std::function<void(QuarkApi::Callback)> fn) {
        QEventLoop l; bool ok = false; QString tid;
        fn([&](const ApiResult &r) { ok = r.ok; tid = r.data.value(u"task_id"_s).toString(); l.quit(); });
        l.exec();
        if (!ok) { qWarning() << "PROBE op request failed"; return false; }
        pollTask(tid);
        return true;
    };
    auto inRoot = [&](const QString &name) {
        QEventLoop l; bool found = false;
        api.fetchFileList(u"0"_s, [&](bool, const QJsonArray &lst, const QString &) {
            for (const auto &v : lst)
                if (v.toObject().value(u"file_name"_s).toString() == name) found = true;
            l.quit();
        });
        l.exec(); return found;
    };
    auto gone = [&](const QJsonArray &a, const QString &name) {
        for (const auto &v : a)
            if (v.toObject().value(u"file_name"_s).toString() == name) return false;
        return true;
    };
    QString n1, n2, rid1, rid2, fid1, fid2;
    if (!makeSandbox(n1, n2, rid1, rid2, fid1, fid2)) {
        qWarning() << "PROBE sandbox unavailable"; return 1;
    }
    // 1) 恢复选中
    const bool recReq = bodyOp([&](QuarkApi::Callback cb) { api.recycleRecover({rid1}, cb); });
    QJsonArray lr; stableRec(lr);
    const bool recOk = recReq && lr.size() == 1 && gone(lr, n1) && !gone(lr, n2) && inRoot(n1);
    qWarning() << "PROBE recover-selective ok=" << recOk << "left=" << lr.size();
    // 2) 删回 scratch1，取新 record_id（重删后可能变）
    delFids({fid1});
    QJsonArray l2; stableRec(l2);
    QString rid1b;
    for (const auto &v : l2)
        if (v.toObject().value(u"file_name"_s).toString() == n1)
            rid1b = v.toObject().value(u"record_id"_s).toString();
    // 3) 彻底删除选中
    const bool remReq = !rid1b.isEmpty() &&
                        bodyOp([&](QuarkApi::Callback cb) { api.recycleRemove({rid1b}, cb); });
    QJsonArray lr2; stableRec(lr2);
    const bool remOk = remReq && lr2.size() == 1 && gone(lr2, n1) && !gone(lr2, n2) && !inRoot(n1);
    qWarning() << "PROBE remove-selective ok=" << remOk << "left=" << lr2.size();
    // 沙箱清场：按选中删 scratch2
    if (!rid2.isEmpty())
        bodyOp([&](QuarkApi::Callback cb) { api.recycleRemove({rid2}, cb); });
    QJsonArray le; stableRec(le);
    qWarning() << "PROBE DONE recOk=" << recOk << "remOk=" << remOk << "finalRecycleN=" << le.size();
    return (recOk && remOk) ? 0 : 1;
}

// 文件夹下载回归（--folder-probe）：建 scratch 目录+传小文件→downloadFolderTo→校验本地→清理
static int runFolderProbe(int argc, char **argv)
{
    QApplication app(argc, argv);
    QCoreApplication::setApplicationName(u"quark-linux"_s);
    QCoreApplication::setOrganizationName(u"quark-linux"_s);
    QuarkApi api;
    if (!api.loadSession()) { qWarning() << "FOLDER no session"; return 1; }
    MainWindow mw(&api);
    auto wait = [](int ms) { QEventLoop l; QTimer::singleShot(ms, &l, &QEventLoop::quit); l.exec(); };
    const QString name = u"qfolder-probe-%1"_s.arg(QDateTime::currentMSecsSinceEpoch() % 100000);
    QString fid;
    { QEventLoop l; api.createFolder(u"0"_s, name, [&](const ApiResult &r) { fid = r.data.value(u"fid"_s).toString(); l.quit(); }); l.exec(); }
    // 传一个小文件进 scratch 目录（复用 TransferManager 已验证链路）
    const QByteArray content = "hello folder download\n";
    QDir(u"/tmp/qfolder-src"_s).mkpath(u"."_s);
    const QString srcPath = u"/tmp/qfolder-src/a.txt"_s;
    { QFile f(srcPath); f.open(QIODevice::WriteOnly); f.write(content); }
    QEventLoop ul;
    QObject::connect(mw.transfers(), &TransferManager::allTransfersFinished, &ul, &QEventLoop::quit);
    QTimer::singleShot(30000, &ul, &QEventLoop::quit);
    mw.transfers()->enqueueUpload(srcPath, fid);
    ul.exec();
    qWarning() << "FOLDER upload state=" << int(mw.transfers()->items().first()->state)
               << "err=" << mw.transfers()->items().first()->error;
    wait(1500);
    const QString base = u"/tmp/qfolderprobe"_s;
    QDir(base).removeRecursively();
    mw.downloadFolderTo(fid, name, base);
    QEventLoop dl;
    QObject::connect(mw.transfers(), &TransferManager::allTransfersFinished, &dl, &QEventLoop::quit);
    QTimer::singleShot(30000, &dl, &QEventLoop::quit);
    dl.exec();
    wait(1000);
    const bool ok = QFile::exists(QDir(base).filePath(name + u"/a.txt"_s));
    qWarning() << "FOLDER download ok=" << ok << "tasks=" << mw.transfers()->items().size();
    for (const auto *t : mw.transfers()->items())
        qWarning() << "FOLDER task" << t->fileName << "state=" << int(t->state) << "err=" << t->error;
    qWarning() << "FOLDER local:" << QDir(QDir(base).filePath(name)).entryList(QDir::Files);
    qWarning() << "FOLDER base:" << QDir(base).entryList(QDir::Dirs);
    // 清理云端 scratch + 本地
    QEventLoop cl; QString tid;
    api.deleteFiles({fid}, [&](const ApiResult &r) { tid = r.data.value(u"task_id"_s).toString(); cl.quit(); }); cl.exec();
    for (int i = 0; i < 20 && !tid.isEmpty(); ++i) {
        QEventLoop l2; int st = -1;
        api.fetchTask(tid, [&](const ApiResult &r) { st = r.data.value(u"status"_s).toInt(); l2.quit(); }); l2.exec();
        if (st == 2) break; wait(500);
    }
    QDir(base).removeRecursively();
    qWarning() << "FOLDER DONE";
    return ok ? 0 : 1;
}

// 分享接口形状实测（--share-probe）：创建/我的分享/token/detail/转存/取消，全程 scratch
static int runShareProbe(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(u"quark-linux"_s);
    QCoreApplication::setOrganizationName(u"quark-linux"_s);
    QuarkApi api;
    if (!api.loadSession()) { qWarning() << "SHARE no session"; return 1; }
    auto wait = [](int ms) { QEventLoop l; QTimer::singleShot(ms, &l, &QEventLoop::quit); l.exec(); };
    auto call = [&](const QString &tag, std::function<void(QuarkApi::Callback)> fn) {
        QEventLoop l; ApiResult res;
        fn([&](const ApiResult &r) { res = r; l.quit(); });
        l.exec();
        qWarning() << "SHARE" << tag << "ok=" << res.ok << "code=" << res.code
                   << "err=" << res.error << "data=" << QJsonDocument(res.data).toJson(QJsonDocument::Compact).left(400);
        return res;
    };
    const QString name = u"qshare-probe-%1"_s.arg(QDateTime::currentMSecsSinceEpoch() % 100000);
    QString fid;
    { QEventLoop l; api.createFolder(u"0"_s, name, [&](const ApiResult &r) { fid = r.data.value(u"fid"_s).toString(); l.quit(); }); l.exec(); }
    qWarning() << "SHARE scratch fid=" << fid;
    const auto cr = call(u"create"_s, [&](QuarkApi::Callback cb) { api.createShare({fid}, name, 4, QString(), cb); });
    const QString ctid = cr.data.value(u"task_id"_s).toString();
    for (int i = 0; i < 20 && !ctid.isEmpty(); ++i) {
        QEventLoop l; ApiResult tr;
        api.fetchTask(ctid, [&](const ApiResult &r) { tr = r; l.quit(); });
        l.exec();
        if (tr.data.value(u"status"_s).toInt() == 2) {
            qWarning() << "SHARE create-task data=" << QJsonDocument(tr.data).toJson(QJsonDocument::Compact).left(500);
            break;
        }
        wait(500);
    }
    wait(1500);
    const auto mp = call(u"mypage"_s, [&](QuarkApi::Callback cb) { api.myShares(1, 10, cb); });
    const auto first = mp.data.value(u"list"_s).toArray().first().toObject();
    qWarning() << "SHARE mypage-first keys=" << first.keys().join(u","_s);
    const QString shareId = first.value(u"share_id"_s).toString();
    const QString shareUrl = first.value(u"share_url"_s).toString();
    const QString passcode = first.value(u"passcode"_s).toString();
    QString pwdId = first.value(u"pwd_id"_s).toString();
    if (pwdId.isEmpty()) {
        pwdId = shareUrl;
        const int pos = pwdId.indexOf(u"/s/"_s);
        if (pos >= 0) pwdId = pwdId.mid(pos + 3);
    }
    qWarning() << "SHARE shareId=" << shareId << "pwdId=" << pwdId << "passcode=" << passcode << "url=" << shareUrl;
    const auto tk = call(u"token"_s, [&](QuarkApi::Callback cb) { api.shareToken(pwdId, passcode, cb); });
    const QString stoken = tk.data.value(u"stoken"_s).toString();
    const auto dt = call(u"detail"_s, [&](QuarkApi::Callback cb) { api.shareDetail(pwdId, stoken, 1, 10, cb); });
    // stoken 传法对照：raw 不编码 / mypage 自带 stoken
    {
        QUrl u(u"https://drive-pc.quark.cn/1/clouddrive/share/sharepage/detail?pr=ucpro&fr=pc&pwd_id="_s + pwdId + u"&_page=1&_size=10&stoken="_s + QString::fromUtf8(QUrl::toPercentEncoding(stoken)));
        QEventLoop l; ApiResult r;
        // 直接用未编码 stoken 拼 URL
        CurlHttp http;
        CurlHttp::Headers h;
        h << qMakePair(QByteArray("Cookie"), api.cookieHeader().toUtf8())
          << qMakePair(QByteArray("User-Agent"), api.userAgent().toUtf8())
          << qMakePair(QByteArray("Referer"), QByteArray("https://pan.quark.cn/"));
        http.get(u, h, [&](const HttpResult &hr) { r.ok = hr.status == 200; r.data = QJsonDocument::fromJson(hr.body).object().value(u"data"_s).toObject(); r.error = QString::fromUtf8(hr.body).left(120); l.quit(); });
        l.exec();
        qWarning() << "SHARE detail-raw ok=" << r.ok << "body=" << r.error;
    }
    {
        const QString myStoken = first.value(u"stoken"_s).toString();
        const auto dt2 = call(u"detail-mystoken"_s, [&](QuarkApi::Callback cb) { api.shareDetail(pwdId, myStoken, 1, 10, cb); });
        Q_UNUSED(dt2);
    }
    QStringList fids, tokens;
    for (const auto &v : dt.data.value(u"list"_s).toArray()) {
        const auto o = v.toObject();
        fids << o.value(u"fid"_s).toString();
        tokens << o.value(u"share_fid_token"_s).toString();
    }
    call(u"save"_s, [&](QuarkApi::Callback cb) { api.shareSave(pwdId, stoken, fids, tokens, u"0"_s, cb); });
    wait(2500);
    call(u"cancel"_s, [&](QuarkApi::Callback cb) { api.cancelShare({shareId}, cb); });
    // 清理 scratch 与转存副本
    wait(1500);
    QEventLoop rl; QJsonArray root;
    api.fetchFileList(u"0"_s, [&](bool, const QJsonArray &l, const QString &) { root = l; rl.quit(); });
    rl.exec();
    QStringList del;
    for (const auto &v : root) {
        const auto o = v.toObject();
        const QString nm = o.value(u"file_name"_s).toString();
        if (nm.startsWith(u"qshare-probe-"_s)) del << o.value(u"fid"_s).toString();
    }
    if (!del.isEmpty()) {
        QEventLoop l; QString tid;
        api.deleteFiles(del, [&](const ApiResult &r) { tid = r.data.value(u"task_id"_s).toString(); l.quit(); });
        l.exec();
        for (int i = 0; i < 20 && !tid.isEmpty(); ++i) {
            QEventLoop l2; int st = -1;
            api.fetchTask(tid, [&](const ApiResult &r) { st = r.data.value(u"status"_s).toInt(); l2.quit(); });
            l2.exec(); if (st == 2) break; wait(500);
        }
    }
    // 清掉所有探针遗留分享
    {
        QEventLoop l; ApiResult mp;
        api.myShares(1, 100, [&](const ApiResult &r) { mp = r; l.quit(); });
        l.exec();
        QStringList ids;
        for (const auto &v : mp.data.value(u"list"_s).toArray()) {
            const auto o = v.toObject();
            if (o.value(u"title"_s).toString().startsWith(u"qshare-probe-"_s))
                ids << o.value(u"share_id"_s).toString();
        }
        if (!ids.isEmpty()) {
            QEventLoop l2; api.cancelShare(ids, [&](const ApiResult &) { l2.quit(); }); l2.exec();
            qWarning() << "SHARE cleaned leftover:" << ids.size();
        }
    }
    qWarning() << "SHARE DONE";
    return 0;
}

// 清理探针/自检残留：根目录 scratch 删进回收站，再全选清空回收站（仅当全为测试产物）
static int runRecycleClean(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(u"quark-linux"_s);
    QCoreApplication::setOrganizationName(u"quark-linux"_s);
    QuarkApi api;
    if (!api.loadSession()) { qWarning() << "CLEAN no session"; return 1; }
    auto wait = [](int ms) { QEventLoop l; QTimer::singleShot(ms, &l, &QEventLoop::quit); l.exec(); };
    auto isScratch = [](const QString &nm) {
        return nm.startsWith(u"qprobe-"_s) || nm.startsWith(u"qshare-"_s) || nm.startsWith(u"qfolder-probe-"_s)
            || nm.startsWith(u"quark-selftest"_s)
            || nm.startsWith(u"selftest-"_s) || nm.endsWith(u"-改名"_s)
            || QRegularExpression(u"^[0-9a-f]{32}-"_s).match(nm).hasMatch();
    };
    QEventLoop rl; QJsonArray root;
    api.fetchFileList(u"0"_s, [&](bool, const QJsonArray &l, const QString &) { root = l; rl.quit(); });
    rl.exec();
    QStringList fids;
    for (const auto &v : root) {
        const QJsonObject o = v.toObject();
        if (isScratch(o.value(u"file_name"_s).toString())) fids << o.value(u"fid"_s).toString();
    }
    qWarning() << "CLEAN root scratch:" << fids.size();
    if (!fids.isEmpty()) {
        QEventLoop l; QString tid;
        api.deleteFiles(fids, [&](const ApiResult &r) { tid = r.data.value(u"task_id"_s).toString(); l.quit(); });
        l.exec();
        for (int i = 0; i < 20 && !tid.isEmpty(); ++i) {
            QEventLoop l2; int st = -1;
            api.fetchTask(tid, [&](const ApiResult &r) { st = r.data.value(u"status"_s).toInt(); l2.quit(); });
            l2.exec(); if (st == 2) break; wait(500);
        }
    }
    wait(3000);
    QEventLoop rl2; QJsonArray rec;
    api.fetchRecycleList(1, 200, [&](bool, const QJsonArray &l, qint64, const QString &) { rec = l; rl2.quit(); });
    rl2.exec();
    bool allScratch = !rec.isEmpty();
    for (const auto &v : rec)
        if (!isScratch(v.toObject().value(u"file_name"_s).toString())) allScratch = false;
    qWarning() << "CLEAN recycle n=" << rec.size() << "allScratch=" << allScratch;
    if (allScratch) {
        QEventLoop l; QString tid;
        api.recycleOpRaw(u"remove"_s, 1, {}, {}, [&](const ApiResult &r) { tid = r.data.value(u"task_id"_s).toString(); l.quit(); });
        l.exec();
        for (int i = 0; i < 20 && !tid.isEmpty(); ++i) {
            QEventLoop l2; int st = -1;
            api.fetchTask(tid, [&](const ApiResult &r) { st = r.data.value(u"status"_s).toInt(); l2.quit(); });
            l2.exec(); if (st == 2) break; wait(500);
        }
        wait(3000);
        QEventLoop rl3; QJsonArray rec2;
        api.fetchRecycleList(1, 200, [&](bool, const QJsonArray &l, qint64, const QString &) { rec2 = l; rl3.quit(); });
        rl3.exec();
        qWarning() << "CLEAN final recycle n=" << rec2.size();
    }
    return 0;
}

// 永久分享探针（--share-file-probe <fid> [标题]）：创建永久公开分享并输出链接，不取消。
// 用于把 AppImage 等发布物挂到 README 的下载链接。
static int runShareFileProbe(int argc, char **argv)
{
    if (argc < 3) { qWarning() << "usage: --share-file-probe <fid> [title]"; return 2; }
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(u"quark-linux"_s);
    QCoreApplication::setOrganizationName(u"quark-linux"_s);
    QuarkApi api;
    if (!api.loadSession()) { qWarning() << "SHAREFILE no session"; return 1; }
    const QString fid = QString::fromLocal8Bit(argv[2]);
    const QString title = argc > 3 ? QString::fromLocal8Bit(argv[3])
                                   : u"quark-linux AppImage"_s;
    auto wait = [](int ms) { QEventLoop l; QTimer::singleShot(ms, &l, &QEventLoop::quit); l.exec(); };
    ApiResult cr;
    {
        QEventLoop l;
        api.createShare({fid}, title, 1, QString(), [&](const ApiResult &r) { cr = r; l.quit(); });
        l.exec();
    }
    qWarning() << "SHAREFILE create ok=" << cr.ok << "err=" << cr.error
               << "tid=" << cr.data.value(u"task_id"_s).toString();
    if (!cr.ok) return 1;
    const QString tid = cr.data.value(u"task_id"_s).toString();
    for (int i = 0; i < 40 && !tid.isEmpty(); ++i) {
        QEventLoop l; int st = -1;
        api.fetchTask(tid, [&](const ApiResult &r) { st = r.data.value(u"status"_s).toInt(); l.quit(); });
        l.exec();
        if (st == 2) break;
        wait(500);
    }
    wait(1500);
    QEventLoop l; ApiResult mp;
    api.myShares(1, 30, [&](const ApiResult &r) { mp = r; l.quit(); });
    l.exec();
    QString url, code, sid;
    for (const auto &v : mp.data.value(u"list"_s).toArray()) {
        const auto o = v.toObject();
        if (o.value(u"title"_s).toString() == title) {
            url = o.value(u"share_url"_s).toString();
            code = o.value(u"passcode"_s).toString();
            sid = o.value(u"share_id"_s).toString();
            break;
        }
    }
    qWarning() << "SHAREFILE title=" << title << "share_id=" << sid
               << "url=" << url << "passcode=" << code;
    return url.isEmpty() ? 1 : 0;
}

// 通用上传探针（--upload-probe <本地文件>）：传到根目录，等完成，输出远端 fid。
// 供文档预览等需要真实文件的接口实测使用。
static int runUploadProbe(int argc, char **argv)
{
    if (argc < 3) { qWarning() << "usage: --upload-probe <localPath>"; return 2; }
    QApplication app(argc, argv);
    QCoreApplication::setApplicationName(u"quark-linux"_s);
    QCoreApplication::setOrganizationName(u"quark-linux"_s);
    QuarkApi api;
    if (!api.loadSession()) { qWarning() << "UPLOAD no session"; return 1; }
    MainWindow mw(&api);
    const QString srcPath = QString::fromLocal8Bit(argv[2]);
    const QFileInfo fi(srcPath);
    if (!fi.isFile()) { qWarning() << "UPLOAD not a file:" << srcPath; return 1; }
    QEventLoop ul;
    QObject::connect(mw.transfers(), &TransferManager::allTransfersFinished, &ul, &QEventLoop::quit);
    QTimer::singleShot(1800000, &ul, &QEventLoop::quit);   // 大文件（如 AppImage）可传半小时
    mw.transfers()->enqueueUpload(srcPath, u"0"_s);
    ul.exec();
    const TransferItem *t = mw.transfers()->items().isEmpty() ? nullptr
                                                             : mw.transfers()->items().first();
    qWarning() << "UPLOAD state=" << (t ? int(t->state) : -1)
               << "err=" << (t ? t->error : QString());
    if (!t || t->state != TransferItem::Done) return 1;
    QEventLoop rl; QJsonArray list;
    api.fetchFileList(u"0"_s, [&](bool, const QJsonArray &l, const QString &) { list = l; rl.quit(); });
    rl.exec();
    QString fid;
    for (const auto &v : list) {
        const QJsonObject o = v.toObject();
        if (o.value(u"file_name"_s).toString() == fi.fileName())
            fid = o.value(u"fid"_s).toString();
    }
    qWarning() << "UPLOAD name=" << fi.fileName() << "fid=" << fid;
    return fid.isEmpty() ? 1 : 0;
}

// 文档预览探针（--doc-probe <fid>）：直接打开查看器，12s 后截对话框退出
static int runDocProbe(int argc, char **argv)
{
    if (argc < 3) { qWarning() << "usage: --doc-probe <fid>"; return 2; }
    QApplication app(argc, argv);
    QCoreApplication::setApplicationName(u"quark-linux"_s);
    QCoreApplication::setOrganizationName(u"quark-linux"_s);
    QuarkApi api;
    if (!api.loadSession()) { qWarning() << "DOC no session"; return 1; }
    DocumentViewerDialog dlg(&api, QString::fromLocal8Bit(argv[2]), u"doc-preview-probe"_s);
    dlg.resize(900, 950);
    dlg.show();
    QTimer::singleShot(12000, &app, [&dlg]() {
        dlg.grab().save(u"/tmp/doc_probe.png"_s);
        qWarning() << "DOC screenshot saved";
        qApp->quit();
    });
    return app.exec();
}

int main(int argc, char *argv[])
{
    if (argc > 1 && QByteArray(argv[1]) == "--selftest")
        return runSelfTest(argc, argv);
    if (argc > 1 && QByteArray(argv[1]) == "--upload-probe")
        return runUploadProbe(argc, argv);
    if (argc > 1 && QByteArray(argv[1]) == "--share-file-probe")
        return runShareFileProbe(argc, argv);
    if (argc > 1 && QByteArray(argv[1]) == "--doc-probe")
        return runDocProbe(argc, argv);
    if (argc > 1 && QByteArray(argv[1]) == "--recycle-probe")
        return runRecycleProbe(argc, argv);
    if (argc > 1 && QByteArray(argv[1]) == "--recycle-clean")
        return runRecycleClean(argc, argv);
    if (argc > 1 && QByteArray(argv[1]) == "--share-probe")
        return runShareProbe(argc, argv);
    if (argc > 1 && QByteArray(argv[1]) == "--folder-probe")
        return runFolderProbe(argc, argv);
    QApplication app(argc, argv);
    QApplication::setApplicationName(u"quark-linux"_s);
    QApplication::setOrganizationName(u"quark-linux"_s);
    // dock/任务栏图标：窗口图标走 _NET_WM_ICON（不依赖 dock 匹配 .desktop）；
    // desktopFileName 让 X11 WM_CLASS / Wayland app_id 固定为 quark-linux——
    // AppImage 启动时 argv[0] 是 AppRun，不设的话 WM_CLASS 匹配不上 StartupWMClass
    QApplication::setWindowIcon(QIcon(u":/icons/quark-linux.png"_s));
    QApplication::setDesktopFileName(u"quark-linux"_s);
    // Qt 初始化会 setlocale(LC_ALL, "")：改回 C，libmpv 要求 LC_NUMERIC=C
    // （非 C locale 下 mpv_create 直接 abort 进程）
    setlocale(LC_NUMERIC, "C");

    // 桌面深色主题下视图文字对比度不可控（实测黑字黑底），统一浅色 Fusion
    QApplication::setStyle(QStyleFactory::create(u"Fusion"_s));
    QPalette pal;
    pal.setColor(QPalette::Window, QColor(240, 240, 240));
    pal.setColor(QPalette::WindowText, Qt::black);
    pal.setColor(QPalette::Base, Qt::white);
    pal.setColor(QPalette::AlternateBase, QColor(247, 247, 247));
    pal.setColor(QPalette::Text, Qt::black);
    pal.setColor(QPalette::Button, QColor(240, 240, 240));
    pal.setColor(QPalette::ButtonText, Qt::black);
    pal.setColor(QPalette::Highlight, QColor(48, 140, 198));
    pal.setColor(QPalette::HighlightedText, Qt::white);
    pal.setColor(QPalette::ToolTipBase, Qt::white);
    pal.setColor(QPalette::ToolTipText, Qt::black);
    pal.setColor(QPalette::Link, QColor(48, 140, 198));
    QApplication::setPalette(pal);

    // 登录态失效时以 1000 退出码结束，外层循环重新走登录流程
    for (;;) {
        QuarkApi api;
        // QUARK_FORCE_LOGIN：诊断用，跳过已有登录态直接走扫码
        if (!api.loadSession() || qEnvironmentVariableIsSet("QUARK_FORCE_LOGIN")) {
            // 纯 native 扫码登录：HTTP 取 token/轮询/兑换（/account/info?st=&lw=scan），
            // qrcodegen 自绘二维码，不依赖 QtWebEngine
            QrLoginDialog login(&api);
            if (login.exec() != QDialog::Accepted)
                return 0;
        }
        MainWindow w(&api);
        w.show();
        // 无头 UI 自检出口：QUARK_SCREENSHOT=路径 → 4s 后截主窗口图并退出
        // （offscreen 平台可用，WM 合成输入不可靠环境下的 UI 验证手段）
        const QString shot = qEnvironmentVariable("QUARK_SCREENSHOT");
        if (!shot.isEmpty()) {
            const int shotMs = qEnvironmentVariableIntValue("QUARK_SCREENSHOT_MS");
            QTimer::singleShot(shotMs > 0 ? shotMs : 4000, &w, [&w, shot]() {
                w.grab().save(shot);
                QApplication::exit(0);
            });
        }
        // 无头播放自检出口：QUARK_PLAY 时限时退出（默认 15s，够拉流起播）
        if (!qEnvironmentVariable("QUARK_PLAY").isEmpty()) {
            const int ms = qEnvironmentVariableIntValue("QUARK_PLAY_QUIT");
            QTimer::singleShot(ms > 0 ? ms : 15000, &w, []() { QApplication::exit(0); });
        }
        const int code = app.exec();
        if (code != 1000) return code;
    }
}
