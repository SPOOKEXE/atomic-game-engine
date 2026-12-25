// Demo assets come out of the folder beside the program, with no key and no source.

#include <engine/assets/AssetKind.hpp>
#include <engine/assets/ContentHash.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Paths.hpp>
#include <engine/delivery/Client.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

TEST_SUITE_ID("engine.delivery.packaged")
TEST_DEPENDS("engine.assets.packaged")
TEST_DEPENDS("engine.delivery.source")

using namespace engine;
using delivery::AssetClient;
using delivery::DeliverySettings;
using delivery::RequestId;
using delivery::RequestState;

namespace {
	struct Program {
		std::filesystem::path Root = core::Paths::Base() / "delivery-packaged-test";

		Program() {
			std::error_code ignored;
			std::filesystem::remove_all(Root, ignored);
			Write("demoassets/ice/pillar.amesh", "pillar");
			Write("@desktop/demoassets/ice/frost.atex", "desktop frost");
			Write("demoassets/ice/frost.atex", "frost");
			Write("demoassets/ice/wind.wav", "wind");
		}
		~Program() {
			std::error_code ignored;
			std::filesystem::remove_all(Root, ignored);
		}

		void Write(std::string_view name, std::string_view text) const {
			const auto path = Root / std::string(name);
			std::filesystem::create_directories(path.parent_path());
			std::ofstream(path, std::ios::binary) << text;
		}

		std::unique_ptr<AssetClient> Client() const {
			DeliverySettings settings;
			settings.Packaged = Root;
			settings.Profile = assets::DeliveryProfile::Desktop;
			auto client = delivery::MakeAssetClient(settings);
			REQUIRE(client != nullptr);
			return client;
		}
	};
}

TEST_CASE(
	"a client with only the shipped folder answers what is asked and nothing else", "[delivery][packaged]"
) {
	const Program program;
	const auto client = program.Client();

	// Nothing is read before it is named.
	CHECK(client->Pump() == 0);
	CHECK(client->Outstanding() == 0);
	CHECK_FALSE(client->Ready());
	CHECK(client->Exhausted());
	CHECK(client->Knows("demoassets/ice/pillar.amesh"));
	CHECK_FALSE(client->Knows("demoassets/ice/absent.amesh"));
	CHECK_FALSE(client->Knows("meshes/rock.amesh"));

	const RequestId pillar = client->Request("demoassets/ice/pillar.amesh");
	const RequestId frost = client->Request("demoassets/ice/frost.atex");
	const RequestId wind = client->Request("demoassets/ice/wind.wav");
	const RequestId absent = client->Request("demoassets/ice/absent.amesh");
	const RequestId escaping = client->Request("demoassets/../secret.txt");
	const RequestId elsewhere = client->Request("meshes/rock.amesh");
	// A result shows in `Pump` and at no other moment.
	CHECK(client->StateOf(pillar) == RequestState::Pending);
	CHECK(client->Pump() == 6);

	const std::optional<delivery::Asset> mesh = client->Take(pillar);
	REQUIRE(mesh);
	CHECK(mesh->Name == "demoassets/ice/pillar.amesh");
	CHECK(mesh->Kind == assets::AssetKind::Mesh);
	CHECK(mesh->Bytes.size() == std::string_view("pillar").size());
	CHECK(mesh->Root == assets::Hasher::Of(mesh->Bytes));

	// The copy for this machine, under the plain name.
	const std::optional<delivery::Asset> texture = client->Take(frost);
	REQUIRE(texture);
	CHECK(texture->Name == "demoassets/ice/frost.atex");
	CHECK(texture->Bytes.size() == std::string_view("desktop frost").size());

	REQUIRE(client->StateOf(wind) == RequestState::Ready);
	CHECK(client->Take(wind)->Kind == assets::AssetKind::Audio);
	CHECK(client->StateOf(absent) == RequestState::Failed);
	CHECK(client->StateOf(escaping) == RequestState::Failed);
	CHECK(client->StateOf(elsewhere) == RequestState::Failed);
}

TEST_CASE("large shipped files are read over several pumps", "[delivery][packaged]") {
	const Program program;
	const std::string large(6 * 1024 * 1024, 'x');
	for (const char *name : {"demoassets/a.wav", "demoassets/b.wav", "demoassets/c.wav"})
		program.Write(name, large);

	const auto client = program.Client();
	const RequestId requests[] = {
		client->Request("demoassets/a.wav"),
		client->Request("demoassets/b.wav"),
		client->Request("demoassets/c.wav"),
	};
	CHECK(client->Pump() == 2);
	CHECK(client->StateOf(requests[2]) == RequestState::Pending);
	CHECK(client->Pump() == 1);
	for (const RequestId request : requests)
		CHECK(client->StateOf(request) == RequestState::Ready);
}
