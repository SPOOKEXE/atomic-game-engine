#include <engine/core/BenchmarkReport.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>

TEST_SUITE_ID("engine.core.benchmarkreport")
TEST_DEPENDS("engine.core.deltaprofile")
TEST_DEPENDS("engine.core.framegraph")
TEST_DEPENDS("engine.core.gputraffic")
TEST_DEPENDS("engine.core.heapprofile")

using namespace engine::core;

namespace {
	struct ReportFile {
		std::filesystem::path Path =
			std::filesystem::temp_directory_path() / "mono-benchmark-report-test.json";
		~ReportFile() {
			std::error_code ignored;
			std::filesystem::remove(Path, ignored);
		}
		std::string Text() const {
			std::ifstream input(Path);
			std::ostringstream contents;
			contents << input.rdbuf();
			return contents.str();
		}
	};

	// The number after `name`, looked for from the first `section` on.
	double Number(const std::string &report, std::string_view section, std::string_view name) {
		INFO(section << " / " << name);
		const size_t start = report.find("\"" + std::string(section) + "\": ");
		REQUIRE(start != std::string::npos);
		const std::string key = "\"" + std::string(name) + "\": ";
		const size_t position = report.find(key, start);
		REQUIRE(position != std::string::npos);
		return std::stod(report.substr(position + key.size()));
	}

	GpuTrafficSource Label(std::string_view name, uint64_t uploaded, uint32_t copies, uint32_t frames) {
		GpuTrafficSource source;
		source.Name = name;
		source.Total.UploadBytes = uploaded;
		source.Total.Uploads = copies;
		source.ActiveFrames = frames;
		return source;
	}

	const BenchmarkRun FIVE_SECONDS{.Program = "client", .DurationSeconds = 5, .RequiredSeconds = 5};
}

TEST_CASE("a benchmark divides by drawn frames and never counts work twice", "[benchmarkreport]") {
	BenchmarkReport benchmark;
	// A run that was given up leaves nothing behind.
	benchmark.AddTurn({}, 500, 9);
	benchmark.EndFrame();
	benchmark.Begin({});

	const std::array<FrameSpan, 4> spans = {
		{{.Name = "render", .Milliseconds = 9, .SelfMilliseconds = 2, .Category = ProfileCategory::Render},
		 {.Name = "step",
		  .Depth = 1,
		  .Parent = 0,
		  .Milliseconds = 5,
		  .SelfMilliseconds = 5,
		  .Category = ProfileCategory::Physics},
		 {.Name = "worker", .SelfMilliseconds = 99, .Category = ProfileCategory::Render, .Reported = true},
		 {.Name = "wait", .SelfMilliseconds = 4, .Category = ProfileCategory::Idle}}
	};
	// Three turns of the loop make the first frame, one makes the second.
	benchmark.AddTurn(spans, 10, 2, 2);
	benchmark.AddTurn({}, 3, 0);
	benchmark.AddTurn({}, 2, 1);
	benchmark.EndFrame();
	benchmark.EndFrame(); // Nothing is open, so this is not a frame.
	benchmark.AddTurn({}, 5, 0);
	benchmark.EndFrame();
	REQUIRE(benchmark.FrameCount() == 2);

	ReportFile file;
	REQUIRE(benchmark.Write(file.Path, FIVE_SECONDS, {}, true));
	const std::string report = file.Text();
	CHECK(Number(report, "schema", "schema") == 2);
	CHECK(Number(report, "frames", "frames") == 2);
	CHECK(Number(report, "turns", "turns") == 4);
	CHECK(Number(report, "render", "mean") == 1);
	CHECK(Number(report, "physics", "mean") == 2.5);
	CHECK(Number(report, "physics", "max") == 5);
	CHECK(Number(report, "idle", "mean") == 2);
	CHECK(Number(report, "frame", "mean") == 10);
	CHECK(Number(report, "frame", "max") == 15);
	CHECK(Number(report, "dropped", "spans") == 1);
	CHECK(Number(report, "dropped", "worker_spans") == 2);
}

TEST_CASE("a benchmark reports only what happened inside its time", "[benchmarkreport]") {
	BenchmarkState initial;
	initial.Heap = {.LiveBytes = 100, .TotalBytes = 500, .TotalBlocks = 10};
	initial.Tags = {{"root", 60, 400, 8}, {"root;textures", 40, 100, 2}};
	initial.Counters = {{"net.sent", 7}, {"still", 3}};
	initial.Traffic.Sources = {Label("loading", 9000, 4, 4), Label("rows", 100, 1, 1)};

	initial.Updates.ClosedFrames = 100;
	for (size_t place = 0; place < 40; place++)
		initial.Updates.Sources.push_back(
			{.Name = place == 30 ? "render.scan" : "render.busy",
			 .Shown = {},
			 .Total = {100, place == 30 ? 100u : 1000u, place == 30 ? 0u : 1000u},
			 .ActiveFrames = 100,
			 .ChangedFrames = place == 30 ? 0u : 100u,
			 .HasRows = true}
		);

	BenchmarkState final;
	final.Heap = {.LiveBytes = 80, .LiveBlocks = 2, .TotalBytes = 700, .TotalBlocks = 14, .PeakBytes = 300};
	final.Tags = {{"root", 60, 410, 9}, {"root;textures", 15, 200, 4}, {"root;new \"one\"", 5, 90, 1}};
	final.Growth = {{.Path = "root", .BytesPerSecond = 12.5, .Fit = 0.9}};
	final.Counters = {{"net.sent", 19}, {"still", 3}, {"new", 2}};
	final.Traffic.Sources = {
		Label("loading", 9000, 4, 4), Label("rows", 164, 3, 2), Label("late", 1000, 1, 1)
	};

	BenchmarkReport benchmark;
	benchmark.Begin(initial);
	benchmark.AddTurn({}, 1, 0);
	benchmark.EndFrame();
	const std::array<BenchmarkMetric, 1> totals{{{"draw_calls", 12}}};
	const std::array<BenchmarkMetric, 1> levels{{{"gpu_live_bytes", 4096}}};
	ReportFile file;
	BenchmarkRun run = FIVE_SECONDS;
	run.WarmupSeconds = 10;
	run.FirstFrame = 77;
	run.Totals = totals;
	run.Levels = levels;
	REQUIRE(benchmark.Write(file.Path, run, final, true));
	const std::string report = file.Text();
	CHECK(Number(report, "warmup_seconds", "warmup_seconds") == 10);
	CHECK(Number(report, "first_frame", "first_frame") == 77);
	CHECK(Number(report, "totals", "cpu_allocated_bytes") == 200);
	CHECK(Number(report, "totals", "cpu_allocations") == 4);
	CHECK(Number(report, "totals", "draw_calls") == 12);
	CHECK(Number(report, "levels", "cpu_live_bytes") == 80);
	CHECK(Number(report, "levels", "cpu_peak_bytes") == 300);
	CHECK(Number(report, "levels", "gpu_live_bytes") == 4096);

	// What was sent while loading is in no figure, and the largest label is first.
	CHECK(Number(report, "totals", "upload_bytes") == 1064);
	CHECK(Number(report, "totals", "uploads") == 3);
	CHECK(report.find("loading") == std::string::npos);
	CHECK(report.find("\"late\"") < report.find("\"rows\""));
	CHECK(Number(report, "traffic", "active_frames") == 1);

	// The updates are those of the warm-up, the one for nothing first and the rest cut off.
	CHECK(Number(report, "update_frames", "update_frames") == 100);
	const size_t updates = report.find("\"updates\": [");
	const size_t listed = report.find(']', updates);
	CHECK(report.find("\"render.scan\", \"verdict\": \"unchanged\"", updates) < report.find("render.busy"));
	CHECK(Number(report, "updates", "visited") == 100);
	CHECK(Number(report, "updates", "changed_frames") == 0);
	size_t rows = 0;
	for (size_t at = updates; (at = report.find("{\"name\"", at)) < listed; at++)
		rows++;
	CHECK(rows == BenchmarkReport::LISTED);

	CHECK(Number(report, "heap_live", "live_bytes") == 60);
	CHECK(Number(report, "heap_churn", "allocated_bytes") == 100);
	CHECK(report.find("root;new \\\"one\\\"") != std::string::npos);
	CHECK(Number(report, "heap_growth", "bytes_per_second") == 12.5);
	CHECK(Number(report, "counters", "net.sent") == 12);
	CHECK(Number(report, "counters", "new") == 2);
	CHECK(report.find("\"still\"") == std::string::npos);
}

TEST_CASE("a benchmark reads the instruments of this process", "[benchmarkreport]") {
	GpuTraffic::SetEnabled(true);
	DeltaProfile::SetEnabled(true);
	DeltaProfile::EndFrame();
	CHECK(BenchmarkState::Read(true).Updates.ClosedFrames == 1);
	DeltaProfile::SetEnabled(false);
	CHECK(BenchmarkState::Read(true).Updates.ClosedFrames == 0);
	Metrics::Count("benchmarkreport.test", 5);
	BenchmarkReport benchmark;
	benchmark.Begin(BenchmarkState::Read(true));
	Metrics::Count("benchmarkreport.test", 3);
	GpuTraffic::Record("planted", GpuTransfer::Upload, 1 << 20);
	GpuTraffic::Record("planted", GpuTransfer::Wait, 1500);
	GpuTraffic::EndFrame();
	const std::vector<char> planted(1 << 20, 'x');
	benchmark.AddTurn({}, 1, 0);
	benchmark.EndFrame();
	const BenchmarkState final = BenchmarkState::Read(false);
	GpuTraffic::SetEnabled(false);

	ReportFile file;
	REQUIRE(benchmark.Write(file.Path, FIVE_SECONDS, final, true));
	const std::string report = file.Text();
	CHECK(Number(report, "counters", "benchmarkreport.test") == 3);
	CHECK(Number(report, "totals", "upload_bytes") == 1 << 20);
	CHECK(Number(report, "gpu_wait", "mean") == 1.5);
	if (HeapProfile::IsCompiledIn()) {
		// The planted megabyte and little else: reading and keeping times is left out.
		const double allocated = Number(report, "totals", "cpu_allocated_bytes");
		CHECK(allocated >= double(planted.size()));
		CHECK(allocated < double(planted.size()) * 1.05);
	}
}

TEST_CASE("a benchmark refuses incomplete and invalid runs", "[benchmarkreport]") {
	BenchmarkReport benchmark;
	benchmark.Begin({});
	ReportFile file;
	CHECK_FALSE(benchmark.Write(file.Path, FIVE_SECONDS, {}, true));
	benchmark.AddTurn({}, 1, 0);
	benchmark.EndFrame();
	CHECK_FALSE(benchmark.Write(file.Path, FIVE_SECONDS, {}, false));
	const auto refused = [&](auto change) {
		BenchmarkRun run = FIVE_SECONDS;
		change(run);
		return !benchmark.Write(file.Path, run, {}, true);
	};
	const std::array<BenchmarkMetric, 1> badName{{{"bad\"name", 1}}};
	const std::array<BenchmarkMetric, 1> badValue{{{"name", -1}}};
	CHECK(refused([](BenchmarkRun &run) { run.DurationSeconds = 4.9; }));
	CHECK(refused([](BenchmarkRun &run) { run.RequiredSeconds = 0; }));
	CHECK(refused([](BenchmarkRun &run) { run.DurationSeconds = std::numeric_limits<double>::infinity(); }));
	CHECK(refused([](BenchmarkRun &run) { run.Program = ""; }));
	CHECK(refused([&](BenchmarkRun &run) { run.Totals = badName; }));
	CHECK(refused([&](BenchmarkRun &run) { run.Levels = badValue; }));
	CHECK_FALSE(std::filesystem::exists(file.Path));
	CHECK(benchmark.Write(file.Path, FIVE_SECONDS, {}, true));

	benchmark.AddTurn({}, std::numeric_limits<double>::quiet_NaN(), 0);
	benchmark.EndFrame();
	CHECK_FALSE(benchmark.Write(file.Path, FIVE_SECONDS, {}, true));
}

TEST_CASE("a benchmark is measured a fixed time after the other program came", "[benchmarkreport]") {
	using Phase = BenchmarkSchedule::Phase;
	BenchmarkSchedule alone(10);
	CHECK(alone.Advance(2, true) == Phase::Warming);
	// The update profiler runs in the second half of the warm-up and never while measuring.
	CHECK_FALSE(alone.CountsUpdates());
	CHECK(alone.Advance(6.9, true) == Phase::Warming);
	CHECK_FALSE(alone.CountsUpdates());
	CHECK(alone.Advance(11, true) == Phase::Warming);
	CHECK(alone.CountsUpdates());
	CHECK(alone.Measured() == 0);
	CHECK(alone.Advance(12.5, true) == Phase::Measuring);
	CHECK_FALSE(alone.CountsUpdates());
	CHECK(alone.Measured() == 0);
	CHECK(alone.Advance(20, true) == Phase::Measuring);
	CHECK(alone.Measured() == 7.5);

	// Waiting is not warming up, and a peer that leaves ends the run for good.
	BenchmarkSchedule linked(10);
	CHECK(linked.Advance(30, false) == Phase::Waiting);
	CHECK(linked.Advance(35, true) == Phase::Warming);
	CHECK(linked.Advance(45, true) == Phase::Measuring);
	CHECK(linked.Advance(46, false) == Phase::Failed);
	CHECK(linked.Advance(47, true) == Phase::Failed);

	BenchmarkSchedule deserted(0);
	CHECK(deserted.Advance(59, false) == Phase::Waiting);
	CHECK(deserted.Advance(BenchmarkSchedule::LONGEST_WAIT_SECONDS, false) == Phase::Failed);
	CHECK(BenchmarkSchedule(0).Advance(0, true) == Phase::Measuring);
}
