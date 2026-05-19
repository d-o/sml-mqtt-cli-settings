/*
 * Copyright (c) 2026 Dean Sellers (dean@sellers.id.au)
 * SPDX-License-Identifier: MIT
 *
 * Phase 1: verify mqtt/state/conn reports the bound client's SM state.
 *
 * No fake broker here — the test only checks the "unbound" and "disconnected"
 * paths. Driving the client into Connected requires the loopback fake broker
 * and is exercised in Phase 3 along with the reload-policy tests.
 */

#include <zephyr/ztest.h>
#include <zephyr/settings/settings.h>

#include <cstring>

#include <sml-mqtt-cli.hpp>
#include <sml-mqtt-cli-settings.hpp>

static void get_state(char *buf, size_t cap)
{
	memset(buf, 0xFF, cap);
	int n = settings_runtime_get("mqtt/state/conn", buf, cap);
	zassert_true(n > 0, "settings_runtime_get returned %d", n);
	zassert_equal(buf[n - 1], '\0', "value not NUL-terminated");
}

ZTEST(sml_mqtt_settings_state_get, test_unbound_returns_unbound)
{
	/* Ensure no prior test left a binding hanging around. */
	zassert_equal(sml_mqtt_settings_bind(nullptr), 0, "unbind failed");

	char buf[32];
	get_state(buf, sizeof(buf));
	zassert_str_equal(buf, "unbound", "got '%s'", buf);
}

ZTEST(sml_mqtt_settings_state_get, test_bound_client_disconnected)
{
	sml_mqtt_cli::mqtt_client client;
	zassert_equal(client.init("phase1-test"), 0, "client.init() failed");

	sml_mqtt_cli::mqtt_settings settings;
	zassert_equal(settings.bind(&client), 0, "bind() failed");

	char buf[32];
	get_state(buf, sizeof(buf));
	zassert_str_equal(buf, "disconnected", "got '%s'", buf);

	/* Leave a clean slate for subsequent tests. */
	settings.bind(nullptr);
}

ZTEST(sml_mqtt_settings_state_get, test_c_api_bind_path)
{
	sml_mqtt_cli::mqtt_client client;
	zassert_equal(client.init("phase1-cbind"), 0, "client.init() failed");

	zassert_equal(sml_mqtt_settings_bind(&client), 0, "C bind failed");

	char buf[32];
	get_state(buf, sizeof(buf));
	zassert_str_equal(buf, "disconnected", "got '%s'", buf);

	zassert_equal(sml_mqtt_settings_bind(nullptr), 0, "C unbind failed");

	get_state(buf, sizeof(buf));
	zassert_str_equal(buf, "unbound", "got '%s'", buf);
}
