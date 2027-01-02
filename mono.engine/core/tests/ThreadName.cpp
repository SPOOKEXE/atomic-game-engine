// Whether the system took the name, read back the way `top` reads it.

#include <engine/core/ThreadName.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <fstream>
#include <string>
#include <thread>

TEST_SUITE_ID("engine.core.threadname")

#ifdef __linux__
namespace {
	std::string NameOfThreadCalled(const std::string &name) {
		std::string seen;
		std::thread([&] {
			engine::core::NameThread(name);
			std::ifstream file("/proc/thread-self/comm");
			std::getline(file, seen);
		}).join();
		return seen;
	}
}

TEST_CASE("a thread has the name it is given, cut to what the system keeps", "[threadname]") {
	CHECK(NameOfThreadCalled("worker 7") == "worker 7");
	CHECK(NameOfThreadCalled("a name that is too long") == "a name that is ");
}
#endif
