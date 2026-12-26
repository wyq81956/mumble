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

自动更新
客户端不内置任何默认或备用更新地址。更新源只从 Mumble_Hoshi.exe 同级目录的 update.ini 读取，只接受 HTTPS，客户端使用内置公钥验证更新。
update.ini 采用 UTF-8 编码，放在 Mumble_Hoshi.exe 旁，不随公开源码分发，--release 发布包也始终不包含它，以免被更新器白名单拒绝或覆盖接收者已有的设置。普通打包（不加 --release）时，若仓库根目录存在 update.ini，脚本会把它原样放入 ZIP 内 Mumble_Hoshi.exe 同级目录。仓库根目录没有 update.ini 时普通打包照常生成 ZIP 且不包含它，全新解压后自动更新保持停用。带本地 update.ini 打出的 ZIP 含有其中配置的更新地址，只分享给预期接收者。需要公开分享的 ZIP 请在仓库根目录没有 update.ini 的检出中打包。模板如下（BaseUrl 默认为空，需填写后才能启用）。
[Update]
BaseUrl=

BaseUrl 填写更新根地址（末尾保留 /），其下需提供 version.json、version.json.sig 及 releases 目录。
update.ini 缺失、BaseUrl 为空、格式非法或非 HTTPS 时，自动更新功能整体停用（不显示更新菜单、不启动检查计时器、不发起网络请求），仅执行既有的安全暂存目录清理。
若启动后 update.ini 被删除、BaseUrl 被清空或改为与启动时不一致的值，客户端不再发起更新请求；手动检查会提示重新配置并重启客户端。
版本信息中的 forceUpdate 为 true 时仅禁止跳过该版本，不会强制中断正在进行的语音。
更新时会在便携根目录生成临时目录 .hoshi-update-XXXXXX 并运行其中的 HoshiUpdater.exe，Data 和 SoundPacks 会保留。

频道音效包
在「设置 → 消息」中打开音效包目录。每个音效包使用独立子目录，目录名就是音效包名。
例如默认使用 SoundPacks\Discord\user_join.wav（进入）和 SoundPacks\Discord\user_leave.wav（离开）。
将两个 WAV 文件放好后，点击「刷新」，选择音效包并应用。缺少音频文件时对应提示保持静音。
升级时请保留 Data 和 SoundPacks 目录。

基于 Mumble 的非官方修改版
https://github.com/wyq81956/mumble
https://github.com/mumble-voip/mumble
许可文件见 LICENSE 及 Licenses 目录。
