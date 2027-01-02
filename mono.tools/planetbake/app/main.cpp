// Bakes a planet's map and draws it. Everything that decides is in the libraries: here is
// which numbers they are handed and where the files go.

#include <engine/core/Arguments.hpp>
#include <engine/imagecodec/Image.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/planets/PlanetBake.hpp>
#include <engine/scene/planets/PlanetGround.hpp>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <planetbake/Pictures.hpp>
#include <sstream>
#include <string>

namespace {
	using namespace engine;
	namespace fs = std::filesystem;

	double Seconds() {
		return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
	}

	bool WriteFile(const fs::path &path, std::span<const std::byte> bytes) {
		std::error_code error;
		if (path.has_parent_path()) fs::create_directories(path.parent_path(), error);
		std::ofstream file(path, std::ios::binary);
		file.write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size()));
		if (!file.good()) std::fprintf(stderr, "planetbake: cannot write %s\n", path.string().c_str());
		return file.good();
	}

	bool WritePicture(const fs::path &path, const planetbake::Picture &picture) {
		std::vector<std::byte> bytes;
		std::string failure;
		if (!imagecodec::EncodePng(picture.Width, picture.Height, picture.Pixels, bytes, failure)) {
			std::fprintf(stderr, "planetbake: %s\n", failure.c_str());
			return false;
		}
		return WriteFile(path, bytes);
	}

	std::vector<std::byte> ReadFile(const fs::path &path) {
		std::ifstream file(path, std::ios::binary);
		std::ostringstream all;
		all << file.rdbuf();
		const std::string text = all.str();
		const auto *const bytes = reinterpret_cast<const std::byte *>(text.data());
		return {bytes, bytes + text.size()};
	}
}

int main(int argc, char **argv) {
	core::Arguments arguments(
		"planetbake",
		"Bakes the map of a round body into a file, and draws pictures of it.\n"
		"\n"
		"  planetbake --output aurelia.planet --seed 7 --pictures out"
	);
	arguments.Value("output", "FILE", "Where the map goes");
	arguments.Value("read", "FILE", "Draw this map and bake none");
	arguments.Value("side", "N", "Cells along a face, a power of two from 64 to 8192 (default 2048)");
	arguments.Value(
		"samples",
		"N",
		"Places the plates are worked out at (default 100000). Another number gives another planet"
	);
	arguments.Value("seed", "N", "What makes two planets of the same numbers different (default 1)");
	arguments.Value("radius", "METRES", "Of the planet (default 1000000)");
	arguments.Value("land", "SHARE", "Of its surface, 0 to 1 (default 0.32)");
	arguments.Value("age", "N", "Million years that its plates move (default 250)");
	arguments.Value("plates", "N", "How many plates there are at first (default 28)");
	arguments.Value("sea-level", "METRES", "Over the planet's zero height (default 0)");
	arguments.Value("temperature", "CELSIUS", "The mean at sea level (default 15)");
	arguments.Value("workers", "N", "Threads beside the first one (default: all)");
	arguments.Value("pictures", "FOLDER", "Where pictures go: the eight views from space");
	arguments.Value("picture-side", "PIXELS", "Of those pictures (default 900)");
	arguments.Flag("layers", "Draw the plates, their age, uplift, moisture and flow as well");
	arguments.Value(
		"flight",
		"NAME,LAT,LON,HEADING,PITCH,UP",
		"Draw the ground from UP metres over it and no view from space. May be given more than once"
	);

	arguments.Flag("tour", "Draw a summit, coasts, a lake, a desert and a river, and no view from space");

	const auto parsed = arguments.Parse(argc, argv);
	if (parsed.VersionRequested) {
		std::fputs(arguments.VersionLine().c_str(), stdout);
		return 0;
	}
	if (parsed.HelpRequested) {
		std::fputs(arguments.Help().c_str(), stdout);
		return 0;
	}
	if (parsed.DescribeRequested) {
		std::fputs(arguments.Describe().c_str(), stdout);
		return 0;
	}
	if (!parsed.Ok) {
		std::fprintf(stderr, "planetbake: %s\n", parsed.Error.c_str());
		return 2;
	}
	const auto number = [&](const char *name, double fallback) {
		return arguments.Has(name) ? std::strtod(std::string(*arguments.Get(name)).c_str(), nullptr)
								   : fallback;
	};
	const auto text = [&](const char *name) { return std::string(arguments.Get(name).value_or("")); };
	// One range at a time on this thread is what no worker at all comes to.
	const auto workers = int64_t(number("workers", -1.0));
	if (workers != 0) parallel::Jobs::Start(workers > 0 ? unsigned(workers) : 0u);

	scene::TerrainPlanet planet;
	planet.Seed = uint32_t(number("seed", planet.Seed));
	planet.Radius = float(number("radius", planet.Radius));
	planet.LandShare = float(number("land", planet.LandShare));
	planet.Age = float(number("age", planet.Age));
	planet.Plates = uint32_t(number("plates", planet.Plates));
	planet.SeaLevel = float(number("sea-level", planet.SeaLevel));
	planet.Temperature = float(number("temperature", planet.Temperature));

	std::shared_ptr<const scene::PlanetMap> map;
	scene::PlanetBakeReport report;
	if (arguments.Has("read")) {
		std::string why;
		const double begin = Seconds();
		map = scene::PlanetMap::Read(ReadFile(text("read")), &why);
		if (map == nullptr) {
			std::fprintf(stderr, "planetbake: %s\n", why.c_str());
			return 1;
		}
		std::printf("read in %.2f s\n", Seconds() - begin);
		planet.Seed = map->About().Seed, planet.Radius = map->About().Radius;
		planet.SeaLevel = map->About().SeaLevel, planet.Temperature = map->About().Temperature;
	} else {
		scene::PlanetBakeOptions options;
		options.Side = uint32_t(number("side", options.Side));
		options.Samples = uint32_t(number("samples", 0.0));
		options.KeepLayers = arguments.Has("layers");
		auto running = scene::PlanetBakeStep::Plates;
		options.Progress = [&](scene::PlanetBakeStep step, float) {
			if (step == running) return;
			running = step;
			std::fprintf(stderr, "%s\n", scene::Describe(step));
		};
		const double begin = Seconds();
		map = scene::BakePlanet(planet, options, &report);
		std::printf("baked in %.2f s:", Seconds() - begin);
		for (size_t step = 0; step < scene::PLANET_BAKE_STEPS; ++step)
			std::printf(" %s %.2f", scene::Describe(scene::PlanetBakeStep(step)), report.Seconds[step]);
		std::printf(
			"\nland %.4f, %zu lakes of which %zu salt, from %.0f to %.0f m\n",
			report.LandShare,
			report.Lakes,
			report.SaltLakes,
			report.Lowest,
			report.Highest
		);
		std::fputs(planetbake::Outline(*map).c_str(), stdout);
	}
	if (arguments.Has("output")) {
		const double begin = Seconds();
		const std::vector<std::byte> bytes = map->Write();
		std::printf("packed in %.2f s, %.2f MB\n", Seconds() - begin, double(bytes.size()) / 1.0e6);
		if (!WriteFile(text("output"), bytes)) return 1;
	}
	if (!arguments.Has("pictures")) return 0;

	const fs::path folder(text("pictures"));
	const auto side = uint32_t(number("picture-side", 900.0));
	const auto ground = scene::PlanetGround::Make(planet, map);
	const auto draw = [&](planetbake::Layer layer) {
		bool all = true;
		for (const planetbake::View &view : planetbake::VIEWS)
			all &= WritePicture(
				folder / (std::string(planetbake::Describe(layer)) + "-" + std::string(view.Name) + ".png"),
				planetbake::DrawGlobe(*ground, report.Layers, view, layer, side)
			);
		return all;
	};
	for (const planetbake::Layer layer : planetbake::LAYERS)
		if (!arguments.Has("flight") && !arguments.Has("tour") &&
			(layer == planetbake::Layer::Land || arguments.Has("layers")) && !draw(layer))
			return 1;
	if (!arguments.Has("flight") && !arguments.Has("tour")) return 0;
	const auto fly = [&](const std::string &name, const planetbake::Flight &flight) {
		return WritePicture(
			folder / (name + ".png"), planetbake::DrawFlight(*ground, flight, side * 16 / 9, side)
		);
	};
	if (arguments.Has("tour"))
		for (const planetbake::Stop &stop : planetbake::Tour(*map))
			if (!fly(stop.Name, stop.From)) return 1;
	for (const std::string_view asked : arguments.GetAll("flight")) {
		const std::string row(asked);
		const size_t comma = row.find(',');
		planetbake::Flight flight;
		if (comma == std::string::npos || std::sscanf(
											  row.c_str() + comma,
											  ",%lf,%lf,%lf,%lf,%lf",
											  &flight.Latitude,
											  &flight.Longitude,
											  &flight.Heading,
											  &flight.Pitch,
											  &flight.Up
										  ) != 5) {
			std::fprintf(stderr, "planetbake: a flight is NAME,LAT,LON,HEADING,PITCH,UP\n");
			return 2;
		}
		if (!fly(row.substr(0, comma), flight)) return 1;
	}
	return 0;
}
