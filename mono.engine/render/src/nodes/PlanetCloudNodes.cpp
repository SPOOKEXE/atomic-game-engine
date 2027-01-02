// The clouds of a planet in the nodes that draw weather: see `sky/PlanetClouds.hpp`.

#include "capture/ViewRecording.hpp"
#include "pipeline/RenderCounters.hpp"
#include "sky/PlanetClouds.hpp"
#include "weather/WeatherTemporal.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/render/terrain/TerrainView.hpp>

#include <glm/ext/matrix_transform.hpp>

#include <algorithm>
#include <bit>
#include <cmath>

namespace engine::render {
	namespace {
		// Rays of a view: each pixel of a picture of half the size at 2560 by 1440.
		constexpr double PLANET_CLOUD_RAYS = 1280.0 * 720.0;
		// Metres in what the distances of the cloud depth are counted in, less one.
		constexpr float PLANET_CLOUD_UNIT = 999.0f;
		// What painting the weather of a planet is timed as, before a node of its own begins.
		const core::Name PLANET_WEATHER_PASS("planet-weather");

		glm::uvec2 PlanetCloudExtent(uint32_t width, uint32_t height) {
			const double share = std::min(std::sqrt(PLANET_CLOUD_RAYS / (double(width) * height)), 1.0);
			return {std::max(1u, uint32_t(width * share)), std::max(1u, uint32_t(height * share))};
		}

		// Through a place some hundred metres out: nearer ones are lost far from the world's zero.
		glm::vec3 PlanetCloudRay(const glm::mat4 &clipToEye, float x, float y) {
			const glm::vec4 at = clipToEye * glm::vec4{x, y, 0.001f, 1.0f};
			return glm::normalize(glm::vec3(at) / at.w);
		}
	}

	PlanetClouds::Bound Renderer::Impl::PlanetWeatherAt(
		SDL_GPUCommandBuffer *command,
		const scene::Environment &environment,
		const core::Vector3 &eye,
		const scene::RoundGround *ground
	) {
		const scene::PlanetSet::Body *const body = CloudedPlanet(environment, eye);
		if (body == nullptr || !Caps.HasCompute) return {};
		// Both lists have the order of `PlanetsOf`.
		const size_t which = size_t(body - environment.Planets.Bodies.data());
		std::shared_ptr<const scene::PlanetGround> land;
		if (ground != nullptr && which < ground->Bodies().size()) land = ground->Bodies()[which].Land;
		return PlanetWeather.Get(
			Device,
			command,
			environment,
			*body,
			std::move(land),
			FrameCounter,
			[this](const char *name, uint32_t samplers, uint32_t images, uint32_t uniforms) {
				return LoadComputePipeline(name, samplers, 0, images, 0, 8, 8, uniforms);
			}
		);
	}

	bool ViewRecording::PlanetCloudsHere() const {
		return CloudedPlanet(
				   Prepared.CurrentLighting.EnvironmentState,
				   {Prepared.CameraEye.x, Prepared.CameraEye.y, Prepared.CameraEye.z}
			   ) != nullptr;
	}

	const scene::RoundGround *ViewRecording::RoundGroundDrawn() const {
		const TerrainView *const ground = Input.Source != nullptr ? Input.Source->Terrain : nullptr;
		return ground != nullptr ? ground->Ground.Round.get() : nullptr;
	}

	bool ViewRecording::RecordPlanetCloudShadow(const graph::RunContext &context) {
		const scene::Environment &environment = Prepared.CurrentLighting.EnvironmentState;
		const core::Vector3 eye{Prepared.CameraEye.x, Prepared.CameraEye.y, Prepared.CameraEye.z};
		auto *found = State->WeatherFieldOf(Input.World, Prepared.Pipeline->Name);
		// The weather itself may be painted here, also in a frame that keeps its shadows.
		EnterNamedPass(PLANET_WEATHER_PASS);
		const auto bound =
			PlanetClouds::Bound(State->PlanetWeatherAt(Live.Command, environment, eye, RoundGroundDrawn()));
		if (!bound.IsValid()) {
			if (found != nullptr) found->Shadows.Forget();
			return true;
		}
		if (found == nullptr) {
			found = &State->WeatherGenerations.emplace_back();
			found->World = Input.World;
			found->Pipeline = Prepared.Pipeline->Name;
		}
		// Views of one world share the map, which lies round the eye of the first.
		core::Vector3 focus = eye;
		for (const auto &view : State->WeatherViews)
			if (view.World == Input.World) {
				focus = view.Demand.View.CameraPositionMetres;
				break;
			}
		const PlanetCloudShadowPlan plan = PlanPlanetCloudShadow(
			environment,
			*CloudedPlanet(environment, eye),
			focus,
			eye,
			// `Sun` is the way its light goes.
			{-State->Sun.x, -State->Sun.y, -State->Sun.z},
			found->Shadows.Held ? found->Shadows.HeldSun : core::Vector3{},
			bound.Signature
		);
		if (!plan.Map.Enabled) {
			found->Shadows.Forget();
			return true;
		}
		const auto *const description = Prepared.Pipeline->Graph.FindResourceDesc(context.Writes.front());
		if (description == nullptr) return true;
		const auto retained = State->FindGraphTarget(
			*Prepared.Pipeline, description->Name, graph::NodeScope::World, Input.World
		);
		if (retained.IsValid() && retained.Texture == found->Shadows.Texture &&
			retained.Width == plan.Map.Resolution &&
			retained.Height == plan.Map.Resolution * plan.Map.Cascades &&
			found->Shadows.Contents.Matches(plan.Map.Signature, Live.Command)) {
			Count(RenderCounter::WeatherShadowCacheHits, 1);
			StageHistoryWrites(context, Live.Command);
			return true;
		}
		State->GraphResources.WorldNames[Input.World] = Input.Source->WorldName;
		const auto target = State->EnsureGraphTarget(
			*Prepared.Pipeline,
			context.Writes.front(),
			Input.World,
			plan.Map.Resolution,
			plan.Map.Resolution * plan.Map.Cascades,
			true
		);
		if (!target.IsValid()) {
			found->Shadows.Forget();
			return true;
		}
		EnterNamedPass(context.Name);
		if (!State->PlanetWeather.RecordShadow(Live.Command, bound, Prepared.Place, plan, target.Texture)) {
			found->Shadows.Forget();
			return true;
		}
		found->Shadows.Stage(plan.Map, target.Texture, Live.Command);
		Count(RenderCounter::WeatherShadowRebuilds, 1);
		++Result.ComputeDispatches;
		StageHistoryWrites(context, Live.Command);
		return true;
	}

	bool ViewRecording::PlanPlanetClouds(
		PlanetCloudPicture &picture,
		const scene::WorldLighting &lighting,
		const core::Vector3 &eye,
		const glm::mat4 &viewProjection,
		uint32_t width,
		uint32_t height
	) {
		const scene::Environment &environment = lighting.EnvironmentState;
		const scene::PlanetSet::Body *const body = CloudedPlanet(environment, eye);
		if (body == nullptr) return false;
		picture.Weather = State->PlanetWeatherAt(Live.Command, environment, eye, RoundGroundDrawn());
		if (!picture.Weather.IsValid()) return false;
		PlanetCloudMarchRows &rows = picture.Rows;
		rows.ClipToEye = PassUnclip::OfScene(viewProjection, {eye.X, eye.Y, eye.Z});
		rows.Shell = PlanetCloudRowsOf(environment, *body, eye, environment.CloudTime);
		rows.Ambient = {lighting.Ambient.R, lighting.Ambient.G, lighting.Ambient.B, 0.0f};
		const core::Color3 &sky = environment.SkyAmbientAboveCloud.value_or(lighting.OutdoorAmbient);
		rows.Sky = {sky.R, sky.G, sky.B, 0.0f};
		const glm::uvec2 marched = PlanetCloudExtent(width, height);
		rows.Extents = {width, height, marched.x, marched.y};
		const float beside = 2.0f / float(marched.y);
		const float cosine = glm::dot(
			PlanetCloudRay(rows.ClipToEye.Matrix(), 0.0f, 0.0f),
			PlanetCloudRay(rows.ClipToEye.Matrix(), 0.0f, 64.0f * beside)
		);
		rows.Quality = {
			0u,
			std::clamp(environment.CloudVolume.Steps * 6u, 24u, 144u),
			std::bit_cast<uint32_t>(std::acos(std::clamp(cosine, -1.0f, 1.0f)) / 64.0f),
			0u
		};
		picture.Shadow = State->FallbackTexture;
		const auto *const generation = State->WeatherFieldOf(Input.World, Prepared.Pipeline->Name);
		if (generation != nullptr && generation->Shadows.Texture != nullptr)
			if (const auto *const sun = generation->Shadows.LightingFor(Live.Command);
				sun != nullptr && sun->Controls.w < 0.0f) {
				rows.Sun = *sun;
				picture.Shadow = generation->Shadows.Texture;
			}
		return true;
	}

	bool ViewRecording::RecordPlanetClouds(const graph::RunContext &context) {
		// Rays side by side come from far behind their eye and have no one place in the shell.
		if (Input.Viewer.Back > 0.0f) return true;
		const auto depth = GraphTexture(context.Reads[1], context, false);
		const auto target = GraphTexture(context.Writes[0], context, true);
		const auto cloudDepth = GraphTexture(context.Writes[1], context, true);
		if (!depth.IsValid() || !target.IsValid() || !cloudDepth.IsValid() ||
			target.Format != SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT || cloudDepth.Format != target.Format ||
			cloudDepth.Width != target.Width || cloudDepth.Height != target.Height)
			return true;
		PlanetCloudPicture picture;
		const core::Vector3 eye{Prepared.CameraEye.x, Prepared.CameraEye.y, Prepared.CameraEye.z};
		if (!PlanPlanetClouds(
				picture,
				Prepared.CurrentLighting,
				eye,
				Prepared.SkyViewProjection,
				target.Width,
				target.Height
			))
			return true;
		picture.Rows.Extents.x = depth.Width;
		picture.Rows.Extents.y = depth.Height;
		picture.Rows.Quality.x =
			State->WeatherTemporalAt(Input.TargetSlot, Input.World, Prepared.Pipeline->Name).JitterFrame;
		EnterNamedPass(context.Name);
		if (!State->PlanetWeather.RecordMarch(
				Live.Command,
				picture.Weather,
				Prepared.Place,
				picture.Rows,
				depth.Texture,
				picture.Shadow,
				target.Texture,
				cloudDepth.Texture
			))
			return true;
		++Result.ComputeDispatches;
		Live.WeatherIntegrationRecorded = true;
		Live.WeatherBefore =
			[this, picture](
				SDL_GPUTexture *before, glm::uvec2 size, SDL_GPUTexture *light, SDL_GPUTexture *depths
			) mutable {
				const glm::uvec2 marched = PlanetCloudExtent(size.x, size.y);
				picture.Rows.Extents = {size.x, size.y, marched.x, marched.y};
				// No history smooths this one.
				picture.Rows.Quality.x = 0;
				if (!State->PlanetWeather.RecordMarch(
						Live.Command,
						picture.Weather,
						Prepared.Place,
						picture.Rows,
						before,
						picture.Shadow,
						light,
						depths
					))
					return glm::vec2(0.0f);
				++Result.ComputeDispatches;
				return glm::vec2(marched) / glm::vec2(size);
			};
		StageHistoryWrites(context, Live.Command);
		return true;
	}

	bool ViewRecording::RecordPlanetCloudReconstruct(const graph::RunContext &context) {
		const auto refuse = [&] {
			State->ReleaseWeatherTemporalSlot(Input.TargetSlot);
			return PublishIdentity(context, context.Reads[0], context.Writes[1]);
		};
		if (!Live.WeatherIntegrationRecorded || !State->WeatherTemporalCompute ||
			!State->WeatherReconstructCompute)
			return refuse();
		const auto source = GraphTexture(context.Reads[0], context, false);
		const auto depth = GraphTexture(context.Reads[1], context, false);
		const auto clouds = GraphTexture(context.Reads[2], context, false);
		const auto cloudDepth = GraphTexture(context.Reads[3], context, false);
		const auto resolved = GraphTexture(context.Writes[0], context, true);
		const auto target = GraphTexture(context.Writes[1], context, true);
		if (!source.IsValid() || !depth.IsValid() || !clouds.IsValid() || !cloudDepth.IsValid() ||
			!resolved.IsValid() || !target.IsValid() || source.Width != target.Width ||
			source.Height != target.Height || depth.Width != target.Width || depth.Height != target.Height ||
			clouds.Width != resolved.Width || clouds.Height != resolved.Height ||
			target.Format != SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT || resolved.Format != target.Format)
			return refuse();
		auto &history = State->WeatherTemporalAt(Input.TargetSlot, Input.World, Prepared.Pipeline->Name);
		if (!EnsureWeatherTemporalHistory(State->Device, history, resolved.Width, resolved.Height))
			return refuse();
		const scene::Environment &environment = Prepared.CurrentLighting.EnvironmentState;
		const core::Vector3 eye{Prepared.CameraEye.x, Prepared.CameraEye.y, Prepared.CameraEye.z};
		const scene::PlanetSet::Body *const body = CloudedPlanet(environment, eye);
		if (body == nullptr) return refuse();

		const glm::uvec2 marched = PlanetCloudExtent(resolved.Width, resolved.Height);
		WeatherTemporalFrame current;
		current.Key.World = Input.World;
		current.Key.Provider = scene::PlanetSignature(body->Planet);
		uint64_t content = scene::MixSignature(0x706c616e6574ull, uint32_t(environment.CloudVolume.Shader));
		content = scene::MixSignature(content, environment.CloudVolume.Seed);
		for (const float value :
			 {environment.CloudVolume.Height,
			  environment.CloudVolume.Thickness,
			  environment.CloudVolume.CellSize,
			  environment.CloudVolume.Detail})
			content = scene::MixSignature(content, std::bit_cast<uint32_t>(value));
		current.Key.Content = content;
		current.Key.Width = marched.x;
		current.Key.Height = marched.y;
		current.FromPlanet =
			glm::dvec3{eye.X, eye.Y, eye.Z} - glm::dvec3{body->Middle[0], body->Middle[1], body->Middle[2]};
		current.CloudTime = environment.CloudTime;
		// Of ways out of the eye only: what is measured from the world's zero is not exact far from it,
		// and that zero may move from a frame to the next.
		current.ViewProjection = glm::mat4(
			glm::translate(glm::dmat4(Prepared.SkyViewProjection), glm::dvec3{eye.X, eye.Y, eye.Z})
		);

		WeatherReconstructionUniforms uniforms;
		uniforms.ClipToEye = PassUnclip::OfScene(Prepared.SkyViewProjection, glm::vec3(Prepared.CameraEye));
		uniforms.PreviousViewProjection = history.Accepted.ViewProjection;
		uniforms.PreviousEye = {0.0f, 0.0f, 0.0f, PLANET_CLOUD_UNIT};
		uniforms.Extents = {target.Width, target.Height, marched.x, marched.y};
		uniforms.CloudDisplacement.w = float(environment.CloudEffect);
		// A ray that grazes the shell meets its cloud a good part of the way nearer or further each time.
		uniforms.Limits.y = 0.25f;
		uniforms.Limits.w = 2.0f;
		const WeatherTemporalKey &before = history.Accepted.Key;
		const bool follows = history.Ready && !history.PendingCommand && !Prepared.CameraCut &&
							 before.World == current.Key.World && before.Provider == current.Key.Provider &&
							 before.Content == content && before.Width == marched.x &&
							 before.Height == marched.y &&
							 std::abs(current.CloudTime - history.Accepted.CloudTime) < 2.0;
		if (follows) {
			uniforms.Eye = glm::vec4(current.FromPlanet - history.Accepted.FromPlanet, 0.0);
			uniforms.CloudDisplacement = glm::vec4(
				glm::vec3(
					PlanetCloudTravel(environment, *body, eye, history.Accepted.CloudTime, current.CloudTime)
				),
				uniforms.CloudDisplacement.w
			);
			history.JitterFrame = history.JitterFrame + 1 == 0 ? 1 : history.JitterFrame + 1;
		} else {
			uniforms.Limits.x = 0.0f;
			history.JitterFrame = 0;
			Count(RenderCounter::WeatherHistoryResets, 1);
		}
		history.Stage(current, Live.Command);
		EnterNamedPass(context.Name);
		if (!RecordWeatherReconstruction(
				Live.Command,
				State->WeatherTemporalCompute,
				State->WeatherReconstructFor(environment.CloudShader),
				source.Texture,
				depth.Texture,
				clouds.Texture,
				cloudDepth.Texture,
				resolved.Texture,
				target.Texture,
				history,
				State->WeatherSampler,
				uniforms
			))
			return refuse();
		Result.ComputeDispatches += 2;
		StageHistoryWrites(context, Live.Command);
		return true;
	}

	bool ViewRecording::RecordPlanetCaptureClouds(
		const scene::WorldLighting &lighting,
		const core::Vector3 &eye,
		const glm::mat4 &viewProjection,
		SDL_GPUTexture *colour,
		SDL_GPUTexture *depth,
		uint32_t width,
		uint32_t height
	) {
		auto &scratch = Prepared.Bank->WeatherCapture;
		PlanetCloudPicture picture;
		if (!PlanPlanetClouds(picture, lighting, eye, viewProjection, (width + 1) / 2, (height + 1) / 2))
			return false;
		picture.Rows.Extents.x = width;
		picture.Rows.Extents.y = height;
		if (!State->PlanetWeather.RecordMarch(
				Live.Command,
				picture.Weather,
				PlaceRowsOf(lighting, eye, RoundGroundDrawn()),
				picture.Rows,
				depth,
				picture.Shadow,
				scratch.Clouds,
				scratch.Depth
			))
			return false;
		WeatherReconstructionUniforms uniforms;
		uniforms.ClipToEye = picture.Rows.ClipToEye;
		uniforms.PreviousEye.w = PLANET_CLOUD_UNIT;
		uniforms.Limits.x = 0.0f;
		uniforms.Extents = picture.Rows.Extents;
		uniforms.CloudDisplacement.w = float(lighting.EnvironmentState.CloudEffect);
		WeatherTemporalHistory none;
		if (!RecordWeatherReconstruction(
				Live.Command,
				State->WeatherTemporalCompute,
				State->WeatherReconstructFor(lighting.EnvironmentState.CloudShader),
				colour,
				depth,
				scratch.Clouds,
				scratch.Depth,
				scratch.Resolved,
				scratch.Composite,
				none,
				State->WeatherSampler,
				uniforms,
				false
			))
			return false;
		Result.ComputeDispatches += 3;
		return true;
	}
}
