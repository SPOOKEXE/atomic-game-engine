#include "scatter/CoatDraws.hpp"

#include "ContentHash.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>

#include <algorithm>
#include <cmath>
#include <numeric>
#include <utility>

namespace engine::render {
	uint32_t CoatSeen::LayerStep() const {
		return static_cast<uint32_t>(std::ceil(std::log2(Layers + 1.0f)));
	}

	bool CoatSeen::Joins(const CoatSeen &other) const {
		return Pieces == other.Pieces && Blurred == other.Blurred && LayerStep() == other.LayerStep();
	}

	void CoatSeen::Take(const CoatSeen &other) {
		Layers = std::max(Layers, other.Layers);
		Pixels = std::max(Pixels, other.Pixels);
		Distance = std::min(Distance, other.Distance);
	}

	size_t CoatDraws::KeyHash::operator()(const Key &key) const {
		return ContentHash().Add(key.Pieces).Add(uint64_t(key.Look) << 32u | key.Kind).Value();
	}

	void CoatDraws::Release() {
		if (Buffer != nullptr) gpu::ReleaseBuffer(Device, std::exchange(Buffer, nullptr));
		if (Transfer != nullptr) gpu::ReleaseTransferBuffer(Device, std::exchange(Transfer, nullptr));
		Capacity = 0;
	}

	void CoatDraws::Clear() {
		Parts.clear();
		Draws.clear();
		Order.clear();
		Known.clear();
	}

	void CoatDraws::Add(uint32_t look, uint32_t slot, const CoatSeen &seen) {
		const Key key{seen.Pieces, look, seen.LayerStep() * 2u + (seen.Blurred ? 1u : 0u)};
		// Neighbours mostly go together.
		uint32_t draw = Parts.empty() ? 0 : Parts.back().Draw;
		if (Parts.empty() || key != LastKey) {
			const auto [known, fresh] = Known.try_emplace(key, static_cast<uint32_t>(Draws.size()));
			if (fresh) Draws.push_back({.Look = look, .Seen = seen});
			draw = known->second;
			LastKey = key;
		}
		Draws[draw].Seen.Take(seen);
		++Draws[draw].Count;
		Parts.push_back({draw, slot, seen.Distance});
	}

	std::span<const CoatDraws::Draw> CoatDraws::Sort() {
		ENGINE_PROFILE_CAT("coat draws.sort", core::ProfileCategory::Render);
		// `Places` first says which draw comes where, and then where the next part of each goes.
		Places.resize(Draws.size());
		std::iota(Places.begin(), Places.end(), 0u);
		std::ranges::sort(Places, [this](uint32_t left, uint32_t right) {
			const float a = Draws[left].Seen.Distance, b = Draws[right].Seen.Distance;
			return a != b ? a < b : left < right;
		});
		Sorted.clear();
		uint32_t first = 0;
		for (const uint32_t draw : Places) {
			Sorted.push_back(Draws[draw]);
			Sorted.back().First = first;
			first += Draws[draw].Count;
		}
		for (size_t place = 0; place < Sorted.size(); ++place)
			Draws[Places[place]].First = Sorted[place].First;
		// By draw, then by place in it. Only what has depth of its own is worth sorting by distance:
		// skins hide each other as plain parts do.
		std::ranges::sort(Parts, [this](const Part &left, const Part &right) {
			if (left.Draw != right.Draw) return left.Draw < right.Draw;
			if (Draws[left.Draw].Seen.Layers > 0.0f && left.Distance != right.Distance)
				return left.Distance < right.Distance;
			return left.Slot < right.Slot;
		});
		Order.resize(Parts.size());
		for (size_t at = 0; at < Parts.size();) {
			const Draw &draw = Draws[Parts[at].Draw];
			for (uint32_t part = 0; part < draw.Count; ++part)
				Order[draw.First + part] = Parts[at++].Slot;
		}
		return Sorted;
	}

	bool CoatDraws::Reserve(SDL_GPUDevice *device, uint32_t rows) {
		if (rows <= Capacity) return true;
		const uint32_t held = Capacity;
		Release();
		Device = device;
		Capacity = std::max(rows, held * 2);
		SDL_GPUBufferCreateInfo buffer{};
		buffer.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
		buffer.size = Capacity * uint32_t(sizeof(uint32_t));
		Buffer = gpu::CreateBuffer(Device, &buffer);
		SDL_GPUTransferBufferCreateInfo transfer{};
		transfer.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
		transfer.size = buffer.size;
		Transfer = gpu::CreateTransferBuffer(Device, &transfer);
		if (Buffer != nullptr && Transfer != nullptr) return true;
		ENGINE_ERROR("coat draws: a buffer of {} rows: {}", Capacity, SDL_GetError());
		Release();
		return false;
	}

	SDL_GPUBuffer *CoatDraws::Send(SDL_GPUDevice *device, std::span<const uint32_t> rows) {
		if (Order.empty() || !Reserve(device, uint32_t(Order.size()))) return nullptr;
		auto *const mapped = static_cast<uint32_t *>(SDL_MapGPUTransferBuffer(Device, Transfer, true));
		if (mapped == nullptr) return nullptr;
		for (size_t at = 0; at < Order.size(); ++at)
			mapped[at] = Order[at] < rows.size() ? rows[Order[at]] : 0;
		SDL_UnmapGPUTransferBuffer(Device, Transfer);
		SDL_GPUCommandBuffer *const command = SDL_AcquireGPUCommandBuffer(Device);
		if (command == nullptr) return nullptr;
		SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
		if (copy != nullptr) {
			const SDL_GPUTransferBufferLocation from{Transfer, 0};
			const SDL_GPUBufferRegion to{Buffer, 0, uint32_t(Order.size() * sizeof(uint32_t))};
			// Cycled, as an earlier pass of this frame may read the last stream still.
			gpu::UploadBuffer(copy, &from, &to, true, "coat draws");
			SDL_EndGPUCopyPass(copy);
		}
		return SDL_SubmitGPUCommandBuffer(command) && copy != nullptr ? Buffer : nullptr;
	}
}
