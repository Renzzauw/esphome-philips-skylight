"""Philips Skylight over Bluetooth Mesh: the ESP32 acts as an extra remote next to the wall panel."""

import esphome.codegen as cg
from esphome.components import esp32_ble
from esphome.components.esp32 import request_bluetooth, require_mbedtls_tls_extras
from esphome.components.esp32_ble import CONF_BLE_ID
import esphome.config_validation as cv
from esphome.const import CONF_ID
from esphome.types import ConfigType

AUTO_LOAD = ["esp32_ble"]
# esp32_ble_tracker does the scanning; without it nothing from the lamp or the panel is ever received.
DEPENDENCIES = ["esp32", "esp32_ble_tracker"]

CONF_SOURCE_ADDRESS = "source_address"
CONF_INITIAL_SEQUENCE = "initial_sequence"
CONF_POLL_INTERVAL = "poll_interval"
CONF_LAMP_ADDRESS = "lamp_address"
CONF_SKYLIGHT_MESH_ID = "skylight_mesh_id"

skylight_mesh_ns = cg.esphome_ns.namespace("skylight_mesh")
SkylightMesh = skylight_mesh_ns.class_("SkylightMesh", cg.Component)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(SkylightMesh),
        cv.GenerateID(CONF_BLE_ID): cv.use_id(esp32_ble.ESP32BLE),
        # Mesh unicast address the ESP32 sends from. Pair it with the lamp once (see README).
        # Every bridge near the same lamp needs its own address.
        cv.Required(CONF_SOURCE_ADDRESS): cv.All(cv.hex_int, cv.Range(min=0x0001, max=0x7FFF)),
        # Lowest sequence number to use. Only matters if the stored counter was erased.
        cv.Optional(CONF_INITIAL_SEQUENCE, default=1): cv.All(cv.hex_int, cv.Range(min=1, max=0xFFFFFF)),
        # How often to ask the lamp for its state when nothing happens.
        cv.Optional(CONF_POLL_INTERVAL, default="60s"): cv.All(
            cv.positive_time_period_milliseconds, cv.Range(min=cv.TimePeriod(seconds=10))
        ),
        # Optional: the lamp's own mesh address. When set, commands go only to that lamp instead of to every
        # Skylight in range. The log shows the address once the lamp has answered.
        cv.Optional(CONF_LAMP_ADDRESS): cv.All(cv.hex_int, cv.Range(min=0x0001, max=0x7FFF)),
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)

    parent = await cg.get_variable(config[CONF_BLE_ID])
    esp32_ble.register_gap_event_handler(parent, var)
    esp32_ble.register_gap_scan_event_handler(parent, var)

    cg.add(var.set_source_address(config[CONF_SOURCE_ADDRESS]))
    cg.add(var.set_initial_sequence(config[CONF_INITIAL_SEQUENCE]))
    cg.add(var.set_poll_interval(config[CONF_POLL_INTERVAL]))
    if CONF_LAMP_ADDRESS in config:
        cg.add(var.set_lamp_address(config[CONF_LAMP_ADDRESS]))

    request_bluetooth()
    # Mesh encryption is AES-CCM; ESPHome strips mbedTLS's CCM module unless a component asks for it.
    require_mbedtls_tls_extras(["CONFIG_MBEDTLS_CCM_C"])
