// What a script can ask about who carries a tag.
//
// **The failure this closes is a second list.** `Instance:AddTag` has existed
// since v0.9 and answers one direction only, so a scene that wanted "every
// door" kept its own table of them beside the tags - and that table is wrong
// the first time a door is destroyed, in a way nothing reports.
//
// What is pinned here is that there is **one** mechanism: a tag set from the
// service is the tag the instance reports and the other way round, both
// spellings reaching `scene::Tagging`. Plus the two answers this surface owes
// and Roblox does not state - a deterministic order for `GetTagged`, and an
// empty list rather than an error for a tag nothing has added yet.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Tagging.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.scripthost.collectionservice")
TEST_DEPENDS("engine.scene.tagging")

using engine::ecs::Store;
using engine::script::Language;
using engine::script::MakeRuntime;
using engine::script::Runtime;

namespace {
	// **Registered before the store exists**, for `MeshCatalogue`'s reason: a
	// resource id minted before the explicit registration lands takes the
	// compiler's spelling of the type and aborts when the real one arrives.
	Store Fresh(const char *name) {
		engine::scene::EnsureClassTree();
		engine::scene::RegisterSceneComponents();
		return Store(name);
	}

	void MustRun(Runtime &runtime, const char *source) {
		INFO(source);
		const bool ok = runtime.Run(source);
		INFO(runtime.LastError());
		REQUIRE(ok);
	}
}

TEST_CASE("the service and the instance tag one thing", "[scripting][collection]") {
	// **The whole point of the service being a view rather than a store.** Two
	// mechanisms would agree until the first time one of them was fixed, and a
	// scene mixing the spellings - which every real one does, because the
	// instance form is shorter when the instance is in hand - would see half
	// its doors.
	Store store = Fresh("collection_one_mechanism");
	const auto runtime = MakeRuntime(store, Language::Luau);
	REQUIRE(runtime != nullptr);

	MustRun(*runtime, R"(
		local part = Instance.new('Part')
		part.Parent = workspace

		assert(CollectionService:AddTag(part, 'door'), 'a part can carry a tag')
		assert(part:HasTag('door'), 'the instance sees what the service set')

		part:AddTag('hinge')
		assert(CollectionService:HasTag(part, 'hinge'), 'and the service sees what the instance set')
		assert(#CollectionService:GetTagged('hinge') == 1, 'from either side it is one tag')

		-- Sorted by text, so the answer does not depend on which was added
		-- first - 'hinge' was registered second and sorts second regardless.
		local tags = CollectionService:GetTags(part)
		assert(#tags == 2, 'both tags, got ' .. #tags)
		assert(tags[1] == 'door' and tags[2] == 'hinge', 'sorted by name')

		-- Any instance can carry tags, and both spellings agree about a
		-- container exactly as they do about a part.
		local folder = Instance.new('Folder')
		folder.Parent = workspace
		assert(CollectionService:AddTag(folder, 'door'), 'a container carries a tag')
		assert(folder:HasTag('door'), 'and says so from the other side too')
		folder:AddTag('lock')
		local folderTags = CollectionService:GetTags(folder)
		assert(#folderTags == 2 and folderTags[1] == 'door' and folderTags[2] == 'lock', 'so it lists both')
		assert(#CollectionService:GetTagged('door') == 2, 'the part and the folder')
	)");
}

TEST_CASE("GetTagged answers in world order", "[scripting][collection]") {
	// **The ordering rule, and the case that discriminates it.** `Anchored` is
	// a structural property - an anchored part carries no `RigidBody`, so it
	// sits in a different archetype - and the parts here alternate, so the
	// order `Store::Each` hands rows over is by table and interleaves. A scene
	// laying its doors out from this list would arrange itself differently the
	// moment somebody anchored one, which is the non-determinism sorting is
	// here to prevent.
	//
	// They are also tagged in reverse, so "the order they were tagged" is
	// ruled out as well.
	Store store = Fresh("collection_order");
	const auto runtime = MakeRuntime(store, Language::Luau);
	REQUIRE(runtime != nullptr);

	MustRun(*runtime, R"(
		local made = {}
		for index = 1, 6 do
			local part = Instance.new('Part')
			part.Name = 'p' .. index
			part.Anchored = index % 2 == 0
			part.Parent = workspace
			made[index] = part
		end

		for index = 4, 1, -1 do
			assert(CollectionService:AddTag(made[index], 'door'))
		end

		local doors = CollectionService:GetTagged('door')
		assert(#doors == 4, 'exactly the tagged ones, got ' .. #doors)
		for index = 1, 4 do
			assert(doors[index] == made[index], 'expected p' .. index .. ', got ' .. doors[index].Name)
		end

		-- The two that were never tagged are not in it, and the world holding
		-- them is not what decides.
		assert(not made[5]:HasTag('door') and not made[6]:HasTag('door'))
	)");
}

TEST_CASE("a tag nothing carries is an empty list", "[scripting][collection]") {
	// **Empty rather than an error, which departs from the ECS surface's rule
	// that a query naming an undeclared component raises.** A component is
	// declared by C++ and a typo can never become valid; a tag is created by
	// whichever `AddTag` names it first, so "nobody has added this yet" is an
	// ordinary state a script polling on `Heartbeat` sits in until another
	// script has run.
	//
	// And asking must not register it: a service that took the question as a
	// declaration would spend one of the world's thirty-two bits per typo.
	Store store = Fresh("collection_unknown");
	const auto runtime = MakeRuntime(store, Language::Luau);
	REQUIRE(runtime != nullptr);

	MustRun(*runtime, R"(
		assert(#CollectionService:GetAllTags() == 0, 'a fresh world has registered nothing')

		local part = Instance.new('Part')
		part.Parent = workspace
		assert(#CollectionService:GetTagged('nobody') == 0, 'nothing carries it')
		assert(CollectionService:HasTag(part, 'nobody') == false, 'and this does not either')
		assert(#CollectionService:GetTags(part) == 0, 'an untagged part lists nothing')

		assert(#CollectionService:GetAllTags() == 0, 'and asking registered no tag')
	)");

	// The C++ side of the same claim: asking did not even give the world a tag
	// table, which `TagsOf` would have done.
	CHECK(store.Resource<engine::scene::TagTable>() == nullptr);
}

TEST_CASE("a removed tag leaves the list and stays in the world", "[scripting][collection]") {
	// **Two answers that look inconsistent and are not.** `GetTagged` drops the
	// instance immediately, because that is a mask bit. `GetAllTags` keeps the
	// name, because `scene::RemoveTag` never frees a slot - only a full table
	// reclaims the slots of names nothing holds.
	Store store = Fresh("collection_remove");
	const auto runtime = MakeRuntime(store, Language::Luau);
	REQUIRE(runtime != nullptr);

	MustRun(*runtime, R"(
		local kept = Instance.new('Part')
		kept.Parent = workspace
		local dropped = Instance.new('Part')
		dropped.Parent = workspace

		-- Registered in this order so the sort has something to do: 'zebra'
		-- first, 'apple' second, and `GetAllTags` must still answer apple first.
		assert(CollectionService:AddTag(kept, 'zebra'))
		assert(CollectionService:AddTag(dropped, 'zebra'))
		assert(CollectionService:AddTag(kept, 'apple'))

		assert(CollectionService:RemoveTag(dropped, 'zebra'))
		assert(dropped:HasTag('zebra') == false, 'the instance agrees')

		local zebras = CollectionService:GetTagged('zebra')
		assert(#zebras == 1 and zebras[1] == kept, 'only the one still carrying it')

		local all = CollectionService:GetAllTags()
		assert(#all == 2, 'the name outlives the last carrier, got ' .. #all)
		assert(all[1] == 'apple' and all[2] == 'zebra', 'sorted by text, not by registration order')
	)");
}

TEST_CASE("a destroyed instance leaves the tag list", "[scripting][collection]") {
	// **The bug the scene-side list had.** A game holding its own table of
	// doors keeps a dead handle in it, and the failure surfaces later as a
	// property read on nothing. There is nothing to go stale here because the
	// answer is the rows themselves.
	Store store = Fresh("collection_destroy");
	const auto runtime = MakeRuntime(store, Language::Luau);
	REQUIRE(runtime != nullptr);

	MustRun(*runtime, R"(
		local doomed = Instance.new('Part')
		doomed.Parent = workspace
		local survivor = Instance.new('Part')
		survivor.Parent = workspace
		assert(CollectionService:AddTag(doomed, 'door'))
		assert(CollectionService:AddTag(survivor, 'door'))
		assert(#CollectionService:GetTagged('door') == 2)

		doomed:Destroy()

		local doors = CollectionService:GetTagged('door')
		assert(#doors == 1, 'the destroyed one is gone, got ' .. #doors)
		assert(doors[1] == survivor, 'and it is the other one')
	)");
}

TEST_CASE("tag signals fire at the barrier in both languages", "[scripting][collection]") {
	// One pump per language over one log, so the same script shape must hear
	// the same edges: the added and removed signals filtered by tag, and the
	// service's TagAdded for a name the world had not seen. What was heard is
	// kept on an attribute so the next chunk can read it; each JavaScript chunk
	// is a block because chunks share one global scope.
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		INFO((language == Language::Luau ? "Luau" : "JavaScript"));
		Store store = Fresh("collection_signals");
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);

		if (language == Language::Luau) {
			MustRun(*runtime, R"(
				workspace:SetAttribute('heard', '')
				local function note(text)
					local heard = workspace:GetAttribute('heard')
					workspace:SetAttribute('heard', heard == '' and text or heard .. ',' .. text)
				end
				CollectionService:GetInstanceAddedSignal('door'):Connect(function(instance) note('+' .. instance.Name) end)
				CollectionService:GetInstanceRemovedSignal('door'):Connect(function(instance) note('-' .. instance.Name) end)
				CollectionService:GetInstanceAddedSignal('other'):Connect(function() note('wrong tag') end)
				CollectionService.TagAdded:Connect(function(tag) note('tag ' .. tag) end)
				local part = Instance.new('Part')
				part.Name = 'Gate'
				part.Parent = workspace
				CollectionService:AddTag(part, 'door')
				part:AddTag('door')
				assert(workspace:GetAttribute('heard') == '', 'nothing fires before the barrier')
			)");
		} else {
			MustRun(*runtime, R"({
				workspace.SetAttribute('heard', '');
				const note = (text) => {
					const heard = workspace.GetAttribute('heard');
					workspace.SetAttribute('heard', heard === '' ? text : heard + ',' + text);
				};
				CollectionService.GetInstanceAddedSignal('door').Connect((instance) => note('+' + instance.Name));
				CollectionService.GetInstanceRemovedSignal('door').Connect((instance) => note('-' + instance.Name));
				CollectionService.GetInstanceAddedSignal('other').Connect(() => note('wrong tag'));
				CollectionService.TagAdded.Connect((tag) => note('tag ' + tag));
				const part = Instance.new('Part');
				part.Name = 'Gate';
				part.Parent = workspace;
				CollectionService.AddTag(part, 'door');
				part.AddTag('door');
				if (workspace.GetAttribute('heard') !== '') throw new Error('nothing fires before the barrier');
			})");
		}

		runtime->Heartbeat(1.0f / 60.0f);

		if (language == Language::Luau) {
			MustRun(*runtime, R"(
				local heard = workspace:GetAttribute('heard')
				assert(heard == 'tag door,+Gate', 'heard ' .. heard)
				CollectionService:RemoveTag(workspace.Gate, 'door')
				workspace:SetAttribute('heard', '')
			)");
		} else {
			MustRun(*runtime, R"({
				const heard = workspace.GetAttribute('heard');
				if (heard !== 'tag door,+Gate') throw new Error('heard ' + heard);
				CollectionService.RemoveTag(workspace.FindFirstChild('Gate'), 'door');
				workspace.SetAttribute('heard', '');
			})");
		}

		runtime->Heartbeat(1.0f / 60.0f);

		if (language == Language::Luau) {
			MustRun(*runtime, R"(
				local heard = workspace:GetAttribute('heard')
				assert(heard == '-Gate', 'heard ' .. heard)
			)");
		} else {
			MustRun(*runtime, R"({
				const heard = workspace.GetAttribute('heard');
				if (heard !== '-Gate') throw new Error('heard ' + heard);
			})");
		}
	}
}

TEST_CASE("a tagged clone is collected while it is in the tree", "[scripting][collection]") {
	Store store = Fresh("collection_clone");
	const auto runtime = MakeRuntime(store, Language::Luau);
	REQUIRE(runtime != nullptr);

	// The count after each edge says `GetTagged` agrees with the signals.
	MustRun(*runtime, R"(
		workspace:SetAttribute('heard', '')
		local function note(text)
			local count = #CollectionService:GetTagged('door')
			workspace:SetAttribute('heard', workspace:GetAttribute('heard') .. text .. count)
		end
		CollectionService:GetInstanceAddedSignal('door'):Connect(function(door) note('+' .. door.Name) end)
		CollectionService:GetInstanceRemovedSignal('door'):Connect(function(door) note('-' .. door.Name) end)
		local template = Instance.new('Part')
		template.Name = 'A'
		template:AddTag('door')
		local clone = template:Clone()
		clone.Name = 'B'
		note(clone:HasTag('door') and 'spare' or 'untagged')
		local ticks = 0
		RunService.Heartbeat:Connect(function()
			ticks += 1
			if ticks == 2 then clone.Parent = workspace end
			if ticks == 4 then clone.Parent = nil end
		end)
	)");
	for (int tick = 0; tick < 5; tick++)
		runtime->Heartbeat(1.0f / 60.0f);
	MustRun(*runtime, R"(
		local heard = workspace:GetAttribute('heard')
		assert(heard == 'spare0+B1-B0', 'heard ' .. heard)
	)");
}
