#pragma once

#include "esphome/core/defines.h"

#ifdef USE_LIGHT

#include "esphome/components/light/light_effect.h"
#include "esphome/components/light/light_output.h"
#include "esphome/components/light/light_state.h"
#include "skylight_mesh.h"

namespace esphome::skylight_mesh {

class SkylightLight;

/// One wall-panel preset, offered as a light effect. Starting it sends the preset to the lamp.
class PresetEffect : public light::LightEffect {
 public:
  PresetEffect(const char *name, uint8_t number, SkylightLight *light)
      : LightEffect(name), number_(number), light_(light) {}
  void start() override;
  void apply() override {}

 protected:
  uint8_t number_;
  SkylightLight *light_;
};

/// The Skylight as an on/off light with the six presets as effects.
///
/// Its state follows the lamp: the hub asks the lamp after every command and press, and once a minute.
class SkylightLight : public light::LightOutput {
 public:
  explicit SkylightLight(SkylightMesh *hub) : hub_(hub) {}

  light::LightTraits get_traits() override;
  void setup_state(light::LightState *state) override;
  void write_state(light::LightState *state) override;

  /// The lamp reported its on/off state (or lost power).
  void lamp_state(bool on);
  /// The wall panel selected a preset: show it without sending it again.
  void lamp_preset(uint8_t number);

  /// Called by a preset effect when it starts. False if the lamp already runs it (heard from the panel).
  bool should_send_preset(uint8_t number);
  SkylightMesh *hub() { return this->hub_; }

 protected:
  SkylightMesh *hub_;
  light::LightState *state_{nullptr};
  // What the lamp is, as far as we know; writes that match it send nothing. The light boots as off
  // (restore_mode ALWAYS_OFF) so nothing is sent at boot; the first answer from the lamp corrects it.
  bool known_on_{false};
  uint8_t silent_preset_{0};   // preset to show without sending
};

}  // namespace esphome::skylight_mesh

#endif  // USE_LIGHT
