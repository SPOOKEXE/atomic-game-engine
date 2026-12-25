// Batched geometry rays on a real device: the same hits the CPU finds, and an
// interface that never waits and never grows without end.

#include "raytrace/GeometryRays.hpp"

#include "../RenderFixture.hpp"
#include "raytrace/RayScene.hpp"

#include <engine/assets/Mesh.hpp>
#include <engine/render/resources/MeshTable.hpp>
#include <engine/testing/Suite.hpp>

#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <random>

TEST_SUITE_ID("engine.render.raytrace.rays")
TEST_DEPENDS("engine.render.raytrace.scene")

namespace {
	using namespace engine;
	using namespace engine::render;
	constexpr GeometryRayOptions WHOLE{.Whole = true};

	// A rippled sheet of `side` squares a side over a unit square, facing +z, its
	// left and right halves two material runs. With joints its right edge follows
	// the second.
	assets::MeshData Sheet(uint32_t side, float ripple, bool skinned = false) {
		assets::MeshData mesh;
		mesh.JointCount = skinned ? 2 : 0;
		for (uint32_t y = 0; y <= side; ++y)
			for (uint32_t x = 0; x <= side; ++x) {
				const float u = float(x) / float(side), v = float(y) / float(side);
				assets::MeshVertex vertex{
					{u - 0.5f, v - 0.5f, ripple * std::sin(u * 19.0f) * std::cos(v * 13.0f)},
					{0, 0, 1},
					{u, 1.0f - v}
				};
				if (skinned) {
					vertex.Joints[1] = 1;
					vertex.Weights[1] = uint16_t(std::lround(u * 65535.0f));
					vertex.Weights[0] = uint16_t(65535 - vertex.Weights[1]);
				}
				mesh.Vertices.push_back(vertex);
			}
		for (const bool right : {false, true}) {
			const uint32_t first = uint32_t(mesh.Indices.size());
			for (uint32_t y = 0; y < side; ++y)
				for (uint32_t x = 0; x < side; ++x) {
					if ((x * 2 >= side) != right) continue;
					const uint32_t at = y * (side + 1) + x;
					for (const uint32_t index : {at, at + 1, at + side + 2, at, at + side + 2, at + side + 1})
						mesh.Indices.push_back(index);
				}
			assets::Submesh run;
			run.FirstIndex = first;
			run.IndexCount = uint32_t(mesh.Indices.size()) - first;
			mesh.Submeshes.push_back(run);
		}
		mesh.ComputeBounds();
		return mesh;
	}

	struct World {
		test::FixtureDevice Fixture;
		render::SceneTarget Target{32, 32};
		render::View View;
		std::vector<scene::DrawInstance> Rows;
		std::vector<core::CFrame> Joints;

		World() {
			REQUIRE(Fixture.VideoReady);
			// Pixels kept on the host give CPU rays a cutout's holes.
			REQUIRE(Fixture.Render.Initialise(nullptr, 1, true));
			View.World = 71;
			View.WorldName = core::Name("world:rays");
			View.Target = &Target;
		}
		const render::View &Now() {
			View.Instances = Rows;
			View.JointFrames = Joints;
			return View;
		}
		scene::DrawInstance &Add(const char *mesh, core::CFrame frame, core::Vector3 size) {
			scene::DrawInstance row;
			row.Source = Rows.size() + 1;
			if (mesh != nullptr) row.Mesh = core::Name(mesh);
			row.Frame = frame;
			row.HalfExtent = size * 0.5f;
			return Rows.emplace_back(row);
		}
		// Asks the device and waits for it, which only a test may do.
		GeometryRayBatch Ask(std::span<const Ray> rays, const GeometryRayOptions &options = WHOLE) {
			const GeometryRayTicket ticket = QueueGeometryRays(Fixture.Render, Now(), rays, options);
			REQUIRE(ticket.IsValid());
			return Wait(ticket);
		}
		GeometryRayBatch Wait(GeometryRayTicket ticket) {
			GeometryRayBatch batch;
			GeometryRayStatus status = GeometryRayStatus::Pending;
			for (int tries = 0; tries < 10000 && status == GeometryRayStatus::Pending; ++tries) {
				status = CollectGeometryRays(Fixture.Render, ticket, batch);
				if (status == GeometryRayStatus::Pending) SDL_Delay(1);
			}
			REQUIRE(status == GeometryRayStatus::Ready);
			return batch;
		}
		// One ray both ways, which must agree.
		GeometryRayResult One(const Ray &ray, GeometryRayOptions options = WHOLE) {
			const GeometryRayBatch device = Ask({&ray, 1}, options),
								   host = TraceGeometryRays(Fixture.Render, Now(), {&ray, 1}, options);
			REQUIRE(device.Results.size() == 1);
			REQUIRE(host.Results.size() == 1);
			CHECK(device.Complete);
			CHECK(device.Results[0].Found == host.Results[0].Found);
			CHECK(device.Results[0].Source == host.Results[0].Source);
			CHECK(std::abs(device.Results[0].Distance - host.Results[0].Distance) < 1e-3f);
			return device.Results[0];
		}
	};

	Ray Towards(glm::vec3 from, glm::vec3 along) {
		Ray ray;
		ray.Origin = from;
		ray.Direction = along;
		return ray;
	}

	assets::TextureData Holes(uint32_t side) {
		assets::TextureData image;
		image.Width = image.Height = side;
		image.Format = assets::TextureFormat::RGBA8;
		for (uint32_t y = 0; y < side; ++y)
			for (uint32_t x = 0; x < side; ++x) {
				const float wave = std::sin(float(x) * 0.31f) * std::sin(float(y) * 0.23f);
				for (const uint8_t value : {200, 180, 90, int(std::lround(127.5f + 127.5f * wave))})
					image.Pixels.push_back(std::byte{value});
			}
		return image;
	}
}

TEST_CASE("the device finds the hits the CPU finds", "[render][gpu][raytrace][.]") {
	World world;
	Renderer &renderer = world.Fixture.Render;
	REQUIRE(renderer.AddMesh(core::Name("rays.rippled"), Sheet(24, 0.2f)));
	REQUIRE(renderer.AddMesh(core::Name("rays.card"), Sheet(2, 0.0f)));
	REQUIRE(renderer.AddMesh(core::Name("rays.skinned"), Sheet(12, 0.1f, true)));
	REQUIRE(renderer.AddTexture(core::Name("rays.holes"), Holes(64)));
	world.Joints = {{}, core::CFrame({0.1f, 0.2f, 0.4f}, glm::angleAxis(0.5f, glm::vec3(0, 1, 0)))};

	std::mt19937 random(5);
	std::uniform_real_distribution<float> where(-12.0f, 12.0f), angle(0.0f, 6.28f), size(1.0f, 6.0f);
	const auto place = [&] {
		const glm::vec3 at(where(random), where(random), where(random));
		const glm::vec3 axis = glm::normalize(glm::vec3(where(random), where(random), where(random)));
		return core::CFrame({at.x, at.y, at.z}, glm::angleAxis(angle(random), axis));
	};
	const char *const meshes[] = {"rays.rippled", "rays.card", "rays.skinned", nullptr};
	for (uint32_t index = 0; index < 200; ++index) {
		const char *const mesh = meshes[index % 4];
		const core::CFrame frame = place();
		const core::Vector3 extent{size(random), size(random), size(random)};
		scene::DrawInstance &row = world.Add(mesh, frame, extent);
		if (index % 4 == 1) {
			row.Texture = core::Name("rays.holes");
			row.Alpha = scene::AlphaMode::Transparency;
			row.AlphaCutoff = 0.5f;
		}
		if (index % 4 == 2) row.SkinCount = 2;
		if (index % 16 == 3) row.Transparency = 0.5f;
		if (index % 16 == 5) row.Resample = scene::SurfaceResampleMode::Pixelated;
		if (index % 16 == 4) row.CastShadow = false;
	}

	std::vector<Ray> rays(16384);
	for (Ray &ray : rays) {
		ray = Towards(
			{where(random) * 1.5f, where(random) * 1.5f, where(random) * 1.5f},
			{where(random), where(random), where(random)}
		);
		// Lengths vary, as distances are counted in them.
		ray.Direction *= size(random) / glm::length(ray.Direction);
	}
	rays[0].Direction = {0, 0, -1};
	rays[1].Direction = {1, 0, 0};
	rays[2].Maximum = 0.25f;
	rays[3].Minimum = 2.0f;

	for (const GeometryRayOptions options :
		 {WHOLE,
		  GeometryRayOptions{.Blended = false, .Whole = true},
		  GeometryRayOptions{.ShadowCasters = true, .Whole = true}}) {
		const GeometryRayBatch device = world.Ask(rays, options);
		const GeometryRayBatch host = TraceGeometryRays(renderer, world.Now(), rays, options);
		REQUIRE(device.Results.size() == rays.size());
		REQUIRE(host.Results.size() == rays.size());
		CHECK(device.Complete);
		uint32_t hits = 0, unlike = 0, backs = 0;
		std::array<uint32_t, 4> kinds{};
		for (size_t index = 0; index < rays.size(); ++index) {
			const GeometryRayResult &a = device.Results[index], &b = host.Results[index];
			const bool same = a.Found == b.Found && a.Source == b.Source && a.Triangle == b.Triangle &&
							  a.MaterialRun == b.MaterialRun && a.Mesh == b.Mesh &&
							  a.BackFace == b.BackFace &&
							  std::abs(a.Distance - b.Distance) < 1e-4f * std::max(1.0f, b.Distance) &&
							  std::abs(a.U - b.U) < 1e-2f && std::abs(a.V - b.V) < 1e-2f &&
							  glm::distance(a.Normal, b.Normal) < 1e-3f;
			unlike += same ? 0 : 1;
			hits += b.Found ? 1 : 0;
			backs += b.BackFace ? 1 : 0;
			if (b.Found) ++kinds[(b.Source - 1) % 4];
			if (b.Found && !options.Blended) CHECK((b.Source - 1) % 16 != 3);
			if (b.Found && options.ShadowCasters) CHECK((b.Source - 1) % 16 != 4);
		}
		INFO(hits << " hits, " << unlike << " unlike");
		CHECK(hits > rays.size() / 3);
		CHECK(backs > 100);
		CHECK(std::ranges::all_of(kinds, [](uint32_t count) { return count > 200; }));
		// A ray along an edge may fall either side of it.
		CHECK(unlike <= rays.size() / 4096);

		// Any hit agrees on whether there is one.
		GeometryRayOptions any = options;
		any.AnyHit = true;
		const GeometryRayBatch some = world.Ask(rays, any);
		uint32_t disagree = 0;
		for (size_t index = 0; index < rays.size(); ++index)
			disagree += some.Results[index].Found != host.Results[index].Found ? 1 : 0;
		CHECK(disagree <= rays.size() / 4096);
	}
}

// The tree over the things is changed where it stands, and the device is only sent the rows
// that changed, into a buffer that grows on the way.
TEST_CASE("the device follows a world that streams", "[render][gpu][raytrace][.]") {
	World world;
	std::mt19937 random(9);
	std::uniform_real_distribution<float> where(-60.0f, 60.0f), size(0.5f, 2.0f);
	uint64_t made = 0;
	const auto fresh = [&] {
		scene::DrawInstance row;
		row.Source = ++made;
		row.Frame = core::CFrame(core::Vector3{where(random), where(random) * 0.1f, where(random)});
		row.HalfExtent = {size(random), size(random), size(random)};
		return row;
	};
	for (int count = 0; count < 1500; ++count)
		world.Rows.push_back(fresh());
	std::vector<Ray> rays(1024);
	for (Ray &ray : rays)
		ray = Towards(
			{where(random), where(random) * 0.1f, where(random)},
			glm::normalize(glm::vec3(where(random), where(random) * 0.2f, where(random)))
		);

	// Things are replaced and moved in every frame, and in the middle twice as many come.
	uint32_t unlike = 0, hits = 0;
	for (int frame = 0; frame < 40; ++frame) {
		for (int change = 0; change < 40; ++change)
			world.Rows[random() % world.Rows.size()] = fresh();
		for (int change = 0; change < 40; ++change)
			world.Rows[random() % world.Rows.size()].Frame.Position.X += size(random);
		if (frame >= 15 && frame < 25)
			for (int count = 0; count < 150; ++count)
				world.Rows.push_back(fresh());
		if (frame == 32) world.Rows.resize(600);
		const GeometryRayBatch device = world.Ask(rays);
		if (frame % 4 != 3) continue;
		const GeometryRayBatch host = TraceGeometryRays(world.Fixture.Render, world.Now(), rays, WHOLE);
		CHECK(device.Complete);
		for (size_t index = 0; index < rays.size(); ++index) {
			const GeometryRayResult &a = device.Results[index], &b = host.Results[index];
			hits += b.Found ? 1 : 0;
			unlike += a.Found != b.Found || a.Source != b.Source ? 1 : 0;
		}
	}
	INFO(hits << " hits, " << unlike << " unlike");
	CHECK(hits > 2000);
	CHECK(unlike <= 2);

	// The host walks the same tree, so a world that never saw any of it has the last word.
	World still;
	still.Rows = world.Rows;
	const GeometryRayBatch device = world.Ask(rays);
	const GeometryRayBatch host = TraceGeometryRays(still.Fixture.Render, still.Now(), rays, WHOLE);
	unlike = 0;
	for (size_t index = 0; index < rays.size(); ++index) {
		const GeometryRayResult &a = device.Results[index], &b = host.Results[index];
		unlike += a.Found != b.Found || a.Source != b.Source ? 1 : 0;
	}
	CHECK(unlike <= 1);
}

// Joints are written every frame, moved or not. Only the bodies whose joints moved take a pose,
// and only what those changed is sent, also when that is more than ordinary uploads have.
TEST_CASE("only bodies that move are posed for rays", "[render][gpu][raytrace][.]") {
	World world;
	Renderer &renderer = world.Fixture.Render;
	constexpr uint32_t BODIES = 60, LARGE = 200;
	REQUIRE(renderer.AddMesh(core::Name("rays.body"), Sheet(12, 0.1f, true)));
	REQUIRE(renderer.AddMesh(core::Name("rays.large"), Sheet(LARGE, 0.1f, true)));
	for (uint32_t index = 0; index <= BODIES; ++index) {
		const bool large = index == BODIES;
		const float x = float(index % 10) * 1.2f - 5.4f, y = float(index / 10) * 1.2f - 3.0f;
		scene::DrawInstance &row = world.Add(
			large ? "rays.large" : "rays.body",
			core::CFrame({large ? 0.0f : x, large ? 0.0f : y, large ? -9.0f : -5.0f}),
			large ? core::Vector3{16, 16, 1} : core::Vector3{1, 1, 1}
		);
		row.SkinFirst = index * 2;
		row.SkinCount = 2;
	}
	std::vector<core::CFrame> joints((BODIES + 1) * 2);
	std::vector<Ray> rays;
	for (int y = 0; y < 48; ++y)
		for (int x = 0; x < 80; ++x)
			rays.push_back(
				Towards({float(x) * 0.17f - 6.7f, float(y) * 0.17f - 4.0f, 0}, {0.01f, 0.02f, -1})
			);

	const auto look = [&](uint64_t bodies, uint64_t triangles) {
		// Written again somewhere else, as an animator does.
		world.Joints = std::vector<core::CFrame>(joints);
		RayScene &scene = RaySceneFor(*RendererAccess::State(renderer), world.Now(), RayUse::Measure);
		const RayScene::Tally before = scene.Done;
		const GeometryRayBatch device = world.Ask(rays);
		const RayScene::Tally after = scene.Done;
		const GeometryRayBatch host = TraceGeometryRays(renderer, world.Now(), rays, WHOLE);
		CHECK(after.Poses - before.Poses == bodies);
		CHECK(after.Refits - before.Refits == bodies);
		CHECK(after.Refitted - before.Refitted == triangles);
		uint32_t unlike = 0, hits = 0;
		for (size_t index = 0; index < rays.size(); ++index) {
			const GeometryRayResult &a = device.Results[index], &b = host.Results[index];
			hits += b.Found ? 1 : 0;
			unlike += a.Found != b.Found || a.Source != b.Source || std::abs(a.Distance - b.Distance) > 1e-3f;
		}
		CHECK(hits > rays.size() / 2);
		CHECK(unlike <= 2);
		return after.Bytes - before.Bytes;
	};
	const uint64_t body = 12 * 12 * 2, sheet = uint64_t(LARGE) * LARGE * 2;
	world.Joints = joints;
	world.Ask(rays);
	for (int frame = 0; frame < 5; ++frame)
		CHECK(look(0, 0) == 0);
	const auto swing = [&](uint32_t index, float by) { joints[index * 2 + 1].Position.Z = by; };
	swing(7, 0.5f);
	CHECK(look(1, body) > 0);
	for (int frame = 0; frame < 3; ++frame) {
		for (uint32_t index = 0; index < BODIES; ++index)
			swing(index, 0.1f + 0.2f * float(frame) + 0.01f * float(index));
		look(BODIES, BODIES * body);
	}
	// One of eighty thousand triangles: the first upload of that size has a buffer of its own,
	// and those after it share one that is kept.
	for (int frame = 0; frame < 5; ++frame) {
		swing(BODIES, 0.3f * float(frame + 1));
		CHECK(look(1, sheet) > uint64_t(4) << 20);
	}
	CHECK(look(0, 0) == 0);
}

// A scene with an eye poses a body once it is off by enough to see, the near one always.
TEST_CASE("bodies are posed for an eye by how far off they look", "[render][gpu][raytrace][.]") {
	World world;
	Renderer &renderer = world.Fixture.Render;
	RendererAccess::Impl &state = *RendererAccess::State(renderer);
	constexpr uint32_t FAR = 24;
	// Three or four far ones fit into one update, and five in one that has saved up for it.
	constexpr uint32_t SIDE = 60;
	constexpr uint64_t TRIANGLES = uint64_t(SIDE) * SIDE * 2;
	constexpr float PIXELS = 500.0f;
	REQUIRE(renderer.AddMesh(core::Name("rays.body"), Sheet(12, 0.0f, true)));
	REQUIRE(renderer.AddMesh(core::Name("rays.far"), Sheet(SIDE, 0.0f, true)));
	for (uint32_t index = 0; index <= FAR; ++index) {
		scene::DrawInstance &row = world.Add(
			index == 0 ? "rays.body" : "rays.far",
			core::CFrame(
				{index == 0 ? 0.0f : float(index) * 2.0f - 25.0f,
				 index == 0 ? 0.0f : 6.0f,
				 index == 0 ? -4.0f : -50.0f}
			),
			core::Vector3{2, 2, 1}
		);
		row.SkinFirst = index * 2;
		row.SkinCount = 2;
	}
	world.Joints.assign((FAR + 1) * 2, {});
	RayScene &scene = RaySceneFor(state, world.Now(), RayUse::Light);
	const auto sync = [&] {
		const uint64_t before = scene.Done.Poses;
		scene.Thin({}, 0, {0, 0, 0}, PIXELS);
		scene.Sync(state, world.Now(), {});
		// What was chosen is not made to wait again.
		if (scene.Done.Poses > FAR + 1) CHECK(scene.Progress.PendingPoses == 0);
		return scene.Done.Poses - before;
	};
	const auto swing = [&](uint32_t index, float by) { world.Joints[index * 2 + 1].Position.Z = by; };
	const auto edge = [&](uint32_t slot) {
		// Straight at the middle of the edge the second joint moves.
		const GeometryHit hit = scene.Geometry.Closest(Towards(
			{slot == 0 ? 0.9999f : float(slot) * 2.0f - 25.0f + 0.9999f, slot == 0 ? 0.05f : 6.05f, 0},
			{0, 0, -1}
		));
		return hit.Found ? hit.Distance : 0.0f;
	};
	for (int update = 0; update < 200 && (!scene.Placed() || update < 20); ++update) {
		sync();
		// Trees may be built on other threads.
		SDL_Delay(1);
	}
	REQUIRE(scene.Placed());
	CHECK(scene.Done.Poses == FAR + 1);
	const float nearRest = edge(0), farRest = edge(5);
	REQUIRE(nearRest > 3.0f);
	REQUIRE(farRest > 48.0f);

	// Still, and shifted by less than an eighth of a pixel: nothing to do.
	CHECK(sync() == 0);
	for (uint32_t index = 0; index <= FAR; ++index)
		swing(index, 1e-4f);
	for (int update = 0; update < 8; ++update)
		CHECK(sync() == 0);
	CHECK(scene.Placed());

	// Two centimetres are four pixels near by and a fifth of one far off, where the bodies
	// were posed long ago: due at once, and as many as there is room for.
	for (uint32_t index = 0; index <= FAR; ++index)
		swing(index, -0.02f);
	uint64_t posed = sync();
	CHECK(posed >= 4);
	CHECK(posed <= 6);
	CHECK(edge(0) - nearRest > 0.015f);
	CHECK(scene.Placing());
	for (int update = 0; update < 20 && scene.Placing(); ++update)
		posed += sync();
	CHECK(posed == FAR + 1);
	CHECK(std::abs(edge(5) - farRest - 0.02f) < 2e-3f);

	// A body in front that never rests does not lose a turn to all those behind it, and they
	// get theirs.
	const uint64_t before = scene.Done.Refitted;
	constexpr int UPDATES = 60;
	for (int update = 0; update < UPDATES; ++update) {
		const float by = 0.4f * std::sin(float(update) * 0.3f);
		for (uint32_t index = 0; index <= FAR; ++index)
			swing(index, by);
		sync();
		CHECK(std::abs(edge(0) - (nearRest - by)) * PIXELS / 2.5f <= pose_error::SEEN + 0.05f);
	}
	CHECK(scene.Done.Refitted - before <= UPDATES * GeometryBudget{}.RefitTriangles + TRIANGLES);
	// Then all come to rest where they are, without a limit all at once.
	scene.Settle(state, world.Now());
	const float by = 0.4f * std::sin(float(UPDATES - 1) * 0.3f);
	for (uint32_t index = 1; index <= FAR; ++index)
		CHECK(std::abs(edge(index) - (farRest - by)) < 2e-3f);
	CHECK(sync() == 0);
}

TEST_CASE("geometry rays follow moves, edits, poses and cutouts", "[render][gpu][raytrace][.]") {
	World world;
	Renderer &renderer = world.Fixture.Render;
	const Ray ahead = Towards({0.2f, 0.1f, 0}, {0, 0, -1});

	// An empty world, then the default part.
	CHECK_FALSE(world.One(ahead).Found);
	world.Add(nullptr, core::CFrame({0, 0, -5}), {2, 2, 2});
	CHECK(std::abs(world.One(ahead).Distance - 4.0f) < 1e-3f);
	world.Rows[0].Frame.Position.Z = -7;
	const GeometryRayResult moved = world.One(ahead);
	CHECK(std::abs(moved.Distance - 6.0f) < 1e-3f);
	CHECK(moved.Normal.z > 0.999f);
	CHECK_FALSE(moved.BackFace);

	// A named mesh that is not here is absent; when it arrives it is hit, and an
	// edit of its vertices moves the hit.
	world.Rows.clear();
	world.Add("rays.edited", core::CFrame({0, 0, -5}), {2, 2, 2});
	GeometryRayBatch waiting = world.Ask({&ahead, 1});
	CHECK_FALSE(waiting.Results[0].Found);
	CHECK_FALSE(waiting.Complete);
	assets::MeshData sheet = Sheet(4, 0.0f);
	REQUIRE(renderer.AddMesh(core::Name("rays.edited"), sheet));
	// The sheet's own plane, after a box a unit deep is fitted to it.
	CHECK(std::abs(world.One(ahead).Distance - 5.0f) < 1e-3f);
	std::vector<float> positions;
	for (const assets::MeshVertex &vertex : sheet.Vertices)
		for (const float value : {vertex.Position[0], vertex.Position[1], 0.25f})
			positions.push_back(value);
	MeshVertexPatch patch;
	patch.Count = uint32_t(sheet.Vertices.size());
	patch.Positions = positions;
	patch.Fit = std::pair(core::Vector3{-0.5f, -0.5f, -0.5f}, core::Vector3{0.5f, 0.5f, 0.5f});
	REQUIRE(renderer.PatchMesh(core::Name("rays.edited"), patch));
	CHECK(std::abs(world.One(ahead).Distance - 4.5f) < 1e-3f);

	// A pose swings the sheet's right edge away from the ray and back.
	REQUIRE(renderer.AddMesh(core::Name("rays.posed"), Sheet(8, 0.0f, true)));
	world.Rows.clear();
	world.Add("rays.posed", core::CFrame({0, 0, -5}), {1, 1, 1}).SkinCount = 2;
	world.Joints = {{}, {}};
	const Ray edge = Towards({0.45f, 0.1f, 0}, {0, 0, -1});
	CHECK(std::abs(world.One(edge).Distance - 5.0f) < 1e-3f);
	world.Joints[1].Position.Z = 2;
	// The sheet is flat, so its box is stretched to the row's depth by its width.
	const float swung = world.One(edge).Distance;
	CHECK(swung < 4.5f);
	world.Joints[1].Position.Z = 0;
	CHECK(std::abs(world.One(edge).Distance - 5.0f) < 1e-3f);

	// A cutout lets a ray through its holes to what is behind.
	assets::TextureData halves;
	halves.Width = 2;
	halves.Height = 1;
	halves.Format = assets::TextureFormat::RGBA8;
	for (const uint8_t value : {255, 255, 255, 0, 255, 255, 255, 255})
		halves.Pixels.push_back(std::byte{value});
	REQUIRE(renderer.AddTexture(core::Name("rays.halves"), halves));
	world.Rows.clear();
	scene::DrawInstance &card = world.Add("rays.edited", core::CFrame({0, 0, -5}), {2, 2, 2});
	card.Texture = core::Name("rays.halves");
	card.Alpha = scene::AlphaMode::Transparency;
	card.AlphaCutoff = 0.5f;
	world.Add(nullptr, core::CFrame({0, 0, -9}), {4, 4, 2});
	CHECK(world.One(Towards({-0.5f, 0, 0}, {0, 0, -1})).Source == 2);
	CHECK(world.One(Towards({0.5f, 0, 0}, {0, 0, -1})).Source == 1);
	// A row gone from the list is gone from the answers.
	world.Rows.erase(world.Rows.begin());
	CHECK(world.One(Towards({0.5f, 0, 0}, {0, 0, -1})).Source == 2);
}

TEST_CASE("geometry ray batches are refused, bounded, late and spent", "[render][gpu][raytrace][.]") {
	World world;
	Renderer &renderer = world.Fixture.Render;
	world.Add(nullptr, core::CFrame({0, 0, -5}), {2, 2, 2});
	const Ray ray = Towards({0, 0, 0}, {0, 0, -1});

	CHECK(RayCapabilityOf(renderer, RayBackend::Software).Available);
	const RayCapability hardware = RayCapabilityOf(renderer, RayBackend::Hardware);
	CHECK_FALSE(hardware.Available);
	CHECK_FALSE(hardware.Reason.empty());

	const auto refused = [&](std::span<const Ray> rays) {
		CHECK_FALSE(QueueGeometryRays(renderer, world.Now(), rays).IsValid());
		CHECK(TraceGeometryRays(renderer, world.Now(), rays).Results.empty());
	};
	refused({});
	refused(std::vector<Ray>(MAXIMUM_GEOMETRY_RAYS + 1, ray));
	Ray bad = ray;
	bad.Origin.x = std::numeric_limits<float>::quiet_NaN();
	refused({&bad, 1});
	bad = ray;
	bad.Direction = {};
	refused({&bad, 1});
	bad = ray;
	bad.Maximum = -1.0f;
	refused({&bad, 1});

	// Without `Whole` a call does a frame's worth of work, which a small world is. Each batch is
	// large, so that the device is still busy with them when one is dropped and another asked.
	const std::vector<Ray> many(MAXIMUM_GEOMETRY_RAYS / 4, ray);
	std::vector<GeometryRayTicket> tickets;
	for (size_t index = 0; index < MAXIMUM_GEOMETRY_RAY_BATCHES; ++index) {
		tickets.push_back(QueueGeometryRays(renderer, world.Now(), many));
		CHECK(tickets.back().IsValid());
	}
	CHECK_FALSE(QueueGeometryRays(renderer, world.Now(), {&ray, 1}).IsValid());
	GeometryRayBatch batch;
	CHECK(CollectGeometryRays(renderer, {}, batch) == GeometryRayStatus::Unknown);
	const auto named = [&](uint64_t source) {
		return size_t(std::ranges::count(batch.Results, source, &GeometryRayResult::Source));
	};
	// The world moves on, and what is dropped does not make the next answer come before it is there.
	for (uint64_t source = 40; source < 44; ++source) {
		CAPTURE(source);
		DropGeometryRays(renderer, tickets.back());
		CHECK(CollectGeometryRays(renderer, tickets.back(), batch) == GeometryRayStatus::Unknown);
		world.Rows[0].Source = source;
		const GeometryRayTicket later = QueueGeometryRays(renderer, world.Now(), many);
		REQUIRE(later.IsValid());
		// Without a rest between two looks, which would hide an answer that came too soon.
		GeometryRayStatus status = GeometryRayStatus::Pending;
		for (const uint64_t from = SDL_GetTicks();
			 status == GeometryRayStatus::Pending && SDL_GetTicks() < from + 10000;)
			status = CollectGeometryRays(renderer, later, batch);
		REQUIRE(status == GeometryRayStatus::Ready);
		CHECK(batch.Complete);
		CHECK(named(source) == many.size());
		tickets.back() = QueueGeometryRays(renderer, world.Now(), many);
	}
	tickets.pop_back();
	// A late answer names the row it was asked about.
	for (const GeometryRayTicket ticket : tickets) {
		batch = world.Wait(ticket);
		REQUIRE(batch.Results.size() == many.size());
		CHECK(named(1) == many.size());
		CHECK(std::abs(batch.Results[0].Distance - 4.0f) < 1e-3f);
		CHECK(CollectGeometryRays(renderer, ticket, batch) == GeometryRayStatus::Unknown);
	}
	// A batch still waiting at shutdown is given back with the device.
	CHECK(QueueGeometryRays(renderer, world.Now(), {&ray, 1}).IsValid());
}
