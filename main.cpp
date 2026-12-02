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

int main(int argc, char *argv[])
{
    if (argc > 1 && QByteArray(argv[1]) == "--selftest")
        return runSelfTest(argc, argv);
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
