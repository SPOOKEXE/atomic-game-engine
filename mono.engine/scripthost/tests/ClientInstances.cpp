#include <engine/core/Bytes.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/ProjectedDecals.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/PlayerGui.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/scene/Audio.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/environment/BouncedLight.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Postbox.hpp>
#include <engine/world/RenderingProfile.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>

TEST_SUITE_ID("engine.scripthost.clientinstances")
TEST_DEPENDS("engine.script.instanceshim")
TEST_DEPENDS("engine.scene.services")

namespace {
	engine::ecs::Entity StageScript(
		engine::ecs::Store &store, std::string_view source, engine::script::Language language, bool local
	) {
		using namespace engine;
		const std::string path = language == script::Language::Luau ? "ownership.luau" : "ownership.js";
		if (store.Resource<script::SourceCache>() == nullptr) store.SetResource(script::SourceCache{});
		store.ResourceMutable<script::SourceCache>()->Set(core::Name(path), source);
		const auto instance = script::MakeScript(store, path, local ? "Client" : "Server", local);
		REQUIRE(instance != ecs::NULL_ENTITY);
		REQUIRE(store.SetParent(instance, scene::WorkspaceOf(store)));
		return instance;
	}
}

TEST_CASE(
	"a cached builtin Workspace resolves the scene arriving after an empty replica VM opens",
	"[scripting][client][workspace-arrival]"
) {
	using namespace engine;
	const auto language = GENERATE(script::Language::Luau, script::Language::JavaScript);
	scene::RegisterSceneClasses();
	gui::RegisterGuiClasses();
	ecs::Store replica("workspace.empty-replica");
	replica.SetAdoptOnly(true);
	const auto runtime = script::MakeRuntime(replica, language, {.Role = script::HostRole::OfClient()});
	REQUIRE(runtime != nullptr);
	const bool cached = runtime->Run(
		language == script::Language::Luau ? R"(
local cachedWorkspace = game:GetService('Workspace')
assert(cachedWorkspace == workspace and cachedWorkspace == game.Workspace)
local phase = 0
local cachedArrival
game:GetService('RunService').Heartbeat:Connect(function()
	phase += 1
	assert(cachedWorkspace.Name == 'Workspace')
	assert(cachedWorkspace == workspace and cachedWorkspace == game:GetService('Workspace'))
	if phase == 1 then
		cachedArrival = cachedWorkspace:FindFirstChild('Arrival')
		assert(cachedArrival ~= nil and cachedArrival.Name == 'Arrival')
		local proof = Instance.new('Part', cachedWorkspace)
		proof.Name = 'LiveProof'
	elseif phase == 2 then
		assert(cachedArrival ~= cachedWorkspace)
		assert(cachedArrival:FindFirstChild('LiveProof') == nil)
		assert(cachedWorkspace:FindFirstChild('Replacement') ~= nil)
		local proof = cachedWorkspace:FindFirstChild('LiveProof')
		assert(proof ~= nil)
		proof:SetAttribute('CorrectionVerified', true)
	elseif phase == 3 then
		assert(cachedWorkspace == game.Workspace)
		assert(cachedWorkspace:FindFirstChild('RemintedChild') ~= nil)
		local proof = Instance.new('Part', cachedWorkspace)
		proof.Name = 'RemintProof'
	end
end)
)"
										   : R"(
const cachedWorkspace = game.GetService('Workspace');
if (cachedWorkspace !== workspace || cachedWorkspace !== game.Workspace) throw new Error('builtin identity differs');
let phase = 0;
let cachedArrival;
game.GetService('RunService').Heartbeat.Connect(function() {
	++phase;
	if (cachedWorkspace.Name !== 'Workspace') throw new Error('cached builtin did not arrive');
	if (cachedWorkspace !== workspace || cachedWorkspace !== game.GetService('Workspace')) throw new Error('builtin identity changed');
	if (phase === 1) {
		cachedArrival = cachedWorkspace.FindFirstChild('Arrival');
		if (cachedArrival === null || cachedArrival.Name !== 'Arrival') throw new Error('authored child missing');
		const proof = Instance.new('Part', cachedWorkspace);
		proof.Name = 'LiveProof';
	} else if (phase === 2) {
		if (cachedArrival.Equals(cachedWorkspace)) throw new Error('ordinary dead handle rebound to builtin');
		if (cachedArrival.FindFirstChild('LiveProof') !== null) throw new Error('dead handle found live workspace child');
		if (cachedWorkspace.FindFirstChild('Replacement') === null) throw new Error('correction missing');
		const proof = cachedWorkspace.FindFirstChild('LiveProof');
		if (proof === null) throw new Error('local child lost');
		proof.SetAttribute('CorrectionVerified', true);
	} else if (phase === 3) {
		if (cachedWorkspace !== game.Workspace) throw new Error('remint changed builtin identity');
		if (cachedWorkspace.FindFirstChild('RemintedChild') === null) throw new Error('reminted child missing');
		const proof = Instance.new('Part', cachedWorkspace);
		proof.Name = 'RemintProof';
	}
});
)"
	);
	INFO(runtime->LastError());
	REQUIRE(cached);
	CHECK(scene::WorkspaceOf(replica) == ecs::NULL_ENTITY);
	ecs::Store authority("workspace.authority");
	const auto workspace = scene::InstallServices(authority);
	const auto arrival = authority.CreateInstance(scene::PartClass(), "Arrival");
	REQUIRE(authority.SetParent(arrival, workspace));
	core::ByteWriter writer;
	REQUIRE(authority.Save(writer));
	core::ByteReader reader(writer.Bytes());
	REQUIRE(replica.Apply(reader, ecs::ApplyMode::Authoritative, ecs::ApplyClock::PreserveLocal));
	REQUIRE(scene::WorkspaceOf(replica) == workspace);
	const bool resolved = runtime->Heartbeat(1.0f / 60.0f);
	INFO(runtime->LastError());
	REQUIRE(resolved);
	const auto proof = replica.FindFirstChild(workspace, "LiveProof");
	REQUIRE(proof != ecs::NULL_ENTITY);
	CHECK(ecs::Store::IsPredicted(proof));
	CHECK(replica.Has<ecs::ClientLocal>(proof));
	authority.DestroyInstance(arrival);
	const auto replacement = authority.CreateInstance(scene::PartClass(), "Replacement");
	REQUIRE(authority.SetParent(replacement, workspace));
	writer.Clear();
	REQUIRE(authority.Save(writer));
	core::ByteReader correction(writer.Bytes());
	REQUIRE(replica.Apply(correction, ecs::ApplyMode::Authoritative, ecs::ApplyClock::PreserveLocal));
	const bool generationPreserved = runtime->Heartbeat(1.0f / 60.0f);
	INFO(runtime->LastError());
	REQUIRE(generationPreserved);
	ecs::AttributeValue verified;
	REQUIRE(ecs::GetAttribute(replica, proof, core::Name("CorrectionVerified"), verified));
	CHECK(verified.Bool);
	ecs::Store reminted("workspace.reminted-authority");
	const auto decoy = reminted.CreateInstance(scene::PartClass(), "DifferentInstance");
	const auto remintedWorkspace = scene::InstallServices(reminted);
	REQUIRE(decoy == workspace);
	REQUIRE(remintedWorkspace != workspace);
	const auto remintedChild = reminted.CreateInstance(scene::PartClass(), "RemintedChild");
	REQUIRE(reminted.SetParent(remintedChild, remintedWorkspace));
	writer.Clear();
	REQUIRE(reminted.Save(writer));
	core::ByteReader remintCorrection(writer.Bytes());
	REQUIRE(replica.Apply(remintCorrection, ecs::ApplyMode::Authoritative, ecs::ApplyClock::PreserveLocal));
	REQUIRE(replica.Alive(workspace));
	REQUIRE(replica.IsA(workspace, scene::PartClass()));
	const bool builtinReminted = runtime->Heartbeat(1.0f / 60.0f);
	INFO(runtime->LastError());
	REQUIRE(builtinReminted);
	CHECK(replica.FindFirstChild(remintedWorkspace, "RemintProof") != ecs::NULL_ENTITY);
}

TEST_CASE(
	"the SoundService global resolves the service arriving after an empty replica VM opens",
	"[scripting][client][sound]"
) {
	using namespace engine;
	const auto language = GENERATE(script::Language::Luau, script::Language::JavaScript);
	scene::RegisterSceneClasses();
	ecs::Store replica("sound.empty-replica");
	replica.SetAdoptOnly(true);
	const auto runtime = script::MakeRuntime(replica, language, {.Role = script::HostRole::OfClient()});
	REQUIRE(runtime != nullptr);
	const bool opened = runtime->Run(
		language == script::Language::Luau ? R"(
local cached = SoundService
game:GetService('RunService').Heartbeat:Connect(function()
	assert(cached == SoundService and cached == game:GetService('SoundService'))
	assert(cached.Parent == game)
	local theme = cached:FindFirstChild('Theme')
	assert(theme and theme.Parent == cached and theme:IsA('Sound'))
	-- A player's own level and own music, as a client may set on Roblox.
	cached.Volume = 0.25
	Instance.new('Sound', cached).Name = 'Mine'
	assert(not pcall(function() cached.Name = 'Renamed' end))
end)
)"
										   : R"(
const cached = SoundService;
game.GetService('RunService').Heartbeat.Connect(() => {
	if (cached !== SoundService || cached !== game.GetService('SoundService')) throw new Error('identity');
	if (cached.Parent !== game) throw new Error('parent');
	const theme = cached.FindFirstChild('Theme');
	if (!theme || theme.Parent !== cached || !theme.IsA('Sound')) throw new Error('child');
	cached.Volume = 0.25;
	Instance.new('Sound', cached).Name = 'Mine';
	let refused = false;
	try { cached.Name = 'Renamed'; } catch (_) { refused = true; }
	if (!refused) throw new Error('a client renamed a service');
});
)"
	);
	INFO(runtime->LastError());
	REQUIRE(opened);

	ecs::Store authority("sound.authority");
	scene::InstallServices(authority);
	const auto service = scene::SoundServiceOf(authority);
	const auto theme = authority.CreateInstance(ecs::Classes::Find(core::Name("Sound")), "Theme");
	REQUIRE(authority.SetParent(theme, service));
	core::ByteWriter writer;
	REQUIRE(authority.Save(writer));
	core::ByteReader reader(writer.Bytes());
	REQUIRE(replica.Apply(reader, ecs::ApplyMode::Authoritative, ecs::ApplyClock::PreserveLocal));
	const bool resolved = runtime->Heartbeat(1.0f / 60.0f);
	INFO(runtime->LastError());
	REQUIRE(resolved);
	REQUIRE(replica.Resource<scene::AudioState>() != nullptr);
	CHECK(replica.Resource<scene::AudioState>()->MasterVolume == 0.25f);
	const auto mine = replica.FindFirstChild(service, "Mine");
	REQUIRE(mine != ecs::NULL_ENTITY);
	CHECK(replica.Has<ecs::ClientLocal>(mine));
}

// What a graphics menu does: each player's own, whatever the server says later.
TEST_CASE("a client script picks its own rendering profile", "[scripting][client]") {
	using namespace engine;
	const auto language = GENERATE(script::Language::Luau, script::Language::JavaScript);
	scene::RegisterSceneClasses();
	const core::Name lit("DefaultPBR"), traced("PathTraced");
	ecs::Store authority("profile.authority"), replica("profile.replica");
	scene::InstallServices(authority);
	const ecs::ClassId lighting = ecs::Classes::Find(core::Name("Lighting"));
	const auto say = [&](const char *name) {
		authority.Set(
			scene::ServiceOf(authority, lighting), scene::RenderingProfileSettings{core::Name(name)}
		);
		core::ByteWriter writer;
		REQUIRE(authority.Save(writer));
		core::ByteReader reader(writer.Bytes());
		REQUIRE(replica.Apply(reader, ecs::ApplyMode::Authoritative, ecs::ApplyClock::PreserveLocal));
	};
	replica.SetAdoptOnly(true);
	say("DefaultPBR");
	CHECK(scene::RenderingProfileOf(replica) == lit);
	const auto runtime = script::MakeRuntime(replica, language, {.Role = script::HostRole::OfClient()});
	const auto run = [&](const char *luau, const char *js) {
		const bool ran = runtime->Run(language == script::Language::Luau ? luau : js);
		INFO(runtime->LastError());
		CHECK(ran);
	};
	run("local l = game:GetService('Lighting') l.RenderingProfile = Enum.RenderingProfile.PathTraced "
		"assert(l.RenderingProfile == Enum.RenderingProfile.PathTraced)",
		"const l = game.GetService('Lighting'); l.RenderingProfile = Enum.RenderingProfile.PathTraced; "
		"if (l.RenderingProfile.Name !== 'PathTraced') throw new Error('kept');");
	CHECK(scene::RenderingProfileOf(replica) == traced);
	// A frame nobody has is refused where it is written, and the choice stays.
	(void)runtime->Run(
		language == script::Language::Luau
			? "pcall(function() game:GetService('Lighting').RenderingProfile = 'PathTracd' end)"
			: "try { game.GetService('Lighting').RenderingProfile = 'PathTracd'; } catch (error) {}"
	);
	CHECK(scene::RenderingProfileOf(replica) == traced);
	// The server's row is as it was, and what it says next does not take the choice away.
	const auto *sent = replica.Get<scene::RenderingProfileSettings>(scene::ServiceOf(replica, lighting));
	REQUIRE(sent != nullptr);
	CHECK(sent->Profile == lit);
	say("RasterUpscaled");
	CHECK(scene::RenderingProfileOf(replica) == traced);
	// Until it is given back.
	run("game:GetService('Lighting').RenderingProfile = Enum.RenderingProfile.WorldSetting",
		"game.GetService('Lighting').RenderingProfile = Enum.RenderingProfile.WorldSetting;");
	CHECK(scene::RenderingProfileOf(replica) == core::Name("RasterUpscaled"));

	// With nothing chosen anywhere the property still has a value to compare.
	say("");
	run(
		"assert(game:GetService('Lighting').RenderingProfile == Enum.RenderingProfile.WorldSetting)",
		"if (game.GetService('Lighting').RenderingProfile.Name !== 'WorldSetting') throw new Error('unset');"
	);

	// A game's own frame is a member once its set is loaded.
	world::OfferFrame(core::Name("Cinematic"));
	run("game:GetService('Lighting').RenderingProfile = (Enum.RenderingProfile :: any).Cinematic",
		"game.GetService('Lighting').RenderingProfile = Enum.RenderingProfile.Cinematic;");
	CHECK(scene::RenderingProfileOf(replica) == core::Name("Cinematic"));
}

// What a cutscene does on one player's screen, the server's light left as it is.
TEST_CASE("a client script lights the world for its own player", "[scripting][client]") {
	using namespace engine;
	const auto language = GENERATE(script::Language::Luau, script::Language::JavaScript);
	scene::RegisterSceneClasses();
	ecs::Store authority("light.authority"), replica("light.replica");
	scene::InstallServices(authority);
	const ecs::ClassId lighting = ecs::Classes::Find(core::Name("Lighting"));
	const auto say = [&](float brightness, float hour) {
		const auto service = scene::ServiceOf(authority, lighting);
		auto *row = authority.GetMutable<scene::LightingServiceComponent>(service);
		row->Brightness = brightness;
		row->ClockTime = hour;
		core::ByteWriter writer;
		REQUIRE(authority.Save(writer));
		core::ByteReader reader(writer.Bytes());
		REQUIRE(replica.Apply(reader, ecs::ApplyMode::Authoritative, ecs::ApplyClock::PreserveLocal));
	};
	replica.SetAdoptOnly(true);
	say(1.0f, 12.0f);
	const auto runtime = script::MakeRuntime(replica, language, {.Role = script::HostRole::OfClient()});
	const bool ran = runtime->Run(
		language == script::Language::Luau
			? "local l = game:GetService('Lighting') l.Ambient = Color3.new(0.5, 0.25, 0) "
			  "l.OutdoorAmbient = Color3.new(0, 0, 1) l.Brightness = -4 l.Brightness = 3 "
			  "l.ClockTime = 15 l.GeographicLatitude = 200 "
			  "assert(l.Brightness == 3 and l.ClockTime == 15 and l.GeographicLatitude == 90)"
			: "const l = game.GetService('Lighting'); l.Ambient = Color3.new(0.5, 0.25, 0); "
			  "l.OutdoorAmbient = Color3.new(0, 0, 1); l.Brightness = -4; l.Brightness = 3; "
			  "l.ClockTime = 15; l.GeographicLatitude = 200; "
			  "if (l.Brightness !== 3 || l.ClockTime !== 15 || l.GeographicLatitude !== 90) "
			  "throw new Error('kept');"
	);
	INFO(runtime->LastError());
	REQUIRE(ran);
	const auto service = scene::ServiceOf(replica, lighting);
	const auto shown = [&] { return scene::LightingShownOn(replica, service).value(); };
	CHECK(scene::LightingOf(replica).Ambient == core::Color3{0.5f, 0.25f, 0.0f});
	CHECK(scene::LightingOf(replica).OutdoorAmbient == core::Color3{0.0f, 0.0f, 1.0f});
	CHECK(shown().Brightness == 3.0f);
	// The row holds what was sent, and a server that says the same again takes nothing away.
	CHECK(replica.Get<scene::LightingServiceComponent>(service)->Brightness == 1.0f);
	say(1.0f, 12.0f);
	CHECK(shown().Brightness == 3.0f);
	CHECK(shown().ClockTime == 15.0f);
	// A field the server moves is the server's again, and only that one.
	say(1.0f, 18.0f);
	CHECK(shown().ClockTime == 18.0f);
	CHECK(shown().Brightness == 3.0f);

	// The quality of bounced light goes the same way.
	const auto bounce = [&](scene::BouncedLightQuality quality) {
		authority.Set(scene::ServiceOf(authority, lighting), scene::BouncedLightSettings{quality});
		say(1.0f, 18.0f);
	};
	bounce(scene::BouncedLightQuality::Full);
	CHECK(scene::LightingOf(replica).BouncedLight == scene::BouncedLightQuality::Full);
	const bool chosen = runtime->Run(
		language == script::Language::Luau
			? "local l = game:GetService('Lighting') l.BouncedLight = Enum.BouncedLightQuality.Half "
			  "assert(l.BouncedLight == Enum.BouncedLightQuality.Half)"
			: "const again = game.GetService('Lighting'); again.BouncedLight = "
			  "Enum.BouncedLightQuality.Half; "
			  "if (again.BouncedLight !== Enum.BouncedLightQuality.Half) throw new Error('kept');"
	);
	INFO(runtime->LastError());
	REQUIRE(chosen);
	CHECK(scene::LightingOf(replica).BouncedLight == scene::BouncedLightQuality::Half);
	CHECK(replica.Get<scene::BouncedLightSettings>(service)->Quality == scene::BouncedLightQuality::Full);
	bounce(scene::BouncedLightQuality::Off);
	CHECK(scene::LightingOf(replica).BouncedLight == scene::BouncedLightQuality::Off);
}

TEST_CASE("script ownership survives callbacks sharing one VM and source path", "[scripting][client]") {
	using namespace engine;
	const auto language = GENERATE(script::Language::Luau, script::Language::JavaScript);
	scene::RegisterSceneClasses();
	ecs::Store store("script.ownership");
	scene::InstallServices(store);
	const auto workspace = scene::WorkspaceOf(store);
	const auto authority = store.CreateInstance(scene::PartClass(), "Authority");
	REQUIRE(store.SetParent(authority, workspace));
	const std::string_view source = language == script::Language::Luau ? R"(
local authority = workspace:FindFirstChild('Authority')
local server = game:GetService('RunService'):IsServer()
local label = server and 'ServerOwned' or 'ClientOwned'
local part = Instance.new('Part', workspace)
part.Name = label
part.Anchored = true
part.CFrame = CFrame.new(1, 2, 3)
part:SetAttribute('owner', label)
local copy = part:Clone()
copy.Name = label .. 'Clone'
copy.Parent = workspace
local spare = Instance.new('Part', workspace)
spare:Destroy()
local connection
connection = game:GetService('RunService').Heartbeat:Connect(function()
    assert(game:GetService('RunService'):IsServer() == server)
    part.CFrame = CFrame.new(4, 5, 6)
    spare:Destroy()
    local later = Instance.new('Part', workspace)
    later.Name = label .. 'Later'
    if not server then
        assert(not pcall(function() authority.Name = 'Forbidden' end))
        assert(not pcall(function() workspace.Authority:SetAttribute('owner', label) end))
        assert(not pcall(function() workspace.Authority:Destroy() end))
    end
    connection:Disconnect()
end)
)"
																	   : R"(
const authority = workspace.FindFirstChild('Authority');
const server = game.GetService('RunService').IsServer();
const label = server ? 'ServerOwned' : 'ClientOwned';
const part = Instance.new('Part', workspace);
part.Name = label;
part.Anchored = true;
part.CFrame = CFrame.new(1, 2, 3);
part.SetAttribute('owner', label);
const copy = part.Clone();
copy.Name = label + 'Clone';
copy.Parent = workspace;
const spare = Instance.new('Part', workspace);
spare.Destroy();
let connection;
connection = game.GetService('RunService').Heartbeat.Connect(function() {
    if (game.GetService('RunService').IsServer() !== server) throw new Error('callback side lost');
    part.CFrame = CFrame.new(4, 5, 6);
    spare.Destroy();
    const later = Instance.new('Part', workspace);
    later.Name = label + 'Later';
    if (!server) {
        let refused = 0;
        try { authority.Name = 'Forbidden'; } catch (_) { ++refused; }
        try { authority.SetAttribute('owner', label); } catch (_) { ++refused; }
        try { authority.Destroy(); } catch (_) { ++refused; }
        if (refused !== 3) throw new Error('authority write escaped');
    }
    connection.Disconnect();
});
)";
	const auto client = StageScript(store, source, language, true);
	const auto server = StageScript(store, source, language, false);
	const auto runtime = script::MakeRuntime(store, language, {.Role = script::HostRole::OfBoth()});
	REQUIRE(runtime != nullptr);
	const bool clientStarted = runtime->RunInstance(client);
	INFO(runtime->LastError());
	REQUIRE(clientStarted);
	const bool serverStarted = runtime->RunInstance(server);
	INFO(runtime->LastError());
	REQUIRE(serverStarted);
	const bool heartbeat = runtime->Heartbeat(1.0f / 60.0f);
	INFO(runtime->LastError());
	REQUIRE(heartbeat);
	for (const std::string_view suffix : {"", "Clone", "Later"}) {
		const auto ownedClient =
			store.FindFirstChild(workspace, std::string("ClientOwned") + std::string(suffix));
		const auto ownedServer =
			store.FindFirstChild(workspace, std::string("ServerOwned") + std::string(suffix));
		REQUIRE(ownedClient != ecs::NULL_ENTITY);
		REQUIRE(ownedServer != ecs::NULL_ENTITY);
		CHECK(ecs::Store::IsPredicted(ownedClient));
		CHECK(store.Has<ecs::ClientLocal>(ownedClient));
		CHECK_FALSE(ecs::Store::IsPredicted(ownedServer));
		CHECK_FALSE(store.Has<ecs::ClientLocal>(ownedServer));
	}
	CHECK(store.Alive(authority));
	CHECK(store.InstanceNameOf(authority) == core::Name("Authority"));
	CHECK(
		store.Get<scene::Transform>(store.FindFirstChild(workspace, "ClientOwned"))->Frame.Position ==
		core::Vector3{4, 5, 6}
	);
}

TEST_CASE(
	"a replica creates local images and GUI without writing another player's GUI", "[scripting][client]"
) {
	using namespace engine;
	const auto language = GENERATE(script::Language::Luau, script::Language::JavaScript);
	scene::RegisterSceneClasses();
	gui::RegisterGuiClasses();
	ecs::Store store("script.localgui");
	scene::InstallServices(store);
	const auto localPlayer = scene::AddPlayer(store, "Local", true);
	const auto otherPlayer = scene::AddPlayer(store, "Other", false);
	for (const auto player : {localPlayer, otherPlayer}) {
		const auto label = store.CreateInstance(gui::GuiClass("TextLabel"), "Status");
		REQUIRE(store.SetParent(label, store.FindFirstChild(player, "PlayerGui")));
	}
	store.SetAdoptOnly(true);
	REQUIRE(gui::RefreshPlayerGuiProjection(store, localPlayer, ecs::NULL_ENTITY) == 1);
	const auto runtime = script::MakeRuntime(store, language, {.Role = script::HostRole::OfClient()});
	const auto source = language == script::Language::Luau ? R"(
local gui = game:GetService('Players').LocalPlayer.PlayerGui
local status = gui:FindFirstChild('Status')
status.Text = 'mine'
assert(not pcall(function() game:GetService('Players').Other.PlayerGui.Status.Text = 'theirs' end))
assert(not pcall(function() game:GetService('Players').Other.PlayerGui.Status.Parent = workspace end))
status.Parent = workspace
status.Parent = gui
local image = Instance.new('EditableImage', workspace)
image.Name = 'LocalImage'
assert(image:Resize(2, 2))
assert(image:DrawRectangle(Vector2.new(0, 0), Vector2.new(2, 2), Color3.new(1, 0, 0)))
local label = Instance.new('ImageLabel', gui)
label.Name = 'LocalLabel'
label.Image = image.ContentId
)"
														   : R"(
const gui = game.GetService('Players').LocalPlayer.PlayerGui;
const status = gui.FindFirstChild('Status');
status.Text = 'mine';
let refused = 0;
try { game.GetService('Players').FindFirstChild('Other').PlayerGui.FindFirstChild('Status').Text = 'theirs'; } catch (_) { ++refused; }
try { game.GetService('Players').FindFirstChild('Other').PlayerGui.FindFirstChild('Status').Parent = workspace; } catch (_) { ++refused; }
if (refused !== 2) throw new Error('GUI ownership escaped');
status.Parent = workspace;
status.Parent = gui;
const image = Instance.new('EditableImage', workspace);
image.Name = 'LocalImage';
if (!image.Resize(2, 2)) throw new Error('local image resize refused');
if (!image.DrawRectangle(Vector2.new(0, 0), Vector2.new(2, 2), Color3.new(1, 0, 0))) throw new Error('paint refused');
const label = Instance.new('ImageLabel', gui);
label.Name = 'LocalLabel';
label.Image = image.ContentId;
)";
	const bool ran = runtime->Run(source, "local-visuals");
	INFO(runtime->LastError());
	REQUIRE(ran);
	const auto ownedGui = store.FindFirstChild(localPlayer, "PlayerGui");
	const auto otherGui = store.FindFirstChild(otherPlayer, "PlayerGui");
	const auto sourceStatus = store.FindFirstChild(ownedGui, "Status");
	const auto statusCopy = gui::FindPlayerGuiCopy(store, sourceStatus);
	REQUIRE(statusCopy != ecs::NULL_ENTITY);
	CHECK(store.Get<gui::Label>(statusCopy)->Text == "mine");
	CHECK(store.Get<gui::Label>(sourceStatus)->Text.empty());
	CHECK(store.Get<gui::Label>(store.FindFirstChild(otherGui, "Status"))->Text != "theirs");
	CHECK(store.Has<ecs::ClientLocal>(store.FindFirstChild(ownedGui, "LocalLabel")));
}

TEST_CASE("shared server scripts cannot inspect or mutate client-owned scene trees", "[client][ownership]") {
	using namespace engine;
	const auto language = GENERATE(script::Language::Luau, script::Language::JavaScript);
	scene::RegisterSceneClasses();
	ecs::Store store("script.private-scene");
	scene::InstallServices(store);
	const auto runtime = script::MakeRuntime(store, language, {.Role = script::HostRole::OfBoth()});
	const auto clientSource = language == script::Language::Luau ? R"(
local part = Instance.new('Part', workspace)
part.Name = 'ClientOnly'
local camera = Instance.new('Camera', workspace)
camera.Name = 'ClientCamera'
local child = Instance.new('Part', camera)
child.Name = 'CameraChild'
)"
																 : R"(
const part = Instance.new('Part', workspace);
part.Name = 'ClientOnly';
const camera = Instance.new('Camera', workspace);
camera.Name = 'ClientCamera';
const child = Instance.new('Part', camera);
child.Name = 'CameraChild';
)";
	const auto client = StageScript(store, clientSource, language, true);
	REQUIRE(runtime->RunInstance(client));
	const auto serverSource = language == script::Language::Luau ? R"(
local probe = Instance.new('Folder', workspace)
probe.Name = 'ServerProbe'
local private = workspace:FindFirstChild('ClientOnly')
probe:SetAttribute('named', private ~= nil)
local function seesPrivate(items)
    for _, item in ipairs(items) do
        if item.Name == 'ClientOnly' or item.Name == 'ClientCamera' or item.Name == 'CameraChild' then
            return true
        end
    end
    return false
end
probe:SetAttribute('children', seesPrivate(workspace:GetChildren()))
probe:SetAttribute('descendants', seesPrivate(workspace:GetDescendants()))
probe:SetAttribute('query', seesPrivate(World:Query('scene.Transform')))
probe:SetAttribute('count', World:Count('ecs.ClientLocal') ~= 0)
probe:SetAttribute('filtered', seesPrivate(World:QueryFiltered({'scene.Transform'}, {})))
local propertyWrite, methodWrite = false, false
if private then
    propertyWrite = pcall(function() private.CFrame = CFrame.new(7, 8, 9) end)
    methodWrite = pcall(function() private:SetAttribute('escaped', true) end)
end
probe:SetAttribute('property_write', propertyWrite)
probe:SetAttribute('method_write', methodWrite)
)"
																 : R"(
const probe = Instance.new('Folder', workspace);
probe.Name = 'ServerProbe';
const privatePart = workspace.FindFirstChild('ClientOnly');
probe.SetAttribute('named', privatePart !== null);
function seesPrivate(items) {
    return items.some(item => item.Name === 'ClientOnly' || item.Name === 'ClientCamera' || item.Name === 'CameraChild');
}
probe.SetAttribute('children', seesPrivate(workspace.GetChildren()));
probe.SetAttribute('descendants', seesPrivate(workspace.GetDescendants()));
probe.SetAttribute('query', seesPrivate(World.Query('scene.Transform')));
probe.SetAttribute('count', World.Count('ecs.ClientLocal') !== 0);
probe.SetAttribute('filtered', seesPrivate(World.QueryFiltered(['scene.Transform'], [])));
let propertyWrite = false, methodWrite = false;
if (privatePart !== null) {
    try { privatePart.CFrame = CFrame.new(7, 8, 9); propertyWrite = true; } catch (_) {}
    try { privatePart.SetAttribute('escaped', true); methodWrite = true; } catch (_) {}
}
probe.SetAttribute('property_write', propertyWrite);
probe.SetAttribute('method_write', methodWrite);
)";
	const auto server = StageScript(store, serverSource, language, false);
	const bool started = runtime->RunInstance(server);
	INFO(runtime->LastError());
	REQUIRE(started);
	const auto probe = store.FindFirstChild(scene::WorkspaceOf(store), "ServerProbe");
	REQUIRE(probe != ecs::NULL_ENTITY);
	for (const auto field :
		 {"named",
		  "children",
		  "descendants",
		  "query",
		  "count",
		  "filtered",
		  "property_write",
		  "method_write"}) {
		ecs::AttributeValue value;
		INFO(field);
		REQUIRE(ecs::GetAttribute(store, probe, core::Name(field), value));
		REQUIRE(value.Type == ecs::PropertyType::Bool);
		CHECK_FALSE(value.Bool);
	}
}

// A stamp is a row of the process that made it, so stamping is the one thing a
// client script does to a decal the server owns.
TEST_CASE("a client script stamps and clears a decal the server made", "[scripting][client][decal]") {
	using namespace engine;
	const auto language = GENERATE(script::Language::Luau, script::Language::JavaScript);
	scene::RegisterSceneClasses();
	effects::RegisterEffectClasses();
	ecs::Store store("script.client-stamps");
	scene::InstallServices(store);
	const auto decal = store.CreateInstance(ecs::Classes::Find(core::Name("ProjectedDecal")), "Hole");
	REQUIRE(store.SetParent(decal, scene::WorkspaceOf(store)));

	const auto runtime = script::MakeRuntime(store, language, {.Role = script::HostRole::OfBoth()});
	const auto run = [&](std::string_view source, bool local) {
		const bool ran = runtime->RunInstance(StageScript(store, source, language, local));
		INFO(runtime->LastError());
		CHECK(ran);
	};
	const auto stamps = [&]() -> size_t {
		const auto *pool = store.Resource<effects::DecalPool>();
		return pool == nullptr ? 0 : pool->Stamps.size();
	};
	const bool luau = language == script::Language::Luau;

	run(luau ? R"(
local hole = workspace.Hole
assert(hole:Stamp(CFrame.new(1, 2, 3)))
assert(hole:Stamp(CFrame.new(4, 5, 6)))
assert(not pcall(function() hole.Enabled = false end))
local mine = Instance.new('ProjectedDecal', workspace)
mine.Name = 'Mine'
assert(mine:Stamp(CFrame.new(7, 8, 9)))
)"
			 : R"(
const hole = workspace.FindFirstChild('Hole');
if (!hole.Stamp(CFrame.new(1, 2, 3)) || !hole.Stamp(CFrame.new(4, 5, 6))) throw new Error('stamp refused');
let wrote = true;
try { hole.Enabled = false; } catch (_) { wrote = false; }
if (wrote) throw new Error('a client wrote a server decal');
const mine = Instance.new('ProjectedDecal', workspace);
mine.Name = 'Mine';
if (!mine.Stamp(CFrame.new(7, 8, 9))) throw new Error('own stamp refused');
)",
		true);
	CHECK(stamps() == 3);
	CHECK(store.Get<effects::ProjectedDecal>(decal)->Enabled);

	run(luau ? "assert(workspace.Hole:Clear())"
			 : "if (!workspace.FindFirstChild('Hole').Clear()) throw new Error('nothing cleared');",
		true);
	CHECK(stamps() == 1);

	run(luau ? "assert(workspace.Hole:Stamp(CFrame.new(0, 1, 0))) assert(workspace:FindFirstChild('Mine') == "
			   "nil)"
			 : "if (!workspace.FindFirstChild('Hole').Stamp(CFrame.new(0, 1, 0)) || "
			   "workspace.FindFirstChild('Mine') !== null) throw new Error('server stamp');",
		false);
	CHECK(stamps() == 2);
}

TEST_CASE(
	"a reference to an instance that is still arriving reads as nil and changes when it is there",
	"[scripting][client][arriving]"
) {
	using namespace engine;
	const auto language = GENERATE(script::Language::Luau, script::Language::JavaScript);
	scene::RegisterSceneClasses();
	ecs::Store authority("arriving.authority");
	const auto workspace = scene::InstallServices(authority);
	const auto link = authority.CreateInstance(ecs::Classes::Find(core::Name("ObjectValue")), "Link");
	REQUIRE(authority.SetParent(link, workspace));
	const auto model = authority.CreateInstance(ecs::Classes::Find(core::Name("Model")), "House");
	REQUIRE(authority.SetParent(model, workspace));
	const auto door = authority.CreateInstance(scene::PartClass(), "Door");
	REQUIRE(authority.SetParent(door, model));
	const auto player = scene::AddPlayer(authority, "Ada");
	REQUIRE(scene::LoadCharacter(authority, player) != ecs::NULL_ENTITY);
	const auto body = scene::CharacterOf(authority, player);

	ecs::Store replica("arriving.replica");
	replica.SetAdoptOnly(true);
	core::ByteWriter writer;
	REQUIRE(authority.Save(writer));
	core::ByteReader reader(writer.Bytes());
	REQUIRE(replica.Apply(reader, ecs::ApplyMode::Authoritative, ecs::ApplyClock::PreserveLocal));
	replica.SetResource(world::Replica{});
	replica.ResourceMutable<world::Replica>()->Arriving = {body.Id};

	const auto runtime = script::MakeRuntime(replica, language, {.Role = script::HostRole::OfClient()});
	REQUIRE(runtime != nullptr);
	const bool opened = runtime->Run(
		language == script::Language::Luau ? R"(
local function say(what) Instance.new('Folder', workspace).Name = what end
local link = workspace.Link
assert(link.Value == nil)
link.Changed:Connect(function() if link.Value then say('woke') end end)
link:GetPropertyChangedSignal('Value'):Connect(function()
	local value = link.Value
	say(if value then value.Name .. ' in ' .. value.Parent.Name else 'nothing')
end)
local ada = game:GetService('Players').Ada
assert(ada.Character == nil)
ada.CharacterAdded:Connect(function(character)
	assert(ada.Character == character and character.Parent == workspace)
	say('body')
end)
)"
										   : R"(
const say = (what) => { Instance.new('Folder', workspace).Name = what; };
const link = workspace.FindFirstChild('Link');
if (link.Value) throw new Error('read too early');
link.Changed.Connect(() => { if (link.Value) say('woke'); });
link.GetPropertyChangedSignal('Value').Connect(() => {
	const value = link.Value;
	say(value ? value.Name + ' in ' + value.Parent.Name : 'nothing');
});
const ada = game.GetService('Players').FindFirstChild('Ada');
if (ada.Character) throw new Error('character read too early');
ada.CharacterAdded.Connect((character) => {
	if (!ada.Character.Equals(character) || !character.Parent.Equals(workspace)) throw new Error('body');
	say('body');
});
)"
	);
	INFO(runtime->LastError());
	REQUIRE(opened);
	const auto beat = [&] {
		replica.FlushSignals();
		const bool ran = runtime->Heartbeat(1.0f / 60.0f);
		INFO(runtime->LastError());
		REQUIRE(ran);
		// A write is told once, as in a client's frame.
		replica.ClearChanges();
	};
	const auto said = [&](std::string_view what) {
		size_t count = 0;
		replica.EachChild(workspace, [&](ecs::Entity child) {
			count += replica.InstanceNameOf(child).Text() == what;
		});
		return count;
	};
	beat();
	CHECK(said("body") == 0);

	// The reference comes first. What it names is inside something that is not there.
	replica.ResourceMutable<world::Replica>()->Arriving = {
		std::min(model.Id, body.Id), std::max(model.Id, body.Id)
	};
	CHECK(world::IsArriving(replica, door));
	CHECK_FALSE(world::IsArriving(replica, link));
	replica.Set(link, scene::ObjectValue{door});
	beat();
	beat();
	CHECK(said("woke") == 0);
	CHECK(said("Door in House") == 0);
	CHECK(said("nothing") == 1);

	// Then it is there. Nobody writes the reference again.
	replica.ResourceMutable<world::Replica>()->Arriving.clear();
	beat();
	beat();
	CHECK(said("woke") == 1);
	CHECK(said("Door in House") == 1);
	CHECK(said("body") == 1);
}
