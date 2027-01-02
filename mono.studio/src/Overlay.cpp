// The ground grid, the origin axes, the selection outline, and picking.
//
// **Everything here is drawn into a viewport panel's imgui draw list rather
// than by the renderer**, because `mono.engine/render` has no debug-line
// facility at all and adding a primitive path at L12 for an editor's furniture
// is the wrong place for it. See `Editor::OverlaySlot` for why it is appended
// after `DriveCamera` instead of where the panel drew, and
// `studio/Projection.hpp` for the arithmetic and the two traps it exists to
// avoid.

#include "EditorState.hpp"
#include "GuiInputText.hpp"
#include "LodPreview.hpp"
#include "PlayedInput.hpp"
#include "SimulationInspection.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/core/math/Raycast.hpp>
#include <engine/core/math/Segments.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Values.hpp>
#include <engine/gui/Compile.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/ImageLoads.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/gui/SemanticSnapshotCodec.hpp>
#include <engine/gui/Services.hpp>
#include <engine/gui/Typing.hpp>
#include <engine/gui/Video.hpp>
#include <engine/gui/WorldLocalization.hpp>
#include <engine/imagegraph/Reference.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/View.hpp>
#include <engine/render/interface/AdornmentGeometry.hpp>
#include <engine/render/interface/SpatialCanvas.hpp>
#include <engine/render/interface/ViewportFrames.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/SurfaceMasks.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/RenderCameras.hpp>
#include <engine/scene/cameras/ViewportRay.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/scene/lod/LevelOfDetail.hpp>
#include <engine/scene/streaming/StreamingRegions.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/spatial/Query.hpp>
#include <engine/ui/Theme.hpp>

#include <SDL3/SDL_video.h>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <client/GuiInput.hpp>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <imgui.h>
#include <limits>
#include <optional>
#include <string>
#include <studio/Editor.hpp>
#include <studio/PlayLink.hpp>
#include <studio/TeamCreate.hpp>
#include <studio/Viewports.hpp>
#include <vector>

namespace studio {

	using engine::core::AABB;
	using engine::core::CFrame;
	using engine::core::OrientedBoxBounds;
	using engine::core::Ray;
	using engine::core::Vector3;
	using engine::ecs::Entity;
	using engine::ecs::NULL_ENTITY;
	using engine::ecs::Store;
	using engine::world::WorldId;

	namespace {
		namespace segments = engine::core::math::segments;

		// How far along the cursor's ray a plane is. Refuses a plane seen almost
		// edge-on: the crossing is far away there and swings for a pixel of
		// movement, which would spin a rotating selection.
		std::optional<float> AimAtPlane(const Ray &ray, const Vector3 &point, const Vector3 &normal) {
			return engine::core::math::raycast::Plane(
				ray, {point, normal}, std::numeric_limits<float>::infinity(), 1e-3f
			);
		}

		// Where the grid stops drawing every line and draws only the heavy ones.
		//
		// **Tripling the radius must not triple the segment count.** Every line
		// is drawn in pieces so it can fade (see `GRID_PIECES`), so the cost is
		// lines times pieces and a naive 120-cell grid is three times the work
		// for a region that is mostly faded out anyway. Past this many cells
		// only the majors continue, which is one line in five - so the far half
		// of the grid costs a fifth of what it would, and what it draws is the
		// part still readable at that distance.
		//
		// The near band keeps the old radius exactly, so nothing within 160
		// studs looks any different from before.
		constexpr int GRID_DENSE = 40;

		// Lines are drawn thinner than the axes so the axes read as different
		// things rather than as brighter grid lines.
		constexpr float GRID_THICKNESS = 1.0f;
		constexpr float AXIS_THICKNESS = 1.6f;

		// How many pieces each grid line is drawn in.
		//
		// **A line has one colour, which is why this number exists.**
		// `ImDrawList::AddLine` takes a single `ImU32`, so a line drawn whole
		// has one alpha along its entire length - and a grid of those ends at a
		// hard rectangle wherever the lines stop, whatever the alpha. Cutting
		// each line into pieces and fading each piece by its own distance is
		// what turns that rectangle into a horizon.
		//
		// Eight rather than one per cell: the fade is a smooth ramp, so the eye
		// cannot see the joins, and eighty-one lines at eight pieces is about
		// thirteen hundred segments a panel rather than thirteen thousand.
		constexpr int GRID_PIECES = 8;

		// Snaps a coordinate down to the grid, so the lines stay put in the
		// world while the camera moves rather than sliding along with it.
		float SnapDown(float value, float step) {
			return std::floor(value / step) * step;
		}

		// Whether a line at this world coordinate is one of the heavy ones.
		//
		// **From the world coordinate and never from the loop index**, which is
		// the bug this replaced. The loop runs outward from a camera-snapped
		// origin, so `index % GRID_MAJOR` marked a different set of world lines
		// every time the camera crossed a cell: the heavy lines jumped a cell
		// sideways as you flew, which reads as the whole grid sliding even
		// though every thin line was standing still.
		//
		// `std::lround` rather than a cast, because the coordinate is a
		// multiple of the configured step computed in floating point and truncating
		// `-4.0f/4.0f` that arrives as `-0.9999999` gives 0 rather than -1 -
		// which would put two heavy lines side by side at the origin.
		//
		// @param coordinate A world X or Z that a grid line sits on.
		// @return `true` when the line should be drawn heavy.
		bool IsMajorLine(float coordinate, float origin, float step, int major) {
			const long cell = std::lround((coordinate - origin) / step);
			return cell % major == 0;
		}

		// How much of its strength the grid keeps while nothing is being
		// dragged.
		//
		// **Read by `Editor::ConfigureGroundGrid` rather than by the overlay
		// below**, which draws only while a handle is held. The renderer's grid
		// is the one on screen the rest of the time and it is a plane with its
		// own depth, so it is dimmer for the reason a background should be: the
		// scene is the subject until somebody starts placing something in it.
		constexpr float GRID_IDLE = 0.45f;

		// A colour that fades with distance from the camera, so the grid has a
		// horizon instead of ending in a hard rectangle.
		//
		// Full strength, because this draws during a drag and at no other time.
		//
		// @param fade  The distance fade, from `GridFade`.
		// @param major Whether this is one of the heavy lines.
		ImU32
		GridColour(float fade, bool major, const engine::core::Color3 &colour, float alpha, float strength) {
			const float opacity = std::clamp(fade, 0.0f, 1.0f) * (major ? alpha : alpha * 0.5f) * strength;
			return ImGui::GetColorU32(ImVec4(colour.R, colour.G, colour.B, opacity));
		}

		// How visible a piece of grid is, from where its middle is.
		//
		// **Radial distance rather than distance along one axis**, which is the
		// other half of why the grid ended in a rectangle: fading a whole line
		// by how far sideways it sat meant the piece directly in front of the
		// camera and the piece a hundred and sixty metres away were drawn at the
		// same alpha.
		//
		// Squared distance compared against a squared reach, so this costs no
		// square root on a path that runs a few thousand times a frame. The
		// ramp is the square of the linear one, which falls off faster near the
		// edge and is what makes the last cells disappear rather than stop.
		//
		// @param dx    Metres from the camera along X.
		// @param dz    Metres from the camera along Z.
		// @param reach Metres at which the grid has faded out entirely.
		// @return A fade in [0, 1].
		float GridFade(float dx, float dz, float reach) {
			const float distanceSquared = dx * dx + dz * dz;
			const float reachSquared = reach * reach;
			if (distanceSquared >= reachSquared) {
				return 0.0f;
			}
			const float linear = 1.0f - distanceSquared / reachSquared;
			return linear * linear;
		}

		// The projection camera-dependent behaviour uses: the panel's own, or
		// the locked virtual camera's when one is held. LOD picks from this,
		// so a diagnostic that measured from the inspection camera would name
		// a level the renderer is not drawing.
		PanelProjection
		BehaviourProjection(const PanelProjection &panel, const ViewportDiagnostics &diagnostics) {
			if (!diagnostics.FrustumLocked || !panel.IsValid()) {
				return panel;
			}
			const engine::scene::Camera lens = diagnostics.FrozenLens.value_or(panel.Lens);
			const glm::vec2 size =
				panel.RenderSize.x > 0.0f && panel.RenderSize.y > 0.0f ? panel.RenderSize : panel.ImageSize;
			const float aspect =
				diagnostics.FrozenAspectRatio > 0.0f ? diagnostics.FrozenAspectRatio : size.x / size.y;

			PanelProjection behaviour = panel;
			behaviour.Matrix =
				engine::scene::ResolveCamera(diagnostics.FrozenFrustum, lens, aspect).ViewProjection;
			behaviour.Eye = diagnostics.FrozenFrustum.Position;
			behaviour.CameraFrame = diagnostics.FrozenFrustum;
			behaviour.Lens = lens;
			return behaviour;
		}

		// Labels each MeshPart with the level `behaviour` selects, placed on
		// `panel`, the picture actually shown.
		void DrawActiveLodLabels(
			Store &store,
			ImDrawList *list,
			const PanelProjection &panel,
			const PanelProjection &behaviour,
			const std::array<float, 3> &distanceBands
		) {
			store.Each<
				const engine::scene::Transform,
				const engine::scene::Bounds,
				const engine::scene::Visual>([&](Entity entity,
												 const engine::scene::Transform &transform,
												 const engine::scene::Bounds &bounds,
												 const engine::scene::Visual &) {
				if (!ShouldDrawActiveLodLabel(store, entity)) {
					return;
				}
				const std::optional<uint8_t> active =
					ActiveLodForViewport(store, entity, behaviour, distanceBands);
				if (!active.has_value()) {
					return;
				}

				glm::vec2 minimum{};
				glm::vec2 maximum{};
				if (!ProjectBoxBounds(panel, transform.Frame, bounds.HalfExtent, minimum, maximum)) {
					return;
				}
				const glm::vec2 imageMaximum = panel.ImageMin + panel.ImageSize;
				if (maximum.x < panel.ImageMin.x || maximum.y < panel.ImageMin.y ||
					minimum.x > imageMaximum.x || minimum.y > imageMaximum.y) {
					return;
				}

				const std::string label = "Active LOD " + std::to_string(*active);
				const ImVec2 textSize = ImGui::CalcTextSize(label.c_str());
				const float maxX = std::max(panel.ImageMin.x, imageMaximum.x - textSize.x - 10.0f);
				const float maxY = std::max(panel.ImageMin.y, imageMaximum.y - textSize.y - 8.0f);
				const float labelWidth = textSize.x + 10.0f;
				const float x =
					std::clamp(CenteredLodLabelX(minimum.x, maximum.x, labelWidth), panel.ImageMin.x, maxX);
				const float y = std::clamp(minimum.y - textSize.y - 8.0f, panel.ImageMin.y, maxY);
				list->AddRectFilled(
					ImVec2(x, y),
					ImVec2(x + textSize.x + 10.0f, y + textSize.y + 8.0f),
					IM_COL32(0, 0, 0, 205),
					3.0f
				);
				list->AddText(ImVec2(x + 5.0f, y + 4.0f), IM_COL32(255, 235, 150, 255), label.c_str());
			});
		}

		// Labels each character's root part with its tier, reason and step
		// interval, in the tier's colour. `tiers` comes from the world that
		// decides them, which for a replica is its authority.
		void DrawCharacterTierLabels(
			Store &store,
			ImDrawList *list,
			const PanelProjection &panel,
			std::span<const CharacterTierEntry> tiers
		) {
			const glm::vec2 imageMaximum = panel.ImageMin + panel.ImageSize;
			store.Each<const engine::scene::Character>([&](Entity,
														   const engine::scene::Character &character) {
				const engine::scene::CharacterFidelity *row = FindCharacterTier(tiers, character.Humanoid);
				const auto *transform = store.Get<engine::scene::Transform>(character.Root);
				const auto *bounds = store.Get<engine::scene::Bounds>(character.Root);
				if (row == nullptr || transform == nullptr || bounds == nullptr) return;

				glm::vec2 minimum{};
				glm::vec2 maximum{};
				if (!ProjectBoxBounds(panel, transform->Frame, bounds->HalfExtent, minimum, maximum)) return;
				if (maximum.x < panel.ImageMin.x || maximum.y < panel.ImageMin.y ||
					minimum.x > imageMaximum.x || minimum.y > imageMaximum.y)
					return;

				char label[64];
				std::snprintf(
					label,
					sizeof(label),
					"%s %s /%u",
					engine::scene::DescribeTier(row->Tier).data(),
					engine::scene::DescribeReason(row->Reason).data(),
					row->Interval
				);
				const ImVec2 textSize = ImGui::CalcTextSize(label);
				const float width = textSize.x + 10.0f;
				const float maxX = std::max(panel.ImageMin.x, imageMaximum.x - width);
				const float maxY = std::max(panel.ImageMin.y, imageMaximum.y - textSize.y - 8.0f);
				const float x =
					std::clamp(CenteredLodLabelX(minimum.x, maximum.x, width), panel.ImageMin.x, maxX);
				const float y = std::clamp(minimum.y - textSize.y - 8.0f, panel.ImageMin.y, maxY);
				list->AddRectFilled(
					ImVec2(x, y), ImVec2(x + width, y + textSize.y + 8.0f), IM_COL32(0, 0, 0, 205)
				);
				list->AddText(ImVec2(x + 5.0f, y + 4.0f), ImU32(TierColour(row->Tier)), label);
			});
		}
	} // namespace

	void Editor::ConfigureGroundGrid(engine::render::View &view, WorldId shown) const {
		if (!ShowGrid || !shown.IsValid() || IsReplicaWorld(shown)) {
			return;
		}

		view.Grid = GridSettings;
		view.Grid.Enabled = true;

		// **Whole while a handle is held and faint otherwise**, which is the
		// same rule the overlay copy below uses and the same reason: while a
		// drag is running the grid is the thing being read, and the rest of the
		// time it is furniture behind whatever is being looked at.
		const bool dragged = Dragging.Axis >= 0 || SurfaceDragging.Active;
		view.Grid.Strength *= dragged ? 1.0f : GRID_IDLE;
	}

	PanelProjection Editor::ProjectionFor(size_t viewport) {
		PanelProjection projection;

		if (viewport >= Overlays.size() || !Overlays[viewport].Drawn) {
			return projection;
		}

		const OverlaySlot &slot = Overlays[viewport];
		if (slot.Width <= 0.0f || slot.Height <= 0.0f) {
			return projection;
		}

		// **The camera this panel's picture was actually taken with**, which is
		// not the same as the one it is looking through now.
		//
		// This used to read the live camera and say it was "the camera
		// `PresentWorld` is about to render with". That is true of exactly one
		// panel per frame: `Renderer::Render` owns the whole frame, so the
		// studio draws one panel and round-robins, and every other panel is
		// showing a texture from an earlier frame. Projecting an overlay from
		// the live camera onto an older picture put the selection outline beside
		// the part it outlines - about 26 pixels on a 1600-pixel panel at 90
		// degrees a second, on every frame the panel did not draw, which is a
		// gizmo that shakes while the camera moves and settles when it stops.
		//
		// Falls back to the live camera until the first render, where there is
		// no texture for it to disagree with.
		const ViewportState *extra = ExtraAt(viewport);
		CFrame frame = extra != nullptr ? extra->Frame : CameraFrame;
		const WorldId shown = ViewportWorld(viewport);
		const bool usePresentedCamera = slot.Presented && slot.PresentedWorld == shown;
		if (usePresentedCamera) {
			frame = slot.PresentedFrame;
		}

		// The x and y projection depends on the field of view and frame, while
		// spatial picking also needs the clip planes of the displayed image.
		engine::scene::Camera lens;
		if (usePresentedCamera) {
			// The lens the picture was taken with, for the same reason as the
			// frame above: a followed camera's lens is its own, and reading this
			// frame's while the texture holds last frame's is the same mismatch
			// one dimension along.
			lens = slot.PresentedLens;
		}

		const Entity follow = extra != nullptr ? extra->Follow : FollowCamera;

		// A followed camera brings its own field of view, exactly as
		// `PresentWorld` honours it - looking through a camera while ignoring
		// its lens is looking through something else.
		if (!usePresentedCamera && follow != NULL_ENTITY && shown.IsValid() && Universe != nullptr &&
			!IsRunning(shown) && !IsReplicaWorld(shown)) {
			Universe->Enter(shown, [&](Store &store) {
				if (store.Alive(follow)) {
					if (const auto *transform = store.Get<engine::scene::Transform>(follow)) {
						frame = transform->Frame;
					}
					if (const auto *component = store.Get<engine::scene::Camera>(follow)) {
						lens = *component;
					}
				}
			});
		}
		if (!usePresentedCamera && shown.IsValid() && Universe != nullptr && !IsReplicaWorld(shown) &&
			(IsRunning(shown) || follow == NULL_ENTITY)) {
			lens.FarPlane = Prefs.ViewDistance;
			Universe->Enter(shown, [&](Store &store) { TakeWorldLens(store, lens); });
		}

		// **A client view is drawn from the client's own camera, so the overlay
		// has to be too.** `PresentWorld` reads a replica's `ActiveCamera` back
		// after presenting it - a replica holding a character places its eye
		// behind the body and `AimReplicaViewer` steps aside - and this
		// projection was still the editor's free camera. Everything built from
		// it was therefore aimed somewhere the panel was not looking: the grid
		// slid across the floor as the player walked, the selection outline sat
		// beside the part it outlined, and a click picked whatever was under the
		// free camera's ray.
		//
		// **Read rather than resolved.** `AimReplicaViewer` writes, and an
		// overlay pass that placed a camera would be a second author of the
		// eye - running in the imgui half of the frame, where the store is being
		// read by three other passes.
		if (!usePresentedCamera && shown.IsValid() && Universe != nullptr && IsReplicaWorld(shown)) {
			Universe->Enter(shown, [&](Store &store) {
				const auto *active = store.Resource<engine::scene::ActiveCamera>();
				if (active == nullptr || !store.Alive(active->Entity)) {
					return;
				}
				if (const auto *placement = store.Get<engine::scene::Transform>(active->Entity)) {
					frame = placement->Frame;
				}
				if (const auto *found = store.Get<engine::scene::Camera>(active->Entity)) {
					lens = *found;
				}
			});
		}

		// The panel's flat view, laid over that camera as `PresentWorld` does.
		if (!usePresentedCamera) FlattenView(viewport, frame, lens);

		const float renderWidth = slot.RenderWidth > 0 ? static_cast<float>(slot.RenderWidth) : slot.Width;
		const float renderHeight =
			slot.RenderHeight > 0 ? static_cast<float>(slot.RenderHeight) : slot.Height;
		const engine::scene::CameraMatrices matrices =
			engine::scene::ResolveCamera(frame, lens, renderWidth / renderHeight);

		projection.Matrix = matrices.ViewProjection;
		projection.Eye = frame.Position;
		projection.CameraFrame = frame;
		projection.Lens = lens;
		projection.ImageMin = glm::vec2(slot.X, slot.Y);
		projection.ImageSize = glm::vec2(slot.Width, slot.Height);
		projection.RenderSize = glm::vec2(renderWidth, renderHeight);
		return projection;
	}

	namespace {
		// How far past the front face the facing marker reaches, as a fraction
		// of the part's largest half-extent.
		//
		// **Proportional rather than fixed**, because it is a property of the
		// part rather than a control: a marker that stayed one metre long would
		// be invisible on a baseplate and enormous on a bolt.
		constexpr float FACING_REACH = 0.9f;

		// The look is blue and the up is green, which are the same two colours
		// the Z and Y handles already use. A third palette for the same two
		// directions would be a third thing to learn.
		constexpr ImU32 FACING_LOOK = IM_COL32(85, 130, 235, 235);
		constexpr ImU32 FACING_UP = IM_COL32(115, 215, 105, 235);
	} // namespace

	bool Editor::GizmoDragStoreMatches() {
		if (Universe == nullptr || !Dragging.World.IsValid()) return false;
		bool matches = false;
		Universe->Enter(Dragging.World, [&](const Store &store) {
			matches = store.Identity() == Dragging.StoreIdentity;
		});
		return matches;
	}

	bool Editor::PrepareGizmoCandidate(engine::world::Universe &candidate, std::string &detail) {
		if (Dragging.Axis < 0 || !Dragging.Moved || !GizmoDragStoreMatches()) return true;
		const auto candidateWorld = candidate.Find(Universe->NameOf(Dragging.World));
		if (!candidateWorld.IsValid()) {
			detail = "gizmo world is missing from replacement candidate";
			return false;
		}
		if (candidate.IsRetained(candidateWorld)) return true;

		std::vector<bool> live(Dragging.Instances.size());
		Universe->Enter(Dragging.World, [&](const Store &store) {
			for (size_t index = 0; index < Dragging.Instances.size(); ++index)
				live[index] = store.Alive(Dragging.Instances[index]);
		});
		bool restored = true;
		const auto status = candidate.Enter(candidateWorld, [&](Store &store) {
			for (size_t index = 0; index < Dragging.Instances.size(); ++index) {
				const Entity instance = Dragging.Instances[index];
				if (!live[index]) continue;
				if (!store.Alive(instance)) {
					restored = false;
					break;
				}
				if (Dragging.Pivots) {
					const CFrame &pivot = Dragging.BeforePivot[index];
					if (!store.SetPropertyAuthored(
							instance, engine::core::Name("PivotOffset"), &pivot, sizeof(pivot)
						)) {
						restored = false;
						break;
					}
					continue;
				}
				if (Dragging.Mode == ToolMode::Scale) {
					const Vector3 size = Dragging.BeforeSize[index] * 2.0f;
					if (!store.Get<engine::scene::Bounds>(instance) ||
						!store.SetPropertyAuthored(
							instance, engine::core::Name("Size"), &size, sizeof(size)
						)) {
						restored = false;
						break;
					}
				}
				const auto *transform = store.Get<engine::scene::Transform>(instance);
				if (!transform) {
					restored = false;
					break;
				}
				engine::scene::Transform original = *transform;
				original.Frame = Dragging.Before[index];
				store.Set(instance, original);
			}
		});
		if (status != engine::world::WorldStatus::Ok || !restored) {
			detail = "gizmo instances changed in replacement candidate";
			return false;
		}
		return true;
	}

	void Editor::CancelGizmoDrag() {
		if (Dragging.Axis >= 0 && Dragging.Moved && Universe != nullptr && Dragging.World.IsValid()) {
			Universe->Enter(Dragging.World, [&](Store &store) {
				if (store.Identity() != Dragging.StoreIdentity) return;
				for (size_t index = 0; index < Dragging.Instances.size(); ++index) {
					const Entity instance = Dragging.Instances[index];
					if (!store.Alive(instance)) continue;
					if (Dragging.Pivots) {
						const CFrame &pivot = Dragging.BeforePivot[index];
						(void)store.SetPropertyAuthored(
							instance, engine::core::Name("PivotOffset"), &pivot, sizeof(pivot)
						);
						continue;
					}
					if (Dragging.Mode == ToolMode::Scale &&
						store.Get<engine::scene::Bounds>(instance) != nullptr) {
						const Vector3 size = Dragging.BeforeSize[index] * 2.0f;
						(void)store.SetPropertyAuthored(
							instance, engine::core::Name("Size"), &size, sizeof(size)
						);
					}
					if (const auto *transform = store.Get<engine::scene::Transform>(instance)) {
						engine::scene::Transform restored = *transform;
						restored.Frame = Dragging.Before[index];
						store.Set<engine::scene::Transform>(instance, restored);
					}
				}
			});
		}
		Dragging = GizmoDrag{};
	}

	bool Editor::SurfaceDragStoreMatches() {
		if (Universe == nullptr || !SurfaceDragging.World.IsValid()) return false;
		bool matches = false;
		Universe->Enter(SurfaceDragging.World, [&](const Store &store) {
			matches = store.Identity() == SurfaceDragging.StoreIdentity;
		});
		return matches;
	}

	bool Editor::PrepareSurfaceCandidate(engine::world::Universe &candidate, std::string &detail) {
		if (!SurfaceDragging.Active || !SurfaceDragging.Moved || !SurfaceDragStoreMatches()) return true;
		const auto candidateWorld = candidate.Find(Universe->NameOf(SurfaceDragging.World));
		if (!candidateWorld.IsValid()) {
			detail = "surface drag world is missing from replacement candidate";
			return false;
		}
		if (candidate.IsRetained(candidateWorld)) return true;
		std::vector<bool> live(SurfaceDragging.Instances.size());
		Universe->Enter(SurfaceDragging.World, [&](const Store &store) {
			for (size_t index = 0; index < live.size(); ++index)
				live[index] = store.Alive(SurfaceDragging.Instances[index]);
		});
		bool restored = true;
		const auto status = candidate.Enter(candidateWorld, [&](Store &store) {
			for (size_t index = 0; index < live.size(); ++index) {
				if (!live[index]) continue;
				const Entity instance = SurfaceDragging.Instances[index];
				const auto *transform = store.Get<engine::scene::Transform>(instance);
				if (!store.Alive(instance) || transform == nullptr) {
					restored = false;
					break;
				}
				auto original = *transform;
				original.Frame = SurfaceDragging.Before[index];
				store.Set(instance, original);
			}
		});
		if (status != engine::world::WorldStatus::Ok || !restored) {
			detail = "surface drag instances changed in replacement candidate";
			return false;
		}
		return true;
	}

	bool Editor::PrepareGuiCandidate(engine::world::Universe &candidate, std::string &detail) {
		auto restore = [&](WorldId world,
						   uint64_t identity,
						   Entity instance,
						   bool resize,
						   const engine::core::UDim2 &position,
						   const engine::core::UDim2 &size) {
			if (Universe == nullptr || !world.IsValid()) return true;
			bool live = false;
			Universe->Enter(world, [&](const Store &store) {
				live = store.Identity() == identity && store.Alive(instance);
			});
			if (!live) return true;
			const WorldId target = candidate.Find(Universe->NameOf(world));
			if (!target.IsValid()) {
				detail = "GUI drag world is missing from replacement candidate";
				return false;
			}
			if (candidate.IsRetained(target)) return true;
			bool restored = false;
			const auto status = candidate.Enter(target, [&](Store &store) {
				if (!store.Alive(instance)) return;
				const auto &value = resize ? size : position;
				restored = store.SetPropertyAuthored(
					instance, engine::core::Name(resize ? "Size" : "Position"), &value, sizeof(value)
				);
			});
			if (status != engine::world::WorldStatus::Ok || !restored) {
				detail = "GUI drag instance changed in replacement candidate";
				return false;
			}
			return true;
		};
		if (PendingGuiEdit.Wanted && !restore(
										 PendingGuiEdit.World,
										 PendingGuiEdit.StoreIdentity,
										 PendingGuiEdit.Instance,
										 PendingGuiEdit.Resize,
										 PendingGuiEdit.BeforePosition,
										 PendingGuiEdit.BeforeSize
									 ))
			return false;
		if (GuiDragging.Instance != NULL_ENTITY && GuiDragging.Moved &&
			!restore(
				GuiDragging.World,
				GuiDragging.StoreIdentity,
				GuiDragging.Instance,
				GuiDragging.Resize,
				GuiDragging.BeforePosition,
				GuiDragging.BeforeSize
			))
			return false;
		return true;
	}

	void Editor::CancelGuiDrag() {
		auto restore = [&](WorldId world,
						   uint64_t identity,
						   Entity instance,
						   bool resize,
						   const engine::core::UDim2 &position,
						   const engine::core::UDim2 &size) {
			if (Universe == nullptr || !world.IsValid()) return;
			Universe->Enter(world, [&](Store &store) {
				if (store.Identity() != identity || !store.Alive(instance)) return;
				const auto &value = resize ? size : position;
				(void)store.SetPropertyAuthored(
					instance, engine::core::Name(resize ? "Size" : "Position"), &value, sizeof(value)
				);
			});
		};
		if (GuiDragging.Instance != NULL_ENTITY && GuiDragging.Moved)
			restore(
				GuiDragging.World,
				GuiDragging.StoreIdentity,
				GuiDragging.Instance,
				GuiDragging.Resize,
				GuiDragging.BeforePosition,
				GuiDragging.BeforeSize
			);
		else if (PendingGuiEdit.Wanted)
			restore(
				PendingGuiEdit.World,
				PendingGuiEdit.StoreIdentity,
				PendingGuiEdit.Instance,
				PendingGuiEdit.Resize,
				PendingGuiEdit.BeforePosition,
				PendingGuiEdit.BeforeSize
			);
		GuiDragging = {};
		PendingGuiEdit = {};
	}

	void Editor::CancelSurfaceDrag() {
		if (SurfaceDragging.Active && SurfaceDragging.Moved && Universe != nullptr &&
			SurfaceDragging.World.IsValid()) {
			Universe->Enter(SurfaceDragging.World, [&](Store &store) {
				if (store.Identity() != SurfaceDragging.StoreIdentity) return;
				for (size_t index = 0; index < SurfaceDragging.Instances.size(); ++index) {
					const Entity instance = SurfaceDragging.Instances[index];
					if (!store.Alive(instance)) continue;
					if (const auto *transform = store.Get<engine::scene::Transform>(instance)) {
						auto restored = *transform;
						restored.Frame = SurfaceDragging.Before[index];
						store.Set(instance, restored);
					}
				}
			});
		}
		SurfaceDragging = SurfaceGrab{};
		SurfaceGesture = ViewportGesture{};
		BoxSelection = BoxSelectionAction{};
	}

	void Editor::DrawViewportOverlays() {
		// **One projection per panel, resolved once and shared by everything
		// below.** Three passes want it - the gizmo, the pending pick, and the
		// grid and outline - and each `ProjectionFor` is a `glm::inverse`, a
		// `glm::perspective`, a matrix product and, for a followed camera, a
		// `Universe::Enter` that builds two `std::function`s. Resolving it once
		// per panel per frame turns two-and-a-bit computations into one.
		//
		// It also makes the pick provably honest. The gizmo loop decides
		// whether a click landed on a handle; `PickInViewport` then decides
		// what that click hit in the world. Those two used to adjudicate the
		// same click against two separately built matrices that merely ought to
		// agree.
		//
		// **This is not the cached world state `mono.studio/AGENTS.md` forbids.**
		// A local dies at the end of this function, so nothing here can be one
		// frame stale - it cannot outlive the frame that read the camera. The
		// rule is about a panel keeping a copy of something the store owns
		// *between* frames; a value read once and used three times inside one
		// frame is the same read the three call sites were each making.
		//
		// Safe only because nothing between the passes moves a camera, and
		// nothing does: `DriveCamera` ran earlier in the `camera` span and this
		// function only draws.
		std::vector<PanelProjection> projections(Overlays.size());
		{
			ENGINE_PROFILE_CAT("overlay projections", engine::core::ProfileCategory::Render);
			for (size_t index = 0; index < Overlays.size(); index++) {
				projections[index] = ProjectionFor(index);
			}
		}
		{
			ENGINE_PROFILE_CAT("overlay gesture state", engine::core::ProfileCategory::Render);
			if (Dragging.Axis >= 0 &&
				(Dragging.Viewport >= Overlays.size() || !Overlays[Dragging.Viewport].Drawn ||
				 Overlays[Dragging.Viewport].List == nullptr || !projections[Dragging.Viewport].IsValid() ||
				 ViewportWorld(Dragging.Viewport) != Dragging.World || SelectionWorld != Dragging.World ||
				 Selection != Dragging.Selection || !GizmoDragStoreMatches())) {
				CancelGizmoDrag();
			}
			if (HandleDrag.Handle >= 0 &&
				(HandleDrag.Viewport >= Overlays.size() || !Overlays[HandleDrag.Viewport].Drawn ||
				 Overlays[HandleDrag.Viewport].List == nullptr ||
				 !projections[HandleDrag.Viewport].IsValid()))
				FinishHandleDrag();
			if (SurfaceDragging.Active &&
				(SurfaceDragging.Viewport >= Overlays.size() || !Overlays[SurfaceDragging.Viewport].Drawn ||
				 Overlays[SurfaceDragging.Viewport].List == nullptr ||
				 !projections[SurfaceDragging.Viewport].IsValid() ||
				 ViewportWorld(SurfaceDragging.Viewport) != SurfaceDragging.World ||
				 SelectionWorld != SurfaceDragging.World || Selection != SurfaceDragging.Selection ||
				 !SurfaceDragStoreMatches())) {
				CancelSurfaceDrag();
			}
			if (const MaskStroke &stroke = State->SurfaceMasks.Stroke;
				stroke.Active && (stroke.Viewport >= Overlays.size() || !Overlays[stroke.Viewport].Drawn ||
								  !projections[stroke.Viewport].IsValid()))
				EndMaskStroke(true);
			State->SurfaceMasks.Pointed.reset();
			if (SurfaceGesture.Active) {
				const size_t viewport = SurfaceGesture.Viewport;
				if (viewport >= Overlays.size() || !Overlays[viewport].Drawn ||
					Overlays[viewport].List == nullptr || !projections[viewport].IsValid() ||
					ViewportWorld(viewport) != SurfaceGesture.World)
					CancelSurfaceDrag();
			}
		}

		// **The gizmo goes first, and it can swallow the pending pick.** A
		// click that lands on a handle is a drag, not a selection - and which
		// it is cannot be known in `DrawViewport`, because the handle's screen
		// position comes from a projection that is only correct after
		// `DriveCamera`. So the click is recorded there and adjudicated here.
		bool overHandle = false;

		{
			ENGINE_PROFILE_CAT("overlay gizmos", engine::core::ProfileCategory::Render);
			for (size_t index = 0; index < Overlays.size(); index++) {
				if (!Overlays[index].Drawn || Overlays[index].List == nullptr) {
					continue;
				}

				const PanelProjection &panel = projections[index];
				if (!panel.IsValid()) {
					continue;
				}

				// Clipped to the panel like the grid pass below: a cursor or handle
				// projected past the edge would otherwise draw over a neighbouring panel.
				const OverlaySlot &slot = Overlays[index];
				slot.List->PushClipRect(
					ImVec2(slot.X, slot.Y), ImVec2(slot.X + slot.Width, slot.Y + slot.Height), true
				);
				const bool onGizmo = DrawGizmo(index, panel);
				const bool onLimit = DrawPhysicsHandles(index, panel);
				if ((onGizmo || onLimit) && index == PendingPick.Viewport) {
					overHandle = true;
				}
				DrawDirectionGizmo(index, panel);
				DrawCursor(index, panel);
				slot.List->PopClipRect();
			}
		}

		{
			ENGINE_PROFILE_CAT("overlay picking", engine::core::ProfileCategory::Render);
			UpdatePluginMouse(projections);
			if (PendingPick.Wanted) {
				const PendingPickAction pick = PendingPick;
				PendingPick = PendingPickAction{};

				// The bound check replaces the one `ProjectionFor` used to make on
				// the pick's behalf, now that the projection arrives as an argument
				// rather than being fetched by index inside.
				if (!overHandle && pick.Viewport < projections.size()) {
					PickInViewport(pick.Viewport, pick.X, pick.Y, pick.Add, projections[pick.Viewport]);
				}
			}

			if (PendingCursor.Wanted) {
				const PendingCursorAction cursor = PendingCursor;
				PendingCursor = PendingCursorAction{};
				if (cursor.Viewport < projections.size() && ShowCursor) {
					const Ray ray = projections[cursor.Viewport].PanelToRay(glm::vec2(cursor.X, cursor.Y));
					if (const auto along = AimAtPlane(ray, Vector3::Zero, Vector3::YAxis)) {
						CursorPosition = ray.PointAt(*along);
					}
				}
			}
		}

		// Gestures mutate selection and transforms. Finish every viewport's input
		// pass before gathering outlines, so a picked or moved object is projected
		// from its current geometry in this same frame.
		{
			ENGINE_PROFILE_CAT("overlay gestures", engine::core::ProfileCategory::Render);
			for (size_t index = 0; index < Overlays.size(); index++) {
				OverlaySlot &slot = Overlays[index];
				if (!slot.Drawn || slot.List == nullptr || !projections[index].IsValid()) {
					continue;
				}
				slot.List->PushClipRect(
					ImVec2(slot.X, slot.Y), ImVec2(slot.X + slot.Width, slot.Y + slot.Height), true
				);
				const bool movingSelection = DragOnSurface(index, projections[index]);
				if (!movingSelection) {
					DragSelectionBox(index, projections[index]);
				}
				PaintFoliage(index, projections[index]);
				SculptTerrain(index, projections[index]);
				BrushViewport(index, projections[index]);
				slot.List->PopClipRect();
			}
		}

		std::vector<SelectionOutlineBatch::Entry> &selectionOutlines = OutlineBatch.Entries;
		selectionOutlines.clear();
		{
			ENGINE_PROFILE_CAT("overlay selection outlines", engine::core::ProfileCategory::Render);
			if (SelectionWorld.IsValid() && !Selection.empty() && Universe != nullptr) {
				// Gather after the input pass. Every viewport projects the same current
				// geometry, rather than each rebuilding corners from the world.
				if (selectionOutlines.capacity() < Selection.size())
					selectionOutlines.reserve(Selection.size());
				Universe->Enter(SelectionWorld, [&](Store &store) {
					for (const Entity instance : Selection) {
						const auto *transform = store.Get<engine::scene::Transform>(instance);
						const auto *bounds = store.Get<engine::scene::Bounds>(instance);
						if (store.Alive(instance) && transform != nullptr && bounds != nullptr) {
							SelectionOutlineBatch::Entry outline{
								.Frame = transform->Frame, .HalfExtent = bounds->HalfExtent
							};
							for (int corner = 0; corner < 8; corner++) {
								const Vector3 local{
									(corner & 1) ? outline.HalfExtent.X : -outline.HalfExtent.X,
									(corner & 2) ? outline.HalfExtent.Y : -outline.HalfExtent.Y,
									(corner & 4) ? outline.HalfExtent.Z : -outline.HalfExtent.Z,
								};
								outline.Corners[corner] = outline.Frame.PointToWorldSpace(local);
							}
							selectionOutlines.push_back(std::move(outline));
						}
					}
				});
			}
		}

		{
			ENGINE_PROFILE_CAT("overlay drawing", engine::core::ProfileCategory::Render);
			for (size_t index = 0; index < Overlays.size(); index++) {
				OverlaySlot &slot = Overlays[index];
				if (!slot.Drawn || slot.List == nullptr) {
					continue;
				}

				const PanelProjection &panel = projections[index];
				if (!panel.IsValid()) {
					continue;
				}

				ImDrawList *list = slot.List;

				// **Clipped to the panel, or the grid draws over the explorer.** A
				// draw list is the window's, and a line projected off the edge is
				// still a line in it.
				list->PushClipRect(
					ImVec2(slot.X, slot.Y), ImVec2(slot.X + slot.Width, slot.Y + slot.Height), true
				);

				{
					ENGINE_PROFILE_CAT("collider outlines", engine::core::ProfileCategory::Render);
					DrawColliderOutlines(index, panel);
				}
				{
					ENGINE_PROFILE_CAT("streaming cells", engine::core::ProfileCategory::Render);
					DrawStreamingCells(index, panel);
				}
				const ViewportState *diagnosed = ExtraAt(index);
				const PanelProjection behaviour = BehaviourProjection(
					panel, diagnosed != nullptr ? diagnosed->Diagnostics : MainViewportDiagnostics
				);
				if (ShowActiveLod && Universe != nullptr) {
					const std::array<float, 3> distanceBands = LodMinimumDistances(Prefs);
					Universe->Enter(ViewportWorld(index), [&](Store &store) {
						DrawActiveLodLabels(store, list, panel, behaviour, distanceBands);
					});
				}
				{
					ENGINE_PROFILE_CAT("physics overlay", engine::core::ProfileCategory::Render);
					DrawPhysicsOverlay(index, panel);
				}
				if (ShowCharacterTiers && Universe != nullptr) {
					// Rows first, from the world that decides them, then the
					// shown world's poses: two enters, never nested.
					const WorldId shownWorld = ViewportWorld(index);
					std::vector<CharacterTierEntry> tiers;
					Universe->Enter(VisualWorldOf(shownWorld), [&](Store &store) {
						tiers = CharacterTiers(store);
					});
					if (!tiers.empty())
						Universe->Enter(shownWorld, [&](Store &store) {
							DrawCharacterTierLabels(store, list, panel, tiers);
						});
				}

				// **`PushClipRect` is a scissor, not a reject.** It stops the pixels
				// reaching the explorer and does nothing about the vertices: an
				// `AddLine` for a segment entirely off the side of the panel still
				// builds its geometry, still grows the draw list, and is still
				// walked again by `ImGui::Render` in `ui.end`. The grid alone
				// submits a hundred and sixty-three segments per viewport per frame
				// - more than every panel in the editor put together - and a camera
				// looking along the ground has most of them off one edge.
				//
				// A trivial reject: both ends past the same edge means no part of
				// the segment is inside, so nothing visible can be dropped. A
				// segment that straddles the panel is kept whatever its endpoints
				// are, which is why this tests the edges separately rather than
				// testing whether either end is inside.
				const float leftEdge = slot.X;
				const float rightEdge = slot.X + slot.Width;
				const float topEdge = slot.Y;
				const float bottomEdge = slot.Y + slot.Height;

				const auto segment = [&](Vector3 from, Vector3 to, ImU32 colour, float thickness) {
					glm::vec2 a{};
					glm::vec2 b{};
					if (!panel.ProjectSegment(from, to, a, b)) {
						return;
					}
					if ((a.x < leftEdge && b.x < leftEdge) || (a.x > rightEdge && b.x > rightEdge) ||
						(a.y < topEdge && b.y < topEdge) || (a.y > bottomEdge && b.y > bottomEdge)) {
						return;
					}
					list->AddLine(ImVec2(a.x, a.y), ImVec2(b.x, b.y), colour, thickness);
				};

				// **Not over a client replica.** The grid is authoring furniture:
				// it says where the origin is and how big a metre is while you are
				// placing things. A replica panel is the one picture in this editor
				// that is exactly what a player sees, so editor furniture drawn on
				// it makes "does this look right" impossible to answer from the
				// picture in front of you.
				//
				// **Running is not the same as being a player's view.** `Server` and
				// `Play` still simulate a world the author owns and keeps placing
				// things in, and Roblox's studio keeps its grid through both for the
				// same reason. The author who wants the clean picture turns
				// `ShowGrid` off, which is one click and already exists - the mode
				// does not need to decide it for them.
				//
				// Per scene rather than per universe, like everything else about
				// the transport: with two viewports on two worlds, one may be a
				// replica while the other is authored, and the authored one keeps
				// its grid.
				//
				// A replica carries no run record of its own, so `ModeOf` answers
				// `Edit` for it and mode alone would never exclude it.
				const WorldId shown = ViewportWorld(index);
				const bool authoring = !IsReplicaWorld(shown);

				if (ShowLodDebugRadii) {
					// These rings are screen-space guides for the distance preferences.
					// They are centred beneath the camera so the three thresholds remain
					// readable while orbiting instead of becoming world geometry.
					// Under the locked virtual camera when one is held, since
					// that is where the renderer measures distance from.
					const Vector3 beneath = behaviour.Around();
					const Vector3 centre{beneath.X, 0.0f, beneath.Z};
					const std::array<float, 3> distances = LodMinimumDistances(Prefs);
					for (size_t level = 0; level < 3; level++) {
						const float radius = distances[level];
						if (!(radius > 0.0f) || !std::isfinite(radius)) {
							continue;
						}

						constexpr int RING_STEPS = 48;
						glm::vec2 previous{};
						bool havePrevious = false;
						for (int step = 0; step <= RING_STEPS; step++) {
							const float angle =
								6.2831853f * static_cast<float>(step) / static_cast<float>(RING_STEPS);
							const Vector3 point =
								centre + Vector3{std::cos(angle) * radius, 0.0f, std::sin(angle) * radius};
							glm::vec2 screen{};
							if (!panel.WorldToPanel(point, screen)) {
								havePrevious = false;
								continue;
							}
							if (havePrevious) {
								list->AddLine(
									ImVec2(previous.x, previous.y),
									ImVec2(screen.x, screen.y),
									IM_COL32(120, 190, 255, 145),
									1.0f
								);
							}
							previous = screen;
							havePrevious = true;
						}

						glm::vec2 label{};
						if (panel.WorldToPanel(centre + Vector3{radius, 0.0f, 0.0f}, label)) {
							static constexpr const char *LABELS[3] = {"LOD1", "LOD2", "LOD3"};
							list->AddText(
								ImVec2(label.x + 4.0f, label.y - 8.0f),
								IM_COL32(150, 210, 255, 210),
								LABELS[level]
							);
						}
					}
				}

				// **The overlay copy is the always-on-top one, and it is drawn only
				// while a handle is held.** The renderer draws the grid the rest of
				// the time - see `ConfigureGroundGrid` - where it is a plane with
				// its own depth and the geometry in front of it hides it. That is
				// the right way round for looking at a scene and the wrong way
				// round for placing something in it: a part being dragged sits on
				// the grid and would hide the very lines somebody is lining it up
				// against.
				//
				// A handle held anywhere counts, not one held in this panel. A drag
				// is watched from whichever viewport shows the axis best, and a
				// grid that changed in one panel and not the other would be two
				// answers to one question.
				const bool dragged = Dragging.Axis >= 0 || SurfaceDragging.Active;

				if (ShowGrid && authoring && dragged) {
					const Vector3 eye = panel.Around();
					const float gridStep = GridSettings.Step;
					const int gridMajor = static_cast<int>(GridSettings.Major);
					const int gridRadius = static_cast<int>(std::ceil(GridSettings.Reach / gridStep));
					const int gridDense = std::min(GRID_DENSE, gridRadius);
					const float gridOriginX = GridSettings.Offset.X;
					const float gridOriginZ = GridSettings.Offset.Z;
					const float originX = gridOriginX + SnapDown(eye.X - gridOriginX, gridStep);
					const float originZ = gridOriginZ + SnapDown(eye.Z - gridOriginZ, gridStep);
					const float reach = GridSettings.Reach;

					// One line, cut into pieces, each faded by where its own middle
					// is. See `GRID_PIECES` and `GridFade` for why a whole line
					// cannot do this.
					//
					// `along` is the axis the line runs down and `across` is the
					// coordinate that picks the line, so the same lambda draws both
					// directions and there is one copy of the fading to be wrong in.
					const auto fadedLine = [&](float across, bool alongZ) {
						const float gridOrigin = alongZ ? gridOriginX : gridOriginZ;
						const bool major = IsMajorLine(across, gridOrigin, gridStep, gridMajor);
						const float centre = alongZ ? originZ : originX;
						const float span = (2.0f * reach) / static_cast<float>(GRID_PIECES);

						for (int piece = 0; piece < GRID_PIECES; piece++) {
							const float start = centre - reach + span * static_cast<float>(piece);
							const float end = start + span;
							const float middle = (start + end) * 0.5f;

							const float dx = alongZ ? across - eye.X : middle - eye.X;
							const float dz = alongZ ? middle - eye.Z : across - eye.Z;
							const float fade = GridFade(dx, dz, reach);
							if (fade <= 0.0f) {
								continue;
							}

							const Vector3 from =
								alongZ ? Vector3{across, 0.0f, start} : Vector3{start, 0.0f, across};
							const Vector3 to =
								alongZ ? Vector3{across, 0.0f, end} : Vector3{end, 0.0f, across};
							segment(
								from,
								to,
								GridColour(
									fade,
									major,
									GridSettings.Colour,
									GridSettings.Alpha,
									GridSettings.Strength
								),
								GRID_THICKNESS
							);
						}
					};

					for (int step = -gridRadius; step <= gridRadius; step++) {
						const float offset = static_cast<float>(step) * gridStep;
						const float x = originX + offset;
						const float z = originZ + offset;
						const bool majorX = IsMajorLine(x, gridOriginX, gridStep, gridMajor);
						const bool majorZ = IsMajorLine(z, gridOriginZ, gridStep, gridMajor);

						// **The axes are drawn separately below, so the two lines
						// that would sit under them are skipped.** Drawing both
						// leaves a grey line showing through a coloured one, which
						// reads as the axis being the wrong colour.
						// Past the dense band, only the heavy lines continue. See
						// `GRID_DENSE`.
						if (std::abs(step) > gridDense && !majorX && !majorZ) {
							continue;
						}

						if (std::abs(x - gridOriginX) > 0.001f && (std::abs(step) <= gridDense || majorX)) {
							fadedLine(x, true);
						}
						if (std::abs(z - gridOriginZ) > 0.001f && (std::abs(step) <= gridDense || majorZ)) {
							fadedLine(z, false);
						}
					}

					// The origin axes, in the conventional colours: X red, Z blue.
					// Y is not drawn along the ground because it is not on it -
					// a vertical line at the origin instead, so "up" has a mark.
					const float reachAxis = reach;
					segment(
						Vector3{originX - reachAxis, 0.0f, gridOriginZ},
						Vector3{originX + reachAxis, 0.0f, gridOriginZ},
						ImGui::GetColorU32(ImVec4(
							GridSettings.AxisX.R,
							GridSettings.AxisX.G,
							GridSettings.AxisX.B,
							GridSettings.AxisAlpha * GridSettings.Strength
						)),
						AXIS_THICKNESS
					);
					segment(
						Vector3{gridOriginX, 0.0f, originZ - reachAxis},
						Vector3{gridOriginX, 0.0f, originZ + reachAxis},
						ImGui::GetColorU32(ImVec4(
							GridSettings.AxisZ.R,
							GridSettings.AxisZ.G,
							GridSettings.AxisZ.B,
							GridSettings.AxisAlpha * GridSettings.Strength
						)),
						AXIS_THICKNESS
					);
					segment(
						Vector3{gridOriginX, 0.0f, gridOriginZ},
						Vector3{gridOriginX, gridStep, gridOriginZ},
						ImGui::GetColorU32(ImVec4(0.45f, 0.85f, 0.40f, 0.65f)),
						AXIS_THICKNESS
					);
				}

				// The selection, boxed. **Drawn per panel rather than once**,
				// because two viewports showing the same world both have to show it
				// and they have different projections.
				if (shown.IsValid() && shown == SelectionWorld && !selectionOutlines.empty()) {
					const ImU32 outline = engine::ui::AccentColour();

					for (const SelectionOutlineBatch::Entry &selected : selectionOutlines) {
						glm::vec2 minimum{std::numeric_limits<float>::max()};
						glm::vec2 maximum{-std::numeric_limits<float>::max()};
						bool projected = true;
						for (const Vector3 &corner : selected.Corners) {
							glm::vec2 point{};
							if (!panel.WorldToPanel(corner, point)) {
								projected = false;
								break;
							}
							minimum = glm::min(minimum, point);
							maximum = glm::max(maximum, point);
						}
						// At this size a 3D wireframe covers the part's few visible
						// pixels and makes its material appear to change colour.
						if (projected && (maximum.x - minimum.x < 30.0f || maximum.y - minimum.y < 30.0f)) {
							constexpr float margin = 3.0f;
							list->AddRect(
								ImVec2(minimum.x - margin, minimum.y - margin),
								ImVec2(maximum.x + margin, maximum.y + margin),
								outline
							);
							continue;
						}

						// The eight corners of the oriented box, joined as
						// twelve edges. An axis-aligned box round an oriented
						// part would be a box that does not touch it.
						const Vector3 half = selected.HalfExtent;
						static constexpr int EDGES[12][2] = {
							{0, 1},
							{1, 3},
							{3, 2},
							{2, 0},
							{4, 5},
							{5, 7},
							{7, 6},
							{6, 4},
							{0, 4},
							{1, 5},
							{2, 6},
							{3, 7}
						};

						for (const auto &edge : EDGES) {
							segment(selected.Corners[edge[0]], selected.Corners[edge[1]], outline, 1.5f);
						}

						if (!ShowFacing) {
							continue;
						}

						// --- which way it is facing ------------------------
						//
						// **A box says nothing about its orientation.** Two
						// parts sitting identically may be turned a quarter
						// apart, and nothing in the outline distinguishes them
						// - which matters the moment anything is placed by
						// script, welded, or driven along its own look.
						//
						// So: a line out of the front face to a ball, and a
						// ring round the ball with an arrow at the point that
						// is up. The line is the look and the arrow is the
						// roll, which together are the whole of the rotation a
						// person can act on.
						const Vector3 look = selected.Frame.LookVector();
						const Vector3 up = selected.Frame.UpVector();

						// In metres and proportional to the part, unlike the
						// gizmo's pixels: this is a property of the thing being
						// looked at rather than a control being aimed at, so it
						// should grow with the part and shrink into the
						// distance exactly as the part does.
						const float reach = std::max({half.X, half.Y, half.Z, 0.05f}) * FACING_REACH;

						const Vector3 face = selected.Frame.Position + look * half.Z;
						const Vector3 ballAt = face + look * reach;

						segment(face, ballAt, FACING_LOOK, 2.0f);

						glm::vec2 ball{};
						if (!panel.WorldToPanel(ballAt, ball)) {
							continue;
						}
						list->AddCircleFilled(ImVec2(ball.x, ball.y), 4.5f, FACING_LOOK);

						// The ring lies in the plane the look is normal to, so
						// it reads as a collar round the line rather than as a
						// second circle floating beside it.
						const Vector3 side = look.Cross(up).Unit();
						const float ringRadius = reach * 0.42f;

						constexpr int RING = 24;
						glm::vec2 previous{};
						bool havePrevious = false;
						for (int step = 0; step <= RING; step++) {
							const float angle =
								6.2831853f * static_cast<float>(step) / static_cast<float>(RING);
							const Vector3 at = ballAt + up * (std::cos(angle) * ringRadius) +
											   side * (std::sin(angle) * ringRadius);

							glm::vec2 screen{};
							if (!panel.WorldToPanel(at, screen)) {
								havePrevious = false;
								continue;
							}
							if (havePrevious) {
								list->AddLine(
									ImVec2(previous.x, previous.y),
									ImVec2(screen.x, screen.y),
									FACING_UP,
									1.5f
								);
							}
							previous = screen;
							havePrevious = true;
						}

						// The head sits where the ring is highest and points
						// away from the ball, so "which way is up" is answered
						// by one glance rather than by counting.
						const Vector3 tip = ballAt + up * (ringRadius * 1.55f);
						const Vector3 base = ballAt + up * ringRadius;
						segment(base, tip, FACING_UP, 2.0f);
						segment(tip, base + side * (ringRadius * 0.42f), FACING_UP, 2.0f);
						segment(tip, base - side * (ringRadius * 0.42f), FACING_UP, 2.0f);
					}
				}

				if (shown.IsValid() && Team != nullptr && Team->Edits() != nullptr) {
					for (const RemotePresence &remote : Team->Edits()->RemotePresences()) {
						if (remote.World != Universe->NameOf(shown).Text()) continue;

						// Each collaborator is a ball flying at their camera,
						// tinted by editor id, with their name on a billboard tag
						// above it. The ball is 1.5 studs across and shrinks with
						// distance; a floor keeps a far one visible.
						const float hue = static_cast<float>((remote.Editor * 47u) % 360u) / 360.0f;
						ImVec4 tint{};
						ImGui::ColorConvertHSVtoRGB(hue, 0.65f, 1.0f, tint.x, tint.y, tint.z);
						const ImU32 remoteColour =
							ImGui::ColorConvertFloat4ToU32(ImVec4(tint.x, tint.y, tint.z, 0.92f));
						const ImU32 shade = ImGui::ColorConvertFloat4ToU32(
							ImVec4(tint.x * 0.55f, tint.y * 0.55f, tint.z * 0.55f, 0.92f)
						);
						glm::vec2 at{};
						float radius = 0.0f;
						if (panel.ProjectSphere(remote.Position, 0.75f, at, radius)) {
							radius = std::clamp(radius, 5.0f, 80.0f);
							const ImVec2 point(at.x, at.y);
							list->AddCircleFilled(point, radius, shade, 24);
							list->AddCircleFilled(
								ImVec2(point.x - radius * 0.15f, point.y - radius * 0.15f),
								radius * 0.8f,
								remoteColour,
								24
							);
							list->AddCircleFilled(
								ImVec2(point.x - radius * 0.35f, point.y - radius * 0.38f),
								radius * 0.22f,
								IM_COL32(255, 255, 255, 170),
								12
							);
							list->AddCircle(point, radius, IM_COL32(0, 0, 0, 200), 24, 1.0f);

							const char *name =
								remote.DisplayName.empty() ? "Studio" : remote.DisplayName.c_str();
							const ImVec2 text = ImGui::CalcTextSize(name);
							const ImVec2 tagMin(
								point.x - text.x * 0.5f - 4.0f, point.y - radius - text.y - 8.0f
							);
							const ImVec2 tagMax(point.x + text.x * 0.5f + 4.0f, point.y - radius - 4.0f);
							list->AddRectFilled(tagMin, tagMax, IM_COL32(0, 0, 0, 200));
							list->AddRect(tagMin, tagMax, remoteColour);
							list->AddText(
								ImVec2(tagMin.x + 4.0f, tagMin.y + 2.0f), IM_COL32(255, 255, 255, 255), name
							);
						}

						if (remote.Selection.empty()) continue;
						Universe->Enter(shown, [&](Store &store) {
							const Entity selected = ResolvePath(store, remote.Selection);
							const auto *transform = store.Get<engine::scene::Transform>(selected);
							const auto *bounds = store.Get<engine::scene::Bounds>(selected);
							glm::vec2 minimum{};
							glm::vec2 maximum{};
							if (transform != nullptr && bounds != nullptr &&
								ProjectBoxBounds(
									panel, transform->Frame, bounds->HalfExtent, minimum, maximum
								)) {
								list->AddRect(
									ImVec2(minimum.x, minimum.y),
									ImVec2(maximum.x, maximum.y),
									remoteColour,
									0.0f,
									0,
									1.5f
								);
							}
						});
					}
				}

				list->PopClipRect();
			}
		}
	}

	bool Editor::SelectionCentre(WorldId world, Vector3 &centre) {
		if (Selection.empty() || !world.IsValid() || Universe == nullptr) {
			return false;
		}

		Vector3 total;
		size_t counted = 0;

		const std::vector<Entity> selected = Selection;
		Universe->Enter(world, [&](Store &store) {
			for (const Entity instance : selected) {
				if (!store.Alive(instance)) {
					continue;
				}
				if (const auto *transform = store.Get<engine::scene::Transform>(instance)) {
					total = total + transform->Frame.Position;
					counted++;
				}
			}
		});

		if (counted == 0) {
			return false;
		}

		centre = total * (1.0f / static_cast<float>(counted));
		return true;
	}

	void Editor::DrawCursor(size_t viewport, const PanelProjection &panel) {
		if (!ShowCursor || !panel.IsValid()) {
			return;
		}

		OverlaySlot &slot = Overlays[viewport];
		if (slot.List == nullptr) {
			return;
		}

		glm::vec2 screen;
		if (!panel.WorldToPanel(CursorPosition, screen)) {
			return;
		}

		const ImVec2 at(screen.x, screen.y);
		const float size = 10.0f * Settings.Scale;
		slot.List->AddLine(
			ImVec2(at.x - size, at.y), ImVec2(at.x + size, at.y), IM_COL32(255, 190, 60, 255), 2.0f
		);
		slot.List->AddLine(
			ImVec2(at.x, at.y - size), ImVec2(at.x, at.y + size), IM_COL32(255, 190, 60, 255), 2.0f
		);
		slot.List->AddCircle(at, size * 0.7f, IM_COL32(255, 190, 60, 255), 16, 1.0f);
	}

	void Editor::DrawDirectionGizmo(size_t viewport, const PanelProjection &panel) {
		if (!ShowDirectionGizmo) {
			return;
		}
		OverlaySlot &slot = Overlays[viewport];
		ImDrawList *list = slot.List;
		if (list == nullptr) {
			return;
		}

		const ViewportDirectionControls controls =
			ResolveViewportDirectionControls(slot.X, slot.Y, slot.Width, Settings.Scale);
		const float radius = controls.Radius;
		const ImVec2 centre(controls.CentreX, controls.CentreY);
		const ImVec2 mouse = ImGui::GetIO().MousePos;
		// A menu or a floating panel in front of the picture takes the pointer.
		const bool pointed = PanelHovered(viewport);
		const bool hovered = pointed && controls.GimbalContains(mouse.x, mouse.y);
		const char *refusal = TurnRefusal(viewport);

		// The axes of the camera the picture was made with, which may be a client's.
		const CFrame &rotation = panel.CameraFrame;
		const Vector3 axes[3] = {
			Vector3{1.0f, 0.0f, 0.0f}, Vector3{0.0f, 1.0f, 0.0f}, Vector3{0.0f, 0.0f, 1.0f}
		};
		// Dim where a click turns nothing.
		const int alpha = refusal == nullptr ? 255 : 130;
		const ImU32 colours[3] = {
			IM_COL32(220, 80, 85, alpha), IM_COL32(115, 215, 105, alpha), IM_COL32(85, 130, 235, alpha)
		};
		const char labels[3] = {'X', 'Y', 'Z'};
		int nearestAxis = -1;
		float nearestDistance = radius * radius;
		int nearestSign = 1;

		for (int axis = 0; axis < 3; axis++) {
			const float horizontal = axes[axis].Dot(rotation.RightVector());
			const float vertical = -axes[axis].Dot(rotation.UpVector());
			const ImVec2 endpoint(centre.x + horizontal * radius, centre.y + vertical * radius);
			list->AddLine(centre, endpoint, colours[axis], 2.0f * Settings.Scale);
			list->AddCircleFilled(endpoint, 4.0f * Settings.Scale, colours[axis]);
			list->AddText(
				ImVec2(endpoint.x + 5.0f, endpoint.y - 7.0f), colours[axis], &labels[axis], &labels[axis] + 1
			);

			if (!hovered) {
				continue;
			}
			const ImVec2 delta(mouse.x - endpoint.x, mouse.y - endpoint.y);
			const float distance = delta.x * delta.x + delta.y * delta.y;
			if (distance < nearestDistance) {
				nearestAxis = axis;
				nearestDistance = distance;
				nearestSign = 1;
			}

			const ImVec2 opposite(centre.x - horizontal * radius, centre.y - vertical * radius);
			const ImVec2 oppositeDelta(mouse.x - opposite.x, mouse.y - opposite.y);
			const float oppositeDistance =
				oppositeDelta.x * oppositeDelta.x + oppositeDelta.y * oppositeDelta.y;
			if (oppositeDistance < nearestDistance) {
				nearestAxis = axis;
				nearestDistance = oppositeDistance;
				nearestSign = -1;
			}
		}

		list->AddCircle(centre, radius, IM_COL32(180, 180, 180, 180), 24, 1.0f * Settings.Scale);

		// One button of the column, lit while on. True on the frame it is pressed: this overlay
		// owns the click, so the viewport must not also select what is under the button.
		const auto button = [&](const char *label, float top, bool on, const char *hint) {
			const float bottom = top + controls.WireframeBottom - controls.WireframeTop;
			const bool over = pointed && mouse.x >= controls.WireframeLeft &&
							  mouse.x <= controls.WireframeRight && mouse.y >= top && mouse.y <= bottom;
			const ImVec2 minimum(controls.WireframeLeft, top);
			const ImVec2 maximum(controls.WireframeRight, bottom);
			list->AddRectFilled(
				minimum,
				maximum,
				on ? engine::ui::AccentColour() : IM_COL32(0, 0, 0, 220),
				3.0f * Settings.Scale
			);
			list->AddRect(
				minimum,
				maximum,
				over ? IM_COL32(255, 255, 255, 255) : IM_COL32(155, 155, 155, 220),
				3.0f * Settings.Scale
			);
			const ImVec2 size = ImGui::CalcTextSize(label);
			list->AddText(
				ImVec2((minimum.x + maximum.x - size.x) * 0.5f, (minimum.y + maximum.y - size.y) * 0.5f),
				IM_COL32(255, 255, 255, 255),
				label
			);
			if (!over) return false;
			ImGui::SetTooltip("%s", hint);
			if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left)) return false;
			PendingPick.Wanted = false;
			SurfaceGesture = ViewportGesture{};
			return true;
		};
		const bool wireframe = Renderer.Wireframe();
		if (button("Wireframe", controls.WireframeTop, wireframe, "Draw every viewport as triangle edges.")) {
			Renderer.SetWireframe(!wireframe);
			return;
		}
		const ViewportFlatness &flatness = FlatnessOf(viewport);
		if (button(
				"Orthographic",
				controls.FlatTop,
				flatness.Flat,
				flatness.Flat && flatness.SizedByPlayer
					? "Draw without perspective. The game's own zoom sets the size."
					: "Draw without perspective. The wheel zooms."
			)) {
			SetViewportFlat(viewport, !flatness.Flat);
			return;
		}
		if (hovered && refusal != nullptr) {
			ImGui::SetTooltip("%s", refusal);
			return;
		}
		if (nearestAxis < 0 || !ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
			return;
		}

		// The direction control owns this click, so it must not also become a
		// world pick when the overlay pass drains the pending surface action.
		PendingPick.Wanted = false;
		SurfaceGesture = ViewportGesture{};
		ViewportState *view = ExtraAt(viewport);
		const CFrame &frame = view != nullptr ? view->Frame : CameraFrame;
		// Turning goes back to the panel's own camera, as flying does.
		if (Entity &follow = view != nullptr ? view->Follow : FollowCamera; follow != NULL_ENTITY) {
			follow = NULL_ENTITY;
			Say("back to the editor camera");
		}
		const Vector3 direction = axes[nearestAxis] * static_cast<float>(nearestSign);
		const CFrame snapped = SnapViewportCameraDirection(frame, direction);
		const Vector3 angles = snapped.ToAngles();
		if (view != nullptr) {
			view->Frame = snapped;
			view->Yaw = angles.Y;
			view->Pitch = angles.X;
		} else {
			CameraFrame = snapped;
			CameraYaw = angles.Y;
			CameraPitch = angles.X;
		}
		if (ImGui::GetIO().KeyShift) {
			DirectionLocked = true;
		}
	}

	bool Editor::DrawGizmo(size_t viewport, const PanelProjection &panel) {
		const WorldId world = ViewportWorld(viewport);
		if (Dragging.Axis >= 0 && Dragging.Viewport == viewport &&
			(world != Dragging.World || SelectionWorld != Dragging.World || Selection != Dragging.Selection ||
			 !GizmoDragStoreMatches())) {
			CancelGizmoDrag();
		}
		if (world != SelectionWorld) {
			return false;
		}

		Vector3 centre;
		if (!SelectionCentre(world, centre)) {
			return false;
		}

		OverlaySlot &slot = Overlays[viewport];
		ImDrawList *list = slot.List;

		// **The handle length is in pixels, not metres.** A fixed world length
		// is a gizmo that fills the screen up close and vanishes at distance,
		// which is the one thing a manipulator must not do. Scaling by the
		// distance to the eye keeps it the same size on screen.
		const float distance = panel.DistanceTo(centre);
		const float length = std::max(distance * 0.12f, 0.001f);

		static constexpr Vector3 AXES[3] = {
			Vector3{1.0f, 0.0f, 0.0f}, Vector3{0.0f, 1.0f, 0.0f}, Vector3{0.0f, 0.0f, 1.0f}
		};
		static constexpr ImU32 COLOURS[3] = {
			IM_COL32(220, 80, 85, 255), IM_COL32(115, 215, 105, 255), IM_COL32(85, 130, 235, 255)
		};

		glm::vec2 origin{};
		const bool originVisible = panel.WorldToPanel(centre, origin);

		const ImVec2 mouse = ImGui::GetIO().MousePos;
		const glm::vec2 cursor(mouse.x, mouse.y);

		int hovered = -1;
		int hoveredSign = 1;
		constexpr float GRAB_PIXELS = 8.0f;
		constexpr ImU32 LIT = IM_COL32(255, 235, 140, 255);

		// **The mode is the drag's, not the toolbar's, once a drag is under
		// way.** Changing tool mid-drag would otherwise turn a move into a
		// rotation halfway through, applied against frames captured for the
		// other operation.
		const ToolMode mode = Dragging.Axis >= 0 ? Dragging.Mode : CurrentTool;

		if (mode == ToolMode::None || mode == ToolMode::Select || mode == ToolMode::Brush ||
			mode == ToolMode::Sculpt || mode == ToolMode::PaintMask) {
			return false;
		}

		// **Every ray measurement is made from where the drag began, not from
		// where the selection is now.** `Grabbed` is a distance along the axis
		// from the centre at grab time, and a live centre has already moved by
		// the delta being applied - so the next frame measures nothing, puts
		// everything back, and the frame after measures the full delta again.
		// That is the flicker between the old and the new position, and this
		// line is the fix. See `GizmoDrag::Centre`.
		const bool holding = Dragging.Axis >= 0 && Dragging.Viewport == viewport;
		const Vector3 anchor = holding ? Dragging.Centre : centre;

		// **Two arms per axis since v0.13.** One arm is a handle you cannot
		// reach from half the angles a person orbits to: the negative side of
		// the part faces you and there is nothing on it to grab. Both arms of a
		// move do the same thing - the delta is measured along the axis either
		// way - and both arms of a scale differ only in which face grows, which
		// is what `GizmoDrag::Sign` carries.
		//
		// A rotate ring is already both-sided, so it takes none of this.
		static constexpr int SIDES = 2;
		static constexpr float SIGN_OF[SIDES] = {1.0f, -1.0f};

		glm::vec2 tips[3][SIDES]{};
		bool tipVisible[3][SIDES]{};

		// **A rotate gizmo is a ring, so it is hit-tested as one.** Sharing the
		// axis-line test would put the grab region down the middle of the ring
		// rather than on it, which is the one place a person will not click.
		const bool ring = mode == ToolMode::Rotate;

		// The ring's points, kept so the hover test and the drawing agree
		// exactly rather than being computed twice from the same formula.
		constexpr int RING_STEPS = 48;
		std::vector<glm::vec2> ringPoints[3];

		for (int axis = 0; axis < 3; axis++) {
			if (ring) {
				// Two perpendiculars to the axis, so the circle can be walked.
				const Vector3 normal = AXES[axis];
				const Vector3 first = AXES[(axis + 1) % 3];
				const Vector3 second = AXES[(axis + 2) % 3];

				ringPoints[axis].reserve(RING_STEPS + 1);
				for (int step = 0; step <= RING_STEPS; step++) {
					const float angle =
						6.2831853f * static_cast<float>(step) / static_cast<float>(RING_STEPS);
					const Vector3 at =
						centre + first * (std::cos(angle) * length) + second * (std::sin(angle) * length);

					glm::vec2 screen{};
					if (panel.WorldToPanel(at, screen)) {
						ringPoints[axis].push_back(screen);
					}
				}
				(void)normal;
				continue;
			}

			for (int side = 0; side < SIDES; side++) {
				tipVisible[axis][side] =
					panel.WorldToPanel(centre + AXES[axis] * (length * SIGN_OF[side]), tips[axis][side]);
			}
		}

		// --- what the cursor is over ------------------------------------------

		if (Dragging.Axis < 0) {
			for (int axis = 0; axis < 3; axis++) {
				if (ring) {
					for (const glm::vec2 &point : ringPoints[axis]) {
						const glm::vec2 gap = cursor - point;
						if (std::sqrt(gap.x * gap.x + gap.y * gap.y) <= GRAB_PIXELS) {
							hovered = axis;
							hoveredSign = 1;
							break;
						}
					}
					continue;
				}

				for (int side = 0; side < SIDES; side++) {
					if (!originVisible || !tipVisible[axis][side]) {
						continue;
					}

					// Distance from the cursor to the handle's screen segment. A
					// screen-space test rather than a world one, because the
					// thing being clicked is a line on the screen.
					const glm::vec2 along = tips[axis][side] - origin;
					const float lengthSquared = along.x * along.x + along.y * along.y;
					if (lengthSquared < 1.0f) {
						continue;
					}

					const glm::vec2 toCursor = cursor - origin;
					const float t =
						std::clamp((toCursor.x * along.x + toCursor.y * along.y) / lengthSquared, 0.0f, 1.0f);
					const glm::vec2 nearest = origin + along * t;
					const glm::vec2 gap = cursor - nearest;

					if (std::sqrt(gap.x * gap.x + gap.y * gap.y) <= GRAB_PIXELS) {
						hovered = axis;
						hoveredSign = static_cast<int>(SIGN_OF[side]);
					}
				}
			}
		}

		// --- the handles -------------------------------------------------------

		for (int axis = 0; axis < 3; axis++) {
			// The ring has no arms, so it is lit as a whole.
			const bool lit = Dragging.Axis == axis || (Dragging.Axis < 0 && hovered == axis);
			const ImU32 colour = lit ? LIT : COLOURS[axis];

			if (ring) {
				if (ringPoints[axis].size() > 1) {
					list->AddPolyline(
						reinterpret_cast<const ImVec2 *>(ringPoints[axis].data()),
						static_cast<int>(ringPoints[axis].size()),
						colour,
						ImDrawFlags_None,
						lit ? 3.5f : 2.0f
					);
				}
				continue;
			}

			for (int side = 0; side < SIDES; side++) {
				if (!originVisible || !tipVisible[axis][side]) {
					continue;
				}

				// **Lit per arm, not per axis.** Both arms of an axis do the
				// same thing to a move, but the one under the cursor is the one
				// a person is about to take hold of - and for a scale in
				// `ScaleSide::Side` they genuinely differ, so highlighting the
				// pair would be the manipulator lying about which face grows.
				const int sign = static_cast<int>(SIGN_OF[side]);
				const bool armLit = Dragging.Axis == axis
										? Dragging.Sign == sign
										: (Dragging.Axis < 0 && hovered == axis && hoveredSign == sign);
				const ImU32 armColour = armLit ? LIT : COLOURS[axis];

				const glm::vec2 &tip = tips[axis][side];
				list->AddLine(
					ImVec2(origin.x, origin.y), ImVec2(tip.x, tip.y), armColour, armLit ? 4.0f : 2.5f
				);

				// **A cube for scale, a dot for move**, so the two modes are
				// told apart by their shape rather than only by which button is
				// lit.
				if (mode == ToolMode::Scale) {
					const float half = armLit ? 5.5f : 4.0f;
					list->AddRectFilled(
						ImVec2(tip.x - half, tip.y - half), ImVec2(tip.x + half, tip.y + half), armColour
					);
				} else {
					list->AddCircleFilled(ImVec2(tip.x, tip.y), armLit ? 5.5f : 4.0f, armColour);
				}
			}
		}

		// --- the drag ---------------------------------------------------------

		// **Built only when something below will read it.** `PanelToRay`
		// inverts the matrix, and `Projection.cpp` declines to cache that
		// inverse on the grounds that a panel issues one ray per click rather
		// than one per pixel - which was true of the ray's *consumers* and not
		// of this line, which ran every frame for every panel with a selection
		// in it. The guard is what makes the premise hold again.
		//
		// It is strictly wider than the two branches that use `ray`: the grab
		// below needs `hovered >= 0`, and the live drag needs
		// `Dragging.Axis >= 0`. Neither can run with this false, so the
		// degenerate default is never read.
		Ray ray;
		if (Dragging.Axis >= 0 || hovered >= 0) {
			ray = panel.PanelToRay(cursor);
		}

		if (Dragging.Axis < 0 && hovered >= 0 && !ViewControlHeld &&
			ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
			// Along the ray to the turning plane, or along the axis to the handle.
			const std::optional<float> reached = mode == ToolMode::Rotate
													 ? AimAtPlane(ray, centre, AXES[hovered])
													 : segments::ClosestOnLine(centre, AXES[hovered], ray);

			if (reached) {
				Dragging = GizmoDrag{};
				Dragging.Axis = hovered;
				Dragging.Sign = hoveredSign;
				Dragging.Viewport = viewport;
				Dragging.World = world;
				Dragging.Selection = Selection;
				Dragging.Grabbed = *reached;
				Dragging.GrabbedPoint = ray.PointAt(*reached);
				Dragging.Centre = centre;
				Dragging.Mode = mode;

				// **Ctrl scales from the centre, and it is a modifier rather
				// than a second preference.** `ScaleSide` already carried
				// `Both`, so symmetric scaling existed and the only way to reach
				// it was to go and change a setting - which is the wrong shape
				// for something wanted for one drag and not the next.
				//
				// `BothHalf` rather than `Both`, because that is the one whose
				// *size* lands on the snap step: `Both` moves each face by the
				// increment so the part grows by twice it, which makes a
				// snapped drag produce sizes off the grid. `Config.hpp` states
				// both, and this picks the one a person dragging with snap on
				// means.
				//
				// **Inverts rather than sets**, so somebody who has made
				// centre-scaling their default still has a modifier: it gives
				// them the single face back.
				//
				// Read once, at the grab. A modifier sampled every frame would
				// change what a drag means half way through it, and the
				// increment already applied would have been applied the other
				// way.
				const bool centred = ScaleSides != ScaleSide::Side;
				const bool wantsCentre = ImGui::GetIO().KeyCtrl ? !centred : centred;
				Dragging.Sides = wantsCentre ? ScaleSide::BothHalf : ScaleSide::Side;
				Dragging.Pivots = PivotEditing && mode != ToolMode::Scale;

				Universe->Enter(world, [&](Store &store) {
					Dragging.StoreIdentity = store.Identity();
					for (const Entity instance : Selection) {
						if (!store.Alive(instance)) {
							continue;
						}
						if (const auto *transform = store.Get<engine::scene::Transform>(instance)) {
							Dragging.Instances.push_back(instance);
							Dragging.Before.push_back(transform->Frame);

							const auto *bounds = store.Get<engine::scene::Bounds>(instance);
							Dragging.BeforeSize.push_back(bounds != nullptr ? bounds->HalfExtent : Vector3{});

							const auto *pivot = store.Get<engine::scene::Pivot>(instance);
							Dragging.BeforePivot.push_back(pivot != nullptr ? pivot->Offset : CFrame{});
						}
					}
				});
			}
		}

		if (Dragging.Axis >= 0 && Dragging.Viewport == viewport) {
			if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
				const Vector3 axis = AXES[Dragging.Axis];

				float delta = 0.0f;
				float radians = 0.0f;
				bool tracking = false;
				bool resolved = false;

				if (Dragging.Mode == ToolMode::Rotate) {
					if (const auto along = AimAtPlane(ray, anchor, axis)) {
						const Vector3 now = ray.PointAt(*along);
						resolved = true;
						// The signed angle between where the drag began on this
						// plane and where the cursor is now, measured about the
						// axis. `atan2` of the cross onto the axis against the
						// dot is the branch-free version, and it is the one that
						// keeps working past a quarter turn.
						const Vector3 from = (Dragging.GrabbedPoint - anchor).Unit();
						const Vector3 to = (now - anchor).Unit();

						const Vector3 crossed = from.Cross(to);
						radians = std::atan2(crossed.Dot(axis), from.Dot(to));

						if (SnapEnabled && SnapDegrees > 0.0f) {
							const float step = SnapDegrees * 0.0174532925f;
							radians = std::round(radians / step) * step;
						}

						tracking = std::abs(radians) > 0.0001f;
					}
				} else {
					// The axis point closest to the eye ray, which unlike the one
					// nearest on screen does not drift as the camera turns.
					if (const auto now = segments::ClosestOnLine(anchor, axis, ray)) {
						resolved = true;
						delta = *now - Dragging.Grabbed;

						if (SnapEnabled && SnapDistance > 0.0f) {
							delta = std::round(delta / SnapDistance) * SnapDistance;
						}

						tracking = std::abs(delta) > 0.0001f;
					}
				}

				if (resolved && (tracking || Dragging.Moved)) {
					// Returning to the grab point must restore the captured state.
					// An unresolved ray leaves the last valid placement untouched.
					if (!tracking) {
						delta = 0.0f;
						radians = 0.0f;
					}
					Dragging.Moved = tracking;

					// **Applied from the frames captured on grab**, not
					// accumulated onto the live ones. Accumulating drifts,
					// because each frame's delta is computed against a
					// centre that the previous frame already moved.
					Universe->Enter(world, [&](Store &store) {
						for (size_t index = 0; index < Dragging.Instances.size(); index++) {
							const Entity instance = Dragging.Instances[index];
							if (!store.Alive(instance)) {
								continue;
							}

							const auto *transform = store.Get<engine::scene::Transform>(instance);
							if (transform == nullptr) {
								continue;
							}

							// **Rotation is carried through from the frame
							// captured on grab, not from the live one.** A
							// translate gizmo must not touch orientation,
							// and rebuilding the frame from a position
							// alone would quietly reset it.
							// **A pivot edit moves the handle and leaves the
							// part exactly where it is**, which is the whole
							// point of the mode: a door whose hinge is in the
							// wrong place is fixed by moving the hinge, and an
							// editor that moved the door with it would leave the
							// author where they started.
							//
							// The delta is in world space and `Pivot::Offset` is
							// in the part's own, so it is carried across by the
							// frame the part was grabbed at. `PivotOf` composes
							// them the same way round.
							if (Dragging.Pivots) {
								const CFrame &frame = Dragging.Before[index];
								const CFrame &was = Dragging.BeforePivot[index];

								CFrame offset = was;
								if (Dragging.Mode == ToolMode::Move) {
									// The world delta carried into the part's own
									// frame, so dragging the X handle moves the
									// pivot along the world X whatever the part
									// is turned to. A *vector* rather than a
									// point: a translation has no origin.
									offset.Position =
										was.Position + frame.Inverse().VectorToWorldSpace(axis * delta);
								} else if (tracking) {
									// **About the pivot's own position, not the
									// selection's centre.** A move gizmo swings a
									// group because that is what turning a group
									// means; a pivot orbiting the group would put
									// the hinge somewhere nobody pointed at.
									//
									// The axis is a world one, so it is carried
									// into the part's frame the same way the
									// translation is.
									const Vector3 local = frame.Inverse().VectorToWorldSpace(axis).Unit();
									const glm::quat spin =
										glm::angleAxis(radians, glm::vec3(local.X, local.Y, local.Z));

									offset = CFrame(was.Position) * CFrame(Vector3{}, spin) *
											 CFrame(was.Position).Inverse() * was;
								}

								(void)store.SetPropertyAuthored(
									instance, engine::core::Name("PivotOffset"), &offset, sizeof(offset)
								);
								continue;
							}

							engine::scene::Transform moved = *transform;
							moved.Frame = Dragging.Before[index];

							switch (Dragging.Mode) {
							case ToolMode::Move:
								moved.Frame.Position = Dragging.Before[index].Position + axis * delta;
								break;

							case ToolMode::Rotate: {
								if (!tracking) break;
								// **About the selection's centre, not each
								// instance's own origin.** Turning a group has
								// to swing it, and rotating every member in
								// place would leave the group's shape unchanged
								// while every part spun.
								//
								// Translate to the centre, turn, translate back
								// - which is the composition, written out,
								// rather than a position and an orientation
								// computed separately and hoped to agree.
								const glm::quat spin =
									glm::angleAxis(radians, glm::vec3(axis.X, axis.Y, axis.Z));

								const CFrame turn =
									CFrame(anchor) * CFrame(Vector3{}, spin) * CFrame(anchor).Inverse();

								moved.Frame = turn * Dragging.Before[index];
								break;
							}

							case ToolMode::Scale: {
								// Grows along the axis, from the size captured
								// on grab. Clamped above zero: a part with a
								// negative half-extent is inside out.
								const Vector3 was = Dragging.BeforeSize[index];
								if (was.X <= 0.0f && was.Y <= 0.0f && was.Z <= 0.0f) {
									break;
								}

								// **Outward, whichever arm was grabbed.**
								// `delta` is measured along the positive axis,
								// so pulling the negative handle away from the
								// part is a negative delta and the same outward
								// motion. Multiplying by the sign turns both
								// into "how much bigger".
								const float growth = delta * static_cast<float>(Dragging.Sign);

								// How much the stored *half*-extent gains. The
								// three modes differ only here, and each is one
								// line, which is the argument for a list over
								// three code paths.
								float gain = 0.0f;
								switch (Dragging.Sides) {
								case ScaleSide::Side:
									// One face moves by `growth`, so the half
									// gains half of it - and the centre has to
									// move the same amount, or the other face
									// would move too. That shift is applied
									// below.
									gain = growth * 0.5f;
									break;

								case ScaleSide::Both:
									// Both faces move by `growth`, so the part
									// gains twice it and stays put.
									gain = growth;
									break;

								case ScaleSide::BothHalf:
									// Both faces move by half of `growth`. The
									// part gains exactly `growth` and stays
									// put, which is what a snapped drag wants:
									// the size lands on the step rather than on
									// twice it.
									gain = growth * 0.5f;
									break;
								}

								const float wasHalf = Dragging.Axis == 0   ? was.X
													  : Dragging.Axis == 1 ? was.Y
																		   : was.Z;

								// **The clamp decides the shift too.** A part
								// driven down onto the floor size would
								// otherwise go on sliding while its size stood
								// still, which is a face moving through the one
								// it is supposed to be anchored to.
								constexpr float SMALLEST_HALF = 0.01f;
								const float nowHalf =
									tracking ? std::max(wasHalf + gain, SMALLEST_HALF) : wasHalf;
								const float applied = nowHalf - wasHalf;

								Vector3 grown = was;
								if (Dragging.Axis == 0) {
									grown.X = nowHalf;
								} else if (Dragging.Axis == 1) {
									grown.Y = nowHalf;
								} else {
									grown.Z = nowHalf;
								}

								// **Along the part's own axis, not the world
								// one.** The size that changed is a local
								// component - `grown.X` is the part's X however
								// it is turned - so the centre has to move
								// along the same local direction or a rotated
								// part would slide sideways as it grew.
								if (Dragging.Sides == ScaleSide::Side) {
									const Vector3 out =
										Dragging.Before[index].VectorToWorldSpace(axis).Unit();
									moved.Frame.Position =
										Dragging.Before[index].Position +
										out * (applied * static_cast<float>(Dragging.Sign));
								}

								// **Through the property, not onto the component.**
								// This wrote `Bounds` directly, and `Size` is
								// declared as writing `Bounds` *and* `Collider` -
								// `scene::SizeProperty` says why in as many
								// words: a setter that moves only the first
								// leaves a part drawn at one size and collided at
								// another, and nothing reports it. Dragging the
								// scale gizmo was the one caller that bypassed
								// it, so a part resized in the editor kept the
								// hitbox it was created with.
								//
								// `Size` is the full extent over a stored half,
								// which is the same conversion the undo command
								// below makes - and making both go through the
								// property is what keeps them one answer.
								const Vector3 full = grown * 2.0f;
								(void)store.SetPropertyAuthored(
									instance, engine::core::Name("Size"), &full, sizeof(full)
								);
								break;
							}

							case ToolMode::Select:
							case ToolMode::PaintMask:
							case ToolMode::None:
							case ToolMode::Brush:
							case ToolMode::Sculpt:
								break;
							}

							// **A one-sided scale writes both.** It is the
							// only drag that changes a size *and* a placement,
							// because holding the far face still while the near
							// one moves is exactly a centre that moves by half
							// of what the size gained.
							if (Dragging.Mode != ToolMode::Scale || Dragging.Sides == ScaleSide::Side) {
								store.Set<engine::scene::Transform>(instance, moved);
							}
						}
					});
				}
			} else {
				// Released. One command for the whole drag, and only when it
				// actually moved something - see `GizmoDrag`.
				if (Dragging.Moved && Commands != nullptr) {
					// **Which property the command names has to match what the
					// drag changed.** A scale that recorded a `CFrame` would
					// undo by restoring a position nothing had moved, and leave
					// the size it actually changed exactly where it was - an
					// undo that reports success and reverses nothing.
					const bool scaling = Dragging.Mode == ToolMode::Scale;
					const engine::core::Name property(
						Dragging.Pivots ? "PivotOffset" : (scaling ? "Size" : "CFrame")
					);
					const char *what = Dragging.Pivots					   ? "Edit Pivot"
									   : scaling						   ? "Resize"
									   : Dragging.Mode == ToolMode::Rotate ? "Rotate"
																		   : "Move";

					// **One waypoint for the whole drag.** Without this each
					// property recorded is its own undo step, so dragging five
					// parts took five presses of Ctrl+Z to put back - and a
					// one-sided resize, which writes a size *and* a placement
					// for every part, took ten. A drag is one action to the
					// person who made it.
					//
					// A recording that could not be opened is a plugin holding
					// one; the commands still record, just ungrouped, which is
					// exactly what happened before this line existed. Refusing
					// to record the drag at all would be a worse answer to
					// somebody else's bookkeeping.
					const std::optional<std::string> group = Commands->TryBeginRecording(what, what);

					// A one-sided resize moves the centre to hold the far face
					// still, so the placement changed too and has to be part of
					// the same step.
					const bool alsoMoved = scaling && Dragging.Sides == ScaleSide::Side;

					Universe->Enter(world, [&](Store &store) {
						for (size_t index = 0; index < Dragging.Instances.size(); index++) {
							const Entity instance = Dragging.Instances[index];
							if (!store.Alive(instance)) {
								continue;
							}

							engine::game::PropertyValue before;
							engine::game::PropertyValue after;

							if (scaling) {
								const auto *bounds = store.Get<engine::scene::Bounds>(instance);
								if (bounds == nullptr) {
									continue;
								}

								// `Size` is the full extent and `Bounds` holds
								// the half, which is the conversion
								// `scene::Part` already makes - recording the
								// half under the full name would halve the part
								// on undo.
								before.Type = engine::ecs::PropertyType::Vector3;
								before.Vector3 = Dragging.BeforeSize[index] * 2.0f;

								after.Type = engine::ecs::PropertyType::Vector3;
								after.Vector3 = bounds->HalfExtent * 2.0f;
							} else if (Dragging.Pivots) {
								const auto *pivot = store.Get<engine::scene::Pivot>(instance);
								if (pivot == nullptr) {
									continue;
								}

								before.Type = engine::ecs::PropertyType::CFrame;
								before.CFrame = Dragging.BeforePivot[index];

								after.Type = engine::ecs::PropertyType::CFrame;
								after.CFrame = pivot->Offset;
							} else {
								const auto *transform = store.Get<engine::scene::Transform>(instance);
								if (transform == nullptr) {
									continue;
								}

								before.Type = engine::ecs::PropertyType::CFrame;
								before.CFrame = Dragging.Before[index];

								after.Type = engine::ecs::PropertyType::CFrame;
								after.CFrame = transform->Frame;
							}

							Commands->RecordProperty(world, instance, property, before, after, what);

							if (!alsoMoved) {
								continue;
							}

							const auto *transform = store.Get<engine::scene::Transform>(instance);
							if (transform == nullptr) {
								continue;
							}

							engine::game::PropertyValue wasFrame;
							wasFrame.Type = engine::ecs::PropertyType::CFrame;
							wasFrame.CFrame = Dragging.Before[index];

							engine::game::PropertyValue isFrame;
							isFrame.Type = engine::ecs::PropertyType::CFrame;
							isFrame.CFrame = transform->Frame;

							Commands->RecordProperty(
								world, instance, engine::core::Name("CFrame"), wasFrame, isFrame, what
							);
						}
					});

					if (group) {
						Commands->FinishRecording(*group, FinishOperation::Commit);
					}

					MarkModified();
				}

				Dragging = GizmoDrag{};
			}
		}

		// A click on a handle is not a click on the world behind it.
		return hovered >= 0 || Dragging.Axis >= 0;
	}

	namespace {
		// Where a ray that enters a part's box at `boxed` meets the part as it is
		// drawn, or nothing where it only crosses the empty space of the box.
		//
		// The box alone is not enough: that of a hilly ground holds the air over its
		// hollows, and with the eye in there every click would pick the ground, the
		// ones at the sky and at the trees included.
		std::optional<engine::core::math::raycast::Hit> MeetDrawn(
			const Store &store,
			Entity part,
			const Ray &ray,
			float reach,
			const engine::core::math::OrientedBox &box,
			const engine::core::math::raycast::Hit &boxed
		) {
			const bool inside = boxed.Distance <= 0.0f;
			const auto *visual = store.Get<engine::scene::Visual>(part);
			// A plain box is its own drawing, and a posed skin is not where its mesh is.
			if (!inside &&
				(visual == nullptr || !visual->Mesh.IsValid() || store.Has<engine::scene::Skeleton>(part)))
				return boxed;
			if (const auto front = engine::scene::RaycastSurface(store, ray, reach, part))
				return engine::core::math::raycast::Hit{true, front->Distance, front->Normal};
			// Drawn faces look outward, so an eye inside a closed room sees through it.
			if (inside) return std::nullopt;
			// From outside a sheet may show its back, which the ray meets the other way.
			const Ray local{
				box.Frame.PointToObjectSpace(ray.Origin), box.Frame.VectorToObjectSpace(ray.Direction)
			};
			const auto within = engine::core::math::raycast::BoxWindow(
				local, engine::core::AABB{-box.HalfExtent, box.HalfExtent}, reach
			);
			const Ray back{ray.PointAt(within.Exit), -ray.Direction};
			// A little more, because a flat sheet lies exactly where the ray enters.
			const float depth = (within.Exit - within.Entry) * 1.001f + 1e-3f;
			if (const auto behind = engine::scene::RaycastSurface(store, back, depth, part))
				return engine::core::math::raycast::Hit{
					true, within.Exit - behind->Distance, -behind->Normal
				};
			return std::nullopt;
		}
	}

	std::optional<engine::core::RayHit>
	Editor::RaycastWorld(WorldId world, const Ray &ray, std::span<const Entity> ignore) {
		if (!world.IsValid() || Universe == nullptr) {
			return std::nullopt;
		}

		// Built from what is drawable now. See the declaration for why this is
		// not the physics broadphase. Each proxy's box bounds the part; the
		// part's own frame and size sit beside it for the exact test.
		std::vector<engine::spatial::Proxy> proxies;
		std::vector<std::pair<engine::core::CFrame, engine::core::Vector3>> parts;
		std::optional<engine::core::RayHit> nearest;

		Universe->Enter(world, [&](Store &store) {
			store.Each<engine::scene::Transform, engine::scene::Bounds>(
				[&](Entity entity,
					const engine::scene::Transform &transform,
					const engine::scene::Bounds &bounds) {
					// **A locked part is left out of the grid rather than
					// filtered out of the hit**, which is the difference between
					// "cannot be picked" and "can be picked and is then
					// ignored": the second one still swallows the ray, so a
					// locked wall in front of the thing somebody wants would
					// make that thing unclickable too. Leaving it out lets the
					// ray carry on to whatever is behind it, which is what
					// locking a wall was for.
					//
					// A streaming region is left out for the same reason: it is
					// around what somebody wants to pick. The World Streaming
					// panel and the Explorer pick it.
					//
					// `Visual` rather than a set the editor keeps: locking is
					// authoring data that survives a save - see
					// `scene::Visual::Locked`.
					if (store.Has<engine::scene::StreamingRegion>(entity)) return;
					if (const auto *visual = store.Get<engine::scene::Visual>(entity);
						visual != nullptr && visual->Locked) {
						return;
					}

					// **The same argument, one door along.** A part being
					// dragged is left out rather than skipped in the hit,
					// because a part that swallowed its own ray would rest on
					// itself: the surface under the cursor would be the thing
					// in the author's hand, and it would never reach the floor.
					if (std::find(ignore.begin(), ignore.end(), entity) != ignore.end()) {
						return;
					}

					engine::spatial::Proxy proxy;
					proxy.Id = entity.Id;
					proxy.Bounds = OrientedBoxBounds(transform.Frame, bounds.HalfExtent);
					proxy.Layers = engine::spatial::LayerMask::All();
					proxies.push_back(proxy);
					parts.emplace_back(transform.Frame, bounds.HalfExtent);
				}
			);

			// One ray over boxes gathered for it: a straight pass. Building a grid
			// here spent over five million cell entries on a large imported map,
			// every time the cursor moved.
			//
			// **The part, not its bounding box.** The box of a rotated part reaches
			// past its corners, so a click in the empty space beside a diagonal
			// beam used to select the beam. A box the ray enters is tested again
			// in the part's own frame, where it is axis-aligned; the rotation keeps
			// the direction unit, so the distance needs no rescaling. What stands in
			// the box is met last, see `MeetDrawn`.
			const auto exact = [&](const engine::spatial::Proxy &proxy, float, float reach) {
				const auto &[frame, half] = parts[static_cast<size_t>(&proxy - proxies.data())];
				const engine::core::math::OrientedBox box{frame, half};
				const auto behind = [&](float distance) {
					return nearest && (distance > nearest->Distance ||
									   (distance == nearest->Distance && proxy.Id >= nearest->Id));
				};
				const auto boxed = engine::core::math::raycast::Box(ray, box, reach);
				if (!boxed.Touched || behind(boxed.Distance)) return reach;
				const auto hit = MeetDrawn(store, Entity(proxy.Id), ray, PICK_REACH, box, boxed);
				if (!hit || behind(hit->Distance)) return reach;
				nearest =
					engine::core::RayHit{proxy.Id, hit->Distance, ray.PointAt(hit->Distance), hit->Normal};
				return hit->Distance;
			};
			engine::spatial::CastRay(
				std::span<const engine::spatial::Proxy>{proxies},
				ray,
				PICK_REACH,
				engine::spatial::LayerMask::All(),
				exact
			);
		});
		return nearest;
	}

	bool Editor::DragOnSurface(size_t viewport, const PanelProjection &panel) {
		// **Select's own manipulation, and it needs no handles.** Every other
		// tool asks you to hit a line a few pixels wide; this one is the whole
		// part, which is how a person expects to move something in a picture of
		// a room. Roblox's drag, and the reason Select is not simply "no tool".
		const WorldId world = ViewportWorld(viewport);
		if (!world.IsValid() || Universe == nullptr) {
			if (SurfaceDragging.Active && SurfaceDragging.Viewport == viewport) CancelSurfaceDrag();
			return false;
		}

		const bool holding = SurfaceDragging.Active && SurfaceDragging.Viewport == viewport;
		const bool ownsGesture = SurfaceGesture.Active && SurfaceGesture.Viewport == viewport;
		if ((ownsGesture && SurfaceGesture.World != world) ||
			(holding && (SurfaceDragging.World != world || SelectionWorld != world ||
						 Selection != SurfaceDragging.Selection || !SurfaceDragStoreMatches()))) {
			CancelSurfaceDrag();
			return false;
		}

		// **Never while a handle is held.** A gizmo drag and a surface drag both
		// write placements, and two of them running against one selection is
		// two answers to where it is.
		if (!holding && (CurrentTool != ToolMode::Select || Dragging.Axis >= 0)) {
			return false;
		}

		const ImVec2 mouse = ImGui::GetIO().MousePos;
		const glm::vec2 cursor(mouse.x, mouse.y);

		// --- starting one ----------------------------------------------------

		if (!holding) {
			if (!ownsGesture || !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
				if (ownsGesture && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
					SurfaceGesture = ViewportGesture{};
				}
				return false;
			}
			const glm::vec2 delta = cursor - SurfaceGesture.Start;
			const float distance = glm::dot(delta, delta);
			const float threshold = std::max(ImGui::GetIO().MouseDragThreshold, 3.0f);
			if (ImGui::GetTime() - SurfaceGesture.StartedAt < 0.150 || distance < threshold * threshold) {
				return false;
			}
			SurfaceGesture.Dragging = true;
			if (!PanelHovered(viewport)) {
				return false;
			}

			const std::optional<engine::core::RayHit> grabbed =
				RaycastWorld(world, panel.PanelToRay(SurfaceGesture.Start), {});
			if (!grabbed) {
				return false;
			}

			const Entity taken(grabbed->Id);

			// **Dragging something unselected selects it first**, which is what
			// a person means by putting the pointer on a thing and pulling it.
			// Dragging something already in a selection moves the whole
			// selection, which is what they mean the rest of the time.
			if (SelectionWorld != world ||
				std::find(Selection.begin(), Selection.end(), taken) == Selection.end()) {
				Select(world, taken, false);
				SelectionAnchor = taken;
			}

			SurfaceDragging = SurfaceGrab{};
			SurfaceDragging.Viewport = viewport;
			SurfaceDragging.World = world;
			SurfaceDragging.Primary = taken;
			SurfaceDragging.Selection = Selection;

			Universe->Enter(world, [&](Store &store) {
				SurfaceDragging.StoreIdentity = store.Identity();
				for (const Entity instance : Selection) {
					if (!store.Alive(instance)) {
						continue;
					}
					if (const auto *visual = store.Get<engine::scene::Visual>(instance);
						visual != nullptr && visual->Locked)
						continue;
					if (const auto *transform = store.Get<engine::scene::Transform>(instance)) {
						SurfaceDragging.Instances.push_back(instance);
						SurfaceDragging.Before.push_back(transform->Frame);
					}
				}
			});

			if (SurfaceDragging.Instances.empty()) {
				SurfaceDragging = SurfaceGrab{};
				return false;
			}

			SurfaceDragging.Active = true;
			return true;
		}

		// --- releasing one ---------------------------------------------------

		if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
			if (SurfaceDragging.Moved && Commands != nullptr) {
				// One waypoint for the whole drag, exactly as the gizmo's
				// release does - a drag is one action to the person who made it
				// however many parts it carried.
				const std::optional<std::string> group = Commands->TryBeginRecording("Move", "Move");

				Universe->Enter(world, [&](Store &store) {
					for (size_t index = 0; index < SurfaceDragging.Instances.size(); index++) {
						const Entity instance = SurfaceDragging.Instances[index];
						const auto *transform = store.Get<engine::scene::Transform>(instance);
						if (!store.Alive(instance) || transform == nullptr) {
							continue;
						}

						engine::game::PropertyValue before;
						before.Type = engine::ecs::PropertyType::CFrame;
						before.CFrame = SurfaceDragging.Before[index];

						engine::game::PropertyValue after;
						after.Type = engine::ecs::PropertyType::CFrame;
						after.CFrame = transform->Frame;

						Commands->RecordProperty(
							world, instance, engine::core::Name("CFrame"), before, after, "Move"
						);
					}
				});

				if (group) {
					Commands->FinishRecording(*group, FinishOperation::Commit);
				}
				MarkModified();
			}

			SurfaceDragging = SurfaceGrab{};
			SurfaceGesture = ViewportGesture{};
			return false;
		}

		// --- carrying one ----------------------------------------------------

		const std::optional<engine::core::RayHit> resting =
			RaycastWorld(world, panel.PanelToRay(cursor), SurfaceDragging.Instances);
		if (!resting) {
			// **Nothing under the cursor leaves the selection where it is.** A
			// part dropped at some arbitrary distance down a ray pointed at the
			// sky is a part somebody then has to go and find; standing still is
			// the answer they can undo by moving the mouse back.
			return true;
		}

		const size_t primary = static_cast<size_t>(std::distance(
			SurfaceDragging.Instances.begin(),
			std::find(
				SurfaceDragging.Instances.begin(), SurfaceDragging.Instances.end(), SurfaceDragging.Primary
			)
		));
		if (primary >= SurfaceDragging.Instances.size()) {
			return true;
		}

		const CFrame &was = SurfaceDragging.Before[primary];

		Vector3 half;
		Universe->Enter(world, [&](Store &store) {
			if (const auto *bounds = store.Get<engine::scene::Bounds>(SurfaceDragging.Instances[primary])) {
				half = bounds->HalfExtent;
			}
		});

		// **The rotation is decided before the position, because the position
		// depends on it.** How far the box reaches toward the surface is a
		// function of which way it is turned, so aligning after placing would
		// leave the part hanging above a slope or buried in it.
		const glm::quat rotation = DragAligns ? AlignedTo(was, resting->Normal) : was.Rotation();

		const CFrame turned(was.Position, rotation);
		Vector3 position = resting->Position + resting->Normal * SupportAlong(turned, half, resting->Normal);

		// Snapping applies to where it lands, not to how far it travelled: a
		// drag has no origin to step from, and rounding the destination is what
		// puts parts on a shared grid rather than on parallel ones.
		if (SnapEnabled && SnapDistance > 0.0f) {
			position.X = std::round(position.X / SnapDistance) * SnapDistance;
			position.Z = std::round(position.Z / SnapDistance) * SnapDistance;
		}

		// **One rigid transform, applied to every member from its captured
		// frame.** Moving each instance to the cursor would pile a selection
		// into one place; carrying the group by the part that was grabbed is
		// what keeps a built thing built.
		const CFrame target(position, rotation);
		const CFrame carry = target * was.Inverse();

		SurfaceDragging.Moved = true;

		Universe->Enter(world, [&](Store &store) {
			for (size_t index = 0; index < SurfaceDragging.Instances.size(); index++) {
				const Entity instance = SurfaceDragging.Instances[index];
				const auto *transform = store.Get<engine::scene::Transform>(instance);
				if (!store.Alive(instance) || transform == nullptr) {
					continue;
				}

				engine::scene::Transform moved = *transform;
				moved.Frame = index == primary ? target : carry * SurfaceDragging.Before[index];
				store.Set<engine::scene::Transform>(instance, moved);
			}
		});

		return true;
	}

	bool Editor::DragSelectionBox(size_t viewport, const PanelProjection &panel) {
		const WorldId world = ViewportWorld(viewport);
		if (CurrentTool != ToolMode::Select || !world.IsValid() || Universe == nullptr) {
			return false;
		}

		const bool holding = BoxSelection.Active && BoxSelection.Viewport == viewport;
		if (SurfaceGesture.Active && SurfaceGesture.Viewport == viewport && SurfaceGesture.World != world) {
			BoxSelection = BoxSelectionAction{};
			SurfaceGesture = ViewportGesture{};
			return false;
		}
		const ImVec2 mouse = ImGui::GetIO().MousePos;
		const glm::vec2 cursor(mouse.x, mouse.y);

		if (!holding) {
			if (!SurfaceGesture.Active || SurfaceGesture.Viewport != viewport ||
				!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
				return false;
			}
			const glm::vec2 start = SurfaceGesture.Start;
			if (!panel.ContainsPanel(start)) {
				return false;
			}
			const glm::vec2 delta = cursor - start;
			const float threshold = std::max(ImGui::GetIO().MouseDragThreshold, 3.0f);
			if (ImGui::GetTime() - SurfaceGesture.StartedAt < 0.150 ||
				glm::dot(delta, delta) < threshold * threshold) {
				return false;
			}

			// A part at the gesture origin belongs to Select's direct move. Only
			// empty space starts a rectangle, so the two interactions never race.
			if (RaycastWorld(world, panel.PanelToRay(start), {}).has_value()) {
				return false;
			}
			SurfaceGesture.Dragging = true;

			BoxSelection.Active = true;
			BoxSelection.Viewport = viewport;
			BoxSelection.Start = start;
			BoxSelection.Current = cursor;
			BoxSelection.Add = SurfaceGesture.Add;
		}

		const glm::vec2 panelMinimum = panel.ImageMin;
		const glm::vec2 panelMaximum = panel.ImageMin + panel.ImageSize;
		BoxSelection.Current = glm::clamp(cursor, panelMinimum, panelMaximum);

		if (viewport < Overlays.size() && Overlays[viewport].List != nullptr) {
			const glm::vec2 minimum = glm::min(BoxSelection.Start, BoxSelection.Current);
			const glm::vec2 maximum = glm::max(BoxSelection.Start, BoxSelection.Current);
			Overlays[viewport].List->AddRectFilled(
				ImVec2(minimum.x, minimum.y), ImVec2(maximum.x, maximum.y), IM_COL32(45, 125, 230, 38)
			);
			Overlays[viewport].List->AddRect(
				ImVec2(minimum.x, minimum.y), ImVec2(maximum.x, maximum.y), IM_COL32(80, 160, 255, 230)
			);
		}

		if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
			return true;
		}

		std::vector<Entity> enclosed;
		Universe->Enter(world, [&](Store &store) {
			store.Each<engine::scene::Transform, engine::scene::Bounds>(
				[&](Entity entity,
					const engine::scene::Transform &transform,
					const engine::scene::Bounds &bounds) {
					if (store.Has<engine::scene::StreamingRegion>(entity)) return;
					if (const auto *visual = store.Get<engine::scene::Visual>(entity);
						visual != nullptr && visual->Locked) {
						return;
					}

					glm::vec2 minimum;
					glm::vec2 maximum;
					if (ProjectBoxBounds(panel, transform.Frame, bounds.HalfExtent, minimum, maximum) &&
						PanelRectanglesOverlap(BoxSelection.Start, BoxSelection.Current, minimum, maximum)) {
						enclosed.push_back(entity);
					}
				}
			);
		});

		if (!BoxSelection.Add || SelectionWorld != world) {
			ClearSelection();
		}
		for (const Entity entity : enclosed) {
			if (!IsSelected(entity)) {
				Select(world, entity, true);
			}
		}
		if (!enclosed.empty()) {
			SelectionAnchor = enclosed.back();
			OpenPathTo(world, enclosed.back());
		}
		BoxSelection = BoxSelectionAction{};
		SurfaceGesture = ViewportGesture{};
		return false;
	}

	void Editor::UpdatePluginMouse(std::span<const PanelProjection> projections) {
		const LoadedPlugin *active = nullptr;
		for (const LoadedPlugin &plugin : ScriptPlugins) {
			if (plugin.Activated && plugin.Running) active = &plugin;
		}
		if (active == nullptr) {
			PluginMouse.Valid = false;
			return;
		}

		const ImVec2 pointer = ImGui::GetMousePos();
		for (size_t index = 0; index < Overlays.size() && index < projections.size(); index++) {
			const OverlaySlot &slot = Overlays[index];
			const PanelProjection &panel = projections[index];
			if (!slot.Drawn || !panel.IsValid() || !panel.ContainsPanel(glm::vec2(pointer.x, pointer.y)))
				continue;

			const float x = pointer.x - slot.X;
			const float y = pointer.y - slot.Y;
			if (!PluginMouse.Valid || x != PluginMouse.X || y != PluginMouse.Y) {
				PendingPluginMouseEvents.emplace_back("Move");
			}
			const Ray ray = panel.PanelToRay(glm::vec2(pointer.x, pointer.y));
			const WorldId shown = ViewportWorld(index);
			const std::optional<engine::core::RayHit> hit =
				shown.IsValid() && Universe != nullptr ? RaycastWorld(shown, ray, {}) : std::nullopt;
			PluginMouse.Valid = true;
			PluginMouse.X = x;
			PluginMouse.Y = y;
			PluginMouse.ViewSizeX = slot.Width;
			PluginMouse.ViewSizeY = slot.Height;
			PluginMouse.Origin = ray.Origin;
			PluginMouse.Target = hit.has_value() ? Entity(hit->Id) : NULL_ENTITY;
			PluginMouse.Hit =
				engine::core::CFrame(hit.has_value() ? hit->Position : ray.Origin + ray.Direction * 1000.0f);
			if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
				PendingPluginMouseEvents.emplace_back("Button1Down");
			if (ImGui::IsMouseReleased(ImGuiMouseButton_Left))
				PendingPluginMouseEvents.emplace_back("Button1Up");

			// An exclusive mouse is the plugin's: Studio does not also select.
			if (active->ExclusiveMouse) PendingPick = PendingPickAction{};
			return;
		}
		PluginMouse.Valid = false;
	}

	namespace {
		// Whether an instance belongs to a plugin's `PluginGuiService` tree,
		// whose overlays draw over the edit view but are not authored content.
		bool InPluginGuiService(const Store &store, Entity instance) {
			const Entity service = store.FindFirstRoot("PluginGuiService");
			return service != NULL_ENTITY && store.IsDescendantOf(instance, service);
		}

		// Writes an edit world's pointer for its plugins, since no client does.
		//
		// Inside a panel showing the world, the pointer is in that panel's GUI
		// canvas pixels, the space `GetMouseLocation` and a `ScreenGui` share,
		// and `PresentedView` carries the eye the panel drew so
		// `Camera:ViewportPointToRay` maps the pointer through it. Elsewhere,
		// the position holds and `PointerElsewhere` marks this frame's motion as
		// taken. `MouseDelta` accumulates until `PumpPlugins` has delivered it.
		void FeedEditPointer(
			Store &store,
			bool inside,
			engine::core::Vector2 position,
			engine::core::Vector2 motion,
			engine::core::Vector2 canvas,
			const engine::core::CFrame &eye,
			const engine::scene::Camera &lens
		) {
			if (!store.HasResource<engine::scene::InputState>())
				store.SetResource(engine::scene::InputState{});
			const auto *current = store.Resource<engine::scene::InputState>();
			if (inside) {
				const engine::core::Vector2 delta = position - current->MousePosition;
				if (delta.X != 0.0f || delta.Y != 0.0f || current->PointerElsewhere) {
					auto *input = store.ResourceMutable<engine::scene::InputState>();
					input->MouseDelta = input->MouseDelta + delta;
					input->MousePosition = position;
					input->PointerElsewhere = false;
				}
				const auto *active = store.Resource<engine::scene::ActiveCamera>();
				if (active == nullptr) return;
				const engine::scene::PresentedView view{active->Entity, eye, lens, canvas};
				const auto *existing = store.Resource<engine::scene::PresentedView>();
				const auto same = [](const engine::core::CFrame &a, const engine::core::CFrame &b) {
					return a.Position == b.Position && a.QuaternionX == b.QuaternionX &&
						   a.QuaternionY == b.QuaternionY && a.QuaternionZ == b.QuaternionZ &&
						   a.QuaternionW == b.QuaternionW;
				};
				if (existing == nullptr || existing->Camera != view.Camera ||
					!same(existing->Frame, view.Frame) ||
					!engine::scene::SameLens(existing->Lens, view.Lens) || existing->Size != view.Size)
					store.SetResource(view);
				return;
			}
			if (!current->PointerElsewhere || motion.X != 0.0f || motion.Y != 0.0f) {
				auto *input = store.ResourceMutable<engine::scene::InputState>();
				input->MouseDelta = input->MouseDelta + motion;
				input->PointerElsewhere = true;
			}
		}
	} // namespace

	void Editor::PickInViewport(size_t viewport, float x, float y, bool add, const PanelProjection &panel) {
		// A pick can be queued before a toolbar press in the same frame. Check
		// again at execution so putting the tool down cannot select through a
		// running game's interface.
		if (CurrentTool == ToolMode::None || CurrentTool == ToolMode::Brush ||
			CurrentTool == ToolMode::Sculpt || CurrentTool == ToolMode::PaintMask) {
			return;
		}

		const WorldId shown = ViewportWorld(viewport);
		if (!shown.IsValid() || Universe == nullptr) {
			return;
		}

		if (!panel.IsValid() || !panel.ContainsPanel(glm::vec2(x, y))) {
			return;
		}

		// A GUI control is authored in the same tree the viewport compiled, so
		// selection asks that compiled tree before falling through to the 3D ray.
		// The command list carries the paint order and clips already resolved by
		// gui; rebuilding a second hit test here would make Studio disagree with
		// what it just drew.
		if (!IsRunning(shown) && !IsReplicaWorld(shown) && viewport < Overlays.size()) {
			const OverlaySlot &slot = Overlays[viewport];
			if (slot.Drawn && slot.List != nullptr && slot.Width > 0.0f && slot.Height > 0.0f) {
				const ViewportCanvas canvas =
					CanvasForViewport(slot.X, slot.Y, slot.Width, slot.Height, x, y);
				const auto &commands = GuiLists[viewport].Commands();
				const float canvasX = commands.CanvasSize.X > 0.0f ? commands.CanvasSize.X : canvas.Width;
				const float canvasY = commands.CanvasSize.Y > 0.0f ? commands.CanvasSize.Y : canvas.Height;
				const Entity gui = engine::gui::PickVisibleScreen(
					commands,
					engine::core::Vector2{
						canvas.PointerX * canvasX / canvas.Width, canvas.PointerY * canvasY / canvas.Height
					}
				);
				// A plugin's overlay is not authored content; the click goes on
				// to whatever is behind it.
				bool overlay = false;
				if (gui != NULL_ENTITY)
					Universe->Enter(shown, [&](const Store &store) {
						overlay = InPluginGuiService(store, gui);
					});
				if (gui != NULL_ENTITY && !overlay) {
					Select(shown, gui, add);
					SelectionAnchor = gui;
					OpenPathTo(shown, gui);
					RevealSelection = true;
					return;
				}
			}
		}

		const Ray ray = panel.PanelToRay(glm::vec2(x, y));
		const std::optional<engine::core::RayHit> hit = RaycastWorld(shown, ray, {});

		if (!hit.has_value()) {
			// **A click on nothing clears the selection**, unless it is adding
			// to one. That is what every editor does and what makes the
			// viewport feel like the thing being edited rather than a picture
			// of it.
			if (!add) {
				ClearSelection();
			}
			return;
		}

		const Entity picked(hit->Id);
		Select(shown, picked, add);
		SelectionAnchor = picked;

		// **Shown in the tree as well as highlighted in the viewport.** Clicking
		// a part is how an author asks "what is this and where does it live",
		// and an explorer that left it collapsed six levels down answered half
		// the question. Studio reveals it; so does this.
		OpenPathTo(shown, picked);
		RevealSelection = true;
	}

	engine::core::Name Editor::GameImageOwner(
		const engine::core::Name &image, const engine::core::Name &shown, const engine::core::Name &visual
	) const {
		engine::imagegraph::Reference reference;
		const bool ownedByWorld = (engine::imagegraph::ParseReference(image.Text(), reference) &&
								   reference.Kind == engine::imagegraph::ReferenceKind::Instance) ||
								  engine::imagegraph::IsEditableImageReference(image.Text()) ||
								  engine::scene::IsRenderCameraContent(image.Text()) ||
								  image.Text().starts_with(engine::gui::VIDEO_TEXTURE_PREFIX);
		if (!ownedByWorld) return {};
		const bool fallsBack =
			shown.IsValid() && visual.IsValid() && Renderer.TextureHandle(image, shown) == nullptr;
		return fallsBack ? visual : shown;
	}

	void Editor::RefreshGameImages(WorldId world, Store &store) {
		const WorldId visual = VisualWorldOf(world);
		const engine::core::Name shownOwner = Universe->NameOf(world);
		const engine::core::Name visualOwner =
			visual.IsValid() ? Universe->NameOf(visual) : engine::core::Name{};
		engine::gui::RefreshLoadedImages(store, Renderer.TextureRevision(), [&](engine::core::Name image) {
			return Renderer.TextureHandle(image, GameImageOwner(image, shownOwner, visualOwner)) != nullptr;
		});
	}

	void Editor::DrawViewportGui(size_t index, const PanelProjection &panel) {
		if (index >= Overlays.size() || Universe == nullptr) {
			return;
		}

		OverlaySlot &slot = Overlays[index];
		if (!slot.Drawn || slot.List == nullptr || slot.Width <= 0.0f || slot.Height <= 0.0f) {
			return;
		}

		const WorldId shown = ViewportWorld(index);
		if (!shown.IsValid()) {
			return;
		}
		const ViewportGuiSource source = ViewportGuiSourceFor(IsRunning(shown), IsReplicaWorld(shown));
		if (source == ViewportGuiSource::None) {
			if (GuiRouterWorlds[index].IsValid()) RetireViewportGuiInput(index);
			return;
		}

		// A router's hover and held press belong to one world, store and script
		// runtime. When any of them changes under this viewport the old ones are
		// cancelled before the new world sees a pointer.
		uint64_t currentStore = 0;
		Universe->Enter(shown, [&](Store &store) { currentStore = store.Identity(); });
		const uint64_t currentRuntime = ViewportGuiRuntimeIdentity(shown);
		if (GuiRouterWorlds[index] != shown || GuiRouterStoreIdentities[index] != currentStore ||
			GuiRouterRuntimeIdentities[index] != currentRuntime) {
			RetireViewportGuiInput(index);
			GuiRouterWorlds[index] = shown;
			GuiRouterStoreIdentities[index] = currentStore;
			GuiRouterRuntimeIdentities[index] = currentRuntime;
		}

		ViewportState *viewport = ExtraAt(index);
		const ImVec2 mouse = ImGui::GetIO().MousePos;
		const ViewportCanvas canvas =
			CanvasForViewport(slot.X, slot.Y, slot.Width, slot.Height, mouse.x, mouse.y);
		const GuiPreviewSettings &preview = viewport != nullptr ? viewport->GuiPreview : MainGuiPreview;
		GuiPreviewSettings &editablePreview = viewport != nullptr ? viewport->GuiPreview : MainGuiPreview;
		engine::gui::CompileRequest request;
		request.Display = ResolveGuiPreviewScreen(preview, canvas.Width, canvas.Height);
		request.ScreenGuis = source == ViewportGuiSource::PlayerGui
								 ? engine::gui::ScreenGuiSource::PlayerGui
								 : engine::gui::ScreenGuiSource::StarterGui;
		// A plugin's overlay draws in one panel of an edit world, the one its
		// plugins see as the view. Other panels leave its layout alone.
		request.PluginOverlays =
			source == ViewportGuiSource::PlayerGui || PluginOverlayViewport(shown) == index;

		// The clock a page slide and a rubber band are measured against. See
		// `CompileRequest::Seconds` for why it is handed in.
		request.Seconds = engine::core::Clock::Seconds();
		request.Fonts = GameInterface.FontPackageForCompile();

		// **Fed back from the previous frame's routing, deliberately.** The
		// hover is computed from the list a compile produced, so a compile that
		// read this frame's hover would depend on its own output.
		// `Router::Hovered` says so at length; the cost is that a button
		// appearing under a stationary pointer lights up one frame later.
		request.Hovered = GuiRouters[index].Hovered();
		request.Pressed = GuiRouters[index].Pressed();
		request.Wire = GuiRouters[index].NodeWire();
		request.Drag = GuiRouters[index].NodeDrag();
		request.Menu = GuiRouters[index].NodeMenu();
		{
			const auto selection = GuiRouters[index].NodeSelection();
			request.NodeSelection.assign(selection.begin(), selection.end());
		}
		if (preview.State != GuiPreviewState::None && SelectionWorld == shown && Selection.size() == 1) {
			const Entity selectedGui = Selection.front();
			if (preview.State == GuiPreviewState::Hovered) {
				request.Hovered = selectedGui;
			} else {
				request.Pressed = selectedGui;
			}
		}

		// The pointer in canvas space, which is the panel's own corner as the
		// origin. A `ScreenGui` inside a panel is laid out from that corner, so
		// anything else would hit-test against a canvas nobody drew.
		engine::gui::Pointer pointer;
		pointer.Position = engine::core::Vector2{
			canvas.PointerX * request.Display.Width / canvas.Width,
			canvas.PointerY * request.Display.Height / canvas.Height,
		};
		// Hover follows the mouse into any viewport; a press needs the viewport
		// selected, which the same click does before this runs.
		const bool selected = FocusedIsViewport && FocusedViewport == index;
		pointer.Down = selected && !ViewControlHeld && ImGui::IsMouseDown(ImGuiMouseButton_Left);
		pointer.SecondaryDown = selected && ImGui::IsMouseDown(ImGuiMouseButton_Right);
		pointer.Shift = ImGui::GetIO().KeyShift;
		pointer.Control = ImGui::GetIO().KeyCtrl;
		pointer.Alt = ImGui::GetIO().KeyAlt;
		pointer.ScreenOnly = true;

		// **imgui owns the mouse whenever it is over its own chrome**, so a
		// panel docked over the viewport takes the pointer from the game's UI.
		// `IsWindowHovered` is also false while any item is active, and the
		// item active through a click here is this panel's own `##surface`, so
		// this panel's drag (`driving`) is the one blocked item seen through.
		const bool driving = viewport != nullptr ? viewport->Active : ViewportActive;
		pointer.Inside = (ImGui::IsWindowHovered() || driving) &&
						 ImGui::IsMouseHoveringRect(
							 ImVec2(slot.X, slot.Y), ImVec2(slot.X + slot.Width, slot.Y + slot.Height), false
						 );

		// The same notches the client hands over, so a `ScrollingFrame` moves by
		// the same amount in the editor as in the game.
		pointer.Wheel = pointer.Inside ? ImGui::GetIO().MouseWheel : 0.0f;

		// An edit world's pointer is its plugins'. `FeedPluginPointers` writes
		// it from the panel it is over once every panel has said so here.
		slot.PointerInside = pointer.Inside;
		slot.PointerX = pointer.Position.X;
		slot.PointerY = pointer.Position.Y;
		slot.CanvasWidth = request.Display.Width;
		slot.CanvasHeight = request.Display.Height;
		slot.PointerEye = panel.CameraFrame;
		slot.PointerLens = panel.Lens;

		// A script that plays this panel has the pointer until the person moves
		// theirs. What follows reads the one of the two that counts.
		ImVec2 panelPointer = mouse;
		bool pointerMoved = ImGui::GetIO().MouseDelta.x != 0.0f || ImGui::GetIO().MouseDelta.y != 0.0f;
		if (ScriptOwnsPointer(index)) {
			const engine::scene::InputState &scripted = PlayedInput->Scripted.State();
			pointer.Position = scripted.MousePosition;
			pointer.Down = scripted.IsButtonDown(engine::scene::MouseButton::Left);
			pointer.SecondaryDown = scripted.IsButtonDown(engine::scene::MouseButton::Right);
			pointer.Wheel = scripted.WheelDelta;
			pointer.Inside = true;
			panelPointer = ImVec2(
				slot.X + pointer.Position.X * slot.Width / request.Display.Width,
				slot.Y + pointer.Position.Y * slot.Height / request.Display.Height
			);
			pointerMoved = scripted.MouseDelta != engine::core::Vector2{};
		}

		// A held GUI drag takes this frame's pointer motion before the layout
		// below runs, so the list rendered this frame and the outline drawn over
		// it both put the element under the cursor. Applying it after the
		// compile, through `PendingGuiEdit`, drew every drag a frame behind.
		// The release still goes through `PendingGuiEdit`, which records undo.
		bool previewGuiDrag = false;
		if (GuiDragging.Instance != NULL_ENTITY && GuiDragging.World == shown &&
			GuiDragging.Viewport == index && ImGui::IsMouseDown(ImGuiMouseButton_Left) &&
			!ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
			const ImVec2 delta = ImGui::GetIO().MouseDelta;
			if (delta.x != 0.0f || delta.y != 0.0f) {
				const float canvasX = delta.x * request.Display.Width / slot.Width;
				const float canvasY = delta.y * request.Display.Height / slot.Height;
				if (GuiDragging.Resize) {
					GuiDragging.Size.X.Offset = std::max(0.0f, GuiDragging.Size.X.Offset + canvasX);
					GuiDragging.Size.Y.Offset = std::max(0.0f, GuiDragging.Size.Y.Offset + canvasY);
				} else {
					GuiDragging.Position.X.Offset += canvasX;
					GuiDragging.Position.Y.Offset += canvasY;
				}
				GuiDragging.Moved = true;
				previewGuiDrag = AuthorityOf(shown) == EditAuthority::Authoritative;
			}
		}
		// A phone has no mouse: while one is played, the author's is a finger.
		const bool fingersOnly = IsReplicaWorld(shown) && EmulatesTouchOnly(index);

		std::vector<engine::gui::GuiEvent> events;
		Universe->Enter(shown, [&](Store &store) {
			if (previewGuiDrag && store.Identity() == GuiDragging.StoreIdentity &&
				store.Alive(GuiDragging.Instance)) {
				const engine::core::UDim2 &value =
					GuiDragging.Resize ? GuiDragging.Size : GuiDragging.Position;
				(void)store.SetPropertyAuthored(
					GuiDragging.Instance,
					engine::core::Name(GuiDragging.Resize ? "Size" : "Position"),
					&value,
					sizeof(value)
				);
			}
			request.Catalogue = &engine::gui::WorldLocalization(store);
			if (IsReplicaWorld(shown))
				(void)editablePreview.Follower.Follow(
					store, shown, editablePreview.Locale, engine::scene::DEFAULT_LOCALE
				);
			request.Locale = editablePreview.Locale;
			request.StudioMissingLocalizationMarker = editablePreview.MarkMissing;
			if (const auto *local = store.Resource<engine::scene::LocalPlayer>(); local != nullptr) {
				request.Viewer = local->Instance;
			}

			// `UserInputService:GetMouseLocation()` in a played client is this
			// canvas-space pointer, the same space its `ScreenGui`s are laid
			// out in. Only the selected panel moves it, as only it has the keys.
			if (selected && IsReplicaWorld(shown) && !fingersOnly) {
				if (auto *input = store.ResourceMutable<engine::scene::InputState>(); input != nullptr) {
					input->MousePosition = pointer.Position;
				}
			}

			// **Per panel, because a panel is a canvas with its own camera.**
			// A billboard is as many pixels across as the viewport it is
			// projected into makes it, so two panels looking at one world from
			// two distances are *supposed* to disagree - which is why this is
			// resolved here rather than once for the world.
			//
			// Before `Rebuild`, which runs the layout inside itself.
			const ViewportState *diagnosticViewport = ExtraAt(index);
			const ViewportDiagnostics &diagnostics =
				diagnosticViewport != nullptr ? diagnosticViewport->Diagnostics : MainViewportDiagnostics;
			// Frozen visibility keeps its position but follows the inspection
			// orientation.
			const engine::core::CFrame &behaviourEye = diagnostics.EffectiveFrustum(panel.CameraFrame);
			engine::render::ResolveSpatialCanvases(store, request.Display, &panel.Lens, &behaviourEye);
			RefreshGameImages(shown, store);
			const uint64_t previousSignature = GuiLists[index].Signature();
			GuiLists[index].Rebuild(store, request);
			// A list the person is touching that changed (a hover or press
			// shade, a typed character) is drawn next, ahead of the panels'
			// turn order, so feedback lands on the following frame.
			if ((pointer.Inside || selected) && GuiLists[index].Signature() != previousSignature)
				GuiRedrawViewport = index;
			if (NativeAccessibility != nullptr && selected) {
				NativeAccessibility->SetWindowFocused(
					(SDL_GetWindowFlags(Window) & SDL_WINDOW_INPUT_FOCUS) != 0
				);
				const uint64_t accessibilityEpoch = (store.Identity() << 16U) ^ static_cast<uint64_t>(index);
				const uint64_t listSignature = GuiLists[index].Signature();
				if (State->AccessibilitySignature != listSignature ||
					!NativeAccessibility->HasLegacyTree(accessibilityEpoch)) {
					NativeAccessibility->Update(
						client::ProjectAccessibilitySnapshot(
							engine::gui::CompileSemantics(
								store, GuiLists[index].Commands(), {}, engine::gui::SemanticCanvases::Screen
							),
							GuiLists[index].Commands()
						),
						accessibilityEpoch
					);
					State->AccessibilitySignature = listSignature;
				}
				for (const client::AccessibilityAction &action : NativeAccessibility->Drain()) {
					if (!client::IsCurrentAccessibilityAction(
							action, accessibilityEpoch, GuiLists[index].Commands()
						)) {
						client::ReportAccessibilityRejection(action, "target or origin is no longer current");
						continue;
					}
					const std::span<const engine::gui::GuiEvent> semantic = GuiRouters[index].UpdateSemantic(
						store, GuiLists[index].Commands(), action.Target, action.Action
					);
					events.insert(events.end(), semantic.begin(), semantic.end());
				}
			}
			(void)ViewportImages.Render(
				Renderer, store, GuiLists[index].Commands(), PreviewSlot() + 1, {}, Universe->NameOf(shown)
			);
			const float aspect = panel.RenderSize.y > 0.0f ? panel.RenderSize.x / panel.RenderSize.y : 0.0f;
			client::GuiFrameInput frameInput;
			frameInput.Pointer = pointer;
			if (fingersOnly) {
				frameInput.Pointer.Inside = false;
				frameInput.Pointer.Down = false;
				frameInput.Pointer.SecondaryDown = false;
				frameInput.Pointer.Wheel = 0.0f;
			}
			std::vector<engine::input::PrimaryPointerSample> fingers;
			if (PlayedInput->FingerViewport == index) fingers.swap(PlayedInput->Fingers);
			frameInput.Samples = fingers;
			client::GuiFrameEvents routed;
			client::RouteGuiPointerFrame(
				store,
				GuiLists[index].Commands(),
				request.Display,
				GuiRouters[index],
				frameInput,
				routed,
				&panel.Lens,
				&panel.CameraFrame,
				aspect,
				&behaviourEye
			);
			events.insert(events.end(), routed.Pointer.begin(), routed.Pointer.end());

			// The image-space ray uses the same projection that draws the overlay.
			// UI owns the pointer first, then a visible adornment may capture either
			// mouse button until its matching release.
			const bool untaken =
				std::all_of(events.begin(), events.end(), [](const engine::gui::GuiEvent &event) {
					return event.Passive;
				});
			if ((untaken || (!pointer.Down && !pointer.SecondaryDown)) && selected && !fingersOnly) {
				if (panel.IsValid()) {
					engine::render::AdornmentPointer adornment;
					adornment.Ray = panel.PanelToRay(glm::vec2(panelPointer.x, panelPointer.y));
					adornment.Position = pointer.Position;
					adornment.PrimaryDown = pointer.Down;
					adornment.SecondaryDown = pointer.SecondaryDown;
					adornment.Moved = pointerMoved;
					adornment.Inside = panel.ContainsPanel(glm::vec2(panelPointer.x, panelPointer.y));
					const std::span<const engine::gui::GuiEvent> captured =
						AdornmentRouters[index].Update(store, adornment, 0.1f);
					events.insert(events.end(), captured.begin(), captured.end());
				}
			}
		});

		// The selection outline reads the resolved rectangle the same canonical
		// layout pass produced for the draw list. It is editor-only state drawn
		// over the viewport image, so no preview rectangle can leak into a save.
		if (SelectionWorld == shown && !Selection.empty()) {
			struct SelectedRect {
				Entity Instance;
				uint64_t StoreIdentity;
				engine::gui::Resolved Resolved;
				engine::gui::Element Element;
			};
			std::vector<SelectedRect> selectedRects;
			const engine::gui::DrawList &commands = GuiLists[index].Commands();
			Universe->Enter(shown, [&](Store &store) {
				for (const Entity instance : Selection) {
					const bool screenVisible = std::any_of(
						commands.Commands.begin(),
						commands.Commands.end(),
						[&](const engine::gui::DrawCommand &command) {
							return command.Source == instance && !command.Spatial;
						}
					);
					if (!screenVisible) {
						continue;
					}
					const auto *resolved = store.Get<engine::gui::Resolved>(instance);
					const auto *element = store.Get<engine::gui::Element>(instance);
					if (resolved != nullptr && element != nullptr) {
						selectedRects.push_back(
							SelectedRect{instance, store.Identity(), *resolved, *element}
						);
					}
				}
			});

			ImDrawList *draw = ImGui::GetWindowDrawList();
			// The resolved rectangle may extend past its collector through an
			// unclipped ancestor. The viewport image still ends at this slot, so
			// keep editor chrome from painting over an adjacent Studio panel.
			draw->PushClipRect(
				ImVec2(slot.X, slot.Y), ImVec2(slot.X + slot.Width, slot.Y + slot.Height), true
			);
			for (const SelectedRect &selectedRect : selectedRects) {
				const engine::gui::Resolved &resolved = selectedRect.Resolved;
				const float scaleX = slot.Width / request.Display.Width;
				const float scaleY = slot.Height / request.Display.Height;
				const ImVec2 minimum(
					slot.X + resolved.AbsolutePosition.X * scaleX,
					slot.Y + resolved.AbsolutePosition.Y * scaleY
				);
				const ImVec2 maximum(
					minimum.x + resolved.AbsoluteSize.X * scaleX, minimum.y + resolved.AbsoluteSize.Y * scaleY
				);
				draw->AddRect(minimum, maximum, IM_COL32(80, 170, 255, 255), 0.0f, 0, 2.0f);

				// The lower-right square is deliberately small and has a separate hit
				// target: moving a panel is the common operation, and a whole edge
				// that resized would make ordinary selection and dragging frustrating.
				const ImVec2 handle = maximum;
				draw->AddRectFilled(
					ImVec2(handle.x - 4.0f, handle.y - 4.0f),
					ImVec2(handle.x + 4.0f, handle.y + 4.0f),
					IM_COL32(80, 170, 255, 255)
				);

				const bool editable = !IsRunning(shown) && !IsReplicaWorld(shown) &&
									  CurrentTool == ToolMode::Select && pointer.Inside;
				const bool contains = mouse.x >= minimum.x && mouse.x <= maximum.x && mouse.y >= minimum.y &&
									  mouse.y <= maximum.y;
				const bool onHandle =
					std::abs(mouse.x - handle.x) <= 8.0f && std::abs(mouse.y - handle.y) <= 8.0f;
				if (editable && GuiDragging.Instance == NULL_ENTITY &&
					ImGui::IsMouseClicked(ImGuiMouseButton_Left) && (contains || onHandle)) {
					// The GUI owns this press even when the pointer never moves.
					if (SurfaceGesture.Active && SurfaceGesture.Viewport == index &&
						SurfaceGesture.World == shown) {
						SurfaceGesture = ViewportGesture{};
						BoxSelection = BoxSelectionAction{};
					}
					GuiDragging.World = shown;
					GuiDragging.StoreIdentity = selectedRect.StoreIdentity;
					GuiDragging.Instance = selectedRect.Instance;
					GuiDragging.Viewport = index;
					GuiDragging.Position = selectedRect.Element.Position;
					GuiDragging.Size = selectedRect.Element.Size;
					GuiDragging.BeforePosition = selectedRect.Element.Position;
					GuiDragging.BeforeSize = selectedRect.Element.Size;
					GuiDragging.Resize = onHandle;
				}
			}

			if (GuiDragging.Instance != NULL_ENTITY && GuiDragging.World == shown &&
				GuiDragging.Viewport == index && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
				if (GuiDragging.Moved) {
					PendingGuiEdit = {
						.World = GuiDragging.World,
						.StoreIdentity = GuiDragging.StoreIdentity,
						.Instance = GuiDragging.Instance,
						.Position = GuiDragging.Position,
						.Size = GuiDragging.Size,
						.BeforePosition = GuiDragging.BeforePosition,
						.BeforeSize = GuiDragging.BeforeSize,
						.Resize = GuiDragging.Resize,
						.Commit = true,
						.Wanted = true,
					};
				}
				GuiDragging = GuiCanvasDrag{};
			}
			draw->PopClipRect();
		}

		// **Handed to the VM, which is what turns a click into a `.Activated`.**
		// This is the join the v0.8 plan left last, and the editor is still not
		// the place that makes it: `Runtime::DeliverGuiEvents` queues, and the
		// runtime's own `Heartbeat` dispatches at the barrier alongside every
		// other signal. What the editor does is forward, which is the only part
		// it is allowed to know about.
		//
		// **Only for a world that is running**, because a runtime is what a
		// `WorldRun` holds - an edit-mode viewport routes and paints so that
		// hover and press shades behave while authoring, and there is no VM to
		// tell. That is the same split `RunMode` already draws everywhere else.
		DeliverViewportGuiEvents(shown, events);
		DrawScriptInputNotice(index);
	}

	size_t Editor::PluginOverlayViewport(WorldId world) {
		const auto shows = [&](size_t panel) {
			const ViewportState *extra = ExtraAt(panel);
			const bool open = extra != nullptr ? extra->Open : ShowViewport;
			return panel < Overlays.size() && open && ViewportWorld(panel) == world;
		};
		for (const auto &[owner, panel] : PluginOverlayPanels)
			if (owner == world && shows(panel)) return panel;
		for (size_t panel = 0; panel < Overlays.size(); panel++)
			if (shows(panel)) return panel;
		return NO_VIEWPORT;
	}

	void Editor::FeedPluginPointers() {
		if (Universe == nullptr) return;
		// Panels of a world that is gone, or of one no panel shows, lose their
		// claim, so the list stays as long as the worlds on screen.
		std::erase_if(PluginOverlayPanels, [&](const std::pair<WorldId, size_t> &claim) {
			return PluginOverlayViewport(claim.first) == NO_VIEWPORT;
		});

		const ImVec2 motion = ImGui::GetIO().MouseDelta;
		std::vector<WorldId> fed;
		for (size_t index = 0; index < Overlays.size(); index++) {
			if (!Overlays[index].Drawn) continue;
			const WorldId world = ViewportWorld(index);
			if (!world.IsValid() || IsRunning(world) || IsReplicaWorld(world) ||
				std::find(fed.begin(), fed.end(), world) != fed.end())
				continue;
			fed.push_back(world);

			size_t hovered = NO_VIEWPORT;
			for (size_t other = index; other < Overlays.size() && hovered == NO_VIEWPORT; other++) {
				if (Overlays[other].Drawn && Overlays[other].PointerInside && ViewportWorld(other) == world)
					hovered = other;
			}
			if (hovered != NO_VIEWPORT) {
				const auto claim = std::find_if(
					PluginOverlayPanels.begin(), PluginOverlayPanels.end(), [&](const auto &entry) {
						return entry.first == world;
					}
				);
				if (claim != PluginOverlayPanels.end())
					claim->second = hovered;
				else
					PluginOverlayPanels.emplace_back(world, hovered);
			}

			const OverlaySlot &slot = Overlays[hovered != NO_VIEWPORT ? hovered : index];
			Universe->Enter(world, [&](Store &store) {
				FeedEditPointer(
					store,
					hovered != NO_VIEWPORT,
					engine::core::Vector2{slot.PointerX, slot.PointerY},
					engine::core::Vector2{motion.x, motion.y},
					engine::core::Vector2{slot.CanvasWidth, slot.CanvasHeight},
					slot.PointerEye,
					slot.PointerLens
				);
			});
		}
	}

	// Routes the selected viewport's GUI keys: arrow and pad navigation,
	// activation, and typing into a focused `TextBox`. Script key signals do
	// not come from here; `DrivePlayer` copies the keyboard into the world.
	void Editor::RouteViewportGuiKeyboard() {
		const size_t index = FocusedViewport;
		if (!FocusedIsViewport || index >= Overlays.size() || index >= GuiLists.size() ||
			index >= GuiRouters.size() || index >= GuiRouterWorlds.size() || Universe == nullptr ||
			!Overlays[index].Drawn || ImGui::GetIO().WantTextInput) {
			return;
		}
		const WorldId shown = ViewportWorld(index);
		if (!shown.IsValid() || GuiRouterWorlds[index] != shown ||
			ViewportGuiSourceFor(IsRunning(shown), IsReplicaWorld(shown)) == ViewportGuiSource::None) {
			return;
		}
		// ImGui is Studio's keyboard: it owns SDL text input and spreads a fast
		// press over frames. Its edges are turned into the same frame input the
		// client builds from its translator, and routed by the same code.
		const ImGuiIO &io = ImGui::GetIO();
		const auto pressed = [](ImGuiKey key) { return ImGui::IsKeyPressed(key, false); };
		constexpr std::pair<ImGuiKey, engine::scene::KeyCode> NAVIGATION_KEYS[] = {
			{ImGuiKey_UpArrow, engine::scene::KeyCode::Up},
			{ImGuiKey_DownArrow, engine::scene::KeyCode::Down},
			{ImGuiKey_LeftArrow, engine::scene::KeyCode::Left},
			{ImGuiKey_RightArrow, engine::scene::KeyCode::Right},
			{ImGuiKey_Enter, engine::scene::KeyCode::Return},
			{ImGuiKey_Space, engine::scene::KeyCode::Space},
			{ImGuiKey_Escape, engine::scene::KeyCode::Escape},
		};
		std::vector<engine::scene::KeyCode> keys;
		for (const auto &[from, to] : NAVIGATION_KEYS)
			if (pressed(from)) keys.push_back(to);
		constexpr std::pair<ImGuiKey, engine::scene::ControllerButton> NAVIGATION_PAD[] = {
			{ImGuiKey_GamepadDpadUp, engine::scene::ControllerButton::DPadUp},
			{ImGuiKey_GamepadDpadDown, engine::scene::ControllerButton::DPadDown},
			{ImGuiKey_GamepadDpadLeft, engine::scene::ControllerButton::DPadLeft},
			{ImGuiKey_GamepadDpadRight, engine::scene::ControllerButton::DPadRight},
			{ImGuiKey_GamepadFaceDown, engine::scene::ControllerButton::A},
			{ImGuiKey_GamepadFaceRight, engine::scene::ControllerButton::B},
		};
		engine::scene::ControllerState pad;
		for (const auto &[from, to] : NAVIGATION_PAD)
			if (pressed(from)) pad.Slots[0].Buttons |= 1u << static_cast<uint8_t>(to);
		// A script's keys and text reach the interface as the person's do.
		const engine::input::PresentationInput *scripted =
			shown == PlayedInput->AutomatedWorld ? &PlayedInput->Scripted.PendingPresentation() : nullptr;
		if (scripted != nullptr) {
			keys.insert(keys.end(), scripted->KeyPresses.begin(), scripted->KeyPresses.end());
			pad.Slots[0].Buttons |= scripted->PressedControllerButtons[0];
		}

		std::vector<engine::gui::GuiEvent> events;
		Universe->Enter(shown, [&](Store &store) {
			// Typing only reaches a focused box this viewport actually shows.
			const Entity focusedTextBox = engine::gui::FocusedTextBox(store);
			const bool textBoxVisible =
				focusedTextBox != engine::ecs::NULL_ENTITY &&
				std::any_of(
					GuiLists[index].Commands().Commands.begin(),
					GuiLists[index].Commands().Commands.end(),
					[&](const engine::gui::DrawCommand &command) { return command.Source == focusedTextBox; }
				);
			std::vector<engine::input::PresentationEditEvent> edits;
			if (textBoxVisible) {
				GuiTextInputFrame = ImGui::GetFrameCount();
				const auto edit = [&](engine::input::PresentationEditKind kind, std::string text = {}) {
					edits.push_back({kind, std::move(text), io.KeyShift});
				};
				if (std::string entered = GuiInputText(io); !entered.empty())
					edit(engine::input::PresentationEditKind::Text, std::move(entered));
				if (ImGui::IsKeyPressed(ImGuiKey_Backspace, true))
					edit(engine::input::PresentationEditKind::Backspace);
				if (pressed(ImGuiKey_Enter)) edit(engine::input::PresentationEditKind::Submit);
				if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow, true))
					edit(engine::input::PresentationEditKind::CaretLeft);
				else if (ImGui::IsKeyPressed(ImGuiKey_RightArrow, true))
					edit(engine::input::PresentationEditKind::CaretRight);
				if (scripted != nullptr)
					edits.insert(edits.end(), scripted->Edits.begin(), scripted->Edits.end());
			}

			// Cancel belongs to a box this viewport shows. A box focused through
			// another viewport keeps its focus when Escape is pressed here.
			if (!textBoxVisible) {
				std::erase(keys, engine::scene::KeyCode::Escape);
				pad.Slots[0].Buttons &= ~(1u << static_cast<uint8_t>(engine::scene::ControllerButton::B));
			}
			client::GuiFrameInput frameInput;
			frameInput.KeyPresses = keys;
			frameInput.Controllers = pad;
			frameInput.Edits = edits;
			client::GuiFrameEvents routed;
			client::RouteGuiKeyboard(
				store, GuiLists[index].Commands(), GuiRouters[index], frameInput, routed
			);
			events = routed.Ordered();
		});
		DeliverViewportGuiEvents(shown, events);
	}

	// Cancels whatever the viewport's router holds, tells the script runtime that
	// still owns it, and forgets the router so the next world starts clean.
	void Editor::RetireViewportGuiInput(size_t index) {
		if (index >= GuiRouters.size()) return;
		std::vector<engine::gui::GuiEvent> events;
		const WorldId shown = GuiRouterWorlds[index];
		if (Universe != nullptr && shown.IsValid() && Universe->NameOf(shown).IsValid()) {
			Universe->Enter(shown, [&](Store &store) {
				if (store.Identity() != GuiRouterStoreIdentities[index] ||
					ViewportGuiRuntimeIdentity(shown) != GuiRouterRuntimeIdentities[index])
					return;
				engine::gui::Pointer cancelled;
				cancelled.Inside = false;
				cancelled.Cancelled = true;
				std::vector<uint32_t> pointers = GuiRouters[index].HeldFingers();
				pointers.push_back(0);
				for (const uint32_t finger : pointers) {
					cancelled.Finger = finger;
					const auto emitted =
						GuiRouters[index].Update(store, GuiLists[index].Commands(), cancelled);
					events.insert(events.end(), emitted.begin(), emitted.end());
				}
			});
		}
		GuiRouters[index].Forget();
		AdornmentRouters[index].Forget();
		GuiRouterWorlds[index] = {};
		GuiRouterStoreIdentities[index] = 0;
		GuiRouterRuntimeIdentities[index] = 0;
		DeliverViewportGuiEvents(shown, events);
	}

	uint64_t Editor::ViewportGuiRuntimeIdentity(WorldId world) const {
		for (const WorldRun &run : Runs) {
			if (run.World == world && run.Runtime != nullptr) return run.Runtime->Identity();
			for (const auto &link : run.Links)
				if (link != nullptr && link->ReplicaWorld() == world) return link->ReplicaRuntimeIdentity();
		}
		return 0;
	}

	void Editor::RetireWorldGuiInput(WorldId world) {
		for (size_t index = 0; index < GuiRouterWorlds.size(); ++index)
			if (GuiRouterWorlds[index] == world) RetireViewportGuiInput(index);
	}

	void Editor::RetireAllGuiInput() {
		for (size_t index = 0; index < GuiRouterWorlds.size(); ++index)
			if (GuiRouterWorlds[index].IsValid()) RetireViewportGuiInput(index);
	}

	void Editor::DeliverViewportGuiEvents(WorldId shown, std::span<const engine::gui::GuiEvent> events) {
		if (!events.empty()) {
			for (const WorldRun &run : Runs) {
				if (run.World == shown && run.Runtime != nullptr) {
					run.Runtime->DeliverGuiEvents(events);
					break;
				}
				const auto client = std::find_if(run.Links.begin(), run.Links.end(), [&](const auto &link) {
					return link != nullptr && link->ReplicaWorld() == shown;
				});
				if (client != run.Links.end()) {
					(void)(*client)->DeliverGuiEvents(events);
					break;
				}
			}
		}
	}

	void Editor::DrawGuiPreviewItems() {
		// The viewport last worked in, which is the one a person is looking at
		// while this menu holds the focus.
		GuiPreviewSettings &preview = PanelPreview(FocusedViewport);
		const char *states[] = {"State", "Hover", "Pressed"};

		ImGui::TextDisabled("viewport %zu", FocusedViewport + 1);
		ImGui::SetNextItemWidth(160.0f);
		ImGui::DragFloat("##gui-interface-scale", &preview.InterfaceScale, 0.01f, 0.1f, 4.0f, "UI %.2f");
		ImGui::SetNextItemWidth(160.0f);
		ImGui::DragFloat("##gui-text-scale", &preview.TextScale, 0.01f, 0.1f, 4.0f, "Text %.2f");
		ImGui::SetNextItemWidth(160.0f);
		if (const WorldId viewed = ViewportWorld(FocusedViewport); viewed.IsValid())
			(void)DrawLocalePicker("##gui-preview-locale", PreviewLocales(viewed));
		ImGui::Checkbox("Mark missing text", &preview.MarkMissing);
		ImGui::SetNextItemWidth(160.0f);
		int previewState = static_cast<int>(preview.State);
		if (ImGui::Combo("##gui-preview-state", &previewState, states, 3)) {
			preview.State = static_cast<GuiPreviewState>(previewState);
		}
	}
} // namespace studio
