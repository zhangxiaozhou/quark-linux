#pragma once

#include <QAbstractTableModel>
#include <QHash>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QString>

// 网盘文件表模型：名称 / 大小 / 修改时间
// 数据源为 /file/sort 返回的原始 JSON 条目（fid, file_name, dir, size, updated_at…）
class FileListModel : public QAbstractTableModel {
    Q_OBJECT
public:
    enum Column { ColName = 0, ColSize, ColModified, ColCount };
    enum Role { KindRole = Qt::UserRole + 1, FidRole, IsDirRole, JsonRole, NameRole };

    explicit FileListModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = {}) const override;
    int columnCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &idx, int role) const override;
    QVariant headerData(int section, Qt::Orientation o, int role) const override;

    void setFiles(const QJsonArray &files);
    QJsonObject at(int row) const { return m_files.at(row).toObject(); }
    int indexOfFid(const QString &fid) const;
    void removeRowsByFids(const QStringList &fids);
    bool isEmpty() const { return m_files.isEmpty(); }

    // 缩略图：setFiles 时传入 api（可为空 = 不加载缩略图）
    void setThumbnailApi(class QuarkApi *api);

    static QString formatSize(qint64 bytes);
    static QString formatTime(qint64 ms);

private:
    QVariant thumbnailFor(const QJsonObject &o, const QModelIndex &idx) const;   // 异步缩略图
    QJsonArray m_files;
    QuarkApi *m_api = nullptr;
    mutable QHash<QString, QImage> m_thumbs;     // fid → 已加载缩略图
    mutable QSet<QString> m_thumbPending;        // 已发起请求（防重复）
};
