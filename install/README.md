# SQA 安装与部署指南

## 统一发版与多端更新约定

> **重要约定**：后续只要提出“更新版本”或“更新安装包”（未限定单一平台时），默认同步更新以下目标：
> 1. **同步版本号**：统一更新 `CMakeLists.txt`（`project(SQA VERSION ...)`）、`src/main_window.cpp`（`SQA_VERSION_STRING` 兜底宏）、`install/windows/build-installer.ps1`、`install/windows/sqa-installer.nsi`。
> 2. **Windows 安装包**：运行 `powershell -ExecutionPolicy Bypass -File install\windows\build-installer.ps1 -WithNSIS` 生成 `install/windows/SQA-<ver>-win64.zip` 与 `install/windows/SQA-<ver>-win64-setup.exe`，并增量更新 `build/sqa.exe`（不改动系统全局 `PATH`）。
> 3. **Linux 安装包**：运行 `bash install/linux/build-installer.sh` 生成 `install/linux/sqa_<ver>_x86_64.deb` 与 `install/linux/SQA-<ver>-linux-x86_64.bin`。

## 目录结构

```
install/
├── README.md               ← 本文件
├── RELEASE_NOTES.md        ← 版本说明与功能实现状态
├── windows/
│   ├── build-installer.ps1 ← Windows 打包脚本（ZIP + 可选 NSIS 安装程序）
│   └── sqa-installer.nsi   ← NSIS 安装脚本
└── linux/
    └── build-installer.sh  ← Linux 打包脚本（Ubuntu .deb / 自解压 .bin）
```

## 系统要求

| 平台 | 最低要求 |
|------|----------|
| Windows | Windows 10 x64 或更高，MSVC/MinGW C++20 运行时 |
| Linux | x86_64, glibc 2.31+, Qt 6.5+ 运行时库 |

## Windows 打包

### 前置条件
- MSYS2 UCRT64 环境 (`C:\msys64\ucrt64`)
- CMake 3.24+, Ninja, g++ (C++20)
- Qt 6.5+ (通过 MSYS2 pacman 安装)
- 可选：NSIS 3.x (用于生成安装程序)

### 构建便携式 ZIP 包

在项目根目录的 PowerShell 中运行：

```powershell
& powershell install\windows\build-installer.ps1
```

输出文件：`install\windows\SQA-<version>-win64.zip`

### 构建 NSIS 安装程序（可选）

```powershell
& powershell install\windows\build-installer.ps1 -WithNSIS
```

输出文件：`install\windows\SQA-<version>-win64-setup.exe`

### 参数说明

| 参数 | 说明 |
|------|------|
| `-BuildType Release` | 编译模式，默认 Release |
| `-SkipBuild` | 跳过编译，仅打包已有的 sqa.exe |
| `-WithNSIS` | 额外生成 NSIS 安装程序 |

## Linux 打包

### 前置条件
- CMake 3.24+, Ninja, g++ (C++20)
- Qt 6.5+ 开发库 (`qt6-base-dev`)
- wget (首次运行自动下载 linuxdeploy)
- 可选：dpkg-deb (用于生成 .deb 包)

### 构建 AppImage

```bash
chmod +x install/linux/build-installer.sh
./install/linux/build-installer.sh
```

输出文件：`install/linux/SQA-<version>-x86_64.AppImage`

### 构建 .deb 包（可选）

```bash
./install/linux/build-installer.sh --with-deb
```

输出文件：`install/linux/sqa_<version>_amd64.deb`

### 参数说明

| 参数 | 说明 |
|------|------|
| `--skip-build` | 跳过编译步骤 |
| `--with-deb` | 额外生成 .deb 安装包 |

## 手动安装

如果不使用打包脚本，可以手动部署：

### Windows

1. 编译 Release 版本:
   ```powershell
   & C:/msys64/ucrt64/bin/cmake.exe -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=C:/msys64/ucrt64/bin/g++.exe -DCMAKE_MAKE_PROGRAM=C:/msys64/ucrt64/bin/ninja.exe -DCMAKE_PREFIX_PATH=C:/msys64/ucrt64 -DBUILD_TESTING=OFF
   & C:/msys64/ucrt64/bin/cmake.exe --build build-release --target sqa -j 12
   ```

2. 收集 Qt 依赖:
   ```powershell
   & C:/msys64/ucrt64/bin/windeployqt6.exe --release --no-translations build-release/sqa.exe
   ```

3. 将 `C:\msys64\ucrt64\bin` 中的运行时 DLL（`libgcc_s_seh-1.dll`, `libstdc++-6.dll`, `libwinpthread-1.dll` 等）复制到 `sqa.exe` 同目录。

### Linux

1. 编译:
   ```bash
   cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF
   cmake --build build-release --target sqa -j $(nproc)
   ```

2. 安装（可选）:
   ```bash
   sudo cmake --install build-release --prefix /usr/local
   ```

## 关于 CModel

SQA 不依赖 CModel 作为运行时组件。CModel 仅用于开发阶段的验证比对，不需要随 SQA 一起安装或部署。
