// Picks the casters of the sun's maps. See `SunCasters.hpp`.

#include "SunCasters.hpp"

#include "ContentHash.hpp"
#include "SceneDepth.hpp"
#include "bodies/BodyField.hpp"
#include "compute/MeshDeformStage.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "groups/InstanceGroups.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/graph/Shadow.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/View.hpp>
#include <engine/scene/content/TileSets.hpp>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cstring>
#include <limits>
#include <utility>

namespace engine::render {
	namespace {
		// What the plants of VegetationService wear.
		const core::Name PLANT_SHADER("engine.Vegetation");

		// The farthest that any point within `radius` of a frame's middle went, or a little more.
		float MovedBy(const core::CFrame &from, const core::CFrame &to, float radius) {
			const glm::quat before(from.QuaternionW, from.QuaternionX, from.QuaternionY, from.QuaternionZ);
			const glm::quat after(to.QuaternionW, to.QuaternionX, to.QuaternionY, to.QuaternionZ);
			const float turned =
				glm::length(glm::dot(before, after) < 0.0f ? before + after : before - after);
			return (to.Position - from.Position).Magnitude() + 2.0f * turned * radius;
		}
	}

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
		ENGINE_DELTA("render.sun.casters.upload");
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
			// One that leaves its vertices alone may still slide what cuts its holes. A grown plant
			// sways by less than a texel of the wide maps, and stands still in them as planted ones do.
			if (variant != state.ShaderVariants.end() &&
				((variant->second.BendsShadow() && shader != PLANT_SHADER) ||
				 (variant->second.Outlines && state.SlotShadowDetail[slot] != 0)))
				return 0;
		}
		// The rows lie scattered, so where a thing stands is read once.
		const auto row = [&]() -> const GpuInstance & {
			return state.ActiveInstanceWorld->Instances.Row(resident);
		};
		if (known.Place == 0) {
			known.Place =
				ContentHash().AddRow(row().Position).AddRow(row().Rotation).AddRow(row().Scale).Value();
			const RendererAccess::Impl::Box &box = state.SlotBox[slot];
			Stand &stand = Stands[slot];
			if (stand.Place != 0 && stand.HalfExtent == box.HalfExtent &&
				MovedBy(stand.Frame, box.Frame, box.Radius) < Slack) {
				stand.Drifts = stand.Place != known.Place;
				known.Place = stand.Place;
			} else {
				if (stand.Place != 0) Left |= known.Wide & ((1u << size_t(SunMap::Count)) - 1u);
				stand = {known.Place, box.Frame, box.HalfExtent};
			}
		}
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

	bool SunCasters::TakeWritten(const RendererAccess::Impl &state) {
		if (Nearby.Stamp == state.LastSlotStamp) return true;
		// Past so many a search costs less.
		constexpr size_t MOST = 256;
		constexpr size_t STRETCH = RendererAccess::Impl::SLOT_STRETCH;
		if (state.SlotStamps.size() < state.SceneOrder.size()) return false;
		// The numbers go round, so it is how far apart two are that says which is newer.
		const auto newer = [&](uint32_t stamp) { return int32_t(stamp - Nearby.Stamp) > 0; };
		static thread_local std::vector<uint32_t> written;
		written.clear();
		for (size_t stretch = 0; stretch < state.StretchStamps.size(); ++stretch) {
			if (!newer(state.StretchStamps[stretch])) continue;
			const size_t end = std::min((stretch + 1) * STRETCH, state.SlotStamps.size());
			for (size_t slot = stretch * STRETCH; slot < end; ++slot)
				if (newer(state.SlotStamps[slot])) written.push_back(uint32_t(slot));
			if (written.size() > MOST) return false;
		}
		// Kept wherever it went: the map asks each box anyway, and what moves once moves again.
		for (const uint32_t slot : written) {
			if (slot >= state.SlotBox.size()) continue;
			const auto at = std::ranges::lower_bound(Nearby.Slots, slot);
			const auto box = Nearby.Boxes.begin() + (at - Nearby.Slots.begin());
			if (at != Nearby.Slots.end() && *at == slot) {
				*box = state.SlotBox[slot];
			} else {
				Nearby.Slots.insert(at, slot);
				Nearby.Boxes.insert(box, state.SlotBox[slot]);
			}
		}
		Nearby.Stamp = state.LastSlotStamp;
		return true;
	}

	bool SunCasters::FindNearby(RendererAccess::Impl &state, const Map &map) {
		constexpr float WHOLE = 1.0f + Around::ROOM;
		std::array<glm::vec4, 2> axes;
		for (int axis = 0; axis < 2; ++axis)
			axes[size_t(axis)] = {
				map.Light[0][axis], map.Light[1][axis], map.Light[2][axis], map.Light[3][axis]
			};
		// The boxes of the view say who may be in it. Bodies on the device have none.
		const bool bodies = state.Bodies != nullptr && !state.Bodies->SlotCarriers.empty();
		if (state.RowsKept() == nullptr) {
			Nearby.Farthest = 0.0f;
			return false;
		}
		// A box that was left out was out by more than the room on one axis, and on that one it
		// cannot have come nearer than this.
		const auto within = [&] {
			for (size_t axis = 0; axis < axes.size(); ++axis) {
				const glm::vec4 apart = glm::abs(axes[axis] - Nearby.Axes[axis]);
				const float moved = apart.w + std::max({apart.x, apart.y, apart.z}) * Nearby.Farthest;
				if (!(moved < 0.99f * Around::ROOM)) return false;
			}
			return true;
		};
		if (!bodies && Nearby.Farthest > 0.0f && within() && TakeWritten(state)) return true;

		glm::mat4 roomy = map.Light;
		for (int column = 0; column < 4; ++column)
			for (int axis = 0; axis < 2; ++axis)
				roomy[column][axis] /= WHOLE;
		const graph::ShadowCasterTest test(roomy, map.Texels, 0.0f);
		float farthest = 1.0f;
		const auto touches = [&](const core::AABB &box) {
			if (test.Reaches(box)) return true;
			const auto reach = [](float low, float high) { return std::max(std::abs(low), std::abs(high)); };
			// Twice, for the middle and the half of a box may add up to more than its corner.
			farthest = std::max(
				farthest,
				2.0f * (reach(box.Minimum.X, box.Maximum.X) + reach(box.Minimum.Y, box.Maximum.Y) +
						reach(box.Minimum.Z, box.Maximum.Z))
			);
			return false;
		};
		Nearby.Farthest = 0.0f;
		++SearchCount;
		ENGINE_DELTA("render.sun.casters.search");
		if (!state.SlotsTouching(touches, Nearby.Slots)) return false;
		// Slots that come after the boxes were made have none.
		std::erase_if(Nearby.Slots, [&](uint32_t slot) { return slot >= state.SlotBox.size(); });
		Nearby.Boxes.clear();
		for (const uint32_t slot : Nearby.Slots)
			Nearby.Boxes.push_back(state.SlotBox[slot]);
		if (bodies || state.SlotStamps.size() < state.SceneOrder.size()) return true;
		Nearby.Axes = axes;
		Nearby.Farthest = farthest;
		Nearby.Stamp = state.LastSlotStamp;
		return true;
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
		const uint8_t wide = uint8_t(every & ~(1u << size_t(SunMap::Near)));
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

		// The near map moves with the eye and covers little. The wide ones move in steps, and
		// between two of them a slot is in what it was in while its row stands.
		constexpr size_t NEAR = size_t(SunMap::Near);
		const bool nearest = maps[NEAR].Texels != 0;
		constexpr uint32_t PLACES = 1u << (32 - MAPS);
		if (!std::equal(maps.begin() + 1, maps.end(), WideTold.begin() + 1)) {
			WideTold = maps;
			WidePlaces = WidePlaces + 1 < PLACES ? WidePlaces + 1 : 1;
			if (WidePlaces == 1) Remembered.clear();
		}
		const bool stamped = state.SlotStamps.size() >= end;
		const auto casts = [&](size_t map, const auto &box) {
			return tests[map].Casts(box.Frame, box.HalfExtent, box.Radius) &&
				   !(inside[map] && inside[map]->Holds(box.Frame.Position, box.Radius));
		};
		// A device body slot stands for bodies its row does not bound.
		const auto anywhere = [&](uint32_t slot) {
			return state.SceneOrder[slot] >= state.SceneInstances.size() ||
				   (state.Bodies != nullptr && state.Bodies->CarrierAt(slot) != nullptr);
		};

		// Finds what the wide maps draw of a slot. Clears `plain` for one whose picks may be
		// others though its row stands.
		const auto pick = [&](Pick &picked, bool &plain) {
			const uint32_t slot = picked.Slot;
			if (anywhere(slot)) {
				picked.Mesh = picked.Changing = wide;
				plain = false;
				return;
			}
			const GroupDevice::Carrier *const group =
				state.Groups != nullptr ? state.Groups->CarrierAt(slot) : nullptr;
			const auto &box = state.SlotBox[slot];
			Known &known = Remembered[slot];
			const uint32_t stamp = stamped ? state.SlotStamps[slot] : 0;
			if (known.Stamp != stamp || stamp == 0) known = {0, stamp, 0};
			if (known.Wide >> MAPS != WidePlaces) {
				known.Wide = WidePlaces << MAPS;
				for (size_t map = 1; map < MAPS; ++map)
					if ((wide >> map & 1) != 0 && casts(map, box)) known.Wide |= 1u << map;
			}
			const auto in = uint8_t(known.Wide & wide);
			if (in == 0) return;
			picked.Mesh = in;
			picked.Content = ContentOf(state, slot, residents[slot], known);
			plain = plain && picked.Content != 0 && group == nullptr && state.SlotShadowDetail[slot] == 0 &&
					!state.SlotShader[slot].IsValid();
			if (group != nullptr && picked.Content != 0)
				picked.Content = ContentHash().Add(picked.Content).Add(group->Field->Content()).Value();
			uint8_t small = 0;
			if (group != nullptr && (picked.Content == 0 || group->Field->Moves(state.FrameCounter))) {
				const float across = group->Field->KindAt(group->Kind).Across;
				for (size_t map = 1; map < MAPS; ++map)
					if (focal[map] > 0.0f && across * focal[map] < MOVER_TEXELS) small |= uint8_t(1u << map);
				if (group->Field->Moves(state.FrameCounter)) picked.Mesh &= uint8_t(~small);
				if (picked.Mesh == 0) return;
			}
			if (picked.Content == 0) {
				// Somebody who walks beside the eye would else have the middle map drawn in
				// every frame, for a shadow the near one has.
				if (nearest && close.Holds(box.Frame.Position, box.Radius) && casts(NEAR, box)) {
					picked.Mesh = 0;
					return;
				}
				picked.Changing = picked.Mesh & uint8_t(~small);
				if (group != nullptr)
					picked.Content =
						ContentHash()
							.Add(group->Field->Source.Id)
							.Add(group->Kind)
							.Add(group->Field->Content())
							.Add(state.SlotMesh[slot] != nullptr ? state.SlotMesh[slot]->Revision : 0)
							.Value();
			}
			// The box of a group says nothing of how small its things are.
			if (!simple || group != nullptr) return;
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
					picked.Look = parts->ShadowLook(
						state, view, state.SceneInstances[state.SceneOrder[slot]], focal[map]
					);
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
		bool stands = false;
		if (wide == 0) {
			Kept.clear();
		} else {
			ENGINE_PROFILE_CAT("sun casters.test", core::ProfileCategory::Render);
			// Nothing that is not in the rows may speak for a slot, or its picks are made anew.
			const bool steady = stamped && !(looks && simple) &&
								(state.Bodies == nullptr || state.Bodies->SlotCarriers.empty()) &&
								(state.Groups == nullptr || state.Groups->SlotCarriers.empty()) &&
								(state.MeshDeform == nullptr || !state.MeshDeform->HasDeformed());
			// Finding a look takes some ten times as long as the tests.
			const uint32_t range =
				steady || !looks || !simple ? uint32_t(RendererAccess::Impl::SLOT_STRETCH) : 1024;
			const size_t ranges = (size_t(end) + range - 1) / range;
			if (Remembered.size() < end) Remembered.resize(end);
			if (Stands.size() < end) Stands.resize(end);
			Left = 0;
			Slack = std::numeric_limits<float>::max();
			for (size_t map = 1; map < MAPS; ++map)
				if ((wide >> map & 1) != 0)
					Slack = std::min(Slack, 0.125f * SunTexel(maps[map].Light, maps[map].Texels));
			Kept.resize(ranges);
			Ranges.resize(ranges);
			const Question question{slots.Reflected, slots.SurfaceFirst, end, WidePlaces, every, copies};
			const bool same = steady && answered && answered->AsksLike(question);
			if (steady) Answered = question;
			const auto untilOf = [&](size_t at) { return uint32_t(std::min<size_t>(end, (at + 1) * range)); };
			// A part with levels of detail may be drawn by another of them in every frame.
			const auto finest = [&](size_t at) {
				return state.LodFrame.Draws.empty() || std::all_of(
														   state.SlotLod.begin() + ptrdiff_t(at * range),
														   state.SlotLod.begin() + untilOf(at),
														   [](uint32_t draw) { return draw == NO_LOD_DRAW; }
													   );
			};
			const auto standing = [&](size_t at) {
				const Range &told = Ranges[at];
				if (!same || told.Stamp == 0 || told.Stamp != state.StretchStamps[at] || !finest(at) ||
					!answered->SameSlots(question, uint32_t(at * range), uint32_t((at + 1) * range)))
					return false;
				return std::ranges::all_of(told.Loose, [&](const Pick &before) {
					Pick now;
					now.Slot = before.Slot;
					bool plain = true;
					pick(now, plain);
					return now == before;
				});
			};
			size_t loose = 0;
			for (const Range &told : Ranges)
				loose += told.Loose.size();
			// So few are asked again sooner than a job begins.
			constexpr size_t LOOSE_ALONE = 256;
			parallel::Jobs::For(
				ranges,
				4,
				[&](size_t first, size_t last) {
					for (size_t at = first; at < last; ++at)
						Ranges[at].Stood = standing(at);
				},
				same && loose > LOOSE_ALONE ? 2 : ranges + 1
			);
			Due.clear();
			for (size_t at = 0; at < ranges; ++at)
				if (!Ranges[at].Stood) Due.push_back(uint32_t(at));
			// The stretches of slots looked at, and those that had to be asked for casters again.
			ENGINE_DELTA_ROWS("render.sun.casters.pick", ranges, Due.size());
			ENGINE_PROFILE_CAT("sun casters.pick", core::ProfileCategory::Render);
			parallel::Jobs::For(
				Due.size(),
				1,
				[&](size_t first, size_t last) {
					for (const uint32_t at : std::span(Due).subspan(first, last - first)) {
						Range &told = Ranges[at];
						std::vector<Pick> &kept = Kept[at];
						kept.clear();
						told.Loose.clear();
						for (uint32_t slot = at * range; slot < untilOf(at); ++slot) {
							if (slot >= slots.Reflected && slot < slots.SurfaceFirst) continue;
							Pick picked;
							picked.Slot = slot;
							bool plain = true;
							pick(picked, plain);
							if (!plain) told.Loose.push_back(picked);
							if (picked.Mesh != 0) kept.push_back(picked);
						}
						told.Stamp = steady && finest(at) ? state.StretchStamps[at] : 0;
					}
				},
				3
			);
			// A map is drawn for whoever left, so the others in it that are off their places take the
			// ones they have now. Else each part of a boat would have it drawn at another time.
			if (const uint32_t drawn = Left; drawn != 0)
				for (size_t at = 0; at < ranges; ++at)
					for (Pick &picked : Kept[at]) {
						if (!Stands[picked.Slot].Drifts || (picked.Mesh & ~drawn) != 0) continue;
						Stands[picked.Slot] = {};
						Remembered[picked.Slot].Stamp = 0;
						bool plain = true;
						picked = {.Slot = picked.Slot};
						pick(picked, plain);
						Ranges[at].Stamp = 0;
					}
			// What was left out for moving comes in when it rests, though nothing else tells so then.
			if (state.Groups != nullptr && state.ActiveSlot < Places.size() &&
				std::ranges::any_of(
					state.Groups->Shown,
					[&](const InstanceGroupField *field) { return field->Moves(state.FrameCounter); }
				))
				Places[state.ActiveSlot].Owed = true;
			// The rows of the wide maps stand as well then, and are on the device already.
			stands = same && joined.has_value() && *joined == Copies.Edition() && Copies.Waiting() == 0 &&
					 Due.empty();
		}
		if (nearest) {
			ENGINE_PROFILE_CAT("sun casters.near", core::ProfileCategory::Render);
			ENGINE_DELTA("render.sun.casters.near");
			const bool few = FindNearby(state, maps[NEAR]);
			constexpr size_t SHARE = 2048;
			const size_t count = few ? Nearby.Slots.size() : end;
			CloseSlots.resize((count + SHARE - 1) / SHARE);
			// Boxes that lie side by side take some nanoseconds each.
			parallel::Jobs::For(
				CloseSlots.size(),
				1,
				[&](size_t first, size_t last) {
					for (size_t share = first; share < last; ++share) {
						std::vector<uint32_t> &found = CloseSlots[share];
						found.clear();
						for (size_t at = share * SHARE; at < std::min(count, (share + 1) * SHARE); ++at) {
							const uint32_t slot = few ? Nearby.Slots[at] : uint32_t(at);
							if (slot >= end || (slot >= slots.Reflected && slot < slots.SurfaceFirst))
								continue;
							if (casts(NEAR, few ? Nearby.Boxes[at] : state.SlotBox[slot]) || anywhere(slot))
								found.push_back(slot);
						}
					}
				},
				8
			);
		} else {
			CloseSlots.clear();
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
			std::vector<uint32_t> &picked = PickedSlots[NEAR];
			picked.clear();
			for (const std::vector<uint32_t> &shareSlots : CloseSlots)
				for (const uint32_t slot : shareSlots) {
					picked.push_back(slot);
					Close.Rows.push_back(residents[slot]);
				}
			if (!Send(Close, command)) return false;
			Picked[NEAR] = {Close.Buffer, picked, 0, end, uint8_t(SunGroups(SunMap::Near))};
		}
		if (stands) {
			Contents = contents;
			Joined = joined;
			Copies.KeepAll();
			return true;
		}

		std::vector<uint32_t> &rows = Wide.Rows;
		rows.clear();
		std::array<uint32_t, MAPS> firsts{};
		for (size_t map = 1; map < MAPS; ++map) {
			ENGINE_PROFILE_CAT("sun casters.join map", core::ProfileCategory::Render);
			PickedSlots[map].clear();
			firsts[map] = uint32_t(rows.size());
			for (std::vector<uint32_t> &level : CoarseSlots)
				level.clear();
			// A sum, since the order the rows are drawn in does not show.
			uint64_t content = 0;
			bool changing = false;
			std::array<std::vector<Run>, LEVELS> runs;
			Coarse[map] = {};
			if (maps[map].Texels == 0) continue;
			ENGINE_DELTA("render.sun.casters.join");
			const uint8_t bit = uint8_t(1u << map);
			// Neighbours mostly share a mesh, so its copy is looked up once for them.
			const MeshEntry *last = nullptr;
			std::array<const CasterShapes::Shape *, LEVELS> shapes{};
			std::array<bool, LEVELS> looked{};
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
						PickedSlots[map].push_back(slot);
						rows.push_back(residents[slot]);
						continue;
					}
					// Sizes alternate from row to row, so each level's rows lie together.
					if (runs[level].empty() || runs[level].back().Shape.First != shape->First)
						runs[level].push_back({*shape, uint32_t(CoarseSlots[level].size()), 0});
					++runs[level].back().Count;
					CoarseSlots[level].push_back(residents[slot]);
				}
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
			Picked[map] = {Wide.Buffer, PickedSlots[map], firsts[map], end, uint8_t(SunGroups(SunMap(map)))};
		if (wide != 0) Joined = Copies.Edition();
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
