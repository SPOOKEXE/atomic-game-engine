#include "pipeline/BlendSupport.hpp"

#include "AtomicGpuQueues.h"

#include <SDL3/SDL_vulkan.h>

#include <utility>

namespace engine::render {

	std::vector<graph::ResourceFormat> UnblendableFormats(SDL_GPUDevice *device) {
		using Format = graph::ResourceFormat;
		// Integer formats never blend and no pass asks them to.
		static constexpr std::pair<Format, VkFormat> COLOURS[] = {
			{Format::R8, VK_FORMAT_R8_UNORM},
			{Format::RG8, VK_FORMAT_R8G8_UNORM},
			{Format::RGBA8, VK_FORMAT_R8G8B8A8_UNORM},
			{Format::RGBA8_SRGB, VK_FORMAT_R8G8B8A8_SRGB},
			{Format::RGB10A2, VK_FORMAT_A2B10G10R10_UNORM_PACK32},
			{Format::RG11B10F, VK_FORMAT_B10G11R11_UFLOAT_PACK32},
			{Format::R16F, VK_FORMAT_R16_SFLOAT},
			{Format::RG16F, VK_FORMAT_R16G16_SFLOAT},
			{Format::RGBA16F, VK_FORMAT_R16G16B16A16_SFLOAT},
			{Format::R32F, VK_FORMAT_R32_SFLOAT},
			{Format::RG32F, VK_FORMAT_R32G32_SFLOAT},
			{Format::RGBA32F, VK_FORMAT_R32G32B32A32_SFLOAT},
			{Format::R16, VK_FORMAT_R16_UNORM},
			{Format::RG16, VK_FORMAT_R16G16_UNORM},
			{Format::RGBA16, VK_FORMAT_R16G16B16A16_UNORM},
			{Format::R8_SNORM, VK_FORMAT_R8_SNORM},
			{Format::RG8_SNORM, VK_FORMAT_R8G8_SNORM},
			{Format::RGBA8_SNORM, VK_FORMAT_R8G8B8A8_SNORM},
			{Format::R16_SNORM, VK_FORMAT_R16_SNORM},
			{Format::RG16_SNORM, VK_FORMAT_R16G16_SNORM},
			{Format::RGBA16_SNORM, VK_FORMAT_R16G16B16A16_SNORM},
		};

		std::vector<Format> refused;
		const auto *api = static_cast<const AtomicGpuQueuesV1 *>(SDL_GetPointerProperty(
			SDL_GetGPUDeviceProperties(device), ATOMIC_GPU_QUEUES_DEVICE_PROPERTY, nullptr
		));
		if (api == nullptr || api->AbiVersion != ATOMIC_GPU_QUEUES_ABI_VERSION ||
			api->PhysicalDevice == VK_NULL_HANDLE)
			return refused;
		const auto instanceFunction =
			reinterpret_cast<PFN_vkGetInstanceProcAddr>(SDL_Vulkan_GetVkGetInstanceProcAddr());
		if (instanceFunction == nullptr) return refused;
		const auto properties = reinterpret_cast<PFN_vkGetPhysicalDeviceFormatProperties>(
			instanceFunction(api->Instance, "vkGetPhysicalDeviceFormatProperties")
		);
		if (properties == nullptr) return refused;
		for (const auto &[format, native] : COLOURS) {
			VkFormatProperties held{};
			properties(api->PhysicalDevice, native, &held);
			if ((held.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT) == 0)
				refused.push_back(format);
		}
		return refused;
	}
}
