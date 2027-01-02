#pragma once

// Adornments, resolved into lines a device can draw.
//
// **This is the half `gui` could not do, and the reason is `D00022`'s.** An
// adornment says what to outline, in what colour and how solid; turning that
// into geometry needs the adornee's `CFrame` and stud extent, which are
// `scene::Transform` and `scene::Bounds`. `gui` is L7 `shared` and links
// neither - `gui/AGENTS.md` refuses the edge - so `gui::EachAdornment` answers
// *which* instance an adornment is about and stops there.
//
// This module links both, which is what `D00022` meant by "whoever draws one
// has both operands". Same split, one dimension up from a `SurfaceGui`'s canvas.
//
// **Lines *and* faces as of v0.17, and the faces are opt-in.** A `SelectionBox`
// is twelve edges and, when somebody asks for one, six faces behind them.
// Filling by default would hide what the box is drawn around, which is the one
// thing a selection box exists to leave visible - so `SurfaceTransparency`
// defaults to fully invisible and no face is emitted at all until it moves.
// That is Roblox's default and its reason.
//
// **Drawn by the `adornments` render node**, which takes the geometry a `View`
// names, depth tests what is not `AlwaysOnTop` against the scene and draws the
// rest over it. See `nodes/AdornmentNodes.cpp`.
//
// **Headless.** Resolving an adornment is a transform and twelve corners, so it
// is testable without a device - the same reason `InterfaceMesh` is a type
// rather than a loop inside a recording function.
//
// @tier L12 · client

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Color3.hpp>
#include <engine/core/types/Ray.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/gui/Event.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::render {

	// One line, in world space.
	//
	// @since v0.8
	struct AdornmentLine {
		// The entity that owns this line.
		ecs::Entity Source;
		// The two ends and what colour to draw between them.
		//@{
		core::Vector3 From;
		core::Vector3 To;
		core::Color3 Colour;
		//@}

		// 0 is opaque, Roblox's sense - kept because every other transparency
		// in this engine keeps it and one that flipped would be found by
		// somebody wondering why their selection box was invisible.
		float Transparency = 0.0f;

		// How wide the line is, in studs.
		//
		// **Studs rather than pixels**, which is `SelectionBox.LineThickness`'s
		// unit and the one that behaves: a box outlined in pixels keeps the same
		// weight as it recedes and ends up a solid blob at a distance. The
		// renderer keeps it at least one pixel wide so it never vanishes.
		//
		// @since v0.17
		float Thickness = 0.05f;

		// Whether it draws over the world rather than being occluded by it.
		//
		// **On by default for an adornment**, which is the opposite of a `Part`:
		// a selection box a wall hides is a selection box that does not say what
		// is selected, which is the one thing it is for.
		bool AlwaysOnTop = true;
		// Whether pointer interaction is enabled for this line.
		bool Interactive = false;
	};

	// A ray hit on an interactive adornment.
	struct AdornmentHit {
		// The entity whose adornment was hit.
		ecs::Entity Source;
		// Distance from the ray origin to the hit.
		float Distance = 0.0f;
		// Whether the line hit draws over the world.
		bool AlwaysOnTop = true;
	};

	// The host-provided state of a pointer over a world view.
	struct AdornmentPointer {
		// The world-space ray under the pointer.
		core::Ray Ray;
		// The pointer position in the host view.
		core::Vector2 Position;
		// Whether the primary button is held.
		bool PrimaryDown = false;
		// Whether the secondary button is held.
		bool SecondaryDown = false;
		// Whether the pointer moved since the previous update.
		bool Moved = false;
		// Whether the pointer is inside the host view.
		bool Inside = true;
	};

	// One filled face, in world space.
	//
	// **A quad rather than a triangle**, because every face this module emits is
	// one: a box has six and a handle is a box. Handing a drawer two triangles
	// with a shared edge would make it draw the seam twice under a transparent
	// colour, which shows as a brighter diagonal across every face.
	//
	// @since v0.17
	struct AdornmentFace {
		// The four corners, wound so consecutive pairs are edges.
		core::Vector3 Corners[4];

		// What colour to fill it, and how solid. `SelectionBox.SurfaceColor3`
		// and `.SurfaceTransparency`.
		//@{
		core::Color3 Colour;
		float Transparency = 0.0f;
		//@}

		// Whether it draws over the world rather than being occluded by it.
		bool AlwaysOnTop = true;
	};

	// Every adornment in a world, as lines.
	//
	// Long-lived: rebuilt each frame into a buffer that keeps its capacity, so a
	// steady selection stops allocating.
	//
	// @since v0.8
	class AdornmentGeometry {
	  public:
		// Resolves every drawable adornment against its adornee.
		//
		// Walks `gui::EachAdornment`, which has already answered which instances
		// are adorned and which of them may be drawn at all - so nothing here
		// re-derives containment or the adornee fallback. What it adds is the
		// transform.
		//
		// **An adornee with no `Transform` produces nothing rather than a box at
		// the origin.** A `Folder` can legally be an `Adornee`, and outlining it
		// at (0,0,0) would draw a box around a place nothing is.
		//
		// **Shape output is reused when its inputs repeat.** Each box, circle,
		// sphere, cylinder and cone is compared bit for bit with the call at the
		// same position in the previous Build; an exact match copies that
		// call's lines and faces instead of evaluating them again. The result is
		// identical either way; a still selection simply costs a comparison.
		//
		// @param store The world.
		// @param extra Host lines to draw after the world's, such as an
		//              editor's diagnostics.
		// @param faces Host faces, drawn after the world's own. They are held and
		//              not copied, and while the same ones are given again nobody
		//              looks at them, so tens of thousands cost a still view nothing.
		void Build(
			ecs::Store &store,
			std::span<const AdornmentLine> extra = {},
			std::shared_ptr<const std::vector<AdornmentFace>> faces = nullptr
		);

		// The lines, valid until the next `Build`.
		const std::vector<AdornmentLine> &Lines() const {
			return Segments;
		}

		// The filled faces, valid until the next `Build`.
		//
		// **Empty unless something asked for one**, which is the ordinary case:
		// a `SelectionBox` at its default `SurfaceTransparency` of 1 fills
		// nothing, so a drawer that only wants outlines pays one empty vector.
		//
		// @since v0.17
		const std::vector<AdornmentFace> &Faces() const {
			return Fills;
		}

		// The host's faces, valid until the next `Build`.
		std::span<const AdornmentFace> HostFaces() const {
			return Hosted != nullptr ? std::span<const AdornmentFace>(*Hosted)
									 : std::span<const AdornmentFace>{};
		}

		// Whether the last Build produced nothing to draw.
		bool Empty() const {
			return Segments.empty() && Fills.empty() && HostFaces().empty();
		}

		// Changes whenever a Build produces lines or faces that differ from
		// the previous Build's, so a drawer can keep work derived from them.
		// Unique in the process: two geometries never share a non-zero revision.
		uint64_t Revision() const {
			return OutputRevision;
		}

		// Finds the nearest interactive adornment intersecting a ray.
		//
		// @param ray The world-space ray to test.
		// @param radius The hit radius around each line.
		// @param surface Distance to the nearest solid surface. A line that is
		//                not `AlwaysOnTop` is not hit past it.
		// @return The nearest hit, or no value when the ray misses.
		std::optional<AdornmentHit> Pick(
			const core::Ray &ray, float radius, float surface = std::numeric_limits<float>::infinity()
		) const;

	  private:
		void AddBox(
			const core::CFrame &frame,
			const core::Vector3 &halfExtent,
			const AdornmentLine &style,
			const AdornmentFace *fill
		);
		void AddCircle(
			const core::CFrame &frame,
			uint32_t axis,
			float radius,
			float angleDegrees,
			const AdornmentLine &style
		);
		void AddSphere(const core::CFrame &frame, float radius, const AdornmentLine &style);
		void AddCylinder(
			const core::CFrame &frame,
			float radius,
			float innerRadius,
			float height,
			float angleDegrees,
			const AdornmentLine &style
		);
		void AddCone(
			const core::CFrame &frame, float radius, float height, bool hollow, const AdornmentLine &style
		);

		// One top-level shape evaluation and the output it appended.
		struct ShapeCall {
			enum class Kind : uint8_t { Box, Circle, Sphere, Cylinder, Cone };
			Kind Shape = Kind::Box;
			core::CFrame Frame;
			// Shape scalars: box half extent, circle axis/radius/angle,
			// sphere radius, cylinder radius/inner/height/angle, cone radius/height/hollow.
			std::array<float, 4> Parameters{};
			AdornmentLine Style;
			std::optional<AdornmentFace> Fill{};
			uint32_t FirstLine = 0;
			uint32_t LineCount = 0;
			uint32_t FirstFace = 0;
			uint32_t FaceCount = 0;
		};

		// Copies the previous output of an identical call at this position.
		// Nested shapes (a sphere's circles) are covered by their outer call.
		// @return True when the output was reused and the caller must not evaluate.
		bool Reuse(ShapeCall &call);
		// Records the output appended since `Reuse` declined the call.
		void Record(ShapeCall &call);

		std::vector<AdornmentLine> Segments;
		std::vector<AdornmentFace> Fills;
		// Held for as long as it is compared with, so its address names its content.
		std::shared_ptr<const std::vector<AdornmentFace>> Hosted;
		std::vector<ShapeCall> Calls;
		std::vector<AdornmentLine> PreviousSegments;
		std::vector<AdornmentFace> PreviousFills;
		std::vector<ShapeCall> PreviousCalls;
		// Above zero while an outer shape evaluates its nested ones.
		uint32_t Nesting = 0;
		uint64_t OutputRevision = 0;
	};

	// Turns one world-space pointer into script-facing adornment events.
	//
	// Capture belongs here beside the ray hit test: hosts own camera projection,
	// but client and Studio must agree that an up and a drag continue to reach
	// the adornment where the button went down.
	class AdornmentPointerRouter {
	  public:
		// Converts pointer state into script-facing adornment events.
		//
		// A press on a line that is not `AlwaysOnTop` is refused when the
		// collider of an opaque part in `store` stands in front of it, so a
		// handle a wall hides cannot be grabbed through the wall.
		//
		// @param store The world containing adornments.
		// @param pointer The current host-provided pointer state.
		// @param radius The hit radius used for pointer capture.
		// @return Events generated by this update, valid until the next update.
		std::span<const gui::GuiEvent>
		Update(ecs::Store &store, const AdornmentPointer &pointer, float radius);

		// Releases any active pointer captures and clears pending state.
		void Forget();

	  private:
		AdornmentGeometry Geometry;
		ecs::Entity Primary;
		ecs::Entity Secondary;
		bool WasPrimaryDown = false;
		bool WasSecondaryDown = false;
		std::vector<gui::GuiEvent> Events;
	};
}
