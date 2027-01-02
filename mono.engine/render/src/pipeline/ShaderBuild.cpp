#include "pipeline/ShaderBuild.hpp"

#include "resources/BuiltInShaders.hpp"
#include "resources/DeviceShaders.hpp"
#include "resources/MaterialSamplerAdmission.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/msl/Translate.hpp>
#include <engine/parallel/Jobs.hpp>

#include <algorithm>
#include <exception>
#include <utility>

namespace engine::render {
	namespace {
		// Turns every specialization constant that is a bool into an ordinary one of `value`.
		// The only one an assembled surface has is `surfacePoint`. A driver leaves out what it
		// rules out, so one text gives two programs that are each as small as they can be, and
		// SDL has no other way to say what such a constant is.
		//
		// @param held Has to outlive the use of what is returned.
		std::span<const uint32_t>
		SettleConstants(std::span<const uint32_t> words, bool value, std::vector<uint32_t> &held) {
			constexpr uint32_t DECORATE = 71, TRUE_CONSTANT = 41, FALSE_CONSTANT = 42, SPECIAL_TRUE = 48,
							   SPECIAL_FALSE = 49, SPECIAL_ID = 1;
			constexpr size_t HEADER = 5;
			const auto each = [&words](auto &&take) {
				for (size_t at = HEADER; at < words.size();) {
					const uint32_t length = words[at] >> 16, kind = words[at] & 0xFFFFu;
					if (length == 0 || at + length > words.size()) return;
					take(kind, words.subspan(at, length));
					at += length;
				}
			};
			bool any = false;
			each([&any](uint32_t kind, std::span<const uint32_t>) {
				any = any || kind == SPECIAL_TRUE || kind == SPECIAL_FALSE;
			});
			if (!any) return words;
			held.assign(words.begin(), words.begin() + HEADER);
			each([&](uint32_t kind, std::span<const uint32_t> line) {
				if (kind == DECORATE && line.size() > 2 && line[2] == SPECIAL_ID) return;
				held.insert(held.end(), line.begin(), line.end());
				if (kind == SPECIAL_TRUE || kind == SPECIAL_FALSE)
					held[held.size() - line.size()] =
						uint32_t(line.size()) << 16 | (value ? TRUE_CONSTANT : FALSE_CONSTANT);
			});
			return held;
		}
	}

	ShaderBuild::~ShaderBuild() {
		for (const Pipeline &pipeline : Pipelines)
			if (pipeline.Built != nullptr) SDL_ReleaseGPUGraphicsPipeline(Device, pipeline.Built);
		for (const Compute &compute : Computes)
			if (compute.Built != nullptr) SDL_ReleaseGPUComputePipeline(Device, compute.Built);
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
		std::swap(Computes, other.Computes);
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

	void ShaderBuild::AddCompute(
		SDL_GPUComputePipeline *&slot, std::span<const uint32_t> words, const ShaderSlots &slots
	) {
		Computes.push_back({&slot, words, slots, nullptr, {}});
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

	std::optional<std::span<const Uint8>>
	ShaderBuild::CodeOf(std::span<const uint32_t> words, std::string &translated, std::string &error) const {
		if (Binary.Form != resources::ShaderForm::Msl)
			return std::span(reinterpret_cast<const Uint8 *>(words.data()), words.size_bytes());
		// **The runtime half of the translation, and it is the half a build step
		// cannot do.** A `ShaderScript` does not exist when the engine's shaders are
		// compiled, so a device that takes MSL gets nothing unless this translates one
		// while the engine runs, with the function `mono.tools/shadercross` calls.
		msl::Translation result = msl::Translate(words);
		if (result.Failed) {
			error = "cannot be translated to MSL: " + result.Error;
			return {};
		}
		translated = std::move(result.Source);
		// Metal's backend reads the source with `initWithBytes:length:`, so the
		// length is the text and not the text plus its terminator.
		return std::span(reinterpret_cast<const Uint8 *>(translated.data()), translated.size());
	}

	void ShaderBuild::Make(Program &program) const {
		if (program.Shader != nullptr || !program.Error.empty()) return;
		const auto create = [&](std::span<const Uint8> code) {
			SDL_GPUShaderCreateInfo info{};
			info.code = code.data();
			info.code_size = code.size();
			info.entrypoint = Binary.EntryPoint;
			info.format = Binary.Format;
			info.stage = program.Stage == ShaderStage::Vertex ? SDL_GPU_SHADERSTAGE_VERTEX
															  : SDL_GPU_SHADERSTAGE_FRAGMENT;
			info.num_samplers = program.Slots.Samplers;
			info.num_storage_buffers = program.Slots.StorageBuffers;
			info.num_uniform_buffers = program.Slots.Uniforms;
			program.Shader = CreateDeviceShader(Device, info);
			// SDL's error string is per thread, so each failure keeps its own.
			if (program.Shader == nullptr) program.Error = SDL_GetError();
		};
		if (!program.Name.empty()) {
			const std::vector<uint8_t> code = BuiltInShaderCode(program.Name);
			if (code.empty())
				program.Error = "there is no such program";
			else
				create(code);
			return;
		}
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
		std::string translated;
		std::vector<uint32_t> settled;
		const auto code =
			CodeOf(SettleConstants(program.Words, program.Points, settled), translated, program.Error);
		if (code) create(*code);
	}

	void ShaderBuild::Make(Pipeline &pipeline) const {
		pipeline.Recipe.Info.vertex_shader = Programs[pipeline.Vertex].Shader;
		pipeline.Recipe.Info.fragment_shader = Programs[pipeline.Fragment].Shader;
		pipeline.Built = SDL_CreateGPUGraphicsPipeline(Device, &pipeline.Recipe.Info);
		if (pipeline.Built == nullptr) pipeline.Error = SDL_GetError();
	}

	void ShaderBuild::Make(Compute &compute) const {
		if (auto refused = AdmitShaderSlots(compute.Words, ShaderStage::Compute, compute.Slots)) {
			compute.Error = std::move(*refused);
			return;
		}
		std::string translated;
		const auto code = CodeOf(compute.Words, translated, compute.Error);
		if (!code) return;
		SDL_GPUComputePipelineCreateInfo info{};
		info.code = code->data();
		info.code_size = code->size();
		info.entrypoint = Binary.EntryPoint;
		info.format = Binary.Format;
		info.num_samplers = compute.Slots.Samplers;
		info.num_readonly_storage_buffers = compute.Slots.StorageBuffers;
		info.num_readwrite_storage_textures = compute.Slots.WrittenImages;
		info.num_uniform_buffers = compute.Slots.Uniforms;
		info.threadcount_x = 8;
		info.threadcount_y = 8;
		info.threadcount_z = 1;
		compute.Built = CreateDeviceCompute(Device, info);
		if (compute.Built == nullptr) compute.Error = SDL_GetError();
	}

	bool ShaderBuild::Refused() const {
		return std::ranges::any_of(Programs, [](const Program &program) {
			return program.Shader == nullptr && !program.Optional;
		});
	}

	bool ShaderBuild::Ready(const Pipeline &pipeline) const {
		return Programs[pipeline.Vertex].Shader != nullptr && Programs[pipeline.Fragment].Shader != nullptr;
	}

	void ShaderBuild::RunAll(std::span<ShaderBuild *const> builds) {
		if (builds.empty()) return;
		ENGINE_PROFILE_CAT("shader builds", core::ProfileCategory::Render);
		ENGINE_DELTA("render.shaders.build");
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
				if (!build->Refused() && build->Ready(pipeline)) pipelines.emplace_back(build, &pipeline);
		each(pipelines);
		std::vector<std::pair<ShaderBuild *, Compute *>> computes;
		for (ShaderBuild *build : builds)
			for (Compute &compute : build->Computes)
				if (!build->Refused()) computes.emplace_back(build, &compute);
		each(computes);
	}

	void ShaderBuild::MakePiece(size_t piece) {
		std::string *error = nullptr;
		try {
			if (piece < Programs.size()) {
				error = &Programs[piece].Error;
				Make(Programs[piece]);
			} else if (Refused()) {
				// Nothing of it will be used.
			} else if (piece - Programs.size() < Pipelines.size()) {
				Pipeline &pipeline = Pipelines[piece - Programs.size()];
				error = &pipeline.Error;
				if (Ready(pipeline)) Make(pipeline);
			} else {
				Compute &compute = Computes[piece - Programs.size() - Pipelines.size()];
				error = &compute.Error;
				Make(compute);
			}
		} catch (const std::exception &failure) {
			// A piece that is never finished would be waited for without end.
			if (error != nullptr) *error = failure.what();
		}
		Behind.Finish(piece);
	}

	void ShaderBuild::RunBehind(parallel::TaskScope &scope, const std::shared_ptr<ShaderBuild> &build) {
		const size_t programs = build->Programs.size();
		build->Behind = SharedWork(programs + build->Pipelines.size() + build->Computes.size());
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
				if (!program.Optional) return false;
			}
		for (const Pipeline &pipeline : Pipelines)
			if (pipeline.Slot != nullptr && pipeline.Built == nullptr && Ready(pipeline)) {
				ENGINE_ERROR("{} pipeline: {}", Subject, pipeline.Error);
				if (!Programs[pipeline.Vertex].Optional && !Programs[pipeline.Fragment].Optional)
					return false;
			}
		for (const Compute &compute : Computes)
			if (compute.Built == nullptr) ENGINE_ERROR("{} compute stage: {}", Subject, compute.Error);
		return true;
	}

	bool ShaderBuild::Take(TargetPipelines &graphics) {
		if (!Accepted()) return false;
		for (Pipeline &pipeline : Pipelines)
			if (pipeline.Built == nullptr)
				continue;
			else if (pipeline.Slot != nullptr)
				*pipeline.Slot = graphics.Keep(pipeline.Built, std::move(pipeline.Recipe));
			else if (*Pipelines[pipeline.Of].Slot == nullptr)
				SDL_ReleaseGPUGraphicsPipeline(Device, pipeline.Built);
			else
				graphics.KeepTwin(
					*Pipelines[pipeline.Of].Slot, TargetFormatsOf(pipeline.Recipe.Info), pipeline.Built
				);
		for (Compute &compute : Computes)
			*compute.Slot = compute.Built;
		// The kept recipes hold on to the shaders they were made of.
		for (const Program &program : Programs)
			if (!program.Shared && program.Shader != nullptr) graphics.ReleaseShader(program.Shader);
		Pipelines.clear();
		Computes.clear();
		Programs.clear();
		return true;
	}
}
