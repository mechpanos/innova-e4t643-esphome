"""Climate entity for an Innova fan coil (E4T643) on top of the decoder and the transmitter.

All the logic is in fancoil_decode.h / fancoil_tx.h / fancoil_ctl.h, which the YAML lists under `esphome: includes`.
Here there is only the declaration of the entity; the class lives in a single header so that it is compiled together
with them.
"""
import esphome.codegen as cg
from esphome.components import climate
import esphome.config_validation as cv

innova_fc_ns = cg.esphome_ns.namespace("innova_fc")
InnovaClimate = innova_fc_ns.class_("InnovaClimate", climate.Climate, cg.Component)

CONFIG_SCHEMA = climate.climate_schema(InnovaClimate).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    var = await climate.new_climate(config)
    await cg.register_component(var, config)
