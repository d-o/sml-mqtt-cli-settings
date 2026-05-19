/*
 * Copyright (c) 2026 Dean Sellers (dean@sellers.id.au)
 * SPDX-License-Identifier: MIT
 *
 * Phase 2: mqtt/cfg/host, port, use_tls, client_id, keepalive_sec.
 *
 * Two paths are exercised:
 *   1. Setter -> getter   round-trip via the public API.
 *      Each setter updates the in-memory shadow synchronously and then
 *      calls settings_save_one; with SETTINGS_NONE the save is a no-op,
 *      but the shadow update is observable by the getter immediately.
 *   2. settings_runtime_set -> getter
 *      Drives h_set directly, simulating the path taken by a settings_load.
 *
 * Persistent round-trips (save -> reboot -> reload) require an FS-backed
 * overlay and are addressed in a later phase.
 */

#include <zephyr/ztest.h>
#include <zephyr/settings/settings.h>

#include <cstring>

#include <sml-mqtt-cli-settings.hpp>

static void reset_cfg(void *fixture)
{
	ARG_UNUSED(fixture);
	sml_mqtt_settings_reset_cfg_for_tests();
}

ZTEST_SUITE(sml_mqtt_settings_cfg_rw, NULL, NULL, reset_cfg, NULL, NULL);

/* --- defaults ----------------------------------------------------------- */

ZTEST(sml_mqtt_settings_cfg_rw, test_defaults_after_reset)
{
	sml_mqtt_cli::mqtt_settings s;
	zassert_str_equal(s.host(), "", "host default not empty");
	zassert_equal(s.port(), 0, "port default = %u", s.port());
	zassert_false(s.use_tls(), "use_tls default not false");
	zassert_str_equal(s.client_id(), "", "client_id default not empty");
	zassert_equal(s.keepalive_sec(), CONFIG_SML_MQTT_CLI_KEEPALIVE_SEC,
		      "keepalive default = %u", s.keepalive_sec());
}

/* --- setter -> getter (C++) -------------------------------------------- */

ZTEST(sml_mqtt_settings_cfg_rw, test_set_host_round_trip)
{
	sml_mqtt_cli::mqtt_settings s;
	zassert_equal(s.set_host("broker.example.com"), 0, "set_host failed");
	zassert_str_equal(s.host(), "broker.example.com", "host = '%s'", s.host());
}

ZTEST(sml_mqtt_settings_cfg_rw, test_set_port_round_trip)
{
	sml_mqtt_cli::mqtt_settings s;
	zassert_equal(s.set_port(8883), 0, "set_port failed");
	zassert_equal(s.port(), 8883, "port = %u", s.port());
}

ZTEST(sml_mqtt_settings_cfg_rw, test_set_use_tls_round_trip)
{
	sml_mqtt_cli::mqtt_settings s;
	zassert_equal(s.set_use_tls(true), 0, "set_use_tls failed");
	zassert_true(s.use_tls(), "use_tls not true");
}

ZTEST(sml_mqtt_settings_cfg_rw, test_set_client_id_round_trip)
{
	sml_mqtt_cli::mqtt_settings s;
	zassert_equal(s.set_client_id("device-42"), 0, "set_client_id failed");
	zassert_str_equal(s.client_id(), "device-42", "client_id = '%s'", s.client_id());
}

ZTEST(sml_mqtt_settings_cfg_rw, test_set_keepalive_round_trip)
{
	sml_mqtt_cli::mqtt_settings s;
	zassert_equal(s.set_keepalive_sec(120), 0, "set_keepalive failed");
	zassert_equal(s.keepalive_sec(), 120, "keepalive = %u", s.keepalive_sec());
}

ZTEST(sml_mqtt_settings_cfg_rw, test_set_all_fields_together)
{
	sml_mqtt_cli::mqtt_settings s;
	zassert_equal(s.set_host("mqtt.local"), 0);
	zassert_equal(s.set_port(1883), 0);
	zassert_equal(s.set_use_tls(false), 0);
	zassert_equal(s.set_client_id("dean-node"), 0);
	zassert_equal(s.set_keepalive_sec(45), 0);

	zassert_str_equal(s.host(), "mqtt.local");
	zassert_equal(s.port(), 1883);
	zassert_false(s.use_tls());
	zassert_str_equal(s.client_id(), "dean-node");
	zassert_equal(s.keepalive_sec(), 45);
}

/* --- size guards -------------------------------------------------------- */

ZTEST(sml_mqtt_settings_cfg_rw, test_host_too_long_rejected)
{
	sml_mqtt_cli::mqtt_settings s;
	char too_long[CONFIG_SML_MQTT_CLI_SETTINGS_MAX_HOST_LEN + 4];
	memset(too_long, 'h', sizeof(too_long) - 1);
	too_long[sizeof(too_long) - 1] = '\0';

	int rc = s.set_host(too_long);
	zassert_true(rc < 0, "expected negative, got %d", rc);
	/* Shadow must be untouched. */
	zassert_str_equal(s.host(), "", "host clobbered to '%s'", s.host());
}

ZTEST(sml_mqtt_settings_cfg_rw, test_client_id_too_long_rejected)
{
	sml_mqtt_cli::mqtt_settings s;
	char too_long[CONFIG_SML_MQTT_CLI_MAX_CLIENT_ID_LEN + 4];
	memset(too_long, 'c', sizeof(too_long) - 1);
	too_long[sizeof(too_long) - 1] = '\0';

	int rc = s.set_client_id(too_long);
	zassert_true(rc < 0, "expected negative, got %d", rc);
}

/* --- h_set via settings_runtime_set ------------------------------------ */

ZTEST(sml_mqtt_settings_cfg_rw, test_runtime_set_host_drives_h_set)
{
	const char *h = "runtime.example.com";
	int rc = settings_runtime_set("mqtt/cfg/host", h, strlen(h));
	zassert_equal(rc, 0, "settings_runtime_set returned %d", rc);
	zassert_str_equal(sml_mqtt_settings_get_host(), h, "host = '%s'",
			  sml_mqtt_settings_get_host());
}

ZTEST(sml_mqtt_settings_cfg_rw, test_runtime_set_port_drives_h_set)
{
	uint16_t p = 9876;
	int rc = settings_runtime_set("mqtt/cfg/port", &p, sizeof(p));
	zassert_equal(rc, 0, "settings_runtime_set returned %d", rc);
	zassert_equal(sml_mqtt_settings_get_port(), 9876);
}

ZTEST(sml_mqtt_settings_cfg_rw, test_runtime_set_use_tls_drives_h_set)
{
	bool t = true;
	int rc = settings_runtime_set("mqtt/cfg/use_tls", &t, sizeof(t));
	zassert_equal(rc, 0, "settings_runtime_set returned %d", rc);
	zassert_true(sml_mqtt_settings_get_use_tls());
}

ZTEST(sml_mqtt_settings_cfg_rw, test_runtime_set_wrong_size_for_int_rejected)
{
	uint32_t too_big = 0xCAFEBABE; /* port expects sizeof(uint16_t) */
	int rc = settings_runtime_set("mqtt/cfg/port", &too_big, sizeof(too_big));
	zassert_true(rc < 0, "expected negative for wrong size, got %d", rc);
	/* Shadow must not have moved. */
	zassert_equal(sml_mqtt_settings_get_port(), 0,
		      "port mutated to %u", sml_mqtt_settings_get_port());
}

ZTEST(sml_mqtt_settings_cfg_rw, test_runtime_set_unknown_cfg_key_rejected)
{
	uint32_t v = 1;
	int rc = settings_runtime_set("mqtt/cfg/bogus", &v, sizeof(v));
	zassert_true(rc < 0, "expected negative for unknown key, got %d", rc);
}

ZTEST(sml_mqtt_settings_cfg_rw, test_runtime_set_readonly_subtree_rejected)
{
	/* mqtt/info and mqtt/state subtrees never accept writes. */
	uint8_t v = 1;
	int rc = settings_runtime_set("mqtt/info/qos1", &v, sizeof(v));
	zassert_true(rc < 0, "expected negative for read-only key, got %d", rc);
}

/* --- C API parity ------------------------------------------------------- */

ZTEST(sml_mqtt_settings_cfg_rw, test_c_api_setters_and_getters)
{
	zassert_equal(sml_mqtt_settings_set_host("c.example.com"), 0);
	zassert_equal(sml_mqtt_settings_set_port(2222), 0);
	zassert_equal(sml_mqtt_settings_set_use_tls(true), 0);
	zassert_equal(sml_mqtt_settings_set_client_id("c-id"), 0);
	zassert_equal(sml_mqtt_settings_set_keepalive_sec(30), 0);

	zassert_str_equal(sml_mqtt_settings_get_host(), "c.example.com");
	zassert_equal(sml_mqtt_settings_get_port(), 2222);
	zassert_true(sml_mqtt_settings_get_use_tls());
	zassert_str_equal(sml_mqtt_settings_get_client_id(), "c-id");
	zassert_equal(sml_mqtt_settings_get_keepalive_sec(), 30);
}
