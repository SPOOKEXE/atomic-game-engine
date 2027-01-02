#include "capture/ViewRecording.hpp"
#include "pipeline/RenderCounters.hpp"
#include "resources/GpuHeap.hpp"
#include "weather/DomeCloudShadows.hpp"
#include "weather/WeatherShadows.hpp"

#include <algorithm>

namespace engine::render {

	void ViewRecording::RegisterWeatherShadowNodes(ContextNodeTable<ViewRecording> &frameNodes) {
		frameNodes.Set(core::Name("weather-shadow-map"), &ViewRecording::RecordNodeWeatherShadowMap);
	}

	bool ViewRecording::RecordNodeWeatherShadowMap(const graph::RunContext &context) {
		if (context.Reads.size() != 2 || context.Writes.size() != 1) return false;
		const auto &environment = Prepared.CurrentLighting.EnvironmentState;
		if (PlanetCloudsHere()) return RecordPlanetCloudShadow(context);
		const auto &controls = environment.Weather;
		const float effectiveDensity =
			environment.CloudLayer.Density * std::clamp(environment.CloudLayer.Cover, 0.0f, 1.0f);
		const bool painted = DomeCloudCastsShadow(environment);
		auto *found = State->WeatherFieldOf(Input.World, Prepared.Pipeline->Name);
		if (found == nullptr && painted && State->Caps.HasCompute) {
			found = &State->WeatherGenerations.emplace_back();
			found->World = Input.World;
			found->Pipeline = Prepared.Pipeline->Name;
		}
		if (found == nullptr) return true;
		const core::Vector3 sun{State->Sun.x, State->Sun.y, State->Sun.z};
		const CloudShadowRequest request = CloudShadowRequestOf(environment, sun, Input.TargetSlot);
		// This view reads no map, and another view of the world may still use one.
		if (request.Settings == 0) {
			LeaveCloudShadowMaps(found->Shadows, found->OtherShadows, request.Slot);
			return true;
		}
		const auto *description = Prepared.Pipeline->Graph.FindResourceDesc(context.Writes.front());
		const ShownCloudShadow shown =
			ShowCloudShadowMap(found->Shadows, found->OtherShadows, request, State->FrameCounter);
		for (SDL_GPUTexture *dropped : shown.Dropped)
			State->ReleaseGraphTarget(dropped);
		if (!found->OtherShadows.empty() && description != nullptr) {
			State->ShowGraphTarget(
				*Prepared.Pipeline,
				description->Name,
				graph::NodeScope::World,
				Input.World,
				found->Shadows.Texture
			);
		}
		if (shown.Borrowed) {
			Count(RenderCounter::WeatherShadowBorrowed, 1);
			if (found->Shadows.LightingFor(Live.Command) != nullptr)
				StageHistoryWrites(context, Live.Command);
			return true;
		}
		const auto *inputs = painted ? nullptr : found->InputsFor(Live.Command);
		const bool resident = environment.HasWeatherCompute && controls.Enabled && controls.ShadowsEnabled &&
							  effectiveDensity > 0 && inputs && inputs->Uniforms.Phase.z != UINT32_MAX &&
							  (inputs->Stateful || found->FieldWords != 0);
		if (!State->Caps.HasCompute || (!painted && !resident)) {
			found->Shadows.Forget();
			return true;
		}
		std::array<WeatherResidencyView, weather::MAXIMUM_RESIDENCY_VIEWS> views{};
		size_t viewCount = 0;
		for (const auto &view : State->WeatherViews)
			if (view.World == Input.World && viewCount < views.size()) views[viewCount++] = view.Demand;
		const auto current =
			std::find_if(views.begin(), views.begin() + viewCount, [this](const WeatherResidencyView &view) {
				return view.View.CameraPositionMetres == Input.CameraFrame.Position;
			});
		if (current == views.begin() + viewCount && viewCount < views.size()) {
			WeatherResidencyView view;
			view.View.Key = Input.TargetSlot;
			view.View.CameraPositionMetres = Input.CameraFrame.Position;
			views[viewCount++] = view;
		}
		const auto receivers = std::span(views).first(viewCount);
		const DomeCloudShadowPlan dome = BuildDomeCloudShadowPlan(environment, sun, receivers);
		const auto weatherPlan = [&](core::Vector3 planSun, float planDensity) {
			return BuildWeatherShadowPlan(
				controls,
				*inputs,
				planSun,
				planDensity,
				scene::MixSignature(environment.Clock.Epoch, environment.WeatherHistoryRevision),
				receivers,
				WeatherLookOf(environment, controls)
			);
		};
		WeatherShadowPlan plan = painted ? dome.Map : weatherPlan(sun, effectiveDensity);
		// A retained map built from nearly this sun and cover stands in until the
		// next motion step, so easing either does not rebuild the map every frame.
		if (!painted && plan.Enabled && !found->Shadows.Contents.Matches(plan.Signature, Live.Command) &&
			found->Shadows.Held &&
			HoldsCloudShadowLighting(
				found->Shadows.HeldSun, found->Shadows.HeldDensity, sun, effectiveDensity
			)) {
			auto held = weatherPlan(found->Shadows.HeldSun, found->Shadows.HeldDensity);
			if (held.Enabled && found->Shadows.Contents.Matches(held.Signature, Live.Command)) plan = held;
		}
		if (!plan.Enabled) {
			found->Shadows.Forget();
			return true;
		}
		if (!description || description->Kind != graph::ResourceKind::Storage ||
			description->Format != graph::ResourceFormat::RGBA16F) {
			found->Shadows.Forget();
			Count(RenderCounter::WeatherShadowResourceRefusals, 1);
			return true;
		}
		const auto retainCompatible = [&] {
			const auto retained = State->FindGraphTarget(
				*Prepared.Pipeline, description->Name, graph::NodeScope::World, Input.World
			);
			if (retained.IsValid() && retained.Texture == found->Shadows.Texture &&
				retained.Width == plan.Resolution && retained.Height == plan.Resolution * plan.Cascades &&
				found->Shadows.Contents.Matches(plan.Signature, Live.Command)) {
				StageHistoryWrites(context, Live.Command);
				return true;
			}
			found->Shadows.Forget();
			return true;
		};
		const auto retained = State->FindGraphTarget(
			*Prepared.Pipeline, description->Name, graph::NodeScope::World, Input.World
		);
		if (retained.IsValid() && found->Shadows.Texture == retained.Texture &&
			retained.Width == plan.Resolution && retained.Height == plan.Resolution * plan.Cascades &&
			found->Shadows.Contents.Matches(plan.Signature, Live.Command)) {
			Count(RenderCounter::WeatherShadowCacheHits, 1);
			found->Shadows.Deferred = false;
			StageHistoryWrites(context, Live.Command);
			return true;
		}
		// A frame that made the map stale (a weather tick, the sun moving) is
		// usually the frame that already pays for the field step and the cloud
		// integrate. A ready map of the same size is kept for that frame and
		// rebuilt the next time this world is recorded, so the two costs land on
		// different frames. Every view of the world in that frame sees the same
		// decision, and a map is never put off twice in a row.
		const bool readyAndCompatible = found->Shadows.Contents.Ready && !found->Shadows.Contents.Pending &&
										retained.IsValid() && found->Shadows.Texture == retained.Texture &&
										retained.Width == plan.Resolution &&
										retained.Height == plan.Resolution * plan.Cascades;
		const bool deferringThisFrame =
			found->Shadows.Deferred && found->Shadows.DeferredFrame == State->FrameCounter;
		if (readyAndCompatible && shown.MayBeStale && (deferringThisFrame || !found->Shadows.Deferred)) {
			found->Shadows.Deferred = true;
			found->Shadows.DeferredFrame = State->FrameCounter;
			Count(RenderCounter::WeatherShadowStaggered, 1);
			StageHistoryWrites(context, Live.Command);
			return true;
		}
		found->Shadows.Deferred = false;
		auto *cells = painted ? nullptr : GraphBuffer(context.Reads[0], context, false);
		auto *pages = painted ? nullptr : GraphBuffer(context.Reads[1], context, false);
		if (!painted && (!cells || !pages || cells != found->Cells || pages != found->Pages)) {
			Count(RenderCounter::WeatherShadowMissingFields, 1);
			return retainCompatible();
		}
		SDL_GPUComputePipeline *&pipeline =
			painted ? State->DomeCloudShadowCompute : State->WeatherShadowCompute;
		if (!pipeline)
			pipeline = painted ? State->LoadComputePipeline("environment-cloud-shadow.comp", 0, 0, 1, 0, 8, 8)
							   : State->LoadComputePipeline("weather-shadow.comp", 0, 3, 1, 0, 8, 8);
		if (!pipeline) {
			Count(RenderCounter::WeatherShadowPipelineRefusals, 1);
			return retainCompatible();
		}
		State->GraphResources.WorldNames[Input.World] = Input.Source->WorldName;
		const auto target = State->EnsureGraphTarget(
			*Prepared.Pipeline,
			context.Writes.front(),
			Input.World,
			plan.Resolution,
			plan.Resolution * plan.Cascades,
			true
		);
		if (!target.IsValid()) {
			Count(RenderCounter::WeatherShadowAllocationRefusals, 1);
			return retainCompatible();
		}
		EnterNamedPass(context.Name);
		const bool recorded = painted ? RecordDomeCloudShadows(Live.Command, pipeline, target.Texture, dome)
									  : RecordWeatherShadows(
											Live.Command,
											pipeline,
											cells,
											pages,
											target.Texture,
											plan,
											*inputs,
											controls,
											plan.Density,
											found->Clock.Buffer
										);
		if (!recorded) {
			// A refused pass may have cycled the target. Never certify that backing as the old map.
			found->Shadows.Forget();
			Count(RenderCounter::WeatherShadowRecordRefusals, 1);
			return true;
		}
		found->Shadows.Stage(plan, target.Texture, Live.Command);
		Count(RenderCounter::WeatherShadowRebuilds, 1);
		++Result.ComputeDispatches;
		StageHistoryWrites(context, Live.Command);
		return true;
	}
}
