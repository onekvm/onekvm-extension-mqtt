# MQTT entity contributions v1

The `mqtt` provider owns `extend.mqtt` version 1. Each declaration maps a Home
Assistant entity to one existing public method. The same method may also be
referenced by an `extend.mcp` tool or the plugin's Web UI.

```json
{
  "methods": {"wake": {}},
  "contributions": [{
    "point": "extend.mqtt",
    "id": "wake-lab",
    "version": 1,
    "method": "wake",
    "data": {
      "component": "button",
      "name": "Wake lab computer",
      "arguments": {"device": "lab"}
    }
  }]
}
```

This registers `<source>__wake-lab` as a button. Its command payload is exactly
non-retained `PRESS`; the provider passes the declared `arguments` unchanged.
MQTT messages cannot select an arbitrary method or supply replacement arguments.
The public method must validate arguments and return one JSON value.

| Field in `data` | Contract |
| --- | --- |
| `component` | `button`, `sensor`, or `binary_sensor`. |
| `name` | Required canonical English name, 1–256 UTF-8 bytes. |
| `arguments` | Optional fixed object passed to the method; defaults to `{}`. |
| `state_key` | Required for sensors: a top-level result field using ASCII letters, digits or `_`, at most 63 bytes. |
| `unit_of_measurement` | Optional sensor unit, at most 32 bytes. |
| `device_class` | Optional Home Assistant device class, at most 63 bytes. |

Use `data.i18n` with `default`, `zh`, and `zh-TW` name catalogs for localized
declaration metadata. HA discovery currently publishes the canonical English
name; names, IDs and arguments do not depend on the OneKVM UI language.
For a sensor, the method returns an object containing a non-null scalar at
`state_key`; a binary sensor requires a JSON boolean. Sensors are read at the
configured state interval. Declarations do not support arbitrary Jinja templates
or switches in v1. Methods should complete within 15 seconds; control requests
are serialized and report `busy` while another control request is pending.

Only explicitly allowed plugin IDs are exposed. Discovery and invocation use
Core's managed Unix identity, `extensions.contributions` capability, current
registry and source lifecycle generation. A disabled, removed or upgraded source
cannot be invoked using stale discovery. Generic contribution change notifications
refresh the registry and remove obsolete retained discovery and state topics.
Registry failures retain the previous entity declarations and report them
unavailable; a successful empty registry removes them.

The MQTT integration needs its own saved allowlist; MCP access settings do not
grant MQTT access. The host handles method validation, sandbox and timeout.

The `mqtt-entity-probe` acceptance package contributes a counter sensor and a
button through MQTT, with the same button method also exposed through MCP.
It is excluded from world builds and must be purged after device acceptance.
