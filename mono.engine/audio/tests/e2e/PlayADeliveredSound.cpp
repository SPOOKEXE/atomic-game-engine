#include "NullDeviceRig.hpp"

#include <engine/audio/Wav.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

// A sound an origin served plays from its bytes to the device: decoded,
// converted to the mixer's format, wired into a graph, played and finished.
// Every stage is unit tested apart; this is what proves they agree.

TEST_SUITE_ID("engine.audio.e2e.playadeliveredsound")
TEST_TIER("e2e")
TEST_DEPENDS("engine.audio.device")
TEST_DEPENDS("engine.audio.wav")

using namespace engine::audio;
using namespace engine::audio::e2e;

namespace {
	// A 16-bit mono `.wav` at 48 kHz, built in memory: the bytes a delivery
	// client hands over after fetching one.
	std::vector<std::byte> MonoWav(const std::vector<int16_t> &samples) {
		std::vector<std::byte> file;
		const auto put32 = [&file](uint32_t value) {
			for (int shift = 0; shift < 32; shift += 8) {
				file.push_back(static_cast<std::byte>((value >> shift) & 0xFF));
			}
		};
		const auto put16 = [&file](uint16_t value) {
			file.push_back(static_cast<std::byte>(value & 0xFF));
			file.push_back(static_cast<std::byte>((value >> 8) & 0xFF));
		};
		const auto tag = [&file](const char *text) {
			for (int index = 0; index < 4; ++index) {
				file.push_back(static_cast<std::byte>(text[index]));
			}
		};

		const auto dataBytes = static_cast<uint32_t>(samples.size() * sizeof(int16_t));
		tag("RIFF");
		put32(36 + dataBytes);
		tag("WAVE");
		tag("fmt ");
		put32(16);
		put16(1);
		put16(1);
		put32(48000);
		put32(48000u * 2u);
		put16(2);
		put16(16);
		tag("data");
		put32(dataBytes);
		for (const int16_t sample : samples) {
			put16(static_cast<uint16_t>(sample));
		}
		return file;
	}
}

TEST_CASE("a delivered wav plays through the device to its end", "[audio][e2e]") {
	std::unique_ptr<NullDevice> device = OpenRig();
	REQUIRE(device != nullptr);
	auto &mixer = device->Mixer();

	// Half scale and four blocks long, so the level and the end are checkable by eye.
	const auto decoded = DecodeWav(MonoWav(std::vector<int16_t>(BLOCK * 4, 16384)));
	REQUIRE(decoded.has_value());
	CHECK(decoded->Format().Channels == 1);

	// Mono fans out to both channels in the mixer's format.
	const auto sound = std::make_shared<const SampleBuffer>(decoded->ConvertTo(STEREO));
	REQUIRE(sound->Frames() == BLOCK * 4);

	const NodeId player = mixer.Commands().Allocate();
	REQUIRE(mixer.Commands().Post(AddNode(player, NodeKind::Player)));
	REQUIRE(mixer.Commands().Post(Wire(player, mixer.Graph().Output())));
	REQUIRE(mixer.Commands().Post(SetSound(player, sound)));

	// Wired and loaded but not playing yet: silence.
	device->Advance(1);
	CHECK(device->LastBlock().Peak() == 0.0f);

	REQUIRE(mixer.Commands().Post(Act(CommandKind::Play, player)));
	for (int block = 0; block < 4; ++block) {
		device->Advance(1);
		INFO("block " << block);
		CHECK(device->LastBlock().Frame(0)[0] == 0.5f);
		CHECK(device->LastBlock().Frame(0)[1] == 0.5f);
		CHECK(device->LastBlock().Frame(BLOCK - 1)[0] == 0.5f);
	}

	// The sound ran out: the player stops rather than repeating its last frame.
	device->Advance(1);
	CHECK(device->LastBlock().Peak() == 0.0f);
	REQUIRE(mixer.Graph().Find(player) != nullptr);
	CHECK_FALSE(mixer.Graph().Find(player)->Playing);
	CHECK(device->Rendered() == BLOCK * 6);
}
