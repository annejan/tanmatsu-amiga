// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
// Stand-in for the PC tests: what the port kit's badge_hid_host.h needs of
// the USB host's header.
#pragma once
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
typedef void* hid_host_device_handle_t;
typedef int   hid_host_driver_event_t;
