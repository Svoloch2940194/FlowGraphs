#include "ParallelPushRelabelMPI.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <iostream>
#include <queue>

using namespace std;
using namespace std::chrono;

namespace {
constexpr double kEps = 1e-9;
}

ParallelPushRelabelMPI::ParallelPushRelabelMPI(const FlowAdjList& inputGraph,
                                               MPI_Comm comm, bool verbose)
    : rg(buildResidualGraph(inputGraph)), comm_(comm), verbose_(verbose) {
    MPI_Comm_rank(comm_, &rank_);
    MPI_Comm_size(comm_, &size_);
    n_ = rg.n;
    initialCap = rg.cap;

    vertexOwner.assign(n_, 0);
    rankStart.assign(size_, 0);
    rankCount.assign(size_, 0);

    const int base = (size_ > 0) ? n_ / size_ : 0;
    const int rem = (size_ > 0) ? n_ % size_ : 0;
    int cur = 0;
    for (int r = 0; r < size_; ++r) {
        const int cnt = base + (r < rem ? 1 : 0);
        rankStart[r] = cur;
        rankCount[r] = cnt;
        for (int k = 0; k < cnt; ++k) vertexOwner[cur + k] = r;
        cur += cnt;
    }
    myStart_ = rankStart[rank_];
    myEnd_ = myStart_ + rankCount[rank_];

    arcCounts.assign(size_, 0);
    arcDispls.assign(size_, 0);
    for (int r = 0; r < size_; ++r) {
        const int a = rankStart[r];
        const int b = a + rankCount[r];
        arcCounts[r] = rg.offset[b] - rg.offset[a];
        arcDispls[r] = rg.offset[a];
    }

    buildMessageType();
}

ParallelPushRelabelMPI::~ParallelPushRelabelMPI() {
    if (msgType_ != MPI_DATATYPE_NULL) {
        MPI_Type_free(&msgType_);
        msgType_ = MPI_DATATYPE_NULL;
    }
}

void ParallelPushRelabelMPI::buildMessageType() {
    Message dummy{};
    MPI_Aint base = 0;
    MPI_Aint dFrom = 0, dTo = 0, dDelta = 0;
    MPI_Get_address(&dummy.from, &base);
    MPI_Get_address(&dummy.from, &dFrom);
    MPI_Get_address(&dummy.to, &dTo);
    MPI_Get_address(&dummy.delta, &dDelta);
    MPI_Aint displs[3] = { dFrom - base, dTo - base, dDelta - base };
    int blocks[3] = { 1, 1, 1 };
    MPI_Datatype types[3] = { MPI_INT, MPI_INT, MPI_DOUBLE };
    MPI_Type_create_struct(3, blocks, displs, types, &msgType_);
    MPI_Type_commit(&msgType_);
}

void ParallelPushRelabelMPI::markCandidate(int v, std::vector<int>& candidates,
                                           std::vector<char>& inCandidate) const {
    if (v == source_ || v == sink_) return;
    if (!owns(v)) return;
    if (!inCandidate[v]) {
        inCandidate[v] = 1;
        candidates.push_back(v);
    }
}

void ParallelPushRelabelMPI::exchangeMessages(
    std::vector<std::vector<Message>>& outbox, std::vector<double>& excess,
    std::vector<int>& candidates, std::vector<char>& inCandidate) {
    vector<int> sendCounts(size_, 0), recvCounts(size_, 0);
    for (int r = 0; r < size_; ++r) {
        sendCounts[r] = static_cast<int>(outbox[r].size());
    }
    MPI_Alltoall(sendCounts.data(), 1, MPI_INT, recvCounts.data(), 1, MPI_INT,
                 comm_);

    vector<int> sdispls(size_, 0), rdispls(size_, 0);
    int totalSend = 0, totalRecv = 0;
    for (int r = 0; r < size_; ++r) {
        sdispls[r] = totalSend;
        rdispls[r] = totalRecv;
        totalSend += sendCounts[r];
        totalRecv += recvCounts[r];
    }

    vector<Message> sendBuf(max(1, totalSend));
    vector<Message> recvBuf(max(1, totalRecv));
    for (int r = 0; r < size_; ++r) {
        if (sendCounts[r] == 0) continue;
        std::copy(outbox[r].begin(), outbox[r].end(),
                  sendBuf.begin() + sdispls[r]);
    }

    MPI_Alltoallv(sendBuf.data(), sendCounts.data(), sdispls.data(), msgType_,
                  recvBuf.data(), recvCounts.data(), rdispls.data(), msgType_,
                  comm_);

    for (int r = 0; r < size_; ++r) outbox[r].clear();

    for (int k = 0; k < totalRecv; ++k) {
        const Message& m = recvBuf[k];
        excess[m.to] += m.delta;
        const int revIdx = rg.findArc(m.to, m.from);
        if (revIdx >= 0) {
            rg.cap[revIdx] += m.delta;
        }
        markCandidate(m.to, candidates, inCandidate);
    }
}

void ParallelPushRelabelMPI::reverseBfsOnRank0(std::vector<int>& height) {
    if (rank_ != 0) return;

    std::fill(height.begin(), height.end(), n_);
    height[sink_] = 0;
    queue<int> q;
    q.push(sink_);
    while (!q.empty()) {
        const int x = q.front();
        q.pop();
        for (int i = rg.offset[x]; i < rg.offset[x + 1]; ++i) {
            const int y = rg.to[i];
            if (y == source_) continue;
            if (height[y] != n_) continue;
            // Остаточная дуга y -> x существует, если положительна
            // ёмкость обратной к (x -> y) дуги.
            if (rg.cap[rg.rev[i]] <= kEps) continue;
            height[y] = height[x] + 1;
            q.push(y);
        }
    }
    height[source_] = n_;
}

void ParallelPushRelabelMPI::buildActiveFromExcess(
    const std::vector<int>& height, const std::vector<double>& excess,
    std::vector<int>& active) const {
    active.clear();
    for (int v = myStart_; v < myEnd_; ++v) {
        if (v == source_ || v == sink_) continue;
        if (excess[v] > kEps && height[v] < n_) active.push_back(v);
    }
}

void ParallelPushRelabelMPI::globalRelabel(std::vector<int>& height,
                                           const std::vector<double>& excess,
                                           std::vector<int>& active) {
    // 1. Собираем актуальные остаточные ёмкости всех дуг только на процессе 0:
    // остальным процессам нужны лишь их собственные дуги, а полный граф
    // требуется только для обратного BFS.
    const int localArcCount = arcCounts[rank_];
    vector<double> localCaps(max(1, localArcCount), 0.0);
    for (int i = 0; i < localArcCount; ++i) {
        localCaps[i] = rg.cap[rg.offset[myStart_] + i];
    }
    if (rg.numArcs() > 0) {
        MPI_Gatherv(localCaps.data(), localArcCount, MPI_DOUBLE, rg.cap.data(),
                    arcCounts.data(), arcDispls.data(), MPI_DOUBLE, 0, comm_);
    }

    // 2. Обратный BFS от стока на процессе 0 и рассылка меток.
    reverseBfsOnRank0(height);
    MPI_Bcast(height.data(), n_, MPI_INT, 0, comm_);

    // 3. Пересобираем множество активных вершин своего диапазона.
    buildActiveFromExcess(height, excess, active);
}

double ParallelPushRelabelMPI::maxFlow(int s, int t) {
    source_ = s;
    sink_ = t;
    const auto startTime = high_resolution_clock::now();

    rg.cap = initialCap;
    const int n = n_;
    vector<int> height(n, 0);
    vector<double> excess(n, 0.0);
    vector<int> active;
    vector<int> candidates;
    vector<char> inCandidate(n, 0);
    vector<std::vector<Message>> outbox(size_);

    auto clearCandidates = [&]() {
        for (int v : candidates) inCandidate[v] = 0;
        candidates.clear();
    };

    // Начальные метки считаем по исходным ёмкостям до насыщения истока:
    // дуги, инцидентные истоку, на расстояния до стока не влияют, зато
    // не требуется собирать ёмкости всех дуг на процессе 0.
    reverseBfsOnRank0(height);
    MPI_Bcast(height.data(), n_, MPI_INT, 0, comm_);

    // Распределённое насыщение дуг, выходящих из истока:
    // каждый процесс обновляет обратные дуги v -> source для своих вершин,
    // а владелец истока обнуляет исходящие дуги source -> v.
    for (int v = myStart_; v < myEnd_; ++v) {
        if (v == s) continue;
        const int vToSource = rg.findArc(v, s);
        if (vToSource < 0) continue;
        const double c = initialCap[rg.rev[vToSource]];
        if (c <= kEps) continue;
        rg.cap[vToSource] += c;
        excess[v] += c;
    }
    if (owns(s)) {
        for (int i = rg.offset[s]; i < rg.offset[s + 1]; ++i) {
            const double c = initialCap[i];
            if (c <= kEps) continue;
            rg.cap[i] = 0.0;
            excess[s] -= c;
        }
    }

    const long long threshold = 12LL * n + 2LL * rg.numArcs();
    long long workSinceLastGR = 0;
    buildActiveFromExcess(height, excess, active);

    long long pendingRoundWork = 0;
    while (true) {
        // Одним Allreduce узнаём, остались ли активные вершины, и добавляем
        // работу прошлого раунда к счётчику глобальной переразметки.
        long long localStats[2] = {static_cast<long long>(active.size()),
                                   pendingRoundWork};
        long long globalStats[2] = {0, 0};
        MPI_Allreduce(localStats, globalStats, 2, MPI_LONG_LONG, MPI_SUM,
                      comm_);
        workSinceLastGR += globalStats[1];
        pendingRoundWork = 0;
        if (globalStats[0] == 0) break;

        if (workSinceLastGR > threshold) {
            globalRelabel(height, excess, active);
            workSinceLastGR = 0;
            continue;
        }

        // Список изменившихся меток: пары (вершина, новая метка).
        vector<int> changedLabels;
        long long roundWork = 0;

        for (int v : active) {
            double e = excess[v];
            if (e <= kEps) continue;
            int d = height[v];
            const int deg = rg.outDegree(v);
            const int begin = rg.offset[v];
            const int end = rg.offset[v + 1];

            while (e > kEps) {
                int newLabel = n;
                for (int i = begin; i < end && e > kEps; ++i) {
                    const int w = rg.to[i];
                    const int hw = height[w]; // метка начала раунда
                    if (d == hw + 1) {
                        const double c = rg.cap[i];
                        if (c > kEps) {
                            const double delta = std::min(c, e);
                            rg.cap[i] -= delta;
                            e -= delta;
                            if (owns(w)) {
                                rg.cap[rg.rev[i]] += delta;
                                excess[w] += delta;
                                markCandidate(w, candidates, inCandidate);
                            } else {
                                outbox[vertexOwner[w]].push_back(
                                    Message{v, w, delta});
                            }
                        }
                    }
                    if (rg.cap[i] > kEps && hw >= d) {
                        newLabel = std::min(newLabel, hw + 1);
                    }
                }

                if (e <= kEps) break;
                roundWork += deg + BETA;
                if (newLabel >= n) {
                    d = n;
                    break;
                }
                d = newLabel;
            }

            excess[v] = e;
            if (d != height[v]) {
                changedLabels.push_back(v);
                changedLabels.push_back(d);
            }
            if (e > kEps && d < n) {
                markCandidate(v, candidates, inCandidate);
            }
        }

        // Обмен сообщениями о проталкивании в удалённые вершины.
        exchangeMessages(outbox, excess, candidates, inCandidate);

        // Синхронизация только изменившихся меток вершин (широковещательно).
        {
            const int localInts = static_cast<int>(changedLabels.size());
            vector<int> labelCounts(size_, 0), labelDispls(size_, 0);
            MPI_Allgather(&localInts, 1, MPI_INT, labelCounts.data(), 1, MPI_INT,
                          comm_);
            int totalInts = 0;
            for (int r = 0; r < size_; ++r) {
                labelDispls[r] = totalInts;
                totalInts += labelCounts[r];
            }
            int dummy = 0;
            const int* sendPtr =
                changedLabels.empty() ? &dummy : changedLabels.data();
            vector<int> recvLabels(max(1, totalInts), 0);
            MPI_Allgatherv(sendPtr, localInts, MPI_INT, recvLabels.data(),
                           labelCounts.data(), labelDispls.data(), MPI_INT,
                           comm_);
            for (int k = 0; k + 1 < totalInts; k += 2) {
                height[recvLabels[k]] = recvLabels[k + 1];
            }
        }

        // Формируем список активных вершин на следующий раунд.
        vector<int> nextActive;
        nextActive.reserve(candidates.size());
        for (int v : candidates) {
            inCandidate[v] = 0;
            if (v != s && v != t && excess[v] > kEps && height[v] < n) {
                nextActive.push_back(v);
            }
        }
        candidates.clear();
        active.swap(nextActive);
        pendingRoundWork = roundWork;
    }

    double localFlow = owns(t) ? excess[t] : 0.0;
    double totalFlow = 0.0;
    MPI_Allreduce(&localFlow, &totalFlow, 1, MPI_DOUBLE, MPI_SUM, comm_);

    const auto stopTime = high_resolution_clock::now();
    const auto duration =
        duration_cast<microseconds>(stopTime - startTime).count();
    if (verbose_ && rank_ == 0) {
        cout << "[ParallelPushRelabel-MPI] Max flow = " << totalFlow
             << ", time = " << duration << " us, ranks = " << size_ << "\n";
    }
    return totalFlow;
}
