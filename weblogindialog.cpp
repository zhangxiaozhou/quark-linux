#include <QStringView>
#include "weblogindialog.h"

#include "quarkapi.h"

#include <QApplication>
#include <QDateTime>
#include <QFile>
#include <QFrame>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPixmap>
#include <QPushButton>
#include <QStandardPaths>
#include <QTimer>
#include <QVBoxLayout>
#include <QWebEngineCookieStore>
#include <QWebEnginePage>
#include <QWebEngineProfile>
#include <QWebEngineView>

using namespace Qt::StringLiterals;

// 状态行配色
static const QString kStInfo = u"font-size: 12px; color: #6B7280;"_s;
static const QString kStBusy = u"font-size: 12px; color: #4C84FF;"_s;
static const QString kStErr  = u"font-size: 12px; color: #DC2626;"_s;

// 只读提取登录卡片信息（不改任何样式，React 安全）：
// - qr：卡片里最大图片（二维码 ≥100px，滤掉图标）的 dataURL
//        （canvas 直接 toDataURL；img 经离屏 canvas 转换，跨域污染则退回 src）
// - st：卡片可见文本（检测「扫描成功 / 已失效」状态用）
static const char kExtractJs[] = R"((function(){
  try {
    var best = null, bestLen = 1e9;
    var els = document.querySelectorAll('div,section');
    for (var i = 0; i < els.length; ++i) {
      var t = els[i].innerText || '';
      if (t.indexOf('扫码') >= 0 && t.indexOf('登录') >= 0 && t.length < bestLen) {
        best = els[i]; bestLen = t.length;
      }
    }
    if (!best) return {qr: '', st: ''};
    var ims = best.querySelectorAll('img, canvas');
    var big = null, bigA = 0;
    for (var j = 0; j < ims.length; ++j) {
      var w = ims[j].clientWidth || ims[j].width, h = ims[j].clientHeight || ims[j].height;
      if (w * h > bigA) { big = ims[j]; bigA = w * h; }
    }
    var qr = '';
    if (big && bigA >= 10000) {
      if (big.tagName === 'CANVAS') {
        qr = big.toDataURL('image/png');
      } else {
        try {
          var c = document.createElement('canvas');
          c.width = big.naturalWidth || big.width || 280;
          c.height = big.naturalHeight || big.height || 280;
          c.getContext('2d').drawImage(big, 0, 0);
          qr = c.toDataURL('image/png');
        } catch (e) { qr = big.src || ''; }
      }
    }
    var st = (best.innerText || '').replace(/\s+/g, ' ').slice(0, 80);
    return {qr: qr, st: st};
  } catch (e) { return {qr: '', st: 'err:' + (e && e.message ? e.message : e)}; }
})())";

WebLoginDialog::WebLoginDialog(QuarkApi *api, QWidget *parent)
    : QDialog(parent), m_api(api)
{
    setWindowTitle(u"夸克网盘 - 登录"_s);
    setObjectName(u"loginRoot"_s);
    setStyleSheet(uR"(
        QDialog#loginRoot { background: #F5F6F8; }
        QLabel#brandLogo {
            background: #4C84FF; border-radius: 10px; color: #FFFFFF;
            font-size: 20px; font-weight: 700;
        }
        QLabel#brandName { font-size: 18px; font-weight: 700; color: #1F2329; }
        QLabel#brandSub  { font-size: 12px; color: #9CA3AF; }
        QFrame#qrCard { background: #FFFFFF; border-radius: 12px; }
        QLabel#qrHint { color: #9CA3AF; font-size: 11px; }
    )"_s);
    resize(400, 560);

    auto *lay = new QVBoxLayout(this);
    lay->setContentsMargins(20, 18, 20, 12);
    lay->setSpacing(10);

    // 品牌行（居中）
    auto *brand = new QWidget;
    auto *bl = new QHBoxLayout(brand);
    bl->setContentsMargins(0, 0, 0, 0);
    bl->setSpacing(8);
    auto *logo = new QLabel(u"夸"_s);
    logo->setObjectName(u"brandLogo"_s);
    logo->setFixedSize(34, 34);
    logo->setAlignment(Qt::AlignCenter);
    auto *name = new QLabel(u"夸克网盘"_s);
    name->setObjectName(u"brandName"_s);
    auto *sub = new QLabel(u"· Linux 客户端"_s);
    sub->setObjectName(u"brandSub"_s);
    bl->addStretch();
    bl->addWidget(logo);
    bl->addWidget(name);
    bl->addWidget(sub);
    bl->addStretch();
    lay->addWidget(brand);

    // 二维码白卡（图由隐藏页提取，画进 Qt 标签）
    m_card = new QFrame;
    m_card->setObjectName(u"qrCard"_s);
    auto *cl = new QVBoxLayout(m_card);
    cl->setContentsMargins(20, 20, 20, 20);
    m_qrLabel = new QLabel(u"正在加载二维码…"_s);
    m_qrLabel->setAlignment(Qt::AlignCenter);
    m_qrLabel->setMinimumSize(280, 280);
    m_qrLabel->setStyleSheet(u"color: #9CA3AF; font-size: 13px; border: none;"_s);
    cl->addWidget(m_qrLabel);
    lay->addWidget(m_card, 1, Qt::AlignCenter);

    // 状态行 + 重试按钮（页面加载失败时才出现）
    m_status = new QLabel(u"正在加载登录页…"_s);
    m_status->setStyleSheet(kStInfo);
    m_status->setAlignment(Qt::AlignCenter);
    m_status->setWordWrap(true);
    m_retryBtn = new QPushButton(u"重试"_s);
    m_retryBtn->setStyleSheet(uR"(
        QPushButton {
            border: 1px solid #D5D9E0; border-radius: 6px; padding: 4px 14px;
            background: #FFFFFF; color: #374151; font-size: 12px;
        }
        QPushButton:hover { border-color: #4C84FF; color: #4C84FF; }
    )"_s);
    m_retryBtn->hide();
    connect(m_retryBtn, &QPushButton::clicked, this, [this]() {
        m_retryBtn->hide();
        m_status->setStyleSheet(kStBusy);
        m_status->setText(u"正在重新加载登录页…"_s);
        m_view->reload();
    });
    auto *bottom = new QHBoxLayout;
    bottom->setContentsMargins(0, 0, 0, 0);
    bottom->addWidget(m_status, 1);
    bottom->addWidget(m_retryBtn);
    lay->addLayout(bottom);

    // 协议提示（自绘文字）
    m_hint = new QLabel(u"登录即代表同意《服务协议》《隐私政策》"_s);
    m_hint->setObjectName(u"qrHint"_s);
    m_hint->setAlignment(Qt::AlignCenter);
    lay->addWidget(m_hint);

    // 隐藏的官方登录页：停在窗口可视区外——Qt 视角保持“可见”，
    // Chromium 不节流页面定时器（其轮询/兑换 JS 才能正常跑）
    m_view = new QWebEngineView(this);
    m_view->setGeometry(-4000, 0, 1100, 800);
    auto *profile = new QWebEngineProfile(this);   // off-the-record：对话框销毁即清
    auto *page = new QWebEnginePage(profile, this);
    m_view->setPage(page);
    connect(m_view, &QWebEngineView::loadFinished, this, [this](bool ok) {
        if (!ok) {
            m_status->setStyleSheet(kStErr);
            m_status->setText(u"页面加载失败，请检查网络"_s);
            m_retryBtn->show();
            return;
        }
        m_retryBtn->hide();
        m_status->setStyleSheet(kStInfo);
        m_status->setText(u"请打开夸克 App 扫一扫"_s);
    });
    auto *store = profile->cookieStore();
    connect(store, &QWebEngineCookieStore::cookieAdded, this, &WebLoginDialog::onCookieAdded);
    m_view->load(QUrl(u"https://pan.quark.cn"_s));

    // 提取器：500ms 一次，把页面里的二维码搬到我们自己的标签上
    m_extractTimer = new QTimer(this);
    m_extractTimer->setInterval(500);
    connect(m_extractTimer, &QTimer::timeout, this, &WebLoginDialog::extractTick);
    m_extractTimer->start();

    // 无头 UI 验证出口：QUARK_LOGIN_SHOT=路径 → 8s 后截登录窗并退出（等二维码渲染）
    const QString shot = qEnvironmentVariable("QUARK_LOGIN_SHOT");
    if (!shot.isEmpty()) {
        QTimer::singleShot(8000, this, [this, shot]() {
            grab().save(shot);
            QApplication::exit(0);
        });
    }
}

void WebLoginDialog::extractTick()
{
    m_view->page()->runJavaScript(QString::fromUtf8(kExtractJs), [this](const QVariant &v) {
        const QVariantMap m = v.toMap();
        const QString qr = m.value(u"qr"_s).toString();
        const QString st = m.value(u"st"_s).toString();
        auto showQr = [this](const QImage &img) {
            m_qrLabel->setPixmap(QPixmap::fromImage(img).scaled(
                280, 280, Qt::KeepAspectRatio, Qt::SmoothTransformation));
            m_status->setStyleSheet(kStInfo);
            m_status->setText(u"请打开夸克 App 扫一扫"_s);
        };
        if (!qr.isEmpty() && qr != m_lastQr) {
            m_lastQr = qr;
            m_noQrTicks = 0;
            if (qr.startsWith(u"data:"_s)) {
                const int comma = qr.indexOf(u","_s);
                QImage img;
                if (comma > 0 && img.loadFromData(QByteArray::fromBase64(
                        QStringView(qr).sliced(comma + 1).toUtf8())))
                    showQr(img);
            } else if (qr.startsWith(u"http"_s)) {
                // 跨域图片拿不到 dataURL：直接按 URL 下载图片
                m_imgHttp.get(QUrl(qr), {}, [this, showQr](const HttpResult &r) {
                    QImage img;
                    if (r.status == 200 && img.loadFromData(r.body))
                        showQr(img);
                });
            }
        } else if (qr.isEmpty()) {
            // 官网改版等导致提取不到 → 15s 后保底切换完整网页
            if (++m_noQrTicks > 30)
                fallbackToFullPage();
        }
        // 页面状态文本（扫码成功等）反映到我们自己的状态行
        if (!m_fallback) {
            if (st.contains(u"扫描成功"_s) || st.contains(u"已扫码"_s)) {
                m_status->setStyleSheet(kStBusy);
                m_status->setText(u"已扫码，请在手机上确认登录"_s);
            } else if (st.contains(u"失效"_s) || st.contains(u"过期"_s)) {
                m_status->setStyleSheet(kStInfo);
                m_status->setText(u"二维码已过期，请稍候自动刷新…"_s);
            }
        }
    });
}

void WebLoginDialog::fallbackToFullPage()
{
    if (m_fallback)
        return;
    m_fallback = true;
    m_extractTimer->stop();
    // 网页从窗外停泊位移回卡片位置，几何交给布局管理器
    m_view->setGeometry(QRect());
    qobject_cast<QVBoxLayout *>(layout())->replaceWidget(m_card, m_view);
    m_card->hide();
    m_view->show();
    m_status->setStyleSheet(kStInfo);
    m_status->setText(u"未能提取二维码，已切换为完整网页登录"_s);
}

void WebLoginDialog::onCookieAdded(const QNetworkCookie &cookie)
{
    if (!cookie.domain().endsWith(u"quark.cn"_s))
        return;
    m_cookies.insert(cookie.name(), cookie);
    // 登录态主 Cookie 出现：等 3s 让网页自身的后续请求轮转/补全其它 Cookie。
    // 倒计时显示出来——不然用户以为扫码没生效
    if (cookie.name() == QByteArrayLiteral("__puus")) {
        if (!m_settle) {
            m_settle = new QTimer(this);
            m_settle->setInterval(1000);
            connect(m_settle, &QTimer::timeout, this, [this]() {
                if (--m_settleSec > 0) {
                    m_status->setStyleSheet(kStBusy);
                    m_status->setText(u"登录成功，正在进入（%1s）…"_s.arg(m_settleSec));
                } else {
                    m_settle->stop();
                    tryFinish();
                }
            });
        }
        m_settleSec = 3;   // 每次轮转都重新计时
        m_status->setStyleSheet(kStBusy);
        m_status->setText(u"登录成功，正在进入（3s）…"_s);
        m_settle->start();
    }
}

void WebLoginDialog::tryFinish()
{
    if (m_finished || !m_cookies.contains(QByteArrayLiteral("__puus")))
        return;
    m_finished = true;
    m_status->setStyleSheet(kStBusy);
    m_status->setText(u"检测到登录态，正在验证…"_s);
    m_api->loadCookies(m_cookies.values());
    m_api->fetchMember([this](const ApiResult &r) {
        if (r.ok) {
            accept();
            return;
        }
        m_finished = false;
        m_status->setStyleSheet(kStErr);
        m_status->setText(u"登录态验证失败："_s + r.error + u"，请重新登录"_s);
    });
}
