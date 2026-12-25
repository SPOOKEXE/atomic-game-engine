// A village in a forest, seen by a client that holds only the cells round it:
// what the baked proxies keep on screen, what they cost, and how much the picture
// jumps when a cell takes over from its proxy.
//
// `LAND_PICTURES=<folder>` writes every picture and the numbers.

#include <engine/assets/Builtin.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/CellBake.hpp>
#include <engine/game/CellProxies.hpp>
#include <engine/game/CellStreamer.hpp>
#include <engine/game/Game.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/capture/FrameCapture.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <SDL3/SDL.h>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <client/Replicated.hpp>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <numbers>
#include <string>
#include <vector>

TEST_SUITE_ID("client.streamedland.render")
TEST_DEPENDS("client.replicated")
TEST_DEPENDS("engine.game.cellproxies")

namespace {
	using namespace engine;
	using core::Name;
	using core::Vector3;
	using ecs::Entity;
	using ecs::Store;

	constexpr float CELL = 64.0f;
	constexpr int ACROSS = 16;
	constexpr float HALF = CELL * ACROSS / 2.0f;
	constexpr float STEP = 0.05f;

	struct Chance {
		uint32_t State = 17;
		float operator()(float low, float high) {
			State ^= State << 13, State ^= State >> 17, State ^= State << 5;
			return low + (high - low) * float(State >> 8) / float(1u << 24);
		}
	};

	// A crown two metres across: cards of leaves turned every way, lit as the ball
	// they fill.
	assets::MeshData Crown() {
		assets::MeshData mesh;
		Chance chance;
		for (int card = 0; card < 90; ++card) {
			const float up = chance(-1.0f, 1.0f), turn = chance(0.0f, 2.0f * std::numbers::pi_v<float>);
			const float flat = std::sqrt(1.0f - up * up);
			const Vector3 out{flat * std::cos(turn), up, flat * std::sin(turn)};
			const Vector3 at = out * chance(0.45f, 0.8f);
			const Vector3 side =
				Vector3{chance(-1, 1), chance(-1, 1), chance(-1, 1)}.Cross(out).Unit() * 0.28f;
			const Vector3 tall = (out + Vector3{chance(-1, 1), chance(-1, 1), chance(-1, 1)} * 0.6f)
									 .Unit()
									 .Cross(side)
									 .Unit() *
								 0.28f;
			const auto base = uint32_t(mesh.Vertices.size());
			for (const auto &[u, v] : {std::pair{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}}) {
				const Vector3 corner = at + side * (u * 2.0f - 1.0f) + tall * (v * 2.0f - 1.0f);
				assets::MeshVertex vertex{};
				vertex.Position[0] = corner.X, vertex.Position[1] = corner.Y, vertex.Position[2] = corner.Z;
				vertex.Normal[0] = out.X, vertex.Normal[1] = out.Y, vertex.Normal[2] = out.Z;
				vertex.TexCoord[0] = u, vertex.TexCoord[1] = v;
				mesh.Vertices.push_back(vertex);
			}
			for (const uint32_t index : {0u, 1u, 2u, 0u, 2u, 3u, 0u, 2u, 1u, 0u, 3u, 2u})
				mesh.Indices.push_back(base + index);
		}
		assets::Submesh leaves;
		leaves.IndexCount = uint32_t(mesh.Indices.size());
		leaves.Texture = "land/leaves.atex";
		mesh.Submeshes = {leaves};
		mesh.ComputeBounds();
		return mesh;
	}

	// Pointed leaves on nothing.
	assets::TextureData Leaves() {
		constexpr uint32_t SIDE = 64;
		assets::TextureData out;
		out.Width = out.Height = SIDE;
		std::vector<std::array<uint8_t, 4>> texels(SIDE * SIDE, {58, 92, 30, 0});
		Chance chance;
		for (int leaf = 0; leaf < 34; ++leaf) {
			const float x = chance(8, 56), y = chance(8, 56), turn = chance(0.0f, 6.28f),
						shade = chance(0.7f, 1.35f);
			for (uint32_t row = 0; row < SIDE; ++row)
				for (uint32_t column = 0; column < SIDE; ++column) {
					const float dx = float(column) - x, dy = float(row) - y;
					const float along = (dx * std::cos(turn) + dy * std::sin(turn)) / 10.0f;
					const float across = (dy * std::cos(turn) - dx * std::sin(turn)) / 4.5f;
					if (std::abs(across) + along * along > 1.0f) continue;
					texels[row * SIDE + column] = {
						uint8_t(62 * shade), uint8_t(104 * shade), uint8_t(30 * shade), 255
					};
				}
		}
		for (const auto &texel : texels)
			for (const uint8_t channel : texel)
				out.Pixels.push_back(std::byte(channel));
		return out;
	}

	struct Land {
		assets::MeshData CrownMesh = Crown();
		assets::TextureData LeafPicture = Leaves();
		game::CellProxyReport Proxies;
		std::map<std::string, std::vector<std::byte>, std::less<>> Shelf;
		std::string Document;
		size_t Parts = 0;
		double BakeSeconds = 0.0;

		template <class T> static void Set(Store &store, Entity part, const char *property, const T &value) {
			REQUIRE(store.SetProperty(part, Name(property), &value, sizeof(T)));
		}

		Entity Part(
			Store &store,
			Entity parent,
			const char *kind,
			const core::CFrame &frame,
			const Vector3 &size,
			const core::Color3 &colour
		) {
			const Entity part = store.CreateInstance(ecs::Classes::Find(Name(kind)), "Piece");
			REQUIRE(store.SetParent(part, parent));
			Set(store, part, "Size", size);
			Set(store, part, "CFrame", frame);
			Set(store, part, "Color", colour);
			Set(store, part, "Anchored", true);
			for (const char *off : {"CanCollide", "CanQuery", "CanTouch"})
				Set(store, part, off, false);
			Parts++;
			return part;
		}

		void House(Store &store, Entity parent, const core::CFrame &at, Chance &chance) {
			const Entity house = store.CreateInstance(ecs::Classes::Find(Name("Model")), "House");
			REQUIRE(store.SetParent(house, parent));
			const float tall = chance(4.0f, 7.0f), warm = chance(0.75f, 1.0f);
			const core::Color3 wall{0.72f * warm, 0.62f * warm, 0.48f}, roof{0.42f, 0.17f * warm, 0.12f};
			const auto piece = [&](Vector3 middle, Vector3 size, core::Color3 colour, float lean = 0.0f) {
				core::CFrame place = core::CFrame::Angles(lean, 0.0f, 0.0f);
				place.Position = middle;
				(void)Part(store, house, "Part", at * place, size, colour);
			};
			piece({0.0f, tall / 2, 0.0f}, {12.0f, tall, 8.0f}, wall);
			piece({0.0f, tall + 1.3f, 2.3f}, {13.0f, 0.4f, 6.2f}, roof, 0.62f);
			piece({0.0f, tall + 1.3f, -2.3f}, {13.0f, 0.4f, 6.2f}, roof, -0.62f);
			piece({3.5f, tall + 2.6f, 1.0f}, {1.1f, 3.0f, 1.1f}, {0.3f, 0.26f, 0.24f});
			piece({0.0f, 1.2f, -4.05f}, {1.6f, 2.4f, 0.2f}, {0.2f, 0.12f, 0.07f});
			for (const float x : {-3.8f, 3.8f})
				piece({x, 2.2f, -4.05f}, {1.8f, 1.5f, 0.2f}, {0.12f, 0.16f, 0.22f});
		}

		void Tree(Store &store, Entity parent, const Vector3 &at, Chance &chance) {
			const Entity tree = store.CreateInstance(ecs::Classes::Find(Name("Model")), "Tree");
			REQUIRE(store.SetParent(tree, parent));
			const float tall = chance(3.0f, 6.0f), wide = chance(4.0f, 7.0f), green = chance(0.75f, 1.0f);
			(void)Part(
				store,
				tree,
				"Part",
				core::CFrame(at + Vector3{0.0f, tall / 2, 0.0f}),
				{0.5f, tall, 0.5f},
				{0.24f, 0.16f, 0.1f}
			);
			core::CFrame frame = core::CFrame::Angles(0.0f, chance(0.0f, 6.28f), 0.0f);
			frame.Position = at + Vector3{0.0f, tall + wide * 0.4f, 0.0f};
			const Entity crown = Part(
				store, tree, "MeshPart", frame, {wide, wide * 1.15f, wide}, {green, green, green * 0.8f}
			);
			Set(store, crown, "MeshId", Name("land/crown.amesh"));
			Set(store, crown, "AlphaMode", Name("Transparency"));
		}

		Land() {
			game::RegisterGameClasses();
			world::Universe universe;
			const world::WorldId id = universe.Create({.Name = Name("Land")});
			std::string error;
			universe.Enter(id, [&](Store &store) {
				const Entity workspace = scene::InstallServices(store);
				const Entity service = scene::WorldStreamingServiceOf(store);
				Set(store, service, "CellSize", Vector3{CELL, 256.0f, CELL});
				Set(store, service, "Enabled", true);
				Set(store, service, "FarPlaceholderRange", 400.0f);
				const Entity ground = Part(
					store,
					workspace,
					"Part",
					core::CFrame(Vector3{0.0f, -0.5f, 0.0f}),
					{2.0f * HALF + 200.0f, 1.0f, 2.0f * HALF + 200.0f},
					{0.16f, 0.25f, 0.09f}
				);
				Set(store, ground, "StreamingMode", Name("AlwaysLoaded"));
				Chance chance;
				for (int x = 0; x < ACROSS; ++x)
					for (int z = 0; z < ACROSS; ++z) {
						const Vector3 low{float(x) * CELL - HALF, 0.0f, float(z) * CELL - HALF};
						const bool village = std::hypot(low.X + 32.0f, low.Z + 32.0f) < 130.0f;
						if (village)
							for (int house = 0; house < 4; ++house) {
								core::CFrame at = core::CFrame::Angles(
									0.0f, float(house / 2) * std::numbers::pi_v<float>, 0.0f
								);
								at.Position = low + Vector3{
														16.0f + 32.0f * float(house % 2),
														0.0f,
														16.0f + 32.0f * float(house / 2)
													};
								House(store, workspace, at, chance);
							}
						for (int tree = 0; tree < (village ? 3 : 24); ++tree)
							Tree(
								store,
								workspace,
								low +
									Vector3{
										(float(tree % 5) + chance(0.1f, 0.9f)) * CELL / 5.0f,
										0.0f,
										village ? chance(29.0f, 35.0f)
												: (float(tree / 5) + chance(0.1f, 0.9f)) * CELL / 5.0f
									},
								chance
							);
					}
				(void)scene::DeclareCells(store);
				store.Each<scene::StreamingCellDeclaration>([](Entity,
															   scene::StreamingCellDeclaration &cell) {
					cell.Policy = world::CellPolicy::PresentationOnly;
				});
				const auto start = std::chrono::steady_clock::now();
				game::CellProxyBaker baker(
					store,
					"Land",
					{[this](Name name) { return name == Name("land/crown.amesh") ? &CrownMesh : nullptr; },
					 [this](Name name) { return name == Name("land/leaves.atex") ? &LeafPicture : nullptr; }}
				);
				while (baker.Done() < baker.Total())
					baker.Advance(16);
				BakeSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
				REQUIRE(baker.Finish(store, {}, error));
				Proxies = baker.Report();
				game::CellBakeReport report;
				const bool whole = game::BakeCells(store, "Land", nullptr, report, error);
				INFO(error);
				REQUIRE(whole);
				for (const game::BakedCell &cell : report.Cells)
					Shelf[cell.Content] = cell.Bytes;
			});
			Document = game::WriteWorldDocument(
				universe, id, error, nullptr, std::numeric_limits<size_t>::max(), true
			);
			INFO(error);
			REQUIRE(error.empty());
		}
	};

	// How a client is to hold the land.
	struct Holding {
		float Range = 160.0f;
		bool StandIns = true;
		float Fade = 0.5f;
		float Grace = 0.0f;
	};

	// One client's copy of it, drawn as a replica is.
	struct Visitor {
		world::Universe Worlds;
		world::WorldId World;
		ecs::Scheduler Systems;
		std::shared_ptr<script::Runtime> Scripts;
		game::CellStreamer Streamer;
		std::map<uint64_t, std::string> Open;
		uint64_t Next = 1;
		game::CellSource Source;

		Visitor(const Land &land, const Holding &holding) {
			std::string error;
			World = game::ReadWorldDocument(Worlds, land.Document, {}, error);
			INFO(error);
			REQUIRE(World.IsValid());
			Source = {
				[&land](std::string_view name) { return land.Shelf.contains(name); },
				[this](std::string_view name) {
					Open.emplace(Next, std::string(name));
					return Next++;
				},
				[](uint64_t) { return game::CellFetch::Ready; },
				[this, &land](uint64_t request) -> std::optional<std::vector<std::byte>> {
					return land.Shelf.at(Open.at(request));
				},
				[](uint64_t) {},
			};
			Worlds.Enter(World, [&](Store &store) {
				store.RemoveResource<game::CellPartition>();
				auto settings = *store.Get<scene::StreamingSettings>(scene::WorldStreamingServiceOf(store));
				settings.SceneryFromBundles = true;
				settings.PlaceholderFade = holding.Fade;
				settings.GraceSeconds = holding.Grace;
				store.Set(scene::WorldStreamingServiceOf(store), settings);
				if (!holding.StandIns)
					store.Each<scene::StreamingCellDeclaration>([](Entity,
																   scene::StreamingCellDeclaration &cell) {
						cell.Placeholder = cell.FarPlaceholder = ecs::NULL_ENTITY;
					});
				Scripts = client::BuildReplicatedWorld(store, Systems, {});
			});
			SetRange(holding.Range);
		}

		void SetRange(float range) {
			Worlds.Enter(World, [&](Store &store) {
				auto settings = *store.Get<scene::StreamingSettings>(scene::WorldStreamingServiceOf(store));
				settings.StreamingRange = range;
				settings.LeaveRange = range + CELL * 0.5f;
				settings.MaximumActiveCells = 4096;
				store.Set(scene::WorldStreamingServiceOf(store), settings);
			});
			Range = range;
		}

		// One frame's streaming and collecting. @return Whether every wanted cell is in.
		bool Tick(const Vector3 &eye) {
			bool settled = false;
			Worlds.Enter(World, [&](Store &store) {
				store.AdvanceTick(STEP);
				world::InterestSource source;
				source.Name = Name("camera");
				source.Position = eye;
				source.EnterRange = Range;
				source.LeaveRange = Range + CELL * 0.5f;
				Streamer.Tick(store, &Source, {&source, 1});
				store.SetFrame(STEP, 0.0f);
				Systems.RunPhases(store, ecs::Phase::PreRender, ecs::Phase::PreRender);
				settled = Streamer.State().Cells[size_t(world::CellState::Active)] == Streamer.State().Wanted;
			});
			return settled;
		}

		float Range = 0.0f;
	};

	using Picture = std::vector<uint8_t>;

	// The mean difference of a channel, of 255.
	double Apart(const Picture &a, const Picture &b) {
		REQUIRE(a.size() == b.size());
		double sum = 0.0;
		for (size_t pixel = 0; pixel + 3 < a.size(); pixel += 4)
			for (size_t channel = 0; channel < 3; ++channel)
				sum += std::abs(int(a[pixel + channel]) - int(b[pixel + channel]));
		return sum / (double(a.size()) * 0.75);
	}

	struct Screen {
		bool Video = SDL_Init(SDL_INIT_VIDEO);
		render::Renderer Render;
		render::SceneTarget Target{1280, 720};
		render::OverlayImage Overlay;
		Name Pipeline{"land"};
		render::FrameResult Last;
		double Seconds = 0.0;

		Screen() {
			REQUIRE(Video);
			REQUIRE(Render.Initialise(nullptr));
			graph::RenderGraph graph;
			Name offender;
			REQUIRE(
				graph::Build(graph::DefaultPbrDocument(), graph, offender) ==
				graph::PipelineDocumentStatus::Ok
			);
			REQUIRE(Render.SetPipeline(Pipeline, graph));
		}
		~Screen() {
			Render.Shutdown();
			SDL_QuitSubSystem(SDL_INIT_VIDEO);
		}

		Picture Take(Visitor &visitor, const core::CFrame &eye, const std::string &name) {
			Picture out;
			visitor.Worlds.Enter(visitor.World, [&](Store &store) {
				const auto *draw = store.Resource<render::DrawList>();
				REQUIRE(draw != nullptr);
				render::View view;
				view.World = 77;
				view.WorldName = Name("Land");
				view.Pipeline = Pipeline;
				view.Target = &Target;
				view.CameraFrame = eye;
				view.Camera.FarPlane = 3000.0f;
				view.Instances = draw->Instances;
				view.JointFrames = draw->JointFrames;
				view.OverrideLighting = true;
				view.Lighting.EnvironmentState.Skybox = scene::SkyboxSource::Compute;
				view.Lighting.Direct = {1.9f, 1.75f, 1.4f};
				view.Lighting.Direction = Vector3{-0.62f, -0.55f, -0.35f}.Unit();
				view.Lighting.Ambient = {0.1f, 0.12f, 0.16f};
				view.Lighting.OutdoorAmbient = {0.16f, 0.2f, 0.26f};
				Render.SetAnimationTime(Seconds);
				if (const char *folder = std::getenv("LAND_PICTURES"); folder != nullptr && !name.empty())
					render::RequestSceneCapture(Render, std::filesystem::path(folder) / (name + ".bmp"), 0);
				const uint64_t token =
					render::RequestSceneCapture(Render, render::SceneCaptureRequest{.ViewSlot = 0});
				Last = Render.Render({&view, 1}, Overlay, nullptr, true);
				REQUIRE(Last.Submitted);
				auto taken = render::TakeSceneCapture(Render, token);
				REQUIRE(taken);
				out = std::move(taken->Pixels);
			});
			return out;
		}
	};
}

TEST_CASE(
	"a forest and its village stay in sight while their cells are not loaded",
	"[client][streaming][proxy][render][gpu]"
) {
	parallel::Jobs::Start(3u);
	{
		const Land land;
		Screen screen;
		REQUIRE(screen.Render.AddTexture(Name("land/leaves.atex"), land.LeafPicture));
		REQUIRE(screen.Render.AddMesh(Name("land/crown.amesh"), land.CrownMesh));
		const uint64_t bare = screen.Render.MemoryStatistics().LiveBytes;
		uint64_t triangles = 0, blocks = 0;
		for (const game::BakedProxy &proxy : land.Proxies.Baked) {
			core::ByteReader meshBytes(proxy.MeshBytes), pictureBytes(proxy.PictureBytes);
			assets::MeshData mesh;
			assets::TextureData picture;
			REQUIRE(assets::Mesh::Read(meshBytes, mesh));
			REQUIRE(assets::Texture::Read(pictureBytes, picture));
			REQUIRE(screen.Render.AddTexture(Name(proxy.PictureContent), picture));
			REQUIRE(screen.Render.AddMesh(Name(proxy.MeshContent), mesh));
			triangles += proxy.Triangles;
			blocks += proxy.Far;
		}
		const uint64_t standIns = screen.Render.MemoryStatistics().LiveBytes - bare;
		std::ofstream numbers;
		if (const char *folder = std::getenv("LAND_PICTURES"))
			numbers.open(std::filesystem::path(folder) / "land.txt");
		numbers << land.Parts << " parts, " << land.Shelf.size() << " cells, " << blocks << " blocks, "
				<< land.Proxies.SourceTriangles << " source triangles, " << triangles << " proxy triangles, "
				<< land.Proxies.Bytes / 1024 << " KiB of proxy content, " << standIns / 1024
				<< " KiB of pictures on the device, baked in " << land.BakeSeconds << " s\n";

		const std::map<std::string, core::CFrame> eyes{
			{"street", core::CFrame::LookAt({-8.0f, 2.0f, 60.0f}, {4.0f, 5.0f, -100.0f})},
			{"hill", core::CFrame::LookAt({-60.0f, 45.0f, 150.0f}, {120.0f, 0.0f, -260.0f})},
			{"sky", core::CFrame::LookAt({0.0f, 190.0f, 330.0f}, {40.0f, 0.0f, -160.0f})},
		};
		struct Seen {
			Picture Image;
			uint32_t Draws = 0;
			uint64_t Triangles = 0;
			size_t Entities = 0;
		};
		const auto visit = [&](const char *name, const Holding &holding) {
			std::map<std::string, Seen> out;
			Visitor visitor(land, holding);
			for (const auto &[from, eye] : eyes) {
				int ticks = 0;
				while (!visitor.Tick(eye.Position))
					REQUIRE(++ticks < 600);
				// Half a second of fading, and some.
				for (int rest = 0; rest < 40; ++rest)
					(void)visitor.Tick(eye.Position);
				Seen &seen = out[from];
				for (int frame = 0; frame < 3; ++frame)
					seen.Image = screen.Take(visitor, eye, frame == 2 ? from + "-" + name : "");
				seen.Draws = screen.Last.DrawCalls;
				seen.Triangles = screen.Last.Triangles;
				visitor.Worlds.Enter(visitor.World, [&](Store &store) {
					store.Each<const scene::Visual>([&](Entity, const scene::Visual &) { seen.Entities++; });
				});
				numbers << from << " " << name << ": " << seen.Draws << " draws, " << seen.Triangles
						<< " triangles, " << seen.Entities << " parts held, "
						<< visitor.Streamer.State().ActiveBytes / 1024 << " KiB of cells, "
						<< visitor.Streamer.State().Wanted << " cells\n";
			}
			return out;
		};
		auto whole = visit("whole", {.Range = 4000.0f, .StandIns = false});
		auto bareLand = visit("bare", {.StandIns = false});
		auto kept = visit("proxies", {});
		for (const auto &[from, seen] : kept) {
			const double off = Apart(seen.Image, whole[from].Image),
						 gone = Apart(bareLand[from].Image, whole[from].Image);
			INFO(from << ": " << off << " from the whole land with proxies, " << gone << " without");
			numbers << from << " apart from whole: " << off << " with proxies, " << gone << " without\n";
			CHECK(off < gone * 0.6);
			CHECK(seen.Triangles < whole[from].Triangles);
			CHECK(seen.Entities * 2 < whole[from].Entities);
		}

		// Standing still while the ring of cells grows by two: with a fade no frame
		// jumps as far as when the swap is at once, and both end alike. Measured where it
		// jumps most, in squares of the picture: over all of it, many cells that fade
		// together and one that swaps come to the same. The parts of a cell appear at
		// once and only what stood in for them fades, so the step gets smaller, not small.
		const auto jump = [](const Picture &a, const Picture &b) {
			constexpr size_t WIDE = 1280, HIGH = 720, SQUARE = 16;
			REQUIRE(a.size() == WIDE * HIGH * 4);
			REQUIRE(b.size() == a.size());
			double most = 0.0;
			for (size_t top = 0; top < HIGH; top += SQUARE)
				for (size_t left = 0; left < WIDE; left += SQUARE) {
					size_t sum = 0;
					for (size_t at = 0; at < SQUARE * SQUARE; ++at)
						for (size_t channel = 0; channel < 3; ++channel) {
							const size_t pixel =
								((top + at / SQUARE) * WIDE + left + at % SQUARE) * 4 + channel;
							sum += size_t(std::abs(int(a[pixel]) - int(b[pixel])));
						}
					most = std::max(most, double(sum) / double(SQUARE * SQUARE * 3));
				}
			return most;
		};
		const auto eye = eyes.at("hill");
		const auto grow = [&](const char *name, const Holding &holding) {
			Visitor visitor(land, holding);
			int ticks = 0;
			while (!visitor.Tick(eye.Position) || ticks < 14)
				REQUIRE(++ticks < 600);
			Picture last;
			for (int frame = 0; frame < 3; ++frame)
				last = screen.Take(visitor, eye, "");
			visitor.SetRange(holding.Range + 2.0f * CELL);
			double most = 0.0;
			for (int frame = 0; frame < 24; ++frame) {
				(void)visitor.Tick(eye.Position);
				Picture now = screen.Take(visitor, eye, frame == 5 ? std::string("grow-") + name : "");
				most = std::max(most, jump(now, last));
				last = std::move(now);
			}
			numbers << "grow " << name << ": most in one frame " << most << "\n";
			return std::pair{most, last};
		};
		const auto [faded, fadedEnd] = grow("fade", {});
		const auto [cut, cutEnd] = grow("cut", {.Fade = 0.0f});
		const auto [popped, poppedEnd] = grow("bare", {.StandIns = false});
		INFO("most in one frame: " << faded << " fading, " << cut << " at once, " << popped << " bare");
		CHECK(faded < cut);
		CHECK(cut < popped);
		CHECK(Apart(fadedEnd, cutEnd) < 0.5);

		// The ring shrinks again and its cells are kept for a second. For the first
		// half of it nothing at all changes, and then they fade as they came.
		constexpr float KEPT = 1.0f, FADE = 0.5f;
		Visitor visitor(land, {.Range = Holding{}.Range + 2.0f * CELL, .Fade = FADE, .Grace = KEPT});
		int ticks = 0;
		while (!visitor.Tick(eye.Position) || ticks < 40)
			REQUIRE(++ticks < 600);
		Picture last;
		for (int frame = 0; frame < 3; ++frame)
			last = screen.Take(visitor, eye, "");
		const uint32_t draws = screen.Last.DrawCalls;
		visitor.SetRange(Holding{}.Range);
		double most = 0.0, early = 0.0;
		uint32_t extra = 0;
		int stood = 0;
		for (int frame = 1; float(frame) * STEP < KEPT + 2.0f * FADE; ++frame) {
			(void)visitor.Tick(eye.Position);
			Picture now = screen.Take(visitor, eye, "");
			const double jump = Apart(now, last);
			most = std::max(most, jump);
			if (float(frame + 1) * STEP < KEPT - FADE) {
				early = std::max(early, jump);
				extra = std::max(extra, screen.Last.DrawCalls - std::min(screen.Last.DrawCalls, draws));
				stood++;
			}
			last = std::move(now);
		}
		numbers << "shrink: most in one frame " << most << ", while they are kept " << early << " and "
				<< extra << " more draws in " << stood << " frames\n";
		CHECK(stood > 3);
		CHECK(early < 0.02);
		CHECK(extra == 0);
		CHECK(most < popped);
		CHECK(Apart(last, kept.at("hill").Image) < 0.5);
	}
	parallel::Jobs::Stop();
}
