// Real geometry rays (R08): the trees on the CPU, then rays and the reference
// picture on the device. Run with `just bench suite.engine.render.bench.ray-trace`.

#include "raytrace/GeometryRays.hpp"
#include "raytrace/GeometryScene.hpp"
#include "raytrace/PathTracer.hpp"

#include <engine/assets/Mesh.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/SceneTarget.hpp>
#include <engine/render/presentation/WorldView.hpp>
#include <engine/testing/Bench.hpp>

#include <SDL3/SDL.h>
#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <ctime>
#include <iostream>
#include <memory>
#include <numbers>
#include <stdexcept>
#include <vector>

TEST_SUITE_ID("engine.render.bench.ray-trace")
TEST_DEPENDS("engine.render.raytrace.scene")
TEST_DEPENDS("engine.render.raytrace.rays")

namespace {
	using namespace engine;
	using namespace engine::render;
	using engine::testing::Consume;

	// The same numbers on every run and platform.
	struct Spread {
		uint32_t State = 0x9E3779B9u;
		float operator()() {
			State ^= State << 13;
			State ^= State >> 17;
			State ^= State << 5;
			return float(State >> 8) * 0x1p-24f;
		}
		glm::vec3 Box(const glm::vec3 &half) {
			const float x = (*this)(), y = (*this)(), z = (*this)();
			return (glm::vec3(x, y, z) * 2.0f - 1.0f) * half;
		}
	};

	// A ball of `around * down * 2` triangles with a bumpy surface.
	GeometryMesh Ball(uint32_t around, uint32_t down) {
		GeometryMesh mesh;
		for (uint32_t y = 0; y <= down; ++y)
			for (uint32_t x = 0; x <= around; ++x) {
				const float turn = float(x % around) / float(around) * 2.0f * std::numbers::pi_v<float>;
				const float fall = float(y) / float(down) * std::numbers::pi_v<float>;
				const float bump = 1.0f + 0.04f * std::sin(turn * 9.0f) * std::sin(fall * 13.0f);
				mesh.Positions.push_back(
					glm::vec3(
						std::sin(fall) * std::cos(turn), std::cos(fall), std::sin(fall) * std::sin(turn)
					) *
					bump
				);
			}
		const uint32_t row = around + 1;
		for (uint32_t y = 0; y < down; ++y)
			for (uint32_t x = 0; x < around; ++x) {
				const uint32_t a = y * row + x, b = a + row;
				for (const uint32_t corner : {a, a + 1, b, a + 1, b + 1, b})
					mesh.Indices.push_back(corner);
			}
		return mesh;
	}

	void Settle(GeometryScene &scene) {
		while (!scene.Update({}).Complete()) {}
	}

	constexpr uint32_t INSTANCES = 100'000;
	constexpr glm::vec3 SPAN{400.0f, 40.0f, 400.0f};

	// 100,000 balls of 960 triangles each, scattered over a wide, low field.
	struct Field {
		GeometryScene Scene;
		std::vector<GeometryInstance> Parts;
		std::vector<uint32_t> Slots;
		std::vector<Ray> Rays;
		uint32_t Turn = 0;
		Spread Places;

		Field() {
			Spread spread;
			const uint32_t mesh = Scene.AddMesh(Ball(32, 15));
			for (uint32_t index = 0; index < INSTANCES; ++index) {
				const glm::vec3 at = spread.Box(SPAN);
				GeometryInstance part;
				part.Mesh = mesh;
				part.Frame = core::CFrame({at.x, at.y, at.z});
				part.Scale = glm::vec3(0.4f + spread());
				Parts.push_back(part);
				Slots.push_back(Scene.AddInstance(part));
				if (Slots.back() != index) throw std::runtime_error("the field refused a ball");
			}
			Settle(Scene);
			for (uint32_t index = 0; index < 1024; ++index)
				Rays.push_back(
					{spread.Box(SPAN),
					 glm::normalize(spread.Box(glm::vec3(1.0f)) + glm::vec3(0.0f, 0.01f, 0.0f))}
				);
		}
		void Move(uint32_t every) {
			++Turn;
			const float rise = (Turn & 1) != 0 ? 0.25f : -0.25f;
			for (uint32_t index = 0; index < INSTANCES; index += every) {
				Parts[index].Frame.Position.Y += rise;
				Scene.SetInstance(Slots[index], Parts[index]);
			}
		}
		// As when a world streams: things leave, and others come elsewhere.
		void Replace(uint32_t count) {
			for (uint32_t change = 0; change < count; ++change) {
				const uint32_t index = ++Turn * 7919 % INSTANCES;
				const glm::vec3 at = Places.Box(SPAN);
				Parts[index].Frame = core::CFrame({at.x, at.y, at.z});
				Scene.RemoveInstance(Slots[index]);
				Slots[index] = Scene.AddInstance(Parts[index]);
			}
		}
	};
	Field &Balls() {
		static Field field;
		return field;
	}

	// A lit floor with 1,000 balls on it, drawn 640 by 360 with no window.
	struct Device {
		Renderer Render;
		std::unique_ptr<SceneTarget> Target;
		std::vector<scene::DrawInstance> Rows;
		View Seen;
		std::vector<Ray> Rays;
		std::vector<float> Pixels;

		Device() {
			SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
			if (!SDL_Init(SDL_INIT_VIDEO) || !Render.Initialise(nullptr))
				throw std::runtime_error("no device to trace with");
			Target = std::make_unique<SceneTarget>(640, 360);
			const GeometryMesh ball = Ball(32, 15);
			assets::MeshData mesh;
			for (const glm::vec3 &at : ball.Positions) {
				const glm::vec3 out = glm::normalize(at);
				mesh.Vertices.push_back({{at.x, at.y, at.z}, {out.x, out.y, out.z}, {0, 0}});
			}
			mesh.Indices = ball.Indices;
			mesh.ComputeBounds();
			if (!Render.AddMesh(core::Name("bench.ball"), mesh)) throw std::runtime_error("no ball");
			Spread spread;
			for (uint32_t index = 0; index < 1001; ++index) {
				scene::DrawInstance row;
				row.Source = index + 1;
				row.SpecularFactor = 1;
				if (index == 0) {
					row.Frame = core::CFrame({0, -0.5f, 0});
					row.HalfExtent = {60, 0.5f, 60};
				} else {
					const glm::vec3 at = spread.Box({40, 0, 40});
					row.Mesh = core::Name("bench.ball");
					row.Frame = core::CFrame({at.x, 1, at.z});
					row.HalfExtent = {1, 1, 1};
					row.Tint = {0.3f + 0.6f * spread(), 0.3f + 0.6f * spread(), 0.3f + 0.6f * spread()};
				}
				Rows.push_back(row);
			}
			Seen.World = 1;
			Seen.Target = Target.get();
			Seen.Instances = Rows;
			Seen.OverrideLighting = true;
			Seen.CameraFrame = core::CFrame({0, 6, 46});
			Seen.Lighting.Direct = {1, 0.95f, 0.9f};
			Seen.Lighting.Direction = {0.4f, -0.8f, -0.4f};
			Seen.Lighting.OutdoorAmbient = {0.3f, 0.35f, 0.5f};
			for (size_t index = 0; index < MAXIMUM_GEOMETRY_RAYS; ++index)
				Rays.push_back(
					{glm::vec3(0, 6, 46), glm::normalize(spread.Box({0.8f, 0.3f, 0}) - glm::vec3(0, 0.1f, 1))}
				);
			// Pipelines, uploads and trees are made before anything is timed.
			Trace(false);
			Picture(1);
		}
		void Trace(bool any) {
			const GeometryRayTicket ticket =
				QueueGeometryRays(Render, Seen, Rays, {.AnyHit = any, .Whole = true});
			GeometryRayBatch batch;
			GeometryRayStatus status;
			while ((status = CollectGeometryRays(Render, ticket, batch)) == GeometryRayStatus::Pending)
				SDL_DelayNS(20'000);
			if (status != GeometryRayStatus::Ready || !batch.Complete)
				throw std::runtime_error("a batch of rays was lost");
			Consume(batch.Results.data());
		}
		void Picture(uint32_t samples) {
			if (!TraceReference(Render, Seen, samples, Pixels, ReferenceSettings{.Bounces = 3}))
				throw std::runtime_error("no reference picture");
			Consume(Pixels.data());
		}
	};
	Device &Gpu() {
		static Device device;
		return device;
	}
}

BENCH("GeometryScene · build the tree of a 320,000-triangle mesh in budgeted updates", 1) {
	static const GeometryMesh mesh = Ball(640, 250);
	GeometryScene scene;
	scene.AddMesh(mesh);
	double worst = 0.0;
	uint32_t updates = 0;
	for (bool done = false; !done; ++updates) {
		// Processor time, so a busy machine does not read as a slow update.
		const std::clock_t from = std::clock();
		done = scene.Update({}).Complete();
		worst = std::max(worst, double(std::clock() - from) * 1e3 / CLOCKS_PER_SEC);
	}
	static bool told = false;
	if (!told) std::cout << "mesh tree: " << updates << " updates, the longest " << worst << " ms\n";
	told = true;
	Consume(scene.MeshNodes().data());
}

BENCH("GeometryScene · refit for 1,000 of 100,000 instances moving", 1) {
	Field &field = Balls();
	field.Move(100);
	Consume(field.Scene.Update({}).InstancesMoved);
}

BENCH("GeometryScene · refit for all 100,000 instances moving, every update until done", 1) {
	Field &field = Balls();
	field.Move(1);
	Settle(field.Scene);
	Consume(field.Scene.Revision());
}

BENCH_PER_ITEM("GeometryScene · nearest hit among 100,000 instances, one ray", 1024) {
	const Field &field = Balls();
	for (const Ray &ray : field.Rays)
		Consume(field.Scene.Closest(ray).Distance);
}

BENCH_PER_ITEM("GeometryScene · any hit among 100,000 instances, one ray", 1024) {
	const Field &field = Balls();
	for (const Ray &ray : field.Rays)
		Consume(field.Scene.Any(ray));
}

BENCH("GeometryScene · 300 of 100,000 instances replaced by others elsewhere", 1) {
	Field &field = Balls();
	field.Replace(300);
	Consume(field.Scene.Update({}).InstancesMoved);
}

BENCH_PER_ITEM("GeometryScene · nearest hit after things were replaced, one ray", 1024) {
	const Field &field = Balls();
	for (const Ray &ray : field.Rays)
		Consume(field.Scene.Closest(ray).Distance);
}

BENCH("GeometryRays · 65,536 nearest hits on the device, asked to answered", 1) {
	Gpu().Trace(false);
}

BENCH("GeometryRays · 65,536 any hits on the device, asked to answered", 1) {
	Gpu().Trace(true);
}

BENCH_PER_ITEM("PathTracer · 640x360, three bounces, one sample a pixel", 16) {
	Gpu().Picture(16);
}
