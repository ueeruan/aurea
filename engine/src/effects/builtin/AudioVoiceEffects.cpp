// =============================================================================
//  Aurea / effects / builtin / AudioVoiceEffects.cpp
//
//  Efeitos de áudio pedidos pelos usuários: Mudador de voz (tom em semitons,
//  corpo, robô e rádio, com presets) e Nivelar volume (compressor). Aqui só a
//  declaração; o DSP mora em audio/AudioFx.cpp (FxKind::Voice / Leveler) e é o
//  mesmo na reprodução e no export.
// =============================================================================
#include "BuiltinEffects.hpp"

#include "aurea/audio/AudioEffects.hpp"

namespace aurea::builtin {
namespace {

class VoiceChanger final : public Effect {
public:
    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{audio::fx_keys::kVoice, "Mudador de voz", "Áudio", EffectClass::PerPixel};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("pitch", "Tom", 5.0f, -12.0f, 12.0f, kParamAnimatable, "st");
        p.typed_range(-24.0f, 24.0f);
        p.add_float("body", "Corpo", 0.0f, -100.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_float("robot", "Robô", 0.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_float("robot_tone", "Tom do robô", 60.0f, 20.0f, 400.0f, kParamAnimatable, "Hz");
        p.add_float("radio", "Rádio", 0.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_float("mix", "Mistura", 100.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
    }
    std::span<const EffectPreset> presets() const noexcept override {
        using namespace audio::fxp;
        static constexpr EffectPresetValue kDeep[] = {{kVoicePitch, -4}, {kVoiceBody, 25}, {kVoiceRobot, 0}, {kVoiceRobotTone, 60}, {kVoiceRadio, 0}, {kVoiceMix, 100}};
        static constexpr EffectPresetValue kHigh[] = {{kVoicePitch, 5}, {kVoiceBody, -20}, {kVoiceRobot, 0}, {kVoiceRobotTone, 60}, {kVoiceRadio, 0}, {kVoiceMix, 100}};
        static constexpr EffectPresetValue kSmall[] = {{kVoicePitch, 11}, {kVoiceBody, -35}, {kVoiceRobot, 0}, {kVoiceRobotTone, 60}, {kVoiceRadio, 0}, {kVoiceMix, 100}};
        static constexpr EffectPresetValue kMonster[] = {{kVoicePitch, -10}, {kVoiceBody, 60}, {kVoiceRobot, 15}, {kVoiceRobotTone, 32}, {kVoiceRadio, 0}, {kVoiceMix, 100}};
        static constexpr EffectPresetValue kRobot[] = {{kVoicePitch, 0}, {kVoiceBody, 0}, {kVoiceRobot, 85}, {kVoiceRobotTone, 60}, {kVoiceRadio, 20}, {kVoiceMix, 100}};
        static constexpr EffectPresetValue kRadioVoice[] = {{kVoicePitch, 0}, {kVoiceBody, 0}, {kVoiceRobot, 0}, {kVoiceRobotTone, 60}, {kVoiceRadio, 100}, {kVoiceMix, 100}};
        static const EffectPreset kPresets[] = {
            {"voice_deep", "Voz grossa", kDeep},   {"voice_high", "Voz fina", kHigh},   {"voice_small", "Esquilo", kSmall},
            {"voice_monster", "Monstro", kMonster}, {"voice_robot", "Robô", kRobot},     {"voice_radio", "Rádio", kRadioVoice},
        };
        return kPresets;
    }
    bool is_identity(const EffectEval&) const noexcept override { return true; }   // só áudio
};

class VolumeLeveler final : public Effect {
public:
    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{audio::fx_keys::kLeveler, "Nivelar volume", "Áudio", EffectClass::PerPixel};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("threshold", "Limiar", -24.0f, -60.0f, 0.0f, kParamAnimatable, "dB");
        p.typed_range(-80.0f, 0.0f);
        p.add_float("ratio", "Força", 4.0f, 1.0f, 20.0f, kParamAnimatable, ":1");
        p.typed_range(1.0f, 100.0f);
        p.add_float("knee", "Suavidade", 6.0f, 0.0f, 24.0f, kParamAnimatable, "dB");
        p.add_float("attack", "Ataque", 8.0f, 0.1f, 200.0f, kParamAnimatable, "ms");
        p.add_float("release", "Soltura", 160.0f, 10.0f, 2000.0f, kParamAnimatable, "ms");
        p.add_float("gain", "Ganho", 8.0f, 0.0f, 24.0f, kParamAnimatable, "dB");
        p.typed_range(-24.0f, 36.0f);
        p.add_float("mix", "Mistura", 100.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
    }
    bool is_identity(const EffectEval&) const noexcept override { return true; }   // só áudio
};

} // namespace

void register_audio_voice_effects(EffectRegistry& r) {
    (void)r.add(std::make_unique<VoiceChanger>());
    (void)r.add(std::make_unique<VolumeLeveler>());
}

} // namespace aurea::builtin
