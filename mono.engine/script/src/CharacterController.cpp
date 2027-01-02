// See `CharacterController.hpp`.

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/MoveCharacter.hpp>
#include <engine/physics/PlatformStand.hpp>
#include <engine/scene/AuthoredAffordance.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/CharacterHold.hpp>
#include <engine/scene/characters/CharacterState.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Fidelity.hpp>
#include <engine/scene/characters/Intent.hpp>
#include <engine/scene/characters/RootMotion.hpp>
#include <engine/scene/characters/Upright.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/environment/GravityController.hpp>
#include <engine/scene/portals/WormholeRider.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/script/CharacterController.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/water/WaterField.hpp>
#include <engine/water/WaterStep.hpp>
#include <engine/world/Postbox.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace engine::script {

	namespace {
		using core::CFrame;
		using core::Vector3;

		// Directions shorter than this name no direction.
		constexpr float DIRECTION_EPSILON = 1e-4f;

		const core::Name &ClimbingState() {
			static const core::Name name("Climbing");
			return name;
		}

		// The heading `direction` points along, as a yaw about +Y where zero
		// looks down -Z.
		float YawOf(const Vector3 &direction) {
			return std::atan2(-direction.X, -direction.Z);
		}

		// `frame` as a module sees it on a body that stands along `upright`.
		CFrame AsLevel(const CFrame &frame, const CFrame &upright) {
			return CFrame(frame.Position) * (upright.Inverse() * frame.RotationOnly());
		}

		// `frame` turned to face `facing` about +Y, position kept.
		CFrame Facing(const CFrame &frame, const Vector3 &facing) {
			return CFrame(frame.Position) * CFrame::FromAxisAngle(Vector3{0.0f, 1.0f, 0.0f}, YawOf(facing));
		}

		// What `ctx` shows for one character: rows read, nothing written.
		bool Build(ecs::Store &store, ecs::Entity humanoid, ecs::Entity root, CharacterStepFrame &frame) {
			const scene::Humanoid *tuning = store.Get<scene::Humanoid>(humanoid);
			const scene::Transform *placed = store.Get<scene::Transform>(root);
			const scene::Collider *collider = store.Get<scene::Collider>(root);
			if (tuning == nullptr || placed == nullptr || collider == nullptr) return false;
			frame.World = &store;
			frame.Humanoid = humanoid;
			frame.Root = root;
			frame.Model = store.ParentOf(humanoid);
			frame.Collider = collider;
			frame.Frame = placed->Frame;
			if (const scene::Motion *motion = store.Get<scene::Motion>(root)) frame.Velocity = motion->Linear;
			frame.Tuning = *tuning;
			frame.Grounded = tuning->Grounded;
			frame.GroundNormal = tuning->GroundNormal;
			frame.GroundEntity = tuning->Grounded ? tuning->GroundEntity : ecs::NULL_ENTITY;
			frame.Intent = scene::CommandOf(store, humanoid);
			if (const scene::CharacterState *state = store.Get<scene::CharacterState>(humanoid))
				frame.State = *state;
			if (const scene::RootMotionDrives *drives = store.Resource<scene::RootMotionDrives>()) {
				if (const auto drive = drives->Bodies.find(root); drive != drives->Bodies.end()) {
					frame.RootMotion = drive->second.Linear;
					frame.RootMotionYaw = drive->second.YawRadiansPerSecond;
				}
			}
			return true;
		}

		// Takes what pulls the character where it is, and turns it on towards standing
		// that way. The way it stands is what the whole step counts as up.
		void Stand(ecs::Store &store, const scene::WorldGravity &world, CharacterStepFrame &frame) {
			const scene::Weight weight = scene::WeightOf(store, world, frame.Root, frame.Frame.Position);
			frame.OwnUp = scene::HasOwnUp(store, world, frame.Root);
			// A world that says nothing of gravity still pulls its characters.
			if (frame.OwnUp || store.HasResource<scene::Gravity>()) frame.Gravity = weight.Pull;
			if (!frame.OwnUp) return;
			// One that was never stepped has just been put there, and stands at once.
			const float most =
				store.Has<scene::CharacterRoot>(frame.Root)
					? scene::UprightingStep(scene::TiltFrom(frame.Frame, weight.Up), frame.DeltaTime)
					: std::numeric_limits<float>::infinity();
			frame.Frame = scene::Uprighted(frame.Frame, weight.Up, most);
			frame.Up = frame.Frame.UpVector();
			frame.Upright = scene::UprightOf(frame.Up);
			// Nothing under it is written as +Y by whoever let it go.
			if (!frame.Grounded && frame.GroundNormal == Vector3::YAxis) frame.GroundNormal = frame.Up;
		}

		// Metres round a character that water is looked for in, past its own size: enough to climb
		// out of a pool without losing it.
		constexpr float WATER_MARGIN = 1.5f;
		// The least cosine between the way a character stands and the way the water lies for it to
		// swim. One that walks a wall is in no water that lies level.
		constexpr float WATER_UPRIGHT = 0.7f;

		// Tells `frame` of the water at the character. One that is nowhere near any costs a box test.
		//
		// @param last    What `water::PreparedWater` gave.
		// @param seconds The clock of the waves, or less than zero for this tick's own water.
		void Wade(
			ecs::Store &store,
			const water::WaterField *&last,
			CharacterStepFrame &frame,
			double seconds = -1.0
		) {
			if (last == nullptr || !frame.Tuning.CanSwim) return;
			const float half = frame.HalfHeight(), reach = half + WATER_MARGIN;
			const Vector3 &middle = frame.Frame.Position;
			if (!last->Reaches(core::AABB::FromCentre(middle, {reach, reach, reach}))) return;
			std::optional<water::WaterField> then;
			if (seconds >= 0.0) then = water::CompileWater(store, seconds, scene::TerrainWait::Never);
			if (!then) last = &water::TickWater(store);
			const water::WaterField &field = then ? *then : *last;
			// Where the surface is when it floats, since water moves less the deeper it is.
			const float over = half * SWIM_FLOAT_LINE;
			const auto sample = field.Over(middle + frame.Up * over);
			if (!sample || sample->Up.Dot(frame.Up) < WATER_UPRIGHT) return;
			frame.Water =
				CharacterWater{sample->Height + over, sample->Depth, sample->Velocity, sample->Normal};
		}

		// `ExternalVelocity` after `seconds` of decay. A body in the air has
		// it in its velocity already, from the move that left the ground.
		Vector3 Decayed(const scene::Humanoid &humanoid, float seconds) {
			if (!humanoid.Grounded) return {};
			const Vector3 &velocity = humanoid.ExternalVelocity;
			if (!(seconds > 0.0f)) return velocity;
			const Vector3 kept = velocity * std::pow(EXTERNAL_VELOCITY_DECAY, seconds);
			return kept.Magnitude() < DIRECTION_EPSILON ? Vector3{} : kept;
		}

		// The pose `frame` ends the step at: the last move's, turned to the
		// staged facing.
		CFrame EndPose(const CharacterStepFrame &frame) {
			if (!frame.StagedFacing) return frame.Frame;
			if (!frame.OwnUp) return Facing(frame.Frame, *frame.StagedFacing);
			const CFrame turned = frame.Upright * Facing(CFrame(), *frame.StagedFacing);
			return CFrame(frame.Frame.Position) * turned;
		}

		// The yaw rate that turned `from` into `to` over `seconds`, in (-pi, pi]
		// per step.
		float YawRate(const CFrame &from, const CFrame &to, float seconds) {
			if (!(seconds > 0.0f)) return 0.0f;
			constexpr float PI = 3.14159265358979f;
			float turn = YawOf(to.LookVector()) - YawOf(from.LookVector());
			while (turn > PI)
				turn -= 2.0f * PI;
			while (turn <= -PI)
				turn += 2.0f * PI;
			return turn / seconds;
		}

		// The spin the step gave it: about its own up, and not what righted it.
		Vector3 SpinOf(const CharacterStepFrame &frame, const CFrame &from, const CFrame &to, float seconds) {
			if (!frame.OwnUp) return Vector3{0.0f, YawRate(from, to, seconds), 0.0f};
			return frame.Up * YawRate(AsLevel(from, frame.Upright), AsLevel(to, frame.Upright), seconds);
		}

		// Keeps `scene::ClimbingAffordance` on `root` matching the surface the
		// committed `Climbing` state holds, writing only on a change.
		void SetClimbing(ecs::Store &store, ecs::Entity root, ecs::Entity surface) {
			const scene::ClimbingAffordance *current = store.Get<scene::ClimbingAffordance>(root);
			const scene::AuthoredAffordance *affordance =
				surface == ecs::NULL_ENTITY ? nullptr : store.Get<scene::AuthoredAffordance>(surface);
			if (affordance == nullptr) {
				if (current != nullptr) store.Remove<scene::ClimbingAffordance>(root);
				return;
			}
			const scene::ClimbingAffordance next{surface, affordance->Id};
			if (current == nullptr || current->Surface != surface || current->Id != next.Id)
				store.Set<scene::ClimbingAffordance>(root, next);
		}

		// Whether two staged outcomes are the same bytes, for the purity check.
		bool SameOutcome(const CharacterStepFrame &a, const CharacterStepFrame &b) {
			return std::memcmp(&a.Frame, &b.Frame, sizeof(CFrame)) == 0 &&
				   std::memcmp(&a.Velocity, &b.Velocity, sizeof(Vector3)) == 0 &&
				   a.StagedState == b.StagedState &&
				   a.StagedFacing.has_value() == b.StagedFacing.has_value() &&
				   (!a.StagedFacing || std::memcmp(&*a.StagedFacing, &*b.StagedFacing, sizeof(Vector3)) == 0);
		}

		// On a replica, the local player's own copy of `module` when `module`
		// is under `StarterPlayerScripts`: the copy in its `PlayerScripts` is
		// what this client has the program for, as Roblox's `PlayerModule` is.
		// Anything else, and any module on a world that owns its rows, is used
		// as it is.
		ecs::Entity LocalCopyOf(const ecs::Store &store, ecs::Entity module) {
			const scene::LocalPlayer *local = store.Resource<scene::LocalPlayer>();
			if (!store.AdoptOnly() || local == nullptr || local->Instance == ecs::NULL_ENTITY) return module;
			std::vector<core::Name> path;
			ecs::Entity at = module;
			const core::Name templates("StarterPlayerScripts");
			while (at != ecs::NULL_ENTITY && store.InstanceNameOf(at) != templates) {
				path.push_back(store.InstanceNameOf(at));
				at = store.ParentOf(at);
			}
			if (at == ecs::NULL_ENTITY) return module;
			ecs::Entity copy = store.FindFirstChild(local->Instance, scene::PLAYER_SCRIPTS_NAME, false);
			for (auto name = path.rbegin(); name != path.rend() && copy != ecs::NULL_ENTITY; ++name)
				copy = store.FindFirstChild(copy, name->Text(), false);
			return copy != ecs::NULL_ENTITY ? copy : module;
		}

		// The commit `scene::CommitCharacterState` makes, on a predicted copy.
		void CommitPredicted(scene::CharacterState &state, core::Name next, size_t consumed, float seconds) {
			std::fill(state.Requests, state.Requests + scene::MAXIMUM_STATE_REQUESTS, core::Name{});
			state.RequestCount =
				static_cast<uint8_t>(state.RequestCount - std::min<size_t>(consumed, state.RequestCount));
			if (next.IsValid() && next != state.Name) {
				state.Previous = state.Name;
				state.Name = next;
				state.Elapsed = 0.0f;
				state.Revision++;
			} else {
				state.Elapsed += seconds;
			}
		}

		// One input of a copy that is, or becomes, platform standing: what
		// `physics::StepPlatformStands` and the solver do to the authority's.
		//
		// @return `false` when the copy is on its feet and the controller steps it.
		bool PredictPlatformStand(
			ecs::Store &store, ecs::Entity root, PredictedCharacter &character, float seconds
		) {
			static const core::Name STANDING(scene::PLATFORM_STATE);
			const bool wanted = scene::WantsPlatformStand(character.Humanoid, character.State);
			if (character.State.Name == STANDING) {
				if (!wanted) {
					if (const auto up = physics::FindPlatformStandEnd(store, root, character.Frame)) {
						character.Frame = *up;
						character.Angular = {};
						character.Resting = false;
						return false;
					}
				}
			} else if (wanted) {
				character.Velocity = scene::LoosenedVelocity(
					store, character.Humanoid, character.Frame.Position, character.Velocity
				);
				character.Resting = false;
			} else {
				return false;
			}
			if (!character.Resting)
				(void)physics::StepPlatformBody(
					store, root, character.Frame, character.Velocity, character.Angular
				);
			character.Humanoid.MoveDirection = {};
			CommitPredicted(character.State, STANDING, character.State.RequestCount, seconds);
			return true;
		}

		// Tells one that swims which way it wants to go.
		void TellStroke(CharacterAnimateFrame &frame, const Vector3 &wanted) {
			static const core::Name SWIMMING("Swimming");
			if (frame.State == SWIMMING) frame.MoveDirection = wanted;
		}

		// Turns the pose and the velocity of a character that stands its own way into how
		// its module is told them.
		void TellLevel(CharacterAnimateFrame &frame) {
			const CFrame upright = scene::UprightOf(frame.Frame->UpVector());
			frame.Frame = AsLevel(*frame.Frame, upright);
			frame.Velocity = scene::IntoUpright(upright, frame.Velocity);
			if (frame.MoveDirection) frame.MoveDirection = scene::IntoUpright(upright, *frame.MoveDirection);
		}

		size_t HandedRequests(const CharacterStepFrame &frame) {
			return frame.State.RequestCount;
		}

		// The step a character takes with no `Step` bound: level velocity
		// dropped, gravity kept, no state change.
		void Fall(CharacterStepFrame &frame) {
			// Far from everybody, one that swims stays where it is instead of sinking.
			static const core::Name SWIMMING("Swimming");
			if (frame.State.Name == SWIMMING) {
				frame.Velocity = {};
				return;
			}
			if (frame.OwnUp) {
				const float up = frame.Grounded ? 0.0f : frame.Velocity.Dot(frame.Up);
				(void)frame.Move(frame.Up * up + frame.Gravity * frame.DeltaTime);
				return;
			}
			const float rising = frame.Grounded ? 0.0f : frame.Velocity.Y;
			(void)frame.Move(Vector3{0.0f, rising, 0.0f} + frame.Gravity * frame.DeltaTime);
		}
	}

	const physics::CharacterMoveResult &CharacterStepFrame::Move(const Vector3 &velocity) {
		physics::CharacterMoveParams params;
		params.StepHeight = Tuning.StepHeight;
		params.MaxSlopeAngle = Tuning.MaxSlopeAngle;
		params.GroundSnapDistance = Tuning.GroundSnapDistance;
		params.Hover = scene::HoverOf(Tuning);
		params.StoodHover = Tuning.StoodHipHeight - Tuning.CapsuleHipHeight;
		params.GroundEntity = Grounded ? GroundEntity : ecs::NULL_ENTITY;
		// The support carries the body once a step, on its first move.
		params.CarrySupport = Moves == 0;
		params.Up = Up;
		Last = physics::MoveCharacter(*World, Root, *Collider, Frame, velocity, DeltaTime, params);
		LastRequested = velocity;
		Tuning.StoodHipHeight = Tuning.HipHeight;
		Frame = Last.Frame;
		Velocity = Last.Velocity;
		Grounded = Last.Grounded;
		GroundNormal = Last.GroundNormal;
		GroundEntity = Last.GroundEntity;
		for (size_t index = 0; index < Last.HitCount; ++index) {
			const physics::CharacterHit &hit = Last.Hits[index];
			if (hit.Climbable && velocity.Dot(hit.Normal) < 0.0f) Climbed = hit.Entity;
		}
		Moves++;
		return Last;
	}

	void CharacterStepFrame::Face(const Vector3 &direction) {
		const Vector3 level{direction.X, 0.0f, direction.Z};
		if (!(level.Magnitude() > DIRECTION_EPSILON) || !std::isfinite(level.X) || !std::isfinite(level.Z))
			return;
		StagedFacing = level.Unit();
	}

	Vector3 CharacterStepFrame::Told(const Vector3 &world) const {
		return OwnUp ? scene::IntoUpright(Upright, world) : world;
	}

	Vector3 CharacterStepFrame::Meant(const Vector3 &told) const {
		return OwnUp ? Upright.VectorToWorldSpace(told) : told;
	}

	float CharacterStepFrame::HalfHeight() const {
		const Vector3 &extent = Collider->Extent;
		return Collider->Shape == scene::ShapeKind::Capsule ? extent.X + extent.Y : extent.Y;
	}

	float CharacterStepFrame::Radius() const {
		const Vector3 &extent = Collider->Extent;
		return Collider->Shape == scene::ShapeKind::Capsule ? extent.X : std::max(extent.X, extent.Z);
	}

	CFrame CharacterStepFrame::ToldFrame() const {
		return OwnUp ? AsLevel(Frame, Upright) : Frame;
	}

	CharacterControllerBinding::CharacterControllerBinding(Runtime &runtime) : Owner(runtime) {}

	Runtime *CharacterControllerBinding::Luau() const {
		return Owner.Luau();
	}

	void CharacterControllerBinding::Report(const std::string &message) {
		Error = message;
		if (ReportedRevision == BoundRevision) return;
		ReportedRevision = BoundRevision;
		ENGINE_ERROR("character controller: {}", message);
	}

	bool CharacterControllerBinding::Refresh(ecs::Store &store) {
		Runtime *runtime = Luau();
		if (runtime == nullptr) return false;

		ecs::Entity module;
		store.Each<const scene::StarterPlayerComponent>([&](ecs::Entity,
															const scene::StarterPlayerComponent &settings) {
			if (module == ecs::NULL_ENTITY) module = settings.CharacterController;
		});
		if (module != ecs::NULL_ENTITY && !store.Alive(module)) module = ecs::NULL_ENTITY;
		if (module != ecs::NULL_ENTITY) module = LocalCopyOf(store, module);

		// Every module beside the controller under its parent (`PlayerModule`
		// holds `AnimationGraph` and `Animations`, which `Animate` requires) and
		// under it, by source key and whether its program is here: an edit to
		// any of them, or one arriving on a replica, rebinds.
		uint64_t fingerprint = module.Id * 0x9E3779B97F4A7C15ull;
		std::vector<ecs::Entity> modules;
		bool arriving = false;
		if (module != ecs::NULL_ENTITY) {
			const ecs::Entity scope =
				store.ParentOf(module) != ecs::NULL_ENTITY ? store.ParentOf(module) : module;
			const ecs::ClassId moduleClass = ModuleScriptClass();
			// By name: asking `Has<Program>` in a process that never registered
			// the script components would register it under the wrong name.
			static const core::Name PROGRAM("script.Program");
			const ecs::ComponentId programs = ecs::Components::Find(PROGRAM);
			store.EachDescendant(scope, [&](ecs::Entity instance) {
				if (!store.IsA(instance, moduleClass)) return;
				modules.push_back(instance);
				// A replica learns a program when its row arrives, after the
				// instance itself; that arrival rebinds too.
				const uint64_t source =
					ActiveSourceOf(store, instance).Id() * 2 +
					(programs.IsValid() && store.HasComponent(instance, programs) ? 1 : 0);
				fingerprint = (fingerprint ^ (instance.Id + 0x9E37ull + (source << 20))) * 0x100000001B3ull;
				arriving = arriving || world::IsArriving(store, instance);
			});
			if (arriving) fingerprint = ~fingerprint;
		}
		if (Checked && module == Module && fingerprint == Fingerprint) return Bound;

		const bool rebinding = Checked;
		Checked = true;
		Module = module;
		Fingerprint = fingerprint;
		BoundRevision++;
		Bound = false;
		Error.clear();
		if (module == ecs::NULL_ENTITY) {
			runtime->UnbindCharacterController();
			return false;
		}
		// A replica binds once every module is there and its program can be read,
		// as `RunNewScripts` waits for a script; its arrival changes the
		// fingerprint and rebinds. Until then `script.Parent` may read as nil, and
		// a bind that raises is not tried again.
		if (arriving) {
			runtime->UnbindCharacterController();
			return false;
		}
		if (store.AdoptOnly()) {
			core::Name path;
			std::string text, unread;
			for (const ecs::Entity instance : modules) {
				if (ReadProgram(store, instance, path, text, unread)) continue;
				runtime->UnbindCharacterController();
				return false;
			}
		}
		ENGINE_PROFILE_CAT("bind character controller", core::ProfileCategory::Script);
		std::string error;
		// A rebind requires the edited sources again rather than handing back
		// the modules the runtime cached the first time.
		Bound = runtime->BindCharacterController(
			module, rebinding ? std::span<const ecs::Entity>(modules) : std::span<const ecs::Entity>{}, error
		);
		if (!Bound) Report(error.empty() ? std::string("the controller module returned no Step") : error);
		return Bound;
	}

	bool CharacterControllerBinding::Step(CharacterStepFrame &frame) {
		Runtime *runtime = Luau();
		if (runtime == nullptr || !Bound) return false;
		std::string error;
		if (!CheckPurity || frame.Predicting) {
			if (runtime->StepCharacter(frame, error)) return true;
			Report(error);
			return false;
		}
		CharacterStepFrame second = frame;
		if (!runtime->StepCharacter(frame, error) || !runtime->StepCharacter(second, error)) {
			Report(error);
			return false;
		}
		if (!SameOutcome(frame, second))
			Report("Step is not a pure function of ctx: two runs on one ctx staged different output");
		return true;
	}

	bool CharacterControllerBinding::Animate(const CharacterAnimateFrame &frame) {
		Runtime *runtime = Luau();
		if (runtime == nullptr || !Bound) return false;
		std::string error;
		bool animated;
		if (std::find(Animated.begin(), Animated.end(), frame.Humanoid) == Animated.end()) {
			// The first of a world builds the default clips and compiles the
			// graph, and each loads its own tracks.
			ENGINE_PROFILE_CAT("set up character animation", core::ProfileCategory::Animation);
			Animated.push_back(frame.Humanoid);
			animated = runtime->AnimateCharacter(frame, error);
		} else {
			animated = runtime->AnimateCharacter(frame, error);
		}
		if (animated) return true;
		Report(error);
		return false;
	}

	void CharacterControllerBinding::Forget(ecs::Store &store) {
		Runtime *runtime = Luau();
		std::erase_if(Animated, [&](ecs::Entity humanoid) {
			if (store.Alive(humanoid)) return false;
			if (runtime != nullptr) runtime->ReleaseCharacter(humanoid);
			return true;
		});
	}

	CharacterStateSignals CharacterStateSignalsOf(const scene::CharacterStateEvent &event) {
		static const core::Name dead("Dead"), jumping("Jumping"), freefall("Freefall"), running("Running"),
			idle("Idle");
		CharacterStateSignals signals;
		signals.Died = event.To == dead;
		signals.EnteredJumping = event.To == jumping;
		signals.LeftJumping = event.From == jumping;
		signals.EnteredFreefall = event.To == freefall;
		signals.LeftFreefall = event.From == freefall;
		const core::Name standing(scene::PLATFORM_STATE);
		signals.EnteredPlatformStand = event.To == standing;
		signals.LeftPlatformStand = event.From == standing;
		signals.Running = event.To == running || (event.To == idle && event.From == running);
		signals.RunningSpeed = event.To == running ? event.Speed : 0.0f;
		return signals;
	}

	size_t StepCharacters(ecs::Store &store, CharacterControllerBinding &binding) {
		if (store.AdoptOnly()) return 0;
		ENGINE_PROFILE_CAT("character.step", core::ProfileCategory::Script);
		// Wall time for the `character.step.microseconds` gauge: reported, never read back here.
		const auto started = std::chrono::steady_clock::now();
		scene::BeginCharacterStateTick(store);
		const bool bound = binding.Refresh(store);

		struct Due {
			ecs::Entity Humanoid;
			ecs::Entity Root;
			uint32_t Ticks = 1;
			scene::SimulationTier Tier = scene::SimulationTier::Full;
		};
		const uint64_t tick = store.Time().Tick;
		std::vector<Due> due;
		std::vector<ecs::Entity> riding;
		// One in a resting cell stands still, and its ticks there are not owed.
		store.Query<const scene::Humanoid, const scene::Suspended>().Each(
			[&](ecs::Entity row, const scene::Humanoid &, const scene::Suspended &) { riding.push_back(row); }
		);
		// A character in storage (a template rig under ReplicatedStorage,
		// ServerStorage or StarterPlayer) is not simulated, so it does not step.
		std::vector<ecs::Entity> outside;
		const auto consider = [&](ecs::Entity row, const scene::Humanoid &humanoid) {
			// A row that arrived another way (a delta, a file, a raw `Set`) is
			// held inside its ceiling below, as every engine write is. Nearly none is
			// outside, so the rows are read here: a walk that may write them has every
			// reader of `Humanoid` compare all of them from then on.
			if (scene::Humanoid held = humanoid; scene::ClampHealth(held)) outside.push_back(row);
			if (!humanoid.Enabled) return;
			const ecs::Entity root = humanoid.RootPart == ecs::NULL_ENTITY ? row : humanoid.RootPart;
			// A rider parked in a wormhole throat is moved by the throat. Its
			// ticks there are not owed: the first step out covers one tick,
			// not every tick it rode.
			// So is one a seat or its ragdoll carries.
			const bool held = store.Has<scene::CharacterHold>(root);
			if (held || !store.Has<scene::Simulated>(root) || !store.Has<scene::Collider>(root)) {
				if (held || store.Has<scene::WormholeRider>(root)) riding.push_back(row);
				return;
			}
			Due character{row, root};
			if (const scene::CharacterFidelity *fidelity = scene::FidelityOf(store, row)) {
				character.Ticks = std::min(scene::StepTicksDue(*fidelity, row, tick), MAXIMUM_STEP_TICKS);
				if (character.Ticks == 0) return;
				character.Tier = fidelity->Tier;
			}
			due.push_back(character);
		};
		store.Query<const scene::Humanoid>().Without<scene::OutsideWorld, scene::Suspended>().Each(consider);
		for (const ecs::Entity row : outside)
			(void)scene::ClampHealth(*store.GetMutableImmediate<scene::Humanoid>(row));

		for (const ecs::Entity row : riding)
			if (scene::CharacterFidelity *fidelity = store.GetMutable<scene::CharacterFidelity>(row))
				fidelity->LastStepTick = tick;

		const float fixed = static_cast<float>(store.Time().Delta);
		const scene::WorldGravity pulls = scene::WorldGravityOf(store);
		const water::WaterField *water = bound && !due.empty() ? water::PreparedWater(store) : nullptr;
		size_t stepped = 0;
		uint32_t stalest = 0;
		const auto step = [&](const Due &character) {
			CharacterStepFrame frame;
			if (!Build(store, character.Humanoid, character.Root, frame)) return;
			const float delta = fixed * static_cast<float>(character.Ticks);
			frame.DeltaTime = delta;
			frame.Tier = character.Tier;
			frame.ExternalVelocity = Decayed(frame.Tuning, delta);
			Stand(store, pulls, frame);
			const CFrame before = frame.Frame;
			// A dormant character only falls and lands.
			if (bound && character.Tier != scene::SimulationTier::Dormant) {
				Wade(store, water, frame);
				if (!binding.Step(frame)) return;
			} else {
				Fall(frame);
			}
			stepped++;
			stalest = std::max(stalest, character.Ticks);
			if (scene::CharacterFidelity *fidelity =
					store.GetMutable<scene::CharacterFidelity>(character.Humanoid)) {
				fidelity->LastStepTick = tick;
				fidelity->StepTicks = static_cast<uint16_t>(character.Ticks);
			}

			// The commit: pose, velocity, ground facts, facing and state together.
			const CFrame ended = EndPose(frame);
			// One that stands is not written, or every reader of changes would hear of it.
			if (const auto *placed = store.Get<scene::Transform>(character.Root);
				placed != nullptr && std::memcmp(&placed->Frame, &ended, sizeof(ended)) != 0)
				store.GetMutable<scene::Transform>(character.Root)->Frame = ended;
			const scene::Motion motion{frame.Velocity, SpinOf(frame, before, ended, delta)};
			if (const auto *current = store.Get<scene::Motion>(character.Root); current == nullptr)
				store.Set(character.Root, motion);
			else if (std::memcmp(current, &motion, sizeof(motion)) != 0)
				*store.GetMutableImmediate<scene::Motion>(character.Root) = motion;

			scene::Humanoid committed = frame.Tuning;
			committed.Grounded = frame.Grounded;
			committed.GroundNormal = frame.GroundNormal;
			committed.GroundEntity = frame.Grounded ? frame.GroundEntity : ecs::NULL_ENTITY;
			committed.MoveDirection = frame.Intent.Move;
			committed.ExternalVelocity = frame.ExternalVelocity;
			if (std::memcmp(&committed, store.Get<scene::Humanoid>(character.Humanoid), sizeof(committed)) !=
				0)
				store.Set(character.Humanoid, committed);

			const Vector3 told = frame.Told(frame.Velocity);
			const Vector3 level{told.X, 0.0f, told.Z};
			scene::CommitCharacterState(
				store, character.Humanoid, frame.StagedState, delta, HandedRequests(frame), level.Magnitude()
			);
			scene::ConsumeJump(store, character.Humanoid);
			const bool climbing = scene::CharacterStateOf(store, character.Humanoid) == ClimbingState();
			SetClimbing(store, character.Root, climbing ? frame.Climbed : ecs::NULL_ENTITY);
			if (frame.Moves > 0) (void)physics::PushCharacterContacts(store, frame.Last, frame.LastRequested);
		};
		{
			ENGINE_PROFILE_CAT("step characters", core::ProfileCategory::Script);
			for (const Due &character : due) {
				if (store.Has<scene::CharacterRoot>(character.Root)) {
					step(character);
					continue;
				}
				// Its first step also makes the rows a character is committed to.
				ENGINE_PROFILE_CAT("first step of a character", core::ProfileCategory::Script);
				step(character);
			}
		}

		// Outside the walk: a structural change per root that lacked the tag.
		for (const Due &character : due)
			if (!store.Has<scene::CharacterRoot>(character.Root))
				store.Set(character.Root, scene::CharacterRoot{});
		if (!due.empty()) ENGINE_DELTA_ROWS("script.characters.step", due.size(), stepped);
		// The most ticks any step this tick covered: the movement staleness.
		core::Metrics::SetGauge("character.step.staleness_ticks", stalest);
		core::Metrics::SetGauge("character.step.stepped", static_cast<double>(stepped));
		core::Metrics::SetGauge(
			"character.step.microseconds",
			std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - started).count()
		);
		return stepped;
	}

	size_t AnimateCharacters(ecs::Store &store, CharacterControllerBinding &binding) {
		if (store.AdoptOnly()) return 0;
		ENGINE_PROFILE_CAT("character.animate", core::ProfileCategory::Script);
		// Wall time for the `character.animate.microseconds` gauge, as the step's.
		const auto started = std::chrono::steady_clock::now();
		binding.Forget(store);
		if (binding.Luau() == nullptr) return 0;
		std::vector<CharacterAnimateFrame> frames;
		const float fixed = static_cast<float>(store.Time().Delta);
		const uint64_t tick = store.Time().Tick;
		const scene::WorldGravity pulls = scene::WorldGravityOf(store);
		const ecs::ClassId animatorClass = scene::AnimatorClass();
		// Only characters in Workspace animate, as Roblox runs `Animate` only
		// there; a template rig in storage costs nothing. Nor does one that rests.
		store.Query<const scene::Humanoid>().Without<scene::OutsideWorld, scene::Suspended>().Each(
			[&](ecs::Entity row, const scene::Humanoid &humanoid) {
				if (!humanoid.Enabled) return;
				CharacterAnimateFrame frame;
				frame.DeltaTime = fixed;
				// A Reduced or Coarse character animates on the ticks it stepped,
				// over the same span; a Full one every tick, as an untiered one does;
				// a dormant one keeps its graph as it was.
				if (const scene::CharacterFidelity *fidelity = scene::FidelityOf(store, row)) {
					const bool steppedNow = fidelity->LastStepTick == tick;
					if (fidelity->Tier == scene::SimulationTier::Dormant ||
						(!steppedNow && fidelity->Tier != scene::SimulationTier::Full))
						return;
					if (steppedNow) frame.DeltaTime = fixed * static_cast<float>(fidelity->StepTicks);
					frame.Tier = fidelity->Tier;
				}
				frame.Humanoid = row;
				frame.Model = store.ParentOf(row);
				frame.Animator = store.FindFirstChildWhichIsA(row, animatorClass, false);
				frame.Grounded = humanoid.Grounded;
				const ecs::Entity root = humanoid.RootPart == ecs::NULL_ENTITY ? row : humanoid.RootPart;
				if (const scene::Motion *motion = store.Get<scene::Motion>(root))
					frame.Velocity = motion->Linear;
				if (const scene::Transform *placed = store.Get<scene::Transform>(root))
					frame.Frame = placed->Frame;
				if (const scene::CharacterState *state = store.Get<scene::CharacterState>(row)) {
					frame.State = state->Name;
					frame.StateElapsed = state->Elapsed;
				} else {
					frame.State = core::Name(scene::INITIAL_CHARACTER_STATE);
				}
				TellStroke(frame, humanoid.MoveDirection);
				if (frame.Frame && scene::HasOwnUp(store, pulls, root)) TellLevel(frame);
				frames.push_back(frame);
			}
		);
		{
			ENGINE_PROFILE_CAT("animate characters", core::ProfileCategory::Script);
			for (const CharacterAnimateFrame &frame : frames)
				binding.Animate(frame);
		}
		core::Metrics::SetGauge(
			"character.animate.microseconds",
			std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - started).count()
		);
		return frames.size();
	}

	void RegisterCharacterControllerComponents() {
		// Restored empty: a runtime is no snapshot's to carry.
		ecs::Components::Register<CharacterControllerHost>(
			"script.CharacterControllerHost",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *hosts = static_cast<CharacterControllerHost *>(destination);
				for (size_t index = 0; index < count; ++index)
					hosts[index].Owner.reset();
			},
			0
		);
	}

	CharacterControllerBinding &
	PublishCharacterController(ecs::Store &store, const std::shared_ptr<Runtime> &runtime) {
		const CharacterControllerHost *host = store.Resource<CharacterControllerHost>();
		if (host == nullptr || host->Owner.lock() != runtime)
			store.SetResource(CharacterControllerHost{runtime});
		return runtime->CharacterController();
	}

	std::shared_ptr<Runtime> CharacterControllerOf(const ecs::Store &store) {
		const CharacterControllerHost *host = store.Resource<CharacterControllerHost>();
		return host != nullptr ? host->Owner.lock() : nullptr;
	}

	void InstallCharacterController(
		ecs::Store &store, ecs::Scheduler &scheduler, const std::shared_ptr<Runtime> &runtime
	) {
		(void)PublishCharacterController(store, runtime);
		// The systems hold the runtime weakly: a world outliving its runtime
		// stops stepping rather than keeping a VM alive.
		const std::weak_ptr<Runtime> owner = runtime;
		scheduler.Add(
			"character.tier",
			ecs::Phase::PreSimulation,
			[](ecs::Store &world) { (void)scene::UpdateCharacterFidelity(world); },
			ecs::SystemOrder{{}, {}, {}, {"character.link", "character-control", "animation.root-motion"}},
			ecs::SystemLifetime::WorldBound
		);
		scheduler.Add(
			"character.step",
			ecs::Phase::PreSimulation,
			[owner](ecs::Store &world) {
				const std::shared_ptr<Runtime> held = owner.lock();
				if (held == nullptr) return;
				(void)StepCharacters(world, PublishCharacterController(world, held));
			},
			ecs::SystemOrder{
				{}, {"character.tier"}, {}, {"character.link", "character-control", "animation.root-motion"}
			},
			ecs::SystemLifetime::WorldBound
		);
		scheduler.SetCategory("character.step", core::ProfileCategory::Script);
		scheduler.Add(
			"character.animate",
			ecs::Phase::PreSimulation,
			[owner](ecs::Store &world) {
				if (const std::shared_ptr<Runtime> held = owner.lock())
					(void)AnimateCharacters(world, held->CharacterController());
			},
			ecs::SystemOrder{{}, {}, {}, {"character.step"}},
			ecs::SystemLifetime::WorldBound
		);
		scheduler.SetCategory("character.animate", core::ProfileCategory::Animation);
	}

	bool PredictCharacter(
		ecs::Store &store,
		ecs::Entity root,
		PredictedCharacter &character,
		const scene::IntentCommand &intent,
		float seconds
	) {
		const std::shared_ptr<Runtime> owner = CharacterControllerOf(store);
		if (owner == nullptr) return false;
		if (PredictPlatformStand(store, root, character, seconds)) return true;
		CharacterControllerBinding &binding = owner->CharacterController();
		const bool bound = binding.Refresh(store);
		// A root held for the camera across a crossing has no collider of its
		// own; the predicted copy is still an R6 capsule.
		static const scene::Collider R6_CAPSULE = [] {
			scene::Collider capsule;
			capsule.Shape = scene::ShapeKind::Capsule;
			capsule.Extent =
				Vector3{scene::R6_CAPSULE_RADIUS, scene::R6_CAPSULE_HALF_SEGMENT, scene::R6_CAPSULE_RADIUS};
			return capsule;
		}();
		const scene::Collider *collider = store.Get<scene::Collider>(root);
		if (collider == nullptr) collider = &R6_CAPSULE;

		CharacterStepFrame frame;
		frame.World = &store;
		frame.Root = root;
		frame.Collider = collider;
		frame.Frame = character.Frame;
		frame.Velocity = character.Velocity;
		frame.Tuning = character.Humanoid;
		frame.Grounded = character.Humanoid.Grounded;
		frame.GroundNormal = character.Humanoid.GroundNormal;
		frame.GroundEntity = character.Humanoid.Grounded ? character.Humanoid.GroundEntity : ecs::NULL_ENTITY;
		frame.Intent = intent;
		frame.State = character.State;
		frame.DeltaTime = seconds;
		frame.Predicting = true;
		frame.ExternalVelocity = Decayed(character.Humanoid, seconds);
		// Nobody steps a replica, so its marks are brought up to date here.
		scene::SyncGravityControllers(store);
		Stand(store, scene::WorldGravityOf(store), frame);
		const CFrame before = frame.Frame;
		if (bound) {
			const water::WaterField *water = water::PreparedWater(store);
			Wade(store, water, frame, character.WaterSeconds);
			if (!binding.Step(frame)) return false;
		} else {
			Fall(frame);
		}

		const CFrame ended = EndPose(frame);
		character.Frame = ended;
		character.Velocity = frame.Velocity;
		character.Angular = SpinOf(frame, before, ended, seconds);
		character.Humanoid.StoodHipHeight = frame.Tuning.StoodHipHeight;
		character.Humanoid.Grounded = frame.Grounded;
		character.Humanoid.GroundNormal = frame.GroundNormal;
		character.Humanoid.GroundEntity = frame.Grounded ? frame.GroundEntity : ecs::NULL_ENTITY;
		character.Humanoid.MoveDirection = intent.Move;
		character.Humanoid.ExternalVelocity = frame.ExternalVelocity;
		character.ByWater = frame.Water.has_value();

		CommitPredicted(character.State, frame.StagedState, HandedRequests(frame), seconds);
		return true;
	}

	bool AnimatePredictedCharacter(
		ecs::Store &store, ecs::Entity humanoid, const PredictedCharacter &character, float seconds
	) {
		const std::shared_ptr<Runtime> owner = CharacterControllerOf(store);
		if (owner == nullptr) return false;
		CharacterControllerBinding &binding = owner->CharacterController();
		if (!binding.Refresh(store)) return false;
		binding.Forget(store);
		CharacterAnimateFrame frame;
		frame.Humanoid = humanoid;
		frame.Model = store.ParentOf(humanoid);
		frame.Animator = store.FindFirstChildWhichIsA(humanoid, scene::AnimatorClass(), false);
		if (frame.Animator == ecs::NULL_ENTITY) return false;
		frame.State = character.State.Name.IsValid() ? character.State.Name
													 : core::Name(scene::INITIAL_CHARACTER_STATE);
		frame.StateElapsed = character.State.Elapsed;
		frame.Frame = character.Frame;
		frame.Velocity = character.Velocity;
		TellStroke(frame, character.Humanoid.MoveDirection);
		if (const scene::Humanoid *row = store.Get<scene::Humanoid>(humanoid)) {
			const ecs::Entity root = row->RootPart == ecs::NULL_ENTITY ? humanoid : row->RootPart;
			if (scene::HasOwnUp(store, scene::WorldGravityOf(store), root)) TellLevel(frame);
		}
		frame.Grounded = character.Humanoid.Grounded;
		frame.Predicting = true;
		frame.DeltaTime = std::isfinite(seconds) ? std::max(seconds, 0.0f) : 0.0f;
		return binding.Animate(frame);
	}
}
