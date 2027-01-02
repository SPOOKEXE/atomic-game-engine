#include "planets/PlanetMapFile.hpp"

#include <engine/scene/planets/PlanetMap.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <span>
#include <vector>

// The file of a planet's map, as a server sends it. An input is one without the sum at its
// end, which is made here: whoever writes a hostile file makes it too.
namespace {
	using namespace engine::scene;

	constexpr size_t SIDE_AT = 6;

	void Require(bool condition, const char *what) {
		if (condition) return;
		std::cerr << what << '\n';
		std::abort();
	}

	std::shared_ptr<const PlanetMap> Seed(bool hills) {
		PlanetMapAbout about{.Side = 64, .Seed = 5, .Plates = 9, .Lowest = -4000.0f, .Highest = 6000.0f};
		std::vector<PlanetCell> cells(size_t(6) * about.Side * about.Side);
		for (size_t at = 0; hills && at < cells.size(); ++at)
			cells[at] = {
				.Height = uint16_t(30'000 + at * 37 % 900),
				.Water = uint16_t(at % 97 == 0 ? 30'500 : 0),
				.Moisture = uint8_t(at),
				.Flow = uint8_t(at % 200),
				.Way = uint8_t(at % 8)
			};
		return PlanetMap::Make(about, std::move(cells));
	}
}

extern "C" int LLVMFuzzerInitialize(int *count, char ***arguments) {
	if (*count != 3 || std::string_view((*arguments)[1]) != "--write-seeds") return 0;
	const std::filesystem::path directory((*arguments)[2]);
	std::filesystem::create_directories(directory);
	for (const bool hills : {false, true}) {
		const auto map = Seed(hills);
		Require(map != nullptr, "a seed is no map");
		const std::vector<std::byte> bytes = map->Write();
		std::ofstream file(directory / (hills ? "hills" : "level"), std::ios::binary);
		file.write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size() - 8));
		Require(file.good(), "a seed was not written");
	}
	std::cout << "wrote 2 planet map seeds\n";
	std::exit(0);
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *input, size_t size) {
	// The largest side takes 200 MB of level ground, which teaches nothing.
	if (size > SIDE_AT + 4 && (input[SIDE_AT + 1] | input[SIDE_AT + 2] | input[SIDE_AT + 3]) != 0) return 0;
	const auto *first = reinterpret_cast<const std::byte *>(input);
	std::vector<std::byte> bytes(first, first + size);
	const uint64_t sum = detail::PlanetMapSum(bytes);
	for (size_t index = 0; index < 8; ++index)
		bytes.push_back(std::byte(sum >> (8 * index)));

	std::string why;
	const auto map = PlanetMap::Read(bytes, &why);
	Require((map == nullptr) == !why.empty(), "is refused without a reason, or read with one");
	if (map == nullptr) return 0;
	const auto again = PlanetMap::Read(map->Write());
	Require(again != nullptr && again->About() == map->About(), "is not read back");
	Require(std::ranges::equal(again->Cells(), map->Cells()), "has other cells once written");
	Require(again->Signature() == map->Signature(), "is another map once written");
	for (const PlanetPlace &way : {PlanetPlace{1, 0, 0}, {0, -0.6, 0.8}, {0.48, 0.6, -0.64}}) {
		const PlanetMapPlace place = map->At(way);
		Require(place.Height == map->HeightAt(way), "has two heights at a place");
		Require(
			place.Height >= map->About().Lowest - 1.0 && place.Height <= map->About().Highest + 1.0,
			"has a height out of its range"
		);
		Require(std::isfinite(place.Slope[0]) && std::isfinite(place.Fold[1]), "has a number that is none");
	}
	return 0;
}
