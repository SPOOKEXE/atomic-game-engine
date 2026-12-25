// Bundled GUI fonts load when text first needs them, and render the same
// whether the text is authored at startup or later.

#include "FrameObservation.hpp"
#include "ImageChecks.hpp"
#include "ScenarioChecks.hpp"

#include <engine/core/HeapProfile.hpp>
#include <engine/core/Paths.hpp>
#include <engine/testing/Suite.hpp>

#include <SDL3/SDL_init.h>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <client/Client.hpp>
#include <client/Options.hpp>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("client.character-startup.render")
TEST_DEPENDS("client.scene.tick")
TEST_DEPENDS("engine.testing.scenario")
TEST_DEPENDS("client.imagechecks")
TEST_DEPENDS("engine.examples.scene")

namespace {
	using namespace engine;

	struct TemporaryWorlds {
		std::filesystem::path Root = core::Paths::Base() / "character-startup-render";
		~TemporaryWorlds() {
			std::error_code ignored;
			std::filesystem::remove_all(Root, ignored);
		}
	};

	struct TemporaryAssetsOverride {
		std::filesystem::path Previous = core::Paths::Assets();
		TemporaryAssetsOverride() {
			core::Paths::SetAssetsOverride(core::Paths::Base());
		}
		~TemporaryAssetsOverride() {
			core::Paths::SetAssetsOverride(Previous);
		}
	};

	std::filesystem::path
	WriteScript(const std::filesystem::path &root, std::string_view name, std::string_view source) {
		std::filesystem::create_directories(root);
		const auto path = root / std::string(name);
		std::ofstream output(path, std::ios::binary);
		REQUIRE(output);
		output << source;
		REQUIRE(output.good());
		return path;
	}

	std::string FontDemandSource(bool delayed) {
		std::string source = R"(
local Players = game:GetService("Players")
local player = assert(Players.LocalPlayer)
local screen = Instance.new("ScreenGui")
screen.Name = "FontDemand"
screen.IgnoreGuiInset = true
screen.DisplayOrder = 10000
screen.Parent = player:WaitForChild("PlayerGui")

local background = Instance.new("Frame")
background.Size = UDim2.new(1, 0, 1, 0)
background.BackgroundColor3 = Color3.new(0, 0, 0)
background.BorderSizePixel = 0
background.ZIndex = 1
background.Parent = screen

local function authorText()
	local label = Instance.new("TextLabel")
	label.Name = "FontDemandText"
	label.Position = UDim2.new(0, 12, 0, 12)
	label.Size = UDim2.new(0, 296, 0, 64)
	label.BackgroundTransparency = 1
	label.BorderSizePixel = 0
	label.Text = "office AV café"
	label.TextColor3 = Color3.new(1, 1, 1)
	label.TextSize = 28
	label.TextScaled = false
	label.TextWrapped = false
	label.TextTransparency = 0
	label.RichText = false
	label.TextXAlignment = Enum.TextXAlignment.Left
	label.TextYAlignment = Enum.TextYAlignment.Top
	label.ZIndex = 2
	label.Parent = screen
end
)";
		if (!delayed) {
			source += "\nauthorText()\n";
			return source;
		}
		source += R"(
local RunService = game:GetService("RunService")
local ticks = 0
local connection
connection = RunService.Heartbeat:Connect(function()
	ticks += 1
	if ticks >= 10 then
		connection:Disconnect()
		authorText()
	end
end)
)";
		return source;
	}

	struct FontPackageHeap {
		uint64_t TotalBytes = 0;
		int64_t LiveBytes = 0;
	};

	FontPackageHeap ReadFontPackageHeap() {
		FontPackageHeap result;
		for (uint32_t index = 0; index < core::HeapProfile::NodeCount(); index++) {
			const core::HeapNodeView node = core::HeapProfile::Node(index);
			if (node.Name != "client.font package") continue;
			result.TotalBytes += node.TotalBytes;
			result.LiveBytes += node.LiveBytes;
		}
		return result;
	}

	uint64_t BundledFontPayloadBytes() {
		uint64_t total = 0;
		for (const char *file :
			 {"Inter.ttf",
			  "Roboto.ttf",
			  "NotoSans.ttf",
			  "JetBrainsMono.ttf",
			  "NotoSansSymbols2.ttf",
			  "NotoSansSymbols.ttf"}) {
			const auto path = core::Paths::Fonts() / file;
			CAPTURE(path.string());
			REQUIRE(std::filesystem::is_regular_file(path));
			total += static_cast<uint64_t>(std::filesystem::file_size(path));
		}
		return total;
	}

	struct GlyphCrop {
		std::vector<std::array<uint8_t, 3>> Pixels;
		size_t NonBlack = 0;
	};

	GlyphCrop ReadGlyphCrop(const render::SceneCaptureResult &image) {
		if (!client::tests::CanonicalImage(image) || image.Width != 320 || image.Height != 160)
			throw std::runtime_error("font capture must be a complete 320x160 canonical RGBA image");
		constexpr size_t CROP_LEFT = 8, CROP_TOP = 8;
		constexpr size_t CROP_WIDTH = 304, CROP_HEIGHT = 80;
		GlyphCrop crop;
		crop.Pixels.resize(CROP_WIDTH * CROP_HEIGHT);
		for (size_t y = CROP_TOP; y < CROP_TOP + CROP_HEIGHT; y++) {
			for (size_t x = CROP_LEFT; x < CROP_LEFT + CROP_WIDTH; x++) {
				const auto *pixel = image.Pixels.data() + y * image.RowStride + x * 4;
				crop.Pixels[(y - CROP_TOP) * CROP_WIDTH + x - CROP_LEFT] = {pixel[0], pixel[1], pixel[2]};
				crop.NonBlack += pixel[0] > 8 || pixel[1] > 8 || pixel[2] > 8;
			}
		}
		return crop;
	}

	struct FinalFrameFacts {
		uint64_t ClientFrame = 0;
		uint64_t MetadataFrame = 0;
		bool GenerationMatches = false;
		bool WorldMatches = false;
		bool Canonical = false;
		uint32_t Width = 0;
		uint32_t Height = 0;
		GlyphCrop Crop;
	};

	FinalFrameFacts CopyFinalFrame(const client::FrameObservation &frame, uint64_t generation) {
		FinalFrameFacts facts;
		facts.ClientFrame = frame.ClientFrame;
		facts.MetadataFrame = frame.Metadata.at("frame").get<uint64_t>();
		facts.GenerationMatches = frame.Generation == generation && generation != 0;
		facts.WorldMatches = frame.Image.WorldName == frame.Metadata.at("view_world").get<std::string>();
		facts.Canonical = client::tests::CanonicalImage(frame.Image);
		facts.Width = frame.Image.Width;
		facts.Height = frame.Image.Height;
		facts.Crop = ReadGlyphCrop(frame.Image);
		return facts;
	}

	std::vector<testing::ScenarioCheck<FinalFrameFacts>> FinalFrameChecks() {
		std::vector<testing::ScenarioCheck<FinalFrameFacts>> checks;
		checks.push_back(
			{"capture identity",
			 "client.character-startup.render",
			 {{{"final-frame"}}},
			 [](const auto &observation, testing::CheckResult &result) {
				 const auto &facts = observation.Payload;
				 result.Record("native frame 39", facts.ClientFrame == 39, std::to_string(facts.ClientFrame));
				 result.Record(
					 "metadata frame 39", facts.MetadataFrame == 39, std::to_string(facts.MetadataFrame)
				 );
				 result.Record("subscription generation", facts.GenerationMatches);
				 result.Record("native world provenance", facts.WorldMatches);
				 result.Record("canonical image readable", facts.Canonical);
				 result.Record("image width", facts.Width == 320u);
				 result.Record("image height", facts.Height == 160u);
			 },
			 {}}
		);
		checks.push_back(
			{"glyph crop",
			 "client.character-startup.render",
			 {{{"final-frame"}}},
			 [](const auto &observation, testing::CheckResult &result) {
				 const auto &facts = observation.Payload;
				 result.Record(
					 "glyph crop contains more than 100 nonblack pixels",
					 facts.Crop.NonBlack > 100,
					 std::to_string(facts.Crop.NonBlack)
				 );
			 },
			 {}}
		);
		return checks;
	}

	testing::ScenarioKey FinalFrameKey(std::string scene, const client::Options &options) {
		testing::ScenarioKey key;
		key.Scene = std::move(scene);
		key.ContentRevision = "staged-examples-fonts";
		key.Configuration = "headless;uncapped;width=" + std::to_string(options.Width) +
							";height=" + std::to_string(options.Height) +
							";maximum-frame-rate=" + std::to_string(options.MaximumFrameRate);
		key.TickSchedule = "native-startup;40@float(1/60)";
		key.FrameSchedule = "40 capture-paced frames;final=39";
		key.Actions = options.ScriptPath;
		key.CaptureConfiguration = "native-final-scene;canonicalRGBA;frame=39";
		key.ObservationSchema = "client.character-final-frame.v1";
		key.CheckSet = "capture-identity;glyph-crop.v1";
		return key;
	}

}

TEST_CASE(
	"bundled GUI fonts load on text demand and render the same after delayed authoring",
	"[client][gpu][interface][.]"
) {
	TemporaryWorlds temporary;
	TemporaryAssetsOverride assets;
	std::filesystem::remove_all(temporary.Root);
	const auto scripts = temporary.Root / "scripts";
	// Without the chat bar, whose hint is text and so wants the fonts.
	const auto empty = WriteScript(scripts, "empty.luau", "\n");
	(void)WriteScript(scripts / "client/DemoCameras", "empty.client.luau", R"(
local gui = game:GetService("Players").LocalPlayer:WaitForChild("PlayerGui")
gui.ChildAdded:Connect(function(child)
	if child.Name == "Chat" then
		child.Enabled = false
	end
end)
)");
	const auto immediate = WriteScript(scripts, "immediate.luau", FontDemandSource(false));
	const auto delayed = WriteScript(scripts, "delayed.luau", FontDemandSource(true));
	const uint64_t fontPayloadBytes = BundledFontPayloadBytes();
	const bool heapProfiled = core::HeapProfile::IsCompiledIn();
	struct FontRunHeap {
		FontPackageHeap Before;
		FontPackageHeap AfterInitialise;
		FontPackageHeap AfterRun;
		FontPackageHeap AfterClose;
	};
	auto run = [&](const std::filesystem::path &script, GlyphCrop *crop) {
		FontRunHeap heap;
		heap.Before = ReadFontPackageHeap();
		// The worlds share the fonts, so they are freed with the client.
		auto owned = std::make_unique<client::Client>();
		client::Client &player = *owned;
		const auto close = [&] {
			player.Shutdown();
			owned.reset();
			heap.AfterClose = ReadFontPackageHeap();
		};
		client::Options options;
		options.Headless = true;
		options.Width = 320;
		options.Height = 160;
		options.MaximumFrames = 40;
		// Observed text runs retain fixed 1/60 intervals without a wall deadline.
		options.MaximumFrameRate = crop == nullptr ? 60 : 0;
		options.Uncapped = true;
		options.ScriptPath = script.string();
		if (crop == nullptr) {
			// Empty runs retain wall pacing and deliberately never subscribe to capture.
			REQUIRE(player.Initialise(options));
			// Opening one can wait for ever on a sound server that does not answer.
			CHECK(SDL_WasInit(SDL_INIT_AUDIO) == 0);
			heap.AfterInitialise = ReadFontPackageHeap();
			REQUIRE(player.Run() == 0);
			heap.AfterRun = ReadFontPackageHeap();
			close();
			return heap;
		}
		testing::ScenarioSession<FinalFrameFacts> session(
			FinalFrameKey(script.stem().string(), options), FinalFrameChecks()
		);
		testing::ScenarioDriver<FinalFrameFacts> driver;
		uint64_t captures = 0;
		driver.Run = [&](auto &owner) {
			uint64_t generation = 0;
			client::FrameObservationOptions captureOptions;
			captureOptions.CaptureFrames = {39};
			auto lease = client::SubscribeClientFrames(player, captureOptions, [&](auto frame) {
				auto facts = CopyFinalFrame(*frame, generation);
				*crop = facts.Crop;
				const size_t bytes =
					sizeof(FinalFrameFacts) + facts.Crop.Pixels.capacity() * sizeof(facts.Crop.Pixels[0]);
				owner.Publish({"final-frame", frame->ClientFrame, std::move(facts), bytes});
			});
			if (!lease) throw std::runtime_error(lease.Failure());
			generation = lease.Generation();
			if (!player.Initialise(options)) throw std::runtime_error("font client initialization failed");
			heap.AfterInitialise = ReadFontPackageHeap();
			if (player.Run() != 0) throw std::runtime_error("font client run failed");
			heap.AfterRun = ReadFontPackageHeap();
			player.Shutdown();
			if (!lease.Finish()) throw std::runtime_error(lease.Failure());
			captures = lease.CapturedFrames();
			if (lease.OwnedBytes() != 0) throw std::runtime_error("font image retained after crop copy");
		};
		const auto report = session.Run(driver);
		for (const auto &check : report.Checks)
			client::tests::CheckScenario(report, check.Name);
		CHECK(captures == 1);
		CHECK(report.Metrics.SetupCount == 1);
		CHECK(report.Metrics.PublishedSamples == 1);

		close();
		return heap;
	};
	auto checkEmptyRun = [&](const FontRunHeap &heap) {
		if (!heapProfiled) return;
		CHECK(heap.AfterInitialise.TotalBytes == heap.Before.TotalBytes);
		CHECK(heap.AfterInitialise.LiveBytes == heap.Before.LiveBytes);
		CHECK(heap.AfterRun.TotalBytes == heap.Before.TotalBytes);
		CHECK(heap.AfterRun.LiveBytes == heap.Before.LiveBytes);
	};

	checkEmptyRun(run(empty, nullptr));
	GlyphCrop immediateCrop;
	const FontRunHeap immediateHeap = run(immediate, &immediateCrop);
	const FontPackageHeap &beforeImmediate = immediateHeap.Before;
	const FontPackageHeap &afterImmediate = immediateHeap.AfterRun;
	if (heapProfiled) {
		CHECK(afterImmediate.TotalBytes - beforeImmediate.TotalBytes < 3 * fontPayloadBytes);
		CHECK(afterImmediate.LiveBytes - beforeImmediate.LiveBytes >= static_cast<int64_t>(fontPayloadBytes));
	}
	CHECK(immediateCrop.NonBlack > 100);
	if (heapProfiled)
		CHECK(
			afterImmediate.LiveBytes - immediateHeap.AfterClose.LiveBytes >=
			static_cast<int64_t>(fontPayloadBytes)
		);

	GlyphCrop delayedCrop;
	const FontRunHeap delayedHeap = run(delayed, &delayedCrop);
	const FontPackageHeap &beforeDelayed = delayedHeap.Before;
	const FontPackageHeap &afterDelayed = delayedHeap.AfterRun;
	if (heapProfiled) {
		CHECK(afterDelayed.TotalBytes - beforeDelayed.TotalBytes < 3 * fontPayloadBytes);
		CHECK(afterDelayed.LiveBytes - beforeDelayed.LiveBytes >= static_cast<int64_t>(fontPayloadBytes));
	}
	CHECK(delayedCrop.NonBlack > 100);
	CHECK(delayedCrop.Pixels == immediateCrop.Pixels);
	if (heapProfiled)
		CHECK(
			afterDelayed.LiveBytes - delayedHeap.AfterClose.LiveBytes >=
			static_cast<int64_t>(fontPayloadBytes)
		);

	checkEmptyRun(run(empty, nullptr));
}
