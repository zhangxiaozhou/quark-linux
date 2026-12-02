#include <QStringView>
#include "filelistmodel.h"

#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QStyle>

using namespace Qt::StringLiterals;

FileListModel::FileListModel(QObject *parent) : QAbstractTableModel(parent) {}

int FileListModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_files.size());
}

int FileListModel::columnCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : ColCount;
}

static bool entryIsDir(const QJsonObject &o)
{
    return o.value(u"dir"_s).toBool() || int(o.value(u"file_type"_s).toDouble(-1)) == 0;
}

static QString entryFormatType(const QJsonObject &o)
{
    const QString t = o.value(u"format_type"_s).toString();
    if (!t.isEmpty() && t != u"others"_s) return t;
    const QString suffix = QFileInfo(o.value(u"file_name"_s).toString()).suffix().toLower();
    if (entryIsDir(o)) return u"dir"_s;
    if (suffix == u"mp4"_s || suffix == u"mkv"_s || suffix == u"avi"_s || suffix == u"mov"_s
        || suffix == u"flv"_s || suffix == u"ts"_s || suffix == u"webm"_s || suffix == u"m4v"_s
        || suffix == u"wmv"_s || suffix == u"rmvb"_s)
        return u"video"_s;
    if (suffix == u"mp3"_s || suffix == u"flac"_s || suffix == u"wav"_s || suffix == u"m4a"_s
        || suffix == u"ape"_s || suffix == u"ogg"_s)
        return u"audio"_s;
    if (suffix == u"jpg"_s || suffix == u"jpeg"_s || suffix == u"png"_s || suffix == u"gif"_s
        || suffix == u"bmp"_s || suffix == u"webp"_s)
        return u"image"_s;
    return u"others"_s;
}

static QIcon iconForEntry(const QJsonObject &o)
{
    QStyle::StandardPixmap sp;
    const QString kind = entryFormatType(o);
    if (kind == u"dir"_s) sp = QStyle::SP_DirIcon;
    else if (kind == u"video"_s) sp = QStyle::SP_MediaPlay;
    else if (kind == u"audio"_s) sp = QStyle::SP_MediaVolume;
    else if (kind == u"image"_s) sp = QStyle::SP_FileDialogDetailedView;
    else sp = QStyle::SP_FileIcon;
    return QApplication::style()->standardIcon(sp);
}

QVariant FileListModel::data(const QModelIndex &idx, int role) const
{
    if (!idx.isValid() || idx.row() >= int(m_files.size())) return {};
    const QJsonObject o = m_files.at(idx.row()).toObject();

    switch (role) {
    case Qt::DisplayRole:
        switch (idx.column()) {
        case ColName: return o.value(u"file_name"_s).toString();
        case ColSize:
            return entryIsDir(o) ? u"—"_s
                                 : formatSize(qint64(o.value(u"size"_s).toDouble()));
        case ColModified: return formatTime(qint64(o.value(u"updated_at"_s).toDouble()));
        }
        break;
    case Qt::DecorationRole:
        if (idx.column() == ColName) return iconForEntry(o);
        break;
    case Qt::TextAlignmentRole:
        if (idx.column() == ColSize) return int(Qt::AlignRight | Qt::AlignVCenter);
        break;
    case Qt::ToolTipRole:
        return o.value(u"file_name"_s).toString();
    case KindRole: return entryFormatType(o);
    case FidRole: return o.value(u"fid"_s).toString();
    case IsDirRole: return entryIsDir(o);
    case JsonRole: return o;
    case NameRole: return o.value(u"file_name"_s).toString();
    }
    return {};
}

QVariant FileListModel::headerData(int section, Qt::Orientation o, int role) const
{
    if (o != Qt::Horizontal || role != Qt::DisplayRole) return {};
    switch (section) {
    case ColName: return u"名称"_s;
    case ColSize: return u"大小"_s;
    case ColModified: return u"修改时间"_s;
    }
    return {};
}

void FileListModel::setFiles(const QJsonArray &files)
{
    beginResetModel();
    m_files = files;
    endResetModel();
}

int FileListModel::indexOfFid(const QString &fid) const
{
    for (int i = 0; i < int(m_files.size()); ++i)
        if (m_files.at(i).toObject().value(u"fid"_s).toString() == fid) return i;
    return -1;
}

void FileListModel::removeRowsByFids(const QStringList &fids)
{
    for (const QString &fid : fids) {
        const int row = indexOfFid(fid);
        if (row < 0) continue;
        beginRemoveRows({}, row, row);
        // QJsonArray 无 erase(row) —— 重建
        QJsonArray kept;
        for (int i = 0; i < int(m_files.size()); ++i)
            if (i != row) kept.append(m_files.at(i));
        m_files = kept;
        endRemoveRows();
    }
}

QString FileListModel::formatSize(qint64 bytes)
{
    if (bytes < 1024) return QString::number(bytes) + u" B"_s;
    const double kb = double(bytes) / 1024.0;
    if (kb < 1024) return QString::number(kb, 'f', 1) + u" KB"_s;
    const double mb = kb / 1024.0;
    if (mb < 1024) return QString::number(mb, 'f', 1) + u" MB"_s;
    const double gb = mb / 1024.0;
    if (gb < 1024) return QString::number(gb, 'f', 2) + u" GB"_s;
    return QString::number(gb / 1024.0, 'f', 2) + u" TB"_s;
}

QString FileListModel::formatTime(qint64 ms)
{
    if (ms <= 0) return u"—"_s;
    return QDateTime::fromMSecsSinceEpoch(ms).toString(u"yyyy-MM-dd HH:mm"_s);
}
