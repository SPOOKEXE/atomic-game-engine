// The canonical bytes of a map: fixed field order, little-endian, rows already
// sorted by name. One meaning is one byte string, which is what makes the hash
// a signature.

#include <engine/inputactions/Control.hpp>
#include <engine/inputactions/Map.hpp>

#include <array>
#include <bit>
#include <cstring>

namespace engine::inputactions {

	namespace {
		constexpr std::array<char, 4> MAGIC{'A', 'I', 'A', 'M'};

		class Writer {
		  public:
			std::vector<std::byte> Bytes;

			void Byte(uint8_t value) {
				Bytes.push_back(static_cast<std::byte>(value));
			}
			void Flag(bool value) {
				Byte(value ? 1 : 0);
			}
			void Word(uint32_t value) {
				for (int shift = 0; shift < 32; shift += 8)
					Byte(static_cast<uint8_t>(value >> shift));
			}
			void Number(float value) {
				// Both zeros mean one thing, so they are written as one.
				Word(std::bit_cast<uint32_t>(value == 0.0f ? 0.0f : value));
			}
			void Text(std::string_view value) {
				Word(static_cast<uint32_t>(value.size()));
				for (const char character : value)
					Byte(static_cast<uint8_t>(character));
			}
			void Texts(const std::vector<std::string> &values) {
				Word(static_cast<uint32_t>(values.size()));
				for (const std::string &value : values)
					Text(value);
			}
		};

		// Reads the same, refusing the first thing that does not fit.
		class Reader {
		  public:
			explicit Reader(std::span<const std::byte> bytes) : Bytes(bytes) {}

			bool Good = true;

			uint8_t Byte() {
				if (At >= Bytes.size()) {
					Good = false;
					return 0;
				}
				return static_cast<uint8_t>(Bytes[At++]);
			}
			bool Flag() {
				const uint8_t value = Byte();
				Good = Good && value <= 1;
				return value == 1;
			}
			uint32_t Word() {
				uint32_t value = 0;
				for (int shift = 0; shift < 32; shift += 8)
					value |= static_cast<uint32_t>(Byte()) << shift;
				return value;
			}
			float Number() {
				return std::bit_cast<float>(Word());
			}
			template <typename E> E Choice() {
				const uint8_t value = Byte();
				Good = Good && value < static_cast<uint8_t>(E::Count);
				return static_cast<E>(value);
			}
			// A count no larger than its limit and than the bytes left could hold.
			size_t Count(size_t limit) {
				const size_t value = Word();
				if (value > limit || value > Bytes.size() - At) Good = false;
				return Good ? value : 0;
			}
			std::string Text(size_t limit = MAXIMUM_PATH_BYTES) {
				const size_t size = Count(limit);
				std::string value(size, '\0');
				for (char &character : value)
					character = static_cast<char>(Byte());
				return value;
			}
			std::vector<std::string> Texts(size_t limit) {
				std::vector<std::string> values(Count(limit));
				for (std::string &value : values)
					value = Text();
				return values;
			}
			bool AtEnd() const {
				return At == Bytes.size();
			}

		  private:
			std::span<const std::byte> Bytes;
			size_t At = 0;
		};
	}

	namespace {
		// A placement is a byte of which fields there are, then those.
		enum PlacementField : uint8_t { HasAnchor = 1, HasOffset = 2, HasSize = 4, HasArea = 8 };

		void Write(Writer &out, const TouchPlacement &place) {
			const auto pair = [&](const core::Vector2 &value) {
				out.Number(value.X);
				out.Number(value.Y);
			};
			out.Byte(
				static_cast<uint8_t>(
					(place.Anchor ? HasAnchor : 0) | (place.Offset ? HasOffset : 0) |
					(place.Size ? HasSize : 0) | (place.Area ? HasArea : 0)
				)
			);
			if (place.Anchor) pair(*place.Anchor);
			if (place.Offset) pair(*place.Offset);
			if (place.Size) out.Number(*place.Size);
			if (place.Area) {
				pair(place.Area->Low);
				pair(place.Area->Size);
			}
		}

		TouchPlacement ReadPlacement(Reader &in) {
			const auto pair = [&] {
				const float x = in.Number();
				return core::Vector2{x, in.Number()};
			};
			TouchPlacement place;
			// A bit nobody knows is not written back, which refuses the map.
			const uint8_t fields = in.Byte();
			if ((fields & HasAnchor) != 0) place.Anchor = pair();
			if ((fields & HasOffset) != 0) place.Offset = pair();
			if ((fields & HasSize) != 0) place.Size = in.Number();
			if ((fields & HasArea) != 0) {
				const core::Vector2 low = pair();
				place.Area = TouchArea{low, pair()};
			}
			return place;
		}
	}

	std::vector<std::byte> EncodeMap(const MapDefinition &map) {
		Writer out;
		for (const char character : MAGIC)
			out.Byte(static_cast<uint8_t>(character));
		out.Word(MapDefinition::VERSION);
		out.Text(map.Name);
		out.Flag(map.Join.has_value());
		if (map.Join) {
			out.Text(map.Join->Action);
			out.Byte(map.Join->Players);
			out.Flag(map.Join->FirstPadWaits);
		}
		out.Word(static_cast<uint32_t>(map.Touch.size()));
		for (const TouchControlDefinition &control : map.Touch) {
			out.Text(control.Name);
			out.Byte(static_cast<uint8_t>(control.Kind));
			out.Text(control.Action);
			out.Text(control.Label);
			out.Text(control.Icon);
			Write(out, control.Place);
			Write(out, control.Large);
			Write(out, control.Portrait);
			out.Flag(control.Hidden);
		}
		out.Word(static_cast<uint32_t>(map.Contexts.size()));
		for (const ContextDefinition &context : map.Contexts) {
			out.Text(context.Name);
			out.Word(static_cast<uint32_t>(context.Priority));
			out.Flag(context.Active);
			out.Flag(context.Modal);
		}
		out.Word(static_cast<uint32_t>(map.Actions.size()));
		for (const ActionDefinition &action : map.Actions) {
			out.Text(action.Name);
			out.Byte(static_cast<uint8_t>(action.Kind));
			out.Byte(static_cast<uint8_t>(action.Combine));
			out.Byte(static_cast<uint8_t>(action.Consume));
			out.Texts(action.Contexts);
			out.Texts(action.Aliases);
			out.Text(action.DisplayName);
			out.Text(action.Category);
			out.Flag(action.Rebindable);
			out.Flag(action.Toggleable);
			out.Word(static_cast<uint32_t>(action.Bindings.size()));
			for (const BindingDefinition &binding : action.Bindings) {
				out.Text(binding.Id);
				out.Text(binding.Scheme);
				out.Byte(static_cast<uint8_t>(binding.Shape));
				out.Texts(binding.Controls);
				out.Texts(binding.Modifiers);
				out.Flag(binding.Exact);
				out.Flag(binding.LatestWins);
				out.Flag(binding.Unbounded);
				out.Flag(binding.WhileProcessed);
				out.Word(binding.StepTicks);
				out.Byte(static_cast<uint8_t>(binding.Interaction.Kind));
				out.Word(binding.Interaction.Ticks);
				out.Word(binding.Interaction.IntervalTicks);
				out.Word(binding.Interaction.Count);
				out.Word(static_cast<uint32_t>(binding.Processors.size()));
				for (const ProcessorDefinition &processor : binding.Processors) {
					out.Byte(static_cast<uint8_t>(processor.Kind));
					out.Number(processor.Minimum);
					out.Number(processor.Maximum);
					out.Number(processor.Amount.X);
					out.Number(processor.Amount.Y);
					out.Number(processor.Amount.Z);
					out.Word(static_cast<uint32_t>(processor.Points.size()));
					for (const core::Vector2 &point : processor.Points) {
						out.Number(point.X);
						out.Number(point.Y);
					}
				}
			}
		}
		return std::move(out.Bytes);
	}

	std::optional<MapDefinition> DecodeMap(std::span<const std::byte> bytes) {
		Reader in(bytes);
		for (const char character : MAGIC) {
			if (in.Byte() != static_cast<uint8_t>(character)) return std::nullopt;
		}
		if (in.Word() != MapDefinition::VERSION) return std::nullopt;
		MapDefinition map;
		map.Name = in.Text();
		if (in.Flag()) {
			map.Join.emplace();
			map.Join->Action = in.Text();
			map.Join->Players = in.Byte();
			map.Join->FirstPadWaits = in.Flag();
		}
		const size_t touch = in.Count(MAXIMUM_TOUCH_CONTROLS);
		for (size_t index = 0; index < touch && in.Good; index++) {
			TouchControlDefinition &control = map.Touch.emplace_back();
			control.Name = in.Text();
			control.Kind = in.Choice<TouchControlKind>();
			control.Action = in.Text();
			control.Label = in.Text();
			control.Icon = in.Text(MAXIMUM_ICON_BYTES);
			control.Place = ReadPlacement(in);
			control.Large = ReadPlacement(in);
			control.Portrait = ReadPlacement(in);
			control.Hidden = in.Flag();
		}
		map.Contexts.resize(in.Count(MAXIMUM_CONTEXTS));
		for (ContextDefinition &context : map.Contexts) {
			context.Name = in.Text();
			context.Priority = static_cast<int32_t>(in.Word());
			context.Active = in.Flag();
			context.Modal = in.Flag();
		}
		// Rows are added one by one, so a short file cannot ask for a thousand.
		const size_t actions = in.Count(MAXIMUM_ACTIONS);
		for (size_t index = 0; index < actions && in.Good; index++) {
			ActionDefinition &action = map.Actions.emplace_back();
			action.Name = in.Text();
			action.Kind = in.Choice<ValueKind>();
			action.Combine = in.Choice<Aggregation>();
			action.Consume = in.Choice<ConsumeMode>();
			action.Contexts = in.Texts(MAXIMUM_CONTEXTS_PER_ACTION);
			action.Aliases = in.Texts(MAXIMUM_ALIASES);
			action.DisplayName = in.Text();
			action.Category = in.Text();
			action.Rebindable = in.Flag();
			action.Toggleable = in.Flag();
			const size_t bindings = in.Count(MAXIMUM_BINDINGS_PER_ACTION);
			for (size_t slot = 0; slot < bindings && in.Good; slot++) {
				BindingDefinition &binding = action.Bindings.emplace_back();
				binding.Id = in.Text();
				binding.Scheme = in.Text();
				binding.Shape = in.Choice<BindingShape>();
				binding.Controls = in.Texts(MAXIMUM_SEQUENCE_STEPS);
				binding.Modifiers = in.Texts(MAXIMUM_MODIFIERS);
				binding.Exact = in.Flag();
				binding.LatestWins = in.Flag();
				binding.Unbounded = in.Flag();
				binding.WhileProcessed = in.Flag();
				binding.StepTicks = in.Word();
				binding.Interaction.Kind = in.Choice<InteractionKind>();
				binding.Interaction.Ticks = in.Word();
				binding.Interaction.IntervalTicks = in.Word();
				binding.Interaction.Count = in.Word();
				const size_t processors = in.Count(MAXIMUM_PROCESSORS);
				for (size_t at = 0; at < processors && in.Good; at++) {
					ProcessorDefinition &processor = binding.Processors.emplace_back();
					processor.Kind = in.Choice<ProcessorKind>();
					processor.Minimum = in.Number();
					processor.Maximum = in.Number();
					processor.Amount = {in.Number(), in.Number(), in.Number()};
					processor.Points.resize(in.Count(MAXIMUM_CURVE_POINTS));
					for (core::Vector2 &point : processor.Points)
						point = {in.Number(), in.Number()};
				}
			}
		}
		if (!in.Good || !in.AtEnd()) return std::nullopt;
		std::vector<MapIssue> issues;
		if (!NormalizeMap(map, issues)) return std::nullopt;
		// Bytes this build would not write itself are not canonical, and accepting
		// them would give one map two signatures.
		const std::vector<std::byte> canonical = EncodeMap(map);
		if (canonical.size() != bytes.size() ||
			(!bytes.empty() && std::memcmp(canonical.data(), bytes.data(), bytes.size()) != 0))
			return std::nullopt;
		return map;
	}

	std::string SignatureOf(const MapDefinition &map) {
		// 64-bit FNV-1a. It tells maps apart; it proves nothing about who wrote one.
		uint64_t hash = 0xcbf29ce484222325ull;
		for (const std::byte byte : EncodeMap(map)) {
			hash ^= static_cast<uint64_t>(byte);
			hash *= 0x100000001b3ull;
		}
		constexpr std::string_view DIGITS = "0123456789abcdef";
		std::string text(16, '0');
		for (size_t index = 0; index < text.size(); index++)
			text[index] = DIGITS[(hash >> (60 - index * 4)) & 0xf];
		return text;
	}
}
