# Copyright (c) 2026 Dean Sellers (dean@sellers.id.au)
# SPDX-License-Identifier: MIT

if(CONFIG_LIB_SML_MQTT_CLI_SETTINGS)
  zephyr_include_directories(../include)

  zephyr_library_named(sml_mqtt_cli_settings)
  zephyr_library_sources(../src/mqtt_settings.cpp)

  # mqtt_settings_client.cpp is the only TU that includes <sml-mqtt-cli.hpp>.
  # It owns the bind() storage and provides the state-lookup hook that
  # overrides the weak fallback in mqtt_settings.cpp. Compiled only when
  # the runtime-state feature is requested.
  zephyr_library_sources_ifdef(CONFIG_SML_MQTT_CLI_SETTINGS_RUNTIME_STATE
    ../src/mqtt_settings_client.cpp)

  # Persistent subscriptions live in their own TU so they can be compiled
  # out entirely when not needed (saves shadow array RAM + handler code).
  zephyr_library_sources_ifdef(CONFIG_SML_MQTT_CLI_SETTINGS_PERSISTENT_SUBS
    ../src/mqtt_settings_subs.cpp)

  # Managed-mode helper. Includes the lib header (so no logging in this TU)
  # and is gated separately so apps that drive lifecycle themselves don't
  # pay for the wrapper.
  zephyr_library_sources_ifdef(CONFIG_SML_MQTT_CLI_SETTINGS_MANAGED
    ../src/mqtt_settings_managed.cpp)
endif()
