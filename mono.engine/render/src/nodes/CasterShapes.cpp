// Makes and keeps the coarse copies of heavy meshes. See `CasterShapes.hpp`.

#include "CasterShapes.hpp"

#include "RendererState.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "raytrace/RayMesh.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>

#include <glm/common.hpp>
#include <glm/vec2.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <numeric>
#include <utility>

namespace engine::render {
	float CasterOutline(const GeometryMesh &mesh, const glm::vec3 &low, float across) {
		constexpr int SIDE = 64;
		const float scale = float(SIDE) / std::max(across, 1e-6f);
		size_t covered = 0;
		for (int away = 0; away < 3; ++away) {
			const int right = (away + 1) % 3, up = (away + 2) % 3;
			std::array<uint64_t, SIDE> rows{};
			for (size_t first = 0; first + 2 < mesh.Indices.size(); first += 3) {
				std::array<glm::vec2, 3> at;
				for (size_t corner = 0; corner < 3; ++corner) {
					const glm::vec3 from = (mesh.Positions[mesh.Indices[first + corner]] - low) * scale;
					at[corner] = {from[right], from[up]};
				}
				const float bottom = std::min({at[0].y, at[1].y, at[2].y});
				const float top = std::max({at[0].y, at[1].y, at[2].y});
				// A pixel counts when its middle is covered, so a thin bar counts for as
				// much as it covers on the whole.
				const int begin = std::max(int(std::ceil(bottom - 0.5f)), 0);
				const int end = std::min(int(std::ceil(top - 0.5f)), SIDE);
				for (int row = begin; row < end; ++row) {
					const float height = float(row) + 0.5f;
					float left = float(SIDE), last = 0.0f;
					for (size_t corner = 0; corner < 3; ++corner) {
						const glm::vec2 &a = at[corner], &b = at[(corner + 1) % 3];
						if ((a.y <= height) == (b.y <= height)) continue;
						const float cross = a.x + (b.x - a.x) * (height - a.y) / (b.y - a.y);
						left = std::min(left, cross);
						last = std::max(last, cross);
					}
					const int from = std::clamp(int(std::ceil(left - 0.5f)), 0, SIDE);
					const int to = std::clamp(int(std::ceil(last - 0.5f)), 0, SIDE);
					if (from >= to) continue;
					const uint64_t ones = to - from == SIDE ? ~0ull : (1ull << (to - from)) - 1;
					rows[size_t(row)] |= ones << from;
				}
			}
			for (const uint64_t row : rows)
				covered += size_t(std::popcount(row));
		}
		return float(covered) / (scale * scale);
	}

	GeometryMesh CoarseCaster(const GeometryMesh &mesh, uint32_t cells) {
		// Of the mesh's outline, how much a copy may miss or add.
		constexpr float LEAST = 0.92f, MOST = 1.2f;
		// How much its triangles may grow for that, and in what steps. More would close
		// holes and make a block of a lattice.
		constexpr float GROWN = 1.8f, STEP = 0.1f;
		if (mesh.Positions.empty()) return {};
		glm::vec3 low = mesh.Positions.front(), high = low;
		for (const glm::vec3 &position : mesh.Positions) {
			low = glm::min(low, position);
			high = glm::max(high, position);
		}
		const glm::vec3 size = high - low;
		const float across = std::max({size.x, size.y, size.z});
		const float whole = CasterOutline(mesh, low, across);
		if (!(whole > 0.0f)) return {};
		// Thin shapes may need finer cells.
		for (int tries = 0; tries < 4; ++tries, cells += std::max(cells / 2, 1u)) {
			GeometryMesh coarse = mesh;
			CoarsenMesh(coarse, cells);
			if (coarse.Indices.empty()) continue;
			if (coarse.Indices.size() > mesh.Indices.size() / 4) break;
			// Merged leaves and bars cover less than they did, so each triangle grows about
			// its own middle until the whole covers as much.
			GeometryMesh grown;
			grown.Positions.resize(coarse.Indices.size());
			grown.Indices.resize(coarse.Indices.size());
			std::iota(grown.Indices.begin(), grown.Indices.end(), 0u);
			for (float by = 1.0f; by <= GROWN; by += STEP) {
				for (size_t first = 0; first < coarse.Indices.size(); first += 3) {
					glm::vec3 middle(0.0f);
					for (size_t corner = 0; corner < 3; ++corner)
						middle += coarse.Positions[coarse.Indices[first + corner]] / 3.0f;
					for (size_t corner = 0; corner < 3; ++corner)
						grown.Positions[first + corner] =
							middle + (coarse.Positions[coarse.Indices[first + corner]] - middle) * by;
				}
				const float share = CasterOutline(grown, low, across) / whole;
				if (share > MOST) break;
				if (share >= LEAST) return grown;
			}
		}
		return {};
	}

	CasterShapes::~CasterShapes() {
		if (Buffer != nullptr) gpu::ReleaseBuffer(Device, Buffer);
	}

	const CasterShapes::Shape *
	CasterShapes::Find(const RendererAccess::Impl &state, const MeshEntry &mesh, size_t level) {
		// Vertices read in a frame, though always one mesh.
		constexpr size_t MOST_READ = 40'000;
		Held &held = Meshes[&mesh];
		if (held.Revision != mesh.Revision || held.FirstIndex != mesh.Whole.FirstIndex ||
			held.IndexCount != mesh.Whole.IndexCount) {
			for (const Copy &old : held.Levels)
				Dirty = Dirty || !old.Corners.empty();
			// The first shape of a mesh waits for nothing, or a scene would be slow to settle.
			const uint64_t from = held.Revision == 0 ? 0 : Count + RESTED;
			held = {mesh.Revision, mesh.Whole.FirstIndex, mesh.Whole.IndexCount, Count, from, {}};
		}
		held.Used = Count;
		Copy &copy = held.Levels[level];
		if (copy.At.Count > 0) return &copy.At;
		if (copy.Made || copy.Making) return nullptr;
		copy.Asked = true;
		if (Count < held.From) return nullptr;
		if (Read > 0 && Read + mesh.VertexCount > MOST_READ) return nullptr;
		Read += std::max(mesh.VertexCount, 1u);
		GeometryMesh whole;
		if (!ReadMesh(state.Meshes, mesh, whole)) {
			copy.Made = true;
			return nullptr;
		}
		// Only the shape casts, so corners merge whichever way they face.
		whole.Normals.clear();
		whole.TexCoords.clear();
		whole.Runs.clear();
		++Started;
		copy.Making = Making.Start("sun caster shape", [whole = std::move(whole), cells = CELLS[level]] {
			return CoarseCaster(whole, cells);
		});
		return nullptr;
	}

	size_t CasterShapes::Waiting() const {
		size_t waiting = 0;
		for (const auto &[mesh, held] : Meshes)
			for (const Copy &copy : held.Levels)
				waiting += copy.Asked && !copy.Made ? 1 : 0;
		return waiting;
	}

	void CasterShapes::Update(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command) {
		ENGINE_PROFILE_CAT("sun caster shapes", core::ProfileCategory::Render);
		// Frames a mesh nothing asks for is kept.
		constexpr uint64_t IDLE = 600;
		Device = state.Device;
		++Count;
		if (Making.Outstanding() > 0) Making.Poll();
		Read = 0;
		for (auto at = Meshes.begin(); at != Meshes.end();) {
			// The entry itself is not looked at here, because a mesh may be gone by now.
			Held &held = at->second;
			if (held.Used + IDLE < Count) {
				for (const Copy &old : held.Levels)
					Dirty = Dirty || !old.Corners.empty();
				at = Meshes.erase(at);
				continue;
			}
			for (Copy &copy : held.Levels) {
				if (!copy.Making || !copy.Making->Ready()) continue;
				const GeometryMesh made = copy.Making->Take();
				copy.Making.reset();
				copy.Made = true;
				copy.Corners.reserve(made.Indices.size());
				for (const uint32_t index : made.Indices)
					copy.Corners.push_back(made.Positions[index]);
				Dirty = Dirty || !copy.Corners.empty();
			}
			++at;
		}
		if (Dirty) Send(state, command);
	}

	void CasterShapes::Send(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command) {
		++Sent;
		ENGINE_DELTA("render.casters.shapes.upload");
		All.clear();
		for (auto &[mesh, held] : Meshes)
			for (Copy &copy : held.Levels) {
				copy.At = {uint32_t(All.size()), uint32_t(copy.Corners.size())};
				All.insert(All.end(), copy.Corners.begin(), copy.Corners.end());
			}
		Dirty = false;
		if (All.empty()) return;
		const uint32_t bytes = uint32_t(All.size() * sizeof(glm::vec3));
		if (bytes > Capacity) {
			if (Buffer != nullptr) gpu::ReleaseBuffer(state.Device, std::exchange(Buffer, nullptr));
			Capacity = std::max(bytes, Capacity * 2);
			SDL_GPUBufferCreateInfo info{};
			info.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
			info.size = Capacity;
			Buffer = gpu::CreateBuffer(state.Device, &info);
		}
		SDL_GPUTransferBufferCreateInfo info{};
		info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
		info.size = bytes;
		SDL_GPUTransferBuffer *const staging = gpu::CreateTransferBuffer(state.Device, &info);
		void *const mapped = Buffer != nullptr && staging != nullptr
								 ? SDL_MapGPUTransferBuffer(state.Device, staging, false)
								 : nullptr;
		SDL_GPUCopyPass *copy = nullptr;
		if (mapped != nullptr) {
			std::memcpy(mapped, All.data(), bytes);
			SDL_UnmapGPUTransferBuffer(state.Device, staging);
			copy = SDL_BeginGPUCopyPass(command);
		}
		if (copy != nullptr) {
			const SDL_GPUTransferBufferLocation from{staging, 0};
			const SDL_GPUBufferRegion to{Buffer, 0, bytes};
			gpu::UploadBuffer(copy, &from, &to, true, "sun caster shapes");
			SDL_EndGPUCopyPass(copy);
		} else {
			// The meshes cast themselves, and the next frame tries again.
			ENGINE_WARN_EVERY(5.0, "sun caster shapes: {} bytes: {}", bytes, SDL_GetError());
			for (auto &[mesh, held] : Meshes)
				for (Copy &unsent : held.Levels)
					unsent.At = {};
			if (Buffer == nullptr) Capacity = 0;
			Dirty = true;
		}
		if (staging != nullptr) gpu::ReleaseTransferBuffer(state.Device, staging);
	}
}
