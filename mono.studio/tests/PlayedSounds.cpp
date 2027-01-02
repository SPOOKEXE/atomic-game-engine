#include "PlayedSounds.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Sounds.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

TEST_SUITE_ID("studio.played-sounds")
TEST_DEPENDS("client.sounds")
TEST_DEPENDS("studio.weather-audio")

using namespace engine;

namespace {
	// A second of 8 kHz 16-bit mono.
	std::vector<std::byte> Wav() {
		std::vector<std::byte> bytes;
		const auto text = [&](const char *value) {
			for (; *value != 0; value++)
				bytes.push_back(static_cast<std::byte>(*value));
		};
		const auto number = [&](uint32_t value, int size) {
			for (int at = 0; at < size; at++)
				bytes.push_back(static_cast<std::byte>(value >> (8 * at)));
		};
		text("RIFF");
		number(36 + 16000, 4);
		text("WAVEfmt ");
		number(16, 4);
		number(1, 2);
		number(1, 2);
		number(8000, 4);
		number(16000, 4);
		number(2, 2);
		number(16, 2);
		text("data");
		number(16000, 4);
		bytes.resize(bytes.size() + 16000, std::byte{0x10});
		return bytes;
	}

	ecs::Entity NewSound(ecs::Store &store) {
		const ecs::Entity sound = store.CreateInstance(ecs::Classes::Find(core::Name("Sound")), "Music");
		const core::Name clip("music/theme.wav");
		REQUIRE(store.SetProperty(sound, core::Name("SoundId"), &clip, sizeof(clip)));
		return sound;
	}
}

TEST_CASE("Studio plays the heard world's sounds and knows every world's lengths", "[sound][audio]") {
	scene::RegisterSceneClasses();
	studio::PlayedSounds sounds;
	CHECK(sounds.Add(core::Name("music/broken.wav"), std::vector<std::byte>(64)) == 0);
	REQUIRE(sounds.Add(core::Name("music/theme.wav"), Wav()) > 0);

	ecs::Store first("sounds.studio.first");
	ecs::Store second("sounds.studio.second");
	const ecs::Entity heard = NewSound(first);
	const ecs::Entity other = NewSound(second);
	sounds.Learn(first);
	sounds.Learn(second);
	CHECK(scene::SoundLength(first, heard) == 1.0);
	CHECK(scene::SoundLength(second, other) == 1.0);

	// A quiet world asks for no device.
	CHECK_FALSE(sounds.WantsDevice(first));
	REQUIRE(scene::PlaySound(first, heard));
	REQUIRE(scene::PlaySound(second, other));
	CHECK(sounds.WantsDevice(first));

	const std::unique_ptr<audio::Device> device(audio::OpenNullDevice({}));
	REQUIRE(device);
	// Turned a quarter to the left: what its right ear points at is -Z.
	const core::CFrame camera = core::CFrame::Angles(0.0f, 1.5707963f, 0.0f);
	sounds.Sync(first, *device, camera);
	device->Mixer().ApplyPending();
	CHECK(device->Mixer().Graph().Listener().RightZ < -0.99f);
	REQUIRE(sounds.Stages.at(first.Identity()).Find(heard) != nullptr);
	const audio::NodeId player = sounds.Stages.at(first.Identity()).Find(heard)->Player;
	CHECK(device->Mixer().Graph().Find(player) != nullptr);

	// The focus moves: the first world is taken down and the second plays.
	sounds.Sync(second, *device, {});
	device->Mixer().ApplyPending();
	CHECK_FALSE(sounds.Stages.contains(first.Identity()));
	CHECK(device->Mixer().Graph().Find(player) == nullptr);
	CHECK(sounds.Stages.at(second.Identity()).Find(other) != nullptr);

	sounds.Silence(device->Mixer());
	CHECK(sounds.Stages.empty());
}
