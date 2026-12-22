#include <engine/core/FrameGraph.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/presentation/Animation.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/UpdateCadence.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/characters/Animation.hpp>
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
			const assets::AnimationData *Clip = nullptr;
			// Joints the track reaches, or null for every joint.
			const scene::AnimationJointMask *Mask = nullptr;
			// A track this client loaded itself (`scene::LocalAnimationTrack`).
			bool Local = false;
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
		// only when the store's layout or parent column moved. Null when the
		// parent column has escaped and a kept answer cannot be trusted.
		const AnimationCatalogue::AnimatorMembers *
		MembersOf(ecs::Store &store, AnimationCatalogue &catalogue, ecs::Entity animator, ecs::Entity rig) {
			const ecs::ComponentId parents = ecs::Components::Of<ecs::Hierarchy>();
			if (store.ComponentMutationEscaped(parents)) return nullptr;
			const uint64_t layout = store.LayoutRevision();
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

		float ClipTime(const scene::AnimationTrack &track, const assets::AnimationData &clip) {
			if (!std::isfinite(track.TimePosition)) {
				return 0.0f;
			}
			if (!track.Looped) {
				return std::clamp(track.TimePosition, 0.0f, clip.Duration);
			}
			float time = std::fmod(track.TimePosition, clip.Duration);
			return time < 0.0f ? time + clip.Duration : time;
		}

		const assets::AnimationChannel *ChannelFor(const assets::AnimationData &clip, uint16_t joint) {
			const auto found = std::lower_bound(
				clip.Channels.begin(),
				clip.Channels.end(),
				joint,
				[](const assets::AnimationChannel &channel, uint16_t wanted) {
					return channel.Joint < wanted;
				}
			);
			return found != clip.Channels.end() && found->Joint == joint ? &*found : nullptr;
		}

		core::CFrame Sample(const assets::AnimationChannel &channel, float time) {
			const auto after = std::upper_bound(
				channel.Keys.begin(),
				channel.Keys.end(),
				time,
				[](float wanted, const assets::AnimationKeyframe &key) { return wanted < key.Time; }
			);
			if (after == channel.Keys.begin()) {
				return after->Transform;
			}
			if (after == channel.Keys.end()) {
				return channel.Keys.back().Transform;
			}
			const assets::AnimationKeyframe &first = *(after - 1);
			const float alpha = (time - first.Time) / (after->Time - first.Time);
			return first.Transform.Lerp(after->Transform, alpha);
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
		// removed, because `game::ApplyRootMotion` moved the body by that much.
		core::CFrame PoseOf(uint16_t joint, const std::vector<PlayingTrack> &tracks, float rootMotion) {
			std::array<Layer, PRIORITIES> layers{};
			bool additive = false;
			for (const PlayingTrack &playing : tracks) {
				const assets::AnimationChannel *channel = ChannelFor(*playing.Clip, joint);
				const float weight = std::clamp(playing.State->Weight, 0.0f, 1.0f);
				if (channel == nullptr || weight <= 0.0f ||
					(playing.Mask != nullptr && !playing.Mask->test(joint))) {
					continue;
				}
				if (playing.State->BlendMode == scene::AnimationBlendMode::Additive) {
					additive = true;
					continue;
				}
				core::CFrame sample = Sample(*channel, ClipTime(*playing.State, *playing.Clip));
				if (joint == 0 && rootMotion > 0.0f) {
					sample = scene::RemoveRootMotion(sample, Sample(*channel, 0.0f), rootMotion);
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
				const assets::AnimationChannel *channel = ChannelFor(*playing.Clip, joint);
				const float weight = std::clamp(playing.State->Weight, 0.0f, 1.0f);
				if (channel == nullptr || weight <= 0.0f ||
					(playing.Mask != nullptr && !playing.Mask->test(joint))) {
					continue;
				}
				const core::CFrame sample = Sample(*channel, ClipTime(*playing.State, *playing.Clip));
				const core::CFrame delta = channel->Keys.front().Transform.Inverse() * sample;
				pose = pose * core::CFrame().Lerp(delta, weight);
			}
			return pose;
		}

		const assets::AnimationData *FindBufferedAnimation(ecs::Store &store, ecs::Entity entity) {
			const scene::AnimationBuffer *source = store.Get<scene::AnimationBuffer>(entity);
			if (source == nullptr || source->Data.empty()) {
				return nullptr;
			}
			if (!store.HasResource<AnimationCatalogue>()) {
				store.SetResource(AnimationCatalogue{});
			}

			AnimationCatalogue::BufferedClip &cached =
				store.ResourceMutable<AnimationCatalogue>()->Buffers[entity];
			if (!cached.Loaded || cached.Revision != source->Revision) {
				cached.Revision = source->Revision;
				cached.Loaded = true;
				cached.Clip.reset();
				core::ByteReader reader(source->Data);
				assets::AnimationData decoded;
				if (assets::Animation::Read(reader, decoded) && reader.AtEnd()) {
					cached.Clip = std::move(decoded);
				}
			}
			return cached.Clip.has_value() ? &*cached.Clip : nullptr;
		}
	}

	bool RecordAnimation(ecs::Store &store, const core::Name &name, const assets::AnimationData &clip) {
		if (!name.IsValid() || !clip.IsValid()) {
			return false;
		}
		if (!store.HasResource<AnimationCatalogue>()) {
			store.SetResource(AnimationCatalogue{});
		}
		store.ResourceMutable<AnimationCatalogue>()->Clips[name.Id()] = clip;
		// The simulation samples joint 0 for root motion and cannot see this catalogue.
		scene::RootMotionCurve root;
		for (const assets::AnimationChannel &channel : clip.Channels) {
			if (channel.Joint == 0) {
				root = scene::RootMotionCurveOf(clip.Duration, channel.Keys);
			}
		}
		scene::RecordRootMotion(store, name, std::move(root));
		// The track clock reads length and markers, also without this catalogue.
		scene::RecordClipTimeline(store, name, scene::ClipTimelineFromMarkers(clip.Duration, clip.Markers));
		return true;
	}

	const assets::AnimationData *FindAnimation(const ecs::Store &store, const core::Name &name) {
		const AnimationCatalogue *catalogue = store.Resource<AnimationCatalogue>();
		if (catalogue == nullptr || !name.IsValid()) {
			return nullptr;
		}
		const auto found = catalogue->Clips.find(name.Id());
		return found == catalogue->Clips.end() ? nullptr : &found->second;
	}

	size_t EvaluateAnimations(ecs::Store &store) {
		size_t written = 0, sampled = 0;
		uint64_t evaluated = 0;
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
		}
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
		// A rig in storage, neither in Workspace nor in a ViewportFrame, is
		// never shown, so its tracks are not sampled.
		store.Query<const scene::Animator>().Without<scene::Unpresented>().Each([&](ecs::Entity animator,
																					const scene::Animator
																						&driver) {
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
						policy->Domains[static_cast<size_t>(scene::UpdateDomain::VisualPose)].IntervalTicks ==
							1 ||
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
				const assets::AnimationData *clip = reference->Buffer != ecs::NULL_ENTITY
														? FindBufferedAnimation(store, reference->Buffer)
														: FindAnimation(store, reference->Asset);
				if (clip != nullptr) {
					tracks.push_back(PlayingTrack{track, clip, CompiledTrackMask(store, entity, rig), local});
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

			sampled += tracks.size();
			const float rootMotion =
				driver.RootMotion ? std::clamp(driver.RootMotionWeight, 0.0f, 1.0f) : 0.0f;
			const auto eachBone = [&](ecs::Entity entity) {
				const scene::Bone *bone = store.Get<scene::Bone>(entity);
				if (bone == nullptr || bone->Joint >= skeleton->JointCount) {
					return;
				}
				core::CFrame pose = PoseOf(bone->Joint, tracks, rootMotion);
				pose.Position = pose.Position * skeleton->PoseScale;
				// A pose a script wrote covers the animation until the next tick.
				const auto covered = scripted->Bones.find(entity);
				if (covered != scripted->Bones.end() && !previewed) {
					scene::ScriptedPoses::Pose &over = covered->second;
					const uint64_t tick = store.Time().Tick;
					if (!over.Evaluated) over.Tick = tick;
					if (over.Tick == tick) {
						over.Animated = pose;
						over.Evaluated = true;
						return;
					}
					scripted->Bones.erase(covered);
				}
				if (previewed) {
					preview->Poses.insert_or_assign(entity, pose);
					written++;
				} else if (!Same(pose, bone->Transform)) {
					store.GetMutable<scene::Bone>(entity)->Transform = pose;
					written++;
				}
			};
			if (members != nullptr) {
				for (const ecs::Entity entity : members->Bones)
					eachBone(entity);
			} else {
				store.EachDescendant(rig, eachBone);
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
		});
		if (history != nullptr) history->Evaluated = evaluated;
		core::FrameGraph::Count(
			"animators posed", core::ProfileCategory::Animation, static_cast<double>(evaluated)
		);
		core::FrameGraph::Count(
			"tracks sampled", core::ProfileCategory::Animation, static_cast<double>(sampled)
		);
		core::FrameGraph::Count(
			"bones written", core::ProfileCategory::Animation, static_cast<double>(written)
		);
		return written;
	}
}
