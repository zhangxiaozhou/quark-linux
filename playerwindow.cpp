#include <QStringView>
#include "playerwindow.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QSlider>
#include <QTimer>
#include <QVBoxLayout>

#include "quarkapi.h"

#ifdef HAVE_MPV
#include <mpv/client.h>
#include <clocale>
#endif

using namespace Qt::StringLiterals;

static QString fmtTime(double s)
{
    if (s < 0) s = 0;
    const int total = int(s);
    return u"%1:%2"_s.arg(total / 60, 2, 10, QChar(u'0')).arg(total % 60, 2, 10, QChar(u'0'));
}

PlayerWindow::PlayerWindow(const QString &title, const QList<PlayStream> &streams,
                           int initialIndex, const QString &userAgent,
                           const QList<CloudSubtitle> &cloudSubs, QuarkApi *api,
                           double resumeAt, QWidget *parent)
    : QWidget(parent), m_title(title), m_streams(streams), m_cloudSubs(cloudSubs), m_api(api),
      m_resumeAt(resumeAt)
{
    m_userAgent = userAgent;
    setWindowTitle(title + u" - 夸克网盘"_s);
    setAttribute(Qt::WA_DeleteOnClose);
    setAttribute(Qt::WA_DontCreateNativeAncestors);
    setAttribute(Qt::WA_NativeWindow);
    resize(960, 600);

    m_currentStream = streams.isEmpty() ? 0 : qBound(0, initialIndex, int(streams.size()) - 1);
    setupUi();

    // 无头排查出口：把要喂给 mpv 的东西全部打出来
    for (int i = 0; i < streams.size(); ++i)
        qWarning() << "[play] stream" << i << streams[i].resolution
                   << "url_len=" << streams[i].url.size()
                   << streams[i].url.left(80);
    qWarning() << "[play] initial stream =" << m_currentStream
               << "cookie_len =" << (api ? api->cookieHeader().size() : -1)
               << "ua_len =" << userAgent.size();

#ifdef HAVE_MPV
    startWithLibmpv(m_streams.value(m_currentStream).url, userAgent);
#else
    m_subBtn->hide();
    m_resBtn->hide();
    startExternal(m_streams.value(m_currentStream).url, userAgent);
#endif
}

PlayerWindow::~PlayerWindow()
{
#ifdef HAVE_MPV
    if (m_mpv) {
        mpv_terminate_destroy(m_mpv);
        m_mpv = nullptr;
    }
#endif
    for (const QString &p : m_tempSubs)
        QFile::remove(p);
}

void PlayerWindow::setupUi()
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // 视频区域占位（libmpv 直接画在这个子部件的 wid 上）
    m_videoHost = new QWidget(this);
    m_videoHost->setStyleSheet(u"background: black;"_s);
    m_videoHost->setAttribute(Qt::WA_NativeWindow);
    m_videoHost->setAttribute(Qt::WA_DontCreateNativeAncestors);
    root->addWidget(m_videoHost, 1);

    auto *bar = new QWidget(this);
    auto *bl = new QHBoxLayout(bar);
    bl->setContentsMargins(8, 4, 8, 4);

    m_pauseBtn = new QPushButton(u"⏸"_s);
    m_pauseBtn->setFixedWidth(36);
    connect(m_pauseBtn, &QPushButton::clicked, this, &PlayerWindow::togglePause);

    m_subBtn = new QPushButton(u"字幕 ▾"_s);
    connect(m_subBtn, &QPushButton::clicked, this, &PlayerWindow::showSubtitleMenu);

    m_audioBtn = new QPushButton(u"音轨 ▾"_s);
    m_audioBtn->hide();   // 文件加载后按实际轨道数显隐
    connect(m_audioBtn, &QPushButton::clicked, this, &PlayerWindow::showAudioMenu);

    m_chapterBtn = new QPushButton(u"章节 ▾"_s);
    m_chapterBtn->hide();
    connect(m_chapterBtn, &QPushButton::clicked, this, &PlayerWindow::showChapterMenu);

    m_speedBtn = new QPushButton(u"倍速 ▾"_s);
    connect(m_speedBtn, &QPushButton::clicked, this, &PlayerWindow::showSpeedMenu);

    const QString res = m_streams.value(m_currentStream).resolution;
    m_resBtn = new QPushButton((res.isEmpty() ? u"画质 ▾"_s : res + u" ▾"_s));
    if (m_streams.size() <= 1)
        m_resBtn->hide();
    connect(m_resBtn, &QPushButton::clicked, this, &PlayerWindow::showResolutionMenu);

    m_seek = new QSlider(Qt::Horizontal);
    m_seek->setRange(0, 0);
    connect(m_seek, &QSlider::sliderPressed, this, [this]() { m_seekDragging = true; });
    connect(m_seek, &QSlider::sliderReleased, this, [this]() {
        m_seekDragging = false;
#ifdef HAVE_MPV
        if (m_mpv) {
            const double pos = double(m_seek->value());
            const QByteArray posArg = QByteArray::number(pos, 'f', 3);
            const char *cmd[] = {"seek", posArg.constData(), "absolute", nullptr};
            mpv_command(m_mpv, cmd);
        }
#endif
    });

    m_timeLabel = new QLabel(u"00:00 / 00:00"_s);

    bl->addWidget(m_pauseBtn);
    bl->addWidget(m_seek, 1);
    bl->addWidget(m_timeLabel);
    bl->addWidget(m_audioBtn);
    bl->addWidget(m_subBtn);
    bl->addWidget(m_chapterBtn);
    bl->addWidget(m_speedBtn);
    bl->addWidget(m_resBtn);
    root->addWidget(bar);
}

#ifdef HAVE_MPV
void PlayerWindow::startWithLibmpv(const QString &url, const QString &userAgent)
{
    // libmpv 硬性要求 LC_NUMERIC=C（否则数字解析用本地化小数点，
    // 非 C locale 下 mpv 会 abort 整个进程——AppImage 在中文桌面闪退的原因）。
    // 放这里重设一次：Qt/WebEngine 初始化随时可能把 locale 改回去
    setlocale(LC_NUMERIC, "C");
    m_mpv = mpv_create();
    if (!m_mpv) { startExternal(url, userAgent); return; }
    mpv_set_option_string(m_mpv, "keep-open", "yes");
    mpv_set_option_string(m_mpv, "osc", "no");
    mpv_set_option_string(m_mpv, "input-default-bindings", "yes");
    // 中文字幕常见 GBK，交给 mpv/uchardet 自动检测
    mpv_set_option_string(m_mpv, "sub-codepage", "auto");
    // 错误可见性：拉流 4xx/解码失败等全靠日志，否则只会黑屏无声
    mpv_request_log_messages(m_mpv, "warn");
    // 排查开关：QUARK_MPV_VERBOSE=1 → trace 级日志（看 mpv 内部在打开什么）
    if (qEnvironmentVariableIsSet("QUARK_MPV_VERBOSE"))
        mpv_request_log_messages(m_mpv, "trace");

    // 嵌入窗口
    m_eventTimer = new QTimer(this);
    connect(m_eventTimer, &QTimer::timeout, this, [this]() {
        while (m_mpv) {
            mpv_event *ev = mpv_wait_event(m_mpv, 0);
            if (ev->event_id == MPV_EVENT_NONE) break;
            if (ev->event_id == MPV_EVENT_LOG_MESSAGE) {
                auto *msg = static_cast<mpv_event_log_message *>(ev->data);
                qWarning() << "[mpv]" << msg->prefix << msg->text;
            } else if (ev->event_id == MPV_EVENT_END_FILE) {
                auto *ef = static_cast<mpv_event_end_file *>(ev->data);
                if (ef->reason == MPV_END_FILE_REASON_ERROR)
                    m_timeLabel->setText(u"播放失败："_s + QString::fromUtf8(mpv_error_string(ef->error))
                                          + u"（详情见终端日志）"_s);
            } else if (ev->event_id == MPV_EVENT_FILE_LOADED) {
                refreshTrackButtons();   // 音轨/章节按钮按实际文件显隐
            } else if (ev->event_id == MPV_EVENT_PLAYBACK_RESTART) {
                // 切分辨率后：回到原进度、恢复暂停态
                if (m_pendingSeek >= 0) {
                    const QByteArray pos = QByteArray::number(m_pendingSeek, 'f', 3);
                    const char *seekCmd[] = {"seek", pos.constData(), "absolute", "exact", nullptr};
                    mpv_command(m_mpv, seekCmd);
                    if (m_pendingPause)
                        mpv_set_property_string(m_mpv, "pause", "yes");
                    m_pendingSeek = -1;
                }
                // 云端上次进度：只在首播恢复一次（切流走 m_pendingSeek）
                if (!m_resumeApplied && m_resumeAt > 1) {
                    m_resumeApplied = true;
                    const QByteArray pos = QByteArray::number(m_resumeAt, 'f', 3);
                    const char *seekCmd[] = {"seek", pos.constData(), "absolute", "exact", nullptr};
                    mpv_command(m_mpv, seekCmd);
                    m_timeLabel->setText(u"已恢复到上次进度 "_s + fmtTime(m_resumeAt));
                }
                // 字幕：优先用户选过的，其次同名自动匹配
                if (!m_autoSubTried) {
                    m_autoSubTried = true;
                    reapplySubtitleAfterSwitch();
                }
            } else if (ev->event_id == MPV_EVENT_PROPERTY_CHANGE) {
                auto *prop = static_cast<mpv_event_property *>(ev->data);
                if (strcmp(prop->name, "time-pos") == 0 && prop->format == MPV_FORMAT_DOUBLE) {
                    const double pos = *static_cast<double *>(prop->data);
                    if (!m_seekDragging) m_seek->setValue(int(pos));
                    double dur = m_duration;
                    char tmp[32];
                    if (mpv_get_property(m_mpv, "duration", MPV_FORMAT_DOUBLE, tmp) >= 0)
                        dur = *reinterpret_cast<double *>(tmp);
                    m_timeLabel->setText(fmtTime(pos) + u" / "_s + fmtTime(dur));
                } else if (strcmp(prop->name, "duration") == 0 && prop->format == MPV_FORMAT_DOUBLE) {
                    m_duration = *static_cast<double *>(prop->data);
                    m_seek->setRange(0, int(m_duration));
                } else if (strcmp(prop->name, "pause") == 0 && prop->format == MPV_FORMAT_FLAG) {
                    m_paused = *static_cast<int *>(prop->data);
                    m_pauseBtn->setText(m_paused ? u"▶"_s : u"⏸"_s);
                }
            }
        }
    });
    m_eventTimer->start(200);

    if (mpv_initialize(m_mpv) < 0) {
        mpv_terminate_destroy(m_mpv);
        m_mpv = nullptr;
        startExternal(url, userAgent);
        return;
    }
    // 视频渲染到黑色占位区，控制条在下方不被遮挡
    if (!qEnvironmentVariableIsSet("QUARK_MPV_NOWID")) {
        int64_t wid = static_cast<int64_t>(m_videoHost->winId());
        mpv_set_option(m_mpv, "wid", MPV_FORMAT_INT64, &wid);
    }
    mpv_observe_property(m_mpv, 0, "time-pos", MPV_FORMAT_DOUBLE);
    mpv_observe_property(m_mpv, 1, "duration", MPV_FORMAT_DOUBLE);
    mpv_observe_property(m_mpv, 2, "pause", MPV_FORMAT_FLAG);

    // 请求头：UA + Cookie —— CDN（video-play-*.drive.quark.cn）除 auth_key 外
    // 还校验登录 Cookie（2026-12-02 实测：仅 UA 时 412 Precondition Failed，带 Cookie 即 200）
    applyHttpHeaders();

    qWarning() << "[play] loadfile url_len =" << url.size() << url;
    // 注意：toUtf8() 的临时 QByteArray 必须存进具名变量——
    // 若写成 cmd[] = {"loadfile", url.toUtf8().constData()}，
    // 临时对象在本语句末尾析构，mpv_command 读到悬垂指针（实测拿到空 URL）
    const QByteArray urlArg = url.toUtf8();
    const char *cmd[] = {"loadfile", urlArg.constData(), nullptr};
    mpv_command(m_mpv, cmd);
}

void PlayerWindow::applyHttpHeaders()
{
    if (!m_mpv) return;
    // UA 必须走 user-agent 选项：放 http-header-fields 会与 ffmpeg 自带的
    // 默认 User-Agent 形成**重复头**，夸克 CDN（Tengine）对重复 UA 直接 400
    if (!m_userAgent.isEmpty())
        mpv_set_option_string(m_mpv, "user-agent", m_userAgent.toUtf8().constData());
    // CDN（video-play-*.drive.quark.cn）除 auth_key 外还校验登录 Cookie
    // （2026-12-02 实测：仅 UA 时 412，UA+Cookie 即 200）
    if (m_api) {
        const QString ck = m_api->cookieHeader();
        if (!ck.isEmpty()) {
            const QByteArray cookieHdr = (u"Cookie: "_s + ck).toUtf8();
            mpv_node entries[1];
            entries[0].format = MPV_FORMAT_STRING;
            entries[0].u.string = const_cast<char *>(cookieHdr.constData());
            mpv_node_list list{};
            list.num = 1;
            list.values = entries;
            mpv_node node{};
            node.format = MPV_FORMAT_NODE_ARRAY;
            node.u.list = &list;
            // mpv 会拷贝字符串内容，局部变量安全
            mpv_set_option(m_mpv, "http-header-fields", MPV_FORMAT_NODE, &node);
        }
    }
}
#else
void PlayerWindow::startWithLibmpv(const QString &, const QString &) {}
void PlayerWindow::applyHttpHeaders() {}
#endif

void PlayerWindow::startExternal(const QString &url, const QString &userAgent)
{
    QStringList args{url};
    // UA 走 --user-agent（同内嵌路径：fields 里放 UA 会与 ffmpeg 默认 UA 重复 → 400）
    if (!userAgent.isEmpty()) args << u"--user-agent=%1"_s.arg(userAgent);
    if (m_api && !m_api->cookieHeader().isEmpty())
        args << u"--http-header-fields=Cookie: "_s + m_api->cookieHeader();
    args << u"--force-window=yes"_s << u"--keep-open=yes"_s << u"--title=%1"_s.arg(windowTitle());
    QProcess *p = new QProcess(this);
    connect(p, &QProcess::finished, this, [this]() { close(); });
    connect(this, &QObject::destroyed, p, [p]() { p->kill(); });
    p->start(u"mpv"_s, args);
    m_timeLabel->setText(u"外部播放器"_s);
}

void PlayerWindow::togglePause()
{
#ifdef HAVE_MPV
    if (m_mpv) {
        const char *cmd[] = {"cycle", "pause", nullptr};
        mpv_command(m_mpv, cmd);
        return;
    }
#endif
    m_paused = !m_paused;
    m_pauseBtn->setText(m_paused ? u"▶"_s : u"⏸"_s);
}

void PlayerWindow::seekBy(int delta)
{
#ifdef HAVE_MPV
    if (m_mpv) {
        const QByteArray deltaArg = QByteArray::number(delta);
        const char *cmd[] = {"seek", deltaArg.constData(), "relative", nullptr};
        mpv_command(m_mpv, cmd);
    }
#endif
}

// ---------------------------------------------------------------- 分辨率

void PlayerWindow::showResolutionMenu()
{
#ifdef HAVE_MPV
    if (!m_mpv) return;
    QMenu menu(this);
    for (int i = 0; i < m_streams.size(); ++i) {
        QAction *a = menu.addAction(m_streams[i].resolution.isEmpty()
                                        ? u"默认"_s : m_streams[i].resolution);
        a->setCheckable(true);
        a->setChecked(i == m_currentStream);
        connect(a, &QAction::triggered, this, [this, i]() { switchStream(i); });
    }
    menu.exec(m_resBtn->mapToGlobal(QPoint(0, m_resBtn->height())));
#endif
}

void PlayerWindow::switchStream(int index)
{
#ifdef HAVE_MPV
    if (!m_mpv || index < 0 || index >= m_streams.size() || index == m_currentStream) return;

    // 记录当前进度与暂停态，新流 playback-restart 后恢复
    char buf[32];
    double pos = 0;
    if (mpv_get_property(m_mpv, "time-pos", MPV_FORMAT_DOUBLE, buf) >= 0)
        pos = *reinterpret_cast<double *>(buf);
    int paused = 0;
    mpv_get_property(m_mpv, "pause", MPV_FORMAT_FLAG, &paused);
    m_pendingSeek = pos;
    m_pendingPause = paused != 0;

    // 换流后字幕轨道全部失效：重新走自动/用户选择逻辑
    m_subTrackByTitle.clear();
    m_autoSubTried = false;

    m_currentStream = index;
    const QString res = m_streams[index].resolution;
    m_resBtn->setText(res.isEmpty() ? u"画质 ▾"_s : res + u" ▾"_s);

    applyHttpHeaders();   // Cookie 可能已轮转，换流前重设请求头
    const QByteArray urlArg = m_streams[index].url.toUtf8();   // 具名变量防临时对象析构（悬垂指针）
    const char *cmd[] = {"loadfile", urlArg.constData(), "replace", nullptr};
    mpv_command(m_mpv, cmd);
#endif
}

// ---------------------------------------------------------------- 字幕

#ifdef HAVE_MPV
QList<PlayerWindow::SubTrack> PlayerWindow::tracksOfType(const char *type) const
{
    QList<SubTrack> out;
    if (!m_mpv || !type) return out;
    mpv_node node;
    if (mpv_get_property(m_mpv, "track-list", MPV_FORMAT_NODE, &node) < 0) return out;
    if (node.format == MPV_FORMAT_NODE_ARRAY) {
        const mpv_node_list *list = node.u.list;
        for (int i = 0; i < list->num; ++i) {
            const mpv_node &t = list->values[i];
            if (t.format != MPV_FORMAT_NODE_MAP) continue;
            const mpv_node_list *m = t.u.list;
            SubTrack info;
            bool match = false;
            for (int k = 0; k < m->num; ++k) {
                const QByteArray key = m->keys[k];
                const mpv_node &v = m->values[k];
                if (key == "type" && v.format == MPV_FORMAT_STRING)
                    match = strcmp(v.u.string, type) == 0;
                else if (key == "id" && v.format == MPV_FORMAT_INT64)
                    info.id = int(v.u.int64);
                else if (key == "title" && v.format == MPV_FORMAT_STRING)
                    info.title = QString::fromUtf8(v.u.string);
                else if (key == "lang" && v.format == MPV_FORMAT_STRING)
                    info.lang = QString::fromUtf8(v.u.string);
                else if (key == "selected" && v.format == MPV_FORMAT_FLAG)
                    info.selected = v.u.flag != 0;
            }
            if (match) out.append(info);
        }
    }
    mpv_free_node_contents(&node);
    return out;
}

QList<PlayerWindow::SubTrack> PlayerWindow::subTracks() const { return tracksOfType("sub"); }
QList<PlayerWindow::SubTrack> PlayerWindow::audioTracks() const { return tracksOfType("audio"); }

QList<PlayerWindow::Chapter> PlayerWindow::chapters() const
{
    QList<Chapter> out;
    if (!m_mpv) return out;
    mpv_node node;
    if (mpv_get_property(m_mpv, "chapter-list", MPV_FORMAT_NODE, &node) < 0) return out;
    if (node.format == MPV_FORMAT_NODE_ARRAY) {
        const mpv_node_list *list = node.u.list;
        for (int i = 0; i < list->num; ++i) {
            const mpv_node &t = list->values[i];
            if (t.format != MPV_FORMAT_NODE_MAP) continue;
            const mpv_node_list *m = t.u.list;
            Chapter c;
            for (int k = 0; k < m->num; ++k) {
                const QByteArray key = m->keys[k];
                const mpv_node &v = m->values[k];
                if (key == "title" && v.format == MPV_FORMAT_STRING)
                    c.title = QString::fromUtf8(v.u.string);
                else if (key == "time" && v.format == MPV_FORMAT_DOUBLE)
                    c.time = v.u.double_;
            }
            out.append(c);
        }
    }
    mpv_free_node_contents(&node);
    return out;
}

int PlayerWindow::currentChapter() const
{
    if (!m_mpv) return -1;
    int64_t v = -1;
    if (mpv_get_property(m_mpv, "chapter", MPV_FORMAT_INT64, &v) < 0) return -1;
    return int(v);
}
#endif

// 音轨/章节按钮显隐：file-loaded 后按实际轨道数刷新
void PlayerWindow::refreshTrackButtons()
{
#ifdef HAVE_MPV
    if (!m_mpv) return;
    m_audioBtn->setVisible(audioTracks().size() > 1);
    m_chapterBtn->setVisible(!chapters().isEmpty());
#endif
}

// 倍速菜单：mpv 的 speed 属性跨 loadfile 保持，无需切流重设
void PlayerWindow::showSpeedMenu()
{
#ifdef HAVE_MPV
    if (!m_mpv) return;
    QMenu menu(this);
    const QList<double> speeds = {0.5, 0.75, 1.0, 1.25, 1.5, 2.0};
    for (double s : speeds) {
        QAction *a = menu.addAction(u"%1x"_s.arg(s));
        a->setCheckable(true);
        a->setChecked(qAbs(s - m_speed) < 0.01);
        connect(a, &QAction::triggered, this, [this, s]() {
            m_speed = s;
            double v = s;
            mpv_set_property(m_mpv, "speed", MPV_FORMAT_DOUBLE, &v);
            m_speedBtn->setText(s == 1.0 ? u"倍速 ▾"_s : u"%1x ▾"_s.arg(s));
        });
    }
    menu.exec(m_speedBtn->mapToGlobal(QPoint(0, m_speedBtn->height())));
#endif
}

// 音轨切换：mpv aid（内封音轨通常只在本地/多音轨文件里有）
void PlayerWindow::showAudioMenu()
{
#ifdef HAVE_MPV
    if (!m_mpv) return;
    const auto tracks = audioTracks();
    QMenu menu(this);
    if (tracks.isEmpty()) {
        auto *a = menu.addAction(u"无可用音轨"_s);
        a->setEnabled(false);
    }
    for (const auto &t : tracks) {
        QString label = t.title.isEmpty() ? u"音轨 %1"_s.arg(t.id) : t.title;
        if (!t.lang.isEmpty()) label += u" (%1)"_s.arg(t.lang);
        QAction *a = menu.addAction(label);
        a->setCheckable(true);
        a->setChecked(t.selected);
        connect(a, &QAction::triggered, this, [this, id = t.id]() {
            if (!m_mpv) return;
            int64_t v = id;
            mpv_set_property(m_mpv, "aid", MPV_FORMAT_INT64, &v);
        });
    }
    menu.exec(m_audioBtn->mapToGlobal(QPoint(0, m_audioBtn->height())));
#endif
}

// 章节跳转：mpv chapter 属性是索引，chapter-list 提供标题/起始时间
void PlayerWindow::showChapterMenu()
{
#ifdef HAVE_MPV
    if (!m_mpv) return;
    const auto chs = chapters();
    QMenu menu(this);
    const int cur = currentChapter();
    for (int i = 0; i < chs.size(); ++i) {
        const QString label = u"%1  %2"_s.arg(fmtTime(chs[i].time),
                                               chs[i].title.isEmpty()
                                                   ? u"章节 %1"_s.arg(i + 1)
                                                   : chs[i].title);
        QAction *a = menu.addAction(label);
        a->setCheckable(true);
        a->setChecked(i == cur);
        connect(a, &QAction::triggered, this, [this, i]() {
            if (!m_mpv) return;
            int64_t v = i;
            mpv_set_property(m_mpv, "chapter", MPV_FORMAT_INT64, &v);
        });
    }
    if (chs.isEmpty()) {
        auto *a = menu.addAction(u"无章节信息"_s);
        a->setEnabled(false);
    }
    menu.exec(m_chapterBtn->mapToGlobal(QPoint(0, m_chapterBtn->height())));
#endif
}

void PlayerWindow::showSubtitleMenu()
{
#ifdef HAVE_MPV
    if (!m_mpv) return;
    QMenu menu(this);

    // 内封字幕轨
    const auto tracks = subTracks();
    for (const auto &t : tracks) {
        QString label = t.title.isEmpty() ? u"内嵌轨道 %1"_s.arg(t.id) : t.title;
        if (!t.lang.isEmpty()) label += u" (%1)"_s.arg(t.lang);
        QAction *a = menu.addAction(label);
        a->setCheckable(true);
        a->setChecked(t.selected);
        connect(a, &QAction::triggered, this, [this, id = t.id]() {
            if (!m_mpv) return;
            int64_t v = id;
            mpv_set_property(m_mpv, "sid", MPV_FORMAT_INT64, &v);
        });
    }
    if (!tracks.isEmpty()) menu.addSeparator();

    // 云盘同目录字幕
    for (int i = 0; i < m_cloudSubs.size(); ++i) {
        QAction *a = menu.addAction(u"☁ "_s + m_cloudSubs[i].fileName);
        connect(a, &QAction::triggered, this, [this, i]() { loadCloudSubtitle(i); });
    }
    if (!m_cloudSubs.isEmpty()) menu.addSeparator();

    connect(menu.addAction(u"打开本地字幕…"_s), &QAction::triggered,
            this, &PlayerWindow::loadLocalSubtitle);
    menu.addSeparator();
    connect(menu.addAction(u"关闭字幕"_s), &QAction::triggered, this, [this]() {
        if (m_mpv) mpv_set_property_string(m_mpv, "sid", "no");
    });
    menu.exec(m_subBtn->mapToGlobal(QPoint(0, m_subBtn->height())));
#endif
}

int PlayerWindow::cloudSubtitleIndexForAuto() const
{
    const int dot = m_title.lastIndexOf(u'.');
    const QString stem = dot > 0 ? m_title.left(dot) : m_title;
    if (stem.isEmpty()) return -1;
    for (int i = 0; i < m_cloudSubs.size(); ++i) {
        const QString &fn = m_cloudSubs[i].fileName;
        const int sdot = fn.lastIndexOf(u'.');
        const QString sStem = sdot > 0 ? fn.left(sdot) : fn;
        if (sStem.compare(stem, Qt::CaseInsensitive) == 0) return i;
    }
    return -1;
}

void PlayerWindow::reapplySubtitleAfterSwitch()
{
    // 本地字幕文件还在，直接重挂
    if (!m_lastLocalSub.isEmpty() && QFileInfo::exists(m_lastLocalSub)) {
        addSubtitleFile(m_lastLocalSub, QFileInfo(m_lastLocalSub).fileName());
        return;
    }
    int idx = -1;
    if (!m_lastSubtitleName.isEmpty())
        for (int i = 0; i < m_cloudSubs.size(); ++i)
            if (m_cloudSubs[i].fileName == m_lastSubtitleName) { idx = i; break; }
    if (idx < 0)
        idx = cloudSubtitleIndexForAuto();   // 首次播放：同名自动匹配
    if (idx >= 0) loadCloudSubtitle(idx);
}

void PlayerWindow::loadCloudSubtitle(int index)
{
    const CloudSubtitle s = m_cloudSubs.value(index);
    if (s.fid.isEmpty()) return;
    m_lastSubtitleName = s.fileName;
    m_lastLocalSub.clear();

#ifdef HAVE_MPV
    // 已在当前流的轨道里：直接切换
    if (m_subTrackByTitle.contains(s.fileName)) {
        if (m_mpv) {
            int64_t v = m_subTrackByTitle.value(s.fileName);
            mpv_set_property(m_mpv, "sid", MPV_FORMAT_INT64, &v);
        }
        return;
    }
    // 下载过（切流前）：直接重新 sub-add，避免重复下载
    if (m_subFileByTitle.contains(s.fileName)) {
        addSubtitleFile(m_subFileByTitle.value(s.fileName), s.fileName);
        return;
    }
    if (!m_api) return;

    QString safe = s.fileName;
    safe.replace(u'/', u'_');
    const QString tmp = QDir::temp().filePath(
        u"quark-sub-%1-%2"_s.arg(QDateTime::currentMSecsSinceEpoch()).arg(safe));
    m_tempSubs.append(tmp);

    QPointer<PlayerWindow> self(this);
    m_api->downloadToFile(s.fid, tmp, [self, tmp, name = s.fileName](bool ok, const QString &err) {
        if (!self) return;
        if (!ok) {
            QMessageBox::warning(self, u"字幕"_s, u"字幕下载失败："_s + err);
            return;
        }
        self->m_subFileByTitle.insert(name, tmp);   // lambda 在成员函数内，可访问私有
        self->addSubtitleFile(tmp, name);
    });
#endif
}

void PlayerWindow::loadLocalSubtitle()
{
    const QString f = QFileDialog::getOpenFileName(
        this, u"选择字幕文件"_s, QDir::homePath(),
        u"字幕 (*.srt *.ass *.ssa *.vtt *.lrc);;所有文件 (*)"_s);
    if (f.isEmpty()) return;
    m_lastSubtitleName.clear();       // 云盘自动匹配让位
    m_lastLocalSub = f;
    addSubtitleFile(f, QFileInfo(f).fileName());
}

void PlayerWindow::addSubtitleFile(const QString &path, const QString &title)
{
#ifdef HAVE_MPV
    if (!m_mpv) return;
    const QByteArray pathArg = path.toUtf8();
    const QByteArray titleArg = title.toUtf8();
    const char *cmd[] = {"sub-add", pathArg.constData(), "select",
                         titleArg.constData(), nullptr};
    if (mpv_command(m_mpv, cmd) < 0) return;
    // 记录 track id，便于再次切换
    for (const auto &t : subTracks())
        if (t.title == title) { m_subTrackByTitle[title] = t.id; break; }
#else
    Q_UNUSED(path); Q_UNUSED(title);
#endif
}

void PlayerWindow::keyPressEvent(QKeyEvent *e)
{
    switch (e->key()) {
    case Qt::Key_Space: togglePause(); break;
    case Qt::Key_Left: seekBy(-10); break;
    case Qt::Key_Right: seekBy(10); break;
    case Qt::Key_Escape: close(); break;
    default: QWidget::keyPressEvent(e);
    }
}
