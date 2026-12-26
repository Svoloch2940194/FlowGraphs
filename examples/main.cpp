#include "GeneratorGraphs.hpp"
#include "Dinic.hpp"
#include "EdmondsKarp.hpp"
#include "FordFulkerson.hpp"
#include "PushRelabel.hpp"
#include "ParallelPushRelabel.hpp"
#include "ParallelPushRelabelMPI.hpp"

#include <mpi.h>
#include <omp.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>

using namespace std;

// Запуск:
//   ./build/graph-example [n] [p] [threads]
//   mpirun -np 4 ./build/graph-example 1000 0.05 4
//
// n       — число вершин (по умолчанию 800)
// p       — вероятность наличия дуги (по умолчанию 0.05)
// threads — число OpenMP-потоков в пределах одного MPI-процесса
int main(int argc, char** argv) {
    int provided = 0;
    MPI_Init_thread(&argc, &argv, MPI_THREAD_FUNNELED, &provided);

    int rank = 0;
    int commSize = 1;
    MPI_Comm_rank(MPI_COMM_WORLD, &rank);
    MPI_Comm_size(MPI_COMM_WORLD, &commSize);

    const int n = (argc > 1) ? atoi(argv[1]) : 800;
    const double p = (argc > 2) ? atof(argv[2]) : 0.05;
    int threads = (argc > 3) ? atoi(argv[3]) : 4;
    threads = std::max(1, std::min(threads, omp_get_max_threads()));
    omp_set_num_threads(threads);

    // Одинаковый seed на всех MPI-рангах => одинаковый граф.
    GraphGenerator generator(n, 42u);
    FlowAdjList inputGraph = generator.randomGraph(p, true, true);

    int s = 0;
    int t = n - 1;

    double referenceFlow = 0.0;
    double openmpFlow = 0.0;

    if (rank == 0) {
        cout << "=== Сравнение алгоритмов максимального потока ===\n";
        cout << "Вершин: " << n << ", вероятность дуги: " << p
             << ", OpenMP-потоков: " << threads
             << ", MPI-процессов: " << commSize << "\n";

        Dinic dinic(inputGraph);
        referenceFlow = dinic.maxFlow(s, t);

        ParallelPushRelabel parallelOmp(inputGraph);
        openmpFlow = parallelOmp.maxFlow(s, t);
    }

    double mpiFlow = 0.0;
    {
        // Объект освобождает MPI-тип данных, поэтому он должен быть уничтожен
        // до вызова MPI_Finalize.
        ParallelPushRelabelMPI parallelMpi(inputGraph, MPI_COMM_WORLD);
        mpiFlow = parallelMpi.maxFlow(s, t);
    }

    int status = 0;
    if (rank == 0) {
        const double tol = 1e-4 * std::max(1.0, std::fabs(referenceFlow));
        const bool ompOk = std::fabs(openmpFlow - referenceFlow) <= tol;
        const bool mpiOk = std::fabs(mpiFlow - referenceFlow) <= tol;
        cout << "Проверка: Dinic=" << referenceFlow
             << ", OpenMP=" << openmpFlow << " (" << (ompOk ? "OK" : "FAIL") << ")"
             << ", MPI=" << mpiFlow << " (" << (mpiOk ? "OK" : "FAIL") << ")\n";
        if (!ompOk || !mpiOk) status = 1;
    }

    MPI_Finalize();
    return status;
}
