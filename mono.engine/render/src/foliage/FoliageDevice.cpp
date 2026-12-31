#include "FoliageDevice.hpp"

#include "ContentHash.hpp"
#include "SceneDepth.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "raytrace/RayMesh.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/View.hpp>
#include <engine/scene/characters/Upright.hpp>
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
		static_assert(sizeof(FoliageBreeze) == 96 + 52 * MAXIMUM_FOLIAGE_TREADS);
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
		// `Material` of `impostor-velocity-main.glsl`.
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
		// Seconds in which what somebody shakes comes to rest once they stand, and the speed in
		// metres a second at which it shakes most.
		constexpr float FOLIAGE_SHAKE_ENDS = 0.4f, FOLIAGE_SHAKE_SPEED = 4.0f;
		// Seconds in which a character that comes or goes does so.
		constexpr float FOLIAGE_TREAD_ARRIVE = 0.15f;
		// Feet that go further than this in one frame did not walk.
		constexpr float FOLIAGE_TREAD_JUMP = 6.0f;
		// The cosine between the way up and that of the frame trails are in at which that follows.
		constexpr float TRAMPLE_CHART_TURNS = 0.995f;
		// How far a push takes a plant's middle at most, in distances from its root:
		// twice the sine of half of `FOLIAGE_TREAD_TURN` in `foliage-plant.glsl`.
		constexpr float FOLIAGE_TREAD_LEAN = 1.2f;
		// Groups in one row of a dispatch, under the device's limit of 65535.
		constexpr uint32_t FOLIAGE_GROUP_ROW = 32768;
		// Frames a field nobody shows keeps its plants.
		constexpr uint64_t FOLIAGE_KEPT_FRAMES = 180;
		// Frames a field is shown as it was while its new plants are on their way.
		constexpr uint64_t FOLIAGE_WAIT_FRAMES = 120;
		// Batches a visible plant's word can name.
		constexpr size_t MAXIMUM_VISIBLE_BATCHES = 1u << 20;
		// What an eye knows of the batches holds for this many metres around where it looked,
		// and while its lens is within this factor of what it was.
		constexpr float FOLIAGE_STRIDE = 4.0f;
		constexpr float FOLIAGE_LENS_ROOM = 1.1f;
		// The same for how far the picture of an eye with parallel rays goes past its edges. The
		// sun's near map swings about the camera as it turns.
		constexpr float FOLIAGE_MAP_ROOM = 48.0f;
		// What rounding may take from how far an eye may go, in metres.
		constexpr float FOLIAGE_ROUNDING = 0.01f;
		// A plant the near plane cuts, but for a lens wider than 150 degrees, is no further from
		// the eye than this many times its own reach.
		constexpr float FOLIAGE_CUT_REACH = 8.0f;
		// Buckets of a species: its levels, and the impostor.
		constexpr uint32_t FOLIAGE_KIND_BUCKETS = scene::FOLIAGE_LODS + 1;
		// A chunk of no plant. Its first is past the end of every batch, so its group ends at once.
		constexpr std::array<uint32_t, 2> FOLIAGE_GAP{0, 0x7FFFFFFFu};
		// Rows a table of runs may have in gaps, beside as many as are in use, before it is
		// packed.
		constexpr uint32_t FOLIAGE_GAPS = 4096;
		constexpr uint32_t FOLIAGE_MOST_CHUNKS = 1u << 28;
		// How far apart in bytes two changes of a table lie to be two copies, and the most copies
		// one takes. Each has two barriers of its own.
		constexpr size_t FOLIAGE_COPY_APART = 4096;
		constexpr size_t FOLIAGE_MOST_COPIES = 32;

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
				.AddRow(look.Least)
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
		Vertex = state.LoadShader("foliage.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1, 6);
		Fragment = state.LoadShader("foliage.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1);
		ShadowVertex = state.LoadShader("foliage-shadow.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1, 6);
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
								  uint32_t rows,
								  const char *fragmentName,
								  uint32_t images) {
			SDL_GPUShader *const vertex =
				state.LoadShader(vertexName, SDL_GPU_SHADERSTAGE_VERTEX, 0, blocks, rows);
			SDL_GPUShader *const fragment =
				state.LoadShader(fragmentName, SDL_GPU_SHADERSTAGE_FRAGMENT, images, 4, 1);
			loading.Shaders.insert(loading.Shaders.end(), {vertex, fragment});
			if (vertex == nullptr || fragment == nullptr) return;
			surface.vertex_shader = vertex;
			surface.fragment_shader = fragment;
			loading.Pipelines.emplace_back(slot, surface);
		};
		describe(Picture, "foliage-forward.vert", 1, 6, "foliage-forward.frag", 4);
		surface.vertex_input_state = {};
		describe(ImpostorPicture, "foliage-impostor.vert", 2, 5, "foliage-impostor-forward.frag", 6);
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
			state.LoadShader("foliage-impostor-shadow.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 3, 1);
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

	bool RunSpace::Take(uint32_t count, uint32_t most, uint32_t &first) {
		first = 0;
		if (count == 0) return true;
		const auto gap = std::ranges::find_if(Gaps, [&](const auto &entry) { return entry.second >= count; });
		if (gap != Gaps.end()) {
			first = gap->first;
			const uint32_t left = gap->second - count;
			Gaps.erase(gap);
			if (left != 0) Gaps.emplace(first + count, left);
		} else {
			if (uint64_t(Past) + count > most) return false;
			first = Past;
			Past += count;
		}
		Taken += count;
		return true;
	}

	void RunSpace::Give(uint32_t first, uint32_t count) {
		if (count == 0) return;
		Taken -= count;
		auto [at, made] = Gaps.emplace(first, count);
		if (const auto next = std::next(at); next != Gaps.end() && at->first + at->second == next->first) {
			at->second += next->second;
			Gaps.erase(next);
		}
		if (at != Gaps.begin()) {
			const auto before = std::prev(at);
			if (before->first + before->second == at->first) {
				before->second += at->second;
				Gaps.erase(at);
				at = before;
			}
		}
		// A gap at the end is no gap, the table ends before it.
		if (at->first + at->second != Past) return;
		Past = at->first;
		Gaps.erase(at);
	}

	void RunSpace::Clear() {
		Past = Taken = 0;
		Gaps.clear();
	}

	void ListChanges(
		std::vector<std::byte> &sent,
		std::span<const std::byte> now,
		std::vector<std::pair<uint32_t, uint32_t>> &changes
	) {
		constexpr size_t STEP = 64, STRETCH = 4096;
		changes.clear();
		const auto differs = [&](size_t at, size_t count) {
			return std::memcmp(sent.data() + at, now.data() + at, count) != 0;
		};
		const auto add = [&](size_t at, size_t count) {
			if (!changes.empty() && changes.back().first + changes.back().second + FOLIAGE_COPY_APART > at)
				changes.back().second = uint32_t(at + count - changes.back().first);
			else
				changes.emplace_back(uint32_t(at), uint32_t(count));
		};
		const size_t common = std::min(sent.size(), now.size());
		for (size_t stretch = 0; stretch < common; stretch += STRETCH) {
			const size_t end = std::min(stretch + STRETCH, common);
			if (!differs(stretch, end - stretch)) continue;
			for (size_t at = stretch; at < end; at += STEP)
				if (const size_t count = std::min(STEP, end - at); differs(at, count)) add(at, count);
		}
		if (now.size() > common) add(common, now.size() - common);
		size_t total = 0;
		for (const auto &[at, count] : changes)
			total += count;
		if (total * 2 > now.size() || changes.size() > FOLIAGE_MOST_COPIES)
			changes.assign(1, {0, uint32_t(now.size())});
		sent.resize(now.size());
		for (const auto &[at, count] : changes)
			std::memcpy(sent.data() + at, now.data() + at, count);
	}

	FoliageDevice::Run *FoliageDevice::Take(const scene::FoliageBatch &batch) {
		auto [found, made] = Runs.try_emplace(batch.Key);
		Run &run = found->second;
		if (made) {
			run.Count = uint32_t(batch.Count());
			if (!ArenaRoom.Take(run.Count, MAXIMUM_RESIDENT_PLANTS, run.First)) {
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
		if (found->second.Waiting != nullptr) std::erase(Arriving, &found->second);
		ArenaRoom.Give(found->second.First, found->second.Count);
		Runs.erase(found);
		Full = false;
	}

	void FoliageDevice::DropRuns(std::span<Run *const> runs, std::span<const uint64_t> keys) {
		for (size_t batch = 0; batch < keys.size(); ++batch)
			if (runs[batch] != nullptr) Drop(keys[batch]);
	}

	void FoliageDevice::DropOld(Held &held) {
		DropRuns(held.OldRuns, held.OldKeys);
		held.OldRuns.clear();
		held.OldKeys.clear();
		held.Stands = 0;
	}

	void FoliageDevice::DropField(const Held &held) {
		DropRuns(held.OldRuns, held.OldKeys);
		DropRuns(held.Runs, held.Keys);
	}

	void FoliageDevice::Hold(const FoliageFieldView &field, Held &held) {
		// The new runs are taken first, so a batch in both keeps its place.
		Held old = std::exchange(held, Held{});
		held.Key = old.Key;
		held.World = old.World;
		held.Name = old.Name;
		held.Batches = field.BatchesKey;
		held.Version = ++Versions;
		held.Seen = Serial;
		held.Runs.reserve(field.Batches.size());
		held.Keys.reserve(field.Batches.size());
		for (const scene::FoliageBatch &batch : field.Batches) {
			held.Runs.push_back(Take(batch));
			held.Keys.push_back(batch.Key);
			held.Short = held.Short || held.Runs.back() == nullptr;
			held.Waits += held.Runs.back() != nullptr && held.Runs.back()->Waiting != nullptr;
		}
		// Without room for both, the new plants come first.
		if (held.Waits == 0 || held.Short || old.Keys.empty()) {
			DropField(old);
			return;
		}
		if (old.Stands != 0) {
			DropRuns(old.Runs, old.Keys);
			held.OldRuns = std::move(old.OldRuns);
			held.OldKeys = std::move(old.OldKeys);
			held.Stands = old.Stands;
			held.Since = old.Since;
			return;
		}
		// What never arrived was never shown, and is not sent for nothing.
		for (size_t batch = 0; batch < old.Keys.size(); ++batch)
			if (old.Runs[batch] != nullptr && old.Runs[batch]->Waiting != nullptr) {
				Drop(old.Keys[batch]);
				old.Runs[batch] = nullptr;
			}
		held.OldRuns = std::move(old.Runs);
		held.OldKeys = std::move(old.Keys);
		held.Stands = old.Version;
		held.Since = Serial;
	}

	void FoliageDevice::HoldFields(
		const View &view, uint64_t world, const core::Name &name, const core::Vector3 &eye
	) {
		ENGINE_PROFILE_CAT("foliage fields", core::ProfileCategory::Render);
		std::vector<Held *> &holds = Now->Holds;
		holds.resize(view.Foliage.size(), nullptr);
		std::vector<size_t> due;
		for (size_t index = 0; index < holds.size(); ++index) {
			const FoliageFieldView &field = view.Foliage[index];
			const uint64_t key = FoliageFieldKey(world, name, field.Source);
			Held *&held = holds[index];
			// A field is let go long after the last scene that names it.
			if (held == nullptr || held->Key != key) {
				held = &Fields[key];
				held->Key = key;
				held->World = world;
				held->Name = name;
			}
			held->Seen = Serial;
			if (held->Stands != 0 && held->Since + FOLIAGE_WAIT_FRAMES < Serial) {
				DropOld(*held);
				held->Version = ++Versions;
			}
			if (held->Batches != field.BatchesKey || (held->Short && !Full)) due.push_back(index);
		}
		// The nearest field first, as it arrives first.
		std::ranges::sort(due, {}, [&](size_t index) {
			return (view.Foliage[index].Frame.Position - eye).MagnitudeSquared();
		});
		ENGINE_DELTA_ROWS("render.foliage.fields.hold", holds.size(), due.size());
		for (const size_t index : due)
			Hold(view.Foliage[index], *holds[index]);
	}

	// --- One frame ------------------------------------------------------------

	namespace {
		// The furthest any vertex of a mesh leans and shakes by its own channel, or
		// below zero for a mesh without one.
		glm::vec2 SwayOf(const MeshTable &meshes, const MeshEntry &mesh) {
			const MeshChannel values = meshes.ChannelOf(mesh, 1);
			if (!values) return glm::vec2(-1.0f);
			glm::vec2 furthest(0.0f);
			for (size_t vertex = 0; vertex < values.Count; ++vertex) {
				const glm::vec2 sway(std::abs(values[vertex][0]), std::abs(values[vertex][1]));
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
			// arch-waiver delta-name: only meshes not read before are listed
			ENGINE_DELTA_ROWS("render.foliage.plants.read", due.size(), due.size());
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
	void
	FoliageDevice::ReadLadder(RendererAccess::Impl &state, const View &view, uint32_t kind, Tables &tables) {
		const scene::FoliageSpecies &species = Now->Plants.Kinds[kind].Look;
		Ladder &ladder = tables.Ladders[kind];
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
		if (ladder.Count == 0) return;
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
				ladder.Shown = true;
				++tables.Impostors;
			} else if (const ImpostorAtlas *const shade =
						   pictures ? nullptr
									: state.Impostors->FindShade(ladder.ImpostorKey, *ladder.Meshes[0])) {
				// It stands after the last mesh at no distance at all, so no camera reaches
				// it. The coarse sun maps take the last level whatever the distance is.
				ladder.Impostor = shade;
				++ladder.Count;
				++tables.Shades;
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
		row.Levels = {
			ladder.Count,
			kind * FOLIAGE_KIND_BUCKETS,
			ladder.MeshCount,
			std::bit_cast<uint32_t>(std::max(species.TrailSeconds, 0.0f))
		};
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

	void FoliageDevice::EachEye(Scene &scene, const std::function<void(Eye &)> &each) {
		std::ranges::for_each(scene.Own.Eyes, each);
		std::ranges::for_each(scene.Inner.Eyes, each);
		for (Parked &parked : scene.Others)
			std::ranges::for_each(parked.Eyes, each);
	}

	void FoliageDevice::Drop(SDL_GPUDevice *device, Scene &scene) {
		const auto release = [&](Buffer &buffer) {
			if (buffer.Handle != nullptr) gpu::ReleaseBuffer(device, buffer.Handle);
			buffer = {};
		};
		release(scene.Plants.Batches.Held);
		release(scene.Ways);
		release(scene.Own.Species.Held);
		release(scene.Inner.Species.Held);
		EachEye(scene, [&](Eye &eye) {
			for (Buffer *buffer :
				 {&eye.Chunks.Held,
				  &eye.Rooms.Held,
				  &eye.Calls.Held,
				  &eye.Buckets,
				  &eye.Visible,
				  &eye.Arguments})
				release(*buffer);
		});
		for (std::array<Buffer, 3> &file : scene.Files)
			std::ranges::for_each(file, release);
		ReleaseCrownMap(device, scene.Shade);
		if (Now == &scene) Now = nullptr;
	}

	void FoliageDevice::ReadLadders(RendererAccess::Impl &state, const View &view, Tables &tables) {
		ENGINE_PROFILE_CAT("foliage species", core::ProfileCategory::Render);
		const Stock &stock = Now->Plants;
		const bool pictures = &tables == &Now->Inner;
		const auto count = [&] {
			(pictures ? Last.PictureImpostors : Last.Impostors) = tables.Impostors;
			if (!pictures) Last.ImpostorShades = tables.Shades;
		};
		const uint64_t read =
			ContentHash()
				.Add(stock.KindsVersion)
				.Add(state.Meshes.Edition())
				.Add(state.Textures.TimingRevision())
				.Add(state.ResourceEpoch)
				.Add(FoliageWorldOf(view).second.Id())
				.Add(view.WorldName.Id())
				.Add(view.ContentOwnerOf(view.WorldName).Id())
				.AddRow(Detail)
				.Add(
					(Impostors ? 1u : 0u) | (state.ImpostorsEverywhere ? 2u : 0u) |
					(ImpostorBake != nullptr ? 4u : 0u) | (ImpostorSurface != nullptr ? 8u : 0u) |
					(ImpostorShadow != nullptr ? 16u : 0u) | (ImpostorPicture != nullptr ? 32u : 0u)
				)
				.Value();
		if (tables.Read == read) {
			// An atlas comes and goes by itself, and asking for one is also what keeps it.
			bool same = true;
			for (const Ladder &ladder : tables.Ladders) {
				if (ladder.ImpostorKey == 0) continue;
				const ImpostorAtlas *atlas = state.Impostors->Find(ladder.ImpostorKey, *ladder.Meshes[0]);
				const bool shown = atlas != nullptr;
				if (!shown && !pictures)
					atlas = state.Impostors->FindShade(ladder.ImpostorKey, *ladder.Meshes[0]);
				same = same && atlas == ladder.Impostor && shown == ladder.Shown;
			}
			if (same) {
				count();
				return;
			}
		}
		tables.Read = read;
		ENGINE_DELTA("render.foliage.species.read");
		tables.Impostors = tables.Shades = 0;
		tables.Ladders.assign(stock.Kinds.size(), {});
		for (uint32_t kind = 0; kind < stock.Kinds.size(); ++kind) {
			if (stock.Kinds[kind].Uses == 0) continue;
			tables.Ladders[kind].Key = stock.Kinds[kind].Key;
			ReadLadder(state, view, kind, tables);
		}
		ReadPlants(state, view, tables);
		count();

		ContentHash all;
		tables.SpeciesRows.clear();
		for (Ladder &ladder : tables.Ladders) {
			ladder.Middle = glm::length(glm::vec3(ladder.Row.Centre));
			ladder.Reach = FoliageReachOf(ladder.Row);
			// The key alone says that an impostor may be asked for, before there is one.
			ContentHash content;
			content.AddRow(ladder.Row).Add(ladder.Key).Add(ladder.ImpostorKey).Add(ladder.Impostor);
			for (uint32_t level = 0; level < ladder.MeshCount; ++level)
				content.Add(ladder.Meshes[level]).Add(ladder.Meshes[level]->Revision);
			ladder.Content = content.AddRow(ladder.ImpostorStart).Value();
			if (ladder.Count != 0) {
				// Where its buckets begin does not show, and no trail lies in those maps.
				FoliageSpeciesRow row = ladder.Row;
				row.Levels[1] = row.Levels[3] = 0;
				ladder.Shade = ContentHash()
								   .AddRow(row)
								   .Add(ladder.Meshes[ladder.MeshCount - 1]->Revision)
								   .Add(ladder.Impostor)
								   .Value();
			}
			tables.SpeciesRows.push_back(ladder.Row);
			all.Add(ladder.Content);
		}
		tables.Content = all.Value();
	}

	void FoliageDevice::TakeKinds(const FoliageFieldView &field, Plot &plot) {
		Stock &stock = Now->Plants;
		// The new ones are taken first, so a species in both keeps its number.
		const std::vector<uint32_t> before = std::exchange(plot.Kinds, {});
		plot.Kinds.reserve(field.Species.size());
		for (size_t index = 0; index < field.Species.size(); ++index) {
			const auto [found, made] = stock.KindOf.try_emplace(field.SpeciesKeys[index], 0);
			if (made) {
				if (stock.FreeKinds.empty()) {
					found->second = uint32_t(stock.Kinds.size());
					stock.Kinds.emplace_back();
				} else {
					found->second = stock.FreeKinds.back();
					stock.FreeKinds.pop_back();
				}
				stock.Kinds[found->second] = {field.SpeciesKeys[index], 0, field.Species[index]};
				stock.KindsVersion = ++Versions;
			}
			++stock.Kinds[found->second].Uses;
			plot.Kinds.push_back(found->second);
		}
		GiveKinds(before);
	}

	void FoliageDevice::GiveKinds(std::span<const uint32_t> kinds) {
		Stock &stock = Now->Plants;
		for (const uint32_t kind : kinds) {
			if (--stock.Kinds[kind].Uses != 0) continue;
			stock.KindOf.erase(stock.Kinds[kind].Key);
			stock.Kinds[kind] = {};
			stock.FreeKinds.push_back(kind);
			stock.KindsVersion = ++Versions;
		}
	}

	void FoliageDevice::FillPlot(const FoliageFieldView &field, const Held &held, Plot &plot) {
		Stock &stock = Now->Plants;
		TakeKinds(field, plot);
		const uint32_t count = uint32_t(field.Batches.size());
		if (plot.Count != count) {
			stock.Room.Give(plot.First, plot.Count);
			plot.Count = 0;
			bool room = stock.Room.Take(count, MAXIMUM_VISIBLE_BATCHES, plot.First);
			if (!room) {
				PackPlots();
				room = stock.Room.Take(count, MAXIMUM_VISIBLE_BATCHES, plot.First);
			}
			if (room) plot.Count = count;
			if (stock.Rows.size() < stock.Room.End()) stock.Rows.resize(stock.Room.End());
		}
		stock.Batched -= plot.Batches;
		plot.Batches = 0;
		plot.At = FoliageVector(field.Frame.Position);
		plot.Turn = field.Frame.Rotation();
		for (uint32_t batch = 0; batch < plot.Count; ++batch) {
			const scene::FoliageBatch &source = field.Batches[batch];
			FoliageBatchRow &row = stock.Rows[plot.First + batch];
			row = {};
			row.Range[2] = plot.Kinds[field.SpeciesOf[batch]];
			const Run *const run = held.Runs[batch];
			// Plants on their way are not there to draw.
			if (run == nullptr || run->Waiting != nullptr || run->Count == 0) continue;
			row.Position = glm::vec4(plot.At, 0.0f);
			row.Rotation = {plot.Turn.x, plot.Turn.y, plot.Turn.z, plot.Turn.w};
			row.Range = {run->First, run->Count, row.Range[2], run->Serial};
			row.Low = glm::vec4(FoliageVector(source.Minimum), source.SmallestScale);
			row.High = glm::vec4(FoliageVector(source.Maximum), source.LargestScale);
			++plot.Batches;
		}
		stock.Batched += plot.Batches;
		// One that found no room asks again in the next frame.
		plot.Revision = plot.Count == count ? field.Revision : 0;
		plot.Plants = held.Version;
		plot.Version = plot.Placed = ++Versions;
	}

	void FoliageDevice::PackPlots() {
		Stock &stock = Now->Plants;
		std::vector<FoliageBatchRow> rows;
		rows.reserve(stock.Room.Used());
		stock.Room.Clear();
		for (Plot &plot : stock.Plots) {
			if (plot.Count == 0) continue;
			const auto from = stock.Rows.begin() + std::ptrdiff_t(plot.First);
			rows.insert(rows.end(), from, from + std::ptrdiff_t(plot.Count));
			(void)stock.Room.Take(plot.Count, MAXIMUM_VISIBLE_BATCHES, plot.First);
			// The chunks of every eye name rows by their place.
			plot.Version = plot.Placed = ++Versions;
		}
		stock.Rows = std::move(rows);
		stock.Content = ++Versions;
	}

	void FoliageDevice::ListBatches(const View &view) {
		ENGINE_PROFILE_CAT("foliage rows", core::ProfileCategory::Render);
		Stock &stock = Now->Plants;
		stock.Places.resize(view.Foliage.size(), 0);
		bool changed = false;
		size_t moved = 0;
		double gone = 0.0;
		for (size_t index = 0; index < view.Foliage.size(); ++index) {
			const FoliageFieldView &field = view.Foliage[index];
			const Held &held = *Now->Holds[index];
			uint32_t &place = stock.Places[index];
			if (place >= stock.Plots.size() || stock.Plots[place].Key != held.Key) {
				const auto [found, made] = stock.PlotOf.try_emplace(held.Key, 0);
				if (made) {
					if (stock.FreePlots.empty()) {
						found->second = uint32_t(stock.Plots.size());
						stock.Plots.emplace_back();
					} else {
						found->second = stock.FreePlots.back();
						stock.FreePlots.pop_back();
					}
					stock.Plots[found->second].Key = held.Key;
				}
				place = found->second;
			}
			Plot &plot = stock.Plots[place];
			plot.Seen = Serial;
			const glm::vec3 at = FoliageVector(field.Frame.Position);
			const glm::quat turn = field.Frame.Rotation();
			const bool stands = held.Stands != 0 && plot.Plants == held.Stands;
			if (!stands && (plot.Revision != field.Revision || plot.Plants != held.Version)) {
				FillPlot(field, held, plot);
				changed = true;
				++moved;
			} else if (plot.Turn != turn) {
				plot.At = at;
				plot.Turn = turn;
				for (uint32_t row = plot.First; row < plot.First + plot.Count; ++row) {
					if (stock.Rows[row].Range[1] == 0) continue;
					stock.Rows[row].Position = glm::vec4(at, 0.0f);
					stock.Rows[row].Rotation = {turn.x, turn.y, turn.z, turn.w};
				}
				plot.Version = plot.Placed = ++Versions;
				changed = true;
				++moved;
			} else if (plot.At != at) {
				// One that only goes keeps its rows, and what eyes know of them holds for as far
				// as it went.
				const double step = double(glm::distance(plot.At, at));
				plot.Gone += step;
				gone = std::max(gone, step);
				plot.At = at;
				for (uint32_t row = plot.First; row < plot.First + plot.Count; ++row)
					if (stock.Rows[row].Range[1] != 0) stock.Rows[row].Position = glm::vec4(at, 0.0f);
				plot.Placed = ++Versions;
				changed = true;
				++moved;
			}
		}
		for (uint32_t place = 0; place < stock.Plots.size(); ++place) {
			Plot &plot = stock.Plots[place];
			if (plot.Key == 0 || plot.Seen == Serial) continue;
			GiveKinds(plot.Kinds);
			stock.Room.Give(plot.First, plot.Count);
			stock.Batched -= plot.Batches;
			stock.PlotOf.erase(plot.Key);
			plot = {};
			stock.FreePlots.push_back(place);
			changed = true;
		}
		if (stock.Room.End() > 2 * stock.Room.Used() + FOLIAGE_GAPS) PackPlots();
		stock.Rows.resize(stock.Room.End());
		stock.Gone += gone;
		if (changed) stock.Content = ++Versions;
		ENGINE_DELTA_ROWS("render.foliage.batches.list", view.Foliage.size(), moved);
		Now->Listed = Serial;
	}

	float FoliageDevice::AimRoom(const FoliageLook &look, uint64_t aimed, const Eye &eye) const {
		constexpr float NONE = -1.0f, ENDLESS = std::numeric_limits<float>::infinity();
		if (eye.Aimed != aimed) return NONE;
		if (look.Kept) return ENDLESS;
		if (look.Away <= 0.0f &&
			(look.Lens > eye.Aim.Lens * FOLIAGE_LENS_ROOM || look.Lens * FOLIAGE_LENS_ROOM < eye.Aim.Lens))
			return NONE;
		const bool parallel = FoliageRaysParallel(look);
		if (parallel != FoliageRaysParallel(eye.Aim)) return NONE;
		if (!parallel) return ENDLESS;
		const glm::vec3 now = FoliageVector(look.Eye);
		const std::array<glm::vec4, 6> planes = FoliagePlanes(look), before = FoliagePlanes(eye.Aim);
		float room = FOLIAGE_MAP_ROOM;
		for (size_t plane = 0; plane < planes.size(); ++plane) {
			const glm::vec3 turned = glm::vec3(planes[plane]) - glm::vec3(before[plane]);
			const float turn = glm::length(turned);
			// Without an end any turn may bring plants in from far away.
			if (turn > 0.0f && look.Reach <= 0.0f) return NONE;
			room = std::min(
				room,
				FOLIAGE_MAP_ROOM - turn * look.Reach -
					std::abs(glm::dot(turned, now) + planes[plane].w - before[plane].w)
			);
		}
		return room;
	}

	void FoliageDevice::WalkField(
		const FoliageLook &look,
		const std::array<glm::vec4, 6> &planes,
		bool picture,
		const Tables &tables,
		const Plot &plot,
		Found &found,
		std::vector<std::array<uint32_t, 2>> &chunks
	) const {
		chunks.clear();
		found.From = FoliageVector(look.Eye);
		found.Gone = plot.Gone;
		found.Same = std::numeric_limits<float>::infinity();
		found.Plants = 0;
		found.Ball = glm::vec4(0.0f);
		found.Uses.clear();
		found.Content = 0;

		const float stride = look.Kept ? 0.0f : FOLIAGE_STRIDE;
		const float room = look.Kept || look.Away > 0.0f ? 1.0f : FOLIAGE_LENS_ROOM;
		const bool parallel = FoliageRaysParallel(look);
		// Turning about is what an eye does most, so what lies beside its picture is only left out
		// where rays are parallel, or for an eye that is looked through again whenever it turns.
		const bool cuts = parallel || look.Kept;
		const std::array<glm::vec4, 6> local = FoliagePlanesIn(planes, plot.At, plot.Turn);
		const glm::vec3 from = glm::conjugate(plot.Turn) * (found.From - plot.At);
		// Nothing of the field changes before the eye has gone from one distance to the other.
		const auto until = [&](float distance, float border) {
			if (look.Away <= 0.0f && !look.Kept)
				found.Same = std::min(found.Same, std::abs(distance - border));
		};
		glm::vec3 all(FOLIAGE_NEVER), over(-FOLIAGE_NEVER);
		size_t last = 0;
		for (uint32_t slot = plot.First; slot < plot.First + plot.Count; ++slot) {
			const FoliageBatchRow &batch = Now->Plants.Rows[slot];
			const uint32_t count = batch.Range[1];
			const Ladder &ladder = tables.Ladders[batch.Range[2]];
			if (count == 0 || ladder.Count == 0 || (look.Casts && !ladder.Look.CastShadow)) continue;
			const FoliageSpeciesRow &row = ladder.Row;
			const float smallest = batch.Low.w, largest = batch.High.w;
			const glm::vec3 low(batch.Low), high(batch.High);
			// `begin` is `near` where that is not cut off at the eye.
			float begin = look.Away, near = look.Away, far = look.Away;
			const float reach = ladder.Reach * largest;
			if (2.0f * reach < look.Least) continue;
			if (look.Away <= 0.0f) {
				std::tie(near, far) =
					FoliageBoxDistance(from, low - ladder.Middle * largest, high + ladder.Middle * largest);
				begin = near - stride;
				near = std::max(begin, 0.0f);
				far += stride;
				if (look.Reach > 0.0f) {
					until(begin, look.Reach);
					if (near > look.Reach) continue;
				}
			}
			// Metres to a plant of the largest and of the smallest scale, for one of a distance over
			// its scale.
			const float wide = largest * room / look.Lens, narrow = smallest / (look.Lens * room);
			const float closest = near / wide, furthest = far / narrow;
			if (row.Shape.z < FOLIAGE_NEVER) until(begin, row.Shape.z * wide);
			if (closest >= row.Shape.z) continue;
			if (cuts && !FoliageBoxSeen(local, low - reach, high + reach)) continue;
			all = glm::min(all, low - reach);
			over = glm::max(over, high + reach);

			// A level that fades in starts short of where it takes over.
			const float early = look.Fades ? 1.0f - FOLIAGE_FADE_SHARE : 1.0f;
			for (uint32_t level = 0; level + 1 < ladder.Count && row.Starts[level] < FOLIAGE_NEVER; ++level) {
				until(begin, row.Starts[level] * wide);
				until(far, row.Starts[level] * early * narrow);
			}
			const auto levelAt = [&](float away) {
				uint32_t level = 0;
				while (level + 1 < ladder.Count && away >= row.Starts[level])
					++level;
				return level;
			};
			const auto drawn = [&](uint32_t level) {
				if (level >= ladder.MeshCount) return level;
				const uint32_t end = look.Skip >= scene::FOLIAGE_LODS ? ladder.Count : ladder.MeshCount;
				return std::min(level + look.Skip, end - 1);
			};
			uint32_t first = drawn(levelAt(closest));
			// A plant the near plane cuts stays a mesh. The plane of an eye with a vanishing
			// point is as good as at it, and no other plant beside it is in the picture.
			if (look.Ends) {
				const bool anywhere = parallel || picture;
				if (!anywhere) until(begin, FOLIAGE_CUT_REACH * reach);
				if (anywhere || near <= FOLIAGE_CUT_REACH * reach)
					first = std::min(first, ladder.MeshCount - 1);
			}
			const uint32_t end = drawn(levelAt(furthest / early));

			if (last >= found.Uses.size() || found.Uses[last].Kind != batch.Range[2]) {
				last = size_t(
					std::ranges::find(found.Uses, batch.Range[2], &FieldUse::Kind) - found.Uses.begin()
				);
				if (last == found.Uses.size()) found.Uses.emplace_back().Kind = batch.Range[2];
			}
			FieldUse &use = found.Uses[last];
			for (uint32_t level = first; level <= end; ++level)
				use.Levels[level] += count;
			for (uint32_t plant = 0; plant < count; plant += FOLIAGE_CHUNK)
				chunks.push_back({slot, plant});
			found.Plants += count;
			if (look.Casts) {
				if (look.Skip >= scene::FOLIAGE_LODS) use.Shading += count;
			} else {
				use.Nearest = std::min(use.Nearest, begin / largest);
				use.Scale = std::min(use.Scale, largest);
				if (ladder.ImpostorKey != 0) {
					until(far, ladder.ImpostorStart * narrow);
					if (furthest > ladder.ImpostorStart) use.Beyond += count;
				}
			}
			if (look.Kept) {
				// A sum, so the order of the batches does not count.
				FoliageBatchRow said = batch;
				said.Range[2] = 0;
				found.Content += ContentHash().AddRow(said).Add(ladder.Shade).Value();
			}
		}
		if (found.Plants > 0)
			found.Ball = glm::vec4(plot.Turn * ((all + over) * 0.5f), glm::length(over - all) * 0.5f);
	}

	void FoliageDevice::PlaceChunks(Eye &eye, Found &found, std::span<const std::array<uint32_t, 2>> chunks) {
		const auto place = [&] { return eye.ChunkRows.begin() + std::ptrdiff_t(found.First); };
		if (found.Count == chunks.size()) {
			if (std::ranges::equal(chunks, std::span(eye.ChunkRows).subspan(found.First, found.Count)))
				return;
		} else {
			std::fill_n(place(), found.Count, FOLIAGE_GAP);
			eye.ChunkRoom.Give(found.First, found.Count);
			found.Count = 0;
			if (!eye.ChunkRoom.Take(uint32_t(chunks.size()), FOLIAGE_MOST_CHUNKS, found.First)) {
				found.Plants = 0;
				found.Uses.clear();
				eye.ChunksVersion = ++Versions;
				return;
			}
			found.Count = uint32_t(chunks.size());
			if (eye.ChunkRows.size() < eye.ChunkRoom.End())
				eye.ChunkRows.resize(eye.ChunkRoom.End(), FOLIAGE_GAP);
		}
		std::ranges::copy(chunks, place());
		eye.ChunksVersion = ++Versions;
	}

	void FoliageDevice::PackChunks(Eye &eye) {
		std::vector<std::array<uint32_t, 2>> rows;
		rows.reserve(eye.ChunkRoom.Used());
		eye.ChunkRoom.Clear();
		for (Found &found : eye.Fields) {
			if (found.Count == 0) continue;
			const auto from = eye.ChunkRows.begin() + std::ptrdiff_t(found.First);
			rows.insert(rows.end(), from, from + std::ptrdiff_t(found.Count));
			(void)eye.ChunkRoom.Take(found.Count, FOLIAGE_MOST_CHUNKS, found.First);
		}
		eye.ChunkRows = std::move(rows);
		eye.ChunksVersion = ++Versions;
	}

	void FoliageDevice::Merge(const FoliageLook &look, const Tables &tables, Eye &eye) {
		const Stock &stock = Now->Plants;
		const glm::vec3 now = FoliageVector(look.Eye);
		eye.Merged = now;
		ENGINE_DELTA("render.foliage.eye.merge");
		eye.Gone = stock.Gone;
		eye.Uses.assign(tables.Ladders.size(), {});
		eye.BucketRows.assign(tables.Ladders.size() * FOLIAGE_KIND_BUCKETS, {});
		eye.BatchContent = 0;
		for (size_t place = 0; place < eye.Fields.size(); ++place) {
			const Found &found = eye.Fields[place];
			if (found.Plants == 0) continue;
			eye.BatchContent += found.Content;
			const float gone = float(stock.Plots[place].Gone - found.Gone) +
							   (look.Away > 0.0f ? 0.0f : glm::distance(now, found.From));
			for (const FieldUse &of : found.Uses) {
				Use &use = eye.Uses[of.Kind];
				use.Nearest = std::min(use.Nearest, std::max(of.Nearest - gone / of.Scale, 0.0f));
				use.Beyond += of.Beyond;
				use.Shading += of.Shading;
				for (uint32_t level = 0; level < of.Levels.size(); ++level)
					eye.BucketRows[of.Kind * FOLIAGE_KIND_BUCKETS + level][2] += of.Levels[level];
			}
		}

		// What is nearest is drawn first, so what stands behind it is hidden before its pixels
		// are worked out.
		eye.Order.resize(tables.Ladders.size());
		std::iota(eye.Order.begin(), eye.Order.end(), 0u);
		std::ranges::stable_sort(eye.Order, {}, [&](uint32_t kind) { return eye.Uses[kind].Nearest; });
		eye.Capacity = 0;
		for (const uint32_t kind : eye.Order)
			for (uint32_t level = 0; level < tables.Ladders[kind].Count; ++level) {
				std::array<uint32_t, 4> &bucket = eye.BucketRows[kind * FOLIAGE_KIND_BUCKETS + level];
				bucket[1] = eye.Capacity;
				eye.Capacity += bucket[2];
			}
		eye.Layout = ContentHash()
						 .Add(eye.ChunksVersion)
						 .AddRows(std::span<const std::array<uint32_t, 4>>(eye.BucketRows))
						 .Value();
	}

	void FoliageDevice::Walk(const FoliageLook &look, bool picture, const Tables &tables, Eye &eye) {
		const Stock &stock = Now->Plants;
		ContentHash asked;
		asked
			.Add(
				(look.Casts ? 1u : 0u) | (look.Fades ? 2u : 0u) | (look.Ends ? 4u : 0u) |
				(look.Kept ? 8u : 0u) | (picture ? 16u : 0u)
			)
			.Add(look.Skip)
			.AddRow(look.Reach)
			.AddRow(look.Away > 0.0f ? look.Away * look.Lens : 0.0f);
		if (look.Kept) asked.Add(FoliageLookContent(look));
		const uint64_t aimed = asked.Value();
		const glm::vec3 now = FoliageVector(look.Eye);
		float room = AimRoom(look, aimed, eye);
		if (room >= 0.0f && eye.Stocked == stock.Content && eye.Laddered == tables.Content &&
			eye.Checked == now && (std::isinf(room) || eye.Sighted == look.ViewProjection))
			return;

		ENGINE_PROFILE_CAT("foliage gather", core::ProfileCategory::Render);
		if (room < 0.0f) {
			eye.Aimed = aimed;
			eye.Aim = look;
			room = AimRoom(look, aimed, eye);
			for (Found &found : eye.Fields)
				found.Plot = 0;
		}
		eye.Fields.resize(stock.Plots.size());
		const bool others = eye.Laddered != tables.Content;
		bool changed = eye.Uses.size() != tables.Ladders.size();
		std::vector<uint32_t> stale;
		size_t rows = 0;
		for (uint32_t place = 0; place < stock.Plots.size(); ++place) {
			const Plot &plot = stock.Plots[place];
			Found &found = eye.Fields[place];
			if (plot.Key == 0) {
				if (found.Count == 0 && found.Plot == 0) continue;
				PlaceChunks(eye, found, {});
				found = {};
				changed = true;
				continue;
			}
			const uint64_t version = look.Kept ? plot.Placed : plot.Version;
			bool holds = found.Plot == version;
			if (holds && !look.Kept) {
				const float gone = float(plot.Gone - found.Gone);
				const float away = gone + (look.Away > 0.0f ? 0.0f : glm::distance(now, found.From));
				holds = gone <= room && (away <= FOLIAGE_STRIDE || away < found.Same - FOLIAGE_ROUNDING);
			}
			if (holds && !others) continue;
			ContentHash ladders;
			for (const uint32_t kind : plot.Kinds)
				ladders.Add(tables.Ladders[kind].Content);
			if (holds && found.Ladders == ladders.Value()) continue;
			found.Plot = version;
			found.Ladders = ladders.Value();
			stale.push_back(place);
			rows += plot.Count;
		}
		if (!stale.empty()) {
			// Fields that hold little are looked through before a worker is awake.
			constexpr size_t WORTH_SHARING = 1024;
			FoliageLook from = eye.Aim;
			from.Eye = look.Eye;
			std::array<glm::vec4, 6> planes = FoliagePlanes(from);
			if (!look.Kept)
				for (glm::vec4 &plane : planes)
					plane.w += FOLIAGE_MAP_ROOM;
			if (Gathered.size() < stale.size()) Gathered.resize(stale.size());
			parallel::Jobs::For(
				stale.size(),
				4,
				[&](size_t first, size_t last) {
					for (size_t index = first; index < last; ++index)
						WalkField(
							from,
							planes,
							picture,
							tables,
							stock.Plots[stale[index]],
							eye.Fields[stale[index]],
							Gathered[index]
						);
				},
				rows < WORTH_SHARING ? stale.size() + 1 : 2
			);
			for (size_t index = 0; index < stale.size(); ++index)
				PlaceChunks(eye, eye.Fields[stale[index]], Gathered[index]);
			Last.Walked += uint32_t(stale.size());
			changed = true;
		}
		ENGINE_DELTA_ROWS("render.foliage.eye.walk", stock.Plots.size(), stale.size());
		if (changed) {
			if (look.Kept) Last.WideFiled = false;
			if (eye.ChunkRoom.End() > 2 * eye.ChunkRoom.Used() + FOLIAGE_GAPS) PackChunks(eye);
			eye.ChunkRows.resize(eye.ChunkRoom.End());
		}
		const float gone = float(stock.Gone - eye.Gone);
		if (changed ||
			(!look.Casts && look.Away <= 0.0f && glm::distance(now, eye.Merged) + gone > FOLIAGE_STRIDE))
			Merge(look, tables, eye);
		eye.Checked = now;
		eye.Stocked = stock.Content;
		eye.Laddered = tables.Content;
		// No matrix is this one, so what is in sight is found again.
		eye.Sighted = glm::mat4(std::numeric_limits<float>::quiet_NaN());
	}

	void FoliageDevice::Sight(const FoliageLook &look, Eye &eye) const {
		if (eye.Sighted == look.ViewProjection) {
			eye.Candidates = eye.InSight;
			return;
		}
		const std::array<glm::vec4, 6> planes = FoliagePlanes(look);
		eye.Sighted = look.ViewProjection;
		eye.InSight = 0;
		eye.Shown.assign((eye.BucketRows.size() + 63) / 64, 0);
		for (size_t place = 0; place < eye.Fields.size(); ++place) {
			const Found &found = eye.Fields[place];
			if (found.Plants == 0) continue;
			const glm::vec3 centre = Now->Plants.Plots[place].At + glm::vec3(found.Ball);
			bool seen = true;
			for (const glm::vec4 &plane : planes)
				seen = seen && glm::dot(glm::vec3(plane), centre) + plane.w >= -found.Ball.w;
			if (!seen) continue;
			eye.InSight += found.Plants;
			for (const FieldUse &use : found.Uses)
				for (uint32_t level = 0; level < use.Levels.size(); ++level) {
					const uint32_t bucket = use.Kind * FOLIAGE_KIND_BUCKETS + level;
					if (use.Levels[level] != 0) eye.Shown[bucket / 64] |= uint64_t{1} << (bucket % 64);
				}
		}
		eye.Candidates = eye.InSight;
	}

	void FoliageDevice::ListDraws(
		RendererAccess::Impl &state, const View &view, const FoliageLook &look, const Tables &tables, Eye &eye
	) {
		ENGINE_PROFILE_CAT("foliage draws", core::ProfileCategory::Render);
		ENGINE_DELTA("render.foliage.draws.list");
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
					call.Trail = ladder.Row.Wind.z > 0.0f ? ladder.Look.TrailSeconds : 0.0f;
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
				const bool whole = mesh.DrawnWhole();
				if (whole) list(mesh.Whole, {}, {1.0f, 1.0f, 1.0f, 1.0f});
				for (size_t run = 0; !whole && run < mesh.Runs.size(); ++run)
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
		ENGINE_PROFILE_CAT("foliage impostors wanted", core::ProfileCategory::Render);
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
			// Plants that end before their impostor begins never show it.
			if (ladder.ImpostorStart >= ladder.Row.Shape.z && sum(index, &Use::Shading) == 0) continue;
			const MeshEntry &mesh = *ladder.Meshes[0];
			// The level that would be drawn where the impostor begins. It is only looked at to
			// tell whether the impostor is better, so nothing about it is in the recipe.
			uint32_t last = 0;
			while (last + 1 < ladder.MeshCount && ladder.Row.Starts[last] < ladder.ImpostorStart)
				++last;
			uint64_t recipe = 1;
			ContentHash worn;
			worn.AddRow(ladder.Look.AlphaCutoff).Add(uint64_t(ladder.Flat ? 1 : 0));
			bool ready = true, blurred = false;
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
						if (&from != &mesh) return;
						worn.Add(owner.Id());
						recipe = scene::MixSignature(recipe, state.Textures.ContentRevisionOf(name, owner));
						blurred = blurred || BlursImpostor(state.Textures, name, owner);
					};
				const bool whole = from.DrawnWhole();
				if (whole) list(from.Whole, {}, {1.0f, 1.0f, 1.0f, 1.0f});
				for (size_t run = 0; !whole && run < from.Runs.size(); ++run)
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
			subject.Look = worn.Value();
			subject.Recipe = recipe;
			subject.Blurred = blurred;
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

	bool FoliageDevice::Keep(
		SDL_GPUDevice *device,
		Table &table,
		std::span<const std::byte> rows,
		SDL_GPUBufferUsageFlags usage,
		std::string_view label,
		uint64_t version
	) {
		if (rows.empty() || (version != 0 && table.Version == version)) return true;
		table.Version = 0;
		const SDL_GPUBuffer *const before = table.Held.Handle;
		if (!Reserve(device, table.Held, rows.size(), usage)) return false;
		if (table.Held.Handle != before) table.Sent.clear();
		ListChanges(table.Sent, rows, Changes);
		for (const auto &[at, count] : Changes)
			Uploads.push_back(
				{table.Held.Handle, at, rows.data() + at, count, at == 0 && count == rows.size(), label}
			);
		table.Version = version;
		return true;
	}

	// Sends everything `Uploads` lists in one copy pass.
	bool FoliageDevice::Send(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command) {
		uint64_t total = 0;
		for (const Upload &upload : Uploads)
			total += upload.Bytes;
		if (total == 0) return true;
		ENGINE_PROFILE_CAT("foliage uploads", core::ProfileCategory::Render);
		ENGINE_DELTA("render.foliage.tables.upload");
		if (total > UINT32_MAX) return false;
		if (Staging == nullptr || StagingBytes < total) {
			if (Staging != nullptr) gpu::ReleaseTransferBuffer(state.Device, Staging);
			SDL_GPUTransferBufferCreateInfo info{};
			info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
			// Half as much again, so uploads that grow do not make one a frame.
			info.size = uint32_t(std::min<uint64_t>(total + total / 2, UINT32_MAX));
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
			gpu::UploadBuffer(copy, &from, &to, upload.Whole, upload.Label);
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
		const uint32_t chunks = eye.ChunkRoom.End();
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
				eye.Chunks.Held.Handle,
				Now->Plants.Batches.Held.Handle,
				tables.Species.Held.Handle,
				Arena.Handle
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
		SDL_GPUBuffer *const read[]{eye.Buckets.Handle, eye.Calls.Held.Handle};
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
		{
			ENGINE_PROFILE_CAT("foliage eyes", core::ProfileCategory::Render);
			for (size_t index = 0; index < looks.size(); ++index) {
				const FoliageLook &look = looks[index];
				Eye &eye = tables.Eyes[index];
				eye.Draws.clear();
				eye.Candidates = 0;
				if (!look.Used || stock.Batched == 0) continue;
				Walk(look, pictures, tables, eye);
				Sight(look, eye);
			}
		}
		if (Impostors) WantImpostors(state, view, tables);

		ENGINE_PROFILE_CAT("foliage tables", core::ProfileCategory::Render);
		constexpr SDL_GPUBufferUsageFlags READ = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
		constexpr SDL_GPUBufferUsageFlags DRAWN = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
		constexpr SDL_GPUBufferUsageFlags WRITTEN = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
		Uploads.clear();
		bool ready = true;
		for (size_t index = 0; index < looks.size(); ++index) {
			const FoliageLook &look = looks[index];
			Eye &eye = tables.Eyes[index];
			if (eye.Candidates == 0) continue;
			ListDraws(state, view, look, tables, eye);
			if (eye.Draws.empty()) continue;
			eye.ViewProjection = look.ViewProjection;
			// An eye whose cull would read what it read the last time draws what was filed then.
			// `Content` says what is drawn into a map that is kept, and the rest where on the
			// device it lies. Pictures lend each other the buffers that are filed into.
			uint64_t filed = 0;
			if (look.Kept || !pictures) {
				ContentHash read;
				if (look.Kept)
					read.Add(eye.Content);
				else
					read.Add(FoliageLookContent(look))
						.Add(look.Fades ? 1 : 0)
						.Add(stock.Content)
						.Add(tables.Content);
				filed = read.Add(eye.Layout)
							.AddRows(std::span<const std::array<uint32_t, 4>>(eye.TableRows))
							.Value();
				if (eye.Filed == filed) continue;
			}
			eye.Filed = 0;
			due.emplace_back(index, filed);
			ready =
				ready &&
				Keep(
					state.Device,
					eye.Chunks,
					std::as_bytes(std::span(eye.ChunkRows)),
					READ,
					"foliage chunks near an eye",
					eye.ChunksVersion
				) &&
				Keep(
					state.Device,
					eye.Rooms,
					std::as_bytes(std::span(eye.BucketRows)),
					READ,
					"foliage room by level"
				) &&
				Keep(
					state.Device, eye.Calls, std::as_bytes(std::span(eye.TableRows)), READ, "foliage draws"
				) &&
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
			ready = ready &&
					Keep(
						state.Device,
						stock.Batches,
						std::as_bytes(std::span(stock.Rows)),
						READ | DRAWN,
						"foliage batches",
						stock.Content
					) &&
					Keep(
						state.Device,
						tables.Species,
						std::as_bytes(std::span(tables.SpeciesRows)),
						READ | DRAWN,
						"foliage species"
					);
		ready = ready && Send(state, command);
		if (ready && !due.empty()) {
			// Counts start each frame from what the rooms say, which the device copies itself.
			SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
			ready = copy != nullptr;
			for (size_t at = 0; ready && at < due.size(); ++at) {
				const Eye &eye = tables.Eyes[due[at].first];
				const SDL_GPUBufferLocation from{eye.Rooms.Held.Handle, 0}, to{eye.Buckets.Handle, 0};
				SDL_CopyGPUBufferToBuffer(
					copy, &from, &to, uint32_t(eye.BucketRows.size() * sizeof(eye.BucketRows[0])), true
				);
			}
			if (copy != nullptr) SDL_EndGPUCopyPass(copy);
		}
		for (const auto &[index, filed] : due) {
			Eye &eye = tables.Eyes[index];
			Count(RenderCounter::FoliagePlantsTested, eye.Candidates);
			ENGINE_DELTA("render.foliage.eye.cull");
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
											(Trodden && call.Sway.z > 0.0f) || TrailMoves(call, 1.0f) > 0.0f);
				}))
				MovedFrame = state.FrameCounter;
		}
		return true;
	}

	void FoliageDevice::ForgetSent() {
		const auto forget = [](Table &table) {
			table.Sent.clear();
			table.Version = 0;
		};
		for (const std::unique_ptr<Scene> &scene : Scenes) {
			forget(scene->Plants.Batches);
			scene->Trampled.Forget();
			scene->CrownKey = scene->CrownFrom = 0;
			scene->CrownTurns = std::max(scene->CrownTurns, 1u);
			forget(scene->Own.Species);
			forget(scene->Inner.Species);
			EachEye(*scene, [&](Eye &eye) {
				for (Table *const table : {&eye.Chunks, &eye.Rooms, &eye.Calls})
					forget(*table);
				eye.Filed = 0;
			});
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
			if (later && passed > 0.0f) {
				const float speed = glm::distance(feet, known->Feet) / passed;
				known->Shake = std::max(
					known->Shake,
					speed * passed > FOLIAGE_TREAD_JUMP ? 0.0f : std::min(speed / FOLIAGE_SHAKE_SPEED, 1.0f)
				);
			}
			trail.Moved = trail.Moved || known->Walks;
			known->Feet = feet;
			known->Reach = bender.Reach;
			known->Axis = FoliageVector(bender.Axis);
			known->Side = bender.Side;
			known->Tall = bender.Tall;
			known->Here = true;
		}
		const float rise = 1.0f - std::exp(-passed / FOLIAGE_TREAD_RISE);
		const float arrive = passed / FOLIAGE_TREAD_ARRIVE;
		std::vector<std::pair<float, const Tread *>> near;
		for (Tread &tread : trail.Treads) {
			const std::tuple before(tread.End, tread.Force, tread.Shake);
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
			if (!tread.Walks) tread.Shake = std::max(tread.Shake - passed / FOLIAGE_SHAKE_ENDS, 0.0f);
			trail.Moved = trail.Moved || before != std::tuple(tread.End, tread.Force, tread.Shake);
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
		Bent.Shakes = {};
		size_t count = 0;
		for (const auto &[away, tread] : near) {
			if (count == MAXIMUM_FOLIAGE_TREADS) break;
			const float force =
				tread->Force * std::clamp((furthest - away) / (FOLIAGE_TREAD_FADE * furthest), 0.0f, 1.0f);
			if (force <= 0.0f) continue;
			Bent.Treads[3 * count] = glm::vec4(tread->Feet, tread->Reach);
			Bent.Treads[3 * count + 1] = glm::vec4(tread->End, force);
			Bent.Treads[3 * count + 2] = glm::vec4(tread->Axis.x, tread->Axis.z, tread->Tall, tread->Side);
			Axes[count] = tread->Axis;
			Bent.Shakes[count / 4][int(count % 4)] = tread->Shake;
			++count;
		}
		Bent.Clock.w = float(count);
		std::erase_if(trail.Treads, [&](const Tread &tread) {
			return tread.Force <= 0.0f ||
				   glm::distance(tread.Feet, FoliageVector(eye)) > 2.0f * FOLIAGE_TREAD_REACH;
		});
		return trail.Moved;
	}

	void FoliageDevice::LayTreads(const core::Vector3 &up) {
		Bent.TrailTurn = {0.0f, 0.0f, 0.0f, 1.0f};
		scene::TrampleChart &chart = Now->TrampleGround;
		// A walk round a small ball turns it now and then, since the ways are read again for it.
		if (up == core::Vector3::YAxis || chart.Up.Dot(up) < TRAMPLE_CHART_TURNS)
			chart = scene::TrampleChart::Of(up);
		if (chart.Flat()) return;
		const glm::quat turn = glm::conjugate(scene::UprightOf(chart.Up).Rotation());
		Bent.TrailTurn = glm::vec4(turn.x, turn.y, turn.z, turn.w) * (turn.w < 0.0f ? -1.0f : 1.0f);
		for (size_t tread = 0; tread < size_t(Bent.Clock.w); ++tread) {
			for (const size_t row : {3 * tread, 3 * tread + 1})
				Bent.Treads[row] = glm::vec4(turn * glm::vec3(Bent.Treads[row]), Bent.Treads[row].w);
			const glm::vec3 axis = turn * Axes[tread];
			Bent.Treads[3 * tread + 2].x = axis.x;
			Bent.Treads[3 * tread + 2].y = axis.z;
		}
	}

	bool FoliageDevice::SendTrampled(
		RendererAccess::Impl &state, SDL_GPUCommandBuffer *command, const View &view, const core::Vector3 &eye
	) {
		Bent.Trail = glm::vec4(0.0f);
		Bent.TrailFrom = {0.0f, 0.0f, 0.0f, Now->Shaken};
		Moves.clear();
		static const scene::TrampleTrail NONE;
		const scene::TrampleTrail &trail = view.Trampled != nullptr ? *view.Trampled : NONE;
		const scene::TrampleChart &chart = Now->TrampleGround;
		const world::WorldPoint point = world::WorldPointOf(view.ParticleOrigin, eye);
		const std::array<double, 3> from = chart.Into(std::array{point.X, point.Y, point.Z});
		TrampleWindow &window = Now->Trampled;
		window.Follow(trail, from[0], from[2], chart);
		Trodden = Trodden || window.Filling();
		if (!window.Live()) return true;
		const std::span<const std::byte> bytes = window.Bytes();
		const SDL_GPUBuffer *const before = Now->Ways.Handle;
		if (!Reserve(state.Device, Now->Ways, bytes.size(), SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ))
			return false;
		if (Now->Ways.Handle != before) window.Forget();
		constexpr uint32_t PAGE = TrampleWindow::PAGE_BYTES;
		for (const uint32_t page : window.TakeChanged())
			Uploads.push_back(
				{Now->Ways.Handle,
				 page * PAGE,
				 bytes.data() + size_t(page) * PAGE,
				 PAGE,
				 false,
				 "foliage trails"}
			);
		const bool sent = Send(state, command);
		Uploads.clear();
		if (!sent) {
			window.Forget();
			return false;
		}
		// The window's cells are numbered from the world's zero, which a float cannot hold.
		const world::WorldPoint zero = world::WorldPointOf(view.ParticleOrigin, {});
		const std::array<double, 3> origin = chart.Into(std::array{zero.X, zero.Y, zero.Z});
		const auto wrapped = [&](size_t axis, double around) {
			return float(origin[axis] - around * std::floor(origin[axis] / around));
		};
		const core::Vector3 over = chart.Into(eye);
		constexpr double AROUND = TRAMPLE_CELL * double(TRAMPLE_TILE * TRAMPLE_TILES);
		Bent.Trail = {float(TrampleWindow::ClockOf(trail.Seconds)), over.X, over.Z, 1.0f};
		Bent.TrailFrom = {wrapped(0, AROUND), wrapped(1, TRAMPLE_HEIGHTS), wrapped(2, AROUND), Now->Shaken};
		return true;
	}

	float FoliageDevice::TrailMoves(const DrawCall &call, float seconds) const {
		const auto found = call.Trail > 0.0f ? Moves.find(call.Trail) : Moves.end();
		if (found == Moves.end()) return 0.0f;
		const auto [arrives, rises] = found->second;
		if (arrives) return call.Sway.z;
		// The steepest of `scene::TrampleLeft`, for a plant that rises before the others.
		constexpr float STEEPEST = 1.5f / (0.75f * (1.0f - scene::TRAMPLE_STANDS));
		return rises ? call.Sway.z * std::min(STEEPEST * seconds / call.Trail, 1.0f) : 0.0f;
	}

	void FoliageDevice::Prepare(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		const View &view,
		const FoliageFrame &frame
	) {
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
		// A wind after a calm begins where its speed has the gusts.
		const bool blows = Now->Blew > 0.0f && Bent.Wind.w > 0.0f;
		Now->GustsGone = blows ? CarryGusts(Now->GustsGone, Bent.Clock.x, Now->Blew, Bent.Wind.w) : 0.0;
		Now->ShakeGone = blows ? CarryShake(Now->ShakeGone, Bent.Clock.x, Now->Blew, Bent.Wind.w) : 0.0;
		Now->Shaken = float(double(Bent.Clock.x) * ShakePace(Bent.Wind.w) + Now->ShakeGone);
		Now->Blew = Bent.Wind.w;
		Bent.Wind.y = float(Now->GustsGone);
		for (Tables *tables : {&Now->Own, &Now->Inner})
			for (Eye &eye : tables->Eyes) {
				eye.Draws.clear();
				eye.Candidates = 0;
			}
		if (Now->Own.Eyes.size() < frame.Looks.size()) Now->Own.Eyes.resize(frame.Looks.size());
		HoldFields(view, world, name, eye);
		if (!SendArrivals(state, command)) return;
		ListBatches(view);
		ReadLadders(state, view, Now->Own);
		LayTreads(frame.Up);
		// Without room for them the plants stand as if nobody had been there.
		if (SendTrampled(state, command, view, eye) && Bent.Trail.w > 0.0f)
			for (const Ladder &ladder : Now->Own.Ladders)
				if (const float asked = ladder.Look.TrailSeconds; ladder.Row.Wind.z > 0.0f && asked > 0.0f)
					if (const auto [made, fresh] = Moves.try_emplace(asked); fresh)
						made->second = TrampleMoves(*view.Trampled, asked);
		Last.Fields = uint32_t(view.Foliage.size());
		Last.Batches = Now->Plants.Batched;
		Last.ResidentPlants = ArenaRoom.Used();
		(void)Finish(state, command, view, frame.Looks, Now->Own, false);
		for (size_t index = 0; index < frame.Looks.size(); ++index) {
			const Eye &own = Now->Own.Eyes[index];
			Last.Candidates[index] = own.Candidates;
			Last.Draws[index] = own.Draws.empty() ? 0 : own.Drawn;
		}
	}

	bool FoliageDevice::SendArrivals(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command) {
		if (Arriving.empty()) return true;
		ENGINE_PROFILE_CAT("foliage arrivals", core::ProfileCategory::Render);
		const uint64_t bytes = uint64_t(ArenaRoom.End()) * scene::FOLIAGE_INSTANCE_BYTES;
		if (Arena.Bytes < bytes) {
			const Buffer old = std::exchange(Arena, Buffer{});
			if (!Reserve(
					state.Device,
					Arena,
					bytes,
					SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ | SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ
				)) {
				Arena = old;
				return false;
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
				 false,
				 "foliage plants"}
			);
		}
		if (!Send(state, command)) return false;
		Uploads.clear();
		for (size_t run = 0; run < taken; ++run)
			Arriving[run]->Waiting.reset();
		for (auto &[key, held] : Fields) {
			if (held.Waits == 0) continue;
			const auto waits = uint32_t(std::ranges::count_if(held.Runs, [](const Run *run) {
				return run != nullptr && run->Waiting != nullptr;
			}));
			if (std::exchange(held.Waits, waits) == waits) continue;
			held.Version = ++Versions;
			if (waits == 0) DropOld(held);
		}
		Arriving.erase(Arriving.begin(), Arriving.begin() + std::ptrdiff_t(taken));
		Count(RenderCounter::FoliagePlantsUploaded, sent);
		// arch-waiver delta-name: a run of plants is sent once, when it arrives
		ENGINE_DELTA_ROWS("render.foliage.plants.upload", sent, sent);
		return true;
	}

	void FoliageDevice::TurnTo(SDL_GPUDevice *device, uint64_t whose, size_t count) {
		Scene &scene = *Now;
		std::vector<Eye> &eyes = scene.Inner.Eyes;
		const auto files = [](Eye &eye) { return std::array{&eye.Buckets, &eye.Visible, &eye.Arguments}; };
		if (scene.InnerOf != whose) {
			if (scene.Files.size() < eyes.size()) scene.Files.resize(eyes.size());
			for (size_t index = 0; index < eyes.size(); ++index)
				for (size_t which = 0; which < 3; ++which) {
					Buffer &file = scene.Files[index][which];
					if (file.Handle != nullptr) gpu::ReleaseBuffer(device, file.Handle);
					file = std::exchange(*files(eyes[index])[which], {});
				}
			// The place `whose` had goes to those that leave.
			auto place = std::ranges::find(scene.Others, whose, &Parked::Whose);
			if (place == scene.Others.end()) place = scene.Others.emplace(place);
			std::swap(place->Eyes, eyes);
			place->Whose = std::exchange(scene.InnerOf, whose);
			place->Seen = Serial;
			std::erase_if(scene.Others, [&](Parked &parked) {
				if (parked.Seen + FOLIAGE_KEPT_FRAMES >= Serial) return false;
				for (Eye &eye : parked.Eyes)
					for (const Table *const table : {&eye.Chunks, &eye.Rooms, &eye.Calls})
						if (table->Held.Handle != nullptr) gpu::ReleaseBuffer(device, table->Held.Handle);
				return true;
			});
		}
		if (eyes.size() < count) eyes.resize(count);
		for (size_t index = 0; index < std::min(eyes.size(), scene.Files.size()); ++index)
			for (size_t which = 0; which < 3; ++which)
				if (Buffer &held = *files(eyes[index])[which]; held.Handle == nullptr)
					held = std::exchange(scene.Files[index][which], {});
	}

	void FoliageDevice::PreparePictures(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		const View &view,
		uint64_t whose,
		std::span<const FoliageLook> looks
	) {
		ENGINE_PROFILE_CAT("prepare foliage pictures", core::ProfileCategory::Render);
		if (Now == nullptr) return;
		TurnTo(state.Device, whose, looks.size());
		Tables &tables = Now->Inner;
		for (Eye &eye : tables.Eyes) {
			eye.Draws.clear();
			eye.Candidates = 0;
		}
		if (looks.empty() || !Ready || Picture == nullptr || Now->Listed != Serial) return;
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
			Now->Plants.Batches.Held.Handle,
			tables.Species.Held.Handle,
			Arena.Handle,
			state.Meshes.Attributes(),
			// Nobody reads it without a trail.
			Now->Ways.Handle != nullptr ? Now->Ways.Handle : Arena.Handle
		};
		SDL_BindGPUVertexStorageBuffers(pass, 0, storage, uint32_t(std::size(storage)) - (impostors ? 1 : 0));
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
					glm::vec4(atlas->Box.Half, atlas->Thin)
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
			// An impostor is a picture, with no triangles to show in a wireframe view.
			const TargetPipeline &solid = camera	  ? (impostors ? ImpostorSurface : Surface)
										  : impostors ? ImpostorShadow
													  : Shadow;
			const bool lines = state.WireframeMode && camera && !impostors;
			state.Graphics.Bind(pass, lines ? state.Graphics.Lines(solid) : solid, formats);
			BindPlants(
				state,
				command,
				pass,
				Now->Own,
				eye,
				clip,
				camera ? PassAnchor::OfScene(viewProjection) : PassAnchor(),
				impostors,
				which == FoliageEye::SunMiddle || which == FoliageEye::SunOuter || which == FoliageEye::SunFar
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
		const bool trodden = Bent.Clock.w != motion.Before.Clock.w || Bent.Treads != motion.Before.Treads ||
							 Bent.Shakes != motion.Before.Shakes ||
							 std::ranges::any_of(Bent.Shakes, [](const glm::vec4 &shakes) {
								 return shakes != glm::vec4(0.0f);
							 });
		const auto moves = [&](const DrawCall &call) {
			if (call.Hidden) return false;
			const float blown = changed
									? speed * (call.Sway.x + call.Sway.y)
									: seconds * (FOLIAGE_LEAN_RATE * speed * call.Sway.x +
												 FOLIAGE_SHAKE_RATE * std::min(speed, 2.0f) * call.Sway.y);
			const float reach = blown + (trodden ? call.Sway.z : TrailMoves(call, seconds));
			return reach * motion.Focal > FOLIAGE_LEAST_MOTION * std::max(call.Nearest, 0.01f);
		};
		if (std::ranges::none_of(eye.Draws, moves)) return 0;
		if (!std::exchange(MotionTried, true)) {
			SDL_GPUShader *const vertex =
				state.LoadShader("foliage-velocity.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 2, 6);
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
				state.LoadShader("foliage-impostor-velocity.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 3, 1);
			if (farVertex != nullptr && farFragment != nullptr) {
				SDL_GPUColorTargetDescription colour{};
				colour.format = SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT;
				SDL_GPUGraphicsPipelineCreateInfo info = FoliagePipeline(farVertex, farFragment);
				info.vertex_input_state = {};
				SceneDepth::PullNearer(info.rasterizer_state);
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
			FoliageMotionUniforms before{
				motion.Current,
				motion.Previous,
				motion.Before,
				PassAnchor::OfMatrix(motion.Current),
				PassAnchor::OfMatrix(motion.Previous)
			};
			// The first trail of a world has no clock of the frame before.
			if (before.Before.Trail.w <= 0.0f) before.Before.Trail = Bent.Trail;
			if (const glm::vec4 then = before.Before.TrailTurn; then != Bent.TrailTurn) {
				// Both frames are bent in this one's.
				const glm::vec4 &now = Bent.TrailTurn;
				const glm::quat turn = glm::quat(now.w, now.x, now.y, now.z) *
									   glm::conjugate(glm::quat(then.w, then.x, then.y, then.z));
				for (size_t tread = 0; tread < MAXIMUM_FOLIAGE_TREADS; ++tread) {
					glm::vec4 *const rows = &before.Before.Treads[3 * tread];
					for (const size_t row : {0, 1})
						rows[row] = glm::vec4(turn * glm::vec3(rows[row]), rows[row].w);
					const glm::vec3 axis = turn * glm::vec3(rows[2].x, 0.0f, rows[2].y);
					rows[2] = {axis.x, axis.z, rows[2].z, rows[2].w};
				}
			}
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
		// So does the shade under them, whose turn comes with the frames that are drawn.
		if (state.Foliage->CrownsOwed())
			return scene::NonzeroSignature(scene::MixSignature(state.FrameCounter, 1));
		return state.Foliage->Moving(state.FrameCounter) ? std::bit_cast<uint64_t>(seconds) | 1 : 0;
	}

	std::optional<core::AABB>
	FoliageCasterBounds(std::span<const FoliageFieldView> fields, const core::Vector3 &eye, float reach) {
		std::optional<core::AABB> bounds;
		const glm::vec3 low = FoliageVector(eye) - reach, high = FoliageVector(eye) + reach;
		for (const FoliageFieldView &field : fields) {
			if (!field.Casts || field.Batches.empty()) continue;
			const glm::vec3 from = glm::max(FoliageVector(field.Bounds.Minimum), low);
			const glm::vec3 to = glm::min(FoliageVector(field.Bounds.Maximum), high);
			if (from.x > to.x || from.y > to.y || from.z > to.z) continue;
			const core::AABB box({from.x, from.y, from.z}, {to.x, to.y, to.z});
			bounds = bounds ? bounds->Union(box) : box;
		}
		return bounds;
	}
}
