// The heap profiler, checked against allocations this file makes on purpose.
//
// **Every case is written to survive being run beside other suites in one
// process.** The tag tree is process-wide and never emptied, so a case that
// asserted on a total, or on a node index, would pass alone and fail in the
// binary. Each case opens tags nobody else uses and asserts on the *difference*
// its own allocations made.
//
// The one thing this cannot check is the case the header worries about most: a
// block allocated before the hooks were linked in. That is a link-order
// property of a whole program, and there is no way to produce one from inside a
// program that already has them.

#include <engine/core/Clock.hpp>
#include <engine/core/HeapProfile.hpp>
#include <engine/core/HeapThreadCounters.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

TEST_SUITE_ID("engine.core.heapprofile")

using engine::core::FoldedStacks;
using engine::core::HeapGrowth;
using engine::core::HeapNodeView;
using engine::core::HeapProfile;
using engine::core::HeapSample;
using engine::core::HeapTotals;

namespace {

	// Big enough that no small-string or small-vector optimisation can answer
	// it, so an allocation definitely happens.
	constexpr size_t BLOCK = 64 * 1024;

	// Finds a node by its full tag path, or returns zero.
	uint32_t FindPath(const std::string &path) {
		const uint32_t nodes = HeapProfile::NodeCount();
		for (uint32_t index = 1; index < nodes; index++) {
			if (HeapProfile::Path(index) == path) {
				return index;
			}
		}
		return 0;
	}

	// Live bytes charged to a tag path right now, or zero when it has never
	// been opened.
	int64_t LiveAt(const std::string &path) {
		const uint32_t node = FindPath(path);
		return node == 0 ? 0 : HeapProfile::Node(node).LiveBytes;
	}
}

TEST_CASE("an allocation is charged to the tag that was open", "[heap]") {
	if (!HeapProfile::IsCompiledIn()) {
		SUCCEED("allocator hooks are not compiled in");
		return;
	}

	const int64_t before = LiveAt("heaptest-charge");

	std::unique_ptr<char[]> block;
	{
		ENGINE_HEAP_SCOPE("heaptest-charge");
		block = std::make_unique<char[]>(BLOCK);
	}

	// At least the block: the scope also charged whatever `make_unique` needed
	// for itself, and pinning that down would be pinning down the standard
	// library rather than this profiler.
	REQUIRE(LiveAt("heaptest-charge") - before >= static_cast<int64_t>(BLOCK));

	block.reset();
	REQUIRE(LiveAt("heaptest-charge") == before);
}

TEST_CASE("a block is credited back to where it was allocated", "[heap]") {
	if (!HeapProfile::IsCompiledIn()) {
		SUCCEED("allocator hooks are not compiled in");
		return;
	}

	// **The property that makes the counters usable at all.** A pool allocated
	// by the loader and released by the scene it was handed to must not leave
	// the loader permanently in credit and the scene permanently in debt, which
	// is what attributing a free to the *freeing* scope would do.
	const int64_t maker = LiveAt("heaptest-maker");
	const int64_t taker = LiveAt("heaptest-taker");

	std::unique_ptr<char[]> block;
	{
		ENGINE_HEAP_SCOPE("heaptest-maker");
		block = std::make_unique<char[]>(BLOCK);
	}
	{
		ENGINE_HEAP_SCOPE("heaptest-taker");
		block.reset();
	}

	REQUIRE(LiveAt("heaptest-maker") == maker);
	REQUIRE(LiveAt("heaptest-taker") == taker);
}

TEST_CASE("nested tags make a path and a subtree", "[heap]") {
	if (!HeapProfile::IsCompiledIn()) {
		SUCCEED("allocator hooks are not compiled in");
		return;
	}

	std::unique_ptr<char[]> outer;
	std::unique_ptr<char[]> inner;
	{
		ENGINE_HEAP_SCOPE("heaptest-tree");
		outer = std::make_unique<char[]>(BLOCK);
		{
			ENGINE_HEAP_SCOPE("leaf");
			inner = std::make_unique<char[]>(BLOCK * 2);
		}
	}

	const uint32_t parent = FindPath("heaptest-tree");
	const uint32_t child = FindPath("heaptest-tree;leaf");
	REQUIRE(parent != 0);
	REQUIRE(child != 0);
	REQUIRE(HeapProfile::Node(child).Parent == parent);
	REQUIRE(HeapProfile::Node(child).Depth == HeapProfile::Node(parent).Depth + 1);

	// Exclusive on the parent, inclusive across the pair. Both are asserted
	// because the difference between them is the whole reason two functions
	// exist.
	const int64_t exclusive = HeapProfile::Node(parent).LiveBytes;
	const int64_t inclusive = HeapProfile::InclusiveBytes(parent);
	REQUIRE(inclusive >= exclusive + static_cast<int64_t>(BLOCK * 2));

	outer.reset();
	inner.reset();
}

TEST_CASE("tree rows are the heavy subtrees, each under its parent and the largest first", "[heap]") {
	if (!HeapProfile::IsCompiledIn()) {
		SUCCEED("allocator hooks are not compiled in");
		return;
	}

	constexpr int64_t FLOOR = 64 * 1024;
	std::vector<std::unique_ptr<char[]>> blocks;
	{
		ENGINE_HEAP_SCOPE("heaptest-rows");
		{
			ENGINE_HEAP_SCOPE("smaller");
			blocks.push_back(std::make_unique<char[]>(FLOOR * 2));
		}
		{
			ENGINE_HEAP_SCOPE("larger");
			blocks.push_back(std::make_unique<char[]>(FLOOR * 4));
			ENGINE_HEAP_SCOPE("light");
			blocks.push_back(std::make_unique<char[]>(FLOOR / 8));
		}
	}

	const uint32_t parent = FindPath("heaptest-rows");
	const uint32_t smaller = FindPath("heaptest-rows;smaller");
	const uint32_t larger = FindPath("heaptest-rows;larger");
	const uint32_t light = FindPath("heaptest-rows;larger;light");
	const auto placeOf = [](const std::vector<engine::core::HeapTreeRow> &rows, uint32_t node) {
		for (size_t at = 0; at < rows.size(); at++)
			if (rows[at].Node == node) return at;
		return rows.size();
	};

	const std::vector<engine::core::HeapTreeRow> heavy = HeapProfile::TreeRows(FLOOR);
	const size_t first = placeOf(heavy, parent);
	REQUIRE(first + 2 < heavy.size());
	CHECK(heavy[first].InclusiveBytes >= FLOOR * 6);
	CHECK(heavy[first + 1].Node == larger);
	CHECK(heavy[first + 2].Node == smaller);
	CHECK(placeOf(heavy, light) == heavy.size());
	for (const engine::core::HeapTreeRow &row : heavy)
		CHECK(row.InclusiveBytes >= FLOOR);

	const std::vector<engine::core::HeapTreeRow> all = HeapProfile::TreeRows(1);
	CHECK(placeOf(all, light) == placeOf(all, larger) + 1);
	CHECK(placeOf(all, smaller) == placeOf(all, light) + 1);
}

TEST_CASE("a scope past the depth budget still balances", "[heap]") {
	if (!HeapProfile::IsCompiledIn()) {
		SUCCEED("allocator hooks are not compiled in");
		return;
	}

	// **The failure this guards against is silent and permanent.** A push that
	// is refused and a pop that restores anyway would leave the thread pointing
	// at a node from a scope that has closed, and every allocation the thread
	// makes afterwards - for the rest of the run - lands on the wrong tag.
	const uint32_t before = HeapProfile::Current();

	std::vector<std::unique_ptr<HeapProfile::Scope>> scopes;
	for (uint32_t level = 0; level < HeapProfile::MAXIMUM_DEPTH + 8; level++) {
		scopes.push_back(std::make_unique<HeapProfile::Scope>("heaptest-deep"));
	}
	while (!scopes.empty()) {
		scopes.pop_back();
	}

	REQUIRE(HeapProfile::Current() == before);
}

TEST_CASE("folded live bytes carry the tag path", "[heap]") {
	if (!HeapProfile::IsCompiledIn()) {
		SUCCEED("allocator hooks are not compiled in");
		return;
	}

	std::unique_ptr<char[]> block;
	{
		ENGINE_HEAP_SCOPE("heaptest-folded");
		ENGINE_HEAP_SCOPE("under");
		block = std::make_unique<char[]>(BLOCK);
	}

	FoldedStacks totals;
	HeapProfile::FoldLive(totals);

	const auto entry = totals.find("heaptest-folded;under");
	REQUIRE(entry != totals.end());
	REQUIRE(entry->second >= static_cast<double>(BLOCK));

	// Untagged is a line rather than a silence, so the rows add up to the
	// process.
	REQUIRE(totals.count("untagged") == 1);

	const std::filesystem::path path = std::filesystem::temp_directory_path() / "atomic-heap-folded-test.txt";
	std::filesystem::remove(path);
	REQUIRE(HeapProfile::WriteFolded(path));

	std::ifstream file(path);
	const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
	REQUIRE(text.find("heaptest-folded;under") != std::string::npos);
	std::filesystem::remove(path);

	block.reset();
}

TEST_CASE("a leak has a slope and a fit and churn has neither", "[heap]") {
	if (!HeapProfile::IsCompiledIn()) {
		SUCCEED("allocator hooks are not compiled in");
		return;
	}

	// Two tags driven side by side over the same samples: one keeps every block
	// it takes, the other takes one and gives it back. The point of the case is
	// that a *total allocated* figure cannot tell them apart and a slope can.
	std::vector<std::unique_ptr<char[]>> kept;
	std::unique_ptr<char[]> recycled;

	// The leak holds one block per elapsed millisecond rather than one per
	// step, so its bytes stay a straight line in time however the scheduler
	// spaces the samples. Capped so a stalled machine cannot hold unbounded
	// memory; the cap is far past the forty-odd milliseconds the loop takes.
	constexpr size_t MAXIMUM_BLOCKS = 400;
	const uint64_t start = engine::core::Clock::Nanoseconds();
	HeapProfile::SetSamplingEnabled(true);
	for (int step = 0; step < 40; step++) {
		// The slope is per second, so the samples have to be spread over some.
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
		const size_t target = std::min<size_t>(
			MAXIMUM_BLOCKS, 1 + static_cast<size_t>((engine::core::Clock::Nanoseconds() - start) / 1'000'000)
		);
		while (kept.size() < target) {
			ENGINE_HEAP_SCOPE("heaptest-leak");
			kept.push_back(std::make_unique<char[]>(BLOCK));
		}
		{
			ENGINE_HEAP_SCOPE("heaptest-churn");
			recycled.reset();
			recycled = std::make_unique<char[]>(BLOCK);
		}
		HeapProfile::Sample();
	}

	const std::vector<HeapGrowth> growth = HeapProfile::Growth(0.0, BLOCK);
	HeapProfile::SetSamplingEnabled(false);

	const auto find = [&](const std::string &path) {
		return std::find_if(growth.begin(), growth.end(), [&](const HeapGrowth &entry) {
			return entry.Path == path;
		});
	};

	const auto leak = find("heaptest-leak");
	REQUIRE(leak != growth.end());
	REQUIRE(leak->BytesPerSecond > 0.0);
	REQUIRE(leak->LastBytes > leak->FirstBytes);

	// A straight line fits a straight line. Not 1.0: bytes move in whole
	// blocks while the clock does not.
	REQUIRE(leak->Fit > 0.9);

	const auto churn = find("heaptest-churn");
	if (churn != growth.end()) {
		REQUIRE(churn->BytesPerSecond < leak->BytesPerSecond);
	}

	// Steepest first, which is what makes the report readable as a list of
	// suspects.
	for (size_t index = 1; index < growth.size(); index++) {
		REQUIRE(growth[index - 1].BytesPerSecond >= growth[index].BytesPerSecond);
	}

	kept.clear();
	recycled.reset();
}

TEST_CASE("sampling records a history and turning it on clears it", "[heap]") {
	if (!HeapProfile::IsCompiledIn()) {
		SUCCEED("allocator hooks are not compiled in");
		return;
	}

	HeapProfile::SetSamplingEnabled(true);
	for (int step = 0; step < 5; step++) {
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
		HeapProfile::Sample();
	}

	const std::vector<HeapSample> history = HeapProfile::History();
	REQUIRE(history.size() == 5);
	const auto snapshots = HeapProfile::HistorySnapshots();
	REQUIRE(snapshots.size() == history.size());
	CHECK(snapshots.back().Sample.Seconds == history.back().Seconds);
	CHECK(snapshots.back().InclusiveBytes.size() <= HeapProfile::MAXIMUM_TRACKED_NODES);
	REQUIRE(HeapProfile::HistorySeconds() > 0.0);
	for (size_t index = 1; index < history.size(); index++) {
		REQUIRE(history[index].Seconds >= history[index - 1].Seconds);
	}

	// **A window with a gap of arbitrary length in the middle is the shape of a
	// false leak**, so a fresh capture starts empty rather than continuing the
	// last one.
	HeapProfile::SetSamplingEnabled(false);
	HeapProfile::SetSamplingEnabled(true);
	REQUIRE(HeapProfile::History().empty());
	HeapProfile::ResetHistory();
	CHECK(HeapProfile::HistorySnapshots(5.0).empty());
	HeapProfile::SetSamplingEnabled(false);
}

TEST_CASE("nothing is sampled while sampling is off", "[heap]") {
	HeapProfile::SetSamplingEnabled(false);
	HeapProfile::ResetHistory();

	HeapProfile::Sample();
	HeapProfile::Sample();

	REQUIRE(HeapProfile::History().empty());
	REQUIRE(HeapProfile::Growth().empty());
}

TEST_CASE("the totals account for what the tree holds", "[heap]") {
	if (!HeapProfile::IsCompiledIn()) {
		SUCCEED("allocator hooks are not compiled in");
		return;
	}

	const HeapTotals totals = HeapProfile::Totals();
	REQUIRE(totals.LiveBytes > 0);
	REQUIRE(totals.LiveBlocks > 0);
	REQUIRE(totals.PeakBytes >= totals.LiveBytes);
	REQUIRE(totals.TotalBytes >= static_cast<uint64_t>(totals.LiveBytes));
	REQUIRE(totals.Nodes >= 1);

	// **Zero, or the profiler is measuring a heap it does not own.** Any other
	// figure means a block reached this `operator delete` without having come
	// from this `operator new`, and every byte figure above is then a partial
	// count of an unknown fraction.
	REQUIRE(totals.ForeignFrees == 0);

	// The header cost is reported rather than hidden, because a `dev` footprint
	// compared against a `release` one is wrong by exactly this much.
	REQUIRE(totals.OverheadBytes == totals.LiveBlocks * static_cast<int64_t>(HeapProfile::BlockOverhead()));
	REQUIRE(HeapProfile::BlockOverhead() > 0);
}

TEST_CASE("a report names the totals and the heaviest tags", "[heap]") {
	std::unique_ptr<char[]> block;
	{
		ENGINE_HEAP_SCOPE("heaptest-report");
		block = std::make_unique<char[]>(BLOCK * 4);
	}

	const std::filesystem::path path = std::filesystem::temp_directory_path() / "atomic-heap-report-test.txt";
	std::filesystem::remove(path);
	REQUIRE(HeapProfile::WriteReport(path));

	std::ifstream file(path);
	const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
	REQUIRE(text.find("heap profile") != std::string::npos);

	if (HeapProfile::IsCompiledIn()) {
		REQUIRE(text.find("heaptest-report") != std::string::npos);
		REQUIRE(text.find("untagged") != std::string::npos);
	} else {
		// A report that quietly omits everything reads as a program with no
		// heap. It says why instead.
		REQUIRE(text.find("not compiled in") != std::string::npos);
	}

	std::filesystem::remove(path);
	block.reset();
}

TEST_CASE("out of range nodes answer rather than read past the pool", "[heap]") {
	const HeapNodeView view = HeapProfile::Node(HeapProfile::MAXIMUM_NODES + 1);
	REQUIRE(view.Name.empty());
	REQUIRE(view.LiveBytes == 0);
	REQUIRE(HeapProfile::InclusiveBytes(HeapProfile::MAXIMUM_NODES + 1) == 0);
	REQUIRE(HeapProfile::Path(HeapProfile::MAXIMUM_NODES + 1).empty());

	// The root has no name of its own, so its path is empty rather than a
	// leading separator on every other path.
	REQUIRE(HeapProfile::Path(HeapProfile::ROOT).empty());
}

TEST_CASE("root tag preparation preserves the caller scope and is idempotent", "[heap]") {
	const std::array<std::string_view, 2> path = {"heaptest-prepared-root", "callback"};
	ENGINE_HEAP_SCOPE("heaptest-preparation-caller");
	const uint32_t caller = HeapProfile::Current();
	const auto before = HeapProfile::Totals();
	const bool prepared = HeapProfile::PrepareRootPath(path);
	const uint32_t currentAfterPreparation = HeapProfile::Current();
	const uint32_t preparedCount = HeapProfile::NodeCount();
	const bool repeated = HeapProfile::PrepareRootPath(path);
	const auto after = HeapProfile::Totals();
	REQUIRE(prepared);
	REQUIRE(repeated);
	CHECK(currentAfterPreparation == caller);
	CHECK(after.Nodes == preparedCount);
	CHECK(after.TotalBytes == before.TotalBytes);
	CHECK(after.TotalBlocks == before.TotalBlocks);

	std::array<std::string_view, HeapProfile::MAXIMUM_DEPTH + 1> tooDeep;
	tooDeep.fill("depth");
	const std::array<std::string_view, 1> emptyName = {""};
	const std::string longComponent(129, 'x');
	const std::array<std::string_view, 1> tooLong = {longComponent};
	CHECK(HeapProfile::PrepareRootPath(tooLong) == !HeapProfile::IsCompiledIn());
	CHECK(HeapProfile::PrepareRootPath(tooDeep) == !HeapProfile::IsCompiledIn());
	CHECK(HeapProfile::PrepareRootPath(emptyName) == !HeapProfile::IsCompiledIn());
	CHECK(HeapProfile::Current() == caller);
	if (HeapProfile::IsCompiledIn()) {
		CHECK(FindPath("heaptest-prepared-root;callback") != 0);
		CHECK(FindPath("heaptest-preparation-caller;heaptest-prepared-root") == 0);
	}
}

TEST_CASE("existing tags scopes retain ancestors and restore nested registration policy", "[heap]") {
	const std::array<std::string_view, 1> path = {"heaptest-existing-parent"};
	REQUIRE(HeapProfile::PrepareRootPath(path));
	const uint32_t original = HeapProfile::Current();
	const auto before = HeapProfile::Totals();
	{
		HeapProfile::ExistingTagsScope existing;
		ENGINE_HEAP_SCOPE("heaptest-existing-parent");
		const uint32_t parent = HeapProfile::Current();
		{
			HeapProfile::ExistingTagsScope nested;
			ENGINE_HEAP_SCOPE("heaptest-missing-inner");
			CHECK(HeapProfile::Current() == parent);
		}
		{
			ENGINE_HEAP_SCOPE("heaptest-missing-after-inner");
			CHECK(HeapProfile::Current() == parent);
		}
	}
	CHECK(HeapProfile::Current() == original);
	const auto after = HeapProfile::Totals();
	CHECK(after.Nodes == before.Nodes);
	CHECK(after.DroppedScopes == before.DroppedScopes + (HeapProfile::IsCompiledIn() ? 2 : 0));
	{
		ENGINE_HEAP_SCOPE("heaptest-registration-restored");
		CHECK((HeapProfile::Current() != original || !HeapProfile::IsCompiledIn()));
	}
	CHECK(HeapProfile::Current() == original);
}

TEST_CASE("existing tags policy stays on its thread while prepared worker paths retain hierarchy", "[heap]") {
	const std::array<std::string_view, 2> path = {"heaptest-worker-prepared", "render"};
	REQUIRE(HeapProfile::PrepareRootPath(path));
	uint32_t workerParent = 0;
	uint32_t workerChild = 0;
	uint32_t workerNew = 0;
	uint32_t workerRestored = 0;
	{
		HeapProfile::ExistingTagsScope callerGuard;
		std::thread worker([&] {
			{
				HeapProfile::ExistingTagsScope workerGuard;
				ENGINE_HEAP_SCOPE("heaptest-worker-prepared");
				workerParent = HeapProfile::Current();
				ENGINE_HEAP_SCOPE("render");
				workerChild = HeapProfile::Current();
			}
			workerRestored = HeapProfile::Current();
			ENGINE_HEAP_SCOPE("heaptest-worker-registration-independent");
			workerNew = HeapProfile::Current();
		});
		worker.join();
	}
	CHECK(workerRestored == HeapProfile::ROOT);
	if (HeapProfile::IsCompiledIn()) {
		CHECK(HeapProfile::Path(workerParent) == "heaptest-worker-prepared");
		CHECK(HeapProfile::Path(workerChild) == "heaptest-worker-prepared;render");
		CHECK(HeapProfile::Path(workerNew) == "heaptest-worker-registration-independent");
	} else {
		CHECK(workerParent == HeapProfile::ROOT);
		CHECK(workerChild == HeapProfile::ROOT);
		CHECK(workerNew == HeapProfile::ROOT);
	}
}

TEST_CASE("a thread goes on under another's tag and returns to its own", "[heap]") {
	uint32_t work = HeapProfile::ROOT;
	{
		ENGINE_HEAP_SCOPE("heaptest-adopted");
		work = HeapProfile::Current();
	}
	uint32_t before = HeapProfile::ROOT, inside = HeapProfile::ROOT, below = HeapProfile::ROOT,
			 after = HeapProfile::ROOT, unknown = HeapProfile::ROOT;
	std::thread helper([&] {
		ENGINE_HEAP_SCOPE("heaptest-helper");
		before = HeapProfile::Current();
		{
			const HeapProfile::AdoptedScope adopted(work);
			inside = HeapProfile::Current();
			ENGINE_HEAP_SCOPE("heaptest-part");
			below = HeapProfile::Current();
		}
		after = HeapProfile::Current();
		// An index nobody handed out changes nothing.
		const HeapProfile::AdoptedScope nobody(HeapProfile::MAXIMUM_NODES + 1);
		unknown = HeapProfile::Current();
	});
	helper.join();
	CHECK(inside == work);
	CHECK(after == before);
	CHECK(unknown == before);
	if (!HeapProfile::IsCompiledIn()) return;
	CHECK(HeapProfile::Path(before) == "heaptest-helper");
	CHECK(HeapProfile::Path(below) == "heaptest-adopted;heaptest-part");

	// One name under two parents is one text.
	uint32_t other = HeapProfile::ROOT;
	{
		ENGINE_HEAP_SCOPE("heaptest-elsewhere");
		ENGINE_HEAP_SCOPE("heaptest-part");
		other = HeapProfile::Current();
	}
	CHECK(other != below);
	CHECK(HeapProfile::Node(other).Name.data() == HeapProfile::Node(below).Name.data());
}

TEST_CASE("a thread counts its own allocations", "[heap]") {
	const auto before = engine::core::ReadHeapThreadCounters();
	// Absent rather than zero where the profiler is compiled out.
	REQUIRE(before.has_value() == HeapProfile::IsCompiledIn());
	if (!before) return;

	auto block = std::make_unique<std::array<char, 5000>>();
	const auto held = engine::core::ReadHeapThreadCounters();
	std::thread other([] {
		std::vector<char> elsewhere(100000);
		elsewhere[0] = 1;
	});
	other.join();
	block.reset();
	const auto after = engine::core::ReadHeapThreadCounters();

	CHECK(held->Allocations == before->Allocations + 1);
	CHECK(held->AllocatedBytes >= before->AllocatedBytes + 5000);
	CHECK(after->ReleasedBytes >= held->ReleasedBytes + 5000);
	// Starting the thread allocates here; its own block does not count here.
	CHECK(after->AllocatedBytes < held->AllocatedBytes + 100000);
}
