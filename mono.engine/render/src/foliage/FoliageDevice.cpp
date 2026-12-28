#include "FoliageDevice.hpp"

#include "ContentHash.hpp"
#include "SceneDepth.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "raytrace/RayMesh.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/View.hpp>
#include <engine/scene/foliage/FoliageShade.hpp>
#include <engine/scene/lod/LevelOfDetail.hpp>

#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/matrix.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <iterator>
#include <limits>
#include <numeric>
#include <optional>
#include <tuple>
#include <utility>

namespace engine::render {
	namespace {
		// `Cull` of `foliage-cull.comp`.
		struct FoliageCullUniforms {
			std::array<glm::vec4, 6> Planes{};
			glm::vec4 Eye{0.0f};
			std::array<uint32_t, 4> Counts{};
			glm::vec4 Limits{0.0f};
		};
		// `Frame` of `foliage-plant.glsl`.
		struct FoliageDrawUniforms {
			PassClip ViewProjection;
			glm::vec4 Sun{0.0f};
			FoliageBreeze Bent;
			// Of `ViewProjection`. Shadow maps leave it alone.
			PassAnchor Anchor;
		};
		static_assert(sizeof(FoliageBreeze) == 48 + 32 * MAXIMUM_FOLIAGE_TREADS);
		// `Motion` of `foliage-velocity.vert`.
		struct FoliageMotionUniforms {
			glm::mat4 Current{1.0f}, Previous{1.0f};
			FoliageBreeze Before;
			PassAnchor CurrentAnchor, PreviousAnchor;
		};
		// `Material` of `foliage-cutout.glsl`.
		struct FoliageMaterialUniforms {
			glm::vec4 Colour{1.0f};
			glm::vec4 Surface{0.0f};
		};
		// `Material` of `foliage-impostor.frag`, whose start is the shadow's.
		struct FoliageImpostorUniforms {
			PassClip ViewProjection;
			glm::vec4 Surface{0.0f};
		};
		// `Material` of `impostor-velocity.frag`.
		struct FoliageImpostorMotionUniforms {
			PassClip Drawn;
			glm::mat4 Current{1.0f}, Previous{1.0f};
		};

		// Where levels one to three start when a species does not say, in sizes of
		// the plant: about 120, 45 and 18 pixels tall at 1440p.
		constexpr std::array<float, scene::FOLIAGE_LODS - 1> FOLIAGE_LEVEL_SIZES{9.0f, 24.0f, 60.0f};
		// The share of a level's distance its fade takes.
		constexpr float FOLIAGE_FADE_SHARE = scene::IMPOSTOR_FADE;
		// Pixels one metre covers at a distance of one, at 1440p and a lens of one,
		// and the smallest triangle worth drawing there, in pixels.
		constexpr float FOLIAGE_FOCAL = 1028.0f;
		constexpr float FOLIAGE_QUAD_AREA = 4.0f;
		constexpr float FOLIAGE_NEVER = 1e12f;
		// What a square metre of leaf takes out of light that passes a cubic metre: half,
		// as leaves lie every way. Leaves in clumps take less, which is for a species'
		// `CrownShade` to say.
		constexpr float FOLIAGE_LEAF_SHADE = 0.5f;
		// A distance no plant is nearer than.
		constexpr float FOLIAGE_AT_ONCE = 1e-3f;
		// Metres a plant's top may stand up for it to count as low, whether it casts a shadow or
		// not. It lies between the tallest built-in agave and the lowest gorse.
		constexpr float FOLIAGE_LOW = 0.9f;
		// The least a plant moves between two frames to have it drawn, in pixels, and
		// how fast a lean and a shake go at most, in shares of their reach a second.
		constexpr float FOLIAGE_LEAST_MOTION = 0.05f;
		constexpr float FOLIAGE_LEAN_RATE = 3.0f, FOLIAGE_SHAKE_RATE = 10.0f;
		// Characters further from the eye than this bend nothing, and in the last
		// share of it ever less.
		constexpr float FOLIAGE_TREAD_REACH = 60.0f;
		constexpr float FOLIAGE_TREAD_FADE = 0.25f;
		// Seconds the trail takes to come most of the way after the feet, and how
		// long it may get.
		constexpr float FOLIAGE_TREAD_RISE = 0.45f;
		constexpr float FOLIAGE_TREAD_LONGEST = 4.0f;
		// Seconds in which a character that comes or goes does so.
		constexpr float FOLIAGE_TREAD_ARRIVE = 0.15f;
		// Feet that go further than this in one frame did not walk.
		constexpr float FOLIAGE_TREAD_JUMP = 6.0f;
		// How far a push takes a plant's middle at most, in distances from its root:
		// twice the sine of half of `FOLIAGE_TREAD_TURN` in `foliage-plant.glsl`.
		constexpr float FOLIAGE_TREAD_LEAN = 1.2f;
		// Groups in one row of a dispatch, under the device's limit of 65535.
		constexpr uint32_t FOLIAGE_GROUP_ROW = 32768;
		// Frames a field nobody shows keeps its plants.
		constexpr uint64_t FOLIAGE_KEPT_FRAMES = 180;
		// Batches a visible plant's word can name.
		constexpr size_t MAXIMUM_VISIBLE_BATCHES = 1u << 20;
		// What an eye knows of the batches holds for this many metres around where it looked,
		// and while its lens is within this factor of what it was.
		constexpr float FOLIAGE_STRIDE = 4.0f;
		constexpr float FOLIAGE_LENS_ROOM = 1.1f;
		// The same for how far the picture of an eye with parallel rays goes past its edges. The
		// sun's near map swings about the camera as it turns.
		constexpr float FOLIAGE_MAP_ROOM = 48.0f;
		// A plant the near plane cuts, but for a lens wider than 150 degrees, is no further from
		// the eye than this many times its own reach.
		constexpr float FOLIAGE_CUT_REACH = 8.0f;

		constexpr SDL_GPUVertexBufferDescription FOLIAGE_VERTICES[] = {
			{0, sizeof(assets::MeshVertex), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0},
		};
		constexpr SDL_GPUVertexAttribute FOLIAGE_ATTRIBUTES[] = {
			{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(assets::MeshVertex, Position)},
			{1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(assets::MeshVertex, Normal)},
			{2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(assets::MeshVertex, TexCoord)},
		};

		// What every pipeline that draws plants starts from.
		SDL_GPUGraphicsPipelineCreateInfo FoliagePipeline(SDL_GPUShader *vertex, SDL_GPUShader *fragment) {
			SDL_GPUGraphicsPipelineCreateInfo info{};
			info.vertex_shader = vertex;
			info.fragment_shader = fragment;
			info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
			info.vertex_input_state.vertex_buffer_descriptions = FOLIAGE_VERTICES;
			info.vertex_input_state.num_vertex_buffers = uint32_t(std::size(FOLIAGE_VERTICES));
			info.vertex_input_state.vertex_attributes = FOLIAGE_ATTRIBUTES;
			info.vertex_input_state.num_vertex_attributes = uint32_t(std::size(FOLIAGE_ATTRIBUTES));
			// A leaf is one sheet seen from both sides.
			info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
			info.rasterizer_state.enable_depth_clip = true;
			info.depth_stencil_state.enable_depth_test = true;
			info.target_info.has_depth_stencil_target = true;
			return info;
		}

		// The eye levels are chosen from, as the shaders have it.
		glm::vec4 FoliageEyeOf(const FoliageLook &look) {
			return glm::vec4(
				FoliageVector(look.Eye), look.Away > 0.0f ? -(look.Away * look.Lens) : look.Lens
			);
		}

		// How far everything is inside of a plane that does not cut.
		constexpr float NO_PLANE = 1e9f;

		// The planes of a clip matrix, six of them, pointing in. The fifth is the near one.
		std::array<glm::vec4, 6> FoliagePlanes(const FoliageLook &look) {
			const glm::mat4 rows = glm::transpose(look.ViewProjection);
			std::array<glm::vec4, 6> planes{
				rows[3] + rows[0],
				rows[3] - rows[0],
				rows[3] + rows[1],
				rows[3] - rows[1],
				rows[2],
				rows[3] - rows[2]
			};
			for (size_t plane = 0; plane < planes.size(); ++plane)
				planes[plane] = plane >= 4 && !look.Ends
									? glm::vec4(0.0f, 0.0f, 0.0f, NO_PLANE)
									: planes[plane] / std::max(glm::length(glm::vec3(planes[plane])), 1e-12f);
			return planes;
		}

		// Planes seen from a field's own frame.
		std::array<glm::vec4, 6>
		FoliagePlanesIn(const std::array<glm::vec4, 6> &planes, const glm::vec3 &at, const glm::quat &turn) {
			std::array<glm::vec4, 6> local{};
			const glm::quat back = glm::conjugate(turn);
			for (size_t plane = 0; plane < planes.size(); ++plane) {
				const glm::vec3 normal(planes[plane]);
				local[plane] = glm::vec4(back * normal, planes[plane].w + glm::dot(normal, at));
			}
			return local;
		}

		// Whether an eye has no vanishing point.
		bool FoliageRaysParallel(const FoliageLook &look) {
			const glm::mat4 &matrix = look.ViewProjection;
			return matrix[0][3] == 0.0f && matrix[1][3] == 0.0f && matrix[2][3] == 0.0f;
		}

		bool
		FoliageBoxSeen(const std::array<glm::vec4, 6> &planes, const glm::vec3 &low, const glm::vec3 &high) {
			const glm::vec3 centre = (low + high) * 0.5f, half = (high - low) * 0.5f;
			return std::ranges::all_of(planes, [&](const glm::vec4 &plane) {
				const glm::vec3 normal(plane);
				return glm::dot(normal, centre) + glm::dot(glm::abs(normal), half) + plane.w >= 0.0f;
			});
		}

		// How far a plant of scale one reaches past its origin, wind and feet and all.
		float FoliageReachOf(const FoliageSpeciesRow &row) {
			return glm::length(glm::vec3(row.Centre)) + row.Centre.w + row.Wind.x + row.Wind.y + row.Wind.w;
		}

		// The nearest and farthest a point of a box is.
		std::pair<float, float>
		FoliageBoxDistance(const glm::vec3 &eye, const glm::vec3 &low, const glm::vec3 &high) {
			const glm::vec3 centre = (low + high) * 0.5f, half = (high - low) * 0.5f;
			const glm::vec3 offset = glm::abs(eye - centre);
			return {glm::length(glm::max(offset - half, glm::vec3(0.0f))), glm::length(offset + half)};
		}

		// What of a look decides which plants it draws and how.
		uint64_t FoliageLookContent(const FoliageLook &look) {
			return ContentHash()
				.AddRow(FoliagePlanes(look))
				.AddRow(FoliageEyeOf(look))
				.AddRow(look.Reach)
				.AddRow(look.Thins)
				.Add(look.Skip)
				.Value();
		}

	}

	std::pair<uint64_t, core::Name> FoliageWorldOf(const View &view) {
		if (view.ParticleWorldName.IsValid()) return {view.ParticleWorld, view.ParticleWorldName};
		return {view.World, view.WorldName};
	}

	core::Name FoliageMeshOwner(const RendererAccess::Impl &state, const View &view, const core::Name &name) {
		const core::Name content = view.ContentOwnerOf(view.WorldName), world = FoliageWorldOf(view).second;
		const core::Name own = state.ViewMeshOwner(name, content, world);
		return world == view.WorldName || state.Meshes.Has(name, own)
				   ? own
				   : state.ViewMeshOwner(name, content, view.WorldName);
	}

	core::Name FoliageTextureOwner(
		const RendererAccess::Impl &state, const View &view, const core::Name &name, const core::Name &mesh
	) {
		return state.TextureContentOwnerWithFallback(name, mesh, FoliageWorldOf(view).second, view.WorldName);
	}

	uint64_t FoliageFieldKey(uint64_t world, const core::Name &name, ecs::Entity source) {
		return scene::MixSignature(scene::MixSignature(world, name.Id()), source.Id);
	}

	// --- Plants on the device -------------------------------------------------

	bool FoliageDevice::Load(RendererAccess::Impl &state) {
		if (Tried) return Ready;
		Tried = true;
		CullPipeline = state.LoadComputePipeline("foliage-cull.comp", 0, 4, 0, 2, FOLIAGE_CHUNK, 1);
		ArgumentsPipeline = state.LoadComputePipeline("foliage-args.comp", 0, 2, 0, 1, 64, 1);
		Vertex = state.LoadShader("foliage.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1, 5);
		Fragment = state.LoadShader("foliage.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1);
		ShadowVertex = state.LoadShader("foliage-shadow.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1, 5);
		ShadowFragment = state.LoadShader("foliage-shadow.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1);
		if (!CullPipeline || !ArgumentsPipeline || !Vertex || !Fragment || !ShadowVertex || !ShadowFragment) {
			ENGINE_WARN("foliage: its shaders did not load, so no plant is drawn");
			return false;
		}
		SDL_GPUGraphicsPipelineCreateInfo info = FoliagePipeline(Vertex, Fragment);
		info.depth_stencil_state.enable_depth_write = true;
		info.depth_stencil_state.compare_op = SceneDepth::NEARER;
		info.target_info.color_target_descriptions = state.VariantGBufferTargets.data();
		info.target_info.num_color_targets = Uint32(state.VariantGBufferTargets.size());
		info.target_info.depth_stencil_format = state.DepthFormat;
		Loading loading;
		loading.Pipelines.emplace_back(Surface, info);

		SDL_GPUGraphicsPipelineCreateInfo shadow = info;
		shadow.vertex_shader = ShadowVertex;
		shadow.fragment_shader = ShadowFragment;
		// A caster nearer the sun than the map still lands in it, as a part does.
		shadow.rasterizer_state.enable_depth_clip = false;
		shadow.depth_stencil_state.compare_op = OwnDepth::NEARER;
		shadow.target_info.color_target_descriptions = nullptr;
		shadow.target_info.num_color_targets = 0;
		shadow.target_info.depth_stencil_format = state.ShadowFormat;
		loading.Pipelines.emplace_back(Shadow, shadow, PackDepthFormat(state.ShadowFormat));
		DescribeImpostors(state, loading, info, shadow);
		DescribePicture(state, loading, info);
		{
			ENGINE_PROFILE_CAT("foliage pipelines", core::ProfileCategory::Render);
			// A slot left out had no shader, one refused has the device's reason.
			(void)state.Graphics.CreateAll(
				std::move(loading.Pipelines), state.Binary.Form == resources::ShaderForm::Msl
			);
		}
		for (SDL_GPUShader *const shader : loading.Shaders)
			state.Graphics.ReleaseShader(shader);
		Ready = Surface != nullptr && Shadow != nullptr;
		if (!Ready) ENGINE_WARN("foliage: a pipeline was refused: {}", SDL_GetError());
		if (ImpostorBake == nullptr || ImpostorSurface == nullptr || ImpostorShadow == nullptr)
			ENGINE_WARN("foliage: far plants keep their coarsest mesh: {}", SDL_GetError());
		if (Picture == nullptr)
			ENGINE_WARN("foliage: mirrors and doorways show no plants: {}", SDL_GetError());
		if (ImpostorPicture == nullptr)
			ENGINE_WARN("foliage: far plants keep their mesh in mirrors and doorways: {}", SDL_GetError());
		return Ready;
	}

	void FoliageDevice::DescribePicture(
		RendererAccess::Impl &state, Loading &loading, SDL_GPUGraphicsPipelineCreateInfo surface
	) {
		SDL_GPUColorTargetDescription light{};
		light.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
		surface.target_info.color_target_descriptions = &light;
		surface.target_info.num_color_targets = 1;
		const auto describe = [&](TargetPipeline &slot,
								  const char *vertexName,
								  uint32_t blocks,
								  const char *fragmentName,
								  uint32_t images) {
			SDL_GPUShader *const vertex =
				state.LoadShader(vertexName, SDL_GPU_SHADERSTAGE_VERTEX, 0, blocks, 5);
			SDL_GPUShader *const fragment =
				state.LoadShader(fragmentName, SDL_GPU_SHADERSTAGE_FRAGMENT, images, 4, 1);
			loading.Shaders.insert(loading.Shaders.end(), {vertex, fragment});
			if (vertex == nullptr || fragment == nullptr) return;
			surface.vertex_shader = vertex;
			surface.fragment_shader = fragment;
			loading.Pipelines.emplace_back(slot, surface);
		};
		describe(Picture, "foliage-forward.vert", 1, "foliage-forward.frag", 4);
		surface.vertex_input_state = {};
		describe(ImpostorPicture, "foliage-impostor.vert", 2, "foliage-impostor-forward.frag", 6);
	}

	void FoliageDevice::DescribeImpostors(
		RendererAccess::Impl &state,
		Loading &loading,
		SDL_GPUGraphicsPipelineCreateInfo surface,
		SDL_GPUGraphicsPipelineCreateInfo shadow
	) {
		if (!Reserve(state.Device, Square, 6 * sizeof(uint32_t), SDL_GPU_BUFFERUSAGE_INDEX)) return;
		SDL_GPUShader *const bakeVertex =
			state.LoadShader("impostor-bake.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1, 1);
		SDL_GPUShader *const bakeFragment =
			state.LoadShader("impostor-bake.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1);
		if (bakeVertex != nullptr && bakeFragment != nullptr) {
			std::array<SDL_GPUColorTargetDescription, IMPOSTOR_FORMATS.size()> images{};
			for (size_t image = 0; image < images.size(); ++image)
				images[image].format = IMPOSTOR_FORMATS[image];
			SDL_GPUGraphicsPipelineCreateInfo info = surface;
			info.depth_stencil_state.compare_op = OwnDepth::NEARER;
			info.vertex_shader = bakeVertex;
			info.fragment_shader = bakeFragment;
			info.target_info.color_target_descriptions = images.data();
			info.target_info.num_color_targets = Uint32(images.size());
			loading.Pipelines.emplace_back(ImpostorBake, info);
		}

		// The square's corners come from their number, so it binds no vertices.
		SDL_GPUShader *const vertex =
			state.LoadShader("foliage-impostor.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 2, 5);
		SDL_GPUShader *const fragment =
			state.LoadShader("foliage-impostor.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 3, 1);
		SDL_GPUShader *const shadowFragment =
			state.LoadShader("impostor-shadow.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 3, 1);
		if (vertex != nullptr && fragment != nullptr && shadowFragment != nullptr) {
			for (SDL_GPUGraphicsPipelineCreateInfo *const each : {&surface, &shadow}) {
				each->vertex_input_state = {};
				each->vertex_shader = vertex;
			}
			surface.fragment_shader = fragment;
			shadow.fragment_shader = shadowFragment;
			loading.Pipelines.emplace_back(ImpostorSurface, surface);
			loading.Pipelines.emplace_back(ImpostorShadow, shadow, PackDepthFormat(state.ShadowFormat));
		}
		loading.Shaders.insert(
			loading.Shaders.end(), {bakeVertex, bakeFragment, vertex, fragment, shadowFragment}
		);
	}

	bool FoliageDevice::Reserve(
		SDL_GPUDevice *device, Buffer &buffer, uint64_t bytes, SDL_GPUBufferUsageFlags usage
	) {
		if (buffer.Handle != nullptr && buffer.Bytes >= bytes) return true;
		if (bytes > UINT32_MAX) return false;
		SDL_GPUBufferCreateInfo info{};
		info.usage = usage;
		// Half as much again, so a count that wanders does not make a buffer a frame.
		info.size =
			uint32_t(std::min<uint64_t>(std::max<uint64_t>(bytes + bytes / 2, 4096), UINT32_MAX & ~255u));
		SDL_GPUBuffer *const made = gpu::CreateBuffer(device, &info);
		if (made == nullptr) {
			ENGINE_WARN("foliage: no buffer of {} bytes: {}", info.size, SDL_GetError());
			return false;
		}
		if (buffer.Handle != nullptr) gpu::ReleaseBuffer(device, buffer.Handle);
		buffer = {made, info.size};
		return true;
	}

	bool FoliageDevice::Allocate(uint32_t count, uint32_t &first) {
		for (auto spare = Spare.begin(); spare != Spare.end(); ++spare) {
			if (spare->second < count) continue;
			first = spare->first;
			const uint32_t left = spare->second - count;
			Spare.erase(spare);
			if (left != 0) Spare.emplace(first + count, left);
			return true;
		}
		// The end moves up. A free run that touches it is part of what is taken.
		uint32_t from = ArenaPlants;
		if (!Spare.empty()) {
			const auto tail = std::prev(Spare.end());
			if (tail->first + tail->second == ArenaPlants) from = tail->first;
		}
		if (uint64_t(from) + count > MAXIMUM_RESIDENT_PLANTS) return false;
		Spare.erase(from);
		first = from;
		ArenaPlants = from + count;
		return true;
	}

	void FoliageDevice::Free(uint32_t first, uint32_t count) {
		auto [at, made] = Spare.emplace(first, count);
		if (const auto next = std::next(at); next != Spare.end() && at->first + at->second == next->first) {
			at->second += next->second;
			Spare.erase(next);
		}
		if (at != Spare.begin()) {
			const auto before = std::prev(at);
			if (before->first + before->second == at->first) {
				before->second += at->second;
				Spare.erase(at);
			}
		}
	}

	FoliageDevice::Run *FoliageDevice::Take(const scene::FoliageBatch &batch) {
		auto [found, made] = Runs.try_emplace(batch.Key);
		Run &run = found->second;
		if (made) {
			run.Count = uint32_t(batch.Count());
			if (!Allocate(run.Count, run.First)) {
				Runs.erase(found);
				if (!std::exchange(Full, true))
					ENGINE_WARN(
						"foliage: more than {} plants shown at once; the rest are not drawn",
						MAXIMUM_RESIDENT_PLANTS
					);
				return nullptr;
			}
			run.Serial = ++RunsTaken;
			run.Waiting = batch.Instances;
			Arriving.push_back(&run);
		}
		++run.References;
		return &run;
	}

	void FoliageDevice::Drop(uint64_t key) {
		const auto found = Runs.find(key);
		if (found == Runs.end() || --found->second.References != 0) return;
		std::erase(Arriving, &found->second);
		Free(found->second.First, found->second.Count);
		Runs.erase(found);
		Full = false;
	}

	void FoliageDevice::DropField(const Held &held) {
		for (size_t batch = 0; batch < held.Keys.size(); ++batch)
			if (held.Runs[batch] != nullptr) Drop(held.Keys[batch]);
	}

	FoliageDevice::Held &
	FoliageDevice::Hold(const FoliageFieldView &field, uint64_t world, const core::Name &name) {
		Held &held = Fields[FoliageFieldKey(world, name, field.Source)];
		held.Seen = Serial;
		if (held.Revision == field.Revision && (Full || !held.Short)) return held;
		// The new runs are taken first, so a batch in both keeps its place.
		Held old = std::exchange(held, Held{});
		held.World = world;
		held.Name = name;
		held.Revision = field.Revision;
		held.Version = ++Versions;
		held.Seen = Serial;
		held.Runs.reserve(field.Batches.size());
		held.Keys.reserve(field.Batches.size());
		for (const scene::FoliageBatch &batch : field.Batches) {
			held.Runs.push_back(Take(batch));
			held.Keys.push_back(batch.Key);
			held.LargestScale = std::max(held.LargestScale, batch.LargestScale);
			held.Short = held.Short || held.Runs.back() == nullptr;
			held.Waits = held.Waits || (held.Runs.back() != nullptr && held.Runs.back()->Waiting != nullptr);
		}
		DropField(old);
		return held;
	}

	// --- One frame ------------------------------------------------------------

	namespace {
		// The furthest any vertex of a mesh leans and shakes by its own channel, or
		// below zero for a mesh without one.
		glm::vec2 SwayOf(const MeshTable &meshes, const MeshEntry &mesh) {
			constexpr uint8_t CHANNEL = 1u << 1;
			if ((mesh.AttributeMask & CHANNEL) == 0) return glm::vec2(-1.0f);
			glm::vec2 furthest(0.0f);
			const std::span<const float> values = meshes.AttributeValuesOf(mesh);
			for (size_t record = 0; record + 16 <= values.size(); record += 16) {
				const glm::vec2 sway(std::abs(values[record + 4]), std::abs(values[record + 5]));
				if (std::isfinite(sway.x) && std::isfinite(sway.y)) furthest = glm::max(furthest, sway);
			}
			return furthest;
		}
	}

	bool FoliageLiesFlat(std::span<const assets::MeshVertex> vertices, std::span<const uint32_t> indices) {
		// A few hundred triangles from all over a mesh speak for it.
		constexpr size_t MOST = 512;
		// The cosine a stored normal may be off, for leaves that curl, and the share of the
		// area that has to agree.
		constexpr float CLOSE = 0.8f;
		constexpr double SHARE = 0.95;
		const size_t triangles = indices.size() / 3;
		double area = 0.0, close = 0.0;
		for (size_t triangle = 0; triangle < triangles; triangle += triangles / MOST + 1) {
			std::array<glm::vec3, 3> at{}, stored{};
			for (size_t corner = 0; corner < 3; ++corner) {
				const uint32_t index = indices[triangle * 3 + corner];
				if (index >= vertices.size()) return false;
				const assets::MeshVertex &vertex = vertices[index];
				at[corner] = {vertex.Position[0], vertex.Position[1], vertex.Position[2]};
				stored[corner] = {vertex.Normal[0], vertex.Normal[1], vertex.Normal[2]};
			}
			const glm::vec3 across = glm::cross(at[1] - at[0], at[2] - at[0]);
			const float size = glm::length(across);
			if (!(size > 0.0f) || !std::isfinite(size)) continue;
			area += size;
			if (std::ranges::all_of(stored, [&](const glm::vec3 &normal) {
					return glm::dot(across, normal) > CLOSE * size;
				}))
				close += size;
		}
		return area > 0.0 && close >= SHARE * area;
	}

	// Read once for each version of a mesh.
	bool FoliageDevice::LiesFlat(const MeshTable &meshes, const MeshEntry &mesh) {
		if (Flats.size() >= 4096) Flats.clear();
		const auto [found, made] = Flats.try_emplace(mesh.Revision, false);
		if (made)
			found->second = FoliageLiesFlat(meshes.HostVerticesOf(mesh), meshes.HostIndicesOf(mesh.Whole));
		return found->second;
	}

	FoliageCrown FoliageCrownOf(const GeometryMesh &mesh, std::span<const float> solid) {
		FoliageCrown crown;
		// A leaf with a front and a back is one leaf.
		std::vector<uint64_t> seen(std::bit_ceil(mesh.Indices.size() / 3 * 2 + 1), 0);
		std::vector<uint32_t> once;
		once.reserve(mesh.Indices.size() / 3);
		const auto first = [&](uint64_t key) {
			key += key == 0;
			size_t at = key & (seen.size() - 1);
			while (seen[at] != 0 && seen[at] != key)
				at = (at + 1) & (seen.size() - 1);
			return std::exchange(seen[at], key) == 0;
		};
		const auto stands = [&](uint32_t vertex) {
			// Nought and minus nought are one place.
			const glm::vec3 at = mesh.Positions[vertex] + 0.0f;
			return scene::MixSignature(
				scene::MixSignature(std::bit_cast<uint32_t>(at.x), std::bit_cast<uint32_t>(at.y)),
				std::bit_cast<uint32_t>(at.z)
			);
		};
		double area = 0.0;
		glm::dvec3 sum(0.0), squares(0.0);
		for (size_t triangle = 0; triangle < mesh.Indices.size() / 3; ++triangle) {
			const uint32_t *const corners = &mesh.Indices[triangle * 3];
			if (!first(stands(corners[0]) + stands(corners[1]) + stands(corners[2]))) continue;
			const glm::vec3 a = mesh.Positions[corners[0]], b = mesh.Positions[corners[1]],
							c = mesh.Positions[corners[2]];
			const size_t run = mesh.Runs.empty() ? 0 : mesh.Runs[triangle];
			const double piece = 0.5 * double(glm::length(glm::cross(b - a, c - a))) *
								 (run < solid.size() ? double(solid[run]) : 1.0);
			if (!std::isfinite(piece)) continue;
			const glm::dvec3 middle = glm::dvec3(a + b + c) / 3.0;
			area += piece, sum += middle * piece, squares += middle * middle * piece;
			once.push_back(uint32_t(triangle));
		}
		if (area <= 0.0) return crown;
		sum /= area;
		crown.Centre = glm::vec3(sum);
		// An even ball spreads by a fifth of its half axis squared.
		const glm::dvec3 spread = glm::max(squares / area - sum * sum, glm::dvec3(0.0));
		crown.Half = glm::max(glm::vec3(glm::sqrt(5.0 * spread)), glm::vec3(0.02f));
		const float room = 4.0f / 3.0f * glm::pi<float>() * crown.Half.x * crown.Half.y * crown.Half.z;
		crown.Density = float(area) * FOLIAGE_LEAF_SHADE / room;
		crown.Covers = FoliageCoversOf(mesh, once, solid, crown.Centre);
		return crown;
	}

	// What the ladders of `tables` need to know of their finest meshes, read once for each version
	// of a mesh and what its textures hold on average. A texture that arrives in finer and finer
	// versions keeps its average, and so the crown.
	void FoliageDevice::ReadPlants(RendererAccess::Impl &state, const View &view, Tables &tables) {
		struct Reading {
			const MeshEntry *Mesh = nullptr;
			// One of the two is what is asked for. The share of each run that is not a hole is
			// the crown's.
			glm::vec2 *Sway = nullptr;
			FoliageCrown *Crown = nullptr;
			std::vector<float> Solid{};
		};
		// Meshes that stream leave their versions behind.
		if (Sways.size() >= 4096) Sways.clear();
		if (Crowns.size() >= 4096) Crowns.clear();
		std::vector<Reading> due;
		std::vector<std::pair<const glm::vec2 *, const FoliageCrown *>> known(tables.Ladders.size());
		for (size_t index = 0; index < known.size(); ++index) {
			const Ladder &ladder = tables.Ladders[index];
			if (ladder.Count == 0) continue;
			const MeshEntry &mesh = *ladder.Meshes[0];
			const auto [sway, swayMade] = Sways.try_emplace(mesh.Revision, -1.0f, -1.0f);
			if (swayMade) due.push_back({&mesh, &sway->second});
			known[index].first = &sway->second;
			if (scene::FoliageShadeOf(ladder.Look.CrownShade) <= 0.0f) continue;
			Solid.assign(std::max<size_t>(mesh.Runs.size(), 1), 1.0f);
			// Holes are where a texture says so, and a run without one has none.
			for (size_t run = 0;
				 ladder.Look.AlphaCutoff > 0.0f && run < std::min(mesh.Runs.size(), mesh.Textures.size());
				 ++run) {
				const core::Name &name = mesh.Textures[run];
				if (!name.IsValid()) continue;
				// Half, where the host has not kept the pixels.
				const std::optional<glm::vec4> mean =
					state.Textures.MeanOf(name, FoliageTextureOwner(state, view, name, ladder.ContentOwner));
				// In steps, as the average of a coarser version is a little off.
				Solid[run] = std::round(std::clamp(mean ? mean->a : 0.5f, 0.0f, 1.0f) * 64.0f) / 64.0f;
			}
			uint64_t key = mesh.Revision;
			for (const float share : Solid)
				key = scene::MixSignature(key, std::bit_cast<uint32_t>(share));
			const auto [crown, crownMade] = Crowns.try_emplace(key);
			if (crownMade) due.push_back({&mesh, nullptr, &crown->second, Solid});
			known[index].second = &crown->second;
		}
		if (!due.empty()) {
			ENGINE_PROFILE_CAT("foliage plants read", core::ProfileCategory::Render);
			// A field brings all its species in one frame.
			parallel::Jobs::For(
				due.size(),
				1,
				[&](size_t first, size_t last) {
					for (size_t index = first; index < last; ++index) {
						const Reading &reading = due[index];
						if (reading.Sway != nullptr) {
							*reading.Sway = SwayOf(state.Meshes, *reading.Mesh);
							continue;
						}
						GeometryMesh mesh;
						if (!ReadMesh(state.Meshes, *reading.Mesh, mesh)) continue;
						NarrowSprays(state.Meshes, *reading.Mesh, mesh);
						*reading.Crown = FoliageCrownOf(mesh, reading.Solid);
					}
				},
				2
			);
		}
		for (size_t index = 0; index < known.size(); ++index) {
			Ladder &ladder = tables.Ladders[index];
			FoliageSpeciesRow &row = ladder.Row;
			const auto [sway, crown] = known[index];
			// A mesh that brings its own sway says itself how far it goes, and the cull allows
			// for it.
			if (sway != nullptr && sway->x >= 0.0f) row.Wind.x = sway->x, row.Wind.y = sway->y;
			if (crown == nullptr) continue;
			ladder.Crown = *crown;
			row.Crown =
				glm::vec4(crown->Centre, crown->Density * scene::FoliageShadeOf(ladder.Look.CrownShade));
			row.Shrink = glm::vec4(1.0f / crown->Half, row.Shrink.w);
		}
	}

	// The levels a species has on the device now. A level still on its way leaves
	// its distance to the finer one.
	uint32_t FoliageDevice::LadderOf(
		RendererAccess::Impl &state,
		const View &view,
		const scene::FoliageSpecies &species,
		uint64_t key,
		Tables &tables
	) {
		const auto [found, made] = tables.LadderRows.try_emplace(key, uint32_t(tables.Ladders.size()));
		if (!made) return found->second;
		Ladder &ladder = tables.Ladders.emplace_back();
		ladder.Key = key;
		ladder.Look = species;
		FoliageSpeciesRow &row = ladder.Row;
		const core::Name contentOwner = view.ContentOwnerOf(view.WorldName);
		std::array<uint32_t, scene::FOLIAGE_LODS> levels{};
		glm::vec3 low(FOLIAGE_NEVER), high(-FOLIAGE_NEVER);
		for (uint32_t level = 0; level < scene::FOLIAGE_LODS && species.Meshes[level].IsValid(); ++level) {
			const core::Name &name = species.Meshes[level];
			const core::Name owner = FoliageMeshOwner(state, view, name);
			if (!state.Meshes.Has(name, owner)) continue;
			const MeshEntry &mesh = state.Meshes.Resolve(name, owner);
			// A packed mesh has no vertex buffer this pass could read.
			if (mesh.Packed || mesh.Whole.IndexCount == 0) continue;
			levels[ladder.Count] = level;
			ladder.Meshes[ladder.Count++] = &mesh;
			low = glm::min(low, FoliageVector(mesh.Centre) - FoliageVector(mesh.Extent));
			high = glm::max(high, FoliageVector(mesh.Centre) + FoliageVector(mesh.Extent));
		}
		if (ladder.Count == 0) return found->second;
		ladder.MeshCount = ladder.Count;
		ladder.ContentOwner = contentOwner;
		ladder.Flat =
			std::ranges::all_of(std::span(ladder.Meshes).first(ladder.MeshCount), [&](const MeshEntry *mesh) {
				return LiesFlat(state.Meshes, *mesh);
			});
		const glm::vec3 centre = (low + high) * 0.5f;
		const float height = std::max(high.y, 0.01f);
		const float reach = std::max({-low.x, high.x, -low.z, high.z, 0.01f});
		const float size = std::max(high.y - low.y, std::max(high.x - low.x, high.z - low.z));
		row.Centre = glm::vec4(centre, glm::length(high - low) * 0.5f);
		row.Starts = glm::vec4(FOLIAGE_NEVER);
		float before = 0.0f;
		for (uint32_t rung = 1; rung < ladder.Count; ++rung) {
			const float asked = species.LodDistances[levels[rung] - 1];
			const float at = asked > 0.0f ? asked : size * FOLIAGE_LEVEL_SIZES[levels[rung] - 1];
			before = std::max(before, at * Detail);
			row.Starts[rung - 1] = before;
		}
		const bool pictures = &tables == &Now->Inner;
		const bool impostors =
			Impostors && species.ImpostorDistance >= 0.0f && ImpostorBake != nullptr &&
			(pictures ? ImpostorPicture != nullptr : ImpostorSurface != nullptr && ImpostorShadow != nullptr);
		if (impostors) {
			const MeshEntry &coarsest = *ladder.Meshes[ladder.MeshCount - 1];
			const float derived = scene::ImpostorDistance(
				row.Centre.w,
				scene::ImpostorPixels(coarsest.Whole.IndexCount / 3, FOLIAGE_QUAD_AREA),
				FOLIAGE_FOCAL * Detail
			);
			ladder.ImpostorStart =
				species.ImpostorDistance > 0.0f ? species.ImpostorDistance : std::max(before, derived);
			if (state.ImpostorsEverywhere) ladder.ImpostorStart = FOLIAGE_AT_ONCE;
			// The finest mesh is what it is a picture of, holes and all.
			ladder.ImpostorKey = scene::MixSignature(
				scene::MixSignature(
					scene::MixSignature(species.Meshes[levels[0]].Id(), contentOwner.Id()),
					// Two worlds can each have a made mesh of this name.
					FoliageMeshOwner(state, view, species.Meshes[levels[0]]).Id()
				),
				uint64_t(std::bit_cast<uint32_t>(species.AlphaCutoff)) << 32 | 1u
			);
			ladder.Impostor = state.Impostors->Find(ladder.ImpostorKey, *ladder.Meshes[0]);
			if (ladder.Impostor != nullptr) {
				// Levels that would start behind the author's distance are never reached.
				while (!state.ImpostorsEverywhere && ladder.MeshCount > 1 &&
					   row.Starts[ladder.MeshCount - 2] >= ladder.ImpostorStart)
					--ladder.MeshCount;
				ladder.Count = ladder.MeshCount;
				row.Starts[ladder.Count - 1] = ladder.ImpostorStart;
				// Every rung before it ends at once too, so the impostor is what is drawn.
				if (state.ImpostorsEverywhere)
					for (uint32_t rung = 1; rung < ladder.Count; ++rung)
						row.Starts[rung - 1] = FOLIAGE_AT_ONCE;
				++ladder.Count;
				++(pictures ? Last.PictureImpostors : Last.Impostors);
			} else if (const ImpostorAtlas *const shade =
						   pictures ? nullptr
									: state.Impostors->FindShade(ladder.ImpostorKey, *ladder.Meshes[0])) {
				// It stands after the last mesh at no distance at all, so no camera reaches
				// it. The coarse sun maps take the last level whatever the distance is.
				ladder.Impostor = shade;
				++ladder.Count;
				++Last.ImpostorShades;
			}
		}
		row.Shape = {
			height,
			reach,
			species.CullDistance > 0.0f ? species.CullDistance : FOLIAGE_NEVER,
			FOLIAGE_FADE_SHARE
		};
		row.Wind =
			glm::vec4(std::max(species.WindStrength, 0.0f), std::max(species.WindFlutter, 0.0f), 0.0f, 0.0f);
		row.Wind.z = std::clamp(species.BendStrength, 0.0f, 1.0f);
		row.Wind.w = row.Wind.z * FOLIAGE_TREAD_LEAN * glm::length(centre);
		// The sun's maps are too coarse for the leaves of low plants, and most cast no shadow at
		// all. The openness in their vertices stands in for it. An impostor knows nothing of
		// that, so it is gone where one would begin, whether its picture is ready or not.
		if (species.CullDistance > 0.0f && (!species.CastShadow || height < FOLIAGE_LOW))
			row.Shrink.w = impostors ? ladder.ImpostorStart * (1.0f - FOLIAGE_FADE_SHARE) : FOLIAGE_NEVER;
		row.Levels = {ladder.Count, tables.BucketCount, ladder.MeshCount, 0};
		tables.BucketCount += ladder.Count;
		return found->second;
	}

	// --- What an eye may see --------------------------------------------------

	FoliageDevice::Scene &FoliageDevice::SceneOf(const View &view, uint64_t world, const core::Name &name) {
		const auto found = std::ranges::find_if(Scenes, [&](const std::unique_ptr<Scene> &scene) {
			return scene->World == world && scene->Name == name && scene->Target == view.Target;
		});
		if (found != Scenes.end()) return **found;
		Scene &made = *Scenes.emplace_back(std::make_unique<Scene>());
		made.World = world;
		made.Name = name;
		made.Target = view.Target;
		return made;
	}

	void FoliageDevice::Drop(SDL_GPUDevice *device, Scene &scene) {
		const auto release = [&](Buffer &buffer) {
			if (buffer.Handle != nullptr) gpu::ReleaseBuffer(device, buffer.Handle);
			buffer = {};
		};
		release(scene.Plants.Batches);
		for (Tables *tables : {&scene.Own, &scene.Inner}) {
			release(tables->Species);
			for (Eye &eye : tables->Eyes)
				for (Buffer *buffer :
					 {&eye.Chunks, &eye.Rooms, &eye.Buckets, &eye.Visible, &eye.Table, &eye.Arguments})
					release(*buffer);
		}
		ReleaseCrownMap(device, scene.Shade);
		if (Now == &scene) Now = nullptr;
	}

	void FoliageDevice::ReadLadders(RendererAccess::Impl &state, const View &view, Tables &tables) {
		// In the view's own order, which walking about does not change: where a species' row and
		// its buckets are goes by it.
		const std::vector<Ladder> before = std::exchange(tables.Ladders, {});
		tables.LadderRows.clear();
		tables.BucketCount = 0;
		if (tables.Key == Now->Plants.Fields) {
			for (const Ladder &ladder : before)
				LadderOf(state, view, ladder.Look, ladder.Key, tables);
		} else {
			for (const FoliageFieldView &field : view.Foliage)
				for (size_t kind = 0; kind < field.Species.size(); ++kind)
					LadderOf(state, view, field.Species[kind], field.SpeciesKeys[kind], tables);
			tables.Key = Now->Plants.Fields;
		}
		ReadPlants(state, view, tables);

		ContentHash all;
		tables.SpeciesRows.clear();
		for (const Ladder &ladder : tables.Ladders) {
			tables.SpeciesRows.push_back(ladder.Row);
			// The key alone says that an impostor may be asked for, before there is one.
			all.AddRow(ladder.Row)
				.Add(ladder.Key)
				.Add(ladder.ImpostorKey)
				.Add(ladder.Impostor)
				.Add(ladder.Impostor != nullptr ? ladder.Impostor->Revision : 0);
			for (uint32_t level = 0; level < ladder.MeshCount; ++level)
				all.Add(ladder.Meshes[level]).Add(ladder.Meshes[level]->Revision);
		}
		tables.Content = all.Value();
	}

	void FoliageDevice::ListBatches(const View &view) {
		Stock &stock = Now->Plants;
		const auto stand = [&](size_t index, FoliageBatchRow &row) {
			const core::CFrame &frame = view.Foliage[index].Frame;
			const glm::quat turn = frame.Rotation();
			row.Position = glm::vec4(FoliageVector(frame.Position), 0.0f);
			row.Rotation = {turn.x, turn.y, turn.z, turn.w};
		};
		ContentHash all;
		all.Add(stock.Fields);
		for (const Held *held : Now->Holds)
			all.Add(held->Version);
		// A field that turns is listed as another. One that only goes keeps its rows, and what
		// eyes know of them holds for as far as it went.
		bool moved = false;
		double gone = 0.0;
		for (size_t index = 0; index < stock.Frames.size(); ++index) {
			const core::CFrame &before = stock.Frames[index];
			// Of another set of fields, which is listed anew whatever this says.
			if (index >= view.Foliage.size()) break;
			const core::CFrame &frame = view.Foliage[index].Frame;
			const bool turned = frame.Rotation() != before.Rotation();
			if (turned) all.Add(Serial);
			moved = moved || turned || frame.Position != before.Position;
			gone = std::max(gone, double((frame.Position - before.Position).Magnitude()));
		}
		if (stock.Key == all.Value()) {
			if (!moved) return;
			for (size_t index = 0; index < stock.Frames.size(); ++index) {
				stock.Frames[index] = view.Foliage[index].Frame;
				for (uint32_t row = stock.First[index]; row < stock.First[index + 1]; ++row)
					stand(index, stock.Rows[row]);
			}
			stock.Gone += gone;
			stock.Content = ++Versions;
			return;
		}
		stock.Key = all.Value();
		stock.Version = stock.Content = ++Versions;
		stock.Rows.clear();
		stock.First.assign(1, 0);
		stock.Frames.clear();
		std::vector<uint32_t> rows;
		for (size_t index = 0; index < view.Foliage.size(); ++index) {
			const FoliageFieldView &field = view.Foliage[index];
			const Held &held = *Now->Holds[index];
			rows.clear();
			for (const uint64_t species : field.SpeciesKeys)
				rows.push_back(Now->Own.LadderRows.at(species));
			for (size_t batch = 0; batch < field.Batches.size(); ++batch) {
				const Run *const run = held.Runs[batch];
				// Plants on their way are not there to draw.
				if (run == nullptr || run->Waiting != nullptr) continue;
				if (stock.Rows.size() >= MAXIMUM_VISIBLE_BATCHES) break;
				const scene::FoliageBatch &source = field.Batches[batch];
				FoliageBatchRow &row = stock.Rows.emplace_back();
				stand(index, row);
				row.Range = {run->First, run->Count, rows[field.SpeciesOf[batch]], run->Serial};
				row.Low = glm::vec4(FoliageVector(source.Minimum), source.SmallestScale);
				row.High = glm::vec4(FoliageVector(source.Maximum), source.LargestScale);
			}
			stock.First.push_back(uint32_t(stock.Rows.size()));
			stock.Frames.push_back(field.Frame);
		}
		// Whoever turned is where it is now, so the next frame finds it unturned.
		ContentHash settled;
		settled.Add(stock.Fields);
		for (const Held *held : Now->Holds)
			settled.Add(held->Version);
		stock.Key = settled.Value();
	}

	uint64_t FoliageDevice::WalkedFor(const FoliageLook &look, bool picture, const Tables &tables) const {
		ContentHash all;
		all.Add(Now->Plants.Version)
			.Add(tables.Content)
			.Add(
				(look.Casts ? 1u : 0u) | (look.Fades ? 2u : 0u) | (look.Ends ? 4u : 0u) |
				(look.Kept ? 8u : 0u) | (picture ? 16u : 0u)
			)
			.Add(look.Skip)
			.AddRow(look.Reach)
			.AddRow(look.Away > 0.0f ? look.Away * look.Lens : 0.0f);
		if (look.Kept) all.Add(Now->Plants.Content).Add(FoliageLookContent(look));
		return all.Value();
	}

	bool
	FoliageDevice::Stands(const FoliageLook &look, bool picture, const Tables &tables, const Eye &eye) const {
		if (eye.Walked != WalkedFor(look, picture, tables)) return false;
		if (look.Kept) return true;
		const glm::vec3 now = FoliageVector(look.Eye);
		const float gone = float(Now->Plants.Gone - eye.Gone);
		if (look.Away <= 0.0f) {
			if (glm::distance(now, FoliageVector(eye.From.Eye)) + gone > FOLIAGE_STRIDE) return false;
			if (look.Lens > eye.From.Lens * FOLIAGE_LENS_ROOM ||
				look.Lens * FOLIAGE_LENS_ROOM < eye.From.Lens)
				return false;
		}
		if (!FoliageRaysParallel(look)) return !FoliageRaysParallel(eye.From);
		const std::array<glm::vec4, 6> planes = FoliagePlanes(look), before = FoliagePlanes(eye.From);
		for (size_t plane = 0; plane < planes.size(); ++plane) {
			const glm::vec3 turned = glm::vec3(planes[plane]) - glm::vec3(before[plane]);
			const float turn = glm::length(turned);
			// Without an end any turn may bring plants in from far away.
			if (turn > 0.0f && look.Reach <= 0.0f) return false;
			if (turn * look.Reach + std::abs(glm::dot(turned, now) + planes[plane].w - before[plane].w) +
					gone >
				FOLIAGE_MAP_ROOM)
				return false;
		}
		return true;
	}

	void FoliageDevice::Walk(const FoliageLook &look, bool picture, const Tables &tables, Eye &eye) {
		ENGINE_PROFILE_CAT("foliage gather", core::ProfileCategory::Render);
		const Stock &stock = Now->Plants;
		eye.Walked = WalkedFor(look, picture, tables);
		eye.From = look;
		eye.Gone = stock.Gone;
		eye.BucketRows.assign(tables.BucketCount, {});
		eye.ChunkRows.clear();
		eye.Uses.assign(tables.Ladders.size(), {});
		eye.BatchContent = 0;
		eye.Words = (tables.BucketCount + 63) / 64;
		const size_t fields = stock.Frames.size();
		eye.Plants.assign(fields, 0);
		eye.Balls.assign(fields, glm::vec4(0.0f));
		eye.Masks.assign(fields * eye.Words, 0);

		const float stride = look.Kept ? 0.0f : FOLIAGE_STRIDE;
		const float room = look.Kept || look.Away > 0.0f ? 1.0f : FOLIAGE_LENS_ROOM;
		const bool parallel = FoliageRaysParallel(look);
		// Turning about is what an eye does most, so what lies beside its picture is only left out
		// where rays are parallel, or for an eye that is looked through again whenever it turns.
		const bool cuts = parallel || look.Kept;
		std::array<glm::vec4, 6> planes = FoliagePlanes(look);
		if (!look.Kept)
			for (glm::vec4 &plane : planes)
				plane.w += FOLIAGE_MAP_ROOM;

		// By ladder: what batches of it have in common.
		struct Kind {
			float Middle = 0.0f, Reach = 0.0f;
			uint64_t Content = 0;
		};
		std::vector<Kind> kinds(tables.Ladders.size());
		for (size_t index = 0; index < kinds.size(); ++index) {
			const Ladder &ladder = tables.Ladders[index];
			kinds[index].Middle = glm::length(glm::vec3(ladder.Row.Centre));
			kinds[index].Reach = FoliageReachOf(ladder.Row);
			if (!look.Kept || ladder.Count == 0) continue;
			// Where its buckets begin does not show.
			FoliageSpeciesRow row = ladder.Row;
			row.Levels[1] = 0;
			kinds[index].Content = ContentHash()
									   .AddRow(row)
									   .Add(ladder.Meshes[ladder.MeshCount - 1]->Revision)
									   .Add(ladder.Impostor)
									   .Value();
		}

		for (size_t field = 0; field < fields; ++field) {
			const glm::vec3 at = FoliageVector(stock.Frames[field].Position);
			const glm::quat turn = stock.Frames[field].Rotation();
			const std::array<glm::vec4, 6> local = FoliagePlanesIn(planes, at, turn);
			const glm::vec3 from = glm::conjugate(turn) * (FoliageVector(look.Eye) - at);
			glm::vec3 all(FOLIAGE_NEVER), over(-FOLIAGE_NEVER);
			uint64_t *const mask = eye.Masks.data() + field * eye.Words;
			for (uint32_t slot = stock.First[field]; slot < stock.First[field + 1]; ++slot) {
				const FoliageBatchRow &batch = stock.Rows[slot];
				const Ladder &ladder = tables.Ladders[batch.Range[2]];
				if (ladder.Count == 0 || (look.Casts && !ladder.Look.CastShadow)) continue;
				const Kind &kind = kinds[batch.Range[2]];
				const FoliageSpeciesRow &row = ladder.Row;
				const float smallest = batch.Low.w, largest = batch.High.w;
				const glm::vec3 low(batch.Low), high(batch.High);
				float near = look.Away, far = look.Away;
				if (look.Away <= 0.0f) {
					std::tie(near, far) =
						FoliageBoxDistance(from, low - kind.Middle * largest, high + kind.Middle * largest);
					near = std::max(near - stride, 0.0f);
					far += stride;
					if (look.Reach > 0.0f && near > look.Reach) continue;
				}
				const float closest = near * look.Lens / (largest * room);
				const float furthest = far * look.Lens * room / smallest;
				if (closest >= row.Shape.z) continue;
				const float reach = kind.Reach * largest;
				if (cuts && !FoliageBoxSeen(local, low - reach, high + reach)) continue;
				all = glm::min(all, low - reach);
				over = glm::max(over, high + reach);

				const uint32_t count = batch.Range[1];
				const auto levelAt = [&](float away) {
					uint32_t level = 0;
					while (level + 1 < ladder.Count && away >= row.Starts[level])
						++level;
					return level;
				};
				// A level that fades in starts short of where it takes over.
				const auto drawn = [&](uint32_t level) {
					if (level >= ladder.MeshCount) return level;
					const uint32_t end = look.Skip >= scene::FOLIAGE_LODS ? ladder.Count : ladder.MeshCount;
					return std::min(level + look.Skip, end - 1);
				};
				uint32_t first = drawn(levelAt(closest));
				// A plant the near plane cuts stays a mesh. The plane of an eye with a vanishing
				// point is as good as at it, and no other plant beside it is in the picture.
				if (look.Ends && (parallel || picture || near <= FOLIAGE_CUT_REACH * reach))
					first = std::min(first, ladder.MeshCount - 1);
				const uint32_t last =
					drawn(levelAt(look.Fades ? furthest / (1.0f - FOLIAGE_FADE_SHARE) : furthest));
				for (uint32_t level = first; level <= last; ++level) {
					const uint32_t bucket = row.Levels[1] + level;
					eye.BucketRows[bucket][2] += count;
					mask[bucket / 64] |= uint64_t{1} << (bucket % 64);
				}
				for (uint32_t plant = 0; plant < count; plant += FOLIAGE_CHUNK)
					eye.ChunkRows.push_back({slot, plant});
				eye.Plants[field] += count;
				Use &use = eye.Uses[batch.Range[2]];
				if (look.Casts) {
					if (look.Skip >= scene::FOLIAGE_LODS) use.Shading += count;
				} else {
					use.Nearest = std::min(use.Nearest, near / largest);
					if (ladder.ImpostorKey != 0 && furthest > ladder.ImpostorStart) use.Beyond += count;
				}
				if (look.Kept) {
					// A sum, so the order of the batches does not count.
					FoliageBatchRow said = batch;
					said.Range[2] = 0;
					eye.BatchContent += ContentHash().AddRow(said).Add(kind.Content).Value();
				}
			}
			if (eye.Plants[field] > 0)
				eye.Balls[field] = glm::vec4((all + over) * 0.5f, glm::length(over - all) * 0.5f);
		}

		// What is nearest is drawn first, so what stands behind it is hidden before its pixels
		// are worked out.
		eye.Order.resize(tables.Ladders.size());
		std::iota(eye.Order.begin(), eye.Order.end(), 0u);
		std::ranges::stable_sort(eye.Order, {}, [&](uint32_t ladder) { return eye.Uses[ladder].Nearest; });
		eye.Capacity = 0;
		for (const uint32_t index : eye.Order) {
			const FoliageSpeciesRow &row = tables.Ladders[index].Row;
			for (uint32_t level = 0; level < tables.Ladders[index].Count; ++level) {
				std::array<uint32_t, 4> &bucket = eye.BucketRows[row.Levels[1] + level];
				bucket[1] = eye.Capacity;
				eye.Capacity += bucket[2];
			}
		}
		eye.Rows = ContentHash()
					   .AddRows(std::span<const std::array<uint32_t, 4>>(eye.BucketRows))
					   .AddRows(std::span<const std::array<uint32_t, 2>>(eye.ChunkRows))
					   .Value();
	}

	void FoliageDevice::Sight(const FoliageLook &look, Eye &eye) const {
		const std::array<glm::vec4, 6> planes = FoliagePlanes(look);
		const Stock &stock = Now->Plants;
		eye.Candidates = 0;
		eye.Shown.assign(eye.Words, 0);
		for (size_t field = 0; field < eye.Plants.size(); ++field) {
			if (eye.Plants[field] == 0) continue;
			const glm::vec4 &ball = eye.Balls[field];
			const core::CFrame &frame = stock.Frames[field];
			const glm::vec3 centre = FoliageVector(frame.Position) + frame.Rotation() * glm::vec3(ball);
			bool seen = true;
			for (const glm::vec4 &plane : planes)
				seen =
					seen && plane.x * centre.x + plane.y * centre.y + plane.z * centre.z + plane.w >= -ball.w;
			if (!seen) continue;
			eye.Candidates += eye.Plants[field];
			for (size_t word = 0; word < eye.Words; ++word)
				eye.Shown[word] |= eye.Masks[field * eye.Words + word];
		}
	}

	void FoliageDevice::ListDraws(
		RendererAccess::Impl &state, const View &view, const FoliageLook &look, const Tables &tables, Eye &eye
	) {
		const core::Name contentOwner = view.ContentOwnerOf(view.WorldName);
		const float focal =
			view.Target != nullptr ? 0.5f * float(view.Target->Height) * view.SeenFrom().Zoom : 1024.0f;
		eye.TableRows.clear();
		eye.Draws.clear();
		eye.Drawn = 0;
		for (const uint32_t index : eye.Order) {
			const Ladder &ladder = tables.Ladders[index];
			const float nearest = eye.Uses[index].Nearest;
			for (uint32_t level = 0; level < ladder.Count; ++level) {
				const uint32_t bucket = ladder.Row.Levels[1] + level;
				if (eye.BucketRows[bucket][2] == 0) continue;
				// A draw nothing in sight needs keeps its place among the arguments, so that
				// turning about sends no other table.
				const bool shown = (eye.Shown[bucket / 64] >> (bucket % 64) & 1) != 0;
				if (level >= ladder.MeshCount) {
					eye.TableRows.push_back({bucket, 6, 0, 0});
					DrawCall &call = eye.Draws.emplace_back();
					call.Hidden = !shown;
					if (!shown) continue;
					++eye.Drawn;
					call.Impostor = ladder.Impostor;
					call.Surface = {ladder.Look.Roughness, 0.0f, ladder.Look.Translucency, 0.0f};
					call.Nearest =
						std::max(nearest, ladder.ImpostorStart * (1.0f - FOLIAGE_FADE_SHARE) / look.Lens);
					// The square leans and does not shake.
					call.Sway = {ladder.Row.Wind.x, 0.0f, 0.0f};
					if (look.Casts)
						call.Content =
							ContentHash().Add(ladder.Impostor).Add(ladder.Impostor->Revision).Value();
					continue;
				}
				const MeshEntry &mesh = *ladder.Meshes[level];
				const auto list = [&](const MeshRange &range,
									  core::Name name,
									  const std::array<float, 4> &colour) {
					if (range.IndexCount == 0) return;
					eye.TableRows.push_back(
						{bucket,
						 range.IndexCount,
						 range.FirstIndex,
						 std::bit_cast<uint32_t>(range.VertexOffset)}
					);
					DrawCall &call = eye.Draws.emplace_back();
					call.Hidden = !shown;
					if (!shown) return;
					call.Texture = state.Textures.Default();
					uint64_t picture = 0;
					if (name.IsValid()) {
						const core::Name owner = FoliageTextureOwner(state, view, name, contentOwner);
						SDL_GPUTexture *const found = state.Textures.FindWorn(name, owner);
						// Leaves without their holes are worse than no leaves for a moment.
						call.Hidden = found == nullptr && state.AwaitingTexture(name, owner);
						if (call.Hidden) return;
						call.Texture = found != nullptr ? found : state.Textures.Missing();
						if (look.Casts) {
							picture = state.Textures.RevisionOf(name, owner);
						} else {
							// The picture is taken as spanning the plant once.
							const float pixels = 2.0f * ladder.Row.Centre.w * focal / std::max(nearest, 0.5f);
							if (const auto stream = state.Textures.StreamOf(name, owner))
								state.Textures.RequestDetail(stream, 1.0f / std::max(pixels, 1.0f), pixels);
						}
					}
					++eye.Drawn;
					call.Colour = {colour[0], colour[1], colour[2], colour[3]};
					call.Surface = {
						ladder.Look.Roughness,
						ladder.Look.AlphaCutoff,
						ladder.Look.Translucency,
						(name.IsValid() ? 1.0f : 0.0f) + (ladder.Flat ? 2.0f : 0.0f)
					};
					call.Nearest = std::max(
						nearest,
						level == 0 ? 0.0f
								   : ladder.Row.Starts[level - 1] * (1.0f - FOLIAGE_FADE_SHARE) / look.Lens
					);
					call.Sway = {
						ladder.Row.Wind.x, ladder.Row.Wind.y, ladder.Row.Wind.z * ladder.Row.Shape.x
					};
					if (look.Casts)
						call.Content = ContentHash()
										   .Add(mesh.Revision)
										   .Add(range.FirstIndex - mesh.Whole.FirstIndex)
										   .Add(range.IndexCount)
										   .Add(call.Texture)
										   .Add(picture)
										   .AddRow(call.Colour.a)
										   .AddRow(call.Surface.y)
										   .Value();
				};
				if (mesh.Runs.empty()) list(mesh.Whole, {}, {1.0f, 1.0f, 1.0f, 1.0f});
				for (size_t run = 0; run < mesh.Runs.size(); ++run)
					list(
						mesh.Runs[run],
						run < mesh.Textures.size() ? mesh.Textures[run] : core::Name{},
						run < mesh.Colours.size() ? mesh.Colours[run] : std::array{1.0f, 1.0f, 1.0f, 1.0f}
					);
			}
		}
		if (eye.Drawn == 0) eye.Draws.clear();
		if (!look.Kept) return;
		// A sum, so the order of the draws does not count either.
		uint64_t draws = 0;
		for (const DrawCall &call : eye.Draws)
			draws += call.Content;
		eye.Content = ContentHash().Add(FoliageLookContent(look)).Add(eye.BatchContent).Add(draws).Value();
	}

	void FoliageDevice::WantImpostors(RendererAccess::Impl &state, const View &view, const Tables &tables) {
		struct BakeRun {
			MeshRange Range;
			SDL_GPUTexture *Texture = nullptr;
			FoliageMaterialUniforms Material;
		};
		const auto sum = [&](size_t ladder, uint64_t Use::*of) {
			uint64_t all = 0;
			for (const Eye &eye : tables.Eyes)
				if (eye.Candidates > 0) all += eye.Uses[ladder].*of;
			return all;
		};
		// The shade the wide maps keep comes before what the camera wants baked.
		for (size_t index = 0; index < tables.Ladders.size(); ++index)
			if (tables.Ladders[index].ImpostorKey != 0 && sum(index, &Use::Shading) > 0)
				state.Impostors->KeepShade(tables.Ladders[index].ImpostorKey);
		for (size_t index = 0; index < tables.Ladders.size(); ++index) {
			const Ladder &ladder = tables.Ladders[index];
			const uint64_t beyond = sum(index, &Use::Beyond);
			if (beyond == 0) continue;
			const MeshEntry &mesh = *ladder.Meshes[0];
			// The level that would be drawn where the impostor begins. It is only looked at to
			// tell whether the impostor is better, so nothing about it is in the recipe.
			uint32_t last = 0;
			while (last + 1 < ladder.MeshCount && ladder.Row.Starts[last] < ladder.ImpostorStart)
				++last;
			uint64_t recipe = ladder.Flat ? 2 : 1;
			bool ready = true;
			const auto runsOf = [&](const MeshEntry &from) {
				std::vector<BakeRun> runs;
				const auto list =
					[&](const MeshRange &range, core::Name name, const std::array<float, 4> &colour) {
						if (range.IndexCount == 0) return;
						BakeRun &run = runs.emplace_back();
						run.Range = range;
						run.Texture = state.Textures.Default();
						run.Material.Colour = {colour[0], colour[1], colour[2], colour[3]};
						run.Material.Surface = {
							ladder.Look.Roughness,
							ladder.Look.AlphaCutoff,
							ladder.Look.Translucency,
							(name.IsValid() ? 1.0f : 0.0f) + (ladder.Flat ? 2.0f : 0.0f)
						};
						if (!name.IsValid()) return;
						const core::Name owner = FoliageTextureOwner(state, view, name, ladder.ContentOwner);
						SDL_GPUTexture *const texture = state.Textures.Find(name, owner);
						ready = ready && (texture != nullptr || !state.AwaitingTexture(name, owner));
						run.Texture = texture != nullptr ? texture : state.Textures.Missing();
						if (&from == &mesh)
							recipe = scene::MixSignature(recipe, state.Textures.RevisionOf(name, owner));
					};
				if (from.Runs.empty()) list(from.Whole, {}, {1.0f, 1.0f, 1.0f, 1.0f});
				for (size_t run = 0; run < from.Runs.size(); ++run)
					list(
						from.Runs[run],
						run < from.Textures.size() ? from.Textures[run] : core::Name{},
						run < from.Colours.size() ? from.Colours[run] : std::array{1.0f, 1.0f, 1.0f, 1.0f}
					);
				return runs;
			};
			std::vector<BakeRun> runs = runsOf(mesh);
			std::vector<BakeRun> coarse = last > 0 ? runsOf(*ladder.Meshes[last]) : std::vector<BakeRun>{};
			// A leaf without its picture would be baked as a sheet.
			if (!ready || runs.empty()) continue;
			ImpostorSubject subject;
			subject.Key = ladder.ImpostorKey;
			subject.Recipe = recipe;
			subject.Mesh = &mesh;
			subject.Worth = double(beyond) * ladder.Meshes[ladder.MeshCount - 1]->Whole.IndexCount / 3.0;
			const auto drawer = [this, &state](std::vector<BakeRun> list) {
				return [this, &state, runs = std::move(list)](
						   SDL_GPUCommandBuffer *command,
						   SDL_GPURenderPass *pass,
						   const ImpostorBox &box,
						   std::span<const ImpostorAxes> axes,
						   uint32_t first
					   ) {
					SDL_BindGPUGraphicsPipeline(pass, ImpostorBake);
					const SDL_GPUBufferBinding vertices{state.Meshes.Vertices(), 0};
					const SDL_GPUBufferBinding indices{state.Meshes.Indices(), 0};
					SDL_BindGPUVertexBuffers(pass, 0, &vertices, 1);
					SDL_BindGPUIndexBuffer(pass, &indices, SDL_GPU_INDEXELEMENTSIZE_32BIT);
					SDL_GPUBuffer *const attributes = state.Meshes.Attributes();
					SDL_BindGPUVertexStorageBuffers(pass, 0, &attributes, 1);
					for (const BakeRun &run : runs) {
						const SDL_GPUTextureSamplerBinding texture{run.Texture, state.Textures.Sampler()};
						SDL_BindGPUFragmentSamplers(pass, 0, &texture, 1);
						SDL_PushGPUFragmentUniformData(command, 0, &run.Material, sizeof(run.Material));
						for (size_t column = 0; column < axes.size(); ++column) {
							ImpostorColumn(pass, first + uint32_t(column));
							const glm::mat4 clip = ImpostorClip(box, axes[column]);
							SDL_PushGPUVertexUniformData(command, 0, &clip, sizeof(clip));
							SDL_DrawGPUIndexedPrimitives(
								pass, run.Range.IndexCount, 1, run.Range.FirstIndex, run.Range.VertexOffset, 0
							);
						}
					}
					return true;
				};
			};
			subject.Draw = drawer(std::move(runs));
			if (!coarse.empty()) subject.DrawCoarse = drawer(std::move(coarse));
			state.Impostors->Want(std::move(subject));
		}
	}

	// Sends everything `Uploads` lists, and the plants that are due, in one copy.
	bool FoliageDevice::Send(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command) {
		uint64_t total = 0;
		for (const Upload &upload : Uploads)
			total += upload.Bytes;
		if (total == 0) return true;
		if (total > UINT32_MAX) return false;
		if (Staging == nullptr || StagingBytes < total) {
			if (Staging != nullptr) gpu::ReleaseTransferBuffer(state.Device, Staging);
			SDL_GPUTransferBufferCreateInfo info{};
			info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
			info.size = uint32_t(total);
			Staging = gpu::CreateTransferBuffer(state.Device, &info);
			StagingBytes = Staging != nullptr ? info.size : 0;
		}
		auto *const mapped =
			Staging != nullptr
				? static_cast<std::byte *>(SDL_MapGPUTransferBuffer(state.Device, Staging, true))
				: nullptr;
		if (mapped == nullptr) {
			ENGINE_WARN("foliage: nothing to upload {} bytes from: {}", total, SDL_GetError());
			return false;
		}
		uint32_t at = 0;
		for (const Upload &upload : Uploads) {
			std::memcpy(mapped + at, upload.From, upload.Bytes);
			at += upload.Bytes;
		}
		SDL_UnmapGPUTransferBuffer(state.Device, Staging);
		SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
		if (copy == nullptr) return false;
		at = 0;
		// Runs taken one after another lie end to end in the arena as they do in the staging,
		// so they go as one. Each copy has two barriers of its own, 1.5 microseconds of the
		// device: a road with 13'000 patches beside it held the desktop for 20 ms.
		for (size_t first = 0; first < Uploads.size();) {
			const Upload &upload = Uploads[first];
			uint32_t bytes = upload.Bytes;
			for (++first; first < Uploads.size(); ++first) {
				const Upload &next = Uploads[first];
				if (upload.Whole || next.Whole || next.To != upload.To ||
					next.Offset != upload.Offset + bytes)
					break;
				bytes += next.Bytes;
			}
			const SDL_GPUTransferBufferLocation from{Staging, at};
			const SDL_GPUBufferRegion to{upload.To, upload.Offset, bytes};
			gpu::UploadBuffer(copy, &from, &to, upload.Whole, "foliage");
			at += bytes;
		}
		SDL_EndGPUCopyPass(copy);
		// A burst's staging is not kept for the quiet frames after it.
		if (StagingBytes > 8u << 20) {
			gpu::ReleaseTransferBuffer(state.Device, std::exchange(Staging, nullptr));
			StagingBytes = 0;
		}
		return true;
	}

	bool FoliageDevice::Cull(
		SDL_GPUCommandBuffer *command, const FoliageLook &look, const Tables &tables, Eye &eye
	) {
		FoliageCullUniforms uniforms;
		uniforms.Planes = FoliagePlanes(look);
		uniforms.Eye = FoliageEyeOf(look);
		const uint32_t chunks = uint32_t(eye.ChunkRows.size());
		uniforms.Counts = {chunks, FOLIAGE_GROUP_ROW, look.Skip, look.Fades ? 1u : 0u};
		uniforms.Limits.x = look.Reach > 0.0f ? look.Reach : std::numeric_limits<float>::max();
		uniforms.Limits.y = look.Thins;
		{
			std::array<SDL_GPUStorageBufferReadWriteBinding, 2> written{};
			written[0].buffer = eye.Buckets.Handle;
			written[1].buffer = eye.Visible.Handle;
			written[1].cycle = true;
			SDL_GPUComputePass *const pass = SDL_BeginGPUComputePass(command, nullptr, 0, written.data(), 2);
			if (pass == nullptr) return false;
			SDL_BindGPUComputePipeline(pass, CullPipeline);
			SDL_GPUBuffer *const read[]{
				eye.Chunks.Handle, Now->Plants.Batches.Handle, tables.Species.Handle, Arena.Handle
			};
			SDL_BindGPUComputeStorageBuffers(pass, 0, read, 4);
			SDL_PushGPUComputeUniformData(command, 0, &uniforms, sizeof(uniforms));
			SDL_DispatchGPUCompute(
				pass,
				std::min(chunks, FOLIAGE_GROUP_ROW),
				(chunks + FOLIAGE_GROUP_ROW - 1) / FOLIAGE_GROUP_ROW,
				1
			);
			SDL_EndGPUComputePass(pass);
		}
		SDL_GPUStorageBufferReadWriteBinding arguments{};
		arguments.buffer = eye.Arguments.Handle;
		arguments.cycle = true;
		SDL_GPUComputePass *const pass = SDL_BeginGPUComputePass(command, nullptr, 0, &arguments, 1);
		if (pass == nullptr) return false;
		SDL_BindGPUComputePipeline(pass, ArgumentsPipeline);
		SDL_GPUBuffer *const read[]{eye.Buckets.Handle, eye.Table.Handle};
		SDL_BindGPUComputeStorageBuffers(pass, 0, read, 2);
		const std::array<uint32_t, 4> count{uint32_t(eye.Draws.size()), 0, 0, 0};
		SDL_PushGPUComputeUniformData(command, 0, count.data(), sizeof(count));
		SDL_DispatchGPUCompute(pass, (count[0] + 63) / 64, 1, 1);
		SDL_EndGPUComputePass(pass);
		return true;
	}

	bool FoliageDevice::Finish(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		const View &view,
		std::span<const FoliageLook> looks,
		Tables &tables,
		bool pictures
	) {
		Stock &stock = Now->Plants;
		if (!pictures) Last.WideFiled = true;
		// The eyes whose plants have to be filed.
		std::vector<std::pair<size_t, uint64_t>> due;
		for (size_t index = 0; index < looks.size(); ++index) {
			const FoliageLook &look = looks[index];
			Eye &eye = tables.Eyes[index];
			eye.Draws.clear();
			eye.Candidates = 0;
			if (!look.Used || stock.Rows.empty()) continue;
			if (!Stands(look, pictures, tables, eye)) {
				Walk(look, pictures, tables, eye);
				if (look.Kept) Last.WideFiled = false;
			}
			Sight(look, eye);
		}
		if (Impostors) WantImpostors(state, view, tables);

		ENGINE_PROFILE_CAT("foliage tables", core::ProfileCategory::Render);
		constexpr SDL_GPUBufferUsageFlags READ = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
		constexpr SDL_GPUBufferUsageFlags DRAWN = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
		constexpr SDL_GPUBufferUsageFlags WRITTEN = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
		Uploads.clear();
		// Sends rows whose content is not what the device has of them.
		const auto keep = [&](Buffer &buffer,
							  const auto &rows,
							  SDL_GPUBufferUsageFlags usage,
							  uint64_t &sent,
							  uint64_t content) {
			if (sent == content) return true;
			sent = 0;
			const uint64_t bytes = rows.size() * sizeof(rows[0]);
			if (!Reserve(state.Device, buffer, bytes, usage)) return false;
			Uploads.push_back({buffer.Handle, 0, rows.data(), uint32_t(bytes), true});
			sent = content;
			return true;
		};
		bool ready = true;
		for (size_t index = 0; index < looks.size(); ++index) {
			const FoliageLook &look = looks[index];
			Eye &eye = tables.Eyes[index];
			if (eye.Candidates == 0) continue;
			ListDraws(state, view, look, tables, eye);
			if (eye.Draws.empty()) continue;
			eye.ViewProjection = look.ViewProjection;
			const uint64_t table =
				ContentHash().AddRows(std::span<const std::array<uint32_t, 4>>(eye.TableRows)).Value();
			// A map that is kept reads what was filed for it the last time.
			const uint64_t filed = ContentHash()
									   .Add(stock.Content)
									   .Add(tables.Content)
									   .Add(eye.Rows)
									   .Add(table)
									   .Add(FoliageLookContent(look))
									   .Value();
			if (look.Kept && eye.Filed == filed) continue;
			eye.Filed = 0;
			due.emplace_back(index, filed);
			ready = ready && keep(eye.Chunks, eye.ChunkRows, READ, eye.ChunksSent, eye.Rows) &&
					keep(eye.Rooms, eye.BucketRows, READ, eye.RoomsSent, eye.Rows) &&
					keep(eye.Table, eye.TableRows, READ, eye.TableSent, table) &&
					Reserve(
						state.Device,
						eye.Buckets,
						eye.BucketRows.size() * sizeof(eye.BucketRows[0]),
						READ | WRITTEN
					) &&
					Reserve(state.Device, eye.Visible, uint64_t(eye.Capacity) * 8, WRITTEN | DRAWN) &&
					Reserve(
						state.Device,
						eye.Arguments,
						eye.Draws.size() * sizeof(SDL_GPUIndexedIndirectDrawCommand),
						WRITTEN | SDL_GPU_BUFFERUSAGE_INDIRECT
					);
		}
		if (!due.empty())
			ready =
				ready && keep(stock.Batches, stock.Rows, READ | DRAWN, stock.Sent, stock.Content) &&
				keep(tables.Species, tables.SpeciesRows, READ | DRAWN, tables.SpeciesSent, tables.Content);
		ready = ready && Send(state, command);
		if (ready && !due.empty()) {
			// Counts start each frame from what the rooms say, which the device copies itself.
			SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
			ready = copy != nullptr;
			for (size_t at = 0; ready && at < due.size(); ++at) {
				const Eye &eye = tables.Eyes[due[at].first];
				const SDL_GPUBufferLocation from{eye.Rooms.Handle, 0}, to{eye.Buckets.Handle, 0};
				SDL_CopyGPUBufferToBuffer(
					copy, &from, &to, uint32_t(eye.BucketRows.size() * sizeof(eye.BucketRows[0])), true
				);
			}
			if (copy != nullptr) SDL_EndGPUCopyPass(copy);
		}
		for (const auto &[index, filed] : due) {
			Eye &eye = tables.Eyes[index];
			Count(RenderCounter::FoliagePlantsTested, eye.Candidates);
			ready = ready && Cull(command, looks[index], tables, eye);
			if (ready) eye.Filed = filed;
		}
		if (!ready) {
			// What of it reached the device nobody can say.
			ForgetSent();
			for (Eye &eye : tables.Eyes)
				eye.Draws.clear();
			return false;
		}
		for (size_t index = 0; index < looks.size(); ++index) {
			if (looks[index].Casts) continue;
			if (std::ranges::any_of(tables.Eyes[index].Draws, [&](const DrawCall &call) {
					return !call.Hidden && ((Bent.Wind.w > 0.0f && call.Sway.x + call.Sway.y > 0.0f) ||
											(Trodden && call.Sway.z > 0.0f));
				}))
				MovedFrame = state.FrameCounter;
		}
		return true;
	}

	void FoliageDevice::ForgetSent() {
		for (const std::unique_ptr<Scene> &scene : Scenes) {
			scene->Plants.Sent = 0;
			for (Tables *tables : {&scene->Own, &scene->Inner}) {
				tables->SpeciesSent = 0;
				for (Eye &eye : tables->Eyes)
					eye.ChunksSent = eye.RoomsSent = eye.TableSent = eye.Filed = 0;
			}
		}
	}

	bool FoliageDevice::FollowCharacters(const View &view, const core::Vector3 &eye, double seconds) {
		const auto [world, name] = FoliageWorldOf(view);
		auto found = std::ranges::find_if(Trails, [&](const Trail &trail) {
			return trail.World == world && trail.Name == name;
		});
		const bool fresh = found == Trails.end();
		if (fresh) {
			Trail &made = Trails.emplace_back();
			made.World = world;
			made.Name = name;
			made.Seconds = seconds;
			made.Origin = view.ParticleOrigin;
			found = std::prev(Trails.end());
		}
		Trail &trail = *found;
		trail.Seen = Serial;
		// Two views of one world step it once: the second finds no time gone.
		const auto passed = float(std::clamp(seconds - trail.Seconds, 0.0, 0.25));
		const bool later = seconds != trail.Seconds;
		if (later) trail.Moved = false;
		trail.Seconds = seconds;
		const auto shifted = [&](size_t axis) {
			return float(
				double(trail.Origin.Steps[axis]) * double(trail.Origin.Step) -
				double(view.ParticleOrigin.Steps[axis]) * double(view.ParticleOrigin.Step)
			);
		};
		const glm::vec3 by(shifted(0), shifted(1), shifted(2));
		for (Tread &tread : trail.Treads) {
			tread.Feet += by;
			tread.End += by;
		}
		trail.Origin = view.ParticleOrigin;

		for (Tread &tread : trail.Treads) {
			tread.Here = false;
			tread.Walks = tread.Walks && !later;
		}
		for (const FoliageBender &bender : view.FoliageBenders) {
			const glm::vec3 feet = FoliageVector(bender.Feet);
			auto known = std::ranges::find(trail.Treads, bender.Source, &Tread::Source);
			if (known == trail.Treads.end()) {
				if (glm::distance(feet, FoliageVector(eye)) > FOLIAGE_TREAD_REACH) continue;
				trail.Treads.push_back({.Source = bender.Source, .Feet = feet, .End = feet});
				known = std::prev(trail.Treads.end());
				known->Force = fresh ? 1.0f : 0.0f;
			}
			if (glm::distance(feet, known->Feet) > FOLIAGE_TREAD_JUMP) known->End = feet;
			known->Walks = known->Walks || known->Feet != feet;
			trail.Moved = trail.Moved || known->Walks;
			known->Feet = feet;
			known->Reach = bender.Reach;
			known->Here = true;
		}
		const float rise = 1.0f - std::exp(-passed / FOLIAGE_TREAD_RISE);
		const float arrive = passed / FOLIAGE_TREAD_ARRIVE;
		std::vector<std::pair<float, const Tread *>> near;
		for (Tread &tread : trail.Treads) {
			const std::pair before(tread.End, tread.Force);
			tread.End += (tread.Feet - tread.End) * rise;
			const glm::vec3 behind = tread.End - tread.Feet;
			const float length = glm::length(behind);
			// It arrives, so a picture nothing else moves in comes to rest. Not behind
			// feet on their way, which go less than that in a frame.
			if (!tread.Walks && length < 0.01f) tread.End = tread.Feet;
			if (length > FOLIAGE_TREAD_LONGEST)
				tread.End = tread.Feet + behind * (FOLIAGE_TREAD_LONGEST / length);
			// What nobody stands on any more rises as slowly as a trail does.
			tread.Force = tread.Here ? std::min(tread.Force + arrive, 1.0f)
									 : tread.Force - passed / (2.0f * FOLIAGE_TREAD_RISE);
			trail.Moved = trail.Moved || before != std::pair(tread.End, tread.Force);
			near.emplace_back(glm::distance(tread.Feet, FoliageVector(eye)), &tread);
		}
		std::ranges::sort(near, {}, [](const auto &entry) {
			return std::pair(entry.first, entry.second->Source.Id);
		});
		// The first one left out sets how far the others count, so nobody is cut off
		// at full force.
		float furthest = FOLIAGE_TREAD_REACH;
		if (near.size() > MAXIMUM_FOLIAGE_TREADS)
			furthest = std::clamp(near[MAXIMUM_FOLIAGE_TREADS].first, 0.01f, furthest);
		Bent.Treads = {};
		size_t count = 0;
		for (const auto &[away, tread] : near) {
			if (count == MAXIMUM_FOLIAGE_TREADS) break;
			const float force =
				tread->Force * std::clamp((furthest - away) / (FOLIAGE_TREAD_FADE * furthest), 0.0f, 1.0f);
			if (force <= 0.0f) continue;
			Bent.Treads[2 * count] = glm::vec4(tread->Feet, tread->Reach);
			Bent.Treads[2 * count + 1] = glm::vec4(tread->End, force);
			++count;
		}
		Bent.Clock.w = float(count);
		std::erase_if(trail.Treads, [&](const Tread &tread) {
			return tread.Force <= 0.0f ||
				   glm::distance(tread.Feet, FoliageVector(eye)) > 2.0f * FOLIAGE_TREAD_REACH;
		});
		return trail.Moved;
	}

	void FoliageDevice::Prepare(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		const View &view,
		const FoliageFrame &frame
	) {
		ENGINE_PROFILE_CAT("prepare foliage", core::ProfileCategory::Render);
		++Serial;
		Last = {};
		// Nobody asks for the pictures of a view without plants, so the last view's go here.
		Now = nullptr;
		Uploads.clear();
		Trodden = false;
		if (Serial % 64 == 0) {
			std::erase_if(Fields, [&](const auto &entry) {
				if (entry.second.Seen + FOLIAGE_KEPT_FRAMES >= Serial) return false;
				DropField(entry.second);
				return true;
			});
			std::erase_if(Scenes, [&](const std::unique_ptr<Scene> &scene) {
				if (scene->Seen + FOLIAGE_KEPT_FRAMES >= Serial) return false;
				Drop(state.Device, *scene);
				return true;
			});
		}
		std::erase_if(Trails, [&](const Trail &trail) { return trail.Seen + FOLIAGE_KEPT_FRAMES < Serial; });
		Impostors = frame.Impostors && state.Impostors != nullptr;
		Detail = frame.Detail;
		if (view.Foliage.empty() || !Load(state)) return;
		if (!SquareSent && Square.Handle != nullptr) {
			constexpr static std::array<uint32_t, 6> SQUARE{0, 1, 2, 3, 4, 5};
			Uploads.push_back({Square.Handle, 0, SQUARE.data(), sizeof(SQUARE), true});
			SquareSent = Send(state, command);
			Uploads.clear();
		}
		const float speed = glm::length(FoliageVector(frame.Wind));
		Bent.Wind =
			speed > 0.01f ? glm::vec4(FoliageVector(frame.Wind) / speed, speed / 10.0f) : glm::vec4(0.0f);
		Sun = glm::vec4(FoliageVector(frame.ToSun), 0.0f);
		// The clock wraps after some hours, at a moment no wave can hide. The gusts
		// start from the world's zero, so they stay where they are when it moves.
		const world::WorldOrigin &origin = view.ParticleOrigin;
		Bent.Clock = {
			float(std::fmod(frame.Seconds, 16384.0)),
			float(std::fmod(double(origin.Steps[0]) * double(origin.Step), 65536.0)),
			float(std::fmod(double(origin.Steps[2]) * double(origin.Step), 65536.0)),
			0.0f
		};

		const auto [world, name] = FoliageWorldOf(view);
		const FoliageLook &camera = frame.Looks[size_t(FoliageEye::Camera)];
		const core::Vector3 &eye = camera.Eye;
		Bent.Eye = FoliageEyeOf(camera);
		Trodden = FollowCharacters(view, eye, frame.Seconds);
		Now = &SceneOf(view, world, name);
		Now->Seen = Serial;
		for (Tables *tables : {&Now->Own, &Now->Inner})
			for (Eye &eye : tables->Eyes) {
				eye.Draws.clear();
				eye.Candidates = 0;
			}
		if (Now->Own.Eyes.size() < frame.Looks.size()) Now->Own.Eyes.resize(frame.Looks.size());
		{
			ENGINE_PROFILE_CAT("foliage species", core::ProfileCategory::Render);
			ContentHash fields;
			for (const FoliageFieldView &field : view.Foliage)
				fields.Add(field.Source.Id).Add(field.Revision);
			Now->Plants.Fields = fields.Value();
			ReadLadders(state, view, Now->Own);
		}
		{
			ENGINE_PROFILE_CAT("foliage fields", core::ProfileCategory::Render);
			// The nearest field first, as it arrives first.
			Now->Holds.assign(view.Foliage.size(), nullptr);
			bool strange = false;
			for (size_t index = 0; index < view.Foliage.size() && !strange; ++index) {
				const auto held = Fields.find(FoliageFieldKey(world, name, view.Foliage[index].Source));
				strange = held == Fields.end() || held->second.Revision != view.Foliage[index].Revision;
			}
			std::vector<size_t> order(view.Foliage.size());
			std::iota(order.begin(), order.end(), size_t{0});
			if (strange)
				std::ranges::sort(order, {}, [&](size_t index) {
					return (view.Foliage[index].Frame.Position - eye).MagnitudeSquared();
				});
			for (const size_t index : order)
				Now->Holds[index] = &Hold(view.Foliage[index], world, name);
		}

		// The plants that are due, and room for them.
		if (!Arriving.empty()) {
			ENGINE_PROFILE_CAT("foliage arrivals", core::ProfileCategory::Render);
			const uint64_t bytes = uint64_t(ArenaPlants) * scene::FOLIAGE_INSTANCE_BYTES;
			if (Arena.Bytes < bytes) {
				const Buffer old = std::exchange(Arena, Buffer{});
				if (!Reserve(
						state.Device,
						Arena,
						bytes,
						SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ | SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ
					)) {
					Arena = old;
					return;
				}
				if (old.Handle != nullptr) {
					SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
					const SDL_GPUBufferLocation from{old.Handle, 0}, to{Arena.Handle, 0};
					SDL_CopyGPUBufferToBuffer(copy, &from, &to, old.Bytes, false);
					SDL_EndGPUCopyPass(copy);
					gpu::ReleaseBuffer(state.Device, old.Handle);
				}
			}
			uint32_t sent = 0;
			size_t taken = 0;
			for (; taken < Arriving.size(); ++taken) {
				Run &run = *Arriving[taken];
				if (sent != 0 && sent + run.Count > MAXIMUM_PLANTS_UPLOADED) break;
				sent += run.Count;
				Uploads.push_back(
					{Arena.Handle,
					 run.First * uint32_t(scene::FOLIAGE_INSTANCE_BYTES),
					 run.Waiting->data(),
					 run.Count * uint32_t(scene::FOLIAGE_INSTANCE_BYTES),
					 false}
				);
			}
			if (!Send(state, command)) return;
			Uploads.clear();
			for (size_t run = 0; run < taken; ++run)
				Arriving[run]->Waiting.reset();
			for (auto &[key, held] : Fields) {
				if (!held.Waits) continue;
				held.Version = ++Versions;
				held.Waits = std::ranges::any_of(held.Runs, [](const Run *run) {
					return run != nullptr && run->Waiting != nullptr;
				});
			}
			Arriving.erase(Arriving.begin(), Arriving.begin() + std::ptrdiff_t(taken));
			Count(RenderCounter::FoliagePlantsUploaded, sent);
		}

		ListBatches(view);
		Last.Fields = uint32_t(view.Foliage.size());
		Last.Batches = uint32_t(Now->Plants.Rows.size());
		Last.ResidentPlants = ArenaPlants;
		for (const auto &[first, count] : Spare)
			Last.ResidentPlants -= count;
		(void)Finish(state, command, view, frame.Looks, Now->Own, false);
		for (size_t index = 0; index < frame.Looks.size(); ++index) {
			const Eye &own = Now->Own.Eyes[index];
			Last.Candidates[index] = own.Candidates;
			Last.Draws[index] = own.Draws.empty() ? 0 : own.Drawn;
		}
	}

	void FoliageDevice::PreparePictures(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		const View &view,
		std::span<const FoliageLook> looks
	) {
		ENGINE_PROFILE_CAT("prepare foliage pictures", core::ProfileCategory::Render);
		if (Now == nullptr) return;
		Tables &tables = Now->Inner;
		for (Eye &eye : tables.Eyes) {
			eye.Draws.clear();
			eye.Candidates = 0;
		}
		if (looks.empty() || !Ready || Picture == nullptr || Now->Holds.size() != view.Foliage.size()) return;
		if (tables.Eyes.size() < looks.size()) tables.Eyes.resize(looks.size());
		ReadLadders(state, view, tables);
		(void)Finish(state, command, view, looks, tables, true);
		for (size_t index = 0; index < looks.size(); ++index) {
			const Eye &eye = tables.Eyes[index];
			Last.Pictures += eye.Draws.empty() ? 0 : 1;
			Last.PictureCandidates += eye.Candidates;
			Last.PictureDraws += eye.Draws.empty() ? 0 : eye.Drawn;
		}
	}

	// --- Drawing --------------------------------------------------------------

	void FoliageDevice::BindPlants(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		SDL_GPURenderPass *pass,
		const Tables &tables,
		const Eye &eye,
		const PassClip &clip,
		const PassAnchor &anchor,
		bool impostors,
		bool still
	) {
		const SDL_GPUBufferBinding vertices{state.Meshes.Vertices(), 0};
		const SDL_GPUBufferBinding indices{impostors ? Square.Handle : state.Meshes.Indices(), 0};
		if (!impostors) SDL_BindGPUVertexBuffers(pass, 0, &vertices, 1);
		SDL_BindGPUIndexBuffer(pass, &indices, SDL_GPU_INDEXELEMENTSIZE_32BIT);
		SDL_GPUBuffer *const storage[]{
			eye.Visible.Handle,
			Now->Plants.Batches.Handle,
			tables.Species.Handle,
			Arena.Handle,
			state.Meshes.Attributes()
		};
		SDL_BindGPUVertexStorageBuffers(pass, 0, storage, uint32_t(std::size(storage)));
		// The wide maps are kept from frame to frame, and a sway is less than their texels.
		static constexpr FoliageBreeze STILL;
		const FoliageDrawUniforms uniforms{clip, Sun, still ? STILL : Bent, anchor};
		SDL_PushGPUVertexUniformData(command, 0, &uniforms, sizeof(uniforms));
	}

	uint32_t FoliageDevice::DrawCalls(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		SDL_GPURenderPass *pass,
		const Eye &eye,
		const glm::mat4 &viewProjection,
		const PassClip &clip,
		const std::function<void(bool)> &turn,
		const std::function<bool(const DrawCall &)> &counts,
		bool picture
	) {
		const glm::vec4 from = ImpostorEye(viewProjection);
		const uint32_t block = picture ? 3 : 0;
		SDL_GPUTexture *bound = nullptr;
		const ImpostorAtlas *atlas = nullptr;
		uint32_t drawn = 0;
		for (size_t draw = 0; draw < eye.Draws.size(); ++draw) {
			const DrawCall &call = eye.Draws[draw];
			if (call.Hidden || (counts && !counts(call))) continue;
			if (drawn == 0 || (atlas != nullptr) != (call.Impostor != nullptr)) {
				turn(call.Impostor != nullptr);
				bound = nullptr;
			}
			atlas = call.Impostor;
			if (atlas != nullptr) {
				state.Impostors->Bind(pass, *atlas);
				const ImpostorLookUniforms look{
					from,
					glm::vec4(atlas->Box.Centre, picture ? 1.0f : 0.0f),
					glm::vec4(atlas->Box.Half, 0.0f)
				};
				SDL_PushGPUVertexUniformData(command, 1, &look, sizeof(look));
			} else if (call.Texture != bound) {
				bound = call.Texture;
				const SDL_GPUTextureSamplerBinding binding{bound, state.Textures.Sampler()};
				SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1);
			}
			// The velocity of an impostor reads neither, and has its own in place.
			if (atlas != nullptr && !counts) {
				FoliageImpostorUniforms material{clip, call.Surface};
				material.Surface.y = state.ImpostorsTinted ? 1.0f : 0.0f;
				SDL_PushGPUFragmentUniformData(command, block, &material, sizeof(material));
			} else if (atlas == nullptr) {
				const FoliageMaterialUniforms material{call.Colour, call.Surface};
				SDL_PushGPUFragmentUniformData(command, block, &material, sizeof(material));
			}
			SDL_DrawGPUIndexedPrimitivesIndirect(
				pass, eye.Arguments.Handle, uint32_t(draw * sizeof(SDL_GPUIndexedIndirectDrawCommand)), 1
			);
			++drawn;
		}
		return drawn;
	}

	uint32_t FoliageDevice::Draw(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		SDL_GPURenderPass *pass,
		FoliageEye which,
		const glm::mat4 &viewProjection,
		TargetFormats formats
	) {
		if (!Draws(which)) return 0;
		const Eye &eye = Now->Own.Eyes[size_t(which)];
		const bool camera = which == FoliageEye::Camera;
		const PassClip clip =
			camera ? PassClip::OfScene(viewProjection) : PassClip::OfOwnDepth(viewProjection);
		const auto turn = [&](bool impostors) {
			state.Graphics.Bind(
				pass,
				camera ? (impostors ? ImpostorSurface : Surface) : (impostors ? ImpostorShadow : Shadow),
				formats
			);
			BindPlants(
				state,
				command,
				pass,
				Now->Own,
				eye,
				clip,
				camera ? PassAnchor::OfScene(viewProjection) : PassAnchor(),
				impostors,
				which == FoliageEye::SunMiddle || which == FoliageEye::SunFar
			);
		};
		return DrawCalls(state, command, pass, eye, viewProjection, clip, turn, {});
	}

	uint32_t FoliageDevice::DrawMotion(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		SDL_GPURenderPass *pass,
		const FoliageMotion &motion,
		TargetFormats formats
	) {
		if (!Draws(FoliageEye::Camera)) return 0;
		const Eye &eye = Now->Own.Eyes[size_t(FoliageEye::Camera)];
		// The clock wraps after some hours, which is no motion.
		const float seconds = Bent.Clock.x - motion.Before.Clock.x;
		if (seconds < 0.0f || seconds > 1.0f) return 0;
		const float speed = std::max(Bent.Wind.w, motion.Before.Wind.w);
		// The wind itself may have changed, which moves a plant as time does.
		const bool changed = Bent.Wind != motion.Before.Wind;
		const bool trodden = Bent.Clock.w != motion.Before.Clock.w || Bent.Treads != motion.Before.Treads;
		const auto moves = [&](const DrawCall &call) {
			if (call.Hidden) return false;
			const float blown = changed
									? speed * (call.Sway.x + call.Sway.y)
									: seconds * (FOLIAGE_LEAN_RATE * speed * call.Sway.x +
												 FOLIAGE_SHAKE_RATE * std::min(speed, 2.0f) * call.Sway.y);
			const float reach = blown + (trodden ? call.Sway.z : 0.0f);
			return reach * motion.Focal > FOLIAGE_LEAST_MOTION * std::max(call.Nearest, 0.01f);
		};
		if (std::ranges::none_of(eye.Draws, moves)) return 0;
		if (!std::exchange(MotionTried, true)) {
			SDL_GPUShader *const vertex =
				state.LoadShader("foliage-velocity.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 2, 5);
			SDL_GPUShader *const fragment =
				state.LoadShader("foliage-velocity.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1);
			std::vector<TargetPipelines::Wanted> wanted;
			if (vertex != nullptr && fragment != nullptr) {
				SDL_GPUColorTargetDescription colour{};
				colour.format = SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT;
				SDL_GPUGraphicsPipelineCreateInfo info = FoliagePipeline(vertex, fragment);
				SceneDepth::PullNearer(info.rasterizer_state);
				info.depth_stencil_state.compare_op = SceneDepth::NEARER_OR_SAME;
				info.target_info.color_target_descriptions = &colour;
				info.target_info.num_color_targets = 1;
				info.target_info.depth_stencil_format = state.DepthFormat;
				wanted.emplace_back(Motion, info, formats);
			}
			SDL_GPUShader *const farVertex =
				state.LoadShader("foliage-impostor-velocity.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 3, 5);
			SDL_GPUShader *const farFragment =
				state.LoadShader("impostor-velocity.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 3, 1);
			if (farVertex != nullptr && farFragment != nullptr) {
				SDL_GPUColorTargetDescription colour{};
				colour.format = SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT;
				SDL_GPUGraphicsPipelineCreateInfo info = FoliagePipeline(farVertex, farFragment);
				info.vertex_input_state = {};
				info.depth_stencil_state.compare_op = SceneDepth::NEARER_OR_SAME;
				info.target_info.color_target_descriptions = &colour;
				info.target_info.num_color_targets = 1;
				info.target_info.depth_stencil_format = state.DepthFormat;
				wanted.emplace_back(ImpostorMotion, info, formats);
			}
			(void)state.Graphics.CreateAll(
				std::move(wanted), state.Binary.Form == resources::ShaderForm::Msl
			);
			if (Motion == nullptr || ImpostorMotion == nullptr)
				ENGINE_WARN("foliage: no motion vectors: {}", SDL_GetError());
			for (SDL_GPUShader *const shader : {vertex, fragment, farVertex, farFragment})
				state.Graphics.ReleaseShader(shader);
		}
		if (Motion == nullptr || ImpostorMotion == nullptr) return 0;
		const PassClip clip = PassClip::OfScene(motion.Drawn);
		const auto turn = [&](bool impostors) {
			state.Graphics.Bind(pass, impostors ? ImpostorMotion : Motion, formats);
			BindPlants(
				state, command, pass, Now->Own, eye, clip, PassAnchor::OfScene(motion.Drawn), impostors
			);
			if (impostors) {
				const std::array<glm::vec4, 2> before{motion.Before.Wind, motion.Before.Clock};
				SDL_PushGPUVertexUniformData(command, 2, before.data(), sizeof(before));
				const FoliageImpostorMotionUniforms views{clip, motion.Current, motion.Previous};
				SDL_PushGPUFragmentUniformData(command, 0, &views, sizeof(views));
				return;
			}
			const FoliageMotionUniforms before{
				motion.Current,
				motion.Previous,
				motion.Before,
				PassAnchor::OfMatrix(motion.Current),
				PassAnchor::OfMatrix(motion.Previous)
			};
			SDL_PushGPUVertexUniformData(command, 1, &before, sizeof(before));
		};
		return DrawCalls(state, command, pass, eye, motion.Drawn, clip, turn, moves);
	}

	uint32_t FoliageDevice::DrawPicture(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		SDL_GPURenderPass *pass,
		size_t picture,
		const PictureLighting &light,
		TargetFormats formats
	) {
		if (!DrawsPicture(picture)) return 0;
		const Eye &eye = Now->Inner.Eyes[picture];
		const PassClip clip = PassClip::OfScene(eye.ViewProjection);
		light.Push(command);
		const auto turn = [&](bool impostors) {
			state.Graphics.Bind(pass, impostors ? ImpostorPicture : Picture, formats);
			BindPlants(
				state,
				command,
				pass,
				Now->Inner,
				eye,
				clip,
				PassAnchor::OfScene(eye.ViewProjection),
				impostors
			);
			// A mesh reads one image of its own, and an impostor three.
			light.BindAfter(impostors ? 3 : 1, pass);
			SDL_GPUBuffer *const crowns = state.CrownRowsBound();
			SDL_BindGPUFragmentStorageBuffers(pass, 0, &crowns, 1);
		};
		return DrawCalls(state, command, pass, eye, eye.ViewProjection, clip, turn, {}, true);
	}

	uint32_t FoliageDevice::DrawPictureDepth(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		SDL_GPURenderPass *pass,
		size_t picture,
		TargetFormats formats
	) {
		if (!DrawsPicture(picture)) return 0;
		const Eye &eye = Now->Inner.Eyes[picture];
		const PassClip clip = PassClip::OfOwnDepth(eye.ViewProjection);
		const auto turn = [&](bool impostors) {
			state.Graphics.Bind(pass, impostors ? ImpostorShadow : Shadow, formats);
			BindPlants(state, command, pass, Now->Inner, eye, clip, PassAnchor(), impostors);
		};
		return DrawCalls(state, command, pass, eye, eye.ViewProjection, clip, turn, {});
	}

	void FoliageDevice::Forget(SDL_GPUDevice *device, uint64_t world, const core::Name &name) {
		std::erase_if(Scenes, [&](const std::unique_ptr<Scene> &scene) {
			if (scene->World != world || scene->Name != name) return false;
			Drop(device, *scene);
			return true;
		});
		std::erase_if(Trails, [&](const Trail &trail) { return trail.World == world && trail.Name == name; });
		std::erase_if(Fields, [&](const auto &entry) {
			if (entry.second.World != world || entry.second.Name != name) return false;
			DropField(entry.second);
			return true;
		});
	}

	void FoliageDevice::Release(SDL_GPUDevice *device) {
		const auto release = [&](Buffer &buffer) {
			if (buffer.Handle != nullptr) gpu::ReleaseBuffer(device, buffer.Handle);
			buffer = {};
		};
		release(Arena);
		release(Square);
		SquareSent = false;
		ReleaseCrowns(device);
		for (const std::unique_ptr<Scene> &scene : Scenes)
			Drop(device, *scene);
		Scenes.clear();
		if (Staging != nullptr) gpu::ReleaseTransferBuffer(device, std::exchange(Staging, nullptr));
		for (SDL_GPUComputePipeline **pipeline : {&CullPipeline, &ArgumentsPipeline})
			if (*pipeline != nullptr)
				SDL_ReleaseGPUComputePipeline(device, std::exchange(*pipeline, nullptr));
	}

	// --- The renderer's own ---------------------------------------------------

	void ReleaseFoliage(RendererAccess::Impl &state) {
		if (state.Foliage == nullptr) return;
		state.Foliage->Release(state.Device);
		state.Foliage.reset();
	}

	void ForgetFoliage(RendererAccess::Impl &state, uint64_t world, const core::Name &name) {
		if (state.Foliage != nullptr) state.Foliage->Forget(state.Device, world, name);
	}

	uint64_t FoliageMotionSignature(const RendererAccess::Impl &state, double seconds) {
		if (state.Foliage == nullptr) return 0;
		// Plants that arrive show up in a mirror even when nothing moves.
		if (const size_t waiting = state.Foliage->Waiting(); waiting != 0)
			return scene::NonzeroSignature(scene::MixSignature(std::bit_cast<uint64_t>(seconds), waiting));
		return state.Foliage->Moving(state.FrameCounter) ? std::bit_cast<uint64_t>(seconds) | 1 : 0;
	}

	std::optional<core::AABB>
	FoliageCasterBounds(std::span<const FoliageFieldView> fields, const core::Vector3 &eye, float reach) {
		std::optional<core::AABB> bounds;
		const glm::vec3 low = FoliageVector(eye) - reach, high = FoliageVector(eye) + reach;
		for (const FoliageFieldView &field : fields) {
			if (!field.Casts || field.Batches.empty()) continue;
			const glm::mat3 turn = glm::mat3_cast(field.Frame.Rotation());
			const glm::vec3 minimum = FoliageVector(field.Minimum), maximum = FoliageVector(field.Maximum);
			const glm::vec3 half = (maximum - minimum) * 0.5f;
			const glm::vec3 centre =
				FoliageVector(field.Frame.Position) + turn * ((minimum + maximum) * 0.5f);
			const glm::vec3 spread =
				glm::abs(turn[0]) * half.x + glm::abs(turn[1]) * half.y + glm::abs(turn[2]) * half.z;
			const glm::vec3 from = glm::max(centre - spread, low), to = glm::min(centre + spread, high);
			if (from.x > to.x || from.y > to.y || from.z > to.z) continue;
			const core::AABB box({from.x, from.y, from.z}, {to.x, to.y, to.z});
			bounds = bounds ? bounds->Union(box) : box;
		}
		return bounds;
	}
}
