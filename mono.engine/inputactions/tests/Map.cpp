#include <engine/inputactions/Control.hpp>
#include <engine/inputactions/InputActions.hpp>
#include <engine/inputactions/Map.hpp>
#include <engine/inputactions/Profile.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <string>

TEST_SUITE_ID("engine.inputactions.map")

using namespace engine::inputactions;

namespace {
	std::optional<MapDefinition> Parse(std::string_view source, std::vector<MapIssue> &issues) {
		issues.clear();
		return ParseMap(source, issues);
	}

	// Whether some issue names a place and says something.
	bool Names(const std::vector<MapIssue> &issues, std::string_view where, std::string_view text) {
		return std::ranges::any_of(issues, [&](const MapIssue &issue) {
			return issue.Where.find(where) != std::string::npos &&
				   issue.Message.find(text) != std::string::npos;
		});
	}

	std::string Actions(std::string_view rows) {
		return R"({"version": 1, "actions": [)" + std::string(rows) + "]}";
	}

	constexpr std::string_view EVERYTHING = R"({
		"version": 1, "name": "Everything",
		"contexts": [
			{"name": "Menu", "priority": 100, "modal": true},
			{"name": "Drive", "priority": 5}
		],
		"actions": [
			{"name": "Steer", "type": "Vector2", "contexts": ["Drive"], "aggregation": "Latest", "consume": "Performed",
			 "aliases": ["Turn"], "displayName": "Steering", "category": "Vehicle", "rebindable": false,
			 "bindings": [
				{"up": "keyboard/w", "down": "keyboard/s", "left": "keyboard/a", "right": "keyboard/d",
				 "opposing": "Latest", "normalize": false},
				{"control": "gamepad/stick/left", "processors": [
					{"type": "RadialDeadzone", "min": 0.1, "max": 0.9},
					{"type": "Curve", "points": [[0, 0], [0.5, 0.2], [1, 1]]},
					{"type": "Exponent", "power": 1.5}, {"type": "Invert", "y": true},
					{"type": "Scale", "x": 2, "y": 0.5}, {"type": "Clamp", "min": -1, "max": 1},
					{"type": "SwapAxes"}, {"type": "Normalize"}]}]},
			{"name": "Throttle", "type": "Scalar", "bindings": [
				{"positive": "gamepad/trigger/right", "negative": "gamepad/trigger/left"},
				"keyboard/space"]},
			{"name": "Fly", "type": "Vector3", "bindings": [
				{"right": "keyboard/d", "left": "keyboard/a", "up": "keyboard/e", "down": "keyboard/q",
				 "backward": "keyboard/s", "forward": "keyboard/w"}]},
			{"name": "Hand", "type": "Pose", "bindings": ["virtual/Tracker/Left/Grip"]},
			{"name": "Save", "toggleable": true, "bindings": [
				{"control": "keyboard/s", "modifiers": ["keyboard/leftshift", "keyboard/leftcontrol"], "exact": true,
				 "whileProcessed": true}]},
			{"name": "Combo", "bindings": [
				{"sequence": ["keyboard/a", "keyboard/b", "keyboard/a"], "stepTicks": 20},
				{"control": "keyboard/x", "interaction": {"type": "MultiTap", "ticks": 15, "count": 3}},
				{"control": "keyboard/y", "interaction": {"type": "Repeat", "ticks": 20, "interval": 4}},
				{"control": "keyboard/z", "interaction": "Release"},
				{"action": "Throttle", "processors": [{"type": "Threshold", "press": 0.6, "release": 0.3}]}]}
		]
	})";
}

TEST_CASE("a map survives its source, its bytes and the order it was written in", "[inputactions]") {
	std::vector<MapIssue> issues;
	const auto map = Parse(EVERYTHING, issues);
	for (const MapIssue &issue : issues)
		UNSCOPED_INFO(issue.Where << ": " << issue.Message);
	REQUIRE(map.has_value());
	CHECK(issues.empty());

	// Defaults are filled in: the context nobody declared, and the ids.
	REQUIRE(map->FindContext("Gameplay") != nullptr);
	CHECK(map->FindContext("Gameplay")->Active);
	const ActionDefinition *steer = map->FindAction("Steer");
	REQUIRE(steer != nullptr);
	CHECK(steer->Bindings[0].Id == "KeyboardMouse.0");
	CHECK(steer->Bindings[1].Id == "Gamepad.0");
	CHECK(steer->Bindings[0].LatestWins);
	CHECK(steer->Bindings[0].Unbounded);
	const BindingDefinition &save = map->FindAction("Save")->Bindings[0];
	CHECK(save.Modifiers == std::vector<std::string>{"keyboard/leftcontrol", "keyboard/leftshift"});

	const std::string text = WriteMap(*map);
	const auto again = Parse(text, issues);
	REQUIRE(again.has_value());
	CHECK(*again == *map);
	CHECK(WriteMap(*again) == text);
	// Short floats stay short, so a diff shows what somebody changed.
	CHECK(text.find("0.1") != std::string::npos);
	CHECK(text.find("0.10000") == std::string::npos);

	const auto bytes = EncodeMap(*map);
	const auto decoded = DecodeMap(bytes);
	REQUIRE(decoded.has_value());
	CHECK(*decoded == *map);
	CHECK(SignatureOf(*map).size() == 16);

	// The same rows the other way round are the same map, and one changed number
	// is not.
	const std::string one = R"({"name": "A", "bindings": ["keyboard/a"]})";
	const std::string two = R"({"name": "B", "type": "Vector2", "bindings": [{"control": "gamepad/stick/left",
		"processors": [{"type": "RadialDeadzone", "min": 0.2}]}]})";
	const auto forward = Parse(Actions(one + "," + two), issues);
	const auto backward = Parse(Actions(two + "," + one), issues);
	REQUIRE(forward.has_value());
	REQUIRE(backward.has_value());
	CHECK(SignatureOf(*forward) == SignatureOf(*backward));
	MapDefinition changed = *forward;
	changed.FindAction("B")->Bindings[0].Processors[0].Minimum = 0.25f;
	CHECK(SignatureOf(changed) != SignatureOf(*forward));

	// Every truncation and every flipped byte is refused or decodes to a map that
	// writes those very bytes.
	for (size_t size = 0; size < bytes.size(); size++)
		CHECK_FALSE(DecodeMap(std::span(bytes).first(size)).has_value());
	for (size_t at = 0; at < bytes.size(); at += 3) {
		auto broken = bytes;
		broken[at] ^= std::byte{0x41};
		if (const auto read = DecodeMap(broken)) CHECK(EncodeMap(*read) == broken);
	}
}

TEST_CASE("a bad map is refused with the place and the reason", "[inputactions]") {
	std::vector<MapIssue> issues;
	const auto refuses = [&](const std::string &source, std::string_view where, std::string_view text) {
		INFO(source);
		CHECK_FALSE(Parse(source, issues).has_value());
		for (const MapIssue &issue : issues)
			UNSCOPED_INFO(issue.Where << ": " << issue.Message);
		CHECK(Names(issues, where, text));
	};
	refuses("", "", "is not JSON");
	refuses("[]", "", "must be an object");
	refuses("{}", "version", "is missing");
	refuses(R"({"version": 2})", "version", "this build reads 1");
	refuses(R"({"version": 1, "version": 1})", "version", "twice");
	refuses(R"({"version": 1, "extra": 0})", "extra", "not a field");
	refuses(std::string(40, '['), "", "nested deeper");
	// As many names as fit in a map, in one object and in one of its rows. Reading
	// them looks through all that came before for each, which is most of a minute
	// for one map, so the refusal has to come before that.
	{
		std::string wide;
		for (size_t name = 0; wide.size() + 16 < MAXIMUM_MAP_BYTES; name++)
			wide += (wide.empty() ? "\"" : ",\"") + std::to_string(name) + "\":0";
		const auto started = std::chrono::steady_clock::now();
		CHECK_FALSE(Parse("{" + wide + "}", issues).has_value());
		CHECK(Names(issues, "", "more than 64 fields"));
		wide.resize(wide.size() - 200);
		wide.resize(wide.rfind(','));
		CHECK_FALSE(Parse(Actions("{" + wide + "}"), issues).has_value());
		CHECK(Names(issues, "", "more than 64 fields"));
		CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds(2));
	}
	// A colon in a text is no field.
	CHECK(Parse(Actions(R"({"name": "A", "displayName": ")" + std::string(200, ':') + R"("})"), issues));
	refuses(std::string(MAXIMUM_MAP_BYTES + 1, ' '), "", "larger than");
	refuses(Actions(R"({"name": "A"}, {"name": "A"})"), "actions.A", "declared twice");
	const auto joins = [](std::string_view rule, std::string_view binding) {
		return R"({"version": 1, "join": )" + std::string(rule) +
			   R"(, "actions": [{"name": "A", "bindings": [)" + std::string(binding) + "]}]}";
	};
	refuses(joins("7", ""), "join", "must be an object");
	refuses(joins(R"({"action": "B"})", ""), "join.action", "names no action 'B'");
	refuses(
		joins(R"({"action": "A"})", R"("keyboard/e", "gamepad/trigger/left")"), "join.action", "pad button"
	);
	refuses(
		joins(
			R"({"action": "A"})",
			R"({"control": "gamepad/button/south", "modifiers": ["gamepad/button/leftshoulder"]})"
		),
		"join.action",
		"without a modifier"
	);
	refuses(joins(R"({"action": "A", "players": 9})", R"("gamepad/button/south")"), "join.players", "");
	refuses(
		joins(R"({"action": "A", "seats": 2})", R"("gamepad/button/south")"), "join.seats", "not a field"
	);
	refuses(Actions(R"({"bindings": []})"), "actions[0].name", "missing");
	refuses(Actions(R"({"name": "a/b"})"), "actions[0].name", "not a valid name");
	refuses(Actions(R"({"name": "A", "type": "Text"})"), "actions.A.type", "Boolean");
	refuses(Actions(R"({"name": "A", "contexts": ["Nowhere"]})"), "actions.A.contexts", "Nowhere");
	refuses(
		Actions(R"({"name": "A", "bindings": ["keyboard/none"]})"),
		"actions.A.bindings[0]",
		"is not a control"
	);
	refuses(Actions(R"({"name": "A", "bindings": ["virtual/a/b"]})"), "bindings[0]", "is not a control");
	refuses(
		Actions(R"({"name": "A", "type": "Vector2", "bindings": ["keyboard/a"]})"),
		"bindings[0]",
		"gives a Boolean"
	);
	refuses(
		Actions(R"({"name": "A", "type": "Scalar", "bindings": ["gamepad/stick/left"]})"),
		"bindings[0]",
		"gives a Vector2"
	);
	refuses(Actions(R"({"name": "A", "bindings": [{}]})"), "bindings[0]", "names no control");
	refuses(
		Actions(R"({"name": "A", "type": "Vector2", "bindings": [{"up": "gamepad/stick/left"}]})"),
		"bindings[0].up",
		"cannot be pressed"
	);
	refuses(
		Actions(
			R"({"name": "A", "bindings": [{"id": "x", "control": "keyboard/a"}, {"id": "x", "control": "keyboard/b"}]})"
		),
		"bindings[1].id",
		"used twice"
	);
	refuses(Actions(R"({"name": "A", "type": "Vector2", "toggleable": true})"), "toggleable", "Boolean");
	refuses(
		Actions(R"({"name": "A", "aliases": ["B"]}, {"name": "B"})"),
		"actions.A.aliases",
		"already belongs to B"
	);
	refuses(Actions(R"({"name": "A", "bindings": [{"sequence": ["keyboard/a"]}]})"), "sequence", "2 to 16");
	refuses(
		Actions(
			R"({"name": "A", "bindings": [{"control": "keyboard/a", "interaction": {"type": "Hold", "ticks": 0}}]})"
		),
		"interaction.ticks",
		"whole number"
	);
	const auto processor = [&](std::string_view row, std::string_view text) {
		refuses(
			Actions(
				R"({"name": "A", "type": "Vector2", "bindings": [{"control": "gamepad/stick/left", "processors": [)" +
				std::string(row) + "]}]}"
			),
			"processors[0]",
			text
		);
	};
	processor(R"({"type": "RadialDeadzone", "min": 0.9, "max": 0.2})", "min < max");
	processor(R"({"type": "Curve", "points": [[0, 0]]})", "2 to 16");
	processor(R"({"type": "Curve", "points": [[0, 0], [0, 1]]})", "must rise");
	processor(R"({"type": "Exponent", "power": 0})", "0.1 to 10");
	processor(R"({"type": "Scale", "factor": 1e99})", "must be a number");
	processor(R"({"type": "Smooth"})", "must be one of");

	// A ring of actions is named, however it is entered.
	refuses(
		Actions(R"({"name": "A", "bindings": [{"action": "B"}]}, {"name": "B", "bindings": [{"action": "C"}]},
			{"name": "C", "bindings": [{"action": "A"}]})"),
		"actions.A",
		"A -> B -> C -> A"
	);

	// Limits hold before anything of their size is kept.
	std::string many;
	for (size_t index = 0; index <= MAXIMUM_ACTIONS; index++)
		many += (index == 0 ? "" : ",") + std::string(R"({"name": "A)") + std::to_string(index) + R"("})";
	refuses(Actions(many), "actions", "at most 1024");
	std::string bindings;
	for (size_t index = 0; index <= MAXIMUM_BINDINGS_PER_ACTION; index++)
		bindings += (index == 0 ? "" : ",") + std::string(R"("keyboard/a")");
	refuses(Actions(R"({"name": "A", "bindings": [)" + bindings + "]}"), "bindings", "at most 32");

	// One read names every mistake.
	CHECK_FALSE(
		Parse(Actions(R"({"name": "A", "type": "Text"}, {"name": "B", "bindings": ["nothing"]})"), issues)
	);
	CHECK(Names(issues, "actions.A", ""));
	CHECK(Names(issues, "actions.B", ""));
}

TEST_CASE("layers replace by name and the default map parses", "[inputactions]") {
	const MapDefinition &base = DefaultMap();
	REQUIRE(base.FindAction("Move") != nullptr);
	CHECK(base.FindAction("Move")->Kind == ValueKind::Vector2);
	CHECK(base.FindAction("Jump")->Kind == ValueKind::Boolean);

	std::vector<MapIssue> issues;
	const auto project = Parse(
		R"({"version": 1, "name": "Mine", "contexts": [{"name": "Gameplay", "priority": 7, "active": true}],
			"actions": [{"name": "Hop", "aliases": ["Jump"], "bindings": ["keyboard/h"]},
						{"name": "Fire", "bindings": ["keyboard/f"]}]})",
		issues
	);
	const auto script = Parse(Actions(R"({"name": "Wave", "bindings": ["keyboard/v"]})"), issues);
	REQUIRE(project.has_value());
	REQUIRE(script.has_value());
	MapDefinition merged = MergeMaps(std::vector<MapDefinition>{base, *project, *script});
	REQUIRE(NormalizeMap(merged, issues));
	CHECK(merged.Name == "Mine");
	// A renamed action takes the old one's place.
	CHECK(merged.FindAction("Jump") == nullptr);
	CHECK(merged.FindAction("Hop") != nullptr);
	CHECK(merged.FindAction("Fire")->Bindings.size() == 1);
	CHECK(merged.FindAction("Move") != nullptr);
	// The script's layer never mentioned the context, so the project's stands.
	CHECK(merged.FindContext("Gameplay")->Priority == 7);
}

TEST_CASE("control paths are stable, canonical and bounded", "[inputactions]") {
	for (const ControlDescription &row : Controls()) {
		const ControlId control = FindControl(row.Path);
		REQUIRE(control.IsValid());
		CHECK(PathOf(control) == row.Path);
		CHECK_FALSE(DisplayOf(control).empty());
	}
	CHECK(FindControl("Keyboard/SPACE") == KeyControl(engine::scene::KeyCode::Space));
	CHECK(DisplayOf(FindControl("keyboard/leftshift")) == "Left Shift");
	CHECK(DisplayOf(FindControl("keyboard/one")) == "1");
	CHECK(FindControl("keyboard/scancode/w") == ScancodeControl(engine::scene::KeyCode::W));
	CHECK(FindControl("gamepad/button/south") == GamepadControl(engine::scene::ControllerButton::A));
	const ControlId field = FindControl("virtual/Hand/Left/Pinch");
	REQUIRE(field.IsVirtual());
	CHECK(PathOf(field) == "virtual/Hand/Left/Pinch");
	CHECK(field == VirtualControl("Hand", "Left", "Pinch"));
	for (const char *bad :
		 {"", "/", "virtual", "virtual/", "virtual/a/b", "virtual/a/b/c/d", "virtual//b/c", "mouse"})
		CHECK_FALSE(FindControl(bad).IsValid());
	CHECK_FALSE(FindControl("virtual/a/b/" + std::string(MAXIMUM_NAME_BYTES + 1, 'x')).IsValid());
	CHECK_FALSE(FindControl(std::string(MAXIMUM_PATH_BYTES + 1, 'x')).IsValid());
	CHECK_FALSE(IsValidName("line\nbreak"));
}

TEST_CASE("a profile keeps what it can, names what it cannot and survives a new map", "[inputactions]") {
	std::vector<MapIssue> issues;
	const auto map = Parse(
		R"({"version": 1, "name": "Game", "actions": [
			{"name": "Move", "type": "Vector2", "bindings": [
				{"id": "Keys", "up": "keyboard/w", "down": "keyboard/s", "left": "keyboard/a", "right": "keyboard/d"},
				{"id": "Stick", "control": "gamepad/stick/left", "processors": [{"type": "RadialDeadzone", "min": 0.2}]}]},
			{"name": "Hop", "aliases": ["Jump"], "toggleable": true, "bindings": [{"id": "Key", "control": "keyboard/space"},
				{"id": "Long", "control": "keyboard/b", "interaction": {"type": "Hold", "ticks": 20}}]},
			{"name": "Fixed", "rebindable": false, "bindings": [{"id": "Key", "control": "keyboard/p"}]},
			{"name": "Use", "bindings": [{"id": "Key", "control": "keyboard/e"}]}]})",
		issues
	);
	REQUIRE(map.has_value());

	issues.clear();
	const auto profile = ParseProfile(
		R"({"version": 1, "map": "Game", "future": true,
			"accessibility": {"swapSticks": true, "stickDeadzone": 0.4, "holdScale": 2, "stickyModifiers": true, "chordSeconds": 99, "rumbleStrength": 0.25, "toggles": ["Hop"], "mouseSensitivity": "fast"},
			"bindings": [
				{"action": "Jump", "binding": "Key", "controls": ["keyboard/j"]},
				{"action": "Move", "binding": "Keys", "controls": ["keyboard/up", "keyboard/down", "keyboard/left", "keyboard/right"]},
				{"action": "Move", "binding": "Stick", "controls": ["keyboard/a"]},
				{"action": "Gone", "binding": "Key", "controls": ["keyboard/g"]},
				{"action": "Hop", "binding": "Gone", "controls": ["keyboard/g"]},
				{"action": "Fixed", "binding": "Key", "controls": ["keyboard/g"]},
				{"action": "Use", "binding": "Key", "controls": [""]},
				{"action": "Use", "binding": "Key", "controls": ["no/such"]},
				17]})",
		issues
	);
	REQUIRE(profile.has_value());
	// The unknown field, the unusable setting and the two bad rows are named, and
	// cost nothing else.
	CHECK(std::ranges::none_of(issues, &MapIssue::Fatal));
	CHECK(Names(issues, "future", ""));
	CHECK(Names(issues, "accessibility.mouseSensitivity", ""));
	CHECK(Names(issues, "bindings[7]", "no/such"));
	CHECK(Names(issues, "bindings[8]", "object"));
	CHECK(profile->Overrides.size() == 7);
	CHECK(profile->Access.MouseSensitivity == 1.0f);
	CHECK(profile->Access.StickyModifiers);
	CHECK(profile->Access.ChordSeconds == 2.0f);
	CHECK(profile->Access.RumbleStrength == 0.25f);

	std::vector<MapIssue> rewritten;
	const auto same = ParseProfile(WriteProfile(*profile), rewritten);
	REQUIRE(same.has_value());
	CHECK(*same == *profile);
	CHECK(rewritten.empty());

	std::vector<OrphanedOverride> orphans;
	const MapDefinition applied = ApplyProfile(*map, *profile, orphans);
	CHECK(applied.FindAction("Hop")->Bindings[0].Controls == std::vector<std::string>{"keyboard/j"});
	CHECK(applied.FindAction("Move")->Bindings[0].Controls[0] == "keyboard/up");
	// The stick could not become a key, so it kept its own control, swapped and
	// with the person's deadzone.
	CHECK(applied.FindAction("Move")->Bindings[1].Controls[0] == "gamepad/stick/right");
	CHECK(applied.FindAction("Move")->Bindings[1].Processors[0].Minimum == 0.4f);
	CHECK(applied.FindAction("Hop")->Bindings[1].Interaction.Ticks == 40);
	CHECK(applied.FindAction("Fixed")->Bindings[0].Controls[0] == "keyboard/p");
	CHECK(applied.FindAction("Use")->Bindings[0].Controls[0].empty());
	REQUIRE(orphans.size() == 4);
	CHECK_FALSE(orphans[0].Reason.empty());
	CHECK(orphans[1].Reason.find("no action Gone") != std::string::npos);
	CHECK(orphans[2].Reason.find("no binding Gone") != std::string::npos);
	CHECK(orphans[3].Reason.find("does not let") != std::string::npos);
	// An empty profile changes nothing at all.
	CHECK(ApplyProfile(*map, {}, orphans) == *map);

	for (const char *bad : {"", "[]", "{}", R"({"version": "1"})", R"({"version": -1})"})
		CHECK_FALSE(ParseProfile(bad, issues).has_value());
}

TEST_CASE("conflicts are hard only when one press would do two things", "[inputactions]") {
	std::vector<MapIssue> issues;
	const auto map = Parse(
		R"({"version": 1,
			"contexts": [{"name": "Gameplay", "active": true}, {"name": "Menu", "priority": 10}],
			"actions": [
				{"name": "Use", "bindings": ["keyboard/e"]},
				{"name": "Open", "bindings": ["keyboard/e"]},
				{"name": "Pick", "contexts": ["Menu"], "bindings": ["keyboard/e"]},
				{"name": "Inspect", "bindings": [{"control": "keyboard/e", "interaction": {"type": "Hold", "ticks": 30}}]},
				{"name": "Evade", "bindings": [{"control": "keyboard/e", "modifiers": ["keyboard/leftshift"], "exact": true}]},
				{"name": "Aim", "consume": "Never", "bindings": ["mouse/button/secondary"]},
				{"name": "Peek", "consume": "Never", "bindings": ["mouse/button/secondary"]}]})",
		issues
	);
	REQUIRE(map.has_value());
	const auto conflicts = FindConflicts(*map);
	const auto between = [&](std::string_view one, std::string_view other) -> const BindingConflict * {
		for (const BindingConflict &row : conflicts)
			if ((row.Action == one && row.OtherAction == other) ||
				(row.Action == other && row.OtherAction == one))
				return &row;
		return nullptr;
	};
	REQUIRE(between("Use", "Open") != nullptr);
	CHECK(between("Use", "Open")->Hard);
	CHECK(conflicts.front().Hard);
	REQUIRE(between("Use", "Pick") != nullptr);
	CHECK_FALSE(between("Use", "Pick")->Hard);
	REQUIRE(between("Use", "Inspect") != nullptr);
	CHECK_FALSE(between("Use", "Inspect")->Hard);
	REQUIRE(between("Aim", "Peek") != nullptr);
	CHECK_FALSE(between("Aim", "Peek")->Hard);
	CHECK(between("Use", "Evade") == nullptr);
	for (const BindingConflict &row : FindConflicts(*map, "Pick"))
		CHECK((row.Action == "Pick" || row.OtherAction == "Pick"));
}
