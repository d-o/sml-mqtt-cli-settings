/*
 * Copyright (c) 2026 Dean Sellers (dean@sellers.id.au)
 * SPDX-License-Identifier: MIT
 *
 * Phase 6: C-API parity audit.
 *
 * This file is compiled as C (not C++). It exists for one job: prove the
 * entire public C surface of sml-mqtt-cli-settings is reachable from a
 * real C translation unit. The C++ test files in this directory call the
 * C entry points but compile as C++, so they don't catch:
 *
 *   - missing or misplaced `extern "C"` blocks in the header
 *   - C++ default arguments / references / overloads accidentally leaking
 *     into the C side
 *   - linker symbols that ended up name-mangled by accident
 *
 * Behavioural depth is intentionally shallow — every API gets exactly one
 * call and a sanity check on the return. The dedicated suites elsewhere
 * cover the semantics.
 */

#include <zephyr/ztest.h>
#include <zephyr/settings/settings.h>

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>

#include <sml-mqtt-cli-settings.hpp>

static int policy_no_op(uint32_t dirty_mask, void *user_ctx)
{
	ARG_UNUSED(dirty_mask);
	ARG_UNUSED(user_ctx);
	return SML_MQTT_APPLY_NEXT_BOOT;
}

static void reset_state(void *fixture)
{
	ARG_UNUSED(fixture);
	sml_mqtt_settings_reset_cfg_for_tests();
}

ZTEST_SUITE(sml_mqtt_settings_c_parity, NULL, NULL, reset_state, NULL, NULL);

/* --- bind ------------------------------------------------------------- */

ZTEST(sml_mqtt_settings_c_parity, test_bind_null_returns_ok)
{
	zassert_equal(sml_mqtt_settings_bind(NULL), 0, "bind(NULL) failed");
}

/* --- cfg getters / setters round-trip --------------------------------- */

ZTEST(sml_mqtt_settings_c_parity, test_cfg_getters_setters)
{
	zassert_equal(sml_mqtt_settings_set_host("c.example.com"), 0);
	zassert_equal(sml_mqtt_settings_set_port(1883), 0);
	zassert_equal(sml_mqtt_settings_set_use_tls(true), 0);
	zassert_equal(sml_mqtt_settings_set_client_id("c-node"), 0);
	zassert_equal(sml_mqtt_settings_set_keepalive_sec(30), 0);

	zassert_true(strcmp(sml_mqtt_settings_get_host(), "c.example.com") == 0,
		     "host '%s'", sml_mqtt_settings_get_host());
	zassert_equal(sml_mqtt_settings_get_port(), 1883);
	zassert_true(sml_mqtt_settings_get_use_tls());
	zassert_true(strcmp(sml_mqtt_settings_get_client_id(), "c-node") == 0);
	zassert_equal(sml_mqtt_settings_get_keepalive_sec(), 30);
}

/* --- reload pipeline -------------------------------------------------- */

ZTEST(sml_mqtt_settings_c_parity, test_reload_pipeline_surface)
{
	sml_mqtt_settings_set_reload_policy(policy_no_op, NULL);

	zassert_equal(sml_mqtt_settings_dirty_mask(), 0u);
	zassert_equal(sml_mqtt_settings_set_port(4242), 0);
	zassert_equal(sml_mqtt_settings_dirty_mask(), SML_MQTT_DIRTY_PORT);

	zassert_equal(sml_mqtt_settings_commit(), 0);
	zassert_equal(sml_mqtt_settings_dirty_mask(), 0u);

	zassert_equal(sml_mqtt_settings_trigger_reload(), 0);

	sml_mqtt_settings_set_reload_policy(NULL, NULL);
}

/* --- mqtt/sys/reload cookie via runtime_set --------------------------- */

ZTEST(sml_mqtt_settings_c_parity, test_runtime_set_cookie_path)
{
	uint32_t cookie = SML_MQTT_SETTINGS_RELOAD_COOKIE;
	int rc = settings_runtime_set("mqtt/sys/reload", &cookie, sizeof(cookie));
	zassert_equal(rc, 0, "cookie runtime_set returned %d", rc);
	zassert_equal(sml_mqtt_settings_commit(), 0);
}

/* --- subscriptions ---------------------------------------------------- */

ZTEST(sml_mqtt_settings_c_parity, test_subscriptions_surface)
{
	zassert_equal(sml_mqtt_settings_subscription_count(), 0);

	zassert_equal(sml_mqtt_settings_add_subscription("c/topic", 1), 0);
	zassert_equal(sml_mqtt_settings_subscription_count(), 1);
	zassert_true(strcmp(sml_mqtt_settings_subscription_topic_at(0),
			    "c/topic") == 0);
	zassert_equal(sml_mqtt_settings_subscription_qos_at(0), 1);

	zassert_equal(sml_mqtt_settings_remove_subscription("c/topic"), 0);
	zassert_equal(sml_mqtt_settings_subscription_count(), 0);
}

/* --- input-validation negative paths through the C ABI ---------------- */

ZTEST(sml_mqtt_settings_c_parity, test_negative_paths_through_c_abi)
{
	zassert_equal(sml_mqtt_settings_set_host(NULL), -EINVAL);
	zassert_equal(sml_mqtt_settings_set_client_id(NULL), -EINVAL);
	zassert_equal(sml_mqtt_settings_add_subscription(NULL, 0), -EINVAL);
	zassert_equal(sml_mqtt_settings_add_subscription("", 0), -EINVAL);
	zassert_equal(sml_mqtt_settings_add_subscription("t", 9), -EINVAL);
	zassert_equal(sml_mqtt_settings_remove_subscription("missing"), -ENOENT);
}

/* --- macros usable from C -------------------------------------------- */

ZTEST(sml_mqtt_settings_c_parity, test_macros_visible)
{
	zassert_equal(SML_MQTT_APPLY_NEXT_BOOT, 0);
	zassert_equal(SML_MQTT_HOT_RELOAD, 1);
	zassert_equal(SML_MQTT_REJECT, 2);
	zassert_equal(SML_MQTT_SETTINGS_RELOAD_COOKIE, 0xA5A5A5A5u);
	zassert_equal(SML_MQTT_DIRTY_HOST, 1u << 0);
	zassert_equal(SML_MQTT_DIRTY_SUBS, 1u << 6);
}
