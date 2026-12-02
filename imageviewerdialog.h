#pragma once

#include <QDialog>
#include <QImage>
#include <QList>
#include <QPointer>
#include <QString>

class QLabel;
class QPushButton;
class QScrollArea;
class QWheelEvent;
class QuarkApi;

struct ImageEntry {
    QString fid;
    QString name;
};

/*
 * 图片查看器：取原始直链下载大图（缩略图太糊），支持
 *  - 滚轮缩放 / 按钮缩放、适应窗口、1:1、旋转
 *  - 同目录多图左右切换（entries 为当前目录全部图片，pos 为起始下标）
 * 加载中显示"加载中…"占位；失败可点重试。
 */
class ImageViewerDialog : public QDialog {
    Q_OBJECT
public:
    ImageViewerDialog(QuarkApi *api, const QList<ImageEntry> &entries, int pos,
                      QWidget *parent = nullptr);

protected:
    void wheelEvent(QWheelEvent *e) override;

private:
    void load(int pos);
    void applyImage();          // 把 m_img 按当前缩放贴到 label
    void fitWindow();
    void setScale(double s);

    QuarkApi *m_api;
    QList<ImageEntry> m_entries;
    int m_pos = 0;
    QImage m_img;               // 当前原图
    double m_scale = 1.0;
    bool m_loading = false;
    bool m_loaded = false;

    QScrollArea *m_scroll;
    QLabel *m_canvas;           // 显示位图的标签
    QLabel *m_title;            // "name (i/n) 尺寸"
    QLabel *m_hint;             // 加载中/失败提示
    QPushButton *m_prevBtn;
    QPushButton *m_nextBtn;
};
