#include <engine/assets/AnimationPose.hpp>
#include <engine/assets/LocomotionSet.hpp>
#include <engine/core/math/Kinematics.hpp>
#include <engine/parallel/Jobs.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <numbers>
#include <utility>

namespace engine::assets {
	namespace {
		using core::CFrame;
		using core::Vector3;

		constexpr float PI = std::numbers::pi_v<float>;
		constexpr float KEY_RATE = 60.0f;
		// How far a planted foot may point away from the body before it turns on its ball.
		constexpr float FOOT_TWIST = 0.8f;

		// The floor under the root, as `scene::MakeCharacter` stands a body.
		constexpr float FLOOR = -2.5f;
		constexpr float HIP_HEIGHT = 0.05f;
		constexpr float HIP_WIDTH = 0.4f;
		constexpr float THIGH = 1.15f;
		constexpr float SHIN = 1.1f;

		enum Joint : uint16_t {
			ROOT,
			HIPS,
			SPINE,
			CHEST,
			NECK,
			HEAD,
			LEFT_UPPER_ARM,
			LEFT_LOWER_ARM,
			LEFT_HAND,
			RIGHT_UPPER_ARM,
			RIGHT_LOWER_ARM,
			RIGHT_HAND,
			LEFT_UPPER_LEG,
			LEFT_LOWER_LEG,
			LEFT_FOOT,
			RIGHT_UPPER_LEG,
			RIGHT_LOWER_LEG,
			RIGHT_FOOT,
			JOINTS,
		};

		float Smooth(float value) {
			value = std::clamp(value, 0.0f, 1.0f);
			return value * value * (3.0f - 2.0f * value);
		}

		CFrame About(const Vector3 &axis, float angle) {
			return CFrame::FromAxisAngle(axis, angle);
		}

		// The way `heading` faces: zero is -Z, and positive turns left.
		Vector3 Heading(float heading) {
			return {-std::sin(heading), 0.0f, -std::cos(heading)};
		}

		// What the body is asked to do, in the clip's own world.
		struct Movement {
			std::string Name;
			float Duration = 0.0f;
			bool Looped = false;
			// The speed the stepping is timed for.
			float Gait = 0.0f;
			std::function<Vector3(float)> Velocity;
			std::function<float(float)> Yaw;
			// Feet lift only between these times. A loop steps for ever.
			float StepFrom = -10.0f;
			float StepTo = 10.0f;
			bool Steps = true;
		};

		// Step timing for one speed, interpolated between four authored gaits.
		struct Gait {
			float Speed, Cycle, Stance, Lift, ToeOff;
		};

		Gait GaitAt(float speed) {
			static constexpr std::array<Gait, 4> TABLE{{
				{0.0f, 0.75f, 0.64f, 0.22f, 0.25f},
				{5.0f, 0.70f, 0.58f, 0.28f, 0.50f},
				{10.0f, 0.60f, 0.38f, 0.55f, 0.75f},
				{16.0f, 0.46f, 0.29f, 0.85f, 0.90f},
			}};
			for (size_t row = 1; row < TABLE.size(); row++) {
				const Gait &low = TABLE[row - 1], &high = TABLE[row];
				if (speed > high.Speed && row + 1 < TABLE.size()) continue;
				const float at = std::clamp((speed - low.Speed) / (high.Speed - low.Speed), 0.0f, 1.0f);
				const auto mix = [at](float a, float b) { return a + (b - a) * at; };
				return {
					speed,
					mix(low.Cycle, high.Cycle),
					mix(low.Stance, high.Stance),
					mix(low.Lift, high.Lift),
					mix(low.ToeOff, high.ToeOff)
				};
			}
			return TABLE.back();
		}

		// The root's track over the ground, integrated once and read many times.
		class Path {
		  public:
			explicit Path(const Movement &movement) : Yaw(movement.Yaw) {
				const size_t steps = static_cast<size_t>((movement.Duration + 2.0f * MARGIN) * RATE) + 1;
				Points.resize(steps + 1);
				for (size_t step = 0; step < steps; step++)
					Points[step + 1] =
						Points[step] +
						movement.Velocity(-MARGIN + (static_cast<float>(step) + 0.5f) / RATE) * (1.0f / RATE);
				const Vector3 origin = Position(0.0f);
				for (Vector3 &point : Points)
					point = point - origin;
			}

			CFrame At(float time) const {
				CFrame frame = About(Vector3::YAxis, Yaw(time));
				frame.Position = Position(time);
				return frame;
			}

		  private:
			static constexpr float RATE = 480.0f;
			static constexpr float MARGIN = 2.0f;

			Vector3 Position(float time) const {
				const float at =
					std::clamp((time + MARGIN) * RATE, 0.0f, static_cast<float>(Points.size() - 1));
				const size_t low = std::min(static_cast<size_t>(at), Points.size() - 2);
				return Points[low] + (Points[low + 1] - Points[low]) * (at - static_cast<float>(low));
			}

			std::function<float(float)> Yaw;
			std::vector<Vector3> Points;
		};

		// One foot's timetable: planted on `Prints[i]` until `Swings[i]` carries it
		// to `Prints[i + 1]`.
		struct Steps {
			std::vector<std::pair<float, float>> Swings;
			std::vector<Vector3> Prints;
			// The way each print points, in unwrapped radians.
			std::vector<float> Facing;
		};

		Steps StepsOf(const Movement &movement, const Path &path, const Gait &gait, float side) {
			Steps steps;
			const float swing = (1.0f - gait.Stance) * gait.Cycle;
			const float first = (side < 0.0f ? 0.0f : 0.5f) * gait.Cycle;
			if (movement.Steps)
				for (int cycle = -3; cycle < 16; cycle++) {
					// A windowed movement counts its cycles from the first lift.
					const float origin = movement.StepFrom > -5.0f ? movement.StepFrom : 0.0f;
					const float start = origin + first + static_cast<float>(cycle) * gait.Cycle;
					if (start >= movement.StepFrom - 1e-4f && start + swing <= movement.StepTo + 1e-4f &&
						start < movement.Duration + gait.Cycle && start > -1.5f)
						steps.Swings.emplace_back(start, start + swing);
				}
			const float narrow = 1.0f - 0.35f * std::min(movement.Gait / 16.0f, 1.0f);
			const Vector3 place{side * HIP_WIDTH * narrow, FLOOR, LOCOMOTION_FOOT_BALL.Z};
			for (size_t index = 0; index <= steps.Swings.size(); index++) {
				// Halfway through its stance a foot is right under the body.
				float under = 0.0f;
				if (steps.Swings.empty())
					under = 0.0f;
				else if (index == 0)
					under = movement.StepFrom > -5.0f
								? movement.StepFrom
								: steps.Swings.front().first - 0.5f * gait.Stance * gait.Cycle;
				else if (index == steps.Swings.size())
					under = movement.StepTo < 5.0f
								? movement.StepTo
								: steps.Swings.back().second + 0.5f * gait.Stance * gait.Cycle;
				else
					under = 0.5f * (steps.Swings[index - 1].second + steps.Swings[index].first);
				steps.Prints.push_back(path.At(under).PointToWorldSpace(place));
				steps.Facing.push_back(movement.Yaw(under));
			}
			return steps;
		}

		// Where a foot is at one moment.
		struct Footing {
			// The ball of the foot, facing the way the foot points.
			CFrame Ball;
			// Heel lift in radians.
			float Pitch = 0.0f;
			// One when planted for at least a key on either side.
			float Contact = 0.0f;
		};

		Footing FootAt(const Steps &steps, const Gait &gait, float time, float body) {
			size_t index = 0;
			while (index < steps.Swings.size() && time > steps.Swings[index].second)
				index++;
			const bool more = index < steps.Swings.size();
			Footing foot;
			const auto stand = [&](const Vector3 &ball, float facing) {
				foot.Ball = About(Vector3::YAxis, body + std::clamp(facing - body, -FOOT_TWIST, FOOT_TWIST));
				foot.Ball.Position = ball;
			};
			if (more && time > steps.Swings[index].first) {
				const auto [start, end] = steps.Swings[index];
				const float at = (time - start) / (end - start);
				const float across = Smooth(at);
				stand(
					steps.Prints[index] + (steps.Prints[index + 1] - steps.Prints[index]) * across,
					steps.Facing[index] + (steps.Facing[index + 1] - steps.Facing[index]) * across
				);
				foot.Ball.Position.Y += gait.Lift * 16.0f * at * at * (1.0f - at) * (1.0f - at);
				foot.Pitch = gait.ToeOff * (1.0f - Smooth(at / 0.7f)) - 0.9f * at * at * (1.0f - at);
				return foot;
			}
			stand(steps.Prints[index], steps.Facing[index]);
			const float before = index > 0 ? time - steps.Swings[index - 1].second : 10.0f;
			const float after = more ? steps.Swings[index].first - time : 10.0f;
			const float roll = 0.45f * gait.Stance * gait.Cycle;
			foot.Pitch = gait.ToeOff * Smooth(1.0f - after / roll);
			foot.Contact = std::clamp(std::min(before, after) * KEY_RATE - 1.0f, 0.0f, 1.0f);
			return foot;
		}

		// Turns `up` toward `lean`, by its length in radians.
		CFrame Tilt(const Vector3 &lean) {
			const float amount = std::sqrt(lean.X * lean.X + lean.Z * lean.Z);
			return amount > 1e-5f ? About(Vector3{lean.Z, 0.0f, -lean.X} * (1.0f / amount), amount)
								  : CFrame{};
		}

		// Poses the whole body at one moment, as offsets from the rest rig.
		std::array<CFrame, JOINTS> PoseAt(
			const std::vector<MeshJoint> &rig,
			const Movement &movement,
			const Path &path,
			const std::array<Footing, 2> &feet,
			float time
		) {
			std::array<CFrame, JOINTS> offsets{};
			std::array<CFrame, JOINTS> placed{};
			const auto place = [&](Joint joint, const CFrame &offset) {
				offsets[joint] = offset;
				const CFrame local = rig[joint].Rest * offset;
				placed[joint] = joint == ROOT ? local : placed[rig[joint].Parent] * local;
			};
			// Points a joint at a frame in the clip's world, turning it only.
			const auto aim = [&](Joint joint, const CFrame &world) {
				const CFrame rest = placed[rig[joint].Parent] * rig[joint].Rest;
				place(joint, (rest.Inverse() * world).RotationOnly());
			};

			const CFrame root = path.At(time);
			place(ROOT, root);
			const auto inBody = [&](const Vector3 &world) { return root.VectorToObjectSpace(world); };
			const Vector3 velocity = inBody(movement.Velocity(time));
			const Vector3 change =
				inBody(movement.Velocity(time + 0.05f) - movement.Velocity(time - 0.05f)) * 10.0f;
			Vector3 lean = velocity * 0.010f + change * 0.0035f;
			lean = lean * (0.32f / std::max(0.32f, lean.Magnitude()));

			// How far each foot is ahead along the way the body travels.
			Vector3 along = velocity + Vector3{0.0f, 0.0f, -1.0f};
			along = along * (1.0f / std::max(1.0f, along.Magnitude()));
			std::array<float, 2> ahead{};
			for (size_t foot = 0; foot < 2; foot++) {
				Vector3 from = root.PointToObjectSpace(feet[foot].Ball.Position);
				from.Z -= LOCOMOTION_FOOT_BALL.Z;
				from.X -= foot == 0 ? -HIP_WIDTH : HIP_WIDTH;
				ahead[foot] = from.X * along.X + from.Z * along.Z;
			}

			std::array<CFrame, 2> footFrames;
			for (size_t foot = 0; foot < 2; foot++) {
				footFrames[foot] = feet[foot].Ball * About(Vector3::XAxis, -feet[foot].Pitch);
				footFrames[foot].Position =
					footFrames[foot].Position - footFrames[foot].VectorToWorldSpace(LOCOMOTION_FOOT_BALL);
			}

			const float twist = -0.09f * (ahead[0] - ahead[1]);
			CFrame hips = Tilt(lean * 0.4f) * About(Vector3::YAxis, twist);
			// As tall as the legs allow: neither foot may be out of reach.
			float height = -0.04f - 0.012f * velocity.Magnitude() * 0.5f;
			for (size_t foot = 0; foot < 2; foot++) {
				const Vector3 joint =
					hips.VectorToWorldSpace(rig[foot == 0 ? LEFT_UPPER_LEG : RIGHT_UPPER_LEG].Rest.Position);
				const Vector3 ankle = root.PointToObjectSpace(footFrames[foot].Position);
				const float reach = (THIGH + SHIN) * 0.992f;
				const float x = ankle.X - joint.X, z = ankle.Z - joint.Z;
				const float rise = std::sqrt(std::max(0.05f, reach * reach - x * x - z * z));
				height = std::min(height, ankle.Y + rise - joint.Y - HIP_HEIGHT);
			}
			hips.Position = {0.0f, height, 0.0f};
			place(HIPS, hips);

			// Only a body at rest breathes: the period would not fit a stepping loop.
			const float breath = movement.Steps ? 0.0f : std::sin(time * 2.0f * PI / movement.Duration);
			const CFrame counter = About(Vector3::YAxis, -1.1f * twist);
			place(SPINE, Tilt(lean * 0.3f) * counter);
			place(CHEST, Tilt(lean * 0.3f) * counter * About(Vector3::XAxis, 0.02f * breath));
			place(NECK, CFrame{});
			// The head looks where the body faces and shares only a little of the lean.
			aim(HEAD, root.RotationOnly() * Tilt(lean * 0.3f));

			const float speed = velocity.Magnitude();
			for (size_t arm = 0; arm < 2; arm++) {
				const float side = arm == 0 ? -1.0f : 1.0f;
				// An arm goes forward with the leg on the other side.
				const float swing = std::clamp(0.52f * ahead[1 - arm], -1.0f, 1.0f);
				const float out = side * (0.09f + 0.006f * speed + 0.012f * breath);
				const float bend = 0.22f + 0.075f * speed + 0.25f * std::max(0.0f, swing);
				place(
					arm == 0 ? LEFT_UPPER_ARM : RIGHT_UPPER_ARM,
					About(Vector3::ZAxis, out) * About(Vector3::XAxis, swing - 0.02f * speed)
				);
				place(arm == 0 ? LEFT_LOWER_ARM : RIGHT_LOWER_ARM, About(Vector3::XAxis, bend));
				place(arm == 0 ? LEFT_HAND : RIGHT_HAND, About(Vector3::XAxis, 0.1f));
			}

			for (size_t foot = 0; foot < 2; foot++) {
				const Joint upper = foot == 0 ? LEFT_UPPER_LEG : RIGHT_UPPER_LEG;
				const Joint lower = foot == 0 ? LEFT_LOWER_LEG : RIGHT_LOWER_LEG;
				const Joint end = foot == 0 ? LEFT_FOOT : RIGHT_FOOT;
				const Vector3 hip = (placed[HIPS] * rig[upper].Rest).Position;
				const Vector3 ankle = footFrames[foot].Position;
				Vector3 knees = root.LookVector() + feet[foot].Ball.LookVector();
				const Vector3 axis = (hip - ankle).Unit();
				knees = (knees - axis * knees.Dot(axis)).Unit();
				const auto solved = core::math::kinematics::TwoBone(
					hip, hip - Vector3{0, THIGH, 0}, hip - Vector3{0, THIGH + SHIN, 0}, ankle, hip + knees
				);
				const Vector3 right = axis.Cross(-knees);
				aim(upper, CFrame::FromMatrix(hip, right, (hip - solved.Mid).Unit()));
				aim(lower, CFrame::FromMatrix(solved.Mid, right, (solved.Mid - solved.Tip).Unit()));
				aim(end, footFrames[foot]);
			}
			return offsets;
		}

		LocomotionClip Build(const std::vector<MeshJoint> &rig, const Movement &movement) {
			const Gait gait = GaitAt(movement.Gait);
			const Path path(movement);
			const std::array<Steps, 2> steps{
				StepsOf(movement, path, gait, -1.0f), StepsOf(movement, path, gait, 1.0f)
			};
			LocomotionClip made;
			made.Name = movement.Name;
			made.Looped = movement.Looped;
			made.Clip.Duration = movement.Duration;
			made.Clip.Channels.resize(JOINTS);
			made.Clip.Curves = {
				{std::string(LEFT_CONTACT_CURVE), {}}, {std::string(RIGHT_CONTACT_CURVE), {}}
			};
			const size_t keys = static_cast<size_t>(std::ceil(movement.Duration * KEY_RATE - 1e-3f));
			for (size_t key = 0; key <= keys; key++) {
				const float time = key == keys ? movement.Duration : static_cast<float>(key) / KEY_RATE;
				const float body = movement.Yaw(time);
				const std::array<Footing, 2> feet{
					FootAt(steps[0], gait, time, body), FootAt(steps[1], gait, time, body)
				};
				const std::array<CFrame, JOINTS> pose = PoseAt(rig, movement, path, feet, time);
				for (uint16_t joint = 0; joint < JOINTS; joint++) {
					AnimationChannel &channel = made.Clip.Channels[joint];
					channel.Joint = joint;
					CFrame value = pose[joint].Orthonormalize();
					// Neighbouring keys stay in one hemisphere, so nobody unpacks a long way round.
					if (!channel.Keys.empty() &&
						glm::dot(channel.Keys.back().Transform.Rotation(), value.Rotation()) < 0.0f)
						value = CFrame(value.Position, -value.Rotation());
					channel.Keys.push_back({time, value});
				}
				for (size_t foot = 0; foot < 2; foot++)
					made.Clip.Curves[foot].Keys.push_back({time, feet[foot].Contact});
			}
			for (const Steps &foot : steps)
				for (const auto &[start, end] : foot.Swings)
					if (end >= 0.0f && end < movement.Duration)
						made.Clip.Markers.push_back({"Footstep", end});
			std::ranges::stable_sort(made.Clip.Markers, {}, &AnimationMarker::Time);
			return made;
		}

		// A steady gait: one cycle, travelling `heading` off the way it faces and
		// turning at `turn` radians a second.
		Movement Steady(std::string name, float speed, float heading, float turn) {
			Movement movement;
			movement.Name = std::move(name);
			movement.Duration = GaitAt(speed).Cycle;
			movement.Looped = true;
			movement.Gait = speed;
			movement.Yaw = [turn](float time) { return turn * time; };
			movement.Velocity = [=](float time) { return Heading(heading + turn * time) * speed; };
			return movement;
		}

		constexpr float LEAD = 0.1f;
		constexpr float STEADY = 0.9f;

		float RampOf(float speed) {
			return 0.15f + speed * 0.022f;
		}

		// Standing, then moving off toward `heading` while turning to face it.
		Movement Start(std::string name, float speed, float heading) {
			const float ramp = RampOf(speed) + 0.4f * std::abs(heading) / PI;
			Movement movement;
			movement.Name = std::move(name);
			movement.Duration = LEAD + ramp + STEADY;
			movement.Gait = speed;
			movement.StepFrom = LEAD * 0.5f;
			movement.Yaw = [=](float time) { return heading * Smooth((time - LEAD * 0.5f) / ramp); };
			movement.Velocity = [=](float time) {
				return Heading(heading) * (speed * Smooth((time - LEAD) / ramp));
			};
			return movement;
		}

		// Moving, then coming to rest. `late` starts it half a cycle on, so either
		// foot may be the one that brakes.
		Movement Stop(std::string name, float speed, bool late) {
			const Gait gait = GaitAt(speed);
			const float begin = gait.Cycle * (late ? 1.0f : 0.5f);
			const float ramp = RampOf(speed) + 0.1f;
			Movement movement;
			movement.Name = std::move(name);
			movement.Gait = speed;
			movement.StepTo = begin + ramp + gait.Cycle;
			movement.Duration = movement.StepTo + 0.6f;
			movement.Yaw = [](float) { return 0.0f; };
			movement.Velocity = [=](float time) {
				return Heading(0.0f) * (speed * (1.0f - Smooth((time - begin) / ramp)));
			};
			return movement;
		}

		// Moving one way, then another: the velocity swings round while the body
		// follows it. A half turn runs out and back along one line.
		Movement Turn(std::string name, float speed, float angle) {
			const float begin = GaitAt(speed).Cycle * 0.5f;
			const float ramp = RampOf(speed) + 0.35f * std::abs(angle) / PI;
			const bool about = std::abs(angle) > 3.0f;
			Movement movement;
			movement.Name = std::move(name);
			movement.Duration = begin + ramp + STEADY;
			movement.Gait = speed;
			movement.Yaw = [=](float time) { return angle * Smooth((time - begin) / ramp); };
			movement.Velocity = [=](float time) {
				const float at = Smooth((time - begin) / ramp);
				if (about) return Heading(0.0f) * (speed * (1.0f - 2.0f * at));
				return Heading(angle * at) * (speed * (1.0f - 0.8f * at * (1.0f - at)));
			};
			return movement;
		}

		// Stepping round on the spot.
		Movement Pivot(std::string name, float angle) {
			const float cycle = GaitAt(0.0f).Cycle;
			const float time = cycle * (std::abs(angle) > 2.0f ? 1.5f : 1.0f);
			Movement movement;
			movement.Name = std::move(name);
			movement.StepFrom = LEAD;
			movement.StepTo = LEAD + time + cycle * 0.5f;
			movement.Duration = movement.StepTo + 0.6f;
			movement.Yaw = [=](float at) { return angle * Smooth((at - LEAD) / time); };
			movement.Velocity = [](float) { return Vector3{}; };
			return movement;
		}
	}

	std::vector<MeshJoint> LocomotionRig() {
		const auto joint = [](const char *name, uint16_t parent, Vector3 at) {
			MeshJoint made;
			made.Name = name;
			made.Parent = parent;
			made.Rest = CFrame(at);
			return made;
		};
		std::vector<MeshJoint> rig{
			joint("Root", MeshJoint::NO_PARENT, {}),
			joint("Hips", ROOT, {0.0f, HIP_HEIGHT, 0.0f}),
			joint("Spine", HIPS, {0.0f, 0.4f, 0.0f}),
			joint("Chest", SPINE, {0.0f, 0.5f, 0.0f}),
			joint("Neck", CHEST, {0.0f, 0.75f, 0.0f}),
			joint("Head", NECK, {0.0f, 0.2f, 0.0f}),
			joint("LeftUpperArm", CHEST, {-0.75f, 0.55f, 0.0f}),
			joint("LeftLowerArm", LEFT_UPPER_ARM, {0.0f, -0.85f, 0.0f}),
			joint("LeftHand", LEFT_LOWER_ARM, {0.0f, -0.8f, 0.0f}),
			joint("RightUpperArm", CHEST, {0.75f, 0.55f, 0.0f}),
			joint("RightLowerArm", RIGHT_UPPER_ARM, {0.0f, -0.85f, 0.0f}),
			joint("RightHand", RIGHT_LOWER_ARM, {0.0f, -0.8f, 0.0f}),
			joint("LeftUpperLeg", HIPS, {-HIP_WIDTH, 0.0f, 0.0f}),
			joint("LeftLowerLeg", LEFT_UPPER_LEG, {0.0f, -THIGH, 0.0f}),
			joint("LeftFoot", LEFT_LOWER_LEG, {0.0f, -SHIN, 0.0f}),
			joint("RightUpperLeg", HIPS, {HIP_WIDTH, 0.0f, 0.0f}),
			joint("RightLowerLeg", RIGHT_UPPER_LEG, {0.0f, -THIGH, 0.0f}),
			joint("RightFoot", RIGHT_LOWER_LEG, {0.0f, -SHIN, 0.0f}),
		};
		const std::vector<CFrame> still(rig.size());
		std::vector<CFrame> placed(rig.size());
		PlaceJoints(rig, still, placed);
		for (size_t index = 0; index < rig.size(); index++)
			rig[index].InverseBind = placed[index].Inverse();
		return rig;
	}

	std::vector<LocomotionClip> MakeLocomotionSet() {
		const std::vector<MeshJoint> rig = LocomotionRig();
		std::vector<Movement> movements;
		{
			Movement idle;
			idle.Name = "Idle";
			idle.Duration = 4.0f;
			idle.Looped = true;
			idle.Steps = false;
			idle.Velocity = [](float) { return Vector3{}; };
			idle.Yaw = [](float) { return 0.0f; };
			movements.push_back(std::move(idle));
		}
		struct Pace {
			const char *Name;
			float Speed;
		};
		static constexpr std::array<Pace, 3> PACES{{{"Walk", 5.0f}, {"Jog", 10.0f}, {"Run", 16.0f}}};
		static constexpr std::array<const char *, 8> WAYS{
			"", "ForwardLeft", "Left", "BackLeft", "Back", "BackRight", "Right", "ForwardRight"
		};
		for (const auto &[name, speed] : PACES) {
			const std::string pace(name);
			for (size_t way = 0; way < WAYS.size(); way++)
				movements.push_back(
					Steady(pace + WAYS[way], speed, static_cast<float>(way) * PI * 0.25f, 0.0f)
				);
			for (const auto &[turn, rate] :
				 {std::pair{"Curve", PI * 0.5f}, std::pair{"Turn", PI}, std::pair{"Spin", PI * 1.5f}}) {
				movements.push_back(Steady(pace + turn + "Left", speed, 0.0f, rate));
				movements.push_back(Steady(pace + turn + "Right", speed, 0.0f, -rate));
			}
			movements.push_back(Start(pace + "Start", speed, 0.0f));
			movements.push_back(Start(pace + "StartLeft", speed, PI * 0.5f));
			movements.push_back(Start(pace + "StartRight", speed, -PI * 0.5f));
			movements.push_back(Start(pace + "StartAbout", speed, PI));
			movements.push_back(Stop(pace + "StopLeft", speed, false));
			movements.push_back(Stop(pace + "StopRight", speed, true));
			movements.push_back(Turn(pace + "CutLeft", speed, PI * 0.5f));
			movements.push_back(Turn(pace + "CutRight", speed, -PI * 0.5f));
			movements.push_back(Turn(pace + "CutAbout", speed, PI));
		}
		movements.push_back(Pivot("PivotLeft", PI * 0.5f));
		movements.push_back(Pivot("PivotRight", -PI * 0.5f));
		movements.push_back(Pivot("PivotAbout", PI));

		// Each clip comes from its own movement alone.
		std::vector<LocomotionClip> clips(movements.size());
		parallel::Jobs::For(
			movements.size(),
			1,
			[&](size_t begin, size_t end) {
				for (size_t index = begin; index < end; index++)
					clips[index] = Build(rig, movements[index]);
			},
			2
		);
		return clips;
	}
}
