phi_add_module(renderer_forward
    SOURCES
        src/DebugFeature.cpp
        src/ForwardRenderer.cpp
        src/ForwardRendererModule.cpp
        src/MeshFeature.cpp
        src/Overlay.cpp
        src/ParticleFeature.cpp
        src/PostProcess.cpp
    DEPS
        phi::core
        phi::ecs
        phi::platform
        phi::rhi
        phi::assets
        phi::scene
        phi::render
        phi::particles)

# Shaders are loaded at runtime from "engine:/shaders/...".
phi_compile_shaders(phi_renderer_forward_shaders
    OUTPUT_DIR ${PHI_ASSET_OUTPUT_DIR}/engine/shaders
    SOURCES
        shaders/mesh.vert
        shaders/mesh.frag
        shaders/skinned_mesh.vert
        shaders/shadow.vert
        shaders/shadow.frag
        shaders/skinned_shadow.vert
        shaders/shadow_masked.vert
        shaders/shadow_masked.frag
        shaders/fullscreen.vert
        shaders/tonemap.frag
        shaders/debug.vert
        shaders/debug.frag
        shaders/overlay.vert
        shaders/particle.vert
        shaders/particle.frag
        shaders/bloom_down.frag
        shaders/bloom_up.frag
        shaders/ssao.frag
        shaders/ssao_blur.frag
        shaders/histogram_build.comp
        shaders/histogram_adapt.comp
        shaders/cluster_cull.comp
        shaders/fxaa.frag)
add_dependencies(phi_module_renderer_forward phi_renderer_forward_shaders)
