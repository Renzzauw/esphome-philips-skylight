import esphome.codegen as cg
from esphome.components import binary_sensor
import esphome.config_validation as cv
from esphome.types import ConfigType

from . import CONF_SKYLIGHT_MESH_ID, SkylightMesh

DEPENDENCIES = ["skylight_mesh"]

# On while the lamp answers; off after three unanswered questions (power cut at the switch or breaker).
CONFIG_SCHEMA = binary_sensor.binary_sensor_schema(
    binary_sensor.BinarySensor, device_class="power", icon="mdi:power-plug"
).extend(
    {
        cv.GenerateID(CONF_SKYLIGHT_MESH_ID): cv.use_id(SkylightMesh),
    }
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_SKYLIGHT_MESH_ID])
    var = await binary_sensor.new_binary_sensor(config)
    cg.add(hub.set_power_sensor(var))
