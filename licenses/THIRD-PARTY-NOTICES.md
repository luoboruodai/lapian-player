# 第三方组件与许可（首期）

本文件记录拉片软件在构建与分发中用到的第三方组件、许可类型与合规义务。
完整许可文本见 `licenses/`；LGPL 组件的源码获取说明见 `SOURCE-OFFER.md`。

> 本项目**自身**以 **MIT** 发布（见根目录 `LICENSE`）；本文件只记录**第三方**组件的许可。
> v0.1.0 及更早版本为 GPL-3.0；已发布版本的授权无法撤回。

> 原则（ADR-004）：不引入 GPL/AGPL 组件；LGPL 组件一律动态链接；随包附许可文本
> 与源码获取说明；H.264/H.265 专利许可按“随包分发、不额外付费”处理并在发布说明
> 中记录风险。

## 运行期组件（随包分发）

| 组件 | 版本 | 许可 | 链接方式 | 许可文本 |
|---|---|---|---|---|
| Qt（Core/Gui/Widgets） | 6.8.3 | LGPL-3.0 / GPL-3.0 双许可，本项目按 LGPL-3.0 使用 | 动态链接（DLL） | `licenses/LGPL-3.0.txt`、`licenses/GPL-3.0.txt` |
| FFmpeg（ffmpeg、avformat/avcodec/avutil/avfilter/swscale/swresample） | 7.1.1（LGPL，`--disable-gpl`；新构建启用本地格式兼容） | LGPL-2.1-or-later | 动态链接（DLL） | `licenses/LGPL-2.1.txt` |
| dav1d（Windows AV1 软件解码） | 1.5.4 | BSD-2-Clause | 静态编入 FFmpeg 的 `avcodec.dll` | `licenses/dav1d-COPYING.txt` |
| SoundTouch（变速音高保持） | 2.3.3 | LGPL-2.1 | 动态链接（`SoundTouch.dll`） | `licenses/SoundTouch-COPYING.txt` |
| Visual C++ 运行库（vcruntime140、msvcp140 等） | VS 2022 17.14 | Microsoft 可再发行组件条款 | 动态链接 | 随安装包附微软再发行许可 |
| qrcodegen（Project Nayuki QR-Code-generator，vendored 源码） | commit `3c6d0b3`（2026-08-31） | MIT | 静态编译进主程序（无新增 DLL） | `licenses/qrcodegen.txt` |

## 仅构建期组件（不随包分发）

| 组件 | 版本 | 许可 | 用途 |
|---|---|---|---|
| Catch2 | v3.7.1 | BSL-1.0 | 单元测试 |
| CMake | 3.31.6（便携） | BSD-3-Clause | 构建 |
| aqtinstall | 3.3.0 | MIT | 构建期下载 Qt |
| Python | 3.14.2 | PSF-2.0 | 构建脚本 |
| Inno Setup | 6.7.3 | Inno Setup License | 编译 Windows 安装包（不随包分发；商业用户按其许可请求购买） |

## 系统组件（不随包分发）

D3D11 / DXGI / D3D11VA / WASAPI / WIC / WinHTTP 均来自 Windows SDK，
随操作系统提供，不属于再分发内容。

在线模式使用 Windows 自带的 WinHTTP 发出 HTTPS 请求；应用负载（`dist` 与
`{app}`）不包含 QtNetwork、TLS 插件或 winhttp/wininet/urlmon 的静态导入。
Inno 生成的卸载器位于 `{app}` 外的独立目录，其二进制静态导入 winhttp，
但安装/卸载实测 0 TCP/UDP（见 `docs/perf/v2-online-packaging.md` §7/§10）。

Windows 格式兼容构建使用 VideoLAN 官方 dav1d 1.5.4 源码归档
`https://code.videolan.org/videolan/dav1d/-/archive/1.5.4/dav1d-1.5.4.tar.bz2`
（SHA-256 `2abfb0c89212e6e4733a54e0ae509ec00a5b845a6360946f918806e14aedb011`），
由 `scripts/build-ffmpeg.ps1` 以 MSVC 构建静态库并编入可替换的 FFmpeg 动态库。
归档中的 `COPYING` 原文保存在 `licenses/dav1d-COPYING.txt`。旧版发布包不因本构建脚本更新而改变。

## 合规要点

1. **动态链接**：Qt、FFmpeg 与 SoundTouch 均以 DLL 形式随包分发，用户可用自己的同名 DLL 替换；
   安装包不包含静态库。
2. **无 GPL 污染**：FFmpeg 最小构建不启用 `--enable-gpl`、`--enable-nonfree`；
   不链接 libx264 等 GPL 组件。打开文件只用 file 协议。qrcodegen 为 MIT，
   仅本地渲染登录二维码，不联网、不读取远程资源。
3. **许可文本随包**：安装包与便携 zip 内包含 `licenses/` 全文与 `SOURCE-OFFER.md`。
4. **源码可获取**：Qt 与 FFmpeg 的对应版本源码地址见 `SOURCE-OFFER.md`；
   本项目未修改这两个组件的源码。
5. **专利风险**：H.264/H.265 解码涉及专利池许可；首期按“随包分发、不额外付费”
   处理，风险记录在 `plan.md` R14 与发布说明中。

## macOS 组件（当前发布）

| 组件 | 版本 | 许可 | 链接方式 | 许可文本 |
|---|---|---|---|---|
| Qt（Core/Gui/Widgets） | 6.12.0（Homebrew） | LGPL-3.0 | 动态框架 | `licenses/LGPL-3.0.txt`、`licenses/GPL-3.0.txt` |
| FFmpeg | 9.0.2 官方源码，最小构建 | LGPL-2.1-or-later | 动态 dylib | `licenses/LGPL-2.1.txt`、`licenses/FFmpeg-LICENSE.md` |
| SoundTouch | 2.4.1（Homebrew） | LGPL-2.1 | 动态 dylib | `licenses/SoundTouch-COPYING.txt` |
| libcurl | 8.23.0（Homebrew） | curl/X11 | 动态 dylib | `licenses/curl.txt` |
| CoreAudio / AudioUnit / Security | macOS SDK | 系统组件 | 系统框架，不随包再分发 | 不适用 |

macOS 的对应源码与 Homebrew 构建定义见 `licenses/SOURCE-OFFER-MAC.md`。
Qt、FFmpeg、SoundTouch 与 libcurl 均以动态库/框架形式随 App 提供，可用兼容实现替换。
CoreAudio、Security 和系统 Qt 运行框架所需系统组件由 macOS 提供。
qrcodegen 沿用原项目的 MIT vendored 源码，见 `licenses/qrcodegen.txt`。

实际随包的 Qt、libcurl 及图像格式运行时依赖许可保存在 `licenses/homebrew/`，包括
OpenSSL、nghttp2/nghttp3/ngtcp2、libpsl、libssh2、zstd、brotli、dbus、glib、pcre2、
harfbuzz、freetype、libpng、double-conversion、md4c、graphite2、ICU、gettext、
jpeg-turbo、libtiff、webp 与 xz。各依赖保留其原有许可，不按项目 MIT 重新授权。
Homebrew libcurl 启用 Apple SecTrust 和系统信任回退；HTTPS 证书校验保持开启，
不需要打包 Homebrew 的 CA 文件路径。
