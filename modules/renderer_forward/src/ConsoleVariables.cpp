// The forward renderer's console variables (UE5 r.* CVars): rendering
// settings changed while the game runs, from the console, --exec, or code,
// instead of editing renderer.* in the configuration and restarting.
//
// Each starts from its renderer.* configuration key, so the configuration
// stays the place for startup values. Post-processing CVars set the defaults
// that PostProcessVolumes then blend over.

#include "ForwardRenderer.hpp"

#include <phi/core/Console.hpp>
#include <phi/core/Log.hpp>

#include <algorithm>
#include <array>
#include <string_view>

namespace phi::forward {
namespace {

struct FloatVariable {
    std::string_view name;
    std::string_view configKey;
    f32 fallback;
    f32 min;
    f32 max;
    std::string_view description;
};

struct BoolVariable {
    std::string_view name;
    std::string_view configKey;
    bool fallback;
    std::string_view description;
};

constexpr std::array kFloats = {
    FloatVariable{"r.exposure", "renderer.exposure", 1.0f, 0.0f, 64.0f, "Scene light multiplier before tone mapping"},
    FloatVariable{"r.bloom.intensity", "renderer.bloom_intensity", 0.04f, 0.0f, 1.0f, "Share of glow in the image"},
    FloatVariable{"r.ssao.intensity", "renderer.ssao_intensity", 0.5f, 0.0f, 1.0f, "Ambient occlusion strength"},
    FloatVariable{"r.ssao.radius", "renderer.ssao_radius", 0.5f, 0.05f, 5.0f, "Ambient occlusion radius (m)"},
    FloatVariable{"r.ssr.intensity", "renderer.ssr_intensity", 0.5f, 0.0f, 1.0f, "Screen-space reflection strength"},
    FloatVariable{"r.ssr.max_distance", "renderer.ssr_max_distance", 15.0f, 0.5f, 200.0f,
                  "Screen-space reflection ray length (m)"},
    FloatVariable{"r.dof.focus_distance", "renderer.dof_focus_distance", 10.0f, 0.1f, 1000.0f,
                  "Depth of field focal plane (m)"},
    FloatVariable{"r.dof.focus_range", "renderer.dof_focus_range", 5.0f, 0.0f, 1000.0f,
                  "Depth around the focal plane kept sharp (m)"},
    FloatVariable{"r.dof.max_blur", "renderer.dof_max_blur", 6.0f, 0.0f, 32.0f, "Largest bokeh radius (pixels)"},
    FloatVariable{"r.vignette", "renderer.vignette", 0.0f, 0.0f, 1.0f, "Darkening toward the corners"},
    FloatVariable{"r.saturation", "renderer.saturation", 1.0f, 0.0f, 4.0f, "Color saturation (1 = neutral)"},
    FloatVariable{"r.contrast", "renderer.contrast", 1.0f, 0.0f, 4.0f, "Contrast around mid-gray (1 = neutral)"},
    FloatVariable{"r.chromatic_aberration", "renderer.chromatic_aberration", 0.0f, 0.0f, 1.0f,
                  "Color fringes toward the edges"},
    FloatVariable{"r.sharpen", "renderer.sharpen", 0.0f, 0.0f, 1.0f,
                  "Contrast Adaptive Sharpening intensity"},
    FloatVariable{"r.shadow_distance", "renderer.shadow_distance", 100.0f, 1.0f, 1000.0f,
                  "Sun shadows are drawn up to this distance (m)"},
};

constexpr std::array kBools = {
    BoolVariable{"r.bloom", "renderer.bloom", true, "Glow around bright light"},
    BoolVariable{"r.ssao", "renderer.ssao", false, "Screen-space ambient occlusion"},
    BoolVariable{"r.ssr", "renderer.ssr", false, "Screen-space reflections"},
    BoolVariable{"r.dof", "renderer.dof", false, "Depth of field"},
    BoolVariable{"r.auto_exposure", "renderer.auto_exposure", false, "Eye adaptation to the scene's brightness"},
    BoolVariable{"r.fxaa", "", true, "Fast approximate anti-aliasing"},
    BoolVariable{"r.shadows", "renderer.shadows", true, "Sun and spot light shadows"},
};

constexpr std::array<std::string_view, 4> kToneMappers = {"aces", "agx", "reinhard", "none"};

render::ToneMapper toneMapperNamed(std::string_view name) {
    if (name == "agx") {
        return render::ToneMapper::AgX;
    }
    if (name == "reinhard") {
        return render::ToneMapper::Reinhard;
    }
    if (name == "none") {
        return render::ToneMapper::None;
    }
    return render::ToneMapper::Aces;
}

}  // namespace

void ForwardRenderer::registerConsoleVariables() {
    console_ = engine_.services().tryGet<Console>();
    if (console_ == nullptr) {
        return;  // an engine without a console (some tests): settings stay as configured
    }
    const Config& config = engine_.config();
    const auto keep = [this](std::string_view name, bool registered) {
        if (!registered) {
            log::warn("renderer", "console variable {} is already registered", name);
            return false;
        }
        cvarNames_.emplace_back(name);
        return true;
    };

    for (const FloatVariable& variable : kFloats) {
        const f32 initial = std::clamp(
            static_cast<f32>(config.getFloat(variable.configKey, variable.fallback)), variable.min, variable.max);
        if (!keep(variable.name, console_->registerFloat(std::string(variable.name), initial,
                                                         std::string(variable.description)))) {
            continue;
        }
        console_->addValidator(variable.name, [variable](const CVarValue& value) -> Result<> {
            const f32 number = std::get<f32>(value);
            if (number < variable.min || number > variable.max) {
                return fail("{} must be between {} and {}", variable.name, variable.min, variable.max);
            }
            return {};
        });
    }
    for (const BoolVariable& variable : kBools) {
        bool initial = variable.configKey.empty() ? variable.fallback
                                                  : config.getBool(variable.configKey, variable.fallback);
        if (variable.name == "r.fxaa") {
            const auto mode = config.getString("renderer.antialiasing", "fxaa");
            initial = mode != "none" && mode != "taa";
        }
        keep(variable.name,
             console_->registerBool(std::string(variable.name), initial, std::string(variable.description)));
    }
    // The shadow map is only made when shadows are on at startup.
    if (shadowMapSize_ <= 1) {
        console_->addValidator("r.shadows", [](const CVarValue& value) -> Result<> {
            if (std::get<bool>(value)) {
                return fail("r.shadows: start with renderer.shadows=true to turn shadows on");
            }
            return {};
        });
    }

    const std::string tonemap = config.getString("renderer.tonemap", "aces");
    const bool knownTonemap = std::ranges::find(kToneMappers, std::string_view(tonemap)) != kToneMappers.end();
    if (keep("r.tonemap", console_->registerString("r.tonemap", knownTonemap ? tonemap : "aces",
                                                   "Tone mapper: aces | agx | reinhard | none"))) {
        console_->addValidator("r.tonemap", [](const CVarValue& value) -> Result<> {
            const std::string& name = std::get<std::string>(value);
            if (std::ranges::find(kToneMappers, std::string_view(name)) == kToneMappers.end()) {
                return fail("unknown tone mapper '{}' (aces, agx, reinhard or none)", name);
            }
            return {};
        });
    }

    for (const std::string& name : cvarNames_) {
        console_->onChanged(name, [this](const CVarValue&) { applyConsoleVariables(); });
    }
    applyConsoleVariables();
}

void ForwardRenderer::unregisterConsoleVariables() {
    if (console_ != nullptr) {
        for (const std::string& name : cvarNames_) {
            console_->remove(name);
        }
    }
    cvarNames_.clear();
    console_ = nullptr;
}

void ForwardRenderer::applyConsoleVariables() {
    const Console& console = *console_;
    shadowsEnabled_ = console.getBool("r.shadows", shadowsEnabled_) && shadowMapSize_ > 1;
    shadowDistance_ = console.getFloat("r.shadow_distance", shadowDistance_);
    if (!hdr_) {
        return;  // no post pass to set up
    }
    PostProcess::Settings settings = postProcess_.settings();
    render::PostProcessSettings& post = settings.defaults;
    post.exposure = console.getFloat("r.exposure", post.exposure);
    post.toneMapper = toneMapperNamed(console.getString("r.tonemap", "aces"));
    post.bloomIntensity = console.getBool("r.bloom") ? console.getFloat("r.bloom.intensity") : 0.0f;
    post.ssaoIntensity = console.getBool("r.ssao") ? console.getFloat("r.ssao.intensity") : 0.0f;
    post.ssaoRadius = console.getFloat("r.ssao.radius", post.ssaoRadius);
    post.ssrIntensity = console.getBool("r.ssr") ? console.getFloat("r.ssr.intensity") : 0.0f;
    post.ssrMaxDistance = console.getFloat("r.ssr.max_distance", post.ssrMaxDistance);
    post.dofMaxBlur = console.getBool("r.dof") ? console.getFloat("r.dof.max_blur") : 0.0f;
    post.dofFocusDistance = console.getFloat("r.dof.focus_distance", post.dofFocusDistance);
    post.dofFocusRange = console.getFloat("r.dof.focus_range", post.dofFocusRange);
    post.autoExposure = console.getBool("r.auto_exposure", post.autoExposure);
    post.vignette = console.getFloat("r.vignette", post.vignette);
    post.saturation = console.getFloat("r.saturation", post.saturation);
    post.contrast = console.getFloat("r.contrast", post.contrast);
    post.chromaticAberration = console.getFloat("r.chromatic_aberration", post.chromaticAberration);
    post.sharpen = console.getFloat("r.sharpen", post.sharpen);
    settings.antialiasing = console.getBool("r.fxaa", settings.antialiasing);
    postProcess_.setSettings(settings);
}

}  // namespace phi::forward
