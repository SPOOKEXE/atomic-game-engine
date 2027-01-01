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
// Mirrors, doorways and wormhole cubes draw the world themselves. `DrawWaterPicture` puts a
// plainer surface on the same waves into their pass. Only a doorway copies its picture first, for
// flat water to mirror: the eye goes through it and sees the main surface on the same pixels next.

#include "RenderTypes.hpp"
#include "RendererAccess.hpp"
#include "SceneDepth.hpp"
#include "capture/ViewRecording.hpp"
#include "pipeline/RenderCounters.hpp"
#include "resources/GpuHeap.hpp"
#include "sky/PlanetClouds.hpp"
#include "terrain/TerrainDevice.hpp"
#include "upscale/TemporalViews.hpp"
#include "water/LakeMasks.hpp"
#include "water/RiverWindows.hpp"
#include "water/RoundSea.hpp"
#include "water/WaterGpu.hpp"
#include "weather/RainGpu.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/scene/planets/PlanetGround.hpp>

#include <algorithm>
#include <array>
#include <bit>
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

		// Metres over round water from which nobody sees the net of light on its bed.
		constexpr double ROUND_NET_METRES = 400.0;

		// Of the four sides and the bottom of a box of water.
		constexpr uint32_t BOX_CORNERS = 30;

		// As far as the image of the far sides of painted water can hold, for where there are none.
		constexpr float NO_BACK = 65504.0f;
		// Metres along the view, the nearest kept.
		constexpr SDL_GPUColorTargetBlendState NEAREST{
			.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE,
			.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE,
			.color_blend_op = SDL_GPU_BLENDOP_MIN,
			.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE,
			.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE,
			.alpha_blend_op = SDL_GPU_BLENDOP_MIN,
			.color_write_mask = 0,
			.enable_blend = true,
			.enable_color_write_mask = false,
			.padding1 = 0,
			.padding2 = 0,
		};

		// The uniform blocks and the samplers of `water-painted.vert`.
		//@{
		constexpr uint32_t PAINTED_BLOCKS = TerrainDevice::WATER_BLOCK + 1;
		constexpr uint32_t PAINTED_SAMPLERS = SHORE_IMAGES;
		//@}

		// What a pass draws painted water with, beside what it has for all other water.
		struct PaintedPass {
			// Null draws none.
			TerrainDevice *Device = nullptr;
			// The one for it, and the one of the pass that is bound again behind it.
			//@{
			const TargetPipeline *Own = nullptr;
			const TargetPipeline *Usual = nullptr;
			//@}
			TargetFormats Formats;
			// Which of the pictures prepared last it is, or none for the camera.
			std::optional<size_t> Picture;
			// `WaterScratch::PaintedBack`, for a shader that reads it.
			SDL_GPUTexture *Back = nullptr;
		};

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

		// `COVER` for a picture whose alpha says where anything was drawn.
		constexpr SDL_GPUColorTargetBlendState PICTURED = [] {
			SDL_GPUColorTargetBlendState blend =
				Blend(SDL_GPU_BLENDFACTOR_ONE, SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA);
			blend.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
			blend.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
			return blend;
		}();
		// The same for light that is added to what the step before has darkened. Where nothing was
		// drawn the picture has its clear colour, which is no bed and would shine through deep water.
		constexpr SDL_GPUColorTargetBlendState PICTURED_LIGHT = [] {
			SDL_GPUColorTargetBlendState blend = PICTURED;
			blend.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_DST_ALPHA;
			return blend;
		}();

		// The pipelines every world with water draws with, once. They are described together,
		// so that a frame which waits for them waits for the slowest and not for each in turn.
		bool EnsureWaterPipelines(RendererAccess::Impl &state, WaterResources &water) {
			if (std::exchange(water.PipelinesTried, true)) return water.Surface != nullptr;
			const std::shared_ptr<WaterBuild> made = std::exchange(state.WaterAhead, nullptr);
			if (made != nullptr) {
				ShaderBuild::Finish(std::array{std::shared_ptr<ShaderBuild>(made, &made->Build)});
				if (made->Build.Take(state.Graphics)) water.Pipelines() = made->Made;
				return water.Surface != nullptr;
			}
			WaterBuild now(state);
			ShaderBuild::RunAll(std::array{&now.Build});
			if (now.Build.Take(state.Graphics)) water.Pipelines() = now.Made;
			return water.Surface != nullptr;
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
				info.vertex_shader = state.LoadShader(
					"water-surface-round.vert", SDL_GPU_SHADERSTAGE_VERTEX, SHORE_IMAGES, 3, 2
				);
				info.fragment_shader = state.LoadShader(
					"water-motion-round.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 1 + SHORE_IMAGES, 4
				);
				if (info.vertex_shader != nullptr && info.fragment_shader != nullptr)
					water.RoundMotion = state.Graphics.Create(info);
				state.Graphics.ReleaseShader(info.vertex_shader);
				state.Graphics.ReleaseShader(info.fragment_shader);
				info.vertex_shader = state.LoadShader(
					"water-river-round.vert", SDL_GPU_SHADERSTAGE_VERTEX, SHORE_IMAGES, 3, 2
				);
				info.fragment_shader = state.LoadShader(
					"water-river-motion-round.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 1 + SHORE_IMAGES, 4
				);
				if (info.vertex_shader != nullptr && info.fragment_shader != nullptr)
					water.RoundRiverMotion = state.Graphics.Create(info);
				state.Graphics.ReleaseShader(info.vertex_shader);
				state.Graphics.ReleaseShader(info.fragment_shader);
				info.fragment_shader = fragment;
				info.vertex_shader = state.LoadShader(
					"water-painted.vert", SDL_GPU_SHADERSTAGE_VERTEX, PAINTED_SAMPLERS, PAINTED_BLOCKS
				);
				TerrainDevice::DescribeVertices(info);
				if (info.vertex_shader != nullptr) water.PaintedMotion = state.Graphics.Create(info);
				state.Graphics.ReleaseShader(info.vertex_shader);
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

		// Texels along a side of the tile of caustics, as in water-caustics.frag, and which of
		// `WATER_GRID_SIDES` it is drawn with.
		//@{
		constexpr uint32_t CAUSTICS_SIDE = 512;
		constexpr size_t CAUSTICS_GRID = 2;
		//@}

		// Draws the tile of caustics for `seconds`, unless it stands there already. Null when it
		// cannot be drawn.
		SDL_GPUTexture *DrawCaustics(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			WaterResources &water,
			float seconds,
			FrameResult &result
		) {
			if (water.Caustics == nullptr) return nullptr;
			if (water.CausticsTile == nullptr) {
				SDL_GPUTextureCreateInfo info{};
				info.type = SDL_GPU_TEXTURETYPE_2D;
				info.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
				info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
				info.width = info.height = CAUSTICS_SIDE;
				info.layer_count_or_depth = 1;
				info.num_levels = static_cast<uint32_t>(std::bit_width(CAUSTICS_SIDE));
				water.CausticsTile = gpu::CreateTexture(water.Device, &info);
				if (water.CausticsTile == nullptr) return nullptr;
			} else if (water.CausticsSeconds == seconds) {
				return water.CausticsTile;
			}
			SDL_GPUColorTargetInfo target{};
			target.texture = water.CausticsTile;
			target.load_op = SDL_GPU_LOADOP_CLEAR;
			target.store_op = SDL_GPU_STOREOP_STORE;
			target.cycle = true;
			SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(command, &target, 1, nullptr);
			if (pass == nullptr) return nullptr;
			state.Graphics.Bind(
				pass, water.Caustics, PackTargetFormats(SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT)
			);
			const SDL_GPUBufferBinding indices{water.GridIndices, 0};
			SDL_BindGPUIndexBuffer(pass, &indices, SDL_GPU_INDEXELEMENTSIZE_32BIT);
			const uint32_t side = WATER_GRID_SIDES[CAUSTICS_GRID];
			const glm::vec4 clock{seconds, static_cast<float>(side), 0.0f, 0.0f};
			SDL_PushGPUVertexUniformData(command, 0, &clock, sizeof(clock));
			// One each for red, green and blue.
			SDL_DrawGPUIndexedPrimitives(pass, side * side * 6u, 3, water.GridFirst[CAUSTICS_GRID], 0, 0);
			SDL_EndGPURenderPass(pass);
			SDL_GenerateMipmapsForGPUTexture(command, water.CausticsTile);
			water.CausticsSeconds = seconds;
			++result.DrawCalls;
			return water.CausticsTile;
		}

		// The light a body's bed is seen in: the engine's tile, or a picture of the body's own.
		struct NetImage {
			SDL_GPUTexture *Texture = nullptr;
			// What makes its mean one, or 0 for the tile.
			float Even = 0.0f;
		};

		// The picture a body names for its light, or none while it is not here.
		NetImage PictureOf(RendererAccess::Impl &state, const View &view, core::Name name) {
			if (!name.IsValid()) return {};
			const core::Name world =
				view.ParticleWorldName.IsValid() ? view.ParticleWorldName : view.WorldName;
			const core::Name owner = state.TextureContentOwnerWithFallback(
				name, view.ContentOwnerOf(view.WorldName), world, view.WorldName
			);
			// It lies over metres of ground, so it is worth as much as a map of that size.
			constexpr float SIDE = 1024.0f;
			if (const auto stream = state.Textures.StreamOf(name, owner))
				state.Textures.RequestDetail(stream, 1.0f / SIDE, SIDE);
			SDL_GPUTexture *const found = state.Textures.Peek(name, owner);
			if (found == nullptr) return {};
			const glm::vec4 mean = state.Textures.MeanOf(name, owner).value_or(glm::vec4{0.25f});
			// A picture as good as black would make a few specks blinding.
			return {found, 3.0f / std::max(mean.r + mean.g + mean.b, 0.06f)};
		}

		// The light on the bed of each body that is `seen`, by its place in the set.
		//
		// @param sunlit Whether there is a sun. Without one there is no net.
		// @param tile   Gives the engine's tile, or null while there is none.
		template <typename Tile>
		std::vector<NetImage> NetsOf(
			RendererAccess::Impl &state,
			const View &view,
			const WaterSet &set,
			std::span<const uint32_t> seen,
			bool sunlit,
			const Tile &tile
		) {
			// One white texel is light spread evenly.
			std::vector<NetImage> nets(set.Bodies.size(), {state.FallbackTexture, 0.0f});
			for (const size_t index : seen) {
				const WaterDraw &draw = set.Bodies[index];
				if (!sunlit || draw.Row.Drying.w <= 0.0f || draw.Row.Net.x >= 1.0f) continue;
				// The ponds of a ground come one after another and share one picture.
				const bool again =
					index > 0 && set.Bodies[index - 1].Net == draw.Net && nets[index - 1].Even > 0.0f;
				if (const NetImage own = again ? nets[index - 1] : PictureOf(state, view, draw.Net);
					own.Texture != nullptr)
					nets[index] = own;
				else if (draw.Row.Look.z > 0.0f)
					if (SDL_GPUTexture *const drawn = tile()) nets[index].Texture = drawn;
			}
			return nets;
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

		// The lamps that glint on the water of a view.
		void PlaceLamps(WaterViewRow &view, const LightUniforms &lights) {
			// A spot light shows its lamp to few places, and seldom to the water before the eye.
			size_t lamps = 0;
			for (size_t row = 0; row < static_cast<size_t>(lights.Count.x) && lamps < MAX_WATER_LAMPS;
				 ++row) {
				if (lights.Direction[row].w > -1.0f) continue;
				view.LampPlace[lamps] = {glm::vec3{lights.Position[row]}, 1.0f};
				view.LampColour[lamps++] = lights.Colour[row];
			}
		}

		WaterViewRow ViewRow(
			const PbrUniforms &uniforms,
			const LightUniforms &lights,
			const glm::mat4 &viewProjection,
			const WaterSet &set,
			const TerrainDevice *terrain,
			const PlaceRows &place
		) {
			WaterViewRow view;
			view.ViewProjection = PassClip::OfScene(viewProjection);
			view.InverseViewProjection = uniforms.InverseViewProjection;
			view.LightViewProjection = uniforms.LightViewProjection;
			view.Eye = {uniforms.Eye.x, uniforms.Eye.y, uniforms.Eye.z, set.Seconds};
			view.CameraDepth = uniforms.CameraDepth;
			view.Sun = uniforms.Direction;
			view.SunColour = uniforms.Direct * place.SunHere();
			view.Ambient = uniforms.Ambient + uniforms.OutdoorAmbient * place.SkyHere();
			view.Shadow = uniforms.Shadow;
			view.FogColour = uniforms.FogColour;
			view.Fog = uniforms.Fog;
			view.Wind = {0.0f, 0.0f, static_cast<float>(set.WakeCount), 0.0f};
			if (terrain != nullptr) view.Paint = terrain->RiverSwitch();
			PlaceLamps(view, lights);
			return view;
		}

		// Whether a place is in the box of a body that ends in the air, or `margin` metres from it.
		bool InBox(const water::CompiledWater &body, const Vector3 &place, float margin) {
			return place.Y > body.BedY() - margin && place.Y < body.SurfaceY + body.Waves.Reach + margin &&
				   body.EdgeAt(place.X, place.Z) > -margin;
		}

		// Whether an eye may be in painted water, or its lens. Loose: from outside the back of
		// such water is hidden by its front, but for where the lens cuts that away.
		bool NearPainted(const water::CompiledWater &body, const Vector3 &eye) {
			const core::AABB &bounds = body.Bounds;
			return (bounds.ClosestPoint(eye) - eye).Magnitude() < LENS_REACH;
		}

		// Water at the lens, and which of the bodies of a set it is.
		struct LensSample : water::WaterSample {
			size_t Index = 0;
		};

		// The water the lens is in or just over. With parallel rays the lens is as large as
		// the picture, so its middle and its corners are asked, and only what is in the
		// water of them counts.
		std::optional<LensSample>
		LensWater(const WaterSet &set, const glm::vec4 &eye, const glm::mat4 &viewProjection) {
			const std::vector<water::CompiledWater> &bodies = set.Field.Bodies;
			const auto at = [&](const Vector3 &place) {
				std::optional<LensSample> lens;
				if (const auto water = set.Field.At(place); water && place.Y < water->Height + LENS_REACH) {
					lens.emplace(LensSample{*water});
					// The waters of one ground share a body. All but the painted look alike, and
					// that is the last.
					bool known = false;
					for (size_t index = 0; index < std::min(bodies.size(), set.Bodies.size()); ++index) {
						if (bodies[index].Body != water->Body) continue;
						if (bodies[index].Painted != nullptr) {
							const auto own = bodies[index].At(place);
							if (!own || own->Height != water->Height) continue;
						} else if (known)
							continue;
						lens->Index = index;
						known = true;
					}
					if (known) return lens;
					lens.reset();
				}
				// The lens may be through the side of a box before the eye is.
				for (size_t index = 0; index < std::min(bodies.size(), set.Bodies.size()); ++index)
					if (bodies[index].Enclosed && InBox(bodies[index], place, LENS_REACH)) {
						lens.emplace();
						lens->Index = index;
						lens->Body = bodies[index].Body;
						lens->Height = lens->RestHeight = bodies[index].SurfaceY;
						break;
					}
				return lens;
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
		void EachRun(const WaterSet &set, const WaterSeen &seen, size_t index, const Draw &draw) {
			const auto river = std::ranges::find(set.Rivers, index, &WaterRiver::Body);
			WaterBodyRow row = set.Bodies[index].Row;
			for (const RiverRun &run : seen.Runs[static_cast<size_t>(river - set.Rivers.begin())]) {
				row.Joins = *river->Joins[run.Stretch];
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
			const WaterSet &set,
			ecs::Entity body,
			SDL_GPUSampler *sampler,
			uint32_t firstImage,
			bool forVertices,
			WaterBodyRow &row
		) {
			std::array<SDL_GPUTexture *, SHORE_IMAGES> images{};
			row.Shore = water.ShoreRowOf(set.ShoreOf(body), images);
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

		// Draws every body that is `seen` from `view` into `pass`, whose pipeline, viewport,
		// fourth fragment block and first `ownImages` samplers are set.
		//
		// @param sight What `seen` was found with, and `view` made of.
		// @param smooth For what waves left on a shore, or null for a shader without foam.
		// @param nets   The light on the bed of each body, which goes behind the images of the
		//               shore, or none for a shader without it.
		// @param scenes What the first sampler is for a river, and with the falls in it for all
		//               other water, or none to leave it. A river would see itself fall through itself.
		// @param round  For the rivers of a round body, in place of the waves they do not have.
		void DrawSurfaces(
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			const WaterResources &water,
			const WaterSet &set,
			const WaterViewRow &view,
			const WaterSight &sight,
			const WaterSeen &seen,
			SDL_GPUSampler *nearest,
			SDL_GPUSampler *smooth,
			uint32_t ownImages,
			std::span<const NetImage> nets,
			SDL_GPUSampler *netSampler,
			std::span<const SDL_GPUTextureSamplerBinding> scenes,
			RendererAccess::Impl &state,
			const PaintedPass &painted,
			FrameResult &result,
			const RoundWaterRows *round = nullptr
		) {
			SDL_GPUBuffer *const sections = set.SectionRows != nullptr ? set.SectionRows : water.NoRows;
			const auto bindRows = [&](SDL_GPUBuffer *cells) {
				const std::array<SDL_GPUBuffer *, 2> rows{sections, cells};
				SDL_BindGPUVertexStorageBuffers(pass, 0, rows.data(), static_cast<uint32_t>(rows.size()));
			};
			bindRows(water.NoRows);
			SDL_GPUBuffer *const crowns = state.CrownRowsBound();
			// Those of the trees are of a flat world.
			if (round == nullptr) SDL_BindGPUFragmentStorageBuffers(pass, 0, &crowns, 1);
			const SDL_GPUBufferBinding indices{water.GridIndices, 0};
			SDL_BindGPUIndexBuffer(pass, &indices, SDL_GPU_INDEXELEMENTSIZE_32BIT);
			SDL_PushGPUVertexUniformData(command, 0, &view, sizeof(view));
			SDL_PushGPUFragmentUniformData(command, 0, &view, sizeof(view));
			uint64_t surfaces = 0, draws = 0, triangles = 0;
			for (const size_t index : seen.Bodies) {
				const WaterDraw &draw = set.Bodies[index];
				const bool brushed = draw.Kind == WaterKind::Painted;
				if (brushed && (painted.Device == nullptr || *painted.Own == nullptr)) continue;
				const WaterWaveRows &waves = set.Waves[draw.Waves];
				WaterBodyRow row = draw.Row;
				const bool river = draw.Kind == WaterKind::River, simulated = draw.Kind == WaterKind::Cells;
				const size_t grid = river || simulated || brushed
										? 0
										: PlaceWaterGrid(row, draw.Kind, sight.EyeOver(row.Place.y));
				BindShore(pass, water, set, set.Field.Bodies[index].Body, nearest, ownImages, true, row);
				if (!scenes.empty()) SDL_BindGPUFragmentSamplers(pass, 0, &scenes[river ? 0 : 1], 1);
				const bool enclosed = set.Field.Bodies[index].Enclosed;
				if (enclosed)
					row.Rows.z =
						InBox(set.Field.Bodies[index], sight.EyeOver(row.Place.y), LENS_REACH) ? 1.0f : 0.0f;
				if (smooth != nullptr)
					BindShoreLeft(
						pass, water, set, set.Field.Bodies[index].Body, smooth, ownImages + SHORE_IMAGES
					);
				if (!nets.empty()) {
					row.Net.y = nets[index].Even;
					const SDL_GPUTextureSamplerBinding net{nets[index].Texture, netSampler};
					SDL_BindGPUFragmentSamplers(pass, ownImages + SHORE_IMAGES + MEMORY_IMAGES, &net, 1);
				}
				if (round != nullptr) {
					SDL_PushGPUVertexUniformData(command, 2, round, BytesOf(*round));
					SDL_PushGPUFragmentUniformData(command, 2, round, BytesOf(*round));
				} else {
					SDL_PushGPUVertexUniformData(command, 2, waves.data(), sizeof(waves));
					SDL_PushGPUFragmentUniformData(command, 2, waves.data(), sizeof(waves));
				}
				if (brushed) {
					row.Rows.z =
						NearPainted(set.Field.Bodies[index], sight.EyeOver(row.Place.y)) ? 1.0f : 0.0f;
					SDL_PushGPUVertexUniformData(command, 1, &row, sizeof(row));
					SDL_PushGPUFragmentUniformData(command, 1, &row, sizeof(row));
					// It has no shore for the image behind this place to be of.
					if (painted.Back != nullptr) {
						const SDL_GPUTextureSamplerBinding back{painted.Back, nearest};
						SDL_BindGPUFragmentSamplers(pass, ownImages + SHORE_IMAGES + 1, &back, 1);
					}
					const auto bind = [&](const TargetPipeline &pipeline) {
						state.Graphics.Bind(
							pass,
							state.WireframeMode ? state.Graphics.Lines(pipeline) : pipeline,
							painted.Formats
						);
					};
					bind(*painted.Own);
					const uint32_t calls =
						painted.Device->DrawWater(command, pass, painted.Picture, sight.Matrix());
					bind(*painted.Usual);
					SDL_BindGPUIndexBuffer(pass, &indices, SDL_GPU_INDEXELEMENTSIZE_32BIT);
					surfaces += calls > 0 ? 1 : 0;
					draws += calls;
					if (calls > 0 && !painted.Picture)
						triangles += painted.Device->Counts().DrawnTriangles[size_t(TerrainEye::Camera)];
					continue;
				}
				if (river) {
					uint32_t drawn = 0;
					EachRun(set, seen, index, [&](const RiverRun &run, WaterBodyRow piece) {
						piece.Net = row.Net;
						SDL_PushGPUVertexUniformData(command, 1, &piece, sizeof(piece));
						SDL_PushGPUFragmentUniformData(command, 1, &piece, sizeof(piece));
						const uint32_t corners = run.Steps * run.Quads[0] * run.Quads[1] * 6u;
						SDL_DrawGPUPrimitives(pass, corners, 1, 0, 0);
						triangles += corners / 3u;
						drawn++;
					});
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
					// Only this one is left out when the device had no room for its rows.
					if (cells == set.Cells.end() || cells->Drawn == nullptr) continue;
					corners = static_cast<uint32_t>((cells->CellsX - 1) * (cells->CellsZ - 1)) * 6u;
					bindRows(cells->Drawn);
					SDL_DrawGPUPrimitives(pass, corners, 1, 0, 0);
				} else {
					corners = WATER_GRID_SIDES[grid] * WATER_GRID_SIDES[grid] * 6u;
					SDL_DrawGPUIndexedPrimitives(pass, corners, 1, water.GridFirst[grid], 0, 0);
				}
				if (enclosed) {
					row.Rows.y = 1.0f;
					SDL_PushGPUVertexUniformData(command, 1, &row, sizeof(row));
					SDL_PushGPUFragmentUniformData(command, 1, &row, sizeof(row));
					SDL_DrawGPUPrimitives(pass, BOX_CORNERS, 1, 0, 0);
					corners += BOX_CORNERS;
					draws++;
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

	namespace {
		// The surfaces of the round body under an eye, and the frame they are drawn in.
		struct RoundPass {
			std::optional<RoundSeaView> View;
			std::vector<RoundSurface> Surfaces;
			std::optional<RiverView> Rivers;
			WaterWakes Wakes{};
			// Whether it is drawn with the map of what clouds shade, see `ShadeRoundSea`.
			bool Clouded = false;
		};

		// What `view` sees of the seas, lakes and rivers of `set`. No picture with parallel rays has any.
		//
		// @param command Null inside a pass. Lakes whose mask is not on the device then stay out.
		// @param clouds  What the sun has to come through, for a pass that binds the map.
		RoundPass RoundPassOf(
			SDL_GPUCommandBuffer *command,
			WaterResources &water,
			uint64_t frame,
			const WaterSet &set,
			const WaterViewRow &view,
			const glm::mat4 &viewProjection,
			const Vector3 &eye,
			const PlaceRows &place,
			const auto &light,
			const WeatherShadowLightingUniforms *clouds = nullptr
		) {
			RoundPass pass;
			if (set.Round == nullptr || !HasEye(viewProjection)) return pass;
			pass.View = RoundSeaViewOf(*set.Round, view, viewProjection, eye, place);
			if (!pass.View) return pass;
			pass.View->Rows.Direct = light.Direct;
			pass.View->Rows.Ambient = light.Ambient;
			pass.View->Rows.Outdoor = light.OutdoorAmbient;
			pass.Clouded = clouds != nullptr && ShadeRoundSea(*pass.View, *clouds);
			pass.Wakes = RoundWakesOf(*set.Round, *pass.View, set.Wakes, set.WakeCount);
			if (auto sea = RoundSeaOf(*set.Round, *pass.View)) pass.Surfaces.push_back(std::move(*sea));
			const std::shared_ptr<const scene::PlanetGround> &land =
				set.Round->Water->Balls[pass.View->Ball].Land;
			if (land == nullptr || land->Map() == nullptr) return pass;
			if (water.Lakes == nullptr) water.Lakes = std::make_shared<LakeMasks>(water.Device);
			for (RoundSurface &lake :
				 RoundLakesOf(*set.Round, *pass.View, water.Lakes->LakesOf(land, frame))) {
				lake.Mask = water.Lakes->MaskOf(command, land.get(), lake.Lake, frame);
				if (lake.Mask != nullptr) pass.Surfaces.push_back(std::move(lake));
			}
			PutMouths(*set.Round, *pass.View, pass.Surfaces);
			if (water.RoundRivers == nullptr) water.RoundRivers = std::make_shared<RiverWindows>(water);
			pass.Rivers =
				water.RoundRivers->ViewOf(command, *set.Round, *pass.View, set.Wakes, set.WakeCount, frame);
			return pass;
		}

		// Whether the eye is so near still water that the net of light on its bed can be told.
		bool ShowsRoundNet(const RoundPass &round) {
			return !round.Surfaces.empty() &&
				   std::abs(round.View->Altitude - double(round.Surfaces.front().Row.Place.y)) <
					   ROUND_NET_METRES;
		}

		// Draws them into `pass`, whose pipeline, viewport, fourth fragment block and samplers are set
		// but for the images of the shore behind the first `ownImages`.
		//
		// @param smooth For the masks of lakes.
		// @param before Called with each of them, to set another pipeline for some.
		void DrawRoundSurfaces(
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			const WaterResources &water,
			const WaterSet &set,
			const RoundPass &round,
			SDL_GPUSampler *nearest,
			SDL_GPUSampler *smooth,
			uint32_t ownImages,
			FrameResult &result,
			auto &&before
		) {
			const std::array<SDL_GPUBuffer *, 2> none{water.NoRows, water.NoRows};
			SDL_BindGPUVertexStorageBuffers(pass, 0, none.data(), uint32_t(none.size()));
			const SDL_GPUBufferBinding indices{water.GridIndices, 0};
			SDL_BindGPUIndexBuffer(pass, &indices, SDL_GPU_INDEXELEMENTSIZE_32BIT);
			SDL_PushGPUVertexUniformData(command, 0, &round.View->View, sizeof(WaterViewRow));
			SDL_PushGPUFragmentUniformData(command, 0, &round.View->View, sizeof(WaterViewRow));
			uint64_t triangles = 0;
			for (const RoundSurface &surface : round.Surfaces) {
				before(surface);
				WaterBodyRow row = surface.Row;
				BindShore(pass, water, set, ecs::NULL_ENTITY, nearest, ownImages, true, row);
				if (surface.Mask != nullptr) {
					const SDL_GPUTextureSamplerBinding mask{surface.Mask, smooth};
					SDL_BindGPUVertexSamplers(pass, 0, &mask, 1);
					SDL_BindGPUFragmentSamplers(pass, ownImages, &mask, 1);
				}
				SDL_PushGPUVertexUniformData(command, 1, &row, sizeof(row));
				SDL_PushGPUFragmentUniformData(command, 1, &row, sizeof(row));
				SDL_PushGPUVertexUniformData(command, 2, &surface.Rows, BytesOf(surface.Rows));
				SDL_PushGPUFragmentUniformData(command, 2, &surface.Rows, BytesOf(surface.Rows));
				const uint32_t side = WATER_GRID_SIDES[surface.Grid];
				SDL_DrawGPUIndexedPrimitives(pass, side * side * 6u, 1, water.GridFirst[surface.Grid], 0, 0);
				triangles += side * side * 2u;
			}
			result.DrawCalls += uint32_t(round.Surfaces.size());
			result.Triangles += triangles;
			Count(RenderCounter::WaterSurfaces, round.Surfaces.size());
			Count(RenderCounter::WaterTriangles, triangles);
		}
	}

	const WaterSet *ViewRecording::WaterOf() const {
		if (!State->Water) return nullptr;
		const View &source = *Input.Source;
		const WaterSet *set = State->Water->Find(
			source.ParticleWorldName.IsValid() ? source.ParticleWorldName : source.WorldName
		);
		return set == nullptr || (set->Bodies.empty() && set->Round == nullptr) ? nullptr : set;
	}

	bool ViewRecording::WaterInSight() const {
		const WaterSet *set = WaterOf();
		if (set == nullptr) return false;
		const glm::mat4 &viewProjection = Prepared.Matrices.ViewProjection;
		if (set->Round != nullptr && HasEye(viewProjection)) return true;
		const WaterSight sight(viewProjection, LensOf(Prepared.Uniforms), !HasEye(viewProjection));
		return std::ranges::any_of(set->Bodies, [&](const WaterDraw &draw) {
			return sight.Sees(draw.Bounds);
		});
	}

	bool ViewRecording::AwaitsGround() const {
		if (Input.Source->Terrain == nullptr || State->Terrain == nullptr) return false;
		// A device without room for ground makes none, and one whose land is all air is settled
		// with no chunk to show. Water waits for neither.
		const TerrainCounts &ground = State->Terrain->Counts();
		return ground.Chunks == 0 && !ground.Settled && State->Terrain->Arriving(State->FrameCounter);
	}

	WaterBuild::WaterBuild(const RendererAccess::Impl &state)
		: Build(state.Device, state.Binary, "the water's") {
		const auto shader = [&](const char *name,
								ShaderStage stage,
								uint32_t samplers,
								uint32_t blocks,
								uint32_t buffers = 0) {
			return Build.AddProgram(
				ShaderBuild::BuiltIn(
					name, stage, {.Samplers = samplers, .StorageBuffers = buffers, .Uniforms = blocks}
				)
			);
		};
		const size_t surface = shader("water-surface.vert", ShaderStage::Vertex, SHORE_IMAGES, 3, 2);
		const size_t box = shader("water-shore.vert", ShaderStage::Vertex, 0, 2, 1);
		const size_t brushed =
			shader("water-painted.vert", ShaderStage::Vertex, PAINTED_SAMPLERS, PAINTED_BLOCKS);

		std::array<SDL_GPUColorTargetDescription, 2> targets{};
		SDL_GPUGraphicsPipelineCreateInfo info{};
		info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
		info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
		// Seen from both sides.
		info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
		info.depth_stencil_state.enable_depth_test = true;
		info.depth_stencil_state.enable_depth_write = true;
		info.depth_stencil_state.compare_op = SceneDepth::NEARER;
		info.target_info.color_target_descriptions = targets.data();
		info.target_info.has_depth_stencil_target = true;
		info.target_info.depth_stencil_format = state.DepthFormat;
		targets[0].format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;

		// A river's mouth fades into the water it opens into. All else is solid.
		targets[0].blend_state =
			Blend(SDL_GPU_BLENDFACTOR_SRC_ALPHA, SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA);
		targets[1].format = SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
		info.target_info.num_color_targets = 2;
		const size_t seen =
			shader("water-surface.frag", ShaderStage::Fragment, 12 + SHORE_IMAGES + MEMORY_IMAGES, 4, 2);
		Build.AddPipeline(Made.Surface, info, surface, seen);
		const size_t round = shader("water-surface-round.vert", ShaderStage::Vertex, SHORE_IMAGES, 3, 2);
		Build.AddPipeline(
			Made.RoundSurface,
			info,
			round,
			shader("water-surface-round.frag", ShaderStage::Fragment, 12 + SHORE_IMAGES + MEMORY_IMAGES, 4, 1)
		);
		Build.AddPipeline(
			Made.RoundMouths,
			info,
			round,
			shader("water-surface-mouth.frag", ShaderStage::Fragment, 12 + SHORE_IMAGES + MEMORY_IMAGES, 4, 1)
		);
		Build.AddPipeline(
			Made.RoundLeave,
			info,
			round,
			shader("water-surface-leave.frag", ShaderStage::Fragment, 12 + SHORE_IMAGES + MEMORY_IMAGES, 4, 1)
		);
		SDL_GPUGraphicsPipelineCreateInfo chunks = info;
		TerrainDevice::DescribeVertices(chunks);
		Build.AddPipeline(Made.Painted, chunks, brushed, seen);
		const size_t river = shader("water-river-round.vert", ShaderStage::Vertex, SHORE_IMAGES, 3, 2);
		Build.AddPipeline(
			Made.RoundRiver,
			info,
			river,
			shader("water-river-round.frag", ShaderStage::Fragment, 12 + SHORE_IMAGES + MEMORY_IMAGES, 4, 1)
		);

		info.target_info.num_color_targets = 1;
		chunks.target_info.num_color_targets = 1;
		const size_t pictured =
			shader("water-picture.frag", ShaderStage::Fragment, 5 + SHORE_IMAGES + MEMORY_IMAGES, 4, 1);
		for (size_t step = 0; step < Made.Picture.size(); ++step) {
			targets[0].blend_state = step == 0 ? DARKEN : PICTURED_LIGHT;
			// The first step leaves the depth of the surface, on which the second lies.
			info.depth_stencil_state.compare_op = chunks.depth_stencil_state.compare_op =
				step == 0 ? SceneDepth::NEARER : SceneDepth::NEARER_OR_SAME;
			Build.AddPipeline(Made.Picture[step], info, surface, pictured);
			Build.AddPipeline(Made.PaintedPicture[step], chunks, brushed, pictured);
		}
		info.depth_stencil_state.compare_op = chunks.depth_stencil_state.compare_op = SceneDepth::NEARER;
		targets[0].blend_state = PICTURED;
		Build.AddPipeline(
			Made.RoundPicture,
			info,
			round,
			shader("water-picture-round.frag", ShaderStage::Fragment, 5 + SHORE_IMAGES + MEMORY_IMAGES, 4)
		);
		Build.AddPipeline(
			Made.RoundRiverPicture,
			info,
			river,
			shader(
				"water-river-picture-round.frag", ShaderStage::Fragment, 2 + SHORE_IMAGES + MEMORY_IMAGES, 4
			)
		);
		SDL_GPUGraphicsPipelineCreateInfo falls = info;
		falls.depth_stencil_state.enable_depth_write = false;
		Build.AddPipeline(Made.Falls, falls, surface, pictured);

		// Where sight leaves such water, whatever else is in the way.
		const SDL_GPUColorTargetDescription back{
			.format = SDL_GPU_TEXTUREFORMAT_R16_FLOAT, .blend_state = NEAREST
		};
		chunks.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_FRONT;
		chunks.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
		chunks.depth_stencil_state = {};
		chunks.target_info.color_target_descriptions = &back;
		chunks.target_info.has_depth_stencil_target = false;
		chunks.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_INVALID;
		Build.AddPipeline(
			Made.PaintedBack, chunks, brushed, shader("water-painted-back.frag", ShaderStage::Fragment, 0, 1)
		);

		// A box of its own for what still water wets, for what waves do, and for what stays
		// under water between them. Their far faces, which an eye inside it sees too.
		info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_FRONT;
		info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
		info.depth_stencil_state = {};
		info.target_info.has_depth_stencil_target = false;
		info.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_INVALID;
		targets[0].blend_state = DARKEN;
		Build.AddPipeline(Made.Shore, info, box, shader("water-shore.frag", ShaderStage::Fragment, 1, 2, 1));
		targets[0].blend_state = COVER;
		Build.AddPipeline(
			Made.ShoreGround,
			info,
			box,
			shader("water-shore-ground.frag", ShaderStage::Fragment, 4 + SHORE_IMAGES + MEMORY_IMAGES, 4)
		);
		Build.AddPipeline(
			Made.Shallow, info, box, shader("water-shallow.frag", ShaderStage::Fragment, 3 + SHORE_IMAGES, 4)
		);
		info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
		targets[0].blend_state = DARKEN;
		Build.AddPipeline(
			Made.CausticsUnder,
			info,
			shader("overlay.vert", ShaderStage::Vertex, 0, 0),
			shader("water-caustics-under.frag", ShaderStage::Fragment, 9 + SHORE_IMAGES, 4)
		);
		targets[0].blend_state = ADD;
		Build.AddPipeline(
			Made.Caustics,
			info,
			shader("water-caustics.vert", ShaderStage::Vertex, 0, 1),
			shader("water-caustics.frag", ShaderStage::Fragment, 0, 0)
		);
		// An installed document's own precisions, as its first frame would ask for them.
		state.AddTwins(Build);
	}

	namespace {
		// `LensWater` of the seas, lakes and rivers of round bodies.
		//
		// @param rivers Gives the water of a river its colour, or null.
		std::optional<RoundLens> RoundLensAt(
			const WaterSet &set,
			const WaterViewRow &view,
			const glm::mat4 &viewProjection,
			const Vector3 &eye,
			const RiverWindows *rivers
		) {
			if (set.Round == nullptr || !HasEye(viewProjection)) return std::nullopt;
			std::optional<RoundLens> lens = RoundLensOf(*set.Round, view, viewProjection, eye, LENS_REACH);
			if (lens && rivers != nullptr) {
				const std::optional<water::RiverSpot> river = rivers->SpotAt(*set.Round, eye);
				AddRivers(*lens, *set.Round, eye, river ? &*river : nullptr, view.Eye.w);
			}
			return lens;
		}
	}

	bool ViewRecording::EyeInWater() const {
		const WaterSet *set = WaterOf();
		if (set == nullptr) return false;
		const glm::mat4 &viewProjection = Prepared.Matrices.ViewProjection;
		return LensWater(*set, Prepared.Uniforms.Eye, viewProjection) ||
			   RoundLensAt(*set, {}, viewProjection, LensOf(Prepared.Uniforms), nullptr);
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
			EnterNamedPass(context.Name);
			if (water.Remember != nullptr && State->EnsureSurfaceSampler() &&
				water.UploadShores(Live.Command, shores, State->FrameCounter)) {
				ENGINE_PROFILE_CAT("water shore memory", core::ProfileCategory::Render);
				Result.ComputeDispatches += water.StepShoreMemory(
					Live.Command,
					shores,
					Prepared.Matrices.ViewProjection,
					LensOf(Prepared.Uniforms),
					State->Textures.PixelSampler(),
					State->SurfaceSampler,
					State->FrameCounter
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
		if (!EnsureWaterPipelines(*State, water)) return true;
		WaterScratch *scratch = water.EnsureScratch(lit.Width, lit.Height, lit.Format, State->FrameCounter);
		if (scratch == nullptr) {
			ENGINE_ERROR("water: could not allocate {}x{} copies", lit.Width, lit.Height);
			return true;
		}
		if (State->Caps.HasCompute && !std::exchange(water.SolidsTried, true)) {
			water.CountSolids = State->LoadComputePipeline("water-solids.comp", 1, 0, 0, 1, 64, 1);
			if (water.CountSolids == nullptr) ENGINE_ERROR("water solids: {}", SDL_GetError());
		}
		EnterNamedPass(context.Name);
		const View &source = *Input.Source;
		WaterSet &set = WorldOf(water, source);
		if (!water.EnsureBuffers(Live.Command) ||
			!water.UploadShores(Live.Command, set, State->FrameCounter) || !State->EnsureSurfaceSampler())
			return true;
		// Without room for them its rivers are left out, and no lake or sea with them.
		if (!water.UploadSections(
				Live.Command,
				set,
				Prepared.Matrices.ViewProjection,
				LensOf(Prepared.Uniforms),
				State->FrameCounter
			) &&
			!std::exchange(water.RoomReported, true))
			ENGINE_WARN("water: no room for the sections of rivers");
		for (WaterCells &cells : set.Cells) {
			// Stepped this frame, or drawn as it was sent.
			if (cells.StepFrame == State->FrameCounter) continue;
			const auto body = std::ranges::find(set.Field.Bodies, cells.Body, &water::CompiledWater::Body);
			(void)water.UploadDrawnCells(Live.Command, cells, *body->Cells);
		}
		// Its shores went on their way meanwhile, so both are there together.
		if (AwaitsGround()) return true;
		for (SDL_GPUTexture *drawn : {lit.Texture, depth.Texture, linear.Texture})
			InvalidateBackgroundTexture(drawn, context.Kind);

		const Impl::NamedTexture environment = ReadPort(context, core::Name("environment"));
		const Impl::NamedTexture shadow = ReadPort(context, core::Name("shadow"));
		const Impl::NamedTexture relief = ReadPort(context, core::Name("normal"));
		SDL_GPUSampler *const nearest = State->Textures.PixelSampler();
		const glm::mat4 &viewProjection = Prepared.Matrices.ViewProjection;
		WaterViewRow view = ViewRow(
			Prepared.Uniforms, Prepared.SceneLights, viewProjection, set, State->Terrain.get(), State->Place
		);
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
		const SDL_GPUTextureSamplerBinding tint = SunTintBinding();
		if (State->Beams.SunCascade.w > 0.5f) view.Sun.w = State->Beams.SunCascade.x > 0.5f ? 2.0f : 1.0f;
		// What the scene is made of, in the order both shaders of the net have them.
		std::array<SDL_GPUTextureSamplerBinding, 4> made;
		made.fill({State->FallbackTexture, nearest});
		view.Wind.w = 1.0f;
		for (size_t index = 0; const char *port : {"albedo", "normal", "material", "emissive"}) {
			const Impl::NamedTexture image = ReadPort(context, core::Name(port));
			if (image.IsValid()) made[index].texture = image.Texture;
			// Those images are larger than what was drawn into them. The lesser of both ways, so
			// that no pixel asks for one past that.
			const glm::vec2 drawn = glm::vec2(image.Width, image.Height) *
									glm::vec2(Prepared.Uniforms.Target.z, Prepared.Uniforms.Target.w) /
									glm::vec2(lit.Width, lit.Height);
			view.Wind.w = image.IsValid() ? std::min({view.Wind.w, drawn.x, drawn.y}) : 0.0f;
			++index;
		}
		const WaterSight sight(viewProjection, LensOf(Prepared.Uniforms), !HasEye(viewProjection));
		const WaterSeen seen = SeenOf(set, sight);
		const SDL_GPUViewport viewport{
			0, 0, static_cast<float>(lit.Width), static_cast<float>(lit.Height), 0, 1
		};
		SDL_GPUSampler *const smooth = State->Textures.Sampler();
		SDL_GPUBuffer *const sections = set.SectionRows != nullptr ? set.SectionRows : water.NoRows;

		SDL_GPUTexture *const paintedBack = DrawPaintedBack(set, seen, view, *scratch);
		SDL_GPUColorTargetInfo colour{};
		colour.texture = lit.Texture;
		colour.load_op = SDL_GPU_LOADOP_LOAD;
		colour.store_op = SDL_GPU_STOREOP_STORE;
		// The row to draw a box round the water line of a body with. That of a sea goes with
		// the eye.
		const auto boxOf = [&](const WaterDraw &draw) {
			WaterBodyRow row = draw.Row;
			if (draw.Kind != WaterKind::Ocean) return row;
			const Vector3 over = sight.EyeOver(row.Place.y);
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
			for (const size_t index : seen.Bodies) {
				const WaterDraw &draw = set.Bodies[index];
				if (shoreless(draw)) continue;
				const auto box = [&](uint32_t pieces, const WaterBodyRow &row) {
					SDL_PushGPUVertexUniformData(Live.Command, 1, &row, sizeof(row));
					SDL_PushGPUFragmentUniformData(Live.Command, 1, &row, sizeof(row));
					SDL_DrawGPUPrimitives(pass, 36, pieces, 0, 0);
					++Result.DrawCalls;
				};
				if (draw.Kind == WaterKind::River) {
					EachRun(set, seen, index, [&](const RiverRun &run, const WaterBodyRow &row) {
						box(run.Steps, row);
					});
					continue;
				}
				WaterBodyRow row = boxOf(draw);
				const water::CompiledWater &body = set.Field.Bodies[index];
				std::array<SDL_GPUTexture *, SHORE_IMAGES> images{};
				if (water.ShoreGround != nullptr && water.RemembersShore(set, body.Body))
					row.Shore = water.ShoreRowOf(set.ShoreOf(body.Body), images);
				box(1, row);
			}
			SDL_EndGPURenderPass(pass);
		}
		// Without a sun there is no net.
		const bool shines = view.Sun.y < 0.0f && glm::vec3(view.SunColour) != glm::vec3(0.0f);
		SDL_GPUTexture *tile = nullptr;
		const std::vector<NetImage> nets = NetsOf(*State, *Input.Source, set, seen.Bodies, shines, [&] {
			if (tile == nullptr) tile = DrawCaustics(*State, Live.Command, water, set.Seconds, Result);
			return tile;
		});
		const auto weather = State->WeatherFieldOf(Input.World, Prepared.Pipeline->Name);
		const bool shades = weather != nullptr && weather->Shadows.Texture != nullptr &&
							PlanetCloudCastsShadow(Prepared.CurrentLighting.EnvironmentState);
		RoundPass round = RoundPassOf(
			Live.Command,
			water,
			State->FrameCounter,
			set,
			view,
			viewProjection,
			LensOf(Prepared.Uniforms),
			State->Place,
			Prepared.Uniforms,
			shades ? weather->Shadows.LightingFor(Live.Command) : nullptr
		);
		const SDL_GPUTextureSamplerBinding clouds{
			round.Clouded ? weather->Shadows.Texture : tint.texture, State->WeatherSampler
		};
		// The net on the ground under round water, whose sun stands over the way up at the eye.
		NetImage roundNet{State->FallbackTexture, 0.0f};
		const bool byStill = ShowsRoundNet(round);
		if ((byStill || round.Rivers) && glm::vec3(view.SunColour) != glm::vec3(0.0f)) {
			// All of them share one picture, which is that of the sea where there is one.
			const core::Name netOf =
				byStill ? round.Surfaces.front().Net : round.Rivers->Set->Bodies.front().Net;
			if (const NetImage own = PictureOf(*State, *Input.Source, netOf); own.Texture != nullptr)
				roundNet = own;
			else if (tile == nullptr)
				tile = DrawCaustics(*State, Live.Command, water, set.Seconds, Result);
			if (roundNet.Even == 0.0f && tile != nullptr) roundNet.Texture = tile;
		}
		for (RoundSurface &surface : round.Surfaces)
			surface.Row.Net.y = roundNet.Even;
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
				const water::ShoreView shown = set.ShoreOf(body.Body);
				if (shown.Map == nullptr || !water.RemembersShore(set, body.Body)) continue;
				WaterBodyRow row = set.Bodies[index].Row;
				if (relief.IsValid()) {
					// The lesser of both, so that no pixel asks for one past what was drawn.
					const glm::vec4 &shares = Prepared.Uniforms.Target;
					const glm::vec2 drawn = glm::vec2(relief.Width, relief.Height) *
											glm::vec2(shares.z, shares.w) / glm::vec2(lit.Width, lit.Height);
					row.Drying.z = std::min(drawn.x, drawn.y);
				}
				const std::array<SDL_GPUTextureSamplerBinding, 4> own{
					SDL_GPUTextureSamplerBinding{linear.Texture, nearest},
					samplers[2],
					samplers[3],
					SDL_GPUTextureSamplerBinding{
						relief.IsValid() ? relief.Texture : State->FallbackTexture, nearest
					}
				};
				SDL_BindGPUFragmentSamplers(pass, 0, own.data(), static_cast<uint32_t>(own.size()));
				BindShore(
					pass, water, set, body.Body, nearest, static_cast<uint32_t>(own.size()), false, row
				);
				BindShoreLeft(
					pass,
					water,
					set,
					body.Body,
					State->SurfaceSampler,
					static_cast<uint32_t>(own.size()) + SHORE_IMAGES
				);
				const core::AABB bounds = ShoreBoundsOf(row, *shown.Map);
				WaterBodyRow box = row;
				box.Place.x = 0.5f * (bounds.Minimum.X + bounds.Maximum.X);
				box.Place.z = 0.5f * (bounds.Minimum.Z + bounds.Maximum.Z);
				box.Axes = {1.0f, 0.0f, 0.0f, 1.0f};
				box.Extent.x = 0.5f * (bounds.Maximum.X - bounds.Minimum.X);
				box.Extent.y = 0.5f * (bounds.Maximum.Z - bounds.Minimum.Z);
				box.Look.w = bounds.Maximum.Y - row.Place.y;
				if (!sight.Sees(bounds)) continue;
				SDL_PushGPUVertexUniformData(Live.Command, 1, &box, sizeof(box));
				SDL_PushGPUFragmentUniformData(Live.Command, 1, &row, sizeof(row));
				const WaterWaveRows &waves = set.Waves[set.Bodies[index].Waves];
				SDL_PushGPUFragmentUniformData(Live.Command, 2, waves.data(), sizeof(waves));
				SDL_DrawGPUPrimitives(pass, 36, 1, 0, 0);
				++Result.DrawCalls;
			}
			SDL_EndGPURenderPass(pass);
		}
		// Puts the net on what is seen from within water. `row` has no images of a shore yet.
		const auto causticsUnder = [&](const WaterViewRow &seenFrom,
									   WaterBodyRow row,
									   const WaterWaveRows &waves,
									   const NetImage &net,
									   ecs::Entity shored,
									   float restHeight) {
			SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(Live.Command, &colour, 1, nullptr);
			if (pass == nullptr) return false;
			State->Graphics.Bind(pass, water.CausticsUnder, PackTargetFormats(lit.Format));
			SDL_SetGPUViewport(pass, &viewport);
			const std::array<SDL_GPUTextureSamplerBinding, 3> own{
				SDL_GPUTextureSamplerBinding{linear.Texture, nearest},
				samplers[3],
				SDL_GPUTextureSamplerBinding{net.Texture, smooth}
			};
			SDL_BindGPUFragmentSamplers(pass, 0, own.data(), static_cast<uint32_t>(own.size()));
			row.Net.y = net.Even;
			BindShore(pass, water, set, shored, nearest, static_cast<uint32_t>(own.size()), false, row);
			constexpr uint32_t LATER = 3 + SHORE_IMAGES;
			SDL_BindGPUFragmentSamplers(pass, LATER, &tint, 1);
			SDL_BindGPUFragmentSamplers(pass, LATER + 1, made.data(), static_cast<uint32_t>(made.size()));
			const SDL_GPUTextureSamplerBinding back{
				paintedBack != nullptr ? paintedBack : State->FallbackTexture, nearest
			};
			SDL_BindGPUFragmentSamplers(pass, LATER + 1 + static_cast<uint32_t>(made.size()), &back, 1);
			SDL_PushGPUFragmentUniformData(Live.Command, 0, &seenFrom, sizeof(seenFrom));
			SDL_PushGPUFragmentUniformData(Live.Command, 1, &row, sizeof(row));
			SDL_PushGPUFragmentUniformData(Live.Command, 3, waves.data(), sizeof(waves));
			const glm::vec4 surface{restHeight, 0.0f, 0.0f, 0.0f};
			SDL_PushGPUFragmentUniformData(Live.Command, 2, &surface, sizeof(surface));
			SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
			SDL_EndGPURenderPass(pass);
			++Result.DrawCalls;
			return true;
		};
		if (const auto lens = LensWater(set, view.Eye, viewProjection); shines && lens) {
			const size_t index = lens->Index;
			const water::CompiledWater &body = set.Field.Bodies[index];
			// Seen from outside, the faces of water in the air put the net on what is in it.
			const bool within =
				(!body.Enclosed || InBox(body, {view.Eye.x, view.Eye.y, view.Eye.z}, 0.0f)) &&
				(body.Painted == nullptr || (paintedBack != nullptr && view.Eye.y < lens->Height));
			const WaterDraw &draw = set.Bodies[index];
			if (within && draw.Row.Drying.w > 0.0f &&
				!causticsUnder(
					view, draw.Row, set.Waves[draw.Waves], nets[index], lens->Body, lens->RestHeight
				))
				return false;
		}
		if (const auto lens = RoundLensAt(
				set, view, viewProjection, LensOf(Prepared.Uniforms), State->Water->RoundRivers.get()
			);
			lens && lens->View.Sun.y < 0.0f && glm::vec3(view.SunColour) != glm::vec3(0.0f) &&
			lens->Row.Drying.w > 0.0f &&
			!causticsUnder(lens->View, lens->Row, lens->Waves, roundNet, ecs::NULL_ENTITY, lens->RestHeight))
			return false;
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
			for (const size_t index : seen.Bodies) {
				const WaterDraw &draw = set.Bodies[index];
				if (!laps(draw)) continue;
				WaterBodyRow row = draw.Row, box = boxOf(draw);
				BindShore(
					pass,
					water,
					set,
					set.Field.Bodies[index].Body,
					nearest,
					static_cast<uint32_t>(own.size()),
					false,
					row
				);
				box.Look.w = row.Wind.z;
				SDL_PushGPUVertexUniformData(Live.Command, 1, &box, sizeof(box));
				SDL_PushGPUFragmentUniformData(Live.Command, 1, &row, sizeof(row));
				const WaterWaveRows &waves = set.Waves[draw.Waves];
				SDL_PushGPUFragmentUniformData(Live.Command, 2, waves.data(), sizeof(waves));
				SDL_DrawGPUPrimitives(pass, 36, 1, 0, 0);
				++Result.DrawCalls;
			}
			SDL_EndGPURenderPass(pass);
		}
		SDL_GPUColorTargetInfo distance = colour;
		distance.texture = linear.Texture;
		const std::array targets{colour, distance};
		SDL_GPUDepthStencilTargetInfo hidden = Live.DepthTarget;
		hidden.texture = depth.Texture;
		hidden.load_op = SDL_GPU_LOADOP_LOAD;
		hidden.store_op = SDL_GPU_STOREOP_STORE;
		hidden.cycle = false;
		const std::vector<WaterSeen> turns = InTurns(set, seen, viewProjection);
		WaterSeen falling = seen;
		std::erase_if(falling.Bodies, [&](uint32_t index) {
			const auto river = std::ranges::find(set.Rivers, index, &WaterRiver::Body);
			return river == set.Rivers.end() || river->Channels->RiverFalls().empty();
		});
		FindUnderWater(set, turns);
		SDL_GPUTexture *const ground = turns.size() > 1 ? water.EnsureGround(*scratch) : scratch->Depth;
		if (ground == nullptr) {
			ENGINE_ERROR("water: could not allocate {}x{} copies", lit.Width, lit.Height);
			return true;
		}
		for (size_t index = 0; index < turns.size(); ++index) {
			const WaterSeen &turn = turns[index];
			// Falls are water themselves, so no copy of the picture has them. Still water before
			// them mirrors them all the same.
			SDL_GPUTexture *const falls =
				view.Wind.x == 0.0f && !falling.Bodies.empty() && water.Falls != nullptr &&
						std::ranges::any_of(
							turn.Bodies,
							[&](uint32_t body) { return set.Bodies[body].Kind != WaterKind::River; }
						)
					? water.EnsureFalls(*scratch)
					: nullptr;
			// What glass behind this water takes of the sky, which is not in the picture yet.
			SDL_GPUTextureSamplerBinding takes{State->FallbackTexture, nearest};
			if (std::ranges::find(Live.UnderWater, index) != Live.UnderWater.end())
				if (SDL_GPUTexture *const found = DrawUnderWater(
						static_cast<uint8_t>(index), lit, scratch->Lit, linear.Texture, hidden
					))
					takes.texture = found;
			SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(Live.Command);
			const auto keep = [&](SDL_GPUTexture *from, SDL_GPUTexture *to) {
				const SDL_GPUTextureLocation source{from, 0, 0, 0, 0, 0}, destination{to, 0, 0, 0, 0, 0};
				SDL_CopyGPUTextureToTexture(copy, &source, &destination, lit.Width, lit.Height, 1, true);
			};
			keep(lit.Texture, scratch->Lit);
			if (falls != nullptr) keep(lit.Texture, falls);
			keep(linear.Texture, scratch->Depth);
			if (index == 0 && ground != scratch->Depth) keep(linear.Texture, ground);
			SDL_EndGPUCopyPass(copy);
			water.SolidsKnown = false;
			if (view.Wind.x == 0.0f)
				Result.ComputeDispatches += water.FindSolids(
					Live.Command,
					scratch->Depth,
					nearest,
					view.Screen.z,
					SeabedRowsOf(set.Round.get(), view, viewProjection)
				);
			if (falls != nullptr) {
				SDL_GPUColorTargetInfo mirrored = colour;
				mirrored.texture = falls;
				SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(Live.Command, &mirrored, 1, &hidden);
				if (pass == nullptr) return false;
				const TargetFormats formats = PackTargetFormats(lit.Format, depth.Format);
				State->Graphics.Bind(pass, water.Falls, formats);
				SDL_SetGPUViewport(pass, &viewport);
				SDL_BindGPUFragmentSamplers(pass, 0, &samplers[2], 2);
				// Drawn in one step, which reads no net, and falls mirror nothing.
				std::array<SDL_GPUTextureSamplerBinding, 3> even;
				even.fill({State->FallbackTexture, smooth});
				SDL_BindGPUFragmentSamplers(
					pass, 2 + SHORE_IMAGES + MEMORY_IMAGES, even.data(), static_cast<uint32_t>(even.size())
				);
				SDL_PushGPUFragmentUniformData(Live.Command, 3, set.Wakes.data(), sizeof(set.Wakes));
				WaterViewRow only = view;
				only.Wind.y = 1.0f;
				DrawSurfaces(
					Live.Command,
					pass,
					water,
					set,
					only,
					sight,
					falling,
					nearest,
					State->SurfaceSampler,
					2,
					{},
					nullptr,
					{},
					*State,
					{},
					Result
				);
				SDL_EndGPURenderPass(pass);
			}
			const std::array scenes{
				samplers[0], SDL_GPUTextureSamplerBinding{falls != nullptr ? falls : scratch->Lit, smooth}
			};

			SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(Live.Command, targets.data(), 2, &hidden);
			if (pass == nullptr) return false;
			const PaintedPass painted{
				.Device = paintedBack != nullptr ? State->PaintedWater.get() : nullptr,
				.Own = &water.Painted,
				.Usual = &water.Surface,
				.Formats = PackTargetFormats(std::array{lit.Format, linear.Format}, depth.Format),
				.Picture = std::nullopt,
				.Back = paintedBack
			};
			State->Graphics.Bind(
				pass,
				State->WireframeMode ? State->Graphics.Lines(water.Surface) : water.Surface,
				painted.Formats
			);
			SDL_SetGPUViewport(pass, &viewport);
			SDL_BindGPUFragmentSamplers(pass, 0, samplers.data(), static_cast<uint32_t>(samplers.size()));
			// Behind those of the shore and the net, which are each body's own.
			constexpr uint32_t LATER = 5 + SHORE_IMAGES + MEMORY_IMAGES;
			SDL_BindGPUFragmentSamplers(pass, LATER, &tint, 1);
			SDL_BindGPUFragmentSamplers(pass, LATER + 1, made.data(), static_cast<uint32_t>(made.size()));
			const std::array behind{takes, SDL_GPUTextureSamplerBinding{ground, nearest}};
			SDL_BindGPUFragmentSamplers(
				pass,
				LATER + 1 + static_cast<uint32_t>(made.size()),
				behind.data(),
				static_cast<uint32_t>(behind.size())
			);
			SDL_PushGPUFragmentUniformData(Live.Command, 3, set.Wakes.data(), sizeof(set.Wakes));
			// Round water reads the first. Flat water has the crowns there, which `DrawSurfaces` binds.
			SDL_GPUBuffer *const solids = water.SolidsKnown ? water.Solids : water.NoRows;
			const std::array rows{solids, solids};
			SDL_BindGPUFragmentStorageBuffers(pass, 0, rows.data(), static_cast<uint32_t>(rows.size()));
			const bool stills = !round.Surfaces.empty() && water.RoundSurface != nullptr,
					   rivers = round.Rivers && water.RoundRiver != nullptr;
			if (index == 0 && (stills || rivers)) {
				const auto bind = [&](const TargetPipeline &pipeline) {
					State->Graphics.Bind(
						pass,
						State->WireframeMode ? State->Graphics.Lines(pipeline) : pipeline,
						painted.Formats
					);
				};
				if (stills) bind(water.RoundSurface);
				SDL_PushGPUFragmentUniformData(Live.Command, 3, round.Wakes.data(), sizeof(round.Wakes));
				BindShoreLeft(
					pass,
					water,
					set,
					ecs::NULL_ENTITY,
					State->SurfaceSampler,
					uint32_t(samplers.size()) + SHORE_IMAGES
				);
				const SDL_GPUTextureSamplerBinding net{roundNet.Texture, smooth};
				SDL_BindGPUFragmentSamplers(
					pass, uint32_t(samplers.size()) + SHORE_IMAGES + MEMORY_IMAGES, &net, 1
				);
				if (round.Clouded) SDL_BindGPUFragmentSamplers(pass, LATER, &clouds, 1);
				if (stills)
					DrawRoundSurfaces(
						Live.Command,
						pass,
						water,
						set,
						round,
						nearest,
						State->SurfaceSampler,
						uint32_t(samplers.size()),
						Result,
						[&, bound = static_cast<const TargetPipeline *>(&water.RoundSurface)](
							const RoundSurface &surface
						) mutable {
							const SeaMouthRows &mouths = surface.Rows.Mouths;
							const TargetPipeline *wanted = &water.RoundSurface;
							if (mouths.Look.w > 0.0f)
								wanted = HasRiverLeaving(mouths) ? &water.RoundLeave : &water.RoundMouths;
							if (*wanted == nullptr) wanted = &water.RoundSurface;
							if (std::exchange(bound, wanted) != wanted) bind(*wanted);
						}
					);
				if (rivers) {
					bind(water.RoundRiver);
					const RiverView &seenRivers = *round.Rivers;
					SDL_PushGPUFragmentUniformData(
						Live.Command, 3, seenRivers.Wakes.data(), sizeof(seenRivers.Wakes)
					);
					DrawSurfaces(
						Live.Command,
						pass,
						water,
						*seenRivers.Set,
						seenRivers.View,
						seenRivers.Sight,
						seenRivers.Seen,
						nearest,
						State->SurfaceSampler,
						uint32_t(samplers.size()),
						std::span(&roundNet, 1),
						smooth,
						{},
						*State,
						{},
						Result,
						&seenRivers.Rows
					);
				}
				if (round.Clouded) SDL_BindGPUFragmentSamplers(pass, LATER, &tint, 1);
				SDL_PushGPUFragmentUniformData(Live.Command, 3, set.Wakes.data(), sizeof(set.Wakes));
				bind(water.Surface);
			}
			DrawSurfaces(
				Live.Command,
				pass,
				water,
				set,
				view,
				sight,
				turn,
				nearest,
				State->SurfaceSampler,
				static_cast<uint32_t>(samplers.size()),
				nets,
				smooth,
				scenes,
				*State,
				painted,
				Result
			);
			SDL_EndGPURenderPass(pass);
		}
		return true;
	}

	SDL_GPUTexture *ViewRecording::DrawPaintedBack(
		const WaterSet &set, const WaterSeen &seen, const WaterViewRow &view, WaterScratch &scratch
	) {
		const WaterResources &water = *State->Water;
		const auto found = std::ranges::find_if(seen.Bodies, [&](uint32_t index) {
			return set.Bodies[index].Kind == WaterKind::Painted;
		});
		if (found == seen.Bodies.end() || State->PaintedWater == nullptr || water.PaintedBack == nullptr ||
			!State->PaintedWater->Draws(TerrainEye::Camera))
			return nullptr;
		SDL_GPUTexture *const image = water.EnsurePaintedBack(scratch);
		if (image == nullptr) return nullptr;
		SDL_GPUColorTargetInfo target{};
		target.texture = image;
		target.clear_color = {NO_BACK, 0.0f, 0.0f, 0.0f};
		target.load_op = SDL_GPU_LOADOP_CLEAR;
		target.store_op = SDL_GPU_STOREOP_STORE;
		SDL_GPURenderPass *const pass = SDL_BeginGPURenderPass(Live.Command, &target, 1, nullptr);
		if (pass == nullptr) return nullptr;
		State->Graphics.Bind(pass, water.PaintedBack, PackTargetFormats(SDL_GPU_TEXTUREFORMAT_R16_FLOAT));
		const SDL_GPUViewport viewport{
			0.0f, 0.0f, static_cast<float>(scratch.Width), static_cast<float>(scratch.Height), 0.0f, 1.0f
		};
		SDL_SetGPUViewport(pass, &viewport);
		WaterBodyRow row = set.Bodies[*found].Row;
		BindShore(
			pass, water, set, set.Field.Bodies[*found].Body, State->Textures.PixelSampler(), 0, true, row
		);
		const WaterWaveRows &waves = set.Waves[set.Bodies[*found].Waves];
		SDL_PushGPUVertexUniformData(Live.Command, 0, &view, sizeof(view));
		SDL_PushGPUVertexUniformData(Live.Command, 1, &row, sizeof(row));
		SDL_PushGPUVertexUniformData(Live.Command, 2, waves.data(), sizeof(waves));
		SDL_PushGPUFragmentUniformData(Live.Command, 0, &view, sizeof(view));
		Result.DrawCalls += State->PaintedWater->DrawWater(
			Live.Command, pass, std::nullopt, Prepared.Matrices.ViewProjection
		);
		SDL_EndGPURenderPass(pass);
		return image;
	}

	void ViewRecording::FindUnderWater(const WaterSet &set, std::span<const WaterSeen> turns) {
		Live.UnderWater.clear();
		// Another pass that draws them knows nothing of this one.
		if (!Live.Activity.Transparent || !GraphEnabled(core::Name("transparent"))) return;
		const Vector3 eye{Prepared.Uniforms.Eye.x, Prepared.Uniforms.Eye.y, Prepared.Uniforms.Eye.z};
		for (uint32_t index = 0; index < Prepared.PlainTransparent; ++index) {
			const scene::DrawInstance &row =
				State->SceneInstances[State->DrawOrder[Prepared.OpaqueCount + index]];
			for (size_t turn = 0; turn < turns.size(); ++turn) {
				if (std::ranges::none_of(turns[turn].Bodies, [&](uint32_t body) {
						return SeenThrough(set, body, row.Frame, row.HalfExtent, eye);
					}))
					continue;
				if (Live.UnderWater.empty())
					Live.UnderWater.assign(Prepared.PlainTransparent, RecordingState::NO_WATER);
				Live.UnderWater[index] = static_cast<uint8_t>(turn);
				break;
			}
		}
	}

	SDL_GPUTexture *ViewRecording::DrawUnderWater(
		uint8_t turn,
		const Impl::NamedTexture &lit,
		SDL_GPUTexture *copy,
		SDL_GPUTexture *depth,
		const SDL_GPUDepthStencilTargetInfo &hidden
	) {
		ENGINE_PROFILE_CAT("blended parts under water", core::ProfileCategory::Render);
		const bool bends = GlassInView();
		SDL_GPUTexture *const takes = bends ? RecordEyeTint(depth, turn) : nullptr;
		SDL_GPUCopyPass *const kept = SDL_BeginGPUCopyPass(Live.Command);
		const SDL_GPUTextureLocation from{lit.Texture, 0, 0, 0, 0, 0}, to{copy, 0, 0, 0, 0, 0};
		SDL_CopyGPUTextureToTexture(kept, &from, &to, lit.Width, lit.Height, 1, true);
		SDL_EndGPUCopyPass(kept);

		SDL_GPUColorTargetInfo colour{};
		colour.texture = lit.Texture;
		colour.load_op = SDL_GPU_LOADOP_LOAD;
		colour.store_op = SDL_GPU_STOREOP_STORE;
		SDL_GPURenderPass *const pass = SDL_BeginGPURenderPass(Live.Command, &colour, 1, &hidden);
		if (pass == nullptr) return takes;
		const SDL_GPUViewport window{0.0f, 0.0f, float(lit.Width), float(lit.Height), 0.0f, 1.0f};
		SDL_SetGPUViewport(pass, &window);
		State->RefractionTexture = bends ? copy : nullptr;
		State->RefractionSampler = Live.Sampler;
		// What rays found at glass is for the nearest of it, which this is not.
		State->RefractionGuardTexture = nullptr;
		State->RefractionGuardTraced = false;
		SDL_PushGPUFragmentUniformData(Live.Command, 1, &Prepared.SceneLights, sizeof(Prepared.SceneLights));
		SDL_PushGPUFragmentUniformData(Live.Command, 2, &State->Beams, sizeof(State->Beams));
		const auto frame =
			FrameUniforms::OfScene(Prepared.Matrices.ViewProjection, Prepared.LightViewProjection);
		SDL_PushGPUVertexUniformData(Live.Command, 0, &frame, sizeof(frame));
		State->BindInstanceBuffers(pass);
		const SDL_GPUBufferBinding indices{State->Meshes.Indices(), 0};
		SDL_BindGPUIndexBuffer(pass, &indices, SDL_GPU_INDEXELEMENTSIZE_32BIT);
		DrawBlended(pass, PackTargetFormats(lit.Format, Live.DepthFormat), true, takes, turn);
		SDL_EndGPURenderPass(pass);
		State->RefractionTexture = nullptr;
		State->RefractionSampler = nullptr;
		return takes;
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
		const bool wet = WaterInSight() && !AwaitsGround() && State->Water->GridIndices != nullptr &&
						 State->Water->NoShore != nullptr;
		const std::span<const SDL_GPUTextureFormat> drawn(formats.data(), count);
		// The mark is cleared whatever is in sight, because the upscaler reads it.
		SDL_GPURenderPass *pass =
			SDL_BeginGPURenderPass(Live.Command, targets.data(), wet ? count : 1, nullptr);
		if (pass == nullptr) return false;
		if (wet && EnsureMotionPipeline(*State, *State->Water, drawn)) {
			WaterResources &water = *State->Water;
			WaterSet &set = WorldOf(water, *Input.Source);
			const TemporalView &kept = *Prepared.Temporal;
			const glm::mat4 &viewProjection = Prepared.Matrices.ViewProjection;
			WaterViewRow view = ViewRow(
				Prepared.Uniforms,
				Prepared.SceneLights,
				viewProjection,
				set,
				State->Terrain.get(),
				State->Place
			);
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
			const auto motionThere = [&](const RoundPass &round) {
				return WaterMotionRow{
					glm::mat4(glm::dmat4(kept.ViewProjection) * round.View->ToWorld),
					glm::mat4(glm::dmat4(kept.PreviousViewProjection) * round.View->ToWorld),
					motion.Clock
				};
			};
			// Its masks were made for the surface this view has already drawn.
			const RoundPass round = RoundPassOf(
				nullptr,
				water,
				State->FrameCounter,
				set,
				view,
				viewProjection,
				LensOf(Prepared.Uniforms),
				State->Place,
				Prepared.Uniforms
			);
			if (!round.Surfaces.empty() && water.RoundMotion != nullptr) {
				State->Graphics.Bind(pass, water.RoundMotion, PackTargetFormats(drawn));
				const WaterMotionRow there = motionThere(round);
				SDL_PushGPUFragmentUniformData(Live.Command, 3, &there, sizeof(there));
				DrawRoundSurfaces(
					Live.Command,
					pass,
					water,
					set,
					round,
					State->Textures.PixelSampler(),
					State->SurfaceSampler,
					1,
					Result,
					[](const RoundSurface &) {}
				);
				State->Graphics.Bind(pass, water.Motion, PackTargetFormats(drawn));
			}
			if (round.Rivers && water.RoundRiverMotion != nullptr) {
				State->Graphics.Bind(pass, water.RoundRiverMotion, PackTargetFormats(drawn));
				const WaterMotionRow there = motionThere(round);
				SDL_PushGPUFragmentUniformData(Live.Command, 3, &there, sizeof(there));
				DrawSurfaces(
					Live.Command,
					pass,
					water,
					*round.Rivers->Set,
					round.Rivers->View,
					round.Rivers->Sight,
					round.Rivers->Seen,
					State->Textures.PixelSampler(),
					nullptr,
					1,
					{},
					nullptr,
					{},
					*State,
					{},
					Result,
					&round.Rivers->Rows
				);
				State->Graphics.Bind(pass, water.Motion, PackTargetFormats(drawn));
			}
			SDL_PushGPUFragmentUniformData(Live.Command, 3, &motion, sizeof(motion));
			const WaterSight sight(viewProjection, LensOf(Prepared.Uniforms), !HasEye(viewProjection));
			DrawSurfaces(
				Live.Command,
				pass,
				water,
				set,
				view,
				sight,
				SeenOf(set, sight),
				State->Textures.PixelSampler(),
				nullptr,
				1,
				{},
				nullptr,
				{},
				*State,
				PaintedPass{
					.Device = State->PaintedWater.get(),
					.Own = &water.PaintedMotion,
					.Usual = &water.Motion,
					.Formats = PackTargetFormats(drawn),
					.Picture = std::nullopt
				},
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
		if (!EnsureWaterPipelines(*State, water) || !water.EnsureBuffers(Live.Command) ||
			!water.UploadShores(Live.Command, set, State->FrameCounter) || !State->EnsureSurfaceSampler())
			return;
		(void)water.UploadSections(
			Live.Command,
			set,
			Prepared.Matrices.ViewProjection,
			LensOf(Prepared.Uniforms),
			State->FrameCounter
		);
		for (WaterCells &cells : set.Cells) {
			const auto body = std::ranges::find(set.Field.Bodies, cells.Body, &water::CompiledWater::Body);
			// A mirror's picture comes before this frame's step, so it shows the last one.
			if (cells.Drawn != nullptr && cells.StepFrame != 0 && cells.CellsX == body->Cells->Grid.CellsX &&
				cells.CellsZ == body->Cells->Grid.CellsZ)
				continue;
			(void)water.UploadDrawnCells(Live.Command, cells, *body->Cells);
		}
		// The net on their beds, which cannot be drawn within the pass of a picture.
		if (set.Round != nullptr || std::ranges::any_of(set.Bodies, [](const WaterDraw &draw) {
				return draw.Row.Drying.w > 0.0f && draw.Row.Net.x < 1.0f && draw.Row.Look.z > 0.0f;
			}))
			(void)DrawCaustics(*State, Live.Command, water, set.Seconds, Result);
		set.PicturesFrame = State->FrameCounter;
	}

	bool ViewRecording::ShowsWaterPictures() const {
		const WaterSet *shown = WaterOf();
		return shown != nullptr && shown->PicturesFrame == State->FrameCounter && !AwaitsGround() &&
			   GraphEnabled(core::Name("water-surface"));
	}

	bool ViewRecording::MirrorsInWaterPicture(const glm::mat4 &viewProjection, const Vector3 &eye) {
		if (!ShowsWaterPictures() || Prepared.Refuses(scene::RenderFeature::Reflections)) return false;
		const bool flat = !HasEye(Prepared.Matrices.ViewProjection);
		WaterSet &set = WorldOf(*State->Water, *Input.Source);
		if (SeesRoundWater(viewProjection)) return true;
		return !SeenOf(set, WaterSight(viewProjection, eye, flat)).Bodies.empty();
	}

	bool ViewRecording::SeesRoundWater(const glm::mat4 &viewProjection) const {
		constexpr double BEDS_SEEN = 10'000.0;
		const WaterSet *set = WaterOf();
		const double radius = double(State->Place.Head[0].w);
		if (set == nullptr || set->Round == nullptr || !(radius > 0.0) || !HasEye(viewProjection) ||
			!ShowsWaterPictures() || Prepared.Refuses(scene::RenderFeature::Reflections))
			return false;
		const double high = std::max(double(State->Place.Head[1].w), 0.0);
		if (high > BEDS_SEEN) return false;
		// Of all it shows a corner looks lowest, unless it looks straight down. Waves stand a little over
		// the horizon.
		const float horizon =
			0.01f - static_cast<float>(std::sqrt(high * (2.0 * radius + high)) / (radius + high));
		const glm::vec3 up(State->Place.Head[0]);
		const glm::mat4 rows = glm::transpose(viewProjection);
		const glm::vec3 right(rows[0]), over(rows[1]), ahead(rows[3]);
		for (const glm::vec2 corner : {glm::vec2{-1, -1}, {1, -1}, {-1, 1}, {1, 1}}) {
			const glm::vec3 way = glm::cross(right - corner.x * ahead, over - corner.y * ahead);
			const float level =
				glm::dot(way, up) / glm::length(way) * (glm::dot(way, ahead) < 0.0f ? -1.0f : 1.0f);
			if (level < horizon) return true;
		}
		return false;
	}

	bool ViewRecording::KeepBeforeWater(
		const ForwardPicture &picture, SDL_GPURenderPass *&pass, std::optional<PictureBefore> &before
	) {
		if (!SeesRoundWater(picture.Rows.ViewProjection)) return true;
		const SDL_Rect &area = picture.Rows.Area;
		const Impl::NamedTexture &colour = picture.Colour, &depth = picture.Rows.Depth;
		const auto width = static_cast<uint32_t>(area.w), height = static_cast<uint32_t>(area.h);
		const WaterScratch *kept =
			State->Water->EnsureScratch(width, height, colour.Format, State->FrameCounter, depth.Format);
		if (kept == nullptr) return true;
		SDL_EndGPURenderPass(pass);
		pass = nullptr;
		SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(Live.Command);
		if (copy == nullptr) return false;
		const auto take = [&](SDL_GPUTexture *image, SDL_GPUTexture *into) {
			SDL_GPUTextureLocation from{}, to{};
			from.texture = image;
			from.x = static_cast<uint32_t>(area.x);
			from.y = static_cast<uint32_t>(area.y);
			to.texture = into;
			SDL_CopyGPUTextureToTexture(copy, &from, &to, width, height, 1, false);
		};
		take(colour.Texture, kept->Lit);
		take(depth.Texture, kept->Depth);
		SDL_EndGPUCopyPass(copy);
		const glm::vec2 half = 0.5f / glm::vec2(width, height);
		before = PictureBefore{kept->Lit, kept->Depth, {half, 1.0f - half}};
		const SDL_GPUViewport viewport{
			static_cast<float>(area.x),
			static_cast<float>(area.y),
			static_cast<float>(area.w),
			static_cast<float>(area.h),
			0.0f,
			1.0f
		};
		pass = OpenScenePass(
			colour.Texture,
			depth.Texture,
			PackTargetFormats(colour.Format, depth.Format),
			false,
			&viewport,
			Prepared.SceneLights,
			nullptr,
			WorldColourTarget::Hdr,
			true,
			true,
			true
		);
		return pass != nullptr;
	}

	void ViewRecording::DrawWaterPicture(
		SDL_GPURenderPass *pass,
		const FrameUniforms &frame,
		const glm::mat4 &viewProjection,
		const LightingUniforms &lighting,
		const Impl::NamedTexture &environment,
		uint32_t height,
		size_t place,
		const PictureBefore *before
	) {
		if (!ShowsWaterPictures()) return;
		const Vector3 eye{lighting.Eye.x, lighting.Eye.y, lighting.Eye.z};
		const bool flat = !HasEye(Prepared.Matrices.ViewProjection);
		WaterSet &set = WorldOf(*State->Water, *Input.Source);
		const WaterSight sight(viewProjection, eye, flat);
		const WaterSeen seen = SeenOf(set, sight);
		if (seen.Bodies.empty() && set.Round == nullptr) return;
		ENGINE_PROFILE_CAT("water picture", core::ProfileCategory::Portals);
		// A profile times it apart from the capture it is drawn into.
		const core::Name around = Live.TimedName;
		if (around.IsValid()) EnterNamedPass(PICTURE_PASS);
		WaterResources &water = *State->Water;
		const TargetFormats formats = State->ActiveFormats;
		const RainWorld *rain = State->ActiveRain;
		WaterViewRow view;
		view.ViewProjection = frame.ViewProjection;
		view.LightViewProjection = PictureSun();
		view.Eye = {eye.X, eye.Y, eye.Z, set.Seconds};
		const glm::vec2 pixel = PixelMetres(viewProjection, eye, height, flat);
		view.Images = {
			environment.IsValid() ? 1.0f : 0.0f, rain != nullptr ? rain->Rate : 0.0f, pixel.x, pixel.y
		};
		view.Sun = lighting.Direction;
		view.SunColour = lighting.Direct * State->Place.SunHere();
		view.Ambient = lighting.Ambient + lighting.OutdoorAmbient * State->Place.SkyHere();
		view.Shadow = {lighting.Flags.x, lighting.Flags.y, 0.0f, 0.0f};
		view.FogColour = lighting.FogColour;
		view.Fog = lighting.Fog;
		view.Wind.z = static_cast<float>(set.WakeCount);
		const ShadowBinding shadow = ShadowBindings();
		const std::array<SDL_GPUTextureSamplerBinding, 2> samplers{
			SDL_GPUTextureSamplerBinding{
				environment.IsValid() ? environment.Texture : State->FallbackTexture,
				State->Textures.Sampler()
			},
			SDL_GPUTextureSamplerBinding{shadow.Texture, shadow.Sampler},
		};
		SDL_BindGPUFragmentSamplers(pass, 0, samplers.data(), static_cast<uint32_t>(samplers.size()));
		SDL_PushGPUFragmentUniformData(Live.Command, 3, set.Wakes.data(), sizeof(set.Wakes));
		// Water mirrors what stands in the picture, where there is a copy of it, and round water finds its
		// bed there.
		std::array<SDL_GPUTextureSamplerBinding, 2> stood;
		stood.fill({State->FallbackTexture, State->SurfaceSampler});
		if (before != nullptr) {
			view.InverseViewProjection = PassUnclip::OfScene(viewProjection);
			view.CameraDepth = {
				viewProjection[0][3], viewProjection[1][3], viewProjection[2][3], viewProjection[3][3]
			};
			view.Screen = {0.0f, 0.0f, Prepared.Uniforms.Planes.y, Prepared.Uniforms.Planes.x};
			PlaceLamps(view, Prepared.SceneLights);
			view.Mirrored = before->Part;
			stood[0].texture = before->Colour;
			stood[1] = {before->Depth, State->Textures.PixelSampler()};
		}
		constexpr uint32_t NET_IMAGE = 2 + SHORE_IMAGES + MEMORY_IMAGES;
		SDL_BindGPUFragmentSamplers(pass, NET_IMAGE + 1, stood.data(), static_cast<uint32_t>(stood.size()));
		const bool sunlit = view.Sun.y < 0.0f && glm::vec3(view.SunColour) != glm::vec3(0.0f);
		const auto drawnTile = [&] {
			return water.CausticsSeconds == set.Seconds ? water.CausticsTile : nullptr;
		};
		RoundPass round = RoundPassOf(
			nullptr, water, State->FrameCounter, set, view, viewProjection, eye, State->Place, lighting
		);
		if (!round.Surfaces.empty() && water.RoundPicture != nullptr) {
			State->Graphics.Bind(pass, water.RoundPicture, formats);
			NetImage net{State->FallbackTexture, 0.0f};
			if (before != nullptr && ShowsRoundNet(round) && glm::vec3(view.SunColour) != glm::vec3(0.0f)) {
				if (const NetImage own = PictureOf(*State, *Input.Source, round.Surfaces.front().Net);
					own.Texture != nullptr)
					net = own;
				else if (SDL_GPUTexture *const tile = drawnTile())
					net.Texture = tile;
			}
			for (RoundSurface &surface : round.Surfaces)
				surface.Row.Net.y = net.Even;
			const SDL_GPUTextureSamplerBinding shines{net.Texture, State->Textures.Sampler()};
			SDL_BindGPUFragmentSamplers(pass, NET_IMAGE, &shines, 1);
			SDL_PushGPUFragmentUniformData(Live.Command, 3, round.Wakes.data(), sizeof(round.Wakes));
			BindShoreLeft(
				pass,
				water,
				set,
				ecs::NULL_ENTITY,
				State->SurfaceSampler,
				static_cast<uint32_t>(samplers.size()) + SHORE_IMAGES
			);
			DrawRoundSurfaces(
				Live.Command,
				pass,
				water,
				set,
				round,
				State->Textures.PixelSampler(),
				State->SurfaceSampler,
				static_cast<uint32_t>(samplers.size()),
				Result,
				[](const RoundSurface &) {}
			);
			SDL_PushGPUFragmentUniformData(Live.Command, 3, set.Wakes.data(), sizeof(set.Wakes));
		}
		if (round.Rivers && water.RoundRiverPicture != nullptr) {
			State->Graphics.Bind(pass, water.RoundRiverPicture, formats);
			SDL_PushGPUFragmentUniformData(
				Live.Command, 3, round.Rivers->Wakes.data(), sizeof(round.Rivers->Wakes)
			);
			DrawSurfaces(
				Live.Command,
				pass,
				water,
				*round.Rivers->Set,
				round.Rivers->View,
				round.Rivers->Sight,
				round.Rivers->Seen,
				State->Textures.PixelSampler(),
				State->SurfaceSampler,
				static_cast<uint32_t>(samplers.size()),
				{},
				nullptr,
				{},
				*State,
				{},
				Result,
				&round.Rivers->Rows
			);
			SDL_PushGPUFragmentUniformData(Live.Command, 3, set.Wakes.data(), sizeof(set.Wakes));
		}
		const std::vector<NetImage> nets = NetsOf(*State, *Input.Source, set, seen.Bodies, sunlit, drawnTile);
		// Both steps of one body before the next, or a river that fades out over a lake would
		// take the lake's light away.
		WaterSeen one = seen;
		for (const uint32_t body : seen.Bodies) {
			one.Bodies.assign(1, body);
			for (size_t step = 0; step < water.Picture.size(); ++step) {
				view.Wind.x = static_cast<float>(step + 1);
				State->Graphics.Bind(pass, water.Picture[step], formats);
				DrawSurfaces(
					Live.Command,
					pass,
					water,
					set,
					view,
					sight,
					one,
					State->Textures.PixelSampler(),
					State->SurfaceSampler,
					static_cast<uint32_t>(samplers.size()),
					nets,
					State->Textures.Sampler(),
					{},
					*State,
					PaintedPass{
						.Device = State->PaintedWater.get(),
						.Own = &water.PaintedPicture[step],
						.Usual = &water.Picture[step],
						.Formats = formats,
						.Picture = place
					},
					Result
				);
			}
		}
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
		if (water.NoShore == nullptr) return true;
		const glm::mat4 &viewProjection = Prepared.Matrices.ViewProjection;
		WaterViewRow view = ViewRow(
			Prepared.Uniforms, Prepared.SceneLights, viewProjection, set, State->Terrain.get(), State->Place
		);
		view.Screen = {
			1.0f / static_cast<float>(image.Width),
			1.0f / static_cast<float>(image.Height),
			Prepared.Uniforms.Planes.y,
			Prepared.Uniforms.Planes.x
		};
		// Not zero: with parallel rays each pixel looks from its own place on the lens.
		view.Images.w = HasEye(viewProjection) ? 0.0f : 1.0f;
		const auto found = LensWater(set, Prepared.Uniforms.Eye, viewProjection);
		std::optional<RoundLens> round;
		if (!found)
			round = RoundLensAt(
				set, view, viewProjection, LensOf(Prepared.Uniforms), State->Water->RoundRivers.get()
			);
		if (!found && !round) return true;
		if (round) view = round->View;
		WaterBodyRow row = round ? round->Row : set.Bodies[found->Index].Row;
		const WaterWaveRows &waves = round ? round->Waves : set.Waves[set.Bodies[found->Index].Waves];
		const ecs::Entity shored = round ? ecs::NULL_ENTITY : set.Field.Bodies[found->Index].Body;
		const glm::vec2 surface =
			round ? glm::vec2(1.0f, round->RestHeight) : glm::vec2(found->WaveShare, found->RestHeight);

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
		SDL_PushGPUFragmentUniformData(Live.Command, 2, waves.data(), sizeof(waves));
		for (const bool scatter : {false, true}) {
			State->Graphics.Bind(
				pass, scatter ? water.Scatter : water.Absorb, PackTargetFormats(image.Format)
			);
			SDL_BindGPUFragmentSamplers(pass, 0, &sampled, 1);
			BindShore(pass, water, set, shored, sampled.sampler, 1, false, row);
			SDL_PushGPUFragmentUniformData(Live.Command, 1, &row, sizeof(row));
			const UnderwaterStep step{{scatter ? 1.0f : 0.0f, surface.x, surface.y, 0.0f}};
			SDL_PushGPUFragmentUniformData(Live.Command, 3, &step, sizeof(step));
			SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
		}
		SDL_EndGPURenderPass(pass);
		Result.DrawCalls += 2;
		Count(RenderCounter::WaterUnderwaterViews, 1);
		return true;
	}
}
