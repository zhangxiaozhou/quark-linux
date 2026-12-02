#pragma once

#include <QDialog>
#include <QJsonObject>
#include <QList>
#include <QString>

class QCheckBox;
class QComboBox;
class QLineEdit;
class QListWidget;
class QPushButton;
class QuarkApi;

// 创建分享：标题/有效期/提取码 → 异步 task → 我的分享取链接 → 结果框（复制链接）
void shareCreateFlow(QWidget *parent, QuarkApi *api, const QStringList &fids, const QString &defaultTitle);

// 转存他人分享：链接+提取码 → token → detail 勾选 → 选目标目录 → save
void shareSaveFlow(QWidget *parent, QuarkApi *api);

// 解析分享链接 → pwd_id（/s/xxxx）
QString parsePwdId(const QString &link);
