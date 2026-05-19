/*
 * Copyright (c) 2026 Dean Sellers (dean@sellers.id.au)
 * SPDX-License-Identifier: MIT
 *
 * Phase 1: verify mqtt/info/<key> entries are reachable via settings_runtime_get
 * and return values that reflect this build's Kconfig.
 *
 * These keys are h_get-only — they never appear on disk (h_export is still
 * NULL). The tests therefore exercise settings_runtime_get directly, which
 * is the consumer-facing API for introspection.
 */

#include <zephyr/ztest.h>
#include <zephyr/settings/settings.h>

#include <cstring>
#include <cstdlib>

#include <sml-mqtt-cli-settings.hpp>

static void get_into(const char *key, char *buf, size_t cap)
{
	memset(buf, 0xFF, cap);
	int n = settings_runtime_get(key, buf, cap);
	zassert_true(n > 0, "settings_runtime_get(%s) returned %d", key, n);
	zassert_true((size_t)n <= cap, "%s wrote past buffer (%d > %zu)", key, n, cap);
	zassert_equal(buf[n - 1], '\0', "%s value not NUL-terminated", key);
}

ZTEST(sml_mqtt_settings_info_get, test_version_returns_module_version)
{
	char buf[64];
	get_into("mqtt/info/version", buf, sizeof(buf));
	zassert_str_equal(buf, SML_MQTT_CLI_SETTINGS_VERSION,
			  "unexpected version: '%s'", buf);
}

ZTEST(sml_mqtt_settings_info_get, test_qos1_reflects_kconfig)
{
	char buf[8];
	get_into("mqtt/info/qos1", buf, sizeof(buf));
	zassert_str_equal(buf, IS_ENABLED(CONFIG_SML_MQTT_CLI_QOS1) ? "1" : "0",
			  "qos1 = '%s'", buf);
}

ZTEST(sml_mqtt_settings_info_get, test_qos2_reflects_kconfig)
{
	char buf[8];
	get_into("mqtt/info/qos2", buf, sizeof(buf));
	zassert_str_equal(buf, IS_ENABLED(CONFIG_SML_MQTT_CLI_QOS2) ? "1" : "0",
			  "qos2 = '%s'", buf);
}

ZTEST(sml_mqtt_settings_info_get, test_tls_reflects_kconfig)
{
	char buf[8];
	get_into("mqtt/info/tls", buf, sizeof(buf));
	/* No CONFIG_MQTT_LIB_TLS in the smoke prj.conf, so this must be "0". */
	zassert_str_equal(buf, IS_ENABLED(CONFIG_MQTT_LIB_TLS) ? "1" : "0",
			  "tls = '%s'", buf);
}

ZTEST(sml_mqtt_settings_info_get, test_buffer_sizes_match_kconfig)
{
	char buf[16];

	get_into("mqtt/info/rx_buf", buf, sizeof(buf));
	zassert_equal(atoi(buf), CONFIG_SML_MQTT_CLI_RX_BUFFER_SIZE,
		      "rx_buf = '%s'", buf);

	get_into("mqtt/info/tx_buf", buf, sizeof(buf));
	zassert_equal(atoi(buf), CONFIG_SML_MQTT_CLI_TX_BUFFER_SIZE,
		      "tx_buf = '%s'", buf);

	get_into("mqtt/info/max_subs", buf, sizeof(buf));
	zassert_equal(atoi(buf), CONFIG_SML_MQTT_CLI_MAX_SUBSCRIPTIONS,
		      "max_subs = '%s'", buf);
}

ZTEST(sml_mqtt_settings_info_get, test_unknown_key_returns_error)
{
	char buf[16];
	int n = settings_runtime_get("mqtt/info/nope", buf, sizeof(buf));
	zassert_true(n < 0, "expected negative for unknown key, got %d", n);
}

ZTEST(sml_mqtt_settings_info_get, test_small_buffer_returns_error)
{
	/* Version string is longer than 2 chars; copy_str must refuse. */
	char buf[2];
	int n = settings_runtime_get("mqtt/info/version", buf, sizeof(buf));
	zassert_true(n < 0, "expected -ENOMEM-ish, got %d", n);
}
