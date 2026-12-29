// What is drawn is the `Workspace` subtree, and the cheap answer to "has that
// changed" has to be wrong in only one direction.
//
// Two things are under test here and they fail differently. The **early-out**
// fails silently: a signature that misses a term leaves a hidden part drawing
// or a new part invisible, on one frame, with nothing in the renderer to say
// why - so every case below that toggles one thing and asserts the tag moved is
// a term of the fold, and deleting one of those terms should turn a case red
// rather than merely make a benchmark faster. The **non-marking write** fails
// loudly but a long way away: `Rendered` written through `GetMutable` advances
// `Store::ChangeVersion` every frame, which permanently falsifies the gate
// `physics::SyncBroadphase` and `gui::Compiled` both open with.

#include <engine/core/Bytes.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/Visibility.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <random>
#include <vector>

TEST_SUITE_ID("engine.scene.visibility")
TEST_TIER("fast")
// The walk starts at `Workspace`, so a world with no fixtures marks nothing.
TEST_DEPENDS("engine.scene.services")

using engine::core::ByteReader;
using engine::core::ByteWriter;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using engine::scene::InstallServices;
using engine::scene::MakePart;
using engine::scene::PartDesc;
using engine::scene::RegisterSceneClasses;
using engine::scene::Rendered;
using engine::scene::RenderedSignature;
using engine::scene::SyncRendered;
using engine::scene::Transform;
using engine::scene::Visual;
using engine::scene::WorkspaceOf;

namespace visibility_test {
	void Ready() {
		RegisterSceneClasses();
	}

	// A part in `Workspace`, which is the only arrangement that draws.
	Entity PartIn(Store &store, Entity parent) {
		const Entity part = MakePart(store, PartDesc{});
		REQUIRE(part != NULL_ENTITY);
		REQUIRE(store.SetParent(part, parent));
		return part;
	}

	// Hides or shows a part the way a script's `Visible` setter does: through
	// the component, without touching one link in the tree. That is precisely
	// the change a `Hierarchy`-only signature cannot see.
	void SetVisible(Store &store, Entity part, bool visible) {
		const Visual *current = store.Get<Visual>(part);
		REQUIRE(current != nullptr);

		Visual updated = *current;
		updated.Visible = visible;
		store.Set(part, updated);
	}
}

TEST_CASE("a visible part in Workspace is tagged and nothing else is", "[scene][visibility]") {
	visibility_test::Ready();

	// An unfurnished world draws nothing: an empty screen somebody
	// investigates, not a scene that draws its own storage.
	Store bare("visibility_test.bare");
	const Entity orphan = MakePart(bare, PartDesc{});
	REQUIRE(orphan != NULL_ENTITY);
	REQUIRE(WorkspaceOf(bare) == NULL_ENTITY);
	CHECK(SyncRendered(bare) == 0);
	CHECK_FALSE(bare.Has<Rendered>(orphan));

	Store store("visibility_test.basic");
	const Entity workspace = InstallServices(store);
	REQUIRE(workspace != NULL_ENTITY);
	const Entity drawn = visibility_test::PartIn(store, workspace);

	// A complete part by every component test, but not a descendant of
	// `Workspace`, so it does not draw.
	const Entity stored = MakePart(store, PartDesc{});
	REQUIRE(stored != NULL_ENTITY);

	CHECK(SyncRendered(store) == 1);
	CHECK(store.Has<Rendered>(drawn));
	CHECK_FALSE(store.Has<Rendered>(stored));

	// The tag is a mark-and-sweep and the mark is cleared on the way out, so a
	// snapshot never sees a non-zero one.
	const Rendered *tag = store.Get<Rendered>(drawn);
	REQUIRE(tag != nullptr);
	CHECK(tag->Mark == 0);
}

TEST_CASE("a steady tree takes the early-out", "[scene][visibility]") {
	visibility_test::Ready();

	Store store("visibility_test.steady");
	const Entity workspace = InstallServices(store);
	const Entity part = visibility_test::PartIn(store, workspace);

	REQUIRE(SyncRendered(store) == 1);
	REQUIRE(store.Has<Rendered>(part));

	// The memo is a resource and not a static, because two worlds are ticked by
	// whichever worker claimed them.
	const RenderedSignature *memo = store.Resource<RenderedSignature>();
	REQUIRE(memo != nullptr);
	CHECK(memo->Fresh == 1);
	const uint64_t settled = memo->Stamp;

	// **Deliberately doing the one thing `Visibility.hpp` forbids**, because it
	// is the only way to observe from outside whether the walk ran. Nothing in
	// the signature covers `Rendered` - it is the walk's output, not its input
	// - so if the tag is still gone after another sync, the walk was skipped.
	store.Remove<Rendered>(part);
	CHECK(SyncRendered(store) == 0);
	CHECK_FALSE(store.Has<Rendered>(part));
	CHECK(store.Resource<RenderedSignature>()->Stamp == settled);

	// And it is a memo rather than a latch: one real change and the full walk
	// runs again, which repairs the sabotage above.
	const Entity second = visibility_test::PartIn(store, workspace);
	CHECK(SyncRendered(store) == 2);
	CHECK(store.Has<Rendered>(part));
	CHECK(store.Has<Rendered>(second));
	CHECK(store.Resource<RenderedSignature>()->Stamp != settled);
}

TEST_CASE("a steady visibility sync does no entity-sized walk", "[scene][visibility][profile]") {
	visibility_test::Ready();
	Store store("visibility_test.profile.steady");
	const Entity workspace = InstallServices(store);
	for (size_t index = 0; index < 4096; index++) {
		visibility_test::PartIn(store, workspace);
	}
	REQUIRE(SyncRendered(store) == 4096);

	engine::core::FrameGraph::SetEnabled(true);
	engine::core::FrameGraph::BeginFrame();
	REQUIRE(SyncRendered(store) == 4096);
	engine::core::FrameGraph::EndFrame();

	bool revision = false;
	bool count = false;
	bool walk = false;
	bool sweep = false;
	for (const engine::core::FrameSpan &span : engine::core::FrameGraph::Spans()) {
		revision |= span.Name == "sync rendered.revision";
		count |= span.Name == "sync rendered.count";
		walk |= span.Name == "sync rendered.walk";
		sweep |= span.Name == "sync rendered.sweep";
	}
	engine::core::FrameGraph::SetEnabled(false);

	CHECK(revision);
	CHECK(count);
	CHECK_FALSE(walk);
	CHECK_FALSE(sweep);
}

TEST_CASE("every change to a part's answer re-syncs, tree link or not", "[scene][visibility]") {
	visibility_test::Ready();

	Store store("visibility_test.changes");
	const Entity workspace = InstallServices(store);
	const Entity part = visibility_test::PartIn(store, workspace);
	const Entity model = visibility_test::PartIn(store, workspace);
	const Entity child = visibility_test::PartIn(store, model);
	REQUIRE(SyncRendered(store) == 3);

	// Hiding writes `Visual::Visible` and touches no link, so a signature over
	// the tree alone would match, skip, and leave a hidden part drawing.
	visibility_test::SetVisible(store, part, false);
	CHECK(SyncRendered(store) == 2);
	CHECK_FALSE(store.Has<Rendered>(part));
	visibility_test::SetVisible(store, part, true);
	CHECK(SyncRendered(store) == 3);
	CHECK(store.Has<Rendered>(part));

	// Reparenting alone: nothing about the part changed, only where it sits.
	REQUIRE(store.SetParent(part, NULL_ENTITY));
	CHECK(SyncRendered(store) == 2);
	CHECK_FALSE(store.Has<Rendered>(part));
	REQUIRE(store.SetParent(part, workspace));
	CHECK(SyncRendered(store) == 3);

	// Ancestry is not local: a link written on the model moves its child.
	REQUIRE(store.SetParent(model, NULL_ENTITY));
	CHECK(SyncRendered(store) == 1);
	CHECK_FALSE(store.Has<Rendered>(model));
	CHECK_FALSE(store.Has<Rendered>(child));
	REQUIRE(store.SetParent(model, workspace));
	CHECK(SyncRendered(store) == 3);

	// Losing and regaining a `Visual` on an already parented row changes the
	// answer with no hierarchy write, as `Instance.new("Part")` does.
	const Visual original = *store.Get<Visual>(part);
	store.Remove<Visual>(part);
	CHECK(SyncRendered(store) == 2);
	CHECK_FALSE(store.Has<Rendered>(part));
	store.Set(part, original);
	CHECK(SyncRendered(store) == 3);
	CHECK(store.Has<Rendered>(part));

	// A destroyed instance leaves the walk and unparents on its way out.
	store.DestroyInstance(child);
	CHECK(SyncRendered(store) == 2);
	CHECK(store.Has<Rendered>(model));
}

TEST_CASE("a Visual-only write reconciles flags without a tree walk", "[scene][visibility][profile]") {
	visibility_test::Ready();
	Store store("visibility_test.flags");
	const Entity workspace = InstallServices(store);
	const Entity shown = visibility_test::PartIn(store, workspace);
	const Entity hidden = visibility_test::PartIn(store, workspace);
	// Visible and outside Workspace, so the flag pass must not tag it either.
	const Entity stored = visibility_test::PartIn(store, store.FindFirstRoot("ReplicatedStorage"));
	REQUIRE(SyncRendered(store) == 2);

	visibility_test::SetVisible(store, hidden, false);
	engine::core::FrameGraph::SetEnabled(true);
	engine::core::FrameGraph::BeginFrame();
	CHECK(SyncRendered(store) == 1);
	engine::core::FrameGraph::EndFrame();
	bool walk = false;
	bool flags = false;
	for (const engine::core::FrameSpan &span : engine::core::FrameGraph::Spans()) {
		walk |= span.Name == "sync rendered.walk";
		flags |= span.Name == "sync rendered.flags";
	}
	engine::core::FrameGraph::SetEnabled(false);
	CHECK(flags);
	CHECK_FALSE(walk);
	CHECK(store.Has<Rendered>(shown));
	CHECK_FALSE(store.Has<Rendered>(hidden));
	CHECK_FALSE(store.Has<Rendered>(stored));

	visibility_test::SetVisible(store, hidden, true);
	CHECK(SyncRendered(store) == 2);
	CHECK(store.Has<Rendered>(hidden));
	CHECK(store.Get<Rendered>(hidden)->Mark == 0);
	CHECK_FALSE(store.Has<Rendered>(stored));
}

TEST_CASE("parenting a part beside a model walks only the part", "[scene][visibility][profile]") {
	// Parenting relinks Workspace and the previous last child, so both tree rows
	// change. Neither moved, so the model's parts keep their answer unwalked.
	visibility_test::Ready();
	Store store("visibility_test.local");
	const Entity workspace = InstallServices(store);
	const Entity model = visibility_test::PartIn(store, workspace);
	for (int index = 0; index < 8; index++)
		visibility_test::PartIn(store, model);
	REQUIRE(SyncRendered(store) == 9);
	store.ClearChanges();

	engine::core::FrameGraph::SetEnabled(true);
	engine::core::FrameGraph::BeginFrame();
	const Entity added = visibility_test::PartIn(store, workspace);
	CHECK(SyncRendered(store) == 10);
	engine::core::FrameGraph::EndFrame();
	bool walk = false;
	bool local = false;
	for (const engine::core::FrameSpan &span : engine::core::FrameGraph::Spans()) {
		walk |= span.Name == "sync rendered.walk";
		local |= span.Name == "sync rendered.local";
	}
	engine::core::FrameGraph::SetEnabled(false);
	CHECK(local);
	CHECK_FALSE(walk);
	CHECK(store.Has<Rendered>(added));
	CHECK(store.Get<Rendered>(added)->Mark == 0);
	store.ClearChanges();

	// A moved model takes its whole subtree with it, walked from the model.
	REQUIRE(store.SetParent(model, store.FindFirstRoot("ReplicatedStorage")));
	CHECK(SyncRendered(store) == 1);
	CHECK_FALSE(store.Has<Rendered>(model));
	store.ClearChanges();
	REQUIRE(store.SetParent(model, workspace));
	CHECK(SyncRendered(store) == 10);
}

TEST_CASE("Workspace class changes invalidate visibility without a link write", "[scene][visibility]") {
	visibility_test::Ready();
	Store store("visibility_test.service.class");
	const auto workspaceClass = engine::ecs::Classes::Find(engine::core::Name("Workspace"));
	const auto folderClass = engine::ecs::Classes::Find(engine::core::Name("Folder"));
	const Entity first = store.CreateInstance(workspaceClass, "First");
	const Entity second = store.CreateInstance(workspaceClass, "Second");
	REQUIRE(first != NULL_ENTITY);
	REQUIRE(second != NULL_ENTITY);
	const Entity firstPart = visibility_test::PartIn(store, first);
	const Entity secondPart = visibility_test::PartIn(store, second);
	REQUIRE(WorkspaceOf(store) == first);
	REQUIRE(SyncRendered(store) == 1);
	REQUIRE(store.Has<Rendered>(firstPart));
	REQUIRE_FALSE(store.Has<Rendered>(secondPart));
	const auto hierarchy = store.ComponentChangeVersion<engine::ecs::Hierarchy>();
	const auto visual = store.ComponentChangeVersion<Visual>();
	const auto classes = store.CountMatching<engine::ecs::InstanceClass>();

	store.Set(first, engine::ecs::InstanceClass{folderClass});
	store.ClearChanges();
	CHECK(store.ComponentChangeVersion<engine::ecs::Hierarchy>() == hierarchy);
	CHECK(store.ComponentChangeVersion<Visual>() == visual);
	CHECK(store.CountMatching<engine::ecs::InstanceClass>() == classes);
	REQUIRE(WorkspaceOf(store) == second);
	CHECK(SyncRendered(store) == 1);
	CHECK_FALSE(store.Has<Rendered>(firstPart));
	CHECK(store.Has<Rendered>(secondPart));

	// Removal has no surviving class row carrying a recorded value write.
	const auto classWrites = store.ComponentChangeVersion<engine::ecs::InstanceClass>();
	store.Remove<engine::ecs::InstanceClass>(second);
	store.ClearChanges();
	CHECK(store.ComponentChangeVersion<engine::ecs::InstanceClass>() == classWrites);
	REQUIRE(WorkspaceOf(store) == NULL_ENTITY);
	CHECK(SyncRendered(store) == 0);
	CHECK_FALSE(store.Has<Rendered>(secondPart));
	store.Set(first, engine::ecs::InstanceClass{workspaceClass});
	CHECK(SyncRendered(store) == 1);
	CHECK(store.Has<Rendered>(firstPart));
}

TEST_CASE("equal-count drawable replacements invalidate visibility", "[scene][visibility]") {
	visibility_test::Ready();
	Store store("visibility_test.membership.replacement");
	const Entity workspace = InstallServices(store);
	const Entity first = visibility_test::PartIn(store, workspace);
	const Entity second = visibility_test::PartIn(store, workspace);
	const Visual visual = *store.Get<Visual>(second);
	store.Remove<Visual>(second);
	REQUIRE(SyncRendered(store) == 1);
	REQUIRE(store.Has<Rendered>(first));
	REQUIRE_FALSE(store.Has<Rendered>(second));
	const auto count = store.CountMatching<Visual>();
	store.Remove<Visual>(first);
	store.Set(second, visual);
	store.ClearChanges();
	REQUIRE(store.CountMatching<Visual>() == count);
	CHECK(SyncRendered(store) == 1);
	CHECK_FALSE(store.Has<Rendered>(first));
	CHECK(store.Has<Rendered>(second));
}

TEST_CASE("syncing a steady world moves no change version", "[scene][visibility]") {
	// `physics/SyncBroadphase.cpp` and `gui::Compiled` both rely on an
	// unchanged `ChangeVersion` meaning nothing authored has happened, so the
	// tag is written without marking.
	visibility_test::Ready();

	Store store("visibility_test.quiet");

	// Before anything is created: a table gains its `DirtyBits` column when it
	// is first computed, so watching afterwards would leave the parts in tables
	// that cannot record a write and the case would pass for the wrong reason.
	store.Observe<Transform>();

	const Entity workspace = InstallServices(store);
	const Entity part = visibility_test::PartIn(store, workspace);

	REQUIRE(SyncRendered(store) == 1);
	store.ClearChanges();

	const uint64_t settled = store.ChangeVersion();
	for (int frame = 0; frame < 4; frame++) {
		REQUIRE(SyncRendered(store) == 1);
	}
	CHECK(store.ChangeVersion() == settled);
	CHECK_FALSE(store.Changed<Transform>(part));

	// `MarkWritten` marks any component in a table with a `DirtyBits` column,
	// so `Rendered` on a part counts as a change because `Transform` is
	// watched. `GetUnobserved` steps around that; `GetMutable` stays the
	// default, since a change reported that did not happen costs a rebuild
	// where a change missed costs correctness.
	REQUIRE(store.GetUnobserved<Rendered>(part) != nullptr);
	CHECK(store.ChangeVersion() == settled);
	REQUIRE(store.GetMutable<Rendered>(part) != nullptr);
	CHECK(store.ChangeVersion() > settled);
}

TEST_CASE("the signature never crosses a snapshot alive", "[scene][visibility]") {
	// **Get this wrong and a loaded game renders wrong, once.** A restored
	// world would carry a stamp matching a tree the walk has never actually
	// been run against in that store, so the first sync would match, skip, and
	// leave the tag as whatever the file happened to hold.
	visibility_test::Ready();

	Store source("visibility_test.saved.source");
	const Entity workspace = InstallServices(source);
	const Entity part = visibility_test::PartIn(source, workspace);

	REQUIRE(SyncRendered(source) == 1);
	REQUIRE(source.Resource<RenderedSignature>()->Fresh == 1);

	ByteWriter writer;
	REQUIRE(source.Save(writer));

	Store restored("visibility_test.saved.restored");
	ByteReader reader(writer.Bytes());
	REQUIRE(restored.Load(reader));

	// Registered under an explicit name and written as nothing, which is what
	// makes the restore land here rather than on `Store::Save` refusing the
	// world outright.
	const RenderedSignature *memo = restored.Resource<RenderedSignature>();
	REQUIRE(memo != nullptr);
	CHECK(memo->Stamp == 0);
	CHECK(memo->Fresh == 0);

	// So the first sync on a loaded world is a real one. The sabotage is the
	// same as the steady-tree case: if the early-out had inherited the stamp,
	// this tag would stay missing.
	restored.Remove<Rendered>(part);
	CHECK(SyncRendered(restored) == 1);
	CHECK(restored.Has<Rendered>(part));
}

// --- the frame a row is interpolated from -------------------------------------

TEST_CASE(
	"a row is interpolated from where it is when it first draws, and keeps its history after",
	"[scene][visibility]"
) {
	visibility_test::Ready();

	Store store("visibility_test.arrival");
	const Entity workspace = InstallServices(store);

	// Made outside the tree and placed, as `Instance.new("Part")` and then a
	// `Position` write leave it: a real transform and a previous frame nothing
	// has written.
	const Entity part = MakePart(store, PartDesc{});
	REQUIRE(part != NULL_ENTITY);
	store.Set(part, Transform{engine::core::CFrame(engine::core::Vector3{40.0f, 9.0f, -3.0f})});
	REQUIRE(store.Get<engine::scene::PreviousTransform>(part)->Frame.Position.X == 0.0f);

	// Parenting puts it on screen and the sync seeds its previous frame.
	REQUIRE(store.SetParent(part, workspace));
	CHECK(SyncRendered(store) == 1);
	const engine::scene::PreviousTransform *previous = store.Get<engine::scene::PreviousTransform>(part);
	REQUIRE(previous != nullptr);
	CHECK(previous->Frame.Position == engine::core::Vector3{40.0f, 9.0f, -3.0f});

	// Moved while on screen, as an animating script does once per tick: the
	// old frame stays, which is what buys smooth motion between ticks. If this
	// read the new one every animation would step at the tick rate.
	store.Set(part, Transform{engine::core::CFrame(engine::core::Vector3{5.0f, 0.0f, 0.0f})});
	CHECK(SyncRendered(store) == 1);
	CHECK(store.Get<engine::scene::PreviousTransform>(part)->Frame.Position.X == 40.0f);

	// Moved while hidden and shown again: nobody watched it travel, so it does
	// not slide a hundred studs.
	visibility_test::SetVisible(store, part, false);
	CHECK(SyncRendered(store) == 0);
	store.Set(part, Transform{engine::core::CFrame(engine::core::Vector3{0.0f, 100.0f, 0.0f})});
	visibility_test::SetVisible(store, part, true);
	CHECK(SyncRendered(store) == 1);
	CHECK(store.Get<engine::scene::PreviousTransform>(part)->Frame.Position.Y == 100.0f);
}

// Every row's tag against its ancestry and its own state, after edits of every
// sort that can move it. The sync reads only what was listed, so a listing it
// missed shows up as one row that disagrees.
TEST_CASE("the tag follows random tree and visibility edits", "[scene][visibility]") {
	visibility_test::Ready();
	Store store("visibility_test.random");
	const Entity workspace = InstallServices(store);
	std::vector<Entity> made;
	std::mt19937 random(24);
	const auto below = [&random](size_t end) { return static_cast<size_t>(random() % end); };
	const auto anyone = [&] { return made[below(made.size())]; };
	const auto somewhere = [&] {
		const size_t pick = below(8);
		if (pick == 0) return NULL_ENTITY;
		return pick < 4 || made.empty() ? workspace : anyone();
	};
	(void)SyncRendered(store);

	for (int round = 0; round < 500; round++) {
		for (size_t edit = below(6) + 1; edit > 0; edit--) {
			const size_t kind = made.size() < 30 ? 0 : below(8);
			if (kind <= 1) {
				const Entity part = MakePart(store, PartDesc{});
				(void)store.SetParent(part, somewhere());
				made.push_back(part);
			} else if (kind <= 3) {
				// A row under itself is refused, and then nothing moved.
				(void)store.SetParent(anyone(), somewhere());
			} else if (kind == 4 && below(4) == 0) {
				(void)store.DestroyInstance(anyone());
				std::erase_if(made, [&store](Entity row) { return !store.Alive(row); });
			} else if (kind == 5) {
				if (Visual *visual = store.GetMutable<Visual>(anyone())) visual->Visible = below(2) == 0;
			} else if (kind == 6) {
				const Entity row = anyone();
				if (store.Has<Visual>(row))
					store.Remove<Visual>(row);
				else
					store.Set(row, Visual{});
			} else {
				(void)engine::scene::SetLocalReveal(store, anyone(), below(2) == 0 ? 0.0f : 0.5f);
			}
			// A host may clear between a write and the sync that needs it.
			if (below(3) == 0) store.ClearChanges();
		}

		engine::core::FrameGraph::SetEnabled(true);
		engine::core::FrameGraph::BeginFrame();
		const size_t tagged = SyncRendered(store);
		engine::core::FrameGraph::EndFrame();
		bool walked = false;
		for (const engine::core::FrameSpan &span : engine::core::FrameGraph::Spans())
			walked |= span.Name == "sync rendered.walk";
		engine::core::FrameGraph::SetEnabled(false);
		CHECK_FALSE(walked);

		size_t wrong = 0;
		size_t wanted = 0;
		for (const Entity row : made) {
			bool inside = false;
			for (Entity at = store.ParentOf(row); at != NULL_ENTITY; at = store.ParentOf(at))
				inside = inside || at == workspace;
			const Visual *visual = store.Get<Visual>(row);
			const bool drawn = inside && visual != nullptr &&
							   (visual->Visible || store.Has<engine::scene::LocalReveal>(row));
			wanted += drawn ? 1 : 0;
			wrong += store.Has<Rendered>(row) == drawn ? 0 : 1;
		}
		INFO("round " << round);
		REQUIRE(wrong == 0);
		REQUIRE(tagged == wanted);
	}
}
