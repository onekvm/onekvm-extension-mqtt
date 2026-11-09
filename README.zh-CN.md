# OneKVM MQTT

[English](README.md)

连接外部 MQTT Broker，让 Home Assistant 查看 OneKVM 状态并执行设备支持的
ATX 操作。MQTT 插件可独立于 MCP 启用，设备上不安装 Broker。

安装 `onekvm-extension-mqtt`，打开插件设置，填写 Broker 地址、端口，并按需
配置用户名、密码和 TLS，保存即可。Broker 地址留空时服务等待配置。TLS 使用
所选 CA 证书文件校验证书和主机名，默认使用系统 CA 证书集。

Home Assistant 的 MQTT 集成连接同一个 Broker 后，会自动发现一个 OneKVM
设备。实体包括连接状态，以及设备支持的电源灯、硬盘灯、电源短按、强制关机
和重启。ATX 按钮操作的是被控计算机，可在设置中关闭 ATX 控制。
状态默认每 5 秒刷新，可设为 2–300 秒。

客户端 ID 为 `onekvm-<machine-id>`，主题位于
`<主题前缀>/<客户端ID>/`：

| 主题 | 内容 |
| --- | --- |
| `availability` | 保留的 `online` / `offline`；连接意外断开时通过遗嘱报告离线。 |
| `state/power`、`state/disk` | 设备提供对应指示灯时发布保留的 `ON` / `OFF`。 |
| `command/power-short`、`command/power-long`、`command/reset` | 非保留的 `PRESS`；须启用 ATX 控制。 |
| `result` | 非保留的 `ok`、`failed` 或 `busy`，表示控制请求的结果。 |

Broker 须支持 MQTT 5。命令订阅使用 QoS 0，拒绝保留消息，包括连接期间新发布
的保留命令。重连不补发命令，同一时间只执行一个控制请求。发现配置和状态
使用保留的 QoS 1 消息。Broker 重连或 Home Assistant 启动后重新发布发现配置；
正常停用会删除发现配置，意外断线则保留实体并显示不可用。

其他插件可以声明 `extend.mqtt` v1 实体。在“允许提供实体的插件 ID”中填写其 ID，
用逗号分隔后保存即可接入，默认不接入其他插件实体。
格式见[实体贡献协议](docs/entity-contributions-v1.md)。

查看本地连接状态：

```sh
printf '{}\n' | onekvm-extension invoke mqtt status
```

在 `onekvm-distro` 中调试打包：

```sh
ONEKVM_DEBUG_WORKTREES=onekvm-extension-mqtt \
  make ONEKVM_MACHINE=onekvm-nanokvm build package onekvm-extension-mqtt
```

首版通过调试工作树入口构建。进入正式软件源时，需将已发布提交加入组件锁。
原生 Broker 验收脚本为 `tests/integration.py`，可用其中注明的 `MQTT_TEST_*`
环境变量指定测试程序。

许可证：GPL-3.0-only。
