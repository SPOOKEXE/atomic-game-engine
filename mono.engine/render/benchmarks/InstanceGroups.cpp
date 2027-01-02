// What a crowd costs as an `InstanceGroup` and as ordinary parts, printed for a person to
// read. Times say nothing on a busy machine: run it alone with
// `just bench suite.engine.render.bench.instancegroups`.

#include "groups/InstanceGroups.hpp"

#include "CostDevice.hpp"
#include "PassCosts.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/groups/InstanceGroupView.hpp>
#include <engine/render/pipeline/PipelineReaders.hpp>
#include <engine/testing/Bench.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

using namespace engine;
using namespace engine::render;

TEST_SUITE_ID("engine.render.bench.instancegroups")

namespace {
	struct Crowd {
		bench::CostDevice Device;
		SceneTarget Target{1920, 1080};
		OverlayImage Overlay;
		View Eye;
		InstanceGroupView Many;
		std::vector<scene::InstancePoint> Points;
		std::vector<scene::DrawInstance> Rows;
		uint64_t Key = 0;

		Crowd() {
			Device.Initialise();
			graph::RenderGraph graph;
			core::Name offender;
			const core::Name pipeline("crowd");
			bench::Need(
				graph::Build(graph::DefaultPbrDocument(), graph, offender) ==
				graph::PipelineDocumentStatus::Ok
			);
			bench::Need(Device.Render.SetPipeline(pipeline, graph));
			Eye.World = 84;
			Eye.WorldName = core::Name("crowd-world");
			Eye.Pipeline = pipeline;
			Eye.Target = &Target;
			Eye.OverrideLighting = true;
			Eye.Lighting.Direct = {1.6f, 1.5f, 1.3f};
			Eye.Lighting.Direction = core::Vector3{-0.5f, -0.6f, -0.4f}.Unit();
			Eye.Lighting.Ambient = {0.2f, 0.22f, 0.26f};
			Eye.Camera.FarPlane = 2000.0f;
			Many.Source = ecs::Entity{77};
			Many.Seed = 5;
			for (const auto &[mesh, index] :
				 {std::pair{assets::BuiltinMesh::Sphere, 1u}, std::pair{assets::BuiltinMesh::Cube, 2u}}) {
				InstanceMeshView &look = Many.Meshes.emplace_back();
				look.Look.Mesh = core::Name(assets::BuiltinName(mesh));
				look.Look.HalfExtent = {0.1f, 0.15f, 0.4f};
				look.Look.Tint = {0.5f, 0.7f, index == 1 ? 0.9f : 0.3f};
				look.Choice.Index = index;
				look.MinimumScale = 0.7f;
				look.MaximumScale = 1.4f;
				look.Shade = 0.3f;
			}
		}

		// `count` things as dense whatever their number, seen from beside them.
		void Place(size_t count) {
			Points.resize(count);
			const float side = 1.2f * std::cbrt(float(count));
			const auto across = size_t(std::ceil(std::cbrt(double(count))));
			for (size_t at = 0; at < count; ++at) {
				const float turn = float(at) * 2.399963f;
				Points[at] = scene::MakeInstancePoint(
					core::CFrame(
						{(float(at % across) + 0.3f * std::sin(turn)) * 1.2f - side * 0.5f,
						 float(at / across % across) * 1.2f - side * 0.5f,
						 float(at / across / across) * 1.2f - side * 0.5f},
						glm::angleAxis(std::sin(turn), glm::vec3(0, 1, 0))
					)
				);
			}
			Eye.CameraFrame = core::CFrame::LookAt({side * 0.8f, side * 0.4f, side * 0.9f}, {});
			Many.Blocks.clear();
			Send();
		}

		// Hands the points over as `InstanceGroup:SetPoints` does.
		void Send() {
			constexpr size_t BLOCK = scene::INSTANCE_BLOCK_POINTS;
			Many.Blocks.resize((Points.size() + BLOCK - 1) / BLOCK);
			for (size_t block = 0; block < Many.Blocks.size(); ++block) {
				const auto first = Points.begin() + ptrdiff_t(block * BLOCK);
				const auto last = Points.begin() + ptrdiff_t(std::min((block + 1) * BLOCK, Points.size()));
				scene::InstanceBlock &made = Many.Blocks[block];
				made.Points = std::make_shared<const std::vector<scene::InstancePoint>>(first, last);
				made.Minimum = made.Maximum = first->Position;
				for (auto point = first; point != last; ++point) {
					made.Minimum = made.Minimum.Min(point->Position);
					made.Maximum = made.Maximum.Max(point->Position);
				}
				made.LargestScale = 1.0f;
				made.Key = ++Key;
			}
			const float weights[]{1.0f, 1.0f};
			Many.Finish(weights);
		}

		void Measure(const std::string &what, bool group, bool moving) {
			Rows.clear();
			Eye.Groups = {};
			if (group)
				Eye.Groups = {&Many, 1};
			else
				for (size_t at = 0; at < Points.size(); ++at) {
					scene::DrawInstance row;
					if (!InstancePointRow(Many, at, row)) continue;
					row.Source = 100 + at;
					Rows.push_back(row);
				}
			Eye.Instances = Rows;
			bench::PassCosts costs(Device.Render);
			std::vector<double> calls;
			for (int frame = 0; frame < 48; ++frame) {
				if (moving && group) {
					for (scene::InstancePoint &point : Points)
						point.Position.Y += frame % 2 == 0 ? 0.02f : -0.02f;
				} else if (moving) {
					for (scene::DrawInstance &row : Rows)
						row.Frame.Position.Y += frame % 2 == 0 ? 0.02f : -0.02f;
				}
				const auto start = std::chrono::steady_clock::now();
				if (moving && group) Send();
				bench::Need(Device.Render.Render({&Eye, 1}, Overlay, nullptr, false).Submitted);
				const std::chrono::duration<double, std::milli> took =
					std::chrono::steady_clock::now() - start;
				bench::Need(SDL_WaitForGPUIdle(static_cast<SDL_GPUDevice *>(Device.Render.Backend().Device)));
				costs.Take(frame >= 16);
				if (frame >= 16) calls.push_back(took.count());
			}
			std::ranges::sort(calls);
			std::printf("call %s %.3f ms\n", what.c_str(), calls[calls.size() / 2]);
			costs.Print(what.c_str());
		}
	};
}

BENCH("what a crowd costs as points and as parts", 1) {
	struct Workers {
		Workers() {
			parallel::Jobs::Start();
		}
		~Workers() {
			parallel::Jobs::Stop();
		}
	} workers;
	Crowd crowd;
	for (const size_t count : {size_t(1'000), size_t(20'000), size_t(100'000), size_t(1'000'000)}) {
		crowd.Place(count);
		const std::string many = std::to_string(count);
		for (const bool moving : {false, true}) {
			const std::string how = moving ? "-moving" : "-still";
			crowd.Measure(many + "-points" + how, true, moving);
			// A million parts is more than the draw list is made for.
			if (count <= 100'000) crowd.Measure(many + "-parts" + how, false, moving);
		}
	}
}

// Herds and flocks are groups of a few points each, all sent anew in every frame.
BENCH("what many small groups cost that change", 1) {
	Crowd crowd;
	crowd.Place(64);
	const InstanceGroupView one = crowd.Many;
	const auto &state = RendererAccess::State(crowd.Device.Render);
	for (const size_t count : {size_t(4), size_t(16), size_t(48)}) {
		std::vector<InstanceGroupView> groups(count, one);
		for (size_t at = 0; at < count; ++at)
			groups[at].Source = ecs::Entity{1000 + at};
		crowd.Eye.Groups = groups;
		for (const bool moving : {false, true}) {
			std::vector<double> calls;
			for (int frame = 0; frame < 300; ++frame) {
				if (moving)
					for (InstanceGroupView &group : groups)
						group.Blocks[0].Key = ++crowd.Key;
				bool changed = false;
				uint64_t revision = 0;
				WrittenRows written;
				const auto start = std::chrono::steady_clock::now();
				AddGroups(*state, crowd.Eye, {}, 0, changed, revision, written);
				const std::chrono::duration<double, std::micro> took =
					std::chrono::steady_clock::now() - start;
				if (frame >= 60) calls.push_back(took.count());
				bench::Need(
					crowd.Device.Render.Render({&crowd.Eye, 1}, crowd.Overlay, nullptr, false).Submitted
				);
			}
			std::ranges::sort(calls);
			std::printf(
				"%zu groups %s: %.1f us at p50, %.1f at p95\n",
				count,
				moving ? "changed" : "still",
				calls[calls.size() / 2],
				calls[calls.size() * 95 / 100]
			);
		}
	}
}
