// CORTAO in the AmbientOcclusion node: its lookup tables, its options, and what the
// production node publishes for a depth whose occlusion has a closed form.
#include "Engine/Rendering/AmbientOcclusion/CortaoSettings.h"
#include "Engine/Rendering/AmbientOcclusion/CortaoTables.h"
#include "Engine/Rendering/Pipeline/Nodes/AONode.h"
#include "Engine/Rendering/Pipeline/Nodes/ViewParamsUploadNode.h"
#include "Engine/Rendering/Pipeline/RenderPipeline.h"
#include "Engine/Rendering/RenderServices.h"
#include "Engine/Rendering/ViewReadbackUtils.h"
#include "Rendering/Core/CommandList.h"
#include "Rendering/Core/Device.h"
#include "Rendering/Core/RenderGraph/RGFrame.h"
#include "TestCameraEye.h"
#include "TestDeviceHelper.h"

#include <gtest/gtest.h>

#include <cmath>
#include <cstring>
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/packing.hpp>
#include <numbers>
#include <string>
#include <vector>

using namespace GameEngine::Rendering;
using namespace GameEngine::Engine::Renderer;
namespace P = GameEngine::Engine::Renderer::Pipeline;

namespace
{
uint64_t Fnv1a(const void* data, size_t bytes)
{
    uint64_t hash = 1469598103934665603ull;
    for (size_t i = 0; i < bytes; ++i)
        hash = (hash ^ static_cast<const uint8_t*>(data)[i]) * 1099511628211ull;
    return hash;
}

// The bytes CORTAO 1.0.3 ships (tables/occluder/24x24x16x16_R16_UINT.bin and
// CORTAOBentNormalLookupTable16Rays.h).
TEST(CortaoTables, MatchTheUpstreamTables)
{
    const auto occluders = BuildCortaoOccluderTable();
    ASSERT_EQ(occluders.size() * 2, 18432u);
    EXPECT_EQ(Fnv1a(occluders.data(), occluders.size() * 2), 0x41694b1507a65618ull);
    const auto bent = BuildCortaoBentNormalTable();
    ASSERT_EQ(bent.size() * 4, 131072u);
    EXPECT_EQ(Fnv1a(bent.data(), bent.size() * 4), 0xd628e0d05b93e35cull);
}

TEST(CortaoSettings, SeedHalvesNeverMatch)
{
    // Equal 16-bit halves give CORTAO the same number for its rotation and its dither.
    for (uint64_t frame = 0; frame < 4096; ++frame)
        for (bool temporal : {false, true})
        {
            const uint32_t seed = CortaoRandomSeed(frame, temporal);
            EXPECT_NE(seed & 0xFFFFu, seed >> 16) << frame;
        }
    EXPECT_EQ(CortaoRandomSeed(3, false), CortaoRandomSeed(4, false));
    EXPECT_NE(CortaoRandomSeed(3, true), CortaoRandomSeed(4, true));
}

TEST(CortaoSettings, NodeRefusesUnknownOptions)
{
    for (const char* json : {R"({"method":"hbao"})", R"({"method":"cortao","samples":5})",
                             R"({"method":"cortao","filter":"gauss"})"})
    {
        P::Nodes::AONode node;
        std::string error;
        EXPECT_FALSE(node.Initialize("AO", json, &error)) << json;
        EXPECT_FALSE(error.empty());
    }
    P::Nodes::AONode node;
    std::string error;
    EXPECT_TRUE(node.Initialize("AO", R"({"method":"cortao","samples":8,"filter":"engine"})", &error)) << error;
}

constexpr uint32_t kSize = 512;
constexpr float kNear = 0.1f, kFar = 100.0f;
constexpr float kCornerDepth = 6.0f;
constexpr float kCornerTop = 2.2f;
constexpr float kRadius = 1.0f;

class CortaoNodeTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        Device = CreateVulkanDeviceFast();
        if (!Device)
            GTEST_SKIP() << "no Vulkan device";
    }
    void TearDown() override
    {
        if (!Device)
            return;
        Device->WaitForIdle();
        for (auto texture : Textures)
            Device->DestroyTexture(texture);
        for (auto buffer : Buffers)
            Device->DestroyBuffer(buffer);
        Device->Shutdown();
    }
    // Two walls meet in a vertical right angle kCornerDepth away, both at 45 degrees to
    // the camera: z = kCornerDepth - |x|. Above kCornerTop the walls end (sky).
    glm::mat4 Projection(glm::vec2 offCenter) const
    {
        glm::mat4 proj = glm::perspectiveLH_ZO(1.2f, 1.0f, kFar, kNear);
        proj[2][0] += offCenter.x;
        proj[2][1] += offCenter.y;
        return proj;
    }
    std::vector<float> CornerDepth(const glm::mat4& proj) const
    {
        std::vector<float> depth(size_t(kSize) * kSize, 0.0f);
        for (uint32_t y = 0; y < kSize; ++y)
            for (uint32_t x = 0; x < kSize; ++x)
            {
                const glm::vec3 d = Ray(proj, x, y);
                const float z = kCornerDepth / (1.0f + std::abs(d.x));
                if (d.y * z > kCornerTop)
                    continue;
                depth[y * kSize + x] = (proj[2][2] * z + proj[3][2]) / z;
            }
        return depth;
    }
    static glm::vec3 Ray(const glm::mat4& proj, uint32_t x, uint32_t y)
    {
        const float ndcX = (float(x) + 0.5f) / kSize * 2.0f - 1.0f;
        const float ndcY = 1.0f - (float(y) + 0.5f) / kSize * 2.0f;
        return {(ndcX - proj[2][0]) / proj[0][0], (ndcY - proj[2][1]) / proj[1][1], 1.0f};
    }
    TextureHandle Upload(const std::vector<float>& values)
    {
        TextureDesc d{};
        d.width = d.height = kSize;
        d.depth = d.arrayLayers = d.sampleCount = d.mipLevels = 1;
        d.format = static_cast<uint32_t>(TextureFormat::R32_FLOAT);
        d.usage = static_cast<uint32_t>(TextureUsage::ShaderResource | TextureUsage::TransferDst);
        const auto texture = Device->CreateTexture(d);
        Textures.push_back(texture);
        BufferDesc b{};
        b.size = values.size() * 4;
        b.usage = static_cast<uint32_t>(BufferUsage::TransferSrc);
        b.memoryUsage = BufferMemoryUsage::Upload;
        const auto buffer = Device->CreateBuffer(b);
        Buffers.push_back(buffer);
        std::memcpy(Device->MapBuffer(buffer), values.data(), b.size);
        Device->UnmapBuffer(buffer);
        auto cl = Device->CreateCommandList(IDevice::QueueType::Graphics);
        cl->Begin();
        cl->CopyBufferToTextureSubresource(buffer, texture, 0, 0, kSize, kSize);
        cl->Barrier(ResourceBarrier::CreateTextureBarrier(texture, ResourceState::CopyDest, ResourceState::ShaderResource));
        cl->End();
        Device->ExecuteCommandLists({cl.get()});
        Device->WaitForIdle();
        return texture;
    }
    // View.GTAO of the production node: world bent normal in xyz, visibility in w.
    std::vector<glm::vec4> RunNode(const std::string& json, const glm::mat4& view, const glm::mat4& proj,
                                   TextureHandle depth, uint32_t frames = 1)
    {
        std::vector<glm::vec4> result;
        RenderServices services;
        EXPECT_TRUE(services.Initialize(Device.get()));
        {
            const auto cameraId = services.Views().AllocateCamera("CortaoTest");
            CameraData camera{};
            camera.view = camera.viewRel = view;
            camera.proj = proj;
            camera.viewProj = camera.viewProjRel = proj * view;
            const glm::mat4 inverse = glm::inverse(view);
            camera.cameraPos.x = inverse[3][0];
            camera.cameraPos.y = inverse[3][1];
            camera.cameraPos.z = inverse[3][2];
            services.Views().SetCameraData(cameraId, ::GameEngine::Tests::TestCameraWithEye(camera), {kNear, kFar});
            const auto viewId = services.Views().AllocateView("CortaoTest", cameraId);
            services.Views().SetViewRenderLayerMask(viewId, RenderLayerMask::Default());
            PostProcessSettings settings{};
            settings.AOIntensity = 1.0f;
            settings.AORadius = kRadius;
            services.Views().SetViewPostProcessOverride(viewId, settings);
            P::RenderPipelineNodeRegistry registry;
            registry.Register("ViewParamsUpload", [] { return std::make_unique<P::Nodes::ViewParamsUploadNode>(); }, true);
            registry.Register("AmbientOcclusion", [] { return std::make_unique<P::Nodes::AONode>(); }, true);
            P::RenderPipelineBlueprint blueprint;
            blueprint.pipelineName = "CortaoTest";
            P::RenderPipelineBlueprint::Pass upload, ao;
            upload.id = "Params";
            upload.type = "ViewParamsUpload";
            upload.enabled = upload.perView = true;
            upload.passJson = R"({"buffer":"ViewParams"})";
            ao.id = "AO";
            ao.type = "AmbientOcclusion";
            ao.enabled = ao.perView = true;
            ao.passJson = json;
            blueprint.passes = {upload, ao};
            blueprint.outputs.push_back({"AO", "View.GTAO"});
            P::RenderPipelineInstance pipeline(services, registry);
            pipeline.SetBlueprint(blueprint);
            RenderGraph::RGResourcePool persistent(Device.get());
            RenderGraph::RGTransientPool transient(Device.get());
            RenderGraph::RGUploadRing ring(Device.get(), 2, 262144);
            RenderGraph::RGFrame frame(Device.get(), &persistent, &transient, &ring);
            for (uint32_t index = 0; index < frames; ++index)
            {
                frame.BeginFrame(index);
                const auto d = frame.ImportExternalTexture("Depth", depth, ResourceState::ShaderResource, TextureFormat::R32_FLOAT);
                const auto c = frame.ImportExternalTexture("Color", depth, ResourceState::ShaderResource, TextureFormat::R32_FLOAT);
                std::vector<P::ViewTargetsRG> targets{{viewId, c, d, {}}};
                pipeline.Declare(frame, targets, services.Views().GetViews());
                const auto output = pipeline.GetOutputRG(viewId, "AO");
                EXPECT_TRUE(output.IsValid()) << json;
                if (!output.IsValid())
                    break;
                frame.MarkOutput(output);
                std::shared_ptr<RGReadbackTicket> ticket;
                if (index + 1 == frames)
                    ticket = RequestTextureReadbackRG(Device.get(), frame, output, "CortaoTest");
                frame.Execute();
                if (ticket)
                    OnFrameSubmittedReadbacksRG(frame, frame.SubmissionToken());
                Device->WaitForIdle();
                if (ticket)
                {
                    ViewReadbackResult readback{};
                    EXPECT_TRUE(ticket->TryGet(readback));
                    const auto* half = reinterpret_cast<const uint16_t*>(readback.pixels.data());
                    for (size_t i = 0; i + 3 < readback.pixels.size() / 2; i += 4)
                        result.emplace_back(glm::unpackHalf1x16(half[i]), glm::unpackHalf1x16(half[i + 1]),
                                            glm::unpackHalf1x16(half[i + 2]), glm::unpackHalf1x16(half[i + 3]));
                }
            }
        }
        services.Shutdown();
        return result;
    }
    // Cosine-weighted occlusion of a point on one wall at `distance` from the other,
    // endless one, for rays of length kRadius.
    static float CornerOcclusion(float distance)
    {
        const float c = std::min(distance / kRadius, 1.0f);
        return (std::acos(c) - c * std::sqrt(1.0f - c * c)) / float(std::numbers::pi);
    }

    std::unique_ptr<IDevice> Device;
    std::vector<TextureHandle> Textures;
    std::vector<BufferHandle> Buffers;
};

// Every sample count lands on the closed form of a right angle, centered or off-center
// (TAA jitter, oblique views): a wrong projection term, a wrong handedness or a wrong
// table moves the occlusion or tilts the bent normal.
TEST_F(CortaoNodeTest, RightAngleMatchesTheClosedForm)
{
    for (const glm::vec2 offCenter : {glm::vec2(0.0f), glm::vec2(0.3f, -0.2f)})
    {
        const glm::mat4 proj = Projection(offCenter);
        const auto depth = Upload(CornerDepth(proj));
        for (const uint32_t samples : {8u, 16u, 32u})
        {
            SCOPED_TRACE(samples);
            const auto ao = RunNode(R"({"method":"cortao","temporal":false,"filter":"none","samples":)" + std::to_string(samples) + "}",
                                    glm::mat4(1.0f), proj, depth);
            ASSERT_EQ(ao.size(), size_t(kSize) * kSize);
            double got = 0.0, expected = 0.0, away = 0.0, vertical = 0.0;
            size_t count = 0;
            for (uint32_t y = 160; y < 352; ++y)
                for (uint32_t x = 8; x + 8 < kSize; ++x)
                {
                    const glm::vec3 d = Ray(proj, x, y);
                    const glm::vec3 point = d * (kCornerDepth / (1.0f + std::abs(d.x)));
                    const float distance = std::abs(point.x) * std::numbers::sqrt2_v<float>;
                    if (distance < 0.05f || distance > 0.9f)
                        continue;
                    const glm::vec4& texel = ao[y * kSize + x];
                    got += 1.0 - texel.w;
                    expected += CornerOcclusion(distance);
                    // Along the wall, away from the crease.
                    away += (texel.x * (point.x > 0.0f ? 1.0f : -1.0f) - texel.z) / std::numbers::sqrt2;
                    vertical += texel.y;
                    ++count;
                }
            ASSERT_GT(count, 1000u);
            RecordProperty("occlusion_" + std::to_string(samples) + (offCenter.x == 0.0f ? "" : "_off_center"),
                           std::to_string(got / count) + " of " + std::to_string(expected / count));
            // CORTAO is 8 to 19 % below the closed form here at these counts and 2 to 12 % at 128 samples.
            EXPECT_NEAR(got / count, expected / count, 0.2 * expected / count);
            // The other wall blocks rays from the crease, so the bent normal leans away from it.
            EXPECT_GT(away / count, 0.1);
            EXPECT_NEAR(vertical / count, 0.0, 0.02);
        }
    }
}

// CORTAO writes no sky pixel; the node publishes the unoccluded, no-bent-normal texel there.
TEST_F(CortaoNodeTest, SkyIsUnoccludedAndSurfacesAreFinite)
{
    const glm::mat4 proj = Projection({});
    const auto depthValues = CornerDepth(proj);
    const auto depth = Upload(depthValues);
    for (const char* filter : {"none", "small", "large", "engine"})
        for (const char* temporal : {"false", "true"})
            for (const char* bent : {"false", "true"})
            {
                const std::string json = std::string(R"({"method":"cortao","samples":8,"filter":")") + filter +
                                         R"(","temporal":)" + temporal + R"(,"bentNormals":)" + bent + "}";
                SCOPED_TRACE(json);
                const auto ao = RunNode(json, glm::mat4(1.0f), proj, depth, 3);
                ASSERT_EQ(ao.size(), depthValues.size());
                size_t sky = 0, wrongSky = 0, bad = 0, missingBent = 0;
                for (size_t i = 0; i < ao.size(); ++i)
                {
                    const bool finite = std::isfinite(ao[i].x + ao[i].y + ao[i].z + ao[i].w);
                    if (depthValues[i] <= 0.0f)
                    {
                        ++sky;
                        wrongSky += ao[i] != glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
                    }
                    else
                    {
                        bad += !finite || ao[i].w < 0.0f || ao[i].w > 1.0f;
                        missingBent += std::abs(glm::length(glm::vec3(ao[i])) - (std::strcmp(bent, "true") == 0 ? 1.0f : 0.0f)) > 0.02f;
                    }
                }
                ASSERT_GT(sky, 100u);
                EXPECT_EQ(wrongSky, 0u);
                EXPECT_EQ(bad, 0u);
                EXPECT_EQ(missingBent, 0u);
            }
}

// A turned camera leaves the world bent normal where it is.
TEST_F(CortaoNodeTest, BentNormalIsInWorldSpace)
{
    const glm::mat4 proj = Projection({});
    const auto depth = Upload(CornerDepth(proj));
    const char* json = R"({"method":"cortao","temporal":false,"filter":"large","samples":16})";
    const auto straight = RunNode(json, glm::mat4(1.0f), proj, depth);
    const glm::mat4 turned = glm::rotate(glm::mat4(1.0f), 0.7f, glm::vec3(0.0f, 1.0f, 0.0f));
    const auto rotated = RunNode(json, turned, proj, depth);
    ASSERT_EQ(straight.size(), rotated.size());
    const glm::mat3 toWorld = glm::transpose(glm::mat3(turned));
    double worst = 0.0;
    for (size_t i = 0; i < straight.size(); ++i)
        worst = std::max(worst, double(glm::length(toWorld * glm::vec3(straight[i]) - glm::vec3(rotated[i]))));
    EXPECT_LT(worst, 0.01);
}

// An orthographic corner: CORTAO's own sky test and mip selection do not hold there.
TEST_F(CortaoNodeTest, OrthographicStepOccludesAndSkyIsClear)
{
    const glm::mat4 proj = glm::orthoLH_ZO(-2.0f, 2.0f, -2.0f, 2.0f, kFar, kNear);
    std::vector<float> values(size_t(kSize) * kSize);
    for (uint32_t y = 0; y < kSize; ++y)
        for (uint32_t x = 0; x < kSize; ++x)
            values[y * kSize + x] = y < 24 ? 0.0f : proj[2][2] * (x < kSize / 2 ? 4.4f : 5.0f) + proj[3][2];
    const auto depth = Upload(values);
    const auto ao = RunNode(R"({"method":"cortao","temporal":false,"filter":"none","samples":16})", glm::mat4(1.0f), proj, depth);
    ASSERT_EQ(ao.size(), values.size());
    double nearStep = 0.0, farAway = 0.0;
    for (uint32_t y = 64; y < 128; ++y)
    {
        nearStep += 1.0 - ao[y * kSize + kSize / 2 + 3].w;
        farAway += 1.0 - ao[y * kSize + kSize - 12].w;
    }
    EXPECT_GT(nearStep / 64, 0.2);
    EXPECT_LT(farAway / 64, 0.02);
    for (uint32_t x = 0; x < kSize; ++x)
        EXPECT_EQ(ao[4 * kSize + x], glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
}
} // namespace
