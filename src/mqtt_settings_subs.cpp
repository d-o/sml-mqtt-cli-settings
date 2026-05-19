/*
 * Copyright (c) 2026 Dean Sellers (dean@sellers.id.au)
 * SPDX-License-Identifier: MIT
 *
 * Persistent subscriptions TU. Built only when
 * CONFIG_SML_MQTT_CLI_SETTINGS_PERSISTENT_SUBS=y.
 *
 * Owns a fixed array of slots indexed 0..MAX_PERSIST_SUBS-1. A slot is
 * occupied iff topic[0] != '\0'. Keys:
 *
 *   mqtt/subs/<i>/topic   string up to MAX_TOPIC_LEN-1 chars
 *   mqtt/subs/<i>/qos     uint8: 0, 1, or 2
 *
 * Exposes hooks the handler TU calls (h_set / h_export / snapshot /
 * rollback / validate_qos / reset) plus an internal single-pass copy
 * helper used by the C++ subscriptions() wrapper.
 *
 * Does NOT include <sml-mqtt-cli.hpp> — keeps the lib header's
 * LOG_MODULE_DECLARE out of this TU so it can DECLARE the
 * sml_mqtt_settings log module registered by the handler TU.
 */

#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>
#include <zephyr/logging/log.h>

#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <errno.h>

#include <sml-mqtt-cli-settings.hpp>

LOG_MODULE_DECLARE(sml_mqtt_settings, CONFIG_SML_MQTT_CLI_SETTINGS_LOG_LEVEL);

namespace {

struct sub_slot {
	char    topic[CONFIG_SML_MQTT_CLI_MAX_TOPIC_LEN];
	uint8_t qos;
};

constexpr size_t MAX_SUBS    = CONFIG_SML_MQTT_CLI_SETTINGS_MAX_PERSIST_SUBS;
constexpr size_t KEY_BUF_LEN = 48; /* "mqtt/subs/<N>/<field>" — comfortably wide */

sub_slot g_subs[MAX_SUBS]          = {};
sub_slot g_subs_snapshot[MAX_SUBS] = {};

inline bool slot_used(const sub_slot &s) { return s.topic[0] != '\0'; }

/* Parse "<i>/<field>" suffix. Returns 0 on success, -ENOENT on malformed
 * or out-of-range. */
int parse_subs_suffix(const char *suffix, size_t *out_idx, const char **out_field)
{
	char *endp = nullptr;
	unsigned long idx = strtoul(suffix, &endp, 10);
	if (endp == suffix || *endp != '/' || idx >= MAX_SUBS) {
		return -ENOENT;
	}
	*out_idx   = (size_t)idx;
	*out_field = endp + 1;
	return 0;
}

template <typename T>
int read_pod(settings_read_cb read_cb, void *cb_arg, size_t len, T *dst)
{
	if (len != sizeof(T)) {
		return -EINVAL;
	}
	T tmp;
	ssize_t r = read_cb(cb_arg, &tmp, len);
	if (r < 0) {
		return (int)r;
	}
	*dst = tmp;
	return 0;
}

int read_string(settings_read_cb read_cb, void *cb_arg, size_t len,
		char *dst, size_t dst_cap)
{
	if (len >= dst_cap) {
		return -ENOMEM;
	}
	ssize_t r = read_cb(cb_arg, dst, len);
	if (r < 0) {
		return (int)r;
	}
	dst[r] = '\0';
	return 0;
}

size_t used_to_slot(size_t want)
{
	size_t seen = 0;
	for (size_t i = 0; i < MAX_SUBS; i++) {
		if (slot_used(g_subs[i])) {
			if (seen == want) return i;
			seen++;
		}
	}
	return MAX_SUBS;
}

size_t find_topic(const char *topic)
{
	for (size_t i = 0; i < MAX_SUBS; i++) {
		if (slot_used(g_subs[i]) && strcmp(g_subs[i].topic, topic) == 0) {
			return i;
		}
	}
	return MAX_SUBS;
}

size_t first_free()
{
	for (size_t i = 0; i < MAX_SUBS; i++) {
		if (!slot_used(g_subs[i])) {
			return i;
		}
	}
	return MAX_SUBS;
}

int persist_slot(size_t i)
{
	char name[KEY_BUF_LEN];
	snprintf(name, sizeof(name), "mqtt/subs/%zu/topic", i);
	int rc = settings_save_one(name, g_subs[i].topic, strlen(g_subs[i].topic));
	if (rc == -ENOENT) rc = 0;
	if (rc) return rc;

	snprintf(name, sizeof(name), "mqtt/subs/%zu/qos", i);
	rc = settings_save_one(name, &g_subs[i].qos, sizeof(g_subs[i].qos));
	return (rc == -ENOENT) ? 0 : rc;
}

} /* anonymous namespace */

/* --- hooks called by the handler TU ----------------------------------- */

extern "C" int sml_mqtt_settings_subs_h_set(const char *suffix, size_t len,
					    settings_read_cb read_cb, void *cb_arg)
{
	size_t idx;
	const char *field;
	int rc = parse_subs_suffix(suffix, &idx, &field);
	if (rc) {
		LOG_WRN("unknown mqtt/subs/%s", suffix);
		return rc;
	}

	if (strcmp(field, "topic") == 0) {
		return read_string(read_cb, cb_arg, len,
				   g_subs[idx].topic, sizeof(g_subs[idx].topic));
	}
	if (strcmp(field, "qos") == 0) {
		uint8_t v;
		rc = read_pod(read_cb, cb_arg, len, &v);
		if (rc) return rc;
		if (v > 2) {
			LOG_WRN("subs slot %zu: qos=%u out of range; dropping slot", idx, v);
			g_subs[idx].topic[0] = '\0';
			g_subs[idx].qos      = 0;
			return 0;
		}
		g_subs[idx].qos = v;
		return 0;
	}
	LOG_WRN("unknown mqtt/subs/%zu/%s", idx, field);
	return -ENOENT;
}

extern "C" int sml_mqtt_settings_subs_h_export(
	int (*cb)(const char *name, const void *val, size_t val_len))
{
	char name[KEY_BUF_LEN];
	for (size_t i = 0; i < MAX_SUBS; i++) {
		if (!slot_used(g_subs[i])) {
			continue;
		}
		snprintf(name, sizeof(name), "mqtt/subs/%zu/topic", i);
		int rc = cb(name, g_subs[i].topic, strlen(g_subs[i].topic));
		if (rc) return rc;

		snprintf(name, sizeof(name), "mqtt/subs/%zu/qos", i);
		rc = cb(name, &g_subs[i].qos, sizeof(g_subs[i].qos));
		if (rc) return rc;
	}
	return 0;
}

extern "C" void sml_mqtt_settings_subs_snapshot(void)
{
	memcpy(g_subs_snapshot, g_subs, sizeof(g_subs));
}

extern "C" void sml_mqtt_settings_subs_rollback(void)
{
	memcpy(g_subs, g_subs_snapshot, sizeof(g_subs));
}

extern "C" void sml_mqtt_settings_subs_validate_qos(void)
{
	for (size_t i = 0; i < MAX_SUBS; i++) {
		if (!slot_used(g_subs[i])) {
			continue;
		}
		const uint8_t q = g_subs[i].qos;
		const bool bad_q1 =
			(q == 1) && !IS_ENABLED(CONFIG_SML_MQTT_CLI_QOS1);
		const bool bad_q2 =
			(q == 2) && !IS_ENABLED(CONFIG_SML_MQTT_CLI_QOS2);
		if (bad_q1 || bad_q2) {
			LOG_WRN("subs slot %zu qos=%u disabled in this build; dropping '%s'",
				i, q, g_subs[i].topic);
			g_subs[i].topic[0] = '\0';
			g_subs[i].qos      = 0;
		}
	}
}

#ifdef CONFIG_ZTEST
extern "C" void sml_mqtt_settings_subs_reset(void)
{
	memset(g_subs, 0, sizeof(g_subs));
	memset(g_subs_snapshot, 0, sizeof(g_subs_snapshot));
}
#endif

/* --- public iteration API --------------------------------------------- */

extern "C" size_t sml_mqtt_settings_subscription_count(void)
{
	size_t n = 0;
	for (size_t i = 0; i < MAX_SUBS; i++) {
		if (slot_used(g_subs[i])) n++;
	}
	return n;
}

extern "C" const char *sml_mqtt_settings_subscription_topic_at(size_t idx)
{
	size_t slot = used_to_slot(idx);
	return (slot < MAX_SUBS) ? g_subs[slot].topic : nullptr;
}

extern "C" uint8_t sml_mqtt_settings_subscription_qos_at(size_t idx)
{
	size_t slot = used_to_slot(idx);
	return (slot < MAX_SUBS) ? g_subs[slot].qos : 0;
}

/* Single-pass copy used by the C++ subscriptions() wrapper. Walks slots
 * once instead of calling _topic_at + _qos_at per element (each of which
 * is O(N) via used_to_slot). */
extern "C" size_t sml_mqtt_settings_subs_copy_into(
	const char **out_topics, uint8_t *out_qos, size_t out_cap)
{
	size_t written = 0;
	for (size_t i = 0; i < MAX_SUBS && written < out_cap; i++) {
		if (!slot_used(g_subs[i])) continue;
		out_topics[written] = g_subs[i].topic;
		out_qos[written]    = g_subs[i].qos;
		written++;
	}
	return written;
}

/* --- public mutation API ---------------------------------------------- */

extern "C" void sml_mqtt_settings_mark_subs_dirty(void);

extern "C" int sml_mqtt_settings_add_subscription(const char *topic, uint8_t qos)
{
	if (topic == nullptr || topic[0] == '\0' || qos > 2) {
		return -EINVAL;
	}
	size_t topic_len = strlen(topic);
	if (topic_len >= CONFIG_SML_MQTT_CLI_MAX_TOPIC_LEN) {
		return -E2BIG;
	}

	size_t slot = find_topic(topic);
	if (slot == MAX_SUBS) {
		slot = first_free();
		if (slot == MAX_SUBS) {
			return -ENOMEM;
		}
	}

	sml_mqtt_settings_mark_subs_dirty();
	memcpy(g_subs[slot].topic, topic, topic_len + 1);
	g_subs[slot].qos = qos;
	return persist_slot(slot);
}

extern "C" int sml_mqtt_settings_remove_subscription(const char *topic)
{
	if (topic == nullptr || topic[0] == '\0') {
		return -EINVAL;
	}
	size_t slot = find_topic(topic);
	if (slot == MAX_SUBS) {
		return -ENOENT;
	}

	sml_mqtt_settings_mark_subs_dirty();
	g_subs[slot].topic[0] = '\0';
	g_subs[slot].qos      = 0;

	char name[KEY_BUF_LEN];
	snprintf(name, sizeof(name), "mqtt/subs/%zu/topic", slot);
	int rc = settings_save_one(name, "", 0);
	return (rc == -ENOENT) ? 0 : rc;
}
