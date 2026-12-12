#include <engine/assets/Signature.hpp>
#include <engine/delivery/Source.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

TEST_SUITE_ID("engine.delivery.source")

using engine::assets::PublicKey;
using engine::delivery::DEFAULT_ORIGIN_PORT;
using engine::delivery::DeliverySettings;
using engine::delivery::Describe;
using engine::delivery::HostPermitted;
using engine::delivery::Source;
using engine::delivery::SourceKind;

namespace {
	PublicKey SomeKey() {
		PublicKey key;
		for (size_t index = 0; index < key.Value.size(); ++index) {
			key.Value[index] = static_cast<uint8_t>(index + 1);
		}
		return key;
	}

	Source Http(std::string name, std::string location) {
		return Source{
			.Name = std::move(name),
			.Kind = SourceKind::Http,
			.Location = std::move(location),
			.Enabled = true,
		};
	}
}

TEST_CASE(
	"the default points at this machine and is unusable until it has a publisher key", "[delivery][source]"
) {
	// The default points at this machine.
	{
		// A game being developed has its content beside it, and a default pointing
		// anywhere else would make the first run depend on a network.
		const DeliverySettings settings = DeliverySettings::Default();
		REQUIRE(settings.Sources.size() == 1);
		CHECK(settings.Sources[0].Kind == SourceKind::Http);
		CHECK(settings.Sources[0].Location == "127.0.0.1:" + std::to_string(DEFAULT_ORIGIN_PORT));
	}

	// A default with no publisher key is not usable.
	{
		// There is no sensible default for a root of trust, and inventing one would
		// make an unconfigured client look configured. A client that accepts an
		// unsigned manifest has no trust boundary at all.
		DeliverySettings settings = DeliverySettings::Default();
		CHECK_FALSE(settings.IsValid());

		settings.Publisher = SomeKey();
		CHECK(settings.IsValid());
	}

	// Every source kind has a name.
	{
		CHECK(std::string(Describe(SourceKind::Directory)) == "directory");
		CHECK(std::string(Describe(SourceKind::Http)) == "http");
	}
}

TEST_CASE("usable sources are the valid enabled ones in priority order", "[delivery][source]") {
	// An http source needs host and port.
	{
		CHECK(Http("a", "127.0.0.1:9080").IsValid());
		CHECK(Http("a", "[::1]:9080").IsValid());

		CHECK_FALSE(Http("a", "127.0.0.1").IsValid());
		CHECK_FALSE(Http("a", "127.0.0.1:").IsValid());
		CHECK_FALSE(Http("a", ":9080").IsValid());
		CHECK_FALSE(Http("a", "127.0.0.1:0").IsValid());
		CHECK_FALSE(Http("a", "127.0.0.1:70000").IsValid());
		CHECK_FALSE(Http("", "127.0.0.1:9080").IsValid());
		CHECK_FALSE(Http("a", "").IsValid());
	}

	// Order is priority and a disabled source is skipped but kept.
	{
		// Kept rather than removed, so the studio can turn an origin off without
		// losing how it was configured - which is what somebody wants while they
		// are working out which one is broken.
		DeliverySettings settings;
		settings.Publisher = SomeKey();
		settings.Sources = {
			Http("near", "127.0.0.1:9080"),
			Http("far", "10.0.0.5:9080"),
		};
		settings.Sources[0].Enabled = false;

		const std::vector<Source> usable = settings.Usable();
		REQUIRE(usable.size() == 1);
		CHECK(usable[0].Name == "far");
		// The disabled row is still in the settings.
		CHECK(settings.Sources.size() == 2);
	}

	// An invalid source is passed over rather than failing the list.
	{
		DeliverySettings settings;
		settings.Publisher = SomeKey();
		settings.Sources = {
			Http("broken", "not-an-address"),
			Http("working", "127.0.0.1:9080"),
		};

		const std::vector<Source> usable = settings.Usable();
		REQUIRE(usable.size() == 1);
		CHECK(usable[0].Name == "working");
		CHECK(settings.IsValid());
	}

	// Settings naming no usable source are not valid.
	{
		DeliverySettings settings;
		settings.Publisher = SomeKey();
		settings.Sources = {Http("broken", "not-an-address")};
		CHECK_FALSE(settings.IsValid());
	}
}

// --- the request-forgery check --------------------------------------------

TEST_CASE("the host allow-list refuses request forgery by host, not port", "[delivery][source]") {
	// An empty allow-list permits anything.
	{
		// Right for a list a person typed into their own preferences. A list
		// assembled from session data a server sent must fill it in.
		CHECK(HostPermitted("10.0.0.5:9080", {}));
	}

	// A host outside the allow-list is refused.
	{
		// A client told to fetch from an arbitrary host is a request-forgery
		// primitive, so a descriptor is validated against the session's declared
		// origins.
		const std::vector<std::string> allowed{"cdn.example.com", "127.0.0.1"};

		CHECK(HostPermitted("127.0.0.1:9080", allowed));
		CHECK(HostPermitted("cdn.example.com:443", allowed));
		CHECK_FALSE(HostPermitted("169.254.169.254:80", allowed));
		CHECK_FALSE(HostPermitted("evil.example.com:9080", allowed));
	}

	// The allow-list matches the host and not the port.
	{
		// An operator declares which machines are permitted; a port is a deployment
		// detail of a machine that was already permitted.
		const std::vector<std::string> allowed{"127.0.0.1"};
		CHECK(HostPermitted("127.0.0.1:9080", allowed));
		CHECK(HostPermitted("127.0.0.1:1234", allowed));
	}

	// A refused host makes that source unusable.
	{
		// The check lives with the source list rather than at the call sites, so a
		// call site added later cannot forget it.
		DeliverySettings settings;
		settings.Publisher = SomeKey();
		settings.Sources = {Http("elsewhere", "169.254.169.254:80")};
		settings.AllowedHosts = {"127.0.0.1"};

		CHECK(settings.Usable().empty());
		CHECK_FALSE(settings.IsValid());
	}
}
