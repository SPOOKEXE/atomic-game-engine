#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <fstream>
#include <random>
#include <testrunner/Runner.hpp>

TEST_SUITE_ID("tools.testrunner.cascade")
TEST_DEPENDS("tools.testrunner.sha256")
TEST_TIER("fast")

namespace fs = std::filesystem;
using testrunner::CacheEntry;
using testrunner::CatchFilter;
using testrunner::ComputeSignatures;
using testrunner::DependencyClosures;
using testrunner::Suite;

namespace {

	// A directory that cleans itself up. The runner works on real files, so
	// testing it on real files keeps the test honest about what it covers.
	struct Scratch {
		fs::path Root;

		Scratch() {
			std::random_device device;
			Root = fs::temp_directory_path() /
				   ("testrunner-" + std::to_string(device()) + std::to_string(device()));
			fs::create_directories(Root);
		}
		~Scratch() {
			std::error_code error;
			fs::remove_all(Root, error);
		}

		fs::path Write(const std::string &name, std::string_view contents) const {
			const fs::path path = Root / name;
			std::ofstream file(path, std::ios::trunc);
			file << contents;
			return fs::weakly_canonical(path);
		}
	};

	Suite Make(const std::string &id, const fs::path &source, std::vector<std::string> depends = {}) {
		Suite suite;
		suite.Id = id;
		suite.Source = source;
		suite.Depends = std::move(depends);
		return suite;
	}

	std::map<std::string, std::string>
	Sign(const std::vector<Suite> &suites, const DependencyClosures &closures) {
		std::vector<std::string> warnings;
		return ComputeSignatures(suites, closures, warnings);
	}
}

TEST_CASE(
	"suite filters keep hidden helpers out, include GPU cases on request and narrow slow modes",
	"[cascade][gpu-filter][slow-filter]"
) {
	using testrunner::SlowCases;
	Suite render;
	render.Source = "/source/mono.engine/render/tests/SceneCapture.cpp";
	CHECK(CatchFilter(render, false) == "[#SceneCapture]~[gpu]~[.]");
	CHECK(CatchFilter(render, true) == "[#SceneCapture]~[.],[#SceneCapture][gpu]");

	Suite suite;
	suite.Source = "/source/mono.client/tests/PortalWalk.cpp";
	CHECK(CatchFilter(suite, false, SlowCases::Include) == "[#PortalWalk]~[gpu]~[.]");
	CHECK(CatchFilter(suite, false, SlowCases::Skip) == "[#PortalWalk]~[gpu]~[.]~[slow]");
	CHECK(CatchFilter(suite, false, SlowCases::Only) == "[#PortalWalk]~[gpu]~[.][slow]");
	// A term left unnarrowed would let slow GPU cases back in through the union.
	CHECK(CatchFilter(suite, true, SlowCases::Skip) == "[#PortalWalk]~[.]~[slow],[#PortalWalk][gpu]~[slow]");
	CHECK(CatchFilter(suite, true, SlowCases::Only) == "[#PortalWalk]~[.][slow],[#PortalWalk][gpu][slow]");
}

TEST_CASE("a signature covers the source and its header closure, in any include order", "[cascade]") {
	Scratch scratch;
	const auto source = scratch.Write("A.cpp", "one");
	const auto header = scratch.Write("A.hpp", "one");
	const auto second = scratch.Write("Second.hpp", "second");
	const fs::path generated = scratch.Root / "Generated.hpp";

	const std::vector<Suite> suites{Make("a", source)};
	const DependencyClosures closures{{source, {source, header, second, generated}}};

	// Stability is what lets CI and a laptop share a cache, so nothing
	// path-dependent or time-dependent may reach the digest.
	const auto first = Sign(suites, closures).at("a");
	CHECK(Sign(suites, closures).at("a") == first);

	// The compiler may report a translation unit's includes in any order. If
	// that reached the digest, a cache would miss for no reason.
	CHECK(Sign(suites, {{source, {source, generated, second, header}}}).at("a") == first);

	scratch.Write("A.cpp", "two");
	const auto sourceChanged = Sign(suites, closures).at("a");
	CHECK(sourceChanged != first);

	// The whole point: the test's own source did not change.
	scratch.Write("A.hpp", "two");
	const auto headerChanged = Sign(suites, closures).at("a");
	CHECK(headerChanged != sourceChanged);

	// A missing file hashes as absent rather than failing, and a generated
	// header appearing changes the signature, which is right: the translation
	// unit now includes something it did not before.
	scratch.Write("Generated.hpp", "now here");
	CHECK(Sign(suites, closures).at("a") != headerChanged);
}

TEST_CASE("a change cascades through declared dependencies and no further", "[cascade]") {
	Scratch scratch;
	const auto low = scratch.Write("Low.cpp", "low");
	const auto middle = scratch.Write("Middle.cpp", "middle");
	const auto high = scratch.Write("High.cpp", "high");
	const auto other = scratch.Write("Other.cpp", "other");

	const std::vector<Suite> suites{
		Make("low", low),
		Make("middle", middle, {"low"}),
		Make("high", high, {"middle"}),
		Make("other", other),
	};
	const DependencyClosures closures{
		{low, {low}},
		{middle, {middle}},
		{high, {high}},
		{other, {other}},
	};

	const auto before = Sign(suites, closures);
	scratch.Write("Low.cpp", "changed");
	const auto after = Sign(suites, closures);

	// Everything transitively above the change, and nothing else. This is the
	// property a timestamp or a flat file list cannot give.
	REQUIRE(before.at("low") != after.at("low"));
	REQUIRE(before.at("middle") != after.at("middle"));
	REQUIRE(before.at("high") != after.at("high"));
	REQUIRE(before.at("other") == after.at("other"));
}

TEST_CASE("a module's implementation signs its own suites and the suites above", "[cascade]") {
	// A suite is signed over its own translation unit's header closure, and a
	// module's `src/*.cpp` is in no test's closure - a test includes the header
	// and links the object. So the signature also walks the module's sources,
	// or editing an implementation and nothing else would re-run nothing.
	Scratch scratch;
	fs::create_directories(scratch.Root / "low" / "src");
	fs::create_directories(scratch.Root / "low" / "tests");
	fs::create_directories(scratch.Root / "high" / "tests");

	const auto lowTest = scratch.Write("low/tests/Low.cpp", "low test");
	const auto highTest = scratch.Write("high/tests/High.cpp", "high test");
	scratch.Write("low/src/Low.cpp", "one");
	const auto loose = scratch.Write("Loose.cpp", "loose");
	scratch.Write("Neighbour.cpp", "one");

	// `TEST_DEPENDS` carries the move to every suite above, because a
	// dependency's signature covers its own sources.
	const std::vector<Suite> suites{
		Make("low", lowTest),
		Make("high", highTest, {"low"}),
		Make("loose", loose),
	};
	const DependencyClosures closures{{lowTest, {lowTest}}, {highTest, {highTest}}, {loose, {loose}}};

	const auto before = Sign(suites, closures);
	scratch.Write("low/src/Low.cpp", "two");
	// The walk keys off a `tests` directory, so a suite not laid out that way
	// does not sign over whatever happens to sit beside it.
	scratch.Write("Neighbour.cpp", "two");
	const auto after = Sign(suites, closures);

	CHECK(before.at("low") != after.at("low"));
	CHECK(before.at("high") != after.at("high"));
	CHECK(before.at("loose") == after.at("loose"));
}

TEST_CASE("cycles, unknown dependencies and missing closures are reported, not fatal", "[cascade]") {
	Scratch scratch;
	const auto first = scratch.Write("First.cpp", "first");
	const auto second = scratch.Write("Second.cpp", "second");

	std::vector<std::string> cycle;
	const auto signatures = ComputeSignatures(
		{Make("first", first, {"second"}), Make("second", second, {"first"})},
		{{first, {first}}, {second, {second}}},
		cycle
	);
	CHECK(signatures.size() == 2);
	CHECK_FALSE(cycle.empty());

	std::vector<std::string> unknown;
	CHECK(
		ComputeSignatures({Make("a", first, {"does.not.exist"})}, {{first, {first}}}, unknown).count("a") == 1
	);
	CHECK_FALSE(unknown.empty());

	// Falling back to the source alone under-covers, and under-covering
	// silently is the failure mode this whole tool exists to avoid.
	std::vector<std::string> missing;
	ComputeSignatures({Make("a", first)}, {}, missing);
	CHECK_FALSE(missing.empty());
}

TEST_CASE("the cache round-trips verdicts and counts as text a person can read", "[cache]") {
	Scratch scratch;
	const fs::path path = scratch.Root / "smart-tests.txt";

	// The counts decide nothing about what runs. They are here so that a suite
	// the cascade skips still has a row in test-output.md rather than a hole.
	// An hour and a quarter in microseconds overflows 32 bits; it is not this
	// file's job to report seventy-one minutes less than it was.
	CacheEntry counted;
	counted.Signature = "abc123";
	counted.Passed = true;
	counted.CasesPassed = 12;
	counted.CasesSkipped = 1;
	counted.AssertionsPassed = 40;
	counted.Microseconds = 4'500'000'000ULL;
	REQUIRE(
		testrunner::SaveCache(path, {{"engine.core.types", counted}, {"engine.ecs.store", {"def456", false}}})
	);

	const auto read = testrunner::LoadCache(path);
	REQUIRE(read.size() == 2);
	CHECK(read.at("engine.core.types").Signature == "abc123");
	CHECK(read.at("engine.core.types").Passed);
	CHECK(read.at("engine.core.types").CasesPassed == 12);
	CHECK(read.at("engine.core.types").CasesSkipped == 1);
	CHECK(read.at("engine.core.types").AssertionsPassed == 40);
	CHECK(read.at("engine.core.types").Microseconds == 4'500'000'000ULL);
	CHECK(read.at("engine.ecs.store").Signature == "def456");
	CHECK_FALSE(read.at("engine.ecs.store").Passed);

	// It is called smart-tests.txt. A JSON blob behind a .txt extension is a
	// name that lies, and the point of the format is that a diff of it reads.
	std::ifstream file(path);
	const std::string contents((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
	CHECK(contents.find("engine.core.types\tpass\tabc123") != std::string::npos);
	CHECK(contents.find('{') == std::string::npos);
}

TEST_CASE("a trimmed cache line still reads, and another version or no file is empty", "[cache]") {
	Scratch scratch;
	const fs::path path = scratch.Root / "smart-tests.txt";

	// The signature is load-bearing and the counts are not, so a short line is
	// read for what it has. Discarding it would turn an edit meant to force one
	// suite to re-run into a full rebuild of the cache.
	{
		std::ofstream file(path);
		file << "# atomic smart-tests cache v3\n";
		file << "engine.core.types\tpass\tabc123\n";
	}
	const auto trimmed = testrunner::LoadCache(path);
	REQUIRE(trimmed.size() == 1);
	CHECK(trimmed.at("engine.core.types").Signature == "abc123");
	CHECK(trimmed.at("engine.core.types").CasesPassed == 0);

	// Signatures from a different version were computed differently. Reading
	// them would skip suites on the strength of numbers that do not mean the
	// same thing.
	{
		std::ofstream file(path, std::ios::trunc);
		file << "# atomic smart-tests cache v0\n";
		file << "engine.core.types\tpass\tabc123\n";
	}
	CHECK(testrunner::LoadCache(path).empty());

	CHECK(testrunner::LoadCache(scratch.Root / "missing.txt").empty());
}

TEST_CASE("derived common harness inputs invalidate only their binary consumers", "[cascade]") {
	Scratch scratch;
	const auto firstSource = scratch.Write("First.cpp", "first");
	const auto secondSource = scratch.Write("Second.cpp", "second");
	const auto benchmarkSource = scratch.Write("Benchmark.cpp", "benchmark");
	const auto driver = scratch.Write("TestMain.cpp", "driver");
	const auto registry = scratch.Write("Suites.cpp", "registry");
	const auto harnessHeader = scratch.Write("Suite.hpp", "header");
	const auto configure = scratch.Write("CMakeLists.txt", "harness target");
	const auto unrelated = scratch.Write("Unrelated.cpp", "production");
	const auto testBinary = scratch.Root / "test-binary";
	const auto benchBinary = scratch.Root / "bench-binary";
	auto first = Make("first", firstSource);
	first.Binary = testBinary;
	auto second = Make("second", secondSource);
	second.Binary = testBinary;
	auto benchmark = Make("benchmark", benchmarkSource);
	benchmark.Binary = benchBinary;
	const std::vector<Suite> suites{first, second, benchmark};
	const DependencyClosures closures{
		{firstSource, {firstSource}},
		{secondSource, {secondSource}},
		{benchmarkSource, {benchmarkSource}},
		{testBinary, {driver, registry, harnessHeader, configure}},
		{benchBinary, {registry, harnessHeader, configure}}
	};
	const auto before = Sign(suites, closures);
	scratch.Write("Unrelated.cpp", "unrelated production edit");
	CHECK(Sign(suites, closures) == before);
	scratch.Write("TestMain.cpp", "report serializer edit");
	const auto driverChanged = Sign(suites, closures);
	CHECK(driverChanged.at("first") != before.at("first"));
	CHECK(driverChanged.at("second") != before.at("second"));
	CHECK(driverChanged.at("benchmark") == before.at("benchmark"));
	scratch.Write("Suites.cpp", "registry edit");
	const auto registryChanged = Sign(suites, closures);
	for (const auto &suite : suites)
		CHECK(registryChanged.at(suite.Id) != driverChanged.at(suite.Id));
	scratch.Write("CMakeLists.txt", "changed harness target");
	const auto configureChanged = Sign(suites, closures);
	for (const auto &suite : suites)
		CHECK(configureChanged.at(suite.Id) != registryChanged.at(suite.Id));
	CHECK(fs::exists(unrelated));
}
