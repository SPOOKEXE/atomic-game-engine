#include <engine/net/http/Server.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <installer/Archives.hpp>
#include <installer/Catalogue.hpp>
#include <installer/Download.hpp>
#include <installer/Installer.hpp>
#include <installer/Releases.hpp>
#include <string>
#include <thread>
#include <vector>

TEST_SUITE_ID("installer.install")

using namespace installer;

namespace {
	namespace fs = std::filesystem;

	// The same stored-zip writer as the archive tests, kept local so this
	// file stays independent of test-internal helpers.
	uint32_t Crc32(const std::string &data) {
		uint32_t crc = 0xffffffffu;
		for (unsigned char byte : data) {
			crc ^= byte;
			for (int bit = 0; bit < 8; ++bit)
				crc = (crc & 1) ? (crc >> 1) ^ 0xedb88320u : crc >> 1;
		}
		return crc ^ 0xffffffffu;
	}

	void Put16(std::vector<std::byte> &out, uint16_t value) {
		out.push_back(static_cast<std::byte>(value & 0xff));
		out.push_back(static_cast<std::byte>((value >> 8) & 0xff));
	}

	void Append(std::vector<std::byte> &out, const std::string &text) {
		for (char c : text)
			out.push_back(static_cast<std::byte>(c));
	}

	void Put32(std::vector<std::byte> &out, uint32_t value) {
		for (int shift = 0; shift < 32; shift += 8)
			out.push_back(static_cast<std::byte>((value >> shift) & 0xff));
	}

	std::vector<std::byte> MakeStoredZip(const std::string &name, const std::string &data) {
		std::vector<std::byte> out;
		const uint32_t crc = Crc32(data);
		Put32(out, 0x04034b50u);
		Put16(out, 20);
		Put16(out, 0);
		Put16(out, 0);
		Put16(out, 0);
		Put16(out, 0);
		Put32(out, crc);
		Put32(out, static_cast<uint32_t>(data.size()));
		Put32(out, static_cast<uint32_t>(data.size()));
		Put16(out, static_cast<uint16_t>(name.size()));
		Put16(out, 0);
		Append(out, name);
		Append(out, data);
		const uint32_t centralOffset = static_cast<uint32_t>(out.size());
		Put32(out, 0x02014b50u);
		Put16(out, 20);
		Put16(out, 20);
		Put16(out, 0);
		Put16(out, 0);
		Put16(out, 0);
		Put16(out, 0);
		Put32(out, crc);
		Put32(out, static_cast<uint32_t>(data.size()));
		Put32(out, static_cast<uint32_t>(data.size()));
		Put16(out, static_cast<uint16_t>(name.size()));
		Put16(out, 0);
		Put16(out, 0);
		Put16(out, 0);
		Put16(out, 0);
		Put32(out, 0);
		Put32(out, 0);
		Append(out, name);
		const uint32_t centralSize = static_cast<uint32_t>(out.size() - centralOffset);
		Put32(out, 0x06054b50u);
		Put16(out, 0);
		Put16(out, 0);
		Put16(out, 1);
		Put16(out, 1);
		Put32(out, centralSize);
		Put32(out, centralOffset);
		Put16(out, 0);
		return out;
	}

	// A stored zip with several entries, for archives that hold more than
	// one program tree, as the runtime archive does.
	std::vector<std::byte>
	MakeStoredZipEntries(const std::vector<std::pair<std::string, std::string>> &entries) {
		std::vector<std::byte> out;
		struct Record {
			std::string name;
			uint32_t crc;
			uint32_t size;
			uint32_t offset;
		};
		std::vector<Record> records;
		for (const auto &[name, data] : entries) {
			Record record;
			record.name = name;
			record.crc = Crc32(data);
			record.size = static_cast<uint32_t>(data.size());
			record.offset = static_cast<uint32_t>(out.size());
			Put32(out, 0x04034b50u);
			Put16(out, 20);
			Put16(out, 0);
			Put16(out, 0);
			Put16(out, 0);
			Put16(out, 0);
			Put32(out, record.crc);
			Put32(out, record.size);
			Put32(out, record.size);
			Put16(out, static_cast<uint16_t>(name.size()));
			Put16(out, 0);
			Append(out, name);
			Append(out, data);
			records.push_back(record);
		}
		const uint32_t centralOffset = static_cast<uint32_t>(out.size());
		for (const Record &record : records) {
			Put32(out, 0x02014b50u);
			Put16(out, 20);
			Put16(out, 20);
			Put16(out, 0);
			Put16(out, 0);
			Put16(out, 0);
			Put16(out, 0);
			Put32(out, record.crc);
			Put32(out, record.size);
			Put32(out, record.size);
			Put16(out, static_cast<uint16_t>(record.name.size()));
			Put16(out, 0);
			Put16(out, 0);
			Put16(out, 0);
			Put16(out, 0);
			Put32(out, 0);
			Put32(out, record.offset);
			Append(out, record.name);
		}
		const uint32_t centralSize = static_cast<uint32_t>(out.size() - centralOffset);
		Put32(out, 0x06054b50u);
		Put16(out, 0);
		Put16(out, 0);
		Put16(out, static_cast<uint16_t>(records.size()));
		Put16(out, static_cast<uint16_t>(records.size()));
		Put32(out, centralSize);
		Put32(out, centralOffset);
		Put16(out, 0);
		return out;
	}

	fs::path Scratch(const std::string &name) {
		const fs::path dir = fs::temp_directory_path() / ("atomic-installer-install-" + name);
		fs::remove_all(dir);
		fs::create_directories(dir);
		return dir;
	}

	// Build a manifest whose client archive is a real zip on disk, with the
	// digest computed from it, and a downloader that copies that file.
	struct Fixture {
		fs::path dir;
		fs::path source;
		Manifest manifest;
		Downloader downloader;
	};

	Fixture MakeFixture() {
		Fixture fixture;
		fixture.dir = Scratch("fixture");
		fixture.source = fixture.dir / "atomic-client-0.29.0-linux-x86_64.zip";
		{
			std::ofstream out(fixture.source, std::ios::binary | std::ios::trunc);
			const std::vector<std::byte> zip = MakeStoredZip("client/client", "#!/bin/sh\n");
			out.write(reinterpret_cast<const char *>(zip.data()), static_cast<std::streamsize>(zip.size()));
		}
		std::string hex, error;
		REQUIRE(Sha256File(fixture.source, hex, error));
		fixture.manifest.Version = "0.29.0";
		fixture.manifest.Platform = "linux-x86_64";
		fixture.manifest.ReleaseTag = "v0.29.0";
		fixture.manifest.Components.push_back(
			{"client",
			 "atomic-client-0.29.0-linux-x86_64.zip",
			 "https://example.invalid/client.zip",
			 hex,
			 0,
			 {},
			 {}}
		);
		const fs::path source = fixture.source;
		fixture.downloader = [source](const std::string &, const fs::path &dest, std::string &error) {
			std::error_code ignored;
			fs::copy_file(source, dest, fs::copy_options::overwrite_existing, ignored);
			if (ignored) {
				error = "cannot copy fixture archive: " + ignored.message();
				return false;
			}
			return true;
		};
		return fixture;
	}
} // namespace

TEST_CASE("install lays a component out as <root>/<id>/<id> and records it", "[installer]") {
	Fixture fixture = MakeFixture();
	const fs::path root = fixture.dir / "root";
	std::string error;
	REQUIRE(Install(fixture.manifest, {"client"}, root, fixture.downloader, nullptr, error));
	CHECK(fs::exists(root / "client" / "client"));
	InstallState state;
	REQUIRE(LoadState(root, state, error));
	CHECK(state.Version == "0.29.0");
	CHECK(state.Components.count("client") == 1);
	CHECK(state.Components.at("client").Sha256 == fixture.manifest.Components[0].Sha256);
	fs::remove_all(fixture.dir);
}

TEST_CASE("the runtime archive installs client and launcher under one root", "[installer]") {
	const fs::path dir = Scratch("runtime");
	const fs::path source = dir / "atomic-runtime-0.29.0-linux-x86_64.zip";
	{
		std::ofstream out(source, std::ios::binary | std::ios::trunc);
		const std::vector<std::byte> zip = MakeStoredZipEntries({
			{"runtime/client/client", "#!/bin/sh\n"},
			{"runtime/launcher/launcher", "#!/bin/sh\n"},
		});
		out.write(reinterpret_cast<const char *>(zip.data()), static_cast<std::streamsize>(zip.size()));
	}
	std::string hex, error;
	REQUIRE(Sha256File(source, hex, error));
	Manifest manifest;
	manifest.Version = "0.29.0";
	manifest.Platform = "linux-x86_64";
	manifest.ReleaseTag = "v0.29.0";
	manifest.Components.push_back(
		{"runtime",
		 "atomic-runtime-0.29.0-linux-x86_64.zip",
		 "https://example.invalid/runtime.zip",
		 hex,
		 0,
		 {"client", "launcher"},
		 {}}
	);
	const Downloader downloader = [source](const std::string &, const fs::path &dest, std::string &error) {
		std::error_code ignored;
		fs::copy_file(source, dest, fs::copy_options::overwrite_existing, ignored);
		if (ignored) {
			error = "cannot copy fixture archive: " + ignored.message();
			return false;
		}
		return true;
	};
	const fs::path root = dir / "root";
	REQUIRE(Install(manifest, {"runtime"}, root, downloader, nullptr, error));
	CHECK(fs::exists(root / "runtime" / "client" / "client"));
	CHECK(fs::exists(root / "runtime" / "launcher" / "launcher"));
	InstallState state;
	REQUIRE(LoadState(root, state, error));
	CHECK(state.Components.count("runtime") == 1);
	CHECK(state.Components.at("runtime").Archive == "atomic-runtime-0.29.0-linux-x86_64.zip");
	size_t removed = 0;
	REQUIRE(Uninstall(root, {"runtime"}, removed, error));
	CHECK(removed == 1);
	CHECK_FALSE(fs::exists(root / "runtime"));
	fs::remove_all(dir);
}

TEST_CASE("install refuses an archive whose digest does not match", "[installer]") {
	Fixture fixture = MakeFixture();
	fixture.manifest.Components[0].Sha256 = std::string(64, '0');
	const fs::path root = fixture.dir / "root";
	std::string error;
	CHECK_FALSE(Install(fixture.manifest, {"client"}, root, fixture.downloader, nullptr, error));
	CHECK_FALSE(error.empty());
	CHECK_FALSE(fs::exists(root / "client" / "client"));
	fs::remove_all(fixture.dir);
}

TEST_CASE("install rejects an unknown component before downloading", "[installer]") {
	Fixture fixture = MakeFixture();
	const fs::path root = fixture.dir / "root";
	std::string error;
	CHECK_FALSE(Install(fixture.manifest, {"nope"}, root, fixture.downloader, nullptr, error));
	CHECK_FALSE(error.empty());
	fs::remove_all(fixture.dir);
}

TEST_CASE("uninstall removes the folder and the record", "[installer]") {
	Fixture fixture = MakeFixture();
	const fs::path root = fixture.dir / "root";
	std::string error;
	REQUIRE(Install(fixture.manifest, {"client"}, root, fixture.downloader, nullptr, error));
	size_t removed = 0;
	REQUIRE(Uninstall(root, {"client"}, removed, error));
	CHECK(removed == 1);
	CHECK_FALSE(fs::exists(root / "client"));
	InstallState state;
	REQUIRE(LoadState(root, state, error));
	CHECK(state.Components.empty());
	fs::remove_all(fixture.dir);
}

TEST_CASE("the fetch downloader installs over a real HTTP socket", "[installer]") {
	// The one test that uses MakeFileFetcher(MakeNetworkAsker()) instead of a local copy:
	// the archive is served from engine::net::http::Server on loopback and
	// the install runs on a worker thread while this thread pumps the
	// listener, the shape a real release download takes minus the network.
	const fs::path dir = Scratch("fetch");
	const std::vector<std::byte> zip = MakeStoredZip("client/client", "#!/bin/sh\n");
	const fs::path source = dir / "archive.zip";
	{
		std::ofstream out(source, std::ios::binary | std::ios::trunc);
		out.write(reinterpret_cast<const char *>(zip.data()), static_cast<std::streamsize>(zip.size()));
	}
	std::string hex, error;
	REQUIRE(Sha256File(source, hex, error));

	auto listener = engine::net::http::Listen(0);
	REQUIRE(listener != nullptr);
	REQUIRE(listener->Open());
	REQUIRE(listener->Local().IsValid());

	Manifest manifest;
	manifest.Version = "0.29.0";
	manifest.Platform = "linux-x86_64";
	manifest.ReleaseTag = "v0.29.0";
	manifest.Components.push_back(
		{"client",
		 "atomic-client-0.29.0-linux-x86_64.zip",
		 "http://127.0.0.1:" + std::to_string(listener->Local().Port) +
			 "/atomic-client-0.29.0-linux-x86_64.zip",
		 hex,
		 0,
		 {},
		 {}}
	);

	const fs::path root = dir / "root";
	bool ok = false;
	std::string installError;
	std::atomic<bool> done{false};
	std::thread worker([&] {
		ok = Install(manifest, {"client"}, root, MakeFileFetcher(MakeNetworkAsker()), nullptr, installError);
		done = true;
	});

	const engine::net::http::Server::Handler handler = [&](const engine::net::http::Request &) {
		engine::net::http::Response response;
		response.Code = engine::net::http::Status::Ok;
		response.Body = zip;
		return response;
	};
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
	while (!done.load() && std::chrono::steady_clock::now() < deadline) {
		listener->Pump(handler);
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
	if (!done.load()) {
		listener->Close();
		worker.join();
		FAIL("fetch downloader did not finish within 20 seconds");
	}
	worker.join();
	REQUIRE(ok);
	CHECK(fs::exists(root / "client" / "client"));
	InstallState state;
	REQUIRE(LoadState(root, state, error));
	CHECK(state.Components.count("client") == 1);
	fs::remove_all(dir);
}

TEST_CASE("a component installs from the real releases, new and old", "[installer]") {
	// Live network, on purpose: nothing else can prove that GitHub's
	// certificate is trusted, its redirects are followed and its archives are
	// what the parsers expect. Set ATOMIC_LIVE_GITHUB=1 to run it; without the
	// flag the test is skipped, never silently passed.
	if (std::getenv("ATOMIC_LIVE_GITHUB") == nullptr)
		SKIP("set ATOMIC_LIVE_GITHUB=1 for the live GitHub test");

	const fs::path dir = Scratch("live-github");
	const Asker ask = MakeNetworkAsker();
	const TextFetcher fetch = MakeTextFetcher(ask);
	const std::string platform = DetectPlatform();
	std::vector<Release> releases;
	std::string error;
	REQUIRE(FetchReleases("SPOOKEXE/atomic-game-engine", platform, fetch, releases, error));
	// The second has one archive for everything.
	for (const std::string &tag : {releases.front().Tag, std::string("v0.27.0")}) {
		INFO(tag);
		const Release *release = FindRelease(releases, tag);
		REQUIRE(release != nullptr);
		Manifest manifest;
		const bool loaded = LoadManifest(*release, platform, fetch, manifest, error);
		INFO(error);
		REQUIRE(loaded);
		const bool installed = Install(manifest, {"cdn"}, dir / "root", MakeFileFetcher(ask), nullptr, error);
		INFO(error);
		REQUIRE(installed);
		InstallState state;
		REQUIRE(LoadState(dir / "root", state, error));
		CHECK("v" + state.Components.at("cdn").Version == tag);
		CHECK(fs::exists(ExecutableOf(dir / "root", "cdn")));
	}
	fs::remove_all(dir);
}

TEST_CASE("components of one archive are fetched once, and a failure keeps the old one", "[installer]") {
	const fs::path dir = Scratch("whole");
	const fs::path root = dir / "root";
	const fs::path source = dir / "atomic-0.27.0-linux-x86_64.zip";
	{
		std::ofstream out(source, std::ios::binary | std::ios::trunc);
		const std::vector<std::byte> zip = MakeStoredZipEntries({
			{"atomic-0.27.0-linux-x86_64/VERSION", "0.27.0"},
			{"atomic-0.27.0-linux-x86_64/client/client", "old client"},
			{"atomic-0.27.0-linux-x86_64/server/server", "old server"},
		});
		out.write(reinterpret_cast<const char *>(zip.data()), static_cast<std::streamsize>(zip.size()));
	}
	std::string hex, error;
	REQUIRE(Sha256File(source, hex, error));
	Manifest manifest;
	manifest.Version = "0.27.0";
	manifest.Platform = "linux-x86_64";
	manifest.ReleaseTag = "v0.27.0";
	for (const std::string id : {"client", "server", "cdn"}) {
		ManifestComponent component{id, source.filename().string(), "url", hex, 0, {}, {}};
		component.Folder = "atomic-0.27.0-linux-x86_64/" + id;
		manifest.Components.push_back(component);
	}
	int downloads = 0;
	const Downloader downloader = [&](const std::string &, const fs::path &dest, std::string &) {
		++downloads;
		return fs::copy_file(source, dest);
	};
	REQUIRE(Install(manifest, {"client", "server"}, root, downloader, nullptr, error));
	CHECK(downloads == 1);
	CHECK(fs::file_size(root / "client" / "client") == 10);
	CHECK(fs::exists(root / "server" / "server"));
	CHECK_FALSE(fs::exists(root / ".installer-tmp"));

	// What the archive lacks is not installed, and what was there is untouched.
	CHECK_FALSE(Install(manifest, {"client", "cdn"}, root, downloader, nullptr, error));
	CHECK(error.find("holds no 'cdn'") != std::string::npos);
	CHECK(fs::file_size(root / "client" / "client") == 10);

	InstallState state;
	REQUIRE(LoadState(root, state, error));
	CHECK(state.Components.size() == 2);
	CHECK(DescribeComponent(state, &manifest, "client") == "Installed 0.27.0");
	CHECK(DescribeComponent(state, nullptr, "client") == "Installed 0.27.0");
	CHECK(DescribeComponent(state, &manifest, "cdn") == "Not installed");
	CHECK(DescribeComponent(state, &manifest, "studio") == "Not in this release");
	manifest.Components[0].Sha256 = std::string(64, '0');
	CHECK(DescribeComponent(state, &manifest, "client") == "Installed 0.27.0, newer build available");
	manifest.Version = "0.28.0";
	CHECK(DescribeComponent(state, &manifest, "client") == "Installed 0.27.0, can change to 0.28.0");

	// One name that is not ours and nothing at all is removed.
	size_t removed = 0;
	CHECK_FALSE(Uninstall(root, {"client", "../whole"}, removed, error));
	CHECK(fs::exists(root / "client" / "client"));
	fs::remove_all(dir);
}

TEST_CASE("state round-trips through the state file", "[installer]") {
	const fs::path root = Scratch("state");
	InstallState state;
	state.Version = "0.29.0";
	state.Platform = "linux-x86_64";
	state.Components["client"] = {"0.29.0", "linux-x86_64", "atomic-client-0.29.0-linux-x86_64.zip", "abc"};
	std::string error;
	REQUIRE(SaveState(root, state, error));
	InstallState loaded;
	REQUIRE(LoadState(root, loaded, error));
	CHECK(loaded.Version == "0.29.0");
	CHECK(loaded.Components.at("client").Archive == "atomic-client-0.29.0-linux-x86_64.zip");
	fs::remove_all(root);
}
