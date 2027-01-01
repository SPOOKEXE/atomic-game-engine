// See `PlanetClouds.hpp`.

#include "PlanetClouds.hpp"

#include "../EnvironmentModes.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "presentation/GpuCommandIdentity.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/planets/PlanetPicture.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <numbers>

namespace engine::render {
	namespace {
		constexpr double CLOUD_PI = std::numbers::pi;
		// Extinction in a metre for each of `Clouds::Density`.
		constexpr double CLOUD_TAKES = 0.03;
		constexpr uint32_t CLOUD_NOISE_SIDE = 128;
		// The least texels along a cascade, and the most of what the sun may turn before the map is
		// made again.
		constexpr uint32_t CLOUD_SHADOW_SIDE = 512;
		constexpr float CLOUD_SUN_HELD = 0.9999996f;
		// A picture that is further behind than this is painted at once and not a face a frame.
		constexpr double CLOUD_LATE_SECONDS = 4.0 * scene::PLANET_CLOUD_STEP;

		glm::dvec3 CloudVec(const core::Vector3 &from) {
			return {from.X, from.Y, from.Z};
		}

		// The columns that turn a way of the frame the wind carries to that of the planet.
		glm::dmat3
		CloudTurned(const scene::Environment &environment, const scene::PlanetSet::Body &body, double time) {
			const scene::PlanetTurn turn =
				scene::PlanetTurned(scene::PlanetWindOf(environment, body.Planet), time);
			glm::dmat3 turned;
			for (int column = 0; column < 3; ++column)
				for (int lane = 0; lane < 3; ++lane)
					turned[column][lane] = turn[size_t(column)][size_t(lane)];
			return turned;
		}

		glm::dvec3 CloudEye(const scene::PlanetSet::Body &body, const core::Vector3 &eye) {
			return CloudVec(eye) - glm::dvec3{body.Middle[0], body.Middle[1], body.Middle[2]};
		}

		uint64_t CloudMix(uint64_t signature, double value) {
			return scene::MixSignature(signature, std::bit_cast<uint64_t>(value));
		}

		SDL_GPUTexture *CloudCube(SDL_GPUDevice *device, uint32_t side, bool written) {
			SDL_GPUTextureCreateInfo info{};
			info.type = SDL_GPU_TEXTURETYPE_CUBE;
			info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
			info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
			if (written)
				info.usage |= SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE;
			info.width = info.height = side;
			info.layer_count_or_depth = 6;
			info.num_levels = written ? uint32_t(std::bit_width(side)) : 1;
			info.sample_count = SDL_GPU_SAMPLECOUNT_1;
			return gpu::CreateTexture(device, &info);
		}

		void CloudUniforms(
			SDL_GPUCommandBuffer *command, const PlaceRows &place, const void *rows, uint32_t size
		) {
			SDL_PushGPUComputeUniformData(command, 0, &place, sizeof(place));
			SDL_PushGPUComputeUniformData(command, 1, rows, size);
		}
	}

	const scene::PlanetSet::Body *
	CloudedPlanet(const scene::Environment &environment, const core::Vector3 &eye) {
		if (!EnvironmentModesOf(environment).PlanetClouds) return nullptr;
		const scene::PlanetSet::Body *const body = environment.Planets.Nearest({eye.X, eye.Y, eye.Z});
		return body != nullptr && AirNumbersOf(environment, body->Planet).Top > 0.0 ? body : nullptr;
	}

	void PlanetSunAxes(const glm::vec3 &toSun, glm::dvec3 &right, glm::dvec3 &over) {
		const glm::vec3 beside = std::abs(toSun.y) < 0.9f ? glm::vec3{0, 1, 0} : glm::vec3{1, 0, 0};
		right = glm::normalize(glm::cross(glm::dvec3(beside), glm::dvec3(toSun)));
		over = glm::cross(glm::dvec3(toSun), right);
	}

	bool PlanetCloudCastsShadow(const scene::Environment &environment) {
		return EnvironmentModesOf(environment).PlanetClouds && environment.Weather.ShadowsEnabled &&
			   environment.Weather.ShadowStrength > 0.0f;
	}

	PlanetCloudRows PlanetCloudRowsOf(
		const scene::Environment &environment,
		const scene::PlanetSet::Body &body,
		const core::Vector3 &eye,
		double time
	) {
		const scene::CloudCompute &volume = environment.CloudVolume;
		const scene::Clouds &layer = environment.CloudLayer;
		const scene::PlanetCloudHeights heights = scene::PlanetCloudHeightsOf(environment, body.Planet);
		const glm::dmat3 turned = CloudTurned(environment, body, time);
		const glm::dvec3 at = glm::transpose(turned) * CloudEye(body, eye);
		PlanetCloudRows rows;
		for (int row = 0; row < 3; ++row)
			rows.Turn[size_t(row)] = glm::vec4(turned[row], 0.0);
		const std::array<double, 4> tiles = scene::PlanetCloudTiles(environment, heights);
		for (size_t size = 0; size < tiles.size(); ++size) {
			const glm::dvec3 cell = at / tiles[size];
			rows.Cells[size] = glm::vec4(cell - glm::floor(cell), 1.0 / tiles[size]);
		}
		rows.Heights = {
			heights.Base, heights.Thick, heights.Top, heights.Base + 0.75 * (heights.Top - heights.Base)
		};
		rows.Look = {
			double(layer.Density) * CLOUD_TAKES / heights.Scale,
			volume.Detail,
			double(body.Planet.Radius) * CLOUD_PI * 0.5 / double(scene::PLANET_CLOUD_SIDE),
			float(volume.Shader)
		};
		rows.Colour = {layer.Colour.R, layer.Colour.G, layer.Colour.B, volume.Scattering};
		rows.Levels = {
			heights.Base,
			heights.Base + 0.6 * heights.Thick,
			heights.Base + 1.4 * heights.Thick,
			std::max(heights.Base + 0.5 * (heights.Top - heights.Base), heights.Base + 1.45 * heights.Thick)
		};
		const scene::CloudRain &rain = environment.Rain;
		rows.Rain = {
			rain.Enabled ? rain.Strength * scene::PLANET_RAIN_MILLIMETRES_PER_HOUR : 0.0f,
			body.Planet.Temperature,
			scene::PLANET_SNOW_SHARE,
			0.0f
		};
		return rows;
	}

	glm::dvec3 PlanetCloudTravel(
		const scene::Environment &environment,
		const scene::PlanetSet::Body &body,
		const core::Vector3 &eye,
		double from,
		double to
	) {
		const scene::PlanetWind wind = scene::PlanetWindOf(environment, body.Planet);
		return glm::cross(glm::dvec3{wind.Axis[0], wind.Axis[1], wind.Axis[2]}, CloudEye(body, eye)) *
			   (wind.Rate * (to - from));
	}

	PlanetCloudCoverRows PlanetCloudCoverRowsOf(
		const scene::Environment &environment, const scene::PlanetSet::Body &body, double time
	) {
		const scene::PlanetCloudCover cover = scene::PlanetCloudCoverOf(environment, body.Planet, time);
		const auto lanes = [](const scene::PlanetPlace &place, double last) {
			return glm::vec4(glm::dvec4{place[0], place[1], place[2], last});
		};
		PlanetCloudCoverRows rows;
		for (size_t column = 0; column < 3; ++column)
			rows.Back[column] = lanes(cover.Back[column], 0.0);
		rows.Change = lanes(cover.Change, double(cover.Salt));
		rows.Look = {cover.Asked, cover.Taller, float(scene::PLANET_CLOUD_SIDE), 0.0f};
		for (size_t index = 0; index < cover.Storms.size(); ++index) {
			const scene::PlanetCloudCover::Storm &storm = cover.Storms[index];
			rows.StormAt[index] = lanes(storm.At, storm.Wide);
			rows.StormLook[index] = {storm.Strength, storm.Winds, storm.Eye, 0.0};
		}
		return rows;
	}

	PlanetCloudShadowPlan PlanPlanetCloudShadow(
		const scene::Environment &environment,
		const scene::PlanetSet::Body &body,
		const core::Vector3 &focus,
		const core::Vector3 &eye,
		core::Vector3 toSun,
		core::Vector3 held,
		uint64_t cover
	) {
		PlanetCloudShadowPlan plan;
		const float length = toSun.Magnitude();
		if (!(length > 0.0f) || !std::isfinite(length)) return plan;
		toSun = toSun * (1.0f / length);
		if (held.Dot(toSun) >= CLOUD_SUN_HELD) toSun = held;
		const scene::WeatherCompute &settings = environment.Weather;
		const double radius = double(body.Planet.Radius);
		const uint32_t side = std::max(std::min(settings.ShadowResolution, 1024u), CLOUD_SHADOW_SIDE);
		const glm::vec3 sun{toSun.X, toSun.Y, toSun.Z};
		glm::dvec3 right, over;
		PlanetSunAxes(sun, right, over);
		const glm::dvec3 from = CloudEye(body, focus), watch = CloudEye(body, eye);
		const glm::dvec3 under = from / std::max(glm::length(from), 1.0) * radius;

		// From the shadows round the eye to the whole planet, evenly between.
		const double whole = (radius + scene::PlanetCloudHeightsOf(environment, body.Planet).Top) * 1.01;
		const double nearest = std::clamp(double(settings.ShadowDistanceMetres), 500.0, whole);
		const double wider = std::pow(whole / nearest, 1.0 / double(WEATHER_SHADOW_CASCADES - 1));
		WeatherShadowLightingUniforms &lighting = plan.Map.Lighting;
		double half = nearest;
		for (size_t ring = 0; ring < WEATHER_SHADOW_CASCADES; ++ring, half *= wider) {
			// In steps of an eighth of its width, which are whole texels, so that nothing swims.
			const double step = half * 0.25;
			glm::dvec2 middle{0.0};
			if (ring + 1 < WEATHER_SHADOW_CASCADES)
				middle = glm::round(glm::dvec2{glm::dot(under, right), glm::dot(under, over)} / step) * step;
			lighting.Regions[ring] = glm::vec4(middle, half, 0.0);
			plan.Rows.Rings[ring] =
				glm::vec4(middle - glm::dvec2{glm::dot(watch, right), glm::dot(watch, over)}, half, 0.0);
		}
		const double metres = 2.0 * nearest / double(side), speed = double(environment.CloudLayer.WindSpeed);
		double time = 0.0;
		if (speed > 0.0 && std::isfinite(environment.CloudTime)) {
			const double interval = std::max(double(settings.ShadowUpdateSeconds), metres * 0.25 / speed);
			time = std::floor(environment.CloudTime / interval) * interval;
		}
		plan.Rows.Shell = PlanetCloudRowsOf(environment, body, eye, time);
		for (size_t ring = 0; ring < WEATHER_SHADOW_CASCADES; ++ring)
			lighting.Regions[ring].w = plan.Rows.Shell.Levels[int(ring)];
		plan.Rows.ToSun = glm::vec4(sun, 0.0f);
		plan.Rows.Quality = {side, WEATHER_SHADOW_CASCADES, 0, 0};
		// Less than none for a count is what says that the map is of this kind.
		lighting.Controls = {
			settings.ShadowsEnabled ? settings.ShadowStrength : 1.0f,
			plan.Rows.Shell.Heights.x,
			plan.Rows.Shell.Heights.z,
			-float(WEATHER_SHADOW_CASCADES)
		};
		lighting.ToSun = plan.Rows.ToSun;
		lighting.Receiver = {body.Middle[0], body.Middle[1], body.Middle[2], radius};

		plan.Map.Resolution = side;
		plan.Map.Cascades = WEATHER_SHADOW_CASCADES;
		plan.Map.Sun = toSun;
		plan.Map.Density = environment.CloudLayer.Density;
		plan.Map.Enabled = true;
		uint64_t signature = scene::MixSignature(0x706c616e6574ull, cover);
		signature = CloudMix(signature, time);
		signature = scene::MixSignature(signature, side);
		for (const glm::vec4 &row :
			 {lighting.Regions[0],
			  lighting.Regions[1],
			  lighting.Regions[2],
			  lighting.Regions[3],
			  lighting.Controls,
			  lighting.ToSun,
			  lighting.Receiver,
			  plan.Rows.Shell.Heights,
			  plan.Rows.Shell.Look})
			for (int lane = 0; lane < 4; ++lane)
				signature = CloudMix(signature, double(row[lane]));
		for (const glm::vec4 &cell : plan.Rows.Shell.Cells)
			signature = CloudMix(signature, double(cell.w));
		plan.Map.Signature = signature;
		return plan;
	}

	// What of the climate clouds ask for, painted by workers: how wet it is, how much the land lifts the
	// wind, and whether it is sea. A cube of its own, as the land's has neither of the last two.
	struct PlanetClouds::Climate {
		std::shared_ptr<const scene::PlanetGround> Land;
		std::vector<std::array<uint8_t, 4>> Texels;
		SDL_GPUTexture *Cube = nullptr;
		bool Sent = false;
		parallel::TaskScope Scope{
			"planet cloud climate", parallel::TaskLane::Background, core::ProfileCategory::Weather
		};

		void Paint(uint32_t side, uint32_t first, uint32_t rows) {
			for (uint32_t row = first; row < first + rows; ++row)
				for (uint32_t column = 0; column < side; ++column) {
					const scene::PlanetCloudClimate at = scene::PlanetCloudClimateAt(
						*Land, scene::PlanetPictureWay(side, row / side, row % side, column)
					);
					Texels[size_t(row) * side + column] = {at.Moisture, at.Lift, at.Sea, at.Whole};
				}
		}
	};

	namespace {
		bool SendCloudClimate(
			SDL_GPUDevice *device,
			SDL_GPUCommandBuffer *command,
			SDL_GPUTexture *cube,
			uint32_t side,
			const std::vector<std::array<uint8_t, 4>> &texels
		) {
			SDL_GPUTransferBufferCreateInfo info{};
			info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
			info.size = uint32_t(texels.size() * sizeof(texels[0]));
			SDL_GPUTransferBuffer *const staging = gpu::CreateTransferBuffer(device, &info);
			if (staging == nullptr) return false;
			void *const mapped = SDL_MapGPUTransferBuffer(device, staging, false);
			SDL_GPUCopyPass *copy = nullptr;
			if (mapped != nullptr) {
				std::memcpy(mapped, texels.data(), info.size);
				SDL_UnmapGPUTransferBuffer(device, staging);
				copy = SDL_BeginGPUCopyPass(command);
			}
			if (copy != nullptr) {
				for (uint32_t face = 0; face < 6; ++face) {
					SDL_GPUTextureTransferInfo from{};
					from.transfer_buffer = staging;
					from.offset = face * info.size / 6;
					from.pixels_per_row = from.rows_per_layer = side;
					SDL_GPUTextureRegion region{};
					region.texture = cube;
					region.layer = face;
					region.w = region.h = side;
					region.d = 1;
					gpu::UploadTexture(copy, &from, &region, false, info.size / 6, "planet cloud climate");
				}
				SDL_EndGPUCopyPass(copy);
			}
			gpu::ReleaseTransferBuffer(device, staging);
			return copy != nullptr;
		}
	}

	void PlanetClouds::PaintFace(SDL_GPUCommandBuffer *command, Held &held) const {
		held.Rows.Look.w = float(held.Faces);
		SDL_GPUStorageTextureReadWriteBinding output{};
		output.texture = held.Covers[1];
		output.layer = held.Faces;
		SDL_GPUComputePass *const pass = SDL_BeginGPUComputePass(command, &output, 1, nullptr, 0);
		if (pass == nullptr) return;
		SDL_BindGPUComputePipeline(pass, CoverProgram);
		const SDL_GPUTextureSamplerBinding climate{held.Weather->Cube, Wrapping};
		SDL_BindGPUComputeSamplers(pass, 0, &climate, 1);
		SDL_PushGPUComputeUniformData(command, 0, &held.Rows, sizeof(held.Rows));
		SDL_DispatchGPUCompute(pass, scene::PLANET_CLOUD_SIDE / 8, scene::PLANET_CLOUD_SIDE / 8, 1);
		SDL_EndGPUComputePass(pass);
		++held.Faces;
	}

	PlanetClouds::Bound PlanetClouds::Get(
		SDL_GPUDevice *device,
		SDL_GPUCommandBuffer *command,
		const scene::Environment &environment,
		const scene::PlanetSet::Body &body,
		std::shared_ptr<const scene::PlanetGround> land,
		uint64_t frame,
		const Loader &load
	) {
		if (Refused || device == nullptr || command == nullptr) return {};
		ENGINE_PROFILE_CAT("planet clouds", core::ProfileCategory::Weather);
		if (MarchProgram == nullptr) {
			NoiseProgram = load("planet-cloud-noise.comp", 0, 1, 1);
			CoverProgram = load("planet-cloud-cover.comp", 1, 1, 1);
			ShadowProgram = load("planet-cloud-shadow.comp", 2, 1, 2);
			MarchProgram = load("planet-clouds.comp", 4, 2, 2);
			SDL_GPUSamplerCreateInfo sampler{};
			sampler.min_filter = sampler.mag_filter = SDL_GPU_FILTER_LINEAR;
			sampler.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
			sampler.address_mode_u = sampler.address_mode_v = sampler.address_mode_w =
				SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
			sampler.max_lod = 16.0f;
			Wrapping = SDL_CreateGPUSampler(device, &sampler);
			SDL_GPUTextureCreateInfo info{};
			info.type = SDL_GPU_TEXTURETYPE_3D;
			info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
			info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE;
			info.width = info.height = info.layer_count_or_depth = CLOUD_NOISE_SIDE;
			info.num_levels = 1;
			info.sample_count = SDL_GPU_SAMPLECOUNT_1;
			Noise = gpu::CreateTexture(device, &info);
			Refused =
				!NoiseProgram || !CoverProgram || !ShadowProgram || !MarchProgram || !Wrapping || !Noise;
			if (Refused) {
				ENGINE_WARN("planet clouds: the device refused what they need: {}", SDL_GetError());
				return {};
			}
		}
		if (!NoiseMade) {
			SDL_GPUStorageTextureReadWriteBinding output{};
			output.texture = Noise;
			SDL_GPUComputePass *const pass = SDL_BeginGPUComputePass(command, &output, 1, nullptr, 0);
			if (pass == nullptr) return {};
			SDL_BindGPUComputePipeline(pass, NoiseProgram);
			const glm::uvec4 size{CLOUD_NOISE_SIDE, 0, 0, 0};
			SDL_PushGPUComputeUniformData(command, 0, &size, sizeof(size));
			SDL_DispatchGPUCompute(pass, CLOUD_NOISE_SIDE / 8, CLOUD_NOISE_SIDE / 8, CLOUD_NOISE_SIDE);
			SDL_EndGPUComputePass(pass);
			NoiseMade = true;
			Pending = GpuCommandIdentity(command);
		}

		// One picture for each body, whichever world it is in.
		uint64_t key = scene::MixSignature(
			scene::MixSignature(environment.CloudVolume.Seed, body.Planet.Seed),
			scene::PlanetSignature(body.Planet)
		);
		key = scene::MixSignature(key, land != nullptr ? land->Signature() : 0);
		auto held = std::ranges::find(Worlds, key, &Held::Body);
		if (held == Worlds.end()) {
			// Those that nobody looked at for some seconds make room.
			std::erase_if(Worlds, [&](Held &old) {
				const bool idle = old.Seen + 600 < frame;
				if (idle) Drop(device, old);
				return idle;
			});
			held = Worlds.emplace(Worlds.end());
			held->Body = key;
		}
		held->Seen = frame;
		for (SDL_GPUTexture *&cube : held->Covers) {
			if (cube == nullptr) cube = CloudCube(device, scene::PLANET_CLOUD_SIDE, true);
			if (cube == nullptr) return {};
		}

		if (held->Weather == nullptr) {
			held->Weather = std::make_shared<Climate>();
			Climate &climate = *held->Weather;
			climate.Land = std::move(land);
			const uint32_t side = climate.Land != nullptr ? scene::PLANET_CLOUD_CLIMATE_SIDE : 1;
			climate.Texels.assign(
				size_t(side) * side * 6, {128, 0, uint8_t(body.Planet.HasSea ? 255 : 0), 255}
			);
			for (uint32_t row = 0, rows = 24; climate.Land != nullptr && row < side * 6; row += rows)
				climate.Scope.Start(
					"paint planet cloud climate",
					[work = &climate, side, row, count = std::min(rows, side * 6 - row)] {
						work->Paint(side, row, count);
					}
				);
		}
		Climate &climate = *held->Weather;
		if (climate.Scope.Outstanding() > 0) climate.Scope.Poll();
		if (climate.Scope.Outstanding() > 0) return {};
		if (!climate.Sent) {
			const uint32_t side = climate.Land != nullptr ? scene::PLANET_CLOUD_CLIMATE_SIDE : 1;
			if (climate.Cube == nullptr) climate.Cube = CloudCube(device, side, false);
			if (climate.Cube == nullptr ||
				!SendCloudClimate(device, command, climate.Cube, side, climate.Texels))
				return {};
			climate.Sent = true;
			Pending = GpuCommandIdentity(command);
		}

		const double time = std::isfinite(environment.CloudTime) ? environment.CloudTime : 0.0;
		const double step = std::floor(time / scene::PLANET_CLOUD_STEP) * scene::PLANET_CLOUD_STEP;
		const scene::PlanetWind wind = scene::PlanetWindOf(environment, body.Planet);
		uint64_t wanted = CloudMix(key, step);
		for (const double value :
			 {double(environment.CloudLayer.Cover),
			  double(environment.CloudVolume.Shader),
			  wind.Axis[0],
			  wind.Axis[1],
			  wind.Rate})
			wanted = CloudMix(wanted, value);
		const auto start = [&] {
			held->Rows = PlanetCloudCoverRowsOf(environment, body, step);
			held->Painted = wanted;
			held->PaintedTime = step;
			held->Faces = 0;
		};
		if (held->Shown != wanted) {
			const bool late = held->Shown == 0 || std::abs(step - held->ShownTime) > CLOUD_LATE_SECONDS;
			if (held->Faces >= 6 || (late && held->Painted != wanted)) start();
			Pending = GpuCommandIdentity(command);
			do
				PaintFace(command, *held);
			while (late && held->Faces < 6);
			if (held->Faces >= 6) {
				SDL_GenerateMipmapsForGPUTexture(command, held->Covers[1]);
				std::swap(held->Covers[0], held->Covers[1]);
				held->Shown = held->Painted;
				held->ShownTime = held->PaintedTime;
			}
		}
		return {held->Covers[0], Noise, held->Shown};
	}

	bool PlanetClouds::RecordShadow(
		SDL_GPUCommandBuffer *command,
		const Bound &bound,
		const PlaceRows &place,
		const PlanetCloudShadowPlan &plan,
		SDL_GPUTexture *destination
	) const {
		SDL_GPUStorageTextureReadWriteBinding output{};
		output.texture = destination;
		output.cycle = true;
		SDL_GPUComputePass *const pass = SDL_BeginGPUComputePass(command, &output, 1, nullptr, 0);
		if (pass == nullptr) return false;
		SDL_BindGPUComputePipeline(pass, ShadowProgram);
		const std::array from{
			SDL_GPUTextureSamplerBinding{bound.Cover, Wrapping},
			SDL_GPUTextureSamplerBinding{bound.Noise, Wrapping},
		};
		SDL_BindGPUComputeSamplers(pass, 0, from.data(), uint32_t(from.size()));
		CloudUniforms(command, place, &plan.Rows, sizeof(plan.Rows));
		const uint32_t side = plan.Map.Resolution;
		SDL_DispatchGPUCompute(pass, (side + 7) / 8, (side * plan.Map.Cascades + 7) / 8, 1);
		SDL_EndGPUComputePass(pass);
		return true;
	}

	bool PlanetClouds::RecordMarch(
		SDL_GPUCommandBuffer *command,
		const Bound &bound,
		const PlaceRows &place,
		const PlanetCloudMarchRows &rows,
		SDL_GPUTexture *depth,
		SDL_GPUTexture *shadow,
		SDL_GPUTexture *clouds,
		SDL_GPUTexture *cloudDepth
	) const {
		std::array<SDL_GPUStorageTextureReadWriteBinding, 2> output{};
		output[0].texture = clouds;
		output[1].texture = cloudDepth;
		output[0].cycle = output[1].cycle = true;
		SDL_GPUComputePass *const pass = SDL_BeginGPUComputePass(command, output.data(), 2, nullptr, 0);
		if (pass == nullptr) return false;
		SDL_BindGPUComputePipeline(pass, MarchProgram);
		const std::array from{
			SDL_GPUTextureSamplerBinding{depth, Wrapping},
			SDL_GPUTextureSamplerBinding{bound.Cover, Wrapping},
			SDL_GPUTextureSamplerBinding{bound.Noise, Wrapping},
			SDL_GPUTextureSamplerBinding{shadow, Wrapping},
		};
		SDL_BindGPUComputeSamplers(pass, 0, from.data(), uint32_t(from.size()));
		CloudUniforms(command, place, &rows, sizeof(rows));
		SDL_DispatchGPUCompute(pass, (rows.Extents.z + 7) / 8, (rows.Extents.w + 7) / 8, 1);
		SDL_EndGPUComputePass(pass);
		return true;
	}

	void PlanetClouds::Commit(const void *command) {
		if (Pending == GpuCommandIdentity(command)) Pending = nullptr;
	}

	void PlanetClouds::Discard(const void *command) {
		if (Pending == nullptr || (command != nullptr && Pending != GpuCommandIdentity(command))) return;
		Pending = nullptr;
		NoiseMade = false;
		for (Held &held : Worlds) {
			held.Shown = held.Painted = 0;
			held.Faces = 6;
			if (held.Weather != nullptr) held.Weather->Sent = false;
		}
	}

	void PlanetClouds::Drop(SDL_GPUDevice *device, Held &held) const {
		for (SDL_GPUTexture *&cube : held.Covers) {
			if (cube != nullptr) gpu::ReleaseTexture(device, cube);
			cube = nullptr;
		}
		if (held.Weather != nullptr && held.Weather->Cube != nullptr)
			gpu::ReleaseTexture(device, held.Weather->Cube);
		held.Weather.reset();
	}

	void PlanetClouds::Release(SDL_GPUDevice *device) {
		for (Held &held : Worlds)
			Drop(device, held);
		Worlds.clear();
		if (Noise != nullptr) gpu::ReleaseTexture(device, Noise);
		if (Wrapping != nullptr) SDL_ReleaseGPUSampler(device, Wrapping);
		for (SDL_GPUComputePipeline *const program :
			 {NoiseProgram, CoverProgram, ShadowProgram, MarchProgram})
			if (program != nullptr) SDL_ReleaseGPUComputePipeline(device, program);
		*this = {};
	}
}
