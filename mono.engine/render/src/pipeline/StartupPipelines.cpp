#include "pipeline/StartupPipelines.hpp"

#include "resources/StartupCompilation.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/parallel/Jobs.hpp>

#include <exception>
#include <utility>

namespace engine::render {
	void StartupPipelines::Add(
		TargetPipeline &slot,
		std::string_view name,
		const SDL_GPUGraphicsPipelineCreateInfo &info,
		bool optional
	) {
		if (info.vertex_shader == nullptr || info.fragment_shader == nullptr) return;
		Row row;
		row.Name = name;
		row.Slot = &slot;
		row.Recipe = PipelineRecipe(info);
		row.Optional = optional;
		Rows.push_back(std::move(row));
	}

	void StartupPipelines::Add(std::string_view name, std::function<void()> build) {
		Row row;
		row.Name = name;
		row.Self = std::move(build);
		Rows.push_back(std::move(row));
	}

	void StartupPipelines::Make(Row &row) const {
		ENGINE_PROFILE_CAT("renderer.create startup pipeline", core::ProfileCategory::Render);
		if (Progress != nullptr) Progress->Start(row.Name);
		if (row.Self) {
			row.Self();
		} else {
			row.Built = SDL_CreateGPUGraphicsPipeline(Device, &row.Recipe.Info);
			if (row.Built == nullptr) row.Error = SDL_GetError();
		}
		if (Progress != nullptr) Progress->Finish(row.Name);
	}

	void StartupPipelines::Build(bool serial) {
		if (Progress != nullptr) Progress->Plan(Rows.size());
		std::exception_ptr stopped;
		try {
			parallel::Jobs::For(
				serial ? parallel::JobContext::Serial : parallel::JobContext::Threaded,
				Rows.size(),
				1,
				[&](size_t first, size_t last) {
					for (size_t index = first; index < last; ++index)
						Make(Rows[index]);
				},
				2
			);
		} catch (...) {
			stopped = std::current_exception();
		}
		for (Row &row : Rows) {
			if (row.Slot == nullptr) continue;
			*row.Slot = Graphics.Keep(row.Built, std::move(row.Recipe));
			// Empty for a pipeline a cancellation left untried.
			if (row.Error.empty()) continue;
			if (row.Optional)
				ENGINE_WARN("{} unavailable: {}", row.Name, row.Error);
			else
				ENGINE_ERROR("{}: {}", row.Name, row.Error);
		}
		Rows.clear();
		if (stopped) std::rethrow_exception(stopped);
	}
}
