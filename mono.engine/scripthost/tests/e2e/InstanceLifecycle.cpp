// A script spawns a crate with a lid and a hinge, moves it a stud a frame until
// it reaches a shelf, reparents it onto the shelf and destroys it.
//
// Along the way: the tree queries on a detached subtree, a clone, the tree
// signals delivered at the barrier, `DescendantRemoving` fired while the
// leaving instance is still there, a `ChildRemoved` handler reading the name of
// a child destroyed before the barrier, a Heartbeat connection that disconnects
// itself, and a destroy that takes the listeners with the rows. The same
// scenario runs in both languages, because a method or signal one VM has and
// the other lacks is a game that breaks when somebody switches.

#include "ScriptWorld.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <string>

TEST_SUITE_ID("engine.scripthost.e2e.instancelifecycle")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scripthost.scripting")
TEST_DEPENDS("engine.scene.part")

using engine::ecs::Entity;
using engine::ecs::Store;
using engine::script::Language;
using namespace engine::scripthost::e2e;

namespace {
	// The three chunks of the scenario in one language.
	struct Scenario {
		Language Which;
		const char *Spawn;
		const char *Move;
		const char *Destroy;
	};

	const Scenario LUAU{
		Language::Luau,
		R"(
			local shelf = Instance.new('Part', workspace)
			shelf.Name = 'Shelf'
			shelf.ChildAdded:Connect(function(child) note('shelf+' .. child.Name) end)
			shelf.ChildRemoved:Connect(function(child)
				note('shelf-removed:' .. child.Name .. (child.Parent == nil and ':nil' or ':set'))
			end)
			workspace.DescendantRemoving:Connect(function(leaving)
				local intact = leaving:IsDescendantOf(workspace) and leaving.Parent ~= nil
				note((intact and 'removing:' or 'gone:') .. leaving.Name)
			end)
			workspace.DescendantAdded:Connect(function(added) note('added:' .. added.Name) end)
			shelf.DescendantAdded:Connect(function(added) note('shelf-added:' .. added.Name) end)

			local crate = Instance.new('Part')
			crate.Name = 'Crate'
			local lid = Instance.new('Part', crate)
			lid.Name = 'Lid'
			local hinge = Instance.new('Part', lid)
			hinge.Name = 'Hinge'
			local decoy = Instance.new('Part', crate)
			decoy.Name = 'Size'

			assert(crate.Parent == nil, 'a new instance arrived parented')
			assert(lid.Parent == crate, 'the parent argument did not take')
			assert(crate:FindFirstChild('Lid') == lid, 'FindFirstChild missed')
			assert(crate:FindFirstChild('Hinge') == nil, 'a grandchild is not a child')
			assert(crate:FindFirstChild('Hinge', true) == hinge, 'the recursive flag did nothing')
			assert(#crate:GetChildren() == 2, 'GetChildren counted wrong')

			local names = {}
			for _, descendant in ipairs(crate:GetDescendants()) do table.insert(names, descendant.Name) end
			assert(table.concat(names, ',') == 'Lid,Hinge,Size', 'not depth first: ' .. table.concat(names, ','))

			-- A child named like a property does not shadow it.
			assert(typeof(crate.Size) == 'Vector3', 'a child shadowed a property')
			assert(crate:FindFirstChild('Size') == decoy, 'the decoy is unreachable')

			assert(hinge:IsDescendantOf(crate), 'IsDescendantOf said no')
			assert(hinge:IsA('Part') and hinge:IsA('BasePart') and hinge:IsA('Instance'), 'IsA lost a base')
			assert(not hinge:IsA('Camera') and not hinge:IsA('Nonexistent'), 'IsA matched a stranger')
			assert(hinge:FindFirstAncestor('Crate') == crate, 'FindFirstAncestor missed')
			assert(hinge:FindFirstAncestor('Hinge') == nil, 'an instance is its own ancestor')
			assert(hinge:FindFirstAncestorOfClass('Part') == lid, 'the nearest ancestor lost')
			assert(crate:FindFirstChildOfClass('Part') == lid, 'OfClass missed the exact class')
			assert(crate:FindFirstChildOfClass('BasePart') == nil, 'OfClass matched a base class')
			assert(crate:FindFirstChildWhichIsA('BasePart') == lid, 'WhichIsA missed a derived class')

			local copy = crate:Clone()
			assert(copy ~= crate and copy.Parent == nil, 'a clone is not a detached copy')
			assert(#copy:GetDescendants() == 3, 'a clone lost its descendants')

			crate.Parent = workspace
			assert(workspace.Crate == crate, 'a child is not reachable by name')
			assert(hinge:GetFullName() == 'Workspace.Crate.Lid.Hinge', hinge:GetFullName())
		)",
		R"(
			local crate = workspace.Crate
			local hinge = crate:FindFirstChild('Hinge', true)
			hinge.AncestryChanged:Connect(function() note('hinge-ancestry') end)
			hinge.Changed:Connect(function() end)

			local step
			step = game:GetService('RunService').Heartbeat:Connect(function()
				crate.Position = crate.Position + Vector3.new(1, 0, 0)
				if crate.Position.X >= 3 then
					step:Disconnect()
					crate.Parent = workspace.Shelf
				end
			end)
		)",
		"workspace.Shelf.Crate:Destroy()",
	};

	const Scenario JAVASCRIPT{
		Language::JavaScript,
		R"(
			const shelf = Instance.new('Part', workspace);
			shelf.Name = 'Shelf';
			shelf.ChildAdded.Connect((child) => note('shelf+' + child.Name));
			shelf.ChildRemoved.Connect((child) =>
				note('shelf-removed:' + child.Name + (child.Parent === null ? ':nil' : ':set'))
			);
			workspace.DescendantRemoving.Connect((leaving) => {
				const intact = leaving.IsDescendantOf(workspace) && leaving.Parent !== null;
				note((intact ? 'removing:' : 'gone:') + leaving.Name);
			});
			workspace.DescendantAdded.Connect((added) => note('added:' + added.Name));
			shelf.DescendantAdded.Connect((added) => note('shelf-added:' + added.Name));

			const crate = Instance.new('Part');
			crate.Name = 'Crate';
			const lid = Instance.new('Part', crate);
			lid.Name = 'Lid';
			const hinge = Instance.new('Part', lid);
			hinge.Name = 'Hinge';
			const decoy = Instance.new('Part', crate);
			decoy.Name = 'Size';

			// Each read mints a fresh wrapper, so identity is compared by path.
			const path = (found) => found === null ? null : found.GetFullName();
			const check = (ok, what) => { if (!ok) throw new Error(what); };

			check(crate.Parent === null, 'a new instance arrived parented');
			check(path(lid.Parent) === 'Crate', 'the parent argument did not take');
			check(path(crate.FindFirstChild('Lid')) === 'Crate.Lid', 'FindFirstChild missed');
			check(crate.FindFirstChild('Hinge') === null, 'a grandchild is not a child');
			check(path(crate.FindFirstChild('Hinge', true)) === 'Crate.Lid.Hinge', 'the recursive flag did nothing');
			check(crate.GetChildren().length === 2, 'GetChildren counted wrong');
			const names = crate.GetDescendants().map((d) => d.Name).join(',');
			check(names === 'Lid,Hinge,Size', 'not depth first: ' + names);
			check(typeOf(crate.Size) === 'Vector3', 'a child shadowed a property');
			check(path(crate.FindFirstChild('Size')) === 'Crate.Size', 'the decoy is unreachable');

			check(hinge.IsDescendantOf(crate), 'IsDescendantOf said no');
			check(hinge.IsA('Part') && hinge.IsA('BasePart') && hinge.IsA('Instance'), 'IsA lost a base');
			check(!hinge.IsA('Camera') && !hinge.IsA('Nonexistent'), 'IsA matched a stranger');
			check(path(hinge.FindFirstAncestor('Crate')) === 'Crate', 'FindFirstAncestor missed');
			check(hinge.FindFirstAncestor('Hinge') === null, 'an instance is its own ancestor');
			check(path(hinge.FindFirstAncestorOfClass('Part')) === 'Crate.Lid', 'the nearest ancestor lost');
			check(path(crate.FindFirstChildOfClass('Part')) === 'Crate.Lid', 'OfClass missed the exact class');
			check(crate.FindFirstChildOfClass('BasePart') === null, 'OfClass matched a base class');
			check(path(crate.FindFirstChildWhichIsA('BasePart')) === 'Crate.Lid', 'WhichIsA missed a derived class');

			const copy = crate.Clone();
			check(copy !== null && copy.Parent === null, 'a clone is not a detached copy');
			check(copy.GetDescendants().length === 3, 'a clone lost its descendants');

			crate.Parent = workspace;
			check(hinge.GetFullName() === 'Workspace.Crate.Lid.Hinge', hinge.GetFullName());
		)",
		R"(
			const crate = workspace.FindFirstChild('Crate');
			const hinge = crate.FindFirstChild('Hinge', true);
			hinge.AncestryChanged.Connect(() => note('hinge-ancestry'));
			hinge.Changed.Connect(() => {});

			let step = null;
			step = game.GetService('RunService').Heartbeat.Connect(() => {
				crate.Position = crate.Position.add(Vector3.new(1, 0, 0));
				if (crate.Position.X >= 3) {
					step.Disconnect();
					crate.Parent = workspace.FindFirstChild('Shelf');
				}
			});
		)",
		"workspace.FindFirstChild('Shelf').FindFirstChild('Crate').Destroy();",
	};
}

TEST_CASE("a script spawns, moves and destroys a crate", "[scripting][e2e]") {
	for (const Scenario &scenario : {LUAU, JAVASCRIPT}) {
		INFO((scenario.Which == Language::Luau ? "luau" : "javascript"));
		engine::scene::EnsureClassTree();
		Store store("instance_lifecycle");
		const auto runtime = engine::script::MakeRuntime(store, scenario.Which);
		const Entity workspace = engine::scene::WorkspaceOf(store);

		// Spawned: the subtree is in the world as soon as the chunk returns.
		MustRunNoted(*runtime, scenario.Which, scenario.Spawn);
		const Entity crate = store.FindFirstChild(workspace, "Crate");
		REQUIRE(crate != engine::ecs::NULL_ENTITY);
		const Entity lid = store.FindFirstChild(crate, "Lid");
		REQUIRE(lid != engine::ecs::NULL_ENTITY);
		const Entity hinge = store.FindFirstChild(lid, "Hinge");
		REQUIRE(hinge != engine::ecs::NULL_ENTITY);
		CHECK(store.TreeObserved());
		// Nothing has left the workspace, so nothing was announced.
		CHECK(Log(store).empty());

		// The creations are reparents too; this beat drains them.
		Beat(store, *runtime);
		CHECK(Heard(store, "hinge-ancestry") == 0);
		CHECK(Heard(store, "added:Crate") == 1);

		// Moved: one stud a frame, and the handler disconnects itself at three.
		MustRunNoted(*runtime, scenario.Which, scenario.Move);
		const auto x = [&] { return store.Get<engine::scene::Transform>(crate)->Frame.Position.X; };
		Beat(store, *runtime);
		CHECK_THAT(x(), Catch::Matchers::WithinAbs(1.0, 1e-5));
		Beat(store, *runtime);
		CHECK_THAT(x(), Catch::Matchers::WithinAbs(2.0, 1e-5));
		Beat(store, *runtime);
		CHECK_THAT(x(), Catch::Matchers::WithinAbs(3.0, 1e-5));
		const Entity shelf = store.FindFirstChild(workspace, "Shelf");
		CHECK(store.ParentOf(crate) == shelf);

		// The reparent reaches the shelf's ChildAdded and the hinge's
		// AncestryChanged at a barrier, never from inside the write. The
		// workspace kept the crate as a descendant throughout, so it heard
		// neither a removal nor a second arrival; only the shelf gained it.
		Beat(store, *runtime);
		CHECK(Heard(store, "shelf+Crate") == 1);
		CHECK(Heard(store, "hinge-ancestry") == 1);
		CHECK(Heard(store, "shelf-added:Crate") == 1);
		CHECK(Heard(store, "added:Crate") == 1);
		CHECK(Heard(store, "removing:Crate") == 0);
		CHECK(Heard(store, "removing:Hinge") == 0);

		// Disconnected: more beats leave the crate where it stopped.
		Beat(store, *runtime);
		Beat(store, *runtime);
		CHECK_THAT(x(), Catch::Matchers::WithinAbs(3.0, 1e-5));

		// Destroyed: `DescendantRemoving` fired once per instance, before the
		// removal, with each one still in the tree.
		const auto removing = [&](const char *name) { return Heard(store, std::string("removing:") + name); };
		MustRun(*runtime, scenario.Destroy);
		CHECK(removing("Crate") == 1);
		CHECK(removing("Lid") == 1);
		CHECK(removing("Hinge") == 1);
		CHECK(removing("Size") == 1);
		CHECK(Log(store).find("gone:") == std::string::npos);
		CHECK(store.FindFirstChild(shelf, "Crate") == engine::ecs::NULL_ENTITY);
		CHECK_FALSE(store.Alive(hinge));

		// The shelf hears the child leave at the next barrier, still able to
		// read the destroyed child's name, and the hinge's listeners went with
		// its row, so later beats raise nothing.
		Beat(store, *runtime);
		CHECK(Heard(store, "shelf-removed:Crate:nil") == 1);
		Beat(store, *runtime);
		CHECK(runtime->LastError().empty());
	}
}
