// See `engine/render/water/Water.hpp`.

#include "../DisplayColour.hpp"
#include "../RendererAccess.hpp"
#include "../RendererState.hpp"
#include "../diagnostics/GpuTransfers.hpp"
#include "../resources/GpuHeap.hpp"
#include "LakeMasks.hpp"
#include "RiverWindows.hpp"
#include "RoundSea.hpp"
#include "SeaMouths.hpp"
#include "WakeTrails.hpp"
#include "WaterGpu.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/graph/Frustum.hpp>
#include <engine/render/water/Water.hpp>
#include <engine/water/ShoreSurface.hpp>
#include <engine/water/WaterStep.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <bit>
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

		WaterKind KindOf(const water::CompiledWater &body) {
			if (body.Painted != nullptr) return WaterKind::Painted;
			switch (body.Settings.Shape) {
			case scene::WaterShape::Ocean:
				return WaterKind::Ocean;
			case scene::WaterShape::Ellipse:
				return WaterKind::Ellipse;
			case scene::WaterShape::River:
			case scene::WaterShape::Terrain:
				return WaterKind::River;
			case scene::WaterShape::Simulated:
				return WaterKind::Cells;
			case scene::WaterShape::Rectangle:
			case scene::WaterShape::Box:
				break;
			}
			return WaterKind::Rectangle;
		}

		// The part of a row that only says what the water looks like.
		WaterBodyRow PackLook(const scene::WaterAppearance &look) {
			WaterBodyRow row;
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
			row.Drying = {
				Within(look.ShoreDryTime, 1.0f, 86400.0f),
				Within(look.ShoreShine, 0.0f, 2.0f),
				0.0f,
				Within(look.Caustics, 0.0f, 2.0f)
			};
			return row;
		}

		// How the pattern of light lies `seconds` in, for `raising`, the body's waves.
		void PackNet(
			WaterBodyRow &row,
			const scene::WaterCaustics &net,
			const scene::WaterWaves *raising,
			double seconds
		) {
			const float size = std::max(Within(net.Size, 0.1f, 1000.0f), 0.1f);
			const double gone = double(Within(net.Speed, -20.0f, 20.0f)) / size * seconds;
			row.Net = {Within(net.Lines, 0.0f, 1.0f), 0.0f, float(gone - std::floor(gone)), 0.0f};
			// A sea turns with its wind, and the picture would turn about the middle of the world.
			const bool swell = raising != nullptr && raising->Model == scene::WaterWaveModel::Swell;
			const float way = swell ? glm::radians(raising->Direction) : 0.0f;
			row.NetWay.x = std::cos(way) / size;
			row.NetWay.y = std::sin(way) / size;
		}

		WaterDraw Pack(const water::CompiledWater &body, const WaterBodyRow &look) {
			WaterDraw draw;
			draw.Kind = KindOf(body);
			WaterBodyRow &row = draw.Row;
			row = look;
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
			if (body.Shore.Map != nullptr) row.NetWay.z = water::ShoreGathering(body.Waves);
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
			if (body.Enclosed) {
				row.Rows = {1.0f, 0.0f, 0.0f, 0.0f};
				// It wets nothing beside it.
				row.Look.w = 0.0f;
			}
			if (draw.Kind == WaterKind::Painted) {
				const Vector3 middle = body.Bounds.Centre();
				const Vector3 size = body.Bounds.Maximum - body.Bounds.Minimum;
				row.Place = {middle.X, body.Bounds.Maximum.Y, middle.Z, size.Y};
				row.Axes = {1.0f, 0.0f, 0.0f, 1.0f};
				row.Extent.x = size.X * 0.5f;
				row.Extent.y = size.Z * 0.5f;
				row.Look.w = 0.0f;
			}
			draw.Bounds = body.Bounds;
			draw.Bounds.Minimum = draw.Bounds.Minimum - Vector3{1.0f, 0.5f, 1.0f};
			draw.Bounds.Maximum = draw.Bounds.Maximum + Vector3{1.0f, row.Look.w + 1.0f, 1.0f};
			return draw;
		}

		// How far up a shore its waves wash, in metres: one and a half times the
		// significant height.
		float WashOf(const water::CompiledWater &body) {
			// Water in cells has no waves, and what stands in air has no shore.
			if (body.Cells != nullptr || StandsInAir(body)) return 0.0f;
			float energy = 0.0f;
			for (int32_t index = 0; index < body.Waves.Count; index++) {
				const float rise = body.Waves.Waves[static_cast<size_t>(index)].Amplitude;
				energy += 0.5f * rise * rise;
			}
			return 1.5f * 4.0f * std::sqrt(energy);
		}

		struct WaterWind {
			// What raises its waves and turns their crests white.
			glm::vec2 Raising{0.0f};
			// What ripples it, after the author's wind for the whole world.
			glm::vec2 Rippling{0.0f};
		};

		// The wind over `body`: that of `weather`. In a world without any it is the one its own
		// sea is sized by, which the world's setting leaves alone, and for other water `breeze`.
		WaterWind WindOn(
			ecs::Store &store,
			ecs::Entity weather,
			const Vector3 &breeze,
			const scene::GlobalWind &authored,
			const water::CompiledWater &body,
			const scene::WaterWaves *waves
		) {
			// A river's points may be far from the body they belong to.
			Vector3 place = body.Position;
			if (body.Rivers != nullptr) {
				const auto points = body.Rivers->Points();
				place = body.RiversZero + points[points.size() / 2].Position;
			}
			if (body.Painted != nullptr) place = body.Bounds.Centre();
			const auto wind = water::WindOver(store, weather, place);
			if (!wind && waves != nullptr && waves->Model == scene::WaterWaveModel::WindSea) {
				const float heading = waves->Direction * std::numbers::pi_v<float> / 180.0f;
				const glm::vec2 own =
					glm::vec2{std::cos(heading), std::sin(heading)} * Within(waves->WindSpeed, 0.0f, 100.0f);
				return {own, own};
			}
			const Vector3 blowing = wind.value_or(breeze);
			const Vector3 felt = scene::FeltWind(authored, blowing);
			return {{blowing.X, blowing.Z}, {felt.X, felt.Z}};
		}

		double AltitudeOf(const water::RoundWater &round, const Vector3 &place) {
			// None while its planets wait for their maps.
			if (round.Balls.empty()) return 0.0;
			const water::RoundWater::Ball &ball = round.Nearest(place);
			return std::hypot(
					   double(place.X) - ball.Middle[0],
					   double(place.Y) - ball.Middle[1],
					   double(place.Z) - ball.Middle[2]
				   ) -
				   ball.Radius;
		}

		// The wakes of the bodies in the water, and in the rows that are left the splashes of the last
		// second, strongest first.
		//
		// @param seconds The water clock the picture is drawn at.
		// @param round Null in a flat world. Else no height is known of a wake but its place.
		uint32_t PackWakes(
			const ecs::Store &store,
			double seconds,
			const water::RoundWater *round,
			WakeTrails &trails,
			WaterWakes &wakes
		) {
			const water::WaterState *state = water::WaterStateOf(store);
			if (state == nullptr) return 0;
			struct Candidate {
				float Strength;
				uint64_t Order;
				WaterWakes::value_type Wake;
			};
			std::vector<WakeBody> bodies;
			for (const water::WetBody &wet : state->Wet) {
				// Deep things leave the surface alone.
				const double height = round != nullptr ? AltitudeOf(*round, wet.Position) : wet.Position.Y;
				if (wet.SurfaceY - height > wet.Radius + 0.5f) continue;
				const float speed =
					round != nullptr ? wet.Velocity.Magnitude() : std::hypot(wet.Velocity.X, wet.Velocity.Z);
				bodies.push_back(
					{wet.Part.Id,
					 {wet.Position.X, round != nullptr ? wet.Position.Y : wet.SurfaceY, wet.Position.Z},
					 wet.Radius,
					 speed}
				);
			}
			const world::WorldOrigin origin = world::WorldOriginOf(store);
			trails.Step(bodies, origin, seconds);
			const size_t left = trails.Pack(origin, wakes);
			std::vector<Candidate> candidates;
			for (size_t index = 0; index < state->Splashes.size(); index++) {
				const water::WaterSplash &splash = state->Splashes[index];
				const water::SplashRing ring = water::SplashAt(splash, seconds);
				if (!(ring.Speed > 0.0f)) continue;
				const Vector3 place = world::LocalPositionOf(origin, splash.Place);
				candidates.push_back(
					{ring.Speed * ring.Radius,
					 index,
					 {.Place = {place.X, place.Y, place.Z, ring.Radius},
					  .Motion = {
						  std::clamp(ring.Speed * 0.15f, 0.0f, 1.0f), 1.0f, ring.Radius * 1.35f + 0.25f, 0.0f
					  }}}
				);
			}
			std::ranges::sort(candidates, [](const Candidate &a, const Candidate &b) {
				return a.Strength != b.Strength ? a.Strength > b.Strength : a.Order < b.Order;
			});
			const size_t count = std::min(candidates.size(), wakes.size() - left);
			for (size_t index = 0; index < count; index++)
				wakes[left + index] = candidates[index].Wake;
			return static_cast<uint32_t>(left + count);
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

		// Whether every lake and sea lies where it did, so that rivers still run into them as
		// `JoinsOf` found.
		bool LieAsBefore(const WaterSet &a, const WaterSet &b) {
			return std::ranges::equal(a.Bodies, b.Bodies, [](const WaterDraw &one, const WaterDraw &other) {
				return one.Kind == other.Kind && one.Row.Place == other.Row.Place &&
					   one.Row.Axes == other.Row.Axes && one.Row.Extent == other.Row.Extent;
			});
		}

		bool SamePicture(const WaterSet &a, const WaterSet &b) {
			if (a.Seconds != b.Seconds || a.WakeCount != b.WakeCount || a.Bodies.size() != b.Bodies.size() ||
				a.Waves.size() != b.Waves.size() ||
				std::memcmp(a.Waves.data(), b.Waves.data(), a.Waves.size() * sizeof(WaterWaveRows)) != 0 ||
				std::memcmp(a.Wakes.data(), b.Wakes.data(), sizeof(a.Wakes)) != 0 ||
				!std::ranges::equal(a.Rivers, b.Rivers, [](const WaterRiver &one, const WaterRiver &other) {
					return one.Channels == other.Channels && one.Zero == other.Zero;
				}))
				return false;
			for (size_t index = 0; index < a.Bodies.size(); index++)
				if (a.Bodies[index].Waves != b.Bodies[index].Waves ||
					a.Bodies[index].Net != b.Bodies[index].Net ||
					std::memcmp(&a.Bodies[index].Row, &b.Bodies[index].Row, sizeof(WaterBodyRow)) != 0)
					return false;
			return std::ranges::equal(
				a.Field.Bodies,
				b.Field.Bodies,
				[](const water::CompiledWater &one, const water::CompiledWater &other) {
					const bool brushed =
						(one.Painted == nullptr) == (other.Painted == nullptr) &&
						(one.Painted == nullptr || one.Painted->Volume == other.Painted->Volume);
					return brushed && one.Shore.Map == other.Shore.Map &&
						   one.Shore.Last == other.Shore.Last && one.Shore.Share == other.Shore.Share;
				}
			);
		}
	}

	WaterBodyRow WaterLookOf(ecs::Store &store, ecs::Entity body, double seconds, core::Name &net) {
		const auto *look = store.Get<scene::WaterAppearance>(body);
		const auto *pattern = store.Get<scene::WaterCaustics>(body);
		WaterBodyRow row = PackLook(look != nullptr ? *look : scene::WaterAppearance{});
		PackNet(
			row,
			pattern != nullptr ? *pattern : scene::WaterCaustics{},
			store.Get<scene::WaterWaves>(body),
			seconds
		);
		net = pattern != nullptr ? pattern->Map : core::Name{};
		return row;
	}

	WaterResources::~WaterResources() {
		if (Device == nullptr) return;
		for (auto &[owner, set] : Worlds)
			ReleaseWorld(set);
		for (const WaterScratch &scratch : Scratch) {
			if (scratch.Lit != nullptr) gpu::ReleaseTexture(Device, scratch.Lit);
			if (scratch.Depth != nullptr) gpu::ReleaseTexture(Device, scratch.Depth);
			if (scratch.Ground != nullptr) gpu::ReleaseTexture(Device, scratch.Ground);
			if (scratch.Falls != nullptr) gpu::ReleaseTexture(Device, scratch.Falls);
			if (scratch.PaintedBack != nullptr) gpu::ReleaseTexture(Device, scratch.PaintedBack);
		}
		for (const WaterShoreImage &shore : Shores)
			gpu::ReleaseTexture(Device, shore.Rows);
		if (NoShore != nullptr) gpu::ReleaseTexture(Device, NoShore);
		if (NoMemory != nullptr) gpu::ReleaseTexture(Device, NoMemory);
		if (CausticsTile != nullptr) gpu::ReleaseTexture(Device, CausticsTile);
		if (GridIndices != nullptr) gpu::ReleaseBuffer(Device, GridIndices);
		if (NoRows != nullptr) gpu::ReleaseBuffer(Device, NoRows);
		if (Solids != nullptr) gpu::ReleaseBuffer(Device, Solids);
		if (Simulate != nullptr) SDL_ReleaseGPUComputePipeline(Device, Simulate);
		if (Remember != nullptr) SDL_ReleaseGPUComputePipeline(Device, Remember);
		if (CountSolids != nullptr) SDL_ReleaseGPUComputePipeline(Device, CountSolids);
	}

	float SeaHeight(const WaterSet *set) {
		constexpr float NOWHERE = -1.0e9f;
		if (set == nullptr) return NOWHERE;
		const auto sea = std::ranges::find(set->Bodies, WaterKind::Ocean, &WaterDraw::Kind);
		return sea == set->Bodies.end() ? NOWHERE : sea->Row.Place.y;
	}

	const WaterSet *WaterResources::Find(core::Name owner) const {
		const auto found = Worlds.find(owner.Id());
		return found == Worlds.end() ? nullptr : &found->second;
	}

	void WaterResources::Release(WaterSet &set) {
		if (set.SectionRows != nullptr) gpu::ReleaseBuffer(Device, set.SectionRows);
		set.SectionRows = nullptr;
		set.SectionCapacity = set.SectionsUsed = 0;
		for (WaterRiver &river : set.Rivers)
			std::ranges::fill(river.Rows, WaterRiver::ABSENT);
	}

	void WaterResources::ReleaseWorld(WaterSet &set) {
		Release(set);
		for (WaterCells &cells : set.Cells)
			Release(cells);
		set.Cells.clear();
		for (WaterShoreMemory &memory : set.Memories)
			Release(memory);
		set.Memories.clear();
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

	SDL_GPUTexture *WaterResources::EnsureGround(WaterScratch &scratch) const {
		if (scratch.Ground != nullptr) return scratch.Ground;
		SDL_GPUTextureCreateInfo info{};
		info.type = SDL_GPU_TEXTURETYPE_2D;
		info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
		info.format = SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
		info.width = scratch.Width;
		info.height = scratch.Height;
		info.layer_count_or_depth = 1;
		info.num_levels = 1;
		return scratch.Ground = gpu::CreateTexture(Device, &info);
	}

	SDL_GPUTexture *WaterResources::EnsurePaintedBack(WaterScratch &scratch) const {
		if (scratch.PaintedBack != nullptr) return scratch.PaintedBack;
		SDL_GPUTextureCreateInfo info{};
		info.type = SDL_GPU_TEXTURETYPE_2D;
		info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
		info.format = SDL_GPU_TEXTUREFORMAT_R16_FLOAT;
		info.width = scratch.Width;
		info.height = scratch.Height;
		info.layer_count_or_depth = 1;
		info.num_levels = 1;
		return scratch.PaintedBack = gpu::CreateTexture(Device, &info);
	}

	SDL_GPUTexture *WaterResources::EnsureFalls(WaterScratch &scratch) const {
		if (scratch.Falls != nullptr) return scratch.Falls;
		SDL_GPUTextureCreateInfo info{};
		info.type = SDL_GPU_TEXTURETYPE_2D;
		info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
		info.format = scratch.Format;
		info.width = scratch.Width;
		info.height = scratch.Height;
		info.layer_count_or_depth = 1;
		info.num_levels = 1;
		return scratch.Falls = gpu::CreateTexture(Device, &info);
	}

	WaterScratch *WaterResources::EnsureScratch(
		uint32_t width,
		uint32_t height,
		SDL_GPUTextureFormat format,
		uint64_t frame,
		SDL_GPUTextureFormat depthFormat
	) {
		std::erase_if(Scratch, [&](const WaterScratch &held) {
			if (held.UsedFrame + KEPT_FRAMES >= frame) return false;
			gpu::ReleaseTexture(Device, held.Lit);
			gpu::ReleaseTexture(Device, held.Depth);
			if (held.Ground != nullptr) gpu::ReleaseTexture(Device, held.Ground);
			if (held.Falls != nullptr) gpu::ReleaseTexture(Device, held.Falls);
			if (held.PaintedBack != nullptr) gpu::ReleaseTexture(Device, held.PaintedBack);
			return true;
		});
		for (WaterScratch &held : Scratch)
			if (held.Width == width && held.Height == height && held.Format == format &&
				held.DepthFormat == depthFormat) {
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
		WaterScratch made{
			.Width = width, .Height = height, .Format = format, .DepthFormat = depthFormat, .UsedFrame = frame
		};
		info.format = format;
		made.Lit = gpu::CreateTexture(Device, &info);
		info.format = depthFormat;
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
		std::string_view label,
		uint32_t room,
		uint32_t offset
	) {
		const uint32_t size = static_cast<uint32_t>(bytes.size());
		SDL_GPUBuffer *buffer = into;
		if (buffer == nullptr) {
			SDL_GPUBufferCreateInfo info{};
			info.usage = usage;
			info.size = std::max(size, room);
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
		const SDL_GPUBufferRegion destination{buffer, offset, size};
		gpu::UploadBuffer(copy, &source, &destination, into != nullptr && offset == 0, label);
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

	namespace {
		// The level box of what an eye may see of a river, from the river's zero.
		core::AABB ReachRound(
			const WaterSet &set,
			const WaterRiver &river,
			const glm::mat4 &viewProjection,
			const Vector3 &eye,
			bool flat
		) {
			const float surface = set.Field.Bodies[river.Body].Bounds.Maximum.Y;
			const Vector3 from = WaterEye(viewProjection, eye, surface, flat) - river.Zero;
			const Vector3 reach{OCEAN_REACH_METRES, 0.0f, OCEAN_REACH_METRES};
			return {from - reach, from + reach};
		}

		// Whether `piece` begins where the one before it ends.
		bool Follows(const water::RiverChannels &channels, uint32_t piece) {
			return piece > 0 && channels.Pieces()[piece - 1].Stretch == channels.Pieces()[piece].Stretch;
		}
	}

	const std::vector<uint32_t> &WaterRiver::PiecesRound(const core::AABB &reach) {
		// Metres an eye may go before the pieces round it are asked for again.
		constexpr float MARGIN = 128.0f;
		// More than the panels and mirrors that look at one world from far apart.
		constexpr size_t MOST_ROUNDS = 8;
		const auto covers = [&](const Round &round) {
			return round.Reach.Minimum.X <= reach.Minimum.X && round.Reach.Minimum.Z <= reach.Minimum.Z &&
				   round.Reach.Maximum.X >= reach.Maximum.X && round.Reach.Maximum.Z >= reach.Maximum.Z;
		};
		// The one used last is the last.
		const auto known = std::ranges::find_if(Rounds, covers);
		if (known != Rounds.end()) {
			std::rotate(known, known + 1, Rounds.end());
			return Rounds.back().Pieces;
		}
		if (Rounds.size() >= MOST_ROUNDS) Rounds.erase(Rounds.begin());
		Round &round = Rounds.emplace_back();
		const Vector3 more{MARGIN, 0.0f, MARGIN};
		round.Reach = {reach.Minimum - more, reach.Maximum + more};
		Channels->Over(round.Reach, round.Pieces);
		return round.Pieces;
	}

	bool WaterResources::UploadSections(
		SDL_GPUCommandBuffer *command,
		WaterSet &set,
		const glm::mat4 &viewProjection,
		const Vector3 &eye,
		uint64_t frame
	) {
		const bool flat = !HasEye(viewProjection);
		std::vector<const std::vector<uint32_t> *> wanted;
		for (WaterRiver &river : set.Rivers)
			wanted.push_back(&river.PiecesRound(ReachRound(set, river, viewProjection, eye, flat)));

		std::vector<WaterSectionRow> rows;
		// Lays out what is missing behind row `from`. A piece that begins on the last row
		// laid out shares it.
		const auto lay = [&](uint32_t from) {
			rows.clear();
			for (size_t index = 0; index < set.Rivers.size(); index++) {
				WaterRiver &river = set.Rivers[index];
				for (const uint32_t piece : *wanted[index]) {
					if (river.Rows[piece] != WaterRiver::ABSENT) continue;
					const auto next = from + static_cast<uint32_t>(rows.size());
					const auto sections = river.Channels->SectionsOf(piece);
					const water::RiverPiece &cut = river.Channels->Pieces()[piece];
					const bool shared =
						next > 0 && Follows(*river.Channels, piece) &&
						river.Rows[piece - 1] != WaterRiver::ABSENT &&
						river.Rows[piece - 1] + river.Channels->Pieces()[piece - 1].Steps + 1 == next;
					river.Rows[piece] = shared ? next - 1 : next;
					const Vector3 place = river.Zero + cut.Place;
					for (const water::ChannelSection &section : sections.subspan(shared ? 1 : 0)) {
						const Vector3 centre = place + section.Centre;
						rows.push_back(
							{{centre.X, centre.Y, centre.Z, section.HalfWidth},
							 {section.Right.X, section.Right.Z, section.Depth, section.Speed},
							 {section.Along.X, section.Along.Y, section.Along.Z, section.Rapids},
							 {section.Way, section.Fallen, section.Foam, section.Dip},
							 {section.Silt, section.Over, section.Luck, 0.0f}}
						);
					}
				}
			}
		};
		lay(set.SectionsUsed);
		if (rows.empty()) return true;
		if (set.SectionRows == nullptr || set.SectionsUsed + rows.size() > set.SectionCapacity) {
			for (WaterRiver &river : set.Rivers)
				std::ranges::fill(river.Rows, WaterRiver::ABSENT);
			lay(0);
			// Eyes that are far apart, or a river that rises with the rain, would fill it
			// again and again.
			const uint32_t twice = set.SectionsBegunFrame + 120 > frame ? set.SectionCapacity * 2 : 0;
			const uint32_t capacity = std::max(
				{set.SectionCapacity, twice, 1024u, std::bit_ceil(static_cast<uint32_t>(rows.size()))}
			);
			if (capacity != set.SectionCapacity && set.SectionRows != nullptr) {
				gpu::ReleaseBuffer(Device, set.SectionRows);
				set.SectionRows = nullptr;
			}
			set.SectionCapacity = capacity;
			set.SectionsUsed = 0;
			set.SectionsBegunFrame = frame;
		}
		SDL_GPUBuffer *buffer = UploadWaterRows(
			Device,
			command,
			SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ,
			std::as_bytes(std::span(rows)),
			set.SectionRows,
			"water sections",
			set.SectionCapacity * static_cast<uint32_t>(sizeof(WaterSectionRow)),
			set.SectionsUsed * static_cast<uint32_t>(sizeof(WaterSectionRow))
		);
		if (buffer == nullptr) {
			Release(set);
			return false;
		}
		set.SectionRows = buffer;
		set.SectionsUsed += static_cast<uint32_t>(rows.size());
		return true;
	}

	WaterSight::WaterSight(const glm::mat4 &viewProjection, const Vector3 &eye, bool flat)
		: ViewProjection(viewProjection), Eye(eye), Flat(flat),
		  Sides(graph::Frustum::FromViewProjection(viewProjection)) {}

	std::vector<RiverRun> WaterSight::RunsOf(const WaterSet &set, WaterRiver &river) const {
		std::vector<RiverRun> runs;
		const core::AABB reach = ReachRound(set, river, ViewProjection, Eye, Flat);
		const Vector3 from = reach.Centre();
		const float waves = set.Field.Bodies[river.Body].Waves.Reach;
		const Vector3 below{waves + 1.0f, waves + 0.5f, waves + 1.0f};
		const Vector3 above{waves + 1.0f, waves + set.Bodies[river.Body].Row.Look.w + 1.0f, waves + 1.0f};
		uint32_t last = 0;
		const std::span<const water::RiverPiece> cuts = river.Channels->Pieces();
		for (const uint32_t piece : river.PiecesRound(reach)) {
			const uint32_t row = river.Rows[piece];
			const water::RiverPiece &cut = cuts[piece];
			core::AABB bounds = cut.Bounds;
			if (river.Sinks > 0.0f) {
				const float x = std::max(from.X - bounds.Minimum.X, bounds.Maximum.X - from.X),
							z = std::max(from.Z - bounds.Minimum.Z, bounds.Maximum.Z - from.Z);
				bounds.Minimum.Y -= (x * x + z * z) * river.Sinks;
			}
			if (row == WaterRiver::ABSENT || bounds.Maximum.X < reach.Minimum.X ||
				bounds.Minimum.X > reach.Maximum.X || bounds.Maximum.Z < reach.Minimum.Z ||
				bounds.Minimum.Z > reach.Maximum.Z ||
				!Sides.Intersects(
					core::AABB{bounds.Minimum + river.Zero - below, bounds.Maximum + river.Zero + above}
				))
				continue;
			const bool fine = (bounds.ClosestPoint(from) - from).Magnitude() < RIVER_FINE_METRES;
			const std::array<uint32_t, 2> &quads = fine ? RIVER_QUADS_NEAR : RIVER_QUADS_FAR;
			if (!runs.empty() && piece == last + 1 && runs.back().Stretch == cut.Stretch &&
				runs.back().Quads == quads && runs.back().FirstRow + runs.back().Steps == row)
				runs.back().Steps += cut.Steps;
			else
				runs.push_back({cut.Stretch, row, cut.Steps, quads});
			last = piece;
		}
		std::ranges::stable_sort(runs, std::ranges::greater{}, &RiverRun::Stretch);
		return runs;
	}

	std::array<WaterJoin, 2> JoinsOf(
		std::span<const WaterDraw> bodies,
		const water::WaterField &field,
		const WaterRiver &river,
		uint32_t stretch
	) {
		// A mouth stands this close to the water it opens into, in metres.
		constexpr float MEETING_METRES = 0.75f;
		std::array<WaterJoin, 2> joins{};
		const water::RiverStretch run = river.Channels->Stretches()[stretch];
		for (size_t end = 0; end < joins.size(); end++) {
			const uint32_t point = end == 0 ? run.First : run.First + run.Count - 1;
			const Vector3 place = river.Zero + river.Channels->Points()[point].Position;
			for (size_t other = 0; other < bodies.size(); other++) {
				if (bodies[other].Kind == WaterKind::River || bodies[other].Kind == WaterKind::Cells)
					continue;
				const auto rest = field.Bodies[other].RestHeightAt(place.X, place.Z);
				if (!rest || std::fabs(*rest - place.Y - river.Channels->Level()) > MEETING_METRES) continue;
				const WaterBodyRow &row = bodies[other].Row;
				joins[end].Place = {row.Place.x, row.Place.z, row.Extent.x, row.Extent.y};
				joins[end].Axes = row.Axes;
				joins[end].Shape = {row.Extent.w, *rest, 1.0f, 0.0f};
				break;
			}
		}
		if (run.Into != water::RiverStretch::NOWHERE) {
			const water::ChannelPoint &larger = river.Channels->Points()[run.Into];
			const Vector3 along = river.Channels->HeadingAt(run.Into);
			const Vector3 middle = river.Zero + larger.Position;
			const float half = larger.Shape.Width * 0.5f;
			// Along the larger one only as far as it is wide, so that a stream which runs
			// beside it further up is not taken for its mouth.
			joins[1].Place = {middle.X, middle.Z, half, 2.0f * half};
			joins[1].Axes = {-along.Z, along.X, along.X, along.Z};
			joins[1].Shape = {
				static_cast<float>(WaterKind::Rectangle), middle.Y + river.Channels->Level(), 1.0f, 0.0f
			};
		}
		return joins;
	}

	bool StandsInAir(const water::CompiledWater &body) {
		return body.Enclosed || body.Painted != nullptr;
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
		const float far = until(rows[2] - rows[3]);
		const float end = far > start ? far : std::numeric_limits<float>::infinity();
		// Seen edge on no place of the surface is in the middle, and any on the ray will do.
		float place = start;
		if (std::fabs(ahead.y) > 1.0e-6f) {
			const float off = (surface - from.y) / ahead.y;
			// How far before `off` the surface enters the picture, by the heights of its edges.
			const auto rise = [&](const glm::vec3 &side) {
				return std::fabs(side.y) * glm::dot(rows[3], from) / glm::dot(side, side);
			};
			const float before = (rise(rows[0]) + rise(rows[1])) / std::fabs(ahead.y);
			// Almost edge on the middle may be tens of kilometres behind water that shows, which
			// has to stay in reach. A camera far behind its picture has all of it far off.
			place = std::min(off, std::max(off - before, start) + OCEAN_REACH_METRES);
		}
		const glm::vec4 middle = from + glm::vec4{ahead * std::clamp(place, start, end), 0.0f};
		// Half the picture's height there over the tangent of 35 degrees.
		const float high = glm::dot(rows[3], middle) / (glm::length(glm::vec3{rows[1]}) * 0.7002075f);
		return {middle.x, surface + std::max(high, 1.0e-3f), middle.z};
	}

	glm::vec2 WaterStretch(float spacing, float side, float reach) {
		// `a * (exp(b * unit) - 1)` starts at `spacing` a quad and ends at the
		// reach. Halving finds `b`: the left side only grows with it.
		const float even = spacing * side * 0.5f;
		if (reach <= even) return {std::max(reach, 0.001f), 0.0f};
		float low = 0.0f, high = 30.0f;
		for (int turn = 0; turn < 32; turn++) {
			const float middle = (low + high) * 0.5f;
			(even / middle * std::expm1(middle) < reach ? low : high) = middle;
		}
		// `Stretched` of the shaders takes a curve this slight for none.
		if (high < 1.0e-3f) return {reach, 0.0f};
		return {reach / std::expm1(high), high};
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
		const glm::vec2 x = WaterStretch(spacing, side, reachOf(0)),
						z = WaterStretch(spacing, side, reachOf(1));
		row.Grid = {centre.x, centre.y, side, row.Grid.w};
		row.Stretch = {x.x, x.y, z.x, z.y};
		if (kind == WaterKind::Ocean) row.Extent.x = row.Extent.y = OCEAN_END_METRES;
		return grid;
	}

	bool WaterSight::Sees(const core::AABB &bounds) const {
		const Vector3 eye = EyeOver(bounds.Maximum.Y);
		const float reach = std::isinf(bounds.Maximum.X) ? OCEAN_END_METRES : OCEAN_REACH_METRES;
		const float lowX = std::max(bounds.Minimum.X, eye.X - reach);
		const float highX = std::min(bounds.Maximum.X, eye.X + reach);
		const float lowZ = std::max(bounds.Minimum.Z, eye.Z - reach);
		const float highZ = std::min(bounds.Maximum.Z, eye.Z + reach);
		if (lowX > highX || lowZ > highZ) return false;
		return Sides.Intersects(core::AABB{{lowX, bounds.Minimum.Y, lowZ}, {highX, bounds.Maximum.Y, highZ}});
	}

	WaterSeen SeenOf(WaterSet &set, const WaterSight &sight) {
		WaterSeen seen;
		std::vector<uint32_t> rivers;
		for (uint32_t index = 0; index < set.Bodies.size(); index++) {
			const WaterDraw &draw = set.Bodies[index];
			if (sight.Sees(draw.Bounds))
				(draw.Kind == WaterKind::River ? rivers : seen.Bodies).push_back(index);
		}
		seen.Runs.resize(set.Rivers.size());
		for (size_t index = 0; index < set.Rivers.size(); index++) {
			WaterRiver &river = set.Rivers[index];
			if (std::ranges::find(rivers, river.Body) == rivers.end()) continue;
			seen.Runs[index] = sight.RunsOf(set, river);
			river.Joins.resize(river.Channels->Stretches().size());
			for (const RiverRun &run : seen.Runs[index])
				if (auto &joins = river.Joins[run.Stretch]; !joins)
					joins = JoinsOf(set.Bodies, set.Field, river, run.Stretch);
		}
		seen.Bodies.insert(seen.Bodies.end(), rivers.begin(), rivers.end());
		// What stands in air after what is behind it.
		const auto boxes = std::ranges::stable_partition(seen.Bodies, [&](uint32_t index) {
			return !StandsInAir(set.Field.Bodies[index]);
		});
		std::ranges::sort(boxes, std::ranges::greater{}, [&](uint32_t index) {
			const core::AABB &bounds = set.Field.Bodies[index].Bounds;
			const Vector3 eye = sight.EyeOver(bounds.Maximum.Y);
			return (bounds.ClosestPoint(eye) - eye).MagnitudeSquared();
		});
		return seen;
	}

	namespace {
		// The part of the picture a box may show in: low X and Y, high X and Y, from -1 to 1.
		glm::vec4 RectOf(const glm::mat4 &viewProjection, const core::AABB &box) {
			constexpr glm::vec4 ALL{-1.0f, -1.0f, 1.0f, 1.0f};
			// One without an end has no corners.
			if (!std::isfinite(box.Minimum.X + box.Maximum.X)) return ALL;
			glm::vec4 rect{1.0f, 1.0f, -1.0f, -1.0f};
			for (int corner = 0; corner < 8; corner++) {
				const glm::vec4 at = viewProjection * glm::vec4{
														  (corner & 1) != 0 ? box.Maximum.X : box.Minimum.X,
														  (corner & 2) != 0 ? box.Maximum.Y : box.Minimum.Y,
														  (corner & 4) != 0 ? box.Maximum.Z : box.Minimum.Z,
														  1.0f
													  };
				// Part of it is behind the eye.
				if (at.w <= 1.0e-3f) return ALL;
				rect = {
					std::min(rect.x, at.x / at.w),
					std::min(rect.y, at.y / at.w),
					std::max(rect.z, at.x / at.w),
					std::max(rect.w, at.y / at.w)
				};
			}
			return rect;
		}
	}

	std::vector<WaterSeen> InTurns(const WaterSet &set, WaterSeen seen, const glm::mat4 &viewProjection) {
		// Boxes past these see each other's insides but not their faces.
		constexpr size_t MOST_TURNS = 5;
		std::vector<WaterSeen> turns(1);
		turns.front().Runs = std::move(seen.Runs);
		std::vector<glm::vec4> drawn;
		for (const uint32_t index : seen.Bodies) {
			const glm::vec4 rect = RectOf(viewProjection, set.Bodies[index].Bounds);
			const bool over =
				StandsInAir(set.Field.Bodies[index]) &&
				std::ranges::any_of(drawn, [&](const glm::vec4 &other) {
					return rect.x < other.z && other.x < rect.z && rect.y < other.w && other.y < rect.w;
				});
			if (over && turns.size() < MOST_TURNS) {
				turns.emplace_back();
				drawn.clear();
			}
			turns.back().Bodies.push_back(index);
			drawn.push_back(rect);
		}
		return turns;
	}

	bool SeenThrough(
		const WaterSet &set, size_t index, const core::CFrame &frame, const Vector3 &half, const Vector3 &eye
	) {
		const water::CompiledWater &body = set.Field.Bodies[index];
		const WaterDraw &draw = set.Bodies[index];
		// How far the box reaches along a way of length one.
		const auto reach = [&](const Vector3 &way) {
			return std::abs(way.Dot(frame.RightVector())) * half.X +
				   std::abs(way.Dot(frame.UpVector())) * half.Y + std::abs(way.Dot(frame.ZVector())) * half.Z;
		};
		const Vector3 place = frame.Position, up{0.0f, 1.0f, 0.0f};
		const float tall = reach(up);
		if (draw.Kind == WaterKind::River || draw.Kind == WaterKind::Cells) {
			if (!body.Reaches({place - Vector3{tall, tall, tall}, place + Vector3{tall, tall, tall}}))
				return false;
			const auto over = body.At(place), overEye = body.At(eye);
			return over && place.Y + tall <= over->Height && !(overEye && eye.Y < overEye->Height);
		}
		if (body.Painted != nullptr) {
			const auto inWater = [&](const Vector3 &at) {
				const auto over = body.At(at);
				return over && at.Y < over->Height && at.Y > over->Height - over->Depth;
			};
			if (inWater(eye)) return false;
			// It is in the water, or some water is between it and the eye.
			const Vector3 way = place - eye;
			const float far = way.Magnitude();
			if (far < 1.0e-3f) return false;
			const std::array<double, 3> &zero = body.PaintedZero;
			std::array<double, 3> met{};
			return scene::TerrainHit(
				*body.Painted,
				{eye.X - zero[0], eye.Y - zero[1], eye.Z - zero[2]},
				way * (1.0f / far),
				far,
				met
			);
		}
		// Things are seldom placed exactly, so a quarter of one may be over the border.
		constexpr float LOOSE = 0.5f;
		if (body.Enclosed) {
			bool within = true, eyeWithin = true;
			const Vector3 middle{body.Position.X, 0.5f * (body.SurfaceY + body.BedY()), body.Position.Z};
			const std::array ways{body.AxisX, up, body.AxisZ};
			const std::array halves{draw.Row.Extent.x, body.SurfaceY - middle.Y, draw.Row.Extent.y};
			for (size_t axis = 0; axis < ways.size(); axis++) {
				const float at = ways[axis].Dot(place - middle), looks = ways[axis].Dot(eye - middle);
				const float wide = reach(ways[axis]), side = at < 0.0f ? -1.0f : 1.0f;
				// It lies past this side, so it is behind the water for an eye before that side.
				if (std::abs(at) - LOOSE * wide >= halves[axis]) return looks * side < halves[axis];
				within = within && std::abs(at) + LOOSE * wide <= halves[axis];
				eyeWithin = eyeWithin && std::abs(looks) < halves[axis];
			}
			return within && !eyeWithin;
		}
		// Water in the ground shows its surface alone.
		const bool eyeUnder = eye.Y < body.SurfaceY && body.EdgeAt(eye.X, eye.Z) > 0.0f;
		if (place.Y - LOOSE * tall >= body.SurfaceY) return eyeUnder;
		return place.Y + LOOSE * tall <= body.SurfaceY && !eyeUnder && eye.Y > body.SurfaceY &&
			   body.EdgeAt(place.X, place.Z) > 0.0f;
	}

	WaterWaveRows PackWaves(const water::WaveSet &waves) {
		WaterWaveRows rows{};
		for (int32_t index = 0; index < waves.Count; index++) {
			const water::Wave &wave = waves.Waves[static_cast<size_t>(index)];
			rows[static_cast<size_t>(index)] = {
				{wave.DirectionX, wave.DirectionZ, wave.WaveNumber, wave.Amplitude},
				{wave.Sharpness, wave.AngularFrequency, wave.Phase, wave.FacedPhase}
			};
		}
		return rows;
	}

	float WhiteCrestsFrom(const water::WaveSet &waves, float windSpeed) {
		float steep = 0.0f, energy = 0.0f;
		for (int32_t index = 0; index < waves.Count; index++) {
			const water::Wave &wave = waves.Waves[static_cast<size_t>(index)];
			const float squeeze = wave.Amplitude * wave.WaveNumber * wave.Sharpness;
			steep += 0.5f * squeeze * squeeze;
			energy += 0.5f * wave.Amplitude * wave.Amplitude;
		}
		if (!(steep > 0.0f)) return NO_WHITE_CRESTS;
		if (!(windSpeed > 0.0f)) {
			// The wind that raises a sea as high, from the full growth in `Shores.cpp`, and less
			// of it for one longer than such a sea is, which rolls on unbroken.
			constexpr float GROWN = 0.24f / 9.81f, GROWN_STEEPNESS = 0.025f;
			const float height = 4.0f * std::sqrt(energy);
			const float steepness = height * waves.Waves[0].WaveNumber / (2.0f * std::numbers::pi_v<float>);
			windSpeed = std::sqrt(height / GROWN) * std::min(steepness / GROWN_STEEPNESS, 1.3f);
		}
		// Monahan and O'Muircheartaigh 1980: the share of the sea that is white in such a wind.
		const float share = std::min(3.84e-6f * std::pow(windSpeed, 3.41f), 0.25f);
		if (!(share > 1.0e-6f)) return NO_WHITE_CRESTS;
		// So many deviations up lies that share of a normal spread, after Hastings.
		const float tail = std::sqrt(-2.0f * std::log(share));
		const float deviations =
			tail - (2.30753f + 0.27061f * tail) / (1.0f + tail * (0.99229f + 0.04481f * tail));
		return deviations * std::sqrt(steep);
	}

	size_t SyncWater(Renderer &renderer, ecs::Store &store, core::Name owner) {
		ENGINE_PROFILE_CAT("water sync", core::ProfileCategory::Render);
		auto &state = RendererAccess::State(renderer);
		if (!state || state->Device == nullptr) return 0;
		RendererAccess::RequireOwningThread(renderer, "SyncWater");
		if (store.CountMatching<scene::WaterBody>() == 0 && !water::HasRoundWater(store)) {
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
		next.Field = water::CompileWater(
			store, std::max(water::WaterSeconds(store) - behind, 0.0), scene::TerrainWait::Never
		);
		// Found once: ground with rivers has a pond in each of its hollows, hundreds in a wide
		// country, and all of them lie under one weather and look alike.
		const ecs::Entity weather = water::WeatherProviderOf(store);
		Vector3 breeze;
		if (weather == ecs::NULL_ENTITY && !next.Field.Bodies.empty())
			if (const scene::Environment sky = scene::EnvironmentOf(store); sky.HasClouds)
				breeze = scene::BreezeOf(sky.CloudLayer);
		const scene::GlobalWind authored = scene::GlobalWindOf(store);
		WaterSet &held = resources.Worlds[owner.Id()];
		// The ponds of a ground come one after another and just before its rivers, and all have
		// the look and the waves of the one authored body.
		ecs::Entity seen = ecs::NULL_ENTITY;
		WaterBodyRow shared;
		core::Name net;
		const scene::WaterWaves *raising = nullptr;
		WaterWind wind;
		float wash = 0.0f, whiteIn = 0.0f, whiteFrom = 0.0f;
		next.Bodies.reserve(next.Field.Bodies.size());
		for (const water::CompiledWater &body : next.Field.Bodies) {
			// Painted water has the waves of a depth of its own, and not those of the rivers.
			const bool first = body.Body != seen || body.Painted != nullptr;
			if (first) {
				shared = WaterLookOf(store, body.Body, next.Field.Seconds, net);
				raising = store.Get<scene::WaterWaves>(body.Body);
				next.Waves.push_back(PackWaves(body.Waves));
				wash = WashOf(body);
				seen = body.Body;
			}
			WaterDraw draw = Pack(body, shared);
			draw.Waves = static_cast<uint32_t>(next.Waves.size() - 1);
			draw.Net = net;
			// Without weather it blows alike over all of them.
			if (first || weather != ecs::NULL_ENTITY)
				wind = WindOn(store, weather, breeze, authored, body, raising);
			draw.Row.Wind = {
				wind.Rippling.x, wind.Rippling.y, wash, body.OfGround && body.Painted == nullptr ? 1.0f : 0.0f
			};
			const bool raised = raising != nullptr && raising->Model == scene::WaterWaveModel::WindSea;
			const float blows = raised ? glm::length(wind.Raising) : 0.0f;
			if (first || blows != whiteIn) whiteFrom = WhiteCrestsFrom(body.Waves, blows);
			whiteIn = blows;
			draw.Row.Grid.w = whiteFrom;
			if (body.Rivers != nullptr) {
				WaterRiver river{next.Bodies.size(), body.Rivers, body.RiversZero, {}};
				const auto known = std::ranges::find(held.Rivers, river.Channels, &WaterRiver::Channels);
				if (known != held.Rivers.end() && known->Zero == river.Zero) {
					river.Rows = std::move(known->Rows);
					river.Joins = std::move(known->Joins);
					river.Rounds = std::move(known->Rounds);
				}
				if (river.Rows.empty()) river.Rows.resize(body.Rivers->Pieces().size(), WaterRiver::ABSENT);
				next.Rivers.push_back(std::move(river));
			}
			next.Bodies.push_back(draw);
		}
		ENGINE_DELTA("render.water.bodies.pack");
		if (resources.Lakes != nullptr) resources.Lakes->Sweep(state->FrameCounter);
		if (resources.RoundRivers != nullptr) resources.RoundRivers->Sweep(state->FrameCounter);
		next.Round = SyncRoundSeas(held.Round, next.Field.Round, store, next.Field.Seconds);
		if (!LieAsBefore(held, next))
			for (WaterRiver &river : next.Rivers)
				river.Joins.clear();
		next.Trails = held.Trails != nullptr ? held.Trails : std::make_shared<WakeTrails>();
		next.WakeCount =
			PackWakes(store, next.Field.Seconds, next.Field.Round.get(), *next.Trails, next.Wakes);
		next.Seconds = static_cast<float>(std::fmod(next.Field.Seconds, WATER_CLOCK_SECONDS));

		next.Moving = !SamePicture(held, next) || !SameRoundSeas(held.Round.get(), next.Round.get()) ||
					  resources.IsFillingShores(next.Field, state->FrameCounter) ||
					  resources.IsMakingMemories(held, state->FrameCounter) ||
					  (next.Round != nullptr && resources.Lakes != nullptr && resources.Lakes->Arriving()) ||
					  (next.Round != nullptr && resources.RoundRivers != nullptr &&
					   resources.RoundRivers->Arriving()) ||
					  (next.Round != nullptr && MouthsArrive(*next.Round));
		next.Revision = next.Moving ? ++resources.Revisions : held.Revision;
		// A second sync in one frame finds the clock where the first left it.
		const double step = next.Field.Seconds - held.Field.Seconds;
		next.Step = held.SyncedFrame == state->FrameCounter	   ? held.Step
					: step > 0.0 && step <= LONGEST_WATER_STEP ? static_cast<float>(step)
															   : 0.0f;
		next.SyncedFrame = state->FrameCounter;
		next.Memories = std::move(held.Memories);
		next.Shown = std::move(held.Shown);
		next.SectionRows = held.SectionRows;
		next.SectionCapacity = held.SectionCapacity;
		next.SectionsUsed = held.SectionsUsed;
		next.SectionsBegunFrame = held.SectionsBegunFrame;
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
		ENGINE_DELTA_ROWS("render.water.sync", next.Bodies.size(), next.Moving ? next.Bodies.size() : 0);
		held = std::move(next);
		return held.Bodies.size() + (held.Round != nullptr ? held.Round->Water->Balls.size() : 0);
	}

	bool WaterMoving(const Renderer &renderer, core::Name owner) {
		const auto &state = RendererAccess::State(renderer);
		const WaterSet *set = state && state->Water ? state->Water->Find(owner) : nullptr;
		return set != nullptr && set->Moving;
	}

	bool WaterMoving(const Renderer &renderer, core::Name owner, size_t slot) {
		if (WaterMoving(renderer, owner)) return true;
		const auto &state = RendererAccess::State(renderer);
		const WaterSet *set = state && state->Water ? state->Water->Find(owner) : nullptr;
		return set != nullptr && (!set->Bodies.empty() || set->Round != nullptr) &&
			   slot < state->SceneSlots.size() && state->SceneSlots[slot].WaterRevision != set->Revision;
	}
}
