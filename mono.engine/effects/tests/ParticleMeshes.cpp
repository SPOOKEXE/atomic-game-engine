// Particles that are solid meshes: how a direction fits in sixteen bits, what the
// pool says about each one, and what an emitter keeps across a file.

#include "HostileRows.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/ecs/TypeDescriptor.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <string_view>

TEST_SUITE_ID("engine.effects.particle_meshes")

using engine::core::Name;
using engine::core::NumberRange;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::effects::EmitterSlot;
using engine::effects::PackDirection;
using engine::effects::ParticleEmitter;
using engine::effects::ParticleMesh;
using engine::effects::ParticleOrientation;
using engine::effects::ParticleSystem;
using engine::effects::UnpackDirection;

namespace {
	Entity MakeEmitter(Store &store) {
		engine::effects::RegisterEffectClasses();
		engine::effects::InstallParticles(store, 4096);
		engine::scene::PartDesc desc;
		desc.Simulated = false;
		const Entity part = engine::scene::MakePart(store, desc);
		const Entity emitter = store.CreateInstance(engine::ecs::Classes::Find(Name("ParticleEmitter")));
		store.SetParent(emitter, part);
		auto &settings = *store.GetMutable<ParticleEmitter>(emitter);
		settings.Rate = 60.0f;
		settings.Lifetime = NumberRange{10.0f, 10.0f};
		settings.Speed = NumberRange{4.0f, 4.0f};
		settings.SpreadAngle = {180.0f, 180.0f};
		return emitter;
	}

	void Frame(Store &store, float delta = 0.1f) {
		engine::scene::ResolveAttachments(store);
		engine::effects::RefreshEmitters(store);
		(void)engine::effects::StepParticles(store, delta);
	}

	template <typename Value>
	bool Write(Store &store, Entity entity, std::string_view name, const Value &value) {
		return store.SetProperty(entity, Name(name), &value, sizeof(value));
	}

	uint32_t CellBits(const Store &store, size_t row) {
		return store.Resource<ParticleSystem>()->Instances[row].RotationAndCell >> 16;
	}
}

TEST_CASE("a direction survives sixteen bits, straight up exactly", "[effects][particle-mesh]") {
	float worst = 1.0f;
	for (int latitude = -90; latitude <= 90; latitude += 3) {
		for (int longitude = 0; longitude < 360; longitude += 3) {
			const float up = static_cast<float>(latitude) * 0.0174532925f;
			const float around = static_cast<float>(longitude) * 0.0174532925f;
			const Vector3 direction{
				std::cos(up) * std::cos(around), std::sin(up), std::cos(up) * std::sin(around)
			};
			const uint32_t packed = PackDirection(direction * 37.0f);
			REQUIRE(packed <= 0xFFFFu);
			worst = std::min(worst, UnpackDirection(packed).Dot(direction));
		}
	}
	// About a degree and a half at the worst.
	CHECK(worst > std::cos(0.0262f));
	CHECK(UnpackDirection(PackDirection({0.0f, 5.0f, 0.0f})).Y == Catch::Approx(1.0f));
	CHECK(PackDirection({}) == PackDirection({0.0f, 1.0f, 0.0f}));
	CHECK(UnpackDirection(PackDirection({0.0f, -1.0f, 0.0f})).Y < -0.999f);
}

TEST_CASE(
	"a mesh particle keeps the attitude it was born with, or follows its velocity", "[effects][particle-mesh]"
) {
	Store store("effects_test");
	const Entity emitter = MakeEmitter(store);
	for (int tick = 0; tick < 5; tick++)
		Frame(store);
	const auto *system = store.Resource<ParticleSystem>();
	REQUIRE(system->Statistics.Live > 20);
	// A picture with one cell says cell zero.
	CHECK(CellBits(store, 0) == 0);
	const uint32_t slot = store.Get<EmitterSlot>(emitter)->Index;
	CHECK_FALSE(system->Blocks[slot].Solid);

	// Naming a mesh turns the same block solid; the ones born since have an attitude.
	store.ClearChanges();
	const uint64_t layout = system->LayoutRevision;
	REQUIRE(Write(store, emitter, "Mesh", Name("rock.amesh")));
	REQUIRE(store.Has<ParticleMesh>(emitter));
	Frame(store);
	CHECK(system->LayoutRevision > layout);
	REQUIRE(system->Blocks[slot].Solid);
	engine::effects::ClearParticles(store, emitter);
	for (int tick = 0; tick < 6; tick++)
		Frame(store);
	const size_t count = system->RuntimeStates[slot].Live;
	REQUIRE(count > 20);
	std::set<uint32_t> attitudes;
	for (size_t row = 0; row < count; row++)
		attitudes.insert(CellBits(store, row));
	CHECK(attitudes.size() > count * 9 / 10);
	const uint32_t first = CellBits(store, 0);
	store.GetMutable<ParticleEmitter>(emitter)->RotationSpeed = NumberRange{90.0f, 90.0f};
	Frame(store);
	Frame(store);
	CHECK(CellBits(store, 0) == first);

	// Along its velocity the bits are the velocity's, and change as it falls.
	store.ClearChanges();
	store.GetMutable<ParticleEmitter>(emitter)->Orientation = ParticleOrientation::VelocityParallel;
	store.GetMutable<ParticleEmitter>(emitter)->Acceleration = {0.0f, -30.0f, 0.0f};
	for (int tick = 0; tick < 8; tick++)
		Frame(store);
	REQUIRE(system->Blocks[slot].AlongVelocity);
	for (size_t row = 0; row < system->RuntimeStates[slot].Live; row++) {
		const Vector3 velocity = system->States[row].Velocity;
		REQUIRE(UnpackDirection(CellBits(store, row)).Dot(velocity.Unit()) > 0.999f);
	}

	// Without a mesh the direction is the picture's rotation instead.
	store.ClearChanges();
	REQUIRE(Write(store, emitter, "Mesh", Name{}));
	Frame(store);
	Frame(store);
	REQUIRE_FALSE(system->Blocks[slot].Solid);
	const uint32_t half = system->Instances[0].RotationAndCell & 0xFFFFu;
	CHECK(UnpackDirection(half).Dot(system->States[0].Velocity.Unit()) > 0.999f);
	CHECK(CellBits(store, 0) == 0);
}

TEST_CASE("a mesh's brightness is its glow and leaves its colour alone", "[effects][particle-mesh]") {
	ParticleEmitter emitter;
	emitter.Brightness = 0.25f;
	engine::effects::ParticleCurves picture, solid;
	engine::effects::SampleCurves(emitter, picture);
	engine::effects::SampleCurves(emitter, solid, true);
	CHECK(picture.Colour[0] != solid.Colour[0]);
	emitter.Brightness = 1.0f;
	engine::effects::SampleCurves(emitter, picture);
	CHECK(picture.Colour[0] == solid.Colour[0]);
}

TEST_CASE("mesh settings are properties of the emitter and cross a file", "[effects][particle-mesh]") {
	Store store("effects_test");
	const Entity emitter = MakeEmitter(store);
	// Reading one adds nothing, and says what a new mesh would have.
	float far = 0.0f;
	REQUIRE(store.GetProperty(emitter, Name("MeshFarDistance"), &far, sizeof(far)));
	CHECK(far == ParticleMesh{}.FarDistance);
	CHECK_FALSE(store.Has<ParticleMesh>(emitter));

	REQUIRE(Write(store, emitter, "Mesh", Name("rock.amesh")));
	REQUIRE(Write(store, emitter, "FarMesh", Name("pebble.amesh")));
	REQUIRE(Write(store, emitter, "MeshSpinAxis", Vector3{1.0f, 2.0f, 3.0f}));
	REQUIRE(Write(store, emitter, "MeshFarDistance", 12.0f));
	REQUIRE(Write(store, emitter, "MeshMaxDistance", -4.0f));
	REQUIRE(Write(store, emitter, "MeshRoughness", 7.0f));
	REQUIRE(Write(store, emitter, "MeshMetalness", 0.5f));
	REQUIRE(Write(store, emitter, "MeshCastShadow", false));
	CHECK_FALSE(Write(store, emitter, "MeshRoughness", std::nanf("")));
	const ParticleMesh mesh = *store.Get<ParticleMesh>(emitter);
	CHECK(mesh.Mesh == Name("rock.amesh"));
	CHECK(mesh.MaxDistance == 0.0f);
	CHECK(mesh.Roughness == 1.0f);

	const auto &type =
		engine::ecs::Components::Describe(engine::ecs::Components::Find(Name("effects.ParticleMesh")));
	engine::core::ByteWriter bytes, again;
	type.Write(bytes, &mesh, 1);
	ParticleMesh restored;
	engine::core::ByteReader reader(bytes.Bytes());
	type.Read(reader, &restored, 1);
	CHECK_FALSE(reader.Failed());
	CHECK(reader.Remaining() == 0);
	CHECK(restored.FarMesh == Name("pebble.amesh"));
	CHECK(restored.SpinAxis == Vector3{1.0f, 2.0f, 3.0f});
	CHECK(restored.FarDistance == 12.0f);
	CHECK(restored.Metalness == 0.5f);
	CHECK_FALSE(restored.CastShadow);
	type.Write(again, &restored, 1);
	CHECK(std::ranges::equal(bytes.Bytes(), again.Bytes()));
}

TEST_CASE("a particle mesh's row is held to what a script may set", "[effects][particle-mesh][hostile]") {
	engine::effects::testing::CheckHeldToSetters<ParticleMesh>(
		"ParticleEmitter",
		"effects.ParticleMesh",
		{{&ParticleMesh::FarDistance, "MeshFarDistance"},
		 {&ParticleMesh::MaxDistance, "MeshMaxDistance"},
		 {&ParticleMesh::Roughness, "MeshRoughness"},
		 {&ParticleMesh::Metalness, "MeshMetalness"}}
	);
	ParticleMesh hostile;
	hostile.SpinAxis = Vector3{std::nanf(""), 1.0f, std::numeric_limits<float>::infinity()};
	const Vector3 axis = engine::effects::testing::ThroughBytes("effects.ParticleMesh", hostile).SpinAxis;
	CHECK(axis == Vector3{0.0f, 1.0f, 0.0f});
}
