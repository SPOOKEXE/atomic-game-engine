#include "WgslTranslate.hpp"

#include <initializer_list>
#include <map>
#include <spirv-tools/optimizer.hpp>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace engine::render {
	namespace {
		// The header's length, and the word in it that every identifier is below.
		constexpr size_t HEADER = 5, BOUND = 3;
		constexpr uint32_t STORAGE_UNIFORM_CONSTANT = 0;

		enum : uint32_t {
			OP_LINE = 8,
			OP_EXT_INST = 12,
			OP_TYPE_INT = 21,
			OP_TYPE_FLOAT = 22,
			OP_TYPE_VECTOR = 23,
			OP_TYPE_MATRIX = 24,
			OP_TYPE_IMAGE = 25,
			OP_TYPE_SAMPLER = 26,
			OP_TYPE_POINTER = 32,
			OP_CONSTANT = 43,
			OP_FUNCTION = 54,
			OP_VARIABLE = 59,
			OP_DECORATE = 71,
			OP_MEMBER_DECORATE = 72,
			OP_COMPOSITE_CONSTRUCT = 80,
			OP_COMPOSITE_EXTRACT = 81,
			OP_IMAGE_QUERY_SIZE_LOD = 103,
			OP_IMAGE_QUERY_SIZE = 104,
			OP_IMAGE_QUERY_SAMPLES = 107,
			OP_BITCAST = 124,
			OP_IADD = 128,
			OP_FSUB = 131,
			OP_IMUL = 132,
			OP_SREM = 138,
			OP_SMOD = 139,
			OP_VECTOR_TIMES_SCALAR = 142,
			OP_OUTER_PRODUCT = 147,
			OP_UMUL_EXTENDED = 151,
			OP_IS_NAN = 156,
			OP_IS_INF = 157,
			OP_FUNORD_NOT_EQUAL = 183,
			OP_SHIFT_RIGHT_LOGICAL = 194,
			OP_BITWISE_AND = 199,
			OP_BIT_COUNT = 205,
			OP_NO_LINE = 317,
			DECORATION_NON_READABLE = 25,
			DECORATION_BINDING = 33,
			DECORATION_DESCRIPTOR_SET = 34,
			GLSL_FIND_LOWEST_BIT = 73,
			GLSL_FIND_HIGHEST_SIGNED_BIT = 74,
			GLSL_FIND_HIGHEST_BIT = 75,
		};

		using Line = std::span<const uint32_t>;

		template <typename Take> void EachInstruction(std::span<const uint32_t> words, Take &&take) {
			for (size_t at = HEADER; at < words.size();) {
				const uint32_t length = words[at] >> 16;
				if (length == 0 || at + length > words.size()) return;
				take(words[at] & 0xFFFFu, words.subspan(at, length));
				at += length;
			}
		}

		// What the rewriting has to know of a module before it starts.
		struct Facts {
			std::unordered_map<uint32_t, uint32_t> Sets;
			// Variables that are images or samplers.
			std::unordered_set<uint32_t> Handles;
			// A scalar's or vector's scalar type and how many of it there are.
			std::unordered_map<uint32_t, std::pair<uint32_t, uint32_t>> Numbers;
			std::map<std::pair<uint32_t, uint32_t>, uint32_t> Vectors;
			// A matrix type's column type and how many columns it has.
			std::unordered_map<uint32_t, std::pair<uint32_t, uint32_t>> Matrices;
			// The type of each value that is a number.
			std::unordered_map<uint32_t, uint32_t> Types;
			// Image types with layers, and the values of one.
			std::unordered_set<uint32_t> Layered;
			uint32_t Unsigned = 0;
			bool Multiplies = false;

			explicit Facts(std::span<const uint32_t> words) {
				EachInstruction(words, [this](uint32_t kind, Line line) {
					if (kind == OP_DECORATE && line.size() == 4 && line[2] == DECORATION_DESCRIPTOR_SET) {
						Sets[line[1]] = line[3];
					} else if (kind == OP_VARIABLE && line[3] == STORAGE_UNIFORM_CONSTANT) {
						Handles.insert(line[2]);
					} else if (kind == OP_TYPE_FLOAT || kind == OP_TYPE_INT) {
						Numbers[line[1]] = {line[1], 1};
						if (kind == OP_TYPE_INT && line[2] == 32 && line[3] == 0) Unsigned = line[1];
					} else if (kind == OP_TYPE_VECTOR) {
						Numbers[line[1]] = {line[2], line[3]};
						Vectors[{line[2], line[3]}] = line[1];
					} else if (kind == OP_TYPE_MATRIX) {
						Matrices[line[1]] = {line[2], line[3]};
					} else if (kind == OP_TYPE_IMAGE) {
						if (line[5] == 1) Layered.insert(line[1]);
					} else if (line.size() > 2 && Numbers.contains(line[1])) {
						Types.emplace(line[2], line[1]);
					} else if (line.size() > 2 && Layered.contains(line[1])) {
						Layered.insert(line[2]);
					}
					Multiplies = Multiplies || kind == OP_UMUL_EXTENDED;
				});
			}

			uint32_t TypeOf(uint32_t value) const {
				const auto found = Types.find(value);
				return found == Types.end() ? 0 : found->second;
			}
		};

		class Rewriter {
		  public:
			Rewriter(std::span<const uint32_t> words, ShaderStage stage, uint32_t samplers)
				: Known(words), Sampled(stage == ShaderStage::Fragment ? 2 : 0), Samplers(samplers) {
				Out.reserve(words.size() + 256);
				Out.assign(words.begin(), words.begin() + HEADER);
				EachInstruction(words, [this](uint32_t kind, Line line) { Take(kind, line); });
			}

			std::vector<uint32_t> Out;

		  private:
			uint32_t Fresh() {
				return Out[BOUND]++;
			}

			void Put(uint32_t kind, std::initializer_list<uint32_t> operands) {
				Out.push_back(uint32_t(operands.size() + 1) << 16 | kind);
				Out.insert(Out.end(), operands);
			}

			uint32_t Make(uint32_t kind, uint32_t type, uint32_t left, uint32_t right) {
				const uint32_t made = Fresh();
				Put(kind, {type, made, left, right});
				return made;
			}

			// The two halves of a 32 by 32 bit product, which WGSL can only make from 16 bit ones.
			void Multiply(Line line) {
				const uint32_t type = Known.Unsigned, left = line[3], right = line[4];
				const uint32_t leftLow = Make(OP_BITWISE_AND, type, left, LowBits),
							   leftHigh = Make(OP_SHIFT_RIGHT_LOGICAL, type, left, HalfWord),
							   rightLow = Make(OP_BITWISE_AND, type, right, LowBits),
							   rightHigh = Make(OP_SHIFT_RIGHT_LOGICAL, type, right, HalfWord);
				const uint32_t carried =
					Make(OP_SHIFT_RIGHT_LOGICAL, type, Make(OP_IMUL, type, leftLow, rightLow), HalfWord);
				const uint32_t first = Make(OP_IADD, type, Make(OP_IMUL, type, leftHigh, rightLow), carried);
				const uint32_t second = Make(
					OP_IADD,
					type,
					Make(OP_IMUL, type, leftLow, rightHigh),
					Make(OP_BITWISE_AND, type, first, LowBits)
				);
				const uint32_t over = Make(
					OP_IADD,
					type,
					Make(OP_SHIFT_RIGHT_LOGICAL, type, first, HalfWord),
					Make(OP_SHIFT_RIGHT_LOGICAL, type, second, HalfWord)
				);
				const uint32_t high = Make(OP_IADD, type, Make(OP_IMUL, type, leftHigh, rightHigh), over);
				const uint32_t low = Make(OP_IMUL, type, left, right);
				Put(OP_COMPOSITE_CONSTRUCT, {line[1], line[2], low, high});
			}

			// A column for each component of the right vector.
			void Spread(Line line, uint32_t column, uint32_t count) {
				const uint32_t scalar = Known.Numbers.at(column).first;
				std::vector<uint32_t> columns;
				for (uint32_t index = 0; index < count; ++index)
					columns.push_back(Make(
						OP_VECTOR_TIMES_SCALAR,
						column,
						line[3],
						Make(OP_COMPOSITE_EXTRACT, scalar, line[4], index)
					));
				Out.push_back((count + 3) << 16 | OP_COMPOSITE_CONSTRUCT);
				Out.insert(Out.end(), {line[1], line[2]});
				Out.insert(Out.end(), columns.begin(), columns.end());
			}

			// The naga reader looks up the types an image is addressed with and expects to find them.
			void CompleteVectors(uint32_t scalar) {
				for (const uint32_t count : {2u, 3u}) {
					const auto [vector, missing] = Known.Vectors.try_emplace({scalar, count});
					if (!missing) continue;
					vector->second = Fresh();
					Put(OP_TYPE_VECTOR, {vector->second, scalar, count});
				}
			}

			// The size of an image with layers, whose layers WGSL asks for by themselves. SPIR-V has
			// no word for that. The count of samples, which such an image has none of, stands for it
			// until `mono.browserclient/wgsl` has read the module.
			bool Measure(uint32_t kind, Line line) {
				const auto type = Known.Numbers.find(line[1]);
				if (!Known.Layered.contains(line[3]) || type == Known.Numbers.end() ||
					type->second.second != 3)
					return false;
				const uint32_t scalar = type->second.first, size = Fresh(), layers = Fresh();
				const uint32_t pair = Known.Vectors.at({scalar, 2});
				if (kind == OP_IMAGE_QUERY_SIZE_LOD)
					Put(kind, {pair, size, line[3], line[4]});
				else
					Put(kind, {pair, size, line[3]});
				Put(OP_IMAGE_QUERY_SAMPLES, {scalar, layers, line[3]});
				Put(OP_COMPOSITE_CONSTRUCT, {line[1], line[2], size, layers});
				return true;
			}

			void Take(uint32_t kind, Line line) {
				if (kind == OP_LINE || kind == OP_NO_LINE) return;
				// WGSL has write-only images and no write-only buffers.
				if (kind == OP_MEMBER_DECORATE && line.size() == 4 && line[3] == DECORATION_NON_READABLE)
					return;
				if (kind == OP_DECORATE && line.size() == 3 && line[2] == DECORATION_NON_READABLE &&
					!Known.Handles.contains(line[1]))
					return;
				if (kind == OP_FUNCTION && Known.Multiplies && LowBits == 0) {
					LowBits = Fresh();
					HalfWord = Fresh();
					Put(OP_CONSTANT, {Known.Unsigned, LowBits, 0xFFFFu});
					Put(OP_CONSTANT, {Known.Unsigned, HalfWord, 16u});
				}
				switch (kind) {
				case OP_IS_NAN:
					Put(OP_FUNORD_NOT_EQUAL, {line[1], line[2], line[3], line[3]});
					return;
				case OP_IS_INF:
					if (const uint32_t type = Known.TypeOf(line[3]); type != 0) {
						// Taken from itself, an infinity is not a number. Neither is what was none
						// before, and no shader asks one question without the other.
						const uint32_t difference = Make(OP_FSUB, type, line[3], line[3]);
						Put(OP_FUNORD_NOT_EQUAL, {line[1], line[2], difference, difference});
						return;
					}
					break;
				case OP_UMUL_EXTENDED:
					if (Known.TypeOf(line[3]) != Known.Unsigned) break;
					Multiply(line);
					return;
				case OP_OUTER_PRODUCT:
					if (const auto matrix = Known.Matrices.find(line[1]); matrix != Known.Matrices.end()) {
						Spread(line, matrix->second.first, matrix->second.second);
						return;
					}
					break;
				case OP_SMOD:
					// GLSL leaves `%` of a negative number open, and the reader makes the vector
					// form of this one wrongly.
					Put(OP_SREM, {line[1], line[2], line[3], line[4]});
					return;
				case OP_IMAGE_QUERY_SIZE_LOD:
				case OP_IMAGE_QUERY_SIZE:
					if (Measure(kind, line)) return;
					break;
				case OP_BIT_COUNT:
					if (Known.TypeOf(line[3]) == line[1] || Known.TypeOf(line[3]) == 0) break;
					Put(OP_BIT_COUNT, {Known.TypeOf(line[3]), Out[BOUND], line[3]});
					Put(OP_BITCAST, {line[1], line[2], Fresh()});
					return;
				case OP_EXT_INST:
					// WGSL's answer has the type of what was asked about, GLSL's is always signed.
					if (line[4] < GLSL_FIND_LOWEST_BIT || line[4] > GLSL_FIND_HIGHEST_BIT) break;
					if (Known.TypeOf(line[5]) == line[1] || Known.TypeOf(line[5]) == 0) break;
					Put(OP_EXT_INST, {Known.TypeOf(line[5]), Out[BOUND], line[3], line[4], line[5]});
					Put(OP_BITCAST, {line[1], line[2], Fresh()});
					return;
				default:
					break;
				}
				Out.insert(Out.end(), line.begin(), line.end());
				if (kind == OP_TYPE_INT || kind == OP_TYPE_FLOAT) CompleteVectors(line[1]);
				if (kind != OP_DECORATE || line.size() != 4 || line[2] != DECORATION_BINDING) return;
				// A sampler is a pair of bindings in WGSL, a texture and then how it is read.
				const auto set = Known.Sets.find(line[1]);
				if (set == Known.Sets.end() || set->second != Sampled) return;
				Out.back() = line[3] < Samplers ? line[3] * 2 : line[3] + Samplers;
			}

			Facts Known;
			// The set that holds textures and read-only storage, and how many samplers are in it.
			uint32_t Sampled, Samplers;
			// The constants of `Multiply`, once there are any.
			uint32_t LowBits = 0, HalfWord = 0;
		};
	}

	namespace {
		// A sampler taken out of a pair has its texture's binding, and moves to the free one after it.
		void PlaceSamplers(std::vector<uint32_t> &words) {
			// The sampler type, the pointers to it, and then the variables of those.
			std::unordered_set<uint32_t> types, samplers;
			EachInstruction(words, [&](uint32_t kind, Line line) {
				if (kind == OP_TYPE_SAMPLER) types.insert(line[1]);
				if (kind == OP_TYPE_POINTER && types.contains(line[3])) types.insert(line[1]);
				if (kind == OP_VARIABLE && types.contains(line[1])) samplers.insert(line[2]);
			});
			EachInstruction(words, [&](uint32_t kind, Line line) {
				if (kind == OP_DECORATE && line.size() == 4 && line[2] == DECORATION_BINDING &&
					samplers.contains(line[1]))
					++words[size_t(line.data() - words.data()) + 3];
			});
		}
	}

	std::vector<uint32_t> PrepareForWgsl(
		std::span<const uint32_t> words, ShaderStage stage, uint32_t samplers, std::string &error
	) {
		if (words.size() < HEADER) {
			error = "no SPIR-V";
			return {};
		}
		const Rewriter rewritten(words, stage, samplers);

		std::string said;
		std::vector<uint32_t> split;
		spvtools::Optimizer optimizer(SPV_ENV_VULKAN_1_0);
		optimizer.SetMessageConsumer(
			[&said](spv_message_level_t, const char *, const spv_position_t &, const char *message) {
				said = message;
			}
		);
		// The reader knows no constant that is settled later, and an input nobody reads may have a
		// binding past those the pipeline counts.
		optimizer.RegisterPass(spvtools::CreateFreezeSpecConstantValuePass())
			.RegisterPass(spvtools::CreateFoldSpecConstantOpAndCompositePass())
			.RegisterPass(spvtools::CreateEliminateDeadFunctionsPass())
			.RegisterPass(spvtools::CreateDeadVariableEliminationPass())
			.RegisterPass(spvtools::CreateSplitCombinedImageSamplerPass());
		spvtools::OptimizerOptions options;
		options.set_run_validator(false);
		if (!optimizer.Run(rewritten.Out.data(), rewritten.Out.size(), &split, options)) {
			error = "its combined samplers cannot be split: " + said;
			return {};
		}
		PlaceSamplers(split);
		return split;
	}
}
