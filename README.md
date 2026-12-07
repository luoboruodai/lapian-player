<p align="center"><a href="README.en.md">English</a>　｜　简体中文</p>

<h1 align="center">拉片软件</h1>

<p align="center">逐帧看清一个转场，把选中的镜头导成片段，把观察写成带图的拉片报告。</p>
<p align="center"><a href="#下载安装"><b>下载 0.3.0</b></a>　 <a href="#从第一帧到第一份报告">快速开始</a>　 <a href="https://github.com/luoboruodai/lapian-player/releases/tag/v0.3.0">版本说明</a></p>

![拉片软件的实际工作台，自制动态样片暂停在第 48 帧，时间轴上选中了入点和出点](docs/screenshots/workspace-0.2.webp)

## 下载安装

| 平台 | 安装包 | 使用方式 |
| --- | --- | --- |
| Windows 10/11 x64 | [下载 Windows 安装器](https://github.com/luoboruodai/lapian-player/releases/download/v0.3.0/Lapian-0.3.0-setup.exe) | 双击 EXE，安装到当前用户。也可使用[便携 ZIP](https://github.com/luoboruodai/lapian-player/releases/download/v0.3.0/Lapian-0.3.0-portable.zip)。 |
| macOS 26 或更新版本，Apple Silicon | [下载 Mac 安装器](https://github.com/luoboruodai/lapian-player/releases/download/v0.3.0/Lapian-0.3.0-macos-arm64.pkg) | 双击 PKG，按提示安装。喜欢拖放安装的用户可选 [DMG](https://github.com/luoboruodai/lapian-player/releases/download/v0.3.0/Lapian-0.3.0-macos-arm64.dmg)。 |

[附件 SHA-256 校验值](https://github.com/luoboruodai/lapian-player/releases/download/v0.3.0/SHA256SUMS.txt)。Windows 安装器未签名。Mac 应用使用本地签名，安装包未经 Apple 公证。系统询问来源时，请核对发布地址和校验值。

## 从第一帧到第一份报告

1. **打开素材。** 把视频拖入窗口，或点「打开」。审阅 B 站视频时，点「在线」并输入 BV 号或链接。
2. **找到剪辑点。** 按空格播放或暂停，用 PgUp / PgDn 逐帧查看。波形和时间码可以帮助对准画面变化与声音重拍。
3. **自动分割镜头。** 点击播放栏的剪刀按钮，按低／中／高灵敏度检测硬切与 MG 转场。单击镜头跳转，双击设为 A/B 工作区，也可批量添加标记或导出当前镜头。
4. **带走镜头。** 在第一帧按 I，在最后一帧按 O。按 L 循环比较，或点击播放栏里标记与截图之间的「导出片段」保存 MP4。入点和出点都包含在内。
5. **整理观察。** 在关键位置添加标记、备注或 PNG 截图。打开顶栏「报告」，编辑正文，导出的 PDF 会将对应画面和时间码排在分析旁边。

按 F 或双击画面进入纯视频全屏，软件面板会全部隐藏；按 Esc、F 或再次双击退出。

## 拉片报告

报告工作台把参考画面、影片资料和正文放在同一个窗口。全片测量给出剪辑节奏曲线、亮度波形、RGB 分量和色度分布。可以对照局部镜头解释色彩与运动，再回到全片判断字体、版式和动态设计。

![正式版报告工作台，显示动态样片、参考画面和正文编辑区](docs/screenshots/report-0.2.webp)

**AI 起草可选。** 选择 OpenAI、DeepSeek、Kimi、Google Gemini、阿里云百炼或自定义兼容接口，输入自己的 API Key，连接后选择模型。开始起草时会向所选服务发送报告资料及所选画面，费用和额度由该服务决定。单独播放、导出片段、手写报告和导出 PDF 均可离线完成。[隐私与凭据存储](packaging/PRIVACY.txt)

## 从源码构建

macOS 安装 Homebrew 依赖后，在项目根目录运行：

```sh
brew install cmake ninja qt sound-touch curl dav1d pkgconf python
./scripts/build-macos.sh
./scripts/package-macos.sh
```

Windows 使用 Visual Studio 2022、Qt 6.8.3 和 Inno Setup 6。GitHub Actions 的 Windows 构建流程包含 FFmpeg、dav1d、SoundTouch 的准备、CTest、打包和安装后测试。[Windows 构建流程](.github/workflows/build.yml)　[依赖和版本](docs/deps.md)

## 署名与许可

拉片软件源于 [HappinessJo/lapian-player](https://github.com/HappinessJo/lapian-player)。原作者为 **HappinessJo**。本仓库是独立维护的 Fork，在原有逐帧播放器上增添了 macOS 适配、新工作台、视频片段导出与图文报告。使用本发行版遇到问题，请在[本仓库反馈](https://github.com/luoboruodai/lapian-player/issues)。

项目采用 [MIT 许可](LICENSE)。Qt、FFmpeg、SoundTouch 等组件保留[各自的许可](licenses/THIRD-PARTY-NOTICES.md)。
