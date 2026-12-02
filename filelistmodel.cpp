#include <QStringView>
#include "filelistmodel.h"
#include "quarkapi.h"

#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QDebug>
#include <QPointer>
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

void FileListModel::setThumbnailApi(QuarkApi *api)
{
    m_api = api;
}

// 异步缩略图：缓存 miss → 后台拉取 → 完成后发 dataChanged。
// 仅 image/video 两类；m_thumbPending 防止重复请求
QVariant FileListModel::thumbnailFor(const QJsonObject &o, const QModelIndex &idx) const
{
    const QString fid = o.value(u"fid"_s).toString();
    const auto it = m_thumbs.constFind(fid);
    if (it != m_thumbs.constEnd())
        return QIcon(QPixmap::fromImage(it.value()));
    if (!m_api || !m_thumbPending.contains(fid)) {
        m_thumbPending.insert(fid);
        const QString kind = entryFormatType(o).startsWith(u"video"_s) ? u"video"_s : u"image"_s;
        QPointer<FileListModel> self = const_cast<FileListModel *>(this);
        QModelIndex col0 = index(idx.row(), ColName);
        qWarning() << "[thumb] request" << fid.left(8) << kind;
        m_api->fetchThumbnail(fid, kind, [self, fid, col0](const QImage &img) mutable {
            qWarning() << "[thumb] cb" << fid.left(8) << "null:" << img.isNull();
            if (!self || img.isNull()) return;
            self->m_thumbs.insert(fid, img);
            const int row = self->indexOfFid(fid);
            if (row >= 0)
                emit self->dataChanged(self->index(row, FileListModel::ColName),
                                       self->index(row, FileListModel::ColName),
                                       {Qt::DecorationRole});
        });
    }
    return iconForEntry(o);   // 加载中先给标准图标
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
        if (idx.column() == ColName) {
            const QString kind = entryFormatType(o);
            // format_type 是 MIME（"image/png"、"video/mp4"），要前缀匹配
            if (kind != u"dir"_s && (kind.startsWith(u"image"_s) || kind.startsWith(u"video"_s)) && m_api)
                return thumbnailFor(o, idx);
            return iconForEntry(o);
        }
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
    m_thumbs.clear();        // 换目录/刷新：缩略图缓存与在途请求一并清
    m_thumbPending.clear();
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
