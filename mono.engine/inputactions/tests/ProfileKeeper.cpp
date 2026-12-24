#include <engine/inputactions/ProfileKeeper.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <sstream>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.inputactions.profilekeeper")
TEST_DEPENDS("engine.inputactions.map")

using namespace engine;
using namespace engine::inputactions;

namespace {
	// A folder of this test's own, gone afterwards.
	struct Scratch {
		std::filesystem::path Path = std::filesystem::temp_directory_path() /
									 ("mono-profiles-" + std::to_string(std::random_device{}()));

		~Scratch() {
			std::error_code ignored;
			std::filesystem::remove_all(Path, ignored);
		}
		size_t Files() const {
			if (!std::filesystem::exists(Path)) return 0;
			size_t count = 0;
			for ([[maybe_unused]] const auto &entry : std::filesystem::directory_iterator(Path))
				count++;
			return count;
		}
		std::string Text(const std::string &name) const {
			std::ifstream input(Path / name, std::ios::binary);
			std::ostringstream text;
			text << input.rdbuf();
			return text.str();
		}
		void Put(const std::string &name, std::string_view text) const {
			std::filesystem::create_directories(Path);
			std::ofstream(Path / name, std::ios::binary) << text;
		}
	};

	constexpr std::string_view FIRST = R"({"version": 1, "name": "Quest", "actions": [
		{"name": "Use", "bindings": [{"id": "Key", "control": "keyboard/e"}]},
		{"name": "Drop", "bindings": [{"id": "Key", "control": "keyboard/g"}]}]})";
	// The game's next release: `Use` has another name and `Drop` is gone.
	constexpr std::string_view SECOND = R"({"version": 1, "name": "Quest", "actions": [
		{"name": "Interact", "aliases": ["Use"], "bindings": [{"id": "Key", "control": "keyboard/e"}]},
		{"name": "Wave", "bindings": [{"id": "Key", "control": "keyboard/g"}]}]})";
	constexpr std::string_view OTHER = R"({"version": 1, "name": "Racer", "actions": [
		{"name": "Use", "bindings": [{"id": "Key", "control": "keyboard/e"}]}]})";

	std::unique_ptr<InputActions> Playing(std::string_view source) {
		auto actions = std::make_unique<InputActions>();
		std::vector<MapIssue> issues;
		auto map = ParseMap(source, issues);
		REQUIRE(map.has_value());
		REQUIRE(actions->SetLayer("game", 0, std::move(*map), issues));
		return actions;
	}

	void Bind(InputActions &actions, uint8_t slot, std::string action, std::string control) {
		std::string reason;
		const bool bound =
			actions.SetBinding(slot, {std::move(action), "Key", {std::move(control)}, {}}, reason);
		INFO(reason);
		REQUIRE(bound);
	}

	std::string Bound(const InputActions &actions, uint8_t slot, std::string_view action) {
		const BindingOverride *found = actions.Slot(slot)->Profile.Find(action, "Key");
		return found == nullptr || found->Controls.empty() ? std::string() : found->Controls[0];
	}
}

TEST_CASE(
	"a person's controls outlive the client, the map's next version and another game",
	"[inputactions][profile]"
) {
	const Scratch folder;
	const std::string file = ProfileFileName("Quest", 0);
	{
		ProfileKeeper keeper(folder.Path);
		auto actions = Playing(FIRST);
		keeper.Follow(1, *actions, 0.0);
		// Somebody who changed nothing leaves nothing behind.
		keeper.Follow(1, *actions, 10.0);
		CHECK(folder.Files() == 0);

		Bind(*actions, 0, "Use", "keyboard/f");
		keeper.Follow(1, *actions, 10.1);
		CHECK(folder.Files() == 0);
		Bind(*actions, 0, "Drop", "keyboard/h");
		keeper.Follow(1, *actions, 10.2);
		keeper.Follow(1, *actions, 10.9);
		REQUIRE(folder.Files() == 1);
		const std::string saved = folder.Text(file);
		CHECK(saved.find("keyboard/f") != std::string::npos);
		CHECK(saved.find("keyboard/h") != std::string::npos);
		CHECK(saved.find(R"("map": "Quest")") != std::string::npos);

		// Ending writes what was still waiting.
		InputProfile profile = actions->Slot(0)->Profile;
		profile.Access.HoldScale = 2.0f;
		REQUIRE(actions->SetProfile(0, profile));
		keeper.Follow(1, *actions, 11.0);
		CHECK_FALSE(folder.Text(file).find("holdScale") != std::string::npos);
	}
	CHECK(folder.Text(file).find("holdScale") != std::string::npos);

	ProfileKeeper keeper(folder.Path);
	auto updated = Playing(SECOND);
	keeper.Follow(2, *updated, 0.0);
	updated->AdvanceTick(1.0);
	CHECK(updated->Slot(0)->Profile.Access.HoldScale == 2.0f);
	CHECK(updated->MapOf(0).FindAction("Interact")->Bindings[0].Controls[0] == "keyboard/f");
	// The one whose action is gone stays, named, and moves to nobody else.
	CHECK(updated->MapOf(0).FindAction("Wave")->Bindings[0].Controls[0] == "keyboard/g");
	REQUIRE(updated->Slot(0)->Orphans.size() == 1);
	CHECK(updated->Slot(0)->Orphans[0].Reason.find("Drop") != std::string::npos);
	// Reading a profile is not a change to it.
	const std::string before = folder.Text(file);
	keeper.Follow(2, *updated, 100.0);
	keeper.Follow(2, *updated, 200.0);
	CHECK(folder.Text(file) == before);

	// Another game, and back again after a reconnect.
	auto other = Playing(OTHER);
	keeper.Follow(3, *other, 201.0);
	CHECK(other->Slot(0)->Profile.Overrides.empty());
	auto again = Playing(FIRST);
	keeper.Follow(4, *again, 202.0);
	CHECK(Bound(*again, 0, "Use") == "keyboard/f");
	CHECK(Bound(*again, 0, "Drop") == "keyboard/h");

	// The same world takes a map of another name, as when a project's own arrives
	// after the join: what belonged to the first does not follow.
	std::vector<MapIssue> issues;
	REQUIRE(again->SetLayer("game", 0, std::move(*ParseMap(OTHER, issues)), issues));
	keeper.Follow(4, *again, 203.0);
	CHECK(again->Slot(0)->Profile.Overrides.empty());
	keeper.Follow(4, *again, 300.0);
	CHECK(folder.Files() == 1);
	CHECK(folder.Text(file) == before);
}

TEST_CASE("each local player has a profile, and nobody inherits a leaver's", "[inputactions][profile]") {
	const Scratch folder;
	ProfileKeeper keeper(folder.Path);
	auto actions = Playing(FIRST);
	REQUIRE(actions->ActivateSlot(1));
	Bind(*actions, 1, "Use", "keyboard/two");
	keeper.Follow(1, *actions, 0.0);
	Bind(*actions, 0, "Use", "keyboard/one");
	keeper.Follow(1, *actions, 0.1);
	REQUIRE(actions->DeactivateSlot(1));
	keeper.Follow(1, *actions, 0.2);
	CHECK(folder.Text(ProfileFileName("Quest", 1)).find("keyboard/two") != std::string::npos);
	REQUIRE(actions->ActivateSlot(1));
	keeper.Follow(1, *actions, 0.3);
	CHECK(Bound(*actions, 1, "Use") == "keyboard/two");
	CHECK(Bound(*actions, 0, "Use") == "keyboard/one");

	// Gone and back between two calls. The empty profile it starts with must not
	// be taken for a change.
	REQUIRE(actions->DeactivateSlot(1));
	REQUIRE(actions->ActivateSlot(1));
	keeper.Follow(1, *actions, 0.4);
	keeper.Follow(1, *actions, 5.0);
	CHECK(Bound(*actions, 1, "Use") == "keyboard/two");
	CHECK(folder.Text(ProfileFileName("Quest", 1)).find("keyboard/two") != std::string::npos);
}

TEST_CASE(
	"a file this build does not take is put aside, and a folder that fails is said once",
	"[inputactions][profile]"
) {
	const Scratch folder;
	const std::string file = ProfileFileName("Quest", 0);
	const std::string_view text = GENERATE_COPY(
		std::string_view("not a profile"),
		std::string_view(
			R"({"version": 9, "map": "Quest", "bindings": [{"action": "Use", "binding": "Key", "controls": ["keyboard/f"]}]})"
		)
	);
	folder.Put(file, text);
	auto actions = Playing(FIRST);
	{
		ProfileKeeper keeper(folder.Path);
		keeper.Follow(1, *actions, 0.0);
		CHECK_FALSE(keeper.Problem().empty());
		CHECK(Bound(*actions, 0, "Use") == (text.starts_with('{') ? "keyboard/f" : ""));
		// Only a change replaces it.
		CHECK(folder.Text(file) == text);
		Bind(*actions, 0, "Drop", "keyboard/h");
		keeper.Follow(1, *actions, 1.0);
	}
	CHECK(folder.Text(file).find("keyboard/h") != std::string::npos);
	CHECK(folder.Text(file + ".bak") == text);

	// A file where the folder should be.
	ProfileKeeper blocked(folder.Path / file);
	blocked.Follow(2, *actions, 0.0);
	Bind(*actions, 0, "Drop", "keyboard/j");
	blocked.Follow(2, *actions, 1.0);
	blocked.Follow(2, *actions, 2.0);
	CHECK(blocked.Problem().find("Quest") != std::string::npos);
}

TEST_CASE("a profile's file name is safe wherever it is written", "[inputactions][profile]") {
	const std::string hostile = ProfileFileName("../../etc/passwd\n:*", 0);
	CHECK(hostile.find_first_of("/\\:*\n.") == hostile.size() - 5);
	CHECK(ProfileFileName("Quest", 0) != ProfileFileName("quest", 0));
	CHECK(ProfileFileName("a/b", 0) != ProfileFileName("a?b", 0));
	CHECK(ProfileFileName(std::string(5000, 'x'), 7).size() < 80);
	CHECK(ProfileFileName("", 0).ends_with(".json"));
}

TEST_CASE("what is known of a pad is one file for every game", "[inputactions][profile]") {
	const Scratch folder;
	const std::string file(KNOWN_DEVICES_FILE);
	const PadCalibration worn{"045e:0b13", "Worn", {{"gamepad/stick/left/x", {-0.7f, 0.3f, 1.0f}}}};
	{
		ProfileKeeper keeper(folder.Path);
		auto quest = Playing(FIRST);
		keeper.Follow(1, *quest, 0.0);
		quest->SetCalibrations({worn});
		keeper.Follow(1, *quest, 1.0);
		CHECK(folder.Files() == 0);
		keeper.Follow(1, *quest, 1.6);
		CHECK(folder.Text(file).find("045e:0b13") != std::string::npos);
		CHECK(folder.Files() == 1);
		// The next world has it before it was asked.
		auto racer = Playing(OTHER);
		keeper.Follow(2, *racer, 2.0);
		CHECK(racer->Calibrations() == std::vector{worn});
		racer->SetCalibrations({});
		keeper.Follow(2, *racer, 3.0);
	}
	CHECK(folder.Text(file).find("045e:0b13") == std::string::npos);

	// One a person broke: what can be read is, and the rest is put aside.
	folder.Put(file, R"({"version": 1, "calibrations": [7, {"model": "045e:0b13", "axes": [
		{"control": "gamepad/stick/left/x", "low": -0.7, "rest": 0.3, "high": 1}]}]})");
	ProfileKeeper keeper(folder.Path);
	auto quest = Playing(FIRST);
	keeper.Follow(3, *quest, 0.0);
	CHECK(quest->Calibrations().size() == 1);
	CHECK_FALSE(keeper.Problem().empty());
	quest->SetCalibrations({worn});
	keeper.Follow(3, *quest, 1.0);
	keeper.Flush();
	CHECK(folder.Text(file).find("Worn") != std::string::npos);
	CHECK(folder.Text(file + ".bak").find("[7,") != std::string::npos);
}

TEST_CASE(
	"whose a pad is outlives the game, with nothing in the file to know it by", "[inputactions][profile]"
) {
	const Scratch folder;
	const std::string file(KNOWN_DEVICES_FILE);
	const std::vector<PadSeat> seats{{0xfedcba9876543210ull, "045e:0b13", 1}, {0, "054c:0ce6", 2}};
	uint64_t salt = 0;
	{
		ProfileKeeper keeper(folder.Path);
		salt = keeper.Salt();
		CHECK(salt != 0);
		auto quest = Playing(FIRST);
		keeper.Follow(1, *quest, 0.0);
		keeper.Flush();
		// Nothing to remember is no file.
		CHECK(folder.Files() == 0);
		quest->SetSeats(seats);
		keeper.Follow(1, *quest, 1.0);
	}
	CHECK(folder.Files() == 1);
	{
		ProfileKeeper keeper(folder.Path);
		// The same salt, or a pad's fingerprint would be another one.
		CHECK(keeper.Salt() == salt);
		auto racer = Playing(OTHER);
		keeper.Follow(1, *racer, 0.0);
		CHECK(racer->Seats() == seats);
		CHECK(keeper.Problem().empty());
	}

	folder.Put(file, R"({"version": 1, "salt": "not one", "seats": [7, {"player": 3}, {"model": "045e:0b13",
		"player": 9}, {"fingerprint": "ff", "player": 2}, {"fingerprint": "ff", "player": 3}]})");
	ProfileKeeper keeper(folder.Path);
	CHECK(keeper.Salt() != 0);
	CHECK_FALSE(keeper.Problem().empty());
	auto quest = Playing(FIRST);
	keeper.Follow(1, *quest, 0.0);
	CHECK(quest->Seats() == std::vector<PadSeat>{{0, "045e:0b13", 0}, {0xff, "", 1}});
}
