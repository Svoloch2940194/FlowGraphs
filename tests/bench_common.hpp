#ifndef BENCH_COMMON_HPP
#define BENCH_COMMON_HPP

#include "FlowGraphBase.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

// Структурированный граф для демонстрации ускорения:
// blocks независимых блоков из M левых и K правых вершин.
//   source -> A_i (пропускная способность K)
//   A_i -> B_j (пропускная способность 1)
//   B_j -> sink (пропускная способность sinkCap)
//
// Каждый блок заставляет push-relabel многократно переразмечать вершины
// и возвращать избыток, а блоки независимы, поэтому хорошо параллелятся.
// Дополнительная вершина-«выравниватель» в каждом блоке делает размер
// блока M+K+1 и позволяет ровно делить вершины между MPI-рангами.
static inline FlowAdjList makeBenchmarkGraph(int blocks, int M, int K,
                                             double sinkCap) {
    const int chunk = M + K + 1;
    const int n = blocks * chunk;
    FlowAdjList g(n);
    const int s = 0;
    const int t = n - 1;
    for (int b = 0; b < blocks; ++b) {
        const int base = b * chunk;
        const int start = (b == 0) ? base + 1 : base;
        for (int i = 0; i < M; ++i) {
            const int a = start + i;
            g[s].push_back({a, static_cast<double>(K)});
        }
        for (int i = 0; i < M; ++i) {
            const int a = start + i;
            for (int j = 0; j < K; ++j) {
                const int bv = start + M + j;
                g[a].push_back({bv, 1.0});
            }
        }
        for (int j = 0; j < K; ++j) {
            const int bv = start + M + j;
            g[bv].push_back({t, sinkCap});
        }
    }
    return g;
}

static inline double expectedBenchmarkFlow(int blocks, int M, int K,
                                           double sinkCap) {
    return static_cast<double>(blocks) * K *
           std::min(static_cast<double>(M), sinkCap);
}

static inline size_t countInputEdges(const FlowAdjList& g) {
    size_t total = 0;
    for (const auto& edges : g) total += edges.size();
    return total;
}

static inline double medianOf(std::vector<double> values) {
    std::sort(values.begin(), values.end());
    const size_t n = values.size();
    if (n % 2 == 1) return values[n / 2];
    return 0.5 * (values[n / 2 - 1] + values[n / 2]);
}

static inline bool flowMatches(double actual, double expected) {
    const double tol = 1e-4 * std::max(1.0, std::fabs(expected));
    return std::fabs(actual - expected) <= tol;
}

#endif // BENCH_COMMON_HPP
