// The control surface, driven the way a client drives it.
//
// **Through `Answer` rather than by calling a tool's lambda**, because the half
// that can be silently wrong is the protocol: a tool registered but not listed,
// a refusal reported as a transport error, a schema that says a field is
// required and a handler that does not check it. Calling the lambda directly
// would test the body and skip all of that.
//
// The module had no suite until v0.12, which is a gap rather than a convention -
// `AGENTS.md` says so in those words. These cases open with the storage tools
// this version added, and cover the shared table around them.

#include "HookFixture.hpp"

#include <engine/control/DataFactoryOperationLedger.hpp>
#include <engine/control/Surface.hpp>
#include <engine/control/features/DataCapture.hpp>
#include <engine/control/features/DataScene.hpp>
#include <engine/control/features/Script.hpp>
#include <engine/control/features/Universe.hpp>
#include <engine/core/Version.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Schema.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/testing/SourceRoot.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/DataFactory.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.control.surface")
TEST_DEPENDS("engine.ecs.schema")

using engine::control::Surface;
using engine::control::Tool;
using engine::core::Name;
using engine::ecs::Classes;
using engine::ecs::ComponentId;
using engine::ecs::Components;
using engine::ecs::Entity;
using engine::ecs::FieldPacking;
using engine::ecs::FieldSpec;
using engine::ecs::PropertyType;
using engine::ecs::Schema;
using engine::ecs::Schemas;
using engine::ecs::Store;
using engine::world::Universe;
using engine::world::WorldId;
using engine::world::WorldSettings;
using nlohmann::json;

namespace {
	void RegisterCustomFeature(Surface &surface, std::string name, std::function<void(Surface &)> install) {
		engine::control::test::Install(
			surface, std::array{engine::control::test::Custom(std::move(name), std::move(install))}
		);
	}

	// The component table is process-wide and nothing unregisters, so a case
	// naming a component another suite in this binary also names would be
	// agreeing with it rather than declaring its own.
	std::string Unique(const char *what) {
		static int counter = 0;
		return std::string("engine.control.surface.test.") + what + "." + std::to_string(counter++);
	}

	// One request in, one parsed reply out.
	json Ask(Surface &surface, const std::string &method, const json &parameters = json::object()) {
		const json request{
			{"jsonrpc", "2.0"},
			{"id", 1},
			{"method", method},
			{"params", parameters},
		};

		const std::string reply = surface.Answer(request.dump());
		INFO(method << " -> " << reply);
		REQUIRE_FALSE(reply.empty());
		return json::parse(reply);
	}

	// A tool's payload, parsed back out of the text block it travels in.
	//
	// **Text rather than structured content is the surface's own decision** -
	// see `Surface.cpp` - so a test reading a result has to undo it, and this is
	// the one place that knows how.
	json Called(Surface &surface, const std::string &tool, const json &arguments, bool &failed) {
		const json reply = Ask(surface, "tools/call", json{{"name", tool}, {"arguments", arguments}});

		REQUIRE(reply.contains("result"));
		const json &result = reply["result"];

		failed = result.value("isError", false);
		REQUIRE(result.contains("content"));
		REQUIRE(result["content"].is_array());
		REQUIRE_FALSE(result["content"].empty());

		return json::parse(result["content"][0]["text"].get<std::string>(), nullptr, false);
	}

	json Called(Surface &surface, const std::string &tool, const json &arguments) {
		bool failed = false;
		const json payload = Called(surface, tool, arguments, failed);
		INFO(tool << " refused: " << payload.dump());
		REQUIRE_FALSE(failed);
		return payload;
	}

	// A universe with one named world, which is what every tool defaults to.
	WorldId MakeWorld(Universe &universe, const char *name) {
		WorldSettings settings;
		settings.Name = Name(name);
		return universe.Create(settings);
	}

	void EnableUniverse(Surface &surface, Universe &universe, bool writable = true) {
		engine::control::test::Install(
			surface, std::array{engine::control::test::Universe(universe, writable)}
		);
	}

	const json *Named(const json &values, const char *name) {
		for (const json &value : values) {
			if (value.value("name", "") == name) {
				return &value;
			}
		}
		return nullptr;
	}

	json CaptureBundleOptions(json channels = json::array({"rgb_linear_hdr"})) {
		return {
			{"schema_version", "data-scene-options/v1"},
			{"channels", std::move(channels)},
			{"camera_id", "current_view"},
			{"pipeline", "Default PBR"},
			{"capture_node", "data-capture"},
			{"view_slot", 3u},
			{"temporal_history", "preserve"},
			{"storage_profile", "lossless"},
			{"output", "raw_planes"},
			{"include_scene_data", false},
			{"include_exact_masks", false},
			{"coordinate_space", "world_camera_image"},
			{"noise_mode", "none"},
			{"noise_seed", 0u},
			{"noise_sigma", 0.0},
		};
	}

	engine::script::DataCaptureBridgeHookCapability ObservationHook(const char *name, const char *channel) {
		return {
			.Name = name,
			.SchemaVersion = 1,
			.NodeKind = "capture",
			.Required = true,
			.Channels = {channel},
			.Access = "observation",
			.MutatedFields = {},
		};
	}

	class FakeCapture final : public engine::script::DataCaptureBridge {
	  public:
		engine::script::DataCaptureBridgeCapabilities Capabilities() const override {
			return {
				.Available = true,
				.Channels =
					{"rgb_linear_hdr",
					 "linear_depth",
					 "shading_normal",
					 "pbr_albedo",
					 "pbr_material",
					 "pbr_emissive",
					 "pbr_specular",
					 "pbr_transmission",
					 "mesh_uv",
					 "ambient_occlusion",
					 "object_ids",
					 "semantic_ids",
					 "part_ids",
					 "first_surface_validity",
					 "local_light_contribution",
					 "local_light_shadow_visibility"},
				.StorageProfiles = {"lossless", "training_compact"},
				.TrainingCompactLimitations = {"linear_depth=float32_to_float16_le"},
				.NoiseLimitations = {"gaussian=rgb_linear_hdr_only"},
				.HookRecords =
					{
						ObservationHook("data_capture.rgb_linear_hdr", "rgb_linear_hdr"),
						ObservationHook("data_capture.linear_depth", "linear_depth"),
						ObservationHook("data_capture.shading_normal", "shading_normal"),
						ObservationHook("data_capture.pbr_albedo", "pbr_albedo"),
						ObservationHook("data_capture.pbr_material", "pbr_material"),
						ObservationHook("data_capture.pbr_emissive", "pbr_emissive"),
						ObservationHook("data_capture.pbr_specular", "pbr_specular"),
						ObservationHook("data_capture.pbr_transmission", "pbr_transmission"),
						ObservationHook("data_capture.mesh_uv", "mesh_uv"),
						ObservationHook("data_capture.ambient_occlusion", "ambient_occlusion"),
						ObservationHook("data_capture.object_ids", "object_ids"),
						ObservationHook("data_capture.semantic_ids", "semantic_ids"),
						ObservationHook("data_capture.part_ids", "part_ids"),
						ObservationHook("data_capture.first_surface_validity", "first_surface_validity"),
					},
				.MaximumHooks = 18,
				.MaximumConnections = 6,
				.MaximumBatches = 6,
				.MaximumCaptureTickets = 6,
				.MaximumReadbackNodes = 11,
				.MaximumRetainedBytes = 64u * 1024u * 1024u,
				.MaximumPendingPumps = 600,
				.NamedCameraSelection = NamedCameraSelection,
				.MaximumCameraIdBytes = 256,
				.Detail = "ready"
			};
		}
		bool Queue(
			std::string_view instance,
			const engine::script::DataCaptureBridgeRequest &request,
			uint64_t &ticket,
			std::string &
		) override {
			Instance = instance;
			Snapshot = request.SnapshotId;
			Pipeline = request.Pipeline;
			CaptureNode = request.CaptureNode;
			CameraId = request.CameraId;
			ViewSlot = request.ViewSlot;
			Channels = request.Channels;
			PackedPlanes = request.PackedPlanes;
			LocalLightIds = request.LocalLightIds;
			IncludeSceneData = request.IncludeSceneData;
			StorageProfile = request.StorageProfile;
			NoiseMode = request.NoiseMode;
			NoiseSeed = request.NoiseSeed;
			NoiseSigma = request.NoiseSigma;
			ticket = 1;
			Queued = true;
			++QueueCount;
			return true;
		}
		bool Poll(
			std::string_view instance,
			uint64_t ticket,
			engine::script::DataCaptureBridgePoll &poll,
			std::string &detail
		) override {
			if (!Queued || instance != Instance || ticket != 1) {
				detail = "unknown ticket";
				return false;
			}
			poll.Status = "ready";
			poll.SnapshotId = Snapshot;
			poll.Profile.SourceBytes = 7;
			poll.Profile.RetainedBytes = 7;
			poll.Profile.ReadbackBytes = 7;
			poll.Profile.TransferBytes = 3;
			poll.Profile.SourceOperations = 2;
			poll.Profile.RetainedOperations = 2;
			poll.Profile.ReadbackOperations = 2;
			poll.Profile.TransferOperations = 1;
			poll.Profile.CpuReadbackNanoseconds = 11;
			poll.Profile.CpuFinalizationNanoseconds = 13;
			poll.Profile.FinalizationBytesPerSecond = 538461538.0;
			poll.Profile.HostReadbackReservedCapacityBytes = 12;
			poll.Profile.DeviceReadbackStagingReservedCapacityBytes = 16;
			poll.HasCamera = true;
			poll.CropLeft = 0.125;
			poll.CropTop = 0.25;
			poll.CropWidth = 0.5;
			poll.CropHeight = 0.75;
			poll.Planes = {
				{.Channel = "rgb_linear_hdr",
				 .Status = "ready",
				 .Resource = "capture/1/rgb_linear_hdr",
				 .SourceResource = "colour",
				 .HashAlgorithm = "blake3-256",
				 .Hash = "abcd",
				 .Width = 2,
				 .Height = 1,
				 .RowStride = 6,
				 .ByteSize = 6,
				 .Scalar = "float16",
				 .SourceScalar = "float16",
				 .SourceHash = "abcd",
				 .SourceRowStride = 6,
				 .SourceByteSize = 6,

				 .SourceEncoding = {},

				 .SourceColourSpace = {},

				 .SourceOrigin = {},

				 .SourcePacking = {},

				 .SourceProvenance = {},
				 .ValueClassification = "not_inspected",
				 .Encoding = "ieee754_binary16_le",
				 .MaximumAbsoluteError = {},
				 .ColourSpace = "linear",
				 .Origin = "top_left",
				 .Packing = {},
				 .Provenance = {},
				 .AmbientOcclusion = {},
				 .Noise =
					 engine::script::DataCaptureBridgeNoise{
						 .Mode = "gaussian",
						 .Algorithm = "xorshift64star_clt12_q17/v2",
						 .Seed = 17,
						 .Sigma = .25,
						 .SigmaQuantization = "binary64_to_q24_round_to_nearest_ties_to_even/v1",
						 .EffectiveSigmaQ24 = 4194304,
						 .EffectiveSigma = .25,
						 .SeedStatePolicy = "zero_maps_to_0x9e3779b97f4a7c15_else_direct/v1",
						 .Order = "after_storage_profile/v1",
						 .ClampPolicy = "finite_rgb_clamped_to_binary16_range[-65504,65504]",
						 .AlphaPolicy = "preserve_exact_binary16",
						 .ValueClassification = "finite",
						 .MaximumAbsoluteError = .25,
					 },
				 .PreviousCameraMotionFrame = std::nullopt,
				 .Packed = {},
				 .Resampling = {}},
				{.Channel = "ambient_occlusion",
				 .Status = "ready",
				 .Resource = "capture/1/ambient_occlusion",
				 .SourceResource = "occlusion",
				 .HashAlgorithm = "blake3-256",
				 .Hash = "efgh",
				 .Width = 1,
				 .Height = 1,
				 .RowStride = 1,
				 .ByteSize = 1,
				 .Scalar = "unorm8",
				 .SourceScalar = "unorm8",
				 .SourceHash = "efgh",
				 .SourceRowStride = 1,
				 .SourceByteSize = 1,

				 .SourceEncoding = {},

				 .SourceColourSpace = {},

				 .SourceOrigin = {},

				 .SourcePacking = {},

				 .SourceProvenance = {},
				 .ValueClassification = "not_inspected",
				 .Encoding = "unorm8",
				 .MaximumAbsoluteError = {},
				 .ColourSpace = "not_applicable",
				 .Origin = "top_left",
				 .Packing = "unorm8",
				 .Provenance = "ssao_estimator_visibility_factor_not_ground_truth",
				 .AmbientOcclusion =
					 engine::script::DataCaptureBridgeAmbientOcclusion{
						 .SourceState = "estimated",
						 .ProducerFrame = 9,
						 .Enabled = true,
						 .SampleCount = 12,
						 .RadiusWorldUnits = 0.65,
						 .Denoiser = "none",
						 .TemporalHistory = "none",
						 .BackgroundValue = 1.0,
						 .BackgroundClassification = "unavailable"
					 },
				 .Noise = {},
				 .PreviousCameraMotionFrame = std::nullopt,
				 .Packed = {},
				 .Resampling = {}}
			};
			if (UnavailableAmbientOcclusion)
				poll.Planes[1].AmbientOcclusion = engine::script::DataCaptureBridgeAmbientOcclusion{
					.SourceState = "unavailable",
					.ProducerFrame = std::nullopt,
					.Enabled = std::nullopt,
					.SampleCount = std::nullopt,
					.RadiusWorldUnits = std::nullopt,
					.Denoiser = std::nullopt,
					.TemporalHistory = std::nullopt,
					.BackgroundValue = std::nullopt,
					.BackgroundClassification = "unavailable"
				};
			if (IncludeSceneData) {
				engine::script::ScriptValue scene(engine::script::ValueTag::Map);
				scene.Entries = {{"status", engine::script::ScriptValue(engine::script::ValueTag::String)}};
				scene.Entries.front().second.Text = "ok";
				poll.SceneSidecar = engine::script::DataCaptureBridgeSceneSidecar{
					.SnapshotId = Snapshot,
					.Tick = 4,
					.WorldEpoch = 2,
					.WorldVersion = 8,
					.StorageProfile = StorageProfile.empty() ? "lossless" : StorageProfile,
					.Scene = std::move(scene),
				};
			}
			detail = "capture diagnostics remain visible to poll clients";
			return true;
		}
		bool ReadPlane(
			std::string_view instance,
			uint64_t ticket,
			std::string_view resource,
			size_t offset,
			size_t maximum,
			std::vector<std::byte> &bytes,
			std::string &detail
		) override {
			if (!Queued || instance != Instance || ticket != 1 || resource != "capture/1/rgb_linear_hdr" ||
				offset > 3) {
				detail = "unknown resource";
				return false;
			}
			const std::array raw{std::byte{1}, std::byte{2}, std::byte{3}};
			const size_t count = std::min(maximum, raw.size() - offset);
			bytes.assign(
				raw.begin() + static_cast<ptrdiff_t>(offset),
				raw.begin() + static_cast<ptrdiff_t>(offset + count)
			);
			return true;
		}
		bool Release(std::string_view instance, uint64_t ticket, std::string &detail) override {
			if (!Queued || instance != Instance || ticket != 1) {
				detail = "unknown ticket";
				return false;
			}
			Queued = false;
			return true;
		}
		void Cancel(std::string_view, uint64_t) override {}
		bool QueueViewCameraMutation(
			std::string_view instance,
			const engine::script::ViewCameraMutationRequest &request,
			uint64_t &ticket,
			std::string &
		) override {
			MutationQueued = instance == request.InstanceId;
			ticket = 2;
			return MutationQueued;
		}
		void CancelViewCameraMutation(std::string_view, uint64_t ticket) override {
			MutationCancelled = ticket == 2;
		}
		const std::vector<std::string> &RequestedChannels() const {
			return Channels;
		}
		const std::string &RequestedPipeline() const {
			return Pipeline;
		}
		const std::string &RequestedCaptureNode() const {
			return CaptureNode;
		}
		uint64_t RequestedViewSlot() const {
			return ViewSlot;
		}
		const std::string &RequestedCameraId() const {
			return CameraId;
		}
		const std::vector<engine::script::DataCaptureBridgePackedPlane> &RequestedPackedPlanes() const {
			return PackedPlanes;
		}
		const std::vector<std::string> &RequestedLocalLightIds() const {
			return LocalLightIds;
		}
		void UseUnavailableAmbientOcclusion() {
			UnavailableAmbientOcclusion = true;
		}
		bool MutationQueued = false;
		bool MutationCancelled = false;
		bool IncludeSceneData = false;
		std::string StorageProfile;
		std::string NoiseMode;
		uint64_t NoiseSeed = 0;
		double NoiseSigma = 0.0;
		uint32_t QueueCount = 0;
		bool NamedCameraSelection = true;

	  private:
		std::string Instance;
		std::string Snapshot;
		std::string Pipeline;
		std::string CaptureNode;
		std::string CameraId;
		std::vector<std::string> Channels;
		std::vector<std::string> LocalLightIds;
		std::vector<engine::script::DataCaptureBridgePackedPlane> PackedPlanes;
		uint64_t ViewSlot = 0;
		bool Queued = false;
		bool UnavailableAmbientOcclusion = false;
	};
}

// --- the protocol -------------------------------------------------------------

TEST_CASE("the handshake reports the program and its tools", "[control]") {
	Universe universe;
	MakeWorld(universe, "control-handshake");

	Surface surface("test", "a suite");
	EnableUniverse(surface, universe);

	const json opened = Ask(surface, "initialize");
	REQUIRE(opened.contains("result"));
	CHECK(opened["result"].contains("protocolVersion"));

	// **A notification gets nothing at all**, which is JSON-RPC's rule and is
	// the one part of the handshake a server can get wrong without any client
	// complaining until it hangs.
	CHECK(surface.Answer(R"({"jsonrpc":"2.0","method":"notifications/initialized"})").empty());

	const json listed = Ask(surface, "tools/list");
	REQUIRE(listed["result"].contains("tools"));
	CHECK(listed["result"]["tools"].size() == surface.Count());

	// Every listed tool is callable and every callable tool is listed - one
	// table read twice is the whole reason this is a registry.
	CHECK(surface.Registered().size() == surface.Count());
	for (const Tool &tool : surface.Registered()) {
		CHECK_FALSE(tool.Name.empty());
		CHECK_FALSE(tool.Description.empty());
		CHECK(static_cast<bool>(tool.Call));
	}
}

TEST_CASE("an unknown tool is a refusal rather than a protocol error", "[control]") {
	Universe universe;
	MakeWorld(universe, "control-unknown");

	Surface surface("test", "a suite");
	EnableUniverse(surface, universe);

	bool failed = false;
	Called(surface, "no_such_tool", json::object(), failed);

	// MCP draws that line deliberately: a transport error is for a malformed
	// call, and a tool that refused is something a model reads and reacts to.
	CHECK(failed);
}

TEST_CASE("a refused tool retains its structured recovery payload", "[control]") {
	Surface surface("test", "a suite");
	RegisterCustomFeature(surface, "guarded-write", [](Surface &owner) {
		owner.Add(
			Tool{
				"guarded_write",
				"Refuses a stale write with the current versions.",
				nullptr,
				[](const json &, std::string &failure) {
					failure = "version_conflict";
					return json{{"status", "version_conflict"}, {"current_versions", json{{"scene", 7}}}};
				},
			}
		);
	});

	bool failed = false;
	const json reply = Called(surface, "guarded_write", json::object(), failed);
	CHECK(failed);
	CHECK(reply["error"] == "version_conflict");
	CHECK(reply["status"] == "version_conflict");
	CHECK(reply["current_versions"]["scene"] == 7);
}

TEST_CASE("discovery reads each surface's installed capture readiness", "[control][discovery]") {
	Surface supported("supported", "a suite");
	supported.SetDataCaptureAvailabilityProvider([] {
		return engine::control::DataCaptureAvailability{
			.Available = true,
			.Channels = {"rgb_linear_hdr", "linear_depth"},
			.Detail = "renderer readback is ready",
		};
	});
	engine::control::test::Install(supported, std::array{engine::control::test::Discovery()});

	const json available =
		Called(supported, "negotiate", json{{"requested_channels", {"rgb_linear_hdr", "shading_normal"}}});
	CHECK(available["requested_channels"][0]["supported"]);
	CHECK_FALSE(available["requested_channels"][1]["supported"]);
	CHECK(available["offscreen_gpu"]["supported"]);
	const json *captureLimits = Named(available["limits"], "channels");
	REQUIRE(captureLimits != nullptr);
	CHECK((*captureLimits)["maximum"] == 12);

	Surface unavailable("unavailable", "a suite");
	unavailable.SetDataCaptureAvailabilityProvider([] {
		return engine::control::DataCaptureAvailability{
			.Available = false,
			.Channels = {},
			.Detail = "renderer is not ready",
		};
	});
	engine::control::test::Install(unavailable, std::array{engine::control::test::Discovery()});
	const json absent = Called(unavailable, "negotiate", json{{"requested_channels", {"rgb_linear_hdr"}}});
	CHECK_FALSE(absent["requested_channels"][0]["supported"]);
	CHECK(absent["requested_channels"][0]["reason"] == "renderer is not ready");
	CHECK_FALSE(absent["offscreen_gpu"]["supported"]);
}

TEST_CASE("capture tools retain metadata and return bounded base64 resources", "[control][data-capture]") {
	Universe universe;
	MakeWorld(universe, "capture-world");
	engine::world::DataFactorySession session(universe);
	auto bridge = std::make_shared<FakeCapture>();
	Surface surface("test", "a suite");
	engine::control::test::Install(surface, std::array{engine::control::test::DataCapture(session, bridge)});
	const auto current = session.Inspect("capture-world");
	const json mutation = Called(
		surface,
		"submit_view_camera_mutation",
		json{
			{"instance_id", "capture-world"},
			{"snapshot_id", "snapshot-1"},
			{"pipeline", "default_pbr"},
			{"pipeline_revision", 1},
			{"view_slot", 0},
			{"camera", {{"field_of_view_radians", 0.9}, {"near_plane", 0.2}, {"far_plane", 200.0}}}
		}
	);
	CHECK(mutation["status"] == "queued");
	CHECK(bridge->MutationQueued);
	CHECK(
		Called(
			surface, "cancel_view_camera_mutation", json{{"instance_id", "capture-world"}, {"ticket", 2}}
		)["status"] == "cancellation_requested"
	);
	CHECK(bridge->MutationCancelled);
	const json capture = Called(
		surface,
		"capture",
		json{
			{"instance_id", "capture-world"},
			{"snapshot_id", "snapshot-1"},
			{"pipeline", "default_pbr"},
			{"capture_node", "capture"},
			{"view_slot", 0},
			{"channels",
			 {"rgb_linear_hdr",
			  "linear_depth",
			  "shading_normal",
			  "pbr_albedo",
			  "pbr_material",
			  "pbr_emissive",
			  "ambient_occlusion",
			  "object_ids",
			  "semantic_ids",
			  "part_ids"}},
			{"packed_planes",
			 json::array(
				 {{{"name", "depth_ao_roughness"},
				   {"components",
					{{{"source_channel", "linear_depth"}, {"source_component", 0}},
					 {{"source_channel", "ambient_occlusion"}, {"source_component", 0}},
					 {{"source_channel", "pbr_material"}, {"source_component", 0}},
					 {{"source_channel", "pbr_material"}, {"source_component", 2}}}}}}
			 )},
			{"temporal_history", "preserve"},
			{"operation_id", "capture-1"},
			{"expected_tick", current.Clock.Tick},
			{"expected_world_epoch", current.WorldEpoch},
			{"expected_world_version", current.WorldVersion}
		}
	);
	CHECK(capture["status"] == "queued");
	REQUIRE(bridge->RequestedPackedPlanes().size() == 1);
	CHECK(bridge->RequestedPackedPlanes().front().Name == "depth_ao_roughness");
	CHECK(bridge->RequestedPackedPlanes().front().Components[2].SourceChannel == "pbr_material");
	CHECK(
		bridge->RequestedChannels() == std::vector<std::string>{
										   "rgb_linear_hdr",
										   "linear_depth",
										   "shading_normal",
										   "pbr_albedo",
										   "pbr_material",
										   "pbr_emissive",
										   "ambient_occlusion",
										   "object_ids",
										   "semantic_ids",
										   "part_ids"
									   }
	);
	json localLightCapture = {
		{"instance_id", "capture-world"},
		{"snapshot_id", "snapshot-1"},
		{"pipeline", "default_pbr"},
		{"capture_node", "capture"},
		{"view_slot", 0},
		{"channels", json::array({"local_light_contribution"})},
		{"local_light_ids", json::array({"light/key", "light/fill"})},
		{"temporal_history", "preserve"},
		{"operation_id", "capture-local-lights"},
		{"expected_tick", current.Clock.Tick},
		{"expected_world_epoch", current.WorldEpoch},
		{"expected_world_version", current.WorldVersion},
	};
	CHECK(Called(surface, "capture", localLightCapture)["status"] == "queued");
	CHECK(bridge->RequestedChannels() == std::vector<std::string>{"local_light_contribution"});
	CHECK(bridge->RequestedLocalLightIds() == std::vector<std::string>{"light/key", "light/fill"});
	json localShadowVisibilityCapture = localLightCapture;
	localShadowVisibilityCapture["operation_id"] = "capture-local-shadow-visibility";
	localShadowVisibilityCapture["channels"] = json::array({"local_light_shadow_visibility"});
	CHECK(Called(surface, "capture", localShadowVisibilityCapture)["status"] == "queued");
	CHECK(bridge->RequestedChannels() == std::vector<std::string>{"local_light_shadow_visibility"});
	CHECK(bridge->RequestedLocalLightIds() == std::vector<std::string>{"light/key", "light/fill"});
	bool localLightFailed = false;
	json missingLocalLightIds = localLightCapture;
	missingLocalLightIds["operation_id"] = "capture-local-lights-missing";
	missingLocalLightIds.erase("local_light_ids");
	const json missingLocalLightReply = Called(surface, "capture", missingLocalLightIds, localLightFailed);
	CHECK(localLightFailed);
	CHECK(
		missingLocalLightReply["error"] ==
		"validation_failed: local_light_ids must accompany a local-light capture channel"
	);
	json duplicateLocalLightIds = localLightCapture;
	duplicateLocalLightIds["operation_id"] = "capture-local-lights-duplicate";
	duplicateLocalLightIds["local_light_ids"] = json::array({"light/key", "light/key"});
	const json duplicateLocalLightReply =
		Called(surface, "capture", duplicateLocalLightIds, localLightFailed);
	CHECK(localLightFailed);
	CHECK(duplicateLocalLightReply["error"] == "validation_failed: local_light_ids must be unique");
	const json poll = Called(surface, "poll_capture", json{{"instance_id", "capture-world"}, {"ticket", 1}});
	CHECK(poll["detail"] == "capture diagnostics remain visible to poll clients");
	CHECK(poll["planes"][0]["digest"] == "abcd");
	CHECK(poll["planes"][0]["hash_algorithm"] == "blake3-256");
	CHECK(poll["planes"][0]["shape"] == json::array({1, 2, 4}));
	CHECK(poll["planes"][0]["snapshot_id"] == "snapshot-1");
	CHECK(poll["planes"][0]["dtype"] == "float16");
	CHECK(poll["planes"][0]["ambient_occlusion"].is_null());
	CHECK(poll["planes"][1]["channel"] == "ambient_occlusion");
	CHECK(poll["planes"][1]["shape"] == json::array({1, 1}));
	CHECK(poll["planes"][1]["dtype"] == "unorm8");
	CHECK(poll["planes"][1]["packing"] == "unorm8");
	CHECK(poll["planes"][1]["colour_space"] == "not_applicable");
	CHECK(poll["planes"][1]["origin"] == "top_left");
	CHECK(poll["planes"][1]["provenance"] == "ssao_estimator_visibility_factor_not_ground_truth");
	const json &ambient = poll["planes"][1]["ambient_occlusion"];
	CHECK(ambient["schema_version"] == "ssao-provenance/v1");
	CHECK(ambient["source_state"] == "estimated");
	CHECK(ambient["producer_frame"] == 9);
	CHECK(ambient["enabled"] == true);
	CHECK(ambient["sample_count"] == 12);
	CHECK(ambient["radius_world_units"] == 0.65);
	CHECK(ambient["denoiser"] == "none");
	CHECK(ambient["temporal_history"] == "none");
	CHECK(ambient["background_value"] == 1.0);
	CHECK(ambient["background_classification"] == "unavailable");
	bridge->UseUnavailableAmbientOcclusion();
	const json unavailablePoll =
		Called(surface, "poll_capture", json{{"instance_id", "capture-world"}, {"ticket", 1}});
	const json &unavailableAmbient = unavailablePoll["planes"][1]["ambient_occlusion"];
	CHECK(unavailableAmbient["schema_version"] == "ssao-provenance/v1");
	CHECK(unavailableAmbient["source_state"] == "unavailable");
	CHECK(unavailableAmbient["producer_frame"].is_null());
	CHECK(unavailableAmbient["enabled"].is_null());
	CHECK(unavailableAmbient["sample_count"].is_null());
	CHECK(unavailableAmbient["radius_world_units"].is_null());
	CHECK(unavailableAmbient["denoiser"].is_null());
	CHECK(unavailableAmbient["temporal_history"].is_null());
	CHECK(unavailableAmbient["background_value"].is_null());
	CHECK(unavailableAmbient["background_classification"] == "unavailable");
	CHECK(poll["camera"]["crop"] == json::array({0.125, 0.25, 0.5, 0.75}));
	CHECK(poll["camera"]["crop_convention"] == "normalized_full_view_left_top_width_height");
	CHECK_FALSE(poll["camera"]["lens_distortion_available"]);
	CHECK(poll["camera"]["lens_distortion_reason"] == "unavailable");
	CHECK_FALSE(poll["camera"]["jitter_available"]);
	CHECK(poll["camera"]["jitter_policy"] == "unavailable");
	const json &profile = poll["profile"];
	CHECK(profile["source_bytes"] == 7);
	CHECK(profile["retained_bytes"] == 7);
	CHECK(profile["readback_bytes"] == 7);
	CHECK(profile["transfer_bytes"] == 3);
	CHECK(profile["source_operations"] == 2);
	CHECK(profile["retained_operations"] == 2);
	CHECK(profile["readback_operations"] == 2);
	CHECK(profile["transfer_operations"] == 1);
	CHECK(profile["cpu_readback_nanoseconds"] == 11);
	CHECK(profile["cpu_finalization_nanoseconds"] == 13);
	CHECK(profile["finalization_bytes_per_second"] == 538461538.0);
	CHECK(profile["gpu_nanoseconds"].is_null());
	CHECK(profile["gpu_timing_reason"] == "unavailable/no_completed_gpu_timestamp");
	CHECK(profile["host_readback_reserved_capacity_bytes"] == 12);
	CHECK(profile["device_readback_staging_reserved_capacity_bytes"] == 16);
	CHECK(profile["allocation_bytes"].is_null());
	CHECK(profile["peak_allocation_bytes"].is_null());
	CHECK(profile["allocation_reason"] == "unavailable/no_capture_allocator_counter");
	const json bytes = Called(
		surface,
		"get_resource",
		json{
			{"id", "capture/1/rgb_linear_hdr"},
			{"options", {{"instance_id", "capture-world"}, {"ticket", 1}, {"offset", 0}, {"max_bytes", 3}}}
		}
	);
	CHECK(bytes["encoding"] == "base64");
	CHECK(bytes["data"] == "AQID");
	const json saved = Called(
		surface,
		"save_resource",
		json{
			{"id", "capture/1/rgb_linear_hdr"}, {"options", {{"instance_id", "capture-world"}, {"ticket", 1}}}
		}
	);
	CHECK(saved["encoding"] == "file");
	CHECK(saved["byte_size"] == 3);
	const std::filesystem::path savedPath = saved["path"].get<std::string>();
	{
		std::ifstream savedFile(savedPath, std::ios::binary);
		const std::string savedBytes{
			std::istreambuf_iterator<char>(savedFile), std::istreambuf_iterator<char>()
		};
		CHECK(savedBytes == std::string("\x01\x02\x03", 3));
	}
	CHECK(
		Called(
			surface,
			"cancel_capture",
			json{{"instance_id", "capture-world"}, {"ticket", 1}, {"operation_id", "shared-action"}}
		)["status"] == "cancel_requested"
	);
	bool failed = false;
	const json conflict = Called(
		surface,
		"release_capture",
		json{{"instance_id", "capture-world"}, {"ticket", 1}, {"operation_id", "shared-action"}},
		failed
	);
	CHECK(failed);
	CHECK(conflict["error"].get<std::string>().starts_with("operation_id_conflict:"));
	CHECK(
		Called(
			surface,
			"release_capture",
			json{{"instance_id", "capture-world"}, {"ticket", 1}, {"operation_id", "release-1"}}
		)["status"] == "released"
	);
	// Releasing the ticket deletes what save_resource wrote for it, and the
	// directories above it once nothing else is in them.
	CHECK_FALSE(std::filesystem::exists(savedPath));
	CHECK_FALSE(std::filesystem::exists(savedPath.parent_path().parent_path().parent_path()));
	bool overflowFailed = false;
	const json overflow = Called(
		surface,
		"capture",
		json{
			{"instance_id", "capture-world"},
			{"snapshot_id", "snapshot-1"},
			{"pipeline", "default_pbr"},
			{"capture_node", "capture"},
			{"view_slot", 0},
			{"channels",
			 {"rgb_linear_hdr",
			  "linear_depth",
			  "shading_normal",
			  "pbr_albedo",
			  "pbr_material",
			  "pbr_emissive",
			  "ambient_occlusion",
			  "object_ids",
			  "semantic_ids",
			  "part_ids",
			  "second_surface_depth",
			  "second_surface_validity",
			  "first_surface_validity",
			  "optical_flow",
			  "motion_vectors",
			  "packed_gpu"}},
			{"temporal_history", "preserve"},
			{"operation_id", "capture-14"},
			{"expected_tick", current.Clock.Tick},
			{"expected_world_epoch", current.WorldEpoch},
			{"expected_world_version", current.WorldVersion}
		},
		overflowFailed
	);
	CHECK(overflowFailed);
	CHECK(overflow["error"] == "validation_failed: channels must contain 1 to 15 names");
}

TEST_CASE(
	"capture_bundle validates and queues the data-scene-options base profile", "[control][data-capture]"
) {
	Universe universe;
	MakeWorld(universe, "capture-bundle-world");
	engine::world::DataFactorySession session(universe);
	auto bridge = std::make_shared<FakeCapture>();
	Surface surface("test", "a suite");
	engine::control::test::Install(surface, std::array{engine::control::test::DataCapture(session, bridge)});
	const auto current = session.Inspect("capture-bundle-world");
	auto request = [&](std::string operation, json options = CaptureBundleOptions()) {
		return json{
			{"instance_id", "capture-bundle-world"},
			{"snapshot_id", "snapshot-bundle"},
			{"options", std::move(options)},
			{"operation_id", std::move(operation)},
			{"expected_tick", current.Clock.Tick},
			{"expected_world_epoch", current.WorldEpoch},
			{"expected_world_version", current.WorldVersion},
		};
	};

	const json valid = request(
		"bundle-valid",
		CaptureBundleOptions(
			json::array(
				{"rgb_linear_hdr",
				 "first_surface_validity",
				 "second_surface_depth",
				 "second_surface_validity"}
			)
		)
	);
	const json queued = Called(surface, "capture_bundle", valid);
	CHECK(queued["status"] == "queued");
	CHECK(bridge->RequestedPipeline() == "Default PBR");
	CHECK(bridge->RequestedCaptureNode() == "data-capture");
	CHECK(bridge->RequestedViewSlot() == 3);
	CHECK(bridge->RequestedCameraId() == "current_view");
	json compact = valid;
	compact["operation_id"] = "bundle-training-compact";
	compact["options"]["storage_profile"] = "training_compact";
	CHECK(Called(surface, "capture_bundle", compact)["status"] == "queued");
	CHECK(bridge->StorageProfile == "training_compact");
	json noisy = valid;
	noisy["operation_id"] = "bundle-gaussian";
	noisy["options"]["noise_mode"] = "gaussian";
	noisy["options"]["noise_seed"] = 17u;
	noisy["options"]["noise_sigma"] = .25;
	const json noisyQueued = Called(surface, "capture_bundle", noisy);
	CHECK(noisyQueued["status"] == "queued");
	CHECK(bridge->NoiseMode == "gaussian");
	CHECK(bridge->NoiseSeed == 17);
	CHECK(bridge->NoiseSigma == .25);
	CHECK(Called(surface, "capture_bundle", noisy) == noisyQueued);
	CHECK(bridge->QueueCount == 3);
	json namedCamera = valid;
	namedCamera["operation_id"] = "bundle-named-camera";
	namedCamera["options"]["camera_id"] = "camera/fixture";
	CHECK(Called(surface, "capture_bundle", namedCamera)["status"] == "queued");
	CHECK(bridge->RequestedCameraId() == "camera/fixture");
	bridge->NamedCameraSelection = false;
	json unsupportedCamera = valid;
	unsupportedCamera["operation_id"] = "bundle-camera-unsupported";
	unsupportedCamera["options"]["camera_id"] = "camera/unsupported";
	bool namedCameraFailed = false;
	const json unsupportedCameraReply =
		Called(surface, "capture_bundle", unsupportedCamera, namedCameraFailed);
	CHECK(namedCameraFailed);
	CHECK(unsupportedCameraReply["error"] == "capability_unsupported: named camera selection is unavailable");
	CHECK(
		bridge->RequestedChannels() ==
		std::vector<std::string>{
			"rgb_linear_hdr", "first_surface_validity", "second_surface_depth", "second_surface_validity"
		}
	);
	CHECK(Called(surface, "capture_bundle", valid) == queued);
	CHECK(bridge->QueueCount == 4);
	const json withoutSidecar =
		Called(surface, "poll_capture", {{"instance_id", "capture-bundle-world"}, {"ticket", 1}});
	CHECK(withoutSidecar["scene_sidecar"].is_null());
	CHECK(withoutSidecar["planes"][0]["noise"]["algorithm"] == "xorshift64star_clt12_q17/v2");
	CHECK(
		withoutSidecar["planes"][0]["noise"]["sigma_quantization"] ==
		"binary64_to_q24_round_to_nearest_ties_to_even/v1"
	);
	CHECK(withoutSidecar["planes"][0]["noise"]["effective_sigma_q24"] == 4194304);
	CHECK(withoutSidecar["planes"][0]["noise"]["effective_sigma"] == .25);
	CHECK(
		withoutSidecar["planes"][0]["noise"]["seed_state_policy"] ==
		"zero_maps_to_0x9e3779b97f4a7c15_else_direct/v1"
	);
	CHECK(withoutSidecar["planes"][0]["noise"]["alpha_policy"] == "preserve_exact_binary16");

	bool failed = false;
	json conflict = valid;
	conflict["options"]["pipeline"] = "Other";
	Called(surface, "capture_bundle", conflict, failed);
	CHECK(failed);

	json stale = request("bundle-stale");
	stale["expected_tick"] = current.Clock.Tick + 1;
	const json staleReply = Called(surface, "capture_bundle", stale, failed);
	CHECK(failed);
	CHECK(staleReply["current_tick"] == current.Clock.Tick);
	CHECK(Called(surface, "capture_bundle", stale, failed) == staleReply);
	CHECK(failed);
	CHECK(bridge->QueueCount == 4);

	json malformed = request("bundle-unknown");
	malformed["options"]["unknown"] = true;
	Called(surface, "capture_bundle", malformed, failed);
	CHECK(failed);
	CHECK(malformed["options"]["pipeline"] == "Default PBR");
	json oversized = request("bundle-oversized");
	oversized["options"]["pipeline"] = std::string(257, 'p');
	Called(surface, "capture_bundle", oversized, failed);
	CHECK(failed);
	json maximumSlot = request("bundle-maximum-slot");
	maximumSlot["options"]["view_slot"] = std::numeric_limits<uint32_t>::max();
	Called(surface, "capture_bundle", maximumSlot);
	CHECK(bridge->RequestedViewSlot() == std::numeric_limits<uint32_t>::max());
	json oversizedSlot = request("bundle-oversized-slot");
	oversizedSlot["options"]["view_slot"] = uint64_t{std::numeric_limits<uint32_t>::max()} + 1;
	const json oversizedSlotReply = Called(surface, "capture_bundle", oversizedSlot, failed);
	CHECK(failed);
	CHECK(oversizedSlotReply["error"] == "validation_failed: options.view_slot must fit uint32");
	json invalidNoiseSigma = request("bundle-invalid-noise-sigma");
	invalidNoiseSigma["options"]["noise_sigma"] = "not-a-number";
	const json invalidNoiseSigmaReply = Called(surface, "capture_bundle", invalidNoiseSigma, failed);
	CHECK(failed);
	CHECK(
		invalidNoiseSigmaReply["error"] ==
		"validation_failed: options.noise_sigma must be a finite number from 0 to 64"
	);
	json unsupported = request("bundle-noise");
	unsupported["options"]["noise_mode"] = "gaussian";
	unsupported["options"]["channels"] = json::array({"object_ids"});
	const json unsupportedReply = Called(surface, "capture_bundle", unsupported, failed);
	CHECK(failed);
	CHECK(unsupportedReply["error"].get<std::string>().starts_with("capability_unsupported:"));

	json duplicate =
		request("bundle-duplicate", CaptureBundleOptions(json::array({"rgb_linear_hdr", "rgb_linear_hdr"})));
	Called(surface, "capture_bundle", duplicate, failed);
	CHECK(failed);
	json unpaired = request("bundle-unpaired", CaptureBundleOptions(json::array({"second_surface_depth"})));
	Called(surface, "capture_bundle", unpaired, failed);
	CHECK(failed);
	json localLight =
		request("bundle-local-lights", CaptureBundleOptions(json::array({"local_light_contribution"})));
	localLight["options"]["local_light_ids"] = json::array({"light/key", "light/fill"});
	CHECK(Called(surface, "capture_bundle", localLight)["status"] == "queued");
	CHECK(bridge->RequestedChannels() == std::vector<std::string>{"local_light_contribution"});
	CHECK(bridge->RequestedLocalLightIds() == std::vector<std::string>{"light/key", "light/fill"});
	json localShadowVisibility = localLight;
	localShadowVisibility["operation_id"] = "bundle-local-shadow-visibility";
	localShadowVisibility["options"]["channels"] = json::array({"local_light_shadow_visibility"});
	CHECK(Called(surface, "capture_bundle", localShadowVisibility)["status"] == "queued");
	CHECK(bridge->RequestedChannels() == std::vector<std::string>{"local_light_shadow_visibility"});
	CHECK(bridge->RequestedLocalLightIds() == std::vector<std::string>{"light/key", "light/fill"});
	json localLightMissing = localLight;
	localLightMissing["operation_id"] = "bundle-local-lights-missing";
	localLightMissing["options"].erase("local_light_ids");
	const json localLightMissingReply = Called(surface, "capture_bundle", localLightMissing, failed);
	CHECK(failed);
	CHECK(
		localLightMissingReply["error"] ==
		"validation_failed: local_light_ids must accompany a local-light capture channel"
	);
	json localLightDuplicate = localLight;
	localLightDuplicate["operation_id"] = "bundle-local-lights-duplicate";
	localLightDuplicate["options"]["local_light_ids"] = json::array({"light/key", "light/key"});
	const json localLightDuplicateReply = Called(surface, "capture_bundle", localLightDuplicate, failed);
	CHECK(failed);
	CHECK(localLightDuplicateReply["error"] == "validation_failed: local_light_ids must be unique");
	json sidecar = request("bundle-sidecar");
	sidecar["options"]["include_scene_data"] = true;
	const json sidecarReply = Called(surface, "capture_bundle", sidecar);
	CHECK(sidecarReply["status"] == "queued");
	CHECK(bridge->IncludeSceneData);
	CHECK(Called(surface, "capture_bundle", sidecar) == sidecarReply);
	const json withSidecar =
		Called(surface, "poll_capture", {{"instance_id", "capture-bundle-world"}, {"ticket", 1}});
	CHECK(withSidecar["scene_sidecar"]["snapshot_id"] == "snapshot-bundle");
	CHECK(withSidecar["scene_sidecar"]["lifecycle"]["tick"] == 4);
	CHECK(withSidecar["scene_sidecar"]["scene"]["status"] == "ok");
}

TEST_CASE("data scene discovery reports capture hooks as stable records", "[control][data-capture]") {
	Universe universe;
	MakeWorld(universe, "capture-capabilities");
	auto bridge = std::make_shared<FakeCapture>();
	Surface surface("test", "a suite");
	engine::control::test::Install(surface, std::array{engine::control::test::DataScene(universe, bridge)});
	const json reply = Called(
		surface,
		"get_capture_channels",
		json{{"instance_id", "capture-capabilities"}, {"options", json::object()}}
	);
	CHECK(reply["status"] == "ok");
	CHECK(reply["schema_version"] == "data-capture-hooks/v1");
	REQUIRE(reply["hooks"].is_array());
	REQUIRE(reply["hooks"].size() == 14);
	const json &first = reply["hooks"][0];
	CHECK(first["name"] == "data_capture.rgb_linear_hdr");
	CHECK(first["schema_version"] == 1);
	CHECK(first["node_kind"] == "capture");
	CHECK(first["required"] == true);
	CHECK(first["channels"] == json::array({"rgb_linear_hdr"}));
	CHECK(reply["limits"]["maximum_hooks"] == 18);
	CHECK(reply["limits"]["maximum_connections"] == 6);
	CHECK(reply["limits"]["maximum_batches"] == 6);
	CHECK(reply["limits"]["maximum_readback_nodes"] == 11);
	CHECK(reply["limits"]["maximum_retained_bytes"] == 67'108'864);
	CHECK(reply["limits"]["maximum_pending_pumps"] == 600);
	CHECK(reply["limits"]["named_camera_selection"] == true);
	CHECK(reply["limits"]["maximum_camera_id_bytes"] == 256);
	CHECK(reply["storage_profiles"] == json::array({"lossless", "training_compact"}));
}

TEST_CASE("a later owned row cannot replace an earlier row", "[control]") {
	Surface surface("test", "a suite");

	RegisterCustomFeature(surface, "first", [](Surface &owner) {
		owner.Add(Tool{"thing", "first", nullptr, [](const json &, std::string &) { return json(1); }});
	});
	REQUIRE(surface.Count() == 1);

	CHECK_THROWS(RegisterCustomFeature(surface, "second", [](Surface &owner) {
		owner.Add(Tool{"thing", "second", nullptr, [](const json &, std::string &) { return json(2); }});
	}));
	CHECK(surface.Count() == 1);
	CHECK(surface.Registered().front().Description == "first");
	CHECK(Called(surface, "thing", json::object()) == 1);
}

TEST_CASE("named hooks refuse cross-owner rows and retain the first hook", "[control]") {
	Surface surface("test", "a suite");

	const std::array features{
		engine::control::test::Spec{
			"base",
			[](Surface &registry) {
				registry.Add(Tool{"thing", "shared feature", nullptr, [](const json &, std::string &) {
									  return 1;
								  }});
			},
		},
		engine::control::test::Custom("product", [](Surface &registry) {
			registry.Add(Tool{"thing", "product feature", nullptr, [](const json &, std::string &) {
								  return 2;
							  }});
		}),
	};

	CHECK_THROWS(engine::control::test::Install(surface, features));

	REQUIRE(surface.Count() == 1);
	CHECK(surface.Registered().front().Description == "shared feature");
	CHECK(Called(surface, "thing", json::object()) == 1);
}

TEST_CASE("omitted engine features publish none of their rows", "[control]") {
	Surface surface("test", "a suite");
	const std::array features{engine::control::test::Architecture()};

	engine::control::test::Install(surface, features);

	bool architecture = false;
	for (const Tool &tool : surface.Registered()) {
		architecture = architecture || tool.Name == "module_get";
		CHECK(tool.Name != "world_list");
		CHECK(tool.Name != "class_list");
		CHECK(tool.Name != "test_run");
	}
	CHECK(architecture);
}

TEST_CASE("class_list counts the classes returned after filtering", "[control]") {
	Surface surface("test", "a suite");
	engine::control::test::Install(surface, std::array{engine::control::test::Script()});

	const auto root = Classes::RegisterInstanceRoot();
	const std::string className = Unique("class-list");
	Classes::Register(className, root, {});

	const json listed = Called(surface, "class_list", json{{"derivedFrom", "Instance"}});
	REQUIRE(listed.contains("classes"));
	CHECK(listed["count"] == listed["classes"].size());
	REQUIRE(Named(listed["classes"], className.c_str()) != nullptr);
}

TEST_CASE("discovery reports the final callable registry and schema", "[control][discovery]") {
	Surface surface("test", "a suite");
	engine::control::test::Install(surface, std::array{engine::control::test::Discovery()});
	size_t calls = 0;

	// A product row can arrive after discovery is installed. Discovery reads the
	// registry at call time, so it describes that row instead of a snapshot from
	// installation before the product finished registering its vocabulary.
	RegisterCustomFeature(surface, "host-probes", [&calls](Surface &owner) {
		owner.Add(
			Tool{
				"host_probe",
				"A host-specific probe.",
				[] {
					return json{
						{"type", "object"}, {"properties", json{{"label", json{{"type", "string"}}}}}
					};
				},
				[&calls](const json &, std::string &) {
					calls++;
					return json::object();
				},
			}
		);
		owner.Add(
			Tool{
				"capture",
				"An unrelated host tool named capture.",
				nullptr,
				[&calls](const json &, std::string &) {
					calls++;
					return json::object();
				},
			}
		);
	});

	const json result = Called(surface, "negotiate", json::object());
	CHECK(result["engine_version"] == std::string(engine::core::Version()));
	const json *negotiate = Named(result["operations"], "negotiate");
	REQUIRE(negotiate != nullptr);
	CHECK((*negotiate)["input_schema"]["type"] == "object");
	const json *probe = Named(result["operations"], "host_probe");
	REQUIRE(probe != nullptr);
	CHECK((*probe)["input_schema"]["properties"]["label"]["type"] == "string");
	const json *capture = Named(result["operations"], "capture");
	REQUIRE(capture != nullptr);
	CHECK((*capture)["input_schema"]["type"] == "object");
	CHECK(Named(result["unsupported_operations"], "capture") == nullptr);
	CHECK(Called(surface, "negotiate", json::object()) == result);
	CHECK(calls == 0);
}

TEST_CASE("headless data factories omit presenter-only operations", "[control][data-factory]") {
	Universe universe;
	engine::world::DataFactorySession session(universe);
	Surface surface("headless", "a headless data factory");
	engine::control::test::Install(
		surface,
		std::array{
			engine::control::test::Discovery(),
			engine::control::test::DataFactory(session, {.RenderOnly = false}),
		}
	);

	const json listed = Ask(surface, "tools/list");
	const json &tools = listed["result"]["tools"];
	CHECK(Named(tools, "world_create") != nullptr);
	CHECK(Named(tools, "render_only") == nullptr);
	CHECK(Named(tools, "poll_render_only") == nullptr);
	CHECK(Named(tools, "seek_backward") == nullptr);

	const json negotiated = Called(surface, "negotiate", json::object());
	CHECK(Named(negotiated["operations"], "render_only") == nullptr);
	const json *renderOnly = Named(negotiated["unsupported_operations"], "render_only");
	REQUIRE(renderOnly != nullptr);
	CHECK((*renderOnly)["reason"] == "this host does not implement the data-factory operation");
	const json *seek = Named(negotiated["unsupported_operations"], "seek_backward");
	REQUIRE(seek != nullptr);
	CHECK((*seek)["reason"] == "this host does not implement the data-factory operation");
}

TEST_CASE("discovery refuses unknown versions and oversized requests", "[control][discovery]") {
	Surface surface("test", "a suite");
	engine::control::test::Install(surface, std::array{engine::control::test::Discovery()});

	bool failed = false;
	const json version = Called(surface, "negotiate", json{{"contract_version", "unknown"}}, failed);
	CHECK(failed);
	CHECK(version["error"].get<std::string>().starts_with("capability_unsupported:"));

	std::vector<std::string> channels(65, "rgb");
	const json oversized = Called(surface, "negotiate", json{{"requested_channels", channels}}, failed);
	CHECK(failed);
	CHECK(oversized["error"].get<std::string>().find("64-channel") != std::string::npos);

	const json malformed = Called(surface, "negotiate", json::array(), failed);
	CHECK(failed);
	CHECK(malformed["error"] == "negotiate arguments must be an object");

	const std::array<std::pair<json, std::string_view>, 6> invalid{
		std::pair{json{{"schema_version", "unknown"}}, "schema_version"},
		std::pair{json{{"requested_channels", "rgb"}}, "must be an array"},
		std::pair{json{{"requested_channels", json::array({1})}}, "lowercase ASCII"},
		std::pair{json{{"requested_channels", json::array({""})}}, "lowercase ASCII"},
		std::pair{json{{"requested_channels", json::array({"RGB"})}}, "lowercase ASCII"},
		std::pair{json{{"requested_channels", json::array({std::string(129, 'a')})}}, "lowercase ASCII"},
	};
	for (const auto &[arguments, expected] : invalid) {
		const json refused = Called(surface, "negotiate", arguments, failed);
		CHECK(failed);
		CHECK(refused["error"].get<std::string>().find(expected) != std::string::npos);
	}
}

TEST_CASE(
	"discovery names unavailable channels and limits instead of promising them", "[control][discovery]"
) {
	Surface surface("test", "a suite");
	engine::control::test::Install(surface, std::array{engine::control::test::Discovery()});

	const json result =
		Called(surface, "negotiate", json{{"requested_channels", json::array({"rgb", "made_up"})}});
	REQUIRE(result["requested_channels"].size() == 2);
	CHECK_FALSE(result["requested_channels"][0]["supported"]);
	CHECK(result["requested_channels"][0]["reason"] == "capture channels are not implemented by this host");
	CHECK_FALSE(result["requested_channels"][1]["supported"]);
	CHECK(result["requested_channels"][1]["reason"] == "capture channels are not implemented by this host");

	const json *channels = Named(result["limits"], "channels");
	REQUIRE(channels != nullptr);
	CHECK_FALSE((*channels)["supported"]);
	CHECK((*channels)["reason"] == "this host does not implement the data-factory operation");
	CHECK_FALSE(result["offscreen_gpu"]["supported"]);
	CHECK_FALSE(result["headless_cpu"]["supported"]);
}

TEST_CASE("discovery accepts its exact requested-channel bounds", "[control][discovery]") {
	Surface surface("test", "a suite");
	engine::control::test::Install(surface, std::array{engine::control::test::Discovery()});

	const std::vector<std::string> channels(64, std::string(128, 'a'));
	const json result = Called(surface, "negotiate", json{{"requested_channels", channels}});
	CHECK(result["requested_channels"].size() == 64);
	CHECK(result["requested_channels"].front()["name"] == channels.front());
}

TEST_CASE(
	"render graph tool validates bounded requests and delegates normalized dimensions",
	"[control][render-graph]"
) {
	Surface surface("test", "a suite");
	surface.SetRenderGraphProvider([](const json &arguments, std::string &failure) {
		CHECK(arguments["pipeline"] == "default_pbr");
		CHECK(arguments["view_width"].get<uint32_t>() == 1280);
		CHECK(arguments["view_height"].get<uint32_t>() == 720);
		failure.clear();
		return json{
			{"schema", "render_graph/v1"},
			{"status", "ok"},
			{"nodes", json::array()},
			{"resources", json::array()}
		};
	});
	engine::control::test::Install(surface, std::array{engine::control::test::RenderGraph()});
	const json result = Called(
		surface,
		"get_render_graph",
		json{
			{"instance_id", "world"},
			{"pipeline", "default_pbr"},
			{"view_width", 1280},
			{"view_height", 720},
			{"expected_world_epoch", 1},
			{"expected_world_version", 2}
		}
	);
	CHECK(result["schema"] == "render_graph/v1");
	CHECK(result["status"] == "ok");
	bool failed = false;
	(void)Called(
		surface,
		"get_render_graph",
		json{
			{"instance_id", "world"},
			{"pipeline", "default_pbr"},
			{"view_width", 16385},
			{"view_height", 720},
			{"expected_world_epoch", 1},
			{"expected_world_version", 2}
		},
		failed
	);
	CHECK(failed);
	for (const char *field : {"instance_id", "pipeline"}) {
		json invalid{
			{"instance_id", "world"},
			{"pipeline", "default_pbr"},
			{"view_width", 1280},
			{"view_height", 720},
			{"expected_world_epoch", 1},
			{"expected_world_version", 2}
		};
		invalid[field] = "";
		(void)Called(surface, "get_render_graph", invalid, failed);
		CHECK(failed);
	}
	(void)Called(
		surface,
		"get_render_graph",
		json{
			{"instance_id", "world"},
			{"pipeline", "default_pbr"},
			{"view_width", std::numeric_limits<uint64_t>::max()},
			{"view_height", 720},
			{"expected_world_epoch", 1},
			{"expected_world_version", 2}
		},
		failed
	);
	CHECK(failed);
}

TEST_CASE("render graph feature is absent without a provider", "[control][render-graph]") {
	Surface surface("test", "a suite");
	engine::control::test::Install(surface, std::array{engine::control::test::RenderGraph()});
	const json listed = Ask(surface, "tools/list");
	REQUIRE(listed.contains("result"));
	for (const json &tool : listed["result"]["tools"]) {
		CHECK(tool["name"] != "get_render_graph");
	}
}

TEST_CASE("render graph tool refuses provider graph bounds", "[control][render-graph]") {
	Surface surface("test", "a suite");
	surface.SetRenderGraphProvider([](const json &, std::string &failure) {
		failure.clear();
		json nodes = json::array();
		for (size_t index = 0; index <= engine::control::features::MAXIMUM_GRAPH_NODES; ++index) {
			nodes.push_back(json::object());
		}
		return json{{"nodes", std::move(nodes)}, {"resources", json::array()}};
	});
	engine::control::test::Install(surface, std::array{engine::control::test::RenderGraph()});
	bool failed = false;
	(void)Called(
		surface,
		"get_render_graph",
		json{
			{"instance_id", "world"},
			{"pipeline", "default_pbr"},
			{"view_width", 1},
			{"view_height", 1},
			{"expected_world_epoch", 0},
			{"expected_world_version", 0}
		},
		failed
	);
	CHECK(failed);
}

// --- the storage underneath ----------------------------------------------------

TEST_CASE("component_list names what a game declared and how many carry it", "[control]") {
	const std::string component = Unique("health");
	const FieldSpec fields[] = {
		{"Current", PropertyType::Double},
		{"Max", PropertyType::Double},
		{"Small", PropertyType::Int32, {}, FieldPacking::Int4},
	};
	REQUIRE(Schemas::Register(component, fields).Why == Schemas::Status::Ok);

	Universe universe;
	const WorldId world = MakeWorld(universe, "control-components");

	const ComponentId id = Components::Find(Name(component));
	const Schema *schema = Schemas::Of(id);

	std::vector<std::byte> value(schema->Size());
	Components::Describe(id).DefaultConstruct(value.data(), 1);

	universe.Enter(world, [&](Store &store) {
		store.SetComponent(store.Create(), id, value.data());
		store.SetComponent(store.Create(), id, value.data());
	});
	Components::Describe(id).Destruct(value.data(), 1);

	Surface surface("test", "a suite");
	EnableUniverse(surface, universe);

	const json listed = Called(surface, "component_list", json::object());
	REQUIRE(listed.contains("components"));

	bool found = false;
	for (const json &entry : listed["components"]) {
		if (entry["name"] != component) {
			continue;
		}
		found = true;
		CHECK(entry["entities"] == 2);
		CHECK(entry["fields"]["Current"] == "double");
		CHECK(entry["fields"]["Max"] == "double");
		CHECK(entry["fields"]["Small"] == "int4");
	}
	CHECK(found);
}

TEST_CASE("entity_query answers with the entities carrying every named component", "[control]") {
	const std::string first = Unique("a");
	const std::string second = Unique("b");
	const FieldSpec fields[] = {{"Value", PropertyType::Float}};

	REQUIRE(Schemas::Register(first, fields).Why == Schemas::Status::Ok);
	REQUIRE(Schemas::Register(second, fields).Why == Schemas::Status::Ok);

	const ComponentId one = Components::Find(Name(first));
	const ComponentId two = Components::Find(Name(second));

	Universe universe;
	const WorldId world = MakeWorld(universe, "control-query");

	std::vector<std::byte> value(Schemas::Of(one)->Size());
	Components::Describe(one).DefaultConstruct(value.data(), 1);

	Entity both;
	universe.Enter(world, [&](Store &store) {
		both = store.Create();
		store.SetComponent(both, one, value.data());
		store.SetComponent(both, two, value.data());

		const Entity onlyOne = store.Create();
		store.SetComponent(onlyOne, one, value.data());
	});
	Components::Describe(one).Destruct(value.data(), 1);

	Surface surface("test", "a suite");
	EnableUniverse(surface, universe);

	const json wide = Called(surface, "entity_query", json{{"components", json::array({first})}});
	CHECK(wide["total"] == 2);
	CHECK(wide["entities"].size() == 2);

	const json narrow = Called(surface, "entity_query", json{{"components", json::array({first, second})}});
	CHECK(narrow["total"] == 1);
	REQUIRE(narrow["entities"].size() == 1);
	CHECK(narrow["entities"][0] == both.Id);

	// **A typo is refused rather than answered with nothing**, because an empty
	// result reads exactly like a world with nothing in it.
	bool failed = false;
	Called(surface, "entity_query", json{{"components", json::array({"nothing.declared"})}}, failed);
	CHECK(failed);

	failed = false;
	Called(surface, "entity_query", json::object(), failed);
	CHECK(failed);
}

TEST_CASE("entity_query says when it truncated", "[control]") {
	const std::string component = Unique("many");
	const FieldSpec fields[] = {{"Value", PropertyType::Float}};
	REQUIRE(Schemas::Register(component, fields).Why == Schemas::Status::Ok);

	const ComponentId id = Components::Find(Name(component));

	Universe universe;
	const WorldId world = MakeWorld(universe, "control-truncate");

	std::vector<std::byte> value(Schemas::Of(id)->Size());
	Components::Describe(id).DefaultConstruct(value.data(), 1);
	universe.Enter(world, [&](Store &store) {
		for (int index = 0; index < 5; index++) {
			store.SetComponent(store.Create(), id, value.data());
		}
	});
	Components::Describe(id).Destruct(value.data(), 1);

	Surface surface("test", "a suite");
	EnableUniverse(surface, universe);

	const json capped =
		Called(surface, "entity_query", json{{"components", json::array({component})}, {"limit", 2}});

	// A caller that sees no `truncated` is entitled to believe it got them all,
	// which is the same contract `world_tree` keeps.
	CHECK(capped["entities"].size() == 2);
	CHECK(capped["total"] == 5);
	CHECK(capped.value("truncated", false));
}

TEST_CASE("component_get and component_set read and write one entity's fields", "[control]") {
	const std::string component = Unique("stats");
	const FieldSpec fields[] = {
		{"Current", PropertyType::Double},
		{"Max", PropertyType::Double},
		{"Label", PropertyType::String},
		{"Where", PropertyType::Vector3},
		{"Small", PropertyType::Int32, {}, FieldPacking::Int4},
		{"Unit", PropertyType::Float, {}, FieldPacking::UFloat8},
		{"Flag", PropertyType::Bool},
	};
	REQUIRE(Schemas::Register(component, fields).Why == Schemas::Status::Ok);

	Universe universe;
	const WorldId world = MakeWorld(universe, "control-values");

	Entity entity;
	universe.Enter(world, [&](Store &store) { entity = store.Create(); });

	Surface surface("test", "a suite");
	EnableUniverse(surface, universe);

	// **Null rather than an empty object for a component nobody attached**, so
	// "not carried" and "carried and every field is zero" stay different
	// answers.
	CHECK(Called(surface, "component_get", json{{"id", entity.Id}, {"component", component}}).is_null());

	Called(
		surface,
		"component_set",
		json{
			{"id", entity.Id},
			{"component", component},
			{"fields",
			 json{
				 {"Current", 30.0},
				 {"Max", 100.0},
				 {"Label", "a score that changes"},
				 {"Where", json{{"X", 1.0}, {"Y", 2.0}, {"Z", 3.0}}},
				 {"Small", 20},
				 {"Unit", 2.0},
				 {"Flag", true},
			 }},
		}
	);

	const json held = Called(surface, "component_get", json{{"id", entity.Id}, {"component", component}});
	REQUIRE(held.contains("fields"));
	CHECK(held["fields"]["Current"] == 30.0);
	CHECK(held["fields"]["Max"] == 100.0);
	CHECK(held["fields"]["Label"] == "a score that changes");
	CHECK(held["fields"]["Where"]["Y"] == 2.0);
	CHECK(held["fields"]["Small"] == 7);
	CHECK(held["fields"]["Unit"] == 1.0);
	CHECK(held["fields"]["Flag"] == true);

	// A field left out keeps what it had, which is what anybody writing a
	// partial update means.
	Called(
		surface,
		"component_set",
		json{{"id", entity.Id}, {"component", component}, {"fields", json{{"Current", 12.0}}}}
	);

	const json after = Called(surface, "component_get", json{{"id", entity.Id}, {"component", component}});
	CHECK(after["fields"]["Current"] == 12.0);
	CHECK(after["fields"]["Max"] == 100.0);
	CHECK(after["fields"]["Label"] == "a score that changes");
	CHECK(after["fields"]["Small"] == 7);
	CHECK(after["fields"]["Flag"] == true);
}

TEST_CASE("entity lifecycle tools create, parent, remove, and destroy on the owning world", "[control]") {
	const auto root = Classes::RegisterInstanceRoot();
	const std::string className = Unique("lifecycle-class");
	const auto klass = Classes::Register(className, root, {});
	REQUIRE(klass.IsValid());
	const std::string component = Unique("lifecycle-component");
	const FieldSpec fields[] = {{"Amount", PropertyType::Int32}};
	REQUIRE(Schemas::Register(component, fields).Why == Schemas::Status::Ok);

	Universe universe;
	const WorldId world = MakeWorld(universe, "control-lifecycle");
	Surface surface("test", "a suite");
	EnableUniverse(surface, universe);

	const json parent = Called(surface, "entity_create", json{{"class", className}, {"name", "Parent"}});
	const json child = Called(
		surface, "entity_create", json{{"class", className}, {"name", "Child"}, {"parent", parent["id"]}}
	);
	const Entity childEntity(child["id"].get<uint64_t>());
	universe.Enter(world, [&](Store &store) {
		CHECK(store.ClassOf(childEntity) == klass);
		CHECK(store.ParentOf(childEntity) == Entity(parent["id"].get<uint64_t>()));
		CHECK(store.InstanceNameOf(childEntity).Text() == "Child");
	});

	Called(
		surface,
		"component_set",
		json{{"id", child["id"]}, {"component", component}, {"fields", json{{"Amount", 7}}}}
	);
	CHECK(Called(surface, "component_remove", json{{"id", child["id"]}, {"component", component}})["ok"]);
	CHECK(Called(surface, "component_get", json{{"id", child["id"]}, {"component", component}}).is_null());

	CHECK(Called(surface, "entity_destroy", json{{"id", parent["id"]}})["ok"]);
	universe.Enter(world, [&](Store &store) {
		CHECK_FALSE(store.Alive(childEntity));
		CHECK_FALSE(store.Alive(Entity(parent["id"].get<uint64_t>())));
	});

	const json raw = Called(surface, "entity_create", json{{"name", "raw-lifecycle"}});
	CHECK(Called(surface, "entity_destroy", json{{"id", raw["id"]}})["ok"]);
}

TEST_CASE("universe mutation observer reports successful edits outside the world", "[control]") {
	const auto root = Classes::RegisterInstanceRoot();
	const std::string className = Unique("observed-class");
	REQUIRE(Classes::Register(className, root, {}).IsValid());
	const std::string component = Unique("observed-component");
	const FieldSpec fields[] = {
		{"Amount", PropertyType::Int32},
		{"Label", PropertyType::String},
		{"Small", PropertyType::Int32, {}, FieldPacking::Int4},
	};
	REQUIRE(Schemas::Register(component, fields).Why == Schemas::Status::Ok);
	Universe universe;
	const WorldId world = MakeWorld(universe, "control-observed");
	Surface surface("test", "a suite");
	size_t edits = 0;
	RegisterCustomFeature(surface, "observed.universe", [&](Surface &target) {
		target.AddUniverseTools(universe, true, false, [&](WorldId changed) {
			CHECK(changed == world);
			bool entered = false;
			universe.Enter(changed, [&](Store &) { entered = true; });
			CHECK(entered);
			++edits;
		});
	});
	const json created = Called(surface, "entity_create", json{{"class", className}, {"name", "Before"}});
	CHECK(edits == 1);
	Called(surface, "instance_set", json{{"id", created["id"]}, {"property", "Name"}, {"value", "Before"}});
	CHECK(edits == 1);
	Called(surface, "instance_set", json{{"id", created["id"]}, {"property", "Name"}, {"value", "After"}});
	CHECK(edits == 2);
	bool failed = false;
	Called(
		surface, "instance_set", json{{"id", created["id"]}, {"property", "Missing"}, {"value", 1}}, failed
	);
	CHECK(failed);
	CHECK(edits == 2);
	Called(
		surface,
		"component_set",
		json{{"id", created["id"]}, {"component", component}, {"fields", {{"Amount", 7}}}}
	);
	CHECK(edits == 3);
	Called(
		surface,
		"component_set",
		json{{"id", created["id"]}, {"component", component}, {"fields", {{"Amount", 8}, {"Missing", 1}}}},
		failed
	);
	CHECK(failed);
	CHECK(edits == 3);
	CHECK(
		Called(
			surface, "component_get", json{{"id", created["id"]}, {"component", component}}
		)["fields"]["Amount"] == 7
	);
	Called(
		surface,
		"component_set",
		json{{"id", created["id"]}, {"component", component}, {"fields", {{"Amount", 7}}}}
	);
	CHECK(edits == 3);
	Called(
		surface,
		"component_set",
		json{{"id", created["id"]}, {"component", component}, {"fields", json::object()}}
	);
	CHECK(edits == 3);
	Called(
		surface,
		"component_set",
		json{{"id", created["id"]}, {"component", component}, {"fields", {{"Label", "hello"}}}}
	);
	CHECK(edits == 4);
	Called(
		surface,
		"component_set",
		json{{"id", created["id"]}, {"component", component}, {"fields", {{"Label", "hello"}}}}
	);
	CHECK(edits == 4);
	Called(
		surface,
		"component_set",
		json{{"id", created["id"]}, {"component", component}, {"fields", {{"Small", 99}}}}
	);
	CHECK(edits == 5);
	Called(
		surface,
		"component_set",
		json{{"id", created["id"]}, {"component", component}, {"fields", {{"Small", 99}}}}
	);
	CHECK(edits == 5);
	universe.Enter(world, [&](Store &store) { store.SetAdoptOnly(true); });
	Called(
		surface,
		"component_set",
		json{{"id", created["id"]}, {"component", component}, {"fields", {{"Amount", 8}}}},
		failed
	);
	CHECK(failed);
	CHECK(edits == 5);
	universe.Enter(world, [&](Store &store) { store.SetAdoptOnly(false); });
	Called(surface, "component_remove", json{{"id", created["id"]}, {"component", component}});
	CHECK(edits == 6);
	Called(surface, "entity_destroy", json{{"id", created["id"]}});
	CHECK(edits == 7);
}

TEST_CASE("ids carry their store and are refused after the world is rebuilt", "[control]") {
	const auto root = Classes::RegisterInstanceRoot();
	const std::string className = Unique("rebuilt-class");
	const auto klass = Classes::Register(className, root, {});
	REQUIRE(klass.IsValid());

	Universe universe;
	const WorldId world = MakeWorld(universe, "control-rebuilt");
	Entity fixture;
	universe.Enter(world, [&](Store &store) { fixture = store.CreateInstance(klass, "Fixture"); });
	Surface surface("test", "a suite");
	EnableUniverse(surface, universe);

	const json tree = Called(surface, "world_tree", json::object());
	REQUIRE(tree.contains("store"));
	const uint64_t store = tree["store"].get<uint64_t>();
	CHECK(store == universe.StoreIdentityOf(world));
	CHECK(Called(surface, "instance_get", json{{"id", fixture.Id}, {"store", store}})["name"] == "Fixture");

	// A save and load rebuilds every store, as Stop does from its snapshot.
	engine::core::ByteWriter saved;
	REQUIRE(universe.Save(saved));
	engine::core::ByteReader reader(saved.Bytes());
	REQUIRE(universe.Load(reader));
	REQUIRE(universe.StoreIdentityOf(universe.Worlds().front()) != store);

	bool failed = false;
	const json refused = Called(surface, "instance_get", json{{"id", fixture.Id}, {"store", store}}, failed);
	CHECK(failed);
	CHECK(refused["error"].get<std::string>().find("rebuilt") != std::string::npos);
	// Without `store` the call is unchanged, which is what existing clients send.
	failed = false;
	Called(surface, "world_tree", json::object(), failed);
	CHECK_FALSE(failed);
}

TEST_CASE("entity lifecycle tools refuse invalid and protected mutations", "[control]") {
	const auto root = Classes::RegisterInstanceRoot();
	const std::string className = Unique("protected-class");
	const auto klass = Classes::Register(className, root, {});
	REQUIRE(klass.IsValid());
	const std::string abstractName = Unique("abstract-class");
	const auto abstractClass = Classes::Register(abstractName, root, {});
	REQUIRE(abstractClass.IsValid());
	Classes::SetCreatable(abstractClass, false);
	const std::string component = Unique("protected-component");
	const FieldSpec fields[] = {{"Amount", PropertyType::Int32}};
	REQUIRE(Schemas::Register(component, fields).Why == Schemas::Status::Ok);

	Universe universe;
	const WorldId world = MakeWorld(universe, "control-protection");
	Entity fixture;
	universe.Enter(world, [&](Store &store) {
		fixture = store.CreateInstance(klass, "Fixture");
		store.Protect(fixture);
	});
	Surface surface("test", "a suite");
	EnableUniverse(surface, universe);
	Called(
		surface,
		"component_set",
		json{{"id", fixture.Id}, {"component", component}, {"fields", json{{"Amount", 7}}}}
	);
	bool failed = false;
	CHECK(
		Called(surface, "entity_destroy", json{{"id", fixture.Id}}, failed)["error"] ==
		"that entity is a protected world fixture"
	);
	CHECK(failed);
	CHECK(Called(surface, "instance_get", json{{"id", fixture.Id}})["name"] == "Fixture");

	CHECK(
		Called(
			surface, "component_remove", json{{"id", fixture.Id}, {"component", component}}, failed
		)["error"] == "that entity is a protected world fixture"
	);
	CHECK(failed);
	CHECK(Called(
			  surface, "component_get", json{{"id", fixture.Id}, {"component", component}}
	).contains("fields"));
	Called(
		surface,
		"component_set",
		json{
			{"id", static_cast<double>(fixture.Id) + 0.5},
			{"component", component},
			{"fields", json{{"Amount", 42}}}
		},
		failed
	);
	CHECK(failed);
	Called(
		surface,
		"component_set",
		json{{"id", -1}, {"component", component}, {"fields", json{{"Amount", 42}}}},
		failed
	);
	CHECK(failed);
	CHECK(
		Called(
			surface, "component_get", json{{"id", fixture.Id}, {"component", component}}
		)["fields"]["Amount"] == 7
	);
	const double fractionalId = static_cast<double>(fixture.Id) + 0.5;
	Called(surface, "instance_get", json{{"id", fractionalId}}, failed);
	CHECK(failed);
	Called(surface, "component_get", json{{"id", fractionalId}, {"component", component}}, failed);
	CHECK(failed);
	Called(
		surface, "instance_set", json{{"id", fractionalId}, {"property", "Name"}, {"value", "Wrong"}}, failed
	);
	CHECK(failed);
	CHECK(Called(surface, "instance_get", json{{"id", fixture.Id}})["name"] == "Fixture");
	Called(surface, "entity_create", json{{"class", abstractName}}, failed);
	CHECK(failed);
	Called(surface, "entity_create", json{{"class", className}, {"parent", 999999u}}, failed);
	CHECK(failed);
	Called(surface, "entity_create", json{{"name", std::string(257, 'x')}}, failed);
	CHECK(failed);
	Called(surface, "entity_create", json{{"parent", fixture.Id}}, failed);
	CHECK(failed);
	const json named = Called(surface, "entity_create", json{{"name", "raw-unique"}});
	Called(surface, "entity_create", json{{"name", "raw-unique"}}, failed);
	CHECK(failed);
	CHECK(named.contains("id"));

	universe.Enter(world, [&](Store &store) { store.SetAdoptOnly(true); });
	CHECK(
		Called(
			surface,
			"component_set",
			json{{"id", fixture.Id}, {"component", component}, {"fields", json{{"Amount", 11}}}},
			failed
		)["error"] == "that scene is a replica"
	);
	CHECK(failed);
	CHECK(
		Called(
			surface, "component_get", json{{"id", fixture.Id}, {"component", component}}
		)["fields"]["Amount"] == 7
	);
	CHECK(
		Called(surface, "entity_create", json::object(), failed)["error"] ==
		"that scene is a replica and cannot mint authoritative entities"
	);
	CHECK(failed);
	CHECK(
		Called(surface, "entity_destroy", json{{"id", fixture.Id}}, failed)["error"] ==
		"that scene is a replica"
	);
	CHECK(failed);
	CHECK(
		Called(
			surface, "component_remove", json{{"id", fixture.Id}, {"component", component}}, failed
		)["error"] == "that scene is a replica"
	);
	CHECK(failed);
	WorldSettings remoteSettings;
	remoteSettings.Name = Name("control-remote");
	REQUIRE(universe.CreateRemote(remoteSettings, Name("other-host")).IsValid());
	CHECK(
		Called(
			surface,
			"component_set",
			json{
				{"world", "control-remote"},
				{"id", fixture.Id},
				{"component", component},
				{"fields", json{{"Amount", 11}}}
			},
			failed
		)["error"] == "that scene is owned by another process"
	);
	CHECK(failed);
}

TEST_CASE("a component the engine declares is refused with a reason", "[control]") {
	Universe universe;
	const WorldId world = MakeWorld(universe, "control-refuse");

	Entity entity;
	universe.Enter(world, [&](Store &store) { entity = store.Create(); });

	Surface surface("test", "a suite");
	EnableUniverse(surface, universe);

	// `ecs.Hierarchy` is the storage's own and has no field list at run time.
	// "There is no such component" would send a reader looking for a typo,
	// where the answer is "that one is reached through its properties".
	bool failed = false;
	Called(surface, "component_get", json{{"id", entity.Id}, {"component", "ecs.Hierarchy"}}, failed);
	CHECK(failed);

	failed = false;
	Called(surface, "component_get", json{{"id", entity.Id}, {"component", "no.such.thing"}}, failed);
	CHECK(failed);

	// And an unknown field is refused rather than dropped.
	const std::string component = Unique("strict");
	const FieldSpec fields[] = {{"A", PropertyType::Float}};
	REQUIRE(Schemas::Register(component, fields).Why == Schemas::Status::Ok);

	failed = false;
	Called(
		surface,
		"component_set",
		json{{"id", entity.Id}, {"component", component}, {"fields", json{{"B", 1.0}}}},
		failed
	);
	CHECK(failed);
}

TEST_CASE("a read-only surface offers neither write tool", "[control]") {
	Universe universe;
	MakeWorld(universe, "control-readonly");

	Surface surface("test", "a suite");
	EnableUniverse(surface, universe, false);

	// A tool that always fails is worse than one that was never listed, which
	// is the rule `instance_set` already followed and the storage pair now
	// follows too.
	for (const Tool &tool : surface.Registered()) {
		CHECK(tool.Name != "instance_set");
		CHECK(tool.Name != "component_set");
		CHECK(tool.Name != "entity_create");
		CHECK(tool.Name != "entity_destroy");
		CHECK(tool.Name != "component_remove");
	}

	// The read halves are still there.
	bool listed = false;
	for (const Tool &tool : surface.Registered()) {
		listed = listed || tool.Name == "component_list";
	}
	CHECK(listed);
}

TEST_CASE(
	"data-factory lifecycle tools validate and deduplicate through the surface", "[control][data-factory]"
) {
	Universe universe;
	const WorldId world = MakeWorld(universe, "control-data-factory");
	engine::world::DataFactorySession session(universe);
	session.SetPauseParticipant([](WorldId, engine::world::DataFactoryPauseScope, bool, std::string &) {
		return true;
	});
	session.SetRehydrate([](Universe &, WorldId, std::string &) { return true; });

	Surface surface("test", "a suite");
	engine::control::test::Install(
		surface, std::array{engine::control::test::Discovery(), engine::control::test::DataFactory(session)}
	);
	const json negotiated = Called(surface, "negotiate", json::object());
	for (const json &unavailable : negotiated["unsupported_operations"]) {
		CHECK(unavailable["name"] != "pause");
		CHECK(unavailable["name"] != "resume");
		CHECK(unavailable["name"] != "step");
		CHECK(unavailable["name"] != "snapshot");
		CHECK(unavailable["name"] != "checkpoint");
		CHECK(unavailable["name"] != "restore");
	}
	const json inspected =
		Called(surface, "lifecycle_inspect", json{{"instance_id", "control-data-factory"}});
	CHECK(inspected["tick"] == 0);
	CHECK(inspected["world_epoch"] == 1);
	CHECK(inspected["world_version"] == 0);
	const auto before = session.Inspect("control-data-factory");
	const json base{
		{"instance_id", "control-data-factory"},
		{"expected_tick", before.Clock.Tick},
		{"expected_world_epoch", before.WorldEpoch},
		{"expected_world_version", before.WorldVersion}
	};

	// Every malformed value is refused before the pause participant or world can
	// change. Negative, floating, and boolean JSON values must not coerce to an
	// unsigned expectation.
	json negative = base;
	negative["expected_tick"] = -1;
	bool failed = false;
	Called(surface, "pause", negative, failed);
	CHECK(failed);
	json floating = base;
	floating["expected_world_version"] = 1.0;
	failed = false;
	Called(surface, "pause", floating, failed);
	CHECK(failed);
	json boolean = base;
	boolean["expected_world_epoch"] = true;
	failed = false;
	Called(surface, "pause", boolean, failed);
	CHECK(failed);
	json unknown = base;
	unknown["scope"] = "physics";
	failed = false;
	Called(surface, "pause", unknown, failed);
	CHECK(failed);
	json nul = base;
	nul["operation_id"] = std::string("nul\0id", 6);
	failed = false;
	Called(surface, "pause", nul, failed);
	CHECK(failed);
	CHECK(session.Inspect("control-data-factory").WorldVersion == before.WorldVersion);

	json pause = base;
	pause["operation_id"] = "pause-1";
	const json paused = Called(surface, "pause", pause);
	CHECK(paused["world_version"] == 1);

	json step{
		{"instance_id", "control-data-factory"},
		{"expected_tick", 0u},
		{"expected_world_epoch", 1u},
		{"expected_world_version", 1u},
		{"operation_id", "step-1"},
		{"dt_ns", {{"numerator", 1'000'000'000u}, {"denominator", 60u}}},
		{"actions", json::array()}
	};
	const json stepped = Called(surface, "step", step);
	CHECK(stepped["tick"] == 1);
	CHECK(stepped["world_version"] == 2);
	const json replay = Called(surface, "step", step);
	CHECK(replay == stepped);
	CHECK(universe.StatisticsOf(world).Ticks == 1);

	json conflict = step;
	conflict["expected_tick"] = 1u;
	failed = false;
	Called(surface, "step", conflict, failed);
	CHECK(failed);
	json action = step;
	action["operation_id"] = "step-actions";
	action["actions"] = json::array({"jump"});
	failed = false;
	Called(surface, "step", action, failed);
	CHECK(failed);

	const json current{
		{"instance_id", "control-data-factory"},
		{"expected_tick", 1u},
		{"expected_world_epoch", 1u},
		{"expected_world_version", 2u}
	};
	json snapshotArguments = current;
	snapshotArguments["operation_id"] = "capture-1";
	const json snapshot = Called(surface, "snapshot", snapshotArguments);
	CHECK(snapshot.contains("snapshot_id"));
	json checkpoint = current;
	checkpoint["operation_id"] = "capture-1";
	failed = false;
	Called(surface, "checkpoint", checkpoint, failed);
	CHECK(failed);
	checkpoint["operation_id"] = "checkpoint-1";
	const json saved = Called(surface, "checkpoint", checkpoint);
	REQUIRE(saved.contains("checkpoint_id"));
	json restore = current;
	restore["operation_id"] = "restore-1";
	restore["checkpoint_id"] = saved["checkpoint_id"];
	const json restored = Called(surface, "restore", restore);
	CHECK(restored["world_epoch"] == 2);
	const json resumed = Called(
		surface,
		"resume",
		json{
			{"instance_id", "control-data-factory"},
			{"expected_tick", restored["tick"]},
			{"expected_world_epoch", restored["world_epoch"]},
			{"expected_world_version", restored["world_version"]}
		}
	);
	CHECK(resumed["status"] == "ok");

	json missing = base;
	missing["instance_id"] = "no-such-world";
	failed = false;
	Called(surface, "pause", missing, failed);
	CHECK(failed);
}

TEST_CASE("data-factory backward seek is fenced and idempotent", "[control][data-factory]") {
	Universe universe;
	MakeWorld(universe, "control-data-factory-seek");
	engine::world::DataFactorySession session(universe);
	session.SetPauseParticipant([](WorldId, engine::world::DataFactoryPauseScope, bool, std::string &) {
		return true;
	});
	session.SetRehydrate([](Universe &, WorldId, std::string &) { return true; });
	Surface surface("test", "a suite");
	engine::control::test::Install(surface, std::array{engine::control::test::DataFactory(session)});

	const auto initial = session.Inspect("control-data-factory-seek");
	REQUIRE(
		session.Pause("control-data-factory-seek", engine::world::DataFactoryPauseScope::AllSystems, 0)
			.Status == engine::world::DataFactoryStatus::Ok
	);
	std::string checkpoint;
	REQUIRE(
		session.Checkpoint("control-data-factory-seek", checkpoint).Status ==
		engine::world::DataFactoryStatus::Ok
	);
	const auto paused = session.Inspect("control-data-factory-seek");
	REQUIRE(
		session
			.Step("control-data-factory-seek", engine::world::DataFactoryInterval{}, 0, paused.WorldVersion)
			.Status == engine::world::DataFactoryStatus::Ok
	);
	const auto stepped = session.Inspect("control-data-factory-seek");
	const json request{
		{"instance_id", "control-data-factory-seek"},
		{"expected_tick", stepped.Clock.Tick},
		{"expected_world_epoch", stepped.WorldEpoch},
		{"expected_world_version", stepped.WorldVersion},
		{"operation_id", "seek-1"},
		{"target_tick", 0u},
	};
	const json sought = Called(surface, "seek_backward", request);
	CHECK(sought["tick"] == 0);
	CHECK(sought["world_epoch"] == initial.WorldEpoch + 1);
	CHECK(Called(surface, "seek_backward", request) == sought);
	CHECK(universe.StatisticsOf(universe.Find(Name("control-data-factory-seek"))).Ticks == 0);
}

TEST_CASE(
	"data-factory actions are ordered, atomic, and isolated by operation id", "[control][data-factory]"
) {
	Universe universe;
	const WorldId world = MakeWorld(universe, "control-data-factory-actions");
	engine::world::DataFactorySession session(universe);
	session.SetPauseParticipant([](WorldId, engine::world::DataFactoryPauseScope, bool, std::string &) {
		return true;
	});

	std::vector<std::string> delivered;
	std::vector<uint64_t> boundaries;
	session.SetActionExecutor([&](Universe &host,
								  WorldId target,
								  std::span<const engine::world::DataFactoryAction> actions,
								  engine::world::DataFactoryActionCommit &commit,
								  std::string &detail) {
		boundaries.push_back(host.StatisticsOf(target).Ticks);
		for (const engine::world::DataFactoryAction &action : actions) {
			if (action.Name == "invalid") {
				detail = "unsupported action: invalid";
				return false;
			}
		}
		std::vector<std::string> accepted;
		accepted.reserve(actions.size());
		for (const engine::world::DataFactoryAction &action : actions)
			accepted.push_back(action.Name);
		delivered.reserve(delivered.size() + accepted.size());
		commit = [&delivered, actions = std::move(accepted)]() noexcept {
			delivered.insert(
				delivered.end(),
				std::make_move_iterator(actions.begin()),
				std::make_move_iterator(actions.end())
			);
		};
		return true;
	});

	Surface surface("test", "a suite");
	engine::control::test::Install(surface, std::array{engine::control::test::DataFactory(session)});
	const auto pause = session.Inspect("control-data-factory-actions");
	REQUIRE(
		Called(
			surface,
			"pause",
			json{
				{"instance_id", "control-data-factory-actions"},
				{"expected_tick", pause.Clock.Tick},
				{"expected_world_epoch", pause.WorldEpoch},
				{"expected_world_version", pause.WorldVersion},
				{"operation_id", "actions-pause"}
			}
		)["status"] == "ok"
	);

	auto step = [](uint64_t tick, uint64_t version, std::string operation, json actions) {
		return json{
			{"instance_id", "control-data-factory-actions"},
			{"expected_tick", tick},
			{"expected_world_epoch", 1u},
			{"expected_world_version", version},
			{"operation_id", std::move(operation)},
			{"dt_ns", {{"numerator", 1'000'000'000u}, {"denominator", 60u}}},
			{"actions", std::move(actions)}
		};
	};

	const json first = step(0, 1, "actions-first", json::array({"second", "first"}));
	const json completed = Called(surface, "step", first);
	CHECK(completed["tick"] == 1);
	CHECK(delivered == std::vector<std::string>{"second", "first"});
	CHECK(boundaries == std::vector<uint64_t>{0});
	CHECK(Called(surface, "step", first) == completed);
	CHECK(delivered == std::vector<std::string>{"second", "first"});

	const json invalid = step(1, 2, "actions-invalid", json::array({"third", "invalid"}));
	bool failed = false;
	Called(surface, "step", invalid, failed);
	CHECK(failed);
	CHECK(universe.StatisticsOf(world).Ticks == 1);
	CHECK(delivered == std::vector<std::string>{"second", "first"});
	CHECK(Called(surface, "step", invalid, failed).is_object());
	CHECK(failed);
	CHECK(boundaries == std::vector<uint64_t>{0, 1});

	const json next = step(1, 2, "actions-next", json::array({"third"}));
	CHECK(Called(surface, "step", next)["tick"] == 2);
	CHECK(delivered == std::vector<std::string>{"second", "first", "third"});
	CHECK(boundaries == std::vector<uint64_t>{0, 1, 1});
}

TEST_CASE(
	"data-factory world lifecycle tools publish and enforce their exact contract", "[control][data-factory]"
) {
	Universe universe;
	engine::world::DataFactorySession session(universe);
	session.SetPauseParticipant([](WorldId, engine::world::DataFactoryPauseScope, bool, std::string &) {
		return true;
	});
	Surface surface("test", "a suite");
	engine::control::test::Install(surface, std::array{engine::control::test::DataFactory(session)});

	const json listed = Ask(surface, "tools/list");
	for (const char *name : {"world_create", "world_reset", "world_retire"}) {
		const auto tool = std::find_if(
			listed["result"]["tools"].begin(), listed["result"]["tools"].end(), [name](const json &row) {
				return row["name"] == name;
			}
		);
		REQUIRE(tool != listed["result"]["tools"].end());
		const json &schema = tool->at("inputSchema");
		CHECK(schema.at("additionalProperties") == false);
		CHECK(schema.at("properties").contains("instance_id"));
		CHECK(schema.at("properties").contains("operation_id"));
		if (std::string_view(name) != "world_retire") {
			CHECK(schema.at("properties").contains("seed"));
			CHECK(schema.at("properties").contains("tick_rate"));
		}
	}

	const json create{
		{"instance_id", "control-factory-owned"},
		{"seed", 7u},
		{"tick_rate", 60.0},
		{"operation_id", "create-owned"},
	};
	bool failed = false;
	json malformed = create;
	malformed["unknown"] = true;
	Called(surface, "world_create", malformed, failed);
	CHECK(failed);
	malformed = create;
	malformed["tick_rate"] = 0.0;
	Called(surface, "world_create", malformed, failed);
	CHECK(failed);
	const json created = Called(surface, "world_create", create);
	CHECK(created["status"] == "ok");
	CHECK(created["instance_id"] == "control-factory-owned");
	CHECK(created["tick"] == 0);
	CHECK_FALSE(created.contains("tombstone"));
	const json paused = Called(
		surface,
		"pause",
		json{
			{"instance_id", "control-factory-owned"},
			{"expected_tick", created["tick"]},
			{"expected_world_epoch", created["world_epoch"]},
			{"expected_world_version", created["world_version"]}
		}
	);
	const json reset = Called(
		surface,
		"world_reset",
		json{
			{"instance_id", "control-factory-owned"},
			{"seed", 8u},
			{"tick_rate", 30.0},
			{"expected_tick", paused["tick"]},
			{"expected_world_epoch", paused["world_epoch"]},
			{"expected_world_version", paused["world_version"]},
			{"operation_id", "reset-owned"}
		}
	);
	CHECK(reset["status"] == "ok");
	CHECK(reset["tick"] == 0);
	CHECK(reset["world_epoch"] == paused["world_epoch"].get<uint64_t>() + 1);
	CHECK(reset["world_version"] == paused["world_version"].get<uint64_t>() + 1);
	CHECK_FALSE(reset.contains("tombstone"));
	const json resetPaused = Called(
		surface,
		"pause",
		json{
			{"instance_id", "control-factory-owned"},
			{"expected_tick", reset["tick"]},
			{"expected_world_epoch", reset["world_epoch"]},
			{"expected_world_version", reset["world_version"]}
		}
	);
	const json retired = Called(
		surface,
		"world_retire",
		json{
			{"instance_id", "control-factory-owned"},
			{"expected_tick", resetPaused["tick"]},
			{"expected_world_epoch", resetPaused["world_epoch"]},
			{"expected_world_version", resetPaused["world_version"]},
			{"operation_id", "retire-owned"}
		}
	);
	CHECK(retired["status"] == "ok");
	CHECK(retired["tombstone"] == true);
	CHECK(retired["world_epoch"] == resetPaused["world_epoch"]);
	CHECK(retired["world_version"] == resetPaused["world_version"].get<uint64_t>() + 1);
}

TEST_CASE("data-factory world tools canonicalize numeric operation arguments", "[control][data-factory]") {
	Universe universe;
	engine::world::DataFactorySession session(universe);
	session.SetPauseParticipant([](WorldId, engine::world::DataFactoryPauseScope, bool, std::string &) {
		return true;
	});
	Surface surface("test", "a suite");
	engine::control::test::Install(surface, std::array{engine::control::test::DataFactory(session)});

	const json integerTickRate{
		{"instance_id", "canonical-tick-rate"}, {"seed", 7u}, {"tick_rate", 60u}, {"operation_id", "create"}
	};
	const json decimalTickRate{
		{"instance_id", "canonical-tick-rate"}, {"seed", 7u}, {"tick_rate", 60.0}, {"operation_id", "create"}
	};
	const json created = Called(surface, "world_create", integerTickRate);
	CHECK(Called(surface, "world_create", decimalTickRate) == created);
	CHECK(universe.Count() == 1);
}

TEST_CASE("data-factory lifecycle replay survives hook reactivation", "[control][data-factory]") {
	Universe universe;
	engine::world::DataFactorySession session(universe);
	session.SetPauseParticipant([](WorldId, engine::world::DataFactoryPauseScope, bool, std::string &) {
		return true;
	});
	Surface surface("test", "a suite");
	const auto activate = [&] {
		std::string failure;
		auto lease = surface.ActivateHook(
			{.Id = "test.data-factory-lifecycle",
			 .Revision = "v1",
			 .Purpose = "Lifecycle replay fixture.",
			 .Dependencies = {},
			 .Limits = {}},
			[&](engine::control::HookRegistration &) {
				surface.AddDataFactoryTools(session, {.RenderOnly = false});
			},
			failure
		);
		REQUIRE(failure.empty());
		return lease;
	};
	const json request{
		{"instance_id", "reactivated-lifecycle"},
		{"seed", 11u},
		{"tick_rate", 30u},
		{"operation_id", "create-reactivated"}
	};
	auto firstLease = activate();
	const json created = Called(surface, "world_create", request);
	CHECK(universe.Count() == 1);
	firstLease.Close();
	surface.PumpHooks();
	auto secondLease = activate();
	CHECK(Called(surface, "world_create", request) == created);
	CHECK(universe.Count() == 1);
}

TEST_CASE("data-factory ledger retains replay results on its owning surface", "[control][data-factory]") {
	static_assert(!std::is_copy_constructible_v<Surface>);
	static_assert(!std::is_move_constructible_v<Surface>);
	Universe universe;
	const WorldId world = MakeWorld(universe, "surface-ledger-lifetime");
	engine::world::DataFactorySession session(universe);
	session.SetPauseParticipant([](WorldId, engine::world::DataFactoryPauseScope, bool, std::string &) {
		return true;
	});
	Surface original("test", "a suite");
	engine::control::test::Install(original, std::array{engine::control::test::DataFactory(session)});
	const auto lifecycle = session.Inspect("surface-ledger-lifetime");
	const json request{
		{"instance_id", "surface-ledger-lifetime"},
		{"expected_tick", lifecycle.Clock.Tick},
		{"expected_world_epoch", lifecycle.WorldEpoch},
		{"expected_world_version", lifecycle.WorldVersion},
		{"operation_id", "owning-surface-pause"}
	};
	const json paused = Called(original, "pause", request);
	CHECK(paused["status"] == "ok");
	CHECK(Called(original, "pause", request) == paused);
	CHECK(universe.StatisticsOf(world).Ticks == 0);
}

TEST_CASE(
	"data-factory render-only MCP tools distinguish pending from submitted", "[control][data-factory]"
) {
	Universe universe;
	MakeWorld(universe, "control-render-only");
	engine::world::DataFactorySession session(universe);
	session.SetPauseParticipant([](WorldId, engine::world::DataFactoryPauseScope, bool, std::string &) {
		return true;
	});
	Surface surface("test", "a suite");
	engine::control::test::Install(surface, std::array{engine::control::test::DataFactory(session)});
	const auto current = session.Inspect("control-render-only");
	Called(
		surface,
		"pause",
		json{
			{"instance_id", "control-render-only"},
			{"expected_tick", current.Clock.Tick},
			{"expected_world_epoch", current.WorldEpoch},
			{"expected_world_version", current.WorldVersion}
		}
	);
	const auto paused = session.Inspect("control-render-only");
	const json snapshot = Called(
		surface,
		"snapshot",
		json{
			{"instance_id", "control-render-only"},
			{"expected_tick", paused.Clock.Tick},
			{"expected_world_epoch", paused.WorldEpoch},
			{"expected_world_version", paused.WorldVersion}
		}
	);
	session.SetRenderOnlyPresenter([](const engine::world::DataFactoryRenderOnlyRequest &, std::string &) {
		return true;
	});
	const json request{
		{"instance_id", "control-render-only"},
		{"snapshot_id", snapshot["snapshot_id"]},
		{"temporal_history", "preserve"},
		{"expected_tick", paused.Clock.Tick},
		{"expected_world_epoch", paused.WorldEpoch},
		{"expected_world_version", paused.WorldVersion},
		{"operation_id", "render-1"}
	};
	const json pending = Called(surface, "render_only", request);
	CHECK(pending["status"] == "pending");
	CHECK(pending["temporal_history"] == "preserve");
	const json replayedPending = Called(surface, "render_only", request);
	CHECK(replayedPending["status"] == "pending");
	CHECK(replayedPending["operation_id"] == pending["operation_id"]);
	CHECK(replayedPending["detail"] == "render-only presentation is pending host submission");
	const uint64_t operation = pending["operation_id"];
	REQUIRE(
		session
			.CompleteRenderOnly({
				.InstanceId = "control-render-only",
				.OperationId = operation,
				.Submitted = true,
				.Detail = {},
			})
			.Status == engine::world::DataFactoryStatus::Ok
	);
	json laterRequest = request;
	laterRequest["operation_id"] = "render-2";
	const json later = Called(surface, "render_only", laterRequest);
	CHECK(later["status"] == "pending");
	const json replay = Called(surface, "render_only", request);
	CHECK(replay["status"] == "submitted");
	const json submitted = Called(
		surface, "poll_render_only", json{{"instance_id", "control-render-only"}, {"operation_id", operation}}
	);
	CHECK(submitted["status"] == "submitted");
	CHECK(
		submitted["detail"].get<std::string>().find("readback readiness is not tracked") != std::string::npos
	);
	REQUIRE(
		session
			.CompleteRenderOnly({
				.InstanceId = "control-render-only",
				.OperationId = later["operation_id"],
				.Submitted = true,
				.Detail = {},
			})
			.Status == engine::world::DataFactoryStatus::Ok
	);
	REQUIRE(
		session.Resume("control-render-only", paused.Clock.Tick).Status ==
		engine::world::DataFactoryStatus::Ok
	);
	CHECK(
		Called(
			surface,
			"poll_render_only",
			json{{"instance_id", "control-render-only"}, {"operation_id", operation}}
		)["status"] == "submitted"
	);
}

TEST_CASE("data-factory intervention is guarded, typed, and idempotent", "[control][data-factory]") {
	Universe universe;
	MakeWorld(universe, "control-intervention");
	engine::world::DataFactorySession session(universe);
	session.SetPauseParticipant([](WorldId, engine::world::DataFactoryPauseScope, bool, std::string &) {
		return true;
	});
	session.SetRehydrate([](Universe &, WorldId, std::string &) { return true; });
	std::vector<engine::world::DataFactoryIntervention> received;
	session.SetInterventionExecutor([&](Universe &,
										WorldId,
										std::span<const engine::world::DataFactoryIntervention> edits,
										std::string &) {
		received.assign(edits.begin(), edits.end());
		return true;
	});
	Surface surface("test", "a suite");
	engine::control::test::Install(surface, std::array{engine::control::test::DataFactory(session)});
	const auto current = session.Inspect("control-intervention");
	Called(
		surface,
		"pause",
		json{
			{"instance_id", "control-intervention"},
			{"expected_tick", current.Clock.Tick},
			{"expected_world_epoch", current.WorldEpoch},
			{"expected_world_version", current.WorldVersion}
		}
	);
	const auto paused = session.Inspect("control-intervention");
	const json snapshot = Called(
		surface,
		"snapshot",
		json{
			{"instance_id", "control-intervention"},
			{"expected_tick", paused.Clock.Tick},
			{"expected_world_epoch", paused.WorldEpoch},
			{"expected_world_version", paused.WorldVersion}
		}
	);
	const json request{
		{"instance_id", "control-intervention"},
		{"expected_tick", paused.Clock.Tick},
		{"expected_world_epoch", paused.WorldEpoch},
		{"expected_world_version", paused.WorldVersion},
		{"operation_id", "edit-1"},
		{"base_snapshot_id", snapshot["snapshot_id"]},
		{"changed_causes",
		 json::array(
			 {{{"target_id", "fixture/part"},
			   {"path", "attributes.Label"},
			   {"expected", "old"},
			   {"value", "new"}}}
		 )}
	};
	const json applied = Called(surface, "apply_intervention", request);
	CHECK(applied["world_version"] == paused.WorldVersion + 1);
	REQUIRE(received.size() == 1);
	CHECK(received[0].TargetId == "fixture/part");
	CHECK(received[0].Expected.Type == engine::world::DataFactoryInterventionValue::Kind::String);
	CHECK(received[0].Value.String == "new");
	CHECK(Called(surface, "apply_intervention", request) == applied);
}

TEST_CASE(
	"data-factory mutation ids are shared and audited across lifecycle and capture", "[control][data-factory]"
) {
	Universe universe;
	MakeWorld(universe, "cross-tool-policy");
	engine::world::DataFactorySession session(universe);
	session.SetPauseParticipant([](WorldId, engine::world::DataFactoryPauseScope, bool, std::string &) {
		return true;
	});
	auto bridge = std::make_shared<FakeCapture>();
	Surface surface("test", "a suite");
	engine::control::test::Install(
		surface,
		std::array{
			engine::control::test::DataFactory(session), engine::control::test::DataCapture(session, bridge)
		}
	);
	const auto before = session.Inspect("cross-tool-policy");
	CHECK(
		Called(
			surface,
			"pause",
			json{
				{"instance_id", "cross-tool-policy"},
				{"expected_tick", before.Clock.Tick},
				{"expected_world_epoch", before.WorldEpoch},
				{"expected_world_version", before.WorldVersion},
				{"operation_id", "shared-id"}
			}
		)["status"] == "ok"
	);

	bool failed = false;
	const json conflict = Called(
		surface,
		"capture",
		json{
			{"instance_id", "cross-tool-policy"},
			{"snapshot_id", "snapshot-1"},
			{"pipeline", "default_pbr"},
			{"capture_node", "capture"},
			{"view_slot", 0u},
			{"channels", json::array({"rgb_linear_hdr"})},
			{"temporal_history", "preserve"},
			{"operation_id", "shared-id"},
			{"expected_tick", before.Clock.Tick},
			{"expected_world_epoch", before.WorldEpoch},
			{"expected_world_version", before.WorldVersion}
		},
		failed
	);
	CHECK(failed);
	CHECK(conflict["error"].get<std::string>().starts_with("operation_id_conflict:"));

	const json audit = Called(surface, "data_factory_operation_audit", json{{"limit", 1u}});
	CHECK(audit["maximum_entries"] == engine::control::DataFactoryOperationLedger::MAXIMUM_ENTRIES);
	REQUIRE(audit["entries"].size() == 1);
	CHECK(audit["entries"][0]["tool"] == "pause");
	CHECK(audit["entries"][0]["operation_id"] == "shared-id");
	CHECK(audit["entries"][0]["status"] == "ok");
	CHECK_FALSE(audit["entries"][0].contains("arguments"));
}

TEST_CASE(
	"full operation ledger refuses a new lifecycle operation before world mutation", "[control][data-factory]"
) {
	Universe universe;
	engine::world::DataFactorySession session(universe);
	session.SetPauseParticipant([](WorldId, engine::world::DataFactoryPauseScope, bool, std::string &) {
		return true;
	});
	Surface surface("test", "a suite");
	engine::control::test::Install(surface, std::array{engine::control::test::DataFactory(session)});
	const json accepted{
		{"instance_id", "ledger-existing"},
		{"seed", 7u},
		{"tick_rate", 60.0},
		{"operation_id", "ledger-existing-create"},
	};
	const json created = Called(surface, "world_create", accepted);
	REQUIRE(created["status"] == "ok");
	for (size_t index = 1; index < engine::control::DataFactoryOperationLedger::MAXIMUM_ENTRIES; ++index) {
		surface.DataFactoryOperations()->Store(
			"pause", "ledger-fill-" + std::to_string(index), "{}", {{"status", "ok"}}, {}
		);
	}

	bool failed = false;
	CHECK(Called(surface, "world_create", accepted, failed) == created);
	CHECK_FALSE(failed);
	const json refused = Called(
		surface,
		"world_create",
		{{"instance_id", "ledger-refused"},
		 {"seed", 8u},
		 {"tick_rate", 60.0},
		 {"operation_id", "ledger-new-create"}},
		failed
	);
	CHECK(failed);
	CHECK(refused["error"].get<std::string>().starts_with("operation_id_capacity:"));
	CHECK_FALSE(universe.Find(Name("ledger-refused")).IsValid());
}

TEST_CASE(
	"capture option schemas match the reviewed complete discovery contracts",
	"[control][data-capture][discovery-schema]"
) {
	std::ifstream input(
		engine::testing::SourceRoot() / "mono.engine/control/tests" / "fixtures" / "DataCaptureSchemas.json"
	);
	REQUIRE(input.good());
	const json expected = json::parse(input).at("schemas");
	Universe universe;
	MakeWorld(universe, "capture-schema-world");
	engine::world::DataFactorySession session(universe);
	auto bridge = std::make_shared<FakeCapture>();
	Surface surface("test", "a suite");
	engine::control::test::Install(surface, std::array{engine::control::test::DataCapture(session, bridge)});
	const json first = Ask(surface, "tools/list").at("result").at("tools");
	CHECK(Ask(surface, "tools/list").at("result").at("tools") == first);
	for (const std::string_view name : {"capture_bundle", "capture_multi_camera"}) {
		const auto found = std::find_if(first.begin(), first.end(), [name](const json &row) {
			return row.at("name").get<std::string>() == name;
		});
		REQUIRE(found != first.end());
		// Full tree equality includes nested bounds, required fields and additional-property rules.
		CHECK(found->at("inputSchema") == expected.at(std::string(name)));
	}
}
