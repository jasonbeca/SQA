<#
.SYNOPSIS
    SQA Windows 安装包构建脚本
.DESCRIPTION
    1. Release 模式编译 sqa.exe
    2. 使用 windeployqt6 收集 Qt 依赖
    3. 收集 MSYS2/UCRT64 运行时 DLL
    4. 生成便携式 ZIP 包
    5. 可选：使用 NSIS 生成安装程序 (.exe)
.PARAMETER BuildType
    编译类型，默认 Release
.PARAMETER SkipBuild
    跳过编译步骤，仅打包
.PARAMETER WithNSIS
    同时生成 NSIS 安装程序（需要 makensis 在 PATH 中）
#>
param(
    [string]$BuildType = "Release",
    [switch]$SkipBuild,
    [switch]$WithNSIS,
    [string]$UCRT64Dir = "C:\msys64\ucrt64"
)

$ErrorActionPreference = 'Stop'

# --- Paths ---
$ProjectRoot   = (Get-Item $PSScriptRoot).Parent.Parent.FullName
$BuildDir      = Join-Path $ProjectRoot "build-release"
$StageDir      = Join-Path $ProjectRoot "install\windows\staging\SQA"
$UCRT64DirCmake = $UCRT64Dir.Replace('\', '/')
$Cmake         = "$UCRT64DirCmake/bin/cmake.exe"
$WinDeployQt   = "$UCRT64DirCmake/bin/windeployqt6.exe"
$UCRT64Bin     = Join-Path $UCRT64Dir "bin"
$env:PATH      = "$UCRT64Bin;$env:PATH"
$VersionFile   = Join-Path $ProjectRoot "CMakeLists.txt"

# Extract version from CMakeLists.txt
$versionLine = Get-Content $VersionFile | Where-Object { $_ -match 'project\(SQA\s+VERSION\s+(\d+\.\d+\.\d+)' }
if ($versionLine -match 'VERSION\s+(\d+\.\d+\.\d+)') {
    $Version = $Matches[1]
} else {
    $Version = "1.2.3"
}

Write-Host "========================================" -ForegroundColor Cyan
Write-Host "  SQA Windows Installer Builder v$Version" -ForegroundColor Cyan
Write-Host "========================================" -ForegroundColor Cyan

# --- Step 1: Configure & Build (Release) ---
if (-not $SkipBuild) {
    Write-Host "`n[1/5] Configuring CMake ($BuildType)..." -ForegroundColor Yellow
    & $Cmake -S $ProjectRoot -B $BuildDir -G Ninja `
        "-DCMAKE_BUILD_TYPE=$BuildType" `
        "-DCMAKE_CXX_COMPILER=$UCRT64Bin\g++.exe" `
        "-DCMAKE_MAKE_PROGRAM=$UCRT64Bin\ninja.exe" `
        "-DCMAKE_PREFIX_PATH=$UCRT64Dir" `
        "-DBUILD_TESTING=OFF"
    if ($LASTEXITCODE -ne 0) { throw "CMake configure failed" }

    Write-Host "`n[2/5] Building sqa.exe ($BuildType)..." -ForegroundColor Yellow
    & $Cmake --build $BuildDir --target sqa -j 12
    if ($LASTEXITCODE -ne 0) { throw "Build failed" }
} else {
    Write-Host "`n[1-2/5] Skipping build (--SkipBuild)" -ForegroundColor DarkGray
}

$SqaExe = Join-Path $BuildDir "sqa.exe"
if (-not (Test-Path $SqaExe)) {
    throw "sqa.exe not found at $SqaExe. Run without -SkipBuild first."
}

# --- Step 2: Prepare staging directory ---
Write-Host "`n[3/5] Preparing staging directory..." -ForegroundColor Yellow
if (Test-Path $StageDir) { Remove-Item $StageDir -Recurse -Force }
New-Item -ItemType Directory -Path $StageDir -Force | Out-Null

Copy-Item $SqaExe -Destination $StageDir

# --- Step 3: windeployqt ---
Write-Host "`n[4/5] Running windeployqt6..." -ForegroundColor Yellow
$deployExe = Join-Path $StageDir "sqa.exe"
# windeployqt reports harmless warnings (missing translations catalog, no
# dxcompiler.dll) on stderr. With $ErrorActionPreference = 'Stop' PowerShell
# turns those into a terminating error, so relax it for the native call only.
$savedEap = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
& $WinDeployQt --release --no-translations --no-opengl-sw --no-system-d3d-compiler $deployExe 2>&1 |
    ForEach-Object { Write-Host $_ }
$deployExit = $LASTEXITCODE
$ErrorActionPreference = $savedEap
if ($deployExit -ne 0) { Write-Warning "windeployqt exited with code $deployExit (non-fatal)" }

# --- Step 4: Collect MSYS2/UCRT64 runtime DLLs ---
$icuDlls = @(Get-ChildItem -Path $UCRT64Bin -Filter "libicu*.dll" | Where-Object { $_.Name -match 'libicu(dt|in|uc)\d+\.dll' } | ForEach-Object { $_.Name })
$msysRuntimeDlls = @(
    "libgcc_s_seh-1.dll",
    "libstdc++-6.dll",
    "libwinpthread-1.dll",
    "libpcre2-16-0.dll",
    "libpcre2-8-0.dll",
    "libharfbuzz-0.dll",
    "libpng16-16.dll",
    "libfreetype-6.dll",
    "libglib-2.0-0.dll",
    "libintl-8.dll",
    "libiconv-2.dll",
    "libbz2-1.dll",
    "libb2-1.dll",
    "libbrotlidec.dll",
    "libbrotlicommon.dll",
    "libgraphite2.dll",
    "libdouble-conversion.dll",
    "libzstd.dll",
    "zlib1.dll",
    "libmd4c.dll"
) + $icuDlls

foreach ($dll in $msysRuntimeDlls) {
    $src = Join-Path $UCRT64Bin $dll
    if (Test-Path $src) {
        Copy-Item $src -Destination $StageDir
    } else {
        Write-Warning "DLL not found, skipping: $dll"
    }
}

# Recursively resolve any remaining transitive MSYS2/UCRT64 DLLs (e.g. for plugins like qjpeg/qglib)
$Objdump = Join-Path $UCRT64Bin "objdump.exe"
if (Test-Path $Objdump) {
    $checked = @{}
    $queue = New-Object System.Collections.Queue
    Get-ChildItem $StageDir -Recurse -Include *.exe,*.dll | ForEach-Object {
        $queue.Enqueue($_.FullName)
        $checked[$_.Name.ToLower()] = $true
    }
    while ($queue.Count -gt 0) {
        $bin = $queue.Dequeue()
        $deps = & $Objdump -p $bin 2>$null | Select-String "DLL Name:" | ForEach-Object {
            ($_.Line -replace '.*DLL Name:\s*', '').Trim()
        }
        foreach ($d in $deps) {
            $dl = $d.ToLower()
            if ($checked.ContainsKey($dl)) { continue }
            $checked[$dl] = $true
            $inStage = Test-Path (Join-Path $StageDir $d)
            $inUcrt  = Join-Path $UCRT64Bin $d
            if (-not $inStage -and (Test-Path $inUcrt)) {
                Copy-Item $inUcrt -Destination $StageDir
                Write-Host "  + transitive DLL: $d" -ForegroundColor DarkCyan
                $queue.Enqueue((Join-Path $StageDir $d))
            }
        }
    }
}

# Copy application icon
$iconSrc = Join-Path $ProjectRoot "icon\icon_256.png"
if (Test-Path $iconSrc) {
    Copy-Item $iconSrc -Destination (Join-Path $StageDir "sqa_icon.png")
}
$icoSrc = Join-Path $ProjectRoot "icon\sqa.ico"
if (Test-Path $icoSrc) {
    Copy-Item $icoSrc -Destination $StageDir
}

# Copy license/readme
$readmeSrc = Join-Path $ProjectRoot "README.md"
if (Test-Path $readmeSrc) {
    Copy-Item $readmeSrc -Destination $StageDir
}
$releaseNotes = Join-Path $ProjectRoot "install\RELEASE_NOTES.md"
if (Test-Path $releaseNotes) {
    Copy-Item $releaseNotes -Destination $StageDir
}

# --- Step 5: Create ZIP ---
Write-Host "`n[5/5] Creating ZIP package..." -ForegroundColor Yellow
$ZipName = "SQA-$Version-win64.zip"
$ZipPath = Join-Path $ProjectRoot "install\windows\$ZipName"
if (Test-Path $ZipPath) { Remove-Item $ZipPath -Force }
$stagingParent = Split-Path $StageDir -Parent
Compress-Archive -Path $StageDir -DestinationPath $ZipPath -CompressionLevel Optimal
Write-Host "  -> $ZipPath" -ForegroundColor Green

# --- Optional: NSIS installer ---
if ($WithNSIS) {
    $nsisScript = Join-Path $PSScriptRoot "sqa-installer.nsi"
    if (-not (Test-Path $nsisScript)) {
        Write-Warning "NSIS script not found at $nsisScript. Skipping installer generation."
    } else {
        Write-Host "`n[Optional] Building NSIS installer..." -ForegroundColor Yellow
        $makeNsisExe = Join-Path $UCRT64Bin "makensis.exe"
        Push-Location $PSScriptRoot
        try {
            # Same stderr handling as windeployqt above: makensis may print
            # non-fatal warnings that must not abort packaging.
            $savedEap = $ErrorActionPreference
            $ErrorActionPreference = 'Continue'
            if (Test-Path $makeNsisExe) {
                & $makeNsisExe /DVERSION=$Version /DSTAGING_DIR=$StageDir $nsisScript 2>&1 |
                    ForEach-Object { Write-Host $_ }
            } else {
                & makensis /DVERSION=$Version /DSTAGING_DIR=$StageDir $nsisScript 2>&1 |
                    ForEach-Object { Write-Host $_ }
            }
            $nsisExit = $LASTEXITCODE
            $ErrorActionPreference = $savedEap
            if ($nsisExit -ne 0) { Write-Warning "NSIS failed with exit code $nsisExit" }
            else { Write-Host "  -> $(Join-Path $PSScriptRoot "SQA-$Version-win64-setup.exe")" -ForegroundColor Green }
        } finally {
            Pop-Location
        }
    }
}

Write-Host "`n========================================" -ForegroundColor Green
Write-Host "  Package complete: $ZipName" -ForegroundColor Green
Write-Host "  Staging dir: $StageDir" -ForegroundColor Green
Write-Host "========================================" -ForegroundColor Green
