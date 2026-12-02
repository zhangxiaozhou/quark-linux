#pragma once

#include <QAbstractTableModel>
#include <QJsonArray>
#include <QJsonObject>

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

    static QString formatSize(qint64 bytes);
    static QString formatTime(qint64 ms);

private:
    QJsonArray m_files;
};
