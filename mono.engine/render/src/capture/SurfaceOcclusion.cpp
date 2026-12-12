#include "capture/SurfaceOcclusion.hpp"

#include "diagnostics/VulkanTimestamps.hpp"

#include <engine/core/Log.hpp>

#include <algorithm>
#include <array>
#include <vulkan/vulkan.h>

namespace engine::render {

	namespace {
		// A pool whose results have not arrived after this many frames was
		// never submitted, or its frame was abandoned, and is taken back.
		constexpr uint64_t ABANDONED_AFTER_FRAMES = 16;
	}

	bool SkipOccludedCapture(
		const SurfaceSighting &seen,
		uint64_t frame,
		double secondsSinceCapture,
		const core::CFrame &eye,
		const core::Vector3 &centre,
		const core::Vector3 &normal
	) {
		if (seen.Frame == 0 || seen.Pixels != 0 || frame < seen.Frame ||
			frame - seen.Frame > OCCLUSION_MAX_AGE_FRAMES ||
			!(secondsSinceCapture < OCCLUSION_REFRESH_SECONDS)) {
			return false;
		}
		if ((eye.Position - seen.Eye.Position).Magnitude() > OCCLUSION_MOVE_STUDS ||
			eye.LookVector().Dot(seen.Eye.LookVector()) < OCCLUSION_TURN_COSINE) {
			return false;
		}
		if ((centre - seen.Centre).Magnitude() > OCCLUSION_MOVE_STUDS ||
			normal.Dot(seen.Normal) < OCCLUSION_TURN_COSINE) {
			return false;
		}
		return true;
	}

	SurfaceOcclusion::~SurfaceOcclusion() {
		Shutdown();
	}

	void SurfaceOcclusion::Shutdown(bool resourcesRetired) {
		if (resourcesRetired && Device != nullptr && DestroyQueryPool != nullptr) {
			auto destroy = reinterpret_cast<PFN_vkDestroyQueryPool>(DestroyQueryPool);
			for (void *pool : Pools) {
				if (pool != nullptr) {
					destroy(static_cast<VkDevice>(Device), static_cast<VkQueryPool>(pool), nullptr);
				}
			}
		}
		for (uint32_t index = 0; index < POOLS; ++index) {
			Pools[index] = nullptr;
			State[index] = Pool{};
		}
		Device = nullptr;
		Vulkan = nullptr;
		Active = POOLS;
		Sightings.clear();
	}

	bool SurfaceOcclusion::Probe(const VulkanTimestamps &vulkan) {
		if (Ready()) {
			return true;
		}
		if (!vulkan.Ready() || vulkan.DeviceHandle() == nullptr) {
			return false;
		}
		auto create = reinterpret_cast<PFN_vkCreateQueryPool>(vulkan.DeviceFunction("vkCreateQueryPool"));
		DestroyQueryPool = vulkan.DeviceFunction("vkDestroyQueryPool");
		CmdResetQueryPool = vulkan.DeviceFunction("vkCmdResetQueryPool");
		CmdBeginQuery = vulkan.DeviceFunction("vkCmdBeginQuery");
		CmdEndQuery = vulkan.DeviceFunction("vkCmdEndQuery");
		GetQueryPoolResults = vulkan.DeviceFunction("vkGetQueryPoolResults");
		if (create == nullptr || DestroyQueryPool == nullptr || CmdResetQueryPool == nullptr ||
			CmdBeginQuery == nullptr || CmdEndQuery == nullptr || GetQueryPoolResults == nullptr) {
			return false;
		}
		Device = vulkan.DeviceHandle();
		Vulkan = &vulkan;
		VkQueryPoolCreateInfo info{};
		info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
		info.queryType = VK_QUERY_TYPE_OCCLUSION;
		info.queryCount = QUERIES;
		for (uint32_t index = 0; index < POOLS; ++index) {
			VkQueryPool pool = VK_NULL_HANDLE;
			if (create(static_cast<VkDevice>(Device), &info, nullptr, &pool) != VK_SUCCESS) {
				Shutdown();
				return false;
			}
			Pools[index] = pool;
		}
		ENGINE_INFO("mirror occlusion queries enabled");
		return true;
	}

	void SurfaceOcclusion::Collect() {
		if (!Ready()) {
			return;
		}
		auto results = reinterpret_cast<PFN_vkGetQueryPoolResults>(GetQueryPoolResults);
		static thread_local std::vector<uint64_t> counts;
		for (uint32_t index = 0; index < POOLS; ++index) {
			Pool &pool = State[index];
			if (!pool.InFlight) {
				continue;
			}
			const auto used = static_cast<uint32_t>(pool.Surfaces.size());
			if (used == 0) {
				pool.InFlight = false;
				continue;
			}
			counts.assign(used, 0);
			const VkResult status = results(
				static_cast<VkDevice>(Device),
				static_cast<VkQueryPool>(Pools[index]),
				0,
				used,
				counts.size() * sizeof(uint64_t),
				counts.data(),
				sizeof(uint64_t),
				VK_QUERY_RESULT_64_BIT
			);
			if (status != VK_SUCCESS) {
				if (LatestFrame > pool.Frame + ABANDONED_AFTER_FRAMES) {
					pool.InFlight = false;
				}
				continue;
			}
			pool.InFlight = false;
			if (Sightings.size() <= pool.Viewport) {
				Sightings.resize(pool.Viewport + 1);
			}
			auto &view = Sightings[pool.Viewport];
			if (view.size() < scene::MAX_SURFACES) {
				view.resize(scene::MAX_SURFACES);
			}
			// A pane may be measured twice in one frame, opaque and blended, so
			// a newer frame's first query replaces and the rest add.
			for (uint32_t query = 0; query < used; ++query) {
				const int16_t surface = pool.Surfaces[query];
				if (surface < 0 || size_t(surface) >= view.size()) {
					continue;
				}
				SurfaceSighting &seen = view[size_t(surface)];
				if (seen.Frame > pool.Frame) {
					continue;
				}
				if (seen.Frame < pool.Frame) {
					seen = SurfaceSighting{pool.Frame, 0, pool.Eye, pool.Centres[query], pool.Normals[query]};
				}
				seen.Pixels += counts[query];
			}
		}
	}

	bool SurfaceOcclusion::Begin(
		SDL_GPUCommandBuffer *command, uint32_t viewport, uint64_t frame, const core::CFrame &eye
	) {
		Active = POOLS;
		LatestFrame = std::max(LatestFrame, frame);
		if (!Ready() || Vulkan == nullptr) {
			return false;
		}
		const auto native = static_cast<VkCommandBuffer>(Vulkan->NativeCommand(command));
		if (native == VK_NULL_HANDLE) {
			return false;
		}
		for (uint32_t index = 0; index < POOLS; ++index) {
			if (State[index].InFlight) {
				continue;
			}
			auto reset = reinterpret_cast<PFN_vkCmdResetQueryPool>(CmdResetQueryPool);
			reset(native, static_cast<VkQueryPool>(Pools[index]), 0, QUERIES);
			Pool &pool = State[index];
			pool.Viewport = viewport;
			pool.Frame = frame;
			pool.Eye = eye;
			pool.Surfaces.clear();
			pool.Centres.clear();
			pool.Normals.clear();
			Active = index;
			return true;
		}
		return false;
	}

	uint32_t SurfaceOcclusion::Open(
		SDL_GPUCommandBuffer *command,
		int16_t surface,
		const core::Vector3 &centre,
		const core::Vector3 &normal
	) {
		if (Active >= POOLS || State[Active].Surfaces.size() >= QUERIES) {
			return QUERIES;
		}
		const auto native = static_cast<VkCommandBuffer>(Vulkan->NativeCommand(command));
		if (native == VK_NULL_HANDLE) {
			return QUERIES;
		}
		Pool &pool = State[Active];
		const auto query = static_cast<uint32_t>(pool.Surfaces.size());
		pool.Surfaces.push_back(surface);
		pool.Centres.push_back(centre);
		pool.Normals.push_back(normal);
		auto begin = reinterpret_cast<PFN_vkCmdBeginQuery>(CmdBeginQuery);
		begin(native, static_cast<VkQueryPool>(Pools[Active]), query, 0);
		return query;
	}

	void SurfaceOcclusion::Close(SDL_GPUCommandBuffer *command, uint32_t query) {
		if (Active >= POOLS || query >= QUERIES) {
			return;
		}
		const auto native = static_cast<VkCommandBuffer>(Vulkan->NativeCommand(command));
		if (native == VK_NULL_HANDLE) {
			return;
		}
		auto end = reinterpret_cast<PFN_vkCmdEndQuery>(CmdEndQuery);
		end(native, static_cast<VkQueryPool>(Pools[Active]), query);
	}

	void SurfaceOcclusion::End() {
		if (Active < POOLS) {
			State[Active].InFlight = true;
		}
		Active = POOLS;
	}

	const SurfaceSighting *SurfaceOcclusion::Sighting(uint32_t viewport, int16_t surface) const {
		if (viewport >= Sightings.size() || surface < 0 || size_t(surface) >= Sightings[viewport].size()) {
			return nullptr;
		}
		const SurfaceSighting &seen = Sightings[viewport][size_t(surface)];
		return seen.Frame != 0 ? &seen : nullptr;
	}
}
