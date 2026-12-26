#include "ParallelPushRelabel.hpp"
#include "bench_common.hpp"

#include <omp.h>

#include <chrono>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <vector>

using namespace std;

// Запуск:
//   ./build/bench-omp [blocks] [M] [K] [sinkCap] [reps]
//
// По умолчанию: blocks=500, M=64, K=16, sinkCap=1, reps=5.
// Для каждого числа потоков печатает медианное время и ускорение
// относительно одного потока.
int main(int argc, char** argv) {
    const int blocks = (argc > 1) ? atoi(argv[1]) : 500;
    const int M = (argc > 2) ? atoi(argv[2]) : 64;
    const int K = (argc > 3) ? atoi(argv[3]) : 16;
    const double sinkCap = (argc > 4) ? atof(argv[4]) : 1.0;
    const int reps = (argc > 5) ? atoi(argv[5]) : 5;

    if (blocks <= 0 || M <= 0 || K <= 0 || sinkCap <= 0.0 || reps <= 0) {
        cerr << "Некорректные параметры бенчмарка\n";
        return 2;
    }

    const int n = blocks * (M + K + 1);
    const double expected = expectedBenchmarkFlow(blocks, M, K, sinkCap);
    FlowAdjList graph = makeBenchmarkGraph(blocks, M, K, sinkCap);
    const size_t inputEdges = countInputEdges(graph);

    cout << "=== OpenMP scaling benchmark ===\n";
    cout << "Graph: blocks=" << blocks << ", M=" << M << ", K=" << K
         << ", sinkCap=" << sinkCap << ", vertices=" << n
         << ", input_edges=" << inputEdges
         << ", expected_flow=" << expected << "\n";

    ParallelPushRelabel solver(graph, false);

    const int maxThreads = omp_get_max_threads();
    vector<int> threadCounts;
    for (int t : {1, 2, 4, 8}) {
        if (t <= maxThreads) threadCounts.push_back(t);
    }
    if (threadCounts.empty() || threadCounts.back() != maxThreads) {
        threadCounts.push_back(maxThreads);
    }

    double baselineMs = 0.0;
    bool ok = true;

    for (int t : threadCounts) {
        omp_set_num_threads(t);

        // Прогрев: создаём пул потоков OpenMP и прогреваем кэши.
        const double warmFlow = solver.maxFlow(0, n - 1);
        if (!flowMatches(warmFlow, expected)) ok = false;

        vector<double> timesMs;
        timesMs.reserve(reps);
        double lastFlow = warmFlow;
        for (int r = 0; r < reps; ++r) {
            const auto start = chrono::steady_clock::now();
            lastFlow = solver.maxFlow(0, n - 1);
            const auto stop = chrono::steady_clock::now();
            const double ms =
                chrono::duration<double, milli>(stop - start).count();
            timesMs.push_back(ms);
            if (!flowMatches(lastFlow, expected)) ok = false;
        }

        const double med = medianOf(timesMs);
        if (t == 1 || baselineMs == 0.0) baselineMs = med;
        const double speedup = baselineMs / med;
        cout << fixed << setprecision(3)
             << "OMP threads=" << t
             << " time_ms=" << med
             << " speedup=" << setprecision(2) << speedup
             << setprecision(3) << " max_flow=" << lastFlow << "\n";
    }

    cout << (ok ? "RESULT OMP OK\n" : "RESULT OMP FAIL\n");
    return ok ? 0 : 1;
}
