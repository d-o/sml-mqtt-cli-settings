/*
 * Copyright (c) 2026 Dean Sellers (dean@sellers.id.au)
 * SPDX-License-Identifier: MIT
 *
 * Managed-mode helper. One-call bring-up: load settings, bind for state
 * reporting, and (if mqtt/cfg/enabled and a host is configured) drive
 * client.init -> client.connect -> client.subscribe for every persisted
 * topic.
 *
 * Built only when CONFIG_SML_MQTT_CLI_SETTINGS_MANAGED=y.
 *
 * Includes <sml-mqtt-cli.hpp> so the same log-module-collision rule
 * documented in mqtt_settings_client.cpp applies: no LOG_MODULE_*
 * macros in this TU.
 *
 * No TU-local state: init() routes the bind through
 * sml_mqtt_settings_bind(), run() reads the bound pointer back via
 * sml_mqtt_settings_get_bound_client(). One canonical pointer,
 * mqtt_settings::bind() and mqtt_settings_managed::init() cannot drift.
 */

#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>
#include <zephyr/net/mqtt.h>

#include <cstring>
#include <errno.h>

#include <sml-mqtt-cli.hpp>
#include <sml-mqtt-cli-settings.hpp>

namespace sml_mqtt_cli {

int mqtt_settings_managed::init(mqtt_client *client) noexcept
{
	if (client == nullptr) {
		return -EINVAL;
	}
	return sml_mqtt_settings_bind(client);
}

int mqtt_settings_managed::run() noexcept
{
	auto *client = static_cast<mqtt_client *>(sml_mqtt_settings_get_bound_client());
	if (client == nullptr) {
		return -EINVAL;
	}

	/* settings_load returning -ENOENT means "no backend configured"
	 * (e.g. SETTINGS_NONE) — not a failure for managed-mode bring-up. */
	int rc = settings_load();
	if (rc != 0 && rc != -ENOENT) {
		return rc;
	}

	if (!sml_mqtt_settings_get_enabled()) {
		return 0;
	}

	const char *host = sml_mqtt_settings_get_host();
	if (host == nullptr || host[0] == '\0') {
		return 0;
	}

	const char *client_id = sml_mqtt_settings_get_client_id();
	if (client_id == nullptr || client_id[0] == '\0') {
		return -EINVAL;
	}

	rc = client->init(client_id);
	if (rc) {
		return rc;
	}

	rc = client->connect(host,
			     sml_mqtt_settings_get_port(),
			     sml_mqtt_settings_get_use_tls());
	if (rc) {
		return rc;
	}

	/* Re-subscribe to every persisted topic. First failure aborts so
	 * the app sees the connection is up but the topic list is
	 * incomplete and can retry or take other action. */
	const size_t n = sml_mqtt_settings_subscription_count();
	for (size_t i = 0; i < n; i++) {
		const char *topic = sml_mqtt_settings_subscription_topic_at(i);
		const uint8_t qos = sml_mqtt_settings_subscription_qos_at(i);
		rc = client->subscribe(topic, (enum mqtt_qos)qos);
		if (rc) {
			return rc;
		}
	}
	return 0;
}

} /* namespace sml_mqtt_cli */
