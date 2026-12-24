// See `engine/render/water/Water.hpp`.

#include "../DisplayColour.hpp"
#include "../RendererAccess.hpp"
#include "../RendererState.hpp"
#include "../diagnostics/GpuTransfers.hpp"
#include "../resources/GpuHeap.hpp"
#include "WaterGpu.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/graph/Frustum.hpp>
#include <engine/render/water/Water.hpp>
#include <engine/water/WaterStep.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>
#include <numbers>

namespace engine::render {
	namespace {
		using core::Vector3;

		// Seconds the clock the shaders see runs before it starts over. Their
		// ripple and foam rates are whole turns of it.
		constexpr double WATER_CLOCK_SECONDS = 1024.0;
		// The most the clock goes on in a frame, in seconds. A larger step is a jump.
		constexpr double LONGEST_WATER_STEP = 1.0;
		// Frames a world's water, or a view's copies, outlive their last use.
		constexpr uint64_t KEPT_FRAMES = 600;

		// Nepers a metre, for a share lost a metre.
		float LossPerMetre(float share) {
			return -std::log(1.0f - std::clamp(share, 0.0f, 0.999f));
		}

		glm::vec3 Working(const core::Color3 &colour) {
			return {
				WorkingFromDisplay(std::clamp(colour.R, 0.0f, 1.0f)),
				WorkingFromDisplay(std::clamp(colour.G, 0.0f, 1.0f)),
				WorkingFromDisplay(std::clamp(colour.B, 0.0f, 1.0f))
			};
		}

		// An authored number kept in range, NaN included.
		float Within(float value, float low, float high) {
			return value >= low ? std::min(value, high) : low;
		}

		WaterKind KindOf(scene::WaterShape shape) {
			switch (shape) {
			case scene::WaterShape::Ocean:
				return WaterKind::Ocean;
			case scene::WaterShape::Ellipse:
				return WaterKind::Ellipse;
			case scene::WaterShape::River:
				return WaterKind::River;
			case scene::WaterShape::Simulated:
				return WaterKind::Cells;
			case scene::WaterShape::Rectangle:
				break;
			}
			return WaterKind::Rectangle;
		}

		WaterDraw Pack(
			const water::CompiledWater &body,
			const scene::WaterAppearance &look,
			std::vector<WaterSectionRow> &rows
		) {
			WaterDraw draw;
			draw.Kind = KindOf(body.Settings.Shape);
			WaterBodyRow &row = draw.Row;
			const float depth = std::max(body.SurfaceY - body.Position.Y + body.Settings.Size.Y, 0.0f);
			row.Place = {body.Position.X, body.SurfaceY, body.Position.Z, depth};
			row.Axes = {body.AxisX.X, body.AxisX.Z, body.AxisZ.X, body.AxisZ.Z};
			row.Extent = {
				std::max(body.Settings.Size.X * 0.5f, 0.001f),
				std::max(body.Settings.Size.Z * 0.5f, 0.001f),
				Within(body.Settings.ShoreFade, 0.0f, 1.0e6f),
				static_cast<float>(draw.Kind)
			};
			row.Flow = {
				body.Settings.Flow.X,
				body.Settings.Flow.Y,
				body.Settings.Flow.Z,
				static_cast<float>(body.Waves.Count)
			};
			row.Colour = glm::vec4{Working(look.Colour), LossPerMetre(look.Turbidity)};
			row.Absorption = {
				LossPerMetre(look.Absorption.R),
				LossPerMetre(look.Absorption.G),
				LossPerMetre(look.Absorption.B),
				Within(look.Foam, 0.0f, 2.0f)
			};
			row.Foam = glm::vec4{Working(look.FoamColour), Within(look.ShoreFoamDepth, 0.0f, 100.0f)};
			row.Look = {
				Within(look.Refraction, 0.0f, 1.0f),
				Within(look.Roughness, 0.0f, 1.0f),
				Within(look.Ripples, 0.0f, 2.0f),
				Within(look.WetShore, 0.0f, 100.0f)
			};
			for (int32_t index = 0; index < body.Waves.Count; index++) {
				const water::Wave &wave = body.Waves.Waves[static_cast<size_t>(index)];
				draw.Waves[static_cast<size_t>(index)] = {
					{wave.DirectionX, wave.DirectionZ, wave.WaveNumber, wave.Amplitude},
					{wave.Sharpness, wave.AngularFrequency, wave.Phase, 0.0f}
				};
			}
			if (draw.Kind == WaterKind::River) {
				row.Rows = {
					static_cast<float>(body.Channel.size()), 0.0f, 0.0f, static_cast<float>(rows.size())
				};
				for (const water::ChannelSection &section : body.Channel)
					rows.push_back(
						{{section.Centre.X, section.Centre.Y, section.Centre.Z, section.HalfWidth},
						 {section.Right.X, section.Right.Z, section.Depth, section.Speed},
						 {section.Along.X, section.Along.Y, section.Along.Z, section.Rapids}}
					);
			}
			if (draw.Kind == WaterKind::Cells) {
				const water::WaterRegion &region = *body.Cells;
				const float cell = region.Grid.CellMetres;
				const float halfX = static_cast<float>(region.Grid.CellsX) * cell * 0.5f;
				const float halfZ = static_cast<float>(region.Grid.CellsZ) * cell * 0.5f;
				row.Place = {region.Corner.X + halfX, region.Corner.Y, region.Corner.Z + halfZ, region.Floor};
				row.Extent.x = halfX;
				row.Extent.y = halfZ;
				row.Rows = {
					static_cast<float>(region.Grid.CellsX), static_cast<float>(region.Grid.CellsZ), cell, 0.0f
				};
				// The band along a shore is worked out from a surface at rest.
				row.Look.w = 0.0f;
			}
			draw.Bounds = body.Bounds;
			draw.Bounds.Minimum = draw.Bounds.Minimum - Vector3{1.0f, 0.5f, 1.0f};
			draw.Bounds.Maximum = draw.Bounds.Maximum + Vector3{1.0f, row.Look.w + 1.0f, 1.0f};
			return draw;
		}

		// The wind that ripples `body`: the weather's over it, or in a world without
		// any the one its own sea is sized by.
		glm::vec2 WindOn(ecs::Store &store, const water::CompiledWater &body) {
			// A river's points may be far from the body they belong to.
			const Vector3 &place =
				body.Channel.empty() ? body.Position : body.Channel[body.Channel.size() / 2].Centre;
			if (const auto wind = water::WindOver(store, place)) return {wind->X, wind->Z};
			const auto *waves = store.Get<scene::WaterWaves>(body.Body);
			if (waves == nullptr || waves->Model != scene::WaterWaveModel::WindSea) return {};
			const float heading = waves->Direction * std::numbers::pi_v<float> / 180.0f;
			return glm::vec2{std::cos(heading), std::sin(heading)} * Within(waves->WindSpeed, 0.0f, 100.0f);
		}

		// The strongest wakes among the bodies in the water, strongest first.
		uint32_t PackWakes(const water::WaterState *state, WaterWakes &wakes) {
			if (state == nullptr) return 0;
			struct Candidate {
				float Strength;
				const water::WetBody *Wet;
			};
			std::vector<Candidate> candidates;
			for (const water::WetBody &wet : state->Wet) {
				// Deep things leave the surface alone.
				if (wet.SurfaceY - wet.Position.Y > wet.Radius + 0.5f) continue;
				const float speed = std::hypot(wet.Velocity.X, wet.Velocity.Z);
				const float strength = (speed + wet.Impact) * wet.Radius;
				if (speed > 0.4f || wet.Impact > 0.5f) candidates.push_back({strength, &wet});
			}
			std::ranges::sort(candidates, [](const Candidate &a, const Candidate &b) {
				return a.Strength != b.Strength ? a.Strength > b.Strength : a.Wet->Part.Id < b.Wet->Part.Id;
			});
			const size_t count = std::min(candidates.size(), wakes.size());
			for (size_t index = 0; index < count; index++) {
				const water::WetBody &wet = *candidates[index].Wet;
				wakes[index] = {
					{wet.Position.X, wet.SurfaceY, wet.Position.Z, wet.Radius},
					{wet.Velocity.X, wet.Velocity.Z, wet.Impact, 0.0f}
				};
			}
			return static_cast<uint32_t>(count);
		}

		// Seconds a simulated body goes on being stepped after the last thing that
		// moved it.
		constexpr double SETTLE_SECONDS = 6.0;

		// Notes whether anything has moved the water of a simulated body. True while
		// its picture is still moving.
		bool Stir(WaterCells &cells, const water::WaterRegion &region, double seconds) {
			std::vector<water::ShallowBody> bodies;
			for (const water::RegionFloater &floater : region.Floaters)
				bodies.push_back(floater.Body);
			// A clock that was set back starts over.
			if (cells.GroundRevision != region.GroundRevision ||
				cells.WaterRevision != region.WaterRevision || !region.Sources.empty() ||
				bodies != cells.Bodies || seconds < cells.StirredSeconds)
				cells.StirredSeconds = seconds;
			cells.Bodies = std::move(bodies);
			return seconds - cells.StirredSeconds < SETTLE_SECONDS;
		}

		template <class Row> bool SameRows(const std::vector<Row> &a, const std::vector<Row> &b) {
			return a.size() == b.size() &&
				   (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(Row)) == 0);
		}

		bool SamePicture(const WaterSet &a, const WaterSet &b) {
			if (a.Seconds != b.Seconds || a.WakeCount != b.WakeCount || a.Bodies.size() != b.Bodies.size() ||
				std::memcmp(a.Wakes.data(), b.Wakes.data(), sizeof(a.Wakes)) != 0 ||
				!SameRows(a.Sections, b.Sections))
				return false;
			for (size_t index = 0; index < a.Bodies.size(); index++)
				if (std::memcmp(&a.Bodies[index].Row, &b.Bodies[index].Row, sizeof(WaterBodyRow)) != 0 ||
					std::memcmp(&a.Bodies[index].Waves, &b.Bodies[index].Waves, sizeof(WaterWaveRows)) != 0)
					return false;
			return true;
		}
	}

	WaterResources::~WaterResources() {
		if (Device == nullptr) return;
		for (auto &[owner, set] : Worlds)
			ReleaseWorld(set);
		for (const WaterScratch &scratch : Scratch) {
			if (scratch.Lit != nullptr) gpu::ReleaseTexture(Device, scratch.Lit);
			if (scratch.Depth != nullptr) gpu::ReleaseTexture(Device, scratch.Depth);
		}
		if (GridIndices != nullptr) gpu::ReleaseBuffer(Device, GridIndices);
		if (NoRows != nullptr) gpu::ReleaseBuffer(Device, NoRows);
		if (Simulate != nullptr) SDL_ReleaseGPUComputePipeline(Device, Simulate);
	}

	const WaterSet *WaterResources::Find(core::Name owner) const {
		const auto found = Worlds.find(owner.Id());
		return found == Worlds.end() ? nullptr : &found->second;
	}

	void WaterResources::Release(WaterSet &set) {
		if (set.SectionRows != nullptr) gpu::ReleaseBuffer(Device, set.SectionRows);
		set.SectionRows = nullptr;
		set.SectionBytes = 0;
	}

	void WaterResources::ReleaseWorld(WaterSet &set) {
		Release(set);
		for (WaterCells &cells : set.Cells)
			Release(cells);
		set.Cells.clear();
	}

	void WaterResources::Release(WaterCells &cells) {
		for (SDL_GPUBuffer *&buffer :
			 {std::ref(cells.Ground),
			  std::ref(cells.Targets),
			  std::ref(cells.States[0]),
			  std::ref(cells.States[1]),
			  std::ref(cells.Drawn)}) {
			if (buffer != nullptr) gpu::ReleaseBuffer(Device, buffer);
			buffer = nullptr;
		}
	}

	WaterScratch *WaterResources::EnsureScratch(
		uint32_t width, uint32_t height, SDL_GPUTextureFormat format, uint64_t frame
	) {
		std::erase_if(Scratch, [&](const WaterScratch &held) {
			if (held.UsedFrame + KEPT_FRAMES >= frame) return false;
			gpu::ReleaseTexture(Device, held.Lit);
			gpu::ReleaseTexture(Device, held.Depth);
			return true;
		});
		for (WaterScratch &held : Scratch)
			if (held.Width == width && held.Height == height && held.Format == format) {
				held.UsedFrame = frame;
				return &held;
			}
		SDL_GPUTextureCreateInfo info{};
		info.type = SDL_GPU_TEXTURETYPE_2D;
		info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
		info.width = width;
		info.height = height;
		info.layer_count_or_depth = 1;
		info.num_levels = 1;
		WaterScratch made{.Width = width, .Height = height, .Format = format, .UsedFrame = frame};
		info.format = format;
		made.Lit = gpu::CreateTexture(Device, &info);
		info.format = SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
		made.Depth = gpu::CreateTexture(Device, &info);
		if (made.Lit == nullptr || made.Depth == nullptr) {
			if (made.Lit != nullptr) gpu::ReleaseTexture(Device, made.Lit);
			if (made.Depth != nullptr) gpu::ReleaseTexture(Device, made.Depth);
			return nullptr;
		}
		Scratch.push_back(made);
		return &Scratch.back();
	}

	SDL_GPUBuffer *UploadWaterRows(
		SDL_GPUDevice *device,
		SDL_GPUCommandBuffer *command,
		SDL_GPUBufferUsageFlags usage,
		std::span<const std::byte> bytes,
		SDL_GPUBuffer *into,
		std::string_view label
	) {
		const uint32_t size = static_cast<uint32_t>(bytes.size());
		SDL_GPUBuffer *buffer = into;
		if (buffer == nullptr) {
			SDL_GPUBufferCreateInfo info{};
			info.usage = usage;
			info.size = size;
			buffer = gpu::CreateBuffer(device, &info);
		}
		SDL_GPUTransferBufferCreateInfo transferInfo{};
		transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
		transferInfo.size = size;
		SDL_GPUTransferBuffer *transfer = gpu::CreateTransferBuffer(device, &transferInfo);
		void *mapped = transfer != nullptr ? SDL_MapGPUTransferBuffer(device, transfer, false) : nullptr;
		if (buffer == nullptr || mapped == nullptr) {
			if (buffer != nullptr && into == nullptr) gpu::ReleaseBuffer(device, buffer);
			if (transfer != nullptr) gpu::ReleaseTransferBuffer(device, transfer);
			return nullptr;
		}
		std::memcpy(mapped, bytes.data(), size);
		SDL_UnmapGPUTransferBuffer(device, transfer);
		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
		const SDL_GPUTransferBufferLocation source{transfer, 0};
		const SDL_GPUBufferRegion destination{buffer, 0, size};
		gpu::UploadBuffer(copy, &source, &destination, into != nullptr, label);
		SDL_EndGPUCopyPass(copy);
		gpu::ReleaseTransferBuffer(device, transfer);
		Count(RenderCounter::WaterUploadBytes, size);
		return buffer;
	}

	bool WaterResources::EnsureBuffers(SDL_GPUCommandBuffer *command) {
		if (GridIndices == nullptr) {
			std::vector<uint32_t> indices;
			for (size_t grid = 0; grid < WATER_GRID_SIDES.size(); grid++) {
				GridFirst[grid] = static_cast<uint32_t>(indices.size());
				const uint32_t side = WATER_GRID_SIDES[grid], row = side + 1;
				for (uint32_t z = 0; z < side; z++)
					for (uint32_t x = 0; x < side; x++) {
						const uint32_t corner = z * row + x;
						indices.insert(
							indices.end(),
							{corner, corner + row, corner + 1, corner + 1, corner + row, corner + row + 1}
						);
					}
			}
			GridIndices = UploadWaterRows(
				Device,
				command,
				SDL_GPU_BUFFERUSAGE_INDEX,
				std::as_bytes(std::span(indices)),
				nullptr,
				"water grid indices"
			);
		}
		if (NoRows == nullptr) {
			const WaterSectionRow none{};
			NoRows = UploadWaterRows(
				Device,
				command,
				SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ,
				std::as_bytes(std::span(&none, 1)),
				nullptr,
				"water sections"
			);
		}
		return GridIndices != nullptr && NoRows != nullptr;
	}

	bool WaterResources::UploadSections(SDL_GPUCommandBuffer *command, WaterSet &set) {
		if (set.Sections.empty() || set.SectionsUploaded) return true;
		const uint32_t bytes = static_cast<uint32_t>(set.Sections.size() * sizeof(WaterSectionRow));
		if (set.SectionBytes < bytes) {
			Release(set);
			set.SectionBytes = bytes;
		}
		SDL_GPUBuffer *buffer = UploadWaterRows(
			Device,
			command,
			SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ,
			std::as_bytes(std::span(set.Sections)),
			set.SectionRows,
			"water sections"
		);
		if (buffer == nullptr) return false;
		set.SectionRows = buffer;
		set.SectionsUploaded = true;
		return true;
	}

	void JoinRivers(std::span<WaterDraw> bodies, const water::WaterField &field) {
		// A mouth stands this close to the water it opens into, in metres.
		constexpr float MEETING_METRES = 0.75f;
		for (size_t river = 0; river < bodies.size(); river++) {
			const std::vector<water::ChannelSection> &channel = field.Bodies[river].Channel;
			if (bodies[river].Kind != WaterKind::River || channel.empty()) continue;
			const std::array ends{channel.front().Centre, channel.back().Centre};
			for (size_t end = 0; end < ends.size(); end++) {
				WaterJoin &join = bodies[river].Row.Joins[end];
				join = {};
				for (size_t other = 0; other < bodies.size(); other++) {
					if (bodies[other].Kind == WaterKind::River || bodies[other].Kind == WaterKind::Cells)
						continue;
					const auto rest = field.Bodies[other].RestHeightAt(ends[end].X, ends[end].Z);
					if (!rest || std::fabs(*rest - ends[end].Y) > MEETING_METRES) continue;
					const WaterBodyRow &row = bodies[other].Row;
					join.Place = {row.Place.x, row.Place.z, row.Extent.x, row.Extent.y};
					join.Axes = row.Axes;
					join.Shape = {row.Extent.w, *rest, 1.0f, 0.0f};
					break;
				}
			}
		}
	}

	bool HasEye(const glm::mat4 &viewProjection) {
		return glm::length(glm::vec3{viewProjection[0][3], viewProjection[1][3], viewProjection[2][3]}) >
			   1.0e-6f;
	}

	Vector3 WaterEye(const glm::mat4 &viewProjection, const Vector3 &eye, float surface, bool flat) {
		if (!flat) return eye;
		const glm::mat4 rows = glm::transpose(viewProjection);
		const glm::vec4 from{eye.X, eye.Y, eye.Z, 1.0f};
		// Forward is where depth grows from the near plane. A mirror's far plane leans, and
		// may lie behind it.
		glm::vec3 ahead = glm::normalize(glm::cross(glm::vec3{rows[0]}, glm::vec3{rows[1]}));
		if (glm::dot(glm::vec3{rows[2]}, ahead) < 0.0f) ahead = -ahead;
		const auto until = [&](const glm::vec4 &plane) {
			return -glm::dot(plane, from) / glm::dot(glm::vec3{plane}, ahead);
		};
		const float start = until(rows[2]);
		float end = until(rows[2] - rows[3]);
		if (!(end > start && end < start + OCEAN_REACH_METRES)) end = start + OCEAN_REACH_METRES;
		// Seen edge on no place of the surface is in the middle, and any on the ray will do.
		const float off = std::fabs(ahead.y) > 1.0e-6f ? (surface - from.y) / ahead.y : start;
		const glm::vec4 middle = from + glm::vec4{ahead * std::clamp(off, start, end), 0.0f};
		// Half the picture's height there over the tangent of 35 degrees.
		const float high = glm::dot(rows[3], middle) / (glm::length(glm::vec3{rows[1]}) * 0.7002075f);
		return {middle.x, surface + std::max(high, 1.0e-3f), middle.z};
	}

	size_t PlaceWaterGrid(WaterBodyRow &row, WaterKind kind, const Vector3 &eye) {
		const glm::vec2 offset{eye.X - row.Place.x, eye.Z - row.Place.z};
		glm::vec2 centre{
			offset.x * row.Axes.x + offset.y * row.Axes.y, offset.x * row.Axes.z + offset.y * row.Axes.w
		};
		const glm::vec2 half{row.Extent.x, row.Extent.y};
		if (kind != WaterKind::Ocean) centre = glm::clamp(centre, -half, half);
		// Metres between vertices under the eye: a wave is never seen finer than
		// the eye's own height allows. In halves, so rising through one does not
		// slide the whole surface.
		const float height = std::fabs(eye.Y - row.Place.y);
		const float spacing = std::exp2(std::round(std::log2(std::clamp(height * 0.04f, 0.125f, 4.0f))));
		centre = glm::round(centre / spacing) * spacing;

		const auto reachOf = [&](int axis) {
			return kind == WaterKind::Ocean
					   ? OCEAN_REACH_METRES
					   : std::min(half[axis] + std::fabs(centre[axis]), OCEAN_REACH_METRES);
		};
		const float widest = std::max(reachOf(0), reachOf(1));
		size_t grid = 0;
		while (grid + 1 < WATER_GRID_SIDES.size() &&
			   static_cast<float>(WATER_GRID_SIDES[grid]) * spacing * 0.5f < widest)
			grid++;
		const float side = static_cast<float>(WATER_GRID_SIDES[grid]);
		// `a * (exp(b * unit) - 1)` starts at `spacing` a quad and ends at the
		// reach. Halving finds `b`: the left side only grows with it.
		const auto stretch = [&](float reach) {
			const float even = spacing * side * 0.5f;
			if (reach <= even) return glm::vec2{std::max(reach, 0.001f), 0.0f};
			float low = 0.0f, high = 30.0f;
			for (int turn = 0; turn < 32; turn++) {
				const float middle = (low + high) * 0.5f;
				(even / middle * std::expm1(middle) < reach ? low : high) = middle;
			}
			return glm::vec2{reach / std::expm1(high), high};
		};
		const glm::vec2 x = stretch(reachOf(0)), z = stretch(reachOf(1));
		row.Grid = {centre.x, centre.y, side, 0.0f};
		row.Stretch = {x.x, x.y, z.x, z.y};
		if (kind == WaterKind::Ocean) row.Extent.x = row.Extent.y = OCEAN_END_METRES;
		return grid;
	}

	bool
	WaterInView(const core::AABB &bounds, const glm::mat4 &viewProjection, const Vector3 &from, bool flat) {
		const Vector3 eye = WaterEye(viewProjection, from, bounds.Maximum.Y, flat);
		const float reach = std::isinf(bounds.Maximum.X) ? OCEAN_END_METRES : OCEAN_REACH_METRES;
		const float lowX = std::max(bounds.Minimum.X, eye.X - reach);
		const float highX = std::min(bounds.Maximum.X, eye.X + reach);
		const float lowZ = std::max(bounds.Minimum.Z, eye.Z - reach);
		const float highZ = std::min(bounds.Maximum.Z, eye.Z + reach);
		if (lowX > highX || lowZ > highZ) return false;
		return graph::Frustum::FromViewProjection(viewProjection)
			.Intersects(core::AABB{{lowX, bounds.Minimum.Y, lowZ}, {highX, bounds.Maximum.Y, highZ}});
	}

	size_t SyncWater(Renderer &renderer, ecs::Store &store, core::Name owner) {
		ENGINE_PROFILE_CAT("water sync", core::ProfileCategory::Render);
		auto &state = RendererAccess::State(renderer);
		if (!state || state->Device == nullptr) return 0;
		RendererAccess::RequireOwningThread(renderer, "SyncWater");
		if (store.CountMatching<scene::WaterBody>() == 0) {
			if (state->Water)
				if (const auto held = state->Water->Worlds.find(owner.Id());
					held != state->Water->Worlds.end()) {
					state->Water->ReleaseWorld(held->second);
					state->Water->Worlds.erase(held);
				}
			return 0;
		}
		if (!state->Water) {
			state->Water = std::make_shared<WaterResources>();
			state->Water->Device = state->Device;
		}
		WaterResources &resources = *state->Water;
		std::erase_if(resources.Worlds, [&](auto &entry) {
			if (entry.second.SyncedFrame + KEPT_FRAMES >= state->FrameCounter) return false;
			resources.ReleaseWorld(entry.second);
			return true;
		});

		const ecs::WorldTime time = store.Time();
		const double behind =
			(1.0 - static_cast<double>(std::clamp(time.Alpha, 0.0f, 1.0f))) * static_cast<double>(time.Delta);
		WaterSet next;
		next.Field = water::CompileWater(store, std::max(water::WaterSeconds(store) - behind, 0.0));
		for (const water::CompiledWater &body : next.Field.Bodies) {
			const auto *look = store.Get<scene::WaterAppearance>(body.Body);
			WaterDraw draw = Pack(body, look != nullptr ? *look : scene::WaterAppearance{}, next.Sections);
			const glm::vec2 wind = WindOn(store, body);
			draw.Row.Wind = {wind.x, wind.y, 0.0f, 0.0f};
			next.Bodies.push_back(std::move(draw));
		}
		JoinRivers(next.Bodies, next.Field);
		next.WakeCount = PackWakes(water::WaterStateOf(store), next.Wakes);
		next.Seconds = static_cast<float>(std::fmod(next.Field.Seconds, WATER_CLOCK_SECONDS));

		WaterSet &held = resources.Worlds[owner.Id()];
		const bool sections = SameRows(held.Sections, next.Sections);
		next.Moving = !SamePicture(held, next);
		next.Revision = next.Moving ? ++resources.Revisions : held.Revision;
		// A second sync in one frame finds the clock where the first left it.
		const double step = next.Field.Seconds - held.Field.Seconds;
		next.Step = held.SyncedFrame == state->FrameCounter	   ? held.Step
					: step > 0.0 && step <= LONGEST_WATER_STEP ? static_cast<float>(step)
															   : 0.0f;
		next.SyncedFrame = state->FrameCounter;
		next.SectionRows = held.SectionRows;
		next.SectionBytes = held.SectionBytes;
		next.SectionsUploaded = sections && held.SectionsUploaded;
		// The device keeps its cells from frame to frame, whatever else changed.
		for (const water::CompiledWater &body : next.Field.Bodies) {
			if (body.Cells == nullptr) continue;
			const auto known = std::ranges::find(held.Cells, body.Body, &WaterCells::Body);
			WaterCells cells;
			if (known != held.Cells.end()) {
				cells = std::move(*known);
				held.Cells.erase(known);
			}
			cells.Body = body.Body;
			if (Stir(cells, *body.Cells, next.Field.Seconds) && !next.Moving) {
				next.Moving = true;
				next.Revision = ++resources.Revisions;
			}
			next.Cells.push_back(std::move(cells));
		}
		for (WaterCells &gone : held.Cells)
			resources.Release(gone);
		held = std::move(next);
		return held.Bodies.size();
	}

	bool WaterMoving(const Renderer &renderer, core::Name owner) {
		const auto &state = RendererAccess::State(renderer);
		const WaterSet *set = state && state->Water ? state->Water->Find(owner) : nullptr;
		return set != nullptr && set->Moving;
	}
}
