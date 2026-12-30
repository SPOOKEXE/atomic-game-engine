#include <engine/assets/Bundle.hpp>
#include <engine/assets/Packaged.hpp>
#include <engine/core/Paths.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <miniz.h>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.assets.bundle")
TEST_DEPENDS("engine.assets.packaged")

using namespace engine;
namespace fs = std::filesystem;

namespace {
	using Files = std::initializer_list<std::pair<const char *, std::string>>;

	std::vector<std::byte> Zip(Files files) {
		mz_zip_archive zip{};
		REQUIRE(mz_zip_writer_init_heap(&zip, 0, 0));
		for (const auto &[name, text] : files)
			REQUIRE(mz_zip_writer_add_mem(&zip, name, text.data(), text.size(), MZ_DEFAULT_COMPRESSION));
		void *data = nullptr;
		size_t size = 0;
		REQUIRE(mz_zip_writer_finalize_heap_archive(&zip, &data, &size));
		std::vector<std::byte> bytes(size);
		std::memcpy(bytes.data(), data, size);
		mz_free(data);
		mz_zip_writer_end(&zip);
		return bytes;
	}

	std::string Text(const fs::path &path) {
		std::ifstream file(path, std::ios::binary);
		return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
	}

	// A folder of its own, and the assets folder as it was once the case ends.
	struct Place {
		fs::path Root = core::Paths::Base() / "assets-bundle-test";

		Place() {
			std::error_code ignored;
			fs::remove_all(Root, ignored);
		}
		~Place() {
			core::Paths::SetAssetsOverride({});
			std::error_code ignored;
			fs::remove_all(Root, ignored);
		}
	};
}

TEST_CASE("a bundle becomes the assets folder and mends itself", "[assets][bundle]") {
	const Place place;
	const std::string font(100'000, 'f');
	const auto files =
		Zip({{"fonts/Inter.ttf", font}, {"examples/Space Demo/empty.luau", ""}, {"icon.png", "i"}});

	const fs::path folder = assets::OpenBundle({.Files = files}, place.Root);
	REQUIRE(folder.parent_path() == place.Root);
	CHECK(core::Paths::Assets() == folder);
	CHECK(Text(core::Paths::Fonts() / "Inter.ttf") == font);
	CHECK(fs::is_regular_file(folder / "examples/Space Demo/empty.luau"));

	// What is whole stays as it is. What is gone or cut short is written again.
	const auto untouched = fs::last_write_time(folder / "icon.png");
	fs::remove_all(folder / "examples");
	fs::resize_file(folder / "fonts/Inter.ttf", 10);
	CHECK(assets::OpenBundle({.Files = files}, place.Root) == folder);
	CHECK(Text(folder / "fonts/Inter.ttf") == font);
	CHECK(fs::is_regular_file(folder / "examples/Space Demo/empty.luau"));
	CHECK(fs::last_write_time(folder / "icon.png") == untouched);

	// The order in the archive is no part of the version.
	const auto reordered =
		Zip({{"icon.png", "i"}, {"examples/Space Demo/empty.luau", ""}, {"fonts/Inter.ttf", font}});
	CHECK(assets::OpenBundle({.Files = reordered}, place.Root) == folder);

	// Another version has a folder of its own, and one unused for long goes.
	const fs::path old = place.Root / "0123456789abcdef";
	fs::create_directories(old);
	fs::last_write_time(old, fs::file_time_type::clock::now() - std::chrono::hours(24 * 31));
	const auto newer = Zip({{"icon.png", "j"}});
	const fs::path second = assets::OpenBundle({.Files = newer}, place.Root);
	CHECK(second != folder);
	CHECK(Text(second / "icon.png") == "j");
	CHECK(fs::exists(folder / "icon.png"));
	CHECK_FALSE(fs::exists(old));
	for (const auto &entry : fs::recursive_directory_iterator(place.Root))
		CHECK(entry.path().extension() != ".partial");
}

TEST_CASE("demo assets are read out of the program", "[assets][bundle]") {
	const Place place;
	const std::string mesh(300'000, 'm');
	const auto files = Zip({{"icon.png", "i"}});
	static const auto demos = Zip(
		{{"demoassets/ice/pillar.amesh", mesh},
		 {"@desktop/demoassets/ice/pillar.amesh", "desktop"},
		 {"demoassets/ice/empty.wav", ""},
		 {"secret.txt", "secret"}}
	);
	const fs::path folder = assets::OpenBundle({.Files = files, .Demos = demos}, place.Root);
	REQUIRE_FALSE(folder.empty());

	const auto read = [&](std::string_view name,
						  assets::DeliveryProfile profile = assets::DeliveryProfile::Base) {
		const auto bytes = assets::ReadPackaged(folder, name, profile);
		CHECK(assets::HasPackaged(folder, name, profile) == bytes.has_value());
		if (!bytes) return std::string("nothing");
		std::string text(bytes->size(), '\0');
		if (!bytes->empty()) std::memcpy(text.data(), bytes->data(), bytes->size());
		return text;
	};
	CHECK(read("demoassets/ice/pillar.amesh") == mesh);
	CHECK(read("demoassets/ice/pillar.amesh", assets::DeliveryProfile::Desktop) == "desktop");
	CHECK(read("demoassets/ice/pillar.amesh", assets::DeliveryProfile::Mobile) == mesh);
	CHECK(read("demoassets/ice/empty.wav").empty());
	CHECK(read("demoassets/ice/absent.amesh") == "nothing");
	CHECK(read("secret.txt") == "nothing");
	CHECK(read("demoassets/../secret.txt") == "nothing");
	// Nothing was unpacked for it, and a folder that is not the program's gets nothing.
	CHECK_FALSE(fs::exists(folder / "demoassets"));
	CHECK_FALSE(assets::ReadPackaged(place.Root, "demoassets/ice/pillar.amesh"));

	// One the program does not hold may lie somewhere else, as beside a page.
	const assets::RemoteDemos remote{
		.Has = [](std::string_view name) { return name.starts_with("demoassets/far/"); },
		.Read = [](std::string_view name) -> std::optional<std::vector<std::byte>> {
			if (name == "demoassets/far/lost.amesh") return std::nullopt;
			return std::vector<std::byte>(5, std::byte{'r'});
		}
	};
	CHECK(assets::OpenBundle({.Files = files, .Remote = remote}, place.Root) == folder);
	CHECK(read("demoassets/far/hill.amesh") == "rrrrr");
	CHECK_FALSE(assets::ReadPackaged(folder, "demoassets/far/lost.amesh"));
	CHECK(read("demoassets/ice/pillar.amesh") == mesh);

	// A file somebody put there wins, as it does over a staged one.
	fs::create_directories(folder / "demoassets/ice");
	std::ofstream(folder / "demoassets/ice/pillar.amesh", std::ios::binary) << "mine";
	CHECK(read("demoassets/ice/pillar.amesh") == "mine");
}

TEST_CASE("a program with nothing linked in, or a broken archive, changes nothing", "[assets][bundle]") {
	const Place place;
	const fs::path before = core::Paths::Assets();
	CHECK(assets::LinkedBundle().Files.empty());
	CHECK(assets::LinkedBundle().Demos.empty());
	CHECK(assets::OpenBundle({}, place.Root).empty());
	const std::vector<std::byte> broken(1000, std::byte{7});
	CHECK(assets::OpenBundle({.Files = broken}, place.Root).empty());
	CHECK(core::Paths::Assets() == before);
	CHECK_FALSE(fs::exists(place.Root));
}
