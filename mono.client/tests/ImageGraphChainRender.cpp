// Two script graphs chained in a world: the consumer reads the producer's
// output as `imagegraph-instance://producer#image`. Draw it in the client,
// check the chain reaches the screen, and that ClearCache redraws it.

#include <engine/core/Paths.hpp>
#include <engine/testing/Suite.hpp>

#include <SDL3/SDL.h>
#include <catch2/catch_test_macros.hpp>

#include <client/Client.hpp>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

TEST_SUITE_ID("client.imagegraphchain.render")
TEST_DEPENDS("client.scene.tick")

namespace {
	using namespace engine;
	using Surface = std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)>;

	constexpr int WIDTH = 160;
	constexpr int HEIGHT = 120;
	constexpr int FRAMES = 60;

	// Producer: solid red. Consumer: the producer inverted, so cyan on screen.
	// ClearCache runs a few frames in, so the last frame shows the redraw.
	constexpr const char *SCRIPT = R"(
local function graph(key, document)
	local instance = Instance.new("ImageGraph")
	instance.InstanceKey = key
	instance.Parent = workspace
	instance:SetGraphDocument(document)
	return instance
end
local producer = NodeGraph.Graph.newImage()
producer:SetOutput("image", producer:AddNode("image.solid", { width = 8, height = 8, colour = { X = 1, Y = 0, Z = 0, W = 1 } }))
local made = Instance.new("ImageGraph")
made.InstanceKey = "producer"
made.Parent = workspace
producer:CommitTo(made)

local consumer = NodeGraph.Graph.newImage()
local source = consumer:AddNode("image.source", { path = "imagegraph-instance://producer#image" })
local inverted = consumer:AddNode("image.invert")
consumer:Link(source, "Image", inverted, "Image")
consumer:SetOutput("image", inverted)
local reader = Instance.new("ImageGraph")
reader.InstanceKey = "consumer"
reader.Parent = workspace
consumer:CommitTo(reader)

local screen = Instance.new("ScreenGui")
screen.Parent = game:GetService("Players").LocalPlayer:FindFirstChild("PlayerGui")
local label = Instance.new("ImageLabel")
label.Position = UDim2.new(0, 20, 0, 20)
label.Size = UDim2.new(0, 64, 0, 64)
label.BackgroundTransparency = 1
label.BorderSizePixel = 0
label.Image = reader:GetImage("image")
label.Parent = screen

local frames = 0
game:GetService("RunService").Heartbeat:Connect(function()
	frames += 1
	if frames == 10 then
		made:ClearCache()
		reader:ClearCache()
	end
end)
)";

	size_t Cyan(SDL_Surface *image) {
		size_t count = 0;
		for (int y = 20; y < 84 && y < image->h; ++y)
			for (int x = 20; x < 84 && x < image->w; ++x) {
				Uint8 red = 0, green = 0, blue = 0, alpha = 0;
				if (!SDL_ReadSurfacePixel(image, x, y, &red, &green, &blue, &alpha)) continue;
				count += red < 60 && green > 190 && blue > 190;
			}
		return count;
	}
}

TEST_CASE(
	"a script graph reading another graph's output draws in the client", "[client][gpu][imagegraph][.]"
) {
	const std::filesystem::path root = core::Paths::Base() / "imagegraph-chain-render";
	std::filesystem::remove_all(root);
	std::filesystem::create_directories(root);
	const auto script = root / "chain.luau";
	{
		std::ofstream file(script);
		file << SCRIPT;
		REQUIRE(file.good());
	}
	client::Options options;
	options.Headless = true;
	options.Width = WIDTH;
	options.Height = HEIGHT;
	options.MaximumFrames = FRAMES;
	options.MaximumFrameRate = 60;
	options.Uncapped = true;
	options.ScriptPath = script.string();
	options.ContentSources.clear();
	options.Capture = root / "chain.bmp";
	client::Client client;
	REQUIRE(client.Initialise(options));
	REQUIRE(client.Run() == 0);
	const Surface image(SDL_LoadBMP(options.Capture.string().c_str()), SDL_DestroySurface);
	REQUIRE(image);
	const size_t cyan = Cyan(image.get());
	CAPTURE(cyan);
	CHECK(cyan > 2000);
}
