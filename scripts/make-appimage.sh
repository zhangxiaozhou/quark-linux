#!/usr/bin/env bash
# 生成 quark-linux 的 AppImage(自包含 Qt/libcurl/libmpv)
# 用法: scripts/make-appimage.sh [build目录]   默认 build-cli
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="${1:-$ROOT/build-cli}"
QTDIR="${QTDIR:-$HOME/Qt/6.12.0/gcc_64}"
VERSION="$(sed -n 's/project(quark-linux VERSION \([0-9.]*\).*/\1/p' "$ROOT/CMakeLists.txt")"
[ -n "$VERSION" ] || VERSION=0.0.0
APPDIR="$ROOT/AppDir"
OUT="$ROOT/quark-linux-$VERSION-x86_64.AppImage"
TOOL="$ROOT/third_party/bin/appimagetool-x86_64.AppImage"
RUNTIME="$ROOT/third_party/bin/runtime-x86_64"   # 预下载的 type2 runtime（离线打包）

BIN="$BUILD/quark-linux"
[ -x "$BIN" ] || { echo "❌ 未找到 $BIN,先构建: cmake -B $BUILD -DCMAKE_PREFIX_PATH=$QTDIR && cmake --build $BUILD"; exit 1; }
[ -x "$TOOL" ] || { echo "❌ 未找到 appimagetool: $TOOL"; exit 1; }

echo "==> 清理并创建 AppDir"
rm -rf "$APPDIR"
mkdir -p "$APPDIR"/usr/{bin,lib,plugins}

echo "==> 复制主程序 / 图标 / desktop"
cp "$BIN" "$APPDIR/usr/bin/"
cp "$ROOT/icons/quark-linux.png" "$APPDIR/quark-linux.png"
cp "$ROOT/icons/quark-linux.desktop" "$APPDIR/quark-linux.desktop"

cat > "$APPDIR/AppRun" <<'EOF'
#!/bin/sh
HERE="$(dirname "$(readlink -f "$0")")"
export LD_LIBRARY_PATH="$HERE/usr/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export QT_PLUGIN_PATH="$HERE/usr/plugins"
# Chromium 沙箱在 AppImage/FUSE 环境常不可用，禁用之
export QTWEBENGINE_DISABLE_SANDBOX=1

# 桌面集成（幂等）：Qt 生态已普遍不写 _NET_WM_ICON（Chrome/QtCreator 同样不写），
# GNOME/KDE 的 dock 图标全靠「WM_CLASS ↔ .desktop 匹配 + 图标主题」。
# 装 .desktop + hicolor 图标，dock 才能按 StartupWMClass=quark-linux 显示正确图标。
# QUARK_NO_DESKTOP_INTEGRATION=1 跳过
if [ -z "$QUARK_NO_DESKTOP_INTEGRATION" ] && [ -n "$APPIMAGE" ]; then
    DEST="${XDG_DATA_HOME:-$HOME/.local/share}"
    if [ ! -e "$DEST/applications/quark-linux.desktop" ] || [ "$DEST/applications/quark-linux.desktop" -ot "$HERE/quark-linux.desktop" ]; then
        mkdir -p "$DEST/applications" "$DEST/icons/hicolor/256x256/apps" 2>/dev/null
        cp -f "$HERE/quark-linux.png" "$DEST/icons/hicolor/256x256/apps/" 2>/dev/null
        sed "s|^Exec=.*|Exec=$APPIMAGE|; s|^TryExec=.*||" "$HERE/quark-linux.desktop" \
            > "$DEST/applications/quark-linux.desktop" 2>/dev/null
        update-desktop-database "$DEST/applications" 2>/dev/null || true
        gtk-update-icon-cache -f -t "$DEST/icons/hicolor" 2>/dev/null || true
    fi
fi

exec "$HERE/usr/bin/quark-linux" "$@"
EOF
chmod +x "$APPDIR/AppRun"

echo "==> 复制 Qt 插件(平台/输入法/图片/图标/xcb-gl/wayland)"
PLUG="$APPDIR/usr/plugins"
mkdir -p "$PLUG"/{platforms,platforminputcontexts,imageformats,iconengines,xcbglintegrations}
cp "$QTDIR/plugins/platforms"/libq{xcb,wayland,offscreen,minimal}.so "$PLUG/platforms/"
cp "$QTDIR/plugins/platforminputcontexts"/lib{compose,fcitx5,ibus}*.so "$PLUG/platforminputcontexts/" 2>/dev/null || true
cp "$QTDIR/plugins/imageformats"/lib*.so "$PLUG/imageformats/"
cp "$QTDIR/plugins/iconengines"/lib*.so "$PLUG/iconengines/"
cp "$QTDIR/plugins/xcbglintegrations"/lib*.so "$PLUG/xcbglintegrations/"
for d in wayland-decoration-client wayland-graphics-integration-client wayland-shell-integration; do
    mkdir -p "$PLUG/$d"
    cp "$QTDIR/plugins/$d"/lib*.so "$PLUG/$d/"
done

echo "==> WebEngine 资源 / 进程 / qt.conf"
mkdir -p "$APPDIR/usr/libexec" "$APPDIR/usr/resources" "$APPDIR/usr/translations"
cp "$QTDIR/libexec/QtWebEngineProcess" "$APPDIR/usr/libexec/"
# resources 整目录递归拷贝：*.pak + icudtl.dat + v8_context_snapshot.bin（漏 .bin 会 FATAL: Error loading V8 startup snapshot）
cp -r "$QTDIR/resources/." "$APPDIR/usr/resources/"
cp -r "$QTDIR/translations/qtwebengine_locales" "$APPDIR/usr/translations/" 2>/dev/null || true
# qt.conf（可执行文件旁）：Prefix=.. → usr/，使 resources/translations/libexec 都在 AppDir 内解析
printf '[Paths]\nPrefix=..\n' > "$APPDIR/usr/bin/qt.conf"

echo "==> ldd 递归收集依赖(排除 glibc/libstdc++ 等基础运行时)"
# 只打包非基础库:其余(Qt/curl/openssl/mpv/ffmpeg/xcb 等)全进 usr/lib
# ⚠ ldd 必须带上与运行时一致的搜索路径(AppDir 库优先,Qt 安装目录次之):
#    插件副本的 RUNPATH 指向 usr/lib,若不预置 Qt 目录会回落到系统 Qt 6.4,
#    收进旧版 libQt6XcbQpa → 与 6.12 Core 私有符号不匹配 → xcb 插件加载失败
EXCLUDE='^(ld-linux.*|libc\.so.*|libm\.so.*|libpthread.*|libdl\.so.*|librt\.so.*|libresolv.*|libnsl.*|libutil.*|libgcc_s.*|libstdc\+\+.*|libz\.so.*|linux-vdso.*)$'
declare -A seen=()
queue=("$APPDIR/usr/bin/quark-linux")
while mapfile -t -d '' plugins < <(find "$PLUG" -name '*.so' -print0); [ ${#queue[@]} -gt 0 ]; do
    targets=("${queue[@]}"); queue=()
    for f in "${targets[@]}"; do
        [ -f "$f" ] || continue
        while read -r path; do
            [ -f "$path" ] || continue
            bn="$(basename "$path")"
            [[ "$bn" =~ $EXCLUDE ]] && continue
            [ -z "${seen[$bn]:-}" ] || continue
            seen["$bn"]=1
            cp -L "$path" "$APPDIR/usr/lib/$bn"
            queue+=("$APPDIR/usr/lib/$bn")
        done < <(LD_LIBRARY_PATH="$APPDIR/usr/lib:$QTDIR/lib" ldd "$f" 2>/dev/null | awk '/=> \// {print $3} /^\/.*\.so/ {print $1}')
    done
    # 插件依赖并入下一轮
    for p in "${plugins[@]}"; do
        [ -z "${seen["plugin:$p"]:-}" ] || continue
        seen["plugin:$p"]=1
        queue+=("$p")
    done
done
echo "    共收集 $(ls "$APPDIR/usr/lib" | wc -l) 个库"

echo "==> 校验 Qt 库全部来自 $QTDIR(防 6.4/6.12 混装)"
for q in "$APPDIR"/usr/lib/libQt6*.so.6*; do
    bn="$(basename "$q")"
    if [ ! -e "$QTDIR/lib/$bn" ] || ! cmp -s "$q" "$QTDIR/lib/$bn"; then
        echo "❌ $bn 与 Qt 安装目录不一致(可能收进了系统 Qt 的库)"; exit 1
    fi
done

echo "==> 校验:AppDir 内二进制的未解析符号"
unset QT_PLUGIN_PATH
LD_LIBRARY_PATH="$APPDIR/usr/lib" ldd -r "$APPDIR/usr/bin/quark-linux" | grep -q "undefined symbol" \
    && { echo "❌ 存在 undefined symbol"; exit 1; } || true

echo "==> 规范权限(公开包须对其他用户可读/可执行,Qt 源 locales 目录是 0700)"
chmod -R a+rX "$APPDIR"

echo "==> 打包 AppImage"
RUNTIME_ARG=""
[ -f "$RUNTIME" ] && RUNTIME_ARG="--runtime-file $RUNTIME"
ARCH=x86_64 "$TOOL" --comp zstd $RUNTIME_ARG "$APPDIR" "$OUT" >/dev/null
echo "✅ $OUT ($(du -h "$OUT" | cut -f1))"
