#pragma once

#include <engine/core/Name.hpp>
#include <engine/render/pipeline/PipelineReaders.hpp>

#include <algorithm>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

namespace engine::render::bench {
	// Milliseconds the device spent in each pass, over some frames.
	class PassCosts {
	  public:
		explicit PassCosts(Renderer &renderer) : Times(renderer) {}

		// Call after each frame.
		// @param kept Whether its times count. The frames before are for the device to settle.
		void Take(bool kept) {
			if (!Times.Update() || !kept) return;
			double all = 0.0;
			for (const auto &[pass, took] : Times.Gpu()) {
				Passes[std::string(core::Name::FromId(pass).Text())].push_back(took);
				all += took;
			}
			Passes["all"].push_back(all);
		}

		// One line for each pass, "pass <what> <name> <middle> <fastest tenth> <frames>", and starts again.
		void Print(const char *what) {
			for (auto &[name, spent] : Passes) {
				std::ranges::sort(spent);
				std::printf(
					"pass %s %s %.4f %.4f %zu\n",
					what,
					name.c_str(),
					spent[spent.size() / 2],
					spent[spent.size() / 10],
					spent.size()
				);
			}
			std::fflush(stdout);
			Passes.clear();
		}

		size_t Frames() const {
			const auto all = Passes.find("all");
			return all == Passes.end() ? 0 : all->second.size();
		}

	  private:
		RenderPassTimes Times;
		std::map<std::string, std::vector<double>> Passes;
	};
}
