// The Content Processing panel: what a pointer, a click and a click beside the
// graph do, and what an origin's answers become.

#include "ContentProcessing.hpp"

#include "EditorState.hpp"
#include "PanelPicture.hpp"

#include <engine/assets/ChunkStore.hpp>
#include <engine/assets/Grant.hpp>
#include <engine/core/Clock.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cdn/Origin.hpp>
#include <cdn/Service.hpp>
#include <cdn/WorkPage.hpp>
#include <cmath>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <studio/Editor.hpp>

TEST_SUITE_ID("studio.content_processing")
TEST_DEPENDS("studio.work_timeline")
TEST_DEPENDS("cdn.work")

using engine::assets::WorkLog;
using engine::assets::WorkPage;
using engine::assets::WorkStage;
using studio::RemoteWorkState;

namespace studio {
	struct ContentProcessingProbe {
		static ContentProcessingPanel &Panel(Editor &editor) {
			return editor.State->Processing;
		}
		static void Draw(Editor &editor, bool open) {
			editor.ShowContentProcessing = open;
			editor.DrawContentProcessing();
		}
		static void Offer(Editor &editor, engine::delivery::Source source) {
			editor.Content.Sources = {std::move(source)};
		}
	};
}

namespace {
	using Probe = studio::ContentProcessingProbe;
	constexpr uint64_t SECOND = 1'000'000'000;
	constexpr const char *KEY = "an-origin-secret";

	bool Names(const studio::WorkMoment &moment, const std::string &asset) {
		return std::ranges::any_of(moment.Cost.Assets, [&](const auto &cost) { return cost.Asset == asset; });
	}

	// Two minutes of an import, as if this Studio's log had said it: three meshes
	// with levels, two textures and a graph that used the GPU.
	WorkPage TwoMinutes(uint64_t now) {
		WorkPage page = WorkLog::Process().Read(0);
		page.Samples.clear();
		page.Memory.clear();
		page.Open.clear();
		page.CompleteFrom = 0;
		page.NowNanoseconds = now;
		const uint64_t begin = now - 118 * SECOND;
		const auto piece = [&](const char *asset, WorkStage stage, double at, double lasts, double cores) {
			engine::assets::WorkSample sample;
			sample.Asset = asset;
			sample.Stage = stage;
			sample.StartNanoseconds = begin + static_cast<uint64_t>(at * 1e9);
			sample.EndNanoseconds = sample.StartNanoseconds + static_cast<uint64_t>(lasts * 1e9);
			sample.CpuNanoseconds = static_cast<uint64_t>(lasts * cores * 1e9);
			page.Samples.push_back(sample);
			return page.Samples.size() - 1;
		};
		piece("meshes/cliff.glb", WorkStage::Cook, 14.0, 9.0, 0.35);
		piece("meshes/cliff.glb", WorkStage::Levels, 17.0, 6.0, 0.6);
		piece("textures/moss_albedo.png", WorkStage::Decode, 30.0, 1.5, 0.95);
		piece("textures/moss_albedo.png", WorkStage::Encode, 31.5, 14.0, 0.98);
		piece("meshes/pine.glb", WorkStage::Levels, 40.0, 12.0, 0.8);
		piece("textures/rock_normal.png", WorkStage::Encode, 58.0, 22.0, 0.97);
		piece("meshes/ruin_arch.glb", WorkStage::Mesh, 64.0, 5.0, 0.7);
		piece("meshes/ruin_arch.glb", WorkStage::Levels, 69.0, 16.0, 0.9);
		for (int step = 0; step < 40; step++) {
			const size_t at =
				piece("graphs/wet_sand.imagegraph", WorkStage::GpuGraph, 88.0 + step * 0.5, 0.02, 0.05);
			page.Samples[at].GpuNanoseconds = 4'000'000 + static_cast<uint64_t>(step % 9) * 700'000;
		}
		for (engine::assets::WorkSample &sample : page.Samples)
			sample.BytesIn = 4'800'000, sample.BytesOut = 1'350'000;
		for (int quarter = 0; quarter < 470; quarter++) {
			const double at = quarter * 0.25;
			const double import = at > 14.0 && at < 86.0 ? std::sin((at - 14.0) / 72.0 * 3.14159) : 0.0;
			page.Memory.push_back(
				{.AtNanoseconds = begin + static_cast<uint64_t>(at * 1e9),
				 .Bytes = 612'000'000 + static_cast<uint64_t>(import * 240e6)}
			);
		}
		return page;
	}

	engine::delivery::Source Named(const std::string &location, const char *key) {
		return {.Name = "Stage origin", .Location = location, .IngestKey = key};
	}
}

TEST_CASE("the content processing panel follows the pointer and holds what a click pins", "[studio][work]") {
	panelpicture::Context context({1200.0f, 460.0f});
	studio::Editor editor;
	studio::ContentProcessingPanel &panel = Probe::Panel(editor);
	const auto closed = [&] { Probe::Draw(editor, false); };
	const auto draw = [&] { Probe::Draw(editor, true); };

	// Closed it reads nothing.
	WorkLog::Process().ReadMemory();
	panelpicture::Frame(closed);
	CHECK(panel.History.Revision == 0);

	const uint64_t now = engine::core::Clock::Nanoseconds();
	REQUIRE(now > 130 * SECOND);
	panel.History.Take(TwoMinutes(now));
	for (int settle = 0; settle < 3; settle++)
		panelpicture::Frame(draw);

	// Nothing under the pointer: the table is all of the graph.
	const auto &shown = panel.Shown.Moment;
	CHECK(shown.Span.To - shown.Span.From == 120 * SECOND);
	CHECK(shown.Cost.Assets.size() >= 6);
	CHECK(shown.Cost.Assets.front().Asset == "textures/rock_normal.png");
	CHECK(panel.Drawn.Series.GpuTimed);
	const ImGuiTable *table = panelpicture::TableOf(8);
	REQUIRE(table != nullptr);
	const ImVec2 inTable{table->OuterRect.Min.x + 60.0f, table->OuterRect.Min.y + 60.0f};
	const float tableTop = table->OuterRect.Min.y;
	panelpicture::SavePanelPicture("content-processing");

	// Along the graph from the right, until the pointer is on the arch's levels.
	const float height = 100.0f;
	float at = 1190.0f;
	for (; at > 0.0f; at -= 4.0f) {
		panelpicture::Frame(draw, {at, height});
		if (Names(shown, "meshes/ruin_arch.glb")) break;
	}
	REQUIRE(at > 200.0f);
	at -= 24.0f;
	panelpicture::Frame(draw, {at, height});
	panelpicture::Frame(draw, {at, height});
	CHECK(shown.Span.To - shown.Span.From == SECOND / 2);
	CHECK(Names(shown, "meshes/ruin_arch.glb"));
	CHECK_FALSE(Names(shown, "meshes/cliff.glb"));
	CHECK_FALSE(panel.Pin.Held.has_value());
	CHECK(panelpicture::TableOf(8)->OuterRect.Min.y == tableTop);
	panelpicture::SavePanelPicture("content-processing-hover");

	// A click beside the graph pins nothing: in the table, on the lanes' names,
	// or let go over the graph after a press outside it.
	panelpicture::Click(draw, inTable);
	panelpicture::Click(draw, {20.0f, height});
	panelpicture::Frame(draw, inTable);
	panelpicture::Frame(draw, inTable, true);
	panelpicture::Frame(draw, {at, height}, true);
	panelpicture::Frame(draw, {at, height});
	CHECK_FALSE(panel.Pin.Held.has_value());

	// A click on it does, and then the pointer means nothing.
	panelpicture::Click(draw, {at, height});
	REQUIRE(panel.Pin.Held.has_value());
	const engine::assets::WorkSpan held = panel.Pin.Held->Span;
	const double cost = shown.Cost.Total.CpuNanoseconds;
	panelpicture::Frame(draw, {at - 300.0f, height});
	panelpicture::Frame(draw, {at - 300.0f, height});
	CHECK(shown.Span.From == held.From);
	CHECK(shown.Cost.Total.CpuNanoseconds == cost);
	CHECK(panelpicture::TableOf(8)->OuterRect.Min.y == tableTop);

	// Nor does work that arrives later, though it ran then: it is only counted.
	WorkPage late = WorkLog::Process().Read(panel.History.Cursor);
	engine::assets::WorkSample sample;
	sample.Asset = "meshes/late.glb";
	sample.StartNanoseconds = held.From;
	sample.EndNanoseconds = held.To;
	sample.CpuNanoseconds = SECOND;
	late.Samples.push_back(sample);
	panel.History.Take(std::move(late));
	panelpicture::Frame(draw, inTable);
	CHECK(shown.Cost.Total.CpuNanoseconds == cost);
	CHECK(panel.Pin.EndedSince(panel.History) == 1);
	panelpicture::Click(draw, inTable);
	CHECK(panel.Pin.Held.has_value());
	panelpicture::SavePanelPicture("content-processing-pinned");

	// A pin outlives what it was made of, and says so.
	panel.History.CompleteFrom = held.To;
	panelpicture::Frame(draw, inTable);
	CHECK(panel.Pin.LeftKept(panel.History));
	CHECK(shown.Cost.Total.CpuNanoseconds == cost);

	// The second click on the graph frees it, wherever on the graph it is.
	panelpicture::Click(draw, {at - 300.0f, height});
	CHECK_FALSE(panel.Pin.Held.has_value());
	panelpicture::Frame(draw, inTable);
	CHECK(shown.Span.To - shown.Span.From == 120 * SECOND);

	// A source without a key is not asked, and one that was taken away is left.
	Probe::Offer(editor, Named("127.0.0.1:9", ""));
	panel = {};
	panel.Reading = "127.0.0.1:9\n";
	panelpicture::Frame(draw);
	CHECK(panel.Remote.State() == RemoteWorkState::NoKey);
	CHECK(panel.History.Revision == 0);
	Probe::Offer(editor, Named("127.0.0.1:9", KEY));
	panelpicture::Frame(draw);
	CHECK(panel.Reading.empty());
	CHECK(panel.History.Revision > 0);
}

TEST_CASE("Studio reads an origin's work with its key and says why it cannot", "[studio][work]") {
	// An origin with an empty store on a free port. What it shares is the record of
	// this whole process, with all that other cases left in it.
	struct Host {
		std::filesystem::path Root;
		std::unique_ptr<cdn::Origin> Serving;
		std::unique_ptr<cdn::Service> Listening;

		explicit Host(bool shares) {
			Root = std::filesystem::temp_directory_path() /
				   (shares ? "atomic-studio-work-shared" : "atomic-studio-work-kept");
			auto store = engine::assets::ChunkStore::Open(Root, true);
			REQUIRE(store.has_value());
			std::array<std::byte, engine::assets::GrantKey::BYTES> secret{};
			secret.fill(std::byte{7});
			Serving = std::make_unique<cdn::Origin>(*engine::assets::GrantKey::FromSecret(secret));
			cdn::ServiceSettings settings;
			settings.Ingest.Key = KEY;
			settings.ShareWork = shares;
			Listening = cdn::Serve(*Serving, std::move(*store), settings);
			REQUIRE(Listening != nullptr);
		}
		~Host() {
			std::error_code failure;
			std::filesystem::remove_all(Root, failure);
		}
		std::string Address() const {
			return "127.0.0.1:" + std::to_string(Listening->Local().Port);
		}
	};

	studio::WorkHistory history;
	uint64_t now = 50 * SECOND;
	const auto poll = [&](studio::RemoteWork &remote, Host &host, const engine::delivery::Source &source) {
		remote.Poll(source, now, history);
		for (int turn = 0; turn < 20000 && remote.State() == RemoteWorkState::Asking; turn++) {
			host.Listening->Pump(3'000'000);
			remote.Poll(source, now, history);
		}
	};

	// More than one answer holds, so the reader has to go on by itself.
	constexpr size_t EARLIER = 1100;
	STATIC_REQUIRE(EARLIER > cdn::WORK_PAGE_ENTRIES);
	for (size_t piece = 0; piece < EARLIER; piece++) {
		engine::assets::WorkScope work("meshes/earlier.mesh", WorkStage::Serve);
	}

	Host host(true);
	const auto source = Named(host.Address(), KEY);
	{
		engine::assets::WorkScope work("meshes/remote.mesh", WorkStage::Serve);
		work.Out(12);
	}
	studio::RemoteWork remote;
	poll(remote, host, source);
	REQUIRE(remote.State() == RemoteWorkState::Reading);
	CHECK(history.Cursor > 0);
	// The rest follows without waiting for the interval, page after page.
	const auto unread = [&] {
		const WorkPage rest = WorkLog::Process().Read(history.Cursor);
		return !rest.Samples.empty() || !rest.Memory.empty();
	};
	for (int turn = 0; turn < 20000 && unread(); turn++) {
		host.Listening->Pump(3'000'000);
		remote.Poll(source, now, history);
	}
	REQUIRE_FALSE(unread());
	CHECK(host.Listening->Counters().WorkPages > 1);
	const auto named = [&](std::string_view asset) {
		return static_cast<size_t>(
			std::ranges::count(history.Pieces, asset, &engine::assets::WorkSample::Asset)
		);
	};
	CHECK(named("meshes/earlier.mesh") == EARLIER);
	CHECK(named("meshes/remote.mesh") == 1);
	// The origin's clock runs on between two answers.
	CHECK(remote.ClockAt(now + SECOND, history) == history.Now + SECOND);

	// It is asked again only after the interval, and then only for what is new.
	const size_t pieces = history.Pieces.size();
	const uint64_t pages = host.Listening->Counters().WorkPages;
	const auto settle = [&] {
		for (int turn = 0; turn < 2000; turn++) {
			host.Listening->Pump(3'000'000);
			remote.Poll(source, now, history);
		}
	};
	settle();
	CHECK(host.Listening->Counters().WorkPages == pages);
	{ engine::assets::WorkScope work("meshes/next.mesh", WorkStage::Serve); }
	now += studio::RemoteWork::INTERVAL_NANOSECONDS;
	settle();
	CHECK(host.Listening->Counters().WorkPages == pages + 1);
	CHECK(history.Pieces.size() == pieces + 1);
	CHECK(named("meshes/next.mesh") == 1);

	// Every way it can fail is told apart, and none of them empties the graph.
	studio::RemoteWork wrong, closed, lost, bad, silent;
	poll(wrong, host, Named(host.Address(), "another"));
	CHECK(wrong.State() == RemoteWorkState::Refused);
	Host quiet(false);
	poll(closed, quiet, Named(quiet.Address(), KEY));
	CHECK(closed.State() == RemoteWorkState::NotShared);
	bad.Poll(Named("no port here", KEY), now, history);
	CHECK(bad.State() == RemoteWorkState::BadAddress);
	lost.Poll(Named("127.0.0.1:9", KEY), now, history);
	for (int turn = 0; turn < 2000 && lost.State() == RemoteWorkState::Asking; turn++)
		lost.Poll(Named("127.0.0.1:9", KEY), now, history);
	CHECK(lost.State() == RemoteWorkState::Unreachable);
	// One that takes the connection and never answers is given up on.
	silent.Poll(source, now, history);
	silent.Poll(source, now + SECOND, history);
	CHECK(silent.State() == RemoteWorkState::Asking);
	silent.Poll(source, now + studio::RemoteWork::TIMEOUT_NANOSECONDS, history);
	CHECK(silent.State() == RemoteWorkState::Unreachable);
	CHECK(history.Pieces.size() == pieces + 1);
}

TEST_CASE("a short dock has the table beside the graph, and both still work", "[studio][work]") {
	panelpicture::Context context({1200.0f, 220.0f});
	studio::Editor editor;
	studio::ContentProcessingPanel &panel = Probe::Panel(editor);
	const auto draw = [&] { Probe::Draw(editor, true); };
	const uint64_t now = engine::core::Clock::Nanoseconds();
	REQUIRE(now > 130 * SECOND);
	panel.History.Take(TwoMinutes(now));
	for (int settle = 0; settle < 3; settle++)
		panelpicture::Frame(draw);

	const ImGuiTable *table = panelpicture::TableOf(8);
	REQUIRE(table != nullptr);
	CHECK(table->OuterRect.Min.x > 550.0f);
	// Room for a header and seven rows, where under the graph there was none.
	CHECK(table->OuterRect.GetHeight() > ImGui::GetTextLineHeight() * 8.0f);

	// The names keep room beside the figures.
	CHECK(table->Columns[0].WidthGiven > 200.0f);

	const auto &shown = panel.Shown.Moment;
	float at = 590.0f;
	for (; at > 0.0f; at -= 4.0f) {
		panelpicture::Frame(draw, {at, 100.0f});
		if (shown.Span.To - shown.Span.From == SECOND / 2 && Names(shown, "meshes/ruin_arch.glb")) break;
	}
	REQUIRE(at > 150.0f);
	panelpicture::Frame(draw, {at, 100.0f});
	panelpicture::SavePanelPicture("content-processing-short");
	panelpicture::Click(draw, {900.0f, 150.0f});
	CHECK_FALSE(panel.Pin.Held.has_value());
	panelpicture::Click(draw, {at, 100.0f});
	CHECK(panel.Pin.Held.has_value());
}
