#include "DisplayedSceneView.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Interpolation.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>

#include <algorithm>
#include <client/ActiveScenes.hpp>
#include <client/Compositor.hpp>
#include <optional>
#include <string>

namespace client {

	namespace {
		bool Before(
			const ActiveSceneDemand &left, const ActiveSceneDemand &right, engine::world::Universe &universe
		) {
			const engine::core::Name leftName = universe.NameOf(left.Request.World);
			const engine::core::Name rightName = universe.NameOf(right.Request.World);
			if (leftName != rightName) return leftName.Text() < rightName.Text();
			return left.Request.World.Index < right.Request.World.Index;
		}

		// Copies the world's rows and its active camera's layers into `scene`,
		// whose handle, name, pipeline and two packets the caller has filled in.
		// False, leaving `scene.Camera` as it was, when no camera can be drawn.
		// With a `sink`, the rows go into its storage rather than the packet's.
		bool CopyActiveCamera(
			engine::ecs::Store &store,
			const engine::core::Vector2 &extent,
			bool frozen,
			ActiveScene &scene,
			const engine::render::DrawRowSink *sink = nullptr
		) {
			const auto *active = store.Resource<engine::scene::ActiveCamera>();
			if (active == nullptr || !store.Alive(active->Entity)) return false;
			const auto *placement = store.Get<engine::scene::Transform>(active->Entity);
			const auto *lens = store.Get<engine::scene::Camera>(active->Entity);
			if (placement == nullptr || lens == nullptr) return false;

			// The rows of a frozen world are the tick's, so all beside them is too.
			std::optional<engine::scene::PictureAtTick> still;
			if (frozen) still.emplace(store);
			if (sink != nullptr)
				engine::render::CollectWorldView(store, scene.Name, *scene.Frame, *sink);
			else
				engine::render::CollectWorldView(store, scene.Name, *scene.Frame);
			scene.View.CameraFrame = placement->Frame;
			scene.View.Camera = *lens;
			// The camera layers read the world's lighting for its weather; the
			// view is fresh each collect, so it takes the packet's before binding.
			scene.View.Lighting = scene.Frame->Lighting;
			engine::render::CollectWorldCamera(store, scene.View, extent, *scene.CameraLayers, frozen);
			if (!engine::render::BindWorldView(
					*scene.Frame,
					*scene.CameraLayers,
					{.World = scene.World.Index,
					 .Name = scene.Name,
					 .Identity = store.Identity(),
					 .ContentOwner = scene.Name,
					 .ForeignContentOwners = {},
					 .Pipeline = scene.Pipeline},
					scene.View
				))
				return false;
			scene.View.CameraTemporalId = CameraTemporalId(scene.Name, store, active->Entity);
			scene.Camera = active->Entity;
			return true;
		}
	}

	std::string CameraTemporalId(
		const engine::core::Name &world, const engine::ecs::Store &store, engine::ecs::Entity camera
	) {
		const std::string path = store.GetFullName(camera);
		if (!world.IsValid() || path.empty()) return {};
		// The store incarnation distinguishes a restored row from an earlier row
		// with the same authored path. The entity generation distinguishes a new
		// binding before it can inherit the old camera's renderer history.
		std::string id = "native/" + std::string(world.Text()) + "/" + path + "/" +
						 std::to_string(store.Identity()) + "/" + std::to_string(camera.Id);
		return id.size() <= 256 ? id : std::string{};
	}

	void BindDisplayedSceneFields(const ActiveScene *scene, engine::render::View &view) {
		view.GpuParticles =
			scene == nullptr || scene->Frame == nullptr ? std::nullopt : scene->Frame->GpuParticles;
		view.Bodies = scene == nullptr || scene->Frame == nullptr
						  ? std::span<const engine::render::GpuBodyFieldView>{}
						  : scene->Frame->Bodies;
		view.Groups = scene == nullptr || scene->Frame == nullptr
						  ? std::span<const engine::render::InstanceGroupView>{}
						  : scene->Frame->Groups;
		view.BodyObstacles =
			scene == nullptr || scene->Frame == nullptr ? nullptr : &scene->Frame->BodyObstacles;
		view.Foliage = scene == nullptr || scene->Frame == nullptr
						   ? std::span<const engine::render::FoliageFieldView>{}
						   : scene->Frame->Foliage;
		view.FoliageBenders = scene == nullptr || scene->Frame == nullptr
								  ? std::span<const engine::render::FoliageBender>{}
								  : scene->Frame->FoliageBenders;
		view.Trampled = scene == nullptr || scene->Frame == nullptr ? nullptr : &scene->Frame->Trampled;
		view.Terrain = scene == nullptr || scene->Frame == nullptr || !scene->Frame->Terrain
						   ? nullptr
						   : &*scene->Frame->Terrain;
		view.Glow = scene == nullptr ? nullptr : scene->View.Glow;
		if (scene == nullptr) return;
		view.Wind = scene->View.Wind;
		// The weather's falling rain and what it wets, as the scene's camera
		// layers bound them; the particles are borrowed from those layers,
		// which outlive the frame.
		view.WeatherParticles = scene->View.WeatherParticles;
		view.RainMillimetresPerHour = scene->View.RainMillimetresPerHour;
		view.RainDirection = scene->View.RainDirection;
		view.RainExposureExtentMetres = scene->View.RainExposureExtentMetres;
		view.RainSeconds = scene->View.RainSeconds;
	}

	size_t ActiveSceneCollector::Collect(
		engine::world::Universe &universe,
		std::span<const ActiveSceneDemand> requests,
		const engine::core::Vector2 &extent,
		bool frozen,
		Compositor *views
	) {
		Demands.assign(requests.begin(), requests.end());
		Submitted.clear();
		// Keep presentation-owned snapshots across collects. The world packet
		// refreshes itself against the store identity and simulation tick.
		auto previous = std::move(Collected);
		Collected.clear();
		std::sort(Demands.begin(), Demands.end(), [&](const auto &left, const auto &right) {
			return Before(left, right, universe);
		});
		Demands.erase(
			std::unique(
				Demands.begin(),
				Demands.end(),
				[](const auto &left, const auto &right) { return left.Request.World == right.Request.World; }
			),
			Demands.end()
		);

		Collected.resize(Demands.size());
		for (size_t index = 0; index < Demands.size(); index++) {
			ActiveScene &scene = Collected[index];
			scene.World = Demands[index].Request.World;
			scene.Name = universe.NameOf(scene.World);
			scene.Pipeline = Demands[index].Pipeline;
			auto old = std::find_if(previous.begin(), previous.end(), [&](const auto &item) {
				return item.World == scene.World && item.Name == scene.Name;
			});
			if (old != previous.end()) {
				scene.Frame = std::move(old->Frame);
				scene.CameraLayers = std::move(old->CameraLayers);
			}
			if (!scene.Frame) scene.Frame = std::make_unique<engine::render::WorldViewFrame>();
			if (!scene.CameraLayers)
				scene.CameraLayers = std::make_unique<engine::render::WorldCameraFrame>();
		}
		std::vector<engine::world::Presentation> presentations;
		presentations.reserve(Demands.size());
		for (const ActiveSceneDemand &demand : Demands)
			presentations.push_back(demand.Request);
		const auto collect = [&](engine::world::WorldId world, engine::ecs::Store &store) {
			auto found = std::find_if(Collected.begin(), Collected.end(), [world](const auto &scene) {
				return scene.World == world;
			});
			if (found == Collected.end() || !found->Name.IsValid()) return;
			ActiveScene &scene = *found;
			if (views == nullptr || views->WorldOf(world) != scene.Name) {
				(void)CopyActiveCamera(store, extent, frozen, scene);
				return;
			}
			// One copy of the rows, into the channel slot, instead of one into
			// the packet and a second when the caller publishes the packet. At
			// 100,000 rows each copy cost about 3.3 ms.
			bool opened = false, held = false;
			const engine::render::DrawRowSink sink{
				.Open =
					[&](size_t rows, size_t joints) {
						const auto slot = views->OpenRows(world, rows, joints);
						opened = !slot.empty();
						return slot;
					},
				.SourceWorld = scene.Name,
				// Rows at rest are published again where they are: a frame in which only the
				// camera moves copies none, and the renderer keeps what it made of them.
				.Held =
					[&](uint64_t revision, size_t rows, size_t joints) {
						const auto last = views->HeldRows(world, revision, rows, joints);
						held = !last.empty();
						return last;
					},
				.Missed = [&] { return views->MissedRows(world); },
			};
			const bool copied = CopyActiveCamera(store, extent, frozen, scene, &sink);
			if (!copied || !(opened || held) || scene.Frame->Rows.data() == scene.Frame->Instances.data())
				return;
			const auto alpha = std::find_if(Demands.begin(), Demands.end(), [world](const auto &demand) {
				return demand.Request.World == world;
			});
			const float drawnAt = alpha != Demands.end() ? alpha->Request.Alpha : 0.0f;
			if (held) {
				scene.Published = views->RepeatRows(
					world, scene.View.CameraFrame, scene.View.Camera, scene.Frame->Tick, drawnAt
				);
				return;
			}
			scene.Published = views->CloseRows(
				world,
				scene.View.CameraFrame,
				scene.View.Camera,
				scene.Frame->Tick,
				drawnAt,
				scene.Frame->Joints,
				scene.Frame->InstanceRevision,
				&scene.Frame->Written
			);
		};
		if (frozen) {
			for (const ActiveScene &scene : Collected)
				(void)universe.Enter(scene.World, [&](engine::ecs::Store &store) {
					// No PreRender has run since the last step, so the retained
					// draw list may still hold an earlier tick.
					engine::render::CollectInstances(store, engine::render::DrawCollectionTime::CurrentTick);
					collect(scene.World, store);
				});
		} else {
			(void)universe.PresentMany(presentations, collect);
		}
		std::erase_if(Collected, [](const auto &scene) { return scene.Camera == engine::ecs::NULL_ENTITY; });

		Submitted.reserve(Collected.size());
		for (const auto &scene : Collected)
			Submitted.push_back(scene.View);
		return Submitted.size();
	}

	const ActiveScene *ActiveSceneCollector::CollectSeparate(
		engine::ecs::Store &store,
		engine::world::WorldId world,
		const engine::core::Name &name,
		const engine::core::Name &pipeline,
		const engine::core::Vector2 &extent
	) {
		if (!name.IsValid()) return nullptr;
		Separate.World = world;
		Separate.Name = name;
		Separate.Pipeline = pipeline;
		Separate.View = {};
		if (!Separate.Frame) Separate.Frame = std::make_unique<engine::render::WorldViewFrame>();
		if (!Separate.CameraLayers)
			Separate.CameraLayers = std::make_unique<engine::render::WorldCameraFrame>();
		return CopyActiveCamera(store, extent, false, Separate) ? &Separate : nullptr;
	}

	engine::render::FrameResult ActiveSceneCollector::SubmitBatch(
		engine::world::WorldId displayedWorld,
		const engine::render::View &displayedView,
		std::span<const engine::render::View> captureViews,
		uint32_t width,
		uint32_t height,
		bool offscreenDisplayed,
		std::span<const engine::render::WorldContentOwner> foreignContentOwners,
		const std::function<bool(std::span<engine::render::View>)> &prepareCaptures,
		const std::function<engine::render::FrameResult(std::span<engine::render::View>)> &submit
	) {
		BatchTargets.clear();
		BatchViews.clear();
		// Views hold pointers into BatchTargets, so it must never reallocate.
		BatchTargets.reserve(
			captureViews.size() + Collected.size() + (offscreenDisplayed ? 1 : 0) + (ScreenshotTarget ? 1 : 0)
		);
		BatchViews.reserve(captureViews.size() + Collected.size() + 2);
		ScreenshotViewSlot = 0;
		for (const engine::render::View &capture : captureViews) {
			BatchTargets.push_back({std::max(width, 1u), std::max(height, 1u)});
			engine::render::View view = capture;
			view.Target = &BatchTargets.back();
			view.Slot = BatchViews.size() + 1;
			view.ForeignContentOwners = foreignContentOwners;
			BatchViews.push_back(view);
		}
		if (prepareCaptures && !prepareCaptures(std::span(BatchViews).first(captureViews.size()))) return {};
		for (const ActiveScene &scene : Collected) {
			if (scene.World == displayedWorld) continue;
			BatchTargets.push_back({std::max(width, 1u), std::max(height, 1u)});
			engine::render::View view = scene.View;
			view.Target = &BatchTargets.back();
			view.Slot = BatchViews.size() + 1;
			view.ForeignContentOwners = foreignContentOwners;
			BatchViews.push_back(view);
		}
		if (ScreenshotTarget) {
			BatchTargets.push_back(*ScreenshotTarget);
			ScreenshotTarget.reset();
			engine::render::View view = displayedView;
			view.Target = &BatchTargets.back();
			view.Slot = BatchViews.size() + 1;
			view.ForeignContentOwners = foreignContentOwners;
			view.ScreenInterface = true;
			// A fresh slot has nothing retained to reuse.
			view.Damage = engine::render::PresentationDamage{
				.Scene = true,
				.GameInterface = true,
				.HostInterface = true,
				.Viewport = true,
				.Overlay = true,
				.Objects = true,
				.Particles = true,
				.Environment = true,
				.Portals = true,
			};
			ScreenshotViewSlot = view.Slot;
			BatchViews.push_back(view);
		}
		engine::render::View finalView = displayedView;
		if (offscreenDisplayed) {
			BatchTargets.push_back({std::max(width, 1u), std::max(height, 1u)});
			finalView.Target = &BatchTargets.back();
		}
		BatchViews.push_back(finalView);
		if (!submit) return {};
		return submit(BatchViews);
	}
}
