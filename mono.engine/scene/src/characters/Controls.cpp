#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/RootMotion.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace engine::scene {

	namespace {
		using core::Vector3;

		// How fast a body may turn to face where it is walking, in radians per
		// second.
		//
		// **A rate rather than a snap, and Roblox's own is not stated as a
		// number - this is chosen to read as "immediate" without literally
		// being one.** A snap turn is a single frame of a character facing
		// backwards then instantly forwards, which reads as a popping model
		// more than as a turn; a rate this high still resolves a hundred-and-
		// eighty-degree reversal in a sixth of a second; a real turn takes the
		// remaining ticks to visibly and cheaply catch up rather than lurch.
		constexpr float CHARACTER_TURN_SPEED = 18.0f;

		// The world yaw a forward vector points along: zero faces `-Z` and it
		// grows counter-clockwise seen from above. `StepCharacters` needs it to
		// compare a current facing against a wanted one.
		float YawOf(const Vector3 &forward) {
			return std::atan2(-forward.X, -forward.Z);
		}

		// The signed turn from `from` to `to`, in (-pi, pi].
		//
		// **Wrapped rather than subtracted plainly**, because two angles either
		// side of the branch cut - one at 179 degrees and one at -179 - are one
		// degree apart and a plain subtraction says they are next to a full
		// turn apart. `StepCharacters` would then spin a character the long
		// way round for the most ordinary case there is: walking almost due
		// south while already facing almost due south.
		float ShortestTurn(float from, float to) {
			constexpr float TAU = 2.0f * std::numbers::pi_v<float>;
			float delta = std::fmod(to - from, TAU);
			if (delta > std::numbers::pi_v<float>) {
				delta -= TAU;
			} else if (delta <= -std::numbers::pi_v<float>) {
				delta += TAU;
			}
			return delta;
		}

	}

	bool CutCamera(ecs::Store &store, ecs::Entity camera, const core::CFrame &frame) {
		const auto &rotation = frame.Rotation();
		const float norm = glm::dot(rotation, rotation);
		if (!std::isfinite(frame.Position.X) || !std::isfinite(frame.Position.Y) ||
			!std::isfinite(frame.Position.Z) || !std::isfinite(norm) || std::abs(norm - 1.0f) > .001f)
			return false;
		if (!store.Has<Camera>(camera) || !store.Has<Transform>(camera) ||
			!store.Has<PreviousTransform>(camera))
			return false;

		store.GetMutable<Transform>(camera)->Frame = frame;
		store.GetMutable<PreviousTransform>(camera)->Frame = frame;
		return true;
	}

	ecs::Entity CameraSubjectRoot(const ecs::Store &store, ecs::Entity camera) {
		const CameraSubject *selection = store.Get<CameraSubject>(camera);
		if (selection == nullptr) {
			return ecs::NULL_ENTITY;
		}
		ecs::Entity root = selection->Target;
		if (const Humanoid *humanoid = store.Get<Humanoid>(root); humanoid != nullptr) {
			// Single-part characters carry Humanoid on the body itself. A Humanoid
			// instance instead requires its explicit root, even if it has a transform.
			if (humanoid->RootPart != ecs::NULL_ENTITY || store.IsA(root, HumanoidClass())) {
				root = humanoid->RootPart;
			}
		}
		return store.Has<Transform>(root) ? root : ecs::NULL_ENTITY;
	}

	std::optional<Vector3> FacingOf(const IntentCommand &command) {
		if (command.Facing.Magnitude() > 0.0f) {
			return command.Facing;
		}
		return std::nullopt;
	}

	void DriveHumanoid(
		Humanoid &humanoid,
		const IntentCommand &command,
		Motion &motion,
		const core::CFrame &frame,
		const std::optional<Vector3> &facing,
		float delta
	) {
		humanoid.MoveDirection = command.Move;
		const Vector3 wanted = humanoid.MoveDirection * humanoid.WalkSpeed;

		// **The horizontal velocity is replaced and the vertical is kept**,
		// which is what makes a character controller a controller rather than
		// a body. Adding a force would leave momentum from the last frame and
		// make stopping take a second; replacing Y as well would cancel
		// gravity and the fall.
		motion.Linear.X = wanted.X;
		motion.Linear.Z = wanted.Z;

		if (command.Jump && humanoid.Grounded) {
			motion.Linear.Y = humanoid.JumpSpeed;
			humanoid.Grounded = false;
		}

		// **Upright on two axes always, for the reason this line always
		// gave.** Nothing here runs a balance controller, so a body free to
		// spin about X or Z tips over the first time a corner catches it.
		// Y is the exception: that is the turn a facing character makes,
		// and it is computed below rather than zeroed here.
		motion.Angular.X = 0.0f;
		motion.Angular.Z = 0.0f;
		motion.Angular.Y = 0.0f;

		// **Which way this body should be facing, and it is not always the
		// direction it is walking.** An intent that names a facing (shift lock
		// and first person write the camera's) turns the body there, so a
		// strafe reads as a strafe rather than as the character spinning to
		// keep facing forward. Without one it faces where it was told to walk.
		bool haveTarget = false;
		float targetYaw = 0.0f;
		if (facing.has_value()) {
			targetYaw = YawOf(*facing);
			haveTarget = true;
		} else if (humanoid.MoveDirection.Magnitude() > 0.0f) {
			targetYaw = YawOf(humanoid.MoveDirection);
			haveTarget = true;
		}

		// **A body with nothing to face keeps whatever it last faced.**
		// Roblox does the same: letting go of every key does not spin a
		// character back to face `-Z`, and a shift-locked viewer with no
		// camera yet - the first tick after `LoadCharacter` - has nothing
		// to turn towards either.
		if (humanoid.AutoRotate && haveTarget) {
			if (delta > 0.0f) {
				const float current = YawOf(frame.LookVector());
				const float turn = ShortestTurn(current, targetYaw);

				// **The rate that exactly lands on the target this tick,
				// capped rather than replaced.** `turn / delta` is the
				// speed that closes the whole gap in one step; clamping it
				// rather than swapping to a fixed rate when it is small is
				// what stops a character overshooting and turning the
				// other way next tick - the character would otherwise
				// oscillate a few degrees either side of the direction it
				// is walking, which reads as a jitter rather than as a
				// turn settling.
				motion.Angular.Y = std::clamp(turn / delta, -CHARACTER_TURN_SPEED, CHARACTER_TURN_SPEED);
			}
		}
	}

	size_t StepCharacters(ecs::Store &store, float delta) {
		const RootMotionDrives *drives = store.Resource<RootMotionDrives>();

		size_t moved = 0;
		store.Each<Humanoid>([&](ecs::Entity entity, Humanoid &humanoid) {
			ClampHealth(humanoid);

			// **Dead is checked beside disabled, because they mean the same thing
			// to this pass and nothing else.** A disabled humanoid is one a game
			// took the controls off; a dead one is one the world took them off.
			// Either way the `Motion` below is left alone, so the body keeps the
			// momentum it had and gravity does the rest - which is what
			// "the body stays where it fell" has to mean when nothing here
			// ragdolls.
			if (!humanoid.Enabled || IsDead(humanoid)) {
				return;
			}

			// **The body is not always the row.** A character rig puts the
			// humanoid beside the parts and names one of them; a scripted NPC
			// puts the humanoid on the part itself. `Humanoid::RootPart` says
			// which arrangement this is, and resolving it here is what lets both
			// go through one function.
			const ecs::Entity body = humanoid.RootPart == ecs::NULL_ENTITY ? entity : humanoid.RootPart;

			Motion *found = store.GetMutable<Motion>(body);
			if (found == nullptr) {
				return;
			}
			const Transform *placed = store.Get<Transform>(body);
			const IntentCommand command = CommandOf(store, entity);
			DriveHumanoid(
				humanoid,
				command,
				*found,
				placed != nullptr ? placed->Frame : core::CFrame{},
				FacingOf(command),
				// A body with no pose has no facing to turn from.
				placed != nullptr ? delta : 0.0f
			);

			// **Consumed whether or not it was used.** A request that survived
			// being in the air would fire the moment the character landed,
			// which reads as an input that took a second to arrive.
			ConsumeJump(store, entity);
			// Root motion rides on top of the walk, so the clip moves the body
			// through the same velocity the solver and the wall clip see.
			if (drives != nullptr) {
				if (const auto drive = drives->Bodies.find(body); drive != drives->Bodies.end()) {
					found->Linear.X += drive->second.Linear.X;
					found->Linear.Z += drive->second.Linear.Z;
					found->Angular.Y += drive->second.YawRadiansPerSecond;
				}
			}
			moved++;
		});

		return moved;
	}

	bool IsDead(const Humanoid &humanoid) {
		// **"Not alive" rather than "at or below zero", which is the same test
		// for every number except one.** `TakeDamage` clamps at zero and the
		// `Health` property clamps at zero, but a component written straight
		// through `Store::Set` or read out of an older file has been through
		// neither - so this has to answer for a negative, and it has to answer
		// for a NaN. Written the other way round a NaN compares false against
		// everything and the character is immortal, which is the one failure
		// nothing downstream could explain.
		return !(humanoid.Health > 0.0f);
	}

	bool ClampHealth(Humanoid &humanoid) {
		const float ceiling = humanoid.MaxHealth > 0.0f ? humanoid.MaxHealth : 0.0f;
		const float health = humanoid.Health > 0.0f ? std::min(humanoid.Health, ceiling) : 0.0f;
		const bool changed = !(ceiling == humanoid.MaxHealth) || !(health == humanoid.Health);
		humanoid.MaxHealth = ceiling;
		humanoid.Health = health;
		return changed;
	}

	ecs::ClassId HumanoidClass() {
		// The shape every class accessor in this module shares; `Part.hpp`
		// carries the argument for both halves. A humanoid derives from the
		// instance root rather than from a part - what it shares with
		// `PartClass` is the registration, which is why that is what is called.
		static const ecs::ClassId humanoid = (EnsureClassTree(), ecs::Classes::Find(core::Name("Humanoid")));
		return humanoid;
	}
}
