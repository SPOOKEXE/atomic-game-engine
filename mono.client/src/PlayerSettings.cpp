#include <engine/core/Arguments.hpp>
#include <engine/core/Chars.hpp>
#include <engine/core/Flags.hpp>
#include <engine/core/Locale.hpp>
#include <engine/core/Log.hpp>
#include <engine/render/resources/TextureTable.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <client/PlayerSettings.hpp>
#include <cmath>
#include <format>
#include <fstream>
#include <functional>
#include <nlohmann/json.hpp>
#include <random>
#include <span>
#include <system_error>
#include <utility>

namespace client {
	namespace {
		using engine::scene::QualityLevel;
		using engine::scene::RayTracingChoice;
		using engine::scene::Upscaler;
		// Keeps the order of the names, so a file somebody reads does not shuffle.
		using Json = nlohmann::ordered_json;

		constexpr int FILE_VERSION = 1;
		constexpr size_t MAXIMUM_FILE_BYTES = 1024 * 1024;
		// A slider being dragged changes a row every frame, and is one write.
		constexpr double WRITE_DELAY_SECONDS = 0.3;
		constexpr double TRIAL_SECONDS = 10.0;
		constexpr size_t MEBIBYTE = 1024 * 1024;
		constexpr uint32_t LEAST_FRAME_LIMIT = 30, MOST_FRAME_LIMIT = 1000;

		constexpr std::string_view GAMES_CHOICE = "Game's choice";
		constexpr std::string_view SET_BY_THE_GAME = "set by the game";
		constexpr std::string_view NO_LIMIT = "no-limit";
		constexpr std::string_view SYSTEM = "system";

		// How a setting stands in the options.
		struct Access {
			std::string (*Give)(const Options &options) = nullptr;
			// Takes what `Canonical` returned. Only a `Choice` may refuse it.
			bool (*Take)(Options &options, std::string_view value) = nullptr;
			void (*Copy)(Options &to, const Options &from) = nullptr;
		};

		// One setting. A value is text, the way `Set` takes it, and `Options` holds it typed.
		struct Definition {
			std::string_view Id;
			std::string_view Page;
			std::string_view Label;
			SettingKind Kind = SettingKind::Choice;
			// Only for a `Range`.
			//@{
			float Minimum = 0.0f;
			float Maximum = 0.0f;
			float Step = 0.0f;
			std::string_view Unit = {};
			//@}
			// Whether a change of it can hang the client, so it is on trial first.
			bool OnTrial = false;
			bool NextStart = false;
			// Whether values other than the listed choices are taken.
			bool Open = false;
			// The command line options that decide it, and its flag.
			std::array<std::string_view, 3> Arguments{};
			std::string_view Flag = {};

			Access Value = {};
			std::vector<SettingChoice> (*Choices)(const Options &now, const RowContext &context) = nullptr;
			std::string (*Refusal)(const Options &now, const RowContext &context) = nullptr;
			std::string (*Note)(const Options &now, const RowContext &context) = nullptr;
		};

		// What a number reads as. The locale of the machine has no say.
		std::optional<double> NumberOf(std::string_view text) {
			double value = 0.0;
			const auto read = engine::core::FromChars(text.data(), text.data() + text.size(), value);
			if (text.empty() || read.ec != std::errc{} || read.ptr != text.data() + text.size() ||
				!std::isfinite(value))
				return std::nullopt;
			return value;
		}

		double Number(std::string_view text) {
			return NumberOf(text).value_or(0.0);
		}

		std::string Switch(bool on) {
			return on ? "on" : "off";
		}

		// A factor as a percentage with at most one decimal, as a start value may have.
		std::string Percent(float factor) {
			return std::format("{}", std::round(double(factor) * 1000.0) / 10.0);
		}

		// A place in the options: a member, or a function that gives one within a member.
		template <auto At> void CopyAt(Options &to, const Options &from) {
			std::invoke(At, to) = std::invoke(At, from);
		}
		constexpr auto RAY_TRACING = [](auto &options) -> auto & { return options.Graphics.RayTracing; };
		constexpr auto QUALITY = [](auto &options) -> auto & { return options.Graphics.Quality; };
		constexpr auto UPSCALER = [](auto &options) -> auto & { return options.Upscale.Method; };
		constexpr auto DRAWN_SIZE = [](auto &options) -> auto & { return options.Upscale.RenderScale; };
		constexpr auto SHOWN_SIZE = [](auto &options) -> auto & { return options.Upscale.TargetLines; };

		// A switch, on when the option is `On`.
		template <auto At, bool On = true>
		constexpr Access SWITCH{
			[](const Options &options) { return Switch(std::invoke(At, options) == On); },
			[](Options &options, std::string_view value) {
				std::invoke(At, options) = (value == "on") == On;
				return true;
			},
			CopyAt<At>,
		};

		// A factor shown as a percentage.
		template <auto At>
		constexpr Access PERCENT{
			[](const Options &options) { return Percent(std::invoke(At, options)); },
			[](Options &options, std::string_view value) {
				std::invoke(At, options) = static_cast<float>(Number(value) / 100.0);
				return true;
			},
			CopyAt<At>,
		};

		// A choice the engine has names for. `Parse` reads one, or anything else a choice is
		// written as.
		template <auto At, auto Parse> bool TakeWord(Options &options, std::string_view value) {
			const auto word = Parse(value);
			if (word) std::invoke(At, options) = *word;
			return word.has_value();
		}
		template <auto At, auto Parse>
		constexpr Access NAMED{
			[](const Options &options) {
				return std::string(engine::scene::NameOf(std::invoke(At, options)));
			},
			TakeWord<At, Parse>,
			CopyAt<At>,
		};

		std::string SentenceCase(std::string text) {
			if (!text.empty() && text[0] >= 'a' && text[0] <= 'z') text[0] = char(text[0] - 'a' + 'A');
			return text;
		}

		std::string LabelOf(RayTracingChoice choice) {
			if (choice == RayTracingChoice::Game) return std::string(GAMES_CHOICE);
			if (choice == RayTracingChoice::PathTraced) return "Path traced";
			return std::string(engine::scene::NameOf(choice));
		}

		std::string LabelOf(Upscaler upscaler) {
			if (upscaler == Upscaler::Default) return std::string(GAMES_CHOICE);
			if (upscaler == Upscaler::FSR1) return "FSR 1";
			if (upscaler == Upscaler::FSR2) return "FSR 2";
			return std::string(engine::scene::NameOf(upscaler));
		}

		std::vector<SettingChoice> RayTracingRow(const Options &, const RowContext &context) {
			std::vector<SettingChoice> choices;
			for (const RayTracingChoice choice : engine::scene::RayTracingChoices()) {
				const auto refused =
					std::ranges::find(context.RayTracing, choice, &RowContext::Refused::Choice);
				choices.push_back(
					{std::string(engine::scene::NameOf(choice)),
					 LabelOf(choice),
					 refused == context.RayTracing.end() ? std::string() : refused->Reason}
				);
			}
			return choices;
		}

		std::vector<SettingChoice> QualityRow(const Options &, const RowContext &) {
			std::vector<SettingChoice> choices;
			for (const QualityLevel level : engine::scene::QualityLevels()) {
				const std::string name(engine::scene::NameOf(level));
				choices.push_back({name, level == QualityLevel::Game ? std::string(GAMES_CHOICE) : name, {}});
			}
			return choices;
		}

		// What this machine says of one upscaler. Nothing was asked of it before the first context.
		std::string UpscalerRefusal(Upscaler upscaler, const RowContext &context) {
			const auto held = std::ranges::find(context.Upscalers, upscaler, &UpscalerChoice::Method);
			return held == context.Upscalers.end() ? std::string() : held->Refusal;
		}

		std::vector<SettingChoice> UpscalerRow(const Options &, const RowContext &context) {
			std::vector<SettingChoice> choices;
			for (const Upscaler upscaler : engine::scene::Upscalers())
				choices.push_back(
					{std::string(engine::scene::NameOf(upscaler)),
					 LabelOf(upscaler),
					 UpscalerRefusal(upscaler, context)}
				);
			return choices;
		}

		// One chosen on another machine stays chosen, and another one draws.
		std::string UpscalerNote(const Options &now, const RowContext &context) {
			if (UpscalerRefusal(now.Upscale.Method, context).empty()) return {};
			return "The next best draws in place of " + LabelOf(now.Upscale.Method);
		}

		// The nearest size the upscaler takes, since another one may have been chosen for the last.
		// With one size there is nothing to choose, and with no upscaler nothing to fit to.
		std::string GiveDrawnSize(const Options &options) {
			const engine::scene::UpscaleOptions &upscale = options.Upscale;
			if (engine::scene::RenderScalesOf(upscale.Method).size() == 1 || upscale.RenderScale <= 0.0f)
				return engine::scene::RenderScaleText(0.0f);
			if (upscale.Method == Upscaler::Default)
				return engine::scene::RenderScaleText(upscale.RenderScale);
			return engine::scene::RenderScaleText(
				engine::scene::FittedRenderScale(upscale.Method, upscale.RenderScale)
			);
		}

		std::vector<SettingChoice> DrawnSizeRow(const Options &now, const RowContext &context) {
			const engine::scene::UpscaleOptions &upscale = now.Upscale;
			if (upscale.Method == Upscaler::Default) return {};
			const auto label = [&](float scale) {
				return RenderSizeText(upscale.Method, scale, upscale.TargetLines, context.Window);
			};
			const std::span<const float> sizes = engine::scene::RenderScalesOf(upscale.Method);
			const std::string usual = engine::scene::RenderScaleText(0.0f);
			if (sizes.size() <= 1) return {{usual, label(0.0f), {}}};
			std::vector<SettingChoice> choices{{usual, "Usual, " + label(0.0f), {}}};
			for (const float size : sizes)
				choices.push_back({engine::scene::RenderScaleText(size), label(size), {}});
			return choices;
		}

		std::string GiveShownSize(const Options &options) {
			return engine::scene::UpscaleTargetText(options.Upscale.TargetLines);
		}

		std::vector<SettingChoice> ShownSizeRow(const Options &now, const RowContext &context) {
			std::vector<SettingChoice> choices;
			if (now.Upscale.Method == Upscaler::Default) return choices;
			for (const int32_t lines : engine::scene::UpscaleTargets())
				choices.push_back(
					{engine::scene::UpscaleTargetText(lines),
					 SentenceCase(TargetSizeText(lines, context.Window)),
					 {}}
				);
			return choices;
		}

		std::string SizeRefusal(const Options &now, const RowContext &) {
			return now.Upscale.Method == Upscaler::Default ? std::string(SET_BY_THE_GAME) : std::string();
		}

		std::string GiveFrameLimit(const Options &options) {
			return options.MaximumFrameRate == 0 ? std::string(NO_LIMIT)
												 : std::to_string(options.MaximumFrameRate);
		}

		bool TakeFrameLimit(Options &options, std::string_view value) {
			uint32_t rate = 0;
			const auto read = std::from_chars(value.data(), value.data() + value.size(), rate);
			const bool whole = read.ec == std::errc{} && read.ptr == value.data() + value.size();
			if (value != NO_LIMIT && (!whole || rate < LEAST_FRAME_LIMIT || rate > MOST_FRAME_LIMIT))
				return false;
			options.MaximumFrameRate = value == NO_LIMIT ? 0 : rate;
			return true;
		}

		// The rates displays have, and the chosen one in its place when it is none of them.
		std::vector<SettingChoice> FrameLimitRow(const Options &now, const RowContext &) {
			std::vector<uint32_t> rates{
				30,
				45,
				60,
				72,
				75,
				90,
				100,
				120,
				144,
				165,
				180,
				200,
				240,
				300,
				360,
				480,
				500,
				MOST_FRAME_LIMIT
			};
			const uint32_t held = now.MaximumFrameRate;
			if (held != 0 && std::ranges::find(rates, held) == rates.end())
				rates.insert(std::ranges::upper_bound(rates, held), held);
			std::vector<SettingChoice> choices{{std::string(NO_LIMIT), "No limit", {}}};
			for (const uint32_t rate : rates)
				choices.push_back({std::to_string(rate), std::to_string(rate), {}});
			return choices;
		}

		std::string FrameLimitRefusal(const Options &now, const RowContext &) {
			return now.Uncapped ? std::string() : "vertical sync is on, so the display sets it";
		}

		std::string GiveLanguage(const Options &options) {
			return options.Locale.empty() ? std::string(SYSTEM) : options.Locale;
		}

		bool TakeLanguage(Options &options, std::string_view value) {
			std::string locale = value == SYSTEM ? std::string() : engine::core::NormalizeLocale(value);
			if (locale.empty() && value != SYSTEM) return false;
			options.Locale = std::move(locale);
			return true;
		}

		// The system, then what the shown world has text in. A choice made in another game stays.
		std::vector<SettingChoice> LanguageRow(const Options &now, const RowContext &context) {
			std::vector<SettingChoice> choices{
				{std::string(SYSTEM),
				 context.SystemLocale.empty() ? "System" : "System (" + context.SystemLocale + ")",
				 {}}
			};
			for (const std::string &locale : context.Locales)
				choices.push_back({locale, locale, {}});
			const auto held = std::ranges::find(context.Locales, now.Locale);
			if (!now.Locale.empty() && held == context.Locales.end())
				choices.push_back({now.Locale, now.Locale, {}});
			return choices;
		}

		std::string GiveTextureMemory(const Options &options) {
			return std::to_string(options.TextureStreamingBytes / MEBIBYTE);
		}

		// A table that held only what streams would have no room for the rest, so one that was not
		// given grows with it, by the share the defaults have.
		bool TakeTextureMemory(Options &options, std::string_view value) {
			const size_t bytes = static_cast<size_t>(Number(value)) * MEBIBYTE;
			options.TextureStreamingBytes = bytes;
			if (options.TextureBudgetBytes == 0 && bytes > Options::DEFAULT_TEXTURE_STREAMING_BYTES)
				options.TextureBudgetBytes = bytes / 3 * 4;
			return true;
		}

		void CopyTextureMemory(Options &to, const Options &from) {
			to.TextureStreamingBytes = from.TextureStreamingBytes;
			to.TextureBudgetBytes = from.TextureBudgetBytes;
		}

		std::string GiveSharpness(const Options &options) {
			const uint32_t usual = engine::render::TextureTable::DEFAULT_ANISOTROPY;
			return std::to_string(options.TextureAnisotropy == 0 ? usual : options.TextureAnisotropy);
		}

		bool TakeSharpness(Options &options, std::string_view value) {
			options.TextureAnisotropy = static_cast<uint32_t>(Number(value));
			return true;
		}

		// Every setting, in the order a menu lists them. An id is in people's files: never change one.
		constexpr Definition TABLE[] = {
			{
				.Id = "ray-tracing",
				.Page = "Graphics",
				.Label = "Ray tracing",
				.OnTrial = true,
				// A frame named for this run is not one the player's choice may replace.
				.Arguments = {"ray-tracing", "rendering-profile", "render-pipeline"},
				.Flag = "client.ray-tracing",
				.Value = NAMED<RAY_TRACING, engine::scene::RayTracingChoiceNamed>,
				.Choices = RayTracingRow,
				.Refusal = [](const Options &,
							  const RowContext &context) { return context.RayTracingRefusal; },
				.Note = [](const Options &, const RowContext &context) { return context.RayTracingDrawn; },
			},
			{
				.Id = "upscaler",
				.Page = "Graphics",
				.Label = "Upscaler",
				.OnTrial = true,
				.Arguments = {"upscaler"},
				.Flag = "client.upscaler",
				.Value = NAMED<UPSCALER, engine::scene::UpscalerNamed>,
				.Choices = UpscalerRow,
				.Note = UpscalerNote,
			},
			{
				.Id = "drawn-size",
				.Page = "Graphics",
				.Label = "Drawn size",
				.OnTrial = true,
				.Arguments = {"render-scale"},
				.Flag = "client.render-scale",
				.Value =
					{GiveDrawnSize,
					 TakeWord<DRAWN_SIZE, engine::scene::ParseRenderScale>,
					 CopyAt<DRAWN_SIZE>},
				.Choices = DrawnSizeRow,
				.Refusal = SizeRefusal,
			},
			{
				.Id = "shown-size",
				.Page = "Graphics",
				.Label = "Shown size",
				.OnTrial = true,
				.Arguments = {"upscale-target"},
				.Flag = "client.upscale-target",
				.Value =
					{GiveShownSize,
					 TakeWord<SHOWN_SIZE, engine::scene::ParseUpscaleTarget>,
					 CopyAt<SHOWN_SIZE>},
				.Choices = ShownSizeRow,
				.Refusal = SizeRefusal,
			},
			{
				.Id = "quality",
				.Page = "Graphics",
				.Label = "Quality",
				.OnTrial = true,
				.Arguments = {"quality"},
				.Flag = "client.quality",
				.Value = NAMED<QUALITY, engine::scene::QualityLevelNamed>,
				.Choices = QualityRow,
			},
			{
				.Id = "particles",
				.Page = "Graphics",
				.Label = "Particles",
				.Kind = SettingKind::Toggle,
				.OnTrial = true,
				.Arguments = {"disable-particles"},
				.Flag = "client.particles",
				.Value = SWITCH<&Options::EnableParticles>,
			},
			{
				.Id = "post-processing",
				.Page = "Graphics",
				.Label = "Post processing",
				.Kind = SettingKind::Toggle,
				.OnTrial = true,
				.Arguments = {"disable-post-processing"},
				.Flag = "client.post-processing",
				.Value = SWITCH<&Options::EnablePostProcessing>,
			},
			{
				.Id = "texture-memory",
				.Page = "Graphics",
				.Label = "Texture memory",
				.Kind = SettingKind::Range,
				.Minimum = 128.0f,
				.Maximum = 4096.0f,
				.Step = 128.0f,
				.Unit = " MiB",
				.OnTrial = true,
				.NextStart = true,
				.Arguments = {"texture-streaming-mib"},
				.Value = {GiveTextureMemory, TakeTextureMemory, CopyTextureMemory},
			},
			{
				.Id = "texture-sharpness",
				.Page = "Graphics",
				.Label = "Texture sharpness at low angles",
				.Kind = SettingKind::Range,
				.Minimum = 1.0f,
				.Maximum = float(engine::render::TextureTable::MAXIMUM_ANISOTROPY),
				.Step = 1.0f,
				.OnTrial = true,
				.NextStart = true,
				.Arguments = {"texture-anisotropy"},
				.Value = {GiveSharpness, TakeSharpness, CopyAt<&Options::TextureAnisotropy>},
			},
			{
				.Id = "vertical-sync",
				.Page = "Display",
				.Label = "Vertical sync",
				.Kind = SettingKind::Toggle,
				.Arguments = {"vsync", "uncapped"},
				.Flag = "client.uncapped",
				.Value = SWITCH<&Options::Uncapped, false>,
			},
			{
				.Id = "frame-limit",
				.Page = "Display",
				.Label = "Most frames a second",
				.Open = true,
				.Arguments = {"max-fps"},
				.Flag = "client.max-fps",
				.Value = {GiveFrameLimit, TakeFrameLimit, CopyAt<&Options::MaximumFrameRate>},
				.Choices = FrameLimitRow,
				.Refusal = FrameLimitRefusal,
			},
			{
				.Id = "interface-size",
				.Page = "Display",
				.Label = "Interface size",
				.Kind = SettingKind::Range,
				.Minimum = 50.0f,
				.Maximum = 200.0f,
				.Step = 5.0f,
				.Unit = " %",
				.Arguments = {"interface-scale"},
				.Flag = "client.interface-scale",
				.Value = PERCENT<&Options::InterfaceScale>,
			},
			{
				.Id = "text-size",
				.Page = "Display",
				.Label = "Text size",
				.Kind = SettingKind::Range,
				.Minimum = 50.0f,
				.Maximum = 200.0f,
				.Step = 5.0f,
				.Unit = " %",
				.Arguments = {"text-scale"},
				.Flag = "client.text-scale",
				.Value = PERCENT<&Options::TextScale>,
			},
			{
				.Id = "fullscreen",
				.Page = "Display",
				.Label = "Fullscreen",
				.Kind = SettingKind::Toggle,
				.Arguments = {"fullscreen"},
				.Flag = "client.fullscreen",
				.Value = SWITCH<&Options::Fullscreen>,
				.Refusal = [](const Options &,
							  const RowContext &context) { return context.FullscreenRefusal; },
			},
			{
				.Id = "language",
				.Page = "Display",
				.Label = "Language",
				.Open = true,
				.Arguments = {"locale"},
				.Flag = "client.locale",
				.Value = {GiveLanguage, TakeLanguage, CopyAt<&Options::Locale>},
				.Choices = LanguageRow,
			},
			{
				.Id = "master-volume",
				.Page = "Sound",
				.Label = "Master volume",
				.Kind = SettingKind::Range,
				.Maximum = 100.0f,
				.Step = 5.0f,
				.Unit = " %",
				.Arguments = {"master-volume"},
				.Flag = "client.master-volume",
				.Value = PERCENT<&Options::MasterVolume>,
			},
		};
		constexpr size_t COUNT = std::size(TABLE);

		std::optional<size_t> Find(std::string_view id) {
			const auto held = std::ranges::find(TABLE, id, &Definition::Id);
			if (held == std::end(TABLE)) return std::nullopt;
			return static_cast<size_t>(held - std::begin(TABLE));
		}

		// The one spelling of a value, snapped to the step, or nothing when it is no value of this
		// setting. Whether this machine or this game refuses it is asked elsewhere.
		std::optional<std::string> Canonical(const Definition &setting, std::string_view value) {
			if (setting.Kind == SettingKind::Toggle) {
				if (value == "on" || value == "off") return std::string(value);
				return std::nullopt;
			}
			if (setting.Kind == SettingKind::Range) {
				const auto number = NumberOf(value);
				if (!number || *number < setting.Minimum || *number > setting.Maximum) return std::nullopt;
				const double steps = std::round((*number - setting.Minimum) / setting.Step);
				return std::format("{}", setting.Minimum + steps * setting.Step);
			}
			Options taken;
			if (!setting.Value.Take(taken, value)) return std::nullopt;
			// The size is fitted to the upscaler when it is given back, and here there is none.
			return setting.Value.Give(taken);
		}

		// What there is to choose, for somebody whose value is none of it.
		std::string Expected(const Definition &setting) {
			if (setting.Kind == SettingKind::Toggle) return "on or off";
			if (setting.Kind == SettingKind::Range)
				return std::format("{} to {}{}", setting.Minimum, setting.Maximum, setting.Unit);
			if (setting.Value.Give == GiveFrameLimit)
				return std::format("{} to {}, or {}", LEAST_FRAME_LIMIT, MOST_FRAME_LIMIT, NO_LIMIT);
			if (setting.Value.Give == GiveLanguage)
				return std::format("{}, or a locale tag such as pt-BR", SYSTEM);
			if (setting.Value.Give == GiveDrawnSize) return "auto, or 25% to 100%";
			Options any;
			any.Upscale.Method = Upscaler::None;
			std::string known;
			for (const SettingChoice &choice : setting.Choices(any, {}))
				known += (known.empty() ? "" : ", ") + choice.Value;
			return known;
		}

		// A value as the file has it: a switch as a boolean and a number as a number.
		Json JsonOf(const Definition &setting, const std::string &value) {
			if (setting.Kind == SettingKind::Toggle) return value == "on";
			if (const auto number = NumberOf(value)) {
				if (*number == std::floor(*number)) return static_cast<int64_t>(*number);
				return *number;
			}
			return value;
		}

		std::optional<std::string> ValueIn(const Definition &setting, const Json &json) {
			if (json.is_boolean()) return Canonical(setting, Switch(json.get<bool>()));
			if (json.is_number()) return Canonical(setting, std::format("{}", json.get<double>()));
			if (json.is_string()) return Canonical(setting, json.get_ref<const std::string &>());
			return std::nullopt;
		}

		enum class ReadResult : uint8_t { Missing, Damaged, Read };

		ReadResult ReadDocument(const std::filesystem::path &path, Json &document) {
			std::error_code failure;
			if (!std::filesystem::exists(path, failure))
				return failure ? ReadResult::Damaged : ReadResult::Missing;
			std::ifstream input(path, std::ios::binary);
			std::string text(MAXIMUM_FILE_BYTES + 1, '\0');
			input.read(text.data(), static_cast<std::streamsize>(text.size()));
			text.resize(static_cast<size_t>(input.gcount()));
			if (input.bad() || text.size() > MAXIMUM_FILE_BYTES) return ReadResult::Damaged;
			document = Json::parse(text, nullptr, false);
			const bool whole = document.is_object() &&
							   (!document.contains("settings") || document["settings"].is_object()) &&
							   (!document.contains("trial") || document["trial"].is_object());
			return whole ? ReadResult::Read : ReadResult::Damaged;
		}

		// Whole or not at all: a client that dies halfway leaves the old file.
		bool ReplaceText(const std::filesystem::path &path, const std::string &text) {
			std::error_code failure;
			if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), failure);
			if (failure) return false;
			// Two clients of one person may write at once.
			std::filesystem::path temporary = path;
			temporary += "." + std::to_string(std::random_device{}()) + ".tmp";
			{
				std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
				output << text;
				output.close();
				if (!output) failure = std::make_error_code(std::errc::io_error);
			}
			if (!failure) std::filesystem::rename(temporary, path, failure);
			if (!failure) return true;
			std::error_code ignored;
			std::filesystem::remove(temporary, ignored);
			return false;
		}
	}

	PlayerSettings::PlayerSettings(Options start) : Start(std::move(start)), Now(Start), Settings(COUNT) {
		for (const SettingPin &pin : Start.PinnedSettings)
			if (const auto index = Find(pin.Id)) Settings[*index].Pin = pin.Reason;
		Load();
		Refresh();
	}

	PlayerSettings::~PlayerSettings() {
		Flush();
	}

	void PlayerSettings::Report(std::string problem) {
		// Said once, since a folder that cannot be written stays that way. The path is a person's
		// and stays out of the log.
		if (problem != Trouble) ENGINE_WARN("player settings: {}", problem);
		Trouble = std::move(problem);
	}

	void PlayerSettings::Touch(Held &held) {
		held.Touched = true;
		WriteAt.reset();
		Stuck = false;
	}

	void PlayerSettings::Load() {
		if (Start.PlayerSettingsFile.empty()) return;
		Json document;
		const ReadResult read = ReadDocument(Start.PlayerSettingsFile, document);
		if (read == ReadResult::Damaged) Report("the file is damaged, so every setting has its start value");
		if (read != ReadResult::Read) return;

		const Json values = document.value("settings", Json::object());
		const Json trials = document.value("trial", Json::object());
		std::string wrong;
		bool marked = false;
		for (size_t index = 0; index < COUNT; index++) {
			const Definition &setting = TABLE[index];
			Held &held = Settings[index];
			const std::string id(setting.Id);
			if (const auto value = values.find(id); value != values.end()) {
				held.Chosen = ValueIn(setting, *value);
				if (!held.Chosen) wrong += (wrong.empty() ? "" : ", ") + id;
			}
			const auto mark = trials.find(id);
			if (!setting.OnTrial || mark == trials.end() || !mark->is_object()) continue;
			std::optional<std::string> before;
			if (const auto value = mark->find("before"); value != mark->end())
				before = ValueIn(setting, *value);
			const auto tried = mark->find("tried");
			if (tried != mark->end() && tried->is_boolean() && !tried->get<bool>()) {
				// Changed in the last run to be seen in this one. Marked before the renderer starts,
				// so that a start that hangs is found. A pinned row tries nothing.
				held.Trying = Trial{.Before = before, .Tried = held.Pin.empty()};
			} else {
				ENGINE_WARN(
					"player settings: the last run ended before {} = {} was shown for {} seconds, so it is "
					"{} again",
					id,
					held.Chosen.value_or("its start value"),
					TRIAL_SECONDS,
					before.value_or("its start value")
				);
				held.Chosen = std::move(before);
				held.PutBack = true;
			}
			if (held.Trying && !held.Trying->Tried) continue;
			held.Touched = marked = true;
		}
		if (!wrong.empty()) Report("no value of this version, so the start value is used: " + wrong);
		if (marked) Write();
	}

	void PlayerSettings::Write() {
		WriteAt.reset();
		if (std::ranges::none_of(Settings, &Held::Touched)) return;
		const std::filesystem::path &path = Start.PlayerSettingsFile;
		if (path.empty()) {
			for (Held &held : Settings)
				held.Touched = false;
			return;
		}
		// Read again, so that what another client of this person wrote since stays, and with it
		// every name this version does not know.
		Json document;
		const ReadResult read = ReadDocument(path, document);
		if (read == ReadResult::Damaged) {
			std::filesystem::path aside = path;
			aside += ".damaged";
			std::error_code ignored;
			std::filesystem::rename(path, aside, ignored);
		}
		const bool fresh = read != ReadResult::Read;
		if (fresh) document = Json::object();
		const auto version = document.find("version");
		if (version == document.end() || !version->is_number_integer() || *version < FILE_VERSION)
			document["version"] = FILE_VERSION;
		Json &values = document["settings"];
		if (values.is_null()) values = Json::object();
		Json trials = document.value("trial", Json::object());
		for (size_t index = 0; index < COUNT; index++) {
			const Definition &setting = TABLE[index];
			const Held &held = Settings[index];
			if (!held.Touched && !fresh) continue;
			const std::string id(setting.Id);
			if (held.Chosen)
				values[id] = JsonOf(setting, *held.Chosen);
			else
				values.erase(id);
			if (held.Trying) {
				const auto &before = held.Trying->Before;
				trials[id] = {
					{"before", before ? JsonOf(setting, *before) : Json(nullptr)},
					{"tried", held.Trying->Tried}
				};
			} else {
				trials.erase(id);
			}
		}
		if (trials.empty())
			document.erase("trial");
		else
			document["trial"] = std::move(trials);

		if (!ReplaceText(path, document.dump(1, '\t') + "\n")) {
			Stuck = true;
			Report("the changes cannot be saved");
			return;
		}
		Trouble.clear();
		for (Held &held : Settings)
			held.Touched = false;
	}

	void PlayerSettings::Refresh() {
		Options next = Start;
		for (size_t index = 0; index < COUNT; index++)
			if (const Held &held = Settings[index]; held.Chosen && held.Pin.empty())
				TABLE[index].Value.Take(next, *held.Chosen);
		bool changed = false;
		for (size_t index = 0; index < COUNT; index++) {
			if (TABLE[index].Value.Give(next) == TABLE[index].Value.Give(Now)) continue;
			Settings[index].ChangedAt = Changes + 1;
			changed = true;
		}
		if (changed) Changes++;
		Now = std::move(next);
	}

	void PlayerSettings::Apply(Options &options) const {
		for (const Definition &setting : TABLE)
			setting.Value.Copy(options, Now);
	}

	std::string PlayerSettings::RefusalOf(size_t index) const {
		if (!Settings[index].Pin.empty()) return Settings[index].Pin;
		const Definition &setting = TABLE[index];
		return setting.Refusal == nullptr ? std::string() : setting.Refusal(Now, Context);
	}

	std::vector<SettingRow> PlayerSettings::Rows(RowContext context) {
		Context = std::move(context);
		std::vector<SettingRow> rows;
		rows.reserve(COUNT);
		for (size_t index = 0; index < COUNT; index++) {
			const Definition &setting = TABLE[index];
			const Held &held = Settings[index];
			SettingRow &row = rows.emplace_back();
			row.Id = setting.Id;
			row.Page = setting.Page;
			row.Label = setting.Label;
			row.Kind = setting.Kind;
			row.Value = setting.Value.Give(Now);
			row.Refusal = RefusalOf(index);
			row.Changed = held.Pin.empty() && row.Value != setting.Value.Give(Start);
			row.Minimum = setting.Minimum;
			row.Maximum = setting.Maximum;
			row.Step = setting.Step;
			if (setting.Choices != nullptr) row.Choices = setting.Choices(Now, Context);

			if (setting.Kind == SettingKind::Toggle) {
				row.Shown = row.Value == "on" ? "On" : "Off";
			} else if (setting.Kind == SettingKind::Range) {
				row.Shown = row.Value + std::string(setting.Unit);
			} else if (const auto chosen = std::ranges::find(row.Choices, row.Value, &SettingChoice::Value);
					   chosen != row.Choices.end()) {
				row.Shown = chosen->Label;
			} else {
				// A size while the game decides, which is the only row without its own value.
				row.Shown = SentenceCase(std::string(SET_BY_THE_GAME));
			}

			if (setting.Note != nullptr) row.Note = setting.Note(Now, Context);
			if (held.PutBack)
				row.Note = "Put back, because the last run ended soon after the change";
			else if (setting.NextStart)
				row.Note = "Seen at the next start";
		}
		return rows;
	}

	bool PlayerSettings::Refuse(std::string_view id, std::string reason, std::string &failure) const {
		ENGINE_WARN("player settings: {} stays as it is: {}", id, reason);
		failure = std::move(reason);
		return false;
	}

	bool PlayerSettings::Set(std::string_view id, std::string_view value, std::string &failure) {
		const auto index = Find(id);
		if (!index) return Refuse(id, "there is no such setting", failure);
		const Definition &setting = TABLE[*index];
		if (std::string refusal = RefusalOf(*index); !refusal.empty())
			return Refuse(id, std::move(refusal), failure);
		auto wanted = Canonical(setting, value);
		if (!wanted) return Refuse(id, std::format("'{}' is not {}", value, Expected(setting)), failure);
		if (setting.Choices != nullptr && !setting.Open) {
			const auto choices = setting.Choices(Now, Context);
			const auto chosen = std::ranges::find(choices, *wanted, &SettingChoice::Value);
			if (chosen == choices.end())
				return Refuse(id, std::format("'{}' is none of its choices now", value), failure);
			if (!chosen->Refusal.empty()) return Refuse(id, chosen->Refusal, failure);
		}
		if (*wanted == setting.Value.Give(Now)) return true;

		Held &held = Settings[*index];
		if (setting.OnTrial) {
			// A change of a change is measured against the last value that was proved.
			std::optional<std::string> before =
				held.Trying ? std::move(held.Trying->Before) : std::move(held.Chosen);
			if (before.value_or(setting.Value.Give(Start)) == *wanted)
				held.Trying.reset();
			else
				held.Trying = Trial{.Before = std::move(before), .Tried = !setting.NextStart};
		}
		held.Chosen = std::move(wanted);
		held.PutBack = false;
		Touch(held);
		Refresh();
		return true;
	}

	bool PlayerSettings::Reset(std::string_view id, std::string &failure) {
		const auto index = Find(id);
		if (!index) return Refuse(id, "there is no such setting", failure);
		Held &held = Settings[*index];
		if (!held.Pin.empty()) return Refuse(id, held.Pin, failure);
		if (!held.Chosen && !held.Trying) return true;
		held.Chosen.reset();
		held.Trying.reset();
		held.PutBack = false;
		Touch(held);
		Refresh();
		return true;
	}

	std::optional<std::string> PlayerSettings::Value(std::string_view id) const {
		const auto index = Find(id);
		if (!index) return std::nullopt;
		return TABLE[*index].Value.Give(Now);
	}

	std::vector<std::string_view> PlayerSettings::ChangedSince(uint64_t revision) const {
		std::vector<std::string_view> ids;
		for (size_t index = 0; index < COUNT; index++)
			if (Settings[index].ChangedAt > revision) ids.push_back(TABLE[index].Id);
		return ids;
	}

	void PlayerSettings::Tick(double nowSeconds, bool pictureShown) {
		for (Held &held : Settings) {
			if (!held.Trying || !held.Trying->Tried) continue;
			std::optional<double> &pictureAt = held.Trying->PictureAt;
			if (!pictureAt) {
				if (pictureShown) pictureAt = nowSeconds;
			} else if (nowSeconds - *pictureAt >= TRIAL_SECONDS) {
				held.Trying.reset();
				Touch(held);
			}
		}
		if (Stuck || std::ranges::none_of(Settings, &Held::Touched)) return;
		if (!WriteAt)
			WriteAt = nowSeconds + WRITE_DELAY_SECONDS;
		else if (nowSeconds >= *WriteAt)
			Write();
	}

	void PlayerSettings::Leave() {
		for (Held &held : Settings) {
			if (!held.Trying || !held.Trying->PictureAt) continue;
			held.Trying.reset();
			Touch(held);
		}
		Flush();
	}

	void PlayerSettings::Flush() {
		Write();
	}

	bool TakeSetting(Options &options, std::string_view id, std::string_view value, std::string &error) {
		const auto index = Find(id);
		if (!index) {
			error = std::format("there is no setting '{}'", id);
			return false;
		}
		const auto taken = Canonical(TABLE[*index], value);
		if (!taken) {
			error = std::format("'{}' is not a value of {}: {}", value, id, Expected(TABLE[*index]));
			return false;
		}
		return TABLE[*index].Value.Take(options, *taken);
	}

	void DeclareSettingOptions(engine::core::Arguments &arguments) {
		arguments.Value(
			"ray-tracing",
			"NAME",
			"Draw with " + Expected(TABLE[*Find("ray-tracing")]) + ". Game leaves it to the game (default)"
		);
		arguments.Value(
			"quality",
			"NAME",
			"How much of what the game asked for is drawn: " + Expected(TABLE[*Find("quality")]) +
				" (default Game)"
		);
		arguments.Flag("fullscreen", "Cover the whole screen");
		arguments.Value(
			"master-volume", "PERCENT", "Loudness of every sound on top of the game's own, 0 to 100"
		);
	}

	bool ReadSettingOptions(const engine::core::Arguments &arguments, Options &options, std::string &error) {
		for (const char *id : {"ray-tracing", "quality", "master-volume"})
			if (const auto value = arguments.Get(id); value && !TakeSetting(options, id, *value, error)) {
				error = "--" + std::string(id) + ": " + error;
				return false;
			}
		if (arguments.Has("fullscreen")) options.Fullscreen = true;

		for (const Definition &setting : TABLE) {
			using engine::core::FlagSource;
			const FlagSource source = !setting.Flag.empty() && engine::core::Flags::Has(setting.Flag)
										  ? engine::core::Flag(setting.Flag).Source()
										  : FlagSource::Default;
			const bool typed = std::ranges::any_of(setting.Arguments, [&](std::string_view name) {
				return !name.empty() && arguments.Has(name);
			});
			// Both are said for one run, unlike a settings file, which only moves the start value.
			if (typed || source == FlagSource::CommandLine)
				options.PinnedSettings.push_back({std::string(setting.Id), "set on the command line"});
			else if (source == FlagSource::Environment)
				options.PinnedSettings.push_back({std::string(setting.Id), "set in the environment"});
		}
		return true;
	}
}
