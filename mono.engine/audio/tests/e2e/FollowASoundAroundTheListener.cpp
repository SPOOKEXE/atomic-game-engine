#include "NullDeviceRig.hpp"

#include <engine/audio/Spatial.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <memory>
#include <vector>

// A placed sound follows the listener's ears: an emitter moved from one side
// to the other, onto the listener, and then left behind as the listener walks
// away. Commands cross the queue and land in the next block, as in a client.

TEST_SUITE_ID("engine.audio.e2e.followasoundaroundthelistener")
TEST_TIER("e2e")
TEST_DEPENDS("engine.audio.device")
TEST_DEPENDS("engine.audio.spatial")

using namespace engine::audio;
using namespace engine::audio::e2e;

TEST_CASE("an emitter is heard in the ear it is nearest and fades with distance", "[audio][e2e]") {
	std::unique_ptr<NullDevice> device = OpenRig();
	REQUIRE(device != nullptr);
	auto &mixer = device->Mixer();
	auto &queue = mixer.Commands();

	const NodeId player = queue.Allocate();
	const NodeId emitter = queue.Allocate();
	REQUIRE(queue.Post(AddNode(player, NodeKind::Player)));
	REQUIRE(queue.Post(AddNode(emitter, NodeKind::Emitter)));
	REQUIRE(queue.Post(Wire(player, emitter)));
	REQUIRE(queue.Post(Wire(emitter, mixer.Graph().Output())));
	REQUIRE(queue.Post(
		SetSound(player, std::make_shared<const SampleBuffer>(STEREO, std::vector<float>(4096 * 2, 1.0f)))
	));
	REQUIRE(queue.Post(Act(CommandKind::Play, player)));

	const auto place = [&](EmitterPlacement placement) {
		Command command = Act(CommandKind::SetPlacement, emitter);
		command.Placement = placement;
		REQUIRE(queue.Post(command));
		device->Advance(1);
		return device->LastBlock().Frame(0);
	};

	// The default listener faces -Z with +X to its right.
	const auto right = place(EmitterPlacement{.X = 3.0f, .Y = 0.0f, .Z = 0.0f});
	CHECK(right[1] > right[0]);
	const auto left = place(EmitterPlacement{.X = -3.0f, .Y = 0.0f, .Z = 0.0f});
	CHECK(left[0] > left[1]);

	// On top of the listener: centred and audible rather than a divide by
	// zero. Both ears go through the same pan, so they agree to rounding.
	const auto onTop = place(EmitterPlacement{.X = 0.0f, .Y = 0.0f, .Z = 0.0f});
	CHECK(std::isfinite(onTop[0]));
	CHECK(std::abs(onTop[0] - onTop[1]) < 1e-4f);
	CHECK(device->LastBlock().Peak() > 0.0f);

	// Walk the listener far off. The emitter has not moved, and past its
	// falloff it is exactly silent.
	Command moved;
	moved.Kind = CommandKind::SetListener;
	moved.Pose = ListenerPose{.X = 1000.0f};
	REQUIRE(queue.Post(moved));
	device->Advance(1);
	CHECK(device->LastBlock().Peak() == 0.0f);
}
