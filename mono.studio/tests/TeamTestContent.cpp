// A team test client drawing a mesh and a texture that live only in the host's
// content store.
//
// The place names a published mesh and texture. The store holding them is the
// host editor's, and nothing else on the machine has them. The real server
// program starts with the exact team test server arguments, the real client
// program joins headless with the exact team test client arguments, and the
// client must fetch both through the server, register them, and draw the
// textured mesh into its capture.

#include <engine/assets/Mesh.hpp>
#include <engine/assets/Signature.hpp>
#include <engine/assets/Texture.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/Paths.hpp>
#include <engine/delivery/Source.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/game/Values.hpp>
#include <engine/net/Transport.hpp>
#include <engine/parallel/Capture.hpp>
#include <engine/parallel/Process.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cdn/Publisher.hpp>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <regex>
#include <string>
#include <studio/TeamCreate.hpp>
#include <thread>
#include <vector>

TEST_SUITE_ID("studio.teamtest.content")
TEST_DEPENDS("studio.teamcreate")
TEST_DEPENDS("engine.parallel.process")

namespace {
	using namespace engine;

	// The texture's one colour. Pure magenta appears nowhere else in a default
	// scene, so a captured pixel near it can only be this texture.
	constexpr std::array<uint8_t, 4> MAGENTA{255, 0, 255, 255};

	// A box with UVs on every face, as the published mesh.
	assets::MeshData Box() {
		assets::MeshData mesh;
		const float h = 0.5f;
		// Each face: its normal, and two axes spanning it.
		const std::array<std::array<float, 9>, 6> faces{{
			{1, 0, 0, 0, 0, -1, 0, 1, 0},
			{-1, 0, 0, 0, 0, 1, 0, 1, 0},
			{0, 1, 0, 1, 0, 0, 0, 0, -1},
			{0, -1, 0, 1, 0, 0, 0, 0, 1},
			{0, 0, 1, 1, 0, 0, 0, 1, 0},
			{0, 0, -1, -1, 0, 0, 0, 1, 0},
		}};
		for (const auto &face : faces) {
			const auto base = static_cast<uint32_t>(mesh.Vertices.size());
			const std::array<std::array<float, 2>, 4> corners{{{-1, -1}, {1, -1}, {1, 1}, {-1, 1}}};
			for (const auto &corner : corners) {
				assets::MeshVertex vertex{};
				for (int axis = 0; axis < 3; ++axis) {
					vertex.Position[axis] =
						h * (face[axis] + corner[0] * face[3 + axis] + corner[1] * face[6 + axis]);
					vertex.Normal[axis] = face[axis];
				}
				vertex.TexCoord[0] = (corner[0] + 1.0f) * 0.5f;
				vertex.TexCoord[1] = (1.0f - corner[1]) * 0.5f;
				mesh.Vertices.push_back(vertex);
			}
			for (const uint32_t index : {0u, 1u, 2u, 0u, 2u, 3u})
				mesh.Indices.push_back(base + index);
		}
		mesh.Submeshes.push_back(
			{.FirstIndex = 0,
			 .IndexCount = static_cast<uint32_t>(mesh.Indices.size()),
			 .Material = {},
			 .Texture = {}}
		);
		mesh.ComputeBounds();
		return mesh;
	}

	// Sixteen pixels square with its whole mip chain, the shape `assetc`
	// bakes a texture into.
	assets::TextureData Magenta() {
		assets::TextureData texture;
		texture.Width = 16;
		texture.Height = 16;
		texture.Format = assets::TextureFormat::RGBA8;
		const auto fill = [](std::vector<std::byte> &pixels, uint32_t count) {
			for (uint32_t pixel = 0; pixel < count; ++pixel)
				for (const uint8_t channel : MAGENTA)
					pixels.push_back(static_cast<std::byte>(channel));
		};
		fill(texture.Pixels, texture.Width * texture.Height);
		for (uint32_t level = 1; level < assets::MipLevelCount(texture.Width, texture.Height); ++level) {
			texture.Mips.emplace_back();
			fill(
				texture.Mips.back(),
				assets::MipExtent(texture.Width, level) * assets::MipExtent(texture.Height, level)
			);
		}
		return texture;
	}

	template <typename Writer> bool WriteFile(const std::filesystem::path &path, Writer write) {
		core::ByteWriter writer;
		if (!write(writer)) return false;
		std::filesystem::create_directories(path.parent_path());
		std::ofstream file(path, std::ios::binary);
		file.write(
			reinterpret_cast<const char *>(writer.Bytes().data()),
			static_cast<std::streamsize>(writer.Bytes().size())
		);
		return file.good();
	}

	// Writes one property by its name.
	bool Set(
		ecs::Store &store, ecs::Entity instance, std::string_view property, const game::PropertyValue &value
	) {
		for (const ecs::PropertyDescriptor &descriptor :
			 ecs::Classes::Describe(store.ClassOf(instance)).Properties)
			if (descriptor.Name == core::Name(std::string(property)))
				return game::WriteProperty(store, instance, descriptor, value);
		return false;
	}

	// Writes one property by its name, from text the way a file states it.
	bool SetText(ecs::Store &store, ecs::Entity instance, std::string_view property, std::string_view text) {
		for (const ecs::PropertyDescriptor &descriptor :
			 ecs::Classes::Describe(store.ClassOf(instance)).Properties) {
			if (descriptor.Name != core::Name(std::string(property))) continue;
			game::PropertyValue value;
			std::string reason;
			return game::ParseValue(descriptor.Type, text, value, reason) &&
				   game::WriteProperty(store, instance, descriptor, value);
		}
		return false;
	}

	// How many pixels of a 24 or 32 bit BMP are close to magenta.
	size_t MagentaPixels(const std::filesystem::path &path) {
		std::ifstream file(path, std::ios::binary);
		std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
		if (bytes.size() < 54 || bytes[0] != 'B' || bytes[1] != 'M') return 0;
		const auto read32 = [&](size_t at) {
			uint32_t value = 0;
			std::memcpy(&value, bytes.data() + at, 4);
			return value;
		};
		const uint32_t offset = read32(10);
		const auto width = static_cast<int32_t>(read32(18));
		const int32_t height = std::abs(static_cast<int32_t>(read32(22)));
		const uint16_t bits = static_cast<uint16_t>(bytes[28] | (bytes[29] << 8));
		if (bits != 24 && bits != 32) return 0;
		const size_t stride = ((static_cast<size_t>(width) * bits / 8) + 3) & ~size_t{3};
		size_t count = 0;
		for (int32_t row = 0; row < height; ++row) {
			for (int32_t column = 0; column < width; ++column) {
				const size_t at =
					offset + static_cast<size_t>(row) * stride + static_cast<size_t>(column) * bits / 8;
				if (at + 3 > bytes.size()) return count;
				const int blue = bytes[at], green = bytes[at + 1], red = bytes[at + 2];
				// Lit, so not exactly 255: red and blue well above green, and close to each other.
				if (red > 60 && blue > 60 && green * 3 < std::min(red, blue) &&
					std::abs(red - blue) * 3 < red + blue)
					count++;
			}
		}
		return count;
	}
}

TEST_CASE(
	"a team test client draws a mesh and texture from the host's store", "[studio][teamtest][gpu][slow]"
) {
	const auto programs = core::Paths::Base().parent_path();
	const auto serverProgram = programs / "server" / core::Paths::Program("server");
	const auto clientProgram = programs / "client" / core::Paths::Program("client");
	if (!std::filesystem::exists(serverProgram) || !std::filesystem::exists(clientProgram))
		SKIP("the server and client programs were not built");

	const auto root = core::Paths::Base() / "studio-team-test-content";
	std::error_code ignored;
	std::filesystem::remove_all(root, ignored);
	const auto content = root / "content";
	const auto store = root / "store";
	std::filesystem::create_directories(store);

	// The host's store: one mesh and one texture, signed by a publisher only
	// this test knows.
	REQUIRE(WriteFile(content / "props" / "crate.amesh", [](auto &writer) {
		return assets::Mesh::Write(writer, Box());
	}));
	REQUIRE(WriteFile(content / "props" / "crate.atex", [](auto &writer) {
		return assets::Texture::Write(writer, Magenta());
	}));
	std::array<std::byte, 32> seed{};
	for (size_t index = 0; index < seed.size(); ++index)
		seed[index] = static_cast<std::byte>(0x70 + index);
	const std::optional<assets::SigningKey> publisher = assets::SigningKey::FromSeed(seed);
	REQUIRE(publisher);
	const auto published = cdn::Publish(content, store, *publisher, {});
	REQUIRE(published);
	REQUIRE(published->Assets == 2);

	// The place: textured crates around where the player stands.
	scene::RegisterSceneComponents();
	scene::RegisterSceneClasses();
	world::Universe authored;
	const world::WorldId scene = authored.Create({.Name = core::Name("Team Test")});
	authored.Enter(scene, [&](ecs::Store &world) {
		scene::InstallServices(world);
		// A floor, or the character falls and the camera follows it into the
		// void.
		const ecs::Entity floor = world.CreateInstance(ecs::Classes::Find(core::Name("Part")), "Floor");
		REQUIRE(world.SetParent(floor, scene::WorkspaceOf(world)));
		game::PropertyValue floorSize;
		floorSize.Type = ecs::PropertyType::Vector3;
		floorSize.Vector3 = {200.0f, 1.0f, 200.0f};
		REQUIRE(Set(world, floor, "Size", floorSize));
		game::PropertyValue floorAt;
		floorAt.Type = ecs::PropertyType::Vector3;
		floorAt.Vector3 = {0.0f, -0.5f, 0.0f};
		REQUIRE(Set(world, floor, "Position", floorAt));

		// The crates share one Material, kept where the clients receive it.
		const ecs::Entity wood =
			world.CreateInstance(ecs::Classes::Find(core::Name("Material")), "CrateWood");
		REQUIRE(world.SetParent(wood, world.FindFirstRoot("ReplicatedStorage")));
		REQUIRE(SetText(world, wood, "ColorMap", "props/crate.atex"));
		game::PropertyValue worn;
		worn.Type = ecs::PropertyType::Reference;
		worn.Reference = wood;

		// One on each side of the spawn, so the camera faces one whichever
		// way the character spawned.
		const std::array<core::Vector3, 4> places{{{0, 1.5f, -7}, {0, 1.5f, 7}, {-7, 1.5f, 0}, {7, 1.5f, 0}}};
		for (const core::Vector3 &at : places) {
			const ecs::Entity crate =
				world.CreateInstance(ecs::Classes::Find(core::Name("MeshPart")), "Crate");
			REQUIRE(crate != ecs::NULL_ENTITY);
			REQUIRE(world.SetParent(crate, scene::WorkspaceOf(world)));
			REQUIRE(SetText(world, crate, "MeshId", "props/crate.amesh"));
			REQUIRE(Set(world, crate, "MaterialInstance", worn));
			game::PropertyValue anchored;
			anchored.Type = ecs::PropertyType::Bool;
			anchored.Bool = true;
			REQUIRE(Set(world, crate, "Anchored", anchored));
			game::PropertyValue size;
			size.Type = ecs::PropertyType::Vector3;
			size.Vector3 = {3.0f, 3.0f, 3.0f};
			REQUIRE(Set(world, crate, "Size", size));
			game::PropertyValue position;
			position.Type = ecs::PropertyType::Vector3;
			position.Vector3 = at;
			REQUIRE(Set(world, crate, "Position", position));
		}
	});
	const auto place = root / "place.agame";
	std::string saveError;
	REQUIRE(game::SaveGame(authored, core::Name("team test content"), place, saveError));

	// The exact team test arguments, with the host's store as the only source.
	auto reservation = net::MakeUdpTransport(0);
	REQUIRE(reservation);
	studio::TeamTestOffer offer;
	offer.State = studio::TeamTestState::Running;
	offer.Port = reservation->Local().Port;
	offer.Generation = 1;
	offer.Secret[0] = std::byte{7};
	std::memcpy(offer.Publisher.data(), publisher->Public().Value.data(), offer.Publisher.size());
	reservation->Close();
	reservation.reset();

	studio::TeamTestContent hosted;
	hosted.PublisherKey = publisher->Public().ToHex();
	delivery::Source source;
	source.Name = "host store";
	source.Kind = delivery::SourceKind::Directory;
	source.Location = store.string();
	hosted.Sources.push_back(source);

	// An empty settings file each, so a developer's own config cannot add a
	// source this test does not know about.
	const auto settings = root / "empty.ini";
	std::ofstream(settings).close();

	std::vector<std::string> serverArguments = studio::TeamTestServerArguments(place, offer, hosted);
	REQUIRE_FALSE(serverArguments.empty());
	serverArguments.insert(serverArguments.end(), {"--config", settings.string(), "--mcp-port", "-1"});
	parallel::Process server;
	REQUIRE(server.Start(serverProgram, serverArguments));

	// Listening once the port is taken, which is how the studio knows too.
	const auto ready = std::chrono::steady_clock::now() + std::chrono::seconds(30);
	while (net::MakeUdpTransport(offer.Port) != nullptr && std::chrono::steady_clock::now() < ready &&
		   server.Poll().Alive())
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
	REQUIRE(server.Poll().Alive());

	const auto capture = root / "client.bmp";
	std::vector<std::string> clientArguments{clientProgram.string()};
	for (const std::string &argument :
		 studio::TeamTestClientArguments(net::Endpoint::LoopbackIPv4(offer.Port), offer))
		clientArguments.push_back(argument);
	clientArguments.insert(
		clientArguments.end(),
		{"--headless",
		 "--frames",
		 "360",
		 "--max-fps",
		 "60",
		 "--width",
		 "320",
		 "--height",
		 "200",
		 "--capture",
		 capture.string(),
		 "--config",
		 settings.string(),
		 "--content-cache",
		 (root / "cache").string(),
		 "--mcp-port",
		 "-1"}
	);
	const parallel::CaptureResult run = parallel::Capture(clientArguments);
	server.RequestStop();
	(void)server.Wait();

	INFO(run.Output);
	REQUIRE(run.Started);
	CHECK(run.ExitCode == 0);
	CHECK(run.Output.find("did not verify") == std::string::npos);
	// Only the server had them: the catalogue came from it, and named both.
	CHECK(run.Output.find("catalogue from 'server' - 2 assets") != std::string::npos);

	// Both assets arrived through the server and were registered.
	std::smatch registered;
	const std::regex pattern(R"(content: (\d+) mesh\(es\), (\d+) texture\(s\))");
	REQUIRE(std::regex_search(run.Output, registered, pattern));
	CHECK(std::stoi(registered[1].str()) >= 1);
	CHECK(std::stoi(registered[2].str()) >= 1);

	// And drawn: the crate's texture is on screen.
	CHECK(MagentaPixels(capture) > 100);
}
