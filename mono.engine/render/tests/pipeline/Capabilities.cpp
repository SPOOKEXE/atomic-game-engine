#include "RenderTypes.hpp"

#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/pipeline/Capabilities.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.render.capabilities")
TEST_DEPENDS("engine.graph.pipelinecatalogue")

namespace engine::render::tests {

	TEST_CASE(
		"capability checks name each mandatory feature and accept missing timestamps",
		"[render][capabilities]"
	) {
		DeviceCaps caps;
		graph::NodeRequirements needs;

		needs.Compute = true;
		CHECK(CheckCapabilities(caps, needs).Status == CapabilityStatus::MissingCompute);
		caps.HasCompute = true;

		needs.StorageTextures = true;
		CHECK(CheckCapabilities(caps, needs).Status == CapabilityStatus::MissingStorageTextures);
		caps.HasStorageTextures = true;

		needs.IndirectDraws = true;
		CHECK(CheckCapabilities(caps, needs).Status == CapabilityStatus::MissingIndirectDraws);
		caps.HasIndirectDraws = true;

		needs.ColourTargets = 1;
		CHECK(CheckCapabilities(caps, needs).Status == CapabilityStatus::InsufficientColourTargets);
		caps.MaxColourTargets = 1;

		needs.Formats = {graph::ResourceFormat::RGBA16F};
		const CapabilityCheck missingFormat = CheckCapabilities(caps, needs);
		CHECK(missingFormat.Status == CapabilityStatus::MissingFormat);
		CHECK(missingFormat.Format == graph::ResourceFormat::RGBA16F);

		caps.Formats.push_back(graph::ResourceFormat::RGBA16F);
		CHECK(CheckCapabilities(caps, needs).Accepted());

		// Timestamps are useful rather than mandatory.
		needs.TimestampsUseful = true;
		CHECK_FALSE(caps.HasTimestamps);
		CHECK(CheckCapabilities(caps, needs).Accepted());
	}

	TEST_CASE("render feature support follows device requirements", "[render][capabilities]") {
		DeviceCaps caps;
		CHECK(SupportedRenderFeatures(caps) == 0);

		caps.Formats.push_back(graph::ResourceFormat::RGBA8);
		uint32_t supported = SupportedRenderFeatures(caps);
		CHECK((supported & scene::FeatureBit(scene::RenderFeature::Shadows)) != 0);
		CHECK((supported & scene::FeatureBit(scene::RenderFeature::PostProcessing)) != 0);
		CHECK((supported & scene::FeatureBit(scene::RenderFeature::ComputeEffects)) == 0);
		CHECK((supported & scene::FeatureBit(scene::RenderFeature::OcclusionCulling)) == 0);
		CHECK((supported & scene::FeatureBit(scene::RenderFeature::RayTracing)) == 0);

		caps.HasCompute = true;
		caps.HasStorageTextures = true;
		caps.HasIndirectDraws = true;
		supported = SupportedRenderFeatures(caps);
		CHECK((supported & scene::FeatureBit(scene::RenderFeature::ComputeEffects)) != 0);
		// Nothing reads these, so no device gives them.
		for (const auto unread :
			 {scene::RenderFeature::MotionVectors,
			  scene::RenderFeature::RayTracing,
			  scene::RenderFeature::OcclusionCulling,
			  scene::RenderFeature::TwoSided})
			CHECK((supported & scene::FeatureBit(unread)) == 0);
	}

	TEST_CASE("default pipeline tiers retain exact fallthrough causes", "[render][capabilities]") {
		DeviceCaps caps;
		caps.HasIndirectDraws = true;
		caps.MaxColourTargets = 8;
		caps.Formats = {
			graph::ResourceFormat::RGBA8,
			graph::ResourceFormat::RGBA8_SRGB,
			graph::ResourceFormat::RGB10A2,
			graph::ResourceFormat::RG16F,
			graph::ResourceFormat::RGBA16F,
			graph::ResourceFormat::R32F,
			graph::ResourceFormat::D24S8,
			graph::ResourceFormat::D32F,
		};

		const PipelineTierDecision tierB = ChooseDefaultPipeline(caps);
		CHECK(tierB.Tier == DefaultPipelineTier::B);
		REQUIRE(tierB.Fallthrough.size() == 1);
		CHECK(tierB.Fallthrough[0].Tier == DefaultPipelineTier::A);
		CHECK(tierB.Fallthrough[0].Cause.Status == CapabilityStatus::MissingCompute);

		caps.HasCompute = true;
		caps.HasStorageTextures = true;
		caps.MaxColourTargets = 7;
		const PipelineTierDecision limitedTargets = ChooseDefaultPipeline(caps);
		CHECK(limitedTargets.Tier == DefaultPipelineTier::C);
		REQUIRE(limitedTargets.Fallthrough.size() == 2);
		CHECK(limitedTargets.Fallthrough[0].Cause.Status == CapabilityStatus::InsufficientColourTargets);
		CHECK(limitedTargets.Fallthrough[1].Cause.Status == CapabilityStatus::InsufficientColourTargets);

		caps.MaxColourTargets = 8;
		caps.Formats.erase(std::find(caps.Formats.begin(), caps.Formats.end(), graph::ResourceFormat::RG16F));
		const PipelineTierDecision missingUvFormat = ChooseDefaultPipeline(caps);
		CHECK(missingUvFormat.Tier == DefaultPipelineTier::C);
		REQUIRE(missingUvFormat.Fallthrough.size() == 2);
		CHECK(missingUvFormat.Fallthrough[0].Cause.Status == CapabilityStatus::MissingFormat);
		CHECK(missingUvFormat.Fallthrough[0].Cause.Format == graph::ResourceFormat::RG16F);
		CHECK(missingUvFormat.Fallthrough[1].Cause.Status == CapabilityStatus::MissingFormat);

		caps.Formats.push_back(graph::ResourceFormat::RG16F);
		caps.HasIndirectDraws = false;
		const PipelineTierDecision tierC = ChooseDefaultPipeline(caps);
		CHECK(tierC.Tier == DefaultPipelineTier::C);
		REQUIRE(tierC.Fallthrough.size() == 2);
		CHECK(tierC.Fallthrough[1].Tier == DefaultPipelineTier::B);
		CHECK(tierC.Fallthrough[1].Cause.Status == CapabilityStatus::MissingIndirectDraws);
	}

	TEST_CASE("graph scene depth allocates in the depth format the device has", "[render][capabilities]") {
		// An AMD Vulkan driver: D32_FLOAT and D32_FLOAT_S8_UINT, no D24 formats.
		const auto amd = [](SDL_GPUTextureFormat format) {
			return format == SDL_GPU_TEXTUREFORMAT_D32_FLOAT ||
				   format == SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT;
		};
		const SDL_GPUTextureFormat depth = ChooseDepthFormat(amd);
		CHECK(depth == SDL_GPU_TEXTUREFORMAT_D32_FLOAT);
		CHECK(DeviceFormat(graph::ResourceFormat::D24S8, depth) == SDL_GPU_TEXTUREFORMAT_D32_FLOAT);
		CHECK(DeviceFormat(graph::ResourceFormat::D32F, depth) == SDL_GPU_TEXTUREFORMAT_D32_FLOAT);

		const auto d24Only = [](SDL_GPUTextureFormat format) {
			return format == SDL_GPU_TEXTUREFORMAT_D24_UNORM;
		};
		CHECK(ChooseDepthFormat(d24Only) == SDL_GPU_TEXTUREFORMAT_D24_UNORM);
		CHECK(
			DeviceFormat(graph::ResourceFormat::D24S8, ChooseDepthFormat(d24Only)) ==
			SDL_GPU_TEXTUREFORMAT_D24_UNORM
		);
		// Every format a document can name has a device format of its own.
		std::vector<SDL_GPUTextureFormat> seen;
		for (uint8_t value = 0; value <= static_cast<uint8_t>(graph::LAST_RESOURCE_FORMAT); ++value) {
			const auto format = static_cast<graph::ResourceFormat>(value);
			INFO(graph::Describe(format));
			const SDL_GPUTextureFormat device = DeviceFormat(format, SDL_GPU_TEXTUREFORMAT_D24_UNORM);
			CHECK(device != SDL_GPU_TEXTUREFORMAT_INVALID);
			CHECK(std::find(seen.begin(), seen.end(), device) == seen.end());
			seen.push_back(device);
		}

		const auto none = [](SDL_GPUTextureFormat) { return false; };
		CHECK(ChooseDepthFormat(none) == SDL_GPU_TEXTUREFORMAT_D16_UNORM);
	}

	TEST_CASE("the non-compute default removes environment compute producers", "[render][capabilities]") {
		const graph::PipelineDocument reduced = graph::FlatDocument(graph::DefaultPbrTierBDocument());
		for (const graph::Edit &edit : reduced.Edits()) {
			CHECK(edit.Name != core::Name("environment-sky"));
			CHECK(edit.Name != core::Name("environment-clouds"));
			CHECK(edit.NodeKind != core::Name("skybox-compute"));
			CHECK(edit.NodeKind != core::Name("clouds-compute"));
		}
	}
}
