#include "dirpickdialog.h"

#include "quarkapi.h"

#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QStyle>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

DirPickDialog::DirPickDialog(QuarkApi *api, const QString &startFid, const QString &startName,
                             QWidget *parent)
    : QDialog(parent), m_api(api)
{
    setWindowTitle(u"选择目标目录"_s);
    resize(420, 480);

    m_pathLabel = new QLabel;
    m_pathLabel->setStyleSheet(u"color:#6B7280;"_s);

    m_list = new QListWidget;

    m_upBtn = new QPushButton(u"上一级"_s);
    m_okBtn = new QPushButton(u"选择此目录"_s);
    m_okBtn->setObjectName(u"primaryBtn"_s);
    auto *cancelBtn = new QPushButton(u"取消"_s);

    auto *btnRow = new QHBoxLayout;
    btnRow->addWidget(m_upBtn);
    btnRow->addStretch(1);
    btnRow->addWidget(cancelBtn);
    btnRow->addWidget(m_okBtn);

    auto *root = new QVBoxLayout(this);
    root->addWidget(m_pathLabel);
    root->addWidget(m_list, 1);
    root->addLayout(btnRow);

    connect(m_list, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *it) {
        enter(it->data(Qt::UserRole).toString(), it->text());
    });
    connect(m_upBtn, &QPushButton::clicked, this, &DirPickDialog::goUp);
    connect(m_okBtn, &QPushButton::clicked, this, &QDialog::accept);
    connect(cancelBtn, &QPushButton::clicked, this, &QDialog::reject);

    m_stack.append({startFid, startName});
    enter(startFid, startName);
}

void DirPickDialog::enter(const QString &fid, const QString &name)
{
    if (m_stack.isEmpty() || m_stack.last().first != fid)
        m_stack.append({fid, name});
    m_curFid = fid;
    m_curPath.clear();
    for (int i = 1; i < m_stack.size(); ++i)   // 跳过根，只拼名字
        m_curPath += m_stack[i].second + u"/"_s;
    m_pathLabel->setText(u"/ "_s + m_curPath);
    load();
}

void DirPickDialog::goUp()
{
    if (m_stack.size() <= 1) return;
    m_stack.removeLast();                       // 回到上一级
    m_curFid = m_stack.last().first;
    m_curPath.clear();
    for (int i = 1; i < m_stack.size(); ++i)
        m_curPath += m_stack[i].second + u"/"_s;
    m_pathLabel->setText(u"/ "_s + m_curPath);
    load();
}

void DirPickDialog::load()
{
    m_list->clear();
    m_upBtn->setEnabled(m_stack.size() > 1);
    m_api->fetchFileList(m_curFid, [this](bool ok, const QJsonArray &list, const QString &err) {
        if (!ok) {
            auto *it = new QListWidgetItem(u"加载失败："_s + err);
            it->setFlags(Qt::NoItemFlags);
            m_list->addItem(it);
            return;
        }
        for (const auto &v : list) {
            const QJsonObject f = v.toObject();
            if (!f.value(u"dir"_s).toBool()) continue;
            auto *it = new QListWidgetItem(style()->standardIcon(QStyle::SP_DirIcon),
                                           f.value(u"file_name"_s).toString());
            it->setData(Qt::UserRole, f.value(u"fid"_s).toString());
            m_list->addItem(it);
        }
        if (m_list->count() == 0) {
            auto *it = new QListWidgetItem(u"（没有子目录）"_s);
            it->setFlags(Qt::NoItemFlags);
            m_list->addItem(it);
        }
    });
}
