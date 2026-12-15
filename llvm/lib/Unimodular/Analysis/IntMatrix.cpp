//===- IntMatrix.cpp - Integer matrices, unimodular ones ------------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The explanation is in include/CompAlgo/Unimodular/Analysis/IntMatrix.h;
// the section numbers below refer to it.
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Unimodular/Analysis/IntMatrix.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/raw_ostream.h"
#include <cassert>
#include <utility>

using namespace llvm;

namespace compalgo {

IntMatrix IntMatrix::identity(unsigned N) {
  IntMatrix M(N);
  for (unsigned K = 0; K < N; ++K)
    M.at(K, K) = 1;
  return M;
}

IntMatrix IntMatrix::interchange(unsigned N, unsigned A, unsigned B) {
  IntMatrix M = identity(N);
  M.at(A, A) = M.at(B, B) = 0;
  M.at(A, B) = M.at(B, A) = 1;
  return M;
}

IntMatrix IntMatrix::reversal(unsigned N, unsigned K) {
  IntMatrix M = identity(N);
  M.at(K, K) = -1;
  return M;
}

IntMatrix IntMatrix::skew(unsigned N, unsigned Row, unsigned Col, int64_t F) {
  assert(Row != Col && "a skew is off the diagonal");
  IntMatrix M = identity(N);
  M.at(Row, Col) = F;
  return M;
}

std::optional<IntMatrix> IntMatrix::parse(StringRef Text) {
  SmallVector<StringRef, 4> Rows;
  Text.split(Rows, ';', -1, /*KeepEmpty=*/false);
  unsigned N = Rows.size();
  IntMatrix M(N);
  for (unsigned R = 0; R < N; ++R) {
    SmallVector<StringRef, 4> Entries;
    SplitString(Rows[R], Entries, ", ");
    if (Entries.size() != N)
      return std::nullopt;
    for (unsigned C = 0; C < N; ++C)
      if (Entries[C].trim().getAsInteger(10, M.at(R, C)))
        return std::nullopt;
  }
  if (N == 0)
    return std::nullopt;
  return M;
}

IntMatrix IntMatrix::operator*(const IntMatrix &O) const {
  assert(N == O.N && "sizes differ");
  IntMatrix M(N);
  for (unsigned R = 0; R < N; ++R)
    for (unsigned C = 0; C < N; ++C)
      for (unsigned K = 0; K < N; ++K)
        M.at(R, C) += at(R, K) * O.at(K, C);
  return M;
}

SmallVector<int64_t, 4> IntMatrix::apply(ArrayRef<int64_t> V) const {
  assert(V.size() == N && "sizes differ");
  SmallVector<int64_t, 4> R(N, 0);
  for (unsigned I = 0; I < N; ++I)
    for (unsigned K = 0; K < N; ++K)
      R[I] += at(I, K) * V[K];
  return R;
}

/// Section 4: Bareiss's fraction-free elimination.
int64_t IntMatrix::determinant() const {
  if (N == 0)
    return 1;
  IntMatrix M = *this;
  int64_t Sign = 1, Prev = 1;
  for (unsigned K = 0; K + 1 < N; ++K) {
    if (M.at(K, K) == 0) {
      // Swap in a row with a nonzero pivot, or the determinant is 0.
      unsigned P = K + 1;
      while (P < N && M.at(P, K) == 0)
        ++P;
      if (P == N)
        return 0;
      for (unsigned C = 0; C < N; ++C)
        std::swap(M.at(K, C), M.at(P, C));
      Sign = -Sign;
    }
    for (unsigned I = K + 1; I < N; ++I)
      for (unsigned J = K + 1; J < N; ++J)
        M.at(I, J) = (M.at(K, K) * M.at(I, J) - M.at(I, K) * M.at(K, J)) / Prev;
    Prev = M.at(K, K);
  }
  return Sign * M.at(N - 1, N - 1);
}

bool IntMatrix::isUnimodular() const {
  int64_t D = determinant();
  return D == 1 || D == -1;
}

IntMatrix IntMatrix::minor(unsigned R, unsigned C) const {
  IntMatrix M(N - 1);
  for (unsigned I = 0, MI = 0; I < N; ++I) {
    if (I == R)
      continue;
    for (unsigned J = 0, MJ = 0; J < N; ++J)
      if (J != C)
        M.at(MI, MJ++) = at(I, J);
    ++MI;
  }
  return M;
}

/// Section 2: T^-1 = adj(T) / det(T), and 1 / det = det when det = +-1.
IntMatrix IntMatrix::inverse() const {
  int64_t D = determinant();
  assert((D == 1 || D == -1) && "only unimodular matrices are inverted");
  IntMatrix Inv(N);
  for (unsigned R = 0; R < N; ++R)
    for (unsigned C = 0; C < N; ++C) {
      int64_t Cofactor = ((R + C) % 2 ? -1 : 1) * minor(R, C).determinant();
      Inv.at(C, R) = Cofactor * D; // adj is the transposed cofactors.
    }
  assert(*this * Inv == identity(N) && "the inverse is wrong");
  return Inv;
}

void IntMatrix::print(raw_ostream &OS) const {
  OS << '[';
  for (unsigned R = 0; R < N; ++R) {
    OS << (R ? ", [" : "[");
    for (unsigned C = 0; C < N; ++C)
      OS << (C ? ", " : "") << at(R, C);
    OS << ']';
  }
  OS << ']';
}

} // namespace compalgo
