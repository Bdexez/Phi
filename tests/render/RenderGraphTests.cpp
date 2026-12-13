#include <phi/core/Engine.hpp>
#include <phi/core/FileSystem.hpp>
#include <phi/render/RenderGraph.hpp>
#include <phi/rhi/Device.hpp>

#include <gtest/gtest.h>

#include <string>
#include <vector>

using namespace phi;
using namespace phi::render;

namespace {

struct NullDeviceFixture {
    Engine engine;
    rhi::IDevice* device = nullptr;

    NullDeviceFixture() {
        engine.modules().addSearchPath(fs::executableDirectory());
        EXPECT_TRUE(engine.modules().load("rhi_null").has_value());
        EXPECT_TRUE(engine.initialize().has_value());
        device = &engine.services().get<rhi::IDevice>();
    }
    ~NullDeviceFixture() { engine.shutdown(); }
};

rhi::TextureDesc hdrDesc(u32 w = 128, u32 h = 128) {
    rhi::TextureDesc desc;
    desc.width = w;
    desc.height = h;
    desc.format = rhi::Format::RGBA16Float;
    desc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled;
    return desc;
}

}  // namespace

TEST(RenderGraph, SortsDependenciesAndCullsDeadPasses) {
    NullDeviceFixture fx;
    RenderGraphResourcePool pool;
    RenderGraph graph;

    const rhi::TextureHandle backbuffer = fx.device->createTexture(hdrDesc());
    const RGTextureHandle rgBackbuffer = graph.importTexture("backbuffer", backbuffer, hdrDesc());
    const RGTextureHandle rgScene = graph.createTexture("scene", hdrDesc());
    const RGTextureHandle rgUnused = graph.createTexture("unused", hdrDesc());

    std::vector<std::string> ran;

    // Declare consumer BEFORE producer to verify topological ordering.
    graph.addPass(
        "Tonemap", RGPassType::Graphics,
        [&](RGPassBuilder& b) {
            b.read(rgScene);
            b.write(rgBackbuffer);
        },
        [&](const RGPassResources&, rhi::ICommandList&) { ran.emplace_back("Tonemap"); });

    // Unreferenced branch: neither output nor side effect -> must be culled!
    graph.addPass(
        "DeadPass", RGPassType::Graphics,
        [&](RGPassBuilder& b) { b.write(rgUnused); },
        [&](const RGPassResources&, rhi::ICommandList&) { ran.emplace_back("DeadPass"); });

    graph.addPass(
        "Scene", RGPassType::Graphics,
        [&](RGPassBuilder& b) { b.write(rgScene); },
        [&](const RGPassResources&, rhi::ICommandList&) { ran.emplace_back("Scene"); });

    const auto compiled = graph.compile();
    ASSERT_TRUE(compiled.has_value()) << compiled.error().message;

    EXPECT_EQ(graph.stats().totalPasses, 3u);
    EXPECT_EQ(graph.stats().executedPasses, 2u);
    EXPECT_EQ(graph.stats().culledPasses, 1u);
    EXPECT_EQ(graph.stats().virtualTextures, 1u);  // rgUnused is never allocated

    const std::vector<std::string_view> order = graph.executionOrder();
    ASSERT_EQ(order.size(), 2u);
    EXPECT_EQ(order[0], "Scene");
    EXPECT_EQ(order[1], "Tonemap");

    rhi::ICommandList& cmd = fx.device->beginFrame();
    graph.execute(*fx.device, cmd, pool, 1);
    fx.device->endFrame();

    EXPECT_EQ(ran, (std::vector<std::string>{"Scene", "Tonemap"}));

    const std::string dot = graph.toDot();
    EXPECT_NE(dot.find("Scene"), std::string::npos);
    EXPECT_NE(dot.find("Tonemap"), std::string::npos);
    EXPECT_NE(dot.find("dashed"), std::string::npos);  // DeadPass rendered dashed

    pool.clear(*fx.device);
    fx.device->destroyTexture(backbuffer);
}

TEST(RenderGraph, DetectsDependencyCycles) {
    RenderGraph graph;
    const RGTextureHandle a = graph.createTexture("A", hdrDesc());
    const RGTextureHandle b = graph.createTexture("B", hdrDesc());

    graph.addPass("Pass1", RGPassType::Graphics,
                  [&](RGPassBuilder& builder) {
                      builder.read(b);
                      builder.write(a);
                  },
                  nullptr);
    graph.addPass("Pass2", RGPassType::Graphics,
                  [&](RGPassBuilder& builder) {
                      builder.read(a);
                      builder.write(b);
                  },
                  nullptr);

    const auto compiled = graph.compile();
    EXPECT_FALSE(compiled.has_value());
}

TEST(RenderGraph, AliasesNonOverlappingTransientTexturesAndReusesAcrossFrames) {
    NullDeviceFixture fx;
    RenderGraphResourcePool pool;
    const rhi::TextureHandle backbuffer = fx.device->createTexture(hdrDesc());

    rhi::TextureHandle physA;
    rhi::TextureHandle physB;
    rhi::TextureHandle physC;

    auto runFrame = [&](u64 frame) {
        RenderGraph graph;
        const RGTextureHandle out = graph.importTexture("backbuffer", backbuffer, hdrDesc());
        const RGTextureHandle texA = graph.createTexture("A", hdrDesc());
        const RGTextureHandle texB = graph.createTexture("B", hdrDesc());
        const RGTextureHandle texC = graph.createTexture("C", hdrDesc());

        // Chain: Pass0 writes A -> Pass1 reads A, writes B -> Pass2 reads B, writes C -> Pass3 reads C, writes out.
        // Lifetimes: A=[0,1], B=[1,2], C=[2,3]. A and C do NOT overlap -> C aliases A!
        graph.addPass(
            "Pass0", RGPassType::Graphics, [&](RGPassBuilder& b) { b.write(texA); },
            [&](const RGPassResources& res, rhi::ICommandList&) { physA = res.texture(texA); });
        graph.addPass(
            "Pass1", RGPassType::Graphics,
            [&](RGPassBuilder& b) {
                b.read(texA);
                b.write(texB);
            },
            [&](const RGPassResources& res, rhi::ICommandList&) { physB = res.texture(texB); });
        graph.addPass(
            "Pass2", RGPassType::Graphics,
            [&](RGPassBuilder& b) {
                b.read(texB);
                b.write(texC);
            },
            [&](const RGPassResources& res, rhi::ICommandList&) { physC = res.texture(texC); });
        graph.addPass(
            "Pass3", RGPassType::Graphics,
            [&](RGPassBuilder& b) {
                b.read(texC);
                b.write(out);
            },
            nullptr);

        ASSERT_TRUE(graph.compile().has_value());
        rhi::ICommandList& cmd = fx.device->beginFrame();
        graph.execute(*fx.device, cmd, pool, frame);
        fx.device->endFrame();

        EXPECT_EQ(graph.stats().virtualTextures, 3u);
        EXPECT_EQ(graph.stats().physicalTextures, 2u);
        EXPECT_NE(physA, physB);
        EXPECT_EQ(physA, physC);  // C aliased A's physical texture!
    };

    runFrame(1);
    EXPECT_EQ(pool.textureCount(), 2u);
    const rhi::TextureHandle frame1A = physA;

    runFrame(2);
    EXPECT_EQ(pool.textureCount(), 2u);  // reused from pool, zero new allocations
    EXPECT_EQ(physA, frame1A);

    // Idle eviction frees stale resources after maxIdleFrames.
    pool.evictUnused(*fx.device, 10, 4);
    EXPECT_EQ(pool.textureCount(), 0u);

    fx.device->destroyTexture(backbuffer);
}

TEST(RenderGraph, InsertsComputeBarrierBetweenComputeProducerAndConsumer) {
    NullDeviceFixture fx;
    RenderGraphResourcePool pool;
    RenderGraph graph;

    rhi::BufferDesc bufDesc;
    bufDesc.size = 256;
    bufDesc.usage = rhi::BufferUsage::Storage;

    const RGBufferHandle hist = graph.createBuffer("histogram", bufDesc);
    const RGBufferHandle exposure = graph.createBuffer("exposure", bufDesc);
    graph.markOutput(exposure);

    graph.addPass("BuildHistogram", RGPassType::Compute, [&](RGPassBuilder& b) { b.write(hist); }, nullptr);
    graph.addPass(
        "AdaptExposure", RGPassType::Compute,
        [&](RGPassBuilder& b) {
            b.read(hist);
            b.write(exposure);
        },
        nullptr);

    ASSERT_TRUE(graph.compile().has_value());
    EXPECT_EQ(graph.stats().executedPasses, 2u);
    EXPECT_EQ(graph.stats().insertedComputeBarriers, 1u);

    rhi::ICommandList& cmd = fx.device->beginFrame();
    graph.execute(*fx.device, cmd, pool, 1);
    fx.device->endFrame();

    EXPECT_EQ(graph.stats().virtualBuffers, 2u);
    EXPECT_EQ(graph.stats().physicalBuffers, 2u);  // overlap at AdaptExposure

    pool.clear(*fx.device);
}

TEST(RenderGraph, KeepsMarkedTexturesAndBuffersAliveThroughExternalConsumption) {
    NullDeviceFixture fx;
    RenderGraphResourcePool pool;
    RenderGraph graph;
    rhi::BufferDesc desc;
    desc.size = 128;
    desc.usage = rhi::BufferUsage::Storage;
    for (const auto* name : {"export", "scratch"}) {
        const auto image = graph.createTexture(name, hdrDesc());
        const auto data = graph.createBuffer(name, desc);
        if (std::string_view(name) == "export") {
            graph.markOutput(image);
            graph.markOutput(data);
        }
        graph.addPass(name, RGPassType::Graphics, [&](RGPassBuilder& pass) {
            pass.write(image);
            pass.write(data);
            if (std::string_view(name) == "scratch") {
                pass.sideEffect();
            }
        }, nullptr);
    }
    ASSERT_TRUE(graph.compile());
    auto& commands = fx.device->beginFrame();
    graph.execute(*fx.device, commands, pool, 1);
    fx.device->endFrame();
    EXPECT_EQ(pool.textureCount(), 2u);
    EXPECT_EQ(pool.bufferCount(), 2u);
    pool.clear(*fx.device);
}

TEST(RenderGraph, RejectsUnproducedReadsAndExportsWithoutKeepingAnOldSchedule) {
    RenderGraph graph;
    const auto missing = graph.createTexture("depth", hdrDesc());
    graph.addPass("read", RGPassType::Graphics, [&](RGPassBuilder& pass) {
        pass.read(missing);
        pass.sideEffect();
    }, nullptr);
    EXPECT_FALSE(graph.compile());
    graph.addPass("write", RGPassType::Graphics, [&](RGPassBuilder& pass) { pass.write(missing); }, nullptr);
    ASSERT_TRUE(graph.compile());
    EXPECT_EQ(graph.stats().executedPasses, 2u);
    graph.markOutput(graph.createBuffer("unknown", {}));
    EXPECT_FALSE(graph.compile());
    EXPECT_TRUE(graph.executionOrder().empty());
    EXPECT_EQ(graph.stats().executedPasses, 0u);
}

TEST(RenderGraph, ForwardReaderFinishesBeforeTheSecondWriter) {
    RenderGraph graph;
    const auto image = graph.createTexture("AO", hdrDesc());
    const auto depth = graph.createTexture("depth", hdrDesc());
    graph.addPass("consume", RGPassType::Graphics, [&](RGPassBuilder& pass) {
        pass.read(image);
        pass.read(depth);
        pass.sideEffect();
    }, nullptr);
    graph.addPass("first", RGPassType::Graphics, [&](RGPassBuilder& pass) { pass.write(image); }, nullptr);
    graph.addPass("overwrite", RGPassType::Graphics, [&](RGPassBuilder& pass) {
        pass.write(image);
        pass.sideEffect();
    }, nullptr);
    graph.addPass("depth", RGPassType::Graphics, [&](RGPassBuilder& pass) { pass.write(depth); }, nullptr);
    ASSERT_TRUE(graph.compile());
    EXPECT_EQ(graph.executionOrder(), (std::vector<std::string_view>{"first", "depth", "consume", "overwrite"}));
}
