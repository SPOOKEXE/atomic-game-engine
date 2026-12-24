// What an origin says its work cost: the samples a request leaves, the route
// that hands them over and the page both ends agree on.

#include <engine/assets/ChunkStore.hpp>
#include <engine/assets/Grant.hpp>
#include <engine/assets/Manifest.hpp>
#include <engine/assets/Signature.hpp>
#include <engine/assets/WorkLog.hpp>
#include <engine/net/http/Client.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cdn/Origin.hpp>
#include <cdn/Publisher.hpp>
#include <cdn/Service.hpp>
#include <cdn/WorkPage.hpp>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <vector>

TEST_SUITE_ID("cdn.work")
TEST_DEPENDS("cdn.service")
TEST_DEPENDS("cdn.publisher")
TEST_DEPENDS("engine.assets.work_log")

using cdn::ReadWorkPage;
using cdn::WriteWorkPage;
using engine::assets::ContentHash;
using engine::assets::WorkLog;
using engine::assets::WorkPage;
using engine::assets::WorkSample;
using engine::assets::WorkStage;
namespace http = engine::net::http;

namespace {
	namespace fs = std::filesystem;
	constexpr uint64_t NOW = 3'000'000;
	constexpr const char *KEY = "an-origin-secret";

	engine::assets::GrantKey Secret() {
		std::array<std::byte, engine::assets::GrantKey::BYTES> secret{};
		secret.fill(std::byte{7});
		return *engine::assets::GrantKey::FromSecret(secret);
	}

	// Two files published into one group and served.
	struct Host {
		fs::path Root;
		std::optional<engine::assets::Manifest> Catalogue;
		std::unique_ptr<cdn::Origin> Serving;
		std::unique_ptr<cdn::Service> Listening;

		Host(bool shares, const char *key) {
			static int serial = 0;
			Root = fs::temp_directory_path() / ("atomic-work-" + std::to_string(++serial));
			fs::remove_all(Root);
			fs::create_directories(Root / "content" / "meshes");
			for (const char *name : {"meshes/a.mesh", "meshes/b.mesh"}) {
				std::ofstream file(Root / "content" / name, std::ios::binary);
				for (int row = 0; row < 4000; row++)
					file << name << row * 2654435761u << '\n';
			}
			std::array<std::byte, 32> seed{};
			seed.fill(std::byte{31});
			REQUIRE(
				cdn::Publish(Root / "content", Root / "store", *engine::assets::SigningKey::FromSeed(seed))
					.has_value()
			);
			auto store = engine::assets::ChunkStore::Open(Root / "store", false);
			REQUIRE(store.has_value());
			engine::assets::SignatureBytes signature;
			Catalogue = store->ReadManifest(signature);
			REQUIRE(Catalogue.has_value());
			Serving = std::make_unique<cdn::Origin>(Secret());
			REQUIRE(Serving->Publish(
				std::make_shared<const cdn::Publication>(*cdn::ContentRoot::Mount(Root / "store"), *Catalogue)
			));
			cdn::ServiceSettings settings;
			settings.Ingest.Key = key;
			settings.ShareWork = shares;
			Listening = cdn::Serve(*Serving, std::move(*store), settings);
			REQUIRE(Listening != nullptr);
		}
		~Host() {
			std::error_code failure;
			fs::remove_all(Root, failure);
		}
		Host(const Host &) = delete;
		Host &operator=(const Host &) = delete;

		http::Response Ask(const std::string &target, const char *header, const std::string &value) {
			http::Request request;
			request.Verb = http::Method::Get;
			request.Target = target;
			request.Headers.push_back({.Name = header, .Value = value});
			auto fetcher = http::MakeClient({});
			const auto address = engine::net::Endpoint::LoopbackIPv4(Listening->Local().Port);
			const http::FetchId id = fetcher->Submit(address, request, "origin");
			for (int poll = 0; poll < 20000 && fetcher->StateOf(id) == http::FetchState::Pending; ++poll) {
				Listening->Pump(NOW);
				fetcher->Pump();
			}
			auto answer = fetcher->Take(id);
			REQUIRE(answer.has_value());
			return std::move(*answer);
		}

		http::Response Work(const std::string &cursor = "", const std::string &key = KEY) {
			return Ask("/work" + cursor, "x-atomic-ingest", key);
		}

		http::Status Bundle(const ContentHash &root, bool granted) {
			engine::assets::GrantScope scope;
			scope.Session = 1;
			scope.Bundles = {root};
			scope.ExpiresAtSeconds = granted ? NOW + 60 : NOW - 60;
			scope.ByteBudget = 1 << 24;
			std::string token;
			for (const std::byte value : engine::assets::Grant::Issue(scope, Secret())->Encode()) {
				constexpr std::string_view DIGITS = "0123456789abcdef";
				token += DIGITS[std::to_integer<size_t>(value) >> 4];
				token += DIGITS[std::to_integer<size_t>(value) & 15];
			}
			return Ask("/bundle/" + root.ToHex(), "x-atomic-grant", token).Code;
		}
	};

	std::string Text(const http::Response &response) {
		return {reinterpret_cast<const char *>(response.Body.data()), response.Body.size()};
	}
}

TEST_CASE("what an origin's work cost stays private until it is shared", "[cdn][work]") {
	Host quiet(false, KEY);
	CHECK(quiet.Work().Code == http::Status::NotFound);
	Host keyless(true, "");
	CHECK(keyless.Work().Code == http::Status::NotFound);

	Host shares(true, KEY);
	const http::Response wrong = shares.Work("", "not-the-secret");
	CHECK(wrong.Code == http::Status::Forbidden);
	CHECK(wrong.Body.empty());
	CHECK(shares.Work("/next").Code == http::Status::BadRequest);
	CHECK(shares.Work("shop").Code == http::Status::NotFound);
	CHECK(shares.Listening->Counters().WorkRefused == 1);
	CHECK(shares.Listening->Counters().WorkPages == 0);
	CHECK(shares.Work().Code == http::Status::Ok);
	CHECK(shares.Listening->Counters().WorkPages == 1);
}

TEST_CASE("a remote reader sees each group's work once", "[cdn][work]") {
	uint64_t cursor = WorkLog::Process().Read(0).Next;
	Host host(true, KEY);

	// Publishing hashed each file under its own name.
	auto page = ReadWorkPage(Text(host.Work("/" + std::to_string(cursor))));
	REQUIRE(page.has_value());
	std::map<std::string, uint64_t> hashed;
	for (const WorkSample &piece : page->Samples)
		if (piece.Stage == WorkStage::Hash) hashed[piece.Asset] = piece.BytesIn;
	REQUIRE(hashed.size() == 2);
	CHECK(hashed["meshes/a.mesh"] == fs::file_size(host.Root / "content" / "meshes" / "a.mesh"));
	const uint64_t run = page->Run;
	cursor = page->Next;

	REQUIRE(host.Catalogue->Bundles().size() == 1);
	const auto &group = host.Catalogue->Bundles()[0];
	CHECK(host.Bundle(group.Root, false) == http::Status::Forbidden);
	CHECK(host.Bundle(group.Root, true) == http::Status::Ok);
	CHECK(host.Bundle(group.Root, true) == http::Status::Ok);

	page = ReadWorkPage(Text(host.Work("/" + std::to_string(cursor))));
	REQUIRE(page.has_value());
	CHECK(page->Run == run);
	CHECK(page->Open.empty());
	std::map<WorkStage, std::vector<WorkSample>> stages;
	const std::string first = host.Catalogue->FindByRoot(group.Assets.front())->Name;
	for (const WorkSample &piece : page->Samples) {
		CHECK(piece.Asset == first + " +1");
		CHECK(piece.EndNanoseconds <= page->NowNanoseconds);
		stages[piece.Stage].push_back(piece);
	}
	// The refused request left nothing. The second was answered from the cache,
	// so it cost an answer and no compression.
	CHECK(stages.size() == 3);
	REQUIRE(stages[WorkStage::Load].size() == 1);
	CHECK(stages[WorkStage::Load][0].BytesIn == group.TotalBytes);
	REQUIRE(stages[WorkStage::Compress].size() == 1);
	CHECK(stages[WorkStage::Compress][0].CpuNanoseconds > 0);
	REQUIRE(stages[WorkStage::Serve].size() == 2);
	CHECK(stages[WorkStage::Serve][0].BytesOut > 0);
	CHECK(stages[WorkStage::Serve][0].BytesOut < group.TotalBytes);

	// Reading the record leaves nothing in it.
	page = ReadWorkPage(Text(host.Work("/" + std::to_string(page->Next))));
	REQUIRE(page.has_value());
	CHECK(page->Samples.empty());

	CHECK(host.Serving->Current()->NameOf(ContentHash{}) == ContentHash{}.ToHex());
}

TEST_CASE("a page reads back as it was written and a damaged one not at all", "[cdn][work]") {
	WorkPage page;
	page.Run = 0xFEED'0000'0000'0001;
	page.NowNanoseconds = 900;
	page.CompleteFrom = 100;
	page.Next = 12;
	page.More = true;
	page.Open.push_back({"now running.png", WorkStage::Encode, 850});
	page.Memory.push_back({11, 700, 4096});
	WorkSample piece{10, "a name with  spaces\nand a break", WorkStage::Decode, 200, 300, 90, 5, 64, 32};
	page.Samples.push_back(piece);
	piece.Sequence = 12;
	piece.Asset.clear();
	page.Samples.push_back(piece);

	const std::string text = WriteWorkPage(page);
	const auto read = ReadWorkPage(text);
	REQUIRE(read.has_value());
	CHECK(read->Run == page.Run);
	CHECK(read->NowNanoseconds == 900);
	CHECK(read->CompleteFrom == 100);
	CHECK(read->Next == 12);
	CHECK(read->More);
	REQUIRE(read->Open.size() == 1);
	CHECK(read->Open[0].Asset == "now running.png");
	CHECK(read->Open[0].StartNanoseconds == 850);
	REQUIRE(read->Memory.size() == 1);
	CHECK(read->Memory[0].Bytes == 4096);
	REQUIRE(read->Samples.size() == 2);
	CHECK(read->Samples[0].Asset == "a name with  spaces?and a break");
	CHECK(read->Samples[0].Stage == WorkStage::Decode);
	CHECK(read->Samples[0].GpuNanoseconds == 5);
	CHECK(read->Samples[0].BytesOut == 32);
	CHECK(read->Samples[1].Asset == "?");
	CHECK(WriteWorkPage(*read) == WriteWorkPage(*ReadWorkPage(WriteWorkPage(*read))));

	// Every cut of a page is either refused or has only whole lines in it.
	for (size_t length = 0; length < text.size(); length++) {
		const auto part = ReadWorkPage(std::string_view(text).substr(0, length));
		if (part) CHECK(part->Samples.size() <= 2);
	}

	// A newer origin may add a line and a stage.
	const auto newer = ReadWorkPage(
		"work 1\nrun 1\nnow 9\nfrom 0\nnext 1\nweather fine\npiece 1 2 3 1 0 0 0 polish rock.png\n"
	);
	REQUIRE(newer.has_value());
	REQUIRE(newer->Samples.size() == 1);
	CHECK(newer->Samples[0].Stage == WorkStage::Unknown);

	const std::string head = "work 1\nrun 1\nnow 9\nfrom 0\nnext 9\n";
	for (const char *line : {
			 "piece 1 3 2 1 0 0 0 load a",							   // ends before it starts
			 "piece 1 2 3 1 0 0 load a",							   // a number short
			 "piece 1 2 3 1 0 0 0 load ",							   // no name
			 "piece 1 2 3 -1 0 0 0 load a",							   // not a count
			 "piece 1 2 99999999999999999999999 1 0 0 0 load a",	   // past the range
			 "piece 2 2 3 1 0 0 0 load a\npiece 2 2 3 1 0 0 0 load a", // does not advance
			 "memory 1 2",
			 "open load a",
			 "next",
			 "run zz",
			 "now 1 2",
		 }) {
		INFO(line);
		CHECK_FALSE(ReadWorkPage(head + line + "\n").has_value());
	}
	CHECK_FALSE(ReadWorkPage(head + "open 1 load " + std::string(4096, 'n') + "\n").has_value());
	CHECK_FALSE(ReadWorkPage("").has_value());
	CHECK_FALSE(ReadWorkPage("work 2\nrun 1\nnext 1\n").has_value());
	CHECK_FALSE(ReadWorkPage("work 1\nrun 1\nnow 9\n").has_value());
	CHECK_FALSE(ReadWorkPage("work 1\nrun 0\nnext 1\n").has_value());

	std::string flood = head;
	for (size_t line = 1; line <= cdn::WORK_PAGE_ENTRIES + 1; line++)
		flood += "memory " + std::to_string(line) + " 1 1\n";
	CHECK_FALSE(ReadWorkPage(flood).has_value());
}
