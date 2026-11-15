# OneKVM MQTT

[简体中文](README.zh-CN.md)

Connect OneKVM to an external MQTT broker and Home Assistant. This plugin runs
independently of MCP and does not install a broker on the device.

Install `onekvm-extension-mqtt`, open its settings, enter the broker address and
port, configure credentials and TLS when needed, then save. An empty broker
address leaves the service idle. TLS verifies the broker certificate and hostname
using the selected CA file; the default is the system CA bundle.

With Home Assistant's MQTT integration configured for the same broker, discovery
adds one OneKVM device with connection status and, when supported, the computer's
power indicator, disk indicator, power button, force-off button and reset button.
Power control can be disabled independently. These buttons operate the connected
computer. State refresh defaults to five seconds and accepts 2–300 seconds.

The client ID is `onekvm-<machine-id>`. Topics use
`<topic-prefix>/<client-id>/`:

| Topic | Payload |
| --- | --- |
| `availability` | Retained `online` / `offline`; last will reports lost connections. |
| `state/power`, `state/disk` | Retained `ON` / `OFF`, when the indicators exist. |
| `command/power-short`, `command/power-long`, `command/reset` | Non-retained `PRESS`; requires power control to be enabled. |
| `result` | Non-retained `ok`, `failed` or `busy` for a control request. |

Command subscriptions use MQTT 5, QoS 0, and reject retained messages, including
live retained publications. Commands are not queued across reconnects; only one
control request runs at a time. The broker must support MQTT 5. Discovery and
states use retained QoS 1 publications. Broker reconnects and Home Assistant's
birth message republish discovery; graceful disable removes published discovery.
After an unexpected disconnect, entities remain discoverable but unavailable.

Other plugins can contribute `extend.mqtt` version 1 entities. Enter their IDs
in **Plugin IDs allowed to contribute entities**, separated by commas, to expose them. The default
allowlist is empty. See [the entity contract](docs/entity-contributions-v1.md).

Check local runtime status with:

```sh
printf '{}\n' | onekvm-extension invoke mqtt status
```

Build through `onekvm-distro`:

```sh
ONEKVM_DEBUG_WORKTREES=onekvm-extension-mqtt \
  make ONEKVM_MACHINE=onekvm-nanokvm build package onekvm-extension-mqtt
```

The initial component is available through the debug-worktree entry point.
Publishing it in a release feed requires adding its published commit to the
component lock. Native broker acceptance tests are in `tests/integration.py`;
select executables with the `MQTT_TEST_*` variables documented in that file.

License: GPL-3.0-only.
