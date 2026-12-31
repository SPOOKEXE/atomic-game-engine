#include "portal/WormholeLens.hpp"

#include "portal/SurfaceCapturePlan.hpp"

#include <engine/graph/Frustum.hpp>
#include <engine/render/View.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/wormhole/March.hpp>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace engine::render {

	namespace {
		constexpr std::array<CubeFaceBasis, CUBE_FACES> BASES{
			CubeFaceBasis{{1, 0, 0}, {0, 0, 1}, {0, 1, 0}},
			CubeFaceBasis{{-1, 0, 0}, {0, 0, -1}, {0, 1, 0}},
			CubeFaceBasis{{0, 1, 0}, {1, 0, 0}, {0, 0, 1}},
			CubeFaceBasis{{0, -1, 0}, {1, 0, 0}, {0, 0, -1}},
			CubeFaceBasis{{0, 0, 1}, {-1, 0, 0}, {0, 1, 0}},
			CubeFaceBasis{{0, 0, -1}, {1, 0, 0}, {0, 1, 0}},
		};

		wormhole::ShapeKind KindOf(scene::WormholeShape shape) {
			switch (shape) {
			case scene::WormholeShape::Sphere:
				return wormhole::ShapeKind::Sphere;
			case scene::WormholeShape::Disc:
				return wormhole::ShapeKind::Disc;
			case scene::WormholeShape::Box:
				return wormhole::ShapeKind::Box;
			case scene::WormholeShape::Prism:
				return wormhole::ShapeKind::Prism;
			case scene::WormholeShape::Torus:
				return wormhole::ShapeKind::Torus;
			case scene::WormholeShape::Cylinder:
				return wormhole::ShapeKind::Cylinder;
			}
			return wormhole::ShapeKind::Sphere;
		}

		// The library's floor and cap: NaN reads as the floor, infinity as the cap.
		double Floored(float length) {
			const double value = static_cast<double>(length);
			if (!(value >= wormhole::MINIMUM_LENGTH)) return wormhole::MINIMUM_LENGTH;
			return std::min(value, wormhole::MAXIMUM_LENGTH);
		}
	}

	CubeFaceBasis FaceBasis(CubeFace face) {
		return BASES[static_cast<size_t>(face)];
	}

	CubeStripCoordinate StripCoordinate(glm::vec3 direction) {
		const glm::vec3 magnitude = glm::abs(direction);
		CubeFace face;
		if (magnitude.x >= magnitude.y && magnitude.x >= magnitude.z) {
			face = direction.x >= 0.0f ? CubeFace::PositiveX : CubeFace::NegativeX;
		} else if (magnitude.y >= magnitude.z) {
			face = direction.y >= 0.0f ? CubeFace::PositiveY : CubeFace::NegativeY;
		} else {
			face = direction.z >= 0.0f ? CubeFace::PositiveZ : CubeFace::NegativeZ;
		}
		const CubeFaceBasis basis = FaceBasis(face);
		const float forward = glm::dot(direction, basis.Forward);
		if (!(forward > 0.0f)) return {face, glm::vec2(0.5f)};
		const float across = glm::dot(direction, basis.Right) / forward;
		const float up = glm::dot(direction, basis.Up) / forward;
		return {face, glm::vec2(0.5f + 0.5f * across, 0.5f - 0.5f * up)};
	}

	core::CFrame WormholeCubeFaceFrame(const core::CFrame &mouth, uint8_t face) {
		const CubeFaceBasis basis = FaceBasis(static_cast<CubeFace>(std::min<uint8_t>(face, CUBE_FACES - 1)));
		// Columns are the camera's right, up and back axes, so it looks down -Z.
		const glm::mat3 local(basis.Right, basis.Up, -basis.Forward);
		return core::CFrame(mouth.Position, glm::normalize(mouth.Rotation() * glm::quat_cast(local)));
	}

	glm::mat4
	CubeFaceViewProjection(const core::CFrame &mouth, CubeFace face, float nearPlane, float farPlane) {
		const core::CFrame placed = WormholeCubeFaceFrame(mouth, static_cast<uint8_t>(face));
		const glm::quat rotation = placed.Rotation();
		scene::Camera camera;
		camera.FieldOfViewRadians = std::numbers::pi_v<float> * 0.5f;
		camera.NearPlane = nearPlane;
		camera.FarPlane = farPlane;
		return scene::ResolveCamera(core::CFrame(mouth.Position, rotation), camera, 1.0f).ViewProjection;
	}

	wormhole::WormholeShape LibraryShape(const scene::WormholeState &pair) {
		return wormhole::WormholeShape{
			.Kind = KindOf(pair.Shape),
			.Size = {Floored(pair.Size.X), Floored(pair.Size.Y), Floored(pair.Size.Z)},
			.Depth = Floored(pair.Depth),
			.Squash = static_cast<double>(pair.Squash),
			.Softness = static_cast<double>(pair.Softness),
		};
	}

	double EffectiveLensRadius(const scene::WormholeState &pair, const wormhole::WormholeShape &shape) {
		return wormhole::LensBound(shape, static_cast<double>(pair.LensRadius));
	}

	MouthFootprint FootprintOf(
		const core::CFrame &mouth,
		float lensRadius,
		const glm::mat4 &viewProjection,
		const core::Vector3 &eye,
		uint32_t width,
		uint32_t height
	) {
		MouthFootprint footprint;
		const core::Vector3 offset = eye - mouth.Position;
		const float distance = std::sqrt(offset.Dot(offset));
		footprint.Distance = lensRadius > 0.0f ? distance / lensRadius : std::numeric_limits<float>::max();
		footprint.EyeInside = distance < lensRadius;
		const PixelRect whole{0, 0, int32_t(width), int32_t(height)};
		const graph::Frustum frustum = graph::Frustum::FromViewProjection(viewProjection);
		footprint.Visible = footprint.EyeInside || frustum.Intersects(mouth.Position, lensRadius);
		if (!footprint.Visible) return footprint;

		// The box around the sphere bounds its projection; a corner at or
		// behind the eye plane leaves the projection unbounded.
		glm::vec2 least(std::numeric_limits<float>::max());
		glm::vec2 most(-std::numeric_limits<float>::max());
		bool bounded = !footprint.EyeInside;
		for (int corner = 0; corner < 8 && bounded; ++corner) {
			const glm::vec3 point{
				mouth.Position.X + ((corner & 1) ? lensRadius : -lensRadius),
				mouth.Position.Y + ((corner & 2) ? lensRadius : -lensRadius),
				mouth.Position.Z + ((corner & 4) ? lensRadius : -lensRadius),
			};
			const glm::vec4 clip = viewProjection * glm::vec4(point, 1.0f);
			if (!(clip.w > 1e-4f)) {
				bounded = false;
				break;
			}
			const glm::vec2 pixel{
				(clip.x / clip.w * 0.5f + 0.5f) * float(width),
				(0.5f - clip.y / clip.w * 0.5f) * float(height)
			};
			least = glm::min(least, pixel);
			most = glm::max(most, pixel);
		}
		if (!bounded) {
			footprint.Rect = whole;
		} else {
			const int32_t left = std::clamp(int32_t(std::floor(least.x)), 0, int32_t(width));
			const int32_t top = std::clamp(int32_t(std::floor(least.y)), 0, int32_t(height));
			const int32_t right = std::clamp(int32_t(std::ceil(most.x)), 0, int32_t(width));
			const int32_t bottom = std::clamp(int32_t(std::ceil(most.y)), 0, int32_t(height));
			footprint.Rect = {left, top, right - left, bottom - top};
			footprint.Visible = footprint.Rect.Width > 0 && footprint.Rect.Height > 0;
		}
		footprint.Extent = uint32_t(std::max(footprint.Rect.Width, footprint.Rect.Height));
		return footprint;
	}

	uint32_t RefreshIntervalFor(float distance) {
		if (distance < 4.0f) return 1;
		if (distance < 12.0f) return 2;
		return 4;
	}

	size_t PlanWormholes(const WormholePlanRequest &request, std::span<WormholePairPlan> out) {
		if (out.empty() || request.Width == 0 || request.Height == 0) return 0;
		// Pixels per radian at the view's centre: the projection's vertical
		// scale is the length of the view-projection's second row.
		const glm::vec3 vertical{
			request.ViewProjection[0][1], request.ViewProjection[1][1], request.ViewProjection[2][1]
		};
		const uint32_t sharp = uint32_t(std::ceil(glm::length(vertical) * float(request.Height)));
		std::array<WormholePairPlan, scene::MAX_SCENE_WORMHOLES> candidates{};
		std::array<float, scene::MAX_SCENE_WORMHOLES> nearest{};
		size_t count = 0;
		for (size_t index = 0; index < request.Pairs.size() && count < candidates.size(); ++index) {
			const scene::WormholeState &pair = request.Pairs[index];
			const wormhole::WormholeShape shape = LibraryShape(pair);
			const float lens = float(EffectiveLensRadius(pair, shape));
			WormholePairPlan plan;
			plan.Pair = index;
			plan.Mouths[0] = FootprintOf(
				pair.FrameA, lens, request.ViewProjection, request.Eye, request.Width, request.Height
			);
			plan.Mouths[1] = FootprintOf(
				pair.FrameB, lens, request.ViewProjection, request.Eye, request.Width, request.Height
			);
			if (!plan.Mouths[0].Visible && !plan.Mouths[1].Visible) continue;
			nearest[count] = std::min(plan.Mouths[0].Distance, plan.Mouths[1].Distance);
			uint32_t extent = 0;
			uint32_t most = MAX_WORMHOLE_FACE;
			for (const MouthFootprint &mouth : plan.Mouths) {
				if (!mouth.Visible) continue;
				if (mouth.EyeInside) most = INSIDE_WORMHOLE_FACE;
				extent = std::max(extent, mouth.EyeInside ? 2 * INSIDE_WORMHOLE_FACE : mouth.Extent);
			}
			const uint32_t held = index < request.Held.size() ? request.Held[index] : 0;
			plan.Face =
				IsFlatOpening(pair)
					? MIN_WORMHOLE_FACE
					: std::clamp(
						  MirrorCaptureExtent(most, std::min(sharp, extent), held), MIN_WORMHOLE_FACE, most
					  );
			// At the larger face each mouth is drawn every other frame, in turn.
			plan.RefreshInterval =
				std::max(RefreshIntervalFor(nearest[count]), plan.Face > MAX_WORMHOLE_FACE ? 2u : 1u);
			candidates[count++] = plan;
		}

		std::array<size_t, scene::MAX_SCENE_WORMHOLES> order{};
		for (size_t index = 0; index < count; ++index)
			order[index] = index;
		std::ranges::sort(
			std::span(order).first(std::min(count, order.size())), [&](size_t left, size_t right) {
				return nearest[left] != nearest[right] ? nearest[left] < nearest[right]
													   : candidates[left].Pair < candidates[right].Pair;
			}
		);
		size_t live = std::min({count, out.size(), MAX_LIVE_WORMHOLE_PAIRS});
		for (size_t index = 0; index < live; ++index)
			out[index] = candidates[order[index]];

		// Two cubes of six faces each per pair. The largest face gives up
		// resolution first, the farthest of those, and when every pair is at
		// the floor the farthest is dropped.
		const auto texels = [&] {
			uint64_t total = 0;
			for (size_t index = 0; index < live; ++index)
				if (out[index].Face <= MAX_WORMHOLE_FACE) total += 12ull * out[index].Face * out[index].Face;
			return total;
		};
		while (live != 0 && texels() > WORMHOLE_PIXEL_BUDGET) {
			size_t shrink = live;
			for (size_t index = live; index-- > 0;) {
				if (out[index].Face > MIN_WORMHOLE_FACE && out[index].Face <= MAX_WORMHOLE_FACE &&
					(shrink == live || out[index].Face > out[shrink].Face))
					shrink = index;
			}
			if (shrink == live) {
				--live;
			} else {
				out[shrink].Face /= 2;
			}
		}
		return live;
	}

	EyeOnProfile EyeProfile(
		const wormhole::LensProfile &profile,
		const wormhole::WormholeShape &shape,
		wormhole::MouthSide side,
		glm::dvec3 localEye
	) {
		EyeOnProfile eye;
		const double flatRadius = wormhole::ProfilePoint(profile, profile.FlatLength).X;
		if (glm::dot(localEye, localEye) > flatRadius * flatRadius) return eye;
		// Any direction across the radial one is tangent there; Settle only
		// projects it, and the settled point does not depend on it.
		const glm::dvec3 radial =
			glm::length(localEye) > 0.0 ? glm::normalize(localEye) : glm::dvec3(1, 0, 0);
		const glm::dvec3 helper = std::abs(radial.x) < 0.9 ? glm::dvec3(1, 0, 0) : glm::dvec3(0, 1, 0);
		const glm::dvec3 across = glm::normalize(helper - radial * glm::dot(helper, radial));
		const auto placed = wormhole::PlaceOnSide(
			shape, side, {localEye.x, localEye.y, localEye.z}, {across.x, across.y, across.z}
		);
		if (!placed) return eye;
		const double l = wormhole::ProfileCoordinate(profile, placed->Position);
		const wormhole::Double4 slope = wormhole::ProfileTangent(profile, l);
		const double norm = std::hypot(slope.X, slope.W);
		if (!(norm > 0.0)) return eye;
		eye.Inside = true;
		eye.L = float(l);
		eye.Radius = float(wormhole::ProfilePoint(profile, l).X);
		eye.Along = float(slope.X / norm);
		return eye;
	}

	glm::mat4 WorldToChart(const core::CFrame &mouth, bool sideB, wormhole::ShapeKind kind) {
		const glm::mat4 inverse = glm::inverse(mouth.ToMatrix());
		if (!sideB) return inverse;
		const wormhole::Double3 reflection = wormhole::ChartReflection(kind);
		return glm::scale(
				   glm::mat4(1.0f), glm::vec3(float(reflection.X), float(reflection.Y), float(reflection.Z))
			   ) *
			   inverse;
	}

	std::optional<glm::quat> TurnToOwnSide(const scene::WormholeState &pair, scene::WormholeEyeState &eye) {
		const uint8_t side =
			wormhole::SideOf({eye.Position[0], eye.Position[1], eye.Position[2], eye.Position[3]}) ==
					wormhole::MouthSide::B
				? 1
				: 0;
		if (!eye.Inside || side == eye.EntrySide || pair.RemoteSide != scene::WORMHOLE_LOCAL_PAIR)
			return std::nullopt;
		std::array<glm::dvec4, 3> axes;
		for (size_t axis = 0; axis < axes.size(); ++axis)
			axes[axis] = glm::make_vec4(&eye.Axes[4 * axis]);
		// The way across all three axes is the surface's normal there. Taken in this order it points
		// down along w on the sheet they came in on, and so up on the other one.
		glm::dvec4 normal;
		for (int part = 0; part < 4; ++part) {
			glm::dmat3 minor;
			for (int axis = 0; axis < 3; ++axis)
				for (int row = 0, from = 0; from < 4; ++from)
					if (from != part) minor[axis][row++] = axes[size_t(axis)][from];
			normal[part] = (part % 2 == 0 ? 1.0 : -1.0) * glm::determinant(minor);
		}
		normal = glm::normalize(normal);
		// The middle may be a straight piece, along which it leans neither way.
		if (!(normal.w > -0.5)) return std::nullopt;
		// The least turn that lays the surface flat there gives the axes in that side's chart.
		const glm::dvec4 middle = (normal + glm::dvec4(0.0, 0.0, 0.0, 1.0)) / (1.0 + normal.w);
		glm::dmat3 flat;
		for (int axis = 0; axis < 3; ++axis)
			flat[axis] = glm::dvec3(axes[size_t(axis)] - axes[size_t(axis)].w * middle);
		for (int own = 0; own < 3; ++own) {
			glm::dvec4 image(0.0);
			for (int axis = 0; axis < 3; ++axis)
				image += flat[axis][own] * axes[size_t(axis)];
			for (int part = 0; part < 4; ++part)
				eye.Axes[4 * own + part] = float(image[part]);
		}
		const auto toChart = [&](uint8_t of) {
			return glm::dmat3(WorldToChart(
				of == 1 ? pair.FrameB : pair.FrameA, of == 1, static_cast<wormhole::ShapeKind>(pair.Shape)
			));
		};
		const glm::dmat3 turn = glm::transpose(toChart(side)) * flat * toChart(eye.EntrySide);
		eye.EntrySide = side;
		return glm::normalize(glm::quat(glm::quat_cast(turn)));
	}

	glm::mat4 CubeToWorld(const scene::WormholeState &pair, size_t side) {
		const core::CFrame &mouth = side == 0 ? pair.FrameA : pair.FrameB;
		glm::mat4 toWorld = glm::mat4_cast(mouth.Rotation());
		toWorld[3] = glm::vec4(mouth.Position.X, mouth.Position.Y, mouth.Position.Z, 1.0f);
		if (pair.RemoteSide == side) toWorld[3].w = 0.0f;
		return toWorld;
	}

	std::array<glm::vec3, 2> CubeStands(const CubeStandRequest &request) {
		// Of the lens radius, how far off an eye no longer moves the cubes.
		constexpr float LEAVES = 2.0f;
		// How much a line counts that the view does not have, by one that it has. They keep the
		// place from jumping where the view begins to see out of a side.
		constexpr double UNSEEN = 0.01;
		// Of the lens radius, how far a line passes that counts half. Those that wind round the
		// throat leave anywhere.
		constexpr double STRAY = 0.1;
		// How hard the middle pulls, by all the lines.
		constexpr double MIDDLE = 0.01;
		constexpr int ACROSS = 9, UP = 5;

		std::array<glm::vec3, 2> stands{glm::vec3(0.0f), glm::vec3(0.0f)};
		const scene::WormholeState &pair = *request.Pair;
		const wormhole::LensTable &table = *request.Table;
		const core::Vector3 &eye = request.Camera.Position;
		const auto lens = float(table.LensRadius);
		const float toA = (eye - pair.FrameA.Position).Magnitude();
		const float toB = (eye - pair.FrameB.Position).Magnitude();
		const bool throat = request.Throat != nullptr;
		const bool sideB = throat ? request.Throat->EntrySide == 1 : toB < toA;
		const float weight = throat ? 1.0f : 1.0f - glm::smoothstep(1.0f, LEAVES, std::min(toA, toB) / lens);
		if (!(weight > 0.0f)) return stands;

		const glm::dmat4 toChart(
			WorldToChart(sideB ? pair.FrameB : pair.FrameA, sideB, wormhole::ShapeKind::Sphere)
		);
		const wormhole::Double3 turned = wormhole::ChartReflection(wormhole::ShapeKind::Sphere);
		const glm::dvec3 reflection(turned.X, turned.Y, turned.Z);
		const glm::dvec4 origin = toChart * glm::dvec4(eye.X, eye.Y, eye.Z, 1.0);
		struct Line {
			glm::dvec3 Point, Way;
			double Weight;
			bool OfB;
		};
		std::array<Line, ACROSS * UP + 27> lines;
		size_t count = 0;
		const auto follow = [&](const glm::dvec3 &ray, double counts) {
			const glm::dvec3 way = glm::normalize(glm::dmat3(toChart) * ray);
			wormhole::MarchExit exit;
			if (throat) {
				const float *const at = request.Throat->Position, *const axes = request.Throat->Axes;
				std::array<double, 4> heading{};
				for (int row = 0; row < 4; ++row)
					for (int axis = 0; axis < 3; ++axis)
						heading[row] += double(axes[4 * axis + row]) * way[axis];
				exit = wormhole::LookupLensFrom(
					table, {{at[0], at[1], at[2], at[3]}, {heading[0], heading[1], heading[2], heading[3]}}
				);
			} else {
				exit = wormhole::LookupLens(
					table,
					{sideB ? wormhole::MouthSide::B : wormhole::MouthSide::A,
					 {origin.x, origin.y, origin.z},
					 {way.x, way.y, way.z}}
				);
			}
			if (exit.Lost) return;
			const bool ofB = exit.Side == wormhole::MouthSide::B;
			const glm::dvec3 axes = ofB ? reflection : glm::dvec3(1.0);
			lines[count++] = {
				axes * glm::dvec3(exit.Position.X, exit.Position.Y, exit.Position.Z),
				axes * glm::dvec3(exit.Direction.X, exit.Direction.Y, exit.Direction.Z),
				counts,
				ofB
			};
		};
		const glm::dmat3 camera(glm::mat3_cast(request.Camera.Rotation()));
		for (int row = 0; row < UP; ++row)
			for (int column = 0; column < ACROSS; ++column)
				follow(
					camera * glm::dvec3(
								 (2.0 * column / (ACROSS - 1) - 1.0) * request.Half.x,
								 (2.0 * row / (UP - 1) - 1.0) * request.Half.y,
								 -1.0
							 ),
					1.0
				);
		for (int x = -1; x <= 1; ++x)
			for (int y = -1; y <= 1; ++y)
				for (int z = -1; z <= 1; ++z)
					if (x != 0 || y != 0 || z != 0) follow(glm::dvec3(x, y, z), UNSEEN);

		for (size_t side = 0; side < stands.size(); ++side) {
			glm::dvec3 stand(0.0);
			if (!throat && side == size_t(sideB)) {
				// The world an eye stands in it sees straight, but for a rim of it in the ball.
				stand = (sideB ? reflection : glm::dvec3(1.0)) * glm::dvec3(origin);
				const double away = glm::length(stand);
				stands[side] = weight * glm::vec3(away > lens ? stand * (lens / away) : stand);
				continue;
			}
			// The second and third time without the strays of the one before.
			for (int turn = 0; turn < 3; ++turn) {
				glm::dmat3 left(0.0);
				glm::dvec3 right(0.0);
				double whole = 0.0;
				for (const Line &line : std::span(lines).first(count)) {
					if (line.OfB != (side == 1)) continue;
					const glm::dmat3 across = glm::dmat3(1.0) - glm::outerProduct(line.Way, line.Way);
					const double off = glm::length(across * (line.Point - stand)) / (STRAY * lens);
					const double counts = turn == 0 ? line.Weight : line.Weight / (1.0 + off * off);
					left += counts * across;
					right += counts * (across * line.Point);
					whole += counts;
				}
				if (!(whole > 0.0)) break;
				stand = glm::inverse(left + glm::dmat3(MIDDLE * whole)) * right;
			}
			const double out = glm::length(stand);
			if (out > lens) stand *= lens / out;
			stands[side] = weight * glm::vec3(stand);
		}
		return stands;
	}

	void FillShapeUniforms(
		WormholeUniforms &uniforms, const wormhole::WormholeShape &shape, double lensRadius, bool sideB
	) {
		const wormhole::MarchSettings settings = wormhole::RenderSettings(shape);
		uniforms.Mode.x = float(static_cast<uint8_t>(shape.Kind));
		uniforms.Mode.y = sideB ? 1.0f : -1.0f;
		uniforms.Size = glm::vec4(
			float(shape.Size.X),
			float(shape.Size.Y),
			float(shape.Size.Z),
			float(wormhole::EffectiveDepth(shape))
		);
		uniforms.Throat = glm::vec4(
			float(wormhole::EffectiveSquash(shape)),
			float(wormhole::EffectiveSoftness(shape)),
			float(lensRadius),
			float(wormhole::FeatureLength(shape))
		);
		uniforms.Steps = glm::vec4(
			float(settings.MinimumStep),
			float(settings.MaximumStep),
			float(settings.StepScale),
			float(settings.MaximumSteps)
		);
		uniforms.Bounds.x = float(wormhole::BoundingRadius(shape));
	}
	size_t PlaceWormholeRiders(
		std::span<scene::DrawInstance> instances,
		std::span<const scene::WormholeState> pairs,
		std::span<const scene::WormholeRiderState> riders,
		std::span<glm::vec4> spheres
	) {
		if (riders.empty()) return 0;
		struct Placement {
			uint64_t Entity = 0;
			uint64_t Rig = 0;
			glm::vec3 Centre{0.0f};
			float Scale = 1.0f;
		};
		std::array<Placement, scene::MAX_SCENE_WORMHOLE_RIDERS> placements{};
		size_t placed = 0;
		for (const scene::WormholeRiderState &rider : riders) {
			if (rider.Entity == 0 || rider.Pair >= pairs.size() || placed == placements.size()) continue;
			const scene::WormholeState &pair = pairs[rider.Pair];
			// A flat opening bends nothing, and past one to another world the rows
			// can stand on either side of it (the host's `DrawDoorways`).
			if (pair.RemoteSide != scene::WORMHOLE_LOCAL_PAIR && IsFlatOpening(pair)) continue;
			const wormhole::Double4 point{
				rider.Position[0], rider.Position[1], rider.Position[2], rider.Position[3]
			};
			const core::CFrame &mouth =
				wormhole::SideOf(point) == wormhole::MouthSide::A ? pair.FrameA : pair.FrameB;
			placements[placed++] = {
				.Entity = rider.Entity,
				.Centre = {mouth.Position.X, mouth.Position.Y, mouth.Position.Z},
				.Scale = float(wormhole::ApparentScale(LibraryShape(pair), point)),
			};
		}
		// A character's limbs share its root's rig, and are moved with it.
		for (const scene::DrawInstance &instance : instances)
			for (size_t index = 0; index < placed; ++index)
				if (instance.Source == placements[index].Entity && instance.Rig != 0)
					placements[index].Rig = instance.Rig;
		size_t written = 0;
		for (scene::DrawInstance &instance : instances) {
			const Placement *found = nullptr;
			for (size_t index = 0; index < placed && !found; ++index) {
				const Placement &placement = placements[index];
				if (InRiderBody(instance, placement.Entity, placement.Rig)) found = &placement;
			}
			if (!found) continue;
			const glm::vec3 position{
				instance.Frame.Position.X, instance.Frame.Position.Y, instance.Frame.Position.Z
			};
			const glm::vec3 apparent = found->Centre + (position - found->Centre) * found->Scale;
			instance.Frame.Position = {apparent.x, apparent.y, apparent.z};
			instance.HalfExtent = instance.HalfExtent * found->Scale;
			if (written == spheres.size()) continue;
			const glm::vec3 half{instance.HalfExtent.X, instance.HalfExtent.Y, instance.HalfExtent.Z};
			spheres[written++] = glm::vec4(apparent, glm::length(half));
		}
		return written;
	}

	glm::mat4 ThroughDoorway(const scene::WormholeState &pair, size_t from) {
		const core::CFrame &near = from == 0 ? pair.FrameA : pair.FrameB;
		const core::CFrame &far = from == 0 ? pair.FrameB : pair.FrameA;
		return (far * near.Inverse()).ToMatrix();
	}

	bool IsFlatDoorway(const scene::WormholeState &pair) {
		return pair.RemoteSide == scene::WORMHOLE_LOCAL_PAIR && IsFlatOpening(pair);
	}

	bool IsFlatOpening(const scene::WormholeState &pair) {
		const wormhole::WormholeShape shape = LibraryShape(pair);
		if (!wormhole::IsThinShape(shape) || std::abs(wormhole::EffectiveSquash(shape) - 1.0) > 1e-3)
			return false;
		const double opening = -wormhole::OpeningDistance(shape, 0.0, 0.0);
		const double bend =
			shape.Size.Z + wormhole::EffectiveDepth(shape) + wormhole::EffectiveSoftness(shape);
		return bend <= 0.05 * opening;
	}

	bool StandsPast(const glm::vec4 &plane, const core::Vector3 &centre) {
		return plane == glm::vec4(0.0f) ||
			   glm::dot(plane, glm::vec4(centre.X, centre.Y, centre.Z, 1.0f)) > 0.05f;
	}

	glm::mat4 NarrowTo(const PixelRect &rect, uint32_t width, uint32_t height) {
		const glm::vec2 scale{float(width) / float(rect.Width), float(height) / float(rect.Height)};
		const glm::vec2 middle{
			(float(rect.X) + 0.5f * float(rect.Width)) / float(width) * 2.0f - 1.0f,
			1.0f - (float(rect.Y) + 0.5f * float(rect.Height)) / float(height) * 2.0f
		};
		glm::mat4 narrow(1.0f);
		narrow[0][0] = scale.x;
		narrow[1][1] = scale.y;
		narrow[3][0] = -middle.x * scale.x;
		narrow[3][1] = -middle.y * scale.y;
		return narrow;
	}

	DoorwayView ViewThroughDoorway(
		const scene::WormholeState &pair,
		size_t mouth,
		const core::CFrame &camera,
		const glm::mat4 &projection,
		uint32_t width,
		uint32_t height
	) {
		DoorwayView view;
		const core::CFrame &near = mouth == 0 ? pair.FrameA : pair.FrameB;
		const core::CFrame &far = mouth == 0 ? pair.FrameB : pair.FrameA;
		const glm::mat4 seen = scene::ResolveSurfaceCamera(camera, projection).ViewProjection;
		const MouthFootprint footprint = FootprintOf(
			near, float(wormhole::BoundingRadius(LibraryShape(pair))), seen, camera.Position, width, height
		);
		if (!footprint.Visible) return view;
		view.Rect = footprint.Rect;

		const core::CFrame carried = far * (near.Inverse() * camera);
		view.Eye = {carried.Position.X, carried.Position.Y, carried.Position.Z};
		const core::Vector3 forward = carried.LookVector();
		view.Forward = {forward.X, forward.Y, forward.Z};
		const glm::vec3 centre{far.Position.X, far.Position.Y, far.Position.Z};
		glm::vec3 normal = glm::mat3_cast(far.Rotation()) * glm::vec3(0.0f, 0.0f, 1.0f);
		float separation = glm::dot(centre - view.Eye, normal);
		if (separation < 0.0f) {
			normal = -normal;
			separation = -separation;
		}
		const float offset = glm::dot(normal, centre);
		view.Plane = glm::vec4(normal, -offset);

		view.ViewProjection = scene::ResolveSurfaceCamera(carried, projection).ViewProjection;
		view.Clipped = view.ViewProjection;
		view.Camera = carried;
		view.Projection = projection;
		// The skew is derived for a perspective projection, the one kind whose
		// last row reads the view depth.
		if (separation > DOORWAY_CLIP_SEPARATION && projection[2][3] != 0.0f) {
			view.Projection = scene::ObliqueProjection(
				projection, carried, core::Vector3{normal.x, normal.y, normal.z}, offset
			);
			view.Clipped = scene::ResolveSurfaceCamera(carried, view.Projection).ViewProjection;
		}
		view.Opening = NarrowTo(view.Rect, width, height) * view.Clipped;
		return view;
	}

	bool StandsInDoorway(const scene::DrawInstance &row, const scene::WormholeState &pair, size_t side) {
		// Every row of the view comes through here, so the ones nowhere near the
		// mouth go first. Twice the size's length holds any shape's opening.
		const core::CFrame &mouth = side == 0 ? pair.FrameA : pair.FrameB;
		const core::Vector3 offset = row.Frame.Position - mouth.Position;
		const float reach = 2.0f * pair.Size.Magnitude() + row.HalfExtent.Magnitude();
		if (!(offset.Dot(offset) <= reach * reach)) return false;
		const wormhole::WormholeShape shape = LibraryShape(pair);
		if (!wormhole::IsThinShape(shape)) return false;

		// The row's bounds in the mouth's axes.
		const core::CFrame local = mouth.Inverse() * row.Frame;
		const glm::mat3 axes = glm::mat3_cast(local.Rotation());
		const glm::dvec3 centre{local.Position.X, local.Position.Y, local.Position.Z};
		glm::dvec3 half{0.0};
		for (int axis = 0; axis < 3; ++axis) {
			const float extent =
				axis == 0 ? row.HalfExtent.X : (axis == 1 ? row.HalfExtent.Y : row.HalfExtent.Z);
			half += glm::dvec3(glm::abs(axes[axis]) * extent);
		}
		// Out of both faces of the slab the mouth fills.
		const double slab = shape.Size.Z + wormhole::EffectiveSoftness(shape);
		if (!(half.z - std::abs(centre.z) > slab)) return false;

		glm::dvec2 opening{shape.Size.X};
		if (shape.Kind == wormhole::ShapeKind::Box) opening.y = shape.Size.Y;
		if (shape.Kind == wormhole::ShapeKind::Prism)
			opening = glm::dvec2{2.0 * shape.Size.X / std::sqrt(3.0)};
		if (half.x > opening.x || half.y > opening.y) return false;
		// The point of the bounds nearest the opening's middle, a little inside
		// the rim, so a post flush with the opening is not in it.
		const double x = std::clamp(0.0, centre.x - half.x, centre.x + half.x);
		const double y = std::clamp(0.0, centre.y - half.y, centre.y + half.y);
		return wormhole::OpeningDistance(shape, x, y) < -0.01 * std::min(opening.x, opening.y);
	}

	void AppendDoorwayTwins(
		std::span<const scene::DrawInstance> rows,
		std::span<const scene::WormholeState> pairs,
		std::span<const scene::WormholeRiderState> riders,
		std::vector<scene::DrawInstance> &twins
	) {
		for (const scene::WormholeState &pair : pairs) {
			if (pair.RemoteSide != scene::WORMHOLE_LOCAL_PAIR || !wormhole::IsThinShape(LibraryShape(pair)))
				continue;
			for (const scene::DrawInstance &row : rows) {
				if (row.Rig != 0 || row.SkinCount != 0 || row.Surface >= 0) continue;
				for (size_t side = 0; side < 2; ++side) {
					if (!StandsInDoorway(row, pair, side)) continue;
					const bool rides = std::any_of(riders.begin(), riders.end(), [&](const auto &rider) {
						return InRiderBody(row, rider.Entity, 0);
					});
					if (rides) break;
					const core::CFrame &near = side == 0 ? pair.FrameA : pair.FrameB;
					const core::CFrame &far = side == 0 ? pair.FrameB : pair.FrameA;
					scene::DrawInstance &twin = twins.emplace_back(row);
					twin.Frame = far * (near.Inverse() * row.Frame);
					// One resident GPU row per twin: the mouth it comes out of
					// tells the twins of one part apart.
					const uint64_t out = side == 0 ? pair.EntityB : pair.EntityA;
					twin.Variant = scene::NonzeroSignature(scene::MixSignature(row.Variant ^ 0xD00Dull, out));
				}
			}
		}
	}

	size_t MarkDoorwayBodies(
		std::span<const scene::DrawInstance> instances,
		std::span<const uint32_t> order,
		const DoorwaySlots &slots,
		const scene::WormholeState &pair,
		size_t side,
		std::vector<uint8_t> &marked
	) {
		const uint32_t blendedEnd = slots.FirstBlended + slots.Blended;
		if (marked.size() < std::max(slots.Opaque, blendedEnd))
			marked.resize(std::max(slots.Opaque, blendedEnd), 0);
		const wormhole::WormholeShape shape = LibraryShape(pair);
		if (!wormhole::IsThinShape(shape)) return 0;
		const core::Vector3 mouth = side == 0 ? pair.FrameA.Position : pair.FrameB.Position;
		const float reach = float(EffectiveLensRadius(pair, shape));
		const float largest = float(wormhole::BoundingRadius(shape));
		const auto radiusOf = [](const scene::DrawInstance &row) {
			return glm::length(glm::vec3(row.HalfExtent.X, row.HalfExtent.Y, row.HalfExtent.Z));
		};
		const auto reaches = [&](const scene::DrawInstance &row) {
			return (row.Frame.Position - mouth).Magnitude() <= reach + radiusOf(row);
		};
		const auto near = [&](const scene::DrawInstance &row) {
			return row.Rig != 0 && radiusOf(row) <= largest && reaches(row);
		};
		const auto rowAt = [&](uint32_t slot) -> const scene::DrawInstance * {
			if (slot >= order.size() || order[slot] >= instances.size()) return nullptr;
			return &instances[order[slot]];
		};
		// The opaque run, then the blended one.
		const auto each = [&](auto &&visit) {
			for (uint32_t slot = 0; slot < slots.Opaque; ++slot)
				visit(slot, false);
			for (uint32_t slot = slots.FirstBlended; slot < blendedEnd; ++slot)
				visit(slot, true);
		};
		// A rig is one body: any limb near the mouth takes the rest with it.
		std::vector<uint64_t> rigs;
		each([&](uint32_t slot, bool) {
			if (const scene::DrawInstance *row = rowAt(slot); row && near(*row)) rigs.push_back(row->Rig);
		});
		size_t count = 0;
		each([&](uint32_t slot, bool blended) {
			const scene::DrawInstance *row = rowAt(slot);
			if (!row) return;
			const bool body = row->Rig != 0 && std::find(rigs.begin(), rigs.end(), row->Rig) != rigs.end();
			if (!body && !(blended && reaches(*row)) && !(row->Rig == 0 && StandsInDoorway(*row, pair, side)))
				return;
			if (marked[slot] == 0) ++count;
			marked[slot] = 1;
		});
		return count;
	}

	std::vector<MouthInWay> MouthsInWay(std::span<const scene::WormholeState> pairs) {
		std::vector<MouthInWay> mouths;
		for (size_t index = 0; index < pairs.size(); ++index) {
			const scene::WormholeState &pair = pairs[index];
			const wormhole::WormholeShape shape = LibraryShape(pair);
			const float radius = float(EffectiveLensRadius(pair, shape));
			for (const size_t side : {size_t(0), size_t(1)}) {
				const core::CFrame &placed = side == 0 ? pair.FrameA : pair.FrameB;
				mouths.push_back(
					{.Centre = placed.Position,
					 .Axis = placed.VectorToWorldSpace({0.0f, 0.0f, 1.0f}),
					 .Radius = radius,
					 .Thin = wormhole::IsThinShape(shape),
					 .Ball = pair.Shape == scene::WormholeShape::Sphere,
					 .Pair = index,
					 .Side = side}
				);
			}
		}
		return mouths;
	}

	std::optional<bool>
	HiddenByBall(const MouthInWay &mouth, const core::Vector3 &eye, const core::Vector3 &middle) {
		const core::Vector3 toSign = middle - eye, toMouth = mouth.Centre - eye;
		const float away = toSign.Magnitude();
		const float along = toSign.Dot(toMouth) / std::max(away, 1.0e-6f);
		const float inside = along * along - toMouth.MagnitudeSquared() + mouth.Radius * mouth.Radius;
		if (!mouth.Ball || inside < 0.0f || along + std::sqrt(inside) < 0.0f) return std::nullopt;
		return away >= along - std::sqrt(inside);
	}

	std::optional<size_t> PlaceAmongMouths(
		std::span<const MouthInWay> mouths, const core::Vector3 &eye, const core::Vector3 &middle, float reach
	) {
		const core::Vector3 toSign = middle - eye;
		const float signAway = toSign.Magnitude();
		const auto halfAngle = [](float radius, float away) {
			return std::asin(std::min(radius / std::max(away, 1.0e-6f), 1.0f));
		};
		bool waits = false;
		for (size_t index = 0; index < mouths.size(); ++index) {
			const MouthInWay &mouth = mouths[index];
			const core::Vector3 toMouth = mouth.Centre - eye;
			const float away = toMouth.Magnitude();
			if (away > mouth.Radius && signAway > reach) {
				const float apart =
					std::acos(std::clamp(toSign.Dot(toMouth) / (signAway * away), -1.0f, 1.0f));
				if (apart > halfAngle(mouth.Radius, away) + halfAngle(reach, signAway)) continue;
			}
			const core::Vector3 fromMouth = middle - mouth.Centre;
			bool before = mouth.Thin ? fromMouth.Dot(mouth.Axis) * toMouth.Dot(mouth.Axis) < 0.0f
									 : fromMouth.Dot(toMouth) < 0.0f;
			// The body of a sign that is in the sphere is hidden, so the sign is as well.
			if (const std::optional<bool> hidden = HiddenByBall(mouth, eye, middle)) before = !*hidden;
			if (before)
				waits = true;
			else if (waits)
				return index;
		}
		return waits ? std::optional(mouths.size()) : std::nullopt;
	}

	bool SignOver(std::span<const core::Vector3> parts, const core::Vector3 &middle) {
		return std::ranges::any_of(parts, [&](const core::Vector3 &part) {
			return (part - middle).MagnitudeSquared() <= SIGN_OVER_BODY * SIGN_OVER_BODY;
		});
	}

	BallLook LookIntoBall(
		const scene::WormholeState &pair,
		size_t mouth,
		const wormhole::LensTable &table,
		const core::Vector3 &eye,
		float pixelsPerRadian
	) {
		BallLook look;
		look.Table = &table;
		look.SideB = mouth == 1;
		look.Pixels = pixelsPerRadian;
		const wormhole::WormholeShape shape = LibraryShape(pair);
		const glm::dmat4 toChart(
			WorldToChart(look.SideB ? pair.FrameB : pair.FrameA, look.SideB, shape.Kind)
		);
		look.FarToChart =
			glm::dmat4(WorldToChart(look.SideB ? pair.FrameA : pair.FrameB, !look.SideB, shape.Kind));
		look.ChartToWorld = glm::transpose(glm::dmat3(toChart));
		const core::Vector3 &centre = (look.SideB ? pair.FrameB : pair.FrameA).Position;
		look.Centre = {centre.X, centre.Y, centre.Z};
		look.Eye = glm::dvec3(toChart * glm::dvec4(eye.X, eye.Y, eye.Z, 1.0));
		look.Away = glm::length(look.Eye);
		const wormhole::LensProfile &profile = table.Profile;
		look.Length = look.SideB ? profile.FlatLength : -profile.FlatLength;
		look.Radius = wormhole::ProfilePoint(profile, profile.FlatLength).X;
		if (const EyeOnProfile on = EyeProfile(
				profile, shape, look.SideB ? wormhole::MouthSide::B : wormhole::MouthSide::A, look.Eye
			);
			on.Inside) {
			look.Inside = true;
			look.Length = on.L;
			look.Radius = on.Radius;
			look.Slope = std::abs(double(on.Along));
		}
		look.Widest = wormhole::CriticalAngle(profile, look.Length);
		return look;
	}

	std::optional<BillboardImage>
	SignThroughBall(const BallLook &look, const core::Vector3 &sign, float reach) {
		const glm::dvec3 at = glm::dvec3(look.FarToChart * glm::dvec4(sign.X, sign.Y, sign.Z, 1.0));
		const double beyond = glm::length(at);
		if (look.Away < 1.0e-6 || beyond < 1.0e-6 || double(reach) * look.Widest * look.Pixels < beyond)
			return std::nullopt;
		const glm::dvec3 radial = look.Eye / look.Away;
		const glm::dvec3 across = at - radial * glm::dot(at, radial);
		const double sideways = glm::length(across);
		// How far round the mouth the sign is from the eye. All rays stay in the plane of the three.
		const double turn = std::atan2(sideways, glm::dot(at, radial));

		// What a ray does that starts at `angle` from straight through.
		struct Ray {
			// From the way to the mouth's middle, at the eye.
			double Aim = 0.0;
			// How far round it is where it is as far from the other mouth as the sign.
			double Turn = 0.0;
		};
		const auto follow = [&](double angle) {
			Ray ray;
			const double sine = std::sin(angle);
			double start = 0.0;
			if (look.Inside) {
				ray.Aim = std::atan2(sine * look.Slope, std::cos(angle));
			} else {
				ray.Aim = std::asin(std::min(look.Radius * sine / look.Away, 1.0));
				start = angle - ray.Aim;
			}
			const wormhole::LensSample left =
				wormhole::SampleLens(*look.Table, look.Length, look.SideB ? std::numbers::pi - angle : angle);
			// The last cell before the widest angle may take the side of the rays that turn back.
			if (left.Side * (look.SideB ? -1.0 : 1.0) <= 0.0) {
				ray.Turn = std::numeric_limits<double>::infinity();
				return ray;
			}
			const double momentum = look.Away * std::sin(ray.Aim);
			ray.Turn = start + left.DirectionAngle - std::asin(std::min(momentum / beyond, 1.0));
			return ray;
		};
		const auto angleOf = [&](double wanted) -> std::optional<double> {
			double low = 0.0, high = look.Widest;
			double lowGap = -wanted, highGap = follow(high).Turn - wanted;
			// By halves while there is no number at the far end, then by regula falsi (Illinois).
			int kept = 0;
			for (int step = 0; step < 40 && high - low > 1.0e-7; ++step) {
				const bool known = std::isfinite(highGap);
				if (known && highGap < 0.0) return std::nullopt;
				const double middle =
					known ? low - lowGap * (high - low) / (highGap - lowGap) : 0.5 * (low + high);
				const double gap = follow(middle).Turn - wanted;
				if (std::abs(gap) < 1.0e-7) return middle;
				if (gap < 0.0) {
					low = middle;
					lowGap = gap;
					if (kept < 0) highGap *= 0.5;
					kept = -1;
				} else {
					high = middle;
					highGap = gap;
					if (kept > 0 && known) lowGap *= 0.5;
					kept = 1;
				}
			}
			return 0.5 * (low + high);
		};
		const std::optional<double> angle = angleOf(turn);
		if (!angle) return std::nullopt;
		const double aim = follow(*angle).Aim;
		const double distance = look.Away + beyond;
		// The lens draws a thing narrower along the way to the rim and wider along it. The sign takes
		// the smaller of the two, so that it is never larger than the body it is over. The first is
		// measured over several cells of the table, whose slope has steps.
		constexpr double APART = 0.12;
		const std::optional<double> inner = angleOf(std::max(turn - APART, 0.0));
		const std::optional<double> outer = angleOf(turn + APART);
		if (!inner || !outer) return std::nullopt;
		const double turned = turn + APART - std::max(turn - APART, 0.0);
		const double along = (follow(*outer).Aim - follow(*inner).Aim) / turned;
		const double round = turn > 1.0e-3 ? std::sin(aim) / std::max(std::sin(turn), 1.0e-6) : along;
		const double scale = std::min(along, round) * distance / beyond;
		if (!(scale > 0.0)) return std::nullopt;

		const glm::dvec3 side = sideways > 1.0e-9 ? across / sideways : glm::dvec3(0.0);
		const glm::dvec3 way =
			look.ChartToWorld * (radial * -std::cos(aim) + side * std::sin(aim)) * distance;
		const glm::dvec3 shown = look.Centre + look.ChartToWorld * look.Eye + way;
		return BillboardImage{
			{float(shown.x), float(shown.y), float(shown.z)}, float(scale), float(1.0 / (1.0 + beyond))
		};
	}

	size_t KeepTrailingLimbs(
		std::span<const scene::DrawInstance> instances,
		std::span<const uint32_t> order,
		const glm::vec4 &plane,
		std::vector<uint8_t> &marked
	) {
		// How far past the plane a row's centre is, and its box's reach along the
		// plane's normal. A sphere would call a limb a whole height away trailing,
		// and it would then be drawn over the glass in front of it.
		const auto placed = [&](const scene::DrawInstance &row) {
			const glm::vec3 centre{row.Frame.Position.X, row.Frame.Position.Y, row.Frame.Position.Z};
			const glm::vec3 half{row.HalfExtent.X, row.HalfExtent.Y, row.HalfExtent.Z};
			const glm::vec3 across = glm::transpose(glm::mat3_cast(row.Frame.Rotation())) * glm::vec3(plane);
			return std::pair{glm::dot(glm::vec3(plane), centre) + plane.w, glm::dot(glm::abs(across), half)};
		};
		const auto rowAt = [&](size_t slot) -> const scene::DrawInstance * {
			if (marked[slot] == 0 || slot >= order.size() || order[slot] >= instances.size()) return nullptr;
			return &instances[order[slot]];
		};
		std::vector<uint64_t> crossing;
		for (size_t slot = 0; slot < marked.size(); ++slot) {
			const scene::DrawInstance *row = rowAt(slot);
			if (!row || row->Rig == 0) continue;
			const auto [past, reach] = placed(*row);
			if (past + reach > 0.0f) crossing.push_back(row->Rig);
		}
		size_t kept = 0;
		for (size_t slot = 0; slot < marked.size(); ++slot) {
			const scene::DrawInstance *row = rowAt(slot);
			bool trails = false;
			if (row && row->Rig != 0) {
				const auto [past, reach] = placed(*row);
				trails = past - reach < 0.0f &&
						 std::find(crossing.begin(), crossing.end(), row->Rig) != crossing.end();
			}
			marked[slot] = trails ? 1 : 0;
			kept += trails ? 1 : 0;
		}
		return kept;
	}
}
