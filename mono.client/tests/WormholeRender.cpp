// `WormholeLab.luau` through the whole client, checked against the CPU library.
//
// Room A is red and room B is blue, and both are closed, so a lensed pixel's
// hue says which side its ray left on. Each shot renders mouth A in one shape
// from one view (outside, rim, inside); every lensed pixel's ray is rebuilt
// from the captured camera and marched by `engine::wormhole`, and the side it
// predicts has to match the hue. The last shot puts a green pillar between the
// eye and the mouth, which has to stay in front of the lens.

#include "FrameObservation.hpp"
#include "ImageChecks.hpp"

#include <engine/core/Paths.hpp>
#include <engine/testing/JoiningThread.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/wormhole/LensTable.hpp>
#include <engine/wormhole/March.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <client/Client.hpp>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

TEST_SUITE_ID("client.wormhole.render")
TEST_DEPENDS("client.scene.tick")
TEST_DEPENDS("client.imagechecks")
TEST_DEPENDS("engine.wormhole.lenstable")

namespace {

	using namespace engine;

	constexpr int WIDTH = 192;
	constexpr int HEIGHT = 144;
	constexpr int FRAMES = 12;
	constexpr int FRAME_RATE = 60;
	const core::Vector3 MOUTH{0.0f, 8.0f, 0.0f};
	// The scene's throat, from WormholeLab.luau.
	constexpr double DEPTH = 0.6;
	constexpr double SOFTNESS = 0.3;

	struct ShapeCase {
		const char *Name;
		wormhole::ShapeKind Kind;
		core::Vector3 Size;
	};

	// The same shapes and sizes as the demo's camera script.
	constexpr std::array SHAPES{
		ShapeCase{"Sphere", wormhole::ShapeKind::Sphere, {2.0f, 2.0f, 2.0f}},
		ShapeCase{"Disc", wormhole::ShapeKind::Disc, {2.0f, 2.0f, 0.1f}},
		ShapeCase{"Box", wormhole::ShapeKind::Box, {2.0f, 1.6f, 0.1f}},
		ShapeCase{"Prism", wormhole::ShapeKind::Prism, {2.4f, 2.0f, 0.1f}},
		ShapeCase{"Torus", wormhole::ShapeKind::Torus, {2.0f, 0.7f, 2.0f}},
		ShapeCase{"Cylinder", wormhole::ShapeKind::Cylinder, {1.6f, 2.0f, 1.2f}},
	};
	constexpr std::array VIEWS{"outside", "rim", "inside"};

	struct Shot {
		size_t Shape = 0;
		size_t View = 0;
		bool Occluder = false;
	};

	std::vector<Shot> Shots() {
		std::vector<Shot> shots;
		for (size_t shape = 0; shape < SHAPES.size(); ++shape)
			for (size_t view = 0; view < VIEWS.size(); ++view)
				shots.push_back({shape, view, false});
		shots.push_back({0, 0, true});
		return shots;
	}

	// The green pillar of the occlusion shot, between the outside eye and the mouth.
	const core::Vector3 PILLAR_CENTRE = MOUTH + core::Vector3{1.0f, 0.0f, 10.0f};
	const core::Vector3 PILLAR_HALF{0.6f, 3.0f, 0.6f};

	std::string ReadText(const std::filesystem::path &path) {
		std::ifstream input(path);
		REQUIRE(input);
		return {std::istreambuf_iterator<char>(input), {}};
	}

	std::string Vector(const core::Vector3 &value) {
		std::ostringstream text;
		text << "Vector3.new(" << value.X << ", " << value.Y << ", " << value.Z << ")";
		return text.str();
	}

	std::string ShotTable(const std::vector<Shot> &shots) {
		std::ostringstream script;
		script << "local SHOTS = {\n";
		for (const Shot &shot : shots)
			script << "\t{" << shot.Shape + 1 << ", " << shot.View + 1 << ", "
				   << (shot.Occluder ? "true" : "false") << "},\n";
		script << "}\n";
		return script.str();
	}

	// One shot every FRAMES heartbeats, counted the same way on both sides.
	std::string ShotClock() {
		std::ostringstream script;
		script << "local frame = 0\n"
			   << "local function onShot(apply)\n"
			   << "\tapply(SHOTS[1])\n"
			   << "\tgame:GetService(\"RunService\").Heartbeat:Connect(function(deltaTime: number)\n"
			   << "\t\tif deltaTime <= 0 then return end\n"
			   << "\t\tframe += 1\n"
			   << "\t\tlocal index = frame // " << FRAMES << " + 1\n"
			   << "\t\tif index <= #SHOTS then apply(SHOTS[index]) end\n"
			   << "\tend)\n"
			   << "end\n";
		return script.str();
	}

	// Appended to the scene: the server owns the mouth, so it sets the shape
	// and places the pillar.
	std::string SceneDriver(const std::vector<Shot> &shots) {
		std::ostringstream script;
		script << "\nworkspace:SetAttribute(\"WormholeLabHold\", true)\n"
			   << ShotTable(shots) << ShotClock() << "local SHOT_SHAPES = {\n";
		for (const ShapeCase &shape : SHAPES)
			script << "\t{Enum.WormholeShape." << shape.Name << ", " << Vector(shape.Size) << "},\n";
		script << "}\n"
			   << "local pillar = nil\n"
			   << "onShot(function(shot)\n"
			   << "\tmouthA.Shape = SHOT_SHAPES[shot[1]][1]\n"
			   << "\tmouthA.Size = SHOT_SHAPES[shot[1]][2]\n"
			   << "\tif shot[3] and pillar == nil then\n"
			   << "\t\tpillar = Instance.new(\"Part\")\n"
			   << "\t\tpillar.Anchored = true\n"
			   << "\t\tpillar.Size = " << Vector(PILLAR_HALF * 2.0f) << "\n"
			   << "\t\tpillar.CFrame = CFrame.new(" << Vector(PILLAR_CENTRE) << ")\n"
			   << "\t\tpillar.Color = Color3.new(0.1, 0.9, 0.15)\n"
			   << "\t\tpillar.Parent = workspace\n"
			   << "\tend\n"
			   << "end)\n";
		return script.str();
	}

	// The camera script: the shot's view of mouth A.
	std::string CameraDriver(const std::vector<Shot> &shots) {
		std::ostringstream script;
		script << "local mouth = workspace:WaitForChild(\"MouthA\")\n"
			   << "local centre = mouth.CFrame.Position\n"
			   << "local VIEWS = {\n"
			   << "\tCFrame.lookAt(centre + Vector3.new(3, 1.5, 16), centre),\n"
			   << "\tCFrame.lookAt(centre + Vector3.new(6, 0.5, 14), centre + Vector3.new(2.6, 0, 0)),\n"
			   << "\tCFrame.lookAt(centre + Vector3.new(0.5, 0.6, 4.5), centre),\n"
			   << "}\n"
			   << "local view = Instance.new(\"Camera\")\n"
			   << "view.FieldOfView = 60\n"
			   << "view.Parent = workspace\n"
			   << "workspace.CurrentCamera = view\n"
			   << "view.CameraType = Enum.CameraType.Scriptable\n"
			   << ShotTable(shots) << ShotClock()
			   << "onShot(function(shot) view.CFrame = VIEWS[shot[2]] end)\n"
			   // The capture shows the screen interface, and the chat bar would cover the mouth.
			   << R"(
task.spawn(function()
    local gui = game:GetService("Players").LocalPlayer:WaitForChild("PlayerGui", 5)
    gui:WaitForChild("Chat", 5).Enabled = false
end)
)";
		return script.str();
	}

	enum class Hue { Unclassified, RoomA, RoomB, Black, Pillar };

	Hue HueOf(uint8_t red, uint8_t green, uint8_t blue) {
		const int r = red, g = green, b = blue;
		if (r < 24 && g < 24 && b < 24) return Hue::Black;
		if (r > g + 40 && r > b + 40) return Hue::RoomA;
		if (b > r + 40 && b > g + 40) return Hue::RoomB;
		if (g > r + 40 && g > b + 40) return Hue::Pillar;
		return Hue::Unclassified;
	}

	struct PixelRay {
		glm::dvec3 Origin;
		glm::dvec3 Direction;
	};

	PixelRay RayAt(const render::SceneCaptureResult &image, uint32_t x, uint32_t y) {
		const glm::mat4 inverse = glm::inverse(image.Projection * image.CameraFrame.Inverse().ToMatrix());
		const glm::vec2 uv{(float(x) + 0.5f) / float(image.Width), (float(y) + 0.5f) / float(image.Height)};
		const glm::vec4 point = inverse * glm::vec4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, 0.5f, 1.0f);
		const glm::dvec3 origin{
			image.CameraFrame.Position.X, image.CameraFrame.Position.Y, image.CameraFrame.Position.Z
		};
		return {origin, glm::normalize(glm::dvec3(point) / double(point.w) - origin)};
	}

	bool HitsSphere(const PixelRay &ray, glm::dvec3 centre, double radius) {
		const glm::dvec3 offset = ray.Origin - centre;
		const double along = glm::dot(offset, ray.Direction);
		const double discriminant = along * along - glm::dot(offset, offset) + radius * radius;
		return discriminant >= 0.0 && -along + std::sqrt(discriminant) >= 0.0;
	}

	struct Agreement {
		size_t Lensed = 0;
		size_t Classified = 0;
		size_t Agreeing = 0;
		size_t SideB = 0;
	};

	wormhole::WormholeShape ShapeOf(const ShapeCase &shapeCase) {
		return {
			.Kind = shapeCase.Kind,
			.Size = {shapeCase.Size.X, shapeCase.Size.Y, shapeCase.Size.Z},
			.Depth = DEPTH,
			.Softness = SOFTNESS,
		};
	}

	// The library is pure, so its marches are split over this many threads.
	constexpr uint32_t MARCH_THREADS = 4;

	// Every lensed pixel's hue against the library's side for its ray.
	//
	// @param sphereTable The baked lens of a sphere, read in place of marching.
	Agreement CompareSides(
		const render::SceneCaptureResult &image,
		const ShapeCase &shapeCase,
		const wormhole::LensTable &sphereTable
	) {
		const wormhole::WormholeShape shape = ShapeOf(shapeCase);
		const double lens = wormhole::DefaultLensRadius(shape);
		const wormhole::LensTable *table = shape.Kind == wormhole::ShapeKind::Sphere ? &sphereTable : nullptr;
		const glm::dvec3 centre{MOUTH.X, MOUTH.Y, MOUTH.Z};
		const auto compareRow = [&](uint32_t y, Agreement &agreement) {
			for (uint32_t x = 0; x < image.Width; ++x) {
				const PixelRay ray = RayAt(image, x, y);
				if (!HitsSphere(ray, centre, lens)) continue;
				++agreement.Lensed;
				const size_t offset = y * image.RowStride + size_t(x) * 4;
				const Hue hue =
					HueOf(image.Pixels[offset], image.Pixels[offset + 1], image.Pixels[offset + 2]);
				if (hue != Hue::RoomA && hue != Hue::RoomB && hue != Hue::Black) continue;
				const glm::dvec3 local = ray.Origin - centre;
				const wormhole::WormholeRay wormholeRay{
					wormhole::MouthSide::A,
					{local.x, local.y, local.z},
					{ray.Direction.x, ray.Direction.y, ray.Direction.z}
				};
				const wormhole::MarchExit exit =
					table ? wormhole::LookupLens(*table, wormholeRay)
						  : wormhole::March(shape, lens, wormholeRay, wormhole::RenderSettings(shape));
				const Hue expected =
					exit.Lost ? Hue::Black : (exit.Side == wormhole::MouthSide::A ? Hue::RoomA : Hue::RoomB);
				++agreement.Classified;
				agreement.Agreeing += hue == expected;
				agreement.SideB += hue == Hue::RoomB;
			}
		};
		std::array<Agreement, MARCH_THREADS> parts;
		{
			std::vector<engine::testing::JoiningThread> workers;
			for (uint32_t worker = 0; worker < MARCH_THREADS; ++worker)
				workers.emplace_back([&, worker] {
					Agreement part;
					for (uint32_t y = worker; y < image.Height; y += MARCH_THREADS)
						compareRow(y, part);
					parts[worker] = part;
				});
		}
		Agreement agreement;
		for (const Agreement &part : parts) {
			agreement.Lensed += part.Lensed;
			agreement.Classified += part.Classified;
			agreement.Agreeing += part.Agreeing;
			agreement.SideB += part.SideB;
		}
		return agreement;
	}

	// The pillar's projected rectangle, two pixels in from its edges.
	client::tests::ImageRegion PillarRegion(const render::SceneCaptureResult &image) {
		const glm::mat4 clip = image.Projection * image.CameraFrame.Inverse().ToMatrix();
		glm::vec2 least(1e9f), most(-1e9f);
		for (int corner = 0; corner < 8; ++corner) {
			const glm::vec4 point =
				clip * glm::vec4(
						   PILLAR_CENTRE.X + ((corner & 1) ? PILLAR_HALF.X : -PILLAR_HALF.X),
						   PILLAR_CENTRE.Y + ((corner & 2) ? PILLAR_HALF.Y : -PILLAR_HALF.Y),
						   PILLAR_CENTRE.Z + ((corner & 4) ? PILLAR_HALF.Z : -PILLAR_HALF.Z),
						   1.0f
					   );
			const glm::vec2 pixel{
				(point.x / point.w * 0.5f + 0.5f) * float(image.Width),
				(0.5f - point.y / point.w * 0.5f) * float(image.Height)
			};
			least = glm::min(least, pixel);
			most = glm::max(most, pixel);
		}
		// A box's silhouette is inside its corners' rectangle; the front face is
		// what fills it, so a narrow inset keeps every sample on the pillar.
		const float insetX = (most.x - least.x) * 0.3f;
		const float insetY = (most.y - least.y) * 0.1f;
		return {
			uint32_t(std::max(least.x + insetX, 0.0f)),
			uint32_t(std::max(least.y + insetY, 0.0f)),
			uint32_t(std::max(most.x - insetX, 0.0f)),
			uint32_t(std::max(most.y - insetY, 0.0f))
		};
	}
}

TEST_CASE(
	"wormhole mouths of every shape show the side the CPU library predicts", "[client][gpu][wormhole][.]"
) {
	const auto root = core::Paths::Base() / "wormhole-render";
	std::filesystem::remove_all(root);
	std::filesystem::create_directories(root / "client/DemoCameras");
	const auto scripts = core::Paths::Base().parent_path() / "assets/examples/scripts";
	const auto scene = root / "WormholeShots.luau";
	{
		std::ofstream output(scene);
		output << ReadText(scripts / "WormholeLab.luau") << SceneDriver(Shots());
		REQUIRE(output);
	}
	const std::vector<Shot> shots = Shots();
	{
		std::ofstream output(root / "client/DemoCameras/WormholeShots.client.luau");
		output << CameraDriver(shots);
		REQUIRE(output);
	}

	std::vector<std::shared_ptr<const client::FrameObservation>> frames;
	client::Client client;
	client::FrameObservationOptions captureOptions;
	captureOptions.MaxOwnedBytes = 64u * 1024u * 1024u;
	captureOptions.MaxPendingFrames = shots.size();
	// Two frames before each shot ends, clear of the frame its pose lands on.
	for (size_t index = 0; index < shots.size(); ++index)
		captureOptions.CaptureFrames.push_back((index + 1) * FRAMES - 2);
	auto subscription = client::SubscribeClientFrames(client, captureOptions, [&](auto frame) {
		frames.push_back(std::move(frame));
	});
	REQUIRE(subscription);
	client::Options options;
	options.Headless = true;
	options.Width = WIDTH;
	options.Height = HEIGHT;
	options.MaximumFrames = int(FRAMES * shots.size());
	// Each frame steps the world one interval, drawn as fast as they come.
	options.MaximumFrameRate = 0;
	options.CaptureFrameSchedule = {1.0f / float(FRAME_RATE)};
	options.ScriptPath = scene.string();
	REQUIRE(client.Initialise(options));
	REQUIRE(client.Run() == 0);
	client.Shutdown();
	REQUIRE(subscription.Failure().empty());
	REQUIRE(frames.size() == shots.size());

	const wormhole::WormholeShape sphere = ShapeOf(SHAPES[0]);
	const auto sphereTable = wormhole::BakeLensTable(sphere, wormhole::DefaultLensRadius(sphere), 256, 256);
	REQUIRE(sphereTable);
	for (size_t index = 0; index < shots.size(); ++index) {
		const Shot &shot = shots[index];
		const auto &image = frames[index]->Image;
		REQUIRE(client::tests::CanonicalImage(image));
		const std::string name = std::string(SHAPES[shot.Shape].Name) + " " + VIEWS[shot.View] +
								 (shot.Occluder ? " occluded" : "");
		INFO(name);
		if (shot.Occluder) {
			const auto region = PillarRegion(image);
			const auto green = client::tests::CountPixels(image, region, [](uint8_t r, uint8_t g, uint8_t b) {
				return HueOf(r, g, b) == Hue::Pillar;
			});
			size_t overLens = 0;
			const auto lens = wormhole::DefaultLensRadius(
				{.Kind = wormhole::ShapeKind::Sphere,
				 .Size = {2.0, 2.0, 2.0},
				 .Depth = DEPTH,
				 .Softness = SOFTNESS}
			);
			for (uint32_t y = green.Region.Top; y < green.Region.Bottom; ++y)
				for (uint32_t x = green.Region.Left; x < green.Region.Right; ++x)
					overLens += HitsSphere(RayAt(image, x, y), {MOUTH.X, MOUTH.Y, MOUTH.Z}, lens);
			std::cout << "wormhole occlusion: samples=" << green.Samples << " green=" << green.Matching
					  << " over-lens=" << overLens << '\n';
			CHECK(overLens > 20);
			CHECK(green.Samples > 20);
			CHECK(green.Matching * 100 >= green.Samples * 95);
			continue;
		}
		const Agreement agreement = CompareSides(image, SHAPES[shot.Shape], *sphereTable);
		std::cout << "wormhole golden " << name << ": lensed=" << agreement.Lensed
				  << " classified=" << agreement.Classified << " agreeing=" << agreement.Agreeing
				  << " side-b=" << agreement.SideB << '\n';
		CHECK(agreement.Lensed > 200);
		CHECK(agreement.Classified * 10 >= agreement.Lensed * 3);
		CHECK(agreement.Agreeing * 100 >= agreement.Classified * 97);
		if (shot.View == 0) CHECK(agreement.SideB * 100 >= agreement.Classified);
	}
}
