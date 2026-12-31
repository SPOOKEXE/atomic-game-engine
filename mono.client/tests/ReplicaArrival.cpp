// A world authored on one machine, arriving on another complete enough to run
// and to draw.
//
// **Its own suite rather than more of `client.replica.scripts`, because that
// one hand-builds the replica.** There, the tree is written straight into the
// client's store and the case is about which scripts a replica may run; here
// nothing is written into the client's store at all - a `Listener` and a
// `Connector` over a loopback transport carry every row, and what is asserted is
// that the row *arrived*. A case that populated the replica itself would pass
// against the engine this closes the gap in, where a `LocalScript` crossed as a
// name and a class with no program on it and a `ScreenGui` with no rectangle.
//
// **The programs are in the world's `SourceCache` and on no filesystem**, which
// is what makes "the text crossed" the only explanation for the client running
// them. A test whose scripts were files beside the binary would pass with
// nothing on the wire, because both ends can open the same file.

#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/Particles.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/effects/Ribbon.hpp>
#include <engine/effects/VisualEffects.hpp>
#include <engine/gui/Animation.hpp>
#include <engine/gui/Compile.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Input.hpp>
#include <engine/gui/Layout.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/gui/Services.hpp>
#include <engine/gui/Typing.hpp>
#include <engine/gui/VirtualCollection.hpp>
#include <engine/net/Transport.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/replication/Connector.hpp>
#include <engine/replication/Defaults.hpp>
#include <engine/replication/Listener.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/foliage/FoliageField.hpp>
#include <engine/script/DefaultPlayerScripts.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/vegetation/Layer.hpp>
#include <engine/vegetation/Streaming.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <client/Replicated.hpp>
#include <cmath>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

TEST_SUITE_ID("client.replica.arrival")
TEST_DEPENDS("client.replica.scripts")
TEST_DEPENDS("engine.replication.defaults")
TEST_DEPENDS("engine.gui.services")

using engine::core::Name;
using engine::core::UDim2;
using engine::core::Vector2;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Phase;
using engine::ecs::Scheduler;
using engine::ecs::Store;
using engine::net::MakeLoopbackTransport;
using engine::net::Transport;
using engine::replication::Connector;
using engine::replication::Listener;
using engine::script::Runtime;

namespace {
	constexpr float FRAME_SECONDS = 1.0f / 60.0f;

	// The two halves of a connection, each with the world its side owns.
	//
	// The authority beats a real `script::Runtime` because that is what runs
	// `MirrorSourcePrograms` - a fixture calling the mirror itself would be
	// asserting against a pass no host invokes, which is the shape of test that
	// let `PumpGuiEvents` ship unreachable.
	struct Link {
		std::vector<std::unique_ptr<Transport>> Transports;

		Store World{"arrival.authority"};
		Scheduler WorldSystems;
		std::shared_ptr<Runtime> WorldScripts;

		Store Replica{"arrival.replica"};
		Scheduler ReplicaSystems;
		std::shared_ptr<Runtime> ReplicaScripts;

		std::unique_ptr<Listener> Server;
		std::unique_ptr<Connector> Client;

		double Now = 0.0;
		uint64_t Beat = 0;

		Entity Occupant = NULL_ENTITY;

		explicit Link(bool audit = true) {
			engine::parallel::Jobs::Start(1);

			engine::scene::EnsureClassTree();
			engine::scene::RegisterSceneComponents();
			engine::scene::RegisterSceneClasses();
			engine::physics::RegisterPhysicsComponents();
			(void)engine::gui::RegisterGuiClasses();
			engine::effects::RegisterEffectClasses();
			engine::vegetation::RegisterVegetationClasses();
			(void)engine::script::ScriptClass();

			REQUIRE(engine::scene::InstallServices(World) != NULL_ENTITY);
			REQUIRE(engine::gui::InstallGuiServices(World) != NULL_ENTITY);

			// Not local: this world is a server's, and `Players.LocalPlayer` is
			// nil where `IsClient()` is false.
			Occupant = engine::scene::AddPlayer(World, "Ada", false, 1);
			REQUIRE(Occupant != NULL_ENTITY);

			// **The authority's VM runs as a server**, so it beats - and mirrors
			// - without running the `LocalScript`s under test. A client running
			// them here would make every case below pass on the wrong machine.
			engine::script::RuntimeLimits limits;
			limits.Role = engine::script::HostRole::OfServer();
			WorldScripts = engine::script::MakeRuntime(World, engine::script::Language::Luau, limits);
			REQUIRE(WorldScripts != nullptr);

			Transports = MakeLoopbackTransport(2);
			REQUIRE(Transports.size() == 2);

			// **The anti-entropy audit is on, exactly as `mono.server` turns it
			// on.** It is what makes the typing case below mean something: the
			// audit hashes what a replica holds and repairs whatever disagrees,
			// so a `TextBox` somebody has typed into is precisely the row it
			// would report as divergent every sweep. A suite that left it off
			// would be asserting against the one configuration where the
			// question cannot arise.
			engine::replication::ListenerSettings streaming;
			streaming.Authority.Audit.Enabled = audit;

			Server = std::make_unique<Listener>(*Transports[0], streaming);
			for (const engine::replication::ReplicatedComponent &component :
				 engine::replication::DefaultReplicatedComponents()) {
				Server->Authority().Replicate(Name(component.Name), component.Detection, component.Resource);
				for (const std::string_view tag : component.Suppressors)
					Server->Authority().SuppressWhenTagged(Name(component.Name), Name(tag));
			}

			ReplicaScripts = client::BuildReplicatedWorld(Replica, ReplicaSystems, {});
			REQUIRE(ReplicaScripts != nullptr);
			Replica.SetAdoptOnly(true);

			Client = std::make_unique<Connector>(*Transports[1], Transports[0]->Local(), Now);
		}

		~Link() {
			engine::parallel::Jobs::Stop();
		}

		Link(const Link &) = delete;
		Link &operator=(const Link &) = delete;

		void Publish(const std::function<void()> &afterClear = {}) {
			Now += FRAME_SECONDS;
			Beat++;

			// Cleared at the head, exactly as `world::World::Tick` does it: the
			// bits are the delta's source and `Publish` reads them at the end.
			World.ClearChanges();
			if (afterClear) {
				afterClear();
			}
			World.SetFrame(FRAME_SECONDS, 0.0f);
			WorldScripts->Heartbeat(FRAME_SECONDS);

			Server->Poll(Now);
			Server->Publish(World, Beat, Now);
			Server->Advance(Now);
		}

		void Drain() {
			Client->Poll(Replica, Now);
			client::ForgetReplicatedRows(Replica, Client->Forgotten());
			Client->ClearForgotten();
			Replica.SetFrame(FRAME_SECONDS, 0.0f);
			ReplicaSystems.RunPhases(Replica, Phase::PreSimulation, Phase::Simulation);
			Replica.FlushSignals();
			Client->Advance(Now);
		}

		// One tick of each side, in the order two programs run them.
		void Tick(const std::function<void()> &afterClear = {}) {
			Publish(afterClear);
			Drain();
		}

		// Runs until the world has arrived, then names the viewer.
		//
		// **The identity is written here because it cannot be replicated.**
		// `scene::LocalPlayer` says which of many players this machine is
		// looking through, which is per-client and arrives as a message in a
		// real client - `game::JoinNotice`. Three lines of what `client::Client`
		// does with it.
		bool Join(int ticks = 400) {
			for (int step = 0; step < ticks && !Client->Joined(); step++) {
				Tick();
			}
			if (!Client->Joined()) {
				return false;
			}

			const Entity players =
				engine::scene::ServiceOf(Replica, engine::ecs::Classes::Find(Name("Players")));
			if (players == NULL_ENTITY) {
				return false;
			}

			const Entity mine = Replica.FindFirstChild(players, "Ada");
			if (mine == NULL_ENTITY) {
				return false;
			}

			Replica.SetResource(engine::scene::LocalPlayer{mine});
			return true;
		}

		void Settle(int ticks = 60) {
			for (int step = 0; step < ticks; step++) {
				Tick();
			}
		}

		// A script instance whose program exists only in this world's table.
		Entity Program(std::string_view name, Entity parent, const std::string &source) {
			engine::script::SourceCache cache;
			if (const auto *held = World.Resource<engine::script::SourceCache>()) {
				cache = *held;
			}
			cache.Set(Name(std::string(name) + ".luau"), source);
			World.SetResource(cache);

			const Entity instance =
				engine::script::MakeScript(World, std::string(name) + ".luau", name, true);
			REQUIRE(instance != NULL_ENTITY);
			REQUIRE(World.SetParent(instance, parent));
			return instance;
		}

		Entity ContainerOf(std::string_view name) {
			const Entity found = World.FindFirstChild(Occupant, name);
			REQUIRE(found != NULL_ENTITY);
			return found;
		}

		// grug reads results from the script's private client-owned row.
		std::string Log() {
			engine::ecs::AttributeValue value;
			const Entity log = Replica.FindFirstChild(engine::scene::WorkspaceOf(Replica), "ClientScriptLog");
			if (!engine::ecs::GetAttribute(Replica, log, Name("log"), value)) {
				return {};
			}
			return value.String;
		}
	};

	// The client's own copy of an instance, found by name under a parent.
	Entity Mirrored(Store &replica, Entity parent, std::string_view name) {
		return replica.FindFirstChild(parent, name);
	}

	engine::gui::AnimationPlayback FullAnimationPlayback() {
		using namespace engine::gui;

		AnimationPlayback playback;
		playback.Playing = true;
		playback.Clip.Tween = engine::core::TweenInfo(
			2.0f, engine::core::EasingStyle::Sine, engine::core::EasingDirection::InOut, 3, true, 0.25f
		);

		for (const PresentationProperty property : {
				 PresentationProperty::BackgroundColor,
				 PresentationProperty::BackgroundTransparency,
				 PresentationProperty::ImageColor,
				 PresentationProperty::ImageTransparency,
				 PresentationProperty::TextColor,
				 PresentationProperty::TextTransparency,
				 PresentationProperty::Rotation,
				 PresentationProperty::Position,
				 PresentationProperty::Size,
			 }) {
			PresentationTrack track;
			track.Property = property;
			for (size_t index = 0; index < PresentationTrack::MAXIMUM_KEYS; index++) {
				const float time =
					static_cast<float>(index) / static_cast<float>(PresentationTrack::MAXIMUM_KEYS - 1);
				PresentationValue value;
				switch (property) {
				case PresentationProperty::BackgroundColor:
				case PresentationProperty::ImageColor:
				case PresentationProperty::TextColor:
					value = PresentationValue::FromColor(engine::core::Color3{time, 1.0f - time, 0.5f});
					break;
				case PresentationProperty::Position:
				case PresentationProperty::Size:
					value = PresentationValue::FromUDim2(engine::core::UDim2{time, time, 1.0f - time, -time});
					break;
				default:
					value = PresentationValue::FromNumber(time * 360.0f);
					break;
				}
				REQUIRE(track.Add(PresentationKey{time, value}));
			}
			REQUIRE(playback.Clip.AddTrack(track));
		}

		for (size_t index = 0; index < UIAnimation::MAXIMUM_MARKERS; index++) {
			std::string name(UIAnimation::MAXIMUM_MARKER_NAME_BYTES - 1, 'm');
			name.push_back(static_cast<char>('a' + index));
			REQUIRE(playback.Clip.AddMarker(
				AnimationMarker{
					Name(name),
					static_cast<float>(index) / static_cast<float>(UIAnimation::MAXIMUM_MARKERS - 1),
				}
			));
		}
		return playback;
	}

	// What the default table says about one name, or nothing when it says
	// nothing.
	const engine::replication::ReplicatedComponent *Row(std::string_view name) {
		for (const auto &component : engine::replication::DefaultReplicatedComponents()) {
			if (component.Name == name) {
				return &component;
			}
		}
		return nullptr;
	}

	// Every name this process has registered, so a walk can ask about all of
	// them.
	//
	// **Called before the table is read, because the table is a function-local
	// static built on first use.** In a host it is built after start-up has
	// registered everything; here it is built by whichever case runs first, and
	// a case that asked before registering would assert over an empty span.
	void RegisterEverything() {
		engine::scene::EnsureClassTree();
		engine::scene::RegisterSceneComponents();
		engine::physics::RegisterPhysicsComponents();
		(void)engine::gui::RegisterGuiClasses();
		engine::effects::RegisterEffectClasses();
		(void)engine::script::ScriptClass();
	}
}

TEST_CASE("every interface, script and effect component is classified", "[client][replication][defaults]") {
	RegisterEverything();

	// **`AGENTS.md` rule 6 for the sets that cross**, and
	// the same check `engine.replication.defaults` makes for `ecs.` - here rather
	// than there because `replication` links none of those modules and must
	// not, so that suite can only ask about spellings it registers itself.
	//
	// A component added to either module is a red suite until somebody decides
	// whether a client should be shown it. That decision is the one this whole
	// change is about: a `gui.Resolved` that crossed would be the server's window
	// deciding a client's layout, and a `script.SourceCache` that crossed would
	// be every client holding the server's programs.
	for (size_t index = 0; index < engine::ecs::Components::Count(); index++) {
		const engine::ecs::TypeDescriptor &type =
			engine::ecs::Components::Describe(engine::ecs::ComponentId{static_cast<uint32_t>(index)});

		const std::string_view name = type.Name.Text();
		if (!name.starts_with("gui.") && !name.starts_with("script.") && !name.starts_with("effects.")) {
			continue;
		}

		INFO("component: " << name);

		// Viewer-local interface rows are what the machine looking at the world
		// works out for itself, and the world's script table is a resource that
		// could only ever cross whole. Everything else is authored and crosses.
		//
		// `gui.ScrollState` joined the four at v0.18 and is `gui.Resolved`'s case
		// for one class: the pixel canvas, the visible window and the thumb
		// rectangles are all derived from an `AbsoluteSize` that belongs to the
		// display doing the looking.
		//
		// **`gui.PageMotion` and `gui.ScrollMotion` joined at v0.17 on a
		// stronger ground than any of those.** The others are local because
		// they are re-derived from what was sent; these two hold a reading of
		// *this* process's monotonic clock, which is not a quantity that means
		// anything anywhere else. A client handed the authority's `StartedAt`
		// would evaluate a page tween against that machine's uptime. What
		// crosses is the destination - `CurrentPage` and `CanvasPosition` - and
		// each end animates to it on its own clock, which is also what makes a
		// client that dropped a packet arrive rather than stutter.
		//
		// **`gui.Canvas` joined at v0.19 and it should have joined with
		// `gui.Resolved`.** `gui::Layout` writes the two on the same collector
		// in the same block - the canvas rectangle, and then
		// `Resolved::AbsolutePosition` and `::AbsoluteSize` taken straight off
		// it - and `Components.hpp` says of `Canvas` in its own words that it
		// "holds the resolved rectangle rather than any authored field". Only
		// the exclusion was missing, so for four versions the authority's screen
		// rectangle crossed to every client and was overwritten by that client's
		// next layout pass. This case is what would have caught it and did not,
		// because the list it compares against was written from the same
		// oversight.
		// **`script.ScriptClock` joined at v0.23 and it is `script.SourceCache`'s
		// case for scheduling state.** A world resource holding this world's
		// script rate, its unspent accumulator and the tick last observed -
		// a reading of this process's cadence, in `gui.PageMotion`'s sense
		// rather than a fact about the world. The replica runs its own
		// scripts on its own clock.
		// Capture and teleport callbacks are retained VM handles that a replica
		// cannot reconstruct. The teleport outbox is unsent client traffic that
		// the authority must never echo into another client.
		// Event narratives are world-local data-factory records with no replication
		// row. A capture consumer asks its own world for them, so sending the
		// authority's declared observations to every gameplay replica is wrong.
		// Portal contact requests and native input queues belong to the authority's tick exchange.
		// Portal observation rings are process-local evidence, as event narratives are.
		// Text composition, binding results, virtual focus and anchors, presentation
		// samples, and resolved styles are derived from one viewer's input, source
		// revisions, timeline, or display. Their authored inputs cross separately.
		// Where a viewer is in a video, and what its player reported, are that viewer's.
		// So are what its pointer is over and which images its textures hold.
		// NPC decisions and perception are authority-side combat state; pending
		// admissions are bound to one runtime and tick. Procedural authority and
		// published artifacts stay with that world, while scene regions are derived
		// geometry and the queue owner is a process-local handle. Baked references
		// drive only local-world delivery; the client content pump refuses replicas.
		// Teleport handoffs hold other clients' keys and live connections' tokens,
		// and a `TeleportOptions` holds an access code. The rest of the teleport
		// state is each world's own.
		// A source root is a folder on this machine; Studio hands each Play
		// client its own rather than sending the authority's.
		// The translation catalogue is built from tables that cross, and a
		// `Translator` is made by each run and each client for itself.
		// Chat state is per connection: a message crosses as a user-lane copy
		// addressed to its recipients, never as the authority's whole log.
		// `RemoteEvent` calls wait in queues that belong to one end of one link, and so do
		// those for another shard.
		// `game` has no entity to replicate, so its attributes are each world's own.
		// Raw device samples wait in the process whose scripts or bridge pushed them, and
		// a virtual device's place among the input actions is that machine's player's.
		// A socket belongs to the runtime that opened it, and its address is not a
		// client's business.
		const bool excluded =
			name == "gui.Canvas" || name == "gui.CanvasTransform" || name == "gui.Resolved" ||
			name == "gui.SpatialCanvas" || name == "gui.GuiServiceState" || name == "gui.ScrollState" ||
			name == "gui.PageMotion" || name == "gui.ScrollMotion" || name == "gui.SettingsMenuExtensions" ||
			name == "gui.TextCompositionState" || name == "gui.BindingOutput" ||
			name == "gui.BindingDependency" || name == "gui.VirtualFocusState" ||
			name == "gui.VirtualAnchorState" || name == "gui.PresentationState" ||
			name == "gui.ResolvedStyle" || name == "gui.VideoPlayback" || name == "gui.VideoEvents" ||
			name == "gui.PointerInteraction" || name == "gui.LoadedImages" || name == "script.SourceCache" ||
			name == "script.ScriptClock" || name == "script.DataCaptureDriver" ||
			name == "script.EventNarratives" || name == "script.TeleportRequestHandler" ||
			name == "script.TeleportRequestOutbox" || name == "script.TeleportHandoffs" ||
			name == "script.TeleportFlights" || name == "script.TeleportNoticeLog" ||
			name == "script.TeleportBaggage" || name == "script.TeleportOptions" ||
			name == "script.PortalTransfers" || name == "script.PortalContactRequests" ||
			name == "script.PortalPlayerInput" || name == "script.PortalObservationLog" ||
			name == "script.NpcPerception" || name == "script.NpcBehaviour" ||
			name == "script.NpcCadencePending" || name == "script.ProceduralAuthority" ||
			name == "script.ProceduralPublished" || name == "script.ProceduralSceneRegion" ||
			name == "script.ProceduralQueueOwner" || name == "script.BakedProceduralReference" ||
			name == "script.SourceRoot" || name == "script.TextChatState" ||
			name == "script.CharacterControllerHost" || name == "gui.LocalizationCache" ||
			name == "gui.LayoutMemory" || name == "gui.ScreenAreas" || name == "script.Translator" ||
			name == "script.RemoteTraffic" || name == "script.ShardCalls" ||
			name == "script.DataModelAttributes" || name == "script.VirtualDeviceIngress" ||
			name == "script.VirtualDeviceActions" || name == "script.WebSocket" ||
			name == "script.WebSocketServer" ||
			// What each machine that draws makes for itself.
			name == "effects.EmitterSlot" || name == "effects.ParticleSystem" ||
			name == "effects.RibbonBuffer" || name == "effects.FaceImages" ||
			name == "effects.BeamCadenceCache" || name == "effects.TrailHistory" ||
			name == "effects.DecalFade" || name == "effects.DecalPool" || name == "effects.EffectRuns" ||
			name == "effects.InterfaceEmitterSlot" || name == "effects.InterfaceParticles";

		CHECK((excluded == (Row(name) == nullptr)));
	}
}

TEST_CASE(
	"the four variable-storage components are observed and the rest are signed",
	"[client][replication][defaults]"
) {
	RegisterEverything();

	// A `std::string`'s object representation is a pointer, so a signature over
	// one answers about the allocation rather than about the text. These are the
	// rows that hold one, and `Authority::Survey` is what turns the observation
	// on for them - a detector declared without it sends nothing and says
	// nothing.
	REQUIRE(Row("gui.Label") != nullptr);
	REQUIRE(Row("gui.Entry") != nullptr);
	REQUIRE(Row("gui.VirtualCollection") != nullptr);
	REQUIRE(Row("script.Program") != nullptr);

	CHECK(Row("gui.Label")->Detection == engine::replication::ChangeDetection::Observed);
	CHECK(Row("gui.Entry")->Detection == engine::replication::ChangeDetection::Observed);
	CHECK(Row("gui.VirtualCollection")->Detection == engine::replication::ChangeDetection::Observed);
	CHECK(Row("script.Program")->Detection == engine::replication::ChangeDetection::Observed);

	// And the ordinary interface row is signed, because a `UDim2` is bytes and a
	// script writes it once.
	REQUIRE(Row("gui.Element") != nullptr);
	CHECK(Row("gui.Element")->Detection == engine::replication::ChangeDetection::Signature);

	// **The suppressor, which is what keeps a person's typing.** A `TextBox` is
	// the only class carrying a `gui.Entry`, so it is the tag that says "the two
	// ends are meant to disagree about this row" - and an entity carrying it is
	// out of the audit entirely, which is the other half of the same answer.
	REQUIRE(Row("gui.Label")->Suppressors.size() == 1);
	CHECK(Row("gui.Label")->Suppressors.front() == "gui.Entry");
	CHECK(Row("gui.Element")->Suppressors.empty());
}

TEST_CASE("a LocalScript authored on the authority runs on the client", "[client][replication][scripting]") {
	Link link;

	// **The program is in the authority's `SourceCache` and nowhere else.**
	// `MakeScript` names a path; no file of that name exists beside this binary,
	// so a client that could not read the text would run nothing and the log
	// would be empty. That is the whole assertion.
	link.Program(
		"Authored",
		link.ContainerOf(engine::scene::PLAYER_SCRIPTS_NAME),
		"local log = Instance.new('Folder', workspace)\n"
		"log.Name = 'ClientScriptLog'\n"
		"log:SetAttribute('log', 'ran')\n"
	);

	REQUIRE(link.Join());
	link.Settle();

	INFO(link.ReplicaScripts->LastError());
	CHECK(link.Log() == "ran");
	const Entity log =
		link.Replica.FindFirstChild(engine::scene::WorkspaceOf(link.Replica), "ClientScriptLog");
	REQUIRE(log != NULL_ENTITY);
	CHECK(Store::IsPredicted(log));
	CHECK(engine::ecs::IsClientLocalInstance(link.Replica, log));
	CHECK(
		link.World.FindFirstChild(engine::scene::WorkspaceOf(link.World), "ClientScriptLog") == NULL_ENTITY
	);
}

TEST_CASE("the program crosses and not a path the client could open", "[client][replication][scripting]") {
	Link link;

	const Entity authored =
		link.Program("Carried", link.ContainerOf(engine::scene::PLAYER_SCRIPTS_NAME), "return 1\n");

	REQUIRE(link.Join());
	link.Settle();

	// The row itself, on the client's copy of the instance - reached by the
	// *same handle*, because an `ecs::Entity` is the one thing
	// `replication/AGENTS.md` says crosses as a number rather than as a name.
	const auto *program = link.Replica.Get<engine::script::Program>(authored);
	REQUIRE(program != nullptr);
	CHECK(program->Path == Name("Carried.luau"));
	CHECK(program->Text == "return 1\n");

	// And the container it names, so the client knows *which* program the
	// instance runs rather than only what one of them says.
	const auto *container = link.Replica.Get<engine::script::LuaSourceContainer>(authored);
	REQUIRE(container != nullptr);
	CHECK(container->Path == Name("Carried.luau"));
}

TEST_CASE("a Script's program never becomes a row at all", "[client][replication][scripting]") {
	Link link;

	// A server script, in a container a client can see. The class is the whole
	// of the rule: `MirrorSourcePrograms` writes a row for a `LocalScript` and a
	// `ModuleScript` and for nothing else, so a server's program cannot cross
	// however interest is configured.
	{
		engine::script::SourceCache cache;
		cache.Set(Name("Secret.luau"), "-- the server's business\n");
		link.World.SetResource(cache);
	}

	const Entity secret = engine::script::MakeScript(link.World, "Secret.luau", "Secret", false);
	REQUIRE(secret != NULL_ENTITY);
	REQUIRE(link.World.SetParent(secret, engine::scene::WorkspaceOf(link.World)));

	REQUIRE(link.Join());
	link.Settle();

	CHECK(link.World.Get<engine::script::Program>(secret) == nullptr);
	CHECK(link.Replica.Get<engine::script::Program>(secret) == nullptr);
}

TEST_CASE("a disabled script arrives disabled", "[client][replication][scripting]") {
	Link link;

	const Entity off = link.Program(
		"Stopped",
		link.ContainerOf(engine::scene::PLAYER_SCRIPTS_NAME),
		"local log = Instance.new('Folder', workspace)\n"
		"log.Name = 'ClientScriptLog'\n"
		"log:SetAttribute('log', 'ran')\n"
	);
	link.World.Set(off, engine::script::Disabled{});

	REQUIRE(link.Join());
	link.Settle();

	// **A tag is a component with no bytes, and that is not the same as a
	// component with no serialisation.** It was read as one until v0.15, so this
	// row was declared and never sent - and a client ran a script its author had
	// switched off.
	CHECK(link.Replica.Has<engine::script::Disabled>(off));
	CHECK(link.Log().empty());
}

TEST_CASE("a client hears a part of the server being fixed and let go", "[client][replication][scripting]") {
	Link link;

	// Of two parts that are treated alike the script listens to one.
	const Entity workspace = engine::scene::WorkspaceOf(link.World);
	const auto part = [&](std::string_view name) {
		const Entity made = link.World.CreateInstance(engine::scene::PartClass(), name);
		REQUIRE(link.World.SetParent(made, workspace));
		return made;
	};
	const Entity heard = part("Heard");
	const Entity twin = part("Twin");
	link.Program(
		"Listener",
		link.ContainerOf(engine::scene::PLAYER_SCRIPTS_NAME),
		"local log = Instance.new('Folder', workspace)\n"
		"log.Name = 'ClientScriptLog'\n"
		"log:SetAttribute('log', '')\n"
		"local part = workspace:WaitForChild('Heard')\n"
		"local function note(text) log:SetAttribute('log', log:GetAttribute('log') .. text .. ' ') end\n"
		"part.Changed:Connect(function(name)\n"
		"	if name == 'Anchored' then note('changed=' .. tostring(part.Anchored)) end\n"
		"end)\n"
		"part:GetPropertyChangedSignal('Anchored'):Connect(function()\n"
		"	note('signal=' .. tostring(part.Anchored))\n"
		"end)\n"
	);
	REQUIRE(link.Join());
	link.Settle();
	INFO(link.ReplicaScripts->LastError());
	REQUIRE(link.Log().empty());

	const auto components = [&](Entity entity) {
		const auto held = link.Replica.ComponentsOf(entity);
		return std::vector(held.begin(), held.end());
	};
	const auto still = components(heard);
	CHECK(still == components(twin));

	std::string expected;
	for (const bool anchored : {false, true, true, false, false, true}) {
		const bool moves = anchored == link.World.Has<engine::scene::Simulated>(heard);
		link.Tick([&] {
			for (const Entity each : {heard, twin})
				REQUIRE(link.World.SetProperty(each, Name("Anchored"), &anchored, sizeof(anchored)));
		});
		link.Settle(20);
		if (moves) {
			const std::string value = anchored ? "true " : "false ";
			expected += "changed=" + value + "signal=" + value;
		}
		CHECK(link.Log() == expected);

		// To be told is all that differs: the client holds the same rows of both,
		// so it steps, puts to sleep and draws them alike.
		CHECK(link.Replica.Has<engine::scene::Simulated>(heard) == !anchored);
		CHECK(components(heard) == components(twin));
		if (anchored) CHECK(components(heard) == still);
		const auto *here = link.Replica.Get<engine::scene::Transform>(heard);
		const auto *there = link.Replica.Get<engine::scene::Transform>(twin);
		REQUIRE((here != nullptr && there != nullptr));
		CHECK(here->Frame.Position == there->Frame.Position);
	}
}

TEST_CASE("an effect authored on the authority arrives with its settings", "[client][replication][effects]") {
	Link link;

	const Entity workspace = engine::scene::WorkspaceOf(link.World);
	const auto make = [&](const char *type, const char *name) {
		const Entity made =
			link.World.CreateInstance(engine::ecs::Classes::Find(Name(type)), std::string(name));
		REQUIRE(made != NULL_ENTITY);
		REQUIRE(link.World.SetParent(made, workspace));
		return made;
	};
	const Entity first = make("Attachment", "First");
	const Entity second = make("Attachment", "Second");
	const Entity beam = make("Beam", "Bolt");
	link.World.GetMutable<engine::effects::Beam>(beam)->Attachment0 = first;
	link.World.GetMutable<engine::effects::Beam>(beam)->Attachment1 = second;
	const Entity decal = make("Decal", "Sign");
	link.World.GetMutable<engine::effects::Decal>(decal)->Image = Name("sign.atex");
	const Entity emitter = make("ParticleEmitter", "Smoke");
	link.World.GetMutable<engine::effects::ParticleEmitter>(emitter)->Rate = 7.0f;
	const auto shard = Name("shard.amesh");
	REQUIRE(link.World.SetProperty(emitter, Name("Mesh"), &shard, sizeof(shard)));
	const Entity effect = make("VisualEffect", "Blast");
	link.World.GetMutable<engine::effects::VisualEffect>(effect)->Duration = 3.0f;
	const Entity event = make("EffectEvent", "Smoke");
	REQUIRE(link.World.SetParent(event, effect));
	link.World.GetMutable<engine::effects::EffectEvent>(event)->Target = emitter;
	link.World.GetMutable<engine::effects::EffectEvent>(event)->Count = 12;

	REQUIRE(link.Join());
	link.Settle();

	const auto *arrived = link.Replica.Get<engine::effects::Beam>(beam);
	REQUIRE(arrived != nullptr);
	CHECK(arrived->Attachment0 == first);
	CHECK(arrived->Attachment1 == second);
	const auto *sign = link.Replica.Get<engine::effects::Decal>(decal);
	REQUIRE(sign != nullptr);
	CHECK(sign->Image == Name("sign.atex"));
	REQUIRE(link.Replica.Get<engine::effects::ParticleEmitter>(emitter) != nullptr);
	REQUIRE(link.Replica.Get<engine::effects::ParticleMesh>(emitter) != nullptr);
	CHECK(link.Replica.Get<engine::effects::ParticleMesh>(emitter)->Mesh == shard);
	REQUIRE(link.Replica.Get<engine::effects::VisualEffect>(effect) != nullptr);
	CHECK(link.Replica.Get<engine::effects::VisualEffect>(effect)->Duration == 3.0f);
	REQUIRE(link.Replica.Get<engine::effects::EffectEvent>(event) != nullptr);
	CHECK(link.Replica.Get<engine::effects::EffectEvent>(event)->Target == emitter);
	CHECK(link.Replica.Get<engine::effects::EffectEvent>(event)->Count == 12);

	// Playing is a row like any other, so a watching client is told of it.
	REQUIRE(engine::effects::PlayEffect(link.World, effect));
	link.Settle();
	const auto *play = link.Replica.Get<engine::effects::EffectPlayback>(effect);
	REQUIRE(play != nullptr);
	CHECK(play->Playing);
	CHECK(play->Revision == link.World.Get<engine::effects::EffectPlayback>(effect)->Revision);
	REQUIRE(engine::effects::StopEffect(link.World, effect));
	link.Settle();
	CHECK_FALSE(link.Replica.Get<engine::effects::EffectPlayback>(effect)->Playing);

	// One switched while a client watches, and one made then.
	link.World.GetMutable<engine::effects::ParticleEmitter>(emitter)->Rate = 30.0f;
	const Name none;
	REQUIRE(link.World.SetProperty(emitter, Name("Mesh"), &none, sizeof(none)));
	const Entity late = make("Decal", "Late");
	link.World.GetMutable<engine::effects::Decal>(late)->Image = Name("late.atex");
	link.Settle();
	CHECK(link.Replica.Get<engine::effects::ParticleEmitter>(emitter)->Rate == 30.0f);
	CHECK_FALSE(link.Replica.Get<engine::effects::ParticleMesh>(emitter)->Mesh.IsValid());
	REQUIRE(link.Replica.Get<engine::effects::Decal>(late) != nullptr);
	CHECK(link.Replica.Get<engine::effects::Decal>(late)->Image == Name("late.atex"));
}

TEST_CASE("a 2D emitter of a hostile server arrives with values in range", "[client][replication][effects]") {
	Link link;
	const Entity emitter =
		link.World.CreateInstance(engine::ecs::Classes::Find(Name("ParticleEmitter2D")), "Sparks");
	REQUIRE(link.World.SetParent(emitter, engine::scene::WorkspaceOf(link.World)));
	auto &sent = *link.World.GetMutable<engine::effects::InterfaceEmitter>(emitter);
	sent.Shape = static_cast<engine::effects::InterfaceEmitterShape>(200);
	sent.Aim = static_cast<engine::effects::InterfaceEmitterAim>(200);
	sent.Blend = static_cast<engine::effects::ParticleBlend>(200);
	sent.EmissionAngle = std::numeric_limits<float>::quiet_NaN();
	sent.Spread = 40.0f;
	REQUIRE(link.Join());
	link.Settle();

	const auto *arrived = link.Replica.Get<engine::effects::InterfaceEmitter>(emitter);
	REQUIRE(arrived != nullptr);
	CHECK(arrived->Spread == 40.0f);
	CHECK(arrived->EmissionAngle == 0.0f);
	CHECK(arrived->Shape == engine::effects::InterfaceEmitterShape::Point);
	CHECK(arrived->Aim == engine::effects::InterfaceEmitterAim::Angle);
	CHECK(arrived->Blend == engine::effects::ParticleBlend::Normal);

	// As a change to one that is there already, too.
	link.World.GetMutable<engine::effects::InterfaceEmitter>(emitter)->Blend =
		static_cast<engine::effects::ParticleBlend>(255);
	link.World.GetMutable<engine::effects::InterfaceEmitter>(emitter)->Spread = 50.0f;
	link.Settle();
	arrived = link.Replica.Get<engine::effects::InterfaceEmitter>(emitter);
	CHECK(arrived->Spread == 50.0f);
	CHECK(arrived->Blend == engine::effects::ParticleBlend::Normal);
}

// Plants never cross: the recipe does, and a harvest does.
TEST_CASE(
	"a planted layer arrives as its recipe and a harvest follows it", "[client][replication][vegetation]"
) {
	using namespace engine::vegetation;
	Link link;
	const Entity workspace = engine::scene::WorkspaceOf(link.World);
	const Entity layer = link.World.CreateInstance(VegetationLayerClass(), "Copse");
	REQUIRE(link.World.SetParent(layer, workspace));
	link.World.GetMutable<VegetationLayer>(layer)->Species = "Garden Birch";
	link.World.GetMutable<VegetationLayer>(layer)->Seed = 12;
	SpeciesRecipe birch = *FindBuiltInSpecies("Birch");
	birch.Name = "Garden Birch";
	birch.Height = 7.5f;
	REQUIRE(StoreSpecies(link.World, birch) != NULL_ENTITY);
	// What the authority streams for itself must stay there.
	const Entity trunk = link.World.Create();
	link.World.Set(trunk, VegetationRow{layer, 77});
	const Entity field = link.World.CreateInstance(engine::ecs::Classes::Find(Name("VegetationField")));
	REQUIRE(field != NULL_ENTITY);
	REQUIRE(
		engine::scene::SetFoliageBatches(
			link.World,
			field,
			engine::scene::BatchFoliage(Name("Vegetation.1"), {engine::scene::FoliageInstance{}})
		)
	);
	REQUIRE(link.World.SetParent(field, layer));

	REQUIRE(link.Join());
	link.Settle();
	REQUIRE(link.Replica.Get<VegetationLayer>(layer) != nullptr);
	CHECK(*link.Replica.Get<VegetationLayer>(layer) == *link.World.Get<VegetationLayer>(layer));
	SpeciesRecipe held;
	REQUIRE(FindSpecies(link.Replica, "Garden Birch", held));
	CHECK(held.Height == 7.5f);
	const auto nothing = [&] {
		CHECK(link.Replica.Query<const VegetationRow>().Count() == 0);
		CHECK(link.Replica.Query<const engine::scene::FoliageField>().Count() == 0);
		CHECK(Mirrored(link.Replica, layer, "VegetationField") == NULL_ENTITY);
	};
	nothing();

	const engine::core::Vector3 taken{4.0f, 1.0f, -3.0f};
	REQUIRE(ClearVegetation(link.World, layer, taken, 5.0f));
	link.World.GetMutable<VegetationLayer>(layer)->Season = 0.5f;
	// A field that changes while somebody watches is no more theirs than before.
	REQUIRE(
		engine::scene::SetFoliageBatches(
			link.World,
			field,
			engine::scene::BatchFoliage(Name("Vegetation.2"), {engine::scene::FoliageInstance{}})
		)
	);
	link.Settle();
	nothing();
	REQUIRE(link.Replica.Get<VegetationClearings>(layer) != nullptr);
	CHECK(IsCleared(*link.Replica.Get<VegetationClearings>(layer), taken));
	CHECK(link.Replica.Get<VegetationLayer>(layer)->Season == 0.5f);
	REQUIRE(RestoreVegetation(link.World, layer) == 1);
	link.Settle();
	CHECK_FALSE(IsCleared(*link.Replica.Get<VegetationClearings>(layer), taken));
}

// Each machine makes them from the recipes. A client that did not walked in a bare world
// with trunks it could not see.
TEST_CASE(
	"a replica makes the ground and the wood of a world round its own viewer",
	"[client][replication][vegetation]"
) {
	using namespace engine::vegetation;
	Link link;
	engine::scene::Terrain &recipe = engine::scene::TerrainOf(link.World);
	recipe.Seed = 3;
	recipe.Generator = Name("Hills");
	recipe.ChunkExtent = 32.0f;
	recipe.ChunkResolution = 8;
	recipe.VerticalExtent = 20.0f;
	recipe.ViewDistance = 40.0f;
	recipe.Enabled = true;
	const Entity layer = link.World.CreateInstance(VegetationLayerClass(), "Copse");
	REQUIRE(link.World.SetParent(layer, engine::scene::WorkspaceOf(link.World)));
	VegetationLayer &wood = *link.World.GetMutable<VegetationLayer>(layer);
	wood.Species = "Birch";
	wood.ViewDistance = 24.0f;
	wood.GroundDistance = 0.0f;
	wood.TemperatureVariation = wood.MoistureVariation = 0.0f;

	REQUIRE(link.Join());
	const engine::core::Vector3 eye{200.0f, 10.0f, 40.0f};
	(void)client::AimReplicaViewer(link.Replica, engine::core::CFrame(eye), {});
	size_t trees = 0, trunks = 0, chunks = 0;
	const engine::ecs::ClassId trunk = engine::ecs::Classes::Find(Name("VegetationTrunk"));
	for (int tick = 0; tick < 2000 && (trees == 0 || trunks == 0 || chunks == 0); ++tick) {
		link.Replica.AdvanceTick(FRAME_SECONDS);
		link.Tick();
		const VegetationStats stats = StatsOf(link.Replica, layer);
		trees = stats.Trees;
		trunks = 0;
		link.Replica.Each<const VegetationRow>([&](Entity entity, const VegetationRow &) {
			if (!link.Replica.IsA(entity, trunk)) return;
			const engine::core::Vector3 away =
				link.Replica.Get<engine::scene::Transform>(entity)->Frame.Position - eye;
			CHECK(std::hypot(away.X, away.Z) < 80.0f);
			++trunks;
		});
		chunks = link.Replica.CountMatching<engine::scene::TerrainChunk>();
		std::this_thread::sleep_for(std::chrono::microseconds(200));
	}
	CHECK(trees > 0);
	CHECK(trunks > 0);
	CHECK(chunks > 0);
	// They are the replica's own, and the authority is told of none.
	CHECK(link.World.CountMatching<VegetationRow>() == 0);
}

TEST_CASE("a ScreenGui authored on the authority arrives drawable", "[client][replication][gui]") {
	Link link;

	const Entity playerGui = link.ContainerOf(engine::gui::PLAYER_GUI);

	const Entity screen = link.World.CreateInstance(engine::gui::GuiClass("ScreenGui"), std::string("Hud"));
	REQUIRE(screen != NULL_ENTITY);
	REQUIRE(link.World.SetParent(screen, playerGui));

	const Entity label = link.World.CreateInstance(engine::gui::GuiClass("TextLabel"), std::string("Score"));
	REQUIRE(label != NULL_ENTITY);
	REQUIRE(link.World.SetParent(label, screen));

	engine::gui::Element element;
	element.Position = UDim2{0.0f, 10.0f, 0.0f, 10.0f};
	element.Size = UDim2{0.0f, 120.0f, 0.0f, 40.0f};
	link.World.Set(label, element);

	engine::gui::Label words;
	words.Text = "1000 points";
	link.World.Set(label, words);

	REQUIRE(link.Join());
	link.Settle();

	const Entity arrived = Mirrored(link.Replica, Mirrored(link.Replica, playerGui, "Hud"), "Score");
	REQUIRE(arrived != NULL_ENTITY);

	const auto *arrivedElement = link.Replica.Get<engine::gui::Element>(arrived);
	REQUIRE(arrivedElement != nullptr);
	CHECK(arrivedElement->Size.X.Offset == 120.0f);

	const auto *arrivedLabel = link.Replica.Get<engine::gui::Label>(arrived);
	REQUIRE(arrivedLabel != nullptr);
	CHECK(arrivedLabel->Text == "1000 points");

	// **Drawable, not merely present.** The rectangle a client draws is
	// `gui::Resolved`, which is deliberately *not* replicated - the layout that
	// produces it runs against this machine's display - so the row arriving is
	// only half the claim. The other half is that the client's own layout pass
	// turns it into a draw command.
	engine::gui::CompileRequest request;
	request.Display.Width = 800.0f;
	request.Display.Height = 600.0f;

	engine::gui::Layout(link.Replica, request.Display);

	engine::gui::Compiled list;
	list.Rebuild(link.Replica, request);

	bool drawn = false;
	for (const engine::gui::DrawCommand &command : list.Commands().Commands) {
		drawn = drawn || command.Text == "1000 points";
	}
	CHECK(drawn);
}

TEST_CASE(
	"an authored UIAnimation change reaches a replica through the bounded oversized row path",
	"[client][replication][gui]"
) {
	Link link;
	const Entity playerGui = link.ContainerOf(engine::gui::PLAYER_GUI);
	const Entity screen = link.World.CreateInstance(engine::gui::GuiClass("ScreenGui"), std::string("Hud"));
	REQUIRE(link.World.SetParent(screen, playerGui));
	const Entity modifier =
		link.World.CreateInstance(engine::gui::GuiClass("UIAnimation"), std::string("Open"));
	REQUIRE(link.World.SetParent(modifier, screen));

	REQUIRE(link.Join());
	link.Settle();

	const engine::gui::AnimationPlayback authored = FullAnimationPlayback();
	const engine::ecs::TypeDescriptor &descriptor =
		engine::ecs::Components::Describe(engine::ecs::Components::Of<engine::gui::AnimationPlayback>());
	CHECK(descriptor.MaximumSerialisedBytes > 1024);
	engine::core::ByteWriter bytes;
	descriptor.Write(bytes, &authored, 1);
	REQUIRE(bytes.Size() > 1024);

	// AnimationPlayback uses signature detection. The write occurs after the
	// preceding publish, so the next tick sees the authored bytes even though
	// the ordinary dirty bits are cleared at its head.
	link.World.Set(modifier, authored);
	link.Settle();

	const engine::gui::AnimationPlayback *arrived =
		link.Replica.Get<engine::gui::AnimationPlayback>(modifier);
	REQUIRE(arrived != nullptr);
	CHECK(arrived->Playing);
	CHECK(arrived->Clip.Tween == authored.Clip.Tween);
	CHECK(arrived->Clip.Tracks().size() == authored.Clip.Tracks().size());
	CHECK(arrived->Clip.Tracks().back().Keys().size() == engine::gui::PresentationTrack::MAXIMUM_KEYS);
	CHECK(arrived->Clip.Markers().size() == engine::gui::UIAnimation::MAXIMUM_MARKERS);
	CHECK(arrived->Clip.Markers().back().Name == authored.Clip.Markers().back().Name);
}

TEST_CASE(
	"an observed virtual collection page reaches a replica through the bounded oversized row path",
	"[client][replication][gui]"
) {
	Link link;
	const Entity playerGui = link.ContainerOf(engine::gui::PLAYER_GUI);
	const Entity screen = link.World.CreateInstance(engine::gui::GuiClass("ScreenGui"), std::string("Hud"));
	REQUIRE(link.World.SetParent(screen, playerGui));
	const Entity collection =
		link.World.CreateInstance(engine::gui::GuiClass("UIVirtualCollection"), std::string("Rows"));
	REQUIRE(link.World.SetParent(collection, screen));

	REQUIRE(link.Join());
	link.Settle();

	engine::gui::VirtualCollection authored;
	authored.ItemCount = 32;
	authored.Page.Records.reserve(authored.ItemCount);
	for (uint32_t index = 0; index < authored.ItemCount; index++) {
		engine::gui::VirtualRecord record;
		record.Key = "row" + std::to_string(index);
		engine::gui::VirtualField field;
		field.Name = "body";
		field.Value.Type = engine::ecs::PropertyType::String;
		field.Value.String = std::string(engine::gui::VirtualCollection::MAXIMUM_TEXT_BYTES, 'v');
		record.Fields.push_back(std::move(field));
		authored.Page.Records.push_back(std::move(record));
	}
	REQUIRE(engine::gui::ValidateVirtualCollection(authored));

	engine::core::ByteWriter bytes;
	REQUIRE(engine::gui::WriteVirtualCollection(bytes, authored));
	REQUIRE(bytes.Size() > 1024);

	// VirtualCollection is non-trivial and therefore observed. The write has to
	// occur after ClearChanges, which is the same point a source provider runs.
	link.Tick([&] { link.World.Set(collection, authored); });
	link.Settle();

	const engine::gui::VirtualCollection *arrived =
		link.Replica.Get<engine::gui::VirtualCollection>(collection);
	REQUIRE(arrived != nullptr);
	CHECK(arrived->Page.Records.size() == authored.Page.Records.size());
	CHECK(arrived->Page.Records.back().Key == authored.Page.Records.back().Key);
	CHECK(
		arrived->Page.Records.back().Fields.front().Value.String ==
		authored.Page.Records.back().Fields.front().Value.String
	);
}

TEST_CASE("the client's own keyboard focus does not cross", "[client][replication][gui]") {
	Link link;

	const Entity playerGui = link.ContainerOf(engine::gui::PLAYER_GUI);

	const Entity screen = link.World.CreateInstance(engine::gui::GuiClass("ScreenGui"), std::string("Hud"));
	REQUIRE(link.World.SetParent(screen, playerGui));

	const Entity box = link.World.CreateInstance(engine::gui::GuiClass("TextBox"), std::string("Entry"));
	REQUIRE(link.World.SetParent(box, screen));

	engine::gui::Element element;
	element.Size = UDim2{0.0f, 200.0f, 0.0f, 40.0f};
	link.World.Set(box, element);

	REQUIRE(link.Join());
	link.Settle();

	const Entity arrived = Mirrored(link.Replica, Mirrored(link.Replica, playerGui, "Hud"), "Entry");
	REQUIRE(arrived != NULL_ENTITY);

	// The authority focuses its own copy. `gui.GuiServiceState` is one row per
	// world, so replicating it would hand every client whichever box the server
	// - or another player - happened to be typing into.
	REQUIRE(engine::gui::Focus(link.World, box));
	link.Settle();

	CHECK(engine::gui::FocusedTextBox(link.World) == box);
	CHECK(engine::gui::FocusedTextBox(link.Replica) == NULL_ENTITY);
}

TEST_CASE("typing into a replicated TextBox survives what arrives next", "[client][replication][gui]") {
	Link link;

	const Entity playerGui = link.ContainerOf(engine::gui::PLAYER_GUI);

	const Entity root = link.World.CreateInstance(engine::gui::GuiClass("ScreenGui"), std::string("Hud"));
	REQUIRE(link.World.SetParent(root, playerGui));

	const Entity box = link.World.CreateInstance(engine::gui::GuiClass("TextBox"), std::string("Entry"));
	REQUIRE(link.World.SetParent(box, root));

	engine::gui::Element element;
	element.Size = UDim2{0.0f, 200.0f, 0.0f, 40.0f};
	link.World.Set(box, element);

	engine::gui::Label authored;
	authored.Text = "";
	link.World.Set(box, authored);

	REQUIRE(link.Join());
	link.Settle();

	const Entity arrived = Mirrored(link.Replica, Mirrored(link.Replica, playerGui, "Hud"), "Entry");
	REQUIRE(arrived != NULL_ENTITY);

	// Somebody types. `gui::Type` writes `Label::Text` in the replica - there is
	// no edit buffer anywhere else, which is `gui/AGENTS.md`'s rule - and it is
	// a component write rather than a property write, so the adopt-only store
	// permits it.
	REQUIRE(engine::gui::Focus(link.Replica, arrived));

	engine::gui::Typing typing;
	typing.Text = "hello";

	const engine::gui::TypeResult typed = engine::gui::Type(link.Replica, typing);
	CHECK(typed.Instance == arrived);
	CHECK(typed.Changed);

	// Long enough for several audit sweeps at the default cadence. Without the
	// `gui.Entry` suppressor this is where the typing goes: the authority holds
	// an empty string for the same row, the audit reports the box as divergent,
	// and the repair puts the authority's answer back on top of the person's.
	link.Settle(200);

	{
		const auto *held = link.Replica.Get<engine::gui::Label>(arrived);
		REQUIRE(held != nullptr);
		CHECK(held->Text == "hello");
	}

	// And the authority is not told, because a replica may not write to a bus.
	{
		const auto *authoritys = link.World.Get<engine::gui::Label>(box);
		REQUIRE(authoritys != nullptr);
		CHECK(authoritys->Text.empty());
	}

	// **Now the other direction, which is the sharper half.** A server script
	// writing `TextBox.Text` is an ordinary property write and marks the row
	// changed, so without the suppressor the next delta lands on top of what
	// somebody is in the middle of typing. With it, the authority's own copy
	// moves and the client's does not - and that is the trade being made rather
	// than an accident: a box a person is typing into belongs to the person.
	engine::gui::Label authoritys;
	authoritys.Text = "from the server";
	link.World.Set(box, authoritys);

	link.Settle(120);

	CHECK(link.World.Get<engine::gui::Label>(box)->Text == "from the server");

	const auto *stillTyped = link.Replica.Get<engine::gui::Label>(arrived);
	REQUIRE(stillTyped != nullptr);
	CHECK(stillTyped->Text == "hello");
}

TEST_CASE(
	"a forgotten visibility row leaves and returns without removing the predicted viewer",
	"[client][replication]"
) {
	Link link(false);
	const Entity playerGui = link.ContainerOf(engine::gui::PLAYER_GUI);
	const Entity screen =
		link.World.CreateInstance(engine::gui::GuiClass("ScreenGui"), std::string("Visibility"));
	REQUIRE(link.World.SetParent(screen, playerGui));
	const Entity watched =
		link.World.CreateInstance(engine::gui::GuiClass("TextLabel"), std::string("Watched"));
	REQUIRE(link.World.SetParent(watched, screen));
	engine::gui::Label label;
	label.Text = "before visibility changed";
	link.World.Set(watched, label);

	REQUIRE(link.Join());
	link.Settle();
	REQUIRE(link.Replica.Alive(watched));

	const Entity viewer = client::AimReplicaViewer(link.Replica, {}, {});
	REQUIRE(viewer != NULL_ENTITY);
	REQUIRE(Store::IsPredicted(viewer));

	bool visible = true;
	link.Server->Authority().SetInterest([watched, &visible](
											 engine::replication::ClientId, Entity entity, const Store &
										 ) { return entity != watched || visible; });

	visible = false;
	link.Settle();

	CHECK(link.World.Alive(watched));
	CHECK_FALSE(link.Replica.Alive(watched));
	CHECK(link.Replica.Alive(viewer));
	CHECK(link.Client->Forgotten().empty());

	visible = true;
	link.Settle();
	REQUIRE(link.Replica.Alive(watched));

	// The client has not drained the first structure when the server makes the
	// row visible again. Both structures arrive in the next connector poll.
	visible = false;
	link.World.Remove<engine::gui::Label>(watched);
	link.Publish();
	visible = true;
	link.Publish();
	link.Drain();

	CHECK(link.World.Alive(watched));
	CHECK(link.Replica.Alive(watched));
	CHECK(link.Replica.Get<engine::gui::Label>(watched) == nullptr);
	CHECK(link.Replica.Alive(viewer));
	CHECK(link.Client->Forgotten().empty());
}

TEST_CASE(
	"a script-authored field reaches replica scripts as authoritative state", "[client][replication][ecs]"
) {
	Link link;
	REQUIRE(link.WorldScripts->Run(R"(
		assert(World:DefineComponent("WeatherTest.State", {
			Position = "Vector3", ElapsedSeconds = "number", Energy = "number", Enabled = "boolean",
		}))
		assert(World:SetComponentTags("WeatherTest.State", {"replicated"}))
		local anchor = Instance.new("Part")
		anchor.Name = "WeatherAnchor"
		anchor.Parent = workspace
		anchor:SetComponent("WeatherTest.State", {
			Position = Vector3.new(37, 4, -12), ElapsedSeconds = 9.5, Energy = 0.8, Enabled = true,
		})
	)"));
	REQUIRE(link.Join());
	link.Settle();
	REQUIRE(link.ReplicaScripts->Run(R"(
		local state = workspace.WeatherAnchor:GetComponent("WeatherTest.State")
		assert(state ~= nil and state.Enabled)
		assert(state.Position == Vector3.new(37, 4, -12))
		assert(state.ElapsedSeconds == 9.5 and math.abs(state.Energy - 0.8) < 1e-5)
	)"));

	link.Tick([&] {
		REQUIRE(link.WorldScripts->Run(R"(
			workspace.WeatherAnchor:SetComponent("WeatherTest.State", {
				Position = Vector3.new(51, 4, -12), ElapsedSeconds = 10,
			})
		)"));
	});
	link.Settle();
	REQUIRE(link.ReplicaScripts->Run(R"(
		local state = workspace.WeatherAnchor:GetComponent("WeatherTest.State")
		assert(state.Position == Vector3.new(51, 4, -12))
		assert(state.ElapsedSeconds == 10 and math.abs(state.Energy - 0.8) < 1e-5)
	)"));
}

TEST_CASE("an unchanged script costs nothing per tick", "[client][replication][scripting]") {
	// **The audit is off for this one, and that is the measurement being
	// isolated rather than a thumb on the scale.** Anti-entropy sends a digest
	// per sweep whatever the world holds, so leaving it on would measure its
	// cadence; what this case is about is the delta path, which is where a
	// signature over a program would have shown up and where `Observed` costs a
	// dirty bit that nothing has set.
	Link link(false);

	// Ten programs of about a kilobyte each: the case the per-tick cost
	// question is about. A signature over these would be ten kilobytes of
	// hashing sixty times a second to learn that nobody has typed anything.
	const std::string body(1024, 'x');
	for (int index = 0; index < 10; index++) {
		link.Program(
			"Bulk" + std::to_string(index),
			link.ContainerOf(engine::scene::PLAYER_SCRIPTS_NAME),
			"--[[" + body + "]]\n"
		);
	}

	REQUIRE(link.Join());
	link.Settle(120);

	// **Zero, and it has to be zero rather than small.** `Observed` means the
	// dirty bits decide, and nothing has written a program since the mirror
	// filled the rows - so a quiet world with ten kilobytes of Luau in it sends
	// nothing at all. Measured over ticks after everything has been confirmed,
	// which is where `Signature` would still be hashing.
	size_t bytes = 0;
	for (int step = 0; step < 60; step++) {
		link.Tick();
		bytes += link.Server->Authority().Stats().Bytes;
	}

	CHECK(bytes == 0);
}

TEST_CASE(
	"an authority's animation graph and clip choices arrive where its predicting client reads them",
	"[client][replication][animation]"
) {
	Link link;
	REQUIRE(engine::script::InstallDefaultPlayerScripts(link.World) != NULL_ENTITY);
	const Entity storage =
		engine::scene::ServiceOf(link.World, engine::ecs::Classes::Find(Name("ReplicatedStorage")));
	REQUIRE(storage != NULL_ENTITY);
	engine::script::SourceCache cache;
	if (const auto *held = link.World.Resource<engine::script::SourceCache>()) {
		cache = *held;
	}
	cache.Set(Name("WalkGraph.luau"), "return { Probe = 'graph' }\n");
	link.World.SetResource(cache);
	const Entity module = engine::script::MakeModule(link.World, "WalkGraph.luau", "WalkGraph");
	REQUIRE(module != NULL_ENTITY);
	REQUIRE(link.World.SetParent(module, storage));
	REQUIRE(link.Join());
	link.Settle(10);

	// A server script swaps Walk for a new, unparented Animation and the graph
	// for the module, after the join, so they cross as one delta.
	const bool swapped = link.WorldScripts->Run(R"(
local PlayerModule = game:GetService('StarterPlayer'):FindFirstChild('StarterPlayerScripts'):FindFirstChild('PlayerModule')
local Animate = require(PlayerModule:FindFirstChild('CharacterController'):FindFirstChild('Animate'))
local clips = require(PlayerModule:FindFirstChild('Animations')).Get()
local stride = Instance.new('Animation')
stride.Name = 'Stride'
stride.RigId = 'R6'
stride.AnimationBuffer = clips.Run.AnimationBuffer
Animate.SetClip('Walk', stride)
Animate.SetGraph(game:GetService('ReplicatedStorage'):FindFirstChild('WalkGraph'))
)");
	INFO(link.WorldScripts->LastError());
	REQUIRE(swapped);
	link.Settle(3);

	// What `Animate` reads on the client: the revision, the module it can
	// require, and the clip by reference to the same Animation.
	const bool read = link.ReplicaScripts->Run(R"(
local storage = game:GetService('ReplicatedStorage')
local published = storage:FindFirstChild('AnimateGraph')
assert(published ~= nil, 'no AnimateGraph')
assert(published:GetAttribute('Revision') == 2, `revision {published:GetAttribute('Revision')}`)
local graph = published:FindFirstChild('Graph').Value
assert(graph == storage:FindFirstChild('WalkGraph'), 'graph module')
assert(require(graph).Probe == 'graph', 'graph program')
local walk = published:FindFirstChild('Clips'):FindFirstChild('Walk')
assert(walk.Value ~= nil and walk.Value.Name == 'Stride', 'walk clip')
assert(walk.Value.Parent == walk, 'unparented clip kept under its value')
assert(walk.Value.AnimationBuffer == storage:FindFirstChild('DefaultAnimations'):FindFirstChild('Run').AnimationBuffer, 'clip buffer')
)");
	INFO(link.ReplicaScripts->LastError());
	CHECK(read);
}

// A component with a hand-written codec and no hash is left off the wire unless
// somebody names it, and nothing is said when nobody does. An `AnimationBuffer`
// crossed that way for versions: the clip's name arrived and its keys did not.
TEST_CASE("every row a class holds crosses or is declared local", "[client][replication]") {
	engine::scene::RegisterSceneComponents();
	engine::scene::RegisterSceneClasses();
	(void)engine::gui::RegisterGuiClasses();
	engine::effects::RegisterEffectClasses();
	engine::vegetation::RegisterVegetationClasses();
	(void)engine::script::ScriptClass();
	std::vector<std::string_view> crossing;
	for (const engine::replication::ReplicatedComponent &row :
		 engine::replication::DefaultReplicatedComponents())
		crossing.push_back(row.Name);

	std::vector<std::string_view> forgotten;
	for (size_t index = 0; index < engine::ecs::Classes::Count(); index++) {
		const auto &info = engine::ecs::Classes::Describe(engine::ecs::ClassId{static_cast<uint32_t>(index)});
		for (const engine::ecs::ComponentId component : info.Set->Ids()) {
			const auto &type = engine::ecs::Components::Describe(component);
			const std::string_view name = type.Name.Text();
			if (type.Size == 0 || !type.Serialisable || engine::replication::LocalToTheClient(name) ||
				std::ranges::find(crossing, name) != crossing.end() ||
				std::ranges::find(forgotten, name) != forgotten.end())
				continue;
			forgotten.push_back(name);
		}
	}
	std::ranges::sort(forgotten);
	// Each machine's own particle blocks, trail points and decal fade, and the objects
	// one script makes and nobody else is told of.
	CHECK(
		forgotten == std::vector<std::string_view>{
						 "effects.DecalFade",
						 "effects.EmitterSlot",
						 "effects.InterfaceEmitterSlot",
						 "effects.TrailHistory",
						 "script.TeleportOptions",
						 "script.Translator",
						 "script.WebSocket",
						 "script.WebSocketServer"
					 }
	);
}
