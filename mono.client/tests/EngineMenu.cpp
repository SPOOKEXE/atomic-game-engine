// The Escape menu against a program that is not there: what a game can reach of it, what a
// person can do with each kind of row, and what is left when its script fails.

#include "EngineMenuFixture.hpp"

#include <engine/gui/Registration.hpp>
#include <engine/gui/Services.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

TEST_SUITE_ID("client.enginemenu")
TEST_DEPENDS("client.gui_pointer")
TEST_DEPENDS("engine.scripthost.guisurface")

using client::EngineMenu;
using client::tests::MenuHand;
using client::tests::MenuHost;
using engine::scene::ControllerButton;
using engine::scene::KeyCode;

TEST_CASE("a closed engine menu runs nothing, and Escape is the game's only once", "[client][menu]") {
	MenuHost host;
	EngineMenu menu;
	CHECK_FALSE(menu.PressEscape(1.0, false));
	REQUIRE(menu.Initialise(host));
	MenuHand hand(menu);

	CHECK_FALSE(hand.Step());
	CHECK(menu.Steps() == 0);
	CHECK(menu.World() == nullptr);
	CHECK(menu.Signature() == 0);
	CHECK(menu.Hook() == nullptr);

	// A text box of the game keeps one press. The next one in the same second does not count
	// for it, and a late one is a first one again.
	CHECK_FALSE(menu.PressEscape(10.0, true));
	CHECK_FALSE(menu.PressEscape(11.5, true));
	CHECK_FALSE(menu.IsOpen());
	CHECK(menu.PressEscape(12.0, true));
	REQUIRE(menu.IsOpen());
	hand.Settle();
	CHECK(menu.Signature() != 0);
	CHECK(menu.Fallback() == nullptr);

	// Escape shuts an open list first, then the menu.
	hand.Key(KeyCode::Return);
	CHECK(hand.Find({"Rows", "quality", "Choice1"}).Max.X > 0.0f);
	CHECK(menu.PressEscape(20.0, true));
	hand.Step();
	CHECK(menu.IsOpen());
	CHECK(hand.Find({"Rows", "quality", "Choice1"}).Max.X == 0.0f);
	CHECK(menu.PressEscape(20.1, false));
	hand.Step();
	CHECK_FALSE(menu.IsOpen());
	const size_t steps = menu.Steps();
	hand.Settle();
	CHECK(menu.Steps() == steps);
	CHECK(menu.Signature() == 0);

	// Several at once know nothing of each other.
	MenuHost other;
	EngineMenu second;
	REQUIRE(second.Initialise(other));
	menu.Open();
	second.Open();
	MenuHand otherHand(second);
	hand.Settle();
	otherHand.Settle();
	otherHand.Key(KeyCode::Left);
	CHECK(other.Last() == "quality=medium");
	CHECK(host.Last().empty());
	second.Close();
	hand.Key(KeyCode::Left);
	CHECK(host.Last() == "quality=medium");
}

TEST_CASE("every kind of row answers keys and a pad", "[client][menu]") {
	MenuHost host;
	EngineMenu menu;
	REQUIRE(menu.Initialise(host));
	menu.Open();
	MenuHand hand(menu);
	hand.Settle();

	const bool pad = GENERATE(false, true);
	CAPTURE(pad);
	const auto press = [&](KeyCode key, ControllerButton button) {
		if (pad)
			hand.Pad(button);
		else
			hand.Key(key);
	};
	const auto up = [&] { press(KeyCode::Up, ControllerButton::DPadUp); };
	const auto down = [&] { press(KeyCode::Down, ControllerButton::DPadDown); };
	const auto left = [&] { press(KeyCode::Left, ControllerButton::DPadLeft); };
	const auto right = [&] { press(KeyCode::Right, ControllerButton::DPadRight); };
	const auto accept = [&] { press(KeyCode::Return, ControllerButton::A); };
	const auto reset = [&] { press(KeyCode::Backspace, ControllerButton::X); };
	const auto next = [&] { press(KeyCode::E, ControllerButton::RightShoulder); };

	left();
	CHECK(host.Last() == "quality=medium");
	// The list under the row: up to `Low`, and take it.
	accept();
	up();
	accept();
	CHECK(host.Last() == "quality=low");
	left();
	CHECK(host.Last().empty());

	// The choice this card has not is passed over, and cannot be taken from the list.
	down();
	left();
	CHECK(host.Last() == "upscaler=none");
	accept();
	down();
	accept();
	CHECK(host.Last().empty());
	down();
	accept();
	CHECK(host.Last() == "upscaler=fsr");
	reset();
	CHECK(host.Last() == "reset upscaler");

	down();
	accept();
	CHECK(host.Last() == "rays=off");
	right();
	CHECK(host.Last() == "rays=on");
	// A grey row is stood on, and changes nothing.
	down();
	accept();
	left();
	CHECK(host.Last().empty());
	down();
	right();
	CHECK(host.Last() == "scale=0.8");
	// The head of a group is passed over.
	down();
	right();
	CHECK(host.Last() == "fps=145");

	next();
	next();
	left();
	CHECK(host.Last() == "volume=45");
	next();
	accept();
	CHECK(host.Last() == "bind.jump=");
	next();
	accept();
	CHECK(host.Last() == "game garage");
	// Round to the first page, which has Resume and Leave under it too.
	next();
	up();
	accept();
	CHECK_FALSE(menu.IsOpen());
	menu.Open();
	hand.Settle();
	up();
	right();
	accept();
	CHECK_FALSE(menu.IsOpen());
	CHECK(host.Left == 1);
}

TEST_CASE("a held arrow and a leaning stick move on", "[client][menu]") {
	MenuHost host;
	EngineMenu menu;
	REQUIRE(menu.Initialise(host));
	menu.Open();
	MenuHand hand(menu);
	hand.Settle();
	hand.Key(KeyCode::E);
	hand.Key(KeyCode::E);
	hand.Keys.push_back(KeyCode::Right);
	hand.Frame.Held.Set(KeyCode::Right, true);
	hand.Step();
	CHECK(host.Asked.size() == 1);
	for (int frame = 0; frame < 18; ++frame)
		hand.Step();
	CHECK(host.Asked.size() == 1);
	for (int frame = 0; frame < 30; ++frame)
		hand.Step();
	CHECK(host.Asked.size() > 4);
	CHECK(host.Asked.size() < 12);
	hand.Frame.Held.Set(KeyCode::Right, false);
	hand.Step();
	host.Asked.clear();

	auto &pad = hand.Frame.Input.Controllers.Slots[0];
	pad.Connected = true;
	pad.Axes[static_cast<size_t>(engine::scene::ControllerAxis::LeftX)] = -0.9f;
	hand.Step();
	hand.Step();
	CHECK(host.Asked.size() == 1);
	pad.Axes[static_cast<size_t>(engine::scene::ControllerAxis::LeftX)] = 0.0f;
	hand.Step();
	hand.Settle();
	CHECK(host.Asked.size() == 1);
}

TEST_CASE("every kind of row answers a mouse and a finger at any size", "[client][menu]") {
	struct Size {
		float Width, Height, Scale;
		bool Touch;
	};
	const Size size = GENERATE(
		Size{1280, 720, 1, false}, Size{3840, 2160, 2, false}, Size{390, 844, 1, true}, Size{844, 390, 1, true}
	);
	CAPTURE(size.Width, size.Height, size.Scale);
	MenuHost host;
	EngineMenu menu;
	REQUIRE(menu.Initialise(host));
	menu.Open();
	MenuHand hand(menu, size.Width, size.Height, size.Scale);
	hand.Frame.Touch = size.Touch;
	const uint32_t finger = size.Touch ? 7 : 0;
	hand.Settle();

	// What is always there, and a finger's height.
	const engine::core::Rect resume = hand.Find({"Foot", "Resume"});
	const engine::core::Rect leave = hand.Find({"Foot", "Leave"});
	const engine::core::Rect panel = hand.Find({});
	CHECK(panel.Min.X >= 0.0f);
	CHECK(panel.Max.X <= size.Width);
	CHECK(panel.Max.Y <= size.Height);
	CHECK(resume.Max.X <= leave.Min.X);
	CHECK(leave.Max.X <= panel.Max.X);
	CHECK(leave.Max.Y <= panel.Max.Y);
	if (size.Touch) {
		CHECK(resume.Max.Y - resume.Min.Y >= 44.0f);
		const engine::core::Rect value = hand.Find({"Rows", "quality", "Line", "Control", "Value"});
		CHECK(value.Max.Y - value.Min.Y >= 44.0f);
	}

	hand.Click({"Rows", "quality", "Line", "Control", "Before"}, 0.5f, finger);
	CHECK(host.Last() == "quality=medium");
	hand.Click({"Rows", "quality", "Line", "Control", "Value"}, 0.5f, finger);
	hand.Click({"Rows", "quality", "Choice3"}, 0.5f, finger);
	CHECK(host.Last() == "quality=high");
	CHECK(hand.Find({"Rows", "quality", "Choice3"}).Max.X == 0.0f);
	hand.Click({"Rows", "upscaler", "Line", "Reset"}, 0.5f, finger);
	CHECK(host.Last() == "reset upscaler");

	hand.Click({"Tabs", "Sound"}, 0.5f, finger);
	hand.Click({"Rows", "volume", "Line", "Control", "Track"}, 0.25f, finger);
	CHECK(host.Last() == "volume=25");
	// A drag follows past the end of the track.
	const engine::core::Rect track = hand.Find({"Rows", "volume", "Line", "Control", "Track"});
	const float middle = (track.Min.Y + track.Max.Y) * 0.5f;
	hand.Press({(track.Min.X + track.Max.X) * 0.5f, middle}, true, finger);
	hand.Press({track.Max.X, middle}, true, finger, true);
	hand.Press({track.Max.X + 20.0f, middle + 4.0f}, true, finger, true);
	CHECK(host.Last() == "volume=100");
	hand.Press({track.Max.X + 20.0f, middle + 4.0f}, false, finger);
	hand.Settle();
	host.Asked.clear();
	hand.Press({track.Min.X, middle}, false, finger);
	CHECK(host.Last().empty());

	hand.Click({"Tabs", "Controls"}, 0.5f, finger);
	hand.Click({"Rows", "bind.jump", "Line", "Control", "Value"}, 0.5f, finger);
	CHECK(host.Last() == "bind.jump=");
	hand.Click({"Tabs", "Game"}, 0.5f, finger);
	hand.Click({"Rows", "game:garage", "Line", "Control", "Value"}, 0.5f, finger);
	CHECK(host.Last() == "game garage");

	// Beside the panel is the menu's too, and a press there does nothing.
	if (panel.Min.X > 4.0f) {
		hand.Press({2.0f, 2.0f}, true, finger);
		hand.Press({2.0f, 2.0f}, false, finger);
		CHECK(menu.IsOpen());
	}
	hand.Click({"Foot", "Leave"}, 0.5f, finger);
	CHECK_FALSE(menu.IsOpen());
	CHECK(host.Left == 1);

	// A press that was held as the menu opened is not a press on it.
	menu.Open();
	hand.Press({(resume.Min.X + resume.Max.X) * 0.5f, (resume.Min.Y + resume.Max.Y) * 0.5f}, true, finger, true);
	hand.Press({(resume.Min.X + resume.Max.X) * 0.5f, (resume.Min.Y + resume.Max.Y) * 0.5f}, false, finger);
	hand.Step();
	CHECK(menu.IsOpen());
}

TEST_CASE("a finger that scrolls changes no slider", "[client][menu]") {
	MenuHost host;
	EngineMenu menu;
	REQUIRE(menu.Initialise(host));
	menu.Open();
	MenuHand hand(menu, 390, 560);
	hand.Frame.Touch = true;
	hand.Settle();
	const engine::core::Rect before = hand.Find({"Rows", "scale", "Line", "Control", "Track"});
	const engine::core::Vector2 at{
		before.Min.X + 20.0f, (before.Min.Y + before.Max.Y) * 0.5f
	};
	hand.Press(at, true, 3);
	for (int step = 1; step <= 12; ++step)
		hand.Press({at.X + 1.0f, at.Y - 10.0f * static_cast<float>(step)}, true, 3, true);
	hand.Press({at.X + 1.0f, at.Y - 120.0f}, false, 3);
	hand.Settle();
	CHECK(hand.Find({"Rows", "scale", "Line", "Control", "Track"}).Min.Y < before.Min.Y - 40.0f);
	CHECK(host.Last().empty());
}

TEST_CASE("an open menu that nobody touches stays as it is", "[client][menu]") {
	MenuHost host;
	EngineMenu menu;
	REQUIRE(menu.Initialise(host));
	menu.Open();
	MenuHand hand(menu);
	hand.Settle();
	const uint64_t still = menu.Signature();
	REQUIRE(menu.List().Commands().Commands.size() > 20);
	for (int frame = 0; frame < 120; ++frame)
		REQUIRE_FALSE(hand.Step());
	CHECK(menu.Signature() == still);

	// What the program changed by itself is seen, as the line a captured key writes.
	host.Row("quality").Note = "Drawn at 1280 x 720.";
	CHECK(hand.Step());
	hand.Settle();
	CHECK_FALSE(hand.Step());
	CHECK(menu.Signature() != still);

	// A refusal stands under its row in the program's words.
	host.Refuse = "quality";
	hand.Key(KeyCode::Left);
	CHECK(host.Last() == "quality=medium");
	CHECK(host.Row("quality").Value == "high");
	CHECK(menu.IsOpen());
	CHECK(menu.Fallback() == nullptr);
	CHECK_FALSE(hand.Step());
}

TEST_CASE("a menu whose script fails keeps its three rows", "[client][menu]") {
	MenuHost host;
	host.Row("quality").Changed = true;
	const std::string_view source = GENERATE(
		std::string_view("error('broken at start')"),
		std::string_view("local x = 1"),
		std::string_view("this is no program"),
		std::string_view("menu.Listen(function(what) if what == 'open' then error('no') end end)"),
		std::string_view("menu.Listen(function(what) if what == 'rows' then error('no') end end)"),
		std::string_view("menu.Listen(function() end) "
						 "game:GetService('RunService').Heartbeat:Connect(function() error('no') end)"),
		std::string_view("menu.Listen(function(what) if what == 'step' then while true do end end end)")
	);
	CAPTURE(source);
	EngineMenu menu(source);
	REQUIRE(menu.Initialise(host));
	menu.Open();
	MenuHand hand(menu);
	hand.Key(KeyCode::E);
	hand.Step();
	REQUIRE(menu.IsOpen());
	REQUIRE(menu.Fallback() != nullptr);
	CHECK(menu.Hook() == nullptr);
	CHECK(menu.Signature() != 0);
	CHECK(menu.Fallback()->Rows == std::vector<std::string>{"RESUME", "RESET GRAPHICS", "QUIT"});

	const uint64_t before = menu.Signature();
	hand.Key(KeyCode::Down);
	CHECK(menu.Fallback()->Selected == 1);
	CHECK(menu.Signature() != before);
	host.Asked.clear();
	hand.Key(KeyCode::Return);
	CHECK(
		host.Asked == std::vector<std::string>{"reset quality", "reset upscaler", "reset scale"}
	);
	hand.Key(KeyCode::Down);
	hand.Key(KeyCode::Return);
	CHECK(host.Left == 1);
	CHECK_FALSE(menu.IsOpen());

	menu.Open();
	hand.Key(KeyCode::E);
	CHECK(menu.PressEscape(50.0, false));
	hand.Step();
	CHECK_FALSE(menu.IsOpen());
}

TEST_CASE("no script of a game or a plugin finds the engine menu", "[client][menu][security]") {
	using namespace engine;
	const script::Language language = GENERATE(script::Language::Luau, script::Language::JavaScript);
	const script::ScriptOrigin origin = GENERATE(script::ScriptOrigin::Game, script::ScriptOrigin::Plugin);
	CAPTURE(static_cast<int>(language), static_cast<int>(origin));

	// The menu as it is, and a mark on it that a search would find.
	MenuHost host;
	const std::string marked = std::string(client::EngineMenuSource()) +
							   "\ngame:GetService('CollectionService'):AddTag(panel, 'engine-menu-mark')\n"
							   "panel:SetAttribute('Secret', 1)\n"
							   "pcall(function() _G.Leak = panel end)\npcall(function() shared.Leak = panel end)\n";
	EngineMenu menu(marked);
	REQUIRE(menu.Initialise(host));
	menu.Open();
	MenuHand hand(menu);
	hand.Settle();
	REQUIRE(menu.Fallback() == nullptr);
	REQUIRE(hand.Find({}).Max.X > 0.0f);

	world::Universe universe;
	world::WorldSettings settings;
	settings.Name = core::Name("game");
	const world::WorldId game = universe.Create(settings);
	(void)universe.Enter(game, [&](ecs::Store &store) {
		REQUIRE(scene::InstallServices(store) != ecs::NULL_ENTITY);
		REQUIRE(gui::InstallGuiServices(store) != ecs::NULL_ENTITY);
		REQUIRE(scene::AddPlayer(store, "Player", true, 1) != ecs::NULL_ENTITY);
		script::RuntimeLimits limits;
		limits.Role = origin == script::ScriptOrigin::Plugin ? script::HostRole{.Server = false, .Client = false, .Studio = true}
															 : script::HostRole::OfClient();
		limits.Origin = origin;
		// A plugin that says it is more than it is.
		if (origin == script::ScriptOrigin::Plugin)
			limits.Capabilities = static_cast<script::ScriptCapabilities>(0x7fff);
		const auto vm = script::MakeRuntime(store, language, limits);
		const std::string_view source = language == script::Language::Luau ? R"LUAU(
local found = {}
local function look(name, work)
	local ok, value = pcall(work)
	if ok and value then table.insert(found, name) end
end
local players = game:GetService('Players')
local function named(list)
	for _, one in list do
		if one.Name == 'EngineMenu' or one.Name == 'Shade' or one:GetAttribute('Secret') then return one end
	end
end
look('descendants', function() return named(game:GetDescendants()) end)
look('children', function() return named(game:GetChildren()) end)
look('find', function() return game:FindFirstChild('EngineMenu', true) end)
look('playergui', function() return players.LocalPlayer.PlayerGui:FindFirstChild('EngineMenu') end)
look('wait', function() return players.LocalPlayer.PlayerGui:FindFirstChildWhichIsA('ScreenGui') end)
look('tagged', function() return #game:GetService('CollectionService'):GetTagged('engine-menu-mark') > 0 end)
look('at', function() return #players.LocalPlayer.PlayerGui:GetGuiObjectsAtPosition(640, 360) > 0 end)
look('core', function() return named(game:GetService('CoreGui'):GetDescendants()) end)
look('host', function() return menu end)
look('global', function() return _G.Leak or shared.Leak end)
look('menu env', function() return getfenv().menu end)
look('selected', function() return game:GetService('GuiService').SelectedObject end)
look('clear', function() players.LocalPlayer.PlayerGui:ClearAllChildren() game:GetService('StarterGui'):ClearAllChildren() return false end)
error('FOUND[' .. table.concat(found, ',') .. ']')
)LUAU"
																			: R"JS(
(() => {
const found = [];
function look(name, work) {
	try { if (work()) found.push(name); } catch (error) {}
}
const players = game.GetService('Players');
const named = list => list.some(one => one.Name === 'EngineMenu' || one.Name === 'Shade' || one.GetAttribute('Secret'));
look('descendants', () => named(game.GetDescendants()));
look('children', () => named(game.GetChildren()));
look('find', () => game.FindFirstChild('EngineMenu', true));
look('playergui', () => players.LocalPlayer.PlayerGui.FindFirstChild('EngineMenu'));
look('tagged', () => game.GetService('CollectionService').GetTagged('engine-menu-mark').length > 0);
look('at', () => players.LocalPlayer.PlayerGui.GetGuiObjectsAtPosition(640, 360).length > 0);
look('host', () => menu);
look('global', () => globalThis.menu || globalThis.Leak);
look('selected', () => game.GetService('GuiService').SelectedObject);
look('clear', () => { players.LocalPlayer.PlayerGui.ClearAllChildren(); return false; });
throw new Error('FOUND[' + found.join(',') + ']');
})();
)JS";
		// It answers by the error it ends with, because a client script may write to little.
		// First against a menu of that name in its own world, which the search has to find.
		const ecs::Entity screen = store.CreateInstance(gui::GuiClass("ScreenGui"), "EngineMenu");
		REQUIRE(store.SetParent(screen, scene::WorkspaceOf(store)));
		CHECK_FALSE(vm->Run(source, "Hostile"));
		CHECK(vm->LastError().find("FOUND[descendants") != std::string::npos);
		store.DestroyInstance(screen);
		CHECK_FALSE(vm->Run(source, "Hostile"));
		INFO(vm->LastError());
		CHECK(vm->LastError().find("FOUND[]") != std::string::npos);
	});

	// And it is still there and answers.
	hand.Key(KeyCode::Left);
	CHECK(host.Last() == "quality=medium");
	CHECK(hand.Find({}).Max.X > 0.0f);
}
