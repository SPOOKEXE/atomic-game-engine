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
#include <engine/scene/characters/Fidelity.hpp>
#include <engine/scene/characters/Intent.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <string>
#include <utility>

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

TEST_CASE("two scripts never drive one character as bots in both languages", "[scripting][characters]") {
	const Language language = GENERATE(Language::Luau, Language::JavaScript);
	INFO(static_cast<int>(language));
	engine::scene::RegisterSceneClasses();
	Store store("characterservice.twobots");
	engine::scene::InstallServices(store);
	const auto runtime = engine::script::MakeRuntime(store, language);
	REQUIRE(runtime != nullptr);

	const bool luau = language == Language::Luau;
	const std::string path = luau ? "bots.luau" : "bots.js";
	store.SetResource(engine::script::SourceCache{});
	store.ResourceMutable<engine::script::SourceCache>()->Set(
		engine::core::Name(path),
		luau ? R"(
local characters = game:GetService('CharacterService')
local guard = workspace:FindFirstChild('Guard') or characters:CreateCharacter({Name = 'Guard'})
local token = characters:AcquireDriver(guard, 'Bot')
workspace:SetAttribute(script.Name, token ~= nil)
if token then
	token = characters:AcquireDriver(guard, 'Bot')
	assert(characters:SetIntent(guard, token, Vector3.new(1, 0, 0), false), 'one script may ask again')
end
)"
			 : R"(
const characters = game.GetService('CharacterService');
const guard = workspace.FindFirstChild('Guard') ?? characters.CreateCharacter({Name: 'Guard'});
let token = characters.AcquireDriver(guard, 'Bot');
workspace.SetAttribute(script.Name, token != null);
if (token != null) {
	token = characters.AcquireDriver(guard, 'Bot');
	if (!characters.SetIntent(guard, token, Vector3.new(1, 0, 0), false)) throw new Error('one script may ask again');
}
)"
	);
	const Entity workspace = engine::scene::WorkspaceOf(store);
	const auto took = [&](const char *name) {
		const Entity script = engine::script::MakeScript(store, path, name, false);
		REQUIRE(store.SetParent(script, workspace));
		const bool ran = runtime->RunInstance(script);
		INFO(runtime->LastError());
		REQUIRE(ran);
		engine::ecs::AttributeValue value;
		REQUIRE(engine::ecs::GetAttribute(store, workspace, engine::core::Name(name), value));
		return std::pair{script, value.Bool};
	};
	const auto [first, firstTook] = took("First");
	CHECK(firstTook);
	CHECK_FALSE(took("Second").second);
	const Entity humanoid = store.Get<engine::scene::Character>(Named(store, "Guard"))->Humanoid;
	CHECK(engine::scene::CommandOf(store, humanoid).Move.X == Catch::Approx(1.0f));
	// A script that is gone gives the character up.
	store.DestroyInstance(first);
	CHECK(took("Third").second);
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

TEST_CASE(
	"a character's simulation tier is visible and steerable in both languages", "[scripting][characters]"
) {
	const Language language = GENERATE(Language::Luau, Language::JavaScript);
	INFO(static_cast<int>(language));
	engine::scene::RegisterSceneClasses();
	Store store("characterservice.fidelity");
	engine::scene::InstallServices(store);
	const auto runtime = engine::script::MakeRuntime(store, language);
	REQUIRE(runtime != nullptr);

	// The script sets the policy, then the tier pass runs before it reads back.
	const std::string setup = language == Language::Luau ? R"(
local characters = game:GetService('CharacterService')
local far = characters:CreateCharacter({Name = 'Far', CFrame = CFrame.new(70, 0, 0)})
characters:CreateCharacter({Name = 'Kept', CFrame = CFrame.new(400, 0, 0)})
assert(far.Humanoid.SimulationTier == 'Full', 'untiered reads Full')
local fidelity = characters:GetFidelity(far)
assert(fidelity.Tier == 'Full' and fidelity.Interval == 1, 'untiered reads Full at 1')
characters:SetFidelitySettings({ReducedDistance = 20, CoarseDistance = 40, DormantDistance = 80})
local settings = characters:GetFidelitySettings()
assert(settings.CoarseDistance == 40 and settings.Enabled == true, 'settings read back')
assert(not pcall(function() characters:SetFidelitySettings({CoarseDistance = 1}) end), 'distances ascend')
assert(not pcall(function() characters:SetFidelitySettings({Nearby = 1}) end), 'unknown names are refused')
characters:SetImportant(workspace.Kept, true)
assert(not pcall(function() far.Humanoid.SimulationTier = 'Full' end), 'read-only')
)"
														 : R"(
const characters = game.GetService('CharacterService');
const far = characters.CreateCharacter({Name: 'Far', CFrame: CFrame.new(70, 0, 0)});
characters.CreateCharacter({Name: 'Kept', CFrame: CFrame.new(400, 0, 0)});
if (far.FindFirstChild('Humanoid').SimulationTier !== 'Full') throw new Error('untiered reads Full');
const fidelity = characters.GetFidelity(far);
if (fidelity.Tier !== 'Full' || fidelity.Interval !== 1) throw new Error('untiered reads Full at 1');
characters.SetFidelitySettings({ReducedDistance: 20, CoarseDistance: 40, DormantDistance: 80});
const settings = characters.GetFidelitySettings();
if (settings.CoarseDistance !== 40 || settings.Enabled !== true) throw new Error('settings read back');
let refused = false;
try { characters.SetFidelitySettings({CoarseDistance: 1}); } catch (e) { refused = true; }
if (!refused) throw new Error('distances ascend');
characters.SetImportant(workspace.FindFirstChild('Kept'), true);
)";
	MustRun(*runtime, setup);

	// A viewer at the origin, as a possessed character.
	const Entity ada = engine::scene::AddPlayer(store, "Ada");
	const Entity body = engine::scene::MakeCharacter(store, engine::scene::CharacterDesc{});
	REQUIRE(engine::scene::AddRosterCharacter(store, ada, body));
	REQUIRE(engine::scene::SetActiveCharacter(store, ada, body));
	store.AdvanceTick(1.0f / 60.0f);
	(void)engine::scene::UpdateCharacterFidelity(store);

	const std::string check = language == Language::Luau ? R"(
local characters = game:GetService('CharacterService')
local far = workspace.Far
assert(far.Humanoid.SimulationTier == 'Coarse', far.Humanoid.SimulationTier)
local fidelity = characters:GetFidelity(far)
assert(fidelity.Tier == 'Coarse' and fidelity.Reason == 'Far' and fidelity.Interval == 4, fidelity.Reason)
assert(characters:GetFidelity(workspace.Kept).Reason == 'Important', 'important beats distance')
characters:Promote(far, 1)
)"
														 : R"({
// A block: the setup's names are still in scope.
const service = game.GetService('CharacterService');
const far = workspace.FindFirstChild('Far');
if (far.FindFirstChild('Humanoid').SimulationTier !== 'Coarse') throw new Error('coarse');
const tier = service.GetFidelity(far);
if (tier.Tier !== 'Coarse' || tier.Reason !== 'Far' || tier.Interval !== 4) throw new Error(tier.Reason);
if (service.GetFidelity(workspace.FindFirstChild('Kept')).Reason !== 'Important') throw new Error('important');
service.Promote(far, 1);
})";
	MustRun(*runtime, check);
	store.AdvanceTick(1.0f / 60.0f);
	(void)engine::scene::UpdateCharacterFidelity(store);
	const Entity far = Named(store, "Far");
	CHECK(
		engine::scene::FidelityOf(store, store.Get<engine::scene::Character>(far)->Humanoid)->Reason ==
		engine::scene::FidelityReason::Promoted
	);
}
