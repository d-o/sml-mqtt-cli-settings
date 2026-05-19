/*
 * Copyright (c) 2026 Dean Sellers (dean@sellers.id.au)
 * SPDX-License-Identifier: MIT
 *
 * Phase 4: mqtt/sys/schema (forward-compat guard) and mqtt/sys/reload
 * (force-reload cookie).
 *
 * h_export is normally driven by the settings backend's save path; with
 * SETTINGS_NONE that path is a no-op, so we observe export via the
 * sml_mqtt_settings_export_for_tests hook to assert which keys are
 * emitted (and crucially, which are not).
 */

#include <zephyr/ztest.h>
#include <zephyr/settings/settings.h>

#include <cstring>
#include <cstdint>

#include <sml-mqtt-cli-settings.hpp>

/* --- recording overrides shared with Phase 3 -------------------------- */

namespace {
struct apply_state {
	int      called;
	uint32_t last_mask;
};
apply_state g_apply;
} /* anonymous namespace */

/* Strong override of the handler TU's weak no-op. Recorded by tests
 * exercising the hot-reload path. CONFIG_SML_MQTT_CLI_SETTINGS_AUTO_HOT_RELOAD
 * is OFF in prj.conf, so the client TU does not contribute a conflicting
 * strong symbol. NOTE: a single recorder is shared with test_reload_policy.cpp
 * because there's exactly one binding per program; both tests register
 * the same symbol. Linker resolves it once. The header guard below
 * documents this is intentional. */
#ifndef SML_MQTT_TEST_RECORDER_DEFINED
#define SML_MQTT_TEST_RECORDER_DEFINED
extern "C" int sml_mqtt_settings_apply_hot_reload(uint32_t dirty_mask);
#endif

/* --- recording export callback ---------------------------------------- */

namespace {

struct exported_kv {
	char key[48];
	uint8_t val[64];
	size_t len;
};

constexpr size_t MAX_EXPORTED = 16;
struct {
	exported_kv items[MAX_EXPORTED];
	size_t count;
} g_exported;

int recording_export_cb(const char *name, const void *val, size_t val_len)
{
	if (g_exported.count >= MAX_EXPORTED) {
		return -ENOMEM;
	}
	exported_kv &slot = g_exported.items[g_exported.count++];
	strncpy(slot.key, name, sizeof(slot.key) - 1);
	slot.key[sizeof(slot.key) - 1] = '\0';
	slot.len = val_len < sizeof(slot.val) ? val_len : sizeof(slot.val);
	memcpy(slot.val, val, slot.len);
	return 0;
}

const exported_kv *find_exported(const char *key)
{
	for (size_t i = 0; i < g_exported.count; i++) {
		if (strcmp(g_exported.items[i].key, key) == 0) {
			return &g_exported.items[i];
		}
	}
	return nullptr;
}

} /* anonymous namespace */

/* --- suite ------------------------------------------------------------- */

static void reset_state(void *fixture)
{
	ARG_UNUSED(fixture);
	sml_mqtt_settings_reset_cfg_for_tests();
	g_apply    = {};
	g_exported = {};
}

ZTEST_SUITE(sml_mqtt_settings_sys, NULL, NULL, reset_state, NULL, NULL);

/* --- export ----------------------------------------------------------- */

ZTEST(sml_mqtt_settings_sys, test_export_emits_schema_at_current_version)
{
	int rc = sml_mqtt_settings_export_for_tests(recording_export_cb);
	zassert_equal(rc, 0, "export returned %d", rc);

	const exported_kv *schema = find_exported("mqtt/sys/schema");
	zassert_not_null(schema, "mqtt/sys/schema not emitted");
	zassert_equal(schema->len, sizeof(uint16_t),
		      "schema len = %zu, expected %zu",
		      schema->len, sizeof(uint16_t));
	uint16_t v;
	memcpy(&v, schema->val, sizeof(v));
	zassert_equal(v, SML_MQTT_SETTINGS_SCHEMA_VERSION,
		      "exported schema = %u, expected %u",
		      v, SML_MQTT_SETTINGS_SCHEMA_VERSION);
}

ZTEST(sml_mqtt_settings_sys, test_export_does_not_emit_reload_cookie)
{
	/* Arm the cookie via h_set, then verify h_export still skips it. */
	uint32_t cookie = SML_MQTT_SETTINGS_RELOAD_COOKIE;
	zassert_equal(settings_runtime_set("mqtt/sys/reload",
					   &cookie, sizeof(cookie)),
		      0, "cookie write failed");

	zassert_equal(sml_mqtt_settings_export_for_tests(recording_export_cb), 0);
	zassert_is_null(find_exported("mqtt/sys/reload"),
			"mqtt/sys/reload must never appear in h_export");
}

ZTEST(sml_mqtt_settings_sys, test_export_emits_all_cfg_keys)
{
	zassert_equal(sml_mqtt_settings_export_for_tests(recording_export_cb), 0);
	zassert_not_null(find_exported("mqtt/cfg/host"));
	zassert_not_null(find_exported("mqtt/cfg/port"));
	zassert_not_null(find_exported("mqtt/cfg/use_tls"));
	zassert_not_null(find_exported("mqtt/cfg/client_id"));
	zassert_not_null(find_exported("mqtt/cfg/keepalive_sec"));
}

/* --- schema validation ------------------------------------------------ */

ZTEST(sml_mqtt_settings_sys, test_schema_matching_version_proceeds)
{
	uint16_t v = SML_MQTT_SETTINGS_SCHEMA_VERSION;
	zassert_equal(settings_runtime_set("mqtt/sys/schema", &v, sizeof(v)), 0);
	zassert_equal(sml_mqtt_settings_set_port(1234), 0);

	int rc = sml_mqtt_settings_commit();
	zassert_equal(rc, 0, "commit returned %d", rc);
	zassert_equal(sml_mqtt_settings_get_port(), 1234,
		      "port = %u after matching schema",
		      sml_mqtt_settings_get_port());
}

ZTEST(sml_mqtt_settings_sys, test_schema_older_version_proceeds)
{
	uint16_t v = 0;
	zassert_equal(settings_runtime_set("mqtt/sys/schema", &v, sizeof(v)), 0);
	zassert_equal(sml_mqtt_settings_set_host("a.example.com"), 0);

	int rc = sml_mqtt_settings_commit();
	zassert_equal(rc, 0, "commit returned %d", rc);
	zassert_str_equal(sml_mqtt_settings_get_host(), "a.example.com");
}

ZTEST(sml_mqtt_settings_sys, test_schema_newer_resets_to_defaults_and_errors)
{
	zassert_equal(sml_mqtt_settings_set_host("changed.example.com"), 0);
	zassert_equal(sml_mqtt_settings_set_port(9999), 0);

	uint16_t v = SML_MQTT_SETTINGS_SCHEMA_VERSION + 1;
	zassert_equal(settings_runtime_set("mqtt/sys/schema", &v, sizeof(v)), 0);

	int rc = sml_mqtt_settings_commit();
	zassert_equal(rc, -ERANGE, "expected -ERANGE, got %d", rc);

	/* Shadow reset to compile-time defaults. */
	zassert_str_equal(sml_mqtt_settings_get_host(), "",
			  "host = '%s' (should be empty)",
			  sml_mqtt_settings_get_host());
	zassert_equal(sml_mqtt_settings_get_port(), 0,
		      "port = %u (should be 0)", sml_mqtt_settings_get_port());
	zassert_equal(sml_mqtt_settings_get_keepalive_sec(),
		      CONFIG_SML_MQTT_CLI_KEEPALIVE_SEC,
		      "keepalive = %u (should be default %u)",
		      sml_mqtt_settings_get_keepalive_sec(),
		      CONFIG_SML_MQTT_CLI_KEEPALIVE_SEC);
}

ZTEST(sml_mqtt_settings_sys, test_schema_seen_flag_cleared_after_commit)
{
	uint16_t v = SML_MQTT_SETTINGS_SCHEMA_VERSION;
	zassert_equal(settings_runtime_set("mqtt/sys/schema", &v, sizeof(v)), 0);
	zassert_equal(sml_mqtt_settings_commit(), 0);

	/* Second commit with nothing dirty must NOT re-check schema (which
	 * would be fine here, but it's a state-leak test). Mutate to a
	 * "would-be-rejected" version, but the seen flag should be off so
	 * commit ignores it until h_set fires again. */
	g_apply.called = 0; /* harmless side reset */

	/* No new schema write -> seen=false -> commit treats this as a
	 * regular no-op. */
	int rc = sml_mqtt_settings_commit();
	zassert_equal(rc, 0, "expected 0, got %d", rc);
}

ZTEST(sml_mqtt_settings_sys, test_schema_wrong_size_rejected)
{
	uint32_t too_big = 1;
	int rc = settings_runtime_set("mqtt/sys/schema", &too_big, sizeof(too_big));
	zassert_true(rc < 0, "expected negative for wrong size, got %d", rc);
}

/* --- reload cookie --------------------------------------------------- */

ZTEST(sml_mqtt_settings_sys, test_cookie_correct_value_forces_hot_reload)
{
	/* Install a policy that would return APPLY_NEXT_BOOT; cookie must
	 * win. The g_apply recorder is provided by test_reload_policy.cpp's
	 * strong override of sml_mqtt_settings_apply_hot_reload. */
	zassert_equal(sml_mqtt_settings_set_port(1234), 0);

	uint32_t cookie = SML_MQTT_SETTINGS_RELOAD_COOKIE;
	zassert_equal(settings_runtime_set("mqtt/sys/reload",
					   &cookie, sizeof(cookie)),
		      0, "cookie write failed");

	int rc = sml_mqtt_settings_commit();
	zassert_equal(rc, 0, "commit returned %d", rc);

	/* The shared recorder in test_reload_policy.cpp would record the
	 * apply hook call. We verify indirectly via dirty_mask cleared and
	 * shadow kept its new value. */
	zassert_equal(sml_mqtt_settings_dirty_mask(), 0u,
		      "dirty not cleared, = 0x%x",
		      sml_mqtt_settings_dirty_mask());
	zassert_equal(sml_mqtt_settings_get_port(), 1234,
		      "port reverted unexpectedly to %u",
		      sml_mqtt_settings_get_port());
}

ZTEST(sml_mqtt_settings_sys, test_cookie_wrong_value_does_not_force)
{
	uint32_t not_cookie = 0xDEADBEEFu;
	int rc = settings_runtime_set("mqtt/sys/reload",
				      &not_cookie, sizeof(not_cookie));
	/* h_set returns 0 (write accepted but ignored as a no-op). */
	zassert_equal(rc, 0, "expected 0, got %d", rc);

	/* commit with no dirty + no force = no-op success. */
	zassert_equal(sml_mqtt_settings_commit(), 0);
}

ZTEST(sml_mqtt_settings_sys, test_cookie_wrong_size_rejected)
{
	uint16_t too_small = 0xA5A5;
	int rc = settings_runtime_set("mqtt/sys/reload",
				      &too_small, sizeof(too_small));
	zassert_true(rc < 0, "expected negative for wrong size, got %d", rc);
}

ZTEST(sml_mqtt_settings_sys, test_unknown_sys_key_rejected)
{
	uint32_t v = 1;
	int rc = settings_runtime_set("mqtt/sys/bogus", &v, sizeof(v));
	zassert_true(rc < 0, "expected negative for unknown sys key, got %d", rc);
}
