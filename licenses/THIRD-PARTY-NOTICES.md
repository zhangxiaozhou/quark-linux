# 第三方组件与许可声明

> **显著声明（LGPLv3 §4a）**：本程序（quark-linux）动态链接并随发行物（AppImage）分发
> Qt 等第三方库。**Qt 及其使用受 LGPL-3.0 约束**，本程序自身代码以 GPL-3.0 授权（见仓库根目录 `LICENSE`）。
> 各组件完整许可证文本随 AppImage 附带于 `usr/share/licenses/quark-linux/`，亦见本目录。

## 用户替换库的权利（LGPLv3）

- AppImage 为 squashfs 只读镜像，但可 `./quark-linux-*.AppImage --appimage-extract` 解包，
  替换 `usr/lib/` 下任意 Qt（或其他）库后运行解包目录中的 `AppRun`（其 `LD_LIBRARY_PATH`
  优先加载包内库）。
- 亦可用本仓库完整源码 + `scripts/make-appimage.sh` 以任意 Qt 6.8+ 安装重新构建。

## 组件清单

| 组件 | 版本 | 许可证 | 许可证文本 | 对应源码 |
|---|---|---|---|---|
| Qt（Core/Gui/Widgets/Network/DBus/Svg/Pdf/OpenGL/Wayland/XcbQpa 及插件） | 6.12.0 | LGPL-3.0（或 GPL-3.0 双授权，本分发按 LGPL-3.0） | `LICENSE-LGPL-3.0.txt` | https://download.qt.io/archive/qt/6.12/6.12.0/single/ （`qt-everywhere-src-6.12.0.tar.xz`） |
| libmpv | 0.37.0（Ubuntu 24.04 包） | GPL-2.0-or-later | `LICENSE-GPL-2.0.txt` | https://github.com/mpv-player/mpv （v0.37.0）/ https://launchpad.net/ubuntu/+source/mpv |
| FFmpeg | 6.1.1（Ubuntu 24.04 包，`--enable-gpl` 构建） | GPL-2.0-or-later（部分编解码组件 LGPL-2.1+） | `LICENSE-GPL-2.0.txt` | https://ffmpeg.org/download.html / https://launchpad.net/ubuntu/+source/ffmpeg |
| libcurl | 8.5.0（Ubuntu 24.04 包） | curl license（MIT 类） | `LICENSE-curl.txt` | https://curl.se/source/ |
| OpenSSL（libssl/libcrypto） | 3.0.13（Ubuntu 24.04 包） | Apache-2.0 | `LICENSE-Apache-2.0.txt` | https://www.openssl.org/source/ （3.0.13） |
| qrcodegen（Project Nayuki，源码内嵌 `third_party/`） | — | MIT（声明保留于源码文件头） | 源码头注释 | https://www.nayuki.io/page/qr-code-generator-library |
| AppImage type2 runtime / appimagetool | — | MIT | — | https://github.com/AppImage/appimagekit / https://github.com/AppImage/type2-runtime |
| 其余随包系统库（xcb / wayland / glib / cairo / fontconfig / freetype / harfbuzz / brotli / pcre2 / expat / zlib 等，Ubuntu 24.04 LTS 包） | 随 Ubuntu noble | MIT / BSD / LGPL-2.1 等宽松协议 | 各自 `copyright` 文件 | https://packages.ubuntu.com/noble/ （或 `apt source <包名>`），许可证文本位于对应包 `/usr/share/doc/<包名>/copyright` |

GPL-3.0 文本（自身代码及 LGPL-3.0 所引用）见 `LICENSE-GPL-3.0.txt`。

若需本表未单列的某个系统库的确切源码/许可证，按 Ubuntu noble 对应源码包获取（上表末行链接）。
