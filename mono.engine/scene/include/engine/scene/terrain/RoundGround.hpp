#pragma once

// The round bodies of a world as its ground is measured from them.
//
// The distance at a place is the least over all bodies of
// `length(place - middle) - radius - height(way)`, in doubles. There are no faces in it, so
// there is no seam, and a place under a body is measured like one on top of it.
//
// A height costs up to a microsecond, so whoever walks a grid asks `RoughAt` for blocks
// of corners first and for a corner itself only where the ground is near.
//
// @tier L7 · shared

#include <engine/core/types/Vector3.hpp>
#include <engine/scene/planets/PlanetGround.hpp>
#include <engine/scene/planets/Planets.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace engine::scene {
	// The ground of all round bodies of a world at one moment, which never changes once made.
	class RoundGround {
	  public:
		// One body: where it is, its size and its land.
		struct Body {
			PlanetPlace Middle{};
			double Radius = 0.0;
			// Metres from the middle that no ground is under or over.
			//@{
			double Inner = 0.0;
			double Outer = 0.0;
			//@}
			std::shared_ptr<const PlanetGround> Land;
		};

		// The part of a line that ground may be on, in metres from its start.
		struct Stretch {
			double From = 0.0, To = 0.0;
		};

		// @param lands The land of each body, in the order of `planets`.
		static std::shared_ptr<const RoundGround>
		Make(const PlanetSet &planets, std::span<const std::shared_ptr<const PlanetGround>> lands);

		// Metres from the ground, negative inside it.
		//
		// @param place From the world's zero.
		// @threadsafe
		double DistanceAt(const PlanetPlace &place) const;

		// The same where the ground may be within `slack` metres. Further off it may be any
		// number that is as far on the right side, and costs no height. Off by a twentieth of `slack`
		// at most, which costs less than the last word where that is much.
		//
		// @threadsafe
		double RoughAt(const PlanetPlace &place, double slack) const;

		// The two above for many places, with the same bits and in less than half the time, best for
		// places that lie together.
		//
		// @param out As many as places.
		// @threadsafe
		//@{
		void DistancesAt(std::span<const PlanetPlace> places, std::span<double> out) const;
		void RoughsAt(std::span<const PlanetPlace> places, double slack, std::span<double> out) const;
		//@}

		// Whether the ground over or under a place is a shore that may stand as a cliff, so that
		// its height says little about the ground a step aside.
		//
		// @param away What `RoughAt` gave for the place.
		bool IsShore(const PlanetPlace &place, double away) const;

		// Whether a place is no more than `within` metres from the heights a body's ground lies
		// between. False is certain, and costs no height.
		bool MayPass(const PlanetPlace &place, double within) const;

		// The body whose zero height is nearest to a place.
		const Body &Nearest(const PlanetPlace &place) const;
		// The way out of that body, of length one.
		PlanetPlace UpAt(const PlanetPlace &place) const;
		// A place no ground is nearer than this to, in metres. Zero where some may be.
		double ClearanceAt(const PlanetPlace &place) const;

		// Adds the parts of a line that lie between the lowest and the highest ground of a body,
		// in no order.
		//
		// @param way Of length one.
		void
		Cross(const PlanetPlace &from, const PlanetPlace &way, double reach, std::vector<Stretch> &out) const;

		std::span<const Body> Bodies() const {
			return Held;
		}
		// Of all the numbers. Never zero.
		uint64_t Signature() const {
			return Key;
		}

	  private:
		// `RoughsAt`, or `DistancesAt` without a slack.
		void
		Read(std::span<const PlanetPlace> places, std::optional<double> slack, std::span<double> out) const;

		std::vector<Body> Held;
		uint64_t Key = 1;
	};
}
