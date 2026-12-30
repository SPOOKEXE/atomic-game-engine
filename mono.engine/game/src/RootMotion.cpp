#include "MotionMatching.hpp"

#include <engine/assets/Animation.hpp>
#include <engine/assets/ChunkStore.hpp>
#include <engine/assets/ContentForm.hpp>
#include <engine/assets/Manifest.hpp>
#include <engine/assets/Packaged.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Log.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/RootMotion.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <vector>

namespace engine::game {
	namespace {
		// One animator's movement this tick, in its rig entity's space.
		struct RigMove {
			ecs::Entity Rig;
			core::CFrame Local;
		};

		constexpr size_t PRIORITIES = static_cast<size_t>(scene::AnimationPriority::Override) + 1;

		// The weighted movement of one priority's tracks this tick.
		struct PriorityMove {
			core::Vector3 Translation;
			float Yaw = 0.0f;
			float Weight = 0.0f;
		};

		// Whether a track's mask, if it has one, reaches the root joint. A
		// mask naming a bone the rig lacks reaches nothing, as the pose
		// evaluator reads it.
		bool ReachesRoot(const ecs::Store &store, ecs::Entity track, ecs::Entity rig) {
			const scene::AnimationTrackLayer *layer = store.Get<scene::AnimationTrackLayer>(track);
			if (layer == nullptr || layer->Mask.empty()) {
				return true;
			}
			const std::optional<scene::AnimationJointMask> mask =
				scene::CompileAnimationMask(store, rig, layer->Mask, layer->MaskDescendants);
			return mask.has_value() && mask->test(0);
		}

		// Decodes a world-owned clip once per revision into its root curve and
		// timeline, or null when the buffer holds nothing readable.
		scene::RootMotionClips::BufferedCurve *
		LoadBuffered(ecs::Store &store, scene::RootMotionClips &clips, ecs::Entity buffer) {
			const scene::AnimationBuffer *source = store.Get<scene::AnimationBuffer>(buffer);
			if (source == nullptr || source->Data.empty()) {
				return nullptr;
			}
			scene::RootMotionClips::BufferedCurve &cached = clips.Buffers[buffer];
			if (!cached.Loaded || cached.Revision != source->Revision) {
				cached.Revision = source->Revision;
				cached.Loaded = true;
				cached.Curve.reset();
				cached.Timeline.reset();
				core::ByteReader reader(source->Data);
				assets::AnimationData decoded;
				if (assets::Animation::Read(reader, decoded) && reader.AtEnd()) {
					cached.Curve = RootMotionCurveFrom(decoded);
					cached.Timeline = ClipTimelineFrom(decoded);
				}
			}
			return &cached;
		}

		const scene::RootMotionCurve *
		BufferedCurve(ecs::Store &store, scene::RootMotionClips &clips, ecs::Entity buffer) {
			const scene::RootMotionClips::BufferedCurve *cached = LoadBuffered(store, clips, buffer);
			return cached != nullptr && cached->Curve.has_value() ? &*cached->Curve : nullptr;
		}

		const scene::RootMotionCurve *
		CurveFor(ecs::Store &store, scene::RootMotionClips &clips, const scene::AnimationClip &clip) {
			if (clip.Buffer != ecs::NULL_ENTITY) {
				return BufferedCurve(store, clips, clip.Buffer);
			}
			if (!clip.Asset.IsValid()) {
				return nullptr;
			}
			const auto found = clips.Clips.find(clip.Asset.Id());
			return found == clips.Clips.end() ? nullptr : &found->second;
		}

		// The live humanoid's body when the rig sits in a character, else null.
		ecs::Entity CharacterBody(const ecs::Store &store, ecs::Entity rig) {
			for (ecs::Entity walk = rig; walk != ecs::NULL_ENTITY; walk = store.ParentOf(walk)) {
				const scene::Character *character = store.Get<scene::Character>(walk);
				if (character == nullptr) {
					continue;
				}
				const scene::Humanoid *humanoid = store.Get<scene::Humanoid>(character->Humanoid);
				if (humanoid == nullptr || !humanoid->Enabled || scene::IsDead(*humanoid)) {
					return ecs::NULL_ENTITY;
				}
				return humanoid->RootPart == ecs::NULL_ENTITY ? character->Humanoid : humanoid->RootPart;
			}
			return ecs::NULL_ENTITY;
		}

		// The nearest model at or above the rig, or the rig itself.
		ecs::Entity MovedRoot(const ecs::Store &store, ecs::Entity rig) {
			const ecs::ClassId model = scene::ModelClass();
			for (ecs::Entity walk = rig; walk != ecs::NULL_ENTITY; walk = store.ParentOf(walk)) {
				if (ecs::Classes::IsA(store.ClassOf(walk), model) && store.Has<scene::Transform>(walk)) {
					return walk;
				}
			}
			return rig;
		}

		void MoveRigidly(ecs::Store &store, ecs::Entity root, const core::CFrame &world) {
			const auto move = [&](ecs::Entity entity) {
				if (scene::Transform *placed = store.GetMutable<scene::Transform>(entity)) {
					placed->Frame = world * placed->Frame;
				}
			};
			move(root);
			store.EachDescendant(root, move);
		}
	}

	scene::ClipTimeline ClipTimelineFrom(const assets::AnimationData &clip) {
		return scene::ClipTimelineFromMarkers(clip.Duration, clip.Markers);
	}

	size_t RefreshClipTimelines(ecs::Store &store) {
		if (store.Resource<scene::RootMotionClips>() == nullptr) {
			store.SetResource(scene::RootMotionClips{});
		}
		scene::RootMotionClips &clips = *store.ResourceMutable<scene::RootMotionClips>();
		size_t decoded = 0;
		store.Each<const scene::AnimationTrack>([&](ecs::Entity, const scene::AnimationTrack &track) {
			const scene::AnimationClip *clip = store.Get<scene::AnimationClip>(track.Clip);
			if (clip == nullptr || clip->Buffer == ecs::NULL_ENTITY) {
				return;
			}
			const scene::AnimationBuffer *source = store.Get<scene::AnimationBuffer>(clip->Buffer);
			const auto held = clips.Buffers.find(clip->Buffer);
			const bool current = source != nullptr && held != clips.Buffers.end() && held->second.Loaded &&
								 held->second.Revision == source->Revision;
			if (!current && LoadBuffered(store, clips, clip->Buffer) != nullptr) {
				decoded++;
			}
		});
		// A destroyed buffer's decode goes with it.
		std::erase_if(clips.Buffers, [&](const auto &entry) {
			return store.Get<scene::AnimationBuffer>(entry.first) == nullptr;
		});
		return decoded;
	}

	std::optional<scene::RootMotionCurve> RootMotionCurveFrom(const assets::AnimationData &clip) {
		for (const assets::AnimationChannel &channel : clip.Channels) {
			if (channel.Joint == 0 && !channel.Keys.empty() && clip.Duration > 0.0f) {
				return scene::RootMotionCurveOf(clip.Duration, channel.Keys);
			}
		}
		return std::nullopt;
	}

	bool AddRootMotionClip(scene::RootMotionClips &into, core::Name name, std::span<const std::byte> bytes) {
		core::ByteReader reader(bytes);
		assets::AnimationData clip;
		if (!assets::Animation::Read(reader, clip)) {
			ENGINE_WARN("root motion: {} is not an animation this engine reads", name.Text());
			return false;
		}
		into.Timelines.insert_or_assign(name.Id(), ClipTimelineFrom(clip));
		if (std::optional<scene::RootMotionCurve> curve = RootMotionCurveFrom(clip))
			into.Clips.insert_or_assign(name.Id(), std::move(*curve));
		return true;
	}

	size_t AddRootMotionClipsFrom(
		scene::RootMotionClips &into, const assets::ChunkStore &chunks, const assets::Manifest &manifest
	) {
		size_t added = 0;
		for (const assets::AssetEntry &entry : manifest.Assets()) {
			// Texture sequences share the animation kind and carry no joints.
			if (entry.Kind != assets::AssetKind::Animation ||
				assets::FormOfName(entry.Name) == assets::ContentForm::ASeq ||
				assets::IsPackagedName(entry.Name)) {
				continue;
			}
			const core::Name name(entry.Name);
			if (!name.IsValid()) {
				continue;
			}
			const std::optional<std::vector<std::byte>> bytes = chunks.ReadAsset(entry);
			if (!bytes) {
				ENGINE_WARN("root motion: {} is in the manifest and not in the store", entry.Name);
				continue;
			}
			if (AddRootMotionClip(into, name, *bytes) && into.Clips.contains(name.Id())) added++;
		}
		return added;
	}

	void MergeRootMotionClips(ecs::Store &store, const scene::RootMotionClips &clips) {
		if (store.Resource<scene::RootMotionClips>() == nullptr) {
			store.SetResource(scene::RootMotionClips{});
		}
		auto &held = *store.ResourceMutable<scene::RootMotionClips>();
		for (const auto &[name, curve] : clips.Clips) {
			held.Clips.insert_or_assign(name, curve);
		}
		for (const auto &[name, timeline] : clips.Timelines) {
			held.Timelines.insert_or_assign(name, timeline);
		}
	}

	size_t ApplyRootMotion(ecs::Store &store) {
		if (store.Resource<scene::RootMotionDrives>() == nullptr) {
			store.SetResource(scene::RootMotionDrives{});
		}
		store.ResourceMutable<scene::RootMotionDrives>()->Bodies.clear();

		const float delta = static_cast<float>(store.Time().Delta);
		if (!(delta > 0.0f) || !std::isfinite(delta)) {
			return 0;
		}
		if (store.Resource<scene::RootMotionClips>() == nullptr) {
			store.SetResource(scene::RootMotionClips{});
		}
		scene::RootMotionClips &clips = *store.ResourceMutable<scene::RootMotionClips>();

		// Gathered first and applied after, so no placement changes under the walk.
		std::vector<RigMove> moves;
		// Root motion moves exactly the rigs the pose evaluator samples: one in
		// Workspace or a ViewportFrame moves, a template in storage holds still.
		store.Query<const scene::Animator>().Without<scene::Unpresented, scene::Suspended>().Each(
			[&](ecs::Entity animator, const scene::Animator &driver) {
				if (!driver.RootMotion || !(driver.RootMotionWeight > 0.0f)) {
					return;
				}
				const ecs::Entity rig = scene::RigFor(store, animator);
				const scene::Skeleton *skeleton = store.Get<scene::Skeleton>(rig);
				if (skeleton == nullptr || !std::isfinite(skeleton->PoseScale) || skeleton->PoseScale <= 0) {
					return;
				}

				// Tracks blend as the pose evaluator blends joint 0: normalised
				// within a priority, each priority over the ones below it in
				// proportion to its weight, and a track whose mask leaves joint 0
				// out moves nothing.
				std::array<PriorityMove, PRIORITIES> layers{};
				bool any = false;
				store.EachDescendant(animator, [&](ecs::Entity entity) {
					const scene::AnimationTrack *track = store.Get<scene::AnimationTrack>(entity);
					// An additive track offsets a pose and never moves the body.
					if (track == nullptr || !track->Playing || track->Clip == ecs::NULL_ENTITY ||
						track->BlendMode == scene::AnimationBlendMode::Additive) {
						return;
					}
					const float weight = std::clamp(track->Weight, 0.0f, 1.0f);
					const scene::AnimationClip *reference = store.Get<scene::AnimationClip>(track->Clip);
					if (!(weight > 0.0f) || reference == nullptr ||
						!scene::ClipFitsRig(*reference, *skeleton) || !ReachesRoot(store, entity, rig)) {
						return;
					}
					const scene::RootMotionCurve *curve = CurveFor(store, clips, *reference);
					if (curve == nullptr) {
						return;
					}
					const scene::AnimationTrackStep step =
						scene::PlannedAnimationTrackStep(store, entity, delta);
					const core::CFrame moved =
						scene::RootMotionBetween(*curve, track->Looped, step.From, step.To);
					PriorityMove &layer = layers[static_cast<size_t>(track->Priority) % PRIORITIES];
					layer.Translation = layer.Translation + moved.Position * weight;
					layer.Yaw += scene::RootMotionYaw(moved) * weight;
					layer.Weight += weight;
					any = true;
				});
				if (!any) {
					return;
				}
				core::Vector3 translation;
				float yaw = 0.0f;
				for (const PriorityMove &layer : layers) {
					if (!(layer.Weight > 0.0f)) {
						continue;
					}
					const float share = std::min(layer.Weight, 1.0f);
					translation =
						translation + (layer.Translation * (1.0f / layer.Weight) - translation) * share;
					yaw += (layer.Yaw / layer.Weight - yaw) * share;
				}
				const float scale = std::clamp(driver.RootMotionWeight, 0.0f, 1.0f);
				core::CFrame local = core::CFrame::FromAxisAngle(core::Vector3::YAxis, yaw * scale);
				local.Position = translation * (scale * skeleton->PoseScale);
				moves.push_back(RigMove{rig, local});
			}
		);

		const scene::WorldGravity pulls = scene::WorldGravityOf(store);
		auto &drives = store.ResourceMutable<scene::RootMotionDrives>()->Bodies;
		for (const RigMove &move : moves) {
			const ecs::Entity body = CharacterBody(store, move.Rig);
			const scene::Transform *bodyPlaced = store.Get<scene::Transform>(body);
			if (body != ecs::NULL_ENTITY && bodyPlaced != nullptr) {
				// Through the controller: the movement becomes this tick's velocity.
				const scene::Transform *rigPlaced = store.Get<scene::Transform>(move.Rig);
				const core::CFrame rigWorld = rigPlaced != nullptr ? rigPlaced->Frame : bodyPlaced->Frame;
				const core::Vector3 world = rigWorld.VectorToWorldSpace(move.Local.Position);
				scene::RootMotionDrive &drive = drives[body];
				if (scene::HasOwnUp(store, pulls, body)) {
					const core::Vector3 up = bodyPlaced->Frame.UpVector();
					drive.Linear = drive.Linear + (world - up * world.Dot(up)) * (1.0f / delta);
				} else {
					drive.Linear.X += world.X / delta;
					drive.Linear.Z += world.Z / delta;
				}
				drive.YawRadiansPerSecond += scene::RootMotionYaw(move.Local) / delta;
				continue;
			}

			const ecs::Entity root = MovedRoot(store, move.Rig);
			const scene::Transform *rigPlaced = store.Get<scene::Transform>(move.Rig);
			const scene::Transform *rootPlaced = store.Get<scene::Transform>(root);
			if (rootPlaced == nullptr) {
				continue;
			}
			const core::CFrame rigWorld = rigPlaced != nullptr ? rigPlaced->Frame : rootPlaced->Frame;
			MoveRigidly(store, root, rigWorld * move.Local * rigWorld.Inverse());
		}
		return moves.size();
	}

	void RegisterRootMotionSystem(ecs::Scheduler &scheduler) {
		RegisterMotionMatchingSystem(scheduler);
		// Every store, a replica included, so `AnimationTrack.Length` reads the
		// same everywhere. Decoding happens once per buffer revision.
		if (!scheduler.HasSystem("animation.clip-timelines", ecs::Phase::PreSimulation)) {
			scheduler.Add(
				"animation.clip-timelines",
				ecs::Phase::PreSimulation,
				[](ecs::Store &store) { (void)RefreshClipTimelines(store); },
				ecs::SystemOrder{{}, {}, {"animation.root-motion"}, {}}
			);
			scheduler.SetCategory("animation.clip-timelines", core::ProfileCategory::Animation);
		}
		if (scheduler.HasSystem("animation.root-motion", ecs::Phase::PreSimulation)) return;
		scheduler.Add(
			"animation.root-motion",
			ecs::Phase::PreSimulation,
			[](ecs::Store &store) {
				if (store.AdoptOnly()) return;
				(void)ApplyRootMotion(store);
			},
			ecs::SystemOrder{{}, {}, {"character.step"}, {"character.link"}}
		);
		scheduler.SetCategory("animation.root-motion", core::ProfileCategory::Animation);
	}
}
