#include "TerrainDevice.hpp"

#include "ContentHash.hpp"
#include "SceneDepth.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "foliage/FoliageDevice.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/Clock.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/parallel/Process.hpp>
#include <engine/render/View.hpp>
#include <engine/scene/terrain/RoundGround.hpp>

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/matrix.hpp>
#include <glm/vector_relational.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <iterator>
#include <limits>
#include <tuple>
#include <utility>

namespace engine::render {
	namespace {
		// `TerrainColours` of `terrain-cover.glsl` with TERRAIN_TURF_WITHIN.
		struct TerrainTurfedUniforms {
			TerrainColoursUniforms Colours;
			TerrainTurfUniforms Turf;
		};
		// `TerrainRules` of `terrain-weights.glsl` with TERRAIN_WOODS_WITHIN.
		struct TerrainWoodedUniforms {
			TerrainRulesUniforms Rules;
			TerrainPictureWoods Woods;
		};
		// SDL shows a shader no more of one block than this on Vulkan.
		static_assert(sizeof(TerrainTurfedUniforms) <= 4096 && sizeof(TerrainWoodedUniforms) <= 4096);

		// `Maps` of `terrain-layer.frag`.
		struct TerrainMapsUniforms {
			glm::vec4 Has{0.0f}, Channel{0.0f}, Plain{0.0f};
		};

		// `GROUND_WRAP` of `engine-ground.glsl`.
		constexpr double TERRAIN_MAP_WRAP = 65.0;
		// `GROUND_WIDER` to the power of `GROUND_SIZES`.
		constexpr double TERRAIN_MAP_WRAPS = 32768.0;
		// The noise at the layers' edges repeats after this many metres.
		constexpr double TERRAIN_WRAP = 65536.0;
		// Frames a ground nobody shows is kept.
		constexpr uint64_t TERRAIN_KEPT_FRAMES = 180;
		constexpr SDL_GPUVertexBufferDescription TERRAIN_BUFFERS[] = {
			{0, sizeof(scene::TerrainVertex), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0},
			{1, sizeof(glm::vec4), SDL_GPU_VERTEXINPUTRATE_INSTANCE, 0},
		};
		// The material and the level ride in the fourth value of the place.
		static_assert(offsetof(scene::TerrainVertex, Above) == offsetof(scene::TerrainVertex, Material) + 1);
		static_assert(std::endian::native == std::endian::little);
		// The same with rows of `TurfRow`.
		constexpr SDL_GPUVertexBufferDescription TURF_BUFFERS[] = {
			TERRAIN_BUFFERS[0],
			{1, 2 * sizeof(glm::vec4), SDL_GPU_VERTEXINPUTRATE_INSTANCE, 0},
		};
		constexpr SDL_GPUVertexAttribute TERRAIN_ATTRIBUTES[] = {
			{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_SHORT4, offsetof(scene::TerrainVertex, Position)},
			{1, 0, SDL_GPU_VERTEXELEMENTFORMAT_SHORT4, offsetof(scene::TerrainVertex, Parent)},
			{2, 0, SDL_GPU_VERTEXELEMENTFORMAT_SHORT4_NORM, offsetof(scene::TerrainVertex, Normal)},
			{3, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 0},
			// Of a slice of far grass alone.
			{4, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, sizeof(glm::vec4)},
		};
		constexpr uint32_t TERRAIN_GROUND_ATTRIBUTES = 4;

		glm::vec3 TerrainVector(const core::Vector3 &v) {
			return {v.X, v.Y, v.Z};
		}

		float Wrapped(double value, double round) {
			const double part = std::fmod(value, round);
			return float(part < 0.0 ? part + round : part);
		}

		SDL_GPUTexture *
		MakeTerrainArray(SDL_GPUDevice *device, SDL_GPUTextureFormat format, uint32_t side, uint32_t slices) {
			SDL_GPUTextureCreateInfo info{};
			info.type = SDL_GPU_TEXTURETYPE_2D_ARRAY;
			info.format = format;
			info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
			info.width = info.height = side;
			info.layer_count_or_depth = slices;
			info.num_levels = uint32_t(std::bit_width(side));
			info.sample_count = SDL_GPU_SAMPLECOUNT_1;
			SDL_GPUTexture *const made = gpu::CreateTexture(device, &info);
			if (made == nullptr)
				ENGINE_WARN("terrain: no texture of {}x{}x{}: {}", side, side, slices, SDL_GetError());
			return made;
		}

		// An even count of indices, because a copy to a buffer starts and ends at whole words.
		TerrainBlocks::Room RoomOf(const TerrainChunks::Chunk &chunk) {
			return {chunk.Vertices, (chunk.Indices + chunk.ParentIndices + 1) & ~1u};
		}

		// Whether there is ground anywhere, or some on its way. Where there is none, such as in a
		// world whose terrain only was made smooth, nothing is made to draw it with.
		bool HasAny(const scene::TerrainSnapshot &ground) {
			return ground.Height != nullptr || ground.Isles != nullptr || ground.Round != nullptr ||
				   ground.Awaited != nullptr || ground.Growing || !ground.Volume->Empty();
		}

		// The world whose ground a view shows.
		std::pair<uint64_t, core::Name> TerrainWorldOf(const View &view) {
			if (view.ParticleWorldName.IsValid()) return {view.ParticleWorld, view.ParticleWorldName};
			return {view.World, view.WorldName};
		}
	}

	// --- Buffers --------------------------------------------------------------

	bool TerrainDevice::Reserve(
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
			ENGINE_WARN("terrain: no buffer of {} bytes: {}", info.size, SDL_GetError());
			return false;
		}
		if (buffer.Handle != nullptr) gpu::ReleaseBuffer(device, buffer.Handle);
		buffer = {made, info.size};
		return true;
	}

	bool TerrainDevice::OpenBlock(SDL_GPUDevice *device, size_t block) {
		if (Blocks.size() <= block) Blocks.resize(block + 1);
		Block &out = Blocks[block];
		if (out.Vertices != nullptr && out.Indices != nullptr) return true;
		const TerrainBlocks::Room size = Rooms.SizeOf(block);
		const auto make = [&](SDL_GPUBuffer *&buffer, SDL_GPUBufferUsageFlags usage, uint32_t bytes) {
			if (buffer != nullptr) return true;
			SDL_GPUBufferCreateInfo info{};
			info.usage = usage;
			info.size = bytes;
			buffer = gpu::CreateBuffer(device, &info);
			if (buffer == nullptr) ENGINE_WARN("terrain: no block of {} bytes: {}", bytes, SDL_GetError());
			return buffer != nullptr;
		};
		return make(
				   out.Vertices,
				   SDL_GPU_BUFFERUSAGE_VERTEX,
				   size.Vertices * uint32_t(sizeof(scene::TerrainVertex))
			   ) &&
			   make(out.Indices, SDL_GPU_BUFFERUSAGE_INDEX, size.Indices * uint32_t(sizeof(uint16_t)));
	}

	void TerrainDevice::CloseBlocks(SDL_GPUDevice *device, bool all) {
		for (const uint32_t index : Rooms.CloseEmpty(all)) {
			if (index >= Blocks.size()) continue;
			for (SDL_GPUBuffer **const buffer : {&Blocks[index].Vertices, &Blocks[index].Indices})
				if (*buffer != nullptr) gpu::ReleaseBuffer(device, std::exchange(*buffer, nullptr));
		}
	}

	bool TerrainDevice::Send(
		SDL_GPUDevice *device,
		SDL_GPUCommandBuffer *command,
		std::span<const std::pair<Buffer *, std::span<const std::byte>>> uploads
	) {
		uint64_t total = 0;
		for (const auto &[to, bytes] : uploads)
			total += bytes.size();
		if (total == 0) return true;
		if (total > UINT32_MAX) return false;
		if (Staging == nullptr || StagingBytes < total) {
			if (Staging != nullptr) gpu::ReleaseTransferBuffer(device, Staging);
			SDL_GPUTransferBufferCreateInfo info{};
			info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
			info.size = uint32_t(total);
			Staging = gpu::CreateTransferBuffer(device, &info);
			StagingBytes = Staging != nullptr ? info.size : 0;
		}
		auto *const mapped = Staging != nullptr
								 ? static_cast<std::byte *>(SDL_MapGPUTransferBuffer(device, Staging, true))
								 : nullptr;
		if (mapped == nullptr) return false;
		size_t at = 0;
		for (const auto &[to, bytes] : uploads) {
			std::memcpy(mapped + at, bytes.data(), bytes.size());
			at += bytes.size();
		}
		SDL_UnmapGPUTransferBuffer(device, Staging);
		SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
		if (copy == nullptr) return false;
		at = 0;
		for (const auto &[to, bytes] : uploads) {
			if (bytes.empty()) continue;
			const SDL_GPUTransferBufferLocation from{Staging, uint32_t(at)};
			const SDL_GPUBufferRegion region{to->Handle, 0, uint32_t(bytes.size())};
			gpu::UploadBuffer(copy, &from, &region, true, "terrain");
			at += bytes.size();
		}
		SDL_EndGPUCopyPass(copy);
		return true;
	}

	// --- Pipelines ------------------------------------------------------------

	TerrainBuild::TerrainBuild(const RendererAccess::Impl &state)
		: Build(state.Device, state.Binary, "the ground's ") {
		// Ground is drawn without what only an optional one is for.
		const auto shader = [&](const char *name,
								ShaderStage stage,
								uint32_t samplers,
								uint32_t blocks,
								uint32_t buffers = 0,
								bool optional = true) {
			return Build.AddProgram(
				ShaderBuild::BuiltIn(
					name,
					stage,
					{.Samplers = samplers, .StorageBuffers = buffers, .Uniforms = blocks},
					optional
				)
			);
		};
		const size_t vertex = shader("terrain.vert", ShaderStage::Vertex, 0, 1, 0, false);
		const size_t fragment = shader("terrain.frag", ShaderStage::Fragment, 4, 3, 2, false);
		const size_t turfVertex = shader("terrain-turf.vert", ShaderStage::Vertex, 0, 1);
		const size_t turfFragment = shader("terrain-turf.frag", ShaderStage::Fragment, 4, 3, 2);
		const size_t turfDepthFragment = shader("terrain-turf-depth.frag", ShaderStage::Fragment, 4, 3, 2);
		const size_t woodedFragment = shader("terrain-wooded.frag", ShaderStage::Fragment, 5, 4, 2);
		const size_t woodsVertex = shader("terrain-woods.vert", ShaderStage::Vertex, 2, 3);
		const size_t woodsFragment = shader("terrain-woods.frag", ShaderStage::Fragment, 5, 3, 2);
		const size_t shadowVertex = shader("terrain-shadow.vert", ShaderStage::Vertex, 0, 1, 0, false);
		const size_t shadowFragment = shader("terrain-shadow.frag", ShaderStage::Fragment, 0, 0, 0, false);
		const size_t pictureFragment = shader("terrain-forward.frag", ShaderStage::Fragment, 7, 4, 2);
		const size_t pictureTurfFragment =
			shader("terrain-turf-forward.frag", ShaderStage::Fragment, 7, 4, 2);
		const size_t woodedPictureFragment =
			shader("terrain-wooded-forward.frag", ShaderStage::Fragment, 8, 4, 2);
		const size_t woodsPictureFragment =
			shader("terrain-woods-forward.frag", ShaderStage::Fragment, 8, 4, 2);
		const size_t maskFragment = shader("terrain-mask.frag", ShaderStage::Fragment, 0, 1);
		const size_t whole = shader("overlay.vert", ShaderStage::Vertex, 0, 0);
		const size_t layerFragment =
			shader("terrain-layer.frag", ShaderStage::Fragment, TERRAIN_LAYER_MAPS, 1);
		const size_t reliefFragment = shader("terrain-relief.frag", ShaderStage::Fragment, 1, 1);

		SDL_GPUGraphicsPipelineCreateInfo info{};
		info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
		TerrainDevice::DescribeVertices(info);
		info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_BACK;
		info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
		info.rasterizer_state.enable_depth_clip = true;
		info.depth_stencil_state.enable_depth_test = true;
		info.depth_stencil_state.enable_depth_write = true;
		info.depth_stencil_state.compare_op = SceneDepth::NEARER;
		info.target_info.has_depth_stencil_target = true;
		info.target_info.color_target_descriptions = state.VariantGBufferTargets.data();
		info.target_info.num_color_targets = Uint32(state.VariantGBufferTargets.size());
		info.target_info.depth_stencil_format = state.DepthFormat;
		Build.AddPipeline(Made.Surface, info, vertex, fragment);

		// A recipe's depth without its colours, and its colours where that depth is still the nearest.
		const auto depthOf =
			[&](TargetPipeline &slot, SDL_GPUGraphicsPipelineCreateInfo recipe, size_t before, size_t after) {
				const std::span written(
					recipe.target_info.color_target_descriptions, recipe.target_info.num_color_targets
				);
				std::vector<SDL_GPUColorTargetDescription> unwritten(written.begin(), written.end());
				for (SDL_GPUColorTargetDescription &target : unwritten) {
					target.blend_state = {};
					target.blend_state.enable_color_write_mask = true;
				}
				recipe.target_info.color_target_descriptions = unwritten.data();
				Build.AddPipeline(slot, recipe, before, after);
			};
		const auto seenOf =
			[&](TargetPipeline &slot, SDL_GPUGraphicsPipelineCreateInfo recipe, size_t before, size_t after) {
				recipe.depth_stencil_state.enable_depth_write = false;
				recipe.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_EQUAL;
				Build.AddPipeline(slot, recipe, before, after);
			};
		depthOf(Made.SurfaceDepth, info, vertex, shadowFragment);
		seenOf(Made.SurfaceSeen, info, vertex, fragment);
		// Chunks with a slice each, for far grass and for crowns.
		SDL_GPUGraphicsPipelineCreateInfo sliced = info;
		sliced.vertex_input_state.vertex_buffer_descriptions = TURF_BUFFERS;
		sliced.vertex_input_state.num_vertex_attributes = uint32_t(std::size(TERRAIN_ATTRIBUTES));
		depthOf(Made.TurfDepth, sliced, turfVertex, turfDepthFragment);
		seenOf(Made.TurfSeen, sliced, turfVertex, turfFragment);
		Build.AddPipeline(Made.WoodedSurface, info, vertex, woodedFragment);
		seenOf(Made.WoodedSeen, info, vertex, woodedFragment);
		Build.AddPipeline(Made.WoodsSurface, sliced, woodsVertex, woodsFragment);

		SDL_GPUGraphicsPipelineCreateInfo shadow = info;
		// A caster nearer the sun than the map still lands in it, as a part does.
		shadow.rasterizer_state.enable_depth_clip = false;
		shadow.depth_stencil_state.compare_op = OwnDepth::NEARER;
		shadow.target_info.color_target_descriptions = nullptr;
		shadow.target_info.num_color_targets = 0;
		shadow.target_info.depth_stencil_format = state.ShadowFormat;
		Build.AddPipeline(Made.Shadow, shadow, shadowVertex, shadowFragment);

		SDL_GPUColorTargetDescription light{};
		light.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
		SDL_GPUGraphicsPipelineCreateInfo picture = info;
		// A mirror turns the winding round.
		picture.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
		picture.target_info.color_target_descriptions = &light;
		picture.target_info.num_color_targets = 1;
		Build.AddPipeline(Made.Picture, picture, vertex, pictureFragment);
		SDL_GPUGraphicsPipelineCreateInfo slicedPicture = picture;
		slicedPicture.vertex_input_state = sliced.vertex_input_state;
		depthOf(Made.PictureDepth, picture, vertex, shadowFragment);
		seenOf(Made.PictureSeen, picture, vertex, pictureFragment);
		depthOf(Made.PictureTurfDepth, slicedPicture, turfVertex, turfDepthFragment);
		seenOf(Made.PictureTurfSeen, slicedPicture, turfVertex, pictureTurfFragment);
		seenOf(Made.WoodedPictureSeen, picture, vertex, woodedPictureFragment);
		Build.AddPipeline(Made.WoodsPicture, slicedPicture, woodsVertex, woodsPictureFragment);

		// As `InstanceMask` draws rows: over the depth the ground itself wrote.
		SDL_GPUColorTargetDescription marked{};
		marked.format = SDL_GPU_TEXTUREFORMAT_R8_UNORM;
		SDL_GPUGraphicsPipelineCreateInfo mask = info;
		mask.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
		SceneDepth::PullNearer(mask.rasterizer_state);
		mask.depth_stencil_state.enable_depth_write = false;
		mask.depth_stencil_state.compare_op = SceneDepth::NEARER_OR_SAME;
		mask.target_info.color_target_descriptions = &marked;
		mask.target_info.num_color_targets = 1;
		Build.AddPipeline(Made.Mask, mask, shadowVertex, maskFragment);
		// An installed document's own precisions, as its first frame would ask for them.
		state.AddTwins(Build);

		// These draw into the ground's own arrays, whatever a document says.
		std::array<SDL_GPUColorTargetDescription, 2> baked{};
		baked[0].format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB;
		baked[1].format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
		SDL_GPUGraphicsPipelineCreateInfo layer{};
		layer.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
		layer.target_info.color_target_descriptions = baked.data();
		layer.target_info.num_color_targets = uint32_t(baked.size());
		Build.AddPipeline(Made.Layer, layer, whole, layerFragment);
		// The same shader puts a numeric picture into an array of two channels.
		SDL_GPUColorTargetDescription scattered{};
		scattered.format = SDL_GPU_TEXTUREFORMAT_R8G8_UNORM;
		layer.target_info.color_target_descriptions = &scattered;
		layer.target_info.num_color_targets = 1;
		Build.AddPipeline(Made.Scatter, layer, whole, layerFragment);
		layer.target_info.color_target_descriptions = &baked[1];
		Build.AddPipeline(Made.Relief, layer, whole, reliefFragment);
	}

	bool TerrainDevice::Load(RendererAccess::Impl &state) {
		if (Tried) return Ready;
		if (Making == nullptr) {
			Making = std::make_shared<TerrainBuild>(state);
			const std::shared_ptr<ShaderBuild> build(Making, &Making->Build);
			if (state.MakesBehind())
				ShaderBuild::RunBehind(state.Ahead->Tasks(), build);
			else
				ShaderBuild::RunAll(std::array{build.get()});
		}
		if (!Making->Build.Tried()) {
			// What nobody asked for yet makes room for it.
			state.HoldAhead();
			return false;
		}
		Tried = true;
		const std::shared_ptr<TerrainBuild> made = std::exchange(Making, nullptr);
		if (!made->Build.Take(state.Graphics)) {
			ENGINE_WARN("terrain: its shaders were refused, so no smooth ground is drawn");
			return false;
		}
		static_cast<TerrainPipelines &>(*this) = made->Made;
		if (WoodedSurface == nullptr || WoodsSurface == nullptr)
			ENGINE_WARN("terrain: woods end where their last tree stands");
		// Grass needs all of them, or its slices would leave holes.
		Turfs =
			SurfaceDepth != nullptr && SurfaceSeen != nullptr && TurfDepth != nullptr && TurfSeen != nullptr;
		if (!Turfs) ENGINE_WARN("terrain: far grass is only the colour of its layer");
		if (Picture == nullptr) ENGINE_WARN("terrain: mirrors and doorways show no ground");
		PictureTurfs = Turfs && PictureDepth != nullptr && PictureSeen != nullptr &&
					   PictureTurfDepth != nullptr && PictureTurfSeen != nullptr;
		if (Turfs && !PictureTurfs) ENGINE_WARN("terrain: mirrors and doorways show no far grass");
		PictureWoods = PictureDepth != nullptr && PictureSeen != nullptr && WoodedPictureSeen != nullptr &&
					   WoodsPicture != nullptr;
		if (!PictureWoods && WoodsSurface != nullptr)
			ENGINE_WARN("terrain: mirrors and doorways show no woods from afar");
		if (Mask == nullptr) ENGINE_WARN("terrain: what asks for the ground by tag or name misses it");
		if (Layer == nullptr || Relief == nullptr)
			ENGINE_WARN("terrain: layers show their colour and no maps");

		SDL_GPUSamplerCreateInfo tiled{};
		tiled.min_filter = tiled.mag_filter = SDL_GPU_FILTER_LINEAR;
		tiled.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
		tiled.address_mode_u = tiled.address_mode_v = tiled.address_mode_w =
			SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
		tiled.max_lod = 1000.0f;
		tiled.enable_anisotropy = true;
		tiled.max_anisotropy = 8.0f;
		Tiled = SDL_CreateGPUSampler(state.Device, &tiled);
		SDL_GPUSamplerCreateInfo smooth{};
		smooth.min_filter = smooth.mag_filter = SDL_GPU_FILTER_LINEAR;
		smooth.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
		smooth.address_mode_u = smooth.address_mode_v = smooth.address_mode_w =
			SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
		smooth.max_lod = 1000.0f;
		Smooth = SDL_CreateGPUSampler(state.Device, &smooth);
		Blank = MakeTerrainArray(state.Device, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, 1, 1);

		Ready = Surface != nullptr && Shadow != nullptr && Tiled != nullptr && Smooth != nullptr &&
				Blank != nullptr;
		if (!Ready) ENGINE_WARN("terrain: a pipeline was refused: {}", SDL_GetError());
		return Ready;
	}

	// --- The ground a world has -----------------------------------------------

	TerrainDevice::Held &TerrainDevice::HoldOf(const View &view, uint32_t slot) {
		const auto [world, name] = TerrainWorldOf(view);
		const uint64_t key = scene::TerrainMix(scene::TerrainMix(world, name.Id()), slot);
		std::unique_ptr<Held> &held = Grounds[key];
		if (held == nullptr) {
			held = std::make_unique<Held>(Pool);
			held->World = world;
			held->Name = name;
		}
		held->Seen = Serial;
		return *held;
	}

	void TerrainDevice::DropHeld(RendererAccess::Impl &state, Held &held) {
		if (Shown == &held) {
			Shown = nullptr;
			Inner = nullptr;
		}
		held.Chunks.Retire();
		const auto release = [&](Buffer &buffer) {
			if (buffer.Handle != nullptr)
				gpu::ReleaseBuffer(state.Device, std::exchange(buffer.Handle, nullptr));
		};
		release(held.List.Table);
		release(held.List.TurfTable);
		release(held.List.Turf.Arguments);
		release(held.List.Woods.Arguments);
		for (Calls &calls : held.List.Own)
			release(calls.Arguments);
		for (const std::unique_ptr<Pictured> &pictures : held.Pictures)
			DropPictured(state, *pictures);
		held.Pictures.clear();
	}

	void TerrainDevice::DropPictured(RendererAccess::Impl &state, Pictured &pictures) {
		for (Buffer *const buffer :
			 {&pictures.Drawn.Arguments,
			  &pictures.Turf.Arguments,
			  &pictures.Woods.Arguments,
			  &pictures.TurfTable})
			if (buffer->Handle != nullptr)
				gpu::ReleaseBuffer(state.Device, std::exchange(buffer->Handle, nullptr));
	}

	void TerrainDevice::LetGo(RendererAccess::Impl &state, std::unique_ptr<Held> held) {
		DropHeld(state, *held);
		Ends.Start("end terrain", [held = std::move(held)]() mutable { held.reset(); });
	}

	void TerrainDevice::TendChunks(RendererAccess::Impl &state) {
		Pool.Tend();
		const std::vector<TerrainChunks::Chunk> dropped = Pool.TakeDropped();
		for (const TerrainChunks::Chunk &chunk : dropped)
			Rooms.Give({chunk.Block, chunk.FirstVertex, chunk.FirstIndex}, RoomOf(chunk));
		const bool none = Pool.Empty();
		if (none || !dropped.empty()) CloseBlocks(state.Device, none);
	}

	void TerrainDevice::SendChunks(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command, Held &held) {
		ENGINE_PROFILE_CAT("send terrain chunks", core::ProfileCategory::Render);
		TendChunks(state);
		const std::span<TerrainChunks::Chunk *const> waiting = held.Chunks.Waiting();
		size_t taken = 0;
		uint64_t bytes = 0;
		bool full = false;
		for (; taken < waiting.size(); ++taken) {
			TerrainChunks::Chunk &chunk = *waiting[taken];
			const TerrainBlocks::Room room = RoomOf(chunk);
			const uint64_t more = uint64_t(room.Vertices) * sizeof(scene::TerrainVertex) +
								  uint64_t(room.Indices) * sizeof(uint16_t);
			if (taken != 0 && bytes + more > MAXIMUM_TERRAIN_UPLOAD) break;
			const std::optional<TerrainBlocks::Place> place = Rooms.Take(room);
			full = !place;
			if (full) break;
			if (!OpenBlock(state.Device, place->Block)) {
				Rooms.Give(*place, room);
				break;
			}
			chunk.Block = place->Block;
			chunk.FirstVertex = place->FirstVertex;
			chunk.FirstIndex = place->FirstIndex;
			bytes += more;
		}
		if (full && taken == 0 && !std::exchange(Full, true))
			ENGINE_WARN(
				"terrain: the ground needs more than {} vertices; it stays as it was",
				MAXIMUM_TERRAIN_VERTICES
			);
		if (taken == 0) return;
		ENGINE_DELTA_ROWS("render.terrain.chunks.upload", waiting.size(), taken);
		// They are asked for again in the next frame when this one cannot carry them.
		const auto giveBack = [&] {
			for (const TerrainChunks::Chunk *const chunk : waiting.first(taken))
				Rooms.Give({chunk->Block, chunk->FirstVertex, chunk->FirstIndex}, RoomOf(*chunk));
		};

		// One size for the whole burst: a new buffer each frame cost more than the copy.
		if (Burst == nullptr || BurstBytes < bytes) {
			if (Burst != nullptr) gpu::ReleaseTransferBuffer(state.Device, Burst);
			SDL_GPUTransferBufferCreateInfo info{};
			info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
			info.size = uint32_t(std::max<uint64_t>(bytes, MAXIMUM_TERRAIN_UPLOAD));
			Burst = gpu::CreateTransferBuffer(state.Device, &info);
			BurstBytes = Burst != nullptr ? info.size : 0;
		}
		BurstUsed = Serial;
		auto *const mapped =
			Burst != nullptr ? static_cast<std::byte *>(SDL_MapGPUTransferBuffer(state.Device, Burst, true))
							 : nullptr;
		if (mapped == nullptr) return giveBack();
		size_t at = 0;
		const auto put = [&](const auto &rows) {
			const size_t size = rows.size() * sizeof(rows[0]);
			std::memcpy(mapped + at, rows.data(), size);
			at += size;
		};
		for (size_t index = 0; index < taken; ++index)
			put(waiting[index]->Surface.Vertices), put(waiting[index]->Surface.Indices);
		SDL_UnmapGPUTransferBuffer(state.Device, Burst);
		SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
		if (copy == nullptr) return giveBack();
		at = 0;
		const auto send = [&](SDL_GPUBuffer *buffer, size_t stride, uint32_t first, uint32_t count) {
			const SDL_GPUTransferBufferLocation from{Burst, uint32_t(at)};
			const SDL_GPUBufferRegion to{buffer, uint32_t(first * stride), uint32_t(count * stride)};
			gpu::UploadBuffer(copy, &from, &to, false, "terrain");
			at += to.size;
		};
		for (const TerrainChunks::Chunk *const chunk : waiting.first(taken)) {
			const Block &block = Blocks[chunk->Block];
			send(block.Vertices, sizeof(scene::TerrainVertex), chunk->FirstVertex, chunk->Vertices);
			send(block.Indices, sizeof(uint16_t), chunk->FirstIndex, chunk->Indices + chunk->ParentIndices);
		}
		SDL_EndGPUCopyPass(copy);
		held.Chunks.Place(taken);
	}

	// --- Layers ---------------------------------------------------------------

	namespace {
		// What the bumps of `TerrainPatches` are over on a share of the ground: how they lie,
		// measured, at every tenth from none of it to all.
		float PatchesOver(float share) {
			constexpr std::array<float, 11> OVER{
				1.1f, 0.691f, 0.63f, 0.582f, 0.54f, 0.499f, 0.459f, 0.417f, 0.37f, 0.309f, -0.1f
			};
			const float at = std::clamp(share, 0.0f, 1.0f) * float(OVER.size() - 1);
			const size_t low = std::min(size_t(at), OVER.size() - 2);
			return std::lerp(OVER[low], OVER[low + 1], at - float(low));
		}
	}

	TerrainRulesUniforms TerrainRulesFor(
		std::span<const scene::TerrainLayer> layers,
		const std::array<double, 3> &anchor,
		const scene::RoundGround *round,
		uint32_t climates
	) {
		TerrainRulesUniforms rules;
		uint32_t count = 0;
		for (const scene::TerrainLayer &layer : layers) {
			const float grows = !layer.Grows ? 0.0f : layer.CrownSize > 0.0f ? 2.0f : 1.0f;
			// A layer far off has no bank to lie on, so one number is enough for both.
			const float from = layer.From > 0.0f ? layer.From : -layer.NearWater;
			rules.Rows[layer.Index] = {
				{layer.MinimumSlope, layer.MaximumSlope, layer.SlopeBlend, grows},
				{layer.MinimumHeight, layer.MaximumHeight, layer.HeightBlend, from},
				{layer.Cover,
				 PatchesOver(layer.Cover),
				 std::exp2(std::round(std::log2(std::max(layer.PatchSize, 1.0f)))),
				 layer.UnderTrees},
				{layer.MinimumTemperature,
				 layer.MaximumTemperature,
				 layer.TemperatureBlend,
				 layer.MinimumRock},
				{layer.MinimumMoisture, layer.MaximumMoisture, layer.MoistureBlend, layer.MaximumRock}
			};
			count = std::max(count, uint32_t(layer.Index) + 1);
		}
		rules.Anchor = {
			Wrapped(anchor[0], TERRAIN_WRAP), float(anchor[1]), Wrapped(anchor[2], TERRAIN_WRAP), float(count)
		};
		if (round != nullptr && !round->Bodies().empty()) {
			const scene::RoundGround::Body &body = round->Nearest(anchor);
			const scene::PlanetPlace up = round->UpAt(anchor);
			const double away = std::hypot(
				anchor[0] - body.Middle[0], anchor[1] - body.Middle[1], anchor[2] - body.Middle[2]
			);
			rules.Anchor.y = float(away - body.Radius);
			rules.Round = {float(up[0]), float(up[1]), float(up[2]), float(std::max(away, 1.0))};
			const std::span<const scene::RoundGround::Body> bodies = round->Bodies();
			for (int axis = 0; axis < 3; ++axis)
				rules.Place[axis] = Wrapped(anchor[size_t(axis)] - body.Middle[size_t(axis)], TERRAIN_WRAP);
			rules.Place.w = float(bodies.size());
			for (size_t index = 0, next = 1, painted = 0; index < bodies.size(); ++index) {
				const scene::RoundGround::Body &of = bodies[index];
				const size_t row = &of == &body ? 0 : next++;
				rules.Bodies[row] = {
					float(of.Middle[0] - anchor[0]),
					float(of.Middle[1] - anchor[1]),
					float(of.Middle[2] - anchor[2]),
					float(of.Radius)
				};
				const scene::TerrainPlanet &planet = of.Land->Planet();
				// The pictures are of those bodies that need one, in the same order.
				const float picture = scene::PlanetPictureSide(*of.Land) == 0 ? -2.0f : float(painted++);
				rules.Airs[row] = {
					planet.Temperature,
					planet.SeaLevel,
					climates != 0 || picture < 0.0f ? picture : -1.0f,
					float(PlanetClimates::SideFor(*of.Land, climates)) *
						(scene::PlanetPictureHasRelief(*of.Land) ? -0.5f : 0.5f)
				};
			}
		}
		return rules;
	}

	TerrainColoursUniforms TerrainColoursFor(
		std::span<const scene::TerrainLayer> layers,
		std::span<const scene::MaterialMaps> maps,
		const std::array<double, 3> &anchor,
		const scene::RoundGround *round
	) {
		TerrainColoursUniforms colours;
		if (layers.empty()) return colours;
		std::array<std::array<double, 3>, TERRAIN_NEAR_TILES> planes{};
		const bool tiled = round != nullptr && !round->Bodies().empty();
		if (tiled) {
			const std::array tiles = TerrainTilesRound(round->UpAt(anchor));
			const scene::PlanetPlace &middle = round->Nearest(anchor).Middle;
			for (size_t tile = 0; tile < tiles.size(); ++tile) {
				colours.Tiles[int(tile)] = tiles[tile].Index;
				for (size_t axis = 0; axis < 3; ++axis) {
					for (size_t of = 0; of < 3; ++of)
						planes[tile][axis] += (anchor[of] - middle[of]) * tiles[tile].Axes[axis][of];
					colours.TileMetres[tile][int(axis)] = Wrapped(planes[tile][axis], TERRAIN_WRAP);
				}
			}
		}
		for (size_t index = 0, held = 0; index < colours.Rows.size(); ++index) {
			while (held + 1 < layers.size() && layers[held + 1].Index <= index)
				++held;
			const scene::TerrainLayer &layer = layers[held];
			colours.Rows[index] = {layer.Colour.R, layer.Colour.G, layer.Colour.B, layer.Roughness};
			const double tile = layer.TileSize;
			colours.Places[index] = {
				Wrapped(anchor[0] / tile, TERRAIN_MAP_WRAP),
				Wrapped(anchor[1] / tile, TERRAIN_MAP_WRAP),
				Wrapped(anchor[2] / tile, TERRAIN_MAP_WRAP),
				layer.TileSize
			};
			for (int axis = 0; axis < 3; ++axis)
				colours.Wraps[index][axis] =
					Wrapped(std::floor(anchor[size_t(axis)] / tile / TERRAIN_MAP_WRAP), TERRAIN_MAP_WRAPS);
			colours.Wraps[index][3] = layer.CrownSize;
			for (size_t plane = 0; tiled && plane < planes.size(); ++plane)
				for (int axis = 0; axis < 3; ++axis) {
					const size_t row = plane * scene::MAXIMUM_TERRAIN_LAYERS + index;
					const double at = planes[plane][size_t(axis)] / tile;
					colours.TilePlaces[row][axis] = Wrapped(at, TERRAIN_MAP_WRAP);
					colours.TileWraps[row][axis] =
						Wrapped(std::floor(at / TERRAIN_MAP_WRAP), TERRAIN_MAP_WRAPS);
				}
			if (held >= maps.size()) continue;
			const scene::MaterialMaps &material = maps[held];
			colours.Dullness[index / 4][int(index % 4)] =
				1.0f - std::clamp(material.SpecularFactor, 0.0f, 1.0f);
			colours.Scatter[index] = {
				std::clamp(material.Scattering, 0.0f, 1.0f),
				std::clamp(material.Sparkle, 0.0f, 1.0f),
				std::clamp(material.SparkleGrains, 1.0f, 8192.0f),
				0.0f
			};
		}
		return colours;
	}

	TerrainTurfUniforms
	TerrainTurfFor(std::span<const scene::TerrainLayer> layers, float focalPixels, float begins) {
		TerrainTurfUniforms turf;
		turf.Eye.x = focalPixels;
		for (const scene::TerrainLayer &layer : layers)
			if (layer.TurfHeight > 0.0f && layer.From <= 0.0f) {
				const float from = layer.TurfFrom * begins;
				turf.Rows[layer.Index] = {layer.TurfHeight, from, layer.TurfSize, 0.0f};
				turf.Colours[layer.Index] = {
					layer.TurfColour.R, layer.TurfColour.G, layer.TurfColour.B, 0.0f
				};
				const bool first = turf.Eye.y <= 0.0f;
				turf.Eye.z = first ? from : std::min(turf.Eye.z, from);
				turf.Eye.w = first || turf.Eye.w == layer.TurfSize ? layer.TurfSize : 0.0f;
				turf.Eye.y = std::max(turf.Eye.y, layer.TurfHeight);
			}
		return turf;
	}

	bool TerrainMayHaveTurf(
		const TerrainTurfUniforms &turf,
		const TerrainRulesUniforms &rules,
		uint32_t painted,
		double low,
		double high
	) {
		// More than the heights of a vertex here and in the shader round apart.
		constexpr double SLACK = 0.1;
		for (size_t index = 0; index < turf.Rows.size(); ++index) {
			if (turf.Rows[index].x <= 0.0f) continue;
			// The first layer is under all the others, wherever it would grow.
			if (index == 0 || (painted >> index & 1) != 0) return true;
			const glm::vec4 &height = rules.Rows[index].Height;
			const double blend = std::max(height.z, 1e-3f) + SLACK;
			if (rules.Rows[index].Slope.w > 0.0f && high > height.x - blend && low < height.y + blend)
				return true;
		}
		return false;
	}

	TerrainTurfSlices::TerrainTurfSlices(const TerrainTurfUniforms &turf) : FocalPixels(turf.Eye.x) {
		// `TURF_START` and `TURF_LEAST` of `terrain-turf.glsl`.
		constexpr float START = 0.6f, LEAST = 0.7f;
		for (const glm::vec4 &row : turf.Rows) {
			if (row.x <= 0.0f) continue;
			From = Tall > 0.0f ? std::min(From, row.y * START) : row.y * START;
			Tall = std::max(Tall, row.x);
		}
		To = Tall * FocalPixels / LEAST;
	}

	uint32_t TerrainTurfSlices::CountOf(const glm::vec3 &low, const glm::vec3 &high) const {
		// As far apart as an edge shows no steps.
		constexpr float APART = 1.6f;
		const float nearest = glm::length(glm::max(glm::max(low, -high), glm::vec3(0.0f)));
		const float furthest = glm::length(glm::max(glm::abs(low), glm::abs(high)));
		if (Tall <= 0.0f || furthest <= From || nearest >= To) return 0;
		const float pixels = Tall * FocalPixels / std::max({nearest, From, 1.0f});
		return std::clamp(uint32_t(std::ceil(pixels / APART)), 1u, MAXIMUM_TURF_SLICES);
	}

	float TerrainTurfSlices::AboveOf(uint32_t slice, uint32_t count) const {
		return Tall * (1.0f - (float(slice) + 0.5f) / float(count));
	}

	bool HasGroundMaps(const scene::MaterialMaps &maps) {
		return maps.Colour.IsValid() || maps.Normal.IsValid() || maps.Roughness.IsValid() ||
			   maps.Occlusion.IsValid() || maps.Height.IsValid() || maps.PackedPbr.IsValid() ||
			   maps.Scatter.IsValid();
	}

	bool SharesGroundMaps(
		const scene::TerrainLayer &layer,
		const scene::MaterialMaps &maps,
		const scene::TerrainLayer &other,
		const scene::MaterialMaps &others
	) {
		const auto held = [](const scene::TerrainLayer &of, const scene::MaterialMaps &from) {
			return std::tie(
				of.Roughness,
				from.Colour,
				from.Normal,
				from.Roughness,
				from.Occlusion,
				from.Height,
				from.PackedPbr,
				from.RoughnessChannel,
				from.OcclusionChannel,
				from.HeightChannel,
				from.Scatter
			);
		};
		return held(layer, maps) == held(other, others);
	}

	bool LacksGroundColour(const scene::TerrainLayer &layer, const scene::MaterialMaps &maps, bool here) {
		return layer.Material.IsValid() && !here && (maps.Colour.IsValid() || !HasGroundMaps(maps));
	}

	void TerrainDevice::DropCover(RendererAccess::Impl &state, Cover &cover) {
		for (SDL_GPUTexture **const texture : {&cover.Colours, &cover.Reliefs, &cover.Scatters})
			if (*texture != nullptr) gpu::ReleaseTexture(state.Device, std::exchange(*texture, nullptr));
		cover.Side = 0;
		cover.Slices.clear();
		cover.ScatterSlices.clear();
	}

	void TerrainDevice::ShrinkReliefs(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		const Cover &cover,
		std::span<const uint32_t> slices
	) {
		// A level is drawn beside the array and copied in, since a pass may not write to
		// what it reads.
		SDL_GPUTexture *const aside =
			MakeTerrainArray(state.Device, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, cover.Side / 2, 1);
		if (aside == nullptr) return;
		for (const uint32_t slice : slices)
			for (uint32_t level = 1, side = cover.Side / 2; side > 0; ++level, side /= 2) {
				SDL_GPUColorTargetInfo target{};
				target.texture = aside;
				target.load_op = SDL_GPU_LOADOP_DONT_CARE;
				target.store_op = SDL_GPU_STOREOP_STORE;
				SDL_GPURenderPass *const pass = SDL_BeginGPURenderPass(command, &target, 1, nullptr);
				if (pass == nullptr) break;
				SDL_BindGPUGraphicsPipeline(pass, Relief);
				const SDL_GPUViewport part{0.0f, 0.0f, float(side), float(side), 0.0f, 1.0f};
				SDL_SetGPUViewport(pass, &part);
				const SDL_GPUTextureSamplerBinding from{cover.Reliefs, Tiled};
				SDL_BindGPUFragmentSamplers(pass, 0, &from, 1);
				const glm::ivec4 above{int32_t(slice), int32_t(level) - 1, 0, 0};
				SDL_PushGPUFragmentUniformData(command, 0, &above, sizeof(above));
				SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
				SDL_EndGPURenderPass(pass);
				SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
				if (copy == nullptr) break;
				SDL_GPUTextureLocation source{}, place{};
				source.texture = aside;
				place.texture = cover.Reliefs;
				place.mip_level = level;
				place.layer = slice;
				SDL_CopyGPUTextureToTexture(copy, &source, &place, side, side, 1, false);
				SDL_EndGPUCopyPass(copy);
			}
		gpu::ReleaseTexture(state.Device, aside);
	}

	void TerrainDevice::CoverScatter(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		Cover &cover,
		const TerrainView &ground,
		const View &view
	) {
		const bool any = std::ranges::any_of(ground.Maps, [](const scene::MaterialMaps &maps) {
			return maps.Scatter.IsValid() && (maps.Scattering > 0.0f || maps.Sparkle > 0.0f);
		});
		if (!any || Scatter == nullptr) {
			if (cover.Scatters != nullptr)
				gpu::ReleaseTexture(state.Device, std::exchange(cover.Scatters, nullptr));
			cover.ScatterSlices.clear();
			return;
		}
		const uint32_t count = uint32_t(cover.Slices.size());
		if (cover.ScatterSlices.size() != count) {
			cover.Scatters =
				MakeTerrainArray(state.Device, SDL_GPU_TEXTUREFORMAT_R8G8_UNORM, cover.Side, count);
			cover.ScatterSlices.assign(count, 0);
		}
		if (cover.Scatters == nullptr) return;
		const core::Name name = TerrainWorldOf(view).second;
		const core::Name contentOwner = view.ContentOwnerOf(view.WorldName);
		bool wrote = false;
		for (uint32_t slice = 0; slice < count; ++slice) {
			const core::Name &map = ground.Maps[cover.Firsts[slice]].Scatter;
			uint64_t &made = cover.ScatterSlices[slice];
			SDL_GPUTexture *found = nullptr;
			uint64_t wanted = 0;
			if (map.IsValid()) {
				const core::Name owner =
					state.TextureContentOwnerWithFallback(map, contentOwner, name, view.WorldName);
				found = state.Textures.Peek(map, owner);
				if (const auto stream = state.Textures.StreamOf(map, owner))
					state.Textures.RequestDetail(stream, 1.0f / float(cover.Side), float(cover.Side));
				wanted =
					scene::TerrainMix(scene::TerrainMix(1, map.Id()), state.Textures.RevisionOf(map, owner));
			}
			// Until it is here the numbers count alone, as on a part.
			if (found == nullptr) made = 0;
			if (found != nullptr && made != wanted) {
				SDL_GPUColorTargetInfo target{};
				target.texture = cover.Scatters;
				target.layer_or_depth_plane = slice;
				target.load_op = SDL_GPU_LOADOP_DONT_CARE;
				target.store_op = SDL_GPU_STOREOP_STORE;
				SDL_GPURenderPass *const pass = SDL_BeginGPURenderPass(command, &target, 1, nullptr);
				if (pass == nullptr) return;
				SDL_BindGPUGraphicsPipeline(pass, Scatter);
				std::array<SDL_GPUTextureSamplerBinding, TERRAIN_LAYER_MAPS> samplers{};
				samplers.fill({state.FallbackTexture, Tiled});
				samplers[0].texture = found;
				SDL_BindGPUFragmentSamplers(pass, 0, samplers.data(), uint32_t(samplers.size()));
				TerrainMapsUniforms uniforms;
				uniforms.Has.x = 1.0f;
				SDL_PushGPUFragmentUniformData(command, 0, &uniforms, sizeof(uniforms));
				SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
				SDL_EndGPURenderPass(pass);
				made = wanted;
				wrote = true;
			}
			for (size_t index = 0; made != 0 && index < Colours.Scatter.size(); ++index)
				if (Colours.Slices[index / 4][int(index % 4)] == slice) Colours.Scatter[index].w = 1.0f;
		}
		if (wrote) {
			SDL_GenerateMipmapsForGPUTexture(command, cover.Scatters);
			ArrivedFrame = state.FrameCounter;
		}
		Last.MapBytes += uint64_t(count) * cover.Side * cover.Side * 8 / 3;
		Maps[2] = cover.Scatters;
	}

	void
	TerrainDevice::CoverGround(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command, const View &view) {
		const TerrainView &ground = *view.Terrain;
		Maps = {Blank, Blank, Blank};
		const auto [world, name] = TerrainWorldOf(view);
		const uint64_t key = scene::TerrainMix(world, name.Id());
		// An index without a layer has what the one before it has, as in `TerrainColoursFor`.
		const auto standIn = [&](uint32_t index, size_t held, bool here) {
			if (LacksGroundColour(ground.Layers[held], ground.Maps[held], here))
				Colours.Rows[index] *= glm::vec4(UNMAPPED_GROUND, 1.0f);
		};
		if (Layer == nullptr || Relief == nullptr || std::ranges::none_of(ground.Maps, HasGroundMaps)) {
			for (uint32_t index = 0, held = 0; !ground.Layers.empty() && index < Colours.Rows.size();
				 ++index) {
				while (held + 1 < ground.Layers.size() && ground.Layers[held + 1].Index <= index)
					++held;
				standIn(index, held, false);
			}
			if (const auto held = Covers.find(key); held != Covers.end()) {
				DropCover(state, held->second);
				Covers.erase(held);
			}
			return;
		}
		ENGINE_PROFILE_CAT("cover terrain", core::ProfileCategory::Render);
		Cover &cover = Covers[key];
		cover.World = world;
		cover.Name = name;
		cover.Seen = Serial;
		std::array<size_t, scene::MAXIMUM_TERRAIN_LAYERS> layers{};
		cover.Firsts.clear();
		for (size_t index = 0, held = 0; index < layers.size(); ++index) {
			while (held + 1 < ground.Layers.size() && ground.Layers[held + 1].Index <= index)
				++held;
			layers[index] = held;
			const auto same = std::ranges::find_if(cover.Firsts, [&](uint32_t first) {
				return SharesGroundMaps(
					ground.Layers[first], ground.Maps[first], ground.Layers[held], ground.Maps[held]
				);
			});
			Colours.Slices[index / 4][int(index % 4)] = uint32_t(same - cover.Firsts.begin());
			if (same == cover.Firsts.end()) cover.Firsts.push_back(uint32_t(held));
		}
		const uint32_t count = uint32_t(cover.Firsts.size());
		// Sixteen slices of a kilotexel would be 171 MiB.
		const uint32_t side = count <= 8 ? 1024 : 512;
		if (cover.Side != side || cover.Slices.size() != count) {
			DropCover(state, cover);
			cover.Colours =
				MakeTerrainArray(state.Device, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB, side, count);
			cover.Reliefs = MakeTerrainArray(state.Device, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, side, count);
			// Kept without textures too, so one that was refused is not asked for each frame.
			cover.Side = side;
			cover.Slices.assign(count, 0);
		}
		if (cover.Colours == nullptr || cover.Reliefs == nullptr) return;

		const core::Name contentOwner = view.ContentOwnerOf(view.WorldName);
		std::vector<uint32_t> written;
		for (uint32_t slice = 0; slice < count; ++slice) {
			const size_t held = cover.Firsts[slice];
			const scene::MaterialMaps &maps = ground.Maps[held];
			const auto packed = [&](const core::Name &own, uint8_t channel) {
				return own.IsValid() || channel > 3 ? own : maps.PackedPbr;
			};
			const auto channel = [](const core::Name &own, uint8_t among) {
				return own.IsValid() || among > 3 ? 0.0f : float(among);
			};
			const std::array<core::Name, TERRAIN_LAYER_MAPS> names{
				maps.Colour,
				maps.Normal,
				packed(maps.Roughness, maps.RoughnessChannel),
				packed(maps.Occlusion, maps.OcclusionChannel),
				packed(maps.Height, maps.HeightChannel)
			};
			std::array<SDL_GPUTexture *, TERRAIN_LAYER_MAPS> found{};
			// Changes with the pixels, and with each finer level that arrives.
			uint64_t made = scene::TerrainMix(1, std::bit_cast<uint32_t>(ground.Layers[held].Roughness));
			for (size_t map = 0; map < names.size(); ++map) {
				if (!names[map].IsValid()) continue;
				const core::Name owner =
					state.TextureContentOwnerWithFallback(names[map], contentOwner, name, view.WorldName);
				found[map] = state.Textures.Peek(names[map], owner);
				if (const auto stream = state.Textures.StreamOf(names[map], owner))
					state.Textures.RequestDetail(stream, 1.0f / float(side), float(side));
				made = scene::TerrainMix(made, uint64_t(map) << 32 | names[map].Id());
				made = scene::TerrainMix(made, state.Textures.RevisionOf(names[map], owner));
			}
			for (uint32_t index = 0; index < layers.size(); ++index)
				if (Colours.Slices[index / 4][int(index % 4)] == slice)
					standIn(index, layers[index], found[0] != nullptr);
			TerrainMapsUniforms uniforms;
			const auto has = [&](size_t map) { return found[map] != nullptr ? 1.0f : 0.0f; };
			uniforms.Has = {has(0), has(1), has(2), has(3)};
			uniforms.Channel = {
				channel(maps.Roughness, maps.RoughnessChannel),
				channel(maps.Occlusion, maps.OcclusionChannel),
				channel(maps.Height, maps.HeightChannel),
				has(4)
			};
			uniforms.Plain.x = ground.Layers[held].Roughness;
			for (int part = 0; part < 4; ++part)
				made = scene::TerrainMix(made, uint64_t(uniforms.Has[part] * 8.0f + uniforms.Channel[part]));
			if (cover.Slices[slice] == made) continue;
			std::array<SDL_GPUColorTargetInfo, 2> targets{};
			targets[0].texture = cover.Colours;
			targets[1].texture = cover.Reliefs;
			for (SDL_GPUColorTargetInfo &target : targets) {
				target.layer_or_depth_plane = slice;
				target.load_op = SDL_GPU_LOADOP_DONT_CARE;
				target.store_op = SDL_GPU_STOREOP_STORE;
			}
			SDL_GPURenderPass *const pass =
				SDL_BeginGPURenderPass(command, targets.data(), uint32_t(targets.size()), nullptr);
			if (pass == nullptr) return;
			SDL_BindGPUGraphicsPipeline(pass, Layer);
			std::array<SDL_GPUTextureSamplerBinding, TERRAIN_LAYER_MAPS> samplers{};
			for (size_t map = 0; map < samplers.size(); ++map)
				samplers[map] = {found[map] != nullptr ? found[map] : state.FallbackTexture, Tiled};
			SDL_BindGPUFragmentSamplers(pass, 0, samplers.data(), uint32_t(samplers.size()));
			SDL_PushGPUFragmentUniformData(command, 0, &uniforms, sizeof(uniforms));
			SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
			SDL_EndGPURenderPass(pass);
			cover.Slices[slice] = made;
			written.push_back(slice);
		}
		Last.SlicesWritten += uint32_t(written.size());
		ENGINE_DELTA_ROWS("render.terrain.cover.slices", count, written.size());
		if (!written.empty()) {
			SDL_GenerateMipmapsForGPUTexture(command, cover.Colours);
			ShrinkReliefs(state, command, cover, written);
			ArrivedFrame = state.FrameCounter;
		}
		Last.MapBytes = uint64_t(count) * side * side * 32 / 3;
		Maps = {cover.Colours, cover.Reliefs, Blank};
		Colours.Kind.x = 1.0f;
		CoverScatter(state, command, cover, ground, view);
	}

	void TerrainDevice::CoverRivers(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		const TerrainView &ground,
		const std::array<double, 3> &eye,
		float detail
	) {
		const TerrainRivers::Bound bound = Rivers.Get(
			state.Device,
			command,
			ground.Rivers.has_value() ? ground.Ground.Rivers : nullptr,
			ground.Ground.Works,
			Serial
		);
		RiverRows = bound.Rows;
		RiverMetres = 0.0f;
		Colours.Rivers = {float(eye[0]), float(eye[2]), 0.0f, 0.0f};
		Colours.RiverRows = {0u, 0u, bound.FirstWork, 0u};
		RiversArriving = false;
		if (!ground.Rivers.has_value()) return;
		const scene::WaterAppearance &look = *ground.Rivers;
		const auto painted = [&](float narrowest, uint32_t entry, uint32_t row, uint32_t fades) {
			RiverMetres = scene::RiverSwitchMetres(detail);
			// Where `RiverSwitch` begins to paint the narrowest.
			Colours.Rivers.z = 0.8f * std::min(narrowest * RiverMetres, RIVER_SWITCH_LAST);
			Colours.Rivers.w = RiverMetres;
			Colours.RiverRows = {entry, row, bound.FirstWork, fades};
			Colours.RiverColour = {look.Colour.R, look.Colour.G, look.Colour.B, look.Turbidity};
			Colours.RiverClear = {
				1.0f - look.Absorption.R, 1.0f - look.Absorption.G, 1.0f - look.Absorption.B, 0.0f
			};
		};
		// The roads of a round ground would need the same buffer.
		if (const scene::RoundGround *const round = ground.Ground.Round.get();
			round != nullptr && ground.Ground.Works == nullptr) {
			if (round->Bodies().empty()) return;
			const scene::RoundGround::Body *const body = &round->Nearest({eye[0], eye[1], eye[2]});
			const scene::PlanetPlace from{
				eye[0] - body->Middle[0], eye[1] - body->Middle[1], eye[2] - body->Middle[2]
			};
			const RoundRiverPaint::Bound far = RoundRivers.Get(state.Device, command, *body, from, Serial);
			RiversArriving = far.Arriving;
			if (far.Rows == nullptr) return;
			RiverRows = far.Rows;
			painted(far.Narrowest, far.FirstEntry, far.FirstRow, uint32_t(far.Fades));
			Colours.RiverClear.w = float(body->Radius);
			const auto axis = [&](const scene::PlanetPlace &way) {
				return glm::vec4(
					float(way[0]),
					float(way[1]),
					float(way[2]),
					float(way[0] * from[0] + way[1] * from[1] + way[2] * from[2])
				);
			};
			Colours.RiverWindow = {axis(far.Window->AxisX), axis(far.Window->Up), axis(far.Window->AxisZ)};
			return;
		}
		if (bound.FirstRow == 0) return;
		painted(bound.Narrowest, bound.FirstEntry, bound.FirstRow, 0);
	}

	// --- One frame ------------------------------------------------------------

	glm::mat4 TerrainDevice::FromEye(const glm::mat4 &viewProjection) const {
		// The eye's place and the matrix's shift nearly cancel, so they meet in double.
		return glm::mat4(glm::translate(glm::dmat4(viewProjection), glm::dvec3(Eye)));
	}

	glm::vec3 TerrainDevice::EyeOf(const TerrainLook &look) const {
		return TerrainVector(look.Eye) - Eye;
	}

	void TerrainDevice::ListChunks(std::span<const TerrainLook> looks, Calls &calls) {
		ENGINE_PROFILE_CAT("list terrain chunks", core::ProfileCategory::Render);
		ENGINE_DELTA("render.terrain.draws.list");
		calls.Rows.clear();
		calls.Runs.clear();
		calls.Looks.assign(looks.size(), {});
		Sorted.resize(Rooms.Count());
		const std::span<const TerrainChunks::Chunk *const> chunks = Shown->Chunks.Shown();
		for (size_t look = 0; look < looks.size(); ++look) {
			Calls::Look &out = calls.Looks[look];
			out.FirstRun = uint32_t(calls.Runs.size());
			if (!looks[look].Used) continue;
			out.View = FromEye(looks[look].ViewProjection);
			out.Above = looks[look].Above;
			Seen.clear();
			Last.Looked +=
				Shown->List.Sight.See(TerrainSight::PlanesOf(out.View, looks[look].Ends), Zero, Seen);
			for (const uint32_t index : Seen) {
				const TerrainChunks::Chunk &chunk = *chunks[index];
				const uint32_t count = out.Above ? chunk.ParentIndices : chunk.Indices;
				if (count == 0) continue;
				Sorted[chunk.Block].push_back(
					{count,
					 1,
					 chunk.FirstIndex + (out.Above ? chunk.Indices : 0),
					 int32_t(chunk.FirstVertex),
					 index}
				);
			}
			for (uint32_t block = 0; block < Sorted.size(); ++block) {
				auto &rows = Sorted[block];
				if (rows.empty()) continue;
				calls.Runs.push_back({block, uint32_t(calls.Rows.size()), uint32_t(rows.size())});
				calls.Rows.insert(calls.Rows.end(), rows.begin(), rows.end());
				out.Chunks += uint32_t(rows.size());
				++out.Runs;
				rows.clear();
			}
		}
	}

	void TerrainDevice::Prepare(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		const View &view,
		const TerrainView *shown,
		const TerrainFrame &frame
	) {
		ENGINE_PROFILE_CAT("prepare terrain", core::ProfileCategory::Render);
		++Serial;
		Last = {};
		Shown = nullptr;
		// Nobody asks for pictures of the ground where the graph draws none.
		Inner = nullptr;
		if (Ends.Outstanding() != 0) Ends.Poll();
		TendChunks(state);
		// Quiet frames keep no staging of the last burst.
		if (Burst != nullptr && Serial - BurstUsed > TERRAIN_KEPT_FRAMES) {
			gpu::ReleaseTransferBuffer(state.Device, std::exchange(Burst, nullptr));
			BurstBytes = 0;
		}
		if (Serial % 64 == 0) {
			std::erase_if(Covers, [&](auto &entry) {
				if (entry.second.Seen + TERRAIN_KEPT_FRAMES >= Serial) return false;
				DropCover(state, entry.second);
				return true;
			});
			std::erase_if(Grounds, [&](auto &entry) {
				if (entry.second->Seen + TERRAIN_KEPT_FRAMES >= Serial) return false;
				LetGo(state, std::move(entry.second));
				return true;
			});
			Rivers.Sweep(state.Device, Serial, TERRAIN_KEPT_FRAMES);
			RoundRivers.Sweep(state.Device, Serial, TERRAIN_KEPT_FRAMES);
			Climates.Sweep(state.Device, Serial, TERRAIN_KEPT_FRAMES);
			WoodPages.Sweep(state.Device, Serial, TERRAIN_KEPT_FRAMES);
		}
		const bool water = Use == TerrainUse::Water;
		if (shown == nullptr) return;
		const TerrainView &ground = *shown;
		if (!water && !HasAny(ground.Ground)) {
			Last.Settled = true;
			return;
		}
		const bool ready = water || Load(state);
		if (!ready && !Awaited()) return;
		Held &held = HoldOf(view, frame.Slot);
		const world::WorldPoint at = world::WorldPointOf(ground.Origin, frame.Eye);
		const float voxel = ground.Ground.VoxelSize;
		const scene::RoundGround *const round = ground.Ground.Round.get();
		const double step =
			TerrainAnchorStep(round != nullptr ? round->ClearanceAt({at.X, at.Y, at.Z}) : 0.0, voxel);
		const std::array<double, 3> anchor = TerrainAnchorOf({at.X, at.Y, at.Z}, voxel, step);
		const std::array<double, 3> eye{anchor[0] * voxel, anchor[1] * voxel, anchor[2] * voxel};
		// A planet is seen as far as it goes.
		constexpr double ALL = 1.0e9;
		const TerrainChunks::Request request{
			ground.Ground, eye, round != nullptr ? ALL : ground.Horizon, ground.Detail
		};
		for (const auto &[key, other] : Grounds)
			if (held.Chunks.TakeOver(other->Chunks, request)) break;
		held.Chunks.Update(request);
		SendChunks(state, command, held);
		if (!ready) {
			// Its meshes come meanwhile.
			Last.ChunksWaiting = uint32_t(held.Chunks.Coming());
			ArrivedFrame = state.FrameCounter;
			return;
		}
		const float detail = held.Chunks.ShownDetail();
		bool climates = true;
		if (!water) {
			if (std::exchange(ClimatesLost, false)) {
				Climates.Release(state.Device);
				WoodPages.Release(state.Device);
			}
			const PlanetClimates::Bound bound =
				Climates.Get(state.Device, command, ground.Ground.Round, Serial);
			if (bound.Cubes == nullptr) return;
			ClimateCubes = bound.Cubes;
			climates = !bound.Arriving;
			Rules = TerrainRulesFor(ground.Layers, eye, round, bound.Side);
			Colours = TerrainColoursFor(ground.Layers, ground.Maps, eye, round);
			TurfDetail = frame.TurfDetail;
			Turf = Turfs
					   ? TerrainTurfFor(ground.Layers, frame.FocalPixels * frame.TurfDetail, frame.TurfBegins)
					   : TerrainTurfUniforms{};
			Cleared = ground.Cleared;
			ClearedFrom = eye;
			Woods =
				WoodedSurface != nullptr && WoodedSeen != nullptr && WoodsSurface != nullptr
					? TerrainWoodsFor(
						  ground.Woods.get(),
						  ground.Bare != nullptr ? std::span(*ground.Bare)
												 : std::span<const scene::BareSquare>{},
						  Cleared != nullptr ? std::span(*Cleared) : std::span<const scene::ClearedPlace>{},
						  round,
						  eye,
						  frame.FocalPixels,
						  -state.Sun
					  )
					: TerrainWoodsUniforms{};
			WoodTable =
				Woods.Eye.y > 0.0f ? WoodPages.Get(state.Device, command, *ground.Woods, Serial) : nullptr;
			if (WoodTable == nullptr) Woods = {};
			WoodsFrom = WoodTable != nullptr ? ground.Woods : nullptr;
			WoodsOn = WoodTable != nullptr ? ground.Ground.Round : nullptr;
			CoverGround(state, command, view);
			CoverRivers(state, command, ground, eye, detail);
			if (RiverRows == nullptr) return;
		}
		const std::span<const TerrainChunks::Chunk *const> chunks = held.Chunks.Shown();
		Last.ChunksWaiting = uint32_t(held.Chunks.Coming());
		Last.Settled = held.Chunks.Settled() && climates && !RiversArriving;
		Last.FineWithin = climates && !RiversArriving ? float(held.Chunks.FineWithin()) : 0.0f;
		Last.Chunks = uint32_t(chunks.size());
		const TerrainBlocks::Room open = Rooms.Size();
		Last.Bytes = uint64_t(open.Vertices) * sizeof(scene::TerrainVertex) +
					 uint64_t(open.Indices) * sizeof(uint16_t);
		Last.Blocks = uint32_t(std::ranges::count_if(Blocks, [](const Block &block) {
			return block.Vertices != nullptr;
		}));
		if (!Last.Settled) ArrivedFrame = state.FrameCounter;
		// A place on a planet is hundreds of megabytes that came and went in pieces. Kept by the
		// allocator they add up from place to place.
		if (!water && round != nullptr && Last.Settled &&
			std::exchange(held.Landed, held.Chunks.Landings()) != held.Chunks.Landings())
			Ends.Start("return free memory", [] { parallel::ReturnFreeMemory(); });
		if (round != nullptr && !held.Told) {
			// A planet takes the longest of any ground to be there, so the log says how long.
			const uint64_t now = core::Clock::Nanoseconds();
			if (held.AskedAt == 0) held.AskedAt = now;
			if (held.ShownAt == 0 && !chunks.empty()) held.ShownAt = now;
			held.Told = held.Chunks.Settled() && held.ShownAt != 0;
			if (held.Told)
				ENGINE_INFO(
					"terrain: a planet shown after {:.0f} ms and whole after {:.0f} ms, {} chunks, {:.0f} "
					"MiB",
					double(held.ShownAt - held.AskedAt) * 1.0e-6,
					double(now - held.AskedAt) * 1.0e-6,
					Last.Chunks,
					double(Last.Bytes) / 1048576.0
				);
		}
		if (chunks.empty()) return;

		Eye = TerrainVector(frame.Eye) + glm::vec3(eye[0] - at.X, eye[1] - at.Y, eye[2] - at.Z);
		Rules.Eye = glm::vec4(Eye, 0.0f);
		const float slides = held.Chunks.SlideDetail();
		Morph = {2.0f * slides * float(scene::TERRAIN_CHUNK_CELLS), TerrainMorphStart(slides), voxel, 0.0f};
		ContentHash slid;
		for (size_t level = 0; level < held.Chunks.Slides().size(); ++level) {
			const float share = held.Chunks.Slides()[level];
			Slides[level / 4][glm::length_t(level % 4)] = share;
			// In steps too small to see in a shadow, so a kept map is not drawn each frame.
			slid.Add(uint64_t(std::lround(std::log2(std::max(share, 0.001f)) * 8.0f) + 256));
		}
		Zero = eye;
		Shown = &held;
		ShownContent = ContentHash()
						   .Add(held.Chunks.ShownSerial())
						   .Add(slid.Value())
						   .AddRow(ground.Origin.Steps)
						   .AddRow(ground.Origin.Step)
						   .Value();
		if (!SendList(state, command, ground, held, frame, anchor, step, voxel)) {
			held.List.Set = 0;
			Shown = nullptr;
			return;
		}
		Last.Triangles = held.List.AllTriangles;
		for (size_t look = 0; look < frame.Looks.size(); ++look)
			Last.Drawn[look] = held.List.Own[look].Looks[0].Chunks;
		Last.DrawnTriangles = held.List.Triangles;
		Last.TurfTriangles = held.List.TurfTriangles;
	}

	bool TerrainDevice::SendList(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		const TerrainView &ground,
		Held &held,
		const TerrainFrame &frame,
		const std::array<double, 3> &anchor,
		double step,
		float voxel
	) {
		Listed &list = held.List;
		const uint64_t set = held.Chunks.ShownSerial();
		const std::span<const TerrainChunks::Chunk *const> chunks = held.Chunks.Shown();
		const world::WorldOrigin &origin = ground.Origin;
		// So far from the base of the rows the sums would no longer be exact.
		const double furthest = 65536.0 * std::max(step * 64.0, 1.0);
		bool placed = list.Set == set;
		for (size_t axis = 0; axis < 3; ++axis)
			placed = placed && std::abs(anchor[axis] - list.Base[axis]) < furthest;
		const bool stood =
			list.Set == set && list.OriginSteps == origin.Steps && list.OriginStep == origin.Step;
		ChunkRows.clear();
		if (!placed) {
			list.Base = TerrainBaseOf(anchor, step);
			for (const TerrainChunks::Chunk *const chunk : chunks) {
				const std::array<float, 4> row = TerrainChunkRow(chunk->Key, list.Base);
				ChunkRows.emplace_back(row[0], row[1], row[2], row[3]);
			}
		}
		const std::array<float, 3> shift = TerrainShiftOf(list.Base, anchor);
		Shift = {shift[0], shift[1], shift[2], 0.0f};
		const bool turfed = list.TurfOf == Turf && list.WoodsOf == Woods.Eye &&
							list.TurfLayers == ground.LayersKey && list.TurfWorks == ground.Ground.Works;
		if (placed && stood && list.Looks == frame.Looks && turfed) return true;
		if (list.SightSet != set) {
			list.SightSet = set;
			list.AllTriangles = 0;
			std::vector<TerrainSight::Place> places;
			places.reserve(chunks.size());
			for (const TerrainChunks::Chunk *const chunk : chunks) {
				places.push_back({chunk->Key, chunk->Surface.Bounds});
				list.AllTriangles += chunk->Indices / 3;
			}
			list.Sight.Hold(places, voxel, ground.Ground.Round != nullptr);
		}
		std::vector<std::pair<Buffer *, std::span<const std::byte>>> uploads;
		uploads.emplace_back(&list.Table, std::as_bytes(std::span<const glm::vec4>(ChunkRows)));
		if (!Reserve(state.Device, list.Table, chunks.size() * sizeof(glm::vec4), SDL_GPU_BUFFERUSAGE_VERTEX))
			return false;
		for (size_t look = 0; look < frame.Looks.size(); ++look) {
			// What a look sees hangs on its matrix alone, wherever the eye is.
			if (stood && list.Looks[look] == frame.Looks[look]) continue;
			Calls &own = list.Own[look];
			ListChunks(std::span(&frame.Looks[look], 1), own);
			list.Triangles[look] = 0;
			for (const SDL_GPUIndexedIndirectDrawCommand &row : own.Rows)
				list.Triangles[look] += row.num_indices / 3;
			if (own.Rows.empty()) continue;
			const auto bytes = std::as_bytes(std::span<const SDL_GPUIndexedIndirectDrawCommand>(own.Rows));
			if (!Reserve(state.Device, own.Arguments, bytes.size(), SDL_GPU_BUFFERUSAGE_INDIRECT))
				return false;
			uploads.emplace_back(&own.Arguments, bytes);
		}
		constexpr size_t CAMERA = size_t(TerrainEye::Camera);
		if (!placed || !stood || list.Looks[CAMERA] != frame.Looks[CAMERA] || !turfed) {
			TurfRows.clear();
			list.Turf.Rows.clear();
			list.Turf.Runs.clear();
			list.Turf.Looks.assign(1, {});
			list.TurfTriangles =
				ListTurf(list.Own[CAMERA], 0, Turf, glm::vec3(0.0f), ground.Ground.Works.get(), list.Turf);
			list.Woods.Rows.clear();
			list.Woods.Runs.clear();
			list.Woods.Looks.assign(1, {});
			ListWoods(list.Own[CAMERA], 0, Woods.Eye, glm::vec3(0.0f), list.Woods);
			const auto wooded =
				std::as_bytes(std::span<const SDL_GPUIndexedIndirectDrawCommand>(list.Woods.Rows));
			if (!wooded.empty()) {
				if (!Reserve(state.Device, list.Woods.Arguments, wooded.size(), SDL_GPU_BUFFERUSAGE_INDIRECT))
					return false;
				uploads.emplace_back(&list.Woods.Arguments, wooded);
			}
			const auto rows = std::as_bytes(std::span<const TurfRow>(TurfRows));
			const auto calls =
				std::as_bytes(std::span<const SDL_GPUIndexedIndirectDrawCommand>(list.Turf.Rows));
			if (!rows.empty()) {
				if (!Reserve(state.Device, list.TurfTable, rows.size(), SDL_GPU_BUFFERUSAGE_VERTEX))
					return false;
				uploads.emplace_back(&list.TurfTable, rows);
			}
			if (!calls.empty()) {
				if (!Reserve(state.Device, list.Turf.Arguments, calls.size(), SDL_GPU_BUFFERUSAGE_INDIRECT))
					return false;
				uploads.emplace_back(&list.Turf.Arguments, calls);
			}
		}
		ENGINE_DELTA("render.terrain.lists.upload");
		if (!Send(state.Device, command, uploads)) return false;
		for (const auto &[to, bytes] : uploads)
			Last.ListBytes += bytes.size();
		list.Set = set;
		list.OriginSteps = origin.Steps;
		list.OriginStep = origin.Step;
		list.Looks = frame.Looks;
		list.TurfOf = Turf;
		list.WoodsOf = Woods.Eye;
		list.TurfLayers = ground.LayersKey;
		list.TurfWorks = ground.Ground.Works;
		list.Carried = true;
		return true;
	}

	uint32_t TerrainDevice::ListTurf(
		const Calls &ground,
		size_t look,
		const TerrainTurfUniforms &turf,
		const glm::vec3 &eye,
		const scene::TerrainWorks *works,
		Calls &calls
	) {
		Calls::Look &out = calls.Looks[look];
		out = {.FirstRun = uint32_t(calls.Runs.size())};
		const TerrainTurfSlices slices(turf);
		if (slices.Tall <= 0.0f || !ground.Draws(look)) return 0;
		ENGINE_PROFILE_CAT("list terrain turf", core::ProfileCategory::Render);
		ENGINE_DELTA("render.terrain.turf.list");
		out.View = ground.Looks[look].View;
		const Listed &list = Shown->List;
		const std::span<const TerrainChunks::Chunk *const> chunks = Shown->Chunks.Shown();
		// The layers of roads and pads, which may go over any chunk.
		uint32_t laid = 0;
		const auto lay = [&](const auto &all) {
			for (const auto &work : all)
				if (work.Layer >= 0) laid |= 1u << work.Layer;
		};
		if (works != nullptr) {
			lay(works->Roads());
			lay(works->Pads());
		}
		// Round a body a height is no Y.
		constexpr double ANY = std::numeric_limits<double>::infinity();
		const bool flat = Rules.Round.w <= 0.0f;
		uint32_t triangles = 0;
		for (const Run &run : ground.RunsOf(look)) {
			const uint32_t first = uint32_t(calls.Rows.size());
			for (const auto &row : std::span(ground.Rows).subspan(run.First, run.Count)) {
				const TerrainSight::Box box = list.Sight.BoxOf(row.first_instance, Zero);
				const uint32_t count = slices.CountOf(box[0] - eye, box[1] - eye);
				if (count == 0 || !TerrainMayHaveTurf(
									  turf,
									  Rules,
									  chunks[row.first_instance]->Painted | laid,
									  flat ? Zero[1] + box[0].y : -ANY,
									  flat ? Zero[1] + box[1].y : ANY
								  ))
					continue;
				calls.Rows.push_back(row);
				calls.Rows.back().num_instances = count;
				calls.Rows.back().first_instance = uint32_t(TurfRows.size());
				triangles += row.num_indices / 3 * count;
				const std::array<float, 4> place =
					TerrainChunkRow(chunks[row.first_instance]->Key, list.Base);
				for (uint32_t slice = 0; slice < count; ++slice)
					TurfRows.push_back(
						{{place[0], place[1], place[2], place[3]},
						 {slices.AboveOf(slice, count), 0.0f, 0.0f, 0.0f}}
					);
			}
			const uint32_t made = uint32_t(calls.Rows.size()) - first;
			if (made == 0) continue;
			calls.Runs.push_back({run.Block, first, made});
			out.Chunks += made;
			++out.Runs;
		}
		return triangles;
	}

	bool TerrainDevice::PartByGrowth(Calls &calls) {
		// Of chunks, that one picture asks for.
		constexpr size_t MOST = 24;
		ENGINE_PROFILE_CAT("part terrain by growth", core::ProfileCategory::Render);
		Growth.Hold(*WoodsFrom);
		const std::span<const TerrainChunks::Chunk *const> chunks = Shown->Chunks.Shown();
		size_t asked = 0;
		bool all = true;
		const auto grows = [&](const SDL_GPUIndexedIndirectDrawCommand &row) {
			const TerrainChunks::Chunk &chunk = *chunks[row.first_instance];
			if (chunk.GrowsOf == Growth.Signature()) return chunk.Grows;
			if (asked == MOST) {
				all = false;
				return true;
			}
			++asked;
			const TerrainSight::Box box = Shown->List.Sight.BoxOf(row.first_instance, Zero);
			scene::PlanetPlace low = Zero, high = Zero;
			for (size_t axis = 0; axis < 3; ++axis) {
				low[axis] += double(box[0][glm::length_t(axis)]);
				high[axis] += double(box[1][glm::length_t(axis)]);
			}
			chunk.Grows = Growth.May(*WoodsOn, low, high);
			chunk.GrowsOf = Growth.Signature();
			return chunk.Grows;
		};
		const std::vector<Run> whole = std::exchange(calls.Runs, {});
		for (Calls::Look &look : calls.Looks) {
			const auto runs = std::span(whole).subspan(look.FirstRun, look.Runs);
			look.FirstRun = uint32_t(calls.Runs.size());
			for (const Run &run : runs) {
				const auto rows = std::span(calls.Rows).subspan(run.First, run.Count);
				const auto bare = std::ranges::stable_partition(rows, grows);
				const uint32_t none = uint32_t(bare.size()), grown = run.Count - none;
				if (grown != 0) calls.Runs.push_back({run.Block, run.First, grown, true});
				if (none != 0) calls.Runs.push_back({run.Block, run.First + grown, none, false});
			}
			look.Runs = uint32_t(calls.Runs.size()) - look.FirstRun;
		}
		return all;
	}

	void TerrainDevice::ListWoods(
		const Calls &ground, size_t look, const glm::vec4 &woods, const glm::vec3 &eye, Calls &calls
	) {
		Calls::Look &out = calls.Looks[look];
		out = {.FirstRun = uint32_t(calls.Runs.size())};
		if (woods.y <= 0.0f || !ground.Draws(look)) return;
		ENGINE_PROFILE_CAT("list terrain woods", core::ProfileCategory::Render);
		ENGINE_DELTA("render.terrain.woods.list");
		out.View = ground.Looks[look].View;
		const Listed &list = Shown->List;
		const std::span<const TerrainChunks::Chunk *const> chunks = Shown->Chunks.Shown();
		for (const Run &run : ground.RunsOf(look)) {
			if (!run.Grown) continue;
			const uint32_t first = uint32_t(calls.Rows.size());
			for (const auto &row : std::span(ground.Rows).subspan(run.First, run.Count)) {
				const TerrainSight::Box box = list.Sight.BoxOf(row.first_instance, Zero);
				if (!TerrainMayHaveCrowns(woods, box[0] - eye, box[1] - eye)) continue;
				calls.Rows.push_back(row);
				calls.Rows.back().num_instances = 1;
				calls.Rows.back().first_instance = uint32_t(TurfRows.size());
				const std::array<float, 4> place =
					TerrainChunkRow(chunks[row.first_instance]->Key, list.Base);
				TurfRows.push_back({{place[0], place[1], place[2], place[3]}, {woods.w, 0.0f, 0.0f, 0.0f}});
			}
			const uint32_t made = uint32_t(calls.Rows.size()) - first;
			if (made == 0) continue;
			calls.Runs.push_back({run.Block, first, made});
			out.Chunks += made;
			++out.Runs;
		}
	}

	void TerrainDevice::Settle(bool submitted) {
		ClimatesLost = ClimatesLost || !submitted;
		for (auto &[key, held] : Grounds) {
			if (std::exchange(held->List.Carried, false) && !submitted) held->List.Set = 0;
			if (submitted) continue;
			for (const std::unique_ptr<Pictured> &pictures : held->Pictures)
				pictures->Set = 0;
		}
	}

	void TerrainDevice::PreparePictures(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		uint64_t whose,
		std::span<const TerrainLook> looks
	) {
		Inner = nullptr;
		if (Shown == nullptr || looks.empty() || (Use == TerrainUse::Ground && Picture == nullptr)) return;
		ENGINE_PROFILE_CAT("prepare terrain pictures", core::ProfileCategory::Render);
		auto &all = Shown->Pictures;
		auto found = std::ranges::find(all, whose, &Pictured::Whose);
		if (found == all.end()) {
			// Those nobody asked for in a while go when others come.
			std::erase_if(all, [&](const std::unique_ptr<Pictured> &old) {
				if (old->Seen + TERRAIN_KEPT_FRAMES >= Serial) return false;
				DropPictured(state, *old);
				return true;
			});
			all.push_back(std::make_unique<Pictured>());
			all.back()->Whose = whose;
			found = std::prev(all.end());
		}
		Pictured &own = **found;
		own.Seen = Serial;
		const Listed &list = Shown->List;
		PictureTurf.assign(looks.size(), {});
		for (size_t look = 0; PictureTurfs && look < looks.size(); ++look)
			if (looks[look].Used && looks[look].FocalPixels > 0.0f && Turf.Eye.y > 0.0f) {
				PictureTurf[look] = Turf;
				PictureTurf[look].Eye.x = looks[look].FocalPixels * TurfDetail;
			}
		PictureWoodsOf.assign(looks.size(), {});
		for (size_t look = 0; PictureWoods && WoodTable != nullptr && look < looks.size(); ++look)
			if (looks[look].Used && looks[look].FocalPixels > 0.0f)
				PictureWoodsOf[look] = {looks[look].FocalPixels, Woods.Eye.y, Woods.Eye.z, Woods.Eye.w};
		if (own.Set == list.Set && own.OriginSteps == list.OriginSteps && own.OriginStep == list.OriginStep &&
			std::ranges::equal(own.Looks, looks) && own.TurfOf == PictureTurf &&
			own.WoodsOf == PictureWoodsOf && own.Parted && own.Base == list.Base &&
			own.TurfLayers == list.TurfLayers && own.TurfWorks == list.TurfWorks) {
			// The eye they are drawn from may have moved.
			for (size_t look = 0; look < looks.size(); ++look)
				own.Drawn.Looks[look].View = FromEye(looks[look].ViewProjection);
			Last.PictureTurfTriangles += own.TurfTriangles;
			Inner = &own;
			return;
		}
		own.Set = 0;
		ENGINE_DELTA("render.terrain.pictures.list");
		ListChunks(looks, own.Drawn);
		own.Parted = WoodsFrom == nullptr || PictureWoodsOf.empty() || PartByGrowth(own.Drawn);
		own.Looks.assign(looks.begin(), looks.end());
		own.TurfOf = PictureTurf;
		own.WoodsOf = PictureWoodsOf;
		TurfRows.clear();
		own.Turf.Rows.clear();
		own.Turf.Runs.clear();
		own.Turf.Looks.assign(looks.size(), {});
		own.TurfTriangles = 0;
		own.Woods.Rows.clear();
		own.Woods.Runs.clear();
		own.Woods.Looks.assign(looks.size(), {});
		for (size_t look = 0; look < looks.size(); ++look)
			own.TurfTriangles += ListTurf(
				own.Drawn, look, own.TurfOf[look], EyeOf(looks[look]), list.TurfWorks.get(), own.Turf
			);
		for (size_t look = 0; look < looks.size(); ++look)
			ListWoods(own.Drawn, look, own.WoodsOf[look], EyeOf(looks[look]), own.Woods);
		std::vector<std::pair<Buffer *, std::span<const std::byte>>> uploads;
		const auto send =
			[&](Buffer &buffer, std::span<const std::byte> bytes, SDL_GPUBufferUsageFlags usage) {
				if (bytes.empty()) return true;
				uploads.emplace_back(&buffer, bytes);
				return Reserve(state.Device, buffer, bytes.size(), usage);
			};
		if (!send(
				own.Drawn.Arguments, std::as_bytes(std::span(own.Drawn.Rows)), SDL_GPU_BUFFERUSAGE_INDIRECT
			) ||
			!send(
				own.Turf.Arguments, std::as_bytes(std::span(own.Turf.Rows)), SDL_GPU_BUFFERUSAGE_INDIRECT
			) ||
			!send(
				own.Woods.Arguments, std::as_bytes(std::span(own.Woods.Rows)), SDL_GPU_BUFFERUSAGE_INDIRECT
			) ||
			!send(own.TurfTable, std::as_bytes(std::span(TurfRows)), SDL_GPU_BUFFERUSAGE_VERTEX) ||
			(!uploads.empty() && !Send(state.Device, command, uploads)))
			return;
		own.Set = list.Set;
		own.OriginSteps = list.OriginSteps;
		own.OriginStep = list.OriginStep;
		own.Base = list.Base;
		own.TurfLayers = list.TurfLayers;
		own.TurfWorks = list.TurfWorks;
		Last.PictureTurfTriangles += own.TurfTriangles;
		Inner = &own;
	}

	// --- Drawing --------------------------------------------------------------

	void TerrainDevice::PushDraw(SDL_GPUCommandBuffer *command, const PassClip &fromEye, bool above) {
		const TerrainDrawUniforms uniforms{
			fromEye,
			glm::vec4(glm::vec3(Morph), above ? 1.0f : 0.0f),
			Slides,
			Shift,
			glm::vec4(Eye, 0.0f),
			Rules.Round
		};
		SDL_PushGPUVertexUniformData(
			command, Use == TerrainUse::Water ? WATER_BLOCK : 0, &uniforms, sizeof(uniforms)
		);
	}

	void TerrainDevice::BindBlock(SDL_GPURenderPass *pass, uint32_t block, const Buffer &rows) {
		const SDL_GPUBufferBinding vertices[]{{Blocks[block].Vertices, 0}, {rows.Handle, 0}};
		SDL_BindGPUVertexBuffers(pass, 0, vertices, uint32_t(std::size(vertices)));
		const SDL_GPUBufferBinding indices{Blocks[block].Indices, 0};
		SDL_BindGPUIndexBuffer(pass, &indices, SDL_GPU_INDEXELEMENTSIZE_16BIT);
	}

	uint32_t TerrainDevice::DrawCalls(
		SDL_GPUCommandBuffer *command,
		SDL_GPURenderPass *pass,
		const Calls &calls,
		size_t look,
		const PassClip &fromEye,
		const Buffer &rows,
		std::optional<bool> grown
	) {
		PushDraw(command, fromEye, calls.Looks[look].Above);
		uint32_t made = 0;
		for (const Run &run : calls.RunsOf(look)) {
			if (grown && *grown != run.Grown) continue;
			++made;
			BindBlock(pass, run.Block, rows);
			SDL_DrawGPUIndexedPrimitivesIndirect(
				pass,
				calls.Arguments.Handle,
				run.First * uint32_t(sizeof(SDL_GPUIndexedIndirectDrawCommand)),
				run.Count
			);
		}
		return made;
	}

	std::array<SDL_GPUBuffer *, 2> TerrainDevice::CoverRows(const RendererAccess::Impl &state) const {
		SDL_GPUBuffer *const crowns = state.Foliage != nullptr ? state.Foliage->CrownRows() : nullptr;
		return {crowns != nullptr ? crowns : state.NoCrowns, RiverRows};
	}

	void TerrainDevice::BindCover(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		SDL_GPURenderPass *pass,
		const TerrainColoursUniforms &colours,
		const TerrainTurfUniforms &turf
	) const {
		const SDL_GPUTextureSamplerBinding maps[]{
			{Maps[0], Tiled}, {Maps[1], Tiled}, {Maps[2], Tiled}, {ClimateCubes, Smooth}, {WoodTable, Smooth}
		};
		SDL_BindGPUFragmentSamplers(pass, 0, maps, WoodTable != nullptr ? 5 : 4);
		const std::array rows = CoverRows(state);
		SDL_BindGPUFragmentStorageBuffers(pass, 0, rows.data(), uint32_t(rows.size()));
		SDL_PushGPUFragmentUniformData(command, 0, &Rules, sizeof(Rules));
		SDL_PushGPUFragmentUniformData(command, 1, &colours, sizeof(colours));
		SDL_PushGPUFragmentUniformData(command, 2, &turf, sizeof(turf));
		if (WoodTable != nullptr) SDL_PushGPUFragmentUniformData(command, 3, &Woods, sizeof(Woods));
	}

	void TerrainDevice::BindWoods(SDL_GPUCommandBuffer *command, SDL_GPURenderPass *pass) const {
		const SDL_GPUTextureSamplerBinding tables[]{{ClimateCubes, Smooth}, {WoodTable, Smooth}};
		SDL_BindGPUVertexSamplers(pass, 0, tables, uint32_t(std::size(tables)));
		SDL_PushGPUVertexUniformData(command, 1, &Rules, sizeof(Rules));
		SDL_PushGPUVertexUniformData(command, 2, &Woods, sizeof(Woods));
	}

	uint32_t TerrainDevice::DrawDepth(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		SDL_GPURenderPass *pass,
		const glm::mat4 &viewProjection,
		TargetFormats formats
	) {
		// Ground without far grass finds its depth together with its colours.
		if (!Draws(TerrainEye::Camera) || !Shown->List.Turf.Draws(0) || state.WireframeMode) return 0;
		state.Graphics.Bind(pass, SurfaceDepth, formats);
		DepthDrawn = Serial;
		return DrawCalls(
			command,
			pass,
			Shown->List.Own[size_t(TerrainEye::Camera)],
			0,
			PassClip::OfScene(FromEye(viewProjection)),
			Shown->List.Table
		);
	}

	uint32_t TerrainDevice::Draw(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		SDL_GPURenderPass *pass,
		TerrainEye eye,
		const glm::mat4 &viewProjection,
		TargetFormats formats
	) {
		if (!Draws(eye)) return 0;
		const glm::mat4 fromEye = FromEye(viewProjection);
		const PassClip clip =
			eye == TerrainEye::Camera ? PassClip::OfScene(fromEye) : PassClip::OfOwnDepth(fromEye);
		if (eye != TerrainEye::Camera) {
			state.Graphics.Bind(pass, Shadow, formats);
			return DrawCalls(command, pass, Shown->List.Own[size_t(eye)], 0, clip, Shown->List.Table);
		}
		const Calls &ground = Shown->List.Own[size_t(eye)], &turf = Shown->List.Turf;
		const bool wooded = WoodTable != nullptr, turfed = turf.Draws(0);
		uint32_t calls = 0;
		// As far below its own size as materials are read. A mirror's picture has no upscaler.
		TerrainColoursUniforms colours = Colours;
		colours.Kind.y = std::exp2(state.MaterialMipBias);
		const auto draw = [&](const TargetPipeline &pipeline, const Calls &what, bool covered = true) {
			state.Graphics.Bind(
				pass, state.WireframeMode ? state.Graphics.Lines(pipeline) : pipeline, formats
			);
			if (covered) BindCover(state, command, pass, colours, Turf);
			// Crowns read no far grass, and their table takes its place: a gap would shift it in Metal.
			if (&what == &Shown->List.Woods)
				SDL_PushGPUFragmentUniformData(command, 2, &Woods, sizeof(Woods));
			calls += DrawCalls(
				command, pass, what, 0, clip, &what == &ground ? Shown->List.Table : Shown->List.TurfTable
			);
		};
		// Before the ground, whose layers are dear and mostly lie under them.
		if (wooded && Shown->List.Woods.Draws(0)) {
			BindWoods(command, pass);
			draw(WoodsSurface, Shown->List.Woods);
		}
		if (!turfed) {
			draw(wooded ? WoodedSurface : Surface, ground);
			return calls;
		}
		// Far grass is many slices of tufts a few pixels wide, and to find the layers of a pixel is
		// dear. So what is nearest is found first, by the cheapest tests, and each pixel is coloured
		// once. The ground's depth comes first, so that a hill in front hides the grass behind it.
		if (DepthDrawn != Serial) draw(SurfaceDepth, ground, false);
		draw(TurfDepth, turf);
		draw(wooded ? WoodedSeen : SurfaceSeen, ground);
		draw(TurfSeen, turf);
		return calls;
	}

	void TerrainDevice::DescribeVertices(SDL_GPUGraphicsPipelineCreateInfo &info) {
		info.vertex_input_state.vertex_buffer_descriptions = TERRAIN_BUFFERS;
		info.vertex_input_state.num_vertex_buffers = uint32_t(std::size(TERRAIN_BUFFERS));
		info.vertex_input_state.vertex_attributes = TERRAIN_ATTRIBUTES;
		info.vertex_input_state.num_vertex_attributes = TERRAIN_GROUND_ATTRIBUTES;
	}

	uint32_t TerrainDevice::DrawWater(
		SDL_GPUCommandBuffer *command,
		SDL_GPURenderPass *pass,
		std::optional<size_t> picture,
		const glm::mat4 &viewProjection
	) {
		if (!(picture ? DrawsPicture(*picture) : Draws(TerrainEye::Camera))) return 0;
		if (picture)
			return DrawCalls(
				command,
				pass,
				Inner->Drawn,
				*picture,
				PassClip::OfScene(Inner->Drawn.Looks[*picture].View),
				Shown->List.Table
			);
		return DrawCalls(
			command,
			pass,
			Shown->List.Own[size_t(TerrainEye::Camera)],
			0,
			PassClip::OfScene(FromEye(viewProjection)),
			Shown->List.Table
		);
	}

	uint32_t TerrainDevice::DrawPicture(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		SDL_GPURenderPass *pass,
		size_t picture,
		const PictureLighting &light,
		bool toneMapped,
		TargetFormats formats
	) {
		if (!DrawsPicture(picture)) return 0;
		TerrainTurfedUniforms turfed{Colours, Inner->TurfOf[picture]};
		TerrainWoodedUniforms far{
			Rules, {Woods, Inner->WoodsOf[picture].x, Inner->Drawn.Looks[picture].View}
		};
		if (Cleared != nullptr)
			far.Woods.Low.w = float(PickCleared(
				*Cleared, ClearedFrom, EyeOf(Inner->Looks[picture]), far.Woods.Eye.x, 0.0f, far.Woods.Cleared
			));
		turfed.Colours.Eye = glm::vec4(EyeOf(Inner->Looks[picture]), 0.0f);
		const bool wooded = Inner->WoodsOf[picture].y > 0.0f &&
							std::ranges::any_of(Inner->Drawn.RunsOf(picture), &Run::Grown);
		const PassClip clip = PassClip::OfScene(Inner->Drawn.Looks[picture].View);
		const PictureGroundUniforms lit{
			light.Uniforms, *light.Lights, glm::vec4(glm::vec3(Eye), toneMapped ? 1.0f : 0.0f)
		};
		// Its ground, its grass or its crowns, with the light on it.
		const auto draw = [&](const TargetPipeline &pipeline,
							  const Calls &calls,
							  const Buffer &instances,
							  bool grows = false,
							  std::optional<bool> grown = {}) {
			state.Graphics.Bind(pass, pipeline, formats);
			const SDL_GPUTextureSamplerBinding maps[]{
				light.Shadow,
				{Maps[0], Tiled},
				{Maps[1], Tiled},
				{Maps[2], Tiled},
				{ClimateCubes, Smooth},
				light.WideSun,
				light.Clouds,
				{WoodTable, Smooth}
			};
			SDL_BindGPUFragmentSamplers(pass, 0, maps, uint32_t(std::size(maps)) - (grows ? 0 : 1));
			const std::array rows = CoverRows(state);
			SDL_BindGPUFragmentStorageBuffers(pass, 0, rows.data(), uint32_t(rows.size()));
			if (grows)
				SDL_PushGPUFragmentUniformData(command, 0, &far, sizeof(far));
			else
				SDL_PushGPUFragmentUniformData(command, 0, &Rules, sizeof(Rules));
			SDL_PushGPUFragmentUniformData(command, 1, &turfed, sizeof(turfed));
			SDL_PushGPUFragmentUniformData(command, 2, &lit, sizeof(lit));
			SDL_PushGPUFragmentUniformData(command, 3, &state.Beams, sizeof(state.Beams));
			return DrawCalls(command, pass, calls, picture, clip, instances, grown);
		};
		// In the order of `Draw`.
		const bool grassed = Inner->Turf.Draws(picture);
		if (!wooded && !grassed) return draw(Picture, Inner->Drawn, Shown->List.Table);
		uint32_t calls = 0;
		if (Inner->Woods.Draws(picture)) {
			BindWoods(command, pass);
			calls += draw(WoodsPicture, Inner->Woods, Inner->TurfTable, true);
		}
		state.Graphics.Bind(pass, PictureDepth, formats);
		calls += DrawCalls(command, pass, Inner->Drawn, picture, clip, Shown->List.Table);
		if (grassed) {
			state.Graphics.Bind(pass, PictureTurfDepth, formats);
			BindCover(state, command, pass, turfed.Colours, turfed.Turf);
			calls += DrawCalls(command, pass, Inner->Turf, picture, clip, Inner->TurfTable);
		}
		if (wooded) {
			calls += draw(WoodedPictureSeen, Inner->Drawn, Shown->List.Table, true, true);
			calls += draw(PictureSeen, Inner->Drawn, Shown->List.Table, false, false);
		} else
			calls += draw(PictureSeen, Inner->Drawn, Shown->List.Table);
		return grassed ? calls + draw(PictureTurfSeen, Inner->Turf, Inner->TurfTable) : calls;
	}

	uint32_t TerrainDevice::DrawPictureDepth(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		SDL_GPURenderPass *pass,
		size_t picture,
		TargetFormats formats
	) {
		if (!DrawsPicture(picture)) return 0;
		state.Graphics.Bind(pass, Shadow, formats);
		return DrawCalls(
			command,
			pass,
			Inner->Drawn,
			picture,
			PassClip::OfOwnDepth(Inner->Drawn.Looks[picture].View),
			Shown->List.Table
		);
	}

	DecalGround TerrainDevice::DetailOf(const TerrainView &ground) const {
		if (Shown == nullptr) return {};
		const float reach = Morph.x * ground.Ground.VoxelSize * Slides[0].x;
		return {
			.Eye = {Eye.x, Eye.y, Eye.z},
			.Whole = reach * Morph.y,
			.Coarse = reach,
			.VoxelSize = ground.Ground.VoxelSize
		};
	}

	uint32_t TerrainDevice::DrawMask(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		SDL_GPURenderPass *pass,
		std::optional<size_t> picture,
		const glm::mat4 &viewProjection,
		uint8_t mark,
		const core::AABB &within,
		TargetFormats formats
	) {
		if (Mask == nullptr || !(picture ? DrawsPicture(*picture) : Draws(TerrainEye::Camera))) return 0;
		state.Graphics.Bind(pass, Mask, formats);
		const glm::vec4 value{float(mark) / 255.0f, 0.0f, 0.0f, 0.0f};
		SDL_PushGPUFragmentUniformData(command, 0, &value, sizeof(value));
		const Calls &calls = picture ? Inner->Drawn : Shown->List.Own[size_t(TerrainEye::Camera)];
		const size_t look = picture.value_or(0);
		const PassClip fromEye =
			PassClip::OfScene(picture ? Inner->Drawn.Looks[look].View : FromEye(viewProjection));
		// Marks lie on a few chunks out of thousands. Those are drawn one by one, or all
		// at once when they are many.
		constexpr size_t MOST_ALONE = 64;
		const glm::vec3 low = TerrainVector(within.Minimum) - Eye, high = TerrainVector(within.Maximum) - Eye;
		std::array<std::pair<uint32_t, const SDL_GPUIndexedIndirectDrawCommand *>, MOST_ALONE> alone{};
		size_t count = 0;
		for (const Run &run : calls.RunsOf(look))
			for (const auto &row : std::span(calls.Rows).subspan(run.First, run.Count)) {
				const TerrainSight::Box box = Shown->List.Sight.BoxOf(row.first_instance, Zero);
				if (glm::any(glm::greaterThan(box[0], high)) || glm::any(glm::lessThan(box[1], low)))
					continue;
				if (count == MOST_ALONE)
					return DrawCalls(command, pass, calls, look, fromEye, Shown->List.Table);
				alone[count++] = {run.Block, &row};
			}
		PushDraw(command, fromEye, calls.Looks[look].Above);
		for (size_t index = 0; index < count; ++index) {
			const auto &[block, row] = alone[index];
			if (index == 0 || alone[index - 1].first != block) BindBlock(pass, block, Shown->List.Table);
			SDL_DrawGPUIndexedPrimitives(
				pass, row->num_indices, 1, row->first_index, row->vertex_offset, row->first_instance
			);
		}
		return uint32_t(count);
	}

	// --- The renderer's own ---------------------------------------------------

	void TerrainDevice::Forget(RendererAccess::Impl &state, uint64_t world, const core::Name &name) {
		std::erase_if(Grounds, [&](auto &entry) {
			if (entry.second->World != world || entry.second->Name != name) return false;
			LetGo(state, std::move(entry.second));
			return true;
		});
		std::erase_if(Covers, [&](auto &entry) {
			if (entry.second.World != world || entry.second.Name != name) return false;
			DropCover(state, entry.second);
			return true;
		});
	}

	void TerrainDevice::Release(RendererAccess::Impl &state) {
		for (auto &[key, held] : Grounds)
			DropHeld(state, *held);
		Grounds.clear();
		for (Block &block : Blocks)
			for (SDL_GPUBuffer **const buffer : {&block.Vertices, &block.Indices})
				if (*buffer != nullptr) gpu::ReleaseBuffer(state.Device, std::exchange(*buffer, nullptr));
		for (auto &[key, cover] : Covers)
			DropCover(state, cover);
		Covers.clear();
		if (Blank != nullptr) gpu::ReleaseTexture(state.Device, std::exchange(Blank, nullptr));
		Rivers.Release(state.Device);
		RoundRivers.Release(state.Device);
		Climates.Release(state.Device);
		WoodPages.Release(state.Device);
		// The pipelines go with their recipes.
		Making.reset();
		for (SDL_GPUSampler **const sampler : {&Tiled, &Smooth})
			if (*sampler != nullptr) SDL_ReleaseGPUSampler(state.Device, std::exchange(*sampler, nullptr));
		for (SDL_GPUTransferBuffer **const buffer : {&Staging, &Burst})
			if (*buffer != nullptr) gpu::ReleaseTransferBuffer(state.Device, std::exchange(*buffer, nullptr));
	}

	void ReleaseTerrain(RendererAccess::Impl &state) {
		for (std::shared_ptr<TerrainDevice> *const device : {&state.Terrain, &state.PaintedWater}) {
			if (*device == nullptr) continue;
			(*device)->Release(state);
			device->reset();
		}
	}

	void ForgetTerrain(RendererAccess::Impl &state, uint64_t world, const core::Name &name) {
		for (const std::shared_ptr<TerrainDevice> &device : {state.Terrain, state.PaintedWater})
			if (device != nullptr) device->Forget(state, world, name);
	}

	void SettleTerrain(TerrainDevice *terrain, bool submitted) {
		if (terrain != nullptr) terrain->Settle(submitted);
	}

	uint64_t TerrainMotionSignature(const RendererAccess::Impl &state, double seconds) {
		const auto arrives = [&](const std::shared_ptr<TerrainDevice> &device) {
			return device != nullptr && device->Arriving(state.FrameCounter);
		};
		return arrives(state.Terrain) || arrives(state.PaintedWater) ? std::bit_cast<uint64_t>(seconds) | 1
																	 : 0;
	}
}
