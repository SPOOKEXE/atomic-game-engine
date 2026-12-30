// What the catalogue claims, against what the two VMs actually install.
//
// **This suite is the reason the catalogue is worth having.** A single list of
// services is only an improvement over two lists if something checks it against
// reality - otherwise it is a third place the same fact is written, and the
// least trustworthy of the three, because a row costs nothing to add and nothing
// to get wrong. What went before was exactly that failure without the list:
// Luau bound nine surface services and JavaScript bound five, four were
// reachable from one language and not the other, and the TypeScript declarations
// claimed two of the four anyway. Nobody noticed for two versions.
//
// So every case here asks a running VM rather than reading a header:
//
//   - a service the row says this language binds must be reachable by name
//   - a service it says the language does not bind must refuse, and the refusal
//     must say *which* language has it rather than "no such service"
//   - a name that is in no row at all must still get the old refusal
//
// **`game:GetService(name)` is the question, not the global.** That is what a
// script actually writes, it is the one path both languages share, and it is the
// only place a script can tell "absent" from "absent here".

#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/ServiceCatalogue.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <set>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.scripthost.servicecatalogue")

using engine::ecs::Store;
using engine::script::Binds;
using engine::script::Language;
using engine::script::MakeRuntime;
using engine::script::Runtime;
using engine::script::RuntimeLimits;
using engine::script::ScriptCapabilities;
using engine::script::ScriptOrigin;
using engine::script::ServiceAvailability;
using engine::script::ServiceDefinition;
using engine::script::ServiceLanguages;
using engine::script::Services;

namespace {
	Store Fresh(const char *name) {
		engine::scene::EnsureClassTree();
		engine::scene::RegisterSceneComponents();
		return Store(name);
	}

	// The one expression both languages spell nearly the same, so the two halves
	// of every case below differ by a colon and nothing else.
	std::string Fetch(Language language, const std::string &name) {
		return language == Language::Luau ? "return game:GetService('" + name + "') ~= nil"
										  : "game.GetService('" + name + "') !== undefined";
	}

	std::unique_ptr<Runtime> FullRuntime(Store &store, Language language) {
		engine::script::RuntimeLimits limits;
		limits.Role = engine::script::HostRole::OfBoth();
		limits.Role.Studio = true;
		return MakeRuntime(store, language, limits);
	}
}

TEST_CASE(
	"the catalogue names each service once, binds it in both languages and keeps every claim",
	"[scripting][services]"
) {
	// **Two rows for one name is one row that never installs.** Both would run,
	// the second would overwrite the first's global, and `FindService` would
	// answer with whichever came first - so the mask consulted by a refusal and
	// the installer that actually ran could describe different services.
	for (const ServiceDefinition &left : Services()) {
		size_t seen = 0;
		for (const ServiceDefinition &right : Services()) {
			seen += std::string(left.Name) == right.Name ? 1u : 0u;
		}
		INFO(left.Name);
		CHECK(seen == 1);
	}

	// **Every `Always` row binds both languages**, and the set of rows that do
	// not is empty and named: un-bind one and this fails saying which. The
	// refusal path is exercised by the case below against the one row that is
	// genuinely one language's.
	//
	// **Then the claim, checked against a live VM.** A row is a promise that a
	// script can reach that name; nothing but running one can keep it honest. A
	// row claiming a language whose installer is null would install nothing and
	// refuse with the general message, which this also catches.
	//
	// **Studio rows are skipped and that is not a hole.** `BreakpointService`
	// installs only when the runtime carries a debugger, which a plain
	// `MakeRuntime` does not - `engine.script.debugger` is where that pairing is
	// pinned, and asserting it here would be asserting the absence of a
	// debugger.
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		const ServiceLanguages want =
			language == Language::Luau ? ServiceLanguages::Luau : ServiceLanguages::JavaScript;

		Store store = Fresh("catalogue_present");
		const auto runtime = FullRuntime(store, language);
		REQUIRE(runtime != nullptr);

		std::set<std::string> unbound;
		for (const ServiceDefinition &definition : Services()) {
			if (definition.Availability != ServiceAvailability::Always) {
				continue;
			}
			if (!Binds(definition.Languages, want)) {
				unbound.insert(definition.Name);
				continue;
			}

			INFO(definition.Name);
			INFO((language == Language::Luau ? "luau" : "javascript"));
			const bool ok = runtime->Run(Fetch(language, definition.Name).c_str());
			INFO(runtime->LastError());
			CHECK(ok);
		}

		INFO((language == Language::Luau ? "luau" : "javascript"));
		CHECK(unbound == std::set<std::string>{});
	}
}

TEST_CASE(
	"runtime profiles gate host-sensitive services and an explicit set narrows them",
	"[scripting][services][security]"
) {
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		SECTION(language == Language::Luau ? "luau" : "javascript") {
			Store serverStore = Fresh("capability_server");
			RuntimeLimits serverLimits;
			serverLimits.Role = engine::script::HostRole::OfServer();
			const auto server = MakeRuntime(serverStore, language, serverLimits);
			REQUIRE(server != nullptr);
			CHECK(server->Can(ScriptCapabilities::Messaging));
			CHECK(server->Can(ScriptCapabilities::Input));
			CHECK(server->Run(Fetch(language, "MessagingService").c_str()));
			CHECK(server->Run(Fetch(language, "UserInputService").c_str()));

			Store clientStore = Fresh("capability_client");
			RuntimeLimits clientLimits;
			clientLimits.Role = engine::script::HostRole::OfClient();
			const auto client = MakeRuntime(clientStore, language, clientLimits);
			REQUIRE(client != nullptr);
			CHECK(client->Can(ScriptCapabilities::Input));
			CHECK(client->Can(ScriptCapabilities::Teleport));
			CHECK_FALSE(client->Can(ScriptCapabilities::Persistence));
			CHECK(client->Run(Fetch(language, "ContextActionService").c_str()));
			CHECK(client->Run(Fetch(language, "TeleportService").c_str()));
			CHECK_FALSE(client->Run(Fetch(language, "DataStoreService").c_str()));
			CHECK(client->LastError().find("'persistence' script capability") != std::string::npos);

			Store pluginStore = Fresh("capability_plugin");
			RuntimeLimits pluginLimits;
			pluginLimits.Role.Server = false;
			pluginLimits.Role.Client = false;
			pluginLimits.Role.Studio = true;
			pluginLimits.Origin = ScriptOrigin::Plugin;
			const auto plugin = MakeRuntime(pluginStore, language, pluginLimits);
			REQUIRE(plugin != nullptr);
			CHECK(plugin->Can(ScriptCapabilities::PluginHost));
			CHECK(plugin->Can(ScriptCapabilities::StudioDebug));
			CHECK_FALSE(plugin->Can(ScriptCapabilities::Messaging));
			CHECK_FALSE(plugin->Can(ScriptCapabilities::Teleport));
			CHECK_FALSE(plugin->Run(Fetch(language, "CrossWorldService").c_str()));
			CHECK(plugin->LastError().find("'messaging' script capability") != std::string::npos);

			// An explicit capability set narrows the automatic profile.
			Store narrowStore = Fresh("capability_override");
			RuntimeLimits narrowLimits;
			narrowLimits.Role = engine::script::HostRole::OfBoth();
			narrowLimits.Capabilities = ScriptCapabilities::World;
			const auto narrow = MakeRuntime(narrowStore, language, narrowLimits);
			REQUIRE(narrow != nullptr);
			CHECK(narrow->Run(Fetch(language, "RunService").c_str()));
			CHECK_FALSE(narrow->Run(Fetch(language, "UserInputService").c_str()));
			CHECK(narrow->LastError().find("'input' script capability") != std::string::npos);
			CHECK_FALSE(narrow->Run(Fetch(language, "DataStoreService").c_str()));
			CHECK(narrow->LastError().find("'persistence' script capability") != std::string::npos);
		}
	}
}

TEST_CASE(
	"a service the other language binds refuses by name, and one in no row the old way",
	"[scripting][services]"
) {
	// **The half that makes the mask worth carrying.** Saying "no such service"
	// for something that exists and is bound elsewhere sends an author to check
	// their spelling, which is the one place the answer is not.
	//
	// **`BreakpointService` is the one row left in that position, and it is a
	// feature gap rather than a binding one** - `Debugger::Add` refuses a `.js`,
	// `.mjs`, `.cjs`, `.ts` or `.tsx` chunk outright, so a JavaScript binding
	// would answer "nothing can be armed" to everything. It is a `Studio` row, so
	// a plain `MakeRuntime` installs it in neither VM; what is being asserted
	// here is the *catalogue's* answer, which is a language refusal in JavaScript
	// and an ordinary absence in Luau.
	Store store = Fresh("catalogue_absent");
	const auto runtime = FullRuntime(store, Language::JavaScript);
	REQUIRE(runtime != nullptr);

	const ServiceDefinition *breakpoints = engine::script::FindService("BreakpointService");
	REQUIRE(breakpoints != nullptr);
	REQUIRE_FALSE(Binds(breakpoints->Languages, ServiceLanguages::JavaScript));

	CHECK_FALSE(runtime->Run(Fetch(Language::JavaScript, "BreakpointService").c_str()));
	CHECK(runtime->LastError().find("not bound for JavaScript") != std::string::npos);

	// **The catalogue must not swallow a typo.** A refusal naming a language is
	// only useful because it is narrower than the general one; if every miss
	// got it, it would say nothing. `MarketplaceService` is a real Roblox
	// service this engine does not have, which is exactly the case an author
	// migrating a place hits.
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		Store unknownStore = Fresh("catalogue_unknown");
		const auto unknown = FullRuntime(unknownStore, language);
		REQUIRE(unknown != nullptr);

		CHECK_FALSE(unknown->Run(Fetch(language, "MarketplaceService").c_str()));
		CHECK(unknown->LastError().find("not a service this engine provides") != std::string::npos);
	}
}

TEST_CASE("every service member is reachable in both languages", "[scripting][services]") {
	// **Every member, not only every service.** The cases above ask
	// whether a *service* is reachable, which is what the catalogue claims; this
	// asks whether every *member* of one is, which the catalogue cannot claim
	// because a language mask is per service. A method declared in `engine.d.ts`,
	// present in Luau and absent in JavaScript lives in that gap.
	//
	// **A hand-written list, deliberately, and it is the point rather than a
	// duplicate.** Reading the surfaces back would assert that the installers
	// install what the surfaces say, which is a tautology: both walks read the
	// same span. What is worth checking is that the *engine* offers what a
	// script author was told it offers, so the list is written here from the
	// declaration files and asked of a running VM.
	struct Surface {
		const char *Service;

		// Members that must be callable.
		std::vector<const char *> Methods;

		// Signals and live properties: reachable and not functions.
		std::vector<const char *> Values;

		// A write-only property still has to be installed. Its getter may answer
		// nil, so reach it by assigning the shape its setter accepts.
		std::vector<const char *> WritableValues = {};
	};

	const std::vector<Surface> SURFACES = {
		{"MessagingService", {"PublishAsync", "SubscribeAsync"}, {}},
		{"TeleportService",
		 {"Teleport",
		  "TeleportAsync",
		  "TeleportPartyAsync",
		  "TeleportToPlaceInstance",
		  "TeleportToPrivateServer",
		  "TeleportToSpawnByName",
		  "ReserveServerAsync",
		  "ReserveServer",
		  "GetLocalPlayerTeleportData",
		  "GetArrivingTeleportGui",
		  "SetTeleportGui",
		  "SetTeleportSetting",
		  "GetTeleportSetting"},
		 {"TeleportResult", "TeleportInitFailed", "LocalPlayerArrivedFromTeleport"},
		 {"TeleportRequested"}},
		{"MemoryStoreService", {"GetAsync", "SetAsync", "UpdateAsync", "RemoveAsync"}, {}},
		{"DataStoreService", {"GetAsync", "SetAsync", "RemoveAsync"}, {}},
		{"CrossWorldService", {"OpenChannel", "CloseChannel", "SendAsync"}, {}},
		{"WebSocketService", {"Connect", "Listen"}, {}},
		{"RunService", {"IsServer", "IsClient", "IsStudio", "IsReplica"}, {"Heartbeat", "RenderStepped"}},
		{"UserInputService",
		 {"IsKeyDown",
		  "IsMouseButtonPressed",
		  "GetMouseLocation",
		  "GetMouseDelta",
		  "GetKeysPressed",
		  "GetMouseButtonsPressed",
		  "GetLastInputType",
		  "GetFocusedTextBox",
		  "GetConnectedGamepads",
		  "GetGamepadState",
		  "GetSupportedGamepadKeyCodes",
		  "IsGamepadButtonDown"},
		 {"MouseBehavior",
		  "MouseIconEnabled",
		  "MouseDeltaSensitivity",
		  "KeyboardEnabled",
		  "MouseEnabled",
		  "GamepadEnabled",
		  "TouchEnabled",
		  "VREnabled",
		  "AccelerometerEnabled",
		  "GyroscopeEnabled",
		  "InputBegan",
		  "InputEnded",
		  "InputChanged",
		  "GamepadConnected",
		  "GamepadDisconnected",
		  "WindowFocused",
		  "WindowFocusReleased",
		  "LastInputTypeChanged"}},
		{"PhysicsService",
		 {"CollisionGroupSetCollidable",
		  "CollisionGroupsAreCollidable",
		  "GetCollisionGroup",
		  "GetCollisionGroups",
		  "RegisterCollisionGroup",
		  "RenameCollisionGroup",
		  "UnregisterCollisionGroup"},
		 {"CollisionGroupCount"}},
		{"VRService",
		 {"GetUserCFrame", "GetUserCFrameEnabled", "RecenterUserHeadCFrame"},
		 {"VREnabled", "UserCFrameChanged"}},
		{"ContextActionService",
		 {"BindAction",
		  "BindActionAtPriority",
		  "UnbindAction",
		  "UnbindAllActions",
		  "GetBoundActionInfo",
		  "GetAllBoundActionInfo"},
		 {}},
		{"SettingsService", {"SetMenuAction", "RemoveMenuAction", "ClearMenuActions"}, {}},
		{"ContentService",
		 {"GetMeshes",
		  "GetPublishedMeshes",
		  "GetMeshTextures",
		  "GetMeshSize",
		  "GetTextures",
		  "GetFlipbook",
		  "GetTriangleCount",
		  "GetBuiltInLensShaders"},
		 {}},
		{"ComputeService",
		 {"NoiseGridAsync",
		  "StockGraph",
		  "DefineGraph",
		  "SubmitGraph",
		  "PollGraph",
		  "ReadGraphResult",
		  "CancelGraph",
		  "ReleaseGraph"},
		 {}},
		{"DataSceneService",
		 {"GetCapabilities",
		  "GetSceneSnapshot",
		  "GetCameraRenderingData",
		  "GetEditableImageMetadata",
		  "GetCaptureChannels",
		  "Capture",
		  "PollCapture",
		  "CancelCapture",
		  "GetCaptureBuffer",
		  "ReleaseCapture",
		  "RequestLifecycle",
		  "PollLifecycle",
		  "ReleaseLifecycle",
		  "GetResources",
		  "Raycast",
		  "OverlapAABB",
		  "OverlapOBB",
		  "GetColliderBev",
		  "GetFilledOccupancy"},
		 {}},
		{"CollectionService",
		 {"AddTag",
		  "RemoveTag",
		  "HasTag",
		  "GetTagged",
		  "GetTags",
		  "GetAllTags",
		  "GetInstanceAddedSignal",
		  "GetInstanceRemovedSignal"},
		 {"TagAdded", "TagRemoved"}},
		{"MaskService",
		 {"Paint",
		  "Erase",
		  "PaintStroke",
		  "Fill",
		  "Clear",
		  "Sample",
		  "SamplePoints",
		  "GetMasks",
		  "GetPainted",
		  "GetArea",
		  "Scatter",
		  "ScatterBuffer",
		  "SetMaskColor",
		  "GetMaskColor",
		  "GetMaskChangedSignal"},
		 {}},
		{"HttpService", {"JSONEncode", "JSONDecode", "GenerateGUID", "UrlEncode"}, {}},
		{"TweenService", {"GetValue", "Create"}, {}},
		{"Debris", {"AddItem"}, {}},
		{"UpdateCadenceService",
		 {"Configure",
		  "SetCombat",
		  "BeginUpdate",
		  "CommitPerception",
		  "CommitBehaviour",
		  "Perception",
		  "Behaviour",
		  "CombatReady",
		  "Cover"},
		 {}},
		{"AffordanceService", {"FindAffordance", "GetNearestInteractable", "Interact", "GetClimbing"}, {}},
		{"AutomationService",
		 {"MoveMouse",		   "MoveMouseBy",	  "Click",
		  "MouseDown",		   "MouseUp",		  "Scroll",
		  "KeyDown",		   "KeyUp",			  "TapKey",
		  "HoldKey",		   "TypeText",		  "SetThumbstick",
		  "TouchTap",		   "TouchDrag",		  "ReleaseAll",
		  "GetViewportSize",   "GetGuiPoint",	  "GetGuiAtPoint",
		  "FindGui",		   "FindAllGui",	  "GetInteractiveGui",
		  "WorldToScreen",	   "GetWorldAtPoint", "GetVisibleParts",
		  "GetCharacterState", "GetHeldInput",	  "GetStatus",
		  "WaitForGui",		   "WaitUntilIdle"},
		 {"OnStopped"}},
		{"VirtualDeviceService",
		 {"DefineDevice", "GetDefinitions", "GetDefinition", "GetDevices", "GetDevice"},
		 {"OnDeviceConnected", "OnDeviceDisconnected"}},
		{"InputActionService",
		 {"GetActionValue",	 "GetActionState", "IsActionActive",	"GetActionSignal",
		  "GetActions",		 "AddMap",		   "CreateAction",		"RemoveAction",
		  "CreateContext",	 "RemoveContext",  "AddBinding",		"RemoveBinding",
		  "PushContext",	 "PopContext",	   "EnableContext",		"GetActiveContexts",
		  "GetLocalPlayers", "AddLocalPlayer", "RemoveLocalPlayer", "GetDevices",
		  "AssignDevice",	 "GetBindings",	   "GetBindingDisplay", "SetBinding",
		  "ResetBindings",	 "GetConflicts",   "BeginRebind",		"ResolveRebind",
		  "CancelRebind",	 "GetRebind",	   "GetAccessibility",	"SetAccessibility",
		  "PlayRumble",		 "StopRumble",	   "OpenControls",		"SetControl",
		  "ReleaseControls", "CloseControls"},
		 {"ActionStarted",
		  "ActionPerformed",
		  "ActionChanged",
		  "ActionCompleted",
		  "ActionCancelled",
		  "DeviceAssigned",
		  "DeviceUnassigned",
		  "DeviceActivated",
		  "BindingsChanged",
		  "RebindChanged"}},
		{"VegetationService",
		 {"GetSpecies",
		  "GetBiomes",
		  "GetRecipe",
		  "InventRecipe",
		  "SetRecipe",
		  "CreatePlant",
		  "CreatePlantMesh",
		  "GetPlantsNear",
		  "Harvest",
		  "Clear",
		  "Restore",
		  "Trample",
		  "GetTrample",
		  "SampleClimate",
		  "GetGroundColor",
		  "Refresh",
		  "GetStats"},
		 {"PlantsCleared", "PlantsRestored", "LayerGrown"}},
		{"ScatterService", {"GetPresets", "Read", "Write", "Add", "Take", "Sample", "GetBiomesAt"}, {}},
		{"ProceduralService",
		 {"ConfigureForestVillage",
		  "SetSource",
		  "RemoveSource",
		  "SetSpline",
		  "RemoveSpline",
		  "SetOverride",
		  "RemoveOverride",
		  "Generate",
		  "UseBaked",
		  "Progress",
		  "Cancel",
		  "Publish",
		  "Release"},
		 {}},
		{"NodeGraphService",
		 {"CreateRegistry",
		  "DefineType",
		  "DefineNode",
		  "CreateGraph",
		  "AddNode",
		  "RemoveNode",
		  "Link",
		  "Unlink",
		  "SetParam",
		  "MoveNode",
		  "SetBypass",
		  "GetNodes",
		  "GetLinks",
		  "Validate",
		  "CreateRunner",
		  "SetHook",
		  "Run",
		  "Output",
		  "CreateView",
		  "SetViewTheme",
		  "SetViewRun",
		  "GetDrawCommands",
		  "RenderView",
		  "SyncView",
		  "Destroy",
		  "ObjectCount",
		  "ThemeNames",
		  "Domains",
		  "SetCollapsed",
		  "Save",
		  "Load",
		  "OpenImageGraph",
		  "WriteImageGraph",
		  "OpenProcedural",
		  "HostGraphNames",
		  "OpenHostGraph",
		  "ResetView",
		  "InsertMatches",
		  "LinkInserted"},
		 {}},
	};

	// **Every `Always` row appears above.** A service added to the catalogue and
	// not to this list would otherwise be checked by nothing here, which is the
	// silent half of the failure this suite exists for.
	std::set<std::string> listed;
	for (const Surface &surface : SURFACES) {
		listed.insert(surface.Service);
	}
	std::set<std::string> expected;
	for (const ServiceDefinition &definition : Services()) {
		if (definition.Availability == ServiceAvailability::Always) {
			expected.insert(definition.Name);
		}
	}
	CHECK(listed == expected);

	for (const Language language : {Language::Luau, Language::JavaScript}) {
		Store store = Fresh("catalogue_members");
		const auto runtime = FullRuntime(store, language);
		REQUIRE(runtime != nullptr);

		for (const Surface &surface : SURFACES) {
			// **The probe raises rather than answering, because `Run` reports
			// whether a chunk *ran*.** A script returning `false` ran perfectly
			// well, so `return typeof(x) == 'function'` passes whatever the answer
			// is - which is how the first version of this case reported green
			// against a service with a method deliberately removed.
			//
			// **`type`/`typeof` and not a nil test**, because a member that exists
			// and is not callable is the other half of the same mistake: a signal
			// installed where a method was meant reads as present and fails at the
			// call site.
			for (const char *member : surface.Methods) {
				const std::string reached =
					std::string(language == Language::Luau ? "game:GetService('" : "game.GetService('") +
					surface.Service + "')." + member;

				const std::string source =
					language == Language::Luau
						? "assert(type(" + reached + ") == 'function', 'missing')"
						: "if (typeof " + reached + " !== 'function') { throw new Error('missing'); }";

				INFO(source);
				const bool ok = runtime->Run(source.c_str());
				INFO(runtime->LastError());
				CHECK(ok);
			}

			for (const char *member : surface.Values) {
				const std::string reached =
					std::string(language == Language::Luau ? "game:GetService('" : "game.GetService('") +
					surface.Service + "')." + member;

				const std::string source =
					language == Language::Luau
						? "assert(" + reached + " ~= nil, 'missing')"
						: "if (" + reached + " === undefined) { throw new Error('missing'); }";

				INFO(source);
				const bool ok = runtime->Run(source.c_str());
				INFO(runtime->LastError());
				CHECK(ok);
			}

			for (const char *member : surface.WritableValues) {
				const std::string reached =
					std::string(language == Language::Luau ? "game:GetService('" : "game.GetService('") +
					surface.Service + "')." + member;
				const std::string source =
					language == Language::Luau
						? reached +
							  " = function() return { Decision = Enum.TeleportRequestDecision.Denied } "
							  "end\n" +
							  reached + " = nil"
						: reached + " = () => ({ Decision: Enum.TeleportRequestDecision.Denied });\n" +
							  reached + " = null;";

				INFO(source);
				const bool ok = runtime->Run(source.c_str());
				INFO(runtime->LastError());
				CHECK(ok);
			}
		}
	}
}
