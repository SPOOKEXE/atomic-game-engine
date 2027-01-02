#include "RobloxImportJob.hpp"

#include "RobloxImportText.hpp"

#include <engine/effects/Registration.hpp>
#include <engine/game/Game.hpp>
#include <engine/script/SourceCache.hpp>

#include <algorithm>
#include <client/Scene.hpp>
#include <cstddef>
#include <exception>
#include <string_view>
#include <utility>

namespace studio {
	namespace {
		// How the time of opening a file splits, measured on a place of 600,000
		// instances.
		constexpr float READ_SHARE = 0.02f;
		constexpr float DECODE_SHARE = 0.80f;

		// How much of an import fills the world. The rest makes it ready to show.
		constexpr float BUILD_SHARE = 0.75f;

		// The view the place was saved with. Roblox keeps it as a `Camera` in
		// the workspace.
		std::optional<engine::core::CFrame> CameraOf(const engine::bake::RobloxModel &model) {
			for (const engine::bake::RobloxInstance &root : model.Roots) {
				if (root.ClassName != "Workspace") continue;
				for (const engine::bake::RobloxInstance &child : root.Children) {
					if (child.ClassName != "Camera") continue;
					for (const engine::bake::RobloxProperty &property : child.Properties) {
						if ((property.Name == "CFrame" || property.Name == "CoordinateFrame") &&
							property.Value.Kind() == engine::bake::RobloxValueKind::CFrame) {
							return property.Value.As<engine::core::CFrame>();
						}
					}
				}
			}
			return std::nullopt;
		}

		// The class tables are made once, on the thread that starts the work.
		void RegisterImportClasses() {
			engine::script::RegisterScriptComponents();
			engine::game::RegisterGameClasses();
			engine::effects::RegisterEffectClasses();
			client::RegisterClientComponents();
		}
	}

	const char *Describe(RobloxImportStage stage) {
		switch (stage) {
		case RobloxImportStage::Read:
			return "reading the file";
		case RobloxImportStage::Decode:
			return "decoding instances";
		case RobloxImportStage::Analyze:
			return "analysing classes, properties and scripts";
		case RobloxImportStage::Build:
			return "building the world";
		case RobloxImportStage::Settle:
			return "getting the world ready to show";
		}
		return "";
	}

	RobloxImportJob::~RobloxImportJob() {
		Cancel();
	}

	RobloxProgress RobloxImportJob::Report(RobloxImportStage stage, float from, float to) {
		Stage_.store(stage, std::memory_order_relaxed);
		Fraction_.store(from, std::memory_order_relaxed);
		return [this, from, to](float done) {
			Fraction_.store(from + (to - from) * std::clamp(done, 0.0f, 1.0f), std::memory_order_relaxed);
			return !Cancelled.load(std::memory_order_relaxed);
		};
	}

	template <class F> bool RobloxImportJob::Launch(RobloxImportStage first, F &&work) {
		if (Task != nullptr) return false;
		RegisterImportClasses();
		Cancelled.store(false, std::memory_order_relaxed);
		Stage_.store(first, std::memory_order_relaxed);
		Fraction_.store(0.0f, std::memory_order_relaxed);
		Failure_.clear();
		Analysed.reset();
		Built.reset();
		Task = std::make_unique<Running_>();
		Task->Ended = Task->Work.Start("studio.roblox-import", std::forward<F>(work));
		return true;
	}

	void RobloxImportJob::AnalyseModel(
		std::shared_ptr<const engine::bake::RobloxModel> model,
		const RobloxClassMappings &classes,
		const RobloxAssetMappings &assets,
		float from
	) {
		auto place = std::make_unique<RobloxAnalysedPlace>();
		const RobloxProgress progress = Report(RobloxImportStage::Analyze, from, 1.0f);
		place->Analysis = AnalyzeRobloxImport(*model, classes, progress);
		if (Stopped()) return;
		place->Choices = RobloxAssetChoices(*model, assets);
		place->Scripts = RobloxRojoSubjects(*model);
		place->Model = std::move(model);
		Analysed = std::move(place);
	}

	bool RobloxImportJob::Analyse(
		std::filesystem::path path, RobloxClassMappings classes, RobloxAssetMappings assets
	) {
		return Launch(
			RobloxImportStage::Read,
			[this, path = std::move(path), classes = std::move(classes), assets = std::move(assets)] {
				Report(RobloxImportStage::Read, 0.0f, READ_SHARE);
				std::vector<std::byte> bytes;
				if (!ReadBytes(path, bytes, Failure_)) return;
				auto model = std::make_shared<engine::bake::RobloxModel>();
				if (!engine::bake::ReadRobloxFile(
						bytes, *model, Failure_, Report(RobloxImportStage::Decode, READ_SHARE, DECODE_SHARE)
					)) {
					return;
				}
				bytes = {};
				AnalyseModel(std::move(model), classes, assets, DECODE_SHARE);
			}
		);
	}

	bool RobloxImportJob::Analyse(
		std::shared_ptr<const engine::bake::RobloxModel> model,
		RobloxClassMappings classes,
		RobloxAssetMappings assets
	) {
		return Launch(
			RobloxImportStage::Analyze,
			[this, model = std::move(model), classes = std::move(classes), assets = std::move(assets)] {
				AnalyseModel(model, classes, assets, 0.0f);
			}
		);
	}

	bool RobloxImportJob::Build(
		std::shared_ptr<const engine::bake::RobloxModel> model,
		RobloxAssetMappings assets,
		RobloxClassMappings classes,
		RobloxImportOptions options,
		engine::world::WorldSettings settings
	) {
		return Launch(
			RobloxImportStage::Build,
			[this,
			 model = std::move(model),
			 assets = std::move(assets),
			 classes = std::move(classes),
			 options = std::move(options),
			 settings]() mutable {
				options.Progress = Report(RobloxImportStage::Build, 0.0f, BUILD_SHARE);
				auto built = std::make_unique<RobloxBuiltPlace>();
				built->World = std::make_unique<engine::world::World>(engine::world::WorldId{}, settings);
				// While the world is empty, so that installing it moves nothing.
				client::ObservePresentation(built->World->Storage());
				if (!ImportRobloxPlace(
						built->World->Storage(), *model, assets, classes, built->Report, Failure_, options
					)) {
					return;
				}
				// Or the first frame would do it, with the window standing still.
				if (!client::SettlePresentation(
						built->World->Storage(), Report(RobloxImportStage::Settle, BUILD_SHARE, 1.0f)
					)) {
					return;
				}
				// All of it is new, which is no change to a world nobody has seen.
				built->World->Storage().ClearChanges();
				built->Camera = CameraOf(*model);
				Built = std::move(built);
			}
		);
	}

	void RobloxImportJob::Cancel() {
		Cancelled.store(true, std::memory_order_relaxed);
	}

	bool RobloxImportJob::Poll() {
		if (Freeing != nullptr) {
			Freeing->Poll();
			if (Freeing->Outstanding() == 0) Freeing.reset();
		}
		if (Task == nullptr) return false;
		Task->Work.Poll();
		if (!Task->Ended.Ready()) return false;
		try {
			(void)Task->Ended.Value();
		} catch (const std::exception &failure) {
			Failure_ = failure.what();
			Analysed.reset();
			Built.reset();
		}
		Task.reset();
		return true;
	}

	std::unique_ptr<RobloxAnalysedPlace> RobloxImportJob::TakeAnalysis() {
		return std::move(Analysed);
	}

	std::unique_ptr<RobloxBuiltPlace> RobloxImportJob::TakeBuilt() {
		return std::move(Built);
	}

	void RobloxImportJob::Release(std::shared_ptr<const engine::bake::RobloxModel> model) {
		if (model == nullptr) return;
		if (Freeing == nullptr) {
			Freeing = std::make_unique<engine::parallel::TaskScope>(
				"studio.roblox-release", engine::parallel::TaskLane::Background
			);
		}
		(void)Freeing->Start("studio.roblox-release", [model = std::move(model)]() mutable {
			model.reset();
		});
	}
}
