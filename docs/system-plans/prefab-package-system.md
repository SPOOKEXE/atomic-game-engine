# Prefabs and packages

**Status: planned for v0.30, nothing built. Checked against 5c03d76bb on 2027-01-02: no `PrefabInstance`,
`PrefabService`, `PackageService`, package lock or member key exists, and `AssetKind` has no value for either.**

A prefab is a saved subtree whose members keep stable keys. Placing it makes ordinary instances plus a short list of
local changes. A package is a named, versioned set of prefabs, scripts and assets. Today a placed model is a copy and
forgets where it came from.

The simple case stays simple: turn a model into a prefab, place it several times, change one property, see one override.
Versions, dependencies and conflicts only show up for those who use them.

## What to build on

- `PrepareInstanceForest` and `RestoreInstanceForest` in `mono.engine/game/include/engine/game/Game.hpp`: Check
  off-world, then restore everything or nothing. This is the staging step.
- `WriteInstanceForestDocument`, `InstanceDocumentIdentity`, `InstanceDocumentExternalReference`,
  `WriteForestReference`: The one codec for items, properties and references, with outside references listed.
- `Store::CloneInstance`: Clone, once it knows about provenance.
- Asset manifest, `delivery::AssetClient`, CDN publisher: Carry packages as ordinary signed assets.
- Studio `CommandLog` and `EditStream`: Undo and team editing.

`ReadInstanceDocument` can leave part of a tree behind when it fails. Do not use it for prefabs.

Document ids count items inside one file only. They cannot name a member after an edit, so prefabs need keys of their
own. `DataScriptPackage` is another thing: one script with its assets for the data factory.

**Stale comment to mend on the way:** `mono.studio/include/studio/Commands.hpp:39-48` says undo of a delete gives
children handles that no id names. `mono.studio/src/Commands.cpp:838-843` and `1628-1636` store and rebind the id of
every tracked instance. The comment sends a reader to build what is there.

## Rules

1. The ECS owns every live fact. A cache may hold checked source documents, never live state.
2. One codec for instances. A prefab file adds keys and overrides round it.
3. Names cross files, processes and the wire. Entity ids, class numbers and `Name::Id` do not.
4. A content hash proves bytes. It is not the name an author uses.
5. A published version never changes. Other bytes under the same name and version are refused.
6. Running games load an exact lock. Nothing looks for "latest" at start or on joining.
7. An update is prepared away from the live tree and put in at one barrier. A failure leaves the old tree and lock.
8. Overrides are sparse. A save does not repeat what is inherited.
9. A cycle is refused with its whole path.
10. No second undo stack, selection, team protocol, script VM, asset store or delivery path.
11. Replication sends the ordinary instances. No client rebuilds the world from a package.
12. Import, diff and update never run a script.
13. Files are checked and bounded before the first instance is made or source mounted.

## Who owns what

`assets`: package records and manifest. `game`: prefab documents, lock, saving, placing. `scene`: the provenance
components. `script`: the services and `require`. `delivery`: fetching. Studio: authoring, diff, review. `assetc` and
the publisher: bake, without Studio. A lower layer gets a checked description, never an edge upward.

## Names

- **Package**: text chosen by its maker, like `org.atomic.examples.environment`.
- **Export**: `org.atomic.examples.environment:prefabs/OakTree`, also `variants/`, `scripts/`, `textures/`.
- **Member key**: given once, stored, kept through rename, move, reorder and new versions. Never worked out from a name
  or path. Copies get new keys. Local additions use `local.` and definition members `member.`. Missing, doubled or
  reused keys stop a publish. Authors see them only in diffs and errors.
- **Occurrence path**: `member.ChildHouse/member.FrontDoor`, so that two copies of one nested prefab stay apart.
- **Version and lock**: ranges may be given while authoring. The lock in the universe holds exact name, version,
  manifest hash, publisher key and every dependency, sorted. One package name has one version in a universe.
- **Workspace**: a local package is marked `workspace`, never as a version. Publishing needs a version and a clean bake.

## Files

The package manifest is an asset that maps each export to kind, hash, size and direct dependencies. Add
`AssetKind::Package` and `AssetKind::Prefab` at the end of the list. A variant is a prefab with a base.

```xml
<Prefab format="1" package="org.atomic.examples.environment" name="prefabs/OakTree">
  <Sources>...</Sources>
  <Item class="Model" key="member.Root" name="OakTree">
    <Item class="MeshPart" key="member.Trunk" name="Trunk">
      <Property name="MeshId" type="string">textures/TrunkMesh</Property>
    </Item>
  </Item>
</Prefab>
```

Properties name exports, not hashes or paths. The bake sorts everything, takes tool versions into the result, and reads
nothing outside the workspace. Same input and tools give the same hash. An unknown required class refuses at run time.
Studio may keep it for review.

## Live state

- The root has `scene::PrefabInstance`: package, export, version, definition hash, an `InstanceKey`, update policy,
  overrides, additions, removals. It is the truth. Its records need a place in the shared game codec, since a property
  cannot hold a list of typed records.
- Each member has `scene::PrefabMember`: root, key, path, and whether it is inherited, local or detached. It is rebuilt
  on load and never saved.
- Checked definitions are cached by hash within a byte cap. Nothing points into the cache after placing.

**Placing**: resolve the name by the lock, fetch and verify, parse to a bounded description, resolve nested prefabs and
cycles, build aside in a fixed order, apply definition, then variants from base to leaf, then overrides, mount sources
without running them, and parent the root at the barrier. Until that last step nothing can be seen. The given transform
moves only the root.

**Clone and paste** keep the source and the overrides, with a new `InstanceKey` and new local keys. Paste without the
package says so and offers to import it. It never quietly bakes a copy. **Detach** keeps the instances and drops the
link, in one undo step.

## Overrides

| Kind | Holds |
|---|---|
| Property | path, property, type, value or reference, and the source revision it was made against |
| Addition | a whole subtree with a `local.` key. A prefab inside keeps its own source |
| Removal | a mark that stops an update from bringing the member back. It covers the subtree |
| Move | member and new parent, inside the same root only |

A rename is a property override. A value equal to the inherited one is removed. An addition whose parent is gone is a
conflict, not a new root. Records are sorted and tidied once for each edit or load, never each frame.

## Nesting and variants

A variant has one base and a list of the same records. What a variant adds gets `member.` keys. Studio can turn chosen
overrides into a variant. First caps: 32 levels of nesting, 16 levels of variants, 256 direct dependencies, 65,536
members in one placed prefab. They protect, they are not a promise of speed.

Every package that is named must be a direct dependency. Unused ones are refused unless kept for dynamic lookup, which
needs a declared name prefix. Studio solves ranges, outside the live world and always with the same answer. The runtime
has no solver.

## References

| Target | Saved as |
|---|---|
| Same definition | member key |
| Inside a nested prefab | occurrence path |
| Another placed prefab in the file | that root's document id plus the path |
| Asset or script | qualified export |

A missing target names package, root and path. An optional reference may become nil. A required one stops the placing.

## Scripts

Sources mount under `package/NAME/VERSION/scripts/Growth.luau`. A relative `require` stays in its package. Today
`script/RequirePath.hpp` resolves only over the instance tree, so a qualified `require` is new, and it needs a declared
dependency. Editing an inherited script makes a local override or opens a workspace copy. Package scripts get no extra
rights.

```text
PrefabService:  Instantiate(name, parent?, transform?), IsPrefabInstance, GetSource, GetMemberKey, GetRoot, Detach
  Studio only:  CreateFromInstance, CreateVariant, GetOverrides, Apply, Revert, Update
PackageService: GetLockedVersion, CheckForUpdates, ResolveCandidate, ApplyCandidate, Publish (Studio only)
```

`Instantiate` runs where the world may be changed, and yields while content arrives. It never blocks a tick. What a
running script changes is run-time state, not an authored override.

## Saving, loading, replication

The universe saves the lock and trust choices. A world saves each root with its records. Saving twice gives the same
bytes, and opening a file makes no overrides. Scripts start only after every prefab is in place. Missing or untrusted
content fails the load with its name. Studio may open a recovery view that keeps the raw records.

Provenance does not replicate. An update reaches simulation in one tick and clients within the usual budgets.

## Updates

Nothing changes until an author accepts a new lock. A workspace package may show live previews in Studio only.

The comparison has three sides: the definition last applied, the new one, and the local records. Members match by key
only. A similar name may be suggested, never chosen.

- Clean: an upstream change that no local record touches.
- Shadowed: an upstream change under a local override. Shown, not blocking.
- Conflict: target gone or of another class, property of another type, parent of an addition gone, outside reference
  to a removed member. Each needs one recorded answer: keep on another target, accept upstream, keep as a local copy,
  clear an optional reference, or cancel all.

The plan of changes is built and checked aside, with its inverse. At the barrier the tree is swapped and outside
references are moved by path. The lock changes only after all roots did. One update is one undo step. In team editing a
changed source sends it back to review.

## Studio

Create Prefab, Create Variant, Open Source (an ordinary world), Apply, Revert, Detach, Select Root, Find Source Member,
Check for Update. Explorer and Properties mark what is inherited, overridden, added, removed or in conflict. A package
view shows the lock, who needs whom, versions, changes, trust and progress. Hidden panels compare nothing. Fetching and
baking can be cancelled and never hold a frame. A source under edit is locked by its name.

## Hostile input

All of it is untrusted: manifests, prefab files, downloads, team edits. Caps beside each parser: bytes, depth, elements,
exports, members, overrides, path length, source bytes, unpacked bytes and ratio, conflicts. Refuse paths and links that
leave the workspace, names that differ only by case or Unicode form, references out of a prefab, undeclared sources, and
bad signatures before parsing. Workspace content never slips into a release. Errors show names, never cache paths, keys
or private addresses. Fuzz the manifest, prefab, override, lock and reference parsers.

## Phases

- **1**: Keys, paths, names, lock types and prefab documents on the shared codec. Gate: Existing world and clipboard
  files stay the same byte for byte.
- **2**: Local prefabs: create, place, save, clone, paste, detach. Gate: References and scripts survive each step.
- **3**: Overrides, Explorer and Properties marks, undo, team edits. Gate: Each edit changes only its own record and
  rows.
- **4**: Nesting, variants, cycles, references across. Gate: The same prefab nested twice takes different overrides.
- **5**: Packages: workspace, lock, bake, publish, qualified `require`. Gate: A clean machine starts a locked game
  without the sources.
- **6**: Updates and conflicts. Gate: A failure forced at each step leaves the old world and lock. A success is one
  undo step.
- **7**: Script services, rights, progress, limits, fuzzing, guide. Gate: Server, client, Studio and headless builds
  pass without sources or renderer.

Phases 1 to 3 already serve a game that never publishes. Existing models stay as they are. Nothing is turned into a
prefab on opening a project.

[Placement graph](procedural-generation.md#part-b-placement-graph) places copies of models until phase 2, and prefabs after it.

## Open decisions

1. How a member key is made, and its letters.
2. Rules for case and Unicode in package names. Must be fixed before the first publish.
3. A file ending of its own for prefabs in a workspace, or plain XML.
4. The remaining caps, after measuring real projects.
5. Whether `InstanceKey` becomes an id for every saved instance. Only if another system needs it.
6. Whether game clients may read which prefab something came from. Off until a game needs it.
7. Two major versions of one package under aliases. The first build says no.
8. Updating prefabs in a running game. A policy of its own, never by accident.
9. Whether packages steer how downloads are bundled. Only if start-up traces show a gain.

## Not planned

- A marketplace, payment, ratings or ranking.
- Install scripts or native code in packages.
- More than one base for a variant.
- Conflicts settled by likeness of names.
- Changing published bytes, or looking for new versions at run time.
- Turning missing packages into plain instances without a word.
- A replacement for source control.
