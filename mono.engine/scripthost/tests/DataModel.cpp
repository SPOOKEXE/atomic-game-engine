// `game` is safe to climb to: it answers what any instance does, in both
// languages, although no entity stands behind it.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>

TEST_SUITE_ID("engine.scripthost.datamodel")
TEST_DEPENDS("engine.script.instanceshim")
TEST_DEPENDS("engine.scene.services")

using engine::ecs::Store;
using engine::script::Language;
using engine::script::MakeRuntime;
using engine::script::Runtime;

namespace {
	// Runs a chunk, then enough beats for its signals and waits to arrive, then
	// a second chunk that checks what they left behind.
	void Play(Language language, const char *source, const char *after) {
		engine::scene::RegisterSceneClasses();
		Store store("datamodel");
		engine::scene::InstallServices(store);
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);
		const auto must = [&](bool ok) {
			INFO(runtime->LastError());
			REQUIRE(ok);
		};
		must(runtime->Run(source));
		for (int beat = 0; beat < 5; beat++) {
			store.AdvanceTick(1.0f / 60.0f);
			must(runtime->Heartbeat(1.0f / 60.0f));
		}
		must(runtime->Run(after));
	}
}

TEST_CASE("a Luau script climbs to game and calls what it calls anywhere", "[scripting][datamodel]") {
	Play(
		Language::Luau,
		R"(
		local model = Instance.new('Model', workspace)
		model.Name = 'Outer'
		local part = Instance.new('Part', Instance.new('Folder', model))
		model:SetAttribute('Level', 3)

		local steps, level = 0, nil
		local node = part
		while node do
			steps += 1
			level = level or node:GetAttribute('Level')
			assert(type(node:GetAttributes()) == 'table' and typeof(node) == 'Instance')
			assert(node.Name ~= '' and node.ClassName ~= '' and node:IsA('Instance'))
			assert(node:GetFullName() ~= '' and #node:GetChildren() >= 0 and #node:GetTags() == 0)
			assert(node:FindFirstChild('Missing', true) == nil and not node:HasTag('Missing'))
			node = node.Parent
		end
		assert(steps == 5 and level == 3, steps)

		local service = game:GetService('ReplicatedStorage')
		assert(service.Parent == game and game.Parent == nil and tostring(game) == game.Name)
		assert(({ [game] = true })[service.Parent], 'game is not one table key')
		assert(game:IsA('DataModel') and not game:IsA('Part'))
		assert(part:IsDescendantOf(game) and game:IsAncestorOf(part) and workspace:IsDescendantOf(game))
		assert(not game:IsDescendantOf(game) and not game:IsDescendantOf(workspace))
		assert(part:FindFirstAncestorOfClass('DataModel') == game)
		assert(part:FindFirstAncestorWhichIsA('DataModel') == game and part:FindFirstAncestor('Game') == game)
		assert(part:FindFirstAncestorWhichIsA('Instance') == part.Parent)
		assert(game:FindFirstAncestor('Game') == nil and game:FindFirstAncestorWhichIsA('Instance') == nil)
		assert(game:FindFirstChildWhichIsA('Workspace') == workspace and game:FindFirstChildOfClass('Part') == nil)
		assert(game:FindFirstChild('Outer') == nil and game:FindFirstChild('Outer', true) == model)
		assert(table.find(game:GetDescendants(), part) and table.find(game:GetChildren(), service))
		assert(game:WaitForChild('Lighting', 1) == game:GetService('Lighting'))
		assert(game.ReplicatedStorage == service)

		-- Loose and destroyed instances are under nothing.
		local loose = Instance.new('Part')
		assert(not loose:IsDescendantOf(game) and loose:FindFirstAncestorOfClass('DataModel') == nil)
		loose.Parent = game
		assert(loose.Parent == nil)
		local gone = Instance.new('Part', workspace)
		gone:Destroy()
		assert(not gone:IsDescendantOf(game))
		assert(not pcall(function() game.Name = 'Renamed' end))
		assert(not pcall(function() return game.Missing end))

		-- Attributes and signals of its own.
		assert(game:GetAttribute('Round') == nil and next(game:GetAttributes()) == nil)
		local function hear(name, value) workspace:SetAttribute(name, value) end
		game:GetAttributeChangedSignal('Round'):Connect(function() hear('attribute', true) end)
		game.Changed:Connect(function(name) hear('changed', name) end)
		game.DescendantAdded:Connect(function(added) hear('added', added == loose) end)
		game.DescendantRemoving:Connect(function(leaving)
			hear('removing', (workspace:GetAttribute('removing') or '') .. leaving.Name)
		end)
		for _, inert in { game.ChildAdded, game.ChildRemoved, game.AncestryChanged } do
			inert:Connect(function() error('a service moved') end):Disconnect()
		end
		game:SetAttribute('Round', 7)
		assert(game:GetAttribute('Round') == 7 and game:GetAttributes().Round == 7)

		-- Moving between services leaves game what it had.
		part.Name = 'Moved'
		part.Parent = service
		loose.Name = 'Arrived'
		loose.Parent = workspace
		model:Destroy()
		task.spawn(function() hear('waited', game:WaitForChild('Nobody', 0.02) == nil) end)
	)",
		R"(
		local heard = workspace:GetAttributes()
		assert(heard.attribute and heard.changed == 'Round', 'attribute signals')
		assert(heard.added, 'arrival')
		assert(heard.removing == 'OuterFolder', heard.removing)
		assert(heard.waited, 'wait')
		game:SetAttribute('Round', nil)
		assert(game:GetAttribute('Round') == nil and next(game:GetAttributes()) == nil)
	)"
	);
}

TEST_CASE("a JavaScript script climbs to game and calls what it calls anywhere", "[scripting][datamodel]") {
	Play(
		Language::JavaScript,
		R"(
		const must = (ok, what) => { if (!ok) throw new Error(what) }
		const refused = (body) => { try { body() } catch (_) { return true } return false }
		const model = Instance.new('Model', workspace)
		model.Name = 'Outer'
		const part = Instance.new('Part', Instance.new('Folder', model))
		model.SetAttribute('Level', 3)

		let steps = 0
		let level = null
		let node = part
		while (node) {
			steps++
			level = level ?? node.GetAttribute('Level')
			must(typeof node.GetAttributes() === 'object', 'attributes')
			must(node.Name !== '' && node.ClassName !== '' && node.IsA('Instance'), 'names')
			must(node.GetFullName() !== '' && node.GetChildren().length >= 0, 'reads')
			must(node.GetTags().length === 0 && !node.HasTag('Missing'), 'tags')
			must(node.FindFirstChild('Missing', true) === null, 'lookup')
			node = node.Parent
		}
		must(steps === 5 && level === 3, 'steps ' + steps)

		const service = game.GetService('ReplicatedStorage')
		must(service.Parent === game && game.Parent === null && game.Equals(service.Parent), 'identity')
		must(game.IsA('DataModel') && !game.IsA('Part'), 'IsA')
		must(part.IsDescendantOf(game) && game.IsAncestorOf(part) && workspace.IsDescendantOf(game), 'under')
		must(!game.IsDescendantOf(game) && !game.IsDescendantOf(workspace), 'above')
		must(part.FindFirstAncestorOfClass('DataModel') === game, 'ancestor of class')
		must(part.FindFirstAncestorWhichIsA('DataModel') === game, 'ancestor which is a')
		must(part.FindFirstAncestor('Game') === game && game.FindFirstAncestor('Game') === null, 'ancestor')
		must(game.FindFirstChildWhichIsA('Workspace').Equals(workspace), 'child which is a')
		must(game.FindFirstChildOfClass('Part') === null, 'child of class')
		must(game.FindFirstChild('Outer') === null && game.FindFirstChild('Outer', true).Equals(model), 'deep')
		must(game.GetDescendants().some((each) => each.Equals(part)), 'descendants')
		must(game.GetChildren().some((each) => each.Equals(service)), 'children')
		must(game.WaitForChild('Lighting', 1) !== null, 'wait')

		const loose = Instance.new('Part')
		must(!loose.IsDescendantOf(game) && loose.FindFirstAncestorOfClass('DataModel') === null, 'loose')
		loose.Parent = game
		must(loose.Parent === null, 'loose under game')

		must((game.GetAttribute('Round') ?? null) === null, 'unset')
		must(Object.keys(game.GetAttributes()).length === 0, 'empty')
		globalThis.heard = { removing: '' }
		game.GetAttributeChangedSignal('Round').Connect(() => { heard.attribute = true })
		game.Changed.Connect((name) => { heard.changed = name })
		game.DescendantAdded.Connect((added) => { heard.added = added })
		game.DescendantRemoving.Connect((leaving) => { heard.removing += leaving.Name })
		for (const inert of [game.ChildAdded, game.ChildRemoved, game.AncestryChanged]) {
			inert.Connect(() => { throw new Error('a service moved') }).Disconnect()
		}
		game.SetAttribute('Round', 7)
		must(game.GetAttribute('Round') === 7 && game.GetAttributes().Round === 7, 'attribute')

		part.Name = 'Moved'
		part.Parent = service
		loose.Name = 'Arrived'
		loose.Parent = workspace
		model.Destroy()
		must(refused(() => { model.Name = 'x'; model.Parent = workspace }) || !model.IsDescendantOf(game), 'gone')
	)",
		R"(
		if (!heard.attribute || heard.changed !== 'Round') throw new Error('attribute signals')
		if (!heard.added || heard.added.Name !== 'Arrived') throw new Error('arrival')
		if (heard.removing !== 'OuterFolder') throw new Error(heard.removing)
		game.SetAttribute('Round', null)
		if (Object.keys(game.GetAttributes()).length !== 0) throw new Error('removed')
	)"
	);
}

TEST_CASE("game's attributes are in a snapshot of the world", "[scripting][datamodel][snapshot]") {
	engine::scene::RegisterSceneClasses();
	Store world("datamodel.saved");
	const auto writer = MakeRuntime(world, Language::Luau);
	REQUIRE(writer != nullptr);
	REQUIRE(writer->Run(
		"game:SetAttribute('Round', 7) game:SetAttribute('Gone', 1) game:SetAttribute('Gone', "
		"nil)"
	));
	engine::core::ByteWriter bytes;
	REQUIRE(world.Save(bytes));

	Store restored("datamodel.restored");
	engine::core::ByteReader reader(bytes.Bytes());
	REQUIRE(restored.Load(reader));
	const auto runtime = MakeRuntime(restored, Language::JavaScript);
	REQUIRE(runtime != nullptr);
	const bool held = runtime->Run(
		"const all = game.GetAttributes();"
		"if (all.Round !== 7 || Object.keys(all).length !== 1) throw new Error(JSON.stringify(all))"
	);
	INFO(runtime->LastError());
	CHECK(held);
}
