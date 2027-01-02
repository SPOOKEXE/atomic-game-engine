// What an impostor looks like beside the mesh it stands for, which meshes are
// refused one, and what an atlas is made of. The meshes are drawn as plants, whose
// distance to their impostor can be set so near that every picture is one.

#include "../RenderFixture.hpp"
#include "../foliage/FoliageShapes.hpp"
#include "../foliage/GrownSpecies.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "impostor/ImpostorLibrary.hpp"
#include "resources/BuiltInShaders.hpp"

#include <engine/core/Log.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/capture/FrameCapture.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/render/resources/ShaderAssembly.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/content/StockShaders.hpp>
#include <engine/testing/Suite.hpp>

#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <glm/geometric.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <numbers>
#include <utility>
#include <vector>

using namespace engine;
using namespace engine::render;

TEST_SUITE_ID("engine.render.impostorpicture");

namespace {
	// How well one way of drawing impostors matches the mesh.
	struct ImpostorScore {
		// Shared area of the outlines over their joined area: over all directions,
		// and in the worst one.
		double Overlap = 0.0, WorstOverlap = 1.0;
		// Mean difference of 4 by 4 blocks, over the blocks either covers.
		double Colour = 0.0;
		// Covered area and mean brightness, against the mesh's.
		double Area = 0.0, Brightness = 0.0;
		// How strongly brightness changes inside 4 by 4 blocks both fill, against
		// the mesh: the light and dark between leaves.
		double Detail = 0.0;
	};

	// Plants of one mesh in a grid, each turned to be seen from its own direction.
	struct ImpostorStage {
		static constexpr int COLUMNS = 12, ROWS = 8;

		test::FixtureDevice Device;
		core::Name Pipeline{"impostor-picture"};
		SceneTarget Target;
		OverlayImage Overlay;
		ecs::Store Store{"impostor-picture"};
		ecs::Entity Field, Species;
		std::vector<FoliageFieldView> Views;
		// Pixels a metre covers one metre away. This one is a lens of 70 degrees over
		// 768 rows, of which a picture is the middle.
		static constexpr float WIDE = 548.4f, FLAT = 22000.0f;
		float Focal = WIDE;
		// Even light from all sides, and no sun.
		core::Color3 Ambient{1.0f, 1.0f, 1.0f}, Sun{};
		core::Vector3 SunWay{0.0f, -1.0f, 0.0f};

		ImpostorStage() {
			// Says how each check went.
			if (std::getenv("IMPOSTOR_PICTURES") != nullptr) core::Log::SetLevel(core::LogLevel::Debug);
			Device.Initialise();
			graph::RenderGraph graph;
			core::Name offender;
			REQUIRE(
				graph::Build(graph::DefaultPbrDocument(), graph, offender) ==
				graph::PipelineDocumentStatus::Ok
			);
			REQUIRE(Device.Render.SetPipeline(Pipeline, graph));
			scene::RegisterSceneClasses();
			Field = Store.CreateInstance(scene::FoliageFieldClass(), "Field");
			Store.Set(Field, scene::Transform{});
			Species = Store.CreateInstance(scene::FoliageSpeciesClass(), "Thing");
			Store.SetParent(Species, Field);
			auto &look = *Store.GetMutable<scene::FoliageSpecies>(Species);
			look.WindStrength = look.WindFlutter = look.Translucency = look.AlphaCutoff = 0.0f;
			look.CastShadow = false;
		}

		void Show(const core::Name &mesh, bool impostor) {
			auto &look = *Store.GetMutable<scene::FoliageSpecies>(Species);
			look.Meshes[0] = mesh;
			look.ImpostorDistance = impostor ? 0.001f : -1.0f;
		}

		ImpostorLibrary &Library() {
			const auto &library = RendererAccess::State(Device.Render)->Impostors;
			REQUIRE(library != nullptr);
			return *library;
		}

		// A plant whose sphere is `size` pixels wide round a place on the picture,
		// seen from `azimuth` and `elevation` in its own frame.
		scene::FoliageInstance Stand(
			const test::FoliageShape &shape, float x, float y, float size, float azimuth, float elevation
		) const {
			constexpr float DEGREES = std::numbers::pi_v<float> / 180.0f;
			const float away = 2.0f * Focal / size;
			const core::Vector3 at{
				(x - float(Target.Width) * 0.5f) / Focal * away,
				(float(Target.Height) * 0.5f - y) / Focal * away,
				-away
			};
			const auto basis = [](const core::Vector3 &forward) {
				const core::Vector3 right = core::Vector3::YAxis.Cross(forward).Unit();
				return core::CFrame::FromMatrix({}, right, forward.Cross(right));
			};
			const core::Vector3 seen{
				std::cos(elevation * DEGREES) * std::cos(azimuth * DEGREES),
				std::sin(elevation * DEGREES),
				std::cos(elevation * DEGREES) * std::sin(azimuth * DEGREES)
			};
			core::CFrame frame = basis((-at).Unit()) * basis(seen).Inverse();
			const float scale = 1.0f / shape.Radius;
			frame.Position = at - frame.VectorToWorldSpace(shape.Centre * scale);
			return scene::MakeFoliageInstance(frame, scale);
		}

		// Draws some plants once. With `wait` the frame is done when this returns.
		void Draw(std::vector<scene::FoliageInstance> plants, bool wait) {
			REQUIRE(
				scene::SetFoliageBatches(
					Store, Field, scene::BatchFoliage(core::Name("Thing"), std::move(plants))
				)
			);
			CollectFoliage(Store, Views);
			View view;
			view.World = 41;
			view.WorldName = core::Name("impostor-picture-world");
			view.Pipeline = Pipeline;
			view.Target = &Target;
			view.Camera.FieldOfViewRadians = 2.0f * std::atan(float(Target.Height) * 0.5f / Focal);
			view.Camera.FarPlane = 20000.0f;
			view.TransparentBackground = true;
			view.OverrideLighting = true;
			view.Lighting.Direct = Sun;
			view.Lighting.Direction = SunWay;
			view.Lighting.Ambient = Ambient;
			view.Lighting.RenderFeatures.Disable = scene::FeatureBit(scene::RenderFeature::AmbientOcclusion) |
												   scene::FeatureBit(scene::RenderFeature::Shadows);
			view.Foliage = Views;
			REQUIRE(Device.Render.Render({&view, 1}, Overlay, nullptr, wait).Submitted);
		}

		// The picture of some plants, as colour with coverage in alpha.
		std::vector<uint8_t> Take(std::vector<scene::FoliageInstance> plants) {
			const uint64_t token = RequestSceneCapture(Device.Render, SceneCaptureRequest{.ViewSlot = 0});
			Draw(std::move(plants), true);
			auto taken = TakeSceneCapture(Device.Render, token);
			REQUIRE(taken);
			REQUIRE(taken->Pixels.size() == size_t(Target.Width) * Target.Height * 4);
			return std::move(taken->Pixels);
		}

		// Draws the mesh on show until its impostor is accepted or refused, and says
		// which. The answer comes a while after the last frame that worked on it.
		bool Settle(const test::FoliageShape &shape) {
			DrawOne(shape);
			const size_t before = Library().Ready() + Library().Refused(), ready = Library().Ready();
			for (int frame = 0; frame < 400 && Library().Ready() + Library().Refused() == before; ++frame) {
				DrawOne(shape);
				SDL_Delay(1);
			}
			REQUIRE(Library().Ready() + Library().Refused() == before + 1);
			return Library().Ready() == ready + 1;
		}

		// Draws one plant, which is enough to have its impostor made. A whole sweep of a heavy
		// mesh costs a hundred times that.
		void DrawOne(const test::FoliageShape &shape) {
			Draw(Around(shape, 16.0f, 1), false);
		}

		std::vector<uint8_t> Sweep(const test::FoliageShape &shape, float size) {
			return Take(Around(shape, size, COLUMNS * ROWS));
		}

		// Sixteen directions round at six heights, none of them a baked one, for a target that
		// is made to hold them.
		//
		// @param cells How many of them there are.
		std::vector<scene::FoliageInstance> Around(const test::FoliageShape &shape, float size, int cells) {
			constexpr std::array<float, 6> HEIGHTS{-60.0f, -20.0f, 0.0f, 20.0f, 50.0f, 85.0f};
			Target = SceneTarget(uint32_t(Pitch(size)) * COLUMNS, uint32_t(Pitch(size)) * ROWS);
			std::vector<scene::FoliageInstance> plants;
			for (int cell = 0; cell < cells; ++cell) {
				const auto [x, y] = Place(cell, size);
				plants.push_back(
					Stand(shape, x, y, size, float(cell % 16) * 22.5f + 7.0f, HEIGHTS[size_t(cell / 16)])
				);
			}
			return plants;
		}

		static float Pitch(float size) {
			return size * 1.5f;
		}

		// The middle of a cell of the grid.
		static std::array<float, 2> Place(int cell, float size) {
			return {
				(float(cell % COLUMNS) + 0.5f) * Pitch(size), (float(cell / COLUMNS) + 0.5f) * Pitch(size)
			};
		}
	};

	double ImpostorLuminance(const uint8_t *pixel) {
		return (0.2126 * pixel[0] + 0.7152 * pixel[1] + 0.0722 * pixel[2]) / 255.0;
	}

	ImpostorScore
	CompareImpostors(const std::vector<uint8_t> &mesh, const std::vector<uint8_t> &other, float size) {
		const auto pitch = uint32_t(ImpostorStage::Pitch(size));
		const uint32_t width = pitch * ImpostorStage::COLUMNS;
		size_t shared = 0, joined = 0, blocks = 0;
		std::array<size_t, 2> covered{};
		std::array<double, 2> light{}, spread{};
		ImpostorScore score;
		for (int cell = 0; cell < ImpostorStage::COLUMNS * ImpostorStage::ROWS; ++cell) {
			const auto [x, y] = ImpostorStage::Place(cell, size);
			const auto left = uint32_t(x - float(pitch) * 0.5f), top = uint32_t(y - float(pitch) * 0.5f);
			size_t cellShared = 0, cellJoined = 0;
			for (uint32_t blockY = top; blockY < top + pitch; blockY += 4)
				for (uint32_t blockX = left; blockX < left + pitch; blockX += 4) {
					std::array<std::array<double, 3>, 2> sum{};
					std::array<double, 2> first{}, second{};
					size_t both = 0;
					size_t either = 0;
					for (uint32_t row = blockY; row < std::min(blockY + 4, top + pitch); ++row)
						for (uint32_t column = blockX; column < std::min(blockX + 4, left + pitch);
							 ++column) {
							const size_t at = (size_t(row) * width + column) * 4;
							const std::array<const uint8_t *, 2> pixels{&mesh[at], &other[at]};
							std::array<bool, 2> there{};
							for (size_t side = 0; side < 2; ++side) {
								there[side] = pixels[side][3] > 127;
								if (!there[side]) continue;
								++covered[side];
								light[side] += ImpostorLuminance(pixels[side]);
								for (size_t channel = 0; channel < 3; ++channel)
									sum[side][channel] += pixels[side][channel] / 255.0 / 16.0;
							}
							if (there[0] && there[1]) {
								++both;
								for (size_t side = 0; side < 2; ++side) {
									const double value = ImpostorLuminance(pixels[side]);
									first[side] += value, second[side] += value * value;
								}
							}
							cellShared += there[0] && there[1] ? 1 : 0;
							cellJoined += there[0] || there[1] ? 1 : 0;
							either += there[0] || there[1] ? 1 : 0;
						}
					if (both == 16)
						for (size_t side = 0; side < 2; ++side)
							spread[side] += std::sqrt(
								std::max(second[side] / 16.0 - first[side] * first[side] / 256.0, 0.0)
							);
					if (either == 0) continue;
					++blocks;
					for (size_t channel = 0; channel < 3; ++channel)
						score.Colour += std::abs(sum[0][channel] - sum[1][channel]) / 3.0;
				}
			shared += cellShared, joined += cellJoined;
			if (cellJoined > 0)
				score.WorstOverlap = std::min(score.WorstOverlap, double(cellShared) / double(cellJoined));
		}
		REQUIRE(covered[0] > 0);
		REQUIRE(covered[1] > 0);
		score.Overlap = double(shared) / double(joined);
		score.Colour /= double(blocks);
		score.Area = double(covered[1]) / double(covered[0]);
		score.Detail = spread[0] > 0.0 ? spread[1] / spread[0] : 1.0;
		score.Brightness = light[1] / double(covered[1]) / (light[0] / double(covered[0]));
		return score;
	}

	// How much a picture of still-standing plants changes as they turn by half a
	// degree a frame, for `STEPS` frames.
	std::vector<double>
	ImpostorTurn(ImpostorStage &stage, const test::FoliageShape &shape, std::span<const float> sizes) {
		constexpr int STEPS = 24;
		constexpr std::array<float, 4> HEIGHTS{-20.0f, 5.0f, 20.0f, 50.0f};
		constexpr uint32_t WIDTH = 400, CELL = 100;
		stage.Target = SceneTarget(WIDTH, CELL * uint32_t(sizes.size()));
		std::vector<double> change(sizes.size());
		std::vector<uint8_t> before;
		for (int step = 0; step <= STEPS; ++step) {
			std::vector<scene::FoliageInstance> plants;
			for (size_t size = 0; size < sizes.size(); ++size)
				for (size_t height = 0; height < HEIGHTS.size(); ++height)
					plants.push_back(stage.Stand(
						shape,
						(float(height) + 0.5f) * float(CELL),
						(float(size) + 0.5f) * float(CELL),
						sizes[size],
						33.0f + float(step) * 0.5f,
						HEIGHTS[height]
					));
			std::vector<uint8_t> now = stage.Take(std::move(plants));
			if (!before.empty())
				for (size_t size = 0; size < sizes.size(); ++size) {
					const uint32_t top = uint32_t(size) * CELL;
					for (uint32_t row = top; row < top + CELL; ++row)
						for (uint32_t column = 0; column < WIDTH; ++column) {
							const size_t at = (size_t(row) * WIDTH + column) * 4;
							for (size_t channel = 0; channel < 3; ++channel) {
								const int a = before[at + 3] > 127 ? before[at + channel] : 0;
								const int b = now[at + 3] > 127 ? now[at + channel] : 0;
								change[size] += std::abs(a - b) / 255.0;
							}
						}
				}
			before = std::move(now);
		}
		return change;
	}

	// Writes a picture where `IMPOSTOR_PICTURES` says, when it is set.
	void KeepImpostor(const ImpostorStage &stage, const std::string &name, std::vector<uint8_t> pixels) {
		const char *folder = std::getenv("IMPOSTOR_PICTURES");
		if (folder == nullptr) return;
		SDL_Surface *const surface = SDL_CreateSurfaceFrom(
			int(stage.Target.Width),
			int(stage.Target.Height),
			SDL_PIXELFORMAT_RGBA32,
			pixels.data(),
			int(stage.Target.Width) * 4
		);
		REQUIRE(surface != nullptr);
		SDL_SaveBMP(surface, (std::filesystem::path(folder) / (name + ".bmp")).string().c_str());
		SDL_DestroySurface(surface);
	}
}

TEST_CASE("an atlas covers every direction, and an eye is read from its matrix", "[render][impostor]") {
	// Every tile looks along a unit way with its own right and up, and the tiles
	// reach the zenith, the nadir and the four sides.
	std::array<float, 6> reach{};
	const std::array<glm::vec3, 6> ways{
		{{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}}
	};
	for (uint32_t row = 0; row < IMPOSTOR_VIEWS; ++row)
		for (uint32_t column = 0; column < IMPOSTOR_VIEWS; ++column) {
			const ImpostorAxes axes = ImpostorAxesAt({float(column), float(row)});
			CHECK(std::abs(glm::length(axes.Direction) - 1.0f) < 1e-5f);
			CHECK(glm::length(glm::cross(axes.Right, axes.Up) - axes.Direction) < 1e-5f);
			for (size_t way = 0; way < ways.size(); ++way)
				reach[way] = std::max(reach[way], glm::dot(ways[way], axes.Direction));
		}
	for (const float nearest : reach)
		CHECK(nearest > 0.99f);

	// A box's clip space holds the box from any side, near and far.
	const ImpostorBox box{{4.0f, -2.0f, 1.0f}, {3.0f, 0.5f, 7.0f}};
	for (const glm::vec2 place : {glm::vec2(0.0f), glm::vec2(7.5f), glm::vec2(3.0f, 11.0f)}) {
		const glm::mat4 clip = ImpostorClip(box, ImpostorAxesAt(place));
		for (const glm::vec3 &way : ways) {
			const glm::vec4 at = clip * glm::vec4(box.Centre + way * box.Half, 1.0f);
			CHECK(std::abs(at.x) <= 1.0001f);
			CHECK(std::abs(at.y) <= 1.0001f);
			CHECK(at.z >= -0.0001f);
			CHECK(at.z <= 1.0001f);
		}
	}

	const glm::vec3 from(120.0f, 35.0f, -60.0f), to(100.0f, 0.0f, 20.0f);
	const glm::mat4 view = glm::lookAtRH(from, to, glm::vec3(0.0f, 1.0f, 0.0f));
	const glm::vec4 eye = ImpostorEye(glm::perspectiveRH_ZO(1.0f, 1.7f, 0.1f, 5000.0f) * view);
	INFO(eye.x << " " << eye.y << " " << eye.z);
	CHECK(eye.w == 1.0f);
	CHECK(glm::length(glm::vec3(eye) - from) < 0.05f);
	const glm::vec4 sun = ImpostorEye(glm::orthoRH_ZO(-50.0f, 50.0f, -50.0f, 50.0f, 0.0f, 900.0f) * view);
	CHECK(sun.w == 0.0f);
	CHECK(glm::length(glm::vec3(sun) - glm::normalize(from - to)) < 1e-3f);
}

// A driver was seen to store other numbers of such a shader as its depth after some hundred frames,
// see "The depth of a plant" in docs/engine/IMPOSTORS.md. That takes minutes to catch in a picture
// and does not come every time, so the rule that keeps clear of it is what is looked at.
TEST_CASE("no pixel of a far plant or a scattered piece writes a depth", "[render][impostor][shaders]") {
	// Five words of head, then instructions that start with their length and number. 16 is
	// `OpExecutionMode`, whose third word is 12 for `DepthReplacing`.
	const auto replacesDepth = [](const std::vector<uint32_t> &words) {
		for (size_t at = 5; at + 2 < words.size() && words[at] >> 16 != 0; at += words[at] >> 16)
			if ((words[at] & 0xFFFFu) == 16 && words[at + 2] == 12) return true;
		return false;
	};
	const auto writesDepth = [&](const char *name) {
		const auto program = MakeBuiltInShader(name);
		INFO(name << ": " << program->Error);
		REQUIRE_FALSE(program->Failed);
		return replacesDepth(program->SpirV);
	};
	for (const char *const name :
		 {"foliage-impostor.frag",
		  "foliage-impostor-forward.frag",
		  "foliage-impostor-shadow.frag",
		  "foliage-impostor-velocity.frag"}) {
		INFO(name);
		CHECK_FALSE(writesDepth(name));
	}
	// A part's does, so the look at the words finds it.
	CHECK(writesDepth("part-impostor.frag"));

	// Neither does what stands on a material.
	const auto scatter = scene::StockSurfaceShader("engine.Scatter");
	REQUIRE(scatter);
	const ShaderAssembly assembled = AssembleShader("engine.Scatter", *scatter, {});
	INFO(assembled.Error);
	REQUIRE(assembled.Error.empty());
	CHECK(assembled.Shells.Points);
	ShaderCompiler compiler;
	for (const std::string *const text : {&assembled.Forward, &assembled.GBuffer}) {
		const auto compiled = compiler.Compile(*text, ShaderStage::Fragment, "engine.Scatter");
		INFO(compiled.Error);
		REQUIRE_FALSE(compiled.Failed);
		CHECK_FALSE(replacesDepth(compiled.SpirV));
	}
}

TEST_CASE("a check measures outline and colour apart", "[render][impostor]") {
	// Eight pixels square, whose left half is covered. Colour is stored at half
	// brightness with full coverage, as an atlas does.
	constexpr uint32_t SIDE = 8;
	const auto picture = [](uint32_t covered, uint8_t red) {
		std::vector<uint8_t> pixels(size_t(SIDE) * SIDE * 4);
		for (uint32_t pixel = 0; pixel < SIDE * SIDE; ++pixel)
			if (pixel % SIDE < covered) pixels[pixel * 4] = red, pixels[pixel * 4 + 3] = 255;
		return pixels;
	};
	const auto mesh = picture(4, 100);
	const ImpostorMatch same = CompareImpostor(mesh, mesh, SIDE, SIDE);
	CHECK(same.Outline == 1.0f);
	CHECK(same.Worst == 1.0f);
	CHECK(same.Colour == 0.0f);
	CHECK(same.Shade == 0.0f);
	CHECK(same.WorstShade == 0.0f);
	CHECK(AcceptsImpostor(same));
	CHECK(AcceptsImpostorShade(same));
	// Half the outline missing says nothing good about either.
	const ImpostorMatch thin = CompareImpostor(mesh, picture(2, 100), SIDE, SIDE);
	CHECK(thin.Outline == 0.5f);
	CHECK(thin.Shade == 0.5f);
	CHECK_FALSE(AcceptsImpostor(thin));
	CHECK_FALSE(AcceptsImpostorShade(thin));
	// A pixel half covered counts, whichever way a driver rounds its half, and one of 7
	// samples in 16 does not.
	const auto edged = [&](uint8_t coverage) {
		std::vector<uint8_t> pixels = picture(4, 100);
		for (uint32_t row = 0; row < SIDE; ++row)
			pixels[(row * SIDE + 3) * 4 + 3] = coverage;
		return pixels;
	};
	for (const uint8_t half : {uint8_t(127), uint8_t(128)}) {
		const ImpostorMatch rounded = CompareImpostor(edged(half), mesh, SIDE, SIDE);
		CHECK(rounded.Outline == 1.0f);
		CHECK(rounded.Shade == 0.0f);
	}
	CHECK(CompareImpostor(edged(112), mesh, SIDE, SIDE).Outline == 0.75f);
	// The same outline in another colour fails by colour alone.
	const ImpostorMatch faded = CompareImpostor(mesh, picture(4, 10), SIDE, SIDE);
	CHECK(faded.Outline == 1.0f);
	CHECK(faded.Colour > 0.05f);
	CHECK_FALSE(AcceptsImpostor(faded));
	// Which a shadow does not show.
	CHECK(faded.Shade == 0.0f);
	CHECK(AcceptsImpostorShade(faded));
	// Nor does it show twigs that moved by a pixel, of which there are as many.
	const auto twigs = [&](uint32_t moved) {
		std::vector<uint8_t> pixels(size_t(SIDE) * SIDE * 4);
		for (uint32_t pixel = 0; pixel < SIDE * SIDE; ++pixel)
			if (const uint32_t column = pixel % 4; column == moved || column == moved + 1)
				pixels[pixel * 4] = 100, pixels[pixel * 4 + 3] = 255;
		return pixels;
	};
	const ImpostorMatch shifted = CompareImpostor(twigs(0), twigs(1), SIDE, SIDE);
	CHECK(shifted.Outline < 0.5f);
	CHECK(shifted.Shade == 0.0f);
	CHECK_FALSE(AcceptsImpostor(shifted));
	CHECK(AcceptsImpostorShade(shifted));
	// A picture is as good as its worst view: here a whole one beside a thin one
	// that misses half.
	const auto pair = [](uint32_t thinnest) {
		std::vector<uint8_t> pixels(size_t(SIDE) * SIDE * 8);
		for (uint32_t pixel = 0; pixel < SIDE * SIDE * 2; ++pixel)
			if (pixel % (SIDE * 2) < SIDE + thinnest) pixels[pixel * 4] = 100, pixels[pixel * 4 + 3] = 255;
		return pixels;
	};
	const ImpostorMatch uneven = CompareImpostor(pair(2), pair(1), SIDE * 2, SIDE);
	CHECK(uneven.Outline == 0.9f);
	CHECK(uneven.Worst == 0.5f);
	CHECK(uneven.Shade == 0.1f);
	CHECK(uneven.WorstShade == 0.5f);
	CHECK_FALSE(AcceptsImpostor(uneven));
	CHECK_FALSE(AcceptsImpostorShade(uneven));
	// Nothing drawn is no match.
	const ImpostorMatch nothing = CompareImpostor(picture(0, 0), picture(0, 0), SIDE, SIDE);
	CHECK_FALSE(AcceptsImpostor(nothing));
	CHECK_FALSE(AcceptsImpostorShade(nothing));

	// Gaps within a pixel count for the area, which an outline does not see.
	const ImpostorMatch closed = CompareImpostor(edged(112), mesh, SIDE, SIDE);
	CHECK(same.Cover == 1.0f);
	CHECK(std::abs(closed.Cover - 1020.0f / 877.0f) < 1e-4f);

	// A crown that is refused by itself is shown where it is nearer to the finest mesh than the
	// coarse mesh it replaces is. The numbers are those of a Beech of the island demo.
	const ImpostorMatch coarse{0.567f, 0.460f, 0.0219f, 0.384f, 0.45f, 1.182f};
	const ImpostorMatch beech{0.824f, 0.731f, 0.0056f, 0.125f, 0.16f, 1.106f};
	CHECK_FALSE(AcceptsImpostor(beech));
	CHECK(ReplacesMesh(beech, coarse));
	// Also where the coarse mesh has the area right and nothing else, as those of the beeches
	// have that fill the island and the wild forest. As meshes they were most of the triangles
	// there.
	CHECK(ReplacesMesh(
		{0.823f, 0.728f, 0.0065f, 0.123f, 0.192f, 1.103f}, {0.613f, 0.514f, 0.0157f, 0.267f, 0.4f, 1.052f}
	));
	CHECK(ReplacesMesh(
		{0.864f, 0.775f, 0.0051f, 0.101f, 0.180f, 1.128f}, {0.674f, 0.587f, 0.0138f, 0.259f, 0.4f, 1.065f}
	));
	// Not without a coarser mesh, and not where any number is worse than that one's.
	CHECK_FALSE(ReplacesMesh(beech, {}));
	for (const ImpostorMatch &worse : {
			 ImpostorMatch{0.56f, 0.731f, 0.0056f, 0.125f, 0.16f, 1.106f},
			 ImpostorMatch{0.824f, 0.45f, 0.0056f, 0.125f, 0.16f, 1.106f},
			 ImpostorMatch{0.824f, 0.731f, 0.06f, 0.125f, 0.16f, 1.106f},
			 ImpostorMatch{0.824f, 0.731f, 0.0056f, 0.4f, 0.16f, 1.106f},
		 })
		CHECK_FALSE(ReplacesMesh(worse, coarse));
	// An airy crown whose impostor closes its holes is refused, however good its outline is.
	const ImpostorMatch airy{0.834f, 0.817f, 0.0025f, 0.122f, 0.134f, 1.26f};
	CHECK_FALSE(ReplacesMesh(airy, {0.612f, 0.569f, 0.0022f, 0.389f, 0.45f, 1.13f}));
}

TEST_CASE(
	"a mesh keeps an impostor that looks like it, and thin ones are refused", "[render][impostor][gpu]"
) {
	ImpostorStage stage;
	struct Subject {
		const char *Name;
		test::FoliageShape Shape;
		bool Accepted;
		// What an accepted one has to reach: a crown is held to less than a solid.
		double Overlap = 0.0, Slack = 0.0;
	};
	std::vector<Subject> subjects;
	subjects.push_back({"leafy-tree", test::FoliageTreeShape(9), true, 0.85, 0.10});
	subjects.push_back({"ring", test::FoliageRingShape(), true, 0.95, 0.07});
	subjects.push_back({"crate", test::FoliageCrateShape(), true, 0.95, 0.07});
	subjects.push_back({"bare-tree", test::FoliageTreeShape(0), false});
	subjects.push_back({"tower", test::FoliageTowerShape(), false});
	for (const Subject &subject : subjects)
		REQUIRE(stage.Device.Render.AddMesh(core::Name(subject.Name), subject.Shape.Mesh));

	constexpr std::array<float, 5> SIZES{64.0f, 48.0f, 32.0f, 16.0f, 8.0f};
	constexpr std::array<float, 3> TURNED{64.0f, 48.0f, 32.0f};
	for (const Subject &subject : subjects) {
		stage.Focal = ImpostorStage::WIDE;
		stage.Show(core::Name(subject.Name), true);
		const bool accepted = stage.Settle(subject.Shape);
		INFO(subject.Name);
		CHECK(accepted == subject.Accepted);
		if (!accepted) {
			// It is drawn as it would be without impostors, and holds no memory.
			const auto kept = stage.Sweep(subject.Shape, 32.0f);
			stage.Show(core::Name(subject.Name), false);
			CHECK(kept == stage.Sweep(subject.Shape, 32.0f));
			CHECK(stage.Library().Held() == stage.Library().Ready());
			continue;
		}
		for (const bool flat : {false, true})
			for (const float size : SIZES) {
				stage.Focal = flat ? ImpostorStage::FLAT : ImpostorStage::WIDE;
				stage.Show(core::Name(subject.Name), false);
				const auto mesh = stage.Sweep(subject.Shape, size);
				stage.Show(core::Name(subject.Name), true);
				const auto drawn = stage.Sweep(subject.Shape, size);
				const std::string label = std::format("{}-{}-{}", flat ? "flat" : "wide", subject.Name, size);
				KeepImpostor(stage, label + "-mesh", mesh);
				KeepImpostor(stage, label + "-impostor", drawn);
				const ImpostorScore score = CompareImpostors(mesh, drawn, size);
				const std::string line = std::format(
					"{}: overlap {:.3f}, worst {:.3f}, colour {:.4f}, area {:.3f}, brightness {:.3f}, "
					"detail {:.3f}",
					label,
					score.Overlap,
					score.WorstOverlap,
					score.Colour,
					score.Area,
					score.Brightness,
					score.Detail
				);
				INFO(line);
				if (std::getenv("IMPOSTOR_PICTURES") != nullptr) std::puts(line.c_str());
				// The square must be what was drawn.
				CHECK(mesh != drawn);
				if (size >= 32.0f) CHECK(score.Overlap >= subject.Overlap);
				CHECK(score.Colour <= 0.06);
				CHECK(std::abs(score.Area - 1.0) <= subject.Slack);
				CHECK(std::abs(score.Brightness - 1.0) <= subject.Slack);
			}
		// Turning past one, its picture may not crawl much more than the mesh's. A
		// crate's own hardly does, its faces being plain.
		stage.Focal = ImpostorStage::WIDE;
		stage.Show(core::Name(subject.Name), false);
		const auto mesh = ImpostorTurn(stage, subject.Shape, TURNED);
		stage.Show(core::Name(subject.Name), true);
		const auto drawn = ImpostorTurn(stage, subject.Shape, TURNED);
		for (size_t size = 0; size < TURNED.size(); ++size) {
			INFO("turning at " << TURNED[size] << " px: " << drawn[size] / mesh[size]);
			if (std::getenv("IMPOSTOR_PICTURES") != nullptr)
				std::printf(
					"%s turning at %.0f px: %.2f\n", subject.Name, TURNED[size], drawn[size] / mesh[size]
				);
			CHECK(drawn[size] <= 1.5 * mesh[size]);
		}
	}
	CHECK(stage.Library().Ready() == 3);
	CHECK(stage.Library().Refused() == 2);
}

TEST_CASE("a thin plant's impostor is drawn by lot, and a solid one's is not", "[render][impostor]") {
	constexpr uint32_t SIDE = 64;
	const auto area = [](const std::vector<uint8_t> &pixels) {
		double sum = 0.0;
		for (size_t at = 3; at < pixels.size(); at += 4)
			sum += pixels[at] / 255.0;
		return sum;
	};
	// Every so many columns one is covered this much. A mesh covers the same, a pixel beside.
	const auto twigs = [](uint32_t apart, uint8_t covered, uint32_t from) {
		std::vector<uint8_t> pixels(size_t(SIDE) * SIDE * 4);
		for (uint32_t pixel = 0; pixel < SIDE * SIDE; ++pixel)
			if (pixel % SIDE % apart == from) pixels[pixel * 4 + 3] = covered;
		return pixels;
	};
	for (const uint8_t covered : {uint8_t(40), uint8_t(80), uint8_t(120)}) {
		const auto mesh = twigs(8, covered, 2);
		auto drawn = twigs(8, covered, 3);
		const float thin = ImpostorThin(mesh, drawn, SIDE, SIDE);
		CutImpostor(drawn, SIDE, thin);
		INFO("covered by " << int(covered) << " of 255: " << area(drawn) << " for " << area(mesh));
		CHECK(std::abs(area(drawn) / area(mesh) - 1.0) < 0.1);
		// Each pixel is all there or not at all.
		CHECK(std::ranges::all_of(drawn, [](uint8_t value) { return value == 0 || value == 255; }));
	}
	// The edges of a disc cover too much in one place and too little in the next, which evens
	// out, so its cut stays at half at every level.
	std::vector<uint8_t> disc(size_t(SIDE) * SIDE * 4);
	for (uint32_t pixel = 0; pixel < SIDE * SIDE; ++pixel) {
		uint32_t inside = 0;
		for (uint32_t sample = 0; sample < 16; ++sample) {
			const float x = float(pixel % SIDE) + (float(sample % 4) + 0.5f) / 4.0f;
			const float y = float(pixel / SIDE) + (float(sample / 4) + 0.5f) / 4.0f;
			inside += glm::length(glm::vec2(x - 31.3f, y - 32.6f)) < 21.7f ? 1 : 0;
		}
		disc[pixel * 4 + 3] = uint8_t(inside * 255 / 16);
	}
	CHECK(ImpostorThin(disc, disc, SIDE, SIDE) == 0.0f);
}

// Twigs and needles thinner than a pixel of the atlas cover less than half of it wherever they
// are, and a bare tree lost half its area to the outline of a solid thing, more the further off.
TEST_CASE("thin trees keep the area their meshes cover", "[render][impostor][gpu]") {
	ImpostorStage stage;
	for (const auto &[name, seed] : {std::pair{"Dead Tree", 3}, {"Dead Tree", 8}, {"Spruce", 3}}) {
		stage.Store.GetMutable<scene::FoliageSpecies>(stage.Species)->Meshes = {};
		test::FoliageShape shape;
		std::array<core::Name, 2> meshes;
		for (const size_t level : {0, 1}) {
			assets::MeshData mesh = test::GrownSpecies(name, level * 3, seed);
			meshes[level] = core::Name(std::format("{}-{}-{}", name, seed, level));
			REQUIRE(stage.Device.Render.AddMesh(meshes[level], mesh));
			if (level == 0) shape.Mesh = std::move(mesh);
		}
		shape.Centre = (shape.Mesh.Minimum + shape.Mesh.Maximum) * 0.5f;
		shape.Radius = (shape.Mesh.Maximum - shape.Mesh.Minimum).Magnitude() * 0.5f;
		const auto show = [&](bool impostor) {
			stage.Show(meshes[0], impostor);
			auto &look = *stage.Store.GetMutable<scene::FoliageSpecies>(stage.Species);
			// It takes over from the simplest mesh, which is worse.
			look.Meshes[1] = impostor ? meshes[1] : core::Name{};
			look.LodDistances[0] = 0.0005f;
		};
		INFO(name << " grown from " << seed);
		show(true);
		REQUIRE(stage.Settle(shape));
		for (const float size : {48.0f, 32.0f, 16.0f, 8.0f}) {
			show(false);
			const auto mesh = stage.Sweep(shape, size);
			show(true);
			const auto drawn = stage.Sweep(shape, size);
			const std::string label = std::format("thin-{}-{}-{}", name, seed, size);
			KeepImpostor(stage, label + "-mesh", mesh);
			KeepImpostor(stage, label + "-impostor", drawn);
			const ImpostorScore score = CompareImpostors(mesh, drawn, size);
			const std::string line = std::format(
				"{}: overlap {:.3f}, area {:.3f}, brightness {:.3f}",
				label,
				score.Overlap,
				score.Area,
				score.Brightness
			);
			INFO(line);
			if (std::getenv("IMPOSTOR_PICTURES") != nullptr) std::puts(line.c_str());
			CHECK(mesh != drawn);
			// All bare trees of a sweep are some 200 pixels at the smallest size.
			CHECK(std::abs(score.Area - 1.0) <= (size < 16.0f ? 0.3 : 0.12));
			CHECK(std::abs(score.Brightness - 1.0) <= 0.1);
		}
		// Its dots may not crawl more than the mesh's own do.
		constexpr std::array<float, 3> TURNED{48.0f, 32.0f, 16.0f};
		show(false);
		const auto mesh = ImpostorTurn(stage, shape, TURNED);
		show(true);
		const auto drawn = ImpostorTurn(stage, shape, TURNED);
		for (size_t size = 0; size < TURNED.size(); ++size) {
			INFO("turning at " << TURNED[size] << " px: " << drawn[size] / mesh[size]);
			if (std::getenv("IMPOSTOR_PICTURES") != nullptr)
				std::printf("%s turning at %.0f px: %.2f\n", name, TURNED[size], drawn[size] / mesh[size]);
			CHECK(drawn[size] <= 1.5 * mesh[size]);
		}
	}
}

// The normals of many leaves average into one that faces the light better than they do, and
// a leaf that faces away has none. A crown taken for one smooth leaf was up to a third too
// bright, most with the sun before the eye, so a wood grew a bright ring where impostors begin.
TEST_CASE("an impostor is as bright as its crown, wherever the sun stands", "[render][impostor][gpu]") {
	constexpr float SIZE = 40.0f;
	ImpostorStage stage;
	stage.Ambient = {0.25f, 0.27f, 0.3f};
	stage.Sun = {1.2f, 1.1f, 1.0f};
	// The hazel lets no light through, as wood does: what a pixel of it holds still faces many
	// ways, and lit as one face it would be a sixth too bright.
	for (const auto &[name, through] : {std::pair{"Spruce", 0.5f}, {"Oak", 0.5f}, {"Hazel", 0.0f}}) {
		auto &look = *stage.Store.GetMutable<scene::FoliageSpecies>(stage.Species);
		look.Translucency = through;
		look.Roughness = 0.65f;
		look.CrownShade = 0.0f;
		test::FoliageShape shape;
		shape.Mesh = test::GrownSpecies(name);
		shape.Centre = (shape.Mesh.Minimum + shape.Mesh.Maximum) * 0.5f;
		shape.Radius = (shape.Mesh.Maximum - shape.Mesh.Minimum).Magnitude() * 0.5f;
		REQUIRE(stage.Device.Render.AddMesh(core::Name(name), shape.Mesh));
		stage.Show(core::Name(name), true);
		REQUIRE(stage.Settle(shape));
		// Upright, seen from a little above the ground on every side.
		stage.Target = SceneTarget(uint32_t(SIZE) * 8, uint32_t(SIZE) * 3);
		std::vector<scene::FoliageInstance> plants;
		for (int cell = 0; cell < 24; ++cell)
			plants.push_back(stage.Stand(
				shape,
				(float(cell % 8) + 0.5f) * SIZE,
				(float(cell / 8) + 0.5f) * SIZE,
				SIZE,
				float(cell) * 15.0f + 7.0f,
				5.0f
			));
		const auto light = [&](bool impostor) {
			stage.Show(core::Name(name), impostor);
			const std::vector<uint8_t> pixels = stage.Take(plants);
			double sum = 0.0, covered = 0.0;
			for (size_t at = 0; at < pixels.size(); at += 4)
				if (pixels[at + 3] > 127) sum += ImpostorLuminance(&pixels[at]), ++covered;
			REQUIRE(covered > 1000.0);
			return sum / covered;
		};
		// Once without the crown's own shade and once with it, which the impostor finds in its
		// atlas and the mesh in an even haze.
		for (const auto &[shade, apart] : {std::pair{0.0f, 0.13}, {0.5f, 0.2}}) {
			stage.Store.GetMutable<scene::FoliageSpecies>(stage.Species)->CrownShade = shade;
			for (const auto &[where, way] :
				 {std::pair{"behind the eye", core::Vector3{0.2f, -0.5f, -0.8f}},
				  {"beside it", {0.75f, -0.6f, -0.2f}},
				  {"before it", {0.2f, -0.5f, 0.8f}}}) {
				stage.SunWay = way.Unit();
				const double mesh = light(false), impostor = light(true);
				INFO(
					name << ", crown shade " << shade << ", sun " << where << ": " << impostor / mesh
						 << " of the mesh's light"
				);
				if (std::getenv("IMPOSTOR_PICTURES") != nullptr)
					std::printf(
						"%s, crown shade %.1f, sun %s: %.3f and %.3f, %.3f\n",
						name,
						shade,
						where,
						mesh,
						impostor,
						impostor / mesh
					);
				CHECK(impostor != mesh);
				CHECK(std::abs(impostor / mesh - 1.0) < apart);
			}
		}
	}
}

// A far pixel holds the trunk and a few leaves before it, and is lit as one thing. Leaves mirror
// some light whichever way they turn and wood does not, so a trunk that passed for a leaf shone
// on the side away from the sun.
TEST_CASE("the dark side of a trunk stays dark in its impostor", "[render][impostor][gpu]") {
	constexpr float SIZE = 24.0f;
	ImpostorStage stage;
	stage.Ambient = {0.0f, 0.0f, 0.0f};
	stage.Sun = {2.0f, 2.0f, 2.0f};
	stage.SunWay = core::Vector3{0.0f, -0.5f, 0.85f}.Unit();
	auto &look = *stage.Store.GetMutable<scene::FoliageSpecies>(stage.Species);
	look.Translucency = 0.15f;
	look.Roughness = 0.65f;
	// A post in dark bark with a few small leaves all over it.
	test::FoliageShape shape;
	test::FoliageChance chance{11};
	shape.Tube({}, {0.0f, 3.0f, 0.0f}, 0.5f, 0.5f, {0.03f, 0.025f, 0.02f}, 24);
	for (int leaf = 0; leaf < 700; ++leaf) {
		const float turn = chance(0.0f, 2.0f * std::numbers::pi_v<float>);
		const core::Vector3 out{std::cos(turn), 0.0f, std::sin(turn)};
		const core::Vector3 at = out * 0.52f + core::Vector3{0.0f, chance(0.05f, 2.95f), 0.0f};
		const core::Vector3 side = core::Vector3{-out.Z, 0.0f, out.X} * 0.022f;
		const core::Vector3 tip{0.0f, 0.022f, 0.0f};
		shape.Quad(
			{at + side - tip, at - side - tip, at - side + tip, at + side + tip}, {0.1f, 0.2f, 0.08f}, true
		);
	}
	shape.Finish();
	REQUIRE(stage.Device.Render.AddMesh(core::Name("impostor.post"), shape.Mesh));
	stage.Show(core::Name("impostor.post"), true);
	REQUIRE(stage.Settle(shape));
	stage.Target = SceneTarget(uint32_t(SIZE) * 8, uint32_t(SIZE) * 3);
	std::vector<scene::FoliageInstance> plants;
	for (int cell = 0; cell < 24; ++cell)
		plants.push_back(stage.Stand(
			shape,
			(float(cell % 8) + 0.5f) * SIZE,
			(float(cell / 8) + 0.5f) * SIZE,
			SIZE,
			float(cell) * 15.0f + 7.0f,
			5.0f
		));
	const auto light = [&](bool impostor) {
		stage.Show(core::Name("impostor.post"), impostor);
		const std::vector<uint8_t> pixels = stage.Take(plants);
		double sum = 0.0, covered = 0.0;
		for (size_t at = 0; at < pixels.size(); at += 4)
			// As light and not as stored. The film curve still makes dark things darker, so an
			// even dim post measures below a dark one with bright leaves: no lower limit.
			if (pixels[at + 3] > 127) sum += std::pow(ImpostorLuminance(&pixels[at]), 2.2), ++covered;
		REQUIRE(covered > 1000.0);
		return sum / covered;
	};
	const double mesh = light(false), impostor = light(true);
	INFO("mesh " << mesh << ", impostor " << impostor);
	if (std::getenv("IMPOSTOR_PICTURES") != nullptr) std::printf("post: %.4f and %.4f\n", mesh, impostor);
	CHECK(mesh > 0.0);
	CHECK(impostor != mesh);
	CHECK(impostor < mesh * 1.3);
}

TEST_CASE("a heavy mesh is baked a few views a frame and looks the same", "[render][impostor][gpu]") {
	CHECK(ImpostorViewsAFrame(0, IMPOSTOR_VIEWS) == IMPOSTOR_VIEWS);
	CHECK(ImpostorViewsAFrame(1'000, IMPOSTOR_VIEWS) == IMPOSTOR_VIEWS);
	CHECK(ImpostorViewsAFrame(1'000, 3) == 3);
	CHECK(ImpostorViewsAFrame(IMPOSTOR_FRAME_TRIANGLES / 5, IMPOSTOR_VIEWS) == 5);
	CHECK(ImpostorViewsAFrame(IMPOSTOR_FRAME_TRIANGLES * 40, IMPOSTOR_VIEWS) == 1);
	// And of a mesh of many materials.
	CHECK(ImpostorViewsAFrame(1'000, IMPOSTOR_VIEWS, IMPOSTOR_FRAME_DRAWS / 8) == 8);
	CHECK(ImpostorViewsAFrame(1'000, IMPOSTOR_VIEWS, IMPOSTOR_FRAME_DRAWS * 2) == 1);

	// The heavy one is the light one drawn over itself many times, so their pictures
	// have to be the same to the bit.
	ImpostorStage stage;
	const test::FoliageShape light = test::FoliageRingShape();
	test::FoliageShape heavy = light;
	const auto indices = light.Mesh.Indices;
	heavy.Mesh.Submeshes.clear();
	while (heavy.Mesh.Indices.size() / 3 < IMPOSTOR_FRAME_TRIANGLES / 7)
		heavy.Mesh.Indices.insert(heavy.Mesh.Indices.end(), indices.begin(), indices.end());
	std::array<std::vector<uint8_t>, 2> pictures;
	std::array<uint32_t, 2> frames{};
	for (size_t which = 0; which < 2; ++which) {
		const test::FoliageShape &shape = which == 0 ? light : heavy;
		const core::Name name(which == 0 ? "light-ring" : "heavy-ring");
		REQUIRE(stage.Device.Render.AddMesh(name, shape.Mesh));
		stage.Show(name, true);
		const size_t before = which;
		uint64_t most = 0;
		stage.DrawOne(shape);
		for (int tries = 0; tries < 600 && stage.Library().Ready() == before; ++tries) {
			stage.DrawOne(shape);
			most = std::max(most, stage.Library().WorkTriangles());
			++frames[which];
			SDL_Delay(1);
		}
		REQUIRE(stage.Library().Ready() == before + 1);
		CHECK(most > 0);
		CHECK(most <= IMPOSTOR_FRAME_TRIANGLES);
		pictures[which] = stage.Sweep(shape, 48.0f);
	}
	CHECK(frames[1] > frames[0]);
	CHECK(pictures[0] == pictures[1]);
}
