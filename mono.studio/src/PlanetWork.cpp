#include "PlanetWork.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <exception>
#include <fstream>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace studio {
	using engine::scene::PLANET_BAKE_STEPS;
	using engine::scene::PlanetBakeLayers;
	using engine::scene::PlanetBakeOptions;
	using engine::scene::PlanetBakeReport;
	using engine::scene::PlanetBakeStep;
	using engine::scene::PlanetGround;
	using engine::scene::PlanetMap;
	using engine::scene::TerrainPlanet;

	namespace {
		constexpr uint8_t STAGE_GLOBE = PLANET_BAKE_STEPS, STAGE_WRITE = PLANET_BAKE_STEPS + 1;
		// Where each step begins in the whole, by the time it took for faces of 2048.
		constexpr std::array<float, PLANET_BAKE_STEPS + 1> BEGINS{0.0f, 0.27f, 0.4f, 0.42f, 0.86f, 1.0f};
	}

	BakedPlanet::~BakedPlanet() {
		std::error_code ignored;
		if (!Partial.empty()) std::filesystem::remove(Partial, ignored);
	}

	bool BakedPlanet::Keep(std::string &error) {
		std::error_code code;
		std::filesystem::rename(Partial, Folder / Content, code);
		if (code) {
			error = "could not write " + (Folder / Content).string() + ": " + code.message();
			return false;
		}
		Partial.clear();
		return true;
	}

	std::string PlanetContentName(std::string_view planet, uint64_t signature) {
		std::string name = "planets/";
		constexpr size_t LONGEST = 40;
		for (const char letter : planet.substr(0, LONGEST)) {
			const bool plain = (letter >= 'a' && letter <= 'z') || (letter >= '0' && letter <= '9');
			const bool large = letter >= 'A' && letter <= 'Z';
			if (plain || large)
				name += large ? char(letter - 'A' + 'a') : letter;
			else if (name.back() != '-' && name.back() != '/')
				name += '-';
		}
		if (name.back() == '/') name += "planet";
		if (name.back() != '-') name += '-';
		std::array<char, 32> tail{};
		(void)std::snprintf(tail.data(), tail.size(), "%08x.planet", unsigned(signature ^ signature >> 32));
		return name + tail.data();
	}

	PlanetWork::~PlanetWork() {
		End();
	}

	void PlanetWork::End() {
		Cancel();
		Task.reset();
		Baked.reset();
		(void)TakeGlobe();
	}

	void PlanetWork::Cancel() {
		Stop.store(true, std::memory_order_relaxed);
	}

	template <class F> bool PlanetWork::Launch(F &&work) {
		if (Task != nullptr) return false;
		Stop.store(false, std::memory_order_relaxed);
		Done.store(0.0f, std::memory_order_relaxed);
		At.store(STAGE_GLOBE, std::memory_order_relaxed);
		Small.store(false, std::memory_order_relaxed);
		Failed.clear();
		Baked.reset();
		Began = engine::core::Clock::Seconds();
		{
			const std::lock_guard guard(Lock);
			Globe.reset();
		}
		Task = std::make_unique<Running_>();
		Task->Ended = Task->Work.Start("studio.planet-bake", std::forward<F>(work));
		return true;
	}

	bool PlanetWork::Poll() {
		if (Task == nullptr) return false;
		Task->Work.Poll();
		if (!Task->Ended.Ready()) return false;
		try {
			(void)Task->Ended.Value();
		} catch (const std::exception &failure) {
			Failed = failure.what();
			Baked.reset();
		}
		// A stop that came after the last look at it is still a stop.
		if (Stopped()) {
			Baked.reset();
			(void)TakeGlobe();
			Failed = "stopped";
		}
		Task.reset();
		return true;
	}

	std::string PlanetWork::Stage() const {
		const uint8_t at = this->At.load(std::memory_order_relaxed);
		std::string text = Small.load(std::memory_order_relaxed) ? "preview, " : "";
		if (at < PLANET_BAKE_STEPS)
			text += engine::scene::Describe(PlanetBakeStep(at));
		else
			text += at == STAGE_GLOBE ? "globe" : "writing";
		return text;
	}

	double PlanetWork::Seconds() const {
		return Task != nullptr ? engine::core::Clock::Seconds() - Began : 0.0;
	}

	std::shared_ptr<const PlanetGlobe> PlanetWork::TakeGlobe() {
		const std::lock_guard guard(Lock);
		return std::exchange(Globe, nullptr);
	}

	void PlanetWork::Show(std::shared_ptr<const PlanetGlobe> globe) {
		if (globe == nullptr) return;
		const std::lock_guard guard(Lock);
		Globe = std::move(globe);
	}

	std::shared_ptr<const PlanetMap> PlanetWork::Make(
		const TerrainPlanet &numbers, uint32_t side, float from, float to, PlanetBakeReport &report
	) {
		PlanetBakeOptions options;
		options.Side = side;
		options.Samples = Samples;
		options.KeepLayers = true;
		options.Stop = &Stop;
		options.Progress = [this, from, to](PlanetBakeStep step, float share) {
			const float begin = BEGINS[size_t(step)], end = BEGINS[size_t(step) + 1];
			const float now = from + (to - from) * (begin + (end - begin) * std::clamp(share, 0.0f, 1.0f));
			At.store(uint8_t(step), std::memory_order_relaxed);
			// Shape and rain take turns, and a bar does not go back.
			if (now > Done.load(std::memory_order_relaxed)) Done.store(now, std::memory_order_relaxed);
		};
		auto map = engine::scene::BakePlanet(numbers, options, &report);
		if (map == nullptr) return nullptr;
		At.store(STAGE_GLOBE, std::memory_order_relaxed);
		Show(MakeGlobe(*PlanetGround::Make(numbers, map), report.Layers, GLOBE_SIDE, &Stop));
		// Hundreds of megabytes for the largest maps.
		report.Layers = {};
		return map;
	}

	bool PlanetWork::Look(std::shared_ptr<const PlanetGround> ground) {
		if (ground == nullptr) return false;
		return Launch([this, ground = std::move(ground)] {
			Show(MakeGlobe(*ground, {}, GLOBE_SIDE, &Stop));
		});
	}

	bool PlanetWork::Preview(const TerrainPlanet &numbers, uint32_t side) {
		return Launch([this, side, numbers = engine::scene::SanitizedPlanet(numbers)] {
			Small.store(true, std::memory_order_relaxed);
			PlanetBakeReport report;
			(void)Make(numbers, side, 0.0f, 1.0f, report);
		});
	}

	bool PlanetWork::Bake(
		const TerrainPlanet &numbers,
		uint32_t side,
		std::string name,
		std::filesystem::path folder,
		uint32_t preview
	) {
		side = std::clamp(side, engine::scene::PLANET_MAP_SIDE[0], PLANET_LARGEST_SIDE);
		return Launch([this,
					   side,
					   preview,
					   name = std::move(name),
					   folder = std::move(folder),
					   numbers = engine::scene::SanitizedPlanet(numbers)]() mutable {
			const double began = engine::core::Clock::Seconds();
			float from = 0.0f;
			if (preview != 0 && preview < side) {
				Small.store(true, std::memory_order_relaxed);
				PlanetBakeReport small;
				if (Make(numbers, preview, 0.0f, from = 0.15f, small) == nullptr) return;
				Small.store(false, std::memory_order_relaxed);
			}
			auto baked = std::make_unique<BakedPlanet>();
			baked->Numbers = numbers;
			baked->Map = Make(numbers, side, from, 0.97f, baked->Report);
			if (baked->Map == nullptr || Stopped()) return;
			Baked = std::move(baked);
			Write(name, std::move(folder));
			if (Baked != nullptr) Baked->Seconds = engine::core::Clock::Seconds() - began;
		});
	}

	void PlanetWork::Write(std::string_view name, std::filesystem::path folder) {
		At.store(STAGE_WRITE, std::memory_order_relaxed);
		const std::vector<std::byte> bytes = Baked->Map->Write();
		if (Stopped()) {
			Baked.reset();
			return;
		}
		Baked->Content = PlanetContentName(name, Baked->Map->Signature());
		Baked->Folder = std::move(folder);
		Baked->Bytes = bytes.size();
		const std::filesystem::path partial = (Baked->Folder / Baked->Content).string() + ".partial";
		std::error_code code;
		std::filesystem::create_directories(partial.parent_path(), code);
		// Named before it is written, so that half a file goes as well.
		Baked->Partial = partial;
		std::ofstream file(partial, std::ios::binary | std::ios::trunc);
		file.write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size()));
		if (!file.flush()) throw std::runtime_error("could not write " + partial.string());
	}
}
