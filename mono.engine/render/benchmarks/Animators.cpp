// What posing a crowd costs the CPU in one frame: a hundred animators on the locomotion
// set's rig, each at another place in its clip.
//
// The figure to read is the call over `ANIMATORS`: one animator with all its joints.

#include <engine/assets/CompressedAnimation.hpp>
#include <engine/assets/LocomotionSet.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/presentation/Animation.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/testing/Bench.hpp>

#include <cmath>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.render.bench.animators")

namespace render_animators_bench {
	using namespace engine;
	using core::Name;

	constexpr int ANIMATORS = 100;
	constexpr int FRAMES = 60;
	constexpr const char *RIG = "bench.rig";

	class Crowd {
	  public:
		// @param clips  How many clips every animator blends, one or two.
		// @param packed Whether the clips are compressed.
		Crowd(int clips, bool packed) {
			scene::RegisterSceneClasses();
			render::RegisterPresentationComponents();
			const auto rig = assets::LocomotionRig();
			const auto library = assets::MakeLocomotionSet();
			std::vector<ecs::Entity> played;
			for (const assets::LocomotionClip &clip : library) {
				if (!clip.Looped || static_cast<int>(played.size()) == clips) continue;
				if (packed) {
					assets::CompressedAnimation small;
					std::string error;
					if (!assets::CompressAnimation(rig, clip.Clip, {}, small, error))
						throw std::runtime_error(error);
					Need(
						render::RecordAnimation(
							World, Name(clip.Name), assets::PlayableClip(std::move(small))
						)
					);
				} else {
					Need(render::RecordAnimation(World, Name(clip.Name), clip.Clip));
				}
				const ecs::Entity row = Make("Animation", ecs::NULL_ENTITY);
				World.Set(row, scene::AnimationClip{Name(clip.Name), Name(RIG)});
				played.push_back(row);
				Durations.push_back(clip.Clip.Duration);
			}
			Need(static_cast<int>(played.size()) == clips);
			for (int at = 0; at < ANIMATORS; at++) {
				const ecs::Entity body = Make("MeshPart", ecs::NULL_ENTITY);
				World.Set(body, scene::Skeleton{Name(RIG), static_cast<uint16_t>(rig.size()), {}});
				for (size_t joint = 0; joint < rig.size(); joint++) {
					const ecs::Entity bone = Make("Bone", body);
					scene::Bone value;
					value.Rest = rig[joint].Rest;
					value.Joint = static_cast<uint16_t>(joint);
					value.ParentJoint = rig[joint].Parent;
					World.Set(bone, value);
				}
				const ecs::Entity animator = Make("Animator", body);
				for (const ecs::Entity clip : played) {
					const ecs::Entity track = Make("AnimationTrack", animator);
					scene::AnimationTrack playing;
					playing.Clip = clip;
					playing.Weight = 1.0f / static_cast<float>(clips);
					playing.FadeTime = 0;
					playing.Playing = true;
					World.Set(track, playing);
					Tracks.push_back(track);
				}
			}
			// Gathers who sits under whom, which a later frame reuses.
			Need(Frame() != 0);
		}

		// Moves every clip on by a sixtieth and poses the crowd.
		size_t Frame() {
			Shown++;
			for (size_t at = 0; at < Tracks.size(); at++) {
				const float duration = Durations[at % Durations.size()];
				World.GetMutable<scene::AnimationTrack>(Tracks[at])->TimePosition =
					std::fmod(static_cast<float>(Shown) / 60.0f + static_cast<float>(at) * 0.037f, duration);
			}
			return render::EvaluateAnimations(World);
		}

	  private:
		static void Need(bool held) {
			if (!held) throw std::runtime_error("the crowd was not made");
		}
		ecs::Entity Make(std::string_view kind, ecs::Entity parent) {
			const ecs::Entity made = World.CreateInstance(ecs::Classes::Find(Name(kind)), kind);
			if (parent != ecs::NULL_ENTITY) Need(World.SetParent(made, parent));
			return made;
		}

		ecs::Store World{"bench.animators"};
		std::vector<ecs::Entity> Tracks;
		std::vector<float> Durations;
		uint64_t Shown = 0;
	};

	void Show(Crowd &crowd) {
		size_t posed = 0;
		for (int frame = 0; frame < FRAMES; frame++)
			posed += crowd.Frame();
		testing::Consume(posed);
	}
}

BENCH("100 animators, one clip each", render_animators_bench::FRAMES) {
	static render_animators_bench::Crowd crowd(1, false);
	render_animators_bench::Show(crowd);
}
BENCH("100 animators, one compressed clip each", render_animators_bench::FRAMES) {
	static render_animators_bench::Crowd crowd(1, true);
	render_animators_bench::Show(crowd);
}
BENCH("100 animators, two clips blended", render_animators_bench::FRAMES) {
	static render_animators_bench::Crowd crowd(2, false);
	render_animators_bench::Show(crowd);
}
