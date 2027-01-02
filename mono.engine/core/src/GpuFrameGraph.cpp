#include <engine/core/FrameReaders.hpp>
#include <engine/core/GpuFrameGraph.hpp>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <set>
#include <string>

namespace engine::core {
	namespace {
		struct GpuState {
			std::mutex Lock;
			std::vector<FrameSpan> Pending;
			// Interned names. A set node never moves, so a view into one lives
			// for the process.
			std::set<std::string, std::less<>> Names;
			uint32_t Frames = 0;
			size_t Dropped = 0;
			// Where the open device frame starts in `Pending`, and the newest
			// closed one.
			size_t FrameBegin = 0;
			std::pair<size_t, size_t> LastClosed{0, 0};
			// End of the last span with a start in the open device frame, and the
			// spans in it that came without one.
			float PlacedEnd = 0.0f;
			std::vector<size_t> Unplaced;
			GpuFrameReader Reader;
		};

		GpuState &SharedGpu() {
			static GpuState state;
			return state;
		}

		// Puts the ranges with no start of their own behind all that have one.
		// Producers with command buffers of their own report in any order, and one
		// placed at the front would lie over the passes that really ran there.
		void PlaceRest(GpuState &state) {
			float cursor = state.PlacedEnd;
			for (const size_t index : state.Unplaced) {
				state.Pending[index].StartMilliseconds = cursor;
				cursor += state.Pending[index].Milliseconds;
			}
			state.Unplaced.clear();
			state.PlacedEnd = 0.0f;
		}

		constexpr size_t MAXIMUM_PENDING = 65536;
		// How many ranges wait for a panel while `SetGpuFrameReader` has one that reads them too.
		constexpr size_t MAXIMUM_PENDING_BESIDE_READER = 16384;

		std::atomic<bool> Enabled{false};
		std::atomic<bool> Precise{false};

		std::string_view InternGpu(GpuState &state, std::string_view name) {
			auto found = state.Names.find(name);
			if (found == state.Names.end()) found = state.Names.emplace(name).first;
			return *found;
		}
	}

	void GpuFrameGraph::SetEnabled(bool enabled) {
		if (Enabled.exchange(enabled) == enabled || enabled) return;
		GpuState &state = SharedGpu();
		std::lock_guard lock(state.Lock);
		state.Pending.clear();
		state.Frames = 0;
		state.Dropped = 0;
		state.PlacedEnd = 0.0f;
		state.Unplaced.clear();
		state.FrameBegin = 0;
		state.LastClosed = {0, 0};
	}

	bool GpuFrameGraph::IsEnabled() {
		return Enabled.load(std::memory_order_relaxed);
	}

	void GpuFrameGraph::SetPrecise(bool precise) {
		Precise.store(precise, std::memory_order_relaxed);
	}

	bool GpuFrameGraph::IsPrecise() {
		return Precise.load(std::memory_order_relaxed);
	}

	void GpuFrameGraph::Report(std::string_view name, float milliseconds, float startMilliseconds) {
		if (!IsEnabled()) return;
		GpuState &state = SharedGpu();
		std::lock_guard lock(state.Lock);
		// A reader that stopped draining must not let this grow without end.
		if (state.Pending.size() >= MAXIMUM_PENDING) {
			state.Dropped++;
			return;
		}
		FrameSpan span;
		span.Name = InternGpu(state, name);
		span.StartMilliseconds = std::max(startMilliseconds, 0.0f);
		span.Milliseconds = milliseconds;
		span.SelfMilliseconds = milliseconds;
		span.Category = ProfileCategory::Gpu;
		span.Reported = true;
		if (startMilliseconds >= 0.0f) {
			state.PlacedEnd = std::max(state.PlacedEnd, startMilliseconds + milliseconds);
		} else {
			state.Unplaced.push_back(state.Pending.size());
		}
		state.Pending.push_back(span);
	}

	void GpuFrameGraph::EndDeviceFrame() {
		if (!IsEnabled()) return;
		GpuState &state = SharedGpu();
		std::lock_guard lock(state.Lock);
		state.Frames++;
		PlaceRest(state);
		state.LastClosed = {state.FrameBegin, state.Pending.size()};
		state.FrameBegin = state.Pending.size();
		if (!state.Reader) return;
		const auto [first, last] = state.LastClosed;
		state.Reader(std::span<const FrameSpan>(state.Pending).subspan(first, last - first));
		if (first < MAXIMUM_PENDING_BESIDE_READER) return;
		state.Pending.erase(
			state.Pending.begin(), state.Pending.begin() + static_cast<std::ptrdiff_t>(first)
		);
		state.Frames = 1;
		state.LastClosed = {0, last - first};
		state.FrameBegin = state.Pending.size();
	}

	void SetGpuFrameReader(GpuFrameReader reader) {
		GpuState &state = SharedGpu();
		std::lock_guard lock(state.Lock);
		state.Reader = std::move(reader);
	}

	void GpuFrameGraph::SkipDeviceFrame() {
		if (!IsEnabled()) return;
		GpuState &state = SharedGpu();
		std::lock_guard lock(state.Lock);
		// From the back, so the places still to be erased stay right. A drain may have
		// taken the front of the open frame, and it places what it takes.
		for (auto index = state.Unplaced.rbegin(); index != state.Unplaced.rend(); ++index)
			state.Pending.erase(state.Pending.begin() + static_cast<std::ptrdiff_t>(*index));
		state.Unplaced.clear();
	}

	void GpuFrameGraph::ReportDropped(size_t count) {
		if (!IsEnabled() || count == 0) return;
		GpuState &state = SharedGpu();
		std::lock_guard lock(state.Lock);
		state.Dropped += count;
	}

	void GpuFrameGraph::Drain(GpuFrameSample &into) {
		into.Spans.clear();
		GpuState &state = SharedGpu();
		{
			std::lock_guard lock(state.Lock);
			PlaceRest(state);
			into.Spans.swap(state.Pending);
			into.Frames = state.Frames;
			into.Dropped = state.Dropped;
			into.LastFrame =
				state.Frames > 0 ? state.LastClosed : std::pair<size_t, size_t>{0, into.Spans.size()};
			// Spans of a frame still open move with this drain; the next
			// frame starts at the front of the emptied buffer.
			state.Frames = 0;
			state.Dropped = 0;
			state.FrameBegin = 0;
			state.LastClosed = {0, 0};
		}
		// A producer that never closes a frame still delivered one.
		if (into.Frames == 0 && !into.Spans.empty()) into.Frames = 1;
		float total = 0.0f;
		for (const FrameSpan &span : into.Spans)
			total += span.Milliseconds;
		into.Milliseconds = into.Frames > 0 ? total / static_cast<float>(into.Frames) : 0.0f;
	}
}
