// What a driver that refuses a fence does to the renderer. NVIDIA's Linux driver opens a
// file for every live fence, so a low file limit makes the refusal without filling a card.

#include "../RenderFixture.hpp"
#include "RendererTestHooks.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/core/Name.hpp>
#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/presentation/DeviceLoss.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.render.refusedsubmissionsgpu")
TEST_DEPENDS("engine.render.imagecomparison")

#if defined(__linux__)

#include <algorithm>
#include <array>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <span>
#include <string>
#include <sys/resource.h>
#include <unistd.h>
#include <vector>

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	// Leaves the process `spare` more files than it has open, until it is gone.
	class FileCeiling {
	  public:
		explicit FileCeiling(int spare) {
			REQUIRE(getrlimit(RLIMIT_NOFILE, &Before) == 0);
			int highest = 0;
			for (const auto &entry : std::filesystem::directory_iterator("/proc/self/fd"))
				highest = std::max(highest, std::atoi(entry.path().filename().c_str()));
			// A new file takes the lowest free number, so the gaps are filled first.
			for (int file = open("/dev/null", O_RDONLY | O_CLOEXEC); file >= 0;
				 file = open("/dev/null", O_RDONLY | O_CLOEXEC)) {
				Fill.push_back(file);
				if (file > highest) break;
			}
			rlimit low = Before;
			low.rlim_cur = static_cast<rlim_t>(std::max(highest, Fill.back()) + 1 + spare);
			REQUIRE(setrlimit(RLIMIT_NOFILE, &low) == 0);
		}

		~FileCeiling() {
			setrlimit(RLIMIT_NOFILE, &Before);
			for (const int file : Fill)
				close(file);
		}

		FileCeiling(const FileCeiling &) = delete;
		FileCeiling &operator=(const FileCeiling &) = delete;

	  private:
		rlimit Before{};
		std::vector<int> Fill;
	};

	// Every fence this device gives out until it refuses one.
	struct HeldFences {
		SDL_GPUDevice *Device;
		std::vector<SDL_GPUFence *> Fences;
		std::string Refusal;

		explicit HeldFences(SDL_GPUDevice *device) : Device(device) {}

		void Exhaust(size_t limit) {
			Refusal.clear();
			while (Fences.size() < limit && Refusal.empty()) {
				SDL_GPUCommandBuffer *command = SDL_AcquireGPUCommandBuffer(Device);
				if (command == nullptr) {
					Refusal = SDL_GetError();
					break;
				}
				if (SDL_GPUFence *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command))
					Fences.push_back(fence);
				else
					Refusal = SDL_GetError();
			}
		}

		void Release() {
			for (SDL_GPUFence *fence : Fences)
				SDL_ReleaseGPUFence(Device, fence);
			Fences.clear();
		}

		~HeldFences() {
			Release();
		}
	};

	// A cube in front of the camera, whose picture is kept so it can be read back.
	class CubeScene {
	  public:
		explicit CubeScene(Renderer &renderer) : Owner(renderer) {
			const core::Name boundary("refusal-capture-boundary"), pipeline("refusal.pbr"),
				cube("refusal.cube");
			graph::NodeKindSpec capture;
			capture.Kind = boundary;
			capture.Scope = graph::NodeScope::Frame;
			capture.Queue = graph::ExecutionQueue::Cpu;
			capture.Category = graph::NodeCategory::Output;
			capture.Inputs.push_back({.Name = PICTURE, .Kind = graph::ResourceKind::Texture});
			REQUIRE(graph::RegisterNodeKind(std::move(capture)));
			REQUIRE(renderer.InstallNodeHandler(boundary, [](const graph::RunContext &) { return true; }));
			graph::PipelineDocument document = graph::DefaultPbrDataCaptureDocument();
			document.Record(
				{.Kind = graph::EditKind::AddNode,
				 .Name = boundary,
				 .NodeKind = boundary,
				 .Scope = graph::NodeScope::Frame}
			);
			document.Record({.Kind = graph::EditKind::Reads, .Target = PICTURE, .Key = PICTURE});
			graph::RenderGraph built;
			core::Name offender;
			REQUIRE(graph::Build(document, built, offender) == graph::PipelineDocumentStatus::Ok);
			REQUIRE(renderer.SetPipeline(pipeline, built));
			REQUIRE(renderer.AddMesh(cube, assets::MakeBuiltin(assets::BuiltinMesh::Cube)));
			Row.Source = 1;
			Row.Mesh = cube;
			Row.Frame.Position = {0.0f, 0.0f, -4.0f};
			Row.HalfExtent = {0.7f, 0.7f, 0.7f};
			Row.Tint = {0.8f, 0.3f, 0.1f};
			Camera.World = 31;
			Camera.WorldName = core::Name("refusal");
			Camera.Target = &Target;
			Camera.Pipeline = pipeline;
			Camera.Camera.FieldOfViewRadians = 1.0f;
			Camera.Instances = std::span(&Row, 1);
		}

		FrameResult Draw() {
			Camera.Damage.Scene = Camera.Damage.Viewport = true;
			OverlayImage overlay;
			return Owner.Render(std::span(&Camera, 1), overlay, nullptr, false);
		}

		CapturedImage Capture() {
			return CaptureResource(Owner, PICTURE, 0, Target.Width, Target.Height, ImageFormat::Rgba8Unorm);
		}

	  private:
		const core::Name PICTURE{"albedo"};
		Renderer &Owner;
		scene::DrawInstance Row;
		SceneTarget Target{160, 120};
		View Camera;
	};
}

TEST_CASE("submissions outlive a refused fence", "[render][gpu][refusal][.]") {
	FixtureDevice fixture;
	fixture.Initialise();
	auto *device = static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device);
	constexpr uint32_t BYTES = 32u << 20;
	const SDL_GPUBufferCreateInfo info{
		.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ, .size = BYTES, .props = 0
	};
	std::array<SDL_GPUBuffer *, 2> buffers{
		gpu::CreateBuffer(device, &info), gpu::CreateBuffer(device, &info)
	};
	REQUIRE(buffers[0] != nullptr);
	REQUIRE(buffers[1] != nullptr);

	// Many more commands than files, each with enough copying to still be running when the
	// next ones are submitted.
	size_t accepted = 0;
	std::string refusal;
	{
		const FileCeiling ceiling(6);
		for (size_t index = 0; index < 160; ++index) {
			SDL_GPUCommandBuffer *command = SDL_AcquireGPUCommandBuffer(device);
			REQUIRE(command != nullptr);
			SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
			for (size_t repeat = 0; repeat < 12; ++repeat) {
				const SDL_GPUBufferLocation from{buffers[repeat % 2], 0}, to{buffers[(repeat + 1) % 2], 0};
				SDL_CopyGPUBufferToBuffer(copy, &from, &to, BYTES, false);
			}
			SDL_EndGPUCopyPass(copy);
			if (SDL_SubmitGPUCommandBuffer(command))
				++accepted;
			else if (refusal.empty())
				refusal = SDL_GetError();
		}
	}
	INFO(refusal);
	CHECK(accepted == 160);
	CHECK(SDL_WaitForGPUIdle(device));
	for (SDL_GPUBuffer *buffer : buffers)
		gpu::ReleaseBuffer(device, buffer);
}

TEST_CASE("a refused submission ends in an error and the next one works", "[render][gpu][refusal][.]") {
	FixtureDevice fixture;
	fixture.Initialise();
	auto *device = static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device);
	CubeScene scene(fixture.Render);
	for (size_t frame = 0; frame < 4; ++frame)
		REQUIRE(scene.Draw().Submitted);
	const auto before = scene.Capture();

	{
		const FileCeiling ceiling(4);
		HeldFences held(device);
		held.Exhaust(512);
		if (held.Refusal.empty()) SKIP("this driver spends no file on a fence");
		INFO(held.Refusal);
		CHECK(held.Refusal.find("vkCreateFence") != std::string::npos);
		// Frames drawn in the shortage may go or be lost, and neither may leave a mark.
		for (size_t frame = 0; frame < 6; ++frame) {
			(void)scene.Draw();
			held.Exhaust(512);
			CHECK(held.Refusal.find("vkCreateFence") != std::string::npos);
		}
	}

	for (size_t frame = 0; frame < 4; ++frame) {
		const auto after = scene.Draw();
		INFO(SDL_GetError());
		REQUIRE(after.Submitted);
	}
	CHECK(scene.Capture().Bytes == before.Bytes);
	CHECK(DeviceLossOf(fixture.Render).empty());
}

TEST_CASE("a lost device is told apart from a refused frame", "[render][gpu][refusal][.]") {
	FixtureDevice fixture;
	fixture.Initialise();
	CubeScene scene(fixture.Render);
	REQUIRE(scene.Draw().Submitted);

	struct Disarm {
		~Disarm() {
			test_support::FrameBatchSubmitFailure.Disarm();
		}
	} disarm;
	test_support::FrameBatchSubmitFailure.Arm();
	CHECK_FALSE(scene.Draw().Submitted);
	CHECK(DeviceLossOf(fixture.Render).empty());
	CHECK(scene.Draw().Submitted);

	test_support::FrameBatchSubmitFailure.Arm(test_support::LOST_DEVICE);
	CHECK_FALSE(scene.Draw().Submitted);
	CHECK(DeviceLossOf(fixture.Render).find("VK_ERROR_DEVICE_LOST") != std::string_view::npos);
	// Nothing more is asked of the device, and asking does not hang or crash.
	CHECK_FALSE(fixture.Render.WaitForFrame());
	CHECK_FALSE(scene.Draw().Submitted);
}

#endif
