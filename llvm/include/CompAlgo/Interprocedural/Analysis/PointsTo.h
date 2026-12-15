//===- PointsTo.h - Andersen and Steensgaard points-to analysis -*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// What can a pointer point to? Two classic whole-program answers: Andersen's
// (inclusion, precise, cubic) and Steensgaard's (unification, coarse, almost
// linear). Alias analysis is built on them: two pointers may alias when
// their points-to sets share an object.
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes='print<points-to>' \
//         -disable-output test.ll
//
// 1. WHY: ALIAS ANALYSIS
// ----------------------
// Most memory optimizations ask "can these two accesses touch the same
// memory?". GVN wants to forward a store to a load across another store,
// LICM to hoist a load past a store, dependence analysis (layer 7) to tell
// a[i] from b[i]. Inside one function, only *identified objects* (allocas,
// globals, noalias arguments) are known apart. Pointers that are arguments,
// loaded from memory or returned from calls need a look at the whole
// program: who calls the function, and with what.
//
// 2. ABSTRACT OBJECTS
// -------------------
// A program creates unboundedly many objects; the analysis names finitely
// many *abstract objects*, one per place that creates memory:
//
//   %a = alloca ...           the object %a (all its runs: one object)
//   @g = global ...           the object @g
//   %m = call ptr @malloc(..) the object %m (an allocation site: a call
//                             whose result is `noalias`)
//   external                  all memory created outside the module
//
// The points-to set of a pointer is the set of abstract objects it may
// point into. *Field-insensitive*: a pointer into the middle of an object
// (a GEP) points to the whole object; an object's contents are one set.
// *Flow-insensitive*: one set per pointer for the whole program, whatever
// the order of the instructions. *Context-insensitive*: one set per
// argument of a function, merging all its callers.
//
// 3. CONSTRAINTS
// --------------
// Each instruction gives a constraint between the sets, where pts(p) is p's
// points-to set and *o the contents of object o:
//
//   p = &o          AddrOf  pts(p) contains o       alloca, global, malloc
//   p = q           Copy    pts(p) >= pts(q)        GEP, cast, phi, select,
//                                                   argument passing, return
//   p = *q          Load    pts(p) >= *o for every o in pts(q)
//   *p = q          Store   *o >= pts(q) for every o in pts(p)
//
// Loads and stores are *complex* constraints: which sets they join depends
// on the sets themselves. Store i32 values are ignored: only pointers carry
// points-to facts.
//
// 4. THE OUTSIDE WORLD
// --------------------
// Code outside the module (calls to declarations, callers of an exported
// function) is modelled by one object, external, and a pointer to it, ext:
//
//   from outside: p = *ext   arguments of exported or address-taken
//                            functions, results of external calls, inttoptr
//   escapes:      *ext = p   arguments to external calls, pointers returned
//                            from exported functions, ptrtoint, exported
//                            globals
//   *external contains external itself, and external code can store any
//   pointer it reaches into any object it reaches: for o in *external,
//   *o and *external are equal.
//
// So an object whose address escapes ends up pointed to by everything that
// comes from outside. This is sound and very blunt: passing a pointer to
// printf or free makes it escape. (LLVM reads attributes like `captures`
// to do better.) Any instruction not handled is treated the same way: a
// pointer it produces comes from outside, a pointer it uses escapes.
//
// 5. ANDERSEN: INCLUSION
// ----------------------
// Treat every constraint as an inclusion and iterate to a fixed point: the
// smallest sets satisfying them all.
//
//   p = &x; q = &y; r = p; r = q     pts(p) = {x}, pts(q) = {y},
//                                    pts(r) = {x, y}
//
// The textbook solver keeps a graph with an edge q -> p per p >= q,
// propagates new objects along the edges with a worklist, and adds edges
// as loads and stores find new objects. That is O(n^3) in the worst case;
// real solvers collapse cycles of the graph (all their sets are equal) and
// handle millions of constraints. This one simply applies every constraint
// again until nothing changes.
//
// 6. STEENSGAARD: UNIFICATION
// ---------------------------
// Make every inclusion an equality: when r = p and r = q, p and q must now
// point to the same things. Locations are grouped in equivalence classes
// (union-find, the same as Hindley-Milner type inference), and each class
// points to at most one class:
//
//   p = &x   join(pointee(p), class of x)
//   p = q    join(pointee(p), pointee(q))
//   p = *q   join(pointee(p), pointee(pointee(q)))
//   *p = q   join(pointee(pointee(p)), pointee(q))
//
// join merges two classes, then their pointees, recursively. One pass over
// the constraints, each a few union-find operations: almost linear. The
// price: in the example above pts(p) = pts(q) = pts(r) = {x, y}. (The
// outside world falls out for free: *external = external is one join.)
//
//   Andersen  pts(p) = {x}       precise, iterates, O(n^3)
//   Steensg.  pts(p) = {x, y}    coarse, one pass, almost O(n)
//
// 7. USING IT
// -----------
// Two pointers may alias if their sets intersect; an empty set means the
// pointer is null or undefined, never dereferenced. Layer 7 asks this when
// two accesses have different bases. The result is a *module* analysis,
// and a function analysis can only read it if it was computed before
// (`require<points-to>`): LLVM's GlobalsAA works the same way, as function
// passes may not compute module analyses:
//
//   opt -passes='require<points-to>,function(print<dependence>)'
//
// Nor may they invalidate one, so the result lives until a pass *abandons*
// it explicitly (the inliner does). Meanwhile it must stay safe as function
// passes change the code: a pointer created since is unknown, and unknown
// pointers may alias anything. (A pointer deleted since could in theory
// have its address reused by a new one; LLVM's analyses guard against that
// with value handles, this one does not.)
//
// 8. LIMITATIONS
// --------------
//   * No fields, flows or contexts (section 2); each costs time or space,
//     and is how real analyses become precise.
//   * Indirect calls are external calls (a call graph built from the
//     points-to sets, on the fly, is the classic refinement).
//   * Pointers moved as integers (store a ptrtoint, load an integer) are
//     followed only through ptrtoint/inttoptr escaping.
//
// References:
//   * L. O. Andersen. Program Analysis and Specialization for the C
//     Programming Language. PhD thesis, DIKU, 1994.
//   * B. Steensgaard. Points-to Analysis in Almost Linear Time. POPL 1996.
//   * B. Hardekopf, C. Lin. The Ant and the Grasshopper: Fast and Accurate
//     Pointer Analysis for Millions of Lines of Code. PLDI 2007.
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_INTERPROCEDURAL_ANALYSIS_POINTSTO_H
#define COMPALGO_INTERPROCEDURAL_ANALYSIS_POINTSTO_H

#include "llvm/ADT/BitVector.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/PassManager.h"
#include <vector>

namespace llvm {
class Module;
class Value;
class raw_ostream;
} // namespace llvm

namespace compalgo {

/// Section 3.
struct PointsToConstraint {
  enum KindTy { AddrOf, Copy, Load, Store } Kind;
  /// Nodes; for AddrOf, Src is an object.
  unsigned Dst, Src;
};

class PointsTo {
public:
  enum Solver { Andersen, Steensgaard };

  explicit PointsTo(llvm::Module &M);

  /// Section 7: may \p A and \p B point into the same object? True when
  /// either is unknown to the analysis.
  bool mayAlias(const llvm::Value *A, const llvm::Value *B,
                Solver S = Andersen) const;
  /// The objects \p V may point to; null if \p V is unknown.
  const llvm::BitVector *pointsTo(const llvm::Value *V, Solver S) const;

  void print(llvm::raw_ostream &OS) const;

  /// Section 7: kept until a pass abandons it.
  bool invalidate(llvm::Module &, const llvm::PreservedAnalyses &PA,
                  llvm::ModuleAnalysisManager::Invalidator &);

private:
  friend class ConstraintBuilder;
  unsigned nodeOf(const llvm::Value *V);
  unsigned objectOf(const llvm::Value *V); // V null: external.

  void solveAndersen();
  void solveSteensgaard();
  void printSet(llvm::raw_ostream &OS, const llvm::BitVector &Set) const;

  /// Nodes: pointer values; Values[N] is null for internal helper nodes.
  std::vector<const llvm::Value *> Values;
  llvm::DenseMap<const llvm::Value *, unsigned> NodeIds;
  /// Objects: their creating value; null for external.
  std::vector<const llvm::Value *> Objects;
  llvm::DenseMap<const llvm::Value *, unsigned> ObjectIds;
  unsigned Ext = 0;    // The external object,
  unsigned ExtPtr = 0; // and a node pointing to it.
  std::vector<PointsToConstraint> Constraints;

  const llvm::Module *Mod;
  /// The answers: per node, and the contents of each object.
  std::vector<llvm::BitVector> AndersenSets, SteensgaardSets;
  std::vector<llvm::BitVector> AndersenContents, SteensgaardContents;
};

class PointsToAnalysis : public llvm::AnalysisInfoMixin<PointsToAnalysis> {
  friend llvm::AnalysisInfoMixin<PointsToAnalysis>;
  static llvm::AnalysisKey Key;

public:
  using Result = PointsTo;
  PointsTo run(llvm::Module &M, llvm::ModuleAnalysisManager &MAM);
};

/// `opt -passes='print<points-to>'`.
class PointsToPrinterPass
    : public llvm::OptionalPassInfoMixin<PointsToPrinterPass> {
  llvm::raw_ostream &OS;

public:
  explicit PointsToPrinterPass(llvm::raw_ostream &OS) : OS(OS) {}
  llvm::PreservedAnalyses run(llvm::Module &M,
                              llvm::ModuleAnalysisManager &MAM);
};

} // namespace compalgo

#endif // COMPALGO_INTERPROCEDURAL_ANALYSIS_POINTSTO_H
