#include "resources/GpuHeap.hpp"

#include "resources/StagingPool.hpp"
#include "resources/TargetPool.hpp"

#include <engine/core/HeapProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/core/SystemScope.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <map>
#include <mutex>
#include <tuple>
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
			// `SDL_GPUBufferUsageFlags` or `SDL_GPUTransferBufferUsage`, by its kind.
			uint32_t Usage = 0;
			// The system that asked for it.
			core::ProfileCategory System = core::ProfileCategory::Render;
		};

		struct TagTotals {
			uint64_t Bytes = 0;
			uint64_t Resources = 0;
		};

		constexpr auto SYSTEMS = static_cast<size_t>(core::ProfileCategory::Count);

		struct Registry {
			std::mutex Mutex;
			std::unordered_map<ResourceKey, Allocation, ResourceKeyHash> Allocations;
			std::unordered_map<SDL_GPUDevice *, GpuMemoryStatistics> Devices;
			std::unordered_map<SDL_GPUDevice *, std::unordered_map<uint32_t, TagTotals>> Tags;
			std::unordered_map<SDL_GPUDevice *, std::array<TagTotals, SYSTEMS>> Systems;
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

		// Whom a resource made now is for. What no system asked for is the renderer's own.
		core::ProfileCategory AskingSystem() {
			const core::ProfileCategory system = core::CurrentSystem();
			return core::NamesSystem(system) ? system : core::ProfileCategory::Render;
		}

		// Takes a resource off the totals of its system and its tag.
		void Untag(Registry &resources, const Allocation &allocation) {
			if (const auto systems = resources.Systems.find(allocation.Device);
				systems != resources.Systems.end()) {
				TagTotals &held = systems->second[static_cast<size_t>(allocation.System)];
				held.Bytes -= std::min(held.Bytes, allocation.Bytes);
				held.Resources -= std::min(held.Resources, uint64_t{1});
			}
			const auto tags = resources.Tags.find(allocation.Device);
			if (tags == resources.Tags.end()) return;
			const auto tagged = tags->second.find(allocation.Tag);
			if (tagged == tags->second.end()) return;
			tagged->second.Bytes -= std::min(tagged->second.Bytes, allocation.Bytes);
			tagged->second.Resources -= std::min(tagged->second.Resources, uint64_t{1});
			if (tagged->second.Resources == 0) tags->second.erase(tagged);
		}

		// Adds a resource to the totals of its system and its tag.
		void Tag(Registry &resources, const Allocation &allocation) {
			for (TagTotals *held :
				 {&resources.Tags[allocation.Device][allocation.Tag],
				  &resources.Systems[allocation.Device][static_cast<size_t>(allocation.System)]}) {
				held->Bytes += allocation.Bytes;
				held->Resources++;
			}
		}

		// Files a resource under the tag open now and under `system`.
		void Retag(Registry &resources, Allocation &allocation, core::ProfileCategory system) {
			Untag(resources, allocation);
			allocation.Tag = core::HeapProfile::Current();
			allocation.System = system;
			Tag(resources, allocation);
		}

		void
		Add(SDL_GPUDevice *device,
			const void *handle,
			ResourceKind kind,
			uint64_t bytes,
			uint32_t usage,
			const TargetShape &shape = {},
			uint32_t capacity = 0) {
			if (device == nullptr || handle == nullptr) {
				return;
			}

			const Allocation made{
				device, bytes, core::HeapProfile::Current(), shape, capacity, usage, AskingSystem()
			};
			Registry &resources = Resources();
			std::lock_guard lock(resources.Mutex);
			if (!resources.Allocations.emplace(ResourceKey{handle, kind}, made).second) {
				return;
			}
			Tag(resources, made);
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
			Add(device, buffer, ResourceKind::Buffer, info->size, info->usage);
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
						effective->usage,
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
				effective->usage,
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
		// Named, since the memory is found inside whichever pass first asked for the texture. It
		// is that pass's system that holds it.
		ENGINE_PROFILE_CAT("create texture", AskingSystem());
		SDL_GPUTexture *const texture = SDL_CreateGPUTexture(device, info);
		if (texture != nullptr && info != nullptr) {
			Add(device, texture, ResourceKind::Texture, TextureByteSize(*info), info->usage, ShapeOf(*info));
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
					Retag(resources, known->second, AskingSystem());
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
				// Nobody's any more, so the renderer's until somebody takes it.
				Retag(resources, known->second, core::ProfileCategory::Render);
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

	namespace {
		const char *FamilyOf(ResourceKind kind, uint32_t usage) {
			switch (kind) {
			case ResourceKind::Buffer:
				return "buffers";
			case ResourceKind::TransferBuffer:
				return "transfer buffers";
			case ResourceKind::Texture:
				break;
			}
			constexpr uint32_t TARGET =
				SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
			return (usage & TARGET) != 0 ? "render targets" : "textures";
		}

		// Without the prefix that all of SDL's formats share.
		std::string_view FormatName(SDL_GPUTextureFormat format) {
			switch (format) {
#define GPU_HEAP_FORMAT(name)                                                                                \
	case SDL_GPU_TEXTUREFORMAT_##name:                                                                       \
		return #name;
				GPU_HEAP_FORMAT(A8_UNORM)
				GPU_HEAP_FORMAT(R8_UNORM)
				GPU_HEAP_FORMAT(R8G8_UNORM)
				GPU_HEAP_FORMAT(R8G8B8A8_UNORM)
				GPU_HEAP_FORMAT(R8G8B8A8_UNORM_SRGB)
				GPU_HEAP_FORMAT(B8G8R8A8_UNORM)
				GPU_HEAP_FORMAT(B8G8R8A8_UNORM_SRGB)
				GPU_HEAP_FORMAT(R16_UNORM)
				GPU_HEAP_FORMAT(R16G16_UNORM)
				GPU_HEAP_FORMAT(R16G16B16A16_UNORM)
				GPU_HEAP_FORMAT(R10G10B10A2_UNORM)
				GPU_HEAP_FORMAT(R8G8B8A8_SNORM)
				GPU_HEAP_FORMAT(R16_FLOAT)
				GPU_HEAP_FORMAT(R16G16_FLOAT)
				GPU_HEAP_FORMAT(R16G16B16A16_FLOAT)
				GPU_HEAP_FORMAT(R32_FLOAT)
				GPU_HEAP_FORMAT(R32G32_FLOAT)
				GPU_HEAP_FORMAT(R32G32B32A32_FLOAT)
				GPU_HEAP_FORMAT(R11G11B10_UFLOAT)
				GPU_HEAP_FORMAT(R8_UINT)
				GPU_HEAP_FORMAT(R16_UINT)
				GPU_HEAP_FORMAT(R32_UINT)
				GPU_HEAP_FORMAT(R32G32_UINT)
				GPU_HEAP_FORMAT(R32G32B32A32_UINT)
				GPU_HEAP_FORMAT(BC1_RGBA_UNORM)
				GPU_HEAP_FORMAT(BC3_RGBA_UNORM)
				GPU_HEAP_FORMAT(BC4_R_UNORM)
				GPU_HEAP_FORMAT(BC5_RG_UNORM)
				GPU_HEAP_FORMAT(BC7_RGBA_UNORM)
				GPU_HEAP_FORMAT(BC7_RGBA_UNORM_SRGB)
				GPU_HEAP_FORMAT(BC6H_RGB_FLOAT)
				GPU_HEAP_FORMAT(BC6H_RGB_UFLOAT)
				GPU_HEAP_FORMAT(D16_UNORM)
				GPU_HEAP_FORMAT(D24_UNORM)
				GPU_HEAP_FORMAT(D32_FLOAT)
				GPU_HEAP_FORMAT(D24_UNORM_S8_UINT)
				GPU_HEAP_FORMAT(D32_FLOAT_S8_UINT)
#undef GPU_HEAP_FORMAT
			default:
				return "other format";
			}
		}

		std::string DescribeShape(const TargetShape &shape) {
			std::string text = std::format("{}x{}", shape.Width, shape.Height);
			if (shape.Layers > 1) text += std::format("x{}", shape.Layers);
			text += ' ';
			text += FormatName(shape.Format);
			if (shape.Levels > 1) text += std::format(", {} levels", shape.Levels);
			if (shape.Samples != SDL_GPU_SAMPLECOUNT_1)
				text += std::format(", {} samples", Samples(shape.Samples));
			return text;
		}

		std::string DescribeUsage(ResourceKind kind, uint32_t usage) {
			if (kind == ResourceKind::TransferBuffer)
				return usage == SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD ? "readback" : "upload";
			std::string text;
			const auto add = [&](uint32_t flags, std::string_view name) {
				if ((usage & flags) == 0) return;
				if (!text.empty()) text += ", ";
				text += name;
			};
			add(SDL_GPU_BUFFERUSAGE_VERTEX, "vertex");
			add(SDL_GPU_BUFFERUSAGE_INDEX, "index");
			add(SDL_GPU_BUFFERUSAGE_INDIRECT, "indirect");
			add(SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ |
					SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE,
				"storage");
			return text.empty() ? "other" : text;
		}

		// Resources that make one bar: alike in all that the bar's name says.
		struct Alike {
			uint32_t Tag = 0;
			core::ProfileCategory System = core::ProfileCategory::Render;
			ResourceKind Kind = ResourceKind::Buffer;
			uint32_t Usage = 0;
			SDL_GPUTextureFormat Format = SDL_GPU_TEXTUREFORMAT_INVALID;
			SDL_GPUSampleCount Samples = SDL_GPU_SAMPLECOUNT_1;
			uint32_t Width = 0, Height = 0, Layers = 0, Levels = 0;

			auto operator<=>(const Alike &) const = default;
		};
	}

	void AddMemoryRows(SDL_GPUDevice *device, bool precise, std::vector<core::MemoryRow> &rows) {
		Registry &resources = Resources();
		if (!precise) {
			std::lock_guard lock(resources.Mutex);
			const auto systems = resources.Systems.find(device);
			if (systems == resources.Systems.end()) return;
			for (size_t system = 0; system < SYSTEMS; system++)
				if (const TagTotals &held = systems->second[system]; held.Resources > 0)
					rows.push_back(
						{.Name = {},
						 .System = static_cast<core::ProfileCategory>(system),
						 .Bytes = held.Bytes,
						 .Count = held.Resources}
					);
			return;
		}

		std::map<Alike, TagTotals> alike;
		{
			std::lock_guard lock(resources.Mutex);
			for (const auto &[key, made] : resources.Allocations) {
				if (made.Device != device) continue;
				const TargetShape &shape = made.Shape;
				TagTotals &held = alike[{
					made.Tag,
					made.System,
					key.Kind,
					made.Usage,
					shape.Format,
					shape.Samples,
					shape.Width,
					shape.Height,
					shape.Layers,
					shape.Levels
				}];
				held.Bytes += made.Bytes;
				held.Resources++;
			}
		}
		core::HeapTagRows tags(rows);
		// The row of a family under a tag and a system.
		std::map<std::tuple<uint32_t, core::ProfileCategory, std::string_view>, uint32_t> families;
		for (const auto &[what, held] : alike) {
			const std::string_view family = FamilyOf(what.Kind, what.Usage);
			const uint32_t above = tags.RowOf(what.Tag);
			const auto [found, added] =
				families.try_emplace({what.Tag, what.System, family}, static_cast<uint32_t>(rows.size()));
			if (added) rows.push_back({.Name = std::string(family), .Parent = above, .System = what.System});
			// A texture with properties of its own keeps no shape.
			const bool shaped = what.Kind == ResourceKind::Texture && what.Width > 0;
			std::string name = shaped ? DescribeShape(
											{.Format = what.Format,
											 .Width = what.Width,
											 .Height = what.Height,
											 .Layers = what.Layers,
											 .Levels = what.Levels,
											 .Samples = what.Samples}
										)
							   : what.Kind == ResourceKind::Texture ? "other shape"
																	: DescribeUsage(what.Kind, what.Usage);
			rows.push_back(
				{.Name = std::move(name),
				 .Parent = found->second,
				 .System = what.System,
				 .Bytes = held.Bytes,
				 .Count = held.Resources}
			);
		}
	}

	void ForgetDevice(SDL_GPUDevice *device) {
		Registry &resources = Resources();
		std::lock_guard lock(resources.Mutex);
		resources.Tags.erase(device);
		resources.Systems.erase(device);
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
