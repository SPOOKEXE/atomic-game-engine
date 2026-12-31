#include <engine/ecs/Classes.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/content/TileSets.hpp>
#include <engine/scene/environment/SurfaceWetness.hpp>
#include <engine/scene/materials/MaterialLayers.hpp>
#include <engine/scene/materials/MaterialLayout.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>
#include <regex>
#include <unordered_map>
#include <unordered_set>

namespace engine::scene {
	namespace {
		constexpr std::array<std::string_view, 5> BLENDS{"Over", "Multiply", "Add", "Screen", "Height"};
		constexpr std::array<std::pair<std::string_view, uint8_t>, 7> CHANNELS{{
			{"Albedo", LAYER_ALBEDO},
			{"Normal", LAYER_NORMAL},
			{"Roughness", LAYER_ROUGHNESS},
			{"Metalness", LAYER_METALNESS},
			{"Occlusion", LAYER_OCCLUSION},
			{"Emissive", LAYER_EMISSIVE},
			{"Custom", LAYER_CUSTOM},
		}};

		std::string Float(float value) {
			char text[48];
			const auto written =
				std::to_chars(text, text + sizeof(text), value, std::chars_format::scientific);
			return std::string(text, written.ptr);
		}

		// The `#pragma parameter` and `#pragma texture` lines of a source.
		std::vector<std::string> Declarations(std::string_view source) {
			std::vector<std::string> lines;
			for (size_t at = 0; at < source.size();) {
				size_t end = source.find('\n', at);
				if (end == std::string_view::npos) end = source.size();
				std::string_view line = source.substr(at, end - at);
				at = end + 1;
				if (line.find("#pragma") == std::string_view::npos) continue;
				if (line.find("parameter") == std::string_view::npos &&
					line.find("texture") == std::string_view::npos)
					continue;
				lines.emplace_back(line);
			}
			return lines;
		}

		// `layer` over `o`, for a colour-like value.
		std::string Blended(LayerBlend blend, const std::string &from, const std::string &to) {
			switch (blend) {
			case LayerBlend::Multiply:
				return from + " * " + to;
			case LayerBlend::Add:
				return from + " + " + to;
			case LayerBlend::Screen:
				return "1.0 - (1.0 - " + from + ") * (1.0 - " + to + ")";
			case LayerBlend::Height:
			case LayerBlend::Over:
				break;
			}
			return to;
		}
	}

	std::vector<std::string> DeclaredKeywords(std::string_view source) {
		std::vector<std::string> names;
		for (size_t at = 0; at < source.size();) {
			size_t end = source.find('\n', at);
			if (end == std::string_view::npos) end = source.size();
			std::string_view line = source.substr(at, end - at);
			at = end + 1;
			constexpr std::string_view LEAD = "#pragma keyword ";
			if (!line.starts_with(LEAD)) continue;
			line.remove_prefix(LEAD.size());
			while (!line.empty() && (line.back() == ' ' || line.back() == '\r'))
				line.remove_suffix(1);
			const bool word = !line.empty() && std::all_of(line.begin(), line.end(), [](char letter) {
				return std::isalnum(static_cast<unsigned char>(letter)) || letter == '_';
			});
			if (word && names.size() < 8) names.emplace_back(line);
		}
		return names;
	}

	std::string ShaderKeywordSet(std::string_view source, std::string_view keywords, std::string *unknown) {
		const std::vector<std::string> declared = DeclaredKeywords(source);
		std::vector<bool> on(declared.size(), false);
		while (!keywords.empty()) {
			const size_t end = std::min(keywords.find(','), keywords.size());
			std::string word(keywords.substr(0, end));
			std::erase(word, ' ');
			keywords = end < keywords.size() ? keywords.substr(end + 1) : std::string_view{};
			if (word.empty()) continue;
			const auto found = std::find(declared.begin(), declared.end(), word);
			if (found != declared.end())
				on[static_cast<size_t>(found - declared.begin())] = true;
			else if (unknown != nullptr && unknown->empty())
				*unknown = word;
		}
		std::string set;
		for (size_t index = 0; index < declared.size(); ++index)
			if (on[index]) set += (set.empty() ? "" : ",") + declared[index];
		return set;
	}

	LayeredSurface ComposeLayers(
		std::string_view base,
		std::span<const LayerSource> layers,
		std::string_view keywords,
		bool constantOpacity
	) {
		LayeredSurface result;
		// Only what the shader declares, so the permutations are its author's.
		std::string unknown;
		const std::string set = ShaderKeywordSet(base, keywords, &unknown);
		if (!unknown.empty()) {
			result.Error = "the shader declares no keyword '" + unknown + "'";
			return result;
		}
		std::string defines;
		for (size_t at = 0; at < set.size();) {
			const size_t end = std::min(set.find(',', at), set.size());
			defines += "#define " + set.substr(at, end - at) + " 1\n";
			at = end + 1;
		}
		// The base's declarations come first and in order, so its parameters keep
		// the floats they have without layers.
		std::string head;
		std::vector<std::string> declared = Declarations(base);
		for (const LayerSource &layer : layers) {
			for (std::string &line : Declarations(layer.Code))
				if (std::find(declared.begin(), declared.end(), line) == declared.end())
					declared.push_back(std::move(line));
		}
		for (const std::string &line : declared)
			head += line + "\n";
		MaterialLayout layout = ParseMaterialLayout(head);
		if (!layout.Error.empty()) {
			result.Error = "layers: " + layout.Error;
			return result;
		}
		for (size_t index = 0; index < layers.size(); ++index) {
			const std::string name = "engineLayerOpacity" + std::to_string(index);
			const std::string line = "#pragma parameter float " + name + " = 1\n";
			if (!constantOpacity && ParseMaterialLayout(head + line).Error.empty()) {
				head += line;
				result.Opacities.push_back(name);
			} else {
				result.Opacities.emplace_back();
			}
		}
		layout = ParseMaterialLayout(head);

		// The base without its declaration lines, which `head` holds.
		std::string body;
		if (base.empty()) {
			body =
				"void EngineBaseSurface(SurfaceInput i, inout SurfaceOutput o) { DefaultSurface(i, o); }\n";
		} else {
			body = "#define Surface EngineBaseSurface\n";
			for (size_t at = 0; at < base.size();) {
				size_t end = base.find('\n', at);
				if (end == std::string_view::npos) end = base.size();
				const std::string line(base.substr(at, end - at));
				at = end + 1;
				const bool moved = !Declarations(line).empty();
				body += (moved ? std::string{} : line) + "\n";
			}
			body += "#undef Surface\n";
		}

		std::string blend =
			"void Surface(SurfaceInput i, inout SurfaceOutput o) {\n\tEngineBaseSurface(i, o);\n";
		std::vector<std::string> modules;
		for (size_t index = 0; index < layers.size(); ++index) {
			const LayerSource &layer = layers[index];
			auto found = std::find(modules.begin(), modules.end(), layer.Module);
			const size_t module = static_cast<size_t>(found - modules.begin());
			const std::string function = "EngineLayer" + std::to_string(module);
			if (found == modules.end()) {
				modules.push_back(layer.Module);
				body += "#define Layer " + function + "\n#include \"" + layer.Module + "\"\n#undef Layer\n";
			}
			std::string weight =
				result.Opacities[index].empty() ? Float(layer.Opacity) : result.Opacities[index];
			if (!layer.Mask.empty()) {
				const size_t where = std::min(layer.Mask.find('@'), layer.Mask.size());
				const std::string named = layer.Mask.substr(0, where);
				const std::string source = where < layer.Mask.size() ? layer.Mask.substr(where + 1) : "uv";
				std::string at = "i.UV";
				if (source == "mesh") {
					at = "i.MeshUV";
				} else if (source.size() == 10 && source.starts_with("attribute") && source[9] >= '0' &&
						   source[9] <= '3') {
					at = std::string("i.Attributes[") + source[9] + "].xy";
				} else if (source != "uv") {
					result.Error = "layer '" + layer.Module + "': no coordinates called '" + source + "'";
					return result;
				}
				const size_t dot = named.find('.');
				const std::string texture = named.substr(0, dot);
				const std::string channel = dot == std::string::npos ? "r" : named.substr(dot + 1);
				if (layout.FindTexture(texture) < 0 || channel.size() != 1 ||
					std::string_view("rgba").find(channel) == std::string_view::npos) {
					result.Error = "layer '" + layer.Module + "': the mask '" + layer.Mask +
								   "' is not a declared texture and one of r, g, b or a";
					return result;
				}
				// An unbound mask hides its layer rather than covering everything.
				weight += " * (" + texture + "Bound() ? texture(" + texture + ", " + at + ")." + channel +
						  " : 0.0)";
			}
			blend += "\t{\n\t\tSurfaceOutput l = o;\n\t\t" + function + "(i, l);\n\t\tfloat w = clamp(" +
					 weight + ", 0.0, 1.0);\n";
			if (layer.Blend == LayerBlend::Height)
				blend += "\t\tw *= smoothstep(-0.1, 0.1, l.Height - o.Height + (w - 0.5) * 2.0);\n";
			const auto mix = [&](std::string_view field, uint8_t channel, bool colour) {
				if ((layer.Channels & channel) == 0) return;
				const std::string o = "o." + std::string(field), l = "l." + std::string(field);
				blend +=
					"\t\t" + o + " = mix(" + o + ", " + (colour ? Blended(layer.Blend, o, l) : l) + ", w);\n";
			};
			mix("Albedo", LAYER_ALBEDO, true);
			mix("Emissive", LAYER_EMISSIVE, true);
			mix("Roughness", LAYER_ROUGHNESS, false);
			mix("Metalness", LAYER_METALNESS, false);
			mix("Occlusion", LAYER_OCCLUSION, false);
			// Reflectance follows roughness and coverage follows colour, so a
			// wet or dropped layer can set water's F0 and a soaked sheer one its alpha.
			mix("Specular", LAYER_ROUGHNESS, false);
			mix("Scattering", LAYER_ROUGHNESS, false);
			mix("Sparkle", LAYER_ROUGHNESS, false);
			mix("Alpha", LAYER_ALBEDO, false);
			blend += "\t\to.Height = mix(o.Height, l.Height, w);\n";
			if ((layer.Channels & LAYER_NORMAL) != 0)
				blend += "\t\to.Normal = normalize(mix(o.Normal, l.Normal, w));\n";
			if ((layer.Channels & LAYER_CUSTOM) != 0)
				blend += "\t\tfor (int c = 0; c < 4; c++) o.Custom[c] = mix(o.Custom[c], l.Custom[c], w);\n";
			blend += "\t}\n";
		}
		blend += "}\n";
		// With no layers the base is the surface.
		if (layers.empty())
			result.Source = defines + std::string(base);
		else
			result.Source = head + defines + body + blend;
		return result;
	}

	namespace {
		// Where the surfaces generated from one base shader are filed.
		std::string LayeredPrefix(const core::Name &base) {
			return "layers/" + std::string(base.Text()) + "/";
		}

		ecs::PropertyDescriptor LayerBlendProperty() {
			ecs::PropertyDescriptor property;
			property.Name = core::Name("Blend");
			property.Type = ecs::PropertyType::Enum;
			property.EnumName = core::Name("LayerBlend");
			property.Size = sizeof(core::Name);
			property.Kind = ecs::PropertyKind::Computed;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<MaterialLayer>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const auto *layer = store.Get<MaterialLayer>(instance);
				if (layer == nullptr) return false;
				*static_cast<core::Name *>(out) = core::Name(BLENDS[static_cast<size_t>(layer->Blend)]);
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				auto *layer = store.GetMutable<MaterialLayer>(instance);
				const core::Name named = *static_cast<const core::Name *>(value);
				for (size_t index = 0; layer != nullptr && index < BLENDS.size(); ++index) {
					if (named != core::Name(BLENDS[index])) continue;
					layer->Blend = static_cast<LayerBlend>(index);
					return true;
				}
				return false;
			};
			return property;
		}

		// `MaterialLayer.Channels`: names joined by commas, such as
		// `Albedo, Roughness`; empty text is every channel.
		ecs::PropertyDescriptor LayerChannelsProperty() {
			ecs::PropertyDescriptor property;
			property.Name = core::Name("Channels");
			property.Type = ecs::PropertyType::String;
			property.Size = sizeof(std::string);
			property.Kind = ecs::PropertyKind::Computed;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<MaterialLayer>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const auto *layer = store.Get<MaterialLayer>(instance);
				if (layer == nullptr) return false;
				std::string text;
				if (layer->Channels != LAYER_ALL) {
					for (const auto &[name, bit] : CHANNELS) {
						if ((layer->Channels & bit) == 0) continue;
						if (!text.empty()) text += ", ";
						text += name;
					}
				}
				*static_cast<std::string *>(out) = std::move(text);
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				auto *layer = store.GetMutable<MaterialLayer>(instance);
				if (layer == nullptr) return false;
				std::string_view text = *static_cast<const std::string *>(value);
				uint8_t channels = 0;
				while (!text.empty()) {
					const size_t end = std::min(text.find(','), text.size());
					std::string_view word = text.substr(0, end);
					while (!word.empty() && word.front() == ' ')
						word.remove_prefix(1);
					while (!word.empty() && word.back() == ' ')
						word.remove_suffix(1);
					text = end < text.size() ? text.substr(end + 1) : std::string_view{};
					if (word.empty()) continue;
					const auto found = std::find_if(CHANNELS.begin(), CHANNELS.end(), [&](const auto &entry) {
						return entry.first == word;
					});
					if (found == CHANNELS.end()) return false;
					channels = static_cast<uint8_t>(channels | found->second);
				}
				layer->Channels = channels == 0 ? LAYER_ALL : channels;
				return true;
			};
			return property;
		}

		ecs::ClassId RegisterMaterialLayerClass() {
			EnsureClassTree();
			ecs::EnumTable::Register("LayerBlend", BLENDS);
			const ecs::ClassId instance = ecs::Classes::Find(core::Name("Instance"));
			const std::array held{ecs::Components::Of<MaterialLayer>()};
			const ecs::ClassId layer = ecs::Classes::Register("MaterialLayer", instance, held);
			ecs::Classes::Property<&MaterialLayer::Shader>(layer, "Shader");
			ecs::Classes::Property<&MaterialLayer::Mask>(layer, "Mask");
			ecs::Classes::ClampedProperty<&MaterialLayer::Opacity, 0.0f, 1.0f>(layer, "Opacity");
			ecs::Classes::Property<&MaterialLayer::Order>(layer, "Order");
			ecs::Classes::Property<&MaterialLayer::Enabled>(layer, "Enabled");
			ecs::Classes::Computed(layer, LayerBlendProperty());
			ecs::Classes::Computed(layer, LayerChannelsProperty());
			for (const std::string_view property :
				 {"Shader", "Mask", "Opacity", "Order", "Enabled", "Blend", "Channels"})
				(void)ecs::Classes::SetPropertiesTag(layer, property, core::Name("Material"));
			constexpr ecs::PropertyDoc LAYER_PROPERTY_DOCS[] = {
				{"Shader", "The ShaderModule whose Layer function draws this layer over the surface below."},
				{"Mask",
				 "A declared texture channel such as masks.g that limits the layer, with @mesh or "
				 "@attribute0 to @attribute3 choosing its UVs; empty covers all."},
				{"Opacity", "How strongly the layer shows, 0 to 1; changing it compiles nothing."},
				{"Order", "Stacking order on the part; higher layers go over lower ones."},
				{"Enabled", "Whether the layer is part of the stack."},
				{"Blend",
				 "How the layer meets the surface under it: Over, Multiply, Add, Screen, or Height (the "
				 "higher shows)."},
				{"Channels",
				 "What the layer may change, comma separated (Albedo, Normal, Roughness, Metalness, "
				 "Occlusion, Emissive, Custom); empty is all."},
			};
			ecs::Classes::Document(layer, LAYER_PROPERTY_DOCS);
			return layer;
		}

		// A 128-bit key of generated text.
		std::string TextKey(std::string_view text) {
			std::string key;
			for (const uint64_t seed : {14695981039346656037ull, 1099511628211ull * 31}) {
				uint64_t hash = seed;
				for (const char letter : text) {
					hash ^= static_cast<unsigned char>(letter);
					hash *= 1099511628211ull;
					hash ^= hash >> 29;
				}
				char digits[17];
				const auto written = std::to_chars(digits, digits + sizeof(digits), hash, 16);
				key.append(digits, written.ptr);
				key += '.';
			}
			return key;
		}

		uint64_t Fold(uint64_t signature, uint64_t value) {
			signature ^= value + 0x9E3779B97F4A7C15ull + (signature << 6) + (signature >> 2);
			return signature * 0xBF58476D1CE4E5B9ull;
		}
	}

	std::string BakedBase(std::string_view base) {
		// The base's own Surface stays, renamed, for the frames before the bake.
		static const std::regex surface(R"((\bvoid\s+)Surface(\s*\())");
		std::string out = std::regex_replace(std::string(base), surface, "$1EngineUnbakedSurface$2");
		out += "\n#pragma texture engineBaked[5]\n";
		out += "void Surface(SurfaceInput i, inout SurfaceOutput o) {\n";
		out += base.empty() ? "\tif (!engineBakedBound()) { DefaultSurface(i, o); return; }\n"
							: "\tif (!engineBakedBound()) { EngineUnbakedSurface(i, o); return; }\n";
		out += "\tvec2 uv = i.MeshUV;\n";
		for (int layer = 0; layer < 5; ++layer)
			out += "\tvec4 baked" + std::to_string(layer) + " = texture(engineBaked, vec3(uv, " +
				   std::to_string(layer) + ".0));\n";
		out += "\to.Albedo = baked0.rgb;\n\to.Roughness = baked0.a;\n"
			   "\to.Normal = ApplyNormalMap(i.Normal, uv, baked1.xyz);\n\to.Metalness = baked1.a;\n"
			   "\to.Emissive = baked2.rgb;\n\to.Occlusion = baked2.a;\n"
			   "\to.Custom[0] = baked3;\n\to.Custom[1] = baked4;\n}\n";
		return out;
	}

	void LayerBakesOf(const ecs::Store &store, std::vector<LayerBake> &out) {
		out.clear();
		const LayeredShaders *held = store.Resource<LayeredShaders>();
		if (held == nullptr) return;
		for (const auto &[id, part] : held->Parts)
			if (part.BakeShader.IsValid())
				out.push_back(
					{ecs::Entity{id}, part.BakeShader, part.BakeOutput, part.BakeRevision, part.BakeValueMask}
				);
	}

	ecs::ClassId MaterialLayerClass() {
		static const ecs::ClassId layer = RegisterMaterialLayerClass();
		return layer;
	}

	bool HasMaterialLayers(const ecs::Store &store, ecs::Entity part) {
		bool found = false;
		store.EachChild(part, [&](ecs::Entity child) {
			const auto *layer = store.Get<MaterialLayer>(child);
			const auto *wetness = store.Get<SurfaceWetness>(child);
			found = found || (layer != nullptr && layer->Enabled && layer->Shader.IsValid()) ||
					(wetness != nullptr && wetness->Enabled);
		});
		return found;
	}

	KeywordSurface
	SurfaceWithKeywords(const core::Name &base, std::string_view source, std::string_view set) {
		if (set.empty()) return {base, std::string(source)};
		return {
			core::Name(LayeredPrefix(base) + TextKey(std::string(set))), ComposeLayers(source, {}, set).Source
		};
	}

	void ResolveMaterialLayers(ecs::Store &store) {
		struct Row {
			ecs::Entity Entity;
			MaterialLayer Layer;
		};
		std::unordered_map<uint64_t, std::vector<Row>> parts;
		store.Each<const MaterialLayer>([&](ecs::Entity entity, const MaterialLayer &layer) {
			if (!layer.Enabled || !layer.Shader.IsValid()) return;
			const ecs::Entity part = store.ParentOf(entity);
			if (part == ecs::NULL_ENTITY || store.Get<SurfaceAppearance>(part) == nullptr) return;
			parts[part.Id].push_back({entity, layer});
		});
		// A fluid that nothing on its part reads would never be seen.
		std::unordered_map<uint64_t, ecs::Entity> wetted;
		store.Each<const SurfaceWetness>([&](ecs::Entity entity, const SurfaceWetness &wetness) {
			const ecs::Entity part = store.ParentOf(entity);
			if (!wetness.Enabled || part == ecs::NULL_ENTITY || !store.Has<SurfaceAppearance>(part)) return;
			wetted.emplace(part.Id, entity);
			(void)parts[part.Id];
		});
		// A material with keywords is a stack of none, on every part wearing it.
		std::unordered_set<uint64_t> keyworded;
		store.Each<const MaterialRef>([&](ecs::Entity entity, const MaterialRef &material) {
			if (!material.Keywords.IsValid() || material.Keywords.Text().empty() ||
				!MaterialShaderOf(store, entity).IsValid())
				return;
			keyworded.insert(entity.Id);
			const ecs::Entity part = store.ParentOf(entity);
			if (part != ecs::NULL_ENTITY && store.Get<SurfaceAppearance>(part) != nullptr &&
				MaterialOf(store, part) == entity)
				(void)parts[part.Id];
		});
		if (!keyworded.empty())
			store.Each<const MaterialBinding, const SurfaceAppearance>(
				[&](ecs::Entity part, const MaterialBinding &binding, const SurfaceAppearance &) {
					if (keyworded.contains(binding.Material.Id)) (void)parts[part.Id];
				}
			);
		if (!keyworded.empty())
			EachFurredByModel(store, [&](ecs::Entity part, ecs::Entity fur) {
				if (keyworded.contains(fur.Id)) (void)parts[part.Id];
			});
		LayeredShaders *held = store.ResourceMutable<LayeredShaders>();
		if (held == nullptr) {
			if (parts.empty()) return;
			store.SetResource(LayeredShaders{});
			held = store.ResourceMutable<LayeredShaders>();
		}
		const auto release = [&](const core::Name &shader) {
			const auto found = held->Surfaces.find(shader.Id());
			if (found != held->Surfaces.end() && --found->second.Uses == 0) held->Surfaces.erase(found);
		};
		// Written once at the end of each part's turn, and only when it differs.
		const auto settle = [&](ecs::Entity part, const SurfaceAppearance &next) {
			if (*store.Get<SurfaceAppearance>(part) != next)
				*store.GetMutableImmediate<SurfaceAppearance>(part) = next;
		};
		// A part whose last layer went draws its base again.
		for (auto entry = held->Parts.begin(); entry != held->Parts.end();) {
			if (parts.contains(entry->first)) {
				++entry;
				continue;
			}
			const ecs::Entity part{entry->first};
			if (store.Has<SurfaceAppearance>(part)) settle(part, ResolvedAppearance(store, part));
			release(entry->second.Shader);
			if (entry->second.BakeShader.IsValid()) release(entry->second.BakeShader);
			entry = held->Parts.erase(entry);
		}
		// Parts share bases and modules, so each text is looked up once a pass.
		std::unordered_map<uint32_t, ShaderText> bases, modulesByName;
		const auto baseTextOf = [&](const core::Name &name) -> const ShaderText & {
			const auto [text, added] = bases.try_emplace(name.Id());
			if (added && name.IsValid()) text->second = ShaderTextOf(store, name);
			return text->second;
		};
		const auto moduleTextOf = [&](const core::Name &name) -> const ShaderText & {
			const auto [text, added] = modulesByName.try_emplace(name.Id());
			if (added) text->second = ShaderModuleTextOf(store, name);
			return text->second;
		};
		// Whether a surface or a layer looks at the fluid by itself.
		const auto readsWetness = [](const std::string &code) {
			return code.find("engine/wet") != std::string::npos ||
				   code.find("engine/raindrops") != std::string::npos;
		};
		// Files one generated surface under the name of its stack, which a later edit
		// of the same stack keeps.
		const auto file = [&](const std::string &prefix,
							  const std::string &stack,
							  std::string source,
							  ecs::Entity reporter) {
			const core::Name name(prefix + TextKey(stack));
			LayeredShaders::Entry &entry = held->Surfaces[name.Id()];
			++entry.Uses;
			entry.Reporter = reporter;
			if (entry.Revision == 0 || entry.Source != source) {
				entry.Source = std::move(source);
				entry.Revision = ++held->Edits;
			}
			return name;
		};
		// The surfaces composed this pass for parts with no layers, which differ
		// only by base and keywords.
		std::unordered_map<uint64_t, core::Name> plain;
		for (auto &[id, rows] : parts) {
			const ecs::Entity part{id};
			if (const auto wet = wetted.find(id); wet != wetted.end()) {
				static const core::Name WET("Wet");
				if (!readsWetness(baseTextOf(MaterialShaderOf(store, MaterialOf(store, part))).Code) &&
					std::ranges::none_of(rows, [&](const Row &row) {
						return readsWetness(moduleTextOf(row.Layer.Shader).Code);
					}))
					rows.push_back(
						{wet->second, {.Shader = WET, .Order = std::numeric_limits<int32_t>::max()}}
					);
			}
			// The look under the layers; their shader and opacities go on top.
			SurfaceAppearance next = ResolvedAppearance(store, part);
			next.Dressed = true;
			// Ties go by entity, which is creation order, never by walk order.
			std::sort(rows.begin(), rows.end(), [](const Row &left, const Row &right) {
				return left.Layer.Order != right.Layer.Order ? left.Layer.Order < right.Layer.Order
															 : left.Entity.Id < right.Entity.Id;
			});
			// Past the live limit, everything under the top seven is baked.
			std::vector<Row> baked;
			if (rows.size() > MAX_MATERIAL_LAYERS) {
				const auto cut =
					rows.begin() + static_cast<std::ptrdiff_t>(rows.size() - (MAX_MATERIAL_LAYERS - 1));
				baked.assign(rows.begin(), cut);
				rows.erase(rows.begin(), cut);
			}
			const ecs::Entity worn = MaterialOf(store, part);
			const core::Name base = MaterialShaderOf(store, worn);
			const core::Name keywords =
				base.IsValid() ? store.Get<MaterialRef>(worn)->Keywords : core::Name{};
			const ShaderText &baseText = baseTextOf(base);
			uint64_t signature = Fold(0, (uint64_t(base.Id()) << 32) | baseText.Revision);
			signature = Fold(signature, baseText.Source.Id);
			signature = Fold(signature, keywords.Id());
			std::vector<ShaderText> bakedModules;
			for (const Row &row : baked) {
				bakedModules.push_back(moduleTextOf(row.Layer.Shader));
				signature =
					Fold(signature, (uint64_t(row.Layer.Shader.Id()) << 32) | bakedModules.back().Revision);
				signature = Fold(signature, bakedModules.back().Source.Id);
				signature = Fold(
					signature,
					(uint64_t(row.Layer.Mask.Id()) << 32) | uint64_t(row.Layer.Blend) << 8 |
						row.Layer.Channels
				);
				// A baked opacity is written in, so it is part of the text.
				signature = Fold(signature, static_cast<uint64_t>(row.Layer.Opacity * 65535.0f));
			}
			const bool baking = !baked.empty();
			std::vector<ShaderText> modules;
			for (const Row &row : rows) {
				modules.push_back(moduleTextOf(row.Layer.Shader));
				signature =
					Fold(signature, (uint64_t(row.Layer.Shader.Id()) << 32) | modules.back().Revision);
				signature = Fold(signature, modules.back().Source.Id);
				signature = Fold(
					signature,
					(uint64_t(row.Layer.Mask.Id()) << 32) | uint64_t(row.Layer.Blend) << 8 |
						row.Layer.Channels
				);
			}
			auto &state = held->Parts[id];
			// An opacity with no float left for it is part of the text.
			for (size_t index = 0; index < rows.size() && index < state.Opacities.size(); ++index)
				if (state.Opacities[index].empty())
					signature = Fold(signature, static_cast<uint64_t>(rows[index].Layer.Opacity * 65535.0f));
			const bool known = state.Signature == signature && state.Shader.IsValid();
			const bool layerless = rows.empty();
			const auto composedAlready = layerless ? plain.find(signature) : plain.end();
			if (!known && composedAlready != plain.end()) {
				++held->Surfaces[composedAlready->second.Id()].Uses;
				if (state.Shader.IsValid()) release(state.Shader);
				if (state.BakeShader.IsValid()) release(state.BakeShader);
				state = {};
				state.Signature = signature;
				state.Shader = composedAlready->second;
			} else if (!known) {
				std::vector<LayerSource> sources;
				for (size_t index = 0; index < rows.size(); ++index) {
					const MaterialLayer &layer = rows[index].Layer;
					sources.push_back(
						{std::string(layer.Shader.Text()),
						 modules[index].Code,
						 std::string(layer.Mask.Text()),
						 layer.Opacity,
						 layer.Blend,
						 layer.Channels}
					);
				}
				const std::string_view switches =
					keywords.IsValid() ? std::string_view(keywords.Text()) : std::string_view{};
				std::string unknown;
				std::string stack = ShaderKeywordSet(baseText.Code, switches, &unknown);
				if (!unknown.empty()) stack = switches;
				// One layer as part of a stack's identity. A written-in opacity is text.
				const auto describe = [&stack](const LayerSource &layer, bool constantOpacity) {
					stack += "\n" + layer.Module + "\n" + layer.Mask + "\n" +
							 std::to_string(int(layer.Blend)) + " " + std::to_string(int(layer.Channels));
					if (constantOpacity) stack += " " + Float(layer.Opacity);
				};
				// The prefix bakes over the base; the live stack reads the bake.
				core::Name bakeShader;
				if (baking) {
					std::vector<LayerSource> prefix;
					for (size_t index = 0; index < baked.size(); ++index) {
						const MaterialLayer &layer = baked[index].Layer;
						prefix.push_back(
							{std::string(layer.Shader.Text()),
							 bakedModules[index].Code,
							 std::string(layer.Mask.Text()),
							 layer.Opacity,
							 layer.Blend,
							 layer.Channels}
						);
					}
					LayeredSurface bake = ComposeLayers(baseText.Code, prefix, switches, true);
					if (!bake.Error.empty())
						bake.Source = "#error " + bake.Error +
									  "\nvoid Surface(SurfaceInput i, inout SurfaceOutput o) {}\n";
					for (const LayerSource &layer : prefix)
						describe(layer, true);
					bakeShader = file(
						"bake/",
						std::string(base.Text()) + "\n" + stack,
						std::move(bake.Source),
						baked.front().Entity
					);
					stack += "\nlive";
				}
				const std::string bakedBase = baking ? BakedBase(baseText.Code) : std::string();
				LayeredSurface composed = ComposeLayers(
					baking ? std::string_view(bakedBase) : std::string_view(baseText.Code), sources, switches
				);
				if (!composed.Error.empty()) {
					// The compiler reports it in the author's terms, on the script.
					composed.Source = "#error " + composed.Error +
									  "\nvoid Surface(SurfaceInput i, inout SurfaceOutput o) {}\n";
					composed.Opacities.clear();
				}
				for (size_t index = 0; index < sources.size(); ++index)
					describe(
						sources[index], index < composed.Opacities.size() && composed.Opacities[index].empty()
					);
				const core::Name shader = file(
					LayeredPrefix(base),
					stack,
					std::move(composed.Source),
					baseText.Found || rows.empty() ? baseText.Source : rows.front().Entity
				);
				if (state.Shader.IsValid()) release(state.Shader);
				if (state.BakeShader.IsValid()) release(state.BakeShader);
				state = {
					.Signature = signature, .Shader = shader, .Opacities = std::move(composed.Opacities)
				};
				state.BakeShader = bakeShader;
				state.BakeOutput = baking ? core::Name("bake/" + std::to_string(id)) : core::Name{};
			}
			state.Base = base;
			state.Keywords = keywords;
			state.Stacked = !layerless || baking;
			if (layerless) plain.emplace(signature, state.Shader);
			next.Shader = state.Shader;
			if (state.BakeShader.IsValid()) {
				// After the base's own textures, which keep their slots.
				const size_t slot = ParseMaterialLayout(baseText.Code).Textures.size();
				const std::string output(state.BakeOutput.Text());
				const std::array<core::Name, 5> layers{
					core::Name(output + "/0"),
					core::Name(output + "/1"),
					core::Name(output + "/2"),
					core::Name(output + "/3"),
					core::Name(output + "/4"),
				};
				next.BakedTexture = core::Name(ComposeLayerSet(layers));
				next.BakedSlot = static_cast<uint8_t>(slot);
				// Baked again when the stack or the values it read change.
				uint64_t revision =
					Fold(signature, next.MaterialParameterMask | uint64_t(next.SharedParameterMask) << 16);
				for (size_t index = 0; index < std::size(next.MaterialParameters); ++index) {
					const bool own = (next.MaterialParameterMask >> index & 1u) != 0;
					float value = own ? next.MaterialParameters[index] : next.SharedParameters[index];
					uint32_t bits = 0;
					std::memcpy(&bits, &value, sizeof(bits));
					revision = Fold(revision, bits);
				}
				revision =
					Fold(revision, (uint64_t(next.MaterialTexture0.Id()) << 32) | next.MaterialTexture1.Id());
				revision =
					Fold(revision, (uint64_t(next.SharedTexture0.Id()) << 32) | next.SharedTexture1.Id());
				state.BakeRevision = revision;
				uint16_t mask = 0;
				for (const MaterialParameter &parameter : ParseMaterialLayout(baseText.Code).Parameters)
					for (uint32_t component = 0; component < parameter.Components; ++component)
						mask = static_cast<uint16_t>(mask | 1u << (parameter.Offset + component));
				state.BakeValueMask = mask;
			}
			const auto found = held->Surfaces.find(state.Shader.Id());
			if (layerless || found == held->Surfaces.end()) {
				settle(part, next);
				continue;
			}
			const MaterialLayout layout = ParseMaterialLayout(found->second.Source);
			for (size_t index = 0; index < rows.size() && index < state.Opacities.size(); ++index) {
				const MaterialParameter *parameter = layout.Find(state.Opacities[index]);
				if (parameter == nullptr) continue;
				next.SharedParameters[parameter->Offset] = rows[index].Layer.Opacity;
				next.SharedParameterMask =
					static_cast<uint16_t>(next.SharedParameterMask | 1u << parameter->Offset);
			}
			settle(part, next);
		}
	}
}
