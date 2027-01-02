#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <installer/Shortcuts.hpp>

TEST_SUITE_ID("installer.shortcuts")

using namespace installer;

TEST_CASE("a desktop entry names the staged executable", "[installer]") {
	namespace fs = std::filesystem;
	const fs::path dir = fs::temp_directory_path() / "atomic-installer-shortcut-test";
	fs::remove_all(dir);
	fs::create_directories(dir / "client");
	const fs::path executable = dir / "client" / "client";
	{
		std::ofstream out(executable, std::ios::binary);
		out << "#!/bin/sh\n";
	}
	const std::string content = DesktopEntryContent("client", "Client", executable);
	CHECK(content.find("[Desktop Entry]") != std::string::npos);
	CHECK(content.find("Name=Atomic Client") != std::string::npos);
	CHECK(content.find("Exec=\"" + executable.string() + "\"") != std::string::npos);
	CHECK(content.find("X-Atomic-Component=client") != std::string::npos);
	CHECK(DesktopEntryContent("client", "Client", dir / "missing").empty());

	const fs::path applications = dir / "applications";
	std::string error;
	REQUIRE(InstallDesktopShortcut("client", "Client", executable, applications, error));
#if defined(_WIN32)
	CHECK(fs::file_size(applications / "Atomic Client.lnk") > 0);
#elif defined(__APPLE__)
	CHECK(fs::exists(applications / "Atomic Client.command"));
#else
	CHECK(fs::exists(applications / "atomic-client.desktop"));
#endif
	RemoveDesktopShortcut("client", applications);
	CHECK(fs::is_empty(applications));
	CHECK_FALSE(InstallDesktopShortcut("client", "Client", dir / "missing", applications, error));
	CHECK_FALSE(error.empty());
	fs::remove_all(dir);
}
