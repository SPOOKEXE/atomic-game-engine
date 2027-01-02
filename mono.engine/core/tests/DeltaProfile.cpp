#include <engine/core/DeltaProfile.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <string_view>
#include <thread>
#include <vector>

TEST_SUITE_ID("engine.core.deltaprofile")

using namespace engine::core;

namespace {
	const DeltaSource *SourceNamed(const DeltaSample &sample, std::string_view name) {
		for (const DeltaSource &source : sample.Sources)
			if (source.Name == name) return &source;
		return nullptr;
	}

	const DeltaNode *NodeAt(const std::vector<DeltaNode> &nodes, std::string_view path) {
		for (const DeltaNode &node : nodes)
			if (node.Path == path) return &node;
		return nullptr;
	}

	DeltaVerdict VerdictOf(const DeltaSample &sample, std::string_view name) {
		const DeltaSource *source = SourceNamed(sample, name);
		return source != nullptr ? JudgeDelta(*source, sample.ClosedFrames) : DeltaVerdict::Count;
	}

	// Every name a test here reads. The table never gives a row back, so they are taken
	// before the test that fills it can run.
	constexpr std::string_view NAMES[] = {
		"places.rows",
		"places.plain",
		"history",
		"verdict.unchanged",
		"verdict.scan",
		"verdict.busy",
		"verdict.nothing",
		"verdict.always",
		"verdict.split",
		"verdict.answer",
		"verdict.tick",
	};

	// Counting on for one test, from nothing, and off after it.
	struct Counting {
		Counting() {
			DeltaProfile::SetEnabled(true);
			for (const std::string_view name : NAMES)
				DeltaProfile::Record("test", name);
			DeltaProfile::Reset();
		}
		~Counting() {
			DeltaProfile::SetEnabled(false);
		}
	};
}

TEST_CASE("a mark counts nothing and evaluates nothing while the profiler is off", "[deltaprofile]") {
	DeltaProfile::SetEnabled(false);
	int asked = 0;
	const auto rows = [&asked] { return ++asked; };
	ENGINE_DELTA("test.off");
	ENGINE_DELTA_ROWS("test.off", rows(), rows());
	DeltaProfile::Record("test", "off");
	DeltaProfile::EndFrame();
	CHECK(asked == 0);

	const Counting counting;
	DeltaSample sample;
	DeltaProfile::Read(sample);
	CHECK(sample.ClosedFrames == 0);
	CHECK(SourceNamed(sample, "test.off") == nullptr);
}

TEST_CASE("the profiler counts by place and frame, also from workers", "[deltaprofile]") {
	const Counting counting;
	const auto mark = [](int rows) { ENGINE_DELTA_ROWS("test.places.rows", rows, 1); };
	mark(10);
	mark(20);
	ENGINE_DELTA("test.places.plain");
	// The same name from another place, and one put together at run time.
	ENGINE_DELTA_ROWS("test.places.rows", 5, 0);
	DeltaProfile::Record("test.places", std::string("rows"), 7, 7);
	DeltaProfile::EndFrame();

	std::vector<std::thread> workers;
	for (int worker = 0; worker < 4; worker++)
		workers.emplace_back([&mark] {
			for (int round = 0; round < 1000; round++)
				mark(2);
		});
	for (std::thread &worker : workers)
		worker.join();
	DeltaProfile::EndFrame();
	DeltaProfile::EndFrame();

	DeltaSample sample;
	DeltaProfile::Read(sample, {FrameStatistic::Raw, 2});
	REQUIRE(sample.Frames.size() == 3);
	CHECK(sample.Frames[0] == DeltaCount{5, 42, 9});
	CHECK(sample.Frames[2] == DeltaCount{});
	const DeltaSource *rows = SourceNamed(sample, "test.places.rows");
	REQUIRE(rows != nullptr);
	CHECK(rows->HasRows);
	CHECK(rows->Shown == DeltaCount{4, 42, 9});
	CHECK(rows->Total == DeltaCount{4004, 8042, 4009});
	CHECK(rows->ActiveFrames == 2);
	CHECK(rows->ChangedFrames == 2);
	CHECK(rows->Streak == 0);
	const DeltaSource *plain = SourceNamed(sample, "test.places.plain");
	REQUIRE(plain != nullptr);
	CHECK_FALSE(plain->HasRows);
	CHECK(plain->ActiveFrames == 1);

	// The newest frame, one that is not kept, and the worst of the last ten.
	DeltaProfile::Read(sample);
	CHECK(SourceNamed(sample, "test.places.rows")->Shown == DeltaCount{});
	DeltaProfile::Read(sample, {FrameStatistic::Raw, 3});
	CHECK(SourceNamed(sample, "test.places.rows")->Shown == DeltaCount{});
	DeltaProfile::Read(sample, {FrameStatistic::Maximum});
	CHECK(SourceNamed(sample, "test.places.rows")->Shown == DeltaCount{4000, 8000, 4000});

	// Off and on again starts over.
	DeltaProfile::SetEnabled(false);
	DeltaProfile::Read(sample);
	CHECK(sample.ClosedFrames == 3);
	DeltaProfile::SetEnabled(true);
	DeltaProfile::Read(sample);
	CHECK(sample.ClosedFrames == 0);
	CHECK(sample.Sources.empty());
}

TEST_CASE("history past its end forgets frames and keeps totals", "[deltaprofile]") {
	const Counting counting;
	const size_t frames = DeltaProfile::HISTORY + 10;
	for (size_t frame = 0; frame < frames; frame++) {
		ENGINE_DELTA_ROWS("test.history", frame, 0);
		DeltaProfile::EndFrame();
	}
	DeltaSample sample;
	DeltaProfile::Read(sample, {FrameStatistic::Raw, DeltaProfile::HISTORY - 1});
	REQUIRE(sample.Frames.size() == DeltaProfile::HISTORY);
	CHECK(sample.ClosedFrames == frames);
	CHECK(sample.Frames.front().Visited == 10);
	CHECK(SourceNamed(sample, "test.history")->Shown.Visited == 10);
	CHECK(SourceNamed(sample, "test.history")->Total.Hits == frames);
}

TEST_CASE("verdicts tell waste from work that answers a change", "[deltaprofile]") {
	const Counting counting;
	DeltaSample sample;
	for (int frame = 0; frame < 100; frame++) {
		ENGINE_DELTA_ROWS("test.verdict.unchanged", 600, frame == 0 ? 600 : 0);
		ENGINE_DELTA_ROWS("test.verdict.scan", 500, 3);
		ENGINE_DELTA_ROWS("test.verdict.busy", 500, 400);
		ENGINE_DELTA_ROWS("test.verdict.nothing", 0, 0);
		ENGINE_DELTA("test.verdict.always");
		for (int world = 0; world < 12; world++)
			ENGINE_DELTA_ROWS("test.verdict.split", 2, 2);
		// A world that ticks once in four frames, and an answer to a rare change.
		if (frame % 4 == 0) ENGINE_DELTA_ROWS("test.verdict.tick", 9, 0);
		if (frame % 40 == 0) ENGINE_DELTA_ROWS("test.verdict.answer", 5000, 1);
		DeltaProfile::EndFrame();
		if (frame == 5) {
			DeltaProfile::Read(sample);
			CHECK(VerdictOf(sample, "test.verdict.unchanged") == DeltaVerdict::None);
		}
	}
	DeltaProfile::Read(sample);
	CHECK(VerdictOf(sample, "test.verdict.unchanged") == DeltaVerdict::Unchanged);
	CHECK(VerdictOf(sample, "test.verdict.scan") == DeltaVerdict::Scan);
	CHECK(VerdictOf(sample, "test.verdict.busy") == DeltaVerdict::None);
	CHECK(VerdictOf(sample, "test.verdict.nothing") == DeltaVerdict::None);
	CHECK(VerdictOf(sample, "test.verdict.always") == DeltaVerdict::Always);
	CHECK(VerdictOf(sample, "test.verdict.split") == DeltaVerdict::Split);
	CHECK(VerdictOf(sample, "test.verdict.tick") == DeltaVerdict::Unchanged);
	CHECK(SourceNamed(sample, "test.verdict.tick")->LongestGap == 3);
	CHECK(VerdictOf(sample, "test.verdict.answer") == DeltaVerdict::None);
	for (size_t index = 1; index < static_cast<size_t>(DeltaVerdict::Count); index++) {
		CHECK_FALSE(DescribeDeltaVerdict(static_cast<DeltaVerdict>(index)).empty());
		CHECK(GetDeltaVerdictName(static_cast<DeltaVerdict>(index)) != "?");
	}

	const std::string report = FormatDeltaReport(sample, "tick");
	CHECK(report.find("in 100 ticks") != std::string::npos);
	const size_t suspects = report.find("### Suspects");
	const size_t tree = report.find("### Updates");
	REQUIRE(suspects != std::string::npos);
	REQUIRE(tree != std::string::npos);
	// Worst first, and nothing blameless among them.
	CHECK(report.find("test.verdict.unchanged") < report.find("test.verdict.scan"));
	CHECK(report.find("test.verdict.scan") < report.find("test.verdict.split"));
	CHECK(report.find("test.verdict.busy") == std::string::npos);
	CHECK(report.find("busy", tree) != std::string::npos);
}

TEST_CASE("dots make a tree that adds places up", "[deltaprofile]") {
	DeltaSample sample;
	sample.ClosedFrames = 100;
	const auto add = [&sample](std::string_view name, DeltaCount shown, uint64_t active) {
		DeltaSource source;
		source.Name = name;
		source.Shown = shown;
		source.Total = {shown.Hits * active, shown.Visited * active, shown.Changed * active};
		source.ActiveFrames = active;
		source.LongestGap = active == 100 ? 0 : 50;
		source.HasRows = shown.Visited > 0;
		sample.Sources.push_back(source);
	};
	add("render", {1, 0, 0}, 10);
	add("render-extra", {1, 0, 0}, 10);
	add("render.sky.clouds", {2, 10, 0}, 100);
	add("render.sky", {1, 4, 4}, 50);
	add("ecs", {3, 0, 0}, 1);

	const std::vector<DeltaNode> nodes = BuildDeltaTree(sample);
	REQUIRE(nodes.size() == 5);
	const DeltaNode *render = NodeAt(nodes, "render");
	const DeltaNode *sky = NodeAt(nodes, "render.sky");
	const DeltaNode *clouds = NodeAt(nodes, "render.sky.clouds");
	REQUIRE(render != nullptr);
	REQUIRE(sky != nullptr);
	REQUIRE(clouds != nullptr);
	CHECK(render->Own == DeltaCount{1, 0, 0});
	CHECK(render->Shown == DeltaCount{4, 14, 4});
	CHECK(render->Suspects == 1);
	CHECK(render->ActiveShare == 1.0f);
	CHECK(sky->Label == "sky");
	CHECK(sky->Depth == 1);
	CHECK(&nodes[sky->Parent] == render);
	CHECK(sky->Verdict == DeltaVerdict::None);
	CHECK(&nodes[clouds->Parent] == sky);
	CHECK(clouds->Verdict == DeltaVerdict::Unchanged);
	CHECK(NodeAt(nodes, "render-extra")->Parent == DeltaNode::NO_PARENT);
	for (size_t index = 0; index < nodes.size(); index++)
		CHECK((nodes[index].Parent == DeltaNode::NO_PARENT || nodes[index].Parent < index));
}

TEST_CASE("a sample is ranked by what was done for nothing, and written as JSON", "[deltaprofile]") {
	const auto place = [](std::string_view name, DeltaCount total, uint64_t changedFrames, bool rows) {
		DeltaSource source;
		source.Name = name;
		source.Total = total;
		source.ActiveFrames = 100;
		source.ChangedFrames = changedFrames;
		source.HasRows = rows;
		return source;
	};
	DeltaSample sample;
	sample.ClosedFrames = 100;
	sample.Sources = {
		place("a.busy", {100, 90000, 90000}, 100, true),
		place("b.quoted \"one\"", {100, 0, 0}, 0, false),
		place("c.scan", {100, 10000, 100}, 100, true),
		place("d.calm", {100, 100, 100}, 100, true),
	};
	std::vector<std::string_view> order;
	for (const DeltaRank &rank : RankDeltas(sample))
		order.push_back(rank.Source->Name);
	// The largest of all does nothing in vain, so both suspects come before it.
	CHECK(order == std::vector<std::string_view>{"c.scan", "b.quoted \"one\"", "a.busy", "d.calm"});

	CHECK(
		FormatDeltaJson(sample, "tick") ==
		"{\"schema\": 1, \"unit\": \"tick\", \"closed_frames\": 100, \"sources\": [\n"
		"  {\"name\": \"c.scan\", \"verdict\": \"scan\", \"hits\": 100, \"visited\": 10000, \"changed\": "
		"100, "
		"\"active_frames\": 100, \"changed_frames\": 100},\n"
		"  {\"name\": \"b.quoted \\\"one\\\"\", \"verdict\": \"always\", \"hits\": 100, \"visited\": null, "
		"\"changed\": null, \"active_frames\": 100, \"changed_frames\": 0},\n"
		"  {\"name\": \"a.busy\", \"verdict\": \"none\", \"hits\": 100, \"visited\": 90000, \"changed\": "
		"90000, "
		"\"active_frames\": 100, \"changed_frames\": 100},\n"
		"  {\"name\": \"d.calm\", \"verdict\": \"none\", \"hits\": 100, \"visited\": 100, \"changed\": 100, "
		"\"active_frames\": 100, \"changed_frames\": 100}\n]}\n"
	);
	CHECK(
		FormatDeltaJson({}) ==
		"{\"schema\": 1, \"unit\": \"frame\", \"closed_frames\": 0, \"sources\": [\n]}\n"
	);
}

TEST_CASE("names past the table share one row", "[deltaprofile]") {
	const Counting counting;
	const size_t names = DeltaProfile::MAXIMUM_SOURCES + 20;
	for (size_t index = 0; index < names; index++)
		DeltaProfile::Record("test.full", std::to_string(index), 1, 1);
	DeltaProfile::EndFrame();
	DeltaSample sample;
	DeltaProfile::Read(sample);
	CHECK(sample.Sources.size() <= DeltaProfile::MAXIMUM_SOURCES);
	const DeltaSource *overflow = SourceNamed(sample, DeltaProfile::OVERFLOW_NAME);
	REQUIRE(overflow != nullptr);
	CHECK(overflow->Shown.Hits >= 20);
	CHECK(sample.Frames.back().Hits == names);
}
