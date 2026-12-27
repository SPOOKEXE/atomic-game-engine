#include "../PropertyTags.hpp"
#include "BakedBytes.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Random.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/AnimatorSamples.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Faces.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/world/WallClock.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace engine::scene {
	namespace {
		// Longest step a face takes in one frame. A longer pause arrives.
		constexpr double LONGEST_FACE_STEP = 0.25;
		// Seconds a blink takes to shut, and to open.
		constexpr double BLINK_SHUT = 0.07, BLINK_OPEN = 0.13;
		// What a `FaceController` holds: shares, seconds and blinks a minute.
		constexpr detail::FloatRange SHARE{0.0f, 1.0f}, PACE{0.0f, 10.0f}, BLINKS{0.0f, 120.0f};

		bool ValidMorphWeight(const MorphWeight &weight) {
			return weight.Target.IsValid() && std::isfinite(weight.Weight) &&
				   std::fabs(weight.Weight) <= MAXIMUM_MORPH_WEIGHT;
		}

		void WriteMorphTargets(core::ByteWriter &writer, const std::vector<MorphWeight> &targets) {
			writer.WriteUInt16(static_cast<uint16_t>(targets.size()));
			for (const MorphWeight &target : targets) {
				writer.WriteName(target.Target);
				writer.WriteFloat(target.Weight);
			}
		}

		bool ReadMorphTargets(core::ByteReader &reader, std::vector<MorphWeight> &targets, size_t limit) {
			targets.clear();
			const uint16_t count = reader.ReadUInt16();
			if (count > limit) reader.Fail();
			for (uint16_t index = 0; index < count && !reader.Failed(); index++) {
				MorphWeight target;
				target.Target = reader.ReadName();
				target.Weight = reader.ReadFloat();
				if (reader.Failed() || !ValidMorphWeight(target)) {
					reader.Fail();
					break;
				}
				targets.push_back(target);
			}
			if (reader.Failed()) targets.clear();
			return !reader.Failed();
		}

		template <class T, auto Write, auto Read> void RegisterFaceRow(const char *name) {
			ecs::Components::Register<T>(
				name,
				[](core::ByteWriter &writer, const void *source, size_t count) {
					for (size_t index = 0; index < count; index++)
						Write(writer, static_cast<const T *>(source)[index]);
				},
				[](core::ByteReader &reader, void *destination, size_t count) {
					for (size_t index = 0; index < count; index++) {
						T &row = static_cast<T *>(destination)[index];
						row = {};
						if (!Read(reader, row)) {
							reader.Fail();
							row = {};
							return;
						}
					}
				}
			);
		}

		void WriteMorphRow(core::ByteWriter &writer, const MorphWeights &row) {
			WriteMorphTargets(writer, row.Targets);
		}
		bool ReadMorphRow(core::ByteReader &reader, MorphWeights &row) {
			return ReadMorphTargets(reader, row.Targets, MorphWeights::MAXIMUM_TARGETS);
		}

		void WritePosesRow(core::ByteWriter &writer, const FacePoses &row) {
			writer.WriteUInt16(static_cast<uint16_t>(row.Poses.size()));
			for (const FacePose &pose : row.Poses) {
				writer.WriteName(pose.Name);
				WriteMorphTargets(writer, pose.Targets);
			}
		}
		bool ReadPosesRow(core::ByteReader &reader, FacePoses &row) {
			const uint16_t count = reader.ReadUInt16();
			if (count > FacePoses::MAXIMUM_POSES) return false;
			for (uint16_t index = 0; index < count && !reader.Failed(); index++) {
				FacePose pose;
				pose.Name = reader.ReadName();
				if (!pose.Name.IsValid() ||
					!ReadMorphTargets(reader, pose.Targets, FacePose::MAXIMUM_TARGETS))
					return false;
				row.Poses.push_back(std::move(pose));
			}
			return !reader.Failed();
		}

		void WriteSpeechRow(core::ByteWriter &writer, const FaceSpeech &row) {
			writer.WriteUInt64(row.StartTick);
			writer.WriteFloat(row.Step);
			writer.WriteFloat(row.Duration);
			writer.WriteUInt16(static_cast<uint16_t>(row.Cues.size()));
			for (const FaceCue &cue : row.Cues) {
				writer.WriteFloat(cue.Time);
				writer.WriteName(cue.Viseme);
				writer.WriteFloat(cue.Weight);
			}
		}
		bool ValidCue(const FaceCue &cue) {
			return cue.Time >= 0.0f && cue.Time <= FaceSpeech::MAXIMUM_SECONDS && cue.Weight >= 0.0f &&
				   cue.Weight <= MAXIMUM_MORPH_WEIGHT;
		}
		bool ReadSpeechRow(core::ByteReader &reader, FaceSpeech &row) {
			row.StartTick = reader.ReadUInt64();
			row.Step = reader.ReadFloat();
			row.Duration = reader.ReadFloat();
			const uint16_t count = reader.ReadUInt16();
			if (reader.Failed() || count > FaceSpeech::MAXIMUM_CUES ||
				!(row.Step >= 0.0f && row.Step <= 1.0f) ||
				!(row.Duration >= 0.0f && row.Duration <= FaceSpeech::MAXIMUM_SECONDS))
				return false;
			for (uint16_t index = 0; index < count && !reader.Failed(); index++) {
				FaceCue cue;
				cue.Time = reader.ReadFloat();
				cue.Viseme = reader.ReadName();
				cue.Weight = reader.ReadFloat();
				if (!ValidCue(cue) || (index > 0 && cue.Time < row.Cues.back().Time)) return false;
				row.Cues.push_back(cue);
			}
			return !reader.Failed();
		}

		void WriteControllerRow(core::ByteWriter &writer, const FaceController &row) {
			writer.WriteName(row.Expression);
			writer.WriteName(row.Viseme);
			writer.WriteInt32(row.BlinkSeed);
			for (const float value :
				 {row.ExpressionWeight, row.VisemeWeight, row.ExpressionTime, row.VisemeTime, row.BlinkRate})
				writer.WriteFloat(value);
			writer.WriteUInt8(row.Enabled ? 1u : 0u);
		}
		bool ReadControllerRow(core::ByteReader &reader, FaceController &row) {
			row.Expression = reader.ReadName();
			row.Viseme = reader.ReadName();
			row.BlinkSeed = reader.ReadInt32();
			if (!detail::ReadClamped(reader, row.ExpressionWeight, SHARE) ||
				!detail::ReadClamped(reader, row.VisemeWeight, SHARE) ||
				!detail::ReadClamped(reader, row.ExpressionTime, PACE) ||
				!detail::ReadClamped(reader, row.VisemeTime, PACE) ||
				!detail::ReadClamped(reader, row.BlinkRate, BLINKS))
				return false;
			row.Enabled = reader.ReadUInt8() != 0;
			return !reader.Failed();
		}

		// Seconds on the clock every machine shares: the authority's ticks,
		// carried on by this machine's own between its messages.
		double SharedSeconds(const ecs::Store &store, double step, uint64_t since) {
			const ecs::WorldTime time = store.Time();
			if (const auto *authority = store.Resource<world::AuthorityTick>())
				return (static_cast<double>(authority->Tick) - static_cast<double>(since)) * step +
					   (time.Elapsed - authority->LocalElapsed);
			return (static_cast<double>(time.Tick) - static_cast<double>(since)) * step;
		}

		// The mouth shape a line asks for at `time`.
		FaceCue CueAt(const FaceSpeech &speech, float time) {
			const auto after = std::ranges::upper_bound(speech.Cues, time, {}, &FaceCue::Time);
			return after == speech.Cues.begin() ? FaceCue{} : *(after - 1);
		}

		// What is left of a gap after `delta` seconds of closing half of it
		// every `half`. Two short frames leave what one long one does.
		float LeftAfter(double delta, float half) {
			return half <= 1e-4f ? 0.0f : static_cast<float>(std::exp2(-delta / half));
		}

		void AddToTarget(std::vector<MorphWeight> &targets, core::Name name, float weight) {
			for (MorphWeight &target : targets)
				if (target.Target == name) {
					target.Weight += weight;
					return;
				}
			targets.push_back({name, weight});
		}

		// How near a pose has to be to what is asked for to be there.
		constexpr float ARRIVED = 1e-5f;

		// Moves a face's poses toward what it is asked for.
		// @return Whether they are there, and stay there.
		bool StepFace(
			const ecs::Store &store,
			ecs::Entity face,
			const FaceController &row,
			std::vector<FaceBlends::Blend> &blends,
			double delta
		) {
			core::Name viseme = row.Viseme;
			float visemeWeight = row.VisemeWeight;
			bool settled = true;
			if (const std::optional<float> time = SpeechTimeOf(store, face)) {
				settled = false;
				const FaceCue cue = CueAt(*store.Get<FaceSpeech>(face), *time);
				viseme = cue.Viseme;
				visemeWeight = cue.Weight;
			}
			const auto want = [&](core::Name pose, bool mouth) {
				if (!pose.IsValid()) return;
				const auto held = std::ranges::find(blends, pose, &FaceBlends::Blend::Pose);
				if (held == blends.end())
					blends.push_back({pose, 0.0f, mouth});
				else
					held->Mouth = mouth;
			};
			want(row.Expression, false);
			want(viseme, true);
			const float expressionLeft = LeftAfter(delta, row.ExpressionTime);
			const float visemeLeft = LeftAfter(delta, row.VisemeTime);
			for (FaceBlends::Blend &blend : blends) {
				const float goal = blend.Pose == viseme			  ? visemeWeight
								   : blend.Pose == row.Expression ? row.ExpressionWeight
																  : 0.0f;
				blend.Weight = goal + (blend.Weight - goal) * (blend.Mouth ? visemeLeft : expressionLeft);
				if (std::fabs(blend.Weight - goal) < ARRIVED) blend.Weight = goal;
				settled = settled && blend.Weight == goal;
			}
			std::erase_if(blends, [&](const FaceBlends::Blend &blend) {
				return blend.Pose != row.Expression && blend.Pose != viseme &&
					   std::fabs(blend.Weight) < 1e-3f;
			});
			return settled;
		}

		// The shape a face shows for a name, without a copy. `single` holds the target
		// of a name that no shape has.
		std::span<const MorphWeight>
		TargetsOf(const ecs::Store &store, ecs::Entity face, core::Name name, MorphWeight &single) {
			if (!name.IsValid()) return {};
			if (const FacePoses *own = store.Get<FacePoses>(face))
				for (const FacePose &pose : own->Poses)
					if (pose.Name == name) return pose.Targets;
			for (const FacePose &pose : BuiltInFacePoses())
				if (pose.Name == name) return pose.Targets;
			single = {name, 1.0f};
			return {&single, 1};
		}

		// How shut the eyes of a face are now.
		float BlinkOf(const ecs::Store &store, const FaceController &row) {
			return BlinkAt(row.BlinkSeed, row.BlinkRate, SharedSeconds(store, store.Time().Delta, 0));
		}

		void FoldMove(uint64_t &moves, uint64_t value) {
			moves = (moves ^ value) * 0x9E3779B97F4A7C15ull;
			moves ^= moves >> 32;
		}
		// Moves when a row comes or goes.
		template <class... Rows> void FoldMembers(ecs::Store &store, uint64_t &moves) {
			(store.Observe<Rows>(), ...);
			(FoldMove(moves, store.ComponentMembershipVersion<Rows>()), ...);
		}
		// Moves when a row is written.
		template <class... Rows> void FoldWrites(ecs::Store &store, uint64_t &moves) {
			(store.Observe<Rows>(), ...);
			(FoldMove(moves, store.ComponentChangeVersion<Rows>()), ...);
		}

		// Moves when a part may have to look for its faces and its animator again.
		uint64_t TreeOf(ecs::Store &store) {
			uint64_t moves = 1;
			FoldMembers<ecs::Hierarchy, Animator, Skeleton, Character, MorphWeights, FaceController>(
				store, moves
			);
			// An animator names its rig.
			FoldWrites<ecs::Hierarchy, Animator>(store, moves);
			// So does a humanoid, in a row that is written on every step for other
			// reasons.
			store.Query<const Humanoid>().Each([&](ecs::Entity, const Humanoid &humanoid) {
				FoldMove(moves, humanoid.RootPart.Id);
			});
			return moves;
		}

		ecs::Entity AnimatorIn(const ecs::Store &store, ecs::Entity holder) {
			ecs::Entity found = ecs::NULL_ENTITY;
			store.EachChild(holder, [&](ecs::Entity child) {
				if (found != ecs::NULL_ENTITY) return;
				if (store.Has<Animator>(child)) {
					found = child;
					return;
				}
				// Under a humanoid, as a character's is.
				store.EachChild(child, [&](ecs::Entity inner) {
					if (found == ecs::NULL_ENTITY && store.Has<Animator>(inner)) found = inner;
				});
			});
			return found;
		}
	}

	bool SetMorphWeight(ecs::Store &store, ecs::Entity part, core::Name target, std::optional<float> weight) {
		if (!store.Alive(part) || !target.IsValid()) return false;
		const MorphWeights *held = store.Get<MorphWeights>(part);
		MorphWeights next = held != nullptr ? *held : MorphWeights{};
		const auto found = std::ranges::find(next.Targets, target, &MorphWeight::Target);
		if (!weight) {
			if (found == next.Targets.end()) return true;
			next.Targets.erase(found);
		} else {
			if (!std::isfinite(*weight)) return false;
			const float value = std::clamp(*weight, -MAXIMUM_MORPH_WEIGHT, MAXIMUM_MORPH_WEIGHT);
			if (found != next.Targets.end()) {
				if (found->Weight == value) return true;
				found->Weight = value;
			} else {
				if (next.Targets.size() >= MorphWeights::MAXIMUM_TARGETS) return false;
				next.Targets.push_back({target, value});
			}
		}
		store.Set(part, std::move(next));
		return true;
	}

	std::optional<float> MorphWeightOf(const ecs::Store &store, ecs::Entity part, core::Name target) {
		const MorphWeights *held = store.Get<MorphWeights>(part);
		if (held == nullptr) return std::nullopt;
		const auto found = std::ranges::find(held->Targets, target, &MorphWeight::Target);
		return found == held->Targets.end() ? std::nullopt : std::optional(found->Weight);
	}

	bool SayOnFace(ecs::Store &store, ecs::Entity face, std::span<const FaceCue> cues, float duration) {
		if (store.Get<FaceController>(face) == nullptr || cues.size() > FaceSpeech::MAXIMUM_CUES ||
			!std::ranges::all_of(cues, ValidCue) ||
			!(duration >= 0.0f && duration <= FaceSpeech::MAXIMUM_SECONDS))
			return false;
		const ecs::WorldTime time = store.Time();
		FaceSpeech speech;
		speech.StartTick = time.Tick;
		speech.Step = time.Delta;
		speech.Cues.assign(cues.begin(), cues.end());
		std::ranges::stable_sort(speech.Cues, {}, &FaceCue::Time);
		speech.Duration = speech.Cues.empty() ? 0.0f
						  : duration > 0.0f
							  ? duration
							  : std::min(speech.Cues.back().Time + 0.1f, FaceSpeech::MAXIMUM_SECONDS);
		store.Set(face, std::move(speech));
		return true;
	}

	std::optional<float> SpeechTimeOf(const ecs::Store &store, ecs::Entity face) {
		const FaceSpeech *speech = store.Get<FaceSpeech>(face);
		if (speech == nullptr || speech->Cues.empty()) return std::nullopt;
		const double time = SharedSeconds(store, speech->Step, speech->StartTick);
		if (!(time >= 0.0) || time >= speech->Duration) return std::nullopt;
		return static_cast<float>(time);
	}

	bool
	SetFacePose(ecs::Store &store, ecs::Entity face, core::Name name, std::span<const MorphWeight> targets) {
		if (store.Get<FaceController>(face) == nullptr || !name.IsValid() ||
			targets.size() > FacePose::MAXIMUM_TARGETS || !std::ranges::all_of(targets, ValidMorphWeight))
			return false;
		const FacePoses *held = store.Get<FacePoses>(face);
		FacePoses next = held != nullptr ? *held : FacePoses{};
		std::erase_if(next.Poses, [&](const FacePose &pose) { return pose.Name == name; });
		if (!targets.empty()) {
			if (next.Poses.size() >= FacePoses::MAXIMUM_POSES) return false;
			next.Poses.push_back({name, {targets.begin(), targets.end()}});
		}
		store.Set(face, std::move(next));
		return true;
	}

	std::vector<MorphWeight> FacePoseOf(const ecs::Store &store, ecs::Entity face, core::Name name) {
		MorphWeight single;
		const std::span<const MorphWeight> targets = TargetsOf(store, face, name, single);
		return {targets.begin(), targets.end()};
	}

	float BlinkAt(int32_t seed, float blinksPerMinute, double seconds) {
		if (!(blinksPerMinute > 0.0f) || !(seconds >= 0.0)) return 0.0f;
		const double period =
			std::max(60.0 / static_cast<double>(std::min(blinksPerMinute, BLINKS.High)), 0.5);
		// One blink a period, somewhere in it that the period's number decides.
		const double cycle = std::floor(seconds / period);
		const double room = period - BLINK_SHUT - BLINK_OPEN;
		const double start =
			static_cast<double>(core::Random::Float(
				static_cast<uint32_t>(std::fmod(cycle, 4294967296.0)), static_cast<uint32_t>(seed)
			)) *
			room;
		const double into = seconds - cycle * period - start;
		if (into <= 0.0 || into >= BLINK_SHUT + BLINK_OPEN) return 0.0f;
		const double shut = into < BLINK_SHUT ? into / BLINK_SHUT : 1.0 - (into - BLINK_SHUT) / BLINK_OPEN;
		return static_cast<float>(shut * shut * (3.0 - 2.0 * shut));
	}

	ecs::Entity AnimatorOver(const ecs::Store &store, ecs::Entity part) {
		for (ecs::Entity walk = part; walk != ecs::NULL_ENTITY; walk = store.ParentOf(walk)) {
			if (store.Has<Animator>(walk)) return walk;
			if (store.Has<Skeleton>(walk))
				if (const ecs::Entity animator = AnimatorFor(store, walk); animator != ecs::NULL_ENTITY)
					return animator;
			if (const ecs::Entity animator = AnimatorIn(store, walk); animator != ecs::NULL_ENTITY)
				return animator;
			// A character is the outermost thing a face can belong to.
			if (store.Has<Character>(walk)) break;
		}
		return ecs::NULL_ENTITY;
	}

	const AnimatorSample *AnimatorSampleOf(const ecs::Store &store, ecs::Entity animator) {
		const AnimatorSamples *samples = store.Resource<AnimatorSamples>();
		if (samples == nullptr) return nullptr;
		const auto found = samples->Animators.find(animator);
		return found == samples->Animators.end() ? nullptr : &found->second;
	}

	namespace {
		// Finds the parts that may show weights, their faces and their animators.
		// The search for an animator goes through a whole character.
		void GatherSources(ecs::Store &store, MorphPoses &poses) {
			std::vector<ecs::Entity> parts;
			store.Query<const MorphWeights>().Each([&](ecs::Entity part, const MorphWeights &) {
				parts.push_back(part);
			});
			store.Query<const FaceController>().Each([&](ecs::Entity face, const FaceController &) {
				if (const ecs::Entity part = store.ParentOf(face); part != ecs::NULL_ENTITY)
					parts.push_back(part);
			});
			std::ranges::sort(parts, {}, &ecs::Entity::Id);
			parts.erase(std::unique(parts.begin(), parts.end()), parts.end());
			poses.Sources.clear();
			poses.Sources.reserve(parts.size());
			for (const ecs::Entity part : parts) {
				MorphPoses::Source &source = poses.Sources.emplace_back();
				source.Part = part;
				source.Animator = AnimatorOver(store, part);
				store.EachChild(part, [&](ecs::Entity face) {
					if (store.Has<FaceController>(face)) source.Faces.push_back(face);
				});
			}
			std::erase_if(poses.Parts, [&](const auto &entry) {
				return !std::ranges::binary_search(parts, entry.first.Id, {}, &ecs::Entity::Id);
			});
			poses.Gathered++;
		}
	}

	size_t UpdateFaces(ecs::Store &store) {
		if (store.Resource<MorphPoses>() == nullptr) {
			if (store.CountMatching<MorphWeights>() == 0 && store.CountMatching<FaceController>() == 0)
				return 0;
			store.SetResource(MorphPoses{});
		}
		if (store.Resource<FaceBlends>() == nullptr) store.SetResource(FaceBlends{});
		MorphPoses &poses = *store.ResourceMutable<MorphPoses>();
		FaceBlends &blends = *store.ResourceMutable<FaceBlends>();
		const double elapsed = store.Time().Elapsed;
		const double delta = std::clamp(elapsed - poses.Elapsed, 0.0, LONGEST_FACE_STEP);
		poses.Elapsed = elapsed;

		if (const uint64_t tree = TreeOf(store); poses.Tree != tree) {
			GatherSources(store, poses);
			std::erase_if(blends.Faces, [&](const auto &entry) {
				return !store.Has<FaceController>(entry.first);
			});
			poses.Tree = tree;
		}
		uint64_t rows = 1;
		FoldWrites<MorphWeights, FaceController, FacePoses, FaceSpeech>(store, rows);
		FoldMembers<FacePoses, FaceSpeech>(store, rows);
		if (std::exchange(poses.Rows, rows) != rows)
			for (MorphPoses::Source &source : poses.Sources)
				source.Settled = false;

		size_t count = 0;
		for (MorphPoses::Source &source : poses.Sources) {
			const MorphWeights *authored = store.Get<MorphWeights>(source.Part);
			if (source.Faces.empty() && (authored == nullptr || authored->Targets.empty())) {
				poses.Parts.erase(source.Part);
				continue;
			}
			count++;
			const AnimatorSample *sample = AnimatorSampleOf(store, source.Animator);
			const bool curved = sample != nullptr && !sample->Curves.empty();
			if (source.Settled && !curved && std::ranges::none_of(source.Faces, [&](ecs::Entity face) {
					const FaceController &row = *store.Get<FaceController>(face);
					return row.Enabled && (SpeechTimeOf(store, face) || BlinkOf(store, row) > 0.0f);
				}))
				continue;
			poses.Worked++;
			source.Settled = !curved;

			std::vector<MorphWeight> &shown = poses.Parts[source.Part];
			shown.clear();
			if (authored != nullptr) shown = authored->Targets;
			if (curved)
				for (const AnimatorCurve &curve : sample->Curves) {
					const auto held = std::ranges::find(shown, curve.Name, &MorphWeight::Target);
					if (held == shown.end())
						shown.push_back({curve.Name, curve.Value * curve.Weight});
					else
						held->Weight += (curve.Value - held->Weight) * curve.Weight;
				}
			for (const ecs::Entity face : source.Faces) {
				const FaceController &row = *store.Get<FaceController>(face);
				if (!row.Enabled) continue;
				std::vector<FaceBlends::Blend> &held = blends.Faces[face];
				source.Settled = StepFace(store, face, row, held, delta) && source.Settled;
				std::vector<MorphWeight> added;
				MorphWeight single;
				for (const FaceBlends::Blend &blend : held)
					for (const MorphWeight &target : TargetsOf(store, face, blend.Pose, single))
						AddToTarget(added, target.Target, target.Weight * blend.Weight);
				static const core::Name BLINK("Blink");
				if (const float shut = BlinkOf(store, row); shut > 0.0f) {
					source.Settled = false;
					for (const MorphWeight &target : TargetsOf(store, face, BLINK, single))
						AddToTarget(added, target.Target, target.Weight * shut);
				}
				// Shapes that share a target meet at the whole of it, never past.
				for (const MorphWeight &target : added)
					AddToTarget(shown, target.Target, std::clamp(target.Weight, -1.0f, 1.0f));
			}
			for (MorphWeight &target : shown)
				target.Weight = std::isfinite(target.Weight)
									? std::clamp(target.Weight, -MAXIMUM_MORPH_WEIGHT, MAXIMUM_MORPH_WEIGHT)
									: 0.0f;
		}
		core::FrameGraph::Count("faces shown", core::ProfileCategory::Animation, static_cast<double>(count));
		return count;
	}

	void RegisterFaceSystem(ecs::Scheduler &scheduler) {
		if (scheduler.HasSystem("scene.faces", ecs::Phase::PreRender)) return;
		scheduler.Add(
			"scene.faces",
			ecs::Phase::PreRender,
			[](ecs::Store &store) { (void)UpdateFaces(store); },
			ecs::SystemOrder{{}, {}, {}, {"evaluate-animations"}}
		);
		scheduler.SetCategory("scene.faces", core::ProfileCategory::Animation);
	}

	void RegisterFaceComponents() {
		RegisterFaceRow<MorphWeights, WriteMorphRow, ReadMorphRow>("scene.MorphWeights");
		RegisterFaceRow<FaceController, WriteControllerRow, ReadControllerRow>("scene.FaceController");
		RegisterFaceRow<FacePoses, WritePosesRow, ReadPosesRow>("scene.FacePoses");
		RegisterFaceRow<FaceSpeech, WriteSpeechRow, ReadSpeechRow>("scene.FaceSpeech");
		detail::RegisterUnsavedRow<MorphPoses>("scene.MorphPoses");
		detail::RegisterUnsavedRow<FaceBlends>("scene.FaceBlends");
		detail::RegisterUnsavedRow<AnimatorSamples>("scene.AnimatorSamples");
	}

	void RegisterFaceClasses(ecs::ClassId instance) {
		using Classes = ecs::Classes;
		const ecs::ClassId face =
			Classes::Register("FaceController", instance, std::array{ecs::Components::Of<FaceController>()});
		Classes::Property<&FaceController::Expression>(face, "Expression");
		Classes::ClampedProperty<&FaceController::ExpressionWeight, SHARE.Low, SHARE.High>(
			face, "ExpressionWeight"
		);
		Classes::ClampedProperty<&FaceController::ExpressionTime, PACE.Low, PACE.High>(
			face, "ExpressionTime"
		);
		Classes::Property<&FaceController::Viseme>(face, "Viseme");
		Classes::ClampedProperty<&FaceController::VisemeWeight, SHARE.Low, SHARE.High>(face, "VisemeWeight");
		Classes::ClampedProperty<&FaceController::VisemeTime, PACE.Low, PACE.High>(face, "VisemeTime");
		Classes::ClampedProperty<&FaceController::BlinkRate, BLINKS.Low, BLINKS.High>(face, "BlinkRate");
		Classes::Property<&FaceController::BlinkSeed>(face, "BlinkSeed");
		Classes::Property<&FaceController::Enabled>(face, "Enabled");
		TagDeclaredProperties(face, core::Name("Animation"));
		constexpr ecs::PropertyDoc DOCS[] = {
			{"Expression",
			 "The expression held: Smile, Laugh, Sad, Angry, Surprised, Afraid, Disgusted, Worried, "
			 "Tired, a pose set with SetPose, or a morph target's own name. Empty is none."},
			{"ExpressionWeight", "How much of the expression shows, 0 to 1."},
			{"ExpressionTime", "Seconds for an expression to cover half of its way in or out."},
			{"Viseme",
			 "A mouth shape held under a script's own timing: sil, PP, FF, TH, DD, kk, CH, SS, nn, RR, "
			 "aa, E, ih, oh or ou. A line from SayLine covers it."},
			{"VisemeWeight", "How much of Viseme shows, 0 to 1."},
			{"VisemeTime", "Seconds for a mouth shape to cover half of its way in or out."},
			{"BlinkRate", "Blinks a minute, at times BlinkSeed decides; 0 never blinks."},
			{"BlinkSeed", "Two faces with different seeds do not blink together."},
			{"Enabled", "Whether this face adds anything to its part."},
		};
		Classes::Document(face, DOCS);
	}
}
