#include "ThreadAffinity.hpp"

#include <engine/core/Paths.hpp>
#include <engine/parallel/Process.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <thread>
#include <utility>
#include <vector>

#if !defined(_WIN32)
#include <signal.h>
#endif

TEST_SUITE_ID("engine.parallel.process")

using engine::parallel::ExitReason;
using engine::parallel::Process;
using engine::parallel::ProcessStatus;
using engine::parallel::WorkersPerHost;

namespace process_test {
	// This test binary, used as its own child.
	//
	// Spawning a system tool would make these cases depend on what is installed
	// and where - `/bin/true` is not a path on Windows and not guaranteed on a
	// container. The one executable certain to exist is the one running.
	std::filesystem::path Self() {
		// Paths::Base() is already the directory this binary sits in.
		return engine::core::Paths::Base() / engine::core::Paths::Program("test_parallel");
	}

	// Whether no process with this id exists any more: stopped and reaped, so
	// not even a zombie answers. Always true where there is no cheap way to ask.
	bool Gone(uint64_t id) {
#if defined(_WIN32)
		(void)id;
		return true;
#else
		return ::kill(static_cast<pid_t>(id), 0) == -1 && errno == ESRCH;
#endif
	}

	// Arguments that make this binary exit quickly and cleanly. Listing tests
	// touches no state and returns zero.
	std::vector<std::string> QuickExit() {
		return {"--list-tests"};
	}

	// Arguments that make it exit non-zero: a filter matching nothing is an
	// error to Catch2.
	std::vector<std::string> Failure() {
		return {"[no-such-tag-anywhere]"};
	}

	// Waits for a child to stop, up to a deadline, so a slow machine does not
	// fail a case that a fast one passes.
	ProcessStatus Settle(Process &child, std::chrono::milliseconds limit = std::chrono::seconds(10)) {
		const auto deadline = std::chrono::steady_clock::now() + limit;
		ProcessStatus status = child.Poll();

		while (status.Alive() && std::chrono::steady_clock::now() < deadline) {
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
			status = child.Poll();
		}
		return status;
	}

	struct TemporaryDirectory {
		std::filesystem::path Path =
			std::filesystem::temp_directory_path() /
			("mono process cwd with spaces " +
			 std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));

		TemporaryDirectory() {
			std::filesystem::create_directories(Path);
		}

		~TemporaryDirectory() {
			std::error_code ignored;
			std::filesystem::remove_all(Path, ignored);
		}
	};
}

using namespace process_test;

TEST_CASE("process cwd child marker", "[.process-cwd-child]") {
	// Suite filters also select hidden cases. Only the prepared child directory may receive a marker.
	if (!std::filesystem::exists("process-cwd-request")) {
		return;
	}
	std::ofstream marker("process-cwd-marker");
	REQUIRE(marker.good());
	marker << std::filesystem::current_path().string();
	REQUIRE(marker.good());
}

TEST_CASE(
	"a child's exit reads as clean or faulted, and a handle that started nothing owns nothing", "[process]"
) {
	{
		Process child;
		REQUIRE_FALSE(child.Started());
		REQUIRE(child.Id() == 0);
		REQUIRE(child.Poll().Reason == ExitReason::Gone);
		REQUIRE_FALSE(child.RequestStop());
		REQUIRE_FALSE(child.Kill());
	}

	{
		Process child;
		REQUIRE_FALSE(child.Start("/definitely/not/a/program/anywhere"));
		REQUIRE_FALSE(child.Started());
	}

	{
		Process child;
		REQUIRE(child.Start(Self(), QuickExit()));
		REQUIRE(child.Started());
		REQUIRE(child.Id() != 0);

		const ProcessStatus status = Settle(child);
		REQUIRE(status.Reason == ExitReason::Exited);
		REQUIRE(status.Code == 0);
		REQUIRE_FALSE(status.Faulted());
	}

	{
		// A supervisor treats these differently: a host that returned zero was told
		// to stop; one that returned anything else did not mean to.
		Process child;
		REQUIRE(child.Start(Self(), Failure()));

		const ProcessStatus status = Settle(child);
		REQUIRE(status.Reason == ExitReason::Exited);
		REQUIRE(status.Code != 0);
		REQUIRE(status.Faulted());
	}
}

TEST_CASE(
	"a child starts in its requested directory, or fails on a missing one, without moving the parent",
	"[process]"
) {
	{
		TemporaryDirectory directory;
		const std::filesystem::path parentDirectory = std::filesystem::current_path();
		Process child;
		{
			std::ofstream request(directory.Path / "process-cwd-request");
			REQUIRE(request.good());
		}

		REQUIRE(child.Start(Self(), {"[.process-cwd-child]"}, directory.Path));
		REQUIRE(std::filesystem::current_path() == parentDirectory);

		const ProcessStatus status = Settle(child);
		REQUIRE(status.Reason == ExitReason::Exited);
		REQUIRE(status.Code == 0);
		REQUIRE(std::filesystem::current_path() == parentDirectory);

		std::ifstream marker(directory.Path / "process-cwd-marker");
		REQUIRE(marker.good());
		std::string childDirectory;
		std::getline(marker, childDirectory);
		REQUIRE(std::filesystem::equivalent(std::filesystem::path(childDirectory), directory.Path));
	}

	{
		TemporaryDirectory directory;
		const std::filesystem::path parentDirectory = std::filesystem::current_path();
		Process child;
		const std::filesystem::path missingDirectory = directory.Path / "missing";

		REQUIRE_FALSE(child.Start(Self(), QuickExit(), missingDirectory));
		REQUIRE_FALSE(child.Started());
		REQUIRE(std::filesystem::current_path() == parentDirectory);
	}
}

TEST_CASE("a handle will not start a second child over the first", "[process]") {
	// The first would be orphaned: still running, still holding its worlds, and
	// nothing left that knows to stop it.
	Process child;
	REQUIRE(child.Start(Self(), QuickExit()));
	REQUIRE_FALSE(child.Start(Self(), QuickExit()));

	child.Wait();
}

TEST_CASE("killing a child reads as a signal death", "[process]") {
	// Which is what a hard fault looks like from outside: an abort from the
	// affinity check, a segfault, or the out-of-memory killer.
	Process child;

	// A run of the whole suite takes long enough to be killed mid-flight.
	REQUIRE(child.Start(Self(), {}));
	REQUIRE(child.Kill());

	const ProcessStatus status = child.Wait();
	REQUIRE(status.Reason == ExitReason::Signalled);
	REQUIRE(status.Signal != 0);
	REQUIRE(status.Faulted());
}

TEST_CASE("polling reaps and waiting twice returns the same answer", "[process]") {
	{
		// A supervisor polls every barrier. Without reaping, every host it ever
		// started would stay in the process table forever.
		for (int index = 0; index < 8; index++) {
			Process child;
			REQUIRE(child.Start(Self(), QuickExit()));

			const ProcessStatus status = Settle(child);
			REQUIRE(status.Reason == ExitReason::Exited);

			// Once reaped, the handle owns nothing and says so.
			REQUIRE_FALSE(child.Started());
			REQUIRE(child.Poll().Reason == ExitReason::Exited);
		}
	}

	{
		Process child;
		REQUIRE(child.Start(Self(), QuickExit()));

		const ProcessStatus first = child.Wait();
		const ProcessStatus second = child.Wait();

		REQUIRE(first.Reason == second.Reason);
		REQUIRE(first.Code == second.Code);
	}
}

TEST_CASE(
	"a move carries the child, and a replaced or destroyed handle stops and reaps its own", "[process]"
) {
	{
		Process source;
		REQUIRE(source.Start(Self(), QuickExit()));
		const uint64_t id = source.Id();

		Process destination(std::move(source));

		REQUIRE(destination.Id() == id);
		REQUIRE_FALSE(source.Started());

		// And the moved-from handle reaps nothing, so the child is not killed twice.
		REQUIRE(destination.Wait().Reason == ExitReason::Exited);
	}

	{
		Process first;
		REQUIRE(first.Start(Self(), {})); // long-running
		const uint64_t doomed = first.Id();

		Process second;
		REQUIRE(second.Start(Self(), QuickExit()));

		first = std::move(second);

		// The long-running child was stopped and reaped rather than orphaned.
		REQUIRE(first.Id() != doomed);
		CHECK(Gone(doomed));
		first.Wait();
	}

	{
		uint64_t id = 0;
		{
			Process child;
			REQUIRE(child.Start(Self(), {})); // long-running
			id = child.Id();
			REQUIRE(id != 0);
		}

		// The destructor killed and reaped it, so the id no longer names a process.
		CHECK(Gone(id));
	}
}

TEST_CASE("asking a child to stop is not the same as killing it", "[process]") {
	Process child;
	REQUIRE(child.Start(Self(), {}));

	REQUIRE(child.RequestStop());
	const ProcessStatus status = Settle(child);

	// Either it handled the request and exited, or it took the default action
	// for the signal. Both are "stopped"; what matters is that it stopped.
	REQUIRE_FALSE(status.Alive());
}

// --- following a parent -----------------------------------------------------

namespace process_test {
	volatile std::sig_atomic_t Terminated = 0;

	extern "C" void OnTerminate(int) {
		Terminated = 1;
	}

	bool Exists(const std::filesystem::path &path) {
		std::error_code ignored;
		return std::filesystem::exists(path, ignored);
	}

	void Touch(const std::filesystem::path &path, const std::string &text = {}) {
		std::ofstream(path) << text;
	}
}

TEST_CASE("parent watch middle", "[.parent-watch-middle]") {
	// Suite filters also select hidden cases; only the prepared directory acts.
	if (!Exists("parent-watch-request")) return;
	Touch("parent-watch-middle-pid", std::to_string(engine::parallel::CurrentProcessId()));
	Process child;
	REQUIRE(child.Start(Self(), {"[.parent-watch-child]"}));
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
	while (!Exists("parent-watch-child-ready") && std::chrono::steady_clock::now() < deadline)
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	// A crash: no destructor runs, so the handle never stops its child.
	std::_Exit(0);
}

TEST_CASE("parent watch child", "[.parent-watch-child]") {
	if (!Exists("parent-watch-middle-pid")) return;
	std::ifstream read("parent-watch-middle-pid");
	uint64_t parent = 0;
	read >> parent;
	std::signal(SIGTERM, OnTerminate);
	REQUIRE(engine::parallel::WatchParent(parent));
	REQUIRE_FALSE(engine::parallel::ParentGone());
	Touch("parent-watch-child-ready");
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
	while (std::chrono::steady_clock::now() < deadline) {
		if (Terminated != 0 || engine::parallel::ParentGone()) {
			Touch("parent-watch-child-noticed");
			return;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
}

TEST_CASE("a child told to follow its parent notices the parent crash", "[process]") {
	// Three generations: this test, a middle process that crashes, and the
	// grandchild it started. Nothing reaps the grandchild, so only its own
	// watch can tell it to stop.
	TemporaryDirectory directory;
	Touch(directory.Path / "parent-watch-request");
	Process middle;
	REQUIRE(middle.Start(Self(), {"[.parent-watch-middle]"}, directory.Path));
	REQUIRE_FALSE(Settle(middle, std::chrono::seconds(15)).Alive());
	REQUIRE(Exists(directory.Path / "parent-watch-child-ready"));

	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
	while (!Exists(directory.Path / "parent-watch-child-noticed") &&
		   std::chrono::steady_clock::now() < deadline)
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	CHECK(Exists(directory.Path / "parent-watch-child-noticed"));
	// Let the grandchild finish before its directory goes.
	std::this_thread::sleep_for(std::chrono::milliseconds(50));
}

TEST_CASE(
	"a process knows its id, has no parent gone unless it watches one, and reports a peak resident size",
	"[process]"
) {
	{
		CHECK(engine::parallel::CurrentProcessId() != 0);
		CHECK_FALSE(engine::parallel::ParentGone());
	}

	{ CHECK(engine::parallel::PeakResidentBytes() > 1024u * 1024u); }
}

TEST_CASE("resident memory is told apart from the files and shared pages in it", "[process]") {
	const engine::parallel::ResidentKinds kinds = engine::parallel::ReadResidentKinds();
#if defined(__linux__)
	CHECK(kinds.FileBytes > 0);
#endif
	CHECK(kinds.FileBytes + kinds.SharedBytes <= engine::parallel::PeakResidentBytes());
}

#if defined(__GLIBC__)
// Blocks too small for pages of their own, with one kept in every so many, so that the allocator
// can neither give them back by itself nor give all of them back when it is asked.
TEST_CASE("memory that was freed goes back to the system when asked", "[process]") {
	constexpr size_t COUNT = 16'384, BYTES = 4000;
	std::vector<std::vector<char>> blocks(COUNT);
	for (std::vector<char> &block : blocks)
		block.assign(BYTES, 1);
	for (size_t index = 0; index < COUNT; ++index)
		if (index % 64 != 0) std::vector<char>().swap(blocks[index]);
	const uint64_t before = engine::parallel::ResidentBytes();
	engine::parallel::ReturnFreeMemory();
	CHECK(engine::parallel::ResidentBytes() + 32u * 1024u * 1024u < before);
	CHECK(blocks[64] == std::vector<char>(BYTES, 1));
}
#endif

// --- pool sizing ----------------------------------------------------------

TEST_CASE("workers are divided between hosts rather than duplicated", "[process]") {
	// A host count of zero is one host. With more hosts than cores each gets no
	// workers, which is correct rather than degenerate: every host then runs its
	// batches on its own calling thread, as Jobs::For does with no pool.
	REQUIRE(WorkersPerHost(0) == WorkersPerHost(1));
	REQUIRE(WorkersPerHost(1024) == 0);

	// Every host calling Jobs::Start(0) is the bug this exists to prevent:
	// eight hosts on a twenty-four core machine would run a hundred and ninety
	// threads over twenty-four cores.
	const unsigned cores = static_cast<unsigned>(engine::parallel::platform::AvailableProcessors().size());
	if (cores <= 1) {
		SUCCEED("a single-core machine has nothing to divide");
		return;
	}

	const unsigned alone = WorkersPerHost(1);
	REQUIRE(alone == cores - 1);

	// More hosts, fewer workers each - and never more in total than the machine
	// has, which is the whole property.
	unsigned previous = alone;
	for (unsigned hosts = 2; hosts <= 16; hosts++) {
		const unsigned each = WorkersPerHost(hosts);
		REQUIRE(each <= previous);

		// Each host's calling thread also works, so its true share is
		// `each + 1`.
		REQUIRE((each + 1) * hosts <= cores + hosts);
		previous = each;
	}
}
