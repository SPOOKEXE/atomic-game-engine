#include "ParticlePool.hpp"
#include "PlacementCuts.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/InterfaceParticles.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/content/ContentEffect.hpp>
#include <engine/scene/content/TextureCatalogue.hpp>
#include <engine/scene/environment/VectorField.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <iterator>
#include <limits>
#include <numbers>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>

namespace engine::effects {

	using detail::VisitWrittenSince;

	namespace {
		using core::CFrame;
		using core::Vector3;

		constexpr float RADIANS_PER_DEGREE = std::numbers::pi_v<float> / 180.0f;
		constexpr float TURNS_PER_DEGREE = 1.0f / 360.0f;

		// --- randomness ------------------------------------------------------
		//
		// **Not `core::Random`, and that is a measured trade rather than a
		// shortcut.** `core::Random::Float` is the first thirty-two bits of a
		// SHA-256 over its two arguments, which is the right answer for a value
		// that must be identical on every machine down to the last bit and is
		// enormously the wrong one here: a spawning particle draws about ten
		// numbers, and a scene emitting twenty thousand a second would be running
		// two hundred thousand SHA-256 blocks a second to decide where puffs of
		// smoke go.
		//
		// **What is kept is the property that actually matters**, which is not
		// cryptographic quality - it is that the value is a pure function of
		// `(emitter, particle index, tick)` and involves no state. So two runs of
		// one scene emit the same particles, a recording replays, and a worker
		// needs no generator of its own to carry between ranges. That is the same
		// contract `core::Random` offers; this reaches it with a different
		// primitive because the cost profile is different.
		//
		// SplitMix64's finaliser, which is a published constant sequence rather
		// than three numbers somebody picked - `AGENTS.md` rule 6 applies to
		// magic constants as much as to invariants.
		uint32_t Mix(uint64_t seed) {
			seed += 0x9E3779B97F4A7C15ull;
			uint64_t z = seed;
			z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
			z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
			return static_cast<uint32_t>((z ^ (z >> 31)) >> 32);
		}

		// A float in [0, 1), by the same construction `core::Random::Float` uses:
		// a 24-bit integer scaled by a power of two, which IEEE-754 represents
		// exactly. No compiler disagrees about the last bit.
		float Unit(uint64_t seed) {
			return static_cast<float>(Mix(seed) >> 8) * (1.0f / 16777216.0f);
		}

		float Between(uint64_t seed, const core::NumberRange &range) {
			return range.Minimum + Unit(seed) * (range.Maximum - range.Minimum);
		}

		// The whole part of a count that a rate or a life can take past any integer.
		uint32_t WholeParticles(float count) {
			constexpr float LARGEST = 1.0e9f;
			return count > 0.0f ? static_cast<uint32_t>(std::min(count, LARGEST)) : 0;
		}

		// A curve's sample, held to where two of them can still be blended: the span
		// between two of the largest floats is infinite, and a pixel of that is no number.
		float SampleHeld(float value) {
			constexpr float LARGEST = 1.0e18f;
			return std::isfinite(value) ? std::clamp(value, -LARGEST, LARGEST) : 0.0f;
		}

		// One seed per particle per purpose.
		//
		// The purpose is folded in rather than the seed being advanced, because
		// advancing is state and state is what a stateless draw exists to avoid.
		uint64_t SeedOf(uint32_t emitter, uint32_t particle, uint32_t purpose) {
			return (static_cast<uint64_t>(emitter) << 40) ^ (static_cast<uint64_t>(particle) << 8) ^ purpose;
		}

		// --- colour ----------------------------------------------------------

		// The most `ParticleInstance::Glow` a half on the device holds.
		constexpr float LARGEST_GLOW = 65000.0f;

		// Packs a colour, and takes out into `glow` what of it is brighter than white.
		uint32_t PackRgb(const core::Color3 &colour, float brightness, float &glow) {
			glow = std::clamp(
				SampleHeld(std::max({colour.R, colour.G, colour.B}) * brightness), 1.0f, LARGEST_GLOW
			);
			const auto channel = [scale = brightness / glow](float value) {
				return static_cast<uint32_t>(
					std::clamp(SampleHeld(value * scale), 0.0f, 1.0f) * 255.0f + 0.5f
				);
			};
			return channel(colour.R) | (channel(colour.G) << 8) | (channel(colour.B) << 16);
		}

		// How many numbers each source particle has for those of a trail laid along it.
		constexpr uint32_t TRAIL_NUMBERS = 4096;

		uint32_t WithAlpha(uint32_t rgb, float alpha) {
			const auto byte = static_cast<uint32_t>(std::clamp(alpha, 0.0f, 1.0f) * 255.0f + 0.5f);
			return rgb | (byte << 24);
		}

		// --- spawning --------------------------------------------------------

		// One emitter's births this tick.
		//
		// **Determinism is unaffected by the order plans run in.** Every draw is seeded
		// from the emitter's own id and the block's own spawn counter, `SeedOf`, so a
		// particle's value depends on nothing outside its emitter. Within one plan the
		// loop stays serial, because the counter advances.
		struct SpawnPlan {
			uint32_t Block = 0;
			uint32_t Id = 0;
			uint32_t Owed = 0;

			// Written by whichever worker takes this plan, summed afterwards.
			// Per plan rather than one shared counter, which is the reason the
			// block counters are per block.
			uint32_t Dropped = 0;
		};

		// Where the outline of a flat emitter's box is `along` pixels from the start of
		// its top edge, and which way is out there. Its corners are quarter circles.
		Vector3 BorderAt(const EmitterSpawnState &plan, float along, Vector3 &out) {
			const float radius = std::clamp(plan.Corner, 0.0f, std::min(plan.Half.X, plan.Half.Z));
			const float edges[2] = {(plan.Half.X - radius) * 2.0f, (plan.Half.Z - radius) * 2.0f};
			const float corner = radius * std::numbers::pi_v<float> * 0.5f;
			// Clockwise from the top: up, right, down, left, each with the corner after it.
			for (int side = 0; side < 4; side++) {
				const Vector3 normal = side == 0   ? Vector3{0.0f, 0.0f, 1.0f}
									   : side == 1 ? Vector3{1.0f, 0.0f, 0.0f}
									   : side == 2 ? Vector3{0.0f, 0.0f, -1.0f}
												   : Vector3{-1.0f, 0.0f, 0.0f};
				const Vector3 next{normal.Z, 0.0f, -normal.X};
				const float edge = edges[side % 2];
				const float reach = side % 2 == 0 ? plan.Half.Z : plan.Half.X;
				if (along < edge) {
					out = normal;
					return normal * reach + next * (along - edge * 0.5f);
				}
				along -= edge;
				if (along < corner) {
					const float turn = along / radius;
					out = normal * std::cos(turn) + next * std::sin(turn);
					return normal * (reach - radius) + next * (edge * 0.5f) + out * radius;
				}
				along -= corner;
			}
			out = {0.0f, 0.0f, 1.0f};
			return {-edges[0] * 0.5f, 0.0f, plan.Half.Z};
		}

		// How far along that outline a particle is born.
		float BorderDraw(const EmitterSpawnState &plan, uint32_t id, uint32_t index) {
			const float radius = std::clamp(plan.Corner, 0.0f, std::min(plan.Half.X, plan.Half.Z));
			const float length = (plan.Half.X + plan.Half.Z - radius * 2.0f) * 4.0f +
								 radius * 2.0f * std::numbers::pi_v<float>;
			return Unit(SeedOf(id, index, 1)) * length;
		}

		// `SpawnPoint` of a `ParticleEmitter2D`: in its canvas, X right and Z up.
		Vector3 FlatSpawnPoint(const EmitterSpawnState &plan, uint32_t id, uint32_t index) {
			const float x = Unit(SeedOf(id, index, 1)) * 2.0f - 1.0f;
			const float z = Unit(SeedOf(id, index, 3)) * 2.0f - 1.0f;
			switch (plan.FlatShape) {
			case InterfaceEmitterShape::Point:
				break;
			case InterfaceEmitterShape::Line:
				return {x * plan.Half.X, 0.0f, 0.0f};
			case InterfaceEmitterShape::Rectangle:
				return {x * plan.Half.X, 0.0f, z * plan.Half.Z};
			case InterfaceEmitterShape::Circle:
			case InterfaceEmitterShape::Ring: {
				const float angle = Unit(SeedOf(id, index, 4)) * 2.0f * std::numbers::pi_v<float>;
				// The square root spreads them evenly, as `SpawnPoint` says of a disc.
				const float radius = plan.FlatShape == InterfaceEmitterShape::Ring
										 ? 1.0f
										 : std::sqrt(Unit(SeedOf(id, index, 5)));
				return {std::cos(angle) * radius * plan.Half.X, 0.0f, std::sin(angle) * radius * plan.Half.Z};
			}
			case InterfaceEmitterShape::Border: {
				Vector3 out;
				return BorderAt(plan, BorderDraw(plan, id, index), out);
			}
			}
			return {};
		}

		// `SpawnDirection` of a `ParticleEmitter2D`.
		Vector3 FlatSpawnDirection(
			const EmitterSpawnState &plan, const Vector3 &localPoint, uint32_t id, uint32_t index
		) {
			Vector3 direction = plan.Emission;
			if (plan.FlatAim != InterfaceEmitterAim::Angle) {
				if (plan.FlatShape == InterfaceEmitterShape::Border) {
					(void)BorderAt(plan, BorderDraw(plan, id, index), direction);
				} else if (plan.FlatShape == InterfaceEmitterShape::Line) {
					direction = {0.0f, 0.0f, Unit(SeedOf(id, index, 7)) < 0.5f ? -1.0f : 1.0f};
				} else if (localPoint.MagnitudeSquared() > 0.0f) {
					direction = localPoint.Unit();
				} else {
					// A point has no outside, so out of it is every way.
					const float angle = Unit(SeedOf(id, index, 7)) * 2.0f * std::numbers::pi_v<float>;
					direction = {std::cos(angle), 0.0f, std::sin(angle)};
				}
				if (plan.FlatAim == InterfaceEmitterAim::Inward) direction = -direction;
			}
			const float turn = (Unit(SeedOf(id, index, 8)) * 2.0f - 1.0f) * plan.SpreadX;
			const float sine = std::sin(turn);
			const float cosine = std::cos(turn);
			// Clockwise, as every angle of the interface is.
			return {
				direction.X * cosine + direction.Z * sine, 0.0f, direction.Z * cosine - direction.X * sine
			};
		}

		// Where birth `index` stands among the evenly spaced places of an emitter's shape,
		// as a direction from its middle: a spiral over a sphere, a ring round the others.
		Vector3 EvenPlace(const EmitterSpawnState &plan, uint32_t id, uint32_t index) {
			const auto count = static_cast<float>(plan.EvenCount);
			const auto place = static_cast<float>(index % plan.EvenCount) + 0.5f;
			Vector3 even;
			if (plan.Shape == ParticleShape::Sphere) {
				constexpr float GOLDEN_ANGLE = 2.3999632f;
				even.Y = 1.0f - 2.0f * place / count;
				const float radius = std::sqrt(std::max(1.0f - even.Y * even.Y, 0.0f));
				even.X = std::cos(place * GOLDEN_ANGLE) * radius;
				even.Z = std::sin(place * GOLDEN_ANGLE) * radius;
			} else {
				const float angle = place / count * 2.0f * std::numbers::pi_v<float>;
				even = {std::cos(angle), 0.0f, std::sin(angle)};
			}
			if (!plan.EvenTurned) return even;
			// One turn for the whole round, any as likely as any other.
			const uint32_t round = index / plan.EvenCount;
			const float share = Unit(SeedOf(id, round, 18));
			const float first = Unit(SeedOf(id, round, 19)) * 2.0f * std::numbers::pi_v<float>;
			const float second = Unit(SeedOf(id, round, 20)) * 2.0f * std::numbers::pi_v<float>;
			const float narrow = std::sqrt(1.0f - share), wide = std::sqrt(share);
			const Vector3 axis{std::sin(first) * narrow, std::cos(first) * narrow, std::sin(second) * wide};
			const Vector3 crossed = axis.Cross(even) + even * (std::cos(second) * wide);
			return even + axis.Cross(crossed) * 2.0f;
		}

		// Whether births take such places. A box has no round to share out.
		bool Even(const EmitterSpawnState &plan) {
			return plan.EvenCount > 0 && plan.Shape != ParticleShape::Box;
		}

		// A point inside the emitter's shape, in the parent's local space.
		//
		// The half-extent is the parent's `Bounds`, so an emitter's volume is the
		// part it is on - which is Roblox's arrangement and is the one that makes
		// resizing a part resize its effect without touching the emitter.
		Vector3 SpawnPoint(const EmitterSpawnState &plan, uint32_t id, uint32_t index) {
			if (plan.Flat) return FlatSpawnPoint(plan, id, index);
			const Vector3 &half = plan.Half;
			const float x = Unit(SeedOf(id, index, 1)) * 2.0f - 1.0f;
			const float y = Unit(SeedOf(id, index, 2)) * 2.0f - 1.0f;
			const float z = Unit(SeedOf(id, index, 3)) * 2.0f - 1.0f;

			Vector3 point{x, y, z};
			if (Even(plan)) {
				point = EvenPlace(plan, id, index);
				if (plan.ShapeStyle == ParticleShapeStyle::Volume) {
					const float inward = Unit(SeedOf(id, index, 4));
					point =
						point * (plan.Shape == ParticleShape::Sphere ? std::cbrt(inward) : std::sqrt(inward));
				}
				if (plan.Shape == ParticleShape::Cylinder && !plan.EvenTurned) point.Y = y;
				return point * half;
			}
			switch (plan.Shape) {
			case ParticleShape::Sphere:
				// **Normalised then scaled by a cube root, not by a uniform
				// draw.** A radius drawn uniformly concentrates particles at the
				// centre, because the volume at radius r grows as r-cubed - a
				// "sphere" of smoke that is a dense ball with a thin halo. The
				// cube root is the inverse of that and costs one `cbrt` per
				// spawn, which is on the spawn path and not the step path.
				point = point.Unit();
				if (plan.ShapeStyle == ParticleShapeStyle::Volume) {
					point = point * std::cbrt(Unit(SeedOf(id, index, 4)));
				}
				point = point * half;
				break;
			case ParticleShape::Cylinder: {
				const float angle = Unit(SeedOf(id, index, 4)) * 2.0f * std::numbers::pi_v<float>;
				// Square root for the same reason the cube root is there: area
				// grows as r-squared.
				const float radius = plan.ShapeStyle == ParticleShapeStyle::Surface
										 ? 1.0f
										 : std::sqrt(Unit(SeedOf(id, index, 5)));
				point =
					Vector3{std::cos(angle) * radius * half.X, y * half.Y, std::sin(angle) * radius * half.Z};
				break;
			}
			case ParticleShape::Disc: {
				const float angle = Unit(SeedOf(id, index, 4)) * 2.0f * std::numbers::pi_v<float>;
				const float radius = plan.ShapeStyle == ParticleShapeStyle::Surface
										 ? 1.0f
										 : std::sqrt(Unit(SeedOf(id, index, 5)));
				point = Vector3{std::cos(angle) * radius * half.X, 0.0f, std::sin(angle) * radius * half.Z};
				break;
			}
			case ParticleShape::Box:
				if (plan.ShapeStyle == ParticleShapeStyle::Surface) {
					// Snap the largest component to the face it is nearest. Not
					// an area-uniform draw over six faces, which would need a
					// weighted pick; this is what Roblox's does and it reads the
					// same on a cube.
					const float ax = std::abs(point.X);
					const float ay = std::abs(point.Y);
					const float az = std::abs(point.Z);
					if (ax >= ay && ax >= az) {
						point.X = point.X < 0.0f ? -1.0f : 1.0f;
					} else if (ay >= az) {
						point.Y = point.Y < 0.0f ? -1.0f : 1.0f;
					} else {
						point.Z = point.Z < 0.0f ? -1.0f : 1.0f;
					}
				}
				point = point * half;
				break;
			}

			// `ShapePartial` keeps the near half of the shape's own axis, which is
			// how a half-ring or a hemisphere is authored without a second shape.
			if (plan.ShapePartial > 0.0f && Unit(SeedOf(id, index, 6)) < plan.ShapePartial) {
				point.Y = std::abs(point.Y);
			}
			return point;
		}

		// Which way a new particle goes, in the parent's local space.
		Vector3 SpawnDirection(
			const EmitterSpawnState &plan, const Vector3 &localPoint, uint32_t id, uint32_t index
		) {
			if (plan.Flat) return FlatSpawnDirection(plan, localPoint, id, index);
			Vector3 direction = plan.Emission;

			// A shaped emitter throws outward from its own centre rather than
			// along a face, which is what makes a sphere an explosion.
			if (plan.Shape != ParticleShape::Box) {
				// **Squared, because the question is only whether it is
				// non-zero.** `Vector3::Unit` already returns `Zero` for a
				// directionless vector, so this guard is asking "did that
				// succeed" - and asking it with `Magnitude` takes a second
				// square root of a vector whose length is now one. Squared
				// magnitude answers the same question with none, and `sqrt` is
				// monotonic so the two can never disagree.
				//
				// An even round flies apart out of a point as well, where the shape
				// has no size.
				const Vector3 radial = Even(plan) ? EvenPlace(plan, id, index) : localPoint.Unit();
				if (radial.MagnitudeSquared() > 0.0f) {
					direction = radial;
				}
			}

			if (plan.ShapeDirection == ParticleShapeDirection::Inward) {
				direction = -direction;
			} else if (plan.ShapeDirection == ParticleShapeDirection::InAndOut &&
					   Unit(SeedOf(id, index, 7)) < 0.5f) {
				direction = -direction;
			}

			// The spread is two independent tilts, so a wide flat cone - a
			// waterfall - is expressible where one angle could only give a circle.
			const float spreadX = plan.SpreadX;
			const float spreadY = plan.SpreadY;
			if (spreadX != 0.0f || spreadY != 0.0f) {
				const float tiltX = (Unit(SeedOf(id, index, 8)) * 2.0f - 1.0f) * spreadX;
				const float tiltY = (Unit(SeedOf(id, index, 9)) * 2.0f - 1.0f) * spreadY;
				// **Rotated rather than composed, and it is the same
				// arithmetic.** `CFrame{direction}` is a translation with no
				// turn in it, so `(A * B).Position` is `A.Rotation` applied to
				// `B.Position` plus `A.Position`, and `A.Position` is zero -
				// which is exactly what `VectorToWorldSpace` computes. The
				// composed form built a second `CFrame`, multiplied two frames
				// and threw the rotation half of the answer away, once per
				// particle born.
				direction = CFrame::Angles(tiltX, tiltY, 0.0f).VectorToWorldSpace(direction);
			}

			// The same pair, for the reason above: two square roots where the
			// second one is asking whether the first produced anything.
			const Vector3 unit = direction.Unit();
			return unit.MagnitudeSquared() > 0.0f ? unit : Vector3{0.0f, 1.0f, 0.0f};
		}

		// --- flipbook --------------------------------------------------------

		// How many of an emitter's grid cells hold a frame.
		//
		// Zero on the emitter means the whole grid, which is what an authored
		// sheet is; a GIF import says how many it actually decoded. Clamped to the
		// grid, because a count larger than the grid would index past the sheet.
		uint16_t ResolvedFrames(const ParticleEmitter &emitter, const scene::FlipbookFacts &facts) {
			const auto cells = static_cast<uint16_t>(FlipbookCells(emitter.Flipbook));
			if (emitter.FlipbookFrames != 0) {
				return std::min(emitter.FlipbookFrames, cells);
			}

			// **What the texture said, when the emitter did not.** A GIF states
			// how many of its grid's cells hold a frame and the bake carries the
			// number through - `scene::TextureCatalogue` - so a scene pointing an
			// emitter at one does not have to repeat it. The alternative is a
			// script with `FlipbookFrames = 24` in it, which is wrong the moment
			// somebody re-exports the animation with a frame added.
			if (facts.Frames != 0) {
				return std::min(facts.Frames, cells);
			}
			return cells;
		}

		// What a flipbook plays at when neither the emitter nor the texture says.
		//
		// Twelve, because that is what this engine used before either could.
		constexpr float DEFAULT_FLIPBOOK_RATE = 12.0f;

		// How fast the block's flipbook advances, in cells a second.
		//
		// **Three answers in priority order, and the middle one is the point.**
		// What the emitter says wins, because an author overriding a rate means
		// it; what the texture says is next, because a GIF states a delay per
		// frame and nothing else in the chain knows it; and twelve is the
		// fallback, which is what this engine used before there was anything to
		// ask.
		//
		// **`FlipbookMode::OneShot` ignores all three**, which is unchanged and
		// deliberate: a one-shot sheet paces itself off the particle's lifetime,
		// so a frame rate would be a second and contradictory way of saying how
		// long it takes - `ParticleEmitter::FlipbookFramerate` carries that
		// argument. The rate matters for `Loop` and `PingPong`, which is where a
		// source's authored fps actually belongs.
		float ResolvedRate(const ParticleEmitter &emitter, const scene::FlipbookFacts &facts) {
			if (emitter.FlipbookFramerate.Maximum > 0.0f) {
				return emitter.FlipbookFramerate.Maximum;
			}
			if (facts.FrameRate > 0.0f) {
				return facts.FrameRate;
			}
			return DEFAULT_FLIPBOOK_RATE;
		}

	}

	namespace detail {
		// Everything a block takes from its emitter every refresh.
		//
		// **One function because there are two callers that must not drift** -
		// the block being reused and the block being created - and a field added
		// to one and not the other is a difference that only shows on the frame
		// an emitter is first enabled.
		// **Compared before it is written, and the comparison is the point.**
		// Every one of these seven is a word the device reads. A steady emitter
		// returns before resolving its texture; writing values unconditionally
		// would make `EmitterBlock::Revision` advance every frame and the
		// renderer re-upload a hundred thousand records that had not moved.
		// Seven compares against ninety-six bytes staged is not a close call.
		//
		// @param authoredChanged Whether the emitter row changed since the last refresh.
		// @param catalogueChanged Whether recorded texture facts may have changed.
		// @return Whether anything the device reads actually changed.
		bool ApplyPlayback(
			const ecs::Store &store,
			const ParticleEmitter &emitter,
			EmitterBlock &block,
			bool authoredChanged,
			bool catalogueChanged
		) {
			if (!authoredChanged && !catalogueChanged) {
				return false;
			}
			const scene::FlipbookFacts facts = scene::FlipbookOf(store, emitter.Texture);
			const float rate = ResolvedRate(emitter, facts);
			const uint16_t frames = ResolvedFrames(emitter, facts);
			const bool variable = !facts.FrameDurations.empty();
			const bool invalidTiming =
				variable && (facts.Side != FlipbookSide(emitter.Flipbook) || frames != facts.Frames ||
							 facts.CumulativeEnds.size() != frames);
			const float timelineScale =
				variable && !invalidTiming && emitter.FlipbookFramerate.Maximum > 0.0f
					? emitter.FlipbookFramerate.Maximum * facts.TotalDuration / static_cast<float>(frames)
					: 1.0f;
			if (invalidTiming) {
				ENGINE_WARN(
					"particle flipbook {}: layout/frame count conflicts with variable-duration texture",
					emitter.Texture.Text()
				);
			}

			const bool authoredSame =
				!authoredChanged ||
				(block.Acceleration == emitter.Acceleration && block.Drag == emitter.Drag &&
				 block.MaxSpeed == emitter.MaxSpeed && block.NoiseStrength == emitter.NoiseStrength &&
				 block.NoiseFrequency == emitter.NoiseFrequency &&
				 block.NoiseScrollSpeed == emitter.NoiseScrollSpeed &&
				 block.RadialAcceleration == emitter.RadialAcceleration &&
				 block.TangentialAcceleration == emitter.TangentialAcceleration &&
				 block.Locked == (emitter.LockedToPart && emitter.TrailOf == ecs::NULL_ENTITY) &&
				 block.Flicker == emitter.Flicker && block.FlickerRate == emitter.FlickerRate &&
				 block.FlipbookStartRandom == emitter.FlipbookStartRandom &&
				 block.Flipbook == emitter.Flipbook && block.FlipbookPlayback == emitter.FlipbookPlayback);
			if (authoredSame && block.FlipbookRate == rate && block.Frames == frames &&
				block.FlipbookTexture == emitter.Texture && block.VariableFlipbookTiming == variable &&
				block.InvalidFlipbookTiming == invalidTiming &&
				block.FlipbookTimelineScale == timelineScale && (!catalogueChanged || !variable)) {
				return false;
			}

			if (authoredChanged) {
				block.Acceleration = emitter.Acceleration;
				block.Drag = emitter.Drag;
				block.MaxSpeed = emitter.MaxSpeed;
				block.NoiseStrength = emitter.NoiseStrength;
				block.NoiseFrequency = emitter.NoiseFrequency;
				block.NoiseScrollSpeed = emitter.NoiseScrollSpeed;
				block.NoisePhase = NoisePhaseAt(world::WorldPointOf(store, {}), emitter.NoiseFrequency);
				block.RadialAcceleration = emitter.RadialAcceleration;
				block.TangentialAcceleration = emitter.TangentialAcceleration;
				// Those laid along another's particles have no place of their emitter's to keep.
				block.Locked = emitter.LockedToPart && emitter.TrailOf == ecs::NULL_ENTITY;
				block.Flicker = emitter.Flicker;
				block.FlickerRate = emitter.FlickerRate;
				block.FlipbookStartRandom = emitter.FlipbookStartRandom;
				block.Flipbook = emitter.Flipbook;
				block.FlipbookPlayback = emitter.FlipbookPlayback;
			}
			block.FlipbookRate = rate;
			block.Frames = frames;
			block.FlipbookTexture = emitter.Texture;
			block.VariableFlipbookTiming = variable;
			block.InvalidFlipbookTiming = invalidTiming;
			block.FlipbookTimelineScale = timelineScale;
			return true;
		}
	}

	namespace {

		// Whether two frames are the same to the bit.
		//
		// **Bitwise and not approximate**, because the question is "does the
		// device already have this", not "is this close enough to draw". An
		// emitter that has not moved writes the same seven floats it wrote last
		// tick, and one that has moved by a millionth of a stud is worth the
		// ninety-six bytes.
		bool SameFrame(const core::CFrame &left, const core::CFrame &right) {
			return left.Position == right.Position && left.QuaternionX == right.QuaternionX &&
				   left.QuaternionY == right.QuaternionY && left.QuaternionZ == right.QuaternionZ &&
				   left.QuaternionW == right.QuaternionW;
		}

		bool SameField(const scene::VectorFieldSample &left, const scene::VectorFieldSample &right) {
			return left.Source == right.Source && SameFrame(left.Frame, right.Frame) &&
				   left.Vector == right.Vector && left.HalfExtent == right.HalfExtent &&
				   left.Axis == right.Axis && left.Radial == right.Radial &&
				   left.Tangential == right.Tangential && left.Falloff == right.Falloff &&
				   left.LocalSpace == right.LocalSpace && left.TwoDimensional == right.TwoDimensional;
		}

		// Adds the rows of `T` written since `seen` to `moved` and advances `seen`.
		//
		// This runs in the middle of a tick, and what is written after it is cleared before it
		// runs again. So in a world that moves the list is incomplete in every tick, and looking
		// at every row instead costs more than asking each emitter for its own parent.
		//
		// @param most As many rows as are worth listing.
		// @return `false` when the rows are not known or too many. Any row may have moved then.
		template <class T>
		bool ListWritten(ecs::Store &store, uint64_t &seen, size_t most, std::vector<uint64_t> &moved) {
			const uint64_t version = store.ComponentChangeVersion<T>();
			const uint64_t before = std::exchange(seen, version);
			if (version == before) return true;
			if (version < before || before < store.ComponentClearedChangeVersion<T>()) return false;
			const std::span<const ecs::Entity> written = store.ChangedEntitiesOf<T>();
			if (written.size() > most) return false;
			for (const ecs::Entity entity : written)
				moved.push_back(entity.Id);
			return true;
		}

		// Settles what the pool's sixteen-bit halves mean for this emitter, and how wide it is drawn.
		//
		// @return Whether it changed.
		bool ApplyAttitude(
			const ecs::Store &store, ecs::Entity entity, const ParticleEmitter &emitter, EmitterBlock &block
		) {
			const ParticleMesh *mesh = store.Get<ParticleMesh>(entity);
			const bool solid = mesh != nullptr && mesh->Mesh.IsValid();
			const bool along = emitter.Orientation == ParticleOrientation::VelocityParallel ||
							   emitter.Orientation == ParticleOrientation::VelocityPerpendicular;
			const float widened = solid || !(emitter.HaloStrength > 0.0f)
									  ? 1.0f
									  : std::clamp(emitter.HaloSize, 1.0f, MAX_HALO_SIZE);
			if (block.Solid == solid && block.AlongVelocity == along && block.Widened == widened)
				return false;
			block.Solid = solid;
			block.AlongVelocity = along;
			block.Widened = widened;
			return true;
		}

		// The two halves of `ParticleInstance::RotationAndCell`, from the turn the
		// particle has made, the cell its flipbook shows and what it was born with.
		uint32_t AttitudeOf(
			const EmitterBlock &block,
			uint32_t rotation,
			uint32_t cell,
			uint32_t born,
			const Vector3 &velocity
		) {
			if (block.Solid)
				cell = block.AlongVelocity ? PackDirection(velocity) : born;
			else if (block.AlongVelocity)
				rotation = PackDirection(velocity);
			return rotation | (cell << 16);
		}

		// What a particle's flicker leaves of its brightness at its age: a random level
		// that moves smoothly to the next, `FlickerRate` times a second.
		float FlickerAt(const EmitterBlock &block, uint32_t id, const ParticleState &state) {
			const float at = std::max(state.Age, 0.0f) * block.FlickerRate + Unit(SeedOf(id, state.Seed, 22));
			const uint32_t whole = WholeParticles(at);
			const float part = std::clamp(at - static_cast<float>(whole), 0.0f, 1.0f);
			// Far apart, or a neighbour would twinkle the same way a moment later.
			const auto level = [&](uint32_t beat) { return Unit(SeedOf(id, state.Seed + beat * 7919u, 23)); };
			const float from = level(whole), to = level(whole + 1);
			return 1.0f - block.Flicker * (from + (to - from) * part * part * (3.0f - 2.0f * part));
		}

		// How many steps a flipbook takes before it repeats. The way back of a
		// ping-pong shows neither end again.
		uint32_t FlipbookSpan(const EmitterBlock &block, uint32_t cells) {
			return block.FlipbookPlayback == FlipbookMode::PingPong ? cells * 2 - 2 : cells;
		}

		uint32_t FlipbookPhase(const EmitterBlock &block, uint32_t cells, uint64_t seed) {
			const bool fixed = block.FlipbookPlayback == FlipbookMode::Random;
			if (!fixed && !block.FlipbookStartRandom) {
				return 0;
			}
			const uint32_t span = FlipbookSpan(block, cells);
			return span == 0
					   ? 0
					   : std::min(static_cast<uint32_t>(Unit(seed) * static_cast<float>(span)), span - 1);
		}

		const scene::FlipbookFacts *
		TimelineOf(const scene::TextureCatalogue *catalogue, const EmitterBlock &block) {
			if (!block.VariableFlipbookTiming || block.InvalidFlipbookTiming || catalogue == nullptr ||
				!block.FlipbookTexture.IsValid()) {
				return nullptr;
			}
			const auto found = catalogue->Flipbooks.find(block.FlipbookTexture.Id());
			return found != catalogue->Flipbooks.end() && found->second.CumulativeEnds.size() == block.Frames
					   ? &found->second
					   : nullptr;
		}

		uint32_t FlipbookCell(
			const EmitterBlock &block,
			const scene::FlipbookFacts *timeline,
			float age,
			float lifetime,
			uint32_t start
		) {
			// **What the *sheet* holds, not what the grid could.** A GIF has
			// whatever number of frames the animation has and the grid is the next
			// square power of two that fits, so playing every cell would spend the
			// difference showing nothing - see `ParticleEmitter::FlipbookFrames`.
			const uint32_t cells = std::min<uint32_t>(block.Frames, FlipbookCells(block.Flipbook));
			if (cells <= 1) {
				return 0;
			}
			if (block.InvalidFlipbookTiming || (block.VariableFlipbookTiming && timeline == nullptr)) {
				return 0;
			}
			// The phase was picked for the frames known at birth, and a texture that
			// arrives later can say there are fewer.
			const uint32_t span = FlipbookSpan(block, cells);
			start %= span;
			if (block.FlipbookPlayback == FlipbookMode::Random) {
				return start;
			}
			if (timeline != nullptr) {
				const std::vector<float> &ends = timeline->CumulativeEnds;
				// A phase past the last frame is on the way back, where a frame begins at
				// its end. A millionth further, or rounding shows the frame before it.
				float initial = 0.0f;
				if (start > cells) {
					initial = (timeline->TotalDuration + (ends[cells - 2] - ends[span - start])) * 1.000001f;
				} else if (start > 0) {
					initial = ends[start - 1];
				}
				double position = 0.0;
				if (block.FlipbookPlayback == FlipbookMode::OneShot) {
					const double fraction =
						lifetime > 0.0f ? std::clamp(static_cast<double>(age) / lifetime, 0.0, 1.0) : 0.0;
					position = initial + fraction * (timeline->TotalDuration - initial);
				} else {
					const double period = block.FlipbookPlayback == FlipbookMode::PingPong
											  ? 2.0 * timeline->TotalDuration - ends.front() -
													(timeline->TotalDuration - ends[cells - 2])
											  : timeline->TotalDuration;
					position =
						std::fmod(initial + static_cast<double>(age) * block.FlipbookTimelineScale, period);
				}
				if (block.FlipbookPlayback == FlipbookMode::PingPong && position >= timeline->TotalDuration) {
					const float lastDuration = timeline->TotalDuration - ends[cells - 2];
					const float reverse =
						static_cast<float>(2.0 * timeline->TotalDuration - lastDuration - position);
					return static_cast<uint32_t>(
						std::lower_bound(ends.begin(), ends.end(), reverse) - ends.begin()
					);
				}
				const uint32_t ordinal = static_cast<uint32_t>(
					std::upper_bound(ends.begin(), ends.end(), static_cast<float>(position)) - ends.begin()
				);
				return std::min(ordinal, cells - 1);
			}

			switch (block.FlipbookPlayback) {
			case FlipbookMode::OneShot: {
				// Stretched over the whole life, which is what a one-shot sheet is
				// drawn for. Clamped to the last cell rather than wrapping, so a
				// particle that outlives its animation holds the final frame
				// instead of snapping back to the first.
				const float fraction = lifetime > 0.0f ? age / lifetime : 0.0f;
				const auto cell = static_cast<uint32_t>(fraction * static_cast<float>(cells));
				return std::min(start + cell, cells - 1);
			}
			case FlipbookMode::PingPong: {
				const uint32_t at = (start + WholeParticles(age * block.FlipbookRate)) % span;
				return at < cells ? at : span - at;
			}
			case FlipbookMode::Loop:
			case FlipbookMode::Random:
				break;
			}
			return (start + WholeParticles(age * block.FlipbookRate)) % cells;
		}
	}

	// --- the sampled curves --------------------------------------------------

	namespace {
		// How far a curve's value may be off at an age, between its keypoints as the value is.
		float EnvelopeAt(const core::NumberSequence &sequence, float age) {
			core::NumberSequence envelope = sequence;
			for (uint32_t index = 0; index < envelope.Count; index++)
				envelope.Keypoints[index].Value = envelope.Keypoints[index].Envelope;
			return envelope.Evaluate(age);
		}
	}

	void SampleCurves(const ParticleEmitter &emitter, ParticleCurves &out, bool solid) {
		out.Spread = false;
		for (uint32_t index = 0; index < CURVE_SAMPLES; index++) {
			// **The last sample is at time 1 and not at 15/16**, which is off by
			// one in the direction that shows: a size curve ending at zero would
			// never reach zero, so every particle would pop out of existence at
			// its final width instead of shrinking away.
			const float age = static_cast<float>(index) / static_cast<float>(CURVE_SAMPLES - 1);

			out.Size[index] = SampleHeld(emitter.Size.Evaluate(age));
			out.SizeSpread[index] = std::abs(SampleHeld(EnvelopeAt(emitter.Size, age)));
			out.Spread = out.Spread || out.SizeSpread[index] > 0.0f;
			out.Alpha[index] = 1.0f - SampleHeld(emitter.Transparency.Evaluate(age));
			out.Squash[index] = SampleHeld(emitter.Squash.Evaluate(age));
			// A mesh's brightness is its glow, and its colour what it reflects.
			out.Colour[index] =
				PackRgb(emitter.Colour.Evaluate(age), solid ? 1.0f : emitter.Brightness, out.Glow[index]);
			if (solid) out.Glow[index] = 1.0f;
		}
	}

	void HoldToWhite(ParticleCurves &curves) {
		for (uint32_t index = 0; index < CURVE_SAMPLES; index++) {
			const float glow = std::exchange(curves.Glow[index], 1.0f);
			uint32_t held = 0;
			for (uint32_t shift = 0; shift < 24; shift += 8) {
				const float channel = static_cast<float>((curves.Colour[index] >> shift) & 0xFFu) * glow;
				held |= static_cast<uint32_t>(std::min(channel + 0.5f, 255.0f)) << shift;
			}
			curves.Colour[index] = held;
		}
	}

	namespace {
		// Where one age lands in a sampled curve: the pair of samples either
		// side of it and how far between them it is.
		//
		// **One age, four curves, and it used to be resolved four times.** The
		// step loop asks `Size`, `Squash`, `Alpha` and `Colour` for the *same*
		// particle age, and each call clamped, scaled, truncated, took a min and
		// subtracted to find the same pair of indices and the same fraction.
		// Three quarters of that is arithmetic done to reach an answer already
		// in hand.
		//
		// It is a small thing in a release build, where the compiler can see
		// through four inlined calls and common up the work. It is not a small
		// thing at `-O0`, which is what `dev` builds first-party code at and
		// therefore what anybody profiling this engine is looking at: nothing is
		// inlined, so those are four real calls doing the same six operations on
		// their own stack frames, half a million times a tick.
		struct CurveCursor {
			uint32_t Low = 0;
			uint32_t High = 0;
			float Fraction = 0.0f;
		};

		CurveCursor CurveAt(float age) {
			const float scaled = std::clamp(age, 0.0f, 1.0f) * static_cast<float>(CURVE_SAMPLES - 1);

			CurveCursor cursor;
			cursor.Low = static_cast<uint32_t>(scaled);
			cursor.High = std::min(cursor.Low + 1, CURVE_SAMPLES - 1);
			cursor.Fraction = scaled - static_cast<float>(cursor.Low);
			return cursor;
		}

		float SampleCurve(const float (&samples)[CURVE_SAMPLES], const CurveCursor &cursor) {
			return samples[cursor.Low] + (samples[cursor.High] - samples[cursor.Low]) * cursor.Fraction;
		}

		uint32_t SampleColourCurve(const uint32_t (&samples)[CURVE_SAMPLES], const CurveCursor &cursor);
	}

	float SampleAt(const float (&samples)[CURVE_SAMPLES], float age) {
		return SampleCurve(samples, CurveAt(age));
	}

	uint32_t SampleColourAt(const uint32_t (&samples)[CURVE_SAMPLES], float age) {
		return SampleColourCurve(samples, CurveAt(age));
	}

	namespace {
		uint32_t SampleColourCurve(const uint32_t (&samples)[CURVE_SAMPLES], const CurveCursor &cursor) {
			const uint32_t low = cursor.Low;
			const uint32_t high = cursor.High;

			if (low == high || samples[low] == samples[high]) {
				return samples[low];
			}

			// **Integer lerp per channel, in the packed representation.** The
			// obvious alternative is to unpack to floats, lerp, and repack -
			// which is six divides and six multiplies for a value that lands in
			// eight bits. This is the same arithmetic in fixed point: an
			// eight-bit blend factor, three byte lerps, no conversion in either
			// direction.
			const auto factor = static_cast<uint32_t>(cursor.Fraction * 256.0f);
			uint32_t blended = 0;
			for (uint32_t shift = 0; shift < 24; shift += 8) {
				const uint32_t from = (samples[low] >> shift) & 0xFFu;
				const uint32_t to = (samples[high] >> shift) & 0xFFu;
				blended |= (((from * (256 - factor)) + (to * factor)) >> 8) << shift;
			}
			return blended;
		}
	}

	namespace {
		// Where an emitter parented to `parent` emits from, in world space.
		// An `Attachment` gives its resolved world frame and a part its
		// `Transform`, both already resolved because `ResolveAttachments` runs
		// first. Any other parent gives the origin, which is visible and so
		// better than emitting nothing.
		core::CFrame FrameOfParent(const ecs::Store &store, ecs::Entity parent) {
			if (parent == ecs::NULL_ENTITY) {
				return {};
			}

			// The attachment first, because an emitter on an attachment is the
			// arrangement every authored effect uses - a rocket's exhaust hangs off a
			// point on the rocket, not off the rocket's centre.
			if (const scene::Attachment *point = store.Get<scene::Attachment>(parent)) {
				return point->WorldFrame;
			}
			if (const scene::Transform *placement = store.Get<scene::Transform>(parent)) {
				return placement->Frame;
			}
			return {};
		}
	}

	namespace {
		// What the emitter's parent is doing, for `VelocityInheritance`.
		//
		// **Past any attachments, because an emitter on one is two parents from the
		// part that moves.** Everywhere else in this file one step is enough: a frame
		// and a half-extent both live on the immediate parent, and an attachment
		// carries its own frame. An attachment has no velocity, so stopping at it
		// would mean a rocket's exhaust inherited nothing.
		const scene::Motion *ParentMotion(const ecs::Store &store, ecs::Entity emitter) {
			ecs::Entity parent = store.ParentOf(emitter);
			core::CFrame local;
			if (parent != ecs::NULL_ENTITY && store.Get<scene::Attachment>(parent) != nullptr)
				parent = scene::AttachmentPart(store, parent, local);
			return parent == ecs::NULL_ENTITY ? nullptr : store.Get<scene::Motion>(parent);
		}
	}

	namespace {
		core::Vector3 HalfOfParent(const ecs::Store &store, ecs::Entity parent) {
			if (parent == ecs::NULL_ENTITY) return {};
			const scene::Bounds *bounds = store.Get<scene::Bounds>(parent);
			return bounds == nullptr ? core::Vector3{} : bounds->HalfExtent;
		}
	}

	core::Vector3 HalfExtentOf(const ecs::Store &store, ecs::Entity emitter) {
		return HalfOfParent(store, store.ParentOf(emitter));
	}

	namespace {
		// @return Whether the parent gives something else than it did.
		// @param half Half the size of its parent.
		bool RefreshSpawnParentState(
			const ecs::Store &store, ecs::Entity entity, const core::Vector3 &half, EmitterSpawnState &state
		) {
			core::Vector3 inherited;
			// A trail's particles take after the ones they are laid along instead.
			if (state.VelocityInheritance != 0.0f && !state.Trails) {
				if (const scene::Motion *motion = ParentMotion(store, entity)) {
					inherited = motion->Linear * state.VelocityInheritance;
				}
			}
			const bool changed = half != state.Half || inherited != state.Inherited;
			state.Half = half;
			state.Inherited = inherited;
			return changed;
		}

		void RefreshSpawnState(
			const ecs::Store &store,
			ecs::Entity entity,
			const ParticleEmitter &emitter,
			EmitterSpawnState &state
		) {
			state.Emission = scene::NormalOf(emitter.EmissionDirection);

			state.Speed = emitter.Speed;
			state.Lifetime = emitter.Lifetime;
			state.RotationSpeed = emitter.RotationSpeed;
			state.Rotation = emitter.Rotation;
			state.SpreadX = emitter.SpreadAngle.X * RADIANS_PER_DEGREE;
			state.SpreadY = emitter.SpreadAngle.Y * RADIANS_PER_DEGREE;
			state.ShapePartial = emitter.ShapePartial;
			state.Shape = emitter.Shape;
			state.ShapeStyle = emitter.ShapeStyle;
			state.ShapeDirection = emitter.ShapeDirection;
			state.VelocityInheritance = emitter.VelocityInheritance;
			state.EvenCount = static_cast<uint32_t>(std::max(emitter.EvenCount, 0));
			state.EvenTurned = emitter.EvenTurned;
			state.Trails = emitter.TrailOf != ecs::NULL_ENTITY;
			(void)RefreshSpawnParentState(store, entity, HalfExtentOf(store, entity), state);
		}

	}

	namespace detail {
		void RefreshRuntimeState(const ParticleEmitter &emitter, EmitterRuntime &runtime) {
			runtime.Longest = std::max(emitter.Lifetime.Maximum, 0.0f);
			runtime.Enabled = emitter.Enabled;
			runtime.ContinuousRate = emitter.Enabled && emitter.TrailOf == ecs::NULL_ENTITY
										 ? std::max(emitter.Rate, 0.0f) * std::max(emitter.TimeScale, 0.0f)
										 : 0.0f;
		}
	}

	namespace {
		// Whether an emitter makes particles without being asked for them.
		bool EmitsByItself(const EmitterBlock &block, const EmitterRuntime &runtime) {
			return runtime.Enabled && (runtime.ContinuousRate > 0.0f || block.RateOverDistance > 0.0f ||
									   (block.Source != NO_SLOT && block.TrailRate > 0.0f));
		}

		// Whether what an emitter's parent says is not all that can change it: how fast the part
		// goes, a field it lies in or the emitter whose particles it follows.
		bool
		AsksForItself(const EmitterBlock &block, const EmitterSpawnState &spawn, const EmitterSlot &slot) {
			return slot.Trail || spawn.VelocityInheritance != 0.0f ||
				   block.ForceField.Source != ecs::NULL_ENTITY;
		}

		// Particles a second that an emitter with `TrailOf` lays along each of the other's.
		float TrailRateOf(const ParticleEmitter &emitter, bool enabled) {
			return enabled ? std::max(emitter.Rate, 0.0f) * std::max(emitter.TimeScale, 0.0f) : 0.0f;
		}

		// How the rows of such an emitter are cut up.
		struct TrailRows {
			uint32_t Lanes = 1;
			uint32_t Each = 1;
		};

		// A lane for every source particle whose trail can still be seen, its own life over
		// included, and in it what is laid along one and still there.
		TrailRows TrailRowsFor(
			const ParticleEmitter &emitter,
			float rate,
			const EmitterBlock &source,
			const EmitterSpawnState &spawn,
			uint32_t ceiling
		) {
			const float life = std::max(emitter.Lifetime.Maximum, 0.0f);
			const float sourceLife = std::max(spawn.Lifetime.Maximum, 0.05f);
			if (emitter.MaxParticles > 0)
				ceiling = std::min(ceiling, static_cast<uint32_t>(emitter.MaxParticles));
			TrailRows rows;
			rows.Each = std::min(WholeParticles(std::ceil(rate * std::min(life, sourceLife))) + 2, ceiling);
			// Where there is no room for so many, the ones long left behind go first, and only
			// then does each lane get shorter.
			const float followed = static_cast<float>(source.Capacity) * (1.0f + life / sourceLife);
			rows.Lanes = std::clamp(
				std::min(WholeParticles(std::ceil(followed)), ceiling / rows.Each),
				std::min(source.Capacity, ceiling),
				ceiling
			);
			rows.Each = std::min(rows.Each, ceiling / rows.Lanes);
			return rows;
		}
	}

	// --- installation and block management -----------------------------------

	void InstallParticles(ecs::Store &store, uint32_t capacity, uint32_t maximumCapacity) {
		ParticleSystem system;
		system.Capacity = capacity;
		system.MaximumCapacity = std::max(capacity, maximumCapacity);
		system.Instances.resize(capacity);
		system.States.resize(capacity);
		store.SetResource(std::move(system));

		// **Observed here rather than wherever the first emitter is made**, which
		// is `Store::Observe`'s own warning about observing late: a component
		// observed after rows already exist has no dirty bits for them, so the
		// first write to an existing emitter would go unnoticed. Installing the
		// pool is the earliest point a world can be said to have particles in it.
		//
		// What this buys is the gate in `RefreshEmitters` that took the refresh
		// pass from 522 us to 74 us at a hundred thousand emitters. What it costs
		// is a dirty-bit column on the emitter table, which is one bit a row.
		store.Observe<ParticleEmitter>();
		store.Observe<EmitterSlot>();
		store.Observe<scene::Transform>();
		store.Observe<scene::Attachment>();
		store.Observe<scene::Bounds>();
		store.Observe<scene::Motion>();
		store.Observe<scene::VectorField2D>();
		store.Observe<scene::VectorField3D>();
		store.Observe<ecs::Hierarchy>();
		store.Observe<scene::ContentEffect>();
		store.Observe<ParticleMesh>();
	}

	namespace {
		// Grows a pool at most logarithmically and never beyond its stated ceiling.
		//
		// Blocks retain numeric row ranges, not pointers into either host vector, so
		// resizing preserves every existing allocation. Device-stepped worlds leave
		// both vectors empty and publish the new capacity to the renderer instead.
		bool GrowFor(ParticleSystem &system, uint32_t wanted) {
			const uint64_t required = static_cast<uint64_t>(system.Used) + wanted;
			if (required <= system.Capacity) {
				return true;
			}
			if (required > system.MaximumCapacity) {
				return false;
			}

			uint64_t grown = std::max<uint64_t>(system.Capacity, 1);
			while (grown < required) {
				grown = std::min<uint64_t>(grown * 2, system.MaximumCapacity);
			}

			const uint32_t previous = system.Capacity;
			system.Capacity = static_cast<uint32_t>(grown);
			if (!system.DeviceStepped) {
				system.Instances.resize(system.Capacity);
				system.States.resize(system.Capacity);
			}
			ENGINE_INFO(
				"particle pool grew from {} to {} rows ({} maximum)",
				previous,
				system.Capacity,
				system.MaximumCapacity
			);
			return true;
		}

	}

	namespace detail {
		// The smallest free range that holds it, and rows never handed out only when none
		// does. What is over stays free, so a large range serves many small blocks.
		bool Take(ParticleSystem &system, uint32_t wanted, uint32_t &first) {
			auto best = system.Free.end();
			for (auto at = system.Free.begin(); at != system.Free.end(); ++at) {
				if (at->second < wanted || (best != system.Free.end() && at->second >= best->second))
					continue;
				best = at;
				if (at->second == wanted) break;
			}
			if (best != system.Free.end()) {
				first = best->first;
				best->first += wanted;
				best->second -= wanted;
				if (best->second == 0) system.Free.erase(best);
				return true;
			}

			if (!GrowFor(system, wanted)) {
				return false;
			}
			first = system.Used;
			system.Used += wanted;
			return true;
		}

		// Joined with the free rows on either side. Without that a pool which held many
		// small blocks would have no room for a large one ever again.
		void Give(ParticleSystem &system, uint32_t first, uint32_t count) {
			if (count == 0) return;
			auto after = std::lower_bound(system.Free.begin(), system.Free.end(), std::pair{first, 0u});
			if (after != system.Free.end() && first + count == after->first) {
				count += after->second;
				after = system.Free.erase(after);
			}
			if (after != system.Free.begin()) {
				const auto before = std::prev(after);
				if (before->first + before->second == first) {
					first = before->first;
					count += before->second;
					after = system.Free.erase(before);
				}
			}
			if (first + count == system.Used)
				system.Used = first;
			else
				system.Free.insert(after, {first, count});
		}
	}

	namespace detail {
		// How many slots one emitter needs to sustain its own rate.
		//
		// Rate times the longest life it can draw, rounded up, plus one - the
		// plus one is what stops an emitter at exactly one particle a second with
		// a one-second life from oscillating between zero and one slot.
		uint32_t BlockSizeFor(const ParticleEmitter &emitter, uint32_t requested, uint32_t ceiling) {
			const float rate = std::max({emitter.Rate, emitter.RateOverDistance, 0.0f});
			const float steady = rate * std::max(emitter.Lifetime.Maximum, 0.0f);
			uint32_t slots = std::max(WholeParticles(std::ceil(steady)) + 1, requested);
			if (emitter.MaxParticles > 0) {
				slots = std::min(slots, static_cast<uint32_t>(emitter.MaxParticles));
			}
			return std::clamp(slots, 1u, ceiling);
		}
	}

	bool EmitParticles(ecs::Store &store, ecs::Entity emitter, uint32_t count) {
		const ParticleEmitter *authored = store.Get<ParticleEmitter>(emitter);
		// One that follows another's particles has no place to make any by itself.
		if (authored == nullptr || authored->TrailOf != ecs::NULL_ENTITY) {
			return false;
		}
		if (store.Has<InterfaceEmitter>(emitter)) {
			InterfaceEmitterSlot &flat = detail::InterfaceSlotOf(store, emitter);
			flat.Requested = static_cast<uint32_t>(
				std::min<uint64_t>(uint64_t(flat.Requested) + count, MAX_INTERFACE_EMITTER_PARTICLES)
			);
			return true;
		}
		EmitterSlot *slot = store.GetMutable<EmitterSlot>(emitter);
		if (slot == nullptr || count == 0) {
			return slot != nullptr;
		}

		// The script boundary writes only its entity's compact ECS row. Refresh
		// combines every request for this tick, avoiding a resource lookup and a
		// device-table invalidation for each individual Luau call.
		// The device counter is deliberately monotonic, but this ECS delta is not:
		// losing a whole burst through unsigned wrap is worse than clipping it to
		// the largest request one refresh can represent.
		const uint64_t requested = static_cast<uint64_t>(slot->Requested) + count;
		slot->Requested =
			static_cast<uint32_t>(std::min<uint64_t>(requested, std::numeric_limits<uint32_t>::max()));
		return true;
	}

	bool EmitParticlesAt(ecs::Store &store, ecs::Entity emitter, uint32_t count, const ParticleStart &start) {
		// A place in the world says nothing on a canvas, and nothing follows its particles.
		if (store.Has<InterfaceEmitter>(emitter)) return EmitParticles(store, emitter, count);
		const EmitterSlot *slot = store.Get<EmitterSlot>(emitter);
		const uint32_t before = slot == nullptr ? 0 : slot->Requested;
		const bool plain = !start.Placed && start.Follower == ecs::NULL_ENTITY &&
						   start.Velocity == Vector3{} && start.Scale == 1.0f;
		auto *system = plain ? nullptr : store.ResourceMutable<ParticleSystem>();
		if (system != nullptr && system->Births.size() >= MAX_PARTICLE_BIRTHS) return false;
		if (!EmitParticles(store, emitter, count)) return false;
		if (system != nullptr && count > 0)
			system->Births.push_back({.Emitter = emitter, .Start = start, .Count = count, .First = before});
		return true;
	}

	void ReserveParticles(ecs::Store &store, ecs::Entity emitter, uint32_t count) {
		auto *system = store.ResourceMutable<ParticleSystem>();
		if (system == nullptr || store.Has<InterfaceEmitter>(emitter)) return;
		if (count == 0)
			system->Reserved.erase(emitter.Id);
		else
			system->Reserved[emitter.Id] = count;
	}

	bool ClearParticles(ecs::Store &store, ecs::Entity emitter) {
		if (store.Get<ParticleEmitter>(emitter) == nullptr) {
			return false;
		}
		if (store.Has<InterfaceEmitter>(emitter)) {
			InterfaceEmitterSlot &flat = detail::InterfaceSlotOf(store, emitter);
			flat.Requested = 0;
			flat.ClearRequested = true;
			return true;
		}
		EmitterSlot *slot = store.GetMutable<EmitterSlot>(emitter);
		if (slot == nullptr) {
			return false;
		}
		slot->Requested = 0;
		slot->ClearRequested = true;
		if (auto *system = store.ResourceMutable<ParticleSystem>();
			system != nullptr && !system->Births.empty())
			std::erase_if(system->Births, [&](const ParticleBirths &burst) {
				return !burst.Resolved && burst.Emitter == emitter;
			});
		return true;
	}

	namespace {
		// The emitter's grade and hook shader, or neither without a row.
		scene::ContentEffect ContentOf(const ecs::Store &store, ecs::Entity entity) {
			const scene::ContentEffect *content = store.Get<scene::ContentEffect>(entity);
			return content == nullptr ? scene::ContentEffect{} : *content;
		}

		// Folds the authored fields `render::CollectParticleBatches` copies into
		// a batch, the emitter's `scene::ContentEffect` grade and shader and its
		// `ParticleMesh` among them. Keep the two lists the same.
		uint64_t BatchKeyOf(const ecs::Store &store, ecs::Entity entity, const ParticleEmitter &emitter) {
			const scene::ContentEffect content = ContentOf(store, entity);
			uint64_t key = 0xcbf29ce484222325ull;
			const auto fold = [&key](uint64_t value) {
				key ^= value;
				key *= 0x100000001b3ull;
			};
			fold(std::hash<core::Name>{}(emitter.Texture));
			fold(static_cast<uint64_t>(emitter.Flipbook));
			fold(std::bit_cast<uint32_t>(emitter.ZOffset));
			fold(std::bit_cast<uint32_t>(emitter.LightEmission));
			fold(std::bit_cast<uint32_t>(emitter.LightInfluence));
			fold(static_cast<uint64_t>(emitter.Orientation));
			fold(emitter.Additive ? 1u : 0u);
			fold(emitter.SoftParticles ? 1u : 0u);
			fold(std::bit_cast<uint32_t>(emitter.DepthFade));
			fold(std::bit_cast<uint32_t>(emitter.HaloSize));
			fold(std::bit_cast<uint32_t>(emitter.HaloStrength));
			fold(static_cast<uint64_t>(content.Effect));
			fold(std::hash<core::Name>{}(content.Shader));
			if (const ParticleMesh *mesh = store.Get<ParticleMesh>(entity); mesh != nullptr) {
				fold(std::hash<core::Name>{}(mesh->Mesh));
				fold(std::hash<core::Name>{}(mesh->FarMesh));
				for (const float value :
					 {mesh->SpinAxis.X,
					  mesh->SpinAxis.Y,
					  mesh->SpinAxis.Z,
					  mesh->FarDistance,
					  mesh->MaxDistance,
					  mesh->Roughness,
					  mesh->Metalness,
					  emitter.Brightness})
					fold(std::bit_cast<uint32_t>(value));
				fold(mesh->CastShadow ? 1u : 0u);
			}
			return key;
		}
	}

	size_t
	RefreshEmitters(ecs::Store &store, EmitterActivationPredicate activation, uint64_t activationRevision) {
		ENGINE_PROFILE_CAT("refresh emitters", core::ProfileCategory::Particles);

		auto *system = store.ResourceMutable<ParticleSystem>();
		if (system == nullptr) {
			return 0;
		}

		// Membership epochs read zero for a component nobody observes.
		store.Observe<scene::OutsideWorld>();

		// A script that clones a stored emitter, parents it into the world and
		// calls `Emit` does all three in one resume. The copy still carries the
		// template's `OutsideWorld` until the next sync, and its burst would be
		// dropped as storage, so a queued request brings the markers up to date.
		if (store.ComponentChangeVersion<EmitterSlot>() != system->EmitterSlotChangeVersion) {
			scene::SyncWorldMembership(store);
			system = store.ResourceMutable<ParticleSystem>();
		}

		const scene::TextureCatalogue *catalogue = store.Resource<scene::TextureCatalogue>();
		const uint64_t textureRevision = catalogue == nullptr ? 0 : catalogue->Revision;
		const bool catalogueChanged = system->TextureRevision != textureRevision;
		system->TextureRevision = textureRevision;
		const bool activationChanged = system->ActivationPolicyRevision != activationRevision;
		system->ActivationPolicyRevision = activationRevision;

		// An emitter that arrived from an authority has no slot of its own yet.
		{
			static thread_local std::vector<ecs::Entity> slotless;
			slotless.clear();
			store.Query<const ParticleEmitter>().Without<EmitterSlot, InterfaceEmitter>().Each(
				[](ecs::Entity entity, const ParticleEmitter &) { slotless.push_back(entity); }
			);
			for (const ecs::Entity entity : slotless)
				store.Set(entity, EmitterSlot{});
		}

		// **No emitter and nothing left to reclaim: nothing below can matter.**
		// The parent gather would otherwise collect and sort every moved
		// transform in the world each tick, which in a world of twenty thousand
		// moving parts and no particles was the whole cost of this system. The
		// change versions still advance so the first emitter starts from now.
		if (system->Statistics.Blocks == 0 && system->RetiringBlocks.empty() &&
			store.CountMatching<EmitterSlot>() == 0) {
			system->TransformChangeVersion = store.ComponentChangeVersion<scene::Transform>();
			system->AttachmentChangeVersion = store.ComponentChangeVersion<scene::Attachment>();
			system->BoundsChangeVersion = store.ComponentChangeVersion<scene::Bounds>();
			system->MotionChangeVersion = store.ComponentChangeVersion<scene::Motion>();
			system->VectorField2DChangeVersion = store.ComponentChangeVersion<scene::VectorField2D>();
			system->VectorField3DChangeVersion = store.ComponentChangeVersion<scene::VectorField3D>();
			system->HierarchyChangeVersion = store.ComponentChangeVersion<ecs::Hierarchy>();
			system->OutsideWorldMembership = store.ComponentMembershipVersion<scene::OutsideWorld>();
			system->EmitterChangeVersion = store.ComponentChangeVersion<ParticleEmitter>();
			system->ContentEffectChangeVersion = store.ComponentChangeVersion<scene::ContentEffect>();
			system->ParticleMeshChangeVersion = store.ComponentChangeVersion<ParticleMesh>();
			system->EmitterSlotChangeVersion = store.ComponentChangeVersion<EmitterSlot>();
			system->Statistics.EmitterClaimAttempts = 0;
			system->EmitterRows = 0;
			return 0;
		}

		// Parent frames are stable far more often than emitters spawn. List the moved
		// rows once while they are few, then leave every unchanged block's cached frame
		// alone. Otherwise each block compares its own parent with what it kept.
		static thread_local std::vector<uint64_t> movedParents;
		static thread_local std::vector<uint64_t> changedFields;
		movedParents.clear();
		changedFields.clear();
		bool fieldComponentsChanged = false;
		bool askParents = false;
		size_t moved = 0;
		{
			ENGINE_PROFILE_CAT("emitters.changed-parents", core::ProfileCategory::Particles);
			const size_t most = store.CountMatching<EmitterSlot>();
			const auto list = [&]<class T>(uint64_t &seen) {
				askParents = !ListWritten<T>(store, seen, most, movedParents) || askParents;
			};
			list.template operator()<scene::Transform>(system->TransformChangeVersion);
			list.template operator()<scene::Attachment>(system->AttachmentChangeVersion);
			list.template operator()<scene::Bounds>(system->BoundsChangeVersion);
			list.template operator()<scene::Motion>(system->MotionChangeVersion);
			if (askParents) movedParents.clear();

			fieldComponentsChanged = VisitWrittenSince<const scene::VectorField2D>(
										 store,
										 system->VectorField2DChangeVersion,
										 [](ecs::Entity entity, const scene::VectorField2D &) {
											 changedFields.push_back(entity.Id);
										 }
									 ) ||
									 fieldComponentsChanged;
			fieldComponentsChanged = VisitWrittenSince<const scene::VectorField3D>(
										 store,
										 system->VectorField3DChangeVersion,
										 [](ecs::Entity entity, const scene::VectorField3D &) {
											 changedFields.push_back(entity.Id);
										 }
									 ) ||
									 fieldComponentsChanged;
			std::sort(movedParents.begin(), movedParents.end());
			movedParents.erase(std::unique(movedParents.begin(), movedParents.end()), movedParents.end());
		}

		bool emitterHierarchyChanged = false;
		{
			ENGINE_PROFILE_CAT("emitters.changed-hierarchy", core::ProfileCategory::Particles);
			{
				VisitWrittenSince<const ecs::Hierarchy>(
					store, system->HierarchyChangeVersion, [&](ecs::Entity entity, const ecs::Hierarchy &) {
						emitterHierarchyChanged =
							emitterHierarchyChanged || store.Get<EmitterSlot>(entity) != nullptr;
						if (store.Get<scene::VectorField2D>(entity) != nullptr ||
							store.Get<scene::VectorField3D>(entity) != nullptr) {
							changedFields.push_back(entity.Id);
						}
					}
				);
			}
		}
		std::sort(changedFields.begin(), changedFields.end());
		changedFields.erase(std::unique(changedFields.begin(), changedFields.end()), changedFields.end());

		// **The block index lives on the emitter's own row**, as a component, so
		// finding an emitter's block is a column read rather than a search. That
		// is the same reason `ActiveCamera` names an entity rather than being
		// searched for.
		system->Statistics.EmitterClaimAttempts = 0;
		bool layoutChanged = false;
		bool residentChanged = false;
		uint32_t newSlotRefusals = 0;
		uint32_t newPoolRefusals = 0;
		const bool retryRefused = std::exchange(system->RetryRefused, false);

		const auto releaseBlock = [&](EmitterSlot &slot) {
			if (slot.Index == NO_SLOT || slot.Index >= system->Blocks.size()) {
				slot.Index = NO_SLOT;
				return;
			}

			const uint32_t index = slot.Index;
			EmitterBlock &block = system->Blocks[index];
			EmitterRuntime &runtime = system->RuntimeStates[index];
			if (system->DeviceStepped) {
				// The runtime total belongs to the old device block. The ECS delta may
				// have arrived after it was made and belongs to the replacement.
				// Keep it rather than copying the device's consumed-total counter.
			} else {
				// A capacity edit can release a block after scripts queued another
				// burst on its ECS row. Keep both queues for the replacement block.
				const uint64_t requested = static_cast<uint64_t>(slot.Requested) + runtime.Requested;
				slot.Requested = static_cast<uint32_t>(std::min<uint64_t>(requested, system->BlockCeiling));
			}
			if (block.Capacity > 0) {
				detail::Give(*system, block.First, block.Capacity);
				system->RetryRefused = true;
				layoutChanged = true;
				residentChanged = true;
			}
			block.Capacity = 0;
			runtime.Live = 0;
			runtime.Requested = 0;
			runtime.DeviceRetiring = false;
			std::erase(system->RetiringBlocks, index);
			block.Owner = ecs::NULL_ENTITY;
			block.ClaimedAt = 0;
			system->AskedAlone[index] = false;
			system->FrameParents[index] = ecs::NULL_ENTITY;
			system->FreeSlots.push_back(index);
			slot.Index = NO_SLOT;
			slot.ClearRequested = false;
			slot.Refused = false;
		};

		// Gives a block more rows when its emitter now needs them, or its new particles
		// take the place of living ones. The rows double, so a rate that climbs or wobbles
		// moves its block a few times and not each tick. It keeps them until it rests.
		// `longest` is how long a particle born so far can live.
		const auto widen = [&](ecs::Entity entity,
							   const ParticleEmitter &emitter,
							   EmitterSlot &slot,
							   float longest) {
			slot.Refused = false;
			EmitterBlock &block = system->Blocks[slot.Index];
			const uint32_t wanted = detail::BlockSizeFor(emitter, 0, system->BlockCeiling);
			if (!emitter.Enabled || wanted <= block.Capacity) return;
			const uint32_t limit =
				emitter.MaxParticles > 0
					? std::min(static_cast<uint32_t>(emitter.MaxParticles), system->BlockCeiling)
					: system->BlockCeiling;
			uint32_t rows = std::min(std::bit_ceil(wanted), limit), first = 0;
			if (!detail::Take(*system, rows, first)) {
				rows = wanted;
				if (!detail::Take(*system, rows, first)) {
					// It is asked again when rows come free.
					slot.Refused = true;
					ENGINE_WARN_EVERY(
						5.0,
						"particle emitter {}: no {} rows left of the pool's {}, so it makes fewer particles",
						entity.Id,
						wanted,
						system->MaximumCapacity
					);
					return;
				}
			}
			if (system->DeviceStepped) {
				system->Vacated.push_back({block.First, block.Capacity, longest});
			} else {
				const uint32_t live = system->RuntimeStates[slot.Index].Live;
				std::copy_n(system->States.begin() + block.First, live, system->States.begin() + first);
				std::copy_n(system->Instances.begin() + block.First, live, system->Instances.begin() + first);
				detail::Give(*system, block.First, block.Capacity);
				system->RetryRefused = true;
			}
			block.First = first;
			block.Capacity = rows;
			block.Revision++;
			layoutChanged = true;
			residentChanged = true;
		};

		// Whether something was asked of an emitter on its own row. The edits below write
		// those rows too.
		const bool queuedBefore =
			store.ComponentChangeVersion<EmitterSlot>() != system->EmitterSlotChangeVersion;

		// Pull authored data only for rows that changed. The steady claim pass
		// below walks `EmitterSlot`, which is a small runtime row instead of the
		// roughly 1.5 KiB authored component.
		size_t changedEmitters = 0;
		static thread_local std::vector<ecs::Entity> edited;
		edited.clear();
		{
			ENGINE_PROFILE_CAT("emitters.changed-authored", core::ProfileCategory::Particles);
			{
				VisitWrittenSince<ParticleEmitter>(
					store, system->EmitterChangeVersion, [&](ecs::Entity entity, ParticleEmitter &emitter) {
						changedEmitters++;
						EmitterSlot *slot = store.GetMutable<EmitterSlot>(entity);
						if (slot == nullptr) {
							return;
						}

						slot->Enabled = emitter.Enabled;
						slot->Configured = true;
						slot->Refused = false;
						const bool wasTrail = slot->Trail;
						slot->Trail = emitter.TrailOf != ecs::NULL_ENTITY;
						edited.push_back(entity);

						if (slot->Index == NO_SLOT || slot->Index >= system->Blocks.size()) {
							return;
						}
						const uint64_t batchKey = BatchKeyOf(store, entity, emitter);
						if (system->BatchKeys[slot->Index] != batchKey) {
							system->BatchKeys[slot->Index] = batchKey;
							layoutChanged = true;
						}

						EmitterBlock &block = system->Blocks[slot->Index];
						EmitterRuntime &runtime = system->RuntimeStates[slot->Index];
						RefreshSpawnState(store, entity, emitter, system->SpawnStates[slot->Index]);
						const float longest = runtime.Longest;
						detail::RefreshRuntimeState(emitter, runtime);
						block.RateOverDistance = slot->Trail ? 0.0f : emitter.RateOverDistance;
						const bool continuouslyEmitting = EmitsByItself(block, runtime);
						if (system->DeviceStepped && !continuouslyEmitting && runtime.Live > 0 &&
							!runtime.DeviceRetiring) {
							runtime.DeviceRetiring = true;
							runtime.Idle = 0.0f;
							runtime.Live = std::max(runtime.Live, 1u);
							system->RetiringBlocks.push_back(slot->Index);
						} else if (continuouslyEmitting && runtime.DeviceRetiring) {
							runtime.DeviceRetiring = false;
							runtime.Idle = 0.0f;
							std::erase(system->RetiringBlocks, slot->Index);
						}
						// Spawn state and the rate now live in the resident parameter table.
						// Every authored emitter write therefore invalidates that row even when
						// its playback and force fields happened to stay equal.
						block.Revision++;
						residentChanged = true;
						if (block.ParticleLimit != emitter.MaxParticles || wasTrail != slot->Trail) {
							releaseBlock(*slot);
							return;
						}
						if (!slot->Trail) widen(entity, emitter, *slot, std::max(longest, runtime.Longest));

						(void)ApplyAttitude(store, entity, emitter, block);
						SampleCurves(emitter, block.Curves, block.Solid);
						block.CurveRevision++;
						residentChanged = true;
						if (detail::ApplyPlayback(store, emitter, block, true, catalogueChanged)) {
							block.Revision++;
						}
					}
				);
			}
		}
		bool gradesChanged = false;
		// A grade or a mesh written on an emitter changes its batch. A grade changes
		// nothing it simulates; a mesh changes only how the pool's bits are read.
		const auto regrade = [&](ecs::Entity entity) {
			const ParticleEmitter *emitter = store.Get<ParticleEmitter>(entity);
			const EmitterSlot *slot = store.Get<EmitterSlot>(entity);
			if (emitter == nullptr || slot == nullptr || slot->Index >= system->BatchKeys.size()) return;
			EmitterBlock &block = system->Blocks[slot->Index];
			if (ApplyAttitude(store, entity, *emitter, block)) {
				SampleCurves(*emitter, block.Curves, block.Solid);
				block.CurveRevision++;
				block.Revision++;
				residentChanged = true;
				gradesChanged = true;
			}
			const uint64_t batchKey = BatchKeyOf(store, entity, *emitter);
			if (system->BatchKeys[slot->Index] != batchKey) {
				system->BatchKeys[slot->Index] = batchKey;
				layoutChanged = true;
				gradesChanged = true;
			}
		};
		VisitWrittenSince<const scene::ContentEffect>(
			store, system->ContentEffectChangeVersion, [&](ecs::Entity entity, const scene::ContentEffect &) {
				regrade(entity);
			}
		);
		VisitWrittenSince<const ParticleMesh>(
			store, system->ParticleMeshChangeVersion, [&](ecs::Entity entity, const ParticleMesh &) {
				regrade(entity);
			}
		);

		const uint64_t slotChangeVersion = store.ComponentChangeVersion<EmitterSlot>();
		const bool queuedOperations = system->EmitterSlotChangeVersion != slotChangeVersion;

		// Tells the bursts waiting on an emitter's row which block they went to, and
		// their place among all it was asked for.
		const auto resolveBirths = [&](ecs::Entity entity, uint32_t index, uint32_t before, uint32_t taken) {
			for (ParticleBirths &burst : system->Births) {
				if (burst.Resolved || burst.Emitter != entity) continue;
				burst.Count = burst.First >= taken ? 0 : std::min(burst.Count, taken - burst.First);
				burst.First += before;
				burst.Block = index;
				burst.Generation = system->Blocks[index].Generation;
				// What a device pool numbers them, when only bursts are born there.
				burst.Index = burst.First;
				burst.Numbered = system->DeviceStepped;
				burst.Resolved = true;
			}
		};

		size_t emitterRows = 0;
		{
			ENGINE_PROFILE_CAT("emitters.count", core::ProfileCategory::Particles);
			emitterRows = store.CountMatching<EmitterSlot>();
		}
		const bool explicitlyRequested = std::exchange(system->RefreshRequested, false);
		const uint64_t outsideMembership = store.ComponentMembershipVersion<scene::OutsideWorld>();
		const bool membershipChanged =
			std::exchange(system->OutsideWorldMembership, outsideMembership) != outsideMembership;
		if (!membershipChanged && changedEmitters == 0 && !gradesChanged && !emitterHierarchyChanged &&
			!askParents && movedParents.empty() && changedFields.empty() && !catalogueChanged &&
			!activationChanged && !retryRefused && !queuedOperations && !explicitlyRequested &&
			emitterRows == system->EmitterRows) {
			return system->Statistics.Blocks;
		}

		// Most ticks only move a few parts or edit a few emitters. Then only those that this
		// can concern are claimed again, and the blocks of all others stand as they are.
		static thread_local std::vector<uint32_t> asked;
		asked.clear();
		bool narrow = system->DeviceStepped && !membershipChanged && !gradesChanged &&
					  !emitterHierarchyChanged && !fieldComponentsChanged && changedFields.empty() &&
					  !catalogueChanged && !activationChanged && !retryRefused && !queuedBefore &&
					  !explicitlyRequested && emitterRows == system->EmitterRows;
		for (size_t at = 0; narrow && at < edited.size(); at++) {
			const EmitterSlot *slot = store.Get<EmitterSlot>(edited[at]);
			if (slot == nullptr) continue;
			if (slot->Index < system->Blocks.size())
				system->AskedAlone[slot->Index] = true;
			else
				// One that is off and has no block gets none.
				narrow = !slot->Enabled && slot->Requested == 0;
		}

		// What a part or an attachment says to the emitters below it. They mostly come one after
		// another, so it is asked once for all of them.
		struct ParentSays {
			ecs::Entity Parent;
			core::CFrame Frame;
			core::Vector3 Half;
			std::optional<uint32_t> Cuts;
		};
		ParentSays last;
		const auto ask = [&](ecs::Entity parent) -> ParentSays & {
			if (parent != last.Parent)
				last = {parent, FrameOfParent(store, parent), HalfOfParent(store, parent), std::nullopt};
			return last;
		};

		if (narrow) {
			ENGINE_PROFILE_CAT("emitters.ask", core::ProfileCategory::Particles);
			ecs::Entity parent;
			bool parentMoved = false;
			for (uint32_t index = 0; index < system->Blocks.size(); index++) {
				if (system->AskedAlone[index]) {
					asked.push_back(index);
					continue;
				}
				if (system->FrameParents[index] == ecs::NULL_ENTITY) continue;
				if (system->FrameParents[index] != parent) {
					parent = system->FrameParents[index];
					parentMoved =
						askParents ? !SameFrame(ask(parent).Frame, system->Blocks[index].Frame) ||
										 ask(parent).Half != system->SpawnStates[index].Half
								   : std::binary_search(movedParents.begin(), movedParents.end(), parent.Id);
				}
				if (parentMoved) asked.push_back(index);
			}
		} else {
			// A generation stamp makes the claim walk itself mark survivors. Only the
			// once-per-four-billion wrap needs to clear the retained stamps.
			system->ClaimGeneration++;
			if (system->ClaimGeneration == 0) {
				for (EmitterBlock &block : system->Blocks) {
					block.ClaimedAt = 0;
				}
				system->ClaimGeneration = 1;
			}
			system->Statistics.EmittersRefused = 0;
		}
		const uint32_t claimGeneration = system->ClaimGeneration;

		// A catalogue revision is rare and is the one steady-state event that
		// needs the emitter's texture sequence without an authored row changing.
		if (catalogueChanged) {
			store.Each<const ParticleEmitter, EmitterSlot>(
				[&](ecs::Entity, const ParticleEmitter &emitter, EmitterSlot &slot) {
					if (slot.Index >= system->Blocks.size()) {
						return;
					}
					EmitterBlock &block = system->Blocks[slot.Index];
					if (detail::ApplyPlayback(store, emitter, block, false, true)) {
						block.Revision++;
						residentChanged = true;
					}
				}
			);
		}

		// **Three spans, and the split is where the three costs actually are.**
		// The claim walk is proportional to *emitters* and is where the curve
		// sampling lives; the reclaim sweep is proportional to blocks ever
		// allocated, which is not the same number and does not come back down;
		// and the compaction below is what stops the second from growing
		// forever. A single `refresh emitters` bar could say none of that.
		{
			ENGINE_PROFILE_CAT("emitters.claim", core::ProfileCategory::Particles);

			// An emitter that has left Workspace gives its block back at once,
			// particles in the air included, as Roblox stops drawing it. Its
			// queued `Emit` requests are dropped. Only rows that hold a block or
			// a request are touched, and only on a membership or slot change, so
			// templates in storage cost nothing on a quiet tick.
			if (membershipChanged || queuedOperations) {
				store.Query<EmitterSlot>().With<scene::OutsideWorld>().Each([&](ecs::Entity,
																				EmitterSlot &slot) {
					if (slot.Index != NO_SLOT) {
						if (slot.Index < system->Blocks.size()) system->Blocks[slot.Index].Generation++;
						releaseBlock(slot);
					}
					slot.Requested = 0;
					slot.ClearRequested = false;
				});
			}

			// The block an emitter with `TrailOf` follows, or `NO_SLOT`. Trails are not laid
			// along trails.
			const auto sourceOf = [&](const ParticleEmitter &emitter) {
				if (!store.Alive(emitter.TrailOf)) return NO_SLOT;
				const EmitterSlot *source = store.Get<EmitterSlot>(emitter.TrailOf);
				if (source == nullptr || source->Trail || source->Index >= system->Blocks.size())
					return NO_SLOT;
				return system->Blocks[source->Index].Capacity > 0 ? source->Index : NO_SLOT;
			};

			const auto claim = [&](ecs::Entity entity, EmitterSlot &slot) {
				const ParticleEmitter *trail = slot.Trail ? store.Get<ParticleEmitter>(entity) : nullptr;
				const uint32_t source = trail == nullptr ? NO_SLOT : sourceOf(*trail);

				const bool eligible = activation == nullptr || activation(store, entity);
				const bool continuouslyEnabled = slot.Enabled && eligible;

				// An emitter that is off and has nothing left alive gives its
				// block back. One that is off and still has particles keeps it,
				// because disabling must not kill what is already in the air -
				// `ParticleEmitter::Enabled` carries the argument.
				bool holds = slot.Index != NO_SLOT && slot.Index < system->Blocks.size();
				if (holds && source != NO_SLOT) {
					// One whose source or whose own settings have outgrown its rows starts over.
					const EmitterBlock &block = system->Blocks[slot.Index];
					const TrailRows wanted = TrailRowsFor(
						*trail,
						TrailRateOf(*trail, continuouslyEnabled),
						system->Blocks[source],
						system->SpawnStates[source],
						system->TrailCeiling
					);
					if (wanted.Lanes > block.Lanes || wanted.Each > block.Capacity / block.Lanes) {
						releaseBlock(slot);
						holds = false;
					}
				}
				if (!holds && slot.ClearRequested) {
					slot.ClearRequested = false;
				}
				if (holds) {
					system->Blocks[slot.Index].ClaimedAt = claimGeneration;
				}
				if (holds) {
					EmitterBlock &block = system->Blocks[slot.Index];
					EmitterRuntime &runtime = system->RuntimeStates[slot.Index];
					if (slot.Refused && retryRefused && trail == nullptr)
						if (const auto *emitter = store.Get<ParticleEmitter>(entity); emitter != nullptr)
							widen(entity, *emitter, slot, runtime.Longest);
					if (runtime.Enabled != continuouslyEnabled) {
						if (continuouslyEnabled) {
							const ParticleEmitter *emitter = store.Get<ParticleEmitter>(entity);
							if (emitter != nullptr) {
								detail::RefreshRuntimeState(*emitter, runtime);
							}
						} else {
							runtime.Enabled = false;
							runtime.ContinuousRate = 0.0f;
						}
						block.Revision++;
						residentChanged = true;
					}

					if (trail != nullptr) {
						const float rate = TrailRateOf(*trail, continuouslyEnabled);
						if (block.Source != source || block.TrailRate != rate) {
							block.Source = source;
							block.TrailRate = rate;
							block.Revision++;
							residentChanged = true;
						}
					}
					const bool continuouslyEmitting = EmitsByItself(block, runtime);
					if (system->DeviceStepped && !continuouslyEmitting && runtime.Live > 0 &&
						!runtime.DeviceRetiring) {
						runtime.DeviceRetiring = true;
						runtime.Idle = 0.0f;
						runtime.Live = std::max(runtime.Live, 1u);
						system->RetiringBlocks.push_back(slot.Index);
					} else if (continuouslyEmitting && runtime.DeviceRetiring) {
						runtime.DeviceRetiring = false;
						runtime.Idle = 0.0f;
						std::erase(system->RetiringBlocks, slot.Index);
					}

					if (slot.ClearRequested) {
						block.Generation++;
						block.Revision++;
						residentChanged = true;
						runtime.Live = 0;
						runtime.Spawned = 0;
						runtime.Requested = 0;
						runtime.Pending = 0.0f;
						runtime.Idle = 0.0f;
						runtime.RatePhasePending = true;
						slot.ClearRequested = false;
					}

					// Script calls collect on the ECS row. Fold them into the compact
					// resident state once, after all scripts for this tick have run.
					// A device block therefore receives one revised request total even
					// when Luau called `Emit` thousands of times.
					if (slot.Requested > 0) {
						const uint32_t queued = std::min(slot.Requested, system->BlockCeiling);
						slot.Requested = 0;
						const uint32_t previous = runtime.Requested;
						if (system->DeviceStepped) {
							// The device records the total it has consumed. Add one capped
							// batch delta so later ticks stay visible without a readback.
							runtime.Requested += queued;
						} else {
							const uint64_t requested = static_cast<uint64_t>(previous) + queued;
							runtime.Requested =
								static_cast<uint32_t>(std::min<uint64_t>(requested, system->BlockCeiling));
						}
						resolveBirths(entity, slot.Index, previous, runtime.Requested - previous);
						if (system->DeviceStepped && runtime.Requested != previous) {
							block.Revision++;
							residentChanged = true;
							if (!continuouslyEmitting) {
								// A manual burst on a disabled device emitter has a fresh
								// lifetime. Keep its block resident until that lifetime has
								// elapsed, even when a prior clear or retirement left it empty.
								runtime.Idle = 0.0f;
								runtime.Live = std::max(runtime.Live, 1u);
								if (!runtime.DeviceRetiring) {
									runtime.DeviceRetiring = true;
									system->RetiringBlocks.push_back(slot.Index);
								}
							}
						}
					}

					if (!continuouslyEmitting && (system->DeviceStepped || runtime.Requested == 0) &&
						runtime.Live == 0) {
						releaseBlock(slot);
						return;
					}

					// Resolve parent-derived state only when the relationship changed
					// or an observed transform, attachment, bounds or motion row moved. The
					// steady path is one retained-entity comparison and a binary
					// search rather than two sparse-column lookups per emitter. A
					// reparent writes the emitter's own observed `Hierarchy` row, so
					// with no such write this tick the retained parent is current.
					const ecs::Entity parent =
						emitterHierarchyChanged ? store.ParentOf(entity) : system->FrameParents[slot.Index];
					const bool parentChanged = system->FrameParents[slot.Index] != parent;
					const bool parentMoved =
						askParents || std::binary_search(movedParents.begin(), movedParents.end(), parent.Id);
					if (parentChanged || parentMoved) {
						ParentSays &says = ask(parent);
						const core::CFrame &frame = says.Frame;
						const bool placed = !SameFrame(frame, block.Frame);
						if (placed) {
							if (!says.Cuts) says.Cuts = CutsOf(store, parent);
							const uint32_t cuts = *says.Cuts;
							const bool cut =
								std::exchange(system->FrameCuts[slot.Index], cuts) != cuts && !parentChanged;
							if (!cut && continuouslyEnabled && block.RateOverDistance > 0.0f) {
								const float distanceDebt =
									(frame.Position - block.Frame.Position).Magnitude() *
									block.RateOverDistance;
								runtime.Pending += distanceDebt;
								if (system->DeviceStepped) {
									const uint32_t owed = WholeParticles(runtime.Pending);
									runtime.Pending -= static_cast<float>(owed);
									runtime.Requested += owed;
								}
							}
							block.Frame = frame;
						}
						const bool given = RefreshSpawnParentState(
							store, entity, says.Half, system->SpawnStates[slot.Index]
						);
						if (placed || given || parentChanged) {
							moved++;
							block.Revision++;
							residentChanged = true;
						}
						system->FrameParents[slot.Index] = parent;
					}

					const ecs::Entity field = block.ForceField.Source;
					const bool fieldMoved =
						field != ecs::NULL_ENTITY &&
						(askParents ||
						 std::binary_search(movedParents.begin(), movedParents.end(), field.Id));
					const bool fieldChanged =
						std::binary_search(changedFields.begin(), changedFields.end(), field.Id);
					// A new, nearer field is not in the retained sample yet. Walk only
					// on a field edit so quiet emitters still take the cached fast path.
					bool changedFieldAncestor = false;
					for (ecs::Entity ancestor = entity;
						 !changedFields.empty() && ancestor != ecs::NULL_ENTITY;
						 ancestor = store.ParentOf(ancestor)) {
						changedFieldAncestor =
							std::binary_search(changedFields.begin(), changedFields.end(), ancestor.Id);
						if (changedFieldAncestor) {
							break;
						}
					}
					const bool fieldRemoved =
						fieldComponentsChanged && field != ecs::NULL_ENTITY &&
						(block.ForceField.TwoDimensional ? store.Get<scene::VectorField2D>(field) == nullptr
														 : store.Get<scene::VectorField3D>(field) == nullptr);
					if (emitterHierarchyChanged || parentChanged || fieldMoved || fieldChanged ||
						changedFieldAncestor || fieldRemoved) {
						const scene::VectorFieldSample found = scene::ResolveVectorField(store, entity);
						if (!SameField(found, block.ForceField)) {
							block.ForceField = found;
							block.Revision++;
							residentChanged = true;
						}
					}
					system->AskedAlone[slot.Index] =
						AsksForItself(block, system->SpawnStates[slot.Index], slot);
					return;
				}

				if (!eligible || (!slot.Enabled && slot.Requested == 0)) {
					return;
				}
				if (slot.Refused && !retryRefused) {
					system->Statistics.EmittersRefused++;
					return;
				}
				slot.Refused = false;

				const ParticleEmitter *emitter = store.Get<ParticleEmitter>(entity);
				if (emitter == nullptr) {
					return;
				}
				const bool continuouslyEmitting =
					continuouslyEnabled &&
					(trail != nullptr ? source != NO_SLOT && TrailRateOf(*trail, true) > 0.0f
									  : (emitter->Rate > 0.0f && emitter->TimeScale > 0.0f) ||
											emitter->RateOverDistance > 0.0f);
				if (!continuouslyEmitting && slot.Requested == 0) {
					return;
				}
				uint32_t first = 0;
				uint32_t expected = slot.Requested;
				if (const auto held = system->Reserved.find(entity.Id); held != system->Reserved.end())
					expected = std::max(expected, held->second);
				TrailRows lanes;
				if (trail != nullptr)
					lanes = TrailRowsFor(
						*trail,
						// Room for a rate that climbs a little.
						TrailRateOf(*trail, true) * 1.25f,
						system->Blocks[source],
						system->SpawnStates[source],
						system->TrailCeiling
					);
				const uint32_t wanted = trail != nullptr
											? lanes.Lanes * lanes.Each
											: detail::BlockSizeFor(*emitter, expected, system->BlockCeiling);
				// **The ceiling is on rows in use, not rows ever made** - which
				// is what `MAX_EMITTER_SLOTS` has always claimed to be. A free
				// row costs nothing to take, so it is only a fresh one that has
				// to fit under the cap.
				const bool recycling = !system->FreeSlots.empty();
				const bool noSlot = !recycling && system->Blocks.size() >= MAX_EMITTER_SLOTS;
				system->Statistics.EmitterClaimAttempts++;
				if (noSlot || !detail::Take(*system, wanted, first)) {
					// **Two causes on one counter, and they need different
					// fixes.** Out of emitter rows is a scene with too many
					// effects; out of pool is a scene whose effects each want
					// too many particles. Either way the effect never
					// appears and nothing else says so.
					if (noSlot) {
						newSlotRefusals++;
					} else {
						newPoolRefusals++;
					}
					system->Statistics.EmittersRefused++;
					slot.Refused = true;
					return;
				}

				EmitterBlock block;
				block.First = first;
				block.Capacity = wanted;
				block.Owner = entity;
				block.ClaimedAt = claimGeneration;
				block.ParticleLimit = emitter->MaxParticles;
				if (trail != nullptr) {
					block.Source = source;
					block.Lanes = lanes.Lanes;
					block.TrailRate = TrailRateOf(*trail, true);
				} else {
					block.RateOverDistance = emitter->RateOverDistance;
				}
				block.ForceField = scene::ResolveVectorField(store, entity);

				EmitterRuntime runtime;
				runtime.Requested = std::min(std::exchange(slot.Requested, 0u), system->BlockCeiling);
				detail::RefreshRuntimeState(*emitter, runtime);
				runtime.Enabled = emitter->Enabled && eligible;
				if (!runtime.Enabled) {
					runtime.ContinuousRate = 0.0f;
				}
				if (system->DeviceStepped) {
					runtime.Live = 1;
				}

				// **A fresh block owes one particle immediately.**
				//
				// The accumulator adds `Rate * delta` per frame, so an emitter at
				// a low rate produces nothing for `1 / Rate` seconds after it is
				// enabled - a fifth of a particle a second waits five seconds, and
				// what an author sees is an effect that does not work. They turn
				// the rate up, get a crowd, and never find out the first one was
				// merely late.
				//
				// Starting the accumulator owing one makes "enable it and it
				// starts" true at every rate. It is not free particles: the debt
				// is subtracted like any other, so the *steady* rate is unchanged
				// and only the first particle moves.
				runtime.Pending = runtime.Enabled && emitter->Rate > 0.0f && trail == nullptr ? 1.0f : 0.0f;
				(void)ApplyAttitude(store, entity, *emitter, block);
				SampleCurves(*emitter, block.Curves, block.Solid);
				detail::ApplyPlayback(store, *emitter, block);
				const ecs::Entity parent = store.ParentOf(entity);
				block.Frame = FrameOfParent(store, parent);
				EmitterSpawnState spawnState;
				RefreshSpawnState(store, entity, *emitter, spawnState);

				// **The generation is carried over and advanced, not reset**,
				// which is the whole point of it: whatever the last tenant of
				// these rows left behind is stamped with the number this one
				// is leaving behind, so the step reads it as death. Starting
				// again at one would make a block agree with its predecessor.
				if (recycling) {
					const uint32_t reused = system->FreeSlots.back();
					system->FreeSlots.pop_back();
					const EmitterBlock &previous = system->Blocks[reused];
					block.Generation = previous.Generation + 1;

					// Carried over for `Generation`'s reason and one more: the
					// renderer's copy of what it uploaded is indexed by block,
					// so a recycled row that started its count again would
					// agree with a record describing the emitter that has gone.
					block.Revision = previous.Revision + 1;
					block.CurveRevision = previous.CurveRevision + 1;
					slot.Index = reused;
					system->Blocks[reused] = block;
					system->SpawnStates[reused] = spawnState;
					system->RuntimeStates[reused] = runtime;
					system->FrameParents[reused] = parent;
					system->FrameCuts[reused] = CutsOf(store, parent);
					system->BatchKeys[reused] = BatchKeyOf(store, entity, *emitter);
				} else {
					slot.Index = static_cast<uint32_t>(system->Blocks.size());
					system->Blocks.push_back(block);
					system->SpawnStates.push_back(spawnState);
					system->RuntimeStates.push_back(runtime);
					system->FrameParents.push_back(parent);
					system->FrameCuts.push_back(CutsOf(store, parent));
					system->BatchKeys.push_back(BatchKeyOf(store, entity, *emitter));
					system->AskedAlone.push_back(false);
				}
				system->AskedAlone[slot.Index] = AsksForItself(block, spawnState, slot);
				resolveBirths(entity, slot.Index, 0, runtime.Requested);
				if (system->DeviceStepped && !runtime.Enabled) {
					system->RuntimeStates[slot.Index].DeviceRetiring = true;
					system->RetiringBlocks.push_back(slot.Index);
				}
				slot.Refused = false;
				layoutChanged = true;
				residentChanged = true;
			};

			// Those that follow others come after them, so that they see the blocks they got.
			static thread_local std::vector<ecs::Entity> trails;
			trails.clear();
			const auto claimOrWait = [&](ecs::Entity entity, EmitterSlot &slot) {
				if (!slot.Configured) {
					const ParticleEmitter *emitter = store.Get<ParticleEmitter>(entity);
					if (emitter == nullptr) {
						return;
					}
					slot.Enabled = emitter->Enabled;
					slot.Trail = emitter->TrailOf != ecs::NULL_ENTITY;
					slot.Configured = true;
				}
				if (slot.Trail)
					trails.push_back(entity);
				else
					claim(entity, slot);
			};
			if (narrow) {
				for (const uint32_t index : asked) {
					const ecs::Entity entity = system->Blocks[index].Owner;
					if (EmitterSlot *slot = store.GetMutable<EmitterSlot>(entity)) claimOrWait(entity, *slot);
				}
			} else {
				store.Query<EmitterSlot>().Without<scene::OutsideWorld>().Each(claimOrWait);
			}
			for (const ecs::Entity entity : trails)
				if (EmitterSlot *slot = store.GetMutable<EmitterSlot>(entity)) claim(entity, *slot);
		}
		if (newSlotRefusals + newPoolRefusals > 0) {
			// One diagnostic per refresh, not one formatting and rate-limit lookup
			// per refused row. A pathological scene can encounter the cap hundreds
			// of thousands of times in one tick, while the useful fact is the two
			// causes and the pool state after that claim pass.
			ENGINE_WARN_EVERY(
				5.0,
				"{} emitter(s) refused: {} without an emitter slot, {} without pool room "
				"({} of {} slots, {} of {} particle rows used)",
				newSlotRefusals + newPoolRefusals,
				newSlotRefusals,
				newPoolRefusals,
				system->Blocks.size(),
				MAX_EMITTER_SLOTS,
				system->Used,
				system->Capacity
			);
		}

		// Reclaim the blocks nobody claimed. Their particles go with them: an
		// emitter that has been destroyed takes its effect with it, which is what
		// deleting one is for.
		ENGINE_PROFILE_CAT("emitters.reclaim", core::ProfileCategory::Particles);

		// Nothing went when only some were asked, unless one of them gave its block back.
		const bool sweep = !narrow || layoutChanged;
		size_t live = sweep ? 0 : system->Statistics.Blocks;
		for (size_t index = 0; sweep && index < system->Blocks.size(); index++) {
			EmitterBlock &block = system->Blocks[index];
			EmitterRuntime &runtime = system->RuntimeStates[index];
			if (block.ClaimedAt != claimGeneration && block.Capacity > 0) {
				detail::Give(*system, block.First, block.Capacity);
				system->RetryRefused = true;
				block.Capacity = 0;
				runtime.Live = 0;
				runtime.DeviceRetiring = false;
				std::erase(system->RetiringBlocks, static_cast<uint32_t>(index));
				block.Owner = ecs::NULL_ENTITY;
				system->AskedAlone[index] = false;
				system->FrameParents[index] = ecs::NULL_ENTITY;

				// **And the row itself, which used to be abandoned.** See
				// `ParticleSystem::FreeSlots`: the particles came back and the
				// row did not, so the walk above and the memory under it grew
				// with every effect the game had ever played.
				system->FreeSlots.push_back(static_cast<uint32_t>(index));
				layoutChanged = true;
				residentChanged = true;
			}
			if (block.Capacity > 0) {
				live++;
			}
		}

		// A burst whose emitter went, or left the world, before it had a block.
		std::erase_if(system->Births, [&](const ParticleBirths &burst) {
			if (burst.Resolved) return burst.Count == 0;
			const EmitterSlot *slot = store.Get<EmitterSlot>(burst.Emitter);
			return slot == nullptr || slot->Requested == 0;
		});

		system->Statistics.Blocks = static_cast<uint32_t>(live);
		system->EmitterRows = emitterRows;
		system->EmitterSlotChangeVersion = store.ComponentChangeVersion<EmitterSlot>();
		if (layoutChanged) {
			system->LayoutRevision++;
		}
		if (residentChanged) {
			system->ResidentRevision++;
			system->RowRevisions.resize(system->Blocks.size());
			if (sweep) system->AllRowsRevision = system->ResidentRevision;
			for (const uint32_t index : asked)
				system->RowRevisions[index] = system->ResidentRevision;
		}
		// The emitters looked at, and those whose parent moved. One may change for another reason.
		ENGINE_DELTA_ROWS(
			"effects.emitters.refresh",
			narrow ? asked.size() : emitterRows,
			std::max<size_t>(moved, layoutChanged || residentChanged ? 1 : 0)
		);
		return live;
	}

	core::Vector3 NoisePhaseAt(const world::WorldPoint &origin, float frequency) {
		// The factors are those of the noise in `ProceduralForce` and
		// `particle-step.comp`.
		const auto angle = [&](double metres) {
			const double turns = std::fmod(metres * double{frequency}, 2.0 * std::numbers::pi);
			return std::isfinite(turns) ? static_cast<float>(turns) : 0.0f;
		};
		return {
			angle(origin.Y * 1.7 + origin.Z * 2.3),
			angle(origin.Z * 1.3 + origin.X * 2.1),
			angle(origin.X * 1.9 + origin.Y * 1.5),
		};
	}

	// --- the step ------------------------------------------------------------

	namespace {
		// The smallest run of blocks worth handing to another worker.
		//
		// **Sixteen, and it is a block count rather than a particle count**, which
		// is the whole reason it is so much smaller than the other grains in the
		// engine. `physics::INTEGRATE_GRAIN` and `client::DRAW_LIST_GRAIN` are
		// thousands because their unit is one row of arithmetic; this loop's unit
		// is one *emitter*, and an emitter carries as many particles as its rate
		// and lifetime bought it - a hundred is ordinary. So sixteen blocks is
		// somewhere between sixteen and a few thousand particles, which puts the
		// dispatch floor in the same place their thousands do.
		//
		// **Estimated by that analogy and not measured**, which is the honest
		// label. `engine.effects.bench.particles` is the suite that would settle
		// it, laddering block counts either side of the floor, and a reading that
		// disagrees with this constant should win.
		constexpr size_t BLOCK_GRAIN = 16;

		// The dispatch floor, in blocks.
		//
		// Passed explicitly rather than derived from the grain, because
		// `Jobs::For`'s derivation assumes one index is cheap and one index here
		// is an emitter's whole particle list. Two hundred and fifty-six blocks is
		// where a scene stops being a handful of effects and starts being the
		// thing this module was built for.
		constexpr size_t BLOCK_MINIMUM = 256;

		// The same two numbers for the spawn dispatch, and they are smaller
		// because a plan is not a block.
		//
		// **A plan is one emitter that owes at least one particle**, so at a
		// steady rate it is a fraction of the emitter count rather than all of
		// it - `StressParticles.luau` has 5,120 emitters and about 1,700 plans a
		// tick. The floor is therefore lower than `BLOCK_MINIMUM` or a scene
		// that genuinely has thousands of births a tick would never dispatch;
		// the grain is lower because a plan carries a whole birth and a block
		// often carries none.
		constexpr size_t SPAWN_GRAIN = 8;
		constexpr size_t SPAWN_MINIMUM = 64;

		Vector3 ProceduralForce(const EmitterBlock &block, const ParticleState &state) {
			Vector3 force;
			force = force + scene::SampleVectorField(block.ForceField, state.Position);
			const Vector3 radial = (state.Position - block.Frame.Position).Unit();
			if (block.RadialAcceleration != 0.0f) {
				force = force + radial * block.RadialAcceleration;
			}
			if (block.TangentialAcceleration != 0.0f) {
				const Vector3 up = block.Frame.VectorToWorldSpace(Vector3::YAxis);
				force = force + up.Cross(radial).Unit() * block.TangentialAcceleration;
			}

			if (block.NoiseStrength != 0.0f) {
				const Vector3 point = state.Position * block.NoiseFrequency;
				const float phase = state.Age * block.NoiseScrollSpeed;
				const Vector3 angles{
					point.Y * 1.7f + point.Z * 2.3f + phase,
					point.Z * 1.3f + point.X * 2.1f + phase * 1.11f,
					point.X * 1.9f + point.Y * 1.5f + phase * 1.23f,
				};
				const Vector3 at = angles + block.NoisePhase;
				force = force + Vector3{std::sin(at.X), std::sin(at.Y), std::sin(at.Z)} * block.NoiseStrength;
			}
			return force;
		}

		Vector3 LimitedVelocity(const Vector3 &velocity, float maximum) {
			if (maximum <= 0.0f || velocity.MagnitudeSquared() <= maximum * maximum) {
				return velocity;
			}
			return velocity.Unit() * maximum;
		}

		// Moves one live particle by `seconds`, ages and turns apart.
		//
		// Drag first, then acceleration, then position - which is semi-implicit Euler
		// and is what `physics::Integrate` uses. Explicit Euler on a drag term diverges
		// at large steps, and a particle system is exactly where a large step happens: a
		// frame after a stall is a tenth of a second.
		//
		// @param damping What drag leaves of the velocity over the step, and `push` what
		//                the block's acceleration adds: the same for a whole block.
		void Integrate(
			const EmitterBlock &block, float damping, const Vector3 &push, float seconds, ParticleState &state
		) {
			state.Velocity = state.Velocity * damping;
			state.Velocity = state.Velocity + (push + ProceduralForce(block, state) * seconds);
			state.Velocity = LimitedVelocity(state.Velocity, block.MaxSpeed);
			// Noise pushes along every axis, and the canvas has two.
			if (block.Flat) state.Velocity.Z = 0.0f;
			if (block.Locked) {
				// A locked particle's offset from its parent is what is preserved, so
				// its place is worked out from that. That is what makes an engine glow
				// stay on the engine. The offset is in the parent's directions, and the
				// velocity in the world's like every force on it.
				state.LocalOffset =
					state.LocalOffset + block.Frame.VectorToObjectSpace(state.Velocity * seconds);
				state.Position = block.Frame.PointToWorldSpace(state.LocalOffset);
			} else {
				state.Position = state.Position + state.Velocity * seconds;
			}
		}

		// The state particle `index` of a block is born with. `particle-emission.comp`
		// is the device's copy.
		//
		// **A per-particle index that keeps advancing rather than the slot number**,
		// because the slot is reused the moment a particle dies - so seeding from it
		// would make every replacement particle identical to the one it replaced, and a
		// steady emitter would settle into a repeating loop of the same few particles.
		ParticleState
		BirthOf(const EmitterBlock &block, const EmitterSpawnState &spawn, uint32_t id, uint32_t index) {
			const Vector3 local = SpawnPoint(spawn, id, index);
			const Vector3 direction = SpawnDirection(spawn, local, id, index);
			const float speed = Between(SeedOf(id, index, 10), spawn.Speed);

			ParticleState state;
			state.Lifetime = std::max(Between(SeedOf(id, index, 11), spawn.Lifetime), 1e-4f);
			state.LocalOffset = local;
			state.Seed = index;
			state.Generation = block.Generation;
			state.Spin = Between(SeedOf(id, index, 13), spawn.RotationSpeed) * TURNS_PER_DEGREE;
			// It keeps some of what its parent was doing, so smoke from a moving vehicle
			// trails behind it rather than being left in a neat line at the origin of
			// each frame.
			state.Velocity = block.Frame.VectorToWorldSpace(direction) * speed + spawn.Inherited;
			state.Position = block.Frame.PointToWorldSpace(local);

			const float degrees = Between(SeedOf(id, index, 12), spawn.Rotation);
			// Signed first, for a turn the other way. Wide ends make one that is no number.
			const float turn = std::fmod(degrees * TURNS_PER_DEGREE + 1.0f, 1.0f);
			const auto turns =
				static_cast<uint32_t>(std::isfinite(turn) ? static_cast<int32_t>(turn * 65535.0f) : 0);
			const uint32_t cells = std::min<uint32_t>(block.Frames, FlipbookCells(block.Flipbook));
			uint32_t phase = 0;
			if (block.Solid)
				phase = static_cast<uint32_t>(Unit(SeedOf(id, index, 15)) * 65536.0f);
			else if (cells > 1)
				phase = FlipbookPhase(block, cells, SeedOf(id, index, 15));
			state.Rotation = (turns & 0xFFFFu) | (phase << 16);
			return state;
		}

		// What a particle looks like at its age. `particle-step.comp` is the device's copy.
		//
		// @param animated Whether its flipbook moves, asked once for a block.
		void Show(
			const EmitterBlock &block,
			const scene::FlipbookFacts *timeline,
			bool animated,
			const ParticleState &state,
			ParticleInstance &instance
		) {
			instance.Position = state.Position;

			// **One cursor for every curve.** They are all asked about this same age, and
			// resolving where that age falls is the bulk of what asking costs. See
			// `CurveCursor`.
			const float age = state.Lifetime > 0.0f ? state.Age / state.Lifetime : 1.0f;
			const CurveCursor cursor = CurveAt(age);
			const auto id = static_cast<uint32_t>(block.Owner.Id);

			float width = SampleCurve(block.Curves.Size, cursor);
			if (block.Curves.Spread)
				width = std::max(
					width + SampleCurve(block.Curves.SizeSpread, cursor) *
								(Unit(SeedOf(id, state.Seed, 21)) * 2.0f - 1.0f),
					0.0f
				);
			width *= state.Scale;
			const float squash = SampleCurve(block.Curves.Squash, cursor);

			// Squash stretches one axis and shrinks the other, so the particle's area is
			// roughly kept - a squash that only stretched would make a flattening particle
			// grow.
			instance.Size = PackParticleSize(
				width * (squash < 0.0f ? 1.0f - squash : 1.0f / (1.0f + squash)),
				width * (squash > 0.0f ? 1.0f + squash : 1.0f / (1.0f - squash))
			);

			const uint32_t phase = state.Rotation >> 16;
			const uint32_t cell =
				animated ? FlipbookCell(block, timeline, state.Age, state.Lifetime, phase) : 0u;
			instance.RotationAndCell =
				AttitudeOf(block, state.Rotation & 0xFFFFu, cell, phase, state.Velocity);
			instance.Colour = WithAlpha(
				SampleColourCurve(block.Curves.Colour, cursor), SampleCurve(block.Curves.Alpha, cursor)
			);
			instance.Glow = SampleCurve(block.Curves.Glow, cursor);
			if (block.Flicker > 0.0f) instance.Glow *= FlickerAt(block, id, state);
		}

		// Makes a newborn smaller or larger than its emitter says: its size, its own speed
		// and the shape it starts on. `Resize` in `particle-emission.comp` is the device's copy.
		void
		Resize(const EmitterBlock &block, const EmitterSpawnState &spawn, float scale, ParticleState &state) {
			if (scale == 1.0f) return;
			state.Scale = scale;
			state.Velocity = spawn.Inherited + (state.Velocity - spawn.Inherited) * scale;
			state.LocalOffset = state.LocalOffset * scale;
			state.Position = block.Frame.PointToWorldSpace(state.LocalOffset);
		}

		// Puts a newborn particle where its burst starts.
		void PlaceBirth(
			const EmitterBlock &block,
			const EmitterSpawnState &spawn,
			const ParticleStart &start,
			ParticleState &state
		) {
			Resize(block, spawn, start.Scale, state);
			if (start.Placed) {
				const Vector3 moved = start.Position - block.Frame.Position;
				state.Position = state.Position + moved;
				state.LocalOffset = state.LocalOffset + block.Frame.VectorToObjectSpace(moved);
			}
			state.Velocity = state.Velocity + start.Velocity;
		}

		// The same if it is one of `births`'.
		void PlaceBirth(
			const std::vector<ParticleBirths> &births,
			uint32_t index,
			const EmitterBlock &block,
			const EmitterSpawnState &spawn,
			ParticleState &state
		) {
			for (const ParticleBirths &burst : births) {
				if (!burst.Numbered || burst.Block != index || burst.Generation != state.Generation ||
					state.Seed - burst.Index >= burst.Count)
					continue;
				PlaceBirth(block, spawn, burst.Start, state);
				return;
			}
		}
	}

	bool
	FollowBirth(const ParticleSystem &system, const ParticleBirths &births, uint32_t at, ParticleState &out) {
		if (!births.Numbered || at >= births.Count || births.Block >= system.Blocks.size()) return false;
		const EmitterBlock &block = system.Blocks[births.Block];
		if (block.Capacity == 0 || block.Generation != births.Generation) return false;
		out = BirthOf(
			block, system.SpawnStates[births.Block], static_cast<uint32_t>(block.Owner.Id), births.Index + at
		);
		PlaceBirth(block, system.SpawnStates[births.Block], births.Start, out);
		return true;
	}

	bool FollowStep(const ParticleSystem &system, uint32_t block, float delta, ParticleState &state) {
		state.Age += delta;
		if (block >= system.Blocks.size() || system.Blocks[block].Generation != state.Generation) {
			// A block is given back at the end of the longest life in it, which can be a tick
			// early, and another emitter may have it by now. Any other time it was cleared.
			if (state.Age + delta < state.Lifetime) state.Lifetime = 0.0f;
			return false;
		}
		const EmitterBlock &held = system.Blocks[block];
		if (held.Capacity == 0 || state.Age >= state.Lifetime) return false;
		Integrate(held, std::max(0.0f, 1.0f - held.Drag * delta), held.Acceleration * delta, delta, state);
		return true;
	}

	namespace {
		// Gives a trail the particles its source's laid on their way through this step. The
		// device does it at the start of the step instead, in `particle-emission.comp`.
		//
		// Which of them are due follows from the age of the one they are laid along, so
		// nothing has to be remembered for each.
		void LayTrail(
			ParticleSystem &system,
			const scene::TextureCatalogue *textures,
			size_t index,
			float delta,
			ParticleStatistics &counted
		) {
			const EmitterBlock &block = system.Blocks[index];
			EmitterRuntime &runtime = system.RuntimeStates[index];
			if (block.Capacity == 0 || block.Source >= system.Blocks.size() || !(block.TrailRate > 0.0f) ||
				block.First + block.Capacity > system.Capacity)
				return;
			const EmitterBlock &source = system.Blocks[block.Source];
			const EmitterSpawnState &spawn = system.SpawnStates[index];
			const auto id = static_cast<uint32_t>(block.Owner.Id);
			const scene::FlipbookFacts *const timeline = TimelineOf(textures, block);
			const bool animated =
				!block.Solid && std::min<uint32_t>(block.Frames, FlipbookCells(block.Flipbook)) > 1;
			for (uint32_t at = 0; at < system.RuntimeStates[block.Source].Live; at++) {
				const ParticleState &along = system.States[source.First + at];
				const float from = std::max(along.Age - delta, 0.0f);
				const float phase = Unit(SeedOf(id, along.Seed, 16));
				const uint32_t last = WholeParticles(along.Age * block.TrailRate + phase);
				for (uint32_t birth = WholeParticles(from * block.TrailRate + phase); birth <= last;
					 birth++) {
					const uint32_t particle = along.Seed * TRAIL_NUMBERS + birth;
					// Each falls somewhere in its own share of the second, or they would lie
					// like beads on a string.
					const float when = (static_cast<float>(birth) - phase + Unit(SeedOf(id, particle, 17))) /
									   block.TrailRate;
					if (when < from || when >= along.Age) continue;
					if (runtime.Live >= block.Capacity) {
						counted.SpawnsDropped++;
						continue;
					}
					const uint32_t row = block.First + runtime.Live;
					const float since = along.Age - when;
					ParticleState &state = system.States[row];
					state = BirthOf(block, spawn, id, particle);
					// A small star leaves a small trail.
					Resize(block, spawn, along.Scale, state);
					state.Velocity = state.Velocity + along.Velocity * spawn.VelocityInheritance;
					state.Position = along.Position - along.Velocity * since +
									 (state.Position - block.Frame.Position) + state.Velocity * since;
					state.Age = since;
					if (state.Age >= state.Lifetime) continue;
					Show(block, timeline, animated, state, system.Instances[row]);
					runtime.Live++;
					runtime.Idle = 0.0f;
					counted.Emitted++;
				}
			}
		}
	}

	namespace detail {
		ParticleStatistics
		StepPool(ParticleSystem &system, const scene::TextureCatalogue *textures, float delta) {
			ParticleInstance *const instances = system.Instances.data();
			ParticleState *const states = system.States.data();
			const uint32_t capacity = system.Capacity;

			// **One counter per block rather than one shared atomic**, because the
			// counts are summed after the dispatch rather than during it. An atomic
			// incremented half a million times a frame is a cache line every worker
			// fights over, and the sum is the same number either way.
			std::vector<EmitterBlock> &blocks = system.Blocks;
			std::vector<EmitterRuntime> &runtimes = system.RuntimeStates;

			// **Two spans, because the two halves answer to different things.**
			// Ageing is proportional to particles *alive* and is parallel over
			// blocks; spawning is proportional to particles *born*. One bar over both could only say
			// the tick was expensive, and the first question anybody asks of this
			// module is which of those two grew.
			//
			// Not run at all when the device owns the pool, which is what
			// `ParticleSystem::DeviceStepped` is for.
			{
				ENGINE_PROFILE_CAT("particles.age", core::ProfileCategory::Particles);

				parallel::Jobs::For(
					blocks.size(),
					BLOCK_GRAIN,
					[&blocks, &runtimes, instances, states, capacity, delta, textures](
						size_t begin, size_t end
					) {
						for (size_t index = begin; index < end; index++) {
							EmitterBlock &block = blocks[index];
							EmitterRuntime &runtime = runtimes[index];
							if (block.Capacity == 0 || block.First + block.Capacity > capacity) {
								continue;
							}

							const float scaled = delta;

							// **The block's own terms, resolved once rather than per
							// particle.** Every one of these is a function of the block
							// and the step and of nothing a particle carries, so a block
							// of a hundred computed each of them a hundred times. That
							// is invisible in a release build and is a measurable share
							// of the tick at `-O0`, where `Vector3 operator*` is a call
							// that returns through memory.
							const float damping = std::max(0.0f, 1.0f - block.Drag * scaled);
							const core::Vector3 push = block.Acceleration * scaled;

							// **The flipbook, decided once.** `FlipbookCell` starts by
							// working out how many cells the sheet holds and returning
							// zero when there are not two - which is every emitter in
							// every scene that has no flipbook, and they are almost all
							// of them. Asking here means those never make the call.
							const uint32_t cells =
								std::min<uint32_t>(block.Frames, FlipbookCells(block.Flipbook));
							const bool animated = cells > 1 && !block.Solid;
							const scene::FlipbookFacts *const timeline = TimelineOf(textures, block);

							// --- age what is alive ---------------------------------
							//
							// Backwards, so a swap-with-last cannot move a row this loop
							// has yet to visit. Forwards with a swap is the classic way to
							// skip a particle: the one swapped in takes the index the loop
							// has already passed.
							uint32_t live = runtime.Live;
							for (uint32_t at = live; at-- > 0;) {
								const uint32_t row = block.First + at;
								ParticleState &state = states[row];

								state.Age += scaled;
								if (state.Age >= state.Lifetime || state.Lifetime <= 0.0f) {
									live--;
									if (at != live) {
										states[row] = states[block.First + live];
										instances[row] = instances[block.First + live];
									}
									states[block.First + live].Lifetime = 0.0f;
									continue;
								}

								Integrate(block, damping, push, scaled, state);
								ParticleInstance &instance = instances[row];
								// **Wrapped in sixteen-bit integer arithmetic**, which is
								// the whole reason the rotation is stored as a turn rather
								// than as an angle: adding past 65,535 wraps to zero for
								// free, so a spinning particle needs no `fmod` and cannot
								// drift out of range after a few thousand frames.
								const float spun = state.Spin * scaled * 65536.0f;
								const auto turned = std::abs(spun) < 2.0e9f ? static_cast<int32_t>(spun) : 0;
								const uint32_t rotation =
									(static_cast<uint32_t>(
										static_cast<int32_t>(state.Rotation & 0xFFFFu) + turned
									)) &
									0xFFFFu;
								state.Rotation = rotation | (state.Rotation & 0xFFFF0000u);
								Show(block, timeline, animated, state, instance);
							}

							runtime.Live = live;
						}
					},
					BLOCK_MINIMUM
				);
			}

			// Spawning is a second pass. Rate planning is a compact serial walk and
			// births dispatch in parallel over the plans that owe work.
			//
			// It is proportional
			// to particles *born* rather than particles alive. A steady scene at half
			// a million particles with a five-second average life spawns a hundred
			// thousand a second, which is under two thousand a frame.
			ParticleStatistics counted;
			counted.Blocks = system.Statistics.Blocks;
			counted.EmittersRefused = system.Statistics.EmittersRefused;
			counted.EmitterClaimAttempts = system.Statistics.EmitterClaimAttempts;

			// Two phases: the first walks compact resident spawn rows and the second
			// dispatches births over disjoint block slices. Authored emitter data is
			// copied into `SpawnStates` only when it changes, so a steady device tick
			// no longer streams roughly 7.5 MiB of ECS rows merely to advance rates.
			static thread_local std::vector<SpawnPlan> plans;
			plans.clear();

			{
				ENGINE_PROFILE_CAT("particles.plan", core::ProfileCategory::Particles);

				const size_t spawnRows =
					std::min({blocks.size(), runtimes.size(), system.SpawnStates.size()});
				for (size_t index = 0; index < spawnRows; index++) {
					EmitterBlock &block = blocks[index];
					EmitterRuntime &runtime = runtimes[index];
					if (block.Capacity == 0) {
						continue;
					}

					// **Advanced before the enabled test, and that is the point of
					// it.** A disabled emitter is exactly the one whose block has
					// to be seen emptying: nothing more is born, and once the
					// longest lifetime has passed nothing born before can still be
					// alive. Without this a block the device owns would hold its
					// rows and go on drawing its capacity in quads with no extent
					// for as long as the emitter existed.
					runtime.Idle += delta;
					const bool lost = system.SpawnStates[index].Trails && block.Source == NO_SLOT;
					if ((!runtime.Enabled || lost) && runtime.Live == 0) {
						system.RefreshRequested = true;
					}

					// **The accumulator stays here**, on the thread that owns the
					// world. It is the emitter's own debt and it has to advance
					// on every tick whether or not it comes due, so it is not
					// part of what dispatches.
					runtime.Pending += runtime.ContinuousRate * delta;
					const auto accumulated = WholeParticles(runtime.Pending);
					const uint32_t owed = accumulated + runtime.Requested;
					if (owed == 0) {
						continue;
					}
					runtime.Pending -= static_cast<float>(accumulated);
					if (runtime.RatePhasePending && accumulated > 0) {
						runtime.Pending = Unit(SeedOf(static_cast<uint32_t>(block.Owner.Id), 0, 14));
						runtime.RatePhasePending = false;
					}
					// Those of the rate come first, so a burst's particles follow them.
					for (ParticleBirths &burst : system.Births)
						if (burst.Resolved && burst.Block == index && burst.Generation == block.Generation &&
							!burst.Numbered) {
							burst.Index = runtime.Spawned + accumulated + burst.First;
							burst.Numbered = true;
						}
					runtime.Requested = 0;

					SpawnPlan plan;
					plan.Block = static_cast<uint32_t>(index);
					plan.Id = static_cast<uint32_t>(block.Owner.Id);
					plan.Owed = owed;
					runtime.Idle = 0.0f;
					plans.push_back(plan);
				}
			}

			{
				ENGINE_PROFILE_CAT("particles.spawn", core::ProfileCategory::Particles);
				if (!blocks.empty()) ENGINE_DELTA("effects.particles.step");

				// **The buffer is taken by pointer, and naming it inside the body
				// would have been a bug.** `plans` is `thread_local`, so a worker
				// that named it would resolve its *own* copy - which is empty, and
				// indexing it is a segmentation fault rather than a wrong answer.
				// Resolved once here, on the thread that filled it.
				SpawnPlan *const planned = plans.data();
				const EmitterSpawnState *const spawns = system.SpawnStates.data();
				// Most ticks have none, and then no birth asks.
				const std::vector<ParticleBirths> *const births =
					system.Births.empty() ? nullptr : &system.Births;

				// The same reasoning as `planned`: resolved on the thread that owns
				// them, not named from inside a worker.
				parallel::Jobs::For(
					plans.size(),
					SPAWN_GRAIN,
					[instances, states, &blocks, &runtimes, planned, textures, spawns, births](
						size_t begin, size_t end
					) {
						for (size_t at = begin; at < end; at++) {
							SpawnPlan &plan = planned[at];
							EmitterBlock &block = blocks[plan.Block];
							EmitterRuntime &runtime = runtimes[plan.Block];
							const scene::FlipbookFacts *const timeline = TimelineOf(textures, block);

							const uint32_t id = plan.Id;
							const uint32_t cells =
								std::min<uint32_t>(block.Frames, FlipbookCells(block.Flipbook));

							for (uint32_t spawn = 0; spawn < plan.Owed; spawn++) {
								// The host fallback knows exactly when a particle
								// dies and keeps live rows as a compact prefix. The
								// resident path returned before this planner and uses
								// its own device-side ring.
								if (runtime.Live >= block.Capacity) {
									plan.Dropped = plan.Owed - spawn;
									break;
								}

								const uint32_t row = block.First + runtime.Live;

								ParticleState &state = states[row];

								// **A per-particle index that keeps advancing rather
								// than the slot number**, because the slot is reused
								// the moment a particle dies - so seeding from it
								// would make every replacement particle identical to
								// the one it replaced, and a steady emitter would
								// settle into a repeating loop of the same few
								// particles.
								const uint32_t index = runtime.Spawned++;

								state = BirthOf(block, spawns[plan.Block], id, index);
								if (births != nullptr)
									PlaceBirth(*births, plan.Block, block, spawns[plan.Block], state);

								// The ageing pass has not seen this particle yet, so
								// its first frame is written here.
								ParticleInstance &instance = instances[row];
								Show(block, timeline, cells > 1 && !block.Solid, state, instance);

								runtime.Live++;
							}
						}
					},
					SPAWN_MINIMUM
				);
			}

			// After every other particle has moved and been born, because these are born along
			// the way others have just gone.
			for (size_t index = 0; index < system.SpawnStates.size(); index++)
				if (system.SpawnStates[index].Trails) LayTrail(system, textures, index, delta, counted);

			// Summed after the dispatch rather than during it, which is the reason
			// the block counters are per block: an atomic incremented once a birth
			// is a cache line every worker fights over, and the total is the same
			// number either way.
			for (const SpawnPlan &plan : plans) {
				counted.Emitted += plan.Owed - plan.Dropped;
				counted.SpawnsDropped += plan.Dropped;
				if (plan.Dropped == 0) continue;
				// The number of one that found no room goes to another particle later.
				const uint32_t spawned = runtimes[plan.Block].Spawned;
				for (ParticleBirths &burst : system.Births)
					if (burst.Numbered && burst.Block == plan.Block &&
						burst.Generation == blocks[plan.Block].Generation)
						burst.Count =
							burst.Index >= spawned ? 0 : std::min(burst.Count, spawned - burst.Index);
			}

			for (const EmitterRuntime &runtime : runtimes) {
				counted.Live += runtime.Live;
			}

			system.Statistics = counted;
			return counted;
		}
	}

	ParticleStatistics StepParticles(ecs::Store &store, float delta) {
		ENGINE_PROFILE_CAT("step particles", core::ProfileCategory::Particles);

		auto *system = store.ResourceMutable<ParticleSystem>();
		if (system == nullptr) {
			return {};
		}
		system->PresentationRevision++;
		std::erase_if(system->Births, [&](ParticleBirths &burst) {
			if (!burst.Resolved) return false;
			burst.Age += delta;
			return burst.Age > PARTICLE_BIRTH_SECONDS;
		});

		// **Released on the first device-stepped tick.** The device owns the pool
		// and neither array is read on this side again: at the client's default
		// capacity they are fifty-four megabytes nothing ever looks at. Freed
		// here rather than never allocated because `InstallParticles` runs before
		// whoever has a renderer says so - see `ParticleSystem::DeviceStepped`.
		if (system->DeviceStepped && !system->States.empty()) {
			system->Instances.clear();
			system->Instances.shrink_to_fit();
			system->States.clear();
			system->States.shrink_to_fit();
		}

		std::erase_if(system->Vacated, [&](ParticleSystem::VacatedRows &rows) {
			rows.Seconds -= delta;
			if (rows.Seconds >= 0.0f) return false;
			detail::Give(*system, rows.First, rows.Count);
			system->RetryRefused = true;
			return true;
		});

		if (system->DeviceStepped) {
			ENGINE_PROFILE_CAT("particles.device-handoff", core::ProfileCategory::Particles);

			// Simulation and emission are both resident. The host only maintains
			// deadlines for emitters that were disabled, so the steady path is
			// independent of emitter and particle counts.
			for (size_t at = system->RetiringBlocks.size(); at > 0; at--) {
				const uint32_t index = system->RetiringBlocks[at - 1];
				if (index >= system->RuntimeStates.size()) {
					system->RetiringBlocks.erase(
						system->RetiringBlocks.begin() + static_cast<std::ptrdiff_t>(at - 1)
					);
					continue;
				}
				EmitterRuntime &runtime = system->RuntimeStates[index];
				const EmitterBlock &block = system->Blocks[index];
				const bool continuouslyEmitting = EmitsByItself(block, runtime);
				if (!runtime.DeviceRetiring || continuouslyEmitting) {
					system->RetiringBlocks.erase(
						system->RetiringBlocks.begin() + static_cast<std::ptrdiff_t>(at - 1)
					);
					continue;
				}
				runtime.Idle += delta;
				if (runtime.Idle <= runtime.Longest) {
					continue;
				}
				runtime.Live = 0;
				runtime.DeviceRetiring = false;
				system->RefreshRequested = true;
				system->RetiringBlocks.erase(
					system->RetiringBlocks.begin() + static_cast<std::ptrdiff_t>(at - 1)
				);
			}

			system->Statistics.Emitted = 0;
			system->Statistics.SpawnsDropped = 0;
			core::Metrics::SetGauge(
				"effects.emitters.blocks", static_cast<double>(system->Statistics.Blocks)
			);
			core::FrameGraph::Count(
				"emitters", core::ProfileCategory::Particles, static_cast<double>(system->Statistics.Blocks)
			);
			return system->Statistics;
		}

		const ParticleStatistics counted =
			detail::StepPool(*system, store.Resource<scene::TextureCatalogue>(), delta);

		// **Per frame and outside every dispatch**, which is why these are read
		// off the summed statistics rather than counted per particle: an atomic
		// per birth is a cache line every worker fights over.
		core::Metrics::SetGauge("effects.particles.live", static_cast<double>(counted.Live));
		core::Metrics::SetGauge("effects.emitters.blocks", static_cast<double>(counted.Blocks));
		core::Metrics::Count("effects.particles.emitted", static_cast<double>(counted.Emitted));
		core::FrameGraph::Count(
			"emitters", core::ProfileCategory::Particles, static_cast<double>(counted.Blocks)
		);
		core::FrameGraph::Count(
			"particles live", core::ProfileCategory::Particles, static_cast<double>(counted.Live)
		);
		core::FrameGraph::Count(
			"particles born", core::ProfileCategory::Particles, static_cast<double>(counted.Emitted)
		);
		if (counted.SpawnsDropped != 0) {
			core::Metrics::Count("effects.particles.dropped", static_cast<double>(counted.SpawnsDropped));
			ENGINE_DEBUG_EVERY(
				5.0,
				"{} of {} births had no room this frame; the emitters are smaller than their rate",
				counted.SpawnsDropped,
				counted.Emitted + counted.SpawnsDropped
			);
		}
		return counted;
	}

}
