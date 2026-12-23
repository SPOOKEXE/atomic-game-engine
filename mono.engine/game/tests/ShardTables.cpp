// Tables a world has one of, in a split one: a tag keeps its name in every shard, whoever
// used it first, and the collision groups, surfaces and gravity of the home shard are
// those of all.

#include "ShardHalves.hpp"

#include <engine/ecs/Attributes.hpp>
#include <engine/physics/Query.hpp>
#include <engine/scene/CollisionGroups.hpp>
#include <engine/scene/Tagging.hpp>
#include <engine/scene/characters/CharacterHold.hpp>
#include <engine/scene/materials/SurfaceTable.hpp>
#include <engine/scene/streaming/ShardGhosts.hpp>
#include <engine/script/Instances.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <bit>
#include <functional>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.game.shardtables")
TEST_DEPENDS("engine.game.shardghosts")

using namespace shard_halves;

namespace {
	std::vector<std::string> TagsHere(Halves &town, size_t shard, Entity row) {
		return town.In(shard, [&](Store &store) {
			std::vector<std::string> names;
			if (const auto *tags = store.Get<scene::Tags>(row))
				for (const Name name : scene::TagsOf(store).Describe(tags->Mask))
					names.emplace_back(name.Text());
			std::ranges::sort(names);
			return names;
		});
	}

	std::string GroupHere(Halves &town, size_t shard, Entity row) {
		return town.In(shard, [&](Store &store) {
			const auto *collider = store.Get<scene::Collider>(row);
			if (collider == nullptr) return std::string("no collider");
			const auto &groups = scene::CollisionGroupsOf(store);
			const Name group = scene::CollisionGroupOf(store, *collider);
			if (collider->Mask != groups.MaskFor(groups.IndexOf(group))) return std::string("a wrong mask");
			return std::string(group.Text());
		});
	}

	void Put(Halves &town, size_t shard, Entity row, float x) {
		(void)town.In(shard, [&](Store &store) {
			store.Set(row, scene::Transform{CFrame(Vector3{x, 5.0f, 10.0f})});
			return true;
		});
	}

	bool Tag(Halves &town, size_t shard, Entity row, std::string_view name) {
		return town.In(shard, [&](Store &store) { return scene::AddTag(store, row, Name(name)); });
	}

	bool Owns(Halves &town, size_t shard, Entity row) {
		return town.In(shard, [&](Store &store) {
			return store.Alive(row) && store.ClassOf(row).IsValid() && !scene::IsGhost(store, row);
		});
	}
}

TEST_CASE("a tag and a collision group keep their names over a border", "[game][shards]") {
	Halves town([](Store &store) {
		(void)script::ScriptClass();
		(void)Block(store, "floor west", {-100.0f, 3.5f, 10.0f}, {200.0f, 1.0f, 40.0f}, true);
		(void)Block(store, "floor east", {100.0f, 3.5f, 10.0f}, {200.0f, 1.0f, 40.0f}, true);
		(void)Block(store, "west", {-100.0f, 4.5f, 10.0f}, {1.0f, 1.0f, 1.0f}, false);
		(void)Block(store, "west stays", {-90.0f, 5.0f, 10.0f}, {1.0f, 1.0f, 1.0f}, true);
		(void)Block(store, "east", {100.0f, 4.5f, 10.0f}, {1.0f, 1.0f, 1.0f}, false);
		(void)Block(store, "east stays", {90.0f, 5.0f, 10.0f}, {1.0f, 1.0f, 1.0f}, true);
		// A file's tag has one bit everywhere.
		(void)scene::AddTag(store, store.FindFirstChild(scene::WorkspaceOf(store), "west"), Name("Loaded"));
		const Entity folder = store.CreateInstance(Classes::Find(Name("Folder")), "Board");
		REQUIRE(store.SetParent(folder, store.FindFirstRoot("ReplicatedStorage")));
	});
	town.Tick(4);
	const Entity west = town.Find(0, "west"), east = town.Find(1, "east");
	const Entity board = town.In(0, [](Store &store) {
		return store.FindFirstChild(store.FindFirstRoot("ReplicatedStorage"), "Board");
	});

	// The first use is in another order in each shard, so no bit but the first means the
	// same in both.
	REQUIRE(Tag(town, 0, town.Find(0, "west stays"), "OnlyWest"));
	for (const char *name : {"Red", "Shared"})
		REQUIRE(Tag(town, 0, west, name));
	REQUIRE(Tag(town, 0, board, "Shared"));
	REQUIRE(Tag(town, 1, town.Find(1, "east stays"), "OnlyEast"));
	for (const char *name : {"Shared", "Blue"})
		REQUIRE(Tag(town, 1, east, name));
	const auto bits = [&](size_t shard, std::string_view name) {
		return town.In(shard, [&](Store &store) { return scene::TagsOf(store).Find(Name(name)); });
	};
	REQUIRE(bits(0, "Shared") != bits(1, "Shared"));
	// What a camera may see is named by the same bits.
	const Entity eye = town.In(0, [&](Store &store) {
		const Entity camera = store.CreateInstance(Classes::Find(Name("WorldCamera")), "eye");
		REQUIRE(store.SetParent(camera, west));
		store.GetMutable<scene::Camera>(camera)->ShowTags = scene::TagsOf(store).Find(Name("Shared"));
		store.GetMutable<scene::Camera>(camera)->HideTags = scene::TagsOf(store).Find(Name("Red"));
		return camera;
	});

	// The groups are made in the tick the crate leaves in, so it is there before them.
	(void)town.In(0, [&](Store &store) {
		using scene::CollisionGroupStatus;
		for (const char *group : {"Ghosts", "Walls"})
			REQUIRE(scene::RegisterCollisionGroup(store, group) == CollisionGroupStatus::Ok);
		REQUIRE(
			scene::SetCollisionGroupsCollidable(store, "Walls", "Default", false) == CollisionGroupStatus::Ok
		);
		Set(store, west, "CollisionGroup", Name("Walls"));
		return true;
	});
	Put(town, 0, west, 5.0f);
	for (int tick = 0; tick < 30 && !Owns(town, 1, west); tick++) {
		town.Tick();
		if (Owns(town, 1, west)) CHECK(GroupHere(town, 1, west) == "Walls");
	}
	REQUIRE(Owns(town, 1, west));
	(void)town.In(1, [&](Store &store) {
		Set(store, east, "CollisionGroup", Name("Ghosts"));
		return true;
	});
	Put(town, 1, east, -5.0f);
	town.Tick(12);
	REQUIRE(Owns(town, 0, east));

	const std::vector<std::string> wests{"Loaded", "Red", "Shared"}, easts{"Blue", "Shared"};
	// The real one, and the copy the other shard has of it.
	for (const size_t shard : {0u, 1u}) {
		INFO("shard " << shard);
		CHECK(TagsHere(town, shard, west) == wests);
		CHECK(TagsHere(town, shard, east) == easts);
		CHECK(TagsHere(town, shard, board) == std::vector<std::string>{"Shared"});
		CHECK(GroupHere(town, shard, west) == "Walls");
		CHECK(GroupHere(town, shard, east) == "Ghosts");
		CHECK(town.In(shard, [&](Store &store) {
			const auto *camera = store.Get<scene::Camera>(eye);
			return camera != nullptr && camera->ShowTags == scene::TagsOf(store).Find(Name("Shared")) &&
				   camera->HideTags == scene::TagsOf(store).Find(Name("Red"));
		}));
	}

	// Edits of a table reach what is over there, and what comes back has kept its name.
	(void)town.In(0, [&](Store &store) {
		REQUIRE(scene::RemoveCollisionGroup(store, "Ghosts") == scene::CollisionGroupStatus::Ok);
		REQUIRE(scene::RegisterCollisionGroup(store, "Later") == scene::CollisionGroupStatus::Ok);
		return true;
	});
	Put(town, 1, west, -5.0f);
	Put(town, 0, east, 5.0f);
	town.Tick(12);
	REQUIRE(Owns(town, 0, west));
	REQUIRE(Owns(town, 1, east));
	for (const size_t shard : {0u, 1u}) {
		INFO("shard " << shard);
		CHECK(TagsHere(town, shard, west) == wests);
		CHECK(TagsHere(town, shard, east) == easts);
		CHECK(GroupHere(town, shard, west) == "Walls");
		CHECK(GroupHere(town, shard, east) == "Default");
	}
}

TEST_CASE("a new collision group on the bit of an old one is not lost over a border", "[game][shards]") {
	Halves town([](Store &store) {
		(void)Block(store, "floor west", {-100.0f, 3.5f, 10.0f}, {200.0f, 1.0f, 40.0f}, true);
		(void)Block(store, "floor east", {100.0f, 3.5f, 10.0f}, {200.0f, 1.0f, 40.0f}, true);
		(void)Block(store, "crate", {-100.0f, 4.5f, 10.0f}, {1.0f, 1.0f, 1.0f}, false);
	});
	const auto edit = [&](const std::function<void(Store &)> &body) {
		(void)town.In(0, [&](Store &store) {
			body(store);
			return true;
		});
	};
	edit([](Store &store) {
		for (const char *group : {"Doors", "Old"})
			REQUIRE(scene::RegisterCollisionGroup(store, group) == scene::CollisionGroupStatus::Ok);
	});
	town.Tick(6);
	const Entity crate = town.Find(0, "crate");
	const auto held = [&](size_t shard) {
		return town.In(shard, [&](Store &store) {
			const auto *hold = store.Get<scene::CharacterHold>(crate);
			const auto &groups = scene::CollisionGroupsOf(store);
			if (hold == nullptr) return std::string("no hold");
			const Name group = groups.NameOf(static_cast<uint32_t>(std::countr_zero(hold->Layer.Bits)));
			if (hold->Mask != groups.MaskFor(groups.IndexOf(group))) return std::string("a wrong mask");
			return std::string(group.Text());
		});
	};

	// The other shard still knows the bit by its old name when the crate comes. What the
	// crate is to get back has the same bits.
	edit([&](Store &store) {
		REQUIRE(scene::RemoveCollisionGroup(store, "Old") == scene::CollisionGroupStatus::Ok);
		REQUIRE(scene::RegisterCollisionGroup(store, "New") == scene::CollisionGroupStatus::Ok);
		for (const char *other : {"New", "Doors"})
			REQUIRE(
				scene::SetCollisionGroupsCollidable(store, "New", other, false) ==
				scene::CollisionGroupStatus::Ok
			);
		Set(store, crate, "CollisionGroup", Name("New"));
		const auto *collider = store.Get<scene::Collider>(crate);
		scene::CharacterHold hold;
		hold.By = hold.Humanoid = crate;
		hold.Layer = collider->Layer;
		hold.Mask = collider->Mask;
		store.Set(crate, hold);
	});
	Put(town, 0, crate, 5.0f);
	for (int tick = 0; tick < 30 && !Owns(town, 1, crate); tick++)
		town.Tick();
	REQUIRE(Owns(town, 1, crate));
	CHECK(GroupHere(town, 1, crate) == "New");
	town.Tick(4);
	CHECK(GroupHere(town, 1, crate) == "New");
	CHECK(held(1) == "New");
	// It is on the bit the home shard gave it, and nothing is left of where it waited.
	const auto table = [&](size_t shard) {
		return town.In(shard, [](Store &store) { return scene::CollisionGroupsOf(store); });
	};
	CHECK(table(0) == table(1));
}

TEST_CASE("the world's tables are those of the home shard", "[game][shards][scripting]") {
	Halves town([](Store &store) {
		(void)script::ScriptClass();
		(void)Block(store, "east", {100.0f, 5.0f, 10.0f}, {1.0f, 1.0f, 1.0f}, true);
	});
	const auto run = [&](size_t shard, std::string_view source) {
		return town.In(shard, [&](Store &store) {
			script::RuntimeLimits limits;
			limits.Role = script::HostRole::OfServer();
			const auto runtime = script::MakeRuntime(store, script::Language::Luau, limits);
			const bool ran = runtime->Run(source);
			return ran ? std::string() : runtime->LastError();
		});
	};
	town.Tick(4);
	CHECK(run(0, R"(
local Physics = game:GetService("PhysicsService")
workspace.Gravity = 12
workspace.FallenPartsDestroyHeight = -77
workspace:SetAttribute("Round", 3)
Physics:RegisterCollisionGroup("Doors")
Physics:SetSurface("Ice", {Friction = 0.01})
Physics:SetDestructionLimits({FallenPieces = 9})
game:GetService("CharacterService"):SetFidelitySettings({ReducedDistance = 7})
)") == "");
	town.Tick(4);
	const char *const READ = R"(
local Physics = game:GetService("PhysicsService")
assert(math.abs(workspace.Gravity - 12) < 1e-4, "gravity " .. workspace.Gravity)
assert(workspace.FallenPartsDestroyHeight == -77, "height")
assert(workspace:GetAttribute("Round") == 3, "round")
assert(Physics:GetCollisionGroup("Doors") ~= nil, "group")
assert(math.abs(Physics:GetSurface("Ice").Friction - 0.01) < 1e-4, "surface")
assert(Physics:GetDestructionLimits().FallenPieces == 9, "limits")
assert(game:GetService("CharacterService"):GetFidelitySettings().ReducedDistance == 7, "fidelity")
)";
	CHECK(run(0, READ) == "");
	CHECK(run(1, READ) == "");
	// The other shard does not set them, and is told who does. A group that is there
	// already is no edit.
	CHECK(run(1, R"(
local Physics = game:GetService("PhysicsService")
Physics:RegisterCollisionGroup("Doors")
local function refused(what, body)
	local ok, why = pcall(body)
	assert(not ok and string.find(why, "'Town'", 1, true), what .. ": " .. tostring(why))
end
refused("group", function() Physics:RegisterCollisionGroup("Mine") end)
refused("collidable", function() Physics:CollisionGroupSetCollidable("Doors", "Default", false) end)
refused("surface", function() Physics:SetSurface("Mud", {Friction = 1}) end)
refused("limits", function() Physics:SetDestructionLimits({FallenPieces = 1}) end)
refused("fidelity", function() game:GetService("CharacterService"):SetFidelitySettings({ReducedDistance = 1}) end)
refused("gravity", function() workspace.Gravity = 1 end)
refused("attribute", function() workspace:SetAttribute("Round", 4) end)
Instance.new("Part").Parent = workspace
)") == "");
	town.Tick(2);
	CHECK(run(1, READ) == "");

	// What was written past the scripts is put right, as after a checkpoint that is older.
	(void)town.In(1, [](Store &store) {
		store.SetResource(scene::Gravity{{0.0f, -1.0f, 0.0f}});
		store.RemoveResource<scene::SurfaceTable>();
		(void)scene::RegisterCollisionGroup(store, "Astray");
		return true;
	});
	town.Tick(3);
	CHECK(run(1, READ) == "");
	CHECK(town.In(1, [](Store &store) {
		return scene::CollisionGroupsOf(store).IndexOf(Name("Astray")) == spatial::NO_GROUP;
	}));
}
