#pragma once

#include <QDialog>
#include <QHash>
#include <QImage>
#include <QList>
#include <QString>

class QLabel;
class QPushButton;
class QScrollArea;
class QuarkApi;

/*
 * 文档预览：服务端把 PDF/Office 等转码成整页 JPEG。
 *   POST /1/clouddrive/doc/preview_image {fid}
 *     → data.page_images[{page, img_url, page_width, page_height}] + trans_status
 * 转码中(RUNNING)自动轮询；页图需登录 Cookie，走 QuarkApi::downloadImage 并缓存。
 * 支持 上一页/下一页、方向键翻页、缩放/适应窗口。
 */
class DocumentViewerDialog : public QDialog {
    Q_OBJECT
public:
    DocumentViewerDialog(QuarkApi *api, const QString &fid, const QString &title,
                         QWidget *parent = nullptr);

protected:
    void keyPressEvent(QKeyEvent *e) override;

private:
    struct Page {
        int page = 0;
        QString url;
        int w = 0;
        int h = 0;
    };
    void fetchPages();
    void showPage(int page);
    void applyScale();
    void setScale(double s);
    void fitWindow();
    void stepPage(int delta);

    QuarkApi *m_api;
    QString m_fid;
    QList<Page> m_pages;
    QHash<int, QImage> m_cache;
    int m_cur = 1;
    double m_scale = 1.0;
    bool m_imageReady = false;
    bool m_fitted = false;    // 首张加载后自动适应一次
    int m_pollCount = 0;
    QLabel *m_view = nullptr;
    QLabel *m_pageLabel = nullptr;
    QLabel *m_status = nullptr;
    QPushButton *m_prevBtn = nullptr;
    QPushButton *m_nextBtn = nullptr;
};