# quark-linux

夸克网盘的非官方 Linux 桌面客户端（Qt 6 / C++17，个人自用项目）。

## 功能

- 扫码登录（纯 native HTTP + 自绘二维码，无浏览器/WebEngine 依赖）
- 文件浏览 / 新建文件夹 / 重命名 / 删除 / 移动 / 复制 / 全局搜索 / 排序 / 最近文件
- 列表 / 网格视图切换（缩略图：图片 + 视频）
- 上传（秒传 + 分片，拖拽文件/文件夹，重名冲突 覆盖/保留两者/跳过）/ 下载（多任务队列，文件夹递归下载）
- 视频在线播放（libmpv 内嵌，多分辨率切换，倍速，进度恢复，音轨/章节/字幕切换）/ 音频播放
- 图片查看器（同目录多图切换 / 缩放 / 旋转）
- 文档预览（PDF/Office/TXT：服务端整页转图，翻页 / 缩放 / 适应宽度）
- 分享体系（创建分享 / 我的分享 / 复制链接 / 取消 / 转存他人分享）
- 回收站（浏览 / 按选中恢复 / 彻底删除 / 清空）
- 传输列表实时进度

## 下载

- **GitHub Releases（推荐）**：<https://github.com/zhangxiaozhou/quark-linux/releases/latest>
- **夸克网盘（国内）**：<https://pan.quark.cn/s/b779687bf16c>

发布物为自包含 AppImage（`quark-linux-<版本>-x86_64.AppImage`），无需安装：`chmod +x` 后直接运行。

## 构建

```bash
# 依赖：Qt 6.8+（Core/Widgets/Network）、libcurl、libmpv+pkg-config
# 0.9.0 起登录为纯 native，不再需要 QtWebEngine（AppImage 约 124MB）
cmake -B build-cli -DCMAKE_PREFIX_PATH=~/Qt/6.12.0/gcc_64
cmake --build build-cli -j$(nproc)
```

## 运行 / 自检

```bash
./build-cli/quark-linux            # 图形界面（无登录态时进入扫码登录）
./build-cli/quark-linux --selftest # 无头全链路自检（12 项）
```

无头验证：
- `QUARK_SCREENSHOT=截图.png` — 启动 4s 后截主窗口退出
- `QUARK_PLAY=文件名前缀` — 自动播放匹配视频（配合 `QUARK_PLAY_QUIT` 毫秒限时、`QUARK_MPV_VERBOSE=1` 看 mpv 日志）

## 开源许可

- 本项目自身代码以 **GPL-3.0** 授权（见 [LICENSE](LICENSE)）
- 基于 **Qt 6**（**LGPL-3.0**）动态链接，未使用任何 GPL-only 的 Qt 模块：
  - 可 `--appimage-extract` 解包 AppImage 后替换 `usr/lib/` 下的 Qt 库再运行 `AppRun`；
  - 或用本仓库源码 + `scripts/make-appimage.sh` 以任意 Qt 6.8+ 重新构建
  （即 LGPLv3 赋予用户的库替换/修改权利）
- 随包分发的第三方组件（Qt / libmpv / FFmpeg / curl / OpenSSL 等）许可证文本
  附带于 AppImage 内 `usr/share/licenses/quark-linux/`，版本与源码指引见
  [licenses/THIRD-PARTY-NOTICES.md](licenses/THIRD-PARTY-NOTICES.md)

## 打包

```bash
scripts/make-appimage.sh   # 产出 quark-linux-<ver>-x86_64.AppImage（自包含 Qt/libcurl/libmpv/ffmpeg）
```

## 已知限制

- 非官方逆向实现，接口随官方网页版变动可能失效
- 昵称/头像来自 pan.quark.cn/account/info；多账号记忆未做
- 播放进度回写未实现（仅读取侧恢复）；保险箱不做

## 免责声明

- 本项目为非官方逆向实现，与夸克网盘官方无关
- 仅供个人学习交流，请勿用于商业用途
- 使用本项目产生的任何后果由使用者自行承担
- 若内容涉及侵权，请联系删除
