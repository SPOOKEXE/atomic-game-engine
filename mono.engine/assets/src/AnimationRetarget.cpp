#include <engine/assets/AnimationPose.hpp>
#include <engine/assets/AnimationRetarget.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <limits>
#include <optional>
#include <set>
#include <string_view>
#include <utility>

namespace engine::assets {
	namespace {
		using core::CFrame;
		using core::Vector3;

		// The parts of a body rigs agree on, whatever they call them.
		enum class Part : uint8_t {
			None,
			Root,
			Hips,
			Spine,
			Chest,
			Neck,
			Head,
			Shoulder,
			UpperArm,
			LowerArm,
			Hand,
			UpperLeg,
			LowerLeg,
			Foot,
			Toe,
		};

		struct BodyPart {
			Part Which = Part::None;
			// -1 left, 1 right, 0 neither.
			int Side = 0;

			bool operator==(const BodyPart &) const = default;
		};

		BodyPart PartOf(std::string_view name) {
			if (const size_t colon = name.rfind(':'); colon != std::string_view::npos)
				name.remove_prefix(colon + 1);
			std::string text;
			for (const char letter : name)
				text += static_cast<char>(std::tolower(static_cast<unsigned char>(letter)));
			BodyPart part;
			const auto side = [&](std::string_view left, std::string_view right, bool front) {
				for (const auto &[word, which] : {std::pair{left, -1}, std::pair{right, 1}}) {
					if (part.Side != 0 || text.size() <= word.size()) continue;
					if (front ? text.starts_with(word) : text.ends_with(word)) {
						part.Side = which;
						text.erase(front ? 0 : text.size() - word.size(), word.size());
					}
				}
			};
			side("left", "right", true);
			side("l_", "r_", true);
			side("_l", "_r", false);
			side(".l", ".r", false);
			side("_left", "_right", false);
			std::erase_if(text, [](char letter) {
				return std::isalpha(static_cast<unsigned char>(letter)) == 0;
			});

			struct Word {
				std::string_view Text;
				Part Plain, Sided;
			};
			static constexpr std::array WORDS{
				Word{"root", Part::Root, Part::None},
				Word{"humanoidrootpart", Part::Root, Part::None},
				Word{"hips", Part::Hips, Part::UpperLeg},
				Word{"hip", Part::Hips, Part::UpperLeg},
				Word{"pelvis", Part::Hips, Part::None},
				Word{"lowertorso", Part::Hips, Part::None},
				Word{"spine", Part::Spine, Part::None},
				Word{"abdomen", Part::Spine, Part::None},
				Word{"chest", Part::Chest, Part::None},
				Word{"upperchest", Part::Chest, Part::None},
				Word{"uppertorso", Part::Chest, Part::None},
				Word{"torso", Part::Chest, Part::None},
				Word{"neck", Part::Neck, Part::None},
				Word{"head", Part::Head, Part::None},
				Word{"shoulder", Part::None, Part::Shoulder},
				Word{"clavicle", Part::None, Part::Shoulder},
				Word{"collar", Part::None, Part::Shoulder},
				Word{"upperarm", Part::None, Part::UpperArm},
				Word{"arm", Part::None, Part::UpperArm},
				Word{"lowerarm", Part::None, Part::LowerArm},
				Word{"forearm", Part::None, Part::LowerArm},
				Word{"elbow", Part::None, Part::LowerArm},
				Word{"hand", Part::None, Part::Hand},
				Word{"wrist", Part::None, Part::Hand},
				Word{"upperleg", Part::None, Part::UpperLeg},
				Word{"upleg", Part::None, Part::UpperLeg},
				Word{"thigh", Part::None, Part::UpperLeg},
				Word{"lowerleg", Part::None, Part::LowerLeg},
				Word{"leg", Part::None, Part::LowerLeg},
				Word{"shin", Part::None, Part::LowerLeg},
				Word{"calf", Part::None, Part::LowerLeg},
				Word{"knee", Part::None, Part::LowerLeg},
				Word{"foot", Part::None, Part::Foot},
				Word{"ankle", Part::None, Part::Foot},
				Word{"toe", Part::None, Part::Toe},
				Word{"toes", Part::None, Part::Toe},
				Word{"toebase", Part::None, Part::Toe},
				Word{"ball", Part::None, Part::Toe},
			};
			for (const Word &word : WORDS)
				if (word.Text == text) part.Which = part.Side == 0 ? word.Plain : word.Sided;
			return part;
		}

		// Every joint's part, with a rig's missing parts filled from its nearest:
		// the last of several spines is a chest, and a rig with no upper arm swings
		// it from the shoulder.
		std::vector<BodyPart> PartsOf(std::span<const MeshJoint> rig) {
			std::vector<BodyPart> parts;
			for (const MeshJoint &joint : rig)
				parts.push_back(PartOf(joint.Name));
			const auto has = [&](BodyPart part) { return std::ranges::find(parts, part) != parts.end(); };
			if (!has({Part::Chest, 0}) && std::ranges::count(parts, BodyPart{Part::Spine, 0}) > 1)
				for (size_t joint = parts.size(); joint-- > 0;)
					if (parts[joint] == BodyPart{Part::Spine, 0}) {
						parts[joint].Which = Part::Chest;
						break;
					}
			for (const int side : {-1, 1})
				if (!has({Part::UpperArm, side}))
					std::ranges::replace(
						parts, BodyPart{Part::Shoulder, side}, BodyPart{Part::UpperArm, side}
					);
			return parts;
		}

		Vector3 PositionOf(const std::vector<CFrame> &placed, uint16_t joint) {
			return placed[joint].Position;
		}

		std::vector<CFrame> RestOf(std::span<const MeshJoint> rig) {
			const std::vector<CFrame> still(rig.size());
			std::vector<CFrame> placed(rig.size());
			PlaceJoints(rig, still, placed);
			return placed;
		}

		bool Holds(std::span<const MeshJoint> rig, uint16_t ancestor, uint16_t joint) {
			for (; joint != MeshJoint::NO_PARENT; joint = rig[joint].Parent)
				if (joint == ancestor) return true;
			return false;
		}

		struct Pair {
			uint16_t Source = 0, Target = 0;
			const RetargetBone *Named = nullptr;
		};

		// The first joint with paired bones down more than one of its branches: the
		// hips, on anything with legs. Helper chains nobody paired do not count.
		uint16_t
		FirstFork(std::span<const MeshJoint> rig, const std::vector<Pair> &pairs, uint16_t Pair::*side) {
			for (uint16_t joint = 0; joint < rig.size(); joint++) {
				int branches = 0;
				for (uint16_t child = 0; child < rig.size(); child++)
					branches +=
						rig[child].Parent == joint && std::ranges::any_of(pairs, [&](const Pair &pair) {
							return Holds(rig, child, pair.*side);
						});
				if (branches > 1) return joint;
			}
			return pairs.front().*side;
		}

		// Resolves a map's names, in target order, or names the bone that is wrong.
		std::optional<std::vector<Pair>> Resolve(
			std::span<const MeshJoint> source,
			std::span<const MeshJoint> target,
			const RetargetMap &map,
			std::string &error
		) {
			std::vector<Pair> pairs;
			for (const RetargetBone &bone : map.Bones) {
				const Pair pair{JointNamed(source, bone.Source), JointNamed(target, bone.Target), &bone};
				if (pair.Source == MeshJoint::NO_PARENT) {
					error = "the source rig has no bone named " + bone.Source;
					return std::nullopt;
				}
				if (pair.Target == MeshJoint::NO_PARENT) {
					error = "the target rig has no bone named " + bone.Target;
					return std::nullopt;
				}
				pairs.push_back(pair);
			}
			std::ranges::sort(pairs, {}, &Pair::Target);
			if (const auto twice = std::ranges::adjacent_find(pairs, {}, &Pair::Target);
				twice != pairs.end()) {
				error = "two source bones drive " + twice->Named->Target;
				return std::nullopt;
			}
			return pairs;
		}

		// The turn about Y that brings the source's left and right onto the target's.
		CFrame FacingBetween(
			std::span<const MeshJoint> source,
			const std::vector<CFrame> &sourceRest,
			const std::vector<CFrame> &targetRest,
			const std::vector<Pair> &pairs
		) {
			const std::vector<BodyPart> parts = PartsOf(source);
			for (const Part part : {Part::UpperLeg, Part::UpperArm}) {
				const Pair *left = nullptr, *right = nullptr;
				for (const Pair &pair : pairs) {
					if (parts[pair.Source] == BodyPart{part, -1}) left = &pair;
					if (parts[pair.Source] == BodyPart{part, 1}) right = &pair;
				}
				if (left == nullptr || right == nullptr) continue;
				const auto across = [](const std::vector<CFrame> &rest, uint16_t from, uint16_t to) {
					const Vector3 way = PositionOf(rest, to) - PositionOf(rest, from);
					return std::atan2(way.X, way.Z);
				};
				return CFrame::FromAxisAngle(
					Vector3::YAxis,
					across(targetRest, left->Target, right->Target) -
						across(sourceRest, left->Source, right->Source)
				);
			}
			return {};
		}
	}

	std::vector<RetargetBone>
	MatchBones(std::span<const MeshJoint> source, std::span<const MeshJoint> target) {
		const std::vector<BodyPart> from = PartsOf(source), to = PartsOf(target);
		std::vector<RetargetBone> bones;
		std::set<std::string_view> taken;
		for (size_t joint = 0; joint < target.size(); joint++) {
			// The same name is the same bone, whatever it is a part of.
			uint16_t match = JointNamed(source, target[joint].Name);
			if (match == MeshJoint::NO_PARENT && to[joint].Which != Part::None) {
				const auto found = std::ranges::find(from, to[joint]);
				if (found != from.end()) match = static_cast<uint16_t>(found - from.begin());
			}
			if (match == MeshJoint::NO_PARENT || !taken.insert(source[match].Name).second) continue;
			bones.push_back({source[match].Name, target[joint].Name, {}});
		}
		return bones;
	}

	float TravelScaleOf(
		std::span<const MeshJoint> source, std::span<const MeshJoint> target, const RetargetMap &map
	) {
		if (map.TravelScale > 0.0f) return map.TravelScale;
		std::string error;
		const auto pairs = Resolve(source, target, map, error);
		if (!pairs || pairs->empty() || !ValidRig(source) || !ValidRig(target)) return 1.0f;
		// How far the lowest paired bone hangs under the fork.
		const auto drop = [&](std::span<const MeshJoint> rig, uint16_t Pair::*side) {
			const std::vector<CFrame> rest = RestOf(rig);
			float lowest = 0.0f;
			const float height = rest[FirstFork(rig, *pairs, side)].Position.Y;
			for (const Pair &pair : *pairs)
				lowest = std::max(lowest, height - rest[pair.*side].Position.Y);
			return lowest;
		};
		const float before = drop(source, &Pair::Source), after = drop(target, &Pair::Target);
		return before > 1e-4f && after > 1e-4f ? after / before : 1.0f;
	}

	bool RetargetClip(
		std::span<const MeshJoint> source,
		std::span<const MeshJoint> target,
		const RetargetMap &map,
		const AnimationData &clip,
		AnimationData &out,
		std::string &error
	) {
		const auto refuse = [&](std::string why) {
			error = std::move(why);
			return false;
		};
		if (!ValidRig(source)) return refuse("the source rig is not one a clip can drive");
		if (!ValidRig(target)) return refuse("the target rig is not one a clip can drive");
		if (!clip.IsValid()) return refuse("the clip is not valid");
		if (clip.Channels.back().Joint >= source.size())
			return refuse("the clip drives a joint the source rig does not have");
		if (map.Bones.empty() || map.Bones.size() > RetargetMap::MAXIMUM_BONES)
			return refuse("a retarget map names 1 to 256 bones");
		if (!std::isfinite(map.TravelScale) || map.TravelScale < 0.0f || map.TravelScale > 1000.0f)
			return refuse("the travel scale is out of range");
		const std::optional<std::vector<Pair>> resolved = Resolve(source, target, map, error);
		if (!resolved) return false;
		const std::vector<Pair> &pairs = *resolved;

		std::set<float> times;
		for (const AnimationChannel &channel : clip.Channels)
			for (const AnimationKeyframe &key : channel.Keys)
				times.insert(key.Time);
		if (times.size() * pairs.size() > Animation::MAXIMUM_KEYS ||
			times.size() > Animation::MAXIMUM_KEYS_PER_CHANNEL)
			return refuse("the clip has too many keys to rewrite");

		const std::vector<CFrame> sourceRest = RestOf(source), targetRest = RestOf(target);
		const CFrame facing = FacingBetween(source, sourceRest, targetRest, pairs);
		const float travel = TravelScaleOf(source, target, map);
		const uint16_t fork = FirstFork(source, pairs, &Pair::Source);

		// What each pair turns the target's rest by before the source's motion.
		std::vector<CFrame> correction(pairs.size());
		for (size_t index = 0; index < pairs.size(); index++) {
			const Pair &pair = pairs[index];
			// The nearest paired bones below: one of them says which way this points.
			const Pair *below = nullptr;
			bool forked = false;
			for (const Pair &other : pairs) {
				if (&other == &pair || !Holds(target, pair.Target, other.Target) ||
					!Holds(source, pair.Source, other.Source))
					continue;
				const bool nearest = std::ranges::none_of(pairs, [&](const Pair &between) {
					return &between != &pair && &between != &other &&
						   Holds(target, pair.Target, between.Target) &&
						   Holds(target, between.Target, other.Target);
				});
				if (!nearest) continue;
				forked = forked || below != nullptr;
				below = &other;
			}
			if (below != nullptr && !forked) {
				const Vector3 wanted = facing.VectorToWorldSpace(
					PositionOf(sourceRest, below->Source) - PositionOf(sourceRest, pair.Source)
				);
				const Vector3 points =
					PositionOf(targetRest, below->Target) - PositionOf(targetRest, pair.Target);
				if (wanted.Magnitude() > 1e-4f && points.Magnitude() > 1e-4f)
					correction[index] = CFrame::FromRotationBetweenVectors(points.Unit(), wanted.Unit());
			} else if (below == nullptr) {
				// A hand lies along the forearm it hangs from.
				for (size_t above = 0; above < index; above++)
					if (Holds(target, pairs[above].Target, pair.Target))
						correction[index] = correction[above];
			}
		}
		for (size_t index = 0; index < pairs.size(); index++)
			correction[index] = pairs[index].Named->Adjust.RotationOnly() * correction[index].RotationOnly();

		AnimationData made;
		made.Duration = clip.Duration;
		made.Markers = clip.Markers;
		made.Curves = clip.Curves;
		made.Channels.resize(pairs.size());
		for (size_t index = 0; index < pairs.size(); index++) {
			made.Channels[index].Joint = pairs[index].Target;
			made.Channels[index].Keys.reserve(times.size());
		}

		std::vector<CFrame> offsets(source.size()), placed(source.size()), posed(target.size());
		for (const float time : times) {
			SampleOffsets(clip, time, offsets);
			PlaceJoints(source, offsets, placed);
			size_t next = 0;
			for (uint16_t joint = 0; joint < target.size(); joint++) {
				const uint16_t parent = target[joint].Parent;
				const CFrame rest =
					parent == MeshJoint::NO_PARENT ? target[joint].Rest : posed[parent] * target[joint].Rest;
				if (next == pairs.size() || pairs[next].Target != joint) {
					posed[joint] = rest;
					continue;
				}
				const uint16_t from = pairs[next].Source;
				const CFrame turned = placed[from].RotationOnly() * sourceRest[from].RotationOnly().Inverse();
				const CFrame wanted =
					facing * turned * facing.Inverse() * correction[next] * targetRest[joint].RotationOnly();
				CFrame offset = (rest.RotationOnly().Inverse() * wanted).Orthonormalize();
				offset.Position = {};
				if (Holds(source, from, fork)) {
					// Travel is told in the rest pose's space, which both rigs share.
					const Vector3 moved = sourceRest[from].VectorToWorldSpace(offsets[from].Position);
					offset.Position =
						targetRest[joint].VectorToObjectSpace(facing.VectorToWorldSpace(moved)) * travel;
				}
				std::vector<AnimationKeyframe> &keys = made.Channels[next].Keys;
				if (!keys.empty() && glm::dot(keys.back().Transform.Rotation(), offset.Rotation()) < 0.0f)
					offset = CFrame(offset.Position, -offset.Rotation());
				keys.push_back({time, offset});
				posed[joint] = rest * offset;
				next++;
			}
		}
		// A channel that never leaves rest is what no channel means.
		std::erase_if(made.Channels, [](const AnimationChannel &channel) {
			return std::ranges::all_of(channel.Keys, [](const AnimationKeyframe &key) {
				return key.Transform.Position.Magnitude() < 1e-6f &&
					   std::abs(key.Transform.QuaternionW) > 1.0f - 1e-7f;
			});
		});
		if (made.Channels.empty()) made.Channels.push_back({pairs.front().Target, {{0.0f, {}}}});
		if (!made.IsValid()) return refuse("the rewritten clip came out malformed");
		out = std::move(made);
		return true;
	}

	namespace {
		constexpr size_t MAXIMUM_BONE_NAME = 256;

		void WritePlacement(core::ByteWriter &writer, const core::CFrame &frame) {
			for (const float value :
				 {frame.Position.X,
				  frame.Position.Y,
				  frame.Position.Z,
				  frame.QuaternionX,
				  frame.QuaternionY,
				  frame.QuaternionZ,
				  frame.QuaternionW})
				writer.WriteFloat(value);
		}

		core::CFrame ReadPlacement(core::ByteReader &reader) {
			core::CFrame frame;
			for (float *value :
				 {&frame.Position.X,
				  &frame.Position.Y,
				  &frame.Position.Z,
				  &frame.QuaternionX,
				  &frame.QuaternionY,
				  &frame.QuaternionZ,
				  &frame.QuaternionW}) {
				*value = reader.ReadFloat();
				if (!std::isfinite(*value)) reader.Fail();
			}
			const float length =
				frame.QuaternionX * frame.QuaternionX + frame.QuaternionY * frame.QuaternionY +
				frame.QuaternionZ * frame.QuaternionZ + frame.QuaternionW * frame.QuaternionW;
			if (!(std::fabs(length - 1.0f) < 1e-2f)) reader.Fail();
			return frame;
		}

		std::string ReadBoneName(core::ByteReader &reader) {
			const std::string_view text = reader.ReadString();
			if (text.size() > MAXIMUM_BONE_NAME) reader.Fail();
			return reader.Failed() ? std::string() : std::string(text);
		}

		void WriteRig(core::ByteWriter &writer, const std::vector<MeshJoint> &rig) {
			writer.WriteUInt16(static_cast<uint16_t>(rig.size()));
			for (const MeshJoint &joint : rig) {
				writer.WriteString(joint.Name);
				writer.WriteUInt16(joint.Parent);
				WritePlacement(writer, joint.Rest);
				WritePlacement(writer, joint.InverseBind);
			}
		}

		std::vector<MeshJoint> ReadRig(core::ByteReader &reader) {
			std::vector<MeshJoint> rig;
			const uint16_t joints = reader.ReadUInt16();
			if (joints > Animation::MAXIMUM_JOINTS) reader.Fail();
			for (uint16_t index = 0; index < joints && !reader.Failed(); index++) {
				MeshJoint joint;
				joint.Name = ReadBoneName(reader);
				joint.Parent = reader.ReadUInt16();
				joint.Rest = ReadPlacement(reader);
				joint.InverseBind = ReadPlacement(reader);
				rig.push_back(std::move(joint));
			}
			if (!reader.Failed() && !ValidRig(rig)) reader.Fail();
			return rig;
		}
	}

	bool RetargetProfileData::Write(core::ByteWriter &writer) const {
		const auto named = [](const std::string &name) { return name.size() <= MAXIMUM_BONE_NAME; };
		if (!ValidRig(Source) || !ValidRig(Target) || !named(SourceRig) || !named(TargetRig) ||
			Map.Bones.size() > RetargetMap::MAXIMUM_BONES || !std::isfinite(Map.TravelScale) ||
			!std::ranges::all_of(Source, named, &MeshJoint::Name) ||
			!std::ranges::all_of(Target, named, &MeshJoint::Name) ||
			!std::ranges::all_of(Map.Bones, [&](const RetargetBone &bone) {
				return named(bone.Source) && named(bone.Target);
			}))
			return false;
		writer.WriteUInt32(MAGIC);
		writer.WriteUInt16(VERSION);
		writer.WriteString(SourceRig);
		writer.WriteString(TargetRig);
		WriteRig(writer, Source);
		WriteRig(writer, Target);
		writer.WriteFloat(Map.TravelScale);
		writer.WriteUInt16(static_cast<uint16_t>(Map.Bones.size()));
		for (const RetargetBone &bone : Map.Bones) {
			writer.WriteString(bone.Source);
			writer.WriteString(bone.Target);
			WritePlacement(writer, bone.Adjust);
		}
		return true;
	}

	bool RetargetProfileData::Read(core::ByteReader &reader, RetargetProfileData &out) {
		RetargetProfileData profile;
		if (reader.ReadUInt32() != MAGIC || reader.ReadUInt16() != VERSION) {
			reader.Fail();
			return false;
		}
		profile.SourceRig = ReadBoneName(reader);
		profile.TargetRig = ReadBoneName(reader);
		profile.Source = ReadRig(reader);
		profile.Target = ReadRig(reader);
		profile.Map.TravelScale = reader.ReadFloat();
		if (!std::isfinite(profile.Map.TravelScale) || profile.Map.TravelScale < 0.0f) reader.Fail();
		const uint16_t bones = reader.ReadUInt16();
		if (bones > RetargetMap::MAXIMUM_BONES) reader.Fail();
		for (uint16_t index = 0; index < bones && !reader.Failed(); index++) {
			RetargetBone bone;
			bone.Source = ReadBoneName(reader);
			bone.Target = ReadBoneName(reader);
			bone.Adjust = ReadPlacement(reader);
			profile.Map.Bones.push_back(std::move(bone));
		}
		if (reader.Failed()) return false;
		out = std::move(profile);
		return true;
	}
}
