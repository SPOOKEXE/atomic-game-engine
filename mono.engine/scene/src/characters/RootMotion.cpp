#include <engine/ecs/Store.hpp>
#include <engine/scene/characters/RootMotion.hpp>

#include <algorithm>
#include <cmath>

namespace engine::scene {
	namespace {
		// Whole loops composed one at a time past this many are dropped. A tick
		// that wraps a clip more than this is a degenerate clip or speed.
		constexpr int MAXIMUM_WRAPS = 64;

		core::CFrame PlanarFrame(const core::Vector3 &position, float yaw) {
			core::CFrame frame = core::CFrame::FromAxisAngle(core::Vector3::YAxis, yaw);
			frame.Position = core::Vector3{position.X, 0.0f, position.Z};
			return frame;
		}

		core::CFrame PlanarAt(const RootMotionCurve &curve, float time) {
			return RootMotionPlanar(SampleRootMotion(curve, time));
		}

		// Movement from `from` to `to`, both inside one cycle.
		core::CFrame Within(const RootMotionCurve &curve, float from, float to) {
			return PlanarAt(curve, from).Inverse() * PlanarAt(curve, to);
		}

		core::CFrame Forward(const RootMotionCurve &curve, bool looped, float from, float to) {
			const float duration = curve.Duration;
			if (!looped) {
				return Within(curve, std::clamp(from, 0.0f, duration), std::clamp(to, 0.0f, duration));
			}
			const float fromCycle = std::floor(from / duration);
			const float toCycle = std::floor(to / duration);
			const float fromLocal = from - fromCycle * duration;
			const float toLocal = to - toCycle * duration;
			if (fromCycle == toCycle) {
				return Within(curve, fromLocal, toLocal);
			}
			core::CFrame total = Within(curve, fromLocal, duration);
			const core::CFrame cycle = Within(curve, 0.0f, duration);
			const float whole = toCycle - fromCycle - 1.0f;
			for (int wrap = 0; wrap < static_cast<int>(std::min(whole, float(MAXIMUM_WRAPS))); wrap++) {
				total = total * cycle;
			}
			return total * Within(curve, 0.0f, toLocal);
		}
	}

	void RecordRootMotion(ecs::Store &store, const core::Name &name, RootMotionCurve curve) {
		if (!name.IsValid()) {
			return;
		}
		if (store.Resource<RootMotionClips>() == nullptr) {
			store.SetResource(RootMotionClips{});
		}
		auto &clips = store.ResourceMutable<RootMotionClips>()->Clips;
		if (curve.Keys.empty() || !(curve.Duration > 0.0f)) {
			clips.erase(name.Id());
			return;
		}
		clips.insert_or_assign(name.Id(), std::move(curve));
	}

	void RecordClipTimeline(ecs::Store &store, const core::Name &name, ClipTimeline timeline) {
		if (!name.IsValid()) {
			return;
		}
		if (store.Resource<RootMotionClips>() == nullptr) {
			store.SetResource(RootMotionClips{});
		}
		auto &timelines = store.ResourceMutable<RootMotionClips>()->Timelines;
		if (!(timeline.Duration > 0.0f) || !std::isfinite(timeline.Duration)) {
			timelines.erase(name.Id());
			return;
		}
		timelines.insert_or_assign(name.Id(), std::move(timeline));
	}

	core::CFrame SampleRootMotion(const RootMotionCurve &curve, float time) {
		if (curve.Keys.empty()) {
			return {};
		}
		const auto after = std::upper_bound(
			curve.Keys.begin(), curve.Keys.end(), time, [](float wanted, const RootMotionKey &key) {
				return wanted < key.Time;
			}
		);
		if (after == curve.Keys.begin()) {
			return after->Transform;
		}
		if (after == curve.Keys.end()) {
			return curve.Keys.back().Transform;
		}
		const RootMotionKey &first = *(after - 1);
		const float alpha = (time - first.Time) / (after->Time - first.Time);
		return first.Transform.Lerp(after->Transform, alpha);
	}

	float RootMotionYaw(const core::CFrame &frame) {
		const core::Vector3 look = frame.LookVector();
		if (std::abs(look.X) < 1e-8f && std::abs(look.Z) < 1e-8f) {
			return 0.0f;
		}
		return std::atan2(-look.X, -look.Z);
	}

	core::CFrame RootMotionPlanar(const core::CFrame &frame) {
		return PlanarFrame(frame.Position, RootMotionYaw(frame));
	}

	core::CFrame ScaleRootMotion(const core::CFrame &planar, float scale) {
		return PlanarFrame(planar.Position * scale, RootMotionYaw(planar) * scale);
	}

	core::CFrame RootMotionBetween(const RootMotionCurve &curve, bool looped, float from, float to) {
		if (curve.Keys.empty() || !(curve.Duration > 0.0f) || !std::isfinite(from) || !std::isfinite(to)) {
			return {};
		}
		if (to >= from) {
			return Forward(curve, looped, from, to);
		}
		return Forward(curve, looped, to, from).Inverse();
	}

	core::CFrame RemoveRootMotion(const core::CFrame &sample, const core::CFrame &start, float weight) {
		if (!(weight > 0.0f)) {
			return sample;
		}
		weight = std::min(weight, 1.0f);
		const core::CFrame origin = RootMotionPlanar(start);
		const core::CFrame moved = origin.Inverse() * RootMotionPlanar(sample);
		return origin * ScaleRootMotion(moved, weight).Inverse() * origin.Inverse() * sample;
	}
}
