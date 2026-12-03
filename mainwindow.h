#pragma once

#include <QMainWindow>

class FileListModel;
class QLabel;
class QListView;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QStackedWidget;
class QTreeView;
class QTreeWidget;
class QuarkApi;
class TransferManager;
struct TransferItem;

/*
 * 主窗口:参考官方桌面版布局
 *   ┌────────┬──────────────────────────┐
 *   │ 侧边栏  │ 顶部栏(面包屑/搜索/操作)   │
 *   │ 文件    │──────────────────────────│
 *   │ 传输    │ QStackedWidget            │
 *   │ …账号区 │  页0 文件列表 / 页1 传输    │
 *   └────────┴──────────────────────────┘
 */
class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QuarkApi *api, QWidget *parent = nullptr);
    TransferManager *transfers() const { return m_transfers; }
    void downloadFolderTo(const QString &fid, const QString &name, const QString &localBase);

protected:
    void closeEvent(QCloseEvent *e) override;
    void dragEnterEvent(QDragEnterEvent *e) override;   // 拖文件/文件夹进窗口即上传
    void dropEvent(QDropEvent *e) override;

private slots:
    void refresh();
    void runSearch(const QString &q);    // 全局搜索（跨目录），结果进文件列表
    void exitSearch();                   // 退回正常目录浏览
    void navigateTo(const QString &fid, const QString &name);
    void goBack();
    void onActivated(const QModelIndex &idx);
    void onContextMenu(const QPoint &pos);
    void newFolder();
    void doRename();
    void doDelete();
    void downloadSelected();
    void playSelected();
    void uploadFiles();
    void uploadFolder();                 // 递归上传整个文件夹（保持目录结构）
    void uploadPaths(const QList<QPair<QString, bool>> &paths);   // 拖拽入口：本地路径+是否目录
    void startUpload(const QList<QPair<QString, bool>> &paths, const QString &baseFid);  // 重名处理后的实际入队
    void showRecent();                   // 最近文件视图（跨目录，/behavior/recent/list）
    void chooseDownloadDir();
    void showAbout();
    void switchAccount();   // 切换账号:结束当前会话,回到扫码登录
    void logout();          // 退出登录:同一流程,仅文案不同

private:
    void setupUi();
    QWidget *setupSidebar();
    QWidget *setupTopBar();
    void setupFilePage();
    void setupTransferPage();
    void setupRecyclePage();             // 回收站页：列表/恢复/彻底删除/清空
    void setupSharePage();               // 我的分享页：列表/复制链接/取消/转存
    void refreshShares();
    void refreshRecycle();               // 拉取回收站列表
    void updateBreadcrumb();
    void updateAccountArea(const QJsonObject &member);
    void updateAccountBtn();          // 账号按钮：昵称(缩写)+展开箭头
    void updateNavBadges();
    void showAccountMenu();
    bool hasActiveTransfers() const;   // 有进行中的上传/下载
    QList<QJsonObject> selectedEntries() const;
    void openEntry(const QJsonObject &o);
    void downloadEntries(const QList<QJsonObject> &entries);
    void playEntry(const QJsonObject &o);
    void playAudioEntry(const QJsonObject &o);   // 音频：原始直链进播放器
    void openImageViewer(const QJsonObject &start);   // 图片查看器（同目录多图切换）
    void openDocumentViewer(const QJsonObject &o);   // 文档预览（服务端转页图）
    void setGridMode(bool grid);         // 列表/网格切换
    void downloadFolder(const QJsonObject &dirEntry);   // 递归下载文件夹（带选目录对话框）
    void waitTaskThenRefresh(const QString &taskId, const QString &what);
    void moveCopySelected(bool move);   // 移动/复制选中项到别的目录（DirPickDialog 选目标）
    void refreshTransferView();
    void updateTransferRow(int row);
    QString stateText(const TransferItem *t) const;

    QuarkApi *m_api;
    TransferManager *m_transfers = nullptr;

    // 路径栈
    struct PathEntry { QString fid; QString name; };
    QList<PathEntry> m_path;

    FileListModel *m_model = nullptr;
    QTreeView *m_view = nullptr;
    QListView *m_grid = nullptr;         // 网格视图
    QWidget *m_filePage = nullptr;       // 文件页容器（list/grid 切换）
    bool m_gridMode = false;
    QPushButton *m_viewToggle = nullptr;
    QLabel *m_crumbLabel = nullptr;      // 富文本面包屑(链接可点)
    QLineEdit *m_search = nullptr;
    QLabel *m_statusLeft = nullptr;
    QStackedWidget *m_stack = nullptr;
    QTreeWidget *m_transferView = nullptr;
    QTreeWidget *m_recycleView = nullptr;    // 回收站列表（record_id 存 UserRole）
    QLabel *m_recycleInfo = nullptr;         // "N 个文件 · X 天后自动清除"
    QTreeWidget *m_shareView = nullptr;    // 我的分享列表
    QString m_downloadDir;
    bool m_autoPlayDone = false;         // QUARK_PLAY 无头自检只触发一次

    // 侧边栏
    QPushButton *m_navFiles = nullptr;
    QPushButton *m_navTransfers = nullptr;
    QPushButton *m_accountBtn = nullptr;
    QLabel *m_memberLabel = nullptr;     // 会员类型
    QLabel *m_avatarLbl = nullptr;       // 圆形头像（加载成功才显示）
    QProgressBar *m_capacityBar = nullptr;
    QLabel *m_capacityLabel = nullptr;   // 已用 / 总量
    QString m_accountName;               // 昵称（account/info），空则显示"账号"
    QString m_sort = QStringLiteral("file_type:asc,file_name:asc");   // 服务端排序参数
    QString m_searchQuery;               // 非空 = 正在展示全局搜索结果
    bool m_recentMode = false;           // 正在展示"最近文件"（非目录浏览）
    QPushButton *m_navRecent = nullptr;
};
