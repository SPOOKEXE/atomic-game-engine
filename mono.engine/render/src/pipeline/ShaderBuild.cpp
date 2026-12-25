#include "pipeline/ShaderBuild.hpp"

#include "resources/MaterialSamplerAdmission.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/msl/Translate.hpp>
#include <engine/parallel/Jobs.hpp>

#include <algorithm>
#include <exception>
#include <utility>

namespace engine::render {
	ShaderBuild::~ShaderBuild() {
		for (const Pipeline &pipeline : Pipelines)
			if (pipeline.Built != nullptr) SDL_ReleaseGPUGraphicsPipeline(Device, pipeline.Built);
		for (const Program &program : Programs)
			if (!program.Shared && program.Shader != nullptr) SDL_ReleaseGPUShader(Device, program.Shader);
	}

	// What was held goes with `other`.
	ShaderBuild &ShaderBuild::operator=(ShaderBuild &&other) noexcept {
		std::swap(Device, other.Device);
		std::swap(Binary, other.Binary);
		std::swap(Subject, other.Subject);
		std::swap(Programs, other.Programs);
		std::swap(Pipelines, other.Pipelines);
		std::swap(Behind, other.Behind);
		return *this;
	}

	size_t ShaderBuild::AddProgram(Program program) {
		Programs.push_back(std::move(program));
		return Programs.size() - 1;
	}

	void ShaderBuild::AddPipeline(
		TargetPipeline &slot, const SDL_GPUGraphicsPipelineCreateInfo &info, size_t vertex, size_t fragment
	) {
		Pipelines.push_back({&slot, vertex, fragment, PipelineRecipe(info), nullptr, {}, Pipelines.size()});
	}

	void ShaderBuild::AddTwins(TargetFormats kept, TargetFormats stored) {
		for (size_t index = 0, count = Pipelines.size(); index < count; ++index) {
			if (Pipelines[index].Of != index || TargetFormatsOf(Pipelines[index].Recipe.Info) != kept)
				continue;
			const bool held = std::ranges::any_of(Pipelines, [&](const Pipeline &other) {
				return other.Of == index && TargetFormatsOf(other.Recipe.Info) == stored;
			});
			if (held) continue;
			Pipelines.push_back(
				{nullptr,
				 Pipelines[index].Vertex,
				 Pipelines[index].Fragment,
				 Pipelines[index].Recipe.For(stored),
				 nullptr,
				 {},
				 index}
			);
		}
	}

	void ShaderBuild::Make(Program &program) const {
		if (program.Shader != nullptr || !program.Error.empty()) return;
		if (program.Material)
			if (auto failure = AdmitMaterialSamplers(program.Words)) {
				program.Error = std::move(*failure);
				return;
			}
		// **The counts are the interface.** A shader object carries its sampler and
		// buffer counts rather than the pipeline doing so, so a module declaring
		// others binds and silently reads nothing.
		if (auto refused = AdmitShaderSlots(program.Words, program.Stage, program.Slots)) {
			program.Error = std::move(*refused);
			return;
		}
		// **The runtime half of the translation, and it is the half a build step
		// cannot do.** A `ShaderScript` does not exist when the engine's shaders are
		// compiled, so a device that takes MSL gets nothing unless this translates one
		// while the engine runs, with the function `mono.tools/shadercross` calls.
		const bool toMsl = Binary.Form == resources::ShaderForm::Msl;
		std::string translated;
		if (toMsl) {
			msl::Translation result = msl::Translate(program.Words);
			if (result.Failed) {
				program.Error = "cannot be translated to MSL: " + result.Error;
				return;
			}
			translated = std::move(result.Source);
		}
		SDL_GPUShaderCreateInfo info{};
		// Metal's backend reads the source with `initWithBytes:length:`, so the
		// length is the text and not the text plus its terminator.
		info.code = toMsl ? reinterpret_cast<const Uint8 *>(translated.data())
						  : reinterpret_cast<const Uint8 *>(program.Words.data());
		info.code_size = toMsl ? translated.size() : program.Words.size_bytes();
		info.entrypoint = Binary.EntryPoint;
		info.format = Binary.Format;
		info.stage =
			program.Stage == ShaderStage::Vertex ? SDL_GPU_SHADERSTAGE_VERTEX : SDL_GPU_SHADERSTAGE_FRAGMENT;
		info.num_samplers = program.Slots.Samplers;
		info.num_storage_buffers = program.Slots.StorageBuffers;
		info.num_uniform_buffers = program.Slots.Uniforms;
		program.Shader = SDL_CreateGPUShader(Device, &info);
		// SDL's error string is per thread, so each failure keeps its own.
		if (program.Shader == nullptr) program.Error = SDL_GetError();
	}

	void ShaderBuild::Make(Pipeline &pipeline) const {
		pipeline.Recipe.Info.vertex_shader = Programs[pipeline.Vertex].Shader;
		pipeline.Recipe.Info.fragment_shader = Programs[pipeline.Fragment].Shader;
		pipeline.Built = SDL_CreateGPUGraphicsPipeline(Device, &pipeline.Recipe.Info);
		if (pipeline.Built == nullptr) pipeline.Error = SDL_GetError();
	}

	bool ShaderBuild::Refused() const {
		return std::ranges::any_of(Programs, [](const Program &program) {
			return program.Shader == nullptr;
		});
	}

	void ShaderBuild::RunAll(std::span<ShaderBuild *const> builds) {
		if (builds.empty()) return;
		ENGINE_PROFILE_CAT("shader builds", core::ProfileCategory::Render);
		// **One batch for every shader, not one each.** Each pipeline is a driver
		// compile, and a batch waits for its slowest: a cold driver cache costs that
		// wait once instead of once per shader. The Metal path keeps one thread.
		const auto context = builds.front()->Binary.Form == resources::ShaderForm::Msl
								 ? parallel::JobContext::Serial
								 : parallel::JobContext::Threaded;
		const auto each = [&]<class Row>(const std::vector<std::pair<ShaderBuild *, Row *>> &rows) {
			const auto make = [&](size_t first, size_t last) {
				for (size_t index = first; index < last; ++index)
					rows[index].first->Make(*rows[index].second);
			};
			parallel::Jobs::For(context, rows.size(), 1, make, 2);
		};
		std::vector<std::pair<ShaderBuild *, Program *>> programs;
		for (ShaderBuild *build : builds)
			for (Program &program : build->Programs)
				programs.emplace_back(build, &program);
		each(programs);
		std::vector<std::pair<ShaderBuild *, Pipeline *>> pipelines;
		for (ShaderBuild *build : builds)
			for (Pipeline &pipeline : build->Pipelines)
				if (!build->Refused()) pipelines.emplace_back(build, &pipeline);
		each(pipelines);
	}

	void ShaderBuild::MakePiece(size_t piece) {
		std::string *error = nullptr;
		try {
			if (piece < Programs.size()) {
				error = &Programs[piece].Error;
				Make(Programs[piece]);
			} else if (!Refused()) {
				Pipeline &pipeline = Pipelines[piece - Programs.size()];
				error = &pipeline.Error;
				Make(pipeline);
			}
		} catch (const std::exception &failure) {
			// A piece that is never finished would be waited for without end.
			if (error != nullptr) *error = failure.what();
		}
		Behind.Finish(piece);
	}

	void ShaderBuild::RunBehind(parallel::TaskScope &scope, const std::shared_ptr<ShaderBuild> &build) {
		const size_t programs = build->Programs.size();
		build->Behind = SharedWork(programs + build->Pipelines.size());
		// **A task reads the rows only under a piece it took**, as the renderer's thread
		// empties them once every piece is done, whoever did it.
		(void)scope.Start("render.shader-programs", [&scope, build, programs] {
			for (size_t piece = 0; piece < programs; ++piece)
				if (build->Behind.Take(piece)) build->MakePiece(piece);
			// Whoever has the others goes on to the pipelines, see `Finish`.
			if (!build->Behind.Done(0, programs)) return;
			for (size_t piece = programs; piece < build->Behind.Size(); ++piece)
				(void)scope.Start("render.shader-pipeline", [build, piece] {
					if (build->Behind.Take(piece)) build->MakePiece(piece);
				});
		});
	}

	void ShaderBuild::Finish(std::span<const std::shared_ptr<ShaderBuild>> builds) {
		if (builds.empty()) return;
		ENGINE_PROFILE_CAT("shader builds left", core::ProfileCategory::Render);
		using Piece = std::pair<ShaderBuild *, size_t>;
		std::vector<Piece> mine, others;
		for (const bool pipelines : {false, true}) {
			mine.clear();
			others.clear();
			for (const std::shared_ptr<ShaderBuild> &build : builds) {
				const size_t programs = build->Programs.size();
				const size_t last = pipelines ? build->Behind.Size() : programs;
				for (size_t piece = pipelines ? programs : 0; piece < last; ++piece)
					(build->Behind.Take(piece) ? mine : others).emplace_back(build.get(), piece);
			}
			const auto make = [&](size_t first, size_t last) {
				for (size_t index = first; index < last; ++index)
					mine[index].first->MakePiece(mine[index].second);
			};
			parallel::Jobs::For(mine.size(), 1, make, 2);
			for (const auto &[build, piece] : others)
				build->Behind.Wait(piece);
		}
	}

	bool ShaderBuild::Accepted() const {
		for (const Program &program : Programs)
			if (program.Shader == nullptr) {
				ENGINE_ERROR("{}{}: {}", Subject, program.Suffix, program.Error);
				return false;
			}
		for (const Pipeline &pipeline : Pipelines)
			if (pipeline.Slot != nullptr && pipeline.Built == nullptr) {
				ENGINE_ERROR("{} pipeline: {}", Subject, pipeline.Error);
				return false;
			}
		return true;
	}

	bool ShaderBuild::Take(TargetPipelines &graphics) {
		if (!Accepted()) return false;
		for (Pipeline &pipeline : Pipelines)
			if (pipeline.Slot != nullptr)
				*pipeline.Slot = graphics.Keep(pipeline.Built, std::move(pipeline.Recipe));
			else if (pipeline.Built != nullptr)
				graphics.KeepTwin(
					*Pipelines[pipeline.Of].Slot, TargetFormatsOf(pipeline.Recipe.Info), pipeline.Built
				);
		// The kept recipes hold on to the shaders they were made of.
		for (const Program &program : Programs)
			if (!program.Shared) graphics.ReleaseShader(program.Shader);
		Pipelines.clear();
		Programs.clear();
		return true;
	}
}
