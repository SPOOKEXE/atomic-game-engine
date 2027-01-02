#include "../PropertyTags.hpp"
#include "../characters/BakedBytes.hpp"
#include "ChainFrames.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/core/math/Kinematics.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/AnimatorSamples.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Faces.hpp>
#include <engine/scene/deform/FootLock.hpp>
#include <engine/scene/meshes/Skinning.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace engine::scene {
	namespace {
		namespace kin = core::math::kinematics;
		using core::CFrame;
		using core::Vector3;

		constexpr double LONGEST_FOOT_STEP = 0.25;
		// Below this many metres a second a clip is not going anywhere, and has
		// no stride to fit.
		constexpr float CLIP_STANDING = 0.5f;
		// The least and most a stride is fitted by.
		constexpr float SHORTEST_STRIDE = 0.5f, LONGEST_STRIDE = 1.5f;
		// Seconds for the fitted stride to cover half a change of speed.
		constexpr double STRIDE_HALF = 0.05;
		// A ball this far off its height in the rig's rest pose, in metres, is in
		// the air whatever its curve says: a transition is still bringing it down.
		constexpr float LANDED_HEIGHT = 0.12f;
		// How high a foot left behind steps, by how far it has to go, and at most.
		constexpr float STEP_LIFT = 0.3f, HIGHEST_STEP = 0.35f;
		// Faster than anything walks: the body was put somewhere else.
		constexpr float PLACED_SPEED = 200.0f;

		const std::array<core::Name, 2> &FootNames() {
			static const std::array<core::Name, 2> names{core::Name("LeftFoot"), core::Name("RightFoot")};
			return names;
		}

		bool FiniteAt(const Vector3 &point) {
			return std::isfinite(point.X) && std::isfinite(point.Y) && std::isfinite(point.Z);
		}

		// One minus smoothstep's smoother sibling: 1 at the start, 0 at the
		// end, still at both.
		float LeftOf(float share) {
			const float t = std::clamp(share, 0.0f, 1.0f);
			return 1.0f - t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
		}

		ecs::Entity BoneCalled(const ecs::Store &store, ecs::Entity rig, core::Name name) {
			ecs::Entity found = ecs::NULL_ENTITY;
			store.EachDescendant(rig, [&](ecs::Entity entity) {
				if (found == ecs::NULL_ENTITY && store.Has<Bone>(entity) &&
					store.InstanceNameOf(entity) == name)
					found = entity;
			});
			return found;
		}

		// How high a foot's ball is over the rig's origin in the rest pose, which
		// stands on the floor.
		float StandingHeight(const ecs::Store &store, ecs::Entity rig, ecs::Entity foot, Vector3 ball) {
			for (ecs::Entity walk = foot; walk != rig && walk != ecs::NULL_ENTITY;
				 walk = store.ParentOf(walk))
				if (const Bone *bone = store.Get<Bone>(walk)) ball = bone->Rest.PointToWorldSpace(ball);
			return ball.Y;
		}

		// What the character round a rig stands on, or null.
		ecs::Entity GroundUnder(const ecs::Store &store, ecs::Entity rig) {
			for (ecs::Entity walk = rig; walk != ecs::NULL_ENTITY; walk = store.ParentOf(walk))
				if (const Character *character = store.Get<Character>(walk)) {
					const Humanoid *humanoid = store.Get<Humanoid>(character->Humanoid);
					if (humanoid == nullptr || !store.Alive(humanoid->GroundEntity) ||
						!store.Has<Transform>(humanoid->GroundEntity))
						return ecs::NULL_ENTITY;
					return humanoid->GroundEntity;
				}
			return ecs::NULL_ENTITY;
		}

		// The held point in the world, or nothing when its ground is gone.
		std::optional<Vector3> AnchorOf(const ecs::Store &store, const FootLockFoot &foot) {
			if (foot.Ground == ecs::NULL_ENTITY) return foot.Anchor;
			const Transform *ground = store.Alive(foot.Ground) ? store.Get<Transform>(foot.Ground) : nullptr;
			if (ground == nullptr) return std::nullopt;
			return ground->Frame.PointToWorldSpace(foot.Anchor);
		}

		// Bends a leg so its foot joint reaches `target`, keeping the foot's turn.
		void BendLeg(
			ecs::Store &store,
			const std::array<ecs::Entity, 3> &chain,
			ChainFrames &frames,
			const std::array<CFrame, 3> &worlds,
			const Vector3 &target
		) {
			const kin::TwoBoneResult bent = kin::TwoBone(
				worlds[0].Position, worlds[1].Position, worlds[2].Position, target, std::nullopt
			);
			std::vector<CFrame> solved =
				kin::Aim(worlds, std::vector<Vector3>{worlds[0].Position, bent.Mid, bent.Tip});
			solved[2] = CFrame(bent.Tip, worlds[2].Rotation());
			for (size_t joint = 0; joint < chain.size(); joint++) {
				// Asked again, because the bones above have just turned.
				const CFrame parent = frames.Parent(joint);
				const CFrame pose = frames.Rest(joint).Inverse() * parent.Inverse() * solved[joint];
				frames.SetPose(joint, pose);
				store.GetMutable<Bone>(chain[joint])->Transform = pose;
			}
		}

		void WriteControllers(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *rows = static_cast<const FootLockController *>(source);
			for (size_t index = 0; index < count; index++) {
				const FootLockController &row = rows[index];
				writer.WriteUInt64(row.LeftFoot.Id);
				writer.WriteUInt64(row.RightFoot.Id);
				writer.WriteName(row.LeftContact);
				writer.WriteName(row.RightContact);
				for (const float value :
					 {row.BallOffset.X,
					  row.BallOffset.Y,
					  row.BallOffset.Z,
					  row.ReleaseDistance,
					  row.BlendTime,
					  row.StrideWarp,
					  row.Weight})
					writer.WriteFloat(value);
				writer.WriteUInt8(row.LockFeet ? 1u : 0u);
				writer.WriteUInt8(row.Enabled ? 1u : 0u);
			}
		}

		void ReadControllers(core::ByteReader &reader, void *destination, size_t count) {
			auto *rows = static_cast<FootLockController *>(destination);
			for (size_t index = 0; index < count; index++) {
				FootLockController row;
				row.LeftFoot = ecs::Entity{reader.ReadUInt64()};
				row.RightFoot = ecs::Entity{reader.ReadUInt64()};
				row.LeftContact = reader.ReadName();
				row.RightContact = reader.ReadName();
				for (float *value :
					 {&row.BallOffset.X,
					  &row.BallOffset.Y,
					  &row.BallOffset.Z,
					  &row.ReleaseDistance,
					  &row.BlendTime,
					  &row.StrideWarp,
					  &row.Weight}) {
					*value = reader.ReadFloat();
					if (!std::isfinite(*value)) reader.Fail();
				}
				row.LockFeet = reader.ReadUInt8() != 0;
				row.Enabled = reader.ReadUInt8() != 0;
				rows[index] = reader.Failed() ? FootLockController{} : row;
			}
		}
	}

	bool SolveFootLock(ecs::Store &store, ecs::Entity controller) {
		const FootLockController *settings = store.Get<FootLockController>(controller);
		if (settings == nullptr || !settings->Enabled) return false;
		const FootLockController row = *settings;
		const ecs::Entity animator = AnimatorOver(store, controller);
		const ecs::Entity rig = RigFor(store, animator);
		const Skeleton *skeleton = store.Get<Skeleton>(rig);
		const AnimatorSample *sample = AnimatorSampleOf(store, animator);
		if (skeleton == nullptr || sample == nullptr || !(skeleton->PoseScale > 0.0f)) return false;
		// A pose an editor previews is not the rig's, and nothing walks in it.
		if (const AnimationPreview *preview = store.Resource<AnimationPreview>();
			preview != nullptr && !preview->Poses.empty())
			return false;
		const float scale = skeleton->PoseScale;
		const Transform *placed = store.Get<Transform>(rig);
		const CFrame frame = placed != nullptr ? placed->Frame : CFrame();
		if (!FiniteAt(frame.Position)) return false;

		if (store.Resource<FootLocks>() == nullptr) store.SetResource(FootLocks{});
		FootLockState state = store.ResourceMutable<FootLocks>()->Controllers[controller];
		const double elapsed = store.Time().Elapsed;
		const float delta =
			state.Started ? static_cast<float>(std::clamp(elapsed - state.Elapsed, 0.0, LONGEST_FOOT_STEP))
						  : 0.0f;

		// The stride: how fast the body goes over how fast the clips think it does.
		const Vector3 clip = frame.VectorToWorldSpace(sample->RootVelocity);
		const Vector3 level{clip.X, 0.0f, clip.Z};
		const float pace = level.Magnitude();
		if (delta > 0.0f) {
			const Vector3 moved = frame.Position - state.Place;
			const float speed = Vector3{moved.X, 0.0f, moved.Z}.Magnitude() / delta;
			if (moved.Magnitude() / delta > PLACED_SPEED) state.Feet = {};
			const float wanted = pace > CLIP_STANDING * scale && speed <= PLACED_SPEED
									 ? std::clamp(speed / pace, SHORTEST_STRIDE, LONGEST_STRIDE)
									 : 1.0f;
			state.Stride =
				wanted + (state.Stride - wanted) *
							 static_cast<float>(std::exp2(-static_cast<double>(delta) / STRIDE_HALF));
		}
		const Vector3 along = pace > 1e-3f ? level * (1.0f / pace) : Vector3{};
		const float stretch = (state.Stride - 1.0f) * std::clamp(row.StrideWarp, 0.0f, 1.0f);
		const float weight = std::clamp(row.Weight, 0.0f, 1.0f);
		const bool first = !state.Started;
		state.Started = true;
		state.Place = frame.Position;
		state.Elapsed = elapsed;

		const std::array<ecs::Entity, 2> named{row.LeftFoot, row.RightFoot};
		const std::array<core::Name, 2> curves{row.LeftContact, row.RightContact};
		bool solved = false;
		for (size_t side = 0; side < named.size(); side++) {
			ecs::Entity &known = state.Bones[side];
			if (named[side] != ecs::NULL_ENTITY)
				known = named[side];
			else if (!store.Alive(known) || store.Get<Bone>(known) == nullptr)
				known = BoneCalled(store, rig, FootNames()[side]);
			const ecs::Entity knee = store.Alive(known) ? store.ParentOf(known) : ecs::NULL_ENTITY;
			const ecs::Entity hip = knee != ecs::NULL_ENTITY ? store.ParentOf(knee) : ecs::NULL_ENTITY;
			const std::array<ecs::Entity, 3> chain{hip, knee, known};
			if (std::ranges::any_of(chain, [&](ecs::Entity bone) {
					return bone == ecs::NULL_ENTITY || store.Get<Bone>(bone) == nullptr;
				}))
				continue;
			ChainFrames frames(store, chain, nullptr);
			const std::array<CFrame, 3> worlds{frames.World(0), frames.World(1), frames.World(2)};
			const Vector3 posed = worlds[2].PointToWorldSpace(row.BallOffset * scale);
			if (!FiniteAt(posed) || !FiniteAt(worlds[0].Position)) continue;
			const Vector3 strode = posed + along * ((posed - worlds[0].Position).Dot(along) * stretch);

			FootLockFoot &foot = state.Feet[side];
			const AnimatorCurve *contact = sample->Find(curves[side]);
			const bool planted = contact != nullptr && contact->Now > 0.5f;
			// What is left of the way from where the foot let go.
			const auto carried = [&] {
				const float t =
					row.BlendTime > 0.0f ? std::clamp(foot.Since / row.BlendTime, 0.0f, 1.0f) : 1.0f;
				const float arc = 16.0f * t * t * (1.0f - t) * (1.0f - t);
				return foot.Residual * LeftOf(t) +
					   frame.VectorToWorldSpace(Vector3{0.0f, foot.Lift * arc, 0.0f});
			};
			// Where the ball goes when nothing holds it. A transition may take a
			// foot through the floor, which clips that say when feet are planted
			// never do.
			const float standing = StandingHeight(store, rig, known, row.BallOffset * scale);
			const auto free = [&] {
				const Vector3 ball = strode + carried();
				Vector3 local = frame.PointToObjectSpace(ball);
				if (contact == nullptr || local.Y >= standing) return ball;
				local.Y = standing;
				return frame.PointToWorldSpace(local);
			};
			const float leg = (worlds[1].Position - worlds[0].Position).Magnitude() +
							  (worlds[2].Position - worlds[1].Position).Magnitude();
			std::optional<Vector3> anchor = foot.Held ? AnchorOf(store, foot) : std::nullopt;
			if (delta > 0.0f || first) {
				foot.Since += delta;
				// Past the release distance, or farther than the leg is long.
				const bool strained =
					anchor && ((*anchor - strode).Magnitude() > std::max(row.ReleaseDistance, 0.0f) * scale ||
							   (worlds[2].Position + (*anchor - posed) - worlds[0].Position).Magnitude() >
								   leg + 0.02f * scale);
				const bool landed = frame.PointToObjectSpace(free()).Y - standing <= LANDED_HEIGHT * scale;
				if (foot.Held && (!anchor || !planted || strained || !row.LockFeet)) {
					foot.Held = false;
					foot.Spent = strained;
					foot.Residual = (anchor ? *anchor : foot.Drawn) - strode;
					foot.Lift = strained
									? std::min(foot.Residual.Magnitude() * STEP_LIFT, HIGHEST_STEP * scale)
									: 0.0f;
					foot.Since = 0.0f;
				}
				if (!planted || foot.Since >= row.BlendTime) foot.Spent = false;
				if (!foot.Held && planted && landed && !foot.Spent && row.LockFeet) {
					// Caught where it is drawn, so catching never moves it.
					const Vector3 here = free();
					foot.Held = true;
					foot.Ground = GroundUnder(store, rig);
					foot.Anchor = foot.Ground == ecs::NULL_ENTITY
									  ? here
									  : store.Get<Transform>(foot.Ground)->Frame.PointToObjectSpace(here);
					anchor = here;
				}
			}
			const Vector3 wanted = foot.Held && anchor ? *anchor : free();
			foot.Drawn = wanted;
			const Vector3 push = (wanted - posed) * weight;
			if (push.MagnitudeSquared() > 1e-10f)
				BendLeg(store, chain, frames, worlds, worlds[2].Position + push);
			solved = true;
		}
		store.ResourceMutable<FootLocks>()->Controllers[controller] = state;
		return solved;
	}

	size_t SolveFootLocks(ecs::Store &store) {
		std::vector<ecs::Entity> controllers;
		store.Query<const FootLockController>().Without<Unpresented>().Each(
			[&](ecs::Entity entity, const FootLockController &row) {
				if (row.Enabled) controllers.push_back(entity);
			}
		);
		if (FootLocks *locks = store.ResourceMutable<FootLocks>())
			std::erase_if(locks->Controllers, [&](const auto &entry) {
				return !store.Alive(entry.first) || store.Get<FootLockController>(entry.first) == nullptr;
			});
		if (controllers.empty()) return 0;
		ENGINE_PROFILE_CAT("lock feet", core::ProfileCategory::Bones);
		std::ranges::sort(controllers, {}, &ecs::Entity::Id);
		size_t solved = 0;
		for (const ecs::Entity controller : controllers)
			if (SolveFootLock(store, controller)) solved++;
		ENGINE_DELTA("scene.bones.feet.lock");
		core::FrameGraph::Count("feet locked", core::ProfileCategory::Bones, static_cast<double>(solved));
		return solved;
	}

	void MoveFootLocks(ecs::Store &store, const core::Vector3 &delta) {
		FootLocks *locks = store.ResourceMutable<FootLocks>();
		if (locks == nullptr) return;
		for (auto &[controller, state] : locks->Controllers) {
			state.Place = state.Place + delta;
			for (FootLockFoot &foot : state.Feet) {
				foot.Drawn = foot.Drawn + delta;
				if (foot.Ground == ecs::NULL_ENTITY) foot.Anchor = foot.Anchor + delta;
			}
		}
	}

	const FootLockState *FootLockStateOf(const ecs::Store &store, ecs::Entity controller) {
		const FootLocks *locks = store.Resource<FootLocks>();
		if (locks == nullptr) return nullptr;
		const auto found = locks->Controllers.find(controller);
		return found == locks->Controllers.end() ? nullptr : &found->second;
	}

	void RegisterFootLockComponents() {
		ecs::Components::Register<FootLockController>(
			"scene.FootLockController", WriteControllers, ReadControllers
		);
		detail::RegisterUnsavedRow<FootLocks>("scene.FootLocks");
	}

	void RegisterFootLockClasses(ecs::ClassId instance) {
		using Classes = ecs::Classes;
		const ecs::ClassId feet = Classes::Register(
			"FootLockController", instance, std::array{ecs::Components::Of<FootLockController>()}
		);
		Classes::Property<&FootLockController::LeftFoot>(feet, "LeftFoot");
		Classes::Property<&FootLockController::RightFoot>(feet, "RightFoot");
		Classes::Property<&FootLockController::LeftContact>(feet, "LeftContact");
		Classes::Property<&FootLockController::RightContact>(feet, "RightContact");
		Classes::Property<&FootLockController::BallOffset>(feet, "BallOffset");
		Classes::ClampedProperty<&FootLockController::ReleaseDistance, 0.0f, 100.0f>(feet, "ReleaseDistance");
		Classes::ClampedProperty<&FootLockController::BlendTime, 0.0f, 2.0f>(feet, "BlendTime");
		Classes::ClampedProperty<&FootLockController::StrideWarp, 0.0f, 1.0f>(feet, "StrideWarp");
		Classes::ClampedProperty<&FootLockController::Weight, 0.0f, 1.0f>(feet, "Weight");
		Classes::Property<&FootLockController::LockFeet>(feet, "LockFeet");
		Classes::Property<&FootLockController::Enabled>(feet, "Enabled");
		TagDeclaredProperties(feet, core::Name("Animation"));
		constexpr ecs::PropertyDoc DOCS[] = {
			{"LeftFoot", "The left foot's Bone; none finds the one called LeftFoot."},
			{"RightFoot", "The right foot's Bone; none finds the one called RightFoot."},
			{"LeftContact", "The clip curve that is 1 while the left foot is planted."},
			{"RightContact", "The clip curve that is 1 while the right foot is planted."},
			{"BallOffset", "The point that stays put, in the foot bone's own frame, before the rig's scale."},
			{"ReleaseDistance", "How far the clip may pull a held foot, in metres, before it lets go."},
			{"BlendTime", "Seconds a foot takes to move on after it lets go."},
			{"StrideWarp", "How much of the stride is fitted to the body's real speed, 0 to 1."},
			{"Weight", "Blend from the clip's legs, 0, to the corrected ones, 1."},
			{"LockFeet", "Whether planted feet are held where they came down."},
			{"Enabled", "Whether the legs are corrected at all."},
		};
		Classes::Document(feet, DOCS);
	}
}
