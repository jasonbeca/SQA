#!/usr/bin/env bash
#
# SQA Linux 一键编译安装脚本
#
# 支持平台：
#   - Ubuntu 24.04 LTS (生成 .deb 安装包)
#   - CentOS 7 / RHEL 7 (生成自解压 .bin 安装包)
#
# 用法：
#   chmod +x build-installer.sh
#   ./build-installer.sh                # 自动检测发行版
#   ./build-installer.sh --deb          # 强制生成 .deb
#   ./build-installer.sh --bin          # 强制生成 .bin 自解压包
#   ./build-installer.sh --skip-build   # 跳过编译（复用已有 build-release）
#
# 前置条件：
#   Ubuntu: sudo apt install cmake ninja-build g++ qt6-base-dev libgl1-mesa-dev
#   CentOS 7: 需要 devtoolset-11+, cmake3 3.24+, Qt 6.5+ (自行编译或第三方源)

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
BUILD_DIR="/tmp/sqa-build-linux-release"
OUTPUT_DIR="$SCRIPT_DIR"

SKIP_BUILD=false
FORCE_DEB=false
FORCE_BIN=false

for arg in "$@"; do
    case "$arg" in
        --skip-build) SKIP_BUILD=true ;;
        --deb)        FORCE_DEB=true ;;
        --bin)        FORCE_BIN=true ;;
    esac
done

# Extract version
VERSION=$(grep -oP 'project\(SQA\s+VERSION\s+\K[0-9]+\.[0-9]+\.[0-9]+' "$PROJECT_ROOT/CMakeLists.txt" 2>/dev/null || echo "0.1.0")
ARCH=$(uname -m)

echo "========================================"
echo "  SQA Linux Installer Builder v$VERSION"
echo "  Arch: $ARCH"
echo "========================================"

# --- Detect distro ---
detect_distro() {
    if [ -f /etc/os-release ]; then
        . /etc/os-release
        echo "$ID"
    elif [ -f /etc/centos-release ]; then
        echo "centos"
    else
        echo "unknown"
    fi
}

DISTRO=$(detect_distro)
echo "Detected distro: $DISTRO"

# --- Install dependencies ---
install_deps() {
    echo ""
    echo "[0] Checking / installing build dependencies..."
    case "$DISTRO" in
        ubuntu|debian)
            sudo apt-get update -qq
            sudo apt-get install -y -qq cmake ninja-build g++ \
                qt6-base-dev qt6-base-private-dev libgl1-mesa-dev \
                dpkg-dev file
            ;;
        centos|rhel|rocky|alma)
            echo "CentOS/RHEL: please ensure cmake 3.24+, ninja, g++ (C++20), Qt 6.5+ are installed."
            echo "For CentOS 7, use devtoolset-11 and a custom Qt 6 build."
            ;;
        *)
            echo "Unknown distro. Please install: cmake 3.24+, ninja, g++ (C++20), Qt 6.5+"
            ;;
    esac
}

# --- Build ---
build_sqa() {
    if [ "$SKIP_BUILD" = true ]; then
        echo ""
        echo "[1-2] Skipping build (--skip-build)"
        return
    fi

    echo ""
    echo "[1] Configuring CMake (Release)..."
    cmake -S "$PROJECT_ROOT" -B "$BUILD_DIR" -G Ninja \
        -DCMAKE_BUILD_TYPE=Release \
        -DBUILD_TESTING=OFF

    echo ""
    echo "[2] Building sqa..."
    cmake --build "$BUILD_DIR" --target sqa -j "$(nproc)"
}

SQA_BIN="$BUILD_DIR/sqa"

# --- Generate .deb ---
build_deb() {
    echo ""
    echo "[3] Building .deb package..."

    local DEB_ROOT="$OUTPUT_DIR/sqa_${VERSION}_${ARCH}"
    rm -rf "$DEB_ROOT"
    mkdir -p "$DEB_ROOT/DEBIAN"
    mkdir -p "$DEB_ROOT/usr/bin"
    mkdir -p "$DEB_ROOT/usr/share/applications"
    mkdir -p "$DEB_ROOT/usr/share/icons/hicolor/256x256/apps"
    mkdir -p "$DEB_ROOT/usr/share/doc/sqa"

    # control file
    local INSTALLED_SIZE
    INSTALLED_SIZE=$(du -sk "$SQA_BIN" | cut -f1)

    cat > "$DEB_ROOT/DEBIAN/control" <<CTRL
Package: sqa
Version: $VERSION
Section: devel
Priority: optional
Architecture: $(dpkg --print-architecture 2>/dev/null || echo amd64)
Installed-Size: $INSTALLED_SIZE
Depends: libqt6widgets6 (>= 6.2) | libqt6widgets6t64 (>= 6.2), libqt6concurrent6 (>= 6.2) | libqt6concurrent6t64 (>= 6.2), libgl1
Maintainer: SQA Project <sqa@example.com>
Description: SQA - SVAC3 Bitstream Analyzer
 Native C++20/Qt6 SVAC3 bitstream analyzer with independent
 decoder and interactive frame/block analysis. Provides
 Prediction, Transform, Reconstruction, CodingFlow,
 YUV display modes with detailed block inspection.
CTRL

    # post-install: update icon cache & desktop database
    cat > "$DEB_ROOT/DEBIAN/postinst" <<'POSTINST'
#!/bin/sh
set -e
if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database -q /usr/share/applications || true
fi
if command -v gtk-update-icon-cache >/dev/null 2>&1; then
    gtk-update-icon-cache -q /usr/share/icons/hicolor || true
fi
POSTINST
    chmod 755 "$DEB_ROOT/DEBIAN/postinst"

    # binary
    cp "$SQA_BIN" "$DEB_ROOT/usr/bin/sqa"
    chmod 755 "$DEB_ROOT/usr/bin/sqa"
    strip "$DEB_ROOT/usr/bin/sqa" 2>/dev/null || true

    # desktop entry
    cat > "$DEB_ROOT/usr/share/applications/sqa.desktop" <<DESKTOP
[Desktop Entry]
Type=Application
Name=SQA
GenericName=SVAC3 Bitstream Analyzer
Comment=Analyze SVAC3 video bitstreams
Exec=sqa %f
Icon=sqa
Categories=Development;Video;AudioVideo;
MimeType=application/x-svac3;
Terminal=false
StartupWMClass=sqa
DESKTOP

    # icon
    local ICON_SRC="$PROJECT_ROOT/icon/icon_256.png"
    if [ -f "$ICON_SRC" ]; then
        cp "$ICON_SRC" "$DEB_ROOT/usr/share/icons/hicolor/256x256/apps/sqa.png"
    fi

    # docs
    [ -f "$PROJECT_ROOT/install/RELEASE_NOTES.md" ] && \
        cp "$PROJECT_ROOT/install/RELEASE_NOTES.md" "$DEB_ROOT/usr/share/doc/sqa/"
    [ -f "$PROJECT_ROOT/README.md" ] && \
        cp "$PROJECT_ROOT/README.md" "$DEB_ROOT/usr/share/doc/sqa/"

    # build .deb
    dpkg-deb --build --root-owner-group "$DEB_ROOT"
    local DEB_FILE="${DEB_ROOT}.deb"
    if [ -f "$DEB_FILE" ]; then
        echo "  => $DEB_FILE"
        echo ""
        echo "  安装命令: sudo dpkg -i $DEB_FILE"
        echo "  卸载命令: sudo dpkg -r sqa"
    fi
}

# --- Generate self-extracting .bin ---
build_bin() {
    echo ""
    echo "[3] Building self-extracting .bin installer..."

    local PAYLOAD_DIR="$OUTPUT_DIR/sqa-payload"
    rm -rf "$PAYLOAD_DIR"
    mkdir -p "$PAYLOAD_DIR"

    # binary
    cp "$SQA_BIN" "$PAYLOAD_DIR/sqa"
    chmod 755 "$PAYLOAD_DIR/sqa"
    strip "$PAYLOAD_DIR/sqa" 2>/dev/null || true

    # icon
    [ -f "$PROJECT_ROOT/icon/icon_256.png" ] && cp "$PROJECT_ROOT/icon/icon_256.png" "$PAYLOAD_DIR/sqa.png"

    # desktop entry
    cat > "$PAYLOAD_DIR/sqa.desktop" <<DESKTOP
[Desktop Entry]
Type=Application
Name=SQA
GenericName=SVAC3 Bitstream Analyzer
Comment=Analyze SVAC3 video bitstreams
Exec=__INSTALL_DIR__/sqa %f
Icon=__INSTALL_DIR__/sqa.png
Categories=Development;Video;AudioVideo;
MimeType=application/x-svac3;
Terminal=false
DESKTOP

    # docs
    [ -f "$PROJECT_ROOT/install/RELEASE_NOTES.md" ] && cp "$PROJECT_ROOT/install/RELEASE_NOTES.md" "$PAYLOAD_DIR/"
    [ -f "$PROJECT_ROOT/README.md" ] && cp "$PROJECT_ROOT/README.md" "$PAYLOAD_DIR/"

    # install script inside payload
    cat > "$PAYLOAD_DIR/install.sh" <<'INSTALL'
#!/bin/bash
set -e
PREFIX="${1:-/opt/sqa}"
echo "Installing SQA to $PREFIX ..."
mkdir -p "$PREFIX"
cp -f sqa "$PREFIX/"
cp -f sqa.png "$PREFIX/" 2>/dev/null || true
cp -f *.md "$PREFIX/" 2>/dev/null || true

# Desktop entry
if [ -d /usr/share/applications ]; then
    sed "s|__INSTALL_DIR__|$PREFIX|g" sqa.desktop > /usr/share/applications/sqa.desktop
    echo "  Desktop entry installed."
fi

# Symlink
if [ -d /usr/local/bin ]; then
    ln -sf "$PREFIX/sqa" /usr/local/bin/sqa
    echo "  Symlink: /usr/local/bin/sqa -> $PREFIX/sqa"
fi

echo ""
echo "SQA installed to $PREFIX"
echo "Run: sqa <bitstream.bin>"
INSTALL
    chmod 755 "$PAYLOAD_DIR/install.sh"

    # Create self-extracting .bin
    local BIN_FILE="$OUTPUT_DIR/SQA-${VERSION}-linux-${ARCH}.bin"
    cat > "$BIN_FILE" <<'HEADER'
#!/bin/bash
# SQA Self-Extracting Installer
# Usage: chmod +x SQA-*.bin && sudo ./SQA-*.bin [install_prefix]
set -e
echo "================================"
echo "  SQA Installer"
echo "================================"
TMPDIR=$(mktemp -d /tmp/sqa-install.XXXXXX)
ARCHIVE_START=$(awk '/^__ARCHIVE_START__$/{print NR + 1; exit 0}' "$0")
tail -n +"$ARCHIVE_START" "$0" | tar xz -C "$TMPDIR"
cd "$TMPDIR"
bash install.sh "$@"
rm -rf "$TMPDIR"
exit 0
__ARCHIVE_START__
HEADER

    # Append tar.gz payload
    (cd "$PAYLOAD_DIR" && tar czf - .) >> "$BIN_FILE"
    chmod 755 "$BIN_FILE"

    rm -rf "$PAYLOAD_DIR"

    if [ -f "$BIN_FILE" ]; then
        echo "  => $BIN_FILE"
        echo ""
        echo "  安装命令: sudo ./$(basename "$BIN_FILE") [/opt/sqa]"
        echo "  默认安装到 /opt/sqa"
    fi
}

# --- Main ---
# install_deps
build_sqa

if [ ! -f "$SQA_BIN" ]; then
    echo "ERROR: sqa binary not found at $SQA_BIN"
    exit 1
fi

if [ "$FORCE_DEB" = true ]; then
    build_deb
elif [ "$FORCE_BIN" = true ]; then
    build_bin
else
    # Build both .deb and .bin so user has packages for Ubuntu 24.04 and CentOS 7
    build_deb
    build_bin
fi

echo ""
echo "========================================"
echo "  Done!"
echo "========================================"
