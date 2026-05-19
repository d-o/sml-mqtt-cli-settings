/*
 * Copyright (c) 2026 Dean Sellers (dean@sellers.id.au)
 * SPDX-License-Identifier: MIT
 *
 * sml-mqtt-cli-settings: Zephyr Settings-API bridge for sml-mqtt-cli.
 *
 * Exposes the lib's runtime/static state and configuration through the
 * mqtt/ subtree of the Zephyr Settings API. See README.md for the
 * walkthrough; this header is the public surface.
 */

#ifndef SML_MQTT_CLI_SETTINGS_HPP
#define SML_MQTT_CLI_SETTINGS_HPP

#include <stdbool.h>
#include <stdint.h>

#include <zephyr/kernel.h>

#ifdef __cplusplus
extern "C" {
#endif

/* --- settings tree + system keys ---------------------------------------- */

#define SML_MQTT_SETTINGS_TREE "mqtt"
#define SML_MQTT_SETTINGS_SCHEMA_VERSION 1u
#define SML_MQTT_SETTINGS_RELOAD_COOKIE 0xA5A5A5A5u

#ifndef SML_MQTT_CLI_SETTINGS_VERSION
#define SML_MQTT_CLI_SETTINGS_VERSION "0.1.0"
#endif

/* --- reload pipeline ---------------------------------------------------- */

/* Bits set by h_set / the public setters for each cfg key. The mask is
 * passed to the reload-policy callback so the app can make fine-grained
 * decisions (e.g. accept port changes hot but reject client_id changes). */
#define SML_MQTT_DIRTY_HOST          (1u << 0)
#define SML_MQTT_DIRTY_PORT          (1u << 1)
#define SML_MQTT_DIRTY_USE_TLS       (1u << 2)
#define SML_MQTT_DIRTY_CLIENT_ID     (1u << 3)
#define SML_MQTT_DIRTY_KEEPALIVE_SEC (1u << 4)
#define SML_MQTT_DIRTY_ENABLED       (1u << 5)
#define SML_MQTT_DIRTY_SUBS          (1u << 6)

/* Reload-policy return values. */
#define SML_MQTT_APPLY_NEXT_BOOT 0
#define SML_MQTT_HOT_RELOAD      1
#define SML_MQTT_REJECT          2

typedef int (*sml_mqtt_reload_policy_fn)(uint32_t dirty_mask, void *user_ctx);

/* --- bind / state ------------------------------------------------------- */

typedef void *sml_mqtt_settings_client_handle_t;

int   sml_mqtt_settings_bind(sml_mqtt_settings_client_handle_t client);
void *sml_mqtt_settings_get_bound_client(void);

/* --- cfg getters / setters --------------------------------------------- */

const char *sml_mqtt_settings_get_host(void);
uint16_t    sml_mqtt_settings_get_port(void);
bool        sml_mqtt_settings_get_use_tls(void);
const char *sml_mqtt_settings_get_client_id(void);
uint16_t    sml_mqtt_settings_get_keepalive_sec(void);
bool        sml_mqtt_settings_get_enabled(void);

int sml_mqtt_settings_set_host(const char *host);
int sml_mqtt_settings_set_port(uint16_t port);
int sml_mqtt_settings_set_use_tls(bool use_tls);
int sml_mqtt_settings_set_client_id(const char *client_id);
int sml_mqtt_settings_set_keepalive_sec(uint16_t keepalive_sec);
int sml_mqtt_settings_set_enabled(bool enabled);

/* --- persistent subscriptions ------------------------------------------ */
/* All subs APIs are no-ops returning -ENOTSUP when
 * CONFIG_SML_MQTT_CLI_SETTINGS_PERSISTENT_SUBS is disabled. The C ABI is
 * always available so callers don't need ifdef'd call sites. */

size_t      sml_mqtt_settings_subscription_count(void);
const char *sml_mqtt_settings_subscription_topic_at(size_t idx);
uint8_t     sml_mqtt_settings_subscription_qos_at(size_t idx);
int         sml_mqtt_settings_add_subscription(const char *topic, uint8_t qos);
int         sml_mqtt_settings_remove_subscription(const char *topic);

/* --- reload pipeline API ----------------------------------------------- */

void sml_mqtt_settings_set_reload_policy(sml_mqtt_reload_policy_fn fn,
					 void *user_ctx);
uint32_t sml_mqtt_settings_dirty_mask(void);
int      sml_mqtt_settings_commit(void);
int      sml_mqtt_settings_trigger_reload(void);

#ifdef CONFIG_ZTEST
void sml_mqtt_settings_reset_cfg_for_tests(void);
int  sml_mqtt_settings_export_for_tests(
	int (*cb)(const char *name, const void *val, size_t val_len));
#endif

#ifdef __cplusplus
} /* extern "C" */
#endif

#ifdef __cplusplus

namespace sml_mqtt_cli {

class mqtt_client; /* defined in sml-mqtt-cli.hpp */

/* C++-side mirror of the C return-value contract. Use static_cast<int>(...)
 * when returning from a reload_policy_fn so the underlying ABI matches. */
enum class reload_action : int {
	apply_next_boot = SML_MQTT_APPLY_NEXT_BOOT,
	hot_reload      = SML_MQTT_HOT_RELOAD,
	reject          = SML_MQTT_REJECT,
};

using reload_policy_fn = sml_mqtt_reload_policy_fn;

class mqtt_settings {
public:
	mqtt_settings() = default;

	int bind(mqtt_client *client) noexcept;

	const char *host() const noexcept;
	uint16_t    port() const noexcept;
	bool        use_tls() const noexcept;
	const char *client_id() const noexcept;
	uint16_t    keepalive_sec() const noexcept;
	bool        enabled() const noexcept;

	int set_host(const char *host) noexcept;
	int set_port(uint16_t port) noexcept;
	int set_use_tls(bool use_tls) noexcept;
	int set_client_id(const char *client_id) noexcept;
	int set_keepalive_sec(uint16_t keepalive_sec) noexcept;
	int set_enabled(bool enabled) noexcept;

	void set_reload_policy(reload_policy_fn fn, void *user_ctx) noexcept;
	uint32_t dirty_mask() const noexcept;
	int commit() noexcept;
	int trigger_reload() noexcept;

	struct subscription_view {
		const char *topic;
		uint8_t     qos;
	};
	size_t subscriptions(subscription_view *out, size_t out_cap) const noexcept;
	int add_subscription(const char *topic, uint8_t qos) noexcept;
	int remove_subscription(const char *topic) noexcept;
};

/**
 * Managed-mode helper. One-call bring-up wrapper around mqtt_settings +
 * mqtt_client: load settings, bind for state reporting, and (if
 * mqtt/cfg/enabled is true) init the client, connect, re-subscribe to
 * every persisted topic. Compiled in when
 * CONFIG_SML_MQTT_CLI_SETTINGS_MANAGED=y.
 */
class mqtt_settings_managed {
public:
	mqtt_settings_managed() = default;

	int init(mqtt_client *client) noexcept;
	int run() noexcept;
};

} /* namespace sml_mqtt_cli */
#endif /* __cplusplus */

#endif /* SML_MQTT_CLI_SETTINGS_HPP */
