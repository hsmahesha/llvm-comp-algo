# llvm-comp-algo

**Prepare for compiler engineering interviews by learning and practicing the
core compiler algorithms, implemented on top of LLVM.**

This repository is meant for preparing for compiler engineer interviews. It
covers the fundamentals that interviews ask about, rather than advanced
variants: depth-first orderings, dominators, SSA construction, dataflow
analyses, and more.

All the groundwork is already in place: the build, the pass plugin, the
LLVM plumbing, and the tests. You only need to study an algorithm and
understand it, then delete the code inside its implementation function and
write it again yourself. The tests tell you whether your version is right.

Each algorithm is

- **explained** in plain words in its source file: the idea, why compilers
  need it, a worked example traced by hand, and how the code works;
- **implemented simply**, as a readable pass using LLVM's real
  infrastructure (IR, CFG, pass manager), not a toy IR;
- **interview-ready**: each explanation ends with INTERVIEW NOTES, listing
  the key facts, the questions typically asked with short answers, and
  common mistakes;
- **tested** with small, hand-checked LLVM IR examples, and where LLVM
  has its own version of the algorithm, cross-checked against it.

The code favors clarity over cleverness. When a simpler technique exists, it
is the one used here, and any non-obvious line has a comment saying why.

## Algorithms

The algorithms are organized in **layers**, like a compiler textbook read in
order: each layer is built only from the layers before it. Reading the
layers in order shows what depends on what, and why: for example, the
dominator tree (layer 0) leads to SSA (layer 0), which makes dead code
elimination simple (layer 1).

The layer also tells you how hard a problem is compared with the others.
Simple dead code elimination (layer 1) only needs def-use chains: delete
what nobody uses. Sparse conditional constant propagation (layer 3) needs a
lattice of values, two worklists and reasoning about which branches can be
taken, so it comes later.

Within a layer, **analyses** compute facts about the IR and print them;
**transforms** change the IR. Everything so far is written on LLVM IR and
lives in [`llvm/`](llvm); an `mlir/` track may follow.

### Roadmap

| Layer | Theme | Analyses | Transforms | Builds on | Status |
|---|---|---|---|---|---|
| 0 | Foundations | DFS orderings, edge classification, SCCs, dominators, dominator tree, dominance frontiers, def-use chains, SSA dominance check | SSA construction, critical edge splitting | the CFG | done |
| 1 | Essentials | natural loops, post-dominators | simple SSA dead code elimination, simple SSA constant propagation, CFG cleanup (Clean) | dominator tree and back edges (loops), dominators on the reverse CFG (post-dominators), def-use chains (DCE, constant propagation) | done |
| 2 | Dataflow | dataflow framework (gen/kill bitvectors): liveness, reaching definitions (def-use without SSA), available expressions, very busy expressions | | DFS orders (solver order), SSA values and promotable allocas (facts) | done |
| 3 | Sparse | control dependence, value ranges (intervals, widening and narrowing) | aggressive DCE, sparse conditional constant propagation (SCCP), range-check folding, jump threading | post-dominators and dominance frontiers on the reverse CFG (control dependence), def-use chains (sparse worklists), liveness and constant propagation (what the optimistic versions improve on) | done |
| 4 | Redundancy | | local value numbering, dominator-based value numbering (GVN), partial redundancy elimination (lazy code motion); optionally optimistic GVN by partitioning; rank-based reassociation, peephole rewriting | dominator tree (scoped value numbering), available and very busy expressions and critical edge splitting (PRE), SCCP's optimism (partitioning GVN) | done |
| 5 | Loops | induction variables as a mini-SCEV (affine recurrences, simple trip counts) | canonical loop form (preheader, single latch, dedicated exits), loop rotation, loop-invariant code motion (LICM), strength reduction with linear function test replacement | natural loops and preheaders, critical edge splitting, SCCs (induction variables), PRE (what LICM adds to it) | done |
| 6 | Interprocedural | points-to analysis (Andersen inclusion, Steensgaard unification), alias queries | inlining (later: call graph analysis, function attribute inference) | SCCs (call graph recursion groups, bottom-up order), SCCP (what inlining enables) | done |
| 7 | Dependence | dependence analysis from first principles (flow, anti and output dependences, loop-carried vs loop-independent, distance and direction vectors, ZIV, strong SIV and GCD tests) | loop interchange (tiling explained as strip-mining plus interchange), loop distribution and fusion, loop unrolling | induction variables (affine subscripts, trip counts), SCCs (distribution), natural loops and preheaders | done |
| 8 | Vectorization | | loop vectorization (fixed vector factor 4, reductions, scalar epilogue), SLP vectorization (straight-line code, adjacent stores as seeds) | dependence analysis (legality), loop unrolling (the intuition) | done |
| 9 | Unimodular | iteration spaces as integer polyhedra (affine constraints, Fourier-Motzkin bounds, dependence vectors) | unimodular transformations from a matrix (interchange, reversal, skewing), wavefront | dependence analysis (distance vectors), induction variables (affine bounds), loop interchange (the special case) | done |

Further out: backend topics, starting with leaving SSA (out-of-SSA), and an
MLIR track. Each layer below gets its own table once its first algorithm
lands.

### Layer 0: Foundations

Graph traversals, dominance and SSA: the groundwork that almost every
later analysis and optimization uses.

| Algorithm | Kind | Pass | Concepts | Source |
|---|---|---|---|---|
| DFS orderings | analysis | `print<dfs-order>` | preorder, postorder, reverse postorder (RPO), reachability | [DFSOrder.h](llvm/include/CompAlgo/Foundations/Analysis/DFSOrder.h) |
| Edge classification | analysis | `print<edge-classification>` | DFS tree; tree, back, forward and cross edges; back edges and loops | [EdgeClassification.h](llvm/include/CompAlgo/Foundations/Analysis/EdgeClassification.h) |
| Strongly connected components (Tarjan) | analysis | `print<scc>` | reachability, SCCs, condensation DAG, lowlink, reverse topological order | [SCC.h](llvm/include/CompAlgo/Foundations/Analysis/SCC.h) |
| Dominators, part 1: iterative dataflow | analysis | `print<dom-iterative>` | dominance, idom, dominator tree, dataflow equations, fixed-point iteration | [DominatorsIterative.h](llvm/include/CompAlgo/Foundations/Analysis/DominatorsIterative.h) |
| Dominators, part 2: Cooper-Harvey-Kennedy | analysis | `print<dom-chk>` | idom as a tree, intersection by walking up the tree, RPO numbering | [DominatorsCHK.h](llvm/include/CompAlgo/Foundations/Analysis/DominatorsCHK.h) |
| Dominators, part 3: the dominator tree | analysis | `print<dom-tree>` | children and levels from idoms, O(1) dominance by DFS intervals, nearest common dominator | [DomTree.h](llvm/include/CompAlgo/Foundations/Analysis/DomTree.h) |
| Dominance frontiers, part 1: Cytron et al. | analysis | `print<df-cytron>` | dominance frontier, why phis go there, DF_local and DF_up, bottom-up dominator tree walk | [DominanceFrontierCytron.h](llvm/include/CompAlgo/Foundations/Analysis/DominanceFrontierCytron.h) |
| Dominance frontiers, part 2: Cooper-Harvey-Kennedy | analysis | `print<df-chk>` | join points, walking up from each predecessor to the idom | [DominanceFrontierCHK.h](llvm/include/CompAlgo/Foundations/Analysis/DominanceFrontierCHK.h) |
| SSA construction (our mem2reg) | transform | `ssa-construction`<br>`ssa-construction-minimal` | SSA and phis, promotable allocas, iterated dominance frontier (DF+), minimal vs pruned SSA, liveness, renaming along the dominator tree | [SSAConstruction.h](llvm/include/CompAlgo/Foundations/Transforms/SSAConstruction.h) |
| SSA def-use chains | analysis | `print<def-use>` | use-def vs def-use, why SSA makes them linear, Value/User/Use, use lists, RAUW, phi uses on incoming edges | [DefUse.h](llvm/include/CompAlgo/Foundations/Analysis/DefUse.h) |
| SSA dominance check | analysis | `print<ssa-dominance>` | strict SSA, every def dominates its uses, phi uses at the end of incoming blocks, same-block order, unreachable code, what the IR verifier checks | [SSADominance.h](llvm/include/CompAlgo/Foundations/Analysis/SSADominance.h) |
| Critical edge splitting | transform | `split-critical-edges` | critical edges, placing code on an edge, the lost-copy problem, updating phis, multi-edges, effect on dominators | [CriticalEdgeSplitting.h](llvm/include/CompAlgo/Foundations/Transforms/CriticalEdgeSplitting.h) |

### Layer 1: Essentials

Loops, post-dominators and the first SSA cleanups: the tools most
optimizations reach for, built directly on layer 0.

| Algorithm | Kind | Pass | Concepts | Source |
|---|---|---|---|---|
| Natural loops | analysis | `print<natural-loops>` | back edges by dominance, loop body by a backward walk, loop nest and depth, latches, exits, preheaders, reducible vs irreducible CFGs | [NaturalLoops.h](llvm/include/CompAlgo/Essentials/Analysis/NaturalLoops.h) |
| Post-dominators | analysis | `print<post-dom>` | post-dominance, reverse CFG, virtual exit node, infinite loops and blocks that never exit, reusing dominator code through GraphTraits, single-entry single-exit regions | [PostDominators.h](llvm/include/CompAlgo/Essentials/Analysis/PostDominators.h) |
| Simple SSA dead code elimination | transform | `simple-dce` | dead instructions, side effects, why SSA makes DCE O(1) per value, worklist propagation, duplicate operands, limitations: dead cycles, dead branches, dead stores, mark-sweep and ADCE | [SimpleDCE.h](llvm/include/CompAlgo/Essentials/Transforms/SimpleDCE.h) |
| Simple SSA constant propagation | transform | `simple-const-prop` | constant folding vs propagation, phis of equal constants, RAUW, worklist without duplicates, limitations: loop-carried constants, never-taken branches, memory, identities, optimistic SCCP | [SimpleConstProp.h](llvm/include/CompAlgo/Essentials/Transforms/SimpleConstProp.h) |

### Layer 2: Dataflow

One solver for many analyses: the gen/kill bitvector dataflow framework and
its four classic clients, one for each combination of direction (forward or
backward) and meet (may or must). Optimizations that need more than gen/kill
bitvectors, such as aggressive DCE and SCCP, come in layer 3.

| Algorithm | Kind | Pass | Concepts | Source |
|---|---|---|---|---|
| Dataflow framework | analysis (no pass; used by the analyses below) | | facts, In/Out, gen/kill transfer, forward vs backward, may (union) vs must (intersection), boundary and initial values, lattices, monotonicity and termination, worklist order (RPO, postorder), MFP vs MOP, facts on edges for phis | [DataflowFramework.h](llvm/include/CompAlgo/Dataflow/Analysis/DataflowFramework.h) |
| Liveness | analysis | `print<liveness>` | live-in and live-out, upward-exposed uses, backward may problem, phi operands live-out of the incoming block, per-block dataflow vs per-value backward walk, register allocation | [Liveness.h](llvm/include/CompAlgo/Dataflow/Analysis/Liveness.h) |
| Reaching definitions | analysis | `print<reaching-defs>` | definitions and uses of non-SSA variables (promotable allocas), downward-exposed definitions, forward may problem, uninitialized entry definitions, use-def and def-use chains, several reaching definitions where SSA puts a phi, D x U chains vs SSA | [ReachingDefs.h](llvm/include/CompAlgo/Dataflow/Analysis/ReachingDefs.h) |
| Available expressions | analysis | `print<available-exprs>` | forward must problem, sets start full, fully redundant instructions (CSE), textbook vs SSA: no kill for arithmetic thanks to dominance, loads killed by stores, why not on -O0 IR (value numbering), redundancy without dominance, limitations: commutativity, PRE, store-to-load forwarding | [AvailableExprs.h](llvm/include/CompAlgo/Dataflow/Analysis/AvailableExprs.h) |
| Very busy expressions | analysis | `print<very-busy-exprs>` | backward must problem, anticipated expressions, upward-exposed expressions, code hoisting and why it is legal, SSA needs the kill again going backward (operand definitions, phis), anticipation in PRE, loops and the zero-trip path, infinite loops | [VeryBusyExprs.h](llvm/include/CompAlgo/Dataflow/Analysis/VeryBusyExprs.h) |

### Layer 3: Sparse

Optimistic optimization on SSA: assume code is dead, or values constant,
until proven otherwise, and propagate along def-use chains instead of
solving bitvectors per block. Control dependence comes first, as the
prerequisite of aggressive DCE.

| Algorithm | Kind | Pass | Concepts | Source |
|---|---|---|---|---|
| Control dependence | analysis | `print<control-dependence>` | branches that decide whether a block runs, post-dominance, reverse dominance frontier (reusing layer 0 and 1 code), the Ferrante-Ottenstein-Warren edge walk, non-transitivity, loops controlling themselves, not a dataflow problem, infinite loops, uses: ADCE, if-conversion, PDG, GPU divergence | [ControlDependence.h](llvm/include/CompAlgo/Sparse/Analysis/ControlDependence.h) |
| Aggressive dead code elimination (ADCE) | transform | `aggressive-dce` | pessimistic vs optimistic, mark and sweep, roots, strong liveness vs liveness (why not gen/kill), control dependence keeps useful branches, live phis keep their incoming edges, dead branches to a successor, forward progress and `mustprogress`, infinite loops, dead cycles and dead branches removed | [ADCE.h](llvm/include/CompAlgo/Sparse/Transforms/ADCE.h) |
| Sparse conditional constant propagation (SCCP) | transform | `sparse-cond-const-prop` | three-level lattice and meet, optimistic vs pessimistic, executable edges, two worklists (CFG and SSA), phis meet only executable edges, why both at once beats separate passes, why not gen/kill, folding branches and deleting never-executed blocks, limitations: undef, identities, memory, ranges, ipsccp | [SCCP.h](llvm/include/CompAlgo/Sparse/Transforms/SCCP.h) |

### Layer 4: Redundancy

Finding computations that repeat an earlier one, and reusing the earlier
result: first inside a block, then over the dominator tree, then partial
redundancies with lazy code motion.

| Algorithm | Kind | Pass | Concepts | Source |
|---|---|---|---|---|
| Local value numbering | transform | `local-value-numbering` | value numbers and leaders, hashing expressions, commutativity and swapped compares, chains, constant folding and integer identities, why not for floats, poison flags (andIRFlags), loads and store-to-load forwarding without alias analysis, vs available expressions, EarlyCSE and InstSimplify | [LocalValueNumbering.h](llvm/include/CompAlgo/Redundancy/Transforms/LocalValueNumbering.h) |
| Dominator-based value numbering | transform | `dom-value-numbering` | preorder walk of the dominator tree, scoped hash table with an undo log, why a leader must dominate, meaningless and redundant phis, pessimistic loop phis (vs optimistic GVN), why dominance is not enough for memory (straight-edge rule), what is left for PRE, EarlyCSE | [DominatorValueNumbering.h](llvm/include/CompAlgo/Redundancy/Transforms/DominatorValueNumbering.h) |
| PRE by lazy code motion | transform | `lazy-code-motion` | partial redundancy, safety as anticipation (very busy), Earliest and Later equations on edges, Later on the layer 2 framework with EdgeGen, busy vs lazy placement, critical edge splitting, temporaries then SSA construction (layer 0) for the phis, poison flags across copies, do-while vs while loops (vs LICM), definite-assignment self-check | [LazyCodeMotion.h](llvm/include/CompAlgo/Redundancy/Transforms/LazyCodeMotion.h) |
| Optimistic GVN by partitioning | transform | `partition-value-numbering` | pessimistic vs optimistic (as in SCCP), congruence classes, partition refinement to the coarsest consistent partition, phis keyed by block, loop counters proved equal, dominating leaders, O(n^2) rescan vs Hopcroft O(n log n), structural limits (no folding or identities) vs hashing, NewGVN | [PartitionValueNumbering.h](llvm/include/CompAlgo/Redundancy/Transforms/PartitionValueNumbering.h) |

### Layer 5: Loops

Classic loop optimizations on natural loops: moving invariant code out,
describing induction variables, and making them cheaper.

| Algorithm | Kind | Pass | Concepts | Source |
|---|---|---|---|---|
| Canonical loop form | transform | `canonicalize-loops` | what loop passes assume (preheader, single latch, dedicated exits) and why, one operation for all three (a block on some edges into a block, phis split), critical edge splitting as its smallest case, recomputing the loops after each change | [LoopSimplify.h](llvm/include/CompAlgo/Loops/Transforms/LoopSimplify.h) |
| Loop rotation | transform | `rotate-loops` | top-tested to guarded bottom-tested loops (`while` to `if` + `do-while`), why (hoisting without speculation, one branch per iteration, back-edge-taken count), copying the header into the guard, repairing SSA with phis where the two definitions meet | [LoopRotation.h](llvm/include/CompAlgo/Loops/Transforms/LoopRotation.h) |
| Loop-invariant code motion | transform | `loop-invariant-code-motion` | hoisting vs sinking and when each applies, invariance on SSA, one reverse-postorder sweep for chains, speculation: cannot trap vs guaranteed to execute (dominates every exit), while vs do-while, LICM vs PRE, loads without alias analysis, making a preheader, canonical loop form and LCSSA, inner loops first, why hoisting keeps poison flags, sinking values used only after the loop into its exit (why the block must dominate the exit, why not loads or exit phis) | [LICM.h](llvm/include/CompAlgo/Loops/Transforms/LICM.h) |
| Induction variables (mini-SCEV) | analysis | `print<induction-vars>` | add recurrences {start,+,step}, basic IVs as SCCs of the SSA graph (Tarjan from layer 0), derived IVs by recurrence algebra, what full SCEV adds (nested recurrences, casts, wrap flags), backedge-taken count for simple exits, step-2 and overflow pitfalls, self-check against ScalarEvolution | [InductionVariables.h](llvm/include/CompAlgo/Loops/Analysis/InductionVariables.h) |
| Strength reduction and LFTR | transform | `strength-reduction` | multiply becomes an add carried in a new header phi, expanding linear expressions (vs SCEVExpander), why wraparound is harmless and poison flags are not, linear function test replacement, when LFTR is safe (odd step, or a constant count that cannot wrap), deleting the dead old IV, what OSR and loop-reduce add, self-check against ScalarEvolution | [StrengthReduction.h](llvm/include/CompAlgo/Loops/Transforms/StrengthReduction.h) |

### Layer 6: Interprocedural

Looking across calls: what pointers may point to in the whole program, and replacing a call with the body it calls.

| Algorithm | Kind | Pass | Concepts | Source |
|---|---|---|---|---|
| Points-to analysis | analysis | `print<points-to>` | alias analysis and why it needs the whole program, abstract objects (allocation sites), field-, flow- and context-insensitivity, AddrOf/Copy/Load/Store constraints, the outside world as one object (escape), Andersen's inclusion solving (cubic) vs Steensgaard's unification with union-find (almost linear) on the same constraints, module analyses read from function passes (`require<points-to>`, as GlobalsAA); used by layer 7 to tell arguments apart | [PointsTo.h](llvm/include/CompAlgo/Interprocedural/Analysis/PointsTo.h) |
| Inlining | transform | `simple-inline` | why inlining is an enabler (constant arguments, then layers 2 to 5), the mechanics step by step (split, clone, remap, returns to a phi, allocas to the entry block), size threshold as a pass parameter, single-use internal functions, alwaysinline and noinline, call graph SCCs as recursion groups, bottom-up order (the CGSCC idea), what LLVM's InlineFunction adds | [Inliner.h](llvm/include/CompAlgo/Interprocedural/Transforms/Inliner.h) |

### Layer 7: Dependence

When two memory accesses in loops touch the same element, and what that
forbids: the legality question behind every loop transformation.

| Algorithm | Kind | Pass | Concepts | Source |
|---|---|---|---|---|
| Dependence analysis | analysis | `print<dependence>` | flow, anti and output dependences, iteration vectors, distance and direction vectors, loop-carried vs loop-independent, subscripts as affine functions of iteration numbers (from the mini-SCEV), the dependence equation tested subscript by subscript, ZIV, strong SIV (with the trip count bound), weak-zero SIV, GCD test, splitting a leading `*` into `<` `=` `>`, aliasing (identified objects, confused dependences), checked against LLVM's DependenceAnalysis | [Dependences.h](llvm/include/CompAlgo/Dependence/Analysis/Dependences.h) |
| Loop interchange | transform | `interchange-loops` | row-major layout and stride 1 innermost, legality by swapping direction vector entries (the `(<, >)` example), a stride-counting profitability rule (vs LLVM's cache model), perfect rectangular nests, swapping what the loops count instead of moving them, while and do-while exit tests, tiling as strip-mining plus interchange (explained only) | [LoopInterchange.h](llvm/include/CompAlgo/Dependence/Transforms/LoopInterchange.h) |
| Loop distribution and fusion | transform | `distribute-loops`, `fuse-loops` | distribution: the dependence graph of loads and stores, its SCCs (layer 0) in topological order as separate loops, isolating recurrences for vectorization, values between statements (why scalar expansion is needed), cloning and chaining loop copies; fusion: same iterations from the mini-SCEV, fusion-preventing dependences (backward between the bodies) found by analyzing two loops as one, moving one body into the other; how each undoes the other | [DistributionFusion.h](llvm/include/CompAlgo/Dependence/Transforms/DistributionFusion.h) |
| Loop unrolling | transform | `unroll-loops` | why unroll (overhead, bigger blocks, the step before vectorization), always legal, copying header and body with every exit test kept, removing the tests a known trip count decides (factor divides the count: one straight body; small count: full unrolling, constants folded), remainder loops and runtime unrolling (explained only) | [Unrolling.h](llvm/include/CompAlgo/Dependence/Transforms/Unrolling.h) |

### Layer 8: Vectorization

Doing four iterations, or four statements, with one SIMD instruction.

| Algorithm | Kind | Pass | Concepts | Source |
|---|---|---|---|---|
| Loop vectorization | transform | `vectorize-loops` | widening by a fixed factor of 4, legality from dependences (distance at least 4, lexically forward vs backward), runtime alias checks (named), uniform vs per-lane values, splats, the IV as a vector, consecutive and uniform accesses (gathers, scatters and if-conversion named), integer add reductions with a vector phi and a horizontal reduce, why float reductions need fast-math, scans are not reductions, the original loop kept as the scalar epilogue | [LoopVectorizer.h](llvm/include/CompAlgo/Vectorization/Transforms/LoopVectorizer.h) |
| SLP vectorization | transform | `vectorize-slp` | superword-level parallelism in straight-line code, seeds of 4 consecutive stores (same row, offsets X + 0..3), the bottom-up tree of isomorphic bundles (vector instruction, consecutive load, constant, splat, gather), a simple cost (3 saved per vector node, 4 per gather), memory order when moving everything to the last store, full unrolling then SLP | [SLPVectorizer.h](llvm/include/CompAlgo/Vectorization/Transforms/SLPVectorizer.h) |

### Layer 9: Unimodular

Loop transformations as integer matrices acting on the iteration space.

| Algorithm | Kind | Pass | Concepts | Source |
|---|---|---|---|---|
| Iteration space | analysis | `print<iteration-space>` | a loop nest as the integer points of a polyhedron, affine constraints from IV starts and exit tests, lexicographic order, Fourier-Motzkin elimination back to loop bounds (max of lower, min of upper, ceil and floor), the real shadow and why it is harmless for loops, conditions on symbols, dependence vectors as the other half of the model | [IterationSpace.h](llvm/include/CompAlgo/Unimodular/Analysis/IterationSpace.h) |
| Unimodular transformation | transform | `unimodular-transform<1 0;1 1>` | a loop transformation as an integer matrix T on iteration vectors, why det = ±1 (integer inverse, Cramer's rule), interchange, reversal and skewing as elementary matrices and their products, Bareiss determinant, legality as T·d lexicographically positive (interval arithmetic for directions), new bounds by Fourier-Motzkin on C·T⁻¹, code generation with smax/smin and the old IVs as T⁻¹·y; skewing makes the (1, −1) interchange legal | [IntMatrix.h](llvm/include/CompAlgo/Unimodular/Analysis/IntMatrix.h), [UnimodularTransform.h](llvm/include/CompAlgo/Unimodular/Transforms/UnimodularTransform.h) |
| Wavefront | transform | `wavefront` | Lamport's hyperplane method: a time vector π with π·d ≥ 1 for every dependence, completed into a unimodular matrix with π as first row, so only the outer (time) loop carries dependences and the inner loops are parallel (marked with loop metadata); when not to (inner loop already parallel, no π = (1, …, 1)), and the price (varying trip counts, barriers, strided accesses) | [Wavefront.h](llvm/include/CompAlgo/Unimodular/Transforms/Wavefront.h) |

Transforms are run like any opt pass and their output is IR:

```sh
opt -load-pass-plugin=build/lib/CompAlgo.so -passes=ssa-construction -S my.ll
```

## How to study an algorithm

1. **Read** the algorithm's header, linked from the tables above (e.g.
   `llvm/include/CompAlgo/Foundations/Analysis/`). Its top comment teaches
   the algorithm; the code implements exactly that.
2. **Trace** its test, in the matching folder under `llvm/test/` (e.g.
   `llvm/test/Foundations/Analysis/`), by hand.
   Each test is a small function with the expected answer in its `CHECK`
   lines.
3. **Run** the pass on your own IR and compare with what you expected:
   ```sh
   opt -load-pass-plugin=build/lib/CompAlgo.so \
       -passes='print<dfs-order>' -disable-output my.ll
   ```
   To get IR from C: `clang -S -emit-llvm -O0 -Xclang -disable-O0-optnone
   my.c -o my.ll`.
4. **Practice**: delete the algorithm's body, write it again from the
   description, and run the tests. With an LLVM build that has assertions
   enabled, a wrong answer is also caught by the cross-check against LLVM's
   own implementation.

## Getting started

### Prerequisites

- An LLVM build from source, configured with `-DLLVM_ENABLE_ASSERTIONS=ON`
  (recommended, enables the cross-checks). Tested with LLVM 24 (`main`).
- CMake 3.20+, Ninja, and a C++17 compiler.

### Build and test

The project builds against an existing LLVM *build* directory; no install
is needed. Keep this project's build directory outside the repository, e.g.
next to it:

```sh
git clone https://github.com/hsmahesha/llvm-comp-algo.git
cmake -G Ninja -S llvm-comp-algo/llvm -B build \
  -DLLVM_DIR=<llvm-build>/lib/cmake/llvm \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
ninja -C build                    # builds build/lib/CompAlgo.so
ninja -C build check-compalgo     # runs all lit tests
```

To run a single test or directory, call `llvm-lit` from the LLVM build on a
source path (it does not rebuild, so run `ninja` first after C++ changes):

```sh
cd llvm-comp-algo/llvm/test/Foundations/Analysis
<llvm-build>/bin/llvm-lit -sv dfs-order.ll
```

lit looks for this project's build in `build/` next to the repository; use
`--param build_dir=<dir>` or `COMPALGO_BUILD_DIR` if it is elsewhere.

## How it fits together

All algorithms are compiled into **one pass plugin**, `CompAlgo.so`, which
an unmodified upstream `opt` loads with `-load-pass-plugin`. There are no
custom driver tools. As in upstream LLVM, algorithms come in two kinds:

- **Analysis**: computes facts about the IR and never changes it (DFS
  orders, dominators, loops, dataflow). It is an analysis pass, whose
  result other passes request, plus a **printer pass** `print<...>` that
  prints the result. Tests check the printed output. Upstream example:
  `DominatorTreeAnalysis` and `print<domtree>`.
- **Transform**: changes the IR (SSA construction, GVN, dead code
  elimination). It is a pass run by name, e.g. `-passes=compalgo-gvn`.
  Tests run it with `opt -S` and check the resulting IR.

Each layer is a folder (`Foundations`, ...) with `Analysis/` and
`Transforms/` inside it, repeated under `include/`, `lib/` and `test/`:

```
llvm/                                    everything built on LLVM IR (one CMake project)
  include/CompAlgo/<Layer>/Analysis/     analyses: algorithm + pass declarations, with the explanation
  include/CompAlgo/<Layer>/Transforms/   transforms: pass declarations, with the explanation
  lib/<Layer>/Analysis/                  analysis pass implementations
  lib/<Layer>/Transforms/                transform pass implementations
  lib/Passes.def                         list of every pass exposed to opt
  lib/Plugin.cpp                         plugin entry point; registers what Passes.def lists
  test/<Layer>/Analysis/                 lit/FileCheck tests, run through opt
  test/<Layer>/Transforms/
```


### Where the algorithm code lives

- **Generic graph algorithms** (usable on any graph with `llvm::GraphTraits`:
  CFG, inverse CFG, dominator tree, ...), e.g. DFS, SCC, dominators: written
  as a template in the header; the `.cpp` holds only the pass wrappers.
- **IR-specific algorithms** (meaningful only on LLVM IR), e.g. SSA
  construction and transformations: implementation in the `.cpp`; the header
  declares only the passes and their result types.

## Adding an algorithm

1. Decide its layer (the first one whose earlier layers provide all it
   needs) and whether it is an analysis or a transform. Put the header in
   `llvm/include/CompAlgo/<Layer>/Analysis/` or `.../Transforms/` and the
   source in the matching `llvm/lib/<Layer>/` folder. Both get the standard LLVM file
   header and license lines (copy an existing file).
2. The header's top comment teaches the algorithm: what it computes, why
   compilers need it, a worked example, how the code works, references.
3. Add the source to `llvm/lib/CMakeLists.txt` and register it in
   `llvm/lib/Passes.def`: an analysis as `FUNCTION_ANALYSIS` plus its
   `print<...>` printer as `FUNCTION_PASS`; a transform as `FUNCTION_PASS`.
4. Add tests under the matching `llvm/test/<Layer>/` folder covering the interesting
   shapes (loops, unreachable code, irreducible control flow, ...).
5. Add a row to the layer's table in this README.
6. Follow the [LLVM Coding Standards](https://llvm.org/docs/CodingStandards.html);
   run `clang-format` on changed C++ files.

## License

Apache License v2.0 with LLVM Exceptions, the same as LLVM. See
[LICENSE](LICENSE).
| Value ranges | analysis | `print<value-ranges>` | SCCP's lattice made of intervals, interval arithmetic with wrap-around, branch conditions refining uses (pi-nodes and e-SSA), why intervals need widening (infinite lattice height) and narrowing wins precision back, abstract interpretation | [ValueRanges.h](llvm/include/CompAlgo/Sparse/Analysis/ValueRanges.h) |
| Range-check folding | transform | `fold-range-checks` | bounds-check elimination from ranges, why SCCP cannot do it, LLVM's CorrelatedValuePropagation | [FoldRangeChecks.h](llvm/include/CompAlgo/Sparse/Transforms/FoldRangeChecks.h) |
| CFG cleanup | transform | `clean-cfg` | Cooper and Torczon's Clean: constant and redundant branches, empty blocks, combining blocks, hoisting branches, unreachable blocks; what phis add (no two entries for one predecessor with different values), why it undoes canonical loop form | [CleanCFG.h](llvm/include/CompAlgo/Essentials/Transforms/CleanCFG.h) |
| Jump threading | transform | `thread-jumps` | a branch decided along one incoming edge (phi constants, value ranges on the edge, a condition already tested), redirecting that edge past the block, blocks that only decide vs duplicating real code (LLVM), loop headers and irreducible loops | [JumpThreading.h](llvm/include/CompAlgo/Sparse/Transforms/JumpThreading.h) |
| Reassociation | transform | `reassociate-by-rank` | what value numbering misses ((a + b) + c vs (c + a) + b), expression trees of one associative operator, Briggs and Cooper's ranks (loop-invariant values first, for LICM), folding constants, why overflow flags go and floating point stays | [Reassociation.h](llvm/include/CompAlgo/Redundancy/Transforms/Reassociation.h) |
| Peephole rewriting | transform | `peephole` | InstCombine in miniature: identities, annihilators, constant folding, strength reduction by powers of two, canonical forms (constants right, x - c as x + -c), why sdiv by 2^k is not a shift, a worklist to a fixed point, LLVM's PatternMatch | [Peephole.h](llvm/include/CompAlgo/Redundancy/Transforms/Peephole.h) |
