#include "MotionMatching.hpp"

#include <engine/assets/PoseDatabase.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/RootMotion.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Intent.hpp>
#include <engine/scene/characters/MotionMatching.hpp>
#include <engine/scene/characters/Upright.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <numbers>
#include <string>
#include <unordered_map>
#include <vector>

namespace engine::game {
	namespace {
		using core::CFrame;
		using core::Vector3;

		// Frames either side of the one playing that are the same moment, in
		// seconds: jumping to them would only shuffle.
		constexpr float SAME_MOMENT = 0.2f;
		// Below this many metres a second a request is to stand still.
		constexpr float STANDING = 0.1f;
		// How long a body pushed at a wall keeps its walk.
		constexpr float STALL_SECONDS = 0.3f;

		// Decoded libraries, as a world resource that is never saved.
		struct MotionLibraries {
			struct Held {
				uint32_t Revision = 0;
				std::shared_ptr<const assets::PoseDatabase> Poses;
			};
			std::unordered_map<ecs::Entity, Held> Databases;
		};

		// What a rig is asked to do, and where it is.
		struct MovementRequest {
			CFrame Root;
			Vector3 Velocity;
			Vector3 Facing;
			// Planar speed the body really has, or negative when nobody knows.
			float RealSpeed = -1.0f;
		};

		Vector3 Level(const Vector3 &value) {
			return std::isfinite(value.X) && std::isfinite(value.Z) ? Vector3{value.X, 0.0f, value.Z}
																	: Vector3{};
		}

		float YawOf(const Vector3 &direction) {
			return std::atan2(-direction.X, -direction.Z);
		}

		Vector3 DirectionOf(float yaw) {
			return Vector3{-std::sin(yaw), 0.0f, -std::cos(yaw)};
		}

		float WrappedAngle(float angle) {
			return std::remainder(angle, 2.0f * std::numbers::pi_v<float>);
		}

		// The movement asked of the character round `rig`.
		bool CharacterRequest(const ecs::Store &store, ecs::Entity rig, MovementRequest &out) {
			for (ecs::Entity walk = rig; walk != ecs::NULL_ENTITY; walk = store.ParentOf(walk)) {
				const scene::Character *character = store.Get<scene::Character>(walk);
				if (character == nullptr) continue;
				const scene::Humanoid *humanoid = store.Get<scene::Humanoid>(character->Humanoid);
				if (humanoid == nullptr || !humanoid->Enabled || scene::IsDead(*humanoid)) return false;
				const ecs::Entity body =
					humanoid->RootPart == ecs::NULL_ENTITY ? character->Humanoid : humanoid->RootPart;
				const scene::Transform *placed = store.Get<scene::Transform>(body);
				if (placed == nullptr) return false;
				out.Root = placed->Frame;
				// All of it is said as if its own up were +Y, as its controller is told.
				const bool own = scene::HasOwnUp(store, scene::WorldGravityOf(store), body);
				const CFrame upright = own ? scene::UprightOf(placed->Frame.UpVector()) : CFrame();
				const auto level = [&](const Vector3 &way) {
					return Level(own ? scene::IntoUpright(upright, way) : way);
				};
				if (own)
					out.Root =
						CFrame(placed->Frame.Position) * (upright.Inverse() * placed->Frame.RotationOnly());
				out.Velocity = level(humanoid->MoveDirection) * humanoid->WalkSpeed;
				const scene::CharacterIntent *intent = store.Get<scene::CharacterIntent>(character->Humanoid);
				if (intent != nullptr) out.Facing = level(intent->FacingDirection);
				if (out.Facing.Magnitude() < 1e-3f && humanoid->AutoRotate) out.Facing = out.Velocity;
				if (const scene::Motion *motion = store.Get<scene::Motion>(body))
					out.RealSpeed = level(motion->Linear).Magnitude();
				return true;
			}
			return false;
		}

		// A critically damped approach of one velocity to another, and the
		// ground it covers on the way.
		struct VelocityPath {
			Vector3 Goal, Offset, Slope;
			float Rate = 1.0f;

			VelocityPath(
				const Vector3 &velocity, const Vector3 &acceleration, const Vector3 &goal, float rate
			)
				: Goal(goal), Offset(velocity - goal), Slope(acceleration + (velocity - goal) * rate),
				  Rate(rate) {}

			Vector3 VelocityAt(float time) const {
				return Goal + (Offset + Slope * time) * std::exp(-Rate * time);
			}
			Vector3 AccelerationAt(float time) const {
				return (Slope - (Offset + Slope * time) * Rate) * std::exp(-Rate * time);
			}
			Vector3 TravelAt(float time) const {
				const float decay = std::exp(-Rate * time);
				const float inverse = 1.0f / Rate;
				return Goal * time + Offset * ((1.0f - decay) * inverse) +
					   Slope * (((1.0f - decay) * inverse - time * decay) * inverse);
			}
		};

		// The rate at which a critically damped approach covers half its way in
		// `seconds`: the root of (1 + x) e^-x = 1/2 over that time.
		float RateFor(float seconds) {
			return 1.6783469f / std::max(seconds, 0.01f);
		}

		// The clip instance a library's clip plays, a child of the database.
		ecs::Entity ClipChild(const ecs::Store &store, ecs::Entity database, const std::string &name) {
			ecs::Entity found = ecs::NULL_ENTITY;
			store.EachChild(database, [&](ecs::Entity child) {
				if (found == ecs::NULL_ENTITY && store.Get<scene::AnimationClip>(child) != nullptr &&
					store.InstanceNameOf(child).Text() == name)
					found = child;
			});
			return found;
		}

		bool MatchOne(ecs::Store &store, ecs::Entity entity, float delta) {
			const scene::MotionMatcher matcher = *store.Get<scene::MotionMatcher>(entity);
			const assets::PoseDatabase *library = PoseDatabaseOf(store, matcher.Database);
			if (library == nullptr || library->FrameCount() == 0) return false;
			const ecs::Entity animator = scene::AnimatorOfTrack(store, entity);
			const ecs::Entity rig = scene::RigFor(store, animator);
			const scene::Skeleton *skeleton = store.Get<scene::Skeleton>(rig);
			if (skeleton == nullptr || !(skeleton->PoseScale > 0.0f) || !std::isfinite(skeleton->PoseScale))
				return false;

			MovementRequest request;
			if (!matcher.FollowCharacter || !CharacterRequest(store, rig, request)) {
				const scene::Transform *placed = store.Get<scene::Transform>(rig);
				if (placed != nullptr) request.Root = placed->Frame;
				request.Velocity = Level(matcher.DesiredVelocity);
				request.Facing = Level(matcher.DesiredFacing);
			}
			const Vector3 look = Level(request.Root.VectorToWorldSpace(Vector3{0.0f, 0.0f, -1.0f}));
			const float yaw = look.Magnitude() > 1e-3f ? YawOf(look) : 0.0f;
			const float goalYaw = request.Facing.Magnitude() > 1e-3f ? YawOf(request.Facing) : yaw;

			const scene::MotionMatcherState *held = store.Get<scene::MotionMatcherState>(entity);
			scene::MotionMatcherState state = held != nullptr ? *held : scene::MotionMatcherState{};

			// Legs stop when the body does, though the stick is still pushed.
			const float asked = request.Velocity.Magnitude();
			state.Stalled = request.RealSpeed >= 0.0f && asked > STANDING && request.RealSpeed < asked * 0.25f
								? state.Stalled + delta
								: 0.0f;
			const Vector3 goal = asked <= STANDING ? Vector3{}
								 : state.Stalled > STALL_SECONDS
									 ? request.Velocity * (request.RealSpeed / asked)
									 : request.Velocity;
			const float rate = RateFor(matcher.Responsiveness);
			const VelocityPath step(state.Velocity, state.Acceleration, goal, rate);
			state.Velocity = step.VelocityAt(delta);
			state.Acceleration = step.AccelerationAt(delta);

			const scene::AnimationTrack &track = *store.Get<scene::AnimationTrack>(entity);
			uint32_t current = assets::PoseMatch::NONE;
			if (track.Clip != ecs::NULL_ENTITY && store.Alive(track.Clip)) {
				const uint32_t clip = library->ClipNamed(store.InstanceNameOf(track.Clip).Text());
				if (clip != assets::PoseMatch::NONE) current = library->FrameAt(clip, track.TimePosition);
			}
			const bool ending = current == assets::PoseMatch::NONE || !library->Searchable(current);
			state.Countdown -= delta;
			if (!ending && state.Countdown > 0.0f && state.DatabaseRevision != 0) {
				store.Set(entity, state);
				return false;
			}
			state.Countdown = std::max(matcher.SearchInterval, 0.0f);

			// The path ahead, in the root's own planar frame and the clips' size.
			const VelocityPath path(state.Velocity, state.Acceleration, goal, rate);
			const CFrame planar = CFrame::FromAxisAngle(Vector3::YAxis, yaw);
			const float size = 1.0f / skeleton->PoseScale;
			const float turn = WrappedAngle(goalYaw - yaw);
			assets::PoseTrajectory ahead;
			for (size_t point = 0; point < ahead.Position.size(); point++) {
				const float time = library->Settings().Horizon[point];
				const float left = turn * (1.0f + rate * time) * std::exp(-rate * time);
				ahead.Position[point] = planar.VectorToObjectSpace(path.TravelAt(time)) * size;
				ahead.Facing[point] = DirectionOf(turn - left);
			}

			const auto query = library->Query(current == assets::PoseMatch::NONE ? 0u : current, ahead);
			assets::PoseMatch best;
			uint32_t skipFirst = 0, skipLast = 0;
			if (!ending) {
				best.Frame = current;
				best.Cost = library->CostOf(query, current) *
							(1.0f - std::clamp(matcher.ChangeThreshold, 0.0f, 1.0f));
				const auto near =
					static_cast<uint32_t>(std::lround(SAME_MOMENT * library->Settings().SampleRate));
				const assets::PoseDatabaseClip &clip = library->Clips()[library->ClipOf(current)];
				skipFirst = std::max(clip.FirstFrame, current > near ? current - near : 0u);
				skipLast = std::min(clip.FirstFrame + clip.FrameCount, current + near + 1);
			}
			const assets::PoseMatch found = library->Search(query, best, skipFirst, skipLast);
			state.Searches++;
			state.Compared = found.Compared;
			state.Cost = found.Cost;
			state.Frame = found.Frame;
			state.DatabaseRevision = store.Get<scene::MotionDatabase>(matcher.Database)->Revision;
			if (found.Frame == assets::PoseMatch::NONE || found.Frame == current) {
				store.Set(entity, state);
				return false;
			}

			const assets::PoseDatabaseClip &chosen = library->Clips()[library->ClipOf(found.Frame)];
			const ecs::Entity clip = ClipChild(store, matcher.Database, chosen.Name);
			if (clip == ecs::NULL_ENTITY) {
				store.Set(entity, state);
				return false;
			}
			state.Jumps++;
			scene::AnimationTrack next = track;
			if (next.Clip != ecs::NULL_ENTITY) scene::RequestTransition(next, matcher.TransitionTime);
			next.Clip = clip;
			next.TimePosition = library->TimeOf(found.Frame);
			next.Looped = chosen.Looped;
			next.LoopCount = 0;
			const scene::Animator *driver = store.Get<scene::Animator>(animator);
			next.InPlace = driver == nullptr || !driver->RootMotion;
			store.Set(entity, state);
			store.Set(entity, next);
			return true;
		}
	}

	void RegisterMotionLibraries() {
		ecs::Components::Register<MotionLibraries>(
			"game.MotionLibraries",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *libraries = static_cast<MotionLibraries *>(destination);
				for (size_t index = 0; index < count; index++)
					libraries[index].Databases.clear();
			}
		);
	}

	const assets::PoseDatabase *PoseDatabaseOf(ecs::Store &store, ecs::Entity database) {
		const scene::MotionDatabase *row =
			store.Alive(database) ? store.Get<scene::MotionDatabase>(database) : nullptr;
		if (row == nullptr || row->Data.empty()) return nullptr;
		if (store.Resource<MotionLibraries>() == nullptr) store.SetResource(MotionLibraries{});
		MotionLibraries::Held &held = store.ResourceMutable<MotionLibraries>()->Databases[database];
		row = store.Get<scene::MotionDatabase>(database);
		if (held.Revision != row->Revision || held.Revision == 0) {
			held.Revision = std::max(row->Revision, 1u);
			held.Poses.reset();
			core::ByteReader reader(row->Data);
			auto decoded = std::make_shared<assets::PoseDatabase>();
			if (assets::PoseDatabase::Read(reader, *decoded) && reader.AtEnd())
				held.Poses = std::move(decoded);
		}
		return held.Poses.get();
	}

	size_t MatchMotion(ecs::Store &store) {
		const float delta = static_cast<float>(store.Time().Delta);
		if (!(delta > 0.0f) || !std::isfinite(delta)) return 0;
		std::vector<ecs::Entity> playing;
		const bool replica = store.AdoptOnly();
		store.Query<const scene::MotionMatcher, const scene::AnimationTrack>()
			.Without<scene::Unpresented, scene::Suspended>()
			.Each([&](ecs::Entity entity, const scene::MotionMatcher &, const scene::AnimationTrack &track) {
				if (track.Playing && !track.Stopping &&
					(!replica || scene::LocalAnimationTrack(store, entity)))
					playing.push_back(entity);
			});
		if (MotionLibraries *libraries = store.ResourceMutable<MotionLibraries>())
			std::erase_if(libraries->Databases, [&](const auto &entry) {
				return !store.Alive(entry.first) || store.Get<scene::MotionDatabase>(entry.first) == nullptr;
			});
		size_t jumps = 0;
		for (const ecs::Entity entity : playing)
			if (MatchOne(store, entity, delta)) jumps++;
		// The clock needs the length of a clip nobody played until now.
		if (jumps > 0) (void)RefreshClipTimelines(store);
		core::FrameGraph::Count(
			"motion matchers", core::ProfileCategory::Animation, static_cast<double>(playing.size())
		);
		return jumps;
	}

	void RegisterMotionMatchingSystem(ecs::Scheduler &scheduler) {
		// A client that runs one script registers no game classes, and the system
		// asks for this resource on every tick.
		RegisterMotionLibraries();
		if (scheduler.HasSystem("animation.motion-matching", ecs::Phase::PreSimulation)) return;
		scheduler.Add(
			"animation.motion-matching",
			ecs::Phase::PreSimulation,
			[](ecs::Store &store) { (void)MatchMotion(store); },
			ecs::SystemOrder{{}, {}, {}, {"character.step", "character.animate", "animation.root-motion"}}
		);
		scheduler.SetCategory("animation.motion-matching", core::ProfileCategory::Animation);
	}
}
