#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/AuthoredAffordance.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.scripthost.affordances")

using namespace engine;

namespace {
	ecs::Entity Tagged(ecs::Store &store, core::Vector3 centre, scene::AuthoredAffordance affordance) {
		scene::PartDesc desc;
		desc.Frame = core::CFrame(centre);
		desc.Size = core::Vector3{2.0f, 4.0f, 2.0f};
		desc.Simulated = false;
		const ecs::Entity part = scene::MakePart(store, desc);
		store.SetParent(part, scene::WorkspaceOf(store));
		store.Set<scene::AuthoredAffordance>(part, affordance);
		return part;
	}
}

TEST_CASE("scripts interact, find cover and hear Interacted by affordance id", "[script][affordance]") {
	scene::RegisterSceneClasses();
	for (const auto language : {script::Language::Luau, script::Language::JavaScript}) {
		CAPTURE(static_cast<int>(language));
		ecs::Store store("script.affordances");
		scene::InstallServices(store);
		const ecs::Entity workspace = scene::WorkspaceOf(store);
		const ecs::Entity model = scene::MakeCharacter(store, scene::CharacterDesc{});
		REQUIRE(store.SetParent(model, workspace));
		Tagged(
			store, {0, 2, 6}, {core::Name("door/front"), scene::AuthoredAffordanceKind::Interactable, true}
		);
		Tagged(
			store, {0, 2, 60}, {core::Name("door/far"), scene::AuthoredAffordanceKind::Interactable, true}
		);
		Tagged(store, {5, 2, 0}, {core::Name("cover/crate"), scene::AuthoredAffordanceKind::Cover, true});

		const auto runtime = script::MakeRuntime(store, language);
		const bool ran = runtime->Run(
			language == script::Language::Luau ? R"(
local affordances = game:GetService('AffordanceService')
local cadence = game:GetService('UpdateCadenceService')
local character = workspace:FindFirstChild('Character')
local door = affordances:FindAffordance('door/front')
assert(door ~= nil and affordances:FindAffordance('door/none') == nil)
assert(affordances:GetNearestInteractable(character).id == 'door/front')
assert(affordances:GetClimbing(character) == nil)
local cover = cadence:Cover(character, 20)
assert(#cover == 1 and cover[1].id == 'cover/crate' and cover[1].shields == false)
door.Interacted:Connect(function(event)
	assert(event.Id == 'door/front' and event.Character == character)
	workspace:SetAttribute('Opened', event.Id)
end)
assert(affordances:Interact(character, 'door/far') == 'out_of_range')
assert(affordances:Interact(character, 'cover/crate') == 'unknown_affordance')
assert(affordances:Interact(character, 'door/front') == 'interacted')
)"
											   : R"(
const affordances = game.GetService('AffordanceService');
const cadence = game.GetService('UpdateCadenceService');
const character = workspace.FindFirstChild('Character');
const door = affordances.FindAffordance('door/front');
if (!door || affordances.FindAffordance('door/none')) throw new Error('find');
if (affordances.GetNearestInteractable(character).id !== 'door/front') throw new Error('nearest');
if (affordances.GetClimbing(character) != null) throw new Error('climbing');
const cover = cadence.Cover(character, 20);
if (cover.length !== 1 || cover[0].id !== 'cover/crate' || cover[0].shields) throw new Error('cover');
door.Interacted.Connect((event) => {
	if (event.Id !== 'door/front' || event.Character.Name !== 'Character') throw new Error('event');
	workspace.SetAttribute('Opened', event.Id);
});
if (affordances.Interact(character, 'door/far') !== 'out_of_range') throw new Error('far');
if (affordances.Interact(character, 'cover/crate') !== 'unknown_affordance') throw new Error('kind');
if (affordances.Interact(character, 'door/front') !== 'interacted') throw new Error('interact');
)",
			"affordances"
		);
		INFO(runtime->LastError());
		REQUIRE(ran);
		REQUIRE(runtime->Heartbeat(1.0f / 60.0f));
		INFO(runtime->LastError());
		ecs::AttributeValue opened;
		REQUIRE(ecs::GetAttribute(store, workspace, core::Name("Opened"), opened));
		CHECK(opened.String == "door/front");
	}
}
