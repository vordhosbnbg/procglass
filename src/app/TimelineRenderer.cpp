#include "app/TimelineRenderer.hpp"
#include "app/FrameWork.hpp"
#include "app/PresentDamage.hpp"
#include "app/Typography.hpp"

#include <SDL3/SDL_vulkan.h>
#include <imgui_impl_sdl3.h>

#include <cstdio>
#include <cstring>
#include <utility>
#include <vector>

namespace procglass {
namespace {
// Read by the bundled SDL Wayland frame callback.
constexpr char sdlPresentDamage[] = "procglass.window.vulkan.present_damage";

bool supportsIncrementalPresent(VkPhysicalDevice gpu) {
    uint32_t count = 0;
    if (vkEnumerateDeviceExtensionProperties(gpu, nullptr, &count, nullptr) != VK_SUCCESS || !count)
        return false;
    std::vector<VkExtensionProperties> extensions(count);
    if (vkEnumerateDeviceExtensionProperties(gpu, nullptr, &count, extensions.data()) != VK_SUCCESS)
        return false;
    return std::ranges::any_of(std::span(extensions).first(count), [](const auto& extension) {
        return std::strcmp(extension.extensionName, VK_KHR_INCREMENTAL_PRESENT_EXTENSION_NAME) == 0;
    });
}

bool checked(VkResult result, const char* operation) {
    if (result == VK_SUCCESS)
        return true;
    std::fprintf(stderr, "ProcGlass Vulkan %s failed (%d)\n", operation, result);
    return false;
}
} // namespace
TimelineRenderer::~TimelineRenderer() {
    if (incrementalPresent_)
        SDL_ClearProperty(SDL_GetWindowProperties(window_), sdlPresentDamage);
    if (device_)
        vkDeviceWaitIdle(device_);
    ui_.reset();
    layer_.reset();
    charts_.destroy();
    if (gpuBackend_)
        ImGui_ImplVulkan_Shutdown();
    if (sdlBackend_)
        ImGui_ImplSDL3_Shutdown();
    if (ImGui::GetCurrentContext())
        ImGui::DestroyContext();
    if (device_) {
        target_.destroy(device_);
        cached_.destroy();
        vkDestroyDevice(device_, nullptr);
    }
    if (surface_)
        SDL_Vulkan_DestroySurface(instance_, surface_, nullptr);
    if (instance_)
        vkDestroyInstance(instance_, nullptr);
}

bool TimelineRenderer::chooseDevice() {
    const auto* driver = SDL_GetCurrentVideoDriver();
    const auto* forceFull = SDL_getenv("PROCGLASS_FULL_WINDOW_DAMAGE");
    const bool wantIncremental =
        driver && std::strcmp(driver, "wayland") == 0 && !(forceFull && std::strcmp(forceFull, "1") == 0);
    uint32_t count = 0;
    if (vkEnumeratePhysicalDevices(instance_, &count, nullptr) != VK_SUCCESS)
        return false;
    std::vector<VkPhysicalDevice> devices(count);
    if (vkEnumeratePhysicalDevices(instance_, &count, devices.data()) != VK_SUCCESS)
        return false;
    for (auto gpu : devices) {
        uint32_t families = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(gpu, &families, nullptr);
        std::vector<VkQueueFamilyProperties> props(families);
        vkGetPhysicalDeviceQueueFamilyProperties(gpu, &families, props.data());
        const bool incremental = wantIncremental && supportsIncrementalPresent(gpu);
        for (uint32_t i = 0; i < families; ++i) {
            VkBool32 supported = false;
            if (!(props[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) ||
                vkGetPhysicalDeviceSurfaceSupportKHR(gpu, i, surface_, &supported) != VK_SUCCESS || !supported)
                continue;
            const float priority = 1;
            VkDeviceQueueCreateInfo queueInfo{};
            queueInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
            queueInfo.queueFamilyIndex = i;
            queueInfo.queueCount = 1;
            queueInfo.pQueuePriorities = &priority;
            constexpr const char* extensions[]{VK_KHR_SWAPCHAIN_EXTENSION_NAME,
                                               VK_KHR_INCREMENTAL_PRESENT_EXTENSION_NAME};
            VkPhysicalDeviceFeatures available{}, enabled{};
            vkGetPhysicalDeviceFeatures(gpu, &available);
            enabled.drawIndirectFirstInstance = available.drawIndirectFirstInstance;
            VkDeviceCreateInfo info{};
            info.pEnabledFeatures = &enabled;
            info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
            info.enabledExtensionCount = incremental ? 2 : 1;
            info.ppEnabledExtensionNames = extensions;
            info.queueCreateInfoCount = 1;
            info.pQueueCreateInfos = &queueInfo;
            auto result = vkCreateDevice(gpu, &info, nullptr, &device_);
            if (incremental && result != VK_SUCCESS) {
                info.enabledExtensionCount = 1;
                result = vkCreateDevice(gpu, &info, nullptr, &device_);
            }
            if (result != VK_SUCCESS)
                continue;
            incrementalPresent_ = info.enabledExtensionCount == 2 &&
                                  SDL_SetBooleanProperty(SDL_GetWindowProperties(window_), sdlPresentDamage, true);
            indirect_ = enabled.drawIndirectFirstInstance;
            physical_ = gpu;
            family_ = i;
            volkLoadDevice(device_);
            vkGetDeviceQueue(device_, i, 0, &queue_);
            return true;
        }
    }
    std::fputs("ProcGlass requires a Vulkan graphics queue that can present to this window.\n", stderr);
    return false;
}

bool TimelineRenderer::initialize(SDL_Window* window, bool traceFrames) {
    window_ = window;
#ifndef _WIN32
    if (traceFrames)
        presentationTrace_ = std::make_unique<PresentationTrace>(window);
#else
    (void)traceFrames;
#endif
    auto getProc = reinterpret_cast<PFN_vkGetInstanceProcAddr>(SDL_Vulkan_GetVkGetInstanceProcAddr());
    if (!getProc)
        return false;
    volkInitializeCustom(getProc);
    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "ProcGlass";
    app.apiVersion = VK_API_VERSION_1_0;
    VkInstanceCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    info.pApplicationInfo = &app;
    info.ppEnabledExtensionNames = SDL_Vulkan_GetInstanceExtensions(&info.enabledExtensionCount);
    if (!info.ppEnabledExtensionNames || !checked(vkCreateInstance(&info, nullptr, &instance_), "instance"))
        return false;
    volkLoadInstance(instance_);
    if (!SDL_Vulkan_CreateSurface(window, instance_, nullptr, &surface_) || !chooseDevice())
        return false;
    constexpr VkFormat formats[]{VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM};
    format_ = ImGui_ImplVulkanH_SelectSurfaceFormat(physical_, surface_, formats, 2, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR);
    int width{}, height{};
    if (!SDL_GetWindowSizeInPixels(window, &width, &height) || width <= 0 || height <= 0)
        return false;
    if (!target_.create(physical_, device_, family_, surface_, format_,
                        {static_cast<uint32_t>(width), static_cast<uint32_t>(height)}, incrementalPresent_) ||
        !target_.handle)
        return false;
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    if (!loadDesktopFonts())
        return SDL_SetError("Could not initialize the bundled desktop fonts");
    if (!(sdlBackend_ = ImGui_ImplSDL3_InitForVulkan(window)))
        return false;
    ImGui_ImplVulkan_InitInfo backend{};
    backend.ApiVersion = app.apiVersion;
    backend.Instance = instance_;
    backend.PhysicalDevice = physical_;
    backend.Device = device_;
    backend.QueueFamily = family_;
    backend.Queue = queue_;
    backend.DescriptorPoolSize = 32;
    backend.MinImageCount = 2;
    backend.ImageCount = target_.frames.size();
    backend.PipelineInfoMain.RenderPass = target_.pass;
    gpuBackend_ = ImGui_ImplVulkan_Init(&backend);
    if (gpuBackend_ && !charts_.initialize(physical_, device_, target_.pass))
        std::fputs("ProcGlass could not initialize retained Vulkan charts. Using ImGui chart geometry.\n", stderr);
    if (gpuBackend_) {
        if (indirect_)
            indirect_ = cached_.initialize(physical_, device_, family_, target_.pass);
        layer_ = std::make_unique<ChartLayer>();
        ui_ = std::make_unique<VulkanUi>(physical_, device_);
    }
    return gpuBackend_;
}

std::expected<bool, std::string_view> TimelineRenderer::beginFrame() {
    damage_.count = 0;
    previousScroll_ = false;
    int width{}, height{};
    if (!SDL_GetWindowSizeInPixels(window_, &width, &height))
        return std::unexpected(SDL_GetError());
    if (width <= 0 || height <= 0)
        return false;
    if (rebuild_ || static_cast<uint32_t>(width) != target_.extent.width ||
        static_cast<uint32_t>(height) != target_.extent.height) {
        if (!target_.create(physical_, device_, family_, surface_, format_,
                            {static_cast<uint32_t>(width), static_cast<uint32_t>(height)}, incrementalPresent_))
            return std::unexpected("Unable to recreate the Vulkan swapchain");
        if (!target_.handle)
            return false;
        rebuild_ = false;
    }
    retainedFrame_ = false;
    relayout_ = false;
    layer_->clear();
    charts_.beginFrame(target_.pass, indirect_ && target_.gridPass);
    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    if (FrameWork::current)
        ++FrameWork::current->layouts;
    return true;
}

bool TimelineRenderer::beginMotion() {
    damage_.count = 0;
    auto* data = ImGui::GetDrawData();
    int width{}, height{};
    if (!layer_->attached() || relayout_ || rebuild_ || !data || !SDL_GetWindowSizeInPixels(window_, &width, &height) ||
        width != static_cast<int>(target_.extent.width) || height != static_cast<int>(target_.extent.height))
        return false;
    charts_.beginFrame(target_.pass, indirect_ && target_.gridPass);
    retainedFrame_ = true;
    return true;
}

bool TimelineRenderer::present(DisplayFrameClock* clock) {
    // Only consecutive eligible frames share the same static pixels. A failed
    // attempt, recreated swapchain or non-scroll paint forces full damage.
    const bool previousScroll = std::exchange(previousScroll_, false);
    if (!retainedFrame_)
        ImGui::Render();
    if (!charts_.atlasCurrent()) {
        // A later label repacked the atlas. Rebuild all lists with its final UVs before submission.
        relayout_ = true;
        return true;
    }
    const auto sem = target_.acquired[target_.next];
    uint32_t imageIndex{};
    // Choose the completion semaphore by acquired image to avoid recycling it before presentation has consumed it.
    const auto acquired = vkAcquireNextImageKHR(device_, target_.handle, 16000000, sem, VK_NULL_HANDLE, &imageIndex);
    if (acquired == VK_TIMEOUT || acquired == VK_NOT_READY)
        return true;
    if (acquired == VK_ERROR_OUT_OF_DATE_KHR) {
        rebuild_ = true;
        return true;
    }
    if (acquired != VK_SUBOPTIMAL_KHR && !checked(acquired, "image acquisition"))
        return false;
    auto& frame = target_.frames[imageIndex];
    const auto complete = frame.presented;
    if (!checked(vkWaitForFences(device_, 1, &frame.fence, VK_TRUE, UINT64_MAX), "frame fence"))
        return false;
    const bool uploadCharts = charts_.needsUpload();
    auto* data = ImGui::GetDrawData();
    layer_->appendTo(*data);
    ui_->placeTooltip(*data, *layer_);
    auto& packet = ui_->prepare(*data, *layer_, frame);
    const auto canvas = ImGui::GetColorU32(ImGuiCol_WindowBg);
    VkCommandBuffer drawing{};
    if (indirect_ && ui_->describe(plan_, packet)) {
        ScrollFrame scroll;
        if (target_.scrollPass && retainedFrame_ && acquired == VK_SUCCESS && !plan_.grids.empty()) {
            VkRectLayerKHR bounds;
            if (framebufferDamage({&layer_->scrollBounds, 1}, *data, target_.extent, {&bounds, 1}))
                scroll = {{bounds.offset, bounds.extent}, ImGui::GetFrameCount(), layer_->numberRevision()};
        }
        drawing = cached_.prepare(frame, target_, plan_, canvas, scroll);
    }
    const bool fresh = !drawing || uploadCharts || ui_->needsUpload();
    if (fresh) {
        if (!drawing && !charts_.prepareFallback())
            return false;
        if (auto* work = FrameWork::current; work && drawing)
            ++work->transferRecords;
        VkCommandBufferBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (!checked(vkResetCommandPool(device_, frame.pool, 0), "command pool") ||
            !checked(vkBeginCommandBuffer(frame.command, &begin), "begin frame"))
            return false;
        if (uploadCharts || (!drawing && charts_.needsUpload()))
            charts_.upload(frame.command);
        ui_->upload(frame.command);
        if (!drawing) {
            // The backend can replace texture descriptors here, including recycling an old handle.
            cached_.invalidate();
            ui_->prepareFallback(packet);
            VkRenderPassBeginInfo pass{};
            pass.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
            pass.renderPass = target_.pass;
            pass.framebuffer = frame.framebuffer;
            pass.renderArea.extent = target_.extent;
            pass.clearValueCount = 1;
            const auto clear = canvasClear(canvas);
            pass.pClearValues = &clear;
            vkCmdBeginRenderPass(frame.command, &pass, VK_SUBPASS_CONTENTS_INLINE);
            ImGui_ImplVulkan_RenderDrawData(&packet, frame.command);
            vkCmdEndRenderPass(frame.command);
            // Only ImGui::NewFrame ages retired atlas textures and removes destroyed ones.
            // Replaying the same layout would keep every scroll on the full pass until input.
            relayout_ = VulkanUi::retiringTextures(packet);
        }
        if (!checked(vkEndCommandBuffer(frame.command), "end frame"))
            return false;
    }
    if (auto* work = FrameWork::current)
        work->geometryBytes += packet.TotalVtxCount * sizeof(ImDrawVert) + packet.TotalIdxCount * sizeof(ImDrawIdx);
    ui_->restoreTooltip();
    layer_->detachFrom(*data);
    VkPipelineStageFlags stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.waitSemaphoreCount = 1;
    submit.pWaitSemaphores = &sem;
    submit.pWaitDstStageMask = &stage;
    const VkCommandBuffer commands[]{frame.command, drawing};
    submit.commandBufferCount = unsigned(fresh) + unsigned(drawing != VK_NULL_HANDLE);
    submit.pCommandBuffers = fresh ? commands : commands + 1;
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = &complete;
    if (!checked(vkResetFences(device_, 1, &frame.fence), "reset fence") ||
        !checked(vkQueueSubmit(queue_, 1, &submit, frame.fence), "submit"))
        return false;
    ++submittedFrames_;
    if (FrameWork::current)
        ++FrameWork::current->submissions;
    VkPresentInfoKHR present{};
    present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores = &complete;
    present.swapchainCount = 1;
    present.pSwapchains = &target_.handle;
    present.pImageIndices = &imageIndex;
    std::array<VkRectLayerKHR, ScrollDamage::capacity> rectangles;
    VkPresentRegionKHR region{};
    if (retainedFrame_ && acquired == VK_SUCCESS && damage_.count)
        region.rectangleCount = framebufferDamage(damage_.rectangles(), *data, target_.extent, rectangles);
    region.pRectangles = rectangles.data();
    const VkPresentRegionsKHR regions{VK_STRUCTURE_TYPE_PRESENT_REGIONS_KHR, nullptr, 1, &region};
    const bool partial = previousScroll && region.rectangleCount;
    if (partial)
        present.pNext = &regions;
#ifndef _WIN32
    const auto* work = FrameWork::current;
    if (work && presentationTrace_)
        presentationTrace_->request(work->startedUs);
#endif
    if (clock)
        clock->request();
    const auto result = vkQueuePresentKHR(queue_, &present);
    previousScroll_ = region.rectangleCount && result == VK_SUCCESS;
    if (clock && result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR)
        clock->cancel();
    if (FrameWork::current) {
        if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR) {
            ++FrameWork::current->presents;
            if (partial)
                FrameWork::current->damageRects = region.rectangleCount;
        }
#ifndef _WIN32
        else if (presentationTrace_)
            presentationTrace_->cancel(work->startedUs);
#endif
    }
    target_.next = (target_.next + 1) % target_.acquired.size();
    rebuild_ = acquired == VK_SUBOPTIMAL_KHR || result == VK_SUBOPTIMAL_KHR || result == VK_ERROR_OUT_OF_DATE_KHR;
    return result == VK_SUBOPTIMAL_KHR || result == VK_ERROR_OUT_OF_DATE_KHR || checked(result, "present");
}
} // namespace procglass
