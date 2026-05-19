# Copyright (c) 2026 Dean Sellers (dean@sellers.id.au)
# SPDX-License-Identifier: MIT

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(sml_mqtt_cli_settings_test)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

target_sources(app PRIVATE
  src/main.cpp
  src/test_smoke.cpp
  src/test_info_get.cpp
  src/test_state_get.cpp
  src/test_cfg_rw.cpp
  src/test_reload_policy.cpp
  src/test_sys_cookie_schema.cpp
  src/test_persistent_subs.cpp
  src/test_c_api_parity.c
  src/test_managed.cpp
)

zephyr_include_directories(../include)
