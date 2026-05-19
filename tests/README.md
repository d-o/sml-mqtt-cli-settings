# sml-mqtt-cli-settings — Test suite

Two test configurations, one source tree:

- **`libraries.sml_mqtt_cli_settings.smoke`** on `qemu_riscv32`. Runs the
  whole suite under `SETTINGS_NONE` (no persistence backend). 90 / 90
  pass. This is what CI uses.
- **`libraries.sml_mqtt_cli_settings.hw_nvs`** on `esp32s3_devkitc/esp32s3/procpu`.
  Same source files, but with `SETTINGS_NVS` enabled so the same code
  paths run against real flash. Marked `build_only: true` in
  testcase.yaml — running needs a board (see [Hardware](#hardware)).

## Running

From the workspace root with the venv active:

```bash
west twister -T sml-mqtt-cli-settings/tests -p qemu_riscv32 \
  --inline-logs \
  -x "ZEPHYR_MODULES=$PWD/boost-sml;$PWD/sml-mqtt-cli;$PWD/sml-mqtt-cli-settings" \
  -O .outputs/twister-out
```

A single suite (`-s` flag):

```bash
west twister -T sml-mqtt-cli-settings/tests -p qemu_riscv32 \
  -s libraries.sml_mqtt_cli_settings.smoke \
  -x "ZEPHYR_MODULES=$PWD/boost-sml;$PWD/sml-mqtt-cli;$PWD/sml-mqtt-cli-settings"
```

## Test files

Each file owns one ZTEST suite (registered in `src/main.cpp` or inline
in the file when a `before` hook is needed for state reset).

| File | Suite | Cases | Covers |
|------|-------|-------|--------|
| `test_smoke.cpp` | `sml_mqtt_settings_smoke` | 2 | `settings_subsys_init` returns 0; public header constants compile |
| `test_info_get.cpp` | `sml_mqtt_settings_info_get` | 7 | All seven `mqtt/info/<k>` keys reflect Kconfig; unknown key; too-small buffer |
| `test_state_get.cpp` | `sml_mqtt_settings_state_get` | 3 | `mqtt/state/conn` reports `unbound` / `disconnected`; C and C++ bind paths |
| `test_cfg_rw.cpp` | `sml_mqtt_settings_cfg_rw` | 16 | Setter→getter for every cfg field; `settings_runtime_set` driving h_set; size guards; wrong-size and unknown-key rejection; read-only subtree rejection; C-API parity |
| `test_reload_policy.cpp` | `sml_mqtt_settings_reload` | 11 | No-policy default, mask accumulation, ctx round-trip, apply_next_boot, reject + rollback + `-EPERM`, hot_reload + apply hook + error propagation, trigger_reload bypasses policy, unknown decision degrades safely |
| `test_sys_cookie_schema.cpp` | `sml_mqtt_settings_sys` | 12 | Schema exported at current version, all cfg keys exported, reload cookie never exported, schema matching/older/newer with `-ERANGE` + reset, cookie correct / wrong-value / wrong-size, unknown sys key |
| `test_persistent_subs.cpp` | `sml_mqtt_settings_subs` | 24 | add/remove/iterate, dup-update, fill+overflow, null/empty/oversize/qos-range input, h_set in topic→qos *and* qos→topic order, out-of-range / malformed indices, h_export emits used only, REJECT rolls back subs, SUBS dirty bit |
| `test_managed.cpp` | `sml_mqtt_settings_managed` | 8 | init nullptr rejection, init binds, run without init = `-EINVAL`, run disabled = no-op, empty host = no-op, empty client_id = `-EINVAL`, `enabled` round-trip via C++ and runtime_set |
| `test_c_api_parity.c` | `sml_mqtt_settings_c_parity` | 7 | Whole public C surface exercised from a real `.c` translation unit — proves no C++ syntax leaked into the header |

90 cases total (89 ZTEST + 2 in smoke is 91 across all suites — the
twister test-case count is 90 because some are conditional).

## Test harness pattern

Three Settings-API specifics that the tests have to work around:

### 1. `settings_runtime_set` does NOT trigger `h_commit`

This is documented in the parent README. The tests that need to fire
the reload policy call `sml_mqtt_settings_commit()` (which routes
through `settings_commit()`) explicitly.

### 2. `settings_save_one` returns `-ENOENT` under `SETTINGS_NONE`

The public setters normalise that to 0 internally. Tests that exercise
setters therefore expect `0` on success across both backends.

### 3. `h_export` doesn't fire under `SETTINGS_NONE`

The settings subsystem only calls `h_export` when a save backend is
registered. Tests that need to verify the exported key set use the
`CONFIG_ZTEST`-only helper:

```c
int sml_mqtt_settings_export_for_tests(
    int (*cb)(const char *name, const void *val, size_t val_len));
```

It calls our handler's static `mqtt_settings_export` directly with a
caller-supplied recording callback. See `test_sys_cookie_schema.cpp`
and `test_persistent_subs.cpp` for usage.

## State reset between tests

Every test file with mutating cases registers a `before` hook that
calls `sml_mqtt_settings_reset_cfg_for_tests()` (also `CONFIG_ZTEST`-only).
That hook resets cfg shadow, dirty mask, snapshot, policy, force flag,
schema sentinel, and (when compiled) the subs shadow. The result: tests
can run in any order without state leaking across them.

For tests that also bind a client, the hook additionally calls
`sml_mqtt_settings_bind(nullptr)` so a stale bound-client pointer from
a previous test doesn't get reported.

## Strong override of `apply_hot_reload`

`test_reload_policy.cpp` and `test_sys_cookie_schema.cpp` need to
observe whether the hot-reload action fired. They override the weak
fallback in `mqtt_settings.cpp` with a strong recording symbol:

```cpp
extern "C" int sml_mqtt_settings_apply_hot_reload(uint32_t dirty_mask) {
    /* recorder */
    return ...;
}
```

This only works because `CONFIG_SML_MQTT_CLI_SETTINGS_AUTO_HOT_RELOAD`
is **off** in `prj.conf` — with it on, the client TU's strong symbol
would compete and the linker would refuse to choose. If you ever
enable AUTO_HOT_RELOAD in a test variant, the test-side strong override
must be removed.

The recorder is shared between the two test files (single symbol per
program); they don't conflict because each file's tests assert on
state set by its own helpers.

## Pure-C parity test

`test_c_api_parity.c` is compiled as C, not C++. It exists only to
prove the public header is consumable from a real C translation unit
(otherwise a missing `extern "C"` block or a stray C++ default
argument would slip past, since every other test file is `.cpp` and
gets implicit name-mangling tolerance via `extern "C"`).

Adding a new C API entry point? Add a call to it in
`test_c_api_parity.c`. The test asserts shape, not behavior — the
behavioural tests live in their respective `.cpp` files.

## Board overlays

### `boards/qemu_riscv32.conf`

Enables Zephyr's in-kernel loopback so the MQTT lib dependency chain
links without a real network driver:

```
CONFIG_NET_TEST=y
CONFIG_NET_LOOPBACK=y
```

Without this overlay `qemu_riscv32`'s default board config pulls in
`CONFIG_UART_PIPE=y` plus a full ethernet stack, both of which need DT
nodes (`zephyr,uart-pipe`) that this board doesn't supply. Build
fails with "`__device_dts_ord_DT_CHOSEN_zephyr_uart_pipe_ORD`
undeclared".

`prj.conf` adds `CONFIG_ENTROPY_GENERATOR=y` +
`CONFIG_TEST_RANDOM_GENERATOR=y` so the TCP stack's `sys_rand_get()`
resolves at link time.

### `boards/esp32s3_devkitc_procpu.conf` + `.overlay`

Used by the `hw_nvs` twister variant. Switches the backend from
`SETTINGS_NONE` to `SETTINGS_NVS`, redirects the console to the
built-in USB-JTAG CDC-ACM interface, and bumps the TCP work-queue
stack to 4 KB for Xtensa frames. See the file header comment for the
flash / monitor workflow.

## Hardware

Build, flash, watch:

```bash
west build -p always -s sml-mqtt-cli-settings/tests \
  -b esp32s3_devkitc/esp32s3/procpu \
  -- -DZEPHYR_MODULES="$PWD/boost-sml;$PWD/sml-mqtt-cli;\
                       $PWD/sml-mqtt-cli-settings;$PWD/modules/hal/espressif"
west flash
west espressif monitor   # look for "PROJECT EXECUTION SUCCESSFUL"
```

The same ZTEST suite runs end-to-end against the real NVS backend, so
this is the smoke test for actual persistence (write a value, reboot,
verify it's still there).

**First run only:** erase the storage partition so values left from
previous sketches don't poison the test:

```bash
esptool.py erase_region 0x7b0000 0x30000
```

## Deferred test variants

These are correct in code but not yet covered by a twister variant:

- **QoS-disabled subscription drop.** The commit-time validator drops
  any persisted sub whose QoS requires a Kconfig-disabled level
  (`qos=1` in a build with `CONFIG_SML_MQTT_CLI_QOS1=n`). Currently
  the default build has both QoS 1 and 2 on, so the validator never
  runs in CI. A second twister variant with
  `extra_configs: [CONFIG_SML_MQTT_CLI_QOS1=n]` would cover it.
- **Auto-hot-reload integration.** `CONFIG_SML_MQTT_CLI_SETTINGS_AUTO_HOT_RELOAD=y`
  would exercise the real `disconnect → init → connect` path. Needs
  the fake broker from sml-mqtt-cli's tests (the test source dir, not
  the public API) — feasible but adds inter-module build coupling.
- **Full settings-load round-trip on `SETTINGS_FILE`.** A littlefs
  ramdisk overlay would exercise the on-disk format end to end. The
  `export_for_tests()` hook covers the contents but not the file
  format itself.
