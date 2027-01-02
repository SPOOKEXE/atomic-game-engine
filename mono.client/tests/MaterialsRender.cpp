// The Hall of Materials drawn on a device. Its galaxy triangle wears a
// script-authored image graph and its rune tablet a graph that uses every node
// kind, fed by a script EditableImage and EditableMesh. Both must draw while a
// content source exists but never answers, since a script graph needs no
// catalogue, and both must move through their bound inputs.
//
// Each exhibit is found by name in the scene and projected through the demo
// camera, so the checks follow the exhibit rather than a fixed screen region.

#include <engine/core/Flags.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <SDL3/SDL.h>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <client/Client.hpp>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

TEST_SUITE_ID("client.materials.render")
TEST_DEPENDS("client.scene.tick")
TEST_DEPENDS("engine.examples.materials")

namespace {

	using namespace engine;
	using Surface = std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)>;

	constexpr int WIDTH = 640;
	constexpr int HEIGHT = 360;
	constexpr int FRAMES = 150;

	Surface Load(const std::filesystem::path &path) {
		return Surface(SDL_LoadBMP(path.string().c_str()), SDL_DestroySurface);
	}

	// A pixel rectangle, half open on its far edges.
	struct Region {
		int Left = 0;
		int Top = 0;
		int Right = 0;
		int Bottom = 0;
	};

	// Where each named exhibit lands on screen, from the scene's own demo
	// camera and the exhibit's box, as the scene first authors them.
	struct Exhibits {
		ecs::Store World{"materials.render.layout"};
		ecs::Scheduler Systems;
		std::string Error;
		bool Loaded = false;

		Exhibits() {
			const std::filesystem::path previous = core::Paths::Assets();
			core::Paths::SetAssetsOverride(core::Paths::Base().parent_path() / "assets");
			script::RuntimeLimits limits;
			limits.Role = script::HostRole::OfBoth();
			Loaded = examples::LoadScene(
				World, Systems, examples::ExamplePath("Materials.luau"), Error, nullptr, &limits
			);
			core::Paths::SetAssetsOverride(previous);
			// Each relief orb's `SetGeometry` waits a tick for the editable mesh
			// barrier, and the exhibits after them are authored once it passes.
			for (int tick = 0; Loaded && tick < 4; ++tick)
				Systems.Tick(World, 1.0f / 60.0f);
		}

		// The screen rectangle bounding a workspace child's box.
		Region Find(std::string_view name) const {
			const auto *active = World.Resource<scene::ActiveCamera>();
			REQUIRE(active != nullptr);
			const auto *eye = World.Get<scene::Transform>(active->Entity);
			const auto *lens = World.Get<scene::Camera>(active->Entity);
			const ecs::Entity part = World.FindFirstChild(scene::WorkspaceOf(World), name);
			REQUIRE(part != ecs::NULL_ENTITY);
			const auto *pose = World.Get<scene::Transform>(part);
			const auto *box = World.Get<scene::Bounds>(part);
			REQUIRE(eye != nullptr);
			REQUIRE(lens != nullptr);
			REQUIRE(pose != nullptr);
			REQUIRE(box != nullptr);
			const float tangent = std::tan(lens->FieldOfViewRadians / 2);
			const float aspect = static_cast<float>(WIDTH) / static_cast<float>(HEIGHT);
			Region region{WIDTH, HEIGHT, 0, 0};
			for (int corner = 0; corner < 8; ++corner) {
				const core::Vector3 offset{
					(corner & 1 ? 1.0f : -1.0f) * box->HalfExtent.X,
					(corner & 2 ? 1.0f : -1.0f) * box->HalfExtent.Y,
					(corner & 4 ? 1.0f : -1.0f) * box->HalfExtent.Z,
				};
				const auto local = eye->Frame.PointToObjectSpace(pose->Frame.PointToWorldSpace(offset));
				REQUIRE(local.Z < 0.0f);
				const float x = (local.X / (-local.Z * tangent * aspect) * 0.5f + 0.5f) * WIDTH;
				const float y = (0.5f - local.Y / (-local.Z * tangent) * 0.5f) * HEIGHT;
				region.Left = std::min(region.Left, static_cast<int>(std::floor(x)));
				region.Right = std::max(region.Right, static_cast<int>(std::ceil(x)));
				region.Top = std::min(region.Top, static_cast<int>(std::floor(y)));
				region.Bottom = std::max(region.Bottom, static_cast<int>(std::ceil(y)));
			}
			region.Left = std::clamp(region.Left, 0, WIDTH);
			region.Right = std::clamp(region.Right, 0, WIDTH);
			region.Top = std::clamp(region.Top, 0, HEIGHT);
			region.Bottom = std::clamp(region.Bottom, 0, HEIGHT);
			return region;
		}
	};

	// Pixels in a region whose colour passes a test.
	size_t Count(SDL_Surface *image, const Region &region, const std::function<bool(int, int, int)> &passes) {
		size_t count = 0;
		for (int y = region.Top; y < region.Bottom; ++y)
			for (int x = region.Left; x < region.Right; ++x) {
				Uint8 red = 0, green = 0, blue = 0, alpha = 0;
				if (!SDL_ReadSurfacePixel(image, x, y, &red, &green, &blue, &alpha)) continue;
				count += passes(red, green, blue);
			}
		return count;
	}

	// Pixels in a region whose red or blue differs between two frames.
	size_t Changed(SDL_Surface *first, SDL_Surface *second, const Region &region) {
		size_t count = 0;
		for (int y = region.Top; y < region.Bottom; ++y)
			for (int x = region.Left; x < region.Right; ++x) {
				Uint8 a[4]{}, b[4]{};
				SDL_ReadSurfacePixel(first, x, y, &a[0], &a[1], &a[2], &a[3]);
				SDL_ReadSurfacePixel(second, x, y, &b[0], &b[1], &b[2], &b[3]);
				count += std::abs(int(a[0]) - int(b[0])) > 12 || std::abs(int(a[2]) - int(b[2])) > 12;
			}
		return count;
	}
}

TEST_CASE(
	"the materials hall draws and moves its script graphs while the content source never answers",
	"[client][gpu][imagegraph][materials][.]"
) {
	// The hall alone: with the rooms behind its doorways a film moves the camera.
	REQUIRE((core::Flags::Has("demo.attributes") || examples::DeclareFlags()));
	REQUIRE(
		core::Flags::Set("demo.attributes", "Stage=false", core::FlagSource::CommandLine) ==
		core::FlagStatus::Applied
	);
	struct Undo {
		~Undo() {
			core::Flags::Set("demo.attributes", "", core::FlagSource::CommandLine);
		}
	} undo;
	const Exhibits exhibits;
	INFO(exhibits.Error);
	REQUIRE(exhibits.Loaded);
	const Region galaxy = exhibits.Find("GalaxyTriangle");
	const Region tablet = exhibits.Find("RuneTablet");

	const std::filesystem::path root = core::Paths::Base() / "materials-render";
	std::filesystem::remove_all(root);
	std::filesystem::create_directories(root / "frames");
	std::filesystem::create_directories(root / "empty-store");

	client::Options options;
	options.Headless = true;
	options.Width = WIDTH;
	options.Height = HEIGHT;
	options.MaximumFrames = FRAMES;
	options.MaximumFrameRate = 60;
	options.Uncapped = true;
	options.ScriptPath =
		(core::Paths::Base().parent_path() / "assets/examples/Materials/Materials.luau").string();
	options.CaptureSequence = root / "frames";
	// An empty directory store has no catalogue, so it is never ready.
	options.ContentSources = {"dir:" + (root / "empty-store").string()};
	// Any well-formed key: nothing is ever signed by it, since nothing arrives.
	options.ContentPublisherKey = std::string(64, 'a');
	client::Client client;
	REQUIRE(client.Initialise(options));
	CHECK(client.Run() == 0);

	const Surface early = Load(root / "frames" / (std::to_string(FRAMES / 2) + ".bmp"));
	const Surface late = Load(root / "frames" / (std::to_string(FRAMES - 1) + ".bmp"));
	REQUIRE(early);
	REQUIRE(late);

	// Nebula: clearly more blue than red and not dark.
	const size_t nebula =
		Count(late.get(), galaxy, [](int red, int, int blue) { return blue > 70 && blue > red + 25; });
	CAPTURE(nebula);
	CHECK(nebula > 1500);
	const size_t galaxyChanged = Changed(early.get(), late.get(), galaxy);
	CAPTURE(galaxyChanged);
	CHECK(galaxyChanged > 500);

	// The rune's fire glow: strong red, much less blue.
	const size_t glow =
		Count(late.get(), tablet, [](int red, int, int blue) { return red > 170 && red > blue + 60; });
	CAPTURE(glow);
	CHECK(glow > 300);
	const size_t tabletChanged = Changed(early.get(), late.get(), tablet);
	CAPTURE(tabletChanged);
	CHECK(tabletChanged > 150);
}
