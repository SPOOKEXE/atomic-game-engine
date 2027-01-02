#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/capture/SceneTextures.hpp>
#include <engine/render/interface/Overlay.hpp>
#include <engine/render/presentation/RenderCameras.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/CameraGround.hpp>
#include <engine/scene/cameras/RenderCameras.hpp>

#include <algorithm>
#include <cmath>

namespace engine::render {
	namespace {
		// A camera that sets no limit still has to fit a texture every device takes.
		constexpr uint32_t MAX_EDGE = 4096;

		struct Due {
			size_t Index = 0;
			double Last = 0.0;
		};

		// The displayed view as another camera sees it: the world's layers stay,
		// and everything that belongs to the displayed eye goes.
		View CameraView(const View &displayed) {
			View view = displayed;
			view.VisibilityFrame.reset();
			view.Projection.reset();
			view.EyeImage = 0;
			view.EyeTransparentImages = {};
			view.EyeSpatialOverlayImage = 0;
			view.EyeImageKey = {};
			view.EyeRig = 0;
			view.EyePlayer.reset();
			view.EyeHiddenRows = {};
			view.SnapshotId.clear();
			view.CaptureGroup = 0;
			view.SpatialStoreIdentity = 0;
			view.SpatialSnapshotSequence = 0;
			view.CaptureSpatialDepth = false;
			view.SnapshotLayersKnown = false;
			view.SurfaceBudget.reset();
			view.WormholeFaces = {};
			view.DoorwayImage = 0;
			view.DoorwayPlane = {};
			view.EdgeFade = {};
			view.Highlights = {};
			view.HighlightSources = {};
			view.Adornments = nullptr;
			view.LightProbeOrbs = {};
			view.ReflectionProbeOrbs = {};
			view.Grid = {};
			view.LensPrograms = 0;
			view.Damage = View{}.Damage;
			// The world's particles advance once, in the displayed frame.
			view.ParticleDelta = 0.0f;
			return view;
		}
	}

	namespace {
		// What the renderer drew last, as a script reads it from the camera.
		scene::CameraGround GroundShown(const Renderer &renderer) {
			const GroundResidency drawn = renderer.DrawnGround();
			scene::CameraGround shown;
			shown.Chunks = int32_t(drawn.Chunks);
			shown.Waiting = int32_t(drawn.ChunksWaiting);
			shown.Whole = drawn.Settled;
			shown.FineWithin = drawn.FineWithin;
			return shown;
		}
	}

	SceneTarget RenderCameraTarget(const scene::Camera &lens, const core::Vector2 &displayed) {
		const bool sized = lens.ImageWidth > 0 && lens.ImageHeight > 0;
		const double width = sized ? double(lens.ImageWidth) : std::max(1.0, double(displayed.X));
		const double height = sized ? double(lens.ImageHeight) : std::max(1.0, double(displayed.Y));
		const double widest = lens.MaxImageWidth == 0 ? MAX_EDGE : std::min(lens.MaxImageWidth, MAX_EDGE);
		const double tallest = lens.MaxImageHeight == 0 ? MAX_EDGE : std::min(lens.MaxImageHeight, MAX_EDGE);
		const double scale = std::min({1.0, widest / width, tallest / height});
		return {
			static_cast<uint32_t>(std::max(1.0, std::round(width * scale))),
			static_cast<uint32_t>(std::max(1.0, std::round(height * scale)))
		};
	}

	void RenderCameras::Release(Renderer &renderer, const Entry &entry) const {
		for (const core::Name owner : Owners)
			(void)renderer.DropTexture(entry.Content, owner);
	}

	void RenderCameras::Clear(Renderer &renderer) {
		for (const Entry &entry : Entries)
			Release(renderer, entry);
		Entries.clear();
	}

	size_t RenderCameras::Render(Renderer &renderer, ecs::Store &store, const RenderCameraFrame &frame) {
		// The view drawn last is still the displayed one of the frame before.
		if (const auto *active = store.Resource<scene::ActiveCamera>())
			scene::NoteCameraGround(store, active->Entity, GroundShown(renderer));
		if (frame.Owners.empty()) return 0;
		const bool moved = World != store.Identity() || !std::ranges::equal(Owners, frame.Owners);
		if (moved) {
			Clear(renderer);
			World = store.Identity();
			Owners.assign(frame.Owners.begin(), frame.Owners.end());
			WarnedFull = false;
		}
		if (Entries.empty() && store.CountMatching<scene::RenderCamera>() == 0) return 0;

		ENGINE_PROFILE_CAT("render cameras", core::ProfileCategory::Render);
		for (Entry &entry : Entries)
			entry.Seen = false;
		store.Query<const scene::RenderCamera, const scene::Camera, const scene::Transform>()
			.Without<scene::OutsideWorld>()
			.Each([&](ecs::Entity instance,
					  const scene::RenderCamera &,
					  const scene::Camera &,
					  const scene::Transform &) {
				const auto held =
					std::ranges::find(Entries, instance.Id, [](const Entry &e) { return e.Instance.Id; });
				if (held != Entries.end()) {
					held->Seen = true;
					return;
				}
				if (Entries.size() >= MAX_RENDER_CAMERAS) {
					if (!WarnedFull)
						ENGINE_WARN(
							"more than {} RenderCameras in one world; the rest draw nothing",
							MAX_RENDER_CAMERAS
						);
					WarnedFull = true;
					return;
				}
				Entry entry;
				entry.Instance = instance;
				entry.Content = scene::RenderCameraContentName(store, instance);
				entry.Slot = FirstSlot;
				while (std::ranges::any_of(Entries, [&](const Entry &e) { return e.Slot == entry.Slot; }))
					++entry.Slot;
				entry.Seen = true;
				// A picture not drawn yet shows the plain default, not the checker
				// that marks missing content.
				for (const core::Name owner : Owners)
					renderer.ExpectTexture(entry.Content, owner);
				Entries.push_back(entry);
			});
		std::erase_if(Entries, [&](const Entry &entry) {
			if (entry.Seen) return false;
			Release(renderer, entry);
			return true;
		});

		std::vector<Due> due;
		for (size_t index = 0; index < Entries.size(); ++index) {
			Entry &entry = Entries[index];
			const auto &camera = *store.Get<scene::RenderCamera>(entry.Instance);
			// A host clock that went back would otherwise hold the camera still.
			const double period = camera.FPS > 0.0f ? 1.0 / double(camera.FPS) : 0.0;
			if (entry.Next > frame.Seconds + period) entry.Next = frame.Seconds;
			const bool timed = camera.AutoRender && (!entry.Drawn || frame.Seconds >= entry.Next);
			if (timed || entry.Requests != camera.Requests)
				due.push_back({index, entry.Drawn ? entry.Last : -1.0});
		}
		std::ranges::stable_sort(due, {}, &Due::Last);
		if (due.empty()) return 0;

		if (Scene == nullptr) Scene = std::make_unique<WorldCameraFrame>();
		WorldViewInterface spatial(frame.Spatial, nullptr);
		OverlayImage nothing;
		View base = CameraView(frame.Displayed);
		const graph::RecursionSettings allowed =
			renderer.RecursionOf(base.Pipeline)[static_cast<size_t>(graph::RecursionSource::Camera)];
		if (const core::Name inner = renderer.InnerPipeline(base.Pipeline, graph::RecursionSource::Camera);
			inner.IsValid())
			base.Pipeline = inner;
		{
			std::vector<PictureRest *> pictures;
			for (Entry &entry : Entries)
				pictures.push_back(&entry.Rest);
			Rows.Follow(renderer, base, pictures);
		}
		size_t drawn = 0;
		size_t kept = 0;
		uint64_t pixels = 0;
		for (const Due &item : due) {
			if (drawn == MAX_RENDER_CAMERA_DRAWS) break;
			Entry &entry = Entries[item.Index];
			const auto camera = *store.Get<scene::RenderCamera>(entry.Instance);
			const auto &lens = *store.Get<scene::Camera>(entry.Instance);
			SceneTarget target = RenderCameraTarget(lens, frame.Extent);
			target.Width = std::max(1u, uint32_t(std::round(float(target.Width) * allowed.Scale)));
			target.Height = std::max(1u, uint32_t(std::round(float(target.Height) * allowed.Scale)));
			View view = base;
			view.CameraFrame = store.Get<scene::Transform>(entry.Instance)->Frame;
			view.Camera = lens;
			view.Target = &target;
			view.Slot = entry.Slot;
			view.CameraTemporalId = std::string(entry.Content.Text());
			view.CameraTemporalSequence = entry.Sequence + 1;
			view.CameraCut = !entry.Drawn;
			view.TransparentBackground = camera.TransparentBackground;
			view.Lighting = frame.Lighting;
			view.OverrideLighting = true;
			scene::ResolveCameraPasses(store, entry.Instance, view.Lighting);
			CollectWorldCameraScene(store, view, {float(target.Width), float(target.Height)}, *Scene);
			BindWorldCameraScene(*Scene, store.Time().Elapsed, view);

			// Kept on the rate's own beat, unless a frame was missed by a whole period.
			const auto pass = [&] {
				const double period = camera.FPS > 0.0f ? 1.0 / double(camera.FPS) : 0.0;
				entry.Next = entry.Drawn && entry.Next + period > frame.Seconds ? entry.Next + period
																				: frame.Seconds + period;
				entry.Last = frame.Seconds;
			};
			// A lost device and dropped content take the picture along.
			const bool there = std::ranges::all_of(Owners, [&](core::Name owner) {
				return renderer.TextureHandle(entry.Content, owner) != nullptr;
			});
			if (!there) entry.Rest.Forget();
			// A script that asks gets a picture also of what stands still.
			if (entry.Rest.Keeps(renderer, view, frame.Spatial) && entry.Drawn &&
				entry.Requests == camera.Requests) {
				pass();
				++kept;
				continue;
			}
			// The rest wait, longest first, so a picture larger than the budget is
			// still drawn, alone in its frame.
			const uint64_t covered = uint64_t(target.Width) * target.Height;
			if (allowed.Pixels != 0 && drawn != 0 && pixels + covered > allowed.Pixels) {
				entry.Rest.Forget();
				break;
			}
			++entry.Sequence;
			entry.Rest.Begin(renderer);
			const FrameResult result = renderer.Render(
				std::span<const View>(&view, 1), nothing, frame.Spatial != nullptr ? &spatial : nullptr, false
			);
			entry.Rest.End(renderer, view, frame.Spatial);
			if (!result.Submitted) {
				entry.Rest.Forget();
				continue;
			}
			const scene::CameraGround ground = GroundShown(renderer);
			scene::NoteCameraGround(store, entry.Instance, ground);
			// Its ground comes nearer only while it is drawn.
			if (view.Terrain != nullptr && !ground.Whole) entry.Rest.Forget();
			bool published = false;
			{
				// The first of a run also makes the pipeline that copies it.
				ENGINE_PROFILE_CAT("render camera picture", core::ProfileCategory::Render);
				ENGINE_DELTA("render.cameras.publish");
				for (const core::Name owner : Owners)
					published |= PublishSceneTexture(
						renderer, entry.Slot, entry.Content, owner, !camera.TransparentBackground
					);
			}
			if (!published) {
				entry.Rest.Forget();
				continue;
			}
			pass();
			entry.Requests = camera.Requests;
			entry.Drawn = true;
			++drawn;
			pixels += covered;
		}
		core::Metrics::Count("render.camera.pictures", double(drawn));
		core::Metrics::Count("render.camera.kept", double(kept));
		core::Metrics::Count("render.camera.pixels", double(pixels));
		return drawn;
	}
}
