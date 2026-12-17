#define VMA_IMPLEMENTATION
#include "ogfx/pch.h"

#include "ogfx/VkContext.h"
#include "ogfx/multithreading/JobSystem.h"

#include <algorithm>
#include <array>
#include <string_view>

VULKAN_HPP_DEFAULT_DISPATCH_LOADER_DYNAMIC_STORAGE

using namespace ogfx;

static VKAPI_ATTR VkBool32 VKAPI_CALL
VulkanDebugCallback(VkDebugUtilsMessageSeverityFlagBitsEXT messageSeverity,
                    VkDebugUtilsMessageTypeFlagsEXT messageType,
                    const VkDebugUtilsMessengerCallbackDataEXT* pCallbackData,
                    [[maybe_unused]] void* pUserData) {
    // Depth only passes, such as shadow maps, discard the colour their shaders write on purpose by
    // leaving the colour attachments null
    constexpr std::string_view IGNORED_ID = "Undefined-Value-ShaderOutputNotConsumed-DynamicRendering";
    if (pCallbackData->pMessageIdName && pCallbackData->pMessageIdName == IGNORED_ID)
        return VK_FALSE;

    std::string type;
    if (messageType & VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT)
        type = "GENERAL";
    else if (messageType & VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT)
        type = "VALIDATION";
    else if (messageType & VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT)
        type = "PERFORMANCE";

    std::string message = std::format("[VK][{}][{}]: {}", type,
                                      pCallbackData->pMessageIdName ? pCallbackData->pMessageIdName : "",
                                      pCallbackData->pMessage);

    if (messageSeverity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT) {
        log::Trace(message);
    } else if (messageSeverity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT) {
        log::Info(message);
    } else if (messageSeverity &
        VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) {
        log::Warn(message);
    } else if (messageSeverity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
        log::Error(message);
    }

    return VK_FALSE;
}

void VkContext::IPickPhysicalDevice(std::optional<vk::SurfaceKHR> surface) {
    VkPhysicalDeviceVulkan13Features features{
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES
    };
    features.dynamicRendering = true;
    features.synchronization2 = true;

    VkPhysicalDeviceVulkan12Features features12{
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES
    };
    features12.bufferDeviceAddress = true;
    features12.descriptorIndexing = true;
    features12.timelineSemaphore = true;
    // Buffer references to tightly packed structs, such as Canvas quads and vec3 arrays
    features12.scalarBlockLayout = true;
    // BindlessDescriptors
    features12.runtimeDescriptorArray = true;
    features12.descriptorBindingPartiallyBound = true;
    features12.descriptorBindingSampledImageUpdateAfterBind = true;
    features12.descriptorBindingUpdateUnusedWhilePending = true;
    features12.shaderSampledImageArrayNonUniformIndexing = true;

    VkPhysicalDeviceVulkan14Features features14{
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_4_FEATURES
    };
    // Lets fragment shaders read attachments written by earlier draws in the same rendering
    features14.dynamicRenderingLocalRead = true;
    features14.hostImageCopy = true;
    features14.pushDescriptor = true;

    VkPhysicalDeviceFeatures core_features{};
    // Fragment shaders writing storage images, such as the fractal's hit distances
    core_features.fragmentStoresAndAtomics = true;
    // Storage images in formats such as rg16f
    core_features.shaderStorageImageExtendedFormats = true;

    vkb::PhysicalDeviceSelector selector{m_vkb_instance};

    vk::PhysicalDeviceShaderObjectFeaturesEXT shader_object_features{};
    shader_object_features.shaderObject = true;

    selector.set_minimum_version(1, 4)
            .set_required_features(core_features)
            .set_required_features_13(features)
            .set_required_features_12(features12)
            .set_required_features_14(features14)
            .add_required_extension(VK_EXT_SHADER_OBJECT_EXTENSION_NAME)
            .add_required_extension(VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME)
            .add_required_extension("VK_KHR_external_memory")
            .add_required_extension("VK_KHR_external_memory_win32")
            .add_required_extension(VK_EXT_HOST_IMAGE_COPY_EXTENSION_NAME)
            .add_required_extension_features(shader_object_features);

    if (surface.has_value())
        selector.set_surface(surface.value());
    else
        selector.defer_surface_initialization();

    m_physical_device.vkb_device = selector.select().value();
    m_physical_device.device = m_physical_device.vkb_device.physical_device;

    // Samplers only filter anisotropically when this ends up enabled
    VkPhysicalDeviceFeatures optional_features{};
    optional_features.samplerAnisotropy = true;
    m_physical_device.vkb_device.enable_features_if_present(optional_features);

    VkPhysicalDeviceFeatures wireframe_features{};
    wireframe_features.fillModeNonSolid = true;
    m_physical_device.supports_wireframe =
        m_physical_device.vkb_device.enable_features_if_present(wireframe_features);

    auto& vkb_device = m_physical_device.vkb_device;

    // Third party shaders (such as AMD FSR's) pick 16-bit variants that use these whenever the GPU
    // supports them
    VkPhysicalDeviceFeatures int16_features{};
    int16_features.shaderInt16 = true;
    vkb_device.enable_features_if_present(int16_features);
    VkPhysicalDeviceComputeShaderDerivativesFeaturesKHR derivative_features{
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COMPUTE_SHADER_DERIVATIVES_FEATURES_KHR
    };
    derivative_features.computeDerivativeGroupLinear = true;
    if (vkb_device.is_extension_present(VK_KHR_COMPUTE_SHADER_DERIVATIVES_EXTENSION_NAME) &&
        vkb_device.enable_extension_features_if_present(derivative_features))
        vkb_device.enable_extension_if_present(VK_KHR_COMPUTE_SHADER_DERIVATIVES_EXTENSION_NAME);

    VkPhysicalDeviceAccelerationStructureFeaturesKHR acceleration_structure_features{
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR
    };
    acceleration_structure_features.accelerationStructure = true;
    VkPhysicalDeviceRayQueryFeaturesKHR ray_query_features{
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR
    };
    ray_query_features.rayQuery = true;

    constexpr std::array ray_query_extensions{
        VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
        VK_KHR_RAY_QUERY_EXTENSION_NAME,
        VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME,
    };
    m_physical_device.supports_ray_query =
        std::ranges::all_of(ray_query_extensions, [&](const char* p_name) {
            return vkb_device.is_extension_present(p_name);
        }) &&
        vkb_device.enable_extension_features_if_present(acceleration_structure_features) &&
        vkb_device.enable_extension_features_if_present(ray_query_features);
    if (m_physical_device.supports_ray_query) {
        for (const char* p_name : ray_query_extensions)
            vkb_device.enable_extension_if_present(p_name);
    }
    log::Info("Ray queries {}", m_physical_device.supports_ray_query ? "supported" : "unsupported");
}

void VkContext::ICreateLogicalDevice() {
    vkb::DeviceBuilder device_builder{m_physical_device.vkb_device};
    m_device.vkb_device = device_builder.build().value();
    m_device.device = m_device.vkb_device.device;
    volkLoadDevice(m_device.device);
    VULKAN_HPP_DEFAULT_DISPATCHER.init(m_device.device);

    m_device.m_graphics_queue =
        m_device.vkb_device.get_queue(vkb::QueueType::graphics).value();
    m_device.m_graphics_queue_idx =
        m_device.vkb_device.get_queue_index(vkb::QueueType::graphics).value();

    auto vkb_present_queue =
        m_device.vkb_device.get_queue(vkb::QueueType::present);
    if (vkb_present_queue.has_value()) {
        m_device.m_presentation_queue = vkb_present_queue.value();
        m_device.m_presentation_queue_idx =
            m_device.vkb_device.get_queue_index(vkb::QueueType::present).value();
    }
}

void VkContext::CreateCommandPools() {
    auto num_threads = std::thread::hardware_concurrency();
    std::vector<std::thread::id> thread_ids = JobSystem::GetThreadIDs();

    vk::CommandPoolCreateInfo pool_info{};
    pool_info.queueFamilyIndex = Get().m_device.GetGraphicsQueueIdx();
    pool_info.flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer;

    for (unsigned i = 0; i < num_threads; i++) {
        for (FrameInFlightIndex fif = 0; fif < MAX_FRAMES_IN_FLIGHT; fif++) {
            vk::CommandPool pool;
            OGFX_VK_CHECK(vkCreateCommandPool(
                GetLogicalDevice().device,
                reinterpret_cast<VkCommandPoolCreateInfo *>(&pool_info), nullptr,
                reinterpret_cast<VkCommandPool *>(&pool)));

            Get().m_cmd_pools[thread_ids[i]][fif] = pool;
        }
    }
}

void VkContext::ICreateInstance(const char* app_name) {
    if (m_loader_override)
        volkInitializeCustom(m_loader_override);
    else
        OGFX_VK_CHECK(volkInitialize());
    VULKAN_HPP_DEFAULT_DISPATCHER.init(vkGetInstanceProcAddr);
    std::vector<const char*> extensions = {
        VK_KHR_SURFACE_EXTENSION_NAME,
#if defined(_WIN32)
        "VK_KHR_win32_surface",
#endif
#if defined(__APPLE__)
        "VK_MVK_macos_surface"
#endif
#if defined(__linux__)
        "VK_KHR_xcb_surface"
#endif
        VK_EXT_DEBUG_UTILS_EXTENSION_NAME,
        VK_KHR_EXTERNAL_MEMORY_CAPABILITIES_EXTENSION_NAME
    };

    vkb::InstanceBuilder builder = m_loader_override ? vkb::InstanceBuilder{m_loader_override} : vkb::InstanceBuilder{};

    auto inst_ret = builder.set_app_name(app_name)
                           .request_validation_layers(true)
                           .set_debug_callback(VulkanDebugCallback)
                           .require_api_version(1, 4, 1)
                           .enable_extensions(extensions.size(), extensions.data())
                           .build();

    if (inst_ret.has_value()) {
        m_vkb_instance = inst_ret.value();
    } else {
        log::Error("Failed to create instance:");
        for (const auto& reason : inst_ret.detailed_failure_reasons()) {
            log::Error(reason);
        }

        OGFX_BREAKPOINT();
    }

    m_instance = m_vkb_instance.instance;
    m_debug_messenger = m_vkb_instance.debug_messenger;

    volkLoadInstance(m_instance);
    VULKAN_HPP_DEFAULT_DISPATCHER.init(m_instance);
}

void VkContext::I_InitVMA() {
    VmaAllocatorCreateInfo alloc_info{};
    alloc_info.device = m_device.device;
    alloc_info.physicalDevice = m_physical_device.device;
    alloc_info.instance = m_instance;
    alloc_info.vulkanApiVersion = VK_API_VERSION_1_4;
    alloc_info.flags = VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT |
        VMA_ALLOCATOR_CREATE_KHR_EXTERNAL_MEMORY_WIN32_BIT;

    VmaVulkanFunctions vulkan_functions{};
    OGFX_VK_CHECK(
        vmaImportVulkanFunctionsFromVolk(&alloc_info, &vulkan_functions));

    alloc_info.pVulkanFunctions = &vulkan_functions;
    OGFX_VK_CHECK(vmaCreateAllocator(&alloc_info, &m_allocator));
}

void VkContext::ICleanup() {
    vmaDestroyAllocator(m_allocator);

    for (auto& [thread_id, cmd_pools] : m_cmd_pools) {
        for (FrameInFlightIndex i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
            vkDestroyCommandPool(m_device.device, cmd_pools[i], nullptr);
        }
    }

    vkDestroyDevice(m_device.device, nullptr);
    vkb::destroy_debug_utils_messenger(m_instance, m_debug_messenger);
    vkDestroyInstance(m_instance, nullptr);
}
