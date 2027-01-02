// Drawing device bodies from the buffers that simulate them.
//
// A shape's bodies join a view as one row, a carrier, so every pass that walks
// the draw list reaches them: the geometry pass, shadows, mirrors and captures.
// Where a pass would draw the carrier, `DrawSlots` draws the shape's bodies
// instead, from instance rows the device wrote and counts the device found.

#include "BodyField.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "diagnostics/SubmissionTimings.hpp"
#include "presentation/InstancePacking.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/render/View.hpp>

#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <string>
#include <utility>

namespace engine::render {
	namespace {
		// Where a body loses its detail, in its own radii from the eye.
		constexpr float BODY_DETAIL_RADII = 40.0f;
		// The steps of the field's box a carrier's box is rounded out to. Coarse,
		// so a heap that shifts a little keeps its carriers.
		constexpr uint32_t CARRIER_STEPS = 16;

		const core::Name &BodyMeshOwner() {
			static const core::Name owner("engine/device-bodies");
			return owner;
		}

		void PutVertex(assets::MeshData &mesh, const glm::vec3 &at, const glm::vec3 &normal, glm::vec2 uv) {
			assets::MeshVertex vertex{};
			for (int axis = 0; axis < 3; ++axis) {
				vertex.Position[axis] = at[axis];
				vertex.Normal[axis] = normal[axis];
			}
			vertex.TexCoord[0] = uv.x;
			vertex.TexCoord[1] = uv.y;
			mesh.Vertices.push_back(vertex);
		}

		// A ball drawn out along Y by `segment` each way.
		assets::MeshData RoundMesh(float radius, float segment, uint32_t slices, uint32_t stacks) {
			assets::MeshData mesh;
			// The rim is doubled where there is a segment to span.
			std::vector<std::pair<float, float>> rings;
			for (uint32_t stack = 0; stack <= stacks; ++stack) {
				const float angle = glm::pi<float>() * float(stack) / float(stacks);
				const bool rim = stack * 2 == stacks;
				if (!rim || segment <= 0.0f) {
					rings.emplace_back(angle, stack * 2 <= stacks ? segment : -segment);
					continue;
				}
				rings.emplace_back(angle, segment);
				rings.emplace_back(angle, -segment);
			}
			for (size_t ring = 0; ring < rings.size(); ++ring) {
				const auto [down, shift] = rings[ring];
				for (uint32_t slice = 0; slice <= slices; ++slice) {
					const float round = 2.0f * glm::pi<float>() * float(slice) / float(slices);
					const glm::vec3 normal(
						std::sin(down) * std::cos(round), std::cos(down), -std::sin(down) * std::sin(round)
					);
					PutVertex(
						mesh,
						normal * radius + glm::vec3(0.0f, shift, 0.0f),
						normal,
						{float(slice) / float(slices), float(ring) / float(rings.size() - 1)}
					);
				}
			}
			const uint32_t row = slices + 1;
			for (uint32_t ring = 0; ring + 1 < rings.size(); ++ring) {
				for (uint32_t slice = 0; slice < slices; ++slice) {
					const uint32_t a = ring * row + slice, b = a + row;
					if (ring > 0) mesh.Indices.insert(mesh.Indices.end(), {a, b, a + 1});
					if (ring + 2 < rings.size()) mesh.Indices.insert(mesh.Indices.end(), {a + 1, b, b + 1});
				}
			}
			return mesh;
		}

		// A hull's faces, each with its own corners so it shades flat.
		assets::MeshData HullMesh(const BodyShapeRow &shape) {
			assets::MeshData mesh;
			for (uint32_t face = 0; face < shape.FaceCount; ++face) {
				const uint32_t first = shape.Faces[face] & 0xFFFFu, count = shape.Faces[face] >> 16;
				const glm::vec3 normal(shape.Planes[face]);
				const glm::vec3 across = glm::normalize(
					std::abs(normal.y) < 0.9f ? glm::cross(glm::vec3(0.0f, 1.0f, 0.0f), normal)
											  : glm::cross(glm::vec3(1.0f, 0.0f, 0.0f), normal)
				);
				const glm::vec3 up = glm::cross(normal, across);
				const uint32_t base = uint32_t(mesh.Vertices.size());
				for (uint32_t corner = 0; corner < count; ++corner) {
					const uint32_t at = first + corner;
					const glm::vec3 point(shape.Points[shape.Loops[at / 4] >> (at % 4 * 8) & 0xFFu]);
					PutVertex(
						mesh, point, normal, {glm::dot(point, across) + 0.5f, 0.5f - glm::dot(point, up)}
					);
					if (corner >= 2)
						mesh.Indices.insert(mesh.Indices.end(), {base, base + corner - 1, base + corner});
				}
			}
			return mesh;
		}

		assets::MeshData BodyMesh(const BodyShapeRow &shape, uint32_t level) {
			const auto kind = scene::GpuBodyShapeKind(shape.Kind);
			const bool round =
				kind == scene::GpuBodyShapeKind::Sphere || kind == scene::GpuBodyShapeKind::Capsule;
			assets::MeshData mesh = !round		 ? HullMesh(shape)
									: level == 0 ? RoundMesh(shape.Size.x, shape.Size.y, 24, 16)
												 : RoundMesh(shape.Size.x, shape.Size.y, 10, 6);
			core::Vector3 low{1e9f, 1e9f, 1e9f}, high{-1e9f, -1e9f, -1e9f};
			for (const assets::MeshVertex &vertex : mesh.Vertices) {
				const core::Vector3 at{vertex.Position[0], vertex.Position[1], vertex.Position[2]};
				low = {std::min(low.X, at.X), std::min(low.Y, at.Y), std::min(low.Z, at.Z)};
				high = {std::max(high.X, at.X), std::max(high.Y, at.Y), std::max(high.Z, at.Z)};
			}
			mesh.Minimum = low;
			mesh.Maximum = high;
			return mesh;
		}

		bool SameFrame(const core::CFrame &a, const core::CFrame &b) {
			return a.Position == b.Position && a.Rotation() == b.Rotation();
		}

		uint64_t CarrierSignature(std::span<const scene::DrawInstance> carriers) {
			uint64_t signature = 0;
			for (const scene::DrawInstance &row : carriers) {
				const glm::quat turn = row.Frame.Rotation();
				for (const float value :
					 {row.Frame.Position.X,
					  row.Frame.Position.Y,
					  row.Frame.Position.Z,
					  turn.x,
					  turn.y,
					  turn.z,
					  turn.w,
					  row.HalfExtent.X,
					  row.HalfExtent.Y,
					  row.HalfExtent.Z})
					signature = scene::MixSignature(signature, std::bit_cast<uint32_t>(value));
				signature = scene::MixSignature(signature, row.Mesh.Id());
				signature = scene::MixSignature(signature, row.Source * 2 + row.CastShadow);
			}
			return signature;
		}

		GpuBodyWorld BodyWorldOf(const View &view) {
			if (view.ParticleWorldName.IsValid()) return {view.ParticleWorld, view.ParticleWorldName};
			return {view.World, view.WorldName};
		}
	}

	void BodyField::DropMeshes(RendererAccess::Impl &state) {
		for (auto &levels : Meshes)
			for (core::Name &mesh : levels)
				if (mesh.IsValid()) state.Meshes.Drop(std::exchange(mesh, {}), BodyMeshOwner());
		MeshesDirty = true;
	}

	bool BodyField::BuildMeshes(RendererAccess::Impl &state) {
		if (!MeshesDirty) return true;
		DropMeshes(state);
		static uint64_t made = 0;
		const std::string stem = "engine/device-bodies/" + std::to_string(made++) + "/";
		for (uint32_t shape = 0; shape < Rows.size(); ++shape) {
			if (Rows[shape].Kind == 0) continue;
			for (uint32_t level = 0; level < BODY_DRAW_LEVELS; ++level) {
				const core::Name name(stem + std::to_string(shape) + "/" + std::to_string(level));
				if (!state.Meshes.Add(name, BodyMesh(Rows[shape], level), BodyMeshOwner())) {
					ENGINE_WARN("device bodies: no room for the mesh of shape {}", shape);
					DropMeshes(state);
					return false;
				}
				Meshes[shape][level] = name;
			}
		}
		MeshesDirty = false;
		return true;
	}

	const MeshEntry &
	BodyField::DrawMesh(const RendererAccess::Impl &state, uint32_t shape, uint32_t level) const {
		return state.Meshes.Resolve(Meshes[shape][level], BodyMeshOwner());
	}

	void BodyField::AppendCarriers(
		RendererAccess::Impl &state, ecs::Entity source, std::vector<scene::DrawInstance> &rows
	) {
		if (Buffers[States] == nullptr || Fresh) return;
		const bool told = Last.Steps > Disturbed;
		if ((told && Last.Alive == 0) || !BuildMeshes(state)) return;
		float radius = 0.0f;
		for (const BodyShapeRow &row : Rows)
			if (row.Kind != 0) radius = std::max(radius, row.Size.w);
		glm::vec3 low(-1.0f), high(1.0f);
		if (told) {
			// The report is some frames old, so a step more than it says.
			const auto step = [](uint32_t share, bool up) {
				const int at = int(share * CARRIER_STEPS / 65536u) + (up ? 2 : -1);
				return std::clamp(float(at) / float(CARRIER_STEPS), 0.0f, 1.0f) * 2.0f - 1.0f;
			};
			for (int axis = 0; axis < 3; ++axis) {
				low[axis] = step(Bounds[axis], false);
				high[axis] = step(Bounds[axis + 3], true);
			}
		}
		const glm::vec3 half(HalfExtent.X, HalfExtent.Y, HalfExtent.Z);
		const glm::vec3 centre = (low + high) * 0.5f * half, extent = (high - low) * 0.5f * half + radius;
		for (uint32_t shape = 0; shape < Rows.size(); ++shape) {
			if (Rows[shape].Kind == 0) continue;
			scene::DrawInstance carrier;
			carrier.Frame = Frame * core::CFrame(core::Vector3(centre.x, centre.y, centre.z));
			carrier.HalfExtent = {extent.x, extent.y, extent.z};
			carrier.Mesh = Meshes[shape][0];
			carrier.CastShadow = Definition.CastShadow;
			carrier.Source = source.Id;
			// Keeps the rows apart from each other and from the field's own.
			carrier.Variant = BodyDevice::CARRIER << 8 | (shape + 1);
			rows.push_back(carrier);
		}
	}

	bool BodyField::Pose(RendererAccess::Impl &state, std::span<SDL_GPUComputePipeline *const> kernels) {
		if (Buffers[States] == nullptr || Fresh) return false;
		const float share = AtRest() ? 1.0f : std::clamp(Owed / GPU_BODY_STEP_SECONDS, 0.0f, 1.0f);
		if (PosedSteps != 0 && PosedSteps == Steps && PosedShare == share && SameFrame(PosedFrame, Frame))
			return true;
		if (Buffers[InstanceRows] == nullptr && !CreateBuffers(state, InstanceRows, DRAW_BUFFERS_END))
			return false;
		if (KeepsBefore && Buffers[InstanceRowsBefore] == nullptr &&
			!CreateBuffers(state, InstanceRowsBefore, InstanceRowsBefore + 1))
			return false;
		SDL_GPUCommandBuffer *const command = SDL_AcquireGPUCommandBuffer(state.Device);
		if (command == nullptr) return false;
		SubmissionRange timing(state.Device, command, "gpu body poses");
		if (KeepsBefore) std::swap(Buffers[InstanceRows], Buffers[InstanceRowsBefore]);
		Recording recording{command, kernels, {}};
		BodyUniforms &uniforms = recording.Uniforms;
		uniforms.Limits = {Capacity, MostActive, MostContacts, MostPairs};
		uniforms.Step = {uint32_t(Steps), 0, 0, Full ? BODY_FULL_STATE : 0};
		uniforms.Half = glm::vec4(HalfExtent.X, HalfExtent.Y, HalfExtent.Z, GPU_BODY_STEP_SECONDS);
		uniforms.Origin = glm::vec4(Frame.Position.X, Frame.Position.Y, Frame.Position.Z, 0.0f);
		const glm::quat turn = Frame.Rotation();
		uniforms.Turn = {turn.x, turn.y, turn.z, turn.w};
		uniforms.Extra[0] = {
			share, std::bit_cast<float>(PackAppearance(scene::AlphaMode::Opaque, 0.5f)), 0.0f, 0.0f
		};
		for (size_t at = 0; at < Arrivals.size(); ++at) {
			glm::vec4 &ranges = uniforms.Extra[1 + at / 2];
			ranges[at % 2 * 2] = std::bit_cast<float>(Arrivals[at].first);
			ranges[at % 2 * 2 + 1] = std::bit_cast<float>(Arrivals[at].second);
		}
		Run(recording,
			BodyKernel::Pose,
			{Shapes, States, Now(ActiveOf), Bodies},
			{InstanceRows},
			(Capacity + 63) / 64);
		timing.End();
		if (!SDL_SubmitGPUCommandBuffer(command)) {
			PosedAt = PosedBefore = 0;
			return false;
		}
		PosedSteps = Steps;
		PosedShare = share;
		PosedFrame = Frame;
		PosedBefore = KeepsBefore ? PosedAt : 0;
		PosedAt = state.FrameCounter;
		Arrivals.clear();
		return true;
	}

	SDL_GPUBuffer *BodyField::DrawRowsAt(uint64_t frame) {
		KeepsBefore = true;
		if (frame == 0 || PosedAt <= frame || PosedBefore == 0 || PosedBefore > frame) return nullptr;
		return Buffers[InstanceRowsBefore];
	}

	void BodyField::Cull(
		RendererAccess::Impl &state,
		std::span<SDL_GPUComputePipeline *const> kernels,
		SDL_GPUCommandBuffer *command,
		const glm::mat4 &viewProjection,
		const scene::Viewer &viewer
	) {
		if (Buffers[InstanceRows] == nullptr || MeshesDirty) return;
		BodyDrawUniforms uniforms;
		const glm::mat4 rows = glm::transpose(viewProjection);
		uniforms.Planes = {
			rows[3] + rows[0],
			rows[3] - rows[0],
			rows[3] + rows[1],
			rows[3] - rows[1],
			rows[2],
			rows[3] - rows[2]
		};
		for (glm::vec4 &plane : uniforms.Planes)
			plane /= std::max(glm::length(glm::vec3(plane)), 1e-12f);
		const scene::Viewer afar = viewer.Afar();
		uniforms.Eye = {
			afar.Position.X, afar.Position.Y, afar.Position.Z, BODY_DETAIL_RADII / afar.DistanceScale()
		};
		uniforms.Counts = {Capacity, 0, 0, 0};
		for (uint32_t shape = 0; shape < Rows.size(); ++shape) {
			if (Rows[shape].Kind == 0) continue;
			uniforms.Radii[shape / 4][shape % 4] = Rows[shape].Size.w;
			for (uint32_t level = 0; level < BODY_DRAW_LEVELS; ++level) {
				const MeshRange &whole = DrawMesh(state, shape, level).Whole;
				uniforms.Meshes[shape * BODY_DRAW_LEVELS + level] = {
					whole.IndexCount, whole.FirstIndex, std::bit_cast<uint32_t>(whole.VertexOffset), 0
				};
			}
		}
		const auto run = [&](BodyKernel kernel, uint32_t pass, uint32_t groups) {
			uniforms.Counts[1] = pass;
			const bool cull = kernel == BodyKernel::Cull;
			std::array<SDL_GPUStorageBufferReadWriteBinding, 2> written{};
			written[0].buffer = Buffers[DrawLists];
			written[1].buffer = Buffers[cull ? DrawSlots : DrawCommands];
			SDL_GPUComputePass *const compute =
				SDL_BeginGPUComputePass(command, nullptr, 0, written.data(), 2);
			SDL_BindGPUComputePipeline(compute, kernels[size_t(kernel)]);
			if (cull) SDL_BindGPUComputeStorageBuffers(compute, 0, &Buffers[InstanceRows], 1);
			SDL_PushGPUComputeUniformData(command, 0, &uniforms, sizeof(uniforms));
			SDL_DispatchGPUCompute(compute, groups, 1, 1);
			SDL_EndGPUComputePass(compute);
		};
		const uint32_t groups = (Capacity + 63) / 64;
		run(BodyKernel::DrawArguments, 0, 1);
		run(BodyKernel::Cull, 0, groups);
		run(BodyKernel::DrawArguments, 1, 1);
		run(BodyKernel::Cull, 1, groups);
	}

	// --- The renderer's own ---------------------------------------------------

	std::span<const scene::DrawInstance> AddBodies(
		RendererAccess::Impl &state,
		const View &view,
		std::span<const scene::DrawInstance> rows,
		size_t targetSlot,
		bool &changed,
		uint64_t &revision,
		WrittenRows &written
	) {
		changed = false;
		if (state.Bodies == nullptr && view.Bodies.empty()) return rows;
		ENGINE_PROFILE_CAT("device body rows", core::ProfileCategory::Render);
		const GpuBodyWorld world = BodyWorldOf(view);
		StepBodies(state, world, view.Bodies, view.ParticleDelta, true, view.BodyObstacles);
		if (state.Bodies == nullptr) return rows;
		BodyDevice &device = *state.Bodies;
		device.Carriers.clear();
		device.Rows.clear();
		for (const BodyDevice::Held &held : device.Fields) {
			if (!(held.World == world)) continue;
			const size_t first = device.Rows.size();
			held.Field->AppendCarriers(state, held.Source, device.Rows);
			if (device.Rows.size() == first) continue;
			if (!held.Field->Pose(state, device.Kernels)) {
				device.Rows.resize(first);
				continue;
			}
			for (size_t row = first; row < device.Rows.size(); ++row)
				device.Carriers.push_back({held.Field.get(), uint32_t(device.Rows[row].Variant & 0xFF) - 1});
		}
		const uint64_t signature = CarrierSignature(device.Rows);
		if (device.Targets.size() <= targetSlot) device.Targets.resize(targetSlot + 1);
		BodyDevice::Target &target = device.Targets[targetSlot];
		changed = std::exchange(target.Carriers, signature) != signature;
		if (device.Rows.empty()) {
			target.Rows.Clear();
			return rows;
		}
		return target.Rows.Join(rows, device.Rows, revision, written);
	}

	void PlaceBodySlots(RendererAccess::Impl &state, uint32_t sceneCount, uint32_t slotCount) {
		if (state.Bodies == nullptr) return;
		BodyDevice &device = *state.Bodies;
		device.SlotCarriers.clear();
		if (device.Carriers.empty() || device.Carriers.size() > sceneCount) return;
		device.SlotCarriers.resize(slotCount, 0);
		const uint32_t first = sceneCount - uint32_t(device.Carriers.size());
		ENGINE_DELTA_ROWS(
			"render.bodies.slots.place",
			device.Carriers.size() + slotCount - sceneCount,
			device.Carriers.size()
		);
		const auto place = [&](uint32_t slot, uint32_t row) {
			const BodyDevice::Carrier &carrier = device.Carriers[row - first];
			device.SlotCarriers[slot] = uint8_t(row - first + 1);
			const MeshEntry *const mesh = &carrier.Field->DrawMesh(state, carrier.Shape, 0);
			if (std::exchange(state.SlotMesh[slot], mesh) != mesh && slot < state.SlotJoins.size())
				state.ForgetSlotJoins(slot);
		};
		for (uint32_t row = first; row < sceneCount; ++row)
			if (const uint32_t slot = state.SceneSlotOfSource[row];
				slot < sceneCount && state.SceneOrder[slot] == row)
				place(slot, row);
		for (uint32_t slot = sceneCount; slot < slotCount; ++slot)
			if (const uint32_t row = state.DrawOrder[slot - sceneCount]; row >= first) place(slot, row);
	}

	void CullBodies(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		const glm::mat4 &viewProjection,
		const scene::Viewer &viewer
	) {
		if (state.Bodies == nullptr) return;
		const BodyField *last = nullptr;
		for (const BodyDevice::Carrier &carrier : state.Bodies->Carriers) {
			if (carrier.Field == last) continue;
			last = carrier.Field;
			carrier.Field->Cull(state, state.Bodies->Kernels, command, viewProjection, viewer);
		}
	}

	uint64_t BodyMotionSignature(const RendererAccess::Impl &state, double seconds) {
		if (state.Bodies == nullptr) return 0;
		for (const BodyDevice::Held &held : state.Bodies->Fields)
			if (!held.Field->AtRest()) return std::bit_cast<uint64_t>(seconds) | 1;
		return 0;
	}
}
