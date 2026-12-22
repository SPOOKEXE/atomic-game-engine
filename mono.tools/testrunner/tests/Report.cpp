#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <fstream>
#include <random>
#include <testrunner/Report.hpp>

TEST_SUITE_ID("tools.testrunner.report")
TEST_SCENARIO_GROUP("tools.testrunner.report")

namespace fs = std::filesystem;
using testrunner::CaseReport;
using testrunner::SuiteReport;

namespace {

	// A directory that cleans itself up, the same shape as the one in
	// Cascade.cpp. The report writes real files, so it is tested on real files.
	struct Scratch {
		fs::path Root;

		Scratch() {
			std::random_device device;
			Root = fs::temp_directory_path() /
				   ("testreport-" + std::to_string(device()) + std::to_string(device()));
			fs::create_directories(Root);
		}
		~Scratch() {
			std::error_code error;
			fs::remove_all(Root, error);
		}
	};

	std::string Read(const fs::path &path) {
		std::ifstream file(path);
		return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
	}

	// A suite with `passed` green cases and `failed` red ones, each costing a
	// millisecond, and the suite as a whole costing ten more than its cases -
	// which is the shape a real one has, process startup being nobody's case.
	SuiteReport Make(std::string id, unsigned passed, unsigned failed = 0, bool ran = true) {
		SuiteReport report;
		report.Id = std::move(id);
		report.Ran = ran;
		report.Passed = failed == 0;
		report.CasesPassed = passed;
		report.CasesFailed = failed;
		report.AssertionsPassed = passed * 2;

		for (unsigned index = 0; index < passed + failed; index++) {
			CaseReport entry;
			entry.Name = "case " + std::to_string(index);
			entry.Failed = index >= passed;
			entry.Microseconds = 1'000;
			report.Cases.push_back(std::move(entry));
		}
		report.Microseconds = (passed + failed) * 1'000ULL + 10'000ULL;

		// A cached suite has its total and none of the breakdown, because
		// smart-tests.txt is one line per suite.
		if (!ran) {
			report.Cases.clear();
		}
		return report;
	}
}

namespace {
	size_t Count(const std::string &text, const std::string &needle) {
		size_t found = 0;
		for (size_t at = text.find(needle); at != std::string::npos; at = text.find(needle, at + 1)) {
			found++;
		}
		return found;
	}
}

// ---------------------------------------------------------------------------
// Reading what a test binary reported
// ---------------------------------------------------------------------------

TEST_CASE("a report's counts, verdicts and case costs come back out of it", "[report]") {
	SuiteReport report;
	REQUIRE(
		testrunner::ParseSuiteReport(
			"# mono test report v2\n"
			"case\tpass\t3\t0\t1500\tit adds up\n"
			"case\tskip\t0\t0\t4\tnot on this platform\n"
			"case\tfail\t0\t1\t900\ta column keeps its order\n"
			"total\t1\t1\t1\t3\t1\n",
			report
		)
	);

	CHECK(report.CasesPassed == 1);
	CHECK(report.CasesFailed == 1);
	CHECK(report.CasesSkipped == 1);
	CHECK(report.AssertionsPassed == 3);
	CHECK(report.CaseCount() == 3);

	REQUIRE(report.Cases.size() == 3);
	CHECK(report.Cases[0].Name == "it adds up");
	CHECK(report.Cases[0].Microseconds == 1500);
	CHECK_FALSE(report.Cases[0].Failed);
	CHECK(report.Cases[1].Skipped);
	CHECK(report.Cases[1].Microseconds == 4);
	CHECK(report.Cases[2].Failed);
	CHECK(report.Cases[2].Name == "a column keeps its order");

	// The suite's own duration is measured by the runner, around the process.
	// A report file cannot know it, so parsing must not invent one.
	CHECK(report.Microseconds == 0);
	CHECK(report.CaseMicroseconds() == 2404);
}

TEST_CASE("a foreign, unfinished or malformed report is refused, not misread", "[report]") {
	SuiteReport report;
	// Numbers gathered differently do not mean the same thing, and a report is
	// held to the same standard as the cache. v1 had no timings, so its `case`
	// lines would parse with the name where the duration goes.
	CHECK_FALSE(testrunner::ParseSuiteReport("# mono test report v1\ntotal\t9\t0\t0\t9\t0\n", report));
	CHECK(report.CasesPassed == 0);

	// A binary that died halfway leaves a file whose every line parses. The
	// totals line is what says the run got to the end, so its absence is the
	// signal - the alternative is a crash reported as a suite of three cases
	// that all passed.
	CHECK_FALSE(
		testrunner::ParseSuiteReport(
			"# mono test report v2\n"
			"case\tpass\t1\t0\t10\tone\n"
			"case\tpass\t1\t0\t10\ttwo\n",
			report
		)
	);

	// Malformed totals do not become a zero-case report.
	report.Id = "tools.testrunner.report";
	CHECK_FALSE(testrunner::ParseSuiteReport("# mono test report v2\ntotal\tbad\t0\t0\t0\t0\n", report));
	CHECK(report.Id == "tools.testrunner.report");
	CHECK(report.CaseCount() == 0);
	CHECK_FALSE(
		testrunner::ParseSuiteReport(
			"# mono test report v2\ncase\tpass\t1\t0\t1\tone\ntotal\t0\t0\t0\t0\t0\n", report
		)
	);
	CHECK(report.Cases.empty());

	// A complete report of zero cases is a real answer.
	CHECK(testrunner::ParseSuiteReport("# mono test report v2\ntotal\t0\t0\t0\t0\t0\n", report));
	CHECK(report.CaseCount() == 0);
}

TEST_CASE("a report file round-trips through the disk, and a missing one is refused", "[report]") {
	Scratch scratch;
	const fs::path path = scratch.Root / "report.tsv";
	{
		std::ofstream file(path);
		file << "# mono test report v2\ncase\tpass\t2\t0\t70\tone\ntotal\t1\t0\t0\t2\t0\n";
	}

	SuiteReport report;
	REQUIRE(testrunner::ReadSuiteReport(path, report));
	CHECK(report.CasesPassed == 1);
	CHECK(report.AssertionsPassed == 2);
	CHECK(report.CaseMicroseconds() == 70);

	CHECK_FALSE(testrunner::ReadSuiteReport(scratch.Root / "missing.tsv", report));
}

// ---------------------------------------------------------------------------
// Durations
// ---------------------------------------------------------------------------

TEST_CASE("a duration is read in its unit, the same on either side of a boundary", "[report]") {
	using testrunner::FormatDuration;

	CHECK(FormatDuration(0) == "0 \xc2\xb5s");
	CHECK(FormatDuration(870) == "870 \xc2\xb5s");
	CHECK(FormatDuration(4'200) == "4.2 ms");
	CHECK(FormatDuration(310'000) == "310 ms");
	CHECK(FormatDuration(1'240'000) == "1.24 s");

	// Every boundary from one unit to the next, so that a suite does not read
	// as "1000 ms" on one machine and "1.00 s" on another.
	CHECK(FormatDuration(999) == "999 \xc2\xb5s");
	CHECK(FormatDuration(1'000) == "1.0 ms");
	CHECK(FormatDuration(9'999) == "10.0 ms");
	CHECK(FormatDuration(10'000) == "10 ms");
	CHECK(FormatDuration(999'999) == "1000 ms");
	CHECK(FormatDuration(1'000'000) == "1.00 s");
}

// ---------------------------------------------------------------------------
// The documents
// ---------------------------------------------------------------------------

TEST_CASE("the sections are the identifier, one level at a time, at any depth", "[report]") {
	const std::string page = testrunner::RenderMarkdown(
		{Make("engine.core.arguments", 4),
		 Make("engine.ecs.store", 3),
		 Make("tools.docgen.filter", 2),
		 Make("engine.ecs.column.core", 5),
		 Make("standalone", 1)}
	);

	// A. Top-level headings, one per first component.
	CHECK(page.find("\n## engine\n") != std::string::npos);
	CHECK(page.find("\n## tools\n") != std::string::npos);

	// A.B. The second component groups within the first, rather than every
	// suite becoming its own heading.
	CHECK(page.find("\n### engine.core\n") != std::string::npos);
	CHECK(page.find("\n### engine.ecs\n") != std::string::npos);

	// A.B.C. The suite itself is a row, whatever its depth.
	CHECK(page.find("`engine.core.arguments`") != std::string::npos);
	CHECK(page.find("`engine.ecs.column.core`") != std::string::npos);

	// Nothing declares a one-component identifier today. If something does,
	// it belongs in the report rather than in a section that never renders.
	CHECK(page.find("\n## standalone\n") != std::string::npos);
	CHECK(page.find("`standalone`") != std::string::npos);
}

TEST_CASE("the summary states the totals, a failure and a cached row", "[report]") {
	const std::string green =
		testrunner::RenderMarkdown({Make("engine.core.arguments", 4), Make("engine.ecs.store", 3)});
	CHECK(green.find("7 of 7 case(s) passed") != std::string::npos);
	CHECK(green.find("All suites green") != std::string::npos);

	// Suites overlap, so the sum must not read as the time a person waited. A
	// caller that does not know the wall time gets no sentence about it.
	const std::vector<SuiteReport> pair{Make("engine.core.arguments", 4), Make("engine.ecs.store", 3)};
	const testrunner::RunReport run{.WallMicroseconds = 2'500'000, .Workers = 6};
	CHECK(green.find("summed over suites") != std::string::npos);
	CHECK(green.find("Wall time") == std::string::npos);
	CHECK(
		testrunner::RenderMarkdown(pair, run).find("Wall time 2.50 s with 6 worker(s).") != std::string::npos
	);
	CHECK(testrunner::RenderHtml(pair, run).find("Wall time 2.50 s with 6 worker(s).") != std::string::npos);

	auto red = Make("engine.ecs.store", 3, 1);
	red.Cases.back().Name = "a column keeps its order";
	const std::string failing = testrunner::RenderMarkdown({Make("engine.core.arguments", 4), red});
	CHECK(failing.find("**Failing.**") != std::string::npos);
	CHECK(failing.find("1 failed") != std::string::npos);
	CHECK(failing.find("a column keeps its order") != std::string::npos);

	// A green row a person cannot tell from a row nothing re-checked is a
	// green row that lies by omission.
	const std::string cached = testrunner::RenderMarkdown({Make("engine.core.arguments", 4, 0, false)});
	CHECK(cached.find("pass (cached)") != std::string::npos);
	CHECK(cached.find("1 were unchanged") != std::string::npos);

	// An empty run is a document rather than a crash.
	const std::string empty = testrunner::RenderMarkdown({});
	CHECK(empty.find("# Test results") != std::string::npos);
	CHECK(empty.find("0 of 0 case(s) passed") != std::string::npos);
}

TEST_CASE("a fresh slow-only report distinguishes empty suites from cached results", "[report]") {
	SuiteReport empty;
	empty.Id = "engine.core.no-slow-cases";
	empty.Passed = true;
	empty.NoSlowCases = true;
	const auto freshMarkdown = testrunner::RenderMarkdown({empty});
	const auto freshHtml = testrunner::RenderHtml({empty});
	CHECK(freshMarkdown.find("0 ran; 0 were unchanged") != std::string::npos);
	CHECK(freshMarkdown.find("1 had no slow cases") != std::string::npos);
	CHECK(freshMarkdown.find("pass (cached)") == std::string::npos);
	CHECK(freshMarkdown.find("no slow cases") != std::string::npos);
	CHECK(freshHtml.find("0 ran &middot; 0 carried forward") != std::string::npos);
	CHECK(freshHtml.find("1 without slow cases") != std::string::npos);
	CHECK(freshHtml.find("pass (cached)") == std::string::npos);

	const auto mixed =
		testrunner::RenderHtml({empty, Make("engine.core.ran", 1), Make("engine.ecs.cached", 1, 0, false)});
	CHECK(mixed.find("1 ran &middot; 1 carried forward") != std::string::npos);
	CHECK(mixed.find("1 without slow cases") != std::string::npos);
	CHECK(mixed.find("pass (cached)") != std::string::npos);
}

// ---------------------------------------------------------------------------
// Timings
// ---------------------------------------------------------------------------

TEST_CASE("every row carries its suite's cost and its worst case's", "[report]") {
	// Make() gives four cases of a millisecond each plus ten of overhead.
	const std::string page =
		testrunner::RenderMarkdown({Make("engine.core.arguments", 4), Make("engine.ecs.store", 3)});
	CHECK(page.find("| Time |") != std::string::npos);
	CHECK(page.find("| 14 ms |") != std::string::npos);
	// 14 ms + 13 ms.
	CHECK(page.find("27 ms summed over suites.") != std::string::npos);

	// A suite that is slow because one case is pathological and a suite that
	// is slow because two hundred are ordinary want different fixes, and the
	// two numbers side by side are what tells them apart.
	auto suite = Make("engine.core.arguments", 4);
	suite.Cases.front().Microseconds = 900'000;
	suite.Microseconds = 910'000;
	const std::string slow = testrunner::RenderMarkdown({suite});
	CHECK(slow.find("| Slowest case |") != std::string::npos);
	CHECK(slow.find("| 910 ms | 900 ms |") != std::string::npos);

	// A cached suite has a total and no breakdown. Zero would be a claim, and
	// a false one.
	CHECK(
		testrunner::RenderMarkdown({Make("engine.core.arguments", 4, 0, false)}).find("| - |") !=
		std::string::npos
	);
}

// ---------------------------------------------------------------------------
// The flamegraph
// ---------------------------------------------------------------------------

TEST_CASE("the flamegraph is a box per frame, as wide as its share, widest first", "[report]") {
	const std::string html =
		testrunner::RenderHtml({Make("engine.core.arguments", 2), Make("tools.docgen.filter", 1)});
	CHECK(html.find("Where the time went") != std::string::npos);
	// Root, two firsts, two seconds, two suites, three cases.
	CHECK(Count(html, "class=\"box\"") == 10);

	// One suite of 12 ms and one of 11 ms under the same section: the first is
	// 12/23 of it. Width is the only thing a flamegraph means.
	const std::string shared =
		testrunner::RenderHtml({Make("engine.core.arguments", 2), Make("engine.core.paths", 1)});
	CHECK(shared.find("width:100.0000%") != std::string::npos);
	CHECK(shared.find("width:52.1739%") != std::string::npos);
	CHECK(shared.find("width:47.8261%") != std::string::npos);

	// Whichever order they arrive in, the expensive one is on the left, where
	// somebody reading a flamegraph already looks.
	const std::string ordered =
		testrunner::RenderHtml({Make("engine.core.paths", 1), Make("engine.core.arguments", 9)});
	CHECK(ordered.find("engine.core.arguments") < ordered.find("engine.core.paths"));
}

TEST_CASE("a cached suite is a washed-out leaf, and a timeless run draws no graph", "[report]") {
	const std::string html = testrunner::RenderHtml({Make("engine.core.arguments", 4, 0, false)});
	// Root, first, second, suite - and no cases, because smart-tests.txt keeps
	// a suite's total and not its breakdown.
	CHECK(Count(html, "class=\"box\"") == 4);
	// And it is drawn washed out, so the gap is visible rather than implied.
	CHECK(html.find("22% 58%)") != std::string::npos);

	// Every width would be a division by zero. A missing section is honest; a
	// graph of undefined proportions is not.
	SuiteReport instant;
	instant.Id = "engine.core.arguments";
	instant.Ran = true;
	instant.Passed = true;
	const std::string timeless = testrunner::RenderHtml({instant});
	CHECK(timeless.find("Where the time went") == std::string::npos);
	CHECK(timeless.find("engine.core.arguments") != std::string::npos);
}

TEST_CASE("a box keeps its colour between runs", "[report]") {
	// Hue comes from the label, so a person can follow one suite across two
	// reports. A colour drawn from position would move whenever anything else
	// got slower.
	const std::string first =
		testrunner::RenderHtml({Make("engine.core.arguments", 2), Make("engine.core.paths", 1)});
	const std::string second = testrunner::RenderHtml({Make("engine.core.arguments", 2)});

	const size_t at = first.find("background:hsl(");
	REQUIRE(at != std::string::npos);
	REQUIRE(second.find(first.substr(at, 20)) != std::string::npos);
}

TEST_CASE("the documents agree, and repeat byte for byte in any suite order", "[report]") {
	const std::vector<SuiteReport> forwards{Make("engine.core.arguments", 4), Make("engine.ecs.store", 3)};
	const std::vector<SuiteReport> backwards{Make("engine.ecs.store", 3), Make("engine.core.arguments", 4)};

	const std::string sentence = "7 of 7 case(s) passed";
	CHECK(testrunner::RenderMarkdown(forwards).find(sentence) != std::string::npos);
	CHECK(testrunner::RenderHtml(forwards).find(sentence) != std::string::npos);

	// No timestamp, so a diff of the checked-out file shows what moved rather
	// than that it was written again.
	CHECK(testrunner::RenderMarkdown(forwards) == testrunner::RenderMarkdown(forwards));
	CHECK(testrunner::RenderHtml(forwards) == testrunner::RenderHtml(forwards));
	CHECK(testrunner::RenderMarkdown(forwards) == testrunner::RenderMarkdown(backwards));
}

TEST_CASE("the page is self-contained and its readouts need no script", "[report]") {
	const std::string html = testrunner::RenderHtml({Make("engine.core.arguments", 2)});

	// A report that needs a network to render is a report that does not render
	// on a build machine.
	CHECK(html.find("http://") == std::string::npos);
	CHECK(html.find("https://") == std::string::npos);
	CHECK(html.find("<script") == std::string::npos);

	// Hovering a case must not also light up its suite's readout. The child
	// boxes live in .row, a sibling of this box, so the general-sibling
	// combinator is what gets the nesting right.
	CHECK(html.find(".flame .box:hover ~ .tip { display: block; }") != std::string::npos);

	// A box one pixel wide at the right-hand edge would carry a panel that
	// overflows the window, and CSS cannot measure the edge to avoid it.
	// Fixed to the viewport, every readout is the same size in the same place.
	CHECK(html.find(".flame .tip { display: none; position: fixed;") != std::string::npos);
}

TEST_CASE("a test name is text in the page and in the flamegraph, not markup", "[report]") {
	auto red = Make("engine.core.arguments", 0, 1);
	red.Cases.back().Name = "a <script> tag & an ampersand";
	const std::string html = testrunner::RenderHtml({red});
	CHECK(html.find("&lt;script&gt; tag &amp; an ampersand") != std::string::npos);
	CHECK(html.find("<script>") == std::string::npos);

	// The label goes in an element and the same string goes in a title
	// attribute. The attribute is the one that would break out of its quotes.
	auto suite = Make("engine.core.arguments", 1);
	suite.Cases.front().Name = "quotes \" and <angles>";
	const std::string quoted = testrunner::RenderHtml({suite});
	CHECK(quoted.find("title=\"quotes \" and") == std::string::npos);
	CHECK(quoted.find("&lt;angles&gt;") != std::string::npos);
}

// ---------------------------------------------------------------------------
// The hover readout
// ---------------------------------------------------------------------------

TEST_CASE("every box carries a readout that says more than the box can", "[report]") {
	const std::string plain = testrunner::RenderHtml({Make("engine.core.arguments", 2)});
	CHECK(Count(plain, "class=\"box\"") > 0);
	CHECK(Count(plain, "class=\"tip\"") == Count(plain, "class=\"box\""));

	// The counts, the worst case, and the time no case accounts for - which is
	// the number a box cannot show and the reason to hover one.
	auto suite = Make("engine.core.arguments", 3);
	suite.Cases.front().Microseconds = 900'000;
	suite.Microseconds = 950'000;
	const std::string html = testrunner::RenderHtml({suite});
	CHECK(html.find("3 case(s)") != std::string::npos);
	CHECK(html.find("6 assertion(s)") != std::string::npos);
	CHECK(html.find("slowest case 900 ms") != std::string::npos);
	CHECK(html.find("48 ms outside any case") != std::string::npos);

	// The bottom row is names a person wrote, and two suites may reasonably
	// have written the same one, so a case names the suite it came from.
	auto named = Make("engine.ecs.store", 1);
	named.Cases.front().Name = "a column keeps its order";
	const std::string owned = testrunner::RenderHtml({named});
	CHECK(owned.find("a column keeps its order") != std::string::npos);
	CHECK(owned.find("in engine.ecs.store") != std::string::npos);
}

TEST_CASE("a readout says what share of its parent a frame is", "[report]") {
	const std::string html =
		testrunner::RenderHtml({Make("engine.core.arguments", 2), Make("engine.core.paths", 1)});

	// The width is the fact a flamegraph is made of, so it is also stated in
	// words - 12 ms of the section's 23 ms.
	REQUIRE(html.find("52.2% of engine.core") != std::string::npos);

	// The root is a share of nothing, so its own readout does not claim to be
	// one - even though its children all say "of all suites".
	const std::string opening = "class=\"tip\"><b>all suites</b><span>";
	const size_t at = html.find(opening);
	REQUIRE(at != std::string::npos);

	const size_t from = at + opening.size();
	const std::string readout = html.substr(from, html.find("</span>", from) - from);
	REQUIRE(readout.find("% of") == std::string::npos);
}

TEST_CASE("both documents land where they were asked for", "[report]") {
	Scratch scratch;
	const fs::path directory = scratch.Root / "nested" / "report";

	// The directory does not exist yet, on purpose: .cache/ is not there on a
	// fresh clone either.
	REQUIRE(testrunner::WriteReports(directory, {Make("engine.core.arguments", 4)}));

	REQUIRE(fs::exists(directory / "test-output.md"));
	REQUIRE(fs::exists(directory / "test-output.html"));
	REQUIRE(Read(directory / "test-output.md").find("`engine.core.arguments`") != std::string::npos);
	REQUIRE(Read(directory / "test-output.html").find("<!doctype html>") != std::string::npos);
}

TEST_CASE("v3 reports retain ownership and reject incomplete attribution", "[report][scenario]") {
	SuiteReport report;
	const std::string valid =
		"# mono test report "
		"v3\nfailure-exit\t42\nsource\t1\t/src/First.cpp\nmanifest-end\ncase\tpass\t2\t0\t10\t/src/"
		"First.cpp\tcheck\ntotal\t1\t0\t0\t2\t0\n";
	REQUIRE(testrunner::ParseSuiteReport(valid, report));
	REQUIRE(report.Cases.size() == 1);
	CHECK(report.Cases[0].Source == "/src/First.cpp");
	CHECK(report.Cases[0].AssertionsPassed == 2);
	for (const std::string &invalid :
		 {std::string(
			  "# mono test report "
			  "v3\nfailure-exit\t42\nsource\t1\t/src/"
			  "First.cpp\nmanifest-end\ncase\tpass\t2\t0\t10\t\tcheck\ntotal\t1\t0\t0\t2\t0\n"
		  ),
		  std::string(
			  "# mono test report "
			  "v3\nfailure-exit\t42\nsource\t1\t/src/First.cpp\nmanifest-end\ncase\tpass\t2\t0\t10\t/src/"
			  "First.cpp\tcheck\n"
		  ),
		  std::string(
			  "# mono test report "
			  "v3\nfailure-exit\t42\nsource\t1\t/src/First.cpp\nmanifest-end\ncase\tpass\t2\t0\t10\t/src/"
			  "First.cpp\tcheck\ntotal\t1\t0\t0\t3\t0\n"
		  ),
		  std::string(
			  "# mono test report "
			  "v3\nfailure-exit\t42\nsource\t2\t/src/First.cpp\nmanifest-end\ncase\tpass\t2\t0\t10\t/src/"
			  "First.cpp\tcheck\ncase\tpass\t2\t0\t10\t/src/"
			  "First.cpp\tcheck\ntotal\t2\t0\t0\t4\t0\n"
		  )}) {
		INFO(invalid);
		CHECK_FALSE(testrunner::ParseSuiteReport(invalid, report));
	}
}

TEST_CASE("v3 source manifests prove filtered zero and eligible case completeness", "[report][scenario]") {
	SuiteReport report;
	const std::string prefix = "# mono test report v3\nfailure-exit\t42\n";
	const std::string cases = "case\tpass\t2\t0\t10\t/src/First.cpp\tcheck\ntotal\t1\t0\t0\t2\t0\n";
	CHECK(
		testrunner::ParseSuiteReport(
			prefix + "source\t1\t/src/First.cpp\nsource\t0\t/src/Second.cpp\nmanifest-end\n" + cases, report
		)
	);
	CHECK(report.FailureExitCode == 42);
	CHECK(report.ExpectedCases.at("/src/Second.cpp") == 0);
	for (const auto &manifest :
		 {"source\t1\t/src/First.cpp\nsource\t1\t/src/Second.cpp\nmanifest-end\n",
		  "source\t1\t/src/First.cpp\nsource\t1\t/src/First.cpp\nmanifest-end\n",
		  "source\t1\t/src/Second.cpp\nmanifest-end\n",
		  "source\t1\t/src/First.cpp\n",
		  "manifest-end\nsource\t1\t/src/First.cpp\n"}) {
		INFO(manifest);
		CHECK_FALSE(testrunner::ParseSuiteReport(prefix + manifest + cases, report));
	}
}
