#include <QStringView>
#include "qrlogindialog.h"

#include "quarkapi.h"
#include "qrcodegen.hpp"

#include <QDateTime>
#include <QFile>
#include <QImage>
#include <QLabel>
#include <QPixmap>
#include <QStandardPaths>
#include <QTextStream>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <cstring>

using namespace Qt::StringLiterals;

using qrcodegen::QrCode;

QrLoginDialog::QrLoginDialog(QuarkApi *api, QWidget *parent)
    : QDialog(parent), m_api(api)
{
    setWindowTitle(u"夸克网盘 - 扫码登录"_s);
    setMinimumSize(360, 430);

    auto *layout = new QVBoxLayout(this);
    m_qrLabel = new QLabel;
    m_qrLabel->setAlignment(Qt::AlignCenter);
    m_qrLabel->setMinimumSize(300, 300);

    m_statusLabel = new QLabel(u"正在获取二维码…"_s);
    m_statusLabel->setAlignment(Qt::AlignCenter);
    m_statusLabel->setWordWrap(true);

    auto *hint = new QLabel(u"打开手机「夸克 App」→ 扫一扫，扫描二维码并确认登录"_s);
    hint->setAlignment(Qt::AlignCenter);
    hint->setWordWrap(true);
    hint->setStyleSheet(u"color: #666;"_s);

    layout->addSpacing(12);
    layout->addWidget(m_qrLabel);
    layout->addWidget(m_statusLabel);
    layout->addSpacing(8);
    layout->addWidget(hint);
    layout->addSpacing(12);

    m_pollTimer = new QTimer(this);
    m_pollTimer->setInterval(2000);
    connect(m_pollTimer, &QTimer::timeout, this, &QrLoginDialog::poll);

    startNewQr();
}

void QrLoginDialog::startNewQr()
{
    m_statusLabel->setText(u"正在获取二维码…"_s);
    m_api->requestQrToken([this](bool ok, const QString &tokenOrError) {
        if (!ok) {
            m_statusLabel->setText(u"获取二维码失败："_s + tokenOrError + u"\n5 秒后重试…"_s);
            QTimer::singleShot(5000, this, &QrLoginDialog::startNewQr);
            return;
        }
        m_token = tokenOrError;
        // 二维码内容：手机夸克扫码后打开确认页
        const QString qrText = u"https://su.quark.cn/4_eMHBJ?token=%1&client_id=532&ssb=weblogin&"_s
                               .arg(QString::fromUtf8(QUrl::toPercentEncoding(m_token)))
                             + u"uc_param_str=&uc_biz_str=S%3Acustom%7COPT%3ASAREA%400%7COPT%3AIMMERSIVE%401%7COPT%3ABACK_BTN_STYLE%400"_s;
        m_qrLabel->setPixmap(QPixmap::fromImage(renderQr(qrText)).scaled(
            280, 280, Qt::KeepAspectRatio, Qt::FastTransformation));
        m_statusLabel->setText(u"等待扫码…"_s);
        m_pollTimer->start();
    });
}

// 扫码成功后先打宽松端点（/member）验证登录态：
// 每个响应都会 Set-Cookie 轮转 __puus，首次 401 后二次常可过
void QrLoginDialog::verifyThenAccept(int attempt)
{
    m_api->fetchMember([this, attempt](const ApiResult &r) {
        const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
        if (r.ok) {
            m_statusLabel->setText(u"登录成功！"_s);
            QTimer::singleShot(300, this, &QDialog::accept);
            return;
        }
        // 诊断日志：失败原因 + 当前 Cookie 名单（供离线分析）
        {
            QFile log(dir + u"/login-debug.log"_s);
            if (log.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
                QTextStream s(&log);
                s << QDateTime::currentDateTime().toString(Qt::ISODate)
                  << u" 验证失败(第 "_s << (attempt + 1) << u" 次): "_s << r.error
                  << u" | cookies: "_s << m_api->cookieNames().join(u", "_s) << u"\n"_s;
            }
        }
        qWarning() << "登录态验证失败:" << r.error << "cookies:" << m_api->cookieNames();
        if (attempt + 1 < 3) {
            m_statusLabel->setText(u"正在同步登录态（%1/3）…"_s.arg(attempt + 2));
            QTimer::singleShot(1000, this, [this, attempt]() { verifyThenAccept(attempt + 1); });
            return;
        }
        // 三次都不过：保存诊断副本、清掉未认可的登录态（避免下次启动又被弹"已过期"），换码重来
        m_api->saveSessionTo(dir + u"/login-debug-session.json"_s);
        m_api->clearSession();
        m_statusLabel->setText(u"登录态未被服务器认可（已记录诊断日志），请重新扫码。"_s);
        QTimer::singleShot(1500, this, &QrLoginDialog::startNewQr);
    });
}

void QrLoginDialog::poll()
{    m_api->pollQrStatus(m_token, [this](int state, const QString &msg) {
        switch (state) {
        case 0: // 等待/已扫码
            if (!msg.isEmpty()) m_statusLabel->setText(msg);
            break;
        case 1: // 登录成功，Cookie 已入袋并持久化
            m_pollTimer->stop();
            m_statusLabel->setText(u"登录成功，正在同步登录态…"_s);
            verifyThenAccept();
            break;
        default: // 过期/失效 → 换新码
            m_pollTimer->stop();
            if (++m_expireCount >= kMaxRegen) {
                m_statusLabel->setText(u"二维码多次失效，请稍后重试。"_s);
            } else {
                m_statusLabel->setText(u"二维码已过期，正在刷新…"_s);
                QTimer::singleShot(600, this, &QrLoginDialog::startNewQr);
            }
        }
    });
}

QImage QrLoginDialog::renderQr(const QString &text)
{
    try {
        const QrCode qr = QrCode::encodeText(text.toUtf8().constData(), QrCode::Ecc::MEDIUM);
        const int border = 4;
        const int scale = 12;   // 每模块 12px，280 显示尺寸下缩放仍清晰
        const int size = qr.getSize() + border * 2;
        // Grayscale8：不用 Format_Mono（空颜色表在 Qt6 下转 QPixmap 会整图变黑，实测）
        QImage img(size * scale, size * scale, QImage::Format_Grayscale8);
        img.fill(255);
        for (int y = 0; y < qr.getSize(); ++y)
            for (int x = 0; x < qr.getSize(); ++x)
                if (qr.getModule(x, y))
                    for (int dy = 0; dy < scale; ++dy)
                        memset(img.scanLine((y + border) * scale + dy) + (x + border) * scale,
                               0, size_t(scale));
        return img;
    } catch (const std::exception &e) {
        m_statusLabel->setText(u"二维码生成失败："_s + QString::fromUtf8(e.what()));
        return {};
    }
}
