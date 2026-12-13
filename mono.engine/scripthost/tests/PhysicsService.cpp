// `PhysicsService` configures a world's collision groups from both VMs.
//
// The same script runs in both, because the service is one surface both
// adapters install and a difference between them is the bug worth catching.

#include <engine/ecs/Store.hpp>
#include <engine/scene/CollisionGroups.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.scripthost.physicsservice")

using engine::core::Name;
using engine::ecs::Store;
using engine::script::Language;
using engine::script::MakeRuntime;

TEST_CASE("scripts create, configure and remove collision groups", "[scripting][physics]") {
	for (const auto language : {Language::Luau, Language::JavaScript}) {
		engine::scene::RegisterSceneClasses();
		Store store("physicsservice.groups");
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);

		const char *source = language == Language::Luau ? R"(
local PhysicsService = game:GetService('PhysicsService')
assert(PhysicsService.CollisionGroupCount == 1, 'a new world holds Default alone')
PhysicsService:RegisterCollisionGroup('Players')
PhysicsService:RegisterCollisionGroup('Players')
PhysicsService:RegisterCollisionGroup('Projectiles')
PhysicsService:CollisionGroupSetCollidable('Players', 'Projectiles', false)
assert(PhysicsService.CollisionGroupCount == 3, 'wrong count')
assert(not PhysicsService:CollisionGroupsAreCollidable('Projectiles', 'Players'), 'not symmetric')
assert(PhysicsService:CollisionGroupsAreCollidable('Players', 'Default'), 'a new group should meet Default')

local part = Instance.new('Part')
part.Name = 'Arrow'
part.CollisionGroup = 'Projectiles'
part.Parent = workspace

local players = PhysicsService:GetCollisionGroup('Players')
assert(players.Name == 'Players', 'wrong name')
assert(#players.CollidesWith == 2, 'Players should meet Default and itself')
assert(not table.find(players.CollidesWith, 'Projectiles'), 'Players should not meet Projectiles')
assert(PhysicsService:GetCollisionGroup('Missing') == nil, 'an unknown group was found')

PhysicsService:RenameCollisionGroup('Projectiles', 'Arrows')
assert(part.CollisionGroup == 'Arrows', 'a rename should carry its parts')
PhysicsService:UnregisterCollisionGroup('Arrows')
assert(part.CollisionGroup == 'Default', 'removal should move parts to Default')

local all = PhysicsService:GetCollisionGroups()
assert(#all == 2 and all[1].Name == 'Default', 'Default is not first')

for index = 1, 30 do PhysicsService:RegisterCollisionGroup('Group' .. index) end
local function refused(text, body)
	local ok, message = pcall(body)
	assert(not ok and string.find(message, text, 1, true), `{text}: {message}`)
end
refused('all 32 collision groups', function() PhysicsService:RegisterCollisionGroup('One too many') end)
refused('Default collision group', function() PhysicsService:UnregisterCollisionGroup('Default') end)
refused('no collision group', function() PhysicsService:CollisionGroupSetCollidable('Players', 'Typo', false) end)
refused('already has that name', function() PhysicsService:RenameCollisionGroup('Players', 'Group1') end)
refused('1 to 100 characters', function() PhysicsService:RegisterCollisionGroup('') end)
assert(not pcall(function() PhysicsService.CollisionGroupCount = 9 end), 'the count was writable')
)"
														: R"(
const PhysicsService = game.GetService('PhysicsService');
const check = (ok, text) => { if (!ok) throw new Error(text); };
check(PhysicsService.CollisionGroupCount === 1, 'a new world holds Default alone');
PhysicsService.RegisterCollisionGroup('Players');
PhysicsService.RegisterCollisionGroup('Players');
PhysicsService.RegisterCollisionGroup('Projectiles');
PhysicsService.CollisionGroupSetCollidable('Players', 'Projectiles', false);
check(PhysicsService.CollisionGroupCount === 3, 'wrong count');
check(!PhysicsService.CollisionGroupsAreCollidable('Projectiles', 'Players'), 'not symmetric');
check(PhysicsService.CollisionGroupsAreCollidable('Players', 'Default'), 'a new group should meet Default');

const part = Instance.new('Part');
part.Name = 'Arrow';
part.CollisionGroup = 'Projectiles';
part.Parent = workspace;

const players = PhysicsService.GetCollisionGroup('Players');
check(players.Name === 'Players', 'wrong name');
check(players.CollidesWith.length === 2, 'Players should meet Default and itself');
check(!players.CollidesWith.includes('Projectiles'), 'Players should not meet Projectiles');
check(PhysicsService.GetCollisionGroup('Missing') == null, 'an unknown group was found');

PhysicsService.RenameCollisionGroup('Projectiles', 'Arrows');
check(part.CollisionGroup === 'Arrows', 'a rename should carry its parts');
PhysicsService.UnregisterCollisionGroup('Arrows');
check(part.CollisionGroup === 'Default', 'removal should move parts to Default');

const all = PhysicsService.GetCollisionGroups();
check(all.length === 2 && all[0].Name === 'Default', 'Default is not first');

for (let index = 1; index <= 30; index++) PhysicsService.RegisterCollisionGroup('Group' + index);
const refused = (text, body) => {
	let message = '';
	try { body(); } catch (error) { message = String(error); }
	check(message.includes(text), text + ': ' + message);
};
refused('all 32 collision groups', () => PhysicsService.RegisterCollisionGroup('One too many'));
refused('Default collision group', () => PhysicsService.UnregisterCollisionGroup('Default'));
refused('no collision group', () => PhysicsService.CollisionGroupSetCollidable('Players', 'Typo', false));
refused('already has that name', () => PhysicsService.RenameCollisionGroup('Players', 'Group1'));
refused('1 to 100 characters', () => PhysicsService.RegisterCollisionGroup(''));
refused('', () => { PhysicsService.CollisionGroupCount = 9; });
)";
		INFO(source);
		const bool ok = runtime->Run(source);
		INFO(runtime->LastError());
		CHECK(ok);
		CHECK(engine::scene::CollisionGroupsOf(store).Count() == 32);

		// A replica's table is the server's.
		store.SetAdoptOnly(true);
		CHECK_FALSE(runtime->Run(
			language == Language::Luau
				? "game:GetService('PhysicsService'):UnregisterCollisionGroup('Group1')"
				: "game.GetService('PhysicsService').UnregisterCollisionGroup('Group1');"
		));
		CHECK(runtime->LastError().find("set by the server") != std::string::npos);
	}
}
