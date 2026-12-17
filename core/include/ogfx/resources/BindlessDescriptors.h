#pragma once

#include <vector>

#include "ogfx/VkContext.h"

namespace ogfx {
    // One descriptor set shared by every shader
    //
    // layout(set = 1, binding = 0) uniform texture2D g_textures[];
    // layout(set = 1, binding = 1) uniform sampler g_samplers[];
    //
    // Created on first use, Destroy must be called before the Vulkan device is destroyed
    class BindlessDescriptors {
    public:
        static constexpr uint32_t SET = 1;
        static constexpr uint32_t TEXTURE_BINDING = 0;
        static constexpr uint32_t SAMPLER_BINDING = 1;
        static constexpr uint32_t MAX_TEXTURES = 4096;
        static constexpr uint32_t MAX_SAMPLERS = 64;
        static constexpr uint32_t INVALID_INDEX = UINT32_MAX;

        // Samplers created with the set
        static constexpr uint32_t LINEAR_CLAMP_SAMPLER = 0;
        static constexpr uint32_t LINEAR_REPEAT_SAMPLER = 1;
        static constexpr uint32_t NEAREST_CLAMP_SAMPLER = 2;

        [[nodiscard]] static vk::DescriptorSetLayout GetLayout();
        [[nodiscard]] static vk::DescriptorSet GetSet();
        static void Destroy();

        // view must stay alive and in layout until removed. Slots are reused, so removing is only
        // safe once the GPU has finished every frame that may have read it
        [[nodiscard]] static uint32_t AddTexture(vk::ImageView view,
                                                 vk::ImageLayout layout);
        static void RemoveTexture(uint32_t index);

        // The sampler isn't owned, it must outlive its slot
        [[nodiscard]] static uint32_t AddSampler(vk::Sampler sampler);
        static void RemoveSampler(uint32_t index);

        static void Bind(vk::CommandBuffer cmd, vk::PipelineBindPoint bind_point,
                         vk::PipelineLayout layout);

    private:
        struct State {
            vk::DescriptorSetLayout layout;
            vk::DescriptorPool pool;
            vk::DescriptorSet set;
            std::vector<vk::Sampler> owned_samplers;
            std::vector<uint32_t> free_textures;
            std::vector<uint32_t> free_samplers;
            uint32_t next_texture = 0;
            uint32_t next_sampler = 0;
        };

        static State& Get();
        static void Init(State& state);
        static uint32_t Allocate(std::vector<uint32_t>& free_list, uint32_t& next,
                                 uint32_t max);

        static inline State* sp_state = nullptr;
    };
}
