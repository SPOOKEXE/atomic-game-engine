#include <engine/audio/Sample.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Process.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <client/MemorySources.hpp>
#include <client/Sounds.hpp>
#include <client/Videos.hpp>
#include <memory>
#include <string_view>
#include <vector>

TEST_SUITE_ID("client.memorysources")
TEST_DEPENDS("engine.core.memorygraph")

using namespace engine;
using core::ProfileCategory;

TEST_CASE("the memory of worlds, scripts and media is told by who holds it", "[client][memory]") {
	scene::RegisterSceneClasses();
	ecs::Store store("memory");
	std::vector<core::MemoryRow> rows;
	// A world without physics.
	client::AddWorldMemory(store, "empty", rows);
	const auto read = [&](bool precise) { return core::BuildMemoryReading("test", 0, rows, precise); };
	CHECK(read(true).SystemBytes(ProfileCategory::Physics) == 0);

	rows.clear();
	for (int index = 0; index < 300; index++) {
		scene::PartDesc part;
		part.Frame.Position = {static_cast<float>(index) * 3.0f, 0.0f, 0.0f};
		REQUIRE(scene::MakePart(store, part) != ecs::NULL_ENTITY);
	}
	ecs::Scheduler scheduler;
	physics::RegisterPhysicsSystems(scheduler);
	physics::PreparePhysicsWorld(store);
	for (int tick = 0; tick < 3; tick++)
		scheduler.Tick(store, 1.0f / 60.0f);

	client::AddWorldMemory(store, "yard", rows);
	core::MemoryReading reading = read(true);
	CHECK(reading.SystemBytes(ProfileCategory::ECS) == store.ResidentStorageBytes());
	REQUIRE(physics::HasPhysicsWorld(store));
	const auto held = store.Resource<physics::PhysicsWorld>()->MemoryStats().Total();
	CHECK(held.RetainedBytes > 0);
	CHECK(reading.SystemBytes(ProfileCategory::Physics) == held.RetainedBytes);
	bool component = false;
	for (const core::MemoryNode &node : reading.Nodes)
		component |= node.Name == "scene.Transform" && node.Count >= 300 && node.Bytes > 0;
	CHECK(component);

	// A script that holds a megabyte more.
	const auto runtime = script::MakeRuntime(store, script::Language::Luau);
	REQUIRE(runtime != nullptr);
	client::AddScriptMemory(*runtime, "yard", rows);
	const uint64_t idle = read(false).SystemBytes(ProfileCategory::Script);
	CHECK(idle > 0);
	const bool ran =
		runtime->Run("local kept = buffer.create(1024 * 1024) task.delay(1000, function() return kept end)");
	INFO(runtime->LastError());
	REQUIRE(ran);
	client::AddScriptMemory(*runtime, "yard after", rows);
	CHECK(read(false).SystemBytes(ProfileCategory::Script) >= 2 * idle + 1024 * 1024);

	client::SoundCatalogue sounds;
	const std::vector<float> samples(48000, 0.25f);
	const auto tone = std::make_shared<const audio::SampleBuffer>(audio::AudioFormat{}, samples);
	REQUIRE(sounds.Add(core::Name("audio/tone.wav"), tone));
	CHECK(sounds.HeldBytes() == tone->Data().size_bytes());
	client::AddSoundMemory(sounds, rows);
	client::AddVideoMemory(client::VideoCatalogue(), rows);
	CHECK(read(false).SystemBytes(ProfileCategory::Audio) == sounds.HeldBytes());
	// One a voice still plays is held although it has no name any more.
	auto playing = sounds.Find(core::Name("audio/tone.wav"));
	REQUIRE(sounds.Remove(core::Name("audio/tone.wav")));
	CHECK(sounds.HeldBytes() == tone->Data().size_bytes());

	// Against the process, which holds more than anybody says.
	reading = client::ReadCpuMemory("test", {}, false);
	CHECK(reading.TotalBytes() >= reading.CountedBytes());
	CHECK(reading.TotalBytes() > 1024 * 1024);
	CHECK((reading.CountedBytes() > 0) == client::HeapTagsCountAll());
}
