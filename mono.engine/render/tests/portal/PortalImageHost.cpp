#include "portal/PortalShadowTransport.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/portal/PortalGeometry.hpp>
#include <engine/render/portal/PortalImageHost.hpp>
#include <engine/scene/SurfaceAppearance.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <array>
#include <chrono>
#include <cmath>
#include <memory>
#include <optional>

TEST_SUITE_ID("engine.render.portalimagehost")
TEST_DEPENDS("engine.render.portalimageruntime")

namespace {
	using namespace engine;
	using namespace engine::render;
	constexpr PortalImageHost::Time START{};
	constexpr auto HOST_SOURCE_TIMEOUT = std::chrono::seconds(5);
	// Cold pipeline initialization needs a separate budget from image replies.
	constexpr auto HOST_PROCESS_STARTUP_TIMEOUT = std::chrono::seconds(60);
	struct Worlds {
		world::Universe Universe;
		world::WorldId Source = Universe.Create({.Name = core::Name("near")});
		world::WorldId Destination = Universe.Create({.Name = core::Name("far replica")});
		Worlds() {
			REQUIRE(Universe.ConfigurePresentation(123));
		}
		PortalImageDemand Demand(size_t slot = 0) const {
			PortalImageDemand demand;
			demand.DestinationWorld = core::Name("far");
			demand.Request.Key.PortalKey = "Door";
			demand.Request.Key.CameraRevision = 1;
			demand.Request.Width = demand.Request.Height = 8;
			demand.Request.PixelBudget = 64;
			demand.Request.ClipPlane = {0, 0, -1, -1};
			demand.Binding.World = Source.Index;
			demand.Binding.WorldName = core::Name("near");
			demand.Binding.ViewSlot = slot;
			demand.Binding.Portal = core::Name("Door");
			return demand;
		}
		PortalImageDestination Route() const {
			return {core::Name("far"), Destination};
		}
	};
}

TEST_CASE("portal host shares producers while retaining viewport endpoints", "[render][portal-host]") {
	Worlds worlds;
	Renderer renderer;
	PortalImageHost host(worlds.Universe, renderer);
	auto first = worlds.Demand();
	auto second = worlds.Demand(2);
	const auto route = worlds.Route();
	REQUIRE(host.Submit(worlds.Source, 0, std::span(&first, 1), std::span(&route, 1), START) == 1);
	REQUIRE(host.Submit(worlds.Source, 2, std::span(&second, 1), std::span(&route, 1), START) == 1);
	CHECK(host.Submit(worlds.Source, 0, std::span(&first, 1), std::span(&route, 1), START) == 0);
	CHECK(worlds.Universe.PresentationQueueUsage().Messages == 2);
	const auto pumped = host.Pump(0, 0, START);
	CHECK(pumped.Requests == 2);
	CHECK(pumped.Rendered == 0);
	CHECK(pumped.Sent == 2);
	CHECK(worlds.Universe.PresentationQueueUsage().Messages == 0);
	CHECK(host.Image(0, core::Name("Door")) == 0);
	host.RemoveViewport(0);
	CHECK(host.Submit(worlds.Source, 0, std::span(&first, 1), std::span(&route, 1), START) == 1);
	const auto previousProducer =
		worlds.Universe.LookupPresentation(worlds.Destination, PORTAL_REQUEST_CHANNEL);
	REQUIRE(previousProducer.Generation != 0);
	host.RemoveWorld(worlds.Destination);
	CHECK(worlds.Universe.PresentationQueueUsage().Messages == 0);
	const auto replacementProducer = host.Serve(worlds.Destination);
	CHECK(replacementProducer.Generation != 0);
	CHECK(replacementProducer.Generation != previousProducer.Generation);
	CHECK(host.Submit(worlds.Source, 2, std::span(&second, 1), std::span(&route, 1), START) == 1);
	CHECK(host.Pump(0, 0, START).Requests == 1);
	host.Clear();
	host.Clear();
	CHECK(worlds.Universe.PresentationQueueUsage().Messages == 0);
	CHECK(host.Image(0, core::Name("Door")) == 0);
	CHECK(
		worlds.Universe.OpenPresentation(worlds.Source, PortalReplyChannel(2)).Status ==
		world::PresentationStatus::Ok
	);
	CHECK(
		worlds.Universe.OpenPresentation(worlds.Destination, core::Name(PORTAL_REQUEST_CHANNEL)).Status ==
		world::PresentationStatus::Ok
	);
}

TEST_CASE("renaming an unrelated world preserves a pending portal request", "[render][portal-host]") {
	Worlds worlds;
	const auto unrelated = worlds.Universe.Create({.Name = core::Name("unrelated")});
	Renderer renderer;
	PortalImageHost host(worlds.Universe, renderer);
	const auto demand = worlds.Demand();
	const auto route = worlds.Route();
	REQUIRE(host.Submit(worlds.Source, 0, std::span(&demand, 1), std::span(&route, 1), START) == 1);
	const auto producer = worlds.Universe.LookupPresentation(worlds.Destination, PORTAL_REQUEST_CHANNEL);
	REQUIRE(worlds.Universe.TakePresentation(producer).size() == 1);
	std::vector<world::PresentationAddress> receipts;
	CHECK_FALSE(host.RenameReceipts(worlds.Destination, receipts));
	receipts.clear();
	REQUIRE(host.RenameReceipts(unrelated, receipts));
	REQUIRE(worlds.Universe.Rename(unrelated, core::Name("renamed"), receipts) == world::WorldStatus::Ok);
	host.RemoveWorld(unrelated, core::Name("unrelated"));
	CHECK(worlds.Universe.LookupPresentation(worlds.Destination, PORTAL_REQUEST_CHANNEL) == producer);
	CHECK(host.Submit(worlds.Source, 0, std::span(&demand, 1), std::span(&route, 1), START) == 0);
	CHECK(worlds.Universe.PresentationQueueUsage().Messages == 0);
}

TEST_CASE("recursive pending portal guards undiscovered world dependencies", "[render][portal-host]") {
	Worlds worlds;
	const auto unrelated = worlds.Universe.Create({.Name = core::Name("pending-unrelated")});
	Renderer renderer;
	PortalImageHost host(worlds.Universe, renderer);
	auto demand = worlds.Demand();
	demand.Request.RecursionDepth = 1;
	demand.Request.PixelBudget = 1024;
	const auto route = worlds.Route();
	REQUIRE(host.Submit(worlds.Source, 0, std::span(&demand, 1), std::span(&route, 1), START) == 1);
	const auto producer = worlds.Universe.LookupPresentation(worlds.Destination, PORTAL_REQUEST_CHANNEL);
	REQUIRE(worlds.Universe.TakePresentation(producer).size() == 1);
	std::vector<world::PresentationAddress> receipts;
	CHECK_FALSE(host.RenameReceipts(unrelated, receipts));
}

TEST_CASE("world rename rejects a foreign content binding", "[render][portal-host]") {
	Worlds worlds;
	const auto foreign = worlds.Universe.Create({.Name = core::Name("foreign")});
	Renderer renderer;
	PortalImageHost host(worlds.Universe, renderer);
	const std::array bindings{WorldContentOwner{core::Name("foreign"), core::Name("owner")}};
	host.SetContentOwner(worlds.Destination, core::Name("far replica"), bindings);
	std::vector<world::PresentationAddress> receipts;
	CHECK_FALSE(host.RenameReceipts(foreign, receipts));
}

TEST_CASE("renaming an idle portal destination preserves another pending portal", "[render][portal-host]") {
	Worlds worlds;
	const auto idle = worlds.Universe.Create({.Name = core::Name("idle destination")});
	Renderer renderer;
	PortalImageHost host(worlds.Universe, renderer);
	auto pendingDemand = worlds.Demand();
	auto idleDemand = worlds.Demand();
	idleDemand.DestinationWorld = core::Name("idle");
	idleDemand.Request.Key.PortalKey = "Other";
	idleDemand.Binding.Portal = core::Name("Other");
	const std::array demands{pendingDemand, idleDemand};
	const std::array routes{worlds.Route(), PortalImageDestination{core::Name("idle"), idle}};
	REQUIRE(host.Submit(worlds.Source, 0, demands, routes, START) == 2);
	const auto producer = worlds.Universe.LookupPresentation(worlds.Destination, PORTAL_REQUEST_CHANNEL);
	REQUIRE(worlds.Universe.TakePresentation(producer).size() == 1);
	const auto result = host.Pump(0, 0, START);
	CHECK(result.Requests == 1);
	CHECK(result.Sent == 1);
	(void)host.Pump(0, 0, START);
	REQUIRE(worlds.Universe.PresentationQueueUsage().Messages == 0);
	REQUIRE(host.InboxUsage().PendingCount == 1);
	std::vector<world::PresentationAddress> receipts;
	CHECK_FALSE(host.RenameReceipts(worlds.Destination, receipts));
	receipts.clear();
	REQUIRE(host.RenameReceipts(idle, receipts));
	REQUIRE(worlds.Universe.Rename(idle, core::Name("renamed"), receipts) == world::WorldStatus::Ok);
	host.RemoveWorld(idle, core::Name("idle destination"));
	CHECK(worlds.Universe.LookupPresentation(worlds.Destination, PORTAL_REQUEST_CHANNEL) == producer);
	CHECK(
		host.Submit(worlds.Source, 0, std::span(&pendingDemand, 1), std::span(routes).first(1), START) == 0
	);
	CHECK(worlds.Universe.PresentationQueueUsage().Messages == 0);
}

TEST_CASE(
	"renaming an idle portal destination rejects uncertain pending dependencies", "[render][portal-host]"
) {
	Worlds worlds;
	const auto idle = worlds.Universe.Create({.Name = core::Name("idle destination")});
	Renderer renderer;
	PortalImageHost host(worlds.Universe, renderer);
	auto pendingDemand = worlds.Demand();
	if (GENERATE(false, true))
		pendingDemand.Request.RecursionDepth = 1;
	else
		pendingDemand.Request.Entrance = PortalImageEntrance{"idle destination", {}, {1, 0, 0}, {0, 1, 0}};
	auto idleDemand = worlds.Demand();
	idleDemand.DestinationWorld = core::Name("idle");
	idleDemand.Request.Key.PortalKey = "Other";
	idleDemand.Binding.Portal = core::Name("Other");
	const std::array demands{pendingDemand, idleDemand};
	const std::array routes{worlds.Route(), PortalImageDestination{core::Name("idle"), idle}};
	REQUIRE(host.Submit(worlds.Source, 0, demands, routes, START) == 2);
	const auto producer = worlds.Universe.LookupPresentation(worlds.Destination, PORTAL_REQUEST_CHANNEL);
	REQUIRE(worlds.Universe.TakePresentation(producer).size() == 1);
	CHECK(host.Pump(0, 0, START).Sent == 1);
	(void)host.Pump(0, 0, START);
	REQUIRE(host.InboxUsage().PendingCount == 1);
	std::vector<world::PresentationAddress> receipts;
	CHECK_FALSE(host.RenameReceipts(idle, receipts));
}

TEST_CASE("renaming an unrelated world preserves a queued portal request", "[render][portal-host]") {
	Worlds worlds;
	const auto unrelated = worlds.Universe.Create({.Name = core::Name("unrelated")});
	Renderer renderer;
	PortalImageHost host(worlds.Universe, renderer);
	const auto demand = worlds.Demand();
	const auto route = worlds.Route();
	REQUIRE(host.Submit(worlds.Source, 0, std::span(&demand, 1), std::span(&route, 1), START) == 1);
	const auto producer = worlds.Universe.LookupPresentation(worlds.Destination, PORTAL_REQUEST_CHANNEL);
	REQUIRE(worlds.Universe.PresentationQueueUsage().Messages == 1);
	std::vector<world::PresentationAddress> receipts;
	REQUIRE(host.RenameReceipts(unrelated, receipts));
	REQUIRE(worlds.Universe.Rename(unrelated, core::Name("renamed"), receipts) == world::WorldStatus::Ok);
	host.RemoveWorld(unrelated, core::Name("unrelated"));
	const auto delivered = worlds.Universe.TakePresentation(producer);
	REQUIRE(delivered.size() == 1);
	PortalImageRequest request;
	std::string error;
	REQUIRE(DecodePortalImageRequest(delivered.front().Payload, request, error));
	CHECK(request.Key.PortalKey == "Door");
}

TEST_CASE("queued portal entrance prevents renaming its referenced world", "[render][portal-host]") {
	Worlds worlds;
	const auto referenced = worlds.Universe.Create({.Name = core::Name("entrance-world")});
	Renderer renderer;
	PortalImageHost host(worlds.Universe, renderer);
	auto demand = worlds.Demand();
	demand.Request.Entrance = PortalImageEntrance{"entrance-world", {}, {1, 0, 0}, {0, 1, 0}};
	const auto route = worlds.Route();
	REQUIRE(host.Submit(worlds.Source, 0, std::span(&demand, 1), std::span(&route, 1), START) == 1);
	std::vector<world::PresentationAddress> receipts;
	CHECK_FALSE(host.RenameReceipts(referenced, receipts));
	CHECK(worlds.Universe.Rename(referenced, core::Name("renamed"), receipts) == world::WorldStatus::Busy);
	CHECK(worlds.Universe.PresentationQueueUsage().Messages == 1);
}

TEST_CASE("renaming an unrelated world preserves a producer failure retry", "[render][portal-host]") {
	Worlds worlds;
	world::PresentationLimits limits;
	limits.MessagesPerEndpoint = 1;
	REQUIRE(worlds.Universe.ConfigurePresentation(124, limits));
	const auto unrelated = worlds.Universe.Create({.Name = core::Name("unrelated")});
	Renderer renderer;
	PortalImageHost host(worlds.Universe, renderer);
	const auto demand = worlds.Demand();
	const auto route = worlds.Route();
	REQUIRE(host.Submit(worlds.Source, 0, std::span(&demand, 1), std::span(&route, 1), START) == 1);
	const auto producer = worlds.Universe.LookupPresentation(worlds.Destination, PORTAL_REQUEST_CHANNEL);
	const auto replies = worlds.Universe.LookupPresentation(worlds.Source, PORTAL_REPLY_CHANNEL);
	const std::array junk{std::byte{0}};
	REQUIRE(
		worlds.Universe.SendPresentation(worlds.Destination, producer, replies, 999, junk) ==
		world::PresentationStatus::Ok
	);
	const auto first = host.Pump(0, 0, START);
	CHECK(first.Refused == 1);
	CHECK(first.Sent == 0);
	CHECK(worlds.Universe.PresentationQueueUsage().Messages == 0);
	std::vector<world::PresentationAddress> receipts;
	CHECK_FALSE(host.RenameReceipts(worlds.Source, receipts));
	CHECK_FALSE(host.RenameReceipts(worlds.Destination, receipts));
	receipts.clear();
	REQUIRE(host.RenameReceipts(unrelated, receipts));
	REQUIRE(worlds.Universe.Rename(unrelated, core::Name("renamed"), receipts) == world::WorldStatus::Ok);
	host.RemoveWorld(unrelated, core::Name("unrelated"));
	CHECK(worlds.Universe.LookupPresentation(worlds.Destination, PORTAL_REQUEST_CHANNEL) == producer);
	const auto retry = host.Pump(0, 0, START + std::chrono::milliseconds(1));
	CHECK(retry.Sent == 1);
	CHECK(host.InboxUsage().PendingCount == 0);
}

TEST_CASE("queued shadow replies retain only their referenced worlds", "[render][portal-host]") {
	Worlds worlds;
	const auto target = worlds.Universe.Create({.Name = core::Name("shadow-target")});
	const auto unrelated = worlds.Universe.Create({.Name = core::Name("shadow-unrelated")});
	Renderer renderer;
	PortalImageHost host(worlds.Universe, renderer);
	const auto producer = host.Serve(worlds.Destination);
	const auto replies = worlds.Universe.OpenPresentation(worlds.Source, core::Name(PORTAL_REPLY_CHANNEL));
	REQUIRE(producer.Generation != 0);
	REQUIRE(replies.Status == world::PresentationStatus::Ok);
	PortalShadowPull pull;
	pull.ParentEye = {21, "Door", 23, 29};
	pull.TargetProducer = {"shadow-target", "target", 1, 1};
	pull.TargetEye = {11, "Door", 13, 17};
	std::vector<std::byte> wire;
	std::string error;
	REQUIRE(EncodePortalShadowPull(pull, wire, error));
	const std::array<std::string_view, 1> references{"shadow-target"};
	REQUIRE(
		worlds.Universe.SendPresentation(
			worlds.Source,
			replies.Address,
			producer,
			1,
			wire,
			world::PresentationPriority::Routine,
			references
		) == world::PresentationStatus::Ok
	);
	REQUIRE(host.Pump(0, 0, START).Sent == 1);
	CHECK(worlds.Universe.Rename(target, core::Name("target-renamed")) == world::WorldStatus::Busy);
	CHECK(worlds.Universe.Rename(unrelated, core::Name("unrelated-renamed")) == world::WorldStatus::Ok);
}

TEST_CASE("queued capture refusals retain only their referenced worlds", "[render][portal-host]") {
	Worlds worlds;
	const auto target = worlds.Universe.Create({.Name = core::Name("capture-target")});
	const auto unrelated = worlds.Universe.Create({.Name = core::Name("capture-unrelated")});
	Renderer renderer;
	PortalImageHost host(worlds.Universe, renderer);
	const auto producer = host.Serve(worlds.Destination);
	const auto replies = worlds.Universe.OpenPresentation(worlds.Source, core::Name(PORTAL_REPLY_CHANNEL));
	REQUIRE(producer.Generation != 0);
	REQUIRE(replies.Status == world::PresentationStatus::Ok);
	auto request = worlds.Demand().Request;
	request.Key.RequestId = 1;
	request.Entrance = PortalImageEntrance{"capture-target", {}, {1, 0, 0}, {0, 1, 0}};
	std::vector<std::byte> wire;
	std::string error;
	REQUIRE(EncodePortalImageRequest(request, wire, error));
	const std::array<std::string_view, 1> references{"capture-target"};
	REQUIRE(
		worlds.Universe.SendPresentation(
			worlds.Source,
			replies.Address,
			producer,
			1,
			wire,
			world::PresentationPriority::Routine,
			references
		) == world::PresentationStatus::Ok
	);
	REQUIRE(host.Pump(0, 0, START).Sent == 1);
	CHECK(worlds.Universe.Rename(target, core::Name("target-renamed")) == world::WorldStatus::Busy);
	CHECK(worlds.Universe.Rename(unrelated, core::Name("unrelated-renamed")) == world::WorldStatus::Ok);
}

TEST_CASE("renaming an unrelated world preserves a completed shadow refusal", "[render][portal-host]") {
	Worlds worlds;
	const auto unrelated = worlds.Universe.Create({.Name = core::Name("unrelated")});
	Renderer renderer;
	PortalImageHost host(worlds.Universe, renderer);
	const auto producer = host.Serve(worlds.Destination);
	const auto replies = worlds.Universe.OpenPresentation(worlds.Source, core::Name(PORTAL_REPLY_CHANNEL));
	REQUIRE(producer.Generation != 0);
	REQUIRE(replies.Status == world::PresentationStatus::Ok);
	PortalShadowPull pull;
	pull.ParentEye = {21, "Door", 23, 29};
	pull.TargetProducer = {producer.World, producer.Channel, producer.Session, producer.Generation};
	pull.TargetEye = {11, "Door", 13, 17};
	std::vector<std::byte> wire;
	std::string error;
	REQUIRE(EncodePortalShadowPull(pull, wire, error));
	const auto send = [&] {
		return worlds.Universe.SendPresentation(worlds.Source, replies.Address, producer, 1, wire);
	};
	REQUIRE(send() == world::PresentationStatus::Ok);
	CHECK(host.Pump(0, 0, START).Sent == 1);
	const auto first = worlds.Universe.TakePresentation(replies.Address);
	REQUIRE(first.size() == 1);
	PortalShadowPacket packet;
	REQUIRE(DecodePortalShadowPacket(first.front().Payload, packet, error));
	CHECK(packet.Status == PortalImageStatus::Unavailable);
	std::vector<world::PresentationAddress> receipts;
	CHECK_FALSE(host.RenameReceipts(worlds.Source, receipts));
	CHECK_FALSE(host.RenameReceipts(worlds.Destination, receipts));
	receipts.clear();
	REQUIRE(host.RenameReceipts(unrelated, receipts));
	REQUIRE(worlds.Universe.Rename(unrelated, core::Name("renamed"), receipts) == world::WorldStatus::Ok);
	host.RemoveWorld(unrelated, core::Name("unrelated"));
	REQUIRE(send() == world::PresentationStatus::Ok);
	CHECK(host.Pump(0, 0, START + std::chrono::milliseconds(1)).Sent == 1);
	const auto retried = worlds.Universe.TakePresentation(replies.Address);
	REQUIRE(retried.size() == 1);
	CHECK(retried.front().Payload == first.front().Payload);
}

TEST_CASE("renaming an unrelated world preserves a backpressured shadow refusal", "[render][portal-host]") {
	Worlds worlds;
	world::PresentationLimits limits;
	limits.MessagesPerEndpoint = 1;
	REQUIRE(worlds.Universe.ConfigurePresentation(124, limits));
	const auto unrelated = worlds.Universe.Create({.Name = core::Name("unrelated")});
	Renderer renderer;
	PortalImageHost host(worlds.Universe, renderer);
	const auto producer = host.Serve(worlds.Destination);
	const auto replies = worlds.Universe.OpenPresentation(worlds.Source, core::Name(PORTAL_REPLY_CHANNEL));
	REQUIRE(producer.Generation != 0);
	REQUIRE(replies.Status == world::PresentationStatus::Ok);
	PortalShadowPull pull;
	pull.ParentEye = {21, "Door", 23, 29};
	pull.TargetProducer = {producer.World, producer.Channel, producer.Session, producer.Generation};
	pull.TargetEye = {11, "Door", 13, 17};
	std::vector<std::byte> wire;
	std::string error;
	REQUIRE(EncodePortalShadowPull(pull, wire, error));
	const std::array junk{std::byte{0}};
	REQUIRE(
		worlds.Universe.SendPresentation(worlds.Destination, producer, replies.Address, 999, junk) ==
		world::PresentationStatus::Ok
	);
	REQUIRE(
		worlds.Universe.SendPresentation(worlds.Source, replies.Address, producer, 1, wire) ==
		world::PresentationStatus::Ok
	);
	CHECK(host.Pump(0, 0, START).Sent == 0);
	REQUIRE(worlds.Universe.TakePresentation(replies.Address).size() == 1);
	CHECK(worlds.Universe.PresentationQueueUsage().Messages == 0);

	std::vector<world::PresentationAddress> receipts;
	CHECK_FALSE(host.RenameReceipts(worlds.Source, receipts));
	CHECK_FALSE(host.RenameReceipts(worlds.Destination, receipts));
	receipts.clear();
	REQUIRE(host.RenameReceipts(unrelated, receipts));
	REQUIRE(worlds.Universe.Rename(unrelated, core::Name("renamed"), receipts) == world::WorldStatus::Ok);
	host.RemoveWorld(unrelated, core::Name("unrelated"));
	CHECK(host.Pump(0, 0, START + std::chrono::milliseconds(1)).Sent == 1);
	const auto delivered = worlds.Universe.TakePresentation(replies.Address);
	REQUIRE(delivered.size() == 1);
	PortalShadowPacket packet;
	REQUIRE(DecodePortalShadowPacket(delivered.front().Payload, packet, error));
	CHECK(packet.Status == PortalImageStatus::Unavailable);
	CHECK(packet.Pull == pull);
	REQUIRE(
		worlds.Universe.SendPresentation(worlds.Source, replies.Address, producer, 1, wire) ==
		world::PresentationStatus::Ok
	);
	CHECK(host.Pump(0, 0, START + std::chrono::milliseconds(2)).Sent == 1);
	const auto repeated = worlds.Universe.TakePresentation(replies.Address);
	REQUIRE(repeated.size() == 1);
	CHECK(repeated.front().Payload == delivered.front().Payload);
}

TEST_CASE(
	"portal host rejects mismatched demand and cancels invisible pending work", "[render][portal-host]"
) {
	Worlds worlds;
	Renderer renderer;
	PortalImageHost host(worlds.Universe, renderer);
	auto demand = worlds.Demand();
	const auto route = worlds.Route();
	CHECK(host.Submit(worlds.Source, 2, std::span(&demand, 1), std::span(&route, 1), START) == 0);
	CHECK(worlds.Universe.PresentationQueueUsage().Messages == 0);
	REQUIRE(host.Submit(worlds.Source, 0, std::span(&demand, 1), std::span(&route, 1), START) == 1);
	CHECK(host.Submit(worlds.Source, 0, {}, {}, START) == 0);
	CHECK(worlds.Universe.PresentationQueueUsage().Messages == 0);
	CHECK(host.Pump(0, 0, START).Sent == 0);
	CHECK(host.Image(0, core::Name("Door")) == 0);
	CHECK(host.Submit(worlds.Source, 0, std::span(&demand, 1), {}, START) == 0);
	CHECK(host.Submit(worlds.Source, 0, std::span(&demand, 1), std::span(&route, 1), START) == 1);
	host.RemoveWorld(worlds.Source);
	CHECK(worlds.Universe.PresentationQueueUsage().Messages == 0);
}

TEST_CASE("portal host keeps a demanded capture while destination routing waits", "[render][portal-host]") {
	Worlds worlds;
	Renderer renderer;
	PortalImageHost host(worlds.Universe, renderer);
	auto demand = worlds.Demand();
	const auto route = worlds.Route();
	REQUIRE(host.Submit(worlds.Source, 0, std::span(&demand, 1), std::span(&route, 1), START) == 1);
	const auto producer = worlds.Universe.LookupPresentation(worlds.Destination, PORTAL_REQUEST_CHANNEL);
	REQUIRE(producer.Generation != 0);
	REQUIRE(worlds.Universe.TakePresentation(producer).size() == 1);

	// Topology and replica discovery can leave the destination unresolved for a
	// presentation frame. The existing capture remains valid until its owner is
	// explicitly retired, so the viewport must keep it in flight.
	CHECK(host.Submit(worlds.Source, 0, std::span(&demand, 1), {}, START) == 0);
	CHECK(host.Submit(worlds.Source, 0, std::span(&demand, 1), std::span(&route, 1), START) == 0);
}

TEST_CASE("portal host forwards the latest camera and geometry demand", "[render][portal-host]") {
	Worlds worlds;
	Renderer renderer;
	PortalImageHost host(worlds.Universe, renderer);
	const auto producer = host.Serve(worlds.Destination);
	REQUIRE(producer.Generation != 0);
	auto first = worlds.Demand();
	first.Request.Key.CameraRevision = 41;
	first.Request.Position = {1, 2, 3};
	first.Request.Orientation[3] = 1;
	auto latest = first;
	latest.Request.Key.CameraRevision = 42;
	latest.Request.Position = {4, 5, 6};
	latest.Request.Orientation = {0, 0, .70710677f, .70710677f};
	latest.Request.Frustum = {-.12f, .16f, -.08f, .11f, .2f, 300};
	PortalGeometry geometry;
	geometry.Rows.emplace_back();
	geometry.Rows.front().Name = "fresh-destination-geometry";
	std::string error;
	REQUIRE(EncodePortalGeometry(geometry, latest.Request.Geometry, error));
	const auto route = worlds.Route();
	REQUIRE(host.Submit(worlds.Source, 0, std::span(&first, 1), std::span(&route, 1), START) == 1);
	CHECK(host.Submit(worlds.Source, 0, std::span(&latest, 1), std::span(&route, 1), START) == 0);
	CHECK(host.Pump(0, 0, START).Requests == 1);

	const auto messages = worlds.Universe.TakePresentation(producer);
	REQUIRE(messages.size() == 1);
	PortalImageRequest captured;
	REQUIRE(DecodePortalImageRequest(messages.front().Payload, captured, error));
	uint64_t expectedCameraRevision = latest.Request.Key.CameraRevision;
	for (const auto byte : assets::Hasher::Of(latest.Request.Geometry).Digest)
		expectedCameraRevision = scene::MixSignature(expectedCameraRevision, byte);
	CHECK(captured.Key.CameraRevision == expectedCameraRevision);
	CHECK(captured.Position == latest.Request.Position);
	CHECK(captured.Orientation == latest.Request.Orientation);
	CHECK(captured.Frustum == latest.Request.Frustum);
	CHECK(captured.Geometry == latest.Request.Geometry);
}

TEST_CASE("portal host keeps a producer through world store replacement", "[render][portal-host]") {
	Worlds worlds;
	Renderer renderer;
	PortalImageHost host(worlds.Universe, renderer);
	const auto original = host.Serve(worlds.Destination);
	REQUIRE(original.Generation != 0);
	uint64_t previousIdentity = 0;
	REQUIRE(worlds.Universe.Enter(worlds.Destination, [&](ecs::Store &store) {
		previousIdentity = store.Identity();
		core::ByteWriter snapshot;
		REQUIRE(store.Save(snapshot));
		core::ByteReader reader(snapshot.Bytes());
		REQUIRE(store.LoadContents(reader));
		CHECK(store.Identity() != previousIdentity);
	}) == world::WorldStatus::Ok);

	CHECK(host.Pump(0, 0, START).Requests == 0);
	CHECK(worlds.Universe.LookupPresentation(worlds.Destination, PORTAL_REQUEST_CHANNEL) == original);
	CHECK(host.Serve(worlds.Destination) == original);

	auto demand = worlds.Demand();
	const auto route = worlds.Route();
	REQUIRE(host.Submit(worlds.Source, 0, std::span(&demand, 1), std::span(&route, 1), START) == 1);
	const auto progress = host.Pump(0, 0, START);
	CHECK(progress.Requests == 1);
	CHECK(progress.Sent == 1);
}

namespace {
	PortalImageReply SendRetainedBodyRequest(
		PortalImageHost &host,
		Worlds &worlds,
		const world::PresentationAddress &producer,
		const world::PresentationAddress &requester,
		uint64_t requestId
	) {
		PortalImageRequest request;
		request.Key = {requestId, "retained-eye", 1, 0};
		request.Scope = PortalImageScope::OpaqueLighting;
		request.OrderedLayers = true;
		request.RetainedBodyPlayer = "91";
		request.Projection = PortalImageProjection::Eye;
		request.ClipPlane = {};
		request.Frustum = {-.1f, .1f, -.1f, .1f, .1f, 100};
		request.Width = request.Height = 8;
		request.PixelBudget = 4 * 8 * 8;
		std::vector<std::byte> wire;
		std::string error;
		const bool encoded = EncodePortalImageRequest(request, wire, error);
		INFO(error);
		REQUIRE(encoded);
		REQUIRE(
			worlds.Universe.SendPresentation(worlds.Source, requester, producer, requestId, wire) ==
			world::PresentationStatus::Ok
		);
		CHECK(host.Pump(0, 0, START).Rendered == 0);
		const auto replies = worlds.Universe.TakePresentation(requester);
		REQUIRE(replies.size() == 1);
		PortalImageReply reply;
		REQUIRE(DecodePortalImageReply(replies.front().Payload, reply, error));
		CHECK(reply.Key == request.Key);
		CHECK(reply.Status == PortalImageStatus::Unavailable);
		CHECK(reply.Diagnostic.find("authoriz") != std::string::npos);
		return reply;
	}
}

TEST_CASE(
	"portal host forwards retained body policy to current and future producers", "[render][portal-host]"
) {
	const bool alreadyServing = GENERATE(false, true);
	CAPTURE(alreadyServing);
	Worlds worlds;
	Renderer renderer;
	PortalImageHost host(worlds.Universe, renderer);
	const auto opened = worlds.Universe.OpenPresentation(worlds.Source, PortalReplyChannel(0));
	REQUIRE(opened.Status == world::PresentationStatus::Ok);
	if (alreadyServing) REQUIRE(host.Serve(worlds.Destination).Generation != 0);
	size_t firstChecks = 0, replacementChecks = 0;
	REQUIRE(host.SetRetainedBodyAuthorization(
		worlds.Destination, [&](const auto &requester, std::string_view account) {
			++firstChecks;
			CHECK(requester == opened.Address);
			CHECK(account == "91");
			return false;
		}
	));
	const auto producer = host.Serve(worlds.Destination);
	REQUIRE(producer.Generation != 0);
	SendRetainedBodyRequest(host, worlds, producer, opened.Address, 1);
	REQUIRE(firstChecks > 0);
	const auto previousChecks = firstChecks;
	REQUIRE(host.SetRetainedBodyAuthorization(
		worlds.Destination, [&](const auto &requester, std::string_view account) {
			++replacementChecks;
			CHECK(requester == opened.Address);
			CHECK(account == "91");
			return false;
		}
	));
	SendRetainedBodyRequest(host, worlds, producer, opened.Address, 2);
	CHECK(firstChecks == previousChecks);
	REQUIRE(replacementChecks > 0);
	const auto previousReplacementChecks = replacementChecks;
	REQUIRE(host.SetRetainedBodyAuthorization(worlds.Destination, {}));
	SendRetainedBodyRequest(host, worlds, producer, opened.Address, 3);
	CHECK(firstChecks == previousChecks);
	CHECK(replacementChecks == previousReplacementChecks);
	CHECK_FALSE(host.SetRetainedBodyAuthorization(world::WorldId{}, {}));
}

TEST_CASE(
	"retained body host policy cannot survive world retirement or slot reuse", "[render][portal-host]"
) {
	Worlds worlds;
	Renderer renderer;
	PortalImageHost host(worlds.Universe, renderer);
	size_t checks = 0;
	REQUIRE(host.SetRetainedBodyAuthorization(worlds.Destination, [&](const auto &, std::string_view) {
		++checks;
		return false;
	}));
	SECTION("removing a served world discards policy") {
		REQUIRE(host.Serve(worlds.Destination).Generation != 0);
		host.RemoveWorld(worlds.Destination);
	}
	SECTION("clearing discards policy for a world not yet served") {
		host.Clear();
	}
	SECTION("recycled world index and name cannot inherit an unserved policy") {
		const auto retired = worlds.Destination;
		REQUIRE(worlds.Universe.Destroy(retired) == world::WorldStatus::Ok);
		worlds.Destination = worlds.Universe.Create({.Name = core::Name("far replica")});
		REQUIRE(worlds.Destination == retired);
	}
	SECTION("recycled served world retires its runtime on pump") {
		REQUIRE(host.Serve(worlds.Destination).Generation != 0);
		const auto retired = worlds.Destination;
		REQUIRE(worlds.Universe.Destroy(retired) == world::WorldStatus::Ok);
		worlds.Destination = worlds.Universe.Create({.Name = core::Name("far replica")});
		REQUIRE(worlds.Destination == retired);
		CHECK(host.Pump(0, 0, START).Requests == 0);
	}
	const auto requester = worlds.Universe.OpenPresentation(worlds.Source, PortalReplyChannel(0));
	REQUIRE(requester.Status == world::PresentationStatus::Ok);
	const auto producer = host.Serve(worlds.Destination);
	REQUIRE(producer.Generation != 0);
	SendRetainedBodyRequest(host, worlds, producer, requester.Address, 1);
	CHECK(checks == 0);
}

TEST_CASE(
	"retained body host policy admission is bounded and prunes retired stores", "[render][portal-host]"
) {
	Worlds worlds;
	Renderer renderer;
	PortalImageHost host(worlds.Universe, renderer);
	std::vector<world::WorldId> configured;
	const auto deny = [](const auto &, std::string_view) { return false; };
	for (size_t index = 0; index < MAX_IMPORTED_PORTAL_IMAGES; ++index) {
		const auto world = worlds.Universe.Create({.Name = core::Name("policy-" + std::to_string(index))});
		REQUIRE(world.IsValid());
		REQUIRE(host.SetRetainedBodyAuthorization(world, deny));
		configured.push_back(world);
	}
	CHECK_FALSE(host.SetRetainedBodyAuthorization(worlds.Destination, deny));
	CHECK(host.SetRetainedBodyAuthorization(configured.front(), deny));
	REQUIRE(worlds.Universe.Destroy(configured.back()) == world::WorldStatus::Ok);
	CHECK(host.SetRetainedBodyAuthorization(worlds.Destination, deny));
}

#include "../RenderFixture.hpp"
#include "PortalRendererTerminalTrace.hpp"
#include "PortalTerminalTrace.hpp"

#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Interpolation.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/Visibility.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/environment/Sunlight.hpp>

TEST_CASE(
	"portal host delivers distinct resident images and retires hidden viewports",
	"[render][gpu][portal-host][.]"
) {
	Worlds worlds;
	scene::RegisterSceneClasses();
	worlds.Universe.Enter(worlds.Destination, [](ecs::Store &store) { (void)scene::InstallServices(store); });
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	PortalImageHost host(worlds.Universe, fixture.Render);
	auto first = worlds.Demand();
	auto second = worlds.Demand(2);
	second.Request.Position[0] = 1;
	const auto route = worlds.Route();
	REQUIRE(host.Submit(worlds.Source, 0, std::span(&first, 1), std::span(&route, 1), START) == 1);
	REQUIRE(host.Submit(worlds.Source, 2, std::span(&second, 1), std::span(&route, 1), START) == 1);
	const auto pumped = host.Pump(0, 0, START);
	REQUIRE(pumped.Rendered == 2);
	REQUIRE(pumped.Sent == 2);
	const auto firstImage = host.Image(0, core::Name("Door"));
	const auto secondImage = host.Image(2, core::Name("Door"));
	REQUIRE(firstImage != 0);
	REQUIRE(secondImage != 0);
	CHECK(firstImage != secondImage);
	const auto captured = host.Capture(0, core::Name("Door"));
	const auto otherCapture = host.Capture(2, core::Name("Door"));
	REQUIRE(captured);
	REQUIRE(otherCapture);
	CHECK(captured->Image == firstImage);
	CHECK(otherCapture->Image == secondImage);
	CHECK(captured->Camera.Position == first.Request.Position);
	CHECK(otherCapture->Camera.Position == second.Request.Position);
	CHECK(captured->Binding.ViewSlot == 0);
	CHECK(otherCapture->Binding.ViewSlot == 2);
	CHECK_FALSE(host.Capture(1, core::Name("Door")));
	CHECK_FALSE(host.Capture(0, core::Name("Absent")));
	CHECK(host.CurrentImage(0, core::Name("Door")) == firstImage);
	first.Request.Key.CameraRevision++;
	first.Request.Position[0] = .25f;
	REQUIRE(host.Submit(worlds.Source, 0, std::span(&first, 1), std::span(&route, 1), START) == 1);
	CHECK(host.Image(0, core::Name("Door")) == firstImage);
	CHECK(host.CurrentImage(0, core::Name("Door")) == 0);
	const auto pendingCapture = host.Capture(0, core::Name("Door"));
	REQUIRE(pendingCapture);
	CHECK(pendingCapture->Image == captured->Image);
	CHECK(pendingCapture->Camera.Position == captured->Camera.Position);
	CHECK(pendingCapture->Binding.Expected == captured->Binding.Expected);
	REQUIRE(host.Pump(0, 0, START).Sent == 1);
	CHECK(host.CurrentImage(0, core::Name("Door")) != 0);
	const auto acceptedCapture = host.Capture(0, core::Name("Door"));
	REQUIRE(acceptedCapture);
	CHECK(acceptedCapture->Image == host.CurrentImage(0, core::Name("Door")));
	CHECK(acceptedCapture->Camera.Position == first.Request.Position);
	CHECK(acceptedCapture->Binding.Expected.CameraRevision == first.Request.Key.CameraRevision);
	CHECK(acceptedCapture->Binding.Expected.PortalKey == first.Request.Key.PortalKey);
	CHECK(acceptedCapture->Binding.Expected.RequestId != 0);
	CHECK(acceptedCapture->Binding.Expected.RequestId != captured->Binding.Expected.RequestId);
	CHECK(captured->Camera.Position[0] == 0);
	CHECK(render::PortalImageUsage(fixture.Render).Images == 2);
	CHECK(render::PortalImageUsage(fixture.Render).UploadedBytes == 0);
	host.RemoveViewport(0);
	CHECK(render::PortalImageUsage(fixture.Render).Images == 1);
	CHECK_FALSE(host.Capture(0, core::Name("Door")));
	REQUIRE(host.Capture(2, core::Name("Door")));
	CHECK(host.Image(2, core::Name("Door")) == secondImage);
	const auto expired = START + HOST_SOURCE_TIMEOUT;
	(void)host.Pump(0, 0, expired);
	CHECK(host.CurrentImage(2, core::Name("Door")) == 0);
	CHECK(host.Image(2, core::Name("Door")) == 0);
	CHECK_FALSE(host.Capture(2, core::Name("Door")));
	(void)host.Submit(worlds.Source, 2, {}, {}, expired);
	CHECK(render::PortalImageUsage(fixture.Render).Images == 0);
	View eye;
	SceneTarget target{65, 65};
	eye.Target = &target;
	REQUIRE(host.SubmitEye(worlds.Source, route, eye, {.Width = 65, .Height = 65}, expired) == 1);
	REQUIRE(host.Pump(0, 0, expired).Sent == 1);
	eye.EyeImage = host.Image(eye.Slot, eye.EyeImageKey);
	REQUIRE(eye.EyeImage != 0);
	CHECK(host.SubmitEye(worlds.Source, {}, eye, {.Width = 65, .Height = 65}, expired) == 0);
	CHECK(eye.World == worlds.Source.Index);
	CHECK(eye.WorldName == worlds.Universe.NameOf(worlds.Source));
	CHECK(eye.Pipeline.IsValid());
	CHECK(eye.EyeImageKey.IsValid());
	CHECK(eye.EyeImage == 0);
	CHECK(host.Image(eye.Slot, eye.EyeImageKey) == 0);
	CHECK(render::PortalImageUsage(fixture.Render).Images == 0);
	OverlayImage overlay;
	(void)fixture.Render.Render(std::span(&eye, 1), overlay, nullptr, false);
	const auto missing = render::test::CaptureResource(
		fixture.Render, core::Name("composed-image"), eye.Slot, 65, 65, render::test::ImageFormat::Rgba8Unorm
	);
	bool black = true;
	for (uint32_t y = 0; y < missing.Height; ++y)
		for (uint32_t x = 0; x < missing.Width; ++x) {
			const auto *pixel = missing.Bytes.data() + y * missing.RowStrideBytes + x * 4;
			black = black && pixel[0] == std::byte{0} && pixel[1] == std::byte{0} && pixel[2] == std::byte{0};
		}
	CHECK(black);
	host.Clear();
}

TEST_CASE(
	"resident portal images stay bounded through world replacement", "[slow][render][gpu][portal-host][.]"
) {
	const bool reuseName = GENERATE(false, true);
	const bool retireSourceFirst = GENERATE(false, true);
	CAPTURE(reuseName, retireSourceFirst);
	Worlds worlds;
	scene::RegisterSceneClasses();
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	PortalImageHost host(worlds.Universe, fixture.Render);
	SceneTarget target{8, 8};
	View eye;
	eye.Target = &target;
	uint64_t previousImage = 0;
	std::optional<GpuMemoryStatistics> warmMemory;
	for (size_t generation = 0; generation < 2 * MAX_IMPORTED_PORTAL_IMAGES; ++generation) {
		CAPTURE(generation);
		worlds.Universe.Enter(worlds.Destination, [&](ecs::Store &store) {
			const auto workspace = scene::InstallServices(store);
			scene::PartDesc part;
			part.Frame.Position = {0, 0, -4};
			part.Size = {8, 8, .1f};
			const auto wall = scene::MakePart(store, part);
			REQUIRE(store.SetParent(wall, workspace));
			auto visual = *store.Get<scene::Visual>(wall);
			visual.Tint = generation % 2 ? core::Color3{0, 0, 1} : core::Color3{1, 0, 0};
			store.Set(wall, visual);
			store.SetResource(scene::Sun{{0, 0, 1}, {.5f, .5f, .5f}});
		});
		const auto now = START + std::chrono::milliseconds(generation);
		const auto submit = [&] {
			return host.SubmitEye(
				worlds.Source,
				worlds.Route(),
				eye,
				{.Width = 8, .Height = 8, .RecursionDepth = 0, .PixelBudget = 64},
				now
			);
		};
		if (retireSourceFirst) {
			REQUIRE(submit() == 1);
			host.RemoveWorld(worlds.Source);
			REQUIRE(worlds.Universe.Destroy(worlds.Source) == world::WorldStatus::Ok);
			worlds.Source = worlds.Universe.Create({.Name = core::Name("near")});
			CHECK(host.Image(eye.Slot, eye.EyeImageKey) == 0);
		}
		REQUIRE(submit() == 1);
		const auto pumped = host.Pump(0, 0, now);
		REQUIRE(pumped.Rendered == 1);
		REQUIRE(pumped.Sent == 1);
		eye.EyeImage = host.Image(eye.Slot, eye.EyeImageKey);
		REQUIRE(eye.EyeImage != 0);
		CHECK(eye.EyeImage != previousImage);
		previousImage = eye.EyeImage;
		OverlayImage overlay;
		(void)fixture.Render.Render(std::span(&eye, 1), overlay, nullptr, false);
		const auto image = render::test::CaptureResource(
			fixture.Render,
			core::Name("composed-image"),
			eye.Slot,
			8,
			8,
			render::test::ImageFormat::Rgba8Unorm
		);
		const auto format = fixture.Render.Backend().ColourFormat;
		const bool bgra = format == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM ||
						  format == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB;
		const size_t centre = 4 * image.RowStrideBytes + 4 * 4;
		const auto red = std::to_integer<uint8_t>(image.Bytes[centre + (bgra ? 2 : 0)]);
		const auto blue = std::to_integer<uint8_t>(image.Bytes[centre + (bgra ? 0 : 2)]);
		CHECK((generation % 2 ? blue > red : red > blue));
		CHECK(render::PortalImageUsage(fixture.Render).Images == 1);
		CHECK(render::PortalImageUsage(fixture.Render).UploadedBytes == 0);
		host.RemoveWorld(retireSourceFirst ? worlds.Source : worlds.Destination);
		CHECK(host.Image(eye.Slot, eye.EyeImageKey) == 0);
		CHECK(render::PortalImageUsage(fixture.Render).Images == 0);
		CHECK(render::PortalImageUsage(fixture.Render).TextureBytes == 0);
		CHECK_FALSE(render::DropPortalImage(fixture.Render, previousImage));
		if (retireSourceFirst) {
			host.RemoveWorld(worlds.Destination);
			REQUIRE(worlds.Universe.Destroy(worlds.Source) == world::WorldStatus::Ok);
			worlds.Source = worlds.Universe.Create({.Name = core::Name("near")});
		}
		const auto memory = fixture.Render.MemoryStatistics();
		if (generation == 4) warmMemory = memory;
		if (warmMemory) {
			CAPTURE(memory.LiveBytes, warmMemory->LiveBytes);
			CHECK(memory.LiveBytes <= warmMemory->LiveBytes + 3 * 8 * 8 * 8);
		}
		REQUIRE(worlds.Universe.Destroy(worlds.Destination) == world::WorldStatus::Ok);
		worlds.Destination = worlds.Universe.Create(
			{.Name = core::Name(reuseName ? "far replica" : "far replica." + std::to_string(generation + 1))}
		);
	}
	host.Clear();
}

TEST_CASE(
	"portal host presents a speculative replica before its resident image capture",
	"[render][gpu][portal-host][.]"
) {
	Worlds worlds;
	scene::RegisterSceneClasses();
	size_t sourcePresentations = 0, destinationPresentations = 0;
	ecs::Entity sourceCamera, destinationCamera;
	worlds.Universe.Enter(worlds.Source, [&](ecs::Store &store, ecs::Scheduler &systems) {
		sourceCamera = store.CreateInstance(scene::CameraClass(), "SourceEye");
		store.SetResource(scene::ActiveCamera{sourceCamera});
		systems.Add("count-near-presentation", ecs::Phase::PreRender, [&](ecs::Store &world) {
			++sourcePresentations;
			world.GetMutable<scene::Transform>(sourceCamera)->Frame.Position.Y = 8 - 4 * world.Time().Alpha;
		});
	});
	worlds.Universe.Enter(worlds.Destination, [&](ecs::Store &store, ecs::Scheduler &systems) {
		const auto workspace = scene::InstallServices(store);
		scene::PartDesc wall;
		wall.Frame.Position = {0, 0, -4};
		wall.Size = {8, 8, .1f};
		const auto part = scene::MakePart(store, wall);
		REQUIRE(store.SetParent(part, workspace));
		store.GetMutable<scene::Visual>(part)->Tint = {1, 0, 0};
		store.SetResource(scene::Sun{{0, 0, 1}, {.5f, .5f, .5f}});
		store.SetResource(DrawList{});
		destinationCamera = store.CreateInstance(scene::CameraClass(), "DestinationEye");
		store.SetResource(scene::ActiveCamera{destinationCamera});
		store.SetAdoptOnly(true);
		systems.Add("collect-speculative-rows", ecs::Phase::PreRender, [&](ecs::Store &world) {
			++destinationPresentations;
			world.GetMutable<scene::Transform>(destinationCamera)->Frame.Position.Y =
				8 - 4 * world.Time().Alpha;
			(void)scene::SyncRendered(world);
			CollectInstances(world);
		});
	});
	worlds.Universe.Enter(worlds.Destination, [](ecs::Store &store) {
		const auto *draw = store.Resource<DrawList>();
		CHECK((draw == nullptr || draw->Instances.empty()));
	});
	REQUIRE(worlds.Universe.Present(worlds.Source, .0625f, .25f) == world::WorldStatus::Ok);
	REQUIRE(sourcePresentations == 1);

	render::test::FixtureDevice fixture;
	fixture.Initialise();
	PortalImageHost host(worlds.Universe, fixture.Render);
	REQUIRE(host.Serve(worlds.Source).Generation != 0);
	SceneTarget target{65, 65};
	View eye;
	eye.Target = &target;
	REQUIRE(
		host.SubmitEye(
			worlds.Source,
			worlds.Route(),
			eye,
			{.Width = 65, .Height = 65, .RecursionDepth = 0, .PixelBudget = 65 * 65},
			START
		) == 1
	);
	// The speculative destination still needs its first real PreRender. The
	// already collected source must keep its falling eye and interpolation clock.
	REQUIRE(host.Pump(0, 1, START, worlds.Source).Rendered == 1);
	CHECK(sourcePresentations == 1);
	CHECK(destinationPresentations == 1);
	worlds.Universe.Enter(worlds.Source, [&](ecs::Store &store) {
		CHECK(store.Time().Alpha == .25f);
		CHECK(store.Time().FrameDelta == .0625f);
		CHECK(store.Get<scene::Transform>(sourceCamera)->Frame.Position.Y == 7);
	});
	worlds.Universe.Enter(worlds.Destination, [&](ecs::Store &store) {
		CHECK(store.Time().Alpha == 1);
		CHECK(store.Time().FrameDelta == 0);
		CHECK(store.Get<scene::Transform>(destinationCamera)->Frame.Position.Y == 4);
	});
	worlds.Universe.Enter(worlds.Destination, [](ecs::Store &store) {
		const auto *draw = store.Resource<DrawList>();
		REQUIRE(draw != nullptr);
		CHECK_FALSE(draw->Instances.empty());
	});
	eye.EyeImage = host.Image(eye.Slot, eye.EyeImageKey);
	REQUIRE(eye.EyeImage != 0);
	OverlayImage overlay;
	(void)fixture.Render.Render(std::span(&eye, 1), overlay, nullptr, false);
	const auto image = render::test::CaptureResource(
		fixture.Render, core::Name("composed-image"), eye.Slot, 65, 65, render::test::ImageFormat::Rgba8Unorm
	);
	const auto format = fixture.Render.Backend().ColourFormat;
	const bool bgra =
		format == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM || format == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB;
	const size_t centre = 32 * image.RowStrideBytes + 32 * 4;
	const auto red = std::to_integer<uint8_t>(image.Bytes[centre + (bgra ? 2 : 0)]);
	const auto blue = std::to_integer<uint8_t>(image.Bytes[centre + (bgra ? 0 : 2)]);
	CHECK(red > blue);
	REQUIRE(worlds.Universe.Present(worlds.Destination, .125f, .375f) == world::WorldStatus::Ok);
	REQUIRE(destinationPresentations == 2);
	eye.CameraFrame.Position.X = .1f;
	const auto next = START + std::chrono::milliseconds(1);
	REQUIRE(
		host.SubmitEye(
			worlds.Source,
			worlds.Route(),
			eye,
			{.Width = 65, .Height = 65, .RecursionDepth = 0, .PixelBudget = 65 * 65},
			next
		) == 1
	);
	REQUIRE(host.Pump(0, 1, next, worlds.Source, worlds.Destination).Rendered == 1);
	CHECK(sourcePresentations == 1);
	CHECK(destinationPresentations == 2);
	worlds.Universe.Enter(worlds.Source, [&](ecs::Store &store) {
		CHECK(store.Time().Alpha == .25f);
		CHECK(store.Time().FrameDelta == .0625f);
		CHECK(store.Get<scene::Transform>(sourceCamera)->Frame.Position.Y == 7);
	});
	worlds.Universe.Enter(worlds.Destination, [&](ecs::Store &store) {
		CHECK(store.Time().Alpha == .375f);
		CHECK(store.Time().FrameDelta == .125f);
		CHECK(store.Get<scene::Transform>(destinationCamera)->Frame.Position.Y == 6.5f);
	});
}

#include <engine/core/Paths.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/parallel/Process.hpp>
#include <engine/parallel/ProcessChannel.hpp>
#include <engine/render/portal/PortalImageQueue.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/world/HostLink.hpp>

namespace {
	void InstallProcessPlane(Renderer &renderer, core::Name owner) {
		assets::MeshData mesh;
		mesh.Vertices = {
			{{-.5f, -.5f, 0}, {0, 0, 1}, {0, 1}},
			{{.5f, -.5f, 0}, {0, 0, 1}, {1, 1}},
			{{.5f, .5f, 0}, {0, 0, 1}, {1, 0}},
			{{-.5f, .5f, 0}, {0, 0, 1}, {0, 0}}
		};
		mesh.Indices = {0, 1, 2, 0, 2, 3, 2, 1, 0, 3, 2, 0};
		mesh.ComputeBounds();
		REQUIRE(renderer.AddMesh(core::Name("process-plane"), mesh));
		REQUIRE(renderer.AddMesh(core::Name("process-plane"), mesh, owner));
		assets::TextureData white;
		white.Width = white.Height = 1;
		white.Format = assets::TextureFormat::RGBA8;
		white.Pixels.assign(4, std::byte{255});
		REQUIRE(renderer.AddTexture(core::Name("process-white"), white));
		REQUIRE(renderer.AddTexture(core::Name("process-white"), white, owner));
	}
}

TEST_CASE("portal image producer process child", "[.portal-image-child]") {
	using namespace engine;
	auto channel = parallel::AdoptInheritedChannel();
	REQUIRE(channel != nullptr);
	world::HostLink link(std::move(channel));
	world::Universe universe;
	const auto destination = universe.Create({.Name = core::Name("far")});
	universe.CreateRemote({.Name = core::Name("near")}, core::Name("parent"));
	REQUIRE(universe.ConfigurePresentation(456));
	scene::RegisterSceneClasses();
	ecs::Entity movingWall;
	universe.Enter(destination, [&](ecs::Store &store) {
		const auto workspace = scene::InstallServices(store);
		for (size_t index = 0; index < 2; ++index) {
			scene::PartDesc part;
			part.Frame.Position = {0, 0, index == 0 ? -4.0f : -5.0f};
			part.Size = {16, 16, .01f};
			part.Mesh = core::Name("process-plane");
			const auto wall = scene::MakePart(store, part);
			REQUIRE(store.SetParent(wall, workspace));
			auto visual = *store.Get<scene::Visual>(wall);
			visual.Tint = index == 0 ? core::Color3{1, 0, 0} : core::Color3{0, 1, 0};
			store.Set(wall, visual);
			auto appearance = *store.Get<scene::SurfaceAppearance>(wall);
			appearance.ColourMap = core::Name("process-white");
			store.Set(wall, appearance);
			if (index == 0) movingWall = wall;
		}
		store.SetResource(scene::Sun{{0, 0, 1}, {.5f, .5f, .5f}});
	});
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	InstallProcessPlane(fixture.Render, universe.NameOf(destination));
	PortalImageHost host(universe, fixture.Render);
	const auto endpoint = host.Serve(destination);
	REQUIRE(endpoint.World == "far");
	CHECK(host.Serve(destination) == endpoint);
	world::HostFrame ready;
	ready.Signal = world::HostSignal::Ready;
	REQUIRE(link.Send(ready));
	size_t captures = 0, renewals = 0, requests = 0;
	bool withdrawing = false;
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
	while (std::chrono::steady_clock::now() < deadline) {
		std::vector<world::HostFrame> frames;
		link.Receive(frames);
		for (const auto &frame : frames) {
			if (frame.Signal == world::HostSignal::Stop) {
				if (!withdrawing) {
					host.Clear();
					REQUIRE(link.PublishPresentationDirectory(universe.LocalPresentationDirectory()));
					withdrawing = true;
					continue;
				}
				CHECK(captures == 2);
				CHECK(renewals == 1);
				return;
			}
			if (frame.Signal == world::HostSignal::PresentationDirectory) {
				REQUIRE(
					universe.ApplyPresentationDirectory(core::Name("parent"), frame.Directory) ==
					world::PresentationStatus::Ok
				);
				continue;
			}
			REQUIRE(frame.Signal == world::HostSignal::Presentation);
			if (++requests == 3) {
				universe.Enter(destination, [&](ecs::Store &store) {
					auto transform = *store.Get<scene::Transform>(movingWall);
					transform.Frame.Position.X = 100;
					store.Set(movingWall, transform);
				});
			}
			REQUIRE(
				universe.IngestPresentation(core::Name("parent"), frame.Presentation) ==
				world::PresentationStatus::Ok
			);
		}
		if (withdrawing) {
			SDL_Delay(1);
			continue;
		}
		const auto progress = host.Pump(0, 1, std::chrono::steady_clock::now());
		captures += progress.Rendered;
		renewals += progress.Reused;
		REQUIRE(link.PublishPresentationDirectory(universe.LocalPresentationDirectory()));
		for (const auto &outgoing : universe.TakePresentationOutbound()) {
			REQUIRE(link.SendPresentation(outgoing.Message));
		}
		SDL_Delay(1);
	}
	FAIL("portal image process did not receive stop before its deadline");
}

TEST_CASE(
	"portal host receives captured pixels and renewal from a real process", "[render][gpu][portal-host][.]"
) {
	using namespace engine;
	const bool wholeEye = GENERATE(false, true);
	world::Universe universe;
	const auto source = universe.Create({.Name = core::Name("near")});
	const auto destination = universe.CreateRemote({.Name = core::Name("far")}, core::Name("child"));
	REQUIRE(universe.ConfigurePresentation(123));
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	InstallProcessPlane(fixture.Render, universe.NameOf(source));
	PortalImageHost host(universe, fixture.Render);
	CHECK(host.Serve(destination).World.empty());
	CHECK(host.Serve({}).World.empty());
	auto pair = parallel::MakeProcessChannel();
	REQUIRE(pair.Valid());
	parallel::Process child;
	REQUIRE(child.Start(
		core::Paths::Base() / core::Paths::Program("test_render"),
		{"portal image producer process child"},
		std::move(pair.Remote)
	));
	world::HostLink link(std::move(pair.Local));
	const auto readyDeadline = std::chrono::steady_clock::now() + HOST_PROCESS_STARTUP_TIMEOUT;
	bool ready = false;
	while ((!ready || universe.LookupPresentation(destination, PORTAL_REQUEST_CHANNEL).World.empty()) &&
		   std::chrono::steady_clock::now() < readyDeadline) {
		const auto status = child.Poll();
		if (!status.Alive())
			FAIL(
				"portal producer exited during startup: reason="
				<< parallel::Describe(status.Reason) << " code=" << status.Code << " signal=" << status.Signal
			);
		std::vector<world::HostFrame> frames;
		link.Receive(frames);
		for (const auto &frame : frames) {
			if (frame.Signal == world::HostSignal::Ready)
				ready = true;
			else {
				REQUIRE(frame.Signal == world::HostSignal::PresentationDirectory);
				REQUIRE(
					universe.ApplyPresentationDirectory(core::Name("child"), frame.Directory) ==
					world::PresentationStatus::Ok
				);
			}
		}
		SDL_Delay(1);
	}
	REQUIRE(ready);
	REQUIRE_FALSE(universe.LookupPresentation(destination, PORTAL_REQUEST_CHANNEL).World.empty());
	PortalImageDemand demand;
	demand.DestinationWorld = core::Name("far");
	demand.Request.Key = {0, "Door", 1, 1};
	demand.Request.Width = demand.Request.Height = 32;
	demand.Request.PixelBudget = 1024;
	demand.Request.ClipPlane = {0, 0, -1, -1};
	demand.Binding.World = source.Index;
	demand.Binding.WorldName = core::Name("near");
	demand.Binding.Portal = core::Name("Door");
	const PortalImageDestination route{core::Name("far"), destination};
	auto document = graph::DefaultPbrDocument();
	document.Record(
		{.Kind = graph::EditKind::AddNode,
		 .Name = core::Name("process-check"),
		 .NodeKind = core::Name("capture"),
		 .Scope = graph::NodeScope::Frame}
	);
	document.Record(
		{.Kind = graph::EditKind::Reads, .Target = core::Name("tonemapped"), .Key = core::Name("source")}
	);
	graph::RenderGraph pipeline;
	core::Name offender;
	REQUIRE(graph::Build(document, pipeline, offender) == graph::PipelineDocumentStatus::Ok);
	REQUIRE(fixture.Render.SetPipeline(core::Name("process-source"), pipeline));
	scene::DrawInstance pane;
	pane.Source = 1;
	pane.Mesh = core::Name("process-plane");
	pane.Texture = core::Name("process-white");
	pane.HalfExtent = {1.5f, 1.2f, .01f};
	pane.Tint = {0, 0, 1};
	pane.Surface = 0;
	pane.CastShadow = false;
	PortalView portal;
	portal.ExternalImage = true;
	portal.ImagePortal = core::Name("Door");
	portal.Normal = {0, 0, 1};
	portal.First = {1.5f, 0, 0};
	portal.Second = {0, 1.2f, 0};
	SceneTarget target{65, 65};
	View view;
	view.World = source.Index;
	view.WorldName = core::Name("near");
	view.Pipeline = core::Name("process-source");
	view.Target = &target;
	view.Instances = std::span(&pane, 1);
	view.Portals = std::span(&portal, 1);
	view.CameraFrame.Position = {0, 0, 4};
	view.Camera.FieldOfViewRadians = 1.0471975512f;
	view.OverrideLighting = true;
	view.Lighting.Ambient = {0, 0, 2};
	view.Lighting.Direct = {};
	const auto imageKey = core::Name(wholeEye ? "viewport-eye" : "Door");
	const auto submit = [&] {
		if (wholeEye)
			return host.SubmitEye(
				source,
				route,
				view,
				{.Width = 32, .Height = 32, .RecursionDepth = 0, .PixelBudget = 1024},
				std::chrono::steady_clock::now()
			);
		return host.Submit(
			source, 0, std::span(&demand, 1), std::span(&route, 1), std::chrono::steady_clock::now()
		);
	};
	uint64_t originalImage = 0;
	for (size_t iteration = 0; iteration < 3; ++iteration) {
		REQUIRE(submit() == 1);
		REQUIRE(link.PublishPresentationDirectory(universe.LocalPresentationDirectory()));
		for (const auto &outgoing : universe.TakePresentationOutbound()) {
			REQUIRE(link.SendPresentation(outgoing.Message));
		}
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
		bool received = false;
		while (!received && std::chrono::steady_clock::now() < deadline) {
			std::vector<world::HostFrame> frames;
			link.Receive(frames);
			for (const auto &frame : frames) {
				REQUIRE(frame.Signal == world::HostSignal::Presentation);
				std::string error;
				if (iteration != 1) {
					PortalImageReply image;
					REQUIRE(DecodePortalImageReply(frame.Presentation.Payload, image, error));
					REQUIRE(image.Status == PortalImageStatus::Ok);
					CHECK(image.Pixels.size() == 32 * 32 * 8);
					CHECK(image.Depth.size() == 32 * 32 * 4);
				} else {
					PortalResidentReceipt renewal;
					REQUIRE(DecodePortalImageRenewal(frame.Presentation.Payload, renewal, error));
				}
				REQUIRE(
					universe.IngestPresentation(core::Name("child"), frame.Presentation) ==
					world::PresentationStatus::Ok
				);
				received = true;
			}
			host.Pump(0, 1, std::chrono::steady_clock::now());
			SDL_Delay(1);
		}
		REQUIRE(received);
		REQUIRE(host.Image(0, imageKey) != 0);
		if (iteration == 0)
			originalImage = host.Image(0, imageKey);
		else if (iteration == 1)
			CHECK(host.Image(0, imageKey) == originalImage);
		portal.ImportedImage = host.Image(0, imageKey);
		if (wholeEye) view.EyeImage = host.Image(0, imageKey);
		OverlayImage overlay;
		const auto rendered = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		if (!wholeEye) REQUIRE(rendered.SurfaceInstances > 0);
		const auto displayed = render::test::CapturePresentationResource(
			fixture.Render, core::Name(wholeEye ? "composed-image" : "tonemapped"), 0, 65, 65
		);
		CAPTURE(iteration);
		CAPTURE(wholeEye, view.Pipeline.Text(), view.EyeImage);
		const double radiance = .5;
		const double mapped = radiance * (2.51 * radiance + .03) / (radiance * (2.43 * radiance + .59) + .14);
		const double gamma = std::pow(mapped, 1 / 2.2);
		const int expected = render::test::PresentationColourCode(fixture.Render, gamma);
		const size_t red = 0, blue = 2;
		const auto samples = wholeEye ? std::array<size_t, 3>{0, 32, 64} : std::array<size_t, 3>{31, 32, 33};
		for (const size_t y : samples) {
			for (const size_t x : samples) {
				const auto pixel = y * displayed.RowStrideBytes + x * 4;
				CHECK(
					std::abs(
						int(std::to_integer<uint8_t>(displayed.Bytes[pixel + (iteration == 2 ? 1 : red)])) -
						expected
					) <= 2
				);
				CHECK(std::to_integer<uint8_t>(displayed.Bytes[pixel + (iteration == 2 ? red : 1)]) <= 2);
				CHECK(std::to_integer<uint8_t>(displayed.Bytes[pixel + blue]) <= 2);
			}
		}
		CHECK(render::PortalImageUsage(fixture.Render).Uploads == (iteration == 2 ? 4 : 2));
	}
	world::HostFrame stop;
	stop.Signal = world::HostSignal::Stop;
	REQUIRE(link.Send(stop));
	const auto stopDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
	bool withdrawn = false;
	auto ended = child.Poll();
	while (ended.Alive() && std::chrono::steady_clock::now() < stopDeadline) {
		std::vector<world::HostFrame> frames;
		link.Receive(frames);
		for (const auto &frame : frames) {
			REQUIRE(frame.Signal == world::HostSignal::PresentationDirectory);
			REQUIRE(frame.Directory.Endpoints.empty());
			REQUIRE(
				universe.ApplyPresentationDirectory(core::Name("child"), frame.Directory) ==
				world::PresentationStatus::Ok
			);
			CHECK(universe.LookupPresentation(destination, PORTAL_REQUEST_CHANNEL).World.empty());
			CHECK(submit() == 0);
			CHECK(host.Image(0, imageKey) == 0);
			withdrawn = true;
			REQUIRE(link.Send(stop));
		}
		SDL_Delay(1);
		ended = child.Poll();
	}
	REQUIRE_FALSE(ended.Alive());
	REQUIRE(withdrawn);
	CHECK(ended.Reason == parallel::ExitReason::Exited);
	CHECK(ended.Code == 0);
	host.Clear();
	CHECK(render::PortalImageUsage(fixture.Render).Images == 0);
}

TEST_CASE("standalone portal producer releases and reopens its endpoint", "[render][portal-host]") {
	Worlds worlds;
	Renderer renderer;
	PortalImageHost host(worlds.Universe, renderer);
	const auto first = host.Serve(worlds.Destination);
	REQUIRE(first.World == "far replica");
	CHECK(host.Serve(worlds.Destination) == first);
	CHECK(worlds.Universe.PresentationQueueUsage().Messages == 0);
	host.RemoveWorld(worlds.Destination);
	const auto second = host.Serve(worlds.Destination);
	REQUIRE(second.World == first.World);
	CHECK(second.Generation != first.Generation);
	host.Clear();
	const auto reopened =
		worlds.Universe.OpenPresentation(worlds.Destination, core::Name(PORTAL_REQUEST_CHANNEL));
	CHECK(reopened.Status == world::PresentationStatus::Ok);
}

TEST_CASE("portal host discovers registered remote endpoint generations", "[render][portal-host]") {
	world::Universe universe;
	const auto near = universe.Create({.Name = core::Name("near")});
	const auto far = universe.CreateRemote({.Name = core::Name("far")}, core::Name("far-host"));
	REQUIRE(universe.ConfigurePresentation(1));
	Renderer renderer;
	PortalImageHost host(universe, renderer);
	PortalImageDemand demand;
	demand.DestinationWorld = core::Name("far");
	demand.Request.Key = {0, "Door", 1, 1};
	demand.Request.Width = demand.Request.Height = 8;
	demand.Request.PixelBudget = 64;
	demand.Request.ClipPlane = {0, 0, -1, -1};
	demand.Binding.World = near.Index;
	demand.Binding.WorldName = core::Name("near");
	demand.Binding.Portal = core::Name("Door");
	const PortalImageDestination route{core::Name("far"), far};
	CHECK(host.Submit(near, 0, std::span(&demand, 1), std::span(&route, 1), START) == 0);
	world::PresentationAddress remote{"far", std::string(PORTAL_REQUEST_CHANNEL), 2, 1};
	for (size_t generation = 1; generation <= 2; ++generation) {
		remote.Generation = generation;
		REQUIRE(
			universe.RegisterRemotePresentation(core::Name("far-host"), remote) ==
			world::PresentationStatus::Ok
		);
		REQUIRE(host.Submit(near, 0, std::span(&demand, 1), std::span(&route, 1), START) == 1);
		const auto outgoing = universe.TakePresentationOutbound();
		REQUIRE(outgoing.size() == 1);
		CHECK(outgoing.front().Message.To == remote);
		REQUIRE(universe.ClosePresentation(remote) == world::PresentationStatus::Ok);
		CHECK(host.Submit(near, 0, std::span(&demand, 1), std::span(&route, 1), START) == 0);
	}
}

TEST_CASE("remote eyes exclude only their selected player body", "[render][gpu][portal-host][eye-body][.]") {
	const bool blended = GENERATE(false, true);
	Worlds worlds;
	scene::RegisterSceneClasses();
	worlds.Universe.Enter(worlds.Destination, [&](ecs::Store &store) {
		const auto workspace = scene::InstallServices(store);
		scene::PartDesc wall;
		wall.Frame.Position = {0, 0, -16};
		wall.Size = {40, 40, .1f};
		const auto backdrop = scene::MakePart(store, wall);
		REQUIRE(store.SetParent(backdrop, workspace));
		store.GetMutable<scene::Visual>(backdrop)->Tint = {.2f, 0, 0};
		for (const int id : {91, 92}) {
			const auto player = scene::AddPlayer(store, "viewer", false, id);
			scene::CharacterDesc character;
			character.Frame.Position = {id == 91 ? 0.f : 5.f, -2.5f, -10};
			character.TorsoColour = character.LegColour = character.SkinColour =
				id == 91 ? core::Color3{0, 0, 1} : core::Color3{0, 1, 0};
			const auto model = scene::MakeCharacter(store, character);
			REQUIRE(scene::SetPlayerCharacter(store, player, model));
			if (blended)
				store.EachDescendant(model, [&](ecs::Entity entity) {
					if (auto *visual = store.GetMutable<scene::Visual>(entity)) visual->Transparency = .5f;
				});
		}
		scene::PoseCharacters(store);
		scene::CapturePreviousTransforms(store);
		store.SetResource(scene::Sun{{0, 0, 1}, {.5f, .5f, .5f}});
	});
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	PortalImageHost host(worlds.Universe, fixture.Render);
	SceneTarget target{65, 65};
	View eye;
	eye.Target = &target;
	const auto format = fixture.Render.Backend().ColourFormat;
	const bool bgra =
		format == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM || format == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB;
	for (const int selected : {0, 91, 92, 91, 0}) {
		CAPTURE(blended, selected);
		eye.EyePlayer = selected == 0 ? std::nullopt : std::optional<int64_t>(selected);
		REQUIRE(
			host.SubmitEye(
				worlds.Source,
				worlds.Route(),
				eye,
				{.Width = 65, .Height = 65, .RecursionDepth = 0, .PixelBudget = 65 * 65},
				START
			) == 1
		);
		CHECK(host.CurrentImage(eye.Slot, eye.EyeImageKey) == 0);
		const auto pumped = host.Pump(0, 0, START);
		REQUIRE(pumped.Rendered == 1);
		REQUIRE(pumped.Sent == 1);
		eye.EyeImage = host.Image(eye.Slot, eye.EyeImageKey);
		REQUIRE(eye.EyeImage != 0);
		OverlayImage overlay;
		(void)fixture.Render.Render(std::span(&eye, 1), overlay, nullptr, false);
		const auto image = render::test::CaptureResource(
			fixture.Render,
			core::Name("composed-image"),
			eye.Slot,
			65,
			65,
			render::test::ImageFormat::Rgba8Unorm
		);
		const auto rgb = [&](uint32_t x) {
			const auto *pixel = image.Bytes.data() + 32 * image.RowStrideBytes + x * 4;
			return std::array{
				std::to_integer<int>(pixel[bgra ? 2 : 0]),
				std::to_integer<int>(pixel[1]),
				std::to_integer<int>(pixel[bgra ? 0 : 2])
			};
		};
		const auto centre = rgb(32), other = rgb(55);
		auto preview = image;
		if (bgra)
			for (uint32_t y = 0; y < preview.Height; ++y)
				for (uint32_t x = 0; x < preview.Width; ++x) {
					auto *pixel = preview.Bytes.data() + y * preview.RowStrideBytes + 4 * x;
					std::swap(pixel[0], pixel[2]);
				}
		render::test::WriteImagePreview(
			core::Paths::Base() / (std::string("eye-body-") + (blended ? "blended-" : "opaque-") +
								   std::to_string(selected) + ".ppm"),
			preview.View()
		);
		CAPTURE(centre, other);
		CHECK((selected == 91 ? centre[0] > centre[2] : centre[2] > centre[0]));
		CHECK((selected == 92 ? other[0] > other[1] : other[1] > other[0]));
		CHECK(render::PortalImageUsage(fixture.Render).Images == 1);
		CHECK(render::PortalImageUsage(fixture.Render).UploadedBytes == 0);
	}
}

TEST_CASE(
	"whole-eye hosts map crossing geometry from a distinct body world",
	"[render][gpu][portal-host][eye-geometry][.]"
) {
	Worlds worlds;
	scene::RegisterSceneClasses();
	const auto bodyWorld = worlds.Universe.Create({.Name = core::Name("body origin")});
	std::array<scene::DrawInstance, 1> body;
	core::CFrame destinationEye;
	core::Vector3 backdropPosition;
	worlds.Universe.Enter(bodyWorld, [&](ecs::Store &store) {
		const auto workspace = scene::InstallServices(store);
		scene::PartDesc pane;
		pane.Frame.Position = {20, 0, -6};
		pane.Size = {8, 8, .1f};
		const auto entrance = scene::MakePart(store, pane);
		REQUIRE(store.SetParent(entrance, workspace));
		pane.Frame.Position = {0, 0, -10};
		const auto exit = scene::MakePart(store, pane);
		REQUIRE(store.SetParent(exit, workspace));
		const auto portal = store.CreateInstance(ecs::Classes::Find(core::Name("Portal")), "Door");
		REQUIRE(store.SetParent(portal, entrance));
		auto link = *store.Get<scene::Portal>(portal);
		link.Destination = exit;
		link.DestinationWorld = core::Name("far");
		store.Set(portal, link);
		std::vector<scene::PortalSeam> seams;
		scene::GatherPortalSeams(store, seams);
		REQUIRE(seams.size() == 1);
		const auto player = scene::AddPlayer(store, "viewer", false, 91);
		const auto model = scene::LoadCharacter(store, player);
		const auto *rig = store.Get<scene::Character>(model);
		REQUIRE(rig != nullptr);
		body[0].Source = body[0].Rig = rig->Root.Id;
		body[0].Frame.Position = seams[0].Centre;
		body[0].HalfExtent = {1, 1, 1};
		body[0].Tint = {0, 0, 1};
		store.GetMutable<scene::Transform>(rig->Root)->Frame = body[0].Frame;
		const auto through = scene::SeamMapping(seams[0]);
		const auto centre = through.Point(body[0].Frame.Position);
		const auto farNormal = through.Rotate(seams[0].Normal) * -1.f;
		destinationEye = core::CFrame::LookAt(centre + farNormal * 10, centre);
		backdropPosition = centre - farNormal * 6;
	});
	worlds.Universe.Enter(worlds.Destination, [&](ecs::Store &store) {
		const auto workspace = scene::InstallServices(store);
		scene::PartDesc wall;
		wall.Frame.Position = backdropPosition;
		wall.Size = {40, 40, .1f};
		const auto backdrop = scene::MakePart(store, wall);
		REQUIRE(store.SetParent(backdrop, workspace));
		store.GetMutable<scene::Visual>(backdrop)->Tint = {.2f, 0, 0};
		scene::CapturePreviousTransforms(store);
		store.SetResource(scene::Sun{{0, 0, 1}, {.5f, .5f, .5f}});
	});
	worlds.Universe.Enter(bodyWorld, [&](ecs::Store &store) {
		std::vector<std::byte> bytes;
		std::string error;
		REQUIRE(CollectPortalEyeGeometry(store, core::Name("far"), body, {}, bytes, error));
		PortalGeometry geometry;
		REQUIRE(DecodePortalGeometry(bytes, geometry, error));
		REQUIRE(geometry.Rows.size() == 1);
		const auto &row = geometry.Rows[0];
		CHECK(row.Player == "91");
		CHECK(std::abs(row.Pose[0]) < .001f);
		CHECK(std::abs(row.Pose[1]) < .001f);
		CHECK(std::abs(row.Pose[2] + 10) < .1f);
	});

	render::test::FixtureDevice fixture;
	fixture.Initialise();
	PortalImageHost host(worlds.Universe, fixture.Render);
	SceneTarget target{65, 65};
	View eye;
	eye.Target = &target;
	eye.CameraFrame = destinationEye;
	const PortalEyeGeometrySource geometry{bodyWorld, std::span(body), {}};
	const auto captureEye = [&] {
		OverlayImage overlay;
		fixture.Render.Render(std::span(&eye, 1), overlay, nullptr, false);
		return render::test::CaptureResource(
			fixture.Render, core::Name("composed-image"), 0, 65, 65, render::test::ImageFormat::Bgra8Unorm
		);
	};
	const auto centrePixel = [&] {
		const auto image = captureEye();
		const auto *pixel = image.Bytes.data() + 32 * image.RowStrideBytes + 32 * 4;
		return std::array{
			std::to_integer<int>(pixel[2]), std::to_integer<int>(pixel[1]), std::to_integer<int>(pixel[0])
		};
	};
	const PortalImageDemandSettings settings{
		.Width = 65, .Height = 65, .RecursionDepth = 0, .PixelBudget = 65 * 65
	};
	REQUIRE(host.SubmitEye(worlds.Source, worlds.Route(), eye, settings, START, geometry) == 1);
	REQUIRE(host.Pump(0, 1, START).Rendered == 1);
	eye.EyeImage = host.Image(eye.Slot, eye.EyeImageKey);
	const uint64_t firstImage = eye.EyeImage;
	REQUIRE(firstImage != 0);
	const auto firstFrame = captureEye();
	const auto *firstPixel = firstFrame.Bytes.data() + 32 * firstFrame.RowStrideBytes + 32 * 4;
	const std::array firstCentre{
		std::to_integer<int>(firstPixel[2]),
		std::to_integer<int>(firstPixel[1]),
		std::to_integer<int>(firstPixel[0])
	};
	CAPTURE(firstCentre);
	CHECK(firstCentre[2] > firstCentre[0]);

	// A route can be absent for one frame while its topology request is in flight.
	// The prior eye image remains drawable until a route explicitly retires it.
	const auto topologyWait = PortalImageDestination{worlds.Route().Authored, {}};
	const auto topologyWaitNow = START + std::chrono::milliseconds(1);
	CHECK(host.SubmitEye(worlds.Source, topologyWait, eye, settings, topologyWaitNow, geometry) == 0);
	CHECK(eye.EyeImage == firstImage);
	CHECK(host.Image(eye.Slot, eye.EyeImageKey) == firstImage);
	const auto retainedFrame = captureEye();
	const auto retained = render::test::CompareImages(firstFrame.View(), retainedFrame.View());
	CAPTURE(retained.MismatchedPixels, retained.MaximumAbsoluteError);
	CHECK(retained.Passed());

	// The blue foreign body hides the red backdrop at the initial pose. Moving
	// sideways reveals the backdrop at the same pixel, so this checks the capture
	// camera rather than merely that another image arrived.
	eye.CameraFrame.Position.X += 4;
	const auto movedNow = START + std::chrono::milliseconds(1);
	REQUIRE(host.SubmitEye(worlds.Source, worlds.Route(), eye, settings, movedNow, geometry) == 1);
	CHECK(eye.EyeImage == firstImage);
	CHECK(host.CurrentImage(eye.Slot, eye.EyeImageKey) == 0);
	const auto pendingCentre = centrePixel();
	CAPTURE(pendingCentre);
	CHECK(pendingCentre[2] > pendingCentre[0]);
	CHECK((pendingCentre[0] != 0 || pendingCentre[1] != 0 || pendingCentre[2] != 0));

	REQUIRE(host.Pump(0, 1, movedNow).Rendered == 1);
	eye.EyeImage = host.Image(eye.Slot, eye.EyeImageKey);
	REQUIRE(eye.EyeImage != 0);
	CHECK(eye.EyeImage != firstImage);
	const auto capture = host.Capture(eye.Slot, eye.EyeImageKey);
	REQUIRE(capture);
	CHECK(capture->Camera.Position[0] == eye.CameraFrame.Position.X);
	CHECK(capture->Camera.Position[1] == eye.CameraFrame.Position.Y);
	CHECK(capture->Camera.Position[2] == eye.CameraFrame.Position.Z);
	const auto movedCentre = centrePixel();
	CAPTURE(movedCentre);
	CHECK(movedCentre[0] > movedCentre[2]);

	eye.CameraFrame = destinationEye;
	uint64_t lastImage = 0;
	for (int phase = 0; phase < 6; ++phase) {
		CAPTURE(phase);
		const auto now = START + std::chrono::milliseconds(10 + phase);
		eye.EyePlayer = phase == 2 ? std::optional<int64_t>(91) : std::nullopt;
		if (phase == 4) body[0].Frame.Position.X += 1000;
		if (phase == 5) {
			body[0].Frame.Position.X -= 1000;
			body[0].SkinCount = 1;
		}
		const PortalEyeGeometrySource phaseGeometry{
			bodyWorld, phase == 0 ? std::span<const scene::DrawInstance>{} : std::span(body), {}
		};
		const auto issued = host.SubmitEye(
			worlds.Source,
			worlds.Route(),
			eye,
			{.Width = 65, .Height = 65, .RecursionDepth = 0, .PixelBudget = 65 * 65},
			now,
			phaseGeometry
		);
		if (phase == 5) {
			CHECK(issued == 0);
			CHECK(eye.EyeImage == lastImage);
			CHECK(host.Pump(0, 1, now).Rendered == 0);
			continue;
		}
		REQUIRE(issued == 1);
		const auto pumped = host.Pump(0, 1, now);
		REQUIRE(pumped.Rendered == 1);
		REQUIRE(pumped.Sent == 1);
		eye.EyeImage = host.Image(eye.Slot, eye.EyeImageKey);
		REQUIRE(eye.EyeImage != 0);
		lastImage = eye.EyeImage;
		OverlayImage overlay;
		fixture.Render.Render(std::span(&eye, 1), overlay, nullptr, false);
		const auto image = render::test::CaptureResource(
			fixture.Render, core::Name("composed-image"), 0, 65, 65, render::test::ImageFormat::Bgra8Unorm
		);
		const auto *pixel = image.Bytes.data() + 32 * image.RowStrideBytes + 32 * 4;
		const int blue = std::to_integer<int>(pixel[0]), red = std::to_integer<int>(pixel[2]);
		CAPTURE(red, blue);
		CHECK((phase == 1 || phase == 3 ? blue > red : red > blue));
		CHECK(render::PortalImageUsage(fixture.Render).Images == 1);
		CHECK(render::PortalImageUsage(fixture.Render).UploadedBytes == 0);
		render::test::WriteImagePreview(
			core::Paths::Base() / ("eye-crossing-" + std::to_string(phase) + ".ppm"), image.View()
		);
	}
}

TEST_CASE(
	"portal host submits prefetched layer groups through an unrelated view",
	"[render][gpu][portal-host][layer-host][.]"
) {
	const bool cancelDuringUpload = GENERATE(false, true);
	CAPTURE(cancelDuringUpload);
	Worlds worlds;
	scene::RegisterSceneClasses();
	worlds.Universe.Enter(worlds.Destination, [](ecs::Store &store) { (void)scene::InstallServices(store); });
	render::test::FixtureDevice fixture;
	fixture.Initialise();
#if ENGINE_ASSERTS_ENABLED
	test_support::PortalTerminalTrace terminals(fixture.Render);
	test_support::PortalRendererTerminalTrace rendererTerminals(fixture.Render);
#endif
	PortalImageHost host(worlds.Universe, fixture.Render);
	auto demand = worlds.Demand(2);
	demand.Request.OrderedLayers = true;
	demand.Request.Scope = PortalImageScope::OpaqueLighting;
	demand.Request.PixelBudget = 4 * 64;
	const auto route = worlds.Route();
	CHECK_FALSE(host.HasPendingUploads());
	REQUIRE(host.Submit(worlds.Source, 2, std::span(&demand, 1), std::span(&route, 1), START) == 1);
	for (unsigned attempt = 0; attempt < 1000 && !host.HasPendingUploads(); ++attempt)
		(void)host.Pump(0, 0, START);
	REQUIRE(host.HasPendingUploads());
	CHECK_FALSE(host.Capture(2, core::Name("Door")));
	if (cancelDuringUpload) {
		REQUIRE(render::PortalImageUsage(fixture.Render).Images > 0);
		host.RemoveViewport(2);
		CHECK_FALSE(host.HasPendingUploads());
		CHECK(host.Image(2, core::Name("Door")) == 0);
		CHECK_FALSE(host.Capture(2, core::Name("Door")));
		CHECK(render::PortalImageUsage(fixture.Render).Images == 0);
		host.RemoveViewport(2);
		host.Clear();
		host.Clear();
		CHECK_FALSE(host.HasPendingUploads());
		CHECK(render::PortalImageUsage(fixture.Render).Images == 0);
		return;
	}
	SceneTarget target{8, 8};
	View view;
	view.World = worlds.Destination.Index;
	view.WorldName = core::Name("far replica");
	view.Target = &target;
	OverlayImage overlay;
	REQUIRE(
		fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Ran(core::Name("surface-capture"))
	);
	CHECK(render::PortalImageUsage(fixture.Render).PendingCpuBytes == 0);
	(void)host.Pump(0, 0, START);
	CHECK_FALSE(host.HasPendingUploads());
	const auto capture = host.Capture(2, core::Name("Door"));
	REQUIRE(capture);
	CHECK(capture->TransparentImages[0] != 0);
	CHECK(capture->TransparentImages[1] != 0);
	CHECK(capture->Binding.ViewSlot == 2);
	view.World = worlds.Source.Index;
	view.WorldName = core::Name("near");
	view.Slot = 2;
	const auto composed = host.ComposeBodyImage(core::Name("Door"), view);
	REQUIRE(composed != 0);
	CHECK(host.Image(2, core::Name("Door")) == capture->Image);
	CHECK(render::PortalImageUsage(fixture.Render).Images == 4);
	const auto replaced = host.ComposeBodyImage(core::Name("Door"), view);
	REQUIRE(replaced != 0);
	CHECK_FALSE(render::DropPortalImage(fixture.Render, composed));
#if ENGINE_ASSERTS_ENABLED
	CHECK(terminals.Count(test_support::PortalTerminalKind::ReleaseImage, composed) == 1);
	CHECK_FALSE(terminals.Released(composed));
	CHECK(
		rendererTerminals.AppliedCount(
			test_support::PortalRendererTerminalKind::ReleasePortalImport, composed
		) == 1
	);
	CHECK(
		rendererTerminals.AppliedCount(
			test_support::PortalRendererTerminalKind::ReplacePortalImage, composed
		) == 1
	);
	CHECK(
		rendererTerminals.AppliedCount(test_support::PortalRendererTerminalKind::DropPortalImage, composed) ==
		0
	);
#endif
	CHECK(render::PortalImageUsage(fixture.Render).Images == 4);
	// Repeated demand refreshes the eye while the accepted body image stays owned.
	REQUIRE(host.Submit(worlds.Source, 2, std::span(&demand, 1), std::span(&route, 1), START) == 1);
	CHECK(host.Submit(worlds.Source, 2, std::span(&demand, 1), std::span(&route, 1), START) == 0);
	CHECK(host.Image(2, core::Name("Door")) == capture->Image);
	CHECK(render::PortalImageUsage(fixture.Render).Images == 4);
#if ENGINE_ASSERTS_ENABLED
	CHECK(terminals.Count(test_support::PortalTerminalKind::ReleaseImage, replaced) == 0);
	CHECK(
		rendererTerminals.AppliedCount(test_support::PortalRendererTerminalKind::DropPortalImage, replaced) ==
		0
	);
#endif
	view.WorldName = core::Name("wrong-body-owner");
	CHECK(host.ComposeBodyImage(core::Name("Door"), view) == replaced);
	CHECK(render::PortalImageUsage(fixture.Render).Images == 4);
	const int retirement = GENERATE(0, 1, 2, 3, 4, 5);
	CAPTURE(retirement);
	switch (retirement) {
	case 0:
		host.RemoveViewport(2);
		break;
	case 1:
		host.RemoveWorld(worlds.Source);
		break;
	case 2:
		host.RemoveWorld(worlds.Destination);
		break;
	case 3:
		(void)host.Submit(worlds.Source, 2, {}, {}, START);
		break;
	case 4:
		(void)host.Pump(0, 0, START + HOST_SOURCE_TIMEOUT);
		break;
	case 5:
		REQUIRE(worlds.Universe.ClosePresentation(capture->Producer) == world::PresentationStatus::Ok);
		(void)host.Pump(0, 0, START);
		break;
	}
	CHECK_FALSE(render::DropPortalImage(fixture.Render, replaced));
	CHECK_FALSE(host.Capture(2, core::Name("Door")));
	CHECK_FALSE(host.HasPendingUploads());
	CHECK(render::PortalImageUsage(fixture.Render).Images == 0);
#if ENGINE_ASSERTS_ENABLED
	CHECK(terminals.Count(test_support::PortalTerminalKind::ReleaseImage, replaced) == 1);
	CHECK(terminals.Released(replaced));
	CHECK(
		rendererTerminals.AppliedCount(
			test_support::PortalRendererTerminalKind::ReleasePortalImport, replaced
		) == 1
	);
	CHECK(
		rendererTerminals.AppliedCount(test_support::PortalRendererTerminalKind::DropPortalImage, replaced) ==
		1
	);
#endif
	host.RemoveViewport(2);
	host.Clear();
	host.Clear();
#if ENGINE_ASSERTS_ENABLED
	CHECK(terminals.Count(test_support::PortalTerminalKind::ReleaseImage, composed) == 1);
	CHECK(terminals.Count(test_support::PortalTerminalKind::ReleaseImage, replaced) == 1);
	CHECK(
		rendererTerminals.AppliedCount(
			test_support::PortalRendererTerminalKind::ReplacePortalImage, composed
		) == 1
	);
	CHECK(
		rendererTerminals.AppliedCount(test_support::PortalRendererTerminalKind::DropPortalImage, replaced) ==
		1
	);
#endif
}

namespace {
	struct LayeredOwnerFixture {
		Worlds WorldState;
		render::test::FixtureDevice Device;
		std::unique_ptr<PortalImageHost> Host;
		PortalImageDemand Demand;
		PortalImageDestination Route;
		SceneTarget Target{8, 8};
		OverlayImage Overlay;

		LayeredOwnerFixture() : Demand(WorldState.Demand(2)), Route(WorldState.Route()) {
			scene::RegisterSceneClasses();
			WorldState.Universe.Enter(WorldState.Destination, [](ecs::Store &store) {
				(void)scene::InstallServices(store);
			});
			Device.Initialise();
			Host = std::make_unique<PortalImageHost>(WorldState.Universe, Device.Render);
			Demand.Request.OrderedLayers = true;
			Demand.Request.Scope = PortalImageScope::OpaqueLighting;
			Demand.Request.PixelBudget = 4 * 64;
		}
		size_t Submit() {
			return Host->Submit(WorldState.Source, 2, std::span(&Demand, 1), std::span(&Route, 1), START);
		}
		PortalImageCapture Complete() {
			for (unsigned attempt = 0; attempt < 1000 && !Host->HasPendingUploads(); ++attempt)
				(void)Host->Pump(0, 0, START);
			REQUIRE(Host->HasPendingUploads());
			View upload;
			upload.World = WorldState.Destination.Index;
			upload.WorldName = core::Name("far replica");
			upload.Slot = 7;
			upload.Target = &Target;
			REQUIRE(Device.Render.Render(std::span(&upload, 1), Overlay, nullptr, false)
						.Ran(core::Name("surface-capture")));
			(void)Host->Pump(0, 0, START);
			REQUIRE_FALSE(Host->HasPendingUploads());
			const auto capture = Host->Capture(2, core::Name("Door"));
			REQUIRE(capture);
			return *capture;
		}
		uint64_t Compose() {
			View body;
			body.World = WorldState.Source.Index;
			body.WorldName = core::Name("near");
			body.Slot = 2;
			body.Target = &Target;
			return Host->ComposeBodyImage(core::Name("Door"), body);
		}
	};
}

TEST_CASE(
	"renaming an idle route preserves a different retained composition", "[render][gpu][portal-host][.]"
) {
	LayeredOwnerFixture fixture;
	fixture.Demand.Request.RecursionDepth = 1;
	const auto idle = fixture.WorldState.Universe.Create({.Name = core::Name("idle route")});
	REQUIRE(fixture.Submit() == 1);
	(void)fixture.Host->Pump(0, 0, START);
	(void)fixture.Complete();
	auto idleDemand = fixture.Demand;
	idleDemand.DestinationWorld = core::Name("idle route");
	idleDemand.Request.Key.PortalKey = "Other";
	idleDemand.Binding.Portal = core::Name("Other");
	const std::array demands{fixture.Demand, idleDemand};
	const std::array routes{fixture.Route, PortalImageDestination{core::Name("idle route"), idle}};
	REQUIRE(fixture.Host->Submit(fixture.WorldState.Source, 2, demands, routes, START) >= 1);
	const auto idleEndpoint = fixture.WorldState.Universe.LookupPresentation(idle, PORTAL_REQUEST_CHANNEL);
	const auto requests = fixture.WorldState.Universe.TakePresentation(idleEndpoint);
	REQUIRE(requests.size() == 1);
	PortalImageRequest request;
	std::string error;
	REQUIRE(DecodePortalImageRequest(requests.front().Payload, request, error));
	PortalImageReply failure;
	failure.Key = request.Key;
	failure.Scope = request.Scope;
	failure.Status = PortalImageStatus::Unavailable;
	failure.Diagnostic = "idle destination";
	std::vector<std::byte> wire;
	REQUIRE(EncodePortalImageReply(failure, wire, error));
	REQUIRE(
		fixture.WorldState.Universe.SendPresentation(
			idle, idleEndpoint, requests.front().From, requests.front().Correlation, wire
		) == world::PresentationStatus::Ok
	);
	(void)fixture.Host->Pump(0, 0, START);
	(void)fixture.Host->Pump(0, 0, START);
	const auto capture = fixture.Complete();
	const auto composed = fixture.Compose();
	REQUIRE(composed != 0);
	uint64_t ticket = 0;
	REQUIRE(
		fixture.Host->QueueBodyPreparation(core::Name("Door"), 2, START, ticket) ==
		PortalTreeCompositionStatus::Pending
	);
	INFO(
		"pending=" << fixture.Host->InboxUsage().PendingCount
				   << " queue=" << fixture.WorldState.Universe.PresentationQueueUsage().Messages
	);
	std::vector<world::PresentationAddress> receipts;
	CHECK_FALSE(fixture.Host->RenameReceipts(fixture.WorldState.Source, receipts));
	receipts.clear();
	CHECK_FALSE(fixture.Host->RenameReceipts(fixture.WorldState.Destination, receipts));
	receipts.clear();
	REQUIRE(fixture.Host->RenameReceipts(idle, receipts));
	REQUIRE(
		fixture.WorldState.Universe.Rename(idle, core::Name("renamed idle"), receipts) ==
		world::WorldStatus::Ok
	);
	fixture.Host->RemoveWorld(idle, core::Name("idle route"));
	CHECK(fixture.Host->Image(2, core::Name("Door")) == capture.Image);
	CHECK(
		fixture.Host->PollBodyPreparationTicket(ticket, START).Status == PortalTreeCompositionStatus::Complete
	);
	View body;
	body.World = fixture.WorldState.Source.Index;
	body.WorldName = core::Name("near");
	body.Slot = 2;
	body.Target = &fixture.Target;
	uint64_t preparation = 0;
	REQUIRE(
		fixture.Host->BeginQueuedBodyPreparation(ticket, body, START, preparation) ==
		PortalTreeCompositionStatus::Pending
	);
	CHECK(preparation != 0);
	fixture.Host->CancelBodyPreparation(preparation);
	View invalidBody;
	invalidBody.Slot = 2;
	CHECK(fixture.Host->ComposeBodyImage(core::Name("Door"), invalidBody) == composed);
}

TEST_CASE(
	"renaming an unrelated world preserves a retained portal composition", "[render][gpu][portal-host][.]"
) {
	LayeredOwnerFixture fixture;
	fixture.Demand.Request.RecursionDepth = 1;
	const auto unrelated = fixture.WorldState.Universe.Create({.Name = core::Name("unrelated")});
	const auto producerUnrelated =
		fixture.WorldState.Universe.Create({.Name = core::Name("producer-unrelated")});
	const auto foreign = fixture.WorldState.Universe.Create({.Name = core::Name("foreign")});
	const std::array foreignOwners{WorldContentOwner{core::Name("foreign"), core::Name("foreign-owner")}};
	fixture.Host->SetContentOwner(fixture.WorldState.Destination, core::Name("far replica"), foreignOwners);
	REQUIRE(fixture.Submit() == 1);
	const auto progress = fixture.Host->Pump(0, 0, START);
	INFO(
		"requests=" << progress.Requests << " rendered=" << progress.Rendered << " sent=" << progress.Sent
					<< " refused=" << progress.Refused
	);
	REQUIRE(progress.Rendered == 1);
	std::vector<world::PresentationAddress> producerReceipts;
	CHECK_FALSE(fixture.Host->RenameReceipts(fixture.WorldState.Source, producerReceipts));
	producerReceipts.clear();
	CHECK_FALSE(fixture.Host->RenameReceipts(fixture.WorldState.Destination, producerReceipts));
	producerReceipts.clear();
	CHECK_FALSE(fixture.Host->RenameReceipts(foreign, producerReceipts));
	producerReceipts.clear();
	// A recursive request in flight has undiscovered descendants, so it holds every rename.
	CHECK_FALSE(fixture.Host->RenameReceipts(producerUnrelated, producerReceipts));
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
	while (!fixture.Host->HasPendingUploads() && std::chrono::steady_clock::now() < deadline) {
		(void)fixture.Host->Pump(0, 0, START);
	}
	const auto capture = fixture.Complete();
	const uint64_t composed = fixture.Compose();
	REQUIRE(composed != 0);
	uint64_t ticket = 0;
	REQUIRE(
		fixture.Host->QueueBodyPreparation(core::Name("Door"), 2, START, ticket) ==
		PortalTreeCompositionStatus::Pending
	);
	std::vector<world::PresentationAddress> receipts;
	CHECK_FALSE(fixture.Host->RenameReceipts(fixture.WorldState.Source, receipts));
	receipts.clear();
	CHECK_FALSE(fixture.Host->RenameReceipts(fixture.WorldState.Destination, receipts));
	receipts.clear();
	REQUIRE(fixture.Host->RenameReceipts(unrelated, receipts));
	REQUIRE(
		fixture.WorldState.Universe.Rename(unrelated, core::Name("renamed"), receipts) ==
		world::WorldStatus::Ok
	);
	fixture.Host->RemoveWorld(unrelated, core::Name("unrelated"));
	producerReceipts.clear();
	REQUIRE(fixture.Host->RenameReceipts(producerUnrelated, producerReceipts));
	REQUIRE(
		fixture.WorldState.Universe.Rename(
			producerUnrelated, core::Name("producer-renamed"), producerReceipts
		) == world::WorldStatus::Ok
	);
	fixture.Host->RemoveWorld(producerUnrelated, core::Name("producer-unrelated"));
	CHECK(fixture.Host->Image(2, core::Name("Door")) == capture.Image);
	CHECK(
		fixture.Host->PollBodyPreparationTicket(ticket, START).Status == PortalTreeCompositionStatus::Complete
	);
	View body;
	body.World = fixture.WorldState.Source.Index;
	body.WorldName = core::Name("near");
	body.Slot = 2;
	body.Target = &fixture.Target;
	const auto bodyForeign = fixture.WorldState.Universe.Create({.Name = core::Name("body-foreign")});
	const std::array bodyOwners{WorldContentOwner{core::Name("body-foreign"), core::Name("body-owner")}};
	body.ForeignContentOwners = bodyOwners;
	uint64_t preparation = 0;
	REQUIRE(
		fixture.Host->BeginQueuedBodyPreparation(ticket, body, START, preparation) ==
		PortalTreeCompositionStatus::Pending
	);
	const auto other = fixture.WorldState.Universe.Create({.Name = core::Name("other")});
	receipts.clear();
	CHECK_FALSE(fixture.Host->RenameReceipts(fixture.WorldState.Source, receipts));
	receipts.clear();
	CHECK_FALSE(fixture.Host->RenameReceipts(fixture.WorldState.Destination, receipts));
	receipts.clear();
	CHECK_FALSE(fixture.Host->RenameReceipts(bodyForeign, receipts));
	receipts.clear();
	REQUIRE(fixture.Host->RenameReceipts(other, receipts));
	REQUIRE(
		fixture.WorldState.Universe.Rename(other, core::Name("other renamed"), receipts) ==
		world::WorldStatus::Ok
	);
	fixture.Host->RemoveWorld(other, core::Name("other"));
	CHECK(
		fixture.Host->PollBodyPreparation(preparation, START).Status != PortalTreeCompositionStatus::Invalid
	);
	fixture.Host->RemoveWorld(bodyForeign, core::Name("body-foreign"));
	CHECK(
		fixture.Host->PollBodyPreparation(preparation, START).Status == PortalTreeCompositionStatus::Invalid
	);
	fixture.Host->CancelBodyPreparation(preparation);
}

TEST_CASE(
	"renaming an unrelated world preserves an in-flight leaf capture", "[render][gpu][portal-host][.]"
) {
	LayeredOwnerFixture fixture;
	const auto unrelated = fixture.WorldState.Universe.Create({.Name = core::Name("leaf-unrelated")});
	REQUIRE(fixture.Submit() == 1);
	const auto progress = fixture.Host->Pump(0, 0, START);
	REQUIRE(progress.Rendered == 1);
	std::vector<world::PresentationAddress> receipts;
	CHECK_FALSE(fixture.Host->RenameReceipts(fixture.WorldState.Source, receipts));
	receipts.clear();
	CHECK_FALSE(fixture.Host->RenameReceipts(fixture.WorldState.Destination, receipts));
	receipts.clear();
	REQUIRE(fixture.Host->RenameReceipts(unrelated, receipts));
	REQUIRE(
		fixture.WorldState.Universe.Rename(unrelated, core::Name("leaf-renamed"), receipts) ==
		world::WorldStatus::Ok
	);
	fixture.Host->RemoveWorld(unrelated, core::Name("leaf-unrelated"));
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
	size_t sent = 0;
	while (sent == 0 && std::chrono::steady_clock::now() < deadline)
		sent += fixture.Host->Pump(0, 0, START).Sent;
	CHECK(sent == 1);
}

TEST_CASE(
	"portal host keeps its last composed image through same-owner immediate supersession",
	"[render][gpu][portal-host][demand-supersession][.]"
) {
	LayeredOwnerFixture fixture;
#if ENGINE_ASSERTS_ENABLED
	test_support::PortalTerminalTrace terminals(fixture.Device.Render);
	test_support::PortalRendererTerminalTrace rendererTerminals(fixture.Device.Render);
#endif
	REQUIRE(fixture.Submit() == 1);
	const auto initial = fixture.Complete();
	const uint64_t composed = fixture.Compose();
	REQUIRE(composed != 0);
	fixture.Demand.Request.Key.CameraRevision = 2;
	fixture.Demand.Request.Position[0] = 1;
	REQUIRE(fixture.Submit() == 1);
	fixture.Demand.Request.Key.CameraRevision = 3;
	fixture.Demand.Request.Key.SeamRevision = 1;
	fixture.Demand.Request.Position[0] = 2;
	REQUIRE(fixture.Submit() == 1);
	CHECK(fixture.Host->Image(2, core::Name("Door")) == initial.Image);
	CHECK(render::PortalImageUsage(fixture.Device.Render).Images == 4);
#if ENGINE_ASSERTS_ENABLED
	CHECK(terminals.Count(test_support::PortalTerminalKind::ReleaseImage, composed) == 0);
#endif
	const auto accepted = fixture.Complete();
	CHECK(accepted.Camera.Position[0] == 2);
	CHECK(fixture.Host->Image(2, core::Name("Door")) == accepted.Image);
	CHECK(render::PortalImageUsage(fixture.Device.Render).Images == 4);
#if ENGINE_ASSERTS_ENABLED
	CHECK(terminals.Count(test_support::PortalTerminalKind::ReleaseImage, composed) == 0);
	CHECK(
		rendererTerminals.AppliedCount(test_support::PortalRendererTerminalKind::DropPortalImage, composed) ==
		0
	);
#endif
	fixture.Host->RemoveViewport(2);
	CHECK(render::PortalImageUsage(fixture.Device.Render).Images == 0);
#if ENGINE_ASSERTS_ENABLED
	CHECK(terminals.Count(test_support::PortalTerminalKind::ReleaseImage, composed) == 1);
	CHECK(
		rendererTerminals.AppliedCount(test_support::PortalRendererTerminalKind::DropPortalImage, composed) ==
		1
	);
#endif
	fixture.Host->Clear();
#if ENGINE_ASSERTS_ENABLED
	CHECK(terminals.Count(test_support::PortalTerminalKind::ReleaseImage, composed) == 1);
#endif
}

TEST_CASE(
	"portal host isolates a staged local source from the displayed capture slot",
	"[render][gpu][portal-host][staged-source-slot][.]"
) {
	LayeredOwnerFixture fixture;
	REQUIRE(fixture.Submit() == 1);
	const auto displayed = fixture.Complete();
	const auto stagedWorld = fixture.WorldState.Universe.Create({.Name = core::Name("staged-local")});
	for (const size_t slot : {size_t{1}, size_t{4}, size_t{5}}) {
		auto staged = fixture.Demand;
		staged.Binding.World = stagedWorld.Index;
		staged.Binding.WorldName = core::Name("staged-local");
		staged.Binding.ViewSlot = slot;
		staged.Request.Key.CameraRevision += slot;
		REQUIRE(
			fixture.Host->Submit(
				stagedWorld, slot, std::span(&staged, 1), std::span(&fixture.Route, 1), START
			) == 1
		);
	}
	CHECK(fixture.Host->Image(2, core::Name("Door")) == displayed.Image);
	for (const size_t slot : {size_t{1}, size_t{4}, size_t{5}}) {
		fixture.Host->RemoveViewport(slot);
		CHECK(fixture.Host->Image(2, core::Name("Door")) == displayed.Image);
	}
	fixture.Host->RemoveViewport(2);
	CHECK(fixture.Host->Image(2, core::Name("Door")) == 0);
	CHECK(render::PortalImageUsage(fixture.Device.Render).Images == 0);
}

TEST_CASE(
	"portal host cancels a staged layer upload without dropping its last image",
	"[render][gpu][portal-host][staged-upload][.]"
) {
	LayeredOwnerFixture fixture;
#if ENGINE_ASSERTS_ENABLED
	test_support::PortalTerminalTrace terminals(fixture.Device.Render);
	test_support::PortalRendererTerminalTrace rendererTerminals(fixture.Device.Render);
#endif
	REQUIRE(fixture.Submit() == 1);
	const auto initial = fixture.Complete();
	const uint64_t composed = fixture.Compose();
	REQUIRE(composed != 0);
	fixture.Demand.Request.Key.CameraRevision = 2;
	fixture.Demand.Request.Position[0] = 1;
	REQUIRE(fixture.Submit() == 1);
	for (unsigned attempt = 0; attempt < 1000 && !fixture.Host->HasPendingUploads(); ++attempt)
		(void)fixture.Host->Pump(0, 0, START);
	REQUIRE(fixture.Host->HasPendingUploads());
	CHECK(render::PortalImageUsage(fixture.Device.Render).Images == 7);
#if ENGINE_ASSERTS_ENABLED
	const size_t before = rendererTerminals.Calls.size();
#endif
	fixture.Demand.Request.Key.CameraRevision = 3;
	fixture.Demand.Request.Key.SeamRevision = 1;
	fixture.Demand.Request.Position[0] = 2;
	REQUIRE(fixture.Submit() == 1);
	CHECK_FALSE(fixture.Host->HasPendingUploads());
	CHECK(fixture.Host->Image(2, core::Name("Door")) == initial.Image);
	CHECK(render::PortalImageUsage(fixture.Device.Render).Images == 4);
#if ENGINE_ASSERTS_ENABLED
	std::vector<uint64_t> staged;
	for (const auto &call : std::span(rendererTerminals.Calls).subspan(before))
		if (call.Kind == test_support::PortalRendererTerminalKind::ReleasePortalImport && call.Applied)
			staged.push_back(call.Token);
	REQUIRE(staged.size() == 3);
	for (const uint64_t handle : staged)
		CHECK(
			rendererTerminals.AppliedCount(
				test_support::PortalRendererTerminalKind::ReleasePortalImport, handle
			) == 1
		);
	CHECK(terminals.Count(test_support::PortalTerminalKind::ReleaseImage, composed) == 0);
#endif
	const auto accepted = fixture.Complete();
	CHECK(accepted.Camera.Position[0] == 2);
	CHECK(render::PortalImageUsage(fixture.Device.Render).Images == 4);
	fixture.Host->RemoveViewport(2);
	CHECK(render::PortalImageUsage(fixture.Device.Render).Images == 0);
#if ENGINE_ASSERTS_ENABLED
	CHECK(terminals.Count(test_support::PortalTerminalKind::ReleaseImage, composed) == 1);
	CHECK(
		rendererTerminals.AppliedCount(test_support::PortalRendererTerminalKind::DropPortalImage, composed) ==
		1
	);
	for (const uint64_t handle : staged)
		CHECK(
			rendererTerminals.AppliedCount(
				test_support::PortalRendererTerminalKind::ReleasePortalImport, handle
			) == 1
		);
#endif
	fixture.Host->Clear();
}

TEST_CASE(
	"portal host retires an incompatible owner profile before accepting its replacement",
	"[render][gpu][portal-host][owner-profile][.]"
) {
	LayeredOwnerFixture fixture;
#if ENGINE_ASSERTS_ENABLED
	test_support::PortalTerminalTrace terminals(fixture.Device.Render);
	test_support::PortalRendererTerminalTrace rendererTerminals(fixture.Device.Render);
#endif
	REQUIRE(fixture.Submit() == 1);
	const auto initial = fixture.Complete();
	const uint64_t composed = fixture.Compose();
	REQUIRE(composed != 0);
	fixture.Demand.Request.Key.CameraRevision = 2;
	fixture.Demand.Request.Position[0] = 1;
	REQUIRE(fixture.Submit() == 1);
	// Index changes the binding owner, so the prior capture cannot be the new owner's last good image.
	fixture.Demand.Binding.Index++;
	fixture.Demand.Request.Key.CameraRevision = 3;
	fixture.Demand.Request.Position[0] = 2;
	REQUIRE(fixture.Submit() == 1);
	CHECK(fixture.Host->Image(2, core::Name("Door")) == 0);
	CHECK_FALSE(fixture.Host->Capture(2, core::Name("Door")));
	CHECK(render::PortalImageUsage(fixture.Device.Render).Images == 0);
#if ENGINE_ASSERTS_ENABLED
	CHECK(terminals.Count(test_support::PortalTerminalKind::ReleaseImage, initial.Image) == 1);
	CHECK(terminals.Count(test_support::PortalTerminalKind::ReleaseImage, composed) == 1);
	CHECK(
		rendererTerminals.AppliedCount(test_support::PortalRendererTerminalKind::DropPortalImage, composed) ==
		1
	);
#endif
	const auto accepted = fixture.Complete();
	CHECK(accepted.Binding.Index == fixture.Demand.Binding.Index);
	CHECK(accepted.Camera.Position[0] == 2);
	CHECK(fixture.Host->Image(2, core::Name("Door")) == accepted.Image);
	fixture.Host->RemoveViewport(2);
	CHECK(render::PortalImageUsage(fixture.Device.Render).Images == 0);
#if ENGINE_ASSERTS_ENABLED
	CHECK(terminals.Count(test_support::PortalTerminalKind::ReleaseImage, initial.Image) == 1);
	CHECK(terminals.Count(test_support::PortalTerminalKind::ReleaseImage, composed) == 1);
#endif
	fixture.Host->Clear();
}

TEST_CASE(
	"portal host retains its last image when an invalid layer is refused before upload",
	"[render][gpu][portal-host][preflight-refusal][.]"
) {
	LayeredOwnerFixture fixture;
#if ENGINE_ASSERTS_ENABLED
	test_support::PortalTerminalTrace terminals(fixture.Device.Render);
	test_support::PortalRendererTerminalTrace rendererTerminals(fixture.Device.Render);
#endif
	REQUIRE(fixture.Submit() == 1);
	const auto initial = fixture.Complete();
	const uint64_t composed = fixture.Compose();
	REQUIRE(composed != 0);
	// The invalid binding is rejected before the upload stage, leaving the
	// previously composed image owned by this viewport.
	fixture.Demand.Binding.Layer = 1;
	fixture.Demand.Request.Key.CameraRevision = 2;
	REQUIRE(fixture.Submit() == 1);
	for (unsigned attempt = 0; attempt < 1000; ++attempt)
		(void)fixture.Host->Pump(0, 0, START);
	CHECK_FALSE(fixture.Host->HasPendingUploads());
	CHECK(fixture.Host->InboxUsage().PendingCount == 0);
	CHECK(fixture.Host->Image(2, core::Name("Door")) == initial.Image);
	CHECK(render::PortalImageUsage(fixture.Device.Render).Images == 4);
#if ENGINE_ASSERTS_ENABLED
	CHECK(terminals.Count(test_support::PortalTerminalKind::ReleaseImage, composed) == 0);
	CHECK(
		rendererTerminals.AppliedCount(test_support::PortalRendererTerminalKind::DropPortalImage, composed) ==
		0
	);
#endif
	fixture.Host->RemoveViewport(2);
	CHECK(render::PortalImageUsage(fixture.Device.Render).Images == 0);
#if ENGINE_ASSERTS_ENABLED
	CHECK(terminals.Count(test_support::PortalTerminalKind::ReleaseImage, composed) == 1);
	CHECK(
		rendererTerminals.AppliedCount(test_support::PortalRendererTerminalKind::DropPortalImage, composed) ==
		1
	);
#endif
	fixture.Host->Clear();
}

TEST_CASE(
	"portal host retains a composed image while camera demand defers or reverts",
	"[render][gpu][portal-host][deferred-demand][.]"
) {
	const bool revert = GENERATE(false, true);
	CAPTURE(revert);
	Worlds worlds;
	scene::RegisterSceneClasses();
	worlds.Universe.Enter(worlds.Destination, [](ecs::Store &store) { (void)scene::InstallServices(store); });
	render::test::FixtureDevice fixture;
	fixture.Initialise();
#if ENGINE_ASSERTS_ENABLED
	test_support::PortalTerminalTrace terminals(fixture.Render);
	test_support::PortalRendererTerminalTrace rendererTerminals(fixture.Render);
#endif
	PortalImageHost host(worlds.Universe, fixture.Render);
	auto demand = worlds.Demand(2);
	demand.Request.OrderedLayers = true;
	demand.Request.Scope = PortalImageScope::OpaqueLighting;
	demand.Request.PixelBudget = 4 * 64;
	const auto route = worlds.Route();
	SceneTarget target{8, 8};
	View upload;
	upload.World = worlds.Destination.Index;
	upload.WorldName = core::Name("far replica");
	upload.Slot = 7;
	upload.Target = &target;
	OverlayImage overlay;
	const auto complete = [&] {
		for (unsigned attempt = 0; attempt < 1000 && !host.HasPendingUploads(); ++attempt)
			(void)host.Pump(0, 0, START);
		REQUIRE(host.HasPendingUploads());
		REQUIRE(fixture.Render.Render(std::span(&upload, 1), overlay, nullptr, false)
					.Ran(core::Name("surface-capture")));
		(void)host.Pump(0, 0, START);
		REQUIRE_FALSE(host.HasPendingUploads());
		const auto captured = host.Capture(2, core::Name("Door"));
		REQUIRE(captured);
		return *captured;
	};
	REQUIRE(host.Submit(worlds.Source, 2, std::span(&demand, 1), std::span(&route, 1), START) == 1);
	const auto initial = complete();
	View body;
	body.World = worlds.Source.Index;
	body.WorldName = core::Name("near");
	body.Slot = 2;
	body.Target = &target;
	const uint64_t composed = host.ComposeBodyImage(core::Name("Door"), body);
	REQUIRE(composed != 0);
	CHECK(render::PortalImageUsage(fixture.Render).Images == 4);

	demand.Request.Key.CameraRevision = 2;
	demand.Request.Position[0] = 1;
	REQUIRE(host.Submit(worlds.Source, 2, std::span(&demand, 1), std::span(&route, 1), START) == 1);
	demand.Request.Key.CameraRevision = 3;
	demand.Request.Position[0] = 2;
	CHECK(host.Submit(worlds.Source, 2, std::span(&demand, 1), std::span(&route, 1), START) == 0);
	if (revert) {
		demand.Request.Key.CameraRevision = 2;
		demand.Request.Position[0] = 1;
		CHECK(host.Submit(worlds.Source, 2, std::span(&demand, 1), std::span(&route, 1), START) == 0);
	}
	CHECK(host.Image(2, core::Name("Door")) == initial.Image);
	CHECK(render::PortalImageUsage(fixture.Render).Images == 4);
#if ENGINE_ASSERTS_ENABLED
	CHECK(terminals.Count(test_support::PortalTerminalKind::ReleaseImage, composed) == 0);
	CHECK(
		rendererTerminals.AppliedCount(test_support::PortalRendererTerminalKind::DropPortalImage, composed) ==
		0
	);
#endif
	const auto acceptedA = complete();
	CHECK(acceptedA.Camera.Position[0] == 1);
	CHECK_FALSE(host.HasPendingUploads());
	CHECK(host.Image(2, core::Name("Door")) == acceptedA.Image);
	CHECK(render::PortalImageUsage(fixture.Render).Images == 4);
	if (!revert) {
		const auto acceptedB = complete();
		CHECK(acceptedB.Camera.Position[0] == 2);
		CHECK(host.Image(2, core::Name("Door")) == acceptedB.Image);
	} else {
		CHECK(worlds.Universe.PresentationQueueUsage().Messages == 0);
	}
	CHECK(render::PortalImageUsage(fixture.Render).Images == 4);
#if ENGINE_ASSERTS_ENABLED
	CHECK(terminals.Count(test_support::PortalTerminalKind::ReleaseImage, composed) == 0);
	CHECK(
		rendererTerminals.AppliedCount(test_support::PortalRendererTerminalKind::DropPortalImage, composed) ==
		0
	);
#endif
	host.RemoveViewport(2);
	CHECK(render::PortalImageUsage(fixture.Render).Images == 0);
#if ENGINE_ASSERTS_ENABLED
	CHECK(terminals.Count(test_support::PortalTerminalKind::ReleaseImage, composed) == 1);
	CHECK(
		rendererTerminals.AppliedCount(test_support::PortalRendererTerminalKind::DropPortalImage, composed) ==
		1
	);
#endif
	host.Clear();
	host.Clear();
#if ENGINE_ASSERTS_ENABLED
	CHECK(terminals.Count(test_support::PortalTerminalKind::ReleaseImage, composed) == 1);
	CHECK(
		rendererTerminals.AppliedCount(test_support::PortalRendererTerminalKind::DropPortalImage, composed) ==
		1
	);
#endif
}
