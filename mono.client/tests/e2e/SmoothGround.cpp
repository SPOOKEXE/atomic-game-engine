// The client program itself, on smooth ground that is dug and painted while it runs.
//
// A running program closes its list of components before the first tick, and stops at one
// that turns up later. No other test closes it, so only this one sees such a component.

#include <engine/core/Paths.hpp>
#include <engine/testing/Suite.hpp>

#include <SDL3/SDL.h>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

TEST_SUITE_ID("client.e2e.smoothground")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scene.smoothterrain")
TEST_DEPENDS("client.scene.tick")

namespace {
	// Digs and paints in the first tick, and again after the ground has been drawn and made solid.
	constexpr const char *SCRIPT = R"(--!strict
local ground = workspace.Terrain
ground.Generator = "Island"
ground.VerticalExtent = 400
ground.Horizon = 20000
ground.Smooth = true
ground.Enabled = true
local sand = Instance.new("TerrainLayer")
sand.Index = 0
sand.Color = Color3.new(0.8, 0.7, 0.5)
sand.Parent = ground
local down = Vector3.new(0, -8000, 0)
local place = assert(ground:FindGround(Vector3.new(0, 4000, 0), down), "no ground")
assert(ground:DigBall(place, 12), "not dug")
assert(ground:PaintBall(place + Vector3.new(30, 0, 0), 10, 0), "not painted")
assert(ground:FillBlock(place + Vector3.new(-30, 0, 0), Vector3.new(10, 20, 10), 0), "not filled")
local ticks = 0
game:GetService("RunService").Heartbeat:Connect(function()
	ticks += 1
	if ticks == 10 then
		assert(ground:DigBall(place - Vector3.new(0, 10, 0), 12), "not dug again")
	elseif ticks == 20 then
		local bottom = assert(ground:FindGround(place + Vector3.new(0, 50, 0), down), "no bottom")
		print(if bottom.Y < place.Y - 18 then "the hole is deep" else "the hole is shallow")
	end
end)
)";
}

TEST_CASE("the client runs on smooth ground that is dug and painted", "[client][gpu][process]") {
	const std::filesystem::path program = engine::core::Paths::Base().parent_path() / "client" /
#ifdef _WIN32
										  "client.exe";
#else
										  "client";
#endif
	REQUIRE(std::filesystem::exists(program));
	const std::filesystem::path script =
		std::filesystem::temp_directory_path() /
		("smooth-ground-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
		 ".luau");
	std::ofstream(script) << SCRIPT;
	const std::string programText = program.string(), scriptText = script.string();
	const std::array<const char *, 15> arguments{
		programText.c_str(),
		"--headless",
		"--entities",
		"0",
		"--frames",
		"90",
		"--max-fps",
		"60",
		"--width",
		"320",
		"--height",
		"180",
		"--script",
		scriptText.c_str(),
		nullptr
	};
	const SDL_PropertiesID how = SDL_CreateProperties();
	SDL_SetPointerProperty(how, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, const_cast<char **>(arguments.data()));
	SDL_SetNumberProperty(how, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
	SDL_SetBooleanProperty(how, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
	const std::unique_ptr<SDL_Process, decltype(&SDL_DestroyProcess)> client(
		SDL_CreateProcessWithProperties(how), &SDL_DestroyProcess
	);
	SDL_DestroyProperties(how);
	INFO(SDL_GetError());
	REQUIRE(client != nullptr);
	size_t length = 0;
	int left = -1;
	const std::unique_ptr<void, decltype(&SDL_free)> read(
		SDL_ReadProcess(client.get(), &length, &left), &SDL_free
	);
	std::filesystem::remove(script);
	const std::string said = read ? std::string(static_cast<const char *>(read.get()), length) : "";
	INFO(said);
	CHECK(left == 0);
	CHECK(said.find("[error]") == std::string::npos);
	CHECK(said.find("the hole is deep") != std::string::npos);
}
