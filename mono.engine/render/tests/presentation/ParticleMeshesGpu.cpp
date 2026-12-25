// Real-device proof that an emitter's mesh is drawn for each of its particles: as a
// solid in the surface images, turned, faded, shadowed and swapped as asked.

#include "../RenderFixture.hpp"
#include "nodes/MeshParticleLimit.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Part.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.render.particlemeshesgpu")
TEST_DEPENDS("engine.effects.particle_meshes")
TEST_DEPENDS("engine.render.particleorigingpu")

namespace {
	using namespace engine;
	using namespace engine::render::test;

	const std::array CAPTURED{"albedo", "normal", "material", "emissive", "tonemapped"};
	constexpr uint32_t SIDE = 160;

	// The default graph with a boundary that keeps the surface images for capture.
	void Install(render::Renderer &renderer) {
		auto document = graph::DefaultPbrDocument();
		const core::Name kind("particle-mesh-test-boundary");
		graph::NodeKindSpec boundary;
		boundary.Kind = kind;
		boundary.Scope = graph::NodeScope::Frame;
		boundary.Queue = graph::ExecutionQueue::Cpu;
		boundary.Category = graph::NodeCategory::Output;
		for (const char *image : CAPTURED)
			boundary.Inputs.push_back({.Name = core::Name(image), .Kind = graph::ResourceKind::Texture});
		if (graph::NodeCatalogue::Find(kind) == nullptr)
			REQUIRE(graph::RegisterNodeKind(std::move(boundary)));
		REQUIRE(renderer.InstallNodeHandler(kind, [](const graph::RunContext &) { return true; }));
		document.Record(
			{.Kind = graph::EditKind::AddNode,
			 .Name = kind,
			 .NodeKind = kind,
			 .Scope = graph::NodeScope::Frame}
		);
		for (const char *image : CAPTURED)
			document.Record(
				{.Kind = graph::EditKind::Reads, .Target = core::Name(image), .Key = core::Name(image)}
			);
		graph::RenderGraph pipeline;
		core::Name offender;
		REQUIRE(graph::Build(document, pipeline, offender) == graph::PipelineDocumentStatus::Ok);
		REQUIRE(renderer.SetPipeline(core::Name("particle-mesh-test"), pipeline));
	}

	// What `image` holds, clipped to four bytes a pixel, which not every one of them has.
	// An image may be larger than the view drawn in its corner.
	CapturedImage FourBytes(render::Renderer &renderer, const char *image, size_t slot) {
		auto *device = static_cast<SDL_GPUDevice *>(renderer.Backend().Device);
		const core::Name resource(image);
		SDL_GPUTextureCreateInfo info{};
		info.type = SDL_GPU_TEXTURETYPE_2D;
		info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
		info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
		info.width = info.height = SIDE;
		info.layer_count_or_depth = info.num_levels = 1;
		const std::unique_ptr<SDL_GPUTexture, TextureRelease> copy(
			render::gpu::CreateTexture(device, &info), {device}
		);
		REQUIRE(copy != nullptr);
		SDL_GPUBlitInfo blit{};
		blit.source.texture = static_cast<SDL_GPUTexture *>(renderer.ResourceTexture(resource, slot));
		REQUIRE(blit.source.texture != nullptr);
		blit.destination.texture = copy.get();
		blit.source.w = blit.source.h = blit.destination.w = blit.destination.h = SIDE;
		blit.load_op = SDL_GPU_LOADOP_DONT_CARE;
		blit.filter = SDL_GPU_FILTER_NEAREST;
		SDL_GPUCommandBuffer *command = SDL_AcquireGPUCommandBuffer(device);
		REQUIRE(command != nullptr);
		SDL_BlitGPUTexture(command, &blit);
		REQUIRE(SDL_SubmitGPUCommandBuffer(command));
		return CaptureTexture(renderer, copy.get(), resource, SIDE, SIDE, ImageFormat::Rgba8Unorm);
	}

	struct Pixel {
		int R = 0, G = 0, B = 0;
		bool operator==(const Pixel &) const = default;
	};

	Pixel At(const CapturedImage &image, uint32_t x, uint32_t y) {
		const auto *pixel =
			reinterpret_cast<const uint8_t *>(image.Bytes.data() + y * image.RowStrideBytes + x * 4);
		return {pixel[0], pixel[1], pixel[2]};
	}

	bool Red(const Pixel &pixel) {
		return pixel.R > 150 && pixel.G < 60 && pixel.B < 60;
	}

	// The pixels that pass, and the box around them.
	struct Region {
		size_t Count = 0;
		uint32_t Left = SIDE, Top = SIDE, Right = 0, Bottom = 0;
		uint32_t Width() const {
			return Count == 0 ? 0 : Right - Left + 1;
		}
		uint32_t Height() const {
			return Count == 0 ? 0 : Bottom - Top + 1;
		}
	};
	template <class Test> Region Find(const CapturedImage &image, Test &&test) {
		Region found;
		for (uint32_t y = 0; y < image.Height; ++y)
			for (uint32_t x = 0; x < image.Width; ++x) {
				if (!test(At(image, x, y))) continue;
				found.Count++;
				found.Left = std::min(found.Left, x);
				found.Right = std::max(found.Right, x);
				found.Top = std::min(found.Top, y);
				found.Bottom = std::max(found.Bottom, y);
			}
		return found;
	}

	size_t Darker(const CapturedImage &image, const CapturedImage &than) {
		size_t count = 0;
		for (uint32_t y = 0; y < image.Height; ++y)
			for (uint32_t x = 0; x < image.Width; ++x)
				count += At(image, x, y).G + 12 < At(than, x, y).G;
		return count;
	}
}

TEST_CASE("an emitter with a mesh draws solids", "[render][gpu][particles][particle-mesh][.]") {
	FixtureDevice fixture;
	fixture.Initialise();
	if (!fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	Install(fixture.Render);
	const core::Name cube("particle-mesh-test.Cube"), sphere("particle-mesh-test.Sphere"),
		rod("particle-mesh-test.Rod");
	REQUIRE(fixture.Render.AddMesh(cube, assets::MakeBuiltin(assets::BuiltinMesh::Cube)));
	REQUIRE(fixture.Render.AddMesh(sphere, assets::MakeBuiltin(assets::BuiltinMesh::Sphere)));
	// Eight times as tall as it is thick, and larger than the cube, which must not
	// matter.
	assets::MeshData stick = assets::MakeBuiltin(assets::BuiltinMesh::Cube);
	for (auto &vertex : stick.Vertices) {
		vertex.Position[0] *= 0.25f;
		vertex.Position[1] *= 2.0f;
		vertex.Position[2] *= 0.25f;
	}
	REQUIRE(fixture.Render.AddMesh(rod, stick));

	ecs::Store store("particle-mesh-gpu");
	effects::RegisterEffectClasses();
	effects::InstallParticles(store, 4096, 4096);
	store.ResourceMutable<effects::ParticleSystem>()->DeviceStepped = true;
	scene::PartDesc description;
	description.Simulated = false;
	description.Frame.Position = {0, 0, -10};
	description.Size = {0.01f, 0.01f, 0.01f};
	const ecs::Entity part = scene::MakePart(store, description);
	const ecs::Entity emitter = store.CreateInstance(ecs::Classes::Find(core::Name("ParticleEmitter")));
	REQUIRE(store.SetParent(emitter, part));
	const auto settings = [&]() -> effects::ParticleEmitter & {
		return *store.GetMutable<effects::ParticleEmitter>(emitter);
	};
	{
		auto &start = settings();
		start.Rate = 0;
		start.Lifetime = core::NumberRange{1000, 1000};
		start.Speed = core::NumberRange{0, 0};
		start.Size = core::NumberSequence{4};
		start.Shape = effects::ParticleShape::Box;
		start.Colour = core::ColorSequence{core::Color3{1, 0, 0}};
	}

	// A grey wall ten metres behind the emitter that fills the view.
	const render::SceneTarget target{SIDE, SIDE};
	std::array<scene::DrawInstance, 1> rows;
	rows[0].Source = 1;
	rows[0].Frame.Position = {0, 0, -20.5f};
	rows[0].HalfExtent = {40, 40, .5f};
	rows[0].Tint = {.4f, .4f, .4f};
	render::View view;
	view.World = 741;
	view.WorldName = core::Name("particle-mesh-gpu");
	view.Pipeline = core::Name("particle-mesh-test");
	view.Target = &target;
	view.Instances = rows;
	view.CameraFrame = core::CFrame::LookAt({0, 0, 0}, {0, 0, -1});
	view.Camera.NearPlane = .1f;
	view.Camera.FarPlane = 64;
	view.Camera.FieldOfViewRadians = 1.5707963f;
	view.OverrideLighting = true;
	view.Lighting.Ambient = {.5f, .5f, .5f};
	view.Lighting.OutdoorAmbient = view.Lighting.Ambient;
	view.Lighting.Direct = {};

	render::ParticleFrame particles;
	render::FrameResult frame;
	const auto draw = [&](const char *image, float seconds = 0.0f) {
		scene::ResolveAttachments(store);
		effects::RefreshEmitters(store);
		(void)effects::StepParticles(store, seconds);
		store.ClearChanges();
		render::CollectParticleBatches(store, particles);
		view.Particles = particles.Batches;
		view.ParticleRevision = particles.Revision;
		view.ParticleLayoutRevision = particles.LayoutRevision;
		view.ParticleResidentRevision = particles.ResidentRevision;
		view.ParticleBlocks = particles.BlockCount;
		view.ParticlePool = particles.Pool;
		view.ParticleOrigin = particles.Origin;
		view.ParticleDelta = seconds;
		view.Damage.Scene = true;
		render::OverlayImage overlay;
		frame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		return FourBytes(fixture.Render, image, view.Slot);
	};
	const auto write = [&](const char *name, const auto &value) {
		REQUIRE(store.SetProperty(emitter, core::Name(name), &value, sizeof(value)));
	};
	const CapturedImage bare = draw("tonemapped");
	const CapturedImage bareNormal = draw("normal");
	CHECK_FALSE(frame.Ran(core::Name("particle-meshes")));

	// One cube four metres across, square to the eye: its face is eight metres away,
	// which is ten pixels a metre.
	write("Mesh", cube);
	write("MeshSpinAxis", core::Vector3{0, 1, 0});
	write("MeshRoughness", 0.25f);
	write("MeshMetalness", 1.0f);
	REQUIRE(effects::EmitParticles(store, emitter, 1));
	(void)draw("albedo", 1.0f / 60.0f);
	const Region face = Find(draw("albedo"), Red);
	CHECK(frame.Ran(core::Name("particle-meshes")));
	CHECK(frame.ParticlesDrawn >= 1);
	INFO("face " << face.Width() << " by " << face.Height() << ", " << face.Count << " pixels");
	CHECK(face.Width() >= 38);
	CHECK(face.Width() <= 42);
	CHECK(face.Height() >= 38);
	CHECK(face.Height() <= 42);
	CHECK(face.Count == size_t(face.Width()) * face.Height());

	SECTION("it is a surface like any other") {
		// Facing the eye, with the roughness and metalness asked for.
		const Pixel normal = At(draw("normal"), SIDE / 2, SIDE / 2);
		CHECK(std::abs(normal.R - 128) <= 2);
		CHECK(std::abs(normal.G - 128) <= 2);
		CHECK(normal.B >= 253);
		const Pixel material = At(draw("material"), SIDE / 2, SIDE / 2);
		CHECK(std::abs(material.R - 64) <= 2);
		CHECK(material.G >= 253);
		CHECK(Find(draw("emissive"), Red).Count == 0);
		settings().LightEmission = 1.0f;
		CHECK(Find(draw("emissive"), Red).Count == face.Count);
	}

	SECTION("it dissolves instead of blending") {
		settings().Transparency = core::NumberSequence{0.5f};
		const Region half = Find(draw("albedo", 1.0f / 60.0f), Red);
		CHECK(half.Count > face.Count * 45 / 100);
		CHECK(half.Count < face.Count * 55 / 100);
		CHECK(half.Width() >= face.Width() - 2);
		settings().Transparency = core::NumberSequence{1.0f};
		CHECK(Find(draw("albedo", 1.0f / 60.0f), Red).Count == 0);
	}

	SECTION("distance swaps the mesh and then stops it") {
		write("FarMesh", sphere);
		write("MeshFarDistance", 1000.0f);
		CHECK(Find(draw("albedo"), Red).Count == face.Count);
		write("MeshFarDistance", 0.0f);
		const Region ball = Find(draw("albedo"), Red);
		CHECK(ball.Count < face.Count);
		CHECK(ball.Count > face.Count / 2);
		CHECK_FALSE(Red(At(draw("albedo"), ball.Left, ball.Top)));
		// Nothing has settled where the emitter's box says it is until a whole life
		// has passed, so only short-lived ones can be put away by distance.
		settings().Lifetime = core::NumberRange{0.5f, 0.5f};
		effects::ClearParticles(store, emitter);
		settings().Rate = 30;
		for (int tick = 0; tick < 90; ++tick)
			(void)draw("albedo", 1.0f / 60.0f);
		CHECK(Find(draw("albedo"), Red).Count > 0);
		write("MeshMaxDistance", 3.0f);
		CHECK(Find(draw("albedo"), Red).Count == 0);
		CHECK(frame.Culled > 0);
		// With parallel rays only the height of the picture counts: twenty metres is what
		// a lens of 70 degrees sees from 14.3.
		view.Camera.Projection = scene::CameraProjection::Orthographic;
		view.Camera.OrthographicSize = 20.0f;
		view.Camera.FarPlane = 4000.0f;
		for (const float stand : {40.0f, 1990.0f}) {
			INFO("camera " << stand + 10.0f << " metres away");
			view.CameraFrame = core::CFrame(core::Vector3{0, 0, stand});
			write("MeshMaxDistance", 15.5f);
			CHECK(Find(draw("albedo"), Red).Count > 0);
			write("MeshMaxDistance", 13.0f);
			CHECK(Find(draw("albedo"), Red).Count == 0);
		}
		view.Camera.Projection = scene::CameraProjection::Perspective;
		view.CameraFrame = core::CFrame{};
		write("MeshMaxDistance", 0.0f);
		CHECK(Find(draw("albedo"), Red).Count > 0);
	}

	SECTION("each turns its own way, or along its velocity") {
		// A rod turned about the line of sight by a quarter lies down.
		write("Mesh", rod);
		const Region upright = Find(draw("albedo"), Red);
		CHECK(upright.Height() > upright.Width() * 5);
		write("MeshSpinAxis", core::Vector3{0, 0, 1});
		settings().Rotation = core::NumberRange{90, 90};
		effects::ClearParticles(store, emitter);
		(void)draw("albedo");
		REQUIRE(effects::EmitParticles(store, emitter, 1));
		(void)draw("albedo", 1.0f / 60.0f);
		const Region lying = Find(draw("albedo"), Red);
		CHECK(lying.Width() > lying.Height() * 5);

		// Along a velocity to the right, whatever it was turned.
		settings().Rotation = core::NumberRange{0, 0};
		settings().Orientation = effects::ParticleOrientation::VelocityParallel;
		settings().EmissionDirection = scene::NormalId::Right;
		settings().Speed = core::NumberRange{0.5f, 0.5f};
		effects::ClearParticles(store, emitter);
		(void)draw("albedo");
		REQUIRE(effects::EmitParticles(store, emitter, 1));
		(void)draw("albedo", 1.0f / 60.0f);
		const Region flying = Find(draw("albedo"), Red);
		CHECK(flying.Width() > flying.Height() * 5);

		// Squashed it is thicker and shorter.
		settings().Squash = core::NumberSequence{-1.0f};
		const Region squashed = Find(draw("albedo", 1.0f / 60.0f), Red);
		CHECK(squashed.Width() < flying.Width());
		CHECK(squashed.Height() > flying.Height());
	}

	SECTION("too many triangles cost the furthest emitter its mesh, then its particles") {
		// The cube with enough triangles for the test. The ones added have no area, so they
		// count and draw nothing: hundreds of cubes over each other are dear for a device.
		assets::MeshData dense = assets::MakeBuiltin(assets::BuiltinMesh::Cube);
		constexpr uint32_t FACES = 5'000;
		dense.Indices.resize(size_t(FACES) * 3, dense.Indices.front());
		const core::Name heavy("particle-mesh-test.Heavy");
		REQUIRE(fixture.Render.AddMesh(heavy, dense));
		settings().Size = core::NumberSequence{1.5f};
		// The near one stands on the left and the far one, green, on the right.
		description.Frame.Position = {8, 0, -16};
		const ecs::Entity behind = scene::MakePart(store, description);
		const ecs::Entity other = store.CreateInstance(ecs::Classes::Find(core::Name("ParticleEmitter")));
		REQUIRE(store.SetParent(other, behind));
		*store.GetMutable<effects::ParticleEmitter>(other) = settings();
		store.GetMutable<effects::ParticleEmitter>(other)->Colour =
			core::ColorSequence{core::Color3{0, 1, 0}};
		store.GetMutable<scene::Transform>(part)->Frame.Position = {-4, 0, -10};
		effects::ClearParticles(store, emitter);
		(void)draw("albedo");
		const auto green = [](const Pixel &pixel) { return pixel.G > 150 && pixel.R < 60 && pixel.B < 60; };
		const auto mesh = [&](ecs::Entity of, core::Name near, core::Name far) {
			effects::ParticleMesh wanted;
			wanted.Mesh = near;
			wanted.FarMesh = far;
			wanted.FarDistance = 1000.0f;
			wanted.SpinAxis = {0, 1, 0};
			store.Set(of, wanted);
		};
		constexpr uint32_t EACH = 600;
		for (const ecs::Entity one : {emitter, other}) {
			mesh(one, cube, {});
			REQUIRE(effects::EmitParticles(store, one, EACH));
		}
		(void)draw("albedo", 1.0f / 60.0f);
		const CapturedImage light = draw("albedo");
		const size_t reds = Find(light, Red).Count, greens = Find(light, green).Count;
		CHECK(reds > 150);
		CHECK(greens > 60);
		const uint32_t everything = frame.ParticlesDrawn, culled = frame.Culled;
		const auto counted = [](std::string_view name) {
			const auto counter = core::Metrics::Get(name);
			return counter ? uint64_t(counter->Value) : uint64_t(0);
		};
		const uint64_t cutBefore = counted("render.particles.mesh_cut"),
					   farBefore = counted("render.particles.mesh_made_far");
		CHECK(everything >= 2 * EACH);

		// Too many for one picture: the near one is whole and the far one is not.
		mesh(emitter, heavy, {});
		mesh(other, heavy, {});
		const CapturedImage cut = draw("albedo");
		INFO(everything << " particles, then " << frame.ParticlesDrawn << " of " << frame.Triangles);
		CHECK(Find(cut, Red).Count == reds);
		CHECK(frame.ParticlesDrawn < everything);
		CHECK(frame.Culled + frame.ParticlesDrawn == culled + everything);
		CHECK(frame.Triangles <= render::MAXIMUM_MESH_PARTICLE_TRIANGLES + 1000);
		// The numbers an author reads say how many, once for each picture over the limit.
		const uint64_t cutAfter = counted("render.particles.mesh_cut");
		CHECK(cutAfter - cutBefore >= everything - frame.ParticlesDrawn);
		CHECK(counted("render.particles.mesh_made_far") == farBefore);

		// With a cheap mesh for afar it is whole again.
		mesh(other, heavy, cube);
		const CapturedImage swapped = draw("albedo");
		CHECK(Find(swapped, Red).Count == reds);
		CHECK(Find(swapped, green).Count == greens);
		CHECK(counted("render.particles.mesh_cut") == cutAfter);
		CHECK(counted("render.particles.mesh_made_far") >= farBefore + EACH);
	}

	SECTION("too many over each other are drawn with fewer") {
		// A speck in the middle of a large box, which counts as if it filled it. So the picture
		// says how many there are where large solids would only hide each other.
		assets::MeshData speck = assets::MakeBuiltin(assets::BuiltinMesh::Cube);
		for (auto &vertex : speck.Vertices)
			for (float &along : vertex.Position)
				along *= 0.05f;
		for (const float corner : {-0.5f, 0.5f}) {
			const auto last = uint32_t(speck.Vertices.size());
			speck.Vertices.push_back(speck.Vertices.front());
			std::ranges::fill(speck.Vertices.back().Position, corner);
			speck.Indices.insert(speck.Indices.end(), 3, last);
		}
		const core::Name wide("particle-mesh-test.Speck");
		REQUIRE(fixture.Render.AddMesh(wide, speck));
		write("Mesh", wide);
		store.GetMutable<scene::Bounds>(part)->HalfExtent = {6, 6, 1};
		const auto counted = [] {
			const auto counter = core::Metrics::Get("render.particles.thinned");
			return counter ? uint64_t(counter->Value) : uint64_t(0);
		};
		const uint64_t before = counted();
		const auto specks = [&](uint32_t count) {
			effects::ClearParticles(store, emitter);
			(void)draw("albedo");
			REQUIRE(effects::EmitParticles(store, emitter, count));
			(void)draw("albedo", 1.0f / 60.0f);
			return Find(draw("albedo"), Red).Count;
		};
		const size_t few = specks(200), within = specks(400);
		CHECK(counted() == before);
		const size_t crowd = specks(2400);
		INFO(few << ", " << within << " and " << crowd << " pixels, " << frame.ParticlesDrawn << " drawn");
		CHECK(within > few * 3 / 2);
		// Six times as many look like the most that are allowed, neither like all of them nor
		// like a handful.
		CHECK(crowd > within);
		CHECK(crowd < within * 3 / 2);
		CHECK(counted() > before);
	}

	SECTION("it shades the wall behind it") {
		view.Lighting.Direct = {1, 1, 1};
		view.Lighting.Direction = core::Vector3{0.4f, 0, -1}.Unit();
		write("MeshCastShadow", false);
		const CapturedImage lit = draw("tonemapped");
		write("MeshCastShadow", true);
		const CapturedImage shaded = draw("tonemapped");
		// Four metres square at twenty is sixteen pixels a side, some of it behind the cube.
		CHECK(Darker(shaded, lit) > 60);
		CHECK(Darker(lit, shaded) < 20);
	}

	SECTION("without its mesh it is a picture again") {
		write("Mesh", core::Name{});
		(void)draw("albedo", 1.0f / 60.0f);
		CHECK_FALSE(frame.Ran(core::Name("particle-meshes")));
		CHECK(Find(draw("albedo"), Red).Count == 0);
		effects::ClearParticles(store, emitter);
		(void)draw("tonemapped");
		CHECK(draw("tonemapped").Bytes == bare.Bytes);
		CHECK(draw("normal").Bytes == bareNormal.Bytes);
	}
}
