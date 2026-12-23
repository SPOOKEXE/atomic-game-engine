// Picks the casters of the sun's maps. See `SunCasters.hpp`.

#include "SunCasters.hpp"

#include "bodies/BodyField.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/graph/Shadow.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/View.hpp>

#include <algorithm>
#include <cstring>

namespace engine::render {
	SunCasters::~SunCasters() {
		if (Buffer != nullptr) gpu::ReleaseBuffer(Device, Buffer);
		if (Transfer != nullptr) gpu::ReleaseTransferBuffer(Device, Transfer);
	}

	bool SunCasters::Reserve(uint32_t rows) {
		if (rows <= Capacity) return true;
		if (Buffer != nullptr) gpu::ReleaseBuffer(Device, Buffer);
		if (Transfer != nullptr) gpu::ReleaseTransferBuffer(Device, Transfer);
		Capacity = std::max(rows, Capacity * 2);
		SDL_GPUBufferCreateInfo buffer{};
		buffer.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
		buffer.size = Capacity * uint32_t(sizeof(uint32_t));
		Buffer = gpu::CreateBuffer(Device, &buffer);
		SDL_GPUTransferBufferCreateInfo transfer{};
		transfer.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
		transfer.size = buffer.size;
		Transfer = gpu::CreateTransferBuffer(Device, &transfer);
		if (Buffer != nullptr && Transfer != nullptr) return true;
		ENGINE_ERROR("sun casters: a buffer of {} rows: {}", Capacity, SDL_GetError());
		Capacity = 0;
		return false;
	}

	bool SunCasters::Record(
		RendererAccess::Impl &state,
		const View &view,
		SDL_GPUCommandBuffer *command,
		const Slots &slots,
		const Map &nearMap,
		const Map &farMap
	) {
		ENGINE_PROFILE_CAT("pick sun casters", core::ProfileCategory::Render);
		Device = state.Device;
		const std::vector<uint32_t> &residents = state.SlotAt(state.ActiveSlot).InstanceIndices;
		const uint32_t end = slots.Surface > 0 ? slots.SurfaceFirst + slots.Surface : slots.Reflected;
		if (end == 0 || end > state.SceneOrder.size() || end > residents.size() || end > state.SlotLod.size())
			return false;

		const graph::ShadowCasterTest nearTest(nearMap.Light, nearMap.Texels, nearMap.Least);
		const graph::ShadowCasterTest farTest(farMap.Light, farMap.Texels, farMap.Least);
		Drawn.assign(end, 0);
		PartImpostors *const parts = state.PartImpostorDraws.get();
		const bool stands = parts != nullptr && farMap.Least > 0.0f && parts->HasAtlas();
		const float focal =
			0.5f * float(farMap.Texels) *
			core::Vector3{farMap.Light[0][0], farMap.Light[1][0], farMap.Light[2][0]}.Magnitude();
		Looks.assign(stands ? end : 0, PartImpostors::NO_LOOK);
		// Finding a look takes some ten times as long as the two tests.
		const size_t grain = stands ? 512 : 4096, parallelMinimum = stands ? 2048 : 16'384;
		parallel::Jobs::For(
			end,
			grain,
			[&](size_t first, size_t last) {
				for (size_t slot = first; slot < last; ++slot) {
					if (slot >= slots.Reflected && slot < slots.SurfaceFirst) continue;
					const uint32_t row = state.SceneOrder[slot];
					// A device body slot stands for bodies its row does not bound.
					if (row >= state.SceneInstances.size() ||
						(state.Bodies != nullptr && state.Bodies->CarrierAt(uint32_t(slot)) != nullptr)) {
						Drawn[slot] = 3;
						continue;
					}
					const scene::DrawInstance &instance = state.SceneInstances[row];
					Drawn[slot] =
						uint8_t(uint32_t(nearTest.Casts(instance)) | uint32_t(farTest.Casts(instance)) << 1);
					if (stands && (Drawn[slot] & 2) != 0)
						Looks[slot] = parts->ShadowLook(state, view, instance, focal);
				}
			},
			parallelMinimum
		);

		Cast.clear();
		for (uint32_t slot = 0; slot < Looks.size(); ++slot)
			if (Looks[slot] != PartImpostors::NO_LOOK) Cast.push_back({residents[slot], Looks[slot]});
		// Without the impostors every mesh stays.
		if (parts != nullptr && parts->SendShadows(state, command, Cast))
			for (uint32_t slot = 0; slot < Looks.size(); ++slot)
				if (Looks[slot] != PartImpostors::NO_LOOK) Drawn[slot] &= 1;

		Rows.clear();
		for (size_t map = 0; map < Before.size(); ++map) {
			Before[map].resize(size_t(end) + 1);
			for (uint32_t slot = 0; slot < end; ++slot) {
				Before[map][slot] = uint32_t(Rows.size());
				if ((Drawn[slot] >> map & 1) != 0) Rows.push_back(residents[slot]);
			}
			Before[map][end] = uint32_t(Rows.size());
		}
		// An empty stream still has to be bound.
		if (!Reserve(std::max(uint32_t(Rows.size()), 1u))) return false;
		if (!Rows.empty()) {
			const auto bytes = uint32_t(Rows.size() * sizeof(uint32_t));
			void *const mapped = SDL_MapGPUTransferBuffer(Device, Transfer, true);
			if (mapped == nullptr) {
				ENGINE_ERROR("sun casters: SDL_MapGPUTransferBuffer: {}", SDL_GetError());
				return false;
			}
			std::memcpy(mapped, Rows.data(), bytes);
			SDL_UnmapGPUTransferBuffer(Device, Transfer);
			SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
			if (copy == nullptr) return false;
			const SDL_GPUTransferBufferLocation from{Transfer, 0};
			const SDL_GPUBufferRegion to{Buffer, 0, bytes};
			SDL_UploadToGPUBuffer(copy, &from, &to, true);
			SDL_EndGPUCopyPass(copy);
		}
		for (size_t map = 0; map < Picks.size(); ++map)
			Picks[map] = {Buffer, Before[map]};
		return true;
	}
}
