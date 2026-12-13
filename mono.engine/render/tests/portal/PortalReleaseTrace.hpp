#pragma once

#include <engine/render/Renderer.hpp>
#include <engine/render/pipeline/PipelineReaders.hpp>

#include <algorithm>
#include <cstdint>
#include <vector>

namespace engine::render::test_support {
	// Records one renderer's image releases from here to the end of the scope.
	struct PortalReleaseTrace {
		explicit PortalReleaseTrace(Renderer &renderer)
			: Scope(renderer), Start(LatestRenderRecord(renderer)) {}
		PortalReleaseTrace(const PortalReleaseTrace &) = delete;
		PortalReleaseTrace &operator=(const PortalReleaseTrace &) = delete;

		std::vector<RenderReleaseRecord> Calls() const {
			return RenderReleaseRecords(Scope.Owner(), Start);
		}
		size_t Count(RenderRelease release, uint64_t token) const {
			return std::ranges::count_if(Calls(), [&](const RenderReleaseRecord &call) {
				return call.Release == release && call.Token == token;
			});
		}
		size_t AppliedCount(RenderRelease release, uint64_t token) const {
			return std::ranges::count_if(Calls(), [&](const RenderReleaseRecord &call) {
				return call.Release == release && call.Token == token && call.Applied;
			});
		}

	  private:
		RenderHookScope Scope;
		uint64_t Start = 0;
	};
}
