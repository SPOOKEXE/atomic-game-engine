#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "capture/RowChangeSight.hpp"
#include "capture/SceneRowWatch.hpp"
#include "nodes/SunCasters.hpp"
#include "portal/SurfaceCapturePlan.hpp"
#include "upscale/TemporalViews.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/graph/Frustum.hpp>
#include <engine/graph/Shadow.hpp>
#include <engine/render/interface/FrameOverlayHook.hpp>
#include <engine/render/presentation/PictureRest.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/render/water/Water.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>

#include <glm/ext/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace engine::render {
	namespace {
		using Impl = RendererAccess::Impl;

		// Whether a frame has one of these nodes and draws it.
		bool HasNode(const InstalledPipeline *pipeline, std::span<const core::Name> kinds) {
			if (pipeline == nullptr) return false;
			for (uint32_t value = 1; value <= pipeline->Graph.Count(); ++value)
				if (const graph::Node *const node = pipeline->Graph.Find(graph::NodeId{value});
					node != nullptr && node->Enabled && std::ranges::find(kinds, node->Kind) != kinds.end())
					return true;
			return false;
		}

		// Whether a picture shows more than what stands in front of its camera.
		bool SeesAside(const Impl &state, const View &view) {
			static const std::array traced{
				core::Name("ray-trace"), core::Name("path-trace"), core::Name("reference-trace")
			};
			return !view.Surfaces.empty() || view.Lighting.WormholeCount != 0 || !view.Highlights.empty() ||
				   !view.ObjectLabels.empty() || HasNode(state.PipelineFor(view.Pipeline), traced);
		}

		// Who looks, with room for the part of a pixel that a picture may be moved by.
		InterfaceSight SightOf(const View &view) {
			constexpr float PIXELS_ASIDE = 2.0f;
			const float width = float(view.Target->Width), height = float(view.Target->Height);
			const glm::vec3 room{
				1.0f / (1.0f + 2.0f * PIXELS_ASIDE / width),
				1.0f / (1.0f + 2.0f * PIXELS_ASIDE / height),
				1.0f
			};
			return {
				glm::scale(glm::mat4(1.0f), room) *
					scene::ResolveCamera(view.CameraFrame, view.Camera, width / height).ViewProjection,
				view.CameraFrame,
				view.Target->Height
			};
		}

		// Whether particles may show in a picture. Where they are is known from the frame before.
		bool ParticlesShow(const Impl &state, const View &view, const graph::Frustum *sight) {
			if (view.GpuParticles || !view.WeatherParticles.empty()) return true;
			if (view.Particles.empty()) return false;
			const auto *const world = state.ActiveParticleWorld;
			// As `PrepareParticles` looks it up.
			const bool own = !view.ParticleWorldName.IsValid();
			const uint64_t id = own ? view.World : view.ParticleWorld;
			const core::Name name = own ? view.WorldName : view.ParticleWorldName;
			// Older than that nobody draws them beside this picture, and then nobody looks.
			constexpr uint64_t FRAMES_BEHIND = 8;
			// What casts a shadow shows aside of where it is.
			return sight == nullptr || world == nullptr || world->Id != id || world->Name != name ||
				   world->PreparedFrame + FRAMES_BEHIND < state.FrameCounter ||
				   state.HasMeshParticles(true) || state.ParticlesInSight({sight, 1});
		}

		// What moves without a word to the host, but for the ribbons and the rows.
		bool Streams(const Renderer &renderer, const View &view) {
			return !view.Bodies.empty() || !view.MeshDeformers.empty() ||
				   renderer.HasPendingWeatherWork(view.World) ||
				   WaterMoving(renderer, view.WorldName, view.Slot) ||
				   (view.Lighting.Stars.Enabled && view.Lighting.Stars.Twinkle > 0.0f) ||
				   (view.Lighting.Aurora.Enabled && view.Lighting.Aurora.Speed > 0.0f) ||
				   view.Lighting.ShaderLensCount != 0;
		}

		bool ShaderMoves(const Impl &state, core::Name shader, core::Name owner) {
			return shader.IsValid() && !state.StillShaders.contains(Impl::ShaderVariantKey(shader, owner));
		}

		// Whether a row looks otherwise at every time.
		bool RowMoves(const Impl &state, const View &view, const scene::DrawInstance &row) {
			return row.Effect != scene::SurfaceEffect::None ||
				   ShaderMoves(state, row.Shader, state.ShaderOwnerOf(view, row.SourceWorld));
		}

		// Whether a pass, a node or a group of the picture reads the clock.
		bool DrawnByClock(const Impl &state, const View &view) {
			// The nodes a frame runs a program of its author in.
			static const std::array authored{core::Name("raster"), core::Name("dispatch")};
			const size_t passes = std::min(view.Lighting.PassCount, view.Lighting.Passes.size());
			const core::Name owner = state.ShaderOwnerOf(view, view.ImageGraphWorldName);
			return HasNode(state.PipelineFor(view.Pipeline), authored) ||
				   std::ranges::any_of(
					   std::span(view.Lighting.Passes).first(passes),
					   [&](const scene::ResolvedPass &pass) { return ShaderMoves(state, pass.Shader, owner); }
				   ) ||
				   std::ranges::any_of(view.Groups, [&](const InstanceGroupView &group) {
					   return std::ranges::any_of(group.Meshes, [&](const InstanceMeshView &mesh) {
						   return RowMoves(state, view, mesh.Look);
					   });
				   });
		}

		// How often the pictures of these marks were drawn. It never goes back.
		uint64_t PicturesDrawn(const Impl &state, uint64_t marks) {
			uint64_t drawn = 0;
			for (; marks != 0; marks &= marks - 1)
				drawn += state.CameraPictureEpochs[std::countr_zero(marks)];
			return drawn;
		}

		// How many pictures of an unchanged scene a pipeline goes on getting better for.
		uint32_t PicturesToSettle(const InstalledPipeline *pipeline) {
			if (pipeline == nullptr) return PictureRest::SETTLE;
			const UpscalePlan &plan = pipeline->Upscale;
			return std::max(
				{PictureRest::SETTLE, plan.Settle, plan.Temporal ? 2 * JitterPhases(plan.Scale) : 0}
			);
		}
	}

	struct PictureRest::Sight {
		struct Lamp {
			core::Vector3 Position;
			float Range = 0.0f;
		};
		CaptureSight Eye;
		// Those of its lamps that throw shadows.
		std::vector<Lamp> Lamps;
		// Unset without shadows of the sun.
		std::optional<RowChangeSight::SunFall> Sun;
		// Whether any change may show, wherever it is: in a mirror, by traced light.
		bool Aside = false;
	};

	struct PictureRows::State {
		SceneRowWatch Watch;
		RowChangeSight Changes;
		// What holds all the rows, which the maps of the sun are fitted to. Unset while unknown.
		std::optional<core::AABB> Bounds;
		// The rows that move by themselves, and the resources those were looked up with.
		std::vector<uint32_t> Moving;
		std::optional<uint64_t> MovingOf;

		// Whether the box around all the rows is another one now.
		bool BoundsMoved(std::span<const scene::DrawInstance> rows, const SceneRowWatch::Changes &changes) {
			if (!changes.Told) {
				Bounds.reset();
				return true;
			}
			// One that reached to the end of the box may be what made it as large.
			const auto within = [&](const scene::DrawInstance &row) {
				const core::AABB was = graph::BoundsOf(row);
				const core::Vector3 &low = Bounds->Minimum, &high = Bounds->Maximum;
				return was.Minimum.X > low.X && was.Minimum.Y > low.Y && was.Minimum.Z > low.Z &&
					   was.Maximum.X < high.X && was.Maximum.Y < high.Y && was.Maximum.Z < high.Z;
			};
			const auto fits = [&](uint32_t index) {
				const core::AABB is = graph::BoundsOf(rows[index]);
				return Bounds->Contains(is.Minimum) && Bounds->Contains(is.Maximum);
			};
			if (Bounds && std::ranges::all_of(changes.Gone, within) &&
				std::ranges::all_of(changes.Came, fits))
				return false;
			ENGINE_DELTA("render.pictures.rows.bound");
			const core::AABB now = graph::BoundsOfAll(rows);
			const std::optional<core::AABB> before = std::exchange(Bounds, now);
			return !before || before->Minimum != now.Minimum || before->Maximum != now.Maximum;
		}
	};

	PictureRows::PictureRows() : Held(std::make_unique<State>()) {}
	PictureRows::~PictureRows() = default;

	void
	PictureRows::Follow(const Renderer &renderer, const View &view, std::span<PictureRest *const> pictures) {
		ENGINE_PROFILE_CAT("follow picture rows", core::ProfileCategory::Render);
		const auto &held = RendererAccess::State(renderer);
		if (held == nullptr) return;
		const Impl &state = *held;
		std::optional<RowChangeSight::SunFall> sun;
		bool any = false;
		for (const PictureRest *const picture : pictures) {
			// Before its first picture, or drawn every time anyway.
			if (picture->Signature == 0 || picture->Last == nullptr) continue;
			any = true;
			const auto &fall = picture->Last->Sun;
			if (!fall) continue;
			if (!sun) {
				sun = fall;
				continue;
			}
			sun->Margin = std::max(sun->Margin, fall->Margin);
			sun->Reach = std::max(sun->Reach, fall->Reach);
			if (sun->Ground && fall->Ground)
				sun->Ground = sun->Ground->Union(*fall->Ground);
			else
				sun->Ground.reset();
		}
		if (!any) {
			// Whoever is drawn now has to know that this list was not looked at.
			Held->Watch.Forget();
			return;
		}
		const std::span<const scene::DrawInstance> rows = view.Instances;
		const SceneRowWatch::Changes &changes =
			Held->Watch.Observe(rows, view.InstanceRevision, true, view.Written);
		const bool refitted = Held->BoundsMoved(rows, changes);
		// The programs come with the other resources.
		const uint64_t resources = state.ResourceEpoch - state.CameraPictureEpoch;
		if (!changes.Known || !changes.PlacedOnly || Held->MovingOf != resources) {
			ENGINE_DELTA("render.pictures.moving.list");
			Held->Moving.clear();
			for (size_t index = 0; index < rows.size(); ++index)
				if (RowMoves(state, view, rows[index])) Held->Moving.push_back(uint32_t(index));
			Held->MovingOf = resources;
		}
		Held->Changes.Follow(
			{.Rows = rows,
			 .Joints = view.JointFrames,
			 .Changes = changes,
			 .Revised = view.InstanceRevision != 0,
			 .Sun = sun,
			 .Everywhere = false,
			 .Moving = Held->Moving}
		);
		if (Held->Changes.Empty()) return;
		const RowChangeSight &moved = Held->Changes;
		for (PictureRest *const picture : pictures) {
			if (picture->Stale || picture->Last == nullptr) continue;
			const PictureRest::Sight &last = *picture->Last;
			picture->Stale = last.Aside || (last.Sun && (refitted || last.Sun->Way != sun->Way)) ||
							 moved.ShowsIn(last.Eye) ||
							 std::ranges::any_of(last.Lamps, [&](const PictureRest::Sight::Lamp &lamp) {
								 return moved.ShadesIn(lamp.Position, lamp.Range);
							 });
		}
	}

	bool PictureRest::Keeps(const Renderer &renderer, const View &view, FrameOverlayHook *spatial) {
		ENGINE_PROFILE_CAT("picture rest", core::ProfileCategory::Render);
		const auto &held = RendererAccess::State(renderer);
		if (held == nullptr || view.Target == nullptr || view.Target->Width == 0 || view.Target->Height == 0)
			return false;
		const Impl &state = *held;
		const auto changed = [&] {
			Signature = 0;
			return false;
		};
		const bool aside = SeesAside(state, view);
		const InterfaceSight eye = SightOf(view);
		const graph::Frustum frustum = graph::Frustum::FromViewProjection(eye.ViewProjection);
		const std::span<const graph::Frustum> sights(&frustum, aside ? 0 : 1);
		if (Streams(renderer, view) || ParticlesShow(state, view, aside ? nullptr : &frustum))
			return changed();
		const std::optional<uint64_t> interface =
			spatial == nullptr ? 0 : spatial->WorldContent(aside ? nullptr : &eye);
		if (!interface) return changed();
		std::optional<uint64_t> ribbons = 0;
		if (!view.RibbonRuns.empty()) {
			if (!aside)
				ribbons = SeenRibbonsSignature(view, sights);
			else if (RibbonsFollowClock(view))
				ribbons.reset();
		}
		if (!ribbons) return changed();

		const InstalledPipeline *const pipeline = state.PipelineFor(view.Pipeline);
		// What came and went on the device. The pictures of cameras are asked about on their own,
		// or else the cameras of a world would wake one another for ever.
		const uint64_t resources = state.ResourceEpoch - state.CameraPictureEpoch;
		// The rows come by `PictureRows`, and what of the rest is not in sight does not count.
		std::optional<View> seen;
		if (!aside && (!view.Particles.empty() || !view.RibbonRuns.empty())) {
			seen = view;
			seen->Particles = {};
			seen->RibbonVertices = {};
			seen->RibbonRuns = {};
			seen->RibbonFaces = nullptr;
		}
		uint64_t signature = ScenePresentationSignature(
			seen ? *seen : view,
			{.Lighting = view.Lighting,
			 .Animation = renderer.DrawnAnimationSignature(state.AnimationSeconds),
			 .Resources = resources,
			 .SurfaceBounces = state.SurfaceBounces,
			 .SurfaceLimit = state.SurfaceLimit,
			 .PostProcess = {},
			 .Untextured = state.UntexturedMode,
			 .Wireframe = state.WireframeMode,
			 .BesideRows = true}
		);
		for (const uint64_t word :
			 {*interface,
			  *ribbons,
			  uint64_t(view.Target->Width) << 32 | view.Target->Height,
			  uint64_t(view.UpscaledLines) << 1 | uint64_t(view.TransparentBackground),
			  pipeline == nullptr ? 0 : uint64_t(pipeline->Revision)})
			signature = scene::MixSignature(signature, word);
		signature = scene::NonzeroSignature(signature);
		const bool stale = std::exchange(Stale, false);
		if (std::exchange(Signature, signature) != signature || stale) {
			Settle = PicturesToSettle(pipeline);
			if (!view.Surfaces.empty()) Settle = std::max(Settle, SETTLE_MIRRORS);
			// A mirror may still hold a picture of a screen from before.
			if (view.Surfaces.empty()) Shown = 0;
			return false;
		}
		if (std::exchange(ClockKey, signature) != signature) Clocked = DrawnByClock(state, view);
		if (Clocked) return false;
		if (Settle > 0) {
			--Settle;
			return false;
		}
		if (state.SunPicks != nullptr && state.SunPicks->Owes(view.Slot)) return false;
		return Pictures == PicturesDrawn(state, Shown);
	}

	void PictureRest::Begin(Renderer &renderer) {
		if (auto &state = RendererAccess::State(renderer); state != nullptr)
			(void)state->Textures.TakeWatchedReads();
	}

	void PictureRest::End(Renderer &renderer, const View &view, FrameOverlayHook *spatial) {
		auto &state = RendererAccess::State(renderer);
		if (state == nullptr) return;
		// What is found stays until the scene is another one: a mirror that was not drawn
		// anew this time looked nothing up.
		Shown |= state->Textures.TakeWatchedReads();
		if (view.Target == nullptr || view.Target->Width == 0 || view.Target->Height == 0) {
			Last.reset();
			return;
		}
		auto last = std::make_shared<Sight>();
		const InterfaceSight eye = SightOf(view);
		last->Eye = CaptureSight::Of(eye.ViewProjection, view.Target->Width, view.Target->Height);
		for (const SceneLight &light : view.Lights)
			if (light.Shadows) last->Lamps.push_back({light.Position, light.Range});
		const auto &slot = state->SlotAt(view.Slot);
		last->Sun = slot.SunFall;
		// The first thing to cast a shadow brings the maps along.
		last->Aside = SeesAside(*state, view) || (slot.SunShadows && !slot.SunFall);
		if (spatial != nullptr) Shown |= spatial->CameraPictures(SeesAside(*state, view) ? nullptr : &eye);
		Last = std::move(last);
		Pictures = PicturesDrawn(*state, Shown);
	}
}
