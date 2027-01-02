#include "Machine.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

TEST_SUITE_ID("engine.dashboard.machine")

using Catch::Approx;
using engine::dashboard::Machine;
using engine::dashboard::MachineLoad;

namespace {
	// A `/proc` of our own.
	struct Folder {
		Folder() : Root(std::filesystem::temp_directory_path() / "atomic-dashboard-machine") {
			std::filesystem::remove_all(Root);
			std::filesystem::create_directories(Root / "self" / "task" / "71");
		}
		~Folder() {
			std::error_code ignored;
			std::filesystem::remove_all(Root, ignored);
		}
		void Write(const std::string &name, const std::string &text) const {
			std::ofstream(Root / name) << text;
		}
		std::filesystem::path Root;
	};

	// Field 39 is the core, and fields 3 to 38 stand before it.
	std::string StatLine(const std::string &name, int core) {
		std::string line = "71 (" + name + ") S";
		for (int field = 4; field < 39; field++)
			line += " 0";
		return line + " " + std::to_string(core) + " 0 0\n";
	}
}

TEST_CASE("two readings of the counters give shares of the time between them", "[dashboard]") {
	const Folder proc;
	Machine machine(proc.Root.string());
	proc.Write(
		"stat",
		"cpu  100 0 0 100 0 0 0 0 0 0\ncpu0 50 0 0 50 0 0 0 0 0 0\ncpu1 50 0 0 50 0 0 0 0 0 0\nintr 5\n"
	);
	proc.Write("self/task/71/schedstat", "1000000000 0 10\n");
	proc.Write("self/task/71/stat", StatLine("a (strange) name", 1));
	const MachineLoad first = machine.Read(10.0);
	// One reading alone says nothing about time.
	CHECK(first.Whole < 0.0f);
	CHECK(first.ProcessCores < 0.0f);
	REQUIRE(first.Threads.size() == 1);
	CHECK(first.Threads[0].Name == "a (strange) name");
	CHECK(first.Threads[0].Core == 1);

	proc.Write(
		"stat", "cpu  200 0 50 250 0 0 0 0 0 0\ncpu0 150 0 0 50 0 0 0 0 0 0\ncpu1 50 0 0 150 0 0 0 0 0 0\n"
	);
	proc.Write("self/task/71/schedstat", "2000000000 500000000 30\n");
	const MachineLoad second = machine.Read(12.0);
	CHECK(second.Whole == Approx(0.5f));
	REQUIRE(second.Cores.size() == 2);
	CHECK(second.Cores[0] == Approx(1.0f));
	CHECK(second.Cores[1] == Approx(0.0f));
	CHECK(second.ProcessCores == Approx(0.5f));
	CHECK(second.Threads[0].Running == Approx(0.5f));
	CHECK(second.Threads[0].Waiting == Approx(0.25f));
	CHECK(second.Threads[0].WakesPerSecond == Approx(10.0f));
}

TEST_CASE("a system without these files gives an empty answer", "[dashboard]") {
	Machine machine("/no-such-folder-of-the-dashboard");
	(void)machine.Read(1.0);
	const MachineLoad load = machine.Read(2.0);
	CHECK(load.Cores.empty());
	CHECK(load.Threads.empty());
	CHECK(load.Whole < 0.0f);
	CHECK(load.ProcessCores < 0.0f);
}
