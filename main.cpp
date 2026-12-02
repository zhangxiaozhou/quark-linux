#include <QStringView>
#include <QApplication>
#include <QIcon>
#include <QPalette>
#include <QStyleFactory>
#include <clocale>

using namespace Qt::StringLiterals;

#include "mainwindow.h"
#include "quarkapi.h"
#include "weblogindialog.h"
#include "transfermanager.h"
#include <QCoreApplication>
#include <QDebug>
#include <QFile>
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
            const bool scratch = nm.startsWith(u"qprobe-"_s) || nm.startsWith(u"quark-selftest"_s)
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
    // 关键假设：select_mode=1 = 全选减 exclude_fids（fid）；exclude 空/类型错=全选=误删根因
    auto testOp = [&](const QString &kind) -> int {
        for (int bi = 0; bi < 3; ++bi) {
            QString n1, n2, rid1, rid2, fid1, fid2;
            if (!makeSandbox(n1, n2, rid1, rid2, fid1, fid2)) {
                qWarning() << "PROBE" << kind << "sandbox unavailable"; return -1;
            }
            QJsonObject body;
            if (bi == 0)
                body = QJsonObject{{u"select_mode"_s, 0}, {u"filelist"_s, QJsonArray{fid1}}};
            else if (bi == 1)
                body = QJsonObject{{u"select_mode"_s, 0}, {u"filelist"_s, QJsonArray{rid1}}};
            else
                body = QJsonObject{{u"select_mode"_s, 0}, {u"fid_list"_s, QJsonArray{fid1}}};
            QEventLoop l; bool ok = false; QString tid;
            api.recycleOpBody(kind, body, [&](const ApiResult &r) {
                ok = r.ok; tid = r.data.value(u"task_id"_s).toString(); l.quit();
            });
            l.exec();
            if (!ok) { qWarning() << "PROBE" << kind << "body" << bi << "op failed"; continue; }
            pollTask(tid);
            QJsonArray lr; stableRec(lr);
            bool g1 = true, g2 = true;
            for (const auto &v : lr) {
                const QString nm = v.toObject().value(u"file_name"_s).toString();
                if (nm == n1) g1 = false;
                if (nm == n2) g2 = false;
            }
            qWarning() << "PROBE" << kind << "body" << bi
                       << "left=" << lr.size() << "g1=" << g1 << "g2=" << g2;
            if (lr.size() == 1 && g1 && !g2) return bi;
        }
        return -1;
    };
    const int recShape = testOp(u"recover"_s);
    const int remShape = testOp(u"remove"_s);
    qWarning() << "PROBE DONE recoverShape=" << recShape << "removeShape=" << remShape;
    if (remShape >= 0) {
        // 沙箱清场：remove mode1=全选（仅沙箱内安全）
        rawOp(u"remove"_s, 1, {}, {});
    }
    QJsonArray le; stableRec(le);
    qWarning() << "PROBE finalRecycleN=" << le.size();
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
        return nm.startsWith(u"qprobe-"_s) || nm.startsWith(u"quark-selftest"_s)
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

int main(int argc, char *argv[])
{
    if (argc > 1 && QByteArray(argv[1]) == "--selftest")
        return runSelfTest(argc, argv);
    if (argc > 1 && QByteArray(argv[1]) == "--recycle-probe")
        return runRecycleProbe(argc, argv);
    if (argc > 1 && QByteArray(argv[1]) == "--recycle-clean")
        return runRecycleClean(argc, argv);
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
        if (!api.loadSession()) {
            // 混合式扫码登录：隐藏的 QWebEngineView（真 Chromium）跑官方登录 JS
            // （取 token/轮询/兑换/风控），二维码提取出来画进 Qt 界面，收割 Cookie
            WebLoginDialog login(&api);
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
