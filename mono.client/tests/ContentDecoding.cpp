// Delivered content is decoded away from the frame and handed over in portions.

#include <engine/assets/Mesh.hpp>
#include <engine/assets/Texture.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <client/ContentDecoding.hpp>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

TEST_SUITE_ID("client.contentdecoding")
TEST_DEPENDS("engine.assets.mesh")
TEST_DEPENDS("engine.assets.texture")

using client::ContentDecoder;
using client::DecodedContent;
using engine::assets::AssetKind;
using engine::core::Name;
using engine::delivery::Asset;
using engine::delivery::IntakeBudget;

namespace {
	// A strip of `triangles` triangles.
	Asset MeshAsset(std::string name, uint32_t triangles) {
		engine::assets::MeshData mesh;
		for (uint32_t at = 0; at < triangles + 2; at++)
			mesh.Vertices.push_back(
				{{static_cast<float>(at), static_cast<float>(at % 2), 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}}
			);
		for (uint32_t at = 0; at < triangles; at++)
			mesh.Indices.insert(mesh.Indices.end(), {at, at + 1, at + 2});
		mesh.ComputeBounds();
		engine::core::ByteWriter writer;
		REQUIRE(engine::assets::Mesh::Write(writer, mesh));
		return {
			.Name = std::move(name),
			.Kind = AssetKind::Mesh,
			.Root = {},
			.Bytes = writer.TakeBytes(),
			.Stream = {}
		};
	}

	Asset TextureAsset(std::string name, uint32_t side) {
		engine::assets::TextureData image;
		image.Width = side;
		image.Height = side;
		image.Pixels.assign(size_t(side) * side * 4, std::byte{128});
		engine::core::ByteWriter writer;
		REQUIRE(engine::assets::Texture::Write(writer, image));
		return {
			.Name = std::move(name),
			.Kind = AssetKind::Texture,
			.Root = {},
			.Bytes = writer.TakeBytes(),
			.Stream = {}
		};
	}

	Asset PlanetAsset(std::string name) {
		const engine::scene::PlanetMapAbout about;
		const auto map = engine::scene::PlanetMap::Make(
			about, std::vector<engine::scene::PlanetCell>(size_t(6) * about.Side * about.Side)
		);
		REQUIRE(map != nullptr);
		return {
			.Name = std::move(name), .Kind = AssetKind::Data, .Root = {}, .Bytes = map->Write(), .Stream = {}
		};
	}

	Asset Garbage(std::string name, AssetKind kind) {
		return {
			.Name = std::move(name),
			.Kind = kind,
			.Root = {},
			.Bytes = std::vector<std::byte>(64, std::byte{7}),
			.Stream = {}
		};
	}

	// Runs frames until nothing waits. Returns how many handed something over.
	size_t
	Drain(ContentDecoder &decoder, size_t frameBytes, const std::function<void(DecodedContent &)> &give) {
		IntakeBudget budget(frameBytes);
		size_t frames = 0;
		const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(20);
		while (decoder.Waiting() != 0 && std::chrono::steady_clock::now() < until) {
			budget.Begin();
			frames += decoder.Collect(budget, give) > 0;
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		CHECK(decoder.Waiting() == 0);
		return frames;
	}
}

TEST_CASE("delivered content is decoded and handed over once", "[client][content]") {
	CHECK(ContentDecoder::Decodes(AssetKind::Mesh));
	CHECK(ContentDecoder::Decodes(AssetKind::Texture));
	CHECK(ContentDecoder::Decodes(AssetKind::Audio));
	CHECK_FALSE(ContentDecoder::Decodes(AssetKind::Material));
	CHECK(ContentDecoder::Decodes(AssetKind::Data, "rust.planet"));
	CHECK_FALSE(ContentDecoder::Decodes(AssetKind::Data, "oak.aproc"));

	ContentDecoder decoder;
	decoder.Start(MeshAsset("a.amesh", 12), {});
	decoder.Start(TextureAsset("b.atex", 8), {});
	decoder.Start(Garbage("c.amesh", AssetKind::Mesh), {});
	decoder.Start(Garbage("d.atex", AssetKind::Texture), {});
	decoder.Start(Garbage("e.wav", AssetKind::Audio), {});
	decoder.Start(PlanetAsset("f.planet"), {});
	decoder.Start(Garbage("g.planet", AssetKind::Data), {});
	decoder.Start(MeshAsset("dropped.amesh", 3), {});
	CHECK(decoder.Waiting() == 8);
	CHECK(decoder.Holds(Name("a.amesh")));
	CHECK_FALSE(decoder.Holds(Name()));
	decoder.Forget(Name("dropped.amesh"));
	CHECK(decoder.Waiting() == 7);
	CHECK_FALSE(decoder.Holds(Name("dropped.amesh")));
	std::vector<Name> under;
	decoder.EachName([&](Name name) { under.push_back(name); });
	CHECK(
		under == std::vector<Name>{
					 Name("a.amesh"),
					 Name("b.atex"),
					 Name("c.amesh"),
					 Name("d.atex"),
					 Name("e.wav"),
					 Name("f.planet"),
					 Name("g.planet")
				 }
	);

	std::vector<std::string> seen;
	Drain(decoder, ContentDecoder::FRAME_BYTES, [&](DecodedContent &asset) {
		seen.emplace_back(asset.Name.Text());
		if (asset.Name == Name("a.amesh")) {
			REQUIRE(asset.Mesh != nullptr);
			CHECK(asset.Refusal.empty());
			CHECK(asset.Mesh->Indices.size() == 36);
			CHECK(asset.Facts.Triangles == 12);
		} else if (asset.Name == Name("b.atex")) {
			CHECK(asset.Refusal.empty());
			CHECK(asset.Texture.Width == 8);
			CHECK(asset.Texture.Pixels.size() == 256);
		} else if (asset.Name == Name("f.planet")) {
			CHECK(asset.Refusal.empty());
			REQUIRE(asset.Planet != nullptr);
			CHECK(asset.Bytes() == asset.Planet->Cells().size_bytes());
		} else {
			CHECK_FALSE(asset.Refusal.empty());
			CHECK(asset.Mesh == nullptr);
			CHECK(asset.Samples == nullptr);
			CHECK(asset.Planet == nullptr);
			CHECK(asset.Bytes() == 0);
		}
	});
	CHECK(seen.size() == 7);
}

TEST_CASE("a frame registers a bounded amount and the newer of two stays", "[client][content]") {
	// The first is far larger, so it is likely to end last.
	ContentDecoder decoder;
	decoder.Start(MeshAsset("same.amesh", 20000), {});
	decoder.Start(MeshAsset("same.amesh", 5), {});
	for (int index = 0; index < 6; index++)
		decoder.Start(TextureAsset("sheet" + std::to_string(index), 16), {});

	std::vector<uint32_t> triangles;
	const size_t frames = Drain(decoder, 1, [&](DecodedContent &asset) {
		if (asset.Kind == AssetKind::Mesh) triangles.push_back(asset.Facts.Triangles);
	});
	// A budget of one byte admits one asset a frame.
	CHECK(frames == 8);
	CHECK(triangles == std::vector<uint32_t>{20000, 5});
}

TEST_CASE("a decoder that holds too much says so until it is collected", "[client][content]") {
	ContentDecoder decoder;
	CHECK_FALSE(decoder.Full());
	Asset large = Garbage("large.amesh", AssetKind::Mesh);
	large.Bytes.resize(ContentDecoder::WAITING_BYTES);
	Asset sheet = TextureAsset("large.atex", 4096);
	decoder.Start(std::move(sheet), {});
	CHECK(decoder.Full());
	Drain(decoder, ContentDecoder::FRAME_BYTES, [](DecodedContent &asset) {
		CHECK(asset.Bytes() == ContentDecoder::WAITING_BYTES);
	});
	CHECK_FALSE(decoder.Full());
	// And gone from the count when it was never read.
	decoder.Start(std::move(large), {});
	Drain(decoder, ContentDecoder::FRAME_BYTES, [](DecodedContent &asset) { CHECK(asset.Bytes() == 0); });
	CHECK_FALSE(decoder.Full());
}
