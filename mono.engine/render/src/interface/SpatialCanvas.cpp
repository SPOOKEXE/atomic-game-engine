#include "resources/Primitives.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/core/math/Raycast.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Input.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/Query.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/interface/SpatialCanvas.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/ToolActivation.hpp>

#include <glm/gtc/matrix_inverse.hpp>

#include <algorithm>
#include <cmath>
#include <new>
#include <utility>
#include <vector>

namespace engine::render {

	namespace {
		using core::Vector2;
		using core::Vector3;
		using ecs::Entity;
		using ecs::Store;

		// What a collector is attached to: its own `Adornee`, or its parent.
		//
		// **The same rule `gui::AdorneeOf` applies to an adornment**, and it is
		// spelled again rather than shared because that function takes a
		// `gui::Adornment` and these are two other components. What matters is
		// that the rule agrees: set wins, an unset one means the parent, and a
		// set-but-dead one is nothing rather than silently falling back - an
		// `Adornee` pointing at a destroyed part is a collector about nothing,
		// and re-aiming it at whatever it is parented to would project it onto
		// the wrong object.
		Entity AttachedTo(const Store &store, Entity collector, Entity adornee) {
			if (adornee != ecs::NULL_ENTITY) {
				return store.Alive(adornee) ? adornee : ecs::NULL_ENTITY;
			}
			return store.ParentOf(collector);
		}

		// Whether a part covers a canvas behind it: only a fully opaque one
		// writes the depth the canvas is drawn against. The local player's own
		// character never does, so a body or a held tool in front of the camera
		// cannot make a panel unusable.
		bool CoversCanvas(const Store &store, Entity collider) {
			const scene::Visual *visual = store.Get<scene::Visual>(collider);
			if (visual == nullptr || visual->Transparency > 0.0f ||
				scene::LocalTransparencyOf(store, collider) > 0.0f)
				return false;
			const auto *local = store.Resource<scene::LocalPlayer>();
			if (local == nullptr || !store.Alive(local->Instance)) return true;
			const Entity character = scene::CharacterOf(store, local->Instance);
			return character == ecs::NULL_ENTITY || !store.IsDescendantOf(collider, character);
		}

		// Whether an opaque part stands between the pointer and where it meets a
		// canvas. The part the canvas is on never does: a face and the canvas a
		// hairline off it are one thing to whoever clicks.
		bool
		CanvasCovered(const Store &store, Entity collector, const SpatialPickRay &ray, float canvasDistance) {
			Entity adornee;
			if (const auto *surface = store.Get<gui::Surface>(collector)) adornee = surface->Adornee;
			if (const auto *billboard = store.Get<gui::Billboard>(collector)) adornee = billboard->Adornee;
			const Entity own = AttachedTo(store, collector, adornee);
			return physics::Raycast(
					   store,
					   core::Ray{ray.Origin, ray.Direction},
					   canvasDistance,
					   {.Ignore = {&own, 1},
						.Triggers = physics::QueryTriggers::Exclude,
						.Accept = CoversCanvas}
			)
				.has_value();
		}

		// Pixels per stud for a part-less surface that authored none.
		constexpr float DETACHED_PIXELS_PER_STUD = 50.0f;

		// A box at the origin whose `face` is `studs` across, with no depth,
		// so a surface with no part draws flat at the origin.
		scene::Bounds DetachedFace(gui::Face face, const Vector2 &studs) {
			const Vector2 half{studs.X * 0.5f, studs.Y * 0.5f};
			switch (face) {
			case gui::Face::Left:
			case gui::Face::Right:
				return scene::Bounds{Vector3{0.0f, half.Y, half.X}};
			case gui::Face::Top:
			case gui::Face::Bottom:
				return scene::Bounds{Vector3{half.X, 0.0f, half.Y}};
			case gui::Face::Front:
			case gui::Face::Back:
				break;
			}
			return scene::Bounds{Vector3{half.X, half.Y, 0.0f}};
		}

		// The two stud extents of one face of a box.
		//
		// A face is named by the axis it points along, so its extent is the
		// *other* two - and which of those is the canvas's width is what decides
		// whether a sign reads upright or sideways. Front and back look down Z,
		// so they span X across and Y up; left and right look down X and span Z
		// and Y; top and bottom look down Y and span X and Z.
		Vector2 FaceExtent(gui::Face face, const Vector3 &halfExtent) {
			const Vector3 full{halfExtent.X * 2.0f, halfExtent.Y * 2.0f, halfExtent.Z * 2.0f};

			switch (face) {
			case gui::Face::Front:
			case gui::Face::Back:
				return Vector2{full.X, full.Y};
			case gui::Face::Left:
			case gui::Face::Right:
				return Vector2{full.Z, full.Y};
			case gui::Face::Top:
			case gui::Face::Bottom:
				return Vector2{full.X, full.Z};
			}
			return Vector2{full.X, full.Y};
		}

		Vector3 FaceNormal(gui::Face face) {
			switch (face) {
			case gui::Face::Right:
				return Vector3{1.0f, 0.0f, 0.0f};
			case gui::Face::Top:
				return Vector3{0.0f, 1.0f, 0.0f};
			case gui::Face::Back:
				return Vector3{0.0f, 0.0f, 1.0f};
			case gui::Face::Left:
				return Vector3{-1.0f, 0.0f, 0.0f};
			case gui::Face::Bottom:
				return Vector3{0.0f, -1.0f, 0.0f};
			case gui::Face::Front:
				return Vector3{0.0f, 0.0f, -1.0f};
			}
			return Vector3{0.0f, 0.0f, -1.0f};
		}

		// How far off a face a canvas floats before its own `ZOffset` is added.
		//
		// A canvas exactly on a face is coplanar with it and z-fights, which
		// reads as the sign flickering rather than as a depth precision problem -
		// so the bias is unconditional and `SurfaceGui.ZOffset` adds to it rather
		// than replacing it. See `gui::Surface::ZOffset`.
		constexpr float SURFACE_BIAS = 1.0e-3f;

		void FaceCanvas(
			gui::Face face,
			const scene::Transform &placement,
			const scene::Bounds &bounds,
			float zOffset,
			gui::SpatialCanvas &canvas
		) {
			Vector3 localRight;
			Vector3 localDown;
			float reach = 0.0f;
			switch (face) {
			case gui::Face::Right:
				localRight = Vector3{0.0f, 0.0f, -1.0f};
				localDown = Vector3{0.0f, -1.0f, 0.0f};
				reach = bounds.HalfExtent.X;
				break;
			case gui::Face::Top:
				localRight = Vector3{1.0f, 0.0f, 0.0f};
				localDown = Vector3{0.0f, 0.0f, 1.0f};
				reach = bounds.HalfExtent.Y;
				break;
			case gui::Face::Back:
				localRight = Vector3{1.0f, 0.0f, 0.0f};
				localDown = Vector3{0.0f, -1.0f, 0.0f};
				reach = bounds.HalfExtent.Z;
				break;
			case gui::Face::Left:
				localRight = Vector3{0.0f, 0.0f, 1.0f};
				localDown = Vector3{0.0f, -1.0f, 0.0f};
				reach = bounds.HalfExtent.X;
				break;
			case gui::Face::Bottom:
				localRight = Vector3{1.0f, 0.0f, 0.0f};
				localDown = Vector3{0.0f, 0.0f, -1.0f};
				reach = bounds.HalfExtent.Y;
				break;
			case gui::Face::Front:
				localRight = Vector3{-1.0f, 0.0f, 0.0f};
				localDown = Vector3{0.0f, -1.0f, 0.0f};
				reach = bounds.HalfExtent.Z;
				break;
			}

			const Vector2 extent = FaceExtent(face, bounds.HalfExtent);
			const Vector3 normal = placement.Frame.VectorToWorldSpace(FaceNormal(face));
			canvas.Normal = normal;
			canvas.AxisX = placement.Frame.VectorToWorldSpace(localRight) * extent.X;
			canvas.AxisY = placement.Frame.VectorToWorldSpace(localDown) * extent.Y;
			const Vector3 centre = placement.Frame.Position + normal * reach;
			canvas.Origin =
				centre - canvas.AxisX * 0.5f - canvas.AxisY * 0.5f + normal * (SURFACE_BIAS + zOffset);
		}

		bool SameCanvas(const gui::SpatialCanvas &a, const gui::SpatialCanvas &b) {
			return a.Size == b.Size && a.Origin == b.Origin && a.AxisX == b.AxisX && a.AxisY == b.AxisY &&
				   a.WorldSize == b.WorldSize && a.BillboardStuds == b.BillboardStuds &&
				   a.BillboardPixels == b.BillboardPixels && a.Normal == b.Normal &&
				   a.LightInfluence == b.LightInfluence && a.Brightness == b.Brightness &&
				   a.MaxDistance == b.MaxDistance && a.CurrentDistance == b.CurrentDistance &&
				   a.Kind == b.Kind && a.AlwaysOnTop == b.AlwaysOnTop && a.Visible == b.Visible &&
				   a.Interactive == b.Interactive;
		}

		// How many pixels one stud covers at a given distance from the camera.
		//
		// Half the picture's height covers `d / Zoom` studs at distance `d` from the
		// viewer, and that is half the viewport's height in pixels. Vertical rather
		// than horizontal because `scene::Camera` stores the vertical one and
		// because a wider window is meant to show more world, not a bigger one.
		//
		// @return Zero when the camera is degenerate or the point is on top of
		//         it, which the caller reads as "do not resolve this".
		float PixelsPerStud(const scene::Viewer &viewer, float distance, float height) {
			if (!(distance > 0.0f) || !(viewer.Zoom > 0.0f) || !(height > 0.0f)) {
				return 0.0f;
			}
			return height * 0.5f * viewer.Zoom / distance;
		}
		std::optional<gui::SpatialCanvas> ResolveSurfaceCanvas(
			const Store &store, Entity collector, const gui::Surface &surface, const scene::Viewer *viewer
		) {
			gui::SpatialCanvas canvas;

			const Entity part = AttachedTo(store, collector, surface.Adornee);
			const scene::Bounds *bounds = part != ecs::NULL_ENTITY ? store.Get<scene::Bounds>(part) : nullptr;
			const scene::Transform *placement =
				part != ecs::NULL_ENTITY ? store.Get<scene::Transform>(part) : nullptr;

			// **Nothing to sit on draws at the origin.** An unset or dead
			// `Adornee` under something that is not a part has no face, so the
			// canvas stands at the world origin at its authored pixel size, and
			// its `Face` and `ZOffset` still apply. Drawing it nowhere hid a board
			// an imported place relied on; drawing it on screen covered the view.
			const scene::Transform origin{};
			scene::Bounds detached;
			const bool attached = bounds != nullptr && placement != nullptr;
			if (!attached) {
				const float perStud =
					surface.PixelsPerStud > 0.0f ? surface.PixelsPerStud : DETACHED_PIXELS_PER_STUD;
				detached = DetachedFace(
					surface.On, Vector2{surface.CanvasSize.X / perStud, surface.CanvasSize.Y / perStud}
				);
				bounds = &detached;
				placement = &origin;
			}

			if (attached && surface.Sizing == gui::SurfaceSizingMode::PixelsPerStud &&
				!(surface.PixelsPerStud > 0.0f)) {
				return {};
			}

			canvas.Kind = gui::SpatialCanvasKind::Surface;
			canvas.Size = surface.CanvasSize;
			if (attached && surface.Sizing == gui::SurfaceSizingMode::PixelsPerStud) {
				const Vector2 studs = FaceExtent(surface.On, bounds->HalfExtent);
				canvas.Size = Vector2{studs.X * surface.PixelsPerStud, studs.Y * surface.PixelsPerStud};
			}
			canvas.LightInfluence = std::clamp(surface.LightInfluence, 0.0f, 1.0f);
			canvas.Brightness = std::max(surface.Brightness, 0.0f);
			canvas.AlwaysOnTop = surface.AlwaysOnTop;
			canvas.Interactive = surface.Active;
			canvas.MaxDistance = surface.MaxDistance;
			FaceCanvas(surface.On, *placement, *bounds, surface.ZOffset, canvas);

			// **Measured to the canvas's own centre rather than to the part's**,
			// which is the difference a `PixelsPerStud` sign on the end of a long
			// wall notices: the part's origin can be tens of studs from the face
			// being drawn, and a range test against it fades out a sign the player
			// is standing in front of.
			//
			// **A world with no camera is not culled at all**, rather than culled
			// against a distance of zero. That is the honest reading of "nobody
			// has measured this yet", and it is what keeps a headless layout test
			// asserting the same rectangle whether or not a camera exists.
			if (viewer != nullptr) {
				const Vector3 centre = canvas.Origin + canvas.AxisX * 0.5f + canvas.AxisY * 0.5f;
				canvas.CurrentDistance = (centre - viewer->Position).Magnitude() * viewer->DistanceScale();
				canvas.Visible =
					!(surface.MaxDistance > 0.0f && canvas.CurrentDistance > surface.MaxDistance);
			}

			return canvas;
		}

		std::optional<gui::SpatialCanvas> ResolveBillboardCanvas(
			const Store &store,
			Entity collector,
			const gui::Billboard &billboard,
			const gui::Screen &screen,
			const scene::Viewer *viewer,
			const core::CFrame &eyeFrame
		) {
			gui::SpatialCanvas canvas;

			const Entity part = AttachedTo(store, collector, billboard.Adornee);
			const scene::Transform *frame =
				part != ecs::NULL_ENTITY ? store.Get<scene::Transform>(part) : nullptr;
			const scene::Bounds *bounds = part != ecs::NULL_ENTITY ? store.Get<scene::Bounds>(part) : nullptr;

			// Nothing placed to hang off anchors at the origin; the studs
			// offsets below still move it from there.
			const scene::Transform origin{};
			if (frame == nullptr) {
				frame = &origin;
				bounds = nullptr;
			}

			// An attachment is a point with no box, placed through its parent.
			scene::Transform point;
			if (part != ecs::NULL_ENTITY && store.Get<scene::Attachment>(part) != nullptr) {
				point.Frame = scene::ResolveAttachment(store, part);
				frame = &point;
			}

			if (viewer == nullptr) {
				return {};
			}

			const float scale = viewer->DistanceScale();
			const float measured = (frame->Frame.Position - viewer->Position).Magnitude() * scale;

			// **The size is computed from the stepped distance and the range test
			// from the measured one.** `DistanceStep` exists to stop text
			// re-fitting every frame a player walks, which is a fact about the
			// scale; quantising the *cull* as well would make a billboard at the
			// limit appear and disappear a step early or late for no stated
			// reason. Roblox's `CurrentDistance` is the stepped one, so that is
			// what is stored.
			const float distance =
				billboard.DistanceStep > 0.0f
					? std::round(measured / billboard.DistanceStep) * billboard.DistanceStep
					: measured;

			// **The adornee's own position, and none of the three offsets.**
			// They move where a billboard is *drawn*, which is the projection's
			// job; folding them in here would make the canvas of a billboard
			// with a world-space offset differ from the canvas of one without,
			// for a difference the author expressed as a position.
			const float perStud = PixelsPerStud(*viewer, distance / scale, screen.Height);
			if (!(perStud > 0.0f)) {
				return {};
			}

			// **Scale is studs and offset is pixels**, which is Roblox's reading
			// of a `BillboardGui`'s `Size` and the one thing about this class
			// that surprises people: the same `UDim2` means something different
			// here than it does on everything else in the tree.
			canvas.Kind = gui::SpatialCanvasKind::Billboard;
			canvas.Size = Vector2{
				billboard.Size.X.Offset + billboard.Size.X.Scale * perStud,
				billboard.Size.Y.Offset + billboard.Size.Y.Scale * perStud,
			};
			canvas.WorldSize = Vector2{
				billboard.Size.X.Scale + billboard.Size.X.Offset / perStud,
				billboard.Size.Y.Scale + billboard.Size.Y.Offset / perStud,
			};
			canvas.BillboardStuds = Vector2{billboard.Size.X.Scale, billboard.Size.Y.Scale};
			canvas.BillboardPixels = Vector2{billboard.Size.X.Offset, billboard.Size.Y.Offset};
			canvas.Origin = frame->Frame.Position + billboard.StudsOffsetWorldSpace +
							eyeFrame.RightVector() * billboard.StudsOffset.X +
							eyeFrame.UpVector() * billboard.StudsOffset.Y +
							eyeFrame.LookVector() * billboard.StudsOffset.Z;
			if (bounds != nullptr) {
				const Vector3 extents{
					bounds->HalfExtent.X * billboard.ExtentsOffset.X,
					bounds->HalfExtent.Y * billboard.ExtentsOffset.Y,
					bounds->HalfExtent.Z * billboard.ExtentsOffset.Z,
				};

				// **Both offsets add; neither overrides the other.** The local one
				// turns with the adornee and the world one does not, which is what
				// makes an arrow on a spinning part and a name tag above it two
				// settings of one pair rather than two mutually exclusive modes.
				canvas.Origin = canvas.Origin + frame->Frame.VectorToWorldSpace(extents) +
								Vector3{
									bounds->HalfExtent.X * billboard.ExtentsOffsetWorldSpace.X,
									bounds->HalfExtent.Y * billboard.ExtentsOffsetWorldSpace.Y,
									bounds->HalfExtent.Z * billboard.ExtentsOffsetWorldSpace.Z,
								};
			}

			// **`SizeOffset` moves the anchor and therefore the origin**, which is
			// where it has to be applied: the origin is the billboard's centre and
			// every reader downstream - the projection, the pointer, the draw -
			// takes it as such. Roblox's sign convention is that a positive offset
			// moves the *anchor* towards the bottom left, so the quad moves the
			// other way, which is the negation below.
			canvas.Origin = canvas.Origin -
							eyeFrame.RightVector() * (billboard.SizeOffset.X * canvas.WorldSize.X) +
							eyeFrame.UpVector() * (billboard.SizeOffset.Y * canvas.WorldSize.Y);

			canvas.LightInfluence = std::clamp(billboard.LightInfluence, 0.0f, 1.0f);
			canvas.Brightness = std::max(billboard.Brightness, 0.0f);
			canvas.AlwaysOnTop = billboard.AlwaysOnTop;
			canvas.Interactive = billboard.Active;
			canvas.MaxDistance = billboard.MaxDistance;
			canvas.CurrentDistance = distance;
			canvas.Visible = !(billboard.MaxDistance > 0.0f && measured > billboard.MaxDistance);
			return canvas;
		}

		std::optional<gui::SpatialCanvas> ResolveCurrentSpatialCanvas(
			const Store &store,
			Entity collector,
			const gui::Screen &screen,
			const scene::Camera *camera,
			const core::CFrame *geometryFrame
		) {
			if (!store.Alive(collector) || ((camera == nullptr) != (geometryFrame == nullptr))) return {};
			const core::CFrame eyeFrame = camera != nullptr ? *geometryFrame : core::CFrame{};
			std::optional<scene::Viewer> viewer;
			if (camera != nullptr) viewer = scene::ViewerOf(eyeFrame, *camera).Afar();
			const scene::Viewer *const seen = viewer ? &*viewer : nullptr;
			if (const auto *billboard = store.Get<gui::Billboard>(collector))
				return ResolveBillboardCanvas(store, collector, *billboard, screen, seen, eyeFrame);
			if (const auto *surface = store.Get<gui::Surface>(collector))
				return ResolveSurfaceCanvas(store, collector, *surface, seen);
			if (const auto *canvas = store.Get<gui::SpatialCanvas>(collector)) return *canvas;
			return {};
		}
	}

	size_t ResolveSpatialCanvases(Store &store, const gui::Screen &screen) {
		return ResolveSpatialCanvases(store, screen, nullptr, nullptr);
	}

	size_t ResolveSpatialCanvases(
		Store &store,
		const gui::Screen &screen,
		const scene::Camera *requestedCamera,
		const core::CFrame *requestedFrame
	) {
		ENGINE_PROFILE_CAT("gui canvases", engine::core::ProfileCategory::Interface);

		// **Collected before anything is written**, which is `gui::Layout`'s own
		// argument in as many words: adding `SpatialCanvas` to a collector that
		// has never had one moves its row between archetypes, and moving a row
		// out from under the query walking it is what `Store::Each`'s deferral
		// exists to prevent.
		struct Pending {
			Entity Collector;
			gui::SpatialCanvas Canvas;
			bool Resolved = false;
			// Unresolved and never drawable as it stands: hidden rather than
			// left to the authored-size fallback, which would draw it as screen
			// space. See the loop below.
			bool Hide = false;
			// The canvas it has is this one to the bit.
			bool Held = false;
		};

		std::vector<Pending> pending;

		// The camera, once. A world with no live camera resolves no billboard -
		// there is nothing to measure a stud against - but its surface guis are
		// unaffected, because a face's stud extent is a fact about the part.
		std::optional<scene::Viewer> viewer;
		core::CFrame eyeFrame;

		if (requestedCamera != nullptr && requestedFrame != nullptr) {
			eyeFrame = *requestedFrame;
			viewer = scene::ViewerOf(eyeFrame, *requestedCamera).Afar();
		} else if (const scene::ActiveCamera *active = store.Resource<scene::ActiveCamera>();
				   active != nullptr && active->Entity != ecs::NULL_ENTITY) {
			const scene::Camera *camera = store.Get<scene::Camera>(active->Entity);
			const scene::Transform *frame = store.Get<scene::Transform>(active->Entity);

			if (camera != nullptr && frame != nullptr) {
				eyeFrame = frame->Frame;
				viewer = scene::ViewerOf(eyeFrame, *camera).Afar();
			}
		}
		const scene::Viewer *const seen = viewer ? &*viewer : nullptr;

		store.Each<const gui::Surface>([&](Entity collector, const gui::Surface &surface) {
			const auto canvas = ResolveSurfaceCanvas(store, collector, surface, seen);
			const auto *held = store.Get<gui::SpatialCanvas>(collector);
			// A surface needs no camera and a part-less one stands at the origin,
			// so one that still does not resolve is never drawable.
			pending.push_back(
				{collector,
				 canvas.value_or(gui::SpatialCanvas{}),
				 canvas.has_value(),
				 !canvas.has_value(),
				 canvas && held != nullptr && SameCanvas(*held, *canvas)}
			);
		});
		// With no camera a billboard is only unmeasured, and keeps its offset. With a camera that
		// still could not size it, it is never drawable.
		const auto unsized = [&](Entity collector) {
			return Pending{.Collector = collector, .Canvas = {}, .Hide = seen != nullptr};
		};

		// Every billboard is another size from another place, and an imported town has thousands, so
		// a camera that moves has them worked out on every core. Each worker writes the canvas a
		// billboard already has where it lies, and what was written is marked after, in one go.
		enum class Outcome : uint8_t { Same, Written, Unsized };
		struct Row {
			Entity Collector;
			const gui::Billboard *Billboard;
			// Only this call may write through it, and only until the marks below.
			gui::SpatialCanvas *Canvas;
			Outcome Result = Outcome::Unsized;
		};
		const size_t billboards = store.CountMatching<gui::Billboard>();
		std::vector<Row> rows;
		rows.reserve(billboards);
		// Asked for as const, since a mutable term would tell the store that canvases can change
		// without a mark from here on, and the interface would look all of them over each frame.
		store.Each<const gui::Billboard, const gui::SpatialCanvas>(
			[&](Entity collector, const gui::Billboard &billboard, const gui::SpatialCanvas &canvas) {
				rows.push_back({collector, &billboard, const_cast<gui::SpatialCanvas *>(&canvas)});
			}
		);
		if (rows.size() != billboards) {
			store.Each<const gui::Billboard>([&](Entity collector, const gui::Billboard &billboard) {
				if (store.Get<gui::SpatialCanvas>(collector) != nullptr) return;
				const auto canvas =
					ResolveBillboardCanvas(store, collector, billboard, screen, seen, eyeFrame);
				pending.push_back(
					canvas ? Pending{.Collector = collector, .Canvas = *canvas, .Resolved = true}
						   : unsized(collector)
				);
			});
		}
		constexpr size_t BILLBOARD_GRAIN = 128, BILLBOARD_FLOOR = 512;
		parallel::Jobs::For(
			rows.size(),
			BILLBOARD_GRAIN,
			[&, &reader = std::as_const(store)](size_t begin, size_t end) {
				for (size_t at = begin; at < end; ++at) {
					Row &row = rows[at];
					const auto canvas =
						ResolveBillboardCanvas(reader, row.Collector, *row.Billboard, screen, seen, eyeFrame);
					if (!canvas) continue;
					row.Result = SameCanvas(*row.Canvas, *canvas) ? Outcome::Same : Outcome::Written;
					if (row.Result == Outcome::Written) *row.Canvas = *canvas;
				}
			},
			BILLBOARD_FLOOR
		);

		size_t resolved = 0;
		bool written = false;
		for (const Row &row : rows) {
			if (row.Result == Outcome::Unsized)
				pending.push_back(unsized(row.Collector));
			else
				++resolved;
			written = written || row.Result == Outcome::Written;
		}
		// A write tells everything that watches the interface to look again, so a still sign seen by
		// a still camera makes none.
		if (written) {
			// The marks go through the tables in the order the rows were met in.
			auto keep = [&rows, next = size_t{0}](Entity entity) mutable {
				if (next >= rows.size() || rows[next].Collector != entity)
					next =
						static_cast<size_t>(std::ranges::find(rows, entity, &Row::Collector) - rows.begin());
				return next < rows.size() && rows[next++].Result == Outcome::Written;
			};
			store.MarkChangedWhereRaw(
				ecs::Components::Of<gui::SpatialCanvas>(),
				ecs::Components::Of<gui::Billboard>(),
				{},
				[](void *context, Entity entity) {
					return (*static_cast<decltype(keep) *>(context))(entity);
				},
				&keep
			);
		}

		for (const Pending &entry : pending) {
			if (entry.Resolved) {
				if (!entry.Held) store.Set(entry.Collector, entry.Canvas);
				resolved++;
				continue;
			}

			// **Hidden rather than removed when it can never draw.** A
			// collector with no canvas is laid out against its authored size and
			// compiled as screen space, so a spatial collector that cannot
			// resolve - a `PixelsPerStud` surface with no rate, say - would draw
			// flat over the viewport. A hidden canvas keeps it spatial and draws
			// nothing. Either way the canvas the last resolving frame wrote
			// is replaced, so a stale one cannot stay looking correct.
			const gui::SpatialCanvas *current = store.Get<gui::SpatialCanvas>(entry.Collector);
			if (!entry.Hide) {
				if (current != nullptr) store.Remove<gui::SpatialCanvas>(entry.Collector);
				continue;
			}
			if (current != nullptr && !current->Visible) continue;
			gui::SpatialCanvas hidden;
			hidden.Visible = false;
			store.Set(entry.Collector, hidden);
		}

		return resolved;
	}

	bool MatchesSpatialCollectors(
		Store &store,
		const gui::PointerFrame &frame,
		const gui::Screen &screen,
		const scene::Camera *camera,
		const core::CFrame *geometryFrame
	) {
		if (!frame.Valid() || frame.StoreIdentity() != store.Identity() ||
			((camera == nullptr) != (geometryFrame == nullptr)))
			return false;
		const auto resolve = [&](Entity collector) -> std::optional<gui::SpatialCanvas> {
			return ResolveCurrentSpatialCanvas(store, collector, screen, camera, geometryFrame);
		};
		try {
			std::vector<uint64_t> displayed;
			displayed.reserve(frame.SpatialCanvasCount());
			for (size_t index = 0; index < frame.SpatialCanvasCount(); ++index) {
				Entity collector;
				gui::SpatialCanvas saved;
				if (!frame.SpatialCanvasAt(index, collector, saved)) return false;
				const auto current = resolve(collector);
				if (!current || !SameCanvas(saved, *current)) return false;
				displayed.push_back(collector.Id);
			}
			std::sort(displayed.begin(), displayed.end());
			bool unchanged = true;
			const auto checkNew = [&](Entity collector) {
				if (!unchanged || std::binary_search(displayed.begin(), displayed.end(), collector.Id))
					return;
				if (resolve(collector)) unchanged = false;
			};
			store.Each<const gui::Surface>([&](Entity entity, const gui::Surface &) { checkNew(entity); });
			store.Each<const gui::Billboard>([&](Entity entity, const gui::Billboard &) {
				checkNew(entity);
			});
			store.Each<const gui::SpatialCanvas>([&](Entity entity, const gui::SpatialCanvas &) {
				checkNew(entity);
			});
			return unchanged;
		} catch (const std::bad_alloc &) {
			return false;
		}
	}

	bool SpatialCollectorResolvable(
		const Store &store,
		Entity collector,
		const gui::Screen &screen,
		const scene::Camera *camera,
		const core::CFrame *geometryFrame
	) {
		const auto canvas = ResolveCurrentSpatialCanvas(store, collector, screen, camera, geometryFrame);
		return canvas && canvas->Interactive && canvas->Visible && canvas->Size.X > 0.0f &&
			   canvas->Size.Y > 0.0f;
	}

	bool SpatialDepthPixel(
		const gui::Screen &screen,
		const gui::Pointer &pointer,
		const SpatialDepthFrameInfo &frame,
		uint32_t &x,
		uint32_t &y
	) {
		if (!pointer.Inside || !std::isfinite(screen.Width) || !std::isfinite(screen.Height) ||
			!(screen.Width > 0.0f) || !(screen.Height > 0.0f) || !frame.Width || !frame.Height ||
			!std::isfinite(pointer.Position.X) || !std::isfinite(pointer.Position.Y) ||
			pointer.Position.X < 0.0f || pointer.Position.Y < 0.0f || pointer.Position.X >= screen.Width ||
			pointer.Position.Y >= screen.Height)
			return false;
		x = static_cast<uint32_t>(double(pointer.Position.X) / screen.Width * frame.Width);
		y = static_cast<uint32_t>(double(pointer.Position.Y) / screen.Height * frame.Height);
		return true;
	}

	bool MakeSpatialPickRay(
		const gui::Screen &screen,
		const gui::Pointer &pointer,
		const SpatialDepthFrameInfo &frame,
		SpatialPickRay &ray
	) {
		if (!pointer.Inside || !(screen.Width > 0.0f) || !(screen.Height > 0.0f)) return false;
		// In doubles: a lens far from the origin has its way ahead in the last digits.
		const glm::dmat4 inverse = glm::inverse(glm::dmat4(frame.ViewProjection));
		const auto derive =
			[&](double logicalX, double logicalY, Vector3 &origin, Vector3 &direction, float &length) {
				const double x = logicalX / screen.Width * 2.0 - 1.0;
				const double y = 1.0 - logicalY / screen.Height * 2.0;
				const glm::dvec4 near = inverse * glm::dvec4{x, y, 0.0, 1.0};
				const glm::dvec4 far = inverse * glm::dvec4{x, y, 1.0, 1.0};
				if (!std::isfinite(near.w) || !std::isfinite(far.w) || std::abs(near.w) <= 1.0e-6)
					return false;
				const glm::dvec3 from = glm::dvec3(near) / near.w;
				// A lens far from the origin has no far plane, and one may be too far off to divide by.
				const bool ends = std::abs(far.w) > 1.0e-6;
				const glm::dvec3 along =
					ends ? glm::dvec3(far) / far.w - from : glm::dvec3(far) - from * far.w;
				const double reach = glm::length(along);
				if (!std::isfinite(reach) || !(reach > 0.0)) return false;
				origin = {float(from.x), float(from.y), float(from.z)};
				direction = {float(along.x / reach), float(along.y / reach), float(along.z / reach)};
				length = ends ? float(reach) : 1.0e9f;
				return true;
			};
		SpatialPickRay candidate;
		if (!derive(
				pointer.Position.X,
				pointer.Position.Y,
				candidate.Origin,
				candidate.Direction,
				candidate.Length
			))
			return false;
		candidate.LogicalHeight = screen.Height;
		uint32_t pixelX = 0, pixelY = 0;
		if (SpatialDepthPixel(screen, pointer, frame, pixelX, pixelY)) {
			const double pixelCenterX = (double(pixelX) + 0.5) * screen.Width / frame.Width;
			const double pixelCenterY = (double(pixelY) + 0.5) * screen.Height / frame.Height;
			candidate.HasPixelRay = derive(
				pixelCenterX,
				pixelCenterY,
				candidate.PixelOrigin,
				candidate.PixelDirection,
				candidate.PixelLength
			);
			if (!candidate.HasPixelRay) return false;
		}
		ray = candidate;
		return true;
	}

	bool ProjectSpatialCollector(
		const SpatialCollector &collector,
		const SpatialDepthFrameInfo &frame,
		const SpatialPickRay &ray,
		bool captured,
		SpatialPickCandidate &candidate
	) {
		const gui::SpatialCanvas &spatial = collector.Canvas;
		if (!std::isfinite(ray.Length) || !(ray.Length > 0.0f) || !std::isfinite(ray.LogicalHeight) ||
			!(ray.LogicalHeight > 0.0f))
			return false;
		if (!spatial.Interactive || !spatial.Visible || !(spatial.Size.X > 0.0f) || !(spatial.Size.Y > 0.0f))
			return false;
		const core::CFrame &eye = frame.GeometryFrame;
		// The same range the draw keeps to, so what is seen can be clicked.
		const scene::Viewer afar =
			scene::ViewerOf(eye, frame.ViewProjection * frame.CameraFrame.ToMatrix()).Afar();
		if (spatial.MaxDistance > 0.0f &&
			(afar.Position - spatial.Origin).Magnitude() * afar.DistanceScale() > spatial.MaxDistance)
			return false;
		Vector3 origin = spatial.Origin;
		Vector3 axisX = spatial.AxisX;
		Vector3 axisY = spatial.AxisY;
		Vector3 normal = spatial.Normal;
		if (spatial.Kind == gui::SpatialCanvasKind::Surface &&
			!CanvasFacesViewer(normal, eye.Position - spatial.Origin))
			return false;
		if (spatial.Kind == gui::SpatialCanvasKind::Billboard) {
			const Vector3 up = eye.UpVector();
			const SpatialQuad quad = BillboardQuad(
				spatial.Origin,
				eye.RightVector(),
				up,
				eye.Position - spatial.Origin,
				spatial.BillboardStuds,
				spatial.BillboardPixels,
				CanvasPixelsPerStud(frame.ViewProjection, spatial.Origin, up, ray.LogicalHeight),
				eye.LookVector() * -1.0f
			);
			origin = quad.Origin;
			axisX = quad.AxisX;
			axisY = quad.AxisY;
			normal = eye.LookVector() * -1.0f;
		}
		// A surface canvas is only met from its front.
		if (spatial.Kind == gui::SpatialCanvasKind::Surface && ray.Direction.Dot(normal) >= 0.0f)
			return false;
		const auto distance =
			core::math::raycast::Plane({ray.Origin, ray.Direction}, {origin, normal}, ray.Length);
		if (!distance) return false;
		const Vector3 hit = ray.Origin + ray.Direction * *distance;
		const Vector3 local = hit - origin;
		const float xSpan = axisX.Dot(axisX), ySpan = axisY.Dot(axisY);
		if (!(xSpan > 0.0f) || !(ySpan > 0.0f)) return false;
		const float across = local.Dot(axisX) / xSpan, down = local.Dot(axisY) / ySpan;
		if (!std::isfinite(across) || !std::isfinite(down) ||
			(!captured && (across < 0.0f || across > 1.0f || down < 0.0f || down > 1.0f)))
			return false;
		const Vector2 position{across * spatial.Size.X, down * spatial.Size.Y};
		if (!std::isfinite(position.X) || !std::isfinite(position.Y)) return false;
		Vector3 depthHit = hit;
		if (ray.HasPixelRay && !captured) {
			if (!std::isfinite(ray.PixelLength) || !(ray.PixelLength > 0.0f)) return false;
			const auto pixelDistance = core::math::raycast::Plane(
				{ray.PixelOrigin, ray.PixelDirection}, {origin, normal}, ray.PixelLength
			);
			if (!pixelDistance) return false;
			depthHit = ray.PixelOrigin + ray.PixelDirection * *pixelDistance;
			const Vector3 pixelLocal = depthHit - origin;
			const float pixelAcross = pixelLocal.Dot(axisX) / xSpan;
			const float pixelDown = pixelLocal.Dot(axisY) / ySpan;
			if (!std::isfinite(pixelAcross) || !std::isfinite(pixelDown) || pixelAcross < 0.0f ||
				pixelAcross > 1.0f || pixelDown < 0.0f || pixelDown > 1.0f)
				return false;
		}
		const glm::vec4 clip = frame.ViewProjection * glm::vec4{depthHit.X, depthHit.Y, depthHit.Z, 1.0f};
		if (!std::isfinite(clip.z) || !std::isfinite(clip.w) || clip.w == 0.0f) return false;
		const float depth = clip.z / clip.w;
		if (!std::isfinite(depth)) return false;
		candidate = {collector.Collector, position, *distance, depth, spatial.AlwaysOnTop};
		return true;
	}

	bool ConsiderSpatialCandidate(
		SpatialPickSelection &selection,
		const SpatialPickCandidate &candidate,
		size_t paintOrder,
		std::optional<float> sceneDepth,
		bool bypassOcclusion
	) {
		if (candidate.Collector == ecs::NULL_ENTITY || !std::isfinite(candidate.Distance) ||
			candidate.Distance < 0.0f || !std::isfinite(candidate.DeviceDepth))
			return false;
		if (!candidate.AlwaysOnTop && !bypassOcclusion) {
			if (!sceneDepth || !std::isfinite(*sceneDepth) || *sceneDepth < 0.0f || *sceneDepth > 1.0f ||
				candidate.DeviceDepth > *sceneDepth)
				return false;
		}
		const auto &previous = selection.Candidate;
		const bool wins = !selection.HasCandidate || (candidate.AlwaysOnTop && !previous.AlwaysOnTop) ||
						  (candidate.AlwaysOnTop == previous.AlwaysOnTop &&
						   (candidate.AlwaysOnTop ? paintOrder > selection.PaintOrder
												  : candidate.Distance < previous.Distance ||
														(candidate.Distance == previous.Distance &&
														 paintOrder > selection.PaintOrder)));
		if (!wins) return false;
		selection = {candidate, paintOrder, true};
		return true;
	}

	bool ResolveSpatialPointer(
		Store &store,
		const gui::DrawList &list,
		const gui::Screen &screen,
		const gui::Pointer &pointer,
		const gui::Router &router,
		SpatialPointer &out,
		const scene::Camera *requestedCamera,
		const core::CFrame *requestedFrame,
		float projectionAspect,
		const core::CFrame *requestedGeometryFrame
	) {
		if (!pointer.Inside || screen.Width <= 0.0f || screen.Height <= 0.0f) {
			return false;
		}

		const scene::Camera *lens = requestedCamera;
		const core::CFrame *frame = requestedFrame;
		if (lens == nullptr || frame == nullptr) {
			const scene::ActiveCamera *active = store.Resource<scene::ActiveCamera>();
			if (active == nullptr || active->Entity == ecs::NULL_ENTITY) {
				return false;
			}
			lens = store.Get<scene::Camera>(active->Entity);
			const scene::Transform *camera = store.Get<scene::Transform>(active->Entity);
			if (lens == nullptr || camera == nullptr) {
				return false;
			}
			frame = &camera->Frame;
		}
		const core::CFrame &geometryFrame =
			requestedGeometryFrame != nullptr ? *requestedGeometryFrame : *frame;

		const float aspect = projectionAspect > 0.0f ? projectionAspect : screen.Width / screen.Height;
		SpatialDepthFrameInfo projection;
		projection.ViewProjection = scene::ResolveCamera(*frame, *lens, aspect).ViewProjection;
		projection.GeometryFrame = geometryFrame;
		SpatialPickRay pickRay;
		if (!MakeSpatialPickRay(screen, pointer, projection, pickRay)) return false;

		SpatialPickSelection selection;
		const Entity capturedCollector = router.CapturedCollector(store, pointer.Finger);

		store.Each<const gui::SpatialCanvas>([&](Entity collector, const gui::SpatialCanvas &spatial) {
			SpatialPickCandidate projected;
			if (!ProjectSpatialCollector(
					{collector, spatial}, projection, pickRay, collector == capturedCollector, projected
				))
				return;
			const Vector2 canvas = projected.Position;
			auto candidate = pointer;
			candidate.Position = canvas;
			candidate.Collector = collector;
			candidate.ScreenOnly = false;
			if (!router.WantsPointer(store, list, candidate)) {
				return;
			}
			if (!projected.AlwaysOnTop && collector != capturedCollector &&
				CanvasCovered(store, collector, pickRay, projected.Distance)) {
				return;
			}

			size_t paintOrder = 0;
			for (size_t index = list.Commands.size(); index > 0; index--) {
				if (list.Commands[index - 1].Collector == collector &&
					gui::ContainsDrawCommand(store, list, list.Commands[index - 1], canvas)) {
					paintOrder = index;
					break;
				}
			}

			if (!ConsiderSpatialCandidate(selection, projected, paintOrder, {}, true)) return;

			out.Collector = collector;
			out.Position = canvas;
		});

		return selection.HasCandidate;
	}

	bool HeldToolTakesPress(const Store &store, Entity collector) {
		const gui::Surface *surface = store.Get<gui::Surface>(collector);
		const gui::SpatialCanvas *canvas = store.Get<gui::SpatialCanvas>(collector);
		if (surface == nullptr || canvas == nullptr) return false;
		if (scene::ClickedTool(store) == ecs::NULL_ENTITY) return false;

		const Entity player = store.Resource<scene::LocalPlayer>()->Instance;
		const scene::Character *character = store.Get<scene::Character>(scene::CharacterOf(store, player));
		const scene::Transform *root =
			character == nullptr ? nullptr : store.Get<scene::Transform>(character->Root);
		if (root == nullptr) return false;

		const Vector3 offset = root->Frame.Position - canvas->Origin;
		const auto along = [&offset](const Vector3 &axis) {
			const float span = axis.Dot(axis);
			return span > 0.0f ? std::clamp(offset.Dot(axis) / span, 0.0f, 1.0f) : 0.0f;
		};
		const Vector3 closest = canvas->AxisX * along(canvas->AxisX) + canvas->AxisY * along(canvas->AxisY);
		return (offset - closest).Magnitude() > surface->ToolPunchThroughDistance;
	}

	void RouteHeldTool(
		Store &store, const gui::DrawList &list, const gui::Router &router, const gui::Pointer &routed
	) {
		if (routed.Finger != 0) {
			// A finger uses the tool by tapping, so one that steers the thumbstick
			// or turns the camera does not swing it.
			if (routed.Tapped && router.CapturedCollector(store, routed.Finger) == ecs::NULL_ENTITY &&
				!router.WantsPointer(store, list, routed)) {
				scene::PressTool(store);
				scene::ReleaseTool(store);
			}
			return;
		}
		if (router.PrimaryHeld()) {
			if (!routed.Down || routed.Cancelled) scene::ReleaseTool(store);
			return;
		}
		if (!routed.Down || routed.Cancelled || !routed.Inside) return;
		if (!router.WantsPointer(store, list, routed)) scene::PressTool(store);
	}

	gui::Pointer RouteGuiPointer(
		Store &store,
		const gui::DrawList &list,
		const gui::Screen &screen,
		const gui::Router &router,
		gui::Pointer pointer,
		const scene::Camera *camera,
		const core::CFrame *frame,
		float projectionAspect,
		const core::CFrame *geometryFrame
	) {
		pointer.Collector = ecs::NULL_ENTITY;
		pointer.ScreenOnly = true;
		const Entity captured = router.CapturedCollector(store, pointer.Finger);
		const bool spatialCapture =
			captured != ecs::NULL_ENTITY && (store.Get<gui::SpatialCanvas>(captured) != nullptr ||
											 store.IsA(captured, gui::GuiClass("SurfaceGui")) ||
											 store.IsA(captured, gui::GuiClass("BillboardGui")));
		if (!spatialCapture && router.WantsPointer(store, list, pointer)) {
			return pointer;
		}

		SpatialPointer spatial;
		if (ResolveSpatialPointer(
				store, list, screen, pointer, router, spatial, camera, frame, projectionAspect, geometryFrame
			)) {
			const bool begins = pointer.Down && !pointer.Cancelled && !router.PrimaryHeld(pointer.Finger);
			if (begins && HeldToolTakesPress(store, spatial.Collector)) return pointer;
			pointer.Position = spatial.Position;
			pointer.Collector = spatial.Collector;
			pointer.ScreenOnly = false;
		} else if (spatialCapture) {
			pointer.Collector = captured;
			pointer.ScreenOnly = false;
			pointer.Inside = false;
			pointer.Cancelled = true;
		}
		return pointer;
	}
}
