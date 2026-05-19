/*
 * Copyright (c) 2026 Dean Sellers (dean@sellers.id.au)
 * SPDX-License-Identifier: MIT
 *
 * Phase 3: reload policy + dirty-mask + commit dispatch.
 *
 * We test the policy decision flow without actually performing network
 * operations. CONFIG_SML_MQTT_CLI_SETTINGS_AUTO_HOT_RELOAD is OFF in the
 * test prj.conf (its default) so the client TU does not contribute a
 * strong sml_mqtt_settings_apply_hot_reload symbol; the test TU below
 * provides a recording strong override that beats the weak fallback in
 * the handler TU. That recorder is what every "hot reload" test asserts
 * against.
 */

#include <zephyr/ztest.h>
#include <zephyr/settings/settings.h>

#include <cstring>
#include <cstdint>

#include <sml-mqtt-cli-settings.hpp>

/* --- recording overrides ----------------------------------------------- */

namespace {
struct apply_state {
	int      called;
	uint32_t last_mask;
	int      next_return;
};
apply_state g_apply;

struct policy_state {
	int      called;
	uint32_t last_mask;
	void    *last_ctx;
	int      next_return;
};
policy_state g_policy;
} /* anonymous namespace */

extern "C" int sml_mqtt_settings_apply_hot_reload(uint32_t dirty_mask)
{
	g_apply.called++;
	g_apply.last_mask = dirty_mask;
	return g_apply.next_return;
}

static int recording_policy(uint32_t dirty_mask, void *ctx)
{
	g_policy.called++;
	g_policy.last_mask = dirty_mask;
	g_policy.last_ctx  = ctx;
	return g_policy.next_return;
}

/* --- suite -------------------------------------------------------------- */

static void reset_state(void *fixture)
{
	ARG_UNUSED(fixture);
	sml_mqtt_settings_reset_cfg_for_tests();
	g_apply  = {};
	g_policy = {};
}

ZTEST_SUITE(sml_mqtt_settings_reload, NULL, NULL, reset_state, NULL, NULL);

/* --- no-op cases ------------------------------------------------------- */

ZTEST(sml_mqtt_settings_reload, test_commit_with_no_dirty_returns_zero)
{
	sml_mqtt_cli::mqtt_settings s;
	zassert_equal(s.dirty_mask(), 0u, "dirty before commit = 0x%x", s.dirty_mask());
	zassert_equal(s.commit(), 0, "commit returned non-zero");
	zassert_equal(g_apply.called, 0, "apply called %d times", g_apply.called);
	zassert_equal(g_policy.called, 0, "policy called %d times", g_policy.called);
}

ZTEST(sml_mqtt_settings_reload, test_default_no_policy_applies_next_boot)
{
	sml_mqtt_cli::mqtt_settings s;
	zassert_equal(s.set_host("a.example.com"), 0);
	zassert_equal(s.dirty_mask(), SML_MQTT_DIRTY_HOST, "mask = 0x%x", s.dirty_mask());

	int rc = s.commit();
	zassert_equal(rc, 0, "commit returned %d", rc);
	zassert_equal(g_apply.called, 0, "apply should NOT be called for next-boot path");
	zassert_str_equal(s.host(), "a.example.com", "host = '%s'", s.host());
	zassert_equal(s.dirty_mask(), 0u, "dirty not cleared, = 0x%x", s.dirty_mask());
}

/* --- policy mask + ctx ------------------------------------------------- */

ZTEST(sml_mqtt_settings_reload, test_policy_invoked_with_accumulated_mask)
{
	int my_ctx = 42;
	sml_mqtt_cli::mqtt_settings s;
	s.set_reload_policy(recording_policy, &my_ctx);
	g_policy.next_return = SML_MQTT_APPLY_NEXT_BOOT;

	zassert_equal(s.set_host("h"), 0);
	zassert_equal(s.set_port(1234), 0);
	zassert_equal(s.set_use_tls(true), 0);

	const uint32_t expected = SML_MQTT_DIRTY_HOST | SML_MQTT_DIRTY_PORT |
				  SML_MQTT_DIRTY_USE_TLS;
	zassert_equal(s.dirty_mask(), expected, "mask = 0x%x", s.dirty_mask());

	zassert_equal(s.commit(), 0);
	zassert_equal(g_policy.called, 1, "policy called %d times", g_policy.called);
	zassert_equal(g_policy.last_mask, expected, "policy mask = 0x%x", g_policy.last_mask);
	zassert_equal(g_policy.last_ctx, &my_ctx, "ctx pointer differs");
}

/* --- apply_next_boot --------------------------------------------------- */

ZTEST(sml_mqtt_settings_reload, test_policy_apply_next_boot_keeps_changes)
{
	sml_mqtt_cli::mqtt_settings s;
	s.set_reload_policy(recording_policy, nullptr);
	g_policy.next_return = SML_MQTT_APPLY_NEXT_BOOT;

	zassert_equal(s.set_port(9000), 0);
	zassert_equal(s.commit(), 0);
	zassert_equal(s.port(), 9000, "port reverted to %u", s.port());
	zassert_equal(g_apply.called, 0, "apply called on next-boot path");
}

/* --- reject ------------------------------------------------------------ */

ZTEST(sml_mqtt_settings_reload, test_policy_reject_rolls_back_shadow)
{
	sml_mqtt_cli::mqtt_settings s;
	zassert_equal(s.set_host("original.example.com"), 0);
	zassert_equal(s.commit(), 0); /* baseline: shadow now "original" */

	s.set_reload_policy(recording_policy, nullptr);
	g_policy.next_return = SML_MQTT_REJECT;

	zassert_equal(s.set_host("changed.example.com"), 0);
	zassert_equal(s.set_port(2222), 0);

	int rc = s.commit();
	zassert_equal(rc, -EPERM, "expected -EPERM, got %d", rc);
	zassert_str_equal(s.host(), "original.example.com",
			  "host = '%s' (not rolled back)", s.host());
	zassert_equal(s.port(), 0, "port = %u (not rolled back)", s.port());
	zassert_equal(s.dirty_mask(), 0u, "dirty not cleared after reject");
	zassert_equal(g_apply.called, 0, "apply must not run after reject");
}

/* --- hot_reload -------------------------------------------------------- */

ZTEST(sml_mqtt_settings_reload, test_policy_hot_reload_invokes_apply_hook)
{
	sml_mqtt_cli::mqtt_settings s;
	s.set_reload_policy(recording_policy, nullptr);
	g_policy.next_return = SML_MQTT_HOT_RELOAD;

	zassert_equal(s.set_host("hot.example.com"), 0);
	zassert_equal(s.set_keepalive_sec(15), 0);
	const uint32_t expected_mask = SML_MQTT_DIRTY_HOST | SML_MQTT_DIRTY_KEEPALIVE_SEC;

	zassert_equal(s.commit(), 0);
	zassert_equal(g_apply.called, 1, "apply called %d times", g_apply.called);
	zassert_equal(g_apply.last_mask, expected_mask,
		      "apply mask = 0x%x, expected 0x%x",
		      g_apply.last_mask, expected_mask);
	zassert_equal(s.dirty_mask(), 0u, "dirty not cleared after hot reload");
	/* Shadow keeps the new values; the apply hook decides what to do
	 * with them. */
	zassert_str_equal(s.host(), "hot.example.com");
	zassert_equal(s.keepalive_sec(), 15);
}

ZTEST(sml_mqtt_settings_reload, test_hot_reload_propagates_apply_error)
{
	sml_mqtt_cli::mqtt_settings s;
	s.set_reload_policy(recording_policy, nullptr);
	g_policy.next_return = SML_MQTT_HOT_RELOAD;
	g_apply.next_return  = -ECONNREFUSED;

	zassert_equal(s.set_port(1234), 0);
	int rc = s.commit();
	zassert_equal(rc, -ECONNREFUSED, "expected -ECONNREFUSED, got %d", rc);
}

/* --- trigger_reload --------------------------------------------------- */

ZTEST(sml_mqtt_settings_reload, test_trigger_reload_forces_hot_without_policy)
{
	sml_mqtt_cli::mqtt_settings s;
	/* No policy installed, no dirty bits. trigger_reload must still fire
	 * the apply hook. */
	zassert_equal(s.trigger_reload(), 0);
	zassert_equal(g_apply.called, 1, "apply called %d times", g_apply.called);
	zassert_equal(g_apply.last_mask, 0u, "mask should be 0 for forced reload");
}

ZTEST(sml_mqtt_settings_reload, test_trigger_reload_overrides_policy_decision)
{
	sml_mqtt_cli::mqtt_settings s;
	s.set_reload_policy(recording_policy, nullptr);
	/* Policy would say reject, but trigger_reload must force hot. */
	g_policy.next_return = SML_MQTT_REJECT;

	zassert_equal(s.set_port(5555), 0);
	zassert_equal(s.trigger_reload(), 0);

	zassert_equal(g_apply.called, 1, "apply not invoked");
	zassert_equal(g_apply.last_mask, SML_MQTT_DIRTY_PORT,
		      "mask = 0x%x", g_apply.last_mask);
	zassert_equal(s.port(), 5555, "shadow rolled back unexpectedly to %u", s.port());
	zassert_equal(g_policy.called, 0, "policy must be bypassed when forced");
}

/* --- dirty mask accounting --------------------------------------------- */

ZTEST(sml_mqtt_settings_reload, test_setter_then_runtime_set_share_mask)
{
	sml_mqtt_cli::mqtt_settings s;
	zassert_equal(s.set_port(1111), 0);

	uint16_t p = 2222;
	zassert_equal(settings_runtime_set("mqtt/cfg/port", &p, sizeof(p)), 0);

	/* Both write paths feed the same dirty bit. */
	zassert_equal(s.dirty_mask(), SML_MQTT_DIRTY_PORT,
		      "mask = 0x%x", s.dirty_mask());
	zassert_equal(s.port(), 2222);
}

ZTEST(sml_mqtt_settings_reload, test_unknown_decision_treated_as_apply_next_boot)
{
	sml_mqtt_cli::mqtt_settings s;
	s.set_reload_policy(recording_policy, nullptr);
	g_policy.next_return = 99; /* out of contract */

	zassert_equal(s.set_use_tls(true), 0);
	int rc = s.commit();
	zassert_equal(rc, 0, "expected 0, got %d", rc);
	zassert_equal(g_apply.called, 0, "apply should not run on unknown decision");
	zassert_true(s.use_tls(), "use_tls reverted unexpectedly");
}
