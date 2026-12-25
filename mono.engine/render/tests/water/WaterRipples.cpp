// `water-micro-normal.glsl` on a real device: what the wind does to the ripples, what
// is left of them far off and when the clock wraps, and the picture a lake makes of them.
// And that foam has no edge where the cells of its noise meet.

#include "../RenderFixture.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/msl/Translate.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/render/water/Water.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/SourceRoot.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/water/WaterStep.hpp>

#include <SDL3/SDL_gpu.h>
#include <catch2/catch_approx.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <memory>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.render.water-ripples")
TEST_DEPENDS("engine.render.water")

namespace {
	using namespace engine;
	using namespace engine::render;

	constexpr uint32_t PLACES = 4096;

	struct RippleUniforms {
		// The wind and the current, in metres a second over X and Z.
		glm::vec4 Moving{};
		// Rain, seconds, the footprint of a pixel and the strength.
		glm::vec4 Setup{0, 0, 0.005f, 1};
		// Metres every place is moved along a channel that runs along X and across it, and
		// how deep it is, 0 for open water.
		glm::vec4 Channel{};
	};

	std::string ShaderText(const char *name) {
		const auto path = engine::testing::SourceRoot() / "mono.engine/resources/shaders" / name;
		std::ifstream file(path, std::ios::binary);
		REQUIRE(file.good());
		return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
	}

	// The text of a shader with the text of each include in its place, once.
	std::string Joined(const char *name, std::vector<std::string> &seen) {
		std::istringstream lines(ShaderText(name));
		std::string text, line;
		while (std::getline(lines, line)) {
			constexpr std::string_view INCLUDE = "#include \"";
			if (!line.starts_with(INCLUDE)) {
				text += line + "\n";
				continue;
			}
			const std::string other = line.substr(INCLUDE.size(), line.rfind('"') - INCLUDE.size());
			if (std::ranges::find(seen, other) != seen.end()) continue;
			seen.push_back(other);
			text += Joined(other.c_str(), seen);
		}
		return text;
	}

	// The text of one function of a shader, `opening` being how it starts.
	std::string FunctionOf(const char *name, std::string_view opening) {
		const std::string text = ShaderText(name);
		const size_t from = text.find(opening), to = text.find("\n}\n", from);
		REQUIRE(from != std::string::npos);
		REQUIRE(to != std::string::npos);
		return text.substr(from, to + 3 - from);
	}

	std::string ProbeSource(std::initializer_list<const char *> shaders, const std::string &rest) {
		std::string source = R"(#version 450
layout(local_size_x = 64) in;
layout(std430, set = 1, binding = 0) writeonly buffer Results { vec4 Values[]; } results;
layout(set = 2, binding = 0) uniform Inputs { vec4 Moving; vec4 Setup; vec4 Channel; } inputs;
)";
		std::vector<std::string> seen;
		for (const char *shader : shaders)
			source += Joined(shader, seen);
		return source + rest;
	}

	// The normal and the slope a pixel cannot show in w, at 64 by 64 places over 240 m of
	// flat water.
	constexpr const char *RIPPLE_MAIN = R"(
void main() {
	uint index = gl_GlobalInvocationID.x;
	vec3 place = vec3(float(index % 64u), 0.0, float(index / 64u)) * 3.77 - vec3(120.0, 0.0, 120.0);
	vec3 channel = inputs.Channel.z > 0.0 ? vec3(place.xz + inputs.Channel.xy, inputs.Channel.z) : vec3(0.0);
	results.Values[index] = vec4(
		WaterMicroNormal(place, vec3(0.0, 1.0, 0.0), inputs.Moving.zw, channel, inputs.Moving.xy,
			inputs.Setup.x, inputs.Setup.y, inputs.Setup.z, inputs.Setup.w),
		WaterMicroSpread(place.xz, inputs.Moving.zw, channel, inputs.Moving.xy, inputs.Setup.y,
			inputs.Setup.z, inputs.Setup.w));
}
)";

	// How much the lace, the foam a current carries and the bare noise differ between two
	// places a hair apart, one on either side of a line between two cells of noise, and how
	// strong the carried foam is there. `Moving` has the cells a metre and the seconds. Every
	// other line runs across.
	constexpr const char *FOAM_MAIN = R"(
void main() {
	uint index = gl_GlobalInvocationID.x;
	float line = (float(index % 64u) - 32.0) / inputs.Moving.x, along = float(index / 64u) * 0.3711 - 11.3;
	bool across = (index & 1u) != 0u;
	vec2 place = across ? vec2(along, line) : vec2(line, along);
	vec2 hair = across ? vec2(0.0, 2e-5) : vec2(2e-5, 0.0);
	float grain = Carried(place - hair, vec2(0.0), 2.2), deep = inputs.Moving.y;
	results.Values[index] = vec4(
		abs(WaterLace(place - hair, 0.5, 0.002) - WaterLace(place + hair, 0.5, 0.002)),
		abs(grain - Carried(place + hair, vec2(0.0), 2.2)),
		abs(LookNoise(vec3(place - hair, deep)) - LookNoise(vec3(place + hair, deep))), grain);
}
)";

	SDL_GPUComputePipeline *RipplePipeline(SDL_GPUDevice *device, const std::string &source) {
		const auto formats = SDL_GetGPUShaderFormats(device);
		if (!(formats & (SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_MSL)))
			SKIP("the ripple probe needs SPIR-V or translated MSL");
		ShaderCompiler compiler;
		const auto compiled = compiler.Compile(source, ShaderStage::Compute, "ripple-probe.comp");
		INFO(compiled.Error);
		REQUIRE_FALSE(compiled.Failed);
		SDL_GPUComputePipelineCreateInfo info{};
		std::string metal;
		if (formats & SDL_GPU_SHADERFORMAT_SPIRV) {
			info.code = reinterpret_cast<const Uint8 *>(compiled.SpirV.data());
			info.code_size = compiled.SpirV.size() * sizeof(uint32_t);
			info.entrypoint = "main";
			info.format = SDL_GPU_SHADERFORMAT_SPIRV;
		} else {
			auto translated = msl::Translate(compiled.SpirV);
			INFO(translated.Error);
			REQUIRE_FALSE(translated.Failed);
			metal = std::move(translated.Source);
			info.code = reinterpret_cast<const Uint8 *>(metal.data());
			info.code_size = metal.size();
			info.entrypoint = msl::ENTRY_POINT;
			info.format = SDL_GPU_SHADERFORMAT_MSL;
		}
		info.num_readwrite_storage_buffers = 1;
		info.num_uniform_buffers = 1;
		info.threadcount_x = 64;
		info.threadcount_y = info.threadcount_z = 1;
		return SDL_CreateGPUComputePipeline(device, &info);
	}

	std::vector<glm::vec4>
	ProbeRipples(SDL_GPUDevice *device, SDL_GPUComputePipeline *pipeline, const RippleUniforms &uniforms) {
		constexpr uint32_t BYTES = PLACES * sizeof(glm::vec4);
		SDL_GPUBufferCreateInfo bufferInfo{};
		bufferInfo.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
		bufferInfo.size = BYTES;
		const auto releaseBuffer = [device](SDL_GPUBuffer *buffer) { gpu::ReleaseBuffer(device, buffer); };
		std::unique_ptr<SDL_GPUBuffer, decltype(releaseBuffer)> rows(
			gpu::CreateBuffer(device, &bufferInfo), releaseBuffer
		);
		SDL_GPUTransferBufferCreateInfo transferInfo{};
		transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
		transferInfo.size = BYTES;
		const auto releaseTransfer = [device](SDL_GPUTransferBuffer *buffer) {
			gpu::ReleaseTransferBuffer(device, buffer);
		};
		std::unique_ptr<SDL_GPUTransferBuffer, decltype(releaseTransfer)> download(
			gpu::CreateTransferBuffer(device, &transferInfo), releaseTransfer
		);
		REQUIRE(rows);
		REQUIRE(download);
		SDL_GPUCommandBuffer *command = SDL_AcquireGPUCommandBuffer(device);
		REQUIRE(command != nullptr);
		const SDL_GPUStorageBufferReadWriteBinding written{rows.get(), false, 0, 0, 0};
		SDL_GPUComputePass *pass = SDL_BeginGPUComputePass(command, nullptr, 0, &written, 1);
		REQUIRE(pass != nullptr);
		SDL_BindGPUComputePipeline(pass, pipeline);
		SDL_PushGPUComputeUniformData(command, 0, &uniforms, sizeof(uniforms));
		SDL_DispatchGPUCompute(pass, PLACES / 64, 1, 1);
		SDL_EndGPUComputePass(pass);
		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
		REQUIRE(copy != nullptr);
		const SDL_GPUBufferRegion source{rows.get(), 0, BYTES};
		const SDL_GPUTransferBufferLocation destination{download.get(), 0};
		SDL_DownloadFromGPUBuffer(copy, &source, &destination);
		SDL_EndGPUCopyPass(copy);
		const auto releaseFence = [device](SDL_GPUFence *fence) { SDL_ReleaseGPUFence(device, fence); };
		std::unique_ptr<SDL_GPUFence, decltype(releaseFence)> fence(
			SDL_SubmitGPUCommandBufferAndAcquireFence(command), releaseFence
		);
		REQUIRE(fence);
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
		while (!SDL_QueryGPUFence(device, fence.get()) && std::chrono::steady_clock::now() < deadline)
			SDL_Delay(1);
		REQUIRE(SDL_QueryGPUFence(device, fence.get()));
		const void *mapped = SDL_MapGPUTransferBuffer(device, download.get(), false);
		REQUIRE(mapped != nullptr);
		std::vector<glm::vec4> found(PLACES);
		std::memcpy(found.data(), mapped, BYTES);
		SDL_UnmapGPUTransferBuffer(device, download.get());
		return found;
	}
}

TEST_CASE("foam has no edge where two cells of its noise meet", "[render][gpu][water][.]") {
	test::FixtureDevice fixture;
	fixture.Initialise();
	if (!fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	auto *device = static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device);
	const auto release = [device](SDL_GPUComputePipeline *made) {
		SDL_ReleaseGPUComputePipeline(device, made);
	};
	std::string carried = FunctionOf("water-lighting.glsl", "float Carried(");
	constexpr std::string_view CLOCK = "view.Row.Eye.w";
	for (size_t at = carried.find(CLOCK); at != std::string::npos; at = carried.find(CLOCK))
		carried.replace(at, CLOCK.size(), "inputs.Moving.y");
	const std::string source =
		ProbeSource({"engine-noise.glsl", "rain-common.glsl", "water-lace.glsl"}, carried + FOAM_MAIN);
	std::unique_ptr<SDL_GPUComputePipeline, decltype(release)> pipeline(
		RipplePipeline(device, source), release
	);
	INFO(SDL_GetError());
	REQUIRE(pipeline);
	// The cells a metre of every noise in the lace, the carried foam and the lumps of a front.
	for (const float cells : {0.8f, 1.0f, 2.2f, 2.3f, 2.9f, 3.1f, 5.94f, 6.0f, 11.0f, 31.0f}) {
		glm::vec4 most{};
		float least = 1;
		for (const float seconds : {0.4f, 7.9f, 1020.7f})
			for (const glm::vec4 &row :
				 ProbeRipples(device, pipeline.get(), {{cells, seconds, 0, 0}, {}, {}})) {
				most = glm::max(most, row);
				least = std::min(least, row.w);
			}
		INFO(
			cells << " cells a metre: lace " << most.x << ", carried " << most.y << ", bare noise " << most.z
		);
		CHECK(most.x < 0.03f);
		CHECK(most.y < 0.01f);
		CHECK(most.z < 0.01f);
		// The pattern is there at all.
		CHECK(least < 0.35f);
		CHECK(most.w > 0.65f);
	}
}

TEST_CASE("ripples follow the wind, wrap with the clock and fade into roughness", "[render][gpu][water][.]") {
	test::FixtureDevice fixture;
	fixture.Initialise();
	if (!fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	auto *device = static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device);
	const auto release = [device](SDL_GPUComputePipeline *made) {
		SDL_ReleaseGPUComputePipeline(device, made);
	};
	std::unique_ptr<SDL_GPUComputePipeline, decltype(release)> pipeline(
		RipplePipeline(device, ProbeSource({"water-micro-normal.glsl"}, RIPPLE_MAIN)), release
	);
	INFO(SDL_GetError());
	REQUIRE(pipeline);
	const auto probe = [&](glm::vec4 moving, glm::vec4 setup, glm::vec4 channel = {}) {
		return ProbeRipples(device, pipeline.get(), {moving, setup, channel});
	};
	// Mean square slopes: along X, along Z, and those a pixel cannot show.
	const auto slopes = [](const std::vector<glm::vec4> &rows) {
		glm::dvec3 sum{};
		for (const glm::vec4 &row : rows) {
			const glm::dvec3 slope{row.x / row.y, row.z / row.y, row.w};
			sum += slope * slope;
		}
		return sum / double(rows.size());
	};
	// The largest difference between two of the same places.
	const auto apart = [](const std::vector<glm::vec4> &a, const std::vector<glm::vec4> &b) {
		float most = 0;
		for (size_t index = 0; index < a.size(); ++index)
			most = std::max(most, glm::length(a[index] - b[index]));
		return most;
	};

	// Without wind, current or rain the surface is a mirror at every distance.
	for (const float footprint : {0.005f, 0.3f, 4.0f}) {
		const glm::dvec3 still = slopes(probe({}, {0, 77, footprint, 1}));
		CHECK(still.x + still.y + still.z < 1e-12);
	}

	// More wind is rougher, and most of it runs along the wind.
	double before = 0;
	for (const float speed : {4.0f, 8.0f, 14.0f}) {
		const glm::dvec3 near = slopes(probe({speed, 0, 0, 0}, {0, 77, 0.005f, 1}));
		INFO(speed << " m/s: " << near.x << " along, " << near.y << " across, " << near.z << " hidden");
		CHECK(near.x > near.y * 1.15);
		const glm::dvec3 turned = slopes(probe({0, speed, 0, 0}, {0, 77, 0.005f, 1}));
		CHECK(turned.y > turned.x * 1.15);
		const double total = near.x + near.y + near.z;
		CHECK(total > before * 1.2);
		before = total;
		// What a pixel stops showing goes into the spread, so the water is as rough far
		// off as it is close by, and past the longest ripple all of it is there.
		for (const float footprint : {0.02f, 0.05f, 0.12f, 0.3f, 1.0f, 4.0f}) {
			INFO("at " << footprint << " m a pixel");
			const glm::dvec3 far = slopes(probe({speed, 0, 0, 0}, {0, 77, footprint, 1}));
			CHECK(far.x + far.y + far.z == Catch::Approx(total).epsilon(0.05));
			if (footprint > 0.45f) CHECK(far.x + far.y == 0);
		}
		// Half the strength is half the slope.
		const glm::dvec3 half = slopes(probe({speed, 0, 0, 0}, {0, 77, 0.005f, 0.5f}));
		CHECK(half.x + half.y + half.z == Catch::Approx(total * 0.25).epsilon(0.02));
	}

	// The clock starts over at 1024 s, with wind, a current and rain.
	for (const glm::vec4 moving : {glm::vec4{9, 3, 0, 0}, glm::vec4{6, -5, 1.5f, 0.4f}}) {
		const auto at = [&](float seconds) { return probe(moving, {0.8f, seconds, 0.005f, 1}); };
		const auto start = at(0);
		const float wrapped = apart(start, at(1024));
		// A frame apart, as the bound for what no eye can find.
		const float frame = apart(start, at(1.0f / 60.0f));
		const float later = apart(start, at(0.4f));
		INFO("over the wrap " << wrapped << ", over a frame " << frame << ", over 0.4 s " << later);
		CHECK(wrapped < frame * 0.1f);
		CHECK(later > frame);
	}

	// A creek stirs itself: the faster and shallower the rougher, and a deep slow river
	// next to not at all.
	const auto channel = [&](float speed, float depth, float footprint = 0.002f) {
		const glm::dvec3 found = slopes(probe({0, 0, speed, 0}, {0, 77, footprint, 1}, {0, 0, depth, 0}));
		INFO(speed << " m/s in " << depth << " m: " << found.x << ", " << found.y << ", " << found.z);
		return found.x + found.y + found.z;
	};
	const double creek = channel(1.0f, 0.2f), pool = channel(0.4f, 0.6f), deep = channel(0.3f, 4.0f);
	CAPTURE(creek, pool, deep);
	CHECK(creek > pool * 2.0);
	CHECK(pool > deep);
	CHECK(deep < 0.001);
	// As rough from far off, where no wave of it is left to see.
	for (const float footprint : {0.05f, 0.3f, 2.0f})
		CHECK(channel(1.0f, 0.2f, footprint) == Catch::Approx(creek).epsilon(0.12));

	const auto run = [&](float along, float across, float seconds, glm::vec4 moving = {0, 0, 1.2f, 0}) {
		return probe(moving, {0, seconds, 0.002f, 1}, {along, across, 0.25f, 0});
	};
	const auto here = run(0, 0, 0);
	// The metres along it start over at 1024, and the clock too, and neither shows.
	const float step = apart(here, run(0.002f, 0, 0)), frame = apart(here, run(0, 0, 1.0f / 60.0f));
	CAPTURE(step, frame);
	CHECK(apart(here, run(1024, 0, 0)) < step * 0.1f);
	CHECK(apart(here, run(0, 0, 1024)) < frame * 0.1f);
	// Nowhere is there an edge: two millimetres on it is the same water, also over the
	// seams between its patches, and a current a little faster is a little different.
	CHECK(step < 0.05f);
	CHECK(apart(here, run(0, 0.002f, 0)) < 0.05f);
	CHECK(apart(here, run(0, 0, 0, {0, 0, 1.201f, 0})) < 0.02f);
}

TEST_CASE("a lake shows its wind and one unbroken path of sun", "[render][gpu][water][.]") {
	constexpr uint32_t WIDTH = 640, HEIGHT = 360;
	const core::Name world("water-ripples-world"), name("water-ripples");
	test::FixtureDevice device;
	device.Initialise();
	graph::RenderGraph graph;
	core::Name offender;
	REQUIRE(graph::Build(graph::DefaultPbrDocument(), graph, offender) == graph::PipelineDocumentStatus::Ok);
	REQUIRE(device.Render.SetPipeline(name, graph));
	ecs::Store store("water-ripples");
	scene::RegisterSceneClasses();
	water::RegisterWaterTypes();
	const ecs::Entity lake = store.CreateInstance(scene::WaterBodyClass(), "Lake");
	auto *body = store.GetMutable<scene::WaterBody>(lake);
	body->Shape = scene::WaterShape::Rectangle;
	body->Size = {800, 20, 800};
	REQUIRE(store.SetParent(lake, scene::InstallServices(store)));

	SceneTarget target{WIDTH, HEIGHT};
	OverlayImage overlay;
	View view;
	view.World = 735;
	view.WorldName = world;
	view.Pipeline = name;
	view.Target = &target;
	view.Camera.FarPlane = 1000;
	// Eyes 1.7 m over the lake, looking to a sun 24 degrees up.
	view.CameraFrame = core::CFrame::LookAt({0, 1.7f, 0}, {0, 0.2f, -10});
	view.OverrideLighting = true;
	view.Lighting.Direct = {1.6f, 1.5f, 1.3f};
	view.Lighting.Direction = core::Vector3{0, -0.41f, 0.91f}.Unit();
	view.Lighting.Ambient = view.Lighting.OutdoorAmbient = {0.25f, 0.27f, 0.3f};

	uint32_t ticks = 0;
	const auto take = [&](float wind, float seconds, const std::string &label) {
		auto *waves = store.GetMutable<scene::WaterWaves>(lake);
		// Only a wind sea has a wind of its own. Ten metres of open water cannot raise
		// waves of 80 m and longer, so the ripples are all there is.
		waves->Model = scene::WaterWaveModel::WindSea;
		waves->Fetch = 0.01f;
		waves->Length = 2000;
		waves->WindSpeed = wind;
		++ticks;
		store.AdvanceTick(seconds / float(ticks));
		// Drawn at the tick itself, not on the way to it.
		store.SetFrame(0, 1);
		view.Damage = {.Scene = true, .Objects = true, .Environment = true};
		SyncWater(device.Render, store, world);
		for (int frame = 0; frame < 3; ++frame)
			REQUIRE(device.Render.Render({&view, 1}, overlay, nullptr, false).Submitted);
		REQUIRE(SDL_WaitForGPUIdle(static_cast<SDL_GPUDevice *>(device.Render.Backend().Device)));
		device.Render.PumpCompute();
		auto image = test::CaptureSlot(device.Render, view.Slot, WIDTH, HEIGHT);
		// Set to a folder, each picture is kept there to look at.
		if (const char *folder = std::getenv("MONO_WATER_IMAGES"))
			test::WriteImagePreview(std::filesystem::path(folder) / (label + ".ppm"), image.View());
		return image;
	};
	const auto bright = [](const test::CapturedImage &image, uint32_t x, uint32_t y) {
		const std::byte *pixel = image.Bytes.data() + y * image.RowStrideBytes + x * 4;
		return std::to_integer<int>(pixel[0]) + std::to_integer<int>(pixel[1]) +
			   std::to_integer<int>(pixel[2]);
	};
	// Mean difference of two pictures below the horizon, a byte a channel at most.
	const auto apart = [&](const test::CapturedImage &a, const test::CapturedImage &b) {
		double sum = 0;
		for (uint32_t y = HEIGHT / 2; y < HEIGHT; ++y)
			for (uint32_t x = 0; x < WIDTH; ++x)
				sum += std::abs(bright(a, x, y) - bright(b, x, y));
		return sum / (WIDTH * HEIGHT * 1.5);
	};

	const auto still = take(0, 10, "ripples-still");
	const auto light = take(5, 10, "ripples-light");
	const auto strong = take(14, 10, "ripples-strong");
	CHECK(apart(still, take(0, 20, "ripples-still-later")) < 0.05);
	CHECK(apart(still, light) > 0.5);
	CHECK(apart(light, strong) > 0.5);
	CHECK(apart(strong, take(14, 10.5f, "ripples-strong-later")) > 0.5);
	// The picture at the end of the clock is the one it starts with.
	CHECK(apart(take(14, 1024, "ripples-wrap-start"), take(14, 2048, "ripples-wrap-end")) < 0.05);

	// The sun's path runs from the horizon to the feet with no dark gap: no few rows of
	// it are half as dark as the brightest, and all are brighter than the water beside.
	for (const auto *image : {&light, &strong}) {
		double darkest = 1e9, brightest = 0;
		for (uint32_t top = HEIGHT * 2 / 5; top + 12 <= HEIGHT * 3 / 4; top += 12) {
			double under = 0, beside = 0;
			for (uint32_t y = top; y < top + 12; ++y)
				for (uint32_t x = 0; x < WIDTH / 16; ++x) {
					under += bright(*image, WIDTH / 2 - WIDTH / 32 + x, y);
					beside += bright(*image, x, y);
				}
			CHECK(under > beside * 2);
			darkest = std::min(darkest, under);
			brightest = std::max(brightest, under);
		}
		INFO((image == &light ? "light" : "strong") << " wind");
		CHECK(darkest > brightest * 0.5);
	}

	// Through a long lens gusts far off are thinner than a row. They must have run together
	// there: turning the eye by parts of a pixel changes next to nothing at the horizon.
	store.GetMutable<scene::WaterBody>(lake)->Size = {3000, 20, 3000};
	view.Camera.FarPlane = 6000;
	view.Camera.FieldOfViewRadians = 0.2094f;
	constexpr int TURNS = 8;
	constexpr float PIXEL = 0.2094f / HEIGHT;
	std::vector<test::CapturedImage> turned;
	for (int turn = 0; turn < TURNS; ++turn) {
		const float pitch = -0.0349f + PIXEL * (float(turn * 3 % TURNS) / TURNS - 0.5f);
		view.CameraFrame = core::CFrame::LookAt({0, 1.7f, 0}, {0, 1.7f + std::sin(pitch), -std::cos(pitch)});
		turned.push_back(take(4, 10, "ripples-turned-" + std::to_string(turn)));
	}
	// The horizon is a third down. The rows after the edge itself.
	double change = 0;
	constexpr uint32_t TOP = HEIGHT / 3 + 4, UNDER = TOP + HEIGHT / 9;
	for (uint32_t y = TOP; y < UNDER; ++y)
		for (uint32_t x = 0; x < WIDTH; ++x) {
			double sum = 0, squares = 0;
			for (const auto &image : turned) {
				const double value = bright(image, x, y) / 3.0;
				sum += value;
				squares += value * value;
			}
			change += std::sqrt(std::max(squares / TURNS - sum * sum / TURNS / TURNS, 0.0));
		}
	change /= double(UNDER - TOP) * WIDTH;
	INFO("a pixel changes by " << change << " of 255");
	CHECK(change < 3.0);
}
