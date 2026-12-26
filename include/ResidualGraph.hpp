#ifndef RESIDUAL_GRAPH_HPP
#define RESIDUAL_GRAPH_HPP

#include <vector>
#include <utility>
#include <cstddef>

// Единое представление сети в виде CSR-массива остаточных дуг.
// Для каждой пары вершин (u, v) хранятся ровно две противоположные дуги:
//   u -> v с начальной пропускной способностью c(u, v)
//   v -> u с начальной пропускной способностью c(v, u)
// Дуга i имеет обратную дугу rev[i]. Начальные пропускные способности
// противоположных дуг объединяются так же, как в FlowGraphBase.
struct ResidualGraph {
    int n = 0;
    std::vector<int> offset;   // размер n + 1
    std::vector<int> to;       // конец дуги
    std::vector<int> rev;      // индекс обратной дуги
    std::vector<double> cap;   // начальная остаточная пропускная способность

    int numArcs() const { return static_cast<int>(to.size()); }
    int outDegree(int v) const { return offset[v + 1] - offset[v]; }

    // Индекс дуги v -> w (списки смежности отсортированы по to) или -1.
    int findArc(int v, int w) const;
};

using FlowAdjList = std::vector<std::vector<std::pair<int, double>>>;

// Строит CSR-представление по списку смежности. Петли и нулевые/отрицательные
// веса не влияют на максимальный поток и корректно обрабатываются.
ResidualGraph buildResidualGraph(const FlowAdjList& inputGraph);

#endif // RESIDUAL_GRAPH_HPP
