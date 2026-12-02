#pragma once

#include <QDialog>

class QLabel;
class QTimer;
class QuarkApi;

// 扫码登录对话框：显示二维码 + 2s 轮询，成功后 Cookie 已写入 QuarkApi
class QrLoginDialog : public QDialog {
    Q_OBJECT
public:
    explicit QrLoginDialog(QuarkApi *api, QWidget *parent = nullptr);

private slots:
    void startNewQr();
    void poll();

private:
    // 扫码成功后先打宽松端点验证（drive-pc 会 Set-Cookie 轮转/补发 __puus），
    // 失败重试；三次不过关不进主窗口，留诊断日志后换码
    void verifyThenAccept(int attempt = 0);
    QImage renderQr(const QString &text);   // Grayscale8，模块×12px

    QuarkApi *m_api;
    QLabel *m_qrLabel = nullptr;
    QLabel *m_statusLabel = nullptr;
    QTimer *m_pollTimer = nullptr;
    QString m_token;
    int m_expireCount = 0;
    static constexpr int kMaxRegen = 6;
};
