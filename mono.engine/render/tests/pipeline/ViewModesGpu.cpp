// Real-device proof that a world looks right through every projection and every frame
// the engine ships. Each picture is checked against rays cast at the same boxes on the
// processor, so where a thing is drawn, what hides it, what a mirror shows of it and
// what a click on it would hit are one answer.

#include "../RenderFixture.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/graph/FrameLayers.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/interface/AdornmentGeometry.hpp>
#include <engine/render/pipeline/PipelineReaders.hpp>
#include <engine/render/resources/ShaderAssembly.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.viewmodesgpu")
TEST_DEPENDS("engine.graph.builtinframes")
TEST_DEPENDS("engine.scene.activecamera")

namespace {
	using namespace engine;
	using namespace engine::render::test;
	using core::Name;
	using core::Vector3;
	using scene::CameraProjection;

	constexpr uint32_t WIDTH = 240, HEIGHT = 135;
	constexpr float ASPECT = float(WIDTH) / float(HEIGHT);

	struct Box {
		Vector3 Centre, Half;
		core::Color3 Tint;
	};
	// Three blocks at different depths and heights over a floor that ends in the picture.
	const std::array<Box, 4> BOXES{{
		{{0, -0.5f, 0}, {14, 0.5f, 14}, {1, 1, 1}},
		{{-3, 1, 3}, {0.8f, 1, 0.8f}, {1, 0.04f, 0.04f}},
		{{3, 1, -5}, {0.8f, 1, 0.8f}, {0.04f, 1, 0.04f}},
		{{0.5f, 2.2f, -1}, {0.6f, 0.6f, 0.6f}, {0.04f, 0.04f, 1}},
	}};
	const Box MIRROR{{0, 2.5f, -8.05f}, {5, 2.5f, 0.04f}, {1, 1, 1}};
	constexpr int NOTHING = -1, SILVER = 4;

	// How far along the ray a box is met, or infinity.
	float Meets(const core::Ray &ray, const Box &box) {
		float enter = 1e-3f, leave = std::numeric_limits<float>::max();
		const std::array origin{ray.Origin.X, ray.Origin.Y, ray.Origin.Z};
		const std::array along{ray.Direction.X, ray.Direction.Y, ray.Direction.Z};
		const std::array centre{box.Centre.X, box.Centre.Y, box.Centre.Z};
		const std::array half{box.Half.X, box.Half.Y, box.Half.Z};
		for (size_t axis = 0; axis < 3; ++axis) {
			if (std::abs(along[axis]) < 1e-7f) {
				if (std::abs(origin[axis] - centre[axis]) > half[axis])
					return std::numeric_limits<float>::infinity();
				continue;
			}
			float near = (centre[axis] - half[axis] - origin[axis]) / along[axis];
			float far = (centre[axis] + half[axis] - origin[axis]) / along[axis];
			if (near > far) std::swap(near, far);
			enter = std::max(enter, near);
			leave = std::min(leave, far);
		}
		return enter <= leave ? enter : std::numeric_limits<float>::infinity();
	}

	struct Seen {
		int Box = NOTHING;
		Vector3 At;
	};

	Seen Cast(core::Ray ray, bool mirror) {
		float nearest = std::numeric_limits<float>::infinity();
		Seen seen;
		for (size_t index = 0; index < BOXES.size(); ++index)
			if (const float distance = Meets(ray, BOXES[index]); distance < nearest) {
				nearest = distance;
				seen = {int(index), ray.Origin + ray.Direction * distance};
			}
		if (mirror && ray.Direction.Z < 0.0f)
			if (const float distance = Meets(ray, MIRROR); distance < nearest) {
				const Vector3 at = ray.Origin + ray.Direction * distance;
				return Cast({at, {ray.Direction.X, ray.Direction.Y, -ray.Direction.Z}}, false);
			}
		return seen;
	}

	std::array<int, 3> Texel(const CapturedImage &image, uint32_t x, uint32_t y) {
		const size_t at = y * image.RowStrideBytes + x * 4;
		return {int(image.Bytes[at + 2]), int(image.Bytes[at + 1]), int(image.Bytes[at])};
	}

	// The coloured block a texel shows, or the floor or sky as nothing.
	int Shown(const std::array<int, 3> &rgb) {
		for (int channel = 0; channel < 3; ++channel) {
			const int own = rgb[channel];
			const int other = std::max(rgb[(channel + 1) % 3], rgb[(channel + 2) % 3]);
			if (own > 25 && own * 10 > other * 17) return channel + 1;
		}
		return NOTHING;
	}

	// The same for the pale picture of a block that a floor gives back.
	int Hinted(const std::array<int, 3> &rgb) {
		for (int channel = 0; channel < 3; ++channel)
			if (rgb[channel] > std::max(rgb[(channel + 1) % 3], rgb[(channel + 2) % 3]) + 18)
				return channel + 1;
		return NOTHING;
	}

	size_t Apart(const CapturedImage &left, const CapturedImage &right, int by) {
		size_t count = 0;
		for (uint32_t y = 0; y < left.Height; ++y)
			for (uint32_t x = 0; x < left.Width; ++x) {
				const auto a = Texel(left, x, y), b = Texel(right, x, y);
				count += std::max({std::abs(a[0] - b[0]), std::abs(a[1] - b[1]), std::abs(a[2] - b[2])}) > by;
			}
		return count;
	}

	// Writes `name`.ppm into the folder `ATOMIC_STAGE_SHOTS` names, for somebody to look
	// at. Does nothing without it.
	void Save(const CapturedImage &image, std::string name) {
		const char *const folder = std::getenv("ATOMIC_STAGE_SHOTS");
		if (folder == nullptr) return;
		std::ranges::replace(name, ' ', '-');
		std::ofstream out(std::string(folder) + "/" + name + ".ppm", std::ios::binary);
		out << "P6\n" << image.Width << " " << image.Height << "\n255\n";
		for (uint32_t y = 0; y < image.Height; ++y)
			for (uint32_t x = 0; x < image.Width; ++x)
				for (const int channel : Texel(image, x, y))
					out.put(char(channel));
	}

	struct World {
		std::vector<scene::DrawInstance> Rows;
		std::vector<render::SurfaceView> Surfaces;
		render::SceneTarget Target{WIDTH, HEIGHT};
		render::View View;

		World() {
			for (const Box &box : BOXES)
				Put(box);
			View.World = 9400;
			View.WorldName = Name("view-modes");
			View.Target = &Target;
			View.OverrideLighting = true;
			View.Lighting.Direction = Vector3{0.5f, -1.0f, -0.35f}.Unit();
			View.Lighting.Ambient = {0.25f, 0.25f, 0.25f};
			scene::Environment &environment = View.Lighting.EnvironmentState;
			environment.Skybox = scene::SkyboxSource::Compute;
			environment.SkyCompute.Zenith = {0.4f, 0.5f, 0.6f};
			environment.SkyCompute.Horizon = {0.5f, 0.55f, 0.6f};
			environment.SkyCompute.Ground = {0.4f, 0.45f, 0.5f};
			environment.SkyCompute.SunSize = 0.0f;
			environment.SkyCompute.Enabled = true;
			View.CameraFrame = core::CFrame::LookAt({2, 7, 14}, {0, 1, -1});
			View.Camera.OrthographicSize = 13.0f;
			View.Camera.ObliqueAngleRadians = 0.7f;
			View.Camera.ObliqueDepth = 0.4f;
			View.Camera.ObliqueDistance = 15.0f;
		}

		scene::DrawInstance &Put(const Box &box) {
			scene::DrawInstance row;
			row.Source = static_cast<uint32_t>(Rows.size() + 1);
			row.Mesh = Name(assets::BuiltinName(assets::BuiltinMesh::Cube));
			row.Frame.Position = box.Centre;
			row.HalfExtent = box.Half;
			row.Tint = box.Tint;
			Rows.push_back(row);
			return Rows.back();
		}

		// The mirror as the scene plans one: watched from the viewer, with the planes of
		// the lens that much farther away.
		void Reflect() {
			const scene::Viewer viewer = scene::ViewerOf(View.CameraFrame, View.Camera);
			core::CFrame from = View.CameraFrame;
			from.Position = viewer.Position;
			scene::SurfacePane pane;
			pane.Centre = MIRROR.Centre + Vector3{0, 0, MIRROR.Half.Z};
			pane.Normal = {0, 0, 1};
			pane.First = {MIRROR.Half.X, 0, 0};
			pane.Second = {0, MIRROR.Half.Y, 0};
			pane.NearPlane = View.Camera.NearPlane + viewer.Back;
			pane.FarPlane = View.Camera.FarPlane + viewer.Back;
			const auto eye = scene::ReflectCamera(pane, from, {});
			REQUIRE(eye.Renders);
			render::SurfaceView surface;
			surface.Index = 0;
			surface.Frame = eye.Frame;
			surface.Projection = scene::SurfaceProjection(eye.Lens, eye.Frame);
			surface.PaneCentre = pane.Centre;
			surface.PaneNormal = pane.Normal;
			surface.PaneFirst = pane.First;
			surface.PaneSecond = pane.Second;
			surface.Width = surface.Height = 512;
			Surfaces = {surface};
			scene::DrawInstance &row = Put(MIRROR);
			row.Surface = surface.Index;
			row.CastShadow = false;
		}
	};

	CapturedImage Draw(render::Renderer &renderer, World &world, Name frame, int frames = 5) {
		world.View.Pipeline = frame;
		world.View.Instances = world.Rows;
		world.View.Surfaces = world.Surfaces;
		render::OverlayImage overlay;
		for (int index = 0; index < frames; ++index) {
			world.View.Damage.Scene = true;
			renderer.Render(std::span(&world.View, 1), overlay, nullptr, false);
		}
		return CaptureResource(
			renderer, Name("scene-image"), world.View.Slot, WIDTH, HEIGHT, ImageFormat::Bgra8Unorm
		);
	}

	// The name of a material whose surface gives back its surroundings like polished metal.
	Name AddPolished(render::Renderer &renderer) {
		const Name polished("view-modes.polished");
		const auto assembled = render::AssembleShader(
			polished.Text(),
			"void Surface(SurfaceInput i, inout SurfaceOutput o) {"
			" o.Albedo = vec3(.9); o.Roughness = .05; o.Metalness = 1.0; }\n",
			{}
		);
		REQUIRE(assembled.Error.empty());
		render::ShaderCompiler compiler;
		const auto forward =
			compiler.Compile(assembled.Forward, render::ShaderStage::Fragment, polished.Text());
		const auto gbuffer =
			compiler.Compile(assembled.GBuffer, render::ShaderStage::Fragment, polished.Text());
		REQUIRE_FALSE(forward.Failed);
		REQUIRE_FALSE(gbuffer.Failed);
		REQUIRE(renderer.AddMaterialShader(polished, forward.SpirV, {}, gbuffer.SpirV, {}));
		return polished;
	}
}

TEST_CASE("every projection draws what its rays meet, in every frame", "[render][gpu][view-modes][.]") {
	FixtureDevice fixture;
	fixture.Initialise();
	render::Renderer &renderer = fixture.Render;
	graph::RegisterRenderNodeKinds();
	// The frames that draw a part of the size draw the whole of it here, since a ray a
	// pixel is what is counted. They gather light and edges over frames.
	const auto upscales = [](Name frame) {
		return graph::Write(*graph::BuiltinFrame(frame)).find("\"upscaled\"") != std::string::npos;
	};
	for (const Name frame : graph::BuiltinFrames()) {
		graph::PipelineDocument document = *graph::BuiltinFrame(frame);
		if (upscales(frame)) {
			Name refused;
			REQUIRE(
				graph::Read(
					graph::Write(document) + "set \"scale\" \"1\" \"upscale\"\n", document, refused
				) == graph::PipelineDocumentStatus::Ok
			);
		}
		REQUIRE(renderer.SetPipelineDocument(frame, document));
	}

	for (const bool mirror : {false, true})
		for (const auto projection :
			 {CameraProjection::Perspective, CameraProjection::Orthographic, CameraProjection::Oblique})
			for (const Name frame : graph::BuiltinFrames()) {
				const bool flat = frame == Name("Default 2D");
				INFO(
					scene::Describe(projection) << " in " << frame.Text() << (mirror ? " with a mirror" : "")
				);
				World world;
				world.View.Camera.Projection = projection;
				if (mirror && flat) {
					// A flat frame renders no reflections, so the mirror is a plain pane: it
					// covers what is behind it and changes nothing else.
					const CapturedImage open = Draw(renderer, world, frame);
					world.Reflect();
					world.Rows.back().Tint = {0.1f, 0.1f, 0.1f};
					const CapturedImage image = Draw(renderer, world, frame);
					size_t pane = 0, covered = 0, spilt = 0;
					for (uint32_t y = 0; y < HEIGHT; ++y)
						for (uint32_t x = 0; x < WIDTH; ++x) {
							const core::Vector2 point{
								(float(x) + 0.5f) / WIDTH * 2.0f - 1.0f,
								1.0f - (float(y) + 0.5f) / HEIGHT * 2.0f
							};
							const core::Ray ray =
								scene::CameraRay(world.View.CameraFrame, world.View.Camera, ASPECT, point);
							const Seen behind = Cast(ray, false);
							const float distance = Meets(ray, MIRROR);
							const bool seen =
								std::isfinite(distance) &&
								(behind.Box == NOTHING || distance < (behind.At - ray.Origin).Magnitude());
							const auto a = Texel(open, x, y), b = Texel(image, x, y);
							const int apart =
								std::abs(a[0] - b[0]) + std::abs(a[1] - b[1]) + std::abs(a[2] - b[2]);
							pane += seen;
							covered += seen && apart > 12;
							spilt += !seen && apart > 12;
						}
					INFO("pane " << pane << ", covered " << covered << ", spilt " << spilt);
					CHECK(pane > 700);
					CHECK(covered * 100 > pane * 95);
					CHECK(spilt < WIDTH * HEIGHT / 60);
					continue;
				}
				if (mirror) world.Reflect();
				const bool smooth = upscales(frame);
				const CapturedImage image = Draw(renderer, world, frame, smooth ? 32 : 5);
				Save(
					image,
					"every-" + std::string(scene::Describe(projection)) + "-" + std::string(frame.Text()) +
						(mirror ? "-mirror" : "")
				);

				std::array<size_t, 5> met{}, right{};
				size_t wrong = 0, darkSky = 0;
				double lit = 0, shaded = 0;
				size_t litCount = 0, shadedCount = 0;
				const Vector3 toSun = world.View.Lighting.Direction * -1.0f;
				const auto look = [&](float x, float y) {
					const core::Vector2 point{
						(x + 0.5f) / WIDTH * 2.0f - 1.0f, 1.0f - (y + 0.5f) / HEIGHT * 2.0f
					};
					return Cast(
						scene::CameraRay(world.View.CameraFrame, world.View.Camera, ASPECT, point), mirror
					);
				};
				for (uint32_t y = 0; y < HEIGHT; ++y)
					for (uint32_t x = 0; x < WIDTH; ++x) {
						const Seen seen = look(float(x), float(y));
						// An upscaled frame has smooth edges, so a pixel over one is of no
						// single colour.
						if (smooth && (look(float(x) - 1, float(y)).Box != seen.Box ||
									   look(float(x) + 1, float(y)).Box != seen.Box ||
									   look(float(x), float(y) - 1).Box != seen.Box ||
									   look(float(x), float(y) + 1).Box != seen.Box))
							continue;
						const auto rgb = Texel(image, x, y);
						const int expected = seen.Box > 0 ? seen.Box : NOTHING;
						const int shown = Shown(rgb);
						wrong += shown != expected;
						if (expected > 0) {
							++met[size_t(expected)];
							right[size_t(expected)] += shown == expected;
						}
						if (seen.Box == NOTHING) darkSky += rgb[2] < 60;
						if (seen.Box == 0 && seen.At.Y > -0.01f && !mirror) {
							const bool dark = Cast({seen.At + toSun * 0.02f, toSun}, false).Box > 0;
							(dark ? shaded : lit) += rgb[0] + rgb[1] + rgb[2];
							++(dark ? shadedCount : litCount);
						}
					}
				INFO("wrong " << wrong << ", dark sky " << darkSky);
				INFO(
					"red " << right[1] << "/" << met[1] << ", green " << right[2] << "/" << met[2]
						   << ", blue " << right[3] << "/" << met[3]
				);
				for (const size_t block : {1u, 2u, 3u}) {
					CHECK(met[block] > (smooth ? 40 : 60));
					CHECK(right[block] * 100 > met[block] * 88);
				}
				CHECK(wrong < WIDTH * HEIGHT / 60);
				CHECK(darkSky < 60);
				if (!mirror) {
					REQUIRE(litCount > 1000);
					REQUIRE(shadedCount > 60);
					const double ratio = (shaded / double(shadedCount)) / (lit / double(litCount));
					INFO("shadow over light " << ratio);
					if (flat)
						CHECK(ratio > 0.97);
					else // The sky itself fills a traced shadow, and it is brighter than the ambient.
						CHECK(ratio < (smooth ? 0.89 : 0.85));
				}
			}
}

TEST_CASE(
	"a flat frame holds still on whole pixels and sorts as it is told", "[render][gpu][view-modes][.]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	render::Renderer &renderer = fixture.Render;
	graph::RegisterRenderNodeKinds();
	const Name flat("Default 2D"), smooth("Default Orthographic"), above("above");
	REQUIRE(renderer.SetPipelineDocument(flat, *graph::BuiltinFrame(flat)));
	REQUIRE(renderer.SetPipelineDocument(smooth, *graph::BuiltinFrame(smooth)));
	{
		std::string text = graph::Write(*graph::BuiltinFrame(flat));
		text.insert(text.find("set \"snap\""), "set \"sort\" \"y\"\n");
		graph::PipelineDocument document;
		graph::PipelineDocumentError refused;
		REQUIRE(graph::Read(text, document, refused) == graph::PipelineDocumentStatus::Ok);
		REQUIRE(renderer.SetPipelineDocument(above, document));
	}

	World world;
	world.View.Camera.Projection = CameraProjection::Orthographic;
	world.View.CameraFrame = core::CFrame::LookAt({0, 2, 20}, {0, 2, 0});
	const float pixel = world.View.Camera.OrthographicSize / HEIGHT;
	const Vector3 home = world.View.CameraFrame.Position;
	const auto from = [&](Name frame, float pixels) {
		world.View.CameraFrame.Position = home + Vector3{pixels * pixel, 0, 0};
		return Draw(renderer, world, frame);
	};
	// A quarter of a pixel either way is the same picture, and a whole one is not.
	const CapturedImage still = from(flat, 0.0f);
	CHECK(Apart(still, from(flat, 0.25f), 0) == 0);
	CHECK(Apart(still, from(flat, -0.25f), 0) == 0);
	CHECK(Apart(still, from(flat, 1.0f), 20) > 100);
	CHECK(Apart(from(smooth, 0.0f), from(smooth, 0.4f), 0) > 20);
	world.View.CameraFrame.Position = home;

	// Its layers draw into one image. Without the see-through one, a world with nothing
	// to see through is the same picture.
	{
		graph::PipelineDocument document = *graph::BuiltinFrame(flat);
		std::string error;
		REQUIRE(graph::HideLayer(document, Name("world-transparent"), true, error));
		REQUIRE(renderer.SetPipelineDocument(Name("view-modes.solid"), document));
		CHECK(Apart(still, Draw(renderer, world, Name("view-modes.solid")), 0) == 0);
	}

	// Two panes that overlap: the red one nearer and higher, the blue one farther and
	// lower. The floor and the blocks are out of the way.
	world.Rows.clear();
	world.Put({{-0.6f, 3.2f, 2.0f}, {1.5f, 1.5f, 0.02f}, {1, 0.05f, 0.05f}}).Transparency = 0.4f;
	world.Put({{0.6f, 1.6f, 1.9f}, {1.5f, 1.5f, 0.02f}, {0.05f, 0.05f, 1}}).Transparency = 0.4f;
	const auto overlap = [&](const CapturedImage &image) {
		const auto rgb = Texel(image, WIDTH / 2, uint32_t(HEIGHT / 2 - 0.4f / pixel));
		return rgb[0] - rgb[2];
	};
	const int byDepth = overlap(Draw(renderer, world, flat));
	const int byHeight = overlap(Draw(renderer, world, above));
	INFO("red over blue by " << byDepth << " sorted by depth, " << byHeight << " by height");
	CHECK(byDepth > 20);
	CHECK(byHeight < -20);
}

TEST_CASE("a polished floor reflects the screen through every projection", "[render][gpu][view-modes][.]") {
	FixtureDevice fixture;
	fixture.Initialise();
	render::Renderer &renderer = fixture.Render;
	graph::RegisterRenderNodeKinds();
	const Name frame("Default Orthographic");
	REQUIRE(renderer.SetPipelineDocument(frame, *graph::BuiltinFrame(frame)));
	const Name polished = AddPolished(renderer);

	// The second look is down at 45 degrees, where a parallel ray leaves the floor level
	// with the screen and its depth never changes.
	for (const Vector3 eye : {Vector3{2, 7, 14}, Vector3{0, 14, 14}})
		for (const auto projection :
			 {CameraProjection::Perspective, CameraProjection::Orthographic, CameraProjection::Oblique}) {
			INFO(scene::Describe(projection) << " from height " << eye.Y);
			World world;
			world.View.Camera.Projection = projection;
			world.View.CameraFrame = core::CFrame::LookAt(eye, {0, 0, 0});
			world.Rows[0].Shader = polished;
			const auto draw = [&](scene::ScreenSpaceReflectionsQuality quality) {
				world.View.Lighting.ScreenSpaceReflections = quality;
				renderer.SetLighting(world.View.Lighting);
				return Draw(renderer, world, frame);
			};
			const CapturedImage without = draw(scene::ScreenSpaceReflectionsQuality::Off);
			const CapturedImage with = draw(scene::ScreenSpaceReflectionsQuality::Full);
			const std::string shot =
				"floor-" + std::string(scene::Describe(projection)) + "-" + std::to_string(int(eye.Y));
			Save(without, shot + "-off");
			Save(with, shot);
			// Where the floor should show the front of a block, and where only the sky.
			std::array<size_t, 4> met{}, found{};
			size_t open = 0, stray = 0;
			for (uint32_t y = 0; y < HEIGHT; ++y)
				for (uint32_t x = 0; x < WIDTH; ++x) {
					const core::Vector2 point{
						(float(x) + 0.5f) / WIDTH * 2.0f - 1.0f, 1.0f - (float(y) + 0.5f) / HEIGHT * 2.0f
					};
					const core::Ray ray =
						scene::CameraRay(world.View.CameraFrame, world.View.Camera, ASPECT, point);
					const Seen floor = Cast(ray, false);
					if (floor.Box != 0 || floor.At.Y < -0.01f) continue;
					const Vector3 up{ray.Direction.X, -ray.Direction.Y, ray.Direction.Z};
					const Seen seen = Cast({floor.At + up * 0.01f, up}, false);
					const int shown = Hinted(Texel(with, x, y));
					if (seen.Box == NOTHING) {
						++open;
						stray += shown != NOTHING && Hinted(Texel(without, x, y)) == NOTHING;
					} else if (seen.Box > 0 && seen.At.Z > BOXES[size_t(seen.Box)].Centre.Z +
															   BOXES[size_t(seen.Box)].Half.Z - 0.01f) {
						++met[size_t(seen.Box)];
						found[size_t(seen.Box)] += shown == seen.Box;
					}
				}
			INFO(
				"red " << found[1] << "/" << met[1] << ", green " << found[2] << "/" << met[2] << ", stray "
					   << stray << "/" << open
			);
			for (const size_t block : {1u, 2u}) {
				CHECK(met[block] > 30);
				CHECK(found[block] * 100 > met[block] * 70);
			}
			CHECK(stray * 50 < open);
		}
}

TEST_CASE("a polished floor reflects what stands far behind it", "[render][gpu][view-modes][.]") {
	FixtureDevice fixture;
	fixture.Initialise();
	render::Renderer &renderer = fixture.Render;
	graph::RegisterRenderNodeKinds();
	const Name frame("Default Orthographic");
	REQUIRE(renderer.SetPipelineDocument(frame, *graph::BuiltinFrame(frame)));
	const Name polished = AddPolished(renderer);
	// A wall ten times as far as the floor before the eye, a lower one far behind it, and a block
	// that floats near the eye: a ray that goes behind it must come out over it.
	const std::array<Box, 4> boxes{{
		BOXES[0],
		{{-40, 25, -60}, {38, 25, 1}, {1, 0.04f, 0.04f}},
		{{90, 35, -200}, {85, 35, 1}, {0.04f, 1, 0.04f}},
		{{-0.5f, 2.6f, 6}, {0.4f, 0.4f, 0.4f}, {0.04f, 0.04f, 1}},
	}};
	const auto cast = [&](const core::Ray &ray) {
		float nearest = std::numeric_limits<float>::infinity();
		Seen seen;
		for (size_t index = 0; index < boxes.size(); ++index)
			if (const float distance = Meets(ray, boxes[index]); distance < nearest) {
				nearest = distance;
				seen = {int(index), ray.Origin + ray.Direction * distance};
			}
		return seen;
	};
	for (const auto quality :
		 {scene::ScreenSpaceReflectionsQuality::Full, scene::ScreenSpaceReflectionsQuality::Half}) {
		World world;
		world.Rows.clear();
		for (const Box &box : boxes)
			world.Put(box);
		world.Rows[0].Shader = polished;
		world.View.CameraFrame = core::CFrame::LookAt({0, 2, 13}, {0, 2.5f, 0});
		const auto draw = [&](scene::ScreenSpaceReflectionsQuality chosen) {
			world.View.Lighting.ScreenSpaceReflections = chosen;
			renderer.SetLighting(world.View.Lighting);
			return Draw(renderer, world, frame);
		};
		const CapturedImage without = draw(scene::ScreenSpaceReflectionsQuality::Off);
		const CapturedImage with = draw(quality);
		const bool full = quality == scene::ScreenSpaceReflectionsQuality::Full;
		Save(without, "far-off");
		Save(with, full ? "far-full" : "far-half");
		std::array<size_t, 4> met{}, found{};
		size_t open = 0, stray = 0;
		for (uint32_t y = 0; y < HEIGHT; ++y)
			for (uint32_t x = 0; x < WIDTH; ++x) {
				const core::Vector2 point{
					(float(x) + 0.5f) / WIDTH * 2.0f - 1.0f, 1.0f - (float(y) + 0.5f) / HEIGHT * 2.0f
				};
				const core::Ray ray =
					scene::CameraRay(world.View.CameraFrame, world.View.Camera, ASPECT, point);
				const Seen floor = cast(ray);
				if (floor.Box != 0 || floor.At.Y < -0.01f) continue;
				const Vector3 up{ray.Direction.X, -ray.Direction.Y, ray.Direction.Z};
				const Seen seen = cast({floor.At + up * 0.01f, up});
				const int shown = Hinted(Texel(with, x, y));
				if (seen.Box == NOTHING) {
					++open;
					stray += shown != NOTHING && Hinted(Texel(without, x, y)) == NOTHING;
					continue;
				}
				// The floor can only give back what the picture itself shows.
				const Vector3 towards = seen.At - ray.Origin;
				if (cast({ray.Origin, towards.Unit()}).Box != seen.Box) continue;
				const Vector3 local = world.View.CameraFrame.PointToObjectSpace(seen.At);
				const float half = std::tan(world.View.Camera.FieldOfViewRadians * 0.5f) * -local.Z;
				if (std::abs(local.Y) > half * 0.8f || std::abs(local.X) > half * ASPECT * 0.8f) continue;
				++met[size_t(seen.Box)];
				found[size_t(seen.Box)] += shown == seen.Box;
			}
		INFO(
			(full ? "full" : "half") << ": red " << found[1] << "/" << met[1] << ", green " << found[2] << "/"
									 << met[2] << ", stray " << stray << "/" << open
		);
		for (const size_t wall : {1u, 2u}) {
			CHECK(met[wall] > 300);
			CHECK(found[wall] * 100 > met[wall] * 85);
		}
		CHECK(open > 300);
		CHECK(stray * 50 < open);
	}
}

TEST_CASE("fog and lines stand where every projection puts them", "[render][gpu][view-modes][.]") {
	FixtureDevice fixture;
	fixture.Initialise();
	render::Renderer &renderer = fixture.Render;
	graph::RegisterRenderNodeKinds();
	const Name frame("Default Orthographic");
	REQUIRE(renderer.SetPipelineDocument(frame, *graph::BuiltinFrame(frame)));
	const Box cloud{{-1, 2.5f, 1}, {2.5f, 1.2f, 1.5f}, {}};
	const Vector3 from{-5, 0.5f, 5}, to{5, 5, -6};
	constexpr float THICK = 0.4f;

	for (const auto projection :
		 {CameraProjection::Perspective, CameraProjection::Orthographic, CameraProjection::Oblique}) {
		INFO(scene::Describe(projection));
		World world;
		world.View.Camera.Projection = projection;
		const auto draw = [&] {
			renderer.SetLighting(world.View.Lighting);
			return Draw(renderer, world, frame);
		};
		const CapturedImage clear = draw();
		scene::VolumeState &fog = world.View.Lighting.Volumes[0];
		fog.Frame.Position = cloud.Centre;
		fog.HalfExtent = cloud.Half;
		fog.Density = 1.5f;
		fog.Colour = {0.9f, 0.3f, 0.1f};
		fog.NoiseStrength = 0;
		fog.Enabled = true;
		world.View.Lighting.VolumeCount = 1;
		const CapturedImage foggy = draw();
		Save(clear, "fog-" + std::string(scene::Describe(projection)) + "-off");
		Save(foggy, "fog-" + std::string(scene::Describe(projection)));
		world.View.Lighting.VolumeCount = 0;

		ecs::Store store("view-modes-lines");
		render::AdornmentGeometry lines;
		const render::AdornmentLine line{
			.Source = {},
			.From = from,
			.To = to,
			.Colour = {1, 0, 1},
			.Thickness = THICK,
			.AlwaysOnTop = false
		};
		lines.Build(store, std::span(&line, 1));
		world.View.Adornments = &lines;
		const CapturedImage lined = draw();
		Save(lined, "line-" + std::string(scene::Describe(projection)));

		size_t inFog = 0, fogged = 0, outOfFog = 0, strayFog = 0;
		size_t onLine = 0, drawn = 0, offLine = 0, strayLine = 0;
		for (uint32_t y = 0; y < HEIGHT; ++y)
			for (uint32_t x = 0; x < WIDTH; ++x) {
				const core::Vector2 point{
					(float(x) + 0.5f) / WIDTH * 2.0f - 1.0f, 1.0f - (float(y) + 0.5f) / HEIGHT * 2.0f
				};
				const core::Ray ray =
					scene::CameraRay(world.View.CameraFrame, world.View.Camera, ASPECT, point);
				const Seen seen = Cast(ray, false);
				const float wall = seen.Box == NOTHING ? std::numeric_limits<float>::infinity()
													   : (seen.At - ray.Origin).Magnitude();
				const auto was = Texel(clear, x, y);
				const auto change = [&](const CapturedImage &image) {
					const auto is = Texel(image, x, y);
					return std::max(
						{std::abs(is[0] - was[0]), std::abs(is[1] - was[1]), std::abs(is[2] - was[2])}
					);
				};
				// The fog well inside its box, and clear of a box a little larger.
				const float enter = Meets(ray, {cloud.Centre, cloud.Half * 0.85f, {}});
				if (enter + 1.0f < wall) {
					++inFog;
					fogged += change(foggy) > 12;
				} else if (!std::isfinite(Meets(ray, {cloud.Centre, cloud.Half * 1.15f, {}}))) {
					++outOfFog;
					strayFog += change(foggy) > 12;
				}
				// The nearest the ray comes to the middle of the line, and where.
				float nearest = std::numeric_limits<float>::infinity(), at = 0;
				for (int step = 0; step <= 400; ++step) {
					const Vector3 spot = from + (to - from) * (float(step) / 400.0f);
					const float along = (spot - ray.Origin).Dot(ray.Direction);
					const float apart = (spot - (ray.Origin + ray.Direction * along)).Magnitude();
					if (apart < nearest) {
						nearest = apart;
						at = along;
					}
				}
				const auto rgb = Texel(lined, x, y);
				const bool magenta = rgb[0] > 200 && rgb[2] > 200 && rgb[1] < 90;
				if (nearest < THICK * 0.3f && at + 0.4f < wall) {
					++onLine;
					drawn += magenta;
				} else if (nearest > THICK * 0.5f + 0.15f || at > wall + 0.4f) {
					++offLine;
					strayLine += magenta;
				}
			}
		INFO("fog " << fogged << "/" << inFog << ", stray " << strayFog << "/" << outOfFog);
		INFO("line " << drawn << "/" << onLine << ", stray " << strayLine << "/" << offLine);
		CHECK(inFog > 500);
		CHECK(fogged * 100 > inFog * 90);
		CHECK(strayFog * 100 < outOfFog);
		CHECK(onLine > 100);
		CHECK(drawn * 100 > onLine * 90);
		CHECK(strayLine < 20);
	}
}
