// A sound in a saved document, and the lengths a host reads from its content.

#include <engine/assets/AssetKind.hpp>
#include <engine/assets/ChunkStore.hpp>
#include <engine/assets/ContentHash.hpp>
#include <engine/assets/Manifest.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/game/SoundLengths.hpp>
#include <engine/scene/Sounds.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.game.sounds")
TEST_DEPENDS("engine.scene.sound")

using Catch::Approx;
using engine::core::Name;
using engine::ecs::Classes;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;

namespace fs = std::filesystem;

namespace {
	template <class T> bool Write(Store &store, Entity instance, const char *property, const T &value) {
		return store.SetProperty(instance, Name(property), &value, sizeof(T));
	}

	// Silent 8 kHz 16-bit mono.
	std::vector<std::byte> Wav(uint32_t frames) {
		std::vector<std::byte> bytes;
		const auto text = [&](std::string_view value) {
			for (const char letter : value)
				bytes.push_back(static_cast<std::byte>(letter));
		};
		const auto number = [&](uint32_t value, int size) {
			for (int at = 0; at < size; at++)
				bytes.push_back(static_cast<std::byte>(value >> (8 * at)));
		};
		text("RIFF");
		number(36 + frames * 2, 4);
		text("WAVEfmt ");
		number(16, 4);
		number(1, 2);
		number(1, 2);
		number(8000, 4);
		number(16000, 4);
		number(2, 2);
		number(16, 2);
		text("data");
		number(frames * 2, 4);
		bytes.resize(bytes.size() + frames * 2);
		return bytes;
	}

	struct Folder {
		fs::path Root = fs::temp_directory_path() / "atomic-sound-lengths";
		Folder() {
			fs::remove_all(Root);
			fs::create_directories(Root);
		}
		~Folder() {
			std::error_code ignored;
			fs::remove_all(Root, ignored);
		}
	};
}

TEST_CASE(
	"a saved sound keeps that it plays, its speed and its group, and not its position", "[game][sound]"
) {
	engine::game::RegisterGameClasses();
	Store source("sounds source");
	engine::scene::SoundLengths lengths;
	engine::scene::RecordSoundLength(lengths, Name("audio/theme.wav"), 30.0);
	engine::scene::PublishSoundLengths(source, lengths);

	const Entity folder = source.CreateInstance(Classes::Find(Name("Folder")), "Music");
	const Entity group = source.CreateInstance(Classes::Find(Name("SoundGroup")), "Level");
	const Entity sound = source.CreateInstance(Classes::Find(Name("Sound")), "Theme");
	REQUIRE(source.SetParent(group, folder));
	REQUIRE(source.SetParent(sound, folder));
	source.GetMutable<engine::scene::SoundGroup>(group)->Volume = 0.25f;
	REQUIRE(Write(source, sound, "SoundId", Name("audio/theme.wav")));
	REQUIRE(Write(source, sound, "SoundGroup", group));
	REQUIRE(Write(source, sound, "PlaybackSpeed", 2.0f));
	REQUIRE(engine::scene::PlaySound(source, sound));
	for (int tick = 0; tick < 8; tick++) {
		source.AdvanceTick(0.5f);
		engine::scene::AdvanceSounds(source);
	}
	REQUIRE(engine::scene::SoundPosition(source, sound) == Approx(8.0));

	const std::string document = engine::game::WriteInstanceDocument(source, folder);
	CHECK(document.find("TimePosition") == std::string::npos);

	Store target("sounds target");
	std::string error;
	const Entity copy = engine::game::ReadInstanceDocument(target, document, NULL_ENTITY, error);
	INFO(error);
	REQUIRE(target.Alive(copy));
	const Entity loaded = target.FindFirstChild(copy, "Theme");
	REQUIRE(loaded != NULL_ENTITY);
	CHECK(engine::scene::SoundPlaying(target, loaded));
	CHECK(engine::scene::SoundPosition(target, loaded) == 0.0);
	CHECK(engine::scene::HeardPlayback(target, loaded).Speed == 2.0f);
	const Entity level = engine::scene::HeardSound(target, loaded).Group;
	CHECK(level == target.FindFirstChild(copy, "Level"));
	CHECK(engine::scene::SoundGroupVolume(target, level) == 0.25f);
}

TEST_CASE("a host reads how long its published and packaged sounds are", "[game][sound]") {
	using namespace engine::assets;
	Folder folder;
	auto opened = ChunkStore::Open(folder.Root / "store", true);
	REQUIRE(opened.has_value());
	ChunkStore &store = *opened;
	Manifest manifest;
	const auto publish = [&](std::string name, AssetKind kind, const std::vector<std::byte> &bytes) {
		const ContentHash hash = Hasher::Of(bytes);
		REQUIRE(store.Write(hash, bytes));
		manifest.AddAsset(
			std::move(name), kind, {ChunkEntry{.Hash = hash, .Bytes = static_cast<uint32_t>(bytes.size())}}
		);
	};
	publish("music/theme.wav", AssetKind::Audio, Wav(12000));
	publish("music/broken.wav", AssetKind::Audio, std::vector<std::byte>(64));
	publish("mesh.amesh", AssetKind::Mesh, Wav(8000));

	const fs::path packaged = folder.Root / "audio";
	fs::create_directories(packaged);
	const std::vector<std::byte> step = Wav(2000);
	std::ofstream(packaged / "step.wav", std::ios::binary)
		.write(reinterpret_cast<const char *>(step.data()), static_cast<std::streamsize>(step.size()));

	engine::scene::SoundLengths lengths;
	CHECK(engine::game::AddSoundLengthsFrom(lengths, store, manifest) == 1);
	CHECK(engine::game::AddPackagedSoundLengths(lengths, packaged) == 1);
	CHECK(engine::game::AddPackagedSoundLengths(lengths, folder.Root / "absent") == 0);
	CHECK(lengths.Seconds.size() == 2);
	CHECK(lengths.Seconds.at(Name("music/theme.wav").Id()) == 1.5);
	CHECK(lengths.Seconds.at(Name("audio/step.wav").Id()) == 0.25);
}
