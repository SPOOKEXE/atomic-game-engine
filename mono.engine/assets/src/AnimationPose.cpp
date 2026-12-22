#include <engine/assets/AnimationPose.hpp>

#include <algorithm>
#include <cmath>

namespace engine::assets {
	const AnimationChannel *ChannelOf(const AnimationData &clip, uint16_t joint) {
		const auto found = std::ranges::lower_bound(clip.Channels, joint, {}, &AnimationChannel::Joint);
		return found != clip.Channels.end() && found->Joint == joint ? &*found : nullptr;
	}

	const AnimationCurve *CurveOf(const AnimationData &clip, std::string_view name) {
		const auto found = std::ranges::find(clip.Curves, name, &AnimationCurve::Name);
		return found == clip.Curves.end() ? nullptr : &*found;
	}

	core::CFrame SampleChannel(const AnimationChannel &channel, float time) {
		const auto after = std::ranges::upper_bound(channel.Keys, time, {}, &AnimationKeyframe::Time);
		if (after == channel.Keys.begin()) return after->Transform;
		if (after == channel.Keys.end()) return channel.Keys.back().Transform;
		const AnimationKeyframe &before = *(after - 1);
		return before.Transform.Lerp(after->Transform, (time - before.Time) / (after->Time - before.Time));
	}

	float SampleCurve(const AnimationCurve &curve, float time) {
		const auto after = std::ranges::upper_bound(curve.Keys, time, {}, &AnimationCurveKey::Time);
		if (after == curve.Keys.begin()) return after->Value;
		if (after == curve.Keys.end()) return curve.Keys.back().Value;
		const AnimationCurveKey &before = *(after - 1);
		const float alpha = (time - before.Time) / (after->Time - before.Time);
		return before.Value + (after->Value - before.Value) * alpha;
	}

	uint16_t JointNamed(std::span<const MeshJoint> rig, std::string_view name) {
		const auto found = std::ranges::find(rig, name, &MeshJoint::Name);
		return found == rig.end() ? MeshJoint::NO_PARENT : static_cast<uint16_t>(found - rig.begin());
	}

	bool ValidRig(std::span<const MeshJoint> rig) {
		if (rig.empty() || rig.size() > Animation::MAXIMUM_JOINTS) return false;
		for (size_t joint = 0; joint < rig.size(); joint++)
			if (rig[joint].Parent != MeshJoint::NO_PARENT && rig[joint].Parent >= joint) return false;
		return true;
	}

	void SampleOffsets(const AnimationData &clip, float time, std::span<core::CFrame> offsets) {
		std::ranges::fill(offsets, core::CFrame{});
		for (const AnimationChannel &channel : clip.Channels)
			if (channel.Joint < offsets.size()) offsets[channel.Joint] = SampleChannel(channel, time);
	}

	void PlaceJoints(
		std::span<const MeshJoint> rig, std::span<const core::CFrame> offsets, std::span<core::CFrame> placed
	) {
		for (size_t joint = 0; joint < rig.size(); joint++) {
			const core::CFrame local = rig[joint].Rest * offsets[joint];
			placed[joint] =
				rig[joint].Parent == MeshJoint::NO_PARENT ? local : placed[rig[joint].Parent] * local;
		}
	}

	core::CFrame PlanarFrame(const core::CFrame &frame) {
		const core::Vector3 forward = frame.LookVector();
		const bool level = forward.X * forward.X + forward.Z * forward.Z > 1e-12f;
		core::CFrame planar =
			level ? core::CFrame::FromAxisAngle(core::Vector3::YAxis, std::atan2(-forward.X, -forward.Z))
				  : core::CFrame{};
		planar.Position = {frame.Position.X, 0.0f, frame.Position.Z};
		return planar;
	}
}
