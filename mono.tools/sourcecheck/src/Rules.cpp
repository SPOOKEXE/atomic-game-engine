#include <algorithm>
#include <cctype>
#include <cstddef>
#include <map>
#include <set>
#include <sourcecheck/Rules.hpp>
#include <sourcecheck/Source.hpp>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace sourcecheck {

	namespace {

		bool IsIdentifierChar(char c) {
			return (std::isalnum(static_cast<unsigned char>(c)) != 0) || c == '_';
		}

		std::string LastSegment(std::string_view qualified) {
			const size_t at = qualified.rfind("::");
			return std::string(at == std::string_view::npos ? qualified : qualified.substr(at + 2));
		}

		// One identifier inside a type, with whatever qualified it.
		struct Token {
			std::string Qualifier;
			std::string Name;
		};

		std::vector<Token> TypeTokens(std::string_view type) {
			std::vector<Token> tokens;
			size_t index = 0;
			while (index < type.size()) {
				if (!IsIdentifierChar(type[index])) {
					index++;
					continue;
				}
				const size_t start = index;
				while (index < type.size() && IsIdentifierChar(type[index])) {
					index++;
				}
				std::string name(type.substr(start, index - start));

				// Walk back over `A::B::` to see what qualified it.
				std::string qualifier;
				size_t back = start;
				while (back >= 2 && type[back - 1] == ':' && type[back - 2] == ':') {
					size_t word = back - 2;
					while (word > 0 && IsIdentifierChar(type[word - 1])) {
						word--;
					}
					if (word == back - 2) {
						break;
					}
					qualifier = std::string(type.substr(word, back - 2 - word)) +
								(qualifier.empty() ? "" : "::" + qualifier);
					back = word;
				}
				tokens.push_back({qualifier, name});
			}
			return tokens;
		}

		// A type declared somewhere, and how a reference to it is recognised.
		struct Declared {
			std::string Name;
			std::string Namespace;
			std::string Module;
			std::string Path;
			size_t Line = 0;
			// The registered component this one belongs to, for a companion enum.
			std::string Component;
		};

		// Whether `token` names `declared` from a file in `module`.
		//
		// A qualified reference matches on the last namespace segment, so
		// `scene::Camera` and `engine::scene::Camera` both find the same type. An
		// unqualified one matches only inside the declaring module, which is what
		// keeps the four unrelated structs named `Entry` in this repository apart.
		bool Names(const Token &token, const Declared &declared, std::string_view module) {
			if (token.Name != declared.Name) {
				return false;
			}
			if (!token.Qualifier.empty()) {
				return LastSegment(token.Qualifier) == LastSegment(declared.Namespace);
			}
			return module == declared.Module;
		}

		// Everything the rules index out of a tree once.
		struct Index {
			// Registered component and resource types.
			std::vector<Declared> Components;

			// Enumerations declared beside a component and used as one of its
			// fields.
			std::vector<Declared> Companions;

			// Every record in the tree, for the world-boundary walk.
			std::vector<Declared> AllRecords;

			// Parallel to `AllRecords`, so a walk can reach the members.
			std::vector<const Record *> Bodies;

			// Name to position in each of the three, so a member's type is looked up
			// rather than compared against every declaration in the tree. There are
			// twenty thousand records in this repository and every member of every one
			// of them asks the question.
			std::map<std::string, std::vector<size_t>> ComponentsByName;
			std::map<std::string, std::vector<size_t>> CompanionsByName;
			std::map<std::string, std::vector<size_t>> RecordsByName;
		};

		std::vector<std::string> RegisteredNames(std::string_view stripped) {
			std::vector<std::string> names;
			static constexpr std::string_view MARKER = "Components::Register<";
			size_t at = stripped.find(MARKER);
			while (at != std::string_view::npos) {
				size_t cursor = at + MARKER.size();
				while (cursor < stripped.size() &&
					   (std::isspace(static_cast<unsigned char>(stripped[cursor])) != 0)) {
					cursor++;
				}
				const size_t start = cursor;
				while (cursor < stripped.size() &&
					   (IsIdentifierChar(stripped[cursor]) || stripped[cursor] == ':')) {
					cursor++;
				}
				if (cursor > start) {
					names.push_back(LastSegment(stripped.substr(start, cursor - start)));
				}
				at = stripped.find(MARKER, at + MARKER.size());
			}
			return names;
		}

		Index Build(const Tree &tree) {
			Index index;

			for (const File &file : tree.Files) {
				if (file.Test) {
					continue;
				}
				for (const Record &record : file.Records) {
					index.AllRecords.push_back(
						{record.Name, record.Namespace, file.Module, file.Path, record.Line, ""}
					);
					index.Bodies.push_back(&record);
				}
			}

			// A registration names a type; the declaration for it is the record of
			// that name in the same module. A test's registrations are ignored,
			// because a suite invents component types on purpose.
			std::set<std::string> registered;
			std::map<std::string, std::set<std::string>> modules;
			for (const File &file : tree.Files) {
				if (file.Test) {
					continue;
				}
				for (const std::string &name : RegisteredNames(file.Stripped)) {
					registered.insert(name);
					modules[name].insert(file.Module);
				}
			}

			for (size_t at = 0; at < index.AllRecords.size(); at++) {
				const Declared &declared = index.AllRecords[at];
				if (!registered.contains(declared.Name)) {
					continue;
				}
				const auto found = modules.find(declared.Name);
				if (found == modules.end() || !found->second.contains(declared.Module)) {
					continue;
				}
				index.Components.push_back(declared);

				// An enumeration declared in the same file and used as one of this
				// component's fields is the component's own vocabulary. A copy of
				// it outside the module is a copy of the fact it encodes.
				const File *owner = nullptr;
				for (const File &file : tree.Files) {
					if (file.Path == declared.Path) {
						owner = &file;
						break;
					}
				}
				if (owner == nullptr) {
					continue;
				}
				for (const Member &member : index.Bodies[at]->Members) {
					for (const Token &token : TypeTokens(member.Type)) {
						for (const Enumeration &enumeration : owner->Enums) {
							if (enumeration.Name != token.Name) {
								continue;
							}
							index.Companions.push_back(
								{enumeration.Name,
								 enumeration.Namespace,
								 owner->Module,
								 owner->Path,
								 enumeration.Line,
								 declared.Name}
							);
						}
					}
				}
			}

			for (size_t at = 0; at < index.Components.size(); at++) {
				index.ComponentsByName[index.Components[at].Name].push_back(at);
			}
			for (size_t at = 0; at < index.Companions.size(); at++) {
				index.CompanionsByName[index.Companions[at].Name].push_back(at);
			}
			for (size_t at = 0; at < index.AllRecords.size(); at++) {
				index.RecordsByName[index.AllRecords[at].Name].push_back(at);
			}

			return index;
		}

		// The positions a name maps to, or nothing.
		const std::vector<size_t> &
		Positions(const std::map<std::string, std::vector<size_t>> &table, const std::string &name) {
			static const std::vector<size_t> NONE;
			const auto found = table.find(name);
			return (found == table.end()) ? NONE : found->second;
		}

		// The waiver covering a line, if there is one.
		const Waiver *WaiverFor(const File &file, std::string_view rule, size_t line) {
			for (const Waiver &waiver : file.Waivers) {
				if (waiver.Rule != rule) {
					continue;
				}
				if (waiver.Covers == line || waiver.Line == line) {
					return &waiver;
				}
			}
			return nullptr;
		}

		// The waiver covering a whole file, for a rule whose subject is the file.
		const Waiver *FileWaiverFor(const File &file, std::string_view rule) {
			for (const Waiver &waiver : file.Waivers) {
				if (waiver.Rule == rule) {
					return &waiver;
				}
			}
			return nullptr;
		}

		void Apply(Finding &finding, const Waiver *waiver) {
			if (waiver == nullptr) {
				return;
			}
			if (waiver->Reason.empty()) {
				finding.Message +=
					" The waiver on this line has no reason after the colon, so it is not honoured.";
				return;
			}
			finding.Reason = waiver->Reason;
			finding.Status = waiver->Reason.starts_with("known violation") ? State::Known : State::Waived;
		}
	}

	namespace {

		std::vector<Finding> EcsCopy(const Tree &tree, const Index &index);
		std::vector<Finding> WorldPointer(const Tree &tree, const Index &index);
	}

	// Each of these builds the index for itself; `Check` builds it once and runs
	// the four over it.
	std::vector<Finding> CheckEcsCopy(const Tree &tree) {
		return EcsCopy(tree, Build(tree));
	}

	std::vector<Finding> CheckWorldPointer(const Tree &tree) {
		return WorldPointer(tree, Build(tree));
	}

	namespace {

		std::vector<Finding> EcsCopy(const Tree &tree, const Index &index) {
			std::vector<Finding> findings;

			for (const File &file : tree.Files) {
				if (file.Test) {
					continue;
				}
				for (const Record &record : file.Records) {
					// An aggregate with no behaviour is an argument list. A camera
					// travelling to a draw call is a value, not a second authority.
					if (!record.HasBehaviour) {
						continue;
					}

					bool isComponent = false;
					for (const Declared &component : index.Components) {
						if (component.Name == record.Name && component.Path == file.Path) {
							isComponent = true;
						}
					}
					if (isComponent) {
						continue;
					}

					for (const Member &member : record.Members) {
						std::string message;
						for (const Token &token : TypeTokens(member.Type)) {
							for (const size_t at : Positions(index.ComponentsByName, token.Name)) {
								const Declared &component = index.Components[at];
								if (!Names(token, component, file.Module)) {
									continue;
								}
								message = record.Name + "::" + member.Name + " is a `" + member.Type +
										  "`. `" + component.Name +
										  "` is a registered component and the store owns it, so this is a "
										  "second copy of the same fact.";
								break;
							}
							if (!message.empty()) {
								break;
							}
							for (const size_t at : Positions(index.CompanionsByName, token.Name)) {
								const Declared &companion = index.Companions[at];
								if (companion.Module == file.Module ||
									!Names(token, companion, file.Module)) {
									continue;
								}
								message = record.Name + "::" + member.Name + " is a `" + member.Type +
										  "`, and `" + companion.Name +
										  "` is what the registered component `" + companion.Component +
										  "` declares its own field with. The store owns that state; read it "
										  "from there.";
								break;
							}
							if (!message.empty()) {
								break;
							}
						}
						if (message.empty()) {
							continue;
						}

						Finding finding;
						finding.Rule = "ecs-copy";
						finding.Path = file.Path;
						finding.Line = member.Line;
						finding.Message = message;
						Apply(finding, WaiverFor(file, "ecs-copy", member.Line));
						findings.push_back(finding);
					}
				}
			}

			return findings;
		}

		std::vector<Finding> WorldPointer(const Tree &tree, const Index &index) {
			std::vector<Finding> findings;

			static constexpr std::string_view INDIRECTIONS[] = {
				"unique_ptr",
				"shared_ptr",
				"weak_ptr",
				"span",
				"string_view",
				"function",
				"reference_wrapper",
				"any",
			};

			std::map<std::string, const File *> byPath;
			for (const File &file : tree.Files) {
				byPath[file.Path] = &file;
			}

			// Walks one crossing type's fields, and its fields' fields, naming the
			// path it took so a finding says where in the message the pointer is.
			//
			// A field's own file and line are reported rather than the crossing type's,
			// because the type that has to change is the one the pointer is in.
			const auto walk = [&](const File &file, const Record &seed) {
				struct Step {
					const Record *Body = nullptr;
					std::string Path;
					const File *Where = nullptr;
				};
				std::vector<Step> queue{{&seed, seed.Name, &file}};
				std::vector<std::string> visited{seed.Namespace + "::" + seed.Name};
				std::vector<Finding> found;

				for (size_t at = 0; at < queue.size() && at < 512; at++) {
					const Record *record = queue[at].Body;
					const std::string path = queue[at].Path;
					const File &where = *queue[at].Where;

					for (const Member &member : record->Members) {
						std::string reason;
						if (member.Type.find('*') != std::string::npos) {
							reason = "a pointer";
						} else if (member.Type.find('&') != std::string::npos) {
							reason = "a reference";
						} else {
							for (const std::string_view indirection : INDIRECTIONS) {
								if (member.Type.find(indirection) != std::string::npos) {
									reason = "a `std::" + std::string(indirection) +
											 "`, which is a pointer with a nicer name";
									break;
								}
							}
						}

						if (!reason.empty()) {
							Finding finding;
							finding.Rule = "world-pointer";
							finding.Path = where.Path;
							finding.Line = member.Line;
							finding.Message = path + "::" + member.Name + " is " + reason + ". `" +
											  seed.Name +
											  "` is marked as crossing a world boundary, and a crossing "
											  "carries a copy - one shared pointer added because it is only "
											  "threads today ends the process option permanently.";
							Apply(finding, WaiverFor(where, "world-pointer", finding.Line));
							found.push_back(finding);
							continue;
						}

						// Not an indirection, so follow it into whatever it is.
						for (const Token &token : TypeTokens(member.Type)) {
							for (const size_t which : Positions(index.RecordsByName, token.Name)) {
								const Declared &declared = index.AllRecords[which];
								if (!Names(token, declared, where.Module)) {
									continue;
								}
								const std::string key = declared.Namespace + "::" + declared.Name;
								if (std::find(visited.begin(), visited.end(), key) != visited.end()) {
									continue;
								}
								visited.push_back(key);
								const auto owner = byPath.find(declared.Path);
								queue.push_back(
									{index.Bodies[which],
									 path + "::" + member.Name,
									 (owner == byPath.end()) ? &where : owner->second}
								);
							}
						}
					}
				}
				return found;
			};

			for (const File &file : tree.Files) {
				if (file.Test) {
					continue;
				}
				for (const Record &record : file.Records) {
					if (std::find(file.Crossings.begin(), file.Crossings.end(), record.Line) ==
						file.Crossings.end()) {
						continue;
					}
					for (const Finding &finding : walk(file, record)) {
						findings.push_back(finding);
					}
				}
			}

			return findings;
		}
	}

	namespace {

		// The argument list of a call whose `(` is at `open`.
		std::string_view Arguments(std::string_view text, size_t open) {
			int depth = 0;
			for (size_t index = open; index < text.size(); index++) {
				if (text[index] == '(') {
					depth++;
				} else if (text[index] == ')') {
					depth--;
					if (depth == 0) {
						return text.substr(open + 1, index - open - 1);
					}
				}
			}
			return {};
		}

		bool SerialiserName(std::string_view name) {
			static constexpr std::string_view PREFIXES[] = {
				"Write",
				"Encode",
				"Serialise",
				"Serialize",
				"Emit",
				"Put",
			};
			for (const std::string_view prefix : PREFIXES) {
				if (name.starts_with(prefix)) {
					return true;
				}
			}
			return false;
		}

		bool MentionsIdCall(std::string_view arguments) {
			size_t at = arguments.find("Id");
			while (at != std::string_view::npos) {
				const bool member =
					at >= 1 && (arguments[at - 1] == '.' ||
								(at >= 2 && arguments[at - 2] == '-' && arguments[at - 1] == '>'));
				size_t after = at + 2;
				while (after < arguments.size() &&
					   (std::isspace(static_cast<unsigned char>(arguments[after])) != 0)) {
					after++;
				}
				const bool call =
					after + 1 < arguments.size() && arguments[after] == '(' && arguments[after + 1] == ')';
				if (member && call) {
					return true;
				}
				at = arguments.find("Id", at + 2);
			}
			return false;
		}

		size_t LineAt(std::string_view text, size_t offset) {
			return static_cast<size_t>(
					   std::count(text.begin(), text.begin() + static_cast<long>(offset), '\n')
				   ) +
				   1;
		}
	}

	std::vector<Finding> CheckNameId(const Tree &tree) {
		std::vector<Finding> findings;

		for (const File &file : tree.Files) {
			if (file.Test) {
				continue;
			}
			const std::string_view text = file.Stripped;

			for (size_t index = 0; index < text.size(); index++) {
				if (text[index] != '(' || index == 0 || !IsIdentifierChar(text[index - 1])) {
					continue;
				}
				size_t start = index;
				while (start > 0 && IsIdentifierChar(text[start - 1])) {
					start--;
				}
				const std::string_view name = text.substr(start, index - start);
				const std::string_view arguments = Arguments(text, index);

				std::string message;
				if (SerialiserName(name) && name != "WriteName" && MentionsIdCall(arguments)) {
					message = std::string(name) +
							  " is handed an `Id()`. Ids are assigned in first-seen order and mean nothing "
							  "in another process or another run: serialise `Text()`, or call `WriteName`.";
				} else if (SerialiserName(name) && arguments.find("sizeof") != std::string_view::npos &&
						   arguments.find("Name") != std::string_view::npos) {
					message =
						std::string(name) +
						" writes a `Name`'s object representation. That is its process-local id with "
						"extra steps - the failure `engine::render::DrawList` had at v0.7. Write `Text()`.";
				} else if (name == "FromId" && arguments.find("Read") != std::string_view::npos) {
					message = "Name::FromId is fed straight from a reader. An id read back from a stream "
							  "names whatever happened to be interned first in this process: read the text "
							  "and intern it.";
				}
				if (message.empty()) {
					continue;
				}

				Finding finding;
				finding.Rule = "name-id";
				finding.Path = file.Path;
				finding.Line = LineAt(text, start);
				finding.Message = message;
				Apply(finding, WaiverFor(file, "name-id", finding.Line));
				findings.push_back(finding);
			}
		}

		return findings;
	}

	std::vector<Finding> CheckPublicHeader(const Tree &tree) {
		std::vector<Finding> findings;

		// Include target -> its published source file.
		std::map<std::string, const File *> published;
		for (const File &file : tree.Files) {
			if (!file.IncludePath.empty()) {
				published[file.IncludePath] = &file;
			}
		}

		std::set<std::string> demanded;
		std::vector<const File *> pending;
		const auto demand = [&](const std::string &target, const File &header) {
			if (demanded.insert(target).second) pending.push_back(&header);
		};
		for (const File &file : tree.Files) {
			for (const std::string &target : file.Includes) {
				const auto found = published.find(target);
				if (found == published.end()) {
					continue;
				}
				const File &header = *found->second;
				if (&file == &header) {
					continue;
				}
				// A program consumes its own surface from its `main.cpp`, so an
				// `app/` include counts the way another module's does.
				const bool sameModule = file.ModuleDir == header.ModuleDir;
				const bool fromApp = file.Path.starts_with(header.ModuleDir + "/app/");
				if (!sameModule || fromApp) {
					demand(target, header);
				}
			}
		}

		// A consumed public API also exposes its published dependencies. Each header
		// enters the worklist once, so unrooted cycles stay private and rooted cycles terminate.
		for (size_t index = 0; index < pending.size(); ++index) {
			for (const std::string &target : pending[index]->Includes) {
				const auto found = published.find(target);
				if (found != published.end()) demand(target, *found->second);
			}
		}

		for (const auto &[target, header] : published) {
			if (demanded.contains(target)) {
				continue;
			}
			Finding finding;
			finding.Rule = "public-header";
			finding.Path = header->Path;
			finding.Line = 1;
			finding.Message =
				"nothing outside " + header->ModuleDir + " includes <" + target +
				"> directly or through a consumed public header. Either it belongs beside the sources "
				"that use it, or it is forward API and should say so.";
			Apply(finding, FileWaiverFor(*header, "public-header"));
			findings.push_back(finding);
		}

		return findings;
	}

	std::vector<Finding> CheckUnityName(const Tree &tree) {
		std::vector<Finding> findings;
		const std::set<std::string> targets(tree.UnityTargets.begin(), tree.UnityTargets.end());
		const std::set<std::string> excluded(tree.NoUnity.begin(), tree.NoUnity.end());
		std::set<std::tuple<std::string, size_t, std::string>> reported;

		// The platforms whose batches differ: `posix` is every one but Windows.
		static constexpr std::string_view OTHERS_ON_LINUX[] = {"windows", "macos", "android", "ios"};
		static constexpr std::string_view OTHERS_ON_WINDOWS[] = {"linux", "macos", "android", "ios", "posix"};

		for (const std::span<const std::string_view> others :
			 {std::span<const std::string_view>(OTHERS_ON_LINUX),
			  std::span<const std::string_view>(OTHERS_ON_WINDOWS)}) {
			std::map<std::string, std::vector<const File *>> byTarget;
			for (const File &file : tree.Files) {
				const size_t src = file.Path.find("/src/");
				if (file.Test || src == std::string::npos || !file.Path.ends_with(".cpp")) {
					continue;
				}
				const std::string target = file.Path.substr(0, src);
				if (!targets.contains(target) || excluded.contains(file.Path)) {
					continue;
				}
				if (std::any_of(others.begin(), others.end(), [&](std::string_view os) {
						return file.Path.find("/src/platform/" + std::string(os) + "/") != std::string::npos;
					})) {
					continue;
				}
				// CMake leaves a source that includes spdlog out of the batches.
				if (std::any_of(file.Includes.begin(), file.Includes.end(), [](const std::string &include) {
						return include.starts_with("spdlog/");
					})) {
					continue;
				}
				byTarget[target].push_back(&file);
			}

			for (auto &[target, files] : byTarget) {
				// CMake's glob sorts as strings, which puts `a.cpp` before `a/b.cpp`.
				std::sort(files.begin(), files.end(), [](const File *a, const File *b) {
					return a->Path < b->Path;
				});
				const size_t size = std::max<size_t>(tree.UnityBatch, 1);
				for (size_t first = 0; first < files.size(); first += size) {
					std::map<
						std::pair<std::string, std::string>,
						std::vector<std::pair<const File *, const Internal *>>>
						seen;
					for (size_t index = first; index < std::min(files.size(), first + size); index++) {
						const File &file = *files[index];
						for (const Internal &name : file.Internals) {
							auto &earlier = seen[{name.Namespace, name.Name}];
							for (const auto &[other, prior] : earlier) {
								if (other == &file) {
									continue;
								}
								const bool overloads = name.What == Internal::Kind::Function &&
													   prior->What == Internal::Kind::Function &&
													   name.Shape != prior->Shape;
								const bool sameAlias = name.What == Internal::Kind::Alias &&
													   prior->What == Internal::Kind::Alias &&
													   name.Shape == prior->Shape;
								if (overloads || sameAlias) {
									continue;
								}
								const std::string qualified =
									name.Namespace.empty() ? name.Name : name.Namespace + "::" + name.Name;
								if (!reported.insert({file.Path, name.Line, qualified}).second) {
									continue;
								}
								Finding finding;
								finding.Rule = "unity-name";
								finding.Path = file.Path;
								finding.Line = name.Line;
								finding.Message = "`" + qualified + "` is also defined privately at " +
												  other->Path + ":" + std::to_string(prior->Line) +
												  ". The unity build compiles both in batch " +
												  std::to_string(first / size) + " of " + target +
												  ", where the second definition does not compile. Give one "
												  "a name of its own.";
								Apply(finding, WaiverFor(file, "unity-name", finding.Line));
								findings.push_back(finding);
							}
							earlier.emplace_back(&file, &name);
						}
					}
				}
			}
		}

		std::sort(findings.begin(), findings.end(), [](const Finding &a, const Finding &b) {
			return std::tie(a.Path, a.Line) < std::tie(b.Path, b.Line);
		});
		return findings;
	}

	std::vector<Finding> CheckSuiteId(const Tree &tree) {
		std::vector<Finding> findings;
		const std::set<std::string> targets(tree.TestTargets.begin(), tree.TestTargets.end());
		// The file that declared each suite name first.
		std::map<std::string, std::string> names;

		for (const File &file : tree.Files) {
			const size_t tests = file.Path.find("/tests/");
			if (tests == std::string::npos || !targets.contains(file.Path.substr(0, tests))) {
				continue;
			}

			// Macro calls, read from the stripped text so a comment or a string
			// that names one does not count.
			const std::string_view text = file.Stripped;
			size_t firstCase = std::string_view::npos;
			bool declared = false;
			size_t declaredAt = 0;
			for (size_t index = 0; index < text.size() && !declared;) {
				if (!IsIdentifierChar(text[index])) {
					index++;
					continue;
				}
				const size_t start = index;
				while (index < text.size() && IsIdentifierChar(text[index])) {
					index++;
				}
				const std::string_view word = text.substr(start, index - start);
				if (index >= text.size() || text[index] != '(') {
					continue;
				}
				declared = word == "TEST_SUITE_ID";
				if (declared) {
					declaredAt = start;
				}
				if (firstCase == std::string_view::npos &&
					(word.find("TEST_CASE") != std::string_view::npos || word.starts_with("SCENARIO"))) {
					firstCase = start;
				}
			}
			if (declared) {
				// The registry keeps one file a name, so the runner refuses the second
				// one as a file without any. The name is a string, which only the
				// unstripped text still holds, at the same offsets.
				const std::string_view raw = file.Raw;
				const size_t open = raw.find('"', declaredAt);
				const size_t close = open == std::string_view::npos ? open : raw.find('"', open + 1);
				if (close == std::string_view::npos) {
					continue;
				}
				const std::string name(raw.substr(open + 1, close - open - 1));
				const auto [prior, first] = names.emplace(name, file.Path);
				if (first) {
					continue;
				}
				Finding finding;
				finding.Rule = "suite-id";
				finding.Path = file.Path;
				finding.Line = LineAt(text, declaredAt);
				finding.Message = "the suite name `" + name + "` is already the name of " + prior->second +
								  ". The test runner refuses the whole binary, so `just test` stops before "
								  "it runs anything. Give this one a name of its own.";
				findings.push_back(finding);
				continue;
			}
			if (firstCase == std::string_view::npos) {
				continue;
			}

			Finding finding;
			finding.Rule = "suite-id";
			finding.Path = file.Path;
			finding.Line = LineAt(text, firstCase);
			finding.Message =
				"a test case in a file with no TEST_SUITE_ID. The test runner refuses the whole "
				"binary, so `just test` stops before it runs anything. Declare one near the top.";
			findings.push_back(finding);
		}
		return findings;
	}

	namespace {

		std::string_view Trimmed(std::string_view text) {
			while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())) != 0) {
				text.remove_prefix(1);
			}
			while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())) != 0) {
				text.remove_suffix(1);
			}
			return text;
		}

		// One `name(a, b)` in a shader: a call, a constructor or the head of a function.
		struct ShaderCall {
			std::string Name;
			size_t At = 0;
			// One past the closing bracket.
			size_t End = 0;
			// Trimmed. Views into the stripped text.
			std::vector<std::string_view> Arguments;
		};

		// A function with a body. Its parameters are the arguments of its head.
		struct ShaderFunction {
			ShaderCall Head;
			size_t BodyEnd = 0;

			// The name of a parameter, without its type.
			std::string Parameter(size_t index) const {
				const std::string_view text = Head.Arguments[index];
				size_t start = text.size();
				while (start > 0 && IsIdentifierChar(text[start - 1])) {
					start--;
				}
				return std::string(text.substr(start));
			}
		};

		struct ShaderText {
			const File *Source = nullptr;
			std::vector<ShaderCall> Calls;
			std::vector<ShaderFunction> Functions;
			// This file and everything it includes, by index.
			std::vector<size_t> Seen;
		};

		// The functions of one file that take a stored depth: name and number of arguments, and
		// which of the arguments it is.
		using DepthTakers = std::map<std::pair<std::string, size_t>, std::set<size_t>>;

		std::vector<ShaderCall> ShaderCalls(std::string_view text) {
			std::vector<ShaderCall> calls;
			for (size_t index = 0; index < text.size();) {
				if (!IsIdentifierChar(text[index])) {
					index++;
					continue;
				}
				ShaderCall call;
				call.At = index;
				while (index < text.size() && IsIdentifierChar(text[index])) {
					index++;
				}
				call.Name = std::string(text.substr(call.At, index - call.At));
				size_t open = index;
				while (open < text.size() && std::isspace(static_cast<unsigned char>(text[open])) != 0) {
					open++;
				}
				if (open >= text.size() || text[open] != '(') {
					continue;
				}
				size_t depth = 0;
				size_t start = open + 1;
				for (size_t cursor = open; cursor < text.size(); cursor++) {
					const char c = text[cursor];
					if (c == '(' || c == '[') {
						depth++;
					} else if (c == ')' || c == ']') {
						depth--;
						if (depth == 0) {
							call.Arguments.push_back(Trimmed(text.substr(start, cursor - start)));
							call.End = cursor + 1;
							break;
						}
					} else if (c == ',' && depth == 1) {
						call.Arguments.push_back(Trimmed(text.substr(start, cursor - start)));
						start = cursor + 1;
					}
				}
				if (call.End != 0) {
					calls.push_back(std::move(call));
				}
			}
			return calls;
		}

		std::vector<ShaderFunction>
		ShaderFunctions(std::string_view text, const std::vector<ShaderCall> &calls) {
			std::vector<ShaderFunction> functions;
			size_t after = 0;
			for (const ShaderCall &call : calls) {
				if (call.At < after) {
					continue;
				}
				size_t open = call.End;
				while (open < text.size() && std::isspace(static_cast<unsigned char>(text[open])) != 0) {
					open++;
				}
				if (open >= text.size() || text[open] != '{') {
					continue;
				}
				size_t depth = 0;
				size_t end = open;
				for (; end < text.size(); end++) {
					if (text[end] == '{') {
						depth++;
					} else if (text[end] == '}' && --depth == 0) {
						break;
					}
				}
				functions.push_back({call, end});
				after = end;
			}
			return functions;
		}

		// `0`, `1.`, `.0`, `1.0f`: nought or one with nothing beside it.
		bool PlaneNumber(std::string_view text) {
			if (text.ends_with('f') || text.ends_with('F')) {
				text.remove_suffix(1);
			}
			if (text == "0" || text == "1") {
				return true;
			}
			const size_t point = text.find('.');
			if (point == std::string_view::npos || text.size() == 1) {
				return false;
			}
			const std::string_view whole = text.substr(0, point);
			return (whole.empty() || whole == "0" || whole == "1") &&
				   text.find_first_not_of('0', point + 1) == std::string_view::npos;
		}

		// Whether what a call is multiplied with turns a clip position into a place.
		bool Unprojected(std::string_view text, const ShaderCall &call) {
			std::string_view before = Trimmed(text.substr(0, call.At));
			if (!before.ends_with('*')) {
				return false;
			}
			before.remove_suffix(1);
			before = Trimmed(before);
			if (before.ends_with(')')) {
				// `inverse(viewProjection)`: the text back to its opening bracket and name.
				size_t start = before.size();
				size_t depth = 0;
				while (start > 0) {
					start--;
					if (before[start] == ')') {
						depth++;
					} else if (before[start] == '(' && --depth == 0) {
						break;
					}
				}
				const std::string_view inside = before.substr(start);
				before = before.substr(0, start);
				return before.ends_with("inverse") && inside.find("rojection") != std::string_view::npos &&
					   inside.find("nverse") == std::string_view::npos;
			}
			size_t start = before.size();
			while (start > 0 && IsIdentifierChar(before[start - 1])) {
				start--;
			}
			const std::string_view name = before.substr(start);
			return (name.find("nverse") != std::string_view::npos &&
					name.find("rojection") != std::string_view::npos) ||
				   name.find("ClipTo") != std::string_view::npos || name.starts_with("clipTo");
		}

		// Which argument of a call is a stored depth. Empty for most calls.
		std::set<size_t>
		DepthArguments(std::string_view text, const ShaderCall &call, const DepthTakers &takers) {
			const size_t count = call.Arguments.size();
			if (call.Name == "vec4" && count >= 3) {
				const std::string_view last = call.Arguments.back();
				if (PlaneNumber(last) && last.starts_with('1') && Unprojected(text, call)) {
					return {count - 2};
				}
				return {};
			}
			const auto found = takers.find({call.Name, count});
			return found == takers.end() ? std::set<size_t>{} : found->second;
		}

		bool Identifier(std::string_view text) {
			return !text.empty() && std::isdigit(static_cast<unsigned char>(text.front())) == 0 &&
				   std::all_of(text.begin(), text.end(), IsIdentifierChar);
		}

		// The bare number that `text`, a stored depth at `at`, is compared with or given, or empty.
		std::string_view NumberBeside(std::string_view text, size_t at, size_t length) {
			const auto number = [&](size_t start, bool forward) {
				const auto part = [&](size_t index) {
					return IsIdentifierChar(text[index]) || text[index] == '.';
				};
				size_t from = start;
				size_t to = start;
				if (forward) {
					while (to < text.size() && part(to)) {
						to++;
					}
				} else {
					while (from > 0 && part(from - 1)) {
						from--;
					}
				}
				// `1.0 - raw` and `1.0 * x` are sums, not a plane.
				const std::string_view rest =
					forward ? Trimmed(text.substr(to, std::min<size_t>(text.size() - to, 40)))
							: Trimmed(text.substr(0, from));
				const char beside = rest.empty() ? ';' : (forward ? rest.front() : rest.back());
				const bool sum = beside == '*' || beside == '/' || beside == '+' || beside == '-';
				const std::string_view found = text.substr(from, to - from);
				return !sum && PlaneNumber(found) ? found : std::string_view();
			};
			const auto space = [&](size_t index) {
				return std::isspace(static_cast<unsigned char>(text[index])) != 0;
			};

			size_t after = at + length;
			while (after < text.size() && space(after)) {
				after++;
			}
			const std::string_view next = text.substr(after, 2);
			size_t skip = 0;
			if (next == "<=" || next == ">=" || next == "==" || next == "!=") {
				skip = 2;
			} else if (!next.empty() && (next.front() == '<' || next.front() == '>' || next.front() == '=')) {
				skip = 1;
			}
			if (skip != 0) {
				after += skip;
				while (after < text.size() && space(after)) {
					after++;
				}
				if (const std::string_view found = number(after, true); !found.empty()) {
					return found;
				}
			}

			size_t before = at;
			while (before > 0 && space(before - 1)) {
				before--;
			}
			const size_t signs = before;
			while (before > 0 && std::string_view("<>=!").find(text[before - 1]) != std::string_view::npos) {
				before--;
			}
			// A single `=` before the depth gives it to something else.
			if (signs == before || text.substr(before, signs - before) == "=") {
				return {};
			}
			while (before > 0 && space(before - 1)) {
				before--;
			}
			return number(before, false);
		}
	}

	std::vector<Finding> CheckDepthSense(const Tree &tree) {
		std::vector<ShaderText> shaders(tree.Shaders.size());
		std::map<std::string, size_t> byPath;
		for (size_t index = 0; index < shaders.size(); index++) {
			const File &file = tree.Shaders[index];
			shaders[index].Source = &file;
			shaders[index].Calls = ShaderCalls(file.Stripped);
			shaders[index].Functions = ShaderFunctions(file.Stripped, shaders[index].Calls);
			byPath[file.Path] = index;
		}
		// An include names a file beside the one that includes it.
		for (size_t index = 0; index < shaders.size(); index++) {
			std::vector<size_t> &seen = shaders[index].Seen;
			seen.push_back(index);
			for (size_t next = 0; next < seen.size(); next++) {
				const File &file = tree.Shaders[seen[next]];
				const std::string folder = file.Path.substr(0, file.Path.rfind('/') + 1);
				for (const std::string &target : file.Includes) {
					const auto found = byPath.find(folder + target);
					if (found != byPath.end() &&
						std::find(seen.begin(), seen.end(), found->second) == seen.end()) {
						seen.push_back(found->second);
					}
				}
			}
		}

		// What each file's own functions take. A parameter handed on makes its function one that
		// takes a stored depth too, so this goes round until nothing is added.
		std::vector<DepthTakers> own(shaders.size());
		for (size_t index = 0; index < shaders.size(); index++) {
			if (!shaders[index].Source->Path.ends_with("/scene-depth.glsl")) {
				continue;
			}
			own[index] = {
				{{"NothingDrawn", 1}, {0}},
				{{"Nearer", 2}, {0, 1}},
				{{"NearerOf", 2}, {0, 1}},
				{{"FartherOf", 2}, {0, 1}},
				{{"PulledNearer", 1}, {0}},
				{{"NextFarther", 3}, {0}},
				{{"DepthFromNear", 1}, {0}},
			};
		}
		const auto visible = [&](size_t index) {
			DepthTakers takers;
			for (const size_t seen : shaders[index].Seen) {
				for (const auto &[key, places] : own[seen]) {
					takers[key].insert(places.begin(), places.end());
				}
			}
			return takers;
		};
		for (bool grew = true; grew;) {
			grew = false;
			for (size_t index = 0; index < shaders.size(); index++) {
				const ShaderText &shader = shaders[index];
				const DepthTakers takers = visible(index);
				for (const ShaderFunction &function : shader.Functions) {
					const size_t count = function.Head.Arguments.size();
					for (const ShaderCall &call : shader.Calls) {
						if (call.At <= function.Head.At || call.At >= function.BodyEnd) {
							continue;
						}
						for (const size_t place : DepthArguments(shader.Source->Stripped, call, takers)) {
							for (size_t parameter = 0; parameter < count; parameter++) {
								if (Identifier(call.Arguments[place]) &&
									function.Parameter(parameter) == call.Arguments[place]) {
									grew |= own[index][{function.Head.Name, count}].insert(parameter).second;
								}
							}
						}
					}
				}
			}
		}

		std::vector<Finding> findings;
		for (size_t index = 0; index < shaders.size(); index++) {
			const ShaderText &shader = shaders[index];
			const File &file = *shader.Source;
			// The one place that says what the planes are stored as.
			if (file.Path.ends_with("/scene-depth.glsl")) {
				continue;
			}
			const std::string_view text = file.Stripped;
			const DepthTakers takers = visible(index);
			std::set<size_t> lines;
			const auto report = [&](size_t at, std::string_view number, const std::string &beside) {
				Finding finding;
				finding.Rule = "depth-sense";
				finding.Path = file.Path;
				finding.Line = LineAt(text, at);
				if (!lines.insert(finding.Line).second) {
					return;
				}
				finding.Message =
					"`" + std::string(number) + "` " + beside +
					". Which plane that is depends on the way the depth runs. Write DEPTH_NEAR or "
					"DEPTH_FAR from scene-depth.glsl, or ask NothingDrawn.";
				Apply(finding, WaiverFor(file, "depth-sense", finding.Line));
				findings.push_back(finding);
			};

			const bool named = std::any_of(shader.Seen.begin(), shader.Seen.end(), [&](size_t seen) {
				return shaders[seen].Source->Path.ends_with("/scene-depth.glsl");
			});
			for (const ShaderFunction &function : shader.Functions) {
				std::set<std::string> depths;
				if (named) {
					depths = {"gl_FragCoord.z", "gl_FragDepth"};
				}
				const auto taken = own[index].find({function.Head.Name, function.Head.Arguments.size()});
				if (taken != own[index].end()) {
					for (const size_t place : taken->second) {
						depths.insert(function.Parameter(place));
					}
				}
				for (const ShaderCall &call : shader.Calls) {
					if (call.At <= function.Head.At || call.At >= function.BodyEnd) {
						continue;
					}
					for (const size_t place : DepthArguments(text, call, takers)) {
						const std::string_view argument = call.Arguments[place];
						if (PlaneNumber(argument)) {
							report(
								static_cast<size_t>(argument.data() - text.data()),
								argument,
								"is the stored depth given to `" + call.Name + "`"
							);
						} else if (Identifier(argument)) {
							depths.insert(std::string(argument));
						}
					}
				}
				for (const ShaderCall &call : shader.Calls) {
					if (call.At <= function.Head.At || call.At >= function.BodyEnd ||
						call.Arguments.size() != 2 || (call.Name != "min" && call.Name != "max")) {
						continue;
					}
					for (const size_t place : {size_t{0}, size_t{1}}) {
						if (PlaneNumber(call.Arguments[place]) &&
							depths.contains(std::string(call.Arguments[1 - place]))) {
							report(
								call.At,
								call.Arguments[place],
								"is in a `" + call.Name + "` with the stored depth `" +
									std::string(call.Arguments[1 - place]) + "`"
							);
						}
					}
				}
				for (const std::string &name : depths) {
					for (size_t at = text.find(name, function.Head.At);
						 at != std::string_view::npos && at < function.BodyEnd;
						 at = text.find(name, at + 1)) {
						const size_t end = at + name.size();
						if ((at > 0 && (IsIdentifierChar(text[at - 1]) || text[at - 1] == '.')) ||
							(end < text.size() && (IsIdentifierChar(text[end]) || text[end] == '.'))) {
							continue;
						}
						if (const std::string_view number = NumberBeside(text, at, name.size());
							!number.empty()) {
							report(at, number, "stands beside the stored depth `" + name + "`");
						}
					}
				}
			}
		}
		std::sort(findings.begin(), findings.end(), [](const Finding &a, const Finding &b) {
			return std::tie(a.Path, a.Line) < std::tie(b.Path, b.Line);
		});
		return findings;
	}

	namespace {
		// Reports every call of one of `names` in a file, whatever qualifies it.
		void FindCalls(
			std::vector<Finding> &findings,
			const File &file,
			std::string_view rule,
			std::span<const std::string_view> names,
			std::string_view message
		) {
			const std::string_view text = file.Stripped;
			for (const std::string_view name : names) {
				for (size_t at = text.find(name); at != std::string_view::npos;
					 at = text.find(name, at + name.size())) {
					size_t end = at + name.size();
					if (at > 0 && IsIdentifierChar(text[at - 1])) {
						continue;
					}
					while (end < text.size() && std::isspace(static_cast<unsigned char>(text[end])) != 0) {
						end++;
					}
					if (end >= text.size() || text[end] != '(') {
						continue;
					}
					Finding finding;
					finding.Rule = rule;
					finding.Path = file.Path;
					finding.Line = LineAt(text, at);
					finding.Message = "`" + std::string(name) + "` " + std::string(message);
					Apply(finding, WaiverFor(file, rule, finding.Line));
					findings.push_back(finding);
				}
			}
		}
	}

	std::vector<Finding> CheckEnvironmentRead(const Tree &tree) {
		static constexpr std::string_view READERS[] = {
			"getenv",
			"secure_getenv",
			"_wgetenv",
			"_dupenv_s",
			"SDL_getenv",
			"SDL_getenv_unsafe",
			"SDL_GetEnvironmentVariable",
			"GetEnvironmentVariable",
			"GetEnvironmentVariableA",
			"GetEnvironmentVariableW",
		};

		std::vector<Finding> findings;
		for (const File &file : tree.Files) {
			// Tools and the test harness run apart from any program's settings.
			if (file.Test || file.Path.starts_with("mono.tools/") || file.Path.starts_with("mono.build/") ||
				file.Path.find("/fuzz/") != std::string::npos) {
				continue;
			}
			FindCalls(
				findings,
				file,
				"environment-read",
				READERS,
				"reads a setting that `--flags` does not list and a typo does not stop. Declare a "
				"`core::FlagDescription` and ask `core::Config::Read`."
			);
		}
		return findings;
	}

	std::vector<Finding> CheckGpuTransfer(const Tree &tree) {
		static constexpr std::string_view COPIES[] = {
			"SDL_UploadToGPUBuffer",
			"SDL_UploadToGPUTexture",
			"SDL_DownloadFromGPUBuffer",
			"SDL_DownloadFromGPUTexture",
		};

		std::vector<Finding> findings;
		for (const File &file : tree.Files) {
			if (file.Test || file.Path.find("/benchmarks/") != std::string::npos ||
				file.Path.starts_with("mono.tools/") ||
				file.Path.ends_with("render/src/diagnostics/GpuTransfers.hpp")) {
				continue;
			}
			FindCalls(
				findings,
				file,
				"gpu-transfer",
				COPIES,
				"moves bytes that the traffic table, F7 and `just bench` do not see. Call the wrapper in "
				"`diagnostics/GpuTransfers.hpp` and give it a label."
			);
		}
		return findings;
	}

	namespace {

		// The first part a delta name in this file has: the module below `mono.engine`,
		// or the program without its `mono.`.
		std::string_view DeltaOwner(std::string_view path) {
			if (path.starts_with("mono.engine/")) {
				path.remove_prefix(std::string_view("mono.engine/").size());
			} else if (path.starts_with("mono.")) {
				path.remove_prefix(std::string_view("mono.").size());
			}
			return path.substr(0, path.find('/'));
		}

		// Lower case letters, digits and dashes in at least two parts between dots,
		// starting with a letter.
		bool IsDeltaName(std::string_view name) {
			const auto isLetter = [](char c) { return c >= 'a' && c <= 'z'; };
			const auto isStart = [&](char c) { return isLetter(c) || (c >= '0' && c <= '9'); };
			if (name.empty() || !isLetter(name.front())) {
				return false;
			}
			size_t dots = 0;
			for (size_t at = 1; at < name.size(); at++) {
				if (name[at] == '.') {
					dots++;
					at++;
					if (at == name.size() || !isStart(name[at])) {
						return false;
					}
				} else if (!isStart(name[at]) && name[at] != '-') {
					return false;
				}
			}
			return dots > 0;
		}

		// A macro's arguments, split as the preprocessor splits them: only parentheses
		// protect a comma. Read from the original text, at the offsets of the stripped one,
		// without the spaces that are outside a literal.
		std::vector<std::string> MacroArguments(const File &file, size_t open) {
			const std::string_view inside = Arguments(file.Stripped, open);
			const std::string_view raw = std::string_view(file.Raw).substr(open + 1, inside.size());
			std::vector<std::string> arguments(1);
			int depth = 0;
			bool quoted = false;
			for (size_t at = 0; at < inside.size(); at++) {
				quoted = quoted != (inside[at] == '"');
				depth += (inside[at] == '(') - (inside[at] == ')');
				if (inside[at] == ',' && depth == 0) {
					arguments.emplace_back();
				} else if (quoted || std::isspace(static_cast<unsigned char>(raw[at])) == 0) {
					arguments.back() += raw[at];
				}
			}
			return arguments;
		}

		// What is wrong with one mark, or nothing.
		std::string DeltaFault(std::string_view owner, const std::vector<std::string> &arguments) {
			static constexpr size_t LONGEST = 96;

			const std::string &literal = arguments.front();
			if (literal.size() < 2 || literal.front() != '"' || literal.find('"', 1) != literal.size() - 1) {
				return "The name of a delta mark is not one literal. The table keeps every name it has seen, "
					   "so a name made at run time goes through `DeltaProfile::Record`.";
			}
			const std::string name = literal.substr(1, literal.size() - 2);
			if (!IsDeltaName(name)) {
				return "`" + name +
					   "` is no delta name. Write module, subject and what is done with dots between, in "
					   "lower "
					   "case, digits and dashes: `render.terrain.upload`.";
			}
			if (name.size() > LONGEST) {
				return "`" + name + "` is longer than the 96 bytes that the profiler keeps of a name.";
			}
			if (name.substr(0, name.find('.')) != owner) {
				return "`" + name + "` does not start with `" + std::string(owner) +
					   "`, the module or program this file is in, so the reader looks in the wrong place.";
			}
			if (arguments.size() == 3 && arguments[1] == arguments[2]) {
				return "`" + name + "` passes `" + arguments[1] +
					   "` as visited and as changed, so it can never show a row looked at for nothing. Count "
					   "what came out new, or say in a waiver why every row is.";
			}
			return {};
		}
	}

	std::vector<Finding> CheckDeltaName(const Tree &tree) {
		static constexpr std::string_view MARKS[] = {"ENGINE_DELTA", "ENGINE_DELTA_ROWS"};
		static constexpr std::string_view READERS[] = {"DeltaProfile::Read", "JudgeDelta"};
		// The modules that make or send a report. Programs and panels may read too.
		static constexpr std::string_view REPORTERS[] = {"core", "control", "dashboard"};

		std::vector<Finding> findings;
		for (const File &file : tree.Files) {
			if (file.Test) {
				continue;
			}
			const std::string_view text = file.Stripped;
			const std::string_view owner = DeltaOwner(file.Path);
			for (size_t at = text.find("ENGINE_DELTA"); at != std::string_view::npos;
				 at = text.find("ENGINE_DELTA", at + 1)) {
				size_t open = at;
				while (open < text.size() && IsIdentifierChar(text[open])) {
					open++;
				}
				const std::string_view macro = text.substr(at, open - at);
				if ((at > 0 && IsIdentifierChar(text[at - 1])) ||
					std::ranges::find(MARKS, macro) == std::end(MARKS) || open >= text.size() ||
					text[open] != '(') {
					continue;
				}
				// The macros themselves.
				const size_t line = text.rfind('\n', at) + 1;
				if (text.substr(line, at - line).find('#') != std::string_view::npos) {
					continue;
				}
				Finding finding;
				finding.Message = DeltaFault(owner, MacroArguments(file, open));
				if (finding.Message.empty()) {
					continue;
				}
				finding.Rule = "delta-name";
				finding.Path = file.Path;
				finding.Line = LineAt(text, at);
				Apply(finding, WaiverFor(file, finding.Rule, finding.Line));
				findings.push_back(finding);
			}

			if (file.Path.starts_with("mono.engine/") &&
				std::ranges::find(REPORTERS, owner) == std::end(REPORTERS) &&
				file.Path.find("Panel") == std::string::npos) {
				FindCalls(
					findings,
					file,
					"delta-name",
					READERS,
					"reads the update counts outside a program, a panel and the report code. They are off "
					"for a player: "
					"read them to report, never to decide."
				);
			}
		}
		return findings;
	}

	std::vector<std::string> RuleNames() {
		return {
			"ecs-copy",
			"world-pointer",
			"name-id",
			"public-header",
			"unity-name",
			"suite-id",
			"depth-sense",
			"environment-read",
			"gpu-transfer",
			"delta-name"
		};
	}

	bool Gating(std::string_view rule) {
		return rule != "public-header";
	}

	Report Check(const Tree &tree) {
		Report report;
		report.Scanned = tree.Files.size();
		report.Shaders = tree.Shaders.size();

		const Index index = Build(tree);
		report.Components = index.Components.size();
		for (const File &file : tree.Files) {
			// A suite's crossing markers live inside raw string literals and are
			// never walked, so counting them would overstate what is checked.
			if (!file.Test) {
				report.Crossings += file.Crossings.size();
			}
			if (!file.IncludePath.empty()) {
				report.PublicHeaders++;
			}
		}

		for (const Finding &finding : EcsCopy(tree, index)) {
			report.Findings.push_back(finding);
		}
		for (const Finding &finding : WorldPointer(tree, index)) {
			report.Findings.push_back(finding);
		}
		for (const Finding &finding : CheckNameId(tree)) {
			report.Findings.push_back(finding);
		}
		for (const Finding &finding : CheckPublicHeader(tree)) {
			report.Findings.push_back(finding);
		}
		for (const Finding &finding : CheckUnityName(tree)) {
			report.Findings.push_back(finding);
		}
		for (const Finding &finding : CheckSuiteId(tree)) {
			report.Findings.push_back(finding);
		}
		for (const Finding &finding : CheckDepthSense(tree)) {
			report.Findings.push_back(finding);
		}
		for (const Finding &finding : CheckEnvironmentRead(tree)) {
			report.Findings.push_back(finding);
		}
		for (const Finding &finding : CheckGpuTransfer(tree)) {
			report.Findings.push_back(finding);
		}
		for (const Finding &finding : CheckDeltaName(tree)) {
			report.Findings.push_back(finding);
		}

		return report;
	}
}
