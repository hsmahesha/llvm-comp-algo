//===- IntMatrix.h - Integer matrices, unimodular ones -----------*- C++
//-*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Small square integer matrices: the language of unimodular loop
// transformations (UnimodularTransform.h).
//
// 1. A LOOP TRANSFORMATION IS A MATRIX
// ------------------------------------
// A nest visits its iteration vectors x in lexicographic order
// (IterationSpace.h). Pick a square integer matrix T and visit, instead,
// the vectors y = T x, in lexicographic order of y:
//
//   T = | 0 1 |    y = (j, i): the j loop outside, the i loop inside:
//       | 1 0 |    interchange
//
// The new nest has the same body, run on the same points, in another
// order. Each old IV is recomputed from the new ones: x = T^-1 y.
//
// 2. WHY UNIMODULAR
// -----------------
// That only works if T maps the integer points one to one onto integer
// points, with an integer T^-1 to get back. By Cramer's rule
//
//   T^-1 = adj(T) / det(T)        adj(T): the transposed cofactors, integers
//
// so for an integer T, T^-1 is an integer matrix when det(T) = +1 or -1.
// Such a T is *unimodular*. (Conversely, det(T) det(T^-1) = 1 with both
// integers forces det(T) = +-1.) Counter-example: T = (2) maps 0, 1, 2 to
// 0, 2, 4: the new loop would have to step by 2 and skip the holes. Such
// non-unimodular transformations exist (they need strides and the Hermite
// normal form) but are not done here.
//
// 3. THE THREE ELEMENTARY MATRICES
// --------------------------------
//   interchange(a, b): the identity with rows a and b swapped      det -1
//   reversal(k):       the identity with -1 at (k, k)              det -1
//                      (run loop k backwards)
//   skew(r, c, f):     the identity plus f at (r, c): y_r = x_r + f x_c
//                      (loop r's bounds lean along loop c)         det  1
//
// det(A B) = det(A) det(B), so products of unimodular matrices are
// unimodular: interchange after skew is one matrix,
//
//   | 0 1 | | 1 0 |   | 1 1 |
//   | 1 0 | | 1 1 | = | 1 0 |
//
// and every unimodular matrix is such a product (column operations, like
// the extended Euclid algorithm, reduce it to the identity).
//
// 4. THE DETERMINANT WITHOUT FRACTIONS
// ------------------------------------
// Gaussian elimination divides; with integers that is a problem. Bareiss's
// algorithm keeps every entry an integer: at step k,
//
//   m_ij = (m_kk m_ij - m_ik m_kj) / m_(k-1)(k-1)
//
// and the division is always exact. The last pivot is the determinant
// (with a sign flip per row swap).
//
// References:
//   * E. Bareiss. Sylvester's Identity and Multistep Integer-Preserving
//     Gaussian Elimination. Mathematics of Computation, 1968.
//   * U. Banerjee. Unimodular Transformations of Double Loops. LCPC 1990.
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_UNIMODULAR_ANALYSIS_INTMATRIX_H
#define COMPALGO_UNIMODULAR_ANALYSIS_INTMATRIX_H

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringRef.h"
#include <cstdint>
#include <optional>
#include <vector>

namespace llvm {
class raw_ostream;
} // namespace llvm

namespace compalgo {

/// An N x N matrix of 64-bit integers.
class IntMatrix {
public:
  explicit IntMatrix(unsigned N = 0) : N(N), Data(N * N, 0) {}

  // Section 3.
  static IntMatrix identity(unsigned N);
  static IntMatrix interchange(unsigned N, unsigned A, unsigned B);
  static IntMatrix reversal(unsigned N, unsigned K);
  static IntMatrix skew(unsigned N, unsigned Row, unsigned Col, int64_t F);

  /// Rows separated by ';', entries by spaces: "1 0;1 1". (opt splits a
  /// pipeline at commas, even inside <>, so commas cannot be used.)
  static std::optional<IntMatrix> parse(llvm::StringRef Text);

  unsigned size() const { return N; }
  int64_t &at(unsigned R, unsigned C) { return Data[R * N + C]; }
  int64_t at(unsigned R, unsigned C) const { return Data[R * N + C]; }

  IntMatrix operator*(const IntMatrix &O) const;
  /// T v.
  llvm::SmallVector<int64_t, 4> apply(llvm::ArrayRef<int64_t> V) const;
  /// Section 4.
  int64_t determinant() const;
  bool isUnimodular() const;
  /// Section 2: adj(T) / det(T); only for a unimodular T.
  IntMatrix inverse() const;
  bool operator==(const IntMatrix &O) const { return Data == O.Data; }

  /// Prints e.g. "[[1, 0], [1, 1]]".
  void print(llvm::raw_ostream &OS) const;

private:
  IntMatrix minor(unsigned R, unsigned C) const;

  unsigned N;
  std::vector<int64_t> Data;
};

} // namespace compalgo

#endif // COMPALGO_UNIMODULAR_ANALYSIS_INTMATRIX_H
