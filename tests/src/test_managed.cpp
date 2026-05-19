/*
 * Copyright (c) 2026 Dean Sellers (dean@sellers.id.au)
 * SPDX-License-Identifier: MIT
 *
 * Phase 7: managed-mode helper.
 *
 * The managed helper does network operations when fully configured, so
 * these tests verify dispatch logic without depending on a broker. The
 * paths exercised:
 *   - init(nullptr) is rejected.
 *   - init(client) binds the client (mqtt/state/conn moves to "disconnected").
 *   - run() with enabled=false is a no-op success.
 *   - run() with enabled=true but empty host is a no-op success.
 *   - run() with enabled=true + host but empty client_id is -EINVAL.
 *   - run() with no bound client is -EINVAL.
 *
 * Connecting to a real broker is covered by the consuming app's own
 * smoke test on hardware, not here.
 */

#include <zephyr/ztest.h>
#include <zephyr/settings/settings.h>

#include <cstring>

#include <sml-mqtt-cli.hpp>
#include <sml-mqtt-cli-settings.hpp>

static void reset_state(void *fixture)
{
	ARG_UNUSED(fixture);
	sml_mqtt_settings_reset_cfg_for_tests();
	sml_mqtt_settings_bind(nullptr);
}

ZTEST_SUITE(sml_mqtt_settings_managed, NULL, NULL, reset_state, NULL, NULL);

/* --- init ------------------------------------------------------------- */

ZTEST(sml_mqtt_settings_managed, test_init_nullptr_rejected)
{
	sml_mqtt_cli::mqtt_settings_managed m;
	zassert_equal(m.init(nullptr), -EINVAL);
}

ZTEST(sml_mqtt_settings_managed, test_init_binds_client_for_state_reporting)
{
	sml_mqtt_cli::mqtt_client client;
	zassert_equal(client.init("phase7-init"), 0);

	sml_mqtt_cli::mqtt_settings_managed m;
	zassert_equal(m.init(&client), 0);

	char buf[32];
	int n = settings_runtime_get("mqtt/state/conn", buf, sizeof(buf));
	zassert_true(n > 0);
	zassert_str_equal(buf, "disconnected",
			  "expected disconnected after bind, got '%s'", buf);
}

/* --- run() dispatch decisions ----------------------------------------- */

ZTEST(sml_mqtt_settings_managed, test_run_without_init_is_einval)
{
	sml_mqtt_cli::mqtt_settings_managed m;
	zassert_equal(m.run(), -EINVAL);
}

ZTEST(sml_mqtt_settings_managed, test_run_disabled_is_noop_success)
{
	sml_mqtt_cli::mqtt_client client;
	zassert_equal(client.init("phase7-disabled"), 0);

	sml_mqtt_cli::mqtt_settings_managed m;
	zassert_equal(m.init(&client), 0);

	/* enabled defaults to false. */
	zassert_false(sml_mqtt_settings_get_enabled());
	zassert_equal(m.run(), 0, "disabled run() should return 0");

	char buf[32];
	settings_runtime_get("mqtt/state/conn", buf, sizeof(buf));
	zassert_str_equal(buf, "disconnected",
			  "client should not have moved off Disconnected");
}

ZTEST(sml_mqtt_settings_managed, test_run_enabled_empty_host_is_noop)
{
	sml_mqtt_cli::mqtt_client client;
	zassert_equal(client.init("phase7-emptyhost"), 0);

	sml_mqtt_cli::mqtt_settings_managed m;
	zassert_equal(m.init(&client), 0);

	zassert_equal(sml_mqtt_settings_set_enabled(true), 0);
	/* host left empty. */
	zassert_equal(m.run(), 0,
		      "empty host with enabled should be benign no-op");
}

ZTEST(sml_mqtt_settings_managed, test_run_enabled_empty_client_id_is_einval)
{
	sml_mqtt_cli::mqtt_client client;
	zassert_equal(client.init("phase7-emptycid"), 0);

	sml_mqtt_cli::mqtt_settings_managed m;
	zassert_equal(m.init(&client), 0);

	zassert_equal(sml_mqtt_settings_set_enabled(true), 0);
	zassert_equal(sml_mqtt_settings_set_host("h.example.com"), 0);
	/* client_id left empty. */
	int rc = m.run();
	zassert_equal(rc, -EINVAL,
		      "expected -EINVAL for empty client_id, got %d", rc);
}

/* --- mqtt/cfg/enabled flag plumbing ----------------------------------- */

ZTEST(sml_mqtt_settings_managed, test_enabled_round_trip)
{
	sml_mqtt_cli::mqtt_settings s;
	zassert_false(s.enabled());
	zassert_equal(s.set_enabled(true), 0);
	zassert_true(s.enabled());
	zassert_equal(s.dirty_mask(), SML_MQTT_DIRTY_ENABLED,
		      "mask = 0x%x", s.dirty_mask());
}

ZTEST(sml_mqtt_settings_managed, test_runtime_set_enabled_h_set)
{
	bool t = true;
	int rc = settings_runtime_set("mqtt/cfg/enabled", &t, sizeof(t));
	zassert_equal(rc, 0);
	zassert_true(sml_mqtt_settings_get_enabled());
	zassert_equal(sml_mqtt_settings_dirty_mask(), SML_MQTT_DIRTY_ENABLED);
}
