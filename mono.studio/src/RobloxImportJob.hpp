#pragma once

// Reads, analyses and builds a Roblox place away from the editor's frame.
//
// A place can hold hundreds of thousands of instances, which takes seconds to
// decode and seconds again to build. Both run as one background task, so the
// panel keeps drawing and can say how far they are and stop them. The task owns
// everything it writes until it ends: the decoded model is handed over whole,
// and a world is built in storage no universe knows of yet.

#include <engine/bake/RobloxModel.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/world/World.hpp>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <studio/RobloxImport.hpp>
#include <vector>

namespace studio {
	// What a running job is busy with.
	enum class RobloxImportStage : uint8_t { Read, Decode, Analyze, Build, Settle };

	// The stage in the words the panel shows.
	const char *Describe(RobloxImportStage stage);

	// A decoded place and everything the panel shows about it.
	struct RobloxAnalysedPlace {
		std::shared_ptr<const engine::bake::RobloxModel> Model;
		RobloxImportAnalysis Analysis;
		std::vector<RobloxAssetChoice> Choices;
		std::vector<RobloxRojoSubject> Scripts;
	};

	// A place built into a world of its own, ready for `Universe::Install`.
	struct RobloxBuiltPlace {
		std::unique_ptr<engine::world::World> World;
		RobloxImportResult Report;
		// Where the place's own camera stood when it was saved, if it had one.
		std::optional<engine::core::CFrame> Camera;
	};

	// One piece of import work at a time, on a background task.
	//
	// The owner starts it, calls `Poll` each frame, and takes the result when
	// `Poll` says the work ended. Every member is for the owner's thread.
	class RobloxImportJob {
	  public:
		RobloxImportJob() = default;
		// Stops running work and waits for it to let go.
		~RobloxImportJob();
		RobloxImportJob(const RobloxImportJob &) = delete;
		RobloxImportJob &operator=(const RobloxImportJob &) = delete;

		// Reads and analyses the file at `path`. False when work is running.
		bool Analyse(std::filesystem::path path, RobloxClassMappings classes, RobloxAssetMappings assets);

		// Analyses a decoded model again, for changed class mappings. The result
		// names the same model. False when work is running.
		bool Analyse(
			std::shared_ptr<const engine::bake::RobloxModel> model,
			RobloxClassMappings classes,
			RobloxAssetMappings assets
		);

		// Builds `model` into a world with `settings`. False when work is running.
		bool Build(
			std::shared_ptr<const engine::bake::RobloxModel> model,
			RobloxAssetMappings assets,
			RobloxClassMappings classes,
			RobloxImportOptions options,
			engine::world::WorldSettings settings
		);

		// Asks running work to stop. `Poll` still reports its end.
		void Cancel();

		bool Running() const {
			return Task != nullptr;
		}

		// Moves the work along. True once, on the call that finds it ended.
		bool Poll();

		RobloxImportStage Stage() const {
			return Stage_.load(std::memory_order_relaxed);
		}

		// How far all of the work is, from 0 to 1.
		float Fraction() const {
			return Fraction_.load(std::memory_order_relaxed);
		}

		// Results of work that ended, empty when it failed. `Failure` says why,
		// and `Stopped` whether that was `Cancel`.
		//@{
		std::unique_ptr<RobloxAnalysedPlace> TakeAnalysis();
		std::unique_ptr<RobloxBuiltPlace> TakeBuilt();
		const std::string &Failure() const {
			return Failure_;
		}
		bool Stopped() const {
			return Cancelled.load(std::memory_order_relaxed);
		}
		//@}

		// Frees a model nobody looks at any more without holding a frame for it:
		// a large one is millions of small blocks.
		void Release(std::shared_ptr<const engine::bake::RobloxModel> model);

	  private:
		struct Running_ {
			engine::parallel::Arrival<> Ended{"roblox import"};
			engine::parallel::TaskScope Work{
				"studio.roblox-import",
				engine::parallel::TaskLane::Background,
				engine::core::ProfileCategory::Assets
			};
		};

		// Says how far a stage is and whether to go on.
		RobloxProgress Report(RobloxImportStage stage, float from, float to);
		template <class F> bool Launch(RobloxImportStage first, F &&work);
		void AnalyseModel(
			std::shared_ptr<const engine::bake::RobloxModel> model,
			const RobloxClassMappings &classes,
			const RobloxAssetMappings &assets,
			float from
		);

		std::atomic<bool> Cancelled{false};
		std::atomic<float> Fraction_{0.0f};
		std::atomic<RobloxImportStage> Stage_{RobloxImportStage::Read};
		std::string Failure_;
		std::unique_ptr<RobloxAnalysedPlace> Analysed;
		std::unique_ptr<RobloxBuiltPlace> Built;
		// Last, so that their tasks end before what the tasks write goes.
		std::unique_ptr<engine::parallel::TaskScope> Freeing;
		std::unique_ptr<Running_> Task;
	};
}
