#pragma once

// Analysis and persistent asset choices for importing Roblox containers.
//
// The decoder lives in `engine::bake`; this layer compares its neutral tree to
// the classes and properties the editor can actually create. Keeping that
// comparison out of the ImGui panel makes the report usable by tests and future
// command-line tooling without a window.

#include <engine/bake/RobloxModel.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace studio {
	// Missing Roblox class and the number of instances using it.
	struct RobloxClassGap {
		// Roblox class absent from the engine class table.
		std::string ClassName;
		// Number of decoded instances with this class.
		size_t Instances = 0;
	};

	// Missing or conflicting Roblox property grouped by source type.
	struct RobloxPropertyGap {
		// Roblox class that declares the property.
		std::string ClassName;
		// Source property name.
		std::string PropertyName;
		// Decoded Roblox property type.
		std::string SourceType;
		// Engine property type that conflicts with the source type.
		std::string ExpectedType;
		// Number of instances containing this property.
		size_t Occurrences = 0;
	};

	// A source property that reached the importer but could not be represented
	// by the selected engine class. Entries are sorted by their full source key.
	struct RobloxPropertySkip {
		// Roblox class containing the skipped property.
		std::string ClassName;
		// Skipped Roblox property name.
		std::string PropertyName;
		// Rule that prevented representing the source property.
		std::string Reason;
		// Number of skipped occurrences with this key.
		size_t Occurrences = 0;
	};

	// A source class that the importer represented with a different engine
	// class. The note names behaviour or geometry that the replacement cannot
	// reproduce.
	struct RobloxClassSubstitution {
		// Original Roblox class name.
		std::string SourceClass;
		// Engine class used as its replacement.
		std::string TargetClass;
		// Number of instances using the replacement.
		size_t Instances = 0;
		// Behaviour or geometry the replacement cannot reproduce.
		std::string Note;
	};

	// One place a recovered script reaches for a service, class, enum or
	// module this engine cannot provide. Reported once per script and name.
	struct RobloxScriptFinding {
		// Slash-separated path of the script instance.
		std::string InstancePath;
		// 1-based line of the first use.
		size_t Line = 0;
		// `service`, `class`, `enum` or `require`.
		std::string Kind;
		// What the script named: `MarketplaceService`, `Enum.Material`, an asset id.
		std::string Name;
		// Why the engine cannot provide it.
		std::string Message;
	};

	// Summary of class and property compatibility before import.
	struct RobloxImportAnalysis {
		// Total decoded instance count.
		size_t Instances = 0;
		// Number of distinct decoded Roblox classes.
		size_t Classes = 0;
		// Unsupported classes grouped by source class name.
		std::vector<RobloxClassGap> MissingClasses;
		// Source properties absent from selected engine classes.
		std::vector<RobloxPropertyGap> MissingProperties;
		// Source properties whose types conflict with engine properties.
		std::vector<RobloxPropertyGap> ConflictingProperties;
		// Source classes represented by fallback engine classes.
		std::vector<RobloxClassSubstitution> Substitutions;
		// Values the decoder could not represent, grouped by class, property and reason.
		std::vector<RobloxPropertySkip> LostProperties;
		// Script uses of services, classes and enums this engine lacks.
		std::vector<RobloxScriptFinding> ScriptFindings;
	};

	// One external Roblox asset and its author-selected local replacement.
	struct RobloxAssetChoice {
		// Stable Roblox asset id or URI used as the mapping key.
		std::string Identifier;
		// Original asset URI from the decoded place.
		std::string SourceUri;
		// Asset kind inferred from the decoded reference.
		engine::bake::RobloxAssetKind Kind = engine::bake::RobloxAssetKind::Unknown;
		// Number of references to this asset in the source place.
		size_t Uses = 0;
		// Local asset path selected by the author, if any.
		std::string LocalAsset;
	};

	// Maps stable Roblox asset identifiers to local asset paths.
	using RobloxAssetMappings = std::map<std::string, std::string, std::less<>>;
	// Maps Roblox class names to selected engine class names.
	using RobloxClassMappings = std::map<std::string, std::string, std::less<>>;

	// Told how far an analysis or an import has come, from 0 to 1 and never
	// backwards. It is called on the thread that does the work, every few
	// hundredths of a second of it. Returning `false` asks the work to stop.
	using RobloxProgress = std::function<bool(float)>;

	// The error of an import whose `RobloxProgress` asked it to stop.
	inline constexpr std::string_view ROBLOX_IMPORT_CANCELLED = "the import was cancelled";

	// Options that control how decoded Roblox content enters an edit world.
	struct RobloxImportOptions {
		// Roblox scripts are useful source material, but running them before their
		// classes and services are ported makes an imported scene fail on boot.
		bool DisableScripts = true;
		// Rebuild `Terrain.SmoothGrid` as one EditableMesh MeshPart for the
		// ground and one for the water, in a `TerrainMesh` model under Workspace.
		bool ConvertTerrain = true;
		// For a Rojo project: a Roblox place imported through this translator
		// before the project syncs on top, the way `rojo build` combines a
		// place's map with a project's code. Empty for code only.
		std::filesystem::path BasePlace;
		// A folder written by roblox-files' `rbxl download-assets`: part meshes
		// as `<asset id>.mesh`, each union's baked mesh as `<asset id>.rbxm` and
		// its PhysicalConfigData as `<asset id>.physics`. When set, a MeshPart
		// whose MeshId names a mesh there draws it instead of the fallback, and
		// a UnionOperation whose mesh is there imports as a MeshPart drawing it
		// instead of a box. A union is found by its `AssetId`, or, when the
		// place has lost that, by its PhysicalConfigData matching a `.physics`
		// file byte for byte. Each mesh becomes one EditableMesh, in an
		// `ImportedMeshes` Folder in ReplicatedStorage, that every part naming
		// it shares. Images saved as `<asset id>.png` or `.jpg` likewise become
		// shared EditableImages in `ImportedTextures`, drawn by every Material
		// map, Decal and Texture naming them.
		std::filesystem::path RobloxAssets;
		// Told how far the import has come. A stop makes `ImportRobloxPlace`
		// return `false` with `ROBLOX_IMPORT_CANCELLED`, and leaves the
		// destination half built.
		RobloxProgress Progress;
	};

	// Counts and diagnostics produced while building an edit world.
	struct RobloxImportResult {
		// Number of instances created in the destination world, terrain box parts included.
		size_t Instances = 0;
		// Number of existing service roots reused by the import.
		size_t ReusedRoots = 0;
		// Number of recovered source scripts.
		size_t Scripts = 0;
		// Number of recovered scripts disabled by import options.
		size_t DisabledScripts = 0;
		// Number of source properties written to destination instances.
		size_t Properties = 0;
		// Unsupported classes represented by Folder instances.
		std::vector<RobloxClassGap> FolderFallbackClasses;
		// Source properties refused by the selected engine classes.
		std::vector<RobloxPropertySkip> SkippedProperties;
		// Source classes imported through alternative engine classes.
		std::vector<RobloxClassSubstitution> Substitutions;
		// CollectionService tags applied.
		size_t Tags = 0;
		// Attributes applied.
		size_t Attributes = 0;
		// Terrain chunks decoded from `SmoothGrid`.
		size_t TerrainChunks = 0;
		// Solid terrain voxels found, before merging.
		size_t TerrainVoxels = 0;
		// Triangles in the terrain's ground and water meshes.
		size_t TerrainTriangles = 0;
		size_t TerrainWaterTriangles = 0;
		// Unions drawn from their baked meshes, and those meshes' triangles.
		size_t UnionMeshes = 0;
		size_t UnionTriangles = 0;
		// Unions left as boxes while `RobloxAssets` was set; the notes say why.
		size_t UnionBoxes = 0;
		// Mesh parts drawn from a mesh in `RobloxAssets`, and those naming a
		// Roblox mesh that was missing or unreadable; the notes say why.
		size_t PartMeshes = 0;
		size_t PartMeshesMissing = 0;
		// Of the drawn ones, those a rig's bones deform.
		size_t SkinnedParts = 0;
		// `Motor6D` joints that became bones, and `KeyframeSequence`s that became
		// clips.
		size_t RigJoints = 0;
		size_t Clips = 0;
		// Loose mesh parts and unions whose mesh has too many vertices for a
		// hull collider, which collide as their box instead.
		size_t BoxCollisions = 0;
		// Images imported from `RobloxAssets`, the slots now drawing them, and
		// slots naming a Roblox image that was missing or unreadable.
		size_t Textures = 0;
		size_t TextureSlots = 0;
		size_t TextureSlotsMissing = 0;
		// Images that script sources name, imported so that a script can show them.
		size_t ScriptImages = 0;
		// Materials made in ReplicatedStorage's `PartMaterials` folder, one for
		// each distinct set of maps, and the parts wearing one.
		size_t Materials = 0;
		size_t MaterialParts = 0;
		// Human-readable import notes.
		std::vector<std::string> Notes;
	};

	// Wall-clock seconds for each phase of `PortRobloxPlace`.
	struct RobloxPortTimings {
		double Read = 0.0;
		double Analyze = 0.0;
		double Import = 0.0;
		double Export = 0.0;
		double Validate = 0.0;
		// Process peak resident memory in MiB at the end of each phase, so a
		// rise between two entries belongs to the later phase.
		double PeakAfterRead = 0.0;
		double PeakAfterAnalyze = 0.0;
		double PeakAfterImport = 0.0;
		double PeakAfterExport = 0.0;
		double PeakAfterValidate = 0.0;
	};

	// Analysis and import output from porting a place into a world document.
	struct RobloxWorldPortResult {
		// Where the time went.
		RobloxPortTimings Timings;
		// Compatibility analysis completed before writing the destination.
		RobloxImportAnalysis Analysis;
		// Result of creating the destination edit world.
		RobloxImportResult Import;
		// Rojo `$path` entries that named nothing on disk. Only filled by a
		// Rojo sync; reported apart from the notes because each one is a part
		// of the project that did not arrive.
		std::vector<std::string> MissingPaths;
	};

	// One recovered script's eligibility for a generated Rojo project.
	//
	// A ready subject has a source path relative to the project root. An invalid
	// subject stays visible with the exact hierarchy rule that refused it.
	struct RobloxRojoSubject {
		// Source instance path used as the Rojo subject identifier.
		std::string InstancePath;
		// Roblox class name used to select the generated Rojo rule.
		std::string ClassName;
		// Path relative to the generated Rojo project.
		std::filesystem::path SourcePath;
		// Whether this record passed its validation rules.
		bool Valid = false;
		// Reason this operation produced its reported state.
		std::string Reason;
	};

	// What creating a Rojo project wrote and what it deliberately left embedded.
	struct RobloxRojoSetupResult {
		// Written Rojo project manifest path.
		std::filesystem::path ProjectFile;
		// Number of eligible scripts written beside the project file.
		size_t ScriptsWritten = 0;
		// Every recovered script and its Rojo eligibility result.
		std::vector<RobloxRojoSubject> Subjects;
	};

	// Compares every decoded instance and property with the current ECS class
	// table. Registers the engine classes it needs, and may run inside a
	// background task. When `progress` asks it to stop, what it returns covers
	// only part of the place, so the caller throws it away.
	RobloxImportAnalysis AnalyzeRobloxImport(
		const engine::bake::RobloxModel &model,
		const RobloxClassMappings &classMappings = {},
		const RobloxProgress &progress = {}
	);

	// Groups repeated references by their stable Roblox id or URI and applies
	// any choices loaded from configuration.
	std::vector<RobloxAssetChoice>
	RobloxAssetChoices(const engine::bake::RobloxModel &model, const RobloxAssetMappings &mappings);

	// Says which recovered scripts a Rojo project can hold, before any file is
	// written. A script is ready anywhere under a service, inside any instance,
	// another script included.
	//
	// One is refused, with every script inside it, when Rojo could not find it
	// again: it or something above it shares name and class with a sibling, two
	// described siblings need one name on disk, a name cannot be a file name
	// everywhere, or the source is not UTF-8.
	std::vector<RobloxRojoSubject> RobloxRojoSubjects(const engine::bake::RobloxModel &model);

	// Creates a new Rojo project containing every valid recovered script.
	//
	// What holds a script becomes a node of the project document with its
	// `$className`, down to the outermost script, whose node has a `$path`. A
	// script that holds scripts is a folder with an `init` file, and what is
	// inside it is folders on disk, whose class an `init.meta.json` keeps.
	// `Disabled` and a `RunContext` other than `Legacy` go into the script's
	// `.meta.json`. No other property, attribute or tag is written.
	//
	// The project describes scripts and their containers only, and tells Rojo
	// so: a live `rojo serve` into the place deletes nothing else. `rojo build`
	// alone makes a place of just the scripts and bare containers. Rojo reads
	// every line end as LF.
	//
	// The destination must not exist, so setup can never overwrite an author's work.
	// Files are staged beside it and renamed into place only after every write
	// succeeds.
	bool SetupRobloxRojoProject(
		const engine::bake::RobloxModel &model,
		const std::filesystem::path &destination,
		std::string_view projectName,
		RobloxRojoSetupResult &out,
		std::string &error
	);

	// Builds a decoded place into one edit-mode world. Matching service roots
	// are reused, missing classes use the selected engine class or a Folder
	// fallback, script source is staged in the world's source cache, and selected
	// asset URIs are rewritten before values cross into ECS storage. The result
	// groups every fallback class and skipped property by its source spelling.
	// The calling thread must own `store`; it need not be the main one.
	bool ImportRobloxPlace(
		engine::ecs::Store &store,
		const engine::bake::RobloxModel &model,
		const RobloxAssetMappings &assetMappings,
		const RobloxClassMappings &classMappings,
		RobloxImportResult &out,
		std::string &error,
		const RobloxImportOptions &options = {}
	);

	// Converts one Roblox place through the same analysis and import path as
	// the widget, then writes a standalone world document. A `.json` source is
	// a Rojo project: it is synced into a fresh world, its scripts are linted
	// the same way, and the world is written and checked the same way.
	bool PortRobloxPlace(
		const std::filesystem::path &source,
		const std::filesystem::path &destination,
		const RobloxAssetMappings &assetMappings,
		const RobloxClassMappings &classMappings,
		RobloxWorldPortResult &out,
		std::string &error,
		const RobloxImportOptions &options = {}
	);

	// A plain-text port report: totals, then missing classes, approximations,
	// property gaps, lost values, terrain and script findings, each section
	// cut to `rows` lines with a count of what was left out.
	std::string FormatRobloxPortReport(const RobloxWorldPortResult &report, size_t rows);

	// Syncs a Rojo project into `store` through the Roblox translator: the
	// options' base place (if any) is imported first, the project is synced
	// on top reusing its service roots, and every staged script is linted.
	// `out.Analysis` describes the base place; `out.Import` counts both.
	bool ImportRobloxRojoProject(
		engine::ecs::Store &store,
		const std::filesystem::path &project,
		const RobloxImportOptions &options,
		RobloxWorldPortResult &out,
		std::string &error
	);

	// Asset choices are editor preferences, not part of the imported world.
	// Missing configuration is a successful empty mapping.
	bool LoadRobloxAssetMappings(RobloxAssetMappings &out, std::string &error);
	// Persists author-selected Roblox asset replacements to the studio mapping file.
	bool SaveRobloxAssetMappings(const RobloxAssetMappings &mappings, std::string &error);
	// Loads persisted Roblox-to-engine class replacement choices.
	bool LoadRobloxClassMappings(RobloxClassMappings &out, std::string &error);
	// Persists Roblox-to-engine class replacement choices for later imports.
	bool SaveRobloxClassMappings(const RobloxClassMappings &mappings, std::string &error);

	// One surface of Roblox terrain as a triangle mesh, in studs. Every
	// vertex carries the material of the voxel face it belongs to.
	struct RobloxTerrainSurface {
		std::vector<engine::core::Vector3> Positions;
		std::vector<engine::core::Vector3> Normals;
		std::vector<uint8_t> Materials;
		std::vector<uint32_t> Indices;
		engine::core::Vector3 Minimum;
		engine::core::Vector3 Maximum;
	};

	// Decoded terrain as two surfaces: the solid ground and the water.
	struct RobloxTerrainMesh {
		// Faces of solid voxels that touch air or water.
		RobloxTerrainSurface Solid;
		// Faces of water voxels that touch air.
		RobloxTerrainSurface Water;
		size_t Chunks = 0;
		size_t SolidVoxels = 0;
		size_t UnknownMaterialVoxels = 0;
	};

	// Decodes `Terrain.SmoothGrid` into surface meshes. A voxel at least half
	// full is solid. Only faces between a voxel and a different kind of
	// neighbour are kept, across chunk edges too, and coplanar faces of one
	// material merge into rectangles. Fails on a malformed buffer; `out` is
	// untouched then.
	bool BuildRobloxTerrainMesh(std::string_view bytes, RobloxTerrainMesh &out, std::string &error);

	// Roblox's name for a terrain material id, such as `Grass` or `Water`.
	std::string_view RobloxTerrainMaterialName(uint8_t material);

	// A terrain material's colour: the place's `Terrain.MaterialColors` entry
	// when it set one, otherwise Roblox's default.
	engine::core::Color3 RobloxTerrainMaterialColor(uint8_t material, std::string_view materialColors);

	// Scans recovered scripts for services, classes, enums and asset requires
	// this engine cannot provide. Services are checked against a fresh world.
	std::vector<RobloxScriptFinding> LintRobloxScripts(const engine::bake::RobloxModel &model);

	// Returns the stable display name for a decoded Roblox asset kind.
	const char *Describe(engine::bake::RobloxAssetKind kind);
}
