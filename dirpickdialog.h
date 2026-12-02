#pragma once

#include <QDialog>
#include <QList>
#include <QString>

class QLabel;
class QListWidget;
class QPushButton;
class QuarkApi;

/*
 * 轻量云盘目录选择器（移动/复制目标选择）：
 *  - 列表只显示子目录，双击进入，"上一级"返回；
 *  - 底部显示当前路径，"选择此目录"确认。
 * 数据来自 fetchFileList（只要 dir 项），无需额外接口。
 */
class DirPickDialog : public QDialog {
    Q_OBJECT
public:
    // startFid：初始目录 fid；startName：其显示名（面包屑用）
    DirPickDialog(QuarkApi *api, const QString &startFid, const QString &startName,
                  QWidget *parent = nullptr);

    QString selectedFid() const { return m_curFid; }
    QString selectedPath() const { return m_curPath; }

private:
    void load();
    void enter(const QString &fid, const QString &name);
    void goUp();

    QuarkApi *m_api;
    QListWidget *m_list;
    QLabel *m_pathLabel;
    QPushButton *m_upBtn;
    QPushButton *m_okBtn;

    // 面包屑栈：fid + 显示名
    QList<QPair<QString, QString>> m_stack;
    QString m_curFid;
    QString m_curPath;
};
