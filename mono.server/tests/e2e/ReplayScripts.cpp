// A scripted game records and replays to the same world.
//
// One scene holds what a recording has to get right: joints of four kinds
// between simulated bodies, unseeded random numbers, delayed tasks and messages
// between two worlds. A live server records it, a second
// server replays the file, and both must end in the same state.

#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Recording.hpp>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <server/Server.hpp>
#include <string>
#include <vector>

TEST_SUITE_ID("server.e2e.replay-scripts")
TEST_TIER("e2e")
TEST_DEPENDS("engine.world.recording")
TEST_DEPENDS("server.host")

using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::Store;

namespace {
	constexpr int64_t TICKS = 120;

	constexpr const char *SCENE = R"(
local RunService = game:GetService("RunService")
local MessagingService = game:GetService("MessagingService")

local function part(size: Vector3, at: Vector3, anchored: boolean): Part
	local made = Instance.new("Part")
	made.Size = size
	made.Position = at
	made.Anchored = anchored
	made.Parent = workspace
	return made
end

local function attach(owner: Part, at: Vector3): Attachment
	local point = Instance.new("Attachment")
	point.Position = at
	point.Parent = owner
	return point
end

local messages, draws = 0, 0
part(Vector3.new(80, 2, 80), Vector3.new(0, -1, 0), true)

-- Four chains hang from one beam, one for each kind of joint. They start level
-- and swing down through each other onto the floor.
local KINDS = { "BallSocketConstraint", "HingeConstraint", "WeldConstraint", "Weld" }
local beam = part(Vector3.new(12, 1, 1), Vector3.new(0, 7, 0), true)
for index, kind in KINDS do
	local previous = beam
	local across = index * 1.2 - 3
	for link = 1, 8 do
		local body = part(Vector3.new(0.6, 0.5, 0.7), Vector3.new(across, 7, link), false)
		if link == 1 or index <= 2 then
			local class: any = if link == 1 then "BallSocketConstraint" else kind
			local joint = Instance.new(class) :: any
			joint.Attachment0 = attach(previous, Vector3.new(if link == 1 then across else 0, 0, 0.5))
			joint.Attachment1 = attach(body, Vector3.new(0, 0, -0.5))
			joint.Parent = body
		elseif kind == "Weld" then
			local joint = Instance.new("Weld")
			joint.Part0 = previous
			joint.Part1 = body
			joint.C0 = CFrame.new(0, 0, 1)
			joint.Parent = body
		else
			local joint = Instance.new("WeldConstraint")
			joint.Part0 = previous
			joint.Part1 = body
			joint.Parent = body
		end
		previous = body
	end
end

MessagingService:SubscribeAsync("replay", function(message)
	messages += 1
	workspace:SetAttribute("Messages", messages)
	-- What another world said decides where this one drops its next body.
	part(Vector3.one, Vector3.new(message % 5, 12, -4), false)
end)

local beat = 0
RunService.Heartbeat:Connect(function()
	beat += 1
	if beat % 15 == 0 then
		MessagingService:PublishAsync("replay", beat)
	end
end)

for drop = 1, 6 do
	task.delay(drop * 0.1, function()
		draws += 1
		workspace:SetAttribute("Draws", draws)
		part(Vector3.one, Vector3.new(math.random() * 6 - 3, 9, math.random(-3, 3)), false)
	end)
end
)";

	double NumberOf(const Store &store, const char *name) {
		engine::ecs::AttributeValue value;
		if (!engine::ecs::GetAttribute(store, engine::scene::WorkspaceOf(store), Name(name), value)) return 0;
		return value.Double;
	}

	// One line for each placed body, so a divergence names the world, the body
	// and how far off it is rather than two hashes.
	std::vector<std::string> BodiesOf(server::Server &host) {
		std::vector<std::string> bodies;
		for (const engine::world::WorldId id : host.Worlds().Worlds()) {
			host.Worlds().Enter(id, [&](Store &store) {
				store.Each<const engine::scene::Transform>(
					[&](Entity entity, const engine::scene::Transform &placed) {
						const auto &at = placed.Frame.Position;
						bodies.push_back(
							std::string(store.Name()) + " " + store.GetFullName(entity) + " " +
							std::to_string(entity.Id) + " at " + std::to_string(at.X) + ", " +
							std::to_string(at.Y) + ", " + std::to_string(at.Z)
						);
					}
				);
			});
		}
		return bodies;
	}

	std::vector<char> Read(const std::filesystem::path &path) {
		std::ifstream stream(path, std::ios::binary);
		return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
	}
}

TEST_CASE("a recorded script scene with joints replays to the same world", "[server][replay]") {
	const auto directory = std::filesystem::temp_directory_path() / "server-e2e-replay-scripts";
	std::error_code ignored;
	std::filesystem::remove_all(directory, ignored);
	REQUIRE(std::filesystem::create_directories(directory));
	const auto scene = directory / "scene.luau";
	const auto source = directory / "source.rec";
	const auto again = directory / "again.rec";
	std::ofstream(scene) << SCENE;

	std::vector<std::string> live;
	std::optional<uint64_t> ended;
	{
		server::Server host;
		server::Options options;
		options.GamePath = scene.string();
		options.Worlds = 2;
		options.Processes = 1;
		options.TickRate = 60.0;
		options.MaximumTicks = TICKS;
		options.Unpaced = true;
		options.RecordPath = source;
		REQUIRE(host.Initialise(options));
		REQUIRE(host.Run().Ticks == TICKS);

		// Every feature the scene is here for has to have happened, or the
		// comparison below proves less than it says.
		for (const engine::world::WorldId id : host.Worlds().Worlds()) {
			host.Worlds().Enter(id, [](Store &store) {
				INFO(store.Name());
				CHECK(
					store.CountMatching<engine::scene::Constraint>() +
						store.CountMatching<engine::scene::WeldConstraint>() +
						store.CountMatching<engine::scene::JointInstance>() ==
					32
				);
				CHECK(NumberOf(store, "Messages") > 0);
				CHECK(NumberOf(store, "Draws") == 6);
			});
		}
		live = BodiesOf(host);
		ended = engine::world::FingerprintOf(host.Worlds());
		REQUIRE(ended);
		host.Shutdown();
	}

	{
		server::Server host;
		server::Options options;
		options.ReplayPath = source;
		options.RecordPath = again;
		REQUIRE(host.Initialise(options));
		const server::RunSummary summary = host.Run();
		CHECK(summary.Ticks == TICKS);

		const std::vector<std::string> replayed = BodiesOf(host);
		REQUIRE(replayed.size() == live.size());
		for (size_t index = 0; index < live.size(); ++index) {
			REQUIRE(replayed[index] == live[index]);
		}
		CHECK(engine::world::FingerprintOf(host.Worlds()) == ended);
		CHECK_FALSE(summary.Failed);
		host.Shutdown();
	}
	std::vector<char> bytes = Read(source);
	REQUIRE_FALSE(bytes.empty());
	CHECK(bytes == Read(again));

	// A replay that ends anywhere else says so. The fingerprint is the last
	// thing in the file.
	bytes.back() = static_cast<char>(bytes.back() ^ 1);
	std::ofstream(source, std::ios::binary)
		.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
	{
		server::Server host;
		server::Options options;
		options.ReplayPath = source;
		REQUIRE(host.Initialise(options));
		CHECK(host.Run().Failed);
		host.Shutdown();
	}
	std::filesystem::remove_all(directory, ignored);
}
