# Mumble_Hoshi Windows x64 便携版更新部署手册

交付给 Ubuntu 26.04 部署负责人。只发布静态文件。保留现有语音服务、数据库、证书和 64738 端口，不需要重启 Mumble 服务端。客户端无需访问 GitHub。

本次交接压缩包中，`update-v1.2.0/` 的内容放入 `/srv/hoshi-updates/sets/1.2.0/`，同级 `HoshiUpdatePublic.pem` 放到 `/etc/hoshi-updates/public.pem`。核对下文公钥指纹后再发布。不要将整个交接包放在网页可下载目录，也不要把外层交接包发给普通用户。

## 1. 发布约定

客户端不内置任何默认或备用更新地址，只从便携目录的 `update.ini` 读取更新根地址。下文使用占位地址 `https://updates.example.invalid/mumble/windows-x64/`（`.invalid` 为保留无效域名，不会解析到真实主机），部署时必须整体替换为实际域名。客户端从该地址请求以下三个文件。示例为首个支持自更新的版本。

| 相对路径 | 内容 |
| --- | --- |
| `version.json` | UTF-8 无 BOM 清单，含版本、ZIP 相对路径、字节数、SHA-256、更新说明及跳过策略 |
| `version.json.sig` | 对清单原始字节生成的 Ed25519 二进制签名，64 字节 |
| `releases/Mumble_Hoshi_Portable_x64_v1.2.0.zip` | 完整便携包，内部目录名保持不变 |

版本号为三段数字。每次公开发行必须递增版本号，已发布的 ZIP 路径不可复用。不要编辑、格式化或转换清单换行符，不要重新压缩 ZIP。**只上传这三类文件**。签名私钥留在开发机，单独做加密离线备份，不能上传、提交或发给部署人员。HTTPS 证书和更新签名使用不同的密钥。

旧版 v1.1.0 及更早版本需要手动更新一次。请用户从托盘退出，备份 Data 和自定义音效，将新版覆盖解压至同一目录，保留 Data、Themes、个人插件、自定义音效和本地配置。新版本启动后再使用自动更新。请不要向用户索取 Data。

`update.ini` 由部署者或用户放在便携目录（`Mumble_Hoshi.exe` 旁），采用 UTF-8 编码，不随公开源码分发。`--release` 签名发布模式始终不把它打进 ZIP，因为已部署更新器的解压白名单拒绝该文件，发布包也不能覆盖接收者已有的 `update.ini` 设置。普通打包（省略 `--release`）时，若仓库根目录存在 `update.ini`，脚本会把它逐字节原样放入 ZIP 内 `Mumble_Hoshi.exe` 同级目录。仓库根目录没有 `update.ini` 时普通打包照常生成 ZIP 且不包含它，全新安装解压后自动更新保持停用。带本地 `update.ini` 打出的 ZIP 含有其中配置的更新地址，只分享给预期接收者。需要公开分享的 ZIP 请在仓库根目录没有 `update.ini` 的检出中打包。`.gitignore` 已忽略 `update.ini` 与本地签名私钥 `update-ed25519.pem`，请勿强行提交。公开源码与 `--release` 发布 ZIP 中都不包含任何内置更新地址。更换地址不会更换验签公钥。配置模板如下（分发前由部署者填入真实地址）：

```ini
[Update]
BaseUrl=https://updates.example.invalid/mumble/windows-x64/
```

`update.ini` 缺失、`BaseUrl` 为空、格式非法或非 HTTPS 时，`start()` 只执行既有安全暂存目录清理，不创建 `QNetworkAccessManager`、不注册更新菜单、不启动任何计时器。启动后若 `update.ini` 被删除、`BaseUrl` 被清空或改为与启动时不一致的值，客户端不再发起更新请求；此时手动检查（或开始下载）会提示配置更新地址并重启客户端。

## 2. 准备站点

1. 确认域名归属、DNS 和当前反向代理。A 记录指向可供用户直接访问的服务器，仅在 IPv6 可用时设置 AAAA。放行 HTTPS 443，按现有证书管理方案申请包含该域名的可信证书，设置自动续期。若使用 HTTP-01 还需允许 80 端口的验证请求。
2. 复用已有 Web 服务。使用 Nginx 时，以下片段放进对应域名现有的 HTTPS server 块。若新建站点，按 [Nginx HTTPS 文档](https://nginx.org/en/docs/http/configuring_https_servers.html) 配置 listen 443 ssl、server_name、证书链和私钥。避免重复监听或覆盖现有路由。不要暴露 SSH 密钥或其他站点目录。
3. 建立 `/srv/hoshi-updates`，由部署用户写入，Web 服务只读。下文命令在有权限的部署 shell 中执行。每次上传到新的私有暂存目录，如 `/srv/hoshi-updates/sets/1.2.0`，保留子目录 releases。目录 755、公开文件 644，禁止目录列表。将验签公钥单独放在站点外 `/etc/hoshi-updates/public.pem`，仅管理员可写。

```nginx
location = /mumble/windows-x64/version.json {
    alias /srv/hoshi-updates/current/version.json;
    default_type application/json;
    add_header Cache-Control "no-store" always;
}
location = /mumble/windows-x64/version.json.sig {
    alias /srv/hoshi-updates/current/version.json.sig;
    default_type application/octet-stream;
    add_header Cache-Control "no-store" always;
}
location ^~ /mumble/windows-x64/releases/ {
    alias /srv/hoshi-updates/releases/;
    autoindex off;
    default_type application/zip;
    add_header Cache-Control "public, max-age=86400, immutable";
    # 与语音服务共享带宽时，可按实际出口设置单连接限速
    # limit_rate 1m;
}
```

确认现有站点的安全响应头在这些 location 中仍有效，注意 [add_header 的继承规则](https://nginx.org/en/docs/http/ngx_http_headers_module.html)。禁止对三个请求做登录跳转、验证码、人机验证、重定向或 HTML 错误页伪装。代理或 CDN 对清单和签名一律绕过缓存。用 `sudo nginx -t && sudo systemctl reload nginx` 检查并平滑重载。后续只换文件无需重载。

## 3. 验签与发布

从开发者可信渠道取得公钥 `src/mumble/HoshiUpdatePublic.pem`，核对 DER 格式公钥 SHA-256 为 `c4a82090a05d09219430e096f3fa2474dc629b4cb975507e1666de31f802d710`。不要用待验证下载站提供的公钥作为信任依据。需要 Bash、OpenSSL 3、jq、unzip、curl 和 GNU coreutils。以下操作假定已上传到新目录，且同一时间只有一个发布任务。

```bash
set -euo pipefail
base=/srv/hoshi-updates
ver=1.2.0
pub=/etc/hoshi-updates/public.pem
cd "$base/sets/$ver"
test "$(openssl pkey -pubin -in "$pub" -outform DER | sha256sum | cut -d' ' -f1)" = c4a82090a05d09219430e096f3fa2474dc629b4cb975507e1666de31f802d710
openssl pkeyutl -verify -pubin -inkey "$pub" -rawin -in version.json -sigfile version.json.sig
zip="releases/Mumble_Hoshi_Portable_x64_v$ver.zip"
jq -e --arg v "$ver" --arg f "$zip" '.version==$v and .file==$f' version.json
test "$(stat -c %s "$zip")" = "$(jq -r .size version.json)"
printf '%s  %s\n' "$(jq -r .sha256 version.json)" "$zip" | sha256sum -c -
unzip -tq "$zip"
mkdir -p "$base/releases"
test ! -e "$base/$zip"
install -m 644 "$zip" "$base/$zip.part"
mv -T "$base/$zip.part" "$base/$zip"
ln -s "sets/$ver" "$base/current.$ver.new"
mv -Tf "$base/current.$ver.new" "$base/current"
```

先让版本 ZIP 可下载，再原子切换清单与签名所在目录，保留旧 ZIP 供正在下载的用户使用。跨切换瞬间的两次请求可能拿到不同版本的清单和签名，客户端将拒绝安装，重新检查即可。若站点禁用了符号链接，先在受控目录验证配置，避免放宽全站限制。

## 4. 从用户网络验收

在有可信公钥的另一台机器上，使用新建临时目录验证实际返回的内容。不要跳过证书校验。

```bash
set -euo pipefail
# 执行前必须替换为实际部署的 HTTPS 地址；example.invalid 不会解析，不可直接运行
url=https://updates.example.invalid/mumble/windows-x64
pub=/etc/hoshi-updates/public.pem
cd "$(mktemp -d)"
for name in version.json version.json.sig; do
    test "$(curl -fsS -w '%{http_code}' -o "$name" "$url/$name")" = 200
done
openssl pkeyutl -verify -pubin -inkey "$pub" -rawin -in version.json -sigfile version.json.sig
file=$(jq -r .file version.json)
test "$(curl -fsS -w '%{http_code}' -o client.zip "$url/$file")" = 200
test "$(stat -c %s client.zip)" = "$(jq -r .size version.json)"
printf '%s  client.zip\n' "$(jq -r .sha256 version.json)" | sha256sum -c -
unzip -tq client.zip
```

用单独解压的测试客户端手动检查。同版本应提示已是最新。下一次发布时，在旧测试副本中验证新版说明、取消下载、下载后重启、标题栏版本、服务器收藏与音频设置。不要用真实用户的唯一安装副本做故障演练。

仅在启动时读到有效 `update.ini` 时，客户端才会启用自动更新并在「帮助」中显示更新菜单：启动流程结束约 30 秒后检查一次，此后每 6 小时检查。用户可在「帮助」中手动检查或关闭自动检查。自动检查失败只记日志，手动检查显示原因。选择下载后仍可通话，下载完成后再确认重启。此时选「稍后」会清理暂存，下次需重新下载。更新过程中不要手动打开第二个客户端。保持安装目录可写，并为下载、解压和备份预留空间。

## 5. 故障与撤回

- 检查 DNS、HTTPS 证书链、系统时间、HTTP 200、代理缓存、文件路径大小写和站点权限。签名错误要检查文件是否来自同一批次，切勿绕过验签。OpenSSL 命令参考 [pkeyutl 文档](https://docs.openssl.org/3.5/man1/openssl-pkeyutl/)。
- 替换文件或启动新进程失败时，更新器会尝试回滚。若提示回滚不完整，保留客户端目录中的 `.hoshi-update-XXXXXX/updater.log` 和 `backup-*` 目录，退出相关进程后核对备份再恢复。断电、强制终止更新器、新进程已启动后崩溃等情况不保证自动恢复，必要时手动覆盖完整便携包并保留个人数据。
- 发现坏版本时，将 current 原子切回前一份已验签且仍有 ZIP 的目录，或暂时停止提供清单。已经升级的用户不会自动降级，修复后用更高版本重新签发。若签名私钥泄露，立即停发并通过可信渠道手动分发内置新公钥的客户端。
- 部署回报应包括公网地址、版本、ZIP 大小及 SHA-256、签名验证结果、客户端验收结果和回退目录，勿回传私钥或用户资料。

## 附录 · 开发机打包

本节只在 Windows 开发机执行。先更新 `src/mumble/HoshiClientVersion.h`，重新构建客户端和 HoshiUpdater。每次发行前核对 Git 提交、测试结果、版本号和变更说明。在工作区外层目录运行以下 PowerShell 命令，后续版本替换输出目录及更新说明。

```powershell
cmd.exe /d /c "build-mumble.cmd test"
if ($LASTEXITCODE -ne 0) { throw 'Build or tests failed' }
python -B mumble/scripts/package-portable.py --release --output-dir dist/update-v1.2.0 --changelog "新增便携版自动更新和手动检查更新" --changelog "支持签名校验和更新失败回滚"
if ($LASTEXITCODE -ne 0) { throw 'Packaging failed' }
```

签名模式默认使用 `%USERPROFILE%\.hoshi-release\update-ed25519.pem` 和 Git for Windows 附带的 OpenSSL。可通过 `--signing-key` 和 `--openssl` 指定路径。脚本会用客户端内置公钥对应的 PEM 文件复验签名。默认允许跳过版本，`--force-update` 只禁用跳过，用户仍可稍后更新。普通打包省略 `--release` 只生成 ZIP，并会按第 1 节规则自动附带仓库根目录已有的 `update.ini`。单独的 ZIP 不能充当服务器更新清单。

将输出目录中的三个发布文件按原有层级交给部署人。部署人另需可信公钥和本文档。请用二进制传输，避免工具自动转换 JSON 的换行符。不要发送整个工作区，也不要将开发机密钥放到 Web 目录。
