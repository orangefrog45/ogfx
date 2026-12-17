#include "ogfx/pch.h"
#include "ogfx/resources/BindlessDescriptors.h"

#include <array>

using namespace ogfx;

namespace {
    vk::Sampler CreateSampler(vk::Filter filter, vk::SamplerAddressMode address_mode) {
        vk::SamplerCreateInfo info{};
        info.magFilter = filter;
        info.minFilter = filter;
        info.mipmapMode = filter == vk::Filter::eLinear
                              ? vk::SamplerMipmapMode::eLinear
                              : vk::SamplerMipmapMode::eNearest;
        info.addressModeU = address_mode;
        info.addressModeV = address_mode;
        info.addressModeW = address_mode;
        info.maxLod = vk::LodClampNone;
        return VkContext::GetLogicalDevice().device.createSampler(info);
    }
}

BindlessDescriptors::State& BindlessDescriptors::Get() {
    if (!sp_state) {
        sp_state = new State{};
        Init(*sp_state);
    }
    return *sp_state;
}

void BindlessDescriptors::Init(State& state) {
    const auto& device = VkContext::GetLogicalDevice().device;

    std::array<vk::DescriptorSetLayoutBinding, 2> bindings{};
    bindings[0].binding = TEXTURE_BINDING;
    bindings[0].descriptorType = vk::DescriptorType::eSampledImage;
    bindings[0].descriptorCount = MAX_TEXTURES;
    bindings[0].stageFlags = vk::ShaderStageFlagBits::eAll;
    bindings[1].binding = SAMPLER_BINDING;
    bindings[1].descriptorType = vk::DescriptorType::eSampler;
    bindings[1].descriptorCount = MAX_SAMPLERS;
    bindings[1].stageFlags = vk::ShaderStageFlagBits::eAll;

    // Slots are written while frames using other slots are in flight
    const vk::DescriptorBindingFlags binding_flags =
        vk::DescriptorBindingFlagBits::ePartiallyBound |
        vk::DescriptorBindingFlagBits::eUpdateAfterBind |
        vk::DescriptorBindingFlagBits::eUpdateUnusedWhilePending;
    std::array flags{binding_flags, binding_flags};

    vk::DescriptorSetLayoutBindingFlagsCreateInfo flags_info{};
    flags_info.setBindingFlags(flags);

    vk::DescriptorSetLayoutCreateInfo layout_info{};
    layout_info.flags = vk::DescriptorSetLayoutCreateFlagBits::eUpdateAfterBindPool;
    layout_info.setBindings(bindings);
    layout_info.pNext = &flags_info;
    state.layout = device.createDescriptorSetLayout(layout_info);

    std::array pool_sizes{
        vk::DescriptorPoolSize{vk::DescriptorType::eSampledImage, MAX_TEXTURES},
        vk::DescriptorPoolSize{vk::DescriptorType::eSampler, MAX_SAMPLERS},
    };
    vk::DescriptorPoolCreateInfo pool_info{};
    pool_info.flags = vk::DescriptorPoolCreateFlagBits::eUpdateAfterBind;
    pool_info.maxSets = 1;
    pool_info.setPoolSizes(pool_sizes);
    state.pool = device.createDescriptorPool(pool_info);

    vk::DescriptorSetAllocateInfo alloc_info{};
    alloc_info.descriptorPool = state.pool;
    alloc_info.descriptorSetCount = 1;
    alloc_info.pSetLayouts = &state.layout;
    state.set = device.allocateDescriptorSets(alloc_info)[0];

    // Added in the order of the *_SAMPLER constants
    state.owned_samplers = {
        CreateSampler(vk::Filter::eLinear, vk::SamplerAddressMode::eClampToEdge),
        CreateSampler(vk::Filter::eLinear, vk::SamplerAddressMode::eRepeat),
        CreateSampler(vk::Filter::eNearest, vk::SamplerAddressMode::eClampToEdge),
    };
    for (vk::Sampler sampler : state.owned_samplers)
        (void)AddSampler(sampler);
}

void BindlessDescriptors::Destroy() {
    if (!sp_state)
        return;

    const auto& device = VkContext::GetLogicalDevice().device;
    device.destroyDescriptorPool(sp_state->pool);
    device.destroyDescriptorSetLayout(sp_state->layout);
    for (vk::Sampler sampler : sp_state->owned_samplers)
        device.destroySampler(sampler);

    delete sp_state;
    sp_state = nullptr;
}

vk::DescriptorSetLayout BindlessDescriptors::GetLayout() {
    return Get().layout;
}

vk::DescriptorSet BindlessDescriptors::GetSet() {
    return Get().set;
}

uint32_t BindlessDescriptors::Allocate(std::vector<uint32_t>& free_list, uint32_t& next,
                                       uint32_t max) {
    if (!free_list.empty()) {
        const uint32_t index = free_list.back();
        free_list.pop_back();
        return index;
    }

    if (next >= max) {
        log::Error("Bindless descriptor array is full ({} slots)", max);
        return INVALID_INDEX;
    }
    return next++;
}

uint32_t BindlessDescriptors::AddTexture(vk::ImageView view, vk::ImageLayout layout) {
    State& state = Get();
    const uint32_t index = Allocate(state.free_textures, state.next_texture, MAX_TEXTURES);
    if (index == INVALID_INDEX)
        return index;

    vk::DescriptorImageInfo image_info{nullptr, view, layout};
    vk::WriteDescriptorSet write{};
    write.dstSet = state.set;
    write.dstBinding = TEXTURE_BINDING;
    write.dstArrayElement = index;
    write.descriptorType = vk::DescriptorType::eSampledImage;
    write.descriptorCount = 1;
    write.pImageInfo = &image_info;
    VkContext::GetLogicalDevice().device.updateDescriptorSets(write, {});
    return index;
}

void BindlessDescriptors::RemoveTexture(uint32_t index) {
    if (index == INVALID_INDEX || !sp_state)
        return;
    sp_state->free_textures.push_back(index);
}

uint32_t BindlessDescriptors::AddSampler(vk::Sampler sampler) {
    State& state = Get();
    const uint32_t index = Allocate(state.free_samplers, state.next_sampler, MAX_SAMPLERS);
    if (index == INVALID_INDEX)
        return index;

    vk::DescriptorImageInfo image_info{sampler, nullptr, vk::ImageLayout::eUndefined};
    vk::WriteDescriptorSet write{};
    write.dstSet = state.set;
    write.dstBinding = SAMPLER_BINDING;
    write.dstArrayElement = index;
    write.descriptorType = vk::DescriptorType::eSampler;
    write.descriptorCount = 1;
    write.pImageInfo = &image_info;
    VkContext::GetLogicalDevice().device.updateDescriptorSets(write, {});
    return index;
}

void BindlessDescriptors::RemoveSampler(uint32_t index) {
    if (index == INVALID_INDEX || !sp_state)
        return;
    sp_state->free_samplers.push_back(index);
}

void BindlessDescriptors::Bind(vk::CommandBuffer cmd, vk::PipelineBindPoint bind_point,
                               vk::PipelineLayout layout) {
    const vk::DescriptorSet set = GetSet();
    cmd.bindDescriptorSets(bind_point, layout, SET, set, {});
}
