// The character surface, asserted with the same program in both languages:
// `CharacterService`'s factory, outfits and driver leases, `Humanoid:Move` and
// `Humanoid.Jump`, and the `Player` roster with its possession transaction.

#include <engine/core/Name.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/CharacterOutfits.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Intent.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <string>

TEST_SUITE_ID("engine.scripthost.characterservice")
TEST_DEPENDS("engine.scene.intent")

using engine::ecs::Entity;
using engine::ecs::Store;
using engine::script::Language;

namespace {
	void MustRun(engine::script::Runtime &runtime, const std::string &source) {
		INFO(source);
		const bool ok = runtime.Run(source.c_str());
		INFO(runtime.LastError());
		REQUIRE(ok);
	}

	Entity Named(const Store &store, const char *name) {
		return store.FindFirstChild(engine::scene::WorkspaceOf(store), name);
	}
}

TEST_CASE(
	"CharacterService builds, dresses and leases a character in both languages", "[scripting][characters]"
) {
	const Language language = GENERATE(Language::Luau, Language::JavaScript);
	INFO(static_cast<int>(language));
	engine::scene::RegisterSceneClasses();
	Store store("characterservice.factory");
	engine::scene::InstallServices(store);
	const auto runtime = engine::script::MakeRuntime(store, language);
	REQUIRE(runtime != nullptr);

	const std::string program = language == Language::Luau ? R"(
local characters = game:GetService('CharacterService')
local outfits = characters:GetOutfits()
assert(#outfits >= 6 and outfits[1] == 'Default', 'the built-in presets, Default first')

local guard = characters:CreateCharacter({Name = 'Guard', Outfit = 'Ranger', CFrame = CFrame.new(4, 0, 0)})
assert(guard.Name == 'Guard' and guard.Parent == workspace, 'named and parented to the workspace')
assert(characters:CreateCharacter().Parent == workspace, 'every option is optional')
assert(not pcall(function() characters:CreateCharacter({Outfit = 'Nobody'}) end), 'an unknown preset is refused')

assert(characters:GetDriver(guard) == 'None', 'built with no driver')
local token = characters:AcquireDriver(guard, 'Bot')
assert(type(token) == 'number', 'a bot takes the free character')
assert(characters:GetDriver(guard) == 'Bot')
assert(characters:AcquireDriver(guard, 'Script') == nil, 'another kind is refused while the bot holds it')
assert(not pcall(function() characters:AcquireDriver(guard, 'Player') end), 'a player lease is not for scripts')
assert(characters:SetIntent(guard, token, Vector3.new(1, 0, 0), false, Vector3.new(0, 0, -1)), 'the holder writes')
characters:ReleaseDriver(guard, token)
assert(characters:GetDriver(guard) == 'None')
assert(characters:SetIntent(guard, token, Vector3.new(1, 0, 0), false) == false, 'a released token is stale')

local scout = characters:CreateCharacter({Name = 'Scout'})
local humanoid = scout:FindFirstChild('Humanoid')
humanoid:Move(Vector3.new(0, 0, -1))
assert(characters:GetDriver(scout) == 'Script', 'Move takes a script lease when nobody drives')
humanoid.Jump = true
assert(humanoid.Jump == true, 'the jump is latched')
assert(not pcall(function() humanoid.MoveDirection = Vector3.new(1, 0, 0) end), 'MoveDirection is the step output')
)"
														   : R"(
const characters = game.GetService('CharacterService');
const outfits = characters.GetOutfits();
if (!(outfits.length >= 6 && outfits[0] === 'Default')) throw new Error('the built-in presets, Default first');

const guard = characters.CreateCharacter({Name: 'Guard', Outfit: 'Ranger', CFrame: CFrame.new(4, 0, 0)});
if (guard.Name !== 'Guard' || !guard.Parent.Equals(workspace)) throw new Error('named and parented');
if (!characters.CreateCharacter().Parent.Equals(workspace)) throw new Error('every option is optional');
let refused = false;
try { characters.CreateCharacter({Outfit: 'Nobody'}); } catch (e) { refused = true; }
if (!refused) throw new Error('an unknown preset is refused');

if (characters.GetDriver(guard) !== 'None') throw new Error('built with no driver');
const token = characters.AcquireDriver(guard, 'Bot');
if (typeof token !== 'number') throw new Error('a bot takes the free character');
if (characters.GetDriver(guard) !== 'Bot') throw new Error('bot holds it');
if (characters.AcquireDriver(guard, 'Script') != null) throw new Error('another kind is refused');
if (!characters.SetIntent(guard, token, Vector3.new(1, 0, 0), false, Vector3.new(0, 0, -1))) throw new Error('the holder writes');
characters.ReleaseDriver(guard, token);
if (characters.GetDriver(guard) !== 'None') throw new Error('released');
if (characters.SetIntent(guard, token, Vector3.new(1, 0, 0), false) !== false) throw new Error('a released token is stale');

const scout = characters.CreateCharacter({Name: 'Scout'});
const humanoid = scout.FindFirstChild('Humanoid');
humanoid.Move(Vector3.new(0, 0, -1));
if (characters.GetDriver(scout) !== 'Script') throw new Error('Move takes a script lease');
humanoid.Jump = true;
if (humanoid.Jump !== true) throw new Error('the jump is latched');
let readOnly = false;
try { humanoid.MoveDirection = Vector3.new(1, 0, 0); } catch (e) { readOnly = true; }
if (!readOnly) throw new Error('MoveDirection is the step output');
)";
	MustRun(*runtime, program);

	const Entity guard = Named(store, "Guard");
	REQUIRE(guard != engine::ecs::NULL_ENTITY);
	CHECK(store.Get<engine::scene::CharacterOutfit>(guard)->Preset == engine::core::Name("Ranger"));
	const Entity scout = Named(store, "Scout");
	REQUIRE(scout != engine::ecs::NULL_ENTITY);
	const auto command =
		engine::scene::CommandOf(store, store.Get<engine::scene::Character>(scout)->Humanoid);
	CHECK(command.Move.Z == Catch::Approx(-1.0f));
	CHECK(command.Jump);
}

TEST_CASE(
	"a player keeps a roster and swaps its active character in both languages", "[scripting][characters]"
) {
	const Language language = GENERATE(Language::Luau, Language::JavaScript);
	INFO(static_cast<int>(language));
	engine::scene::RegisterSceneClasses();
	Store store("characterservice.roster");
	engine::scene::InstallServices(store);
	const Entity ada = engine::scene::AddPlayer(store, "Ada", true);
	REQUIRE(ada != engine::ecs::NULL_ENTITY);
	const auto runtime = engine::script::MakeRuntime(store, language);
	REQUIRE(runtime != nullptr);

	const std::string program = language == Language::Luau ? R"(
local characters = game:GetService('CharacterService')
local ada = game:GetService('Players').LocalPlayer
ada.CharacterRosterChanged:Connect(function()
	workspace:SetAttribute('rosters', (workspace:GetAttribute('rosters') or 0) + 1)
end)
local body = ada:LoadCharacter()
local spare = characters:CreateCharacter({Name = 'Spare'})
assert(ada:AddCharacter(spare), 'a free character joins the roster')
assert(#ada:GetCharacters() == 2, 'two kept')
assert(ada:SetActiveCharacter(spare), 'possessed')
assert(ada.Character == spare, 'Player.Character is the active one')
assert(characters:GetDriver(spare) == 'Player' and characters:GetDriver(body) == 'None', 'the lease moved')
assert(ada:SetActiveCharacter(nil) and ada.Character == nil, 'nil possesses nothing')
ada.Character = body
assert(characters:GetDriver(body) == 'Player', 'the property runs the same transaction')
assert(ada:RemoveCharacter(spare) and #ada:GetCharacters() == 1, 'removed')
)"
														   : R"(
const characters = game.GetService('CharacterService');
const ada = game.GetService('Players').LocalPlayer;
ada.CharacterRosterChanged.Connect(function () {
	workspace.SetAttribute('rosters', (workspace.GetAttribute('rosters') || 0) + 1);
});
const body = ada.LoadCharacter();
const spare = characters.CreateCharacter({Name: 'Spare'});
if (!ada.AddCharacter(spare)) throw new Error('a free character joins the roster');
if (ada.GetCharacters().length !== 2) throw new Error('two kept');
if (!ada.SetActiveCharacter(spare)) throw new Error('possessed');
if (!ada.Character.Equals(spare)) throw new Error('Player.Character is the active one');
if (characters.GetDriver(spare) !== 'Player' || characters.GetDriver(body) !== 'None') throw new Error('the lease moved');
if (!ada.SetActiveCharacter(null) || ada.Character != null) throw new Error('null possesses nothing');
ada.Character = body;
if (characters.GetDriver(body) !== 'Player') throw new Error('the property runs the same transaction');
if (!ada.RemoveCharacter(spare) || ada.GetCharacters().length !== 1) throw new Error('removed');
)";
	MustRun(*runtime, program);
	REQUIRE(runtime->Heartbeat(1.0f / 60.0f));

	// Three roster changes: the spawn's entry, the spare joining, the spare leaving.
	engine::ecs::AttributeValue rosters;
	REQUIRE(
		engine::ecs::GetAttribute(
			store, engine::scene::WorkspaceOf(store), engine::core::Name("rosters"), rosters
		)
	);
	CHECK(rosters.Double == Catch::Approx(3.0));
	CHECK(engine::scene::RosterOf(store, ada).size() == 1);
}
