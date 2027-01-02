// The built-in face shapes.
//
// Expressions and mouth shapes are written against the 52 target names Apple's
// face tracking uses, which most tools that make faces can export. The mouth
// shapes are the 15 of the Oculus lip sync set, the names speech tools write.
// The weights are this engine's own, set by eye.

#include <engine/scene/characters/Faces.hpp>

#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::scene {
	namespace {
		using Shape = std::initializer_list<std::pair<std::string_view, float>>;

		std::vector<FacePose> MakeFacePoses() {
			std::vector<FacePose> poses;
			const auto add = [&](std::string_view name, Shape shape) {
				FacePose pose{core::Name(name), {}};
				for (const auto &[target, weight] : shape)
					pose.Targets.push_back({core::Name(target), weight});
				poses.push_back(std::move(pose));
			};
			// The same weight on both sides of the face.
			const auto both = [&](std::string_view name, Shape sided, Shape middle) {
				FacePose pose{core::Name(name), {}};
				for (const auto &[target, weight] : sided)
					for (const std::string_view side : {"Left", "Right"})
						pose.Targets.push_back({core::Name(std::string(target) + std::string(side)), weight});
				for (const auto &[target, weight] : middle)
					pose.Targets.push_back({core::Name(target), weight});
				poses.push_back(std::move(pose));
			};

			both("Smile", {{"mouthSmile", 0.8f}, {"cheekSquint", 0.5f}, {"eyeSquint", 0.25f}}, {});
			both(
				"Laugh",
				{{"mouthSmile", 1.0f}, {"cheekSquint", 0.8f}, {"eyeSquint", 0.6f}, {"mouthUpperUp", 0.4f}},
				{{"jawOpen", 0.45f}}
			);
			both("Sad", {{"mouthFrown", 0.8f}, {"mouthLowerDown", 0.15f}}, {{"browInnerUp", 0.8f}});
			both(
				"Angry",
				{{"browDown", 1.0f}, {"noseSneer", 0.45f}, {"eyeSquint", 0.35f}, {"mouthPress", 0.5f}},
				{}
			);
			both(
				"Surprised",
				{{"browOuterUp", 0.9f}, {"eyeWide", 0.8f}},
				{{"browInnerUp", 0.9f}, {"jawOpen", 0.5f}}
			);
			both(
				"Afraid",
				{{"eyeWide", 1.0f}, {"mouthStretch", 0.6f}, {"browOuterUp", 0.3f}},
				{{"browInnerUp", 1.0f}, {"jawOpen", 0.2f}}
			);
			both("Disgusted", {{"noseSneer", 0.9f}, {"mouthUpperUp", 0.5f}, {"browDown", 0.5f}}, {});
			both("Worried", {{"mouthFrown", 0.3f}, {"mouthPress", 0.3f}}, {{"browInnerUp", 0.9f}});
			both("Tired", {{"eyeBlink", 0.45f}, {"mouthFrown", 0.2f}}, {});

			add("sil", {});
			both("PP", {{"mouthPress", 0.4f}}, {{"mouthClose", 0.05f}, {"mouthPucker", 0.15f}});
			both("FF", {{"mouthUpperUp", 0.2f}}, {{"mouthRollLower", 0.6f}, {"jawOpen", 0.08f}});
			both("TH", {{"mouthLowerDown", 0.2f}}, {{"tongueOut", 0.4f}, {"jawOpen", 0.15f}});
			both("DD", {{"mouthLowerDown", 0.3f}, {"mouthStretch", 0.1f}}, {{"jawOpen", 0.18f}});
			both("kk", {{"mouthLowerDown", 0.25f}, {"mouthStretch", 0.15f}}, {{"jawOpen", 0.22f}});
			add("CH", {{"mouthFunnel", 0.6f}, {"mouthPucker", 0.2f}, {"jawOpen", 0.1f}});
			both("SS", {{"mouthStretch", 0.35f}, {"mouthLowerDown", 0.25f}}, {{"jawOpen", 0.05f}});
			both("nn", {{"mouthLowerDown", 0.2f}}, {{"jawOpen", 0.12f}});
			add("RR", {{"mouthPucker", 0.35f}, {"mouthFunnel", 0.25f}, {"jawOpen", 0.12f}});
			both("aa", {{"mouthLowerDown", 0.25f}}, {{"jawOpen", 0.6f}});
			both("E", {{"mouthStretch", 0.4f}, {"mouthSmile", 0.2f}}, {{"jawOpen", 0.3f}});
			both("ih", {{"mouthStretch", 0.3f}, {"mouthSmile", 0.25f}}, {{"jawOpen", 0.2f}});
			add("oh", {{"mouthFunnel", 0.6f}, {"jawOpen", 0.4f}});
			add("ou", {{"mouthPucker", 0.8f}, {"mouthFunnel", 0.3f}, {"jawOpen", 0.15f}});

			both("Blink", {{"eyeBlink", 1.0f}}, {});
			return poses;
		}
	}

	std::span<const FacePose> BuiltInFacePoses() {
		static const std::vector<FacePose> poses = MakeFacePoses();
		return poses;
	}
}
