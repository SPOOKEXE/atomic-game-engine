#include "RobloxEnums.hpp"
#include "RobloxProperties.hpp"

#include <engine/bake/RobloxModel.hpp>
#include <engine/parallel/Jobs.hpp>

#include <glm/gtc/quaternion.hpp>
#include <glm/mat3x3.hpp>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <deque>
#include <iterator>
#include <limits>
#include <rbxl/blob.hpp>
#include <rbxl/rbxl.hpp>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::bake {
	core::Color3 RobloxColour(float r, float g, float b) {
		const auto linear = [](float channel) {
			return channel <= 0.04045f ? channel / 12.92f : std::pow((channel + 0.055f) / 1.055f, 2.4f);
		};
		return {linear(r), linear(g), linear(b)};
	}

	namespace {
		constexpr size_t MAXIMUM_ROBLOX_FILE_BYTES = 256ull * 1024ull * 1024ull;

		// Passes how far the read has come to the caller's callback, and its wish
		// to stop to every thread that helps. Only the thread that made this
		// calls the callback; the others only learn that they should stop.
		class ReadProgress {
		  public:
			explicit ReadProgress(const RobloxReadProgress &report) : Report(report) {}

			// Called with the part of the whole that is done. The callback hears
			// of it at most once per `INTERVAL`, because a call costs more than
			// the small pieces of work between two calls.
			// @return `false` once the read should stop.
			bool Step(float fraction) {
				if (Report && std::this_thread::get_id() == Owner && !Stopped()) {
					const Clock::time_point now = Clock::now();
					if (now - Last >= INTERVAL) {
						Last = now;
						Tell(fraction);
					}
				}
				return !Stopped();
			}

			// Reports a stage's end whatever the interval says.
			bool Finish(float fraction) {
				if (Report && !Stopped()) {
					Last = Clock::now();
					Tell(fraction);
				}
				return !Stopped();
			}

			[[nodiscard]] bool Stopped() const {
				return Stop.load(std::memory_order_relaxed);
			}

		  private:
			using Clock = std::chrono::steady_clock;
			static constexpr std::chrono::milliseconds INTERVAL{20};

			void Tell(float fraction) {
				Highest = std::max(Highest, std::min(fraction, 1.0f));
				if (!Report(Highest)) Stop.store(true, std::memory_order_relaxed);
			}

			const RobloxReadProgress &Report;
			const std::thread::id Owner = std::this_thread::get_id();
			Clock::time_point Last{};
			float Highest = 0.0f;
			std::atomic<bool> Stop{false};
		};

		// Where decoding ends, and where conversion does, on the caller's scale.
		constexpr float DECODED_FRACTION = 0.3f;
		constexpr float CONVERTED_FRACTION = 0.98f;

		std::string Lowercase(std::string_view text) {
			std::string lowered(text);
			std::transform(lowered.begin(), lowered.end(), lowered.begin(), [](unsigned char character) {
				return static_cast<char>(std::tolower(character));
			});
			return lowered;
		}

		bool IsScript(std::string_view className) {
			return className == "Script" || className == "LocalScript" || className == "ModuleScript";
		}

		RobloxAssetKind AssetKindFor(std::string_view className, std::string_view propertyName) {
			const std::string hint = Lowercase(std::string(className) + "." + std::string(propertyName));
			if (hint.find("animation") != std::string::npos) {
				return RobloxAssetKind::Animation;
			}
			if (hint.find("sound") != std::string::npos || hint.find("audio") != std::string::npos) {
				return RobloxAssetKind::Audio;
			}
			if (hint.find("font") != std::string::npos) {
				return RobloxAssetKind::Font;
			}
			if (hint.find("mesh") != std::string::npos) {
				return RobloxAssetKind::Mesh;
			}
			if (hint.find("video") != std::string::npos) {
				return RobloxAssetKind::Video;
			}
			if (hint.find("texture") != std::string::npos || hint.find("image") != std::string::npos ||
				hint.find("decal") != std::string::npos || hint.find("skybox") != std::string::npos ||
				hint.find("template") != std::string::npos || hint.find("graphic") != std::string::npos) {
				return RobloxAssetKind::Texture;
			}
			return RobloxAssetKind::Unknown;
		}

		bool IsDigits(std::string_view text) {
			return !text.empty() && std::all_of(text.begin(), text.end(), [](unsigned char character) {
				return std::isdigit(character);
			});
		}

		std::string NumericIdentifier(std::string_view uri) {
			const std::string lowered = Lowercase(uri);
			size_t begin = std::string::npos;
			const size_t scheme = lowered.find("rbxassetid://");
			if (scheme != std::string::npos) {
				begin = scheme + std::string_view("rbxassetid://").size();
			} else {
				const size_t query = lowered.find("id=");
				if (query != std::string::npos) {
					begin = query + 3;
				}
			}

			if (begin == std::string::npos || begin >= uri.size()) {
				return IsDigits(uri) ? std::string(uri) : std::string{};
			}

			size_t end = begin;
			while (end < uri.size() && std::isdigit(static_cast<unsigned char>(uri[end]))) {
				end++;
			}
			return end == begin ? std::string{} : std::string(uri.substr(begin, end - begin));
		}

		void AddAsset(
			RobloxModel &model,
			std::string_view uri,
			RobloxAssetKind kind,
			std::string_view path,
			std::string_view className,
			std::string_view propertyName
		) {
			if (uri.empty()) {
				return;
			}

			const std::string identifier = NumericIdentifier(uri);
			model.Assets.push_back(
				RobloxAssetReference{
					identifier.empty() ? std::string(uri) : identifier,
					std::string(uri),
					kind,
					std::string(path),
					std::string(className),
					std::string(propertyName),
				}
			);
		}

		void FindEmbeddedAssets(
			RobloxModel &model,
			std::string_view text,
			std::string_view lowered,
			RobloxAssetKind kind,
			std::string_view path,
			std::string_view className,
			std::string_view propertyName
		) {
			static constexpr std::string_view PREFIXES[] = {
				"rbxassetid://",
				"https://www.roblox.com/asset/?id=",
				"http://www.roblox.com/asset/?id=",
				"https://assetdelivery.roblox.com/v1/asset/?id=",
				"http://assetdelivery.roblox.com/v1/asset/?id=",
			};

			for (const std::string_view prefix : PREFIXES) {
				size_t at = 0;
				while ((at = lowered.find(prefix, at)) != std::string_view::npos) {
					size_t end = at + prefix.size();
					while (end < text.size() && std::isdigit(static_cast<unsigned char>(text[end]))) {
						end++;
					}
					if (end > at + prefix.size()) {
						AddAsset(model, text.substr(at, end - at), kind, path, className, propertyName);
					}
					at = std::max(end, at + 1);
				}
			}
		}

		engine::core::CFrame ToCFrame(const rbxl::CFrame &source) {
			glm::mat3 rotation(1.0f);
			for (glm::length_t row = 0; row < 3; row++) {
				for (glm::length_t column = 0; column < 3; column++) {
					rotation[column][row] = source.rotation[row * 3 + column];
				}
			}
			return engine::core::CFrame(
				engine::core::Vector3{source.position.x, source.position.y, source.position.z},
				glm::quat_cast(rotation)
			);
		}

		bool ConvertValue(rbxl::Variant &source, RobloxValue &out) {
			using Type = rbxl::VariantType;
			switch (rbxl::variantTypeOf(source)) {
			case Type::String:
				out.Set(std::move(std::get<std::string>(source)));
				return true;
			case Type::Bool:
				out.Set(std::get<bool>(source));
				return true;
			case Type::Int32:
				out.Set(static_cast<int64_t>(std::get<int32_t>(source)));
				return true;
			case Type::Int64:
				out.Set(std::get<int64_t>(source));
				return true;
			case Type::Float32:
				out.Set(static_cast<double>(std::get<float>(source)));
				return true;
			case Type::Float64:
				out.Set(std::get<double>(source));
				return true;
			case Type::UDim: {
				const rbxl::UDim &value = std::get<rbxl::UDim>(source);
				out.Set(engine::core::UDim{value.scale, static_cast<float>(value.offset)});
				return true;
			}
			case Type::UDim2: {
				const rbxl::UDim2 &value = std::get<rbxl::UDim2>(source);
				out.Set(
					engine::core::UDim2{
						value.x.scale,
						static_cast<float>(value.x.offset),
						value.y.scale,
						static_cast<float>(value.y.offset),
					}
				);
				return true;
			}
			case Type::Color3: {
				const rbxl::Color3 &value = std::get<rbxl::Color3>(source);
				out.Set(RobloxColour(value.r, value.g, value.b));
				return true;
			}
			case Type::Color3uint8: {
				const rbxl::Color3uint8 &value = std::get<rbxl::Color3uint8>(source);
				out.Set(engine::core::Color3::FromRGB(value.r, value.g, value.b));
				return true;
			}
			case Type::Vector2: {
				const rbxl::Vector2 &value = std::get<rbxl::Vector2>(source);
				out.Set(engine::core::Vector2{value.x, value.y});
				return true;
			}
			case Type::Vector2int16: {
				const rbxl::Vector2int16 &value = std::get<rbxl::Vector2int16>(source);
				out.Set(engine::core::Vector2{static_cast<float>(value.x), static_cast<float>(value.y)});
				return true;
			}
			case Type::Vector3: {
				const rbxl::Vector3 &value = std::get<rbxl::Vector3>(source);
				out.Set(engine::core::Vector3{value.x, value.y, value.z});
				return true;
			}
			case Type::Vector3int16: {
				const rbxl::Vector3int16 &value = std::get<rbxl::Vector3int16>(source);
				out.Set(
					engine::core::Vector3{
						static_cast<float>(value.x),
						static_cast<float>(value.y),
						static_cast<float>(value.z),
					}
				);
				return true;
			}
			case Type::CFrame:
				out.Set(ToCFrame(std::get<rbxl::CFrame>(source)));
				return true;
			case Type::OptionalCFrame: {
				const rbxl::OptionalCFrame &value = std::get<rbxl::OptionalCFrame>(source);
				if (!value.hasValue) {
					return false;
				}
				out.Set(ToCFrame(value.value));
				return true;
			}
			case Type::Rect: {
				const rbxl::Rect &value = std::get<rbxl::Rect>(source);
				out.Set(engine::core::Rect{value.min.x, value.min.y, value.max.x, value.max.y});
				return true;
			}
			case Type::NumberRange: {
				const rbxl::NumberRange &value = std::get<rbxl::NumberRange>(source);
				out.Set(engine::core::NumberRange{value.min, value.max});
				return true;
			}
			case Type::NumberSequence: {
				const auto &points = std::get<rbxl::NumberSequence>(source).keypoints;
				if (points.size() > core::SEQUENCE_CAPACITY) {
					return false;
				}
				RobloxNumberSequence sequence;
				sequence.reserve(points.size());
				for (const auto &point : points) {
					sequence.emplace_back(point.time, point.value, point.envelope);
				}
				out.Set(std::move(sequence));
				return true;
			}
			case Type::ColorSequence: {
				const auto &points = std::get<rbxl::ColorSequence>(source).keypoints;
				if (points.size() > core::SEQUENCE_CAPACITY) {
					return false;
				}
				RobloxColorSequence sequence;
				sequence.reserve(points.size());
				for (const auto &point : points) {
					if (point.envelope != 0.0f) {
						return false;
					}
					sequence.emplace_back(
						point.time, RobloxColour(point.color.r, point.color.g, point.color.b)
					);
				}
				out.Set(std::move(sequence));
				return true;
			}
			case Type::Content: {
				rbxl::Content &value = std::get<rbxl::Content>(source);
				if (value.sourceType == rbxl::Content::SourceType::Object) {
					return false;
				}
				out.Set(std::move(value.uri));
				return true;
			}
			case Type::ContentId:
				out.Set(std::move(std::get<rbxl::ContentId>(source).url));
				return true;
			case Type::ProtectedString:
				out.Set(std::move(std::get<rbxl::ProtectedString>(source).value));
				return true;
			case Type::SharedString:
				out.Set(std::move(std::get<rbxl::SharedString>(source).value));
				return true;
			case Type::NetAssetRef:
				out.Set(std::move(std::get<rbxl::NetAssetRef>(source).value));
				return true;
			case Type::Nil:
			case Type::Ray:
			case Type::Faces:
			case Type::Axes:
			case Type::BrickColor:
			case Type::Region3:
			case Type::Region3int16:
			case Type::EnumValue:
			case Type::EnumItem:
			case Type::Ref:
			case Type::PhysicalProperties:
			case Type::Font:
			case Type::UniqueId:
			case Type::SecurityCapabilities:
			case Type::BinaryString:
			case Type::Bytecode:
				return false;
			}
			return false;
		}

		void AnalyzeText(
			RobloxModel &model,
			std::string_view text,
			std::string_view path,
			std::string_view className,
			std::string_view propertyName,
			bool explicitContent
		) {
			// Everything below needs a scheme's `://` or a bare number. Most text is
			// names, labels and packed bytes with neither, and leaving here keeps a
			// large place from lowercasing every string.
			if (text.find("://") == std::string_view::npos && !IsDigits(text)) {
				return;
			}
			const RobloxAssetKind kind = AssetKindFor(className, propertyName);
			const std::string lowered = Lowercase(text);
			FindEmbeddedAssets(model, text, lowered, kind, path, className, propertyName);
			const bool hasEmbeddedNumeric = lowered.find("rbxassetid://") != std::string::npos ||
											lowered.find("id=") != std::string::npos;
			const bool assetScheme = lowered.starts_with("rbxasset://") || lowered.starts_with("http://") ||
									 lowered.starts_with("https://");
			const bool numericAsset = kind != RobloxAssetKind::Unknown && IsDigits(text);
			const bool otherContentScheme = explicitContent && lowered.find("://") != std::string::npos;
			if (!hasEmbeddedNumeric && (assetScheme || numericAsset || otherContentScheme)) {
				AddAsset(model, text, kind, path, className, propertyName);
			}
		}

		// Every instance in the order the tree is written: a parent before its
		// children, siblings in order. Refuses a tree past the import's bounds.
		bool OrderTree(const rbxl::Dom &dom, std::vector<rbxl::InstanceId> &order, std::string &failure) {
			if (dom.instanceCount() > MAXIMUM_ROBLOX_INSTANCES) {
				failure = "Roblox file declares more than " + std::to_string(MAXIMUM_ROBLOX_INSTANCES) +
						  " instances";
				return false;
			}

			std::vector<rbxl::InstanceId> roots = dom.roots();
			std::sort(roots.begin(), roots.end());
			std::vector<std::pair<rbxl::InstanceId, uint32_t>> pending;
			for (auto root = roots.rbegin(); root != roots.rend(); ++root) {
				pending.emplace_back(*root, 1);
			}
			order.reserve(dom.instanceCount());
			while (!pending.empty()) {
				const auto [id, depth] = pending.back();
				pending.pop_back();
				if (!dom.valid(id)) {
					failure = "Roblox file contains an invalid instance reference";
					return false;
				}
				if (depth > MAXIMUM_ROBLOX_DEPTH) {
					failure = "Roblox instance tree is deeper than " + std::to_string(MAXIMUM_ROBLOX_DEPTH);
					return false;
				}
				order.push_back(id);
				const auto &children = dom.at(id).children;
				for (auto child = children.rbegin(); child != children.rend(); ++child) {
					pending.emplace_back(*child, depth + 1);
				}
			}
			return true;
		}

		// Where one worker's conversion goes. Lost values are grouped as they
		// arrive, keyed by class, property, type and reason, so a place that
		// loses millions of values holds one row per group.
		constexpr std::string_view NO_REPRESENTATION =
			"the engine-facing Roblox value vocabulary has no lossless representation";
		constexpr std::string_view NO_TARGET = "names no instance in this file";
		constexpr std::string_view NO_ENUM_NAME = "no Roblox enum name is known for this value";

		// What the conversion needs to know about one property name of the file,
		// worked out once instead of for every value.
		struct PropertyPlan {
			// The name scripts use.
			std::string Name;
			bool IsName = false;
			bool IsBlob = false;
			bool IsSource = false;
			// The enums this name may stand for, in the table's order.
			std::vector<const RobloxEnumProperty *> Enums;
		};

		// Shared by every shard and read-only while they work.
		struct Plans {
			// By the DOM's name id.
			std::vector<PropertyPlan> Properties;
			// A small number for each class name, by instance.
			std::vector<uint32_t> ClassOf;
			// Preorder index of every DOM instance, for turning a `Ref` into a
			// `RobloxReference`.
			std::vector<uint32_t> Preorder;
		};

		std::vector<PropertyPlan> PlanProperties(const rbxl::StringPool &names) {
			std::vector<PropertyPlan> plans(names.size());
			for (size_t id = 0; id < plans.size(); id++) {
				PropertyPlan &plan = plans[id];
				plan.Name = PublicRobloxPropertyName(names.name(static_cast<rbxl::NameId>(id)));
				plan.IsName = plan.Name == "Name";
				plan.IsBlob = plan.Name == "Tags" || plan.Name == "AttributesSerialize";
				plan.IsSource = plan.Name == "Source";
				for (const RobloxEnumProperty &property : roblox_enums::PROPERTIES) {
					if (property.PropertyName == plan.Name) plan.Enums.push_back(&property);
				}
			}
			return plans;
		}

		std::vector<uint32_t> NumberClasses(const rbxl::Dom &dom) {
			std::vector<uint32_t> classOf(dom.instanceCount());
			std::unordered_map<std::string_view, uint32_t> numbers;
			for (rbxl::InstanceId id = 0; id < classOf.size(); id++) {
				// A file lists the instances of a class together.
				const std::string &name = dom.at(id).className;
				if (id > 0 && name == dom.at(id - 1).className) {
					classOf[id] = classOf[id - 1];
				} else {
					classOf[id] =
						numbers.try_emplace(name, static_cast<uint32_t>(numbers.size())).first->second;
				}
			}
			return classOf;
		}

		// One group of lost values as numbers: which class and property, and the
		// addresses of the two static texts.
		struct LostKey {
			uint32_t Class = 0;
			uint32_t Property = 0;
			const char *Type = nullptr;
			const char *Reason = nullptr;
			bool operator==(const LostKey &) const = default;
		};
		struct LostKeyHash {
			size_t operator()(const LostKey &key) const {
				size_t hash = (static_cast<size_t>(key.Class) << 32) | key.Property;
				hash = (hash ^ reinterpret_cast<uintptr_t>(key.Type)) * 0x9E3779B97F4A7C15ull;
				hash =
					(hash ^ (hash >> 29) ^ reinterpret_cast<uintptr_t>(key.Reason)) * 0x9E3779B97F4A7C15ull;
				return hash ^ (hash >> 32);
			}
		};

		struct Output {
			RobloxModel Model;
			const Plans *Shared = nullptr;
			std::unordered_map<std::string, size_t> LostIndex;
			std::unordered_map<LostKey, size_t, LostKeyHash> LostValues;

			// One instance's properties, before and after conversion. Kept here so
			// their storage serves the next instance too.
			std::vector<std::pair<rbxl::NameId, rbxl::Variant>> Row;
			std::vector<RobloxProperty> Kept;

			// `Lose` for a property value. A place loses millions, so all but the
			// first of a group only count.
			void LoseValue(
				std::string_view path,
				const std::string &className,
				uint32_t classNumber,
				rbxl::NameId property,
				std::string_view robloxType,
				std::string_view reason
			) {
				const auto [found, inserted] = LostValues.try_emplace(
					LostKey{classNumber, property, robloxType.data(), reason.data()}, 0
				);
				if (inserted) {
					found->second =
						Lose(path, className, Shared->Properties[property].Name, robloxType, reason);
				} else {
					Model.LostProperties[found->second].Count++;
				}
			}

			// @return The group's row in `Model.LostProperties`.
			size_t Lose(
				std::string_view path,
				std::string_view className,
				std::string_view propertyName,
				std::string_view robloxType,
				std::string_view reason,
				size_t count = 1
			) {
				// Type and reason are static texts, so their addresses name them.
				std::string key;
				key.reserve(className.size() + propertyName.size() + 2 + 2 * sizeof(uintptr_t));
				key.append(className).append(1, '\0').append(propertyName).append(1, '\0');
				for (const uintptr_t text :
					 {reinterpret_cast<uintptr_t>(robloxType.data()),
					  reinterpret_cast<uintptr_t>(reason.data())}) {
					key.append(reinterpret_cast<const char *>(&text), sizeof(text));
				}
				const auto [found, inserted] =
					LostIndex.try_emplace(std::move(key), Model.LostProperties.size());
				if (inserted) {
					Model.LostProperties.push_back(
						RobloxLostProperty{
							std::string(path),
							std::string(className),
							std::string(propertyName),
							robloxType,
							reason,
							count
						}
					);
				} else {
					Model.LostProperties[found->second].Count += count;
				}
				return found->second;
			}
		};

		// Decodes the `Tags` or `AttributesSerialize` blob onto `instance`.
		// Returns false when the value is not a blob of the expected shape, so
		// the caller keeps it as an ordinary property.
		bool DecodeBlob(
			const rbxl::Variant &source,
			std::string_view propertyName,
			std::string_view path,
			RobloxInstance &instance,
			Output &output
		) {
			std::vector<uint8_t> bytes;
			if (const auto *text = std::get_if<std::string>(&source)) {
				bytes.assign(text->begin(), text->end());
			} else if (const auto *binary = std::get_if<rbxl::BinaryString>(&source)) {
				bytes = binary->data;
			} else if (const auto *shared = std::get_if<rbxl::SharedString>(&source)) {
				// Studio writes a place's tags through its shared string table.
				bytes.assign(shared->value.begin(), shared->value.end());
			} else {
				return false;
			}

			if (propertyName == "Tags") {
				auto tags = rbxl::blob::parseTags(bytes);
				if (!tags) {
					return false;
				}
				for (std::string &tag : tags.value()) {
					if (!tag.empty()) {
						instance.Tags.push_back(std::move(tag));
					}
				}
				return true;
			}

			auto attributes = rbxl::blob::parseAttributes(bytes);
			if (!attributes) {
				return false;
			}
			for (auto &[name, attribute] : attributes.value()) {
				RobloxValue value;
				if (!ConvertValue(attribute, value)) {
					output.Lose(
						path,
						instance.ClassName,
						"Attributes." + name,
						rbxl::variantTypeName(rbxl::variantTypeOf(attribute)),
						NO_REPRESENTATION
					);
					continue;
				}
				instance.Attributes.push_back(RobloxProperty{name, std::move(value)});
			}
			return true;
		}

		// Converts one instance's own properties and leaves its children to the
		// caller. `path` arrives as the parent's path and leaves as this one's.
		RobloxInstance
		BuildNode(rbxl::ColumnDom &file, rbxl::InstanceId id, std::string &path, Output &output) {
			RobloxModel &model = output.Model;
			const Plans &plans = *output.Shared;
			const uint32_t classNumber = plans.ClassOf[id];
			RobloxInstance instance;
			instance.ClassName = std::move(file.dom().at(id).className);

			auto &row = output.Row;
			file.takeProperties(id, row);
			for (auto &[nameId, value] : row) {
				// Only the stored spelling `Name` counts, and it is public.
				if (!plans.Properties[nameId].IsName) continue;
				if (std::string *name = std::get_if<std::string>(&value)) instance.Name = std::move(*name);
				break;
			}
			if (instance.Name.empty()) {
				instance.Name = instance.ClassName;
			}
			if (!path.empty()) path += '/';
			path += instance.Name;
			const bool isScript = IsScript(instance.ClassName);

			auto &kept = output.Kept;
			kept.clear();
			for (auto &[nameId, sourceValue] : row) {
				const PropertyPlan &plan = plans.Properties[nameId];
				if (plan.IsName) {
					continue;
				}
				const std::string &propertyName = plan.Name;
				const auto lose = [&](std::string_view type, std::string_view reason) {
					output.LoseValue(path, instance.ClassName, classNumber, nameId, type, reason);
				};

				const rbxl::VariantType sourceType = rbxl::variantTypeOf(sourceValue);
				const bool explicitContent = sourceType == rbxl::VariantType::Content ||
											 sourceType == rbxl::VariantType::ContentId ||
											 sourceType == rbxl::VariantType::NetAssetRef;
				if (sourceType == rbxl::VariantType::Font) {
					const rbxl::Font &font = std::get<rbxl::Font>(sourceValue);
					AnalyzeText(model, font.family, path, instance.ClassName, propertyName, true);
				}

				if (plan.IsBlob && DecodeBlob(sourceValue, propertyName, path, instance, output)) {
					continue;
				}

				RobloxValue value;
				if (sourceType == rbxl::VariantType::Ref) {
					// An unset reference is Roblox's nil, which is what a property
					// left out already means.
					const rbxl::InstanceId target = std::get<rbxl::Ref>(sourceValue).target;
					if (target == rbxl::kNoInstance) {
						continue;
					}
					if (target >= plans.Preorder.size()) {
						lose("Ref", NO_TARGET);
						continue;
					}
					value.Set(RobloxReference{plans.Preorder[target]});
				} else if (sourceType == rbxl::VariantType::EnumValue) {
					// Named through Roblox's own table, then checked by the
					// engine's enum table on the way in.
					std::string_view member;
					for (const RobloxEnumProperty *known : plan.Enums) {
						if (known->ClassName.empty() || known->ClassName == instance.ClassName) {
							member =
								RobloxEnumName(known->Members, std::get<rbxl::EnumValue>(sourceValue).value);
							break;
						}
					}
					if (member.empty()) {
						lose("EnumValue", NO_ENUM_NAME);
						continue;
					}
					value.Set(std::string(member));
				} else if (!ConvertValue(sourceValue, value)) {
					lose(rbxl::variantTypeName(sourceType), NO_REPRESENTATION);
					continue;
				} else if (value.Kind() == RobloxValueKind::Text) {
					const std::string &text = value.As<std::string>();
					AnalyzeText(model, text, path, instance.ClassName, propertyName, explicitContent);
					if (isScript && plan.IsSource) {
						model.Scripts.push_back(RobloxScript{path, instance.ClassName, text});
					}
				}
				kept.push_back(RobloxProperty{propertyName, std::move(value)});
			}
			// Moved at the end into storage of exactly the right size: how many
			// properties survive is not known before.
			instance.Properties.assign(
				std::make_move_iterator(kept.begin()), std::make_move_iterator(kept.end())
			);
			return instance;
		}

		// `path` is the parent's path, and is that again on return.
		RobloxInstance
		BuildInstance(rbxl::ColumnDom &file, rbxl::InstanceId id, std::string &path, Output &output) {
			const size_t parentLength = path.size();
			RobloxInstance instance = BuildNode(file, id, path, output);
			rbxl::Instance &source = file.dom().at(id);
			instance.Children.reserve(source.children.size());
			for (const rbxl::InstanceId child : source.children) {
				instance.Children.push_back(BuildInstance(file, child, path, output));
			}
			decltype(source.children){}.swap(source.children);
			path.resize(parentLength);
			return instance;
		}

		template <typename T> void Append(std::vector<T> &into, std::vector<T> &from) {
			into.insert(
				into.end(), std::make_move_iterator(from.begin()), std::make_move_iterator(from.end())
			);
		}

		// A subtree left for the job pool.
		struct Subtree {
			rbxl::InstanceId Id = 0;
			std::string ParentPath;
			RobloxInstance *Slot = nullptr;
		};

		// One unit of tree conversion: neighbouring subtrees that one worker
		// converts in order. They share a shard, and shards join in plan order,
		// which is the tree's preorder, so the result matches a serial
		// conversion. The shard may already hold the node above the first one.
		struct Bundle {
			std::vector<Subtree> Subtrees;
			size_t Instances = 0;
			Output Shard;
		};

		// Number of instances under each instance, itself included.
		std::vector<size_t> SubtreeSizes(const rbxl::Dom &dom, const std::vector<rbxl::InstanceId> &order) {
			std::vector<size_t> sizes(dom.instanceCount(), 1);
			for (auto id = order.rbegin(); id != order.rend(); ++id) {
				const rbxl::InstanceId parent = dom.at(*id).parent;
				if (parent != rbxl::kNoInstance) sizes[parent] += sizes[*id];
			}
			return sizes;
		}

		// Splits the tree under `id` until every subtree left whole is at most
		// `threshold` instances, converting the nodes above them in order.
		void Split(
			rbxl::ColumnDom &file,
			rbxl::InstanceId id,
			const std::string &parentPath,
			RobloxInstance *slot,
			const std::vector<size_t> &sizes,
			size_t threshold,
			const Plans &shared,
			std::deque<Bundle> &bundles
		) {
			rbxl::Instance &source = file.dom().at(id);
			if (sizes[id] <= threshold || source.children.empty()) {
				if (bundles.empty() || bundles.back().Instances >= threshold) {
					bundles.emplace_back().Shard.Shared = &shared;
				}
				Bundle &bundle = bundles.back();
				bundle.Subtrees.push_back(Subtree{id, parentPath, slot});
				bundle.Instances += sizes[id];
				return;
			}
			// Its rows come after everything planned so far, so it opens a bundle.
			Bundle &bundle = bundles.emplace_back();
			bundle.Shard.Shared = &shared;
			std::string path = parentPath;
			*slot = BuildNode(file, id, path, bundle.Shard);
			slot->Children.resize(source.children.size());
			for (size_t index = 0; index < source.children.size(); index++) {
				Split(
					file,
					source.children[index],
					path,
					&slot->Children[index],
					sizes,
					threshold,
					shared,
					bundles
				);
			}
			decltype(source.children){}.swap(source.children);
		}

		// Converts the whole tree, with the subtrees on the job pool. Leaves
		// `model` unfinished when `progress` asked to stop.
		void BuildTree(
			rbxl::ColumnDom &file,
			const std::vector<rbxl::InstanceId> &order,
			RobloxModel &model,
			ReadProgress &progress
		) {
			const rbxl::Dom &dom = file.dom();
			const std::vector<size_t> sizes = SubtreeSizes(dom, order);
			if (!progress.Step(DECODED_FRACTION)) return;

			// Numbered before conversion, which consumes each node's child list.
			Plans shared;
			shared.Properties = PlanProperties(dom.names());
			shared.ClassOf = NumberClasses(dom);
			shared.Preorder.resize(dom.instanceCount(), 0);
			for (size_t at = 0; at < order.size(); at++) {
				shared.Preorder[order[at]] = static_cast<uint32_t>(at);
			}

			if (!progress.Step(DECODED_FRACTION)) return;

			const size_t workers = std::max<size_t>(engine::parallel::Jobs::WorkerCount(), 1);
			const size_t threshold = std::max<size_t>(dom.instanceCount() / (workers * 32), 256);
			std::deque<Bundle> bundles;
			model.Roots.resize(dom.roots().size());
			for (size_t root = 0, at = 0; root < model.Roots.size(); root++, at += sizes[order[at]]) {
				Split(file, order[at], {}, &model.Roots[root], sizes, threshold, shared, bundles);
			}

			std::atomic<size_t> converted{0};
			engine::parallel::Jobs::For(
				bundles.size(),
				1,
				[&](size_t begin, size_t end) {
					for (size_t index = begin; index < end; index++) {
						Bundle &bundle = bundles[index];
						for (Subtree &tree : bundle.Subtrees) {
							const float done = static_cast<float>(converted.load(std::memory_order_relaxed)) /
											   static_cast<float>(dom.instanceCount());
							if (!progress.Step(
									DECODED_FRACTION + (CONVERTED_FRACTION - DECODED_FRACTION) * done
								))
								return;
							*tree.Slot = BuildInstance(file, tree.Id, tree.ParentPath, bundle.Shard);
							converted.fetch_add(sizes[tree.Id], std::memory_order_relaxed);
						}
					}
				},
				2
			);
			Output joined;
			for (Bundle &bundle : bundles) {
				if (!progress.Step(CONVERTED_FRACTION)) return;
				Append(model.Assets, bundle.Shard.Model.Assets);
				Append(model.Scripts, bundle.Shard.Model.Scripts);
				for (const RobloxLostProperty &lost : bundle.Shard.Model.LostProperties) {
					joined.Lose(
						lost.InstancePath,
						lost.ClassName,
						lost.PropertyName,
						lost.RobloxType,
						lost.Reason,
						lost.Count
					);
				}
			}
			model.LostProperties = std::move(joined.Model.LostProperties);
		}
	}

	bool ReadRobloxFile(
		std::span<const std::byte> bytes,
		RobloxModel &out,
		std::string &failure,
		const RobloxReadProgress &report
	) {
		if (bytes.empty()) {
			failure = "Roblox file is empty";
			return false;
		}
		if (bytes.size() > MAXIMUM_ROBLOX_FILE_BYTES) {
			failure = "Roblox file is larger than the 256 MiB import limit";
			return false;
		}

		ReadProgress progress(report);
		const auto stopped = [&] {
			failure = ROBLOX_READ_STOPPED;
			return false;
		};
		if (!progress.Finish(0.0f)) return stopped();

		const auto *data = reinterpret_cast<const uint8_t *>(bytes.data());
		rbxl::LoadOptions options;
		options.progress = [&](float fraction) { return progress.Step(DECODED_FRACTION * fraction); };
		options.parallelFor = [](size_t count, const std::function<void(size_t, size_t)> &body) {
			engine::parallel::Jobs::For(count, 1, body, 2);
		};
		rbxl::Result<rbxl::ColumnDom> decoded = rbxl::loadBufferColumns(data, bytes.size(), options);
		if (progress.Stopped()) return stopped();
		if (!decoded) {
			failure = decoded.error().toString();
			return false;
		}

		if (!progress.Finish(DECODED_FRACTION)) return stopped();
		const rbxl::Dom &dom = decoded.value().dom();
		std::vector<rbxl::InstanceId> order;
		if (!OrderTree(dom, order, failure)) {
			return false;
		}
		if (!progress.Step(DECODED_FRACTION)) return stopped();

		RobloxModel candidate;
		BuildTree(decoded.value(), order, candidate, progress);
		if (progress.Stopped()) return stopped();

		for (const rbxl::RawChunk &chunk : dom.unknownChunks()) {
			candidate.Notes.push_back(
				"preserved an unsupported " + std::string(chunk.name, chunk.name + 4) + " chunk" +
				(chunk.className.empty() ? std::string{} : " for class " + chunk.className)
			);
		}

		if (!progress.Finish(1.0f)) return stopped();
		out = std::move(candidate);
		return true;
	}
}
