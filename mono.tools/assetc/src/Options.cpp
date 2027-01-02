#include <engine/assets/DeliveryProfile.hpp>
#include <engine/assets/Texture.hpp>
#include <engine/assets/WorkLog.hpp>
#include <engine/core/Arguments.hpp>
#include <engine/core/Log.hpp>

#include <algorithm>
#include <assetc/ImageGraph.hpp>
#include <assetc/Options.hpp>
#include <span>

namespace assetc {

	namespace {
		// `desktop,mobile,vr`, or `all`.
		bool ReadProfiles(
			std::string_view list, std::vector<engine::assets::DeliveryProfile> &out, std::string &failure
		) {
			out.clear();
			if (list == "all") {
				const auto every = engine::assets::VariantProfiles();
				out.assign(every.begin(), every.end());
				return true;
			}
			while (!list.empty()) {
				const size_t comma = std::min(list.find(','), list.size());
				const std::string_view word = list.substr(0, comma);
				list.remove_prefix(std::min(comma + 1, list.size()));
				const auto profile = engine::assets::DeliveryProfileOf(word);
				if (!profile || *profile == engine::assets::DeliveryProfile::Base) {
					failure =
						"--profiles takes desktop, mobile, vr or all, and not '" + std::string(word) + "'";
					return false;
				}
				if (std::find(out.begin(), out.end(), *profile) == out.end()) out.push_back(*profile);
			}
			// One order, so two spellings of a list share their cooks.
			std::sort(out.begin(), out.end());
			return true;
		}

		// Names the sources that took the most processor time, for a run that no
		// Studio panel can watch because it is a process of its own.
		void LogDearest() {
			constexpr size_t NAMED = 5;
			const engine::assets::WorkPage page = engine::assets::WorkLog::Process().Read(0);
			const engine::assets::WorkBreakdown cost =
				engine::assets::BreakDown(page.Samples, {0, UINT64_MAX});
			std::string named;
			for (size_t index = 0; index < std::min(NAMED, cost.Assets.size()); index++) {
				const engine::assets::WorkAssetCost &asset = cost.Assets[index];
				named += (named.empty() ? "" : ", ") + asset.Asset + " " +
						 std::to_string(static_cast<uint64_t>(asset.Total.CpuNanoseconds / 1e6)) + " ms";
			}
			if (named.empty()) return;
			const bool whole = page.Samples.size() < engine::assets::WorkLog::SAMPLES;
			ENGINE_INFO(
				"bake: most processor time{}: {}", whole ? "" : " among the last pieces of work", named
			);
		}
	}

	void DeclareCookOptions(engine::core::Arguments &arguments) {
		arguments.Value(
			"cache", "DIR", "Keep finished cooks here, and cook again only what changed ('none' for no cache)"
		);
		arguments.Value(
			"profiles", "LIST", "Also write copies for these machines: desktop, mobile, vr or all"
		);
		arguments.Value(
			"mobile-texture", "PIXELS", "The largest texture side a phone is given (default: 1024, 0 for any)"
		);
		arguments.Value(
			"shrink-maps",
			"TIMES",
			"Keep normal, roughness and the other number maps of a material 2 or 4 times smaller a side "
			"(default: 1)"
		);
		arguments.Flag(
			"mesh-lods", "Also write each model's levels of detail, so clients need not build them"
		);
		arguments.Value("report", "FILE", "Write the counts, assets and findings of the run as JSON");
	}

	bool ReadCookOptions(const engine::core::Arguments &arguments, Settings &settings, std::string &failure) {
		if (const auto cache = arguments.Get("cache"))
			settings.Cache = *cache == "none" ? std::filesystem::path() : std::filesystem::path(*cache);
		if (const auto profiles = arguments.Get("profiles"))
			if (!ReadProfiles(*profiles, settings.Profiles, failure)) return false;
		const int64_t side = arguments.GetInteger("mobile-texture", settings.MobileTexture);
		if (side < 0 || side > static_cast<int64_t>(engine::assets::Texture::MAXIMUM_DIMENSION)) {
			failure = "--mobile-texture must be between 0 and " +
					  std::to_string(engine::assets::Texture::MAXIMUM_DIMENSION);
			return false;
		}
		settings.MobileTexture = static_cast<uint32_t>(side);
		const int64_t shrink = arguments.GetInteger("shrink-maps", settings.MapShrink);
		if (shrink != 1 && shrink != 2 && shrink != 4) {
			failure = "--shrink-maps must be 1, 2 or 4";
			return false;
		}
		settings.MapShrink = static_cast<uint32_t>(shrink);
		if (arguments.Has("mesh-lods")) settings.MeshLods = true;
		return true;
	}

	bool FinishCook(const engine::core::Arguments &arguments, const Report &report) {
		LogNotes(report);
		ENGINE_INFO(
			"bake: {} source(s) cooked, {} reused; {} file(s) written, {} already right, {} removed; {} "
			"failed, {} refused",
			report.Cooked,
			report.Reused,
			report.Written,
			report.Unchanged,
			report.Removed,
			report.Failures,
			report.Refused
		);
		if (report.Cooked > 0) LogDearest();
		const auto path = arguments.Get("report");
		if (!path) return true;
		const std::string text = ReportJson(report);
		std::string failure;
		if (PublishImageGraphTexture(
				std::filesystem::absolute(std::filesystem::path(*path)),
				std::as_bytes(std::span(text.data(), text.size())),
				failure
			))
			return true;
		ENGINE_ERROR("bake: cannot write the report to {}", *path);
		return false;
	}
}
