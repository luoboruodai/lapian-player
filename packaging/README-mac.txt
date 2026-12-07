拉片软件 Lapian — macOS 安装与使用 / Installation & Use
====================================================

中文
----
1. 双击 PKG 并按安装器提示完成安装，也可打开 DMG，将 Lapian.app 拖到“应用程序”。ZIP 用户可解压到任意可写位置。
2. 本包仅支持 Apple Silicon（arm64）。未提供 Intel / Universal Binary。
3. 当前包为 ad-hoc 签名，未经过 Apple 公证。首次运行若出现 Gatekeeper 提示，
   请确认下载来源和 SHA256SUMS 后，在 Finder 中右键 Lapian.app → 打开。
   不要关闭系统完整安全性设置。
4. 打开本地视频：Cmd+O（界面也显示 Ctrl+O）；B 站在线：Cmd/Ctrl+U。
   Space 播放/暂停；PgUp/PgDn 逐帧；I/O 设置 A/B；L 循环；S 截图。
   播放栏剪刀按钮可按低／中／高灵敏度检测硬切与 MG 转场；单击镜头跳转，
   双击设为 A/B 工作区。F 或双击画面进入纯视频全屏，Esc／F／再次双击退出。
   在标记或截图页按住鼠标左键拖框，右键选中项进行批量操作。标记可复制帧号
   或删除，截图可打开所在文件夹或永久清理。软件创建的空截图文件夹会自动移除。
5. 标记和备注默认写在视频旁的 <视频名>.lapian.json；不可写时回退到
   ~/Library/Application Support/拉片软件/marks。
6. 在线缓存位于 ~/Library/Caches/拉片软件/cache，可在设置中修改或清空。
7. SESSDATA 保存在 macOS 钥匙串，标记文件不含明文；只向 api.bilibili.com 发送。
8. 删除 App 不会自动删除设置、标记、截图或缓存。请按需手动清理上述目录。

English
-------
1. Open the PKG in Installer, or open the DMG and drag Lapian.app to Applications. The ZIP can be extracted
   anywhere writable.
2. This build supports Apple Silicon (arm64) only. No Intel / Universal build
   is included.
3. The app is ad-hoc signed and is not notarized by Apple. If Gatekeeper warns
   you, verify the source and SHA256SUMS, then right-click Lapian.app in Finder
   and choose Open. Do not disable system-wide security protections.
4. Open a local video with Cmd+O (the UI also shows Ctrl+O), or a Bilibili URL
   with Cmd/Ctrl+U. Space: play/pause. PgUp/PgDn: frame step. I/O: A/B range.
   L: loop. S: source-resolution PNG snapshot. The scissors button detects hard
   cuts and motion-graphics transitions at three sensitivity levels. Click a shot
   to jump, or double-click to set an A/B range. F or double-click enters video-only
   fullscreen; Esc, F or another double-click returns to the workspace.
   Drag to select marks or snapshots, then right-click the selection. Copy frame
   numbers or delete marks. Open a snapshot folder or permanently delete the
   selected PNGs. Empty folders created by this build are removed automatically.
5. Marks and notes are stored next to the video as <video>.lapian.json, with
   fallback to ~/Library/Application Support/拉片软件/marks when read-only.
6. Online cache lives in ~/Library/Caches/拉片软件/cache and can be changed or
   cleared in Settings.
7. SESSDATA is stored in the macOS Keychain, never as plaintext in the marker
   file, and is sent only to api.bilibili.com.
8. Deleting the app does not delete settings, marks, snapshots or cache.
   Remove those directories manually only if you no longer need them.

拖入本地视频即可打开。支持 MP4、MOV、MKV、WebM、AVI、TS、MXF 等容器，AV1 视频可在本机软件解码。
Drop a local video to open it. The player includes AV1 software decoding alongside support for MP4, MOV, MKV, WebM, AVI, TS and MXF.

按 I 设入点，按 O 设出点，点播放栏标记与截图之间的「导出片段」保存 MP4。首尾两帧均计入片段；在线影片需等音视频缓存及索引完成。
Press I and O to set the first and last frame, then use Export Clip between Mark and Snapshot to save an MP4.

打开影片后点顶栏「报告」（⌘⇧E）。报告可独立移动。回到播放器添加标记或截图后，点报告里的「刷新」即可更新参考画面。
报告会在本机用 FFmpeg 逐帧测量亮度、饱和度和画面变化，并检查字体样张；PDF 附有全片色彩与节奏图。
在报告顶栏点「AI 起草」，选择 DeepSeek、OpenAI、阿里云百炼、Kimi、Gemini 或自定义兼容接口。输入该服务的 API Key，连接后在模型列表中选择要用于起草的模型。
各服务商共用按影片先后顺序写作的要求，时间码放在图注，末章综合全片的色彩、运动、剪辑、字体与设计意图。
首次连接成功后，播放器会把手动输入的密钥保存在 macOS 钥匙串。以后打开报告可直接使用。在模型设置里选择服务商后可以单独清除它的配置。自定义接口按地址分别保存。
默认「整片逐帧」按播放顺序把所有帧缩成分格图，另外提交全部标记和截图。每批次向所选服务请求一次观察，全部成功后再汇总；窗口显示服务已确认的帧数。也可选择关键帧取样。支持视频的模型另可发送含音轨的 1080p 小样。
Open Report (⌘⇧E) to write alongside playback. Drafting defaults to consecutive frame sheets plus all marks and snapshots. It sends batches to the selected provider, then requests a synthesis. Keyframe sampling and supported whole-film proxies are optional. PDF export works offline.

本地构建 / Local build  0.3.0
发行版本 / Release  https://github.com/luoboruodai/lapian-player/releases/tag/v0.3.0
Upstream / 原作者: https://github.com/HappinessJo/lapian-player
License: MIT plus third-party licenses in Contents/Resources/licenses.
