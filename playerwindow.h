#pragma once

#include <QHash>
#include <QList>
#include <QString>
#include <QWidget>

class QLabel;
class QPushButton;
class QSlider;
class QTimer;
class QuarkApi;

#ifdef HAVE_MPV
struct mpv_handle;
#endif

// 可切换的播放流（不同分辨率，均为 m3u8）
struct PlayStream {
    QString resolution;   // 如 "1080" / "720"
    QString url;
};

// 云盘字幕候选（当前目录里的字幕文件）
struct CloudSubtitle {
    QString fileName;
    QString fid;
};

/*
 * 视频播放窗口：内嵌 libmpv；不可用时退回外部 mpv 进程。
 *  - 分辨率菜单：切换流并保留播放进度（含暂停状态）
 *  - 字幕菜单：内封轨道 / 云盘同目录字幕（同名字幕自动加载）/ 本地文件
 */
class PlayerWindow : public QWidget {
    Q_OBJECT
public:
    PlayerWindow(const QString &title, const QList<PlayStream> &streams, int initialIndex,
                 const QString &userAgent, const QList<CloudSubtitle> &cloudSubs,
                 QuarkApi *api, double resumeAt = -1, QWidget *parent = nullptr);
    ~PlayerWindow() override;

protected:
    void keyPressEvent(QKeyEvent *e) override;

private:
    void setupUi();
    void startWithLibmpv(const QString &url, const QString &userAgent);
    void startExternal(const QString &url, const QString &userAgent);
    void applyHttpHeaders();                 // UA + Cookie 写进 mpv（CDN 防盗链要求登录 Cookie）
    void togglePause();
    void seekBy(int delta);

    // ---- 分辨率 / 字幕 ----
    void showResolutionMenu();
    void showSubtitleMenu();
    void showAudioMenu();                     // 内封音轨切换
    void showChapterMenu();                   // 章节跳转
    void showSpeedMenu();                     // 倍速 0.5x~2x
    void refreshTrackButtons();               // 按轨道/章节数显隐按钮（file-loaded 后）
    void switchStream(int index);
    void loadCloudSubtitle(int index);        // 下载（或复用缓存）+ sub-add
    void loadLocalSubtitle();
    void addSubtitleFile(const QString &path, const QString &title);
    int cloudSubtitleIndexForAuto() const;    // 与视频同名的云盘字幕
    void reapplySubtitleAfterSwitch();        // 切分辨率后重新挂字幕

    QString m_title;
    QList<PlayStream> m_streams;
    int m_currentStream = 0;
    QList<CloudSubtitle> m_cloudSubs;
    QuarkApi *m_api = nullptr;
    QHash<QString, QString> m_subFileByTitle;  // 字幕名 → 本地临时文件（避免重复下载）
    QHash<QString, int> m_subTrackByTitle;     // 已加载字幕 → mpv track id
    QString m_lastSubtitleName;                // 用户最后选择的云盘字幕（切流后重挂）
    QString m_lastLocalSub;                    // 用户最后选择的本地字幕
    QStringList m_tempSubs;                    // 临时字幕文件，析构时清理
    double m_pendingSeek = -1;                 // 切流后的恢复点（-1=无）
    double m_resumeAt = -1;                    // 云端上次播放进度（首播恢复一次）
    bool m_resumeApplied = false;
    bool m_pendingPause = false;
    bool m_autoSubTried = false;               // 每次文件加载后自动字幕只试一次

    QString m_url;
    QString m_userAgent;                     // 切流重设 http-header-fields 用
    QWidget *m_videoHost = nullptr;
    QLabel *m_timeLabel = nullptr;
    QPushButton *m_pauseBtn = nullptr;
    QPushButton *m_subBtn = nullptr;
    QPushButton *m_audioBtn = nullptr;
    QPushButton *m_chapterBtn = nullptr;
    QPushButton *m_speedBtn = nullptr;
    QPushButton *m_resBtn = nullptr;
    double m_speed = 1.0;
    QSlider *m_seek = nullptr;
    QTimer *m_eventTimer = nullptr;
    double m_duration = 0;
    bool m_paused = false;
    bool m_seekDragging = false;

#ifdef HAVE_MPV
    struct SubTrack { int id = 0; QString title; QString lang; bool selected = false; };
    QList<SubTrack> tracksOfType(const char *type) const;   // 读 mpv track-list 指定类型
    QList<SubTrack> subTracks() const;     // 字幕轨
    QList<SubTrack> audioTracks() const;   // 音轨
    struct Chapter { double time = 0; QString title; };
    QList<Chapter> chapters() const;       // mpv chapter-list
    int currentChapter() const;            // mpv chapter（-1=无）
    mpv_handle *m_mpv = nullptr;
#endif
    qint64 m_mpvPid = 0;        // 外部 mpv 进程 pid（无 libmpv 时）
};
