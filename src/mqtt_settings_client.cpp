/*
 * Copyright (c) 2026 Dean Sellers (dean@sellers.id.au)
 * SPDX-License-Identifier: MIT
 *
 * Client-coupled TU. Includes <sml-mqtt-cli.hpp> so it can call
 * mqtt_client::get_state() and (when AUTO_HOT_RELOAD=y) drive
 * disconnect/init/connect.
 *
 * Cannot LOG_MODULE_REGISTER or LOG_MODULE_DECLARE — the lib header
 * already emits LOG_MODULE_DECLARE(sml_mqtt_cli, ...) and two log
 * symbols in one TU is a redefinition error. This TU therefore does no
 * logging of its own. If logging from this layer ever becomes
 * necessary, add a third TU that includes neither side.
 *
 * Built only when CONFIG_SML_MQTT_CLI_SETTINGS_RUNTIME_STATE=y.
 */

#include <zephyr/kernel.h>

#include <cstring>
#include <errno.h>

#include <sml-mqtt-cli.hpp>
#include <sml-mqtt-cli-settings.hpp>

namespace {

sml_mqtt_cli::mqtt_client *g_bound_client = nullptr;

const char *map_state(const char *sm_state)
{
	if (strcmp(sm_state, "Disconnected") == 0) {
		return "disconnected";
	}
	if (strcmp(sm_state, "Connected") == 0) {
		return "connected";
	}
	return "busy";
}

} /* anonymous namespace */

extern "C" int sml_mqtt_settings_get_state_str(char *out, int cap)
{
	const char *s = g_bound_client
				? map_state(g_bound_client->get_state())
				: "unbound";
	const size_t n = strlen(s) + 1;
	if ((int)n > cap) {
		return -ENOMEM;
	}
	memcpy(out, s, n);
	return (int)n;
}

extern "C" int sml_mqtt_settings_bind(sml_mqtt_settings_client_handle_t client)
{
	g_bound_client = static_cast<sml_mqtt_cli::mqtt_client *>(client);
	return 0;
}

extern "C" void *sml_mqtt_settings_get_bound_client(void)
{
	return g_bound_client;
}

int sml_mqtt_cli::mqtt_settings::bind(sml_mqtt_cli::mqtt_client *client) noexcept
{
	g_bound_client = client;
	return 0;
}

#ifdef CONFIG_SML_MQTT_CLI_SETTINGS_AUTO_HOT_RELOAD
extern "C" int sml_mqtt_settings_apply_hot_reload(uint32_t dirty_mask)
{
	if (g_bound_client == nullptr) {
		return 0;
	}

	g_bound_client->disconnect();

	const uint32_t reinit_mask = SML_MQTT_DIRTY_CLIENT_ID | SML_MQTT_DIRTY_USE_TLS;
	if (dirty_mask & reinit_mask) {
		const char *cid = sml_mqtt_settings_get_client_id();
		if (cid && cid[0] != '\0') {
			int rc = g_bound_client->init(cid);
			if (rc) return rc;
		}
	}

	const char *host = sml_mqtt_settings_get_host();
	if (host && host[0] != '\0') {
		return g_bound_client->connect(host,
					       sml_mqtt_settings_get_port(),
					       sml_mqtt_settings_get_use_tls());
	}
	return 0;
}
#endif /* CONFIG_SML_MQTT_CLI_SETTINGS_AUTO_HOT_RELOAD */
