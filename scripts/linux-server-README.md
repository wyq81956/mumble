# Mumble Hoshi Linux 服务端

这是 develop 开发版。构建系统、架构和源码提交见 BUILD.txt。压缩包只包含服务端及配套文件，不包含旧服数据。以下命令以 Ubuntu 26.04 x86_64 为例。

## 部署前检查

1. 在压缩包和校验文件所在目录执行 `sha256sum -c <压缩包文件名>.sha256`，通过后解压到独立版本目录。
2. 核对目标机器的发行版与架构。在解压目录检查 runtime-packages.txt，执行以下命令安装运行库并验证版本。

   ```bash
   sudo apt-get update
   xargs -a runtime-packages.txt sudo apt-get install -y --no-install-recommends
   env -u LD_LIBRARY_PATH -u LD_PRELOAD ldd ./mumble-server
   env -u LD_LIBRARY_PATH -u LD_PRELOAD ./mumble-server --version
   ```

   runtime-libraries.txt 列出二进制直接依赖的库名。若有库缺失，请先解决依赖。其他系统建议在匹配的 Linux 环境中重新构建。

   从 24.04 兼容包切换时，先备份原 systemd drop-in。新进程无需通过 LD_LIBRARY_PATH 加载 /opt/mumble-compat/lib。切换时仅去掉该路径，保留其他设置并执行 `sudo systemctl daemon-reload`。保留旧程序和兼容库以便回退。确认服务实际启动的是新版本目录中的程序，避免误用 /usr/bin 下的发行版程序。

3. 保留旧程序、服务定义、配置、证书和私钥，制作一致的数据库备份并验证可恢复。先在隔离环境用数据库副本试运行。核对配置中的数据库路径或连接信息，确保测试实例不会写入生产库。旧版配置键和启动参数请对照 mumble-server.ini.example 和 `./mumble-server --help`。
4. 使用有数据目录读写权限的普通服务账户，显式指定配置文件。示例命令如下。

   ```bash
   ./mumble-server --foreground --ini /absolute/path/to/mumble-server.ini
   ```

   默认语音服务使用 TCP 和 UDP 64738。若不使用 Ice 管理接口，在配置中写入 `ice=`。妥善保管首次启动日志中的管理凭据。
5. 验证频道、注册用户、权限和语音连接后再安排切换。避免两个实例同时写同一个库。若数据库已升级，回退时一并恢复升级前的数据库与配置。

## 重新构建

在包含构建脚本的源码根目录运行以下命令。首次编译需要网络来获取子模块和项目指定的依赖。

```bash
sudo bash scripts/build-linux-server.sh --install-deps
JOBS=6 bash scripts/build-linux-server.sh ./dist
```
