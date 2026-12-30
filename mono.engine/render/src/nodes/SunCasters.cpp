// Picks the casters of the sun's maps. See `SunCasters.hpp`.

#include "SunCasters.hpp"

#include "ContentHash.hpp"
#include "SceneDepth.hpp"
#include "bodies/BodyField.hpp"
#include "compute/MeshDeformStage.hpp"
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
		for (const Stream *stream : {&Close, &Wide}) {
			if (stream->Buffer != nullptr) gpu::ReleaseBuffer(Device, stream->Buffer);
			if (stream->Transfer != nullptr) gpu::ReleaseTransferBuffer(Device, stream->Transfer);
		}
	}

	SunPlace SunCasters::PlaceFar(size_t slot, const Scene &scene, const SunPlace &here, bool whole) {
		if (Places.size() <= slot) Places.resize(slot + 1);
		Placed &last = Places[slot];
		const bool waits = !whole && last.Of == scene && here.StepsFrom(last.Middle) &&
						   here.IsBeside(last.Far) && last.Waited < FAR_WAITS;
		last = {scene, here, waits ? last.Far : here, waits ? last.Waited + 1 : 0, waits};
		return last.Far;
	}

	bool SunCasters::Reserve(Stream &stream, uint32_t rows) {
		if (rows <= stream.Capacity) return true;
		stream.Sent.clear();
		if (stream.Buffer != nullptr) gpu::ReleaseBuffer(Device, stream.Buffer);
		if (stream.Transfer != nullptr) gpu::ReleaseTransferBuffer(Device, stream.Transfer);
		stream.Capacity = std::max(rows, stream.Capacity * 2);
		SDL_GPUBufferCreateInfo buffer{};
		buffer.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
		buffer.size = stream.Capacity * uint32_t(sizeof(uint32_t));
		stream.Buffer = gpu::CreateBuffer(Device, &buffer);
		SDL_GPUTransferBufferCreateInfo transfer{};
		transfer.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
		transfer.size = buffer.size;
		stream.Transfer = gpu::CreateTransferBuffer(Device, &transfer);
		if (stream.Buffer != nullptr && stream.Transfer != nullptr) return true;
		ENGINE_ERROR("sun casters: a buffer of {} rows: {}", stream.Capacity, SDL_GetError());
		stream.Capacity = 0;
		return false;
	}

	bool SunCasters::Send(Stream &stream, SDL_GPUCommandBuffer *command) {
		// An empty stream still has to be bound.
		if (!Reserve(stream, std::max(uint32_t(stream.Rows.size()), 1u))) return false;
		if (stream.Rows.empty() || stream.Rows == stream.Sent) return true;
		ENGINE_PROFILE_CAT("sun casters.upload", core::ProfileCategory::Render);
		const auto bytes = uint32_t(stream.Rows.size() * sizeof(uint32_t));
		void *const mapped = SDL_MapGPUTransferBuffer(Device, stream.Transfer, true);
		if (mapped == nullptr) {
			ENGINE_ERROR("sun casters: SDL_MapGPUTransferBuffer: {}", SDL_GetError());
			return false;
		}
		std::memcpy(mapped, stream.Rows.data(), bytes);
		SDL_UnmapGPUTransferBuffer(Device, stream.Transfer);
		SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
		if (copy == nullptr) return false;
		const SDL_GPUTransferBufferLocation from{stream.Transfer, 0};
		const SDL_GPUBufferRegion to{stream.Buffer, 0, bytes};
		gpu::UploadBuffer(copy, &from, &to, true, "sun-casters");
		SDL_EndGPUCopyPass(copy);
		stream.Sent = stream.Rows;
		return true;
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

	uint64_t
	SunCasters::ContentOf(RendererAccess::Impl &state, uint32_t slot, uint32_t resident, Known &known) {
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
		// The rows lie scattered, so where a thing stands is read once.
		const auto row = [&]() -> const GpuInstance & {
			return state.ActiveInstanceWorld->Instances.Row(resident);
		};
		if (known.Place == 0)
			known.Place =
				ContentHash().AddRow(row().Position).AddRow(row().Rotation).AddRow(row().Scale).Value();
		ContentHash content;
		content.Add(known.Place).Add(mesh->Revision).Add(state.SlotTwoSided[slot] ? 1 : 0);
		if (state.SlotShadowDetail[slot] == 0) return content.Value();

		// One with holes, which its texture and its alpha cut.
		content.AddRow(row());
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
		Told = maps;
		const std::optional<Question> answered = std::exchange(Answered, std::nullopt);
		const std::optional<uint64_t> joined = std::exchange(Joined, std::nullopt);
		const std::array<uint64_t, size_t(SunMap::Count)> contents = std::exchange(Contents, {});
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

		// The near map moves with the eye and covers little, so the boxes of the view say who
		// may be in it. The wide ones move in steps, and between two of them a slot is in what
		// it was in while its row stands.
		constexpr size_t NEAR = size_t(SunMap::Near);
		const bool found =
			maps[NEAR].Texels != 0 &&
			state.SlotsTouching([&](const core::AABB &box) { return tests[NEAR].Reaches(box); }, NearSlots);
		const bool few = found && wide == 0;
		constexpr uint32_t PLACES = 1u << (32 - MAPS);
		if (!std::equal(maps.begin() + 1, maps.end(), WideTold.begin() + 1)) {
			WideTold = maps;
			WidePlaces = WidePlaces + 1 < PLACES ? WidePlaces + 1 : 1;
			if (WidePlaces == 1) Remembered.clear();
		}
		const bool stamped = state.SlotStamps.size() >= end;
		if (Remembered.size() < end) Remembered.resize(end);
		const auto casts = [&](size_t map, const auto &box) {
			return tests[map].Casts(box.Frame, box.HalfExtent, box.Radius) &&
				   !(inside[map] && inside[map]->Holds(box.Frame.Position, box.Radius));
		};

		// `near` says whether it may be in the near map. Clears `plain` for one whose picks
		// may be others though its row stands.
		const auto pick = [&](Pick &picked, bool near, bool &plain) {
			const uint32_t slot = picked.Slot, row = state.SceneOrder[slot];
			// A device body slot stands for bodies its row does not bound.
			if (row >= state.SceneInstances.size() ||
				(state.Bodies != nullptr && state.Bodies->CarrierAt(slot) != nullptr)) {
				picked.Mesh = every;
				picked.Changing = wide;
				plain = false;
				return;
			}
			const GroupDevice::Carrier *const group =
				state.Groups != nullptr ? state.Groups->CarrierAt(slot) : nullptr;
			const auto &box = state.SlotBox[slot];
			Known &known = Remembered[slot];
			const uint32_t stamp = stamped ? state.SlotStamps[slot] : 0;
			if (known.Stamp != stamp || stamp == 0) known = {0, stamp, 0};
			if (wide != 0 && known.Wide >> MAPS != WidePlaces) {
				known.Wide = WidePlaces << MAPS;
				for (size_t map = 1; map < MAPS; ++map)
					if ((wide >> map & 1) != 0 && casts(map, box)) known.Wide |= 1u << map;
			}
			uint32_t in = known.Wide & wide;
			if (near && casts(NEAR, box)) in |= 1u;
			picked.Mesh = uint8_t(in);
			if ((in & wide) != 0) {
				picked.Content = ContentOf(state, slot, residents[slot], known);
				plain = plain && picked.Content != 0 && group == nullptr &&
						state.SlotShadowDetail[slot] == 0 && !state.SlotShader[slot].IsValid();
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
		const auto near = [&](uint32_t slot) { return (every & 1) != 0 && casts(NEAR, state.SlotBox[slot]); };
		bool stands = false;
		if (few) {
			// Who may be in the near map is all there is to look at when no other is drawn.
			ENGINE_PROFILE_CAT("sun casters.near", core::ProfileCategory::Render);
			Kept.clear();
			CloseSlots.resize(1);
			CloseSlots[0].clear();
			for (const uint32_t slot : NearSlots) {
				if (slot >= end || (slot >= slots.Reflected && slot < slots.SurfaceFirst)) continue;
				const bool bodies = state.SceneOrder[slot] >= state.SceneInstances.size() ||
									(state.Bodies != nullptr && state.Bodies->CarrierAt(slot) != nullptr);
				if (bodies || near(slot)) CloseSlots[0].push_back(slot);
			}
		} else {
			ENGINE_PROFILE_CAT("sun casters.test", core::ProfileCategory::Render);
			const size_t ranges = (size_t(end) + range - 1) / range;
			Kept.resize(ranges);
			CloseSlots.resize(ranges);
			Ranges.resize(ranges);
			// Nothing that is not in the rows may speak for a slot, or its picks are made anew.
			const bool steady = stamped && !(looks && simple) &&
								(state.Bodies == nullptr || state.Bodies->SlotCarriers.empty()) &&
								(state.Groups == nullptr || state.Groups->SlotCarriers.empty()) &&
								(state.MeshDeform == nullptr || !state.MeshDeform->HasDeformed());
			const Question question{
				slots.Reflected, slots.SurfaceFirst, slots.Surface, WidePlaces, every, copies
			};
			const bool same = steady && answered == question;
			if (steady) Answered = question;
			parallel::Jobs::For(
				ranges,
				1,
				[&](size_t first, size_t last) {
					for (size_t at = first; at < last; ++at) {
						Range &told = Ranges[at];
						std::vector<uint32_t> &nearest = CloseSlots[at];
						nearest.clear();
						const uint32_t from = uint32_t(at) * range, until = std::min(end, from + range);
						const auto stamps = steady ? std::span(state.SlotStamps).subspan(from, until - from)
												   : std::span<uint32_t>();
						const bool finest = std::all_of(
							state.SlotLod.begin() + from, state.SlotLod.begin() + until, [](uint32_t draw) {
								return draw == NO_LOD_DRAW;
							}
						);
						told.Stood = same && told.Plain && finest && std::ranges::equal(told.Stamps, stamps);
						auto next = std::lower_bound(NearSlots.begin(), NearSlots.end(), from);
						if (told.Stood && found) {
							for (; next != NearSlots.end() && *next < until; ++next)
								if ((*next < slots.Reflected || *next >= slots.SurfaceFirst) && near(*next))
									nearest.push_back(*next);
							continue;
						}
						std::vector<Pick> &kept = Kept[at];
						if (!told.Stood) kept.clear();
						bool plain = steady && finest;
						for (uint32_t slot = from; slot < until; ++slot) {
							bool maybe = (every & 1) != 0;
							if (found) {
								maybe = next != NearSlots.end() && *next == slot;
								if (maybe) ++next;
							}
							if (slot >= slots.Reflected && slot < slots.SurfaceFirst) continue;
							if (told.Stood) {
								if (near(slot)) nearest.push_back(slot);
								continue;
							}
							Pick picked;
							picked.Slot = slot;
							pick(picked, maybe, plain);
							if ((picked.Mesh & 1) != 0) nearest.push_back(slot);
							picked.Mesh &= wide;
							if (picked.Mesh != 0) kept.push_back(picked);
						}
						if (told.Stood) continue;
						told.Plain = plain;
						told.Stamps.assign(stamps.begin(), stamps.end());
					}
				},
				3
			);
			// The rows of the wide maps stand as well then, and are on the device already.
			stands = joined.has_value() && *joined == Copies.Edition() && Copies.Waiting() == 0 &&
					 std::ranges::all_of(Ranges, &Range::Stood);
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

		{
			ENGINE_PROFILE_CAT("sun casters.join near", core::ProfileCategory::Render);
			Close.Rows.clear();
			std::vector<uint32_t> &before = Before[NEAR];
			before.resize(size_t(end) + 1);
			// Every slot up to here knows how many rows lie before it.
			uint32_t told = 0;
			for (const std::vector<uint32_t> &nearest : CloseSlots)
				for (const uint32_t slot : nearest) {
					std::fill(before.begin() + told, before.begin() + slot + 1, uint32_t(Close.Rows.size()));
					told = slot + 1;
					Close.Rows.push_back(residents[slot]);
				}
			std::fill(before.begin() + told, before.end(), uint32_t(Close.Rows.size()));
			if (!Send(Close, command)) return false;
			Picked[NEAR] = {Close.Buffer, before, uint8_t(SunGroups(SunMap::Near))};
		}
		if (stands) {
			Contents = contents;
			Joined = joined;
			Copies.KeepAll();
			return true;
		}

		std::vector<uint32_t> &rows = Wide.Rows;
		rows.clear();
		for (size_t map = 1; map < MAPS; ++map) {
			ENGINE_PROFILE_CAT("sun casters.join map", core::ProfileCategory::Render);
			Before[map].assign(size_t(end) + 1, uint32_t(rows.size()));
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
			std::array<bool, LEVELS> looked{};
			// Every slot up to here knows how many rows lie before it.
			uint32_t told = 0;
			const auto tell = [&](uint32_t until) {
				std::fill(Before[map].begin() + told, Before[map].begin() + until, uint32_t(rows.size()));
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
							looked = {};
						}
						if (!std::exchange(looked[level], true))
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
						rows.push_back(residents[slot]);
						continue;
					}
					// Sizes alternate from row to row, so each level's rows lie together.
					if (runs[level].empty() || runs[level].back().Shape.First != shape->First)
						runs[level].push_back({*shape, uint32_t(CoarseSlots[level].size()), 0});
					++runs[level].back().Count;
					CoarseSlots[level].push_back(residents[slot]);
				}
			tell(end + 1);
			if (!changing) Contents[map] = ContentHash().Add(content).Value();
			for (size_t level = 0; level < LEVELS; ++level) {
				for (Run run : runs[level]) {
					run.First += uint32_t(rows.size());
					Coarse[map].Runs.push_back(run);
				}
				Coarse[map].Rows += uint32_t(CoarseSlots[level].size());
				rows.insert(rows.end(), CoarseSlots[level].begin(), CoarseSlots[level].end());
			}
		}
		if (!Send(Wide, command)) return false;
		for (size_t map = 1; map < MAPS; ++map)
			Picked[map] = {Wide.Buffer, Before[map], uint8_t(SunGroups(SunMap(map)))};
		if (!few) Joined = Copies.Edition();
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
		state.BindInstanceBuffers(pass, Wide.Buffer);
		const SDL_GPUBufferBinding corners{Copies.Corners(), 0};
		SDL_BindGPUVertexBuffers(pass, 0, &corners, 1);
		const auto uniforms = ShadowCasterUniforms::OfMap(light);
		SDL_PushGPUVertexUniformData(command, 0, &uniforms, sizeof(uniforms));
		for (const Run &run : runs)
			SDL_DrawGPUPrimitives(pass, run.Shape.Count, run.Count, run.Shape.First, run.First);
		return uint32_t(runs.size());
	}
}
