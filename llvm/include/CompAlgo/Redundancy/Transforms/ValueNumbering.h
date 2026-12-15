//===- ValueNumbering.h - Scoped value numbering table ----------*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The value numbering table shared by local value numbering
// (LocalValueNumbering.h, which explains the numbering of instructions)
// and dominator-based value numbering (DominatorValueNumbering.h, which
// explains scopes, phis and memory across blocks).
//
// Two kinds of facts are kept, and they live differently:
//
//   * value -> number. A value's number is a fact about the value ("equal
//     to every other value with this number"), true everywhere. It is
//     never undone.
//   * expression -> number, and remembered loads. These hand out LEADERS
//     to replace later instructions with, and a leader may only replace
//     what it dominates. So they are *scoped*: enterScope() opens a scope,
//     and exitScope() undoes what was added since, by replaying an undo
//     log.
//
// Local value numbering opens one scope per block and closes it at the
// end of the block, so every block starts with an empty table.
// Dominator-based value numbering closes a block's scope only after
// visiting the blocks it dominates.
//
// This is a helper with no pass of its own.
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_REDUNDANCY_TRANSFORMS_VALUENUMBERING_H
#define COMPALGO_REDUNDANCY_TRANSFORMS_VALUENUMBERING_H

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallVector.h"
#include <map>
#include <optional>
#include <tuple>
#include <utility>
#include <vector>

namespace llvm {
class BasicBlock;
class DataLayout;
class Instruction;
class PHINode;
class Type;
class Value;
} // namespace llvm

namespace compalgo {

template <class NodeRef> class DomTree;

class ValueNumbering {
public:
  /// \p DT is null for local value numbering: then phis are not merged,
  /// and every leader is earlier in the same block. Otherwise it is used to
  /// check, in builds with assertions enabled, that every leader dominates
  /// what it replaces.
  ValueNumbering(const llvm::DataLayout &DL,
                 const DomTree<llvm::BasicBlock *> *DT)
      : DL(DL), DT(DT) {}

  /// Opens a scope. With \p KeepMemory, the loads remembered so far stay
  /// valid in it; otherwise it starts with none.
  void enterScope(bool KeepMemory);

  /// Undoes everything recorded since the matching enterScope().
  void exitScope();

  /// Numbers \p I, or replaces and deletes it if it is redundant. Returns
  /// true if it was replaced.
  bool visit(llvm::Instruction &I);

private:
  /// The key of an expression: opcode, predicate (0 if not a compare),
  /// result type, and operand numbers in canonical order.
  using ExprKey =
      std::tuple<unsigned, unsigned, llvm::Type *, std::vector<unsigned>>;
  /// The key of a remembered load: (number of the pointer, type).
  using MemKey = std::pair<unsigned, llvm::Type *>;

  unsigned numberOf(llvm::Value *V);
  std::optional<unsigned> knownNumber(llvm::Value *V);
  ExprKey keyOf(llvm::Instruction &I);
  llvm::Value *simplify(llvm::Instruction &I);
  bool visitPhi(llvm::PHINode &Phi);
  bool visitMemory(llvm::Instruction &I);
  void replace(llvm::Instruction &I, llvm::Value *V);
  void replaceByLeader(llvm::Instruction &I, llvm::Instruction *Leader);

  const llvm::DataLayout &DL;
  const DomTree<llvm::BasicBlock *> *DT;

  llvm::DenseMap<llvm::Value *, unsigned> VN;
  llvm::SmallVector<llvm::Value *, 32> Leaders; // Leaders[N]: leader of N.
  std::map<ExprKey, unsigned> Table;
  /// Remembered loads, one map per open scope.
  llvm::SmallVector<std::map<MemKey, unsigned>, 8> Memory;

  /// The undo log of Table, and where each open scope starts in it.
  llvm::SmallVector<ExprKey, 32> TableLog;
  llvm::SmallVector<size_t, 8> ScopeStarts;
};

} // namespace compalgo

#endif // COMPALGO_REDUNDANCY_TRANSFORMS_VALUENUMBERING_H
