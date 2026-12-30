// The crowns of a view's plants from above, so what is under them gets less of the
// sky's light. `crown-sky.glsl` reads the map; the plants are the ones `Prepare` brought.

#include "ContentHash.hpp"
#include "SceneDepth.hpp"
#include "foliage/FoliageDevice.hpp"
#include "raytrace/GeometryScene.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/View.hpp>
#include <engine/scene/foliage/FoliageShade.hpp>

#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/trigonometric.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <span>
#include <utility>
#include <vector>

namespace engine::render {
	namespace {
		constexpr SDL_GPUTextureFormat CROWN_FORMAT = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
		// From straight up, the slant its second disc stands for: the middle of the rings of
		// `CrownSky` that read it.
		constexpr float CROWN_SLANT = 60.0f;
		// How often a map is drawn again at once when what is in it changes, and the frames after
		// which it may be once more. While a wood arrives something changes in every frame, and
		// each time all of its crowns are drawn.
		constexpr uint32_t CROWN_TURNS = 12;
		constexpr uint64_t CROWN_REST = 8;
		// Cells across a crown when it is asked how much light it stops.
		constexpr int CROWN_CELLS = 64;
		// Cells it looks at in one direction before it takes the rest of the mesh to be under
		// what it has. A tree takes a tenth of that; triangles as large as the crown take more.
		constexpr int CROWN_WORK = 1 << 22;
		// A crown stops no more than this, so that how thick it is stays a number.
		constexpr double CROWN_MOST = 0.98;

		// `Cover` of `crown-cover.vert`.
		struct CrownUniforms {
			CrownFrame Frame;
			glm::vec4 Position{0.0f}, Rotation{0.0f}, Crown{0.0f}, Discs{0.0f};
			glm::uvec4 Range{0};
		};

		// `Copy` of `crown-rows.comp`, which is also how its rows begin.
		struct CrownRowsUniforms {
			CrownFrame Frame;
			glm::uvec4 Shape{0};
		};

		// The first copied level's side, and the texels of all of them down to one.
		constexpr uint32_t CROWN_ROWS_SIDE = CROWN_SIDE / CROWN_ROWS_SKIP;
		constexpr uint32_t CROWN_ROWS = (CROWN_ROWS_SIDE * CROWN_ROWS_SIDE * 4 - 1) / 3;

		// The share of light a ball stops over its whole outline that takes `thick` of it
		// through the middle, as `1 - exp(-thick)`.
		double StopsOf(double thick) {
			if (thick < 1e-3) return thick * 2.0 / 3.0;
			return 1.0 - 2.0 * (1.0 - (1.0 + thick) * std::exp(-thick)) / (thick * thick);
		}
	}

	namespace {
		// What a crown stops of a light along one slant, and the second moment of it.
		struct CrownStop {
			double Covered = 0.0, Spread = 0.0;
		};

		CrownStop CrownStopOf(
			const GeometryMesh &mesh,
			std::span<const uint32_t> triangles,
			std::span<const float> solid,
			const glm::vec3 &middle,
			int side,
			float slope
		) {
			std::vector<glm::vec2> places(mesh.Positions.size());
			for (size_t at = 0; at < places.size(); ++at) {
				const glm::vec3 point = mesh.Positions[at] - middle;
				places[at] = {point.x, point.z};
				places[at][side] += point.y * slope;
			}
			float reach = 1e-3f;
			for (const uint32_t triangle : triangles)
				for (int corner = 0; corner < 3; ++corner) {
					const glm::vec2 place = glm::abs(places[mesh.Indices[triangle * 3 + corner]]);
					if (std::isfinite(place.x) && std::isfinite(place.y))
						reach = std::max({reach, place.x, place.y});
				}
			const float cell = 2.0f * reach / float(CROWN_CELLS);
			// What each cell of a flat ground lets through.
			std::vector<float> ground(size_t(CROWN_CELLS) * CROWN_CELLS, 1.0f);
			int work = CROWN_WORK;
			for (const uint32_t triangle : triangles) {
				glm::vec2 corners[3];
				bool whole = true;
				for (int corner = 0; corner < 3; ++corner) {
					corners[corner] = (places[mesh.Indices[triangle * 3 + corner]] + reach) / cell;
					whole = whole && std::isfinite(corners[corner].x) && std::isfinite(corners[corner].y);
				}
				if (!whole) continue;
				const glm::vec2 a = corners[1] - corners[0], b = corners[2] - corners[0];
				const float turned = a.x * b.y - a.y * b.x;
				if (turned == 0.0f) continue;
				const float way = turned > 0.0f ? 1.0f : -1.0f;
				const size_t run = mesh.Runs.empty() ? 0 : mesh.Runs[triangle];
				const float passes = 1.0f - (run < solid.size() ? solid[run] : 1.0f);
				const glm::vec2 low = glm::min(corners[0], glm::min(corners[1], corners[2]));
				const glm::vec2 high = glm::max(corners[0], glm::max(corners[1], corners[2]));
				const glm::ivec2 from = glm::max(glm::ivec2(low), 0);
				const glm::ivec2 to = glm::min(glm::ivec2(high), CROWN_CELLS - 1);
				work -= (to.x - from.x + 1) * (to.y - from.y + 1);
				if (work < 0) break;
				// Cells whose middle it covers. A row has no branch in it, so that it is worked
				// out some cells at a time.
				for (int y = from.y; y <= to.y; ++y) {
					float starts[3], steps[3];
					for (int corner = 0; corner < 3; ++corner) {
						const glm::vec2 edge = (corners[(corner + 1) % 3] - corners[corner]) * way;
						const glm::vec2 along = glm::vec2(from.x, y) + 0.5f - corners[corner];
						starts[corner] = edge.x * along.y - edge.y * along.x;
						steps[corner] = -edge.y;
					}
					float *const row = &ground[size_t(y) * CROWN_CELLS + size_t(from.x)];
					for (int x = 0; x <= to.x - from.x; ++x) {
						const float at = float(x);
						const float first = starts[0] + steps[0] * at, second = starts[1] + steps[1] * at,
									third = starts[2] + steps[2] * at;
						const float least = first < second ? first : second;
						row[x] *= (least < third ? least : third) >= 0.0f ? passes : 1.0f;
					}
				}
			}
			CrownStop stop;
			for (int y = 0; y < CROWN_CELLS; ++y)
				for (int x = 0; x < CROWN_CELLS; ++x) {
					const double stops = 1.0 - ground[size_t(y) * CROWN_CELLS + size_t(x)];
					const glm::dvec2 at = (glm::dvec2(x, y) + 0.5) * double(cell) - double(reach);
					stop.Covered += stops * cell * cell;
					stop.Spread += stops * cell * cell * glm::dot(at, at);
				}
			return stop;
		}
	}

	std::array<glm::vec2, 2> FoliageCoversOf(
		const GeometryMesh &mesh,
		std::span<const uint32_t> triangles,
		std::span<const float> solid,
		const glm::vec3 &middle
	) {
		std::array<glm::vec2, 2> covers{};
		// From above, and slanted from two sides, as a crown is not round.
		std::array<CrownStop, 3> stops;
		parallel::Jobs::For(
			stops.size(),
			1,
			[&](size_t first, size_t last) {
				for (size_t index = first; index < last; ++index)
					stops[index] = CrownStopOf(
						mesh,
						triangles,
						solid,
						middle,
						index == 2 ? 1 : 0,
						index == 0 ? 0.0f : std::tan(glm::radians(CROWN_SLANT))
					);
			},
			2
		);
		for (size_t disc = 0; disc < covers.size(); ++disc) {
			const double covered = disc == 0 ? stops[0].Covered : (stops[1].Covered + stops[2].Covered) / 2.0;
			const double spread = disc == 0 ? stops[0].Spread : (stops[1].Spread + stops[2].Spread) / 2.0;
			if (covered <= 0.0) continue;
			// An even disc spreads by half its radius squared.
			const double radius = std::sqrt(2.0 * spread / covered);
			const double share = std::min(covered / (glm::pi<double>() * radius * radius), CROWN_MOST);
			double thin = 0.0, thick = 64.0;
			for (int step = 0; step < 40; ++step) {
				const double between = (thin + thick) / 2.0;
				(StopsOf(between) < share ? thin : thick) = between;
			}
			covers[disc] = {float(radius), float(thin)};
		}
		return covers;
	}

	void FoliageDevice::ListCrowns(const CrownFrame &frame) {
		ENGINE_PROFILE_CAT("foliage crowns", core::ProfileCategory::Render);
		CrownCalls.clear();
		const Stock &stock = Now->Plants;
		const glm::vec2 centre = glm::vec2(frame.Window) + CROWN_SPAN * 0.5f;
		const bool round = frame.Origin.w > 0.0f;
		const glm::vec3 sides[2] = {
			round ? glm::vec3(frame.Across) : glm::vec3(1.0f, 0.0f, 0.0f),
			round ? glm::vec3(frame.Along) : glm::vec3(0.0f, 0.0f, 1.0f)
		};
		for (const Plot &plot : stock.Plots) {
			if (std::ranges::none_of(plot.Kinds, [&](uint32_t kind) {
					return Now->Own.Ladders[kind].Row.Crown.w > 0.0f;
				}))
				continue;
			const glm::mat3 turn = glm::mat3_cast(plot.Turn);
			for (uint32_t slot = plot.First; slot < plot.First + plot.Count; ++slot) {
				const FoliageBatchRow &batch = stock.Rows[slot];
				const Ladder &ladder = Now->Own.Ladders[batch.Range[2]];
				if (batch.Range[1] == 0 || ladder.Row.Crown.w <= 0.0f) continue;
				const FoliageCrown &crown = ladder.Crown;
				const float largest = batch.High.w;
				const float reach = std::max(crown.Covers[0].x, crown.Covers[1].x) * largest;
				// Grass is too small for the map and shades next to nothing.
				if (reach < CROWN_TEXEL * CROWN_LEAST) continue;
				const float away = reach + glm::length(crown.Centre) * largest + CROWN_TEXEL * 2.0f;
				const glm::vec3 low(batch.Low), high(batch.High);
				const glm::vec3 middle = plot.At + turn * ((low + high) * 0.5f), half = (high - low) * 0.5f;
				const glm::vec3 lies = CrownPlace(frame, middle);
				// Metres the box reaches along a side of the map. Below the zero height of a body
				// places lie further apart on it than they are.
				const auto wide = [&](const glm::vec3 &side) {
					const float box = std::abs(glm::dot(turn[0], side)) * half.x +
									  std::abs(glm::dot(turn[1], side)) * half.y +
									  std::abs(glm::dot(turn[2], side)) * half.z + away;
					if (!round) return box;
					const float over = frame.Origin.w + lies.y - glm::length(half) - away;
					return box * std::max(frame.Origin.w / std::max(over, frame.Origin.w * 0.5f), 1.0f);
				};
				if (std::abs(lies.x - centre.x) > wide(sides[0]) + CROWN_SPAN * 0.5f ||
					std::abs(lies.z - centre.y) > wide(sides[1]) + CROWN_SPAN * 0.5f)
					continue;
				const float shade = scene::FoliageShadeOf(ladder.Look.CrownShade);
				CrownCall &call = CrownCalls.emplace_back();
				call.Position = glm::vec4(plot.At, CROWN_TEXEL * 1.5f);
				call.Rotation = batch.Rotation;
				call.Crown = glm::vec4(crown.Centre, crown.Half.y);
				call.Discs = {
					crown.Covers[0].x, crown.Covers[0].y * shade, crown.Covers[1].x, crown.Covers[1].y * shade
				};
				call.Range = {batch.Range[0], batch.Range[1], batch.Range[3], 0};
			}
		}
	}

	bool FoliageDevice::CrownsDue(
		const core::Vector3 &eye, const scene::PlanetSet::Body *body, bool wanted, bool shades
	) {
		if (Now == nullptr) return false;
		Scene &scene = *Now;
		scene.CrownShades = shades;
		CrownMap &shade = scene.Shade;
		shade.Frame = {};
		scene.CrownOwed = false;
		if (!wanted || !Ready || Arena.Handle == nullptr || scene.Listed != Serial) return false;
		if (std::ranges::none_of(scene.Own.Ladders, [](const Ladder &ladder) {
				return ladder.Row.Crown.w > 0.0f;
			}))
			return false;
		const CrownStand stand = CrownStandOf(body, eye, scene.CrownStands);
		// Everything the map may be made of. What of it is in the window is only listed when
		// some of it is another.
		const uint64_t from =
			ContentHash().Add(scene.Plants.Content).Add(scene.Own.Content).AddRow(stand).Value();
		const bool drawn = shade.Image != nullptr;
		if (drawn) shade.Frame = scene.CrownDrawn;
		if (drawn && scene.CrownFrom == from) return false;
		if (!drawn) {
			scene.CrownTurns = CROWN_TURNS;
			scene.CrownTurned = Serial;
		} else if (const uint64_t rests = (Serial - scene.CrownTurned) / CROWN_REST; rests != 0) {
			scene.CrownTurns = uint32_t(std::min<uint64_t>(scene.CrownTurns + rests, CROWN_TURNS));
			scene.CrownTurned += rests * CROWN_REST;
		}
		if (scene.CrownTurns == 0) {
			scene.CrownOwed = true;
			return false;
		}
		const CrownFrame frame = CrownFrameOf(stand, eye);
		ListCrowns(frame);
		scene.CrownFrom = from;
		ENGINE_DELTA_ROWS("render.foliage.crowns.list", scene.Plants.Rows.size(), CrownCalls.size());
		// A sum, so the order of the fields does not count.
		uint64_t calls = 0;
		for (const CrownCall &call : CrownCalls)
			calls += ContentHash().AddRow(call).Value();
		const uint64_t key = ContentHash().Add(calls).AddRow(stand).Value();
		if (drawn && key == scene.CrownKey) return false;
		--scene.CrownTurns;
		scene.CrownKey = key;
		scene.CrownStands = stand;
		scene.CrownDrawn = frame;
		return true;
	}

	void FoliageDevice::RecordCrowns(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command) {
		ENGINE_PROFILE_CAT("draw crowns from above", core::ProfileCategory::Render);
		if (Now == nullptr || !LoadCrowns(state) || !LoadCrownMap(state.Device, Now->Shade)) return;
		CrownMap &map = Now->Shade;
		ENGINE_DELTA("render.foliage.crowns.draw");
		const CrownFrame &frame = Now->CrownDrawn;
		CrownUniforms uniforms;
		uniforms.Frame = frame;
		SDL_GPUColorTargetInfo target{};
		target.texture = Thick;
		target.load_op = SDL_GPU_LOADOP_CLEAR;
		target.store_op = SDL_GPU_STOREOP_STORE;
		target.cycle = true;
		SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(command, &target, 1, nullptr);
		if (pass == nullptr) return;
		SDL_BindGPUGraphicsPipeline(pass, CrownCover);
		SDL_BindGPUVertexStorageBuffers(pass, 0, &Arena.Handle, 1);
		for (const CrownCall &call : CrownCalls) {
			uniforms.Position = call.Position;
			uniforms.Rotation = call.Rotation;
			uniforms.Crown = call.Crown;
			uniforms.Discs = call.Discs;
			uniforms.Range.x = call.Range[0];
			SDL_PushGPUVertexUniformData(command, 0, &uniforms, sizeof(uniforms));
			SDL_DrawGPUPrimitives(pass, 6, call.Range[1], 0, 0);
			++Last.CrownDraws;
			Last.Crowns += call.Range[1];
		}
		SDL_EndGPURenderPass(pass);
		target.texture = map.Image;
		target.load_op = SDL_GPU_LOADOP_DONT_CARE;
		pass = SDL_BeginGPURenderPass(command, &target, 1, nullptr);
		if (pass == nullptr) return;
		state.Graphics.Bind(pass, CrownClosed, PackTargetFormats(CROWN_FORMAT));
		const SDL_GPUTextureSamplerBinding thick{Thick, CrownSampler};
		SDL_BindGPUFragmentSamplers(pass, 0, &thick, 1);
		SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
		SDL_EndGPURenderPass(pass);
		SDL_GenerateMipmapsForGPUTexture(command, map.Image);
		SDL_GPUStorageBufferReadWriteBinding rows{};
		rows.buffer = map.Rows;
		rows.cycle = true;
		SDL_GPUComputePass *const copy = SDL_BeginGPUComputePass(command, nullptr, 0, &rows, 1);
		if (copy == nullptr) return;
		SDL_BindGPUComputePipeline(copy, CrownCopy);
		const SDL_GPUTextureSamplerBinding image{map.Image, CrownSampler};
		SDL_BindGPUComputeSamplers(copy, 0, &image, 1);
		const CrownRowsUniforms shape{
			frame, {CROWN_ROWS_SIDE, CROWN_ROWS_SKIP, uint32_t(std::bit_width(CROWN_ROWS_SIDE)), 0}
		};
		SDL_PushGPUComputeUniformData(command, 0, &shape, sizeof(shape));
		SDL_DispatchGPUCompute(copy, (CROWN_ROWS + 63) / 64, 1, 1);
		SDL_EndGPUComputePass(copy);
		map.Frame = frame;
	}

	bool FoliageDevice::LoadCrowns(RendererAccess::Impl &state) {
		if (std::exchange(CrownsTried, true)) return CrownsReady;
		SDL_GPUTextureCreateInfo info{};
		info.type = SDL_GPU_TEXTURETYPE_2D;
		info.format = CROWN_FORMAT;
		info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
		info.width = info.height = CROWN_SIDE;
		info.layer_count_or_depth = 1;
		info.num_levels = 1;
		Thick = gpu::CreateTexture(state.Device, &info);
		SDL_GPUSamplerCreateInfo sampler{};
		sampler.min_filter = sampler.mag_filter = SDL_GPU_FILTER_LINEAR;
		sampler.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
		sampler.address_mode_u = sampler.address_mode_v = sampler.address_mode_w =
			SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
		sampler.max_lod = 16.0f;
		CrownSampler = SDL_CreateGPUSampler(state.Device, &sampler);

		SDL_GPUShader *const vertex =
			state.LoadShader("crown-cover.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1, 1);
		SDL_GPUShader *const fragment =
			state.LoadShader("crown-cover.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 0, 0);
		SDL_GPUColorTargetDescription adds{};
		adds.format = CROWN_FORMAT;
		adds.blend_state.enable_blend = true;
		adds.blend_state.color_blend_op = adds.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
		adds.blend_state.src_color_blendfactor = adds.blend_state.dst_color_blendfactor =
			adds.blend_state.src_alpha_blendfactor = adds.blend_state.dst_alpha_blendfactor =
				SDL_GPU_BLENDFACTOR_ONE;
		SDL_GPUGraphicsPipelineCreateInfo pipeline{};
		pipeline.vertex_shader = vertex;
		pipeline.fragment_shader = fragment;
		pipeline.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
		pipeline.target_info.color_target_descriptions = &adds;
		pipeline.target_info.num_color_targets = 1;
		if (vertex != nullptr && fragment != nullptr)
			CrownCover = SDL_CreateGPUGraphicsPipeline(state.Device, &pipeline);
		if (vertex != nullptr) SDL_ReleaseGPUShader(state.Device, vertex);
		if (fragment != nullptr) SDL_ReleaseGPUShader(state.Device, fragment);
		CrownCopy = state.LoadComputePipeline("crown-rows.comp", 1, 0, 0, 1, 64, 1, 1);
		CrownsReady =
			Thick != nullptr && CrownCopy != nullptr && CrownSampler != nullptr && CrownCover != nullptr &&
			state.EnsureFullscreen(CrownClosed, "crown-closed.frag", 1, 0, std::array{CROWN_FORMAT});
		if (!CrownsReady)
			ENGINE_WARN("foliage: crowns do not shade the ground under them: {}", SDL_GetError());
		return CrownsReady;
	}

	bool FoliageDevice::LoadCrownMap(SDL_GPUDevice *device, CrownMap &map) {
		if (map.Image != nullptr) return true;
		SDL_GPUTextureCreateInfo info{};
		info.type = SDL_GPU_TEXTURETYPE_2D;
		info.format = CROWN_FORMAT;
		info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
		info.width = info.height = CROWN_SIDE;
		info.layer_count_or_depth = 1;
		info.num_levels = uint32_t(std::bit_width(CROWN_SIDE));
		map.Image = gpu::CreateTexture(device, &info);
		SDL_GPUBufferCreateInfo rows{};
		rows.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
		rows.size = uint32_t(sizeof(CrownRowsUniforms) + CROWN_ROWS * sizeof(glm::vec4));
		map.Rows = gpu::CreateBuffer(device, &rows);
		map.Sampler = CrownSampler;
		if (map.Image != nullptr && map.Rows != nullptr) return true;
		ReleaseCrownMap(device, map);
		return false;
	}

	void FoliageDevice::ReleaseCrownMap(SDL_GPUDevice *device, CrownMap &map) {
		if (map.Image != nullptr) gpu::ReleaseTexture(device, map.Image);
		if (map.Rows != nullptr) gpu::ReleaseBuffer(device, map.Rows);
		map = {};
	}

	void FoliageDevice::ReleaseCrowns(SDL_GPUDevice *device) {
		if (Thick != nullptr) gpu::ReleaseTexture(device, std::exchange(Thick, nullptr));
		if (CrownCopy != nullptr) SDL_ReleaseGPUComputePipeline(device, std::exchange(CrownCopy, nullptr));
		if (CrownSampler != nullptr) SDL_ReleaseGPUSampler(device, std::exchange(CrownSampler, nullptr));
		if (CrownCover != nullptr) SDL_ReleaseGPUGraphicsPipeline(device, std::exchange(CrownCover, nullptr));
	}
}
