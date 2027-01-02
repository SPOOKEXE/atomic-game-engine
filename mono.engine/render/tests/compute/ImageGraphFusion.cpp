#include "compute/ImageGraphFusion.hpp"

#include "../RenderFixture.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"

#include <engine/core/Log.hpp>
#include <engine/imagegraph/Document.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/compute/ImageGraph.hpp>
#include <engine/testing/Suite.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <random>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.imagegraph_fusion")
TEST_DEPENDS("engine.render.imagegraph_gpu")

namespace {
	using namespace engine;
	using namespace engine::imagegraph;
	using render::ImageGraphEvaluation;

	struct Workers {
		Workers() {
			parallel::Jobs::Start(4);
		}
		~Workers() {
			parallel::Jobs::Stop();
		}
	};

	Document Of(std::vector<Node> nodes, std::vector<Output> outputs, Precision storage) {
		return {
			.Nodes = std::move(nodes),
			.Outputs = std::move(outputs),
			.Parameters = {},
			.Bindings = {},
			.Storage = storage
		};
	}

	std::vector<std::byte> Pixels(render::Renderer &renderer, core::Name name, core::Name owner) {
		uint32_t width = 0, height = 0;
		REQUIRE(renderer.TextureSize(name, width, height, owner));
		const auto drawn = render::test::SampledCopy(
			renderer,
			static_cast<SDL_GPUTexture *>(renderer.TextureHandle(name, owner)),
			width,
			height,
			SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM
		);
		auto *device = static_cast<SDL_GPUDevice *>(renderer.Backend().Device);
		const uint32_t pitch = (width * 4 + 255) / 256 * 256;
		SDL_GPUTransferBufferCreateInfo info{};
		info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
		info.size = pitch * height;
		SDL_GPUTransferBuffer *buffer = render::gpu::CreateTransferBuffer(device, &info);
		REQUIRE(buffer != nullptr);
		SDL_GPUCommandBuffer *command = SDL_AcquireGPUCommandBuffer(device);
		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
		SDL_GPUTextureRegion from{};
		from.texture = drawn.get();
		from.w = width;
		from.h = height;
		from.d = 1;
		SDL_GPUTextureTransferInfo to{};
		to.transfer_buffer = buffer;
		to.pixels_per_row = pitch / 4;
		to.rows_per_layer = height;
		SDL_DownloadFromGPUTexture(copy, &from, &to);
		SDL_EndGPUCopyPass(copy);
		SDL_GPUFence *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
		REQUIRE(fence != nullptr);
		REQUIRE(SDL_WaitForGPUFences(device, true, &fence, 1));
		SDL_ReleaseGPUFence(device, fence);
		std::vector<std::byte> pixels(size_t(width) * height * 4);
		const auto *mapped = static_cast<const std::byte *>(SDL_MapGPUTransferBuffer(device, buffer, false));
		REQUIRE(mapped != nullptr);
		for (size_t row = 0; row < height; ++row)
			std::copy_n(mapped + row * pitch, size_t(width) * 4, pixels.begin() + row * width * 4);
		SDL_UnmapGPUTransferBuffer(device, buffer);
		render::gpu::ReleaseTransferBuffer(device, buffer);
		return pixels;
	}

	// Samples that differ by more than one step of a byte.
	size_t Apart(const std::vector<std::byte> &a, const std::vector<std::byte> &b) {
		REQUIRE(a.size() == b.size());
		size_t count = 0;
		for (size_t at = 0; at < a.size(); ++at)
			count += std::abs(std::to_integer<int>(a[at]) - std::to_integer<int>(b[at])) > 1;
		return count;
	}

	// One document drawn twice: by the one-node shader alone, and by whatever the renderer picks.
	struct Pair {
		render::Renderer &Renderer;
		core::Name Plain, Fused, Graph{"graph"};
		Document Current;

		Pair(render::Renderer &renderer, const std::string &label, Document document)
			: Renderer(renderer), Plain("fusion-plain-" + label), Fused("fusion-fused-" + label),
			  Current(std::move(document)) {
			Diagnostic diagnostic;
			for (const core::Name owner : {Plain, Fused}) {
				const bool set = render::SetImageGraph(Renderer, owner, Graph, Current, {}, diagnostic);
				INFO(label << ": " << diagnostic.Node << " " << diagnostic.Message);
				REQUIRE(set);
			}
		}
		~Pair() {
			Renderer.DropContentOwner(Plain);
			Renderer.DropContentOwner(Fused);
		}

		render::ImageGraphGpuState &State() const {
			return render::RendererAccess::State(Renderer)->ImageGraphs;
		}
		const render::ImageGraphGpuDocument &Resident() const {
			return State().Documents.at(uint64_t(Fused.Id()) << 32 | Graph.Id());
		}

		// Gives node `index` other numbers in both.
		void Edit(size_t index, const Operation &value) {
			Current.Nodes[index].Value = value;
			const std::array changed{index};
			for (const core::Name owner : {Plain, Fused})
				REQUIRE(render::EditImageGraph(Renderer, owner, Graph, Current, changed));
		}

		static core::Name Published(const std::string &output) {
			return core::Name(output + ".png");
		}

		// Draws an output of one of them, and says how many dispatches it took, fused and in all.
		std::pair<uint64_t, uint64_t> Draw(core::Name owner, const std::string &output) {
			render::ImageGraphGpuState &state = State();
			const uint32_t after =
				std::exchange(state.Bound.FuseAfter, owner == Plain ? ~0u : state.Bound.FuseAfter);
			const auto before = render::ImageGraphProfile(Renderer);
			Diagnostic diagnostic;
			auto result = ImageGraphEvaluation::Pending;
			while (result == ImageGraphEvaluation::Pending) {
				result =
					render::EvaluateImageGraph(Renderer, owner, Graph, output, Published(output), diagnostic);
				if (result == ImageGraphEvaluation::Pending) SDL_Delay(1);
			}
			state.Bound.FuseAfter = after;
			INFO(owner.Text() << " " << output << ": " << diagnostic.Node << " " << diagnostic.Message);
			REQUIRE(result != ImageGraphEvaluation::Refused);
			const auto now = render::ImageGraphProfile(Renderer);
			return {
				now.FusedDispatches - before.FusedDispatches, now.ComputeDispatches - before.ComputeDispatches
			};
		}

		// Moves the graph until its shaders are there. `move` gives it the numbers of one step.
		void Settle(const std::function<void(size_t)> &move, const std::string &output) {
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
			for (size_t step = 0;; ++step) {
				move(step);
				if (Draw(Fused, output).first != 0) return;
				REQUIRE(std::chrono::steady_clock::now() < deadline);
				SDL_Delay(2);
			}
		}

		size_t Differ(const std::string &output) {
			Draw(Plain, output);
			Draw(Fused, output);
			return Apart(
				Pixels(Renderer, Published(output), Plain), Pixels(Renderer, Published(output), Fused)
			);
		}
	};

	constexpr uint32_t SIDE = 64;

	// A graph of every kind that can share a shader and some that cannot, wired by chance.
	Document Random(uint32_t seed, size_t count, Precision storage) {
		std::mt19937 random(seed);
		const auto pick = [&](size_t below) { return size_t(random() % below); };
		const auto share = [&] { return double(random() % 1000) / 1000; };
		const auto channels = [&] { return ChannelSet(1 + pick(15)); };
		const auto grown = [&] { return uint32_t(random()); };
		std::vector<Node> nodes{
			{"base", Noise{SIDE, SIDE, NoiseType::Gradient, 5, 3, 2, 0.5, seed}, {}, {}},
			{"other", Gradient{SIDE, SIDE, GradientType::Radial, 0.4, 0.5, 1, 0.8}, {}, {}},
			{"small", Voronoi{24, 20, 5, 1, VoronoiFeature::Edge, seed}, {}, {}}
		};
		std::vector<std::string> same{"base", "other"};
		const auto any = [&] { return same[same.size() - 1 - pick(std::min<size_t>(same.size(), 6))]; };
		for (size_t index = 0; index < count; ++index) {
			const std::string id = "n" + std::to_string(index);
			const std::vector<std::string> vectors = pick(3) == 0	? std::vector<std::string>{}
													 : pick(3) == 0 ? std::vector<std::string>{"small"}
																	: std::vector<std::string>{any()};
			const bool seamless = pick(2) == 0;
			switch ((index + seed) % 25) {
			case 0: {
				Noise noise{
					SIDE, SIDE, NoiseType(pick(3)), 2 + 6 * share(), uint32_t(1 + pick(4)), 2, 0.5, grown()
				};
				noise.Seamless = seamless;
				nodes.push_back({id, noise, vectors, {}});
				break;
			}
			case 1: {
				Voronoi cells{SIDE, SIDE, 3 + 6 * share(), share(), VoronoiFeature(pick(5)), grown()};
				cells.Seamless = seamless;
				nodes.push_back({id, cells, vectors, {}});
				break;
			}
			case 2:
				nodes.push_back(
					{id, Gradient{SIDE, SIDE, GradientType(pick(2)), share(), 0.1, 1.2, share()}, vectors, {}}
				);
				break;
			case 3:
				nodes.push_back(
					{id,
					 Wave{
						 SIDE,
						 SIDE,
						 WaveType(pick(2)),
						 WaveProfile(pick(3)),
						 5,
						 360 * share(),
						 share(),
						 share(),
						 3,
						 2,
						 grown()
					 },
					 vectors,
					 {}}
				);
				break;
			case 4: {
				Phasor phasor{.Width = SIDE, .Height = SIDE, .Turn = 180 * share(), .Seed = grown()};
				phasor.Seamless = seamless;
				nodes.push_back({id, phasor, vectors, {}});
				break;
			}
			case 5:
				nodes.push_back({id, Polar{SIDE, SIDE, share(), 0.5, 360 * share(), 0.7}, {}, {}});
				break;
			case 6:
				nodes.push_back(
					{id,
					 Solid{SIDE, SIDE, {uint8_t(grown()), uint8_t(grown()), 90, uint8_t(grown())}},
					 {},
					 {}}
				);
				break;
			case 7:
			case 8:
				nodes.push_back({id, Blend{0.2 + 0.7 * share(), BlendMode(pick(8))}, {any(), any()}, {}});
				if (pick(2) == 0) nodes.back().Inputs.push_back(any());
				break;
			case 9:
				nodes.push_back(
					{id,
					 Ramp{
						 Channel(pick(5)),
						 RampInterpolation(pick(3)),
						 {{0.1, {uint8_t(grown()), 0, 50, 255}},
						  {0.3, {20, uint8_t(grown()), 0, 200}},
						  {0.5, {90, 40, uint8_t(grown()), 255}},
						  {0.7, {0, 255, 9, 90}},
						  {0.9, {255, 255, 200, 255}}}
					 },
					 {any()},
					 {}}
				);
				break;
			case 10:
				nodes.push_back(
					{id, Levels{0.1, 0.9, share(), share(), 0.5 + share(), seamless, channels()}, {any()}, {}}
				);
				break;
			case 11:
			case 12:
				nodes.push_back(
					{id, Math{MathOperation(pick(7)), {share(), share(), 0.5, 1}, channels()}, {any()}, {}}
				);
				if (pick(2) == 0) nodes.back().Inputs.push_back(any());
				break;
			case 13:
			case 14: {
				Channels picked;
				const size_t read = 1 + pick(4);
				for (auto &from : picked.Picks) {
					const int input = int(pick(read + 2)) - 2;
					from = {int8_t(input), uint8_t(input < 0 ? 0 : pick(4))};
				}
				Node node{id, picked, {}, {}};
				for (size_t input = 0; input < read; ++input)
					node.Inputs.push_back(any());
				nodes.push_back(std::move(node));
				break;
			}
			case 15:
				nodes.push_back({id, Invert{channels()}, {any()}, {}});
				break;
			case 16:
				nodes.push_back(
					{id, Curves{{{0, share()}, {0.4, 0.8}, {0.7, 0.3}, {1, 1}}, channels()}, {any()}, {}}
				);
				break;
			case 17:
				nodes.push_back(
					{id, NormalMap{4 * share(), Channel(pick(5)), pick(2) == 0, seamless}, {any()}, {}}
				);
				break;
			case 18:
				nodes.push_back({id, NormalBlend{share()}, {any()}, {}});
				if (seamless) nodes.back().Inputs.push_back(any());
				break;
			case 19:
				nodes.push_back({id, Warp{9 * share(), Sampling(pick(2)), seamless}, {any(), any()}, {}});
				break;
			case 20:
				nodes.push_back(
					{id,
					 Lookup{Sampling(pick(2)), LookupWrap(pick(3)), 1.4, 1.1, share() - 0.5, share() - 0.5},
					 {"small", any()},
					 {}}
				);
				break;
			case 21:
				nodes.push_back({id, Resize{SIDE, SIDE, Sampling(pick(2))}, {"small"}, {}});
				break;
			case 22:
				if (seamless)
					nodes.push_back({id, Crop{int32_t(pick(9)) - 4, 3, SIDE, SIDE}, {any()}, {}});
				else
					nodes.push_back({id, Flip{pick(2) == 0, pick(2) == 0}, {any()}, {}});
				break;
			case 23: {
				Transform turned{SIDE, SIDE, 3, 5, 0.8, 1.2, 360 * share(), SIDE / 2.0, SIDE / 2.0};
				turned.Filter = Sampling(pick(2));
				nodes.push_back({id, turned, {any()}, {}});
				break;
			}
			default:
				if (pick(2) == 0)
					nodes.push_back({id, Blur{1 + 3 * share(), seamless}, {any()}, {}});
				else {
					Project project{.Shape = ProjectionShape(pick(5)), .RotateY = 360 * share()};
					project.CentreZ = project.Shape == ProjectionShape::Camera ? 2.5 : 0;
					nodes.push_back({id, project, {"small", any()}, {}});
					if (seamless) nodes.back().Inputs.push_back(any());
				}
			}
			same.push_back(id);
		}
		// Everything nobody reads is mixed into the output, so nothing is left out.
		nodes.push_back(
			{"laid",
			 Scatter{SIDE, SIDE, 4, 2, 1.2, 0.8, 0.4, 20, 90, 0.4, 0.2, seed},
			 {same.back(), "small"},
			 {}}
		);
		same.push_back("laid");
		std::string mixed = "base";
		for (const std::string &id : same) {
			const bool read = std::ranges::any_of(nodes, [&](const Node &node) {
				return std::ranges::find(node.Inputs, id) != node.Inputs.end();
			});
			if (read) continue;
			const std::string next = "mix-" + id;
			nodes.push_back({next, Blend{0.6, BlendMode::Difference}, {mixed, id}, {}});
			mixed = next;
		}
		return Of(std::move(nodes), {{"main", mixed, OutputSpace::Linear}}, storage);
	}
}

TEST_CASE("image graphs are cut into passes where an image is read elsewhere", "[render][imagegraph]") {
	constexpr size_t LONG = 120;
	// base -> a chain of LONG levels -> warped by the chain's middle -> inverted
	std::vector<std::vector<size_t>> inputs(LONG + 3);
	std::vector<render::ImageGraphGpuUniforms> numbers(inputs.size());
	std::vector<render::ImageGraphGpuImage> images(inputs.size());
	std::vector<size_t> order;
	std::vector<uint8_t> kept(inputs.size(), 0);
	kept.back() = 1;
	const auto kind = [](const Operation &operation) { return uint32_t(operation.index()); };
	for (size_t node = 0; node < inputs.size(); ++node) {
		order.push_back(node);
		if (node > 0) inputs[node] = {node - 1};
		numbers[node].Control[0] = kind(Levels{});
		numbers[node].Extents = {64, 64, 64, 64};
		images[node].Extent.Width = images[node].Extent.Height = 64;
		images[node].Storage = render::StoreChannels(SDL_GPU_TEXTUREFORMAT_R16G16B16A16_UNORM, {});
	}
	numbers[0].Control[0] = kind(Noise{});
	numbers[LONG + 1].Control[0] = kind(Warp{});
	inputs[LONG + 1] = {LONG, LONG / 2};
	numbers[LONG + 2].Control[0] = kind(Invert{});
	render::ImageGraphFusionInput input{order, inputs, numbers, images, kept, true};
	const auto passes = render::FuseImageGraph(input);

	std::vector<uint32_t> passOf(inputs.size(), ~0u), drawn;
	for (size_t pass = 0; pass < passes.size(); ++pass) {
		CHECK(passes[pass].Nodes.size() <= render::ImageGraphFusionLimits::NODES);
		CHECK(passes[pass].Writes.size() <= render::ImageGraphFusionLimits::WRITES);
		for (const uint32_t node : passes[pass].Nodes) {
			CHECK(passOf[node] == ~0u);
			passOf[node] = uint32_t(pass);
			drawn.push_back(node);
		}
	}
	CHECK(drawn.size() == inputs.size());
	// 121 nodes in passes of at most 48, then the warp and what follows it.
	CHECK(passes.size() == 4);
	CHECK(passOf[LONG + 1] == passOf[LONG + 2]);
	for (size_t pass = 0; pass < passes.size(); ++pass)
		for (const uint32_t read : passes[pass].Reads) {
			CHECK(passOf[read] < pass);
			CHECK(std::ranges::count(passes[passOf[read]].Writes, read) == 1);
		}
	CHECK(passes.back().Writes == std::vector<uint32_t>{LONG + 2});

	// A value moves the numbers and nothing else. An option is another shader.
	const uint64_t key = render::ImageGraphFusionKey(input);
	std::vector<std::array<uint32_t, 4>> before, after;
	render::PackImageGraphNumbers(passes[0], numbers, before);
	numbers[0].Values[0][0] = 7;
	numbers[0].Region[0] = 99;
	CHECK(render::ImageGraphFusionKey(input) == key);
	CHECK(render::FuseImageGraph(input)[0].Source == passes[0].Source);
	render::PackImageGraphNumbers(passes[0], numbers, after);
	CHECK(before.size() == after.size());
	CHECK(before != after);
	numbers[0].Control[3] = 1;
	CHECK(render::ImageGraphFusionKey(input) != key);
	kept[4] = 1;
	CHECK(std::ranges::count(render::FuseImageGraph(input)[0].Writes, 4u) == 1);
}

TEST_CASE("fused image graphs draw what the one-node shader draws", "[render][gpu][imagegraph][.]") {
	const Workers workers;
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	auto &bound = render::RendererAccess::State(fixture.Render)->ImageGraphs.Bound;

	{
		// Every kind, in both precisions. The first node moves, so all it reaches is drawn again.
		constexpr uint32_t GRAPHS = 6;
		std::vector<std::unique_ptr<Pair>> pairs;
		for (uint32_t seed = 0; seed < GRAPHS; ++seed)
			pairs.push_back(
				std::make_unique<Pair>(
					fixture.Render,
					"random-" + std::to_string(seed),
					Random(seed * 4 + 1, 40, seed % 2 == 0 ? Precision::Wide : Precision::Byte)
				)
			);
		const auto move = [](Pair &pair, size_t step) {
			auto noise = std::get<Noise>(pair.Current.Nodes[0].Value);
			noise.Scale = 3 + 0.01 * double(step % 200);
			noise.Seed = uint32_t(step) * 0x9e3779b9u;
			pair.Edit(0, noise);
		};
		for (size_t seed = 0; seed < pairs.size(); ++seed) {
			Pair &pair = *pairs[seed];
			INFO("graph " << seed);
			pair.Settle([&](size_t step) { move(pair, step); }, "main");
			for (const size_t step : {7, 60, 131}) {
				move(pair, step);
				const auto plain = pair.Draw(pair.Plain, "main");
				const auto [fused, all] = pair.Draw(pair.Fused, "main");
				CHECK(plain.first == 0);
				CHECK(fused > 0);
				CHECK(all < plain.second);
				INFO("step " << step << ": " << all << " dispatches for " << plain.second);
				// Values at a hard edge may fall on its other side.
				CHECK(pair.Differ("main") < SIDE * SIDE * 4 / 200);
			}
		}
	}

	{
		// Two inputs that move apart, and an output that shows a value the other's shader kept to itself.
		std::vector<Node> nodes{
			{"slow", Noise{SIDE, SIDE, NoiseType::Value, 4, 3, 2, 0.5, 1}, {}, {}},
			{"slow1", Levels{0, 1, 0, 0.9}, {"slow"}, {}},
			{"slow2", Invert{7}, {"slow1"}, {}},
			{"fast", Wave{SIDE, SIDE, WaveType::Bands, WaveProfile::Sine, 6}, {}, {}},
			{"fast1", Levels{0, 1, 0.1, 0.8}, {"fast"}, {}},
			{"both", Blend{0.5}, {"slow2", "fast1"}, {}},
			{"end", Math{MathOperation::Add, {0.1, 0.1, 0.1, 0}, 7}, {"both"}, {}}
		};
		Pair pair(
			fixture.Render,
			"apart",
			Of(std::move(nodes),
			   {{"main", "end", OutputSpace::Linear}, {"inner", "slow1", OutputSpace::Linear}},
			   Precision::Wide)
		);
		const auto fast = [&](size_t step) {
			Wave wave{SIDE, SIDE, WaveType::Bands, WaveProfile::Sine, 6};
			wave.Phase = 0.01 * double(step);
			pair.Edit(3, wave);
		};
		const auto slow = [&](size_t step) {
			pair.Edit(0, Noise{SIDE, SIDE, NoiseType::Value, 4 + 0.1 * double(step), 3, 2, 0.5, 1});
		};
		pair.Settle(fast, "main");
		// The still half is read from its image and never drawn: fast, fast1, both and end are one pass.
		fast(400);
		CHECK(pair.Draw(pair.Fused, "main") == std::pair<uint64_t, uint64_t>{1, 1});
		CHECK(pair.Resident().Nodes[2].Kept);
		CHECK(pair.Differ("main") == 0);
		pair.Settle([&](size_t step) { slow(step), fast(step); }, "main");
		slow(500);
		fast(500);
		CHECK(pair.Differ("main") == 0);
		// The half that rests again still has its image, so nothing of it is drawn.
		fast(501);
		CHECK(pair.Draw(pair.Fused, "main") == std::pair<uint64_t, uint64_t>{1, 1});
		CHECK(pair.Differ("main") == 0);
		CHECK(pair.Differ("inner") == 0);
		fast(502);
		CHECK(pair.Differ("main") == 0);

		// Images that only the one-node shader needs go after a while, and come back when it does.
		const uint32_t release = std::exchange(bound.ReleaseAfter, 3);
		const auto held = [&] {
			return std::ranges::count_if(pair.Resident().Nodes, [](const auto &node) {
				return node.Texture;
			});
		};
		for (size_t step = 0; step < 8; ++step) {
			fast(600 + step);
			pair.Draw(pair.Fused, "main");
		}
		CHECK_FALSE(pair.Resident().Nodes[4].Texture);
		const auto few = held();
		const uint32_t after = std::exchange(bound.FuseAfter, ~0u);
		pair.Edit(6, Math{MathOperation::Subtract, {0.1, 0.1, 0.1, 0}, 7});
		CHECK(pair.Differ("main") == 0);
		CHECK(held() > few);
		bound.FuseAfter = after;
		bound.ReleaseAfter = release;
		CHECK(
			render::EvaluateImageGraph(
				fixture.Render,
				pair.Fused,
				pair.Graph,
				"main",
				Pair::Published("main"),
				*std::make_unique<Diagnostic>()
			) == ImageGraphEvaluation::Reused
		);
	}
}
