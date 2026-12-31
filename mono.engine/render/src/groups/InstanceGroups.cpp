// See `InstanceGroups.hpp`.

#include "groups/InstanceGroups.hpp"

#include "bodies/BodyField.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "diagnostics/SubmissionTimings.hpp"
#include "presentation/InstancePacking.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/graph/Cull.hpp>
#include <engine/render/View.hpp>
#include <engine/scene/lod/LevelOfDetail.hpp>

#include <glm/geometric.hpp>
#include <glm/matrix.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <utility>

namespace engine::render {
	namespace {
		struct GroupKernelRow {
			const char *Name;
			uint32_t Reads;
			uint32_t Writes;
			uint32_t Threads;
		};
		constexpr std::array<GroupKernelRow, size_t(GroupKernel::Count)> GROUP_KERNELS{{
			{"group-rows.comp", 1, 2, 64},
			{"group-cull.comp", 2, 2, 64},
			{"group-args.comp", 1, 2, 1},
		}};
		constexpr uint32_t GROUP_THREADS = 64;
		// `GROUP_LISTS` in group-cull.glsl.
		constexpr uint32_t GROUP_LISTS = uint32_t(scene::MAX_INSTANCE_MESHES) * scene::LOD_LEVELS;
		// Frames a group nobody shows is kept.
		constexpr uint64_t GROUP_IDLE_FRAMES = 240;
		// Changes no further apart than the first are those of something that moves, and it has
		// come to rest after the second without one. That is long, as a kept map of the sun is
		// drawn again each time a group begins or ends to move.
		constexpr uint64_t MOVES_APART = 4, MOVES_FRAMES = 30;
		// How much further than its box a mesh reaches whose shader moves it.
		constexpr float GROUP_SHADER_REACH = 1.5f;
		// How far the box of a coarser level may differ from the finest one's.
		constexpr float LEVEL_BOX_SLACK = 0.25f;
		// The most that is sent through the buffer that stays, and the least it holds. A crowd
		// that comes once would leave its size behind.
		constexpr uint32_t MOST_STAGING_KEPT = 4u << 20, LEAST_STAGING = 64u << 10;

		uint32_t ThreadGroups(uint32_t count) {
			return (count + GROUP_THREADS - 1) / GROUP_THREADS;
		}

		bool MakeBuffer(
			RendererAccess::Impl &state, SDL_GPUBuffer *&buffer, uint32_t bytes, SDL_GPUBufferUsageFlags usage
		) {
			if (buffer != nullptr) gpu::ReleaseBuffer(state.Device, buffer);
			SDL_GPUBufferCreateInfo info{};
			info.size = bytes;
			info.usage = usage;
			buffer = gpu::CreateBuffer(state.Device, &info);
			if (buffer == nullptr)
				ENGINE_WARN("instance groups: no room for {} bytes: {}", bytes, SDL_GetError());
			return buffer != nullptr;
		}

		// Sends `bytes` that `fill` writes, in the copy pass of its own.
		template <class Fill>
		bool SendBytes(
			RendererAccess::Impl &state, SDL_GPUCommandBuffer *command, uint32_t bytes, const Fill &fill
		) {
			SDL_GPUTransferBufferCreateInfo info{};
			info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
			info.size = bytes;
			SDL_GPUTransferBuffer *const staging = gpu::CreateTransferBuffer(state.Device, &info);
			if (staging == nullptr) return false;
			auto *const mapped =
				static_cast<std::byte *>(SDL_MapGPUTransferBuffer(state.Device, staging, false));
			SDL_GPUCopyPass *const copy = mapped != nullptr ? SDL_BeginGPUCopyPass(command) : nullptr;
			if (copy != nullptr) {
				fill(mapped, staging, copy);
				SDL_EndGPUCopyPass(copy);
			}
			if (mapped != nullptr) SDL_UnmapGPUTransferBuffer(state.Device, staging);
			gpu::ReleaseTransferBuffer(state.Device, staging);
			return copy != nullptr;
		}

		bool BoxesAgree(const MeshEntry &fine, const MeshEntry &coarse) {
			const core::Vector3 apart = fine.Centre - coarse.Centre, size = fine.Extent - coarse.Extent;
			const float most = std::max({fine.Extent.X, fine.Extent.Y, fine.Extent.Z}) * LEVEL_BOX_SLACK;
			return std::max({std::abs(apart.X), std::abs(apart.Y), std::abs(apart.Z)}) <= most &&
				   std::max({std::abs(size.X), std::abs(size.Y), std::abs(size.Z)}) <= most;
		}

		std::pair<uint64_t, core::Name> GroupWorldOf(const View &view) {
			if (view.ParticleWorldName.IsValid()) return {view.ParticleWorld, view.ParticleWorldName};
			return {view.World, view.WorldName};
		}
	}

	bool StandsForMany(const RendererAccess::Impl &state, uint32_t slot) {
		return (state.Bodies != nullptr && state.Bodies->CarrierAt(slot) != nullptr) ||
			   (state.Groups != nullptr && state.Groups->CarrierAt(slot) != nullptr);
	}

	// --- Room for all of them ---------------------------------------------------

	bool GroupRoom::Grow(RendererAccess::Impl &state, uint32_t capacity) {
		std::vector<SDL_GPUBuffer *> grown(Buffers.size());
		SDL_GPUCommandBuffer *command = nullptr;
		SDL_GPUCopyPass *copy = nullptr;
		bool made = std::ranges::all_of(Sizes, [&](uint32_t size) {
			return uint64_t(capacity) * size <= UINT32_MAX;
		});
		for (size_t index = 0; made && index < grown.size(); ++index)
			made = MakeBuffer(state, grown[index], capacity * Sizes[index], Usage);
		if (made && Held > 0) {
			command = SDL_AcquireGPUCommandBuffer(state.Device);
			SubmissionRange timing(state.Device, command, "gpu instance group growth");
			copy = command != nullptr ? SDL_BeginGPUCopyPass(command) : nullptr;
			for (size_t index = 0; copy != nullptr && index < grown.size(); ++index) {
				const SDL_GPUBufferLocation from{Buffers[index], 0}, to{grown[index], 0};
				SDL_CopyGPUBufferToBuffer(copy, &from, &to, Held * Sizes[index], false);
			}
			if (copy != nullptr) SDL_EndGPUCopyPass(copy);
			timing.End();
			made = command != nullptr && SDL_SubmitGPUCommandBuffer(command) && copy != nullptr;
		}
		for (SDL_GPUBuffer *const buffer : made ? Buffers : grown)
			if (buffer != nullptr) gpu::ReleaseBuffer(state.Device, buffer);
		if (!made) return false;
		Buffers = std::move(grown);
		if (!Gaps.empty() && Gaps.back().First + Gaps.back().Count == Held)
			Gaps.back().Count += capacity - Held;
		else
			Gaps.push_back({Held, capacity - Held});
		Held = capacity;
		return true;
	}

	uint32_t GroupRoom::Take(RendererAccess::Impl &state, uint32_t count) {
		const auto fits = [&](const Gap &gap) { return gap.Count >= count; };
		auto gap = std::ranges::find_if(Gaps, fits);
		if (gap == Gaps.end()) {
			const uint32_t last =
				!Gaps.empty() && Gaps.back().First + Gaps.back().Count == Held ? Gaps.back().Count : 0;
			// Room to grow in, but none for a group that is alone.
			if (!Grow(state, std::max(Held - last + count, Held + Held / 2))) return NOWHERE;
			gap = std::prev(Gaps.end());
		}
		const uint32_t first = gap->First;
		gap->First += count;
		gap->Count -= count;
		if (gap->Count == 0) Gaps.erase(gap);
		return first;
	}

	void GroupRoom::Give(RendererAccess::Impl &state, uint32_t first, uint32_t count) {
		if (first == NOWHERE || count == 0) return;
		auto next = std::ranges::find_if(Gaps, [&](const Gap &gap) { return gap.First > first; });
		next = Gaps.insert(next, {first, count});
		const auto join = [&](std::vector<Gap>::iterator gap) {
			const auto after = std::next(gap);
			if (after == Gaps.end() || gap->First + gap->Count != after->First) return;
			gap->Count += after->Count;
			Gaps.erase(after);
		};
		join(next);
		if (next != Gaps.begin()) join(std::prev(next));
		if (Gaps.front().Count != Held) return;
		for (SDL_GPUBuffer *&buffer : Buffers)
			gpu::ReleaseBuffer(state.Device, std::exchange(buffer, nullptr));
		Gaps.clear();
		Held = 0;
	}

	// --- One group --------------------------------------------------------------

	void InstanceGroupField::Release(RendererAccess::Impl &state) {
		state.Groups->Points.Give(state, std::exchange(PointsFrom, GroupRoom::NOWHERE), Capacity);
		for (uint32_t &from : RowsFrom)
			state.Groups->Rows.Give(state, std::exchange(from, GroupRoom::NOWHERE), Capacity);
		state.Groups->Tables.Give(state, std::exchange(TableFrom, GroupRoom::NOWHERE), TableCapacity);
		Capacity = TableCapacity = Points = 0;
		Table.clear();
		Sent.clear();
		WrittenAt = WrittenBefore = 0;
	}

	bool InstanceGroupField::Reserve(RendererAccess::Impl &state, uint32_t points) {
		GroupDevice &device = *state.Groups;
		if (points > Capacity) {
			// Room to grow in, but none for a group that is made once.
			const uint32_t most = Capacity == 0 ? points : points + points / 2;
			constexpr auto BLOCK = uint32_t(scene::INSTANCE_BLOCK_POINTS);
			const uint32_t room = std::min(std::max(most, 64u), uint32_t(scene::MAX_INSTANCE_POINTS));
			const uint32_t capacity = room <= 1024 ? std::bit_ceil(room) : (room + BLOCK - 1) / BLOCK * BLOCK;
			Release(state);
			Capacity = capacity;
			RowsFrom[Now] = device.Rows.Take(state, capacity);
			PointsFrom = device.Points.Take(state, capacity);
			if (RowsFrom[Now] == GroupRoom::NOWHERE || PointsFrom == GroupRoom::NOWHERE) {
				Release(state);
				return false;
			}
			Written = {capacity, capacity};
		}
		return true;
	}

	bool InstanceGroupField::ResolveMeshes(
		RendererAccess::Impl &state, const View &view, const InstanceGroupView &group
	) {
		const core::Name world = GroupWorldOf(view).second;
		const core::Name content = view.ContentOwnerOf(world == view.WorldName ? core::Name{} : world);
		const auto meshOf = [&](core::Name name) -> const MeshEntry * {
			const core::Name owner = state.ViewMeshOwner(name, content, world);
			return name.IsValid() && !state.Meshes.Has(name, owner) ? nullptr
																	: &state.Meshes.Resolve(name, owner);
		};
		std::array<GroupKind, scene::MAX_INSTANCE_MESHES> kinds{};
		std::vector<std::array<uint32_t, 4>> table;
		Kinds = {};
		Culling.Kinds = {};
		ShowsSmall = 0;
		Carriers.clear();
		CarrierKinds.clear();
		const std::array<float, 3> &usual = state.Lod.DefaultDistances;
		const auto rising = [](const auto &metres) {
			return metres[0] > 0.0f && metres[0] < metres[1] && metres[1] < metres[2] &&
				   std::isfinite(metres[2]);
		};
		const size_t count = std::min(group.Meshes.size(), scene::MAX_INSTANCE_MESHES);
		for (uint32_t index = 0; index < count; ++index) {
			const InstanceMeshView &mesh = group.Meshes[index];
			const scene::DrawInstance &look = mesh.Look;
			GroupKind &kind = kinds[index];
			kind.Index = mesh.Choice.Index;
			kind.Ends = mesh.Choice.Ends;
			kind.MinimumScale = mesh.MinimumScale;
			kind.MaximumScale = mesh.MaximumScale;
			kind.Shade = mesh.Shade;
			const MeshEntry *const finest = meshOf(look.Mesh);
			if (finest == nullptr) continue;
			// The row of a part at no place, whose offset is then the mesh's own middle.
			const GpuInstance plain = ToGpu(look, *finest);
			kind.Fit = plain.Scale;
			kind.Centre = {finest->Centre.X, finest->Centre.Y, finest->Centre.Z};
			kind.Tint = {look.Tint.R, look.Tint.G, look.Tint.B, 1.0f - look.Transparency};
			kind.Appearance = plain.Appearance;
			kind.SurfaceColour = plain.SurfaceColour;
			kind.Emission = plain.Emission;
			kind.FeatureEnable = plain.FeatureEnable;
			kind.FeatureDisable = plain.FeatureDisable;
			kind.ObjectLabel = plain.ObjectLabel;
			kind.SemanticLabel = plain.SemanticLabel;
			kind.PartLabel = plain.PartLabel;
			if (!group.Draws(index)) continue;

			Kind &drawn = Kinds[index];
			GroupCullKind &cull = Culling.Kinds[index];
			cull.CentreReach = {kind.Centre, look.Shader.IsValid() ? GROUP_SHADER_REACH : 1.0f};
			const float hide = look.LodHideDistance > 0.0f && group.CullDistance > 0.0f
								   ? std::min(look.LodHideDistance, group.CullDistance)
								   : std::max(look.LodHideDistance, group.CullDistance);
			cull.ExtentHide = {finest->Extent.X, finest->Extent.Y, finest->Extent.Z, hide};
			if (graph::ShowsWhenSmall(look)) ShowsSmall |= 1u << index;
			std::array<float, 3> distances{};
			if (rising(look.LodMinimumDistances))
				std::ranges::copy(look.LodMinimumDistances, distances.begin());
			else if (rising(usual))
				distances = usual;
			cull.DistancesTarget = {
				distances[0],
				distances[1],
				distances[2],
				look.LodTargetQuadArea > 0.0f ? look.LodTargetQuadArea : scene::DEFAULT_TARGET_QUAD_AREA
			};
			const uint32_t levels =
				look.LodStrategyMode == scene::LodStrategy::None
					? 1u
					: std::clamp<uint32_t>(look.LodLevels, 1u, uint32_t(scene::LOD_LEVELS));
			for (uint32_t level = 0; level < levels; ++level) {
				const MeshEntry *const at = level == 0 ? finest
											: look.LodMeshes[level - 1].IsValid()
												? meshOf(look.LodMeshes[level - 1])
												: nullptr;
				// A level drawn with the finest one's fit has to be the same thing in size.
				if (at == nullptr || !BoxesAgree(*finest, *at)) break;
				drawn.Levels[level] = {at, uint32_t(table.size())};
				drawn.LevelCount = level + 1;
				cull.Triangles[level] = std::max(at->Whole.IndexCount / 3, 1u);
				const auto add = [&](const MeshRange &range) {
					table.push_back(
						{index * uint32_t(scene::LOD_LEVELS) + level,
						 range.IndexCount,
						 range.FirstIndex,
						 std::bit_cast<uint32_t>(range.VertexOffset)}
					);
				};
				if (at->DrawnWhole())
					add(at->Whole);
				else
					for (const MeshRange &run : at->Runs)
						add(run);
			}

			// How far a point's mesh reaches from it, whichever way it is turned.
			const float scale = std::max(std::abs(mesh.MinimumScale), std::abs(mesh.MaximumScale));
			const float reach = look.HalfExtent.Magnitude() * group.LargestScale * scale * cull.CentreReach.w;
			drawn.Across = 2.0f * std::max({look.HalfExtent.X, look.HalfExtent.Y, look.HalfExtent.Z}) *
						   group.ScaleOf(index) * scale;
			scene::DrawInstance carrier = look;
			const scene::RenderEffects effects = look.Effects;
			scene::ResetDrawRenderState(carrier);
			carrier.Effects = effects;
			carrier.Frame = group.Frame * core::CFrame((group.Bounds.Minimum + group.Bounds.Maximum) * 0.5f);
			carrier.HalfExtent =
				(group.Bounds.Maximum - group.Bounds.Minimum) * 0.5f + core::Vector3{reach, reach, reach};
			carrier.Source = group.Source.Id;
			carrier.SkinCount = 0;
			carrier.Rig = 0;
			// An impostor of the box would be one of nothing.
			carrier.LodImpostorDistance = -1.0f;
			if (world != view.WorldName) carrier.SourceWorld = world;
			// Keeps the rows apart from each other and from the group's own.
			carrier.Variant = GroupDevice::CARRIER << 32 | (index + 1);
			Carriers.push_back(carrier);
			CarrierKinds.push_back(index);
		}
		Culling.Counts[1] = uint32_t(count);
		Uniforms.Counts[1] = uint32_t(count);
		const bool same = kinds == Uniforms.Kinds;
		Uniforms.Kinds = kinds;
		if (table != Table || TableFrom == GroupRoom::NOWHERE) {
			Table = std::move(table);
			if (!SendTable(state)) return false;
			++Edition;
		}
		Stale = Stale || !same;
		return true;
	}

	bool InstanceGroupField::SendTable(RendererAccess::Impl &state) {
		const uint32_t rows = std::max(uint32_t(Table.size()), 1u);
		GroupRoom &tables = state.Groups->Tables;
		if (rows > TableCapacity) {
			tables.Give(state, TableFrom, TableCapacity);
			TableCapacity = std::bit_ceil(std::max(rows, 8u));
			TableFrom = tables.Take(state, TableCapacity);
			if (TableFrom == GroupRoom::NOWHERE) {
				TableCapacity = 0;
				return false;
			}
		}
		const auto size = uint32_t(sizeof(Table[0]));
		if (!Table.empty())
			state.Groups->Next.Pieces.push_back(
				{Table.data(), &tables, TableFrom * size, uint32_t(Table.size()) * size}
			);
		return true;
	}

	void InstanceGroupField::WriteRows(
		SDL_GPUCommandBuffer *command, SDL_GPUComputePass *pass, uint32_t first, uint32_t count
	) {
		Uniforms.Counts[3] = first;
		Uniforms.Place = {RowsFrom[Now], PointsFrom, 0, 0};
		SDL_PushGPUComputeUniformData(command, 0, &Uniforms, sizeof(Uniforms));
		SDL_DispatchGPUCompute(pass, ThreadGroups(count), 1, 1);
	}

	void InstanceGroupField::Forget() {
		Sent.clear();
		Table.clear();
		WrittenAt = WrittenBefore = 0;
		Written = {Capacity, Capacity};
	}

	bool
	InstanceGroupField::Sync(RendererAccess::Impl &state, const View &view, const InstanceGroupView &group) {
		const auto points = uint32_t(group.Count());
		if (points == 0 || !Reserve(state, points) || !ResolveMeshes(state, view, group)) return false;
		const core::Vector3 &place = group.Frame.Position;
		const glm::quat frame = group.Frame.Rotation();
		const glm::vec4 origin{place.X, place.Y, place.Z, 0.0f}, turn{frame.x, frame.y, frame.z, frame.w};
		const bool moved =
			Uniforms.Origin != origin || Uniforms.Turn != turn || Uniforms.Counts[2] != group.Seed;

		std::vector<uint32_t> blocks;
		for (uint32_t block = 0; block < group.Blocks.size(); ++block)
			if (block >= Sent.size() || Sent[block] != group.Blocks[block].Key) blocks.push_back(block);
		const bool fewer = points != Points;
		if (!moved && !fewer && !Stale && blocks.empty() && WrittenAt != 0) return true;

		constexpr auto BLOCK = uint32_t(scene::INSTANCE_BLOCK_POINTS);
		constexpr auto SIZE = uint32_t(scene::INSTANCE_POINT_BYTES);
		GroupDevice &device = *state.Groups;
		for (const uint32_t block : blocks) {
			const std::vector<scene::InstancePoint> &from = *group.Blocks[block].Points;
			device.Next.Pieces.push_back(
				{from.data(),
				 &device.Points,
				 (PointsFrom + block * BLOCK) * SIZE,
				 uint32_t(from.size()) * SIZE}
			);
		}
		// What the rows before these held, for whoever asks where a point was. Rows written
		// twice in a frame are not those of the frame before.
		bool keep = Asked && WrittenAt != 0 && WrittenAt != state.FrameCounter;
		if (keep && RowsFrom[1 - Now] == GroupRoom::NOWHERE) {
			RowsFrom[1 - Now] = device.Rows.Take(state, Capacity);
			keep = RowsFrom[1 - Now] != GroupRoom::NOWHERE;
			Written[1 - Now] = Capacity;
		}
		const bool whole = moved || fewer || Stale || WrittenAt == 0 || keep;
		if (keep) Now = 1 - Now;
		Uniforms.Origin = origin;
		Uniforms.Turn = turn;
		Uniforms.Counts[0] = points;
		Uniforms.Counts[2] = group.Seed;
		if (whole) {
			device.Next.Runs.push_back({this, 0, std::max(points, Written[Now])});
			Written[Now] = points;
		} else {
			for (size_t at = 0; at < blocks.size();) {
				size_t end = at + 1;
				while (end < blocks.size() && blocks[end] == blocks[end - 1] + 1)
					++end;
				const uint32_t first = blocks[at] * BLOCK;
				device.Next.Runs.push_back(
					{this, first, std::min(points, (blocks[end - 1] + 1) * BLOCK) - first}
				);
				at = end;
			}
		}
		Points = points;
		Sent.resize(group.Blocks.size());
		for (size_t block = 0; block < Sent.size(); ++block)
			Sent[block] = group.Blocks[block].Key;
		if (WrittenAt != state.FrameCounter) WrittenBefore = keep ? WrittenAt : 0;
		WrittenAt = state.FrameCounter;
		if (ChangedAt != 0 && ChangedAt != WrittenAt && WrittenAt - ChangedAt <= MOVES_APART)
			MovesUntil = WrittenAt + MOVES_FRAMES;
		ChangedAt = WrittenAt;
		Stale = false;
		++Edition;
		return true;
	}

	void InstanceGroupField::AppendCarriers(
		std::vector<scene::DrawInstance> &rows, std::vector<uint32_t> &kinds
	) const {
		rows.insert(rows.end(), Carriers.begin(), Carriers.end());
		kinds.insert(kinds.end(), CarrierKinds.begin(), CarrierKinds.end());
	}

	uint32_t InstanceGroupField::RowsAt(uint64_t frame) {
		Asked = true;
		if (frame == 0 || WrittenAt == 0) return GroupRoom::NOWHERE;
		if (WrittenAt <= frame) return RowsFrom[Now];
		return WrittenBefore != 0 && WrittenBefore <= frame ? RowsFrom[1 - Now] : GroupRoom::NOWHERE;
	}

	const VertexValues *
	InstanceGroupField::ValuesAt(uint32_t kind, uint64_t frame, const VertexValues &now, uint64_t drawn) {
		if (Reads.size() <= kind) Reads.resize(kind + 1);
		std::array<Read, 2> &reads = Reads[kind];
		if (reads[0].Frame != drawn) reads[1] = reads[0];
		reads[0] = {now, drawn};
		for (const Read &read : reads)
			if (read.Frame != 0 && read.Frame <= frame) return &read.Values;
		return nullptr;
	}

	void InstanceGroupField::Aim(const GroupSight &sight, uint32_t firstArgument) {
		const glm::mat4 rows = glm::transpose(sight.ViewProjection);
		Culling.Planes = {
			rows[3] + rows[0],
			rows[3] - rows[0],
			rows[3] + rows[1],
			rows[3] - rows[1],
			rows[2],
			rows[3] - rows[2]
		};
		for (glm::vec4 &plane : Culling.Planes)
			plane /= std::max(glm::length(glm::vec3(plane)), 1e-12f);
		Culling.Eye = glm::vec4(sight.From, sight.DistanceScale);
		const glm::mat4 finer = sight.Inside.value_or(glm::mat4(0.0f));
		Culling.Inside = finer;
		Culling.Sight = {
			sight.Focal,
			sight.Flat ? 1.0f : 0.0f,
			sight.Least,
			glm::length(glm::vec3{finer[0][0], finer[1][0], finer[2][0]})
		};
		Culling.Counts[0] = Points;
		Culling.Counts[2] = sight.Sides;
		Culling.Draws = {Draws(), firstArgument, TableFrom, 0};
		Culling.Lists = {
			Place.Order * GROUP_LISTS, Place.Point, RowsFrom[Now], sight.KeepsGlow ? ShowsSmall : 0
		};
	}

	void InstanceGroupField::Step(
		SDL_GPUCommandBuffer *command, SDL_GPUComputePass *pass, GroupKernel kernel, uint32_t number
	) {
		Culling.Counts[3] = number;
		SDL_PushGPUComputeUniformData(command, 0, &Culling, sizeof(Culling));
		SDL_DispatchGPUCompute(pass, kernel == GroupKernel::Cull ? ThreadGroups(Points) : 1, 1, 1);
	}

	// --- The renderer's own -----------------------------------------------------

	namespace {
		bool LoadGroupKernels(RendererAccess::Impl &state, GroupDevice &device) {
			if (device.Tried) return device.Ready;
			device.Tried = device.Ready = true;
			for (size_t index = 0; index < GROUP_KERNELS.size(); ++index) {
				const GroupKernelRow &row = GROUP_KERNELS[index];
				device.Kernels[index] =
					state.LoadComputePipeline(row.Name, 0, row.Reads, 0, row.Writes, row.Threads, 1);
				if (device.Kernels[index] != nullptr) continue;
				ENGINE_WARN("instance groups: {} did not load", row.Name);
				device.Ready = false;
			}
			return device.Ready;
		}

		// A mapped buffer with all of `pieces` in it, one after the other. The caller gives back
		// one that is not the device's own.
		SDL_GPUTransferBuffer *
		Stage(RendererAccess::Impl &state, GroupDevice &device, std::span<const GroupChanges::Piece> pieces) {
			// Less than 4 GiB: the rows of as many points would not have found room.
			uint32_t bytes = 0;
			for (const GroupChanges::Piece &piece : pieces)
				bytes += piece.Bytes;
			SDL_GPUTransferBuffer *staging = device.Staging;
			if (bytes > device.StagingBytes) {
				SDL_GPUTransferBufferCreateInfo info{};
				info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
				const bool kept = bytes <= MOST_STAGING_KEPT;
				info.size = kept ? std::bit_ceil(std::max(bytes, LEAST_STAGING)) : bytes;
				staging = gpu::CreateTransferBuffer(state.Device, &info);
				if (staging == nullptr) return nullptr;
				if (kept) {
					if (device.Staging != nullptr) gpu::ReleaseTransferBuffer(state.Device, device.Staging);
					device.Staging = staging;
					device.StagingBytes = info.size;
				}
			}
			// Another one behind the same name while the device still reads the last frame's.
			auto *mapped = static_cast<std::byte *>(SDL_MapGPUTransferBuffer(state.Device, staging, true));
			if (mapped == nullptr) {
				if (staging != device.Staging) gpu::ReleaseTransferBuffer(state.Device, staging);
				return nullptr;
			}
			for (const GroupChanges::Piece &piece : pieces) {
				std::memcpy(mapped, piece.From, piece.Bytes);
				mapped += piece.Bytes;
			}
			SDL_UnmapGPUTransferBuffer(state.Device, staging);
			return staging;
		}

		void CopyPieces(
			SDL_GPUCopyPass *copy, SDL_GPUTransferBuffer *staging, std::span<const GroupChanges::Piece> pieces
		) {
			uint32_t at = 0;
			for (const GroupChanges::Piece &piece : pieces) {
				const SDL_GPUTransferBufferLocation from{staging, at};
				const SDL_GPUBufferRegion to{(*piece.To)[0], piece.At, piece.Bytes};
				gpu::UploadBuffer(copy, &from, &to, false, "instance groups");
				at += piece.Bytes;
			}
		}

		// Every group writes rows of its own, so the device waits for none of them.
		bool WriteRuns(
			SDL_GPUCommandBuffer *command, GroupDevice &device, std::span<const GroupChanges::Run> runs
		) {
			std::array<SDL_GPUStorageBufferReadWriteBinding, 2> written{};
			written[0].buffer = device.Rows[0];
			written[1].buffer = device.Rows[1];
			SDL_GPUComputePass *const pass = SDL_BeginGPUComputePass(command, nullptr, 0, written.data(), 2);
			if (pass == nullptr) return false;
			SDL_BindGPUComputePipeline(pass, device.Kernels[size_t(GroupKernel::Rows)]);
			SDL_GPUBuffer *const points = device.Points[0];
			SDL_BindGPUComputeStorageBuffers(pass, 0, &points, 1);
			for (const GroupChanges::Run &run : runs)
				run.Field->WriteRows(command, pass, run.First, run.Count);
			SDL_EndGPUComputePass(pass);
			return true;
		}

		// Sends all that `Sync` noted. False when the device refused: then none of it arrived.
		bool SendChanges(RendererAccess::Impl &state, GroupDevice &device) {
			const GroupChanges &next = device.Next;
			if (next.Pieces.empty() && next.Runs.empty()) return true;
			ENGINE_PROFILE_CAT("instance group rows", core::ProfileCategory::Render);
			ENGINE_DELTA("render.groups.rows.send");
			SDL_GPUTransferBuffer *staging = nullptr;
			if (!next.Pieces.empty()) {
				staging = Stage(state, device, next.Pieces);
				if (staging == nullptr) return false;
			}
			SDL_GPUCommandBuffer *const command = SDL_AcquireGPUCommandBuffer(state.Device);
			bool made = command != nullptr;
			SubmissionRange timing(state.Device, command, "gpu instance group rows");
			if (made && staging != nullptr) {
				SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
				made = copy != nullptr;
				if (made) {
					CopyPieces(copy, staging, next.Pieces);
					SDL_EndGPUCopyPass(copy);
				}
			}
			if (made && !next.Runs.empty()) made = WriteRuns(command, device, next.Runs);
			timing.End();
			if (command != nullptr) made = SDL_SubmitGPUCommandBuffer(command) && made;
			if (staging != nullptr && staging != device.Staging)
				gpu::ReleaseTransferBuffer(state.Device, staging);
			++device.Sends;
			return made;
		}
	}

	std::span<const scene::DrawInstance> AddGroups(
		RendererAccess::Impl &state,
		const View &view,
		std::span<const scene::DrawInstance> rows,
		size_t targetSlot,
		bool &changed
	) {
		changed = false;
		if (state.Groups == nullptr && view.Groups.empty()) return rows;
		ENGINE_PROFILE_CAT("instance groups", core::ProfileCategory::Render);
		if (state.Groups == nullptr) state.Groups = std::make_shared<GroupDevice>();
		GroupDevice &device = *state.Groups;
		device.Carriers.clear();
		device.Shown.clear();
		device.Listing = device.Draws = device.Listed = 0;
		device.FirstRow = uint32_t(rows.size());
		if (device.Targets.size() <= targetSlot) device.Targets.resize(targetSlot + 1);
		GroupDevice::Joined &joined = device.Targets[targetSlot];

		std::vector<scene::DrawInstance> carriers;
		std::vector<uint32_t> kinds;
		uint64_t signature = 0;
		const auto [world, name] = GroupWorldOf(view);
		std::vector<std::pair<InstanceGroupField *, const InstanceGroupView *>> ready;
		if (!view.Groups.empty() && LoadGroupKernels(state, device))
			for (size_t next = 0; const InstanceGroupView &group : view.Groups) {
				const auto of = [&](const auto &field) {
					return field->Source == group.Source && field->World == world && field->WorldName == name;
				};
				// A world names its groups in one order, so the next one is mostly right there.
				auto held = next < device.Fields.size() && of(device.Fields[next])
								? device.Fields.begin() + ptrdiff_t(next)
								: std::ranges::find_if(device.Fields, of);
				if (held == device.Fields.end()) {
					device.Fields.push_back(std::make_unique<InstanceGroupField>());
					held = std::prev(device.Fields.end());
					(*held)->World = world;
					(*held)->WorldName = name;
					(*held)->Source = group.Source;
				}
				next = size_t(held - device.Fields.begin()) + 1;
				InstanceGroupField &field = **held;
				field.Shown = state.FrameCounter;
				if (field.Sync(state, view, group)) ready.push_back({&field, &group});
			}
		ENGINE_DELTA_ROWS("render.groups.fields.sync", view.Groups.size(), device.Next.Runs.size());
		if (!SendChanges(state, device)) {
			for (const auto &[field, group] : ready)
				field->Forget();
			ready.clear();
		}
		device.Next.Pieces.clear();
		device.Next.Runs.clear();
		for (const auto &[field, group] : ready) {
			const size_t first = carriers.size();
			kinds.clear();
			field->AppendCarriers(carriers, kinds);
			if (carriers.size() == first) continue;
			for (const uint32_t kind : kinds)
				device.Carriers.push_back({field, kind});
			field->Place = {uint32_t(device.Shown.size()), device.Listing, device.Draws};
			device.Listing += field->Count();
			device.Draws += field->Draws();
			device.Shown.push_back(field);
			signature = scene::MixSignature(signature, group->Source.Id);
			signature = scene::MixSignature(signature, group->Revision);
			signature = scene::MixSignature(signature, field->Content());
		}
		std::erase_if(device.Fields, [&](const auto &field) {
			if (field->Shown + GROUP_IDLE_FRAMES >= state.FrameCounter) return false;
			field->Release(state);
			return true;
		});
		changed = std::exchange(joined.Signature, signature) != signature;
		if (carriers.empty()) {
			joined.Rows = {};
			joined.From = nullptr;
			return rows;
		}
		const bool same = view.InstanceRevision != 0 && rows.data() == view.Instances.data() &&
						  joined.From == rows.data() && joined.Count == rows.size() &&
						  joined.Revision == view.InstanceRevision;
		if (!same) {
			ENGINE_DELTA("render.groups.rows.join");
			joined.Rows.assign(rows.begin(), rows.end());
			joined.From = rows.data();
			joined.Count = rows.size();
			joined.Revision = rows.data() == view.Instances.data() ? view.InstanceRevision : 0;
		}
		joined.Rows.resize(rows.size());
		joined.Rows.insert(joined.Rows.end(), carriers.begin(), carriers.end());
		return joined.Rows;
	}

	void PlaceGroupSlots(RendererAccess::Impl &state, uint32_t sceneCount, uint32_t slotCount) {
		if (state.Groups == nullptr) return;
		GroupDevice &device = *state.Groups;
		device.SlotCarriers.clear();
		if (device.Carriers.empty() || device.FirstRow + device.Carriers.size() > sceneCount) return;
		const auto count = uint32_t(device.Carriers.size());
		ENGINE_DELTA_ROWS("render.groups.slots.place", count + slotCount - sceneCount, count);
		device.SlotCarriers.resize(slotCount, 0);
		for (uint32_t carrier = 0; carrier < count; ++carrier) {
			const uint32_t slot = state.SceneSlotOfSource[device.FirstRow + carrier];
			if (slot < sceneCount && state.SceneOrder[slot] == device.FirstRow + carrier)
				device.SlotCarriers[slot] = carrier + 1;
		}
		for (uint32_t slot = sceneCount; slot < slotCount; ++slot) {
			const uint32_t row = state.DrawOrder[slot - sceneCount];
			if (row >= device.FirstRow && row - device.FirstRow < count)
				device.SlotCarriers[slot] = row - device.FirstRow + 1;
		}
	}

	namespace {
		// Room for `count` things of `size` bytes in a buffer all groups share.
		bool Hold(
			RendererAccess::Impl &state,
			GroupDevice::Shared &shared,
			uint32_t count,
			uint32_t size,
			SDL_GPUBufferUsageFlags usage
		) {
			if (count <= shared.Capacity) return true;
			const uint32_t capacity = std::max(count + count / 4, 256u);
			shared.Capacity = 0;
			if (!MakeBuffer(state, shared.Buffer, capacity * size, usage)) return false;
			shared.Capacity = capacity;
			return true;
		}

		// A word of ~0 for every row there is room for. False when the device refused.
		bool HoldSkins(RendererAccess::Impl &state, GroupDevice &device) {
			const uint32_t capacity = device.Rows.Capacity();
			if (device.SkinCapacity >= capacity) return true;
			const uint32_t bytes = capacity * uint32_t(sizeof(uint32_t));
			device.SkinCapacity = 0;
			if (!MakeBuffer(state, device.Skins, bytes, SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ))
				return false;
			SDL_GPUCommandBuffer *const command = SDL_AcquireGPUCommandBuffer(state.Device);
			if (command == nullptr) return false;
			SubmissionRange timing(state.Device, command, "gpu instance group skins");
			const bool sent = SendBytes(
				state,
				command,
				bytes,
				[&](std::byte *mapped, SDL_GPUTransferBuffer *staging, SDL_GPUCopyPass *copy) {
					std::memset(mapped, 0xFF, bytes);
					const SDL_GPUTransferBufferLocation from{staging, 0};
					const SDL_GPUBufferRegion to{device.Skins, 0, bytes};
					gpu::UploadBuffer(copy, &from, &to, false, "instance groups");
				}
			);
			timing.End();
			if (!SDL_SubmitGPUCommandBuffer(command) || !sent) return false;
			device.SkinCapacity = capacity;
			return true;
		}

		// Lists every group's points for one eye. The groups write apart from each other, so all
		// of them share each of the four passes and the device waits only between those.
		void CullShown(
			RendererAccess::Impl &state, SDL_GPUCommandBuffer *command, GroupEye eye, const GroupSight &sight
		) {
			GroupDevice &device = *state.Groups;
			if (device.Shown.empty() || device.Listing == 0 || device.Draws == 0) return;
			constexpr SDL_GPUBufferUsageFlags LISTED =
				SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
			constexpr auto EYES = uint32_t(GroupEye::Count);
			GroupDevice::Shared &points = device.Lists[size_t(eye)];
			if (!Hold(state, points, device.Listing, 4, LISTED | SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ) ||
				!Hold(state, device.Counts, uint32_t(device.Shown.size()) * GROUP_LISTS, 4, LISTED) ||
				!Hold(
					state,
					device.Arguments,
					device.Draws * EYES,
					sizeof(SDL_GPUIndexedIndirectDrawCommand),
					SDL_GPU_BUFFERUSAGE_INDIRECT | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE
				) ||
				!HoldSkins(state, device))
				return;
			for (InstanceGroupField *const field : device.Shown)
				field->Aim(sight, device.ArgumentAt(eye, *field, 0));
			for (const auto &[kernel, number] :
				 {std::pair{GroupKernel::Arguments, 0u},
				  std::pair{GroupKernel::Cull, 0u},
				  std::pair{GroupKernel::Arguments, 1u},
				  std::pair{GroupKernel::Cull, 1u}}) {
				std::array<SDL_GPUStorageBufferReadWriteBinding, 2> written{};
				written[0].buffer = device.Counts.Buffer;
				const bool cull = kernel == GroupKernel::Cull;
				written[1].buffer = cull ? points.Buffer : device.Arguments.Buffer;
				SDL_GPUComputePass *const pass =
					SDL_BeginGPUComputePass(command, nullptr, 0, written.data(), 2);
				if (pass == nullptr) return;
				SDL_BindGPUComputePipeline(pass, device.Kernels[size_t(kernel)]);
				SDL_GPUBuffer *const reads[] = {cull ? device.Rows[0] : device.Tables[0], device.Rows[1]};
				SDL_BindGPUComputeStorageBuffers(pass, 0, reads, cull ? 2 : 1);
				for (InstanceGroupField *const field : device.Shown)
					field->Step(command, pass, kernel, number);
				SDL_EndGPUComputePass(pass);
			}
			device.Listed |= 1u << uint32_t(eye);
		}
	}

	void CullGroupsForCamera(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		const glm::mat4 &viewProjection,
		const scene::Viewer &viewer
	) {
		if (state.Groups == nullptr) return;
		const scene::Viewer afar = viewer.Afar();
		GroupSight sight;
		sight.ViewProjection = viewProjection;
		sight.Sides = 6;
		sight.From = {afar.Position.X, afar.Position.Y, afar.Position.Z};
		sight.DistanceScale = afar.DistanceScale();
		// With parallel rays a metre covers the same everywhere.
		sight.Flat = viewer.Back > 0.0f;
		sight.Focal = sight.Flat ? state.FocalPixels / viewer.Back : state.FocalPixels;
		state.Groups->Camera = sight;
		state.Groups->SceneEye = GroupEye::All;
		// As small as a part may look, see `graph::SmallestSeen`.
		sight.Least = graph::SMALLEST_PIXELS;
		sight.KeepsGlow = true;
		CullShown(state, command, GroupEye::Camera, sight);
		// For pictures from elsewhere, which may stand beside a point.
		sight.Sides = 0;
		sight.Least = 0.0f;
		CullShown(state, command, GroupEye::All, sight);
	}

	void CullGroupsForMap(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		GroupEye eye,
		const glm::mat4 &light,
		uint32_t texels,
		float least,
		const std::optional<glm::mat4> &inside
	) {
		if (state.Groups == nullptr) return;
		GroupSight sight = state.Groups->Camera;
		sight.ViewProjection = light;
		// What lies before the near end or past the far one still casts.
		sight.Sides = 4;
		sight.Flat = true;
		sight.Focal = 0.5f * float(texels) * glm::length(glm::vec3{light[0][0], light[1][0], light[2][0]});
		sight.Least = least;
		sight.Inside = inside;
		CullShown(state, command, eye, sight);
	}

	void
	CullGroupsForLamp(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command, const glm::mat4 &face) {
		if (state.Groups == nullptr) return;
		GroupSight sight = state.Groups->Camera;
		sight.ViewProjection = face;
		sight.Sides = 4;
		CullShown(state, command, GroupEye::Lamp, sight);
	}

	std::vector<uint32_t> ReadInstanceGroupRows(Renderer &renderer, ecs::Entity group) {
		RendererAccess::RequireOwningThread(renderer, "ReadInstanceGroupRows");
		const auto &State = RendererAccess::State(renderer);
		if (State == nullptr || State->Groups == nullptr) return {};
		const auto held = std::ranges::find_if(State->Groups->Fields, [&](const auto &field) {
			return field->Source == group;
		});
		if (held == State->Groups->Fields.end() || (*held)->Count() == 0) return {};
		SDL_GPUTransferBufferCreateInfo info{};
		info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
		info.size = (*held)->Count() * uint32_t(sizeof(GpuInstance));
		SDL_GPUTransferBuffer *const readback = gpu::CreateTransferBuffer(State->Device, &info);
		SDL_GPUCommandBuffer *const command =
			readback != nullptr ? SDL_AcquireGPUCommandBuffer(State->Device) : nullptr;
		std::vector<uint32_t> words;
		if (command != nullptr) {
			SubmissionRange timing(State->Device, command, "gpu instance group readback");
			SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
			const SDL_GPUBufferRegion from{
				State->Groups->Rows[0], (*held)->FirstRow() * uint32_t(sizeof(GpuInstance)), info.size
			};
			const SDL_GPUTransferBufferLocation to{readback, 0};
			gpu::DownloadBuffer(copy, &from, &to, "instance group rows");
			SDL_EndGPUCopyPass(copy);
			timing.End();
			SDL_GPUFence *const fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
			if (fence != nullptr &&
				gpu::WaitForFences(State->Device, true, &fence, 1, "instance group rows")) {
				if (const void *const mapped = SDL_MapGPUTransferBuffer(State->Device, readback, false)) {
					words.resize(info.size / sizeof(uint32_t));
					std::memcpy(words.data(), mapped, info.size);
					SDL_UnmapGPUTransferBuffer(State->Device, readback);
				}
			}
			if (fence != nullptr) SDL_ReleaseGPUFence(State->Device, fence);
		}
		if (readback != nullptr) gpu::ReleaseTransferBuffer(State->Device, readback);
		return words;
	}

	void ForgetGroups(RendererAccess::Impl &state, uint64_t world, core::Name name) {
		if (state.Groups == nullptr) return;
		std::erase_if(state.Groups->Fields, [&](const auto &field) {
			if (field->World != world || field->WorldName != name) return false;
			field->Release(state);
			return true;
		});
		// They may have been among those.
		state.Groups->Shown.clear();
		state.Groups->Carriers.clear();
		state.Groups->SlotCarriers.clear();
	}

	void ReleaseGroups(RendererAccess::Impl &state) {
		if (state.Groups == nullptr) return;
		for (const auto &field : state.Groups->Fields)
			field->Release(state);
		const auto drop = [&](SDL_GPUBuffer *buffer) {
			if (buffer != nullptr) gpu::ReleaseBuffer(state.Device, buffer);
		};
		for (const GroupDevice::Shared &points : state.Groups->Lists)
			drop(points.Buffer);
		for (SDL_GPUBuffer *const buffer :
			 {state.Groups->Skins, state.Groups->Counts.Buffer, state.Groups->Arguments.Buffer})
			drop(buffer);
		if (state.Groups->Staging != nullptr) gpu::ReleaseTransferBuffer(state.Device, state.Groups->Staging);
		for (SDL_GPUComputePipeline *const pipeline : state.Groups->Kernels)
			if (pipeline != nullptr) SDL_ReleaseGPUComputePipeline(state.Device, pipeline);
		state.Groups.reset();
	}
}
