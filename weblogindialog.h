#pragma once

#include <QDialog>
#include <QMap>
#include <QNetworkCookie>

#include "curlhttp.h"

class QWebEngineView;
class QFrame;
class QLabel;
class QPushButton;
class QTimer;
class QuarkApi;

/*
 * 混合式扫码登录：登录流程用真浏览器上下文，界面全部自绘。
 *
 * - 隐藏的 QWebEngineView（真 Chromium）加载 pan.quark.cn，官方页面自己的 JS
 *   完成取 token、渲染二维码、轮询、st 兑换、风控——上下文 100% 真实；
 * - 界面不显示官方页面：每 500ms 用 runJavaScript 从页面把二维码图提取出来
 *   （canvas toDataURL），画到 Qt 自己的标签上，文字提示也都是 Qt 的；
 * - Cookie 从 off-the-record profile 的 CookieStore 收割（__puus 出现即登录成功），
 *   稳定后注入 QuarkApi 并打 /member 验证。
 *
 * 隐藏页停在窗口可视区外（保持 Chromium 可见状态不节流定时器）；
 * 若 15s 内提取不到二维码（官网改版等），自动回退为嵌入完整网页保底登录。
 */
class WebLoginDialog : public QDialog {
    Q_OBJECT
public:
    explicit WebLoginDialog(QuarkApi *api, QWidget *parent = nullptr);

private:
    void onCookieAdded(const QNetworkCookie &cookie);
    void tryFinish();          // __puus 出现并稳定后：注入 + /member 验证
    void extractTick();        // 从页面提取二维码图 + 状态文本
    void fallbackToFullPage(); // 提取失败：嵌入完整网页保底

    QuarkApi *m_api;
    QWebEngineView *m_view = nullptr;   // 隐藏在窗外跑官方登录逻辑
    QFrame *m_card = nullptr;           // 二维码白卡
    QLabel *m_qrLabel = nullptr;
    QLabel *m_status = nullptr;
    QLabel *m_hint = nullptr;
    QPushButton *m_retryBtn = nullptr;  // 页面加载失败时出现
    QTimer *m_settle = nullptr;         // __puus 出现后等网页自身轮转稳定（1s 走秒）
    int m_settleSec = 0;                // 倒计时秒数（轮转重置）
    QTimer *m_extractTimer = nullptr;
    CurlHttp m_imgHttp;                 // 二维码是图片 URL 而非 dataURL 时的兜底下载
    bool m_finished = false;
    bool m_fallback = false;
    int m_noQrTicks = 0;
    QString m_lastQr;                   // 上次提取的二维码（变了就换图）
    QMap<QByteArray, QNetworkCookie> m_cookies;   // .quark.cn 域
};
