#ifndef PARALLEL_PUSH_RELABEL_MPI_HPP
#define PARALLEL_PUSH_RELABEL_MPI_HPP

#include "ResidualGraph.hpp"

#include <mpi.h>
#include <vector>

// Распределённая версия синхронного push-relabel (prsn) для OpenMPI.
//
// Граф статически разбивается на непрерывные диапазоны вершин (по одному
// диапазону на MPI-процесс). В каждом раунде процесс обрабатывает свои
// активные вершины, используя метки начала раунда, накапливает сообщения о
// проталкивании потока в удалённые вершины и обменивается ими через
// MPI_Alltoallv. Метки вершин синхронизируются через MPI_Allgatherv.
// Периодически выполняется глобальная переразметка (обратный BFS от стока),
// для которой остаточные ёмкости собираются на всех процессах.
//
// Требуется, чтобы MPI_Init уже был вызван до создания объекта.
class ParallelPushRelabelMPI {
public:
    struct Message {
        int from;
        int to;
        double delta;
    };

    explicit ParallelPushRelabelMPI(const FlowAdjList& inputGraph,
                                    MPI_Comm comm = MPI_COMM_WORLD,
                                    bool verbose = true);
    ~ParallelPushRelabelMPI();

    ParallelPushRelabelMPI(const ParallelPushRelabelMPI&) = delete;
    ParallelPushRelabelMPI& operator=(const ParallelPushRelabelMPI&) = delete;

    double maxFlow(int s, int t);

    int rank() const { return rank_; }
    int size() const { return size_; }

private:
    static constexpr double EPS = 1e-9;
    static constexpr long long BETA = 12;

    ResidualGraph rg;
    std::vector<double> initialCap;
    MPI_Comm comm_ = MPI_COMM_WORLD;
    MPI_Datatype msgType_ = MPI_DATATYPE_NULL;
    bool verbose_ = true;

    int n_ = 0;
    int rank_ = 0;
    int size_ = 1;
    int source_ = 0;
    int sink_ = 0;

    std::vector<int> vertexOwner;   // owner[v]
    std::vector<int> rankStart;     // начало диапазона вершин ранга
    std::vector<int> rankCount;     // число вершин ранга
    std::vector<int> arcCounts;     // число дуг, принадлежащих рангу
    std::vector<int> arcDispls;     // смещение диапазона дуг ранга
    int myStart_ = 0;
    int myEnd_ = 0;                 // [myStart_, myEnd_)

    bool owns(int v) const { return v >= myStart_ && v < myEnd_; }

    void buildMessageType();
    void exchangeMessages(std::vector<std::vector<Message>>& outbox,
                          std::vector<double>& excess, std::vector<int>& candidates,
                          std::vector<char>& inCandidate);
    void markCandidate(int v, std::vector<int>& candidates,
                       std::vector<char>& inCandidate) const;
    void reverseBfsOnRank0(std::vector<int>& height);
    void buildActiveFromExcess(const std::vector<int>& height,
                               const std::vector<double>& excess,
                               std::vector<int>& active) const;
    void globalRelabel(std::vector<int>& height, const std::vector<double>& excess,
                       std::vector<int>& active);
};

#endif // PARALLEL_PUSH_RELABEL_MPI_HPP
