#include "resources/GpuHeap.hpp"

#include <engine/core/HeapProfile.hpp>

#include <algorithm>
#include <cstdint>
#include <mutex>
#include <unordered_map>

namespace engine::render::gpu {
	namespace {
		enum class ResourceKind : uint8_t {
			Buffer,
			TransferBuffer,
			Texture,
		};

		struct ResourceKey {
			const void *Handle = nullptr;
			ResourceKind Kind = ResourceKind::Buffer;

			bool operator==(const ResourceKey &) const = default;
		};

		struct ResourceKeyHash {
			size_t operator()(const ResourceKey &key) const {
				return std::hash<const void *>{}(key.Handle) ^ (static_cast<size_t>(key.Kind) << 1u);
			}
		};

		struct Allocation {
			SDL_GPUDevice *Device = nullptr;
			uint64_t Bytes = 0;
			// The CPU heap tag open when the resource was made; the root when
			// the allocator hooks are not compiled in.
			uint32_t Tag = 0;
		};

		struct TagTotals {
			uint64_t Bytes = 0;
			uint64_t Resources = 0;
		};

		struct Registry {
			std::mutex Mutex;
			std::unordered_map<ResourceKey, Allocation, ResourceKeyHash> Allocations;
			std::unordered_map<SDL_GPUDevice *, GpuMemoryStatistics> Devices;
			std::unordered_map<SDL_GPUDevice *, std::unordered_map<uint32_t, TagTotals>> Tags;
		};

		Registry &Resources() {
			static Registry resources;
			return resources;
		}

		uint32_t Samples(SDL_GPUSampleCount count) {
			switch (count) {
			case SDL_GPU_SAMPLECOUNT_2:
				return 2;
			case SDL_GPU_SAMPLECOUNT_4:
				return 4;
			case SDL_GPU_SAMPLECOUNT_8:
				return 8;
			default:
				return 1;
			}
		}

		uint64_t TextureByteSize(const SDL_GPUTextureCreateInfo &info) {
			uint64_t bytes = 0;
			uint32_t width = std::max(info.width, 1u);
			uint32_t height = std::max(info.height, 1u);
			uint32_t depth = std::max(info.layer_count_or_depth, 1u);
			const uint32_t levels = std::max(info.num_levels, 1u);

			for (uint32_t level = 0; level < levels; level++) {
				bytes += SDL_CalculateGPUTextureFormatSize(info.format, width, height, depth);
				width = std::max(width >> 1u, 1u);
				height = std::max(height >> 1u, 1u);
				if (info.type == SDL_GPU_TEXTURETYPE_3D) {
					depth = std::max(depth >> 1u, 1u);
				}
			}

			return bytes * Samples(info.sample_count);
		}

		void Add(SDL_GPUDevice *device, const void *handle, ResourceKind kind, uint64_t bytes) {
			if (device == nullptr || handle == nullptr) {
				return;
			}

			const uint32_t tag = core::HeapProfile::Current();
			Registry &resources = Resources();
			std::lock_guard lock(resources.Mutex);
			const bool inserted =
				resources.Allocations.emplace(ResourceKey{handle, kind}, Allocation{device, bytes, tag})
					.second;
			if (!inserted) {
				return;
			}
			TagTotals &tagged = resources.Tags[device][tag];
			tagged.Bytes += bytes;
			tagged.Resources++;
			GpuMemoryStatistics &totals = resources.Devices[device];
			totals.AllocatedBytes += bytes;
			switch (kind) {
			case ResourceKind::Buffer:
				totals.BufferBytes += bytes;
				totals.Buffers++;
				totals.BufferAllocations++;
				break;
			case ResourceKind::TransferBuffer:
				totals.TransferBufferBytes += bytes;
				totals.TransferBuffers++;
				totals.TransferBufferAllocations++;
				break;
			case ResourceKind::Texture:
				totals.TextureBytes += bytes;
				totals.Textures++;
				totals.TextureAllocations++;
				break;
			}
			totals.LiveBytes += bytes;
			totals.PeakBytes = std::max(totals.PeakBytes, totals.LiveBytes);
		}

		void Remove(SDL_GPUDevice *device, const void *handle, ResourceKind kind) {
			if (device == nullptr || handle == nullptr) {
				return;
			}

			Registry &resources = Resources();
			std::lock_guard lock(resources.Mutex);
			const auto allocation = resources.Allocations.find(ResourceKey{handle, kind});
			if (allocation == resources.Allocations.end()) {
				return;
			}

			const uint64_t bytes = allocation->second.Bytes;
			if (const auto tags = resources.Tags.find(allocation->second.Device);
				tags != resources.Tags.end()) {
				if (const auto tagged = tags->second.find(allocation->second.Tag);
					tagged != tags->second.end()) {
					tagged->second.Bytes -= std::min(tagged->second.Bytes, bytes);
					tagged->second.Resources -= std::min(tagged->second.Resources, uint64_t{1});
					if (tagged->second.Resources == 0) tags->second.erase(tagged);
				}
			}
			const auto foundDevice = resources.Devices.find(allocation->second.Device);
			if (foundDevice != resources.Devices.end()) {
				GpuMemoryStatistics &totals = foundDevice->second;
				totals.LiveBytes -= std::min(totals.LiveBytes, bytes);
				totals.ReleasedBytes += bytes;
				switch (kind) {
				case ResourceKind::Buffer:
					totals.BufferBytes -= std::min(totals.BufferBytes, bytes);
					totals.Buffers -= std::min(totals.Buffers, uint64_t{1});
					break;
				case ResourceKind::TransferBuffer:
					totals.TransferBufferBytes -= std::min(totals.TransferBufferBytes, bytes);
					totals.TransferBuffers -= std::min(totals.TransferBuffers, uint64_t{1});
					break;
				case ResourceKind::Texture:
					totals.TextureBytes -= std::min(totals.TextureBytes, bytes);
					totals.Textures -= std::min(totals.Textures, uint64_t{1});
					break;
				}
			}
			resources.Allocations.erase(allocation);
		}
	}

	SDL_GPUBuffer *CreateBuffer(SDL_GPUDevice *device, const SDL_GPUBufferCreateInfo *info) {
		SDL_GPUBuffer *const buffer = SDL_CreateGPUBuffer(device, info);
		if (buffer != nullptr && info != nullptr) {
			Add(device, buffer, ResourceKind::Buffer, info->size);
		}
		return buffer;
	}

	void ReleaseBuffer(SDL_GPUDevice *device, SDL_GPUBuffer *buffer) {
		Remove(device, buffer, ResourceKind::Buffer);
		SDL_ReleaseGPUBuffer(device, buffer);
	}

	SDL_GPUTransferBuffer *
	CreateTransferBuffer(SDL_GPUDevice *device, const SDL_GPUTransferBufferCreateInfo *info) {
		// SDL 3.4.22 refuses transfer buffers under 4 bytes; a 1x1 upload is 1 to 3.
		SDL_GPUTransferBufferCreateInfo clamped{};
		const SDL_GPUTransferBufferCreateInfo *effective = info;
		if (info != nullptr && info->size < 4) {
			clamped = *info;
			clamped.size = 4;
			effective = &clamped;
		}
		SDL_GPUTransferBuffer *const buffer = SDL_CreateGPUTransferBuffer(device, effective);
		if (buffer != nullptr && effective != nullptr) {
			Add(device, buffer, ResourceKind::TransferBuffer, effective->size);
		}
		return buffer;
	}

	void ReleaseTransferBuffer(SDL_GPUDevice *device, SDL_GPUTransferBuffer *buffer) {
		Remove(device, buffer, ResourceKind::TransferBuffer);
		SDL_ReleaseGPUTransferBuffer(device, buffer);
	}

	SDL_GPUTexture *CreateTexture(SDL_GPUDevice *device, const SDL_GPUTextureCreateInfo *info) {
		SDL_GPUTexture *const texture = SDL_CreateGPUTexture(device, info);
		if (texture != nullptr && info != nullptr) {
			Add(device, texture, ResourceKind::Texture, TextureByteSize(*info));
		}
		return texture;
	}

	SDL_GPUTexture *CreateTexture(
		SDL_GPUDevice *device, const SDL_GPUTextureCreateInfo *info, const core::ChannelLayout &layout
	) {
		if (info == nullptr || layout == core::ChannelLayout{}) return CreateTexture(device, info);
		// One byte per channel, red lowest, as vulkan-sampled-swizzle.patch reads it.
		Sint64 swizzle = 0;
		for (size_t channel = 0; channel < layout.From.size(); ++channel) {
			const int8_t from = layout.From[channel];
			const Sint64 source = from == core::ChannelLayout::ZERO	 ? 4
								  : from == core::ChannelLayout::ONE ? 5
																	 : from;
			swizzle |= source << (channel * 8);
		}
		SDL_GPUTextureCreateInfo mapped = *info;
		mapped.props = SDL_CreateProperties();
		if (mapped.props == 0 ||
			!SDL_SetNumberProperty(mapped.props, "Atomic.gpu.texture.sampled_swizzle", swizzle)) {
			SDL_DestroyProperties(mapped.props);
			return nullptr;
		}
		SDL_GPUTexture *const texture = CreateTexture(device, &mapped);
		SDL_DestroyProperties(mapped.props);
		return texture;
	}

	void ReleaseTexture(SDL_GPUDevice *device, SDL_GPUTexture *texture) {
		Remove(device, texture, ResourceKind::Texture);
		SDL_ReleaseGPUTexture(device, texture);
	}

	GpuMemoryStatistics MemoryStatistics(SDL_GPUDevice *device) {
		Registry &resources = Resources();
		std::lock_guard lock(resources.Mutex);
		const auto found = resources.Devices.find(device);
		return found != resources.Devices.end() ? found->second : GpuMemoryStatistics{};
	}

	std::vector<GpuMemoryTag> MemoryByTag(SDL_GPUDevice *device) {
		Registry &resources = Resources();
		std::lock_guard lock(resources.Mutex);
		std::vector<GpuMemoryTag> rows;
		const auto found = resources.Tags.find(device);
		if (found == resources.Tags.end()) return rows;
		rows.reserve(found->second.size());
		for (const auto &[tag, totals] : found->second)
			rows.push_back({tag, totals.Bytes, totals.Resources});
		std::sort(rows.begin(), rows.end(), [](const GpuMemoryTag &a, const GpuMemoryTag &b) {
			return a.Bytes > b.Bytes;
		});
		return rows;
	}

	void ForgetDevice(SDL_GPUDevice *device) {
		Registry &resources = Resources();
		std::lock_guard lock(resources.Mutex);
		resources.Tags.erase(device);
		for (auto allocation = resources.Allocations.begin(); allocation != resources.Allocations.end();) {
			if (allocation->second.Device == device) {
				allocation = resources.Allocations.erase(allocation);
			} else {
				allocation++;
			}
		}
		resources.Devices.erase(device);
	}
}
