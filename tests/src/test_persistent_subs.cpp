/*
 * Copyright (c) 2026 Dean Sellers (dean@sellers.id.au)
 * SPDX-License-Identifier: MIT
 *
 * Phase 5: persistent subscriptions.
 *
 * Verifies the shadow + h_set + h_export + reload-pipeline integration:
 *   - add/remove/iterate via public API
 *   - settings_runtime_set driving h_set into a slot
 *   - h_export emits used slots only
 *   - SUBS dirty bit + commit + reject rollback
 *
 * The QoS-disabled-skip path (qos=1 saved into a build with QOS1=n) is
 * shipped but exercised in a follow-up overlay variant — this test
 * harness keeps QOS1/QOS2 enabled (the prj.conf default).
 */

#include <zephyr/ztest.h>
#include <zephyr/settings/settings.h>

#include <cstring>

#include <sml-mqtt-cli-settings.hpp>

static void reset_state(void *fixture)
{
	ARG_UNUSED(fixture);
	sml_mqtt_settings_reset_cfg_for_tests();
}

ZTEST_SUITE(sml_mqtt_settings_subs, NULL, NULL, reset_state, NULL, NULL);

/* --- defaults + basic add/remove --------------------------------------- */

ZTEST(sml_mqtt_settings_subs, test_default_no_subscriptions)
{
	zassert_equal(sml_mqtt_settings_subscription_count(), 0u,
		      "count = %zu, expected 0",
		      sml_mqtt_settings_subscription_count());
}

ZTEST(sml_mqtt_settings_subs, test_add_single_subscription)
{
	zassert_equal(sml_mqtt_settings_add_subscription("foo/bar", 1), 0);
	zassert_equal(sml_mqtt_settings_subscription_count(), 1u);
	zassert_str_equal(sml_mqtt_settings_subscription_topic_at(0), "foo/bar");
	zassert_equal(sml_mqtt_settings_subscription_qos_at(0), 1);
}

ZTEST(sml_mqtt_settings_subs, test_add_multiple_subscriptions)
{
	zassert_equal(sml_mqtt_settings_add_subscription("a", 0), 0);
	zassert_equal(sml_mqtt_settings_add_subscription("b", 1), 0);
	zassert_equal(sml_mqtt_settings_add_subscription("c", 2), 0);
	zassert_equal(sml_mqtt_settings_subscription_count(), 3u);
}

ZTEST(sml_mqtt_settings_subs, test_add_duplicate_topic_updates_qos)
{
	zassert_equal(sml_mqtt_settings_add_subscription("dup", 0), 0);
	zassert_equal(sml_mqtt_settings_subscription_count(), 1u);
	zassert_equal(sml_mqtt_settings_subscription_qos_at(0), 0);

	zassert_equal(sml_mqtt_settings_add_subscription("dup", 2), 0);
	zassert_equal(sml_mqtt_settings_subscription_count(), 1u,
		      "duplicate add should not allocate a new slot");
	zassert_equal(sml_mqtt_settings_subscription_qos_at(0), 2);
}

ZTEST(sml_mqtt_settings_subs, test_add_full_returns_enomem)
{
	for (int i = 0; i < CONFIG_SML_MQTT_CLI_SETTINGS_MAX_PERSIST_SUBS; i++) {
		char topic[16];
		snprintf(topic, sizeof(topic), "t/%d", i);
		zassert_equal(sml_mqtt_settings_add_subscription(topic, 0), 0,
			      "filling slot %d failed", i);
	}
	int rc = sml_mqtt_settings_add_subscription("overflow", 0);
	zassert_equal(rc, -ENOMEM, "expected -ENOMEM, got %d", rc);
}

ZTEST(sml_mqtt_settings_subs, test_remove_clears_slot)
{
	zassert_equal(sml_mqtt_settings_add_subscription("x", 0), 0);
	zassert_equal(sml_mqtt_settings_add_subscription("y", 1), 0);
	zassert_equal(sml_mqtt_settings_remove_subscription("x"), 0);
	zassert_equal(sml_mqtt_settings_subscription_count(), 1u);
	zassert_str_equal(sml_mqtt_settings_subscription_topic_at(0), "y");
}

ZTEST(sml_mqtt_settings_subs, test_remove_nonexistent_returns_enoent)
{
	int rc = sml_mqtt_settings_remove_subscription("nope");
	zassert_equal(rc, -ENOENT, "expected -ENOENT, got %d", rc);
}

ZTEST(sml_mqtt_settings_subs, test_remove_freed_slot_is_reusable)
{
	zassert_equal(sml_mqtt_settings_add_subscription("first", 0), 0);
	zassert_equal(sml_mqtt_settings_remove_subscription("first"), 0);
	zassert_equal(sml_mqtt_settings_subscription_count(), 0u);
	zassert_equal(sml_mqtt_settings_add_subscription("second", 1), 0);
	zassert_equal(sml_mqtt_settings_subscription_count(), 1u);
}

/* --- input validation -------------------------------------------------- */

ZTEST(sml_mqtt_settings_subs, test_add_null_topic_rejected)
{
	zassert_equal(sml_mqtt_settings_add_subscription(nullptr, 0), -EINVAL);
}

ZTEST(sml_mqtt_settings_subs, test_add_empty_topic_rejected)
{
	zassert_equal(sml_mqtt_settings_add_subscription("", 0), -EINVAL);
}

ZTEST(sml_mqtt_settings_subs, test_add_qos_out_of_range_rejected)
{
	zassert_equal(sml_mqtt_settings_add_subscription("t", 3), -EINVAL);
	zassert_equal(sml_mqtt_settings_add_subscription("t", 99), -EINVAL);
}

ZTEST(sml_mqtt_settings_subs, test_add_topic_too_long_rejected)
{
	char too_long[CONFIG_SML_MQTT_CLI_MAX_TOPIC_LEN + 4];
	memset(too_long, 't', sizeof(too_long) - 1);
	too_long[sizeof(too_long) - 1] = '\0';
	int rc = sml_mqtt_settings_add_subscription(too_long, 0);
	zassert_equal(rc, -E2BIG, "expected -E2BIG, got %d", rc);
}

/* --- h_set via settings_runtime_set ----------------------------------- */

ZTEST(sml_mqtt_settings_subs, test_runtime_set_topic_then_qos_populates_slot)
{
	const char *topic = "load/topic";
	uint8_t qos = 2;
	zassert_equal(settings_runtime_set("mqtt/subs/0/topic", topic, strlen(topic)), 0);
	zassert_equal(settings_runtime_set("mqtt/subs/0/qos", &qos, sizeof(qos)), 0);

	zassert_equal(sml_mqtt_settings_subscription_count(), 1u);
	zassert_str_equal(sml_mqtt_settings_subscription_topic_at(0), topic);
	zassert_equal(sml_mqtt_settings_subscription_qos_at(0), 2);
}

ZTEST(sml_mqtt_settings_subs, test_runtime_set_qos_then_topic_populates_slot)
{
	const char *topic = "reversed";
	uint8_t qos = 1;
	zassert_equal(settings_runtime_set("mqtt/subs/1/qos", &qos, sizeof(qos)), 0);
	zassert_equal(settings_runtime_set("mqtt/subs/1/topic", topic, strlen(topic)), 0);

	zassert_equal(sml_mqtt_settings_subscription_count(), 1u);
	zassert_str_equal(sml_mqtt_settings_subscription_topic_at(0), topic);
	zassert_equal(sml_mqtt_settings_subscription_qos_at(0), 1);
}

ZTEST(sml_mqtt_settings_subs, test_runtime_set_out_of_range_index_rejected)
{
	const char *topic = "x";
	int rc = settings_runtime_set("mqtt/subs/999/topic", topic, strlen(topic));
	zassert_true(rc < 0, "expected negative, got %d", rc);
}

ZTEST(sml_mqtt_settings_subs, test_runtime_set_malformed_key_rejected)
{
	const char *topic = "x";
	int rc = settings_runtime_set("mqtt/subs/abc/topic", topic, strlen(topic));
	zassert_true(rc < 0, "expected negative for non-numeric idx, got %d", rc);
}

ZTEST(sml_mqtt_settings_subs, test_runtime_set_invalid_qos_drops_slot)
{
	const char *topic = "doomed";
	uint8_t bad = 5;
	zassert_equal(settings_runtime_set("mqtt/subs/0/topic", topic, strlen(topic)), 0);
	zassert_equal(sml_mqtt_settings_subscription_count(), 1u);

	zassert_equal(settings_runtime_set("mqtt/subs/0/qos", &bad, sizeof(bad)), 0);
	zassert_equal(sml_mqtt_settings_subscription_count(), 0u,
		      "out-of-range qos must drop the slot");
}

/* --- iteration via C++ wrapper ---------------------------------------- */

ZTEST(sml_mqtt_settings_subs, test_cpp_subscriptions_iterator)
{
	sml_mqtt_cli::mqtt_settings s;
	zassert_equal(s.add_subscription("a", 0), 0);
	zassert_equal(s.add_subscription("b", 2), 0);

	sml_mqtt_cli::mqtt_settings::subscription_view buf[4];
	size_t n = s.subscriptions(buf, 4);
	zassert_equal(n, 2u, "got %zu entries", n);
	zassert_str_equal(buf[0].topic, "a");
	zassert_equal(buf[0].qos, 0);
	zassert_str_equal(buf[1].topic, "b");
	zassert_equal(buf[1].qos, 2);
}

ZTEST(sml_mqtt_settings_subs, test_cpp_subscriptions_query_size_with_zero_cap)
{
	zassert_equal(sml_mqtt_settings_add_subscription("only", 0), 0);
	sml_mqtt_cli::mqtt_settings s;
	zassert_equal(s.subscriptions(nullptr, 0), 0u,
		      "zero-cap query should report 0 written");
	zassert_equal(sml_mqtt_settings_subscription_count(), 1u);
}

/* --- h_export ---------------------------------------------------------- */

namespace {
struct exported_kv {
	char key[64];
	uint8_t val[CONFIG_SML_MQTT_CLI_MAX_TOPIC_LEN];
	size_t len;
};
constexpr size_t MAX_EXPORTED = 32;
struct {
	exported_kv items[MAX_EXPORTED];
	size_t count;
} g_exported;
} /* anonymous namespace */

static int export_recorder(const char *name, const void *val, size_t val_len)
{
	if (g_exported.count >= MAX_EXPORTED) return -ENOMEM;
	exported_kv &slot = g_exported.items[g_exported.count++];
	strncpy(slot.key, name, sizeof(slot.key) - 1);
	slot.key[sizeof(slot.key) - 1] = '\0';
	slot.len = val_len < sizeof(slot.val) ? val_len : sizeof(slot.val);
	memcpy(slot.val, val, slot.len);
	return 0;
}

static const exported_kv *find_exported(const char *key)
{
	for (size_t i = 0; i < g_exported.count; i++) {
		if (strcmp(g_exported.items[i].key, key) == 0) {
			return &g_exported.items[i];
		}
	}
	return nullptr;
}

ZTEST(sml_mqtt_settings_subs, test_export_emits_only_used_slots)
{
	g_exported = {};
	zassert_equal(sml_mqtt_settings_add_subscription("kept", 1), 0);
	zassert_equal(sml_mqtt_settings_export_for_tests(export_recorder), 0);

	zassert_not_null(find_exported("mqtt/subs/0/topic"),
			 "topic for slot 0 not emitted");
	zassert_not_null(find_exported("mqtt/subs/0/qos"),
			 "qos for slot 0 not emitted");
	zassert_is_null(find_exported("mqtt/subs/1/topic"),
			"empty slot 1 must not be emitted");
	zassert_is_null(find_exported("mqtt/subs/2/topic"),
			"empty slot 2 must not be emitted");
}

ZTEST(sml_mqtt_settings_subs, test_export_after_remove_drops_slot)
{
	g_exported = {};
	zassert_equal(sml_mqtt_settings_add_subscription("a", 0), 0);
	zassert_equal(sml_mqtt_settings_add_subscription("b", 1), 0);
	zassert_equal(sml_mqtt_settings_remove_subscription("a"), 0);

	zassert_equal(sml_mqtt_settings_export_for_tests(export_recorder), 0);
	/* Removed slot 0 must not appear; slot 1 still has "b". */
	zassert_is_null(find_exported("mqtt/subs/0/topic"),
			"removed slot still exported");
	zassert_not_null(find_exported("mqtt/subs/1/topic"));
}

/* --- reload-pipeline integration --------------------------------------- */

ZTEST(sml_mqtt_settings_subs, test_add_marks_subs_dirty_bit)
{
	zassert_equal(sml_mqtt_settings_add_subscription("a", 0), 0);
	zassert_equal(sml_mqtt_settings_dirty_mask(), SML_MQTT_DIRTY_SUBS,
		      "mask = 0x%x", sml_mqtt_settings_dirty_mask());
}

ZTEST(sml_mqtt_settings_subs, test_commit_clears_subs_dirty)
{
	zassert_equal(sml_mqtt_settings_add_subscription("a", 0), 0);
	zassert_equal(sml_mqtt_settings_commit(), 0);
	zassert_equal(sml_mqtt_settings_dirty_mask(), 0u);
}

static int reject_policy(uint32_t, void *)
{
	return SML_MQTT_REJECT;
}

ZTEST(sml_mqtt_settings_subs, test_reject_rolls_back_subs_shadow)
{
	zassert_equal(sml_mqtt_settings_add_subscription("baseline", 0), 0);
	zassert_equal(sml_mqtt_settings_commit(), 0); /* baseline committed */

	sml_mqtt_settings_set_reload_policy(reject_policy, nullptr);
	zassert_equal(sml_mqtt_settings_add_subscription("ephemeral", 1), 0);
	zassert_equal(sml_mqtt_settings_subscription_count(), 2u);

	int rc = sml_mqtt_settings_commit();
	zassert_equal(rc, -EPERM, "expected -EPERM, got %d", rc);
	zassert_equal(sml_mqtt_settings_subscription_count(), 1u,
		      "subs shadow not rolled back");
	zassert_str_equal(sml_mqtt_settings_subscription_topic_at(0), "baseline");
}
