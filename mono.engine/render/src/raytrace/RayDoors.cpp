#include "raytrace/RayDoors.hpp"

#include "RendererState.hpp"
#include "RendererTestHooks.hpp"
#include "portal/WormholeLens.hpp"
#include "raytrace/RayScene.hpp"
#include "raytrace/TraceInputs.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/graph/Frustum.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/wormhole/LensTable.hpp>
#include <engine/wormhole/Traverse.hpp>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/matrix.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <numbers>
#include <utility>

namespace engine::render {
	namespace {
		// Lengths past which a mouth is taken for a broken number.
		constexpr float FARTHEST_DOOR = 1e7f;
		// The widest angle `Angles` has room for, `MOST_BEND` in path-doors.glsl. A ray that
		// turns more than this has circled the throat four times, within a hair of the one that
		// never comes out.
		constexpr double MOST_BEND = 8.0 * std::numbers::pi;
		// Bends kept beside those of the pairs in use.
		constexpr size_t MOST_BENDS = 16;

		bool Sound(const core::Vector3 &value) {
			return std::abs(value.X) < FARTHEST_DOOR && std::abs(value.Y) < FARTHEST_DOOR &&
				   std::abs(value.Z) < FARTHEST_DOOR;
		}
		bool Sound(const core::CFrame &frame) {
			const glm::quat turn = frame.Rotation();
			return Sound(frame.Position) && std::abs(glm::dot(turn, turn) - 1.0f) < 1e-2f;
		}

		RayDoorKind KindOf(const wormhole::WormholeShape &shape) {
			if (shape.Kind == wormhole::ShapeKind::Sphere) return RayDoorKind::Sphere;
			if (!wormhole::IsThinShape(shape)) return RayDoorKind::None;
			return shape.Kind == wormhole::ShapeKind::Disc	? RayDoorKind::Disc
				   : shape.Kind == wormhole::ShapeKind::Box ? RayDoorKind::Box
															: RayDoorKind::Prism;
		}

		// How large the nearer mouth of a pair looks from `eye`.
		float LooksFrom(const scene::WormholeState &pair, const glm::vec3 &eye) {
			const auto radius = float(wormhole::BoundingRadius(LibraryShape(pair)));
			float looks = 0.0f;
			for (const core::Vector3 &at : {pair.FrameA.Position, pair.FrameB.Position})
				looks = std::max(looks, radius / std::max(glm::distance(eye, {at.X, at.Y, at.Z}), radius));
			return looks;
		}

		void Rows(const glm::mat4 &matrix, std::array<glm::vec4, 3> &rows) {
			const glm::mat4 turned = glm::transpose(matrix);
			for (int row = 0; row < 3; ++row)
				rows[size_t(row)] = turned[row];
		}

		RayBend Bake(const wormhole::WormholeShape &shape, double lensRadius) {
			ENGINE_PROFILE_CAT("ray bend", core::ProfileCategory::Portals);
			ENGINE_DELTA("render.raytrace.doors.bend");
			RayBend bend;
			bend.Shape = shape;
			bend.LensRadius = lensRadius;
			const auto profile = wormhole::BakeLensProfile(shape, lensRadius);
			if (!profile) return bend;
			const double rim = wormhole::ProfilePoint(*profile, profile->FlatLength).X;
			const double circles = std::asin(std::clamp(profile->WaistRadius / rim, 0.0, 1.0));
			constexpr double QUARTER = std::numbers::pi / 2.0;
			constexpr size_t LAST = RAY_BEND_SAMPLES - 1;
			for (size_t half = 0; half < 2; ++half) {
				double angle = 0.0;
				for (size_t sample = 0; sample <= LAST; ++sample) {
					// Closer together towards the ray that circles, where the most happens. The
					// last stands a little before it.
					const double left = 1.0 - double(std::min(double(sample), double(LAST) - 0.02)) / LAST;
					const double part = 1.0 - left * left;
					const wormhole::LensSample found = wormhole::TraceLens(
						*profile,
						lensRadius,
						-profile->FlatLength,
						half == 0 ? circles * part : QUARTER - (QUARTER - circles) * part
					);
					// One that is lost, or that went the other way, does as its neighbour did.
					if (found.Side == (half == 0 ? 1.0 : -1.0)) angle = found.DirectionAngle;
					const auto packed =
						uint32_t(std::lround(std::clamp(angle / MOST_BEND, 0.0, 1.0) * 65535.0));
					const size_t at = half * RAY_BEND_SAMPLES + sample;
					bend.Angles[at / 2] |= packed << (at % 2 * 16);
				}
			}
			bend.FlatRadius = float(rim);
			bend.WaistRadius = float(profile->WaistRadius);
			return bend;
		}
	}

	const RayBend &RayBends::Of(const wormhole::WormholeShape &shape, double lensRadius) {
		++Uses;
		for (RayBend &bend : Held)
			if (bend.LensRadius == lensRadius && bend.Shape.Size.X == shape.Size.X &&
				bend.Shape.Depth == shape.Depth && bend.Shape.Squash == shape.Squash &&
				bend.Shape.Softness == shape.Softness) {
				bend.LastUsed = Uses;
				return bend;
			}
		auto place = Held.end();
		if (Held.size() >= MOST_BENDS) place = std::ranges::min_element(Held, {}, &RayBend::LastUsed);
		if (place == Held.end()) place = Held.emplace(Held.end());
		*place = Bake(shape, lensRadius);
		place->LastUsed = Uses;
		return *place;
	}

	namespace {
		// The picture of the world behind the mouth `at` of `doors`, or null.
		const DoorwayPicture *PictureOf(const View &view, const RayDoors &doors, size_t at) {
			if (!(doors.Mouths[at].Shape.x < 0.0f)) return nullptr;
			uint32_t pairs = doors.Counts.w >> (at / 2 * 8) & 255u;
			const scene::WormholeState &pair = view.Lighting.Wormholes[pairs];
			const uint64_t mouth = at % 2 == 0 ? pair.EntityA : pair.EntityB;
			for (const DoorwayPicture &picture : view.DoorwayPictures)
				if (picture.Mouth == mouth) return &picture;
			return nullptr;
		}
	}

	bool RaysGoThrough(const scene::WormholeState &pair) {
		return KindOf(LibraryShape(pair)) != RayDoorKind::None && Sound(pair.FrameA) && Sound(pair.FrameB) &&
			   Sound(pair.Size) && std::isfinite(pair.Depth) && std::isfinite(pair.Squash) &&
			   std::isfinite(pair.Softness) && std::isfinite(pair.LensRadius);
	}

	RayDoors
	PackRayDoors(std::span<const scene::WormholeState> pairs, const glm::vec3 &eye, RayBends &bends) {
		std::vector<std::pair<float, size_t>> seen;
		for (size_t index = 0; index < pairs.size(); ++index)
			if (RaysGoThrough(pairs[index])) seen.emplace_back(LooksFrom(pairs[index], eye), index);
		std::ranges::sort(seen, [](const auto &a, const auto &b) {
			return a.first != b.first ? a.first > b.first : a.second < b.second;
		});

		RayDoors doors;
		size_t held = 0;
		for (const auto &[looks, index] : seen) {
			if (held == MOST_RAY_PAIRS) break;
			const scene::WormholeState &pair = pairs[index];
			const wormhole::WormholeShape shape = LibraryShape(pair);
			const RayDoorKind kind = KindOf(shape);
			glm::vec4 row(float(kind), float(shape.Size.X), float(shape.Size.Y), 0.0f);
			if (kind == RayDoorKind::Sphere) {
				const RayBend &bend = bends.Of(shape, EffectiveLensRadius(pair, shape));
				if (bend.FlatRadius <= 0.0f) continue;
				row = {float(kind), bend.FlatRadius, bend.WaistRadius, float(shape.Size.X)};
				doors.Bends[held] = bend.Angles;
			}
			for (size_t side = 0; side < 2; ++side) {
				RayDoor &mouth = doors.Mouths[2 * held + side];
				const glm::mat4 toWorld = (side == 0 ? pair.FrameA : pair.FrameB).ToMatrix();
				Rows(glm::inverse(toWorld), mouth.In);
				Rows(toWorld, mouth.Out);
				mouth.Shape = row;
				if (pair.RemoteSide == 1 - side) mouth.Shape.x = -row.x;
			}
			doors.Counts.y |= 1u << index;
			doors.Counts.w |= uint32_t(index) << (held * 8);
			++held;
		}
		doors.Counts.x = uint32_t(2 * held);
		return doors;
	}

	RayDoors RayDoorsOf(RendererAccess::Impl &state, const View &view) {
		const size_t count = std::min(view.Lighting.WormholeCount, view.Lighting.Wormholes.size());
		if (count == 0 || test_support::RayDoorsOff.Armed()) return {};
		const core::Vector3 eye = view.SeenFrom().Position;
		RayDoors doors = PackRayDoors(
			std::span(view.Lighting.Wormholes).first(count), {eye.X, eye.Y, eye.Z}, RaysOf(state).Bends
		);
		for (size_t at = 0; at < doors.Counts.x && doors.Counts.z == 0; ++at) {
			// A ball bends what it shows, which no picture laid on it does.
			if (doors.Mouths[at].Shape.x == -float(RayDoorKind::Sphere)) continue;
			const DoorwayPicture *picture = PictureOf(view, doors, at);
			if (picture == nullptr || state.DoorwayTexture(picture->Image) == nullptr) continue;
			doors.Counts.z = uint32_t(at + 1);
			doors.PictureFromWorld = picture->FromWorld;
		}
		return doors;
	}

	SDL_GPUTexture *
	RayDoorPicture(const RendererAccess::Impl &state, const View &view, const RayDoors &doors) {
		if (doors.Counts.z == 0) return state.FallbackTexture;
		const DoorwayPicture *picture = PictureOf(view, doors, doors.Counts.z - 1);
		SDL_GPUTexture *shown = picture != nullptr ? state.DoorwayTexture(picture->Image) : nullptr;
		return shown != nullptr ? shown : state.FallbackTexture;
	}

	bool DoorwayInView(const scene::WorldLighting &lighting, const graph::Frustum &shown) {
		const size_t count = std::min(lighting.WormholeCount, lighting.Wormholes.size());
		return std::ranges::any_of(
			std::span(lighting.Wormholes).first(count), [&](const scene::WormholeState &pair) {
				if (!IsFlatDoorway(pair) || !RaysGoThrough(pair)) return false;
				const float radius = float(wormhole::BoundingRadius(LibraryShape(pair)));
				return shown.Intersects(pair.FrameA.Position, radius) ||
					   shown.Intersects(pair.FrameB.Position, radius);
			}
		);
	}

	uint64_t RayDoorKey(const RayDoors &doors) {
		uint64_t key = MixTrace(MixTrace(0, uint64_t(doors.Counts.x)), uint64_t(doors.Counts.z));
		for (size_t index = 0; index < doors.Counts.x; ++index) {
			const RayDoor &mouth = doors.Mouths[index];
			for (const glm::vec4 &row : mouth.In)
				key = MixTrace(key, row);
			key = MixTrace(key, mouth.Shape);
			for (const uint32_t angles : doors.Bends[index / 2])
				key = MixTrace(key, uint64_t(angles));
		}
		return key;
	}
}
