#pragma once

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif

#include <unordered_map>
#include <thread>
#include <mutex>
#include <optional>

#define NOMINMAX
#define VK_USE_PLATFORM_WIN32_KHR
#define VK_NO_PROTOTYPES
#include <volk.h>
#include <vulkan/vulkan.hpp>
#include <vk_mem_alloc.h>
#include <VkBootstrap.h>

#include "ogfx/util/VkUtil.h"
#include "ogfx/util/Log.h"

namespace ogfx {
    using FrameInFlightIndex = uint8_t;

    // THIS SHOULD NEVER BE ABOVE 4
    constexpr FrameInFlightIndex MAX_FRAMES_IN_FLIGHT = 3;

    class LogicalDevice {
    public:
        vk::Device device;
        vkb::Device vkb_device;

        void SubmitGraphics(const vk::SubmitInfo& info,
                            std::optional<vk::Fence> fence = std::nullopt) {
            std::lock_guard lock{m_graphics_mux};
            m_graphics_queue.submit(info, fence.has_value() ? fence.value() : nullptr);
        }

        void SubmitGraphics(const vk::SubmitInfo2& info,
                            std::optional<vk::Fence> fence = std::nullopt) {
            std::lock_guard lock{m_graphics_mux};
            m_graphics_queue.submit2(info, fence.has_value() ? fence.value() : nullptr);
        }

        void GraphicsQueueWaitIdle() {
            std::lock_guard lock{m_graphics_mux};
            m_graphics_queue.waitIdle();
        }

        [[nodiscard]] vk::Result SubmitPresentation(const vk::PresentInfoKHR& info) {
            // C API used so eErrorOutOfDateKHR / eSuboptimalKHR are returned instead of thrown
            std::lock_guard lock{m_present_mux};
            auto res = static_cast<vk::Result>(vkQueuePresentKHR(
                m_presentation_queue, reinterpret_cast<const VkPresentInfoKHR*>(&info)));
            return res;
        }

        [[nodiscard]] uint32_t GetGraphicsQueueIdx() const {
            return m_graphics_queue_idx;
        }

        [[nodiscard]] uint32_t GetPresentationQueueIdx() const {
            return m_presentation_queue_idx;
        }

        [[nodiscard]] vk::Queue GetGraphicsQueue() const {
            return m_graphics_queue;
        }

    private:
        std::mutex m_graphics_mux;
        std::mutex m_present_mux;

        vk::Queue m_graphics_queue;
        vk::Queue m_presentation_queue;

        uint32_t m_graphics_queue_idx = 0;
        uint32_t m_presentation_queue_idx = 0;

        friend class VkContext;
    };

    struct PhysicalDevice {
        vk::PhysicalDevice device;
        vkb::PhysicalDevice vkb_device;
        // VK_KHR_ray_query and VK_KHR_acceleration_structure are enabled, they're optional
        bool supports_ray_query = false;
        // fillModeNonSolid is enabled, so polygons can be drawn as lines
        bool supports_wireframe = false;
    };

    class VkContext {
    public:
        inline static VkContext* s_instance = nullptr;

        static void SetInstance(VkContext* ptr) {
            s_instance = ptr;
        }

        static VkContext& Get() {
            if (!s_instance) {
                s_instance = new VkContext();
            }
            return *s_instance;
        }

        static void SetLoaderOverride(PFN_vkGetInstanceProcAddr loader) {
            Get().m_loader_override = loader;
        }

        static void CreateInstance(const char* app_name) {
            OGFX_ASSERT(!Get().m_instance);
            Get().ICreateInstance(app_name);
        }

        static void PickPhysicalDevice(
            std::optional<vk::SurfaceKHR> surface = std::nullopt) {
            Get().IPickPhysicalDevice(surface);
        }

        static void CreateLogicalDevice() {
            Get().ICreateLogicalDevice();
        }


        static vk::CommandPool GetCommandPool() {
            return Get().m_cmd_pools[std::this_thread::get_id()][GetCurrentFIF()];
        }

        static FrameInFlightIndex GetCurrentFIF() {
            return Get().m_current_frame_idx % MAX_FRAMES_IN_FLIGHT;
        }

        static uint64_t GetCurrentFrameIdx() {
            return Get().m_current_frame_idx;
        }

        static void CreateCommandPools();

        static void InitVMA() {
            Get().I_InitVMA();
        }

        static VmaAllocator& GetAllocator() {
            return Get().m_allocator;
        }

        static vk::Instance& GetInstance() {
            return Get().m_instance;
        }

        static PhysicalDevice& GetPhysicalDevice() {
            return Get().m_physical_device;
        }

        static LogicalDevice& GetLogicalDevice() {
            return Get().m_device;
        }

        static void NextFrame() {
            Get().m_current_frame_idx++;
        }

        static void Cleanup() {
            Get().ICleanup();
        }

    private:
        VkContext(const VkContext& other) = delete;
        VkContext() = default;

        void I_InitVMA();

        void ICreateInstance(const char* app_name);

        void IPickPhysicalDevice(std::optional<vk::SurfaceKHR> surface);

        void ICreateLogicalDevice();

        void ICleanup();

        uint64_t m_current_frame_idx = 0;
        PFN_vkGetInstanceProcAddr m_loader_override = nullptr;

        vk::Instance m_instance;
        vkb::Instance m_vkb_instance;

        PhysicalDevice m_physical_device;
        LogicalDevice m_device;

        VkDebugUtilsMessengerEXT m_debug_messenger;

        std::unordered_map<std::thread::id, std::array<
                               vk::CommandPool, MAX_FRAMES_IN_FLIGHT>> m_cmd_pools;
        VmaAllocator m_allocator{};

        friend class App;
    };
}
