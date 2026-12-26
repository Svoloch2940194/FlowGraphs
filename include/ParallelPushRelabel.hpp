#ifndef PARALLEL_PUSH_RELABEL_HPP
#define PARALLEL_PUSH_RELABEL_HPP

#include "FlowGraphBase.hpp"
#include "ResidualGraph.hpp"

#include <atomic>
#include <memory>
#include <vector>

// Синхронный параллельный алгоритм push-relabel (prsn) из статьи
// N. Baumstark, G. Blelloch, J. Shun "Efficient Implementation of a
// Synchronous Parallel Push-Relabel Algorithm" (arXiv:1507.01926v2).
//
// Реализация использует OpenMP: активные вершины обрабатываются параллельно,
// для разрешения конфликтов между соседними активными вершинами применяется
// детерминированный критерий "победителя" (раздел 3.1 статьи), а глобальная
// переразметка выполняется параллельным обратным BFS от стока.
class ParallelPushRelabel : public FlowGraphBase {
public:
    explicit ParallelPushRelabel(const FlowAdjList& inputGraph, bool verbose = true);

    double maxFlow(int s, int t) override;

private:
    static constexpr double EPS = 1e-9;
    static constexpr long long BETA = 12;

    ResidualGraph rg;
    std::vector<double> initialCap;
    bool verbose_ = true;

    int source = 0;
    int sink = 0;
    int n = 0;

    // height хранит метки вершин; изменяется атомарно при параллельной
    // глобальной переразметке.
    std::unique_ptr<std::atomic<int>[]> height;
    std::vector<int> dFinal;
    std::vector<int> dNew;
    std::vector<double> excess;
    std::vector<double> eFinal;
    std::unique_ptr<std::atomic<double>[]> addedExcess;
    std::unique_ptr<std::atomic<int>[]> discoveredFlag;
    std::vector<char> wasActive;
    std::vector<long long> work;
    std::vector<int> active;
    std::vector<int> discovered;

    void resetState(int s, int t);
    void saturateSource();
    void globalRelabel();
    void rebuildActiveFromAll();
    void processVertex(int v, std::vector<int>& localDiscovered, double& sinkDelta);
    void markDiscovered(int v, std::vector<int>& localDiscovered);
    static void atomicAdd(std::atomic<double>& target, double value);
};

#endif // PARALLEL_PUSH_RELABEL_HPP
