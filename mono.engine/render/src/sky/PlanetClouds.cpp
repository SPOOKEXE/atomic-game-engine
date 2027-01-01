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
		// What the settings of a `CloudCompute`, which are shares of a dome, are in metres.
		//@{
		constexpr double CLOUD_HEIGHT_METRES = 5'000.0;
		constexpr double CLOUD_CELL_METRES = 12'000.0;
		constexpr double CLOUD_TOP_METRES = 12'000.0;
		//@}
		// The tops stay under this share of the air.
		constexpr double CLOUD_AIR_SHARE = 0.35;
		// Extinction in a metre for each of `Clouds::Density`.
		constexpr double CLOUD_TAKES = 0.03;
		constexpr uint32_t CLOUD_NOISE_SIDE = 128, CLOUD_CLIMATE_SIDE = 128;
		// The least texels along a cascade, and the most of what the sun may turn before the map is
		// made again.
		constexpr uint32_t CLOUD_SHADOW_SIDE = 512;
		constexpr float CLOUD_SUN_HELD = 0.9999996f;
		// The weather drifts past itself by one of its largest lumps in this time.
		constexpr double CLOUD_CHANGE_SECONDS = 14'000.0;
		// A picture that is further behind than this is painted at once and not a face a frame.
		constexpr double CLOUD_LATE_SECONDS = 4.0 * PLANET_CLOUD_STEP;

		glm::dvec3 CloudVec(const core::Vector3 &from) {
			return {from.X, from.Y, from.Z};
		}

		// The same on every machine, 0 to 1.
		double CloudChance(uint64_t seed, uint64_t which) {
			uint64_t word = seed + which * 0x9e3779b97f4a7c15ull;
			word = (word ^ (word >> 30)) * 0xbf58476d1ce4e5b9ull;
			word = (word ^ (word >> 27)) * 0x94d049bb133111ebull;
			return double((word ^ (word >> 31)) >> 11) * 0x1.0p-53;
		}

		uint64_t CloudSeed(const scene::Environment &environment, const scene::PlanetSet::Body &body) {
			return scene::MixSignature(environment.CloudVolume.Seed, body.Planet.Seed);
		}

		// Of the wind round the body: the axis `scene::PlanetWindAxis` has it turn about, and by how much
		// in a second.
		struct CloudWind {
			glm::dvec3 Axis{0.0, 1.0, 0.0};
			double Rate = 0.0;
		};
		CloudWind CloudWindOf(const scene::Environment &environment, const scene::PlanetSet::Body &body) {
			CloudWind wind;
			const scene::Clouds &layer = environment.CloudLayer;
			const double much = std::hypot(double(layer.WindDirection.X), double(layer.WindDirection.Y));
			if (!(much > 1e-6) || !std::isfinite(much)) return wind;
			const scene::PlanetPlace axis =
				scene::PlanetWindAxis(double(layer.WindDirection.X), double(layer.WindDirection.Y));
			wind.Axis = {axis[0], axis[1], axis[2]};
			wind.Rate = double(layer.WindSpeed) / double(body.Planet.Radius);
			return wind;
		}

		// From the frame the wind carries to that of the planet.
		glm::dmat3 CloudTurned(const CloudWind &wind, double time) {
			const double angle = std::isfinite(time) ? std::fmod(wind.Rate * time, 2.0 * CLOUD_PI) : 0.0;
			const double sine = std::sin(angle), cosine = std::cos(angle);
			glm::dmat3 turned;
			for (int column = 0; column < 3; ++column) {
				glm::dvec3 way{0.0};
				way[column] = 1.0;
				turned[column] = way * cosine + glm::cross(wind.Axis, way) * sine +
								 wind.Axis * glm::dot(wind.Axis, way) * (1.0 - cosine);
			}
			return turned;
		}

		glm::dvec3 CloudEye(const scene::PlanetSet::Body &body, const core::Vector3 &eye) {
			return CloudVec(eye) - glm::dvec3{body.Middle[0], body.Middle[1], body.Middle[2]};
		}

		struct CloudHeights {
			double Scale = 1.0, Base = 0.0, Thick = 0.0, Top = 0.0, Veil = 0.0;
		};
		CloudHeights
		CloudHeightsOf(const scene::Environment &environment, const scene::PlanetSet::Body &body) {
			const scene::CloudCompute &volume = environment.CloudVolume;
			CloudHeights out;
			const double air = AirNumbersOf(environment, body.Planet).Top;
			out.Scale = std::min(CLOUD_AIR_SHARE * air / CLOUD_TOP_METRES, 1.0);
			out.Base = std::max(double(volume.Height) * CLOUD_HEIGHT_METRES, 100.0) * out.Scale;
			out.Thick = std::max(double(volume.Thickness) * CLOUD_HEIGHT_METRES, 50.0) * out.Scale;
			out.Top = std::max(CLOUD_TOP_METRES * out.Scale, out.Base + 1.5 * out.Thick);
			out.Veil = out.Base + 0.75 * (out.Top - out.Base);
			return out;
		}

		// How much taller than fair weather the clouds of a preset stand.
		float CloudTaller(scene::CloudComputeShader shader) {
			return shader == scene::CloudComputeShader::Storm	  ? 0.45f
				   : shader == scene::CloudComputeShader::Stratus ? -0.12f
																  : 0.0f;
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
		const CloudHeights heights = CloudHeightsOf(environment, body);
		const glm::dmat3 turned = CloudTurned(CloudWindOf(environment, body), time);
		const glm::dvec3 at = glm::transpose(turned) * CloudEye(body, eye);
		PlanetCloudRows rows;
		for (int row = 0; row < 3; ++row)
			rows.Turn[size_t(row)] = glm::vec4(turned[row], 0.0);
		// Metres of a tile of each size of noise. None is a whole multiple of another.
		const double single = std::max(double(volume.CellSize) * CLOUD_CELL_METRES, 60.0) * heights.Scale;
		const std::array<double, 4> tiles{single * 41.3, single * 8.0, single * 2.31, single * 0.437};
		for (size_t size = 0; size < tiles.size(); ++size) {
			const glm::dvec3 cell = at / tiles[size];
			rows.Cells[size] = glm::vec4(cell - glm::floor(cell), 1.0 / tiles[size]);
		}
		rows.Heights = {heights.Base, heights.Thick, heights.Top, heights.Veil};
		rows.Look = {
			double(layer.Density) * CLOUD_TAKES / heights.Scale,
			volume.Detail,
			double(body.Planet.Radius) * CLOUD_PI * 0.5 / double(PLANET_CLOUD_SIDE),
			float(volume.Shader)
		};
		rows.Colour = {layer.Colour.R, layer.Colour.G, layer.Colour.B, volume.Scattering};
		rows.Levels = {
			heights.Base,
			heights.Base + 0.6 * heights.Thick,
			heights.Base + 1.4 * heights.Thick,
			std::max(heights.Base + 0.5 * (heights.Top - heights.Base), heights.Base + 1.45 * heights.Thick)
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
		const CloudWind wind = CloudWindOf(environment, body);
		return glm::cross(wind.Axis, CloudEye(body, eye)) * (wind.Rate * (to - from));
	}

	PlanetCloudCoverRows PlanetCloudCoverRowsOf(
		const scene::Environment &environment, const scene::PlanetSet::Body &body, double time
	) {
		PlanetCloudCoverRows rows;
		const CloudWind wind = CloudWindOf(environment, body);
		const glm::dmat3 turned = CloudTurned(wind, time);
		for (int column = 0; column < 3; ++column)
			rows.Back[size_t(column)] = glm::vec4(turned[column], 0.0);
		const uint64_t seed = CloudSeed(environment, body);
		const double changed = std::isfinite(time) ? time / CLOUD_CHANGE_SECONDS : 0.0;
		rows.Change = glm::vec4(glm::dvec3{0.77, 0.21, -0.6} * changed, double(seed & 0xffffffu));
		rows.Look = {
			environment.CloudLayer.Cover,
			CloudTaller(environment.CloudVolume.Shader),
			float(PLANET_CLOUD_SIDE),
			0.0f
		};
		for (size_t index = 0; index < PLANET_STORMS; ++index) {
			// Each lives for some hours, and then another one comes up elsewhere.
			const auto chance = [&](uint64_t life, uint64_t which) {
				return CloudChance(seed, (life * PLANET_STORMS + index) * 16 + which);
			};
			const double lasts = 10'000.0 + 14'000.0 * CloudChance(seed ^ 0x5707, index);
			const double lived =
				(std::isfinite(time) ? time : 0.0) / lasts + CloudChance(seed ^ 0x90a5, index);
			const double life = std::floor(lived), age = lived - life;
			const uint64_t which = uint64_t(int64_t(life));
			const bool tropic = index < 9;
			const double latitude = tropic ? 9.0 + 14.0 * chance(which, 0) : 36.0 + 26.0 * chance(which, 0);
			const bool south = index % 2 != 0;
			const scene::PlanetPlace way =
				scene::PlanetWay(south ? -latitude : latitude, 360.0 * chance(which, 1) - 180.0);
			const double middle = (life + 0.5 - CloudChance(seed ^ 0x90a5, index)) * lasts;
			const glm::dvec3 at =
				glm::transpose(CloudTurned(wind, middle)) * glm::dvec3{way[0], way[1], way[2]};
			const double grown = std::pow(std::sin(CLOUD_PI * age), 0.8);
			const double wide = tropic ? 0.055 + 0.05 * chance(which, 2) : 0.11 + 0.14 * chance(which, 2);
			const double strength = grown * (0.55 + 0.45 * chance(which, 3));
			rows.StormAt[index] = glm::vec4(at, wide);
			rows.StormLook[index] = {
				strength,
				south ? -1.0 : 1.0,
				tropic ? std::clamp((strength - 0.65) * 6.0, 0.0, 1.0) : 0.0,
				0.0
			};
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
		const double whole = (radius + CloudHeightsOf(environment, body).Top) * 1.01;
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
			const double cell = double(Land->Planet().Radius) * CLOUD_PI * 0.5 / double(side);
			const double sea = Land->Planet().HasSea ? double(Land->Planet().SeaLevel) : -1e9;
			// Whole land that stands this high in the wind lifts all of the air.
			const double high = std::max(Land->Highest() * 0.25, 1.0);
			for (uint32_t row = first; row < first + rows; ++row)
				for (uint32_t column = 0; column < side; ++column) {
					const scene::PlanetPlace way =
						scene::PlanetPictureWay(side, row / side, row % side, column);
					const glm::dvec3 at{way[0], way[1], way[2]};
					// What prevails: from the east along the equator, from the west in the middle latitudes,
					// and towards the equator between. `Clouds::WindDirection` may change by the frame.
					const glm::dvec3 beside{at.z, 0.0, -at.x};
					const double lying = 3.0 * std::asin(std::clamp(at.y, -1.0, 1.0));
					const glm::dvec3 blows =
						-std::cos(lying) * beside - std::sin(lying) * glm::cross(at, beside);
					glm::dvec3 wind = at - blows * (1.6 * cell / double(Land->Planet().Radius));
					wind /= glm::length(wind);
					const double here = std::max(Land->HeightAt(way, cell), sea);
					const double before = std::max(Land->HeightAt({wind.x, wind.y, wind.z}, cell), sea);
					const double lift = std::clamp((here - before) / high, 0.0, 1.0);
					Texels[size_t(row) * side + column] = {
						scene::PlanetTexelAt(*Land, way).Moisture,
						uint8_t(std::lround(lift * 255.0)),
						uint8_t(here <= sea ? 255 : 0),
						255
					};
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
		SDL_DispatchGPUCompute(pass, PLANET_CLOUD_SIDE / 8, PLANET_CLOUD_SIDE / 8, 1);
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
		uint64_t key = scene::MixSignature(CloudSeed(environment, body), scene::PlanetSignature(body.Planet));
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
			if (cube == nullptr) cube = CloudCube(device, PLANET_CLOUD_SIDE, true);
			if (cube == nullptr) return {};
		}

		if (held->Weather == nullptr) {
			held->Weather = std::make_shared<Climate>();
			Climate &climate = *held->Weather;
			climate.Land = std::move(land);
			const uint32_t side = climate.Land != nullptr ? CLOUD_CLIMATE_SIDE : 1;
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
			const uint32_t side = climate.Land != nullptr ? CLOUD_CLIMATE_SIDE : 1;
			if (climate.Cube == nullptr) climate.Cube = CloudCube(device, side, false);
			if (climate.Cube == nullptr ||
				!SendCloudClimate(device, command, climate.Cube, side, climate.Texels))
				return {};
			climate.Sent = true;
			Pending = GpuCommandIdentity(command);
		}

		const double time = std::isfinite(environment.CloudTime) ? environment.CloudTime : 0.0;
		const double step = std::floor(time / PLANET_CLOUD_STEP) * PLANET_CLOUD_STEP;
		const CloudWind wind = CloudWindOf(environment, body);
		uint64_t wanted = CloudMix(key, step);
		for (const double value :
			 {double(environment.CloudLayer.Cover),
			  double(CloudTaller(environment.CloudVolume.Shader)),
			  wind.Axis.x,
			  wind.Axis.y,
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
