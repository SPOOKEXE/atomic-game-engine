// Which components a world sends, and the much shorter list of which it keeps.
//
// **Nothing in the build compared the copies, and that is what this replaces.**
// `DEFERRED.md` D00018 said the risk was a component whose detector differs
// between two of the three programs that each kept this table - "the copies are
// in three programs and nothing in the build compares them, and the symptom is a
// value that crosses in the studio and not on a server". By v0.13 the diagnostic
// harness had drifted by three rows and nothing had noticed.
//
// The prefix and detector rules use this suite's own component spellings.
// The test binary also registers real scene and GUI types for integration cases;
// policy probes must not claim those names or depend on case execution order.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/TypeDescriptor.hpp>
#include <engine/replication/Defaults.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <string_view>

TEST_SUITE_ID("engine.replication.defaults")

using engine::replication::ChangeDetection;
using engine::replication::DefaultReplicatedComponents;
using engine::replication::LocalToTheClient;

namespace defaults_test {
	// A component that should cross: trivially copyable, with a serialisation,
	// under the shared prefix.
	struct Shared {
		float Value = 0.0f;
	};

	// One that should not, and for a reason the derivation checks rather than
	// guesses: a component without an explicit observed codec is signature
	// detected, and a signature is a hash of the bytes, which a type holding a
	// `std::string` does not have. The three scene catalogues are exactly this
	// shape and were a warning per host per run before the filter existed.
	struct Bulky {
		std::string Text;
	};

	// And one under nobody's prefix, which is the "nothing from anywhere else"
	// half of the rule.
	struct Outside {
		int Value = 0;
	};

	// The interface twin of `Shared`. A second type rather than a second name
	// for the first: `ecs::Components` gives a type exactly one name and says so
	// by aborting, which is the same rule the comment above records paying for.
	struct Panel {
		float Value = 0.0f;
	};

	// A `script.` component this module has not been told about.
	struct Sidecar {
		int Value = 0;
	};

	// A shared component that carries a hand-written serialisation and still
	// cannot be *signed*, which is the gate `CannotBeSigned` exists to open.
	//
	// **`Bulky` above is the other half of the same rule and they are not the
	// same case.** That one has no serialisation at all, so it is dropped for
	// want of a way to write it. This one has one - somebody sat down and wrote
	// the pair - and is dropped anyway, because a signature hashes the object
	// representation and a `std::string`'s object representation is a pointer.
	// Two different reasons, one silence, and the second is the one that reads
	// as "I wrote a serialiser and it never crossed".
	struct Scripted {
		std::string Text;
	};

	// Register probes before any test executes: the default table is immutable
	// after its first use, and integration cases may consume it before this suite.
	// Suite-specific scene and GUI names exercise the shared-prefix policy
	// without colliding with real component registrations in the same binary.
	void Ready() {
		engine::ecs::Components::Register<Shared>(
			"scene.DefaultsTestShared",
			[](engine::core::ByteWriter &writer, const void *values, size_t count) {
				const auto *shared = static_cast<const Shared *>(values);
				for (size_t index = 0; index < count; index++) {
					writer.WriteFloat(shared[index].Value);
				}
			},
			[](engine::core::ByteReader &reader, void *values, size_t count) {
				auto *shared = static_cast<Shared *>(values);
				for (size_t index = 0; index < count; index++) {
					shared[index].Value = reader.ReadFloat();
				}
			}
		);
		engine::ecs::Components::Register<Bulky>("scene.DefaultsTestBulky");
		engine::ecs::Components::Register<Outside>("defaults_test.Outside");

		// The interface half of the prefix rule, under this suite's own spelling
		// for the reason above. `gui.` joined `scene.` at v0.15: an interface a
		// server authors is state a client is shown, and it used to cross as a
		// name and a class with no rectangle on it.
		engine::ecs::Components::Register<Panel>(
			"gui.DefaultsTestShared",
			[](engine::core::ByteWriter &writer, const void *values, size_t count) {
				const auto *panels = static_cast<const Panel *>(values);
				for (size_t index = 0; index < count; index++) {
					writer.WriteFloat(panels[index].Value);
				}
			},
			[](engine::core::ByteReader &reader, void *values, size_t count) {
				auto *panels = static_cast<Panel *>(values);
				for (size_t index = 0; index < count; index++) {
					panels[index].Value = reader.ReadFloat();
				}
			}
		);

		// And a `script.` component nobody named, which is the other half of
		// **that** rule: scripts are a list rather than a prefix, so a component
		// this module has not been told about does not ride in on a spelling.
		engine::ecs::Components::Register<Sidecar>("script.DefaultsTestOutside");

		// The non-trivial component that *does* carry a pair, under this suite's
		// own spelling. What it proves is a drop rather than a crossing: the
		// gate is `Trivial`, not `Serialisable`, so writing the pair is not
		// enough on its own.
		engine::ecs::Components::Register<Scripted>(
			"scene.DefaultsTestScripted",
			[](engine::core::ByteWriter &writer, const void *values, size_t count) {
				const auto *scripted = static_cast<const Scripted *>(values);
				for (size_t index = 0; index < count; index++) {
					writer.WriteString(scripted[index].Text);
				}
			},
			[](engine::core::ByteReader &reader, void *values, size_t count) {
				auto *scripted = static_cast<Scripted *>(values);
				for (size_t index = 0; index < count; index++) {
					scripted[index].Text = std::string(reader.ReadString());
				}
			}
		);

		// **The `ecs.` half of the table, and it has to be registered before the
		// table is built or the exhaustiveness case below asserts over nothing.**
		// `RegisterInstanceRoot` is idempotent and is the public way in - it
		// registers `ecs.Hierarchy`, `ecs.InstanceName`, `ecs.InstanceClass` and
		// `ecs.AttributeTable`, which is the whole set the case has to classify.
		engine::ecs::Classes::RegisterInstanceRoot();
	}

	[[maybe_unused]] const bool ProbesRegistered = [] {
		Ready();
		return true;
	}();
}

namespace {
	// What the table says about one name, or nothing when it says nothing.
	const engine::replication::ReplicatedComponent *Row(std::string_view name) {
		for (const auto &component : DefaultReplicatedComponents()) {
			if (component.Name == name) {
				return &component;
			}
		}
		return nullptr;
	}
}

TEST_CASE("the client chooses its own eye, and lenses still cross", "[replication][defaults]") {
	defaults_test::Ready();

	// **The exclusion this list exists for, and it is narrower than it sounds.**
	// A replica may not mint an authoritative entity, so
	// `client::AimReplicaViewer` puts a *predicted* camera in the world and
	// points `ActiveCamera` at it. A replicated `ActiveCamera` would be a second
	// answer to which eye the world is seen through, and the two would fight
	// every frame.
	CHECK(LocalToTheClient("scene.ActiveCamera"));
	CHECK(LocalToTheClient("scene.VehicleIntent"));
	CHECK(LocalToTheClient("scene.WheelState"));
	CHECK_FALSE(LocalToTheClient("scene.VehicleController"));
	CHECK_FALSE(LocalToTheClient("scene.VehicleWheel"));
	CHECK(LocalToTheClient("scene.RagdollPose"));
	CHECK_FALSE(LocalToTheClient("scene.RagdollBody"));
	CHECK(LocalToTheClient("scene.LocalMoveIntent"));
	CHECK(LocalToTheClient("scene.RenderPose"));

	// **`Camera` itself is a lens and must cross.** A `SurfaceCamera` carries
	// one, so a mirror with no replicated `Camera` cannot be aimed at all -
	// `AimSurfaceCameras` finds nothing and the pane is a flat grey rectangle on
	// every client. Excluding it broke `studio.playlink`'s "a mirror arrives on
	// the client whole", which is the case that exists to catch this.
	CHECK_FALSE(LocalToTheClient("scene.Camera"));
	CHECK_FALSE(LocalToTheClient("scene.SurfaceCamera"));
	// What a `RenderCamera` draws is made on each client from what the server authored.
	CHECK_FALSE(LocalToTheClient("scene.RenderCamera"));

	// **And the same line drawn one step further on.** A `SurfaceCamera` is
	// authored scene content and crosses; the frustum *fitted to its pane* is
	// made from where the local eye is standing, so the authority's answer is
	// correct for the authority's camera and wrong for every client watching.
	// Both ends run `AimSurfaceCameras` and recompute it - what crosses is the
	// mirror, never the aim.
	CHECK(LocalToTheClient("scene.SurfaceLens"));

	// A wormhole's pairing is a fact about the scene rather than about the
	// viewer, so it crosses like any other authored thing.
	CHECK_FALSE(LocalToTheClient("scene.Wormhole"));

	// Water crosses, with the tiles of a simulated body. What the authority still
	// owes a lake is paid into a `Level` that does.
	CHECK_FALSE(LocalToTheClient("scene.WaterBody"));
	CHECK_FALSE(LocalToTheClient("scene.WaterTile"));
	CHECK_FALSE(LocalToTheClient("scene.WaterShore"));
	CHECK_FALSE(LocalToTheClient("scene.WaterSource"));
	CHECK(LocalToTheClient("scene.WaterLedger"));
}

TEST_CASE("what a machine works out for itself is not sent", "[replication][defaults]") {
	defaults_test::Ready();

	// Each of these is rebuilt by whichever machine draws, so sending it is wire
	// spent on a value the far side is about to overwrite.
	CHECK(LocalToTheClient("scene.PreviousTransform"));
	CHECK(LocalToTheClient("scene.PlacementCut"));
	CHECK(LocalToTheClient("scene.Rendered"));
	CHECK(LocalToTheClient("scene.Transient"));
	CHECK(LocalToTheClient("scene.OutsideWorld"));
	CHECK(LocalToTheClient("scene.HostDerived"));
	CHECK(LocalToTheClient("scene.InsideWorld"));

	// A client's own input and its own identity. Sending the server's copy would
	// tell every client what some other machine is pressing.
	CHECK(LocalToTheClient("scene.InputState"));
	CHECK(LocalToTheClient("scene.ControllerState"));
	CHECK(LocalToTheClient("scene.TouchState"));
	CHECK(LocalToTheClient("scene.LocalPlayer"));
	CHECK(LocalToTheClient("scene.DeviceProfile"));
	CHECK(LocalToTheClient("scene.HeadsetState"));

	// Input a script or a bridge makes belongs to the machine that runs it.
	CHECK(LocalToTheClient("scene.AutomationState"));
	CHECK(LocalToTheClient("scene.VirtualDeviceRegistry"));
	CHECK(LocalToTheClient("scene.VirtualDevicePlayback"));

	// A viewer's own occlusion fade. Sending it would put one client's
	// poppercam on every other client's screen.
	CHECK(LocalToTheClient("scene.LocalTransparency"));

	// A wet surface's strokes, drops and reading are each machine's own; the
	// strokes ring is larger than a delta message and was refused on change.
	CHECK(LocalToTheClient("scene.SurfaceWetnessStrokes"));
	CHECK(LocalToTheClient("scene.SurfaceWetnessDrops"));
	CHECK(LocalToTheClient("scene.SurfaceWetnessReading"));
	CHECK_FALSE(LocalToTheClient("scene.SurfaceWetness"));

	// A layer of plants crosses as its recipe and each machine grows its own.
	for (const char *authored :
		 {"vegetation.VegetationLayer", "vegetation.VegetationClearings", "vegetation.VegetationSpecies"})
		CHECK_FALSE(LocalToTheClient(authored));
	CHECK(LocalToTheClient("vegetation.VegetationRow"));

	// **The interface half of the same rule, and `gui.Canvas` is the row that
	// was missing from it.** `gui::Layout` writes the canvas rectangle and
	// `gui.Resolved` in one block, off the same local viewport; only one of the
	// two was excluded, so the authority's screen rectangle crossed to every
	// client and was overwritten by that client's next layout pass.
	CHECK(LocalToTheClient("gui.Canvas"));
	CHECK(LocalToTheClient("gui.CanvasTransform"));
	CHECK(LocalToTheClient("gui.Resolved"));

	// And what an author wrote still crosses, which is the line the whole gui
	// set is drawn on.
	CHECK_FALSE(LocalToTheClient("gui.Element"));
	CHECK_FALSE(LocalToTheClient("gui.Scrolling"));

	// And the ordinary case: everything else is shared.
	CHECK_FALSE(LocalToTheClient("scene.Transform"));
	CHECK_FALSE(LocalToTheClient("scene.Visual"));
	CHECK_FALSE(LocalToTheClient("ecs.Hierarchy"));
}

TEST_CASE(
	"weather source records cross while receipt history and authority tombstones stay local",
	"[replication][defaults]"
) {
	defaults_test::Ready();
	for (const auto name :
		 {"scene.WeatherClockEstimate",
		  "scene.WeatherClockPublication",
		  "scene.WeatherClockInbox",
		  "scene.WeatherWorldPause",
		  "weather.RuntimeCache",
		  "weather.Listener",
		  "weather.GroundQuery",
		  "weather.StatefulState",
		  "weather.EpochHistory"}) {
		INFO(name);
		CHECK(LocalToTheClient(name));
		CHECK(Row(name) == nullptr);
	}
	for (const auto name :
		 {"scene.WeatherCompute",
		  "scene.WeatherClock",
		  "scene.WeatherAcceptedDefinition",
		  "weather.Events",
		  "weather.RuntimeState",
		  "weather.StatefulCheckpoint"})
		CHECK_FALSE(LocalToTheClient(name));
	CHECK(engine::replication::CannotBeSigned("scene.WeatherAcceptedDefinition"));
	CHECK(engine::replication::CannotBeSigned("weather.Events"));
	CHECK(engine::replication::CannotBeSigned("weather.StatefulCheckpoint"));
	for (size_t index = 0; index < engine::ecs::Components::Count(); ++index) {
		const auto &type =
			engine::ecs::Components::Describe(engine::ecs::ComponentId{static_cast<uint32_t>(index)});
		const auto name = type.Name.Text();
		if (name != "scene.WeatherCompute" && name != "scene.WeatherClock" &&
			name != "scene.WeatherAcceptedDefinition")
			continue;
		INFO(name);
		REQUIRE(Row(name));
		CHECK(
			Row(name)->Detection ==
			(name == "scene.WeatherCompute" ? ChangeDetection::Signature : ChangeDetection::Observed)
		);
	}
}

TEST_CASE("the derivation keeps what can cross and drops what cannot", "[replication][defaults]") {
	defaults_test::Ready();

	// **The positive case, and the suite had none.** Every other case here is a
	// loop over the table, so all of them passed on an empty one - which is
	// exactly what happened: `replication` links no module that registers a
	// `scene.` component, so in this binary the table was empty and four cases
	// agreed about nothing. A derivation that finds nothing is the failure this
	// whole entry was about, so it is asserted directly.
	const auto *shared = Row("scene.DefaultsTestShared");
	REQUIRE(shared != nullptr);

	// Signature, not observed. Only the two components a system writes every
	// tick are observed; anything a script writes once is signed, which is the
	// v0.7 bug where a part recoloured at runtime kept its old colour for ever.
	CHECK(shared->Detection == ChangeDetection::Signature);

	// Skipped for want of a hash rather than for want of a serialiser - the two
	// are different reasons and this type has the second and not the first.
	CHECK(Row("scene.DefaultsTestBulky") == nullptr);

	// And the prefix is a rule rather than a convention: a component this
	// process registered under another module's name is not a world's state.
	CHECK(Row("defaults_test.Outside") == nullptr);
}

TEST_CASE("a serialiser is not enough to cross, and the two that say so", "[replication][defaults]") {
	defaults_test::Ready();

	// **The gate is `Trivial`, and a component with a hand-written pair still
	// meets it.** `scene.DefaultsTestScripted` has a `Write` and a `Read`
	// somebody sat down and wrote, and it does not cross: a signature hashes
	// the object representation, a `std::string`'s object representation is a
	// pointer, and `Authority::Resign` declines a component it cannot sign. The
	// component looks replicated from every angle except the wire.
	CHECK(Row("scene.DefaultsTestScripted") == nullptr);

	// **Which is exactly what happened to two real components.**
	// `scene.TextContent` is what a `StringValue` holds and `scene.ShaderSource`
	// is the GLSL a `ShaderScript` holds; both carry hand-written pairs in
	// `scene/Registration.cpp` for the express purpose of crossing. The two GUI
	// node-canvas records have the same contract for authored titles. Declaring
	// them here is the whole of the wiring - `Authority::Survey` observes them.
	CHECK(engine::replication::CannotBeSigned("scene.TextContent"));
	CHECK(engine::replication::CannotBeSigned("scene.ShaderSource"));
	CHECK(engine::replication::CannotBeSigned("scene.ImageGraph"));
	CHECK(engine::replication::CannotBeSigned("scene.GpuParticleField"));
	CHECK(engine::replication::CannotBeSigned("scene.GpuBodyField"));
	CHECK(engine::replication::CannotBeSigned("scene.InstanceGroup"));
	CHECK(engine::replication::CannotBeSigned("scene.FoliageField"));
	CHECK(engine::replication::CannotBeSigned("scene.TerrainRegion"));
	CHECK(engine::replication::CannotBeSigned("scene.TerrainRoad"));
	CHECK(engine::replication::CannotBeSigned("gui.NodeCanvasNode"));
	CHECK(engine::replication::CannotBeSigned("gui.NodeCanvasNodeStatus"));
	CHECK(engine::replication::CannotBeSigned("gui.NodeCanvasGroup"));
	CHECK(engine::replication::CannotBeSigned("gui.NodeCanvasNodeStyle"));
	CHECK(engine::replication::CannotBeSigned("gui.NodeCanvasPortStyle"));
	CHECK(engine::replication::CannotBeSigned("gui.NodeCanvasLinkStyle"));
	CHECK(engine::replication::CannotBeSigned("gui.NodeCanvasWidget"));
	CHECK(engine::replication::CannotBeSigned("gui.VirtualCollection"));

	// And the ordinary case, so this is a rule rather than a list: a component
	// whose bytes *can* be hashed is signed, and declaring it here would buy a
	// dirty column paid every tick and read never.
	CHECK_FALSE(engine::replication::CannotBeSigned("scene.Transform"));
	CHECK_FALSE(engine::replication::CannotBeSigned("scene.Visual"));
}

TEST_CASE("the viewer's own portal snap is not the authority's", "[replication][defaults]") {
	defaults_test::Ready();

	// **A live bug until v0.19, and the shape of it is worth keeping written
	// down.** `scene::SnapPortalTransit` collapses a replica's interpolation
	// onto where a body arrived, once per crossing, and it knows which
	// crossings it has already dealt with from `scene.PortalTransitSeen` -
	// `scene/Interpolation.cpp` takes the serial after it snaps.
	//
	// The authority runs that same pass and takes the same serial. With the row
	// replicated, the authority's answer arrives on the client *in the same
	// snapshot as the crossing it describes*, so the client's own
	// `SnapPortalTransit` finds `seen->Serial == went.Serial` on its very first
	// look and returns without snapping. The body then interpolates from the
	// room it left to the room it arrived in - a smear across however far apart
	// the two panes are - and nothing in the frame says why.
	//
	// It is a per-viewer bookkeeping row, exactly as `scene.Rendered` and
	// `scene.PreviousTransform` beside it are.
	CHECK(LocalToTheClient("scene.PortalTransitSeen"));

	// What the crossing itself is stays shared: `scene.PortalTransit` is a fact
	// about the body, written by the crossing on the authority, and it is what
	// tells a client a crossing happened at all.
	CHECK_FALSE(LocalToTheClient("scene.PortalTransit"));

	// **The memo the local visibility walk keeps, on the same argument.**
	// `scene.RenderedSignature` says "the walk has already run against a tree
	// that folds to this", and that is a claim about the machine holding it.
	// `scene::SyncRendered` compares the authority's stamp against a tree it has
	// never walked, matches, skips the walk, and leaves `scene.Rendered` as
	// whatever arrived - which is one frame drawn wrong with nothing in it to
	// explain the frame. Its own serialisation already refuses to persist for
	// this reason; the wire is the second door into the same room.
	CHECK(LocalToTheClient("scene.RenderedSignature"));
	CHECK(LocalToTheClient("scene.TicksSincePose"));
}

TEST_CASE("the set is derived, and never contradicts the exclusions", "[replication][defaults]") {
	defaults_test::Ready();

	// **The shape this is really about.** It was a hand-kept allow-list of nine
	// names, so a component added to `scene` did not cross until somebody
	// remembered - and "somebody remembered" is exactly what three copies of the
	// table had already failed at. The question a host answers now is which
	// components are local, which is the much shorter list.
	//
	// **What is asserted is the derivation and not the contents**, because the
	// contents are whatever `scene` has registered in this process and
	// `replication` does not link `scene` - the property that keeps `net` and
	// `replication` separable is that neither knows what a component *is*. So
	// the real component list is asserted where both are linked, and this pins
	// the rule: everything shared, nothing local, and nothing from anywhere
	// else.
	for (const auto &component : DefaultReplicatedComponents()) {
		INFO("component: " << component.Name);

		// Nothing local ever appears, whatever is registered.
		CHECK_FALSE(LocalToTheClient(component.Name));

		// And nothing that is neither a world's own state, nor part of an
		// instance's identity, nor one of the script rows the table names.
		const bool prefixed = component.Name.starts_with("scene.") || component.Name.starts_with("gui.");
		const bool instance = component.Name == "ecs.Hierarchy" || component.Name == "ecs.InstanceName" ||
							  component.Name == "ecs.InstanceClass";
		const bool scripted = component.Name == "script.LuaSourceContainer" ||
							  component.Name == "script.JavaScriptSourceContainer" ||
							  component.Name == "script.CodeSourceContainerSelector" ||
							  component.Name == "script.Disabled" || component.Name == "script.Program";
		const bool attributes = component.Name == "ecs.AttributeTable";
		const bool worldResource =
			component.Name == "scene.SurfaceBounces" || component.Name == "scene.SurfaceLimit" ||
			component.Name == "scene.Gravity" || component.Name == "world.ServerClock" ||
			component.Name == "scene.CharacterFidelitySettings" ||
			component.Name == "scene.CollisionGroups" || component.Name == "scene.SurfaceTable" ||
			component.Name == "scene.TagTable" || component.Name == "world.WorldOrigin" ||
			component.Name == "scene.FallHeight" || component.Name == "scene.SurfaceMaskTable" ||
			component.Name == "scene.TrampleCalls" || component.Name == "scene.GlobalWind";
		CHECK((prefixed || instance || scripted || attributes || worldResource));
		CHECK(component.Resource == (attributes || worldResource));
	}
}

TEST_CASE("what an instance is crosses whole", "[replication][defaults]") {
	defaults_test::Ready();

	// **The three together, because two of them went missing for eight versions
	// and nothing said so.** `ecs.Hierarchy` was admitted by name and
	// `ecs.InstanceName` and `ecs.InstanceClass` were not, so an entity in the
	// join snapshot - `Store::Save` carries every component - arrived named and
	// an entity created afterwards arrived with no name and no class. A tree
	// position without a name or a class is a node a client can hold and cannot
	// ask for.
	REQUIRE(Row("ecs.Hierarchy") != nullptr);
	REQUIRE(Row("ecs.InstanceName") != nullptr);
	REQUIRE(Row("ecs.InstanceClass") != nullptr);

	// Signed, not observed. A name and a class are set at creation and almost
	// never again, so the dirty column an observed component costs every tick
	// would be paid for a write that does not happen - and *almost* never is why
	// they are not simply said once at creation instead. See `Defaults.cpp`.
	CHECK(Row("ecs.InstanceName")->Detection == ChangeDetection::Signature);
	CHECK(Row("ecs.InstanceClass")->Detection == ChangeDetection::Signature);
}

TEST_CASE("every ecs component is classified rather than left to a prefix", "[replication][defaults]") {
	defaults_test::Ready();

	// **The check that would have caught the bug the case above describes, and
	// `AGENTS.md` rule 6 for this table.** The old rule was a `scene.` prefix
	// with one hand-written exception - "or `ecs.Hierarchy`" - and a rule of that
	// shape cannot fail: a component added to `ecs` simply does not appear, on
	// the wire or in this suite.
	//
	// So every registered `ecs.` component has to be *named* on one side or the
	// other. Adding a fourth without deciding is a red suite here rather than a
	// silence on a delta.
	for (size_t index = 0; index < engine::ecs::Components::Count(); index++) {
		const engine::ecs::TypeDescriptor &type =
			engine::ecs::Components::Describe(engine::ecs::ComponentId{static_cast<uint32_t>(index)});

		const std::string_view name = type.Name.Text();
		if (!name.starts_with("ecs.")) {
			continue;
		}

		INFO("component: " << name);

		// The ones deliberately left out, each for its own reason. This list is
		// the "or" half of the rule above: a component here has been decided
		// about and decided against, which is a different thing from one nobody
		// looked at.
		//
		// - `ecs.DirtyBits` is each store's own bookkeeping about its own
		//   writes, one bit per column position in *its* archetype. The far
		//   side's archetypes are its own, so the bits would not even mean the
		//   same positions - and it is what the replication pass reads to
		//   decide what to send, which makes sending it circular.
		//
		// - `ecs.WorldTime` is a resource, not a component on an entity.
		//   Interest filters entities, so a resource can only cross whole,
		//   which is the argument `script.SourceCache` is kept off the wire by.
		//   A replica advances its own clock from the ticks it is given.
		//
		// - `ecs.NotArchivable` is a save-time tag and only whoever writes the
		//   file reads it. A client does not save, and the studio owns the
		//   world it saves rather than replicating it back.
		//
		// - `ecs.ClientLocal` marks a viewer-owned tree, which the authority
		//   excludes before either its structure or values enter the stream.
		//
		// - `ecs.InstanceProjection` maps a viewer-owned copy to its local
		//   canonical source, so neither peer can use that mapping.
		//
		// - `ecs.Replicate` and `ecs.WithholdDescendants` are the authority's
		//   own answer to what it sends. A client only ever holds what passed
		//   it, so the rows tell it nothing.
		//
		// The three after the first were invisible to this loop until v0.19,
		// because they registered under the compiler's spelling of their type
		// rather than a name - so they did not start with `ecs.` and this walk
		// skipped them. Naming them is what let this test ask the question.
		constexpr std::string_view NEVER_CROSSES[] = {
			"ecs.DirtyBits",
			"ecs.WorldTime",
			"ecs.NotArchivable",
			"ecs.ClientLocal",
			"ecs.InstanceProjection",
			"ecs.Replicate",
			"ecs.WithholdDescendants",
			// What this store's own caches have yet to read.
			"ecs.MembershipJournal",
		};

		bool excluded = false;
		for (const std::string_view named : NEVER_CROSSES) {
			excluded = excluded || name == named;
		}

		CHECK((excluded || Row(name) != nullptr));
	}
}

TEST_CASE("an interface crosses and the machine looking at it does not", "[replication][defaults]") {
	defaults_test::Ready();

	// **The rule the gui set turns on**, and it is the same one `scene.` is on
	// one dimension up: what the authority decided crosses, and what this
	// machine's display, pointer or keyboard decided does not.
	//
	// `gui.Resolved` is where the layout put a rectangle *on this screen*, and
	// `gui.SpatialCanvas` is the same fact fitted to a surface by whoever holds
	// a camera. Both are recomputed by every client that draws, so sending
	// either is wire spent on a value the far side overwrites - and the
	// authority's answer is for the authority's window.
	CHECK(LocalToTheClient("gui.Resolved"));
	CHECK(LocalToTheClient("gui.SpatialCanvas"));

	// **The one that would be wrong rather than merely wasteful.**
	// `gui.GuiServiceState` holds which `TextBox` has the keyboard, and there is
	// one row of it per world - so two clients typing into two boxes would be
	// two clients writing one row.
	CHECK(LocalToTheClient("gui.GuiServiceState"));
	CHECK(LocalToTheClient("gui.PointerInteraction"));

	// What a video is and whether it starts cross. Where this viewer is in it
	// does not.
	CHECK_FALSE(LocalToTheClient("gui.VideoSource"));
	CHECK_FALSE(LocalToTheClient("gui.VideoPlaying"));
	CHECK(LocalToTheClient("gui.VideoPlayback"));
	CHECK(LocalToTheClient("gui.VideoEvents"));
	CHECK(LocalToTheClient("gui.SettingsMenuExtensions"));
	CHECK(LocalToTheClient("gui.LocalizationCache"));
	CHECK_FALSE(LocalToTheClient("gui.LocalizationScope"));

	// The tables cross. Who reads them in which language does not.
	CHECK_FALSE(LocalToTheClient("scene.LocalizationSource"));
	CHECK(engine::replication::CannotBeSigned("scene.LocalizationSource"));
	CHECK(LocalToTheClient("scene.LocalizationViewer"));
	CHECK(LocalToTheClient("scene.PlayerLocale"));

	// Everything else about an interface is authored, and authored state is what
	// replication is for.
	CHECK_FALSE(LocalToTheClient("gui.Element"));
	CHECK_FALSE(LocalToTheClient("gui.Label"));
	CHECK_FALSE(LocalToTheClient("gui.Layer"));

	// And the prefix admits one, which is what stops every case here agreeing
	// about an empty table.
	CHECK(Row("gui.DefaultsTestShared") != nullptr);
}

TEST_CASE("a script's program crosses and the table it came from does not", "[replication][defaults]") {
	defaults_test::Ready();

	// **`script.` is a list and not a prefix, and the one it leaves out is the
	// reason.** `script.SourceCache` is a world resource - one table of every
	// program the world holds - and interest filters entities, so it could only
	// ever cross whole. Whole means a client holding `ServerScriptService`'s
	// programs, which is the leak `scene::VisibleToClients` closed for the
	// instances themselves.
	//
	// A component registered under the prefix and named nowhere therefore does
	// not cross, which is what this asserts with a spelling of its own.
	CHECK(Row("script.DefaultsTestOutside") == nullptr);
}

TEST_CASE("only what a system writes or a hash cannot cover is observed", "[replication][defaults]") {
	defaults_test::Ready();

	// Observed: written every tick by a system, so the dirty bits already know
	// and hashing would be a pass over the world to learn what was free.
	//
	// Signed: written once by a script and then never. Observing those buys a
	// dirty column paid every tick and read never - and *not* signing them is
	// the v0.7 bug where a part recoloured at runtime kept its old colour on
	// every client for ever.
	//
	// **And the third reason, which is not about how often a value is written.**
	// A signature hashes the object representation, and a `std::string`'s object
	// representation is a pointer. Text, shader source, editable content, graph
	// definitions, particle samples and GUI records therefore use their bounded
	// codecs with observed changes. Attributes and surface budgets are world
	// resources, so they also use the observed resource path.
	//
	// Asserted as a closed set rather than as a count, because the list depends
	// on what this process registered and the *rule* does not.
	for (const auto &component : DefaultReplicatedComponents()) {
		if (component.Detection != ChangeDetection::Observed) {
			continue;
		}
		INFO("component: " << component.Name);
		CHECK(
			(component.Name == "scene.Transform" || component.Name == "scene.Motion" ||
			 component.Name == "scene.TextContent" || component.Name == "scene.ShaderSource" ||
			 component.Name == "scene.AnimationBuffer" || component.Name == "scene.AnimationTrackLayer" ||
			 component.Name == "scene.MorphTargets" || component.Name == "scene.MorphWeights" ||
			 component.Name == "scene.FaceController" || component.Name == "scene.FacePoses" ||
			 component.Name == "scene.FaceSpeech" || component.Name == "scene.FootLockController" ||
			 component.Name == "scene.EditableMesh" || component.Name == "scene.EditableImage" ||
			 component.Name == "scene.ImageGraph" || component.Name == "scene.GpuParticleField" ||
			 component.Name == "scene.GpuBodyField" || component.Name == "scene.InstanceGroup" ||
			 component.Name == "scene.FoliageField" || component.Name == "scene.TerrainRegion" ||
			 component.Name == "scene.TerrainRoad" || component.Name == "scene.WeatherClock" ||
			 component.Name == "scene.WeatherAcceptedDefinition" || component.Name == "weather.Events" ||
			 component.Name == "weather.RuntimeState" || component.Name == "weather.StatefulCheckpoint" ||
			 component.Name == "scene.SurfaceBounces" || component.Name == "scene.SurfaceLimit" ||
			 component.Name == "scene.Gravity" || component.Name == "scene.CharacterFidelitySettings" ||
			 component.Name == "world.ServerClock" || component.Name == "scene.CollisionGroups" ||
			 component.Name == "scene.SurfaceTable" || component.Name == "world.WorldOrigin" ||
			 component.Name == "scene.TagTable" || component.Name == "scene.FallHeight" ||
			 component.Name == "scene.SurfaceMasks" || component.Name == "scene.SurfaceMaskTable" ||
			 component.Name == "scene.TrampleCalls" || component.Name == "scene.GlobalWind" ||
			 component.Name == "gui.Label" || component.Name == "gui.Entry" ||
			 component.Name == "scene.LocalizationSource" || component.Name == "gui.LabelShaping" ||
			 component.Name == "gui.NodeCanvasNode" || component.Name == "gui.NodeCanvasNodeStatus" ||
			 component.Name == "gui.NodeCanvasGroup" || component.Name == "gui.NodeCanvasNodeStyle" ||
			 component.Name == "gui.NodeCanvasPortStyle" || component.Name == "gui.NodeCanvasLinkStyle" ||
			 component.Name == "gui.NodeCanvasWidget" || component.Name == "script.Program" ||
			 component.Name == "ecs.AttributeTable")
		);
	}
}

TEST_CASE("nothing is declared twice and every name is qualified", "[replication][defaults]") {
	defaults_test::Ready();

	// A duplicate row is two answers to how a component's changes are found, and
	// `Authority::Replicate` takes the last one - a detector chosen by list
	// order, which is the silent kind of wrong this table exists to remove.
	const auto table = DefaultReplicatedComponents();
	CHECK_FALSE(table.empty());

	for (size_t outer = 0; outer < table.size(); outer++) {
		INFO("component: " << table[outer].Name);

		// An unqualified name is one no store resolves - a row that declares
		// nothing and reports nothing.
		CHECK(table[outer].Name.find('.') != std::string_view::npos);

		for (size_t inner = outer + 1; inner < table.size(); inner++) {
			CHECK(table[outer].Name != table[inner].Name);
		}
	}
}
