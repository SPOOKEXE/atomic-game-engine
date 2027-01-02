#include "DefaultChat.hpp"
#include "EffectsPresentation.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/deform/ClothSystem.hpp>
#include <engine/deform/SoftBodySystem.hpp>
#include <engine/deform/StrandSystem.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/MembershipJournal.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/game/PhysicalParticles.hpp>
#include <engine/game/Play.hpp>
#include <engine/game/RootMotion.hpp>
#include <engine/game/WeatherGround.hpp>
#include <engine/gui/PlayerGui.hpp>
#include <engine/gui/Services.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/Integrate.hpp>
#include <engine/physics/OwnedStep.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Wormholes.hpp>
#include <engine/render/presentation/Animation.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/LocalWelds.hpp>
#include <engine/scene/MakeDrawInstance.hpp>
#include <engine/scene/Ownership.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/Sounds.hpp>
#include <engine/scene/Wire.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/CameraContinuation.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/CharacterHold.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/scene/characters/LocalIntent.hpp>
#include <engine/scene/characters/MotorRigs.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/deform/BoneControllers.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/environment/PhysicalParticleField.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/scene/planets/PlanetWait.hpp>
#include <engine/scene/streaming/StreamingRegions.hpp>
#include <engine/scene/terrain/TerrainEdits.hpp>
#include <engine/scene/vehicles/Seats.hpp>
#include <engine/script/CharacterController.hpp>
#include <engine/script/DefaultPlayerScripts.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/vegetation/Streaming.hpp>
#include <engine/water/WaterStep.hpp>
#include <engine/weather/Clock.hpp>
#include <engine/world/PortalTrace.hpp>
#include <engine/world/Postbox.hpp>
#include <engine/world/WallClock.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <array>
#include <client/Replicated.hpp>
#include <client/Scene.hpp>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace client {

	using engine::core::CFrame;
	using engine::core::Name;
	using engine::core::Vector3;
	using engine::ecs::Entity;
	using engine::ecs::Phase;
	using engine::ecs::Scheduler;
	using engine::ecs::Store;
	using engine::ecs::SystemOrder;
	using engine::render::DrawList;
	using engine::replication::InterpolationSettings;
	using engine::replication::SnapshotBuffer;
	using engine::scene::AlphaMode;
	using engine::scene::Bounds;
	using engine::scene::DrawInstance;
	using engine::scene::LocalTransparency;
	using engine::scene::SurfaceAppearance;
	using engine::scene::Tags;
	using engine::scene::Transform;
	using engine::scene::Visual;

	namespace {
		void ParentReplicaCamera(Store &store) {
			const auto *active = store.Resource<engine::scene::ActiveCamera>();
			if (active == nullptr || !store.Alive(active->Entity) || !Store::IsPredicted(active->Entity) ||
				!store.Has<engine::ecs::ClientLocal>(active->Entity) ||
				!store.Has<engine::scene::TransientComponent>(active->Entity) ||
				store.ClassOf(active->Entity) != engine::scene::CameraClass())
				return;
			const Entity workspace = engine::scene::WorkspaceOf(store);
			if (workspace != engine::ecs::NULL_ENTITY && store.ParentOf(active->Entity) != workspace)
				store.SetParent(active->Entity, workspace);
		}

		// Local prediction is transient client state. A saved replica must
		// restart from an authority tick instead of resuming a stale input run.
		void WriteLocalPlayerPredictions(engine::core::ByteWriter &, const void *, size_t) {}

		void ReadLocalPlayerPredictions(engine::core::ByteReader &, void *destination, size_t count) {
			auto *predictions = static_cast<LocalPlayerPrediction *>(destination);
			for (size_t index = 0; index < count; index++) {
				predictions[index] = {};
			}
		}

		void WritePortalInputHistories(engine::core::ByteWriter &, const void *, size_t) {}
		void WriteNativePredictions(engine::core::ByteWriter &, const void *, size_t) {}
		void ReadNativePredictions(engine::core::ByteReader &, void *destination, size_t count) {
			auto *predictions = static_cast<NativePlayerPrediction *>(destination);
			for (size_t index = 0; index < count; ++index)
				predictions[index] = {};
		}
		void ReadPortalInputHistories(engine::core::ByteReader &, void *destination, size_t count) {
			auto *histories = static_cast<PortalInputHistory *>(destination);
			for (size_t index = 0; index < count; ++index)
				histories[index] = {};
		}

		void HoldPredictionAtRegions(
			const Store &store, LocalPlayerPrediction &prediction, const engine::core::Vector3 &from
		) {
			const engine::scene::StreamingRegions regions = engine::scene::StreamingRegionsOf(store);
			if (regions.Space.Groups().empty()) return;
			(void)engine::scene::HoldAtRegions(
				store, regions, prediction.Player, from, prediction.Frame.Position, prediction.Linear
			);
		}

		// Seconds of one tick of the authority, as its own water clock has them.
		double AuthorityDelta(const Store &store) {
			const auto *clock = store.Resource<engine::world::ServerClock>();
			return clock != nullptr && clock->TickDelta > 0.0 ? clock->TickDelta
															  : static_cast<double>(store.Time().Delta);
		}

		// The ticks of the authority that a step of `seconds` stands for.
		uint64_t TicksOf(const Store &store, float seconds) {
			const double delta = AuthorityDelta(store);
			if (!(seconds > 0.0f) || !(delta > 0.0)) return 0;
			return static_cast<uint64_t>(std::max(std::llround(seconds / delta), 1ll));
		}

		// Advances the local prediction by one move.
		//
		// **With a store, through the bound controller's `Step`** - the same Luau
		// function the authority runs - with `ctx.Predicting` set, against the
		// geometry the replica indexes. So the drawn character walks, falls,
		// lands, jumps and stops at walls the way the authority will, and an
		// edit to the module changes both sides at once.
		//
		// Without one (the portal replays, whose poses are in another world's
		// coordinates), or with no controller bound, the pose carries on at its
		// velocity: there is no second movement policy here.
		//
		// **Through a wormhole throat as the authority goes**, with a store: a
		// step that enters a mouth makes the prediction a rider, and a riding
		// prediction is steered along the throat by the move instead of
		// stepped (`physics::StepPredictedThroat`), held at a stand-in's edge
		// for the authority's handoff. Without a store a riding pose holds.
		//
		// **Not into a group region this machine does not have all of**, as
		// `scene::StepPlayersAtRegions` holds the body on the authority.
		//
		// **Not near a planet whose map is not here yet**, with a store: there is no
		// ground to walk on, so the pose stays the authority's until there is.
		//
		// @return Whether the bound `Step`, or the throat, advanced it.
		bool AdvanceLocalPlayerPrediction(
			LocalPlayerPrediction &prediction,
			const engine::game::MoveInput &move,
			float delta,
			Store *store = nullptr
		) {
			// The move as the authority's intent row will hold it.
			const engine::scene::IntentCommand command{move.Direction, move.FacingDirection, move.Jump};
			prediction.Humanoid.MoveDirection = move.Direction;
			if (store != nullptr && prediction.WaterTick != 0) prediction.WaterTick += TicksOf(*store, delta);
			if (move.EditsHipHeight) prediction.Humanoid.HipHeight = move.HipHeight;
			if (move.EditsPlatformStand) prediction.Humanoid.PlatformStand = move.PlatformStand;
			const auto crossed = [&prediction](const std::optional<CFrame> &map) {
				if (!map) return;
				prediction.PendingTransit = (*map * prediction.PendingTransit).Orthonormalize();
				++prediction.PendingTransits;
			};
			if (prediction.Throat.Riding) {
				if (store == nullptr) return false;
				prediction.Angular = {};
				crossed(
					engine::physics::StepPredictedThroat(
						*store,
						prediction.Throat,
						prediction.Frame,
						prediction.Linear,
						prediction.Humanoid.PlatformStand ? engine::core::Vector3{} : move.Direction,
						prediction.Humanoid.WalkSpeed,
						delta
					)
				);
				return true;
			}
			if (store != nullptr) {
				const Vector3 &at = prediction.Frame.Position;
				if (engine::scene::AwaitsGroundAt(
						engine::scene::LocalAwaitedPlanetsOf(*store), {at.X, at.Y, at.Z}
					) ||
					!engine::scene::HasEditsAround(*store, prediction.Root))
					return false;
			}
			const CFrame before = prediction.Frame;
			const auto enter = [&](bool stepped) {
				if (store != nullptr)
					crossed(
						engine::physics::CapturePredictedThroat(
							*store, prediction.Throat, before, prediction.Frame, prediction.Linear, delta
						)
					);
				if (store != nullptr && !prediction.Throat.Riding)
					HoldPredictionAtRegions(*store, prediction, before.Position);
				return stepped;
			};
			if (store != nullptr) {
				engine::script::PredictedCharacter character{
					prediction.Frame,
					prediction.Linear,
					prediction.Angular,
					prediction.Humanoid,
					prediction.State,
					prediction.Resting,
					prediction.WaterTick != 0
						? static_cast<double>(prediction.WaterTick) * AuthorityDelta(*store)
						: -1.0
				};
				if (engine::script::PredictCharacter(*store, prediction.Root, character, command, delta)) {
					prediction.Frame = character.Frame;
					prediction.Linear = character.Velocity;
					prediction.Angular = character.Angular;
					prediction.Humanoid = character.Humanoid;
					prediction.State = character.State;
					prediction.Resting = character.Resting;
					if (!prediction.Trail.empty()) {
						prediction.Trail.back().WaterTick = prediction.WaterTick;
						prediction.Trail.back().ByWater = character.ByWater;
					}
					return enter(true);
				}
			}
			prediction.Frame =
				engine::physics::Advanced(prediction.Frame, prediction.Linear, prediction.Angular, delta);
			return enter(false);
		}

		// Whether a seat or a ragdoll carries the character, so it goes where the
		// authority says. A platform standing one is predicted while it lives and
		// nothing else that moves is joined to it.
		bool Carried(Store &store, const engine::scene::Character &rig) {
			const auto *hold = store.Get<engine::scene::CharacterHold>(rig.Root);
			if (hold == nullptr) return false;
			const auto *humanoid = store.Get<engine::scene::Humanoid>(rig.Humanoid);
			return hold->Kind != engine::scene::HoldKind::Platform || humanoid == nullptr ||
				   engine::scene::IsDead(*humanoid) ||
				   engine::scene::ConstrainedAssembly(store, rig.Root).size() != 1;
		}

		// Whether the authority has let a platform standing body go to sleep, which
		// takes its `Motion` away.
		bool RestingThere(const Store &store, const engine::scene::Character &rig) {
			return store.Has<engine::scene::CharacterHold>(rig.Root) &&
				   !store.Has<engine::scene::Motion>(rig.Root);
		}

		// Takes the authority's riding of the predicted root, if it publishes
		// one, as the prediction's throat, so the replay that follows starts in
		// the throat where the authority is. A root that is not riding there
		// starts outside, and its replay captures it again where it enters.
		void SeedPredictedThroat(const Store &store, LocalPlayerPrediction &prediction) {
			prediction.Throat = {};
			if (const auto *riding = store.Get<engine::scene::WormholeRiding>(prediction.Root))
				(void)engine::physics::AdoptPredictedThroat(
					store, prediction.Throat, *riding, prediction.Frame
				);
		}

		std::optional<PredictionReplayClock> ReplayClock(
			PredictionReplayClock previous,
			const engine::script::PortalTransferMotion &motion,
			double acknowledgedSeconds,
			uint64_t acknowledgedThrough
		) {
			if (motion.SimulationSeconds == 0) {
				if (previous.SimulationSeconds != 0) return {};
				return PredictionReplayClock{};
			}
			if (previous.SimulationSeconds == 0)
				return PredictionReplayClock{motion.SimulationSeconds, 0, motion.InputTick};
			if (motion.SimulationSeconds <= previous.SimulationSeconds ||
				motion.InputTick < previous.InputTick || acknowledgedThrough != motion.InputTick)
				return {};
			const double lead = previous.InputLeadSeconds + acknowledgedSeconds -
								(motion.SimulationSeconds - previous.SimulationSeconds);
			if (!std::isfinite(lead) || std::abs(lead) > std::numeric_limits<float>::max()) return {};
			return PredictionReplayClock{motion.SimulationSeconds, lead, motion.InputTick};
		}

		void BeginTimedReplay(LocalPlayerPrediction &prediction, double lead) {
			// The pose can cover less time than its consumed input numbers suggest.
			// Preserve that elapsed interval with the completed motion, without
			// triggering an acknowledged jump or changing its held direction.
			if (lead > 0)
				prediction.Frame = engine::physics::Advanced(
					prediction.Frame, prediction.Linear, prediction.Angular, static_cast<float>(lead)
				);
		}

		// A timed replay's progress: the completed time still to skip, and the
		// last input whose whole interval that time covered, held for the next
		// input that has time left.
		struct TimedReplay {
			double Skip = 0;
			std::optional<engine::game::MoveInput> Held;
		};

		// Replays one input over what is left of its interval once the
		// completed time is skipped. Unacknowledged control edges still apply
		// when their interval overlaps the completed pose; only integration
		// time is skipped. An input with no time left is held and its jump
		// carried into the next step that has time, so a jump whose edge lands
		// in skipped time takes off on that step as it would on the authority,
		// not on a zero-length step that leaves the next one already falling.
		void ReplayTimedInput(
			LocalPlayerPrediction &prediction,
			engine::game::MoveInput move,
			float delta,
			TimedReplay &replay,
			Store *store = nullptr
		) {
			const double skipped = std::min(replay.Skip, static_cast<double>(delta));
			replay.Skip -= skipped;
			if (replay.Held) move.Jump = move.Jump || replay.Held->Jump;
			const float remaining = static_cast<float>(delta - skipped);
			if (!(remaining > 0)) {
				replay.Held = move;
				return;
			}
			replay.Held.reset();
			AdvanceLocalPlayerPrediction(prediction, move, remaining, store);
		}

		// Applies an input still held when the replay runs out of inputs, over
		// no time: its edges (a jump) register without moving the pose.
		void
		FinishTimedReplay(LocalPlayerPrediction &prediction, TimedReplay &replay, Store *store = nullptr) {
			if (!replay.Held) return;
			AdvanceLocalPlayerPrediction(prediction, *replay.Held, 0.0f, store);
			replay.Held.reset();
		}

		// How near a replay inside a throat must land to the prediction it
		// replaces for the prediction to stand, in studs.
		constexpr float THROAT_AGREEMENT = .1f;

		// Keeps the previous prediction's throat state when a replay of the
		// same inputs lands in the same throat within `THROAT_AGREEMENT` of it.
		//
		// **Why keep rather than blend.** A throat point is drawn through the
		// mouth on its side of the centre, so a replay a hair across the
		// centre from the prediction is drawn at the other mouth: a blend in
		// world space cannot hide that, and the body would flash to the other
		// mouth for a tick. Both answer the same inputs, so either is right to
		// within the tolerance, and the one already drawn is kept. Each later
		// reconcile tests again against the authority's newer pose, so the
		// kept state never drifts further than the tolerance.
		void KeepAgreeingThroat(
			const Store &store, const LocalPlayerPrediction &previous, LocalPlayerPrediction &next
		) {
			if (!previous.Active || previous.Player != next.Player || previous.Root != next.Root ||
				!previous.Throat.Riding || !next.Throat.Riding)
				return;
			const float apart =
				engine::physics::PredictedThroatDifference(
					store, previous.Throat, previous.Frame.Position, next.Throat, next.Frame.Position
				)
					.Magnitude();
			if (!(apart <= THROAT_AGREEMENT)) return;
			next.Throat = previous.Throat;
			next.Frame = previous.Frame;
			next.Linear = previous.Linear;
			next.Angular = previous.Angular;
		}

		// Keeps the predicted position when a replay from a published pose lands
		// within that pose's rounding of it.
		//
		// **Why.** A published position is on the grid of `scene/Wire.hpp`, so
		// the authority can be anywhere within half a step of it, and the
		// prediction inside that is as right as the replay. Taking the replay
		// anyway made a correction of the rounding each tick. Where no input is
		// left to replay, a character at rest got the same one every tick (the
		// rounded height, then the step that lifts it back onto its floor), the
		// blend began again each time, and the body was drawn a tenth of a stud
		// off for as long as it stood. Each reconcile tests against a newer pose,
		// so the kept position is never further from one than the rounding.
		void KeepAgreeingPosition(const LocalPlayerPrediction &previous, LocalPlayerPrediction &next) {
			if (!previous.Active || previous.Player != next.Player || previous.Root != next.Root ||
				previous.Throat.Riding || next.Throat.Riding)
				return;
			const auto apart = previous.Frame.Position - next.Frame.Position;
			constexpr float ROUNDING = engine::scene::WIRE_POSITION_ERROR_METRES;
			if (std::abs(apart.X) <= ROUNDING && std::abs(apart.Y) <= ROUNDING &&
				std::abs(apart.Z) <= ROUNDING)
				next.Frame.Position = previous.Frame.Position;
		}

		// The longest blend a correction gets, two studs at the default walk.
		// A longer one is a teleport or a respawn rather than a misprediction,
		// and is snapped instead of drawn sliding there.
		constexpr float MAX_POSITION_CORRECTION_SECONDS = .25f;

		// The least a reconcile must move the body to count as a correction, in
		// studs. Replaying the same inputs in floats lands closer than this.
		constexpr float COUNTED_CORRECTION = .001f;

		void RetainPositionCorrection(const LocalPlayerPrediction &previous, LocalPlayerPrediction &next) {
			next.Totals = previous.Totals;
			if (!previous.Active || previous.Player != next.Player || previous.Root != next.Root) return;
			const auto difference = previous.Frame.Position - next.Frame.Position;
			engine::replication::PredictionTotals &totals = next.Totals;
			totals.Reconciles++;
			if (const float moved = difference.Magnitude(); moved > COUNTED_CORRECTION) {
				totals.Corrections++;
				totals.Distance += moved;
				totals.Furthest = std::max(totals.Furthest, moved);
			}
			next.PositionCorrection = difference + previous.PositionCorrection;
			const float distance = next.PositionCorrection.Magnitude();
			if (!std::isfinite(distance) || distance == 0) {
				next.PositionCorrection = {};
				next.CorrectionSeconds = 0;
				return;
			}
			if (difference.Magnitude() == 0) {
				next.CorrectionSeconds = previous.CorrectionSeconds;
				return;
			}
			// Fixed-duration large corrections can cancel walking for the whole blend.
			// Limit their speed to half walking speed; snap corrections longer than
			// the blend limit.
			const float speed = std::max(.01f, next.Humanoid.WalkSpeed * .5f);
			next.CorrectionSeconds = std::max(.1f, distance / speed);
			if (next.CorrectionSeconds > MAX_POSITION_CORRECTION_SECONDS) {
				totals.Snaps++;
				next.PositionCorrection = {};
				next.CorrectionSeconds = 0;
			}
		}

		// Starts a prediction again, and keeps what it has counted, the host's clock and
		// which shapes it saw.
		void ForgetPrediction(LocalPlayerPrediction &prediction) {
			const engine::replication::PredictionTotals totals = prediction.Totals;
			const uint64_t standsFor = prediction.StandsForTick;
			const uint64_t shapes = prediction.ShapesEdition;
			const uint64_t confirmed = prediction.Confirmed;
			prediction = {};
			prediction.Totals = totals;
			prediction.StandsForTick = standsFor;
			prediction.ShapesEdition = shapes;
			prediction.Confirmed = confirmed;
		}

		// Keeps what the prediction is before it takes a step, for `ConfirmsPrediction`.
		void NoteStep(
			const Store &store,
			LocalPlayerPrediction &prediction,
			const engine::game::MoveInput &move,
			float seconds
		) {
			std::vector<PredictedStep> &trail = prediction.Trail;
			if (trail.size() >= engine::script::PREDICTION_REPLAY_WINDOW) trail.erase(trail.begin());
			trail.push_back(
				{move,
				 seconds,
				 engine::scene::WeightOf(
					 store, engine::scene::WorldGravityOf(store), prediction.Root, prediction.Frame.Position
				 ),
				 prediction.Frame,
				 prediction.Linear,
				 prediction.Angular,
				 prediction.Humanoid,
				 prediction.State}
			);
		}

		// One step a reconcile would replay.
		struct PendingStep {
			engine::game::MoveInput Move;
			float Seconds = 0.0f;
		};

		// The steps that `unconfirmed` stands for, oldest first.
		//
		// Inputs are numbered by tick. A client that ran several ticks in a frame
		// sent one for them, and the authority kept the move before through the gap.
		std::vector<PendingStep>
		StepsOf(std::span<const engine::replication::Input> unconfirmed, float delta) {
			std::vector<PendingStep> steps;
			steps.reserve(unconfirmed.size());
			const auto add = [&steps, delta](const engine::game::MoveInput &move) {
				if (move.StepSeconds > std::numeric_limits<float>::max()) return;
				// Timed input keeps its source clock when it is replayed in another world.
				steps.push_back({move, move.StepSeconds > 0 ? static_cast<float>(move.StepSeconds) : delta});
			};
			uint64_t spareTicks = engine::script::PREDICTION_REPLAY_WINDOW - unconfirmed.size();
			uint64_t heldAt = 0;
			engine::game::MoveInput held;
			for (const engine::replication::Input &input : unconfirmed) {
				engine::game::MoveInput move;
				if (!engine::game::DecodeMoveInput(input.Bytes, move)) continue;
				if (heldAt != 0 && input.Tick > heldAt + 1) {
					const uint64_t gap =
						std::min({input.Tick - heldAt - 1, MAXIMUM_HELD_TICKS - 1, spareTicks});
					spareTicks -= gap;
					for (uint64_t tick = 0; tick < gap; ++tick)
						add(held);
				}
				add(move);
				held = move;
				// A jump is an edge: only its own tick takes off.
				held.Jump = false;
				heldAt = input.Tick;
			}
			return steps;
		}

		// Whether two moves ask the same of a step.
		bool SameStep(const PredictedStep &taken, const PendingStep &pending) {
			const engine::game::MoveInput &left = taken.Move, &right = pending.Move;
			return taken.Seconds == pending.Seconds && left.Direction == right.Direction &&
				   left.FacingDirection == right.FacingDirection && left.Jump == right.Jump &&
				   left.EditsHipHeight == right.EditsHipHeight &&
				   (!left.EditsHipHeight || left.HipHeight == right.HipHeight) &&
				   left.EditsPlatformStand == right.EditsPlatformStand &&
				   (!left.EditsPlatformStand || left.PlatformStand == right.PlatformStand);
		}

		bool Within(const engine::core::Vector3 &left, const engine::core::Vector3 &right, float most) {
			const auto apart = left - right;
			return std::abs(apart.X) <= most && std::abs(apart.Y) <= most && std::abs(apart.Z) <= most;
		}

		// Whether the authority's character is where the prediction had it before
		// `step`, to within what a published pose is rounded by.
		bool Confirms(
			const PredictedStep &step,
			const CFrame &frame,
			const engine::scene::Motion &motion,
			const engine::scene::Humanoid &humanoid,
			const engine::scene::CharacterState &state
		) {
			constexpr float ROUNDING = engine::scene::WIRE_POSITION_ERROR_METRES;
			// A speed that does not carry a body past the rounding in a replay window
			// of a sixtieth of a second a step.
			constexpr float DRIFT =
				ROUNDING * 60.0f / static_cast<float>(engine::script::PREDICTION_REPLAY_WINDOW);
			constexpr float TURN = 2.0f * engine::scene::WIRE_ANGULAR_ERROR_RADIANS_PER_SECOND;
			const engine::scene::Humanoid &had = step.Humanoid;
			if (!Within(step.Frame.Position, frame.Position, ROUNDING) ||
				!Within(step.Linear, motion.Linear, DRIFT) || !Within(step.Angular, motion.Angular, TURN) ||
				!Within(had.ExternalVelocity, humanoid.ExternalVelocity, DRIFT) ||
				!(std::abs(had.StoodHipHeight - humanoid.StoodHipHeight) <= ROUNDING))
				return false;
			// The angle between two rotations is twice the one between their quaternions.
			const float turned = std::abs(glm::dot(step.Frame.Rotation(), frame.Rotation()));
			if (!(turned >= std::cos(engine::scene::WIRE_ROTATION_ERROR_RADIANS))) return false;
			if (had.RootPart != humanoid.RootPart || had.Grounded != humanoid.Grounded ||
				(had.Grounded && had.GroundEntity != humanoid.GroundEntity) ||
				had.WalkSpeed != humanoid.WalkSpeed || had.JumpSpeed != humanoid.JumpSpeed ||
				had.HipHeight != humanoid.HipHeight || had.CapsuleHipHeight != humanoid.CapsuleHipHeight ||
				had.GroundSnapDistance != humanoid.GroundSnapDistance ||
				had.StepHeight != humanoid.StepHeight || had.MaxSlopeAngle != humanoid.MaxSlopeAngle ||
				had.SwimSpeed != humanoid.SwimSpeed || had.CanSwim != humanoid.CanSwim ||
				had.Enabled != humanoid.Enabled || had.AutoRotate != humanoid.AutoRotate ||
				had.PlatformStand || humanoid.PlatformStand ||
				engine::scene::IsDead(had) != engine::scene::IsDead(humanoid))
				return false;
			return step.State.Name == state.Name && step.State.Previous == state.Previous &&
				   step.State.Revision == state.Revision && step.State.RequestCount == state.RequestCount &&
				   step.State.DisabledCount == state.DisabledCount &&
				   std::equal(state.Requests, state.Requests + state.RequestCount, step.State.Requests) &&
				   std::equal(state.Disabled, state.Disabled + state.DisabledCount, step.State.Disabled) &&
				   std::abs(step.State.Elapsed - state.Elapsed) <= 0.5f * step.Seconds;
		}

		// Keeps a prediction that a new authority tick bears out, so that no move is
		// walked again.
		//
		// **When.** The pending steps are the last ones taken, the authority is where
		// the first of them began, and nothing the body could touch has changed since
		// it took them. A replay would then come to the same pose to within the
		// rounding of the published one, at the price of every pending step. Each tick
		// is tested, so what is kept is never further than that from the authority.
		//
		// **Not across a mouth, nor in a throat**, whose crossings are counted anew
		// from each published pose.
		bool ConfirmsPrediction(
			const Store &store,
			const LocalPlayerPrediction &prediction,
			const engine::scene::Character &rig,
			const engine::scene::Humanoid &humanoid,
			std::span<const PendingStep> pending,
			uint64_t tick
		) {
			const std::vector<PredictedStep> &trail = prediction.Trail;
			if (pending.empty() || pending.size() > trail.size() || !prediction.Watched ||
				prediction.Disturbed || prediction.Throat.Riding || prediction.PendingTransits != 0 ||
				store.Has<engine::scene::WormholeRiding>(rig.Root) || RestingThere(store, rig))
				return false;
			const auto taken = std::span(trail).last(pending.size());
			const engine::scene::WorldGravity world = engine::scene::WorldGravityOf(store);
			uint64_t stands = tick;
			for (size_t at = 0; at < pending.size(); ++at) {
				stands += TicksOf(store, pending[at].Seconds);
				if (!SameStep(taken[at], pending[at]) ||
					taken[at].Weight !=
						engine::scene::WeightOf(store, world, rig.Root, taken[at].Frame.Position) ||
					(taken[at].ByWater && taken[at].WaterTick != stands))
					return false;
			}
			const auto *motion = store.Get<engine::scene::Motion>(rig.Root);
			const auto *state = store.Get<engine::scene::CharacterState>(rig.Humanoid);
			return Confirms(
				taken.front(),
				store.Get<Transform>(rig.Root)->Frame,
				motion != nullptr ? *motion : engine::scene::Motion{},
				humanoid,
				state != nullptr ? *state : engine::scene::CharacterState{}
			);
		}

		void AdvancePositionCorrection(Store &store) {
			auto *prediction = store.ResourceMutable<LocalPlayerPrediction>();
			if (!prediction || prediction->CorrectionSeconds <= 0) return;
			const float delta = store.Time().FrameDelta;
			if (!std::isfinite(delta) || delta <= 0) return;
			const float remaining = std::max(0.f, prediction->CorrectionSeconds - delta);
			prediction->PositionCorrection =
				prediction->PositionCorrection * (remaining / prediction->CorrectionSeconds);
			prediction->CorrectionSeconds = remaining;
		}

		CFrame PredictionPresentationFrame(const Store &store, const LocalPlayerPrediction &prediction) {
			const auto time = store.Time();
			// A host that predicts before it ticks draws a frame without a tick a
			// part of a tick behind the pose, and one of several ticks ahead of it.
			// The alpha alone would step the body back and hold it still in turn.
			double ticks = time.Alpha;
			if (prediction.StandsForTick != 0)
				ticks += std::clamp(
					static_cast<double>(time.Tick) - static_cast<double>(prediction.StandsForTick),
					-1.0,
					static_cast<double>(MAXIMUM_HELD_TICKS)
				);
			const double seconds = prediction.PresentationOffsetSeconds + ticks * time.Delta;
			auto frame = prediction.Frame;
			if (seconds != 0 && std::isfinite(seconds) &&
				std::abs(seconds) <= std::numeric_limits<float>::max())
				frame = engine::physics::Advanced(
					frame, prediction.Linear, prediction.Angular, static_cast<float>(seconds)
				);
			frame.Position = frame.Position + prediction.PositionCorrection;
			return frame;
		}

		// Whether `entity` is a body this client stepped for its player in the
		// last tick (`Client::SubmitOwned`), whose row is then this machine's
		// latest. A host that steps nothing, as Studio's Play does, has none.
		bool SteppedHere(const Store &store, Entity entity) {
			const auto *stepped = store.Resource<engine::physics::OwnedStep>();
			return stepped != nullptr &&
				   std::binary_search(
					   stepped->Bodies.begin(), stepped->Bodies.end(), entity, [](Entity a, Entity b) {
						   return a.Id < b.Id;
					   }
				   );
		}

		// `OwnedStep` is this session's run-ahead: a world saved with it would
		// step bodies from a tick that never happened, so nothing is kept.
		void WriteOwnedSteps(engine::core::ByteWriter &, const void *, size_t) {}
		void ReadOwnedSteps(engine::core::ByteReader &, void *destination, size_t count) {
			auto *steps = static_cast<engine::physics::OwnedStep *>(destination);
			for (size_t index = 0; index < count; index++)
				steps[index] = engine::physics::OwnedStep{};
		}

		// The local character's root and where its seat holds it, when it sits on
		// a body this client steps. It is drawn there rather than where the
		// authority last had it, or it would trail its own car.
		std::optional<std::pair<Entity, CFrame>> SeatedHere(const Store &store) {
			const auto *local = store.Resource<engine::scene::LocalPlayer>();
			if (local == nullptr) return std::nullopt;
			const auto *rig =
				store.Get<engine::scene::Character>(engine::scene::CharacterOf(store, local->Instance));
			if (rig == nullptr || !store.Has<engine::scene::CharacterHold>(rig->Root)) return std::nullopt;
			const Entity seat = engine::scene::SeatOf(store, rig->Humanoid);
			if (seat == engine::ecs::NULL_ENTITY || !SteppedHere(store, store.ParentOf(seat)))
				return std::nullopt;
			return std::pair{rig->Root, engine::scene::SeatedFrame(store, seat)};
		}

		// Publishes where the replica's own character is drawn this frame, which
		// is the prediction rather than the authority's row, so the camera script
		// (through `BasePart:GetRenderCFrame`) keeps the eye on the body it sees
		// and a portal arm is mapped from the drawn pose.
		//
		// **And what the drawn root's throat and crossings are.** While the
		// prediction rides a throat its rider is mirrored onto the root as a
		// client-local `scene::WormholeRider` (no wire form), so the lens draws
		// it at its predicted throat point and a following camera marches from
		// it; the authority's riding of that root, which lags, is not drawn
		// (`scene::ResolveWormholeRiders`). Crossings the prediction made ahead
		// of the row are composed onto the row's `PortalTransit`, so the camera
		// script turns when the body is drawn through, not a round trip later.
		void PublishRenderPose(Store &store) {
			engine::scene::RenderPose drawn;
			const Entity before = store.HasResource<engine::scene::RenderPose>()
									  ? store.Resource<engine::scene::RenderPose>()->Root
									  : engine::ecs::NULL_ENTITY;
			const auto *prediction = store.Resource<LocalPlayerPrediction>();
			const bool riding = prediction != nullptr && prediction->Active && prediction->Throat.Riding &&
								store.Alive(prediction->Root);
			const auto seated = SeatedHere(store);
			if (seated && (prediction == nullptr || !prediction->Active)) {
				drawn.Root = seated->first;
				drawn.Frame = seated->second;
			}
			if (prediction != nullptr && prediction->Active) {
				drawn.Root = prediction->Root;
				drawn.Frame = PredictionPresentationFrame(store, *prediction);
				if (prediction->PendingTransits != 0) {
					engine::scene::PortalTransit row;
					if (const auto *went = store.Get<engine::scene::PortalTransit>(prediction->Root))
						row = *went;
					drawn.TransitFrame = (prediction->PendingTransit * row.Frame).Orthonormalize();
					drawn.TransitScale = row.Scale;
					drawn.TransitSerial = row.Serial + prediction->PendingTransits;
					drawn.PredictedTransits = prediction->PendingTransits;
				}
			}
			const auto unmirror = [&store](Entity root) {
				if (const auto *mirrored = store.Get<engine::scene::WormholeRider>(root);
					mirrored != nullptr && mirrored->Kind == engine::scene::WormholeRiderKind::Character)
					store.Remove<engine::scene::WormholeRider>(root);
			};
			if (before != engine::ecs::NULL_ENTITY && before != drawn.Root && store.Alive(before))
				unmirror(before);
			if (riding)
				store.Set(prediction->Root, prediction->Throat.Rider);
			else if (drawn.Root != engine::ecs::NULL_ENTITY && store.Alive(drawn.Root))
				unmirror(drawn.Root);
			store.SetResource(drawn);
		}

		// Derives render poses from received ticks; interpolated poses never enter ECS.
		// Surface cameras are aimed from this client's viewer.
		void AimReplicatedSurfaces(Store &store) {
			(void)engine::scene::AimSurfaceCameras(store);
		}

		// How far a dead-reckoned body may be carried past where the authority
		// last put it, as a multiple of its own smallest half-extent.
		//
		// **The second bound, and it is the one that stands in for collision.**
		// Nothing here runs a broad phase, a narrow phase or a solver: a replica
		// holds whichever colliders interest management let it see, so a swept
		// stop would be right about the geometry that arrived and confidently
		// wrong about the geometry that did not - and building the index to ask
		// with is a per-tick pass over the whole replicated world, which is the
		// simulation `mono.client/AGENTS.md` says this process does not run.
		//
		// So the guess is bounded instead of tested. At one half-extent the
		// worst an unrun contact can cost is a body overlapping something it was
		// already touching, which is what a contact looks like anyway and what
		// the correction absorbs. Unbounded it is a crate two metres inside a
		// wall, which is the case `D00015(c)` says is worse than not guessing at
		// all.
		//
		// The smallest half-extent rather than the largest, because passing
		// *through* something is a question about a body's thinnest dimension.
		// Rotation is not bounded: a body spinning in place leaves nowhere.
		constexpr float RECKON_HALF_EXTENTS = 1.0f;

		// Where a body nobody owns would be `seconds` after the pose the
		// authority last described, or that pose unchanged.
		//
		// **Extrapolate what nobody owns.** A `scene::NetworkOwner` says some
		// machine already simulates this body authoritatively, so there is
		// nothing arriving for a guess to be reconciled against and guessing
		// as well would simulate it twice with one of the two wrong. A body
		// with no `scene::Motion` carries no function to evaluate, and holding
		// is D00010's answer for exactly that case.
		CFrame DeadReckon(
			const Store &store, Entity entity, const CFrame &frame, const Bounds &bounds, double seconds
		) {
			const auto *motion = store.Get<engine::scene::Motion>(entity);
			if (motion == nullptr || store.Has<engine::scene::NetworkOwner>(entity)) {
				return frame;
			}

			float travelSeconds = static_cast<float>(seconds);
			const float reachMetres =
				RECKON_HALF_EXTENTS *
				std::min({bounds.HalfExtent.X, bounds.HalfExtent.Y, bounds.HalfExtent.Z});
			const float speed = motion->Linear.Magnitude();
			if (speed * travelSeconds > reachMetres) {
				// Only reached with a positive speed, so there is no zero to
				// divide by.
				travelSeconds = reachMetres / speed;
			}

			return engine::physics::Advanced(frame, motion->Linear, motion->Angular, travelSeconds);
		}

		// What the draw list was made from, so that a picture makes again only the
		// rows that may look different from the last one.
		//
		// A resource of a replica that is presented. It never crosses a wire or a
		// save: an empty one makes the next collection walk every row.
		struct RetainedRows {
			// Whether the rows below stand for the draw list as it is.
			bool Ready = false;
			// Rows made from entities. What stands after them is made anew each time.
			size_t Base = 0;
			// The row of an entity. Filled by the first collection that looks one up.
			std::unordered_map<uint64_t, uint32_t> RowOf;
			// Rows made again for every picture, since what places them is not one
			// component of their own: limbs and bodies this client steps.
			std::vector<Entity> Live;
			// One for each row, which are in `Live`, and the pass that made it last.
			//@{
			std::vector<uint8_t> InLive;
			std::vector<uint32_t> MadeIn;
			uint32_t Pass = 0;
			//@}
			// Rows placed by something outside the entity on the last picture: the
			// predicted character, its seat, and what was carried past its last pose.
			std::vector<Entity> Placed;
			// Writes of each of `RowWrites` seen so far, and the `Skeleton` rows.
			std::vector<uint64_t> Seen;
			uint64_t Skeletons = 0;
			// Whether the last collection appended particles.
			bool Particles = false;
		};

		void WriteRetainedRows(engine::core::ByteWriter &, const void *, size_t) {}
		void ReadRetainedRows(engine::core::ByteReader &, void *destination, size_t count) {
			auto *rows = static_cast<RetainedRows *>(destination);
			for (size_t index = 0; index < count; index++)
				rows[index] = RetainedRows{};
		}

		// The components one draw row is made from. A new input of
		// `ReplicatedRowMaker` belongs here too, or its change is not drawn.
		std::span<const engine::ecs::ComponentId> RowWrites() {
			using engine::ecs::Components;
			static const std::array ids{
				Components::Of<Transform>(),
				Components::Of<Bounds>(),
				Components::Of<Visual>(),
				Components::Of<SurfaceAppearance>(),
				Components::Of<Tags>(),
				Components::Of<LocalTransparency>(),
				Components::Of<engine::scene::CharacterLimb>(),
				Components::Of<engine::scene::LODAuto>(),
				Components::Of<engine::scene::LODCustom>(),
				Components::Of<engine::scene::LODSettings>(),
				Components::Of<engine::scene::RenderEffects>(),
				Components::Of<engine::scene::NetworkOwner>(),
				Components::Of<engine::scene::LocalReveal>(),
				Components::Of<engine::scene::PlacementCut>(),
			};
			return ids;
		}

		// The same, and the tag that takes a row out of the picture.
		std::span<const engine::ecs::ComponentId> RowMembers() {
			static const std::vector<engine::ecs::ComponentId> ids = [] {
				std::vector<engine::ecs::ComponentId> found(RowWrites().begin(), RowWrites().end());
				found.push_back(engine::ecs::Components::Of<engine::scene::OutsideWorld>());
				return found;
			}();
			return ids;
		}

		// Makes the draw row of one replicated entity, for the walk over all of
		// them and for the pass over the changed ones.
		class ReplicatedRowMaker {
		  public:
			ReplicatedRowMaker(Store &store, SnapshotBuffer &buffer)
				: World(store), Buffer(buffer), ReckonSeconds(buffer.DeadReckonSeconds()),
				  Seated(SeatedHere(store)) {
				const auto *prediction = store.Resource<LocalPlayerPrediction>();
				if (prediction != nullptr && prediction->Active) {
					PredictedRoot = prediction->Root;
					Presented = PredictionPresentationFrame(store, *prediction);
				}
			}

			// The row, or nothing for an entity that is not drawn.
			std::optional<DrawInstance>
			Make(Entity entity, const Transform &transform, const Bounds &bounds, const Visual &visual) {
				ReadColumns(entity);
				const auto *reveal = Read<engine::scene::LocalReveal>(entity, Columns.Reveal);
				if (!visual.Visible && (reveal == nullptr || reveal->Share == 0.0f)) return std::nullopt;

				const auto *limb = Read<engine::scene::CharacterLimb>(entity, Columns.Limb);
				const CFrame frame = Place(entity, transform, bounds, limb);

				// `LocalTransparency` is this machine's alone: nothing arrived to
				// fill the row, and nothing sends what a script writes into it.
				DrawInstance instance = engine::scene::MakeDrawInstance(
					frame,
					bounds,
					visual,
					Read<SurfaceAppearance>(entity, Columns.Appearance),
					Read<Tags>(entity, Columns.Tagged),
					entity.Id,
					Read<LocalTransparency>(entity, Columns.Local),
					// Which rig this row belongs to, so a portal cuts a replicated
					// character in one piece.
					limb,
					Read<engine::scene::LODAuto>(entity, Columns.LodAuto),
					Read<engine::scene::LODCustom>(entity, Columns.LodCustom),
					Read<engine::scene::LODSettings>(entity, Columns.LodSettings),
					Read<engine::scene::RenderEffects>(entity, Columns.Effects)
				);
				if (reveal != nullptr) instance.Reveal = reveal->Share;
				if (Columns.Cut)
					instance.Cuts =
						static_cast<uint16_t>(World.Get<engine::scene::PlacementCut>(entity)->Count);
				// Fully transparent rows stop here, before residency, sorting,
				// shadows or portal cloning can charge for geometry that
				// contributes no pixel.
				if (instance.Transparency >= 1.0f) return std::nullopt;
				return instance;
			}

			// The same for an entity named by a list, which may have gone, or may
			// not be in the picture any more.
			std::optional<DrawInstance> Make(Entity entity) {
				if (!World.Alive(entity) || World.Has<engine::scene::OutsideWorld>(entity))
					return std::nullopt;
				const auto *transform = World.Get<Transform>(entity);
				const auto *bounds = World.Get<Bounds>(entity);
				const auto *visual = World.Get<Visual>(entity);
				if (transform == nullptr || bounds == nullptr || visual == nullptr) return std::nullopt;
				return Make(entity, *transform, *bounds, *visual);
			}

			// Whether the entity made last is one for `RetainedRows::Live`.
			bool IsLive() const {
				return Columns.Limb || Columns.Owned;
			}

			// The rows that something outside the entity places in this picture.
			void ListPlaced(std::vector<Entity> &placed) {
				placed.clear();
				if (PredictedRoot != engine::ecs::NULL_ENTITY) placed.push_back(PredictedRoot);
				if (Seated) placed.push_back(Seated->first);
				if (ReckonSeconds > 0.0)
					World.Each<const engine::scene::Motion>([&](Entity entity,
																const engine::scene::Motion &motion) {
						if (!(motion.Linear == Vector3::Zero) || !(motion.Angular == Vector3::Zero))
							placed.push_back(entity);
					});
			}

			// Where the predicted character is drawn, for `ContinueCameraBodyPose`.
			CFrame Presented;

		  private:
			// Which optional components the rows of one table carry. Rows of one
			// table arrive together and their component list is the same interned
			// span, so it is resolved once per table and a row only pays a `Get`
			// for a component its table has.
			struct OptionalColumns {
				const engine::ecs::ComponentId *Table = nullptr;
				bool Limb = false, Appearance = false, Tagged = false, Local = false, LodAuto = false,
					 LodCustom = false, LodSettings = false, Effects = false, Owned = false, Reveal = false,
					 Cut = false;
			};

			void ReadColumns(Entity entity) {
				const std::span<const engine::ecs::ComponentId> carried = World.ComponentsOf(entity);
				if (carried.data() == Columns.Table && Columns.Table != nullptr) return;
				const auto has = [&carried]<class T>(std::type_identity<T>) {
					return std::binary_search(
						carried.begin(), carried.end(), engine::ecs::Components::Of<T>()
					);
				};
				Columns.Table = carried.data();
				Columns.Limb = has(std::type_identity<engine::scene::CharacterLimb>{});
				Columns.Appearance = has(std::type_identity<SurfaceAppearance>{});
				Columns.Tagged = has(std::type_identity<Tags>{});
				Columns.Local = has(std::type_identity<LocalTransparency>{});
				Columns.LodAuto = has(std::type_identity<engine::scene::LODAuto>{});
				Columns.LodCustom = has(std::type_identity<engine::scene::LODCustom>{});
				Columns.LodSettings = has(std::type_identity<engine::scene::LODSettings>{});
				Columns.Effects = has(std::type_identity<engine::scene::RenderEffects>{});
				Columns.Owned = has(std::type_identity<engine::scene::NetworkOwner>{});
				Columns.Reveal = has(std::type_identity<engine::scene::LocalReveal>{});
				Columns.Cut = has(std::type_identity<engine::scene::PlacementCut>{});
			}

			template <class T> const T *Read(Entity entity, bool carried) const {
				return carried ? World.Get<T>(entity) : nullptr;
			}

			CFrame Place(
				Entity entity,
				const Transform &transform,
				const Bounds &bounds,
				const engine::scene::CharacterLimb *limb
			) {
				// What this client steps or predicts is drawn where it has it.
				if (limb != nullptr) {
					if (Seated && limb->Root == Seated->first)
						return Seated->second * engine::scene::CharacterLimbFrame(World, *limb);
				}
				if (Seated && entity == Seated->first) return Seated->second;
				if (Columns.Owned && SteppedHere(World, entity)) return transform.Frame;
				if (PredictedRoot != engine::ecs::NULL_ENTITY) {
					if (entity == PredictedRoot) return Presented;
					if (limb != nullptr && limb->Root == PredictedRoot)
						return Presented * engine::scene::CharacterLimbFrame(World, *limb);
				}

				std::optional<CFrame> interpolated = Buffer.Sample(limb != nullptr ? limb->Root : entity);
				// No history: a row that arrived this frame, or the predicted range.
				// Neither is something to extrapolate.
				if (!interpolated) return transform.Frame;
				if (limb != nullptr)
					interpolated = *interpolated * engine::scene::CharacterLimbFrame(World, *limb);
				return ReckonSeconds > 0.0 ? DeadReckon(World, entity, *interpolated, bounds, ReckonSeconds)
										   : *interpolated;
			}

			Store &World;
			SnapshotBuffer &Buffer;
			// Zero unless the buffer has run out of ticks to interpolate between.
			double ReckonSeconds = 0.0;
			std::optional<std::pair<Entity, CFrame>> Seated;
			Entity PredictedRoot = engine::ecs::NULL_ENTITY;
			OptionalColumns Columns;
		};

		// Lists the rows that may differ from the ones `retained` stands for, or
		// answers `false` when that is not known.
		bool ListChangedRows(
			Store &store, SnapshotBuffer &buffer, RetainedRows &retained, std::vector<Entity> &changed
		) {
			ENGINE_PROFILE_CAT("find changed rows", engine::core::ProfileCategory::Simulation);
			static const Name READER("client.ReplicatedRows");
			const std::span<const engine::ecs::ComponentId> writes = RowWrites();
			for (const engine::ecs::ComponentId id : writes)
				store.Observe(id);

			// Both journals are taken whatever the answer is, so that they start over.
			bool known = engine::ecs::TakeMembership(store, READER, RowMembers(), changed, writes);
			std::vector<Entity> moved;
			known = buffer.TakeMoved(moved) && known;
			if (retained.Seen.size() != writes.size()) {
				retained.Seen.assign(writes.size(), 0);
				known = false;
			}
			known = known && retained.Ready;
			for (size_t index = 0; index < writes.size(); index++) {
				const uint64_t version = store.ComponentChangeVersion(writes[index]);
				if (version == retained.Seen[index]) continue;
				retained.Seen[index] = version;
				if (known)
					store.EachConstChangedRuns(
						writes[index], [&](const Entity *entities, const void *, size_t rows) {
							changed.insert(changed.end(), entities, entities + rows);
						}
					);
			}
			if (!known) return false;
			changed.insert(changed.end(), moved.begin(), moved.end());
			changed.insert(changed.end(), retained.Live.begin(), retained.Live.end());
			changed.insert(changed.end(), retained.Placed.begin(), retained.Placed.end());
			// Past this, a walk over every row costs less than looking them up.
			return changed.size() * 2 < retained.Base;
		}

		// Makes the named rows again where they stand. `false` when one came or
		// went, which only a walk puts in its place.
		bool MakeChangedRows(
			DrawList &drawList,
			RetainedRows &retained,
			ReplicatedRowMaker &maker,
			std::span<const Entity> changed,
			bool &different
		) {
			ENGINE_PROFILE_CAT("make changed rows", engine::core::ProfileCategory::Simulation);
			if (retained.RowOf.empty()) {
				retained.RowOf.reserve(retained.Base);
				for (size_t row = 0; row < retained.Base; row++)
					retained.RowOf.emplace(drawList.Instances[row].Source, static_cast<uint32_t>(row));
			}
			retained.MadeIn.resize(retained.Base, 0);
			if (++retained.Pass == 0) {
				std::ranges::fill(retained.MadeIn, 0);
				retained.Pass = 1;
			}
			for (const Entity entity : changed) {
				const auto found = retained.RowOf.find(entity.Id);
				const bool drawn = found != retained.RowOf.end();
				if (drawn && retained.MadeIn[found->second] == retained.Pass) continue;
				std::optional<DrawInstance> made = maker.Make(entity);
				if (made.has_value() != drawn) return false;
				if (!drawn) continue;
				const uint32_t row = found->second;
				retained.MadeIn[row] = retained.Pass;
				if (retained.InLive[row] == 0 && maker.IsLive()) {
					retained.InLive[row] = 1;
					retained.Live.push_back(entity);
				}
				// A character that stands is made again too and comes out the same.
				// Unset padding can only make equal rows look different.
				static_assert(std::is_trivially_copyable_v<DrawInstance>);
				if (std::memcmp(&drawList.Instances[row], &*made, sizeof(DrawInstance)) != 0)
					different = true;
				// The palette pass that follows gives a skinned row its bones.
				drawList.Instances[row] = *made;
				drawList.RowsMade++;
			}
			return true;
		}

		// Makes every row. Entity joins are required here; the capacity of the draw
		// list survives.
		//
		// Only Workspace is drawn. The authority sends shared storage too
		// (`ReplicatedStorage`, `Lighting` and their template rigs), so rows marked
		// `scene::OutsideWorld` by `scene.world-membership.present` are left out
		// here, and so is a row the replica hid with `Visible`. Optional appearance
		// and tag components must not be query requirements.
		//
		// **Serial.** `SnapshotBuffer::Sample` counts what it answered and is not
		// safe on several threads, and a hidden row leaves no place in the list, so
		// a worker cannot know where its rows go. A release build took 77 ns a row,
		// and a picture walks them all only when a row came or went.
		void
		MakeEveryRow(Store &store, DrawList &drawList, RetainedRows &retained, ReplicatedRowMaker &maker) {
			ENGINE_PROFILE_CAT("make every row", engine::core::ProfileCategory::Simulation);
			ENGINE_DELTA("client.replica.rows.build");
			drawList.Instances.clear();
			drawList.Instances.reserve(store.CountMatching<Transform, Bounds, Visual>());
			retained.RowOf.clear();
			retained.Live.clear();
			retained.InLive.clear();
			store.Query<const Transform, const Bounds, const Visual>()
				.Without<engine::scene::OutsideWorld>()
				.Each([&](Entity entity,
						  const Transform &transform,
						  const Bounds &bounds,
						  const Visual &visual) {
					const std::optional<DrawInstance> made = maker.Make(entity, transform, bounds, visual);
					if (!made) return;
					drawList.Instances.push_back(*made);
					retained.InLive.push_back(maker.IsLive());
					if (maker.IsLive()) retained.Live.push_back(entity);
				});
			retained.Base = drawList.Instances.size();
			retained.MadeIn.assign(retained.Base, 0);
			retained.Pass = 0;
			drawList.RowsMade += retained.Base;
		}

		void CollectReplicated(Store &store) {
			auto *drawList = store.ResourceMutable<DrawList>();
			auto *buffer = store.ResourceMutable<SnapshotBuffer>();
			auto *retained = store.ResourceMutable<RetainedRows>();
			if (drawList == nullptr || buffer == nullptr || retained == nullptr) {
				return;
			}

			// Advance with the world's frame delta so stalls remain testable.
			buffer->Advance(store.Time().FrameDelta);
			const double reckonSeconds = buffer->DeadReckonSeconds();

			ReplicatedRowMaker maker(store, *buffer);
			std::vector<Entity> changed;
			bool different = false;
			bool kept = ListChangedRows(store, *buffer, *retained, changed);
			maker.ListPlaced(retained->Placed);
			if (kept) {
				changed.insert(changed.end(), retained->Placed.begin(), retained->Placed.end());
				// What the last collection appended is made anew below.
				drawList->Instances.resize(retained->Base);
				kept = MakeChangedRows(*drawList, *retained, maker, changed, different);
			}
			if (!kept) MakeEveryRow(store, *drawList, *retained, maker);

			store.Observe<engine::scene::Skeleton>();
			const uint64_t skeletons = store.ComponentMembershipVersion<engine::scene::Skeleton>();
			const bool sameSkinned = kept && skeletons == retained->Skeletons;
			retained->Skeletons = skeletons;
			engine::render::CollectSkinPalettes(store, *drawList, store.Time().Alpha, sameSkinned);

			// A held camera body takes rows out of the list and puts its own in.
			retained->Ready = !store.HasResource<engine::scene::CameraCharacterHold>();
			const bool continuedBody = engine::scene::ContinueCameraBodyPose(
				store, maker.Presented, drawList->Instances, drawList->JointFrames
			);
			if (!continuedBody) engine::core::Metrics::Count("replica.body-pose.refused", 1);
			engine::core::Metrics::Count(
				"replica.instances", static_cast<double>(drawList->Instances.size())
			);

			const size_t bodies = drawList->Instances.size();
			engine::scene::AppendPhysicalParticleRows(store, drawList->Instances);
			// Particles move in every picture, and so may a palette. A picture that
			// made no row and shows neither keeps its revision, and the renderer keeps
			// what it built from the rows.
			const bool particles = drawList->Instances.size() != bodies || retained->Particles;
			retained->Particles = drawList->Instances.size() != bodies;
			if (!kept || different || particles || !drawList->SkinnedRows.empty())
				drawList->RowsRevision = engine::render::NextDrawRowsRevision();

			engine::core::Metrics::Count("replica.behind.ticks", buffer->Behind());
			engine::core::Metrics::Count("replica.stalls", static_cast<double>(buffer->Stats().Stalls));

			// Against `replica.stalls`, this says how much of a stall was
			// covered by a guess rather than by a freeze.
			engine::core::Metrics::Count("replica.reckon.seconds", reckonSeconds);

			engine::core::Metrics::Count("replica.tickrate", buffer->MeasuredTickRate());
		}
	}

	namespace {
		// Moves the predicted character with a world's origin. A prediction
		// across a portal needs nothing here: a world with a mouth to another
		// world holds its origin.
		void ShiftPrediction(Store &store, const engine::core::Vector3 &delta) {
			auto *prediction = store.ResourceMutable<LocalPlayerPrediction>();
			if (prediction == nullptr) return;
			prediction->Frame.Position = prediction->Frame.Position + delta;
			prediction->Trail.clear();
			prediction->PendingTransit = engine::world::ShiftedMap(prediction->PendingTransit, 1.0f, delta);
			engine::core::CFrame &entry = prediction->Throat.Rider.Entry;
			entry.Position = entry.Position + delta;
		}
	}

	void RebuildReplicatedRows(Store &store) {
		if (auto *retained = store.ResourceMutable<RetainedRows>()) retained->Ready = false;
	}

	void RegisterClientPredictionComponents() {
		(void)engine::world::RegisterOriginShift("client.prediction", ShiftPrediction);
		engine::ecs::Components::Register<LocalPlayerPrediction>(
			"client.LocalPlayerPrediction", WriteLocalPlayerPredictions, ReadLocalPlayerPredictions
		);
		engine::ecs::Components::Register<PortalInputHistory>(
			"client.PortalInputHistory", WritePortalInputHistories, ReadPortalInputHistories
		);
		engine::ecs::Components::Register<NativePlayerPrediction>(
			"client.NativePlayerPrediction", WriteNativePredictions, ReadNativePredictions
		);
		engine::ecs::Components::Register<engine::physics::OwnedStep>(
			"client.OwnedStep", WriteOwnedSteps, ReadOwnedSteps
		);
		engine::ecs::Components::Register<RetainedRows>(
			"client.RetainedRows", WriteRetainedRows, ReadRetainedRows
		);
	}

	namespace {
		// A replica's scripts are a client's whatever the caller asked, and keep
		// its word on whether Studio hosts them.
		engine::script::HostRole ClientRole(const engine::script::RuntimeLimits &limits) {
			engine::script::HostRole role = engine::script::HostRole::OfClient();
			role.Studio = limits.Role.Studio;
			return role;
		}
	}

	std::shared_ptr<engine::script::Runtime> BuildReplicatedWorld(
		Store &store,
		Scheduler &scheduler,
		const InterpolationSettings &interpolation,
		const engine::script::RuntimeLimits &runtimeLimits
	) {
		// Register snapshot component names before applying one.
		engine::scene::RegisterSceneComponents();

		// **The interface and the scripts too, and before rather than lazily.**
		// A snapshot naming a component this build has not registered is refused
		// whole - `Store::Apply` will not half-merge a world - so a replica that
		// waited for `InstallGuiServices` to register `gui.` on its first tick
		// would refuse the join that arrived before it. The *classes* have the
		// same deadline for a different reason: an instance whose class name
		// does not resolve here arrives untyped, and `ClientScriptsIn` decides
		// what to run by asking whether a row is a `LocalScript`.
		//
		// Both calls register their components first and both are idempotent.
		//
		// **And `scene`'s classes, which were the ones actually missing.** The
		// paragraph above is exactly right about why an unresolved class name
		// matters and then registers `gui` and `script` and stops - so every
		// `Part`, `SpawnLocation` and `Model` a snapshot named arrived untyped,
		// with `ecs: 'Workspace' is not a class registered here` in the log to
		// say so.
		//
		// **It cost 81% of a replica's traffic**, and the path is worth stating
		// because nothing about it looks like bandwidth. `ecs.InstanceClass`
		// crosses as a class *name*; a replica that cannot resolve the name
		// stores an empty one, so the row reads 13 bytes on the authority and 4
		// here. The anti-entropy audit compares the two, disputes the group,
		// and a dispute re-arms the recovery walk - which then re-sends every
		// row of every entity every few ticks, for ever, over a difference no
		// amount of re-sending can fix. Measured on `loadtest` with four
		// clients and nothing moving: 91,507 B/s before, 16,964 after.
		//
		// `mono.studio` calls this and the registry is process-wide, which is
		// exactly why the editor never showed it.
		engine::scene::RegisterSceneClasses();

		// The interface, the scripts and what an instance document names: a
		// teleport writes the leaving gui as one and the next replica reads it,
		// long after the component table has sealed.
		engine::game::RegisterGameClasses();

		// Register client resources before their component ids are minted.
		RegisterClientComponents();

		// **And the replication module's own, which nothing was doing.** A
		// `SnapshotBuffer` is a resource, a resource is keyed by a component id,
		// and one minted from the compiler's spelling is a world `Store::Save`
		// refuses - so a replica could not be snapshotted, which is what the
		// studio does every time Play is pressed. `engine::render::DrawList` two lines
		// down is the same fix for the same reason, one version earlier.
		engine::replication::RegisterReplicationComponents();

		store.SetResource(DrawList{});
		store.SetResource(RetainedRows{});

		// Per-world state belongs in the store.
		store.SetResource(SnapshotBuffer{interpolation});

		// A replica steps only the bodies its player owns (`Client::SubmitOwned`),
		// and its local camera has to query the walls the authority sent. The
		// broadphase indexes received colliders and moves no other body.
		engine::physics::PreparePhysicsWorld(store);
		// The fall the local prediction applies until the authority's
		// replicated `scene::Gravity` arrives.
		engine::scene::PrepareGravity(store);
		engine::weather::RegisterWeatherClockSystem(scheduler);
		engine::game::RegisterWeatherGroundSystem(scheduler);
		engine::game::RegisterPhysicalParticleSystem(scheduler);
		// Notes what is in the water, for the picture and for scripts. The
		// authority does the pushing.
		engine::water::RegisterWaterSystem(scheduler);
		// Ground and plants never cross, only their recipes: this machine makes both
		// round its own viewer, to draw and for the body it predicts to stand on.
		engine::scene::RegisterTerrainSystem(scheduler);
		engine::vegetation::RegisterVegetationSystem(
			scheduler, engine::vegetation::VegetationRole::Presented
		);
		// **Cloth, soft bodies and strands are secondary motion every presenting
		// machine steps for itself.** The authority steps them only for its own
		// queries and publishes no mesh, so without these a replica would draw
		// every lattice and strand without vertices and every soft body rigid.
		engine::deform::RegisterClothSystem(scheduler, true);
		engine::deform::RegisterSoftBodySystem(scheduler, true);
		engine::deform::RegisterStrandSystem(scheduler, true);
		// Clip timelines for every track, and the clock for this client's own
		// tracks: the predicted character's locomotion advances and fires its
		// markers here, while the authority's tracks keep what was sent.
		engine::game::RegisterRootMotionSystem(scheduler);
		engine::scene::RegisterAnimationClockSystem(scheduler);
		// And its own sounds, and where the server's are.
		engine::scene::RegisterSoundClockSystem(scheduler);

		// **The two resources that make a replica somewhere a player stands
		// rather than somewhere they watch.** Both are on
		// `replication::LocalToTheClient`'s list, so nothing arriving from the
		// server ever overwrites them - which is precisely what makes it safe
		// to keep this machine's keyboard and this machine's camera in a world
		// whose every other row is somebody else's answer.
		store.SetResource(engine::scene::InputState{});
		store.SetResource(engine::scene::ControllerState{});
		store.SetResource(engine::scene::TouchState{});

		// Scripts create local emitters and trails here. Use the same device
		// requests and attachment/ribbon passes as other displayed worlds.
		InstallEffectsPresentation(store, scheduler);

		// PreRender derives draw data and mirror aim; the replica does not simulate.
		//
		// **The camera itself is the client's camera script**, which runs in
		// `script-render-stepped` after this has published the predicted root it
		// follows. Turning the view moves no row the server owns.
		scheduler.Add("replica-camera", Phase::PreRender, [](Store &store) {
			ParentReplicaCamera(store);
			AdvancePositionCorrection(store);
			PublishRenderPose(store);
		});

		// **Posed here and never stepped here.** A character's limbs hang off a
		// root the *server* moved and this machine interpolated, so the product
		// that places them has to run wherever the picture is made. The step and
		// the ground query deliberately do not: this world simulates nothing.
		// After the sampler and IK, so limbs follow this frame's bones.
		scheduler.Add(
			"pose-characters",
			Phase::PreRender,
			[](Store &store) { (void)engine::scene::PoseCharacters(store); },
			SystemOrder{{}, {}, {}, {"evaluate-animations", "scene.ik"}}
		);
		scheduler.SetCategory("pose-characters", engine::core::ProfileCategory::Bones);

		// A sword a client script welds to a hand rides the hand drawn this frame.
		engine::scene::RegisterLocalWeldSystems(scheduler);
		engine::scene::RegisterMotorRigSystems(scheduler, engine::ecs::Phase::Animation);

		// **The camera is this machine's own, so it crosses throats here.** A
		// scripted or following eye that flies into a mouth is carried along the
		// throat by the same pass a simulating world runs; without it Studio's
		// Play client and a `--connect` client stopped the camera at the mouth.
		engine::physics::RegisterWormholeCameraSystem(scheduler);

		scheduler.Add(
			"aim-surface-cameras",
			Phase::PreRender,
			AimReplicatedSurfaces,
			SystemOrder{{}, {"replica-camera"}}
		);
		scheduler.SetCategory("aim-surface-cameras", engine::core::ProfileCategory::Portals);
		// Material children arrive as authored references. Resolve their maps and
		// shader names before collecting the replica's presentation rows.
		scheduler.Add("resolve-materials", Phase::PreRender, [](Store &world) {
			(void)engine::scene::SyncMaterials(world);
		});
		engine::render::RegisterAnimationPresentationSystems(scheduler);
		engine::scene::RegisterBoneControllerSystem(scheduler);
		// What `collect-replicated` and the effect collectors leave out. A
		// derived local tag: it never crosses the wire, and writing it advances
		// nothing the authority owns.
		engine::scene::RegisterPresentedWorldMembership(scheduler);
		scheduler.Add(
			"collect-replicated",
			Phase::PreRender,
			CollectReplicated,
			SystemOrder{
				{},
				{"resolve-attachments",
				 "pose-characters",
				 "follow-local-welds",
				 "aim-surface-cameras",
				 "resolve-materials",
				 "resolve-bones"}
			}
		);

		// **`GuiService` comes over the wire without the thing it is for**, and
		// that stayed true when the rest of `gui.` started crossing at v0.15.
		// `gui.GuiServiceState` holds `FocusedTextBox` - which box *this* person
		// is typing into - so it is deliberately client-local, and the row a
		// client is shown is a name and a class; `gui::Focus` and `gui::Select`
		// both read the state on it and both answer `false` without one, which
		// is a keyboard that never reaches a `TextBox` and nothing saying why.
		// `InstallGuiServices` mints nothing in a replica and completes whatever
		// arrived, so this is safe once a tick and does nothing on the ticks
		// before the join.
		scheduler.Add("replica-gui-services", Phase::PreSimulation, [](Store &world) {
			(void)engine::gui::InstallGuiServices(world);
			const auto *local = world.Resource<engine::scene::LocalPlayer>();
			if (local != nullptr)
				(void)engine::gui::RefreshPlayerGuiProjection(
					world, local->Instance, engine::scene::CharacterOf(world, local->Instance)
				);
		});
		scheduler.SetCategory("replica-gui-services", engine::core::ProfileCategory::Interface);

		// **A client's VM, over a world it does not own.** The role is what
		// decides which scripts it may run at all - a `Script` is the server's -
		// and `ClientScriptsIn` adds the container half below.
		engine::script::RuntimeLimits limits = runtimeLimits;
		limits.Role = ClientRole(runtimeLimits);
		// Every replica owns a camera before scripts or a viewport need it. The
		// Workspace may arrive later, when ParentReplicaCamera attaches it.
		if (AimReplicaViewer(store, {}, {}) == engine::ecs::NULL_ENTITY) {
			ENGINE_ERROR("replica '{}': could not create its camera", store.Name());
			return nullptr;
		}

		std::string failure;
		std::shared_ptr<engine::script::Runtime> runtime =
			engine::game::StartWorldScripts(store, scheduler, limits, failure);
		ParentReplicaCamera(store);

		// Reported rather than returned. A replica is empty at this point, so
		// there is nothing here to fail - but the parameter is filled in by the
		// same call three other hosts make, and swallowing it would make this the
		// one that hides a start-up error.
		if (!failure.empty()) {
			ENGINE_ERROR("replica '{}': {}", store.Name(), failure);
		}
		if (!runtime) return nullptr;

		// The scripts that arrive over the wire are started by the heartbeat
		// `StartWorldScripts` installed, through `Runtime::UpdateScripts`, the
		// same per-tick pass every host runs. The camera is parented ahead of
		// it, so a script that arrived this tick finds it under `Workspace`.
		scheduler.Add(
			"replica-camera",
			Phase::PreSimulation,
			[](Store &world) { ParentReplicaCamera(world); },
			{},
			engine::ecs::SystemLifetime::WorldBound
		);

		// The default chat window, once the join has built `ReplicatedFirst`
		// and named the local player. Its script starts with the next
		// `UpdateScripts`, like one that arrived over the wire.
		scheduler.Add(
			"replica-default-chat",
			Phase::PreSimulation,
			[installed = engine::ecs::NULL_ENTITY](Store &world) mutable {
				if (IsDefaultChat(world, installed)) return;
				const auto *replica = world.Resource<engine::world::Replica>();
				if (replica == nullptr || !replica->Joined ||
					world.Resource<engine::scene::LocalPlayer>() == nullptr)
					return;
				installed = InstallDefaultChat(world, DefaultChatLanguage(world));
			},
			{},
			engine::ecs::SystemLifetime::WorldBound
		);

		return runtime;
	}

	std::shared_ptr<engine::script::Runtime> AdoptReplicaScriptLanguage(
		Store &store,
		Scheduler &scheduler,
		const engine::script::RuntimeLimits &runtimeLimits,
		const engine::script::Runtime &current,
		bool &settled
	) {
		std::vector<Entity> arrived = engine::script::ClientScriptsIn(store);
		std::erase_if(arrived, [&](Entity script) {
			return !engine::script::ActiveSourceOf(store, script).IsValid() || IsDefaultChat(store, script) ||
				   engine::script::IsEngineDefaultScript(store, script);
		});
		if (arrived.empty()) return nullptr;
		settled = true;
		const engine::script::Language language = engine::script::ActiveLanguageOf(store, arrived.front());
		// A script in the current language may already have run; a world that
		// mixes languages is refused below as it is everywhere else.
		const bool anyCurrent = std::ranges::any_of(arrived, [&](Entity script) {
			return engine::script::ActiveLanguageOf(store, script) == current.Which();
		});
		if (language == current.Which() || anyCurrent) return nullptr;

		// One world runs one language: a window in the other one goes, and the
		// install system puts back one in this language on the next tick.
		RemoveDefaultChat(store, language);

		engine::script::RuntimeLimits limits = runtimeLimits;
		limits.Role = ClientRole(runtimeLimits);
		limits.EmptyLanguage = language;
		// The fresh runtime's heartbeat is taken from `WorldScriptHeartbeat`;
		// this scheduler only receives the duplicate registration.
		Scheduler scratch;
		std::string failure;
		std::shared_ptr<engine::script::Runtime> fresh =
			engine::game::StartWorldScripts(store, scratch, limits, failure);
		if (!failure.empty()) ENGINE_ERROR("replica '{}': {}", store.Name(), failure);
		if (!fresh) return nullptr;
		const bool beat = scheduler.Replace(
			"script-heartbeat",
			scheduler.SystemRevision("script-heartbeat") + 1,
			engine::game::WorldScriptHeartbeat(fresh, true)
		);
		const bool frame = scheduler.Replace(
			"script-render-stepped",
			scheduler.SystemRevision("script-render-stepped") + 1,
			engine::game::WorldScriptRenderStepped(fresh)
		);
		if (!beat || !frame) {
			ENGINE_ERROR("replica '{}': could not switch its scripts to the server's language", store.Name());
			return nullptr;
		}
		ENGINE_INFO(
			"replica '{}': client scripts arrived in {}, runtime switched",
			store.Name(),
			language == engine::script::Language::JavaScript ? "JavaScript" : "Luau"
		);
		return fresh;
	}

	Entity AimReplicaViewer(
		Store &store, const CFrame &frame, const engine::scene::Camera &lens, bool updateFallbackLens
	) {
		const auto *active = store.Resource<engine::scene::ActiveCamera>();
		// A present resource with no camera records an intentional script choice.
		if (active != nullptr && active->Entity == engine::ecs::NULL_ENTITY) return engine::ecs::NULL_ENTITY;
		Entity camera = active != nullptr ? active->Entity : engine::ecs::NULL_ENTITY;

		if (camera == engine::ecs::NULL_ENTITY || !store.Alive(camera) ||
			store.ClassOf(camera) == engine::scene::WorldCameraClass()) {
			// The reserved local range cannot collide with received authored rows.
			camera = store.CreatePredictedInstance(engine::scene::CameraClass(), "Camera");
			if (camera == engine::ecs::NULL_ENTITY) {
				return camera;
			}

			store.Set(camera, engine::ecs::ClientLocal{});
			store.Set(camera, engine::scene::TransientComponent{});
			store.Set(camera, engine::scene::Transform{frame});
			store.Set(camera, lens);

			engine::scene::ActiveCamera live;
			live.Entity = camera;
			store.SetResource(live);
			ParentReplicaCamera(store);
			return camera;
		}
		ParentReplicaCamera(store);

		// The local world's pose is only a fallback while automatic follow waits
		// for a subject. Explicit selections and scripted cameras own their pose.
		const auto *selection = store.Get<engine::scene::CameraSubject>(camera);
		const auto *shown = store.Get<engine::scene::Camera>(camera);
		if ((selection && !selection->Automatic) ||
			(shown && shown->Type == engine::scene::CameraType::Scriptable) ||
			engine::scene::CameraSubjectRoot(store, camera) != engine::ecs::NULL_ENTITY)
			return camera;

		// Guarded on the value differing, for `AimSurfaceCameras`' reason: a
		// `Set` marks the row dirty, and a viewer that has not moved is not a
		// write. A replica observes nothing today and that is not a reason to
		// emit changes it would have to.
		if (const auto *placement = store.Get<engine::scene::Transform>(camera);
			placement == nullptr || std::memcmp(&placement->Frame, &frame, sizeof(CFrame)) != 0) {
			store.Set(camera, engine::scene::Transform{frame});
		}

		if (updateFallbackLens) {
			if (const auto *current = store.Get<engine::scene::Camera>(camera);
				current == nullptr || !engine::scene::SameLens(*current, lens)) {
				store.Set(camera, lens);
			}
		}

		return camera;
	}

	namespace {
		// Lists the bodies whose pose or collider was written, came or went since the
		// last recorded tick, or answers `false` when that is not known.
		bool ListRecordedChanges(Store &store, std::vector<Entity> &changed) {
			static const Name READER("client.RecordedPoses");
			const std::array writes{
				engine::ecs::Components::Of<Transform>(),
				engine::ecs::Components::Of<engine::scene::PortalTransit>(),
				engine::ecs::Components::Of<engine::scene::Collider>()
			};
			for (const engine::ecs::ComponentId id : writes)
				store.Observe(id);
			if (!engine::ecs::TakeMembership(store, READER, writes, changed, writes)) return false;
			for (const engine::ecs::ComponentId id : writes)
				store.EachConstChangedRuns(id, [&changed](const Entity *entities, const void *, size_t rows) {
					changed.insert(changed.end(), entities, entities + rows);
				});
			// A body that moved is under more than one of them.
			std::ranges::sort(changed, {}, &Entity::Id);
			const auto repeated = std::ranges::unique(changed);
			changed.erase(repeated.begin(), repeated.end());
			return true;
		}

		// Past this many changed bodies, looking for one near the predicted character
		// costs as much as walking its moves again.
		constexpr size_t MAXIMUM_NEAR_CHECKS = 256;

		// Whether one of `changed` stood or stands where the predicted character may
		// touch it before its pending moves are spent. Called before the tick is
		// recorded, while `buffer` still has where each body came from.
		bool ChangedNearPrediction(
			const Store &store,
			const SnapshotBuffer &buffer,
			const LocalPlayerPrediction &prediction,
			std::span<const Entity> changed
		) {
			if (changed.size() > MAXIMUM_NEAR_CHECKS) return true;
			// A second at its speed is about twice the replay window.
			const float speed = std::max(prediction.Humanoid.WalkSpeed, prediction.Linear.Magnitude());
			const float reach = 2.0f * engine::scene::CHARACTER_HEIGHT + speed;
			// Written so that a number that is none counts as in reach.
			const auto inReach = [&](const CFrame &frame, float radius) {
				return !((frame.Position - prediction.Frame.Position).Magnitude() > reach + radius);
			};
			for (const Entity entity : changed) {
				if (entity == prediction.Root) continue;
				// A body that is gone cannot say what it was.
				if (!store.Alive(entity)) return true;
				const auto before = buffer.Latest(entity);
				const auto *collider = store.Get<engine::scene::Collider>(entity);
				const auto *transform = store.Get<Transform>(entity);
				if (collider == nullptr || transform == nullptr) {
					if (before && inReach(*before, 0.0f)) return true;
					continue;
				}
				const auto *limb = store.Get<engine::scene::CharacterLimb>(entity);
				if (limb != nullptr && limb->Root == prediction.Root) continue;
				const engine::core::Vector3 &extent = collider->Extent;
				const float radius = std::abs(extent.X) + std::abs(extent.Y) + std::abs(extent.Z);
				if (inReach(transform->Frame, radius) || (before && inReach(*before, radius))) return true;
			}
			return false;
		}

		void RecordPose(const Store &store, SnapshotBuffer &buffer, uint64_t tick, Entity entity) {
			const auto *transform = store.Alive(entity) ? store.Get<Transform>(entity) : nullptr;
			if (transform == nullptr) {
				buffer.Forget(entity);
				return;
			}
			std::optional<SnapshotBuffer::Chart> chart;
			if (const auto *transit = store.Get<engine::scene::PortalTransit>(entity))
				chart = SnapshotBuffer::Chart{transit->Frame, transit->Scale, transit->Serial};
			buffer.Record(tick, entity, transform->Frame, chart);
		}
	}

	void RecordReplicatedTick(Store &store, uint64_t tick, uint64_t publication) {
		ENGINE_PROFILE_CAT("replica.record-tick", engine::core::ProfileCategory::Network);
		auto *buffer = store.ResourceMutable<SnapshotBuffer>();
		if (buffer == nullptr || tick == 0 || buffer->Holds(tick, publication)) {
			return;
		}
		std::vector<Entity> changed;
		const bool known = ListRecordedChanges(store, changed);
		// The first list makes a resource, which may move the others.
		buffer = store.ResourceMutable<SnapshotBuffer>();
		auto *prediction = store.ResourceMutable<LocalPlayerPrediction>();
		if (prediction != nullptr && prediction->Active) {
			prediction->Watched = true;
			if (!known || ChangedNearPrediction(store, *buffer, *prediction, changed))
				prediction->Disturbed = true;
		}
		buffer->RecordTick(tick, publication);

		// Past a half of them, a walk over every body costs less than looking them up.
		if (known && buffer->KeepsStanding() && changed.size() * 2 < store.CountMatching<Transform>()) {
			ENGINE_PROFILE_CAT("record changed poses", engine::core::ProfileCategory::Network);
			// arch-waiver delta-name: the list holds only bodies whose pose changed
			ENGINE_DELTA_ROWS("client.replica.poses.changed", changed.size(), changed.size());
			for (const Entity entity : changed)
				RecordPose(store, *buffer, tick, entity);
		} else {
			ENGINE_PROFILE_CAT("record poses", engine::core::ProfileCategory::Network);
			ENGINE_DELTA("client.replica.poses.record");
			using engine::scene::PortalTransit;
			store.Query<const Transform>().Without<PortalTransit>().Each(
				[buffer, tick](Entity entity, const Transform &transform) {
					buffer->Record(tick, entity, transform.Frame);
				}
			);
			store.Each<const Transform, const PortalTransit>(
				[buffer, tick](Entity entity, const Transform &transform, const PortalTransit &transit) {
					buffer->Record(
						tick,
						entity,
						transform.Frame,
						SnapshotBuffer::Chart{transit.Frame, transit.Scale, transit.Serial}
					);
				}
			);
			buffer->KeepStanding();
		}

		// The rows now hold one complete received tick. Index them once here,
		// rather than rebuilding moving colliders at the presentation frame rate,
		// so the local poppercam and the predicted character meet the same
		// geometry the replica draws. Meshes made at run time, terrain among
		// them, have their shapes built first.
		engine::physics::SyncMeshCollision(store);
		engine::physics::SyncQueryIndex(store);
		if (prediction = store.ResourceMutable<LocalPlayerPrediction>(); prediction != nullptr) {
			const auto *shapes = engine::scene::CollisionShapesOf(store);
			const uint64_t edition = shapes != nullptr ? shapes->Edition() : 0;
			if (edition != std::exchange(prediction->ShapesEdition, edition)) prediction->Disturbed = true;
		}
	}

	void ForgetReplicatedRows(Store &store, std::span<const Entity> forgotten) {
		auto *buffer = store.ResourceMutable<SnapshotBuffer>();
		std::vector<Entity> local;
		for (const Entity entity : forgotten) {
			if (!Store::IsPredicted(entity) && store.Alive(entity)) {
				if (buffer != nullptr) {
					buffer->Forget(entity);
				}
				// This client's own rows under it (the tracks a predicting
				// client loaded on its character's animator) go with it.
				local.clear();
				store.EachChild(entity, [&](Entity child) {
					if (Store::IsPredicted(child)) local.push_back(child);
				});
				for (const Entity child : local)
					store.DestroyInstance(child);
				store.Destroy(entity);
			}
		}
	}

	void ReconcileLocalPlayerPrediction(
		Store &store, uint64_t tick, std::span<const engine::replication::Input> unconfirmed
	) {
		engine::scene::SettleLocalEdits(store, unconfirmed.empty() ? 0 : unconfirmed.front().Tick);
		if (tick == 0) {
			return;
		}

		if (!store.HasResource<LocalPlayerPrediction>()) {
			store.SetResource(LocalPlayerPrediction{});
		}
		LocalPlayerPrediction &prediction = *store.ResourceMutable<LocalPlayerPrediction>();
		const auto *local = store.Resource<engine::scene::LocalPlayer>();
		if (local == nullptr) {
			ForgetPrediction(prediction);
			return;
		}

		const Entity character = engine::scene::CharacterOf(store, local->Instance);
		const auto *rig = store.Get<engine::scene::Character>(character);
		if (rig == nullptr) {
			ForgetPrediction(prediction);
			return;
		}
		if (const auto *held = store.Resource<engine::scene::CameraCharacterHold>();
			held && held->Active && local->Instance == held->Player && rig->Root == held->Root)
			return;
		const auto *frame = store.Get<Transform>(rig->Root);
		const auto *humanoid = store.Get<engine::scene::Humanoid>(rig->Humanoid);
		if (frame == nullptr || humanoid == nullptr) {
			ForgetPrediction(prediction);
			return;
		}
		if (Carried(store, *rig)) {
			if (prediction.Active)
				if (auto *buffer = store.ResourceMutable<SnapshotBuffer>())
					buffer->Predict(engine::ecs::NULL_ENTITY);
			ForgetPrediction(prediction);
			return;
		}

		if (prediction.Active && prediction.AuthorityTick >= tick && prediction.Player == local->Instance &&
			prediction.Root == rig->Root) {
			return;
		}

		const bool replays = unconfirmed.size() <= engine::script::PREDICTION_REPLAY_WINDOW;
		const std::vector<PendingStep> pending =
			replays ? StepsOf(unconfirmed, store.Time().Delta) : std::vector<PendingStep>{};
		if (prediction.Active && prediction.Player == local->Instance && prediction.Root == rig->Root &&
			ConfirmsPrediction(store, prediction, *rig, *humanoid, pending, tick)) {
			prediction.AuthorityTick = tick;
			prediction.Humanoid.Health = humanoid->Health;
			prediction.Humanoid.MaxHealth = humanoid->MaxHealth;
			prediction.Trail.erase(
				prediction.Trail.begin(), prediction.Trail.end() - static_cast<ptrdiff_t>(pending.size())
			);
			prediction.Watched = prediction.Disturbed = false;
			prediction.Totals.Reconciles++;
			prediction.Confirmed++;
			return;
		}

		prediction.Trail.clear();
		const auto previousPrediction = prediction;
		const double presentationOffset =
			prediction.Active && prediction.Player == local->Instance && prediction.Root == rig->Root
				? prediction.PresentationOffsetSeconds
				: 0;
		ForgetPrediction(prediction);
		prediction.PresentationOffsetSeconds = presentationOffset;
		if (previousPrediction.Player == local->Instance && previousPrediction.Root == rig->Root)
			prediction.Held = previousPrediction.Held;
		prediction.Player = local->Instance;
		prediction.Root = rig->Root;
		prediction.Frame = frame->Frame;
		prediction.Humanoid = *humanoid;
		if (const auto *state = store.Get<engine::scene::CharacterState>(rig->Humanoid))
			prediction.State = *state;
		prediction.AuthorityTick = prediction.WaterTick = tick;
		prediction.Active = true;
		if (const auto *motion = store.Get<engine::scene::Motion>(rig->Root); motion != nullptr) {
			prediction.Linear = motion->Linear;
			prediction.Angular = motion->Angular;
		}
		prediction.Resting = RestingThere(store, *rig);
		SeedPredictedThroat(store, prediction);

		if (auto *buffer = store.ResourceMutable<SnapshotBuffer>(); buffer != nullptr) {
			buffer->Predict(prediction.Root);
		}

		// Past the replay window the client takes the authority's pose rather
		// than replaying a long run of inputs in one frame.
		if (!replays) {
			RetainPositionCorrection(previousPrediction, prediction);
			return;
		}
		for (const PendingStep &step : pending) {
			NoteStep(store, prediction, step.Move, step.Seconds);
			AdvanceLocalPlayerPrediction(prediction, step.Move, step.Seconds, &store);
		}
		KeepAgreeingThroat(store, previousPrediction, prediction);
		KeepAgreeingPosition(previousPrediction, prediction);
		RetainPositionCorrection(previousPrediction, prediction);
	}

	bool SeedPortalAdoptionPrediction(
		Store &store,
		Entity player,
		uint64_t appliedTick,
		std::span<const engine::replication::Input> unconfirmed,
		uint64_t destinationIncarnation
	) {
		if (!store.AdoptOnly() || appliedTick == 0 || destinationIncarnation == 0 ||
			player == engine::ecs::NULL_ENTITY)
			return false;
		const auto *local = store.Resource<engine::scene::LocalPlayer>();
		if (!local || local->Instance != player) return false;
		const auto *rig = store.Get<engine::scene::Character>(engine::scene::CharacterOf(store, player));
		if (!rig || !store.Has<Transform>(rig->Root) || !store.Has<engine::scene::Humanoid>(rig->Humanoid))
			return false;
		ReconcileLocalPlayerPrediction(store, appliedTick, unconfirmed);
		const auto *prediction = store.Resource<LocalPlayerPrediction>();
		if (!prediction || !prediction->Active || prediction->Player != player ||
			prediction->Root != rig->Root || prediction->AuthorityTick < appliedTick)
			return false;
		// The snapshot establishes the body pose but cannot acknowledge inputs. The
		// accepted claim supplies the destination incarnation for later PlayerMotion.
		store.SetResource(
			NativePlayerPrediction{
				.Incarnation = destinationIncarnation,
				.AppliedPoseTick = 0,
				.AppliedInputTick = 0,
				.Sample = {},
				.Clock = {}
			}
		);
		return true;
	}

	std::optional<CFrame> PresentedPlayerPrediction(const Store &store) {
		const auto *prediction = store.Resource<LocalPlayerPrediction>();
		if (!prediction || !prediction->Active) return {};
		return PredictionPresentationFrame(store, *prediction);
	}

	namespace {
		// Keeps this client's own tracks on its character moving while a seat or a
		// ragdoll carries it: they are drawn in place of the authority's.
		void AnimateHeldLocalPlayer(Store &store, float delta) {
			const auto *local = store.Resource<engine::scene::LocalPlayer>();
			if (local == nullptr) return;
			const auto *rig =
				store.Get<engine::scene::Character>(engine::scene::CharacterOf(store, local->Instance));
			if (rig == nullptr || !Carried(store, *rig)) return;
			const auto *frame = store.Get<Transform>(rig->Root);
			const auto *humanoid = store.Get<engine::scene::Humanoid>(rig->Humanoid);
			const auto *state = store.Get<engine::scene::CharacterState>(rig->Humanoid);
			if (frame == nullptr || humanoid == nullptr || state == nullptr) return;
			const engine::script::PredictedCharacter carried{frame->Frame, {}, {}, *humanoid, *state};
			(void)engine::script::AnimatePredictedCharacter(store, rig->Humanoid, carried, delta);
		}
	}

	void StandPredictionAt(Store &store, uint64_t tick) {
		if (auto *prediction = store.ResourceMutable<LocalPlayerPrediction>())
			prediction->StandsForTick = tick;
	}

	void
	PredictLocalPlayerMove(Store &store, const engine::game::MoveInput &move, float delta, uint64_t ticks) {
		ticks = std::clamp<uint64_t>(ticks, 1, MAXIMUM_HELD_TICKS);
		const float elapsed = delta * static_cast<float>(ticks);
		auto *prediction = store.ResourceMutable<LocalPlayerPrediction>();
		if (prediction == nullptr || !prediction->Active) {
			AnimateHeldLocalPlayer(store, elapsed);
			return;
		}
		engine::game::MoveInput held = prediction->Held;
		held.Jump = false;
		prediction->Held = move;
		for (uint64_t tick = 1; tick < ticks; ++tick) {
			NoteStep(store, *prediction, held, delta);
			(void)AdvanceLocalPlayerPrediction(*prediction, held, delta, &store);
		}
		NoteStep(store, *prediction, move, delta);
		if (!AdvanceLocalPlayerPrediction(*prediction, move, delta, &store)) return;
		// `Animate` once, on the newest predicted state: replays never animate,
		// so a correction reaches the tracks as this state's crossfade.
		const auto *rig =
			store.Get<engine::scene::Character>(engine::scene::CharacterOf(store, prediction->Player));
		if (rig == nullptr || rig->Root != prediction->Root) return;
		const engine::script::PredictedCharacter newest{
			prediction->Frame,
			prediction->Linear,
			prediction->Angular,
			prediction->Humanoid,
			prediction->State
		};
		(void)engine::script::AnimatePredictedCharacter(store, rig->Humanoid, newest, elapsed);
	}
	bool BeginPortalInputHistory(
		Store &store,
		const engine::game::PortalResume &claim,
		const engine::scene::PortalTransform &through,
		uint64_t submittedTick
	) {
		const auto finite = [](const engine::core::Vector3 &v) {
			return std::isfinite(v.X) && std::isfinite(v.Y) && std::isfinite(v.Z);
		};
		const auto q = through.Frame.Rotation();
		if (claim.Transfer.SourceIncarnation == 0 || claim.Transfer.Sequence == 0 ||
			claim.DestinationIncarnation == 0 || claim.Destination.empty() || !std::isfinite(through.Scale) ||
			through.Scale <= 0 || !finite(through.Origin) || !finite(through.Frame.Position) ||
			!std::isfinite(glm::dot(q, q)) || std::abs(glm::dot(q, q) - 1) > .001f)
			return false;
		if (const auto *history = store.Resource<PortalInputHistory>(); history && history->Claim == claim)
			return true;
		ENGINE_PROFILE_CAT("portal input history begin", engine::core::ProfileCategory::Portals);
		PortalInputHistory history;
		history.Claim = claim;
		history.Through = through;
		history.CoveredThrough = submittedTick;
		history.LastRecordedTick = submittedTick;
		store.SetResource(history);
		return true;
	}

	std::optional<PortalPredictionContinuation>
	CapturePortalPrediction(const Store &store, const engine::game::PortalResume &claim, float alpha) {
		if (!std::isfinite(alpha) || alpha < 0 || alpha > 1) return {};
		const auto *local = store.Resource<engine::scene::LocalPlayer>();
		const auto *history = store.Resource<PortalInputHistory>();
		const auto *prediction = store.Resource<LocalPlayerPrediction>();
		const auto *held = store.Resource<engine::scene::CameraCharacterHold>();
		if (!local || !history || history->Claim != claim || history->AppliedDestinationTick == 0 ||
			!prediction || !prediction->Active || !held || !held->Active ||
			prediction->Player != held->Player || prediction->Root != held->Root ||
			local->Instance != held->Player)
			return {};
		PortalPredictionContinuation continuation;
		continuation.CoveredThrough = history->CoveredThrough;
		continuation.Clock = history->Clock;
		continuation.PositionCorrection = history->Through.Carry(prediction->PositionCorrection);
		continuation.CorrectionSeconds = prediction->CorrectionSeconds;
		continuation.PresentationSeconds =
			prediction->PresentationOffsetSeconds + static_cast<double>(alpha) * store.Time().Delta;
		continuation.Inputs.reserve(history->Count);
		for (size_t offset = 0; offset < history->Count; ++offset) {
			const auto &input = history->Inputs[(history->Begin + offset) % PortalInputHistory::CAPACITY];
			auto move = input.Move;
			move.Direction = history->Through.Rotate(move.Direction);
			move.StepSeconds = input.Delta;
			continuation.Inputs.push_back({input.Tick, engine::game::EncodeMoveInput(move)});
		}
		auto &motion = continuation.Motion;
		motion.DestinationIncarnation = claim.DestinationIncarnation;
		motion.DestinationTick = history->AppliedDestinationTick;
		motion.InputTick = history->LastRecordedTick;
		motion.Frame = history->Through.Place(prediction->Frame).Orthonormalize();
		motion.Linear = history->Through.Carry(prediction->Linear);
		motion.Angular = history->Through.Rotate(prediction->Angular);
		motion.WalkSpeed = history->Through.Length(prediction->Humanoid.WalkSpeed);
		motion.JumpSpeed = history->Through.Length(prediction->Humanoid.JumpSpeed);
		motion.Grounded = prediction->Humanoid.Grounded;
		continuation.MoveDirection = history->Through.Rotate(prediction->Humanoid.MoveDirection);
		if (!engine::script::ValidPortalTransferMotion(motion) ||
			!std::isfinite(continuation.MoveDirection.Magnitude()))
			return {};
		return continuation;
	}

	bool AdoptPortalPrediction(
		Store &store, Entity player, const PortalPredictionContinuation &continuation, float alpha
	) {
		if (!std::isfinite(alpha) || alpha < 0 || alpha > 1 ||
			!std::isfinite(continuation.PositionCorrection.Magnitude()) ||
			!std::isfinite(continuation.CorrectionSeconds) || continuation.CorrectionSeconds < 0 ||
			continuation.CorrectionSeconds > MAX_POSITION_CORRECTION_SECONDS ||
			!std::isfinite(continuation.PresentationSeconds) ||
			!std::isfinite(continuation.Clock.SimulationSeconds) ||
			continuation.Clock.SimulationSeconds < 0 || !std::isfinite(continuation.Clock.InputLeadSeconds) ||
			continuation.Clock.InputTick > continuation.CoveredThrough)
			return false;
		const auto *local = store.Resource<engine::scene::LocalPlayer>();
		const auto *rig = store.Get<engine::scene::Character>(engine::scene::CharacterOf(store, player));
		if (!store.AdoptOnly() || !local || local->Instance != player || !rig ||
			!store.Has<Transform>(rig->Root) ||
			!engine::script::ValidPortalTransferMotion(continuation.Motion) ||
			!std::isfinite(continuation.MoveDirection.Magnitude()))
			return false;
		const auto *humanoid = store.Get<engine::scene::Humanoid>(rig->Humanoid);
		if (!humanoid) return false;
		ENGINE_PROFILE_CAT("portal prediction adopt", engine::core::ProfileCategory::Portals);
		LocalPlayerPrediction prediction;
		prediction.Player = player;
		prediction.Root = rig->Root;
		prediction.Frame = continuation.Motion.Frame;
		prediction.PositionCorrection = continuation.PositionCorrection;
		prediction.CorrectionSeconds = continuation.CorrectionSeconds;
		prediction.PresentationOffsetSeconds =
			continuation.PresentationSeconds - static_cast<double>(alpha) * store.Time().Delta;
		prediction.Linear = continuation.Motion.Linear;
		prediction.Angular = continuation.Motion.Angular;
		prediction.AuthorityTick = continuation.Motion.DestinationTick;
		prediction.WaterTick = 0;
		prediction.Humanoid = *humanoid;
		prediction.Humanoid.MoveDirection = continuation.MoveDirection;
		prediction.Humanoid.WalkSpeed = continuation.Motion.WalkSpeed;
		prediction.Humanoid.JumpSpeed = continuation.Motion.JumpSpeed;
		prediction.Humanoid.Grounded = continuation.Motion.Grounded;
		prediction.Active = true;
		store.SetResource(prediction);
		if (auto *buffer = store.ResourceMutable<SnapshotBuffer>()) buffer->Predict(prediction.Root);
		store.SetResource(
			NativePlayerPrediction{
				.Incarnation = continuation.Motion.DestinationIncarnation,
				.AppliedPoseTick = 0,
				.AppliedInputTick = 0,
				.Sample = std::nullopt,
				.Clock = continuation.Clock
			}
		);
		return true;
	}

	bool
	AcceptNativePlayerMotion(Store &store, const engine::game::PlayerMotion &sample, uint64_t submittedTick) {
		auto *native = store.ResourceMutable<NativePlayerPrediction>();
		const auto *local = store.Resource<engine::scene::LocalPlayer>();
		static size_t diagnosticCount = 0;
		const auto trace = [&](std::string_view status) {
			if (native == nullptr || !engine::world::Traced(engine::world::PortalTrace::NativeMotion) ||
				diagnosticCount++ >= 64)
				return;
			ENGINE_WARN(
				"native motion {} input={} submitted={} destination_tick={} incarnation={}",
				status,
				sample.Motion.InputTick,
				submittedTick,
				sample.Motion.DestinationTick,
				sample.Motion.DestinationIncarnation
			);
		};
		const auto refused = [](std::string_view reason) {
			engine::core::Metrics::Count(
				std::string("client.native-motion.refused.") + std::string(reason), 1
			);
			return false;
		};
		if (!native) return refused("missing-prediction");
		if (!local || local->Instance != sample.Player) {
			trace("player");
			return refused("player");
		}
		if (sample.Root == engine::ecs::NULL_ENTITY || sample.Root == sample.Player) return refused("root");
		if (sample.Motion.DestinationIncarnation != native->Incarnation) {
			trace("incarnation");
			return refused("incarnation");
		}
		if (sample.Motion.InputTick == 0) return refused("zero-input");
		if (sample.Motion.InputTick > submittedTick) {
			trace("future-input");
			return refused("future-input");
		}
		if (!engine::script::ValidPortalTransferMotion(sample.Motion)) return refused("invalid");
		if (native->Sample && (sample.Motion.DestinationTick <= native->Sample->Motion.DestinationTick ||
							   sample.Motion.InputTick < native->Sample->Motion.InputTick))
			return trace("stale"), refused("stale");
		native->Sample = sample;
		trace("accepted");
		engine::core::Metrics::Count("client.native-motion.accepted", 1);
		return true;
	}

	std::optional<uint64_t> ReconcileNativePlayerPrediction(
		Store &store, std::span<const engine::replication::Input> inputs, uint64_t coveredThrough
	) {
		engine::scene::SettleLocalEdits(store, inputs.empty() ? 0 : inputs.front().Tick);
		auto *native = store.ResourceMutable<NativePlayerPrediction>();
		const auto refused = [](std::string_view reason) {
			engine::core::Metrics::Count(
				std::string("client.native-reconcile.refused.") + std::string(reason), 1
			);
			return std::optional<uint64_t>{};
		};
		if (!native || !native->Sample) return refused("missing-sample");
		const auto &sample = *native->Sample;
		static size_t diagnosticCount = 0;
		const auto trace = [&](std::string_view status) {
			if (!engine::world::Traced(engine::world::PortalTrace::NativeMotion) || diagnosticCount++ >= 64)
				return;
			ENGINE_WARN(
				"native reconcile {} input={} covered={} destination_tick={} applied_pose={}",
				status,
				sample.Motion.InputTick,
				coveredThrough,
				sample.Motion.DestinationTick,
				native->AppliedPoseTick
			);
		};
		const auto *local = store.Resource<engine::scene::LocalPlayer>();
		const auto *rig =
			store.Get<engine::scene::Character>(engine::scene::CharacterOf(store, sample.Player));
		if (!local || local->Instance != sample.Player || !rig || rig->Root != sample.Root ||
			!store.Has<Transform>(sample.Root))
			return refused("identity");
		if (sample.Motion.InputTick < coveredThrough) return trace("covered-input"), refused("covered-input");
		if (sample.Motion.DestinationTick <= native->AppliedPoseTick)
			return trace("stale-pose"), refused("stale-pose");
		const auto *humanoid = store.Get<engine::scene::Humanoid>(rig->Humanoid);
		if (!humanoid) return refused("missing-humanoid");
		if (const auto *current = store.Resource<LocalPlayerPrediction>();
			current && current->Active && current->Player == sample.Player && current->Root == sample.Root &&
			current->AuthorityTick > sample.Motion.DestinationTick)
			return refused("newer-authority");
		ENGINE_PROFILE("native player prediction replay");
		LocalPlayerPrediction prediction;
		if (const auto *current = store.Resource<LocalPlayerPrediction>();
			current && current->Active && current->Player == sample.Player && current->Root == sample.Root) {
			prediction.PresentationOffsetSeconds = current->PresentationOffsetSeconds;
			prediction.Held = current->Held;
		}
		prediction.Player = sample.Player;
		prediction.Root = sample.Root;
		prediction.Frame = sample.Motion.Frame;
		prediction.Linear = sample.Motion.Linear;
		prediction.Angular = sample.Motion.Angular;
		prediction.Humanoid = *humanoid;
		prediction.Humanoid.WalkSpeed = sample.Motion.WalkSpeed;
		prediction.Humanoid.JumpSpeed = sample.Motion.JumpSpeed;
		prediction.Humanoid.Grounded = sample.Motion.Grounded;
		if (const auto *state = store.Get<engine::scene::CharacterState>(rig->Humanoid))
			prediction.State = *state;
		prediction.AuthorityTick = sample.Motion.DestinationTick;
		prediction.WaterTick = 0;
		prediction.Resting = RestingThere(store, *rig);
		prediction.Active = true;
		SeedPredictedThroat(store, prediction);
		double acknowledgedSeconds = 0;
		uint64_t acknowledgedThrough = native->Clock.InputTick;
		for (const auto &input : inputs) {
			if (input.Tick <= native->Clock.InputTick || input.Tick > sample.Motion.InputTick) continue;
			engine::game::MoveInput move;
			if (!engine::game::DecodeMoveInput(input.Bytes, move)) continue;
			acknowledgedSeconds += move.StepSeconds > 0 ? move.StepSeconds : store.Time().Delta;
			acknowledgedThrough = input.Tick;
		}
		auto clock = ReplayClock(native->Clock, sample.Motion, acknowledgedSeconds, acknowledgedThrough);
		if (!clock) return refused("clock");
		BeginTimedReplay(prediction, clock->InputLeadSeconds);
		TimedReplay replay{std::max(0.0, -clock->InputLeadSeconds), std::nullopt};
		for (const auto &input : inputs) {
			if (input.Tick <= sample.Motion.InputTick) continue;
			engine::game::MoveInput move;
			if (!engine::game::DecodeMoveInput(input.Bytes, move)) continue;
			if (move.StepSeconds > std::numeric_limits<float>::max()) return refused("duration");
			const float delta =
				move.StepSeconds > 0 ? static_cast<float>(move.StepSeconds) : store.Time().Delta;
			ReplayTimedInput(prediction, move, delta, replay, &store);
		}
		FinishTimedReplay(prediction, replay, &store);
		// A slow client can remain behind authority indefinitely. Rebase the
		// uncovered time onto this completed pose after preserving pending controls.
		clock->InputLeadSeconds += replay.Skip;
		auto validated = sample.Motion;
		validated.Frame = prediction.Frame;
		validated.Linear = prediction.Linear;
		if (!engine::script::ValidPortalTransferMotion(validated)) return refused("invalid-replay");
		if (const auto *previous = store.Resource<LocalPlayerPrediction>()) {
			KeepAgreeingThroat(store, *previous, prediction);
			RetainPositionCorrection(*previous, prediction);
		}
		// A carried character's input is acknowledged and its pose is not predicted.
		if (Carried(store, *rig)) prediction.Active = false;
		store.SetResource(prediction);
		if (auto *buffer = store.ResourceMutable<SnapshotBuffer>())
			buffer->Predict(prediction.Active ? prediction.Root : engine::ecs::NULL_ENTITY);
		native->AppliedPoseTick = sample.Motion.DestinationTick;
		native->AppliedInputTick = sample.Motion.InputTick;
		native->Clock = *clock;
		trace("applied");
		engine::core::Metrics::Count("client.native-reconcile.applied", 1);
		return sample.Motion.InputTick;
	}

	bool RecordPortalPredictionInput(
		Store &store, uint64_t tick, const engine::game::MoveInput &move, float delta
	) {
		auto *history = store.ResourceMutable<PortalInputHistory>();
		if (!history || history->Claim.Destination.empty() || tick <= history->LastRecordedTick ||
			!std::isfinite(delta) || delta < 0 || !std::isfinite(move.Direction.Magnitude()) ||
			move.Direction.Magnitude() > 1.001f)
			return false;
		if (history->Count == PortalInputHistory::CAPACITY) {
			history->CoveredThrough = history->Inputs[history->Begin].Tick;
			history->Begin = (history->Begin + 1) % PortalInputHistory::CAPACITY;
			--history->Count;
			++history->DiscardedInputs;
		}
		const auto at = (history->Begin + history->Count) % PortalInputHistory::CAPACITY;
		history->Inputs[at] = {tick, move, delta};
		++history->Count;
		history->LastRecordedTick = tick;
		engine::core::Metrics::Count("client.portal.input.copied.bytes", sizeof(PortalPredictionInput));
		return true;
	}

	bool ReconcilePortalInputHistory(
		Store &store,
		const engine::game::PortalResume &claim,
		const engine::script::PortalTransferMotion &motion
	) {
		auto *history = store.ResourceMutable<PortalInputHistory>();
		auto *prediction = store.ResourceMutable<LocalPlayerPrediction>();
		const auto *held = store.Resource<engine::scene::CameraCharacterHold>();
		if (!history || history->Claim != claim || !prediction || !prediction->Active || !held ||
			!held->Active || prediction->Root != held->Root || prediction->Player != held->Player ||
			!engine::script::ValidPortalTransferMotion(motion) ||
			motion.DestinationIncarnation != claim.DestinationIncarnation ||
			motion.DestinationTick <= history->AppliedDestinationTick ||
			motion.InputTick < history->CoveredThrough || motion.InputTick > history->LastRecordedTick)
			return false;
		ENGINE_PROFILE_CAT("portal input replay", engine::core::ProfileCategory::Portals);
		// These steps are not walked in this world, and prove nothing later.
		prediction->Trail.clear();
		auto replayed = *prediction;
		replayed.Frame = motion.Frame;
		replayed.AuthorityTick = motion.DestinationTick;
		replayed.WaterTick = 0;
		replayed.Linear = motion.Linear;
		replayed.Angular = motion.Angular;
		// With no remaining inputs, the held direction still needs the same
		// coordinate round trip as the state that replay would otherwise replace.
		replayed.Humanoid.MoveDirection = history->Through.Rotate(replayed.Humanoid.MoveDirection);
		replayed.Humanoid.WalkSpeed = motion.WalkSpeed;
		replayed.Humanoid.JumpSpeed = motion.JumpSpeed;
		replayed.Humanoid.Grounded = motion.Grounded;
		double acknowledgedSeconds = 0;
		uint64_t acknowledgedThrough = history->Clock.InputTick;
		for (size_t index = 0; index < history->Count; ++index) {
			const auto &entry = history->Inputs[(history->Begin + index) % PortalInputHistory::CAPACITY];
			if (entry.Tick <= history->Clock.InputTick || entry.Tick > motion.InputTick) continue;
			acknowledgedSeconds += entry.Delta;
			acknowledgedThrough = entry.Tick;
		}
		auto clock = ReplayClock(history->Clock, motion, acknowledgedSeconds, acknowledgedThrough);
		if (!clock) return false;
		BeginTimedReplay(replayed, clock->InputLeadSeconds);
		TimedReplay replay{std::max(0.0, -clock->InputLeadSeconds), std::nullopt};
		for (size_t index = 0; index < history->Count; ++index) {
			const auto &entry = history->Inputs[(history->Begin + index) % PortalInputHistory::CAPACITY];
			if (entry.Tick <= motion.InputTick) continue;
			auto move = entry.Move;
			move.Direction = history->Through.Rotate(move.Direction);
			ReplayTimedInput(replayed, move, entry.Delta, replay);
		}
		FinishTimedReplay(replayed, replay);
		// A slow client can remain behind authority indefinitely. Rebase the
		// uncovered time onto this completed pose after preserving pending controls.
		clock->InputLeadSeconds += replay.Skip;
		const engine::scene::PortalTransform reverse{
			history->Through.Frame.Inverse(),
			history->Through.Point(history->Through.Origin),
			1 / history->Through.Scale
		};
		replayed.Frame = reverse.Place(replayed.Frame).Orthonormalize();
		replayed.Linear = reverse.Carry(replayed.Linear);
		replayed.Angular = reverse.Rotate(replayed.Angular);
		replayed.Humanoid.MoveDirection = reverse.Rotate(replayed.Humanoid.MoveDirection);
		replayed.Humanoid.WalkSpeed = reverse.Length(replayed.Humanoid.WalkSpeed);
		replayed.Humanoid.JumpSpeed = reverse.Length(replayed.Humanoid.JumpSpeed);
		auto validation = motion;
		validation.Frame = replayed.Frame;
		validation.Linear = replayed.Linear;
		validation.Angular = replayed.Angular;
		validation.WalkSpeed = replayed.Humanoid.WalkSpeed;
		validation.JumpSpeed = replayed.Humanoid.JumpSpeed;
		if (!engine::script::ValidPortalTransferMotion(validation)) return false;
		RetainPositionCorrection(*prediction, replayed);
		*prediction = replayed;
		while (history->Count && history->Inputs[history->Begin].Tick <= motion.InputTick) {
			history->Begin = (history->Begin + 1) % PortalInputHistory::CAPACITY;
			--history->Count;
		}
		history->CoveredThrough = motion.InputTick;
		history->AppliedInputTick = motion.InputTick;
		history->AppliedDestinationTick = motion.DestinationTick;
		history->Clock = *clock;
		return true;
	}

}
