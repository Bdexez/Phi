// Sanctuary: an overgrown ancient stone sanctuary in a damp woodland clearing
// beside a meandering stream, right after rain at the golden hour.
//
//   ./sanctuary                                  35mm establishing shot (rule of thirds)
//   ./sanctuary --set sanctuary.sun_elevation=16 lower golden-hour angle
//   ./sanctuary --set sanctuary.preset=2         start on stream reflections shot
//
// Everything is built procedurally in code:
//   - Clearing heightfield with meandering stream, puddle basins & 4-map PBR terrain
//     (albedo, normals, wetness/roughness, AO baked in parallel on JobSystem)
//   - Weathered Romanesque/Celtic mossy archway, stepped wet stone dais, hooded
//     sentinel statue with sun-ring halo, fluted ruined pillars, tumbled walls,
//     stepping stones, creeping ivy curtains & gnarled tree roots
//   - Custom WaterFeature (animated multi-octave stream & rain-puddle ripples,
//     Schlick Fresnel, GGX sun glints, sky/canopy reflection, Beer-Lambert bed
//     absorption, CSM shadows, shoreline foam, height fog and screen-space refraction)
//   - Custom SanctuarySkyFeature (Rayleigh/Mie atmosphere + sunlit golden clouds)
//   - CSM raymarched golden light shafts through canopy
//   - Foliage Subsurface Scattering (backlit translucency) + GPU wind sway
//   - GPU compute golden dust motes + soft drifting stream mist particles
//   - ACES Filmic tone mapping, GTAO, TAA, CAS, Bloom and Vignette

#include "Meshes.hpp"
#include "Noise.hpp"
#include "Sky.hpp"
#include "Terrain.hpp"
#include "Textures.hpp"

#include <phi/app/Application.hpp>
#include <phi/core/Log.hpp>
#include <phi/editor/Editor.hpp>
#include <phi/particles/Particles.hpp>
#include <phi/render/DebugDraw.hpp>
#include <phi/scene/Components.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <numbers>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

using namespace phi;
using namespace sanctuary;

constexpr f32 kPi = std::numbers::pi_v<f32>;

struct CameraPreset {
    const char* name;
    Vec3 position;
    Vec3 target;
    f32 fovDeg;
    f32 focusDistance;
    f32 focusRange;
    f32 dofMaxBlur;
};

/// Builds a TRS matrix on the ground with optional surface alignment and scale.
Mat4 makeInstanceTransform(const Vec3& pos, f32 yaw, f32 pitch, f32 roll, const Vec3& scale) {
    Mat4 m = glm::translate(Mat4(1.0f), pos);
    m = glm::rotate(m, yaw, Vec3(0.0f, 1.0f, 0.0f));
    if (std::abs(pitch) > 1e-4f) {
        m = glm::rotate(m, pitch, Vec3(1.0f, 0.0f, 0.0f));
    }
    if (std::abs(roll) > 1e-4f) {
        m = glm::rotate(m, roll, Vec3(0.0f, 0.0f, 1.0f));
    }
    return glm::scale(m, scale);
}

class SanctuaryApp final : public app::Application {
protected:
    void onConfigure(Config& config) override {
        config.setDefault("window.title", "Phi Engine - Mossy Sanctuary (Golden Hour)");
        config.setDefault("jobs.threads", "2");
        config.setDefault("window.width", "1600");
        config.setDefault("window.height", "900");
        config.setDefault("renderer.hdr", "true");
        config.setDefault("renderer.tonemap", "aces");
        config.setDefault("renderer.antialiasing", "taa");
        config.setDefault("renderer.cache_far_shadows", "true");
        config.setDefault("renderer.depth_prepass", "true");
        config.setDefault("renderer.shadows", "true");
        config.setDefault("renderer.shadow_map_size", "2048");
        config.setDefault("renderer.shadow_distance", "75.0");
        config.setDefault("renderer.anisotropy", "16");
        config.setDefault("renderer.bloom", "true");
        config.setDefault("renderer.bloom_intensity", "0.042");
        config.setDefault("renderer.environment_map", "true");
        config.setDefault("renderer.volumetric", "true");
        config.setDefault("renderer.contact_shadows", "true");
        config.setDefault("renderer.ssao", "true");
        config.setDefault("renderer.ssao_intensity", "0.62");
        config.setDefault("renderer.ssao_radius", "0.65");
        config.setDefault("renderer.ssr", "false");
        config.setDefault("renderer.dof", "false");
        config.setDefault("renderer.dof_focus_distance", "16.5");
        config.setDefault("renderer.dof_focus_range", "14.0");
        config.setDefault("renderer.dof_max_blur", "0.0");
        config.setDefault("renderer.sharpen", "0.55");
    }

    Result<> onStart() override {
        const Config& cfg = engine().config();
        sunElevation_ = static_cast<f32>(std::clamp(cfg.getFloat("sanctuary.sun_elevation", 17.5), 10.0, 35.0));
        foliageDensity_ = static_cast<f32>(std::clamp(cfg.getFloat("sanctuary.foliage_density", 1.0), 0.1, 1.5));
        activePreset_ = static_cast<int>(std::clamp<i64>(cfg.getInt("sanctuary.preset", 1), 1, 6)) - 1;
        orbiting_ = cfg.getBool("sanctuary.orbit", true);
        showHud_ = cfg.getBool("sanctuary.hud", true);

        const std::filesystem::path assetsRoot = fs::executableDirectory() / "assets" / "sanctuary";
        engine().services().get<VirtualFileSystem>().mount("app", assetsRoot);

        auto& jobs = engine().services().get<JobSystem>();
        ecs::World& world = scene().world();

        // --- 1. Terrain & PBR Materials --------------------------------------
        const Vec2 sancXZ = clearing_.sanctuaryCenter();
        sanctuaryPos_ = Vec3(sancXZ.x, clearing_.height(sancXZ.x, sancXZ.y), sancXZ.y);
        const f32 sancYaw = glm::radians(-20.0f);

        // Compute stepping stone path across the stream first so the water shader
        // gets crisp ripple/foam hints around each stone!
        const std::array<Vec2, 7> stepOffsets = {{
            {-3.6f, 6.4f}, {-2.6f, 5.2f}, {-1.8f, 3.9f}, {-1.0f, 2.7f},
            {-0.3f, 1.5f}, {0.3f, 0.3f},  {0.9f, -0.8f},
        }};
        std::vector<Vec3> steppingCenters;
        for (const Vec2& p : stepOffsets) {
            const f32 gy = clearing_.height(p.x, p.y);
            const f32 y = std::max(gy - 0.04f, clearing_.waterLevel() - 0.11f);
            steppingCenters.emplace_back(p.x, y, p.y);
        }

        if (engine().services().has<render::IRenderer>()) {
            if (const auto res = buildRenderContent(jobs, world, sancYaw, steppingCenters); !res) {
                return res;
            }
        }

        // --- 2. Lighting, SkyLight IBL, HeightFog & PostProcessVolume --------
        sunEntity_ = scene().createEntity("Sun");
        skyLightEntity_ = scene().createEntity("SkyLight");
        fogEntity_ = scene().createEntity("MistFog");
        postEntity_ = scene().createEntity("GoldenHourPost");

        const AtmosphereRig rig = goldenHourAtmosphere(sunElevation_, 0.0f);
        world.emplace<render::DirectionalLight>(sunEntity_, rig.sun);
        world.emplace<render::SkyLight>(skyLightEntity_, rig.skyLight);
        world.emplace<render::ExponentialHeightFog>(fogEntity_, rig.fog);

        // Subtle warm bounced sunlight inside the mossy archway to emulate natural
        // stone-to-stone GI bounce where the 17° sunbeam strikes the altar & arch.
        {
            const ecs::Entity bounce = scene().createEntity("ArchBounceLight");
            world.get<scene::Transform>(bounce).position = sanctuaryPos_ + Vec3(-0.35f, 2.25f, 0.55f);
            world.emplace<render::PointLight>(bounce, render::PointLight{
                                                          .color = Vec3(1.0f, 0.62f, 0.28f),
                                                          .intensity = 1.05f,
                                                          .range = 6.5f,
                                                      });
        }
        // Subtle warm moss/water specular bounce just in front of the wet steps.
        {
            const ecs::Entity waterBounce = scene().createEntity("StreamBounce");
            world.get<scene::Transform>(waterBounce).position = Vec3(-1.4f, 0.55f, 3.6f);
            world.emplace<render::PointLight>(waterBounce, render::PointLight{
                                                               .color = Vec3(1.0f, 0.66f, 0.34f),
                                                               .intensity = 0.45f,
                                                               .range = 5.5f,
                                                           });
        }

        render::PostProcessVolume ppv;
        ppv.unbound = true;
        ppv.enabled = true;
        ppv.settings.toneMapper = render::ToneMapper::Aces;
        ppv.settings.exposure = 0.94f;
        ppv.settings.bloomIntensity = 0.042f;
        ppv.settings.vignette = 0.23f;
        ppv.settings.chromaticAberration = 0.0004f;
        ppv.settings.saturation = 1.06f;
        ppv.settings.contrast = 1.09f;
        ppv.settings.temperature = 0.04f;
        ppv.settings.tint = -0.02f;
        ppv.settings.ssaoIntensity = 0.64f;
        ppv.settings.ssaoRadius = 0.68f;
        ppv.settings.ssrIntensity = 0.0f;
        ppv.settings.dofFocusDistance = 16.5f;
        ppv.settings.dofFocusRange = 14.0f;
        ppv.settings.dofMaxBlur = 0.0f;
        ppv.settings.sharpen = 0.55f;
        world.emplace<render::PostProcessVolume>(postEntity_, ppv);

        // --- 3. Atmospheric Particles (Delicate Golden Dust Motes + Low Stream Mist) --
        {
            const ecs::Entity motes = scene().createEntity("GoldenDustMotes");
            world.get<scene::Transform>(motes).position = sanctuaryPos_ + Vec3(-0.6f, 2.2f, 1.8f);
            render::GpuParticleEmitter em;
            em.count = 160;
            em.spawnExtents = Vec3(5.8f, 2.4f, 5.8f);
            em.initialVelocity = Vec3(0.06f, 0.04f, 0.03f);
            em.velocitySpread = 0.10f;
            em.gravity = Vec3(0.0f, -0.01f, 0.0f);
            em.drag = 0.40f;
            em.turbulence = 0.38f;
            em.minLifetime = 4.5f;
            em.maxLifetime = 9.0f;
            em.startSize = 0.015f;
            em.endSize = 0.004f;
            em.startColor = Vec4(1.05f, 0.72f, 0.30f, 0.28f);
            em.endColor = Vec4(0.95f, 0.58f, 0.18f, 0.0f);
            em.additive = true;
            em.active = true;
            world.emplace<render::GpuParticleEmitter>(motes, em);
        }
        {
            const ecs::Entity mist = scene().createEntity("StreamMist");
            world.get<scene::Transform>(mist).position = Vec3(-1.2f, 0.25f, 3.8f);
            particles::ParticleEmitter em;
            em.rate = 6.0f;
            em.maxParticles = 45;
            em.lifetime = 6.5f;
            em.lifetimeVariance = 0.35f;
            em.direction = Vec3(0.45f, 0.12f, 0.85f);
            em.spread = glm::radians(38.0f);
            em.speed = 0.28f;
            em.speedVariance = 0.4f;
            em.emitRadius = 4.2f;
            em.gravity = Vec3(0.0f, 0.025f, 0.0f);
            em.drag = 0.18f;
            em.startColor = Vec4(0.95f, 0.78f, 0.56f, 0.045f);
            em.endColor = Vec4(0.82f, 0.76f, 0.72f, 0.0f);
            em.startSize = 1.6f;
            em.endSize = 3.6f;
            em.additive = false;
            em.seed = 42u;
            world.emplace<particles::ParticleEmitter>(mist, em);
        }

        // --- 4. Camera Presets (35mm & 50mm Full-Frame Focal Lengths) --------
        presets_ = {{
            // 1: Hero Rule-of-Thirds Shot (35mm ~ 38° vertical FOV):
            // Sanctuary archway on the right third (~63% X), gleaming rippling stream & wet
            // stepping stones sweeping unobstructed from lower-left foreground to the mossy steps!
            {"1 - Hero Rule of Thirds (35mm)", Vec3(-4.6f, 2.85f, 11.6f), sanctuaryPos_ + Vec3(-2.35f, 1.65f, 1.85f),
             38.0f, 16.2f, 15.0f, 0.0f},
            // 2: Low Stream & Reflections Shot (35mm):
            // Low cinematic angle right over the shimmering golden-lit stream & wet stepping stones!
            {"2 - Stream Reflections (35mm)", Vec3(-0.6f, 1.45f, 9.2f), sanctuaryPos_ + Vec3(-0.85f, 1.65f, 0.85f),
             38.0f, 13.4f, 12.5f, 0.0f},
            // 3: Sanctuary Altar & Wet Stone Detail (50mm ~ 27° vertical FOV):
            // Intimate portrait of the mossy altar, carved monolith, sun-ring, wet steps, roots & ferns.
            {"3 - Sanctuary Detail (50mm)", sanctuaryPos_ + Vec3(-3.8f, 1.95f, 5.9f),
             sanctuaryPos_ + Vec3(0.0f, 1.85f, -0.15f), 27.5f, 7.3f, 6.5f, 0.0f},
            // 4: Misty Clearing Overview (35mm):
            {"4 - Misty Clearing Overview (35mm)", Vec3(-9.2f, 6.2f, 15.8f), sanctuaryPos_ + Vec3(-0.3f, 1.1f, 1.2f),
             40.0f, 22.0f, 20.0f, 0.0f},
            {"5 - Ferns", Vec3(-4.6f, 2.85f, 11.6f), Vec3(-5.4f, 0.65f, 7.2f),
             23.0f, 4.9f, 4.0f, 0.0f},
            {"6 - Waterline", Vec3(-0.6f, 1.45f, 9.2f), Vec3(-0.8f, 0.0f, 4.7f),
             22.0f, 4.6f, 4.0f, 0.0f},
        }};

        cameraEntity_ = scene().createEntity("Camera");
        world.emplace<render::Camera>(cameraEntity_, render::Camera{
                                                         .verticalFov = glm::radians(38.0f),
                                                         .nearPlane = 0.1f,
                                                         .farPlane = 260.0f,
                                                         .primary = true,
                                                     });
        applyPreset(activePreset_);

        // Console command for quick sun elevation tweaking.
        console().registerCommand("sun", "Set golden-hour sun elevation in degrees (10..35): sun <deg>",
                                  [this](std::span<const std::string_view> args) -> std::string {
                                      if (args.empty()) {
                                          return std::format("sun elevation = {:.1f} deg", sunElevation_);
                                      }
                                      try {
                                          sunElevation_ = std::clamp(std::stof(std::string(args[0])), 10.0f, 35.0f);
                                          return std::format("sun elevation -> {:.1f} deg", sunElevation_);
                                      } catch (...) {
                                          return "usage: sun <degrees 10..35>";
                                      }
                                  });

        log::info("sanctuary", "sanctuary ready: {} entities (GPU wind, splatmapped terrain)", world.entityCount());
        return {};
    }

    void onUpdate(const FrameTime& time) override {
        const f32 dt = static_cast<f32>(time.unscaledDelta);
        elapsed_ += static_cast<f32>(time.delta);

        // Let the built-in F8 level editor own controls while open.
        const bool editing = levelEditor() != nullptr && levelEditor()->active();
        if (!editing) {
            handleInput(dt);
        }

        // Update animated golden-hour atmosphere (cloud drift, sun elevation).
        ecs::World& world = scene().world();
        const AtmosphereRig rig = goldenHourAtmosphere(sunElevation_, elapsed_);
        if (world.alive(sunEntity_)) {
            world.get<render::DirectionalLight>(sunEntity_) = rig.sun;
        }
        if (world.alive(skyLightEntity_)) {
            world.get<render::SkyLight>(skyLightEntity_) = rig.skyLight;
        }
        if (world.alive(fogEntity_)) {
            auto& fog = world.get<render::ExponentialHeightFog>(fogEntity_);
            fog = rig.fog;
            if (!sunbeams_) {
                fog.directionalInscatteringIntensity = 0;
            }
        }
        if (skyFeature_ != nullptr) {
            skyFeature_->constants = rig.sky;
        }
        if (waterFeature_ != nullptr) {
            waterFeature_->constants.params.x = 0.036f + windLevel_ * 0.014f;
        }

        // Update subtle cinematic breathing sway on the active preset unless the user moved freely.
        if (orbiting_ && !editing) {
            updateOrbitCamera();
        }

        if (!editing && showHud_) {
            drawHud(dt);
        }
    }

private:
    Result<> buildRenderContent(JobSystem& jobs, ecs::World& world, f32 sancYaw,
                                const std::vector<Vec3>& steppingCenters) {
        render::IRenderer& r = renderer();
        const AtmosphereRig initialRig = goldenHourAtmosphere(sunElevation_, 0.0f);

        // --- Custom Render Features: Sky and animated water ---
        {
            auto sky = std::make_unique<SanctuarySkyFeature>();
            sky->constants = initialRig.sky;
            skyFeature_ = sky.get();
            if (const auto ok = r.addFeature(std::move(sky)); !ok) {
                return ok;
            }
        }
        {
            auto water = std::make_unique<WaterFeature>(buildWaterMesh(clearing_, steppingCenters));
            waterFeature_ = water.get();
            if (const auto ok = r.addFeature(std::move(water)); !ok) {
                return ok;
            }
        }
        // --- Bake PBR Texture Sets in Parallel ---------------------------------
        const auto makePbrMat = [&](const PbrTextureSet& tex, f32 normalStr, f32 specular,
                                   render::MaterialDesc::Relief relief = render::MaterialDesc::Relief::Flat) {
            render::MaterialDesc m;
            m.albedo = r.createTexture(tex.albedo, render::TextureColorSpace::Srgb);
            m.normalMap = r.createTexture(tex.normal, render::TextureColorSpace::Linear);
            m.normalStrength = normalStr;
            m.relief = relief;
            m.metallicRoughnessMap = r.createTexture(tex.metallicRoughness, render::TextureColorSpace::Linear);
            m.occlusionMap = r.createTexture(tex.occlusion, render::TextureColorSpace::Linear);
            m.occlusionStrength = 0.9f;
            m.roughness = 1.0f;  // driven by metallicRoughnessMap G channel
            m.metallic = 0.0f;
            m.specular = specular;
            return r.createMaterial(m);
        };

        // 1. Splatmapped Multi-Layer Tiled PBR Terrain (1024x1024 splat/wetness/macro +
        //    4x 1024x1024 seamless tiled PBR detail layers = ~0.22 cm/texel close-up!).
        {
            TerrainRenderData terrainData;
            terrainData.mesh = clearing_.field().buildMesh(1.0f);
            terrainData.splatMaps = clearing_.bakeSplatMaps(1024, jobs);
            terrainData.layers[0] = makeTerrainDetailLayer(TerrainLayerKind::ForestHumus, 1024, 101u, jobs);
            terrainData.layers[1] = makeTerrainDetailLayer(TerrainLayerKind::WoodlandMoss, 1024, 211u, jobs);
            terrainData.layers[2] = makeTerrainDetailLayer(TerrainLayerKind::MeadowTurf, 1024, 307u, jobs);
            terrainData.layers[3] = makeTerrainDetailLayer(TerrainLayerKind::RiverPebbles, 1024, 409u, jobs);
            auto terrain = std::make_unique<TerrainFeature>(std::move(terrainData));
            if (const auto ok = r.addFeature(std::move(terrain)); !ok) {
                return ok;
            }
        }

        // 2. Sanctuary Stone Materials (2048x2048 hero limestone w/ sharp strata, Voronoi cracks,
        //    mineral grain & 3x3 Sobel normals + 1024x1024 natural monolithic boulders/stepping stones)
        const PbrTextureSet dryStoneTex = makeStonePbr(2048, 101u, 0.44f, 0.25f, jobs, /*ashlarJoints=*/true);
        const PbrTextureSet wetStoneTex = makeStonePbr(2048, 207u, 0.40f, 0.92f, jobs, /*ashlarJoints=*/true);
        const PbrTextureSet rockTex = makeStonePbr(1024, 331u, 0.66f, 0.55f, jobs, /*ashlarJoints=*/false);
        const PbrTextureSet wetRockTex = makeStonePbr(1024, 419u, 0.46f, 0.95f, jobs, /*ashlarJoints=*/false);

        const render::MaterialHandle mossyStoneMat = makePbrMat(dryStoneTex, 1.30f, 0.54f, render::MaterialDesc::Relief::Parallax);
        const render::MaterialHandle wetStoneMat = makePbrMat(wetStoneTex, 1.20f, 0.80f, render::MaterialDesc::Relief::Parallax);
        const render::MaterialHandle boulderMat = makePbrMat(rockTex, 1.25f, 0.52f, render::MaterialDesc::Relief::Rock);
        const render::MaterialHandle wetBoulderMat = makePbrMat(wetRockTex, 1.18f, 0.86f, render::MaterialDesc::Relief::Rock);

        // 3. Bark & Root Materials (1024x1024 crisp fibrous oak bark + 512x512 birch bark)
        const PbrTextureSet oakBarkTex = makeBarkPbr(1024, 503u, 0.62f, false, jobs);
        const PbrTextureSet birchBarkTex = makeBarkPbr(512, 607u, 0.24f, true, jobs);
        const render::MaterialHandle oakBarkMat = makePbrMat(oakBarkTex, 1.28f, 0.44f);
        const render::MaterialHandle birchBarkMat = makePbrMat(birchBarkTex, 1.12f, 0.40f);

        // 4. Crisp High-Res Foliage Textures (parallelized on JobSystem!) with GPU vertex wind!
        AlphaTextureSet oakLeafTex, goldenLeafTex, pineLeafTex, fernTex, ivyTex;
        ImageData grassTex, reedTex, fallenLeafTex;
        jobs.parallelFor(8, 1, [&](usize begin, usize end) {
            for (usize task = begin; task < end; ++task) {
                switch (task) {
                    case 0:
                        oakLeafTex = makeCanopyLeafTexture(701u, Vec3(0.018f, 0.062f, 0.012f),
                                                           Vec3(0.098f, 0.180f, 0.025f));
                        break;
                    case 1:
                        goldenLeafTex = makeCanopyLeafTexture(733u, Vec3(0.048f, 0.082f, 0.014f),
                                                              Vec3(0.248f, 0.175f, 0.028f));
                        break;
                    case 2:
                        pineLeafTex = makeCanopyLeafTexture(769u, Vec3(0.012f, 0.042f, 0.014f),
                                                            Vec3(0.044f, 0.098f, 0.028f));
                        break;
                    case 3:
                        fernTex = makeFernFrondTexture(811u);
                        break;
                    case 4:
                        ivyTex = makeIvyTexture(857u);
                        break;
                    case 5:
                        grassTex = makeGrassBladeTexture(0.22f);
                        break;
                    case 6:
                        reedTex = makeGrassBladeTexture(0.65f);
                        break;
                    case 7:
                        fallenLeafTex = makeFallenLeafTexture(919u);
                        break;
                    default:
                        break;
                }
            }
        });

        const auto makeFoliageMat = [&](const AlphaTextureSet& tex, f32 roughness, f32 specular, f32 sss,
                                        f32 windStrength, f32 cutoff) {
            render::MaterialDesc m;
            m.albedo = r.createTexture(tex.albedo, render::TextureColorSpace::Srgb);
            m.roughness = roughness;
            m.specular = specular;
            m.subsurface = sss;
            m.windStrength = windStrength;
            m.alphaMode = render::AlphaMode::Mask;
            m.alphaCutoff = cutoff;
            m.doubleSided = true;
            return r.createMaterial(m);
        };

        const render::MaterialHandle oakLeafMat = makeFoliageMat(oakLeafTex, 0.72f, 0.16f, 0.78f, 0.055f, 0.50f);
        const render::MaterialHandle goldenLeafMat = makeFoliageMat(goldenLeafTex, 0.70f, 0.16f, 0.82f, 0.060f, 0.50f);
        const render::MaterialHandle pineLeafMat = makeFoliageMat(pineLeafTex, 0.76f, 0.14f, 0.45f, 0.040f, 0.52f);
        const render::MaterialHandle fernMat = makeFoliageMat(fernTex, 0.66f, 0.18f, 0.85f, 0.16f, 0.48f);
        const render::MaterialHandle ivyMat = makeFoliageMat(ivyTex, 0.74f, 0.14f, 0.68f, 0.07f, 0.48f);

        render::MaterialDesc grassDesc;
        grassDesc.albedo = r.createTexture(grassTex, render::TextureColorSpace::Srgb);
        grassDesc.roughness = 0.70f;
        grassDesc.specular = 0.16f;
        grassDesc.subsurface = 0.65f;
        grassDesc.windStrength = 0.48f;
        grassDesc.doubleSided = true;
        const render::MaterialHandle grassMat = r.createMaterial(grassDesc);

        render::MaterialDesc reedDesc;
        reedDesc.albedo = r.createTexture(reedTex, render::TextureColorSpace::Srgb);
        reedDesc.roughness = 0.66f;
        reedDesc.specular = 0.18f;
        reedDesc.subsurface = 0.70f;
        reedDesc.windStrength = 0.24f;
        reedDesc.doubleSided = true;
        const render::MaterialHandle reedMat = r.createMaterial(reedDesc);

        render::MaterialDesc fallenDesc;
        fallenDesc.albedo = r.createTexture(fallenLeafTex, render::TextureColorSpace::Srgb);
        fallenDesc.roughness = 0.44f;
        fallenDesc.specular = 0.24f;
        fallenDesc.subsurface = 0.30f;
        fallenDesc.alphaMode = render::AlphaMode::Mask;
        fallenDesc.alphaCutoff = 0.48f;
        fallenDesc.doubleSided = true;
        const render::MaterialHandle fallenLeafMat = r.createMaterial(fallenDesc);

        // --- 5. Assemble the Mossy Stone Sanctuary Focal Architecture ----------
        const Mat4 sancRot = glm::rotate(Mat4(1.0f), sancYaw, Vec3(0.0f, 1.0f, 0.0f));
        const auto sancLocalToWorld = [&](const Vec3& local) {
            return sanctuaryPos_ + Vec3(sancRot * Vec4(local, 1.0f));
        };

        // Raised rain-slicked stepped stone dais.
        {
            const ecs::Entity dais = scene().createEntity("SanctuaryDais");
            auto& xf = world.get<scene::Transform>(dais);
            xf.position = sanctuaryPos_ - Vec3(0.0f, 0.06f, 0.0f);
            xf.rotation = glm::angleAxis(sancYaw, Vec3(0.0f, 1.0f, 0.0f));
            world.emplace<render::MeshRenderer>(dais, r.createMesh(makeSanctuaryDais()), wetStoneMat);
        }

        // Monumental mossy stone archway seated on the upper dais.
        {
            const ecs::Entity arch = scene().createEntity("SanctuaryArchway");
            auto& xf = world.get<scene::Transform>(arch);
            xf.position = sancLocalToWorld(Vec3(0.0f, 0.64f, 0.15f));
            xf.rotation = glm::angleAxis(sancYaw, Vec3(0.0f, 1.0f, 0.0f));
            world.emplace<render::MeshRenderer>(arch, r.createMesh(makeSanctuaryArchway()), mossyStoneMat);
        }

        // Central hooded stone guardian statue & sun-ring halo framed inside the arch!
        {
            const ecs::Entity statue = scene().createEntity("SanctuaryStatue");
            auto& xf = world.get<scene::Transform>(statue);
            xf.position = sancLocalToWorld(Vec3(0.0f, 0.65f, -0.55f));
            xf.rotation = glm::angleAxis(sancYaw + glm::radians(6.0f), Vec3(0.0f, 1.0f, 0.0f));
            world.emplace<render::MeshRenderer>(statue, r.createMesh(makeSanctuaryStatue()), mossyStoneMat);
        }

        // Flanking broken fluted pillars forming an ancient ruined sanctuary colonnade.
        struct PillarSpec {
            Vec3 localPos;
            f32 height;
            f32 yaw;
            f32 tilt;
            u32 seed;
            bool wet;
        };
        const std::array<PillarSpec, 5> pillars = {{
            {Vec3(-3.8f, 0.0f, 0.6f), 3.15f, 0.4f, 0.04f, 1101u, false},
            {Vec3(3.7f, 0.0f, 0.2f), 2.55f, 1.7f, -0.05f, 1102u, false},
            {Vec3(-4.5f, 0.0f, -2.5f), 2.05f, 2.4f, 0.06f, 1103u, false},
            {Vec3(4.3f, 0.0f, -2.9f), 3.45f, 0.9f, -0.03f, 1104u, false},
            // One fallen broken pillar half-sunk in the mossy grass near the stream bank!
            {Vec3(-3.4f, 0.26f, 3.2f), 2.10f, 0.65f, 1.44f, 1105u, true},
        }};
        for (usize i = 0; i < pillars.size(); ++i) {
            const PillarSpec& ps = pillars[i];
            const Vec3 wp = sancLocalToWorld(ps.localPos);
            const f32 gy = clearing_.height(wp.x, wp.z);
            const ecs::Entity ent = scene().createEntity(std::format("RuinedPillar_{}", i));
            auto& xf = world.get<scene::Transform>(ent);
            xf.position = Vec3(wp.x, gy - 0.08f + ps.localPos.y, wp.z);
            xf.rotation = glm::angleAxis(sancYaw + ps.yaw, Vec3(0.0f, 1.0f, 0.0f)) *
                          glm::angleAxis(ps.tilt, Vec3(0.0f, 0.0f, 1.0f));
            world.emplace<render::MeshRenderer>(ent, r.createMesh(makeBrokenPillar(ps.height, ps.seed)),
                                                ps.wet ? wetStoneMat : mossyStoneMat);
        }

        // Crumbled low mossy sanctuary perimeter walls.
        struct WallSpec {
            Vec3 localPos;
            f32 length;
            f32 height;
            f32 yaw;
            u32 seed;
        };
        const std::array<WallSpec, 3> walls = {{
            {Vec3(-3.9f, 0.0f, -1.1f), 2.7f, 1.35f, glm::radians(76.0f), 1201u},
            {Vec3(3.8f, 0.0f, -1.5f), 2.9f, 1.55f, glm::radians(-78.0f), 1202u},
            {Vec3(0.1f, 0.0f, -3.9f), 3.6f, 1.15f, glm::radians(4.0f), 1203u},
        }};
        for (usize i = 0; i < walls.size(); ++i) {
            const WallSpec& ws = walls[i];
            const Vec3 wp = sancLocalToWorld(ws.localPos);
            const ecs::Entity ent = scene().createEntity(std::format("RuinedWall_{}", i));
            auto& xf = world.get<scene::Transform>(ent);
            xf.position = Vec3(wp.x, clearing_.height(wp.x, wp.z) - 0.10f, wp.z);
            xf.rotation = glm::angleAxis(sancYaw + ws.yaw, Vec3(0.0f, 1.0f, 0.0f));
            world.emplace<render::MeshRenderer>(ent, r.createMesh(makeRuinedWall(ws.length, ws.height, ws.seed)),
                                                mossyStoneMat);
        }

        // Stepping stones leading diagonally across the glistening stream to the sanctuary steps.
        const render::MeshHandle stepMeshA = r.createMesh(makeSteppingStone(1301u));
        const render::MeshHandle stepMeshB = r.createMesh(makeSteppingStone(1309u));
        for (usize i = 0; i < steppingCenters.size(); ++i) {
            const ecs::Entity ent = scene().createEntity(std::format("SteppingStone_{}", i));
            auto& xf = world.get<scene::Transform>(ent);
            xf.position = steppingCenters[i] + Vec3(0.0f, 0.04f, 0.0f);
            xf.rotation = glm::angleAxis(static_cast<f32>(i) * 0.92f + 0.35f, Vec3(0.0f, 1.0f, 0.0f));
            xf.scale = Vec3(1.12f + 0.14f * std::sin(static_cast<f32>(i) * 1.7f), 1.15f, 1.12f);
            world.emplace<render::MeshRenderer>(ent, (i & 1) ? stepMeshA : stepMeshB, wetBoulderMat);
        }

        // Creeping & hanging ivy curtains draped over the archway cornice, piers & walls!
        {
            const render::MeshHandle ivyMeshLong = r.createMesh(makeIvyDrape(1401u, 0.85f, 1.85f));
            const render::MeshHandle ivyMeshShort = r.createMesh(makeIvyDrape(1409u, 0.72f, 1.25f));
            struct IvyPlace {
                Vec3 local;
                f32 yaw;
                bool longDrape;
            };
            const std::array<IvyPlace, 8> ivies = {{
                {Vec3(-1.62f, 5.45f, 0.72f), 0.08f, true},
                {Vec3(-0.85f, 5.25f, 0.68f), -0.05f, false},
                {Vec3(1.55f, 4.75f, 0.66f), -0.10f, true},
                {Vec3(-1.82f, 3.60f, 0.66f), 0.15f, false},
                {Vec3(1.78f, 3.35f, 0.66f), -0.14f, false},
                {Vec3(-0.15f, 5.38f, 0.76f), 0.0f, false},
                {Vec3(-3.82f, 2.85f, 0.98f), 0.35f, true},
                {Vec3(3.70f, 2.35f, 0.56f), -0.30f, false},
            }};
            std::vector<Mat4> longInst, shortInst;
            for (const IvyPlace& ip : ivies) {
                const Mat4 m = makeInstanceTransform(sancLocalToWorld(ip.local), sancYaw + ip.yaw, 0.0f, 0.0f, Vec3(1.0f));
                if (ip.longDrape) {
                    longInst.push_back(m);
                } else {
                    shortInst.push_back(m);
                }
            }
            addStaticBatch(world, "SanctuaryIvyLong", ivyMeshLong, ivyMat, std::move(longInst));
            addStaticBatch(world, "SanctuaryIvyShort", ivyMeshShort, ivyMat, std::move(shortInst));
        }

        // Exposed gnarled roots gripping the sanctuary steps, foreground oaks & boulders!
        {
            const render::MeshHandle rootA = r.createMesh(makeRootTendril(1501u, 2.8f, 0.13f));
            const render::MeshHandle rootB = r.createMesh(makeRootTendril(1517u, 2.2f, 0.10f));
            std::vector<Mat4> rootsA, rootsB;
            // Roots creeping onto the lower sanctuary dais corners & left ruined pillar.
            const std::array<std::pair<Vec3, f32>, 8> heroRoots = {{
                {sancLocalToWorld(Vec3(-3.3f, 0.08f, 2.4f)), sancYaw + 0.45f},
                {sancLocalToWorld(Vec3(-3.9f, 0.06f, 1.4f)), sancYaw - 0.15f},
                {sancLocalToWorld(Vec3(3.2f, 0.06f, 2.1f)), sancYaw + 2.55f},
                {sancLocalToWorld(Vec3(3.6f, 0.05f, -0.8f)), sancYaw + 3.10f},
                {Vec3(-5.8f, clearing_.height(-5.8f, 7.2f), 7.2f), -0.35f},
                {Vec3(-5.2f, clearing_.height(-5.2f, 8.4f), 8.4f), 0.55f},
                {Vec3(5.6f, clearing_.height(5.6f, 7.6f), 7.6f), 2.85f},
                {Vec3(4.9f, clearing_.height(4.9f, 6.2f), 6.2f), 2.15f},
            }};
            for (usize i = 0; i < heroRoots.size(); ++i) {
                const Mat4 m = makeInstanceTransform(heroRoots[i].first, heroRoots[i].second, 0.0f, 0.0f, Vec3(1.0f));
                ((i & 1) ? rootsB : rootsA).push_back(m);
            }
            addStaticBatch(world, "RootsA", rootA, oakBarkMat, std::move(rootsA), /*castShadows=*/false);
            addStaticBatch(world, "RootsB", rootB, oakBarkMat, std::move(rootsB), /*castShadows=*/false);
        }

        // --- 6. Foreground Framing Trees & Encircling Woodland Amphitheater ----
        struct TreeVariant {
            render::MeshHandle lowTrunk, lowFoliage;
            render::MeshHandle trunk;
            render::MeshHandle foliage;
            render::MaterialHandle trunkMat;
            render::MaterialHandle foliageMat;
            std::vector<Mat4> instances;
        };
        std::vector<TreeVariant> trees;
        const auto regTree = [&](TreeMesh tm, TreeMesh low, render::MaterialHandle tMat, render::MaterialHandle fMat) -> usize {
            trees.push_back({r.createMesh(low.trunk), r.createMesh(low.foliage), r.createMesh(tm.trunk), r.createMesh(tm.foliage), tMat, fMat, {}});
            return trees.size() - 1;
        };
        const usize heroOakL = regTree(makeOakTree(2001u, true), makeOakTree(2001u, true, true), oakBarkMat, oakLeafMat);
        const usize heroOakR = regTree(makeOakTree(2017u, true), makeOakTree(2017u, true, true), oakBarkMat, goldenLeafMat);
        const usize oakA = regTree(makeOakTree(2101u, false), makeOakTree(2101u, false, true), oakBarkMat, oakLeafMat);
        const usize oakB = regTree(makeOakTree(2113u, false), makeOakTree(2113u, false, true), oakBarkMat, goldenLeafMat);
        const usize birchA = regTree(makeBirchTree(2203u), makeBirchTree(2203u, true), birchBarkMat, goldenLeafMat);
        const usize pineA = regTree(makePineTree(2309u), makePineTree(2309u, true), oakBarkMat, pineLeafMat);
        const usize pineB = regTree(makePineTree(2333u), makePineTree(2333u, true), oakBarkMat, pineLeafMat);

        // Deliberate foreground framing oaks: frame upper-left & right edges without blocking
        // the golden sky gap or hanging dark silhouettes directly over the archway!
        trees[heroOakL].instances.push_back(
            makeInstanceTransform(clearing_.onGround(-9.8f, 5.6f) - Vec3(0.0f, 0.12f, 0.0f), glm::radians(22.0f), 0.0f,
                                  0.0f, Vec3(1.16f)));
        trees[heroOakR].instances.push_back(
            makeInstanceTransform(clearing_.onGround(8.2f, 6.8f) - Vec3(0.0f, 0.12f, 0.0f), glm::radians(-145.0f), 0.0f,
                                  0.0f, Vec3(1.06f)));
        // Midground accent oak & golden birch framing the back-right & back-left of the sanctuary!
        trees[oakB].instances.push_back(
            makeInstanceTransform(clearing_.onGround(9.4f, -6.5f) - Vec3(0.0f, 0.1f, 0.0f), 0.8f, 0.0f, 0.0f, Vec3(1.18f)));
        trees[birchA].instances.push_back(
            makeInstanceTransform(clearing_.onGround(-7.8f, -4.8f) - Vec3(0.0f, 0.1f, 0.0f), 1.4f, 0.0f, 0.0f, Vec3(1.15f)));
        trees[oakA].instances.push_back(
            makeInstanceTransform(clearing_.onGround(6.8f, -11.5f) - Vec3(0.0f, 0.1f, 0.0f), 2.1f, 0.0f, 0.0f, Vec3(1.22f)));
        trees[oakA].instances.push_back(
            makeInstanceTransform(clearing_.onGround(-4.8f, -13.2f) - Vec3(0.0f, 0.1f, 0.0f), -0.6f, 0.0f, 0.0f, Vec3(1.20f)));

        // Encircling dense woodland beyond clearing radius (leaving the 17° golden sunbeam
        // corridor open so low warm light pours across the archway & stream!).
        Random treeRng(3001u);
        const Vec2 sunDir2D = glm::normalize(Vec2(initialRig.toSun.x, initialRig.toSun.z));
        const int targetTrees = static_cast<int>(135.0f * std::clamp(foliageDensity_, 0.35f, 1.3f));
        for (int attempt = 0; attempt < targetTrees * 4 && static_cast<int>(trees[oakA].instances.size() +
                                                                           trees[oakB].instances.size() +
                                                                           trees[birchA].instances.size() +
                                                                           trees[pineA].instances.size() +
                                                                           trees[pineB].instances.size()) < targetTrees;
             ++attempt) {
            const f32 angle = treeRng.range(0.0f, 2.0f * kPi);
            const f32 dist = std::sqrt(treeRng.unit()) * 42.0f + 11.5f;
            const f32 wx = std::cos(angle) * dist;
            const f32 wz = std::sin(angle) * dist + 1.5f;

            // Keep clearing, stream channel, camera area, and sunbeam corridor unobstructed!
            if (glm::length(Vec2(wx - sanctuaryPos_.x, wz - sanctuaryPos_.z)) < 9.5f) {
                continue;
            }
            if (glm::length(Vec2(wx - (-3.6f), wz - 12.6f)) < 5.5f) {
                continue;
            }
            if (clearing_.streamSignedDistance(wx, wz) < 1.8f) {
                continue;
            }
            const Vec2 fromSanc = glm::normalize(Vec2(wx - sanctuaryPos_.x, wz - sanctuaryPos_.z));
            if (glm::dot(fromSanc, sunDir2D) > 0.89f && dist < 34.0f) {
                continue;  // open canopy gap for the dramatic golden-hour sunbeam!
            }

            const f32 y = clearing_.height(wx, wz) - 0.15f;
            const f32 yaw = treeRng.range(0.0f, 2.0f * kPi);
            const f32 sc = treeRng.range(0.85f, 1.32f);
            const f32 roll = treeRng.range(-0.04f, 0.04f);
            const Mat4 m = makeInstanceTransform(Vec3(wx, y, wz), yaw, 0.0f, roll, Vec3(sc));

            const f32 pick = treeRng.unit();
            usize kind = oakA;
            if (dist > 24.0f && pick < 0.55f) {
                kind = (pick < 0.28f) ? pineA : pineB;
            } else if (pick < 0.42f) {
                kind = oakA;
            } else if (pick < 0.72f) {
                kind = oakB;
            } else if (pick < 0.88f) {
                kind = birchA;
            } else {
                kind = pineA;
            }
            // The overview used to sit inside a dense canopy. Keep the RNG
            // stream identical across presets while clearing the lens.
            if (glm::length(Vec2(wx+9.2f, wz-15.8f)) > 6.5f) {
                trees[kind].instances.push_back(m);
            }
        }

        for (usize i = 0; i < trees.size(); ++i) {
            if (trees[i].instances.empty()) {
                continue;
            }
            addStaticBatch(world, std::format("TreeTrunks_{}", i), trees[i].trunk, trees[i].trunkMat,
                           trees[i].instances, true, trees[i].lowTrunk, 22.0f);
            addStaticBatch(world, std::format("TreeCanopies_{}", i), trees[i].foliage, trees[i].foliageMat,
                           std::move(trees[i].instances), true, trees[i].lowFoliage, 22.0f);
        }

        // --- 7. Mossy & Wet Stream Boulders (Micro-Scale Grounding!) -----------
        const std::array<render::MeshHandle, 3> boulderMeshes = {
            r.createMesh(makeBoulder(4001u)),
            r.createMesh(makeBoulder(4019u)),
            r.createMesh(makeBoulder(4049u)),
        };
        std::array<std::vector<Mat4>, 3> dryBoulders;
        std::array<std::vector<Mat4>, 3> wetBoulders;

        // Place curated wet mossy boulders lining the stream banks & foreground rocks.
        Random rockRng(4100u);
        for (int i = 0; i < 95; ++i) {
            const f32 z = rockRng.range(-26.0f, 24.0f);
            const f32 side = (i & 1) ? 1.0f : -1.0f;
            const f32 cx = clearing_.streamCenterX(z);
            const f32 hw = clearing_.streamHalfWidth(z);
            const f32 x = cx + side * (hw + rockRng.range(-0.55f, 1.35f));
            if (glm::length(Vec2(x - sanctuaryPos_.x, z - sanctuaryPos_.z)) < 4.2f) {
                continue;
            }
            if (glm::length(Vec2(x - (-3.6f), z - 12.6f)) < 2.2f) {
                continue;
            }
            const f32 y = clearing_.height(x, z);
            const f32 sc = rockRng.range(0.24f, 0.88f);
            const Mat4 m = makeInstanceTransform(Vec3(x, y + sc * 0.14f, z), rockRng.range(0.0f, 2.0f * kPi),
                                                 rockRng.range(-0.15f, 0.15f), rockRng.range(-0.15f, 0.15f),
                                                 Vec3(sc, sc * rockRng.range(0.65f, 1.05f), sc));
            wetBoulders[static_cast<usize>(i) % 3].push_back(m);
        }
        // Woodland mossy boulders around tree roots and sanctuary perimeter.
        for (int i = 0; i < 65; ++i) {
            const f32 ang = rockRng.range(0.0f, 2.0f * kPi);
            const f32 dist = rockRng.range(4.2f, 22.0f);
            const f32 x = sanctuaryPos_.x + std::cos(ang) * dist;
            const f32 z = sanctuaryPos_.z + std::sin(ang) * dist;
            if (clearing_.streamSignedDistance(x, z) < 1.1f) {
                continue;
            }
            if (glm::length(Vec2(x - (-3.6f), z - 12.6f)) < 3.0f) {
                continue;
            }
            const f32 y = clearing_.height(x, z);
            const f32 sc = rockRng.range(0.32f, 1.15f);
            const Mat4 m = makeInstanceTransform(Vec3(x, y + sc * 0.16f, z), rockRng.range(0.0f, 2.0f * kPi),
                                                 rockRng.range(-0.18f, 0.18f), rockRng.range(-0.18f, 0.18f),
                                                 Vec3(sc, sc * rockRng.range(0.62f, 0.98f), sc));
            dryBoulders[static_cast<usize>(i) % 3].push_back(m);
        }
        for (usize i = 0; i < 3; ++i) {
            constexpr std::array<u32, 3> seeds = {4001u, 4019u, 4049u};
            const auto distant = r.createMesh(makeBoulder(seeds[i], true));
            addStaticBatch(world, std::format("WetStreamBoulders_{}", i), boulderMeshes[i], wetBoulderMat,
                           std::move(wetBoulders[i]), true, distant, 15.0f);
            addStaticBatch(world, std::format("MossyBoulders_{}", i), boulderMeshes[i], boulderMat,
                           std::move(dryBoulders[i]), true, distant, 15.0f);
        }

        // --- 8. Lush Understory Foliage: Ferns, Grass Chunks, Reeds, Fallen Leaves ---
        const std::array<render::MeshHandle, 2> fernMeshes = {
            r.createMesh(makeFernRosette(5001u)),
            r.createMesh(makeFernRosette(5017u)),
        };
        const std::array<render::MeshHandle, 2> grassMeshes = {
            r.createMesh(makeGrassTuft(5101u)),
            r.createMesh(makeGrassTuft(5119u)),
        };
        const render::MeshHandle reedMesh = r.createMesh(makeReedClump(5209u));
        const render::MeshHandle fallenLeafMesh = r.createMesh(makeFallenLeafMesh());

        Random vegRng(5500u);

        // Woodland ferns: lush clusters framing foreground banks, tree roots & sanctuary steps!
        std::array<std::vector<Mat4>, 2> fernInst;
        const int fernTarget = static_cast<int>(280.0f * foliageDensity_);
        for (int i = 0; i < fernTarget * 3 && static_cast<int>(fernInst[0].size() + fernInst[1].size()) < fernTarget; ++i) {
            const f32 ang = vegRng.range(0.0f, 2.0f * kPi);
            const f32 rDist = std::sqrt(vegRng.unit()) * 22.0f;
            const f32 x = std::cos(ang) * rDist;
            const f32 z = std::sin(ang) * rDist + 2.0f;
            const GroundSample g = clearing_.sample(x, z);
            if (g.underwater || g.streamDist < 0.25f) {
                continue;
            }
            // Keep center of sanctuary dais clear, while letting ferns hug its stone edges!
            const f32 dSanc = glm::length(Vec2(x - sanctuaryPos_.x, z - sanctuaryPos_.z));
            if (dSanc < 3.4f) {
                continue;
            }
            // Keep immediate camera lenses and the foreground stream-reflection window clear!
            if (glm::length(Vec2(x - (-4.6f), z - 11.6f)) < 3.0f ||
                glm::length(Vec2(x - (-0.6f), z - 9.2f)) < 3.2f ||
                (x > -3.2f && x < 2.2f && z > 3.2f && z < 10.2f)) {
                continue;
            }
            // Ferns love damp stream banks, mossy sanctuary margins, and foreground shade.
            const bool nearBank = g.streamDist < 3.6f;
            const bool nearSanc = dSanc < 6.8f;
            if (!nearBank && !nearSanc && vegRng.unit() > 0.35f) {
                continue;
            }
            const f32 sc = vegRng.range(0.75f, 1.48f);
            const Mat4 m = makeInstanceTransform(Vec3(x, g.height - 0.03f, z), vegRng.range(0.0f, 2.0f * kPi),
                                                 vegRng.range(-0.08f, 0.08f), vegRng.range(-0.08f, 0.08f), Vec3(sc));
            fernInst[static_cast<usize>(i) & 1].push_back(m);
        }
        // Match the footprint of the bottom tier in makeSanctuaryDais, plus
        // clearance for swaying blades. Filter after spawning to preserve the
        // deterministic random sequence of the other vegetation layers.
        const auto insideDais = [&](const Mat4& transform) {
            const Vec3 delta = Vec3(transform[3]) - sanctuaryPos_;
            return std::abs(glm::dot(Vec3(sancRot[0]), delta)) < 3.85f &&
                   std::abs(glm::dot(Vec3(sancRot[2]), delta)) < 3.35f;
        };
        for (auto& ferns : fernInst) {
            std::erase_if(ferns, insideDais);
        }
        addStaticBatch(world, "FernsA", fernMeshes[0], fernMat, std::move(fernInst[0]), /*castShadows=*/false);
        addStaticBatch(world, "FernsB", fernMeshes[1], fernMat, std::move(fernInst[1]), /*castShadows=*/false);

        // Tall riverside reeds along the wet stream margins!
        std::vector<Mat4> reedInst;
        const int reedTarget = static_cast<int>(190.0f * foliageDensity_);
        for (int i = 0; i < reedTarget * 3 && static_cast<int>(reedInst.size()) < reedTarget; ++i) {
            const f32 z = vegRng.range(-24.0f, 22.0f);
            const f32 side = (i & 1) ? 1.0f : -1.0f;
            const f32 x = clearing_.streamCenterX(z) + side * (clearing_.streamHalfWidth(z) + vegRng.range(-0.35f, 0.65f));
            // Keep the stepping stone crossing open for clear visual leading line.
            bool nearStep = false;
            for (const Vec3& st : steppingCenters) {
                if (glm::length(Vec2(x - st.x, z - st.z)) < 1.25f) {
                    nearStep = true;
                    break;
                }
            }
            if (nearStep || glm::length(Vec2(x+0.6f,z-9.2f)) < 2.25f) {
                continue;
            }
            const f32 y = clearing_.height(x, z);
            const f32 sc = vegRng.range(0.72f, 1.25f);
            reedInst.push_back(makeInstanceTransform(Vec3(x, y - 0.05f, z), vegRng.range(0.0f, 2.0f * kPi), 0.0f, 0.0f,
                                                     Vec3(sc, sc * vegRng.range(0.85f, 1.25f), sc)));
        }
        std::erase_if(reedInst, insideDais);
        addStaticBatch(world, "StreamReeds", reedMesh, reedMat, std::move(reedInst), /*castShadows=*/false);

        // Lush meadow grass tufts grouped in 12m spatial chunks for fast frustum culling!
        struct ChunkKey {
            i32 cx, cz;
            bool operator==(const ChunkKey&) const = default;
        };
        struct ChunkHash {
            usize operator()(const ChunkKey& k) const {
                return static_cast<usize>(k.cx * 73856093) ^ static_cast<usize>(k.cz * 19349663);
            }
        };
        std::unordered_map<ChunkKey, std::vector<Mat4>, ChunkHash> grassChunks;
        const int grassTarget = static_cast<int>(7100.0f * foliageDensity_);
        for (int i = 0; i < grassTarget * 2; ++i) {
            const f32 ang = vegRng.range(0.0f, 2.0f * kPi);
            const f32 dist = std::sqrt(vegRng.unit()) * 27.0f;
            const f32 x = std::cos(ang) * dist;
            const f32 z = std::sin(ang) * dist + 1.5f;
            const GroundSample g = clearing_.sample(x, z);
            if (g.underwater || g.streamDist < 0.35f || g.grass < 0.25f) {
                continue;
            }
            if (glm::length(Vec2(x - sanctuaryPos_.x, z - sanctuaryPos_.z)) < 3.45f) {
                continue;
            }
            // Keep foreground camera lenses and stream reflection sightline unobstructed.
            if (glm::length(Vec2(x - (-4.6f), z - 11.6f)) < 3.2f ||
                glm::length(Vec2(x - (-0.6f), z - 9.2f)) < 3.2f ||
                (x > -2.8f && x < 2.0f && z > 3.5f && z < 9.8f)) {
                continue;
            }
            const f32 sc = vegRng.range(0.68f, 1.38f);
            const Mat4 m = makeInstanceTransform(Vec3(x, g.height - 0.02f, z), vegRng.range(0.0f, 2.0f * kPi), 0.0f, 0.0f,
                                                 Vec3(sc, sc * vegRng.range(0.75f, 1.25f), sc));
            const ChunkKey key{static_cast<i32>(std::floor(x / 12.0f)), static_cast<i32>(std::floor(z / 12.0f))};
            grassChunks[key].push_back(m);
        }
        u32 chunkIdx = 0;
        for (auto& [key, mats] : grassChunks) {
            (void)key;
            std::erase_if(mats, insideDais);
            addStaticBatch(world, std::format("GrassChunk_{}", chunkIdx), grassMeshes[chunkIdx & 1], grassMat,
                           std::move(mats), /*castShadows=*/false);
            ++chunkIdx;
        }

        // Cluster low plants around moist banks and in the shade of the ruins.
        Random floorRng(8923u);
        std::vector<Mat4> clover, caps, twigs;
        for (int i=0; i<static_cast<int>(420*foliageDensity_); ++i) {
            const Vec2 c(floorRng.range(-10,10),floorRng.range(-10,11));
            if (glm::distance(c,Vec2(sanctuaryPos_.x,sanctuaryPos_.z)) < 3.2f) {
                continue;
            }
            const auto ground = clearing_.sample(c.x,c.y);
            if (ground.underwater || ground.streamDist < 0.2f) {
                continue;
            }
            const Vec3 base(c.x,ground.height,c.y);
            const f32 angle = floorRng.range(0,2*kPi);
            if (i%9==0) {
                twigs.push_back(makeInstanceTransform(base,angle,0,0,Vec3(floorRng.range(0.5f,1.3f))));
            }
            for (int j=0; j<6; ++j) {
                const Vec2 p = c + Vec2(floorRng.range(-0.4f,0.4f),floorRng.range(-0.4f,0.4f));
                const Vec3 pos = clearing_.onGround(p.x,p.y);
                if (pos.y <= clearing_.waterLevel()) {
                    continue;
                }
                const auto transform = makeInstanceTransform(pos,angle+static_cast<f32>(j),0,
                                  floorRng.range(-0.24f,0.24f),Vec3(floorRng.range(0.6f,1.45f)));
                if (i%7==0 && j<3) {
                    caps.push_back(transform);
                } else {
                    clover.push_back(transform);
                }
            }
        }
        std::erase_if(clover, insideDais);
        std::erase_if(caps, insideDais);
        std::erase_if(twigs, insideDais);
        const auto forestMat = [&](Vec3 tint, f32 roughness) {
            render::MaterialDesc m;
            m.baseColor = Vec4(tint,1);
            m.roughness = roughness;
            m.doubleSided = true;
            return r.createMaterial(m);
        };
        addStaticBatch(world,"Clover",r.createMesh(makeClover()),forestMat({0.12f,0.34f,0.038f},0.58f),
                       std::move(clover),false);
        addStaticBatch(world,"Chanterelle caps",r.createMesh(makeMushroom(true)),forestMat({0.55f,0.16f,0.034f},0.47f),
                       caps,false);
        addStaticBatch(world,"Chanterelle stems",r.createMesh(makeMushroom(false)),forestMat({0.62f,0.45f,0.28f},0.78f),
                       std::move(caps),false);
        addStaticBatch(world,"Fallen branches",r.createMesh(makeRootTendril(56,1.2f,0.045f)),oakBarkMat,
                       std::move(twigs),false);

        // Fallen rain-slicked autumn/forest leaves scattered across wet steps, banks & puddles!
        std::vector<Mat4> fallenLeaves;
        const int leafTarget = static_cast<int>(720.0f * foliageDensity_);
        for (int i = 0; i < leafTarget; ++i) {
            Vec3 pos;
            if (i < leafTarget / 4) {
                // Directly on the wet sanctuary dais steps for micro-detail storytelling!
                const f32 lx = vegRng.range(-3.1f, 3.1f);
                const f32 lz = vegRng.range(-2.6f, 2.6f);
                const f32 maxC = std::max(std::abs(lx) / 3.5f, std::abs(lz) / 3.0f);
                const f32 stepY = maxC < 0.62f ? 0.65f : (maxC < 0.80f ? 0.41f : 0.18f);
                pos = sancLocalToWorld(Vec3(lx, stepY, lz));
            } else {
                const f32 ang = vegRng.range(0.0f, 2.0f * kPi);
                const f32 dist = std::sqrt(vegRng.unit()) * 16.0f;
                const f32 x = std::cos(ang) * dist;
                const f32 z = std::sin(ang) * dist + 2.5f;
                const f32 y = clearing_.height(x, z);
                if (y < clearing_.waterLevel() + 0.02f) {
                    continue;
                }
                pos = Vec3(x, y + 0.015f, z);
            }
            const f32 sc = vegRng.range(0.75f, 1.55f);
            fallenLeaves.push_back(makeInstanceTransform(pos, vegRng.range(0.0f, 2.0f * kPi),
                                                         vegRng.range(-0.1f, 0.1f), vegRng.range(-0.1f, 0.1f),
                                                         Vec3(sc)));
        }
        addStaticBatch(world, "FallenWetLeaves", fallenLeafMesh, fallenLeafMat, std::move(fallenLeaves), false);

        return {};
    }

    void addStaticBatch(ecs::World& world, std::string name, render::MeshHandle mesh, render::MaterialHandle mat,
                        std::vector<Mat4> instances, bool castShadows = true,
                        render::MeshHandle distant = {}, f32 distance = 0.0f) {
        if (instances.empty()) {
            return;
        }
        const ecs::Entity ent = scene().createEntity(std::move(name));
        auto& batch = world.emplace<render::InstancedMesh>(ent);
        batch.mesh = mesh;
        batch.material = mat;
        batch.instances = std::move(instances);
        batch.castShadows = castShadows;
        batch.resident = true;
        batch.distantMesh = distant;
        batch.lodDistance = distance;
    }

    void applyPreset(int index) {
        activePreset_ = std::clamp(index, 0, static_cast<int>(presets_.size()) - 1);
        const CameraPreset& p = presets_[static_cast<usize>(activePreset_)];
        camPos_ = p.position;
        const Vec3 dir = glm::normalize(p.target - p.position);
        yaw_ = std::atan2(-dir.x, -dir.z);
        pitch_ = std::asin(std::clamp(dir.y, -0.99f, 0.99f));

        ecs::World& world = scene().world();
        if (world.alive(cameraEntity_)) {
            auto& cam = world.get<render::Camera>(cameraEntity_);
            cam.verticalFov = glm::radians(p.fovDeg);
            syncCameraTransform();
        }
        if (world.alive(postEntity_)) {
            auto& pp = world.get<render::PostProcessVolume>(postEntity_).settings;
            pp.dofFocusDistance = p.focusDistance;
            pp.dofFocusRange = p.focusRange;
            pp.dofMaxBlur = p.dofMaxBlur;
        }
    }

    void syncCameraTransform() {
        ecs::World& world = scene().world();
        if (!world.alive(cameraEntity_)) {
            return;
        }
        auto& xf = world.get<scene::Transform>(cameraEntity_);
        xf.position = camPos_;
        xf.rotation = glm::angleAxis(yaw_, Vec3(0.0f, 1.0f, 0.0f)) * glm::angleAxis(pitch_, Vec3(1.0f, 0.0f, 0.0f));
    }

    void updateOrbitCamera() {
        const CameraPreset& p = presets_[static_cast<usize>(activePreset_)];
        // Very gentle, cinematic breathing drift around the hero composition so the scene
        // feels alive immediately on launch while preserving exact Rule-of-Thirds framing!
        const f32 phase = elapsed_ * 0.22f;
        const Vec3 offset(std::sin(phase) * 0.55f, std::sin(phase * 0.7f) * 0.08f, (std::cos(phase) - 1.0f) * 0.25f);
        camPos_ = p.position + offset;
        const Vec3 dir = glm::normalize(p.target - camPos_);
        yaw_ = std::atan2(-dir.x, -dir.z);
        pitch_ = std::asin(std::clamp(dir.y, -0.99f, 0.99f));
        syncCameraTransform();
    }

    void handleInput(f32 dt) {
        const auto* in = input();
        if (in == nullptr) {
            return;
        }

        if (in->keyPressed(platform::Key::Escape)) {
            engine().requestExit();
            return;
        }
        if (in->keyPressed(platform::Key::Num1)) applyPreset(0);
        if (in->keyPressed(platform::Key::Num2)) applyPreset(1);
        if (in->keyPressed(platform::Key::Num3)) applyPreset(2);
        if (in->keyPressed(platform::Key::Num4)) applyPreset(3);
        if (in->keyPressed(platform::Key::Num5)) applyPreset(4);
        if (in->keyPressed(platform::Key::Num6)) applyPreset(5);
        if (in->keyPressed(platform::Key::C)) orbiting_ = !orbiting_;
        if (in->keyPressed(platform::Key::G)) walking_ = !walking_;
        if (in->keyPressed(platform::Key::H)) showHud_ = !showHud_;
        if (in->keyPressed(platform::Key::F1)) showHelp_ = !showHelp_;
        if (in->keyPressed(platform::Key::B)) {
            sunbeams_ = !sunbeams_;
        }
        if (in->keyPressed(platform::Key::V)) {
            windMode_ = (windMode_ + 1) % 3;
            windLevel_ = windMode_ == 0 ? 0.35f : (windMode_ == 1 ? 1.0f : 1.9f);
        }
        if (in->keyPressed(platform::Key::F2) && engine().services().has<render::IRenderer>()) {
            const std::string file = std::format("sanctuary_{}.png", ++screenshotCounter_);
            renderer().requestScreenshot(file);
            log::info("sanctuary", "saved screenshot {}", file);
        }
        if (in->keyDown(platform::Key::PageUp)) {
            sunElevation_ = std::min(sunElevation_ + dt * 8.0f, 35.0f);
        }
        if (in->keyDown(platform::Key::PageDown)) {
            sunElevation_ = std::max(sunElevation_ - dt * 8.0f, 10.0f);
        }

        // Right-mouse look + WASD (by key position -> ZQSD on AZERTY) exploration.
        const bool looking = in->mouseButtonDown(platform::MouseButton::Right);
        if (window() != nullptr) {
            window()->setCursorCaptured(looking);
        }
        if (looking) {
            orbiting_ = false;
            const Vec2 delta = in->mouseDelta();
            yaw_ -= delta.x * 0.0028f;
            pitch_ = std::clamp(pitch_ - delta.y * 0.0028f, -1.35f, 1.35f);
        }

        const Vec3 forward(-std::sin(yaw_) * std::cos(pitch_), walking_ ? 0.0f : std::sin(pitch_),
                           -std::cos(yaw_) * std::cos(pitch_));
        const Vec3 flatFwd = glm::length(forward) > 1e-4f ? glm::normalize(forward) : Vec3(0.0f, 0.0f, -1.0f);
        const Vec3 right(std::cos(yaw_), 0.0f, -std::sin(yaw_));

        Vec3 move(0.0f);
        if (in->keyDown(platform::Key::W)) move += flatFwd;
        if (in->keyDown(platform::Key::S)) move -= flatFwd;
        if (in->keyDown(platform::Key::D)) move += right;
        if (in->keyDown(platform::Key::A)) move -= right;
        if (!walking_) {
            if (in->keyDown(platform::Key::E) || in->keyDown(platform::Key::Space)) move.y += 1.0f;
            if (in->keyDown(platform::Key::Q) || in->keyDown(platform::Key::LeftControl)) move.y -= 1.0f;
        }
        if (glm::length(move) > 1e-4f) {
            orbiting_ = false;
            const f32 speed = in->keyDown(platform::Key::LeftShift) ? 9.5f : 3.8f;
            camPos_ += glm::normalize(move) * (speed * dt);
        }
        if (walking_) {
            const f32 groundY = std::max(clearing_.height(camPos_.x, camPos_.z), clearing_.waterLevel() + 0.05f);
            camPos_.y = groundY + 1.68f;
        } else {
            const f32 minY = std::max(clearing_.height(camPos_.x, camPos_.z), clearing_.waterLevel()) + 0.35f;
            camPos_.y = std::max(camPos_.y, minY);
        }
        syncCameraTransform();
    }

    void drawHud(f32 dt) {
        auto* debug = engine().services().tryGet<render::DebugDraw>();
        if (debug == nullptr) {
            return;
        }
        fpsAccum_ += dt;
        ++fpsFrames_;
        if (fpsAccum_ >= 0.4f) {
            fpsDisplay_ = static_cast<f32>(fpsFrames_) / fpsAccum_;
            fpsAccum_ = 0.0f;
            fpsFrames_ = 0;
        }
        const auto write = [&](const Vec2& at, std::string_view text, const Vec4& col) {
            debug->screenText(at + Vec2(1.0f), text, 12.0f, Vec4(0.0f, 0.0f, 0.0f, 0.82f));
            debug->screenText(at, text, 12.0f, col);
        };
        const CameraPreset& p = presets_[static_cast<usize>(activePreset_)];
        const std::string top = std::format("MOSSY SANCTUARY | {:.0f} FPS | SUN {:.1f} DEG | {} | F1 HELP",
                                            fpsDisplay_, sunElevation_, p.name);
        write(Vec2(14.0f, 14.0f), top, Vec4(1.0f, 0.92f, 0.74f, 1.0f));
        if (showHelp_) {
            debug->screenRect(Vec2(12.0f, 36.0f), Vec2(465.0f, 224.0f), Vec4(0.02f, 0.03f, 0.04f, 0.78f));
            write(Vec2(22.0f, 46.0f),
                  "1-4 / 5 / 6      Views / ferns / waterline\n"
                  "W A S D + RMB    Free look & fly (Z Q S D on AZERTY)\n"
                  "Shift / G        Faster / toggle walk on ground\n"
                  "C                Toggle gentle cinematic drift\n"
                  "PageUp / Down    Adjust Golden Hour sun angle\n"
                  "V / B            Wind breeze / toggle sunbeams\n"
                  "F2 / H / F8      Screenshot / hide HUD / level editor\n"
                  "Grave (`)        Console (r.ssao, r.ssr, r.dof, stat)",
                  Vec4(0.84f, 0.94f, 0.98f, 1.0f));
        }
    }

    Clearing clearing_;
    Vec3 sanctuaryPos_{0.0f};
    SanctuarySkyFeature* skyFeature_ = nullptr;
    WaterFeature* waterFeature_ = nullptr;
    bool sunbeams_ = true;

    ecs::Entity cameraEntity_;
    ecs::Entity sunEntity_;
    ecs::Entity skyLightEntity_;
    ecs::Entity fogEntity_;
    ecs::Entity postEntity_;

    std::array<CameraPreset, 6> presets_{};
    int activePreset_ = 0;
    Vec3 camPos_{0.0f};
    f32 yaw_ = 0.0f;
    f32 pitch_ = 0.0f;
    bool orbiting_ = true;
    bool walking_ = false;
    bool showHud_ = true;
    bool showHelp_ = false;

    f32 sunElevation_ = 17.5f;
    f32 foliageDensity_ = 1.0f;
    f32 elapsed_ = 0.0f;
    int windMode_ = 1;
    f32 windLevel_ = 1.0f;
    u32 screenshotCounter_ = 0;
    f32 fpsAccum_ = 0.0f;
    u32 fpsFrames_ = 0;
    f32 fpsDisplay_ = 60.0f;
};

}  // namespace

int main(int argc, char** argv) {
    SanctuaryApp app;
    return app.run(argc, argv);
}
