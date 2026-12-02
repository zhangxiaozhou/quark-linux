#include "imageviewerdialog.h"

#include "quarkapi.h"

#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPixmap>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>
#include <QWheelEvent>

using namespace Qt::StringLiterals;

ImageViewerDialog::ImageViewerDialog(QuarkApi *api, const QList<ImageEntry> &entries, int pos,
                                     QWidget *parent)
    : QDialog(parent), m_api(api), m_entries(entries), m_pos(pos)
{
    setWindowTitle(u"图片查看"_s);
    setWindowState(windowState() | Qt::WindowMaximized);
    setStyleSheet(u"background:#1a1a1a;"_s);

    m_canvas = new QLabel;
    m_canvas->setAlignment(Qt::AlignCenter);
    m_canvas->setStyleSheet(u"background:transparent;"_s);

    m_scroll = new QScrollArea;
    m_scroll->setWidget(m_canvas);
    m_scroll->setWidgetResizable(false);
    m_scroll->setAlignment(Qt::AlignCenter);
    m_scroll->setStyleSheet(u"QScrollArea{border:none;background:transparent;}"_s);
    m_scroll->setAttribute(Qt::WA_TransparentForMouseEvents, false);

    m_title = new QLabel;
    m_title->setStyleSheet(u"color:#ddd; font-size:13px;"_s);
    m_title->setAlignment(Qt::AlignCenter);

    m_hint = new QLabel;
    m_hint->setStyleSheet(u"color:#999; font-size:14px;"_s);
    m_hint->setAlignment(Qt::AlignCenter);

    m_prevBtn = new QPushButton(u"‹ 上一张"_s);
    m_nextBtn = new QPushButton(u"下一张 ›"_s);
    for (auto *b : {m_prevBtn, m_nextBtn}) {
        b->setFlat(true);
        b->setStyleSheet(u"color:#ddd; border:1px solid #555; padding:4px 10px;"_s);
    }
    auto *zoomOut = new QPushButton(u"－"_s);
    auto *zoomIn = new QPushButton(u"＋"_s);
    auto *fitBtn = new QPushButton(u"适应"_s);
    auto *rotBtn = new QPushButton(u"旋转"_s);
    for (auto *b : {zoomOut, zoomIn, fitBtn, rotBtn}) {
        b->setFlat(true);
        b->setStyleSheet(u"color:#ddd; border:1px solid #555; padding:4px 10px;"_s);
    }
    connect(zoomOut, &QPushButton::clicked, this, [this] { setScale(m_scale / 1.25); });
    connect(zoomIn, &QPushButton::clicked, this, [this] { setScale(m_scale * 1.25); });
    connect(fitBtn, &QPushButton::clicked, this, [this] { fitWindow(); });
    connect(rotBtn, &QPushButton::clicked, this, [this] {
        if (m_img.isNull()) return;
        QTransform t;
        t.rotate(90);
        m_img = m_img.transformed(t);
        applyImage();
    });
    connect(m_prevBtn, &QPushButton::clicked, this, [this] { load(m_pos - 1); });
    connect(m_nextBtn, &QPushButton::clicked, this, [this] { load(m_pos + 1); });

    auto *ctrl = new QHBoxLayout;
    ctrl->addStretch(1);
    ctrl->addWidget(m_prevBtn);
    ctrl->addWidget(zoomOut);
    ctrl->addWidget(fitBtn);
    ctrl->addWidget(zoomIn);
    ctrl->addWidget(rotBtn);
    ctrl->addWidget(m_nextBtn);
    ctrl->addStretch(1);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(4);
    root->addWidget(m_title);
    root->addWidget(m_scroll, 1);
    root->addWidget(m_hint);
    root->addLayout(ctrl);

    load(m_pos);   // 初始加载（之前漏了这行——对话框打开永远空白）
}

void ImageViewerDialog::load(int pos)
{
    if (m_entries.isEmpty()) return;
    if (pos < 0) pos = m_entries.size() - 1;
    if (pos >= m_entries.size()) pos = 0;
    m_pos = pos;
    m_loading = true;
    m_loaded = false;
    m_scale = 1.0;
    const ImageEntry e = m_entries.at(pos);
    m_title->setText(u"%1（%2/%3）加载中…"_s.arg(e.name).arg(pos + 1).arg(m_entries.size()));
    m_canvas->setPixmap({});
    m_hint->setText(u"正在下载原图…"_s);
    m_prevBtn->setEnabled(m_entries.size() > 1);
    m_nextBtn->setEnabled(m_entries.size() > 1);

    QPointer<ImageViewerDialog> self(this);
    m_api->fetchDownloadUrl(e.fid, [self](bool ok, const QString &url, const QString &err) {
        if (!self) return;
        if (!ok) {
            self->m_loading = false;
            self->m_hint->setText(u"获取链接失败："_s + err);
            return;
        }
        self->m_api->downloadImage(url, [self](const QImage &img) {
            if (!self) return;
            self->m_loading = false;
            if (img.isNull()) {
                self->m_hint->setText(u"下载失败，请重新双击打开"_s);
                return;
            }
            self->m_img = img;
            self->m_loaded = true;
            const ImageEntry e = self->m_entries.at(self->m_pos);
            self->m_title->setText(u"%1（%2/%3） %4×%5"_s.arg(e.name)
                                       .arg(self->m_pos + 1).arg(self->m_entries.size())
                                       .arg(img.width()).arg(img.height()));
            self->m_hint->clear();
            self->fitWindow();
        });
    });
}

void ImageViewerDialog::applyImage()
{
    if (m_img.isNull()) return;
    const QPixmap pm = QPixmap::fromImage(m_img).scaled(
        qMax(1, int(m_img.width() * m_scale)), qMax(1, int(m_img.height() * m_scale)),
        Qt::KeepAspectRatio, Qt::SmoothTransformation);
    m_canvas->setPixmap(pm);
    m_canvas->resize(pm.size());
}

void ImageViewerDialog::fitWindow()
{
    if (m_img.isNull()) return;
    const QSize avail = m_scroll->viewport()->size() - QSize(16, 16);
    double s = qMin(double(avail.width()) / m_img.width(),
                    double(avail.height()) / m_img.height());
    if (s > 1.0) s = 1.0;   // 不放大小图
    setScale(s);
}

void ImageViewerDialog::setScale(double s)
{
    if (s < 0.05) s = 0.05;
    if (s > 8.0) s = 8.0;
    m_scale = s;
    applyImage();
}

void ImageViewerDialog::wheelEvent(QWheelEvent *e)
{
    if (m_loaded && e->modifiers() & Qt::ControlModifier) {
        setScale(m_scale * (e->angleDelta().y() > 0 ? 1.15 : 1 / 1.15));
        e->accept();
        return;
    }
    QDialog::wheelEvent(e);
}
