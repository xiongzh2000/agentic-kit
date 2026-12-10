#pragma once
#include "driver/i2c_master.h"

/* Minimal AXP2101 PMIC init: enable the power rails the camera needs.
 * Must run before camera_init(). */
void axp2101_init(i2c_master_bus_handle_t bus);
