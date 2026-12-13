import esphome.codegen as cg
from esphome.components import light
import esphome.config_validation as cv
from esphome.types import ConfigType

from . import CONF_SKYLIGHT_MESH_ID, SkylightMesh, skylight_mesh_ns

DEPENDENCIES = ["skylight_mesh"]

SkylightLight = skylight_mesh_ns.class_("SkylightLight", light.LightOutput)

CONFIG_SCHEMA = light.light_schema(
    SkylightLight, light.LightType.BINARY, default_restore_mode="ALWAYS_OFF"
).extend(
    {
        cv.GenerateID(CONF_SKYLIGHT_MESH_ID): cv.use_id(SkylightMesh),
    }
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_SKYLIGHT_MESH_ID])
    var = await light.new_light(config, hub)
    cg.add(hub.set_light(var))
