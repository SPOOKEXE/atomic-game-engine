// What a cook costs: a whole tree from nothing, the same tree again with
// nothing changed, and the device encoders by pixel. Also prints how many bytes
// each machine is given, once.

#include <engine/assets/Mesh.hpp>
#include <engine/assets/Texture.hpp>
#include <engine/bake/TextureEncode.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/testing/Bench.hpp>

#include <assetc/Bake.hpp>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>
#include <stdexcept>
#include <string>

TEST_SUITE_ID("tool.assetc.bench.asset-cook")

namespace asset_cook_bench {
	namespace fs = std::filesystem;
	using engine::assets::TextureData;
	using engine::assets::TextureFormat;

	constexpr uint32_t SIDE = 512;
	constexpr uint32_t PICTURES = 8;
	constexpr uint32_t MODELS = 4;
	constexpr uint32_t CELLS = 96;

	// Smooth shading with a little noise, which is what a painted map is like. A
	// flat fill would make every encoder look better than it is.
	uint8_t Shade(uint32_t x, uint32_t y, uint32_t channel, uint32_t seed) {
		const double wave = std::sin(x * 0.031 * (channel + 1) + seed) * std::cos(y * 0.023 + channel);
		const uint32_t noise = (x * 73856093u ^ y * 19349663u ^ (seed + channel) * 83492791u) >> 7;
		return static_cast<uint8_t>(118.0 + wave * 100.0 + static_cast<double>(noise % 19));
	}

	std::string Bitmap(uint32_t seed) {
		std::string out(54, '\0');
		const auto put = [&out](size_t at, uint32_t value) {
			for (size_t byte = 0; byte < 4; byte++)
				out[at + byte] = static_cast<char>(value >> (8 * byte));
		};
		out[0] = 'B';
		out[1] = 'M';
		put(10, 54);
		put(14, 40);
		put(18, SIDE);
		put(22, SIDE);
		out[26] = 1;
		out[28] = 24;
		for (uint32_t y = 0; y < SIDE; y++)
			for (uint32_t x = 0; x < SIDE; x++)
				for (uint32_t channel = 0; channel < 3; channel++)
					out.push_back(static_cast<char>(Shade(x, y, channel, seed)));
		put(2, static_cast<uint32_t>(out.size()));
		return out;
	}

	std::string Terrain(uint32_t seed) {
		std::string out = "usemtl ground\n";
		for (uint32_t y = 0; y <= CELLS; y++)
			for (uint32_t x = 0; x <= CELLS; x++)
				out += "v " + std::to_string(x) + " " +
					   std::to_string(std::sin(x * 0.21 + seed) * std::cos(y * 0.17) * 3.0) + " " +
					   std::to_string(y) + "\n";
		for (uint32_t y = 0; y < CELLS; y++)
			for (uint32_t x = 0; x < CELLS; x++) {
				const uint32_t a = y * (CELLS + 1) + x + 1;
				const uint32_t b = a + CELLS + 1;
				out += "f " + std::to_string(a) + " " + std::to_string(b) + " " + std::to_string(b + 1) +
					   " " + std::to_string(a + 1) + "\n";
			}
		return out;
	}

	struct Tree {
		fs::path Root;

		Tree() {
			std::random_device device;
			Root = fs::temp_directory_path() / ("asset-cook-bench-" + std::to_string(device()));
			fs::create_directories(Root / "in");
			for (uint32_t index = 0; index < PICTURES; index++)
				std::ofstream(Root / "in" / ("p" + std::to_string(index) + ".bmp"), std::ios::binary)
					<< Bitmap(index);
			for (uint32_t index = 0; index < MODELS; index++)
				std::ofstream(Root / "in" / ("m" + std::to_string(index) + ".obj")) << Terrain(index);
		}
		~Tree() {
			std::error_code error;
			fs::remove_all(Root, error);
		}
		Tree(const Tree &) = delete;
		Tree &operator=(const Tree &) = delete;

		assetc::Settings Wanted(bool cached) const {
			assetc::Settings settings;
			settings.Input = Root / "in";
			if (cached) {
				settings.Output = Root / "out";
				settings.Cache = Root / "cache";
			}
			settings.Profiles = {
				engine::assets::DeliveryProfile::Desktop,
				engine::assets::DeliveryProfile::Mobile,
				engine::assets::DeliveryProfile::Vr,
			};
			settings.MeshLods = true;
			return settings;
		}
	};

	assetc::Report Cook(const assetc::Settings &settings) {
		std::string failure;
		assetc::Report report = assetc::Bake(settings, failure);
		if (!failure.empty() || report.Failures != 0) throw std::runtime_error("the bench tree did not cook");
		return report;
	}

	const Tree &Shared() {
		static const Tree tree;
		return tree;
	}

	TextureData Picture(bool linear) {
		TextureData picture;
		picture.Format = linear ? TextureFormat::RGBA8_LINEAR : TextureFormat::RGBA8;
		picture.Width = SIDE;
		picture.Height = SIDE;
		for (uint32_t y = 0; y < SIDE; y++)
			for (uint32_t x = 0; x < SIDE; x++)
				for (uint32_t channel = 0; channel < 4; channel++)
					picture.Pixels.push_back(
						static_cast<std::byte>(channel == 3 && !linear ? 255 : Shade(x, y, channel, 5))
					);
		return picture;
	}

	void Encode(const TextureData &picture, engine::bake::BlockFamily family) {
		TextureData out;
		if (!engine::bake::EncodeBlocks(picture, engine::bake::BlockFormatFor(picture, family), out))
			throw std::runtime_error("the bench picture did not encode");
		engine::testing::Consume(out.Pixels.data());
	}
}

// 8 pictures of 512 by 512 and 4 models of 18432 triangles, with every variant
// and level, held in memory.
BENCH("cook the whole tree", 1) {
	using namespace asset_cook_bench;
	const assetc::Report report = Cook(Shared().Wanted(false));
	static const bool printed = [&] {
		std::map<engine::assets::DeliveryProfile, uint64_t> bytes;
		uint64_t packed = 0;
		uint64_t whole = 0;
		for (const assetc::Baked &row : report.Assets) {
			if (row.Kind == engine::assets::AssetKind::Texture) bytes[row.Profile] += row.Bytes;
			if (row.Kind != engine::assets::AssetKind::Mesh) continue;
			engine::core::ByteReader reader(row.Payload);
			engine::assets::MeshData mesh;
			engine::core::ByteWriter writer;
			if (!engine::assets::Mesh::Read(reader, mesh) || !engine::assets::Mesh::Write(writer, mesh))
				throw std::runtime_error("a cooked mesh does not read");
			packed += row.Bytes;
			whole += writer.Bytes().size();
		}
		for (const auto &[profile, total] : bytes)
			std::printf(
				"textures for %s: %llu bytes\n",
				std::string(engine::assets::Describe(profile)).c_str(),
				static_cast<unsigned long long>(total)
			);
		std::printf(
			"meshes packed: %llu bytes, %llu in whole floats\n",
			static_cast<unsigned long long>(packed),
			static_cast<unsigned long long>(whole)
		);
		return true;
	}();
	engine::testing::Consume(printed);
}

BENCH("cook it again with nothing changed", 1) {
	using namespace asset_cook_bench;
	static const assetc::Report first = Cook(Shared().Wanted(true));
	const assetc::Report again = Cook(Shared().Wanted(true));
	if (again.Cooked != 0 || again.Written != 0)
		throw std::runtime_error("nothing changed and work was done");
	engine::testing::Consume(first.Cooked + again.Reused);
}

BENCH_PER_ITEM("compress opaque colour to BC1, by pixel", size_t{512} * 512) {
	static const auto picture = asset_cook_bench::Picture(false);
	asset_cook_bench::Encode(picture, engine::bake::BlockFamily::Bc);
}

BENCH_PER_ITEM("compress four channels to BC7, by pixel", size_t{512} * 512) {
	static const auto picture = asset_cook_bench::Picture(true);
	asset_cook_bench::Encode(picture, engine::bake::BlockFamily::Bc);
}

BENCH_PER_ITEM("compress four channels to ASTC, by pixel", size_t{512} * 512) {
	static const auto picture = asset_cook_bench::Picture(true);
	asset_cook_bench::Encode(picture, engine::bake::BlockFamily::Astc);
}
