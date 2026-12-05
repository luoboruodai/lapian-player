# 构建 FFmpeg 7.1.1 本地格式兼容版（LGPL 动态库、D3D11VA、dav1d）
#
# 本机踩过的坑（脚本已处理）：
#   1. 用 MSYS2 + MSVC 工具链（--toolchain=msvc），不引入 MinGW 运行时
#   2. MSYS2 自带的 /usr/bin/link.exe 会遮蔽 MSVC 的 link.exe，必须改名
#   3. 必须用 `bash -c`（非登录 shell），否则 /etc/profile 重置 PATH，cl 找不到
#   4. `--disable-autodetect` 会连 D3D11VA 一起关掉，必须显式 --enable-d3d11va
#   5. 中文 VS 的 CC_IDENT 含中文，会让 RC 编译器报 RC2001；configure 后要改写
#      config.h 的 CC_IDENT（VSLANG=1033 对 cl 横幅无效）
#   6. MSYS2 的 make install 把 .lib/.def 放在 bin/，这里归位到 lib/
#   7. dav1d 用 Windows 原生 Meson/Ninja + MSVC 构建静态库，链接进 avcodec.dll
#   8. 需预先将 Windows 原生 meson.exe/ninja.exe 放入 PATH（不使用 MSYS Python）
#      CI 可传入临时 BuildRoot 与已安装的 MSYS2；MSVC 路径从 vswhere 查找。
#
# 产物：third_party\ffmpeg\build-msvc\ffmpeg-<版本>-minimal\{include,lib,bin}

[CmdletBinding()]
param(
  [string]$FfmpegVersion = '7.1.1',
  [string]$BuildRoot = 'E:\ffmpeg-build',
  [string]$Msys2Root = 'E:\msys64',
  [int]$Jobs = 8
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'lib\common.ps1')
$vsInstall = Import-VsEnv
$vcvars64 = Join-Path $vsInstall 'VC\Auxiliary\Build\vcvars64.bat'
$windowsTar = Join-Path $env:SystemRoot 'System32\tar.exe'
if (-not (Test-Path -LiteralPath $windowsTar)) { throw "找不到 Windows tar.exe：$windowsTar" }

function Download-File([string]$Url, [string]$OutFile, [string[]]$FallbackUrls = @()) {
  if (Test-Path -LiteralPath $OutFile) { return }
  $curl = Join-Path $env:SystemRoot 'System32\curl.exe'
  if (-not (Test-Path -LiteralPath $curl)) { throw "找不到 Windows curl.exe：$curl" }
  $urls = @($Url) + $FallbackUrls
  $lastCode = 0
  foreach ($candidate in $urls) {
    $partial = "$OutFile.download"
    if (Test-Path -LiteralPath $partial) { Remove-Item -LiteralPath $partial -Force }
    Write-Host "  downloading $candidate ..."
    & $curl --fail --location --silent --show-error --connect-timeout 20 --max-time 180 --speed-limit 4096 --speed-time 30 --retry 1 --retry-delay 5 --output $partial $candidate
    $lastCode = $LASTEXITCODE
    if ($lastCode -eq 0 -and (Test-Path -LiteralPath $partial) -and (Get-Item -LiteralPath $partial).Length -gt 0) {
      Move-Item -LiteralPath $partial -Destination $OutFile -Force
      $mb = [math]::Round((Get-Item -LiteralPath $OutFile).Length / 1MB, 2)
      Write-Host "  downloaded $OutFile ($mb MB)"
      return
    }
    if (Test-Path -LiteralPath $partial) { Remove-Item -LiteralPath $partial -Force }
    Write-Host "  download failed (exit $lastCode): $candidate"
  }
  throw "下载失败：$Url（最后退出码 $lastCode）"
}

function Extract-TarArchive([string]$ArchivePath, [string]$DestDir) {
  Write-Host "  extracting $ArchivePath -> $DestDir ..."
  & py -3 -c "import sys, tarfile; tf = tarfile.open(sys.argv[1], 'r:*'); tf.extractall(sys.argv[2]); tf.close()" $ArchivePath $DestDir
  if ($LASTEXITCODE -ne 0) {
    throw "解压失败：$ArchivePath（python tarfile 退出码 $LASTEXITCODE）"
  }
  Write-Host "  extracted $ArchivePath"
}

function ConvertTo-MsysPath([string]$Path) {
  $p = $Path -replace '\\', '/'
  if ($p -match '^([A-Za-z]):(.*)$') { return '/' + $matches[1].ToLower() + $matches[2] }
  return $p
}

function Invoke-MsysBuildStep([string]$Command, [string]$LogPath, [string]$What) {
  $vcvarsCall = if ($env:VCToolsInstallDir) { '' } else { "call `"$vcvars64`" >nul || exit /b 1" }
  $bat = @"
@echo off
set VSLANG=1033
$vcvarsCall
set "PATH=$Msys2Root\usr\bin;%PATH%"
"$Msys2Root\usr\bin\bash.exe" -c "$Command"
set STEP_EXIT=%errorlevel%
echo STEP_EXIT=%STEP_EXIT%
exit /b %STEP_EXIT%
"@
  $batPath = Join-Path $BuildRoot ("step-" + ($What -replace '[^A-Za-z0-9]', '-') + ".cmd")
  Set-Content -LiteralPath $batPath -Value $bat -Encoding ASCII
  $previousEap = $ErrorActionPreference
  $ErrorActionPreference = 'Continue'
  & cmd.exe /c $batPath *> $LogPath
  $exitCode = $LASTEXITCODE
  $ErrorActionPreference = $previousEap
  if ($exitCode -ne 0) {
    $tail = Get-Content -LiteralPath $LogPath -Tail 40 | Out-String
    throw "$What 失败（退出码 $exitCode）`n$tail"
  }
}

function Ensure-Msys2([string]$Root) {
  $bash = Join-Path $Root 'usr\bin\bash.exe'
  if (Test-Path $bash) { return $bash }
  $tarball = Join-Path $BuildRoot 'msys2-base.tar.xz'
  Write-Host '[1/7] 下载 MSYS2 基础包（约 41MB）...'
  Download-File 'https://mirrors.tuna.tsinghua.edu.cn/msys2/distrib/msys2-x86_64-latest.tar.xz' $tarball
  & $windowsTar -xf $tarball -C (Split-Path $Root -Parent)
  if (-not (Test-Path $bash)) { throw "MSYS2 解压失败：$bash" }
  return $bash
}

function Ensure-Msys2Tools([string]$Bash) {
  Write-Host '[2/7] 检查 make/nasm/pkg-config...'
  $probe = & $Bash -c 'command -v make && command -v nasm && command -v pkg-config' 2>$null
  if ($LASTEXITCODE -eq 0 -and $probe) { return }
  $cmd = "sed -i '1i Server = https://mirrors.tuna.tsinghua.edu.cn/msys2/msys/`$arch/' /etc/pacman.d/mirrorlist.msys; pacman -Sy --noconfirm; pacman -S --noconfirm --needed make nasm diffutils pkgconf"
  & $Bash -c $cmd
  if ($LASTEXITCODE -ne 0) { throw 'MSYS2 包安装失败' }
}

function Disable-MsysLink([string]$Root) {
  $link = Join-Path $Root 'usr\bin\link.exe'
  if (Test-Path $link) {
    Rename-Item -LiteralPath $link -NewName 'link.exe.msys-bak' -Force
    Write-Host '  已重命名 MSYS2 的 link.exe（避免遮蔽 MSVC 链接器）'
  }
}

New-Item -ItemType Directory -Force -Path $BuildRoot | Out-Null
$nativeMeson = Get-Command meson.exe -ErrorAction SilentlyContinue
$nativeNinja = Get-Command ninja.exe -ErrorAction SilentlyContinue
if (-not $nativeMeson -or -not $nativeNinja) {
  throw '需要 Windows 原生 Meson/Ninja：先运行 py -3 -m pip install --user meson ninja，并把 Python Scripts 目录加入 PATH'
}
$msysBin = Join-Path $Msys2Root 'usr\bin'
if ($nativeMeson.Source.StartsWith($msysBin, [System.StringComparison]::OrdinalIgnoreCase) -or
    $nativeNinja.Source.StartsWith($msysBin, [System.StringComparison]::OrdinalIgnoreCase)) {
  throw 'Meson/Ninja 必须来自 Windows 原生 Python/安装包，不能使用 MSYS2 的 /usr/bin 版本'
}

$bash = Ensure-Msys2 $Msys2Root
# 直接启动 bash 时不会自动带上 /usr/bin；sed/pacman/make 都在这里
$env:PATH = "$Msys2Root\usr\bin;$env:PATH"
Ensure-Msys2Tools $bash
Disable-MsysLink $Msys2Root

$tarball = Join-Path $BuildRoot "ffmpeg-$FfmpegVersion.tar.xz"
$ffmpegSha256 = '733984395e0dbbe5c046abda2dc49a5544e7e0e1e2366bba849222ae9e3a03b1'
Write-Host "[3/7] 下载 FFmpeg $FfmpegVersion 源码..."
Download-File "https://ffmpeg.org/releases/ffmpeg-$FfmpegVersion.tar.xz" $tarball
if ($FfmpegVersion -eq '7.1.1') {
  $actualFfmpegSha256 = (Get-FileHash -LiteralPath $tarball -Algorithm SHA256).Hash.ToLowerInvariant()
  if ($actualFfmpegSha256 -ne $ffmpegSha256) { throw "FFmpeg 归档 SHA-256 不匹配：$tarball ($actualFfmpegSha256)" }
}
$sourceDir = Join-Path $BuildRoot "ffmpeg-$FfmpegVersion"
if (-not (Test-Path (Join-Path $sourceDir 'configure'))) {
  Extract-TarArchive $tarball $BuildRoot
  if (-not (Test-Path (Join-Path $sourceDir 'configure'))) {
    throw 'FFmpeg 解压失败'
  }
}

# dav1d 1.5.4 官方源码，固定归档与 SHA-256（VideoLAN / Homebrew formula）。
$dav1dVersion = '1.5.4'
$dav1dSha256 = '2abfb0c89212e6e4733a54e0ae509ec00a5b845a6360946f918806e14aedb011'
$dav1dTarball = Join-Path $BuildRoot "dav1d-$dav1dVersion.tar.bz2"
$dav1dSource = Join-Path $BuildRoot "dav1d-$dav1dVersion"
$dav1dBuild = Join-Path $BuildRoot 'dav1d-build-msvc'
$dav1dInstall = Join-Path $BuildRoot 'dav1d-install-msvc'
Write-Host "[4/7] 下载并构建 dav1d $dav1dVersion（MSVC 静态库）..."
Download-File "https://code.videolan.org/videolan/dav1d/-/archive/$dav1dVersion/dav1d-$dav1dVersion.tar.bz2" $dav1dTarball
$actualDav1dSha256 = (Get-FileHash -LiteralPath $dav1dTarball -Algorithm SHA256).Hash.ToLowerInvariant()
if ($actualDav1dSha256 -ne $dav1dSha256) { throw "dav1d 归档 SHA-256 不匹配：$dav1dTarball" }
# 每次从已校验的归档解压，避免复用旧源码目录。
if (Test-Path $dav1dSource) { Remove-Item -LiteralPath $dav1dSource -Recurse -Force }
Extract-TarArchive $dav1dTarball $BuildRoot
if (-not (Test-Path (Join-Path $dav1dSource 'meson.build'))) {
  throw 'dav1d 解压失败'
}
foreach ($dir in @($dav1dBuild, $dav1dInstall)) {
  if (Test-Path $dir) { Remove-Item -LiteralPath $dir -Recurse -Force }
}
$ninjaDir = Split-Path $nativeNinja.Source -Parent
$dav1dBatch = Join-Path $BuildRoot 'step-dav1d-msvc.cmd'
$dav1dLog = Join-Path $BuildRoot 'dav1d-msvc.log'
$dav1dVcvars = if ($env:VCToolsInstallDir) { '' } else { "call `"$vcvars64`" >nul || exit /b 1" }
$dav1dCommands = @"
@echo off
setlocal
set VSLANG=1033
$dav1dVcvars
set "PATH=$ninjaDir;$Msys2Root\usr\bin;%PATH%"
set CC=cl
set CXX=cl
"$($nativeMeson.Source)" setup "$dav1dBuild" "$dav1dSource" --backend=ninja --buildtype=release --default-library=static --prefix="$dav1dInstall" --libdir=lib -Db_vscrt=md -Denable_tools=false -Denable_tests=false -Denable_examples=false
if errorlevel 1 exit /b 1
"$($nativeMeson.Source)" compile -C "$dav1dBuild" --jobs $Jobs
if errorlevel 1 exit /b 1
"$($nativeMeson.Source)" install -C "$dav1dBuild"
if errorlevel 1 exit /b 1
"@
Set-Content -LiteralPath $dav1dBatch -Value $dav1dCommands -Encoding ASCII
$previousEap = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
& cmd.exe /c $dav1dBatch *> $dav1dLog
$dav1dExit = $LASTEXITCODE
$ErrorActionPreference = $previousEap
if ($dav1dExit -ne 0) {
  $tail = Get-Content -LiteralPath $dav1dLog -Tail 40 | Out-String
  throw "dav1d MSVC 构建失败（退出码 $dav1dExit）`n$tail"
}
$dav1dLib = Join-Path $dav1dInstall 'lib\dav1d.lib'
$dav1dLibAlt = Join-Path $dav1dInstall 'lib\libdav1d.a'
if (-not (Test-Path -LiteralPath $dav1dLib) -and (Test-Path -LiteralPath $dav1dLibAlt)) {
  Copy-Item -LiteralPath $dav1dLibAlt -Destination $dav1dLib -Force
}
$dav1dPc = Join-Path $dav1dInstall 'lib\pkgconfig\dav1d.pc'
$dav1dHeader = Join-Path $dav1dInstall 'include\dav1d\dav1d.h'
if (-not (Test-Path -LiteralPath $dav1dLib) -or -not (Test-Path -LiteralPath $dav1dPc) -or -not (Test-Path -LiteralPath $dav1dHeader)) {
  $foundFiles = @(Get-ChildItem -LiteralPath $dav1dInstall -Recurse -File -ErrorAction SilentlyContinue | ForEach-Object { $_.FullName }) -join "`n"
  throw "dav1d 安装缺少静态库或 pkg-config 文件：$dav1dInstall`n实际文件：`n$foundFiles"
}
$msysDav1dInstall = ConvertTo-MsysPath $dav1dInstall
$winDav1dInstall = $dav1dInstall -replace '\\', '/'
$pcText = Get-Content -LiteralPath $dav1dPc -Raw
if ($pcText -notmatch '(?m)^prefix=') { throw "dav1d.pc 缺少 prefix：$dav1dPc" }
$pcText = $pcText -replace '(?m)^prefix=.*$', "prefix=$winDav1dInstall"
$pcText = $pcText -replace '(?m)^libdir=.*$', 'libdir=${prefix}/lib'
$pcText = $pcText -replace '(?m)^includedir=.*$', 'includedir=${prefix}/include'
Set-Content -LiteralPath $dav1dPc -Value $pcText -Encoding ASCII
Write-Host "  dav1d.pc:`n$pcText"

$installDir = Join-Path $BuildRoot 'install'
if (Test-Path $installDir) { Remove-Item -LiteralPath $installDir -Recurse -Force }

$msysSource = ConvertTo-MsysPath $sourceDir
$msysInstall = ConvertTo-MsysPath $installDir

$configureOptions = @(
  '--toolchain=msvc', '--arch=x86_64', '--target-os=win64',
  "--prefix=$msysInstall",
  '--extra-cflags=-MD',
  '--disable-everything', '--disable-autodetect', '--disable-programs', '--disable-doc',
  '--disable-network', '--disable-avdevice', '--disable-gpl', '--disable-version3', '--disable-nonfree',
  '--enable-ffmpeg', '--enable-avfilter', '--enable-mediafoundation',
  '--enable-encoder=h264_mf,aac', '--enable-muxer=mp4', '--enable-bsf=setts',
  '--enable-filter=trim,atrim,settb,asettb,setpts,asetpts,scale,format,aresample,pad,transpose,hflip,vflip', '--disable-postproc',
  '--disable-debug', '--enable-shared', '--disable-static',
  '--enable-protocol=file,pipe',
  '--enable-demuxers', '--disable-demuxer=image2,concat,tty',
  '--enable-decoders', '--enable-libdav1d', '--enable-parsers',
  '--pkg-config-flags=--static',
  '--enable-d3d11va',
  '--enable-hwaccel=h264_d3d11va,h264_d3d11va2,hevc_d3d11va,hevc_d3d11va2,vp9_d3d11va,vp9_d3d11va2,av1_d3d11va,av1_d3d11va2',
  '--enable-swscale', '--enable-swresample',
  '--x86asmexe=nasm'
) -join ' '

Write-Host '[5/7] configure ...'
$configureLog = Join-Path $BuildRoot 'configure.log'
$dav1dPcDir = "$msysDav1dInstall/lib/pkgconfig"
try {
  Invoke-MsysBuildStep -Command "cd '$msysSource' && export PKG_CONFIG_PATH='$dav1dPcDir' PKG_CONFIG_LIBDIR='$dav1dPcDir' && pkg-config --modversion dav1d && pkg-config --cflags --libs --static dav1d && ./configure $configureOptions" -LogPath $configureLog -What 'configure'
} catch {
  $ffConfigLog = Join-Path $sourceDir 'ffbuild\config.log'
  if (Test-Path -LiteralPath $ffConfigLog) {
    Write-Host '=== ffbuild/config.log (tail 50) ==='
    Get-Content -LiteralPath $ffConfigLog -Tail 50 | ForEach-Object { Write-Host $_ }
  }
  throw
}

$configureText = Get-Content -LiteralPath $configureLog -Raw
if ($configureText -notmatch 'h264_d3d11va') { throw 'configure 没有启用 h264_d3d11va，检查 D3D11VA 依赖' }
$componentConfig = (Get-Content -LiteralPath (Join-Path $sourceDir 'config_components.h') -Raw)
foreach ($component in @('LIBDAV1D_DECODER', 'AV1_DECODER', 'AV1_D3D11VA_HWACCEL')) {
  if ($componentConfig -notmatch "(?m)^#define CONFIG_$component 1\r?$") {
    throw "configure 未启用 $component；检查 dav1d 静态链接与 D3D11VA"
  }
}

# 改写 CC_IDENT，避免 RC 编译器在中文编译器描述上失败
$configHeader = Join-Path $sourceDir 'config.h'
$lines = Get-Content -LiteralPath $configHeader
$patched = $lines | ForEach-Object {
  if ($_ -match '^#define CC_IDENT ') { '#define CC_IDENT "MSVC x64"' } else { $_ }
}
Set-Content -LiteralPath $configHeader -Value $patched -Encoding ASCII

Write-Host '[6/7] make clean + make -j + make install（首次约 5–10 分钟）...'
$makeLog = Join-Path $BuildRoot 'make.log'
# 必须 make clean：configure 改变组件集（例如加 d3d11va2）时，MSVC 的依赖跟踪
# 可能不重建 avcodec，产出仍是旧 DLL。
Invoke-MsysBuildStep -Command "cd '$msysSource' && make clean && make -j$Jobs && make install" -LogPath $makeLog -What 'make'

$dlls = @(Get-ChildItem (Join-Path $installDir 'bin') -Filter '*.dll' -ErrorAction SilentlyContinue)
if ($dlls.Count -eq 0) { throw "安装目录里没有 DLL：$installDir\bin" }
if (Get-ChildItem (Join-Path $installDir 'bin') -Filter 'dav1d*.dll' -ErrorAction SilentlyContinue) {
  throw 'dav1d 应静态编入 avcodec.dll，不应出现独立 dav1d DLL'
}

Write-Host '[7/7] 整理并复制到 third_party\ffmpeg\build-msvc ...'
# MSYS2 的 MSVC 安装把 .lib/.def 放在 bin/，归位到 lib/
foreach ($pattern in @('*.lib', '*.def')) {
  Get-ChildItem (Join-Path $installDir 'bin') -Filter $pattern -ErrorAction SilentlyContinue |
    ForEach-Object { Move-Item -LiteralPath $_.FullName -Destination (Join-Path $installDir 'lib') -Force }
}

$target = Join-Path (Get-RepoRoot) "third_party\ffmpeg\build-msvc\ffmpeg-$FfmpegVersion-minimal"
if (Test-Path $target) { Remove-Item -LiteralPath $target -Recurse -Force }
New-Item -ItemType Directory -Force -Path $target | Out-Null
foreach ($sub in @('include', 'lib', 'bin')) {
  Copy-Item -Path (Join-Path $installDir $sub) -Destination $target -Recurse
}

$size = Get-DirSizeMB $target
Write-Host "[OK] FFmpeg $FfmpegVersion 格式兼容构建就位：$target（$size MB；dav1d $dav1dVersion 静态编入 avcodec.dll）"
Write-Host '     接着运行 scripts\build-release.ps1 重新打包，check-imports 应不再有 av*.dll 的 WS2_32 例外。'
