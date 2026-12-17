#pragma once

// Geodesic march on the wormhole surface: the CPU reference for light and riders.
//
// One step moves a fixed chord length along the surface. The chord starts along
// the velocity and is rotated toward the surface normal until its end is on the
// surface (a 1D root find, so "project back onto the surface"); the new velocity
// is the chord projected onto the tangent space there, renormalised. Speed is 1
// by construction and the chord length is exactly the step, so path length is
// the sum of steps.
//
// That step is exactly time-reversible: stepping back from the end with the
// negated velocity and the same length lands on the start. With FixedStep set,
// a whole march is reversible up to root-finding rounding, which is what the
// A to B to A test checks. The adaptive step depends on where it starts, so an
// adaptive march is only reversible to its discretisation error.
//
// @tier L2 · shared

#include <engine/wormhole/Shape.hpp>

#include <optional>
#include <vector>

namespace engine::wormhole {

	// A point on the surface and a unit tangent direction there.
	struct SurfaceState {
		Double4 Position;
		Double4 Direction;
	};

	// A 3D ray in one flat world, in mouth-local coordinates.
	struct WormholeRay {
		MouthSide Side = MouthSide::A;
		Double3 Origin;
		Double3 Direction;
	};

	// How a march picks its steps and when it gives up.
	struct MarchSettings {
		// A march that has not left the lens after this many steps is lost.
		int MaximumSteps = 96;
		// Adaptive step in the throat and rim blend, as a fraction of the distance
		// to the nearer rim. Flat sheets step straight to the blend edge instead.
		double StepScale = 0.5;
		// Adaptive step bounds, in mouth-local units.
		double MinimumStep = 0.01;
		double MaximumStep = 0.5;
		// Above zero: every step is this long, and the march is reversible.
		double FixedStep = 0.0;
		// Keep every state in MarchExit::Trace.
		bool RecordTrace = false;
	};

	// `RenderSettings`' step cap: the base up to a throat a quarter of the
	// bounding radius long, more for a longer one, and never past the maximum,
	// which bounds what one pixel can cost the GPU.
	inline constexpr int RENDER_BASE_STEPS = 96;
	inline constexpr int RENDER_MAXIMUM_STEPS = 512;

	// Render parity: the step cap and step bounds the lens shader will use.
	MarchSettings RenderSettings(const WormholeShape &shape);
	// The reference: about ten times finer than RenderSettings. The cap is three
	// times the longest march measured that leaves; past it a ray orbits the throat.
	MarchSettings ReferenceSettings(const WormholeShape &shape);
	// Riders: steps five times finer than RenderSettings in the throat (a rider is
	// one point, not a pixel), capped at 4096 substeps per AdvanceRider call.
	MarchSettings RiderSettings(const WormholeShape &shape);
	// Fixed steps of the given length, for reversal checks and profile bakes.
	MarchSettings FixedStepSettings(double step, int maximumSteps);

	// Where a ray left the lens.
	struct MarchExit {
		// The step cap ran out or a step failed (an orbit, or a degenerate start).
		bool Lost = false;
		MouthSide Side = MouthSide::A;
		Double3 Position;
		Double3 Direction;
		// Surface distance travelled from the ray origin, including any straight
		// run up to the lens bounds.
		double PathLength = 0.0;
		int Steps = 0;
		// Every state after each step, when MarchSettings::RecordTrace is set.
		std::vector<SurfaceState> Trace;
	};

	// Places a 3D point and direction from one side onto the surface: starts at
	// w = -h (A) or +h (B), settles onto the surface along the normal, and
	// projects the direction onto the tangent space. Empty when the direction is
	// normal to the surface there.
	std::optional<SurfaceState>
	PlaceOnSide(const WormholeShape &shape, MouthSide side, Double3 position, Double3 direction);
	// Settles any 4D point onto the surface and its direction onto the tangent space.
	std::optional<SurfaceState> Settle(const WormholeShape &shape, Double4 position, Double4 direction);

	// The adaptive step length at a state.
	double StepLength(const WormholeShape &shape, const SurfaceState &state, const MarchSettings &settings);
	// One chord step of the given length. Empty when no surface point is found
	// within a quarter turn of the velocity (the step is too long for the bend).
	std::optional<SurfaceState> Step(const WormholeShape &shape, const SurfaceState &state, double length);

	// Whether a state is on a flat sheet outside the lens, moving away from the mouth.
	bool HasLeftLens(const WormholeShape &shape, double lensRadius, const SurfaceState &state);

	// Marches a 3D ray. A ray whose line misses the lens sphere exits unchanged
	// after zero steps. A ray starting outside runs straight to the lens first;
	// with FixedStep it stops a whole number of steps short, so reversal lines up.
	MarchExit March(
		const WormholeShape &shape, double lensRadius, const WormholeRay &ray, const MarchSettings &settings
	);
	// Marches from a state already on the surface, such as an eye in the throat.
	MarchExit MarchFrom(
		const WormholeShape &shape,
		double lensRadius,
		const SurfaceState &start,
		const MarchSettings &settings
	);

}
