// What the upscaler decides without a device: where the jitter falls, which rows
// moved, which images a document draws small, and which methods it refuses.

#include "SceneDepth.hpp"
#include "UpscaleFrame.hpp"
#include "pipeline/PipelineCompiler.hpp"
#include "upscale/TemporalViews.hpp"

#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/render/upscale/Upscaler.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.render.upscale")
TEST_DEPENDS("engine.graph.pipelinedocument")

namespace {
	using namespace engine;
	using namespace engine::render;
	using Catch::Approx;

	graph::RenderGraph Built(const std::string &text) {
		graph::PipelineDocument document;
		core::Name offender;
		REQUIRE(graph::Read(text, document, offender) == graph::PipelineDocumentStatus::Ok);
		graph::RenderGraph graph;
		const graph::PipelineDocumentStatus built = graph::Build(document, graph, offender);
		INFO(offender.Text());
		REQUIRE(built == graph::PipelineDocumentStatus::Ok);
		return graph;
	}

	const graph::ResourceDesc *ImageOf(const graph::RenderGraph &graph, const char *name) {
		for (uint32_t value = 1; value <= graph.ResourceCount(); ++value) {
			const graph::ResourceDesc *const image = graph.FindResourceDesc(graph::ResourceId{value});
			if (image != nullptr && image->Name == core::Name(name)) return image;
		}
		return nullptr;
	}

	float ScaleOf(const graph::RenderGraph &graph, const char *name) {
		const graph::ResourceDesc *const image = ImageOf(graph, name);
		INFO(name);
		REQUIRE(image != nullptr);
		return image->ViewScale;
	}
}

TEST_CASE("a jitter covers a pixel evenly and moves the picture by what it says", "[render][upscale]") {
	CHECK(JitterPhases(1.0f) == 8);
	CHECK(JitterPhases(0.5f) == 32);
	glm::vec2 sum{0.0f};
	std::vector<int> cells(16, 0);
	for (uint32_t phase = 0; phase < 32; ++phase) {
		const glm::vec2 jitter = JitterOf(phase);
		REQUIRE(jitter.x >= -0.5f);
		REQUIRE(jitter.x < 0.5f);
		REQUIRE(jitter.y >= -0.5f);
		REQUIRE(jitter.y < 0.5f);
		sum += jitter;
		cells[int((jitter.x + 0.5f) * 4) + 4 * int((jitter.y + 0.5f) * 4)]++;
	}
	CHECK(std::abs(sum.x / 32) < 0.05f);
	CHECK(std::abs(sum.y / 32) < 0.05f);
	for (const int cell : cells)
		CHECK(cell > 0);

	const glm::mat4 projection = glm::perspectiveRH_ZO(1.0f, 1.5f, 0.1f, 500.0f);
	const glm::mat4 jittered = JitterProjection(projection, {0.25f, -0.5f}, 300, 200);
	const auto pixel = [](const glm::mat4 &matrix, glm::vec4 at) {
		const glm::vec4 clip = matrix * at;
		return glm::vec2((clip.x / clip.w * 0.5f + 0.5f) * 300, (0.5f - clip.y / clip.w * 0.5f) * 200);
	};
	for (const glm::vec4 at : {glm::vec4(0.3f, -0.2f, -2, 1), glm::vec4(-40, 30, -300, 1)}) {
		const glm::vec2 moved = pixel(jittered, at) - pixel(projection, at);
		CHECK(moved.x == Approx(0.25f).margin(0.002));
		CHECK(moved.y == Approx(-0.5f).margin(0.002));
		const glm::vec4 before = projection * at, after = jittered * at;
		CHECK(before.z == after.z);
	}
}

TEST_CASE("a cut is a jump or a turn no player makes in one frame", "[render][upscale]") {
	const core::CFrame here;
	const auto turned = [](float degrees) {
		return core::CFrame({0, 0, 0}, glm::angleAxis(glm::radians(degrees), glm::vec3(0, 1, 0)));
	};
	CHECK_FALSE(IsCameraCut(here, here));
	CHECK_FALSE(IsCameraCut(here, core::CFrame({3, 0, 0}, glm::quat(1, 0, 0, 0))));
	CHECK(IsCameraCut(here, core::CFrame({30, 0, 0}, glm::quat(1, 0, 0, 0))));
	CHECK_FALSE(IsCameraCut(here, turned(20)));
	CHECK(IsCameraCut(here, turned(120)));
}

TEST_CASE("a zoom keeps the last picture and a scope does not", "[render][upscale]") {
	const auto lens = [](float degrees) {
		return glm::perspectiveRH_ZO(glm::radians(degrees), 1.6f, 0.1f, 2000.0f);
	};
	CHECK_FALSE(IsLensCut(lens(70), lens(70)));
	// A zoom to a quarter in a fifth of a second at 60 frames, there and back, and a lens
	// that widens with speed.
	for (float degrees = 70; degrees > 18; degrees *= 0.9f) {
		INFO(degrees);
		CHECK_FALSE(IsLensCut(lens(degrees), lens(degrees * 0.9f)));
		CHECK_FALSE(IsLensCut(lens(degrees * 0.9f), lens(degrees)));
	}
	CHECK(IsLensCut(lens(70), lens(20)));
	CHECK(IsLensCut(lens(20), lens(70)));
	// Planes that move show the same picture.
	CHECK_FALSE(IsLensCut(lens(70), glm::perspectiveRH_ZO(glm::radians(70.0f), 1.6f, 0.5f, 90.0f)));

	const auto parallel = [](float high, float right = 0.0f) {
		return glm::orthoRH_ZO(
			right - high * 0.8f, right + high * 0.8f, -high * 0.5f, high * 0.5f, 0.1f, 2000.0f
		);
	};
	CHECK_FALSE(IsLensCut(parallel(20), parallel(22)));
	CHECK(IsLensCut(parallel(20), parallel(45)));
	CHECK(IsLensCut(parallel(45), parallel(20)));
	// A script's own window that slides, and one that jumps to another place.
	CHECK_FALSE(IsLensCut(parallel(20), parallel(20, 4)));
	CHECK(IsLensCut(parallel(20), parallel(20, 40)));
	// What leans a little further keeps what is near, however far the far plane lies.
	glm::mat4 leaning = parallel(20);
	leaning[2][0] = 0.01f;
	CHECK_FALSE(IsLensCut(parallel(20), leaning));
	// Another kind of projection, and one that no longer is any.
	glm::mat4 broken = lens(70);
	broken[0][0] = std::numeric_limits<float>::quiet_NaN();
	CHECK(IsLensCut(lens(70), broken));
}

TEST_CASE("a depth of the last frame is found again under planes that moved", "[render][upscale]") {
	const auto depth = [](const glm::mat4 &projection, float distance) {
		// The engine's cameras look along -Z, as the RH ones here do.
		const float ahead = projection[2][3] < 0.0f ? -distance : distance;
		const glm::vec4 clip = projection * glm::vec4(0.0f, 0.0f, ahead, 1.0f);
		return clip.z / clip.w;
	};
	// Near to far and far to near, each way of looking, and without perspective.
	const std::array pairs{
		std::pair{
			glm::perspectiveRH_ZO(1.0f, 1.5f, 0.1f, 1000.0f), glm::perspectiveRH_ZO(0.9f, 1.5f, 0.2f, 40.0f)
		},
		std::pair{
			glm::perspectiveRH_ZO(1.0f, 1.5f, 1000.0f, 0.1f), glm::perspectiveRH_ZO(0.9f, 1.5f, 40.0f, 0.2f)
		},
		std::pair{
			glm::perspectiveLH_ZO(1.0f, 1.5f, 1000.0f, 0.1f),
			glm::perspectiveLH_ZO(0.9f, 1.5f, 950.0f, 0.108f)
		},
		std::pair{
			glm::perspectiveLH_ZO(1.0f, 1.5f, 0.1f, 1000.0f),
			glm::perspectiveLH_ZO(0.9f, 1.5f, 0.108f, 950.0f)
		},
		std::pair{
			glm::orthoLH_ZO(-9.0f, 9.0f, -5.0f, 5.0f, 500.0f, 0.5f),
			glm::orthoLH_ZO(-8.0f, 8.0f, -5.0f, 5.0f, 480.0f, 0.6f)
		},
	};
	for (const auto &[before, now] : pairs) {
		const glm::vec2 under = DepthUnder(before, now);
		for (const float distance : {0.7f, 6.0f, 30.0f})
			CHECK(under.x + under.y * depth(before, distance) == Approx(depth(now, distance)).margin(2e-6));
		CHECK(DepthUnder(now, now) == glm::vec2(0.0f, 1.0f));
	}
	// As a scene stores it, where the far kilometres lie next to nought.
	const auto stored = [](const glm::mat4 &projection) { return glm::mat4(SceneDepth::Turned(projection)); };
	const glm::mat4 before = stored(glm::perspectiveRH_ZO(1.0f, 1.5f, 0.1f, 20'000.0f)),
					now = stored(glm::perspectiveRH_ZO(0.9f, 1.5f, 0.12f, 30'000.0f));
	const glm::vec2 under = DepthUnder(before, now);
	for (const float distance : {0.7f, 30.0f, 4'000.0f, 18'000.0f})
		CHECK(under.x + under.y * depth(before, distance) == Approx(depth(now, distance)).epsilon(1e-3));
}

TEST_CASE("only rows that changed since the last frame are motion", "[render][upscale]") {
	const InstanceKey first{.World = core::Name("a"), .Source = 1, .Variant = 0, .Fallback = 0};
	const InstanceKey second{.World = core::Name("a"), .Source = 2, .Variant = 0, .Fallback = 0};
	GpuInstance row{};
	row.Position = {1, 2, 3};
	row.Scale = {1, 1, 1};
	std::vector<uint32_t> pose(size_t(GPU_JOINT_WORDS) * 4, 7);
	constexpr uint32_t NONE = MotionRow::NONE;
	constexpr size_t ROW = sizeof(MotionRow) / sizeof(uint32_t);
	RowMotion motion;

	motion.Begin(false);
	CHECK_FALSE(motion.Visit(5, first, row, NONE, 0, pose));
	CHECK_FALSE(motion.Visit(9, second, row, 0, 2, pose));
	motion.End(pose);
	CHECK(motion.Words().empty());

	{
		// By how often its slot was written a row that rests is known without a visit, and
		// where it was then is still known when it moves.
		RowMotion rested;
		GpuInstance moved = row;
		moved.Position.x = 9;
		rested.Begin(false, 1);
		CHECK_FALSE(rested.Rests(5, 3));
		CHECK_FALSE(rested.Visit(5, first, row, NONE, 0, pose, nullptr, 3));
		CHECK_FALSE(rested.Visit(9, second, row, 0, 2, pose, nullptr, 1));
		rested.End(pose);
		for (int frame = 0; frame < 3; ++frame) {
			rested.Begin(true, 1);
			CHECK(rested.Rests(5, 3));
			// One with joints is always visited, and so is one nobody counts.
			CHECK_FALSE(rested.Rests(9, 1));
			CHECK_FALSE(rested.Rests(9, 0));
			CHECK_FALSE(rested.Visit(9, second, row, 0, 2, pose, nullptr, 1));
			rested.End(pose);
		}
		rested.Begin(true, 1);
		CHECK_FALSE(rested.Rests(5, 4));
		CHECK(rested.Visit(5, first, moved, NONE, 0, pose, nullptr, 4));
		rested.End(pose);
		REQUIRE(rested.Moved() == 1);
		MotionRow was;
		std::memcpy(static_cast<void *>(&was), &rested.Words()[rested.Words()[6]], sizeof(was));
		CHECK(was.Position == row.Position);
		// It stands again, and then in a table whose slots may hold others.
		rested.Begin(true, 1);
		CHECK(rested.Rests(5, 4));
		rested.End(pose);
		rested.Begin(true, 2);
		CHECK_FALSE(rested.Rests(5, 4));
		CHECK_FALSE(rested.Visit(5, first, moved, NONE, 0, pose, nullptr, 4));
		rested.End(pose);
	}

	// Nothing changed.
	motion.Begin(true);
	CHECK_FALSE(motion.Visit(5, first, row, NONE, 0, pose));
	CHECK_FALSE(motion.Visit(9, second, row, 0, 2, pose));
	motion.End(pose);
	CHECK(motion.Moved() == 0);

	// One walks and the other bends, its joints now further along the buffer.
	GpuInstance walked = row;
	walked.Position.x = 4;
	std::vector<uint32_t> bent = pose;
	bent[size_t(GPU_JOINT_WORDS) * 2 + 1] = 8;
	motion.Begin(true);
	CHECK(motion.Visit(5, first, walked, NONE, 0, bent));
	CHECK(motion.Visit(9, second, row, 2, 2, bent));
	motion.End(bent);
	CHECK(motion.Moved() == 2);
	const std::span<const uint32_t> words = motion.Words();
	REQUIRE(words.size() == 8 + 5 + 2 * ROW + pose.size());
	CHECK(words[0] == 5);
	CHECK(words[1] == 5);
	CHECK(words[2] == 8);
	CHECK(words[4] == 0);
	CHECK(words[8] == 0);
	CHECK(words[9] == NONE);
	CHECK(words[12] == 1);
	const auto rowAt = [](std::span<const uint32_t> packed, uint32_t row) {
		MotionRow kept;
		std::memcpy(static_cast<void *>(&kept), &packed[packed[6] + row * ROW], sizeof(kept));
		return kept;
	};
	MotionRow kept = rowAt(words, 0);
	CHECK(kept.Position == row.Position);
	CHECK(kept.Joints == NONE);
	kept = rowAt(words, 1);
	CHECK(kept.Joints == 0);
	CHECK(words[words[7] + GPU_JOINT_WORDS * 2 + 1] == 7);

	// A slot taken over by another row, and one that was not drawn last frame.
	motion.Begin(true);
	CHECK_FALSE(motion.Visit(5, second, row, NONE, 0, bent));
	motion.End(bent);
	motion.Begin(true);
	CHECK_FALSE(motion.Visit(9, second, walked, 2, 2, bent));
	motion.End(bent);

	// What was put elsewhere by a cut is another thing, bones and all, and is
	// followed again from there.
	InstanceKey elsewhere = second;
	elsewhere.Cuts = 1;
	motion.Begin(true);
	CHECK_FALSE(motion.Visit(9, elsewhere, row, 0, 2, pose));
	motion.End(pose);
	motion.Begin(true);
	CHECK(motion.Visit(9, elsewhere, walked, 2, 2, bent));
	motion.End(bent);
	motion.Begin(true);
	CHECK_FALSE(motion.Visit(9, second, walked, 2, 2, bent));
	motion.End(bent);

	// A deformed row always counts, and points at last frame's record.
	constexpr uint32_t DEFORMED = 0x80000000u;
	motion.Begin(true);
	CHECK_FALSE(motion.Visit(9, second, walked, DEFORMED | 3, 0, bent));
	motion.End(bent);
	CHECK(motion.DrewDeformed());
	motion.Begin(true);
	CHECK(motion.Visit(9, second, walked, DEFORMED | 6, 0, bent));
	motion.End(bent);
	kept = rowAt(motion.Words(), 0);
	CHECK(kept.Deformed == 3);

	// A row whose surface has a `Vertex` of its own always counts from its second frame
	// on, with what that read last frame behind the joints. Two alike share it.
	VertexValues read;
	read.View.x = 1.0f;
	const auto visitBoth = [&](const VertexValues *values, bool keep = true) {
		motion.Begin(keep);
		const bool one = motion.Visit(5, first, row, NONE, 0, pose, values);
		const bool other = motion.Visit(9, second, row, NONE, 0, pose, values);
		CHECK(one == other);
		motion.End(pose);
		return one;
	};
	CHECK_FALSE(visitBoth(&read, false));
	read.View.x = 2.0f;
	read.Parameters[3].w = 5.0f;
	CHECK(visitBoth(&read));
	kept = rowAt(motion.Words(), 1);
	CHECK(kept.Values == rowAt(motion.Words(), 0).Values);
	REQUIRE(motion.Words().size() == kept.Values + sizeof(VertexValues) / sizeof(uint32_t));
	VertexValues before;
	std::memcpy(static_cast<void *>(&before), &motion.Words()[kept.Values], sizeof(before));
	CHECK(before.View.x == 1.0f);
	CHECK(before.Parameters[3].w == 0.0f);
	// Without one it stands still again.
	CHECK_FALSE(visitBoth(nullptr));
	CHECK_FALSE(visitBoth(nullptr));

	// A frame that keeps nothing compares with nothing.
	motion.Begin(false);
	CHECK_FALSE(motion.Visit(9, second, row, NONE, 0, bent));
	motion.End(bent);
	CHECK(motion.Moved() == 0);
}

TEST_CASE("a level of a part was where the part's own frame had it", "[render][upscale][lod]") {
	const InstanceKey key{.World = core::Name("a"), .Source = 1, .Variant = 0, .Fallback = 0};
	constexpr uint32_t NONE = MotionRow::NONE;
	const auto mesh = [](core::Vector3 centre, core::Vector3 extent) {
		MeshEntry entry;
		entry.Centre = centre;
		entry.Extent = extent;
		return entry;
	};
	const MeshEntry base = mesh({2, 0, -1}, {4, 1, 8}), level = mesh({-5, 7, 2}, {2, 6, 1});
	const auto partAt = [](core::Vector3 at, float turn, core::Vector3 half) {
		scene::DrawInstance part;
		part.Frame = core::CFrame(at, glm::angleAxis(turn, glm::normalize(glm::vec3(1, 2, 3))));
		part.HalfExtent = half;
		return part;
	};
	const scene::DrawInstance was = partAt({8, -3, 20}, 0.4f, {2, 3, 4});
	const scene::DrawInstance now = partAt({9, -2, 18}, 0.7f, {2.5f, 2, 5});
	// The picture of a ladder's end, turned to an eye that looks along the X axis.
	const MeshEntry plane = mesh({0, 0, 0}, {1, 0, 1});
	const auto facing = [](scene::DrawInstance part) {
		part.Frame = core::CFrame(part.Frame.Position, glm::angleAxis(1.2f, glm::vec3(0, 1, 0)));
		part.HalfExtent.Z = part.HalfExtent.Y;
		return part;
	};
	std::vector<uint32_t> pose(size_t(GPU_JOINT_WORDS) * 2, 7);
	RowMotion motion;
	motion.Begin(false);
	motion.Visit(3, key, ToGpu(was, base), 0, 1, pose);
	motion.End(pose);
	motion.Begin(true);
	const GpuInstance row = ToGpu(now, base), drawn = ToGpu(now, level);
	REQUIRE(motion.Visit(3, key, row, 0, 1, pose));
	motion.Follow(20, row, drawn, true, false);
	motion.Follow(22, row, ToGpu(facing(now), plane), false, true);
	motion.End(pose);
	const std::span<const uint32_t> words = motion.Words();
	const auto rowOf = [&](uint32_t table, uint32_t slot) {
		MotionRow kept;
		const uint32_t index = words[words[table + 2] + slot - words[table]];
		REQUIRE(index != NONE);
		std::memcpy(
			static_cast<void *>(&kept),
			&words[words[6] + index * (sizeof(MotionRow) / sizeof(uint32_t))],
			sizeof(kept)
		);
		return kept;
	};
	constexpr auto LEVELS = static_cast<uint32_t>(MotionTable::LevelPlan);
	CHECK(words[LEVELS] == 20);
	CHECK(words[LEVELS + 1] == 3);
	CHECK(words[words[LEVELS + 2] + 1] == NONE);
	CHECK(rowOf(0, 3).Position == ToGpu(was, base).Position);
	const MotionRow kept = rowOf(LEVELS, 20);
	const GpuInstance before = ToGpu(was, level);
	CHECK(kept.Joints == 0);
	const glm::quat turn = UnpackRotation(kept.Rotation), wanted = UnpackRotation(before.Rotation);
	CHECK(std::abs(glm::dot(turn, wanted)) == Approx(1.0f).margin(1e-6));
	for (int axis = 0; axis < 3; ++axis) {
		INFO("axis " << axis);
		CHECK(kept.Position[axis] == Approx(before.Position[axis]).margin(1e-4));
		CHECK(kept.Scale[axis] == Approx(before.Scale[axis]).margin(1e-5));
	}
	// A picture that faces the eye moves and grows with the part and does not turn.
	const MotionRow picture = rowOf(LEVELS, 22);
	CHECK(picture.Joints == NONE);
	const GpuInstance shown = ToGpu(facing(was), plane);
	CHECK(std::memcmp(&picture.Rotation, &shown.Rotation, sizeof(PackedRotation)) == 0);
	for (int axis = 0; axis < 3; ++axis) {
		INFO("axis " << axis);
		CHECK(picture.Position[axis] == Approx(shown.Position[axis]).margin(1e-4));
		CHECK(picture.Scale[axis] == Approx(shown.Scale[axis]).margin(1e-5));
	}

	// Without last frame's joints a bent level is left to the camera's motion.
	motion.Begin(true);
	const GpuInstance next = ToGpu(was, base);
	REQUIRE(motion.Visit(3, key, next, NONE, 0, pose));
	motion.Follow(20, next, ToGpu(was, level), true, false);
	motion.End(pose);
	CHECK(motion.Words()[LEVELS + 1] == 0);
}

TEST_CASE("a document with an upscale draws its scene small and the rest whole", "[render][upscale]") {
	graph::RegisterRenderNodeKinds();
	const PipelineCompilation compiled =
		CompilePipeline(core::Name("upscaled"), Built(test::UpscaledFrame("temporal", 0.5f)), nullptr, {});
	INFO(compiled.Failure.Reason << " at " << compiled.Failure.Offender.Text());
	REQUIRE(compiled.Package);
	const InstalledPipeline &pipeline = *compiled.Package;
	CHECK(pipeline.Upscale.Temporal);
	CHECK(pipeline.Upscale.History);
	CHECK(pipeline.Upscale.Scale == 0.5f);
	for (const char *small :
		 {"albedo", "depth", "linear-depth", "lit", "volume-lit", "wormholed", "velocity"})
		CHECK(ScaleOf(pipeline.Graph, small) == 0.5f);
	for (const char *whole : {"upscaled", "tonemapped", "composed-image"})
		CHECK(ScaleOf(pipeline.Graph, whole) == 1.0f);
	uint32_t width = 0, height = 0;
	ImageOf(pipeline.Graph, "depth")->Resolve(1281, 721, width, height);
	CHECK(width == graph::ScaledExtent(1281, 0.5f));
	CHECK(height == graph::ScaledExtent(721, 0.5f));

	// One that enlarges a frame by itself leaves the motion it is wired to unfound,
	// unless something else reads it.
	const std::string alone = test::UpscaledFrame("fsr1", 0.5f);
	const PipelineCompilation single = CompilePipeline(core::Name("single"), Built(alone), nullptr, {});
	REQUIRE(single.Package);
	CHECK(single.Package->Upscale.Scale == 0.5f);
	CHECK_FALSE(single.Package->Upscale.Velocity);
	CHECK_FALSE(single.Package->Upscale.History);
	const PipelineCompilation watched = CompilePipeline(
		core::Name("watched"),
		Built(alone + "node \"look\" \"capture\" frame\nreads \"velocity\" \"source\"\n"),
		nullptr,
		{}
	);
	REQUIRE(watched.Package);
	CHECK(watched.Package->Upscale.Velocity);
	CHECK(watched.Package->Upscale.History);

	// The default frame is drawn at one size and remembers nothing.
	const PipelineCompilation plain =
		CompilePipeline(core::Name("plain"), Built(graph::Write(graph::DefaultPbrDocument())), nullptr, {});
	REQUIRE(plain.Package);
	CHECK_FALSE(plain.Package->Upscale.History);
	CHECK(plain.Package->Upscale.Scale == 1.0f);
	CHECK(ScaleOf(plain.Package->Graph, "depth") == 1.0f);
}

TEST_CASE("the network draws half of each side whatever its node says", "[render][upscale]") {
	graph::RegisterRenderNodeKinds();
	for (const float said : {0.33f, 0.5f, 0.667f, 1.0f}) {
		const PipelineCompilation compiled =
			CompilePipeline(core::Name("m"), Built(test::UpscaledFrame("neural", said)), nullptr, {});
		REQUIRE(compiled.Package);
		CHECK(compiled.Package->Upscale.Scale == 0.5f);
		CHECK(compiled.Package->Upscale.Temporal);
		CHECK(ScaleOf(compiled.Package->Graph, "depth") == 0.5f);
	}
}

TEST_CASE("without an upscaler a view is drawn at its own size", "[render][upscale]") {
	graph::RegisterRenderNodeKinds();
	const PipelineCompilation compiled =
		CompilePipeline(core::Name("m"), Built(test::UpscaledFrame("none", 0.5f)), nullptr, {});
	REQUIRE(compiled.Package);
	CHECK(compiled.Package->Upscale.Method == UpscaleMethod::None);
	CHECK(compiled.Package->Upscale.Scale == 1.0f);
	CHECK_FALSE(compiled.Package->Upscale.Temporal);
	// Its images are still told apart from what follows, and are as long as the view's.
	const float scale = ScaleOf(compiled.Package->Graph, "depth");
	CHECK(scale != 1.0f);
	CHECK(ScaleOf(compiled.Package->Graph, "tonemapped") == 1.0f);
	for (const uint32_t extent : {1u, 2u, 1079u, 2160u, 16384u})
		CHECK(graph::ScaledExtent(extent, scale) == extent);
}

TEST_CASE("an upscaler the engine cannot host is refused with the reason", "[render][upscale]") {
	graph::RegisterRenderNodeKinds();
	for (const UpscaleMethod method : UpscaleMethods()) {
		UpscaleMethod parsed{};
		REQUIRE(ParseUpscaleMethod(Describe(method), parsed));
		CHECK(parsed == method);
		const std::string why = WhyUpscalerUnavailable(method);
		const PipelineCompilation compiled =
			CompilePipeline(core::Name("m"), Built(test::UpscaledFrame(Describe(method), 0.6f)), nullptr, {});
		INFO(Describe(method));
		CHECK(why.empty() == bool(compiled.Package));
		if (!why.empty()) CHECK(compiled.Failure.Reason.find(why) != std::string::npos);
	}
	CHECK_FALSE(WhyUpscalerUnavailable(UpscaleMethod::Xess).empty());
	UpscaleMethod parsed{};
	CHECK_FALSE(ParseUpscaleMethod("fsr9", parsed));
	CHECK_FALSE(
		CompilePipeline(core::Name("m"), Built(test::UpscaledFrame("fsr9", 0.6f)), nullptr, {}).Package
	);
}
