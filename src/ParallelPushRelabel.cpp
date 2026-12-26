#include "ParallelPushRelabel.hpp"

#include <algorithm>
#include <chrono>
#include <iostream>
#include <limits>
#include <omp.h>

using namespace std;

namespace {
constexpr double kEps = 1e-9;
}

ParallelPushRelabel::ParallelPushRelabel(const FlowAdjList& inputGraph, bool verbose)
    : FlowGraphBase(inputGraph), rg(buildResidualGraph(inputGraph)),
      verbose_(verbose) {
    n = rg.n;
    initialCap = rg.cap;

    height = std::make_unique<std::atomic<int>[]>(n);
    addedExcess = std::make_unique<std::atomic<double>[]>(n);
    discoveredFlag = std::make_unique<std::atomic<int>[]>(n);
    dFinal.assign(n, 0);
    dNew.assign(n, 0);
    excess.assign(n, 0.0);
    eFinal.assign(n, 0.0);
    wasActive.assign(n, 0);
    work.assign(n, 0);

    for (int i = 0; i < n; ++i) {
        height[i].store(0, std::memory_order_relaxed);
        addedExcess[i].store(0.0, std::memory_order_relaxed);
        discoveredFlag[i].store(0, std::memory_order_relaxed);
    }
}

void ParallelPushRelabel::atomicAdd(std::atomic<double>& target, double value) {
    double old = target.load(std::memory_order_relaxed);
    while (!target.compare_exchange_weak(old, old + value,
                                         std::memory_order_relaxed)) {
    }
}

void ParallelPushRelabel::resetState(int s, int t) {
    source = s;
    sink = t;
    rg.cap = initialCap;

    const int threads = omp_get_max_threads();
    #pragma omp parallel for schedule(static) num_threads(threads)
    for (int i = 0; i < n; ++i) {
        height[i].store(0, std::memory_order_relaxed);
        addedExcess[i].store(0.0, std::memory_order_relaxed);
        discoveredFlag[i].store(0, std::memory_order_relaxed);
        dFinal[i] = 0;
        dNew[i] = 0;
        excess[i] = 0.0;
        eFinal[i] = 0.0;
        wasActive[i] = 0;
        work[i] = 0;
    }
    height[s].store(n, std::memory_order_relaxed);
    active.clear();
    discovered.clear();
}

void ParallelPushRelabel::saturateSource() {
    // Насыщаем все дуги, выходящие из истока, как в классическом push-relabel.
    for (int i = rg.offset[source]; i < rg.offset[source + 1]; ++i) {
        const double c = rg.cap[i];
        if (c <= kEps) continue;
        const int v = rg.to[i];
        rg.cap[i] = 0.0;
        rg.cap[rg.rev[i]] += c;
        excess[source] -= c;
        excess[v] += c;
    }
}

void ParallelPushRelabel::globalRelabel() {
    // Параллельный обратный BFS от стока по остаточной сети.
    // Вершина y достижима до x, если остаточная ёмкость дуги y -> x > 0,
    // то есть ёмкость обратной к (x -> y) дуги положительна.
    #pragma omp parallel for schedule(static)
    for (int v = 0; v < n; ++v) {
        height[v].store(n, std::memory_order_relaxed);
    }
    height[sink].store(0, std::memory_order_relaxed);

    const int threads = omp_get_max_threads();
    // Каждый поток сначала собирает кандидатов в свой буфер (с локальной
    // дедупликацией), а общая запись меток идёт последовательно после
    // параллельного участка. Это убирает contention на CAS по общим меткам.
    std::vector<int> threadSeen(n > 0 ? static_cast<size_t>(threads) * n : 0, 0);
    std::vector<std::vector<int>> threadNext(threads);
    int stamp = 0;

    std::vector<int> frontier{ sink };
    int level = 0;

    while (!frontier.empty()) {
        // Разворачиваем дуги всех вершин фронта в плоский массив, чтобы
        // параллелить BFS и по дугам, а не только по вершинам фронта.
        const int frontierSize = static_cast<int>(frontier.size());
        std::vector<int> prefix(frontierSize + 1, 0);
        for (int k = 0; k < frontierSize; ++k) {
            prefix[k + 1] = prefix[k] + rg.outDegree(frontier[k]);
        }
        const int totalArcs = prefix[frontierSize];
        std::vector<int> flatArcs(totalArcs);
        #pragma omp parallel for schedule(static)
        for (int k = 0; k < frontierSize; ++k) {
            const int x = frontier[k];
            const int base = prefix[k];
            const int off = rg.offset[x];
            const int cnt = prefix[k + 1] - base;
            for (int t = 0; t < cnt; ++t) flatArcs[base + t] = off + t;
        }

        ++stamp;
        for (auto& vec : threadNext) vec.clear();

        #pragma omp parallel
        {
            const int tid = omp_get_thread_num();
            int* seen = n > 0 ? threadSeen.data() + static_cast<size_t>(tid) * n
                              : nullptr;
            auto& localNext = threadNext[tid];
            #pragma omp for schedule(static, 256)
            for (int idx = 0; idx < static_cast<int>(flatArcs.size()); ++idx) {
                const int i = flatArcs[idx];
                const int y = rg.to[i];
                if (y == source || y == sink) continue;
                if (rg.cap[rg.rev[i]] <= kEps) continue;
                if (height[y].load(std::memory_order_relaxed) != n) continue;
                if (seen[y] == stamp) continue;
                seen[y] = stamp;
                localNext.push_back(y);
            }
        }

        std::vector<int> next;
        size_t totalNext = 0;
        for (const auto& vec : threadNext) totalNext += vec.size();
        next.reserve(totalNext);
        for (const auto& vec : threadNext) {
            for (int y : vec) {
                if (height[y].load(std::memory_order_relaxed) == n) {
                    height[y].store(level + 1, std::memory_order_relaxed);
                    next.push_back(y);
                }
            }
        }
        frontier.swap(next);
        ++level;
    }
}

void ParallelPushRelabel::rebuildActiveFromAll() {
    active.clear();
    for (int v = 0; v < n; ++v) {
        if (v == source || v == sink) continue;
        if (excess[v] > kEps && height[v].load(std::memory_order_relaxed) < n) {
            active.push_back(v);
        }
    }
}

void ParallelPushRelabel::markDiscovered(int v, std::vector<int>& localDiscovered) {
    if (discoveredFlag[v].load(std::memory_order_relaxed) != 0) return;
    int expected = 0;
    if (discoveredFlag[v].compare_exchange_strong(expected, 1,
                                                  std::memory_order_relaxed)) {
        localDiscovered.push_back(v);
    }
}

void ParallelPushRelabel::processVertex(int v, std::vector<int>& localDiscovered,
                                        double& sinkDelta) {
    double e = excess[v];
    const int dOld = height[v].load(std::memory_order_relaxed);
    int d = dOld;
    long long vertexWork = 0;
    const int deg = rg.outDegree(v);
    const int begin = rg.offset[v];
    const int end = rg.offset[v + 1];

    while (e > kEps) {
        int newLabel = n;
        bool skipped = false;

        for (int i = begin; i < end; ++i) {
            if (e <= kEps) break;
            const int u = rg.to[i];
            const int hu = height[u].load(std::memory_order_relaxed);
            const bool admissible = (d == hu + 1);

            // Раздел 3.1: если обе вершины активны в этом раунде, только
            // "победитель" имеет право проталкивать поток по общей дуге.
            if (admissible && wasActive[u]) {
                const bool win = (dOld == hu + 1) || (dOld < hu - 1) ||
                                 (dOld == hu && v < u);
                if (!win) {
                    skipped = true;
                    continue;
                }
            }

            if (admissible) {
                const double c = rg.cap[i];
                if (c > kEps) {
                    const double delta = std::min(c, e);
                    rg.cap[i] -= delta;
                    rg.cap[rg.rev[i]] += delta;
                    e -= delta;
                    if (u == sink) {
                        // Накопление в сток идёт в локальную переменную потока:
                        // это убирает contention на общем атомике addedExcess[t].
                        sinkDelta += delta;
                    } else {
                        atomicAdd(addedExcess[u], delta);
                        if (u != source && hu < n) {
                            markDiscovered(u, localDiscovered);
                        }
                    }
                }
            }

            if (rg.cap[i] > kEps && hu >= d) {
                newLabel = std::min(newLabel, hu + 1);
            }
        }

        if (e <= kEps) break;
        if (skipped) break; // проиграли общую дугу — не переразмечаем в этом раунде

        vertexWork += deg + BETA;
        if (newLabel >= n) {
            d = n;
            break;
        }
        d = newLabel;
    }

    dFinal[v] = d;
    eFinal[v] = e;
    work[v] = vertexWork;

    // Если вершина осталась активной, она должна попасть в следующий раунд.
    if (e > kEps && d < n) {
        markDiscovered(v, localDiscovered);
    }
}

double ParallelPushRelabel::maxFlow(int s, int t) {
    const auto startTime = chrono::high_resolution_clock::now();

    resetState(s, t);
    saturateSource();

    const long long threshold = 12LL * n + 2LL * rg.numArcs();
    long long workSinceLastGR = 0;

    globalRelabel();
    rebuildActiveFromAll();

    std::vector<std::vector<int>> threadDiscovered(omp_get_max_threads());
    std::vector<double> threadSinkDelta(omp_get_max_threads(), 0.0);

    while (!active.empty()) {
        if (workSinceLastGR > threshold) {
            globalRelabel();
            rebuildActiveFromAll();
            workSinceLastGR = 0;
            if (active.empty()) break;
        }

        // Помечаем вершины, активные на начало раунда (для критерия победителя).
        for (int v : active) wasActive[v] = 1;

        for (auto& vec : threadDiscovered) vec.clear();
        for (auto& v : threadSinkDelta) v = 0.0;

        #pragma omp parallel
        {
            const int tid = omp_get_thread_num();
            auto& localDiscovered = threadDiscovered[tid];
            double localSinkDelta = 0.0;
            #pragma omp for schedule(static)
            for (int idx = 0; idx < static_cast<int>(active.size()); ++idx) {
                processVertex(active[idx], localDiscovered, localSinkDelta);
            }
            threadSinkDelta[tid] = localSinkDelta;
        }

        discovered.clear();
        for (auto& vec : threadDiscovered) {
            discovered.insert(discovered.end(), vec.begin(), vec.end());
        }

        // Применяем новые метки и изменения избытков для обработанных вершин.
        for (int v : active) {
            height[v].store(dFinal[v], std::memory_order_relaxed);
            excess[v] = eFinal[v] + addedExcess[v].load(std::memory_order_relaxed);
            addedExcess[v].store(0.0, std::memory_order_relaxed);
            workSinceLastGR += work[v];
        }

        // Добавляем в следующий рабочий набор вершины, получившие поток.
        std::vector<int> nextActive;
        nextActive.reserve(discovered.size());
        for (int v : discovered) {
            if (!wasActive[v]) {
                excess[v] += addedExcess[v].load(std::memory_order_relaxed);
            }
            addedExcess[v].store(0.0, std::memory_order_relaxed);
            discoveredFlag[v].store(0, std::memory_order_relaxed);
            if (v != source && v != sink && excess[v] > kEps &&
                height[v].load(std::memory_order_relaxed) < n) {
                nextActive.push_back(v);
            }
        }

        // Поток, накопленный в локальных переменных потоков, прибавляем к стоку.
        for (double d : threadSinkDelta) excess[sink] += d;

        const double toSource = addedExcess[source].load(std::memory_order_relaxed);
        if (toSource != 0.0) {
            excess[source] += toSource;
            addedExcess[source].store(0.0, std::memory_order_relaxed);
        }

        for (int v : active) wasActive[v] = 0;

        active.swap(nextActive);
    }

    const double result = excess[sink];
    const auto stopTime = chrono::high_resolution_clock::now();
    const auto duration =
        chrono::duration_cast<chrono::microseconds>(stopTime - startTime).count();
    if (verbose_) {
        cout << "[ParallelPushRelabel-OpenMP] Max flow = " << result
             << ", time = " << duration << " us, threads = " << omp_get_max_threads()
             << "\n";
    }
    return result;
}
