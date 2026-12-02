#pragma once

#include <QMainWindow>

class FileListModel;
class QLabel;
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

protected:
    void closeEvent(QCloseEvent *e) override;

private slots:
    void refresh();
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
    void waitTaskThenRefresh(const QString &taskId, const QString &what);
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
    QLabel *m_crumbLabel = nullptr;      // 富文本面包屑(链接可点)
    QLineEdit *m_search = nullptr;
    QLabel *m_statusLeft = nullptr;
    QStackedWidget *m_stack = nullptr;
    QTreeWidget *m_transferView = nullptr;
    QString m_downloadDir;
    bool m_autoPlayDone = false;         // QUARK_PLAY 无头自检只触发一次

    // 侧边栏
    QPushButton *m_navFiles = nullptr;
    QPushButton *m_navTransfers = nullptr;
    QPushButton *m_accountBtn = nullptr;
    QLabel *m_memberLabel = nullptr;     // 会员类型
    QProgressBar *m_capacityBar = nullptr;
    QLabel *m_capacityLabel = nullptr;   // 已用 / 总量
    QString m_accountName;               // 昵称（account/info），空则显示"账号"
};
