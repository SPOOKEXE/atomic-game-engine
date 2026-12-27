// The frames that light with rays (R08), whole and by part, on a headless device.
// Run with `just bench suite.engine.render.bench.raylighting`.

#include "../tests/foliage/FoliageShapes.hpp"
#include "../tests/raytrace/WideLand.hpp"
#include "FrameDevice.hpp"
#include "raytrace/GeometryRays.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/render/terrain/TerrainView.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/testing/Bench.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <optional>
#include <string>
#include <utility>

TEST_SUITE_ID("engine.render.bench.raylighting")
TEST_DEPENDS("engine.render.raytrace")

namespace {
	using namespace engine;

	// The eye flies over sixteen kilometres with 131,072 things on them.
	void OverLand(render::bench::Device &device) {
		static bool over = false;
		if (over) return;
		over = true;
		device.Rows = std::move(render::test::WideLand(device.Render).Rows);
		device.Seen.InstanceRevision = 7;
		device.Seen.Camera.FieldOfViewRadians = 1.1f;
		device.Seen.Camera.FarPlane = 12'000.0f;
		device.Seen.CameraFrame = core::CFrame::Angles(-0.12f, 0.0f, 0.0f);
		device.Seen.CameraFrame.Position = {0.0f, 60.0f, 0.0f};
		device.Seen.Lighting.Direction = {0.5f, -0.55f, -0.65f};
		device.Step = [](render::bench::Device &on) { on.Seen.CameraFrame.Position.Z -= 0.2f; };
	}

	// A smooth shell of 96,000 triangles close to the eye, in twelve parts as a car is: cut by
	// what they are made of, so each part's box is as large as the whole. The slowest rays go
	// from part to part.
	struct Car {
		static constexpr uint32_t PARTS = 12, AROUND = 320, DOWN = 150, PATCH = 10;

		explicit Car(render::bench::Device &device) {
			assets::TextureData gloss;
			gloss.Width = gloss.Height = 1;
			gloss.Format = assets::TextureFormat::RGBA8;
			gloss.Pixels.assign(4, std::byte{26});
			if (!device.Render.AddTexture(core::Name("bench.gloss"), gloss))
				throw std::runtime_error("no gloss");
			std::array<assets::MeshData, PARTS> parts;
			for (assets::MeshData &part : parts)
				for (uint32_t y = 0; y <= DOWN; ++y)
					for (uint32_t x = 0; x <= AROUND; ++x) {
						const float turn = float(x % AROUND) / float(AROUND) * 2 * std::numbers::pi_v<float>;
						const float fall = float(y) / float(DOWN) * std::numbers::pi_v<float>;
						const float bump = 1.0f + 0.04f * std::sin(turn * 9.0f) * std::sin(fall * 13.0f);
						const float along = std::sin(fall) * std::cos(turn), over = std::cos(fall),
									across = std::sin(fall) * std::sin(turn);
						part.Vertices.push_back(
							{{along * bump, over * bump, across * bump}, {along, over, across}, {0, 0}}
						);
					}
			for (uint32_t y = 0; y < DOWN; ++y)
				for (uint32_t x = 0; x < AROUND; ++x) {
					const uint32_t patch = (x / PATCH * 73'856'093u ^ y / PATCH * 19'349'663u) % PARTS;
					const uint32_t a = y * (AROUND + 1) + x, b = a + AROUND + 1;
					for (const uint32_t corner : {a, a + 1, b, a + 1, b + 1, b})
						parts[patch].Indices.push_back(corner);
				}
			device.Rows.assign(1, {});
			device.Rows[0].Source = 1;
			device.Rows[0].Frame = core::CFrame({0, -0.5f, 0});
			device.Rows[0].HalfExtent = {120, 0.5f, 120};
			for (uint32_t index = 0; index < PARTS; ++index) {
				assets::MeshData &part = parts[index];
				part.ComputeBounds();
				scene::DrawInstance row;
				row.Source = index + 2;
				row.Mesh = core::Name("bench.car." + std::to_string(index));
				if (!device.Render.AddMesh(row.Mesh, part)) throw std::runtime_error("no part");
				row.Frame = core::CFrame({0, 0.75f, 0});
				row.HalfExtent = {2.1f, 0.7f, 0.95f};
				row.RoughnessMap = core::Name("bench.gloss");
				row.Tint = {0.25f + 0.05f * float(index), 0.3f, 0.7f - 0.05f * float(index)};
				device.Rows.push_back(row);
			}
			device.Seen.InstanceRevision = 5;
			device.Seen.CameraFrame = core::CFrame::LookAt({0.6f, 1.6f, 3.4f}, {0, 0.6f, 0});
			device.Step = [](render::bench::Device &) {};
			Count(device);
		}

		// Says how many nodes the rays of a traced pixel read one after another: at the sun,
		// off a mirror, and from there on by chance, each place asking for the sun again. A
		// frame at 640 by 360 is as slow as its slowest group of 32 threads, not as their sum.
		static void Count(render::bench::Device &device) {
			constexpr uint32_t WIDTH = 320, HEIGHT = 180, BOUNCES = 4;
			const auto place = [](const core::Vector3 &at) { return glm::vec3(at.X, at.Y, at.Z); };
			const auto ask = [&](const std::vector<render::Ray> &rays, bool sun) {
				const render::GeometryRayTicket ticket = render::QueueGeometryRays(
					device.Render, device.Seen, rays, {.AnyHit = sun, .ShadowCasters = sun, .Whole = true}
				);
				render::GeometryRayBatch batch;
				render::GeometryRayStatus status;
				while ((status = render::CollectGeometryRays(device.Render, ticket, batch)) ==
					   render::GeometryRayStatus::Pending)
					SDL_DelayNS(20'000);
				if (status != render::GeometryRayStatus::Ready || !batch.Complete)
					throw std::runtime_error("a batch of rays was lost");
				return batch.Results;
			};
			device.Seen.Instances = device.Rows;
			const core::CFrame &eye = device.Seen.CameraFrame;
			const float up = std::tan(device.Seen.Camera.FieldOfViewRadians * 0.5f);
			// A ray for each pixel, one that is done looking no distance at all.
			std::vector<render::Ray> rays(WIDTH * HEIGHT), suns(rays.size());
			for (uint32_t pixel = 0; pixel < rays.size(); ++pixel) {
				const float x = (float(pixel % WIDTH) + 0.5f) / WIDTH * 2 - 1;
				const float y = 1 - (float(pixel / WIDTH) + 0.5f) / HEIGHT * 2;
				rays[pixel].Origin = place(eye.Position);
				rays[pixel].Direction = glm::normalize(place(
					eye.LookVector() + eye.RightVector() * (x * up * WIDTH / HEIGHT) +
					eye.UpVector() * (y * up)
				));
			}
			std::vector<uint32_t> own(rays.size(), 0), group(rays.size() / 32, 0);
			std::vector<char> done(rays.size(), 0);
			const auto count = [&](const std::vector<render::GeometryRayResult> &found) {
				std::vector<uint32_t> most(group.size(), 0);
				for (uint32_t pixel = 0; pixel < rays.size(); ++pixel) {
					if (done[pixel]) continue;
					own[pixel] += found[pixel].Steps;
					uint32_t &held = most[pixel / WIDTH / 4 * (WIDTH / 8) + pixel % WIDTH / 8];
					held = std::max(held, found[pixel].Steps);
				}
				for (size_t index = 0; index < group.size(); ++index)
					group[index] += most[index];
			};
			uint32_t state = 0x9E3779B9u;
			const auto chance = [&state] {
				state = state * 1664525u + 1013904223u;
				return float(state >> 8) * 0x1p-23f - 1.0f;
			};
			std::vector<render::GeometryRayResult> met = ask(rays, false);
			for (uint32_t bounce = 0; bounce <= BOUNCES; ++bounce) {
				// What the eye sees the rasteriser has found already.
				if (bounce > 0) count(met);
				for (uint32_t pixel = 0; pixel < rays.size(); ++pixel) {
					render::Ray &ray = rays[pixel], &sun = suns[pixel];
					done[pixel] = done[pixel] || !met[pixel].Found;
					sun = ray;
					sun.Maximum = 0.0f;
					if (done[pixel]) {
						ray.Maximum = 0.0f;
						continue;
					}
					const glm::vec3 normal = met[pixel].BackFace ? -met[pixel].Normal : met[pixel].Normal;
					sun.Origin = ray.Origin + ray.Direction * met[pixel].Distance + normal * 1e-3f;
					sun.Direction = -glm::normalize(place(device.Seen.Lighting.Direction));
					sun.Maximum = 1e4f;
					ray.Origin = sun.Origin;
					const glm::vec3 around = glm::normalize(glm::vec3(chance(), chance(), chance()) + 1e-4f);
					ray.Direction = bounce == 0 ? glm::reflect(ray.Direction, normal)
												: glm::normalize(normal * 1.001f + around);
				}
				count(ask(suns, true));
				if (bounce < BOUNCES) met = ask(rays, false);
			}
			const auto say = [](const char *what, const std::vector<uint32_t> &steps) {
				double sum = 0;
				for (const uint32_t one : steps)
					sum += one;
				std::cout << "\n  " << what << " " << sum / double(steps.size()) << " / "
						  << *std::ranges::max_element(steps);
			};
			std::cout << "car at " << WIDTH << "x" << HEIGHT << " traced, nodes read as mean / longest:";
			say("a pixel", own);
			say("a group of 32, each ray waited for", group);
			std::cout << "\n";
		}
	};

	// 1,500 trees over 60,000 tufts of grass, seen from between them.
	struct Wood {
		ecs::Store Store{"bench.wood"};
		std::vector<render::FoliageFieldView> Fields;

		explicit Wood(render::bench::Device &device) {
			using namespace render::test;
			scene::RegisterSceneClasses();
			const ecs::Entity field = Store.CreateInstance(scene::FoliageFieldClass(), "Field");
			Store.Set(field, scene::Transform{});
			FoliageChance chance{17};
			const auto grow = [&](const char *name, const assets::MeshData &mesh, int count, float across) {
				const ecs::Entity species = Store.CreateInstance(scene::FoliageSpeciesClass(), name);
				Store.SetParent(species, field);
				auto &look = *Store.GetMutable<scene::FoliageSpecies>(species);
				look.Meshes[0] = core::Name(std::string("bench.wood.") + name);
				look.AlphaCutoff = 0.0f;
				if (!device.Render.AddMesh(look.Meshes[0], mesh)) throw std::runtime_error(name);
				std::vector<scene::FoliageInstance> plants;
				for (int plant = 0; plant < count; ++plant) {
					core::CFrame frame = core::CFrame::Angles(0.0f, chance(0.0f, 6.28f), 0.0f);
					frame.Position = {chance(-across, across), 0.0f, chance(-2.0f * across, 0.0f) + 10.0f};
					plants.push_back(scene::MakeFoliageInstance(frame, chance(0.9f, 1.5f)));
				}
				if (!scene::AddFoliage(Store, field, core::Name(name), plants))
					throw std::runtime_error(name);
			};
			grow("Tree", FoliageTreeShape(60).Mesh, 1500, 120.0f);
			grow("Grass", FoliageGrassShape(24).Mesh, 60'000, 60.0f);
			render::CollectFoliage(Store, Fields);

			device.Rows.assign(1, {});
			device.Rows[0].Source = 1;
			device.Rows[0].Frame = core::CFrame({0, -0.5f, 0});
			device.Rows[0].HalfExtent = {600, 0.5f, 600};
			device.Rows[0].Tint = {0.35f, 0.3f, 0.2f};
			device.Seen.InstanceRevision = 11;
			device.Seen.Foliage = Fields;
			device.Seen.Camera.FarPlane = 3000.0f;
			device.Seen.CameraFrame = core::CFrame({0.0f, 1.7f, 0.0f});
			device.Seen.Lighting.Direction = {0.5f, -0.6f, 0.3f};
			device.Step = [](render::bench::Device &on) { on.Seen.CameraFrame.Position.Z -= 0.01f; };
		}
	};

	// An island of smooth ground 2.4 km high, walked over at 8 m/s by an eye 15 km from its
	// middle, so the ground comes and goes all the time.
	struct Island {
		ecs::Store Store{"bench.island"};
		std::optional<render::TerrainView> Ground;
		double Along = 0.0;

		explicit Island(render::bench::Device &device) {
			scene::RegisterSceneClasses();
			parallel::Jobs::Start(0);
			scene::InstallServices(Store);
			const ecs::Entity terrain = scene::TerrainInstanceOf(Store);
			auto &recipe = *Store.GetMutable<scene::Terrain>(terrain);
			recipe.Generator = core::Name("Island");
			recipe.Seed = 7;
			recipe.VerticalExtent = 2400.0f;
			recipe.Enabled = true;
			auto &smooth = *Store.GetMutable<scene::SmoothTerrain>(terrain);
			smooth.Smooth = true;
			smooth.Horizon = 120'000.0f;
			for (const scene::TerrainLayer &layer :
				 {scene::TerrainLayer{.Colour = {0.13f, 0.22f, 0.06f}, .MinimumHeight = 4.0f, .Index = 1},
				  scene::TerrainLayer{.Colour = {0.24f, 0.22f, 0.2f}, .MinimumSlope = 32.0f, .Index = 2}}) {
				const ecs::Entity made =
					Store.CreateInstance(ecs::Classes::Find(core::Name("TerrainLayer")), "Layer");
				Store.SetParent(made, terrain);
				Store.Set(made, layer);
			}
			// Near the eye, as it is kept in a world this wide.
			if (!world::ShiftWorldOrigin(Store, {-15, 0, -5})) throw std::runtime_error("no origin");

			device.Rows.assign(1, {});
			device.Rows[0].Source = 1;
			device.Rows[0].HalfExtent = {0.1f, 0.1f, 0.1f};
			device.Seen.InstanceRevision = 13;
			device.Seen.Foliage = {};
			device.Seen.Camera.FarPlane = 180'000.0f;
			device.Seen.Camera.FieldOfViewRadians = 1.1f;
			device.Seen.Lighting.Direct = {2.4f, 2.2f, 1.9f};
			device.Seen.Lighting.Direction = core::Vector3{-0.6f, -0.4f, 0.5f}.Unit();
			device.Step = [this](render::bench::Device &on) { Walk(on); };
		}
		void Walk(render::bench::Device &device) {
			Along += 8.0 / 60.0;
			std::array<double, 3> at{-15'000.0 + Along, 0.0, -5'000.0};
			scene::TerrainFooting under;
			if (!scene::TerrainFootingAt(scene::TerrainSnapshotOf(Store), at[0], at[2], under))
				throw std::runtime_error("no ground");
			at[1] = under.Height + 1.8;
			const core::Vector3 eye = world::LocalPositionOf(Store, {at[0], at[1], at[2]});
			device.Seen.CameraFrame = core::CFrame::LookAt(eye, eye + core::Vector3{0.83f, -0.02f, 0.56f});
			render::CollectTerrain(Store, Ground);
			device.Seen.Terrain = Ground ? &*Ground : nullptr;
		}
	};

	// What the frame shows. Each takes the place of the one before for good, so the
	// benchmarks stand in this order.
	enum class Place { Boxes, Car, Land, Wood, Island };

	void
	Frame(const std::string &name, Place place = Place::Boxes, uint32_t width = 1280, uint32_t height = 720) {
		render::bench::Device &device = render::bench::Gpu();
		if (device.Target->Width != width) {
			device.Target = std::make_unique<render::SceneTarget>(width, height);
			device.Seen.Target = device.Target.get();
		}
		const bool boxes = place == Place::Boxes;
		std::string where;
		if (place == Place::Car) {
			static const Car parked(device);
			where = ", car at " + std::to_string(width);
		}
		if (place == Place::Land) OverLand(device), where = ", wide";
		if (place == Place::Wood) {
			static const Wood grown(device);
			where = ", wood";
		}
		if (place == Place::Island) {
			static Island risen(device);
			where = ", island";
		}
		device.Frames(
			{"ray-trace",
			 "ray-trace.denoise",
			 "ray-trace.resolve",
			 "path-trace",
			 "path-trace.denoise",
			 "path-trace.resolve",
			 "shadow",
			 "shadow.far",
			 "shadow.middle",
			 "gbuffer",
			 "deferred-lighting",
			 "velocity",
			 "upscale"},
			name + where,
			graph::Write(*graph::BuiltinFrame(core::Name(name))),
			1,
			boxes				   ? 8
			: place == Place::Car  ? 120
			: place == Place::Land ? 160
			: place == Place::Wood ? 240
								   : 900,
			boxes ? 480 : 240
		);
	}
}

BENCH("Frame · Raster Upscaled at 1280x720", 1) {
	Frame("Raster Upscaled");
}

BENCH("Frame · Ray Traced Performance at 1280x720", 1) {
	Frame("Ray Traced Performance");
}

BENCH("Frame · Ray Traced Quality at 1280x720", 1) {
	Frame("Ray Traced Quality");
}

BENCH("Frame · Path Traced at 1280x720", 1) {
	Frame("Path Traced");
}

// Small, where the slowest rays decide, and large, where all of them together do.
BENCH("Car · Ray Traced Performance at 640x360", 1) {
	Frame("Ray Traced Performance", Place::Car, 640, 360);
}

BENCH("Car · Ray Traced Performance at 2560x1440", 1) {
	Frame("Ray Traced Performance", Place::Car, 2560, 1440);
}

BENCH("Car · Ray Traced Quality at 2560x1440", 1) {
	Frame("Ray Traced Quality", Place::Car, 2560, 1440);
}

// After the small scenes, whose rows the land takes the place of.
BENCH("Wide · Raster Upscaled over 131,072 things", 1) {
	Frame("Raster Upscaled", Place::Land);
}

BENCH("Wide · Ray Traced Performance over 131,072 things", 1) {
	Frame("Ray Traced Performance", Place::Land);
}

BENCH("Wide · Ray Traced Quality over 131,072 things", 1) {
	Frame("Ray Traced Quality", Place::Land);
}

BENCH("Wide · Path Traced over 131,072 things", 1) {
	Frame("Path Traced", Place::Land);
}

// After both, for the same reason.
BENCH("Wood · Default PBR among 61,500 plants", 1) {
	Frame("Default PBR", Place::Wood);
}

BENCH("Wood · Ray Traced Performance among 61,500 plants", 1) {
	Frame("Ray Traced Performance", Place::Wood);
}

BENCH("Wood · Ray Traced Quality among 61,500 plants", 1) {
	Frame("Ray Traced Quality", Place::Wood);
}

BENCH("Wood · Path Traced among 61,500 plants", 1) {
	Frame("Path Traced", Place::Wood);
}

BENCH("Island · Raster Upscaled over smooth ground", 1) {
	Frame("Raster Upscaled", Place::Island);
}

BENCH("Island · Ray Traced Performance over smooth ground", 1) {
	Frame("Ray Traced Performance", Place::Island);
}

BENCH("Island · Ray Traced Quality over smooth ground", 1) {
	Frame("Ray Traced Quality", Place::Island);
}
