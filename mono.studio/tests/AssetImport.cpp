// Imports as the assets panel and the control tools drive them, without a
// window: what a frame waits for, what it is given, and what each ending says.

#include "AssetImport.hpp"

#include "AssetImportTools.hpp"

#include <engine/parallel/Jobs.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <random>
#include <string>
#include <thread>
#include <vector>

TEST_SUITE_ID("studio.asset-import")
TEST_DEPENDS("tools.assetc.pipeline")

namespace {
	namespace fs = std::filesystem;
	using engine::assets::AssetKind;
	using nlohmann::json;
	using studio::AssetImportRequest;
	using studio::AssetImportResult;
	using studio::AssetImports;
	using studio::AssetImportStage;
	using studio::ReadyAsset;

	struct Workers {
		Workers() {
			engine::parallel::Jobs::Start(3);
		}
		~Workers() {
			engine::parallel::Jobs::Stop();
		}
	};

	struct Desk {
		fs::path Root;

		Desk() {
			std::random_device device;
			Root = fs::temp_directory_path() / ("studio-import-" + std::to_string(device()));
			fs::create_directories(Root / "art");
		}
		~Desk() {
			std::error_code error;
			fs::remove_all(Root, error);
		}
		Desk(const Desk &) = delete;
		Desk &operator=(const Desk &) = delete;

		engine::assets::LocalPaths Store() const {
			return engine::assets::LocalPathsUnder(Root / "store");
		}
		void Write(const std::string &name, std::string_view text) const {
			fs::create_directories((Root / "art" / name).parent_path());
			std::ofstream file(Root / "art" / name, std::ios::binary | std::ios::trunc);
			file.write(text.data(), static_cast<std::streamsize>(text.size()));
			REQUIRE(file.good());
		}
	};

	std::string Bitmap(uint32_t side, uint32_t seed) {
		std::string out(54, '\0');
		const auto put = [&out](size_t at, uint32_t value) {
			for (size_t byte = 0; byte < 4; byte++)
				out[at + byte] = static_cast<char>(value >> (8 * byte));
		};
		out[0] = 'B';
		out[1] = 'M';
		put(10, 54);
		put(14, 40);
		put(18, side);
		put(22, side);
		out[26] = 1;
		out[28] = 24;
		for (uint32_t y = 0; y < side; y++) {
			std::string row((side * 3 + 3) / 4 * 4, static_cast<char>(seed));
			for (uint32_t x = 0; x < side; x++)
				row[x * 3 + 1] = static_cast<char>(x * 7 + y * 3);
			out += row;
		}
		put(2, static_cast<uint32_t>(out.size()));
		return out;
	}

	constexpr std::string_view TRIANGLE =
		"mtllib crate.mtl\nusemtl wood\nv 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";

	// Turns frames until the import ends.
	struct Frames {
		std::vector<ReadyAsset> Given;
		size_t Most = 0;

		const AssetImportResult &Until(AssetImports &imports, uint64_t ticket, size_t bytes = 1 << 20) {
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
			while (imports.Find(ticket) == nullptr) {
				REQUIRE(std::chrono::steady_clock::now() < deadline);
				size_t frame = 0;
				size_t assets = 0;
				(void)imports.Poll(bytes, [&](ReadyAsset &asset) {
					frame += asset.Weight();
					assets++;
					Given.push_back(std::move(asset));
				});
				// One asset may be over the budget, and never two.
				CHECK((assets <= 1 || frame <= bytes));
				Most = std::max(Most, assets);
				// A person is told the file's own name, never its 64 letter hash.
				CHECK(imports.Progress().Source.size() < 64);
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
			return *imports.Find(ticket);
		}
		size_t Count(AssetKind kind) const {
			return static_cast<size_t>(std::count_if(Given.begin(), Given.end(), [kind](const auto &asset) {
				return asset.Kind == kind;
			}));
		}
	};
}

TEST_CASE("a folder dropped on the editor is copied, cooked and handed over by frames", "[studio][import]") {
	const Workers workers;
	const Desk desk;
	desk.Write("crate.obj", TRIANGLE);
	desk.Write("crate.mtl", "newmtl wood\nmap_Kd tex/wood.bmp\n");
	desk.Write("tex/wood.bmp", Bitmap(64, 1));
	desk.Write("tex/bumps.bmp", Bitmap(32, 2));
	desk.Write("wall.mat", "normal = tex/bumps.bmp\n");
	desk.Write("broken.fbx", "Kaydara FBX Binary  \x00 and nothing else");
	desk.Write("empty.png", "");
	AssetImports imports(desk.Store());
	CHECK_FALSE(imports.Busy());
	CHECK(imports.Last() == nullptr);

	AssetImportRequest request;
	request.Files = {desk.Root / "art"};
	request.Profiles = {engine::assets::DeliveryProfile::Desktop};
	request.MeshLods = true;
	const uint64_t ticket = imports.Start(request);
	// The call that a click makes does none of the work.
	CHECK(imports.Busy());
	CHECK(imports.Find(ticket) == nullptr);
	CHECK(imports.Progress().Ticket == ticket);

	Frames frames;
	const AssetImportResult &first = frames.Until(imports, ticket);
	INFO(studio::Summary(first));
	CHECK(first.Stage == AssetImportStage::Done);
	CHECK(first.Copied == 6);
	CHECK(first.Unreadable == 1);
	CHECK(first.Raw.size() == 6);
	CHECK(first.Report.Failures == 1);
	CHECK(first.Loaded == frames.Given.size());
	CHECK(frames.Count(AssetKind::Mesh) == 1);
	CHECK(frames.Count(AssetKind::Material) == 1);
	// Each picture once, and never the copy made for another machine. The store
	// is flat, so only its log says which one the material reads as numbers.
	CHECK(frames.Count(AssetKind::Texture) == 2);
	CHECK(std::count_if(frames.Given.begin(), frames.Given.end(), [](const ReadyAsset &asset) {
			  return asset.Kind == AssetKind::Texture &&
					 asset.Texture.Format == engine::assets::TextureFormat::RGBA8_LINEAR;
		  }) == 1);
	// The findings name the author's file and not the store's, the empty one
	// included.
	REQUIRE(first.Report.Notes.size() >= 2);
	CHECK(first.Report.Notes.front().File.ends_with("empty.png"));
	CHECK(std::any_of(first.Report.Notes.begin(), first.Report.Notes.end(), [](const assetc::Note &note) {
		return note.File.ends_with("art/broken.fbx") &&
			   note.Severity == engine::bake::ImportSeverity::Error && !note.Reason.empty();
	}));
	CHECK(fs::exists(desk.Store().Baked / "@desktop"));

	// The same folder again is no cooking at all, and the editor still gets it.
	frames.Given.clear();
	const AssetImportResult &again = frames.Until(imports, imports.Start(request));
	CHECK(again.Copied == 0);
	CHECK(again.Duplicates == 6);
	CHECK(again.Report.Cooked == 1); // The broken one is tried again.
	CHECK(again.Report.Reused == 5);
	CHECK(again.Loaded == 4);

	// Cooking what changed hands over nothing when nothing did, and takes away
	// what a deleted source gave.
	AssetImportRequest everything;
	everything.Everything = true;
	everything.Profiles = request.Profiles;
	everything.MeshLods = true;
	const AssetImportResult &still = frames.Until(imports, imports.Start(everything));
	CHECK(still.Loaded == 0);
	CHECK(still.Report.Removed == 0);
	for (const auto &entry : fs::directory_iterator(desk.Store().Raw))
		if (entry.path().extension() == ".bmp") fs::remove(entry.path());
	const AssetImportResult &pruned = frames.Until(imports, imports.Start(everything));
	CHECK(pruned.Report.Removed == 4);
	CHECK(pruned.Report.DanglingTextures == 1);
}

TEST_CASE("a folder cooked for this editor only writes nothing", "[studio][import]") {
	const Workers workers;
	const Desk desk;
	std::vector<std::string> sources;
	for (uint32_t index = 0; index < 70; index++) {
		sources.push_back("p" + std::to_string(index) + ".bmp");
		desk.Write(sources.back(), Bitmap(16, index));
	}
	desk.Write("models/crate.obj", TRIANGLE);
	sources.emplace_back("models/crate.obj");
	AssetImports imports(desk.Store());
	AssetImportRequest request;
	request.Folder = desk.Root / "art";
	request.Sources = sources;
	request.MemoryOnly = true;

	Frames frames;
	// A budget of one picture and a bit, so many frames share the folder.
	const AssetImportResult &result = frames.Until(imports, imports.Start(request), 2000);
	CHECK(result.Stage == AssetImportStage::Done);
	CHECK(result.Loaded == sources.size());
	CHECK(frames.Most <= 2);
	CHECK(frames.Count(AssetKind::Mesh) == 1);
	CHECK_FALSE(fs::exists(desk.Root / "store"));
	for (const assetc::Baked &row : result.Report.Assets)
		CHECK(row.Payload.empty());
}

// The stop falls before the worker begins, while it looks for the files and after the first copies,
// whichever a try hits: at each of them the author stopped it, and nothing failed.
TEST_CASE("an import stopped before its first file is stopped and not failed", "[studio][import]") {
	const Workers workers;
	const Desk desk;
	for (uint32_t index = 0; index < 60; index++)
		desk.Write("p" + std::to_string(index) + ".bmp", Bitmap(4, index));
	AssetImports imports(desk.Store());
	AssetImportRequest request;
	request.Files = {desk.Root / "art"};
	for (int attempt = 0; attempt < 200; attempt++) {
		const uint64_t running = imports.Start(request);
		const auto stop = std::chrono::steady_clock::now() + std::chrono::microseconds(attempt * 4);
		while (std::chrono::steady_clock::now() < stop) {}
		imports.Cancel();
		Frames frames;
		const AssetImportResult &result = frames.Until(imports, running);
		INFO("attempt " << attempt << ": " << result.Failure);
		REQUIRE(result.Stage == AssetImportStage::Cancelled);
	}
}

TEST_CASE("an import can be stopped, and the one after it runs", "[studio][import]") {
	const Workers workers;
	const Desk desk;
	for (uint32_t index = 0; index < 60; index++)
		desk.Write("p" + std::to_string(index) + ".bmp", Bitmap(128, index));
	AssetImports imports(desk.Store());
	AssetImportRequest request;
	request.Files = {desk.Root / "art"};
	const uint64_t running = imports.Start(request);
	const uint64_t waiting = imports.Start(request);
	CHECK(imports.Progress().Queued == 1);
	imports.Cancel();
	Frames frames;
	CHECK(frames.Until(imports, waiting).Stage == AssetImportStage::Cancelled);
	CHECK(frames.Until(imports, running).Stage == AssetImportStage::Cancelled);
	CHECK_FALSE(imports.Busy());

	frames.Given.clear();
	const AssetImportResult &whole = frames.Until(imports, imports.Start(request));
	CHECK(whole.Stage == AssetImportStage::Done);
	CHECK(whole.Report.Failures == 0);
	CHECK(frames.Given.size() == 60);

	// A path that is not there is said, and stops nothing else.
	request.Files = {desk.Root / "nowhere"};
	const AssetImportResult &missing = frames.Until(imports, imports.Start(request));
	CHECK(missing.Stage == AssetImportStage::Failed);
	CHECK(missing.Failure.find("nowhere") != std::string::npos);
	// Closing the editor in the middle of one waits for the worker and no more.
	request.Files = {desk.Root / "art"};
	(void)imports.Start(request);
}

TEST_CASE("the control tools drive the import the panel shows", "[studio][import]") {
	const Workers workers;
	const Desk desk;
	desk.Write("brick.bmp", Bitmap(32, 9));
	desk.Write("bad.psd", "8BPS");
	AssetImports imports(desk.Store());
	studio::ContentSources content;
	content.CookProfiles = {engine::assets::DeliveryProfile::Mobile};
	const std::vector<engine::control::Tool> tools = studio::AssetImportTools(imports, content);
	const auto call = [&](const char *name, const json &arguments, std::string &failure) {
		for (const engine::control::Tool &tool : tools)
			if (tool.Name == name) return tool.Call(arguments, failure);
		FAIL("no such tool");
		return json();
	};

	std::string failure;
	for (const json &wrong :
		 {json::object(),
		  json{{"files", "one"}},
		  json{{"files", json::array({1})}},
		  json{{"everything", 1}},
		  json{{"files", json::array({"a"})}, {"profiles", json::array({"toaster"})}}}) {
		failure.clear();
		(void)call("asset_import", wrong, failure);
		CHECK_FALSE(failure.empty());
	}
	CHECK_FALSE(imports.Busy());

	failure.clear();
	const json started =
		call("asset_import", json{{"files", json::array({(desk.Root / "art").string()})}}, failure);
	REQUIRE(failure.empty());
	const auto ticket = started.at("ticket").get<uint64_t>();
	CHECK(call("asset_import_status", json{{"ticket", ticket}}, failure).at("busy") == true);
	Frames frames;
	(void)frames.Until(imports, ticket);
	const json ended = call("asset_import_status", json{{"ticket", ticket}}, failure);
	REQUIRE(failure.empty());
	CHECK(ended.at("busy") == false);
	const json &result = ended.at("result");
	CHECK(result.at("state") == "done");
	CHECK(result.at("failures") == 1);
	CHECK(result.at("assets").size() == 1);
	CHECK(result.at("notes").at(0).at("file").get<std::string>().ends_with(".psd"));
	CHECK_FALSE(result.at("notes").at(0).at("reason").get<std::string>().empty());
	// The panel's choice was used, since the call named none.
	CHECK(fs::exists(desk.Store().Baked / "@mobile"));

	(void)call("asset_import_status", json{{"ticket", ticket + 7}}, failure);
	CHECK_FALSE(failure.empty());
	failure.clear();
	CHECK(call("asset_import_cancel", json::object(), failure).at("cancelled") == false);
}
