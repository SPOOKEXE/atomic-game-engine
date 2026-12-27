// The `water-simulate`, `water-surface`, `water-motion` and `water-underwater` nodes.
//
// `water-simulate` steps the cells of each simulated body up to the water clock,
// once a frame for a world however many views look at it. It carries what the waves of a
// shore left behind on as often.
// `water-surface` runs over the lit scene, before the sky: it darkens the wet
// band along each shore, copies the image and its linear depth, and draws every
// surface with the copies to bend, absorb and mirror. The surface goes into the
// hardware depth and the linear depth too, so what follows treats it as solid.
// `water-motion` draws the surfaces again, only for an upscaler: where they move by
// themselves, and how far each went on the screen.
// `water-underwater` runs after blending and only while the eye is under a
// surface: one full-screen draw takes away what the water absorbs, a second adds
// what it scatters back.
//
// Mirrors, doorways and wormhole cubes draw the world themselves, with no copies to
// read. `DrawWaterPicture` puts a plainer surface on the same waves into their pass.

#include "RenderTypes.hpp"
#include "RendererAccess.hpp"
#include "SceneDepth.hpp"
#include "capture/ViewRecording.hpp"
#include "pipeline/RenderCounters.hpp"
#include "terrain/TerrainDevice.hpp"
#include "upscale/TemporalViews.hpp"
#include "water/WaterGpu.hpp"
#include "weather/RainGpu.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>

#include <algorithm>
#include <array>
#include <numeric>
#include <optional>

namespace engine::render {
	namespace {
		using core::Vector3;

		// Metres over a surface an eye may still have the lens in it: no near plane
		// reaches further.
		constexpr float LENS_REACH = 0.5f;

		// Seconds in one step of a simulated body, as the authority steps it; the most
		// steps a frame takes; and seconds behind the clock at which it stops trying to
		// catch up.
		//@{
		constexpr float CELL_STEP_SECONDS = 1.0f / 60.0f;
		constexpr int32_t MAX_CELL_STEPS = 4;
		constexpr double CELLS_LOST_SECONDS = 0.25;
		//@}
		// Share of the way to the authority's depth a cell goes in one step: a third of
		// a second to close most of a gap, so a tile never shows where it landed.
		constexpr float CELL_STEER = 0.05f;

		// The surface in mirrors, doorways and wormhole cubes, as profiles name it.
		const core::Name PICTURE_PASS("water-pictures");

		// The images `water-waves.glsl` reads: the shore map of a body and the one before it.
		constexpr uint32_t SHORE_IMAGES = 2;
		// Behind them, where foam is drawn: what the waves left.
		constexpr uint32_t MEMORY_IMAGES = 2;

		struct UnderwaterStep {
			glm::vec4 Pass{};
		};

		constexpr SDL_GPUColorTargetBlendState
		Blend(SDL_GPUBlendFactor source, SDL_GPUBlendFactor destination) {
			return {
				.src_color_blendfactor = source,
				.dst_color_blendfactor = destination,
				.color_blend_op = SDL_GPU_BLENDOP_ADD,
				.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO,
				.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE,
				.alpha_blend_op = SDL_GPU_BLENDOP_ADD,
				.color_write_mask = 0,
				.enable_blend = true,
				.enable_color_write_mask = false,
				.padding1 = 0,
				.padding2 = 0,
			};
		}
		// Multiplies what is there.
		constexpr SDL_GPUColorTargetBlendState DARKEN =
			Blend(SDL_GPU_BLENDFACTOR_ZERO, SDL_GPU_BLENDFACTOR_SRC_COLOR);
		// Metres of wash from which a trough bares flat ground, twice `LEVEL_LEAST` in
		// water-level.glsl.
		constexpr float LEAST_SHALLOW_WASH = 0.1f;

		// Adds light and keeps the share of the picture that alpha says.
		constexpr SDL_GPUColorTargetBlendState COVER =
			Blend(SDL_GPU_BLENDFACTOR_ONE, SDL_GPU_BLENDFACTOR_SRC_ALPHA);
		constexpr SDL_GPUColorTargetBlendState ADD = Blend(SDL_GPU_BLENDFACTOR_ONE, SDL_GPU_BLENDFACTOR_ONE);

		// The surface and shore pipelines, once.
		bool EnsureSurfacePipelines(
			RendererAccess::Impl &state,
			WaterResources &water,
			SDL_GPUTextureFormat lit,
			SDL_GPUTextureFormat depth
		) {
			if (water.SurfaceTried) return water.Surface != nullptr && water.Shore != nullptr;
			water.SurfaceTried = true;
			SDL_GPUShader *vertex =
				state.LoadShader("water-surface.vert", SDL_GPU_SHADERSTAGE_VERTEX, SHORE_IMAGES, 3, 2);
			SDL_GPUShader *fragment = state.LoadShader(
				"water-surface.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 4 + SHORE_IMAGES + MEMORY_IMAGES, 4
			);
			if (vertex != nullptr && fragment != nullptr) {
				std::array<SDL_GPUColorTargetDescription, 2> targets{};
				targets[0].format = lit;
				// A river's mouth fades into the water it opens into. All else is solid.
				targets[0].blend_state =
					Blend(SDL_GPU_BLENDFACTOR_SRC_ALPHA, SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA);
				targets[1].format = SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
				SDL_GPUGraphicsPipelineCreateInfo info{};
				info.vertex_shader = vertex;
				info.fragment_shader = fragment;
				info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
				info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
				// Seen from both sides.
				info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
				info.depth_stencil_state.enable_depth_test = true;
				info.depth_stencil_state.enable_depth_write = true;
				info.depth_stencil_state.compare_op = SceneDepth::NEARER;
				info.target_info.color_target_descriptions = targets.data();
				info.target_info.num_color_targets = static_cast<Uint32>(targets.size());
				info.target_info.has_depth_stencil_target = true;
				info.target_info.depth_stencil_format = depth;
				water.Surface = state.Graphics.Create(info);
			}
			state.Graphics.ReleaseShader(vertex);
			state.Graphics.ReleaseShader(fragment);

			// A box of its own for what still water wets, for what waves do, and for what stays
			// under water between them.
			struct Boxed {
				TargetPipeline *Made;
				const char *Fragment;
				uint32_t Samplers, Blocks, Buffers;
				SDL_GPUColorTargetBlendState Blending;
			};
			for (const Boxed &boxed : {
					 Boxed{&water.Shore, "water-shore.frag", 1, 2, 1, DARKEN},
					 Boxed{
						 &water.ShoreGround,
						 "water-shore-ground.frag",
						 3 + SHORE_IMAGES + MEMORY_IMAGES,
						 4,
						 0,
						 COVER
					 },
					 Boxed{&water.Shallow, "water-shallow.frag", 3 + SHORE_IMAGES, 4, 0, COVER},
				 }) {
				vertex = state.LoadShader("water-shore.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 2, 1);
				fragment = state.LoadShader(
					boxed.Fragment, SDL_GPU_SHADERSTAGE_FRAGMENT, boxed.Samplers, boxed.Blocks, boxed.Buffers
				);
				if (vertex == nullptr || fragment == nullptr) {
					state.Graphics.ReleaseShader(vertex);
					state.Graphics.ReleaseShader(fragment);
					continue;
				}
				SDL_GPUColorTargetDescription target{};
				target.format = lit;
				target.blend_state = boxed.Blending;
				SDL_GPUGraphicsPipelineCreateInfo info{};
				info.vertex_shader = vertex;
				info.fragment_shader = fragment;
				info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
				info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
				// The far faces of the box, which an eye inside it sees too.
				info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_FRONT;
				info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
				info.target_info.color_target_descriptions = &target;
				info.target_info.num_color_targets = 1;
				*boxed.Made = state.Graphics.Create(info);
				state.Graphics.ReleaseShader(vertex);
				state.Graphics.ReleaseShader(fragment);
			}
			if (water.Surface == nullptr || water.Shore == nullptr || water.ShoreGround == nullptr ||
				water.Shallow == nullptr)
				ENGINE_ERROR("water surface pipelines: {}", SDL_GetError());
			return water.Surface != nullptr && water.Shore != nullptr;
		}

		// `water-picture.frag`'s pipeline, once.
		bool EnsurePicturePipeline(RendererAccess::Impl &state, WaterResources &water) {
			if (std::exchange(water.PictureTried, true)) return water.Picture != nullptr;
			SDL_GPUShader *vertex =
				state.LoadShader("water-surface.vert", SDL_GPU_SHADERSTAGE_VERTEX, SHORE_IMAGES, 3, 2);
			SDL_GPUShader *fragment = state.LoadShader(
				"water-picture.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 2 + SHORE_IMAGES + MEMORY_IMAGES, 4
			);
			if (vertex != nullptr && fragment != nullptr) {
				SDL_GPUColorTargetDescription target{};
				target.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
				target.blend_state = Blend(SDL_GPU_BLENDFACTOR_ONE, SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA);
				// A picture's alpha says where anything was drawn.
				target.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
				target.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
				SDL_GPUGraphicsPipelineCreateInfo info{};
				info.vertex_shader = vertex;
				info.fragment_shader = fragment;
				info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
				info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
				info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
				info.depth_stencil_state.enable_depth_test = true;
				info.depth_stencil_state.enable_depth_write = true;
				info.depth_stencil_state.compare_op = SceneDepth::NEARER;
				info.target_info.color_target_descriptions = &target;
				info.target_info.num_color_targets = 1;
				info.target_info.has_depth_stencil_target = true;
				info.target_info.depth_stencil_format = state.DepthFormat;
				water.Picture = state.Graphics.Create(info);
			}
			state.Graphics.ReleaseShader(vertex);
			state.Graphics.ReleaseShader(fragment);
			if (water.Picture == nullptr) ENGINE_ERROR("water picture pipeline: {}", SDL_GetError());
			return water.Picture != nullptr;
		}

		// `water-motion.frag`'s pipeline, once.
		bool EnsureMotionPipeline(
			RendererAccess::Impl &state, WaterResources &water, std::span<const SDL_GPUTextureFormat> formats
		) {
			if (std::exchange(water.MotionTried, true)) return water.Motion != nullptr;
			SDL_GPUShader *vertex =
				state.LoadShader("water-surface.vert", SDL_GPU_SHADERSTAGE_VERTEX, SHORE_IMAGES, 3, 2);
			SDL_GPUShader *fragment =
				state.LoadShader("water-motion.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 1 + SHORE_IMAGES, 4);
			if (vertex != nullptr && fragment != nullptr) {
				std::array<SDL_GPUColorTargetDescription, 2> targets{};
				for (size_t index = 0; index < formats.size(); ++index)
					targets[index].format = formats[index];
				SDL_GPUGraphicsPipelineCreateInfo info{};
				info.vertex_shader = vertex;
				info.fragment_shader = fragment;
				info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
				info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
				info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
				info.target_info.color_target_descriptions = targets.data();
				info.target_info.num_color_targets = static_cast<Uint32>(formats.size());
				water.Motion = state.Graphics.Create(info);
			}
			state.Graphics.ReleaseShader(vertex);
			state.Graphics.ReleaseShader(fragment);
			if (water.Motion == nullptr) ENGINE_ERROR("water motion pipeline: {}", SDL_GetError());
			return water.Motion != nullptr;
		}

		Vector3 LensOf(const PbrUniforms &uniforms) {
			return {uniforms.Eye.x, uniforms.Eye.y, uniforms.Eye.z};
		}

		// The rows of the world `source` shows, which has some.
		WaterSet &WorldOf(WaterResources &water, const View &source) {
			return water.Worlds
				.find((source.ParticleWorldName.IsValid() ? source.ParticleWorldName : source.WorldName).Id())
				->second;
		}

		// What the shaders size water by, for a picture `height` pixels high: x the metres a
		// pixel covers a metre from the eye, and y how far off all water counts as in a
		// flat picture, whose eye stands far behind it, or 0.
		glm::vec2
		PixelMetres(const glm::mat4 &viewProjection, const Vector3 &eye, uint32_t height, bool flat) {
			// Set by eye with a 70 degree lens, where a pixel is 1.4 over the height.
			constexpr float LENS_70 = 1.2f;
			const float pixel = LENS_70 / static_cast<float>(height);
			if (flat) return {pixel, WaterEye(viewProjection, eye, 0.0f, true).Y};
			const glm::vec3 up{viewProjection[0][1], viewProjection[1][1], viewProjection[2][1]};
			return {pixel * 2.0f / (1.4f * glm::length(up)), 0.0f};
		}

		WaterViewRow ViewRow(
			const PbrUniforms &uniforms,
			const glm::mat4 &viewProjection,
			const WaterSet &set,
			const TerrainDevice *terrain
		) {
			WaterViewRow view;
			view.ViewProjection = PassClip::OfScene(viewProjection);
			view.InverseViewProjection = uniforms.InverseViewProjection;
			view.LightViewProjection = uniforms.LightViewProjection;
			view.Eye = {uniforms.Eye.x, uniforms.Eye.y, uniforms.Eye.z, set.Seconds};
			view.CameraDepth = uniforms.CameraDepth;
			view.Sun = uniforms.Direction;
			view.SunColour = uniforms.Direct;
			view.Ambient = uniforms.Ambient + uniforms.OutdoorAmbient;
			view.Shadow = uniforms.Shadow;
			view.FogColour = uniforms.FogColour;
			view.Fog = uniforms.Fog;
			view.Wind = {0.0f, 0.0f, static_cast<float>(set.WakeCount), 0.0f};
			if (terrain != nullptr) view.Paint = terrain->RiverSwitch();
			return view;
		}

		// The water the lens is in or just over. With parallel rays the lens is as large as
		// the picture, so its middle and its corners are asked, and only what is in the
		// water of them counts.
		std::optional<water::WaterSample>
		LensWater(const WaterSet &set, const glm::vec4 &eye, const glm::mat4 &viewProjection) {
			const auto at = [&](const Vector3 &place) {
				auto water = set.Field.At(place);
				if (water && place.Y >= water->Height + LENS_REACH) water.reset();
				return water;
			};
			if (HasEye(viewProjection)) return at({eye.x, eye.y, eye.z});
			const glm::mat4 back = glm::inverse(viewProjection);
			for (const glm::vec2 corner : {glm::vec2{0, 0}, {-1, -1}, {1, -1}, {-1, 1}, {1, 1}}) {
				const glm::vec4 place = back * glm::vec4{corner.x, corner.y, 0.0f, 1.0f};
				if (auto water = at({place.x / place.w, place.y / place.w, place.z / place.w})) return water;
			}
			return std::nullopt;
		}

		// Runs `draw(run, row)` for what a view sees of the river that is body `index`, with
		// the body's row filled in for that run.
		template <typename Draw>
		void EachRun(
			const WaterSet &set,
			size_t index,
			const glm::mat4 &viewProjection,
			const Vector3 &eye,
			bool flat,
			const Draw &draw
		) {
			const auto river = std::ranges::find(set.Rivers, index, &WaterRiver::Body);
			WaterBodyRow row = set.Bodies[index].Row;
			uint32_t joined = UINT32_MAX;
			for (const RiverRun &run : RunsInView(set, *river, viewProjection, eye, flat)) {
				if (std::exchange(joined, run.Stretch) != run.Stretch)
					row.Joins = JoinsOf(set.Bodies, set.Field, *river, run.Stretch);
				row.Rows = {
					static_cast<float>(run.Steps + 1),
					static_cast<float>(run.Quads[0]),
					static_cast<float>(run.Quads[1]),
					static_cast<float>(run.FirstRow)
				};
				draw(run, row);
			}
		}

		// Puts the shore of `body` into `row` and its images behind the first
		// `firstImage` samplers of the fragment shader.
		void BindShore(
			SDL_GPURenderPass *pass,
			const WaterResources &water,
			const water::CompiledWater &body,
			SDL_GPUSampler *sampler,
			uint32_t firstImage,
			bool forVertices,
			WaterBodyRow &row
		) {
			std::array<SDL_GPUTexture *, SHORE_IMAGES> images{};
			row.Shore = water.ShoreRowOf(body.Shore, images);
			const std::array<SDL_GPUTextureSamplerBinding, SHORE_IMAGES> bound{
				SDL_GPUTextureSamplerBinding{images[0], sampler},
				SDL_GPUTextureSamplerBinding{images[1], sampler}
			};
			if (forVertices) SDL_BindGPUVertexSamplers(pass, 0, bound.data(), SHORE_IMAGES);
			SDL_BindGPUFragmentSamplers(pass, firstImage, bound.data(), SHORE_IMAGES);
		}

		// Puts what waves left on the shore of `body` behind the first `firstImage` samplers
		// of the fragment shader.
		void BindShoreLeft(
			SDL_GPURenderPass *pass,
			const WaterResources &water,
			const WaterSet &set,
			ecs::Entity body,
			SDL_GPUSampler *sampler,
			uint32_t firstImage
		) {
			const ShoreLeft images = water.ShoreLeftOf(set, body);
			const std::array<SDL_GPUTextureSamplerBinding, MEMORY_IMAGES> bound{
				SDL_GPUTextureSamplerBinding{images[0], sampler},
				SDL_GPUTextureSamplerBinding{images[1], sampler}
			};
			SDL_BindGPUFragmentSamplers(pass, firstImage, bound.data(), MEMORY_IMAGES);
		}

		// Draws every body in sight of `view` into `pass`, whose pipeline, viewport, fourth
		// fragment block and first `ownImages` samplers are set. Rivers last, over the water
		// their mouths fade into.
		//
		// @param viewProjection The matrix `view` was made of.
		// @param smooth For what waves left on a shore, or null for a shader without foam.
		void DrawSurfaces(
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			const WaterResources &water,
			const WaterSet &set,
			const WaterViewRow &view,
			const glm::mat4 &viewProjection,
			SDL_GPUSampler *nearest,
			SDL_GPUSampler *smooth,
			uint32_t ownImages,
			FrameResult &result
		) {
			const Vector3 eye{view.Eye.x, view.Eye.y, view.Eye.z};
			const bool flat = view.Images.w > 0.0f;
			SDL_GPUBuffer *const sections = set.SectionRows != nullptr ? set.SectionRows : water.NoRows;
			const auto bindRows = [&](SDL_GPUBuffer *cells) {
				const std::array<SDL_GPUBuffer *, 2> rows{sections, cells};
				SDL_BindGPUVertexStorageBuffers(pass, 0, rows.data(), static_cast<uint32_t>(rows.size()));
			};
			bindRows(water.NoRows);
			const SDL_GPUBufferBinding indices{water.GridIndices, 0};
			SDL_BindGPUIndexBuffer(pass, &indices, SDL_GPU_INDEXELEMENTSIZE_32BIT);
			SDL_PushGPUVertexUniformData(command, 0, &view, sizeof(view));
			SDL_PushGPUFragmentUniformData(command, 0, &view, sizeof(view));
			uint64_t surfaces = 0, draws = 0, triangles = 0;
			std::vector<size_t> order(set.Bodies.size());
			std::iota(order.begin(), order.end(), size_t{0});
			std::ranges::stable_partition(order, [&](size_t index) {
				return set.Bodies[index].Kind != WaterKind::River;
			});
			for (const size_t index : order) {
				const WaterDraw &draw = set.Bodies[index];
				if (!WaterInView(draw.Bounds, viewProjection, eye, flat)) continue;
				WaterBodyRow row = draw.Row;
				const bool river = draw.Kind == WaterKind::River, simulated = draw.Kind == WaterKind::Cells;
				const size_t grid =
					river || simulated
						? 0
						: PlaceWaterGrid(row, draw.Kind, WaterEye(viewProjection, eye, row.Place.y, flat));
				BindShore(pass, water, set.Field.Bodies[index], nearest, ownImages, true, row);
				if (smooth != nullptr)
					BindShoreLeft(
						pass, water, set, set.Field.Bodies[index].Body, smooth, ownImages + SHORE_IMAGES
					);
				SDL_PushGPUVertexUniformData(command, 2, draw.Waves.data(), sizeof(draw.Waves));
				SDL_PushGPUFragmentUniformData(command, 2, draw.Waves.data(), sizeof(draw.Waves));
				if (river) {
					uint32_t drawn = 0;
					EachRun(
						set,
						index,
						viewProjection,
						eye,
						flat,
						[&](const RiverRun &run, const WaterBodyRow &piece) {
							SDL_PushGPUVertexUniformData(command, 1, &piece, sizeof(piece));
							SDL_PushGPUFragmentUniformData(command, 1, &piece, sizeof(piece));
							const uint32_t corners = run.Steps * run.Quads[0] * run.Quads[1] * 6u;
							SDL_DrawGPUPrimitives(pass, corners, 1, 0, 0);
							triangles += corners / 3u;
							drawn++;
						}
					);
					surfaces += drawn > 0 ? 1 : 0;
					draws += drawn;
					continue;
				}
				SDL_PushGPUVertexUniformData(command, 1, &row, sizeof(row));
				SDL_PushGPUFragmentUniformData(command, 1, &row, sizeof(row));
				uint32_t corners;
				if (simulated) {
					const auto cells =
						std::ranges::find(set.Cells, set.Field.Bodies[index].Body, &WaterCells::Body);
					corners = static_cast<uint32_t>((cells->CellsX - 1) * (cells->CellsZ - 1)) * 6u;
					bindRows(cells->Drawn);
					SDL_DrawGPUPrimitives(pass, corners, 1, 0, 0);
				} else {
					corners = WATER_GRID_SIDES[grid] * WATER_GRID_SIDES[grid] * 6u;
					SDL_DrawGPUIndexedPrimitives(pass, corners, 1, water.GridFirst[grid], 0, 0);
				}
				surfaces++;
				draws++;
				triangles += corners / 3u;
			}
			result.DrawCalls += static_cast<uint32_t>(draws);
			result.Triangles += triangles;
			Count(RenderCounter::WaterSurfaces, surfaces);
			Count(RenderCounter::WaterTriangles, triangles);
		}
	}

	const WaterSet *ViewRecording::WaterOf() const {
		if (!State->Water) return nullptr;
		const View &source = *Input.Source;
		const WaterSet *set = State->Water->Find(
			source.ParticleWorldName.IsValid() ? source.ParticleWorldName : source.WorldName
		);
		return set == nullptr || set->Bodies.empty() ? nullptr : set;
	}

	bool ViewRecording::WaterInSight() const {
		const WaterSet *set = WaterOf();
		if (set == nullptr) return false;
		const glm::vec4 &eye = Prepared.Uniforms.Eye;
		return std::ranges::any_of(set->Bodies, [&](const WaterDraw &draw) {
			return WaterInView(
				draw.Bounds,
				Prepared.Matrices.ViewProjection,
				{eye.x, eye.y, eye.z},
				!HasEye(Prepared.Matrices.ViewProjection)
			);
		});
	}

	bool ViewRecording::EyeInWater() const {
		const WaterSet *set = WaterOf();
		return set != nullptr && LensWater(*set, Prepared.Uniforms.Eye, Prepared.Matrices.ViewProjection);
	}

	bool ViewRecording::RecordNodeWaterSimulate(const graph::RunContext &context) {
		const View &source = *Input.Source;
		const WaterSet *seen = WaterOf();
		if (seen == nullptr || !State->Caps.HasCompute) return true;
		WaterResources &water = *State->Water;
		if (std::ranges::any_of(
				seen->Field.Bodies, [](const water::CompiledWater &body) { return body.Shore.Map != nullptr; }
			) ||
			!seen->Memories.empty()) {
			if (!std::exchange(water.RememberTried, true)) {
				water.Remember = State->LoadComputePipeline("water-shore-memory.comp", 4, 1, 2, 0, 8, 8, 3);
				if (water.Remember == nullptr) ENGINE_ERROR("water shore memory: {}", SDL_GetError());
			}
			WaterSet &shores = WorldOf(water, source);
			if (water.Remember != nullptr && State->EnsureSurfaceSampler() &&
				water.UploadShores(Live.Command, shores.Field, State->FrameCounter)) {
				ENGINE_PROFILE_CAT("water shore memory", core::ProfileCategory::Render);
				EnterNamedPass(context.Name);
				Result.ComputeDispatches += water.StepShoreMemory(
					Live.Command,
					shores,
					Prepared.Matrices.ViewProjection,
					LensOf(Prepared.Uniforms),
					State->Textures.PixelSampler(),
					State->SurfaceSampler
				);
			}
		}
		if (seen->Cells.empty()) return true;
		if (!std::exchange(water.SimulateTried, true)) {
			water.Simulate = State->LoadComputePipeline("water-simulate.comp", 0, 3, 0, 2, 8, 8);
			if (water.Simulate == nullptr) ENGINE_ERROR("water cells: {}", SDL_GetError());
		}
		if (water.Simulate == nullptr) return true;
		ENGINE_PROFILE_CAT("water cells", core::ProfileCategory::Render);
		EnterNamedPass(context.Name);
		WaterSet &set = WorldOf(water, source);
		std::vector<water::ShallowBody> bodies;
		uint64_t stepped = 0;
		for (WaterCells &cells : set.Cells) {
			const auto body = std::ranges::find(set.Field.Bodies, cells.Body, &water::CompiledWater::Body);
			const water::WaterRegion &region = *body->Cells;
			if (!water.UploadCells(Live.Command, cells, region)) {
				ENGINE_ERROR("water cells: no room for {} by {}", region.Grid.CellsX, region.Grid.CellsZ);
				continue;
			}
			const double now = set.Field.Seconds, behind = now - cells.Seconds;
			int32_t steps;
			if (cells.Seconds < 0.0 || behind < 0.0 || behind > CELLS_LOST_SECONDS) {
				steps = 1;
				cells.Seconds = now;
			} else {
				steps = std::min(
					static_cast<int32_t>(behind / static_cast<double>(CELL_STEP_SECONDS)), MAX_CELL_STEPS
				);
				cells.Seconds += steps * static_cast<double>(CELL_STEP_SECONDS);
			}
			cells.StepFrame = State->FrameCounter;
			if (steps == 0) continue;
			water::ShallowInput input;
			input.Seconds = CELL_STEP_SECONDS;
			input.Gravity = region.Gravity;
			input.Roughness = region.Roughness;
			input.Calming = region.Calming;
			input.Sources = region.Sources;
			for (const water::RegionFloater &floater : region.Floaters)
				bodies.push_back(floater.Body);
			input.Bodies = bodies;
			float deepest = 0.0f;
			for (size_t cell = 0; cell < region.Grid.Water.size(); cell++)
				if (region.HeldBy[cell] == 0) deepest = std::max(deepest, region.Grid.Water[cell]);
			Result.ComputeDispatches +=
				water.StepCells(Live.Command, cells, region.Grid, input, deepest, steps, CELL_STEER);
			bodies.clear();
			stepped += region.Grid.Water.size() * static_cast<uint64_t>(steps);
		}
		Count(RenderCounter::WaterCellSteps, stepped);
		return true;
	}

	bool ViewRecording::RecordNodeWaterSurface(const graph::RunContext &context) {
		const auto *node = Prepared.Pipeline->Graph.Find(context.Node);
		if (node == nullptr || OverpaintIdle(*node)) return true;
		const Impl::NamedTexture lit = ReadPort(context, core::Name("colour"));
		const Impl::NamedTexture depth = ReadPort(context, core::Name("depth"));
		const Impl::NamedTexture linear = ReadPort(context, core::Name("linear-depth"));
		if (!lit.IsValid() || !depth.IsValid() || !linear.IsValid()) return true;
		ENGINE_PROFILE_CAT("water surface", core::ProfileCategory::Render);
		WaterResources &water = *State->Water;
		// One draw writes all three, so they have to be the same picture.
		if (lit.Width != depth.Width || lit.Height != depth.Height || lit.Width != linear.Width ||
			lit.Height != linear.Height || linear.Format != SDL_GPU_TEXTUREFORMAT_R32_FLOAT) {
			if (!std::exchange(water.MismatchReported, true))
				ENGINE_WARN(
					"water is not drawn: its lit image is {}x{}, its depth {}x{} and its linear depth {}x{}",
					lit.Width,
					lit.Height,
					depth.Width,
					depth.Height,
					linear.Width,
					linear.Height
				);
			return true;
		}
		if (!EnsureSurfacePipelines(*State, water, lit.Format, depth.Format)) return true;
		WaterScratch *scratch = water.EnsureScratch(lit.Width, lit.Height, lit.Format, State->FrameCounter);
		if (scratch == nullptr) {
			ENGINE_ERROR("water: could not allocate {}x{} copies", lit.Width, lit.Height);
			return true;
		}
		EnterNamedPass(context.Name);
		const View &source = *Input.Source;
		WaterSet &set = WorldOf(water, source);
		if (!water.EnsureBuffers(Live.Command) ||
			!water.UploadSections(
				Live.Command,
				set,
				Prepared.Matrices.ViewProjection,
				LensOf(Prepared.Uniforms),
				State->FrameCounter
			) ||
			!water.UploadShores(Live.Command, set.Field, State->FrameCounter) ||
			!State->EnsureSurfaceSampler())
			return true;
		for (WaterCells &cells : set.Cells) {
			// Stepped this frame, or drawn as it was sent.
			if (cells.StepFrame == State->FrameCounter) continue;
			const auto body = std::ranges::find(set.Field.Bodies, cells.Body, &water::CompiledWater::Body);
			if (!water.UploadDrawnCells(Live.Command, cells, *body->Cells)) return true;
		}
		for (SDL_GPUTexture *drawn : {lit.Texture, depth.Texture, linear.Texture})
			InvalidateBackgroundTexture(drawn, context.Kind);

		const Impl::NamedTexture environment = ReadPort(context, core::Name("environment"));
		const Impl::NamedTexture shadow = ReadPort(context, core::Name("shadow"));
		const glm::mat4 &viewProjection = Prepared.Matrices.ViewProjection;
		WaterViewRow view = ViewRow(Prepared.Uniforms, viewProjection, set, State->Terrain.get());
		view.Screen = {
			1.0f / static_cast<float>(lit.Width),
			1.0f / static_cast<float>(lit.Height),
			Prepared.Uniforms.Planes.y,
			Prepared.Uniforms.Planes.x
		};
		view.Wind.x = Prepared.Refuses(scene::RenderFeature::Reflections) ? 1.0f : 0.0f;
		view.Wind.y = Prepared.Refuses(scene::RenderFeature::Refraction) ? 1.0f : 0.0f;
		const RainWorld *rain = State->ActiveRain;
		const glm::vec2 pixel = PixelMetres(
			viewProjection, {view.Eye.x, view.Eye.y, view.Eye.z}, lit.Height, !HasEye(viewProjection)
		);
		view.Images = {
			environment.IsValid() ? 1.0f : 0.0f, rain != nullptr ? rain->Rate : 0.0f, pixel.x, pixel.y
		};
		if (!shadow.IsValid()) view.Shadow.x = 0.0f;
		const Vector3 eye{view.Eye.x, view.Eye.y, view.Eye.z};
		const bool flat = view.Images.w > 0.0f;
		const SDL_GPUViewport viewport{
			0, 0, static_cast<float>(lit.Width), static_cast<float>(lit.Height), 0, 1
		};
		SDL_GPUSampler *const nearest = State->Textures.PixelSampler();
		SDL_GPUSampler *const smooth = State->Textures.Sampler();
		SDL_GPUBuffer *const sections = set.SectionRows != nullptr ? set.SectionRows : water.NoRows;

		SDL_GPUColorTargetInfo colour{};
		colour.texture = lit.Texture;
		colour.load_op = SDL_GPU_LOADOP_LOAD;
		colour.store_op = SDL_GPU_STOREOP_STORE;
		// The row to draw a box round the water line of a body with. That of a sea goes with
		// the eye.
		const auto boxOf = [&](const WaterDraw &draw) {
			WaterBodyRow row = draw.Row;
			if (draw.Kind != WaterKind::Ocean) return row;
			const Vector3 over = WaterEye(viewProjection, eye, row.Place.y, flat);
			row.Place.x = over.X;
			row.Place.z = over.Z;
			row.Axes = {1.0f, 0.0f, 0.0f, 1.0f};
			row.Extent.x = row.Extent.y = OCEAN_REACH_METRES;
			return row;
		};
		const auto shoreless = [](const WaterDraw &draw) { return draw.Row.Look.w <= 0.0f; };
		if (!std::ranges::all_of(set.Bodies, shoreless)) {
			SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(Live.Command, &colour, 1, nullptr);
			if (pass == nullptr) return false;
			State->Graphics.Bind(pass, water.Shore, PackTargetFormats(lit.Format));
			SDL_SetGPUViewport(pass, &viewport);
			const SDL_GPUTextureSamplerBinding sampled{linear.Texture, nearest};
			SDL_BindGPUFragmentSamplers(pass, 0, &sampled, 1);
			SDL_BindGPUFragmentStorageBuffers(pass, 0, &sections, 1);
			SDL_BindGPUVertexStorageBuffers(pass, 0, &sections, 1);
			SDL_PushGPUVertexUniformData(Live.Command, 0, &view, sizeof(view));
			SDL_PushGPUFragmentUniformData(Live.Command, 0, &view, sizeof(view));
			for (size_t index = 0; index < set.Bodies.size(); index++) {
				const WaterDraw &draw = set.Bodies[index];
				if (shoreless(draw) || !WaterInView(draw.Bounds, viewProjection, eye, flat)) continue;
				const auto box = [&](uint32_t pieces, const WaterBodyRow &row) {
					SDL_PushGPUVertexUniformData(Live.Command, 1, &row, sizeof(row));
					SDL_PushGPUFragmentUniformData(Live.Command, 1, &row, sizeof(row));
					SDL_DrawGPUPrimitives(pass, 36, pieces, 0, 0);
					++Result.DrawCalls;
				};
				if (draw.Kind == WaterKind::River) {
					EachRun(
						set,
						index,
						viewProjection,
						eye,
						flat,
						[&](const RiverRun &run, const WaterBodyRow &row) { box(run.Steps, row); }
					);
					continue;
				}
				WaterBodyRow row = boxOf(draw);
				const water::CompiledWater &body = set.Field.Bodies[index];
				std::array<SDL_GPUTexture *, SHORE_IMAGES> images{};
				if (water.ShoreGround != nullptr && water.RemembersShore(set, body.Body))
					row.Shore = water.ShoreRowOf(body.Shore, images);
				box(1, row);
			}
			SDL_EndGPURenderPass(pass);
		}
		const std::array<SDL_GPUTextureSamplerBinding, 4> samplers{
			SDL_GPUTextureSamplerBinding{scratch->Lit, smooth},
			SDL_GPUTextureSamplerBinding{scratch->Depth, nearest},
			SDL_GPUTextureSamplerBinding{
				environment.IsValid() ? environment.Texture : State->FallbackTexture, smooth
			},
			SDL_GPUTextureSamplerBinding{
				shadow.IsValid() ? shadow.Texture : State->FallbackTexture,
				State->ShadowSampler != nullptr ? State->ShadowSampler : nearest
			},
		};
		if (water.ShoreGround != nullptr && !set.Memories.empty()) {
			SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(Live.Command, &colour, 1, nullptr);
			if (pass == nullptr) return false;
			State->Graphics.Bind(pass, water.ShoreGround, PackTargetFormats(lit.Format));
			SDL_SetGPUViewport(pass, &viewport);
			SDL_BindGPUVertexStorageBuffers(pass, 0, &sections, 1);
			SDL_PushGPUVertexUniformData(Live.Command, 0, &view, sizeof(view));
			SDL_PushGPUFragmentUniformData(Live.Command, 0, &view, sizeof(view));
			SDL_PushGPUFragmentUniformData(Live.Command, 3, set.Wakes.data(), sizeof(set.Wakes));
			for (size_t index = 0; index < set.Bodies.size(); index++) {
				const water::CompiledWater &body = set.Field.Bodies[index];
				if (!water.RemembersShore(set, body.Body)) continue;
				WaterBodyRow row = set.Bodies[index].Row;
				const std::array<SDL_GPUTextureSamplerBinding, 3> own{
					SDL_GPUTextureSamplerBinding{linear.Texture, nearest}, samplers[2], samplers[3]
				};
				SDL_BindGPUFragmentSamplers(pass, 0, own.data(), static_cast<uint32_t>(own.size()));
				BindShore(pass, water, body, nearest, static_cast<uint32_t>(own.size()), false, row);
				BindShoreLeft(
					pass,
					water,
					set,
					body.Body,
					State->SurfaceSampler,
					static_cast<uint32_t>(own.size()) + SHORE_IMAGES
				);
				const core::AABB bounds = ShoreBoundsOf(row, *body.Shore.Map);
				WaterBodyRow box = row;
				box.Place.x = 0.5f * (bounds.Minimum.X + bounds.Maximum.X);
				box.Place.z = 0.5f * (bounds.Minimum.Z + bounds.Maximum.Z);
				box.Axes = {1.0f, 0.0f, 0.0f, 1.0f};
				box.Extent.x = 0.5f * (bounds.Maximum.X - bounds.Minimum.X);
				box.Extent.y = 0.5f * (bounds.Maximum.Z - bounds.Minimum.Z);
				box.Look.w = bounds.Maximum.Y - row.Place.y;
				if (!WaterInView(bounds, viewProjection, eye, flat)) continue;
				SDL_PushGPUVertexUniformData(Live.Command, 1, &box, sizeof(box));
				SDL_PushGPUFragmentUniformData(Live.Command, 1, &row, sizeof(row));
				const WaterWaveRows &waves = set.Bodies[index].Waves;
				SDL_PushGPUFragmentUniformData(Live.Command, 2, waves.data(), sizeof(waves));
				SDL_DrawGPUPrimitives(pass, 36, 1, 0, 0);
				++Result.DrawCalls;
			}
			SDL_EndGPURenderPass(pass);
		}
		const auto laps = [](const WaterDraw &draw) {
			return draw.Kind != WaterKind::River && draw.Kind != WaterKind::Cells &&
				   draw.Row.Wind.z >= LEAST_SHALLOW_WASH;
		};
		if (water.Shallow != nullptr && std::ranges::any_of(set.Bodies, laps)) {
			SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(Live.Command, &colour, 1, nullptr);
			if (pass == nullptr) return false;
			State->Graphics.Bind(pass, water.Shallow, PackTargetFormats(lit.Format));
			SDL_SetGPUViewport(pass, &viewport);
			SDL_BindGPUVertexStorageBuffers(pass, 0, &sections, 1);
			SDL_PushGPUVertexUniformData(Live.Command, 0, &view, sizeof(view));
			SDL_PushGPUFragmentUniformData(Live.Command, 0, &view, sizeof(view));
			SDL_PushGPUFragmentUniformData(Live.Command, 3, set.Wakes.data(), sizeof(set.Wakes));
			const std::array<SDL_GPUTextureSamplerBinding, 3> own{
				SDL_GPUTextureSamplerBinding{linear.Texture, nearest}, samplers[2], samplers[3]
			};
			SDL_BindGPUFragmentSamplers(pass, 0, own.data(), static_cast<uint32_t>(own.size()));
			for (size_t index = 0; index < set.Bodies.size(); index++) {
				const WaterDraw &draw = set.Bodies[index];
				if (!laps(draw) || !WaterInView(draw.Bounds, viewProjection, eye, flat)) continue;
				WaterBodyRow row = draw.Row, box = boxOf(draw);
				BindShore(
					pass,
					water,
					set.Field.Bodies[index],
					nearest,
					static_cast<uint32_t>(own.size()),
					false,
					row
				);
				box.Look.w = row.Wind.z;
				SDL_PushGPUVertexUniformData(Live.Command, 1, &box, sizeof(box));
				SDL_PushGPUFragmentUniformData(Live.Command, 1, &row, sizeof(row));
				SDL_PushGPUFragmentUniformData(Live.Command, 2, draw.Waves.data(), sizeof(draw.Waves));
				SDL_DrawGPUPrimitives(pass, 36, 1, 0, 0);
				++Result.DrawCalls;
			}
			SDL_EndGPURenderPass(pass);
		}
		{
			SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(Live.Command);
			const auto keep = [&](SDL_GPUTexture *from, SDL_GPUTexture *to) {
				const SDL_GPUTextureLocation source{from, 0, 0, 0, 0, 0}, destination{to, 0, 0, 0, 0, 0};
				SDL_CopyGPUTextureToTexture(copy, &source, &destination, lit.Width, lit.Height, 1, true);
			};
			keep(lit.Texture, scratch->Lit);
			keep(linear.Texture, scratch->Depth);
			SDL_EndGPUCopyPass(copy);
		}

		SDL_GPUColorTargetInfo distance = colour;
		distance.texture = linear.Texture;
		const std::array targets{colour, distance};
		SDL_GPUDepthStencilTargetInfo hidden = Live.DepthTarget;
		hidden.texture = depth.Texture;
		hidden.load_op = SDL_GPU_LOADOP_LOAD;
		hidden.store_op = SDL_GPU_STOREOP_STORE;
		hidden.cycle = false;
		SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(Live.Command, targets.data(), 2, &hidden);
		if (pass == nullptr) return false;
		State->Graphics.Bind(
			pass, water.Surface, PackTargetFormats(std::array{lit.Format, linear.Format}, depth.Format)
		);
		SDL_SetGPUViewport(pass, &viewport);
		SDL_BindGPUFragmentSamplers(pass, 0, samplers.data(), static_cast<uint32_t>(samplers.size()));
		SDL_PushGPUFragmentUniformData(Live.Command, 3, set.Wakes.data(), sizeof(set.Wakes));
		DrawSurfaces(
			Live.Command,
			pass,
			water,
			set,
			view,
			viewProjection,
			nearest,
			State->SurfaceSampler,
			static_cast<uint32_t>(samplers.size()),
			Result
		);
		SDL_EndGPURenderPass(pass);
		return true;
	}

	bool ViewRecording::RecordNodeWaterMotion(const graph::RunContext &context) {
		// No view that is not drawn over many frames has anything to ask here.
		if (Prepared.Temporal == nullptr || context.Writes.empty()) return true;
		const auto *node = Prepared.Pipeline->Graph.Find(context.Node);
		const Impl::NamedTexture linear = ReadPort(context, core::Name("linear-depth"));
		if (node == nullptr || !linear.IsValid()) return false;
		std::array<SDL_GPUColorTargetInfo, 2> targets{};
		std::array<SDL_GPUTextureFormat, 2> formats{};
		uint32_t count = 0;
		for (const char *const port : {"mark", "velocity"}) {
			const auto found = std::ranges::find(node->WritePorts, core::Name(port));
			if (found == node->WritePorts.end()) continue;
			const Impl::NamedTexture image = GraphTexture(
				context.Writes[static_cast<size_t>(found - node->WritePorts.begin())], context, count == 0
			);
			if (!image.IsValid()) return false;
			targets[count].texture = image.Texture;
			targets[count].load_op = count == 0 ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
			targets[count].store_op = SDL_GPU_STOREOP_STORE;
			formats[count++] = image.Format;
		}
		ENGINE_PROFILE_CAT("water motion", core::ProfileCategory::Render);
		EnterNamedPass(context.Name);
		const bool wet =
			WaterInSight() && State->Water->GridIndices != nullptr && State->Water->NoShore != nullptr;
		const std::span<const SDL_GPUTextureFormat> drawn(formats.data(), count);
		// The mark is cleared whatever is in sight, because the upscaler reads it.
		SDL_GPURenderPass *pass =
			SDL_BeginGPURenderPass(Live.Command, targets.data(), wet ? count : 1, nullptr);
		if (pass == nullptr) return false;
		if (wet && EnsureMotionPipeline(*State, *State->Water, drawn)) {
			WaterResources &water = *State->Water;
			const WaterSet &set = *WaterOf();
			const TemporalView &kept = *Prepared.Temporal;
			const glm::mat4 &viewProjection = Prepared.Matrices.ViewProjection;
			WaterViewRow view = ViewRow(Prepared.Uniforms, viewProjection, set, State->Terrain.get());
			const glm::vec2 pixel = PixelMetres(
				viewProjection,
				{view.Eye.x, view.Eye.y, view.Eye.z},
				Prepared.SceneHeight,
				!HasEye(viewProjection)
			);
			const RainWorld *rain = State->ActiveRain;
			view.Images = {0.0f, rain != nullptr ? rain->Rate : 0.0f, pixel.x, pixel.y};
			const SDL_GPUViewport viewport{
				0, 0, static_cast<float>(Prepared.SceneWidth), static_cast<float>(Prepared.SceneHeight), 0, 1
			};
			State->Graphics.Bind(pass, water.Motion, PackTargetFormats(drawn));
			SDL_SetGPUViewport(pass, &viewport);
			const SDL_GPUTextureSamplerBinding sampled{linear.Texture, State->Textures.PixelSampler()};
			SDL_BindGPUFragmentSamplers(pass, 0, &sampled, 1);
			const WaterMotionRow motion{
				kept.ViewProjection, kept.PreviousViewProjection, {set.Step, 0.0f, 0.0f, 0.0f}
			};
			SDL_PushGPUFragmentUniformData(Live.Command, 3, &motion, sizeof(motion));
			DrawSurfaces(
				Live.Command,
				pass,
				water,
				set,
				view,
				viewProjection,
				State->Textures.PixelSampler(),
				nullptr,
				1,
				Result
			);
		}
		SDL_EndGPURenderPass(pass);
		return true;
	}

	void ViewRecording::PrepareWaterPictures() {
		const WaterSet *seen = WaterOf();
		if (seen == nullptr || !GraphEnabled(core::Name("water-surface"))) return;
		WaterResources &water = *State->Water;
		WaterSet &set = WorldOf(water, *Input.Source);
		set.PicturesFrame = 0;
		if (!EnsurePicturePipeline(*State, water) || !water.EnsureBuffers(Live.Command) ||
			!water.UploadSections(
				Live.Command,
				set,
				Prepared.Matrices.ViewProjection,
				LensOf(Prepared.Uniforms),
				State->FrameCounter
			) ||
			!water.UploadShores(Live.Command, set.Field, State->FrameCounter) ||
			!State->EnsureSurfaceSampler())
			return;
		for (WaterCells &cells : set.Cells) {
			const auto body = std::ranges::find(set.Field.Bodies, cells.Body, &water::CompiledWater::Body);
			// A mirror's picture comes before this frame's step, so it shows the last one.
			if (cells.Drawn != nullptr && cells.StepFrame != 0 && cells.CellsX == body->Cells->Grid.CellsX &&
				cells.CellsZ == body->Cells->Grid.CellsZ)
				continue;
			if (!water.UploadDrawnCells(Live.Command, cells, *body->Cells)) return;
		}
		set.PicturesFrame = State->FrameCounter;
	}

	void ViewRecording::DrawWaterPicture(
		SDL_GPURenderPass *pass,
		const FrameUniforms &frame,
		const glm::mat4 &viewProjection,
		const LightingUniforms &lighting,
		const Impl::NamedTexture &environment,
		uint32_t height
	) {
		const WaterSet *set = WaterOf();
		if (set == nullptr || set->PicturesFrame != State->FrameCounter ||
			!GraphEnabled(core::Name("water-surface")))
			return;
		const Vector3 eye{lighting.Eye.x, lighting.Eye.y, lighting.Eye.z};
		const bool flat = !HasEye(Prepared.Matrices.ViewProjection);
		if (std::ranges::none_of(set->Bodies, [&](const WaterDraw &draw) {
				return WaterInView(draw.Bounds, viewProjection, eye, flat);
			}))
			return;
		ENGINE_PROFILE_CAT("water picture", core::ProfileCategory::Portals);
		// A profile times it apart from the capture it is drawn into.
		const core::Name around = Live.TimedName;
		if (around.IsValid()) EnterNamedPass(PICTURE_PASS);
		const WaterResources &water = *State->Water;
		const TargetFormats formats = State->ActiveFormats;
		const RainWorld *rain = State->ActiveRain;
		WaterViewRow view;
		view.ViewProjection = frame.ViewProjection;
		view.LightViewProjection = PictureSun();
		view.Eye = {eye.X, eye.Y, eye.Z, set->Seconds};
		const glm::vec2 pixel = PixelMetres(viewProjection, eye, height, flat);
		view.Images = {
			environment.IsValid() ? 1.0f : 0.0f, rain != nullptr ? rain->Rate : 0.0f, pixel.x, pixel.y
		};
		view.Sun = lighting.Direction;
		view.SunColour = lighting.Direct;
		view.Ambient = lighting.Ambient + lighting.OutdoorAmbient;
		view.Shadow = {lighting.Flags.x, lighting.Flags.y, 0.0f, 0.0f};
		view.FogColour = lighting.FogColour;
		view.Fog = lighting.Fog;
		view.Wind.z = static_cast<float>(set->WakeCount);
		State->Graphics.Bind(pass, water.Picture, formats);
		const ShadowBinding shadow = ShadowBindings();
		const std::array<SDL_GPUTextureSamplerBinding, 2> samplers{
			SDL_GPUTextureSamplerBinding{
				environment.IsValid() ? environment.Texture : State->FallbackTexture,
				State->Textures.Sampler()
			},
			SDL_GPUTextureSamplerBinding{shadow.Texture, shadow.Sampler},
		};
		SDL_BindGPUFragmentSamplers(pass, 0, samplers.data(), static_cast<uint32_t>(samplers.size()));
		SDL_PushGPUFragmentUniformData(Live.Command, 3, set->Wakes.data(), sizeof(set->Wakes));
		DrawSurfaces(
			Live.Command,
			pass,
			water,
			*set,
			view,
			viewProjection,
			State->Textures.PixelSampler(),
			State->SurfaceSampler,
			static_cast<uint32_t>(samplers.size()),
			Result
		);
		if (around.IsValid()) EnterNamedPass(around);
		State->ActivePipeline = {};
		PrimeScenePass(pass, Prepared.SceneLights, WorldColourTarget::Hdr, formats);
		SDL_PushGPUVertexUniformData(Live.Command, 0, &frame, sizeof(frame));
	}

	bool ViewRecording::RecordNodeWaterUnderwater(const graph::RunContext &context) {
		const auto *node = Prepared.Pipeline->Graph.Find(context.Node);
		if (node == nullptr || OverpaintIdle(*node)) return true;
		const Impl::NamedTexture image = ReadPort(context, core::Name("colour"));
		const Impl::NamedTexture linear = ReadPort(context, core::Name("linear-depth"));
		if (!image.IsValid() || !linear.IsValid()) return true;
		ENGINE_PROFILE_CAT("underwater", core::ProfileCategory::Render);
		WaterResources &water = *State->Water;
		if (!std::exchange(water.UnderwaterTried, true)) {
			const std::array formats{image.Format};
			State->EnsureFullscreen(
				water.Absorb, "water-underwater.frag", 1 + SHORE_IMAGES, 4, formats, DARKEN
			);
			State->EnsureFullscreen(
				water.Scatter, "water-underwater.frag", 1 + SHORE_IMAGES, 4, formats, ADD
			);
		}
		if (water.Absorb == nullptr || water.Scatter == nullptr) return true;

		const WaterSet &set = *WaterOf();
		const auto found = LensWater(set, Prepared.Uniforms.Eye, Prepared.Matrices.ViewProjection);
		if (!found) return true;
		size_t body = 0;
		while (body < set.Field.Bodies.size() && set.Field.Bodies[body].Body != found->Body)
			body++;
		if (body == set.Field.Bodies.size()) return true;
		const WaterDraw &draw = set.Bodies[body];
		if (water.NoShore == nullptr) return true;
		WaterBodyRow row = draw.Row;
		const glm::mat4 &viewProjection = Prepared.Matrices.ViewProjection;
		WaterViewRow view = ViewRow(Prepared.Uniforms, viewProjection, set, State->Terrain.get());
		view.Screen = {
			1.0f / static_cast<float>(image.Width),
			1.0f / static_cast<float>(image.Height),
			Prepared.Uniforms.Planes.y,
			Prepared.Uniforms.Planes.x
		};
		// Not zero: with parallel rays each pixel looks from its own place on the lens.
		view.Images.w = HasEye(viewProjection) ? 0.0f : 1.0f;

		InvalidateBackgroundTexture(image.Texture, context.Kind);
		EnterNamedPass(context.Name);
		SDL_GPUColorTargetInfo target{};
		target.texture = image.Texture;
		target.load_op = SDL_GPU_LOADOP_LOAD;
		target.store_op = SDL_GPU_STOREOP_STORE;
		SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(Live.Command, &target, 1, nullptr);
		if (pass == nullptr) return false;
		const SDL_GPUViewport viewport{
			0, 0, static_cast<float>(image.Width), static_cast<float>(image.Height), 0, 1
		};
		SDL_SetGPUViewport(pass, &viewport);
		const SDL_GPUTextureSamplerBinding sampled{linear.Texture, State->Textures.PixelSampler()};
		SDL_PushGPUFragmentUniformData(Live.Command, 0, &view, sizeof(view));
		SDL_PushGPUFragmentUniformData(Live.Command, 2, draw.Waves.data(), sizeof(draw.Waves));
		for (const bool scatter : {false, true}) {
			State->Graphics.Bind(
				pass, scatter ? water.Scatter : water.Absorb, PackTargetFormats(image.Format)
			);
			SDL_BindGPUFragmentSamplers(pass, 0, &sampled, 1);
			BindShore(pass, water, set.Field.Bodies[body], sampled.sampler, 1, false, row);
			SDL_PushGPUFragmentUniformData(Live.Command, 1, &row, sizeof(row));
			const UnderwaterStep step{{scatter ? 1.0f : 0.0f, found->WaveShare, found->RestHeight, 0.0f}};
			SDL_PushGPUFragmentUniformData(Live.Command, 3, &step, sizeof(step));
			SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
		}
		SDL_EndGPURenderPass(pass);
		Result.DrawCalls += 2;
		Count(RenderCounter::WaterUnderwaterViews, 1);
		return true;
	}
}
