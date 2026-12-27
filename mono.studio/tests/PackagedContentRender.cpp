// Shipped meshes, skinned and not, reach the screen of both programs with no
// content source, and a picture that was not shipped is marked. Studio's own capture
// shows the world it is asked for, a client in Play too.

#include <engine/assets/Builtin.hpp>
#include <engine/assets/Mesh.hpp>
#include <engine/assets/Texture.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/Paths.hpp>
#include <engine/testing/Suite.hpp>

#include <SDL3/SDL.h>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <client/Client.hpp>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <studio/Config.hpp>
#include <studio/Editor.hpp>

TEST_SUITE_ID("studio.packaged-content.render")
TEST_DEPENDS("engine.delivery.packaged")
TEST_DEPENDS("client.scene.tick")
TEST_DEPENDS("studio.contentsources")

namespace {
	using namespace engine;
	namespace fs = std::filesystem;

	constexpr int FRAMES = 90;

	// Three boxes on black: a mesh with its own picture, a skinned one with
	// another, and one whose picture is nowhere. The outer two stand where each
	// keeps to its third of the client's picture and of Studio's wider one.
	constexpr std::string_view SCENE = R"(
local wall = Instance.new("Part")
wall.Anchored = true
wall.Color = Color3.new(0, 0, 0)
wall.Size = Vector3.new(60, 60, 1)
wall.CFrame = CFrame.new(0, 0, -4)
wall.Parent = workspace

local function place(kind: string, name: string, x: number)
	local part = Instance.new(kind) :: any
	part.Anchored = true
	part.MeshId = "demoassets/test/" .. name .. ".amesh"
	part.Size = Vector3.new(2, 2, 2)
	part.CFrame = CFrame.new(x, 0, 0)
	part.Parent = workspace
	return part
end

place("MeshPart", "box", -5.5)
place("MeshPart", "bare", 5.5)
local arm = place("SkinnedMeshPart", "arm", 0)
local bone = Instance.new("Bone")
bone.Name = "Root"
bone.Parent = arm
arm:SetBones({ bone })
)";

	constexpr std::string_view CAMERA = R"(
local camera = Instance.new("Camera")
camera.FieldOfView = 60
camera.CFrame = CFrame.lookAt(Vector3.new(0, 0, 8), Vector3.new(0, 0, 0))
camera.Parent = workspace
workspace.CurrentCamera = camera
camera.CameraType = Enum.CameraType.Scriptable
task.spawn(function()
	local gui = game:GetService("Players").LocalPlayer:WaitForChild("PlayerGui", 5)
	gui:WaitForChild("Chat", 5).Enabled = false
end)
)";

	void WriteFile(const fs::path &path, const void *bytes, size_t size) {
		fs::create_directories(path.parent_path());
		std::ofstream output(path, std::ios::binary);
		output.write(static_cast<const char *>(bytes), static_cast<std::streamsize>(size));
		REQUIRE(output.good());
	}

	template <typename Format, typename Asset> void WriteAsset(const fs::path &path, const Asset &asset) {
		core::ByteWriter writer;
		REQUIRE(Format::Write(writer, asset));
		WriteFile(path, writer.Bytes().data(), writer.Bytes().size());
	}

	void WriteColour(const fs::path &path, std::array<uint8_t, 3> colour) {
		assets::TextureData texture;
		texture.Width = texture.Height = 8;
		for (size_t pixel = 0; pixel < 64; pixel++) {
			for (const uint8_t channel : colour)
				texture.Pixels.push_back(static_cast<std::byte>(channel));
			texture.Pixels.push_back(std::byte{255});
		}
		WriteAsset<assets::Texture>(path, texture);
	}

	assets::MeshData Box(std::string_view texture) {
		assets::MeshData mesh = assets::MakeBuiltin(assets::BuiltinMesh::Cube);
		assets::Submesh whole;
		whole.IndexCount = static_cast<uint32_t>(mesh.Indices.size());
		whole.Texture = "demoassets/test/" + std::string(texture);
		mesh.Submeshes = {whole};
		return mesh;
	}

	// An assets folder as a program ships one, with a pack of its own, and a
	// Studio configuration that names no source.
	struct ShippedProgram {
		fs::path Root = core::Paths::Base() / "packaged-content-render";
		fs::path PreviousAssets = core::Paths::Assets();
		fs::path PreviousConfig = studio::ConfigRoot();

		ShippedProgram() {
			std::error_code ignored;
			fs::remove_all(Root, ignored);
			const fs::path assets = Root / "assets";
			fs::create_directories(assets);
			for (const char *folder : {"shaders", "fonts"})
				fs::copy(PreviousAssets / folder, assets / folder, fs::copy_options::recursive);

			const fs::path pack = assets / "demoassets/test";
			WriteColour(pack / "cyan.atex", {0, 255, 255});
			WriteColour(pack / "yellow.atex", {255, 255, 0});
			WriteAsset<assets::Mesh>(pack / "box.amesh", Box("cyan.atex"));
			WriteAsset<assets::Mesh>(pack / "bare.amesh", Box("absent.atex"));
			assets::MeshData arm = Box("yellow.atex");
			arm.JointCount = 1;
			arm.Skeleton.resize(1);
			arm.Skeleton[0].Name = "Root";
			for (assets::MeshVertex &vertex : arm.Vertices)
				vertex.Weights[0] = 65535;
			WriteAsset<assets::Mesh>(pack / "arm.amesh", arm);

			const fs::path scripts = assets / "examples/scripts";
			WriteFile(scripts / "Shipped.luau", SCENE.data(), SCENE.size());
			WriteFile(scripts / "client/DemoCameras/Shipped.client.luau", CAMERA.data(), CAMERA.size());
			constexpr std::string_view NO_SOURCE = "publisher = \n";
			WriteFile(Root / "config/cdn.json", NO_SOURCE.data(), NO_SOURCE.size());

			core::Paths::SetAssetsOverride(assets);
			studio::SetConfigRoot(Root / "config");
		}
		~ShippedProgram() {
			core::Paths::SetAssetsOverride(PreviousAssets);
			studio::SetConfigRoot(PreviousConfig);
			std::error_code ignored;
			fs::remove_all(Root, ignored);
		}
	};

	struct Colours {
		size_t Cyan = 0;
		size_t Yellow = 0;
		size_t Marker = 0;
	};

	// One third of a picture. Light changes the brightness of a box and not
	// which channels it lacks.
	Colours CountThird(SDL_Surface *image, int third) {
		Colours found;
		bool readable = true;
		for (int y = 0; y < image->h; y++) {
			for (int x = image->w * third / 3; x < image->w * (third + 1) / 3; x++) {
				Uint8 red = 0, green = 0, blue = 0, alpha = 0;
				readable &= SDL_ReadSurfacePixel(image, x, y, &red, &green, &blue, &alpha);
				found.Cyan += green > 60 && blue > 60 && red < green / 2 && red < blue / 2;
				found.Yellow += red > 60 && green > 60 && blue < red / 2 && blue < green / 2;
				found.Marker += blue > 60 && green < blue / 2 && red > green + green / 2;
			}
		}
		REQUIRE(readable);
		return found;
	}

	void CheckPicture(const fs::path &path) {
		std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> image(
			SDL_LoadBMP(path.string().c_str()), SDL_DestroySurface
		);
		REQUIRE(image);
		const Colours box = CountThird(image.get(), 0);
		const Colours arm = CountThird(image.get(), 1);
		const Colours bare = CountThird(image.get(), 2);
		CAPTURE(image->w, image->h, box.Cyan, arm.Yellow, bare.Marker);
		// Each box covers far more than this of its third, whatever its light.
		const size_t enough = static_cast<size_t>(image->w) * static_cast<size_t>(image->h) / 100;
		CHECK(box.Cyan > enough);
		CHECK(arm.Yellow > enough);
		CHECK(bare.Marker > enough / 2);
		CHECK(box.Marker == 0);
		CHECK(arm.Marker == 0);
		CHECK(bare.Cyan + bare.Yellow == 0);
	}
}

TEST_CASE(
	"a client draws shipped meshes with no content source", "[studio][client][gpu][content][packaged][.]"
) {
	const ShippedProgram program;
	client::Options options;
	options.Headless = true;
	options.Width = 480;
	options.Height = 270;
	options.MaximumFrames = FRAMES;
	options.MaximumFrameRate = 60;
	options.Uncapped = true;
	options.ScriptPath = (core::Paths::Assets() / "examples/scripts/Shipped.luau").string();
	options.CaptureSequence = program.Root / "frames";
	options.ContentSources.clear();
	client::Client client;
	REQUIRE(client.Initialise(options));
	CHECK(client.Run() == 0);
	CheckPicture(program.Root / "frames" / (std::to_string(FRAMES - 1) + ".bmp"));
}

TEST_CASE("Studio draws shipped meshes with no content source", "[studio][gpu][content][packaged][.]") {
	const ShippedProgram program;
	studio::Options options;
	options.Headless = true;
	options.MaximumFrames = FRAMES;
	options.Demo = "Shipped.luau";
	// A demo's world is empty until it runs.
	options.StartIn = studio::RunMode::Server;
	options.CaptureWorld = "Shipped";
	options.CameraStart = "0,0,8";
	options.Capture = program.Root / "studio.bmp";
	studio::Editor editor;
	REQUIRE(editor.Initialise(options));
	CHECK(editor.Run() == 0);
	editor.Shutdown();
	CheckPicture(program.Root / "studio.bmp");
}

TEST_CASE(
	"a capture shows the client that Play makes, with the passes it adds", "[studio][gpu][capture][.]"
) {
	const ShippedProgram program;
	// Only the player's own copy of the world has the cyan wall, and the pass that
	// paints the left of the screen yellow.
	constexpr std::string_view EMPTY = "game:GetService('Players').CharacterAutoLoads = false\n";
	constexpr std::string_view WALL = R"(
local wall = Instance.new("Part")
wall.Anchored = true
wall.Material = Enum.Material.Neon
wall.Color = Color3.new(0, 1, 1)
wall.Size = Vector3.new(200, 200, 1)
wall.CFrame = CFrame.new(0, 0, -20)
wall.Parent = workspace
local camera = Instance.new("Camera")
camera.CameraType = Enum.CameraType.Scriptable
camera.CFrame = CFrame.lookAt(Vector3.zero, Vector3.new(0, 0, -20))
camera.Parent = workspace
workspace.CurrentCamera = camera
local shader = Instance.new("ShaderScript")
shader.Name = "SeenPaint"
shader.Source = "vec4 Pass(PassInput i) { return vec4(1.0, 1.0, 0.0, i.UV.x < 0.33 ? 1.0 : 0.0); }"
shader.Parent = workspace
local pass = Instance.new("RenderPass")
pass.Shader = "SeenPaint"
pass.Stage = Enum.PassStage.Transparent
pass.Parent = game:GetService("Lighting")
)";
	const fs::path scripts = core::Paths::Assets() / "examples/scripts";
	WriteFile(scripts / "Seen.luau", EMPTY.data(), EMPTY.size());
	WriteFile(scripts / "client/DemoCameras/Seen.client.luau", WALL.data(), WALL.size());

	studio::Options options;
	options.Headless = true;
	options.MaximumFrames = FRAMES;
	options.Demo = "Seen.luau";
	options.StartIn = studio::RunMode::Play;
	options.CaptureWorld = "Seen (client 1)";
	options.Capture = program.Root / "seen.bmp";
	studio::Editor editor;
	REQUIRE(editor.Initialise(options));
	CHECK(editor.Run() == 0);
	editor.Shutdown();

	std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> image(
		SDL_LoadBMP(options.Capture.string().c_str()), SDL_DestroySurface
	);
	REQUIRE(image);
	const Colours left = CountThird(image.get(), 0);
	const Colours middle = CountThird(image.get(), 1);
	CAPTURE(image->w, image->h, left.Yellow, middle.Cyan);
	const size_t enough = static_cast<size_t>(image->w) * static_cast<size_t>(image->h) / 9;
	CHECK(middle.Cyan > enough);
	CHECK(left.Yellow > enough);
}
