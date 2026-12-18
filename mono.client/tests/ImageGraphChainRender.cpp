// Two script graphs chained in a world: the consumer reads the producer's
// output as `imagegraph-instance://producer#image`. Draw it in the client,
// check the chain reaches the screen, and that ClearCache redraws it. A graph
// evaluated in slices also has to finish while another graph moves every tick, and
// a graph read from a mesh has to follow the mesh.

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

	// The plate's blur is too much work for one frame, so it runs in slices over many.
	// The mover changes an input on every heartbeat for the whole run.
	constexpr const char *SLICED_SCRIPT = R"(
local function make(key, graph)
	local made = Instance.new("ImageGraph")
	made.InstanceKey = key
	made.Parent = workspace
	graph:CommitTo(made)
	return made
end
local plate = NodeGraph.Graph.newImage()
local fill = plate:AddNode("image.solid", { width = 4096, height = 4096, colour = { X = 0, Y = 1, Z = 1, W = 1 } })
local blur = plate:AddNode("image.blur", { radius = 64 })
plate:Link(fill, "Image", blur, "Image")
local small = plate:AddNode("image.resize", { width = 64, height = 64 })
plate:Link(blur, "Image", small, "Image")
plate:SetOutput("image", small)
local mover = NodeGraph.Graph.newImage()
local grey = mover:AddNode("image.solid", { width = 8, height = 8 })
local level = mover:AddNode("image.levels")
mover:Link(grey, "Image", level, "Image")
mover:SetParameter("level", 0)
mover:Bind(level, "output_minimum", "level")
mover:SetOutput("image", level)
local plateGraph, moverGraph = make("plate", plate), make("mover", mover)

local screen = Instance.new("ScreenGui")
screen.Parent = game:GetService("Players").LocalPlayer:FindFirstChild("PlayerGui")
local function show(made, x)
	local label = Instance.new("ImageLabel")
	label.Position = UDim2.new(0, x, 0, 20)
	label.Size = UDim2.new(0, 64, 0, 64)
	label.BackgroundTransparency = 1
	label.BorderSizePixel = 0
	label.Image = made:GetImage("image")
	label.Parent = screen
end
show(plateGraph, 20)
show(moverGraph, 90)

local ticks = 0
game:GetService("RunService").Heartbeat:Connect(function()
	ticks += 1
	moverGraph:SetInput("level", ticks % 100 / 100)
end)
)";

	// A graph painted from a mesh attribute, with inputs that never move. The mesh turns
	// from red to cyan a few ticks in, and only that edit can bring the graph's new colour.
	constexpr const char *MESH_SCRIPT = R"(
local STRIDE = 36
local function quad(red, green, blue)
	local vertices = buffer.create(4 * STRIDE)
	for index, corner in { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } } do
		local at = (index - 1) * STRIDE
		buffer.writef32(vertices, at, corner[1])
		buffer.writef32(vertices, at + 4, corner[2])
		buffer.writef32(vertices, at + 12, corner[1])
		buffer.writef32(vertices, at + 16, corner[2])
		buffer.writef32(vertices, at + 20, red)
		buffer.writef32(vertices, at + 24, green)
		buffer.writef32(vertices, at + 28, blue)
		buffer.writef32(vertices, at + 32, 1)
	end
	local order = buffer.create(24)
	for index, corner in { 0, 1, 2, 0, 2, 3 } do
		buffer.writeu32(order, (index - 1) * 4, corner)
	end
	local layout = { VertexCount = 4, IndexFormat = "u32", Stride = STRIDE, Position = 0, UV = 12, Attribute0 = 20 }
	return layout, vertices, order
end
local mesh = Instance.new("EditableMesh")
mesh.Parent = workspace
assert(mesh:SetGeometryFromBuffer(quad(1, 0, 0)))
local painted = NodeGraph.Graph.newImage()
painted:SetOutput("image", painted:AddNode("image.mesh_attribute", { width = 16, height = 16, mesh = mesh.ContentId, attribute = 0, components = "xyz", padding = 0 }))
local made = Instance.new("ImageGraph")
made.InstanceKey = "painted"
made.Parent = workspace
painted:CommitTo(made)

local screen = Instance.new("ScreenGui")
screen.Parent = game:GetService("Players").LocalPlayer:FindFirstChild("PlayerGui")
local label = Instance.new("ImageLabel")
label.Position = UDim2.new(0, 20, 0, 20)
label.Size = UDim2.new(0, 64, 0, 64)
label.BackgroundTransparency = 1
label.BorderSizePixel = 0
label.Image = made:GetImage("image")
label.Parent = screen

local ticks = 0
game:GetService("RunService").Heartbeat:Connect(function()
	ticks += 1
	if ticks == 20 then
		assert(mesh:SetGeometryFromBuffer(quad(0, 1, 1)))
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

	// Runs one script headless and returns the cyan pixels where its label stands.
	size_t CyanOf(const char *name, const char *source, int frames) {
		const std::filesystem::path root = core::Paths::Base() / name;
		std::filesystem::remove_all(root);
		std::filesystem::create_directories(root);
		const auto script = root / "scene.luau";
		{
			std::ofstream file(script);
			file << source;
			REQUIRE(file.good());
		}
		client::Options options;
		options.Headless = true;
		options.Width = WIDTH;
		options.Height = HEIGHT;
		options.MaximumFrames = frames;
		options.MaximumFrameRate = 60;
		options.Uncapped = true;
		options.ScriptPath = script.string();
		options.ContentSources.clear();
		options.Capture = root / "scene.bmp";
		client::Client client;
		REQUIRE(client.Initialise(options));
		REQUIRE(client.Run() == 0);
		const Surface image(SDL_LoadBMP(options.Capture.string().c_str()), SDL_DestroySurface);
		REQUIRE(image);
		return Cyan(image.get());
	}
}

TEST_CASE(
	"a script graph reading another graph's output draws in the client", "[client][gpu][imagegraph][.]"
) {
	const size_t cyan = CyanOf("imagegraph-chain-render", SCRIPT, 60);
	CAPTURE(cyan);
	CHECK(cyan > 2000);
}

TEST_CASE("a sliced graph finishes while another graph moves every tick", "[client][gpu][imagegraph][.]") {
	const size_t cyan = CyanOf("imagegraph-sliced-render", SLICED_SCRIPT, 600);
	CAPTURE(cyan);
	CHECK(cyan > 2000);
}

TEST_CASE("a mesh graph whose inputs stay still follows edits of its mesh", "[client][gpu][imagegraph][.]") {
	const size_t cyan = CyanOf("imagegraph-mesh-render", MESH_SCRIPT, 120);
	CAPTURE(cyan);
	CHECK(cyan > 2000);
}
