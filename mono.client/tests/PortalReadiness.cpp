#include "PortalReadiness.hpp"

#include "RouteEndpoint.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/render/resources/EditableImages.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/editable/EditableImage.hpp>
#include <engine/testing/Suite.hpp>

#include <SDL3/SDL_init.h>
#include <catch2/catch_test_macros.hpp>

#include <client/ContentDemand.hpp>
#include <vector>

TEST_SUITE_ID("client.portalreadiness")

namespace {
	engine::assets::ContentHash BaselineHash() {
		engine::assets::ContentHash hash;
		hash.Digest[0] = 1;
		return hash;
	}

	client::PortalReadinessEvidence ReadyEvidence() {
		return {
			.RequiredBaseline = 17,
			.ReplicaBaseline = 17,
			.RequiredBaselineHash = BaselineHash(),
			.ReplicaBaselineHash = BaselineHash(),
			.RequiredTopologyRevision = 9,
			.ReplicaTopologyRevision = 9,
			.RequiredAuthorityEpoch = 2,
			.ReplicaAuthorityEpoch = 2,
			.RequiredPrepareRevision = 3,
			.ReplicaPrepareRevision = 3,
			.RequiredClockDomain = "portal-clock",
			.ReplicaClockDomain = "portal-clock",
			.RequiredSourceTick = 20,
			.ReplicaSourceTick = 20,
			.RequiredDestinationTick = 24,
			.ReplicaDestinationTick = 24,
			.RequiredAssetRevision = 4,
			.ResidentAssetRevision = 4,
			.RequiredPoseBegin = 20,
			.RequiredPoseEnd = 24,
			.ReplicaPoseBegin = 20,
			.ReplicaPoseEnd = 24,
			.Distance = 3,
			.AssetsResident = true,
			.CapacityReserved = true
		};
	}

	client::PortalReadinessReservation SmallReservation() {
		return {.DestinationEyeBytes = 128, .ReturnEyeBytes = 64, .AssetUploadBytes = 64};
	}
}

TEST_CASE("Portal readiness promotes only a complete local replica") {
	client::PortalReadinessController readiness(
		{.EnterDistance = 4, .ExitDistance = 6, .CapacityBytes = 1024}
	);
	auto evidence = ReadyEvidence();
	REQUIRE(readiness.Reserve(SmallReservation()));

	const auto live = readiness.Evaluate(evidence);
	CHECK(live.Live);
	CHECK(live.ImageOnly == client::PortalImageOnlyReason::None);

	evidence.ReplicaBaseline = 16;
	const auto stale = readiness.Evaluate(evidence);
	CHECK_FALSE(stale.Live);
	CHECK(stale.ImageOnly == client::PortalImageOnlyReason::ReplicaBaseline);
}

TEST_CASE("An origin-free portal promotes empty demand but refuses named assets") {
	engine::scene::RegisterSceneComponents();
	engine::gui::RegisterGuiComponents();
	engine::effects::RegisterEffectComponents();
	engine::ecs::Store store("portal.assetless");
	client::PortalReadinessController readiness(
		{.EnterDistance = 4, .ExitDistance = 6, .CapacityBytes = 1024}
	);
	REQUIRE(readiness.Reserve(SmallReservation()));
	auto evidence = ReadyEvidence();
	evidence.RequiredAssetRevision = 0;
	evidence.ResidentAssetRevision = 0;
	evidence.AssetsResident = false;
	std::vector<engine::core::Name> wanted;
	client::CollectWantedContent(store, wanted);
	const uint64_t emptyRevision = client::WantedContentRevision(store);
	REQUIRE(wanted.empty());
	REQUIRE(emptyRevision != 0);
	REQUIRE(client::ApplyAssetlessReadiness(evidence, emptyRevision, wanted.size()));
	CHECK(readiness.Evaluate(evidence).Live);

	const auto part = store.Create();
	engine::scene::Visual visual;
	visual.Mesh = engine::core::Name("remote.amesh");
	store.Set(part, visual);
	wanted.clear();
	client::CollectWantedContent(store, wanted);
	const uint64_t namedRevision = client::WantedContentRevision(store);
	REQUIRE(namedRevision != emptyRevision);
	REQUIRE(wanted.size() == 1);
	evidence.RequiredAssetRevision = 0;
	evidence.ResidentAssetRevision = 0;
	evidence.AssetsResident = false;
	CHECK_FALSE(client::ApplyAssetlessReadiness(evidence, namedRevision, wanted.size()));
	CHECK(readiness.Evaluate(evidence).ImageOnly == client::PortalImageOnlyReason::Assets);
}

TEST_CASE("origin-free content accepts only canonical local references", "[client][portalreadiness]") {
	using client::PortalOriginFreeContent;
	CHECK(client::OriginFreePortalContent("engine.Cube") == PortalOriginFreeContent::Mesh);
	CHECK(client::OriginFreePortalContent("editable-image://4294967322") == PortalOriginFreeContent::Texture);
	CHECK(
		client::OriginFreePortalContent("imagegraph-instance://live#colour") ==
		PortalOriginFreeContent::Texture
	);
	CHECK(
		client::OriginFreePortalContent("imagegraph://graphs/live.aimagegraph#colour") ==
		PortalOriginFreeContent::Texture
	);
	for (const char *name :
		 {"remote.atex",
		  "remote.amesh",
		  "engine.Unknown",
		  "editable-image://0",
		  "editable-image://01",
		  "editable-image://x",
		  "imagegraph-instance://live",
		  "imagegraph-instance://../live#colour",
		  "imagegraph-instance://live#",
		  "imagegraph://../live.aimagegraph#colour"}) {
		CAPTURE(name);
		CHECK(client::OriginFreePortalContent(name) == PortalOriginFreeContent::External);
	}
}

TEST_CASE(
	"origin-free portal images require actual owner-scoped residency",
	"[slow][client][portalreadiness][gpu][.]"
) {
	using namespace engine;
	REQUIRE(SDL_Init(SDL_INIT_VIDEO));
	struct QuitVideo {
		~QuitVideo() {
			SDL_QuitSubSystem(SDL_INIT_VIDEO);
		}
	} quitVideo;
	render::Renderer renderer;
	REQUIRE(renderer.Initialise(nullptr));
	scene::RegisterSceneClasses();
	ecs::Store store("portal.runtime-assets");
	const auto entity = store.CreateInstance(scene::EditableImageClass(), "image");
	const auto name = scene::EditableImageContentName(store, entity);
	const core::Name owner("portal.runtime-owner"), otherOwner("portal.other-owner");
	CHECK_FALSE(client::OriginFreePortalContentResident(name, renderer, owner));
	CHECK_FALSE(client::OriginFreePortalContentResident(core::Name("editable-image://0"), renderer, owner));
	CHECK(client::OriginFreePortalContentResident(core::Name("engine.Cube"), renderer, owner));
	scene::EditableImage image;
	image.Width = image.Height = 2;
	image.Pixels.assign(16, 255);
	store.Set(entity, image);
	render::EditableImageUploader uploader;
	const uint64_t beforeUpload = renderer.ResourceRevision();
	REQUIRE(uploader.Refresh(store, renderer, owner) == 1);
	CHECK(renderer.ResourceRevision() != beforeUpload);
	CHECK(client::OriginFreePortalContentResident(name, renderer, owner));
	CHECK_FALSE(client::OriginFreePortalContentResident(name, renderer, otherOwner));
	CHECK_FALSE(client::OriginFreePortalContentResident(core::Name("remote.atex"), renderer, owner));
	const core::Name graph("imagegraph-instance://live#colour");
	CHECK_FALSE(client::OriginFreePortalContentResident(graph, renderer, owner));
	REQUIRE(renderer.AddTexture(graph, render::BuildTextureData(image), owner));
	CHECK(client::OriginFreePortalContentResident(graph, renderer, owner));
	CHECK_FALSE(client::OriginFreePortalContentResident(graph, renderer, otherOwner));
	const uint64_t beforeDrop = renderer.ResourceRevision();
	renderer.DropContentOwner(owner);
	CHECK(renderer.ResourceRevision() != beforeDrop);
	CHECK_FALSE(client::OriginFreePortalContentResident(name, renderer, owner));
	CHECK_FALSE(client::OriginFreePortalContentResident(graph, renderer, owner));
}

TEST_CASE("Arrived portal eye uses bound geometry or a completed foreign image") {
	CHECK_FALSE(client::PortalArrivedEyeBlocked(false, false, 0));
	CHECK_FALSE(client::PortalArrivedEyeBlocked(true, true, 0));
	CHECK_FALSE(client::PortalArrivedEyeBlocked(true, false, 7));
	CHECK(client::PortalArrivedEyeBlocked(true, false, 0));
}

TEST_CASE(
	"Portal readiness holds image-only for each missing piece of evidence", "[client][portalreadiness]"
) {
	SECTION("a stale same-tick sealed baseline hash") {
		client::PortalReadinessController readiness(
			{.EnterDistance = 4, .ExitDistance = 6, .CapacityBytes = 1024}
		);
		auto evidence = ReadyEvidence();
		REQUIRE(readiness.Reserve(SmallReservation()));
		evidence.ReplicaBaselineHash.Digest[0] = 2;
		CHECK(readiness.Evaluate(evidence).ImageOnly == client::PortalImageOnlyReason::ReplicaBaseline);
	}

	SECTION("a destination topology revision mismatch") {
		client::PortalReadinessController readiness(
			{.EnterDistance = 4, .ExitDistance = 6, .CapacityBytes = 1024}
		);
		auto evidence = ReadyEvidence();
		REQUIRE(readiness.Reserve(SmallReservation()));
		evidence.ReplicaTopologyRevision++;
		CHECK(readiness.Evaluate(evidence).ImageOnly == client::PortalImageOnlyReason::Topology);
	}

	SECTION("missing capacity, and a retained capture is not duplicated") {
		client::PortalReadinessController readiness(
			{.EnterDistance = 4, .ExitDistance = 6, .CapacityBytes = 1024}
		);
		auto evidence = ReadyEvidence();
		REQUIRE(readiness.Reserve(SmallReservation()));
		evidence.CapacityReserved = false;
		CHECK(readiness.Evaluate(evidence).ImageOnly == client::PortalImageOnlyReason::Capacity);

		evidence.CapacityReserved = true;
		evidence.RetainedCapture = true;
		const auto live = readiness.Evaluate(evidence);
		CHECK(live.Live);
		CHECK(live.SuppressRetainedCapture);
	}

	SECTION("missing assets or an incomplete presentation pose range") {
		client::PortalReadinessController readiness(
			{.EnterDistance = 4, .ExitDistance = 6, .CapacityBytes = 1024}
		);
		auto evidence = ReadyEvidence();
		REQUIRE(readiness.Reserve(SmallReservation()));
		evidence.ResidentAssetRevision = 3;
		CHECK(readiness.Evaluate(evidence).ImageOnly == client::PortalImageOnlyReason::Assets);

		evidence.ResidentAssetRevision = 4;
		evidence.ReplicaPoseEnd = 23;
		CHECK(readiness.Evaluate(evidence).ImageOnly == client::PortalImageOnlyReason::PoseRange);
	}

	SECTION("an early Ready fence before the local baseline applies") {
		client::PortalReadinessController readiness(
			{.EnterDistance = 4, .ExitDistance = 6, .CapacityBytes = 1024}
		);
		auto evidence = ReadyEvidence();
		REQUIRE(readiness.Reserve(SmallReservation()));
		// The host reported the exact sealed fence, but this client's replica has
		// applied only the tick before its destination baseline.
		evidence.ReplicaPoseBegin = 0;
		evidence.ReplicaPoseEnd = evidence.RequiredDestinationTick - 1;
		CHECK(readiness.Evaluate(evidence).ImageOnly == client::PortalImageOnlyReason::PoseRange);
	}

	SECTION("a stale retained image near a traversable seam") {
		client::PortalReadinessController readiness(
			{.EnterDistance = 4, .ExitDistance = 6, .CapacityBytes = 1024}
		);
		auto evidence = ReadyEvidence();
		REQUIRE(readiness.Reserve(SmallReservation()));
		evidence.AssetsResident = false;
		evidence.RetainedCapture = true;
		evidence.RetainedCaptureFresh = false;
		CHECK(readiness.Evaluate(evidence).ImageOnly == client::PortalImageOnlyReason::StaleCapture);

		evidence.Distance = 7;
		CHECK(readiness.Evaluate(evidence).ImageOnly == client::PortalImageOnlyReason::OutsideEnterRange);
	}

	SECTION("a closed or reversed crossing that released its reservation") {
		client::PortalReadinessController readiness(
			{.EnterDistance = 4, .ExitDistance = 6, .CapacityBytes = 1024}
		);
		auto evidence = ReadyEvidence();
		REQUIRE(readiness.Reserve(SmallReservation()));
		CHECK(readiness.Evaluate(evidence).Live);

		readiness.Release();
		CHECK(readiness.Reserved() == 0);
		CHECK(readiness.Evaluate(evidence).ImageOnly == client::PortalImageOnlyReason::Capacity);
	}
}

TEST_CASE(
	"Portal readiness keeps live geometry through the exit hysteresis band", "[client][portalreadiness]"
) {
	client::PortalReadinessController readiness(
		{.EnterDistance = 4, .ExitDistance = 6, .CapacityBytes = 1024}
	);
	auto evidence = ReadyEvidence();
	REQUIRE(readiness.Reserve(SmallReservation()));
	CHECK(readiness.Evaluate(evidence).Live);

	evidence.Distance = 5;
	CHECK(readiness.Evaluate(evidence).Live);

	evidence.Distance = 7;
	const auto image = readiness.Evaluate(evidence);
	CHECK_FALSE(image.Live);
	CHECK(image.ImageOnly == client::PortalImageOnlyReason::OutsideEnterRange);

	evidence.Distance = 5;
	CHECK_FALSE(readiness.Evaluate(evidence).Live);

	// A near-field approach is retained through its 20 metre exit range.
	client::PortalReadinessController nearField(
		{.EnterDistance = 16, .ExitDistance = 20, .CapacityBytes = 1024}
	);
	auto near = ReadyEvidence();
	near.Distance = 15;
	REQUIRE(nearField.Reserve(SmallReservation()));
	CHECK(nearField.Evaluate(near).Live);
	near.Distance = 19;
	CHECK(nearField.Evaluate(near).Live);
	near.Distance = 21;
	CHECK_FALSE(nearField.Evaluate(near).Live);
}

TEST_CASE("Portal approach promotes only its authenticated destination route") {
	engine::game::PortalSessionMessage approach;
	approach.Kind = engine::game::PortalSessionKind::Approach;
	approach.Destination = "far";
	approach.Port = 9000;
	approach.Identity.Value[0] = 7;
	engine::game::PortalSessionMessage transfer;
	transfer.Kind = engine::game::PortalSessionKind::Transfer;
	transfer.Claim.Destination = "far";
	transfer.Port = 9000;
	transfer.Identity = approach.Identity;

	CHECK(client::PortalApproachMatchesTransfer(approach, transfer));
	transfer.Port = 9001;
	CHECK_FALSE(client::PortalApproachMatchesTransfer(approach, transfer));
	transfer.Port = approach.Port;
	transfer.Identity.Value[0] = 8;
	CHECK_FALSE(client::PortalApproachMatchesTransfer(approach, transfer));
	transfer.Identity = approach.Identity;
	transfer.Address = "198.51.100.4";
	CHECK_FALSE(client::PortalApproachMatchesTransfer(approach, transfer));
	approach.Address = transfer.Address;
	CHECK(client::PortalApproachMatchesTransfer(approach, transfer));
}

TEST_CASE("a route is dialled at its own address, or at the host that sent it") {
	using engine::net::Endpoint;
	const auto connected = Endpoint::FromIPv4({192, 168, 1, 20}, 7777);
	CHECK(client::RouteEndpoint(connected, "", 9000).Text() == "192.168.1.20:9000");
	CHECK(client::RouteEndpoint(connected, "198.51.100.4", 9000).Text() == "198.51.100.4:9000");
	CHECK(client::RouteEndpoint(connected, "2001:db8::9", 9000).Text() == "[2001:db8::9]:9000");
	// Every address the decoder lets through must parse here too.
	CHECK(
		client::RouteEndpoint(connected, "::ffff:192.168.100.200", 9000).Family ==
		engine::net::AddressFamily::IPv6
	);
	CHECK_FALSE(client::RouteEndpoint(connected, "play.example", 9000).IsValid());
	CHECK_FALSE(client::RouteEndpoint(connected, "198.51.100.4:80", 9000).IsValid());

	// A server on the internet cannot point this client at the player's network.
	const auto internet = Endpoint::FromIPv4({93, 184, 216, 34}, 7777);
	CHECK(client::RouteEndpoint(internet, "", 9000).Text() == "93.184.216.34:9000");
	CHECK(client::RouteEndpoint(internet, "8.8.8.8", 9000).Text() == "8.8.8.8:9000");
	for (const char *inside : {"127.0.0.1", "192.168.1.1", "169.254.169.254", "::1", "::ffff:10.0.0.1"})
		CHECK_FALSE(client::RouteEndpoint(internet, inside, 9000).IsValid());
}

TEST_CASE("Portal image producer stays on an admitted local route through handoff") {
	using engine::world::WorldId;
	const WorldId rendered(1), approachWorld(2), successorWorld(3);
	client::PortalCaptureCandidate approach{approachWorld, true, true, true, false, false};
	client::PortalCaptureCandidate successor;
	CHECK(client::PortalCaptureDestination(rendered, approach, successor) == approachWorld);
	approach.Failed = true;
	CHECK(client::PortalCaptureDestination(rendered, approach, successor) == rendered);
	approach.Failed = false;

	successor = {successorWorld, true, false, true, false, false};
	CHECK(client::PortalCaptureDestination(rendered, approach, successor) == approachWorld);
	successor.Joined = true;
	CHECK(client::PortalCaptureDestination(rendered, approach, successor) == successorWorld);

	// A failed transfer cannot keep its old producer alive after the approach retires.
	approach = {};
	successor.Rejected = true;
	CHECK(client::PortalCaptureDestination(rendered, approach, successor) == rendered);
	successor.Rejected = false;
	successor.Failed = true;
	CHECK(client::PortalCaptureDestination(rendered, approach, successor) == rendered);
}

TEST_CASE(
	"Portal readiness budgets both eyes and uploads against its capacity", "[client][portalreadiness]"
) {
	SECTION("both 1080p eyes and content uploads are accounted for") {
		constexpr uint64_t MEBIBYTE = 1024u * 1024u;
		const auto reservation =
			client::PortalReadinessReservation::ForRgba16fEyes(1920, 1080, 64 * MEBIBYTE);
		REQUIRE(reservation);
		CHECK(reservation->DestinationEyeBytes == 1920ull * 1080ull * 8ull);
		CHECK(reservation->ReturnEyeBytes == 1920ull * 1080ull * 8ull);
		CHECK(reservation->AssetUploadBytes == 64 * MEBIBYTE);
		REQUIRE(reservation->TotalBytes());

		client::PortalReadinessController readiness(
			{.EnterDistance = 4, .ExitDistance = 6, .CapacityBytes = *reservation->TotalBytes()}
		);
		REQUIRE(readiness.Reserve(*reservation));
		CHECK(readiness.Reserved() == *reservation->TotalBytes());
	}

	SECTION("the default budget admits a 4K eye pair and bounded uploads") {
		constexpr uint64_t MEBIBYTE = 1024u * 1024u;
		const auto reservation =
			client::PortalReadinessReservation::ForRgba16fEyes(3840, 2160, 256 * MEBIBYTE);
		REQUIRE(reservation);
		REQUIRE(reservation->TotalBytes());
		CHECK(*reservation->TotalBytes() < 512 * MEBIBYTE);

		client::PortalReadinessController readiness(
			{.EnterDistance = 4, .ExitDistance = 6, .CapacityBytes = 512 * MEBIBYTE}
		);
		REQUIRE(readiness.Reserve(*reservation));
		CHECK(readiness.Evaluate(ReadyEvidence()).Live);
	}

	SECTION("a 4K crossing stays image-only when its configured budget is exhausted") {
		constexpr uint64_t MEBIBYTE = 1024u * 1024u;
		const auto reservation =
			client::PortalReadinessReservation::ForRgba16fEyes(3840, 2160, 256 * MEBIBYTE);
		REQUIRE(reservation);

		client::PortalReadinessController readiness(
			{.EnterDistance = 4, .ExitDistance = 6, .CapacityBytes = 380 * MEBIBYTE}
		);
		CHECK_FALSE(readiness.Reserve(*reservation));
		CHECK(readiness.Evaluate(ReadyEvidence()).ImageOnly == client::PortalImageOnlyReason::Capacity);
	}

	SECTION("an exhausted prewarm budget holds image-only") {
		client::PortalReadinessController readiness(
			{.EnterDistance = 4, .ExitDistance = 6, .CapacityBytes = 512}
		);
		auto evidence = ReadyEvidence();
		CHECK_FALSE(
			readiness.Reserve({.DestinationEyeBytes = 512, .ReturnEyeBytes = 256, .AssetUploadBytes = 256})
		);
		CHECK(readiness.Evaluate(evidence).ImageOnly == client::PortalImageOnlyReason::Capacity);
	}
}

TEST_CASE("Portal proceed waits for the destination connection, not this client's rendering") {
	using client::PortalProceedBlocker;
	CHECK(std::string(PortalProceedBlocker({false, false, true, true})) == "destination-connection");
	CHECK(std::string(PortalProceedBlocker({true, false, true, true})) == "destination-connection");
	// Joined with no frame presented and no successor eye image yet: proceed.
	CHECK(PortalProceedBlocker({true, true, false, false}) == nullptr);
	CHECK(PortalProceedBlocker({true, true, true, false}) == nullptr);
	CHECK(PortalProceedBlocker({true, true, false, true}) == nullptr);
}
