import esphome.codegen as cg
from esphome.components import event
import esphome.config_validation as cv
from esphome.types import ConfigType

from . import CONF_SKYLIGHT_MESH_ID, SkylightMesh

DEPENDENCIES = ["skylight_mesh"]

# Fired for each press on the wall panel.
EVENT_TYPES = [
    "power_toggle",
    "brighter",
    "dimmer",
    "refresh",
    "energize",
    "focus",
    "relax",
    "rest",
    "auto_rhythm",
]

CONFIG_SCHEMA = event.event_schema(
    event.Event, icon="mdi:gesture-tap-button", device_class="button"
).extend(
    {
        cv.GenerateID(CONF_SKYLIGHT_MESH_ID): cv.use_id(SkylightMesh),
    }
)


async def to_code(config: ConfigType) -> None:
    hub = await cg.get_variable(config[CONF_SKYLIGHT_MESH_ID])
    var = await event.new_event(config, event_types=EVENT_TYPES)
    cg.add(hub.set_panel_event(var))
