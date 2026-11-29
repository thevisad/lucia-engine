// GPU-executed tests for a desktop overlay's input mask (window_input_mask.comp): an image of known
// alpha goes through the real kernel with the uniform block WindowInputMaskReadback builds, and the
// mask must match a CPU reference bit for bit, read the way Platform::WindowInputMask reads it. The
// image is 150 x 21: 38 x 6 cells of 4 pixels, so a row spans two words and the last column and row
// are cut short. Colour never decides a cell; alpha against the threshold does.

#include "Engine/Hosting/WindowInputMaskReadback.h"

#include "Platform/WindowInputMask.h"
#include "Rendering/Core/CommandList.h"
#include "Rendering/Core/Device.h"
#include "Rendering/Core/Pipeline/PipelineTypes.h"
#include "Rendering/ShaderCache/ShaderPackageIO.h"

#include "TestDeviceHelper.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

using namespace GameEngine;
using namespace GameEngine::Rendering;
using GameEngine::Platform::WindowInputMask;

namespace
{
constexpr uint32_t kWidth = 150;
constexpr uint32_t kHeight = 21;
constexpr uint32_t kCell = WindowInputMaskReadback::kCellSize;

// RGBA8 pixels, row 0 at the top, white everywhere so that only alpha differs.
struct Image
{
    std::vector<uint8_t> Rgba = std::vector<uint8_t>(kWidth * kHeight * 4, 255);
    Image()
    {
        for (uint32_t i = 0; i < kWidth * kHeight; ++i)
            Rgba[i * 4 + 3] = 0;
    }
    void SetAlpha(uint32_t x, uint32_t y, uint8_t alpha) { Rgba[(y * kWidth + x) * 4 + 3] = alpha; }
    uint8_t Alpha(uint32_t x, uint32_t y) const { return Rgba[(y * kWidth + x) * 4 + 3]; }
};

// The pattern every test reduces: single pixels at a cell's corner, across the word boundary, just
// above and just below half opacity, in the cut-short last cell, and one block of four cells.
Image Pattern()
{
    Image image;
    image.SetAlpha(0, 0, 255);      // cell (0, 0)
    image.SetAlpha(129, 2, 128);    // cell (32, 0): the first cell of the second word, 0.502
    image.SetAlpha(130, 6, 127);    // cell (32, 1): 0.498
    image.SetAlpha(149, 20, 255);   // cell (37, 5): the last column and row, one pixel each way
    for (uint32_t y = 8; y < 12; ++y)
        for (uint32_t x = 40; x < 48; ++x)
            image.SetAlpha(x, y, 255); // cells (10, 2) and (11, 2)
    return image;
}

// The CPU reference: a cell is set when any of its pixels reaches the threshold.
WindowInputMask Reference(const Image& image, float threshold)
{
    WindowInputMask mask = WindowInputMask::Clear(kWidth, kHeight, kCell);
    for (uint32_t y = 0; y < kHeight; ++y)
        for (uint32_t x = 0; x < kWidth; ++x)
            if (image.Alpha(x, y) / 255.0f >= threshold)
                mask.Set(x / kCell, y / kCell);
    return mask;
}

class WindowInputMaskComputeTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        m_Device = CreateVulkanDeviceFast();
        if (!m_Device)
            GTEST_SKIP() << "No Vulkan device available";
        ShaderPackage package{};
        std::string error;
        ASSERT_TRUE(LoadShaderPkg("Shaders/window_input_mask.shaderpkg", ShaderSourceKind::SpirV, package, &error))
            << error;
        const auto stage = package.stageBytes.find("cs");
        ASSERT_TRUE(stage != package.stageBytes.end() && !stage->second.empty());

        const DescriptorType types[3] = {DescriptorType::CombinedImageSampler, DescriptorType::StorageBuffer,
                                         DescriptorType::UniformBuffer};
        for (uint32_t binding = 0; binding < 3; ++binding)
        {
            DescriptorBinding b{};
            b.binding = binding;
            b.type = types[binding];
            b.count = 1;
            b.shaderStages = kShaderStageCompute;
            m_Layout.bindings.push_back(b);
        }
        ComputePipelineDesc desc{};
        desc.ComputeShader = std::make_shared<const std::vector<uint8_t>>(stage->second);
        desc.DescriptorSetLayouts.push_back(m_Device->InternDescriptorSetLayout(m_Layout));
        desc.DebugName = "WindowInputMaskTest";
        m_Pipeline = m_Device->GetOrCreateComputePipeline(m_Device->InternComputePipeline(desc));
        ASSERT_TRUE(m_Pipeline.IsValid());
        m_Sampler = m_Device->CreateSampler(SamplerDesc::PointClamp("WindowInputMaskTest"));
        ASSERT_TRUE(m_Sampler.IsValid());
    }

    void TearDown() override
    {
        if (!m_Device)
            return;
        m_Device->WaitForIdle();
        for (auto set : m_Sets)
            m_Device->DestroyDescriptorSet(set);
        for (auto texture : m_Textures)
            m_Device->DestroyTexture(texture);
        for (auto buffer : m_Buffers)
            m_Device->DestroyBuffer(buffer);
        if (m_Sampler.IsValid())
            m_Device->DestroySampler(m_Sampler);
    }

    BufferHandle Buffer(uint64_t size, uint32_t usage, BufferMemoryUsage memory)
    {
        BufferDesc desc{};
        desc.size = size;
        desc.usage = usage;
        desc.memoryUsage = memory;
        desc.debugName = "WindowInputMaskTest.Buffer";
        const BufferHandle buffer = m_Device->CreateBuffer(desc);
        m_Buffers.push_back(buffer);
        return buffer;
    }

    // Runs the kernel over `image` and returns the mask it wrote, as Platform reads it.
    WindowInputMask Reduce(const Image& image, float threshold)
    {
        TextureDesc td{};
        td.width = kWidth;
        td.height = kHeight;
        td.depth = td.mipLevels = td.sampleCount = td.arrayLayers = 1;
        td.format = static_cast<uint32_t>(TextureFormat::RGBA8_UNORM);
        td.usage = static_cast<uint32_t>(TextureUsage::ShaderResource | TextureUsage::TransferDst);
        td.debugName = "WindowInputMaskTest.Image";
        const TextureHandle texture = m_Device->CreateTexture(td);
        m_Textures.push_back(texture);
        EXPECT_TRUE(texture.IsValid());

        const WindowInputMaskReadback::ParamsGPU params = WindowInputMaskReadback::MakeParams(kWidth, kHeight, threshold);
        const uint64_t maskBytes = WindowInputMaskReadback::MaskBytes(params);
        const BufferHandle upload = Buffer(image.Rgba.size(), static_cast<uint32_t>(BufferUsage::TransferSrc),
                                           BufferMemoryUsage::Upload);
        const BufferHandle uniform =
            Buffer(sizeof(params), static_cast<uint32_t>(BufferUsage::Uniform), BufferMemoryUsage::Upload);
        const BufferHandle result =
            Buffer(maskBytes,
                   static_cast<uint32_t>(BufferUsage::Storage) | static_cast<uint32_t>(BufferUsage::TransferDst),
                   BufferMemoryUsage::Readback);
        void* mapped = m_Device->MapBuffer(upload);
        EXPECT_NE(mapped, nullptr);
        std::memcpy(mapped, image.Rgba.data(), image.Rgba.size());
        m_Device->UnmapBuffer(upload);
        mapped = m_Device->MapBuffer(uniform);
        EXPECT_NE(mapped, nullptr);
        std::memcpy(mapped, &params, sizeof(params));
        m_Device->UnmapBuffer(uniform);

        DescriptorSetDesc setDesc{};
        setDesc.layout = m_Layout;
        const DescriptorSetHandle set = m_Device->CreateDescriptorSet(setDesc);
        m_Sets.push_back(set);
        m_Device->UpdateCombinedImageSamplerBinding(set, 0, texture, m_Sampler);
        m_Device->UpdateStorageBufferBinding(set, 1, result, 0, static_cast<size_t>(maskBytes));
        DescriptorSetUpdate uniformUpdate{};
        uniformUpdate.binding = 2;
        uniformUpdate.type = DescriptorType::UniformBuffer;
        uniformUpdate.buffers = {uniform};
        uniformUpdate.bufferOffsets = {0};
        uniformUpdate.bufferRanges = {sizeof(params)};
        m_Device->UpdateDescriptorSet(set, uniformUpdate);

        auto commands = m_Device->CreateCommandList(IDevice::QueueType::Graphics);
        commands->Begin();
        commands->CopyBufferToTextureSubresource(upload, texture, 0, 0, kWidth, kHeight);
        commands->Barrier(
            ResourceBarrier::CreateTextureBarrier(texture, ResourceState::CopyDest, ResourceState::ShaderResource));
        // The kernel only sets bits; the readback clears its slot before the dispatch the same way.
        commands->FillBuffer(result, 0, static_cast<size_t>(maskBytes), 0u);
        commands->Barrier(
            ResourceBarrier::CreateBufferBarrier(result, ResourceState::CopyDest, ResourceState::UnorderedAccess));
        commands->SetPipeline(m_Pipeline);
        commands->BindDescriptorSet(0, set, m_Pipeline);
        uint32_t groupsX = 0;
        uint32_t groupsY = 0;
        WindowInputMaskReadback::DispatchGroups(params, groupsX, groupsY);
        commands->Dispatch(groupsX, groupsY, 1);
        commands->End();
        m_Device->ExecuteCommandLists({commands.get()});
        m_Device->WaitForIdle();

        WindowInputMask mask = WindowInputMask::Clear(kWidth, kHeight, kCell);
        EXPECT_EQ(mask.Bits.size() * sizeof(uint32_t), maskBytes);
        mapped = m_Device->MapBuffer(result);
        EXPECT_NE(mapped, nullptr);
        if (mapped)
            std::memcpy(mask.Bits.data(), mapped, static_cast<size_t>(maskBytes));
        m_Device->UnmapBuffer(result);
        return mask;
    }

    std::unique_ptr<IDevice> m_Device;
    DescriptorSetLayoutDesc m_Layout{};
    PipelineHandle m_Pipeline{};
    SamplerHandle m_Sampler{};
    std::vector<TextureHandle> m_Textures;
    std::vector<BufferHandle> m_Buffers;
    std::vector<DescriptorSetHandle> m_Sets;
};
} // namespace

TEST(WindowInputMaskParams, TheGridCoversTheImageWithWholeCellsAndTheDispatchCoversTheGrid)
{
    const WindowInputMaskReadback::ParamsGPU params = WindowInputMaskReadback::MakeParams(kWidth, kHeight, 0.5f);
    EXPECT_EQ(params.Cells[0], 38u);
    EXPECT_EQ(params.Cells[1], 6u);
    EXPECT_EQ(params.WordsPerRow, 2u);
    EXPECT_EQ(WindowInputMaskReadback::MaskBytes(params), 6u * 2u * sizeof(uint32_t));
    uint32_t groupsX = 0;
    uint32_t groupsY = 0;
    WindowInputMaskReadback::DispatchGroups(params, groupsX, groupsY);
    EXPECT_EQ(groupsX, 5u);
    EXPECT_EQ(groupsY, 1u);
}

TEST_F(WindowInputMaskComputeTest, ACellTakesThePointerWhenAnyPixelInItIsHalfOpaque)
{
    const Image image = Pattern();
    const WindowInputMask mask = Reduce(image, 0.5f);
    EXPECT_EQ(mask, Reference(image, 0.5f));
    EXPECT_TRUE(mask.IsSet(0, 0));
    EXPECT_TRUE(mask.IsSet(32, 0));
    EXPECT_FALSE(mask.IsSet(32, 1));
    EXPECT_TRUE(mask.IsSet(37, 5));
    EXPECT_TRUE(mask.IsSet(10, 2));
    EXPECT_TRUE(mask.IsSet(11, 2));
    EXPECT_FALSE(mask.IsSet(12, 2));
    EXPECT_FALSE(mask.IsSet(1, 0));
}

TEST_F(WindowInputMaskComputeTest, ALowerThresholdLetsFainterPixelsTakeThePointer)
{
    const Image image = Pattern();
    const WindowInputMask mask = Reduce(image, 1.0f / 255.0f);
    EXPECT_EQ(mask, Reference(image, 1.0f / 255.0f));
    EXPECT_TRUE(mask.IsSet(32, 1));
}

TEST_F(WindowInputMaskComputeTest, AFullyTransparentImageTakesThePointerNowhere)
{
    const WindowInputMask mask = Reduce(Image{}, 0.5f);
    EXPECT_TRUE(std::all_of(mask.Bits.begin(), mask.Bits.end(), [](uint32_t word) { return word == 0; }));
}
