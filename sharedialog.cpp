#include "sharedialog.h"
#include "quarkapi.h"
#include "dirpickdialog.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QEventLoop>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

QString parsePwdId(const QString &link)
{
    QString s = link.trimmed();
    const int pos = s.indexOf(u"/s/"_s);
    if (pos >= 0) s = s.mid(pos + 3);
    // 去掉 query/fragment
    for (QChar ch : {u'?', u'#', u'/'}) {
        const int i = s.indexOf(ch);
        if (i >= 0) s = s.left(i);
    }
    return s;
}

// 同步等待一个异步 API（模态流程内用，带超时兜底）
static ApiResult waitCall(std::function<void(QuarkApi::Callback)> fn, int ms = 30000)
{
    QEventLoop loop;
    ApiResult res;
    bool done = false;
    fn([&](const ApiResult &r) { res = r; done = true; loop.quit(); });
    QTimer::singleShot(ms, &loop, [&] { if (!done) loop.quit(); });
    loop.exec();
    return res;
}

static void pollTask(QuarkApi *api, const QString &tid)
{
    for (int i = 0; i < 30 && !tid.isEmpty(); ++i) {
        const auto r = waitCall([&](QuarkApi::Callback cb) { api->fetchTask(tid, cb); }, 8000);
        if (r.data.value(u"status"_s).toInt() == 2) return;
        QEventLoop l; QTimer::singleShot(600, &l, &QEventLoop::quit); l.exec();
    }
}

void shareCreateFlow(QWidget *parent, QuarkApi *api, const QStringList &fids, const QString &defaultTitle)
{
    QDialog dlg(parent);
    dlg.setWindowTitle(u"创建分享"_s);
    auto *form = new QFormLayout(&dlg);
    auto *title = new QLineEdit(defaultTitle);
    auto *expiry = new QComboBox;
    expiry->addItem(u"1 天"_s, 4);
    expiry->addItem(u"7 天"_s, 2);
    expiry->addItem(u"30 天"_s, 3);
    expiry->addItem(u"永久"_s, 1);
    expiry->setCurrentIndex(2);
    auto *pass = new QLineEdit;
    pass->setPlaceholderText(u"留空 = 无提取码（公开链接）"_s);
    pass->setMaxLength(4);
    form->addRow(u"标题"_s, title);
    form->addRow(u"有效期"_s, expiry);
    form->addRow(u"提取码"_s, pass);
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    form->addRow(bb);
    QObject::connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    QObject::connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() != QDialog::Accepted) return;

    const auto cr = waitCall([&](QuarkApi::Callback cb) {
        api->createShare(fids, title->text(), expiry->currentData().toInt(), pass->text().trimmed(), cb);
    });
    if (!cr.ok) { QMessageBox::warning(parent, u"分享"_s, u"创建失败："_s + cr.error); return; }
    pollTask(api, cr.data.value(u"task_id"_s).toString());
    // 从我的分享取链接（create 只回 task_id）
    const auto mp = waitCall([&](QuarkApi::Callback cb) { api->myShares(1, 5, cb); });
    QString url, pwd, code;
    for (const auto &v : mp.data.value(u"list"_s).toArray()) {
        const auto o = v.toObject();
        if (o.value(u"title"_s).toString() == title->text()) {
            url = o.value(u"share_url"_s).toString();
            pwd = o.value(u"pwd_id"_s).toString();
            code = o.value(u"passcode"_s).toString();
            break;
        }
    }
    if (url.isEmpty()) { QMessageBox::warning(parent, u"分享"_s, u"创建成功但未取到链接，请到\"我的分享\"查看"_s); return; }
    const QString full = code.isEmpty() ? url : url + u" 提取码: "_s + code;
    QApplication::clipboard()->setText(full);
    QMessageBox::information(parent, u"分享链接（已复制）"_s, full);
    Q_UNUSED(pwd);
}

void shareSaveFlow(QWidget *parent, QuarkApi *api)
{
    QDialog dlg(parent);
    dlg.setWindowTitle(u"转存分享"_s);
    dlg.resize(520, 480);
    auto *lay = new QVBoxLayout(&dlg);
    auto *link = new QLineEdit;
    link->setPlaceholderText(u"粘贴分享链接，如 https://pan.quark.cn/s/xxxx"_s);
    auto *pass = new QLineEdit;
    pass->setPlaceholderText(u"提取码（无则留空）"_s);
    pass->setMaxLength(4);
    auto *loadBtn = new QPushButton(u"解析链接"_s);
    auto *list = new QListWidget;
    auto *saveBtn = new QPushButton(u"转存到…"_s);
    saveBtn->setEnabled(false);
    lay->addWidget(link);
    lay->addWidget(pass);
    lay->addWidget(loadBtn);
    lay->addWidget(list, 1);
    lay->addWidget(saveBtn);

    QString pwdId, stoken;
    QList<QPair<QString, QString>> items;   // fid, share_fid_token
    QObject::connect(loadBtn, &QPushButton::clicked, &dlg, [&]() {
        pwdId = parsePwdId(link->text());
        if (pwdId.isEmpty()) { QMessageBox::warning(&dlg, u"转存"_s, u"链接格式不对"_s); return; }
        const auto tk = waitCall([&](QuarkApi::Callback cb) { api->shareToken(pwdId, pass->text().trimmed(), cb); });
        if (!tk.ok) { QMessageBox::warning(&dlg, u"转存"_s, u"解析失败："_s + tk.error); return; }
        stoken = tk.data.value(u"stoken"_s).toString();
        const auto dt = waitCall([&](QuarkApi::Callback cb) { api->shareDetail(pwdId, stoken, 1, 100, cb); });
        if (!dt.ok) { QMessageBox::warning(&dlg, u"转存"_s, u"读取分享失败："_s + dt.error); return; }
        list->clear();
        items.clear();
        for (const auto &v : dt.data.value(u"list"_s).toArray()) {
            const auto o = v.toObject();
            auto *it = new QListWidgetItem(o.value(u"file_name"_s).toString(), list);
            it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
            it->setCheckState(Qt::Checked);
            items.append({o.value(u"fid"_s).toString(), o.value(u"share_fid_token"_s).toString()});
        }
        saveBtn->setEnabled(!items.isEmpty());
    });
    QObject::connect(saveBtn, &QPushButton::clicked, &dlg, [&]() {
        QStringList fids, tokens;
        for (int i = 0; i < list->count(); ++i)
            if (list->item(i)->checkState() == Qt::Checked) {
                fids << items[i].first;
                tokens << items[i].second;
            }
        if (fids.isEmpty()) { QMessageBox::warning(&dlg, u"转存"_s, u"未勾选文件"_s); return; }
        DirPickDialog pick(api, u"0"_s, u"全部文件"_s, &dlg);
        if (pick.exec() != QDialog::Accepted) return;
        const auto sv = waitCall([&](QuarkApi::Callback cb) {
            api->shareSave(pwdId, stoken, fids, tokens, pick.selectedFid(), cb);
        }, 60000);
        if (!sv.ok) { QMessageBox::warning(&dlg, u"转存"_s, u"转存失败："_s + sv.error); return; }
        pollTask(api, sv.data.value(u"task_id"_s).toString());
        QMessageBox::information(&dlg, u"转存"_s, u"已转存到所选目录"_s);
        dlg.accept();
    });
    dlg.exec();
}
