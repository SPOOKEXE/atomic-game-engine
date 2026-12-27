#include <engine/assets/Packaged.hpp>
#include <engine/core/Paths.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

TEST_SUITE_ID("engine.assets.packaged")
TEST_DEPENDS("engine.assets.delivery-profile")

using namespace engine;
using assets::DeliveryProfile;

namespace {
	struct Folder {
		std::filesystem::path Root = core::Paths::Base() / "assets-packaged-test";

		Folder() {
			std::error_code ignored;
			std::filesystem::remove_all(Root, ignored);
			std::filesystem::create_directories(Root);
		}
		~Folder() {
			std::error_code ignored;
			std::filesystem::remove_all(Root, ignored);
		}

		void Write(std::string_view name, std::string_view text) const {
			const auto path = Root / std::string(name);
			std::filesystem::create_directories(path.parent_path());
			std::ofstream(path, std::ios::binary) << text;
		}

		std::string Read(std::string_view name, DeliveryProfile profile = DeliveryProfile::Base) const {
			const auto bytes = assets::ReadPackaged(Root, name, profile);
			if (!bytes) return "nothing";
			std::string text(bytes->size(), '\0');
			if (!bytes->empty()) std::memcpy(text.data(), bytes->data(), bytes->size());
			return text;
		}
	};
}

TEST_CASE("a packaged name reads its own file, or the copy for the machine", "[assets][packaged]") {
	const Folder folder;
	folder.Write("demoassets/ice/pillar.amesh", "plain");
	folder.Write("demoassets/ice/pillar.amesh.auto-lod-1-1056964608", "level");
	folder.Write("@desktop/demoassets/ice/pillar.amesh", "desktop");
	folder.Write("demoassets/ice/Big Door.amesh", "door");
	folder.Write("demoassets/ice/empty.wav", "");

	CHECK(folder.Read("demoassets/ice/pillar.amesh") == "plain");
	CHECK(folder.Read("demoassets/ice/pillar.amesh", DeliveryProfile::Desktop) == "desktop");
	CHECK(folder.Read("demoassets/ice/pillar.amesh", DeliveryProfile::Mobile) == "plain");
	CHECK(folder.Read("@desktop/demoassets/ice/pillar.amesh") == "desktop");
	CHECK(folder.Read("demoassets/ice/pillar.amesh.auto-lod-1-1056964608") == "level");
	CHECK(folder.Read("demoassets/ice/Big Door.amesh") == "door");
	CHECK(folder.Read("demoassets/ice/empty.wav").empty());

	CHECK(folder.Read("demoassets/ice/absent.amesh") == "nothing");
	CHECK(folder.Read("demoassets/ice") == "nothing");
	CHECK_FALSE(assets::ReadPackaged({}, "demoassets/ice/pillar.amesh"));
}

TEST_CASE("a packaged name cannot leave the folder", "[assets][packaged][security]") {
	const Folder folder;
	folder.Write("secret.txt", "secret");
	folder.Write("demoassets/.hidden", "secret");
	folder.Write("demoassets/ice/pillar.amesh", "plain");

	const std::string absolute = "demoassets/" + (folder.Root / "secret.txt").generic_string();
	for (const std::string_view name :
		 {std::string_view("secret.txt"),
		  std::string_view("demoassets/../secret.txt"),
		  std::string_view("demoassets/ice/../../secret.txt"),
		  std::string_view("demoassets/ice/./pillar.amesh"),
		  std::string_view("demoassets/.hidden"),
		  std::string_view("demoassets//ice/pillar.amesh"),
		  std::string_view("demoassets/ice/pillar.amesh/"),
		  std::string_view("demoassets/ice\\pillar.amesh"),
		  std::string_view("demoassets/C:/secret.txt"),
		  std::string_view("demoassets/ice/pillar.amesh\0x", 29),
		  std::string_view("demoassets/ice/pill\xffr.amesh"),
		  std::string_view("demoassets/"),
		  std::string_view("@desktop/../demoassets/ice/pillar.amesh"),
		  std::string_view("/demoassets/ice/pillar.amesh"),
		  std::string_view(absolute)}) {
		INFO(name);
		CHECK(folder.Read(name) == "nothing");
		CHECK(folder.Read(name, DeliveryProfile::Desktop) == "nothing");
	}
}

TEST_CASE("a program-local assets folder wins over the one beside it", "[assets][packaged]") {
	const std::filesystem::path local = core::Paths::Base() / "assets";
	const std::filesystem::path probe = local / "demoassets" / "probe.amesh";
	std::error_code ignored;
	const bool hadAssets = std::filesystem::is_directory(local, ignored);
	std::filesystem::create_directories(probe.parent_path(), ignored);
	{
		std::ofstream(probe, std::ios::binary) << "probe";
	}
	// Only meaningful when the assets directory itself has no demoassets;
	// that candidate outranks the program-local one by design.
	if (!std::filesystem::is_directory(core::Paths::Assets() / "demoassets", ignored)) {
		CHECK(assets::PackagedRoot() == local);
	}
	std::filesystem::remove_all(local / "demoassets", ignored);
	if (!hadAssets) std::filesystem::remove(local, ignored);
}

TEST_CASE("the whole prefix is reserved, files or not", "[assets][packaged]") {
	CHECK(assets::IsPackagedName("demoassets/ice/pillar.amesh"));
	CHECK(assets::IsPackagedName("demoassets/../pillar.amesh"));
	CHECK(assets::IsPackagedName("@mobile/demoassets/ice/pillar.amesh"));
	CHECK_FALSE(assets::IsPackagedName("models/demoassets/pillar.amesh"));
	CHECK_FALSE(assets::IsPackagedName("demoassets"));
	CHECK_FALSE(assets::IsPackagedName("demoassets-mine/pillar.amesh"));
	CHECK_FALSE(assets::IsPackagedName(""));
}
