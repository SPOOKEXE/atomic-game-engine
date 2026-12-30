#include <engine/assets/AnimationPose.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/MembershipJournal.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/presentation/Animation.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/UpdateCadence.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/AnimatorSamples.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Fidelity.hpp>
#include <engine/scene/characters/RootMotion.hpp>
#include <engine/scene/meshes/Skinning.hpp>

#include <glm/geometric.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <vector>

namespace engine::render {
	namespace {
		constexpr size_t PRIORITIES = static_cast<size_t>(scene::AnimationPriority::Override) + 1;

		struct PlayingTrack {
			const scene::AnimationTrack *State = nullptr;
			const assets::PlayableClip *Clip = nullptr;
			// Joints the track reaches, or null for every joint.
			const scene::AnimationJointMask *Mask = nullptr;
			// A track this client loaded itself (`scene::LocalAnimationTrack`).
			bool Local = false;
			ecs::Entity Entity;
			// `ClipTime` now, and the state's weight held to 0..1: the same for
			// every joint, so worked out once.
			float Time = 0.0f;
			float Weight = 0.0f;
		};

		// A track's compiled mask against `rig`, rebuilt when the mask's
		// revision or the rig changes, or null when the track has none.
		const scene::AnimationJointMask *
		CompiledTrackMask(ecs::Store &store, ecs::Entity track, ecs::Entity rig) {
			const scene::AnimationTrackLayer *layer = store.Get<scene::AnimationTrackLayer>(track);
			if (layer == nullptr || layer->Mask.empty()) {
				return nullptr;
			}
			if (!store.HasResource<AnimationCatalogue>()) {
				store.SetResource(AnimationCatalogue{});
			}
			auto &masks = store.ResourceMutable<AnimationCatalogue>()->Masks;
			const auto found = masks.find(track);
			if (found != masks.end() && found->second.Revision == layer->MaskRevision &&
				found->second.Rig == rig) {
				return &found->second.Joints;
			}
			store.ResourceMutable<AnimationCatalogue>()->Revision++;
			AnimationCatalogue::CompiledMask &compiled = masks[track];
			compiled.Revision = layer->MaskRevision;
			compiled.Rig = rig;
			// A name that no longer resolves leaves the track reaching nothing,
			// which is visible, rather than everything, which is not.
			compiled.Joints = scene::CompileAnimationMask(store, rig, layer->Mask, layer->MaskDescendants)
								  .value_or(scene::AnimationJointMask{});
			return &compiled.Joints;
		}

		const scene::UpdateCadence *
		PolicyFor(const ecs::Store &store, ecs::Entity animator, ecs::Entity rig) {
			if (const auto *policy = store.Get<scene::UpdateCadence>(animator)) return policy;
			for (ecs::Entity walk = rig; walk != ecs::NULL_ENTITY; walk = store.ParentOf(walk)) {
				if (const auto *policy = store.Get<scene::UpdateCadence>(walk)) return policy;
			}
			return nullptr;
		}

		// Whether `walk` is a roster member, has a player as its network owner,
		// or is a `player` (`scene::PlayerOwning`).
		bool OwnsAsPlayer(const ecs::Store &store, ecs::Entity walk, ecs::ClassId player) {
			const auto *owner = store.Get<scene::NetworkOwner>(walk);
			return store.Has<scene::RosterMember>(walk) ||
				   (owner != nullptr && owner->Player != ecs::NULL_ENTITY) ||
				   (player.IsValid() && store.IsA(walk, player));
		}

		// Whether `subject` or an ancestor `OwnsAsPlayer`, in one walk up:
		// every character animator asks this every frame.
		bool PlayerOwned(const ecs::Store &store, ecs::Entity subject, ecs::ClassId player) {
			for (ecs::Entity walk = subject; walk != ecs::NULL_ENTITY; walk = store.ParentOf(walk)) {
				if (OwnsAsPlayer(store, walk, player)) return true;
			}
			return false;
		}

		// `PlayerOwned` of `animator`, `rig` or `owner` (null for none). An
		// animator inside its character, the usual case, reaches the rig's and
		// the owner's whole chains on its own walk, so either is walked again
		// only when it sits off that walk.
		bool PlayerOwnedAny(
			const ecs::Store &store,
			ecs::Entity animator,
			ecs::Entity rig,
			ecs::Entity owner,
			ecs::ClassId player
		) {
			bool passedRig = false;
			bool passedOwner = owner == ecs::NULL_ENTITY;
			for (ecs::Entity walk = animator; walk != ecs::NULL_ENTITY; walk = store.ParentOf(walk)) {
				if (OwnsAsPlayer(store, walk, player)) return true;
				passedRig = passedRig || walk == rig;
				passedOwner = passedOwner || walk == owner;
			}
			return (!passedRig && PlayerOwned(store, rig, player)) ||
				   (!passedOwner && PlayerOwned(store, owner, player));
		}

		// The tracks under `animator` and the bones under `rig`, walked again
		// only when a track, a bone or a parent came, went or moved. Null when the
		// parent column has escaped and a kept answer cannot be trusted.
		const AnimationCatalogue::AnimatorMembers *
		MembersOf(ecs::Store &store, AnimationCatalogue &catalogue, ecs::Entity animator, ecs::Entity rig) {
			const ecs::ComponentId parents = ecs::Components::Of<ecs::Hierarchy>();
			if (store.ComponentMutationEscaped(parents)) return nullptr;
			static const std::array subjects{
				ecs::Components::Of<scene::AnimationTrack>(), ecs::Components::Of<scene::Bone>()
			};
			const uint64_t layout = ecs::MembershipStamp(store, subjects).Value();
			const uint64_t parentVersion = store.ComponentMutationVersion(parents);
			if (catalogue.MembersStore != store.Identity() || catalogue.MembersLayout != layout ||
				catalogue.MembersParents != parentVersion) {
				catalogue.Members.clear();
				catalogue.MembersStore = store.Identity();
				catalogue.MembersLayout = layout;
				catalogue.MembersParents = parentVersion;
			}
			AnimationCatalogue::AnimatorMembers &members = catalogue.Members[animator];
			if (members.Rig == rig && rig != ecs::NULL_ENTITY) return &members;
			members.Rig = rig;
			members.Tracks.clear();
			members.Bones.clear();
			store.EachDescendant(animator, [&](ecs::Entity entity) {
				if (store.Has<scene::AnimationTrack>(entity)) members.Tracks.push_back(entity);
			});
			store.EachDescendant(rig, [&](ecs::Entity entity) {
				if (store.Has<scene::Bone>(entity)) members.Bones.push_back(entity);
			});
			return &members;
		}

		struct Layer {
			core::Vector3 Position;
			glm::vec4 Rotation{};
			glm::vec4 Reference{};
			float Weight = 0.0f;
			bool HasReference = false;
		};

		bool Same(const core::CFrame &left, const core::CFrame &right) {
			return left.Position == right.Position && left.QuaternionX == right.QuaternionX &&
				   left.QuaternionY == right.QuaternionY && left.QuaternionZ == right.QuaternionZ &&
				   left.QuaternionW == right.QuaternionW;
		}

		// The clip time a track shows, or showed `back` seconds ago.
		float
		ClipTime(const scene::AnimationTrack &track, const assets::PlayableClip &clip, float back = 0.0f) {
			const float position =
				track.TimePosition - (std::isfinite(track.Speed) ? track.Speed * back : 0.0f);
			if (!std::isfinite(position)) {
				return 0.0f;
			}
			if (!track.Looped) {
				return std::clamp(position, 0.0f, clip.Duration());
			}
			float time = std::fmod(position, clip.Duration());
			return time < 0.0f ? time + clip.Duration() : time;
		}

		// The same for a playing track, whose time now is already known.
		float TimeAt(const PlayingTrack &playing, float back) {
			return back == 0.0f ? playing.Time : ClipTime(*playing.State, *playing.Clip, back);
		}

		void Accumulate(Layer &layer, const core::CFrame &sample, float weight) {
			glm::vec4 rotation{
				sample.QuaternionX, sample.QuaternionY, sample.QuaternionZ, sample.QuaternionW
			};
			if (!layer.HasReference) {
				layer.Reference = rotation;
				layer.HasReference = true;
			} else if (glm::dot(layer.Reference, rotation) < 0.0f) {
				rotation = -rotation;
			}
			layer.Position = layer.Position + sample.Position * weight;
			layer.Rotation += rotation * weight;
			layer.Weight += weight;
		}

		// Blends one joint's channel across the playing tracks. On joint 0,
		// `rootMotion` of each sample's planar movement since the clip's start is
		// removed, because `game::ApplyRootMotion` moved the body by that much. A
		// track in place loses all of it. `back` asks for the pose the same
		// tracks gave that many seconds ago.
		core::CFrame
		PoseOf(uint16_t joint, const std::vector<PlayingTrack> &tracks, float rootMotion, float back = 0.0f) {
			std::array<Layer, PRIORITIES> layers{};
			bool additive = false;
			for (const PlayingTrack &playing : tracks) {
				const float weight = playing.Weight;
				if (weight <= 0.0f || (playing.Mask != nullptr && !playing.Mask->test(joint))) {
					continue;
				}
				if (playing.State->BlendMode == scene::AnimationBlendMode::Additive) {
					additive = true;
					continue;
				}
				core::CFrame sample;
				if (!playing.Clip->SampleJoint(joint, TimeAt(playing, back), sample)) {
					continue;
				}
				const float travel = playing.State->InPlace ? 1.0f : rootMotion;
				if (joint == 0 && travel > 0.0f) {
					core::CFrame start;
					(void)playing.Clip->SampleJoint(joint, 0.0f, start);
					sample = scene::RemoveRootMotion(sample, start, travel);
				}
				// A replicated row is the server's bytes, so the number may name no layer.
				const size_t priority = static_cast<size_t>(playing.State->Priority);
				Accumulate(layers[std::min(priority, PRIORITIES - 1)], sample, weight);
			}

			core::CFrame pose;
			for (const Layer &layer : layers) {
				if (layer.Weight <= 0.0f) {
					continue;
				}
				const glm::vec4 rotation = glm::length(layer.Rotation) > 1e-6f
											   ? glm::normalize(layer.Rotation)
											   : glm::vec4{0, 0, 0, 1};
				const core::CFrame blended(
					layer.Position * (1.0f / layer.Weight),
					glm::quat(rotation.w, rotation.x, rotation.y, rotation.z)
				);
				pose = pose.Lerp(blended, std::min(layer.Weight, 1.0f));
			}
			if (!additive) {
				return pose;
			}

			// Each additive track's change from its channel's first key, in the
			// joint's own space, scaled by weight and applied in track order.
			for (const PlayingTrack &playing : tracks) {
				if (playing.State->BlendMode != scene::AnimationBlendMode::Additive) {
					continue;
				}
				const float weight = playing.Weight;
				core::CFrame sample, start;
				if (weight <= 0.0f || (playing.Mask != nullptr && !playing.Mask->test(joint)) ||
					!playing.Clip->SampleJoint(joint, TimeAt(playing, back), sample)) {
					continue;
				}
				(void)playing.Clip->SampleJoint(joint, 0.0f, start);
				const core::CFrame delta = start.Inverse() * sample;
				pose = pose * core::CFrame().Lerp(delta, weight);
			}
			return pose;
		}

		// A pause longer than this many seconds has no motion to carry over.
		constexpr double LONGEST_CARRY = 0.25;

		// A turn as its axis times its angle, the short way round.
		core::Vector3 TurnVector(const glm::quat &turn) {
			const glm::quat near = turn.w < 0.0f ? -turn : turn;
			const glm::vec3 axis{near.x, near.y, near.z};
			const float sine = glm::length(axis);
			const float scale = sine > 1e-6f ? 2.0f * std::atan2(sine, near.w) / sine : 2.0f;
			return core::Vector3{axis.x * scale, axis.y * scale, axis.z * scale};
		}

		glm::quat TurnOf(const core::Vector3 &vector) {
			const float angle = vector.Magnitude();
			const float scale = angle > 1e-6f ? std::sin(angle * 0.5f) / angle : 0.5f;
			return glm::normalize(
				glm::quat(std::cos(angle * 0.5f), vector.X * scale, vector.Y * scale, vector.Z * scale)
			);
		}

		// How much of a difference and of its speed is left `share` of the way
		// through a transition: the fifth degree curves that start at one with no
		// acceleration, and end with no value, speed or acceleration.
		std::pair<float, float> CarriedAt(float share) {
			const float t = std::clamp(share, 0.0f, 1.0f);
			const float cube = t * t * t;
			return {
				1.0f - cube * (10.0f - t * (15.0f - 6.0f * t)), t - cube * (6.0f - t * (8.0f - 3.0f * t))
			};
		}

		using InertialPose = AnimationCatalogue::InertialPose;

		// Whether any of these tracks fades by inertia, and so needs its poses kept.
		bool CarriesInertia(const ecs::Store &store, const std::vector<ecs::Entity> &tracks) {
			return std::ranges::any_of(tracks, [&](ecs::Entity entity) {
				const auto *track = store.Get<scene::AnimationTrack>(entity);
				return track != nullptr && (track->Inertial || track->TransitionSerial != 0);
			});
		}

		// Notes each track's serial and returns the longest transition asked for
		// since they were last noted, in seconds, or zero.
		float
		TransitionAsked(const ecs::Store &store, InertialPose &pose, const std::vector<ecs::Entity> &tracks) {
			float asked = 0.0f;
			std::vector<std::pair<ecs::Entity, uint8_t>> now;
			now.reserve(tracks.size());
			for (const ecs::Entity entity : tracks) {
				const auto *track = store.Get<scene::AnimationTrack>(entity);
				if (track == nullptr) continue;
				now.emplace_back(entity, track->TransitionSerial);
				const auto held =
					std::ranges::find(pose.Serials, entity, &std::pair<ecs::Entity, uint8_t>::first);
				const uint8_t before = held != pose.Serials.end() ? held->second : uint8_t{0};
				if (before != track->TransitionSerial)
					asked = std::max(asked, static_cast<float>(track->TransitionHundredths) * 0.01f);
			}
			pose.Serials = std::move(now);
			return asked;
		}

		// Turns `posed`, what the tracks give at `now`, into what is drawn. A
		// change of tracks starts from the pose and speed drawn before it;
		// `before(bone, seconds)` is what the new tracks would have given then.
		template <class Before>
		void ApplyInertia(
			InertialPose &pose,
			const std::vector<ecs::Entity> &bones,
			std::vector<core::CFrame> &posed,
			double now,
			float asked,
			Before &&before
		) {
			if (pose.Bones != bones) {
				pose.Bones = bones;
				pose.Held = 0;
				pose.Duration = 0.0f;
			}
			const double gap = now - pose.LatestAt;
			if (pose.Held > 0 && (gap < 0.0 || gap > LONGEST_CARRY)) {
				pose.Held = 0;
				pose.Duration = 0.0f;
			}
			// Within one tick nothing moves, so there is nothing to measure a
			// speed over; the change is measured from the tick before.
			const bool same = pose.Held > 0 && gap <= 1e-6;
			const std::vector<core::CFrame> &last = same ? pose.Earlier : pose.Latest;
			const double lastAt = same ? pose.EarlierAt : pose.LatestAt;
			const double step = now - lastAt;
			if (asked > 0.0f && pose.Held > (same ? 1u : 0u) && step > 1e-6) {
				const float over = static_cast<float>(1.0 / step);
				const bool moving = !same && pose.Held > 1 && pose.LatestAt - pose.EarlierAt > 1e-6;
				const float ahead =
					moving ? static_cast<float>(step / (pose.LatestAt - pose.EarlierAt)) : 0.0f;
				pose.Offsets.resize(bones.size());
				for (size_t bone = 0; bone < bones.size(); bone++) {
					const core::CFrame earlier = before(bone, static_cast<float>(step));
					// Where the old motion would have been by now.
					const core::CFrame &drawn = pose.Latest[bone];
					core::Vector3 place = drawn.Position;
					glm::quat turn = drawn.Rotation();
					if (moving) {
						place = place + (place - pose.Earlier[bone].Position) * ahead;
						turn =
							TurnOf(TurnVector(turn * glm::inverse(pose.Earlier[bone].Rotation())) * ahead) *
							turn;
					}
					InertialPose::Offset &offset = pose.Offsets[bone];
					offset.Move = place - posed[bone].Position;
					offset.Turn = TurnVector(turn * glm::inverse(posed[bone].Rotation()));
					offset.MoveRate = (offset.Move - (last[bone].Position - earlier.Position)) * over;
					offset.TurnRate =
						(offset.Turn - TurnVector(last[bone].Rotation() * glm::inverse(earlier.Rotation()))) *
						over;
				}
				pose.Started = now;
				pose.Duration = asked;
			}
			const float since = static_cast<float>(now - pose.Started);
			if (pose.Duration > 0.0f && since < pose.Duration) {
				const auto [part, rate] = CarriedAt(since / pose.Duration);
				for (size_t bone = 0; bone < bones.size(); bone++) {
					const InertialPose::Offset &offset = pose.Offsets[bone];
					const core::Vector3 move = offset.Move * part + offset.MoveRate * (rate * pose.Duration);
					const core::Vector3 turn = offset.Turn * part + offset.TurnRate * (rate * pose.Duration);
					posed[bone] = core::CFrame(
						posed[bone].Position + move, glm::normalize(TurnOf(turn) * posed[bone].Rotation())
					);
				}
			} else {
				pose.Duration = 0.0f;
			}
			if (!same) {
				std::swap(pose.Earlier, pose.Latest);
				pose.EarlierAt = pose.LatestAt;
				pose.LatestAt = now;
				pose.Held = std::min(pose.Held + 1u, 2u);
			}
			pose.Latest = posed;
		}

		// The same for curves, so what they shape, such as a face, does not jump
		// either. `Now` stays what the clips say. Runs after
		// `ApplyInertia`, which says whether a transition began at `now`.
		void CarryCurves(InertialPose &pose, std::vector<scene::AnimatorCurve> &curves, double now) {
			const auto find = [](auto &list, core::Name name) {
				return std::ranges::find_if(list, [&](const auto &entry) { return entry.Name == name; });
			};
			if (pose.Duration > 0.0f && pose.Started == now) {
				pose.CurveOffsets.clear();
				for (const scene::AnimatorCurve &old : pose.Curves) {
					const auto held = find(curves, old.Name);
					if (held == curves.end())
						pose.CurveOffsets.push_back({old.Name, old.Value, old.Weight});
					else
						pose.CurveOffsets.push_back(
							{old.Name, old.Value - held->Value, old.Weight - held->Weight}
						);
				}
				for (const scene::AnimatorCurve &curve : curves)
					if (find(pose.Curves, curve.Name) == pose.Curves.end())
						pose.CurveOffsets.push_back({curve.Name, 0.0f, -curve.Weight});
			}
			if (pose.Duration > 0.0f) {
				const float part = CarriedAt(static_cast<float>(now - pose.Started) / pose.Duration).first;
				for (const InertialPose::CurveOffset &offset : pose.CurveOffsets) {
					const auto held = find(curves, offset.Name);
					if (held == curves.end()) {
						// Gone from the clips: its last value fades out by weight.
						curves.push_back({offset.Name, offset.Value, offset.Weight * part});
						continue;
					}
					held->Value += offset.Value * part;
					held->Weight = std::clamp(held->Weight + offset.Weight * part, 0.0f, 1.0f);
				}
			} else {
				pose.CurveOffsets.clear();
			}
			pose.Curves = curves;
		}

		// What the playing clips say besides bones. Each priority covers the ones
		// below it by its weight, as poses do; within one, a curve counts by the
		// share of the tracks that carry it.
		void
		SampleCurves(const std::vector<PlayingTrack> &tracks, float poseScale, scene::AnimatorSample &out) {
			out.Curves.clear();
			out.RootVelocity = {};
			const bool any = std::ranges::any_of(tracks, [](const PlayingTrack &playing) {
				return !playing.Clip->Data().Curves.empty();
			});
			if (!any) return;
			const auto cover = [](float &value, float &weight, float sum, float carrying, float total) {
				const float share = std::min(total, 1.0f);
				const float added = total > 0.0f ? share * carrying / total : 0.0f;
				const float kept = weight * (1.0f - share);
				if (kept + added > 0.0f)
					value =
						(value * kept + (carrying > 0.0f ? sum / carrying : 0.0f) * added) / (kept + added);
				weight = kept + added;
			};
			float travelWeight = 0.0f;
			for (size_t priority = 0; priority < PRIORITIES; priority++) {
				// Every name met so far takes part, so a layer without a curve
				// covers what a lower one said about it.
				struct Sum {
					float Value = 0.0f, Weight = 0.0f, Masked = 0.0f;
				};
				std::vector<Sum> sums(out.Curves.size());
				float total = 0.0f, travelTotal = 0.0f;
				core::Vector3 travel;
				for (const PlayingTrack &playing : tracks) {
					const float weight = playing.Weight;
					if (static_cast<size_t>(playing.State->Priority) != priority || weight <= 0.0f ||
						playing.State->BlendMode == scene::AnimationBlendMode::Additive)
						continue;
					const float time = playing.Time;
					if (playing.Mask == nullptr) total += weight;
					for (const assets::AnimationCurve &curve : playing.Clip->Data().Curves) {
						const core::Name name(curve.Name);
						size_t at = 0;
						while (at < out.Curves.size() && out.Curves[at].Name != name)
							at++;
						if (at == out.Curves.size()) {
							out.Curves.push_back({name, 0.0f, 0.0f});
							sums.emplace_back();
						}
						sums[at].Value += assets::SampleCurve(curve, time) * weight;
						sums[at].Weight += weight;
						if (playing.Mask != nullptr) sums[at].Masked += weight;
					}
					if (playing.Mask != nullptr && !playing.Mask->test(0)) continue;
					// The clip's own pace over the ground, read a hundredth of a
					// second either way and never across the seam of a loop.
					constexpr float REACH = 0.01f;
					const float from = std::max(time - REACH, 0.0f);
					const float to = std::min(time + REACH, playing.Clip->Duration());
					core::CFrame start, end;
					travelTotal += weight;
					if (to - from > 1e-4f && playing.Clip->SampleJoint(0, from, start) &&
						playing.Clip->SampleJoint(0, to, end)) {
						const core::CFrame moved =
							scene::RootMotionPlanar(start).Inverse() * scene::RootMotionPlanar(end);
						travel = travel +
								 moved.Position * (weight * playing.State->Speed * poseScale / (to - from));
					}
				}
				for (size_t at = 0; at < sums.size(); at++)
					cover(
						out.Curves[at].Value,
						out.Curves[at].Weight,
						sums[at].Value,
						sums[at].Weight,
						total + sums[at].Masked
					);
				float ignored = travelWeight;
				cover(out.RootVelocity.X, ignored, travel.X, travelTotal, travelTotal);
				cover(out.RootVelocity.Z, travelWeight, travel.Z, travelTotal, travelTotal);
			}
			for (scene::AnimatorCurve &curve : out.Curves)
				curve.Now = curve.Value * curve.Weight;
		}

		using KeptPose = AnimationCatalogue::KeptPose;

		// Fills `out` with everything the pose of `bones` is a function of. Two
		// equal answers mean two equal poses. `carried` says a track fades by
		// inertia, which also reads the clock.
		void SourceOf(
			const ecs::Store &store,
			uint64_t revision,
			const std::vector<PlayingTrack> &tracks,
			const std::vector<ecs::Entity> &rows,
			const std::vector<ecs::Entity> &bones,
			float rootMotion,
			float poseScale,
			bool carried,
			KeptPose::Source &out
		) {
			out.Revision = revision;
			out.RootMotion = rootMotion;
			out.PoseScale = poseScale;
			out.Elapsed = carried ? store.Time().Elapsed : 0.0;
			out.Tracks.clear();
			for (const PlayingTrack &playing : tracks) {
				const scene::AnimationTrack &state = *playing.State;
				out.Tracks.push_back(
					{playing.Entity,
					 playing.Clip,
					 playing.Mask,
					 state.TimePosition,
					 state.Weight,
					 state.Speed,
					 state.Priority,
					 state.BlendMode,
					 state.Looped,
					 state.InPlace}
				);
			}
			out.Transitions.clear();
			for (const ecs::Entity row : rows)
				if (const auto *track = store.Get<scene::AnimationTrack>(row))
					out.Transitions.push_back({row, track->TransitionSerial, track->Inertial});
			out.Bones.clear();
			for (const ecs::Entity bone : bones)
				out.Bones.emplace_back(bone, store.Get<scene::Bone>(bone)->Joint);
		}

		const assets::PlayableClip *FindBufferedAnimation(ecs::Store &store, ecs::Entity entity) {
			const scene::AnimationBuffer *source = store.Get<scene::AnimationBuffer>(entity);
			if (source == nullptr || source->Data.empty()) {
				return nullptr;
			}
			if (!store.HasResource<AnimationCatalogue>()) {
				store.SetResource(AnimationCatalogue{});
			}

			auto *catalogue = store.ResourceMutable<AnimationCatalogue>();
			AnimationCatalogue::BufferedClip &cached = catalogue->Buffers[entity];
			if (!cached.Loaded || cached.Revision != source->Revision) {
				catalogue->Revision++;
				cached.Revision = source->Revision;
				cached.Loaded = true;
				cached.Clip.reset();
				core::ByteReader reader(source->Data);
				assets::PlayableClip decoded;
				if (assets::PlayableClip::Read(reader, decoded) && reader.AtEnd()) {
					cached.Clip = std::move(decoded);
				}
			}
			return cached.Clip.has_value() ? &*cached.Clip : nullptr;
		}
	}

	bool RecordAnimation(ecs::Store &store, const core::Name &name, const assets::AnimationData &clip) {
		return clip.IsValid() && RecordAnimation(store, name, assets::PlayableClip(clip));
	}

	bool RecordAnimation(ecs::Store &store, const core::Name &name, assets::PlayableClip clip) {
		if (!name.IsValid() || !(clip.Duration() > 0.0f)) {
			return false;
		}
		if (!store.HasResource<AnimationCatalogue>()) {
			store.SetResource(AnimationCatalogue{});
		}
		// The simulation samples joint 0 for root motion and cannot see this catalogue.
		scene::RootMotionCurve root;
		for (const assets::AnimationChannel &channel : clip.Data().Channels) {
			if (channel.Joint == 0) {
				root = scene::RootMotionCurveOf(clip.Duration(), channel.Keys);
			}
		}
		if (core::CFrame sample; clip.Compressed() && clip.SampleJoint(0, 0.0f, sample)) {
			constexpr float KEYS_A_SECOND = 60.0f;
			root.Duration = clip.Duration();
			const auto keys = static_cast<uint32_t>(std::ceil(clip.Duration() * KEYS_A_SECOND));
			for (uint32_t key = 0; key <= keys; key++) {
				const float time = clip.Duration() * static_cast<float>(key) / static_cast<float>(keys);
				(void)clip.SampleJoint(0, time, sample);
				root.Keys.push_back({time, sample});
			}
		}
		scene::RecordRootMotion(store, name, std::move(root));
		// The track clock reads length and markers, also without this catalogue.
		scene::RecordClipTimeline(
			store, name, scene::ClipTimelineFromMarkers(clip.Duration(), clip.Data().Markers)
		);
		auto *catalogue = store.ResourceMutable<AnimationCatalogue>();
		catalogue->Revision++;
		catalogue->Clips.insert_or_assign(name.Id(), std::move(clip));
		return true;
	}

	const assets::PlayableClip *FindAnimation(const ecs::Store &store, const core::Name &name) {
		const AnimationCatalogue *catalogue = store.Resource<AnimationCatalogue>();
		if (catalogue == nullptr || !name.IsValid()) {
			return nullptr;
		}
		const auto found = catalogue->Clips.find(name.Id());
		return found == catalogue->Clips.end() ? nullptr : &found->second;
	}

	size_t EvaluateAnimations(ecs::Store &store) {
		size_t written = 0, sampled = 0;
		uint64_t evaluated = 0, reused = 0;
		auto *history = store.ResourceMutable<scene::PoseCadenceHistory>();
		if (history != nullptr) {
			std::erase_if(history->Poses, [&](const auto &entry) {
				return !store.Alive(entry.first) || store.Get<scene::Animator>(entry.first) == nullptr;
			});
			history->Evaluated = 0;
			history->Skipped = 0;
			history->Promotions = 0;
			history->MaximumAgeTicks = 0;
			history->CapacityRefused = 0;
			history->Unavailable = 0;
		}
		// An editor's preview play heads stand in for the stored rows they name,
		// and a previewed rig's pose goes to the preview table, never its rows.
		if (auto *catalogue = store.ResourceMutable<AnimationCatalogue>(); catalogue != nullptr) {
			std::erase_if(catalogue->Masks, [&](const auto &entry) {
				return store.Get<scene::AnimationTrackLayer>(entry.first) == nullptr;
			});
			std::erase_if(catalogue->Inertial, [&](const auto &entry) {
				return store.Get<scene::Animator>(entry.first) == nullptr;
			});
			std::erase_if(catalogue->Kept, [&](const auto &entry) {
				return store.Get<scene::Animator>(entry.first) == nullptr;
			});
		}
		if (store.Resource<scene::AnimatorSamples>() == nullptr) store.SetResource(scene::AnimatorSamples{});
		std::erase_if(store.ResourceMutable<scene::AnimatorSamples>()->Animators, [&](const auto &entry) {
			return store.Get<scene::Animator>(entry.first) == nullptr;
		});
		auto *preview = store.ResourceMutable<scene::AnimationPreview>();
		if (preview != nullptr) {
			preview->Poses.clear();
			preview->WorldFrames.clear();
		}
		if (store.Resource<scene::ScriptedPoses>() == nullptr) store.SetResource(scene::ScriptedPoses{});
		auto *scripted = store.ResourceMutable<scene::ScriptedPoses>();
		std::erase_if(scripted->Bones, [&](const auto &entry) { return !store.Alive(entry.first); });
		static const core::Name PLAYER("Player");
		const ecs::ClassId player = ecs::Classes::Find(PLAYER);
		// Each animator replaces the contents, but can reuse the previous capacity.
		std::vector<PlayingTrack> tracks;
		// Clips this client's own tracks hold under the animator being posed.
		std::vector<ecs::Entity> localClips;
		// The bones being posed, in walk order, and the pose each is given.
		std::vector<ecs::Entity> bones;
		std::vector<core::CFrame> posed;
		std::vector<ecs::Entity> trackRows;
		KeptPose::Source source;
		// A rig in storage, neither in Workspace nor in a ViewportFrame, is
		// never shown, so its tracks are not sampled.
		store.Query<const scene::Animator>().Without<scene::Unpresented>().Each(
			[&](ecs::Entity animator, const scene::Animator &driver) {
				const ecs::Entity rig = scene::RigFor(store, animator);
				const scene::Skeleton *skeleton = store.Get<scene::Skeleton>(rig);
				if (skeleton == nullptr || !std::isfinite(skeleton->PoseScale) || skeleton->PoseScale <= 0) {
					return;
				}

				// An authored policy wins; a character without one samples at its
				// tier's cadence through the same admission.
				const auto *policy = PolicyFor(store, animator, rig);
				std::optional<scene::UpdateCadence> tiered;
				if (policy == nullptr && (tiered = scene::CharacterPoseCadence(store, animator)))
					policy = &*tiered;
				scene::DomainCadenceState *cadenceState = nullptr;
				scene::CadenceDecision admission;
				if (policy != nullptr && scene::ValidUpdateCadence(*policy)) {
					if (history == nullptr) {
						store.SetResource(scene::PoseCadenceHistory{});
						history = store.ResourceMutable<scene::PoseCadenceHistory>();
					}
					auto found = history->Poses.find(animator);
					if (found == history->Poses.end() &&
						history->Poses.size() < scene::PoseCadenceHistory::MAXIMUM_POSES)
						found = history->Poses.try_emplace(animator).first;
					if (found == history->Poses.end()) {
						history->CapacityRefused++;
					} else {
						cadenceState = &found->second;
						uint32_t critical = 0;
						if (PlayerOwnedAny(store, animator, rig, policy->Owner, player))
							critical |= static_cast<uint32_t>(scene::UpdateCriticality::PlayerOwned);
						if (!driver.EvaluationThrottled || driver.RootMotion)
							critical |= static_cast<uint32_t>(scene::UpdateCriticality::Required);
						admission = scene::CadenceDue(
							*policy,
							*cadenceState,
							scene::UpdateDomain::VisualPose,
							store.Time().Tick,
							policy->Revision,
							critical
						);
						history->MaximumAgeTicks = std::max(history->MaximumAgeTicks, admission.AgeTicks);
						// Full-fidelity poses remain responsive to edits between fixed ticks.
						const bool fullFidelity =
							admission.CriticalReasons != 0 ||
							policy->Domains[static_cast<size_t>(scene::UpdateDomain::VisualPose)]
									.IntervalTicks == 1 ||
							!policy->Identity.IsValid();
						if (!admission.Due && !fullFidelity) {
							history->Skipped++;
							return;
						}
					}
				}

				tracks.clear();
				localClips.clear();
				bool missingClip = false;
				bool previewed = false;
				if (!store.HasResource<AnimationCatalogue>()) store.SetResource(AnimationCatalogue{});
				const AnimationCatalogue::AnimatorMembers *members =
					MembersOf(store, *store.ResourceMutable<AnimationCatalogue>(), animator, rig);
				const auto eachTrack = [&](ecs::Entity entity) {
					const scene::AnimationTrack *track = store.Get<scene::AnimationTrack>(entity);
					if (track != nullptr && preview != nullptr) {
						const auto found = preview->Tracks.find(entity);
						if (found != preview->Tracks.end()) {
							track = &found->second;
							previewed = true;
						}
					}
					const bool local = track != nullptr && scene::LocalAnimationTrack(store, entity);
					// Stopped or not, a local track holds its clip: the authority's
					// copy of it stays hidden while this client's has faded out.
					if (local && track->Clip != ecs::NULL_ENTITY) localClips.push_back(track->Clip);
					if (track == nullptr || !track->Playing || track->Clip == ecs::NULL_ENTITY) {
						return;
					}
					const scene::AnimationClip *reference = store.Get<scene::AnimationClip>(track->Clip);
					if (reference == nullptr || !scene::ClipFitsRig(*reference, *skeleton)) {
						return;
					}
					const assets::PlayableClip *clip = reference->Buffer != ecs::NULL_ENTITY
														   ? FindBufferedAnimation(store, reference->Buffer)
														   : FindAnimation(store, reference->Asset);
					if (clip != nullptr) {
						tracks.push_back(
							{track,
							 clip,
							 CompiledTrackMask(store, entity, rig),
							 local,
							 entity,
							 ClipTime(*track, *clip),
							 std::clamp(track->Weight, 0.0f, 1.0f)}
						);
					} else {
						missingClip = true;
					}
				};
				if (members != nullptr) {
					for (const ecs::Entity entity : members->Tracks)
						eachTrack(entity);
				} else {
					store.EachDescendant(animator, eachTrack);
				}
				// A predicting client's own tracks stand in for the authority's
				// tracks of the same clips, which arrive a round trip late.
				if (!localClips.empty()) {
					std::erase_if(tracks, [&](const PlayingTrack &playing) {
						return !playing.Local &&
							   std::ranges::find(localClips, playing.State->Clip) != localClips.end();
					});
				}
				// With only clips whose content is not here, the bones stay as they
				// are until it arrives. One such clip among others does not stop the
				// rest of them.
				if (missingClip && cadenceState != nullptr) history->Unavailable++;
				if (missingClip && tracks.empty()) return;

				const float rootMotion =
					driver.RootMotion ? std::clamp(driver.RootMotionWeight, 0.0f, 1.0f) : 0.0f;
				bones.clear();
				const auto eachBone = [&](ecs::Entity entity) {
					const scene::Bone *bone = store.Get<scene::Bone>(entity);
					if (bone != nullptr && bone->Joint < skeleton->JointCount) bones.push_back(entity);
				};
				if (members != nullptr) {
					for (const ecs::Entity entity : members->Bones)
						eachBone(entity);
				} else {
					store.EachDescendant(rig, eachBone);
				}
				const auto poseAt = [&](size_t bone, float back) {
					core::CFrame pose =
						PoseOf(store.Get<scene::Bone>(bones[bone])->Joint, tracks, rootMotion, back);
					pose.Position = pose.Position * skeleton->PoseScale;
					return pose;
				};
				// Every track is asked, playing or not: a stop is a transition too.
				auto *catalogue = store.ResourceMutable<AnimationCatalogue>();
				trackRows.clear();
				if (members != nullptr)
					trackRows = members->Tracks;
				else
					store.EachDescendant(animator, [&](ecs::Entity entity) {
						if (store.Has<scene::AnimationTrack>(entity)) trackRows.push_back(entity);
					});
				const bool carries = !previewed && CarriesInertia(store, trackRows);
				auto &sampledAnimators = store.ResourceMutable<scene::AnimatorSamples>()->Animators;
				// A previewed track is not its row, so its pose is never kept.
				if (previewed) {
					catalogue->Kept.erase(animator);
				} else {
					SourceOf(
						store,
						catalogue->Revision,
						tracks,
						trackRows,
						bones,
						rootMotion,
						skeleton->PoseScale,
						carries,
						source
					);
				}
				KeptPose *kept = previewed ? nullptr : &catalogue->Kept[animator];
				if (kept != nullptr && kept->Posed.size() == bones.size() && kept->From == source &&
					sampledAnimators.contains(animator)) {
					posed = kept->Posed;
					reused++;
				} else {
					sampled += tracks.size();
					posed.resize(bones.size());
					for (size_t bone = 0; bone < bones.size(); bone++)
						posed[bone] = poseAt(bone, 0.0f);

					scene::AnimatorSample &samples = sampledAnimators[animator];
					SampleCurves(tracks, skeleton->PoseScale, samples);
					if (carries) {
						InertialPose &carried = catalogue->Inertial[animator];
						const float asked = TransitionAsked(store, carried, trackRows);
						ApplyInertia(carried, bones, posed, store.Time().Elapsed, asked, poseAt);
						CarryCurves(carried, samples.Curves, store.Time().Elapsed);
					} else {
						catalogue->Inertial.erase(animator);
					}
					if (kept != nullptr) {
						std::swap(kept->From, source);
						kept->Posed = posed;
					}
				}

				for (size_t bone = 0; bone < bones.size(); bone++) {
					const ecs::Entity entity = bones[bone];
					const core::CFrame &pose = posed[bone];
					// A pose a script wrote covers the animation until the next tick.
					const auto covered = scripted->Bones.find(entity);
					if (covered != scripted->Bones.end() && !previewed) {
						scene::ScriptedPoses::Pose &over = covered->second;
						const uint64_t tick = store.Time().Tick;
						if (!over.Evaluated) over.Tick = tick;
						if (over.Tick == tick) {
							over.Animated = pose;
							over.Evaluated = true;
							continue;
						}
						scripted->Bones.erase(covered);
					}
					if (previewed) {
						preview->Poses.insert_or_assign(entity, pose);
						written++;
					} else if (!Same(pose, store.Get<scene::Bone>(entity)->Transform)) {
						store.GetMutable<scene::Bone>(entity)->Transform = pose;
						written++;
					}
				}
				evaluated++;
				// A pose short of a clip is not a finished update.
				if (cadenceState != nullptr && admission.Due && !missingClip) {
					if (admission.CriticalReasons != 0 && cadenceState->CriticalReasons == 0)
						history->Promotions++;
					(void)scene::CommitUpdate(
						*cadenceState, admission, store.Time().Tick, policy->Revision, policy->Revision, true
					);
				}
			}
		);
		if (history != nullptr) history->Evaluated = evaluated;
		core::FrameGraph::Count(
			"animators posed", core::ProfileCategory::Animation, static_cast<double>(evaluated)
		);
		core::FrameGraph::Count("poses kept", core::ProfileCategory::Animation, static_cast<double>(reused));
		core::FrameGraph::Count(
			"tracks sampled", core::ProfileCategory::Animation, static_cast<double>(sampled)
		);
		core::FrameGraph::Count(
			"bones written", core::ProfileCategory::Animation, static_cast<double>(written)
		);
		return written;
	}
}
