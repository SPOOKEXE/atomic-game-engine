#include "impostor/PartImpostors.hpp"

#include "ContentHash.hpp"
#include "RenderTypes.hpp"
#include "RendererState.hpp"
#include "SceneDepth.hpp"
#include "bodies/BodyField.hpp"
#include "compute/MeshDeformStage.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "groups/InstanceGroups.hpp"
#include "presentation/InstancePacking.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/graph/Frustum.hpp>
#include <engine/render/View.hpp>
#include <engine/scene/content/TileSets.hpp>
#include <engine/scene/lod/LevelOfDetail.hpp>

#include <glm/ext/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/matrix.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <type_traits>
#include <utility>

namespace engine::render {
	namespace {
		// A mesh this simple costs no more than the square that would replace it.
		constexpr uint32_t PART_IMPOSTOR_LEAST_TRIANGLES = 24;
		// Triangles a view has to save before an atlas is worth its 16 MiB, unless
		// an author asked for the impostor.
		constexpr uint64_t PART_IMPOSTOR_LEAST_SPARED = 8192;
		// How much nearer the eye an impostor stands while its mesh is still drawn,
		// as a share of its size.
		constexpr float PART_IMPOSTOR_PULL = 0.05f;
		// How far from a part's middle its impostor stands alone at the nearest, whatever distance
		// it was given, counted in its half extents. The square touches the round space of the
		// atlas, which reaches 1.74 of them out, so an eye in there would see neither.
		constexpr float PART_IMPOSTOR_NEAREST = 2.2f;

		// `Material` of `part-impostor.frag`.
		struct PartImpostorUniforms {
			PassClip ViewProjection;
			glm::vec4 Surface{0.0f};
		};

		PartImpostorUniforms PartImpostorMaterial(const PassClip &clip, float specular, bool tinted) {
			return {clip, {std::clamp(specular, 0.0f, 1.0f), PART_IMPOSTOR_PULL, tinted ? 1.0f : 0.0f, 0.0f}};
		}

		// Binds what an impostor is looked into with.
		//
		// @param anywhere Whether the near plane may cut what is seen, as a mirror's does.
		void BindPartAtlas(
			const RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			const ImpostorAtlas &atlas,
			const glm::vec4 &eye,
			bool anywhere = false
		) {
			state.Impostors->Bind(pass, atlas);
			const ImpostorLookUniforms seen{
				eye, glm::vec4(atlas.Box.Centre, anywhere ? 1.0f : 0.0f), glm::vec4(atlas.Box.Half, atlas.Thin)
			};
			SDL_PushGPUVertexUniformData(command, 1, &seen, sizeof(seen));
		}

		uint64_t PartImpostorPair(uint32_t high, uint32_t low) {
			return uint64_t(high) << 32 | low;
		}

		// Which channel of the packed map holds what.
		uint32_t PartImpostorChannels(const scene::DrawInstance &row) {
			return uint32_t(row.RoughnessChannel) | uint32_t(row.OcclusionChannel) << 8 |
				   uint32_t(row.HeightChannel) << 16 | uint32_t(row.MetalnessChannel) << 24;
		}

		// The thinnest side of a row.
		float PartThickness(const scene::DrawInstance &row) {
			return std::min({row.HalfExtent.X, row.HalfExtent.Y, row.HalfExtent.Z});
		}

		// Whether a picture taken once can stand for a row at all. What moves, glows,
		// shows another view or is drawn by a shader of its own cannot. Nor can what has no
		// thickness, because the space an atlas is baked and looked into is divided by it.
		bool PartImpostorPlain(const scene::DrawInstance &row) {
			return row.SkinCount == 0 && row.Surface < 0 && !row.Shader.IsValid() && row.Effects.Count == 0 &&
				   row.Effect == scene::SurfaceEffect::None && row.EmissiveStrength == 0.0f &&
				   row.TransmissionFactor == 0.0f && !row.LodBillboard.IsValid() &&
				   (row.Reveal == 0.0f || std::abs(row.Reveal) >= 1.0f) && PartThickness(row) > 0.0f;
		}

		// Everything of a row that its picture shows, apart from its tint. Its colour goes in as
		// it is, because what rounds to one byte still ends in one atlas.
		uint64_t PartImpostorKey(const scene::DrawInstance &row) {
			const core::Color3 &colour = row.SurfaceColour;
			const auto pair = [](float high, float low) {
				return PartImpostorPair(std::bit_cast<uint32_t>(high), std::bit_cast<uint32_t>(low));
			};
			ContentHash key;
			key.Add(PartImpostorPair(row.Mesh.Id(), row.Texture.Id()))
				.Add(PartImpostorPair(row.NormalMap.Id(), row.RoughnessMap.Id()))
				.Add(PartImpostorPair(row.OcclusionMap.Id(), row.MetalnessMap.Id()))
				.Add(PartImpostorPair(row.PackedPbrMap.Id(), row.SourceWorld.Id()))
				.Add(pair(colour.R, colour.G))
				.Add(PartImpostorPair(std::bit_cast<uint32_t>(colour.B), PartImpostorChannels(row)))
				.Add(pair(row.AlphaCutoff, row.SpecularFactor))
				.Add(
					PartImpostorPair(
						std::bit_cast<uint32_t>(row.LodTargetQuadArea),
						uint32_t(row.Alpha) | uint32_t(row.Resample) << 8 |
							(row.LodImpostorDistance > 0.0f ? 1u << 16 : 0u)
					)
				);
			static_assert(std::extent_v<decltype(row.LodMeshes)> == 3);
			key.Add(PartImpostorPair(row.LodMeshes[0].Id(), row.LodMeshes[1].Id()))
				.Add(row.LodMeshes[2].Id());
			return key.Value();
		}
	}

	// --- Choosing -------------------------------------------------------------

	void PartImpostors::Clear() {
		Looks.clear();
		LookRows.clear();
		Shown.clear();
		ShownLooks.clear();
		AloneSlots.clear();
		Cast.clear();
		Pictured.clear();
		Hidden.clear();
		Candidates.clear();
		Listed = false;
		Last = {};
		Sent = false;
	}

	uint32_t PartImpostors::LookOf(
		RendererAccess::Impl &state, const View &view, const scene::DrawInstance &row, uint32_t index
	) {
		const uint64_t key = PartImpostorKey(row);
		const auto [found, made] = LookRows.try_emplace(key, uint32_t(Looks.size()));
		if (!made) return found->second;
		Look &look = Looks.emplace_back();
		look.Key = key;
		look.Row = index;
		look.Thickness = PartThickness(row);
		look.Specular = row.SpecularFactor;
		look.Asked = row.LodImpostorDistance > 0.0f;
		const core::Name content = view.ContentOwnerOf(row.SourceWorld);
		const core::Name world = row.SourceWorld.IsValid() ? row.SourceWorld : view.WorldName;
		const auto meshOf = [&](const core::Name &name) -> const MeshEntry * {
			const core::Name owner = state.ViewMeshOwner(name, content, world);
			return name.IsValid() && state.Meshes.Has(name, owner) ? &state.Meshes.Resolve(name, owner)
																   : nullptr;
		};
		look.Mesh = meshOf(row.Mesh);
		if (look.Mesh == nullptr) return found->second;
		// Two worlds can each have a made mesh of this name.
		look.Key = scene::MixSignature(key, state.ViewMeshOwner(row.Mesh, content, world).Id());
		const MeshEntry *coarsest = look.Mesh;
		for (uint8_t level = 1; level < row.LodLevels; ++level) {
			const MeshEntry *const mesh = meshOf(row.LodMeshes[level - 1]);
			if (mesh == nullptr) break;
			coarsest = mesh;
		}
		look.Triangles = coarsest->Whole.IndexCount / 3;
		look.Pixels = scene::ImpostorPixels(
			look.Triangles,
			row.LodTargetQuadArea > 0.0f ? row.LodTargetQuadArea : scene::DEFAULT_TARGET_QUAD_AREA
		);
		look.Fits = look.Triangles >= PART_IMPOSTOR_LEAST_TRIANGLES;
		if (look.Fits) look.Atlas = state.Impostors->Find(look.Key, *look.Mesh);
		return found->second;
	}

	PartImpostors::Candidate
	PartImpostors::CandidateOf(const scene::DrawInstance &row, uint32_t index, uint32_t slot) {
		return {
			row.Frame.Position,
			row.HalfExtent.Magnitude(),
			std::max(row.LodImpostorDistance, 0.0f),
			index,
			slot,
		};
	}

	bool PartImpostors::SmallEnough(const Candidate &part, const PartImpostorEye &eye) {
		const float distance = (part.Position - eye.Position).Magnitude();
		if (part.Asked > 0.0f) return distance > part.Asked * (1.0f - scene::IMPOSTOR_FADE);
		// A flat eye sees the same size at any distance.
		return 2.0f * part.Radius * eye.Focal < scene::IMPOSTOR_PIXELS * (eye.Flat ? 1.0f : distance);
	}

	uint32_t PartImpostors::FadeOf(
		RendererAccess::Impl &state,
		const View &view,
		const PartImpostorEye &eye,
		const scene::DrawInstance &row,
		const Candidate &part,
		uint32_t &which
	) {
		which = LookOf(state, view, row, part.Row);
		Look &look = Looks[which];
		if (!look.Fits) return 0;
		const float distance = (part.Position - eye.Position).Magnitude();
		float share =
			state.ImpostorsEverywhere ? 1.0f
			: part.Asked > 0.0f
				? scene::ImpostorShare(distance, part.Asked)
				: scene::ImpostorShare(
					  eye.Flat ? 1.0f : distance, scene::ImpostorDistance(part.Radius, look.Pixels, eye.Focal)
				  );
		if (distance < PART_IMPOSTOR_NEAREST * part.Radius) {
			const core::Vector3 from = row.Frame.PointToObjectSpace(eye.Position) / row.HalfExtent;
			share = std::min(share, scene::ImpostorShare(from.Magnitude(), PART_IMPOSTOR_NEAREST));
		}
		if (share <= 0.0f) return 0;
		if (state.MeshDeform != nullptr && state.MeshDeform->HasDeformed() &&
			state.MeshDeform->SkinWord(
				row.SourceWorld.IsValid() ? row.SourceWorld : view.WorldName, row.Source, *look.Mesh
			) != UINT32_MAX)
			return 0;
		++look.Wanting;
		// The space of a thin part leaves fewer digits for the place it stands at.
		if (const float thickness = PartThickness(row); thickness > look.Thickness) {
			look.Thickness = thickness;
			look.Row = part.Row;
		}
		if (look.Atlas == nullptr) return 0;
		return share >= 1.0f ? WHOLE : std::clamp<uint32_t>(uint32_t(share * float(WHOLE)), 1, WHOLE - 1);
	}

	void PartImpostors::WantAll(
		RendererAccess::Impl &state, const View &view, std::span<const scene::DrawInstance> rows
	) {
		for (const Look &look : Looks)
			if (look.Wanting != 0 && (state.ImpostorsEverywhere || look.Asked ||
									  uint64_t(look.Wanting) * look.Triangles >= PART_IMPOSTOR_LEAST_SPARED))
				Want(state, view, look, rows);
	}

	void PartImpostors::Select(
		RendererAccess::Impl &state,
		const View &view,
		const PartImpostorEye &eye,
		std::span<const scene::DrawInstance> rows,
		std::vector<uint32_t> &order,
		size_t &opaque
	) {
		Clear();
		if (state.Impostors == nullptr || state.WireframeMode || state.UntexturedMode) return;
		ENGINE_PROFILE_CAT("choose part impostors", core::ProfileCategory::Render);
		const bool everywhere = state.ImpostorsEverywhere;
		size_t kept = 0;
		const size_t head = std::min(opaque, order.size());
		for (size_t at = 0; at < head; ++at) {
			const uint32_t index = order[at];
			order[kept++] = index;
			if (index >= rows.size()) continue;
			const scene::DrawInstance &row = rows[index];
			if (everywhere ? row.LodImpostorDistance < 0.0f : !scene::MayEndInImpostor(row)) continue;
			// Most rows are too large for any impostor, and are left without a look.
			const Candidate part = CandidateOf(row, index, 0);
			if ((!everywhere && !SmallEnough(part, eye)) || !PartImpostorPlain(row)) continue;
			uint32_t which = 0;
			const uint32_t fade = FadeOf(state, view, eye, row, part, which);
			if (fade == 0) continue;
			Look &look = Looks[which];
			if (fade == WHOLE) {
				--kept;
				Last.Spared += look.Triangles;
			} else {
				++Last.Changing;
			}
			++look.Count;
			Shown.push_back({index, fade});
			ShownLooks.push_back(which);
		}
		if (kept != head) {
			std::copy(
				order.begin() + std::ptrdiff_t(head), order.end(), order.begin() + std::ptrdiff_t(kept)
			);
			order.resize(order.size() - (head - kept));
			opaque = kept;
		}
		if (Looks.empty() || !Load(state)) return;
		WantAll(state, view, rows);

		// Each look's rows together, in the order they came.
		uint32_t first = 0;
		for (Look &look : Looks) {
			look.First = first;
			first += std::exchange(look.Count, 0);
			Last.Looks += look.First != first ? 1 : 0;
		}
		std::vector<ShownRow> sorted(Shown.size());
		for (size_t shown = 0; shown < Shown.size(); ++shown) {
			Look &look = Looks[ShownLooks[shown]];
			sorted[look.First + look.Count++] = Shown[shown];
		}
		Shown = std::move(sorted);
		Last.Shown = uint32_t(Shown.size());
	}

	void PartImpostors::SelectPictures(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		const View &view,
		uint32_t slots,
		std::span<const PartPictureLook> looks
	) {
		Pictured.clear();
		Hidden.clear();
		if (state.Impostors == nullptr || state.WireframeMode || state.UntexturedMode) return;
		ENGINE_PROFILE_CAT("choose picture impostors", core::ProfileCategory::Portals);
		const std::span<const scene::DrawInstance> rows = state.SceneInstances;
		const std::vector<uint32_t> &residents = state.SlotAt(state.ActiveSlot).InstanceIndices;
		const bool everywhere = state.ImpostorsEverywhere;
		if (!std::exchange(Listed, true)) {
			const uint32_t end =
				uint32_t(std::min({size_t(slots), state.SceneOrder.size(), residents.size()}));
			for (uint32_t slot = 0; slot < end; ++slot) {
				const uint32_t index = state.SceneOrder[slot];
				if (index >= rows.size()) continue;
				const scene::DrawInstance &row = rows[index];
				if ((everywhere ? row.LodImpostorDistance < 0.0f : !scene::MayEndInImpostor(row)) ||
					!PartImpostorPlain(row))
					continue;
				// The slot of bodies or of a group stands for many things, not for its row.
				if (StandsForMany(state, slot)) continue;
				Candidates.push_back(CandidateOf(row, index, slot));
			}
		}
		if (Candidates.empty() || !Load(state) || !LoadPicture(state)) return;
		std::vector<ShadowRow> shown;
		for (uint32_t picture = 0; picture < looks.size(); ++picture) {
			const PartPictureLook &look = looks[picture];
			if (!look.Used) continue;
			const graph::Frustum frustum = graph::Frustum::FromViewProjection(look.ViewProjection);
			for (const Candidate &part : Candidates) {
				if ((!everywhere && !SmallEnough(part, look.Eye)) ||
					(part.Slot < look.Drawn.size() && look.Drawn[part.Slot] == 0) ||
					!frustum.Intersects(part.Position, part.Radius) ||
					// An impostor holds only the side that faces the eye. Where a mirror or a
					// doorway cuts that away, the mesh still shows what is behind it.
					frustum.Planes[graph::Frustum::Near].SignedDistance(part.Position) < part.Radius)
					continue;
				uint32_t which = 0;
				const uint32_t fade = FadeOf(state, view, look.Eye, rows[part.Row], part, which);
				if (fade == 0) continue;
				shown.push_back({residents[part.Slot], which, picture, fade});
				if (fade == WHOLE) Hidden.push_back({picture, part.Slot});
			}
		}
		WantAll(state, view, rows);
		if (shown.empty()) return;
		if (!PictureRows.Send(state.Device, command, Group(shown, Pictured))) {
			// Their meshes are drawn instead.
			Pictured.clear();
			Hidden.clear();
			return;
		}
		Last.Pictured += uint32_t(shown.size());
	}

	void PartImpostors::Hide(size_t picture, uint32_t slots, std::vector<uint8_t> &mask) const {
		const auto [first, last] = std::ranges::equal_range(Hidden, picture, {}, &HiddenSlot::Picture);
		if (first == last) return;
		if (mask.empty()) mask.assign(slots, 1);
		for (auto hidden = first; hidden != last; ++hidden)
			if (hidden->Slot < mask.size()) mask[hidden->Slot] = 0;
	}

	void PartImpostors::Want(
		RendererAccess::Impl &state,
		const View &view,
		const Look &look,
		std::span<const scene::DrawInstance> rows
	) {
		const scene::DrawInstance &row = rows[look.Row];
		const core::Name content = view.ContentOwnerOf(row.SourceWorld);
		const core::Name world = row.SourceWorld.IsValid() ? row.SourceWorld : view.WorldName;
		uint64_t recipe = 1;
		ContentHash worn;
		worn.Add(uint64_t(PackColour({row.SurfaceColour.R, row.SurfaceColour.G, row.SurfaceColour.B, 1.0f})))
			.Add(uint64_t(PackAppearance(row.Alpha, row.AlphaCutoff, row.Resample)))
			.Add(PartImpostorChannels(row));
		bool ready = true, blurred = false;
		const auto read = [&](const core::Name &name) {
			if (!name.IsValid() || !ready) return;
			// A set of tiles is drawn once for each, which a picture need not be told
			// apart from; its tiles are awaited like any other texture.
			const auto one = [&](const core::Name &texture) {
				const core::Name owner =
					state.TextureContentOwnerWithFallback(texture, content, world, view.WorldName);
				ready = ready && (state.Textures.Find(texture, owner) != nullptr ||
								  !state.AwaitingTexture(texture, owner));
				worn.Add(texture.Id()).Add(owner.Id());
				recipe = scene::MixSignature(recipe, state.Textures.ContentRevisionOf(texture, owner));
				blurred = blurred || BlursImpostor(state.Textures, texture, owner);
				// A sheet that plays has no one picture.
				const FlipbookCell cell = state.Textures.CellOf(texture, state.AnimationSeconds, owner);
				ready = ready && cell.Scale == 1.0f;
			};
			if (scene::IsTileSet(name.Text())) {
				for (const auto &tile : state.TileSetOf(name))
					one(tile.Texture);
				return;
			}
			one(name);
		};
		for (const core::Name &name :
			 {row.Texture,
			  row.NormalMap,
			  row.RoughnessMap,
			  row.OcclusionMap,
			  row.MetalnessMap,
			  row.PackedPbrMap}) {
			// Which map it is counts, whether the others are there or not.
			worn.Add(name.Id());
			read(name);
		}
		if (!row.Texture.IsValid())
			for (const core::Name &name : look.Mesh->Textures)
				read(name);
		if (!ready) return;

		ImpostorSubject subject;
		subject.Key = look.Key;
		subject.Look = worn.Value();
		subject.Recipe = recipe;
		subject.Blurred = blurred;
		subject.Mesh = look.Mesh;
		subject.Worth = double(look.Wanting) * look.Triangles;
		subject.Draw = [this, &state, index = look.Row](
						   SDL_GPUCommandBuffer *command,
						   SDL_GPURenderPass *pass,
						   const ImpostorBox &box,
						   std::span<const ImpostorAxes> axes,
						   uint32_t first
					   ) {
			// Any row that looks right will do: it is drawn where it stands, through a
			// camera that undoes that.
			if (state.ActiveInstanceWorld == nullptr || index >= state.SceneSlotOfSource.size()) return false;
			const uint32_t draw = state.SceneSlotOfSource[index];
			const std::vector<uint32_t> &residents = state.SlotAt(state.ActiveSlot).InstanceIndices;
			if (draw >= residents.size() || draw >= state.SlotLod.size()) return false;
			const GpuInstance &placed = state.ActiveInstanceWorld->Instances.Row(residents[draw]);
			const glm::quat turn = UnpackRotation(placed.Rotation);
			const glm::mat4 undo = glm::scale(glm::mat4(1.0f), 1.0f / placed.Scale) *
								   glm::mat4_cast(glm::conjugate(turn)) *
								   glm::translate(glm::mat4(1.0f), -placed.Position);
			LightingUniforms lighting{};
			// A normal is divided by the scale on the way out, so it is multiplied back.
			const glm::mat3 back = glm::mat3_cast(turn);
			lighting.Direction = glm::vec4(back[0] * placed.Scale.x, 0.0f);
			lighting.Ambient = glm::vec4(back[1] * placed.Scale.y, 0.0f);
			lighting.Direct = glm::vec4(back[2] * placed.Scale.z, 0.0f);
			state.BindPipeline(
				pass,
				BakeWhole,
				RendererAccess::Impl::PipelineFamily::Other,
				PackTargetFormats(IMPOSTOR_FORMATS, state.DepthFormat)
			);
			state.BindInstanceBuffers(pass);
			const SDL_GPUBufferBinding indices{state.Meshes.Indices(), 0};
			SDL_BindGPUIndexBuffer(pass, &indices, SDL_GPU_INDEXELEMENTSIZE_32BIT);
			// The finest mesh, whatever level the camera would choose for the row.
			const uint32_t level = std::exchange(state.SlotLod[draw], NO_LOD_DRAW);
			uint32_t calls = 0;
			uint64_t triangles = 0;
			for (size_t column = 0; column < axes.size(); ++column) {
				ImpostorColumn(pass, first + uint32_t(column));
				auto frame = FrameUniforms::OfOwnDepth(ImpostorClip(box, axes[column]) * undo);
				frame.Anchor.LeaveTint();
				SDL_PushGPUVertexUniformData(command, 0, &frame, sizeof(frame));
				calls += state.DrawSlots(
					command, pass, draw, 1, &lighting, nullptr, nullptr, nullptr, nullptr, 0, triangles
				);
			}
			state.SlotLod[draw] = level;
			return calls != 0;
		};
		state.Impostors->Want(std::move(subject));
	}

	// --- Drawing --------------------------------------------------------------

	bool PartImpostors::Load(RendererAccess::Impl &state) {
		if (Tried) return Surface != nullptr && BakeWhole != nullptr;
		Tried = true;
		SDL_GPUShader *const whole = state.LoadShader("opaque.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1, 6);
		SDL_GPUShader *const packed =
			state.LoadShader("packed-opaque.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 2, 5);
		SDL_GPUShader *const bake =
			state.LoadShader("impostor-bake-part.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 11, 1);
		if (whole != nullptr && packed != nullptr && bake != nullptr) {
			std::array<SDL_GPUColorTargetDescription, IMPOSTOR_FORMATS.size()> images{};
			for (size_t image = 0; image < images.size(); ++image)
				images[image].format = IMPOSTOR_FORMATS[image];
			SDL_GPUGraphicsPipelineCreateInfo info = state.VariantOpaqueInfo;
			info.vertex_shader = whole;
			info.fragment_shader = bake;
			info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
			info.depth_stencil_state.enable_depth_test = true;
			info.depth_stencil_state.enable_depth_write = true;
			info.depth_stencil_state.compare_op = OwnDepth::NEARER;
			info.target_info.color_target_descriptions = images.data();
			info.target_info.num_color_targets = Uint32(images.size());
			info.target_info.depth_stencil_format = state.DepthFormat;
			BakeWhole = state.Graphics.Create(info);
			info.vertex_shader = packed;
			info.vertex_input_state = {};
			BakePacked = state.Graphics.Create(info);
		}
		SDL_GPUShader *const vertex =
			state.LoadShader("part-impostor.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 2, 5);
		SDL_GPUShader *const fragment =
			state.LoadShader("part-impostor.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 3, 1);
		if (vertex != nullptr && fragment != nullptr) {
			SDL_GPUGraphicsPipelineCreateInfo info = state.VariantOpaqueInfo;
			info.vertex_shader = vertex;
			info.fragment_shader = fragment;
			info.vertex_input_state = {};
			info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
			info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			info.depth_stencil_state.enable_depth_test = true;
			info.depth_stencil_state.enable_depth_write = true;
			info.depth_stencil_state.compare_op = SceneDepth::NEARER;
			info.target_info.color_target_descriptions = state.VariantGBufferTargets.data();
			info.target_info.num_color_targets = Uint32(state.VariantGBufferTargets.size());
			info.target_info.depth_stencil_format = state.DepthFormat;
			Surface = state.Graphics.Create(info);
		}
		for (SDL_GPUShader *const shader : {whole, packed, bake, vertex, fragment})
			state.Graphics.ReleaseShader(shader);
		if (Surface != nullptr && BakeWhole != nullptr) return true;
		ENGINE_WARN("impostors: far parts keep their coarsest mesh: {}", SDL_GetError());
		return false;
	}

	bool PartImpostors::RowBuffer::Send(
		SDL_GPUDevice *device, SDL_GPUCommandBuffer *command, std::span<const ShownRow> rows
	) {
		const uint32_t count = uint32_t(rows.size());
		if (Capacity < count) {
			Release(device);
			Capacity = std::max(count + count / 2, 256u);
			SDL_GPUBufferCreateInfo info{};
			info.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
			info.size = Capacity * uint32_t(sizeof(ShownRow));
			Buffer = gpu::CreateBuffer(device, &info);
			SDL_GPUTransferBufferCreateInfo upload{};
			upload.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
			upload.size = info.size;
			Transfer = gpu::CreateTransferBuffer(device, &upload);
		}
		void *const mapped = Buffer != nullptr && Transfer != nullptr
								 ? SDL_MapGPUTransferBuffer(device, Transfer, true)
								 : nullptr;
		if (mapped == nullptr) {
			ENGINE_WARN("impostors: no buffer of {} rows: {}", count, SDL_GetError());
			Capacity = 0;
			return false;
		}
		std::memcpy(mapped, rows.data(), rows.size_bytes());
		SDL_UnmapGPUTransferBuffer(device, Transfer);
		SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
		if (copy == nullptr) return false;
		const SDL_GPUTransferBufferLocation from{Transfer, 0};
		const SDL_GPUBufferRegion to{Buffer, 0, uint32_t(rows.size_bytes())};
		gpu::UploadBuffer(copy, &from, &to, true, "part impostors");
		SDL_EndGPUCopyPass(copy);
		return true;
	}

	void PartImpostors::RowBuffer::Release(SDL_GPUDevice *device) {
		if (Buffer != nullptr) gpu::ReleaseBuffer(device, std::exchange(Buffer, nullptr));
		if (Transfer != nullptr) gpu::ReleaseTransferBuffer(device, std::exchange(Transfer, nullptr));
		Capacity = 0;
	}

	void
	PartImpostors::BindRows(RendererAccess::Impl &state, SDL_GPURenderPass *pass, const RowBuffer &rows) {
		state.BindInstanceBuffers(pass);
		SDL_BindGPUVertexStorageBuffers(pass, 4, &rows.Buffer, 1);
	}

	bool PartImpostors::Send(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command) {
		if (Shown.empty() || Surface == nullptr) return false;
		if (Sent) return true;
		const std::vector<uint32_t> &residents = state.SlotAt(state.ActiveSlot).InstanceIndices;
		std::vector<ShownRow> rows(Shown.size());
		for (size_t shown = 0; shown < Shown.size(); ++shown)
			rows[shown] = {residents[state.SceneSlotOfSource[Shown[shown].Row]], Shown[shown].Fade};
		if (!Rows.Send(state.Device, command, rows)) return false;
		for (const ShownRow &row : rows)
			if (row.Fade == WHOLE) AloneSlots.push_back(row.Row);
		Sent = true;
		return true;
	}

	uint32_t PartImpostors::Draw(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		SDL_GPURenderPass *pass,
		const glm::mat4 &viewProjection,
		TargetFormats formats
	) {
		if (!Sent) return 0;
		state.Graphics.Bind(pass, Surface, formats);
		BindRows(state, pass, Rows);
		const PassClip clip = PassClip::OfScene(viewProjection);
		SDL_PushGPUVertexUniformData(command, 0, &clip, sizeof(clip));
		const glm::vec4 from = ImpostorEye(viewProjection);
		uint32_t calls = 0;
		for (const Look &look : Looks) {
			if (look.Count == 0) continue;
			BindPartAtlas(state, command, pass, *look.Atlas, from);
			const PartImpostorUniforms material =
				PartImpostorMaterial(clip, look.Specular, state.ImpostorsTinted);
			SDL_PushGPUFragmentUniformData(command, 0, &material, sizeof(material));
			SDL_DrawGPUPrimitives(pass, 6, look.Count, 0, look.First);
			++calls;
		}
		return calls;
	}

	uint32_t PartImpostors::DrawMotion(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		SDL_GPURenderPass *pass,
		const glm::mat4 &viewProjection,
		const MotionViews &views,
		std::span<SDL_GPUBuffer *const, 2> before,
		TargetFormats formats
	) {
		if (!Sent) return 0;
		if (!std::exchange(MotionTried, true)) {
			SDL_GPUShader *const vertex =
				state.LoadShader("part-impostor-velocity.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 2, 8);
			SDL_GPUShader *const fragment =
				state.LoadShader("impostor-velocity.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 3, 1);
			if (vertex != nullptr && fragment != nullptr) {
				SDL_GPUColorTargetDescription colour{};
				colour.format = SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT;
				SDL_GPUGraphicsPipelineCreateInfo info = state.VariantOpaqueInfo;
				info.vertex_shader = vertex;
				info.fragment_shader = fragment;
				info.vertex_input_state = {};
				info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
				info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
				info.depth_stencil_state.enable_depth_test = true;
				info.depth_stencil_state.enable_depth_write = false;
				info.depth_stencil_state.compare_op = SceneDepth::NEARER_OR_SAME;
				info.target_info.color_target_descriptions = &colour;
				info.target_info.num_color_targets = 1;
				info.target_info.depth_stencil_format = state.DepthFormat;
				Motion = state.Graphics.Create(info, formats);
			}
			state.Graphics.ReleaseShader(vertex);
			state.Graphics.ReleaseShader(fragment);
			if (Motion == nullptr) ENGINE_WARN("impostors: no motion vectors: {}", SDL_GetError());
		}
		if (Motion == nullptr) return 0;
		state.Graphics.Bind(pass, Motion, formats);
		BindRows(state, pass, Rows);
		SDL_BindGPUVertexStorageBuffers(pass, 6, before.data(), Uint32(before.size()));
		SDL_PushGPUVertexUniformData(command, 0, &views, sizeof(views));
		SDL_PushGPUFragmentUniformData(command, 0, &views, sizeof(views));
		const glm::vec4 from = ImpostorEye(viewProjection);
		uint32_t calls = 0;
		for (const Look &look : Looks) {
			if (look.Count == 0) continue;
			BindPartAtlas(state, command, pass, *look.Atlas, from);
			SDL_DrawGPUPrimitives(pass, 6, look.Count, 0, look.First);
			++calls;
		}
		return calls;
	}

	// --- The sun's far map ----------------------------------------------------

	bool PartImpostors::HasAtlas() const {
		return std::ranges::any_of(Looks, [](const Look &look) { return look.Atlas != nullptr; });
	}

	uint32_t PartImpostors::ShadowLook(
		const RendererAccess::Impl &state, const View &view, const scene::DrawInstance &row, float focal
	) const {
		const float across = 2.0f * row.HalfExtent.Magnitude() * focal;
		if (across > scene::IMPOSTOR_PIXELS ||
			(state.ImpostorsEverywhere ? row.LodImpostorDistance < 0.0f : !scene::MayEndInImpostor(row)) ||
			!PartImpostorPlain(row))
			return NO_LOOK;
		const auto found = LookRows.find(PartImpostorKey(row));
		if (found == LookRows.end()) return NO_LOOK;
		const Look &look = Looks[found->second];
		if (look.Atlas == nullptr || across > look.Pixels) return NO_LOOK;
		if (state.MeshDeform != nullptr && state.MeshDeform->HasDeformed() &&
			state.MeshDeform->SkinWord(
				row.SourceWorld.IsValid() ? row.SourceWorld : view.WorldName, row.Source, *look.Mesh
			) != UINT32_MAX)
			return NO_LOOK;
		return found->second;
	}

	std::vector<PartImpostors::ShownRow>
	PartImpostors::Group(std::span<const ShadowRow> rows, std::vector<LookRun> &runs) const {
		runs.clear();
		// Each look's rows together, map by map.
		const auto place = [&](const ShadowRow &row) { return size_t(row.Map) * Looks.size() + row.Look; };
		size_t groups = 0;
		for (const ShadowRow &row : rows)
			groups = std::max(groups, place(row) + 1);
		std::vector<uint32_t> places(groups + 1);
		for (const ShadowRow &row : rows)
			++places[place(row) + 1];
		for (size_t group = 0; group < groups; ++group) {
			const uint32_t count = places[group + 1];
			places[group + 1] += places[group];
			if (count != 0)
				runs.push_back(
					{uint32_t(group % Looks.size()), places[group], count, uint32_t(group / Looks.size())}
				);
		}
		std::vector<ShownRow> sorted(rows.size());
		for (const ShadowRow &row : rows)
			sorted[places[place(row)]++] = {row.Resident, row.Fade};
		return sorted;
	}

	bool PartImpostors::SendShadows(
		RendererAccess::Impl &state, SDL_GPUCommandBuffer *command, std::span<const ShadowRow> rows
	) {
		Cast.clear();
		if (rows.empty()) return true;
		if (!std::exchange(ShadowTried, true)) {
			SDL_GPUShader *const vertex =
				state.LoadShader("part-impostor.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 2, 5);
			SDL_GPUShader *const fragment =
				state.LoadShader("impostor-shadow.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 3, 1);
			if (vertex != nullptr && fragment != nullptr) {
				SDL_GPUGraphicsPipelineCreateInfo info = state.VariantShadowInfo;
				info.vertex_shader = vertex;
				info.fragment_shader = fragment;
				info.vertex_input_state = {};
				info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
				Shadow = state.Graphics.Create(info);
			}
			state.Graphics.ReleaseShader(vertex);
			state.Graphics.ReleaseShader(fragment);
			if (Shadow == nullptr) ENGINE_WARN("impostors: parts cast their meshes: {}", SDL_GetError());
		}
		if (Shadow == nullptr) return false;
		const std::vector<ShownRow> sorted = Group(rows, Cast);
		if (ShadowRows.Send(state.Device, command, sorted)) return true;
		Cast.clear();
		return false;
	}

	uint32_t PartImpostors::DrawShadows(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		SDL_GPURenderPass *pass,
		uint32_t map,
		const glm::mat4 &viewProjection,
		TargetFormats formats
	) {
		if (!CastsShadows(map)) return 0;
		state.Graphics.Bind(pass, Shadow, formats);
		BindRows(state, pass, ShadowRows);
		const PassClip clip = PassClip::OfOwnDepth(viewProjection);
		SDL_PushGPUVertexUniformData(command, 0, &clip, sizeof(clip));
		SDL_PushGPUFragmentUniformData(command, 0, &clip, sizeof(clip));
		const glm::vec4 from = ImpostorEye(viewProjection);
		uint32_t calls = 0;
		for (const LookRun &run : Cast) {
			if (run.Map != map) continue;
			BindPartAtlas(state, command, pass, *Looks[run.Look].Atlas, from);
			SDL_DrawGPUPrimitives(pass, 6, run.Count, 0, run.First);
			++calls;
		}
		return calls;
	}

	// --- Mirrors and doorways --------------------------------------------------

	bool PartImpostors::LoadPicture(RendererAccess::Impl &state) {
		if (std::exchange(PictureTried, true)) return Picture != nullptr;
		SDL_GPUShader *const vertex =
			state.LoadShader("part-impostor.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 2, 5);
		SDL_GPUShader *const fragment =
			state.LoadShader("part-impostor-forward.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 6, 4, 1);
		if (vertex != nullptr && fragment != nullptr) {
			SDL_GPUColorTargetDescription light{};
			light.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			SDL_GPUGraphicsPipelineCreateInfo info = state.VariantOpaqueInfo;
			info.vertex_shader = vertex;
			info.fragment_shader = fragment;
			info.vertex_input_state = {};
			info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
			info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			info.depth_stencil_state.enable_depth_test = true;
			info.depth_stencil_state.enable_depth_write = true;
			info.depth_stencil_state.compare_op = SceneDepth::NEARER;
			info.target_info.color_target_descriptions = &light;
			info.target_info.num_color_targets = 1;
			info.target_info.depth_stencil_format = state.DepthFormat;
			Picture = state.Graphics.Create(info);
		}
		state.Graphics.ReleaseShader(vertex);
		state.Graphics.ReleaseShader(fragment);
		if (Picture == nullptr)
			ENGINE_WARN("impostors: mirrors and doorways draw meshes: {}", SDL_GetError());
		return Picture != nullptr;
	}

	uint32_t PartImpostors::DrawPicture(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		SDL_GPURenderPass *pass,
		size_t picture,
		const glm::mat4 &viewProjection,
		const PictureLighting &light,
		TargetFormats formats
	) {
		state.Graphics.Bind(pass, Picture, formats);
		BindRows(state, pass, PictureRows);
		const PassClip clip = PassClip::OfScene(viewProjection);
		SDL_PushGPUVertexUniformData(command, 0, &clip, sizeof(clip));
		light.Push(command);
		light.BindAfter(3, pass);
		SDL_GPUBuffer *const crowns = state.CrownRowsBound();
		SDL_BindGPUFragmentStorageBuffers(pass, 0, &crowns, 1);
		const glm::vec4 from = ImpostorEye(viewProjection);
		uint32_t calls = 0;
		for (const LookRun &run : Pictured) {
			if (run.Map != picture) continue;
			const Look &look = Looks[run.Look];
			BindPartAtlas(state, command, pass, *look.Atlas, from, true);
			const PartImpostorUniforms material =
				PartImpostorMaterial(clip, look.Specular, state.ImpostorsTinted);
			SDL_PushGPUFragmentUniformData(command, 3, &material, sizeof(material));
			SDL_DrawGPUPrimitives(pass, 6, run.Count, 0, run.First);
			++calls;
		}
		return calls;
	}

	void PartImpostors::Release(SDL_GPUDevice *device) {
		Clear();
		Rows.Release(device);
		ShadowRows.Release(device);
		PictureRows.Release(device);
	}

	void ReleasePartImpostors(RendererAccess::Impl &state) {
		if (state.PartImpostorDraws == nullptr) return;
		state.PartImpostorDraws->Release(state.Device);
		state.PartImpostorDraws.reset();
	}
}
