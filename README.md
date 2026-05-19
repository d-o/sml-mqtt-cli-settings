# sml-mqtt-cli-settings — Zephyr Settings bridge for sml-mqtt-cli

[![Tests](https://github.com/d-o/sml-mqtt-cli-settings/actions/workflows/tests.yml/badge.svg)](https://github.com/d-o/sml-mqtt-cli-settings/actions/workflows/tests.yml)
[![License](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
[![Zephyr](https://img.shields.io/badge/zephyr-4.3+-blue)](https://zephyrproject.org)
[![C++](https://img.shields.io/badge/c%2B%2B-17-blue)](https://isocpp.org)

Companion Zephyr module that exposes the configuration, persistent
subscriptions, and live state of an `sml_mqtt_cli::mqtt_client` through
the Zephyr Settings API.

## Status

90 / 90 tests pass on `qemu_riscv32` (CI, `SETTINGS_NONE` backend).
ESP32-S3 build with NVS-backed settings compiles green in CI; hardware
runtime smoke is operator-driven (see [Hardware](#hardware)).

## Why this module

The MQTT client lib is intentionally configuration-free at build time:
broker host, port, TLS posture, client ID, keep-alive, and subscriptions
are all set by the application. That works well, but most applications
end up writing the same plumbing — pull values out of NVS, hand them to
the client, store an "enabled" flag somewhere, persist subscriptions
across reboots, expose runtime introspection so an operator can see
*what is this device connected to right now*.

This module is that plumbing, wired through Zephyr's Settings API so it
plays nicely with the existing shell, OTA, and NVS infrastructure.

- **Introspect.** `settings_runtime_get("mqtt/info/version")`,
  `mqtt/info/qos1`, `mqtt/state/conn` and friends are usable from
  application code, the Zephyr shell, or any MCU-mgmt transport that
  routes through the Settings subsystem.
- **Mutate.** Set `mqtt/cfg/host`, `mqtt/cfg/port`, persistent
  subscriptions, etc. either via the public C/C++ setters or via
  `settings_runtime_set` / `settings_save_one`.
- **Stage and commit.** Writes stage into an in-memory shadow. A
  reload-policy callback decides what happens when the app commits:
  apply on next boot (default), hot-reload now, or reject the batch.

## Quick start

Two flavours: passive (the app drives the client lifecycle, settings
just hand back values) or managed (one call brings the client up).

### Passive

```cpp
#include <sml-mqtt-cli.hpp>
#include <sml-mqtt-cli-settings.hpp>

sml_mqtt_cli::mqtt_client   client;
sml_mqtt_cli::mqtt_settings settings;

int app_main() {
    settings_subsys_init();
    settings_load();              // pulls cfg + subs into the shadow
    settings.bind(&client);       // mqtt/state/conn now reports the live SM state

    client.init(settings.client_id());
    int rc = client.connect(settings.host(), settings.port(), settings.use_tls());
    if (rc) return rc;

    sml_mqtt_cli::mqtt_settings::subscription_view subs[8];
    size_t n = settings.subscriptions(subs, ARRAY_SIZE(subs));
    for (size_t i = 0; i < n; i++) {
        client.subscribe(subs[i].topic, (enum mqtt_qos)subs[i].qos);
    }
    /* app drives client.live() / client.input() loop from here */
}
```

### Managed (requires `CONFIG_SML_MQTT_CLI_SETTINGS_MANAGED=y`)

```cpp
sml_mqtt_cli::mqtt_client          client;
sml_mqtt_cli::mqtt_settings_managed mgr;

int app_main() {
    settings_subsys_init();
    mgr.init(&client);
    mgr.run();   // load -> if enabled and host set: init + connect + resubscribe
    /* app still drives client.live() / client.input() from here */
}
```

The managed helper only auto-connects when `mqtt/cfg/enabled=true`. Set
it via `settings.set_enabled(true)` or from the shell. The client lifecycle
loop after bring-up stays the application's responsibility — this module
configures, it doesn't pump.

## Settings tree

Root namespace: `mqtt/`. Every key is reachable from the Zephyr settings
shell once `CONFIG_SETTINGS_SHELL=y`:

```
settings get mqtt/info/version
settings get mqtt/state/conn
settings set mqtt/cfg/host "broker.example.com"
settings save              # persists shadow via h_export to whichever backend is configured
```

### Writable — `mqtt/cfg/*`

| Key | Type | Notes |
|---|---|---|
| `mqtt/cfg/host` | string | Broker FQDN / IP |
| `mqtt/cfg/port` | uint16 | |
| `mqtt/cfg/use_tls` | bool | |
| `mqtt/cfg/client_id` | string | |
| `mqtt/cfg/keepalive_sec` | uint16 | Default `CONFIG_SML_MQTT_CLI_KEEPALIVE_SEC` |
| `mqtt/cfg/enabled` | bool | Only consulted by managed mode |

### Writable — `mqtt/subs/<i>/*`

Indexed `0 .. CONFIG_SML_MQTT_CLI_SETTINGS_MAX_PERSIST_SUBS-1`. A slot
is occupied iff its topic is non-empty. The C++ API exposes
`add_subscription(topic, qos)` / `remove_subscription(topic)` /
`subscriptions(view*, cap)`; direct slot-index writes via
`settings_runtime_set` work too.

A saved subscription whose QoS level is disabled by the build's Kconfig
(e.g. `qos=1` saved into a `CONFIG_SML_MQTT_CLI_QOS1=n` build) is
dropped at commit time with a warning. Order-independent versus whether
the topic or qos arrives first during `settings_load`.

### Read-only — `mqtt/info/*`

Always available via `settings_runtime_get`. Never persisted.

| Key | Returns |
|---|---|
| `mqtt/info/version` | Module version string |
| `mqtt/info/qos1`, `mqtt/info/qos2` | `"1"` / `"0"` reflecting Kconfig |
| `mqtt/info/tls` | `"1"` / `"0"` reflecting `CONFIG_MQTT_LIB_TLS` |
| `mqtt/info/rx_buf`, `mqtt/info/tx_buf` | Buffer sizes as decimal |
| `mqtt/info/max_subs` | `CONFIG_SML_MQTT_CLI_MAX_SUBSCRIPTIONS` |

### Read-only — `mqtt/state/conn`

Maps the bound client's state machine to one of:
- `"disconnected"`
- `"connected"`
- `"busy"` (publishing / receiving / subscribing — any composite sub-SM)
- `"unbound"` (no client bound)

### System — `mqtt/sys/*`

| Key | Type | Behaviour |
|---|---|---|
| `mqtt/sys/schema` | uint16 | Forward-compat guard. Newer-than-supported schemas cause commit to fail with `-ERANGE` and reset the shadow to compile-time defaults. Always exported at the current build's version. |
| `mqtt/sys/reload` | uint32 | Writing the cookie `0xA5A5A5A5` arms a force-reload that the next commit honours regardless of policy. Never persisted. |

## Reload pipeline

```
set_*() / h_set
    │
    ├─ snapshot shadow if currently clean (cfg + subs)
    ├─ apply write
    └─ dirty_mask |= bit

settings_commit()                 (also fires automatically after settings_load)
    │
    ├─ schema check  →  -ERANGE and reset to defaults if newer than build
    ├─ subs QoS-disabled guard  →  drops slots whose QoS is unbuilt
    ├─ no dirty + no force flag  →  return 0
    ├─ force flag set            →  HOT_RELOAD (bypass policy)
    ├─ no policy installed       →  APPLY_NEXT_BOOT
    └─ policy(mask, ctx)         →  returned action
          ├─ APPLY_NEXT_BOOT  →  clear dirty, keep shadow
          ├─ REJECT           →  cfg = snapshot, subs rollback, return -EPERM
          └─ HOT_RELOAD       →  sml_mqtt_settings_apply_hot_reload(mask)
```

A bound application can:

- **Install a callback.** `mqtt_settings::set_reload_policy(fn, ctx)`.
  The callback receives the dirty mask (which fields changed) and
  returns one of `SML_MQTT_APPLY_NEXT_BOOT`, `SML_MQTT_HOT_RELOAD`,
  `SML_MQTT_REJECT`.
- **Trigger reload from anywhere.** Either call
  `mqtt_settings::trigger_reload()` or write the cookie to
  `mqtt/sys/reload` from the settings shell. Both bypass the policy.
- **Opt into automatic disconnect/reconnect.** Set
  `CONFIG_SML_MQTT_CLI_SETTINGS_AUTO_HOT_RELOAD=y` and the `HOT_RELOAD`
  decision drives the bound client through `disconnect → init (if
  client_id or use_tls changed) → connect → resubscribe`. With the
  default `n`, the policy still fires and the shadow still updates but
  no network operations are performed; the app decides what to do.

## API surface

C and C++ have parity. The public C ABI is verified by a pure-C
translation unit in the test suite.

C++ (the canonical shape):

```cpp
class mqtt_settings {
    int bind(mqtt_client *);

    // getters
    const char *host(), *client_id();
    uint16_t    port(), keepalive_sec();
    bool        use_tls(), enabled();

    // setters
    int set_host(const char *), set_client_id(const char *);
    int set_port(uint16_t), set_keepalive_sec(uint16_t);
    int set_use_tls(bool), set_enabled(bool);

    // reload pipeline
    void set_reload_policy(int (*fn)(uint32_t, void *), void *ctx);
    uint32_t dirty_mask();
    int commit();
    int trigger_reload();

    // subscriptions
    size_t subscriptions(subscription_view *out, size_t cap);
    int add_subscription(const char *topic, uint8_t qos);
    int remove_subscription(const char *topic);
};

class mqtt_settings_managed {
    int init(mqtt_client *);
    int run();
};
```

Matching C: every method has an `sml_mqtt_settings_*` C function in the
public header.

## Kconfig

| Option | Default | What it does |
|---|---|---|
| `CONFIG_LIB_SML_MQTT_CLI_SETTINGS` | n | Enable the module |
| `CONFIG_SML_MQTT_CLI_SETTINGS_LOG_LEVEL` | per project | Dial logs from this module independently of the lib's `CONFIG_MQTT_LOG_LEVEL` |
| `CONFIG_SML_MQTT_CLI_SETTINGS_MAX_HOST_LEN` | 256 | Host shadow buffer size |
| `CONFIG_SML_MQTT_CLI_SETTINGS_PERSISTENT_SUBS` | y | Compile in the persistent subs feature |
| `CONFIG_SML_MQTT_CLI_SETTINGS_MAX_PERSIST_SUBS` | 4 | Number of sub slots |
| `CONFIG_SML_MQTT_CLI_SETTINGS_RUNTIME_STATE` | y | Expose `mqtt/state/conn` |
| `CONFIG_SML_MQTT_CLI_SETTINGS_BUILD_INFO` | y | Expose `mqtt/info/*` |
| `CONFIG_SML_MQTT_CLI_SETTINGS_RELOAD_COOKIE` | y | Honour `mqtt/sys/reload` writes |
| `CONFIG_SML_MQTT_CLI_SETTINGS_AUTO_HOT_RELOAD` | n | Drive disconnect/reconnect from the policy's `HOT_RELOAD` decision |
| `CONFIG_SML_MQTT_CLI_SETTINGS_MANAGED` | n | Compile in the managed-mode helper |

Each sub-feature gates its own code and shadow storage at compile time —
disable everything except `LIB_SML_MQTT_CLI_SETTINGS` and you get a
bare-minimum cfg handler.

## Resource use

Figures are from `west build -t ram_report` / `rom_report` on the
`libraries.sml_mqtt_cli_settings.hw_nvs` test image built for
`esp32s3_devkitc/esp32s3/procpu` with `CONFIG_SETTINGS_NVS=y` and all
sub-features on at their Kconfig defaults.

### Flash

| Translation unit | Flash (B) |
|---|---|
| `mqtt_settings.cpp` (handler + pipeline) | 2,156 |
| `mqtt_settings_subs.cpp` (persistent subs) | 897 |
| `mqtt_settings_managed.cpp` (managed helper) | 250 |
| `mqtt_settings_client.cpp` (state reporting) | 162 |
| **Total** | **3,465** |

`PERSISTENT_SUBS`, `RUNTIME_STATE`, and `MANAGED` each gate a whole
translation unit; disabling them removes that row entirely. `BUILD_INFO`
and `RELOAD_COOKIE` gate code paths inside `mqtt_settings.cpp`.

### RAM

All state lives in BSS (zero-initialised at boot — no `.data` cost):

| Variable | Size (B) | Gated by |
|---|---|---|
| `g_cfg` — active cfg shadow | 328 | always |
| `g_snapshot` — rollback snapshot | 328 | always |
| `g_subs[4]` — active sub slots | 516 | `PERSISTENT_SUBS` |
| `g_subs_snapshot[4]` — rollback | 516 | `PERSISTENT_SUBS` |
| `g_bound_client` + reload pipeline state | ~30 | `RUNTIME_STATE` |
| **Total** | **~1,720** | all defaults on |

The two largest contributors are the cfg and subs shadow pairs, which must
be kept doubled for the `REJECT`-rollback guarantee. Reduce them by:

- `CONFIG_SML_MQTT_CLI_SETTINGS_MAX_HOST_LEN` (default 256) — largest
  single field; cutting to 64 saves ~384 B.
- `CONFIG_SML_MQTT_CLI_MAX_TOPIC_LEN` (default 128) — drives each
  sub-slot; 4 active + 4 snapshot slots × (topic_len + 1 B qos).
- `CONFIG_SML_MQTT_CLI_SETTINGS_MAX_PERSIST_SUBS` (default 4) — number
  of slot pairs.
- `CONFIG_SML_MQTT_CLI_SETTINGS_PERSISTENT_SUBS=n` — removes both subs
  arrays entirely (saves 1,032 B at the defaults above).

Minimum reachable RAM with all optional features disabled and minimum host
length (e.g. 64 B):

```
2 × (64 + 2 + 1 + 64 + 2 + 1) = 2 × 134 = 268 B
```

## Dependencies

- `CONFIG_LIB_SML_MQTT_CLI` (the sibling library)
- `CONFIG_SETTINGS`
- `CONFIG_SETTINGS_RUNTIME` (for the `_runtime_get` / `_runtime_set` paths)
- A settings backend of choice: `CONFIG_SETTINGS_NONE` (RAM-only),
  `CONFIG_SETTINGS_FILE`, or `CONFIG_SETTINGS_NVS`

## Build & test

Workspace root: the parent west topdir that contains `sml-mqtt-cli/`
and `boost-sml/`. Venv must be active so `west` is on `PATH`.

### Unit tests (qemu_riscv32)

```bash
west twister -T sml-mqtt-cli-settings/tests -p qemu_riscv32 \
  --inline-logs \
  -x "ZEPHYR_MODULES=$PWD/boost-sml;$PWD/sml-mqtt-cli;$PWD/sml-mqtt-cli-settings" \
  -O .outputs/twister-out
```

Exits 0 with 90 / 90 pass. See [tests/README.md](tests/README.md) for the
per-file coverage map, harness patterns (state reset, weak-override
recording, the `export_for_tests` hook), and board overlays.

### Hardware

The `libraries.sml_mqtt_cli_settings.hw_nvs` twister variant builds for
`esp32s3_devkitc/esp32s3/procpu` using `CONFIG_SETTINGS_NVS=y` against
the upstream `storage_partition` label. `build_only: true` in CI — you
need a device for the actual run.

```bash
# Build + flash + watch
west build -p always -s sml-mqtt-cli-settings/tests \
  -b esp32s3_devkitc/esp32s3/procpu \
  -- -DZEPHYR_MODULES="$PWD/boost-sml;$PWD/sml-mqtt-cli;\
                       $PWD/sml-mqtt-cli-settings;$PWD/modules/hal/espressif"
west flash
west espressif monitor   # look for "PROJECT EXECUTION SUCCESSFUL"
```

First run only: erase the storage partition so persisted values from
previous experiments don't poison the test.

```bash
esptool.py erase_region 0x7b0000 0x30000
```

## Internal layout (for contributors)

Three translation units, each with a specific reason it can or can't
include the lib header:

| TU | Includes `sml-mqtt-cli.hpp`? | Owns the log module? |
|---|---|---|
| `src/mqtt_settings.cpp` | No | Yes — `LOG_MODULE_REGISTER(sml_mqtt_settings, ...)` |
| `src/mqtt_settings_client.cpp` | Yes | No — silent (it's the only TU that can call `mqtt_client::*`) |
| `src/mqtt_settings_subs.cpp` | No | Decl-only (`LOG_MODULE_DECLARE`) |
| `src/mqtt_settings_managed.cpp` | Yes | No — silent (same constraint as client TU) |

The reason: the lib header emits `LOG_MODULE_DECLARE(sml_mqtt_cli, ...)`
at file scope, which collides with any other `LOG_MODULE_REGISTER` or
`LOG_MODULE_DECLARE` in the same TU. A future fourth TU including
neither side would be the answer if logging from the client / managed
TUs ever becomes necessary.

## License

MIT, see [LICENSE](LICENSE).
