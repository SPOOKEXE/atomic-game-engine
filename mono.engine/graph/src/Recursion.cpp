#include <engine/graph/Recursion.hpp>
#include <engine/graph/RenderGraph.hpp>

#include <algorithm>
#include <cmath>

namespace engine::graph {
	const char *Describe(RecursionSource source) {
		switch (source) {
		case RecursionSource::Mirror:
			return "mirror";
		case RecursionSource::Portal:
			return "portal";
		case RecursionSource::Doorway:
			return "doorway";
		case RecursionSource::Camera:
			return "camera";
		}
		return "";
	}

	std::span<const RecursionSource> RecursionSourcesOf(core::Name kind) {
		static constexpr std::array CAPTURES{RecursionSource::Mirror, RecursionSource::Portal};
		static constexpr std::array DOORWAYS{RecursionSource::Doorway};
		static constexpr std::array CAMERAS{RecursionSource::Camera};
		static const core::Name CAPTURE("surface-capture"), WORMHOLES("wormholes"), GBUFFER("gbuffer"),
			FORWARD("forward");
		if (kind == CAPTURE) return CAPTURES;
		if (kind == WORMHOLES) return DOORWAYS;
		if (kind == GBUFFER || kind == FORWARD) return CAMERAS;
		return {};
	}

	bool TakesRecursionGraph(RecursionSource source) {
		return source == RecursionSource::Doorway || source == RecursionSource::Camera;
	}

	std::string RecursionSettingName(RecursionSource source, std::string_view part) {
		return std::string(RECURSION_SETTING) + Describe(source) + '.' + std::string(part);
	}

	bool NamesRecursionGraph(core::Name setting) {
		return setting.Text().starts_with(RECURSION_SETTING) && setting.Text().ends_with(".graph");
	}

	RecursionSettings RecursionOf(const Node &node, RecursionSource source) {
		const auto number = [&](std::string_view part, float fallback) {
			const float read = node.Number(core::Name(RecursionSettingName(source, part)), fallback);
			return std::isfinite(read) ? read : fallback;
		};
		RecursionSettings settings;
		const auto deepest = static_cast<float>(MAX_RECURSION_DEPTH[static_cast<size_t>(source)]);
		settings.Depth = static_cast<uint32_t>(std::clamp(number("depth", 0.0f), 0.0f, deepest));
		settings.Pixels = static_cast<uint64_t>(
			std::llround(double(std::clamp(number("budget", 0.0f), 0.0f, 1000.0f)) * 1.0e6)
		);
		settings.Scale = std::clamp(number("scale", 1.0f), LEAST_RECURSION_SCALE, 1.0f);
		if (TakesRecursionGraph(source)) {
			const std::string *inner = node.Parameter(core::Name(RecursionSettingName(source, "graph")));
			if (inner != nullptr && !inner->empty()) settings.Graph = core::Name(*inner);
		}
		return settings;
	}

	FrameRecursion RecursionOf(const RenderGraph &graph) {
		FrameRecursion recursion;
		std::array<bool, RECURSION_SOURCE_COUNT> stated{};
		for (uint32_t value = 1; value <= graph.Count(); value++) {
			const Node *node = graph.Find(NodeId{value});
			if (node == nullptr || !node->Enabled) continue;
			for (const RecursionSource source : RecursionSourcesOf(node->Kind)) {
				const auto index = static_cast<size_t>(source);
				if (stated[index]) continue;
				stated[index] = true;
				recursion[index] = RecursionOf(*node, source);
			}
		}
		return recursion;
	}
}
