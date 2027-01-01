#include <engine/core/Clock.hpp>
#include <engine/core/CoreWait.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/FrameReaders.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/core/WorkerLanes.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

TEST_SUITE_ID("engine.core.framegraph")
TEST_DEPENDS("engine.core.metrics")
TEST_TIER("fast")

using engine::core::FrameGraph;
using engine::core::ProfileCategory;
using engine::core::ProfileOwner;

// Wall-clock cases here only assert lower bounds (a sleep or a busy wait lasts
// at least as long as asked) or relations between readings of one clock. Any
// case about a specific duration reports it with `Report` instead, so a loaded
// machine cannot move the answer.

namespace {
	// The graph is process-wide state, so each case has to leave it off.
	struct Collecting {
		Collecting() {
			FrameGraph::SetEnabled(true);
		}
		~Collecting() {
			FrameGraph::SetEnabled(false);
		}
	};

	// Spins for at least `milliseconds` on the engine clock, so a span has a
	// measurable cost without depending on how the OS rounds a sleep.
	void BurnMilliseconds(double milliseconds) {
		const uint64_t until =
			engine::core::Clock::Nanoseconds() + static_cast<uint64_t>(milliseconds * 1'000'000.0);
		while (engine::core::Clock::Nanoseconds() < until) {}
	}

	std::string ReadAndRemove(const std::filesystem::path &path) {
		std::ifstream in(path);
		REQUIRE(in);
		std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
		in.close();
		std::filesystem::remove(path);
		return text;
	}

	// Opens `remaining` nested scopes and returns. Recursive so that the
	// nesting is real rather than a loop that opens and closes.
	void Nest(uint32_t remaining) {
		if (remaining == 0) {
			return;
		}
		ENGINE_PROFILE("nested");
		Nest(remaining - 1);
	}
}

TEST_CASE("nothing is recorded or measured while collection is off", "[framegraph]") {
	FrameGraph::SetEnabled(false);

	FrameGraph::BeginFrame();
	{ ENGINE_PROFILE("off"); }
	FrameGraph::Report("worker", ProfileCategory::ECS, 4.0f);
	BurnMilliseconds(1.0);
	FrameGraph::EndFrame();

	REQUIRE(FrameGraph::Spans().empty());
	// No frame was collected, so there is nothing to be missing time from.
	REQUIRE(FrameGraph::UnmarkedMilliseconds() == 0.0f);
}

TEST_CASE("scopes become a tree of spans in open order", "[framegraph]") {
	Collecting collecting;
	const std::string runtime = "runtime.named";

	FrameGraph::BeginFrame();
	{
		FrameGraph::Scope application("Application", ProfileCategory::Engine, ProfileOwner::Studio);
		{
			ENGINE_PROFILE_CAT("inner", ProfileCategory::Render);
			{ ENGINE_PROFILE("innermost"); }
		}
		{
			// Three macros in one C++ scope must compile side by side (Tracy's
			// zone macros declare a fixed variable name) and nest in order.
			ENGINE_PROFILE("first");
			ENGINE_PROFILE_CAT("second", ProfileCategory::Render);
			ENGINE_PROFILE_DYNAMIC("third", runtime, ProfileCategory::Physics);
		}
		FrameGraph::Scope client("client runtime", ProfileCategory::Simulation, ProfileOwner::Client);
	}
	FrameGraph::EndFrame();

	const auto &spans = FrameGraph::Spans();
	REQUIRE(spans.size() == 7);

	struct Expected {
		std::string_view Name;
		uint32_t Depth;
		uint32_t Parent;
	};
	// The depth column alone cannot tell "first" (a sibling of "inner") from a
	// child of "inner", which is why the parent is stored.
	const std::array<Expected, 7> expected = {{
		{"Application", 0, FrameGraph::NO_PARENT},
		{"inner", 1, 0},
		{"innermost", 2, 1},
		{"first", 1, 0},
		{"second", 2, 3},
		{"runtime.named", 3, 4},
		{"client runtime", 1, 0},
	}};
	for (size_t index = 0; index < expected.size(); index++) {
		INFO(index);
		CHECK(spans[index].Name == expected[index].Name);
		CHECK(spans[index].Depth == expected[index].Depth);
		CHECK(spans[index].Parent == expected[index].Parent);
	}
	CHECK(spans[0].Owner == ProfileOwner::Studio);
	CHECK(spans[1].Owner == ProfileOwner::Engine);
	CHECK(spans[1].Category == ProfileCategory::Render);
	CHECK(spans[5].Category == ProfileCategory::Physics);
	CHECK(spans[6].Owner == ProfileOwner::Client);

	// The overlay reads last frame's spans while this frame is in flight.
	FrameGraph::BeginFrame();
	REQUIRE(FrameGraph::Spans().size() == 7);
	FrameGraph::EndFrame();
}

TEST_CASE("owner totals use self time without double counting nested products", "[framegraph]") {
	Collecting collecting;

	FrameGraph::BeginFrame();
	{
		FrameGraph::Scope application("Application", ProfileCategory::Engine, ProfileOwner::Studio);
		BurnMilliseconds(1.0);
		{
			FrameGraph::Scope engine("Universe::Tick", ProfileCategory::ECS, ProfileOwner::Engine);
			BurnMilliseconds(1.0);
		}
	}
	FrameGraph::EndFrame();

	const float studio = FrameGraph::OwnerMilliseconds(ProfileOwner::Studio);
	const float engine = FrameGraph::OwnerMilliseconds(ProfileOwner::Engine);
	CHECK(studio >= 1.0f);
	CHECK(engine >= 1.0f);
	CHECK(FrameGraph::OwnerMilliseconds(ProfileOwner::All) == studio + engine);
	CHECK(FrameGraph::OwnerMilliseconds(ProfileOwner::Server) == 0.0f);
	CHECK(FrameGraph::OwnerMilliseconds(ProfileOwner::Count) == 0.0f);
}

TEST_CASE("self time excludes measured children and category totals use it", "[framegraph]") {
	Collecting collecting;

	FrameGraph::BeginFrame();
	{
		ENGINE_PROFILE_CAT("draw", ProfileCategory::Render);
		{
			ENGINE_PROFILE_CAT("submit", ProfileCategory::Render);
			BurnMilliseconds(4.0);
		}
	}
	FrameGraph::EndFrame();

	const auto &spans = FrameGraph::Spans();
	REQUIRE(spans.size() == 2);
	REQUIRE(spans[1].Milliseconds >= 4.0f);
	REQUIRE(spans[0].SelfMilliseconds >= 0.0f);
	REQUIRE(spans[0].SelfMilliseconds < spans[1].Milliseconds);

	// Two nested Render spans, so a naive sum would report about twice the
	// frame. Self time keeps the total within the frame.
	const float render = FrameGraph::CategoryMilliseconds(ProfileCategory::Render);
	REQUIRE(render >= 4.0f);
	REQUIRE(render <= FrameGraph::FrameMilliseconds() + 0.5f);
}

TEST_CASE("marked root spans and unmarked time add up to the frame", "[framegraph]") {
	Collecting collecting;

	FrameGraph::BeginFrame();
	{
		ENGINE_PROFILE("first");
		{
			// Nested time must count once. Summing every span instead of the
			// roots would overshoot the frame and clamp the gap to zero.
			ENGINE_PROFILE("first.inner");
			BurnMilliseconds(2.0);
		}
	}
	// Work nobody put a scope around: a panel that only lists spans would
	// report a fast frame here instead of a slow one.
	BurnMilliseconds(3.0);
	{
		ENGINE_PROFILE("second");
		BurnMilliseconds(2.0);
	}
	FrameGraph::EndFrame();

	float roots = 0.0f;
	for (const auto &span : FrameGraph::Spans()) {
		if (span.Depth == 0) {
			roots += span.Milliseconds;
		}
	}

	const float unmarked = FrameGraph::UnmarkedMilliseconds();
	REQUIRE(unmarked >= 3.0f);
	REQUIRE(unmarked <= FrameGraph::FrameMilliseconds());
	// Both sides are readings of one clock, so they agree up to float rounding.
	REQUIRE(roots + unmarked >= FrameGraph::FrameMilliseconds() - 0.5f);
	REQUIRE(roots + unmarked <= FrameGraph::FrameMilliseconds() + 0.5f);
}

TEST_CASE("dropped spans are counted by cause and reach the metrics sink", "[framegraph]") {
	engine::core::Metrics::Clear();
	{
		Collecting collecting;
		FrameGraph::BeginFrame();
		{
			ENGINE_PROFILE("main");
			// A negative duration means the producer measured wrongly. It is
			// refused rather than clamped to a plausible zero bar.
			FrameGraph::Report("bad owner report", ProfileCategory::ECS, -1.0f);
			// `Push` and `Report` both refuse anything off the owning thread.
			std::thread worker([] {
				FrameGraph::Scope scope("worker", ProfileCategory::Engine);
				FrameGraph::Report("worker report", ProfileCategory::ECS, 1.0f);
			});
			worker.join();
		}
		FrameGraph::EndFrame();

		REQUIRE(FrameGraph::Spans().size() == 1);
		CHECK(FrameGraph::Spans()[0].Name == "main");
		CHECK(FrameGraph::OwnerDropped() == 1);
		CHECK(FrameGraph::OffThreadDropped() == 2);
		CHECK(FrameGraph::Dropped() == 3);

		// `Dropped()` is read only by the overlay; a headless server sees the
		// loss through `core::Metrics`.
		const auto counted = engine::core::Metrics::Get(FrameGraph::DROPPED_COUNTER);
		REQUIRE(counted.has_value());
		CHECK(counted->Value == 3.0);

		// Counts are per frame, and a clean frame adds no metric row, so an
		// absent row means "lost no spans" rather than "nobody looked".
		engine::core::Metrics::Clear();
		FrameGraph::BeginFrame();
		{ ENGINE_PROFILE("main"); }
		FrameGraph::EndFrame();
		CHECK(FrameGraph::OwnerDropped() == 0);
		CHECK(FrameGraph::OffThreadDropped() == 0);
		CHECK(FrameGraph::Dropped() == 0);
		CHECK_FALSE(engine::core::Metrics::Get(FrameGraph::DROPPED_COUNTER).has_value());
	}
	CHECK(FrameGraph::OwnerDropped() == 0);
	CHECK(FrameGraph::OffThreadDropped() == 0);
}

TEST_CASE("nesting past the depth budget is dropped and the depth recovers", "[framegraph]") {
	Collecting collecting;

	constexpr uint32_t OVERSHOOT = 5;

	FrameGraph::BeginFrame();
	Nest(FrameGraph::MAXIMUM_DEPTH + OVERSHOOT);
	FrameGraph::EndFrame();

	REQUIRE(FrameGraph::Spans().size() == FrameGraph::MAXIMUM_DEPTH);
	REQUIRE(FrameGraph::Dropped() == OVERSHOOT);
	for (const auto &span : FrameGraph::Spans()) {
		REQUIRE(span.Depth < FrameGraph::MAXIMUM_DEPTH);
	}

	FrameGraph::BeginFrame();
	{
		ENGINE_PROFILE("root");
		Nest(FrameGraph::MAXIMUM_DEPTH + 3);
		// The dropped scopes still moved the depth, so if their closes did not
		// move it back this sibling lands several levels too deep.
		{ ENGINE_PROFILE("sibling"); }
	}
	FrameGraph::EndFrame();

	const auto &spans = FrameGraph::Spans();
	const auto sibling =
		std::find_if(spans.begin(), spans.end(), [](const auto &span) { return span.Name == "sibling"; });
	REQUIRE(sibling != spans.end());
	REQUIRE(sibling->Depth == 1);
	REQUIRE(sibling->Parent == 0);
}

TEST_CASE("the time of dropped scopes stays with the span they opened in", "[framegraph]") {
	Collecting collecting;

	// Opens the innermost of `levels` scopes, runs `inside` there, and closes them.
	const auto within = [](auto &self, uint32_t levels, const auto &inside) -> void {
		if (levels == 0) {
			inside();
			return;
		}
		ENGINE_PROFILE("level");
		self(self, levels - 1, inside);
	};
	FrameGraph::BeginFrame();
	within(within, FrameGraph::MAXIMUM_DEPTH, [] {
		{
			// Counted once, though both of them are lost.
			ENGINE_PROFILE("lost");
			ENGINE_PROFILE("lost inside");
			BurnMilliseconds(2.0);
		}
		BurnMilliseconds(1.0);
		FrameGraph::RecordNamed("lost call", {}, ProfileCategory::Script, 0.25f);
	});
	FrameGraph::EndFrame();

	CHECK(FrameGraph::OwnerDropped() == 3);
	const auto &spans = FrameGraph::Spans();
	REQUIRE(spans.size() == FrameGraph::MAXIMUM_DEPTH);
	const auto &deepest = spans.back();
	CHECK(deepest.DroppedMilliseconds >= 2.25f);
	CHECK(deepest.DroppedMilliseconds <= deepest.SelfMilliseconds - 0.7f);
	for (size_t index = 0; index + 1 < spans.size(); index++)
		CHECK(spans[index].DroppedMilliseconds == 0.0f);

	// Nothing of it is left for the next frame.
	FrameGraph::BeginFrame();
	{ ENGINE_PROFILE("clean"); }
	FrameGraph::EndFrame();
	CHECK(FrameGraph::Spans().front().DroppedMilliseconds == 0.0f);
}

TEST_CASE("a scope that lost its core says for how long", "[framegraph]") {
	using engine::core::CORE_WAIT_SPAN;
	Collecting collecting;
	struct Recorded {
		Recorded() {
			engine::core::SetCoreWaitsRecorded(true);
		}
		~Recorded() {
			engine::core::SetCoreWaitsRecorded(false);
		}
	} recorded;

	// Twice as many busy threads as cores, so every one of them has to wait.
	std::atomic<bool> stop{false};
	std::vector<std::thread> others;
	for (unsigned index = 0; index < std::max(std::thread::hardware_concurrency(), 1u) * 2; index++)
		others.emplace_back([&stop] {
			while (!stop.load(std::memory_order_relaxed)) {}
		});
	size_t waits = 0;
	for (int frame = 0; frame < 200 && waits < 3; frame++) {
		FrameGraph::BeginFrame();
		{
			ENGINE_PROFILE("work");
			BurnMilliseconds(5.0);
			{ ENGINE_PROFILE("short"); }
			FrameGraph::Report("reported", ProfileCategory::Render, 1.0f);
			FrameGraph::RecordNamed("call", {}, ProfileCategory::Script, 0.01f);
		}
		FrameGraph::EndFrame();
		const auto &spans = FrameGraph::Spans();
		for (size_t index = 0; index < spans.size(); index++) {
			if (spans[index].Name != CORE_WAIT_SPAN) continue;
			waits++;
			const auto &wait = spans[index];
			// Under the scope that did the work, and never under a time told by others.
			REQUIRE(wait.Parent < index);
			const auto &work = spans[wait.Parent];
			CHECK(work.Name == "work");
			CHECK(wait.Depth == work.Depth + 1);
			CHECK(wait.Category == ProfileCategory::Idle);
			// Inside it, and out of what it cost.
			CHECK(wait.Milliseconds > 0.0f);
			CHECK(wait.StartMilliseconds >= work.StartMilliseconds);
			CHECK(
				wait.StartMilliseconds + wait.Milliseconds <=
				work.StartMilliseconds + work.Milliseconds + 0.001f
			);
			CHECK(work.IdleMilliseconds == wait.Milliseconds);
			CHECK(work.SelfMilliseconds <= work.Milliseconds - wait.Milliseconds + 0.001f);
		}
	}
	stop = true;
	for (std::thread &other : others)
		other.join();
	if (engine::core::CoreWaitNanoseconds() == 0)
		SKIP("this system does not say how long a thread waited for a core");
	CHECK(waits > 0);

	// Off, a frame holds its scopes and nothing else.
	engine::core::SetCoreWaitsRecorded(false);
	FrameGraph::BeginFrame();
	{
		ENGINE_PROFILE("work");
		BurnMilliseconds(1.0);
	}
	FrameGraph::EndFrame();
	CHECK(FrameGraph::Spans().size() == 1);
}

TEST_CASE("workers' lanes stand at the times they ran, beside the wait that joined them", "[framegraph]") {
	using engine::core::Clock;
	Collecting collecting;

	struct Lane {
		FrameGraph::Trace Trace;
		uint64_t Started = 0;
		uint64_t Ended = 0;
	};
	std::array<Lane, 2> lanes;
	FrameGraph::BeginFrame();
	{
		ENGINE_PROFILE("before");
		BurnMilliseconds(1.0);
	}
	{
		ENGINE_PROFILE("dispatch");
		std::vector<std::thread> workers;
		for (size_t at = 0; at < lanes.size(); at++) {
			workers.emplace_back([&lane = lanes[at], at] {
				lane.Started = Clock::Nanoseconds();
				{
					const FrameGraph::TraceRecording recording(lane.Trace);
					{
						ENGINE_PROFILE_CAT("first", ProfileCategory::Cloth);
						BurnMilliseconds(1.0);
					}
					BurnMilliseconds(1.0);
					{
						ENGINE_PROFILE_CAT("second", ProfileCategory::Cloth);
						BurnMilliseconds(at == 0 ? 1.0 : 3.0);
						FrameGraph::Report("jobs.helpers", ProfileCategory::Cloth, 50.0f);
					}
				}
				lane.Ended = Clock::Nanoseconds();
			});
		}
		{
			ENGINE_PROFILE_CAT("join", ProfileCategory::Idle);
			for (std::thread &worker : workers)
				worker.join();
		}
		engine::core::SpliceLane(0, lanes[0].Started, lanes[0].Ended, lanes[0].Trace);
		engine::core::SpliceLane(3, lanes[1].Started, lanes[1].Ended, lanes[1].Trace);
		CHECK(lanes[0].Trace.IsEmpty());
	}
	FrameGraph::EndFrame();

	const auto &spans = FrameGraph::Spans();
	REQUIRE(spans.size() == 11);
	CHECK(spans[3].Name == "worker 0");
	CHECK(spans[7].Name == "worker 3");
	std::vector<uint8_t> inLane;
	engine::core::MarkLaneSpans(spans, inLane);
	const auto end = [&](size_t index) { return spans[index].StartMilliseconds + spans[index].Milliseconds; };
	constexpr float ROUNDING = 0.01f;
	for (const size_t lane : {size_t{3}, size_t{7}}) {
		INFO(lane);
		CHECK(spans[lane].Reported);
		CHECK(spans[lane].Parent == 1);
		CHECK(spans[lane].StartMilliseconds >= spans[1].StartMilliseconds - ROUNDING);
		CHECK(end(lane) <= end(2) + ROUNDING);
		// The stretch between them is the lane's own, and stays where it was.
		CHECK(spans[lane + 1].StartMilliseconds >= spans[lane].StartMilliseconds - ROUNDING);
		CHECK(spans[lane + 2].StartMilliseconds >= end(lane + 1) + 1.0f - ROUNDING);
		CHECK(end(lane + 2) <= end(lane) + ROUNDING);
		CHECK(spans[lane].SelfMilliseconds >= 1.0f - ROUNDING);
		CHECK(spans[lane].SelfMilliseconds < spans[lane].Milliseconds - 1.0f);
		CHECK((inLane[lane] != 0 && inLane[lane + 1] != 0 && inLane[lane + 2] != 0));
		// A third thread's report has a length only.
		CHECK(spans[lane + 3].Concurrent);
		CHECK(inLane[lane + 3] == 0);
	}
	// None of it is time of the thread that waited.
	CHECK(spans[1].SelfMilliseconds < 1.0f + spans[1].Milliseconds - spans[2].Milliseconds);
	CHECK((inLane[0] == 0 && inLane[1] == 0 && inLane[2] == 0));

	CHECK(engine::core::IsWorkerLane("worker 12"));
	CHECK_FALSE(engine::core::IsWorkerLane("worker "));
	CHECK_FALSE(engine::core::IsWorkerLane("worker threads"));
}

TEST_CASE("a worker's spans too deep to join leave their time with the last that did", "[framegraph]") {
	Collecting collecting;
	FrameGraph::Trace trace;
	FrameGraph::BeginFrame();
	const auto within = [&](auto &self, uint32_t levels) -> void {
		ENGINE_PROFILE("level");
		if (levels > 1) {
			self(self, levels - 1);
			return;
		}
		std::thread worker([&] {
			FrameGraph::TraceRecording recording(trace);
			ENGINE_PROFILE("kept");
			ENGINE_PROFILE("lost");
			BurnMilliseconds(1.0);
		});
		worker.join();
		FrameGraph::Splice(trace);
	};
	within(within, FrameGraph::MAXIMUM_DEPTH - 1);
	FrameGraph::EndFrame();

	const auto &spans = FrameGraph::Spans();
	REQUIRE(spans.size() == FrameGraph::MAXIMUM_DEPTH);
	CHECK(spans.back().Name == "kept");
	CHECK(spans.back().DroppedMilliseconds >= 1.0f);
	CHECK(spans.back().DroppedMilliseconds <= spans.back().SelfMilliseconds);
	CHECK(FrameGraph::OwnerDropped() == 1);
	CHECK(FrameGraph::OffThreadDropped() == 0);
}

TEST_CASE("a copied name outlives its string, falls back when empty and never goes stale", "[framegraph]") {
	Collecting collecting;

	for (int frame = 0; frame < 3; frame++) {
		FrameGraph::BeginFrame();
		{
			// Destroyed before the frame ends, long before the overlay reads it.
			const std::string built = "chunk." + std::to_string(frame);
			ENGINE_PROFILE_DYNAMIC("script", std::string_view(built), ProfileCategory::Script);
		}
		{ ENGINE_PROFILE_DYNAMIC("fallback", std::string_view(), ProfileCategory::Script); }
		FrameGraph::EndFrame();

		// The name pool is reused between frames, so a stale buffer would show
		// the previous frame's text here.
		const auto &spans = FrameGraph::Spans();
		REQUIRE(spans.size() == 2);
		CHECK(spans[0].Name == "chunk." + std::to_string(frame));
		CHECK(spans[0].Category == ProfileCategory::Script);
		CHECK(spans[1].Name == "fallback");
	}
}

// --- the recent maximum -------------------------------------------------------

TEST_CASE("the recent maximum keeps a spike, decays, and forgets on close", "[framegraph]") {
	{
		Collecting collecting;
		REQUIRE(FrameGraph::RecentMaximum("never-run") == 0.0f);

		// Thirty cheap frames and one expensive one: a panel repainted at any
		// rate a person can watch shows the cheap reading, and the spike is
		// the one worth knowing about.
		for (int frame = 0; frame < 30; frame++) {
			FrameGraph::BeginFrame();
			FrameGraph::Report("occasionally-slow", ProfileCategory::Engine, frame == 12 ? 4.0f : 0.25f);
			FrameGraph::EndFrame();
		}
		REQUIRE(FrameGraph::Spans().size() == 1);
		CHECK(FrameGraph::Spans()[0].Milliseconds == 0.25f);
		CHECK(FrameGraph::RecentMaximum("occasionally-slow") == 4.0f);
		CHECK(FrameGraph::HistoryFrames() == 30);

		// A single reading, not the frame's total for that name.
		FrameGraph::BeginFrame();
		for (const float milliseconds : {1.0f, 3.0f, 2.0f}) {
			FrameGraph::Report("repeated", ProfileCategory::Engine, milliseconds);
		}
		FrameGraph::EndFrame();
		CHECK(FrameGraph::RecentMaximum("repeated") == 3.0f);

		// Every frame writes a zero for a span it did not contain, so the ring
		// eventually forgets the spike.
		for (size_t frame = 0; frame < FrameGraph::RECENT_FRAMES; frame++) {
			FrameGraph::BeginFrame();
			{ ENGINE_PROFILE("something-else"); }
			FrameGraph::EndFrame();
		}
		CHECK(FrameGraph::RecentMaximum("occasionally-slow") == 0.0f);

		FrameGraph::BeginFrame();
		FrameGraph::Report("watched", ProfileCategory::Engine, 2.0f);
		FrameGraph::EndFrame();
	}

	// Collection only runs while the panel is open. Keeping frames from the
	// last time would put a gap of arbitrary length in the window and give
	// the column a worst reading from a different scene.
	Collecting reopened;
	REQUIRE(FrameGraph::HistoryFrames() == 0);
	REQUIRE(FrameGraph::RecentMaximum("watched") == 0.0f);
}

TEST_CASE("the tracked-name budget is released when collection stops", "[framegraph]") {
	// The name table that indexes the window must be cleared with it, or a
	// panel opened in one scene consumes names the next one cannot get back.
	// Filling it is the only way to see that.
	{
		Collecting collecting;
		FrameGraph::BeginFrame();
		for (size_t index = 0; index < FrameGraph::MAXIMUM_HISTORY_NAMES; index++) {
			const std::string name = "filler." + std::to_string(index);
			ENGINE_PROFILE_DYNAMIC("filler", name, ProfileCategory::Engine);
		}
		FrameGraph::EndFrame();
	}

	Collecting collecting;
	FrameGraph::BeginFrame();
	FrameGraph::Report("the.next.scene", ProfileCategory::Engine, 2.0f);
	FrameGraph::EndFrame();
	// A name the history turned away reads as zero.
	REQUIRE(FrameGraph::RecentMaximum("the.next.scene") == 2.0f);
}

// --- the snapshot ---------------------------------------------------------------

TEST_CASE("a snapshot names the spans and the worst frames", "[framegraph]") {
	const auto path = std::filesystem::temp_directory_path() / "atomic-framegraph-test.txt";
	std::filesystem::remove(path);

	{
		Collecting collecting;
		for (int frame = 0; frame < 20; frame++) {
			FrameGraph::BeginFrame();
			{
				ENGINE_PROFILE("steady");
				FrameGraph::Report("spiky", ProfileCategory::Engine, frame == 9 ? 3.0f : 0.1f);
			}
			FrameGraph::EndFrame();
		}

		REQUIRE(FrameGraph::WriteSnapshot(path));
	}

	const std::string text = ReadAndRemove(path);
	REQUIRE(text.find("steady") != std::string::npos);
	REQUIRE(text.find("spiky") != std::string::npos);
	REQUIRE(text.find("20 frames") != std::string::npos);
	REQUIRE(text.find("worst") != std::string::npos);
	REQUIRE(text.find("p99") != std::string::npos);
}

TEST_CASE("a snapshot uses nearest-rank percentiles for unsorted span readings", "[framegraph]") {
	const auto path = std::filesystem::temp_directory_path() / "atomic-framegraph-percentiles.txt";
	std::filesystem::remove(path);

	{
		Collecting collecting;
		for (float milliseconds : {4.0f, 1.0f, 10.0f, 7.0f, 3.0f, 6.0f, 2.0f, 9.0f, 5.0f, 8.0f}) {
			FrameGraph::BeginFrame();
			FrameGraph::Report("percentile-sample", ProfileCategory::ECS, milliseconds);
			FrameGraph::EndFrame();
		}

		REQUIRE(FrameGraph::WriteSnapshot(path));
	}

	const std::string text = ReadAndRemove(path);
	const size_t entryStart = text.find("percentile-sample");
	REQUIRE(entryStart != std::string::npos);
	const size_t entryEnd = text.find('\n', entryStart);
	std::istringstream entry{text.substr(entryStart, entryEnd - entryStart)};
	std::string name;
	size_t frames = 0;
	float mean = 0.0f;
	float p50 = 0.0f;
	float p99 = 0.0f;
	float maximum = 0.0f;
	entry >> name >> frames >> mean >> p50 >> p99 >> maximum;

	REQUIRE(name == "percentile-sample");
	REQUIRE(frames == 10);
	REQUIRE(mean == 5.5f);
	REQUIRE(p50 == 6.0f);
	REQUIRE(p99 == 10.0f);
	REQUIRE(maximum == 10.0f);
}

TEST_CASE("a snapshot says when frames lost spans to the budget", "[framegraph]") {
	const auto path = std::filesystem::temp_directory_path() / "atomic-framegraph-dropped.txt";
	std::filesystem::remove(path);

	{
		Collecting collecting;
		FrameGraph::BeginFrame();
		for (size_t span = 0; span < FrameGraph::MAXIMUM_SPANS + 3; span++) {
			FrameGraph::Scope scope("filler", ProfileCategory::Engine);
		}
		FrameGraph::EndFrame();

		REQUIRE(FrameGraph::WriteSnapshot(path));
	}

	const std::string text = ReadAndRemove(path);
	REQUIRE(text.find("WARNING  3 spans were dropped") != std::string::npos);
}

TEST_CASE("a snapshot with nothing retained refuses rather than writing an empty file", "[framegraph]") {
	FrameGraph::SetEnabled(false);

	const auto path = std::filesystem::temp_directory_path() / "atomic-framegraph-empty.txt";
	std::filesystem::remove(path);

	REQUIRE_FALSE(FrameGraph::WriteSnapshot(path));
	REQUIRE_FALSE(std::filesystem::exists(path));
}

// --- timings measured somewhere else ------------------------------------------
//
// A worker's span cannot be recorded live, so the producer measures itself and
// hands the number back. These check the handed-over number lands in the tree
// without corrupting the arithmetic of the spans measured here.

TEST_CASE("a reported span carries its duration and category and stays a leaf", "[framegraph]") {
	Collecting collecting;
	const std::string host = "host.shared.0";

	FrameGraph::BeginFrame();
	FrameGraph::Report("worker", ProfileCategory::ECS, 12.5f);
	// Its work happened elsewhere, so a scope opened afterwards sits beside it.
	{ ENGINE_PROFILE_CAT("after", ProfileCategory::Engine); }
	FrameGraph::ReportNamed("host", host, ProfileCategory::Simulation, 2.5f);
	FrameGraph::ReportNamed("host", {}, ProfileCategory::Simulation, 1.5f);
	FrameGraph::EndFrame();

	const auto &spans = FrameGraph::Spans();
	REQUIRE(spans.size() == 4);
	CHECK(spans[0].Name == "worker");
	CHECK(spans[0].Milliseconds == 12.5f);
	CHECK(spans[0].Reported);
	CHECK(spans[0].Category == ProfileCategory::ECS);
	CHECK(spans[1].Depth == spans[0].Depth);
	CHECK(spans[2].Name == "host.shared.0");
	CHECK(spans[2].Milliseconds == 2.5f);
	// Empty text falls back to the stable name rather than drawing a blank bar.
	CHECK(spans[3].Name == "host");
	CHECK(FrameGraph::CategoryMilliseconds(ProfileCategory::ECS) == 12.5f);
	CHECK(FrameGraph::CategoryMilliseconds(ProfileCategory::Simulation) == 4.0f);
}

TEST_CASE("a completed synchronous record stays part of its parent", "[framegraph]") {
	Collecting collecting;

	FrameGraph::BeginFrame();
	{
		FrameGraph::Scope script("script beat", ProfileCategory::Script);
		BurnMilliseconds(3.0);
		FrameGraph::RecordNamed("binding", "luau.Workspace.Raycast", ProfileCategory::Script, 2.5f);
	}
	FrameGraph::EndFrame();

	const auto &spans = FrameGraph::Spans();
	REQUIRE(spans.size() == 2);
	CHECK(spans[1].Name == "luau.Workspace.Raycast");
	CHECK(spans[1].Parent == 0);
	CHECK_FALSE(spans[1].Reported);
	CHECK(spans[1].Milliseconds == 2.5f);
	CHECK(spans[0].SelfMilliseconds >= 0.0f);
	CHECK(spans[0].SelfMilliseconds < spans[0].Milliseconds);
}

TEST_CASE("a flood of records cannot drop the scopes after it", "[framegraph]") {
	// A script loop calling two bindings far more often than the buffer holds.
	// The scope that opens afterwards must still be recorded, and the calls past
	// the budget fold into their own name's bar rather than vanishing.
	Collecting collecting;
	constexpr size_t CALLS = FrameGraph::MAXIMUM_SPANS;

	FrameGraph::BeginFrame();
	{
		FrameGraph::Scope script("script beat", ProfileCategory::Script);
		for (size_t call = 0; call < CALLS; call++) {
			const std::string_view name = call % 2 == 0 ? "luau.__index" : "luau.__sub";
			FrameGraph::RecordNamed("binding", name, ProfileCategory::Script, 0.001f);
		}
	}
	{ FrameGraph::Scope cloth("deform.cloth", ProfileCategory::Simulation); }
	FrameGraph::EndFrame();

	const auto &spans = FrameGraph::Spans();
	CHECK(spans.size() < FrameGraph::MAXIMUM_RECORDED_SPANS + 8);
	CHECK(spans.back().Name == "deform.cloth");
	CHECK(FrameGraph::Dropped() == 0);

	double recorded = 0.0;
	for (const auto &span : spans) {
		if (span.Name == "luau.__index" || span.Name == "luau.__sub") {
			recorded += span.Milliseconds;
		}
	}
	CHECK(recorded > static_cast<double>(CALLS) * 0.001 * 0.99);
}

TEST_CASE("a reported child does not make its parent's self time negative", "[framegraph]") {
	// Eight workers each reporting five milliseconds under a batch that took
	// almost none. Subtracting forty from the parent would be a different
	// quantity, not merely a wrong one.
	Collecting collecting;

	FrameGraph::BeginFrame();
	{
		ENGINE_PROFILE_CAT("batch", ProfileCategory::ECS);
		for (int worker = 0; worker < 8; worker++) {
			FrameGraph::Report("worker", ProfileCategory::ECS, 5.0f);
		}
	}
	FrameGraph::EndFrame();

	const auto &spans = FrameGraph::Spans();
	REQUIRE(spans.size() == 9);
	REQUIRE(spans[0].Name == "batch");
	REQUIRE(spans[0].SelfMilliseconds >= 0.0f);
	REQUIRE(spans[0].SelfMilliseconds == spans[0].Milliseconds);
}

TEST_CASE("reported scopes nest and count their totals once", "[framegraph]") {
	Collecting collecting;

	FrameGraph::BeginFrame();
	{
		FrameGraph::ReportedScope workers("worlds", ProfileCategory::ECS, 10.0f);
		FrameGraph::ReportedScope world("world", ProfileCategory::ECS, 8.0f);
		FrameGraph::ReportedScope systems("ecs.systems", ProfileCategory::ECS, 7.0f);
		FrameGraph::ReportedScope phase("post-simulation", ProfileCategory::ECS, 7.0f);
		FrameGraph::Report("cleanup", ProfileCategory::ECS, 7.0f);
	}
	FrameGraph::EndFrame();

	const auto &spans = FrameGraph::Spans();
	REQUIRE(spans.size() == 5);
	for (size_t index = 0; index < spans.size(); index++) {
		CHECK(spans[index].Depth == index);
		CHECK(spans[index].Reported);
		if (index > 0) {
			CHECK(spans[index].Parent == index - 1);
		}
	}
	CHECK(spans[3].Name == "post-simulation");
	CHECK(spans[4].Name == "cleanup");

	const std::array<float, 5> self = {2.0f, 1.0f, 0.0f, 0.0f, 7.0f};
	for (size_t index = 0; index < self.size(); index++) {
		CHECK(spans[index].SelfMilliseconds == self[index]);
	}
	CHECK(FrameGraph::CategoryMilliseconds(ProfileCategory::ECS) == 10.0f);
}

TEST_CASE("reported world branches remain nested and adjacent", "[framegraph]") {
	Collecting collecting;

	FrameGraph::BeginFrame();
	{
		FrameGraph::Scope application("Application", ProfileCategory::Engine);
		FrameGraph::ReportedScope workers("worlds", ProfileCategory::ECS, 10.0f);
		{
			FrameGraph::ReportedScope left("left", ProfileCategory::ECS, 4.0f);
			FrameGraph::Report("left systems", ProfileCategory::ECS, 4.0f);
		}
		{
			FrameGraph::ReportedScope right("right", ProfileCategory::ECS, 6.0f);
			FrameGraph::Report("right systems", ProfileCategory::ECS, 6.0f);
		}
	}
	FrameGraph::EndFrame();

	const auto &spans = FrameGraph::Spans();
	REQUIRE(spans.size() == 6);
	CHECK(spans[0].Name == "Application");
	CHECK(spans[0].Depth == 0);
	CHECK(spans[0].Parent == FrameGraph::NO_PARENT);
	CHECK(spans[2].StartMilliseconds == spans[1].StartMilliseconds);
	CHECK(spans[3].StartMilliseconds == spans[2].StartMilliseconds);
	CHECK(spans[4].StartMilliseconds == spans[2].StartMilliseconds + 4.0f);
	CHECK(spans[5].StartMilliseconds == spans[4].StartMilliseconds);
}

TEST_CASE("late device durations do not shift reported CPU siblings", "[framegraph]") {
	Collecting collecting;

	FrameGraph::BeginFrame();
	{
		FrameGraph::Scope submit("submit", ProfileCategory::Render);
		FrameGraph::Report("worker before", ProfileCategory::ECS, 2.0f);
		FrameGraph::Report("gpu late query", ProfileCategory::Gpu, 100.0f);
		FrameGraph::Report("worker after", ProfileCategory::ECS, 3.0f);
	}
	FrameGraph::Report("root gpu query", ProfileCategory::Gpu, 1.0f);
	FrameGraph::EndFrame();

	const auto &spans = FrameGraph::Spans();
	REQUIRE(spans.size() == 5);
	CHECK(spans[1].Parent == 0);
	CHECK(spans[2].Parent == 0);
	CHECK(spans[2].Category == ProfileCategory::Gpu);
	CHECK(spans[2].Reported);
	CHECK(spans[2].Milliseconds == 100.0f);
	CHECK(spans[2].StartMilliseconds == 0.0f);
	CHECK(spans[3].StartMilliseconds == spans[1].StartMilliseconds + spans[1].Milliseconds);
	CHECK(spans[4].Parent == FrameGraph::NO_PARENT);
	CHECK(spans[4].StartMilliseconds == 0.0f);
	CHECK(FrameGraph::CategoryMilliseconds(ProfileCategory::Gpu) == 101.0f);
}

TEST_CASE("device time is its own category and does not inflate render", "[framegraph]") {
	// `Render` is CPU time recording commands; `Gpu` is the device running
	// them. Added together, a frame bound on recording would look the same as
	// one bound on fill rate.
	Collecting collecting;

	FrameGraph::BeginFrame();
	{
		ENGINE_PROFILE_CAT("record", ProfileCategory::Render);
		BurnMilliseconds(0.5);
		// What `render::Renderer::CollectTimings` does once a query resolves. Far more than the
		// half millisecond above can become on a busy machine.
		FrameGraph::Report("opaque", ProfileCategory::Gpu, 60'000.0f);
	}
	FrameGraph::EndFrame();

	REQUIRE(FrameGraph::CategoryMilliseconds(ProfileCategory::Gpu) == 60'000.0f);
	const float render = FrameGraph::CategoryMilliseconds(ProfileCategory::Render);
	REQUIRE(render >= 0.5f);
	REQUIRE(render < 60'000.0f);
}

TEST_CASE("names and domains cover every category and owner", "[framegraph]") {
	using engine::core::DomainOf;
	using engine::core::ProfileDomain;

	// `GetCategoryName` is a switch with no default, so a category added
	// without a case would draw as "?" and nothing in a build catches it.
	std::vector<std::string_view> names;
	for (size_t index = 0; index < static_cast<size_t>(ProfileCategory::Count); index++) {
		const std::string_view name = engine::core::GetCategoryName(static_cast<ProfileCategory>(index));
		REQUIRE(name != "?");
		REQUIRE_FALSE(name.empty());
		REQUIRE(std::find(names.begin(), names.end(), name) == names.end());
		names.push_back(name);
	}
	REQUIRE(engine::core::GetCategoryName(ProfileCategory::Count) == "?");

	names.clear();
	for (size_t index = 0; index < static_cast<size_t>(ProfileOwner::Count); index++) {
		const std::string_view name = engine::core::GetProfileOwnerName(static_cast<ProfileOwner>(index));
		REQUIRE(name != "?");
		REQUIRE(std::find(names.begin(), names.end(), name) == names.end());
		names.push_back(name);
	}
	CHECK(engine::core::GetProfileOwnerName(ProfileOwner::Count) == "?");

	for (const ProfileCategory category :
		 {ProfileCategory::ECS,
		  ProfileCategory::Physics,
		  ProfileCategory::Simulation,
		  ProfileCategory::Script,
		  ProfileCategory::Network,
		  ProfileCategory::Animation,
		  ProfileCategory::Bones,
		  ProfileCategory::Cloth,
		  ProfileCategory::Terrain})
		CHECK(DomainOf(category) == ProfileDomain::Simulation);
	for (const ProfileCategory category :
		 {ProfileCategory::Render,
		  ProfileCategory::Gpu,
		  ProfileCategory::Interface,
		  ProfileCategory::Particles,
		  ProfileCategory::Weather,
		  ProfileCategory::Images,
		  ProfileCategory::Portals})
		CHECK(DomainOf(category) == ProfileDomain::Render);
	CHECK(DomainOf(ProfileCategory::Audio) == ProfileDomain::Other);
	CHECK(DomainOf(ProfileCategory::Idle) == ProfileDomain::Other);
	CHECK(DomainOf(ProfileCategory::Count) == ProfileDomain::Other);
	CHECK(engine::core::GetProfileDomainName(ProfileDomain::Simulation) == "simulation");
	CHECK(engine::core::GetProfileDomainName(ProfileDomain::Count) == "?");
}

TEST_CASE("the subsystem categories carved out of ECS total separately", "[framegraph]") {
	Collecting collecting;

	FrameGraph::BeginFrame();
	{
		ENGINE_PROFILE_CAT("ecs.systems", ProfileCategory::ECS);
		{
			ENGINE_PROFILE_CAT("physics.solve", ProfileCategory::Physics);
			BurnMilliseconds(2.0);
		}
	}
	{
		ENGINE_PROFILE_CAT("replica.poll", ProfileCategory::Network);
		BurnMilliseconds(1.0);
	}
	{
		ENGINE_PROFILE_CAT("HashTree::Verify", ProfileCategory::Assets);
		BurnMilliseconds(1.0);
	}
	FrameGraph::EndFrame();

	REQUIRE(FrameGraph::CategoryMilliseconds(ProfileCategory::Physics) >= 2.0f);
	REQUIRE(FrameGraph::CategoryMilliseconds(ProfileCategory::Network) >= 1.0f);
	REQUIRE(FrameGraph::CategoryMilliseconds(ProfileCategory::Assets) >= 1.0f);

	// The physics span is nested inside the ECS one and totals are self time,
	// so the scheduler keeps only what it spent itself rather than counting
	// the physics time twice.
	REQUIRE(
		FrameGraph::CategoryMilliseconds(ProfileCategory::ECS) <
		FrameGraph::CategoryMilliseconds(ProfileCategory::Physics)
	);
}

// --- background analysis, worker traces and counts ------------------------------

namespace {
	// Analysis runs on its own thread while this lives.
	struct InBackground {
		InBackground() {
			FrameGraph::SetBackgroundAnalysis(true);
		}
		~InBackground() {
			FrameGraph::SetSink({});
			FrameGraph::SetBackgroundAnalysis(false);
		}
	};
}

TEST_CASE("background analysis publishes what the frame recorded", "[framegraph]") {
	Collecting collecting;
	InBackground background;

	FrameGraph::BeginFrame();
	{
		ENGINE_PROFILE_CAT("outer", ProfileCategory::Render);
		ENGINE_PROFILE_CAT("inner", ProfileCategory::Physics);
		BurnMilliseconds(1.0);
	}
	FrameGraph::EndFrame();
	FrameGraph::Flush();

	REQUIRE(FrameGraph::Spans().size() == 2);
	CHECK(FrameGraph::Spans()[0].Name == "outer");
	CHECK(FrameGraph::Spans()[1].Parent == 0);
	CHECK(FrameGraph::Spans()[0].Milliseconds >= FrameGraph::Spans()[1].Milliseconds);
	CHECK(FrameGraph::CategoryMilliseconds(ProfileCategory::Physics) >= 1.0f);
	CHECK(FrameGraph::FrameMilliseconds() >= 1.0f);
	CHECK(FrameGraph::HistoryFrames() == 1);
}

TEST_CASE("a frame the analysis has no room for is skipped without holding the frame up", "[framegraph]") {
	Collecting collecting;
	InBackground background;

	std::mutex held;
	std::atomic<size_t> analysed = 0;
	const std::thread::id frameThread = std::this_thread::get_id();
	std::atomic<bool> elsewhere = true;
	FrameGraph::SetSink([&](const engine::core::AnalysedFrame &) {
		elsewhere = elsewhere && std::this_thread::get_id() != frameThread;
		const std::lock_guard wait(held);
		analysed++;
	});

	const size_t before = FrameGraph::SkippedFrames();
	constexpr size_t FRAMES = FrameGraph::MAXIMUM_PENDING_FRAMES * 4;
	{
		// The sink cannot return, so this loop finishing is the property.
		const std::lock_guard busy(held);
		for (size_t frame = 0; frame < FRAMES; frame++) {
			FrameGraph::BeginFrame();
			{ ENGINE_PROFILE("work"); }
			FrameGraph::EndFrame();
		}
	}
	FrameGraph::Flush();

	const size_t skipped = FrameGraph::SkippedFrames() - before;
	CHECK(skipped > 0);
	CHECK(analysed + skipped == FRAMES);
	CHECK(elsewhere);
}

TEST_CASE(
	"a panel and a second reader see the same frames, and one leaves without the other", "[framegraph]"
) {
	Collecting collecting;
	size_t panel = 0;
	size_t beside = 0;
	const auto frame = [] {
		FrameGraph::BeginFrame();
		{ ENGINE_PROFILE("work"); }
		FrameGraph::EndFrame();
	};
	FrameGraph::SetSink([&](const engine::core::AnalysedFrame &seen) { panel += seen.Spans.size(); });
	engine::core::SetFrameReader([&](const engine::core::AnalysedFrame &seen) {
		beside += seen.Spans.size();
	});
	frame();
	FrameGraph::SetSink({});
	frame();
	engine::core::SetFrameReader({});
	frame();
	CHECK(panel == 1);
	CHECK(beside == 2);
}

TEST_CASE("a rule met in the background keeps the frame that met it", "[framegraph]") {
	Collecting collecting;
	InBackground background;

	const engine::core::FrameTrigger rule{
		.Name = "slow", .Subject = engine::core::TriggerSubject::Span, .Threshold = 0.0f
	};
	FrameGraph::SetTriggers({&rule, 1});
	FrameGraph::BeginFrame();
	{
		ENGINE_PROFILE("slow");
		BurnMilliseconds(0.1);
	}
	FrameGraph::EndFrame();
	// The frame a reader finds with the rule is the one that met it, however
	// many have ended since.
	while (FrameGraph::Triggered() == nullptr) {
		FrameGraph::BeginFrame();
		{ ENGINE_PROFILE("fine"); }
		FrameGraph::EndFrame();
	}

	REQUIRE(FrameGraph::Triggered() != nullptr);
	REQUIRE(FrameGraph::Spans().size() == 1);
	CHECK(FrameGraph::Spans()[0].Name == "slow");
	FrameGraph::SetTriggers({});
	FrameGraph::ClearTrigger();
}

TEST_CASE("a worker's trace joins the span that waited for it", "[framegraph]") {
	Collecting collecting;

	FrameGraph::Trace trace;
	FrameGraph::BeginFrame();
	{
		ENGINE_PROFILE_CAT("batch", ProfileCategory::Simulation);
		std::thread worker([&] {
			FrameGraph::TraceRecording recording(trace);
			const std::string name = std::string("a name the ") + "worker owns";
			ENGINE_PROFILE_DYNAMIC("world", name, ProfileCategory::Simulation);
			{
				ENGINE_PROFILE_CAT("solve", ProfileCategory::Cloth);
				BurnMilliseconds(2.0);
			}
			FrameGraph::Count("cloths", ProfileCategory::Cloth, 3.0);
		});
		worker.join();
		CHECK_FALSE(trace.IsEmpty());
		FrameGraph::Splice(trace);
		CHECK(trace.IsEmpty());
	}
	FrameGraph::EndFrame();

	const auto &spans = FrameGraph::Spans();
	REQUIRE(spans.size() == 3);
	CHECK(spans[1].Name == "a name the worker owns");
	CHECK(spans[1].Parent == 0);
	CHECK(spans[1].Reported);
	CHECK(spans[2].Name == "solve");
	CHECK(spans[2].Parent == 1);
	CHECK(spans[2].Depth == 2);
	CHECK(spans[2].SelfMilliseconds >= 2.0f);
	// The worker's time is inside its own tree once, and never taken out of the
	// wait on the frame's thread.
	CHECK(spans[1].SelfMilliseconds < spans[1].Milliseconds - 1.0f);
	CHECK(spans[0].SelfMilliseconds == spans[0].Milliseconds);
	CHECK(FrameGraph::OffThreadDropped() == 0);
	REQUIRE(FrameGraph::Counts().size() == 1);
	CHECK(FrameGraph::Counts()[0].Value == 3.0);
}

TEST_CASE("counts add up per name and system and start again each frame", "[framegraph]") {
	Collecting collecting;

	FrameGraph::BeginFrame();
	FrameGraph::Count("live", ProfileCategory::Particles, 2.0);
	FrameGraph::Count("live", ProfileCategory::Cloth, 7.0);
	FrameGraph::Count("live", ProfileCategory::Particles, 3.0);
	FrameGraph::EndFrame();

	REQUIRE(FrameGraph::Counts().size() == 2);
	for (const engine::core::FrameCount &count : FrameGraph::Counts())
		CHECK(count.Value == (count.Category == ProfileCategory::Particles ? 5.0 : 7.0));

	FrameGraph::BeginFrame();
	FrameGraph::EndFrame();
	CHECK(FrameGraph::Counts().empty());
}

// --- folded stacks ------------------------------------------------------------
//
// The flamegraph half. The arithmetic is a free function over hand-built spans,
// so these are about the fold and not about whether a collector was running.

TEST_CASE("folding turns spans into stacks of self time", "[framegraph]") {
	const std::vector<engine::core::FrameSpan> spans{
		{.Name = "tick", .Depth = 0, .Parent = FrameGraph::NO_PARENT, .SelfMilliseconds = 1.0f},
		{.Name = "delta", .Depth = 1, .Parent = 0, .SelfMilliseconds = 2.0f},
		{.Name = "seal", .Depth = 2, .Parent = 1, .SelfMilliseconds = 3.0f},
		{.Name = "snapshot", .Depth = 1, .Parent = 0, .SelfMilliseconds = 0.0f},
		// One name under two parents is two different costs.
		{.Name = "seal", .Depth = 2, .Parent = 3, .SelfMilliseconds = 5.0f},
		// Runtime names are copied from scripts and paths, so the separator is
		// text somebody can write. Splitting on it would invent a frame.
		{.Name = "a;b", .Depth = 1, .Parent = 0, .SelfMilliseconds = 0.5f},
		// Device time keeps its own line beside the recording that dispatched it.
		{.Name = "opaque",
		 .Depth = 1,
		 .Parent = 0,
		 .SelfMilliseconds = 9.0f,
		 .Category = ProfileCategory::Gpu,
		 .Reported = true},
	};

	engine::core::FoldedStacks totals;
	engine::core::AccumulateFoldedStacks(spans, totals);

	CHECK(totals.at("tick") == 1000.0);
	CHECK(totals.at("tick;delta") == 2000.0);
	CHECK(totals.at("tick;delta;seal") == 3000.0);
	CHECK(totals.at("tick;snapshot;seal") == 5000.0);
	CHECK(totals.count("tick;a;b") == 0);
	CHECK(totals.at("tick;a:b") == 500.0);
	CHECK(totals.at("tick;opaque") == 9000.0);

	// A running total: a flamegraph of a stress run is the run, not its last frame.
	for (int frame = 0; frame < 3; frame++) {
		engine::core::AccumulateFoldedStacks(spans, totals);
	}
	CHECK(totals.at("tick") == 4000.0);
}

TEST_CASE("a folded capture covers every frame and a new capture starts empty", "[framegraph]") {
	const auto path = std::filesystem::temp_directory_path() / "atomic-framegraph-test.folded";
	std::filesystem::remove(path);

	Collecting collecting;
	FrameGraph::SetFoldingEnabled(true);
	for (int frame = 0; frame < 5; frame++) {
		FrameGraph::BeginFrame();
		{
			ENGINE_PROFILE("outer");
			ENGINE_PROFILE("inner");
			BurnMilliseconds(0.2);
		}
		FrameGraph::EndFrame();
	}
	REQUIRE(FrameGraph::FoldedFrames() == 5);
	REQUIRE(FrameGraph::WriteFolded(path));

	// The nested span carries the time, so it is the line with a number on it.
	REQUIRE(ReadAndRemove(path).find("outer;inner ") != std::string::npos);

	// A second capture is a second run. Carrying the first one's stacks into it
	// would compare a change against a graph containing the code before it.
	FrameGraph::SetFoldingEnabled(true);
	REQUIRE(FrameGraph::FoldedFrames() == 0);
	REQUIRE_FALSE(FrameGraph::WriteFolded(path));
	REQUIRE_FALSE(std::filesystem::exists(path));

	FrameGraph::SetFoldingEnabled(false);
}

// --- the event scheduler -----------------------------------------------------
//
// The rules are process-wide, the same as the collector, so every case here
// disarms on the way out.

namespace {
	struct Armed {
		explicit Armed(std::vector<engine::core::FrameTrigger> rules) : Rules(std::move(rules)) {
			FrameGraph::SetTriggers(Rules);
			FrameGraph::ClearTrigger();
		}
		~Armed() {
			FrameGraph::SetTriggers({});
			FrameGraph::ClearTrigger();
		}

		std::vector<engine::core::FrameTrigger> Rules;
	};

	// A frame containing one span named `name` that took `milliseconds`.
	void FrameWith(std::string_view name, float milliseconds) {
		FrameGraph::BeginFrame();
		FrameGraph::ReportNamed("rule", name, ProfileCategory::Engine, milliseconds);
		FrameGraph::EndFrame();
	}
}

TEST_CASE("a rule stops the graph on the frame that meets it and latches", "[framegraph]") {
	Collecting collecting;
	Armed armed({engine::core::FrameTrigger{.Name = "slow", .Threshold = 1.0f}});

	FrameWith("slow", 0.5f);
	REQUIRE(FrameGraph::Triggered() == nullptr);

	FrameWith("slow", 3.0f);
	const engine::core::FrameTriggerHit *hit = FrameGraph::Triggered();
	REQUIRE(hit != nullptr);
	CHECK(hit->Subject == "slow");
	CHECK(hit->Reading == 3.0f);

	// A reader looks a few times a second and the spike is one frame, so the
	// hit must survive the next frame until somebody clears it.
	FrameGraph::BeginFrame();
	FrameGraph::EndFrame();
	REQUIRE(FrameGraph::Triggered() != nullptr);

	FrameGraph::ClearTrigger();
	REQUIRE(FrameGraph::Triggered() == nullptr);
}

TEST_CASE("an under rule waits for the span rather than firing without it", "[framegraph]") {
	Collecting collecting;
	Armed armed({engine::core::FrameTrigger{
		.Name = "absent",
		.Test = engine::core::TriggerTest::Below,
		.Threshold = 1.0f,
	}});

	// The span never runs, so there is no reading. Read as a zero this would
	// fire on every frame.
	FrameWith("something else", 0.5f);
	REQUIRE(FrameGraph::Triggered() == nullptr);

	FrameWith("absent", 2.0f);
	REQUIRE(FrameGraph::Triggered() == nullptr);

	FrameWith("absent", 0.5f);
	REQUIRE(FrameGraph::Triggered() != nullptr);
}

TEST_CASE("a rule that is off does not fire", "[framegraph]") {
	Collecting collecting;
	Armed armed({engine::core::FrameTrigger{.Name = "slow", .Threshold = 1.0f, .Enabled = false}});

	FrameWith("slow", 3.0f);
	REQUIRE(FrameGraph::Triggered() == nullptr);
}
