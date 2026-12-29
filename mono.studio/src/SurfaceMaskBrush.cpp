#include "SurfaceMaskBrush.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Values.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <numbers>
#include <studio/Commands.hpp>
#include <utility>

namespace studio {
	namespace {
		using engine::core::Name;
		using engine::core::Ray;
		using engine::core::Vector3;
		using engine::ecs::Entity;
		using engine::ecs::NULL_ENTITY;
		using engine::ecs::Store;
		using engine::render::AdornmentFace;
		using engine::render::AdornmentLine;
		using engine::scene::MaskBrushMode;
		using engine::scene::MaskHolderOf;
		using engine::scene::MaskStamp;
		using engine::scene::NamedSurfaceMasks;
		using engine::scene::PaintedSurfaces;
		using engine::scene::PaintSurfaces;
		using engine::scene::RaycastSurface;
		using engine::scene::SurfaceHit;
		using engine::scene::SurfaceMaskColour;
		using engine::scene::SurfaceMaskPatch;
		using engine::scene::SurfaceMasks;

		constexpr float REACH = 10000.0f;
		// The most presses one frame adds to a stroke. A pointer thrown across the
		// world leaves gaps past it rather than a frame that never ends.
		constexpr int MOST_PRESSES = 128;
		constexpr int RING_SIDES = 48;

		engine::game::PropertyValue TextValue(std::string text) {
			engine::game::PropertyValue value;
			value.Type = engine::ecs::PropertyType::String;
			value.String = std::move(text);
			return value;
		}

		void Press(Store &store, MaskStroke &stroke, const SurfaceHit &hit) {
			const MaskStamp stamp{hit.Position, hit.Normal};
			const std::span<const Entity> surfaces = stroke.Only != NULL_ENTITY
														 ? std::span<const Entity>(&stroke.Only, 1)
														 : std::span<const Entity>{};
			const engine::scene::MaskEdit edit =
				PaintSurfaces(store, stroke.Brush, {&stamp, 1}, surfaces, &stroke.History);
			stroke.Refused = stroke.Refused || edit.Refused > 0;
			stroke.Last = hit;
		}

		// Records what changed on the instances of a history.
		bool Record(
			Store &store,
			engine::world::WorldId world,
			CommandLog *log,
			const engine::scene::MaskHistory &history,
			const std::string &description
		) {
			bool changed = false;
			for (const auto &row : history.Rows) {
				if (!store.Alive(row.Holder)) continue;
				const SurfaceMasks *before = row.Before ? &*row.Before : nullptr;
				const SurfaceMasks *after = store.Get<SurfaceMasks>(row.Holder);
				std::string back = SurfaceMaskPatch(after, before), on = SurfaceMaskPatch(before, after);
				if (back == on) continue;
				changed = true;
				if (log != nullptr)
					log->RecordProperty(
						world,
						row.Holder,
						Name("SurfaceMasks"),
						TextValue(std::move(back)),
						TextValue(std::move(on)),
						description
					);
			}
			return changed;
		}

		std::string WorldColours(const Store &store, Entity workspace) {
			std::string text;
			(void)store.GetProperty(workspace, Name("SurfaceMaskColors"), &text, sizeof(text));
			return text;
		}
	}

	engine::scene::MaskBrush BrushOf(const MaskBrushSettings &settings, bool inverted) {
		engine::scene::MaskBrush brush;
		brush.Mask = settings.Mask;
		brush.Radius = settings.Radius;
		brush.Strength = settings.Strength;
		brush.Hardness = settings.Hardness;
		brush.Mode = settings.Erase != inverted ? MaskBrushMode::Erase : MaskBrushMode::Paint;
		brush.AllSides = settings.AllSides;
		return brush;
	}

	std::optional<SurfaceHit> AimMaskBrush(const Store &store, const Ray &ray, Entity only) {
		// The terrain is no part of its own: its chunks are met with everything
		// else in the way.
		const bool part = only != NULL_ENTITY && store.Get<engine::scene::Bounds>(only) != nullptr;
		std::optional<SurfaceHit> hit = RaycastSurface(store, ray, REACH, part ? only : NULL_ENTITY);
		if (hit && only != NULL_ENTITY && MaskHolderOf(store, hit->Surface) != only) hit.reset();
		return hit;
	}

	bool BeginMaskStroke(
		Store &store, MaskStroke &stroke, const MaskBrushSettings &settings, bool inverted, const Ray &ray
	) {
		const std::optional<SurfaceHit> hit = AimMaskBrush(store, ray, {});
		if (!hit || !settings.Mask.IsValid()) return false;
		stroke.Active = true;
		stroke.StoreIdentity = store.Identity();
		stroke.Brush = BrushOf(settings, inverted);
		stroke.Step = std::max(settings.Radius * settings.Spacing, 0.02f);
		stroke.Only = settings.OnlyThisSurface ? MaskHolderOf(store, hit->Surface) : NULL_ENTITY;
		stroke.History = {};
		stroke.Refused = false;
		Press(store, stroke, *hit);
		return true;
	}

	void ExtendMaskStroke(Store &store, MaskStroke &stroke, const std::function<Ray(float)> &along) {
		if (!stroke.Active) return;
		const std::optional<SurfaceHit> end = AimMaskBrush(store, along(1.0f), stroke.Only);
		if (!stroke.Last && !end) return;
		// Leaving a surface or coming back to it says nothing about how far the
		// pointer went on it, so then every place it may have crossed is asked.
		int rays = MOST_PRESSES;
		if (stroke.Last && end) {
			const float distance = (end->Position - stroke.Last->Position).Magnitude();
			if (distance < stroke.Step) return;
			// Twice as many rays as presses, because equal steps of the pointer are
			// not equal steps on the surface.
			rays = std::min(static_cast<int>(distance / stroke.Step * 2.0f) + 1, MOST_PRESSES);
		}
		for (int at = 1; at <= rays; at++) {
			const std::optional<SurfaceHit> hit =
				at == rays ? end
						   : AimMaskBrush(
								 store, along(static_cast<float>(at) / static_cast<float>(rays)), stroke.Only
							 );
			if (hit && (!stroke.Last || (hit->Position - stroke.Last->Position).Magnitude() >= stroke.Step))
				Press(store, stroke, *hit);
		}
		// Where the pointer comes back is a new line.
		if (!end) stroke.Last.reset();
	}

	std::string NameOfStroke(const MaskStroke &stroke) {
		return (stroke.Brush.Mode == MaskBrushMode::Erase ? "Erase " : "Paint ") +
			   std::string(stroke.Brush.Mask.Text());
	}

	bool FinishMaskStroke(Store &store, MaskStroke &stroke, CommandLog *log) {
		const bool same = store.Identity() == stroke.StoreIdentity;
		const bool changed = same && Record(store, stroke.World, log, stroke.History, NameOfStroke(stroke));
		stroke = {};
		return changed;
	}

	void CancelMaskStroke(Store &store, MaskStroke &stroke) {
		if (store.Identity() == stroke.StoreIdentity) {
			for (const auto &row : stroke.History.Rows) {
				if (!store.Alive(row.Holder)) continue;
				const std::string back = SurfaceMaskPatch(
					store.Get<SurfaceMasks>(row.Holder), row.Before ? &*row.Before : nullptr
				);
				(void)store.SetPropertyAuthored(row.Holder, Name("SurfaceMasks"), &back, sizeof(back));
			}
		}
		stroke = {};
	}

	bool EditMasks(
		Store &store,
		engine::world::WorldId world,
		CommandLog *log,
		std::span<const Entity> instances,
		const std::string &description,
		const std::function<void(Store &)> &edit
	) {
		// The names and colours belong to the world, and an edit may change both.
		const Entity workspace = store.FindFirstRoot("Workspace");
		const std::string before = WorldColours(store, workspace);
		engine::scene::MaskHistory history;
		for (const Entity instance : instances)
			history.Keep(store, MaskHolderOf(store, instance));
		edit(store);
		const std::string after = WorldColours(store, workspace);
		// The names go first: an undo runs the other way, and then a layer finds
		// its colour already there.
		if (before != after && log != nullptr)
			log->RecordProperty(
				world, workspace, Name("SurfaceMaskColors"), TextValue(before), TextValue(after), description
			);
		return Record(store, world, log, history, description) || before != after;
	}

	void DrawMaskBrush(
		const Store &store,
		const SurfaceHit &at,
		const engine::scene::MaskBrush &brush,
		const engine::core::Color3 &colour,
		std::vector<AdornmentLine> &lines
	) {
		const Vector3 up = at.Normal;
		const Vector3 side =
			(std::abs(up.Y) < 0.9f ? up.Cross(Vector3::YAxis) : up.Cross(Vector3::XAxis)).Unit();
		const Vector3 forward = up.Cross(side);
		const auto ring = [&](float radius, float transparency) {
			std::array<Vector3, RING_SIDES> points;
			for (int index = 0; index < RING_SIDES; index++) {
				const float angle = static_cast<float>(index) / RING_SIDES * 2.0f * std::numbers::pi_v<float>;
				const Vector3 flat =
					at.Position + (side * std::cos(angle) + forward * std::sin(angle)) * radius;
				// Down onto the part from as high as the brush reaches, so the ring
				// follows a hill. Past the part's edge it stays level.
				const std::optional<SurfaceHit> on =
					RaycastSurface(store, Ray{flat + up * radius, up * -1.0f}, radius * 2.0f, at.Surface);
				points[static_cast<size_t>(index)] = on ? on->Position : flat;
			}
			AdornmentLine line;
			line.Colour = colour;
			line.Transparency = transparency;
			line.Thickness = 0.0f;
			for (size_t index = 0; index < points.size(); index++) {
				line.From = points[index];
				line.To = points[(index + 1) % points.size()];
				lines.push_back(line);
			}
		};
		ring(brush.Radius, 0.0f);
		if (brush.Hardness > 0.0f && brush.Hardness < 1.0f) ring(brush.Radius * brush.Hardness, 0.5f);
	}

	void MaskOverlay::Build(Store &store, const Vector3 &eye, const Name &mask) {
		using engine::ecs::Components;
		const std::vector<Name> masks = mask.IsValid() ? std::vector<Name>{mask} : NamedSurfaceMasks(store);

		// While none of these moved, no painted part did either. Any part that moves
		// moves them too, so past them the painted parts are looked at one by one.
		const std::array sources{
			Components::Of<SurfaceMasks>(),
			Components::Of<engine::scene::Transform>(),
			Components::Of<engine::scene::Bounds>(),
			Components::Of<engine::scene::Visual>(),
			Components::Of<engine::scene::EditableMesh>(),
			Components::Of<engine::scene::EditableMeshFit>(),
		};
		const engine::world::WorldPoint zero = engine::world::WorldPointOf(store, Vector3{});
		const engine::scene::CollisionShapes *shapes = engine::scene::CollisionShapesOf(store);
		std::vector<uint64_t> looked{
			store.Identity(),
			store.LayoutRevision(),
			shapes != nullptr ? shapes->Edition() : 0,
			std::bit_cast<uint64_t>(zero.X),
			std::bit_cast<uint64_t>(zero.Y),
			std::bit_cast<uint64_t>(zero.Z),
		};
		bool escaped = false;
		for (const engine::ecs::ComponentId source : sources) {
			looked.push_back(store.ComponentMutationVersion(source));
			escaped = escaped || store.ComponentMutationEscaped(source);
		}

		// The camera's block of space. A step inside it changes neither which cells
		// are near enough nor how far they stand off the surface.
		constexpr float BLOCK = 8.0f;
		std::vector<uint64_t> key{store.Identity()};
		for (const float place : {eye.X, eye.Y, eye.Z})
			key.push_back(static_cast<uint64_t>(static_cast<int64_t>(std::floor(place / BLOCK))));
		std::vector<engine::core::Color3> colours;
		for (const Name &shown : masks) {
			looked.push_back(shown.Id());
			key.push_back(shown.Id());
			const engine::core::Color3 colour = colours.emplace_back(SurfaceMaskColour(store, shown));
			for (const float channel : {colour.R, colour.G, colour.B})
				key.push_back(static_cast<uint64_t>(channel * 65535.0f));
		}
		const bool moved = (escaped || looked != Looked) && Cells.Refresh(store, masks);
		Looked = std::move(looked);
		if (!moved && key == Built) return;
		ENGINE_PROFILE("surface mask overlay");
		Built = std::move(key);

		// The furthest of the halvings of a kilometre round the camera of which what
		// is painted can be drawn. A smaller box never has more in it, so the search
		// begins near the last answer.
		constexpr float FARTHEST = 1024.0f, NEAREST = 16.0f;
		std::vector<engine::scene::MaskCellCache::Run> runs;
		size_t count = 0;
		const auto fits = [&] {
			const Vector3 half{Reach, Reach, Reach};
			count = Cells.Collect(store, {eye - half, eye + half}, MAXIMUM_OVERLAY_CELLS, runs);
			return count < MAXIMUM_OVERLAY_CELLS;
		};
		Reach = Reach > 0.0f ? std::min(Reach * 2.0f, FARTHEST) : FARTHEST;
		bool fit = fits();
		while (fit && Reach < FARTHEST) {
			Reach *= 2.0f;
			fit = fits();
		}
		while (!fit && Reach > NEAREST) {
			Reach *= 0.5f;
			fit = fits();
		}
		Partial = Reach < FARTHEST;

		// Where each run begins among the faces, so that jobs can take any stretch.
		std::vector<size_t> begins;
		std::vector<engine::core::Color3> tints;
		size_t begin = 0;
		for (const auto &run : runs) {
			begins.push_back(begin);
			begin += run.Cells.size();
			tints.push_back(colours[static_cast<size_t>(std::ranges::find(masks, run.Mask) - masks.begin())]);
		}
		auto faces = std::make_shared<std::vector<AdornmentFace>>(count);
		constexpr size_t GRAIN = 1024;
		engine::parallel::Jobs::For(count, GRAIN, [&](size_t first, size_t last) {
			size_t run = static_cast<size_t>(std::ranges::upper_bound(begins, first) - begins.begin()) - 1;
			for (size_t at = first; at < last; at++) {
				while (at - begins[run] >= runs[run].Cells.size())
					run++;
				const engine::scene::MaskCell &cell = runs[run].Cells[at - begins[run]];
				AdornmentFace &face = (*faces)[at];
				face.AlwaysOnTop = false;
				face.Colour = tints[run];
				// Clear of the surface by more the further away it is, where depth is
				// coarser.
				const float away = (cell.Corners[0] - eye).Magnitude();
				const Vector3 lift = cell.Normal * (0.01f + away * 0.002f);
				for (size_t corner = 0; corner < cell.Corners.size(); corner++)
					face.Corners[corner] = cell.Corners[corner] + lift;
				face.Transparency = 1.0f - 0.65f * cell.Weight;
			}
		});
		Faces = std::move(faces);
	}
}
