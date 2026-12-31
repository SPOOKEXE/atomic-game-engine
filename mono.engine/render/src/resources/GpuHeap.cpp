#include "resources/GpuHeap.hpp"

#include "resources/StagingPool.hpp"
#include "resources/TargetPool.hpp"

#include <engine/core/HeapProfile.hpp>
#include <engine/core/Profiling.hpp>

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
			// Of a texture another may be used instead of.
			TargetShape Shape{};
			// Of an upload buffer, what it holds. It may be more than was asked for.
			uint32_t Capacity = 0;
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
			std::unordered_map<SDL_GPUDevice *, TargetPool> Pools;
			std::unordered_map<SDL_GPUDevice *, StagingPool> Staging;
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

		// Takes a resource off its tag's totals.
		void Untag(Registry &resources, const Allocation &allocation) {
			const auto tags = resources.Tags.find(allocation.Device);
			if (tags == resources.Tags.end()) return;
			const auto tagged = tags->second.find(allocation.Tag);
			if (tagged == tags->second.end()) return;
			tagged->second.Bytes -= std::min(tagged->second.Bytes, allocation.Bytes);
			tagged->second.Resources -= std::min(tagged->second.Resources, uint64_t{1});
			if (tagged->second.Resources == 0) tags->second.erase(tagged);
		}

		// Files a resource under the tag open now.
		void Retag(Registry &resources, Allocation &allocation) {
			Untag(resources, allocation);
			allocation.Tag = core::HeapProfile::Current();
			TagTotals &tagged = resources.Tags[allocation.Device][allocation.Tag];
			tagged.Bytes += allocation.Bytes;
			tagged.Resources++;
		}

		void
		Add(SDL_GPUDevice *device,
			const void *handle,
			ResourceKind kind,
			uint64_t bytes,
			const TargetShape &shape = {},
			uint32_t capacity = 0) {
			if (device == nullptr || handle == nullptr) {
				return;
			}

			const uint32_t tag = core::HeapProfile::Current();
			Registry &resources = Resources();
			std::lock_guard lock(resources.Mutex);
			const bool inserted =
				resources.Allocations
					.emplace(ResourceKey{handle, kind}, Allocation{device, bytes, tag, shape, capacity})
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
			Untag(resources, allocation->second);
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
		const bool upload = effective != nullptr && effective->usage == SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD &&
							effective->props == 0;
		if (upload) {
			StagingPool::Buffer parked;
			{
				Registry &resources = Resources();
				std::lock_guard lock(resources.Mutex);
				if (const auto pool = resources.Staging.find(device); pool != resources.Staging.end())
					parked = pool->second.Take(effective->size);
			}
			if (parked.Handle != nullptr) {
				// The caller maps it as a new one, so if the card reads it yet it is changed for another
				// here.
				if (SDL_MapGPUTransferBuffer(device, parked.Handle, true) != nullptr) {
					SDL_UnmapGPUTransferBuffer(device, parked.Handle);
					Add(device,
						parked.Handle,
						ResourceKind::TransferBuffer,
						effective->size,
						{},
						parked.Capacity);
					return parked.Handle;
				}
				SDL_ReleaseGPUTransferBuffer(device, parked.Handle);
			}
		}
		SDL_GPUTransferBuffer *const buffer = SDL_CreateGPUTransferBuffer(device, effective);
		if (buffer != nullptr && effective != nullptr) {
			Add(device,
				buffer,
				ResourceKind::TransferBuffer,
				effective->size,
				{},
				upload ? effective->size : 0);
		}
		return buffer;
	}

	void ReleaseTransferBuffer(SDL_GPUDevice *device, SDL_GPUTransferBuffer *buffer) {
		if (buffer == nullptr) return;
		std::vector<SDL_GPUTransferBuffer *> drop;
		{
			ENGINE_HEAP_SCOPE("upload buffers set aside");
			Registry &resources = Resources();
			std::lock_guard lock(resources.Mutex);
			// Only what this device lent for an upload. A readback is not among them.
			const auto known = resources.Allocations.find({buffer, ResourceKind::TransferBuffer});
			if (known == resources.Allocations.end() || known->second.Capacity == 0) {
				drop.push_back(buffer);
			} else {
				resources.Staging[device].Park({buffer, known->second.Capacity}, drop);
			}
		}
		Remove(device, buffer, ResourceKind::TransferBuffer);
		for (SDL_GPUTransferBuffer *old : drop)
			SDL_ReleaseGPUTransferBuffer(device, old);
	}

	SDL_GPUTexture *CreateTexture(SDL_GPUDevice *device, const SDL_GPUTextureCreateInfo *info) {
		// Named, since the memory is found inside whichever pass first asked for the texture.
		ENGINE_PROFILE_CAT("create texture", core::ProfileCategory::Render);
		SDL_GPUTexture *const texture = SDL_CreateGPUTexture(device, info);
		if (texture != nullptr && info != nullptr) {
			Add(device, texture, ResourceKind::Texture, TextureByteSize(*info), ShapeOf(*info));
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

	SDL_GPUTexture *TakeTarget(SDL_GPUDevice *device, const SDL_GPUTextureCreateInfo *info) {
		if (info != nullptr) {
			Registry &resources = Resources();
			std::lock_guard lock(resources.Mutex);
			const auto pool = resources.Pools.find(device);
			SDL_GPUTexture *const parked =
				pool != resources.Pools.end() ? pool->second.Take(ShapeOf(*info)) : nullptr;
			if (parked != nullptr) {
				if (const auto known = resources.Allocations.find({parked, ResourceKind::Texture});
					known != resources.Allocations.end())
					Retag(resources, known->second);
				return parked;
			}
		}
		return CreateTexture(device, info);
	}

	void ParkTarget(SDL_GPUDevice *device, SDL_GPUTexture *texture) {
		if (texture == nullptr) return;
		std::vector<SDL_GPUTexture *> drop;
		{
			ENGINE_HEAP_SCOPE("targets set aside");
			Registry &resources = Resources();
			std::lock_guard lock(resources.Mutex);
			const auto known = resources.Allocations.find({texture, ResourceKind::Texture});
			if (known == resources.Allocations.end()) {
				drop.push_back(texture);
			} else {
				Retag(resources, known->second);
				resources.Pools[device].Park(texture, known->second.Shape, known->second.Bytes, drop);
			}
		}
		for (SDL_GPUTexture *old : drop)
			ReleaseTexture(device, old);
	}

	namespace {
		template <class Emptying> void ReleaseFromPool(SDL_GPUDevice *device, Emptying emptying) {
			std::vector<SDL_GPUTexture *> drop;
			{
				Registry &resources = Resources();
				std::lock_guard lock(resources.Mutex);
				const auto pool = resources.Pools.find(device);
				if (pool == resources.Pools.end()) return;
				emptying(pool->second, drop);
			}
			for (SDL_GPUTexture *old : drop)
				ReleaseTexture(device, old);
		}
	}

	namespace {
		template <class Emptying> void ReleaseFromStaging(SDL_GPUDevice *device, Emptying emptying) {
			std::vector<SDL_GPUTransferBuffer *> drop;
			{
				Registry &resources = Resources();
				std::lock_guard lock(resources.Mutex);
				const auto pool = resources.Staging.find(device);
				if (pool == resources.Staging.end()) return;
				emptying(pool->second, drop);
			}
			for (SDL_GPUTransferBuffer *old : drop)
				SDL_ReleaseGPUTransferBuffer(device, old);
		}
	}

	void AgeTargets(SDL_GPUDevice *device) {
		ReleaseFromPool(device, [](TargetPool &pool, auto &drop) { pool.NextFrame(drop); });
		ReleaseFromStaging(device, [](StagingPool &pool, auto &drop) { pool.NextFrame(drop); });
	}

	void ReleaseParkedTargets(SDL_GPUDevice *device) {
		ReleaseFromPool(device, [](TargetPool &pool, auto &drop) { pool.Clear(drop); });
		ReleaseFromStaging(device, [](StagingPool &pool, auto &drop) { pool.Clear(drop); });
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
		resources.Pools.erase(device);
		resources.Staging.erase(device);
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
