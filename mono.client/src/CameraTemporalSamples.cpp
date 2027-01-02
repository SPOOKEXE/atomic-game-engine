#include <client/CameraTemporalSamples.hpp>

namespace client {
	namespace {
		uint64_t MixProjection(uint64_t state, uint64_t value) {
			return (state ^ value) * 1099511628211ull;
		}

		// What of a projection is a cut whenever it differs. A lens that zooms is none of it:
		// the renderer judges how far one moved in a frame.
		uint64_t ProjectionSignature(const engine::render::View &view) {
			uint64_t signature = 1469598103934665603ull;
			for (const uint64_t value :
				 {static_cast<uint64_t>(view.Camera.Projection),
				  static_cast<uint64_t>(view.Camera.ImageWidth),
				  static_cast<uint64_t>(view.Camera.ImageHeight),
				  static_cast<uint64_t>(view.Target == nullptr ? 0 : view.Target->Width),
				  static_cast<uint64_t>(view.Target == nullptr ? 0 : view.Target->Height),
				  static_cast<uint64_t>(view.Projection.has_value())})
				signature = MixProjection(signature, value);
			return signature;
		}
	}

	void CameraTemporalSamples::Stamp(
		std::span<engine::render::View> views, const std::function<uint64_t(engine::core::Name)> &epochOf
	) {
		for (engine::render::View &view : views) {
			const uint64_t worldEpoch = view.WorldName.IsValid() ? epochOf(view.WorldName) : 0;
			const uint64_t projection = ProjectionSignature(view);
			// Each output slot retains its own history. A capture and the displayed
			// view can sample one camera in one renderer batch without skipping each
			// other's sequence.
			auto [found, inserted] =
				Samples.try_emplace(view.CameraTemporalId + "/" + std::to_string(view.Slot));
			Sample &sample = found->second;
			const auto source = Sources.find(view.Slot);
			const bool rebound = source == Sources.end() || source->second != view.CameraTemporalId;
			const bool discontinuity = inserted || rebound || sample.WorldEpoch != worldEpoch ||
									   sample.Projection != projection || sample.Sequence == UINT64_MAX;
			if (discontinuity) sample.Sequence = 0;
			++sample.Sequence;
			// An eye with no active camera behind it proves no lineage to a capture, but its
			// picture goes on from the last one like any other.
			view.CameraTemporalSequence = view.CameraTemporalId.empty() ? 0 : sample.Sequence;
			view.CameraCut = view.CameraCut || discontinuity;
			sample.WorldEpoch = worldEpoch;
			sample.Projection = projection;
			Sources[view.Slot] = view.CameraTemporalId;
		}
	}

	void CameraTemporalSamples::Forget(std::string_view prefix) {
		std::erase_if(Samples, [&](const auto &entry) { return entry.first.starts_with(prefix); });
		std::erase_if(Sources, [&](const auto &entry) { return entry.second.starts_with(prefix); });
	}
}
