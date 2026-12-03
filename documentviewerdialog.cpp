#include "documentviewerdialog.h"
#include "quarkapi.h"

#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>

using namespace Qt::StringLiterals;

DocumentViewerDialog::DocumentViewerDialog(QuarkApi *api, const QString &fid,
                                           const QString &title, QWidget *parent)
    : QDialog(parent), m_api(api), m_fid(fid)
{
    setWindowTitle(title + u" - 夸克网盘"_s);
    setAttribute(Qt::WA_DeleteOnClose);
    resize(900, 950);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(8, 8, 8, 8);
    root->setSpacing(6);

    // 顶部工具条
    auto *bar = new QHBoxLayout;
    auto *nameLbl = new QLabel(title);
    nameLbl->setStyleSheet(u"font-weight:600;"_s);
    m_prevBtn = new QPushButton(u"◀"_s);
    m_nextBtn = new QPushButton(u"▶"_s);
    m_pageLabel = new QLabel(u"- / -"_s);
    auto *zoomOut = new QPushButton(u"−"_s);
    auto *fitBtn = new QPushButton(u"适应"_s);
    auto *zoomIn = new QPushButton(u"+"_s);
    auto *closeBtn = new QPushButton(u"关闭"_s);
    for (auto *b : {m_prevBtn, m_nextBtn, zoomOut, fitBtn, zoomIn, closeBtn})
        b->setFixedWidth(b == zoomOut || b == zoomIn ? 34 : 56);
    m_prevBtn->setEnabled(false);
    m_nextBtn->setEnabled(false);
    bar->addWidget(nameLbl, 1);
    bar->addWidget(m_prevBtn);
    bar->addWidget(m_pageLabel);
    bar->addWidget(m_nextBtn);
    bar->addSpacing(8);
    bar->addWidget(zoomOut);
    bar->addWidget(fitBtn);
    bar->addWidget(zoomIn);
    bar->addSpacing(8);
    bar->addWidget(closeBtn);
    root->addLayout(bar);

    // 页图区（可滚动）
    auto *scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setAlignment(Qt::AlignHCenter | Qt::AlignTop);
    scroll->setStyleSheet(u"background:#525659;"_s);
    m_view = new QLabel(u"正在请求预览…"_s);
    m_view->setAlignment(Qt::AlignCenter);
    m_view->setStyleSheet(u"color:#E5E7EB;"_s);
    scroll->setWidget(m_view);
    root->addWidget(scroll, 1);

    m_status = new QLabel(u"正在转换文档…"_s);
    m_status->setStyleSheet(u"color:#6B7280; font-size:12px;"_s);
    root->addWidget(m_status);

    connect(closeBtn, &QPushButton::clicked, this, &QDialog::close);
    connect(m_prevBtn, &QPushButton::clicked, this, [this]() { stepPage(-1); });
    connect(m_nextBtn, &QPushButton::clicked, this, [this]() { stepPage(1); });
    connect(zoomIn, &QPushButton::clicked, this, [this]() { setScale(m_scale * 1.2); });
    connect(zoomOut, &QPushButton::clicked, this, [this]() { setScale(m_scale / 1.2); });
    connect(fitBtn, &QPushButton::clicked, this, &DocumentViewerDialog::fitWindow);

    fetchPages();
}

void DocumentViewerDialog::fetchPages()
{
    m_api->fetchDocPreviewPages(m_fid, [this](bool ok, const QJsonArray &arr,
                                              const QString &status, const QString &err) {
        if (!ok) {
            m_status->setText(u"预览失败：%1"_s.arg(err));
            m_view->setText(u"预览失败"_s);
            return;
        }
        QList<Page> pages;
        for (const auto &v : arr) {
            const QJsonObject o = v.toObject();
            Page p;
            p.page = o.value(u"page"_s).toInt();
            p.url = o.value(u"img_url"_s).toString();
            p.w = o.value(u"page_width"_s).toInt();
            p.h = o.value(u"page_height"_s).toInt();
            if (p.page > 0 && !p.url.isEmpty()) pages.append(p);
        }
        std::sort(pages.begin(), pages.end(),
                  [](const Page &a, const Page &b) { return a.page < b.page; });

        if (!pages.isEmpty()) {
            m_pages = pages;
            if (m_cur > m_pages.size()) m_cur = 1;
            m_pageLabel->setText(u"%1 / %2"_s.arg(m_cur).arg(m_pages.size()));
            if (!m_imageReady) showPage(m_cur);
        }

        const bool done = (status == u"SUCCESS"_s);
        if (!done) {
            if (++m_pollCount < 40) {
                m_status->setText(pages.isEmpty() ? u"服务端转码中…"_s
                                                  : u"继续转换其余页面…"_s);
                QTimer::singleShot(1500, this, [this]() { fetchPages(); });
            } else {
                m_status->setText(u"转码超时，请稍后重试"_s);
            }
        } else if (pages.isEmpty()) {
            m_status->setText(u"该文件暂不支持预览"_s);
            m_view->setText(u"暂不支持预览此文件"_s);
        } else {
            m_status->clear();
        }
    });
}

void DocumentViewerDialog::showPage(int page)
{
    if (m_pages.isEmpty()) return;
    m_cur = std::clamp(page, 1, int(m_pages.size()));
    m_pageLabel->setText(u"%1 / %2"_s.arg(m_cur).arg(m_pages.size()));
    m_prevBtn->setEnabled(m_cur > 1);
    m_nextBtn->setEnabled(m_cur < m_pages.size());

    if (m_cache.contains(m_cur)) {
        m_imageReady = true;
        applyScale();
        return;
    }
    m_imageReady = false;
    m_status->setText(u"加载第 %1 页…"_s.arg(m_cur));
    const int want = m_cur;
    const QString url = m_pages[m_cur - 1].url;
    m_api->downloadImage(url, [this, want](const QImage &img) {
        if (want != m_cur) return;   // 已翻页，丢弃
        if (img.isNull()) {
            m_status->setText(u"第 %1 页加载失败"_s.arg(want));
            return;
        }
        m_cache.insert(want, img);
        m_imageReady = true;
        m_status->clear();
        applyScale();
        if (!m_fitted) {
            m_fitted = true;
            fitWindow();   // 首张加载后自动适应窗口宽度
        }
    });
}

void DocumentViewerDialog::applyScale()
{
    if (!m_imageReady || !m_cache.contains(m_cur)) return;
    const QImage &img = m_cache[m_cur];
    int w = int(img.width() * m_scale);
    if (w < 80) w = 80;
    m_view->setPixmap(QPixmap::fromImage(
        img.scaledToWidth(w, Qt::SmoothTransformation)));
}

void DocumentViewerDialog::setScale(double s)
{
    m_scale = std::clamp(s, 0.1, 4.0);
    applyScale();
}

void DocumentViewerDialog::fitWindow()
{
    if (!m_imageReady || !m_cache.contains(m_cur)) return;
    const QImage &img = m_cache[m_cur];
    if (img.width() <= 0) return;
    // 视口宽度（去掉滚动条与边距）
    const int avail = m_view->parentWidget() ? m_view->parentWidget()->width() - 24
                                             : width() - 40;
    setScale(double(avail) / img.width());
}

void DocumentViewerDialog::stepPage(int delta)
{
    if (m_pages.isEmpty()) return;
    showPage(m_cur + delta);
}

void DocumentViewerDialog::keyPressEvent(QKeyEvent *e)
{
    switch (e->key()) {
    case Qt::Key_Left:
    case Qt::Key_PageUp:
        stepPage(-1);
        return;
    case Qt::Key_Right:
    case Qt::Key_PageDown:
    case Qt::Key_Space:
        stepPage(1);
        return;
    case Qt::Key_Plus:
    case Qt::Key_Equal:
        setScale(m_scale * 1.2);
        return;
    case Qt::Key_Minus:
        setScale(m_scale / 1.2);
        return;
    default:
        break;
    }
    QDialog::keyPressEvent(e);
}