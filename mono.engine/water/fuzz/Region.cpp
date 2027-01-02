// The saved grids of simulated water, read from hostile bytes. What the reader
// lets through must save to the same bytes again and step to finite water.

#include "../src/WaterRegions.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/water/ShallowWater.hpp>
#include <engine/water/WaterRegion.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <span>
#include <string_view>
#include <vector>

namespace {
	using namespace engine;

	// Cells above which a region is not stepped, to keep the runs a second up.
	constexpr size_t MOST_STEPPED = 256;

	void Require(bool condition, const char *what) {
		if (condition) return;
		std::fprintf(stderr, "not so: %s\n", what);
		std::abort();
	}

	const ecs::TypeDescriptor &RegionsType() {
		static const ecs::TypeDescriptor &type = [&]() -> const ecs::TypeDescriptor & {
			water::RegisterRegionTypes();
			return ecs::Components::Describe(ecs::Components::Of<water::WaterRegions>());
		}();
		return type;
	}

	std::vector<std::byte> Encode(const water::WaterRegions &regions) {
		core::ByteWriter writer;
		RegionsType().Write(writer, &regions, 1);
		const auto bytes = writer.Bytes();
		return {bytes.begin(), bytes.end()};
	}

	// False when the bytes are refused, after which nothing may be left.
	bool Decode(std::span<const std::byte> bytes, water::WaterRegions &regions) {
		core::ByteReader reader(bytes);
		RegionsType().Read(reader, &regions, 1);
		if (!reader.Failed()) return true;
		Require(regions.Regions.empty(), "a refused save leaves nothing");
		return false;
	}

	std::shared_ptr<water::WaterRegion> Pool(int32_t cellsX, int32_t cellsZ, float cell, float depth) {
		auto region = std::make_shared<water::WaterRegion>();
		region->Body = ecs::Entity{7};
		region->Grid.Resize(cellsX, cellsZ, cell);
		const size_t count = region->Grid.Water.size();
		region->HeldBy.assign(count, 0);
		region->HeldRest.assign(count, 0.0f);
		std::ranges::fill(region->Grid.Bed, -depth);
		std::ranges::fill(region->Grid.Water, depth);
		region->Floor = region->Ceiling = 4.0f;
		region->Ready = region->Started = true;
		return region;
	}

	void
	WriteSeed(const std::filesystem::path &directory, const char *name, const water::WaterRegions &regions) {
		const std::vector<std::byte> encoded = Encode(regions);
		water::WaterRegions restored;
		Require(Decode(encoded, restored), "a seed reads back");
		Require(Encode(restored) == encoded, "a seed saves the same");
		std::ofstream file(directory / name, std::ios::binary);
		file.write(
			reinterpret_cast<const char *>(encoded.data()), static_cast<std::streamsize>(encoded.size())
		);
		file.close();
		Require(file.good(), "a seed is written");
	}
}

extern "C" int LLVMFuzzerInitialize(int *count, char ***arguments) {
	if (*count != 3 || std::string_view((*arguments)[1]) != "--write-seeds") return 0;
	const std::filesystem::path directory((*arguments)[2]);
	std::filesystem::create_directories(directory);
	WriteSeed(directory, "none.region", {});
	WriteSeed(directory, "pool.region", {{Pool(3, 3, 0.5f, 2.0f)}});

	// A lake over one corner, a crate, a pour, a wall and water on the move.
	auto busy = Pool(8, 6, 0.25f, 1.0f);
	busy->Holders = {{ecs::Entity{9}, 0.5f}};
	busy->HeldBy[0] = busy->HeldBy[1] = 1;
	busy->HeldRest[0] = busy->HeldRest[1] = -0.25f;
	busy->Grid.Bed[20] = water::SHALLOW_WALL;
	busy->Grid.Water[20] = 0.0f;
	busy->Grid.SpeedX[12] = 1.5f;
	busy->Grid.SpeedZ[13] = -0.75f;
	busy->Floaters = {{ecs::Entity{11}, {1.0f, 0.75f, 0.5f, 0.3f}}};
	busy->Pours = {{0.5f, 0.5f, 0.25f, 3.0f}};
	busy->PendingRain = 1.0e-5f;
	WriteSeed(directory, "busy.region", {{busy, Pool(17, 4, 1.0f, 0.1f)}});
	std::exit(0);
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *input, size_t size) {
	water::WaterRegions regions;
	if (!Decode(std::as_bytes(std::span(input, size)), regions)) return 0;
	// Reading bounds a few numbers, so it is the second save that must agree.
	const std::vector<std::byte> encoded = Encode(regions);
	water::WaterRegions again;
	Require(Decode(encoded, again), "what was read saves to what can be read");
	Require(Encode(again) == encoded, "a second save is the same");

	for (const auto &region : regions.Regions) {
		if (region->Grid.Water.size() > MOST_STEPPED) continue;
		std::vector<water::ShallowBody> bodies;
		for (const water::RegionFloater &floater : region->Floaters)
			bodies.push_back(floater.Body);
		std::vector<water::ShallowSource> sources;
		for (const water::WaterPour &pour : region->Pours)
			sources.push_back({pour.X, pour.Z, pour.Radius, std::clamp(pour.Left, -1.0e6f, 1.0e6f)});
		water::ShallowInput step;
		step.Bodies = bodies;
		step.Sources = sources;
		step.Rain = region->PendingRain;
		step.Soak = region->PendingSoak;
		for (size_t cell = 0; cell < region->Grid.Held.size(); cell++)
			if (region->HeldBy[cell] != 0)
				region->Grid.Held[cell] =
					region->HeldRest[cell] + region->Holders[region->HeldBy[cell] - 1u].Lift;
		std::vector<float> gained(region->Grid.Water.size(), 0.0f);
		const water::ShallowReport report = water::StepShallow(region->Grid, step, &gained);
		const auto finite = [](float value) { return std::isfinite(value); };
		Require(std::isfinite(report.FastestSpeed), "the fastest speed is finite");
		Require(std::ranges::all_of(region->Grid.Water, finite), "water is finite");
		Require(std::ranges::all_of(region->Grid.SpeedX, finite), "speeds along X are finite");
		Require(std::ranges::all_of(region->Grid.SpeedZ, finite), "speeds along Z are finite");
		Require(std::ranges::all_of(gained, finite), "what a lake is owed is finite");
	}
	return 0;
}
