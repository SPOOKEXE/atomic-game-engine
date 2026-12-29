#include "../PropertyTags.hpp"

#include <engine/core/Chars.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/UpscaleOptions.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <type_traits>
#include <utility>

namespace engine::scene {
	namespace {
		// The file is the object representation, so no byte of it may be padding.
		static_assert(sizeof(UpscaleOptions) == 16);

		constexpr std::string_view ENUM = "Upscaler";
		constexpr std::array<std::string_view, 7> NAMES{
			"Default", "None", "Temporal", "FSR1", "FSR2", "Neural", "DLSS"
		};
		constexpr std::array ALL{
			Upscaler::Default,
			Upscaler::None,
			Upscaler::Temporal,
			Upscaler::FSR1,
			Upscaler::FSR2,
			Upscaler::Neural,
			Upscaler::DLSS,
		};
		static_assert(NAMES.size() == ALL.size());

		constexpr float THIRD = 1.0f / 3.0f, TWO_THIRDS = 2.0f / 3.0f, FOUR_FIFTHS = 1.0f / 1.3f;
		constexpr std::array NATIVE_ONLY{1.0f};
		constexpr std::array TEMPORAL{1.0f, FOUR_FIFTHS, TWO_THIRDS, 0.58f, 0.5f, THIRD, 0.25f};
		// AMD's four modes.
		constexpr std::array SPATIAL{FOUR_FIFTHS, TWO_THIRDS, 0.58f, 0.5f};
		// The modes of FSR 2 and of DLSS, with the full size as antialiasing. DLSS takes nothing
		// between a half and a third.
		constexpr std::array RECONSTRUCTING{1.0f, TWO_THIRDS, 0.58f, 0.5f, THIRD};
		// The network doubles each side and does nothing else.
		constexpr std::array DOUBLING{0.5f};
		constexpr std::array<int32_t, 5> TARGETS{0, 720, 1080, 1440, 2160};

		constexpr float LEAST_SCALE = 0.25f;

		std::string Lowered(std::string_view text) {
			std::string lowered(text);
			for (char &letter : lowered)
				if (letter >= 'A' && letter <= 'Z') letter = static_cast<char>(letter - 'A' + 'a');
			return lowered;
		}

		// What the properties of a Lighting service show here: this machine's own choice, else
		// the service's, else the defaults.
		UpscaleOptions ShownOn(const ecs::Store &store, ecs::Entity lighting) {
			if (const auto *own = store.Resource<LocalUpscaleOptions>()) return own->Options;
			const auto *held = store.Get<UpscaleOptions>(lighting);
			return held == nullptr ? UpscaleOptions{} : *held;
		}

		// One setting as a property of Lighting. The first write adds the component. On a joined
		// machine a write starts that machine's own options from what the server says, and one
		// that leaves nothing different gives them back.
		template <auto Member> ecs::PropertyDescriptor Setting() {
			using Value = std::remove_cvref_t<decltype(std::declval<UpscaleOptions &>().*Member)>;
			ecs::PropertyDescriptor property;
			property.Kind = ecs::PropertyKind::Structural;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<UpscaleOptions>()});
			property.Writes = property.Reads;
			property.ReplicaLocalWrite = true;
			if constexpr (std::is_enum_v<Value>) {
				property.Type = ecs::PropertyType::Enum;
				property.EnumName = core::Name(ENUM);
				property.Size = sizeof(core::Name);
			} else {
				static_assert(std::is_same_v<Value, float> || std::is_same_v<Value, int32_t>);
				property.Type =
					std::is_same_v<Value, float> ? ecs::PropertyType::Float : ecs::PropertyType::Int32;
				property.Size = sizeof(Value);
			}
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const Value value = ShownOn(store, instance).*Member;
				if constexpr (std::is_enum_v<Value>)
					*static_cast<core::Name *>(out) = core::Name(NameOf(value));
				else
					*static_cast<Value *>(out) = value;
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				UpscaleOptions next = ShownOn(store, instance);
				if constexpr (std::is_enum_v<Value>) {
					const auto named = UpscalerNamed(static_cast<const core::Name *>(value)->Text());
					if (!named) return false;
					next.*Member = *named;
				} else {
					next.*Member = *static_cast<const Value *>(value);
					if constexpr (std::is_same_v<Value, float>)
						if (!std::isfinite(next.*Member)) return false;
				}
				next = ClampedUpscaleOptions(next);
				const auto *held = store.Get<UpscaleOptions>(instance);
				if (store.AdoptOnly()) {
					if (next == (held == nullptr ? UpscaleOptions{} : *held))
						store.RemoveResource<LocalUpscaleOptions>();
					else
						store.SetResource(LocalUpscaleOptions{next});
					return true;
				}
				if (next != (held == nullptr ? UpscaleOptions{} : *held)) store.Set(instance, next);
				return true;
			};
			return property;
		}

		// Whether a setting does anything, for `Applies`: with no upscaler chosen none of them do.
		bool Chosen(const ecs::Store &store, ecs::Entity lighting) {
			return ShownOn(store, lighting).Method != Upscaler::Default;
		}
		bool Upscales(const ecs::Store &store, ecs::Entity lighting) {
			return RenderScalesOf(ShownOn(store, lighting).Method).size() > 1;
		}
		bool Sharpens(const ecs::Store &store, ecs::Entity lighting) {
			return ShownOn(store, lighting).Method > Upscaler::None;
		}
	}

	std::span<const Upscaler> Upscalers() {
		return ALL;
	}

	std::string_view NameOf(Upscaler upscaler) {
		return NAMES[std::min<size_t>(static_cast<size_t>(upscaler), NAMES.size() - 1)];
	}

	std::optional<Upscaler> UpscalerNamed(std::string_view name) {
		const std::string wanted = Lowered(name);
		for (const Upscaler upscaler : ALL)
			if (Lowered(NameOf(upscaler)) == wanted) return upscaler;
		return std::nullopt;
	}

	std::span<const float> RenderScalesOf(Upscaler upscaler) {
		switch (upscaler) {
		case Upscaler::Default:
			return {};
		case Upscaler::None:
			return NATIVE_ONLY;
		case Upscaler::Temporal:
			return TEMPORAL;
		case Upscaler::FSR1:
			return SPATIAL;
		case Upscaler::FSR2:
		case Upscaler::DLSS:
			return RECONSTRUCTING;
		case Upscaler::Neural:
			return DOUBLING;
		}
		return {};
	}

	float FittedRenderScale(Upscaler upscaler, float scale) {
		const std::span<const float> sizes = RenderScalesOf(upscaler);
		if (sizes.empty()) return 1.0f;
		// Two thirds of each side is what AMD and NVIDIA call quality.
		const float wanted = std::isfinite(scale) && scale > 0.0f ? scale : TWO_THIRDS;
		return *std::min_element(sizes.begin(), sizes.end(), [&](float first, float second) {
			return std::abs(first - wanted) < std::abs(second - wanted);
		});
	}

	std::span<const int32_t> UpscaleTargets() {
		return TARGETS;
	}

	UpscaleOptions ClampedUpscaleOptions(UpscaleOptions options) {
		const UpscaleOptions usual;
		options.RenderScale = std::isfinite(options.RenderScale) && options.RenderScale > 0.0f
								  ? std::clamp(options.RenderScale, LEAST_SCALE, 1.0f)
								  : 0.0f;
		options.Sharpness =
			std::isfinite(options.Sharpness) ? std::clamp(options.Sharpness, 0.0f, 1.0f) : usual.Sharpness;
		// The nearest target there is, where anything at or under 0 is the window.
		options.TargetLines =
			options.TargetLines <= 0
				? 0
				: *std::min_element(TARGETS.begin() + 1, TARGETS.end(), [&](int32_t first, int32_t second) {
					  return std::abs(int64_t(first) - options.TargetLines) <
							 std::abs(int64_t(second) - options.TargetLines);
				  });
		if (static_cast<size_t>(options.Method) >= ALL.size()) options.Method = Upscaler::Default;
		std::ranges::fill(options.Reserved, uint8_t{0});
		return options;
	}

	UpscaleOptions FittedUpscaleOptions(UpscaleOptions options) {
		options = ClampedUpscaleOptions(options);
		options.RenderScale = FittedRenderScale(options.Method, options.RenderScale);
		return options;
	}

	std::optional<UpscaleOptions> UpscaleOptionsOf(const ecs::Store &store) {
		static const core::Name LIGHTING("Lighting");
		const ecs::Entity lighting = ServiceOf(store, ecs::Classes::Find(LIGHTING));
		if (lighting == ecs::NULL_ENTITY) return std::nullopt;
		const UpscaleOptions shown = ClampedUpscaleOptions(ShownOn(store, lighting));
		if (shown.Method == Upscaler::Default) return std::nullopt;
		return shown;
	}

	std::optional<float> ParseRenderScale(std::string_view text) {
		if (Lowered(text) == "auto") return 0.0f;
		const bool percent = text.ends_with('%');
		if (percent) text.remove_suffix(1);
		float value = 0.0f;
		const auto read = core::FromChars(text.data(), text.data() + text.size(), value);
		if (text.empty() || read.ec != std::errc{} || read.ptr != text.data() + text.size())
			return std::nullopt;
		if (percent) value /= 100.0f;
		if (!(value >= LEAST_SCALE && value <= 1.0f)) return std::nullopt;
		return value;
	}

	std::string RenderScaleText(float scale) {
		if (!(scale > 0.0f)) return "auto";
		return std::to_string(static_cast<int>(std::lround(scale * 100.0f))) + "%";
	}

	std::optional<int32_t> ParseUpscaleTarget(std::string_view text) {
		if (Lowered(text) == "window") return 0;
		if (text.ends_with('p') || text.ends_with('P')) text.remove_suffix(1);
		int32_t lines = 0;
		const auto read = std::from_chars(text.data(), text.data() + text.size(), lines);
		if (text.empty() || read.ec != std::errc{} || read.ptr != text.data() + text.size())
			return std::nullopt;
		if (std::ranges::find(TARGETS, lines) == TARGETS.end()) return std::nullopt;
		return lines;
	}

	std::string UpscaleTargetText(int32_t lines) {
		return lines <= 0 ? "window" : std::to_string(lines) + "p";
	}

	std::string ApplyUpscaleWords(UpscaleOptions &options, const UpscaleWords &words) {
		std::string wrong;
		const auto refuse = [&](const std::string &word, std::string_view kind, std::string_view known) {
			if (!wrong.empty()) wrong += "; ";
			wrong += "'";
			wrong += word;
			wrong += "' is not ";
			wrong += kind;
			wrong += ": ";
			wrong += known;
		};
		if (!words.Upscaler.empty()) {
			if (const auto named = UpscalerNamed(words.Upscaler)) {
				options.Method = *named;
			} else {
				std::string known;
				for (const std::string_view name : NAMES)
					known += (known.empty() ? "" : ", ") + std::string(name);
				refuse(words.Upscaler, "an upscaler", known);
			}
		}
		if (!words.RenderScale.empty()) {
			if (const auto scale = ParseRenderScale(words.RenderScale))
				options.RenderScale = *scale;
			else
				refuse(words.RenderScale, "a render scale", "auto, or 25% to 100%");
		}
		if (!words.Target.empty()) {
			if (const auto lines = ParseUpscaleTarget(words.Target)) {
				options.TargetLines = *lines;
			} else {
				std::string known;
				for (const int32_t target : TARGETS)
					known += (known.empty() ? "" : ", ") + UpscaleTargetText(target);
				refuse(words.Target, "an upscale target", known);
			}
		}
		if (!words.Sharpness.empty()) {
			float value = -1.0f;
			const char *const end = words.Sharpness.data() + words.Sharpness.size();
			const auto read = core::FromChars(words.Sharpness.data(), end, value);
			if (read.ec == std::errc{} && read.ptr == end && value >= 0.0f && value <= 1.0f)
				options.Sharpness = value;
			else
				refuse(words.Sharpness, "an upscale sharpness", "0 to 1");
		}
		return wrong;
	}

	void RegisterUpscaleOptionsComponent() {
		ecs::Components::Register<UpscaleOptions>("scene.UpscaleOptions");
	}

	void RegisterUpscaleLightingProperties(ecs::ClassId lighting) {
		ecs::EnumTable::Register(ENUM, NAMES);
		struct Row {
			std::string_view Name;
			ecs::PropertyDescriptor Property;
			bool (*Applies)(const ecs::Store &store, ecs::Entity lighting);
			std::string_view Description;
		};
		Row rows[] = {
			{"Upscaler",
			 Setting<&UpscaleOptions::Method>(),
			 nullptr,
			 "What builds a picture drawn small up to its target. Default leaves it to the frame, None draws "
			 "every pixel, Temporal, FSR1 and FSR2 use no network, Neural is the engine's own network and "
			 "DLSS is NVIDIA's, on their cards. A machine that cannot run one takes the next best. A "
			 "player's own setting goes first."},
			{"UpscaleRenderScale",
			 Setting<&UpscaleOptions::RenderScale>(),
			 &Upscales,
			 "Part of each side of the target that is drawn, 0.25 to 1, or 0 for the upscaler's usual one. "
			 "The nearest size the upscaler takes is used."},
			{"UpscaleTargetLines",
			 Setting<&UpscaleOptions::TargetLines>(),
			 &Chosen,
			 "Lines the picture is built up to before it is fitted to the window: 720, 1080, 1440, 2160, or "
			 "0 "
			 "for the window's own."},
			{"UpscaleSharpness",
			 Setting<&UpscaleOptions::Sharpness>(),
			 &Sharpens,
			 "How much the upscaled picture is sharpened, 0 to 1."},
		};
		for (Row &row : rows) {
			row.Property.Name = core::Name(row.Name);
			row.Property.Applies = row.Applies;
			ecs::Classes::Computed(lighting, row.Property);
			ecs::Classes::Document(lighting, std::array{ecs::PropertyDoc{row.Name, row.Description}});
			TagProperty(lighting, row.Name, "Upscaling");
		}
	}
}
