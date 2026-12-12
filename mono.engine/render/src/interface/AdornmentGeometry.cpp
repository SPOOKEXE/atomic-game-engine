#include <engine/ecs/Store.hpp>
#include <engine/gui/Adornments.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/physics/Query.hpp>
#include <engine/render/interface/AdornmentGeometry.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>

namespace engine::render {

	namespace {
		// The last revision any geometry was given.
		std::atomic<uint64_t> LastRevision{0};

		using core::CFrame;
		using core::Vector3;
		using ecs::Entity;
		using ecs::Store;

		// The twelve edges of a box, as pairs of corner indices.
		//
		// A corner is a sign per axis, so index `n` is `(n&1, n&2, n&4)` mapped
		// to -1 or +1 - which is why the table below is indices rather than
		// vectors: the corners are derived and the *edges* are the fact.
		// The six faces of a box, as four corner indices wound around each.
		//
		// **Wound so consecutive pairs are edges**, which is what
		// `AdornmentFace` promises and what lets a drawer treat the four points
		// as a convex polygon without sorting them. Getting a winding wrong here
		// draws a bow tie rather than a face, which is unmistakable and is
		// exactly what the case in `AdornmentGeometry.cpp`'s suite checks.
		constexpr std::array<std::array<int, 4>, 6> BOX_FACES{{
			{0, 1, 3, 2},
			{4, 6, 7, 5},
			{0, 4, 5, 1},
			{2, 3, 7, 6},
			{0, 2, 6, 4},
			{1, 5, 7, 3},
		}};

		constexpr std::array<std::pair<int, int>, 12> EDGES{{
			{0, 1},
			{2, 3},
			{4, 5},
			{6, 7},
			{0, 2},
			{1, 3},
			{4, 6},
			{5, 7},
			{0, 4},
			{1, 5},
			{2, 6},
			{3, 7},
		}};

		// Bitwise, so a reused output is exactly what evaluation would produce.
		bool SameBits(float left, float right) {
			return std::memcmp(&left, &right, sizeof(float)) == 0;
		}

		bool SameFrame(const CFrame &left, const CFrame &right) {
			static_assert(sizeof(CFrame) == 7 * sizeof(float), "CFrame must stay padding-free");
			return std::memcmp(&left, &right, sizeof(CFrame)) == 0;
		}

		bool SameVector(const Vector3 &left, const Vector3 &right) {
			return SameBits(left.X, right.X) && SameBits(left.Y, right.Y) && SameBits(left.Z, right.Z);
		}

		bool SameColour(const core::Color3 &left, const core::Color3 &right) {
			return SameBits(left.R, right.R) && SameBits(left.G, right.G) && SameBits(left.B, right.B);
		}

		bool SameStyle(const AdornmentLine &left, const AdornmentLine &right) {
			return left.Source == right.Source && SameVector(left.From, right.From) &&
				   SameVector(left.To, right.To) && SameColour(left.Colour, right.Colour) &&
				   SameBits(left.Transparency, right.Transparency) &&
				   SameBits(left.Thickness, right.Thickness) && left.AlwaysOnTop == right.AlwaysOnTop &&
				   left.Interactive == right.Interactive;
		}

		bool SameFace(const AdornmentFace &left, const AdornmentFace &right) {
			for (size_t corner = 0; corner < 4; corner++)
				if (!SameVector(left.Corners[corner], right.Corners[corner])) return false;
			return SameColour(left.Colour, right.Colour) && SameBits(left.Transparency, right.Transparency) &&
				   left.AlwaysOnTop == right.AlwaysOnTop;
		}

		bool SameFill(const std::optional<AdornmentFace> &left, const std::optional<AdornmentFace> &right) {
			if (left.has_value() != right.has_value()) return false;
			return !left || SameFace(*left, *right);
		}

		// Matches the pose CollectInstances publishes for the same frame. Reading
		// Transform directly puts an adornment one simulation step ahead of the
		// object whenever presentation interpolation is active. An unmoved
		// adornee presents its own frame exactly: NLerp between two equal frames
		// is not bit-stable across alphas, which would defeat reuse.
		CFrame
		PresentedFrame(const Store &store, Entity adornee, const scene::Transform &transform, float alpha) {
			const scene::PreviousTransform *previous = store.Get<scene::PreviousTransform>(adornee);
			if (previous == nullptr || SameFrame(previous->Frame, transform.Frame)) return transform.Frame;
			return previous->Frame.NLerp(transform.Frame, alpha);
		}

		// Whether a collider writes the scene depth an adornment is tested
		// against: only a fully opaque part does.
		bool WritesSceneDepth(const Store &store, Entity collider) {
			const scene::Visual *visual = store.Get<scene::Visual>(collider);
			return visual != nullptr && visual->Transparency <= 0.0f &&
				   scene::LocalTransparencyOf(store, collider) <= 0.0f;
		}
	}

	bool AdornmentGeometry::Reuse(ShapeCall &call) {
		call.FirstLine = static_cast<uint32_t>(Segments.size());
		call.FirstFace = static_cast<uint32_t>(Fills.size());
		if (Nesting != 0) return false;
		const size_t position = Calls.size();
		if (position >= PreviousCalls.size()) return false;
		const ShapeCall &previous = PreviousCalls[position];
		if (previous.Shape != call.Shape || !SameFrame(previous.Frame, call.Frame) ||
			!SameStyle(previous.Style, call.Style) || !SameFill(previous.Fill, call.Fill))
			return false;
		for (size_t index = 0; index < call.Parameters.size(); index++)
			if (!SameBits(previous.Parameters[index], call.Parameters[index])) return false;
		const auto lines = PreviousSegments.begin() + previous.FirstLine;
		const auto faces = PreviousFills.begin() + previous.FirstFace;
		Segments.insert(Segments.end(), lines, lines + previous.LineCount);
		Fills.insert(Fills.end(), faces, faces + previous.FaceCount);
		call.LineCount = previous.LineCount;
		call.FaceCount = previous.FaceCount;
		Calls.push_back(call);
		return true;
	}

	void AdornmentGeometry::Record(ShapeCall &call) {
		if (Nesting != 0) return;
		call.LineCount = static_cast<uint32_t>(Segments.size()) - call.FirstLine;
		call.FaceCount = static_cast<uint32_t>(Fills.size()) - call.FirstFace;
		Calls.push_back(call);
	}

	void AdornmentGeometry::AddBox(
		const CFrame &frame, const Vector3 &halfExtent, const AdornmentLine &style, const AdornmentFace *fill
	) {
		ShapeCall call{
			.Shape = ShapeCall::Kind::Box,
			.Frame = frame,
			.Parameters = {halfExtent.X, halfExtent.Y, halfExtent.Z, 0.0f},
			.Style = style,
			.Fill = fill == nullptr ? std::nullopt : std::optional<AdornmentFace>(*fill),
		};
		if (Reuse(call)) return;
		std::array<Vector3, 8> corners{};
		for (int index = 0; index < 8; index++) {
			const Vector3 local{
				(index & 1) != 0 ? halfExtent.X : -halfExtent.X,
				(index & 2) != 0 ? halfExtent.Y : -halfExtent.Y,
				(index & 4) != 0 ? halfExtent.Z : -halfExtent.Z,
			};

			// **Through the adornee's own frame**, so a rotated part gets a
			// rotated box. Building the corners in world space from a position
			// and an extent would draw an axis-aligned box around a tilted
			// object, which reads as the selection being wrong rather than the
			// renderer.
			corners[static_cast<size_t>(index)] = frame.PointToWorldSpace(local);
		}

		for (const auto &[from, to] : EDGES) {
			AdornmentLine line = style;
			line.From = corners[static_cast<size_t>(from)];
			line.To = corners[static_cast<size_t>(to)];
			Segments.push_back(line);
		}

		// **The faces come after the edges and only when asked for.** A drawer
		// walks the faces first and the lines over them, which is what keeps an
		// outline visible against its own fill; emitting them in this order
		// costs nothing and makes the two lists independently drawable.
		if (fill != nullptr) {
			for (const auto &face : BOX_FACES) {
				AdornmentFace filled = *fill;
				for (size_t corner = 0; corner < 4; corner++) {
					filled.Corners[corner] = corners[static_cast<size_t>(face[corner])];
				}
				Fills.push_back(filled);
			}
		}
		Record(call);
	}

	void AdornmentGeometry::AddCircle(
		const CFrame &frame, uint32_t axis, float radius, float angleDegrees, const AdornmentLine &style
	) {
		ShapeCall call{
			.Shape = ShapeCall::Kind::Circle,
			.Frame = frame,
			.Parameters = {static_cast<float>(axis), radius, angleDegrees, 0.0f},
			.Style = style,
		};
		if (Reuse(call)) return;
		constexpr size_t SEGMENTS = 32;
		constexpr float PI = 3.14159265358979323846f;
		const float safeRadius = std::max(radius, 0.0f);
		const float radians = std::clamp(angleDegrees, 0.0f, 360.0f) * PI / 180.0f;
		if (safeRadius <= 0.0f || radians <= 0.0f) {
			Record(call);
			return;
		}

		const size_t segments =
			std::max<size_t>(1, static_cast<size_t>(std::ceil(SEGMENTS * radians / (2.0f * PI))));
		auto point = [&](float angle) {
			const float a = std::cos(angle) * safeRadius;
			const float b = std::sin(angle) * safeRadius;
			const Vector3 local = axis == 0	  ? Vector3{0.0f, a, b}
								  : axis == 1 ? Vector3{a, 0.0f, b}
											  : Vector3{a, b, 0.0f};
			return frame.PointToWorldSpace(local);
		};

		for (size_t segment = 0; segment < segments; segment++) {
			AdornmentLine line = style;
			line.From = point(radians * static_cast<float>(segment) / static_cast<float>(segments));
			line.To = point(radians * static_cast<float>(segment + 1) / static_cast<float>(segments));
			Segments.push_back(line);
		}
		Record(call);
	}

	void AdornmentGeometry::AddSphere(const CFrame &frame, float radius, const AdornmentLine &style) {
		ShapeCall call{
			.Shape = ShapeCall::Kind::Sphere,
			.Frame = frame,
			.Parameters = {radius, 0.0f, 0.0f, 0.0f},
			.Style = style,
		};
		if (Reuse(call)) return;
		Nesting++;
		for (uint32_t axis = 0; axis < 3; axis++) {
			AddCircle(frame, axis, radius, 360.0f, style);
		}
		Nesting--;
		Record(call);
	}

	void AdornmentGeometry::AddCylinder(
		const CFrame &frame,
		float radius,
		float innerRadius,
		float height,
		float angleDegrees,
		const AdornmentLine &style
	) {
		ShapeCall call{
			.Shape = ShapeCall::Kind::Cylinder,
			.Frame = frame,
			.Parameters = {radius, innerRadius, height, angleDegrees},
			.Style = style,
		};
		if (Reuse(call)) return;
		Nesting++;
		const float halfHeight = std::max(height, 0.0f) * 0.5f;
		const CFrame lower = frame * CFrame(Vector3{0.0f, 0.0f, -halfHeight});
		const CFrame upper = frame * CFrame(Vector3{0.0f, 0.0f, halfHeight});
		AddCircle(lower, 2, radius, angleDegrees, style);
		AddCircle(upper, 2, radius, angleDegrees, style);
		if (innerRadius > 0.0f) {
			AddCircle(lower, 2, innerRadius, angleDegrees, style);
			AddCircle(upper, 2, innerRadius, angleDegrees, style);
		}

		constexpr float PI = 3.14159265358979323846f;
		const float radians = std::clamp(angleDegrees, 0.0f, 360.0f) * PI / 180.0f;
		const bool fullCircle = angleDegrees >= 360.0f;
		const size_t sideCount = fullCircle ? 4 : 5;
		for (size_t side = 0; side < sideCount; side++) {
			const float angle = radians * static_cast<float>(side) / 4.0f;
			AdornmentLine line = style;
			const Vector3 radial{
				std::cos(angle) * std::max(radius, 0.0f), std::sin(angle) * std::max(radius, 0.0f), 0.0f
			};
			line.From = lower.PointToWorldSpace(radial);
			line.To = upper.PointToWorldSpace(radial);
			Segments.push_back(line);
		}
		Nesting--;
		Record(call);
	}

	void AdornmentGeometry::AddCone(
		const CFrame &frame, float radius, float height, bool hollow, const AdornmentLine &style
	) {
		ShapeCall call{
			.Shape = ShapeCall::Kind::Cone,
			.Frame = frame,
			.Parameters = {radius, height, hollow ? 1.0f : 0.0f, 0.0f},
			.Style = style,
		};
		if (Reuse(call)) return;
		Nesting++;
		const float safeHeight = std::max(height, 0.0f);
		AddCircle(frame, 2, radius, 360.0f, style);
		const Vector3 tip = frame.PointToWorldSpace(Vector3{0.0f, 0.0f, safeHeight});
		constexpr float PI = 3.14159265358979323846f;
		for (size_t side = 0; side < 8; side++) {
			const float angle = 2.0f * PI * static_cast<float>(side) / 8.0f;
			AdornmentLine line = style;
			line.From = frame.PointToWorldSpace(
				Vector3{
					std::cos(angle) * std::max(radius, 0.0f), std::sin(angle) * std::max(radius, 0.0f), 0.0f
				}
			);
			line.To = tip;
			Segments.push_back(line);
		}
		if (!hollow && radius > 0.0f) {
			AdornmentLine diameter = style;
			diameter.From = frame.PointToWorldSpace(Vector3{-radius, 0.0f, 0.0f});
			diameter.To = frame.PointToWorldSpace(Vector3{radius, 0.0f, 0.0f});
			Segments.push_back(diameter);
		}
		Nesting--;
		Record(call);
	}

	void AdornmentGeometry::Build(Store &store, std::span<const AdornmentLine> extra) {
		// Last Build's output becomes the reuse source; the new one fills the old buffers.
		std::swap(Segments, PreviousSegments);
		std::swap(Fills, PreviousFills);
		std::swap(Calls, PreviousCalls);
		Segments.clear();
		Fills.clear();
		Calls.clear();
		Nesting = 0;
		const float alpha = store.Time().Alpha;

		gui::EachAdornment(store, [&](Entity adornment, Entity adornee) {
			const gui::Adornment *state = store.Get<gui::Adornment>(adornment);
			if (state == nullptr) {
				return;
			}

			// **No transform, no geometry.** A `Folder` can legally be an
			// `Adornee`, and outlining it at the origin would draw a box around
			// a place nothing is - which looks like a bug in the selection
			// rather than an adornee that has no position.
			const scene::Transform *transform = store.Get<scene::Transform>(adornee);
			if (transform == nullptr) {
				return;
			}
			const CFrame frame = PresentedFrame(store, adornee, *transform, alpha);

			AdornmentLine style;
			style.Source = adornment;
			if (const gui::AdornmentInteraction *interaction =
					store.Get<gui::AdornmentInteraction>(adornment)) {
				style.Interactive = interaction->Enabled;
			}
			style.Colour = state->Color;
			style.Transparency = state->Transparency;
			style.AlwaysOnTop = state->AlwaysOnTop;

			// **`SelectionBox` carries the outline's width and the surface, and
			// a handle carries neither.** `gui::SelectionOutline` is on the two
			// selection classes only, so a `BoxHandleAdornment` keeps the
			// default thickness and fills nothing - which is what a grab target
			// is.
			AdornmentFace fill;
			bool fills = false;
			if (const gui::SelectionOutline *outline = store.Get<gui::SelectionOutline>(adornment)) {
				style.Thickness = std::max(outline->LineThickness, 0.0f);
				fill.Colour = outline->SurfaceColor;
				fill.Transparency = outline->SurfaceTransparency;
				fill.AlwaysOnTop = state->AlwaysOnTop;

				// Fully transparent is the default and means no face at all
				// rather than a face nobody can see: a drawer given six
				// invisible quads still projects and rasterises them.
				fills = outline->SurfaceTransparency < 1.0f;
			}

			const scene::Bounds *bounds = store.Get<scene::Bounds>(adornee);

			// A handle carries its own local frame. SizeRelativeOffset is measured
			// against the adornee's half extent, so one reaches its surface.
			if (const gui::HandleShape *handle = store.Get<gui::HandleShape>(adornment)) {
				const Vector3 relative =
					bounds == nullptr ? Vector3::Zero : handle->SizeRelativeOffset * bounds->HalfExtent;
				const CFrame placed = frame * CFrame(relative) * handle->Offset;
				if (const auto *box = store.Get<gui::BoxHandleShape>(adornment)) {
					AddBox(placed, box->Size * 0.5f, style, nullptr);
				} else if (const auto *sphere = store.Get<gui::SphereHandleShape>(adornment)) {
					AddSphere(placed, sphere->Radius, style);
				} else if (const auto *cylinder = store.Get<gui::CylinderHandleShape>(adornment)) {
					AddCylinder(
						placed,
						cylinder->Radius,
						cylinder->InnerRadius,
						cylinder->Height,
						cylinder->Angle,
						style
					);
				} else if (const auto *line = store.Get<gui::LineHandleShape>(adornment)) {
					AdornmentLine segment = style;
					segment.Thickness = std::max(line->Thickness, 0.0f);
					segment.From = placed.Position;
					segment.To = placed.PointToWorldSpace(Vector3{0.0f, 0.0f, std::max(line->Length, 0.0f)});
					Segments.push_back(segment);
				} else if (const auto *cone = store.Get<gui::ConeHandleShape>(adornment)) {
					AddCone(placed, cone->Radius, cone->Height, cone->Hollow, style);
				}
				return;
			}

			if (bounds == nullptr) {
				return;
			}

			if (const auto *handles = store.Get<gui::HandlesShape>(adornment)) {
				const Vector3 directions[6] = {
					{1.0f, 0.0f, 0.0f},
					{0.0f, 1.0f, 0.0f},
					{0.0f, 0.0f, 1.0f},
					{-1.0f, 0.0f, 0.0f},
					{0.0f, -1.0f, 0.0f},
					{0.0f, 0.0f, -1.0f},
				};
				for (uint32_t face = 0; face < 6; face++) {
					if ((handles->Faces & (1u << face)) == 0) {
						continue;
					}
					const Vector3 edge = directions[face] * bounds->HalfExtent;
					AdornmentLine line = style;
					line.From = frame.PointToWorldSpace(edge);
					line.To = frame.PointToWorldSpace(edge + directions[face]);
					Segments.push_back(line);
				}
				return;
			}

			if (const auto *arcs = store.Get<gui::ArcHandlesShape>(adornment)) {
				const float radius =
					std::max({bounds->HalfExtent.X, bounds->HalfExtent.Y, bounds->HalfExtent.Z}) * 1.15f;
				for (uint32_t axis = 0; axis < 3; axis++) {
					if ((arcs->Axes & (1u << axis)) != 0) {
						AddCircle(frame, axis, radius, 360.0f, style);
					}
				}
				return;
			}

			if (store.ClassOf(adornment) == gui::GuiClass("SelectionSphere")) {
				const float radius =
					std::max({bounds->HalfExtent.X, bounds->HalfExtent.Y, bounds->HalfExtent.Z}) * 1.002f;
				AddSphere(frame, radius, style);
				return;
			}

			// **A hair larger than the part**, so the outline is not coplanar
			// with the surface it surrounds. Z-fighting on a selection box makes
			// it flicker along every edge, which reads as a driver fault.
			constexpr float SWELL = 1.002f;
			AddBox(frame, bounds->HalfExtent * SWELL, style, fills ? &fill : nullptr);
		});

		Segments.insert(Segments.end(), extra.begin(), extra.end());

		const bool same = Segments.size() == PreviousSegments.size() &&
						  Fills.size() == PreviousFills.size() &&
						  std::ranges::equal(Segments, PreviousSegments, SameStyle) &&
						  std::ranges::equal(Fills, PreviousFills, SameFace);
		if (!same) OutputRevision = LastRevision.fetch_add(1, std::memory_order_relaxed) + 1;
	}

	std::optional<AdornmentHit>
	AdornmentGeometry::Pick(const core::Ray &ray, float radius, float surface) const {
		if (!(radius >= 0.0f)) {
			return std::nullopt;
		}

		std::optional<AdornmentHit> found;
		const float limit = radius * radius;
		for (const AdornmentLine &line : Segments) {
			if (!line.Interactive) {
				continue;
			}

			const Vector3 segment = line.To - line.From;
			const Vector3 offset = ray.Origin - line.From;
			const float rayLength = ray.Direction.Dot(ray.Direction);
			const float segmentLength = segment.Dot(segment);
			if (!(rayLength > 0.0f) || !(segmentLength > 0.0f)) {
				continue;
			}

			const float together = ray.Direction.Dot(segment);
			const float rayOffset = ray.Direction.Dot(offset);
			const float segmentOffset = segment.Dot(offset);
			const float denominator = rayLength * segmentLength - together * together;
			float rayDistance = denominator > 0.0f
									? (together * segmentOffset - segmentLength * rayOffset) / denominator
									: 0.0f;
			rayDistance = std::max(rayDistance, 0.0f);
			const float segmentFraction =
				std::clamp((together * rayDistance + segmentOffset) / segmentLength, 0.0f, 1.0f);
			rayDistance = std::max((together * segmentFraction - rayOffset) / rayLength, 0.0f);
			const Vector3 separation =
				ray.Origin + ray.Direction * rayDistance - (line.From + segment * segmentFraction);
			if (separation.Dot(separation) > limit || (found && rayDistance >= found->Distance)) {
				continue;
			}
			// The hit radius of slack keeps a line lying on the surface pickable.
			if (!line.AlwaysOnTop && rayDistance > surface + radius) {
				continue;
			}
			found = AdornmentHit{line.Source, rayDistance, line.AlwaysOnTop};
		}
		return found;
	}

	std::span<const gui::GuiEvent>
	AdornmentPointerRouter::Update(Store &store, const AdornmentPointer &pointer, float radius) {
		Events.clear();
		Geometry.Build(store);
		// Only a press reads the hit, so only a press pays for the ray cast.
		const bool pressed =
			(pointer.PrimaryDown && !WasPrimaryDown) || (pointer.SecondaryDown && !WasSecondaryDown);
		std::optional<AdornmentHit> hit;
		if (pressed && pointer.Inside) {
			hit = Geometry.Pick(pointer.Ray, radius);
			if (hit && !hit->AlwaysOnTop) {
				const std::optional<physics::ColliderHit> wall =
					physics::Raycast(store, pointer.Ray, hit->Distance, {.Accept = WritesSceneDepth});
				if (wall) hit = Geometry.Pick(pointer.Ray, radius, wall->Distance);
			}
		}
		const auto emit = [&](gui::EventKind kind, Entity instance) {
			if (instance != ecs::NULL_ENTITY) {
				Events.push_back(
					gui::GuiEvent{
						kind, instance, pointer.Position, core::Vector2::Zero, false, ecs::NULL_ENTITY, ""
					}
				);
			}
		};

		if (pointer.PrimaryDown && !WasPrimaryDown) {
			Primary = hit ? hit->Source : ecs::NULL_ENTITY;
			emit(gui::EventKind::InputBegan, Primary);
		} else if (pointer.PrimaryDown && WasPrimaryDown && pointer.Moved) {
			emit(gui::EventKind::MouseButton1Changed, Primary);
		} else if (!pointer.PrimaryDown && WasPrimaryDown) {
			emit(gui::EventKind::InputEnded, Primary);
			Primary = ecs::NULL_ENTITY;
		}

		if (pointer.SecondaryDown && !WasSecondaryDown) {
			Secondary = hit ? hit->Source : ecs::NULL_ENTITY;
			emit(gui::EventKind::MouseButton2Began, Secondary);
		} else if (pointer.SecondaryDown && WasSecondaryDown && pointer.Moved) {
			emit(gui::EventKind::MouseButton2Changed, Secondary);
		} else if (!pointer.SecondaryDown && WasSecondaryDown) {
			emit(gui::EventKind::MouseButton2Ended, Secondary);
			Secondary = ecs::NULL_ENTITY;
		}

		WasPrimaryDown = pointer.PrimaryDown;
		WasSecondaryDown = pointer.SecondaryDown;
		return Events;
	}

	void AdornmentPointerRouter::Forget() {
		Primary = ecs::NULL_ENTITY;
		Secondary = ecs::NULL_ENTITY;
		WasPrimaryDown = false;
		WasSecondaryDown = false;
		Events.clear();
	}
}
