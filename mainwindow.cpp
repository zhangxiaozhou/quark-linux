#include <QStringView>
#include "mainwindow.h"

#include "filelistmodel.h"
#include "dirpickdialog.h"
#include "imageviewerdialog.h"
#include "documentviewerdialog.h"
#include "sharedialog.h"
#include "playerwindow.h"
#include "quarkapi.h"
#include "transfermanager.h"

#include <QButtonGroup>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHash>
#include <QMimeData>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonObject>
#include <QKeyEvent>
#include <QDebug>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QProgressBar>
#include <QProgressDialog>
#include <QPushButton>
#include <QShortcut>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStyle>
#include <QTimer>
#include <QTreeView>
#include <functional>
#include <memory>
#include <QTreeWidget>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

// 是否可播放：服务器 format_type 为 video 前缀（实测返回 "video/mp4" 等 MIME），
// 或扩展名是常见视频格式（兜底：服务器分类可能缺失）
static bool isVideoEntry(const QJsonObject &o)
{
    if (o.value(u"dir"_s).toBool()) return false;
    if (o.value(u"format_type"_s).toString().startsWith(u"video"_s)) return true;
    static const QStringList exts = {u".mp4"_s, u".mkv"_s, u".avi"_s, u".mov"_s, u".flv"_s,
                                     u".ts"_s, u".wmv"_s, u".webm"_s, u".m2ts"_s, u".rmvb"_s,
                                     u".mpg"_s, u".mpeg"_s, u".m4v"_s, u".3gp"_s};
    const QString name = o.value(u"file_name"_s).toString();
    for (const QString &e : exts)
        if (name.endsWith(e, Qt::CaseInsensitive)) return true;
    return false;
}

MainWindow::MainWindow(QuarkApi *api, QWidget *parent)
    : QMainWindow(parent), m_api(api)
{
    setAcceptDrops(true);   // 拖文件/文件夹进窗口即上传
    m_transfers = new TransferManager(m_api, this);
    m_downloadDir = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    setupUi();
    connect(m_api, &QuarkApi::sessionExpired, this, [this]() {
        QMessageBox::warning(this, u"登录态失效"_s, u"登录已过期，请重新扫码登录。"_s);
        m_api->clearSession();
        qApp->exit(1000);   // main.cpp 里以 1000 退出码重启登录流程
    });
    refresh();
    // 无头回收站自检：QUARK_OPEN_RECYCLE=1 → 启动直接进回收站页（配合 QUARK_SCREENSHOT）
    if (qEnvironmentVariableIsSet("QUARK_OPEN_RECYCLE")) {
        m_stack->setCurrentIndex(2);
        refreshRecycle();
    }
    if (qEnvironmentVariableIsSet("QUARK_GRID")) setGridMode(true);
    if (qEnvironmentVariableIsSet("QUARK_OPEN_RECENT")) showRecent();
    if (qEnvironmentVariableIsSet("QUARK_OPEN_SHARES")) {
        m_stack->setCurrentIndex(3);
        refreshShares();
    }
}

void MainWindow::setupUi()
{
    setWindowTitle(u"夸克网盘"_s);
    resize(1100, 700);

    // 夸克蓝主色（可调）
    const QString blue = u"#4C84FF"_s;
    setStyleSheet(uR"(
        /* 侧边栏 */
        #sidebar { background: #F5F6F8; border-right: 1px solid #E5E7EB; }
        QLabel#logo { font-size: 16px; font-weight: 700; color: #1F2329; }
        QPushButton[nav="true"] {
            text-align: left; border: none; border-radius: 8px;
            padding: 9px 14px; font-size: 14px; color: #4B5563;
        }
        QPushButton[nav="true"]:hover { background: #EBEDF0; }
        QPushButton[nav="true"]:checked { background: #E6EEFF; color: %1; font-weight: 600; }
        /* 主操作（上传）按钮 */
        QPushButton#primaryBtn {
            background: %1; color: white; border: none; border-radius: 6px;
            padding: 6px 16px; font-size: 13px;
        }
        QPushButton#primaryBtn:hover { background: #3D72E8; }
        QPushButton#toolBtn {
            border: 1px solid #D5D9E0; border-radius: 6px; padding: 5px 12px;
            font-size: 13px; color: #374151; background: white;
        }
        QPushButton#toolBtn:hover { border-color: %1; color: %1; }
        QPushButton#iconBtn { border: none; border-radius: 6px; background: transparent; }
        QPushButton#iconBtn:hover { background: #EBEDF0; }
        QPushButton#accountBtn {
            border: 1px solid #D5D9E0; border-radius: 6px; background: white;
            padding: 6px 10px; color: #374151; text-align: left; font-size: 13px;
        }
        /* 内容区卡片 */
        QTreeView, QTreeWidget {
            background: white; border: 1px solid #E5E7EB; border-radius: 8px;
        }
        QTreeView::item, QTreeWidget::item { padding: 4px 0; }
        QTreeView::item:hover, QTreeWidget::item:hover { background: #F3F6FF; }
        QTreeView::item:selected, QTreeWidget::item:selected { background: #E6EEFF; color: #1F2329; }
        /* 容量条 */
        QProgressBar#capBar {
            border: none; background: #E5E7EB; border-radius: 4px; max-height: 8px;
        }
        QProgressBar#capBar::chunk { background: %1; border-radius: 4px; }
    )"_s.arg(blue));

    // 骨架：侧边栏 + 内容区（顶栏 + 页面栈）
    auto *body = new QWidget;
    auto *lay = new QHBoxLayout(body);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(0);
    lay->addWidget(setupSidebar());

    auto *content = new QWidget;
    auto *vlay = new QVBoxLayout(content);
    vlay->setContentsMargins(12, 8, 12, 8);
    vlay->setSpacing(8);
    vlay->addWidget(setupTopBar());

    m_stack = new QStackedWidget;
    setupFilePage();
    setupTransferPage();
    setupRecyclePage();
    setupSharePage();
    vlay->addWidget(m_stack, 1);

    lay->addWidget(content, 1);
    setCentralWidget(body);

    // 细状态栏：列表状态 + 播放/传输提示
    m_statusLeft = new QLabel;
    statusBar()->addWidget(m_statusLeft, 1);
    statusBar()->setSizeGripEnabled(false);
}

QWidget *MainWindow::setupSidebar()
{
    auto *side = new QWidget;
    side->setObjectName(u"sidebar"_s);
    side->setFixedWidth(190);
    auto *lay = new QVBoxLayout(side);
    lay->setContentsMargins(10, 14, 10, 12);
    lay->setSpacing(4);

    auto *logo = new QLabel(u"夸克网盘"_s);
    logo->setObjectName(u"logo"_s);
    lay->addWidget(logo);
    lay->addSpacing(10);

    // 导航：文件 / 最近 / 传输 / 回收站（互斥；最近复用文件页）
    m_navFiles = new QPushButton(u"文件"_s);
    m_navRecent = new QPushButton(u"最近"_s);
    m_navTransfers = new QPushButton(u"传输"_s);
    auto *navRecycle = new QPushButton(u"回收站"_s);
    auto *navShares = new QPushButton(u"我的分享"_s);
    auto *group = new QButtonGroup(this);
    group->setExclusive(true);
    group->addButton(m_navFiles, 0);
    group->addButton(m_navRecent, 4);   // 不是独立页：复用文件页的最近模式
    group->addButton(m_navTransfers, 1);
    group->addButton(navRecycle, 2);
    group->addButton(navShares, 3);
    connect(group, &QButtonGroup::idClicked, this, [this](int id) {
        if (id == 4) { showRecent(); return; }
        m_recentMode = false;
        m_stack->setCurrentIndex(id);
        if (id == 0) refresh();          // 从最近/其他页回文件页：恢复目录浏览
        if (id == 2) refreshRecycle();   // 进页即刷新
        if (id == 3) refreshShares();
    });
    m_navFiles->setChecked(true);
    lay->addWidget(m_navFiles);
    lay->addWidget(m_navRecent);
    lay->addWidget(m_navTransfers);
    lay->addWidget(navRecycle);
    lay->addWidget(navShares);

    lay->addStretch(1);

    // 账号区：会员 + 容量 + 账号菜单
    m_memberLabel = new QLabel(u"…"_s);
    m_memberLabel->setStyleSheet(u"color:#6B7280; font-size:12px;"_s);
    // 圆形头像（account/info 的 avatarUri；加载失败自动隐藏）
    m_avatarLbl = new QLabel;
    m_avatarLbl->setFixedSize(36, 36);
    m_avatarLbl->setAlignment(Qt::AlignCenter);
    m_avatarLbl->hide();
    m_capacityBar = new QProgressBar;
    m_capacityBar->setObjectName(u"capBar"_s);
    m_capacityBar->setTextVisible(false);
    m_capacityBar->setRange(0, 100);
    m_capacityLabel = new QLabel;
    m_capacityLabel->setStyleSheet(u"color:#9CA3AF; font-size:11px;"_s);
    m_accountBtn = new QPushButton(u"账号 ▾"_s);
    m_accountBtn->setObjectName(u"accountBtn"_s);
    connect(m_accountBtn, &QPushButton::clicked, this, &MainWindow::showAccountMenu);

    // 昵称+头像来自 pan.quark.cn/account/info（drive /member 无此字段），失败保持"账号"
    m_api->fetchAccountInfo([this](bool ok, const QString &name, const QString &avatarUrl) {
        if (ok) {
            m_accountName = name;
            updateAccountBtn();
        }
        if (avatarUrl.isEmpty()) return;
        m_api->downloadImage(avatarUrl, [this](const QImage &im) {
            if (im.isNull()) return;
            QPixmap pm = QPixmap::fromImage(im)
                             .scaled(72, 72, Qt::KeepAspectRatioByExpanding,
                                     Qt::SmoothTransformation);
            QPixmap round(72, 72);
            round.fill(Qt::transparent);
            QPainter p(&round);
            p.setRenderHint(QPainter::Antialiasing);
            QPainterPath path;
            path.addEllipse(0, 0, 72, 72);
            p.setClipPath(path);
            p.drawPixmap(0, 0, pm);
            p.end();
            m_avatarLbl->setPixmap(round);
            m_avatarLbl->show();
        });
    });

    lay->addWidget(m_avatarLbl);
    lay->addWidget(m_memberLabel);
    lay->addWidget(m_capacityBar);
    lay->addWidget(m_capacityLabel);
    lay->addSpacing(6);
    lay->addWidget(m_accountBtn);
    return side;
}

QWidget *MainWindow::setupTopBar()
{
    auto *bar = new QWidget;
    auto *lay = new QHBoxLayout(bar);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(8);

    auto *back = new QPushButton;
    back->setObjectName(u"iconBtn"_s);
    back->setIcon(style()->standardIcon(QStyle::SP_ArrowBack));
    back->setToolTip(u"返回上一级"_s);
    back->setFlat(true);
    connect(back, &QPushButton::clicked, this, &MainWindow::goBack);

    // 面包屑：路径段为链接，点击跳转
    m_crumbLabel = new QLabel;
    m_crumbLabel->setObjectName(u"crumb"_s);
    connect(m_crumbLabel, &QLabel::linkActivated, this, [this](const QString &fid) {
        for (const auto &p : m_path)
            if (p.fid == fid) { navigateTo(p.fid, p.name); break; }
    });

    m_search = new QLineEdit;
    m_search->setPlaceholderText(u"搜索当前目录…（回车全局搜索）"_s);
    m_search->setClearButtonEnabled(true);
    m_search->setFixedWidth(190);
    // 输入即过滤当前目录（文件名包含）
    connect(m_search, &QLineEdit::textChanged, this, [this](const QString &text) {
        if (m_search->hasFocus() && !m_searchQuery.isEmpty())
            return;   // 搜索结果页不做本地过滤
        for (int i = 0; i < m_model->rowCount(); ++i) {
            const QString name = m_model->index(i, FileListModel::ColName)
                                     .data(FileListModel::NameRole).toString();
            const bool hid = !text.isEmpty() && !name.contains(text, Qt::CaseInsensitive);
            m_view->setRowHidden(i, {}, hid);
            m_grid->setRowHidden(i, hid);
        }
    });
    // 回车 = 全局搜索；清空 = 退出搜索
    connect(m_search, &QLineEdit::returnPressed, this, [this]() {
        const QString q = m_search->text().trimmed();
        if (!q.isEmpty()) runSearch(q);
    });
    connect(m_search, &QLineEdit::textEdited, this, [this](const QString &text) {
        if (text.isEmpty() && !m_searchQuery.isEmpty()) exitSearch();
    });

    auto *refreshBtn = new QPushButton;
    refreshBtn->setObjectName(u"iconBtn"_s);
    refreshBtn->setIcon(style()->standardIcon(QStyle::SP_BrowserReload));
    refreshBtn->setToolTip(u"刷新"_s);
    refreshBtn->setFlat(true);
    connect(refreshBtn, &QPushButton::clicked, this, &MainWindow::refresh);

    m_viewToggle = new QPushButton;
    m_viewToggle->setObjectName(u"iconBtn"_s);
    m_viewToggle->setIcon(style()->standardIcon(QStyle::SP_FileDialogContentsView));
    m_viewToggle->setToolTip(u"切换为网格"_s);
    m_viewToggle->setFlat(true);
    connect(m_viewToggle, &QPushButton::clicked, this, [this]() { setGridMode(!m_gridMode); });

    // 排序：字段下拉 + 升/降序切换（服务端 _sort，目录恒在前）
    auto *sortField = new QComboBox;
    sortField->addItem(u"按名称"_s);
    sortField->addItem(u"按大小"_s);
    sortField->addItem(u"按时间"_s);
    auto *sortOrder = new QPushButton(u"↑"_s);
    sortOrder->setObjectName(u"iconBtn"_s);
    sortOrder->setToolTip(u"升序/降序"_s);
    sortOrder->setFlat(true);
    auto applySort = [this, sortField, sortOrder]() {
        const QString dir = sortOrder->text() == QStringLiteral("↑") ? QStringLiteral("asc")
                                                                    : QStringLiteral("desc");
        QString field;
        switch (sortField->currentIndex()) {
        case 0:  field = u"file_name"_s; break;
        case 1:  field = u"file_size"_s; break;
        default: field = u"updated_at"_s; break;
        }
        // 名称以外的排序也把类型放前面，保持目录在前文件在后
        m_sort = field == u"file_name"
            ? u"file_type:asc,file_name:%1"_s.arg(dir)
            : u"file_type:asc,%1:%2"_s.arg(field, dir);
        refresh();
    };
    connect(sortField, &QComboBox::currentIndexChanged, sortOrder, [applySort](int) { applySort(); });
    connect(sortOrder, &QPushButton::clicked, sortOrder, [sortOrder, applySort]() {
        sortOrder->setText(sortOrder->text() == QStringLiteral("↑") ? QStringLiteral("↓")
                                                                    : QStringLiteral("↑"));
        applySort();
    });

    auto *newFolderBtn = new QPushButton(u"新建文件夹"_s);
    newFolderBtn->setObjectName(u"toolBtn"_s);
    connect(newFolderBtn, &QPushButton::clicked, this, &MainWindow::newFolder);

    auto *dlBtn = new QPushButton(u"下载"_s);
    dlBtn->setObjectName(u"toolBtn"_s);
    connect(dlBtn, &QPushButton::clicked, this, &MainWindow::downloadSelected);

    auto *uploadBtn = new QPushButton(u"上传"_s);
    uploadBtn->setObjectName(u"primaryBtn"_s);
    connect(uploadBtn, &QPushButton::clicked, this, &MainWindow::uploadFiles);

    auto *uploadDirBtn = new QPushButton(u"传文件夹"_s);
    uploadDirBtn->setObjectName(u"toolBtn"_s);
    connect(uploadDirBtn, &QPushButton::clicked, this, &MainWindow::uploadFolder);

    lay->addWidget(back);
    lay->addWidget(m_crumbLabel);
    lay->addStretch(1);
    lay->addWidget(m_search);
    lay->addWidget(refreshBtn);
    lay->addWidget(m_viewToggle);
    lay->addWidget(sortField);
    lay->addWidget(sortOrder);
    lay->addWidget(newFolderBtn);
    lay->addWidget(dlBtn);
    lay->addWidget(uploadDirBtn);
    lay->addWidget(uploadBtn);
    return bar;
}

void MainWindow::setupFilePage()
{
    m_model = new FileListModel(this);
    m_view = new QTreeView;
    m_model->setThumbnailApi(m_api);   // 图片/视频列表缩略图
    m_view->setIconSize(QSize(32, 32));
    m_view->setModel(m_model);
    m_view->setRootIsDecorated(false);
    m_view->setAlternatingRowColors(true);
    m_view->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_view->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_view->setSortingEnabled(false);
    m_view->header()->setStretchLastSection(false);
    m_view->header()->setSectionResizeMode(FileListModel::ColName, QHeaderView::Stretch);
    m_view->header()->setSectionResizeMode(FileListModel::ColSize, QHeaderView::ResizeToContents);
    m_view->header()->setSectionResizeMode(FileListModel::ColModified, QHeaderView::ResizeToContents);
    m_view->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_view, &QTreeView::doubleClicked, this, &MainWindow::onActivated);
    connect(m_view, &QTreeView::customContextMenuRequested, this, &MainWindow::onContextMenu);
    // 回车进入/打开
    auto *enter = new QShortcut(QKeySequence(Qt::Key_Return), m_view);
    connect(enter, &QShortcut::activated, this, [this]() {
        const auto sel = selectedEntries();
        if (!sel.isEmpty()) openEntry(sel.first());
    });
    // 删除键
    auto *del = new QShortcut(QKeySequence(Qt::Key_Delete), m_view);
    connect(del, &QShortcut::activated, this, &MainWindow::doDelete);

    // 网格视图（复用同一 model：QListView 读第 0 列的 Display/Decoration）
    m_grid = new QListView;
    m_grid->setModel(m_model);
    m_grid->setViewMode(QListView::IconMode);
    m_grid->setIconSize(QSize(64, 64));
    m_grid->setGridSize(QSize(112, 118));
    m_grid->setSpacing(6);
    m_grid->setWordWrap(true);
    m_grid->setResizeMode(QListView::Adjust);
    m_grid->setMovement(QListView::Static);
    m_grid->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_grid->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_grid->setContextMenuPolicy(Qt::CustomContextMenu);
    m_grid->setStyleSheet(u"QListView{background:white;border:1px solid #E5E7EB;border-radius:8px;}"
                          u"QListView::item{color:#1F2329;}"_s);
    connect(m_grid, &QListView::doubleClicked, this, &MainWindow::onActivated);
    connect(m_grid, &QListView::customContextMenuRequested, this, &MainWindow::onContextMenu);
    m_grid->hide();

    m_filePage = new QWidget;
    auto *fl = new QVBoxLayout(m_filePage);
    fl->setContentsMargins(0, 0, 0, 0);
    fl->addWidget(m_view);
    fl->addWidget(m_grid);
    m_stack->addWidget(m_filePage);
}

void MainWindow::setGridMode(bool grid)
{
    m_gridMode = grid;
    m_view->setVisible(!grid);
    m_grid->setVisible(grid);
    if (m_viewToggle) {
        m_viewToggle->setIcon(style()->standardIcon(grid ? QStyle::SP_FileDialogListView
                                                         : QStyle::SP_FileDialogContentsView));
        m_viewToggle->setToolTip(grid ? u"切换为列表"_s : u"切换为网格"_s);
    }
    // 同步搜索过滤的隐藏行
    for (int i = 0; i < m_model->rowCount(); ++i) {
        const bool hidden = m_view->isRowHidden(i, {});
        m_grid->setRowHidden(i, hidden);
    }
}

// ---------------------------------------------------------------- 回收站

void MainWindow::setupRecyclePage()
{
    auto *page = new QWidget;
    auto *lay = new QVBoxLayout(page);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(8);

    auto *top = new QHBoxLayout;
    m_recycleInfo = new QLabel(u"回收站"_s);
    m_recycleInfo->setStyleSheet(u"color:#6B7280;"_s);
    auto *restoreBtn = new QPushButton(u"恢复"_s);
    restoreBtn->setObjectName(u"toolBtn"_s);
    auto *removeBtn = new QPushButton(u"彻底删除"_s);
    removeBtn->setObjectName(u"toolBtn"_s);
    auto *cleanBtn = new QPushButton(u"清空回收站"_s);
    cleanBtn->setObjectName(u"toolBtn"_s);
    auto *refreshBtn = new QPushButton;
    refreshBtn->setObjectName(u"iconBtn"_s);
    refreshBtn->setIcon(style()->standardIcon(QStyle::SP_BrowserReload));
    refreshBtn->setToolTip(u"刷新"_s);
    refreshBtn->setFlat(true);
    top->addWidget(m_recycleInfo);
    top->addStretch(1);
    top->addWidget(refreshBtn);
    top->addWidget(restoreBtn);
    top->addWidget(removeBtn);
    top->addWidget(cleanBtn);

    m_recycleView = new QTreeWidget;
    m_recycleView->setHeaderLabels({u"文件"_s, u"大小"_s, u"删除时间"_s, u"剩余天数"_s});
    m_recycleView->setRootIsDecorated(false);
    m_recycleView->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_recycleView->setSelectionBehavior(QAbstractItemView::SelectRows);   // 整行选中
    m_recycleView->setContextMenuPolicy(Qt::CustomContextMenu);          // 右键菜单
    m_recycleView->header()->setStretchLastSection(false);
    m_recycleView->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_recycleView->setAlternatingRowColors(true);

    lay->addLayout(top);
    lay->addWidget(m_recycleView, 1);
    m_stack->addWidget(page);

    // 选中行 → record_id 列表（官方语义：record_list 装 record_id，select_mode=2）
    auto selectedRecordIds = [this]() {
        QStringList ids;
        for (QTreeWidgetItem *it : m_recycleView->selectedItems())
            ids << it->data(0, Qt::UserRole).toString();
        return ids;
    };
    // 恢复/删除共用逻辑：按钮与右键菜单走同一条路；未选中时给提示而非静默返回
    auto recoverIds = [this](const QStringList &ids) {
        if (ids.isEmpty()) {
            statusBar()->showMessage(u"请先选中要恢复的条目"_s, 3000);
            return;
        }
        m_api->recycleRecover(ids, [this](const ApiResult &r) {
            if (!r.ok) { QMessageBox::warning(this, u"恢复失败"_s, r.error); return; }
            waitTaskThenRefresh(r.data.value(u"task_id"_s).toString(), u"恢复"_s);
            refreshRecycle();
        });
    };
    auto removeIds = [this](const QStringList &ids) {
        if (ids.isEmpty()) {
            statusBar()->showMessage(u"请先选中要删除的条目"_s, 3000);
            return;
        }
        if (QMessageBox::question(this, u"彻底删除"_s,
                                  u"彻底删除 %1 项？此操作不可恢复！"_s.arg(ids.size()))
            != QMessageBox::Yes)
            return;
        m_api->recycleRemove(ids, [this](const ApiResult &r) {
            if (!r.ok) { QMessageBox::warning(this, u"删除失败"_s, r.error); return; }
            refreshRecycle();
        });
    };
    connect(refreshBtn, &QPushButton::clicked, this, &MainWindow::refreshRecycle);
    connect(restoreBtn, &QPushButton::clicked, this,
            [this, selectedRecordIds, recoverIds]() { recoverIds(selectedRecordIds()); });
    connect(removeBtn, &QPushButton::clicked, this,
            [this, selectedRecordIds, removeIds]() { removeIds(selectedRecordIds()); });
    // 右键菜单：恢复 / 彻底删除（右键未选中的行时先选中它）
    connect(m_recycleView, &QTreeWidget::customContextMenuRequested, this,
            [this, selectedRecordIds, recoverIds, removeIds](const QPoint &pos) {
        QTreeWidgetItem *it = m_recycleView->itemAt(pos);
        if (!it) return;
        if (!it->isSelected()) {
            m_recycleView->clearSelection();
            it->setSelected(true);
        }
        const QStringList ids = selectedRecordIds();
        QMenu menu(this);
        connect(menu.addAction(u"恢复"_s), &QAction::triggered, this,
                [recoverIds, ids]() { recoverIds(ids); });
        connect(menu.addAction(u"彻底删除"_s), &QAction::triggered, this,
                [removeIds, ids]() { removeIds(ids); });
        menu.exec(m_recycleView->viewport()->mapToGlobal(pos));
    });
    connect(cleanBtn, &QPushButton::clicked, this, [this]() {
        if (m_recycleView->topLevelItemCount() == 0) return;
        if (QMessageBox::question(this, u"清空回收站"_s,
                                  u"清空回收站将彻底删除全部 %1 个文件，不可恢复。确定？"_s
                                      .arg(m_recycleView->topLevelItemCount()))
            != QMessageBox::Yes)
            return;
        m_api->recycleClearAll([this](const ApiResult &r) {
            if (!r.ok) { QMessageBox::warning(this, u"清空失败"_s, r.error); return; }
            refreshRecycle();
        });
    });
}

// ---------------------------------------------------------------- 我的分享

void MainWindow::setupSharePage()
{
    auto *page = new QWidget;
    auto *lay = new QVBoxLayout(page);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(8);
    auto *top = new QHBoxLayout;
    auto *info = new QLabel(u"我的分享"_s);
    info->setStyleSheet(u"color:#6B7280;"_s);
    auto *saveBtn = new QPushButton(u"转存他人分享"_s);
    saveBtn->setObjectName(u"primaryBtn"_s);
    auto *copyBtn = new QPushButton(u"复制链接"_s);
    copyBtn->setObjectName(u"toolBtn"_s);
    auto *cancelBtn = new QPushButton(u"取消分享"_s);
    cancelBtn->setObjectName(u"toolBtn"_s);
    auto *refreshBtn = new QPushButton;
    refreshBtn->setObjectName(u"iconBtn"_s);
    refreshBtn->setIcon(style()->standardIcon(QStyle::SP_BrowserReload));
    refreshBtn->setFlat(true);
    top->addWidget(info);
    top->addStretch(1);
    top->addWidget(refreshBtn);
    top->addWidget(copyBtn);
    top->addWidget(cancelBtn);
    top->addWidget(saveBtn);
    m_shareView = new QTreeWidget;
    m_shareView->setHeaderLabels({u"标题"_s, u"链接"_s, u"有效期"_s, u"浏览/转存"_s});
    m_shareView->setRootIsDecorated(false);
    m_shareView->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_shareView->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_shareView->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_shareView->setAlternatingRowColors(true);
    lay->addLayout(top);
    lay->addWidget(m_shareView, 1);
    m_stack->addWidget(page);

    QObject::connect(refreshBtn, &QPushButton::clicked, this, &MainWindow::refreshShares);
    QObject::connect(saveBtn, &QPushButton::clicked, this, [this]() { shareSaveFlow(this, m_api); });
    QObject::connect(copyBtn, &QPushButton::clicked, this, [this]() {
        const auto sel = m_shareView->selectedItems();
        if (sel.isEmpty()) { statusBar()->showMessage(u"请先选中分享"_s, 3000); return; }
        QStringList urls;
        for (auto *it : sel) urls << it->data(0, Qt::UserRole + 1).toString();
        QApplication::clipboard()->setText(urls.join(u"\n"_s));
        statusBar()->showMessage(u"已复制 %1 条链接"_s.arg(urls.size()), 3000);
    });
    QObject::connect(cancelBtn, &QPushButton::clicked, this, [this]() {
        const auto sel = m_shareView->selectedItems();
        if (sel.isEmpty()) { statusBar()->showMessage(u"请先选中分享"_s, 3000); return; }
        if (QMessageBox::question(this, u"取消分享"_s,
                                  u"取消 %1 条分享？链接将失效。"_s.arg(sel.size()))
            != QMessageBox::Yes) return;
        QStringList ids;
        for (auto *it : sel) ids << it->data(0, Qt::UserRole).toString();
        m_api->cancelShare(ids, [this](const ApiResult &r) {
            if (!r.ok) { QMessageBox::warning(this, u"取消分享"_s, r.error); return; }
            refreshShares();
        });
    });
}

void MainWindow::refreshShares()
{
    m_api->myShares(1, 100, [this](const ApiResult &r) {
        m_shareView->clear();
        if (!r.ok) { statusBar()->showMessage(u"分享列表加载失败："_s + r.error, 5000); return; }
        for (const auto &v : r.data.value(u"list"_s).toArray()) {
            const auto o = v.toObject();
            auto *it = new QTreeWidgetItem(m_shareView);
            it->setText(0, o.value(u"title"_s).toString());
            it->setText(1, o.value(u"share_url"_s).toString());
            const qint64 exp = qint64(o.value(u"expired_at"_s).toDouble());
            it->setText(2, o.value(u"expired_type"_s).toInt() == 1 ? u"永久"_s
                        : QDateTime::fromMSecsSinceEpoch(exp).toString(u"yyyy-MM-dd"_s));
            it->setText(3, u"%1 / %2"_s.arg(o.value(u"click_pv"_s).toInt()).arg(o.value(u"save_pv"_s).toInt()));
            it->setData(0, Qt::UserRole, o.value(u"share_id"_s).toString());
            it->setData(0, Qt::UserRole + 1, o.value(u"share_url"_s).toString());
        }
    });
}

void MainWindow::refreshRecycle()
{
    m_recycleInfo->setText(u"加载中…"_s);
    m_api->fetchRecycleList(1, 200, [this](bool ok, const QJsonArray &list,
                                           qint64 total, const QString &err) {
        if (!ok) {
            // 加载失败保留旧列表（清空会让用户误以为条目被删光）
            m_recycleInfo->setText(u"加载失败："_s + err + u"（显示上次内容）"_s);
            return;
        }
        m_recycleView->clear();
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        for (const auto &v : list) {
            const QJsonObject f = v.toObject();
            auto *it = new QTreeWidgetItem(m_recycleView);
            // 回收站列表无 dir 字段；其 file_type 语义：0=目录 1=文件（与直觉相反，实测）
            const bool isDir = f.contains(u"dir"_s)
                ? f.value(u"dir"_s).toBool()
                : f.value(u"file_type"_s).toInt() == 0;
            it->setIcon(0, style()->standardIcon(isDir ? QStyle::SP_DirIcon
                                                       : QStyle::SP_FileIcon));
            it->setText(0, f.value(u"file_name"_s).toString());
            it->setText(1, isDir ? u"—"_s
                        : FileListModel::formatSize(qint64(f.value(u"size"_s).toDouble())));
            // move_recycle_at：进站时间（ms）
            const qint64 at = qint64(f.value(u"move_recycle_at"_s).toDouble());
            it->setText(2, at > 0 ? QDateTime::fromMSecsSinceEpoch(at).toString(u"MM-dd hh:mm"_s)
                                  : u"—"_s);
            // 普通文件 10 天后进深度回收（member.deep_recycle_stat.recycle_normal_serve_days）
            const qint64 days = at > 0 ? 10 - (now - at) / 86400000 : -1;
            it->setText(3, days >= 0 ? u"%1 天"_s.arg(days) : u"—"_s);
            it->setData(0, Qt::UserRole, f.value(u"record_id"_s).toString());
            it->setData(0, Qt::UserRole + 1, f.value(u"fid"_s).toString());   // fid 备用
        }
        m_recycleInfo->setText(u"共 %1 项 · 普通文件保留 10 天"_s.arg(list.size()));
    });
}

void MainWindow::setupTransferPage()
{
    m_transferView = new QTreeWidget;
    m_transferView->setHeaderLabels({u"文件"_s, u"类型"_s, u"进度"_s, u"速度"_s, u"状态"_s});
    m_transferView->setRootIsDecorated(false);
    m_transferView->header()->setStretchLastSection(false);
    m_transferView->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_transferView->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_transferView, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        QTreeWidgetItem *tw = m_transferView->itemAt(pos);
        if (!tw) return;
        const int idx = m_transferView->indexOfTopLevelItem(tw);
        auto *item = m_transfers->items().value(idx);
        if (!item) return;
        QMenu menu;
        if (item->state == TransferItem::Running || item->state == TransferItem::Preparing
            || item->state == TransferItem::Queued) {
            connect(menu.addAction(u"取消"_s), &QAction::triggered,
                    this, [this, item]() { m_transfers->cancel(item); });
        }
        connect(menu.addAction(u"从列表移除"_s), &QAction::triggered,
                this, [this, item]() { m_transfers->remove(item); });
        menu.exec(m_transferView->viewport()->mapToGlobal(pos));
    });
    m_stack->addWidget(m_transferView);

    // 新任务 → 刷新列表、切到传输页（官方行为），侧边栏按钮显示进行中数量
    connect(m_transfers, &TransferManager::itemAdded, this, [this](int row) {
        Q_UNUSED(row);
        refreshTransferView();
        updateNavBadges();
        m_stack->setCurrentIndex(1);
        m_navTransfers->setChecked(true);
    });
    connect(m_transfers, &TransferManager::itemChanged, this, [this](int row) {
        if (row >= 0 && row < m_transfers->items().size())
            updateTransferRow(row);
        else
            refreshTransferView();
        updateNavBadges();
    });
    connect(m_transfers, &TransferManager::allTransfersFinished, this, [this]() {
        updateNavBadges();
        statusBar()->showMessage(u"全部传输完成"_s, 4000);
    });
}

// ---------------------------------------------------------------- 账号区

void MainWindow::updateAccountArea(const QJsonObject &member)
{
    const QString mt = member.value(u"member_type"_s).toString();
    const QString label = (mt == u"NORMAL") ? u"普通会员"_s
                       : (mt == u"SUPER_VIP"_s || mt == u"Z_VIP"_s) ? u"超级会员"_s : mt;
    const qint64 used = qint64(member.value(u"use_capacity"_s).toDouble())
                      + qint64(member.value(u"secret_use_capacity"_s).toDouble());
    const qint64 total = qint64(member.value(u"total_capacity"_s).toDouble())
                       + qint64(member.value(u"secret_total_capacity"_s).toDouble());
    m_memberLabel->setText(label);
    m_capacityLabel->setText(u"%1 / %2"_s.arg(FileListModel::formatSize(used),
                                               FileListModel::formatSize(total)));
    if (total > 0)
        m_capacityBar->setValue(int(used * 100 / total));
}

// 侧边栏账号按钮：昵称（过长缩写）+ 展开箭头
void MainWindow::updateAccountBtn()
{
    QString name = m_accountName;
    if (!name.isEmpty() && name.size() > 14)
        name = name.left(12) + u"…"_s;   // 过长缩写，避免把侧边栏撑宽
    m_accountBtn->setText(name.isEmpty() ? u"账号 ▾"_s : name + u" ▾"_s);
}

void MainWindow::updateNavBadges()
{
    int active = 0;
    for (const auto *t : m_transfers->items())
        if (t->state == TransferItem::Queued || t->state == TransferItem::Preparing
            || t->state == TransferItem::Running)
            ++active;
    m_navTransfers->setText(active > 0 ? u"传输 · %1"_s.arg(active) : u"传输"_s);
}

void MainWindow::showAccountMenu()
{
    QMenu menu(this);
    if (!m_accountName.isEmpty()) {
        QAction *id = menu.addAction(m_accountName);   // 完整昵称（按钮上可能被缩写）
        id->setEnabled(false);
        menu.addSeparator();
    }
    connect(menu.addAction(u"切换账号…"_s), &QAction::triggered, this, &MainWindow::switchAccount);
    connect(menu.addAction(u"退出登录"_s), &QAction::triggered, this, &MainWindow::logout);
    menu.addSeparator();
    connect(menu.addAction(u"更改下载目录…"_s), &QAction::triggered, this, &MainWindow::chooseDownloadDir);
    menu.addSeparator();
    connect(menu.addAction(u"关于"_s), &QAction::triggered, this, &MainWindow::showAbout);
    // 按钮在侧边栏底部：菜单向上弹
    const QSize sz = menu.sizeHint();
    const QPoint pos = m_accountBtn->mapToGlobal(QPoint(0, 0));
    menu.exec(QPoint(pos.x(), pos.y() - sz.height()));
}

bool MainWindow::hasActiveTransfers() const
{
    for (const auto *t : m_transfers->items())
        if (t->state == TransferItem::Running || t->state == TransferItem::Preparing)
            return true;
    return false;
}

void MainWindow::switchAccount()
{
    const QString extra = hasActiveTransfers()
        ? u"\n\n注意：还有传输任务正在进行，继续将中断。"_s : QString();
    if (QMessageBox::question(this, u"切换账号"_s,
                              u"切换账号将结束当前会话，需要重新扫码登录。"_s + extra)
        != QMessageBox::Yes)
        return;
    m_api->clearSession();
    qApp->exit(1000);   // main.cpp 里以 1000 退出码重走登录流程
}

void MainWindow::logout()
{
    const QString extra = hasActiveTransfers()
        ? u"\n\n注意：还有传输任务正在进行，继续将中断。"_s : QString();
    if (QMessageBox::question(this, u"退出登录"_s,
                              u"确定退出当前账号吗？"_s + extra)
        != QMessageBox::Yes)
        return;
    m_api->clearSession();
    qApp->exit(1000);
}

// ---------------------------------------------------------------- 导航

void MainWindow::refresh()
{
    if (m_recentMode) { showRecent(); return; }
    m_searchQuery.clear();   // 任何目录导航都退出搜索态
    if (m_path.isEmpty()) m_path.append({u"0"_s, u"全部文件"_s});
    const QString fid = m_path.last().fid;
    m_statusLeft->setText(u"正在加载…"_s);
    m_api->fetchFileList(fid, [this](bool ok, const QJsonArray &list, const QString &err) {
        if (m_recentMode) return;   // 等待期间切到了"最近"：别用目录结果覆盖
        if (!ok) {
            m_statusLeft->setText(u"加载失败"_s);
            QMessageBox::warning(this, u"加载失败"_s, err);
            return;
        }
        m_model->setFiles(list);
        m_statusLeft->setText(u"共 %1 个项目"_s.arg(list.size()));
        updateBreadcrumb();
        // 无头播放自检：QUARK_PLAY=文件名（可只写前缀）→ 列表加载后自动双击该视频
        const QString autoPlay = qEnvironmentVariable("QUARK_PLAY");
        if (!autoPlay.isEmpty() && !m_autoPlayDone) {
            m_autoPlayDone = true;
            for (int i = 0; i < m_model->rowCount(); ++i) {
                const QJsonObject f = m_model->at(i);
                if (isVideoEntry(f) && f.value(u"file_name"_s).toString().contains(autoPlay)) {
                    qWarning() << "[selftest] auto-play:" << f.value(u"file_name"_s).toString()
                               << "fid=" << f.value(u"fid"_s).toString();
                    playEntry(f);
                    return;
                }
            }
            qWarning() << "[selftest] QUARK_PLAY: no video matched" << autoPlay;
        }
    }, m_sort);
    // 用户信息 → 侧边栏账号区
    m_api->fetchMember([this](const ApiResult &r) {
        if (r.ok) updateAccountArea(r.data);
    });
}

void MainWindow::navigateTo(const QString &fid, const QString &name)
{
    m_recentMode = false;   // 进入目录即退出最近视图
    if (m_navFiles) m_navFiles->setChecked(true);
    // 回退到已有层级则截断，否则追加
    int found = -1;
    for (int i = 0; i < m_path.size(); ++i)
        if (m_path[i].fid == fid) { found = i; break; }
    if (found >= 0) m_path = m_path.mid(0, found + 1);
    else m_path.append({fid, name});
    refresh();
}

void MainWindow::goBack()
{
    if (!m_searchQuery.isEmpty()) { exitSearch(); return; }
    if (m_recentMode) {
        m_recentMode = false;
        if (m_navFiles) m_navFiles->setChecked(true);
        refresh();
        return;   // 返回=退出最近视图
    }
    if (m_path.size() > 1) {
        m_path.removeLast();
        refresh();
    }
}

// 全局搜索：结果直接进文件列表（双击/右键操作照常，fid 都在）
void MainWindow::runSearch(const QString &q)
{
    m_searchQuery = q;
    m_statusLeft->setText(u"搜索“%1”…"_s.arg(q));
    m_api->searchFiles(q, 1, 200, [this, q](bool ok, const QJsonArray &list,
                                            qint64 total, const QString &err) {
        if (m_searchQuery != q) return;   // 已退出/换了关键词
        if (!ok) {
            m_statusLeft->setText(u"搜索失败"_s);
            QMessageBox::warning(this, u"搜索失败"_s, err);
            return;
        }
        m_model->setFiles(list);
        m_crumbLabel->setText(u"<span style='font-weight:600'>搜索：%1</span>（%2 项，点返回退出）"_s
                                  .arg(q.toHtmlEscaped()).arg(list.size()));
        m_statusLeft->setText(u"搜索“%1”：共 %2 项"_s.arg(q).arg(total));
    });
}

void MainWindow::exitSearch()
{
    m_searchQuery.clear();
    m_search->clear();
    refresh();
}

// 最近文件：复用文件页（列表/网格、右键、双击打开全部可用）。
// 数据来自官方 /behavior/recent/list（跨目录，按最近播放/查看等分组）。
void MainWindow::showRecent()
{
    m_recentMode = true;
    if (m_navRecent) m_navRecent->setChecked(true);   // 无头钩子/代码调用时同步侧边栏
    m_searchQuery.clear();
    m_search->clear();
    m_stack->setCurrentIndex(0);
    m_statusLeft->setText(u"正在加载最近文件…"_s);
    m_crumbLabel->setText(u"<span style='font-weight:600'>最近文件</span>"_s);
    m_api->fetchRecentFiles(60, [this](bool ok, const QJsonArray &list, const QString &err) {
        if (!m_recentMode) return;   // 等待期间已切走
        if (!ok) {
            m_statusLeft->setText(u"最近文件加载失败"_s);
            QMessageBox::warning(this, u"加载失败"_s, err);
            return;
        }
        m_model->setFiles(list);
        m_statusLeft->setText(u"最近 %1 项"_s.arg(list.size()));
    });
}

void MainWindow::updateBreadcrumb()
{
    if (m_recentMode) {
        m_crumbLabel->setText(u"<span style='font-weight:600'>最近文件</span>"_s);
        return;
    }
    // 富文本面包屑：历史层级为链接，当前层级加粗
    QString html;
    for (int i = 0; i < m_path.size(); ++i) {
        if (i > 0)
            html += u" <span style='color:#9CA3AF'>›</span> "_s;
        const QString name = m_path[i].name.toHtmlEscaped();
        if (i == m_path.size() - 1)
            html += u"<span style='font-weight:600'>%1</span>"_s.arg(name);
        else
            html += u"<a href='%1' style='text-decoration:none;color:#374151'>%2</a>"_s
                        .arg(m_path[i].fid, name);
    }
    m_crumbLabel->setText(html);
}

// ---------------------------------------------------------------- 交互

QList<QJsonObject> MainWindow::selectedEntries() const
{
    QList<QJsonObject> out;
    if (m_gridMode) {
        const auto sel = m_grid->selectionModel()->selectedIndexes();
        for (const auto &idx : sel)
            if (idx.column() == FileListModel::ColName)
                out.append(idx.data(FileListModel::JsonRole).toJsonObject());
    } else {
        const auto sel = m_view->selectionModel()->selectedRows(FileListModel::ColName);
        for (const auto &idx : sel)
            out.append(idx.data(FileListModel::JsonRole).toJsonObject());
    }
    return out;
}

void MainWindow::onActivated(const QModelIndex &idx)
{
    const QJsonObject o = idx.data(FileListModel::JsonRole).toJsonObject();
    openEntry(o);
}

// 音频文件：转码服务不管音频，走原始文件直链播放
// 图片文件：双击进看图器
static bool isImageEntry(const QJsonObject &o)
{
    if (o.value(u"dir"_s).toBool()) return false;
    if (o.value(u"format_type"_s).toString().startsWith(u"image"_s)) return true;
    static const QStringList exts = {u".jpg"_s, u".jpeg"_s, u".png"_s, u".gif"_s, u".bmp"_s,
                                     u".webp"_s, u".heic"_s};
    const QString name = o.value(u"file_name"_s).toString();
    for (const QString &e : exts)
        if (name.endsWith(e, Qt::CaseInsensitive)) return true;
    return false;
}

static bool isAudioEntry(const QJsonObject &o)
{
    if (o.value(u"dir"_s).toBool()) return false;
    if (o.value(u"format_type"_s).toString().startsWith(u"audio"_s)) return true;
    static const QStringList exts = {u".mp3"_s, u".flac"_s, u".wav"_s, u".ape"_s, u".m4a"_s,
                                     u".aac"_s, u".ogg"_s, u".wma"_s, u".opus"_s};
    const QString name = o.value(u"file_name"_s).toString();
    for (const QString &e : exts)
        if (name.endsWith(e, Qt::CaseInsensitive)) return true;
    return false;
}

// 文档预览：服务端转码成整页图片（PDF/Office/TXT 等）
static bool isDocEntry(const QJsonObject &o)
{
    if (o.value(u"dir"_s).toBool()) return false;
    const QString mime = o.value(u"format_type"_s).toString();
    if (mime == u"application/pdf"_s || mime.startsWith(u"application/msword"_s)
        || mime.startsWith(u"application/vnd.openxmlformats"_s)
        || mime.startsWith(u"application/vnd.ms-"_s)
        || mime.startsWith(u"text/plain"_s) || mime == u"application/rtf"_s)
        return true;
    static const QStringList exts = {u".pdf"_s, u".doc"_s, u".docx"_s, u".xls"_s, u".xlsx"_s,
                                     u".ppt"_s, u".pptx"_s, u".txt"_s, u".md"_s, u".rtf"_s,
                                     u".csv"_s, u".epub"_s};
    const QString name = o.value(u"file_name"_s).toString();
    for (const QString &e : exts)
        if (name.endsWith(e, Qt::CaseInsensitive)) return true;
    return false;
}

void MainWindow::openEntry(const QJsonObject &o)
{
    if (o.value(u"dir"_s).toBool()) {
        navigateTo(o.value(u"fid"_s).toString(), o.value(u"file_name"_s).toString());
        return;
    }
    if (isVideoEntry(o))
        playEntry(o);
    else if (isAudioEntry(o))
        playAudioEntry(o);
    else if (isImageEntry(o))
        openImageViewer(o);
    else if (isDocEntry(o))
        openDocumentViewer(o);
    else
        downloadEntries({o});
}

// 图片查看器：收集当前列表的全部图片，双击项为起始
void MainWindow::openDocumentViewer(const QJsonObject &o)
{
    auto *dlg = new DocumentViewerDialog(m_api, o.value(u"fid"_s).toString(),
                                         o.value(u"file_name"_s).toString(), this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->show();
}

void MainWindow::openImageViewer(const QJsonObject &start)
{
    QList<ImageEntry> entries;
    int pos = 0;
    for (int i = 0; i < m_model->rowCount(); ++i) {
        const QJsonObject f = m_model->at(i);
        if (f.value(u"dir"_s).toBool() || !isImageEntry(f)) continue;
        if (f.value(u"fid"_s).toString() == start.value(u"fid"_s).toString())
            pos = entries.size();
        entries.append({f.value(u"fid"_s).toString(), f.value(u"file_name"_s).toString()});
    }
    if (entries.isEmpty()) return;
    auto *viewer = new ImageViewerDialog(m_api, entries, pos, this);
    viewer->setAttribute(Qt::WA_DeleteOnClose);
    viewer->show();
}

void MainWindow::onContextMenu(const QPoint &pos)
{
    const QModelIndex idx = m_gridMode ? m_grid->indexAt(pos) : m_view->indexAt(pos);
    if (!idx.isValid()) return;
    if (m_gridMode)
        m_grid->selectionModel()->select(idx, QItemSelectionModel::ClearAndSelect);
    else
        m_view->selectionModel()->select(idx, QItemSelectionModel::SelectCurrent
                                                 | QItemSelectionModel::Rows);
    const auto sel = selectedEntries();
    if (sel.isEmpty()) return;
    const bool single = sel.size() == 1;
    const QJsonObject o = sel.first();
    const bool isDir = o.value(u"dir"_s).toBool();
    const bool isVideo = isVideoEntry(o);

    QMenu menu(this);
    if (single && isDir) {
        connect(menu.addAction(u"打开"_s), &QAction::triggered, this, [this, o]() { openEntry(o); });
        connect(menu.addAction(u"下载文件夹…"_s), &QAction::triggered, this, [this, o]() { downloadFolder(o); });
    }
    if (isVideo)
        connect(menu.addAction(u"播放"_s), &QAction::triggered, this, [this, o]() { playEntry(o); });
    connect(menu.addAction(u"下载到本地…"_s), &QAction::triggered,
            this, &MainWindow::downloadSelected);
    menu.addSeparator();
    connect(menu.addAction(u"分享…"_s), &QAction::triggered, this, [this, sel]() {
        QStringList fids;
        for (const auto &o : sel) fids << o.value(u"fid"_s).toString();
        shareCreateFlow(this, m_api, fids, sel.first().value(u"file_name"_s).toString());
    });
    connect(menu.addAction(u"移动到…"_s), &QAction::triggered, this, [this]() { moveCopySelected(true); });
    connect(menu.addAction(u"复制到…"_s), &QAction::triggered, this, [this]() { moveCopySelected(false); });
    menu.addSeparator();
    if (single)
        connect(menu.addAction(u"重命名…"_s), &QAction::triggered, this, &MainWindow::doRename);
    connect(menu.addAction(u"删除"_s), &QAction::triggered, this, &MainWindow::doDelete);
    menu.exec(m_view->viewport()->mapToGlobal(pos));
}

void MainWindow::newFolder()
{
    const QString name = QInputDialog::getText(this, u"新建文件夹"_s, u"文件夹名称："_s,
                                               QLineEdit::Normal, u"新建文件夹"_s);
    if (name.isEmpty()) return;
    m_api->createFolder(m_path.last().fid, name, [this](const ApiResult &r) {
        if (!r.ok) QMessageBox::warning(this, u"新建失败"_s, r.error);
        refresh();
    });
}

// 移动/复制选中项：DirPickDialog 选目标目录（不能移进自身或其子目录——
// 服务端会拒绝，这里只挡最直接的"移到当前所在目录"无意义操作）
void MainWindow::moveCopySelected(bool move)
{
    const auto sel = selectedEntries();
    if (sel.isEmpty()) return;
    QStringList fids, names;
    for (const auto &o : sel) {
        fids << o.value(u"fid"_s).toString();
        names << o.value(u"file_name"_s).toString();
    }
    const QString curFid = m_path.last().fid;

    DirPickDialog dlg(m_api, curFid, m_path.last().name, this);
    if (dlg.exec() != QDialog::Accepted) return;
    if (dlg.selectedFid() == curFid) return;   // 目标=当前目录，无事可做

    const QString what = move ? u"移动"_s : u"复制"_s;
    auto done = [this, what, move, fids, dest = dlg.selectedFid()](const ApiResult &r) {
        if (!r.ok) {
            QMessageBox::warning(this, what + u"失败"_s, r.error);
            return;
        }
        waitTaskThenRefresh(r.data.value(u"task_id"_s).toString(), what);
    };
    if (move)
        m_api->moveFiles(fids, dlg.selectedFid(), done);
    else
        m_api->copyFiles(fids, dlg.selectedFid(), done);
    Q_UNUSED(names);
}

void MainWindow::doRename()
{
    const auto sel = selectedEntries();
    if (sel.size() != 1) return;
    const QJsonObject o = sel.first();
    const QString old = o.value(u"file_name"_s).toString();
    const QString name = QInputDialog::getText(this, u"重命名"_s, u"新名称："_s,
                                               QLineEdit::Normal, old);
    if (name.isEmpty() || name == old) return;
    m_api->renameFile(o.value(u"fid"_s).toString(), name, [this](const ApiResult &r) {
        if (!r.ok) QMessageBox::warning(this, u"重命名失败"_s, r.error);
        refresh();
    });
}

void MainWindow::doDelete()
{
    const auto sel = selectedEntries();
    if (sel.isEmpty()) return;
    QStringList fids, names;
    for (const auto &o : sel) {
        fids << o.value(u"fid"_s).toString();
        names << o.value(u"file_name"_s).toString();
    }
    if (QMessageBox::question(this, u"删除"_s,
                              u"确定删除 %1 吗？"_s.arg(names.join(u"、"_s)))
        != QMessageBox::Yes)
        return;
    m_api->deleteFiles(fids, [this](const ApiResult &r) {
        if (!r.ok) {
            QMessageBox::warning(this, u"删除失败"_s, r.error);
            return;
        }
        waitTaskThenRefresh(r.data.value(u"task_id"_s).toString(), u"删除"_s);
    });
}

void MainWindow::waitTaskThenRefresh(const QString &taskId, const QString &what)
{
    if (taskId.isEmpty()) { refresh(); return; }
    m_statusLeft->setText(what + u"进行中…"_s);
    auto *pollCount = new int(0);
    auto *timer = new QTimer(this);
    timer->setInterval(800);
    connect(timer, &QTimer::timeout, this, [this, timer, pollCount, taskId]() {
        if (++(*pollCount) > 40) {   // ~32s 兜底
            timer->stop();
            timer->deleteLater();
            delete pollCount;
            refresh();
            return;
        }
        m_api->fetchTask(taskId, [this, timer, pollCount](const ApiResult &r) {
            const int st = int(r.data.value(u"status"_s).toDouble(-1));
            if (st >= 2 || !r.ok) {   // 2=完成
                timer->stop();
                timer->deleteLater();
                delete pollCount;
                refresh();
            }
        });
    });
    timer->start();
}

void MainWindow::downloadSelected() { downloadEntries(selectedEntries()); }

void MainWindow::downloadEntries(const QList<QJsonObject> &entries)
{
    if (entries.isEmpty()) return;
    const QString dir = QFileDialog::getExistingDirectory(
        this, u"选择保存位置"_s, m_downloadDir);
    if (dir.isEmpty()) return;
    m_downloadDir = dir;
    for (const auto &o : entries) {
        if (o.value(u"dir"_s).toBool()) continue;   // 目录下载后续版本支持
        m_transfers->enqueueDownload(o.value(u"fid"_s).toString(),
                                     o.value(u"file_name"_s).toString(),
                                     qint64(o.value(u"size"_s).toDouble()), dir);
    }
}

// 文件夹下载：递归列目录 + 现有单文件下载队列（本地保持目录结构）
void MainWindow::downloadFolder(const QJsonObject &dirEntry)
{
    const QString fid = dirEntry.value(u"fid"_s).toString();
    const QString name = dirEntry.value(u"file_name"_s).toString();
    const QString base = QFileDialog::getExistingDirectory(
        this, u"选择保存位置"_s, m_downloadDir);
    if (base.isEmpty()) return;
    m_downloadDir = base;
    downloadFolderTo(fid, name, base);
    m_stack->setCurrentIndex(1);   // 跳到传输页看进度
}

void MainWindow::downloadFolderTo(const QString &fid, const QString &name, const QString &base)
{
    const QString root = QDir(base).filePath(name);
    QDir().mkpath(root);
    auto *count = new int(0);
    QPointer<MainWindow> self(this);
    std::function<void(const QString &, const QString &)> walk =
        [this, self, count, &walk](const QString &pfid, const QString &localPath) {
        m_api->fetchFileList(pfid, [this, self, count, localPath, &walk](
                                       bool ok, const QJsonArray &list, const QString &) {
            if (!self || !ok) return;
            for (const auto &v : list) {
                const QJsonObject f = v.toObject();
                const QString fn = f.value(u"file_name"_s).toString();
                if (f.value(u"dir"_s).toBool()) {
                    const QString sub = QDir(localPath).filePath(fn);
                    QDir().mkpath(sub);
                    walk(f.value(u"fid"_s).toString(), sub);
                } else {
                    m_transfers->enqueueDownload(f.value(u"fid"_s).toString(), fn,
                                                 qint64(f.value(u"size"_s).toDouble()), localPath);
                    ++(*count);
                }
            }
            statusBar()->showMessage(u"文件夹下载：已加入 %1 个任务"_s.arg(*count), 5000);
        });
    };
    walk(fid, root);
}

void MainWindow::playEntry(const QJsonObject &o)
{
    const QString fid = o.value(u"fid"_s).toString();
    const QString name = o.value(u"file_name"_s).toString();
    statusBar()->showMessage(u"正在获取播放地址…"_s, 3000);

    // 当前目录里的字幕文件 → 播放器字幕候选（同名字幕自动加载）
    QList<CloudSubtitle> subs;
    for (int i = 0; i < m_model->rowCount(); ++i) {
        const QJsonObject f = m_model->at(i);
        if (f.value(u"dir"_s).toBool()) continue;
        const QString fn = f.value(u"file_name"_s).toString();
        for (const QString &ext : {u".srt"_s, u".ass"_s, u".ssa"_s, u".vtt"_s})
            if (fn.endsWith(ext, Qt::CaseInsensitive)) {
                subs.append({fn, f.value(u"fid"_s).toString()});
                break;
            }
    }

    m_api->fetchPlayInfo(fid, [this, name, subs](bool ok, const QJsonObject &data, const QString &err) {
        if (!ok) {
            // 转码中或失败：回退到下载原文件
            const QString msg = err;
            if (msg.contains(u"transcoding"_s) || msg.contains(u"转码"_s)) {
                QMessageBox::information(this, name, u"视频转码中，暂不能在线播放。"_s);
            } else {
                QMessageBox::warning(this, u"播放失败"_s, err);
            }
            return;
        }
        // 全部可用流（不同分辨率），默认清晰度作为初始
        const QJsonArray list = data.value(u"video_list"_s).toArray();
        QList<PlayStream> streams;
        int initial = 0;
        const QString def = data.value(u"default_resolution"_s).toString();
        for (const auto &v : list) {
            const QJsonObject vo = v.toObject();
            const QString url = vo.value(u"video_info"_s).toObject().value(u"url"_s).toString();
            if (url.isEmpty()) continue;
            const QString res = vo.value(u"resolution"_s).toString();
            if (res == def) initial = streams.size();
            streams.append({res, url});
        }
        if (streams.isEmpty()) {
            QMessageBox::warning(this, u"播放失败"_s, u"未找到可播放的流"_s);
            return;
        }
        // 上次播放进度（云同步）：官方播放器播过会记录在 last_play_info.time
        const double resumeAt = data.value(u"last_play_info"_s).toObject().value(u"time"_s).toDouble();
        auto *player = new PlayerWindow(name, streams, initial, m_api->userAgent(),
                                        subs, m_api, resumeAt);
        player->show();
    });
}

// 音频：无转码流，用 download 直链 + 登录 Cookie 直接喂 mpv
void MainWindow::playAudioEntry(const QJsonObject &o)
{
    const QString fid = o.value(u"fid"_s).toString();
    const QString name = o.value(u"file_name"_s).toString();
    statusBar()->showMessage(u"正在获取播放地址…"_s, 3000);
    m_api->fetchDownloadUrl(fid, [this, name](bool ok, const QString &url, const QString &err) {
        if (!ok) {
            QMessageBox::warning(this, u"播放失败"_s, err);
            return;
        }
        QList<PlayStream> streams;
        streams.append({u"原始"_s, url});
        auto *player = new PlayerWindow(name, streams, 0, m_api->userAgent(), {}, m_api);
        player->show();
    });
}

void MainWindow::playSelected()
{
    const auto sel = selectedEntries();
    if (!sel.isEmpty()) playEntry(sel.first());
}

void MainWindow::uploadFiles()
{
    const QStringList files = QFileDialog::getOpenFileNames(this, u"选择要上传的文件"_s,
                                                            QDir::homePath());
    if (files.isEmpty()) return;
    QList<QPair<QString, bool>> paths;
    for (const QString &f : files) paths.append({f, false});
    uploadPaths(paths);   // 走统一的冲突检查
}

// 文件夹上传：递归建远端目录（mkdir 响应带 fid），再逐文件入队
void MainWindow::uploadFolder()
{
    const QString dir = QFileDialog::getExistingDirectory(this, u"选择要上传的文件夹"_s,
                                                          QDir::homePath());
    if (dir.isEmpty()) return;
    uploadPaths({{dir, true}});
}

// 拖拽/选择上传入口：先查目标目录重名，按用户选择 覆盖/保留两者/跳过
// （只检查顶层名称；子目录内的重名交给服务端自动重命名）
void MainWindow::uploadPaths(const QList<QPair<QString, bool>> &paths)
{
    if (paths.isEmpty()) return;
    const QString baseFid = m_path.last().fid;
    m_api->fetchFileList(baseFid, [this, paths, baseFid](bool ok, const QJsonArray &list,
                                                         const QString &) {
        if (!ok) { startUpload(paths, baseFid); return; }   // 列表不可得：按服务端自动重命名
        QHash<QString, QString> existing;   // 目标目录里 文件名 → fid
        for (const auto &v : list) {
            const QJsonObject o = v.toObject();
            existing.insert(o.value(u"file_name"_s).toString(), o.value(u"fid"_s).toString());
        }
        QStringList conflicts;
        for (const auto &p : paths) {
            const QString n = QFileInfo(p.first).fileName();
            if (existing.contains(n) && !conflicts.contains(n)) conflicts << n;
        }
        if (conflicts.isEmpty()) { startUpload(paths, baseFid); return; }

        QMessageBox box(this);
        box.setWindowTitle(u"重名文件"_s);
        box.setIcon(QMessageBox::Question);
        QString preview = QStringList(conflicts.mid(0, 8)).join(u"\n"_s);
        if (conflicts.size() > 8) preview += u"\n…"_s;
        box.setText(u"目标目录已有 %1 个同名项目：\n\n%2\n\n如何处理？"_s
                        .arg(conflicts.size()).arg(preview));
        box.setInformativeText(u"覆盖 = 先删除云盘同名项目再上传；"
                               u"保留两者 = 服务端自动重命名；跳过 = 不上传这些项目。"_s);
        auto *overBtn = box.addButton(u"覆盖"_s, QMessageBox::DestructiveRole);
        auto *keepBtn = box.addButton(u"保留两者"_s, QMessageBox::AcceptRole);
        auto *skipBtn = box.addButton(u"跳过"_s, QMessageBox::RejectRole);
        auto *cancelBtn = box.addButton(QMessageBox::Cancel);
        Q_UNUSED(overBtn);
        box.exec();
        if (box.clickedButton() == cancelBtn || !box.clickedButton()) return;
        if (box.clickedButton() == keepBtn) { startUpload(paths, baseFid); return; }
        if (box.clickedButton() == skipBtn) {
            QList<QPair<QString, bool>> kept;
            for (const auto &p : paths)
                if (!conflicts.contains(QFileInfo(p.first).fileName())) kept << p;
            if (kept.isEmpty()) statusBar()->showMessage(u"重名项目已全部跳过"_s, 3000);
            else startUpload(kept, baseFid);
            return;
        }
        // 覆盖：先删同名条目（异步任务），落地后再上传
        QStringList delFids;
        for (const QString &n : conflicts) delFids << existing.value(n);
        m_api->deleteFiles(delFids, [this, paths, baseFid](const ApiResult &dr) {
            if (!dr.ok) {
                QMessageBox::warning(this, u"覆盖"_s, u"删除同名文件失败："_s + dr.error);
                return;
            }
            const QString tid = dr.data.value(u"task_id"_s).toString();
            if (tid.isEmpty()) { startUpload(paths, baseFid); return; }
            auto poll = std::make_shared<std::function<void(int)>>();
            *poll = [this, tid, paths, baseFid, poll](int n) {
                if (n > 40) { startUpload(paths, baseFid); return; }   // 兜底：超时直接传
                m_api->fetchTask(tid, [this, paths, baseFid, poll, n](const ApiResult &r) {
                    if (r.data.value(u"status"_s).toInt() == 2) {
                        startUpload(paths, baseFid);
                    } else {
                        QTimer::singleShot(500, this, [poll, n]() { (*poll)(n + 1); });
                    }
                });
            };
            (*poll)(0);
        });
    });
}

// 拖拽/文件夹上传共用入口。同步链：逐个 mkdir（可能几百 ms），
// 量大时用进度对话框挡住重复触发
void MainWindow::startUpload(const QList<QPair<QString, bool>> &paths, const QString &baseFid)
{
    struct Ctx { QList<QPair<QString, bool>> remaining;   // 待处理本地路径（dir 标记）
                 QString parentFid;                        // 当前远端父目录
                 QString rel;                              // 当前相对路径（显示用）
                 QList<QPair<QString, QString>> files;     // <本地文件, 远端fid>
    };
    auto *ctx = new Ctx{{paths}, baseFid, {}, {}};

    auto *dlg = new QProgressDialog(u"正在创建目录结构…"_s, QString(), 0, 0, this);
    dlg->setWindowModality(Qt::WindowModal);
    dlg->setMinimumDuration(300);

    // step(): 处理 ctx->remaining 队首；目录→mkdir 后展开子项，文件→收集。
    // shared_ptr 自持有：mkdir 是异步的，回调触发时栈帧早已返回，
    // 旧的 `&step` 引用捕获实际是 use-after-scope（会随机崩/跳过文件）。
    auto step = std::make_shared<std::function<void()>>();
    *step = [this, ctx, dlg, step]() {
        if (ctx->remaining.isEmpty()) {
            dlg->reset(); dlg->deleteLater();
            for (const auto &f : ctx->files)
                m_transfers->enqueueUpload(f.first, f.second);
            statusBar()->showMessage(u"已加入 %1 个上传任务"_s.arg(ctx->files.size()), 4000);
            delete ctx;
            return;
        }
        const auto [path, isDir] = ctx->remaining.takeFirst();
        if (!isDir) {
            ctx->files.append({path, ctx->parentFid});
            (*step)();
            return;
        }
        const QString name = QFileInfo(path).fileName();
        ctx->rel = name;
        dlg->setLabelText(u"创建目录 %1…"_s.arg(name));
        m_api->createFolder(ctx->parentFid, name, [this, ctx, dlg, step, path, name]
                            (const ApiResult &r) {
            QString fid = r.data.value(u"fid"_s).toString();
            if (!r.ok) {
                dlg->reset(); dlg->deleteLater();
                QMessageBox::warning(this, u"上传"_s, u"创建目录失败："_s + r.error);
                delete ctx;
                return;
            }
            if (fid.isEmpty()) {   // 兜底：响应未带 fid（理论不发生），跳过该子树
                QMessageBox::warning(this, u"上传"_s, u"创建目录 %1 未返回 fid，已跳过"_s.arg(name));
                (*step)();
                return;
            }
            ctx->parentFid = fid;
            QDir d(path);
            for (const QFileInfo &e : d.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot,
                                                      QDir::DirsFirst))
                ctx->remaining.prepend({e.absoluteFilePath(), e.isDir()});
            (*step)();
        });
    };
    (*step)();
}

void MainWindow::dragEnterEvent(QDragEnterEvent *e)
{
    if (e->mimeData()->hasUrls())
        e->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent *e)
{
    QList<QPair<QString, bool>> paths;
    for (const QUrl &u : e->mimeData()->urls()) {
        if (!u.isLocalFile()) continue;
        const QString p = u.toLocalFile();
        paths.append({p, QFileInfo(p).isDir()});
    }
    if (paths.isEmpty()) return;
    e->acceptProposedAction();
    uploadPaths(paths);
}

void MainWindow::chooseDownloadDir()
{
    const QString dir = QFileDialog::getExistingDirectory(this, u"默认下载目录"_s, m_downloadDir);
    if (!dir.isEmpty()) m_downloadDir = dir;
}

void MainWindow::showAbout()
{
    QMessageBox::about(this, u"关于 quark-linux"_s,
                       u"夸克网盘 Linux 客户端（非官方）\n\n"
                       u"Qt %1 · 协议层基于网页版逆向\n"
                       u"仅供建议学习交流使用"_s.arg(QString::fromLatin1(qVersion())));
}

// ---------------------------------------------------------------- 传输视图

QString MainWindow::stateText(const TransferItem *t) const
{
    switch (t->state) {
    case TransferItem::Queued: return u"排队中"_s;
    case TransferItem::Preparing: return t->hashPhase ? u"计算哈希…"_s : u"准备中…"_s;
    case TransferItem::Running: {
        if (t->total > 0) {
            const int pct = int(t->done * 100 / t->total);
            return QString::number(pct) + u"%"_s;
        }
        return u"传输中"_s;
    }
    case TransferItem::Done: return u"完成 ✓"_s;
    case TransferItem::Failed: return u"失败："_s + t->error;
    case TransferItem::Canceled: return u"已取消"_s;
    }
    return {};
}

void MainWindow::updateTransferRow(int row)
{
    const auto items = m_transfers->items();
    if (row < 0 || row >= items.size()) return;
    const TransferItem *t = items[row];
    QTreeWidgetItem *it = m_transferView->topLevelItem(row);
    if (!it) return;
    it->setText(0, t->fileName);
    it->setText(1, t->kind == TransferItem::Download ? u"下载"_s : u"上传"_s);
    it->setText(2, t->total > 0
                    ? u"%1 / %2"_s.arg(FileListModel::formatSize(t->done),
                                       FileListModel::formatSize(t->total))
                    : u"—"_s);
    it->setText(3, t->speed);
    it->setText(4, stateText(t));
}

void MainWindow::refreshTransferView()
{
    m_transferView->clear();
    const auto items = m_transfers->items();
    for (int i = 0; i < items.size(); ++i) {
        m_transferView->addTopLevelItem(new QTreeWidgetItem);
        updateTransferRow(i);
    }
}

void MainWindow::closeEvent(QCloseEvent *e)
{
    // 有传输进行中时提示
    if (hasActiveTransfers()) {
        const auto btn = QMessageBox::question(
            this, u"传输进行中"_s,
            u"还有传输任务正在进行，退出将中断。确定退出吗？"_s,
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (btn != QMessageBox::Yes) { e->ignore(); return; }
    }
    e->accept();
}
