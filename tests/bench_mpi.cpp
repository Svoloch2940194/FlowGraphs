#include "ParallelPushRelabelMPI.hpp"
#include "bench_common.hpp"

#include <mpi.h>

#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <vector>

using namespace std;

// Запуск:
//   mpirun -np 4 ./build/bench-mpi [blocks] [M] [K] [sinkCap] [reps]
//
// По умолчанию: blocks=500, M=64, K=16, sinkCap=1, reps=5.
// Печатает медианное время maxFlow на процессе 0.
int main(int argc, char** argv) {
    MPI_Init(&argc, &argv);

    int rank = 0;
    int commSize = 1;
    MPI_Comm_rank(MPI_COMM_WORLD, &rank);
    MPI_Comm_size(MPI_COMM_WORLD, &commSize);

    const int blocks = (argc > 1) ? atoi(argv[1]) : 500;
    const int M = (argc > 2) ? atoi(argv[2]) : 64;
    const int K = (argc > 3) ? atoi(argv[3]) : 16;
    const double sinkCap = (argc > 4) ? atof(argv[4]) : 1.0;
    const int reps = (argc > 5) ? atoi(argv[5]) : 5;

    if (blocks <= 0 || M <= 0 || K <= 0 || sinkCap <= 0.0 || reps <= 0) {
        if (rank == 0) cerr << "Некорректные параметры бенчмарка\n";
        MPI_Finalize();
        return 2;
    }

    const int n = blocks * (M + K + 1);
    const double expected = expectedBenchmarkFlow(blocks, M, K, sinkCap);
    FlowAdjList graph = makeBenchmarkGraph(blocks, M, K, sinkCap);
    const size_t inputEdges = countInputEdges(graph);

    if (rank == 0) {
        cout << "=== MPI scaling benchmark ===\n";
        cout << "Graph: blocks=" << blocks << ", M=" << M << ", K=" << K
             << ", sinkCap=" << sinkCap << ", vertices=" << n
             << ", input_edges=" << inputEdges
             << ", expected_flow=" << expected << "\n";
    }

    bool ok = true;
    {
        ParallelPushRelabelMPI solver(graph, MPI_COMM_WORLD, false);
        double warmFlow = solver.maxFlow(0, n - 1);
        if (!flowMatches(warmFlow, expected)) ok = false;

        vector<double> timesMs;
        double lastFlow = warmFlow;
        for (int r = 0; r < reps; ++r) {
            MPI_Barrier(MPI_COMM_WORLD);
            const double start = MPI_Wtime();
            lastFlow = solver.maxFlow(0, n - 1);
            MPI_Barrier(MPI_COMM_WORLD);
            const double elapsed = MPI_Wtime() - start;
            double maxElapsed = 0.0;
            MPI_Allreduce(&elapsed, &maxElapsed, 1, MPI_DOUBLE, MPI_MAX,
                          MPI_COMM_WORLD);
            if (rank == 0) timesMs.push_back(maxElapsed * 1000.0);
            if (!flowMatches(lastFlow, expected)) ok = false;
        }

        int localOk = ok ? 1 : 0;
        int globalOk = 1;
        MPI_Allreduce(&localOk, &globalOk, 1, MPI_INT, MPI_MIN, MPI_COMM_WORLD);
        ok = (globalOk != 0);

        if (rank == 0) {
            const double med = medianOf(timesMs);
            cout << fixed << setprecision(3)
                 << "MPI np=" << commSize
                 << " time_ms=" << med
                 << " max_flow=" << lastFlow << "\n";
            cout << (ok ? "RESULT MPI OK\n" : "RESULT MPI FAIL\n");
        }
    }

    int status = ok ? 0 : 1;
    int globalStatus = 0;
    MPI_Allreduce(&status, &globalStatus, 1, MPI_INT, MPI_MAX, MPI_COMM_WORLD);
    MPI_Finalize();
    return globalStatus;
}
