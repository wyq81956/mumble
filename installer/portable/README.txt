Mumble_Hoshi 定制版 · Windows x64 便携测试包

请完整解压到可写文件夹，再双击 Mumble_Hoshi.exe。不要直接在压缩包内运行。
首次启动请填写昵称、测试音频并设置发言键。打开「服务器 → 连接」，在收藏中选择「撸撸群语音服务器」。

首次创建数据库时会导入 portable.ini 的服务器预设。修改或删除收藏后，重启不会覆盖你的选择。
使用前可以编辑 portable.ini，保存为 UTF-8。预设不包含密码，也不会自动连接。

退出程序后可移动整个文件夹。Data 内含设置、证书私钥、服务器数据库、日志和个人插件等。
请勿把使用过的 Data 文件夹分享给他人，分发时请使用原始压缩包。
更新时先退出客户端并备份 Data，然后将新版解压到原目录，保留已有 Data。
请从托盘菜单选择「退出」。点击窗口右上角的 × 默认只会隐藏窗口。
游戏内界面组件位于 Overlay 目录，运行时使用系统临时目录中的副本。若有应用尚未释放副本，临时文件可能留到稍后清理。
旧版根目录的 mumble_ol 开头的文件已不再使用。如旧文件仍被占用，可将新版解压到新目录，仅迁移原 Data 文件夹。

频道音效包
在「设置 → 消息」中打开音效包目录。每个音效包使用独立子目录，目录名就是音效包名。
例如默认使用 SoundPacks\Discord\user_join.wav（进入）和 SoundPacks\Discord\user_leave.wav（离开）。
将两个 WAV 文件放好后，点击「刷新」，选择音效包并应用。缺少音频文件时对应提示保持静音。
升级时请保留 Data 和 SoundPacks 目录。

基于 Mumble 的非官方修改版
https://github.com/wyq81956/mumble
https://github.com/mumble-voip/mumble
许可文件见 LICENSE 及 Licenses 目录。
