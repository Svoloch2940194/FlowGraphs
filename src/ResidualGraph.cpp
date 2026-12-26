#include "ResidualGraph.hpp"

#include <algorithm>
#include <unordered_map>

int ResidualGraph::findArc(int v, int w) const {
    auto first = to.begin() + offset[v];
    auto last = to.begin() + offset[v + 1];
    auto it = std::lower_bound(first, last, w);
    if (it == last || *it != w) return -1;
    return static_cast<int>(it - to.begin());
}

ResidualGraph buildResidualGraph(const FlowAdjList& inputGraph) {
    ResidualGraph g;
    g.n = static_cast<int>(inputGraph.size());
    if (g.n == 0) {
        g.offset.assign(1, 0);
        return g;
    }

    // Суммируем параллельные дуги в одном направлении.
    std::vector<std::unordered_map<int, double>> caps(g.n);
    for (int u = 0; u < g.n; ++u) {
        for (const auto& [v, c] : inputGraph[u]) {
            if (v < 0 || v >= g.n || v == u) continue;
            if (c == 0.0) continue;
            caps[u][v] += c;
        }
    }

    // Строим неориентированный «носитель»: если есть дуга в любом направлении,
    // в CSR должны присутствовать обе противоположные дуги.
    std::vector<std::vector<int>> nbrs(g.n);
    for (int u = 0; u < g.n; ++u) {
        for (const auto& [v, c] : caps[u]) {
            (void)c;
            nbrs[u].push_back(v);
            nbrs[v].push_back(u);
        }
    }
    for (int u = 0; u < g.n; ++u) {
        auto& a = nbrs[u];
        std::sort(a.begin(), a.end());
        a.erase(std::unique(a.begin(), a.end()), a.end());
    }

    g.offset.assign(g.n + 1, 0);
    for (int u = 0; u < g.n; ++u) {
        g.offset[u + 1] = g.offset[u] + static_cast<int>(nbrs[u].size());
    }
    const int m = g.offset[g.n];
    g.to.resize(m);
    g.rev.resize(m);
    g.cap.assign(m, 0.0);

    for (int u = 0; u < g.n; ++u) {
        for (int k = 0; k < static_cast<int>(nbrs[u].size()); ++k) {
            const int v = nbrs[u][k];
            const int idx = g.offset[u] + k;
            g.to[idx] = v;
            auto it = caps[u].find(v);
            g.cap[idx] = (it == caps[u].end()) ? 0.0 : it->second;
        }
    }

    // Индекс обратной дуги: списки отсортированы, используем lower_bound.
    for (int u = 0; u < g.n; ++u) {
        for (int idx = g.offset[u]; idx < g.offset[u + 1]; ++idx) {
            const int v = g.to[idx];
            auto first = g.to.begin() + g.offset[v];
            auto last = g.to.begin() + g.offset[v + 1];
            auto it = std::lower_bound(first, last, u);
            g.rev[idx] = static_cast<int>(it - g.to.begin());
        }
    }

    return g;
}
