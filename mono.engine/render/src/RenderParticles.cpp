// The particle pools and the ribbon stream.
//
// **Each world's pool lives on the device and is stepped there.** `particle-step.comp`
// writes the instance stream into the same command buffer the scene later draws
// from. Queue order is the dependency, so particle uploads, simulation and
// presentation need one host submission rather than a device stall between two.

#include "DisplayColour.hpp"
#include "FogRange.hpp"
#include "RenderTypes.hpp"
#include "RendererState.hpp"
#include "RendererTestHooks.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "diagnostics/VulkanTimestamps.hpp"
#include "pipeline/RenderCounters.hpp"
#include "presentation/ParticleWork.hpp"
#include "weather/GpuParticleFieldUniforms.hpp"
#include "weather/PrecipitationGpu.hpp"
#include "weather/RainGpu.hpp"
#include "weather/WeatherVortexGpu.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/effects/Particles.hpp>
#include <engine/graph/Cull.hpp>
#include <engine/graph/Frustum.hpp>
#include <engine/parallel/Jobs.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/geometric.hpp>
#include <glm/mat4x4.hpp>
#include <glm/packing.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <compare>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace engine::render {
	namespace {
		uint32_t GpuParticleFieldDrawBudget(uint32_t activeCount) {
			if (activeCount <= 1'000'000) return 18'000;
			if (activeCount <= 2'000'000) return 36'000;
			if (activeCount <= 5'000'000) return 64'000;
			if (activeCount <= 10'000'000) return 96'000;
			if (activeCount <= 15'000'000) return 128'000;
			return 160'000;
		}
		core::AABB Around(const core::AABB &one, const core::AABB &other) {
			return {one.Minimum.Min(other.Minimum), one.Maximum.Max(other.Maximum)};
		}

		bool Finite(const core::Vector3 &value) {
			return std::isfinite(value.X) && std::isfinite(value.Y) && std::isfinite(value.Z);
		}
	}

	bool ParticleDrawPlanStamp::Reusable(
		const glm::mat4 &viewProjection,
		uint64_t layoutRevision,
		uint64_t residentRevision,
		double simulatedSeconds
	) const {
		return Valid && LayoutRevision == layoutRevision && ResidentRevision == residentRevision &&
			   simulatedSeconds < RebuildAfter &&
			   std::memcmp(&ViewProjection, &viewProjection, sizeof(viewProjection)) == 0;
	}

	ParticleDrawBounds BoundsForParticleDraw(
		const effects::EmitterBlock &block,
		const effects::EmitterSpawnState &spawn,
		const ParticleSizes &sizes,
		float zOffset
	) {
		const float lifetime = std::max({0.0001f, spawn.Lifetime.Minimum, spawn.Lifetime.Maximum});
		const float initialSpeed = std::max(std::abs(spawn.Speed.Minimum), std::abs(spawn.Speed.Maximum)) +
								   spawn.Inherited.Magnitude();
		const scene::VectorFieldSample &field = block.ForceField;
		const float fieldForce =
			field.Source != ecs::NULL_ENTITY
				? field.Vector.Magnitude() + std::abs(field.Radial) + std::abs(field.Tangential)
				: 0.0f;
		const float proceduralForce = std::abs(block.RadialAcceleration) +
									  std::abs(block.TangentialAcceleration) + std::abs(block.NoiseStrength) +
									  fieldForce;

		if (!Finite(block.Frame.Position) || !Finite(block.Acceleration) || !Finite(spawn.Half) ||
			!Finite(spawn.Inherited) || !std::isfinite(lifetime) || !std::isfinite(initialSpeed) ||
			!std::isfinite(proceduralForce) || !std::isfinite(block.Drag) || block.Drag < 0.0f ||
			!std::isfinite(block.MaxSpeed) || !std::isfinite(zOffset)) {
			return {};
		}

		const float lifetimeSquared = lifetime * lifetime;
		const float symmetricTravel = block.MaxSpeed > 0.0f
										  ? block.MaxSpeed * lifetime
										  : initialSpeed * lifetime + proceduralForce * lifetimeSquared;
		const float symmetric = spawn.Half.Magnitude() + symmetricTravel + sizes.Reach + std::abs(zOffset);
		if (!std::isfinite(symmetric)) {
			return {};
		}

		const core::Vector3 base{symmetric, symmetric, symmetric};
		const core::Vector3 accelerationReach =
			block.MaxSpeed > 0.0f ? core::Vector3::Zero : block.Acceleration * lifetimeSquared;
		return {
			core::AABB{
				block.Frame.Position - base + accelerationReach.Min(core::Vector3::Zero),
				block.Frame.Position + base + accelerationReach.Max(core::Vector3::Zero),
			},
			true,
			block.MaxSpeed > 0.0f
				? block.MaxSpeed
				: initialSpeed + (proceduralForce + block.Acceleration.Magnitude()) * lifetime,
			{
				block.Acceleration,
				proceduralForce,
				block.MaxSpeed,
				sizes.Reach + std::abs(zOffset),
				block.Locked,
			},
			block.Locked ? accelerationReach.Magnitude() : 0.0f,
		};
	}

	void ParticlePlace::Join(const ParticlePlace &other, bool first, double simulatedSeconds) {
		// One that rests has forgotten its old places, which its own `Held` may still have.
		const bool rests = simulatedSeconds >= other.CullableAfter;
		const core::AABB &held = rests ? other.Bounds : other.Held;
		const double heldAfter = rests ? 0.0 : other.HeldAfter;
		Bounds = first ? other.Bounds : Around(Bounds, other.Bounds);
		Held = first ? held : Around(Held, held);
		Cullable = (first || Cullable) && other.Cullable;
		CullableAfter = std::max(first ? 0.0 : CullableAfter, other.CullableAfter);
		HeldAfter = std::max(first ? 0.0 : HeldAfter, heldAfter);
	}

	void ParticleCullRecord::Observe(
		const ParticleDrawBounds &candidate,
		uint32_t generation,
		uint32_t revision,
		uint32_t curveRevision,
		float maximumLifetime,
		double simulatedSeconds
	) {
		const bool recycled = Generation != generation;
		const bool changed = Revision != revision || CurveRevision != curveRevision;
		const bool same = Cullable && candidate.Cullable && Obeyed == candidate.Obeyed;
		const bool rested = simulatedSeconds >= CullableAfter;
		const core::AABB old = Bounds;
		// Living particles keep the time they were given at birth.
		const float longest = std::max({Lifetime, maximumLifetime, 0.0f});
		Bounds = candidate.Bounds;
		Cullable = candidate.Cullable;
		Speed = candidate.Speed;
		Lifetime = maximumLifetime;
		Obeyed = candidate.Obeyed;
		Generation = generation;
		Revision = revision;
		CurveRevision = curveRevision;

		if (recycled) {
			CullableAfter = simulatedSeconds;
			HeldAfter = std::numeric_limits<double>::infinity();
			return;
		}
		if (changed) CullableAfter = std::max(CullableAfter, simulatedSeconds + double{longest});
		if (!changed && same) return;

		const core::Vector3 aside{candidate.Turned, candidate.Turned, candidate.Turned};
		const core::AABB here{Bounds.Minimum - aside, Bounds.Maximum + aside};
		if (!same || rested) {
			// Those born under other rules can be anywhere until the last of them is gone.
			HeldAfter = same ? simulatedSeconds : CullableAfter;
			Before = same ? old : here;
			Since = here;
			TurnAt = CullableAfter;
		} else if (simulatedSeconds >= TurnAt) {
			Before = Since;
			Since = here;
			TurnAt = CullableAfter;
		} else {
			Since = Around(Since, here);
		}
		Held = Around(Before, Since);
	}

	void ParticleCullRecord::Follow(
		const ParticleCullRecord &source,
		const effects::EmitterBlock &block,
		const effects::EmitterSpawnState &spawn
	) {
		// They are born anywhere the source's can be. The box about their own emitter says how
		// far from there they get, and they take some of the speed along.
		const ParticleDrawBounds own = BoundsForParticleDraw(block, spawn, Sizes);
		const float life = std::max(spawn.Lifetime.Minimum, spawn.Lifetime.Maximum);
		const float taken = std::abs(spawn.VelocityInheritance) * source.Speed * std::max(life, 0.0f);
		const core::Vector3 beyond{taken, taken, taken};
		Bounds.Minimum = source.Bounds.Minimum + (own.Bounds.Minimum - block.Frame.Position) - beyond;
		Bounds.Maximum = source.Bounds.Maximum + (own.Bounds.Maximum - block.Frame.Position) + beyond;
		Cullable = own.Cullable && source.Cullable;
		CullableAfter = std::max(CullableAfter, source.CullableAfter + double{std::max(life, 0.0f)});
		// Not kept for the places the source has left.
		HeldAfter = std::numeric_limits<double>::infinity();
	}

	bool ParticleDrawVisible(const core::AABB *bounds, const graph::Frustum &frustum) {
		return bounds == nullptr || frustum.Intersects(*bounds);
	}

	ParticleReach ParticleReach::Of(const core::AABB &bounds, const core::Vector3 &eye) {
		const core::Vector3 below = bounds.Minimum - eye;
		const core::Vector3 above = eye - bounds.Maximum;
		return {below.Max(above).Max(core::Vector3::Zero).Magnitude(), below.Min(above).Magnitude()};
	}

	void ParticleDrawOrder::Settle() {
		const uint32_t count = static_cast<uint32_t>(Reaches.size());
		Draws.clear();
		float nearest = std::numeric_limits<float>::infinity();
		float farthest = -std::numeric_limits<float>::infinity();
		for (const ParticleReach &reach : Reaches) {
			nearest = std::min(nearest, reach.Farthest);
			farthest = std::max(farthest, reach.Nearest);
		}
		if (farthest <= nearest) {
			for (uint32_t draw = 0; draw < count; draw++)
				Draws.push_back(draw);
			return;
		}

		// Each waits for all that lie wholly beyond it, and they for those beyond them. None
		// waits for itself that way, since each step goes farther out.
		Drawn.assign(count, 0);
		for (uint32_t first = 0; first < count; first++) {
			if (Drawn[first]) continue;
			Waiting.push_back(first);
			while (!Waiting.empty()) {
				const uint32_t draw = Waiting.back();
				uint32_t beyond = first;
				// Asked this way round, a reach that is no number is beyond nothing.
				while (beyond < count &&
					   (Drawn[beyond] || !(Reaches[beyond].Nearest > Reaches[draw].Farthest)))
					beyond++;
				if (beyond < count) {
					Waiting.push_back(beyond);
					continue;
				}
				Draws.push_back(draw);
				Drawn[draw] = 1;
				Waiting.pop_back();
			}
		}
	}

	namespace {
		// --- the device layouts -----------------------------------------------
		//
		// **These numbers are also written in `particle-step.comp` and
		// `particle-scatter.comp`, and a disagreement between the two is a scene of
		// garbage rather than a compile error.** `vec3` takes sixteen-byte
		// alignment in std430 and none of these structs is laid out that way, so
		// both sides index a flat `uint` array by hand - the same arrangement
		// `occlusion-args.comp` has for its five-word draw command. The
		// `static_assert`s below are what makes a change to the C++ side fail to
		// build instead of failing to look right.
		constexpr uint32_t PARTICLE_STATE_WORDS = 16;
		constexpr uint32_t PARTICLE_STATE_POSITION_WORD = 10;
		constexpr uint32_t PARTICLE_EMITTER_WORDS = 7;

		// The block's parameters, in a table indexed by block. Forces and spawn
		// configuration live here without widening a particle row.
		constexpr uint32_t PARTICLE_PARAM_WORDS = 81;
		constexpr uint32_t PARTICLE_TIMELINE_MAX_WORDS = 16u * 1024u * 1024u / sizeof(uint32_t);
		constexpr uint32_t PARTICLE_PARAM_ROTATION = 0;
		constexpr uint32_t PARTICLE_PARAM_POSITION = 4;
		constexpr uint32_t PARTICLE_PARAM_ACCELERATION = 7;
		constexpr uint32_t PARTICLE_PARAM_DRAG = 10;
		constexpr uint32_t PARTICLE_PARAM_FIRST = 11;
		constexpr uint32_t PARTICLE_PARAM_CAPACITY = 12;
		constexpr uint32_t PARTICLE_PARAM_FLAGS = 13;
		constexpr uint32_t PARTICLE_PARAM_CELLS = 14;
		constexpr uint32_t PARTICLE_PARAM_PLAYBACK = 15;
		constexpr uint32_t PARTICLE_PARAM_RATE = 16;
		constexpr uint32_t PARTICLE_PARAM_GENERATION = 17;
		constexpr uint32_t PARTICLE_PARAM_MAX_SPEED = 18;
		constexpr uint32_t PARTICLE_PARAM_NOISE_STRENGTH = 19;
		constexpr uint32_t PARTICLE_PARAM_NOISE_FREQUENCY = 20;
		constexpr uint32_t PARTICLE_PARAM_NOISE_SCROLL = 21;
		constexpr uint32_t PARTICLE_PARAM_RADIAL = 22;
		constexpr uint32_t PARTICLE_PARAM_TANGENTIAL = 23;
		constexpr uint32_t PARTICLE_PARAM_OWNER = 24;
		constexpr uint32_t PARTICLE_PARAM_CONTINUOUS_RATE = 25;
		constexpr uint32_t PARTICLE_PARAM_REQUESTED = 26;
		constexpr uint32_t PARTICLE_PARAM_HALF = 27;
		constexpr uint32_t PARTICLE_PARAM_EMISSION = 30;
		constexpr uint32_t PARTICLE_PARAM_INHERITED = 33;
		constexpr uint32_t PARTICLE_PARAM_SPEED = 36;
		constexpr uint32_t PARTICLE_PARAM_LIFETIME = 38;
		constexpr uint32_t PARTICLE_PARAM_ROTATION_SPEED = 40;
		constexpr uint32_t PARTICLE_PARAM_ROTATION_RANGE = 42;
		constexpr uint32_t PARTICLE_PARAM_SPREAD = 44;
		constexpr uint32_t PARTICLE_PARAM_SHAPE_PARTIAL = 46;
		constexpr uint32_t PARTICLE_PARAM_SHAPE = 47;
		constexpr uint32_t PARTICLE_PARAM_SHAPE_STYLE = 48;
		constexpr uint32_t PARTICLE_PARAM_SHAPE_DIRECTION = 49;
		constexpr uint32_t PARTICLE_PARAM_FIELD_ROTATION = 50;
		constexpr uint32_t PARTICLE_PARAM_FIELD_POSITION = 54;
		constexpr uint32_t PARTICLE_PARAM_FIELD_VECTOR = 57;
		constexpr uint32_t PARTICLE_PARAM_FIELD_HALF = 60;
		constexpr uint32_t PARTICLE_PARAM_FIELD_AXIS = 63;
		constexpr uint32_t PARTICLE_PARAM_FIELD_RADIAL = 66;
		constexpr uint32_t PARTICLE_PARAM_FIELD_TANGENTIAL = 67;
		constexpr uint32_t PARTICLE_PARAM_FIELD_FALLOFF = 68;
		constexpr uint32_t PARTICLE_PARAM_FIELD_FLAGS = 69;
		constexpr uint32_t PARTICLE_PARAM_TIMELINE_OFFSET = 70;
		constexpr uint32_t PARTICLE_PARAM_TIMELINE_SCALE = 71;
		constexpr uint32_t PARTICLE_PARAM_NOISE_PHASE = 72;
		constexpr uint32_t PARTICLE_PARAM_EVEN = 75;
		constexpr uint32_t PARTICLE_PARAM_TRAIL_SOURCE = 76;
		constexpr uint32_t PARTICLE_PARAM_TRAIL_RATE = 77;
		constexpr uint32_t PARTICLE_PARAM_TRAIL_LANES = 78;
		constexpr uint32_t PARTICLE_PARAM_TRAIL_INHERITANCE = 79;
		constexpr uint32_t PARTICLE_PARAM_FLICKER = 80;

		// The curves, in a second table indexed by block. Words rather than floats
		// because the colour curve is packed RGB, the last is two halves, what the
		// colour is multiplied by and how far sizes differ, and the others are
		// floats; one table with one stride beats two of each.
		constexpr uint32_t PARTICLE_CURVE_WORDS = 80;
		constexpr uint32_t PARTICLE_CURVE_OF_SIZE = 0;
		constexpr uint32_t PARTICLE_CURVE_OF_ALPHA = 16;
		constexpr uint32_t PARTICLE_CURVE_OF_SQUASH = 32;
		constexpr uint32_t PARTICLE_CURVE_OF_COLOUR = 48;
		constexpr uint32_t PARTICLE_CURVE_OF_GLOW = 64;

		// One entry of the resident work list: which block owns a state row.
		//
		// **Eight bytes per slot when layout changes, then nothing on a steady
		// frame.** Half a million slots cost four megabytes on the rare rebuild.
		// In return, 102,400 six-slot emitters dispatch 9,600 full workgroups
		// instead of 102,400 groups with fifty-eight idle lanes each.
		//
		// Almost none of a record changes between frames. `EmitterBlock::Revision`
		// says when it has, `ParticlePool::ParamRevision` is what the device was
		// last told, and `particle-scatter.comp` sends the difference - nothing at
		// all for a static scene. The work table and its sort are retained until
		// ParticleLayoutRevision says membership or material state changed.
		constexpr uint32_t PARTICLE_WORK_WORDS = 2;
		static_assert(sizeof(ParticleWorkItem) == PARTICLE_WORK_WORDS * sizeof(uint32_t));

		// One burst that starts somewhere else, as `particle-emission.comp` reads it:
		// its block and generation, its first request and how many, its place, and the
		// velocity it adds.
		constexpr uint32_t PARTICLE_BIRTH_WORDS = 11;
		constexpr uint32_t PARTICLE_BIRTH_PLACED = 1u << 31;

		// How many block tables may be brought up to date in one frame.
		//
		// **A fixed budget rather than "however many changed", and the first
		// version without one was unusable.** The staging buffer is mapped with
		// cycling every frame, so its *size* is what a frame costs whether or not
		// anything is in it - and sizing it to the emitter count made it thirty-
		// four megabytes at a hundred thousand emitters, re-versioned sixty times
		// a second. That is the allocator, not the bus: 102,400 emitters ran at
		// **4 fps** and the process held hundreds of megabytes of transfer buffer
		// versions waiting on fences.
		//
		// Two thousand rows is half a megabyte, which is nothing to re-version.
		// In a settled scene almost nothing changes and the budget is never
		// reached. When a scene loads, a block whose turn has not come is left out of
		// the draw list until it has, so a hundred thousand emitters fade in over a
		// second rather than drawing from a table that does not describe them yet.
		// When thousands move in every frame they take turns, and those that wait are
		// drawn as they were.
		constexpr uint32_t PARTICLE_UPDATE_BUDGET = 2048;

		static_assert(
			offsetof(effects::ParticleState, Position) == PARTICLE_STATE_POSITION_WORD * sizeof(uint32_t),
			"particle-move.comp is told which word a position starts at"
		);
		static_assert(
			sizeof(effects::ParticleState) == PARTICLE_STATE_WORDS * sizeof(uint32_t),
			"the state's width is the shader's stride"
		);
		static_assert(effects::CURVE_SAMPLES == 16, "the curve table reserves sixteen words a curve");
		static_assert(
			PARTICLE_CURVE_OF_GLOW + effects::CURVE_SAMPLES <= PARTICLE_CURVE_WORDS,
			"the curves must fit inside one row of the table"
		);
		static_assert(
			PARTICLE_PARAM_FLICKER + 1 == PARTICLE_PARAM_WORDS,
			"the parameters must fit inside one row of the table"
		);

		// One float, into a word of a record.
		void PutFloat(uint32_t *words, uint32_t at, float value) {
			std::memcpy(words + at, &value, sizeof(float));
		}

		void PutVector(uint32_t *words, uint32_t at, const core::Vector3 &value) {
			PutFloat(words, at, value.X);
			PutFloat(words, at + 1, value.Y);
			PutFloat(words, at + 2, value.Z);
		}

		void PutRange(uint32_t *words, uint32_t at, const core::NumberRange &value) {
			PutFloat(words, at, value.Minimum);
			PutFloat(words, at + 1, value.Maximum);
		}

		// Fills one row of the parameter table.
		void WriteParticleParams(
			uint32_t *words,
			const effects::EmitterBlock &block,
			const effects::EmitterSpawnState &spawn,
			const effects::EmitterRuntime &runtime,
			uint32_t timelineOffset
		) {
			const glm::quat turn = block.Frame.Rotation();
			PutFloat(words, PARTICLE_PARAM_ROTATION, turn.x);
			PutFloat(words, PARTICLE_PARAM_ROTATION + 1, turn.y);
			PutFloat(words, PARTICLE_PARAM_ROTATION + 2, turn.z);
			PutFloat(words, PARTICLE_PARAM_ROTATION + 3, turn.w);
			PutVector(words, PARTICLE_PARAM_POSITION, block.Frame.Position);
			PutVector(words, PARTICLE_PARAM_ACCELERATION, block.Acceleration);
			PutFloat(words, PARTICLE_PARAM_DRAG, block.Drag);

			words[PARTICLE_PARAM_FIRST] = block.First;
			words[PARTICLE_PARAM_CAPACITY] = block.Capacity;
			words[PARTICLE_PARAM_GENERATION] = block.Generation;

			// **The random flipbook phase is decided at spawn and not here**, which
			// keeps a sixty-four-bit hash out of the step shader. Random playback
			// keeps its phase as a cell; the other modes use it as an initial offset.
			const uint32_t cells = std::min<uint32_t>(block.Frames, effects::FlipbookCells(block.Flipbook));
			const bool fixed = block.FlipbookPlayback == effects::FlipbookMode::Random;
			words[PARTICLE_PARAM_FLAGS] = (block.Locked ? 1u : 0u) | (fixed ? 2u : 0u) |
										  (block.FlipbookStartRandom ? 4u : 0u) |
										  (block.AlongVelocity ? 8u : 0u) | (block.Solid ? 16u : 0u) |
										  (block.Curves.Spread ? 32u : 0u) | (spawn.EvenTurned ? 64u : 0u);
			words[PARTICLE_PARAM_CELLS] = cells;
			words[PARTICLE_PARAM_PLAYBACK] = static_cast<uint32_t>(block.FlipbookPlayback);
			PutFloat(words, PARTICLE_PARAM_RATE, block.FlipbookRate);
			PutFloat(words, PARTICLE_PARAM_MAX_SPEED, block.MaxSpeed);
			PutFloat(words, PARTICLE_PARAM_NOISE_STRENGTH, block.NoiseStrength);
			PutFloat(words, PARTICLE_PARAM_NOISE_FREQUENCY, block.NoiseFrequency);
			PutFloat(words, PARTICLE_PARAM_NOISE_SCROLL, block.NoiseScrollSpeed);
			PutFloat(words, PARTICLE_PARAM_RADIAL, block.RadialAcceleration);
			PutFloat(words, PARTICLE_PARAM_TANGENTIAL, block.TangentialAcceleration);

			words[PARTICLE_PARAM_OWNER] = static_cast<uint32_t>(block.Owner.Id);
			PutFloat(words, PARTICLE_PARAM_CONTINUOUS_RATE, runtime.ContinuousRate);
			words[PARTICLE_PARAM_REQUESTED] = runtime.Requested;
			PutVector(words, PARTICLE_PARAM_HALF, spawn.Half);
			PutVector(words, PARTICLE_PARAM_EMISSION, spawn.Emission);
			PutVector(words, PARTICLE_PARAM_INHERITED, spawn.Inherited);
			PutRange(words, PARTICLE_PARAM_SPEED, spawn.Speed);
			PutRange(words, PARTICLE_PARAM_LIFETIME, spawn.Lifetime);
			PutRange(words, PARTICLE_PARAM_ROTATION_SPEED, spawn.RotationSpeed);
			PutRange(words, PARTICLE_PARAM_ROTATION_RANGE, spawn.Rotation);
			PutFloat(words, PARTICLE_PARAM_SPREAD, spawn.SpreadX);
			PutFloat(words, PARTICLE_PARAM_SPREAD + 1, spawn.SpreadY);
			PutFloat(words, PARTICLE_PARAM_SHAPE_PARTIAL, spawn.ShapePartial);
			words[PARTICLE_PARAM_SHAPE] = static_cast<uint32_t>(spawn.Shape);
			words[PARTICLE_PARAM_SHAPE_STYLE] = static_cast<uint32_t>(spawn.ShapeStyle);
			words[PARTICLE_PARAM_SHAPE_DIRECTION] = static_cast<uint32_t>(spawn.ShapeDirection);

			// The device owns live particles, so the retained field sample has to
			// cross with the block. Keeping this as block data preserves the CPU
			// path's hierarchy lookup once-per-refresh rule.
			const scene::VectorFieldSample &field = block.ForceField;
			const glm::quat fieldTurn = field.Frame.Rotation();
			PutFloat(words, PARTICLE_PARAM_FIELD_ROTATION, fieldTurn.x);
			PutFloat(words, PARTICLE_PARAM_FIELD_ROTATION + 1, fieldTurn.y);
			PutFloat(words, PARTICLE_PARAM_FIELD_ROTATION + 2, fieldTurn.z);
			PutFloat(words, PARTICLE_PARAM_FIELD_ROTATION + 3, fieldTurn.w);
			PutVector(words, PARTICLE_PARAM_FIELD_POSITION, field.Frame.Position);
			PutVector(words, PARTICLE_PARAM_FIELD_VECTOR, field.Vector);
			PutVector(words, PARTICLE_PARAM_FIELD_HALF, field.HalfExtent);
			PutVector(words, PARTICLE_PARAM_FIELD_AXIS, field.Axis);
			PutFloat(words, PARTICLE_PARAM_FIELD_RADIAL, field.Radial);
			PutFloat(words, PARTICLE_PARAM_FIELD_TANGENTIAL, field.Tangential);
			PutFloat(words, PARTICLE_PARAM_FIELD_FALLOFF, field.Falloff);
			words[PARTICLE_PARAM_FIELD_FLAGS] = (field.Source != ecs::NULL_ENTITY ? 1u : 0u) |
												(field.LocalSpace ? 2u : 0u) |
												(field.TwoDimensional ? 4u : 0u);
			words[PARTICLE_PARAM_TIMELINE_OFFSET] = timelineOffset;
			PutFloat(words, PARTICLE_PARAM_TIMELINE_SCALE, block.FlipbookTimelineScale);
			PutVector(words, PARTICLE_PARAM_NOISE_PHASE, block.NoisePhase);

			words[PARTICLE_PARAM_EVEN] = spawn.EvenCount;
			words[PARTICLE_PARAM_TRAIL_SOURCE] = block.Source == effects::NO_SLOT ? 0 : block.Source + 1;
			PutFloat(words, PARTICLE_PARAM_TRAIL_RATE, block.TrailRate);
			words[PARTICLE_PARAM_TRAIL_LANES] = block.Lanes;
			PutFloat(words, PARTICLE_PARAM_TRAIL_INHERITANCE, spawn.VelocityInheritance);
			words[PARTICLE_PARAM_FLICKER] = glm::packHalf2x16({block.Flicker, block.FlickerRate});
		}

		// Fills one row of the curve table.
		void WriteParticleCurves(uint32_t *words, const effects::ParticleCurves &curves) {
			for (uint32_t at = 0; at < effects::CURVE_SAMPLES; at++) {
				PutFloat(words, PARTICLE_CURVE_OF_SIZE + at, curves.Size[at]);
				PutFloat(words, PARTICLE_CURVE_OF_ALPHA + at, curves.Alpha[at]);
				PutFloat(words, PARTICLE_CURVE_OF_SQUASH + at, curves.Squash[at]);
				words[PARTICLE_CURVE_OF_COLOUR + at] = curves.Colour[at];
				words[PARTICLE_CURVE_OF_GLOW + at] = glm::packHalf2x16(
					{curves.Glow[at], std::min(curves.SizeSpread[at], effects::MAX_PARTICLE_SIZE)}
				);
			}
		}
	}

	bool Renderer::Impl::ReserveParticles(uint32_t count) {
		if (ActiveParticleWorld == nullptr) {
			return false;
		}
		ParticleWorld &world = *ActiveParticleWorld;
		if (count <= world.Capacity) {
			return true;
		}

		// Powers of two, for `EnsureInstanceCapacity`'s reason and with more
		// force: an explosion is a spike in the particle count, and a buffer that
		// grew by exactly what was asked would reallocate on every frame of the
		// ramp.
		//
		// **Starting at 4096 rather than at 256**, because an emitter that is
		// emitting at all has hundreds of particles - the smallest useful scene is
		// already past the mesh path's starting size, so starting there would be
		// four reallocations on the first frame anything is drawn.
		uint32_t capacity = world.Capacity == 0 ? 4096 : world.Capacity;
		while (capacity < count) {
			capacity *= 2;
		}

		if (world.Buffer != nullptr) {
			gpu::ReleaseBuffer(Device, world.Buffer);
		}

		const uint32_t bytes = capacity * static_cast<uint32_t>(sizeof(effects::ParticleInstance));

		// **Written by the step and read by the draw, and never uploaded to.**
		// There is no transfer buffer beside it any more: the instances are not
		// host data that has to cross, they are what `particle-step.comp`
		// produces. Losing what it holds on a grow costs one frame of particles
		// in a scene that just got bigger, which is why nothing tries to keep it.
		SDL_GPUBufferCreateInfo bufferInfo{};
		bufferInfo.usage = SDL_GPU_BUFFERUSAGE_VERTEX | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
		bufferInfo.size = bytes;
		world.Buffer = gpu::CreateBuffer(Device, &bufferInfo);

		if (world.Buffer == nullptr) {
			ENGINE_ERROR("particle buffer of {} entries: {}", capacity, SDL_GetError());
			world.Capacity = 0;
			return false;
		}

		world.Capacity = capacity;
		return true;
	}

	bool Renderer::Impl::ReserveParticlePool(uint32_t slots, SDL_GPUCommandBuffer *command) {
		ParticlePool &Particles = ActiveParticleWorld->Pool;
		if (slots == 0 || command == nullptr) {
			return false;
		}
		if (slots <= Particles.Slots) {
			return true;
		}

		// **Exactly the logical capacity, not another growth policy.** The host
		// allocator grows geometrically under its own hard ceiling and publishes the
		// resulting row count. Mirroring that count here keeps absolute block ranges
		// valid and makes one host growth exactly one resident device growth.
		// What lives in the old pool goes along. A pool whose first command was never
		// submitted has no slots, and nothing in it to keep.
		SDL_GPUBuffer *const old = Particles.States;
		const uint32_t kept = Particles.Slots * static_cast<uint32_t>(sizeof(effects::ParticleState));
		const auto releaseOld = [&] {
			if (old != nullptr) gpu::ReleaseBuffer(Device, old);
		};
		if (Particles.StateStaging != nullptr) {
			gpu::ReleaseTransferBuffer(Device, Particles.StateStaging);
			Particles.StateStaging = nullptr;
		}

		SDL_GPUBufferCreateInfo info{};
		info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
		info.size = slots * static_cast<uint32_t>(sizeof(effects::ParticleState));
		Particles.States = gpu::CreateBuffer(Device, &info);
		if (Particles.States == nullptr) {
			ENGINE_ERROR("particle state pool of {} slots: {}", slots, SDL_GetError());
			Particles.Slots = 0;
			releaseOld();
			return false;
		}

		// **Zeroed, and this is not defensive tidiness.** A fresh GPU buffer holds
		// whatever was in that memory, and the step reads a slot's `Lifetime` to
		// decide whether it holds a particle - so a pool that was never cleared
		// would come up as half a million particles of garbage, at garbage
		// positions and sizes, in the frame before the ring got round to
		// overwriting them. Some drivers hand back zeroed pages and the first
		// version of this looked correct on the machine it was written on.
		//
		// The transfer buffer stays with the pool because this copy now shares the
		// scene command and therefore may still be in flight after the host submit.
		// Once per pool rather than per frame, and the pool is created once.
		SDL_GPUTransferBufferCreateInfo blank{};
		blank.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
		blank.size = info.size;
		Particles.StateStaging = gpu::CreateTransferBuffer(Device, &blank);
		if (Particles.StateStaging == nullptr) {
			ENGINE_ERROR("particle state pool: could not clear {} bytes: {}", info.size, SDL_GetError());
			gpu::ReleaseBuffer(Device, Particles.States);
			Particles.States = nullptr;
			Particles.Slots = 0;
			releaseOld();
			return false;
		}

		if (void *mapped = SDL_MapGPUTransferBuffer(Device, Particles.StateStaging, true)) {
			std::memset(mapped, 0, info.size);
			SDL_UnmapGPUTransferBuffer(Device, Particles.StateStaging);
		} else {
			ENGINE_ERROR("particle state pool: could not map clear buffer: {}", SDL_GetError());
			gpu::ReleaseTransferBuffer(Device, Particles.StateStaging);
			gpu::ReleaseBuffer(Device, Particles.States);
			Particles.StateStaging = nullptr;
			Particles.States = nullptr;
			Particles.Slots = 0;
			releaseOld();
			return false;
		}

		if (SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command)) {
			const SDL_GPUTransferBufferLocation source{Particles.StateStaging, 0};
			const SDL_GPUBufferRegion destination{Particles.States, 0, info.size};
			gpu::UploadBuffer(copy, &source, &destination, false, "particle states");
			if (old != nullptr && kept > 0) {
				const SDL_GPUBufferLocation from{old, 0}, to{Particles.States, 0};
				SDL_CopyGPUBufferToBuffer(copy, &from, &to, kept, false);
			}
			SDL_EndGPUCopyPass(copy);
		} else {
			ENGINE_ERROR("particle state pool: could not begin clear pass: {}", SDL_GetError());
			gpu::ReleaseTransferBuffer(Device, Particles.StateStaging);
			gpu::ReleaseBuffer(Device, Particles.States);
			Particles.StateStaging = nullptr;
			Particles.States = nullptr;
			Particles.Slots = 0;
			releaseOld();
			return false;
		}

		releaseOld();
		Particles.Slots = slots;
		ActiveParticleWorld->SubmissionPending = true;
		ActiveParticleWorld->StateInitialisationPending = true;
		return true;
	}

	bool Renderer::Impl::ReserveParticleTables(uint32_t blocks, SDL_GPUCommandBuffer *command) {
		ParticlePool &Particles = ActiveParticleWorld->Pool;
		if (blocks <= Particles.TableRows) {
			return true;
		}
		if (command == nullptr) {
			return false;
		}

		// **Grown and never shrunk, and what is in them is kept.** These are what
		// the device knows about every block, written only where the host says it
		// has changed - so a grow that dropped the contents would leave every
		// unchanged block describing whatever was in that memory. The revisions
		// are reset alongside, which is what makes the next frame re-send
		// everything rather than trusting a buffer that no longer holds it.
		uint32_t rows = Particles.TableRows == 0 ? 1024 : Particles.TableRows;
		while (rows < blocks) {
			rows *= 2;
		}
		const auto releaseBuffer = [this](SDL_GPUBuffer *buffer) {
			if (buffer != nullptr) {
				gpu::ReleaseBuffer(Device, buffer);
			}
		};

		SDL_GPUBufferCreateInfo info{};
		info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;

		info.size = rows * PARTICLE_PARAM_WORDS * static_cast<uint32_t>(sizeof(uint32_t));
		SDL_GPUBuffer *params = gpu::CreateBuffer(Device, &info);

		info.size = rows * PARTICLE_CURVE_WORDS * static_cast<uint32_t>(sizeof(uint32_t));
		SDL_GPUBuffer *curves = gpu::CreateBuffer(Device, &info);

		info.size = rows * PARTICLE_EMITTER_WORDS * static_cast<uint32_t>(sizeof(uint32_t));
		SDL_GPUBuffer *emitterRuntime = gpu::CreateBuffer(Device, &info);

		if (params == nullptr || curves == nullptr || emitterRuntime == nullptr) {
			ENGINE_ERROR("particle tables of {} blocks: {}", rows, SDL_GetError());
			releaseBuffer(params);
			releaseBuffer(curves);
			releaseBuffer(emitterRuntime);
			return false;
		}

		SDL_GPUTransferBufferCreateInfo blank{};
		blank.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
		blank.size = info.size;
		SDL_GPUTransferBuffer *runtimeStaging = gpu::CreateTransferBuffer(Device, &blank);
		if (runtimeStaging == nullptr) {
			ENGINE_ERROR("particle emitter runtime of {} blocks: {}", rows, SDL_GetError());
			releaseBuffer(params);
			releaseBuffer(curves);
			releaseBuffer(emitterRuntime);
			return false;
		}
		void *mapped = SDL_MapGPUTransferBuffer(Device, runtimeStaging, true);
		if (mapped == nullptr) {
			ENGINE_ERROR("particle emitter runtime: could not map clear buffer: {}", SDL_GetError());
			gpu::ReleaseTransferBuffer(Device, runtimeStaging);
			releaseBuffer(params);
			releaseBuffer(curves);
			releaseBuffer(emitterRuntime);
			return false;
		}
		std::memset(mapped, 0, info.size);
		SDL_UnmapGPUTransferBuffer(Device, runtimeStaging);
		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
		if (copy == nullptr) {
			ENGINE_ERROR("particle emitter runtime: could not begin clear pass: {}", SDL_GetError());
			gpu::ReleaseTransferBuffer(Device, runtimeStaging);
			releaseBuffer(params);
			releaseBuffer(curves);
			releaseBuffer(emitterRuntime);
			return false;
		}
		const SDL_GPUTransferBufferLocation source{runtimeStaging, 0};
		const SDL_GPUBufferRegion destination{emitterRuntime, 0, info.size};
		gpu::UploadBuffer(copy, &source, &destination, false, "particle emitter runtime");

		// Runtime counters are authored by the device. Re-uploading the parameter
		// tables after growth is safe because the host owns them, but clearing these
		// counters would restart every existing emitter's phase and ring index.
		if (Particles.EmitterRuntime != nullptr && Particles.TableRows > 0) {
			const SDL_GPUBufferLocation oldRuntime{Particles.EmitterRuntime, 0};
			const SDL_GPUBufferLocation newRuntime{emitterRuntime, 0};
			const uint32_t bytes =
				Particles.TableRows * PARTICLE_EMITTER_WORDS * static_cast<uint32_t>(sizeof(uint32_t));
			SDL_CopyGPUBufferToBuffer(copy, &oldRuntime, &newRuntime, bytes, false);
		}
		SDL_EndGPUCopyPass(copy);

		releaseBuffer(Particles.Params);
		releaseBuffer(Particles.Curves);
		releaseBuffer(Particles.EmitterRuntime);
		if (Particles.EmitterRuntimeStaging != nullptr) {
			gpu::ReleaseTransferBuffer(Device, Particles.EmitterRuntimeStaging);
		}
		Particles.Params = params;
		Particles.Curves = curves;
		Particles.EmitterRuntime = emitterRuntime;
		Particles.EmitterRuntimeStaging = runtimeStaging;
		Particles.TableRows = rows;
		Particles.SentRows.resize(rows);
		Particles.ParamRevision.assign(rows, ParticlePool::UNUPLOADED_REVISION);
		Particles.CurveRevision.assign(rows, ParticlePool::UNUPLOADED_REVISION);
		Particles.CullRecords.resize(rows);
		return true;
	}

	uint32_t Renderer::Impl::StageParticleBirths(std::span<const effects::ParticleBirths> births) {
		ParticlePool &pool = ActiveParticleWorld->Pool;
		if (births.empty() || pool.BirthStaging == nullptr) return 0;
		auto *words = static_cast<uint32_t *>(SDL_MapGPUTransferBuffer(Device, pool.BirthStaging, true));
		if (words == nullptr) return 0;
		// By block, as the shader searches them, and as asked for within one.
		static thread_local std::vector<const effects::ParticleBirths *> ordered;
		ordered.clear();
		for (const effects::ParticleBirths &burst : births) {
			const effects::ParticleStart &start = burst.Start;
			if (burst.Resolved &&
				(start.Placed || start.Scale != 1.0f || !(start.Velocity == core::Vector3{})))
				ordered.push_back(&burst);
		}
		std::ranges::stable_sort(ordered, {}, [](const effects::ParticleBirths *burst) {
			return burst->Block;
		});
		uint32_t rows = 0;
		for (const effects::ParticleBirths *each : ordered) {
			const effects::ParticleBirths &burst = *each;
			const effects::ParticleStart &start = burst.Start;
			uint32_t *const row = words + rows++ * PARTICLE_BIRTH_WORDS;
			row[0] = burst.Block;
			row[1] = burst.Generation;
			row[2] = burst.First;
			row[3] = burst.Count | (start.Placed ? PARTICLE_BIRTH_PLACED : 0u);
			PutVector(row, 4, start.Position);
			PutVector(row, 7, start.Velocity);
			row[10] = std::bit_cast<uint32_t>(start.Scale);
		}
		SDL_UnmapGPUTransferBuffer(Device, pool.BirthStaging);
		return rows;
	}

	bool Renderer::Impl::ReserveParticleStaging(uint32_t workItems, uint32_t emitters, uint32_t births) {
		ParticlePool &Particles = ActiveParticleWorld->Pool;
		// One shape for each transient upload: a read-only storage buffer and the
		// transfer beside it, grown in powers of two and never shrunk.
		const auto grow = [this](
							  SDL_GPUBuffer *&buffer,
							  SDL_GPUTransferBuffer *&staging,
							  uint32_t &capacity,
							  uint32_t wanted,
							  uint32_t stride,
							  const char *what
						  ) {
			if (wanted <= capacity) {
				return true;
			}

			uint32_t size = capacity == 0 ? 64 : capacity;
			while (size < wanted) {
				size *= 2;
			}

			if (buffer != nullptr) {
				gpu::ReleaseBuffer(Device, buffer);
			}
			if (staging != nullptr) {
				gpu::ReleaseTransferBuffer(Device, staging);
			}

			SDL_GPUBufferCreateInfo info{};
			info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
			info.size = size * stride;
			buffer = gpu::CreateBuffer(Device, &info);

			SDL_GPUTransferBufferCreateInfo transfer{};
			transfer.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
			transfer.size = size * stride;
			staging = gpu::CreateTransferBuffer(Device, &transfer);

			if (buffer == nullptr || staging == nullptr) {
				ENGINE_ERROR("particle {} of {} entries: {}", what, size, SDL_GetError());
				capacity = 0;
				return false;
			}

			capacity = size;
			return true;
		};

		const uint32_t word = static_cast<uint32_t>(sizeof(uint32_t));

		// **Always at least one of each, even when the frame has none.** A
		// compute pipeline declares how many storage buffers it reads and every
		// one of them has to be bound; leaving a declared binding empty is a
		// validation error on some drivers and a read of whatever was there on
		// others - the same rule `DrawParticles` follows for its sampler.
		if (!grow(
				Particles.Work,
				Particles.WorkStaging,
				Particles.WorkCapacity,
				std::max(workItems, 1u),
				PARTICLE_WORK_WORDS * word,
				"work list"
			) ||
			!grow(
				Particles.EmitWork,
				Particles.EmitWorkStaging,
				Particles.EmitWorkCapacity,
				std::max(emitters, 1u),
				PARTICLE_WORK_WORDS * word,
				"emission work list"
			) ||
			!grow(
				Particles.Births,
				Particles.BirthStaging,
				Particles.BirthCapacity,
				births,
				PARTICLE_BIRTH_WORDS * word,
				"placed births"
			)) {
			return false;
		}

		// **Fixed sizes, and the only buffers here that never grow.** They are
		// mapped with cycling every frame, so what they cost is their size rather
		// than what is in them - see `PARTICLE_UPDATE_BUDGET`. A record is its
		// destination row and then the payload, so each has the stride of the
		// table it feeds.
		return grow(
				   Particles.ParamUpdateBuffer,
				   Particles.ParamStaging,
				   Particles.ParamStagingRows,
				   PARTICLE_UPDATE_BUDGET,
				   (PARTICLE_PARAM_WORDS + 1) * word,
				   "parameter updates"
			   ) &&
			   grow(
				   Particles.CurveUpdateBuffer,
				   Particles.CurveStaging,
				   Particles.CurveStagingRows,
				   PARTICLE_UPDATE_BUDGET,
				   (PARTICLE_CURVE_WORDS + 1) * word,
				   "curve updates"
			   );
	}

	core::Name Renderer::Impl::ParticleTextureOwner(
		core::Name name, core::Name contentOwner, core::Name sourceWorld, core::Name authoredWorld
	) const {
		const core::Name source = sourceWorld.IsValid() ? sourceWorld : authoredWorld;
		const core::Name owner = TextureContentOwner(name, contentOwner, source);
		if (owner != source || source == authoredWorld || Textures.Peek(name, owner) != nullptr) return owner;
		return TextureContentOwner(name, contentOwner, authoredWorld);
	}

	bool Renderer::Impl::PrepareParticleTimeline(const View &view, SDL_GPUCommandBuffer *command) {
		ParticlePool &pool = ActiveParticleWorld->Pool;
		if (command == nullptr) return false;

		std::vector<uint32_t> words{0};
		std::unordered_map<uint64_t, uint32_t> offsets;
		bool incomplete = false;
		for (const ParticleBatch &batch : view.Particles) {
			if (batch.Block == nullptr || !batch.Block->VariableFlipbookTiming) continue;
			if (batch.Block->InvalidFlipbookTiming) {
				incomplete = true;
				continue;
			}
			const core::Name owner =
				ParticleTextureOwner(batch.Texture, view.ContentOwner, batch.SourceWorld, view.WorldName);
			const uint64_t key = (uint64_t(owner.Id()) << 32) | batch.Texture.Id();
			const std::span<const float> ends = Textures.TimingOf(batch.Texture, owner);
			if (ends.size() != batch.Block->Frames || ends.empty() || ends.size() > 4096) {
				ENGINE_WARN(
					"particle timeline {}: texture timing does not match emitter frame count",
					batch.Texture.Text()
				);
				incomplete = true;
				continue;
			}
			if (offsets.contains(key)) continue;
			if (words.size() + ends.size() + 2 > PARTICLE_TIMELINE_MAX_WORDS) {
				ENGINE_WARN(
					"particle timeline {}: 16 MiB world timing budget exceeded", batch.Texture.Text()
				);
				incomplete = true;
				continue;
			}
			const uint32_t offset = static_cast<uint32_t>(words.size());
			offsets.emplace(key, offset);
			words.push_back(static_cast<uint32_t>(ends.size()));
			uint32_t bits = 0;
			const float total = ends.back();
			std::memcpy(&bits, &total, sizeof(bits));
			words.push_back(bits);
			for (float end : ends) {
				std::memcpy(&bits, &end, sizeof(bits));
				words.push_back(bits);
			}
		}

		const uint32_t bytes = static_cast<uint32_t>(words.size() * sizeof(uint32_t));
		SDL_GPUBufferCreateInfo info{};
		info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
		info.size = bytes;
		SDL_GPUBuffer *next = gpu::CreateBuffer(Device, &info);
		SDL_GPUTransferBufferCreateInfo transferInfo{};
		transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
		transferInfo.size = bytes;
		SDL_GPUTransferBuffer *staging = gpu::CreateTransferBuffer(Device, &transferInfo);
		if (next == nullptr || staging == nullptr) {
			if (next != nullptr) gpu::ReleaseBuffer(Device, next);
			if (staging != nullptr) gpu::ReleaseTransferBuffer(Device, staging);
			ENGINE_ERROR("particle timeline: could not allocate {} bytes: {}", bytes, SDL_GetError());
			return false;
		}
		void *mapped = SDL_MapGPUTransferBuffer(Device, staging, false);
		if (mapped == nullptr) {
			gpu::ReleaseBuffer(Device, next);
			gpu::ReleaseTransferBuffer(Device, staging);
			return false;
		}
		std::memcpy(mapped, words.data(), bytes);
		SDL_UnmapGPUTransferBuffer(Device, staging);
		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
		if (copy == nullptr) {
			gpu::ReleaseBuffer(Device, next);
			gpu::ReleaseTransferBuffer(Device, staging);
			return false;
		}
		const SDL_GPUTransferBufferLocation source{staging, 0};
		const SDL_GPUBufferRegion destination{next, 0, bytes};
		gpu::UploadBuffer(copy, &source, &destination, false, "particle timelines");
		SDL_EndGPUCopyPass(copy);
		gpu::ReleaseTransferBuffer(Device, staging);
		if (pool.Timeline != nullptr) gpu::ReleaseBuffer(Device, pool.Timeline);
		pool.Timeline = next;
		pool.TimelineOffsets = std::move(offsets);
		pool.TimelineRevision = Textures.TimingRevision();
		pool.TimelineResidentRevision = view.ParticleResidentRevision;
		pool.TimelineIncomplete = incomplete;
		pool.TimelineOwner = view.ContentOwner;
		std::fill(pool.ParamRevision.begin(), pool.ParamRevision.end(), ParticlePool::UNUPLOADED_REVISION);
		return true;
	}

	void Renderer::Impl::ReleaseParticlePool() {
		for (ParticleWorld &world : ParticleWorlds) {
			ParticlePool &Particles = world.Pool;
			for (SDL_GPUBuffer **buffer :
				 {&world.Buffer,
				  &Particles.States,
				  &Particles.Work,
				  &Particles.EmitWork,
				  &Particles.Births,
				  &Particles.Params,
				  &Particles.Curves,
				  &Particles.EmitterRuntime,
				  &Particles.ParamUpdateBuffer,
				  &Particles.CurveUpdateBuffer,
				  &Particles.Timeline}) {
				if (*buffer != nullptr) {
					gpu::ReleaseBuffer(Device, *buffer);
					*buffer = nullptr;
				}
			}
			for (SDL_GPUTransferBuffer **staging :
				 {&Particles.StateStaging,
				  &Particles.WorkStaging,
				  &Particles.EmitWorkStaging,
				  &Particles.BirthStaging,
				  &Particles.ParamStaging,
				  &Particles.CurveStaging,
				  &Particles.EmitterRuntimeStaging}) {
				if (*staging != nullptr) {
					gpu::ReleaseTransferBuffer(Device, *staging);
					*staging = nullptr;
				}
			}
		}
		for (SDL_GPUComputePipeline **pipeline :
			 {&ParticleStep, &ParticleEmit, &ParticleScatter, &ParticleMove}) {
			if (*pipeline != nullptr) {
				SDL_ReleaseGPUComputePipeline(Device, *pipeline);
				*pipeline = nullptr;
			}
		}
		ParticleWorlds.clear();
		ActiveParticleWorld = nullptr;
	}

	bool Renderer::Impl::MoveResidentRows(
		SDL_GPUCommandBuffer *command,
		SDL_GPUBuffer *rows,
		const std::array<uint32_t, 3> &layout,
		const core::Vector3 &delta
	) {
		if (ParticleMove == nullptr) return false;
		SDL_GPUStorageBufferReadWriteBinding output{};
		output.buffer = rows;
		SDL_GPUComputePass *pass = SDL_BeginGPUComputePass(command, nullptr, 0, &output, 1);
		if (pass == nullptr) {
			ENGINE_ERROR("particle move: SDL_BeginGPUComputePass: {}", SDL_GetError());
			return false;
		}
		SDL_BindGPUComputePipeline(pass, ParticleMove);
		struct {
			float Delta[4];
			uint32_t Layout[4];
		} const move{{delta.X, delta.Y, delta.Z, 0.0f}, {layout[0], layout[1], layout[2], 0}};
		SDL_PushGPUComputeUniformData(command, 0, &move, sizeof(move));
		// The widest dispatch a device must take on one axis.
		constexpr uint32_t WIDEST = 65'535;
		const uint32_t groups = ParticleWorkgroups(layout[0]);
		SDL_DispatchGPUCompute(pass, std::min(groups, WIDEST), (groups + WIDEST - 1) / WIDEST, 1);
		SDL_EndGPUComputePass(pass);
		return true;
	}

	void Renderer::Impl::MoveParticleBounds(const world::WorldOrigin &origin) {
		const auto moved = world::MoveBetween(ActiveParticleWorld->BoundsOrigin, origin);
		ActiveParticleWorld->BoundsOrigin = origin;
		if (!moved || *moved == core::Vector3{}) return;
		for (ParticleCullRecord &record : ActiveParticleWorld->Pool.CullRecords) {
			for (core::AABB *box : {&record.Bounds, &record.Held, &record.Since, &record.Before})
				*box = {box->Minimum + *moved, box->Maximum + *moved};
			record.Cloud.Place = record.Cloud.Place + *moved;
		}
	}

	Renderer::Impl::ParticleDispatch
	Renderer::Impl::DispatchParticles(SDL_GPUCommandBuffer *command, uint32_t timingSlot) {
		ParticlePool &Particles = ActiveParticleWorld->Pool;
		if (ParticleStep == nullptr || ParticleEmit == nullptr || Particles.WorkItems == 0 ||
			command == nullptr) {
			return {true, 0};
		}

		ENGINE_PROFILE_CAT("particles.step", core::ProfileCategory::Particles);
		static const core::Name PARTICLE_STEP_NAME("particle-step");
		const uint32_t openedMark = timingSlot < VulkanTimestamps::SLOTS && PassMarksWanted()
										? Timestamps.Mark(command)
										: VulkanTimestamps::MARKS;
		uint32_t dispatches = 0;

		const uint32_t word = static_cast<uint32_t>(sizeof(uint32_t));
		const bool upload = Particles.WorkUpdates > 0 || Particles.EmitWorkUpdates > 0 ||
							Particles.BirthRows > 0 || Particles.ParamUpdates > 0 ||
							Particles.CurveUpdates > 0;

		// Changed uploads share one copy pass. All are cycled: this is each
		// buffer's first touch of the command, so the previous frame's dispatch
		// keeps the version it bound.
		// Parameter and curve scatter records have separate staging buffers;
		// unchanged tables and work lists upload nothing.
		if (upload) {
			SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
			if (copy == nullptr) {
				ENGINE_ERROR("particle step: SDL_BeginGPUCopyPass: {}", SDL_GetError());
				return {false, dispatches};
			}

			const auto send = [copy](
								  SDL_GPUTransferBuffer *from,
								  SDL_GPUBuffer *to,
								  uint32_t offset,
								  uint32_t bytes,
								  bool cycle,
								  RenderCounter counter
							  ) {
				if (bytes == 0) {
					return;
				}
				const SDL_GPUTransferBufferLocation source{from, offset};
				const SDL_GPUBufferRegion destination{to, offset, bytes};
				gpu::UploadBuffer(copy, &source, &destination, cycle, Describe(counter));
				Count(counter, bytes);
			};

			send(
				Particles.WorkStaging,
				Particles.Work,
				0,
				Particles.WorkUpdates * PARTICLE_WORK_WORDS * word,
				true,
				RenderCounter::ParticlesWorkUploadBytes
			);
			send(
				Particles.EmitWorkStaging,
				Particles.EmitWork,
				0,
				Particles.EmitWorkUpdates * PARTICLE_WORK_WORDS * word,
				true,
				RenderCounter::ParticlesEmitWorkUploadBytes
			);
			send(
				Particles.BirthStaging,
				Particles.Births,
				0,
				Particles.BirthRows * PARTICLE_BIRTH_WORDS * word,
				true,
				RenderCounter::ParticlesParameterUploadBytes
			);

			// Each destination is touched once before its scatter pass, so cycling
			// preserves the table updates bound by an earlier queued frame.
			send(
				Particles.ParamStaging,
				Particles.ParamUpdateBuffer,
				0,
				Particles.ParamUpdates * (PARTICLE_PARAM_WORDS + 1) * word,
				true,
				RenderCounter::ParticlesParameterUploadBytes
			);
			send(
				Particles.CurveStaging,
				Particles.CurveUpdateBuffer,
				0,
				Particles.CurveUpdates * (PARTICLE_CURVE_WORDS + 1) * word,
				true,
				RenderCounter::ParticlesCurveUploadBytes
			);
			SDL_EndGPUCopyPass(copy);
		}

		// Before anything is born under the new origin.
		const world::WorldOrigin &origin = ActiveParticleWorld->BoundsOrigin;
		if (const auto moved = world::MoveBetween(ActiveParticleWorld->PendingOrigin, origin);
			moved && *moved != core::Vector3{}) {
			if (!MoveResidentRows(
					command,
					Particles.States,
					{Particles.Slots, PARTICLE_STATE_WORDS, PARTICLE_STATE_POSITION_WORD},
					*moved
				))
				return {false, dispatches};
			ActiveParticleWorld->SubmissionPending = true;
			dispatches++;
		}
		ActiveParticleWorld->PendingOrigin = origin;

		// One pass per scatter, because there is no barrier inside a compute pass
		// and each writes a table the step then reads.
		const auto scatter = [&](SDL_GPUBuffer *table,
								 SDL_GPUBuffer *from,
								 uint32_t count,
								 uint32_t words,
								 uint32_t rows,
								 const char *what) {
			if (ParticleScatter == nullptr || count == 0) {
				return true;
			}

			SDL_GPUStorageBufferReadWriteBinding output{};
			output.buffer = table;

			SDL_GPUComputePass *pass = SDL_BeginGPUComputePass(command, nullptr, 0, &output, 1);
			if (pass == nullptr) {
				ENGINE_ERROR("particle {}: SDL_BeginGPUComputePass: {}", what, SDL_GetError());
				return false;
			}

			SDL_BindGPUComputePipeline(pass, ParticleScatter);
			SDL_GPUBuffer *const reads[1] = {from};
			SDL_BindGPUComputeStorageBuffers(pass, 0, reads, 1);

			// A record is its destination row and then `words` of payload, so the
			// width is both the stride and the amount to copy - see
			// `ParticlePool::ParamUpdateBuffer` for what one width for two
			// records cost.
			const uint32_t counts[4] = {count, words, rows, 0};
			SDL_PushGPUComputeUniformData(command, 0, counts, sizeof(counts));
			SDL_DispatchGPUCompute(pass, (count + 63) / 64, 1, 1);
			SDL_EndGPUComputePass(pass);
			dispatches++;
			return true;
		};

		// **Block tables, emission, then integration**, which is the dependency
		// order: emission needs current spawn parameters, and integration must see
		// newborn state before it writes the instance stream.
		//
		// Ageing a newborn by one step on the tick it is born is the one place
		// this differs from the host-side pass, which spawns after ageing. It is
		// one frame of drift on a value that starts at zero.
		const bool staged = scatter(
								Particles.Params,
								Particles.ParamUpdateBuffer,
								Particles.ParamUpdates,
								PARTICLE_PARAM_WORDS,
								Particles.TableRows,
								"parameter update"
							) &&
							scatter(
								Particles.Curves,
								Particles.CurveUpdateBuffer,
								Particles.CurveUpdates,
								PARTICLE_CURVE_WORDS,
								Particles.TableRows,
								"curve update"
							);
		if (!staged) {
			return {false, dispatches};
		}

		// The same shader twice: what emitters give birth to, one invocation for each, and
		// then what trails lay along it, one for each row, which reads what the first wrote.
		const auto emit = [&](bool trails) {
			SDL_GPUStorageBufferReadWriteBinding outputs[2]{};
			outputs[0].buffer = Particles.States;
			outputs[1].buffer = Particles.EmitterRuntime;
			SDL_GPUComputePass *pass = SDL_BeginGPUComputePass(command, nullptr, 0, outputs, 2);
			if (pass == nullptr) {
				ENGINE_ERROR("particle emission: SDL_BeginGPUComputePass: {}", SDL_GetError());
				return false;
			}
			SDL_BindGPUComputePipeline(pass, ParticleEmit);
			// A pipeline's buffers are all bound, so any stands in for births there are none of.
			SDL_GPUBuffer *const reads[3] = {
				trails ? Particles.Work : Particles.EmitWork,
				Particles.Params,
				Particles.Births != nullptr ? Particles.Births : Particles.EmitWork
			};
			SDL_BindGPUComputeStorageBuffers(pass, 0, reads, 3);
			const uint32_t items = trails ? Particles.WorkItems : Particles.EmitWorkItems;
			const float emission[4] = {
				Particles.Delta,
				static_cast<float>(items),
				static_cast<float>(Particles.BirthRows),
				trails ? 1.0f : 0.0f
			};
			SDL_PushGPUComputeUniformData(command, 0, emission, sizeof(emission));
			const uint32_t groups = ParticleWorkgroups(items);
			SDL_DispatchGPUCompute(pass, groups, 1, 1);
			if (!trails) Count(RenderCounter::ParticlesEmissionDispatchLanes, groups * 64);
			SDL_EndGPUComputePass(pass);
			dispatches++;
			return true;
		};
		if (!emit(false) || (Particles.Trails && !emit(true))) return {false, dispatches};

		{
			SDL_GPUStorageBufferReadWriteBinding outputs[2]{};
			outputs[0].buffer = Particles.States;
			outputs[1].buffer = ActiveParticleWorld->Buffer;

			SDL_GPUComputePass *pass = SDL_BeginGPUComputePass(command, nullptr, 0, outputs, 2);
			if (pass == nullptr) {
				ENGINE_ERROR("particle step: SDL_BeginGPUComputePass: {}", SDL_GetError());
				return {false, dispatches};
			}

			SDL_BindGPUComputePipeline(pass, ParticleStep);
			SDL_GPUBuffer *const reads[4] = {
				Particles.Work, Particles.Params, Particles.Curves, Particles.Timeline
			};
			SDL_BindGPUComputeStorageBuffers(pass, 0, reads, 4);

			const float step[4] = {
				Particles.Delta,
				static_cast<float>(Particles.WorkItems),
				0.0f,
				0.0f,
			};
			SDL_PushGPUComputeUniformData(command, 0, step, sizeof(step));

			// The resident work list lets lanes continue into the next emitter
			// instead of wasting most of a 64-wide group on small blocks.
			SDL_DispatchGPUCompute(pass, ParticleWorkgroups(Particles.WorkItems), 1, 1);
			Count(
				RenderCounter::ParticlesIntegrationDispatchLanes, ParticleWorkgroups(Particles.WorkItems) * 64
			);
			SDL_EndGPUComputePass(pass);
			dispatches++;
		}

		if (timingSlot < VulkanTimestamps::SLOTS && PassMarksWanted()) {
			const uint32_t closedMark = Timestamps.Mark(command);
			if (openedMark < VulkanTimestamps::MARKS && closedMark < VulkanTimestamps::MARKS) {
				PendingMarks[timingSlot].push_back(
					{PARTICLE_STEP_NAME, openedMark, closedMark, Recorder.Source()}
				);
			}
		}
		ActiveParticleWorld->PendingDelta = Particles.Delta;
		ActiveParticleWorld->SubmissionPending = true;
		return {true, dispatches};
	}

	// The uniforms the particle shaders read. Private, like every other GPU
	// layout in this file.
	namespace {
		struct ParticleUniforms {
			PassClip ViewProjection;
			glm::vec4 CameraRight;
			// w: how many times as wide as its particle a quad is, for the halo.
			glm::vec4 CameraUp;
			glm::vec4 CameraForward;

			// x: flipbook side. y: Z offset. z: the `effects::ParticleOrientation`.
			// w: the share that is thinned out.
			glm::vec4 Options;
			// xyz: where the camera is. w: how many pixels high a metre is where `w` is one,
			// or 0 for a picture whose particles may be smaller than a pixel.
			glm::vec4 Eye;
			// xyz: the way up at the camera.
			glm::vec4 WorldUp;
		};

		struct ParticleMaterial {
			// x: whether the sampler holds this group's texture. y: the blend from
			// alpha to additive. z: environmental-light influence.
			glm::vec4 Flags;

			// The orientation-free light approximation, followed by fog state.
			// Fog z: the group's `scene::SurfaceEffect` grade. w: the animation
			// clock the grade's grain and scanlines move on.
			glm::vec4 Illumination;
			glm::vec4 FogColour;
			glm::vec4 Fog;
			glm::vec4 Eye;

			// What the quad fades in front of. xyz and w: the plane that gives a point's depth
			// along the lens.
			glm::vec4 Ahead;
			// x: one over the metres it fades over, or 0. yz: texels of the depth to a pixel.
			// w: how bright the halo is beside its particle.
			glm::vec4 Fade;
		};

		// The ribbon fragment shader deliberately keeps the older one-vector
		// block. Reusing the larger particle block would push bytes past what that
		// shader declares on backends that validate uniform ranges.
		struct RibbonMaterial {
			glm::vec4 Flags;
			// x: a capture atlas cell's corner, packed for `CapturePixel`.
			glm::vec4 Capture;
		};

		// Whether two batches can be drawn as one call.
		//
		// **Everything that is a uniform or a binding, and nothing that is a
		// vertex attribute.** Two emitters differing only in their particles are
		// one draw; two differing in their texture are two, because a texture is
		// a binding and a binding cannot change inside a draw.
		//
		// `ZOffset` and `FlipbookSide` are uniforms rather than bindings and could
		// have been moved onto the instance instead - four more bytes a particle,
		// which is two megabytes a frame at the target count against a handful of
		// extra draw calls. The draw calls are cheaper.
		std::strong_ordering CompareParticleMeshes(const ParticleBatch &left, const ParticleBatch &right) {
			const auto key = [](const ParticleBatch &batch) {
				const effects::ParticleMesh &mesh = batch.Mesh;
				return std::tuple{
					batch.Solid(),
					mesh.Mesh.Id(),
					mesh.FarMesh.Id(),
					mesh.CastShadow,
					std::bit_cast<uint32_t>(mesh.SpinAxis.X),
					std::bit_cast<uint32_t>(mesh.SpinAxis.Y),
					std::bit_cast<uint32_t>(mesh.SpinAxis.Z),
					std::bit_cast<uint32_t>(mesh.FarDistance),
					std::bit_cast<uint32_t>(mesh.MaxDistance),
					std::bit_cast<uint32_t>(mesh.Roughness),
					std::bit_cast<uint32_t>(mesh.Metalness),
					std::bit_cast<uint32_t>(batch.Glow)
				};
			};
			return key(left) <=> key(right);
		}

		bool SameParticleState(const render::ParticleBatch &left, const render::ParticleBatch &right) {
			return left.Additive == right.Additive && left.Orientation == right.Orientation &&
				   CompareParticleMeshes(left, right) == 0 && left.SourceWorld == right.SourceWorld &&
				   left.SoftParticles == right.SoftParticles && left.Texture == right.Texture &&
				   left.FlipbookSide == right.FlipbookSide && left.ZOffset == right.ZOffset &&
				   left.LightEmission == right.LightEmission && left.LightInfluence == right.LightInfluence &&
				   left.DepthFade == right.DepthFade && left.HaloSize == right.HaloSize &&
				   left.HaloStrength == right.HaloStrength && left.Effect == right.Effect &&
				   left.Shader == right.Shader;
		}
	}

	ParticleWorkBlock ParticleWorkBlockOf(const ParticleBatch &batch) {
		ParticleWorkBlock result;
		result.Index = batch.Index;
		result.Ready = batch.Block != nullptr && batch.Spawn != nullptr && batch.Runtime != nullptr;
		if (batch.Block != nullptr) {
			result.First = batch.Block->First;
			result.Capacity = batch.Block->Capacity;
			result.Frames = batch.Block->Frames;
			result.VariableTiming = batch.Block->VariableFlipbookTiming;
			result.InvalidTiming = batch.Block->InvalidFlipbookTiming;
		}
		return result;
	}

	bool ParticleLayoutMatches(
		std::span<const ParticleBatch> current,
		std::span<const ParticleBatch> prepared,
		std::span<const ParticleWorkBlock> work
	) {
		if (current.size() != prepared.size() || current.size() != work.size()) return false;
		for (size_t index = 0; index < current.size(); ++index) {
			if (ParticleWorkBlockOf(current[index]) != work[index] ||
				!SameParticleState(current[index], prepared[index]))
				return false;
		}
		return true;
	}

	Renderer::Impl::ParticlePreparation Renderer::Impl::PrepareParticles(
		const render::View &view, SDL_GPUCommandBuffer *command, uint32_t timingSlot
	) {
		ActiveParticleWorld = &ParticleWorldFor(
			view.ParticleWorldName.IsValid() ? view.ParticleWorld : view.World,
			view.ParticleWorldName.IsValid() ? view.ParticleWorldName : view.WorldName
		);
		auto &ParticleGroups = ActiveParticleWorld->PreparedGroups;
		auto &ParticleSpans = ActiveParticleWorld->PreparedSpans;
		auto &Stretches = ActiveParticleWorld->PreparedStretches;
		auto &ParticleOrder = ActiveParticleWorld->PreparedOrder;
		if (ActiveParticleWorld->PreparedFrame == FrameCounter) {
			return {ActiveParticleWorld->PreparedCount, 0};
		}

		ParticlePool &Particles = ActiveParticleWorld->Pool;
		const std::span<const render::ParticleBatch> batches = view.Particles;
		if (ParticlePipeline == nullptr || ParticleStep == nullptr || batches.empty()) {
			ParticleGroups.clear();
			Particles.WorkItems = 0;
			Particles.WorkUpdates = 0;
			Particles.EmitWorkItems = 0;
			Particles.EmitWorkUpdates = 0;
			Particles.BirthRows = 0;
			Particles.ParamUpdates = 0;
			Particles.CurveUpdates = 0;
			ActiveParticleWorld->PreparedFrame = FrameCounter;
			ActiveParticleWorld->PreparedRevision = view.ParticleRevision;
			ActiveParticleWorld->PreparedLayoutRevision = view.ParticleLayoutRevision;
			ActiveParticleWorld->PreparedResidentRevision = view.ParticleResidentRevision;
			ActiveParticleWorld->PreparedRevisionValid = true;
			ActiveParticleWorld->ResidentRefreshPending = false;
			ActiveParticleWorld->PreparedCount = 0;
			ActiveParticleWorld->PreparedBatches.clear();
			ActiveParticleWorld->PreparedWorkBlocks.clear();
			ActiveParticleWorld->VariableTimeline = false;
			ActiveParticleWorld->PreparedGroups.clear();
			ActiveParticleWorld->PreparedSpans.clear();
			ActiveParticleWorld->PreparedStretches.clear();
			ActiveParticleWorld->PreparedOrder.clear();
			ActiveParticleWorld->DrawPlanStamp.Valid = false;
			return {};
		}
		const bool sourceLayoutChanged =
			!ActiveParticleWorld->PreparedRevisionValid ||
			ActiveParticleWorld->PreparedLayoutRevision != view.ParticleLayoutRevision ||
			ActiveParticleWorld->PreparedBatches.size() != batches.size();
		const bool sourceResidentChanged =
			ActiveParticleWorld->ResidentRefreshPending ||
			ActiveParticleWorld->PreparedResidentRevision != view.ParticleResidentRevision;
		const bool layoutChanged =
			sourceLayoutChanged &&
			!ParticleLayoutMatches(
				batches, ActiveParticleWorld->PreparedBatches, ActiveParticleWorld->PreparedWorkBlocks
			);
		if (sourceLayoutChanged || sourceResidentChanged) {
			ActiveParticleWorld->VariableTimeline =
				std::any_of(batches.begin(), batches.end(), [](const ParticleBatch &batch) {
					return batch.Block != nullptr && batch.Block->VariableFlipbookTiming;
				});
		}
		const bool variableTimeline = ActiveParticleWorld->VariableTimeline;
		const bool timelineHasData = Particles.TimelineIncomplete || !Particles.TimelineOffsets.empty();
		const bool authoredTimelineChanged =
			Particles.TimelineResidentRevision != view.ParticleResidentRevision &&
			(timelineHasData || variableTimeline);
		// Fixed-rate emitters bind the one-word sentinel forever. Their layout may
		// grow every frame without requiring another device allocation.
		const bool timingChanged =
			Particles.Timeline == nullptr ||
			((timelineHasData || variableTimeline) &&
			 (Particles.TimelineRevision != Textures.TimingRevision() || layoutChanged ||
			  Particles.TimelineOwner != view.ContentOwner || authoredTimelineChanged));
		if (timingChanged && !PrepareParticleTimeline(view, command)) return {};

		const bool rebuildLayout =
			timingChanged || !ActiveParticleWorld->PreparedRevisionValid || layoutChanged;
		// A resident pool still has to advance when no authored emitter value did.
		// `PreparedFrame` above limits this to one dispatch for this world each
		// renderer frame, while ParticleDelta carries all simulation time owed since
		// that dispatch. Revision-only refresh left static emitters frozen forever.
		const bool refresh =
			rebuildLayout || ActiveParticleWorld->ResidentRefreshPending ||
			ActiveParticleWorld->PreparedRevision != view.ParticleRevision || view.ParticleDelta > 0.0f ||
			world::MoveBetween(ActiveParticleWorld->Origin, view.ParticleOrigin) != core::Vector3{};
		if (!refresh) {
			Particles.WorkUpdates = 0;
			Particles.EmitWorkUpdates = 0;
			Particles.BirthRows = 0;
			Particles.ParamUpdates = 0;
			Particles.CurveUpdates = 0;
			Particles.Delta = 0.0f;

			ActiveParticleWorld->PreparedFrame = FrameCounter;
			return {ActiveParticleWorld->PreparedCount, 0};
		}
		const bool refreshResident =
			rebuildLayout || ActiveParticleWorld->ResidentRefreshPending ||
			world::MoveBetween(ActiveParticleWorld->BoundsOrigin, view.ParticleOrigin) != core::Vector3{} ||
			ActiveParticleWorld->PreparedResidentRevision != view.ParticleResidentRevision;

		if (rebuildLayout) {
			ParticleGroups.clear();
			ParticleSpans.clear();
			Stretches.clear();
			Particles.WorkItems = 0;
			Particles.EmitWorkItems = 0;
		}
		Particles.WorkUpdates = 0;
		Particles.EmitWorkUpdates = 0;
		Particles.BirthRows = 0;
		Particles.ParamUpdates = 0;
		Particles.CurveUpdates = 0;

		// **Grouped by state, and this is the difference between a scene that
		// draws and one that does not.** The first version issued one draw call
		// per emitter, which at the roadmap's hundred thousand emitters is a
		// hundred thousand draw calls a frame - an order of magnitude past what
		// any driver will do at sixty hertz. Measured at 1,600 emitters it was
		// 1,608 draw calls; grouped, the same scene is **three**, because every
		// emitter in the grid shares a texture and a blend mode.
		//
		// **A stable sort into an index list rather than sorting the batches**,
		// because the caller owns them - the same reason `scene::OrderForDrawing`
		// produces an order instead of reordering a draw list.
		if (rebuildLayout) {
			ParticleOrder.resize(batches.size());
			for (size_t index = 0; index < batches.size(); index++) {
				ParticleOrder[index] = static_cast<uint32_t>(index);
			}

			// Blended before additive, so the pipeline is bound twice rather than
			// alternating. Within each half the key is arbitrary but must be *total*,
			// or equal states would not end up adjacent.
			//
			// **Timed apart from the copy below**, because the two scale with
			// different things and one bar could not say which had grown: this is
			// proportional to the number of *emitters* and the copy is proportional
			// to the number of *particles*, and a scene can move a long way in one
			// without moving in the other.
			{
				ENGINE_PROFILE_CAT("particles.sort", core::ProfileCategory::Particles);
				ENGINE_DELTA("render.particles.sort");
				std::stable_sort(
					ParticleOrder.begin(), ParticleOrder.end(), [batches](uint32_t left, uint32_t right) {
						const render::ParticleBatch &a = batches[left];
						const render::ParticleBatch &b = batches[right];
						if (const auto order = CompareParticleMeshes(a, b); order != 0) return order < 0;
						if (a.Additive != b.Additive) {
							return !a.Additive;
						}
						if (a.Texture.Id() != b.Texture.Id()) {
							return a.Texture.Id() < b.Texture.Id();
						}
						if (a.SourceWorld != b.SourceWorld) {
							return a.SourceWorld.Id() < b.SourceWorld.Id();
						}
						if (a.FlipbookSide != b.FlipbookSide) {
							return a.FlipbookSide < b.FlipbookSide;
						}
						if (a.ZOffset != b.ZOffset) {
							return a.ZOffset < b.ZOffset;
						}
						if (a.DepthFade != b.DepthFade) {
							return a.DepthFade < b.DepthFade;
						}
						if (a.HaloSize != b.HaloSize) {
							return a.HaloSize < b.HaloSize;
						}
						if (a.HaloStrength != b.HaloStrength) {
							return a.HaloStrength < b.HaloStrength;
						}
						if (a.LightEmission != b.LightEmission) {
							return a.LightEmission < b.LightEmission;
						}
						if (a.LightInfluence != b.LightInfluence) {
							return a.LightInfluence < b.LightInfluence;
						}
						if (a.Effect != b.Effect) {
							return a.Effect < b.Effect;
						}
						if (a.Shader != b.Shader) {
							return a.Shader.Id() < b.Shader.Id();
						}
						return a.Orientation < b.Orientation;
					}
				);
			}
		}

		// **The whole capacity of every block, not the live count.** The device
		// does not tell the host what died, so there is no live count here to
		// draw - and there is almost nothing to gain from one: `BlockSizeFor` is
		// `Rate * maxLifetime + 1`, so a steady block is full but for a slot.
		// A dead slot's instance is written with a zero `Size`, which
		// `particle.vert` expands into a quad with no extent.
		uint32_t total = ActiveParticleWorld->PreparedCount;
		if (rebuildLayout) {
			total = 0;
			for (const render::ParticleBatch &batch : batches) {
				if (batch.Block != nullptr) {
					total += batch.Block->Capacity;
				}
			}
		}
		if (total == 0 || !ReserveParticles(total)) {
			return {};
		}
		const uint32_t tableRows = Particles.TableRows;
		if (!ReserveParticlePool(view.ParticlePool, command) ||
			!ReserveParticleTables(view.ParticleBlocks, command)) {
			return {};
		}
		if (!ReserveParticleStaging(
				total,
				static_cast<uint32_t>(batches.size()),
				static_cast<uint32_t>(view.ParticleBirths.size())
			)) {
			return {};
		}

		auto *work =
			rebuildLayout
				? static_cast<uint32_t *>(SDL_MapGPUTransferBuffer(Device, Particles.WorkStaging, true))
				: nullptr;
		auto *changedParams =
			refreshResident
				? static_cast<uint32_t *>(SDL_MapGPUTransferBuffer(Device, Particles.ParamStaging, true))
				: nullptr;
		auto *emitWork = rebuildLayout ? static_cast<ParticleWorkItem *>(
											 SDL_MapGPUTransferBuffer(Device, Particles.EmitWorkStaging, true)
										 )
									   : nullptr;
		auto *changedCurves =
			refreshResident
				? static_cast<uint32_t *>(SDL_MapGPUTransferBuffer(Device, Particles.CurveStaging, true))
				: nullptr;
		if ((rebuildLayout && (work == nullptr || emitWork == nullptr)) ||
			(refreshResident && (changedParams == nullptr || changedCurves == nullptr))) {
			for (auto [mapped, buffer] : {
					 std::pair{work, Particles.WorkStaging},
					 std::pair{reinterpret_cast<uint32_t *>(emitWork), Particles.EmitWorkStaging},
					 std::pair{changedParams, Particles.ParamStaging},
					 std::pair{changedCurves, Particles.CurveStaging},
				 }) {
				if (mapped != nullptr) {
					SDL_UnmapGPUTransferBuffer(Device, buffer);
				}
			}
			return {};
		}

		// One walk that stages the work list, notices which blocks the device is
		// out of date about, and records where each group lands. After this the
		// order is a buffer offset and the batch it came from is gone, which is
		// the same arrangement `SlotMesh` has for the mesh path.
		//
		// **Two words a particle slot, and only when layout changes.** Each entry
		// gives one shader lane its block and resident state row. The larger rare
		// upload removes the steady cost of one mostly empty workgroup per small
		// emitter.
		//
		// Each table stages only changed rows. Simulation time advances without
		// rebuilding its work mapping or copying the retained host draw plan.
		if (rebuildLayout) {
			ParticleGroups.clear();
			ParticleSpans.clear();
			Stretches.clear();
		}

		// Which batches may have become others since their rows were read. While they are few,
		// only their rows are read again: an emitter that stands costs nothing beside one that
		// moves.
		static thread_local std::vector<uint32_t> touched;
		touched.clear();
		uint64_t change = 0;
		bool narrow =
			refreshResident && !rebuildLayout && !ActiveParticleWorld->ResidentRefreshPending &&
			!Particles.Trails && tableRows == Particles.TableRows &&
			ActiveParticleWorld->PreparedSource == batches.data() &&
			world::MoveBetween(ActiveParticleWorld->BoundsOrigin, view.ParticleOrigin) == core::Vector3{};
		if (refreshResident) {
			for (uint32_t index = 0; index < batches.size(); index++) {
				const ParticleBatch &batch = batches[index];
				change = std::max(change, batch.Changed);
				if (!narrow || (batch.Changed != 0 && batch.Changed <= ActiveParticleWorld->PreparedChange))
					continue;
				touched.push_back(index);
				narrow = touched.size() <= PARTICLE_UPDATE_BUDGET &&
						 (batch.Spawn == nullptr || !batch.Spawn->Trails);
			}
		}

		MoveParticleBounds(view.ParticleOrigin);

		uint32_t written = rebuildLayout ? 0 : ActiveParticleWorld->PreparedCount;
		uint32_t emitters = rebuildLayout ? 0 : Particles.EmitWorkItems;
		uint32_t params = 0;
		uint32_t curves = 0;
		// Whether some block still waits for its update, and whether one is not drawn for it.
		bool residentIncomplete = false;
		bool leftOut = false;
		// Which batches the device can draw, by their place among them.
		static thread_local std::vector<uint8_t> drawable;
		if (refreshResident) {
			ENGINE_PROFILE_CAT("particles.stage", core::ProfileCategory::Particles);
			const auto count = static_cast<uint32_t>(ParticleOrder.size());
			const uint32_t start = Particles.UpdateFrom < count ? Particles.UpdateFrom : 0;
			Particles.UpdateFrom = 0;
			bool spent = false;
			// Stages what the device does not know yet of the batch at one place of the order.
			// @return Whether it can be drawn.
			const auto stage = [&](uint32_t index, uint32_t place) -> bool {
				const render::ParticleBatch &batch = batches[index];
				if (batch.Block == nullptr || batch.Spawn == nullptr || batch.Runtime == nullptr ||
					batch.Block->Capacity == 0 || batch.Index >= Particles.TableRows) {
					return false;
				}
				const effects::EmitterBlock &block = *batch.Block;
				uint32_t timelineOffset = 0;
				if (block.VariableFlipbookTiming) {
					const core::Name owner = ParticleTextureOwner(
						batch.Texture, view.ContentOwner, batch.SourceWorld, view.WorldName
					);
					const uint64_t key = (uint64_t(owner.Id()) << 32) | batch.Texture.Id();
					const auto found = Particles.TimelineOffsets.find(key);
					if (block.InvalidFlipbookTiming || found == Particles.TimelineOffsets.end() ||
						found->second == 0 ||
						Textures.TimingOf(batch.Texture, owner).size() != block.Frames) {
						residentIncomplete = leftOut = true;
						return false;
					}
					timelineOffset = found->second;
				}

				const std::array<uint32_t, 3> rows{block.First, block.Capacity, block.Generation};
				uint32_t &sentParams = Particles.ParamRevision[batch.Index];
				uint32_t &sentCurves = Particles.CurveRevision[batch.Index];
				const bool needParams = sentParams != block.Revision;
				const bool needCurves = sentCurves != block.CurveRevision;
				if ((needParams && params >= PARTICLE_UPDATE_BUDGET) ||
					(needCurves && curves >= PARTICLE_UPDATE_BUDGET)) {
					// It goes first in the next frame. Until then it is drawn as the device
					// knows it, if that is still the same block. A new one would show what
					// is in its rows from before, so it is left out.
					residentIncomplete = true;
					if (!std::exchange(spent, true)) Particles.UpdateFrom = place;
					const bool known = sentParams != ParticlePool::UNUPLOADED_REVISION &&
									   sentCurves != ParticlePool::UNUPLOADED_REVISION &&
									   Particles.SentRows[batch.Index] == rows;
					leftOut = leftOut || !known;
					return known;
				}
				if (needParams) {
					uint32_t *const row = changedParams + params * (PARTICLE_PARAM_WORDS + 1);
					row[0] = batch.Index;
					WriteParticleParams(row + 1, block, *batch.Spawn, *batch.Runtime, timelineOffset);
					sentParams = block.Revision;
					Particles.SentRows[batch.Index] = rows;
					params++;
				}
				if (needCurves) {
					uint32_t *const row = changedCurves + curves * (PARTICLE_CURVE_WORDS + 1);
					row[0] = batch.Index;
					WriteParticleCurves(row + 1, block.Curves);
					sentCurves = block.CurveRevision;
					curves++;
				}
				return true;
			};
			const auto observe = [&](uint32_t index) {
				const render::ParticleBatch &batch = batches[index];
				const effects::EmitterBlock &block = *batch.Block;
				auto &record = Particles.CullRecords[batch.Index];
				// Until the device is told, new ones are still born where it was.
				if (Particles.ParamRevision[batch.Index] != block.Revision ||
					Particles.CurveRevision[batch.Index] != block.CurveRevision)
					return;
				if (rebuildLayout || !record.Matches(block.Generation, block.Revision, block.CurveRevision)) {
					if (record.Generation != block.Generation ||
						record.CurveRevision != block.CurveRevision || !record.Sizes.Stand(block))
						record.Sizes = ParticleSizes::Of(block);
					const ParticleDrawBounds bounds =
						BoundsForParticleDraw(block, *batch.Spawn, record.Sizes, batch.ZOffset);
					record.Observe(
						bounds,
						block.Generation,
						block.Revision,
						block.CurveRevision,
						std::max(batch.Spawn->Lifetime.Minimum, batch.Spawn->Lifetime.Maximum),
						Particles.SimulatedSeconds
					);
					record.Cloud = CloudOf(block, *batch.Spawn, record.Sizes);
					// The bounds are the emitter's, and these are not born there.
					for (const effects::ParticleBirths &burst : view.ParticleBirths)
						if (burst.Resolved && burst.Block == batch.Index &&
							burst.Generation == block.Generation) {
							const double gone =
								Particles.SimulatedSeconds + double{batch.Spawn->Lifetime.Maximum};
							record.CullableAfter = std::max(record.CullableAfter, gone);
							record.HeldAfter = std::max(record.HeldAfter, gone);
							// One that is only followed starts where the emitter is.
							if (burst.Start.Placed) record.ElsewhereUntil = gone;
						}
				}
			};
			if (narrow) {
				for (const uint32_t index : touched)
					if (stage(index, 0)) observe(index);
			} else {
				drawable.resize(batches.size());
				for (uint32_t step = 0; step < count; step++) {
					const uint32_t place = (start + step) % count;
					drawable[ParticleOrder[place]] = stage(ParticleOrder[place], place);
				}
				if (rebuildLayout)
					ActiveParticleWorld->PreparedSpanOf.assign(batches.size(), ParticleWorld::NO_SPAN);
			}
			for (size_t place = 0; !narrow && place < ParticleOrder.size(); place++) {
				const uint32_t index = ParticleOrder[place];
				if (drawable[index] == 0) continue;
				observe(index);

				if (rebuildLayout) {
					const render::ParticleBatch &batch = batches[index];
					const effects::EmitterBlock &block = *batch.Block;
					ActiveParticleWorld->PreparedSpanOf[index] = static_cast<uint32_t>(ParticleSpans.size());
					if (ParticleGroups.empty() ||
						!SameParticleState(batches[ParticleGroups.back().Batch], batch)) {
						ParticleGroup group;
						group.Batch = index;
						group.First = written;
						group.FirstSpan = static_cast<uint32_t>(ParticleSpans.size());
						group.FirstStretch = static_cast<uint32_t>(Stretches.size());
						ParticleGroups.push_back(group);
					}
					ParticleCullSpan &span = ParticleSpans.emplace_back();
					span.Batch = index;
					span.First = written;
					span.Count = block.Capacity;

					auto *const items = reinterpret_cast<ParticleWorkItem *>(work);
					emitWork[emitters++] = ParticleWorkItem{batch.Index, block.First};
					for (uint32_t local = 0; local < block.Capacity; local++) {
						items[written + local] = ParticleWorkItem{batch.Index, block.First + local};
					}

					written += block.Capacity;
					ParticleGroup &group = ParticleGroups.back();
					if (group.SpanCount % ParticleStretch::SPANS == 0) {
						Stretches.emplace_back().FirstSpan = group.FirstSpan + group.SpanCount;
						group.StretchCount++;
					}
					Stretches.back().SpanCount++;
					Stretches.back().Count += block.Capacity;
					ParticleSpans.back().Stretch = static_cast<uint32_t>(Stretches.size() - 1);
					group.Count += block.Capacity;
					group.SpanCount++;
				}
			}
		}

		if (refreshResident) {
			const auto settleSpan = [&](ParticleCullSpan &span) {
				const render::ParticleBatch &batch = batches[span.Batch];
				const ParticleCullRecord &record = Particles.CullRecords[batch.Index];
				static_cast<ParticlePlace &>(span) = record;
				span.Cullable = record.Cullable && record.Generation == batch.Block->Generation;
				span.Area = record.Cloud.Known ? record.Cloud.Area * static_cast<float>(span.Count) : 0.0f;
				span.Density =
					record.Cloud.Known ? record.Cloud.Density * static_cast<float>(span.Count) : 0.0f;
				span.Cloud = {
					record.Cloud.Place + record.Cloud.Box.Minimum,
					record.Cloud.Place + record.Cloud.Box.Maximum
				};
			};
			const auto settleStretch = [&](ParticleStretch &stretch) {
				stretch.Touched = false;
				stretch.Area = stretch.Density = 0.0f;
				bool clouded = false;
				for (uint32_t offset = 0; offset < stretch.SpanCount; offset++) {
					const ParticleCullSpan &span = ParticleSpans[stretch.FirstSpan + offset];
					stretch.Join(span, offset == 0, Particles.SimulatedSeconds);
					if (span.Area <= 0.0f) continue;
					stretch.Area += span.Area;
					stretch.Density += span.Density;
					stretch.Clouds = clouded ? Around(stretch.Clouds, span.Cloud) : span.Cloud;
					clouded = true;
				}
			};
			const auto settleGroup = [&](ParticleGroup &group) {
				group.HasBounds = true;
				group.Area = group.Density = 0.0f;
				for (uint32_t offset = 0; offset < group.StretchCount; offset++) {
					const ParticleStretch &stretch = Stretches[group.FirstStretch + offset];
					group.Area += stretch.Area;
					group.Density += stretch.Density;
					group.Join(stretch, offset == 0, Particles.SimulatedSeconds);
				}
			};
			if (narrow) {
				for (const uint32_t index : touched)
					if (const uint32_t at = ActiveParticleWorld->PreparedSpanOf[index];
						at != ParticleWorld::NO_SPAN) {
						settleSpan(ParticleSpans[at]);
						Stretches[ParticleSpans[at].Stretch].Touched = true;
					}
				for (ParticleGroup &group : ParticleGroups) {
					bool some = false;
					for (uint32_t offset = 0; offset < group.StretchCount; offset++)
						if (ParticleStretch &stretch = Stretches[group.FirstStretch + offset];
							stretch.Touched) {
							settleStretch(stretch);
							some = true;
						}
					if (some) settleGroup(group);
				}
			} else {
				Particles.Trails = false;
				for (const ParticleBatch &batch : batches) {
					if (batch.Block == nullptr || batch.Spawn == nullptr || !batch.Spawn->Trails ||
						batch.Index >= Particles.CullRecords.size())
						continue;
					Particles.Trails = true;
					ParticleCullRecord &record = Particles.CullRecords[batch.Index];
					// Nobody can tell from its settings where they are, so it is not counted.
					record.Cloud = {};
					if (batch.Block->Source >= Particles.CullRecords.size()) continue;
					record.Follow(Particles.CullRecords[batch.Block->Source], *batch.Block, *batch.Spawn);
				}
				for (ParticleCullSpan &span : ParticleSpans)
					settleSpan(span);
				for (ParticleStretch &stretch : Stretches)
					settleStretch(stretch);
				for (ParticleGroup &group : ParticleGroups)
					settleGroup(group);
			}
		}

		if (rebuildLayout) {
			SDL_UnmapGPUTransferBuffer(Device, Particles.WorkStaging);
			SDL_UnmapGPUTransferBuffer(Device, Particles.EmitWorkStaging);
		}
		Particles.BirthRows = refreshResident ? StageParticleBirths(view.ParticleBirths) : 0;
		if (refreshResident) {
			SDL_UnmapGPUTransferBuffer(Device, Particles.ParamStaging);
			SDL_UnmapGPUTransferBuffer(Device, Particles.CurveStaging);
		}
		Particles.WorkItems = written;
		Particles.WorkUpdates = rebuildLayout ? written : 0;
		Particles.EmitWorkItems = emitters;
		Particles.EmitWorkUpdates = rebuildLayout ? emitters : 0;
		Particles.ParamUpdates = params;
		Particles.CurveUpdates = curves;
		Particles.Delta = ParticleStepDelta(view.ParticleDelta, ActiveParticleWorld->CarriedDelta);

		// **Stepped in the frame command after staging**, because the destinations
		// this walk decided are what the step writes to. Queue order makes the
		// transparent draw see them without a second host submission.
		const ParticleDispatch dispatched = DispatchParticles(command, timingSlot);
		if (!dispatched.Succeeded) {
			ActiveParticleWorld->PreparedRevisionValid = false;
			ActiveParticleWorld->CarriedDelta = Particles.Delta;
			ActiveParticleWorld->PreparedRevision = view.ParticleRevision;
			std::fill(
				Particles.ParamRevision.begin(),
				Particles.ParamRevision.end(),
				ParticlePool::UNUPLOADED_REVISION
			);
			std::fill(
				Particles.CurveRevision.begin(),
				Particles.CurveRevision.end(),
				ParticlePool::UNUPLOADED_REVISION
			);
			return {};
		}
		Particles.SimulatedSeconds += std::max(static_cast<double>(Particles.Delta), 0.0);

		ActiveParticleWorld->PreparedFrame = FrameCounter;
		ActiveParticleWorld->PreparedRevision = view.ParticleRevision;
		ActiveParticleWorld->PreparedLayoutRevision = view.ParticleLayoutRevision;
		const bool planStands = narrow && touched.empty();
		if (!residentIncomplete) {
			if (planStands)
				ActiveParticleWorld->DrawPlanStamp.ResidentRevision = view.ParticleResidentRevision;
			ActiveParticleWorld->PreparedResidentRevision = view.ParticleResidentRevision;
		}
		if (refreshResident) {
			ActiveParticleWorld->PreparedSource = batches.data();
			ActiveParticleWorld->PreparedChange = change;
		}
		// A layout without all of them is made again. One that only waits for updates stands.
		ActiveParticleWorld->PreparedRevisionValid = !(leftOut && rebuildLayout);
		ActiveParticleWorld->ResidentRefreshPending =
			residentIncomplete && ActiveParticleWorld->PreparedRevisionValid;
		ActiveParticleWorld->PreparedCount = written;
		if (rebuildLayout) {
			ActiveParticleWorld->PreparedBatches.assign(batches.begin(), batches.end());
			ActiveParticleWorld->PreparedWorkBlocks.resize(batches.size());
			std::transform(
				batches.begin(),
				batches.end(),
				ActiveParticleWorld->PreparedWorkBlocks.begin(),
				ParticleWorkBlockOf
			);
		}
		if (refreshResident && !planStands) {
			// An incomplete resident refresh can change the prepared groups before
			// its public resident revision advances. Invalidate directly so a partial
			// plan is never reused for the larger prepared list.
			ActiveParticleWorld->DrawPlanStamp.Valid = false;
		}

		return {written, dispatched.Count};
	}

	SDL_GPUTextureSamplerBinding Renderer::Impl::LocalShadowAtlasBinding() const {
		const bool live = LocalShadowReads.Atlas.x > 0.5f && LocalShadowAtlas.IsValid();
		return SDL_GPUTextureSamplerBinding{
			live ? LocalShadowAtlas.Texture : FallbackTexture,
			ShadowSampler != nullptr ? ShadowSampler : Textures.Sampler()
		};
	}

	// Gives every run of a plan the share it loses, and makes neighbours that lose the same one
	// run again.
	void Renderer::Impl::ThinParticles(ParticleWorld &world) {
		const float ceiling = CoverCeiling(world.DrawScreens, MAXIMUM_PARTICLE_SCREENS, world.DrawScratch);
		size_t kept = 0;
		for (ParticleDrawGroup &plan : world.DrawGroups) {
			const size_t first = kept;
			for (size_t at = plan.FirstRun; at < size_t(plan.FirstRun) + plan.RunCount; at++) {
				ParticleDrawRun run = world.DrawRuns[at];
				run.Gone = ThinnedShare(world.DrawScreens[at], ceiling);
				world.Thinned += ThinnedCount(run.Count, run.Gone);
				if (kept > first) {
					ParticleDrawRun &last = world.DrawRuns[kept - 1];
					if (last.Gone == run.Gone && last.First + last.Count == run.First) {
						last.Count += run.Count;
						continue;
					}
				}
				world.DrawRuns[kept++] = run;
			}
			plan.FirstRun = static_cast<uint32_t>(first);
			plan.RunCount = static_cast<uint32_t>(kept - first);
		}
		world.DrawRuns.resize(kept);
	}

	void Renderer::Impl::TellOfThinning(ParticleWorld &world) {
		if (std::exchange(world.ToldOfThinning, true)) return;
		ENGINE_WARN(
			"particles: a view of '{}' covers itself with more than {} screens of flat particles or {} of "
			"meshes; those that cover the most are thinned out",
			world.Name.Text(),
			MAXIMUM_PARTICLE_SCREENS,
			MAXIMUM_MESH_PARTICLE_SCREENS
		);
	}

	bool Renderer::Impl::ParticlesInSight(std::span<const graph::Frustum> sights) const {
		if (ActiveParticleWorld == nullptr) return false;
		const ParticleWorld &world = *ActiveParticleWorld;
		const double seconds = world.Pool.SimulatedSeconds;
		const auto seen = [&](const auto &particles) {
			const core::AABB *const box = particles.At(seconds);
			return std::ranges::any_of(sights, [&](const graph::Frustum &sight) {
				return ParticleDrawVisible(box, sight);
			});
		};
		return std::ranges::any_of(world.PreparedGroups, [&](const ParticleGroup &group) {
			if (group.HasBounds && !seen(group)) return false;
			const auto spans = std::span(world.PreparedSpans).subspan(group.FirstSpan, group.SpanCount);
			return spans.empty() || std::ranges::any_of(spans, seen);
		});
	}

	uint32_t Renderer::Impl::DrawParticles(
		SDL_GPUCommandBuffer *command,
		SDL_GPURenderPass *pass,
		const glm::mat4 &viewProjection,
		const core::CFrame &eye,
		const scene::Viewer &viewer,
		uint64_t &triangles,
		uint32_t &particlesDrawn,
		uint32_t &culled,
		const LightUniforms &lights,
		WorldColourTarget target,
		TransparentLayerPhase layer,
		float captureCorner,
		bool underWater,
		const SceneBehind *behind,
		uint32_t pixelRows
	) {
		TargetPipeline selectedPipeline =
			target == WorldColourTarget::Hdr ? HdrParticlePipeline : ParticlePipeline;
		TargetPipeline selectedAdditive =
			target == WorldColourTarget::Hdr ? HdrAdditiveParticlePipeline : AdditiveParticlePipeline;
		if (layer == TransparentLayerPhase::Nearest) {
			selectedPipeline = selectedAdditive = ParticleLayerPipeline;
		} else if (layer == TransparentLayerPhase::Colour) {
			selectedPipeline = ParticleLayerColourPipeline;
			selectedAdditive = AdditiveParticleLayerColourPipeline;
		}
		if (selectedPipeline == nullptr || ActiveParticleWorld == nullptr ||
			ActiveParticleWorld->PreparedGroups.empty()) {
			return layer == TransparentLayerPhase::None ? DrawGpuParticleField(
															  command,
															  pass,
															  viewProjection,
															  eye,
															  viewer,
															  triangles,
															  particlesDrawn,
															  lights,
															  target,
															  captureCorner,
															  underWater
														  )
														: 0;
		}
		ENGINE_PROFILE_CAT("draw particles", core::ProfileCategory::Particles);
		const auto &ParticleGroups = ActiveParticleWorld->PreparedGroups;
		const auto &ParticleSpans = ActiveParticleWorld->PreparedSpans;
		const std::span<const render::ParticleBatch> batches = ActiveParticleWorld->PreparedBatches;

		// The camera's axes, once for the frame rather than once per group: a
		// billboard is turned by the same three vectors whatever emitter it came
		// from.
		const auto axis = [&eye](float x, float y, float z) {
			const core::Vector3 world = eye.VectorToWorldSpace(core::Vector3{x, y, z});
			return glm::vec4{world.X, world.Y, world.Z, 0.0f};
		};

		ParticleUniforms uniforms{};
		uniforms.ViewProjection = PassClip::OfScene(viewProjection);
		uniforms.CameraRight = axis(1.0f, 0.0f, 0.0f);
		uniforms.CameraUp = axis(0.0f, 1.0f, 0.0f);
		uniforms.WorldUp = glm::vec4(Place.Up(), 0.0f);

		// **The forward the shader wants points from the eye into the scene**, and
		// `CFrame`'s own forward is -Z - the engine's camera convention, which
		// `scene::NormalOf` states. Taken here rather than negated in the shader,
		// so the convention lives in one place.
		uniforms.CameraForward = axis(0.0f, 0.0f, -1.0f);
		// A lens turned any way scales what is up in the picture by the length of this row.
		const glm::vec3 up{viewProjection[0][1], viewProjection[1][1], viewProjection[2][1]};
		uniforms.Eye = {
			viewer.Position.X,
			viewer.Position.Y,
			viewer.Position.Z,
			0.5f * static_cast<float>(pixelRows) * glm::length(up)
		};

		SDL_GPUBufferBinding vertexBinding{};
		vertexBinding.buffer = ActiveParticleWorld->Buffer;
		vertexBinding.offset = 0;
		SDL_BindGPUVertexBuffers(pass, 0, &vertexBinding, 1);

		uint32_t draws = 0;
		TargetPipeline boundParticlePipeline;
		ParticleWorld &particleWorld = *ActiveParticleWorld;
		if (particleWorld.DrawGroups.size() != ParticleGroups.size() ||
			!particleWorld.DrawPlanStamp.Reusable(
				viewProjection,
				particleWorld.PreparedLayoutRevision,
				particleWorld.PreparedResidentRevision,
				particleWorld.Pool.SimulatedSeconds
			)) {
			ENGINE_PROFILE_CAT("particles.draw plan", core::ProfileCategory::Particles);
			ENGINE_DELTA("render.particles.draws.plan");
			const graph::Frustum frustum = graph::Frustum::FromViewProjection(viewProjection);
			const double simulatedSeconds = particleWorld.Pool.SimulatedSeconds;
			double rebuildAfter = std::numeric_limits<double>::infinity();
			particleWorld.DrawGroups.clear();
			particleWorld.DrawGroups.resize(ParticleGroups.size());
			particleWorld.DrawOrder.Reaches.assign(ParticleGroups.size(), {});
			particleWorld.DrawRuns.clear();
			particleWorld.DrawScreens.clear();
			particleWorld.Thinned = 0;

			// Only a picture that could have too many particles over each other is counted,
			// emitter by emitter.
			const CoverView cover(viewProjection);
			enum class Sight : uint8_t { None, Part, Whole };
			static thread_local std::vector<Sight> sights;
			sights.clear();
			float most = 0.0f;
			for (const ParticleGroup &group : ParticleGroups) {
				const bool flat = !batches[group.Batch].Solid();
				for (uint32_t offset = 0; offset < group.StretchCount; offset++) {
					const ParticleStretch &stretch =
						particleWorld.PreparedStretches[group.FirstStretch + offset];
					Sight sight = Sight::Part;
					if (const core::AABB *const box = stretch.At(simulatedSeconds); box != nullptr)
						sight = !frustum.Intersects(*box) ? Sight::None
								: frustum.Contains(*box)  ? Sight::Whole
														  : Sight::Part;
					sights.push_back(sight);
					if (flat && sight != Sight::None)
						most += cover.MostOf(
							static_cast<float>(stretch.Count), stretch.Area, stretch.Density, stretch.Clouds
						);
				}
			}
			const bool counted = most > MAXIMUM_PARTICLE_SCREENS;

			for (size_t groupIndex = 0; groupIndex < ParticleGroups.size(); groupIndex++) {
				const ParticleGroup &group = ParticleGroups[groupIndex];
				ParticleDrawGroup &plan = particleWorld.DrawGroups[groupIndex];
				plan.FirstRun = static_cast<uint32_t>(particleWorld.DrawRuns.size());
				rebuildAfter = std::min(rebuildAfter, group.Next(simulatedSeconds));
				if (group.HasBounds && !ParticleDrawVisible(group.At(simulatedSeconds), frustum)) {
					plan.Culled = group.Count;
					continue;
				}
				if (group.HasBounds && group.Cullable && simulatedSeconds >= group.CullableAfter &&
					!batches[group.Batch].Solid())
					particleWorld.DrawOrder.Reaches[groupIndex] =
						ParticleReach::Of(group.Bounds, viewer.Position);

				// The material box is a cheap reject. When it intersects, refine once at
				// emitter granularity and retain the folded runs until a host input changes.
				uint32_t runFirst = 0;
				uint32_t runCount = 0;
				const auto flushRun = [&]() {
					if (runCount != 0) {
						particleWorld.DrawRuns.push_back({runFirst, runCount});
						runCount = 0;
					}
				};
				const auto addSpan = [&](const ParticleCullSpan &span, bool shown) {
					rebuildAfter = std::min(rebuildAfter, span.Next(simulatedSeconds));
					if (!shown && !ParticleDrawVisible(span.At(simulatedSeconds), frustum)) {
						flushRun();
						plan.Culled += span.Count;
						return;
					}
					if (counted) {
						const ParticleCullRecord &record =
							particleWorld.Pool.CullRecords[batches[span.Batch].Index];
						if (simulatedSeconds < record.ElsewhereUntil)
							rebuildAfter = std::min(rebuildAfter, record.ElsewhereUntil);
						const ParticleCloud *const cloud =
							batches[group.Batch].Solid() ? nullptr : record.CloudAt(simulatedSeconds);
						particleWorld.DrawRuns.push_back({span.First, span.Count});
						particleWorld.DrawScreens.push_back(
							cloud != nullptr ? cover.ScreensOf(*cloud, span.Count, MAXIMUM_PARTICLE_SCREENS)
											 : 0.0f
						);
						return;
					}
					if (runCount == 0) {
						runFirst = span.First;
					} else if (runFirst + runCount != span.First) {
						flushRun();
						runFirst = span.First;
					}
					runCount += span.Count;
				};
				for (uint32_t at = group.FirstStretch; at < group.FirstStretch + group.StretchCount; at++) {
					const ParticleStretch &stretch = particleWorld.PreparedStretches[at];
					if (sights[at] == Sight::None) {
						flushRun();
						plan.Culled += stretch.Count;
						continue;
					}
					// Its spans lie one behind the other, so all of them are one run.
					if (sights[at] == Sight::Whole && !counted) {
						const uint32_t first = ParticleSpans[stretch.FirstSpan].First;
						if (runFirst + runCount != first) flushRun();
						if (runCount == 0) runFirst = first;
						runCount += stretch.Count;
						continue;
					}
					for (uint32_t offset = 0; offset < stretch.SpanCount; offset++)
						addSpan(ParticleSpans[stretch.FirstSpan + offset], sights[at] == Sight::Whole);
				}
				flushRun();
				if (group.SpanCount == 0) {
					particleWorld.DrawRuns.push_back({group.First, group.Count});
					if (counted) particleWorld.DrawScreens.push_back(0.0f);
				}
				plan.RunCount = static_cast<uint32_t>(particleWorld.DrawRuns.size()) - plan.FirstRun;
			}

			if (counted) ThinParticles(particleWorld);
			particleWorld.DrawOrder.Settle();

			particleWorld.DrawPlanStamp = {
				.ViewProjection = viewProjection,
				.LayoutRevision = particleWorld.PreparedLayoutRevision,
				.ResidentRevision = particleWorld.PreparedResidentRevision,
				.RebuildAfter = rebuildAfter,
				.Valid = true,
			};
		}

		// Two passes draw a transparent layer, and only one of them tells.
		if (particleWorld.Thinned > 0 && layer != TransparentLayerPhase::Nearest) {
			Count(RenderCounter::ParticlesThinned, particleWorld.Thinned);
			core::FrameGraph::Count(
				"particles thinned", core::ProfileCategory::Particles, double(particleWorld.Thinned)
			);
			TellOfThinning(particleWorld);
		}

		for (const uint32_t groupIndex : particleWorld.DrawOrder.Draws) {
			const ParticleGroup &group = ParticleGroups[groupIndex];
			const ParticleDrawGroup &plan = particleWorld.DrawGroups[groupIndex];
			const render::ParticleBatch &state = batches[group.Batch];
			// Drawn with the surfaces already, by `DrawMeshParticles`.
			if (state.Solid()) continue;
			culled += plan.Culled;
			if (plan.RunCount == 0) {
				continue;
			}

			// **Bound where the pipeline changes rather than once per group.** The
			// sort puts every blended group before every additive one, so that is
			// seldom: only a group far behind another goes before its turn.
			// A group with a `Content` hook draws through that shader's own
			// pipeline, in the transparent layer passes too. Groups sort by
			// shader, so a rebind happens only where the shader or blend changes.
			TargetPipeline wanted = state.Additive ? selectedAdditive : selectedPipeline;
			if (layer == TransparentLayerPhase::None) {
				if (const ContentVariant *content = ContentVariantFor(state.Shader, ActiveShaderOwner)) {
					wanted =
						content
							->Particle[(target == WorldColourTarget::Hdr ? 2 : 0) + (state.Additive ? 1 : 0)];
				}
			} else if (const ContentVariant *content = ContentLayerFor(state.Shader)) {
				const TargetPipeline &layered = content->Layer
													[layer == TransparentLayerPhase::Nearest ? 0
													 : state.Additive						 ? 2
																							 : 1];
				if (layered != nullptr) wanted = layered;
			}
			if (wanted == nullptr) {
				continue;
			}
			if (wanted != boundParticlePipeline) {
				BindPipeline(pass, wanted, PipelineFamily::Other, ActiveFormats);
				boundParticlePipeline = wanted;
			}

			uniforms.Options = glm::vec4{
				state.FlipbookSide <= 0.0f ? 1.0f : state.FlipbookSide,
				state.ZOffset,
				static_cast<float>(state.Orientation),
				particleWorld.DrawRuns[plan.FirstRun].Gone,
			};
			// The shader of a layer draws no halo, so its quads stay as small as the picture.
			uniforms.CameraUp.w = layer == TransparentLayerPhase::None && state.HaloStrength > 0.0f
									  ? std::max(state.HaloSize, 1.0f)
									  : 1.0f;
			SDL_PushGPUVertexUniformData(command, 0, &uniforms, sizeof(uniforms));

			const core::Name textureOwner = ParticleTextureOwner(
				state.Texture, ActiveContentOwner, state.SourceWorld, ActiveImageGraphWorld
			);
			SDL_GPUTexture *const texture = Textures.Find(state.Texture, textureOwner);
			const TextureChoice choice = ChooseTexture(
				texture != nullptr, state.Texture.IsValid(), Textures.Expecting(state.Texture, textureOwner)
			);
			SDL_GPUTexture *const sampled = choice == TextureChoice::Named	   ? texture
											: choice == TextureChoice::Missing ? Textures.Missing()
																			   : FallbackTexture;

			ParticleMaterial material{};
			material.Flags = glm::vec4{
				choice == TextureChoice::Named || choice == TextureChoice::Missing ? 1.0f : 0.0f,
				state.Additive ? 1.0f : std::clamp(state.LightEmission, 0.0f, 1.0f),
				std::clamp(state.LightInfluence, 0.0f, 1.0f),
				state.SoftParticles ? 1.0f : 0.0f,
			};
			material.Illumination =
				Ambient + OutdoorAmbient * Place.SkyHere() * 0.5f + Direct * Place.SunHere() * 0.5f;
			// An HDR target is tone mapped later, so its fog blends in working space
			// as the deferred and surface passes do; a display target takes it as authored.
			material.FogColour = FogColour;
			if (target == WorldColourTarget::Hdr) {
				material.FogColour = glm::vec4{
					WorkingFromDisplay(FogColour.r),
					WorkingFromDisplay(FogColour.g),
					WorkingFromDisplay(FogColour.b),
					1.0f
				};
			}
			material.Fog = glm::vec4{
				FogRangeOf(FogStart, FogEnd, HazeDistance, viewer.Back),
				static_cast<float>(state.Effect),
				static_cast<float>(std::fmod(AnimationSeconds, 1000.0))
			};
			material.Eye = glm::vec4{viewer.Position.X, viewer.Position.Y, viewer.Position.Z, captureCorner};
			if (behind != nullptr && state.DepthFade > 0.0f) {
				material.Ahead = behind->Ahead;
				material.Fade = glm::vec4{1.0f / state.DepthFade, behind->TexelsPerPixel, 0.0f};
			}
			material.Fade.w = state.HaloStrength;
			SDL_PushGPUFragmentUniformData(command, 0, &material, sizeof(material));
			// Local lights and their shadow atlas sit after the transparent
			// layer's capture block and samplers when those are bound.
			const uint32_t lightSlot = layer == TransparentLayerPhase::None ? 1 : 2;
			SDL_PushGPUFragmentUniformData(command, lightSlot, &lights, sizeof(lights));
			SDL_PushGPUFragmentUniformData(
				command, lightSlot + 1, &LocalShadowReads, sizeof(LocalShadowReads)
			);

			// **The fallback is bound rather than the sampler left unbound**,
			// which is the rule `DrawSlots` follows: a shader declares a sampler
			// whether or not a draw has a texture for it, and leaving it unbound
			// is a validation error on some drivers and a read of whatever was
			// there on others. The uniform above decides whether it is used.
			SDL_GPUTextureSamplerBinding binding{};
			binding.texture = sampled;
			binding.sampler = Textures.Sampler();
			SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1);
			const SDL_GPUTextureSamplerBinding shadowAtlas = LocalShadowAtlasBinding();
			SDL_BindGPUFragmentSamplers(pass, layer == TransparentLayerPhase::None ? 1 : 3, &shadowAtlas, 1);
			if (layer == TransparentLayerPhase::None) {
				const SDL_GPUTextureSamplerBinding depth{
					behind != nullptr ? behind->LinearDepth : FallbackTexture, Textures.PixelSampler()
				};
				SDL_BindGPUFragmentSamplers(pass, 2, &depth, 1);
			}

			// Four vertices a particle, as a strip. `first_instance` selects each
			// surviving contiguous slice of the shared buffer.
			for (uint32_t offset = 0; offset < plan.RunCount; offset++) {
				const ParticleDrawRun &run = particleWorld.DrawRuns[plan.FirstRun + offset];
				if (run.Gone != uniforms.Options.w) {
					uniforms.Options.w = run.Gone;
					SDL_PushGPUVertexUniformData(command, 0, &uniforms, sizeof(uniforms));
				}
				SDL_DrawGPUPrimitives(pass, 4, run.Count, 0, run.First);
				draws++;
				triangles += static_cast<uint64_t>(run.Count) * 2;
				const uint32_t thinned = ThinnedCount(run.Count, run.Gone);
				particlesDrawn += run.Count - thinned;
				culled += thinned;
			}

			// **Two triangles a particle, counted above.** A four-vertex strip is
			// two triangles and `run.Count` of them are drawn, so this is the
			// whole arithmetic. Before it was added, the
			// omission read as a broken renderer rather than as a missing sum. A
			// frame drawing half a million particle quads reported "108
			// triangle(s)", which is a number small enough to look like nothing
			// had been submitted; the particles were on screen the whole time.
		}

		if (layer == TransparentLayerPhase::None) {
			draws += DrawGpuParticleField(
				command,
				pass,
				viewProjection,
				eye,
				viewer,
				triangles,
				particlesDrawn,
				lights,
				target,
				captureCorner,
				underWater
			);
		}
		return draws;
	}

	bool Renderer::Impl::ReserveGpuParticleField(uint32_t count) {
		GpuParticleFieldWorld &field = *ActiveGpuParticleFieldWorld;
		if (count == field.Capacity && field.States != nullptr) return true;
		if (test_support::ParticleFieldAllocationFailure.Consume()) {
			ENGINE_WARN("GPU particle field test fault rejected {} rows", count);
			return false;
		}

		SDL_GPUBufferCreateInfo info{};
		info.usage = SDL_GPU_BUFFERUSAGE_VERTEX | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ |
					 SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
		info.size = count * static_cast<uint32_t>(sizeof(glm::vec4) * 2);
		SDL_GPUBuffer *replacement = gpu::CreateBuffer(Device, &info);
		if (replacement == nullptr) {
			ENGINE_WARN(
				"GPU particle field keeps {} rows after {}-row allocation failed: {}",
				field.ActiveCount,
				count,
				SDL_GetError()
			);
			return false;
		}
		if (field.States != nullptr) gpu::ReleaseBuffer(Device, field.States);
		field.States = replacement;
		field.Capacity = count;
		field.ActiveCount = count;
		field.ResetPending = true;
		return true;
	}

	Renderer::Impl::GpuParticleFieldPreparation Renderer::Impl::PrepareGpuParticleFields(
		const View &view,
		const scene::WorldLighting &lighting,
		SDL_GPUCommandBuffer *command,
		uint32_t timingSlot
	) {
		ActiveGpuParticleFieldIndices.clear();
		ActiveGpuParticleFieldWorld = nullptr;
		const uint64_t owner = view.ParticleWorldName.IsValid() ? view.ParticleWorld : view.World;
		const auto name = view.ParticleWorldName.IsValid() ? view.ParticleWorldName : view.WorldName;
		// Replaced sources retire their pools. Weather emission uses the bounded
		// camera slot; ordinary authored fields remain shared by every world view.
		std::erase_if(GpuParticleFieldWorlds, [&](GpuParticleFieldWorld &state) {
			if (state.Id != owner || state.Name != name || (state.Weather && state.ViewSlot != view.Slot))
				return false;
			const bool retained = state.Weather
									  ? std::any_of(
											view.WeatherParticles.begin(),
											view.WeatherParticles.end(),
											[&](const auto &packet) { return packet.Source == state.Source; }
										)
									  : view.GpuParticles && view.GpuParticles->Source == state.Source;
			if (retained) return false;
			if (state.States) gpu::ReleaseBuffer(Device, state.States);
			if (state.Samples) gpu::ReleaseBuffer(Device, state.Samples);
			if (state.SampleTransfer) gpu::ReleaseTransferBuffer(Device, state.SampleTransfer);
			if (state.Precipitation) gpu::ReleaseBuffer(Device, state.Precipitation);
			return true;
		});
		GpuParticleFieldPreparation prepared;
		const auto collect = [&](const GpuParticleFieldView &packet, bool weather) {
			const auto field = PrepareGpuParticleField(view, lighting, packet, weather, command, timingSlot);
			prepared.Dispatches += field.Dispatches;
			if (ActiveGpuParticleFieldWorld != nullptr && ActiveGpuParticleFieldWorld->States != nullptr) {
				ActiveGpuParticleFieldIndices.push_back(
					static_cast<size_t>(ActiveGpuParticleFieldWorld - GpuParticleFieldWorlds.data())
				);
				prepared.Count += ActiveGpuParticleFieldWorld->ActiveCount;
			}
		};
		if (view.GpuParticles) collect(*view.GpuParticles, false);
		for (const auto &packet : view.WeatherParticles)
			collect(packet, true);
		ActiveGpuParticleFieldWorld = ActiveGpuParticleFieldIndices.empty()
										  ? nullptr
										  : &GpuParticleFieldWorlds[ActiveGpuParticleFieldIndices.front()];
		return prepared;
	}

	bool Renderer::Impl::PrepareLocalPrecipitation(
		const View &view,
		const scene::Environment &environment,
		const GpuParticleFieldView &source,
		SDL_GPUCommandBuffer *command,
		GpuParticleFieldWorld &state,
		LocalPrecipitationUniforms &uniforms,
		GpuParticleFieldPreparation &prepared
	) {
		const auto &fall = source.Precipitation;
		const core::Vector3 &wind = fall.PathWindMetresPerSecond;
		if (fall.Even) {
			uniforms.Map.Origin = {fall.Rates.X, fall.Rates.Y, fall.Rates.Z, 0};
			uniforms.Map.Shape = {wind.X, wind.Y, wind.Z, 1};
		} else if (!PreparePrecipitationMap(view, environment, source, command, state, uniforms, prepared))
			return false;
		uniforms.Rates = {fall.BoundMillimetresPerHour, fall.Scale, 0, 0};
		uniforms.PathWind = {wind.X, wind.Y, wind.Z, 0};
		const auto firstOf = [&](uint32_t layer) {
			const auto &samples = state.Field.SpawnSamples;
			return static_cast<uint32_t>(
				std::ranges::lower_bound(samples, layer, {}, &scene::GpuParticleSpawnSample::Layer) -
				samples.begin()
			);
		};
		uniforms.Paths = {firstOf(1), firstOf(2), fall.AuthoredSamples ? 1u : 0u, fall.SizedStones ? 1u : 0u};
		return true;
	}

	bool Renderer::Impl::PreparePrecipitationMap(
		const View &view,
		const scene::Environment &environment,
		const GpuParticleFieldView &source,
		SDL_GPUCommandBuffer *command,
		GpuParticleFieldWorld &state,
		LocalPrecipitationUniforms &uniforms,
		GpuParticleFieldPreparation &prepared
	) {
		const WeatherPhysicalOwner *physical = nullptr;
		if (environment.Weather.Mode == scene::WeatherMode::Stateful) {
			const uint64_t recipe = WeatherPhysicalSignature(
				environment, view.WeatherSimulationLayer, view.WeatherTerrainRevision
			);
			for (const auto &owner : WeatherPhysicalOwners)
				if (owner->World == view.World && owner->PhysicalRecipeSignature == recipe)
					physical = owner.get();
		}
		const auto plan = PlanPrecipitationMap(environment, physical, source.Frame, source.Field.HalfExtent);
		if (!plan) return false;
		if (state.Precipitation == nullptr) {
			SDL_GPUBufferCreateInfo info{};
			info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
			info.size = PRECIPITATION_MAP_BYTES;
			state.Precipitation = gpu::CreateBuffer(Device, &info);
			state.PrecipitationSignature = 0;
		}
		if (state.PrecipitationSignature != plan->Signature) {
			if (!RecordPrecipitationMap(
					command, WeatherPrecipitationCompute, state.Precipitation, state.Samples, *plan
				))
				return false;
			state.PrecipitationSignature = plan->Signature;
			state.SubmissionPending = true;
			++prepared.Dispatches;
		}
		uniforms.Map = plan->Uniforms.Map;
		return true;
	}

	Renderer::Impl::GpuParticleFieldPreparation Renderer::Impl::PrepareGpuParticleField(
		const View &view,
		const scene::WorldLighting &lighting,
		const GpuParticleFieldView &source,
		bool weather,
		SDL_GPUCommandBuffer *command,
		uint32_t timingSlot
	) {
		ENGINE_PROFILE_CAT("gpu particle field", core::ProfileCategory::Particles);
		ActiveGpuParticleFieldWorld = nullptr;
		if (!source.Field.Enabled || source.Field.SpawnSamples.empty() || command == nullptr ||
			GpuParticleFieldStep == nullptr)
			return {};
		ActiveGpuParticleFieldWorld = &GpuParticleFieldWorldFor(
			view.ParticleWorldName.IsValid() ? view.ParticleWorld : view.World,
			view.ParticleWorldName.IsValid() ? view.ParticleWorldName : view.WorldName,
			source.Source,
			weather,
			weather ? view.Slot : 0u
		);
		auto &state = *ActiveGpuParticleFieldWorld;
		const bool definitionCurrent =
			state.DefinitionValid && source.Source != ecs::NULL_ENTITY && source.DefinitionRevision != 0 &&
			state.DefinitionSource == source.Source && state.DefinitionRevision == source.DefinitionRevision;
		if (!definitionCurrent && !scene::ValidGpuParticleField(source.Field)) {
			ActiveGpuParticleFieldWorld = nullptr;
			return {};
		}
		state.Lighting = lighting;
		state.Effect = source.Effect;
		state.Shader = source.Shader;
		// Cameras in one world consume its shared field snapshot. Validate
		// manual or changed packets first, then apply the world's delta once.
		if (state.PreparedFrame == FrameCounter) return {};
		const uint32_t requested = scene::NormalizeGpuParticleCount(source.Field.RequestedCount);
		if ((state.States == nullptr || state.RequestedCount != requested) &&
			!ReserveGpuParticleField(requested))
			return {};
		const bool samplesChanged =
			state.SamplesDirty || state.Samples == nullptr ||
			(!definitionCurrent && state.Field.SpawnSamples != source.Field.SpawnSamples);
		const bool definitionChanged =
			!state.DefinitionValid || samplesChanged || state.Fall != source.Precipitation ||
			(!definitionCurrent &&
			 (state.Field.Enabled != source.Field.Enabled || state.Field.Layers != source.Field.Layers ||
			  state.Field.RequestedCount != source.Field.RequestedCount ||
			  state.Field.Seed != source.Field.Seed || state.Field.HalfExtent != source.Field.HalfExtent ||
			  state.Field.VelocityResponse != source.Field.VelocityResponse ||
			  state.Field.Styles != source.Field.Styles));
		const auto sameFrame = [](const core::CFrame &a, const core::CFrame &b) {
			return a.Position == b.Position && a.Rotation() == b.Rotation();
		};
		const auto &oldForce = state.ForceField;
		const auto &force = source.ForceField;
		const bool poseChanged =
			!sameFrame(state.Frame, source.Frame) || !sameFrame(oldForce.Frame, force.Frame) ||
			oldForce.Source != force.Source || oldForce.Vector != force.Vector ||
			oldForce.HalfExtent != force.HalfExtent || oldForce.Axis != force.Axis ||
			oldForce.Radial != force.Radial || oldForce.Tangential != force.Tangential ||
			oldForce.Falloff != force.Falloff || oldForce.LocalSpace != force.LocalSpace ||
			oldForce.TwoDimensional != force.TwoDimensional;
		if (samplesChanged) {
			core::ByteWriter writer;
			for (const auto &sample : source.Field.SpawnSamples) {
				writer.WriteFloat(sample.Position.X);
				writer.WriteFloat(sample.Position.Y);
				writer.WriteFloat(sample.Position.Z);
				writer.WriteFloat(sample.Lifetime);
				writer.WriteFloat(sample.Velocity.X);
				writer.WriteFloat(sample.Velocity.Y);
				writer.WriteFloat(sample.Velocity.Z);
				writer.WriteUInt32(sample.Layer);
			}
			const uint32_t bytes = static_cast<uint32_t>(writer.Bytes().size());
			SDL_GPUBufferCreateInfo info{};
			info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
			info.size = bytes;
			SDL_GPUTransferBufferCreateInfo transfer{};
			transfer.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
			transfer.size = bytes;
			auto *replacement = gpu::CreateBuffer(Device, &info);
			auto *staging = gpu::CreateTransferBuffer(Device, &transfer);
			if (replacement == nullptr || staging == nullptr) {
				if (replacement) gpu::ReleaseBuffer(Device, replacement);
				if (staging) gpu::ReleaseTransferBuffer(Device, staging);
				return {};
			}
			void *mapped = SDL_MapGPUTransferBuffer(Device, staging, false);
			if (mapped == nullptr) {
				gpu::ReleaseBuffer(Device, replacement);
				gpu::ReleaseTransferBuffer(Device, staging);
				return {};
			}
			std::memcpy(mapped, writer.Bytes().data(), bytes);
			SDL_UnmapGPUTransferBuffer(Device, staging);
			auto *copy = SDL_BeginGPUCopyPass(command);
			if (copy == nullptr) {
				gpu::ReleaseBuffer(Device, replacement);
				gpu::ReleaseTransferBuffer(Device, staging);
				return {};
			}
			const SDL_GPUTransferBufferLocation input{staging, 0};
			const SDL_GPUBufferRegion output{replacement, 0, bytes};
			gpu::UploadBuffer(copy, &input, &output, false, "particle spawn samples");
			Count(RenderCounter::GpuParticleFieldSampleUploadBytes, bytes);
			SDL_EndGPUCopyPass(copy);
			if (state.Samples) gpu::ReleaseBuffer(Device, state.Samples);
			if (state.SampleTransfer) gpu::ReleaseTransferBuffer(Device, state.SampleTransfer);
			state.SamplesDirty = false;
			state.SampleUploadPending = true;
			state.Samples = replacement;
			state.SampleTransfer = staging;
			state.SampleCapacity = static_cast<uint32_t>(source.Field.SpawnSamples.size());
			// Generated paths differ only in where they start and how far they are clear, and a drop
			// takes one when it starts again. Laying the population out afresh would hold the rain
			// still for as long as anything under it moves.
			const bool generatedRain =
				source.Precipitation.BoundMillimetresPerHour > 0 && !source.Precipitation.AuthoredSamples;
			if (!weather || !generatedRain) state.ResetPending = true;
		}
		if (state.Seed != source.Field.Seed || state.Layers != source.Field.Layers) state.ResetPending = true;
		state.RequestedCount = requested;
		state.Seed = source.Field.Seed;
		state.Layers = source.Field.Layers;
		if (definitionChanged) {
			state.Field = source.Field;
			Count(
				RenderCounter::GpuParticleFieldSamplePrepareBytes,
				source.Field.SpawnSamples.size() * sizeof(scene::GpuParticleSpawnSample)
			);
		}
		state.Fall = source.Precipitation;
		state.DefinitionSource = source.Source;
		state.DefinitionRevision = source.DefinitionRevision;
		state.DefinitionValid = true;
		state.Frame = source.Frame;
		state.ForceField = source.ForceField;
		const auto &weatherClock = lighting.EnvironmentState.Clock;
		const float deltaSeconds =
			weather && (weatherClock.Paused || weatherClock.WorldPaused || weatherClock.TimeScaleQ16 == 0)
				? 0.0f
				: std::clamp(view.ParticleDelta, 0.0f, 1.0f);
		GpuParticleFieldPreparation prepared;
		LocalPrecipitationUniforms local;
		const bool followsWeather = weather && source.Precipitation.BoundMillimetresPerHour > 0;
		// Until the weather's field exists on the device there is nothing to draw of it.
		if (followsWeather && !PrepareLocalPrecipitation(
								  view, lighting.EnvironmentState, source, command, state, local, prepared
							  )) {
			ActiveGpuParticleFieldWorld = nullptr;
			return {};
		}
		// Weather rain lands on the world's rain map and splashes there.
		RainResources &rain = RainState();
		const RainWorld *rainWorld = nullptr;
		if (weather)
			if (const auto found = rain.Worlds.find(view.World);
				found != rain.Worlds.end() && found->second.Valid)
				rainWorld = &found->second;
		// Laid out before there was a map of this place, everything falls down the few paths that are
		// known to be clear, and snow would for half a minute. Lay it out again over the open ground,
		// in two frames: the step right after a first map was seen to find no open ground on it.
		// Even weather is spread without a map and only hidden by it.
		if (followsWeather && !source.Precipitation.Even && !source.Precipitation.AuthoredSamples &&
			rainWorld != nullptr && rainWorld->ArrivedFrame + 1 >= state.PreparedFrame)
			state.ResetPending = true;
		// Zero time still applies changed bounds, samples and reset requests.
		// Only an initialized, identical paused population can skip its dispatch.
		if (!state.ResetPending && !definitionChanged && !poseChanged && deltaSeconds <= 0 &&
			prepared.Dispatches == 0) {
			state.PreparedFrame = FrameCounter;
			return {};
		}
		// The weather of a flat world leaves its origin at zero: it keeps the world's still.
		if (const auto moved = world::MoveBetween(state.Origin, source.Origin);
			moved && *moved != core::Vector3{} && !state.ResetPending) {
			// Two vec4 a particle, its place first.
			if (!MoveResidentRows(command, state.States, {state.ActiveCount, 8, 0}, *moved)) return {};
			state.SubmissionPending = true;
			++prepared.Dispatches;
		}
		state.Origin = source.Origin;
		const auto turn = source.Frame.Rotation();
		const auto fieldTurn = source.ForceField.Frame.Rotation();
		const auto vector = [](core::Vector3 value, float w) {
			return glm::vec4{value.X, value.Y, value.Z, w};
		};
		const uint32_t flags = (source.ForceField.Source != ecs::NULL_ENTITY ? 1u : 0u) |
							   (source.ForceField.LocalSpace ? 2u : 0u) |
							   (source.ForceField.TwoDimensional ? 4u : 0u);
		GpuParticleFieldUniforms uniforms{
			vector(source.Frame.Position, deltaSeconds),
			{turn.x, turn.y, turn.z, turn.w},
			vector(source.Field.HalfExtent, source.Field.VelocityResponse),
			{state.ActiveCount, state.Seed, state.ResetPending ? 1u : 0u, state.Layers},
			{state.SampleCapacity,
			 followsWeather ? PARTICLES_WEATHER_MAP
			 : weather		? PARTICLES_WEATHER_SAMPLES
							: PARTICLES_GENERIC,
			 0u,
			 0u},
			{vector(source.Field.Styles[0].Acceleration, 0),
			 vector(source.Field.Styles[1].Acceleration, 0),
			 vector(source.Field.Styles[2].Acceleration, 0)},
			vector(source.ForceField.Frame.Position, source.ForceField.Falloff),
			{fieldTurn.x, fieldTurn.y, fieldTurn.z, fieldTurn.w},
			vector(source.ForceField.Vector, static_cast<float>(flags)),
			vector(source.ForceField.HalfExtent, source.ForceField.Radial),
			vector(source.ForceField.Axis, source.ForceField.Tangential),
			{},
			{},
			{},
			local
		};
		uniforms.VortexState = {
			float(source.VortexCount), source.VortexScale, float(static_cast<uint8_t>(source.Vortex)), 0
		};
		for (uint32_t index = 0; index < source.VortexCount; ++index)
			uniforms.Vortices[index] = VortexUniformOf(source.Vortices[index]);
		SDL_GPUBuffer *splashes = rain.EnsureSplashes(command);
		if (rainWorld != nullptr && splashes != nullptr) {
			uniforms.RainMap = rainWorld->Rows;
			uniforms.RainState =
				glm::vec4{0.0f, 0.0f, 1.0f / float(RAIN_MAP_RESOLUTION), rainWorld->DepthUnitsPerMetre};
			// The rain's splashes this step, at its rate over the disc they land in.
			const float area = 3.14159265f * RAIN_SPLASH_RADIUS_METRES * RAIN_SPLASH_RADIUS_METRES;
			const float perMillimetre = RAIN_SPLASHES_PER_SQUARE_METRE * area * deltaSeconds /
										scene::RAIN_REFERENCE_MILLIMETRES_PER_HOUR;
			// Local rain thins splashes spawned for the heaviest rain there may be.
			const float rate = followsWeather ? source.Precipitation.BoundMillimetresPerHour /
													std::max(source.Precipitation.Scale, 0.001f)
											  : view.RainMillimetresPerHour;
			const float spawned = std::min(
				std::floor(rate * perMillimetre), float(std::min(state.ActiveCount, RAIN_SPLASH_CAPACITY / 4))
			);
			if (perMillimetre > 0) uniforms.Local.Rates.z = spawned / perMillimetre;
			if (source.Precipitation.Even) {
				// The disc stays about the eye, however far its box is behind.
				const core::Vector3 about = source.Frame.PointToObjectSpace(rainWorld->Centre);
				uniforms.Samples.z = std::bit_cast<uint32_t>(about.X);
				uniforms.Samples.w = std::bit_cast<uint32_t>(about.Z);
			}
			uniforms.Splash = glm::vec4{
				float(RAIN_SPLASH_CAPACITY),
				RAIN_SPLASH_RADIUS_METRES,
				float(std::fmod(AnimationSeconds, 1000.0)),
				spawned
			};
		}
		std::array<SDL_GPUStorageBufferReadWriteBinding, 2> outputs{};
		outputs[0].buffer = state.States;
		outputs[1].buffer = splashes;
		static const core::Name name("gpu-particle-field");
		const uint32_t opened = timingSlot < VulkanTimestamps::SLOTS && PassMarksWanted()
									? Timestamps.Mark(command)
									: VulkanTimestamps::MARKS;
		if (splashes == nullptr) return {};
		auto *pass = SDL_BeginGPUComputePass(command, nullptr, 0, outputs.data(), 2);
		if (pass == nullptr) return {};
		SDL_BindGPUComputePipeline(pass, GpuParticleFieldStep);
		const SDL_GPUTextureSamplerBinding rainMap{
			rainWorld != nullptr && rainWorld->Depth != nullptr ? rainWorld->Depth : FallbackTexture,
			Textures.Sampler()
		};
		SDL_BindGPUComputeSamplers(pass, 0, &rainMap, 1);
		const std::array inputs{
			state.Samples,
			followsWeather && state.Precipitation != nullptr ? state.Precipitation : state.Samples
		};
		SDL_BindGPUComputeStorageBuffers(pass, 0, inputs.data(), static_cast<uint32_t>(inputs.size()));
		SDL_PushGPUComputeUniformData(command, 0, &uniforms, sizeof(uniforms));
		SDL_DispatchGPUCompute(pass, (state.ActiveCount + 255u) / 256u, 1, 1);
		SDL_EndGPUComputePass(pass);
		if (timingSlot < VulkanTimestamps::SLOTS && PassMarksWanted()) {
			const uint32_t closed = Timestamps.Mark(command);
			if (opened < VulkanTimestamps::MARKS && closed < VulkanTimestamps::MARKS)
				PendingMarks[timingSlot].push_back({name, opened, closed, Recorder.Source()});
		}
		state.ResetPending = false;
		state.SubmissionPending = true;
		state.PreparedFrame = FrameCounter;
		++prepared.Dispatches;
		return prepared;
	}

	uint32_t Renderer::Impl::DrawGpuParticleField(
		SDL_GPUCommandBuffer *command,
		SDL_GPURenderPass *pass,
		const glm::mat4 &viewProjection,
		const core::CFrame &eye,
		const scene::Viewer &viewer,
		uint64_t &triangles,
		uint32_t &particlesDrawn,
		const LightUniforms &lights,
		WorldColourTarget target,
		float captureCorner,
		bool underWater
	) {
		uint32_t draws = 0;
		bool weather = false;
		for (const size_t index : ActiveGpuParticleFieldIndices) {
			ActiveGpuParticleFieldWorld = &GpuParticleFieldWorlds[index];
			// Rain ends at the surface, and an eye below it has none in front of it.
			if (underWater && ActiveGpuParticleFieldWorld->Weather) continue;
			weather = weather || ActiveGpuParticleFieldWorld->Weather;
			draws += DrawOneGpuParticleField(
				command,
				pass,
				viewProjection,
				eye,
				viewer,
				triangles,
				particlesDrawn,
				lights,
				target,
				captureCorner
			);
		}
		if (weather && Rain && pass != nullptr) draws += DrawRainSplashes(command, pass, viewProjection, eye);
		return draws;
	}

	uint32_t Renderer::Impl::DrawOneGpuParticleField(
		SDL_GPUCommandBuffer *command,
		SDL_GPURenderPass *pass,
		const glm::mat4 &viewProjection,
		const core::CFrame &eye,
		const scene::Viewer &viewer,
		uint64_t &triangles,
		uint32_t &particlesDrawn,
		const LightUniforms &lights,
		WorldColourTarget target,
		float captureCorner
	) {
		if (ActiveGpuParticleFieldWorld == nullptr || ActiveGpuParticleFieldWorld->States == nullptr ||
			pass == nullptr)
			return 0;
		auto &state = *ActiveGpuParticleFieldWorld;
		TargetPipeline pipeline =
			target == WorldColourTarget::Hdr ? HdrGpuParticleFieldPipeline : GpuParticleFieldPipeline;
		// A field with a `Content` hook draws through that shader's program.
		if (const ContentVariant *content = ContentVariantFor(state.Shader, ActiveShaderOwner))
			pipeline = content->Field[target == WorldColourTarget::Hdr ? 1 : 0];
		if (pipeline == nullptr) return 0;
		BindPipeline(pass, pipeline, PipelineFamily::Other, ActiveFormats);
		const SDL_GPUBufferBinding states{state.States, 0};
		SDL_BindGPUVertexBuffers(pass, 0, &states, 1);
		const auto right = eye.VectorToWorldSpace({1, 0, 0}), up = eye.VectorToWorldSpace({0, 1, 0}),
				   forward = eye.VectorToWorldSpace({0, 0, -1});
		struct FieldVertexUniforms {
			PassClip ViewProjection;
			glm::vec4 CameraRight, CameraUp, CameraForward, Centre, Options;
			std::array<glm::vec4, 3> Colours;
			glm::vec4 Sizes;
		};
		const auto vector = [](core::Vector3 value, float w) {
			return glm::vec4{value.X, value.Y, value.Z, w};
		};
		const auto colour = [](const scene::GpuParticleStyle &style) {
			return glm::vec4{style.Colour.R, style.Colour.G, style.Colour.B, style.Alpha};
		};
		FieldVertexUniforms uniforms{
			PassClip::OfScene(viewProjection),
			vector(right, 0),
			vector(up, 0),
			vector(forward, 0),
			vector(state.Frame.Position, state.Field.HalfExtent.Magnitude()),
			{0, static_cast<float>(state.Layers), state.Weather ? 1.0f : 0.0f, state.Weather ? 128.0f : 0.0f},
			{colour(state.Field.Styles[0]), colour(state.Field.Styles[1]), colour(state.Field.Styles[2])},
			{state.Field.Styles[0].Size, state.Field.Styles[1].Size, state.Field.Styles[2].Size, 0}
		};
		struct FieldMaterial {
			glm::vec4 Flags, Illumination, FogColour, Fog, Eye;
		};
		const scene::WorldLighting lighting = LightingHere(state.Lighting, Place);
		FieldMaterial material{
			{0, 0, .75f, 1},
			{lighting.Ambient.R + lighting.OutdoorAmbient.R * .5f + lighting.Direct.R * .5f,
			 lighting.Ambient.G + lighting.OutdoorAmbient.G * .5f + lighting.Direct.G * .5f,
			 lighting.Ambient.B + lighting.OutdoorAmbient.B * .5f + lighting.Direct.B * .5f,
			 1},
			target == WorldColourTarget::Hdr
				? glm::vec4{WorkingFromDisplay(lighting.FogColor.R),
							WorkingFromDisplay(lighting.FogColor.G),
							WorkingFromDisplay(lighting.FogColor.B),
							1}
				: glm::vec4{lighting.FogColor.R, lighting.FogColor.G, lighting.FogColor.B, 1},
			// z: the field's grade. w: the clock its grain moves on.
			{FogRangeOf(lighting.FogStart, lighting.FogEnd, lighting.HazeDistance, viewer.Back),
			 static_cast<float>(state.Effect),
			 static_cast<float>(std::fmod(AnimationSeconds, 1000.0))},
			// w: a capture atlas cell's corner, for the grade's pixel.
			vector(viewer.Position, captureCorner)
		};
		SDL_PushGPUFragmentUniformData(command, 0, &material, sizeof(material));
		SDL_PushGPUFragmentUniformData(command, 1, &lights, sizeof(lights));
		SDL_PushGPUFragmentUniformData(command, 2, &LocalShadowReads, sizeof(LocalShadowReads));
		const std::array bindings{
			SDL_GPUTextureSamplerBinding{FallbackTexture, Textures.Sampler()}, LocalShadowAtlasBinding()
		};
		SDL_BindGPUFragmentSamplers(pass, 0, bindings.data(), static_cast<uint32_t>(bindings.size()));
		uint32_t drawBudget = std::min(GpuParticleFieldDrawBudget(state.ActiveCount) * 2, state.ActiveCount);
		// Less rain than the population can stand for is fewer drops, each as plain as any other.
		if (state.Fall.Particles > 0) drawBudget = std::min(drawBudget, state.Fall.Particles);
		if (drawBudget == 0) return 0;
		// Depth slices bound draw traffic without sorting or copying the full population.
		// Each goes over all particles, which is most of what rain costs. Drops of one colour under a
		// planet's clouds look the same in any order and are drawn at once.
		const uint32_t slices = state.Fall.Even ? 1 : 12;
		for (uint32_t slice = slices; slice-- > 0;) {
			uniforms.Options.x = state.Fall.Even ? -1.0f : static_cast<float>(slice);
			SDL_PushGPUVertexUniformData(command, 0, &uniforms, sizeof(uniforms));
			SDL_DrawGPUPrimitives(pass, 4, drawBudget, 0, 0);
		}
		particlesDrawn += drawBudget * slices;
		triangles += static_cast<uint64_t>(drawBudget) * slices * 2;
		return slices;
	}

	void Renderer::Impl::ReleaseGpuParticleField() {
		for (GpuParticleFieldWorld &field : GpuParticleFieldWorlds) {
			if (field.States != nullptr) gpu::ReleaseBuffer(Device, field.States);
			if (field.Samples != nullptr) gpu::ReleaseBuffer(Device, field.Samples);
			if (field.SampleTransfer != nullptr) gpu::ReleaseTransferBuffer(Device, field.SampleTransfer);
			if (field.Precipitation != nullptr) gpu::ReleaseBuffer(Device, field.Precipitation);
		}
		GpuParticleFieldWorlds.clear();
		ActiveGpuParticleFieldIndices.clear();
		ActiveGpuParticleFieldWorld = nullptr;
		if (GpuParticleFieldStep != nullptr) SDL_ReleaseGPUComputePipeline(Device, GpuParticleFieldStep);
		GpuParticleFieldStep = nullptr;
		Graphics.Release(GpuParticleFieldPipeline);
		Graphics.Release(HdrGpuParticleFieldPipeline);
	}

	bool Renderer::Impl::ReserveRibbons(uint32_t count) {
		if (count <= RibbonCapacity) {
			return true;
		}

		// Powers of two from 1024, which is about sixty beams' worth. Smaller
		// than the particle buffer's floor because a ribbon count is bounded by
		// how many beams an author placed rather than by a rate.
		uint32_t capacity = RibbonCapacity == 0 ? 1024 : RibbonCapacity;
		while (capacity < count) {
			capacity *= 2;
		}

		RibbonsHeld.Forget();
		if (RibbonBuffer != nullptr) {
			gpu::ReleaseBuffer(Device, RibbonBuffer);
		}
		if (RibbonTransfer != nullptr) {
			gpu::ReleaseTransferBuffer(Device, RibbonTransfer);
		}

		const uint32_t bytes = capacity * static_cast<uint32_t>(sizeof(effects::RibbonVertex));

		SDL_GPUBufferCreateInfo bufferInfo{};
		bufferInfo.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
		bufferInfo.size = bytes;
		RibbonBuffer = gpu::CreateBuffer(Device, &bufferInfo);

		SDL_GPUTransferBufferCreateInfo transferInfo{};
		transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
		transferInfo.size = bytes;
		RibbonTransfer = gpu::CreateTransferBuffer(Device, &transferInfo);

		if (RibbonBuffer == nullptr || RibbonTransfer == nullptr) {
			ENGINE_ERROR("ribbon buffer of {} vertices: {}", capacity, SDL_GetError());
			RibbonCapacity = 0;
			return false;
		}

		RibbonCapacity = capacity;
		return true;
	}

	uint32_t Renderer::Impl::PrepareRibbons(
		std::span<const effects::RibbonVertex> vertices, const effects::FaceImageStretch *faces
	) {
		if (RibbonPipeline == nullptr || vertices.empty()) {
			return 0;
		}

		const auto count = static_cast<uint32_t>(vertices.size());
		if (!ReserveRibbons(count)) {
			return 0;
		}

		// Every vertex keeps its place, because `RibbonRun::First` is already an
		// index into this stream.
		const std::span<const RibbonUploads::Range> ranges = RibbonsHeld.Plan(count, faces);
		if (ranges.empty()) return count;
		auto *mapped =
			static_cast<effects::RibbonVertex *>(SDL_MapGPUTransferBuffer(Device, RibbonTransfer, true));
		if (mapped == nullptr) {
			return 0;
		}
		for (const RibbonUploads::Range &range : ranges)
			std::ranges::copy(vertices.subspan(range.First, range.Count), mapped + range.First);
		SDL_UnmapGPUTransferBuffer(Device, RibbonTransfer);

		return count;
	}

	namespace {
		// How many images on faces one draw takes at most, so that sixteen bits name a corner.
		constexpr uint32_t JOINED_FACES = 4096;
	}

	uint64_t Renderer::Impl::MakeRibbonIndices(SDL_GPUCopyPass *copy) {
		if (std::exchange(RibbonIndicesSent, true)) return 0;
		// Six for each image: its four corners, then its last one and the first of the next
		// again, which makes triangles without an area between the two.
		std::vector<uint16_t> strung;
		strung.reserve(size_t{JOINED_FACES} * 6);
		for (uint32_t corner = 0; corner < JOINED_FACES * 4; corner += 4)
			for (const uint32_t step : {0u, 1u, 2u, 3u, 3u, 4u})
				strung.push_back(uint16_t(corner + step));
		const auto bytes = uint32_t(strung.size() * sizeof(uint16_t));
		SDL_GPUBufferCreateInfo bufferInfo{};
		bufferInfo.usage = SDL_GPU_BUFFERUSAGE_INDEX;
		bufferInfo.size = bytes;
		SDL_GPUTransferBufferCreateInfo transferInfo{};
		transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
		transferInfo.size = bytes;
		SDL_GPUTransferBuffer *const transfer = gpu::CreateTransferBuffer(Device, &transferInfo);
		void *const mapped =
			transfer == nullptr ? nullptr : SDL_MapGPUTransferBuffer(Device, transfer, false);
		if (mapped != nullptr) {
			std::memcpy(mapped, strung.data(), bytes);
			SDL_UnmapGPUTransferBuffer(Device, transfer);
			if (RibbonIndices == nullptr) RibbonIndices = gpu::CreateBuffer(Device, &bufferInfo);
		} else if (RibbonIndices != nullptr) {
			gpu::ReleaseBuffer(Device, std::exchange(RibbonIndices, nullptr));
		}
		if (RibbonIndices == nullptr) {
			ENGINE_WARN("ribbon indices, so each image on a face is a draw: {}", SDL_GetError());
		} else {
			const SDL_GPUTransferBufferLocation source{transfer, 0};
			const SDL_GPUBufferRegion destination{RibbonIndices, 0, bytes};
			gpu::UploadBuffer(copy, &source, &destination, false, "ribbon indices");
		}
		if (transfer != nullptr) gpu::ReleaseTransferBuffer(Device, transfer);
		return RibbonIndices == nullptr ? 0 : bytes;
	}

	uint64_t Renderer::Impl::UploadRibbons(SDL_GPUCopyPass *copy, std::string_view label) {
		uint64_t bytes = MakeRibbonIndices(copy);
		for (const RibbonUploads::Range &range : RibbonsHeld.Planned()) {
			constexpr auto SIZE = static_cast<uint32_t>(sizeof(effects::RibbonVertex));
			const SDL_GPUTransferBufferLocation source{RibbonTransfer, range.First * SIZE};
			const SDL_GPUBufferRegion destination{RibbonBuffer, range.First * SIZE, range.Count * SIZE};
			// Other contents only when nothing of the old ones is counted on.
			gpu::UploadBuffer(copy, &source, &destination, RibbonsHeld.Replaces(), label);
			bytes += destination.size;
		}
		RibbonsHeld.Commit();
		return bytes;
	}

	namespace {
		struct RibbonUniforms {
			PassClip ViewProjection;
			glm::vec4 CameraForward;

			// x: Z offset. yzw: the eye `CameraForward.w` pulls towards.
			glm::vec4 Options;
		};
	}

	namespace {
		// Whether a run is an image on a face. Only those are pulled by a share of the distance.
		bool OnFace(const effects::RibbonRun &run) {
			return run.EyePull > 0.0f && run.Count == 4;
		}

		// Whether two runs are drawn with the same uniforms, texture and pipeline.
		bool LooksLike(const effects::RibbonRun &left, const effects::RibbonRun &right) {
			return left.EyePull == right.EyePull && left.ZOffset == right.ZOffset &&
				   left.Texture == right.Texture && left.RepeatV == right.RepeatV &&
				   left.Effect == right.Effect && left.Additive == right.Additive;
		}

		// The runs a view draws, in their order. A world may have a hundred thousand face
		// images, so those are looked through on every core, and left out are the ones out of
		// sight, the ones too small to see and the ones whose picture is not there.
		//
		// @param pictures What is kept of the pictures the face images name.
		// @param pictured Whether there is a picture of a name. Asked on any thread.
		void SeenRuns(
			std::span<const effects::RibbonRun> runs,
			const effects::FaceImageStretch *faces,
			const graph::Frustum &frustum,
			const graph::SmallestSeen &smallest,
			FacePictures &pictures,
			const auto &pictured,
			std::vector<uint32_t> &out
		) {
			constexpr size_t CHUNK = effects::FACE_IMAGE_CHUNK;
			out.clear();
			const auto rest = [&](size_t first, size_t end) {
				for (size_t run = first; run < end; ++run)
					if (frustum.Intersects(runs[run].Box)) out.push_back(uint32_t(run));
			};
			if (faces == nullptr || faces->Runs == 0) return rest(0, runs.size());
			const size_t begin = faces->FirstRun, end = begin + faces->Runs, chunks = faces->RunChunks.size();
			rest(0, begin);
			pictures.Keep(runs.subspan(begin, end - begin), *faces);
			// Room for all of a chunk, and how many of it are seen.
			static thread_local std::vector<uint32_t> found, counts;
			found.resize(chunks * CHUNK);
			counts.assign(chunks, 0);
			parallel::Jobs::For(
				chunks,
				16,
				[&, seen = found.data(), count = counts.data()](size_t first, size_t last) {
					for (size_t chunk = first; chunk < last; ++chunk) {
						if (!frustum.Intersects(faces->RunChunks[chunk].Box) ||
							!pictures.AnyOf(chunk, pictured))
							continue;
						const size_t from = begin + chunk * CHUNK, until = std::min(from + CHUNK, end);
						for (size_t run = from; run < until; ++run) {
							if (!pictures.Of(run - begin, pictured)) continue;
							const effects::RibbonRun &image = runs[run];
							if (smallest.LeavesOut(image.Box) || !frustum.Intersects(image.Box)) continue;
							seen[chunk * CHUNK + count[chunk]++] = uint32_t(run);
						}
					}
				},
				32
			);
			for (size_t chunk = 0; chunk < chunks; ++chunk) {
				const auto first = found.begin() + ptrdiff_t(chunk * CHUNK);
				out.insert(out.end(), first, first + ptrdiff_t(counts[chunk]));
			}
			rest(end, runs.size());
		}
	}

	uint32_t Renderer::Impl::DrawRibbons(
		SDL_GPUCommandBuffer *command,
		SDL_GPURenderPass *pass,
		const glm::mat4 &viewProjection,
		const core::CFrame &eye,
		const scene::Viewer &viewer,
		std::span<const effects::RibbonRun> runs,
		const effects::FaceImageStretch *faces,
		uint64_t &triangles,
		WorldColourTarget target,
		TransparentLayerPhase layer,
		uint32_t firstVertex,
		float captureCorner,
		uint32_t shownHeight
	) {
		TargetPipeline selectedPipeline =
			target == WorldColourTarget::Hdr ? HdrRibbonPipeline : RibbonPipeline;
		TargetPipeline selectedAdditive =
			target == WorldColourTarget::Hdr ? HdrAdditiveRibbonPipeline : AdditiveRibbonPipeline;
		if (layer == TransparentLayerPhase::Nearest) {
			selectedPipeline = selectedAdditive = RibbonLayerPipeline;
		} else if (layer == TransparentLayerPhase::Colour) {
			selectedPipeline = RibbonLayerColourPipeline;
			selectedAdditive = AdditiveRibbonLayerColourPipeline;
		}
		if (selectedPipeline == nullptr || runs.empty()) {
			return 0;
		}

		const core::Vector3 forward = eye.VectorToWorldSpace(core::Vector3{0.0f, 0.0f, -1.0f});

		RibbonUniforms uniforms{};
		uniforms.ViewProjection = PassClip::OfScene(viewProjection);
		uniforms.CameraForward = glm::vec4{forward.X, forward.Y, forward.Z, 0.0f};

		SDL_GPUBufferBinding vertexBinding{};
		vertexBinding.buffer = RibbonBuffer;
		vertexBinding.offset = firstVertex * static_cast<uint32_t>(sizeof(effects::RibbonVertex));
		SDL_BindGPUVertexBuffers(pass, 0, &vertexBinding, 1);

		uint32_t draws = 0;
		bool blendedBound = false;
		bool additiveBound = false;
		const graph::Frustum frustum = graph::Frustum::FromViewProjection(viewProjection);
		// A picture on a face shows its own box and nothing more, so one smaller than
		// `cull-frustum` keeps is left out as its part is.
		const graph::SmallestSeen smallest =
			graph::SmallestSeen::Of(viewProjection, static_cast<float>(shownHeight), graph::SMALLEST_PIXELS);
		const auto ownerOf = [&](core::Name texture) {
			return TextureContentOwnerWithFallback(
				texture, ActiveContentOwner, ActiveLocalImageGraphWorld, ActiveImageGraphWorld
			);
		};
		const auto pictureOf = [&](const effects::RibbonRun &run) {
			return Textures.Find(run.Texture, ownerOf(run.Texture));
		};
		// An image on a face whose picture has not arrived would lie there as a flat board of
		// its tint, so there is nothing until there is a picture.
		const auto pictured = [&](const effects::RibbonRun &run) {
			return !run.Texture.IsValid() || run.EyePull <= 0.0f || pictureOf(run) != nullptr;
		};
		static thread_local std::vector<uint32_t> seen;
		// Only a look: `pictureOf` marks a picture as used when a run that shows it is drawn.
		const auto known = [&](core::Name texture) {
			return Textures.Peek(texture, ownerOf(texture)) != nullptr;
		};
		SeenRuns(runs, faces, frustum, smallest, PicturedFaces[ActiveLocalImageGraphWorld.Id()], known, seen);
		if (RibbonIndices != nullptr) {
			const SDL_GPUBufferBinding indices{RibbonIndices, 0};
			SDL_BindGPUIndexBuffer(pass, &indices, SDL_GPU_INDEXELEMENTSIZE_16BIT);
		}
		// The run whose uniforms and texture are bound. A world mostly has many ribbons of a
		// few looks, and what a pass has been told holds until it is told otherwise.
		const effects::RibbonRun *worn = nullptr;
		// Whether that run has nothing to show.
		bool blank = false;

		// **Two passes over the runs rather than one**, so each pipeline is bound
		// once. `BuildRibbons` produces beams then trails in world order and does
		// not group by blend mode - grouping there would be a shared module
		// ordering work for a pipeline it cannot name.
		for (int additive = 0; additive < 2; additive++) {
			for (size_t at = 0, next = 0; at < seen.size(); at = next) {
				const effects::RibbonRun &run = runs[seen[at]];
				next = at + 1;
				// Images on faces that lie together and look alike are one draw, in their order.
				uint32_t joined = 1;
				if (RibbonIndices != nullptr && OnFace(run))
					for (; next < seen.size() && joined < JOINED_FACES; ++next, ++joined) {
						const effects::RibbonRun &other = runs[seen[next]];
						if (other.First != run.First + joined * 4 || !OnFace(other) || !LooksLike(run, other))
							break;
					}
				if (run.Additive != (additive == 1) || run.Count < 4) continue;
				if (run.Additive) {
					if (selectedAdditive == nullptr) continue;
					if (!additiveBound) {
						BindPipeline(pass, selectedAdditive, PipelineFamily::Other, ActiveFormats);
						additiveBound = true;
						worn = nullptr;
					}
				} else if (!blendedBound) {
					BindPipeline(pass, selectedPipeline, PipelineFamily::Other, ActiveFormats);
					blendedBound = true;
				}

				if (worn == nullptr || !LooksLike(*worn, run)) {
					worn = &run;
					blank = !pictured(run);
					if (blank) continue;
					SDL_GPUTexture *const texture = pictureOf(run);

					uniforms.CameraForward.w = run.EyePull * viewer.DistanceScale();
					uniforms.Options =
						glm::vec4{run.ZOffset, viewer.Position.X, viewer.Position.Y, viewer.Position.Z};
					SDL_PushGPUVertexUniformData(command, 0, &uniforms, sizeof(uniforms));

					RibbonMaterial material{};
					// z: the run's grade. w: the clock its grain moves on.
					material.Flags = glm::vec4{
						texture != nullptr ? 1.0f : 0.0f,
						run.RepeatV ? 1.0f : 0.0f,
						static_cast<float>(run.Effect),
						static_cast<float>(std::fmod(AnimationSeconds, 1000.0))
					};
					material.Capture = glm::vec4{captureCorner, 0.0f, 0.0f, 0.0f};
					SDL_PushGPUFragmentUniformData(command, 0, &material, sizeof(material));

					// The fallback is bound rather than the sampler left unbound, for
					// `DrawParticles`'s reason.
					SDL_GPUTextureSamplerBinding binding{};
					binding.texture = texture != nullptr ? texture : FallbackTexture;
					binding.sampler = Textures.Sampler();
					SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1);
				}
				if (blank) continue;

				// A strip, so the vertex count is the run's own and `first_vertex` selects its
				// slice. The strips of images that go together are strung on the indices.
				if (joined > 1)
					SDL_DrawGPUIndexedPrimitives(pass, joined * 6 - 2, 1, 0, int32_t(run.First), 0);
				else
					SDL_DrawGPUPrimitives(pass, run.Count, 1, run.First, 0);
				draws++;

				// A strip of `n` vertices is `n - 2` triangles, and the `< 4`
				// guard above means this is never negative. Counted for
				// `DrawParticles`' reason.
				triangles += uint64_t(joined) * (run.Count - 2);
			}
		}

		return draws;
	}

	uint32_t Renderer::Impl::DrawRainSplashes(
		SDL_GPUCommandBuffer *command,
		SDL_GPURenderPass *pass,
		const glm::mat4 &viewProjection,
		const core::CFrame &eye
	) {
		RainResources &rain = *Rain;
		if (rain.Splashes == nullptr) return 0;
		if (!rain.SplashTried) {
			rain.SplashTried = true;
			SDL_GPUShader *vertex = LoadShader("rain-splash.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1, 1);
			SDL_GPUShader *fragment = LoadShader("rain-splash.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 0, 1);
			rain.Splash = MakeSplashPipeline(Graphics, vertex, fragment, ActiveFormats);
			if (rain.Splash == nullptr) ENGINE_ERROR("rain splash pipeline: {}", SDL_GetError());
			Graphics.ReleaseShader(vertex);
			Graphics.ReleaseShader(fragment);
		}
		if (rain.Splash == nullptr) return 0;
		BindPipeline(pass, rain.Splash, PipelineFamily::Other, ActiveFormats);
		SDL_BindGPUVertexStorageBuffers(pass, 0, &rain.Splashes, 1);
		const auto right = eye.VectorToWorldSpace({1, 0, 0}), up = eye.VectorToWorldSpace({0, 1, 0});
		struct SplashFrame {
			PassClip ViewProjection;
			glm::vec4 CameraRight, CameraUp, Clock, WorldUp;
		} frame{
			PassClip::OfScene(viewProjection),
			{right.X, right.Y, right.Z, 0.0f},
			{up.X, up.Y, up.Z, 0.0f},
			{float(std::fmod(AnimationSeconds, 1000.0)), float(RAIN_SPLASH_CAPACITY), 0.25f, 0.7f},
			glm::vec4(Place.Up(), 0.0f),
		};
		SDL_PushGPUVertexUniformData(command, 0, &frame, sizeof(frame));
		// Water lit by the sky and the sun, as the falling drops are.
		const glm::vec4 light{
			glm::vec3(Ambient + OutdoorAmbient * Place.SkyHere() * 0.6f + Direct * Place.SunHere() * 0.3f),
			ActiveGpuParticleFieldWorld->Fall.Even ? 0.35f : 0.55f
		};
		SDL_PushGPUFragmentUniformData(command, 0, &light, sizeof(light));
		SDL_DrawGPUPrimitives(pass, 4, RAIN_SPLASH_CAPACITY * 2, 0, 0);
		return 1;
	}
}
