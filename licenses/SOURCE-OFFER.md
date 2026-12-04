# LGPL 组件源码获取说明（written offer）

拉片软件在运行期动态链接以下 LGPL 组件，并按 LGPL 的要求提供对应源码的获取方式。
**本项目未修改这些组件的源码。**

## Qt 6.8.3（LGPL-3.0）

- 二进制来源：Qt 官方在线仓库（`https://download.qt.io/online/qtsdkrepository/`），
  本项目使用 `msvc2022_64` 构建，仅 Core/Gui/Widgets 与 `qttools` 中的部署工具。
- 源码：`https://download.qt.io/official_releases/qt/6.8/6.8.3/submodules/`
  以及 `https://code.qt.io/cgit/qt/`（按模块 tag，例如 `v6.8.3`）。
- 许可文本：见 `licenses/LGPL-3.0.txt` 与 `licenses/GPL-3.0.txt`。

## FFmpeg（LGPL-2.1-or-later，最小构建）

- Windows 使用官方源码 `https://ffmpeg.org/releases/ffmpeg-7.1.1.tar.xz`，macOS 使用 `https://ffmpeg.org/releases/ffmpeg-9.0.2.tar.xz`。
- `scripts/build-ffmpeg.ps1` 和 `scripts/build-ffmpeg-macos.sh` 分别记录完整构建参数。播放器与随附的 `lapian-clip-ffmpeg` 共用可替换的 FFmpeg 动态库。
- 许可文本：见 `licenses/LGPL-2.1.txt`。

## SoundTouch 2.3.3（LGPL-2.1）

- 二进制来源：本项目 `scripts/build-soundtouch.ps1` 从官方源码构建为共享 DLL
  （`SoundTouch.dll`），未修改其源码。
- 源码：`https://www.surina.net/soundtouch/soundtouch-2.3.3.tar.gz`
  （SHA256 `43B23DFAC2F64A3AFF55D64BE096FFC7B73842C3F5665CAFF44975633A975A99`）。
- 构建方式：CMake `-DBUILD_SHARED_LIBS=ON`，MSVC x64 Release；应用只通过
  `SoundTouch.dll` 动态链接，可用同名 DLL 替换。
- 许可文本：见 `licenses/SoundTouch-COPYING.txt`。

## 获取承诺

自本版本发布起三年内，任何收到本软件二进制分发的个人或组织，均可通过上述公开
地址获取对应源码；如需离线副本，可联系发布者索取（不收取超出介质与邮寄成本的
费用）。替换上述 DLL 不需要修改本软件。

> 发布时应把本文件、`licenses/` 全文与安装包放在一起；安装包与便携 zip 均需包含。
