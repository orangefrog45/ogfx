#include "ogfx/pch.h"
#include "ogfx/resources/Image.h"
#include "ogfx/VkCommon.h"

using namespace ogfx;

Image2D::Image2D(const Image2DSpec& spec) {
    SetSpec(spec);
}

void Image2D::CreateSampler() {
    vk::SamplerCreateInfo sampler_info{};
    sampler_info.magFilter = vk::Filter::eLinear;
    sampler_info.minFilter = vk::Filter::eLinear;
    sampler_info.addressModeU = m_spec.address_mode;
    sampler_info.addressModeV = m_spec.address_mode;
    sampler_info.addressModeW = m_spec.address_mode;
    const auto& physical_device = VkContext::GetPhysicalDevice().vkb_device;
    sampler_info.anisotropyEnable = physical_device.features.samplerAnisotropy;
    sampler_info.maxAnisotropy = physical_device.features.samplerAnisotropy
                                     ? physical_device.properties.limits.maxSamplerAnisotropy
                                     : 1.0f;
    sampler_info.borderColor = vk::BorderColor::eFloatOpaqueBlack;
    // Coordinates are in range [0, 1], not [0, tex_pixel_extents]
    sampler_info.unnormalizedCoordinates = false;
    sampler_info.compareEnable = false;
    sampler_info.compareOp = vk::CompareOp::eAlways;
    sampler_info.mipmapMode = vk::SamplerMipmapMode::eLinear;
    sampler_info.mipLodBias = 0.f;
    sampler_info.minLod = 0.f;
    sampler_info.maxLod = (float)m_spec.mip_levels;

    m_sampler = VkContext::GetLogicalDevice().device.createSamplerUnique(sampler_info);
}

void Image2D::BlitTo(Image2D& dst, unsigned dst_mip, unsigned src_mip,
                     vk::ImageLayout start_src_layout, vk::ImageLayout start_dst_layout,
                     vk::ImageLayout final_src_layout, vk::ImageLayout final_dst_layout,
                     vk::Filter filter, std::optional<vk::Semaphore> wait_semaphore,
                     std::optional<vk::CommandBuffer> cmd_buf) {
    vk::UniqueCommandBuffer temp;
    vk::CommandBuffer cmd;
    if (cmd_buf.has_value()) {
        cmd = cmd_buf.value();
    } else {
        temp = BeginSingleTimeCommands();
        cmd = *temp;
    }

    float src_div = lml::pow(2.f, (float)src_mip);
    float dst_div = lml::pow(2.f, (float)dst_mip);

    vk::ImageBlit blits;
    blits.srcOffsets[0] = vk::Offset3D{0, 0, 0};
    blits.srcOffsets[1] = vk::Offset3D{
        lml::max((int32_t)((float)m_spec.size.x / src_div), 1),
        lml::max((int32_t)((float)m_spec.size.y / src_div), 1), 1
    };
    blits.srcSubresource.aspectMask = m_spec.aspect_flags;
    blits.srcSubresource.mipLevel = src_mip;
    blits.srcSubresource.baseArrayLayer = 0;
    blits.srcSubresource.layerCount = 1;
    blits.dstOffsets[0] = vk::Offset3D{0, 0, 0};
    blits.dstOffsets[1] = vk::Offset3D{
        lml::max((int32_t)((float)dst.m_spec.size.x / dst_div), 1),
        lml::max((int32_t)((float)dst.m_spec.size.y / dst_div), 1), 1
    };
    blits.dstSubresource.aspectMask = dst.m_spec.aspect_flags;
    blits.dstSubresource.mipLevel = dst_mip;
    blits.dstSubresource.baseArrayLayer = 0;
    blits.dstSubresource.layerCount = 1;

    TransitionImageLayout(start_src_layout, vk::ImageLayout::eTransferSrcOptimal,
                          vk::AccessFlagBits::eTransferRead,
                          vk::AccessFlagBits::eTransferRead,
                          vk::PipelineStageFlagBits::eTransfer,
                          vk::PipelineStageFlagBits::eTransfer, cmd, src_mip, 1);

    dst.TransitionImageLayout(start_dst_layout, vk::ImageLayout::eTransferDstOptimal,
                              vk::AccessFlagBits::eTransferWrite,
                              vk::AccessFlagBits::eTransferWrite,
                              vk::PipelineStageFlagBits::eTransfer,
                              vk::PipelineStageFlagBits::eTransfer, cmd, dst_mip, 1);

    cmd.blitImage(m_image, vk::ImageLayout::eTransferSrcOptimal, dst.m_image,
                  vk::ImageLayout::eTransferDstOptimal, blits, filter);

    TransitionImageLayout(vk::ImageLayout::eTransferSrcOptimal, final_src_layout,
                          vk::AccessFlagBits::eTransferRead,
                          vk::AccessFlagBits::eTransferRead,
                          vk::PipelineStageFlagBits::eTransfer,
                          vk::PipelineStageFlagBits::eTransfer, cmd, src_mip, 1);

    dst.TransitionImageLayout(vk::ImageLayout::eTransferDstOptimal, final_dst_layout,
                              vk::AccessFlagBits::eTransferWrite,
                              vk::AccessFlagBits::eTransferWrite,
                              vk::PipelineStageFlagBits::eTransfer,
                              vk::PipelineStageFlagBits::eTransfer, cmd, dst_mip, 1);

    if (cmd_buf.has_value())
        return;

    if (wait_semaphore.has_value())
        EndSingleTimeCommands(
            cmd, std::make_pair(wait_semaphore.value(),
                                vk::PipelineStageFlagBits::eTransfer));
    else
        EndSingleTimeCommands(cmd);
}

void Image2D::CreateImage(VmaAllocationCreateFlags flags) {
    if (m_owns_image) {
        vk::ImageCreateInfo image_info{};
        image_info.imageType = m_spec.Is3D() ? vk::ImageType::e3D : vk::ImageType::e2D;
        image_info.extent.width = m_spec.size.x;
        image_info.extent.height = m_spec.size.y;
        image_info.extent.depth = m_spec.depth;
        image_info.mipLevels = m_spec.mip_levels;
        image_info.arrayLayers = m_spec.array_layers;
        image_info.format = m_spec.format;
        image_info.tiling = m_spec.tiling;
        image_info.initialLayout = vk::ImageLayout::eUndefined;
        image_info.usage = m_spec.usage;
        image_info.sharingMode = vk::SharingMode::eExclusive;
        // Image only used by one queue family
        image_info.samples = vk::SampleCountFlagBits::e1; // Multisampling config, ignore

        auto im_info = static_cast<VkImageCreateInfo>(image_info);
        VmaAllocationCreateInfo alloc_info{};
        alloc_info.usage = VMA_MEMORY_USAGE_AUTO;
        alloc_info.flags = flags;

        OGFX_VK_CHECK(
            vmaCreateImage(VkContext::GetAllocator(), &im_info, &alloc_info,
                reinterpret_cast<VkImage*>(&m_image), &m_allocation, nullptr));

        if (!m_image)
            return;
    }

    CreateSampler();
    CreateImageView();
}

void Image2D::CreateExternalSharedImage(VmaAllocationCreateFlags flags) {
    OGFX_ASSERT(m_owns_image);

    vk::ImageCreateInfo image_info{};
    image_info.imageType = vk::ImageType::e2D;
    image_info.extent.width = m_spec.size.x;
    image_info.extent.height = m_spec.size.y;
    image_info.extent.depth = 1;
    image_info.mipLevels = m_spec.mip_levels;
    image_info.arrayLayers = m_spec.array_layers;
    image_info.format = m_spec.format;
    image_info.tiling = m_spec.tiling;
    image_info.initialLayout = vk::ImageLayout::eUndefined;
    image_info.usage = m_spec.usage;
    image_info.sharingMode = vk::SharingMode::eExclusive;
    image_info.samples = vk::SampleCountFlagBits::e1;

    vk::ExternalMemoryImageCreateInfo external_ci{};
    external_ci.handleTypes = vk::ExternalMemoryHandleTypeFlagBits::eOpaqueWin32;

    image_info.pNext = &external_ci;

    auto im_info = static_cast<VkImageCreateInfo>(image_info);
    VmaAllocationCreateInfo alloc_info{};
    alloc_info.usage = VMA_MEMORY_USAGE_AUTO;
    alloc_info.flags = flags;

    uint32_t mem_type_idx;
    OGFX_VK_CHECK(vmaFindMemoryTypeIndexForImageInfo(VkContext::GetAllocator(),
        reinterpret_cast<const VkImageCreateInfo*>(&image_info), &alloc_info, &
        mem_type_idx));

    constexpr static VkExportMemoryAllocateInfoKHR export_info = {
        VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO_KHR,
        nullptr,
        VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT
    };

    VmaPoolCreateInfo pool_info = {};
    pool_info.memoryTypeIndex = mem_type_idx;
    pool_info.pMemoryAllocateNext = (void*)&export_info;

    VmaPool pool;
    OGFX_VK_CHECK(vmaCreatePool(VkContext::GetAllocator(), &pool_info, &pool));

    alloc_info.pool = pool;

    OGFX_VK_CHECK(vmaCreateImage(VkContext::GetAllocator(), &im_info, &alloc_info,
        reinterpret_cast<VkImage*>(&m_image), &m_allocation, nullptr));

    CreateImageView();
    CreateSampler();
}

void* Image2D::GetWin32Handle() {
    HANDLE handle = nullptr;
    OGFX_VK_CHECK(
        vmaGetMemoryWin32Handle(VkContext::GetAllocator(), m_allocation, nullptr, &handle
        ));
    return handle;
}

void Image2D::GenerateMipmaps(vk::ImageLayout start_layout) {
    auto cmd = BeginSingleTimeCommands();
    for (uint32_t i = 1; i < m_spec.mip_levels; i++) {
        BlitTo(*this, i, i - 1, start_layout, start_layout, start_layout, start_layout,
               vk::Filter::eLinear, std::nullopt, *cmd);
    }
    EndSingleTimeCommands(*cmd);
}

void Image2D::RecordMipmaps(vk::CommandBuffer cmd, vk::ImageLayout mip0_layout,
                            vk::AccessFlags mip0_access, vk::PipelineStageFlags mip0_stage,
                            vk::ImageLayout final_layout, vk::AccessFlags final_access,
                            vk::PipelineStageFlags final_stage) {
    const uint32_t mips = m_spec.mip_levels;
    if (mips <= 1) {
        TransitionImageLayout(mip0_layout, final_layout, mip0_access, final_access, mip0_stage,
                              final_stage, cmd);
        return;
    }

    TransitionImageLayout(mip0_layout, vk::ImageLayout::eTransferSrcOptimal, mip0_access,
                          vk::AccessFlagBits::eTransferRead, mip0_stage,
                          vk::PipelineStageFlagBits::eTransfer, cmd, 0, 1);
    // Earlier reads of the lower mips, such as last frame's sampling, finish before they're
    // overwritten
    TransitionImageLayout(vk::ImageLayout::eUndefined, vk::ImageLayout::eTransferDstOptimal,
                          vk::AccessFlagBits::eNone, vk::AccessFlagBits::eTransferWrite,
                          vk::PipelineStageFlagBits::eAllCommands,
                          vk::PipelineStageFlagBits::eTransfer, cmd, 1, mips - 1);

    vk::Offset3D size{(int32_t)m_spec.size.x, (int32_t)m_spec.size.y, 1};
    for (uint32_t mip = 1; mip < mips; mip++) {
        vk::ImageBlit blit{};
        blit.srcSubresource = {m_spec.aspect_flags, mip - 1, 0, 1};
        blit.srcOffsets[1] = size;
        size.x = std::max(size.x / 2, 1);
        size.y = std::max(size.y / 2, 1);
        blit.dstSubresource = {m_spec.aspect_flags, mip, 0, 1};
        blit.dstOffsets[1] = size;
        cmd.blitImage(m_image, vk::ImageLayout::eTransferSrcOptimal, m_image,
                      vk::ImageLayout::eTransferDstOptimal, blit, vk::Filter::eLinear);

        TransitionImageLayout(vk::ImageLayout::eTransferDstOptimal,
                              vk::ImageLayout::eTransferSrcOptimal,
                              vk::AccessFlagBits::eTransferWrite,
                              vk::AccessFlagBits::eTransferRead,
                              vk::PipelineStageFlagBits::eTransfer,
                              vk::PipelineStageFlagBits::eTransfer, cmd, mip, 1);
    }

    TransitionImageLayout(vk::ImageLayout::eTransferSrcOptimal, final_layout,
                          vk::AccessFlagBits::eTransferWrite, final_access,
                          vk::PipelineStageFlagBits::eTransfer, final_stage, cmd, 0, mips);
}

vk::UniqueImageView Image2D::CreateMipView(uint32_t mip) const {
    vk::ImageViewCreateInfo info{};
    info.image = m_image;
    info.viewType = vk::ImageViewType::e2D;
    info.format = m_spec.format;
    info.subresourceRange = vk::ImageSubresourceRange{m_spec.aspect_flags, mip, 1, 0, 1};
    return VkContext::GetLogicalDevice().device.createImageViewUnique(info);
}

vk::UniqueImageView Image2D::CreateLayerView(uint32_t layer) const {
    vk::ImageViewCreateInfo info{};
    info.image = m_image;
    info.viewType = vk::ImageViewType::e2D;
    info.format = m_spec.format;
    info.subresourceRange = vk::ImageSubresourceRange{m_spec.aspect_flags, 0, 1, layer, 1};
    return VkContext::GetLogicalDevice().device.createImageViewUnique(info);
}

void Image2D::DestroyImage() {
    if (m_image != VK_NULL_HANDLE && m_owns_image) {
        vmaDestroyImage(VkContext::GetAllocator(), m_image, m_allocation);
        m_image = VK_NULL_HANDLE;
    }

    if (m_sampler)
        m_sampler.reset();

    if (m_view)
        m_view.reset();
}

void Image2D::TransitionImageLayout(vk::ImageLayout old_layout,
                                    vk::ImageLayout new_layout,
                                    vk::AccessFlags src_access,
                                    vk::AccessFlags dst_access,
                                    vk::PipelineStageFlags src_stage,
                                    vk::PipelineStageFlags dst_stage,
                                    vk::CommandBuffer buf, unsigned mip_level,
                                    unsigned level_count) {
    bool temporary_buf = !buf;
    vk::UniqueCommandBuffer temp_handle;

    if (temporary_buf) {
        temp_handle = BeginSingleTimeCommands();
        buf = *temp_handle;
    }

    vk::ImageMemoryBarrier barrier{};
    barrier.oldLayout = old_layout;
    barrier.newLayout = new_layout;
    barrier.srcQueueFamilyIndex = vk::QueueFamilyIgnored;
    // Not transfering queue family ownership so leave at ignore
    barrier.dstQueueFamilyIndex = vk::QueueFamilyIgnored;
    barrier.image = GetImage();
    barrier.srcAccessMask = src_access;
    barrier.dstAccessMask = dst_access;
    barrier.subresourceRange.aspectMask = m_spec.aspect_flags;
    barrier.subresourceRange.baseMipLevel = mip_level;
    barrier.subresourceRange.baseArrayLayer = 0;
    barrier.subresourceRange.levelCount = level_count;
    barrier.subresourceRange.layerCount = m_spec.array_layers;

    buf.pipelineBarrier(src_stage, dst_stage, {}, {}, {}, barrier);

    if (temporary_buf)
        EndSingleTimeCommands(buf);
}

void Image2D::PipelineBarrier(vk::ImageLayout layout, vk::AccessFlags src_access,
                              vk::AccessFlags dst_access,
                              vk::PipelineStageFlags src_stage,
                              vk::PipelineStageFlags dst_stage, vk::CommandBuffer buf,
                              unsigned mip_level,
                              unsigned level_count) {
    TransitionImageLayout(layout, layout, src_access, dst_access, src_stage, dst_stage,
                          buf, mip_level, level_count);
}

vk::DeviceMemory Image2D::GetMemory() {
    VmaAllocationInfo alloc_info;
    vmaGetAllocationInfo(VkContext::GetAllocator(), m_allocation, &alloc_info);
    return alloc_info.deviceMemory;
}

size_t Image2D::GetAllocationSize() {
    VmaAllocationInfo alloc_info;
    vmaGetAllocationInfo(VkContext::GetAllocator(), m_allocation, &alloc_info);
    return alloc_info.size;
}

vk::UniqueImageView Image2D::CreateImageView(const Image2D& image,
                                             std::optional<vk::Format> fmt) {
    vk::ImageViewCreateInfo info{};
    info.image = image.m_image;
    const bool array = image.m_spec.array_view || image.m_spec.array_layers > 1;
    info.viewType = image.m_spec.Is3D() ? vk::ImageViewType::e3D
                    : array             ? vk::ImageViewType::e2DArray
                                        : vk::ImageViewType::e2D;
    info.format = fmt.has_value() ? fmt.value() : image.m_spec.format;
    info.subresourceRange.aspectMask = image.m_spec.aspect_flags;
    info.subresourceRange.baseMipLevel = 0;
    info.subresourceRange.baseArrayLayer = 0;
    info.subresourceRange.levelCount = image.m_spec.mip_levels;
    info.subresourceRange.layerCount = image.m_spec.array_layers;

    return VkContext::GetLogicalDevice().device.createImageViewUnique(info);
}


void Image2D::CreateImageView() {
    OGFX_ASSERT(!m_view);
    m_view = CreateImageView(*this);
}

vk::RenderingAttachmentInfo Image2D::CreateAttachmentInfo(
    vk::AttachmentLoadOp load_op, vk::AttachmentStoreOp store_op, vk::ImageLayout layout,
    vk::ClearColorValue clear_val) {
    vk::RenderingAttachmentInfo attachment_info{};
    attachment_info.loadOp = load_op;
    attachment_info.storeOp = store_op;
    attachment_info.imageView = GetImageView();
    attachment_info.imageLayout = layout;
    attachment_info.clearValue = clear_val;

    return attachment_info;
}

vk::ImageSubresourceRange Image2D::GetFullSubresourceRange(
    vk::ImageAspectFlags aspect_mask) const {
    vk::ImageSubresourceRange sub_image{};
    sub_image.aspectMask = aspect_mask;
    sub_image.baseMipLevel = 0;
    sub_image.levelCount = VK_REMAINING_MIP_LEVELS;
    sub_image.baseArrayLayer = 0;
    sub_image.layerCount = VK_REMAINING_ARRAY_LAYERS;
    return sub_image;
}

vk::DescriptorImageInfo Image2D::GetDescriptorInfo(vk::ImageLayout layout) const {
    vk::DescriptorImageInfo descriptor_image_info{};
    descriptor_image_info.sampler = *m_sampler;
    descriptor_image_info.imageView = *m_view;
    descriptor_image_info.imageLayout = layout;

    return descriptor_image_info;
}

vk::WriteDescriptorSet Image2D::GetWriteDescriptorSet(
    uint32_t binding, vk::DescriptorImageInfo* image_info) const {
    vk::WriteDescriptorSet write_descriptor;
    write_descriptor.descriptorType = vk::DescriptorType::eStorageImage;
    write_descriptor.descriptorCount = 1;
    write_descriptor.pImageInfo = image_info;
    write_descriptor.dstBinding = binding;

    return write_descriptor;
}


// FullscreenImage2D::FullscreenImage2D(vk::ImageLayout initial_layout) : m_initial_layout(initial_layout) {
// 	m_swapchain_invalidate_listener.callback = [this](Event const* p_event) {
// 		auto* p_casted = dynamic_cast<SwapchainInvalidateEvent const*>(p_event);
// 		m_swapchain_invalidate_event_data = *p_casted;
// 	};
//
// 	m_frame_start_listener.callback = [this]([[maybe_unused]] Event const* p_event) {
// 		if (!m_swapchain_invalidate_event_data.has_value() || !m_image)
// 			return;
//
// 		bool has_sampler = static_cast<bool>(m_sampler);
// 		bool has_view = static_cast<bool>(m_view);
// 		m_spec.size = m_swapchain_invalidate_event_data.value().new_swapchain_extents;
//
// 		DestroyImage();
//
// 		CreateImage();
// 		if (has_sampler) CreateSampler();
// 		if (has_view) CreateImageView();
//
// 		DispatchResourceEvent(S_VkResourceEvent::ResourceEventType::CREATE);
// 		m_swapchain_invalidate_event_data.reset();
//
// 		TransitionImageLayout(vk::ImageLayout::eUndefined, m_initial_layout, vk::AccessFlagBits::eNone, vk::AccessFlagBits::eNone, vk::PipelineStageFlagBits::eTopOfPipe, vk::PipelineStageFlagBits::eTopOfPipe);
// 	};
//
// 	EventManagerG::RegisterListener<SwapchainInvalidateEvent>(m_swapchain_invalidate_listener);
// 	EventManagerG::RegisterListener<FrameStartEvent>(m_frame_start_listener);
// }
