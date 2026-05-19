/*
 * Copyright (c) 2026 Dean Sellers (dean@sellers.id.au)
 * SPDX-License-Identifier: MIT
 *
 * Handler TU. Owns the cfg shadow, the static settings handler (mqtt/),
 * the reload pipeline (dirty mask + snapshot + h_commit + policy
 * dispatch), and the public getter/setter/commit APIs.
 *
 * Does NOT include <sml-mqtt-cli.hpp>: the lib header emits its own
 * LOG_MODULE_DECLARE which would collide with the LOG_MODULE_REGISTER
 * below.
 */

#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>
#include <zephyr/logging/log.h>

#include <cstdio>
#include <cstring>
#include <errno.h>

#include <sml-mqtt-cli-settings.hpp>

LOG_MODULE_REGISTER(sml_mqtt_settings, CONFIG_SML_MQTT_CLI_SETTINGS_LOG_LEVEL);

/* --- weak hooks overridden by sibling TUs ------------------------------ */

extern "C" __attribute__((weak))
int sml_mqtt_settings_get_state_str(char *out, int cap)
{
	const char *s = "unbound";
	size_t n = strlen(s) + 1;
	if ((int)n > cap) {
		return -ENOMEM;
	}
	memcpy(out, s, n);
	return (int)n;
}

extern "C" __attribute__((weak))
int sml_mqtt_settings_apply_hot_reload(uint32_t dirty_mask)
{
	ARG_UNUSED(dirty_mask);
	return 0;
}

/* --- subs TU integration ----------------------------------------------- */
#ifdef CONFIG_SML_MQTT_CLI_SETTINGS_PERSISTENT_SUBS
extern "C" int sml_mqtt_settings_subs_h_set(const char *suffix, size_t len,
					    settings_read_cb read_cb, void *cb_arg);
extern "C" int sml_mqtt_settings_subs_h_export(
	int (*cb)(const char *name, const void *val, size_t val_len));
extern "C" void sml_mqtt_settings_subs_snapshot(void);
extern "C" void sml_mqtt_settings_subs_rollback(void);
extern "C" void sml_mqtt_settings_subs_validate_qos(void);
#  ifdef CONFIG_ZTEST
extern "C" void sml_mqtt_settings_subs_reset(void);
#  endif
#else
extern "C" size_t sml_mqtt_settings_subscription_count(void) { return 0; }
extern "C" const char *sml_mqtt_settings_subscription_topic_at(size_t) { return nullptr; }
extern "C" uint8_t sml_mqtt_settings_subscription_qos_at(size_t) { return 0; }
extern "C" int sml_mqtt_settings_add_subscription(const char *, uint8_t) { return -ENOTSUP; }
extern "C" int sml_mqtt_settings_remove_subscription(const char *) { return -ENOTSUP; }
#endif

namespace {

/* --- cfg shadow -------------------------------------------------------- */

struct cfg_shadow {
	char     host[CONFIG_SML_MQTT_CLI_SETTINGS_MAX_HOST_LEN];
	uint16_t port;
	bool     use_tls;
	char     client_id[CONFIG_SML_MQTT_CLI_MAX_CLIENT_ID_LEN];
	uint16_t keepalive_sec;
	bool     enabled;
};

cfg_shadow make_default_cfg()
{
	cfg_shadow c = {};
	c.keepalive_sec = CONFIG_SML_MQTT_CLI_KEEPALIVE_SEC;
	return c;
}

cfg_shadow g_cfg      = make_default_cfg();
cfg_shadow g_snapshot = {};
uint32_t   g_dirty_mask = 0;
bool       g_force_reload = false;

sml_mqtt_reload_policy_fn g_policy_fn  = nullptr;
void                     *g_policy_ctx = nullptr;

/* Schema version observed in the current load batch. Zero means "not
 * seen this batch" — valid persisted schemas start at 1, so we use the
 * value itself as the seen sentinel. Reset to 0 at the end of h_commit. */
uint16_t g_loaded_schema = 0;

void snapshot_if_clean()
{
	if (g_dirty_mask == 0) {
		g_snapshot = g_cfg;
#ifdef CONFIG_SML_MQTT_CLI_SETTINGS_PERSISTENT_SUBS
		sml_mqtt_settings_subs_snapshot();
#endif
	}
}

/* --- h_get ------------------------------------------------------------- */

int copy_str(const char *src, char *dst, int dst_max)
{
	const size_t n = strlen(src) + 1;
	if ((int)n > dst_max) {
		return -ENOMEM;
	}
	memcpy(dst, src, n);
	return (int)n;
}

#ifdef CONFIG_SML_MQTT_CLI_SETTINGS_BUILD_INFO
int handle_info_get(const char *suffix, char *val, int val_len_max)
{
	if (strcmp(suffix, "version") == 0) {
		return copy_str(SML_MQTT_CLI_SETTINGS_VERSION, val, val_len_max);
	}
	if (strcmp(suffix, "qos1") == 0) {
		return copy_str(IS_ENABLED(CONFIG_SML_MQTT_CLI_QOS1) ? "1" : "0",
				val, val_len_max);
	}
	if (strcmp(suffix, "qos2") == 0) {
		return copy_str(IS_ENABLED(CONFIG_SML_MQTT_CLI_QOS2) ? "1" : "0",
				val, val_len_max);
	}
	if (strcmp(suffix, "tls") == 0) {
		return copy_str(IS_ENABLED(CONFIG_MQTT_LIB_TLS) ? "1" : "0",
				val, val_len_max);
	}

	char tmp[16];
	if (strcmp(suffix, "rx_buf") == 0) {
		snprintf(tmp, sizeof(tmp), "%d", CONFIG_SML_MQTT_CLI_RX_BUFFER_SIZE);
		return copy_str(tmp, val, val_len_max);
	}
	if (strcmp(suffix, "tx_buf") == 0) {
		snprintf(tmp, sizeof(tmp), "%d", CONFIG_SML_MQTT_CLI_TX_BUFFER_SIZE);
		return copy_str(tmp, val, val_len_max);
	}
	if (strcmp(suffix, "max_subs") == 0) {
		snprintf(tmp, sizeof(tmp), "%d", CONFIG_SML_MQTT_CLI_MAX_SUBSCRIPTIONS);
		return copy_str(tmp, val, val_len_max);
	}
	return -ENOENT;
}
#endif

#ifdef CONFIG_SML_MQTT_CLI_SETTINGS_RUNTIME_STATE
int handle_state_get(const char *suffix, char *val, int val_len_max)
{
	if (strcmp(suffix, "conn") == 0) {
		return sml_mqtt_settings_get_state_str(val, val_len_max);
	}
	return -ENOENT;
}
#endif

int mqtt_settings_get(const char *key, char *val, int val_len_max)
{
	if (key == nullptr || val == nullptr || val_len_max <= 0) {
		return -EINVAL;
	}
	const char *next = nullptr;
#ifdef CONFIG_SML_MQTT_CLI_SETTINGS_BUILD_INFO
	if (settings_name_steq(key, "info", &next) && next) {
		return handle_info_get(next, val, val_len_max);
	}
#endif
#ifdef CONFIG_SML_MQTT_CLI_SETTINGS_RUNTIME_STATE
	if (settings_name_steq(key, "state", &next) && next) {
		return handle_state_get(next, val, val_len_max);
	}
#endif
	return -ENOENT;
}

/* --- h_set ------------------------------------------------------------- */

int read_string_into(settings_read_cb read_cb, void *cb_arg, size_t len,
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

template <typename T>
int read_pod_into(settings_read_cb read_cb, void *cb_arg, size_t len, T *dst)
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

int handle_cfg_set(const char *suffix, size_t len,
		   settings_read_cb read_cb, void *cb_arg)
{
	uint32_t bit;
	int rc;

	snapshot_if_clean();

	if (strcmp(suffix, "host") == 0) {
		bit = SML_MQTT_DIRTY_HOST;
		rc = read_string_into(read_cb, cb_arg, len,
				      g_cfg.host, sizeof(g_cfg.host));
	} else if (strcmp(suffix, "port") == 0) {
		bit = SML_MQTT_DIRTY_PORT;
		rc = read_pod_into(read_cb, cb_arg, len, &g_cfg.port);
	} else if (strcmp(suffix, "use_tls") == 0) {
		bit = SML_MQTT_DIRTY_USE_TLS;
		rc = read_pod_into(read_cb, cb_arg, len, &g_cfg.use_tls);
	} else if (strcmp(suffix, "client_id") == 0) {
		bit = SML_MQTT_DIRTY_CLIENT_ID;
		rc = read_string_into(read_cb, cb_arg, len,
				      g_cfg.client_id, sizeof(g_cfg.client_id));
	} else if (strcmp(suffix, "keepalive_sec") == 0) {
		bit = SML_MQTT_DIRTY_KEEPALIVE_SEC;
		rc = read_pod_into(read_cb, cb_arg, len, &g_cfg.keepalive_sec);
	} else if (strcmp(suffix, "enabled") == 0) {
		bit = SML_MQTT_DIRTY_ENABLED;
		rc = read_pod_into(read_cb, cb_arg, len, &g_cfg.enabled);
	} else {
		LOG_WRN("unknown mqtt/cfg/%s", suffix);
		return -ENOENT;
	}

	if (rc == 0) {
		g_dirty_mask |= bit;
	}
	return rc;
}

int handle_sys_set(const char *suffix, size_t len,
		   settings_read_cb read_cb, void *cb_arg)
{
	if (strcmp(suffix, "schema") == 0) {
		return read_pod_into(read_cb, cb_arg, len, &g_loaded_schema);
	}

#ifdef CONFIG_SML_MQTT_CLI_SETTINGS_RELOAD_COOKIE
	if (strcmp(suffix, "reload") == 0) {
		uint32_t cookie;
		int rc = read_pod_into(read_cb, cb_arg, len, &cookie);
		if (rc != 0) {
			return rc;
		}
		if (cookie == SML_MQTT_SETTINGS_RELOAD_COOKIE) {
			LOG_DBG("mqtt/sys/reload cookie observed; force-reload armed");
			g_force_reload = true;
		} else {
			LOG_DBG("mqtt/sys/reload write 0x%x != cookie; ignored", cookie);
		}
		return 0;
	}
#endif

	LOG_WRN("unknown mqtt/sys/%s", suffix);
	return -ENOENT;
}

int mqtt_settings_set(const char *key, size_t len,
		      settings_read_cb read_cb, void *cb_arg)
{
	if (key == nullptr || read_cb == nullptr) {
		return -EINVAL;
	}
	const char *next = nullptr;
	if (settings_name_steq(key, "cfg", &next) && next) {
		return handle_cfg_set(next, len, read_cb, cb_arg);
	}
	if (settings_name_steq(key, "sys", &next) && next) {
		return handle_sys_set(next, len, read_cb, cb_arg);
	}
#ifdef CONFIG_SML_MQTT_CLI_SETTINGS_PERSISTENT_SUBS
	if (settings_name_steq(key, "subs", &next) && next) {
		snapshot_if_clean();
		int rc = sml_mqtt_settings_subs_h_set(next, len, read_cb, cb_arg);
		if (rc == 0) {
			g_dirty_mask |= SML_MQTT_DIRTY_SUBS;
		}
		return rc;
	}
#endif
	LOG_WRN("ignored write to read-only mqtt/%s", key);
	return -ENOENT;
}

/* --- h_export ---------------------------------------------------------- */

int mqtt_settings_export(int (*cb)(const char *name, const void *val, size_t val_len))
{
	/* mqtt/sys/reload is intentionally never persisted: it is a one-shot
	 * trigger, not state. Schema is always emitted at the current
	 * compile-time version so older readers can detect mismatches. */
	const uint16_t schema = SML_MQTT_SETTINGS_SCHEMA_VERSION;

	int rc;
	rc = cb("mqtt/sys/schema", &schema, sizeof(schema));             if (rc) return rc;
	rc = cb("mqtt/cfg/host", g_cfg.host, strlen(g_cfg.host));        if (rc) return rc;
	rc = cb("mqtt/cfg/port", &g_cfg.port, sizeof(g_cfg.port));       if (rc) return rc;
	rc = cb("mqtt/cfg/use_tls", &g_cfg.use_tls, sizeof(g_cfg.use_tls)); if (rc) return rc;
	rc = cb("mqtt/cfg/client_id", g_cfg.client_id, strlen(g_cfg.client_id)); if (rc) return rc;
	rc = cb("mqtt/cfg/keepalive_sec", &g_cfg.keepalive_sec, sizeof(g_cfg.keepalive_sec));
	if (rc) return rc;
	rc = cb("mqtt/cfg/enabled", &g_cfg.enabled, sizeof(g_cfg.enabled));
	if (rc) return rc;
#ifdef CONFIG_SML_MQTT_CLI_SETTINGS_PERSISTENT_SUBS
	rc = sml_mqtt_settings_subs_h_export(cb);
#endif
	return rc;
}

/* --- h_commit ---------------------------------------------------------- */

int mqtt_settings_commit(void)
{
	/* Schema check runs first, independent of dirty state: a load that
	 * carried only a schema entry must still be validated. A newer
	 * schema than this build understands means the persisted data may
	 * not match our field layout — reset the shadow and short-circuit. */
	if (g_loaded_schema > SML_MQTT_SETTINGS_SCHEMA_VERSION) {
		LOG_WRN("on-disk schema v%u newer than supported v%u; "
			"resetting cfg to defaults",
			g_loaded_schema, SML_MQTT_SETTINGS_SCHEMA_VERSION);
		g_cfg            = make_default_cfg();
		g_dirty_mask     = 0;
		g_force_reload   = false;
		g_loaded_schema  = 0;
		return -ERANGE;
	}
	g_loaded_schema = 0;

#ifdef CONFIG_SML_MQTT_CLI_SETTINGS_PERSISTENT_SUBS
	/* Drop persisted subs whose qos is disabled in this build. Runs only
	 * when subs were touched in this batch — order-independent vs the
	 * topic/qos h_set arrival sequence within the batch. */
	if (g_dirty_mask & SML_MQTT_DIRTY_SUBS) {
		sml_mqtt_settings_subs_validate_qos();
	}
#endif

	if (g_dirty_mask == 0 && !g_force_reload) {
		return 0;
	}

	bool force = g_force_reload;
	g_force_reload = false;

	int decision;
	if (force) {
		decision = SML_MQTT_HOT_RELOAD;
	} else if (g_policy_fn) {
		decision = g_policy_fn(g_dirty_mask, g_policy_ctx);
	} else {
		decision = SML_MQTT_APPLY_NEXT_BOOT;
	}

	switch (decision) {
	case SML_MQTT_APPLY_NEXT_BOOT:
		LOG_DBG("commit: apply-next-boot, mask=0x%x", g_dirty_mask);
		g_dirty_mask = 0;
		return 0;

	case SML_MQTT_REJECT:
		LOG_INF("commit: policy rejected mask=0x%x; rolling back", g_dirty_mask);
		g_cfg = g_snapshot;
#ifdef CONFIG_SML_MQTT_CLI_SETTINGS_PERSISTENT_SUBS
		sml_mqtt_settings_subs_rollback();
#endif
		g_dirty_mask = 0;
		return -EPERM;

	case SML_MQTT_HOT_RELOAD: {
		uint32_t mask_for_hook = g_dirty_mask;
		LOG_DBG("commit: hot-reload mask=0x%x", mask_for_hook);
		g_dirty_mask = 0;
		return sml_mqtt_settings_apply_hot_reload(mask_for_hook);
	}

	default:
		LOG_WRN("commit: policy returned unknown decision %d; treating as apply-next-boot",
			decision);
		g_dirty_mask = 0;
		return 0;
	}
}

/* Called by mqtt_settings_subs.cpp from public add/remove APIs so the
 * subs TU participates in the reload pipeline without exporting
 * g_dirty_mask. */
extern "C" void sml_mqtt_settings_mark_subs_dirty(void)
{
	snapshot_if_clean();
	g_dirty_mask |= SML_MQTT_DIRTY_SUBS;
}

} /* anonymous namespace */

SETTINGS_STATIC_HANDLER_DEFINE(sml_mqtt_cli_settings,
			       SML_MQTT_SETTINGS_TREE,
			       mqtt_settings_get,
			       mqtt_settings_set,
			       mqtt_settings_commit,
			       mqtt_settings_export);

/* --- public C getters --------------------------------------------------- */

extern "C" const char *sml_mqtt_settings_get_host(void)          { return g_cfg.host; }
extern "C" uint16_t    sml_mqtt_settings_get_port(void)          { return g_cfg.port; }
extern "C" bool        sml_mqtt_settings_get_use_tls(void)       { return g_cfg.use_tls; }
extern "C" const char *sml_mqtt_settings_get_client_id(void)     { return g_cfg.client_id; }
extern "C" uint16_t    sml_mqtt_settings_get_keepalive_sec(void) { return g_cfg.keepalive_sec; }
extern "C" bool        sml_mqtt_settings_get_enabled(void)       { return g_cfg.enabled; }

/* --- public C setters --------------------------------------------------- */
/* settings_save_one returns -ENOENT when no backend is registered
 * (SETTINGS_NONE) — that's "no persistence configured", not a real
 * failure, so we normalise it to 0. The shadow change still took effect. */

static int persist(const char *name, const void *val, size_t len)
{
	int rc = settings_save_one(name, val, len);
	return (rc == -ENOENT) ? 0 : rc;
}

extern "C" int sml_mqtt_settings_set_host(const char *host)
{
	if (host == nullptr) {
		return -EINVAL;
	}
	size_t len = strlen(host);
	if (len >= sizeof(g_cfg.host)) {
		return -ENOMEM;
	}
	snapshot_if_clean();
	memcpy(g_cfg.host, host, len + 1);
	g_dirty_mask |= SML_MQTT_DIRTY_HOST;
	return persist("mqtt/cfg/host", host, len);
}

extern "C" int sml_mqtt_settings_set_port(uint16_t port)
{
	snapshot_if_clean();
	g_cfg.port = port;
	g_dirty_mask |= SML_MQTT_DIRTY_PORT;
	return persist("mqtt/cfg/port", &port, sizeof(port));
}

extern "C" int sml_mqtt_settings_set_use_tls(bool use_tls)
{
	snapshot_if_clean();
	g_cfg.use_tls = use_tls;
	g_dirty_mask |= SML_MQTT_DIRTY_USE_TLS;
	return persist("mqtt/cfg/use_tls", &use_tls, sizeof(use_tls));
}

extern "C" int sml_mqtt_settings_set_client_id(const char *client_id)
{
	if (client_id == nullptr) {
		return -EINVAL;
	}
	size_t len = strlen(client_id);
	if (len >= sizeof(g_cfg.client_id)) {
		return -ENOMEM;
	}
	snapshot_if_clean();
	memcpy(g_cfg.client_id, client_id, len + 1);
	g_dirty_mask |= SML_MQTT_DIRTY_CLIENT_ID;
	return persist("mqtt/cfg/client_id", client_id, len);
}

extern "C" int sml_mqtt_settings_set_keepalive_sec(uint16_t keepalive_sec)
{
	snapshot_if_clean();
	g_cfg.keepalive_sec = keepalive_sec;
	g_dirty_mask |= SML_MQTT_DIRTY_KEEPALIVE_SEC;
	return persist("mqtt/cfg/keepalive_sec", &keepalive_sec, sizeof(keepalive_sec));
}

extern "C" int sml_mqtt_settings_set_enabled(bool enabled)
{
	snapshot_if_clean();
	g_cfg.enabled = enabled;
	g_dirty_mask |= SML_MQTT_DIRTY_ENABLED;
	return persist("mqtt/cfg/enabled", &enabled, sizeof(enabled));
}

/* --- public C reload-pipeline API --------------------------------------- */

extern "C" void sml_mqtt_settings_set_reload_policy(sml_mqtt_reload_policy_fn fn,
						    void *user_ctx)
{
	g_policy_fn  = fn;
	g_policy_ctx = user_ctx;
}

extern "C" uint32_t sml_mqtt_settings_dirty_mask(void)
{
	return g_dirty_mask;
}

extern "C" int sml_mqtt_settings_commit(void)
{
	/* Route through Zephyr's settings_commit so future modules
	 * registered under other trees also get their h_commit called. */
	return settings_commit();
}

extern "C" int sml_mqtt_settings_trigger_reload(void)
{
	g_force_reload = true;
	return sml_mqtt_settings_commit();
}

#ifdef CONFIG_ZTEST
extern "C" void sml_mqtt_settings_reset_cfg_for_tests(void)
{
	g_cfg           = make_default_cfg();
	g_snapshot      = cfg_shadow{};
	g_dirty_mask    = 0;
	g_force_reload  = false;
	g_policy_fn     = nullptr;
	g_policy_ctx    = nullptr;
	g_loaded_schema = 0;
#ifdef CONFIG_SML_MQTT_CLI_SETTINGS_PERSISTENT_SUBS
	sml_mqtt_settings_subs_reset();
#endif
}

extern "C" int sml_mqtt_settings_export_for_tests(
	int (*cb)(const char *name, const void *val, size_t val_len))
{
	return mqtt_settings_export(cb);
}
#endif

/* --- C++ thin wrappers -------------------------------------------------- */

namespace sml_mqtt_cli {

const char *mqtt_settings::host() const noexcept          { return sml_mqtt_settings_get_host(); }
uint16_t    mqtt_settings::port() const noexcept          { return sml_mqtt_settings_get_port(); }
bool        mqtt_settings::use_tls() const noexcept       { return sml_mqtt_settings_get_use_tls(); }
const char *mqtt_settings::client_id() const noexcept     { return sml_mqtt_settings_get_client_id(); }
uint16_t    mqtt_settings::keepalive_sec() const noexcept { return sml_mqtt_settings_get_keepalive_sec(); }
bool        mqtt_settings::enabled() const noexcept       { return sml_mqtt_settings_get_enabled(); }

int mqtt_settings::set_host(const char *h) noexcept            { return sml_mqtt_settings_set_host(h); }
int mqtt_settings::set_port(uint16_t p) noexcept               { return sml_mqtt_settings_set_port(p); }
int mqtt_settings::set_use_tls(bool v) noexcept                { return sml_mqtt_settings_set_use_tls(v); }
int mqtt_settings::set_client_id(const char *id) noexcept      { return sml_mqtt_settings_set_client_id(id); }
int mqtt_settings::set_keepalive_sec(uint16_t s) noexcept      { return sml_mqtt_settings_set_keepalive_sec(s); }
int mqtt_settings::set_enabled(bool e) noexcept                { return sml_mqtt_settings_set_enabled(e); }

void mqtt_settings::set_reload_policy(reload_policy_fn fn, void *ctx) noexcept
{
	sml_mqtt_settings_set_reload_policy(fn, ctx);
}
uint32_t mqtt_settings::dirty_mask() const noexcept  { return sml_mqtt_settings_dirty_mask(); }
int      mqtt_settings::commit() noexcept            { return sml_mqtt_settings_commit(); }
int      mqtt_settings::trigger_reload() noexcept    { return sml_mqtt_settings_trigger_reload(); }

#ifdef CONFIG_SML_MQTT_CLI_SETTINGS_PERSISTENT_SUBS
extern "C" size_t sml_mqtt_settings_subs_copy_into(
	const char **out_topics, uint8_t *out_qos, size_t out_cap);
#endif

size_t mqtt_settings::subscriptions(subscription_view *out, size_t out_cap) const noexcept
{
#ifdef CONFIG_SML_MQTT_CLI_SETTINGS_PERSISTENT_SUBS
	if (out == nullptr || out_cap == 0) {
		return 0;
	}
	/* Single TU-local walk, populated directly into the caller's view. */
	const char *topics[CONFIG_SML_MQTT_CLI_SETTINGS_MAX_PERSIST_SUBS];
	uint8_t     qoss[CONFIG_SML_MQTT_CLI_SETTINGS_MAX_PERSIST_SUBS];
	const size_t cap = (out_cap < ARRAY_SIZE(topics)) ? out_cap : ARRAY_SIZE(topics);
	size_t n = sml_mqtt_settings_subs_copy_into(topics, qoss, cap);
	for (size_t i = 0; i < n; i++) {
		out[i].topic = topics[i];
		out[i].qos   = qoss[i];
	}
	return n;
#else
	ARG_UNUSED(out);
	ARG_UNUSED(out_cap);
	return 0;
#endif
}

int mqtt_settings::add_subscription(const char *topic, uint8_t qos) noexcept
{
	return sml_mqtt_settings_add_subscription(topic, qos);
}

int mqtt_settings::remove_subscription(const char *topic) noexcept
{
	return sml_mqtt_settings_remove_subscription(topic);
}

} /* namespace sml_mqtt_cli */
