// Picks the casters of the sun's maps. See `SunCasters.hpp`.

#include "SunCasters.hpp"

#include "ContentHash.hpp"
#include "SceneDepth.hpp"
#include "bodies/BodyField.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "groups/InstanceGroups.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/graph/Shadow.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/View.hpp>
#include <engine/scene/content/TileSets.hpp>

#include <algorithm>
#include <cstring>
#include <utility>

namespace engine::render {
	SunCasters::~SunCasters() {
		if (Buffer != nullptr) gpu::ReleaseBuffer(Device, Buffer);
		if (Transfer != nullptr) gpu::ReleaseTransferBuffer(Device, Transfer);
	}

	SunPlace SunCasters::PlaceFar(size_t slot, const Scene &scene, const SunPlace &here, bool whole) {
		if (Places.size() <= slot) Places.resize(slot + 1);
		Placed &last = Places[slot];
		const bool waits = !whole && last.Of == scene && here.StepsFrom(last.Middle) &&
						   here.IsBeside(last.Far) && last.Waited < FAR_WAITS;
		last = {scene, here, waits ? last.Far : here, waits ? last.Waited + 1 : 0, waits};
		return last.Far;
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

	bool SunCasters::LoadPipeline(RendererAccess::Impl &state) {
		if (std::exchange(PipelineTried, true)) return Pipeline != nullptr;
		SDL_GPUShader *const vertex =
			state.LoadShader("coarse-caster.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1, 4);
		SDL_GPUShader *const fragment =
			state.LoadShader("coarse-caster.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 0, 0);
		if (vertex != nullptr && fragment != nullptr) {
			SDL_GPUGraphicsPipelineCreateInfo info = state.VariantShadowInfo;
			info.vertex_shader = vertex;
			info.fragment_shader = fragment;
			SDL_GPUVertexBufferDescription corners{};
			corners.pitch = sizeof(glm::vec3);
			corners.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
			const SDL_GPUVertexAttribute position{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 0};
			info.vertex_input_state = {&corners, 1, &position, 1};
			// Corners merged in a grid keep no winding.
			info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			Pipeline = state.Graphics.Create(info);
		}
		state.Graphics.ReleaseShader(vertex);
		state.Graphics.ReleaseShader(fragment);
		if (Pipeline == nullptr) ENGINE_WARN("sun casters: heavy meshes cast themselves: {}", SDL_GetError());
		return Pipeline != nullptr;
	}

	bool SunCasters::Wipes(RendererAccess::Impl &state) {
		if (std::exchange(EmptyTried, true)) return Empty != nullptr;
		SDL_GPUShader *const vertex = state.LoadShader("overlay.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 0);
		SDL_GPUShader *const fragment =
			state.LoadShader("coarse-caster.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 0, 0);
		if (vertex != nullptr && fragment != nullptr) {
			SDL_GPUGraphicsPipelineCreateInfo info = state.VariantShadowInfo;
			info.vertex_shader = vertex;
			info.fragment_shader = fragment;
			info.vertex_input_state = {};
			info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_ALWAYS;
			Empty = state.Graphics.Create(info);
		}
		state.Graphics.ReleaseShader(vertex);
		state.Graphics.ReleaseShader(fragment);
		if (Empty == nullptr) ENGINE_WARN("sun casters: the wide maps go together: {}", SDL_GetError());
		return Empty != nullptr;
	}

	bool SunCasters::Wipe(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		SDL_GPUTexture *texture,
		SDL_GPUTextureFormat format,
		const AtlasQuadrant &place
	) {
		SDL_GPUDepthStencilTargetInfo target{};
		target.texture = texture;
		target.load_op = SDL_GPU_LOADOP_LOAD;
		target.store_op = SDL_GPU_STOREOP_STORE;
		target.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
		target.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
		SDL_GPURenderPass *const pass = SDL_BeginGPURenderPass(command, nullptr, 0, &target);
		if (pass == nullptr) return false;
		// A triangle over all of it. This viewport puts every depth at the empty one.
		const SDL_GPUViewport viewport{
			place.X, place.Y, place.Width, place.Height, OwnDepth::EMPTY, OwnDepth::EMPTY
		};
		const SDL_Rect scissor{int(place.X), int(place.Y), int(place.Width), int(place.Height)};
		SDL_SetGPUViewport(pass, &viewport);
		SDL_SetGPUScissor(pass, &scissor);
		state.Graphics.Bind(pass, Empty, PackDepthFormat(format));
		SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
		SDL_EndGPURenderPass(pass);
		return true;
	}

	uint64_t SunCasters::ContentOf(RendererAccess::Impl &state, uint32_t slot, uint32_t resident) {
		const MeshEntry *const mesh = state.SlotMesh[slot];
		const std::vector<uint32_t> &skins = state.SlotAt(state.ActiveSlot).SkinOffsets;
		// Bones and deformers move it on the device. A part with levels casts its finest mesh, for
		// the maps are drawn before the camera picks one; in a pipeline that picks first it may
		// be another in every frame.
		if (mesh == nullptr || state.LevelsAt(slot) != nullptr ||
			(resident < skins.size() && skins[resident] != UINT32_MAX))
			return 0;
		if (const core::Name shader = state.SlotShader[slot]; shader.IsValid()) {
			const auto variant =
				state.ShaderVariants.find(state.ShaderVariantKey(shader, state.SlotShaderOwner[slot]));
			// One that leaves its vertices alone may still slide what cuts its holes.
			if (variant != state.ShaderVariants.end() &&
				(variant->second.Deformed() ||
				 (variant->second.Outlines && state.SlotShadowDetail[slot] != 0)))
				return 0;
		}
		const GpuInstance &row = state.ActiveInstanceWorld->Instances.Row(resident);
		ContentHash content;
		content.AddRow(row.Position)
			.AddRow(row.Rotation)
			.AddRow(row.Scale)
			.Add(mesh->Revision)
			.Add(state.SlotTwoSided[slot] ? 1 : 0);
		if (state.SlotShadowDetail[slot] == 0) return content.Value();

		// One with holes, which its texture and its alpha cut.
		content.AddRow(row);
		const auto textured = [&](const core::Name &name) {
			if (!name.IsValid()) return true;
			if (scene::IsTileSet(name.Text())) return false;
			const core::Name owner = state.TextureContentOwnerWithFallback(
				name,
				state.SlotContentOwner[slot],
				state.SlotImageGraphWorld[slot],
				state.SlotImageGraphFallbackWorld[slot]
			);
			const FlipbookCell cell = state.Textures.CellOf(name, state.AnimationSeconds, owner);
			content.Add(state.Textures.FindWorn(name, owner))
				.Add(state.Textures.RevisionOf(name, owner))
				.Add(state.AwaitingTexture(name, owner) ? 1 : 0)
				.AddRow(cell.Scale)
				.AddRow(cell.OffsetU)
				.AddRow(cell.OffsetV);
			return true;
		};
		if (state.SlotTexture[slot].IsValid()) return textured(state.SlotTexture[slot]) ? content.Value() : 0;
		for (const core::Name &name : mesh->Textures)
			if (!textured(name)) return 0;
		return content.Value();
	}

	bool SunCasters::Record(
		RendererAccess::Impl &state,
		const View &view,
		SDL_GPUCommandBuffer *command,
		const Slots &slots,
		const Maps &maps
	) {
		ENGINE_PROFILE_CAT("pick sun casters", core::ProfileCategory::Render);
		Device = state.Device;
		Contents = {};
		Told = maps;
		const std::vector<uint32_t> &residents = state.SlotAt(state.ActiveSlot).InstanceIndices;
		const uint32_t end = slots.Surface > 0 ? slots.SurfaceFirst + slots.Surface : slots.Reflected;
		if (end == 0 || end > state.SceneOrder.size() || end > residents.size() ||
			end > state.SlotLod.size() || end > state.SlotBox.size())
			return false;

		constexpr size_t MAPS = size_t(SunMap::Count), LEVELS = CasterShapes::CELLS.size();
		PartImpostors *const parts = state.PartImpostorDraws.get();
		const bool looks = parts != nullptr && parts->HasAtlas();
		std::array<graph::ShadowCasterTest, MAPS> tests{
			graph::ShadowCasterTest(maps[0].Light, maps[0].Texels, maps[0].Least),
			graph::ShadowCasterTest(maps[1].Light, maps[1].Texels, maps[1].Least),
			graph::ShadowCasterTest(maps[2].Light, maps[2].Texels, maps[2].Least),
			graph::ShadowCasterTest(maps[3].Light, maps[3].Texels, maps[3].Least),
		};
		// Texels of each map one metre covers, or nought where every mesh casts itself.
		std::array<float, MAPS> focal{};
		uint8_t every = 0;
		for (size_t map = 0; map < MAPS; ++map) {
			if (maps[map].Texels == 0) continue;
			every |= uint8_t(1u << map);
			const glm::mat4 &light = maps[map].Light;
			if (maps[map].Least > 0.0f)
				focal[map] = 0.5f * float(maps[map].Texels) *
							 core::Vector3{light[0][0], light[1][0], light[2][0]}.Magnitude();
		}
		const bool simple = std::ranges::any_of(focal, [](float texels) { return texels > 0.0f; });
		const uint8_t wide = every & uint8_t(~(1u << size_t(SunMap::Near)));
		const bool copies = simple && LoadPipeline(state);
		if (copies) Copies.Update(state, command);

		// Whether a map answers for all round a thing, with a shadow some four times as long as
		// it is high. The next one shows only past the edge of that map.
		struct Holder {
			glm::mat4 Light;
			float Scale;
			explicit Holder(const glm::mat4 &light)
				: Light(light), Scale(core::Vector3{light[0][0], light[1][0], light[2][0]}.Magnitude()) {}
			bool Holds(const core::Vector3 &place, float radius) const {
				const glm::vec4 at = Light * glm::vec4(place.X, place.Y, place.Z, 1.0f);
				return std::max({std::abs(at.x), std::abs(at.y), std::abs(2.0f * at.z - 1.0f)}) +
						   8.0f * radius * Scale <
					   0.8f;
			}
		};
		const Holder close(maps[size_t(SunMap::Near)].Light);
		std::array<std::optional<Holder>, MAPS> inside;
		for (size_t map = 0; map < MAPS; ++map)
			if (maps[map].Texels != 0 && maps[map].Inside) inside[map].emplace(*maps[map].Inside);

		const auto pick = [&](Pick &picked) {
			const uint32_t slot = picked.Slot, row = state.SceneOrder[slot];
			// A device body slot stands for bodies its row does not bound.
			if (row >= state.SceneInstances.size() ||
				(state.Bodies != nullptr && state.Bodies->CarrierAt(slot) != nullptr)) {
				picked.Mesh = every;
				picked.Changing = wide;
				return;
			}
			const GroupDevice::Carrier *const group =
				state.Groups != nullptr ? state.Groups->CarrierAt(slot) : nullptr;
			const auto &box = state.SlotBox[slot];
			uint32_t in = 0;
			for (size_t map = 0; map < MAPS; ++map)
				if ((every >> map & 1) != 0)
					in |= uint32_t(
							  tests[map].Casts(box.Frame, box.HalfExtent, box.Radius) &&
							  !(inside[map] && inside[map]->Holds(box.Frame.Position, box.Radius))
						  )
						  << map;
			picked.Mesh = uint8_t(in);
			if ((in & wide) != 0) {
				picked.Content = ContentOf(state, slot, residents[slot]);
				if (group != nullptr && picked.Content != 0)
					picked.Content = ContentHash().Add(picked.Content).Add(group->Field->Content()).Value();
				if (picked.Content == 0) {
					// Somebody who walks beside the eye would else have the middle map drawn in
					// every frame, for a shadow the near one has.
					if ((in & 1u) != 0 && close.Holds(box.Frame.Position, box.Radius)) {
						picked.Mesh = 1u;
						return;
					}
					picked.Changing = uint8_t(in) & wide;
				}
			}
			// The box of a group says nothing of how small its things are.
			if (!simple || in <= 1 || group != nullptr) return;
			const MeshEntry *const mesh = state.SlotMesh[slot];
			const bool heavy = copies && mesh != nullptr &&
							   mesh->Whole.IndexCount >= CasterShapes::HEAVY * 3 && mesh->JointCount == 0 &&
							   state.SlotShadowDetail[slot] == 0;
			const float across = 2.0f * box.Radius;
			// The finest map first: what is small enough in it is in the others.
			for (size_t map = 1; map < MAPS; ++map) {
				const uint8_t bit = uint8_t(1u << map);
				if ((picked.Mesh & bit) == 0 || focal[map] <= 0.0f) continue;
				if (looks && picked.Look == PartImpostors::NO_LOOK)
					picked.Look = parts->ShadowLook(state, view, state.SceneInstances[row], focal[map]);
				if (picked.Look != PartImpostors::NO_LOOK) {
					picked.Impostor |= bit;
					continue;
				}
				for (size_t level = 0; heavy && level < LEVELS; ++level) {
					if (across * focal[map] > CasterShapes::TEXELS[level]) continue;
					picked.Copy[level] |= bit;
					break;
				}
			}
		};
		// Finding a look takes some ten times as long as the tests.
		const uint32_t range = looks && simple ? 1024 : 2048;
		Kept.resize((size_t(end) + range - 1) / range);
		{
			ENGINE_PROFILE_CAT("sun casters.test", core::ProfileCategory::Render);
			parallel::Jobs::For(
				Kept.size(),
				1,
				[&](size_t first, size_t last) {
					for (size_t at = first; at < last; ++at) {
						std::vector<Pick> &kept = Kept[at];
						kept.clear();
						const uint32_t until = std::min(end, uint32_t(at + 1) * range);
						for (uint32_t slot = uint32_t(at) * range; slot < until; ++slot) {
							if (slot >= slots.Reflected && slot < slots.SurfaceFirst) continue;
							Pick picked;
							picked.Slot = slot;
							pick(picked);
							if (picked.Mesh != 0) kept.push_back(picked);
						}
					}
				},
				3
			);
		}

		Cast.clear();
		if (looks && simple)
			for (const std::vector<Pick> &kept : Kept)
				for (const Pick &picked : kept)
					for (uint32_t map = 1; map < MAPS && picked.Impostor != 0; ++map)
						if ((picked.Impostor >> map & 1) != 0)
							Cast.push_back({residents[picked.Slot], picked.Look, map});
		// Without the impostors every mesh stays.
		const bool impostors = parts != nullptr && parts->SendShadows(state, command, Cast);

		Rows.clear();
		for (size_t map = 0; map < MAPS; ++map) {
			ENGINE_PROFILE_CAT("sun casters.join map", core::ProfileCategory::Render);
			Before[map].assign(size_t(end) + 1, uint32_t(Rows.size()));
			for (std::vector<uint32_t> &level : CoarseSlots)
				level.clear();
			// A sum, since the order the rows are drawn in does not show.
			uint64_t content = 0;
			bool changing = false;
			std::array<std::vector<Run>, LEVELS> runs;
			Coarse[map] = {};
			if (maps[map].Texels == 0) continue;
			const uint8_t bit = uint8_t(1u << map);
			// Neighbours mostly share a mesh, so its copy is looked up once for them.
			const MeshEntry *last = nullptr;
			std::array<const CasterShapes::Shape *, LEVELS> shapes{};
			std::array<bool, LEVELS> found{};
			// Every slot up to here knows how many rows lie before it.
			uint32_t told = 0;
			const auto tell = [&](uint32_t until) {
				std::fill(Before[map].begin() + told, Before[map].begin() + until, uint32_t(Rows.size()));
				told = until;
			};
			for (const std::vector<Pick> &kept : Kept)
				for (const Pick &picked : kept) {
					const uint32_t slot = picked.Slot;
					if ((picked.Mesh & bit) == 0) continue;
					changing = changing || (picked.Changing & bit) != 0;
					if (impostors && (picked.Impostor & bit) != 0) {
						const ImpostorAtlas &atlas = parts->ShadowAtlas(picked.Look);
						content += ContentHash().Add(picked.Content).Add(&atlas).Add(atlas.Revision).Value();
						continue;
					}
					size_t level = 0;
					while (level < LEVELS && (picked.Copy[level] & bit) == 0)
						++level;
					const CasterShapes::Shape *shape = nullptr;
					if (level < LEVELS) {
						if (state.SlotMesh[slot] != last) {
							last = state.SlotMesh[slot];
							found = {};
						}
						if (!std::exchange(found[level], true))
							shapes[level] = Copies.Find(state, *last, level);
						shape = shapes[level];
					}
					// A copy says itself which one it is by where its corners lie.
					content +=
						shape == nullptr
							? picked.Content
							: ContentHash().Add(picked.Content).Add(shape->First).Add(shape->Count).Value();
					if (shape == nullptr) {
						tell(slot + 1);
						Rows.push_back(residents[slot]);
						continue;
					}
					// Sizes alternate from row to row, so each level's rows lie together.
					if (runs[level].empty() || runs[level].back().Shape.First != shape->First)
						runs[level].push_back({*shape, uint32_t(CoarseSlots[level].size()), 0});
					++runs[level].back().Count;
					CoarseSlots[level].push_back(residents[slot]);
				}
			tell(end + 1);
			if (map != size_t(SunMap::Near) && !changing) Contents[map] = ContentHash().Add(content).Value();
			for (size_t level = 0; level < LEVELS; ++level) {
				for (Run run : runs[level]) {
					run.First += uint32_t(Rows.size());
					Coarse[map].Runs.push_back(run);
				}
				Coarse[map].Rows += uint32_t(CoarseSlots[level].size());
				Rows.insert(Rows.end(), CoarseSlots[level].begin(), CoarseSlots[level].end());
			}
		}
		// An empty stream still has to be bound.
		if (!Reserve(std::max(uint32_t(Rows.size()), 1u))) return false;
		if (!Rows.empty()) {
			ENGINE_PROFILE_CAT("sun casters.upload", core::ProfileCategory::Render);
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
			gpu::UploadBuffer(copy, &from, &to, true, "sun-casters");
			SDL_EndGPUCopyPass(copy);
		}
		for (size_t map = 0; map < MAPS; ++map)
			Picked[map] = {Buffer, Before[map], uint8_t(SunGroups(SunMap(map)))};
		return true;
	}

	uint32_t SunCasters::DrawCoarse(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		SDL_GPURenderPass *pass,
		SunMap map,
		const glm::mat4 &light,
		TargetFormats formats
	) {
		const std::vector<Run> &runs = Coarse[size_t(map)].Runs;
		if (runs.empty()) return 0;
		state.Graphics.Bind(pass, Pipeline, formats);
		state.BindInstanceBuffers(pass, Buffer);
		const SDL_GPUBufferBinding corners{Copies.Corners(), 0};
		SDL_BindGPUVertexBuffers(pass, 0, &corners, 1);
		const auto uniforms = ShadowCasterUniforms::OfMap(light);
		SDL_PushGPUVertexUniformData(command, 0, &uniforms, sizeof(uniforms));
		for (const Run &run : runs)
			SDL_DrawGPUPrimitives(pass, run.Shape.Count, run.Count, run.Shape.First, run.First);
		return uint32_t(runs.size());
	}
}
