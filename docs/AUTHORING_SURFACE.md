# Authoring Surface v0.5

`unifiedscript.authoring-surface/v0.5` is the versioned, engine-neutral contract
between the compiler pipeline and an authoring UI. It prevents a browser, a UE
editor panel, or an AI client from re-implementing Graph interpretation and
from accumulating sample-specific adapters.

## Inputs and output

`AuthoringSurfaceProjector` consumes two artifacts and source ownership from the
same successful analysis:

- Script Asset / Declaration IR v0.1 for asset paths, states, exposure policy,
  Visual signatures, and declaration identities;
- Graph v0.13 for expression dataflow, direct region ownership, structured
  control flow, source spans, and debug-target identities;
- declaration-to-owner asset identities from source analysis, passed as data
  without introducing a dependency on CSharp or Roslyn.

It emits one deterministic document containing all Script Assets and their
Visual functions. The Surface is a projection; it does not become another
program representation and it never executes code. HIR remains the executable
body contract, Graph remains the exact control/data projection, and C# remains
the canonical text.

## Shape

An `AuthoringSurfaceDocument` owns:

- compilation and semantic-configuration preconditions;
- `declarationOwners` records containing `declarationId` and `ownerAssetId`;
- `AuthoringAssetSurface` records with state declarations and functions;
- `AuthoringFunctionSurface` records with signature, root region, regions,
  complete Graph nodes, and compiler-owned edges;
- `AuthoringRegionSurface` records preserving function/block/if/then/else/loop
  hierarchy, direct action ownership, the real source block/node ID, exact
  direct-statement order, implicit regions, and an optional anchor;
- typed function-parameter records that publish a semantic type ID when the
  parameter participates in the projected graph;
- `AuthoringActionSurface` records for every Graph node with a compact title and
  expression summary, source span, Graph kind, category, region, optional
  probeable debug target, declaration references, edit capabilities, ports, and
  the normalized semantic properties required by structure-aware clients;
- `AuthoringPortSurface` records with direction, control/data kind, and known
  semantic type identity/display name;
- `AuthoringEdgeSurface` records preserving every Graph control and data edge;
- typed `AuthoringEditCapability` records that translate directly to an
  existing Semantic Patch operation.

Every action is owned by exactly one direct region. Every child region names a
matching parent. Every edit has a stable capability ID and a real expression
target ID. `AuthoringSurfaceJson` rejects dangling, duplicate, multiply owned,
or incompletely typed records before a UI sees them.

## Inherited declarations and compatibility

A state or Visual function keeps its declaration ID when projected into a
derived asset. Source analysis resolves its owner from the declaring symbol
and the owner's actual asset ID, including partial types and explicit ClassId
values. Each supplied owner must exist and contain that declaration. A shared
declaration in v0.5 requires explicit ownership; array order, projected qualified
names and type-span containment are not ownership evidence.

Shared state projections may have different effective defaults. Their remaining
declaration contract, exposure and source span must agree. Shared function
projections may differ in qualified name; the signature and complete graph
must agree. Duplicate declaration IDs within an asset and state/function ID
collisions remain invalid.

Declaration editing uses the source owner's contract, including the owner's
effective default as the patch precondition. A derived row continues to display
its own effective default. Semantic navigation resolves shared declarations and
their graph descendants through owner rows. Runtime invocation still uses the
explicitly selected receiver asset, which can be a derived class.

Readers also accept v0.4 and preserve that version on serialization. A unique
legacy declaration can resolve to its only containing asset. Shared legacy
state without an explicit owner remains displayable but has no editable source
owner. Legacy duplicate functions remain invalid. This Surface version change
does not change the Declaration IR or executable chunk formats.

## Full graph projection and presentation compaction

The projector publishes every Graph node and edge. Entry, executable steps,
decisions, loops, calls, transfers, values, identifiers, literals, and
operators therefore retain their exact compiler-owned endpoints. A UI can show
the complete Blueprint-style graph or compact pure dataflow into an owning
action summary without losing the underlying pins and wires.

If and loop anchors become region headers. Their child regions become named
lanes such as `TRUE`, `FALSE`, `INITIALIZE`, `BODY`, `INCREMENT`, and `CLEANUP`.
Nested regions remain nested; the UI does not infer this hierarchy from edges
or screen coordinates.

Every edge must resolve an output port and an input port with the same
control/data kind. Known data types must agree, and a data input may have only
one owner. The strict reader rejects dangling endpoints, wrong directions,
kind/type mismatches, and duplicate data inputs before rendering.

## Semantic edit capabilities

The Surface retains two inline editor capabilities:

- `replaceLiteral` includes the target expression ID, current/expected text,
  and source location;
- `changeOperator` includes the target expression ID, current operator,
  compatible options, result type ID, left/operand type ID, and optional right
  operand type ID.

The Workbench serializes those fields as Semantic Patch v0.27. The ordinary
Roslyn patch path still enforces operator families, type preconditions, source
identity, semantic configuration, localized syntax replacement, complete
reanalysis, and transactional CoreCLR reload. The Surface does not weaken or
duplicate those checks.

The protocol also defines `reconnectDataEdge` for one exact existing data input. The
operation carries the old edge ID, old and new endpoints, target port, and
semantic type as preconditions. Its first implementation copies only a stable
pure scalar expression through the existing safe expression-edit pipeline;
state reads, effects, incompatible types, stale edges, self-cycles, and scope or
dominance violations are rejected before source commit. `disconnectDataEdge`
replaces one exact connected input with the bounded scalar default for its
declared type instead of leaving invalid C# behind.

Authoring preview v0.2 now pairs this complete Surface context with a strict
semantic Graph diff. Slate and browser clients review typed stable-ID changes
and exact C# source together, so line movement, graph layout, and presentation
labels do not hide or manufacture executable changes. Three-way merge is
conservative at the Visual-function boundary; see
[SEMANTIC_DIFF_AND_MERGE.md](SEMANTIC_DIFF_AND_MERGE.md).

The Surface publishes enough structural preconditions for a client to author
whole statements without treating screen coordinates as semantics. The UE
client inserts locals, `if`, `while`, `do/while`, bounded `for`, nearest-region
`break`/`continue`, and typed `return` statements against a real source block
and exact sibling gap; Delete carries the same parent/sibling preconditions.
Switch-section regions expose their HIR body block as `sourceNodeId`, while case
labels remain visible actions outside the editable statement order. Every case
action also carries `sectionId` for the editable body and `switchSectionId` for
the exact semantic section targeted by relabel/move/delete operations. Reusing a
computed output emits one atomic patch-plan that first introduces a local
temporary and then reconnects the other expression to the produced local. The
temporary name includes the complete producer semantic-ID payload, so repeated
planning is byte-stable and distinct producers do not collide through a short
prefix. The host exposes that transaction at
`POST /api/authoring/semantic-patch-plan`.

AI tools wrap that same typed plan in
`unifiedscript.ai-semantic-patch-proposal/v0.1`. Browser and native Slate
clients review the server-produced semantic/C# diff, while the preview token
binds the proposal identity before the existing transaction and reload path can
commit it. See [AI_SEMANTIC_PROPOSALS.md](AI_SEMANTIC_PROPOSALS.md).

Semantic Patch v0.22 added a bounded `moveStatement` operation for control-wire
authoring. Dragging a node's single-path control output onto an occupied
single-path statement control input
moves the target after the source, either within one editable block or across
explicit function/then/else/loop/switch-section bodies. The payload carries
exact source/destination block identities and sibling gaps; the source applier
requires persistent identity, preserves the containing method's semantic IDs
and moved comments, rejects local use-before-declaration and non-terminal
transfers, recompiles the result, and validates the regenerated CFG. A
cross-region move is deliberately limited to variable declarations and
expression statements. Entire branches/loops/switches and return/break/continue
remain dedicated structured operations rather than arbitrary edges. See
[CONTROL_FLOW_RECONNECTION.md](archive/v1/CONTROL_FLOW_RECONNECTION.md).

Semantic Patch v0.23 completes the first switch-authoring transaction set. The
palette inserts a typed switch over an existing `int` parameter with `case 0`
and `default` break-only sections. Selecting a switch exposes ordered Case and
Default creation; selecting any case label exposes section-wide relabel, move
up/down, and safe deletion. Pattern text is converted into the versioned pattern
algebra for constants, declaration/type/var/discard, relational, logical,
negated, and parenthesized patterns. A guard may currently be `true`, `false`,
or an existing bool function parameter. Every operation carries exact switch,
section, label, and sibling preconditions; Slate never edits case text or graph
edges directly.

Semantic Patch v0.24 adds identity-safe same-block statement copy/paste. Slate
copies a compiler-owned statement identity rather than serializing transient
`UEdGraphNode` state, then pastes through the Workbench into an exact sibling
gap. The original statement and all of its nested nodes keep their `.usids`;
the copied subtree deliberately receives fresh IDs. A copied local declaration
gets a generated conflict-free name. Terminal transfers, directive-bearing
syntax, stale gaps, and cross-block copies are rejected. See
[SEMANTIC_COPY_PASTE.md](archive/v1/SEMANTIC_COPY_PASTE.md).

Semantic Patch v0.25 adds bounded Collapse Scope / Expand Scope transforms.
Collapse accepts two or more consecutive statement actions from one explicit
block and wraps them in a real C# lexical block. The new region receives a
fresh ID while every member keeps its identity. Selecting that nested BLOCK in
My Script exposes Expand Scope, which removes only the wrapper and returns the
members to the exact parent position. Scope/dataflow errors, stale ranges,
directives, and brace-owned comments fail before commit. See
[LEXICAL_SCOPE_TRANSFORMS.md](archive/v1/LEXICAL_SCOPE_TRANSFORMS.md).

Semantic Patch v0.26 extends clipboard authoring to a consecutive statement
range that can cross structured regions within the same method. The Surface
publishes the ordered source block and exact destination gap; the applier keeps
all original identities, assigns fresh identities to every copy, renames direct
copied locals and their bound references, and rejects external value references
that do not dominate the target gap. See
[SEMANTIC_COPY_PASTE.md](archive/v1/SEMANTIC_COPY_PASTE.md).

Semantic Patch v0.27 adds **Extract Function** for one consecutive selection in
an explicit block. The Slate client supplies only the selected semantic IDs,
exact block/sibling preconditions, containing method ID, and requested method
name. Roslyn derives graph-safe inputs and zero or one live result, emits a
private `[Visual]` method, migrates persistent identities, and rejects unsafe
control transfer, async boundaries, name conflicts, or multiple outputs. See
[CALLABLE_EXTRACTION.md](archive/v1/CALLABLE_EXTRACTION.md).

## HTTP and CLI delivery

`finare analyze ... --out <directory>` now writes
`<name>.surface.json` beside HIR, semantic, Graph, and Declaration artifacts.
The local authoring host publishes workspace v0.4, which contains Declaration
IR, Graph, Surface, canonical source, revision, bounded transaction history, and
CoreCLR generation from one committed snapshot. Browser and Slate clients send
the rendered baseline revision and a unique operation ID for every edit, Undo,
or Redo. History restores exact stabilized source/identity snapshots and
republishes every artifact under a new revision/generation. Its versioned
journal retains both stacks and operation replay IDs across editor/host restarts
and exposes stale-journal rejection to both clients. See
[AUTHORING_TRANSACTIONS.md](archive/v1/AUTHORING_TRANSACTIONS.md).

Workspace v0.4 also carries optional grouped-draft state. Browser and Slate can
begin one named group, stage declaration/semantic/plan edits against successive
draft Surfaces without publishing, then commit one runtime generation and one
Undo entry or cancel with no writes. History navigation, ordinary ungrouped
writes, and debug execution stay disabled until the group is resolved.

The Workbench consumes the Surface for asset/function navigation, cards,
regions, inspector editors, state-reference labels, source selection, AI
outline, and semantic breakpoints. Its checked-in fallback includes the same
Surface JSON. No sample class, function, state, or API call is encoded in
`app.js`.

## Unreal Engine adapter

The UE adapter consumes this contract rather than parsing C#, rebuilding Graph
regions, or owning Blueprint declarations. Its transient `UEdGraph` allocates
real execution/data pins and links directly from the Surface. Dragging a
compatible output onto an occupied data input submits a direct rewire or an
automatic shared-value patch plan to the Workbench. Alt-click submits a typed
default disconnection. A sequential control-pin drag inside one block submits a
statement move, including supported cross-region moves, while retaining the old
wire until the Workbench commits.
Right-click creates structured statement nodes, and
Delete removes only statement nodes with exact block/sibling preconditions. UE
keeps compiler-owned nodes and wires unchanged until the server commits;
success regenerates C#, Declaration IR, Graph, Surface, DLL, and PDB, then
reloads matching components. Rejection leaves the canvas unchanged.

One editor-module coordinator now exposes the same publication boundary to
ordinary C# edits, accepted Graph edits, and normal Play. Project Setup's
**Build & Reload** button and accepted Workbench publication both queue the
persistent dependency graph in `dailyEditor` mode. Overlapping requests merge
their reason and reload intent into at most one follow-up run. A compatible
receipt publishes managed assemblies/chunks and passes one `dailyBuild` reload
transaction to every exact Script Class asset represented by running or
stopped/editor components. Native/reflection/schema invalidation produces an
explicit `restartEditor` receipt before the reload coordinator is entered.

The same coordinator is an UE 5.8 `IPIEAuthorizer`. It retains and rejects the
first normal Play request while Build & Reload runs, then replays that exact
request once after the final compatible receipt. Failed or restart-required
results clear the pending request and leave Play blocked. Manual, Graph, and
Play completions therefore publish one shared `dailyBuild` result in Slate
diagnostics instead of maintaining three reload paths.

The node menu reads the loaded Script Asset's contract-generated API node
catalog, falling back to the checked-in API node catalog for the repository
demo. Readable properties and callable instance methods appear when the active Visual function
exposes a matching typed receiver and parameters. Selecting one emits a
structured `memberAccess` or `memberInvocation` initializer, so normal
compilation and semantic validation remain the final authority. The built-in
math entry can likewise create a typed binary-expression local from compatible
function parameters. Screen positions load from and save to the adjacent
`.usgraph` sidecar independently of program semantics.

M8.2 adds a docked native Palette over the same generated action set. Search
matches title, category, tooltip, stable action ID, and contract keywords;
Favorites and the eight most recently accepted actions rank ahead of ordinary
alphabetical results. The action set is rebuilt for the active Visual function,
available semantic types, reflected receiver/arguments, and selected editable
block. Function-level Event Entries remain discoverable without a block, while
statement actions do not. `Ctrl+Space` focuses search and Enter submits the top
match. Favorites/Recents are per-user editor preferences and are deliberately
absent from Surface and `.usgraph` schemas. See [NODE_PALETTE.md](archive/v1/NODE_PALETTE.md).

Source-backed Pin Authoring appears in Details for every connected data input.
Typed Set/Reset operations replace the exact semantic edge with a validated C#
value, while Promote to Local reuses the bounded temporary-extraction contract.
See [PIN_AUTHORING.md](archive/v1/PIN_AUTHORING.md).

The native canvas also materializes shareable `.usgraph` Comment Boxes and
typed wire Reroutes. Per-function pan/zoom and the clickable minimap remain
per-user editor state; `C`, `F`, and `Home` expose common Blueprint comment and
framing gestures. See [CANVAS_AUTHORING.md](archive/v1/CANVAS_AUTHORING.md).

Reflection v0.4 delegates appear under their generated Blueprint categories.
Selecting one is a
declaration-level operation rather than a statement insertion: the client posts
`addUnrealEventHandler` through declaration-patch v0.2, and Roslyn adds a
strongly typed `[Visual] [UnrealEvent(...)]` method to the active Script Asset.
The next compiler projection renders that method as a red `unrealEventEntry`
with one control continuation and typed delegate-payload outputs. Canonical UE
event path and source type are preserved in HIR metadata; generated C# endpoint
names are deliberately not used as semantic identity.

M8.3 moves API presentation and execution restrictions into API node catalog
v0.2. Slate now consumes generated titles, categories, tooltips, pin defaults,
deprecation, latent, thread and World-context policy. Required inputs without a
matching active-function value remain visible but unavailable with an exact
reason. Trailing Unreal defaults may be omitted and bind to the generated C#
overload. Latent and current void-statement actions remain discoverable with an
unavailable marker until their continuation/statement source transactions are
implemented; deprecation remains a warning rather than silently hiding an API.

`FFinareGraphPresentation` is a read-only display policy above that
contract. It keeps every Surface record addressable while folding connected
identifier/literal leaves into consumer labels, hiding unused data outputs,
renaming IR pins to author-facing labels, and deciding which complex actions
need a short summary. Full kind/category/source/type/semantic-ID diagnostics
remain available through tooltips and Details. Presentation compaction never
changes IDs, source spans, edit targets, ports, edges, or patch payloads.
M8.2 now renders short card subtitles and keeps the complete raw contract in
hover text plus an initially collapsed **Advanced Node Details** area, so
Pin Authoring stays visible without discarding compiler or generated API facts.
See [NODE_DETAILS.md](archive/v1/NODE_DETAILS.md).

The final M8.2 safety layer preflights every source-publishing transaction (and
each grouped draft stage) through a server-owned preview endpoint. The same
compiler preparation path returns exact C# before/after text and a SHA-256
candidate token. Native Slate presents a modal side-by-side Diff; Apply sends
that token to the ordinary commit endpoint, while Cancel performs no write.
Failures now render structured compiler/contract diagnostics with exact source
navigation and bounded recovery actions. A separate rollback receipt says
whether the transaction was rejected unchanged, restored after a persistence
failure, or failed to restore. See
[AUTHORING_DIAGNOSTICS.md](AUTHORING_DIAGNOSTICS.md).

For a concrete UE round trip, the checked-in Demo's `RewirePreview` function
contains two pure parameter expressions. Dragging the `*` output to the
`Declare incremented` value input now produces one shared local and connects
both declarations to it. `UEApiPreview` supplies a typed
`FinareComponent` receiver plus `left`/`right` parameters, so the
reflection palette can insert another generated-wrapper `Add` call, read a
reflected component property, or create a typed integer Add Expression and
publish the result immediately through the same compile/reload transaction.
`OnManagedSignal` demonstrates the reverse direction: its Event Entry receives
an `int` plus generation-safe object handle through native ABI v4, updates C#
state, and rebinds exactly once after reload.

M13.2D adds an all-matching-instance barrier to that publication path. Before
any component reloads, the editor preflights every running and stopped/editor
instance of the selected Script Asset. One incompatible declaration, lost
stable-ID override, ownership change, missing live artifact, or invalid
configuration returns the same actionable reload receipt and blocks the whole
batch. Compatible running instances then prepare their candidate by loading,
starting, and rebinding it while the stopped previous generation remains
recoverable; compatible stopped/editor instances prepare declaration state
without starting managed code. Only after every instance prepares does the
batch publish its candidate pointers. A late candidate failure aborts all
earlier candidates, restarts their retained generations, and restores native
state and overrides. Old contexts retire only after the complete batch commits;
the receipt exposes `batchPrepare`, `batchCommit`, `batchAbort`, and
`batchFinalize` rather than hiding a partial update behind one reload count.

M13.2E-1 makes the two authoring projections explicit without introducing a
second source of truth. Authoring workspace v0.5 builds `SourceText`, the Script
Asset declarations, Graph, and Surface from one `CSharpAuthoringSnapshot`; the
UE parser requires and retains that exact source text. The Script Asset editor
exposes a **Graph / C#** switch backed by an `SWidgetSwitcher`. Graph keeps the
native `SGraphEditor`, while a standalone `.surface.json` remains labelled as
non-canonical instead of silently reading a potentially different file.

M13.2E-2 turns the canonical C# projection into a restricted transaction
buffer. Editing changes only the Slate-owned buffer and marks it dirty; it does
not write the source file or optimistically replace Graph nodes. **Preview &
Apply** posts `unifiedscript.csharp-source-text-patch/v0.1` with the exact
logical source path, a SHA-256 digest of the loaded baseline text, and at most
512 Ki characters of candidate text. The request also carries the loaded
Workbench revision. The server rejects an unknown source, stale digest, stale
revision, no-op, compiler error, or external file conflict before publication.

Every accepted C# edit must first use `/api/authoring/preview/source-text`.
Preview fully analyzes the candidate, reconciles stable identities, regenerates
Graph/Surface, and presents the same stable-ID semantic Diff plus byte-exact
before/after text used by Graph authoring. The write endpoint
`/api/authoring/source-text` requires the returned preview token and commits the
immutable prepared candidate; sending edited JSON or a different transaction
context cannot change what was reviewed. Publication remains the existing
atomic source, `.usids`, artifacts, history, CoreCLR, and daily Build & Reload
path. **Revert** restores the loaded canonical text. Refresh, Graph mutation,
history navigation, and Surface switching are blocked while the C# buffer is
dirty so an unrelated workspace adoption cannot silently discard it.

M13.2E-3 closes the layout half of that transaction. `debug-serve` accepts an
explicit `--layout-out` path and parses the current `.usgraph` immediately
before preview. It synchronizes the confirmed candidate Graph in memory:
surviving stable IDs retain exact node placement, Graph-comment title, bounds,
membership, and surviving routing hints; removed nodes become recoverable
orphans; genuinely new nodes enter as `unplaced`. Semantically unchanged
layouts retain their byte-exact original formatting instead of being rewritten.

Preview v0.3 includes a required
`unifiedscript.csharp-graph-round-trip/v0.1` receipt with kept, introduced, and
retired semantic IDs; kept, added, and removed source comments; retained layout
and Graph-comment counts; and the new-unplaced-node count. If synchronization
changes the sidecar, its exact before/after JSON appears beside the C# diff. The
preview token binds the layout path, baseline SHA-256, and synchronized
candidate. `UAW1015` rejects a layout changed while the review modal was open,
and `UAW1016` rejects an invalid sidecar. Commit publishes source, `.usids`,
`.usgraph`, generated artifacts, history, and the CoreCLR generation through
one rollback-safe boundary. Slate checkpoints layout before preview and locks
Graph mutation while the request is active.
