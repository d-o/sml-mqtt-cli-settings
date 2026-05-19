/*
 * Copyright (c) 2026 Dean Sellers (dean@sellers.id.au)
 * SPDX-License-Identifier: MIT
 *
 * ztest suite registrations for sml-mqtt-cli-settings.
 *
 * One suite per test file so the structure mirrors the phased plan
 * (Phase 0 smoke, Phase 1 read-only info+state, future writable cfg, etc.).
 */

#include <zephyr/ztest.h>

ZTEST_SUITE(sml_mqtt_settings_smoke,     NULL, NULL, NULL, NULL, NULL);
ZTEST_SUITE(sml_mqtt_settings_info_get,  NULL, NULL, NULL, NULL, NULL);
ZTEST_SUITE(sml_mqtt_settings_state_get, NULL, NULL, NULL, NULL, NULL);
/* cfg_rw and reload suites are declared inside their test files because
 * each registers a before-hook that resets module state. */
