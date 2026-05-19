/*
 * Copyright (c) 2026 Dean Sellers (dean@sellers.id.au)
 * SPDX-License-Identifier: MIT
 *
 * Phase 0 smoke tests for sml-mqtt-cli-settings.
 *
 * Goal: confirm the module's static settings handler links and the
 * settings subsystem initialises with it registered. No I/O, no shadow,
 * no behaviour beyond that.
 */

#include <zephyr/ztest.h>
#include <zephyr/settings/settings.h>

#include <sml-mqtt-cli-settings.hpp>

ZTEST(sml_mqtt_settings_smoke, test_subsys_init_returns_ok)
{
	int ret = settings_subsys_init();

	/* settings_subsys_init() is idempotent: subsequent calls return 0
	 * even though Zephyr also auto-inits at SYS_INIT priority. Either
	 * way the contract is "no error". */
	zassert_equal(ret, 0, "settings_subsys_init() failed: %d", ret);
}

ZTEST(sml_mqtt_settings_smoke, test_handler_constants_visible)
{
	/* These macros are part of the public header contract — Phase 1+ uses
	 * them. A trivial assertion here proves the header compiles into the
	 * test TU. */
	zassert_equal(SML_MQTT_SETTINGS_SCHEMA_VERSION, 1u, "schema bumped?");
	zassert_equal(SML_MQTT_SETTINGS_RELOAD_COOKIE, 0xA5A5A5A5u,
		      "reload cookie changed?");
	zassert_true(SML_MQTT_SETTINGS_TREE[0] == 'm', "tree root corrupted");
}
