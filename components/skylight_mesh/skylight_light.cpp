#include "skylight_light.h"

#ifdef USE_LIGHT

#include "esphome/core/log.h"

namespace esphome::skylight_mesh {

static const char *const TAG = "skylight_mesh.light";

void PresetEffect::start() {
  if (this->light_->should_send_preset(this->number_))
    this->light_->hub()->preset(this->number_);
}

light::LightTraits SkylightLight::get_traits() {
  light::LightTraits traits;
  traits.set_supported_color_modes({light::ColorMode::ON_OFF});
  return traits;
}

void SkylightLight::setup_state(light::LightState *state) {
  this->state_ = state;
  // The six presets are fixed, so the effects are built here rather than in YAML.
  static light::LightEffect *effects[PRESET_COUNT];
  for (uint8_t i = 0; i < PRESET_COUNT; i++)
    effects[i] = new PresetEffect(PRESET_NAMES[i], i + 1, this);  // NOLINT: lives as long as the device
  state->add_effects(effects, PRESET_COUNT);
}

void SkylightLight::write_state(light::LightState *state) {
  bool on;
  state->current_values_as_binary(&on);
  if (on == this->known_on_)
    return;  // already true for the lamp (for example the state we just received from it)
  this->known_on_ = on;
  this->hub_->set_power(on);
}

void SkylightLight::lamp_state(bool on) {
  if (this->state_ == nullptr)
    return;
  bool shown;
  this->state_->current_values_as_binary(&shown);
  this->known_on_ = on;
  if (shown == on && this->state_->remote_values.is_on() == on)
    return;
  ESP_LOGD(TAG, "Showing lamp as %s", on ? "on" : "off");
  auto call = this->state_->make_call();
  call.set_state(on);
  call.perform();
}

void SkylightLight::lamp_preset(uint8_t number) {
  if (this->state_ == nullptr || number < 1 || number > PRESET_COUNT)
    return;
  this->known_on_ = true;  // a preset switches the lamp on
  auto call = this->state_->make_call();
  call.set_state(true);
  if (this->state_->get_effect_name() != StringRef(PRESET_NAMES[number - 1])) {
    this->silent_preset_ = number;
    call.set_effect(PRESET_NAMES[number - 1]);
  }
  call.perform();
}

bool SkylightLight::should_send_preset(uint8_t number) {
  if (this->silent_preset_ == number) {
    this->silent_preset_ = 0;
    return false;
  }
  this->silent_preset_ = 0;
  return true;
}

}  // namespace esphome::skylight_mesh

#endif  // USE_LIGHT
